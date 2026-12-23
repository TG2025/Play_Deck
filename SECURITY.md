# Security policy

## Reporting a problem

Please report security problems privately, through **Security > Report a vulnerability** on this repository's GitHub page. Don't open a public issue for them.

Fixes are made on the `main` branch and shipped in the next release of the affected firmware.

## Known limitations

These are design trade-offs of the current firmware. They are documented here so you can decide whether they matter on your network.

### Music controller for Spotify

- **Shared HTTPS key.** The setup page is served over HTTPS with a self-signed certificate whose private key is in `firmware/spotify/src/cert.h`. The key is public and the same on every device. The HTTPS connection therefore doesn't protect against someone on your network who impersonates the PlayDeck or intercepts the setup page, where the Spotify Client ID and secret are entered. Do the setup on a network you trust. To use your own key, follow the instructions at the top of `cert.h` and rebuild. A certificate generated on each device at first boot is planned.
- **Spotify's certificate isn't verified.** Calls to Spotify use TLS without certificate validation, so they are encrypted but not protected against an attacker who can redirect the device's traffic.
- **Open setup hotspot.** The `PlayDeck_Setup` hotspot has no password. The WiFi password you enter on it is sent unencrypted over that hotspot.
- **Credentials at rest.** WiFi passwords and Spotify tokens are stored unencrypted in the device's flash. Erase the flash (`pio run -t erase`) before giving the device away.

### Claude Deck

- **Plain HTTP.** Requests between the computer and the deck are signed, so they can't be forged or changed, but they aren't encrypted. Someone on the same network can read the status text and the commands waiting for approval.
- **The pairing code is the key.** Anyone who has it can send requests to the deck. It is stored in `~/.claude/playdeck/config.json` on the computer and in the device's flash.

The Claude Deck's protections are described in [docs/claude-deck.md](docs/claude-deck.md#security).
