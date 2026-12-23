# Contributing

Thanks for wanting to improve PlayDeck. Bug reports, fixes and new ideas are welcome.

## Reporting a bug

Open an issue and include:

- Which firmware and version (printed on the serial port at boot, or the release you flashed)
- What you did, what you expected and what happened
- The serial output if you can get it: `pio device monitor` in the firmware's folder

For security problems, see [SECURITY.md](SECURITY.md) instead.

## Proposing a change

1. For anything larger than a small fix, open an issue first so we can agree on the approach.
2. Fork the repository and create a branch from `main`.
3. Make the change. [docs/hacking.md](docs/hacking.md) explains the layout and how to build.
4. Build both firmwares if you touched shared settings, and say in the pull request what you tested and on what hardware. For plugin changes, test against `tools/mock_device.py`.
5. Open a pull request against `main`. The build check has to pass.

## Guidelines

- Keep a pull request to one topic.
- Match the style of the file you're editing.
- The device has no PSRAM, so watch memory use.
- Update the docs when behaviour changes, and add a line to `CHANGELOG.md`.
- Keep debug-only features of the Claude Deck behind `#ifdef DECK_DEV`.

By contributing, you agree that your contribution is released under the [MIT License](LICENSE).
