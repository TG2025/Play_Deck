# Changelog

Notable changes to the PlayDeck firmwares and the Claude Code plugin. The two firmwares are versioned separately; see [docs/hacking.md](docs/hacking.md#versions-and-releases). The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## Music controller for Spotify

### 1.0.0 (unreleased)

First public release.

- Play/pause, next, previous, like and volume
- Track info and album art on screen
- WiFi setup hotspot with a captive portal, joined by a QR code on the screen
- Boot animation: the Toasty Gear gear pops out of the toaster and turns into a CD
- WiFi network shared with the Playdeck AI firmware
- Spotify login from a phone or computer through the device's HTTPS page
- Profile menu for several WiFi networks and Spotify accounts

## Playdeck AI

### Unreleased

An update of the plugin. Decks don't need new firmware.

- Claude Code sessions show the name of the chat instead of the project folder: the one you gave it with `/rename`, or else Claude's. A new chat shows the folder until it has a name

### 1.2.0 (2026-12-28)

An update of the helper on the computer. A deck on 1.1.0 doesn't need new firmware.

- Grok Build, formerly Cursor (terminal version, desktop app, Cursor CLI): status, and in the terminal version tasks, context and when it needs you. Approvals stay in Grok Build
- Google Antigravity (CLI and app): status, tasks, when it needs you, and in the CLI context and limits. Approvals stay in Antigravity
- `cursor`, `agy` and `google` work as names in `connect` and in the installers

### 1.1.0 (2026-12-28)

Works with several coding assistants at once, not only Claude Code. Decks on 1.0.0 keep working with Claude Code and the new plugin.

- Codex and OpenCode: status, approvals, tasks, usage and prompts from the deck. See [docs/assistants.md](docs/assistants.md)
- GitHub Copilot CLI: status, tasks, context, and when it needs you. Approvals stay in Copilot
- A switcher on the deck (press BACK): sessions of one assistant or of all of them. Approvals from every assistant always come up, with the name of who is asking
- Name, colour, plan limits and Stop key per assistant
- Up to 8 sessions instead of 4. A session that waits for you is never dropped for a new one
- `connect`, `disconnect` and `agents` commands, and `/playdeck:setup` offers to connect the assistants it finds
- `install.sh` and `install.ps1` connect the assistant you name (`... | sh -s -- codex`), with or without Claude Code
- Every assistant has its own setup, and `agents` shows which are connected and which haven't been heard from yet
- "Terminal" on the approval screen is now "On computer"
- The plugin stays quiet when another assistant runs Claude Code's hooks

### 1.0.0 (unreleased)

First public release.

- Live Claude Code status, task progress, context and plan usage, in the terminal and in VS Code
- Approve or deny permission requests with the buttons. Requests answered in Claude Code instead leave the deck by themselves
- Hold to talk, stop, and sending prompts from the deck
- Melty, the toast pet, and the Bug Hop game
- Flashing over USB without the BOOT button
- WiFi network shared with the music controller firmware
- Claude Code plugin for macOS, Linux and Windows. `/playdeck:setup` connects the deck in one step, without typing a code when it's plugged in by USB
- Status screen (hold the knob) with a connection test, and `/playdeck:ping` to say hello on the deck
- The computer finds the deck again when its address changes, and Claude says so when the pairing code no longer matches
