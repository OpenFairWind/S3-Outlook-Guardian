'use strict'

const PREFIX = 'outlookGuardian'

/**
 * The Outlook Guardian devices seen on the server, by device id. Each device
 * publishes `outlookGuardian.<id>.status` at least every 15 seconds.
 */
class DeviceRegistry {
  constructor(offlineAfterMs, now = Date.now) {
    this.offlineAfterMs = offlineAfterMs
    this.now = now
    this.devices = new Map()
  }

  /** Take a status. Returns true if the device has restarted since the last. */
  update(id, status, timestamp) {
    if (status === null || typeof status !== 'object') {
      return false
    }
    // The server replays the last status it knows when the plugin starts, so
    // the time of the status counts, not that of its arrival.
    const time = Date.parse(timestamp)
    const lastSeen = Number.isNaN(time)
      ? this.now()
      : Math.min(time, this.now())
    const previous = this.devices.get(id)
    this.devices.set(id, { status, lastSeen })
    return previous !== undefined && status.uptime < previous.status.uptime
  }

  describe(id) {
    const device = this.devices.get(id)
    if (!device) {
      return undefined
    }
    return {
      ...device.status,
      id,
      name: String(device.status.name || id),
      online: this.now() - device.lastSeen <= this.offlineAfterMs,
      lastSeen: new Date(device.lastSeen).toISOString()
    }
  }

  list() {
    return [...this.devices.keys()]
      .map((id) => this.describe(id))
      .sort((a, b) => a.name.localeCompare(b.name) || a.id.localeCompare(b.id))
  }

  /** The devices with this id or, failing that, all those with this name. */
  find(idOrName) {
    const device = this.describe(idOrName)
    return device
      ? [device]
      : this.list().filter(({ name }) => name === idOrName)
  }
}

module.exports = { DeviceRegistry, PREFIX }
