---
layout: default
title: "Step 3: Connect to WiFi and Signal K"
parent: Outlook Guardian
nav_order: 30
---

# Step 3: Connect to WiFi and Signal K

A freshly flashed device knows nothing about your network, so it creates its own WiFi network for the setup. Provisioning then proceeds in two trust steps: the device is admitted to the boat's WiFi network, and then the Signal K server grants it an access token. Only the second step lets the device's buttons write acknowledgements back to the server.

```mermaid
sequenceDiagram
  autonumber
  actor You
  participant OG as Outlook Guardian
  participant AP as Boat WiFi
  participant SK as Signal K server
  You->>OG: join "outlook-guardian" and open 192.168.4.1
  You->>OG: enter the boat's SSID and password
  OG->>AP: associate
  OG->>SK: discover (mDNS) and request access
  You->>SK: approve with Read/Write, timeout NEVER
  SK-->>OG: access token
  OG->>SK: subscribe notifications.*
```

## The spoken guide

With an amplifier and a speaker connected, the device talks you through this whole step, in English by default. It speaks one instruction at a time and moves on by itself when it sees that you have done what it asked:

| Spoken step | Section below |
|-------------|---------------|
| 1. Join the device's WiFi network | 3.1 |
| 2. Enter the boat's WiFi settings | 3.2 and 3.3 |
| 3. Restart the device | 3.3 |
| 4. Finding the Signal K server | 3.4 |
| 5. Let the device into the Signal K server | 3.6 |

- Press **Acknowledge** to hear the current step again. It is also repeated every minute, up to five times.
- Press **Snooze** to stop the guide until the next start.
- If something goes wrong, the guide says what: the WiFi password was refused, the network was not found, or the Signal K server was not found or does not answer.
- An alarm always goes before the guide, and the buttons then act on the alarm.

The guide ends with "Setup complete" and does not come back, unless the WiFi settings are reset. The sections below describe the same steps in writing.

## 3.1 Join the device's WiFi network

1. On a phone or computer, open the WiFi settings.
2. Connect to the network named **`outlook-guardian`**.
3. Enter the password **`thisisfine`**.

Your phone or computer may warn that this network has no internet access. That is expected; stay connected.

## 3.2 Open the web interface

A setup page may open by itself after connecting. If it does not, open a browser and go to:

```
http://192.168.4.1/
```

## 3.3 Enter the boat's WiFi settings

1. Open the **WiFi** page from the menu.
2. In the *client* settings, enter the name (SSID) and the password of the boat's WiFi network. It must be the network the Signal K server is on.
3. Save. Restart the device if the page asks for it, with the *Restart* button on the **System** page or by pressing RESET on the board.

The device now joins the boat's network.

## 3.4 Reconnect through the boat's network

1. Connect your phone or computer back to the boat's WiFi network.
2. Open:

```
http://outlook-guardian.local/
```

If that address does not open, your network does not resolve `.local` names. Look up the device's IP address in your router's list of connected devices and use that instead.

The **Status** page shows whether the device is connected to WiFi and to the Signal K server.

## 3.5 Change the access point password

The setup network uses a password that is the same on every SensESP device and is printed in this guide. On the **WiFi** page, either change the access point password or switch the access point off.

## 3.6 Let the device into the Signal K server

The device finds the Signal K server on the network by itself and asks it for access.

1. Open the Signal K server's admin interface in a browser.
2. Go to *Security → Access Requests*. A request from `outlook-guardian` is waiting.
3. Open the request and set:
   - *Permissions*: **Read/Write**. Read-only is enough to speak the alarms, but the acknowledge and snooze buttons would not reach the server and the [companion plugin](signalk_plugin.md) would not see the device.
   - *Authentication timeout*: **NEVER**.
4. Click *Approve*.

Within a few seconds the device's **Status** page shows the Signal K connection as connected.

If no request appears, the device did not find the server. Open the device's **Signal K** page, switch off *Automatic server discovery*, enter the server's address and port (usually 3000) by hand, save and restart.

## Adding another device

Every new device is called `outlook-guardian`. Before you set up a second one, rename the first on its **System** page, under *Device Name*, and restart it. See [Set up several devices](signalk_plugin.md#set-up-several-devices).

## Without WiFi or without a Signal K server

You can skip this whole step. The device then works from the NMEA 2000 bus alone and keeps its setup network open. Switch the spoken guide off with *Speak a step-by-step guide until the device is set up* in [Speech and alarms](usage.md#41-choose-the-language-and-voice), or it starts again each time the device does.

Next: [Step 4: Configure and test](usage.md).
