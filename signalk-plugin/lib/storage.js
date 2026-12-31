'use strict'

const fs = require('node:fs')
const { dirname } = require('node:path')

// The server often runs from an SD card: do not write on every change.
const SAVE_DELAY_MS = 10000

/** Keeps the notification log, or the tests, in a file to survive a restart. */
class LogFile {
  constructor(path, log, onError, delayMs = SAVE_DELAY_MS) {
    this.path = path
    this.log = log
    this.onError = onError
    this.delayMs = delayMs
    this.timer = null
  }

  load() {
    try {
      this.log.restore(JSON.parse(fs.readFileSync(this.path, 'utf8')))
    } catch (error) {
      if (error.code !== 'ENOENT') {
        this.onError(error)
      }
    }
  }

  changed() {
    this.timer ??= setTimeout(() => this.save(), this.delayMs)
  }

  save() {
    clearTimeout(this.timer)
    this.timer = null
    try {
      fs.mkdirSync(dirname(this.path), { recursive: true })
      // A power cut must not leave half a file behind.
      const temporary = `${this.path}.tmp`
      fs.writeFileSync(temporary, JSON.stringify(this.log))
      fs.renameSync(temporary, this.path)
    } catch (error) {
      this.onError(error)
    }
  }

  close() {
    if (this.timer !== null) {
      this.save()
    }
  }
}

module.exports = { LogFile }
