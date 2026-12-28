# Hacking guide

How to build the firmwares, where things live, and how to change them.

## Build and flash

Each firmware is its own [PlatformIO](https://platformio.org/) project. They share the hardware but no code and no stored settings.

| Firmware | Folder | Build environment |
|---|---|---|
| Music controller for Spotify | `firmware/spotify/` | `playdeck` |
| Playdeck AI | `firmware/playdeck-ai/` | `playdeck_ai` (and `playdeck_ai_dev`) |

In VS Code, install the PlatformIO extension and open `Play_Deck.code-workspace`. From a terminal, in a firmware folder:

```
pio run                 # build
pio run -t upload       # flash over USB
pio device monitor      # serial at 115200, with crash backtraces decoded
pio run -t erase        # wipe the whole flash, including saved settings
```

The first build downloads the toolchain and libraries, which takes a few minutes. PlatformIO needs Python 3.10 or newer; the VS Code extension brings its own.

The Playdeck AI firmware runs the USB port as a keyboard plus serial port. It restarts into the bootloader when a flashing tool asks for it, so uploads don't need the BOOT button; `src/usb_flash.cpp` explains how. Keep that working when you change anything about USB: to reach the BOOT button, users have to open the case. If the firmware crashes at boot and an upload can't connect, hold BOOT while plugging in the cable.

## Board settings

Both `platformio.ini` files use the `esp32-s3-devkitc-1` board definition with 8 MB flash, no PSRAM, the `default_8MB.csv` partition layout and USB serial enabled at boot. The platform is [pioarduino](https://github.com/pioarduino/platform-espressif32), pinned to a release that ships Arduino-ESP32 core 3.3, so every machine builds with the same core.

## Libraries

| Library | Where it comes from | License |
|---|---|---|
| [ArduinoJson](https://arduinojson.org/) 7.4.3 | PlatformIO registry, pinned in `platformio.ini` | MIT |
| [LovyanGFX](https://github.com/lovyan03/LovyanGFX) 1.2.9 | Toasty Gear fork, pinned by tag in `platformio.ini` | FreeBSD, with parts under other licenses; see the library's `license.txt` |
| esp32_idf5_https_server and its compat layer (Spotify firmware only) | Copied into `firmware/spotify/lib/` with two small patches | MIT |

**LovyanGFX fork.** The fork differs from upstream in one place: `qrcode()` in `src/lgfx/v1/LGFXBase.cpp` draws white modules on a black background, to match the dark screens. Because of that, `qrcode()` draws its own black quiet zone. Don't draw a white box behind a QR code, or phones won't scan it. To change the library, commit to the fork, move or add a tag, and update the tag in both `platformio.ini` files.

**HTTPS server libraries.** `firmware/spotify/lib/README.md` lists the upstream versions and the local patches. The request and header length limits are set as build flags in `platformio.ini`, not edited in the source.

## Common changes

| To change | Edit |
|---|---|
| Pins for buttons and the knob | `firmware/spotify/src/hardware.h`, `firmware/playdeck-ai/src/config.h` |
| Display pins, panel driver, rotation | `src/LGFX_Config.hpp` in each firmware |
| Which button does what on Playdeck AI | The `BTN_*` values in `firmware/playdeck-ai/src/config.h` |
| Screens of the music controller | `firmware/spotify/src/display_manager.cpp` |
| Logo art, boot animation timing and layout, look of the setup web pages, the shared WiFi network (both firmwares) | `firmware/common/` |
| What comes out of the toaster at boot | `drawBoot` in `firmware/spotify/src/loading_animation.cpp` (the CD) and `firmware/playdeck-ai/src/ui.cpp` (the pet) |
| Spotify calls and the setup web page | `firmware/spotify/src/spotify_api.cpp` |
| Screens of Playdeck AI | `firmware/playdeck-ai/src/ui.cpp` |
| The pet | `firmware/playdeck-ai/src/pet.cpp` |
| The Bug Hop game | `firmware/playdeck-ai/src/game.cpp` |
| What the computer sends to Playdeck AI | `plugin/scripts/playdeck.py` and `firmware/playdeck-ai/src/deck_server.cpp` |
| Another coding assistant for Playdeck AI | A module in `plugin/scripts/deck_agents/`, see [below](#adding-a-coding-assistant) |

Architecture notes for each firmware are in [spotify.md](spotify.md#how-it-works) and [playdeck-ai.md](playdeck-ai.md#protocol).

## Working on Playdeck AI without hardware

`tools/mock_device.py` implements the same signed HTTP API as the firmware, so the plugin can be developed and tested on a computer alone:

```
python3 tools/mock_device.py --code ABCD-EFGH-JKLM
python3 plugin/scripts/playdeck.py pair 127.0.0.1:8765 ABCD-EFGH-JKLM
```

To try the plugin from your checkout in Claude Code, add the checkout as a marketplace: `/plugin marketplace add /path/to/Play_Deck`.

The `playdeck_ai_dev` build environment adds debug commands that act on the deck, such as simulated button presses. Keep new debug-only features behind `#ifdef DECK_DEV` so they stay out of release builds.

## Adding a coding assistant

`plugin/scripts/deck_agents/` has one module per assistant. The comment at the top of its `__init__.py` lists what a module provides. In short, it turns the assistant's hooks into the input Claude Code's hooks have, which `playdeck.py` already handles, and turns the deck's answer into what the assistant expects.

- Record real hook input first, remove personal data, and keep it in `tests/fixtures/<assistant>/` for the tests.
- An approval without an answer, or any error, must end in the assistant's own question. Never approve by default, and check that "allow" can't override the user's own deny rules.
- Send only what the deck shows. Some assistants put the user's email address in every hook.
- Edit the assistant's settings with `edit_json`, which keeps other entries and a backup.
- Add the new file to `files()`, or it isn't copied to `~/.claude/playdeck`.

The firmware needs no change: name, colour and keys arrive through `/api/agents`. Give an assistant that will stay a fixed entry in `deck_state.cpp`.

## Things to keep in mind

- **Memory.** There is no PSRAM. Keep JSON documents small, avoid building large `String`s, and check the free heap after a change that allocates.
- **Two cores in the Spotify firmware.** Network calls belong on core 0 in the polling task. `loop()` on core 1 must stay responsive for buttons and the display.
- **The watchdog** is disabled during boot in the Spotify firmware, because library initialization is slow.
- **Security.** Read [SECURITY.md](../SECURITY.md) before changing the pairing, signing or HTTPS code.

## Versions and releases

The two firmwares are versioned separately, following [semantic versioning](https://semver.org/). A release is a git tag:

| Firmware | Tag | Example |
|---|---|---|
| Music controller for Spotify | `spotify-v<version>` | `spotify-v1.0.0` |
| Playdeck AI | `playdeck-ai-v<version>` | `playdeck-ai-v1.2.0` |

Pushing such a tag runs `.github/workflows/release.yml`. It builds that firmware with the version compiled in (printed on the serial port at boot), and publishes a GitHub release with the full flash image, its SHA-256 checksum, a build provenance attestation and generated release notes. A version with a suffix, such as `1.1.0-beta.1`, is published as a pre-release.

To make a release:

1. Add the changes to `CHANGELOG.md` under the new version.
2. For Playdeck AI, raise the version in `plugin/.claude-plugin/plugin.json` if the plugin changed.
3. Merge to `main`, then tag that commit and push the tag:

```
git tag playdeck-ai-v1.2.0
git push origin playdeck-ai-v1.2.0
```

A Playdeck AI release also has `playdeck-helper-<version>.zip` with `plugin/scripts`, which `install.sh` and `install.ps1` download. The Claude Code plugin isn't part of the release files. Claude Code installs it straight from the `main` branch, so plugin changes reach users when they are merged and users update the plugin.

Every push and pull request also runs `.github/workflows/build.yml`, which builds both firmwares and checks the Python scripts.
