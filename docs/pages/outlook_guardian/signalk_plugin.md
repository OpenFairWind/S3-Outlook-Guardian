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

The devices and the plugin only talk through Signal K. Each device has two paths of its own, named after its **device id**, `og` followed by the last six digits of its MAC address:

| Path | Content |
|------|---------|
| `outlookGuardian.<id>.status` | The state of the device. Sent within about a second of a change, and at least every 15 seconds. |
| `outlookGuardian.<id>.message` | What became of the latest message. A PUT on this path speaks a message. |

The devices do not talk to each other and need no list of their peers, so any number of them can share a server.

## Install the plugin

The plugin has no dependencies and is not published on npm. Install it from a copy of this repository on the computer that runs the Signal K server:

```bash
cd ~/.signalk && npm install /path/to/S3-Outlook-Guardian/signalk-plugin
```

`~/.signalk` is the default configuration folder of the server. npm links to the folder, so keep it in place. Then:

1. Restart the Signal K server.
2. In its admin interface, open *Server → Plugin Config*, find **Outlook Guardian**, enable it and submit.
3. Open *Webapps → Outlook Guardian*, or go to `http://<server>:3000/signalk-outlook-guardian/`.

The only setting is how long after its last report a device is shown as offline, 45 seconds by default.

The devices need firmware that includes the companion paths, and an access request approved with **Read/Write** permission. With read-only permission a device cannot publish its status and does not show up.

## Set up several devices

A device needs nothing special to be one of many: its id is unique from the factory. Its name is not. Every device starts out as `outlook-guardian`, so give each its own before adding the next one:

1. Power up one new device at a time and [connect it](first_start), so that you do not mix up their setup networks.
2. On its web interface open **System → Device Name**, enter for example `guardian-helm`, save, and restart it.
3. From then on its address is `http://guardian-helm.local/`, and the web application shows it under that name.

Each device makes its own access request to the server, and has its own language, voice, volume and alarm sources.

All the devices that subscribe to a notification speak it. Acknowledging or snoozing it on one device silences it on the others, as described in [Alarm sources](alarm_sources#method).

## The web application

There is one card per device, updated every two seconds:

- whether it is online, and when it was last heard of if it is not,
- the most severe alarm raised, how many are raised and how many are waiting for a reaction,
- the latest notification and its state, as on the [display](usage#display),
- whether the audio output works, whether it is speaking and how many messages are waiting,
- its voice settings, NMEA 2000 traffic, display, address, WiFi signal and running time.

What is shown for an offline device is its last known state.

The form below the cards speaks a message on one device or on all those online. If the server has security enabled, log in to it first: seeing the devices takes read permission, speaking read/write permission.

## API

The API is at `/plugins/outlook-guardian` on the Signal K server. The server gives an administrator its OpenAPI description at `/skServer/openapi/plugins/outlook-guardian`.

| Request | Permission | Answer |
|---------|------------|--------|
| `GET /devices` | Read | All the devices, online and offline |
| `GET /devices/{id}` | Read | One device |
| `POST /messages` | Read/Write | Speaks a message |
| `GET /messages` | Read | The latest 100 messages, newest first |
| `GET /messages/{id}` | Read | One message, and what became of it on each device |

With security enabled, a program identifies itself with a Signal K token in the `Authorization: Bearer …` header. It gets one with an [access request](https://signalk.org/specification/1.7.0/doc/access_requests.html), like any other Signal K client.

The permissions in the table rely on servers that let a plugin set them; version 2.38.2 is the one tested. On an older server that does not, the whole API requires an administrator.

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
| `language` | One of the `languages` of the device, such as `en-GB`. It selects the pronunciation; messages are not translated, unlike [alarms](translation). |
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

### Without the plugin

A Signal K client can also address one device directly, with a PUT over HTTP or WebSocket. The value is the text, or an object with the fields `text`, `id`, `language`, `voice`, `speed` and `volume`:

```bash
curl -X PUT http://localhost:3000/signalk/v1/api/vessels/self/outlookGuardian/og41f09e/message \
  -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"value": {"id": "lunch-1", "text": "Lunch is ready", "language": "en-GB"}}'
```

The progress is then reported on the same path, as `{"id": "lunch-1", "state": "spoken"}`.

## Messages and alarms

A message is not an alarm. It is spoken once, does not light the LED, is not shown on the display and cannot be acknowledged or snoozed. To announce a condition that needs a reaction, raise a Signal K notification instead.

An alarm that is due goes before the messages. A long message is spoken in pieces of at most 160 bytes, cut at the end of a sentence where possible, and an alarm waits for the current piece at most; the message then continues. A device holds up to eight messages.

## Troubleshooting

| Symptom | Likely cause |
|---------|--------------|
| A device does not appear | It has read-only permission, runs older firmware, or is connected to another server |
| *Log in to the Signal K server…* | The server has security enabled and the browser is not logged in |
| A message fails with `offline` or `the device is not connected` | The device has lost its connection. It reconnects by itself. |
| A message is rejected with `unknown language` | The firmware was built without that voice; see [Development notes](development#languages) |
| Two cards have the same name | Rename one of the devices, as described [above](#set-up-several-devices) |
