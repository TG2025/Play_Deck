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

- Live Claude Code status, task progress, context and plan usage
- Approve or deny permission requests with the buttons
- Hold to talk, stop, and sending prompts from the deck
- Melty, the toast pet, and the Bug Hop game
- Flashing over USB without the BOOT button
- WiFi network shared with the music controller firmware
- Claude Code plugin for macOS, Linux and Windows. `/playdeck:setup` connects the deck in one step, without typing a code when it's plugged in by USB
- The computer finds the deck again when its address changes, and Claude says so when the pairing code no longer matches

## Playdeck Studio

### 0.1.0 (unreleased)

- Runs small JavaScript apps, installed over USB from a web page
- A menu for up to 12 apps, which keep what they remember
- Keyboard shortcuts and media keys, with permission
- The same engine for the browser, with a test that compares both
