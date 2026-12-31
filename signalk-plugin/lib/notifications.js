'use strict'

const { randomUUID } = require('node:crypto')
const { PREFIX } = require('./devices')
const { RequestError } = require('./errors')

const MAX_ENTRIES = 100 // Per device
const REPORT_TIMEOUT_MS = 5000
const MAX_MUTE_S = 24 * 3600 // As in the firmware

// The states in which the alarm condition still exists
const RAISED = ['ACTIVE', 'SNOOZED', 'SILENCED', 'ACK']

// Some notifications carry a reading, such as a depth, in their message. A new
// reading is not a new notification, or it would soon fill the log.
const withoutNumbers = (text) => text.replace(/\d+([.,]\d+)?/g, '#')

const isSame = (entry, reported) =>
  entry !== undefined &&
  entry.key === reported.key &&
  entry.state === reported.state &&
  withoutNumbers(entry.message) === withoutNumbers(reported.message)

const newestOf = ({ entries }, key) =>
  entries.findLast((entry) => entry.key === key)

const newDevice = () => ({
  entries: [],
  last: null,
  reports: false,
  listed: false,
  list: null
})

/**
 * What the device has said: null if nothing yet, undefined if its firmware is
 * too old to tell
 */
const spokenFromDevice = (spoken) =>
  spoken && typeof spoken === 'object'
    ? {
        text: String(spoken.text ?? ''),
        language: String(spoken.language ?? ''),
        translation: String(spoken.translation ?? ''),
        ...(spoken.reason ? { reason: String(spoken.reason) } : {})
      }
    : spoken === null
      ? null
      : undefined

const fromDevice = ({ source, key, state, status, message, spoken }) => ({
  source: String(source ?? ''),
  key: String(key ?? ''),
  state: String(state ?? ''),
  status: String(status ?? ''),
  message: String(message ?? ''),
  spoken: spokenFromDevice(spoken)
})

/** Bring an entry up to date. Returns whether that has changed anything. */
function refresh(entry, reported) {
  // A device that has just reconnected has yet to speak the alarm again. What
  // it said before still counts, unless the message is another one.
  const spoken =
    reported.spoken ||
    (entry.message === reported.message && entry.spoken) ||
    reported.spoken
  const before = JSON.stringify(entry)
  Object.assign(entry, reported, { spoken })
  return JSON.stringify(entry) !== before
}

const isEntry = (entry) =>
  entry !== null &&
  typeof entry === 'object' &&
  ['id', 'source', 'key', 'state', 'status', 'message', 'raisedAt'].every(
    (name) => typeof entry[name] === 'string'
  )

/** The state of a value on the server, in the spelling the device reports */
const stateOf = (value) =>
  value?.state === 'warning' ? 'warn' : value?.state

/** The status of a notification according to its value on the server */
function serverStatus(entry, value) {
  if (!value || ['normal', 'nominal', undefined].includes(value.state)) {
    return 'CLEARED'
  }
  if (stateOf(value) !== entry.state) {
    return 'REPLACED'
  }
  const { method, status } = value
  if (status?.acknowledged || (Array.isArray(method) && method.length === 0)) {
    return 'ACK'
  }
  if (status?.silenced || (Array.isArray(method) && !method.includes('sound'))) {
    return 'SILENCED'
  }
  return 'ACTIVE'
}

/** Whether a notification asks for no sound, without having been silenced */
const asksForNoSound = (value) =>
  Array.isArray(value?.method) &&
  value.method.length > 0 &&
  !value.method.includes('sound') &&
  !value.status?.silenced

/**
 * The notifications each device has received, from the list of its alarms. Older
 * firmware has no such list, only the `latest` one in its status.
 */
class NotificationLog {
  /**
   * @param isOnline `(deviceId) => boolean`
   * @param lookup `(path) => value` of a notification on the server
   * @param put `(path, value) => Promise`, as `app.putSelfPath`
   * @param deliver `(path, value) => Promise`, resolved once the device that
   *   owns the path has received the value
   * @param onChange called when there is something new to save
   */
  constructor({
    isOnline,
    lookup,
    put,
    deliver,
    onChange = () => {},
    now = Date.now,
    reportTimeoutMs = REPORT_TIMEOUT_MS
  }) {
    this.isOnline = isOnline
    this.lookup = lookup
    this.put = put
    this.deliver = deliver
    this.onChange = onChange
    this.now = now
    // By device id: the `entries`, the oldest first; the `last` one the device
    // has reported, which may have been deleted from them; and whether the
    // device still `reports` it, which it does not after a restart. `listed`
    // tells whether the device lists all its alarms, and `list` is the one
    // being received.
    this.devices = new Map()
    this.reportTimeoutMs = reportTimeoutMs
    // The devices whose firmware can mute, by id
    this.muters = new Set()
    // Those who wait for a device to report that it has muted
    this.waiting = new Set()
  }

  /** Take the status of a device. */
  update(deviceId, status, timestamp) {
    if (status === null || typeof status !== 'object') {
      return
    }
    const { latest, alarms } = status
    if (!latest || typeof latest !== 'object') {
      if (this.devices.has(deviceId)) {
        const device = this.devices.get(deviceId)
        device.reports = false
        device.listed = alarms?.listed === true
      }
      return
    }
    const device = this.device(deviceId)
    device.reports = true
    device.listed = alarms?.listed === true
    const reported = fromDevice(latest)
    if (device.listed) {
      // Only needed for one that was raised and cleared between two lists.
      const { last } = device
      device.last = { id: '', ...reported, raisedAt: this.time(timestamp) }
      const newest = newestOf(device, reported.key)
      if (
        reported.status === 'CLEARED' &&
        !(last && isSame(last, reported)) &&
        !isSame(newest, reported)
      ) {
        this.add(deviceId, reported, timestamp)
      } else if (
        reported.spoken &&
        isSame(newest, reported) &&
        newest.message === reported.message &&
        // Raised again, and not in the list yet: not what was said before
        (newest.status !== 'CLEARED' || reported.status === 'CLEARED') &&
        refresh(newest, { ...reported, status: newest.status })
      ) {
        // It may clear before the next list, right after it was spoken.
        this.onChange()
      }
      return
    }
    const { last } = device
    const same = last !== null && isSame(last, reported)
    const raisedAgain =
      reported.status !== 'CLEARED' &&
      (last?.status === 'CLEARED' || !device.entries.includes(last))
    if (same && !raisedAgain) {
      if (refresh(last, reported)) {
        this.onChange()
      }
      return
    }
    device.last = this.add(deviceId, reported, timestamp)
  }

  device(deviceId) {
    if (!this.devices.has(deviceId)) {
      this.devices.set(deviceId, newDevice())
    }
    return this.devices.get(deviceId)
  }

  /** The server replays the last values it knows when the plugin starts. */
  time(timestamp) {
    const time = Date.parse(timestamp)
    return new Date(
      Number.isNaN(time) ? this.now() : Math.min(time, this.now())
    ).toISOString()
  }

  add(deviceId, reported, timestamp) {
    const { entries } = this.device(deviceId)
    const entry = { id: randomUUID(), ...reported, raisedAt: this.time(timestamp) }
    entries.push(entry)
    if (entries.length > MAX_ENTRIES) {
      // The oldest goes, but not while it is raised.
      const oldest = entries.findIndex(
        (candidate) => !this.describe(deviceId, candidate).current
      )
      entries.splice(Math.max(oldest, 0), 1)
    }
    this.onChange()
    return entry
  }

  /** Take a page of the list of all the alarms raised on a device. */
  alarmsReported(deviceId, { seq, page, pages, alarms }, timestamp) {
    if (!Array.isArray(alarms)) {
      return
    }
    const device = this.device(deviceId)
    if (page === 0) {
      device.list = { seq, pages: 0, alarms: [] }
    }
    const { list } = device
    if (!list || list.seq !== seq || list.pages !== page) {
      device.list = null // One was lost: the device sends them again
      return
    }
    list.pages++
    list.alarms.push(...alarms)
    if (list.pages < pages) {
      return
    }
    device.list = null
    this.setAlarms(deviceId, list.alarms.filter(Boolean).map(fromDevice), timestamp)
  }

  setAlarms(deviceId, alarms, timestamp) {
    const device = this.device(deviceId)
    const raised = new Set(alarms.map(({ key }) => key))
    for (const entry of device.entries) {
      if (entry.status !== 'CLEARED' && !raised.has(entry.key)) {
        const status =
          newestOf(device, entry.key) === entry ? 'CLEARED' : 'REPLACED'
        if (entry.status !== status) {
          entry.status = status
          this.onChange()
        }
      }
    }
    for (const reported of alarms) {
      const entry = newestOf(device, reported.key)
      if (reported.status === 'CLEARED') {
        // Listed for a while if it was spoken after it had cleared. It is not
        // a new one, and may have been deleted.
        if (isSame(entry, reported) && refresh(entry, reported)) {
          this.onChange()
        }
      } else if (!isSame(entry, reported) || entry.status === 'CLEARED') {
        this.add(deviceId, reported, timestamp)
      } else if (refresh(entry, reported)) {
        this.onChange()
      }
    }
  }

  /**
   * An older device only tells about its latest notification, and one that is
   * offline about none. What has become of the others, which may well be raised
   * still, is known to the server.
   */
  statusOf(deviceId, entry) {
    const device = this.devices.get(deviceId)
    const { last, reports, listed } = device
    if (listed && this.isOnline(deviceId)) {
      return entry.status === 'CLEARED' || newestOf(device, entry.key) === entry
        ? entry.status
        : 'REPLACED'
    }
    if (entry === last && reports && this.isOnline(deviceId)) {
      return entry.status
    }
    if (entry.status === 'CLEARED' && entry !== last) {
      return 'CLEARED'
    }
    if (newestOf(device, entry.key) !== entry) {
      return 'REPLACED'
    }
    // A device drops its NMEA 2000 alarms when it connects to the server.
    return entry.source === 'signalk'
      ? serverStatus(entry, this.lookup(entry.key))
      : 'CLEARED'
  }

  /** Whether any device keeps this notification quiet for a time */
  isMuted(key) {
    return [...this.devices].some(([id, device]) => {
      const entry = newestOf(device, key)
      return (
        entry !== undefined &&
        (Date.parse(entry.mutedUntil) > this.now() ||
          this.statusOf(id, entry) === 'SNOOZED')
      )
    })
  }

  describe(deviceId, entry) {
    const status = this.statusOf(deviceId, entry)
    const { mutedUntil, ...rest } = entry
    const muted =
      ['SNOOZED', 'SILENCED'].includes(status) &&
      Date.parse(mutedUntil) > this.now()
    // A mute removes the sound from the notification too, for all the devices.
    const visualOnly =
      status === 'SILENCED' &&
      entry.source === 'signalk' &&
      asksForNoSound(this.lookup(entry.key)) &&
      !this.isMuted(entry.key)
    return {
      ...rest,
      ...(muted ? { mutedUntil } : {}),
      ...(visualOnly ? { visualOnly } : {}),
      device: deviceId,
      status,
      current: RAISED.includes(status)
    }
  }

  /** The latest first, of one device or of all of them */
  list(deviceId) {
    return [...this.devices]
      .filter(([id]) => deviceId === undefined || id === deviceId)
      .flatMap(([id, { entries }]) =>
        entries.map((entry) => this.describe(id, entry)).reverse()
      )
  }

  find(id) {
    for (const [deviceId, { entries }] of this.devices) {
      const entry = entries.find((candidate) => candidate.id === id)
      if (entry) {
        return this.describe(deviceId, entry)
      }
    }
    throw new RequestError(404, 'Unknown notification')
  }

  /** Delete a previous notification. */
  remove(id) {
    const { device, current } = this.find(id)
    if (current) {
      throw new RequestError(409, 'The notification is still raised')
    }
    const log = this.devices.get(device)
    log.entries = log.entries.filter((entry) => entry.id !== id)
    this.onChange()
  }

  /** Delete all the previous notifications of a device. */
  clear(deviceId) {
    const log = this.devices.get(deviceId)
    if (log) {
      log.entries = log.entries.filter(
        (entry) => this.describe(deviceId, entry).current
      )
      this.onChange()
    }
  }

  /** Stop the sound for good, on all the devices. */
  async acknowledge(id) {
    const notification = this.find(id)
    if (notification.status !== 'ACK') {
      await this.indicate(notification, [])
    }
    return this.find(id)
  }

  /**
   * Stop the sound for the time set on the device. It is the device that ends
   * it, so it has to be online and to agree.
   */
  async mute(id) {
    const { device, current, source, key, state, status } = this.find(id)
    if (status === 'SNOOZED' || status === 'SILENCED') {
      return this.find(id)
    }
    if (status === 'ACK') {
      throw new RequestError(409, 'The notification is already acknowledged')
    }
    this.checkRaised({ current, source, key })
    if (!this.isOnline(device)) {
      throw new RequestError(503, 'The device is offline')
    }
    if (!this.muters.has(device)) {
      throw new RequestError(409, 'The device needs newer firmware to mute')
    }
    const report = this.reportOf(device, key)
    try {
      await this.deliver(`${PREFIX}.${device}.mute`, { path: key, state })
    } catch (error) {
      report.cancel()
      throw new RequestError(502, error.message)
    }
    const { seconds, reason } = await report.promise
    if (!(seconds > 0)) {
      throw new RequestError(409, String(reason || 'The device did not mute it'))
    }
    return this.find(id)
  }

  /** The next report of a device about muting this notification */
  reportOf(deviceId, path) {
    const waiter = { deviceId, path }
    let timer
    const cancel = () => {
      clearTimeout(timer)
      this.waiting.delete(waiter)
    }
    const promise = new Promise((resolve, reject) => {
      waiter.resolve = (report) => {
        cancel()
        resolve(report)
      }
      timer = setTimeout(() => {
        cancel()
        reject(new RequestError(502, 'The device did not confirm'))
      }, this.reportTimeoutMs)
    })
    // Waited for only after the delivery, which may take longer than this.
    promise.catch(() => {})
    this.waiting.add(waiter)
    return { promise, cancel }
  }

  /** Take a report of a device: which notification it has muted, if any. */
  muteReported(deviceId, report, timestamp) {
    this.muters.add(deviceId)
    const { path, seconds } = report
    if (typeof path !== 'string') {
      return // Only tells that the device can mute
    }
    const entry = this.devices
      .get(deviceId)
      ?.entries.findLast(({ key }) => key === path)
    if (entry && Number.isFinite(seconds) && seconds > 0 && seconds <= MAX_MUTE_S) {
      // The server replays the last report when the plugin starts.
      const time = Date.parse(timestamp)
      const from = Number.isNaN(time) ? this.now() : Math.min(time, this.now())
      entry.mutedUntil = new Date(from + seconds * 1000).toISOString()
      this.onChange()
    }
    for (const waiter of [...this.waiting]) {
      if (waiter.deviceId === deviceId && waiter.path === path) {
        waiter.resolve(report)
      }
    }
  }

  checkRaised({ current, source, key }) {
    if (!current) {
      throw new RequestError(409, 'The notification is no longer raised')
    }
    if (source !== 'signalk' || !key.startsWith('notifications.')) {
      throw new RequestError(409, 'Only the device can silence this notification')
    }
  }

  /** Do what the button of a device does: set the `method`. */
  async indicate({ current, source, key, state }, method) {
    this.checkRaised({ current, source, key })
    // The device may not have reported yet that it has got worse.
    if (stateOf(this.lookup(key)) !== state) {
      throw new RequestError(409, 'The notification has just changed')
    }
    const reply = await this.put(`${key}.method`, method)
    if (reply?.statusCode !== 200) {
      throw new RequestError(
        502,
        reply?.message || 'The server refused to change the notification'
      )
    }
  }

  toJSON() {
    return {
      devices: [...this.devices].map(([id, { entries, last }]) => ({
        id,
        entries,
        last
      }))
    }
  }

  restore(saved) {
    for (const { id, entries, last } of saved.devices) {
      const valid = entries.filter(isEntry)
      this.devices.set(String(id), {
        ...newDevice(),
        entries: valid,
        last:
          valid.find((entry) => entry.id === last?.id) ||
          (isEntry(last) ? last : null)
      })
    }
  }
}

module.exports = { NotificationLog, MAX_ENTRIES }
