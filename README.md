<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/images/outlook_guardian_logo_dark.svg">
  <img src="docs/assets/images/outlook_guardian_logo.svg" alt="Signal K Outlook Guardian logo: a vessel seen from the bow, with sound waves, on a shield" width="400">
</picture>

# Signal K Outlook Guardian

The Outlook Guardian is a talking alarm annunciator for boats: an ESP32-S3 device that listens for vessel alarms and reads them out loud.

![Outlook Guardian prototype: an ESP32-S3 board, the I2S amplifier and a speaker in a waterproof enclosure](docs/assets/images/outlook_guardian_prototype.jpg)

* Speaks the message of every [Signal K](https://signalk.org) notification that is raised
* Announces that the connection to the Signal K server is lost
* Shows the severity of the alarm on the on-board RGB LED, which flashes red if the audio output does not work; a daily spoken self-test reveals a broken speaker
* Shows the IP address, the WiFi mode, the stream status and the latest notification on an optional SSD1306 OLED display
* Two push buttons acknowledge and snooze the alarms, and tell the Signal K server so
* The Signal K notification paths to announce and the welcome message are chosen in the web interface
* A spoken guide leads through the setup step by step, from joining the WiFi network to approving the device on the Signal K server
* Six languages (US and UK English, Italian, German, Spanish, French) with a choice of voice, speed and volume in the web interface
* Optionally translates the alarms into the language of the voice, and rewords them for clarity, with [any local or remote language model](docs/pages/outlook_guardian/translation.md) that has an OpenAI-compatible API, such as Ollama
* A [companion Signal K plugin](signalk-plugin/README.md) shows the status and the notifications of all the devices on board, as received and as spoken after the translation, in a web application, where they can be acknowledged and muted, and offers an API with which other programs make them speak. An administrator can define test notifications there and raise them at the press of a button
* Any number of devices can share a Signal K server
* Speech is synthesized on the device with PicoTTS and played through a MAX98357A I2S amplifier; no internet connection is needed

**NMEA 2000 is not supported on the current board:** Signal K is its only source of alarms. The firmware contains untested code that reads the NMEA 2000 alert messages (PGN 126983 and 126985) while the server is not connected, for a later board.

It is built with SensESP, and this repository is a fork of [SignalK/SensESP](https://github.com/SignalK/SensESP) that adds the application and the drivers it needs.

```mermaid
flowchart LR
  SK["Signal K server<br/>notifications.*"] -- WebSocket --> OG
  OG["Outlook Guardian<br/>alarm table + severity scheduler"] -- "PicoTTS, I2S" --> SPK(("Speaker"))
  OG --> LED(("RGB LED")) & OLED["OLED display"]
  BTN["Acknowledge / Snooze"] --> OG
  OG -. "PUT …method" .-> SK
  PLG["Companion plugin<br/>web application + API"] <-- "status, messages" --> SK
```

## Hardware

* ESP32-S3-DevKitC-1 N16R8 (16 MB flash, 8 MB PSRAM)
* MAX98357A I2S amplifier and a speaker
* Two push buttons
* SSD1306 128x64 I2C OLED display (optional)

| Function | GPIO |
|----------|------|
| Amplifier LRC / BCLK / DIN | 4 / 5 / 6 |
| CAN TX / RX, for a later board: leave free | 17 / 18 |
| Acknowledge button | 15 |
| Snooze button | 16 |
| Display SDA / SCL | 8 / 9 |
| RGB LED | 48 |

## Building and flashing

```sh
git clone --recursive https://github.com/OpenFairWind/S3-Outlook-Guardian.git
cd S3-Outlook-Guardian
pio run -e pioarduino_esp32s3 -t upload
```

The firmware is updated over USB. Over-the-air updates are not available, because the firmware with all six languages is too large to fit twice in the flash.

## Using it

On the first start the device opens a WiFi access point called `outlook-guardian`, with the password `thisisfine`, for entering the boat's WiFi settings at `http://192.168.4.1/`.
Approve its access request on the Signal K server with read/write permission, then open `http://outlook-guardian.local/` and choose the language and voice under *Speech and alarms*.

| LED | Meaning |
|-----|---------|
| Off | No alarm |
| Blue | Alert or caution |
| Yellow | Warning |
| Red | Alarm |
| Magenta, blinking fast | Emergency |

The LED blinks until the alarms have been acknowledged or snoozed.

## Signal K plugin

The plugin in [`signalk-plugin`](signalk-plugin/README.md) is optional and is installed on the Signal K server:

```sh
cd ~/.signalk && npm install /path/to/S3-Outlook-Guardian/signalk-plugin
```

Once it is enabled, other programs can send spoken messages:

```sh
curl -X POST http://localhost:3000/plugins/outlook-guardian/messages \
  -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"text": "Lunch is ready", "language": "en-GB", "voice": "Deep"}'
```

See [Signal K plugin](docs/pages/outlook_guardian/signalk_plugin.md) for the web application, the API and the setup of several devices.

## Outlook Guardian documentation

A step-by-step guide, from a bare board to a speaking device, is in [`docs/pages/outlook_guardian`](docs/pages/outlook_guardian/index.md):

1. [Assemble the hardware](docs/pages/outlook_guardian/hardware.md)
2. [Install the software and flash the firmware](docs/pages/outlook_guardian/building.md)
3. [Connect to WiFi and Signal K](docs/pages/outlook_guardian/first_start.md)
4. [Configure and test](docs/pages/outlook_guardian/usage.md)

Reference:

* [System architecture](docs/pages/outlook_guardian/architecture.md) - layering, alarm life-cycle, source arbitration, speech scheduling, concurrency, resource budget and failure modes
* [Translation](docs/pages/outlook_guardian/translation.md) - translating and rewording the alarms with a language model
* [Alarm sources](docs/pages/outlook_guardian/alarm_sources.md) - how Signal K notifications are handled, and NMEA 2000 alerts on a later board
* [Signal K plugin](docs/pages/outlook_guardian/signalk_plugin.md) - web application, API for spoken messages and several devices on one server
* [Development notes](docs/pages/outlook_guardian/development.md) - code structure, tests, languages and flash layout

The decision logic is unit tested on the host:

```sh
pio test -e native -f "native/test_outlook_guardian*"
```

The Signal K plugin has its own tests:

```sh
cd signalk-plugin && npm test
```

## Status

The firmware builds, flashes and starts on the board, and its decision logic passes the host unit tests. The audio output and the handling of live Signal K notifications have not yet been tested systematically against real equipment. The NMEA 2000 code has not been tested. The Signal K plugin has been tested on Signal K server 2.38.2 with simulated devices, not yet with a real one.

## License

* Firmware and everything else in this repository: Apache License 2.0, see [LICENSE](LICENSE)
* Outlook Guardian board design in [hardware/outlook_guardian](hardware/outlook_guardian): [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), see [hardware/outlook_guardian/LICENSE](hardware/outlook_guardian/LICENSE)

# About SensESP

The rest of this file is the README of SensESP, the framework this project is built on.

## Introduction

**TL;DR: [Click here for the Getting Started documentation!](https://signalk.org/SensESP/pages/getting_started/)**

SensESP is a [Signal K](https://signalk.org) sensor development toolkit for the [ESP32](https://en.wikipedia.org/wiki/ESP32) platform.
If you are a boater (or a professional developer!) who wants to build a custom Wi-Fi connected sensor for your boat, this is the toolkit you need.
SensESP runs on commonly available ESP32 boards and helps you get sensor readings from physical sensors and transform them to meaningful data for Signal K or other outputs.

SensESP is built on the [Arduino](https://github.com/espressif/arduino-esp32) software development framework, a popular open source platform for embedded development.
(Note that this refers only to the software stack - Arduino hardware is not supported.)
To automate the management of external libraries, it also heavily relies on PlatformIO, a cross-platform build system for embedded devices (in other words, Arduino IDE is not supported).

SensESP features include:

* High-level programming interfaces for sensor development
* Support for a wide range of common sensor hardware with a set of [add-on libraries](https://signalk.org/SensESP/pages/additional_resources/) - and if native support is missing, using existing Arduino libraries directly is also quite simple in most cases
* A Web configuration user interface for sensors, transforms, and output paths
* Easy on-boarding with a Wi-Fi configuration tool and fully automated server discovery
* Full Signal K integration with authentication, and transmission and reception of data
* Support for over-the-air (OTA) firmware updates
* Support for remote debugging over Wi-Fi

To use SensESP, you need an ESP32 development board and a way to power it from the boat's 12V or 24V nominal power system.
This can be done with commonly available ESP32DevKit boards and external DC-DC converters, or alternatively, the [Sailor Hat with ESP32 (SH-ESP32)](https://hatlabs.fi/product/sailor-hat-with-esp32/) has all these features baked into a developer-friendly board and enclosure kit.

Example use cases of SensESP include:

* Engine temperature measurement
* Switch input for bilge alarms
* Device control using relays
* Custom GPS and attitude sensors
* Engine RPM measurement
* Anchor chain counter
* Battery voltage and current measurement
* Tank level measurement
* Custom NMEA 2000 sensors

At heart, SensESP is a development toolkit, and not ready-made software.
This means that you will need to do some simple programming to use it.
Don't worry, though.
The project is newbie-friendly, so you don't need to know much to get started.
A lot of examples and tutorials are provided, and some related projects also provide ready-to-use firmware for specific use cases.

> **Prefer an AI-assisted path?** The [SensESP Workspace](https://github.com/hatlabs/SensESP-workspace)
> is a [Claude Code](https://code.claude.com/docs/en/quickstart) environment that
> guides you from a natural-language description of what you want to build all the
> way to firmware flashed on your device — no prior embedded experience required.
> It supports Hat Labs boards (HALMET, HALSER, SH-ESP32, SH-wg) and generic ESP32s.

## Documentation

To get started, [see the project documentation](https://signalk.org/SensESP/).

For reference, the old SensESP version 1 documentation is still available at the [repository wiki](https://github.com/SignalK/SensESP/wiki).

## Getting help

Discussion about SensESP happens mostly on the [Signal K Discord](https://discord.com/channels/1170433917761892493/1170433918592368684) on the #sensesp channel. To register as a new user, follow the invite link at [signalk.org](https://signalk.org/).

Another place for SensESP discussions is the [discussion board on the SensESP GitHub repository](https://github.com/SignalK/SensESP/discussions).

## Version 3

SensESP v3 is the current major version. Key changes from v2 include:

- Web frontend rewritten with Preact and Bootstrap, replacing the old JSONEditor-based UI
- Built-in WiFi manager replacing the external WiFiManager library, with simultaneous AP+STA support
- Explicit `ConfigItem` system for exposing objects to the web configuration UI
- Transport-agnostic networking supporting both WiFi and Ethernet
- New transforms: Join, Zip, Filter, Throttle, Repeat variants, Hysteresis
- Standard ESP-IDF logging replacing RemoteDebug

For migration instructions from v2, see the [Migration Guide](https://signalk.org/SensESP/pages/migration/).

### Development

The frontend project is in the `frontend` directory tree. To build the frontend,
you need to have Node and `pnpm` installed. Install the required dependencies:

```sh
./run install-frontend
```

Then build the frontend:

```sh
./run build-frontend
```

This will both build the project and save the deployment files in C++ source files suitable for embedding in the SensESP firmware.

To start the development server, run:

```sh
cd frontend
pnpm run dev
```
