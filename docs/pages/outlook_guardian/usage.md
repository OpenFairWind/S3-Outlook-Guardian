---
layout: default
title: "Step 4: Configure and test"
parent: Outlook Guardian
nav_order: 40
---

# Step 4: Configure and test

With the device on the network, this step adapts it to the vessel and its crew, then verifies the complete chain — from a notification on the Signal K server to a spoken sentence, a lit LED and an acknowledgement travelling back to the server. The second half of the page describes the device's behaviour in daily operation. The rules that govern that behaviour are derived formally in [System architecture](architecture.md).

## 4.1 Choose the language and voice

1. Open the device's web interface (`http://outlook-guardian.local/`).
2. Open the **Configuration** page and find the **Speech and alarms** card.
3. Set the language, voice and volume, and save.

| Setting | Default | Meaning |
|---------|---------|---------|
| Language | en-US | The language of the voice: `en-US`, `en-GB`, `it-IT`, `de-DE`, `es-ES` or `fr-FR`. |
| Voice | Standard | *Standard*, *Deep* or *High*. PicoTTS has one speaker per language, so these are pitch variations of it. |
| Speech speed | 100 | In percent, from 50 to 200. |
| Volume | 50 | In percent. |
| Repeat an unacknowledged alarm every | 30 | In seconds. 0 speaks each alarm once. |
| Speak the notifications sent without sound, too | Off | See [notifications without sound](alarm_sources.md#notifications-without-sound). |
| Mute an alarm for | 300 | In seconds, from 1 to 86400 (a day). See [Mute times](#mute-times). |
| Other mute times by Signal K path | *(empty)* | Exceptions, as `path = seconds`, separated by commas. |
| Speak a short self-test every | 24 | In hours, up to 168, counted from the start. 0 for never. See [Self-test](#self-test). |
| Speak a welcome message at startup | On | Untick to start silently. |
| Welcome message | *(empty)* | The sentence spoken at startup. Leave it empty for the standard announcement, "Signal K Outlook Guardian active", in the chosen language. |
| Speak a step-by-step guide until the device is set up | On | The [spoken setup guide](first_start.md#the-spoken-guide). Untick to set the device up without it. Takes effect at the next start. |

### Mute times

The *Snooze* button and the MUTE button of the [web application](signalk_plugin.md#acknowledge-and-mute) keep an alarm quiet for a time, 300 seconds unless you change it. To give some notifications a time of their own, list their Signal K paths:

```
notifications.mob = 30, notifications.navigation.anchor = 60, notifications.electrical.* = 1800
```

`*` stands for any text, and `notifications.` is added to a path that does not start with it. **The first path that matches counts**, so put the exceptions before the wildcards that include them. A list with an error in it is refused when you save, and the settings stay as they were. NMEA 2000 alerts always use the general time.

A change applies from the next time an alarm is muted. The snooze time in minutes set in an earlier version of the firmware is kept.

If the device restarts while an alarm is muted, the mute ends and the alarm is spoken again.

### When changes apply

Changes apply to the next spoken message; no restart is needed. The welcome message is heard at the next start.

The language selects the voice. It does not translate: a Signal K notification written in English is read with Italian pronunciation if the language is `it-IT`. Sentences the device composes itself, which are the startup announcement, the setup guide and the NMEA 2000 alerts, are in the chosen language. To have the notifications translated too, set up a [language model](translation.md).

## 4.2 Choose what is announced

> NMEA 2000 is not supported on the current board. Its settings have no effect there.

By default the device announces every Signal K notification and every NMEA 2000 alert. To narrow that down, open the **Alarm sources** card on the **Configuration** page, save, and restart the device.

| Setting | Default | Meaning |
|---------|---------|---------|
| Signal K notification paths | `notifications.*` | The paths the device subscribes to, separated by commas. `*` stands for any text. `notifications.` is added to a path that does not start with it. An empty field means all notifications. |
| NMEA 2000: emergency alarms, alarms, warnings, cautions and other alerts | On | The alert types that are announced. |
| NMEA 2000: navigational alerts, technical alerts | On | The alert categories that are announced. |

For example, `notifications.mob, notifications.propulsion.*, notifications.navigation.anchor` takes the man overboard and anchor alarms and everything about the engines, and nothing else. A path without `*` matches that notification only, not the ones below it.

An NMEA 2000 alert is announced if both its type and its category are ticked. Unticking all the types, or both categories, switches the NMEA 2000 fallback off. An alert that is not announced does not light the LED either.

## 4.3 Raise a test alarm

Send the device a notification to check the whole chain.

1. In the Signal K server's admin interface, open *Data Fiddler*. If your server version does not have it, use any other way of sending a delta, for example a Node-RED flow.
2. Send this delta:

   ```json
   {
     "updates": [
       {
         "values": [
           {
             "path": "notifications.test",
             "value": {
               "state": "alarm",
               "method": ["visual", "sound"],
               "message": "This is a test alarm"
             }
           }
         ]
       }
     ]
   }
   ```

3. The device says "This is a test alarm" and the LED blinks red. The sentence is repeated every 30 seconds.

## 4.4 Try the buttons

1. Press **Snooze**. The speech stops and the LED turns steady red. After the mute time (300 seconds by default) the alarm is spoken again.
2. Press **Acknowledge**. The speech stops for good and the LED stays steady red.
3. In the Signal K server's *Data Browser*, look at `notifications.test`: its `method` is now an empty list. That is the acknowledgement sent by the device.

## 4.5 Clear the test alarm

Send the same delta again with `"state": "normal"`. The LED goes off.

## 4.6 Install it on board

1. Disconnect the USB cable.
2. Power the board's 5 V pin from the 5 V DC-DC converter, as described in [Power the device](hardware.md#17-power-the-device).
3. If you wired the CAN transceiver, connect it to the NMEA 2000 bus with a drop cable.

To watch the device from the Signal K server, or to make it speak from other programs, install the [Signal K plugin](signalk_plugin.md).

The device is ready. The rest of this page describes how it behaves in daily use.

## RGB LED

The LED shows the most severe alarm currently raised.

| LED | Meaning |
|-----|---------|
| Off | No alarm |
| Blue | Alert (Signal K) or caution (NMEA 2000) |
| Yellow | Warning |
| Red | Alarm |
| Magenta, blinking fast | Emergency |
| Red, two short flashes every second | The audio output does not work: the device cannot speak. The colour of the alarm, if there is one, follows the flashes. |

The LED **blinks** while at least one alarm is waiting for a reaction, and is **steady** once all alarms have been acknowledged or snoozed. It goes off when the alarm conditions have cleared.

A lost connection to the Signal K server is [an alarm of its own](alarm_sources.md#when-the-server-is-not-connected). For the state of the WiFi and Signal K connections, use the web interface's status page for that.

The two red flashes last as long as the fault does, and the display shows `NO AUDIO` on its second line. Everything else keeps working: the alarms are received, shown on the display and answered with the buttons, but none is spoken. The fault is detected when the board cannot start its I2S output or the speech engine, which happens for example on a board without PSRAM, and while it runs, when two sentences in a row could not be played. An alarm that was not played is tried again after 10 seconds. A disconnected amplifier or speaker cannot be detected, as the amplifier sends nothing back to the board. Check the serial console for the reason and restart the device.

### Self-test

The device cannot tell whether the speaker works, but the crew can. It says "Outlook Guardian, self-test" once a day, at the time of day at which it was switched on, unless an alarm is waiting. **If you do not hear it, check the speaker.** Press *Acknowledge* while there is nothing to acknowledge to hear it at any time. The interval is set under **Speech and alarms**.

## Display

If an SSD1306 display is connected, it shows the state of the device and the latest notification received. The display is optional: without it the device speaks, lights the LED and reads the buttons just the same. It may be plugged in while the device is running, and is found within ten seconds.

| Line | Content |
|------|---------|
| 1 | The IP address of the device and the WiFi mode: `AP` while the device is its own access point, `INFRA` once it has joined the boat's network. *No WiFi* if neither. |
| 2 | The alarm streams. `SK:ON` while the Signal K server is connected. `N2K:ON` while messages are arriving from the NMEA 2000 bus (any message in the last five seconds). `--` instead of `ON` otherwise. |
| 3 | The source (`SK` or `N2K`) and severity (`ALERT`, `WARNING`, `ALARM`, `EMERGENCY`) of the latest notification, and its state: `ACTIVE`, `SNOOZED`, `ACK` (acknowledged), `SILENCED` (the source asked for no sound) or `CLEARED`. |
| 4 to 7 | The message of that notification. |

The latest notification is the alarm that was raised or changed most recently. It stays on the display, marked `CLEARED`, after its condition has ended. Until the first one arrives, the display says *No notifications*.

NMEA 2000 alerts are only taken while the Signal K server is not connected, so with both streams `ON` the notifications are the Signal K ones.

The display dims while no alarm is raised. Accented letters that the display font lacks are shown without the accent.

## Buttons

Both buttons act on the alarms that the device has already spoken. One that is still waiting for its turn when you press the button is not affected: it is spoken next, so that no alarm is silenced before anybody has heard it. Alarms that are not to be spoken, or cannot be because the audio output does not work, are answered as well. Their effect on an alarm follows the life-cycle below; the complete state machine is in [System architecture](architecture.md#22-life-cycle).

```mermaid
flowchart LR
  P(["Pending:<br/>spoken, LED blinking"]) -- Snooze --> S(["Snoozed:<br/>silent, LED steady"])
  S -- "mute time over" --> P
  P -- Acknowledge --> A(["Acknowledged:<br/>silent, LED steady"])
  S -- Acknowledge --> A
  A -- "alarm changes" --> P
  S -- "alarm changes" --> P
```

| Button | Effect |
|--------|--------|
| Acknowledge | The alarms are no longer spoken. The LED stays lit, steady, until the conditions clear. |
| Snooze | The alarms keep quiet for the [mute time](#mute-times), each for its own. If they are still raised afterwards, they are spoken again. |

While the [spoken setup guide](first_start.md#the-spoken-guide) is active and there is no alarm to react to, *Acknowledge* repeats the current step and *Snooze* stops the guide.

An alarm that changes, for example from warning to alarm or with a new message, is announced again even if it had been acknowledged.

The BOOT button on the board keeps its SensESP function: a short press restarts the device, a long press resets the network settings and a very long press does a factory reset.

## If the device cannot join the WiFi network

When the device has not been able to join the configured network for one minute, for example because of a mistyped password, it opens its own access point again: `outlook-guardian`, password `thisisfine`. The display then shows `AP` and the address `192.168.4.1`. Join the access point and open `http://192.168.4.1/` to correct the WiFi settings.

The device keeps trying to join the configured network in the meantime. Once it has been back on that network for a minute and nobody is connected to the access point, it closes the access point again, so that a network protected by a well-known password does not stay open on board.

```mermaid
stateDiagram-v2
  direction LR
  [*] --> Station
  Station : Joined to the boat's network
  Fallback : Own access point open
  Fallback : (and still trying the boat's network)
  Station --> Fallback : not connected for 60 s
  Fallback --> Station : connected for 60 s and no client on the access point
```

If the access point is enabled in the WiFi settings, it is managed by SensESP and this fallback never takes over.

## If the device restarts by itself

Open the **Status** page before connecting a computer to the USB port: reading the serial console restarts the board, and the reason is lost. **Last reset reason** then tells where to look:

| Reason | Meaning |
|--------|---------|
| `Power-on`, `Brownout`, `Power glitch` | The supply was interrupted or too weak: check the cable, the connectors and the power supply |
| `USB` | A computer reset the board over USB |
| `Software restart` | The device restarted itself, for example after a change of the settings or a long loss of the network |
| `Panic/abort`, `Task watchdog`, `Interrupt watchdog`, `CPU lockup` | A fault of the firmware: report it. A device that hangs is restarted after 15 seconds. |

## How alarms are spoken

- The most severe alarm is spoken first.
- The [state](translation.md#the-state-comes-first) of a Signal K notification is spoken before its message, e.g. "Warning: bilge pump running."
- A Signal K notification without a message is announced by its state and its path, e.g. "Alarm: propulsion port oil pressure."
- An alarm is repeated at the configured interval until it clears or is acknowledged or snoozed.
- An alarm that clears before its turn to be spoken comes is still spoken once, up to 30 seconds later.
- A long alarm is spoken in pieces. A more severe alarm interrupts it between two pieces, and so do the buttons.
- Several alarms take turns, one at a time. Among alarms of the same severity, a new alarm goes before a repeated one, and repeated ones go in the order they were last heard.
- Up to 32 alarms are held at once. If more are raised, a new alarm replaces the least severe one, but only if it is more severe.

## Spoken messages

Other programs can make the device speak through the [Signal K plugin](signalk_plugin.md), each message with its own language, voice, speed and volume. A message is spoken once, is not shown on the LED or the display, and the buttons do not act on it. An alarm goes before a message, also in the middle of a long one.

For exactly how each kind of notification and alert is treated, see [Alarm sources](alarm_sources.md).
