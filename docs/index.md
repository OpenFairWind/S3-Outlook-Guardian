---
layout: default
title: Home
nav_order: 1
description: "The Signal K Outlook Guardian is a talking alarm annunciator for boats."
permalink: /
---
# Signal K Outlook Guardian

**A talking alarm annunciator for boats.** The Outlook Guardian listens for the alarms on board and reads them out loud, so that the crew knows what is wrong without having to look at a screen.

[Build one](pages/outlook_guardian/hardware.md){: .btn .btn-primary }
[Read the overview](pages/outlook_guardian/index.md){: .btn }
[Source code](https://github.com/OpenFairWind/S3-Outlook-Guardian){: .btn }

![Outlook Guardian prototype: an ESP32-S3 board, the I2S amplifier and a speaker in a waterproof enclosure](assets/images/outlook_guardian_prototype.jpg)

## Why

A buzzer tells you *that* something is wrong, but not *what*. Someone has to walk to a display and read the alarm before the crew can react. The Outlook Guardian says it instead: it receives the notifications of the boat's [Signal K](https://signalk.org) server over WiFi and speaks each alarm, the most severe first, until somebody acknowledges or snoozes it.

## What it does

* **Speaks the alarms** in one of six languages: US and UK English, Italian, German, Spanish and French, with a choice of voice, speed and volume
* **Works without the internet:** the speech is synthesized on the device
* **Shows the severity** on an RGB LED, and the details on an optional OLED display
* **Has two buttons,** to acknowledge and to snooze the alarms, which also tell the Signal K server
* **Reports its own faults:** it says when the connection to the server is lost, and the LED flashes red if the audio output does not work
* **Translates and rewords the alarms,** if you like, with a [language model](pages/outlook_guardian/translation.md) on board or on the internet
* **Works in groups:** several devices can share a Signal K server, and a [companion plugin](pages/outlook_guardian/signalk_plugin.md) shows them all in a web application and lets other programs make them speak

## How it works

```mermaid
flowchart LR
  SK["Signal K server"] -- "alarms, over WiFi" --> OG["Outlook Guardian"]
  OG --> SPK(("Speaker"))
  OG --> LED(("RGB LED"))
  OG --> OLED["OLED display"]
  BTN["Acknowledge /<br/>Snooze"] --> OG
  OG -. "acknowledged, snoozed" .-> SK
```

The device is made of an ESP32-S3 board, a small amplifier with a speaker, two push buttons and, optionally, a display. Signal K is its only source of alarms: NMEA 2000 is not supported on the current board.

## Get started

1. [Assemble the hardware](pages/outlook_guardian/hardware.md)
2. [Install the software and flash the firmware](pages/outlook_guardian/building.md)
3. [Connect to WiFi and Signal K](pages/outlook_guardian/first_start.md)
4. [Configure and test](pages/outlook_guardian/usage.md)

To learn how it works inside, read about the [system architecture](pages/outlook_guardian/architecture.md), the [alarm sources](pages/outlook_guardian/alarm_sources.md) and the [development notes](pages/outlook_guardian/development.md).

## Before you rely on it

The Outlook Guardian is a prototype and an *aid* to the watchkeeper. It is not type-approved alarm equipment, and it must not be the only means of detecting a dangerous condition. See [status and limitations](pages/outlook_guardian/index.md#status-and-limitations).

## Built with SensESP

The firmware is built with [SensESP](https://github.com/SignalK/SensESP), the Signal K sensor development toolkit for the ESP32. This project is a fork of it, and the other pages in the menu document the toolkit itself.
