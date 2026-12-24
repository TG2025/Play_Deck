# Music controller for Spotify

This firmware turns the PlayDeck into a physical remote for Spotify. It connects to your WiFi and talks to the Spotify Web API directly, so it controls whatever is playing on your account: phone, computer or speaker.

- Play and pause, next and previous track
- Like or unlike the current song
- Volume on the knob
- Track title, artist, progress and album art on screen
- Several WiFi networks and Spotify accounts, switchable from a menu on the device

## What you need

- A PlayDeck with this firmware (see the [README](../README.md#get-started) for flashing)
- A 2.4 GHz WiFi network
- A Spotify **Premium** account. With a free account the screen shows what's playing, but Spotify doesn't allow the buttons to control it.
- A phone or computer on the same network, for the one-time setup

## Setup

### 1. Connect the PlayDeck to your WiFi

1. Power on the PlayDeck. With no network saved, the screen shows a QR code, a hotspot name (`PlayDeck-XXXX`) and a password.
2. Scan the QR code with your phone, or join the hotspot by hand. The setup page opens by itself; if it doesn't, go to `192.168.4.1`.
3. Choose your network, enter its password and save. The PlayDeck restarts its WiFi and connects.

If the connection fails, the PlayDeck returns to the setup hotspot so you can try again.

If the Claude Deck firmware was on this PlayDeck before and had WiFi set up, this step is skipped: the two firmwares share the saved network (see [Storage](#storage)).

### 2. Open the PlayDeck's page

Once connected, the screen shows a QR code and an address such as `192.168.1.123`. Scan the code, or type `https://` followed by that address into a browser on the same network.

Your browser will warn that the connection isn't private. That's expected: the PlayDeck uses a self-signed certificate, because Spotify only accepts `https` addresses for the next step. Choose **Advanced**, then **Proceed**.

### 3. Create a Spotify app

Spotify requires every device like this to use its own app credentials. Creating them is free and takes a few minutes.

1. Go to the [Spotify Developer Dashboard](https://developer.spotify.com/dashboard) and log in.
2. Choose **Create app**. The name and description can be anything.
3. As the **Redirect URI**, enter `https://<address>/callback`, using the address on the PlayDeck's screen, for example `https://192.168.1.123/callback`.
4. Select **Web API** when asked which API you'll use, accept the terms and save.
5. Open the app's settings and copy the **Client ID** and **Client secret**.

### 4. Enter the credentials and authorize

1. On the PlayDeck's page, paste the Client ID and Client secret and save.
2. Press the button to authorize with Spotify, log in if asked, and agree.
3. The page confirms the authorization, and the PlayDeck starts showing what's playing.

Start playback on any Spotify device and the track appears on screen.

### Keep the address stable

The redirect URI contains the PlayDeck's address. If your router gives the PlayDeck a different address later, logging in again will fail until you update the redirect URI in the Spotify dashboard. To avoid that, reserve a fixed address for the PlayDeck in your router's DHCP settings.

## Controls

| Input | Action |
|---|---|
| Top left button | Play / pause |
| Top right button | Like or unlike the current song |
| Bottom left button | Previous track |
| Bottom right button | Next track |
| Turn the knob | Volume |
| Hold the knob 3 s | Open the profile menu |

### Profile menu

The menu switches between saved WiFi networks and Spotify accounts.

| Input | Action |
|---|---|
| Turn the knob | Move the selection |
| Press the knob | Choose. First a WiFi network, then a Spotify account. |
| Hold the knob 3 s | Back one step, or leave the menu |
| Hold the top right button 1 s on an account | Delete that account |

**+ Add WiFi** reopens the setup hotspot to add a network. **+ New Account** adds another Spotify account; the screen then shows the QR code so you can enter its credentials. The menu closes by itself after 30 seconds without input.

## Troubleshooting

**The PlayDeck's page doesn't load.** Check that your phone or computer is on the same WiFi network, and that the address starts with `https://`.

**Spotify says the redirect URI is invalid.** The URI in the Spotify dashboard must match exactly: `https://`, the address on the PlayDeck's screen, then `/callback`.

**The track shows but the buttons do nothing.** The screen says "Spotify Premium required": controlling playback needs a Premium account.

**Nothing shows.** Start playback on a Spotify device first. The PlayDeck controls an active session; it doesn't play music itself.

**The PlayDeck asks to log in again.** Its saved login expired or was revoked. Scan the QR code and authorize again.

**To start over completely,** erase the flash and upload the firmware again: `pio run -t erase`, then `pio run -t upload`, in `firmware/spotify/`.

## How it works

This section is for people who want to change the firmware. See also the [hacking guide](hacking.md).

### Modes

```
MODE_SETUP       hotspot "PlayDeck-XXXX" (WPA2, QR code on screen) with a captive portal (ap_server.cpp)
     | WiFi credentials saved
MODE_CONNECTING  non-blocking WiFi connect (wifi_manager.cpp)
     | connected
MODE_NORMAL      HTTPS server, Spotify login, polling loop
     | hold knob
MODE_MENU        profile menu (WiFi network, then Spotify account)
```

A failed connection returns to `MODE_SETUP`. Losing WiFi in `MODE_NORMAL` returns to `MODE_CONNECTING`.

### Two cores

- **Core 0** runs `spotifyPollingTask`: it takes commands from `commandQueue`, calls the Spotify API, and polls the playback state every second when idle.
- **Core 1** runs `loop()`: buttons, display and the web server.

The shared `sharedPlaybackState` is protected by `playbackStateMutex`. A button press updates the screen immediately, before Spotify confirms it.

### Source files

| File in `firmware/spotify/src/` | Role |
|---|---|
| `main.cpp` | `setup()`, `loop()`, mode machine, profile menu, FreeRTOS tasks |
| `spotify_api.cpp` | Login flow, token handling, all Spotify calls, the HTTPS setup page |
| `ap_server.cpp` | Setup hotspot and its captive portal |
| `wifi_manager.cpp` | Non-blocking WiFi connection |
| `config_manager.cpp` | Settings in LittleFS: WiFi networks and Spotify accounts |
| `hardware.cpp` | Button debounce, encoder interrupt |
| `display_manager.cpp` | Screen drawing, album art |
| `loading_animation.cpp` | Boot animation, connecting screen, WiFi setup and Spotify login QR screens |
| `ui_style.h` | Colours of those screens and the accent of the setup web pages |
| `LGFX_Config.hpp` | Display pins and panel driver |
| `cert.h` | Self-signed certificate for the HTTPS server |
| `log.cpp` | Levelled serial logging |

### Login flow

1. In `MODE_NORMAL`, `startTestServer()` starts an HTTPS server on port 443.
2. `setupSpotifyAuth()` looks for a saved refresh token and tries to refresh it.
3. Without tokens, the screen shows the QR code. `GET /` serves the credential form, or the authorize button if credentials exist.
4. `POST /save-spotify` stores the Client ID and secret.
5. Spotify redirects the browser to `https://<address>/callback?code=...`.
6. `GET /callback` exchanges the code for tokens at `accounts.spotify.com/api/token` and saves them.

Access tokens are refreshed 60 seconds before they expire.

### Storage

Settings live in `/config.json` on LittleFS, with a list of WiFi networks and a list of Spotify accounts, one of each active. The current album art is cached as `/cover.jpg`. The `SpotifyConfig` struct is a flat view of the active network and account; use `hasWiFiConfig()`, `hasSpotifyCredentials()` and `hasSpotifyTokens()` to check state.

The network that last connected is also written to NVS (`firmware/common/wifi_store.h`), where the Claude Deck firmware reads it. At boot, a network found there that isn't in `/config.json` yet is added and made active.

### Constraints

- There is no PSRAM, so memory is tight. JSON document sizes and `String` use matter.
- The HTTPS server certificate must be ECDSA P-256. An RSA 2048 certificate fails in the ESP32's hardware accelerator.
- Outbound calls to Spotify don't verify Spotify's certificate (`setInsecure()`).
- The certificate's private key in `cert.h` is public and the same on every device. See the [security policy](../SECURITY.md#known-limitations).
