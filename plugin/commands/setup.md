---
description: Set up a PlayDeck with Claude Code, or reconnect one that stopped working
argument-hint: "[codex|copilot|opencode|cursor|antigravity] [<pairing-code>]"
allowed-tools: Bash(sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" *), PowerShell(powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" *)
---

Connect the user's PlayDeck. Setup is one command that finds the deck, pairs, adds the status line and says hello on its screen. Keep messages short and don't explain what the user doesn't need.

Run it with the Bash tool:
`sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" setup $ARGUMENTS`
or, if you only have PowerShell:
`powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" setup $ARGUMENTS`

Then act on its output:

- **`READY`**: go to "When it's ready".
- **`NEEDS CODE`**: ask the user for the 12-character code on the deck's screen (if it's not showing, hold the knob for 3 seconds), then run setup again with `<code>`. Mention that plugging the deck into this computer with a USB cable also works, without a code.
- **`NEEDS ADDRESS AND CODE`**: pass on the hints it printed. If the deck is on and on the same WiFi, ask for the IP address and code on its screen and run setup again with `<ip> <code>`.
- **Not on WiFi yet**: the deck shows a QR code. The user scans it with a phone and chooses the WiFi network this computer uses. Run setup again when they say it's done.
- **Python not found** (exit code 127): the plugin needs Python 3.9 or newer. macOS: `xcode-select --install`. Windows: `winget install Python.Python.3.13`. Linux: the distribution's `python3` package. Offer to run it, then run setup again.
- **Anything else**: tell the user what it said.

- **`ALSO ON THIS COMPUTER, NOT CONNECTED`** (after `READY`): other coding assistants can use the deck too, but each has its own hooks, which this plugin doesn't add. Tell the user which ones aren't connected and ask whether to connect them. If so, run the same command with `connect <names>` instead of `setup`. Pass on what it prints, above all the restart and the one-time trust step in Codex: without those, nothing shows.

If the user asks for one of those assistants, never answer that it's already installed because this plugin is. Run the same command with `agents` to see each one's state.

When it's ready, tell the user in a few lines:

- The deck now shows this session. In other Claude Code sessions that were already open, run `/reload-plugins` or start a new one.
- Approvals appear on the deck; the screen shows which button to press. PLAY sends Claude a prompt, SKIP starts the Bug Hop game.
- Talking (hold LIKE) and stopping Claude (hold BACK) need the USB cable, because the deck acts as a keyboard for those. Talking also needs Claude Code's voice dictation turned on once with `/voice`.
- If setup left an existing status line alone, say that plan usage limits won't show on the deck, and what to change if they want them.

Then offer a practice approval: run the same command with `test` instead of `setup`, after telling them to press the button marked Allow.
