---
layout: default
title: Outlook Guardian
nav_order: 15
has_children: true
---

# Signal K Outlook Guardian

*A self-contained, multilingual, talking alarm annunciator for recreational and small commercial vessels.*

## Abstract

On board a vessel, alarms are raised by many independent systems — engine monitoring, bilge and fire detection, anchor watch, navigation instruments — and are typically announced by an undifferentiated buzzer or by a visual indication on a display that may be out of sight. A tone tells the watchkeeper *that* something is wrong but not *what*: the crew must walk to a display, read the alarm and only then decide how to respond. The **Outlook Guardian** narrows this gap. It is an ESP32-S3 device that subscribes to the notifications of the vessel's Signal K server over WiFi and announces each alarm as a spoken sentence in the crew's language, ordered by severity and repeated until a person reacts.

Speech is synthesised entirely on the device with the PicoTTS engine and rendered through a MAX98357A class-D amplifier, so the annunciator depends on neither an internet connection nor a cloud service. Optionally, a language model on board or on the internet translates the alarms and rewords them for clarity. Two push buttons implement the acknowledge and snooze operations of an alarm-management system and, where the source supports it, propagate these operations back to the Signal K server so that every display on board stays consistent. An RGB LED and an optional OLED display provide redundant visual channels, which remain effective when the audio path has failed.

The firmware is an application of the [SensESP](https://github.com/SignalK/SensESP) framework and is maintained in this repository as [`examples/outlook_guardian.cpp`](https://github.com/OpenFairWind/S3-Outlook-Guardian/blob/main/examples/outlook_guardian.cpp); a dedicated printed circuit board in the HALMET form factor is provided under [`hardware/outlook_guardian`](https://github.com/OpenFairWind/S3-Outlook-Guardian/tree/main/hardware/outlook_guardian).

> **NMEA 2000 is not supported on the current board.** Signal K is its only source of alarms. The firmware contains code that reads NMEA 2000 alerts from the CAN bus while the server is not connected, for a later board; it has not been tested.

## Design goals

The design is driven by five requirements, which recur as the rationale for the decisions documented in the following pages.

| # | Requirement | Realisation |
|---|-------------|-------------|
| R1 | **Intelligibility.** An alarm must be understood without looking at a screen. | On-device text-to-speech of the alarm message, which starts with its severity in the language of the voice. |
| R2 | **Prioritisation.** The most dangerous condition must be heard first. | A severity-ordered speech scheduler with fair rotation among alarms of equal severity. |
| R3 | **Persistence without fatigue.** An alarm must recur until acted upon, and stop once it has been. | Periodic repetition; acknowledge and timed snooze, both reported back to Signal K. |
| R4 | **Autonomy.** The device must keep working when parts of the on-board network fail. | Speech synthesis on the device, without external services; a spoken alarm when the connection to the Signal K server is lost, as no other alarm can be received until it is back; fallback WiFi access point. |
| R5 | **Graceful degradation.** A fault in one output must not silence the others. | Independent audio, LED and display channels; an explicit, unmistakable audio-fault indication. |

## System overview

```mermaid
flowchart LR
  subgraph Sources["Alarm sources"]
    SK["Signal K server<br/>notifications.*"]
    N2K["NMEA 2000 bus<br/>PGN 126983 / 126985<br/>(not on the current board)"]
  end
  subgraph Device["Outlook Guardian (ESP32-S3)"]
    ARB{"Source<br/>arbitration"}
    TAB[("Alarm table")]
    SCH["Speech scheduler"]
    TTS["PicoTTS<br/>synthesis task"]
    UI["LED and OLED<br/>renderers"]
    BTN["Acknowledge /<br/>Snooze buttons"]
  end
  AMP["MAX98357A<br/>+ speaker"]
  SK -- "WebSocket deltas" --> ARB
  N2K -. "CAN 250 kbit/s" .-> ARB
  ARB --> TAB
  TAB --> SCH --> TTS -- "I2S, 16 kHz PCM" --> AMP
  TAB --> UI
  BTN --> TAB
  BTN -. "PUT …method" .-> SK
```

Alarms from any source are normalised into a single **alarm table**. Everything downstream — the speech scheduler, the LED, the display, the buttons — operates on that table and is therefore independent of where an alarm came from. The [architecture page](architecture.md) describes the internal model in detail.

Several devices can share one Signal K server. An optional [companion plugin](signalk_plugin.md) for the server shows the status of all of them in a web application, and lets other programs send them messages to speak.

## Reading guide

The documentation is organised in two parts. The **step-by-step guide** takes a reader from a bare development board to a device that speaks a test alarm; its steps are meant to be followed in order. The **reference** pages explain the behaviour and the internals, and are intended for integrators, maintainers and reviewers.

| Step | Page | Purpose |
|------|------|---------|
| 1 | [Assemble the hardware](hardware.md) | Bill of materials, wiring and on-board power supply |
| 2 | [Install the software and flash the firmware](building.md) | Tool-chain, source checkout, build and flashing |
| 3 | [Connect to WiFi and Signal K](first_start.md) | Network provisioning and Signal K access control |
| 4 | [Configure and test](usage.md) | Voice and alarm settings, an end-to-end test, daily operation |

| Reference | Contents |
|-----------|----------|
| [System architecture](architecture.md) | Software architecture, alarm life-cycle, scheduling, concurrency, resource budget and failure modes |
| [Translation](translation.md) | Translating and rewording the alarms with a local or remote language model |
| [Alarm sources](alarm_sources.md) | The precise semantics of Signal K notifications, and of NMEA 2000 alerts for a later board |
| [Signal K plugin](signalk_plugin.md) | The companion plugin: web application, API for spoken messages, several devices on one server |
| [Development notes](development.md) | Source layout, build-time options, tests and how to extend the firmware |

## Status and limitations

The firmware builds, flashes and starts on an ESP32-S3-DevKitC-1 N16R8, and its decision logic — notification parsing, path matching, alert identity, speech scheduling, text layout — is covered by host-side unit tests. End-to-end behaviour against live Signal K servers has not yet been validated systematically, NMEA 2000 is not supported on the current board and has not been tested, the companion plugin has been tested with simulated devices only, and the custom board (revision 0.1) has not been manufactured. The Outlook Guardian is an *aid* to the watchkeeper: it is not type-approved alarm equipment and must not be the sole means of detecting a hazardous condition.
