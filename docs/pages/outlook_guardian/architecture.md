---
layout: default
title: System architecture
parent: Outlook Guardian
nav_order: 45
---

# System architecture
{: .no_toc }

This page describes the Outlook Guardian firmware as a system: how it is layered, how an alarm is represented and how it evolves, how competing alarms are scheduled for speech, how work is divided between execution contexts, what resources it consumes, and how it behaves when parts of it fail. It is written for readers who want to review, maintain or extend the design; operating instructions are in the [step-by-step guide](index.md#reading-guide).

1. TOC
{:toc}

## 1. Layered structure

The firmware follows a strict layering in which each layer depends only on the ones below it. The application layer contains all domain knowledge — what an alarm is and how the crew is to be informed — while the lower layers are reusable and domain-agnostic.

```mermaid
flowchart TB
  subgraph L4["Application — examples/outlook_guardian.cpp"]
    direction LR
    CFG["GuardianConfig<br/>SourcesConfig<br/>TranslationConfig"]
    ALM["Alarm table<br/>and scheduler"]
    SKH["Signal K<br/>adapter"]
    NKH["NMEA 2000<br/>adapter"]
    PRES["LED / OLED<br/>presenters"]
    CMP["Companion<br/>status and messages"]
  end
  subgraph L3["Pure logic — examples/outlook_guardian_logic.h, outlook_guardian_setup_guide.h, outlook_guardian_llm.h"]
    LOGIC["glob matching · severity maps · alert identity ·<br/>speech ordering · speech splitting · device id ·<br/>UTF-8→CP437 · word wrap · setup guide ·<br/>translation request and checks"]
  end
  subgraph L2["Framework and drivers"]
    direction LR
    SENS["SensESP<br/>(WiFi, WebSocket, web UI,<br/>configuration, event loop)"]
    PTTS["PicoTTS<br/>(queued speech)"]
    MAX["MAX98357A<br/>(I2S output)"]
    N2KL["NMEA2000 +<br/>TWAI driver"]
    GFX["Adafruit<br/>SSD1306/GFX"]
  end
  subgraph L1["Hardware — ESP32-S3-WROOM-1 N16R8"]
    HW["Wi-Fi · TWAI (CAN) · I2S · I2C · GPIO · RMT LED · 8 MB PSRAM · 16 MB flash"]
  end
  L4 --> L3
  L4 --> L2
  L2 --> L1
```

The **pure-logic layer** deserves a note. Every decision that can be expressed without hardware — whether a notification path matches a subscription pattern, which of two alarms is spoken first, how an NMEA 2000 alert is identified, how a message is laid out on a 21-column display — is isolated in headers that depend only on the C++ standard library. This makes the most error-prone part of the firmware verifiable on a development host, without a device, as part of the ordinary test suite (see [§10](#10-verification)).

## 2. The alarm model

### 2.1 Normalisation

Both input adapters translate their protocol into the same record, keyed by a source-specific identifier: the Signal K path (e.g. `notifications.propulsion.port.temperature`) or a synthetic NMEA 2000 key (`n2k:<system>/<subsystem>/<id>/<source NAME>/<instance>/<index>/<occurrence>`).

| Field | Meaning |
|-------|---------|
| `severity` | One of *alert*, *warning*, *alarm*, *emergency*, totally ordered |
| `message` | The sentence to speak and display |
| `audible` | Whether the source wants the alarm to sound (Signal K `method` contains `sound`; NMEA 2000 state is not *Silenced*) |
| `silenced`, `had_sound` | Signal K only: whether somebody has silenced it, as opposed to a source that sent it without sound |
| `remote_acknowledged` | Acknowledged elsewhere on the network |
| `acknowledged`, `snoozed`, `snoozed_at_ms`, `snooze_ms` | Local operator actions, and the mute time of this alarm |
| `spoken`, `spoken_at_ms`, `raised_at_ms` | Speech history, used by the scheduler |
| `heard` | Whether the current message has been given to the voice and not been lost to a failure: the buttons act only on such alarms |
| `plain` | The message without its calculations: what is spoken and translated |
| `translated`, `translation` | What to speak instead of the message, once the language model has answered |
| `rejection`, `announced` | Why its answer was rejected, and the latest announcement, both only for the web application |
| `method`, `method_before_snooze`, `silenced_on_server` | Signal K only: the indication method, kept so that a snooze can be undone |

The table holds at most 32 alarms. When it is full, a new alarm displaces the least severe entry, provided that entry is strictly less severe; a flood of low-priority alerts therefore cannot lock an emergency out.

### 2.2 Life-cycle

An alarm is a small state machine driven by three kinds of event: updates from its source, operator actions and the passage of time.

```mermaid
stateDiagram-v2
  [*] --> Pending : raised by source
  Pending --> Acknowledged : Acknowledge button<br/>or remote acknowledgement
  Pending --> Snoozed : Snooze button<br/>or MUTE in the web application
  Snoozed --> Pending : mute time elapsed
  Snoozed --> Acknowledged : Acknowledge button
  Acknowledged --> Pending : severity or message changed
  Snoozed --> Pending : severity or message changed
  Pending --> Pending : severity or plain message changed<br/>(announced afresh)
  Pending --> [*] : cleared by source
  Acknowledged --> [*] : cleared by source
  Snoozed --> [*] : cleared by source
```

Two invariants govern the diagram:

1. **A change is a new alarm.** If the severity or the message of an alarm changes — a warning escalates to an alarm, or a level crosses a second threshold — every operator action taken on the earlier version is discarded and the alarm is announced again. Acknowledging a condition is not consent to ignore its deterioration.
2. **Only the source clears.** Neither button removes an alarm. The LED stays lit, steadily, for as long as the condition exists, so that an acknowledged hazard remains visible.

Only alarms in the *Pending* state that are also `audible`, or sent without sound if the user wants to hear those, are eligible for speech. The LED blinks while at least one alarm is *Pending* and is steady otherwise.

## 3. Arbitration between sources

> **NMEA 2000 is not supported on the current board.** Signal K is its only source of alarms, and there is no fallback while the server is not connected. What follows about NMEA 2000 describes code that is in the firmware for a later board and has not been tested.

A Signal K server connected to the NMEA 2000 backbone already converts NMEA 2000 alerts into Signal K notifications. Listening to both sources at once would therefore announce most alarms twice. The firmware instead treats the two sources as primary and standby:

```mermaid
stateDiagram-v2
  direction LR
  [*] --> NMEA2000
  NMEA2000 : NMEA 2000 is authoritative
  NMEA2000 : (Signal K alarms dropped)
  SignalK : Signal K is authoritative
  SignalK : (NMEA 2000 alerts ignored and dropped)
  NMEA2000 --> SignalK : WebSocket connected
  SignalK --> NMEA2000 : WebSocket lost
```

When the authority changes, the alarms of the other source are discarded, because they are no longer being kept up to date; the new source re-asserts whatever is still active (Signal K re-sends the current notification values on subscription, NMEA 2000 equipment re-broadcasts active alerts). The cost of this design is a possible double announcement during the few seconds between power-up and the first Signal K connection; its benefit is that a WiFi outage, a server crash or a missing server degrades the device to bus-level operation instead of silencing it.

Losing the server is announced as an alarm of the device itself, under the key `device:signalk` (`check_alarm_source()`, `link_loss_due()`). It takes over the severity of the worst alarm lost, since the LED would otherwise go off while the hazard may still be there. The WebSocket client pings the server every 5 seconds and gives up after 15 seconds without an answer (`SENSESP_SK_WS_PING_INTERVAL_S`, `SENSESP_SK_WS_PONG_TIMEOUT_S`); its own default is two minutes. The [rules](alarm_sources.md#when-the-server-is-not-connected) are in Alarm sources.

## 4. Correlating NMEA 2000 alert messages

NMEA 2000 describes an alert in two independent messages: **PGN 126983 *Alert*** carries the type, category and state; **PGN 126985 *Alert Text*** carries the human-readable description and location. They share an identifying header but may arrive in either order, and the text may be absent.

```mermaid
sequenceDiagram
  autonumber
  participant Bus as NMEA 2000 bus
  participant Adp as N2K adapter
  participant Tab as Alarm table
  Bus->>Adp: PGN 126985 Alert Text (id 12, "Low oil pressure", "Engine room")
  Note over Adp: text stored, alert not yet raised
  Bus->>Adp: PGN 126983 Alert (id 12, Warning, Technical, Active)
  Adp->>Tab: raise "Technical warning. Low oil pressure. Engine room."
  Bus->>Adp: PGN 126983 Alert (id 12, state Normal)
  Adp->>Tab: clear
```

The adapter keeps a correlation table indexed by the alert identity — system, sub-system, alert ID, source NAME, data-source instance and index, and occurrence number. The **alert type and category are deliberately excluded** from the identity: they are attributes that the source may change, and an alert that escalates from *warning* to *alarm* must remain the same alarm instead of leaving a stale copy of its earlier self behind.

An alert is raised as soon as its text is known, or after a grace period of 2 s without text, in which case its number is spoken instead of a description. A text that arrives later changes the message and, by invariant 1, triggers a fresh announcement. A text whose *Alert* never arrives — for example after the alert has already been cleared — is an orphan; orphans are dropped after 30 s and are the first to give way when the correlation table (32 entries) is full.

## 5. Feedback to Signal K

Signal K does not define a dedicated acknowledgement message. By convention, displays signal that an alarm has been handled by rewriting its `method` field, which every other subscriber then observes. The Outlook Guardian participates in this convention in both directions.

```mermaid
sequenceDiagram
  autonumber
  actor Crew
  participant OG as Outlook Guardian
  participant SK as Signal K server
  participant MFD as Other displays
  SK->>OG: delta notifications.bilge {state: alarm, method: [visual, sound]}
  OG->>Crew: "Bilge water level high" (repeated)
  Crew->>OG: Snooze
  OG->>SK: PUT notifications.bilge.method = ["visual"]
  SK-->>OG: delta … method: [visual]   (now silent everywhere)
  SK-->>MFD: delta … method: [visual]
  Note over OG: mute time elapses
  OG->>SK: PUT notifications.bilge.method = [visual, sound]  (restored)
  SK-->>OG: delta … method: [visual, sound]
  OG->>Crew: "Bilge water level high"
  Crew->>OG: Acknowledge
  OG->>SK: PUT notifications.bilge.method = []
```

A snooze is a *temporary* change of shared state and must not outlive its purpose. The value of `method` before the snooze is therefore remembered and written back both when the mute time elapses and when the alarm changes while snoozed — otherwise a deteriorating condition could remain silent on every device on board. Only the device that silenced the notification writes it back: one snoozed on a second device after that would otherwise restore the silence. It is not written back if another device has acknowledged the alarm meanwhile, and a snooze is kept while the server connection is down, to be undone after it. On NMEA 2000 the device is a listen-only node; operator actions there are local to the device.

## 6. Speech scheduling

At most one sentence is spoken at a time. Every 100 ms the scheduler selects, among the alarms that are *Pending*, *audible*, non-empty and *due*, the one that ranks first under the following order:

1. **Higher severity first.**
2. Among equal severities, an alarm **never spoken** precedes one being repeated.
3. Among repeated alarms of equal severity, the one that has **waited longest** since it was last spoken.

An alarm is *due* if it has never been spoken or if it was last spoken more than the configured repeat interval ago (a zero interval means "speak once").

```mermaid
flowchart TD
  A([every 100 ms]) --> B{TTS idle?}
  B -- no --> Z([wait])
  B -- yes --> C[collect Pending ∧ audible ∧ due alarms]
  C --> D{any?}
  D -- no --> Z
  D -- yes --> E["pick max by (severity, never-spoken, waiting time)"]
  E --> F[mark spoken, record time]
  F --> G[wrap in voice/speed markup and queue to PicoTTS]
  G --> Z
```

An alarm may be so brief that it clears while it waits for its translation or its turn. `clear_alarm()` then moves it to `cleared_alarms`, and it is spoken once, unless it was acknowledged or muted, by a button too. After 30 seconds it is dropped, because it would be taken for a new alarm. If it is raised again before it was spoken, it goes on waiting from where it was.

A long alarm is spoken in pieces of at most 160 bytes, like the [messages](#messages). Between two pieces the scheduler drops the rest if the alarm has cleared, changed or been answered, or if a more severe alarm is due. The interrupted alarm is then spoken again from the start. An alarm of the same severity waits for the end of the current one.

The order has two intended properties. Within a severity class it is a round-robin, so no alarm of that class is starved. Across classes it is a strict priority, so a persistent emergency *does* pre-empt lower classes indefinitely — the desired behaviour for an annunciator, where a lesser alarm must not interrupt the announcement of a greater one. All time comparisons use unsigned modular arithmetic on `millis()`, so the scheduler remains correct across the counter's wrap after 49.7 days of uptime, a realistic duration on a cruising vessel.

### Translation

`llm_plain()` first takes [calculations](translation.md#calculations-are-not-read-out) out of the message, when the alarm is raised. The result, `plain`, is what is spoken without a translation, what the language model gets, and what decides whether a changed message is announced anew.

With a [language model](translation.md) set up, `process_translations()` runs before the scheduler. It hands the most severe untranslated alarm to the translation task, one at a time, and keeps the last 32 results for alarms that come back. The scheduler holds an alarm that has never been spoken back until its translation is there, but for no longer than the configured time since it was raised; the time does not start again if the message changes meanwhile. After that, and from a failed request until one succeeds, the original is spoken. A translation that arrives later marks the alarm as not spoken, so that it is heard at once.

`llm_accepts()` compares every answer with the notification before it is used. A rejected answer is remembered as "speak the original" and not asked for again. A failed request stops all requests for a minute. Nothing waits for a translation until one has succeeded again.

### Messages

Messages sent by other programs (see [§7](#7-companion-plugin)) wait in a queue of their own, of eight entries. Each is split into pieces of at most 160 bytes, at the end of a sentence where possible. A piece is spoken only when the engine is idle after the alarm scheduler has run, so an alarm that is due waits for one piece at most, and the message continues after it. The limit also keeps a piece and its markup within the 256-byte input queue of PicoTTS, beyond which the event loop would block while it speaks.

Language, voice and speed travel with each utterance as an engine language and markup. The volume is a property of the utterance in the `PicoTTS` queue, applied while its samples are played, so it does not affect the sentence before or after it.

### The setup guide

Until the device has been set up once, a spoken guide leads the user through the setup. Twice a second the application collects what it can observe: whether WiFi credentials are stored, whether a phone is on the access point, why the last attempt to join the network failed, and the state of the Signal K access request. `setup_step()` derives the current step from these facts alone, so the guide follows the user whatever order things happen in, also across the restart in the middle. `SetupGuide` decides when to speak: on a new step or problem once it has lasted two seconds, and again every minute, up to five times.

The guide has the lowest priority, after alarms and messages. Its instructions are queued one sentence at a time, and only while no alarm is waiting to be spoken, so an alarm is delayed by one sentence at most.

## 7. Companion plugin

The device exposes itself to the Signal K server on four paths, `outlookGuardian.<id>.status`, `outlookGuardian.<id>.alarms`, `outlookGuardian.<id>.message` and `outlookGuardian.<id>.mute`. The id is derived from the MAC address, so that several devices can share a server without configuration or coordination.

```mermaid
sequenceDiagram
  autonumber
  participant App as Third-party program
  participant PL as Plugin
  participant SK as Signal K server
  participant OG as Outlook Guardian
  OG->>SK: status, on change and every 15 s
  SK->>PL: status
  App->>PL: POST /messages {text, voice, …}
  PL->>SK: PUT outlookGuardian.<id>.message
  SK->>OG: PUT, over the device's WebSocket
  OG-->>SK: 200
  SK-->>PL: completed
  PL-->>App: 202 {id, state: sent}
  OG->>SK: message {id, state: queued, speaking, spoken}
  SK->>PL: progress
```

Messages are delivered as PUT requests rather than published as values. The server routes a PUT to the client that publishes the path and reports whether it arrived. A published value would instead be stored and replayed to a device that reconnects, which would speak an old message again. For the routing to work the device publishes the `message` and `mute` paths as soon as it is connected, and again every 15 seconds, since the first ones can be lost while the connection settles.

The `alarms` path carries the alarm table. With 32 alarms it does not fit one WebSocket message, so it is sent in pages of at most 1200 bytes, one per second, which leaves room for a status sent at the same time: `{"seq": 7, "page": 0, "pages": 2, "alarms": [{"source", "key", "state", "status", "message", "spoken"}, …]}`. `spoken` is what the device has last said about the alarm, `{"text", "language", "translation", "reason"}`, or null. It is recorded when the speech starts, and reset when the message changes. The plugin takes a list once it has all the pages of the same `seq`; if one is lost, it waits for the next list, 15 seconds later at most. After a connection the device waits five seconds before it sends the first list, since its table is empty until the server has sent the notifications, and the plugin would take all the alarms for cleared.

The plugin keeps a log of these lists. While a device is offline, or if its firmware has no list, whether an alarm is still raised is read from the notifications on the server. The ACK button of the web application does not involve the device either: it writes the `method` of the notification, as in [Alarm sources](alarm_sources.md#what-the-buttons-send), and every device follows as it would follow any other display. A mute has to end, so it belongs to one device: MUTE is a PUT on its `mute` path, which starts the same snooze as the button, and the device reports for how long.

[Test notifications](signalk_plugin.md#test-notifications) are published by the plugin as deltas below `notifications.test.`, a branch of their own: on the path of a real alarm, clearing the test would clear the alarm too. The prefix and the *Test:* in front of the message are added by the plugin, not by the web application, so no client of the API can leave them out. Their routes are registered without an access level, for which the server demands an administrator.

The status and a message with its overhead do not fit the 1 KB WebSocket buffer that SensESP uses by default, and an incoming message larger than the buffer is lost. The build therefore sets `SENSESP_SK_WS_BUFFER_SIZE` to 4096 bytes, which is also the largest message SensESP accepts, and the firmware does not compile with less.

## 8. Concurrency model

The firmware uses two execution contexts, and a third for the requests to the language model, and confines all shared mutable state to one of them.

```mermaid
flowchart LR
  subgraph Core1["Core 1 — Arduino loop / SensESP event loop"]
    EV["onRepeat 1 ms: NMEA 2000 ParseMessages"]
    EV2["onRepeat 100 ms: arbitration → N2K correlation →<br/>translations → scheduler → messages → setup guide → self-test →<br/>Wi-Fi fallback → display → status"]
    EV3["onRepeat 50 ms: PicoTTS queue"]
    EV4["WebSocket deltas · button interrupts (debounced)"]
  end
  subgraph Core0["Core 0 — PicoTTS task (priority 2)"]
    SYN["text analysis → signal generation → gain → I2S write"]
  end
  subgraph Any["Any core — translation task (priority 1)"]
    LLM["HTTP request to the language model"]
  end
  EV2 -- "job queue" --> LLM
  LLM -- "result queue" --> EV2
  EV3 -- "picotts_add(text)" --> SYN
  SYN -- "volatile flags:<br/>speaking, got_samples, failed" --> EV3
  SYN -- "DMA" --> I2S[(I2S FIFO)]
```

The alarm table, the correlation table, the message queue and the display are touched exclusively from the event loop, so they need no locking. The speech and translation settings are also changed by the web server, in its own task, and are guarded by a mutex. A translation job belongs to one side at a time and is passed through two queues. The synthesis task communicates with the event loop only through the engine's own input queue and a handful of single-word `volatile` flags, each written by one side and read by the other. Synthesis, which is CPU-intensive and blocks on the I2S DMA, therefore never delays the reception of alarms or the response to a button.

## 9. Resource budget

| Resource | Use | Notes |
|----------|-----|-------|
| Flash, application | 8.33 MB of a 10 MB partition | Dominated by the six PicoTTS voices (0.9–1.4 MB each) |
| Flash, configuration | 5.9 MB SPIFFS | Settings of SensESP and of the application |
| Internal SRAM, static | ≈ 54 KB of 320 KB | As reported by the linker |
| PSRAM | ≈ 1.1 MB while the engine runs | PicoTTS working memory; the reason the N16R8 variant is required |

```mermaid
pie showData title 16 MB flash layout (KB)
  "Bootloader and partition table" : 36
  "NVS and OTA data" : 28
  "Application (10 MB)" : 10240
  "SPIFFS configuration" : 6016
  "Core dump" : 64
```

The single application partition is a conscious trade-off: two images of 8.4 MB do not fit in 16 MB, so over-the-air updates are sacrificed for language coverage. Building fewer voices restores OTA (see [Development notes](development.md#flash-layout-and-ota)).

## 10. Verification

| Level | What is checked | How |
|-------|-----------------|-----|
| Host unit tests | Signal K state mapping, glob matching (including back-tracking), NMEA 2000 severity, state and identity, UTF-8 → CP437 conversion, word wrapping, speech ordering and repetition across the `millis()` wrap, splitting of messages, device id | `pio test -e native -f native/test_outlook_guardian` |
| Host unit tests | Setup guide: the order of the steps, wrong password and missing network or server, repetition, sentences in every language | `pio test -e native -f native/test_outlook_guardian_setup_guide` |
| Host unit tests | Translation: server address, request, parsing of the answer, and the checks on it, including mistakes a model has really made | `pio test -e native -f native/test_outlook_guardian_llm` |
| Plugin tests | Validation, addressing, delivery and progress of messages, device time-out, access levels; log, deletion, acknowledgement and muting of notifications; test notifications | `npm test` in `signalk-plugin` |
| On-target framework tests | The SensESP tests in `test/system`, run on the board | `pio test -e pioarduino_esp32s3_test` |
| Build | The application links against SensESP and all libraries for the ESP32-S3 | `pio run -e pioarduino_esp32s3` |
| On target | Start-up, spoken welcome, web interface | Manual, on an ESP32-S3-DevKitC-1 N16R8 |
| Board | ERC and DRC of the KiCad design | `hardware/outlook_guardian/tools/check.sh` |

## 11. Failure modes and their mitigation

| Failure | Detection | Effect | Mitigation |
|---------|-----------|--------|------------|
| I2S or PicoTTS fails to start (e.g. no PSRAM) | Return value at start-up; two utterances in a row not played | No speech | LED shows a distinctive double red flash; display shows `NO AUDIO`; alarms still shown and buttons still work |
| PicoTTS stops on an internal error | Error callback, from `picotts_task_ended()` in `lib/picotts` | Current sentence lost | Engine restarted on the next utterance |
| Text longer than the 260-byte input buffer of the engine | Buffer full | None | The text is synthesized as it is taken in, by `picotts_put_text()` in `lib/picotts`. Upstream would wait forever, until the task watchdog restarts the device |
| Engine produces no audio for an utterance | 10 s watchdog in the queue | Sentence skipped | Engine restarted, scheduler moves on; the alarm is repeated after 10 s |
| Amplifier or speaker disconnected | Not detectable (the amplifier has no feedback path) | Silence | Redundant LED and display channels; spoken self-test, daily and with the *Acknowledge* button |
| Signal K server unreachable | WebSocket state, ping every 5 s | Signal K alarms lost | Announced as an alarm; where NMEA 2000 is supported, automatic fallback to NMEA 2000 ([§3](#3-arbitration-between-sources)) |
| Language model slow, unreachable or wrong | Time limit, HTTP status, checks on the answer | Alarm not translated | The original is spoken; tried again after a minute |
| Configured Wi-Fi unavailable or wrong password | No station connection for 60 s | Web interface unreachable | Fallback access point, closed again 60 s after the station link returns and no client is attached |
| Event loop stuck | Task watchdog, 15 s | No alarms, no buttons | Device restarted; the server sends the alarms again |
| Display absent or unplugged | I2C probe | No display | Firmware unaffected; display re-detected within 10 s |
| More than 200 notifications at once when the server connects | Receive queue full | The oldest are lost | Logged; announced when the server sends them again |
| Message queue full, or message not valid | Checks on reception | Message not spoken | Reported to the sender as `rejected`, with the reason |
| Alarm or correlation table full | Size check | New entry would be lost | Least severe alarm / orphaned text evicted; otherwise logged |

## 12. Limitations and future work

- **No acknowledgement on NMEA 2000.** The device is listen-only; transmitting PGN 126984 *Alert Response* would let the buttons act on bus-level equipment, at the price of claiming an address and certifying behaviour on the bus.
- **A restart ends a snooze.** The device keeps the mutes that silenced a notification on the server in its flash memory. After a restart it does not know how long it was off, so it gives the notification its sound back as soon as it is connected, and the alarm is spoken again. It tries three times, in case the source itself has withdrawn the sound meanwhile.
- **No delivery confirmation for audio.** A passive amplifier cannot report a broken speaker. A current-sense resistor or a microphone loop-back would close this gap on a future board revision.
- **Translations can be wrong.** The checks on the answers of the [language model](translation.md) cover numbers, sides and safety terms, not the meaning of the whole sentence. A message whose value changes faster than the model answers is spoken in the original.
- **No standardised alert management.** The behaviour is inspired by, but not certified against, bridge alert management practice (IEC 62923). It is an aid to the watchkeeper, not a substitute for type-approved alarm systems.
