# Playdeck AI with other coding assistants

Playdeck AI started as a companion for Claude Code. From firmware 1.1.0 it works with other assistants too, all at the same time: their sessions share the deck, and a switcher on the deck chooses whose you see. Setup and controls that aren't about a particular assistant are in the [main guide](playdeck-ai.md).

## What works where

| | Claude Code | Codex | OpenCode | GitHub Copilot |
|---|---|---|---|---|
| Versions | Terminal, VS Code, desktop | Terminal. The desktop app and VS Code extension use the same hooks but haven't been tried yet | OpenCode 2, terminal. The desktop app hasn't been tried yet | Copilot CLI. VS Code and the desktop app haven't been tried yet |
| Status and time in that state | Yes | Yes | Yes | Yes |
| Approve and deny on the deck | Yes | Yes | Yes | No, the deck shows when it asks ([why](#github-copilot)) |
| Allow for session | Yes | Yes, for exactly the same command | Yes, for exactly the same request | No |
| Task list | Yes | With a setting, see below | With a setting, see below | Yes |
| Context | Yes | Yes | Yes | Yes |
| Plan limits | Yes | Yes, with a ChatGPT plan (not tried with a real one yet) | No; shows the session's cost | No |
| Send prompts from the deck | Yes | Yes | Yes | No |
| Hold to talk | Yes | No | No | No |
| Stop (hold BACK) | Esc | Esc | Esc twice | Ctrl+C |

Grok Build (Cursor's assistant), Antigravity and Gemini CLI are planned. The deck already knows their names and colours, so they will only need an update of the helper on the computer.

## Connect them

The deck needs firmware 1.1.0 or newer, and has to be on.

**With Claude Code:** run `/playdeck:setup`. When it finds other assistants on the computer, it offers to connect them.

**Without Claude Code:** plug the deck into the computer by USB (then you don't have to type its code) and run this in a terminal. It needs Python 3.9 or newer.

```
curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh        # macOS, Linux
irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1 | iex             # Windows PowerShell
```

It downloads the helper from the newest Playdeck AI [release](../../../releases), checks its checksum, pairs and asks which assistants to connect. Run it again to update.

**Later**, to see or change what's connected:

```
sh ~/.claude/playdeck/run.sh agents                  # what's on this computer, and what's connected
sh ~/.claude/playdeck/run.sh connect codex opencode  # or: connect all
sh ~/.claude/playdeck/run.sh disconnect codex
```

On Windows without Git Bash, use `powershell -ExecutionPolicy Bypass -File "$HOME\.claude\playdeck\run.ps1"` instead of `sh ~/.claude/playdeck/run.sh`.

The helper and the pairing live in `~/.claude/playdeck` for every assistant, whether or not you use Claude Code.

## On the deck

- **Press BACK** on the home or clock screen to open the switcher. Turn the knob to choose an assistant, or "All", and press it. The deck remembers the choice. (Holding BACK for a second is still Stop.)
- **Turning the knob** on the home screen goes through the sessions of the chosen assistant, or everyone's under "All".
- **Approvals come up from every assistant that allows it**, whichever you chose. The screen says who is asking.
- When another assistant waits for you, the home screen says so, for example "Codex waits".
- Each assistant has its own colour, plan limits and Stop key.

## Codex

Connecting adds the deck's hooks to `~/.codex/hooks.json`. Your own hooks stay, and the file from before is kept as `hooks.json.before-playdeck`.

- **Codex asks once whether to trust the hooks.** Restart Codex and choose "Trust all and continue". Nothing shows on the deck until then.
- **Approvals:** while the deck waits, Codex doesn't show its own question. After 20 seconds without a button, or when you press "On computer", it asks as usual.
- **Task list:** Codex leaves its plan tool off unless you add this to `~/.codex/config.toml`:

  ```toml
  [tools.update_plan]
  enabled = true
  ```

- **Closing the window** takes the session off the deck within about 15 seconds.

## OpenCode

Connecting adds one small file, `~/.config/opencode/plugins/playdeck.js`, which loads the helper. It works from your next prompt, usually without a restart. OpenCode 1 isn't supported.

- **Approvals** show in OpenCode and on the deck at the same time. The first answer counts.
- **Task list:** needs `"experimental": {"todo": true}` in OpenCode's settings.
- **Cost** shows only for models that cost something.

## GitHub Copilot

Connecting adds one file, `~/.copilot/hooks/playdeck.json`. New sessions show from their first prompt.

- **You approve in Copilot, not on the deck.** The deck shows "Needs you" with the command. Copilot does let a hook approve, but that approval also overrides your own `--deny-tool` rules (checked with Copilot CLI 1.0.129), and the hook runs for every tool, even those you already allowed. A button on the deck shouldn't be able to run something you've forbidden.
- **Sending prompts** isn't possible: Copilot has no way to take one from outside.
- **After an interrupt**, the deck shows it within a few seconds.

## Settings

In `~/.claude/playdeck/config.json`, per assistant:

```json
"agents": {
  "codex": {
    "permission_timeout": 40,
    "keys": {"cli": {"talk": "tap ctrl+alt+d", "stop": "tap esc"}}
  }
}
```

- `permission_timeout`: how many seconds an approval waits on the deck.
- `keys`: what the deck presses as a USB keyboard for Talk and Stop, in the terminal (`cli`) and in an app or editor (`vscode`). It's `tap` or `hold` and a key with its modifiers; `x2` presses it twice, as in `tap esc x2`. Use it to give an assistant without a Talk key the shortcut of a dictation app.

## Privacy

The deck gets what its screen shows: the project folder's name, the first words of your prompt and of the reply, the current step, commands waiting for approval, tasks, and usage. It never gets your account's name or email address, or the rest of the conversation. Everything stays on your network; see [Security](playdeck-ai.md#security).

## If something doesn't show

- **Nothing from Codex:** its hooks aren't trusted yet. Type `/hooks` in Codex to see them.
- **"This PlayDeck's firmware only knows Claude Code":** [update the firmware](playdeck-ai.md#1-flash-the-firmware).
- **Anything else:** run `sh ~/.claude/playdeck/run.sh status`, and look at `~/.claude/playdeck/error.log`.
