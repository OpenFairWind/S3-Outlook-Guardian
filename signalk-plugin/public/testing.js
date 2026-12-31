'use strict'

// The panel to define and raise test notifications. It uses the helpers of
// app.js, which creates it, and only shows it to an administrator. The server
// refuses these requests from anybody else.
const TESTS = '/test-notifications'
const TEST_KEY_PREFIX = 'notifications.test.'

const isTest = (key) => String(key).startsWith(TEST_KEY_PREFIX)
const testTag = () => element('span', 'tag', 'TEST')

function createTestPanel() {
  const panel = $('testing')
  const form = $('test')
  const { path, state, message, sound } = form.elements
  const submit = form.querySelector('[type=submit]')
  const cancel = $('test-cancel')
  let editing = null // The id of the test in the form, or null for a new one

  setOptions(
    state,
    SEVERITIES.filter((name) => name !== 'normal').map((name) => [name, ALARM_STATES[name]])
  )

  function edit(test) {
    editing = test ? test.id : null
    form.reset()
    if (test) {
      path.value = test.path
      state.value = test.state
      message.value = test.message
      sound.checked = test.sound
    }
    $('test-form-title').textContent = test ? `Edit the test ${test.path}` : 'New test'
    submit.textContent = test ? 'Save' : 'Create'
    cancel.hidden = !test
  }

  const send = (address, method) => request(TESTS + address, { method })

  function row(test) {
    const { id, key, state: severity, sound: audible, announced, raised } = test
    const address = `/${encodeURIComponent(id)}`
    const change = button('Edit', 'small plain', async () => {
      edit(test)
      path.focus()
    })
    const remove = button('Delete', 'small', async () => {
      if (window.confirm(`Delete the test ${test.path}?`)) {
        await send(address, 'DELETE')
        if (editing === id) {
          edit(null)
        }
      }
    })
    const act = raised
      ? button('Clear test', 'secondary', () => send(`${address}/clear`, 'POST'))
      : button('Raise test', '', () => send(`${address}/raise`, 'POST'))
    for (const node of [act, change, remove]) {
      node.setAttribute('aria-label', `${node.textContent}: ${test.path}`)
    }
    return element(
      'li',
      raised ? 'raised' : '',
      element(
        'div',
        '',
        testTag(),
        element('strong', severity, ALARM_STATES[severity]),
        ` ${announced}`,
        element(
          'small',
          '',
          `${key} · ${audible ? 'With sound' : 'Visual only'} · `,
          raised ? element('strong', 'alarm', 'Raised now') : 'Not raised'
        )
      ),
      element('div', 'buttons', act, change, remove)
    )
  }

  const list = part($('tests'), (tests) =>
    tests.length > 0
      ? tests.map(row)
      : [element('li', 'quiet', 'No test defined yet. Create one below.')]
  )

  form.addEventListener('submit', async (event) => {
    event.preventDefault()
    submit.disabled = true
    try {
      await request(editing ? `${TESTS}/${encodeURIComponent(editing)}` : TESTS, {
        method: editing ? 'PUT' : 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          path: path.value,
          state: state.value,
          message: message.value,
          sound: sound.checked
        })
      })
      edit(null)
      showError('test')
    } catch (error) {
      showError('test', error)
    } finally {
      submit.disabled = false
    }
    refresh()
  })
  cancel.addEventListener('click', () => {
    edit(null)
    showError('test')
  })
  edit(null)

  return {
    async refresh(isAdmin) {
      if (!isAdmin) {
        panel.hidden = true
        list.show([])
        return
      }
      try {
        list.show(await request(TESTS))
        panel.hidden = false
        showError('tests')
      } catch (error) {
        showError('tests', error)
      }
    }
  }
}
