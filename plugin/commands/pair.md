---
description: Pair Claude Code with a PlayDeck (usage - /playdeck:pair [<ip-or-host>] <pairing-code>)
argument-hint: [<ip-or-host>] <pairing-code>
allowed-tools: Bash(python3:*)
---

Pair this computer with a PlayDeck so Claude Code can show its status on the device.

1. Run: `python3 "${CLAUDE_PLUGIN_ROOT}/scripts/playdeck.py" pair $ARGUMENTS`
   If no arguments were given, ask the user for the address and pairing code shown on the PlayDeck's pairing screen (hold the knob for 3 seconds to open it) and run the command with them.
2. If pairing worked, ask whether they also want usage limits and context on the deck. If yes, run `python3 "${CLAUDE_PLUGIN_ROOT}/scripts/playdeck.py" install-statusline` and tell them to restart Claude Code.
3. Report the result in one or two sentences.
