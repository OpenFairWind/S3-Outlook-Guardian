---
layout: default
title: Development notes
parent: Outlook Guardian
nav_order: 60
---

# Development notes

These notes are for maintainers who change or extend the firmware. They complement the design description in [System architecture](architecture.md) with the practical details: where things are, how they are built and tested, and which parts of the framework were modified.

## Files

| File | Contents |
|------|----------|
| `examples/outlook_guardian.cpp` | The application |
| `examples/outlook_guardian_logic.h` | Pure, hardware-independent logic of the application, unit tested on the host |
| `test/native/test_outlook_guardian/` | Host unit tests of that logic |
| `examples/outlook_guardian_setup_guide.h` | The voice-guided setup: which step to speak and when, and its sentences in every language |
| `test/native/test_outlook_guardian_setup_guide/` | Host unit tests of the guide |
| `examples/outlook_guardian_llm.h` | The translation with a language model: the prompt, the glossary, the request and the checks on the answer |
| `test/native/test_outlook_guardian_llm/` | Host unit tests of the translation |
| `examples/outlook_guardian_16MB.csv` | Flash partition table |
| `src/sensesp/system/pico_tts.h` | `PicoTTS`: queued text-to-speech output |
| `src/sensesp/system/max98357a.h` | `MAX98357A`: I2S amplifier driver |
| `lib/picotts/` | PlatformIO wrapper around the `esp-picotts` submodule, with support for several built-in languages |
| `signalk-plugin/` | The [companion Signal K plugin](signalk_plugin.md), its web application and its tests |
| `platformio.ini` | The `[esp32s3]` board section and the `pioarduino_esp32s3` environment |

## Application structure

`outlook_guardian.cpp` is organised around one table of alarms, filled by either source:

- `GuardianConfig` holds the settings shown in the web interface.
- `AlarmLed` replaces the SensESP system status LED and shows the alarm state, or the audio fault set by `setup()` when the I2S output or the speech engine does not start. In that case `tts` stays null and nothing is spoken.
- `handle_sk_notification()` turns a Signal K notification into an alarm.
- `handle_n2k_message()` collects the NMEA 2000 alert messages, and `raise_n2k_alarms()` turns them into alarms once their sentence can be composed.
- `process_alarms()` runs ten times a second. It wakes up snoozed alarms, picks the next alarm to speak and updates the LED. `continue_alarm()` speaks a long alarm one piece at a time.
- `process_translations()` gets the alarms translated by the language model set in `TranslationConfig`. `translation_task()` makes the requests, so that a slow server does not hold up the event loop.
- `acknowledge_alarms()` and `snooze_alarms()` are called by the buttons. `mute_alarm()` snoozes one alarm, for the time that `mute_time()` finds for its path.
- `update_display()` draws the network and stream status and `latest_notification` on the SSD1306 display, if one answers on the I2C bus. It sends a frame only when the picture has changed. Without a display it does nothing but look for one every ten seconds.
- `outlook_guardian_logic.h` contains the decisions that need no hardware: the mapping of Signal K states and NMEA 2000 alert types to severities, glob matching of notification paths, the NMEA 2000 alert identity, the speech ordering and repetition rules, UTF-8 to CP437 conversion and word wrapping for the display.
- `receive_message()` checks and queues a message received as a PUT on `outlookGuardian.<id>.message`, `process_messages()` speaks the queue one piece at a time, and `publish_status()` sends the status to the server when it has changed and every 15 seconds. `setup_companion()` creates the paths.
- `SourcesConfig` holds the Signal K paths and the NMEA 2000 alert types and categories to announce. `setup()` creates one `NotificationListener` per path, which is why a change needs a restart.
- `check_alarm_source()` switches between Signal K and NMEA 2000 as the server connection comes and goes.

Everything runs on the SensESP event loop, except the speech synthesis, in its own task inside `PicoTTS`, and the requests to the language model.

```mermaid
flowchart TB
  setup["setup()"] --> app["SensESPAppBuilder<br/>(AlarmLed as status LED)"]
  setup --> cfg["GuardianConfig · SourcesConfig"]
  setup --> audio["MAX98357A.begin() → PicoTTS.begin()"]
  setup --> lst["NotificationListener × N paths"]
  setup --> n2k["tNMEA2000_esp32 (listen-only)"]
  setup --> btn["Debounced buttons"]
  lst -- parse_value --> hsk["handle_sk_notification()"] --> ra["raise_alarm()"]
  n2k -- "ParseMessages, 1 ms" --> hn["handle_n2k_message()"] --> corr[("n2k_alerts")]
  loop100["every 100 ms"] --> cas["check_alarm_source()"] --> rn["raise_n2k_alarms()"] --> pt["process_translations()"] --> pa["process_alarms()"] --> pm["process_messages()"] --> st["process_self_test()"] --> apf["check_access_point_fallback()"] --> ud["update_display()"] --> ps["publish_status()"]
  corr --> rn --> ra
  ra --> tab[("alarms")]
  tab --> pa -- say --> tts["PicoTTS queue"]
  put["MessageListener"] --> rm["receive_message()"] --> msgs[("messages")] --> pm -- say --> tts
  btn --> ack["acknowledge_alarms() / snooze_alarms()"] --> tab
```

## Languages

PicoTTS supports six languages, with one voice each. All of them are built in:

```ini
custom_picotts_languages = en-US, en-GB, it-IT, de-DE, es-ES, fr-FR
```

The first one is the default. Each language adds between 0.9 and 1.4 MB to the firmware.

The words used for the composed sentences are in the `kPhrases` table in `outlook_guardian.cpp`.

The voice variants are in the `kVoices` table. They are applied with PicoTTS markup: the text is wrapped in `<pitch level="…">` and `<speed level="…">` tags before it is handed to the engine.

## Flash layout and OTA

With all six languages the firmware is about 8.3 MB. Two copies do not fit in 16 MB, so the partition table has a single 10 MB application partition and over-the-air updates are not possible:

| Partition | Size |
|-----------|------|
| nvs | 20 KB |
| otadata | 8 KB |
| app0 | 10 MB |
| spiffs (configuration) | 5.9 MB |
| coredump | 64 KB |

To get OTA updates back, build fewer languages so that the firmware fits in 6.4 MB, and use the stock two-partition table. With two languages the firmware is about 4.1 MB:

```ini
board_build.partitions = default_16MB.csv
custom_picotts_languages = en-US, it-IT
```

Changing the partition table moves the configuration filesystem, so the device's settings, including WiFi, have to be entered again.

## Changes to the SensESP framework and libraries

- `SensESPAppBuilder::set_system_status_led()` and `SensESPApp::set_system_status_led()` accept any `BaseSystemStatusLed` instead of only the monochrome `SystemStatusLed`. This is what lets the application install its own RGB LED handler.
- `PicoTTS::say()` takes an optional volume for a single utterance.
- `SENSESP_SK_WS_BUFFER_SIZE` is raised to 4096 bytes in the `[esp32s3]` section, for the [status and the messages](architecture.md#7-companion-plugin).
- `SENSESP_MAX_RECEIVED_VALUE_UPDATES` is raised from 20 to 200 in the same section. After a subscription the server sends every notification within a few milliseconds, faster than the event loop takes them, and those that do not fit the queue are lost.
- `SENSESP_SK_WS_PING_INTERVAL_S` and `SENSESP_SK_WS_PONG_TIMEOUT_S` set how soon a dead connection to the server is noticed. The `[esp32s3]` section sets 5 and 15 seconds; other boards keep the 10 and 120 seconds of the WebSocket client.
- `PicoTTS::failures()` and `PicoTTS::is_failing()` tell whether the speech was played.
- `SKWSClient` puts a WebSocket message that arrives in several pieces back together (`signalk_ws_reassembler.h`). It used to be lost.
- `lib/picotts` adds run-time voice selection to the upstream engine without modifying its sources: `picotts_set_language()` selects the voice for the next `picotts_init()`, and `picotts_has_language()` tells whether a voice is built in without changing the selection. The application uses the latter to offer only the built-in languages in the web interface. It also lets the engine speak texts longer than its input buffer, on which upstream freezes.

## Tests

The hardware-independent logic is tested on the development host:

```bash
pio test -e native -f native/test_outlook_guardian
pio test -e native -f native/test_outlook_guardian_setup_guide
pio test -e native -f native/test_outlook_guardian_llm
```

The suite covers the Signal K state mapping, glob matching including back-tracking, the NMEA 2000 severity, state and identity rules, CP437 conversion of accented and multi-byte characters, word wrapping at the display width, the speech ordering and repetition rules across the wrap of `millis()`, and the splitting of messages into pieces. To compile-check the whole application, build it:

```bash
pio run -e pioarduino_esp32s3
```

The plugin needs Node.js 20 or later and nothing else:

```bash
cd signalk-plugin && npm test
```

The framework's on-target tests (`test/system`) run on the board itself, connected through its native USB port:

```bash
pio test -e pioarduino_esp32s3_test
```

This environment builds the tests without the application and reports the results on the native USB port instead of UART0. The tests replace the firmware on the board, so [flash the application](building.md) again afterwards. The settings stored on the board are kept. `system/test_pico_tts` speaks texts longer than the buffers of the speech engine and takes about a minute; it needs no amplifier. It also makes the engine fail, through the `PICOTTS_FAULT_INJECTION` build flag of this environment, to check that the speech recovers.

A new decision rule belongs in `outlook_guardian_logic.h` together with a test, rather than inline in the application, whenever it can be expressed without Arduino types.

## The Signal K plugin

`signalk-plugin/` is plain JavaScript without dependencies or a build step; its files are listed in its [README](https://github.com/OpenFairWind/S3-Outlook-Guardian/blob/main/signalk-plugin/README.md). The names of the paths and the fields of the status and message objects are a contract between three places, which must be changed together:

| Place | Role |
|-------|------|
| `fill_status()`, `receive_message()`, `report_message()`, `receive_mute()` and `publish_alarms()` in `outlook_guardian.cpp` | Produces the status, takes the messages and the requests to mute, and reports on them |
| `signalk-plugin/lib/` | Validates the requests, delivers them, logs the alarms, and describes the API in `openapi.json` |
| `signalk-plugin/public/app.js` | Shows the status and the notifications |

The languages and voices are part of the status, so the plugin and the web application follow the firmware without a change.

## Continuous integration and delivery

Two GitHub Actions workflows cover what this fork adds to SensESP; the framework keeps its own `ci.yml` and `docs.yml`.

```mermaid
flowchart LR
  PR["push to main / development<br/>or pull request"] --> CI
  subgraph CI["outlook_guardian.yml"]
    UT["Host unit tests<br/>pio test -e native"]
    PT["Plugin tests<br/>npm test"]
    FW["Firmware builds<br/>outlook_guardian · max98357a_tone ·<br/>picotts_shallow_water · picotts_app"]
    HW["Board ERC + DRC<br/>kicad/kicad:10.0"]
  end
  FW --> ART[("firmware artifact")]
  TAG["tag outlook-guardian-vX.Y.Z"] --> REL["outlook_guardian_release.yml"]
  REL --> GHR[("GitHub release:<br/>factory and app images,<br/>Signal K plugin, gerbers, BOM, PDFs, SHA256SUMS")]
```

| Workflow | Trigger | What it checks or produces |
|----------|---------|----------------------------|
| `outlook_guardian.yml` | Push to `main` or `development`, pull request, manual | All host unit tests; the tests of the Signal K plugin; the application and the three test programs built for the ESP32-S3, with the image size checked against the 10 MB partition; ERC and DRC of the board with `hardware/outlook_guardian/tools/ci_check.py`, which fails on errors, unconnected items and schematic/board differences. The application image is kept as an artifact for 30 days. |
| `outlook_guardian_release.yml` | Tag `outlook-guardian-v*`, manual | Builds the firmware and publishes a GitHub release with the complete image (written at 0x0), the application image (written at 0x10000), the packaged Signal K plugin, the board's manufacturing files and their checksums. A tag with a suffix, such as `-rc1`, makes a pre-release; a manual run only uploads the files as an artifact. |
| `docs.yml` | Push to `main`, pull request | Builds the documentation site. In this fork it deploys to GitHub Pages only once Pages is enabled with GitHub Actions as its source and the repository variable `DEPLOY_PAGES` is set to `true`. |

To publish a release:

```bash
git tag outlook-guardian-v1.0.0
```

```bash
git push origin outlook-guardian-v1.0.0
```

## Extending the firmware

| To add | Change |
|--------|--------|
| A language for the composed NMEA 2000 sentences | A row of `kPhrases` (the voice itself must be one PicoTTS supports) |
| A term or abbreviation for the translation | A row of `llm_glossary()` or of `kAbbreviations` in `outlook_guardian_llm.h`, with a test |
| A voice variant | A row of `kVoices` (name and pitch in percent) |
| A setting | A member and its JSON key in `GuardianConfig::to_json()`/`from_json()`, and its schema in `ConfigSchema(const GuardianConfig&)` |
| A field of the status | `fill_status()`, the `Device` schema in `openapi.json`, and `deviceCard()` in `app.js` |
| An alarm source | An adapter that calls `raise_alarm()` with a unique key prefix and erases its keys when the condition clears; extend `check_alarm_source()` if it competes with the existing sources |

## Not verified

The firmware has been built, flashed and seen to start on an ESP32-S3-DevKitC-1 N16R8, and its pure logic passes the host tests. The following have not yet been tested against real equipment: the audio output in each language and voice, the handling of live Signal K notifications including the button requests, the reception of NMEA 2000 alerts, the SSD1306 display, the closing of the fallback access point, the audio fault indication on the LED, and the status and spoken messages of the companion plugin. The plugin itself has been tested on Signal K server 2.38.2 with simulated devices. The prompt, the request and the checks of the translation have been tried on the host with `translategemma:4b` and `qwen2.5:3b` on Ollama 0.40. On the board, an alarm from a live Signal K server has been translated by `translategemma:4b` and heard in Italian; servers with HTTPS or an API key have not been tried.
