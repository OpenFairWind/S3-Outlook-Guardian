'use strict'

const assert = require('node:assert/strict')
const { test } = require('node:test')
const { DeviceRegistry } = require('../lib/devices')
const { Messenger, parseRequest } = require('../lib/messages')
const createPlugin = require('..')

const STATUS = { name: 'saloon', uptime: 100, languages: ['en-US'] }

function registryWith(...devices) {
  const registry = new DeviceRegistry(45000)
  devices.forEach(([id, name]) => registry.update(id, { ...STATUS, name }))
  return registry
}

const accept = async (path, value, onUpdate) => {
  setImmediate(onUpdate, { state: 'COMPLETED', statusCode: 200 })
  return { state: 'PENDING', statusCode: 202 }
}

test('a device goes offline when its status gets old', () => {
  let now = Date.parse('2026-01-01T00:01:00Z')
  const registry = new DeviceRegistry(45000, () => now)
  registry.update('og1', STATUS, '2026-01-01T00:00:50Z')
  registry.update('og2', STATUS, '2026-01-01T00:00:00Z') // Replayed, old
  assert.equal(registry.describe('og1').online, true)
  assert.equal(registry.describe('og2').online, false)
  now += 60000
  assert.equal(registry.describe('og1').online, false)
})

test('a shorter uptime is a restart', () => {
  const registry = registryWith(['og1', 'saloon'])
  assert.equal(registry.update('og1', { ...STATUS, uptime: 200 }), false)
  assert.equal(registry.update('og1', { ...STATUS, uptime: 5 }), true)
})

test('requests are checked', () => {
  assert.deepEqual(
    parseRequest({
      text: ' Hi ',
      devices: 'og1',
      language: 'it-IT',
      voice: 'Deep',
      speed: 120,
      volume: 0
    }),
    {
      message: { text: 'Hi', language: 'it-IT', voice: 'Deep', speed: 120, volume: 0 },
      devices: ['og1']
    }
  )
  assert.equal(parseRequest({ text: 'Hi', devices: 'all' }).devices, null)
  for (const body of [
    undefined,
    null,
    [],
    {},
    { text: ' ' },
    { text: 5 },
    { text: 'x'.repeat(501) },
    { text: 'Hi', speed: 49 },
    { text: 'Hi', speed: '100' },
    { text: 'Hi', volume: 101 },
    { text: 'Hi', voice: '' },
    { text: 'Hi', devices: [] },
    { text: 'Hi', devices: [1] },
    { text: 'Hi', volum: 10 }
  ]) {
    assert.throws(() => parseRequest(body), { statusCode: 400 }, JSON.stringify(body))
  }
})

test('a message goes to the devices asked for', async () => {
  const registry = registryWith(['og1', 'saloon'], ['og2', 'helm'], ['og3', 'helm'])
  const paths = []
  const messenger = new Messenger(registry, (path, ...rest) => {
    paths.push(path)
    return accept(path, ...rest)
  })
  const reached = async (devices) => {
    paths.length = 0
    await messenger.send({ text: 'Hi', devices })
    return paths.map((path) => path.split('.')[1]).sort()
  }
  assert.deepEqual(await reached(undefined), ['og1', 'og2', 'og3'])
  assert.deepEqual(await reached('og1'), ['og1'])
  assert.deepEqual(await reached('helm'), ['og2', 'og3'])
  assert.deepEqual(await reached(['helm', 'og2']), ['og2', 'og3'])
  await assert.rejects(reached('galley'), { statusCode: 404 })
  assert.equal(paths.length, 0)
})

test('nobody online is an error', async () => {
  const messenger = new Messenger(new DeviceRegistry(45000), accept)
  await assert.rejects(messenger.send({ text: 'Hi' }), { statusCode: 503 })
})

test('the progress of a message only moves forward', async () => {
  const messenger = new Messenger(registryWith(['og1', 'saloon']), accept)
  const { id } = await messenger.send({ text: 'Hi' })
  const state = () => messenger.get(id).devices[0].state
  assert.equal(state(), 'sent')
  messenger.progress(id, 'og1', 'speaking')
  messenger.progress(id, 'og1', 'queued')
  assert.equal(state(), 'speaking')
  messenger.progress(id, 'og1', 'constructor')
  messenger.progress(id, 'og2', 'spoken')
  assert.equal(state(), 'speaking')
  messenger.progress(id, 'og1', 'spoken')
  messenger.deviceRestarted('og1')
  assert.equal(state(), 'spoken')
})

test('a restart fails the messages not spoken yet', async () => {
  const messenger = new Messenger(registryWith(['og1', 'saloon']), accept)
  const { id } = await messenger.send({ text: 'Hi' })
  messenger.deviceRestarted('og1')
  assert.equal(messenger.get(id).devices[0].state, 'failed')
})

test('one device failing does not stop the others', async () => {
  const registry = registryWith(['og1', 'a'], ['og2', 'b'], ['og3', 'c'], ['og5', 'e'])
  registry.update('og4', { ...STATUS, name: 'd' }, '2020-01-01T00:00:00Z')
  const messenger = new Messenger(
    registry,
    async (path, value, onUpdate) => {
      if (path.includes('og1')) throw new Error('no spark found')
      if (path.includes('og2')) return { state: 'PENDING' } // Never answers
      if (path.includes('og5')) {
        return { state: 'COMPLETED', statusCode: 400, message: 'multiple' }
      }
      return accept(path, value, onUpdate)
    },
    20
  )
  const record = await messenger.send({ text: 'Hi', devices: ['og1', 'og2', 'og3', 'og4', 'og5'] })
  assert.deepEqual(
    record.devices.map(({ state, reason }) => [state, reason]),
    [
      ['failed', 'no spark found'],
      ['failed', 'the device did not answer'],
      ['sent', undefined],
      ['failed', 'offline'],
      ['failed', 'the device is not connected']
    ]
  )
  // It was only slow.
  messenger.progress(record.id, 'og2', 'queued')
  assert.deepEqual(record.devices[1], { id: 'og2', name: 'b', state: 'queued' })
})

test('the plugin follows the deltas and sets the access levels', () => {
  let onDelta
  const routes = []
  const plugin = createPlugin({
    setPluginStatus() {},
    error() {},
    subscriptionmanager: {
      subscribe(subscription, unsubscribes, onError, callback) {
        onDelta = callback
      }
    }
  })
  const adminOnly = () => {} // Tested in testing.test.js
  plugin.registerWithRouter({
    get: adminOnly,
    post: adminOnly,
    put: adminOnly,
    delete: adminOnly,
    access: (level) => {
      const add = (method) => (path, handle) => routes.push({ level, method, path, handle })
      return { get: add('get'), post: add('post'), delete: add('delete') }
    }
  })
  assert.deepEqual(
    routes.filter(({ level }) => level === 'readwrite').map(({ method, path }) => method + path),
    [
      'post/messages',
      'delete/notifications',
      'delete/notifications/:id',
      'post/notifications/:id/acknowledge',
      'post/notifications/:id/mute'
    ]
  )
  const get = () => {
    const res = {
      status(code) { this.code = code; return this },
      json(body) { this.body = body }
    }
    routes[0].handle({}, res)
    return res
  }
  assert.equal(get().code, 503) // Not started
  plugin.start({})
  onDelta({
    updates: [
      { meta: [] },
      {
        values: [
          { path: 'outlookGuardian.og1.status', value: STATUS },
          { path: 'outlookGuardian.og1.message', value: { id: null, state: 'idle' } },
          { path: 'outlookGuardian.og2.status', value: null }
        ]
      }
    ]
  })
  assert.deepEqual(get().body.map(({ id }) => id), ['og1'])
  plugin.stop()
  assert.equal(get().code, 503)
})
