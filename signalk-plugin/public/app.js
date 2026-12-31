'use strict'

const API = '/plugins/outlook-guardian'
const REFRESH_MS = 2000
const SHOWN_MESSAGES = 5
const DEVICE_SETTING = 'Device setting'

const ALARM_STATES = {
  normal: 'No alarm',
  alert: 'Alert',
  warn: 'Warning',
  alarm: 'Alarm',
  emergency: 'Emergency'
}
const SEVERITIES = Object.keys(ALARM_STATES)

const STATUSES = {
  ACTIVE: 'Active',
  SNOOZED: 'Snoozed',
  SILENCED: 'Muted',
  ACK: 'Acknowledged',
  CLEARED: 'Cleared',
  REPLACED: 'Changed since'
}

// What the language model had to do with what was spoken
const TRANSLATED = 'Translated and reworded by the language model'
const PHRASE = 'In fixed words for this kind of alarm'
const ORIGINALS = {
  off: 'As received: the translation is off',
  rejected: 'As received: the translation was rejected',
  failed: 'As received: the language model could not be reached',
  late: 'As received: the translation was not ready in time',
  'too long': 'As received: too long to translate'
}
const TRANSLATIONS = {
  off: 'Off',
  on: 'On',
  failed: 'Failing, see the status page of the device'
}
const LOGIN_CHECK_MS = 30000

const $ = (id) => document.getElementById(id)
const form = $('speak')

// Everything shown comes from the network, so it is only ever set as text.
function element(tag, className, ...children) {
  const node = document.createElement(tag)
  if (className) {
    node.className = className
  }
  node.append(...children)
  return node
}

async function request(path, options) {
  const response = await fetch(API + path, options)
  if (response.status === 401 || response.status === 403) {
    throw new Error(
      options
        ? `Log in to the Signal K server with ${path.startsWith(TESTS) ? 'admin' : 'read/write'} permission to do this.`
        : 'Log in to the Signal K server to see the devices.'
    )
  }
  const body = await response.json().catch(() => null)
  // A message that reached no device is an answer too: it says why.
  if (!response.ok && !(body && body.devices)) {
    throw new Error((body && body.message) || `The server answered ${response.status}`)
  }
  return body
}

const errors = new Map()
function showError(source, error) {
  if (error) {
    errors.set(source, error.message)
  } else {
    errors.delete(source)
  }
  const text = [...errors.values()].join(' ')
  if ($('error').textContent !== text) {
    $('error').textContent = text
  }
  $('error').hidden = text === ''
}

function duration(seconds) {
  if (!Number.isFinite(seconds)) {
    return '–'
  }
  const minutes = Math.floor(seconds / 60)
  const hours = Math.floor(minutes / 60)
  const days = Math.floor(hours / 24)
  return days > 0
    ? `${days} d ${hours % 24} h`
    : hours > 0
      ? `${hours} h ${minutes % 60} min`
      : `${minutes} min`
}

function details(rows) {
  const list = element('dl')
  for (const [name, value] of rows) {
    list.append(element('dt', '', name), element('dd', '', value))
  }
  return list
}

function address(ip) {
  if (!/^[0-9.]+$/.test(ip || '')) {
    return '–'
  }
  const link = element('a', '', ip)
  link.href = `http://${ip}/`
  link.target = '_blank'
  link.rel = 'noopener'
  return link
}

const known = (names, name, other) => (Object.hasOwn(names, name) ? names[name] : other)

function button(label, className, onClick) {
  const node = element('button', className, label)
  node.type = 'button'
  node.addEventListener('click', async () => {
    node.disabled = true
    try {
      await onClick()
      showError('action')
    } catch (error) {
      showError('action', error)
    } finally {
      node.disabled = false
    }
    refresh()
  })
  return node
}

const act = (id, action) =>
  request(`/notifications/${encodeURIComponent(id)}/${action}`, { method: 'POST' })

function time(date) {
  const node = element('time', '', new Date(date).toLocaleString())
  node.dateTime = date
  return node
}

function statusText(status, mutedUntil, visualOnly) {
  if (visualOnly) {
    return 'Visual only'
  }
  if (!mutedUntil) {
    return known(STATUSES, status, status)
  }
  const until = new Date(mutedUntil)
  const sameDay = until.toDateString() === new Date().toDateString()
  return `Muted until ${sameDay ? until.toLocaleTimeString() : until.toLocaleString()}`
}

const languageNames = new Intl.DisplayNames(['en'], { type: 'language' })
function languageName(code) {
  try {
    return languageNames.of(code)
  } catch {
    return code || 'an unknown language' // Not a language tag
  }
}

// What the device has said about a notification, and how it came to that.
// Older firmware does not tell: `spoken` is then undefined.
function spokenText(spoken, status) {
  if (spoken === undefined) {
    return []
  }
  if (spoken === null) {
    return [
      element(
        'div',
        'spoken',
        element('small', '', status === 'ACTIVE' ? 'Not spoken yet' : 'Not spoken')
      )
    ]
  }
  const { text, language, translation, reason } = spoken
  const quote = element('p', '', text)
  quote.lang = language
  const translated = translation === 'translated'
  const how = translated
    ? TRANSLATED
    : translation === 'phrase'
      ? PHRASE
      : known(ORIGINALS, translation, 'As received')
  const voice = languageName(language)
  return [
    element(
      'div',
      'spoken',
      element(
        'small',
        'label',
        translated || translation === 'phrase' ? `Spoken in ${voice}` : `Spoken with the voice for ${voice}`
      ),
      quote,
      element('small', '', reason ? `${how} (${reason})` : how)
    )
  ]
}

function currentNotification({
  id, source, key, state, status, message, spoken, raisedAt, mutedUntil,
  visualOnly
}) {
  const severity = Object.hasOwn(ALARM_STATES, state) ? state : 'alert'
  const node = element(
    'div',
    `notification ${severity} ${status === 'ACTIVE' ? 'active' : 'handled'}`,
    element(
      'div',
      'head',
      element(
        'span',
        '',
        ...(isTest(key) ? [testTag()] : []),
        element('strong', '', ALARM_STATES[severity])
      ),
      element('span', '', statusText(status, mutedUntil, visualOnly))
    ),
    element('small', 'label', 'Received'),
    element('p', 'message', message || key),
    element('small', '', time(raisedAt), ` · ${key}`),
    ...spokenText(spoken, status)
  )
  if (canWrite && source === 'signalk') {
    const ack = button('ACK', '', () => act(id, 'acknowledge'))
    ack.title = 'Acknowledge: stop the sound on all the devices'
    ack.disabled = status === 'ACK'
    const mute = button('MUTE', 'secondary', () => act(id, 'mute'))
    mute.title = 'Stop the sound on all the devices for the time set on this one'
    mute.disabled = status !== 'ACTIVE'
    node.append(element('div', 'actions', ack, mute))
  }
  return node
}

function renderCurrent({ current, raised, listed }) {
  const nodes = current.map(currentNotification)
  if (nodes.length === 0 && !raised) {
    nodes.push(element('p', 'quiet', 'No current notification'))
  }
  // The list of the device follows its status, a few seconds later if it has
  // just connected. Older firmware only tells about its latest notification.
  const missing = raised - current.length
  if (missing > 0) {
    nodes.push(
      element(
        'p',
        'missing',
        listed
          ? `${missing} more raised, waiting for the list of the device`
          : `${missing} more raised on the device, not shown here. Use the buttons of the device.`
      )
    )
  }
  return nodes
}

function logEntry({ id, key, state, status, message, spoken, raisedAt }) {
  const severity = Object.hasOwn(ALARM_STATES, state) ? state : 'alert'
  const node = element(
    'li',
    '',
    element(
      'div',
      '',
      ...(isTest(key) ? [testTag()] : []),
      element('strong', severity, ALARM_STATES[severity]),
      ` ${message || key}`,
      element('small', '', time(raisedAt), ` · ${known(STATUSES, status, status)} · ${key}`),
      ...spokenText(spoken, status)
    )
  )
  if (canWrite) {
    const remove = button('Delete', 'small', () =>
      request(`/notifications/${encodeURIComponent(id)}`, { method: 'DELETE' })
    )
    remove.setAttribute('aria-label', `Delete: ${message || key}`)
    node.append(remove)
  }
  return node
}

function renderLog({ device, previous }) {
  if (previous.length === 0) {
    return [element('p', 'quiet', 'None')]
  }
  const nodes = [element('ul', '', ...previous.map(logEntry))]
  if (canWrite) {
    nodes.push(
      button('Delete all', 'small', async () => {
        if (window.confirm('Delete all the previous notifications of this device?')) {
          await request(`/notifications?device=${encodeURIComponent(device)}`, {
            method: 'DELETE'
          })
        }
      })
    )
  }
  return nodes
}

function renderHead({ name, id, online }) {
  return [
    element('div', '', element('h2', '', name), element('span', 'id', id)),
    element('strong', online ? 'normal' : 'alarm', online ? 'Online' : 'Offline')
  ]
}

function renderFacts(device) {
  const alarms = device.alarms || {}
  const speech = device.speech || {}
  const state = Object.hasOwn(ALARM_STATES, alarms.state)
    ? alarms.state
    : 'normal'
  const nodes = []
  if (!device.online) {
    nodes.push(
      element('p', '', `Last heard of on ${new Date(device.lastSeen).toLocaleString()}. What follows was true then.`)
    )
  }
  nodes.push(
    element(
      'p',
      `state ${state}`,
      ALARM_STATES[state] +
        (alarms.raised > 0 ? ` – ${alarms.raised} raised, ${alarms.pending} waiting` : '')
    ),
    details([
      [
        'Audio',
        !device.audio
          ? element('strong', 'alarm', 'Not working')
          : device.speaking
            ? 'Speaking'
            : 'Ready'
      ],
      ['Messages waiting', String(device.queued ?? '–')],
      ['Voice', `${speech.language}, ${speech.voice}, speed ${speech.speed} %, volume ${speech.volume} %`],
      ...(device.translation
        ? [['Translation', known(TRANSLATIONS, device.translation, '–')]]
        : []),
      ['NMEA 2000', device.n2k ? 'Receiving' : 'No traffic'],
      ['Display', device.display ? 'Connected' : 'None'],
      ['Address', address(device.ip)],
      ['WiFi signal', Number.isFinite(device.rssi) ? `${device.rssi} dBm` : '–'],
      ['Running for', duration(device.uptime)]
    ])
  )
  return nodes
}

// Draw a part of a card only when what it shows has changed: the user may be
// about to press a button in it, or be scrolling the log.
function part(node, render) {
  let shown = null
  return {
    node,
    show(data) {
      const current = JSON.stringify([data, canWrite])
      if (current !== shown) {
        shown = current
        node.replaceChildren(...render(data))
      }
    }
  }
}

function createCard() {
  const head = part(element('div', 'head'), renderHead)
  const current = part(element('div', 'current'), renderCurrent)
  current.node.setAttribute('aria-live', 'polite')
  const facts = part(element('div', 'facts'), renderFacts)
  const title = element('summary', '')
  const log = part(element('div', 'log'), renderLog)
  const node = element(
    'article',
    'card',
    head.node,
    current.node,
    facts.node,
    element('details', '', title, log.node)
  )
  return {
    node,
    show(device) {
      const { id, name, online, alarms } = device
      const own = notifications.filter((notification) => notification.device === id)
      const raised = own
        .filter((notification) => notification.current)
        .sort((a, b) => SEVERITIES.indexOf(b.state) - SEVERITIES.indexOf(a.state))
      const previous = own.filter((notification) => !notification.current)
      node.className = online ? 'card' : 'card offline'
      head.show({ name, id, online })
      current.show({
        current: raised,
        raised: (online && Number(alarms?.raised)) || 0,
        listed: alarms?.listed === true
      })
      facts.show(online ? { ...device, lastSeen: null } : device)
      title.textContent = `Previous notifications (${previous.length})`
      log.show({ device: id, previous })
    }
  }
}

// Replace the options only when they change, or an open list would close.
function setOptions(select, options) {
  const key = JSON.stringify(options)
  if (select.dataset.options === key) {
    return
  }
  const selected = select.value
  select.replaceChildren(...options.map(([value, label]) => new Option(label, value)))
  select.dataset.options = key
  if (options.some(([value]) => value === selected)) {
    select.value = selected
  }
}

let devices = []
let notifications = []
// Only decides which buttons to show: the server checks every request.
let canWrite = false
let isAdmin = false

function updateForm() {
  setOptions(form.elements.device, [
    ['', 'All online'],
    ...devices.map(({ id, name, online }) => [
      id,
      `${name} (${id})${online ? '' : ', offline'}`
    ])
  ])
  const selected = form.elements.device.value
  const targets = devices.filter(({ id, online }) =>
    selected ? id === selected : online
  )
  for (const [field, key] of [['language', 'languages'], ['voice', 'voices']]) {
    const values = [...new Set(targets.flatMap((device) => device[key] || []))]
    setOptions(form.elements[field], [
      ['', DEVICE_SETTING],
      ...values.map((value) => [value, value])
    ])
  }
}

const testPanel = createTestPanel()

const cards = new Map()
function showDevices() {
  const online = devices.filter((device) => device.online).length
  $('summary').textContent = devices.length > 0 ? `${online} of ${devices.length} online` : ''
  $('empty').hidden = devices.length > 0
  for (const id of cards.keys()) {
    if (!devices.some((device) => device.id === id)) {
      cards.delete(id)
    }
  }
  const nodes = devices.map((device) => {
    if (!cards.has(device.id)) {
      cards.set(device.id, createCard())
    }
    const card = cards.get(device.id)
    card.show(device)
    return card.node
  })
  const shown = [...$('devices').children]
  if (nodes.length !== shown.length || nodes.some((node, i) => node !== shown[i])) {
    $('devices').replaceChildren(...nodes)
  }
  updateForm()
}

let shownMessages = ''
function showMessages(messages) {
  const latest = messages.slice(0, SHOWN_MESSAGES)
  const current = JSON.stringify(latest)
  if (current === shownMessages) {
    return
  }
  shownMessages = current
  $('messages').replaceChildren(
    ...latest.map(({ createdAt, message, devices: results }) =>
      element(
        'li',
        '',
        message.text,
        element('small', '', new Date(createdAt).toLocaleTimeString()),
        ...results.map(({ name, state, reason }) =>
          element('small', state, `${name}: ${state}${reason ? ` (${reason})` : ''}`)
        )
      )
    )
  )
}

async function refresh() {
  testPanel.refresh(isAdmin)
  try {
    const [deviceList, messages, notificationList] = await Promise.all([
      request('/devices'),
      request('/messages'),
      request('/notifications')
    ])
    devices = deviceList
    notifications = notificationList
    showDevices()
    showMessages(messages)
    showError('refresh')
  } catch (error) {
    // Do not leave an old state on the screen as if it were the current one.
    devices = devices.map((device) => ({ ...device, online: false }))
    showDevices()
    $('empty').hidden = true
    showError('refresh', error)
  }
}

form.elements.device.addEventListener('change', updateForm)

form.addEventListener('submit', async (event) => {
  event.preventDefault()
  const { text, device, language, voice, speed, volume } = form.elements
  const body = { text: text.value }
  if (device.value) body.devices = [device.value]
  if (language.value) body.language = language.value
  if (voice.value) body.voice = voice.value
  if (speed.value) body.speed = Number(speed.value)
  if (volume.value) body.volume = Number(volume.value)
  const button = form.querySelector('button')
  button.disabled = true
  try {
    await request('/messages', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body)
    })
    text.value = ''
    showError('send')
  } catch (error) {
    showError('send', error)
  } finally {
    button.disabled = false
  }
  refresh()
})

async function checkLogin() {
  try {
    const response = await fetch('/skServer/loginStatus', { cache: 'no-store' })
    const { authenticationRequired, userLevel } = await response.json()
    canWrite =
      authenticationRequired === false || ['readwrite', 'admin'].includes(userLevel)
    // Without security the server lets everybody administer it.
    isAdmin = authenticationRequired === false || userLevel === 'admin'
  } catch {
    // Keep what is known: refresh() reports a server that does not answer.
  }
}

let loginCheckedAt = -Infinity
async function run() {
  if (performance.now() - loginCheckedAt > LOGIN_CHECK_MS) {
    loginCheckedAt = performance.now()
    await checkLogin()
  }
  await refresh()
  setTimeout(run, REFRESH_MS)
}
run()
