---
layout: default
title: Alarm sources
parent: Outlook Guardian
nav_order: 50
---

# Alarm sources

This page specifies, precisely and exhaustively, how the two input protocols are interpreted. Where the [architecture page](architecture.md) explains *why* the device behaves as it does, this page states *what* it does with every field it reads and every request it sends, and is the reference for integrators connecting the device to existing equipment.

## Arbitration

> **NMEA 2000 is not supported on the current board.** Signal K is its only source of alarms, and there is no fallback while the server is not connected. What follows about NMEA 2000 describes code that is in the firmware for a later board and has not been tested.

The device has two sources of alarms and treats one of them as authoritative at any time:

- While the WebSocket connection to the **Signal K** server is up, only Signal K notifications are used and the NMEA 2000 bus is ignored.
- While it is down, the **NMEA 2000** alerts are used.

A Signal K server that is itself connected to the NMEA 2000 backbone already converts the alerts into notifications, so this rule prevents each alarm from being announced twice.

```mermaid
flowchart LR
  WS{"Signal K<br/>WebSocket up?"}
  WS -- yes --> SKP["Use notifications.*<br/>ignore PGN 126983/126985"]
  WS -- no --> NKP["Use PGN 126983/126985"]
  SKP & NKP --> T[("Alarm table")]
```

When the authority changes, the alarms of the other source are dropped, as they are no longer kept up to date. During the few seconds after power-up before the Signal K connection is established, an NMEA 2000 alert may be announced and then announced again from Signal K.

### When the server is not connected

The LED must not go off as if all were well when the connection is lost, so the device raises an alarm of its own: "Connection to the Signal K server lost. Its alarms are not received." It is announced

- at once, and as severe as the worst of them, if alarms were raised that nobody had acknowledged; "There were active alarms." is added,
- otherwise as a warning after 10 seconds, so that a short interruption is no news,
- as a warning 2 minutes after a start, if the server has not been reached at all and the device has been set up before.

It is repeated, acknowledged and snoozed like any other alarm, and clears when the server is connected again. The server then sends the notifications that are still raised. A server that disappears without closing the connection, for example because it has lost its power, is noticed within about 20 seconds.

## Signal K notifications

The device subscribes to `notifications.*` of the vessel, or to the paths set in the **Alarm sources** card of the web interface (see [Step 4: Configure and test](usage.md)). A notification value looks like this:

```json
{
  "state": "alarm",
  "method": ["visual", "sound"],
  "message": "Engine coolant temperature is high"
}
```

### State

| `state` | Treated as | LED |
|---------|-----------|-----|
| `emergency` | Emergency | Magenta, fast blink |
| `alarm` | Alarm | Red |
| `warn` or `warning` | Warning | Yellow |
| `alert` | Alert | Blue |
| `normal`, `nominal`, or a null value | Cleared | Off |

### Message

The `message` text is spoken after the [state](translation.md#the-state-comes-first), in plain words and, with a [language model](translation.md), in the language of the voice. A notification without a message is announced by its state and its path.

### Method

`method` tells displays how to indicate the alarm, and is how devices on a Signal K network tell each other that somebody has reacted:

| `method` | Meaning for the device |
|----------|-----------------------|
| Contains `sound`, or is missing | Spoken |
| Does not contain `sound` | Sent without sound, or silenced somewhere else: not spoken, LED on |
| Empty list | Acknowledged somewhere else: not spoken, LED steady |

The `status.silenced` and `status.acknowledged` fields reported by servers with the Notifications API are honoured in the same way.

### Notifications without sound

Some sources send a notification only to be shown, with `["visual"]` as its `method`. Turn on *Speak the notifications sent without sound, too* under **Speech and alarms** to hear them as well. It applies at once. They can be acknowledged and muted like any other alarm.

The device still keeps quiet about a notification that is acknowledged, that the server reports as silenced, or that had `sound` before and has lost it: somebody has silenced that one. It cannot know this about a notification that was silenced before the device connected, unless the server reports it.

### What the buttons send

A button acts on the alarms the device has [already spoken](usage.md#buttons). It sends a PUT request over the websocket for each affected notification, on the path `<notification path>.method`:

| Button | Value sent |
|--------|-----------|
| Acknowledge | `[]` |
| Snooze | `["visual"]`; when the [mute time](usage.md#mute-times) of the notification is over, or earlier if the notification changes its state or message, the value it had before |

For example, acknowledging `notifications.propulsion.port.temperature` sends:

```json
{
  "context": "vessels.self",
  "requestId": "…",
  "put": {
    "path": "notifications.propulsion.port.temperature.method",
    "value": []
  }
}
```

The Signal K server handles these requests itself; no plugin is needed. The device must have been granted read/write access. A refused request is logged on the serial console.

### Status and messages

Besides the notifications, the device uses four Signal K paths of its own, `outlookGuardian.<id>.status`, `outlookGuardian.<id>.alarms`, `outlookGuardian.<id>.message` and `outlookGuardian.<id>.mute`. They serve the companion plugin and are described in [Signal K plugin](signalk_plugin.md#how-it-works). Messages received there are not alarms and do not enter the alarm table.

## NMEA 2000 alerts

The device listens for two messages:

| PGN | Name | Used for |
|-----|------|----------|
| 126983 | Alert | The type, category and state of an alert |
| 126985 | Alert Text | Its description and location |

### Composing the sentence

The two messages arrive separately. The device waits up to 2 seconds for the text of a newly raised alert, then speaks a sentence made of the category, the type, the description and the location:

> Technical warning. Low oil pressure. Engine room.

If no text arrives in time, the alert number is used instead:

> Technical warning number 12.

If the text arrives later, the complete sentence is spoken then.

A text whose *Alert* message never follows, for example because the alert was cleared before the text was received, is discarded after 30 seconds.

The category and type words are in the configured language, and the sentence always starts with a capital letter. The description and location are spoken as sent by the device that raised the alert.

### Alert identity

The *Alert* and *Alert Text* messages of the same alert are matched by the fields that identify it: alert system, alert sub-system, alert ID, the NAME of the data source, data-source instance, data-source index and occurrence number. The alert type and category are not part of the identity, so an alert that escalates, for example from warning to alarm, stays one alarm and is announced again with its new severity.

At most 32 alerts are tracked at once. When the table is full, a text still waiting for its alert gives way to a new alert.

### Alert type

| Alert type | Treated as | LED |
|------------|-----------|-----|
| Emergency alarm | Emergency | Magenta, fast blink |
| Alarm | Alarm | Red |
| Warning | Warning | Yellow |
| Caution | Alert | Blue |

The alert types and categories to announce are chosen in the **Alarm sources** card of the web interface. The alerts left out are ignored altogether.

### Alert state

| Alert state | Effect |
|-------------|--------|
| Active, Awaiting acknowledge | Raised and spoken |
| Silenced | Raised, not spoken |
| Acknowledged | Raised, treated as acknowledged |
| Normal, Disabled | Cleared |

### Buttons

The device is a listen-only node, so on NMEA 2000 the acknowledge and snooze buttons act on this device only. Nothing is sent to the equipment that raised the alert.
