---
description: Pair with a PlayDeck using the code on its screen (usage - /playdeck:pair [<ip-or-host>] <pairing-code>)
argument-hint: "[<ip-or-host>] <pairing-code>"
allowed-tools: Bash(sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" *), PowerShell(powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" *)
---

Pair this computer with a PlayDeck. If no arguments were given, ask the user for the code on the deck's screen (if it's not showing, hold the knob for 3 seconds).

Run it with the Bash tool:
`sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" pair $ARGUMENTS`
or, if you only have PowerShell:
`powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" pair $ARGUMENTS`

Report the result in one or two sentences. If this computer was never set up before, suggest `/playdeck:setup`, which also adds usage limits.
