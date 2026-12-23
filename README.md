# PlayDeck

PlayDeck is a small desk controller by [Toasty Gear](https://github.com/TG2025): an ESP32-S3, four buttons, a clickable knob and a 320x240 colour screen. This repository holds its open-source firmware, and everything you need to build, flash and change it.

There are two firmwares. They run on the same hardware and you switch between them by flashing.

| Firmware | What it does | Guide |
|---|---|---|
| **Music controller for Spotify** | Play, pause, skip, like and set the volume from your desk, with album art and track info on screen. Talks to the Spotify Web API over WiFi. | [docs/spotify.md](docs/spotify.md) |
| **Claude Deck** | A companion for [Claude Code](https://claude.com/claude-code): live status, task progress and usage limits, physical buttons to approve permission requests, hold-to-talk, and a pet. | [docs/claude-deck.md](docs/claude-deck.md) |

## Get started

**Just want to use it?** Download a ready-made firmware image from the [Releases](../../releases) page and flash it:

```
pip install esptool
esptool --chip esp32s3 write-flash 0x0 playdeck-<firmware>-<version>.bin
```

Then follow the guide for that firmware in the table above. If the upload can't connect, hold the BOOT button while plugging in the USB cable and try again.

The release image also overwrites the area where the Claude Deck firmware keeps its WiFi network and pairing code, so you set those up again after flashing it. Building from source and uploading with PlatformIO keeps them.

**Want to build it yourself?** Install [VS Code](https://code.visualstudio.com/) with the [PlatformIO](https://platformio.org/install/ide?install=vscode) extension, open `Play_Deck.code-workspace`, pick a firmware in the status bar and click Upload. Or from a terminal:

```
cd firmware/spotify        # or firmware/claude-deck
pio run -t upload
```

All libraries are pinned and downloaded by PlatformIO. Nothing has to be installed or patched by hand.

## What's in the repository

```
firmware/spotify/       Music controller firmware (PlatformIO project)
firmware/claude-deck/   Claude Deck firmware (PlatformIO project)
plugin/                 Claude Code plugin, the computer side of Claude Deck
tools/                  Desktop simulator of the deck, screenshot tool, logo converter
docs/                   User guides, hardware reference, hacking guide
```

## Documentation

- [Hardware](docs/hardware.md): parts, pin assignments, how to build your own
- [Music controller for Spotify](docs/spotify.md): setup, controls, troubleshooting, how it works
- [Claude Deck](docs/claude-deck.md): setup, controls, security, protocol
- [Hacking guide](docs/hacking.md): building, where things live, common changes, releasing
- [Contributing](CONTRIBUTING.md) and [security policy](SECURITY.md)

## License

The code in this repository is released under the [MIT License](LICENSE). Third-party libraries keep their own licenses; see [docs/hacking.md](docs/hacking.md#libraries).

PlayDeck is an independent project. It is not affiliated with, sponsored by or endorsed by Spotify AB or Anthropic. Spotify is a trademark of Spotify AB. Claude and Claude Code are trademarks of Anthropic, PBC.
