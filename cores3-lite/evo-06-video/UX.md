# evo-06 screen flows

How the CoreS3 Lite's screen behaves: the screens, what each button does, and how you move between them. The look comes from the Codex mockups (`cores3-lite/h264/mockups`). This file sets the rules the code follows.

## What people do with it

1. Talk to the assistant, with or without the camera.
2. Check how the robot is doing: network, battery, camera, audio, memory. Most of these numbers only mean something during a talk, or right after one.
3. Turn it off.
4. Get back on track when something fails.

## Rules for every screen

- **The status bar never changes.** Wi-Fi on the left, the clock in the middle (once the time is known), the battery on the right.
- **The way out is always the bottom-left button.** End in a talk, Home or Back to talk in Info, Home in Settings and on the error screen, Settings in Check, Cancel in a dialog. Connecting has one full-width Cancel, which stops the connection at once.
- **A button keeps its place.** Camera is always second from the left. Info is always on the far right. A button does not move or disappear when its screen changes state. It changes its look instead (lit, crossed out).
- **No hidden gestures for important actions.** Every action has a visible button. A swipe on Info is only a shortcut for the arrows.
- **Every tap gets an answer.** A button lights up while it is pressed and acts when the finger lifts. Only that button is redrawn. Mute and Volume, and Camera outside a talk, also redraw only their own button when they change.
- **Red means it ends something.** End, Turn off, Off. Teal means the main action or "on". Grey-blue means a normal button.
- **The first touch after sleep only wakes the robot.** It never presses a button.

## Screens and buttons

| Screen | When | Bottom buttons, left to right |
|---|---|---|
| Home | No talk | Camera (on/off for talks) · Volume (4 levels) · Settings · Info. The big circle starts a talk. |
| Connecting | After a tap on the circle, up to 20 s | Cancel (full width) |
| Talk | Talk live | End · Camera · Mute · Info |
| Standby | The model paused the talk; the next words wake it; it ends by itself after 2 min | End · Camera · Mute · Info (the same as Talk) |
| Info (5 pages) | From Home or from a talk | Home or Back to talk (left) · Talk, which starts a talk, only with no talk; on System, Turn off (right) |
| Settings | From Home | Home · Check. Brightness (10-100 %, 20 % at first) and Volume, each with − and +, kept in NVS when Settings closes |
| Check | From Settings | Settings (back) · Tone. The camera preview, mirrored, and Mic and Speaker meters. Nothing goes to OpenAI |
| Turn off? | From System | Cancel · Off. Closes by itself after 5 s with no answer. |
| Error | A talk failed or dropped | Home · Retry |

### Info's back button

Info opens on top of what you were doing, so its back button returns there:

- With no talk: **Home** (house icon), back to Home.
- During a talk: **Back to talk** (green), back to the talk, which never stops while Info is open. The right side then stays empty, except Turn off on System.

It is always the bottom-left button, on every page.

### Info's numbers

- **During a talk**, Camera and Audio show live numbers, updated once a second. Open Info from the Talk screen to see them.
- **After a talk**, they keep the numbers from the end of the last talk, in grey, and a first row says **Data: Last talk**. During a talk it says **Data: Live**, with a green dot. Before the first talk it says **Data: No talk yet**.
- Network, Power and System are always live.

## Flows

```
Home ──circle──▶ Connecting ──live──▶ Talk ◀──speech── Standby
  ▲                 │ Cancel          │  └─model pauses─▶ ┘
  │                 ▼                 │ End, or 2 min of standby
  ├────────────── Home ◀──────────────┘
  │
  ├──Settings──▶ Settings ──Home──▶ Home
  │                 └──Check──▶ Check ──Settings──▶ Settings
  │
  ├── fails or drops ──▶ Error ──Retry──▶ Connecting
  │                        └──Home──▶ Home
  │
  └──Info──▶ Info pages ──back──▶ where you came from (Home or Talk)
                 └─System: Turn off─▶ Turn off? ──Off──▶ power off
                                          └─Cancel or 5 s──▶ System
```

- **Starting a talk** happens from Home (the circle), from Info (Talk) or from Error (Retry).
- **A talk ends** with End, after 2 minutes in standby, when the connection drops (then Error), or with Turn off.
- **After End** you land on Home.
- **Camera** on Home chooses whether the next talk sends video. In a talk it turns the video on or off at once.
- **Mute** only lasts for the current talk. Each new talk starts unmuted.
- **Volume** is on Home (one tap, the next of 4 levels) and in Settings. On Home it is saved a few seconds after the last tap. In a talk the space goes to Mute.
- **Brightness** is in Settings only.

### Check

Check tests the robot without a talk. It opens from Settings.

- The camera runs as in a talk and shows large. Its frames go nowhere.
- The microphones and the speaker run as in a talk, echo canceller included. The Mic bar moves when you speak. The microphone is never played on the speaker: so close, it would howl.
- **Tone** plays a two-note chime through the same path as their voice, so the Speaker bar moves.
- **Settings** (bottom left) closes Check and returns to Settings.
- If a talk is still closing (End a moment ago), Check waits up to about 2 s for it before it opens. If the talk still holds the audio and the camera, Check does not open.
- No talk can start while Check is open. The robot does not sleep while it is open.

## Sleep

- After 60 s with no touch and no talk (Home, Info or Error), the screen, camera and sensors turn off. Wi-Fi stays on.
- It never sleeps while connecting or in a talk.
- A touch or a press of the power key wakes it and shows **Home**. A stale Info page or error is not useful after a long pause.
