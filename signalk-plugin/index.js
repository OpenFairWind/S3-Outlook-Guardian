'use strict'

const { join } = require('node:path')
const { DeviceRegistry, PREFIX } = require('./lib/devices')
const { RequestError } = require('./lib/errors')
const { Messenger } = require('./lib/messages')
const { NotificationLog } = require('./lib/notifications')
const { LogFile } = require('./lib/storage')
const { TestNotifications } = require('./lib/testing')
const openApi = require('./lib/openapi.json')

const DEFAULT_OFFLINE_AFTER_S = 45

const PLUGIN_ID = 'outlook-guardian'

module.exports = (app) => {
  let registry = null
  let messenger = null
  let notifications = null
  let tests = null
  let logFile = null
  let testsFile = null
  let unsubscribes = []
  let statusTimer = null

  function handleDelta(delta) {
    for (const update of delta.updates || []) {
      for (const { path, value } of update.values || []) {
        const [prefix, id, leaf, ...rest] = path.split('.')
        if (prefix !== PREFIX || !id || rest.length > 0) {
          continue
        }
        if (leaf === 'status') {
          if (registry.update(id, value, update.timestamp)) {
            messenger.deviceRestarted(id)
          }
          notifications.update(id, value, update.timestamp)
        } else if (leaf === 'message' && value && value.id) {
          messenger.progress(value.id, id, value.state, value.reason)
        } else if (leaf === 'alarms' && value) {
          notifications.alarmsReported(id, value, update.timestamp)
        } else if (leaf === 'mute' && value) {
          notifications.muteReported(id, value, update.timestamp)
        }
      }
    }
  }

  function showStatus() {
    const devices = registry.list()
    const online = devices.filter((device) => device.online).length
    app.setPluginStatus(
      devices.length === 0
        ? 'Waiting for an Outlook Guardian to connect'
        : `${online} of ${devices.length} devices online`
    )
  }

  // The routes outlive the plugin: the server cannot take them away.
  const handler = (handle) => async (req, res) => {
    try {
      if (registry === null) {
        throw new RequestError(503, 'The plugin is not running')
      }
      await handle(req, res)
    } catch (error) {
      if (!(error instanceof RequestError)) {
        app.error(error)
      }
      res.status(error.statusCode || 500).json({ message: error.message })
    }
  }

  const found = (value, what) => {
    if (value === undefined) {
      throw new RequestError(404, `Unknown ${what}`)
    }
    return value
  }

  return {
    id: PLUGIN_ID,
    name: 'Outlook Guardian',
    description:
      'Status of the Outlook Guardian talking alarm annunciators on board, and an API to make them speak',

    schema: {
      type: 'object',
      properties: {
        offlineAfter: {
          type: 'number',
          title: 'Show a device as offline after this long without news (s)',
          description: 'A device reports at least every 15 seconds.',
          default: DEFAULT_OFFLINE_AFTER_S,
          minimum: 20
        }
      }
    },

    start(settings) {
      const offlineAfter = settings.offlineAfter || DEFAULT_OFFLINE_AFTER_S
      registry = new DeviceRegistry(offlineAfter * 1000)
      messenger = new Messenger(registry, (path, value, onUpdate) =>
        app.putSelfPath(path, value, onUpdate)
      )
      notifications = new NotificationLog({
        isOnline: (id) => Boolean(registry?.describe(id)?.online),
        lookup: (path) => app.getSelfPath(path)?.value,
        put: (path, value) => app.putSelfPath(path, value, () => {}),
        deliver: (path, value) => messenger.deliver(path, value),
        onChange: () => logFile?.changed()
      })
      tests = new TestNotifications({
        lookup: (path) => app.getSelfPath(path)?.value,
        publish: (path, value) =>
          app.handleMessage(PLUGIN_ID, { updates: [{ values: [{ path, value }] }] }),
        // Entered by hand, and seldom: save it at once
        onChange: () => testsFile?.save()
      })
      if (app.getDataDirPath) {
        logFile = new LogFile(
          join(app.getDataDirPath(), 'notifications.json'),
          notifications,
          (error) => app.error(error)
        )
        logFile.load()
        testsFile = new LogFile(
          join(app.getDataDirPath(), 'test-notifications.json'),
          tests,
          (error) => app.error(error)
        )
        testsFile.load()
      }
      app.subscriptionmanager.subscribe(
        {
          context: 'vessels.self',
          subscribe: [{ path: `${PREFIX}.*`, policy: 'instant' }]
        },
        unsubscribes,
        (error) => app.setPluginError(`Subscription failed: ${error}`),
        handleDelta
      )
      showStatus()
      statusTimer = setInterval(showStatus, 5000)
    },

    stop() {
      clearInterval(statusTimer)
      unsubscribes.forEach((unsubscribe) => unsubscribe())
      unsubscribes = []
      tests?.clearAll()
      logFile?.close()
      logFile = null
      testsFile = null
      registry = null
      messenger = null
      notifications = null
      tests = null
    },

    registerWithRouter(router) {
      // Older servers have no access levels: there the API is for admins only.
      const access = (level) => (router.access ? router.access(level) : router)

      access('readonly').get(
        '/devices',
        handler((req, res) => res.json(registry.list()))
      )
      access('readonly').get(
        '/devices/:id',
        handler((req, res) =>
          res.json(found(registry.describe(req.params.id), 'device'))
        )
      )
      access('readonly').get(
        '/messages',
        handler((req, res) => res.json(messenger.list()))
      )
      access('readonly').get(
        '/messages/:id',
        handler((req, res) =>
          res.json(found(messenger.get(req.params.id), 'message'))
        )
      )
      access('readwrite').post(
        '/messages',
        handler(async (req, res) => {
          const record = await messenger.send(req.body)
          const failed = record.devices.every(({ state }) => state === 'failed')
          res.status(failed ? 503 : 202).json(record)
        })
      )

      access('readonly').get(
        '/notifications',
        handler((req, res) => res.json(notifications.list(req.query.device)))
      )
      access('readwrite').delete(
        '/notifications',
        handler((req, res) => {
          const { device } = req.query
          if (typeof device !== 'string' || device === '') {
            throw new RequestError(400, 'device must be the id of a device')
          }
          notifications.clear(device)
          res.status(204).end()
        })
      )
      access('readwrite').delete(
        '/notifications/:id',
        handler((req, res) => {
          notifications.remove(req.params.id)
          res.status(204).end()
        })
      )
      access('readwrite').post(
        '/notifications/:id/acknowledge',
        handler(async (req, res) =>
          res.json(await notifications.acknowledge(req.params.id))
        )
      )
      access('readwrite').post(
        '/notifications/:id/mute',
        handler(async (req, res) =>
          res.json(await notifications.mute(req.params.id))
        )
      )

      // For administrators only: the server demands it of every route that is
      // registered without an access level. Do not add one.
      router.get(
        '/test-notifications',
        handler((req, res) => res.json(tests.list()))
      )
      router.post(
        '/test-notifications',
        handler((req, res) => res.status(201).json(tests.create(req.body)))
      )
      router.put(
        '/test-notifications/:id',
        handler((req, res) => res.json(tests.update(req.params.id, req.body)))
      )
      router.delete(
        '/test-notifications/:id',
        handler((req, res) => {
          tests.remove(req.params.id)
          res.status(204).end()
        })
      )
      router.post(
        '/test-notifications/:id/raise',
        handler((req, res) => res.json(tests.raise(req.params.id)))
      )
      router.post(
        '/test-notifications/:id/clear',
        handler((req, res) => res.json(tests.clear(req.params.id)))
      )
    },

    getOpenApi: () => openApi
  }
}
