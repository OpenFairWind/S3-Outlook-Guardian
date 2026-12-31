---
layout: default
title: "Step 1: Assemble the hardware"
parent: Outlook Guardian
nav_order: 10
---

# Step 1: Assemble the hardware

The Outlook Guardian is assembled from inexpensive, widely available modules around an ESP32-S3 development board. This page specifies every part and every connection, so that the device can be reproduced exactly, and explains the electrical choices — in particular those imposed by the harsh supply of a vessel. A single-board alternative in the HALMET form factor is documented in [`hardware/outlook_guardian`](https://github.com/OpenFairWind/S3-Outlook-Guardian/tree/main/hardware/outlook_guardian).

## Block diagram

```mermaid
flowchart LR
  BAT["Boat supply<br/>9–32 V"] --> PROT["Fuse · reverse-polarity diode ·<br/>TVS · bulk capacitor"] --> DCDC["Buck converter<br/>5 V, ≥ 2 A"]
  DCDC -- "5 V" --> MCU["ESP32-S3-DevKitC-1<br/>N16R8"]
  DCDC -- "5 V" --> AMP["MAX98357A<br/>class-D amplifier"]
  MCU -- "3.3 V" --> CAN["SN65HVD230<br/>CAN transceiver"]
  MCU -- "3.3 V" --> OLED["SSD1306<br/>OLED (optional)"]
  MCU -- "I2S: LRC 4 · BCLK 5 · DIN 6" --> AMP --> SPK(("Speaker<br/>4–8 Ω"))
  MCU <-->|"TWAI: TX 17 · RX 18"| CAN
  CAN <-->|"CAN-H / CAN-L"| N2K[["NMEA 2000<br/>backbone"]]
  MCU -- "I2C: SDA 8 · SCL 9" --> OLED
  BTN["Acknowledge (15)<br/>Snooze (16)"] --> MCU
  MCU -- "GPIO 48" --> LED(("RGB LED"))
```

Do all the wiring with the board **unpowered**: USB cable unplugged and no boat supply connected.

This page lists every part and every connection, so that the device can be rebuilt exactly. The amplifier and the speaker are needed for the device to speak; the CAN transceiver and the display are optional, and the firmware runs without them.

## Wiring diagram

![Wiring diagram of the Outlook Guardian](../../assets/images/outlook_guardian_wiring.svg)

The diagram shows one wire per connection. The board has several GND pins and they are all the same net: use whichever is closest. The steps below go through the diagram module by module, and the [connection list](#connection-list) at the end of the page has every wire in one table.

## 1.1 Collect the parts

| Part | Notes |
|------|-------|
| ESP32-S3-DevKitC-1 **N16R8** | 16 MB flash and 8 MB PSRAM are both required: the firmware is about 8.3 MB and the speech engine needs about 1.1 MB of PSRAM. Other variants of the board will not work. |
| MAX98357A I2S amplifier breakout | Mono, 3 W class D, with the pins VIN, GND, SD, GAIN, DIN, BCLK and LRC. |
| Speaker | 4 or 8 Ω, 3 W or more. |
| CAN transceiver breakout | A 3.3 V type such as SN65HVD230. Only needed if you want the NMEA 2000 fallback. Do not use a 5 V transceiver (MCP2551, TJA1050): its output would put 5 V on a GPIO. |
| 2 momentary push buttons | Normally open. |
| SSD1306 OLED display | Optional. A 0.96" 128x64 I2C module with four pins (GND, VCC, SCL, SDA). |
| USB cable | A data cable that fits the board, for flashing. |
| Breadboard and jumper wires | Or solder the connections for a permanent installation. |
| Wide-input 5 V DC-DC converter | For powering the device on board, once everything works. A step-down (buck) module with a fixed, regulated 5 V output of 2 A or more and an input range that covers the boat's supply: 9 to 36 V or wider for a 12 V or 24 V boat. See [Choose the converter](#choose-the-converter). |
| Fuse holder and 2 A slow-blow fuse | For the supply wire. |
| Schottky diode, 3 A, 40 V or more | Such as 1N5822 or SS34. Reverse-polarity protection, if the converter has none built in. |
| TVS diode | Such as SMBJ33A or 1.5KE36A. Clamps voltage spikes on the supply, if the converter has no surge protection built in. |
| Electrolytic capacitor, 470 µF or more, 50 V | Optional. Across the converter's input, to ride through the voltage dip when the engine is started. |
| Electrolytic capacitor, 470 µF or more, 10 V | Optional. Across the amplifier's VIN and GND, if the device restarts or the sound crackles at high volume. |

### Wi-Fi antenna

The antenna is selected by the hardware, not by the firmware: the ESP32-S3 has a single radio output and there is no setting to change.

| Marking on the module | Antenna |
|-----------------------|---------|
| ESP32-S3-WROOM-**1** | Built-in PCB antenna (the zigzag track at the end of the module). It has no connector. |
| ESP32-S3-WROOM-**1U** | External only, on the small round U.FL/IPEX connector. Fit the antenna before powering the board: without it there is practically no reception. |

For an external antenna, for example with the device in a metal enclosure, use a board with the **ESP32-S3-WROOM-1U-N16R8** module and a 2.4 GHz antenna. Some third-party boards have both a PCB antenna and a connector: on those a small resistor selects which one is used, and it has to be moved to the connector's position. See the board's schematic.

## 1.2 Wire the amplifier

| Amplifier pin | Connect to |
|---------------|-----------|
| VIN | 5 V pin of the board |
| GND | GND |
| LRC | GPIO 4 |
| BCLK | GPIO 5 |
| DIN | GPIO 6 |
| SD, GAIN | Leave unconnected |

Then connect the speaker to the amplifier's **+** and **−** terminals.

- Both speaker terminals are driven by the amplifier. Connect neither of them to GND, and do not share them with another amplifier.
- With GAIN unconnected the amplifier's gain is 9 dB. The volume is set in the web interface.
- With SD unconnected, the breakout's own pull-up resistor keeps the amplifier switched on. The firmware sends the same signal on the left and the right channel, so the channel the amplifier picks does not matter.
- The amplifier is the largest load, drawing short peaks of several hundred milliamperes from the 5 V pin at full volume. Keep its VIN and GND wires short.

## 1.3 Wire the two buttons

Wire each button between its GPIO and GND. No resistor is needed; the board's internal pull-ups are used. A pin reads high when its button is released and low when it is pressed, and the firmware debounces it for 20 ms.

| Button | Connect between |
|--------|----------------|
| Acknowledge | GPIO 15 and GND |
| Snooze | GPIO 16 and GND |

## 1.4 Wire the CAN transceiver

> NMEA 2000 is not supported on the current board, whose only source of alarms is Signal K. Skip this step.

Skip this step if you will only use Signal K over WiFi.

| Transceiver pin | Connect to |
|-----------------|-----------|
| 3V3 | 3.3 V pin of the board |
| GND | GND |
| CTX (also marked D or TX) | GPIO 17 |
| CRX (also marked R or RX) | GPIO 18 |
| CANH | NMEA 2000 CAN-H (white wire) |
| CANL | NMEA 2000 CAN-L (blue wire) |

1. If the breakout has a 120 Ω termination resistor, remove it. An NMEA 2000 backbone is already terminated at both ends.
2. Connect to the bus with a drop cable on a T-piece. You can leave the bus unconnected until the device works on the bench.

The device only listens on the bus. It does not claim an address and sends nothing.

The bus runs at 250 kbit/s. On an NMEA 2000 (DeviceNet Micro-C) drop cable the five conductors are:

| Pin | Name | Wire colour | Connect to |
|-----|------|-------------|-----------|
| 1 | Shield | Bare | Nothing |
| 2 | NET-S (+12 V) | Red | See [Power the device](#17-power-the-device) |
| 3 | NET-C (0 V) | Black | GND of the device |
| 4 | NET-H | White | CANH of the transceiver |
| 5 | NET-L | Blue | CANL of the transceiver |

The transceiver needs the bus's 0 V as its reference, so NET-C must be connected to the device's GND, unless the device is powered from the same battery negative that feeds the bus, in which case that connection already exists.

## 1.5 Wire the display

Skip this step if you do not want a display. The device detects whether one is connected, at startup and every ten seconds after that, and works the same without it.

| Display pin | Connect to |
|-------------|-----------|
| VCC | 3.3 V pin of the board |
| GND | GND |
| SDA | GPIO 8 |
| SCL | GPIO 9 |

The order of the pins differs between modules: go by the labels printed on yours, not by their position.

Most modules answer at the I2C address 0x3C, which is the default. If yours is set to 0x3D, change `OLED_I2C_ADDRESS` in `platformio.ini`.

The bus runs at 400 kHz. The module's own pull-up resistors on SDA and SCL are used; add none. Keep the wires shorter than about 20 cm.

## 1.6 Check the wiring

Before applying power, check that:

- nothing connects 5 V or 3.3 V directly to GND,
- the amplifier is on the **5 V** pin, and the CAN transceiver and the display on the **3.3 V** pin,
- every module shares GND with the board,
- neither speaker wire touches GND.

## 1.7 Power the device

On the bench, power the board from USB through either of its USB sockets. This is all that is needed for steps 2 to 4.

For the installation on board, power it from the boat's 12 V or 24 V supply through the DC-DC converter. The supply of a boat is not a steady voltage: it dips below 10 V when the engine is started, rises to about 14.5 V (12 V boat) or 29 V (24 V boat) while charging, and carries short spikes well above that. The converter and the protection parts in front of it are chosen for the whole range, 9 to 32 V.

### Choose the converter

| Type | Input | Notes |
|------|-------|-------|
| Potted automotive 12/24 V to 5 V module, 3 A | Typically 8 to 40 V | The simplest choice: fixed output, sealed against moisture, often with reverse-polarity and surge protection built in. Check the input range in its data, not only the "12/24 V" label. |
| Pololu D24V22F5 or D36V28F5 | Up to 36 V or 50 V | Fixed 5 V, reverse-polarity protection built in. |
| Traco TSR 2-2450, Recom R-78E5.0-2.0 or similar | Up to 36 V | Fixed 5 V, 2 A, in the footprint of a 7805. Needs the protection parts below. |

- Prefer a fixed 5 V output. The trimmer of an adjustable module (such as the common LM2596 boards) can drift with vibration, and more than 5.5 V damages the amplifier and the board.
- Do not use a linear regulator such as the 7805: at 28 V it would have to dissipate more than 10 W.
- 2 A is the minimum: the board draws peaks of about 0.5 A with WiFi active, and the amplifier up to about 1 A at full volume into a 4 Ω speaker.

### Wire the supply

| From | To |
|------|----|
| Boat supply + | Fuse, placed close to the source |
| Fuse | Anode of the Schottky diode |
| Cathode of the Schottky diode | Converter IN+ |
| 0 V (battery negative) | Converter IN− |
| TVS diode | Across converter IN+ and IN−, cathode (the marked end) to IN+ |
| 50 V capacitor | Across converter IN+ and IN−, observing its polarity |
| Converter OUT+ | 5 V pin of the board |
| Converter OUT− | GND of the board |

Leave out the Schottky diode and the TVS diode if the converter's data states that it has reverse-polarity and surge protection.

1. Check with a multimeter that the converter's output is 5.0 V **before** connecting it to the board. More than 5.5 V damages the amplifier and the board.
2. Do not connect the converter and a USB cable at the same time. Disconnect the converter's output before plugging the board into a computer.
3. Take the supply from any fused 12 V or 24 V circuit, or from the NMEA 2000 drop cable (NET-S red, NET-C black). The NMEA 2000 supply is 9 to 16 V, also on a 24 V boat, and a device may draw no more than 1 A from it.
4. The TVS diode limits spikes to about 50 V, not to the converter's rated input. On a 24 V boat, use a converter rated for 60 V or one with surge protection built in.
5. These converters are not isolated: battery negative is connected to the GND of the board. If the device is powered from a different supply than the one feeding the NMEA 2000 bus, and the two do not share their negative, use an isolated converter or power the device from the bus.

The 3.3 V pin of the board is an output of its own regulator. It supplies the CAN transceiver and the display; never feed it from outside.

## Connection list

Every wire of the complete device:

| From | To | Net |
|------|----|-----|
| Amplifier VIN | Board 5V | 5 V |
| Amplifier GND | Board GND | GND |
| Amplifier LRC | Board GPIO 4 | I2S word select |
| Amplifier BCLK | Board GPIO 5 | I2S bit clock |
| Amplifier DIN | Board GPIO 6 | I2S data |
| Amplifier + | Speaker + | Speaker |
| Amplifier − | Speaker − | Speaker |
| Acknowledge button, one side | Board GPIO 15 | Button, low when pressed |
| Acknowledge button, other side | Board GND | GND |
| Snooze button, one side | Board GPIO 16 | Button, low when pressed |
| Snooze button, other side | Board GND | GND |
| Transceiver 3V3 | Board 3V3 | 3.3 V |
| Transceiver GND | Board GND | GND |
| Transceiver CTX | Board GPIO 17 | CAN transmit (unused: the device only listens) |
| Transceiver CRX | Board GPIO 18 | CAN receive |
| Transceiver CANH | NMEA 2000 NET-H (white) | CAN bus |
| Transceiver CANL | NMEA 2000 NET-L (blue) | CAN bus |
| Display VCC | Board 3V3 | 3.3 V |
| Display GND | Board GND | GND |
| Display SDA | Board GPIO 8 | I2C data |
| Display SCL | Board GPIO 9 | I2C clock |
| Converter OUT+ | Board 5V | 5 V |
| Converter OUT− | Board GND | GND |
| Converter IN+ | Boat supply +, through the 2 A fuse and the Schottky diode | Supply |
| Converter IN− | 0 V, and NMEA 2000 NET-C (black) | Supply |
| TVS diode, 50 V capacitor | Across converter IN+ and IN− | Supply |

The amplifier's SD and GAIN pins and all the other pins of the board stay unconnected.

## Pin summary

The pins are set as build flags in the `[esp32s3]` section of `platformio.ini`. If your wiring differs, change them there before building in step 2.

| Function | Build flag | GPIO |
|----------|-----------|------|
| Amplifier LRC (word select) | `MAX98357A_LRC_PIN` | 4 |
| Amplifier BCLK | `MAX98357A_BCLK_PIN` | 5 |
| Amplifier DIN | `MAX98357A_DIN_PIN` | 6 |
| CAN transceiver TX | `N2K_CAN_TX_PIN` | 17 |
| CAN transceiver RX | `N2K_CAN_RX_PIN` | 18 |
| Acknowledge button | `ACK_BUTTON_PIN` | 15 |
| Snooze button | `SNOOZE_BUTTON_PIN` | 16 |
| Display SDA | `OLED_SDA_PIN` | 8 |
| Display SCL | `OLED_SCL_PIN` | 9 |
| On-board RGB LED | `PIN_RGB_LED` | 48 |
| On-board BOOT button | `BUTTON_BUILTIN` | 0 |

The on-board RGB LED is on GPIO 48 on DevKitC-1 v1.0 boards and on GPIO 38 on v1.1 boards (the version is printed on the board). On a v1.1 board, change `PIN_RGB_LED` to 38.

On the N16R8 module GPIO 35, 36 and 37 are used by the PSRAM, GPIO 19 and 20 by the USB socket and GPIO 0, 3, 45 and 46 are strapping pins: do not move a function to any of these.

Next: [Step 2: Install the software and flash the firmware](building.md).
