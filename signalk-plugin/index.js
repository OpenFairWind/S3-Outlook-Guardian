'use strict'

const { DeviceRegistry, PREFIX } = require('./lib/devices')
const { Messenger, RequestError } = require('./lib/messages')
const openApi = require('./lib/openapi.json')

const DEFAULT_OFFLINE_AFTER_S = 45

module.exports = (app) => {
  let registry = null
  let messenger = null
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
        } else if (leaf === 'message' && value && value.id) {
          messenger.progress(value.id, id, value.state, value.reason)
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
    id: 'outlook-guardian',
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
      registry = null
      messenger = null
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
    },

    getOpenApi: () => openApi
  }
}
