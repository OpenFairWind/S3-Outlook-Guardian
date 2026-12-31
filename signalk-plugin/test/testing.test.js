'use strict'

const assert = require('node:assert/strict')
const fs = require('node:fs')
const os = require('node:os')
const path = require('node:path')
const { test } = require('node:test')
const { TestNotifications, parseDefinition, MAX_DEFINITIONS } = require('../lib/testing')
const createPlugin = require('..')

const BILGE = { path: 'bilge', state: 'alarm', message: 'Bilge water level high' }
const KEY = 'notifications.test.bilge'

function setUp() {
  const server = new Map()
  const sent = []
  let changes = 0
  const tests = new TestNotifications({
    lookup: (key) => server.get(key),
    publish: (key, value) => {
      sent.push([key, value])
      server.set(key, value)
    },
    onChange: () => changes++
  })
  return { tests, server, sent, changes: () => changes }
}

test('definitions are checked', () => {
  assert.deepEqual(parseDefinition({ ...BILGE, message: ' Hi ' }), {
    ...BILGE,
    message: 'Hi',
    sound: true
  })
  for (const given of ['a.b-c', 'notifications.a.b-c', ' notifications.test.a.b-c ']) {
    assert.equal(parseDefinition({ ...BILGE, path: given }).path, 'a.b-c')
  }
  for (const body of [
    undefined,
    null,
    [],
    {},
    { ...BILGE, path: 5 },
    ...['', '.', 'a.', 'a..b', 'a b', 'a.*', '__proto__', 'a.constructor', 'bilge.method',
      'x.value', 'x'.repeat(101)].map((given) => ({ ...BILGE, path: given })),
    { ...BILGE, state: 'normal' },
    { ...BILGE, state: 'toString' },
    { ...BILGE, message: ' ' },
    { ...BILGE, message: 'x'.repeat(301) },
    { ...BILGE, sound: 'yes' },
    { ...BILGE, method: [] }
  ]) {
    assert.throws(() => parseDefinition(body), { statusCode: 400 }, JSON.stringify(body))
  }
})

test('a test is created, changed and deleted', () => {
  const { tests, sent, changes } = setUp()
  const { id, ...created } = tests.create(BILGE)
  assert.deepEqual(created, {
    ...BILGE,
    sound: true,
    key: KEY,
    announced: 'Test: Bilge water level high',
    raised: false
  })
  tests.create({ ...BILGE, path: 'anchor' })
  assert.deepEqual(tests.list().map((entry) => entry.path), ['anchor', 'bilge'])
  assert.throws(() => tests.create(BILGE), { statusCode: 409 })
  assert.throws(() => tests.update(id, { ...BILGE, path: 'anchor' }), { statusCode: 409 })
  assert.equal(tests.update(id, { ...BILGE, state: 'warn' }).state, 'warn')
  tests.remove(id)
  for (const act of ['remove', 'raise', 'clear']) {
    assert.throws(() => tests[act](id), { statusCode: 404 })
  }
  assert.throws(() => tests.update(id, BILGE), { statusCode: 404 })
  assert.equal(changes(), 4)
  assert.deepEqual(sent, []) // Nothing was raised, so nothing to clear
})

test('there is a limit to the tests', () => {
  const { tests } = setUp()
  for (let i = 0; i < MAX_DEFINITIONS; i++) {
    tests.create({ ...BILGE, path: `t${i}` })
  }
  assert.throws(() => tests.create(BILGE), { statusCode: 409 })
})

test('a raised test says that it is one', () => {
  const { tests, sent } = setUp()
  const { id } = tests.create(BILGE)
  assert.equal(tests.raise(id).raised, true)
  assert.deepEqual(sent, [
    [KEY, { state: 'alarm', method: ['visual', 'sound'], message: 'Test: Bilge water level high' }]
  ])
  assert.throws(() => tests.raise(id), { statusCode: 409 })
  assert.equal(tests.clear(id).raised, false)
  assert.equal(sent.at(-1)[1].state, 'normal')
  tests.clear(id) // Nothing to do
  assert.equal(sent.length, 2)
  tests.update(id, { ...BILGE, sound: false })
  tests.raise(id)
  assert.deepEqual(sent.at(-1)[1].method, ['visual'])
})

test('a raised test is not left behind', () => {
  const { tests, server } = setUp()
  const { id } = tests.create(BILGE)
  tests.raise(id)
  // Not cleared by a change that is refused
  assert.throws(() => tests.update(id, { ...BILGE, state: 'x' }), { statusCode: 400 })
  assert.equal(server.get(KEY).state, 'alarm')
  assert.equal(tests.update(id, { ...BILGE, path: 'other' }).raised, false)
  assert.equal(server.get(KEY).state, 'normal')
  tests.raise(id)
  tests.remove(id)
  assert.equal(server.get('notifications.test.other').state, 'normal')
})

test('the plugin keeps the definitions, clears on stop, and leaves the routes to admins', (t) => {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'og-'))
  t.after(() => fs.rmSync(directory, { recursive: true }))
  const server = new Map()
  const app = {
    setPluginStatus() {},
    error: (error) => assert.fail(error),
    getDataDirPath: () => directory,
    getSelfPath: (key) => ({ value: server.get(key) }),
    handleMessage: (id, { updates }) => {
      assert.equal(id, 'outlook-guardian')
      updates[0].values.forEach(({ path: key, value }) => server.set(key, value))
    },
    subscriptionmanager: { subscribe() {} }
  }
  const plugin = createPlugin(app)
  const routes = {}
  const add = (method) => (route, handle) => (routes[`${method} ${route}`] = handle)
  const methods = { get: add('get'), post: add('post'), put: add('put'), delete: add('delete') }
  const lowered = []
  plugin.registerWithRouter({
    ...methods,
    access: () => {
      const note = (route) => lowered.push(route)
      return { get: note, post: note, put: note, delete: note }
    }
  })
  // Without an access level the server asks for an administrator.
  assert.deepEqual(Object.keys(routes), [
    'get /test-notifications',
    'post /test-notifications',
    'put /test-notifications/:id',
    'delete /test-notifications/:id',
    'post /test-notifications/:id/raise',
    'post /test-notifications/:id/clear'
  ])
  assert.equal(lowered.some((route) => route.includes('test')), false)

  const call = (route, id, body) => {
    const res = {
      code: 200,
      status(code) { this.code = code; return this },
      json(answer) { this.body = answer },
      end() {}
    }
    routes[route]({ params: { id }, body }, res)
    return res
  }
  assert.equal(call('get /test-notifications').code, 503)
  plugin.start({})
  const created = call('post /test-notifications', undefined, BILGE)
  assert.equal(created.code, 201)
  const { id } = created.body
  assert.equal(call('post /test-notifications/:id/raise', id).body.raised, true)
  plugin.stop()
  assert.equal(server.get(KEY).state, 'normal')
  plugin.start({})
  assert.deepEqual(call('get /test-notifications').body, [{ ...created.body, raised: false }])
  assert.equal(call('delete /test-notifications/:id', id).code, 204)
  assert.equal(call('delete /test-notifications/:id', id).code, 404)
  plugin.stop()
})
