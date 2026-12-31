'use strict'

const assert = require('node:assert/strict')
const fs = require('node:fs')
const os = require('node:os')
const { join } = require('node:path')
const { test } = require('node:test')
const { NotificationLog, MAX_ENTRIES } = require('../lib/notifications')
const { LogFile } = require('../lib/storage')

const BILGE = {
  source: 'signalk',
  key: 'notifications.bilge',
  state: 'alarm',
  status: 'ACTIVE',
  message: 'Bilge water high'
}
const DEPTH = { ...BILGE, key: 'notifications.depth', state: 'warn', message: 'Depth 3.2 m' }

/** A log together with the notifications on the server and the PUTs to it */
function setup() {
  const it = { server: {}, puts: [], delivered: [], online: true, reply: { statusCode: 200 }, changes: 0 }
  it.log = new NotificationLog({
    isOnline: () => it.online,
    lookup: (path) => it.server[path],
    put: async (path, value) => {
      it.puts.push([path, value])
      return it.reply
    },
    deliver: async (path, value) => {
      it.delivered.push([path, value])
      it.answer?.(value)
    },
    reportTimeoutMs: 20,
    onChange: () => it.changes++
  })
  it.report = (latest, id = 'og1') => it.log.update(id, { latest })
  it.shown = () => it.log.list('og1').map(({ message, status }) => `${message}: ${status}`)
  return it
}

test('the log has one entry per notification, the latest first', () => {
  const { report, shown } = setup()
  report(undefined)
  report(BILGE)
  report(BILGE)
  report({ ...BILGE, status: 'CLEARED' })
  report(DEPTH)
  report({ ...DEPTH, message: 'Depth 2.9 m' })
  assert.deepEqual(shown(), ['Depth 2.9 m: ACTIVE', 'Bilge water high: CLEARED'])
  report({ ...DEPTH, state: 'alarm', message: 'Depth 1 m' })
  assert.deepEqual(shown().slice(0, 2), ['Depth 1 m: ACTIVE', 'Depth 2.9 m: REPLACED'])
})

test('a state may be spelled "warning" on the server', async () => {
  const it = setup()
  it.server[DEPTH.key] = { state: 'warning', message: DEPTH.message, method: ['sound'] }
  it.report(DEPTH)
  await it.log.acknowledge(it.log.list()[0].id)
  assert.equal(it.puts.length, 1)
  it.online = false
  assert.deepEqual(it.shown(), ['Depth 3.2 m: ACTIVE'])
})

test('a notification raised again is a new entry', () => {
  const { report, shown } = setup()
  report(BILGE)
  report({ ...BILGE, status: 'CLEARED' })
  report(BILGE)
  assert.deepEqual(shown(), ['Bilge water high: ACTIVE', 'Bilge water high: CLEARED'])
})

test('the server tells what became of the earlier notifications', () => {
  const { report, shown, server } = setup()
  report(BILGE)
  report(DEPTH)
  const status = () => shown()[1].split(': ')[1]
  assert.equal(status(), 'CLEARED')
  server[BILGE.key] = { state: 'alarm' }
  assert.equal(status(), 'ACTIVE')
  server[BILGE.key] = { state: 'alarm', method: ['visual'] }
  assert.equal(status(), 'SILENCED')
  server[BILGE.key] = { state: 'alarm', method: [] }
  assert.equal(status(), 'ACK')
  server[BILGE.key] = { state: 'emergency', method: ['sound'] }
  assert.equal(status(), 'REPLACED')
  server[BILGE.key] = { state: 'normal' }
  assert.equal(status(), 'CLEARED')
})

test('the server is asked about a device that is offline or has restarted', () => {
  const it = setup()
  it.report(BILGE)
  assert.equal(it.log.list()[0].current, true)
  it.online = false
  assert.equal(it.log.list()[0].current, false)
  it.online = true
  it.report(undefined)
  assert.equal(it.log.list()[0].current, false)
  it.report(BILGE)
  assert.equal(it.log.list().length, 1)
  assert.equal(it.log.list()[0].current, true)
})

test('only previous notifications can be deleted', () => {
  const { report, log, shown } = setup()
  report(BILGE)
  const { id } = log.list()[0]
  assert.throws(() => log.remove(id), { statusCode: 409 })
  report({ ...BILGE, status: 'CLEARED' })
  log.remove(id)
  assert.throws(() => log.remove(id), { statusCode: 404 })
  report({ ...BILGE, status: 'CLEARED' }) // The device keeps reporting it
  assert.deepEqual(shown(), [])
  report(BILGE)
  assert.deepEqual(shown(), ['Bilge water high: ACTIVE'])
})

test('one still raised comes back after it was deleted while offline', () => {
  const it = setup()
  it.report(BILGE)
  it.online = false
  it.log.clear('og1')
  assert.deepEqual(it.shown(), [])
  it.online = true
  it.report(BILGE)
  assert.deepEqual(it.shown(), ['Bilge water high: ACTIVE'])
})

test('clearing the log keeps what is raised and the other devices', () => {
  const { report, log, shown } = setup()
  report(BILGE)
  report(BILGE, 'og2')
  report({ ...BILGE, status: 'CLEARED' }, 'og2')
  report(DEPTH)
  log.clear('og1')
  log.clear('og9')
  assert.deepEqual(shown(), ['Depth 3.2 m: ACTIVE'])
  assert.equal(log.list('og2').length, 1)
})

/** Report a list of alarms the way the device does. */
function lister(it, id = 'og1') {
  let seq = 0
  return (alarms, { latest = alarms.at(-1), perPage = 10, skip } = {}) => {
    it.log.update(id, { latest, alarms: { listed: true } })
    const pages = Math.max(Math.ceil(alarms.length / perPage), 1)
    seq++
    for (let page = 0; page < pages; page++) {
      if (page !== skip) {
        const part = alarms.slice(page * perPage, (page + 1) * perPage)
        it.log.alarmsReported(id, { seq, page, pages, alarms: part })
      }
    }
  }
}

test('all the alarms of a list are current', () => {
  const it = setup()
  const report = lister(it)
  report([BILGE, DEPTH, { ...BILGE, key: 'notifications.gas', message: 'Gas' }], { perPage: 1 })
  assert.deepEqual(it.shown(), ['Gas: ACTIVE', 'Depth 3.2 m: ACTIVE', 'Bilge water high: ACTIVE'])
  report([{ ...BILGE, status: 'SNOOZED' }, { ...DEPTH, message: 'Depth 3 m' }])
  assert.deepEqual(it.shown(), ['Gas: CLEARED', 'Depth 3 m: ACTIVE', 'Bilge water high: SNOOZED'])
  report([{ ...BILGE, state: 'emergency' }])
  assert.deepEqual(it.shown(), [
    'Bilge water high: ACTIVE',
    'Gas: CLEARED',
    'Depth 3 m: CLEARED',
    'Bilge water high: REPLACED'
  ])
  report([], { latest: BILGE })
  assert.ok(it.log.list().every(({ current }) => !current))
})

test('a list with a page missing is ignored', () => {
  const it = setup()
  const report = lister(it)
  report([BILGE, DEPTH])
  report([BILGE], { perPage: 1 })
  report([DEPTH, BILGE], { perPage: 1, skip: 0 })
  report([BILGE, DEPTH, DEPTH], { perPage: 1, skip: 1 })
  assert.deepEqual(it.shown(), ['Depth 3.2 m: CLEARED', 'Bilge water high: ACTIVE'])
  it.log.alarmsReported('og1', { seq: 1, page: 0, pages: 1 })
  it.log.alarmsReported('og1', { seq: 1, page: 0, pages: 1, alarms: [null] })
})

test('a reconnection does not add to the log', () => {
  const it = setup()
  const report = lister(it)
  report([BILGE])
  // The table of the device is empty until the server has sent the alarms.
  it.log.update('og1', { latest: { ...BILGE, status: 'CLEARED' }, alarms: { listed: true } })
  assert.deepEqual(it.shown(), ['Bilge water high: ACTIVE'])
  report([BILGE])
  assert.deepEqual(it.shown(), ['Bilge water high: ACTIVE'])
})

test('brief alarms spoken after they have cleared are logged as spoken', () => {
  const it = setup()
  const report = lister(it)
  const spoken = { text: 'Pompa', language: 'it-IT', translation: 'phrase' }
  const cleared = { ...BILGE, status: 'CLEARED', spoken }
  report([{ ...BILGE, spoken: null }, { ...DEPTH, spoken: null }])
  report([], { latest: { ...DEPTH, status: 'CLEARED', spoken: null } })
  report([cleared])
  report([cleared])
  assert.deepEqual(it.shown(), ['Depth 3.2 m: CLEARED', 'Bilge water high: CLEARED'])
  assert.deepEqual(it.log.list()[1].spoken, spoken)
  // Raised again: a new one
  report([{ ...BILGE, spoken: null }])
  assert.equal(it.shown().length, 3)
  assert.equal(it.log.list()[0].spoken, null)
  // Deleted: it does not come back
  report([cleared])
  it.log.clear('og1')
  report([cleared])
  assert.deepEqual(it.shown(), [])
})

test('an alarm too short for the list is logged once', () => {
  const it = setup()
  const report = lister(it)
  const latest = { ...BILGE, status: 'CLEARED' }
  report([], { latest })
  report([], { latest })
  assert.deepEqual(it.shown(), ['Bilge water high: CLEARED'])
  it.log.clear('og1')
  report([], { latest })
  assert.deepEqual(it.shown(), [])
})

const SPOKEN = {
  text: 'Acqua alta in sentina',
  language: 'it-IT',
  translation: 'translated'
}
const spokenOf = (it) => it.log.list('og1').map(({ spoken }) => spoken)

test('an entry tells what was spoken', () => {
  const it = setup()
  const report = lister(it)
  report([{ ...BILGE, spoken: null }])
  assert.deepEqual(spokenOf(it), [null])
  const { changes } = it
  report([{ ...BILGE, spoken: SPOKEN }])
  assert.deepEqual(spokenOf(it), [SPOKEN])
  assert.equal(it.changes, changes + 1)
  report([{ ...BILGE, spoken: SPOKEN }])
  assert.equal(it.changes, changes + 1)
  const rejected = {
    text: BILGE.message, language: 'it-IT', translation: 'rejected', reason: 'the numbers differ'
  }
  report([{ ...BILGE, spoken: rejected }])
  assert.deepEqual(spokenOf(it), [rejected])
  report([], { latest: { ...BILGE, status: 'CLEARED', spoken: rejected } })
  assert.deepEqual(spokenOf(it), [rejected])
})

test('a list that changes nothing is not saved again', () => {
  const it = setup()
  const report = lister(it)
  report([DEPTH])
  report([{ ...DEPTH, state: 'alarm' }])
  report([])
  assert.deepEqual(it.shown(), ['Depth 3.2 m: CLEARED', 'Depth 3.2 m: REPLACED'])
  const { changes } = it
  report([], { latest: { ...DEPTH, state: 'alarm', status: 'CLEARED' } })
  assert.equal(it.changes, changes)
})

test('older firmware does not tell what was spoken', () => {
  const it = setup()
  it.report(BILGE)
  assert.deepEqual(spokenOf(it), [undefined])
})

test('what was spoken is kept for the same message only', () => {
  const it = setup()
  const report = lister(it)
  const spoken = { ...SPOKEN, text: 'Profondità 3,2 metri' }
  report([{ ...DEPTH, spoken }])
  report([{ ...DEPTH, spoken: null }]) // The device has reconnected
  assert.deepEqual(spokenOf(it), [spoken])
  report([{ ...DEPTH, message: 'Depth 2.9 m', spoken: null }])
  assert.deepEqual(spokenOf(it), [null])
})

test('what is spoken right before the alarm clears is not lost', () => {
  const it = setup()
  const report = lister(it)
  report([{ ...BILGE, spoken: null }])
  const latest = { ...BILGE, status: 'CLEARED', spoken: SPOKEN }
  report([], { latest })
  assert.deepEqual(it.shown(), ['Bilge water high: CLEARED'])
  assert.deepEqual(spokenOf(it), [SPOKEN])
  // Raised again: the old entry keeps what was said then
  const again = { ...SPOKEN, text: 'Sentina piena' }
  it.log.update('og1', { latest: { ...BILGE, spoken: again }, alarms: { listed: true } })
  assert.deepEqual(spokenOf(it), [SPOKEN])
  report([{ ...BILGE, spoken: again }])
  assert.deepEqual(spokenOf(it), [again, SPOKEN])
})

test('a full log keeps what is raised', () => {
  const it = setup()
  const report = lister(it)
  report([BILGE])
  for (let i = 0; i < MAX_ENTRIES + 5; i++) {
    report([BILGE, { ...DEPTH, key: `notifications.n${i}` }])
  }
  const list = it.log.list()
  assert.equal(list.length, MAX_ENTRIES)
  assert.equal(list.at(-1).key, BILGE.key)
})

test('ACK empties the method like the button of the device', async () => {
  const { report, log, server, puts } = setup()
  report(BILGE)
  server[BILGE.key] = { state: 'alarm', method: ['visual', 'sound'] }
  const { id } = log.list()[0]
  await log.acknowledge(id)
  report({ ...BILGE, status: 'ACK' })
  await log.acknowledge(id)
  assert.deepEqual(puts, [['notifications.bilge.method', []]])
  await assert.rejects(log.mute(id), { statusCode: 409 })
})

test('MUTE asks the device, which sets the time', async () => {
  const it = setup()
  it.log.muteReported('og1', { path: null, seconds: 0 })
  it.report(BILGE)
  const { id } = it.log.list()[0]
  it.answer = ({ path }) => {
    it.log.muteReported('og2', { path, seconds: 5 }) // Another device
    it.log.muteReported('og1', { path, seconds: 600 })
  }
  const before = Date.now()
  await it.log.mute(id)
  assert.deepEqual(it.delivered, [
    ['outlookGuardian.og1.mute', { path: BILGE.key, state: 'alarm' }]
  ])
  assert.deepEqual(it.puts, [])
  it.report({ ...BILGE, status: 'SNOOZED' })
  const until = Date.parse(it.log.list()[0].mutedUntil) - before
  assert.ok(until >= 600000 && until < 601000)
  await it.log.mute(id)
  assert.equal(it.delivered.length, 1)
  it.report(BILGE) // The time is over
  assert.equal(it.log.list()[0].mutedUntil, undefined)
})

test('one sent without sound is told from one that was muted', () => {
  const { report, log, server } = setup()
  const visualOnly = () => log.list('og1')[0].visualOnly
  server[BILGE.key] = { state: 'alarm', method: ['visual'], status: { silenced: false } }
  report({ ...BILGE, status: 'SILENCED' })
  assert.equal(visualOnly(), true)
  server[BILGE.key].status.silenced = true
  assert.equal(visualOnly(), undefined)
  server[BILGE.key].status.silenced = false
  // Muted on another device
  log.muteReported('og2', { path: null, seconds: 0 })
  log.setAlarms('og2', [{ ...BILGE, status: 'SNOOZED' }])
  log.muteReported('og2', { path: BILGE.key, seconds: 60 })
  assert.equal(visualOnly(), undefined)
  // Muted on this one
  log.setAlarms('og2', [])
  log.muteReported('og1', { path: BILGE.key, seconds: 60 })
  assert.equal(visualOnly(), undefined)
})

test('a replayed report counts from when it was made', () => {
  const { log, report } = setup()
  report({ ...BILGE, status: 'SNOOZED' })
  log.muteReported('og1', { path: BILGE.key, seconds: 60 }, '2026-01-01T00:00:00Z')
  assert.equal(log.list()[0].mutedUntil, undefined)
})

test('MUTE fails unless the device confirms', async () => {
  const it = setup()
  it.report(BILGE)
  const mute = () => it.log.mute(it.log.list()[0].id)
  await assert.rejects(mute(), { statusCode: 409, message: /firmware/ })
  it.log.muteReported('og1', { path: null, seconds: 0 })
  await assert.rejects(mute(), { statusCode: 502, message: /confirm/ })
  it.answer = ({ path }) =>
    it.log.muteReported('og1', { path, seconds: 0, reason: 'just changed' })
  await assert.rejects(mute(), { statusCode: 409, message: 'just changed' })
  it.answer = () => {
    throw new Error('the device is not connected')
  }
  await assert.rejects(mute(), { statusCode: 502, message: /not connected/ })
  assert.equal(it.log.waiting.size, 0)
  it.server[BILGE.key] = { state: 'alarm' }
  it.online = false
  await assert.rejects(mute(), { statusCode: 503 })
})

test('ACK does not touch what the user has not seen', async () => {
  const it = setup()
  const acknowledge = () => it.log.acknowledge(it.log.list()[0].id)
  it.report(BILGE)
  it.server[BILGE.key] = { state: 'emergency' }
  await assert.rejects(acknowledge(), { statusCode: 409 })
  it.report({ ...BILGE, status: 'CLEARED' })
  await assert.rejects(acknowledge(), { statusCode: 409 })
  it.report({ ...BILGE, source: 'n2k', key: 'n2k:1' })
  await assert.rejects(acknowledge(), { statusCode: 409 })
  it.report({ ...BILGE, key: 'steering.autopilot' })
  await assert.rejects(acknowledge(), { statusCode: 409 })
  assert.deepEqual(it.puts, [])
  await assert.rejects(it.log.acknowledge('x'), { statusCode: 404 })
  it.report(BILGE)
  it.server[BILGE.key] = { state: 'alarm' }
  it.reply = { statusCode: 403 }
  await assert.rejects(acknowledge(), { statusCode: 502 })
})

test('the log is limited', () => {
  const { report, log } = setup()
  for (let i = 0; i < MAX_ENTRIES + 5; i++) {
    report({ ...BILGE, key: `notifications.n${i}` })
  }
  assert.equal(log.list().length, MAX_ENTRIES)
  assert.equal(log.list()[0].key, `notifications.n${MAX_ENTRIES + 4}`)
})

test('the log survives a restart', (t) => {
  const directory = fs.mkdtempSync(join(os.tmpdir(), 'outlook-guardian-'))
  t.after(() => fs.rmSync(directory, { recursive: true }))
  const path = join(directory, 'data', 'notifications.json')
  const errors = []
  const open = (log) => {
    const file = new LogFile(path, log, (error) => errors.push(error))
    file.load()
    return file
  }
  const before = setup()
  const file = open(before.log)
  before.report(BILGE)
  before.report({ ...BILGE, status: 'CLEARED' })
  before.report(DEPTH)
  file.changed()
  file.close()

  const after = setup()
  open(after.log)
  after.report(DEPTH)
  assert.deepEqual(after.shown(), before.shown())
  assert.deepEqual(errors, [])

  fs.writeFileSync(path, '{')
  open(setup().log)
  assert.equal(errors.length, 1)
})
