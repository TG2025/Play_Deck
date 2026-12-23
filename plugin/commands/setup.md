---
description: Set up a PlayDeck with Claude Code - find it, pair, and show what it can do
allowed-tools: Bash(python3:*), Bash(python:*)
---

Walk the user through setting up their PlayDeck. Keep each message short, do one step at a time, and wait for the user where a step needs them. The helper is `python3 "${CLAUDE_PLUGIN_ROOT}/scripts/playdeck.py"` (below: `playdeck.py`).

1. **Python.** Run `python3 --version`. The plugin needs Python 3.9 or newer. If it's missing, tell the user how to get it and stop:
   - macOS: run `xcode-select --install` (or install from python.org)
   - Windows: install Python 3 from python.org or `winget install Python.Python.3.12`; the plugin's hooks call `python3`, so this setup isn't supported on Windows yet. Say so plainly.
   - Linux: the distribution's `python3` package

2. **The deck on WiFi.** Ask whether the PlayDeck is switched on and connected to WiFi. On first start it shows a QR code for its setup hotspot: scan it with a phone and choose the WiFi network (the same one as this computer). The deck then shows its pairing screen. Wait for the user to confirm.

3. **Find it.** Run `playdeck.py find`. If it finds nothing, ask the user for the IP address shown on the deck's pairing screen (hold the knob for 3 seconds to open it).

4. **Pair.** Ask for the 12-character pairing code on the deck's pairing screen, then run `playdeck.py pair <code>`, or `playdeck.py pair <ip> <code>` if step 3 needed the IP. If the code is rejected, ask the user to check it on the screen.

5. **Status line (terminal users).** Ask whether they use Claude Code in a terminal. If yes, run `playdeck.py install-statusline`; it adds context and plan limits to the deck. If they only use the VS Code extension, skip it: the plugin reads context from the session instead.

6. **Demo.** Run `playdeck.py test`. It shows a few states on the deck and then an approval request: ask the user to press the button the screen marks as Allow (top left).

7. **What's next.** Tell the user, briefly:
   - Start a new Claude Code session: the plugin's hooks only load when a session starts.
   - Approvals appear on the deck; the screen always shows which button to press.
   - PLAY on the home screen sends a prompt to Claude; hold BACK to stop Claude; SKIP starts the Bug Hop game.
   - Hold LIKE to talk: plug the deck into this computer with a USB cable and turn on Claude Code's voice dictation once (`/voice`, needs a claude.ai login). In VS Code the Claude panel must have focus.
   - A project can add its own prompts to the deck in `.claude/playdeck.json`: `{"prompts": ["Run the e2e tests", "..."]}`. Offer to create one for the current project.

End with one sentence on what was set up.
