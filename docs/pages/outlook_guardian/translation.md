---
layout: default
title: Translation
parent: Outlook Guardian
nav_order: 42
---

# Translation with a language model

The voice of the device pronounces a text in its language, but does not translate it. If you set up a large language model (LLM), every alarm is translated into the language of the voice and reworded to be easier to understand before it is spoken:

| Notification | Spoken with `it-IT` |
|--------------|---------------------|
| `ENG STBD HI TEMP 104C` | "Temperatura motore a dritta: 104 gradi Celsius." |
| `Emergency alarm. mob.` | "Uomo a mare." |
| `Technical warning. Bilge pump running. Engine room.` | "Allarme: pompa di sentina in funzione nella sala macchine." |

A notification that is already in the language of the voice is only reworded. The translation is optional and off until you set it up.

### Calculations are not read out

Some programs show in the notification how they have worked it out. Nobody can follow that by ear, so the device only says what is wrong and how likely it is, with or without a language model:

| Notification | Spoken with `en-US` |
|--------------|---------------------|
| `shoal under the vessel: charted -0.5 m (±0.25 m) + 1.89 m water level (signalk-tide) − draft 1.9 m − wave 0 m − margin 0.3 m → μ = −0.81 m, σ = 0.27 m, P = > 99 %` | "shoal under the vessel, probability over 99%" |

The language model translates the rest of the sentence; the device adds the probability to its answer in the language of the voice, because small models leave it out.

This applies to a sum after a colon that ends in `→` and one of the statistics `μ`, `σ` and `P`. The whole text is on the display and in the web application. If only the calculation changes, the alarm is not announced anew, and stays acknowledged or muted.

## Choose a model

Any server with an API compatible with the chat completions of OpenAI will do. Examples:

| Server | Server address | API key |
|--------|----------------|---------|
| [Ollama](https://ollama.com) on board | `http://192.168.1.10:11434` | No |
| LM Studio on board | `http://192.168.1.10:1234` | No |
| llama.cpp `llama-server` on board | `http://192.168.1.10:8080` | Only if started with one |
| OpenAI | `https://api.openai.com/v1` | Yes |
| OpenRouter | `https://openrouter.ai/api/v1` | Yes |

A server on board keeps working without an internet connection. With one on the internet, the text of every alarm leaves the boat.

The prompt was tuned with `translategemma:4b` on Ollama, which answers in about 0.3 s on a recent Mac. `qwen2.5:3b` also works but makes more mistakes. Models that reason before they answer are often too slow.

## Prepare Ollama

1. Get the model on the computer that runs Ollama:

   ```bash
   ollama pull translategemma:4b
   ```

2. Ollama only answers programs on the same computer by default. Let it answer the device: in the settings of the Ollama app, turn on *Expose Ollama to the network*, or start the server with `OLLAMA_HOST=0.0.0.0`. Ollama has no password, so everyone on the boat's network can then use it.
3. Give the computer a fixed address in the router, and make sure that it does not go to sleep.

Ollama unloads a model that has not been used for five minutes, and the next alarm has to wait until it is loaded again. That can take longer than an alarm waits for its translation, so the original is then spoken first. Turn on *Keep the model loaded* on the device, or set `OLLAMA_KEEP_ALIVE=-1` in the environment of the server, which applies to all its models.

## Set up the device

Open the **Translation** card on the **Configuration** page of the device's web interface. Changes apply at once.

| Setting | Default | Meaning |
|---------|---------|---------|
| Server address | *(empty)* | See above. It starts with `http://` or `https://`. `/v1` is added if there is no path. Use the address of the computer, not `localhost`, which would be the device itself. Empty switches the translation off. |
| Model | *(empty)* | The name of the model on that server, such as `translategemma:4b`. |
| API key | *(empty)* | Sent as a bearer token. It is shown as `********` once saved, and forgotten when the server address changes. Use `https://` if you set a key: with `http://` it can be read on the network. |
| Additional request parameters | `{"temperature":0}` | A JSON object added to every request. Empty it if the model refuses `temperature`. With some models and servers, `"reasoning_effort":"none"` turns the reasoning off. |
| Speak the original if the translation takes longer than | 5 | In seconds, from 0 to 30. With 0 the original is spoken at once and the translation follows. |
| Keep the model loaded | Off | Sends a very short request after every 4 minutes without one, so that a server on board does not unload the model. Leave it off for a server on the internet, which may charge for it. |

The language is that of the voice, under **Speech and alarms**.

After a change the device sends the sentence "Low oil pressure" as a test. The result appears as *Translation* on the **Status** page:

| Status | Meaning |
|--------|---------|
| Off | No server address is set |
| Working (0.3 s): … | The latest translation and the time it took |
| Rejected, the numbers differ: … | The latest answer was not good enough, so the original is spoken |
| Failed: … | The server cannot be reached or reports an error, such as a model it does not have. Tried again after a minute. |

The [web application of the Signal K plugin](signalk_plugin#received-and-spoken) shows for every notification what was received and what was spoken.

## What can go wrong

**An alarm never depends on the model.** The LED and the display react at once, and the original text is spoken if the translation is late, fails or is rejected. A translation that comes late is spoken as soon as it arrives.

Language models make mistakes. While this was developed, `translategemma:4b` turned "STBD" into the port side and "Man overboard" into "people on board". The device therefore writes out common abbreviations and the symbols μ (mean) and σ (standard deviation), gives the model the right words for the terms of the sea, and rejects an answer in which

- a number is missing, changed or added,
- port or starboard is missing, swapped or added,
- a safety term is missing: man overboard, abandon ship, fire, collision, anchor or shoal,
- a time given in seconds or minutes has lost its unit,
- there are letters the voice cannot read, or far too many words.

**These checks do not catch every mistake.** Two that passed them: "oil pressure", without a value, became "low oil pressure", and "11.4 volts, limit 12 volts" was said to exceed the limit. The display always shows the original message, so check it there. Try the alarms that matter on your boat before you rely on their translation, and leave the translation off if the crew understands the original.

The [messages of the Signal K plugin](signalk_plugin), the welcome message and the setup guide are not translated.
