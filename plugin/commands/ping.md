---
description: Say hello on the PlayDeck to check that it's connected
allowed-tools: Bash(sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" *), PowerShell(powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" *)
---

Run it with the Bash tool:
`sh "${CLAUDE_PLUGIN_ROOT}/scripts/run.sh" ping`
or, if you only have PowerShell:
`powershell -NoProfile -ExecutionPolicy Bypass -File "${CLAUDE_PLUGIN_ROOT}/scripts/run.ps1" ping`

Tell the user the result in one or two sentences. If the deck didn't answer or rejected the code, offer to run /playdeck:setup.
