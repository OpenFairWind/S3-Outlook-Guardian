'use strict'

const { randomUUID } = require('node:crypto')
const { RequestError } = require('./errors')

// The tests have a branch of their own, so that raising or clearing one never
// touches a real alarm, and a word in front that is heard and shown wherever
// the notification goes. Neither can be changed by the user.
const TEST_PREFIX = 'notifications.test.'
const TEST_LABEL = 'Test: '

const STATES = ['alert', 'warn', 'alarm', 'emergency']
const MAX_DEFINITIONS = 100
const MAX_MESSAGE_LENGTH = 300
const MAX_PATH_LENGTH = 100
const PATH = /^[A-Za-z0-9][A-Za-z0-9_-]*(\.[A-Za-z0-9][A-Za-z0-9_-]*)*$/
// These have a meaning in the data model of the server, or in JavaScript.
const RESERVED = [
  'value', 'values', 'meta', 'timestamp', 'method', 'constructor', 'prototype'
]

/** Check a definition. The path may be given with or without its prefix. */
function parseDefinition(body) {
  if (body === null || typeof body !== 'object' || Array.isArray(body)) {
    throw new RequestError(400, 'The body must be a JSON object')
  }
  const known = ['path', 'state', 'message', 'sound']
  const unknown = Object.keys(body).filter((key) => !known.includes(key))
  if (unknown.length > 0) {
    throw new RequestError(400, `Unknown field: ${unknown.join(', ')}`)
  }
  const { state, sound = true } = body
  if (typeof body.path !== 'string') {
    throw new RequestError(400, 'path must be a string')
  }
  const path = body.path.trim().replace(/^notifications\.(test\.)?/, '')
  if (
    path.length > MAX_PATH_LENGTH ||
    !PATH.test(path) ||
    path.split('.').some((part) => RESERVED.includes(part))
  ) {
    throw new RequestError(
      400,
      `path must be words of letters, digits, "-" and "_", separated by dots, of at most ${MAX_PATH_LENGTH} characters and without ${RESERVED.join(', ')}`
    )
  }
  if (!STATES.includes(state)) {
    throw new RequestError(400, `state must be one of ${STATES.join(', ')}`)
  }
  if (typeof body.message !== 'string' || body.message.trim() === '') {
    throw new RequestError(400, 'message must be a non-empty string')
  }
  const message = body.message.trim()
  if (message.length > MAX_MESSAGE_LENGTH) {
    throw new RequestError(
      400,
      `message must not be longer than ${MAX_MESSAGE_LENGTH} characters`
    )
  }
  if (typeof sound !== 'boolean') {
    throw new RequestError(400, 'sound must be true or false')
  }
  return { path, state, message, sound }
}

/** Notifications defined by an administrator, to be raised as a test. */
class TestNotifications {
  /**
   * @param lookup `(path) => value` of a notification on the server
   * @param publish `(path, value)`, sets a notification on the server
   * @param onChange called when the definitions have to be saved
   */
  constructor({ lookup, publish, onChange = () => {} }) {
    this.lookup = lookup
    this.publish = publish
    this.onChange = onChange
    this.definitions = new Map()
  }

  isRaised({ path }) {
    return STATES.includes(this.lookup(TEST_PREFIX + path)?.state)
  }

  describe(definition) {
    return {
      ...definition,
      key: TEST_PREFIX + definition.path,
      announced: TEST_LABEL + definition.message,
      raised: this.isRaised(definition)
    }
  }

  list() {
    return [...this.definitions.values()]
      .sort((a, b) => a.path.localeCompare(b.path))
      .map((definition) => this.describe(definition))
  }

  find(id) {
    const definition = this.definitions.get(id)
    if (!definition) {
      throw new RequestError(404, 'Unknown test notification')
    }
    return definition
  }

  /** With one path for two of them, clearing one would clear the other. */
  checkPathIsFree(path, id) {
    for (const other of this.definitions.values()) {
      if (other.path === path && other.id !== id) {
        throw new RequestError(409, `There is already a test with the path ${path}`)
      }
    }
  }

  create(body) {
    const definition = { id: randomUUID(), ...parseDefinition(body) }
    this.checkPathIsFree(definition.path, definition.id)
    if (this.definitions.size >= MAX_DEFINITIONS) {
      throw new RequestError(409, `There are already ${MAX_DEFINITIONS} tests`)
    }
    this.definitions.set(definition.id, definition)
    this.onChange()
    return this.describe(definition)
  }

  /** Replaces the definition. If it is raised it is cleared first. */
  update(id, body) {
    const previous = this.find(id)
    const definition = { id, ...parseDefinition(body) }
    this.checkPathIsFree(definition.path, id)
    this.clearIfRaised(previous)
    this.definitions.set(id, definition)
    this.onChange()
    return this.describe(definition)
  }

  /** Nobody could clear it any more, so it is cleared first. */
  remove(id) {
    this.clearIfRaised(this.find(id))
    this.definitions.delete(id)
    this.onChange()
  }

  raise(id) {
    const definition = this.find(id)
    // An acknowledged notification would stay silent if it was only sent again.
    if (this.isRaised(definition)) {
      throw new RequestError(409, 'The test is already raised. Clear it first.')
    }
    this.publish(TEST_PREFIX + definition.path, {
      state: definition.state,
      method: definition.sound ? ['visual', 'sound'] : ['visual'],
      message: TEST_LABEL + definition.message
    })
    return this.describe(definition)
  }

  clear(id) {
    const definition = this.find(id)
    this.clearIfRaised(definition)
    return this.describe(definition)
  }

  clearIfRaised(definition) {
    if (this.isRaised(definition)) {
      this.publish(TEST_PREFIX + definition.path, {
        state: 'normal',
        method: [],
        message: `${TEST_LABEL}over`
      })
    }
  }

  clearAll() {
    this.definitions.forEach((definition) => this.clearIfRaised(definition))
  }

  toJSON() {
    return { definitions: [...this.definitions.values()] }
  }

  restore(saved) {
    for (const { id, ...rest } of saved.definitions) {
      this.definitions.set(String(id), { id: String(id), ...parseDefinition(rest) })
    }
  }
}

module.exports = { TestNotifications, parseDefinition, MAX_DEFINITIONS }
