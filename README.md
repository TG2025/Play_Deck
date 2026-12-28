# PlayDeck

<p align="center">
  <a href="https://www.toastygear.com/"><img src="docs/media/playdeck.jpg" width="800" alt="A black PlayDeck on a desk, with four orange keys, a volume knob and a screen that reads WiFi connected"></a>
</p>

<p align="center">
  <a href="https://www.toastygear.com/"><b>Buy a PlayDeck</b></a> ·
  <a href="https://www.toastygear.com/pages/firmware"><b>Update in your browser</b></a> ·
  <a href="https://discord.com/invite/tMC4pQSdmF"><b>Join the Discord</b></a> ·
  <a href="docs/hacking.md"><b>Hack it</b></a>
</p>

PlayDeck is a small desk controller made by [Toasty Gear](https://www.toastygear.com/): an ESP32-S3, four buttons, a clickable knob and a 320x240 colour screen. This is the open-source repository for the code that runs on it, with everything you need to build, flash and change it.

## Get the hardware

PlayDecks are sold at **[toastygear.com](https://www.toastygear.com/)**. Toasty Gear flashes each one with the latest firmware during assembly, so it arrives ready to set up. You can choose which firmware comes pre-flashed: the music controller or the coding assistant (Playdeck AI). You can switch to the other one later.

## Firmware

There are two firmwares. They run on the same hardware and you switch between them by flashing.

| Firmware | What it does | Guide |
|---|---|---|
| **Music controller for Spotify** | Play, pause, skip, like and set the volume from your desk, with album art and track info on screen. Talks to the Spotify Web API over WiFi. | [docs/spotify.md](docs/spotify.md) |
| **Playdeck AI** | A companion for [Claude Code](https://claude.com/claude-code), Codex, OpenCode, GitHub Copilot, Grok Build (formerly Cursor) and Google Antigravity, all on one deck: live status, task progress and usage limits, physical buttons to approve permission requests, hold-to-talk, and a pet. | [docs/playdeck-ai.md](docs/playdeck-ai.md), [assistants](docs/assistants.md) |

## Get started

**Already have a PlayDeck?** It comes flashed, so go straight to the guide for your firmware in the table above.

**Want to update without installing anything?** Use the [web flasher on toastygear.com](https://www.toastygear.com/pages/firmware) in Chrome or Edge on a computer. Plug in the PlayDeck, click Update and wait for it to finish. It currently installs the music controller firmware. We aim to keep the web flasher and this repository on the same release version.

**Prefer the command line, or want Playdeck AI?** When a release is available on the [Releases](../../releases) page, download its firmware image and flash it:

```
pip install esptool
esptool --chip esp32s3 write-flash 0x0 playdeck-<firmware>-<version>.bin
```

If the upload can't connect, hold the BOOT button while plugging in the USB cable and try again.

The release image also overwrites the area where the Playdeck AI firmware keeps its pairing code and where the two firmwares share the WiFi network, so you pair again after flashing it. (The Playdeck AI firmware can still take the WiFi network from the music controller's own settings, which the image leaves alone.) Building from source and uploading with PlatformIO keeps them.

**Want to build it yourself?** Install [VS Code](https://code.visualstudio.com/) with the [PlatformIO](https://platformio.org/install/ide?install=vscode) extension, open `Play_Deck.code-workspace`, pick a firmware in the status bar and click Upload. Or from a terminal:

```
cd firmware/spotify        # or firmware/playdeck-ai
pio run -t upload
```

All libraries are pinned and downloaded by PlatformIO. Nothing has to be installed or patched by hand.

## Make it yours

The music controller and Playdeck AI are two uses for PlayDeck, but the hardware is a versatile platform: a screen, buttons, a knob, WiFi and USB on a chip you can program. More applications are welcome, whether that's a smart home remote, a timer, a game or something we haven't thought of.

We encourage you to hack it. Start with the [hacking guide](docs/hacking.md) and the [hardware reference](docs/hardware.md), and see [CONTRIBUTING.md](CONTRIBUTING.md) if you'd like to share your changes here.

## Community

There's an active, growing community on **[Discord](https://discord.com/invite/tMC4pQSdmF)**, where people share how they use their PlayDecks. Come and show your setup, get help or swap ideas for new firmware.

## What's in the repository

```
firmware/spotify/       Music controller firmware (PlatformIO project)
firmware/playdeck-ai/   Playdeck AI firmware (PlatformIO project)
plugin/                 The computer side of Playdeck AI: Claude Code plugin and helper script
install.sh, .ps1        Connect the other assistants: Codex, OpenCode, Copilot, Cursor, ...
tools/                  Desktop simulator of the deck, screenshot tool, logo converter
docs/                   User guides, hardware reference, hacking guide
```

## Documentation

- [Hardware](docs/hardware.md): parts, pin assignments, how to build your own
- [Music controller for Spotify](docs/spotify.md): setup, controls, troubleshooting, how it works
- [Playdeck AI](docs/playdeck-ai.md): setup, controls, security, protocol
- [Playdeck AI with other coding assistants](docs/assistants.md): Codex, OpenCode, GitHub Copilot, Grok Build (Cursor), Antigravity, and what works where
- [Hacking guide](docs/hacking.md): building, where things live, common changes, releasing
- [Contributing](CONTRIBUTING.md) and [security policy](SECURITY.md)

## License

The code in this repository is released under the [MIT License](LICENSE). Third-party libraries keep their own licenses; see [docs/hacking.md](docs/hacking.md#libraries).

PlayDeck is an independent project. It is not affiliated with, sponsored by or endorsed by Spotify AB, Anthropic, OpenAI, GitHub, Google, or the makers of OpenCode, Cursor and Grok. Spotify is a trademark of Spotify AB. Claude and Claude Code are trademarks of Anthropic, PBC. Codex, OpenCode, GitHub Copilot, Gemini, Antigravity, Cursor, Grok and other product names belong to their owners and are used only to say what PlayDeck works with.
