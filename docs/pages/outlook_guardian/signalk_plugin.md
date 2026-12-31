---
layout: default
title: Signal K plugin
parent: Outlook Guardian
nav_order: 55
---

# Signal K plugin and web application
{: .no_toc }

The companion plugin [`signalk-outlook-guardian`](https://github.com/OpenFairWind/S3-Outlook-Guardian/tree/main/signalk-plugin) runs on the Signal K server. It shows the state of every Outlook Guardian on board in a web application, and offers an HTTP API with which other programs make the devices speak. It is optional: a device announces the alarms just the same without it.

1. TOC
{:toc}

## How it works

```mermaid
flowchart LR
  APP["Third-party programs"] -- "HTTP: POST /messages" --> PL
  GUI["Web application"] -- HTTP --> PL
  subgraph Server["Signal K server"]
    PL["signalk-outlook-guardian<br/>plugin"]
    SK["Signal K data model<br/>and PUT routing"]
    PL <--> SK
  end
  SK <-- WebSocket --> A["Device og0ab2c3<br/>saloon"]
  SK <-- WebSocket --> B["Device og41f09e<br/>helm"]
```

The devices and the plugin only talk through Signal K. Each device has four paths of its own, named after its **device id**, `og` followed by the last six digits of its MAC address:

| Path | Content |
|------|---------|
| `outlookGuardian.<id>.status` | The state of the device. Sent within about a second of a change, and at least every 15 seconds. |
| `outlookGuardian.<id>.alarms` | All the alarms raised on the device, in pages. Also, for 30 seconds and as `CLEARED`, those spoken only after they had cleared. Sent when they change, and at least every 15 seconds. |
| `outlookGuardian.<id>.message` | What became of the latest message. A PUT on this path speaks a message. |
| `outlookGuardian.<id>.mute` | The latest notification muted this way, and for how long. A PUT on this path mutes a notification. |

The devices do not talk to each other and need no list of their peers, so any number of them can share a server.

## Install the plugin

The plugin has no dependencies and is not published on npm. Install it from a copy of this repository on the computer that runs the Signal K server:

```bash
cd ~/.signalk && npm install /path/to/S3-Outlook-Guardian/signalk-plugin
```

`~/.signalk` is the default configuration folder of the server. npm links to the folder, so keep it in place. Instead of the folder you can give the path of the package `signalk-outlook-guardian-<version>.tgz` from a [release](https://github.com/OpenFairWind/S3-Outlook-Guardian/releases), which is copied. Then:

1. Restart the Signal K server.
2. In its admin interface, open *Server → Plugin Config*, find **Outlook Guardian**, enable it and submit.
3. Open *Webapps → Outlook Guardian*, or go to `http://<server>:3000/signalk-outlook-guardian/`.

### With the server in Docker

The container cannot see the repository, so it needs a package of the plugin. With a container named `signalk-server`:

```bash
cd /path/to/S3-Outlook-Guardian/signalk-plugin && npm pack
docker exec signalk-server mkdir -p /home/node/.signalk/local-packages
docker cp signalk-outlook-guardian-0.3.0.tgz signalk-server:/home/node/.signalk/local-packages/
docker exec -w /home/node/.signalk signalk-server npm install ./local-packages/signalk-outlook-guardian-0.3.0.tgz
docker restart signalk-server
```

This installs a copy. **Do it again after every update of the plugin**: restarting the server alone keeps the old version. The configuration folder has to be on a volume, or the plugin is lost with the container.

### Settings

The only setting is how long after its last report a device is shown as offline, 45 seconds by default.

The devices need firmware that includes the companion paths, and an access request approved with **Read/Write** permission. With read-only permission a device cannot publish its status and does not show up.

## Set up several devices

A device needs nothing special to be one of many: its id is unique from the factory. Its name is not. Every device starts out as `outlook-guardian`, so give each its own before adding the next one:

1. Power up one new device at a time and [connect it](first_start.md), so that you do not mix up their setup networks.
2. On its web interface open **System → Device Name**, enter for example `guardian-helm`, save, and restart it.
3. From then on its address is `http://guardian-helm.local/`, and the web application shows it under that name.

Each device makes its own access request to the server, and has its own language, voice, volume and alarm sources.

All the devices that subscribe to a notification speak it. Acknowledging or snoozing it on one device silences it on the others, as described in [Alarm sources](alarm_sources.md#method).

## The web application

There is one card per device, updated every two seconds:

- whether it is online, and when it was last heard of if it is not,
- the current notifications, that is those still raised, the most severe first, with their state, as on the [display](usage.md#display),
- for each of them the message as received and, below it, [what the device has said](#received-and-spoken),
- the most severe alarm raised, how many are raised and how many are waiting for a reaction,
- whether the audio output works, whether it is speaking and how many messages are waiting,
- its voice settings, whether the [translation](translation.md) is on, NMEA 2000 traffic, display, address, WiFi signal and running time,
- the log of its previous notifications.

What is shown for an offline device is its last known state.

The form below the cards speaks a message on one device or on all those online. If the server has security enabled, log in to it first: seeing the devices takes read permission; speaking, acknowledging, muting and deleting take read/write or admin permission. The buttons are not shown to a user who may not use them.

### Received and spoken

With a [language model](translation.md) set up on the device, what is spoken is not what was received. Each notification, current or previous, therefore shows both:

- **Received**: the message of the notification, unchanged.
- **Spoken in** the language set on the device: the sentence given to the voice, translated and reworded by the language model.

An alarm for which the device has a [fixed sentence](translation.md#fixed-sentences) says *In fixed words for this kind of alarm*. If the original was spoken instead, it says *Spoken with the voice for* that language, and the line below the sentence tells why:

| Line | Meaning |
|------|---------|
| *the translation is off* | No language model is set up on the device |
| *the translation was rejected* | The answer failed one of the [checks](translation.md#what-can-go-wrong), given in brackets |
| *the language model could not be reached* | The device has no answer from the server, or an error. Its **Status** page has the details. |
| *the translation was not ready in time* | The time limit was over. The translation follows once it is there. |
| *too long to translate* | The message has more than 1000 bytes |

It is the latest announcement that is shown, from the moment it starts: a translation that comes late replaces the original. *Not spoken yet* means that the alarm waits for its translation or its turn; one that was acknowledged or muted before that is *Not spoken*. One that clears before that is still spoken once. Both texts are cut after about 200 bytes, although the device speaks all of it. Firmware that does not report what it speaks shows only what was received.

### Acknowledge and mute

| Button | Effect | `method` of the notification |
|--------|--------|------------------------------|
| **ACK** | Acknowledges the notification, like the *Acknowledge* button of the device | `[]` |
| **MUTE** | Stops the sound for a time, like the *Snooze* button of the device | `["visual"]`, then the value it had before |

Both act on the one notification they belong to, whereas the buttons of a device act on all its alarms. Both change the notification on the server, and so silence it on every device. The LED stays lit until the condition clears.

A notification marked *Visual only* was not muted: its `method` does not contain `sound`, so the device shows it but does not speak it. *Muted* means that it was silenced. If another program silences a notification only by removing `sound` from its `method`, it is shown as *Visual only* too.

The mute time is 300 seconds, unless you set another one [on the device](usage.md#mute-times), for all the notifications or by Signal K path. The device whose card the button is on applies its own mute time, and then turns the sound back on for all of them. The card shows until when. A notification that changes is announced again at once.

MUTE needs the device to be online and to run firmware that has mute times; the web application says so if it is not possible. ACK works in any case.

The device lists all its alarms, up to 32. Just after it has connected the list takes about five seconds; until then the card says how many are missing. Older firmware reports only its latest notification, so of several that arrive within a second the web application shows only the last. The card says how many more there are; react to those with the buttons of the device.

### Previous notifications

The log has the time, severity, message and last known state of up to 100 notifications per device; the oldest is dropped first. A message in which only the numbers change, such as a depth, stays one entry. *Changed since* means that the same notification was later raised with another severity or message.

A user with read/write or admin permission can delete one entry or all of them. A notification that is still raised cannot be deleted. The log is kept in `notifications.json` in the data folder of the plugin and survives a restart of the server. It is written at most every 10 seconds, so a power cut can lose the latest changes.

### Test notifications

An administrator finds a panel marked **For testing only** at the bottom of the web application. It defines notifications and raises them at the press of a button, to check that the devices announce them, in which words and how loud. Nobody else sees the panel, and the server refuses the requests of anybody else. A server without security lets everybody administer it, and so everybody use the panel.

| Field | Meaning |
|-------|---------|
| Path | Where the notification is raised, below `notifications.test.`. Each test needs a path of its own. |
| Severity | Alert, warning, alarm or emergency |
| Message | Up to 300 characters |
| Ask for sound | Without it the notification is only shown, unless the device is set to speak those too |

**Raise test** raises the notification until you press **Clear test**. Changing or deleting a raised test clears it first, and so does stopping the plugin. The definitions are kept in `test-notifications.json` in the data folder of the plugin.

> A test is a genuine Signal K notification. All the devices on the server announce it, and every other display or program that follows the notifications may react, for example by sounding its own alarm or sending a message ashore. Tell the crew first.

A test cannot be taken for a real alarm, nor touch one:

- its path starts with `notifications.test.`, so it never replaces or clears the notification of an instrument,
- its message starts with *Test:*, which is spoken and shown on every display; a translation that leaves the word out is rejected, with firmware that includes this check,
- the web application marks it **TEST** for all the users, in the current notifications and in the log.

This has consequences. A device with a [list of notification paths](alarm_sources.md) only hears a test if the list includes `test.*`, and a [mute time](usage.md#mute-times) set for a path does not apply to a test with the same name. As the message starts with *Test:*, the [fixed sentences](translation.md#fixed-sentences) are not used for it.

## API

The API is at `/plugins/outlook-guardian` on the Signal K server. The server gives an administrator its OpenAPI description at `/skServer/openapi/plugins/outlook-guardian`.

| Request | Permission | Answer |
|---------|------------|--------|
| `GET /devices` | Read | All the devices, online and offline |
| `GET /devices/{id}` | Read | One device |
| `POST /messages` | Read/Write | Speaks a message |
| `GET /messages` | Read | The latest 100 messages, newest first |
| `GET /messages/{id}` | Read | One message, and what became of it on each device |
| `GET /notifications?device={id}` | Read | The notifications of a device, newest first. Those of all the devices without `device`. |
| `POST /notifications/{id}/acknowledge` | Read/Write | Acknowledges a notification |
| `POST /notifications/{id}/mute` | Read/Write | Mutes a notification for the time set on the device |
| `DELETE /notifications/{id}` | Read/Write | Deletes a previous notification |
| `DELETE /notifications?device={id}` | Read/Write | Deletes all the previous notifications of a device |
| `GET /test-notifications` | Admin | The [test notifications](#test-notifications), and whether they are raised |
| `POST /test-notifications` | Admin | Defines one, with `path`, `state`, `message` and `sound` |
| `PUT /test-notifications/{id}` | Admin | Replaces a definition |
| `DELETE /test-notifications/{id}` | Admin | Deletes a definition |
| `POST /test-notifications/{id}/raise` | Admin | Raises it. Status 409 if it is raised already. |
| `POST /test-notifications/{id}/clear` | Admin | Clears it |

With security enabled, a program identifies itself with a Signal K token in the `Authorization: Bearer …` header. It gets one with an [access request](https://signalk.org/specification/1.7.0/doc/access_requests.html), like any other Signal K client.

The permissions in the table rely on servers that let a plugin set them; versions 2.31.1 and 2.38.2 have been tested. On an older server that does not, the whole API requires an administrator.

### Speak a message

```bash
curl -X POST http://localhost:3000/plugins/outlook-guardian/messages \
  -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"text": "Il pranzo è pronto", "devices": ["guardian-helm"], "language": "it-IT", "voice": "Deep", "speed": 90, "volume": 70}'
```

| Field | Meaning |
|-------|---------|
| `text` | What to say, up to 500 characters. Required. |
| `devices` | Ids or names of the devices to speak on. A name shared by several devices stands for all of them. All the devices online if left out or `"all"`. |
| `language` | One of the `languages` of the device, such as `en-GB`. It selects the pronunciation; messages are not translated, unlike [alarms](translation.md). |
| `voice` | One of the `voices` of the device: `Standard`, `Deep` or `High`. |
| `speed` | In percent, from 50 to 200. |
| `volume` | In percent, from 0 to 100. |

A voice parameter that is left out is taken from the settings of each device. The parameters apply to this message alone.

The answer comes once every device has accepted the message or failed to, not when it has been spoken:

```json
{
  "id": "a04daefb-80b1-452d-ab5e-318e1986a0bc",
  "createdAt": "2026-12-28T10:43:18.998Z",
  "message": { "text": "Il pranzo è pronto", "language": "it-IT", "voice": "Deep", "speed": 90, "volume": 70 },
  "devices": [{ "id": "og41f09e", "name": "guardian-helm", "state": "sent" }]
}
```

| Status | Meaning |
|--------|---------|
| 202 | At least one device has accepted the message |
| 400 | The request is not valid; `message` says why |
| 404 | A device is not known |
| 503 | No device could be reached |

### Follow a message

`GET /messages/{id}` gives the `state` of the message on each device:

| `state` | Meaning |
|---------|---------|
| `pending`, `sent` | On its way, or received by the device |
| `queued` | Waiting for its turn |
| `speaking` | Being spoken |
| `spoken` | Done |
| `rejected` | Refused by the device. `reason` is `no audio`, `unknown language`, `unknown voice`, `text too long`, `queue full` or `no text`. |
| `failed` | Not delivered, or lost in a restart of the device; see `reason` |

`spoken` means that the device has played the sound. It cannot tell whether the speaker is connected or anybody heard it.

The messages are kept in memory and forgotten when the server restarts.

### Notifications

```json
{
  "id": "5b0c8a52-6f0e-4a43-9f0c-0a4f3f6f5a10",
  "device": "og41f09e",
  "current": true,
  "source": "signalk",
  "key": "notifications.electrical.batteries.house",
  "state": "alarm",
  "status": "ACTIVE",
  "message": "House battery low",
  "spoken": {
    "text": "Batterie di servizio scariche.",
    "language": "it-IT",
    "translation": "translated"
  },
  "raisedAt": "2026-12-30T10:43:18.998Z"
}
```

`spoken` is what the device has last said about the notification: `null` if nothing yet, and missing if its firmware does not tell. `text` is what the voice was given, without abbreviations. `translation` is `translated`, `phrase` for a [fixed sentence](translation.md#fixed-sentences), or, if `text` is the original, the reason: `off`, `rejected`, `failed`, `late` or `too long`. With `rejected`, `reason` tells what was wrong with the translation.

`source` is `signalk`, `n2k`, or `device` for an alarm of the device itself, such as a lost connection to the server.

`current` tells whether the notification is still raised. The `status` is `ACTIVE`, `SNOOZED`, `SILENCED`, `ACK`, `CLEARED` or `REPLACED`. After a request to acknowledge or mute, it follows within about a second, when the device has reported it. A request that no longer fits the notification, because it has cleared or changed meanwhile, is answered with status 409. Muting also fails with 409 if the firmware of the device is too old, with 502 if the device does not confirm, and with 503 if it is offline. `mutedUntil` tells when the sound of a notification muted through the API comes back. `visualOnly` is `true` if a notification is `SILENCED` because it asks for no sound, and missing otherwise.

### Without the plugin

A Signal K client can also address one device directly, with a PUT over HTTP or WebSocket. The value is the text, or an object with the fields `text`, `id`, `language`, `voice`, `speed` and `volume`:

```bash
curl -X PUT http://localhost:3000/signalk/v1/api/vessels/self/outlookGuardian/og41f09e/message \
  -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"value": {"id": "lunch-1", "text": "Lunch is ready", "language": "en-GB"}}'
```

The progress is then reported on the same path, as `{"id": "lunch-1", "state": "spoken"}`.

To mute a notification, PUT its path to `outlookGuardian/og41f09e/mute`: `{"value": {"path": "notifications.bilge", "state": "alarm"}}`. With the optional `state`, the device refuses if the severity is no longer the one given. It reports `{"path": "notifications.bilge", "seconds": 300}`, or 0 seconds and a `reason`.

## Messages and alarms

A message is not an alarm. It is spoken once, does not light the LED, is not shown on the display and cannot be acknowledged or snoozed. To announce a condition that needs a reaction, raise a Signal K notification instead.

An alarm that is due goes before the messages. A long message is spoken in pieces of at most 160 bytes, cut at the end of a sentence where possible, and an alarm waits for the current piece at most; the message then continues. A device holds up to eight messages.

## Troubleshooting

| Symptom | Likely cause |
|---------|--------------|
| A device does not appear | It has read-only permission, runs older firmware, or is connected to another server |
| *Log in to the Signal K server…* | The server has security enabled and the browser is not logged in |
| A message fails with `offline` or `the device is not connected` | The device has lost its connection. It reconnects by itself. |
| A message is rejected with `unknown language` | The firmware was built without that voice; see [Development notes](development.md#languages) |
| The panel for test notifications is missing | You are not logged in as an administrator, or the plugin is older |
| A test is raised but a device stays silent | The paths set on the device do not include `test.*`, or the test does not ask for sound |
| Two cards have the same name | Rename one of the devices, as described [above](#set-up-several-devices) |
