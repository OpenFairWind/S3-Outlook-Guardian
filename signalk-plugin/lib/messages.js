'use strict'

const { randomUUID } = require('node:crypto')
const { PREFIX } = require('./devices')
const { RequestError } = require('./errors')

const MAX_TEXT_LENGTH = 500
const MAX_HISTORY = 100
const DELIVERY_TIMEOUT_MS = 10000

// How far a message has come on a device. It only ever moves forward.
const PROGRESS = {
  pending: 0,
  sent: 1,
  queued: 2,
  speaking: 3,
  spoken: 4,
  rejected: 4,
  failed: 4
}

function numberInRange(body, name, min, max) {
  const value = body[name]
  if (!Number.isFinite(value) || value < min || value > max) {
    throw new RequestError(400, `${name} must be a number from ${min} to ${max}`)
  }
  return Math.round(value)
}

function nonEmptyString(value, name) {
  if (typeof value !== 'string' || value.trim() === '') {
    throw new RequestError(400, `${name} must be a non-empty string`)
  }
  return value.trim()
}

/** Check a request to speak. Returns the message and the wanted devices. */
function parseRequest(body) {
  if (body === null || typeof body !== 'object' || Array.isArray(body)) {
    throw new RequestError(400, 'The body must be a JSON object')
  }
  const known = ['text', 'devices', 'language', 'voice', 'speed', 'volume']
  const unknown = Object.keys(body).filter((key) => !known.includes(key))
  if (unknown.length > 0) {
    throw new RequestError(400, `Unknown field: ${unknown.join(', ')}`)
  }
  const message = { text: nonEmptyString(body.text, 'text') }
  if (message.text.length > MAX_TEXT_LENGTH) {
    throw new RequestError(
      400,
      `text must not be longer than ${MAX_TEXT_LENGTH} characters`
    )
  }
  for (const name of ['language', 'voice']) {
    if (body[name] !== undefined) {
      message[name] = nonEmptyString(body[name], name)
    }
  }
  if (body.speed !== undefined) {
    message.speed = numberInRange(body, 'speed', 50, 200)
  }
  if (body.volume !== undefined) {
    message.volume = numberInRange(body, 'volume', 0, 100)
  }
  let devices = null // All of them
  if (body.devices !== undefined && body.devices !== 'all') {
    const list = Array.isArray(body.devices) ? body.devices : [body.devices]
    if (list.length === 0) {
      throw new RequestError(400, 'devices must not be empty')
    }
    devices = list.map((device) => nonEmptyString(device, 'devices'))
  }
  return { message, devices }
}

/** Sends messages to the devices and keeps track of what becomes of them. */
class Messenger {
  /**
   * @param put `(path, value, onUpdate) => Promise`, as `app.putSelfPath`
   */
  constructor(registry, put, deliveryTimeoutMs = DELIVERY_TIMEOUT_MS) {
    this.registry = registry
    this.put = put
    this.deliveryTimeoutMs = deliveryTimeoutMs
    this.history = new Map()
  }

  targets(wanted) {
    if (wanted === null) {
      const online = this.registry.list().filter((device) => device.online)
      if (online.length === 0) {
        throw new RequestError(503, 'No Outlook Guardian is online')
      }
      return online
    }
    const found = new Map()
    for (const idOrName of wanted) {
      const devices = this.registry.find(idOrName)
      if (devices.length === 0) {
        throw new RequestError(404, `Unknown device: ${idOrName}`)
      }
      devices.forEach((device) => found.set(device.id, device))
    }
    return [...found.values()]
  }

  /** Resolves once every device has accepted the message, or failed to. */
  async send(body) {
    const { message, devices } = parseRequest(body)
    const targets = this.targets(devices)
    const record = {
      id: randomUUID(),
      createdAt: new Date().toISOString(),
      message,
      devices: targets.map(({ id, name }) => ({ id, name, state: 'pending' }))
    }
    this.history.set(record.id, record)
    if (this.history.size > MAX_HISTORY) {
      this.history.delete(this.history.keys().next().value)
    }
    await Promise.all(
      targets.map(async ({ id, online }) => {
        if (!online) {
          this.progress(record.id, id, 'failed', 'offline')
          return
        }
        try {
          await this.deliver(`${PREFIX}.${id}.message`, {
            id: record.id,
            ...message
          })
          this.progress(record.id, id, 'sent')
        } catch (error) {
          this.progress(record.id, id, 'failed', error.message)
        }
      })
    )
    return record
  }

  /** Resolves once the device that owns the path has received the value. */
  deliver(path, value) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(
        () => reject(new Error('the device did not answer')),
        this.deliveryTimeoutMs
      )
      const onReply = (reply) => {
        if (!reply || reply.state === 'PENDING') {
          return
        }
        clearTimeout(timer)
        if (reply.statusCode === 200) {
          resolve()
        } else if (reply.statusCode === 400 || reply.statusCode === 405) {
          // No client publishes the path. The message of the server is
          // misleading here: it speaks of several sources, or of the path.
          reject(new Error('the device is not connected'))
        } else {
          reject(new Error(reply.message || `status ${reply.statusCode}`))
        }
      }
      this.put(path, value, onReply)
        .then(onReply)
        .catch((error) => {
          clearTimeout(timer)
          reject(error)
        })
    })
  }

  /** Take the news about a message, from the device or from its delivery. */
  progress(messageId, deviceId, state, reason) {
    const device = this.history
      .get(messageId)
      ?.devices.find(({ id }) => id === deviceId)
    if (!device || !Object.hasOwn(PROGRESS, state)) {
      return
    }
    // A device that was too slow to answer may still report the message.
    const late = device.state === 'failed' && state !== 'failed'
    if (PROGRESS[state] <= PROGRESS[device.state] && !late) {
      return
    }
    device.state = state
    delete device.reason
    if (reason) {
      device.reason = String(reason)
    }
  }

  /** The device has lost the messages it had not spoken yet. */
  deviceRestarted(deviceId) {
    for (const messageId of this.history.keys()) {
      this.progress(messageId, deviceId, 'failed', 'the device restarted')
    }
  }

  get(id) {
    return this.history.get(id)
  }

  /** The latest first */
  list() {
    return [...this.history.values()].reverse()
  }
}

module.exports = { Messenger, parseRequest, MAX_TEXT_LENGTH }
