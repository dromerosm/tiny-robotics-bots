# talk-key: the robot's bridge to GPT-Live

A small Cloudflare Worker for [12-talk](../../stackchan/evo-12-talk). It keeps our OpenAI API key, so the robot never has it.

GPT-Live has no short-lived keys for devices. So the robot opens a WebSocket to this Worker, and the Worker opens the session with OpenAI and passes the messages both ways:

```
robot  <-- WebSocket, X-Robot-Token -->  Worker  <-- WebSocket, API key -->  wss://api.openai.com/v1/live/sessions
```

```
GET wss://stackchan-talk.<account>.workers.dev/live[?voice=<name>]
X-Robot-Token: <the robot's token>
```

Without the right token: 403. Any other path, or no WebSocket: 404.

The Worker starts the session itself (`session.start`), so the robot can't change it:

| Setting | Value |
| --- | --- |
| Voice model | `gpt-live-1.1`, full duplex: it listens while it speaks, and it stops when you talk over it |
| Voice | `vesper`, or the one the robot asks for with `?voice=` (only names from `VOICES` in `src/index.js`, the 38 voices of `gpt-live-1.1`). A voice is fixed for the whole session |
| Camera | With `?camera=1`, `gpt-6-luna` gets `look`: the Worker asks the robot for a picture (`robot.capture`), waits up to 15 s for `robot.image`, a JPEG in base64 (the robot first waits until it stops speaking), and gives it to luna as the tool's output, as an `input_image`. Without the parameter there is no `look` |
| Date and time | Each session adds today's date and the time in Spain (Europe/Madrid) to both models' instructions. The models do not know the date by themselves |
| Audio | 16-bit PCM at 16 kHz both ways, the robot's own rate |
| Instructions | In Spanish: always speak Spanish, short answers, hand off what needs a search |
| Delegation | `gpt-6-luna` through Responses, with web search. Add its tools in `SESSION.delegation.responses.tools` in `src/index.js` |
| Second Brain | With the `BRAIN` binding, `gpt-6-luna` also gets `brain_ask`. See below |

From the robot, the Worker passes only audio (`session.input_audio.append`) and `session.close` to OpenAI. It keeps `robot.image` for `look`. To the robot, it passes everything except the delegated model's own events (`response.event`). They are big, and the robot does not need them.

## Talk with video: POST /rtc

GPT-Live takes video only over WebRTC. For CoreS3 Lite [06-video](../../cores3-lite/evo-06-video) the board makes the WebRTC connection itself. The Worker only adds the session and our API key to the board's offer:

```
POST https://stackchan-talk.<account>.workers.dev/rtc[?voice=<name>]
X-Robot-Token: <the robot's token>
Content-Type: application/sdp

<the board's SDP offer>
```

The Worker posts `{session, transport: {type: "webrtc", sdp}}` to `https://api.openai.com/v1/live/sessions` and gives back OpenAI's SDP answer (200, `application/sdp`), with the session id in `X-Live-Session`. After that, audio, video and the `oai-events` data channel go straight between the board and OpenAI.

| Setting | Value |
| --- | --- |
| Model | `gpt-live-1.2` |
| Voice | `?voice=` from `RTC_VOICES`: the voices of `/live` plus the ten new ones of 1.2 (`senda` and `lino` are Spanish, Spain). Otherwise `vesper` |
| Audio | No `audio.format`: over WebRTC the codec comes from the SDP (Opus) |
| Instructions | Those of `/live`, plus a line saying it sees the robot's camera live |
| Standby | `wake_policy: {type: "speech"}` and `idle_timeout_s: 20`: after 20 s with no words, the session waits on standby at $0.02 a minute (against $0.05, or $0.07 with video) until someone speaks. `RTC_IDLE_S` in `src/index.js` |
| Delegation | `gpt-6-luna` with web search, and `brain_ask` when the Worker has the `BRAIN` binding (see [Second Brain](#second-brain)). No `look`: `gpt-live-1.2` sees the video itself |

Errors: 403 without the right token, 405 if not POST, 413 without a length or over 16 KB, 400 if the body is not SDP, 502 if OpenAI refuses (the reason goes to the Worker's logs). Logs and traces are on (`observability` in `wrangler.jsonc`).

## Second Brain

The robot can answer from a notes app (a "second brain") that runs as another Worker, `second-brain`. It can only read. That Worker is not in this repo. Use your own, with a `RobotBrain` entrypoint that has an `ask(question)` method.

```
gpt-live-1.1 -> gpt-6-luna -- brain_ask(question) --> this Worker -- service binding --> second-brain (RobotBrain.ask)
```

- `wrangler.jsonc` binds `BRAIN` to the `RobotBrain` entrypoint of the `second-brain` Worker. There is no token and no URL in between.
- With the binding, the Worker adds the `brain_ask` tool and one line to each model's instructions. Without it, the session is the same as before.
- The Worker runs the call itself. It reads the finished call from `gpt-6-luna` (a `response.output_item.done` inside a `response.event`), asks the Second Brain, sends the answer back (`response.item.create` with a `function_call_output`) and then `response.create`. When one response has several calls, it sends `response.create` once, after the last answer.
- The robot never sees these events, and it can still send only audio and `session.close`. The firmware does not change.
- The `second-brain` Worker decides what can be read (for example with a list of allowed databases in its config). Leave private pages out.

Deploy `second-brain` first, so the entrypoint exists, and then this Worker.

### In a talk with video (`/rtc`)

Over WebRTC, the board talks to OpenAI directly, so the Worker is not in the middle to see `gpt-6-luna`'s calls. It opens OpenAI's sideband for each talk instead:

```
board -- POST /rtc --> this Worker -- creates the session --> OpenAI
                       this Worker -- RtcSide (Durable Object) == wss .../v1/live/sessions/{id}/attach ==> OpenAI
                                      RtcSide -- brain_ask --> second-brain (RobotBrain.ask)
```

- After it gives the board its SDP answer, the Worker asks the `RtcSide` Durable Object named by the session id to attach (`ctx.waitUntil`). The board does not wait for it. OpenAI replays the sideband's last 3 seconds, and the first call comes only after the person has spoken, so nothing is lost.
- `RtcSide` reads only the finished items (`response.output_item.done`) and answers each `brain_ask` call once. The replay can repeat a call, so it keeps the call ids it answered. The board's data channel gets the same calls and ignores them.
- It closes the sideband on `session.closed`, or after an hour. The open WebSocket keeps the object in memory for up to 15 minutes, and an alarm every minute keeps it there for longer talks. It stores nothing.
- `brain_ask` is added to the `/rtc` session only when the Worker has both the `BRAIN` and `RTC_SIDE` bindings.

Checked on 2026-12-20 on the CoreS3 Lite (evo-06), by voice: "ask my Second Brain notes what tasks I have pending". `gpt-6-luna` called `brain_ask`, and the robot answered with the number of pending tasks and named three of them. Workers Logs showed the sideband open with the session, one RPC call to the Second Brain, and the sideband closed when the talk ended.

Checked on the robot on 2026-11-11, in real talks: the answers were right. They were a bit slow, but fine to use. The delay is not measured yet. The event shapes come from OpenAI's [delegation guide](https://developers.openai.com/api/docs/guides/live-delegation).

## Secrets

Set with `wrangler secret put`, never in git:

| Secret | What |
| --- | --- |
| `OPENAI_API_KEY` | Our OpenAI API key |
| `ROBOT_TOKEN` | A random token (48 hex characters). The same value is `TALK_TOKEN` in `m5stack/wifi.env`, which goes into the firmware at build time |

`wifi.env` also has `TALK_URL` (`wss://.../live`). `scripts/build.sh` passes both to the build, as it does with the Wi-Fi settings.

## Deploy

```bash
cd workers/talk-key && npx wrangler deploy
```

## Risks

- The robot token is in the firmware. Someone with the robot (or its flash) can open talks, and each talk costs money. To stop it, change `ROBOT_TOKEN`.
- Cloudflare's bot check blocks some clients (Python's `urllib` got error 1010). The ESP32's clients and curl get through.
- The Worker stays in the middle for the whole talk, which adds a little delay.
- `look` takes a picture only when `gpt-6-luna` calls it, and its instructions say to call it only when the person asks. A web page found in a search could still try to make it call `look`. The picture goes only to OpenAI, and the board shows "Looking..." while the camera works. To turn it off, build the firmware without `camera=1`.
- What `brain_ask` returns goes to OpenAI and the robot says it aloud. Anyone who can start a talk can ask. `gpt-6-luna` also searches the web, so a web page could try to make it ask the Second Brain and repeat the answer in a search. To turn it off, remove the binding and deploy.
