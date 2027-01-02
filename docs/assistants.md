# Playdeck AI with other coding assistants

Playdeck AI started as a companion for Claude Code. From firmware 1.1.0 it works with other assistants too, all at the same time: their sessions share the deck, and a switcher on the deck chooses whose you see. Setup and controls that aren't about a particular assistant are in the [main guide](playdeck-ai.md).

## What works where

| | Claude Code | Codex | OpenCode | GitHub Copilot | Grok Build (Cursor) | Antigravity |
|---|---|---|---|---|---|---|
| Versions | Terminal, VS Code, desktop | Terminal and desktop app. In the desktop app, sessions show; approving on the deck hasn't been tried yet. The VS Code extension uses the same hooks but hasn't been tried yet | OpenCode 2, terminal. The desktop app hasn't been tried yet | Copilot CLI. VS Code and the desktop app haven't been tried yet | Terminal version (`grok`). The desktop app (formerly Cursor) and the Cursor CLI are built from their documentation and haven't been tried yet | Antigravity CLI. The desktop app uses the same hooks but hasn't been tried yet |
| Status and time in that state | Yes | Yes | Yes | Yes | Yes | Yes |
| Says when it waits for you | Yes | Yes | Yes | Yes | Terminal version only | Yes |
| Approve and deny on the deck | Yes | Yes | Yes | No, the deck shows when it asks ([why](#github-copilot)) | No ([why](#grok-build-cursor)) | No, the deck shows when it asks ([why](#antigravity)) |
| Allow for session | Yes | Yes, for exactly the same command | Yes, for exactly the same request | No | No | No |
| Task list | Yes | With a setting, see below | With a setting, see below | Yes | Terminal version | Yes |
| Context | Yes | Yes | Yes | Yes | Terminal version | CLI |
| Plan limits | Yes | Yes, with a ChatGPT plan (not tried with a real one yet) | No; shows the session's cost | No | No | CLI (not tried with a real plan yet) |
| Send prompts from the deck | Yes | Terminal only | Yes | No | No | No |
| Hold to talk | Yes | No | No | No | Yes, not tried yet | Yes, not tried yet |
| Stop (hold BACK) | Esc | Esc | Esc twice | Ctrl+C | Ctrl+C; in the app Cmd+Shift+Backspace, or Ctrl on Windows and Linux | Esc in the CLI |

Cursor has been called Grok Build since November 2026. On the deck it has that name, and setup accepts both. Antigravity is Google's current assistant; Gemini CLI, the one before it, isn't supported.

New assistants need no new firmware, only an update of the helper on the computer: run the installer below again.

## Connect them

**Each assistant is connected on its own.** Each has its own hooks, in its own settings. Setting up Claude Code doesn't connect Codex, and "already installed" about one says nothing about the others. The pairing is shared, so you only do that once.

The deck needs firmware 1.1.0 or newer, and has to be on. The computer needs Python 3.9 or newer. For the first assistant, plug the deck into the computer by USB; then you don't have to type its code.

### Claude Code

It uses a plugin: see [Set up Claude Code](playdeck-ai.md#2-set-up-claude-code). At the end, `/playdeck:setup` lists other assistants on the computer that aren't connected yet and offers to connect them.

### Codex

Paste this into Codex:

```
Connect my PlayDeck to Codex by running this outside the sandbox (it needs the network and ~/.codex):
  curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh -s -- codex
On Windows, in PowerShell:
  & ([scriptblock]::Create((irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1))) codex
Run it even if PlayDeck is already set up for Claude Code or another assistant: Codex has its own
hooks, which that setup doesn't add. Don't install the Claude Code plugin for this.
If it says NEEDS CODE, ask me for the code on the PlayDeck's screen and run it again with the code
after "codex". It worked when it says "Codex: connected". Then tell me the steps it printed.
```

Then quit and reopen Codex and **let it run the new hooks**: "Trust all and continue" in the terminal, Settings > Hooks in the app. Codex asks this once. Nothing shows on the deck before that.

### GitHub Copilot

Paste this into Copilot CLI:

```
Connect my PlayDeck to GitHub Copilot by running:
  curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh -s -- copilot
On Windows, in PowerShell:
  & ([scriptblock]::Create((irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1))) copilot
Run it even if PlayDeck is already set up for Claude Code or another assistant: Copilot has its own
hooks, which that setup doesn't add. Don't install the Claude Code plugin for this.
If it says NEEDS CODE, ask me for the code on the PlayDeck's screen and run it again with the code
after "copilot". It worked when it says "Copilot: connected". Then tell me the steps it printed.
```

Then start a new Copilot session.

### OpenCode

The same with `opencode` instead of `copilot`. It shows on the deck from your next prompt.

### Grok Build (Cursor)

Paste this into Grok Build or Cursor:

```
Connect my PlayDeck to Grok Build (Cursor) by running:
  curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh -s -- cursor
On Windows, in PowerShell:
  & ([scriptblock]::Create((irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1))) cursor
Run it even if PlayDeck is already set up for Claude Code or another assistant: Grok Build has its own
hooks, which that setup doesn't add. Don't install the Claude Code plugin for this.
If it says NEEDS CODE, ask me for the code on the PlayDeck's screen and run it again with the code
after "cursor". It worked when it says "Grok Build: connected". Then tell me the steps it printed.
```

It connects the desktop app and the terminal version, whichever are on this computer. If you install the other one later, run it again.

### Antigravity

Paste this into Antigravity:

```
Connect my PlayDeck to Antigravity by running:
  curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh -s -- antigravity
On Windows, in PowerShell:
  & ([scriptblock]::Create((irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1))) antigravity
Run it even if PlayDeck is already set up for Claude Code or another assistant: Antigravity has its own
hooks, which that setup doesn't add. Don't install the Claude Code plugin for this.
If it says NEEDS CODE, ask me for the code on the PlayDeck's screen and run it again with the code
after "antigravity". It worked when it says "Antigravity: connected". Then tell me the steps it printed.
```

Then start a new session.

### In a terminal

The commands work without an assistant too, for several at once: `... | sh -s -- codex copilot`. Without a name, it asks about the ones it finds.

They download the helper from the newest Playdeck AI [release](../../../releases), check its checksum, pair if needed and connect the assistants you name. Run them again to update.

### What is connected?

```
sh ~/.claude/playdeck/helper/run.sh agents              # each assistant: connected or not
sh ~/.claude/playdeck/helper/run.sh connect codex       # needs no download; also: connect all
sh ~/.claude/playdeck/helper/run.sh disconnect codex
```

"Connected, but nothing heard from it yet" means the hooks are in place but haven't run: restart the assistant, and in Codex trust the hooks.

On Windows without Git Bash, use `powershell -ExecutionPolicy Bypass -File "$HOME\.claude\playdeck\helper\run.ps1"` instead of `sh ~/.claude/playdeck/helper/run.sh`.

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

## Grok Build (Cursor)

These are two programs with settings of their own. For the terminal version, connecting adds the file `~/.grok/hooks/playdeck.json`. For the desktop app and the Cursor CLI, it adds the deck's hooks to `~/.cursor/hooks.json`; your own hooks stay, and the file from before is kept as `hooks.json.before-playdeck`. New sessions show from their first prompt.

- **You approve in Grok Build, not on the deck.** Its hooks can only forbid something, not allow it.
- **The desktop app doesn't tell hooks that it's waiting for you.** The deck goes on showing the current step. In the terminal version it shows "Needs you".
- **The desktop app and the Cursor CLI haven't been tried yet.** This part follows their documentation. If something is off, please [open an issue](../../../issues).
- **After an interrupt** in the terminal version, the deck shows it within a few seconds.

## Antigravity

Connecting adds a group called `playdeck` to `~/.gemini/config/hooks.json`, which the CLI, the app and the IDE share. For context and limits it also sets a status line in `~/.gemini/antigravity-cli/settings.json` (not on Windows). That one prints nothing, so Antigravity's own line stays as it is. If you already have a status line, yours stays and the deck shows no context or limits. New sessions show from their first prompt.

- **You approve in Antigravity, not on the deck.** A hook could approve, but Antigravity runs it before every step and doesn't say which ones it would ask you about. The deck would have to ask you about all of them.
- **"Needs you" and an interrupt** can take a few seconds to show. No hook tells about them, so the helper looks in Antigravity's own files on your computer. A future version of Antigravity may store them differently; then these two stop working, and the rest goes on.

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

The deck gets what its screen shows: the name of the chat (Claude Code) or of the project folder, the first words of your prompt and of the reply, the current step, commands waiting for approval, tasks, and usage. It never gets your account's name or email address, or the rest of the conversation. Everything stays on your network; see [Security](playdeck-ai.md#security).

## If something doesn't show

- **It says it's already installed, but nothing shows:** that was about another assistant, usually Claude Code's plugin. [Connect this one too](#connect-them).
- **An assistant is in the switcher but has no sessions:** the deck remembers assistants it has seen. Check with `agents` whether it's connected now, and send it a prompt: sessions show from the first one.
- **Nothing from Codex:** its hooks aren't trusted yet. Type `/hooks` in the terminal version, or open Settings > Hooks in the app. On a Mac, also allow the app (for the Codex app, that's ChatGPT) in System Settings > Privacy & Security > Local Network.
- **"This PlayDeck's firmware only knows Claude Code":** [update the firmware](playdeck-ai.md#1-flash-the-firmware).
- **Anything else:** run `sh ~/.claude/playdeck/helper/run.sh status`, and look at `~/.claude/playdeck/error.log`.
