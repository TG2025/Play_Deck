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
