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
        ? 'Log in to the Signal K server with read/write permission to send messages.'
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

function deviceCard(device) {
  const alarms = device.alarms || {}
  const speech = device.speech || {}
  const state = Object.hasOwn(ALARM_STATES, alarms.state)
    ? alarms.state
    : 'normal'
  const card = element(
    'article',
    device.online ? 'card' : 'card offline',
    element(
      'div',
      'head',
      element('div', '', element('h2', '', device.name), element('span', 'id', device.id)),
      element('strong', device.online ? 'normal' : 'alarm', device.online ? 'Online' : 'Offline')
    )
  )
  if (!device.online) {
    card.append(
      element('p', '', `Last heard of on ${new Date(device.lastSeen).toLocaleString()}. What follows was true then.`)
    )
  }
  card.append(
    element(
      'p',
      `state ${state}`,
      ALARM_STATES[state] +
        (alarms.raised > 0 ? ` – ${alarms.raised} raised, ${alarms.pending} waiting` : '')
    )
  )
  const latest = device.latest
  card.append(
    element(
      'p',
      'latest',
      latest
        ? `Latest (${latest.status}): ${latest.message || latest.key}`
        : 'No notifications yet'
    )
  )
  card.append(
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
      ['NMEA 2000', device.n2k ? 'Receiving' : 'No traffic'],
      ['Display', device.display ? 'Connected' : 'None'],
      ['Address', address(device.ip)],
      ['WiFi signal', Number.isFinite(device.rssi) ? `${device.rssi} dBm` : '–'],
      ['Running for', duration(device.uptime)]
    ])
  )
  return card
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

let shownDevices = ''
function showDevices() {
  const online = devices.filter((device) => device.online).length
  $('summary').textContent = devices.length > 0 ? `${online} of ${devices.length} online` : ''
  $('empty').hidden = devices.length > 0
  const current = JSON.stringify(devices)
  if (current !== shownDevices) {
    shownDevices = current
    $('devices').replaceChildren(...devices.map(deviceCard))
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
  try {
    const [deviceList, messages] = await Promise.all([
      request('/devices'),
      request('/messages')
    ])
    devices = deviceList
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

async function run() {
  await refresh()
  setTimeout(run, REFRESH_MS)
}
run()
