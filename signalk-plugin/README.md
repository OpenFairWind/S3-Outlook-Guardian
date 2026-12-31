# signalk-outlook-guardian

Signal K server plugin and web application for the [Outlook Guardian](https://github.com/OpenFairWind/S3-Outlook-Guardian), a talking alarm annunciator for boats.

* Shows the status of all the Outlook Guardian devices on board
* Shows the current notifications of each device, with buttons to acknowledge them or mute them for a time, and keeps a log of the previous ones
* Lets an administrator define notifications and raise them at the press of a button, for testing only
* Lets other programs speak a message on one, several or all of them over HTTP, with a choice of language, voice, speed and volume

```sh
cd ~/.signalk && npm install /path/to/S3-Outlook-Guardian/signalk-plugin
```

Restart the server, enable **Outlook Guardian** under *Server → Plugin Config* and open it under *Webapps*.

```sh
curl -X POST http://localhost:3000/plugins/outlook-guardian/messages \
  -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" \
  -d '{"text": "Lunch is ready", "language": "en-GB", "voice": "Deep", "speed": 90, "volume": 70}'
```

The full documentation is in [`docs/pages/outlook_guardian/signalk_plugin.md`](https://github.com/OpenFairWind/S3-Outlook-Guardian/blob/main/docs/pages/outlook_guardian/signalk_plugin.md).

## Development

Plain JavaScript without dependencies or a build step. Node.js 20 or later.

```sh
npm test
```

| File | Contents |
|------|----------|
| `index.js` | The plugin: subscription and routes |
| `lib/devices.js` | The devices and whether they are online |
| `lib/messages.js` | Validation, delivery and progress of the messages |
| `lib/notifications.js` | The log of the notifications, ACK and MUTE |
| `lib/testing.js` | The test notifications |
| `lib/storage.js` | Keeps the log and the tests in files |
| `lib/openapi.json` | Description of the API |
| `public/` | The web application |

## License

Apache License 2.0
