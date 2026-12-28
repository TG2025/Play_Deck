# Playdeck AI

This firmware turns the PlayDeck into a companion for [Claude Code](https://claude.com/claude-code) and other coding assistants. This guide describes it with Claude Code. **For Codex, OpenCode, GitHub Copilot, Grok Build (Cursor) and Antigravity, or without Claude Code, see [Playdeck AI with other coding assistants](assistants.md)**; one deck can show all of them.

- **Live status**: thinking / working / needs you / done, the current tool (`$ npm test`, `Editing ui.cpp`), and time in that state
- **Task progress**: Claude's to-do list as a progress bar plus a scrollable list
- **Usage**: context window, 5-hour and 7-day plan limits with reset countdowns, session cost
- **Physical approvals**: permission requests appear on screen; press **Allow**, **Allow for session**, **Deny**, or **On computer** (answer at the keyboard instead)
- **Hold to talk**: hold LIKE and speak; the deck works as a USB keyboard and presses Claude Code's voice dictation key
- **Stop**: hold BACK to press Esc and interrupt Claude
- **Bug Hop**: a little side-scroller to play while Claude works (the pet hops over bugs); Claude's status stays on screen
- **Send to Claude**: pick a prompt with the knob ("Continue", "Run the tests and fix any failures", ...) and Claude gets it as your next message
- **A pet**: Melty, a slice of toast with a pat of melting butter, hops out of the Toasty Gear toaster at boot and lives on the home screen. It thinks, types on a tiny laptop, waves when Claude needs you, celebrates finished turns, gets hearts when you approve quickly, and gets dizzy if you spin the knob fast. With no session running it sleeps in the toaster under a clock.

Claude Code never talks to the deck directly. A Claude Code plugin runs a small helper script (Python, no dependencies) that talks to the deck over your WiFi:

| Works with | Functions |
|---|---|
| The deck alone | Clock, Bug Hop, the pet |
| WiFi and the plugin | Status, tasks, approvals, sending prompts; in VS Code also context and plan limits |
| The above and the status line (added by setup) | The same for terminal sessions, plus session cost and model |
| A USB cable to the computer | Hold to talk, sending what you dictated, Stop |

It works on macOS, Linux and Windows and needs Python 3.9 or newer.

| Part | Where |
|---|---|
| Firmware | `firmware/playdeck-ai/` (PlatformIO project) |
| Claude Code plugin: hooks, status line, `/playdeck:setup`, `/playdeck:ping`, `/playdeck:pair` | `plugin/` |
| The helper script Claude Code runs | `plugin/scripts/playdeck.py` |
| The part of it for other assistants | `plugin/scripts/deck_agents/` |
| Setup of the other assistants | `install.sh`, `install.ps1` |
| Desktop simulator of the deck, for testing without hardware | `tools/mock_device.py` |
| Screenshot tool: captures the deck's screen over WiFi | `tools/screenshot.py` |

## 1. Flash the firmware

Download a release image and flash it as described in the [README](../README.md#get-started), or build it: `firmware/playdeck-ai/` is a PlatformIO project. In VS Code, open `Play_Deck.code-workspace` from the repo root, switch to the "Playdeck AI firmware" project and click Upload. From a terminal, run `pio run -t upload` in `firmware/playdeck-ai/`. Libraries are pinned in `platformio.ini`, so there's nothing to install by hand. The deck restarts into its bootloader by itself for an upload. If an upload can't connect, for example because the firmware crashes at boot, hold BOOT while plugging in the cable and upload again.

It's independent of the Spotify firmware, except that the two share the saved WiFi network: set it up in one and the other connects by itself. The pairing code is kept in NVS. Uploading either firmware with PlatformIO leaves the other's settings alone, so you can switch back and forth.

**WiFi setup** (first boot, or whenever you want to change networks):

1. With no network saved (here or by the Spotify firmware), the screen shows a QR code, a hotspot name (`PlayDeck-XXXX`) and a password.
2. Scan the QR code with your phone (or join the hotspot by hand). The setup page opens by itself, or go to `192.168.4.1`.
3. Pick your network, enter its password, then **Save**. The PlayDeck restarts and connects.

To change networks later, press **SKIP** on the pairing or status screen, or hold the knob for 3 s while it's stuck on "Connecting". If a saved network is just temporarily down, the setup screen retries it after 10 minutes, or immediately when you press the knob.

Once it's online, the screen shows a **pairing code** and the device's address. Once a computer is paired, hold the knob for 3 seconds to see the code again, on the status screen.

## 2. Set up Claude Code

This section is for Claude Code only. The other assistants each have [their own setup](assistants.md#connect-them), also when Claude Code is already connected.

In a Claude Code terminal session, install the plugin, then connect the deck:

```
/plugin install playdeck --marketplace TG2025/Play_Deck
/playdeck:setup
```

Or paste this into Claude Code, in the terminal or VS Code, and Claude does the first part:

```
Install the PlayDeck plugin for Claude Code for me by running:
  claude plugin install playdeck --marketplace TG2025/Play_Deck
If the claude command isn't on PATH, use the one inside the Claude Code VS Code
extension (resources/native-binary/claude in its folder under ~/.vscode/extensions).
Then tell me to start a new Claude Code session and run /playdeck:setup.
(This connects only Claude Code. If you are another assistant, don't run it: follow
https://github.com/TG2025/Play_Deck/blob/main/docs/assistants.md#connect-them instead.)
```

`/playdeck:setup` finds the deck, pairs with it, adds the status line and shows a hello on the deck. With the deck plugged into the computer by USB there is nothing to type. Without the cable, Claude asks for the code on the deck's screen. Run it again whenever the deck stops showing your sessions.

To pair by hand, use `/playdeck:pair ABCD-EFGH-JKLM`, or `/playdeck:pair 192.168.1.42 ABCD-EFGH-JKLM` if the deck isn't found.

**If the deck isn't found**, check that it's on the same WiFi as the computer (guest networks usually separate devices). On a Mac, the app you run Claude Code in also needs System Settings > Privacy & Security > Local Network. In WSL, give the address. On Linux, reading the code over USB needs access to serial ports (`sudo usermod -aG dialout $USER`, then log in again).

### Is it connected?

- **From Claude Code:** `/playdeck:ping` makes Melty wave on the deck, with the name of your project.
- **From the deck:** hold the knob for 3 seconds to open the **status screen**. It shows when the deck last heard from your computer, how many sessions are open and of which assistants, the WiFi network and address, and whether USB is connected. Press **PLAY** to test: the plugin's background helper answers, usually within a few seconds, without using a Claude turn. It needs an open Claude Code session, and it doesn't answer while Claude works on a prompt you sent from the deck.

**If the router gives the deck a new address**, the helper finds it again by its name, `playdeck.local`. **If the deck has a new pairing code** (it was re-flashed or you made a new code), Claude tells you once per session and the status line shows `deck: run /playdeck:setup`.

For plugin development, add this checkout instead: `/plugin marketplace add /path/to/Play_Deck`.

**Context and usage limits** come from Claude Code's status line. A plugin can't set the status line itself, so `/playdeck:setup` adds it. To add only the status line:

```
python3 plugin/scripts/playdeck.py install-statusline   # from the repo root
```

The VS Code extension doesn't run status lines, so the plugin gets both in another way there. The context size comes from the session transcript (on Claude Code older than 2.1.345 it can show tokens, e.g. `219k`, instead of a bar). For the 5-hour and 7-day limits, the background helper runs `claude -p /usage`, which uses no model turn, and reads the result from Claude Code's own `.claude.json`: after each turn, every 5 minutes during a long one, and every 30 minutes while idle. Plan limits need a Claude subscription; with an API key they stay at `--`.

This copies the script to `~/.claude/playdeck/` (kept up to date by the plugin) and sets `statusLine` in `~/.claude/settings.json`. If you already have a status line, it leaves yours alone and prints the command to use instead. After installing, the Claude Code status line itself shows `Opus 5.5 | ctx 58% | 5h 31% | 7d 12% | deck`.

Check the connection with `playdeck.py status`, or run `playdeck.py test` to send a demo, including an approval request, to the device.

## Controls

The buttons have no labels, so the screen shows a small 2x2 pictogram with the button to press filled in. PLAY is top left, LIKE top right, BACK bottom left, SKIP bottom right.

| Where | Input | Action |
|---|---|---|
| Approval screen | PLAY | Allow |
| | LIKE | Allow for session (when Claude Code offers "don't ask again") |
| | BACK | Deny |
| | SKIP | Answer on the computer instead |
| | Knob | Scroll long commands |
| Boot animation | Any input | Skip |
| Home | Knob | Switch between sessions (if more than one); spin it fast and the pet gets dizzy |
| | PLAY | Send to Claude |
| | LIKE (hold) | Talk: voice dictation while held (deck plugged into the computer by USB) |
| | PLAY, within 30 s of talking | Send the dictated message (presses Return) |
| | BACK | Choose whose sessions to see, with several [assistants](assistants.md) (also on the clock screen) |
| | BACK (hold 1 s) | Stop: presses Esc to interrupt Claude |
| | SKIP | Play Bug Hop (also from the clock screen) |
| | Knob press | Task list |
| | Knob hold 3 s | Status screen (from any screen except an approval) |
| Bug Hop | Any other button / knob press | Jump (beetles: jump over them; moths fly high: stay down) |
| | BACK | Back (the game pauses; approvals interrupt it) |
| Task list | Knob / press | Scroll / back |
| Assistants | Knob / press or PLAY | Choose / show |
| | BACK | Back |
| Send to Claude | Knob / press or PLAY | Choose / send |
| | BACK | Back |
| Status screen | PLAY | Test the connection |
| | Knob press or BACK | Back |
| | SKIP | WiFi setup |
| | Knob hold 3 s, twice | Make a new pairing code (un-pairs every computer). The first hold only warns; hold again within 5 s |
| Pairing screen | SKIP | WiFi setup |
| Hello from `/playdeck:ping` | Any input | Dismiss |
| Connecting | Hold 3 s | WiFi setup |
| WiFi setup | Press | Retry the saved network |

To change which button does what, edit `BTN_ALLOW`, `BTN_ALWAYS`, `BTN_DENY`, `BTN_DEFER`, `BTN_SEND`, `BTN_BACK`, `BTN_TALK`, `BTN_STOP` and `BTN_GAME` in `firmware/playdeck-ai/src/config.h`. Button presses are ignored for the first 0.7 s an approval is on screen, so a press meant for something else can't approve a command. The screen dims after 5 minutes without news from Claude or input. The first touch after that only wakes it.

## How approvals work

Claude Code runs a `PermissionRequest` hook only when it would otherwise ask you. The helper sends the request to the deck and waits for a button. Then:

- **Allow / Deny** → returned to Claude Code as the decision.
- **Allow for session** → allowed, plus the rule Claude Code suggested for "don't ask again" (for example `Bash(npm test:*)`), saved for this session only, never to your settings files. The deck offers it only when Claude Code has a suggestion.
- **On computer**, no answer within 60 s, device switched off, or queue full → the helper returns nothing and Claude Code shows its normal prompt.
- **Answered in Claude Code instead** → the request leaves the deck by itself: at once if you denied it or pressed Esc, and when the command finishes if you allowed it (Claude Code doesn't tell plugins any sooner). Until then, the buttons do nothing for that request.

In VS Code, Claude Code's own prompt appears at the same time, and the first answer counts. In the terminal, its prompt may not appear while the deck is waiting. If you're at the keyboard, press **On computer** or lower the wait by setting `"permission_timeout": 20` in `~/.claude/playdeck/config.json`.

Questions (`AskUserQuestion`) and plan approval (`ExitPlanMode`) always stay in the terminal; the deck just shows "needs you".

All the other hooks run with `async: true`, so they never slow Claude down. If the device is unreachable, the helper stops trying for 20 s and every hook returns immediately.

## Hold to talk

Hold LIKE on the home screen, speak, let go, then press PLAY to send it (within 30 s; hold LIKE again to add more). The deck has no microphone: it's a USB keyboard as well as a serial port, and it presses Claude Code's own [voice dictation](https://code.claude.com/docs/en/voice-dictation) key, so the Mac's microphone does the listening. It sends nothing else.

| Claude Code in | What the deck presses | Set up once |
|---|---|---|
| VS Code extension or desktop app | Cmd+D (Ctrl+D on Windows and Linux) on press and again on release | Click into the Claude panel so it has focus |
| Terminal | Holds Space while you hold LIKE | Run `/voice hold` (voice needs a claude.ai login) |

The deck picks the key for the session on its screen (the helper reports `CLAUDE_CODE_ENTRYPOINT`). To use other keys, for example after rebinding `voice:pushToTalk`, add to `~/.claude/playdeck/config.json` (sent to the deck when a session starts; `tap` = press at start and at stop, `hold` = held while talking):

```json
"voice_keys": {"vscode": "tap cmd+d", "cli": "hold space"}
```

Notes:
- The deck has to be plugged into the computer by USB (not just a charger). Without that, LIKE shows "Talk needs the USB cable".
- The keys go to whichever window has focus, so keep Claude focused while you talk. Check that the deck shows a session from that same app: it can't see which window you're in. In a browser, Cmd+D or Ctrl+D adds a bookmark, so dictation from the deck doesn't work there.
- If a terminal only gets spaces, voice is off there: run `/voice hold`.
- macOS may open the Keyboard Setup Assistant the first time; just close it.
- A key is never held longer than 5 minutes.
- Send presses Return in the focused window, so check the transcript before you press it.

## Sending commands from the deck

Press PLAY on the home screen, choose a prompt with the knob and press it. The pet cheers, the home screen shows "Queued: ...", and Claude gets the prompt as if you had typed it:

- **Claude is idle**: it starts right away (within about a second).
- **Claude is busy**: the command waits on the deck and is delivered when the turn ends.
- **Changed your mind**: open the Send screen again and choose "Cancel the queued command".

How it works: on `SessionStart` and `Stop`, the plugin starts `playdeck.py wait` as an [`asyncRewake`](https://code.claude.com/docs/en/hooks) hook. It runs in the background, asks the deck for a command every second (every 3 s after 10 minutes idle), and when it gets one it exits with code 2, which wakes Claude with the command. While Claude is busy with something you typed, it takes no commands and only tells the deck every 5 s that the computer is still there; the next `Stop` starts a new one. If the deck restarts, it adds the session again. It ends when Claude Code does, and gives up after 23 hours idle. It doesn't run for `claude -p` or Agent SDK programs, which would wait for it instead of exiting. Each request is one small signed HTTP call on your LAN.

To use your own prompts (up to 8, 63 characters each), add them to `~/.claude/playdeck/config.json`; they're sent to the deck when a session starts:

```json
"deck_prompts": ["Continue", "Run the tests", "Commit the changes", "Open a PR"]
```

A project can add its own prompts (up to 8) in `.claude/playdeck.json` at the repo root. They appear first in that project's list, marked with an orange dot, and edits show up after the next turn:

```json
{"prompts": ["Flash the firmware and take a screenshot", "Run the e2e tests"]}
```

## Security

- Requests and replies are signed with HMAC-SHA256 using the pairing code as the key. The code itself is never sent over the network. The device rejects unsigned or replayed requests, and the helper ignores any reply that isn't signed by the paired device, so a spoofed device on the network can't approve anything.
- Approvals can only come from the physical buttons. There is no network endpoint that approves.
- Traffic is plain HTTP, so someone on the same network can read the commands being approved and the status text. They can't change them. Use a trusted network.
- The WiFi setup hotspot uses WPA2 with a random password shown only on the screen, and the setup page escapes network names.
- The pairing code is stored at `~/.claude/playdeck/config.json` (mode 600) on the computer and in NVS on the device. A new code (hold the knob twice on the status screen) un-pairs everything.

## Developing without hardware

```
# from the repo root
python3 tools/mock_device.py --code ABCD-EFGH-JKLM            # answer approvals by typing "a 1" / "d 1" / "t 1"
python3 plugin/scripts/playdeck.py pair 127.0.0.1:8765 ABCD-EFGH-JKLM
```

With the real device, `tools/screenshot.py` saves what is on screen as a PNG and can force a pet mood, a screen or a moment of the boot animation, using the pairing in `~/.claude/playdeck/config.json`:

```
python3 tools/screenshot.py now.png
python3 tools/screenshot.py "mood heart 1200" heart.png "screen clock" clock.png "screen auto"
python3 tools/screenshot.py "boot 2500" boot.png "boot 99999"
```

The same commands work over USB serial (`pio device monitor`, type `mood dizzy`).

The development build adds more debug commands that act on the deck (simulated button presses, a frozen clock, a mode that ignores real sessions and mutes the keyboard), for scripted tests and screen captures. Flash it with `pio run -e playdeck_ai_dev -t upload`, and the normal build (`pio run -t upload`) when you're done.

Serial also has `pair`, which prints the deck's address and pairing code (for example `pair 192.168.0.184 ABCD-EFGH-JKLM (playdeck.local)`), so you can pair without opening the status screen. It works only over USB, never through `/api/debug`, because the pairing code is the key that signs every request.

Set `PLAYDECK_DEBUG=1` (or `"debug": true` in the config) to save the raw JSON Claude Code sends to each hook and the status line in `~/.claude/playdeck/debug-*.json`. Errors in the helper are logged to `~/.claude/playdeck/error.log` and never affect Claude Code.

## Protocol

`POST /api/<endpoint>` with a JSON body and headers `X-Deck-Nonce` (random hex) and `X-Deck-Sig` = hex HMAC-SHA256(code, `"POST\n" + path + "\n" + nonce + "\n" + body`). Replies carry `X-Deck-Sig` = HMAC(code, `"RESP\n" + nonce + "\n" + body`).

| Endpoint | Body | Reply |
|---|---|---|
| `/api/ping` | optional `sid` (keeps that session listed), `show: true` with `proj` (Melty waves) | `{"ok":true,"v":2,"fw":"1.1.0","sessions":1}` (`v` is the protocol version; 1.0.0 has 1), with `show` also `shown`: false during an approval, dictation or the boot animation |
| `/api/event` | `sid, ts, proj, ui (vscode/cli), st (idle/thinking/tool/waiting/done/error/end), txt` | `{"ok":true}` |
| `/api/tasks` | `sid, ts, done, total, items: [[text, "c"/"a"/"p"], ...]` (max 12) | `{"ok":true}` |
| `/api/status` | `sid, model, ctx, ctxk, cost`, and two plan limits of the assistant: `l1, l1r, l1n` and `l2, l2r, l2n` (`ctxk` = context tokens in thousands when the % isn't known; `*r` = seconds until reset; `*n` = label). `h5, h5r, d7, d7r` are Claude Code's names for the same two | `{"ok":true}` |
| `/api/perm` | `sid, proj, tool, detail, timeout, always` (`true` = offer Allow for session) | `{"id":N}` (`0` = busy) |
| `/api/perm/poll` | `id` | `{"decision":"pending"/"allow"/"always"/"deny"/"defer"/"gone"}` |
| `/api/perm/cancel` | `id` | `{"ok":true}` |
| `/api/cmd/take` | `sid` | `{"cmd":"..."}` or `{"cmd":null}`; taking clears it. `"known":false` if the deck doesn't have that session (it restarted) |
| `/api/cmd/poll` | `sids: [...]` (v 2) | The same for several sessions at once: `{"cmds":{"<sid>":"..."},"unknown":["<sid>"]}`. `unknown` = not on the deck, though there is room |
| `/api/agents` | `agents: [{id, name, color, on, keys: {cli: {talk, stop}, vscode: {talk, stop}}}]` (v 2; `color` = `"8A7CF6"`, `on` = connected) | `{"ok":true}` |
| `/api/prompts` | `items: [text, ...]` (max 8), optional `keys: {vscode, cli}` (voice keys); with `sid`: that session's project prompts | `{"ok":true}` |
| `/api/debug` | `cmd` (`boot [ms]`, `mood <name> [ms]`, `screen <name>`, `queue <#>`, `heap`, `talkview`, `jump`) | `{"result":"..."}` |
| `/api/shot` | `{}` | raw 320x240 RGB565 (big-endian), unsigned |

Requests about a session can carry `agent` (`claude`, `codex`, `opencode`, ...; `claude` if missing) and `send` (`true` if the session takes prompts from the deck). A deck on protocol 1 ignores both. An assistant the deck has never heard of gets its name and colour from `/api/agents`, so a new one needs no new firmware.

Every request also carries `ts` (epoch ms) and `tz` (local UTC offset in seconds); the device sets its clock from them (and from NTP) for the clock screen.

`GET /hello` is unauthenticated and only identifies the device.

## Status

- The helper is tested against `tools/mock_device.py` by `python3 -m unittest discover tests`: setup, pairing, a deck that moved, a rejected code, approvals answered elsewhere, and the real hook commands in each shell. CI is set up to run it on macOS, Linux and Windows, there both in Git Bash and in PowerShell.
- On Windows, reading the pairing code over USB hasn't been tried with a real deck yet. If it fails, setup asks for the code.
- The firmware runs on the PlayDeck: approvals, the boot animation, every pet mood and every screen have been checked on the device with `tools/screenshot.py`.
- The field names for `rate_limits` and `context_window` in the status line were read from Claude Code 2.1.339. If a gauge stays at `--`, check `debug-statusline.json` with debug enabled.
- Task tracking for the newer `TaskCreate`/`TaskUpdate` tools is best-effort. `TodoWrite` is fully supported.
