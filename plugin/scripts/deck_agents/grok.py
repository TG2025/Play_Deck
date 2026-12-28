"""Grok Build: the terminal version, and the desktop app and CLI that were called Cursor until
November 2026. They are two programs with hooks of their own, so there are two settings files.

Terminal version (~/.grok/hooks), checked with 1.0.121:
  - Hooks and their fields are like Claude Code's.
  - NO APPROVALS FROM THE DECK. A hook can only deny; after "allow", Grok asks anyway.
  - SessionStart and the first UserPromptSubmit come in any order. After SessionEnd comes
    another Stop, with the reason "shutdown".
  - No hook tells of an interrupted turn. The session's events.jsonl does, and also when a
    question about a permission was answered. signals.json next to it has the context use.
  - Subagents have a session id of their own and nothing that names their parent, but the
    same process.

Desktop app and Cursor CLI (~/.cursor/hooks.json), from their documentation and code; they
don't run without an account:
  - Other event names, and conversation_id instead of session_id.
  - Output that isn't valid JSON blocks the tool; no output is fine.
  - Nothing tells that the app waits for the user.
  - Every hook has the user's email address: only the fields in desktop() go further.
"""

import datetime
import json
import os
import re
import shutil
import sys
import time

import deck_agents

ID, NAME, COLOR = "grok", "Grok Build", "C8C8CE"
CMD = "cmd" if sys.platform == "darwin" else "ctrl"
KEYS = {"cli": {"talk": "hold f8", "stop": "tap ctrl+c"},
        "vscode": {"talk": "tap %s+shift+space" % CMD, "stop": "tap %s+shift+backspace" % CMD}}
FIRST_STEPS = "New sessions show on the deck from their first prompt. You approve in Grok Build itself."

TERMINAL_EVENTS = ("SessionStart", "SessionEnd", "UserPromptSubmit", "PreToolUse", "PostToolUse", "PostToolUseFailure",
                   "PermissionDenied", "PreCompact", "Notification", "SubagentStop", "Stop", "StopFailure")
DESKTOP_EVENTS = {"beforeSubmitPrompt": "UserPromptSubmit", "preToolUse": "PreToolUse", "postToolUse": "PostToolUse",
                  "postToolUseFailure": "PostToolUseFailure", "preCompact": "PreCompact", "stop": "Stop",
                  "sessionEnd": "SessionEnd"}
TOOLS = {"run_terminal_command": "Bash", "Shell": "Bash", "search_replace": "Edit", "StrReplace": "Edit",
         "write": "Write", "read_file": "Read", "grep": "Grep", "web_search": "WebSearch", "web_fetch": "WebFetch",
         "spawn_subagent": "Agent", "todo_write": "TaskList", "TodoWrite": "TaskList"}


# --- Settings ----------------------------------------------------------------
def terminal_home():
    return os.environ.get("GROK_HOME") or os.path.join(os.path.expanduser("~"), ".grok")


def desktop_home():
    return os.path.join(os.path.expanduser("~"), ".cursor")


def terminal_hooks():
    return os.path.join(terminal_home(), "hooks", "playdeck.json")


def desktop_hooks():
    return os.path.join(desktop_home(), "hooks.json")


def find_terminal():
    return shutil.which("grok") or (terminal_home() if os.path.isdir(terminal_home()) else None)


def find_desktop():
    for app in ("/Applications/Grok Build.app", "/Applications/Cursor.app"):
        if sys.platform == "darwin" and os.path.isdir(app):
            return app
    return shutil.which("cursor-agent") or (desktop_home() if os.path.isdir(desktop_home()) else None)


def found():
    return find_terminal() or find_desktop()


def desktop_groups(pd):
    data = pd.read_json(desktop_hooks(), {})
    events = data.get("hooks") if isinstance(data, dict) else None
    return [v for v in events.values() if isinstance(v, list)] if isinstance(events, dict) else []


def desktop_connected(pd):
    return any(deck_agents.is_ours(sys.modules[__name__], h) for hooks in desktop_groups(pd) for h in hooks)


def connected(pd):
    return os.path.exists(terminal_hooks()) or desktop_connected(pd)


def connect_terminal(pd, command):
    group = {"hooks": [{"type": "command", "command": command, "timeout": 10}]}
    data = {"hooks": {e: [group] for e in TERMINAL_EVENTS}}
    if pd.read_json(terminal_hooks(), None) == data:
        return False
    os.makedirs(os.path.dirname(terminal_hooks()), exist_ok=True)
    pd.write_json(terminal_hooks(), data, indent=2)
    return True


def connect_desktop(pd, command):
    this = sys.modules[__name__]

    def change(data):
        data.setdefault("version", 1)
        events = data.setdefault("hooks", {})
        for event in DESKTOP_EVENTS:
            if not isinstance(events, dict) or not isinstance(events.setdefault(event, []), list):
                raise deck_agents.CantConnect("%s has an unexpected format, so it was left alone." % desktop_hooks())
            others = [h for h in events[event] if not deck_agents.is_ours(this, h)]
            events[event] = others + [{"command": command, "timeout": 10}]

    return deck_agents.edit_json(pd, desktop_hooks(), change)


def connect(pd):
    command = deck_agents.background_command(pd, sys.modules[__name__])
    terminal, desktop = find_terminal(), find_desktop()
    changed = names = ()
    if desktop or not terminal:  # first: it can refuse
        names += ("the desktop app (Cursor)",)
        changed += (connect_desktop(pd, command),)
    if terminal or not desktop:
        names += ("the terminal version",)
        changed += (connect_terminal(pd, command),)
    return "connected (%s)." % " and ".join(names) if any(changed) else "was already connected."


def disconnect(pd):
    this = sys.modules[__name__]

    def change(data):
        events = data["hooks"]
        for event in [e for e in events if isinstance(events[e], list)]:
            events[event] = [h for h in events[event] if not deck_agents.is_ours(this, h)]
            if not events[event]:
                del events[event]

    if not connected(pd):
        return "was not connected."
    if desktop_connected(pd):
        deck_agents.edit_json(pd, desktop_hooks(), change)
    pd.remove(terminal_hooks())
    return "disconnected."


# --- The terminal version's session folder -------------------------------------
def milliseconds(value):
    try:
        return int(datetime.datetime.fromisoformat(value.replace("Z", "+00:00")).timestamp() * 1000)
    except (AttributeError, ValueError):
        return None


def last_events(folder):
    """(what happened, when), newest first, reading only the file's end."""
    try:
        with open(os.path.join(folder, "events.jsonl"), "rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 256 * 1024))
            lines = f.read().decode("utf-8", "replace").splitlines()
    except OSError:
        return
    for line in reversed(lines):
        try:
            e = json.loads(line)
        except ValueError:
            continue
        if isinstance(e, dict):
            yield e, milliseconds(e.get("ts")) or 0


# --- For the listener --------------------------------------------------------------
def alive(pd, live):
    return deck_agents.is_alive(live)


def watch(pd, live):
    """An interrupted turn and an answered question call no hook."""
    if not live.get("folder"):
        return
    for e, at in last_events(live["folder"]):
        if at <= live["at"]:
            return
        if e.get("type") == "turn_ended" and live["turn"]:
            if e.get("outcome") == "cancelled":
                deck_agents.notice(pd, live, "idle", "Interrupted", turn=False, busy=False, waiting="")
            return
        if e.get("type") == "permission_resolved" and live["waiting"]:
            deck_agents.notice(pd, live, "tool", live["doing"] or "Working...", waiting="")
            return


def deliver(pd, live, text):
    return False  # an open session takes no prompt from outside


# --- Hooks -------------------------------------------------------------------
def tool_call(name, inp):
    """In Claude Code's words."""
    inp = inp if isinstance(inp, dict) else {}
    kind = TOOLS.get(name, name)
    if kind == "Bash":
        return kind, {"command": str(inp.get("command", ""))}
    if name.startswith("MCP:"):
        return "mcp__MCP__" + name[4:], {}
    keep = {"pattern": ("pattern",), "query": ("query", "search_term"), "url": ("url",),
            "description": ("description",), "file_path": ("file_path", "path", "target_file")}
    out = {}
    for key, names in keep.items():
        value = next((inp[n] for n in names if isinstance(inp.get(n), str)), None)
        if value:
            out[key] = value
    if kind == name and name.islower():
        kind = name.replace("_", " ").capitalize()  # "list_dir"
    return kind, out


def terminal(pd, data, pid):
    """The step, or None for one the deck has no use for."""
    name, session = data.get("hook_event_name"), data.get("session_id") or data.get("sessionId")
    out = {"hook_event_name": name, "session_id": session}
    if name == "Stop" and data.get("reason") == "shutdown":
        return None
    if data.get("subagentType"):
        if name in ("SessionStart", "SessionEnd", "UserPromptSubmit", "Stop", "StopFailure"):
            return None
        same = [s for s in deck_agents.live_sessions(pd).values() if s["agent"] == ID and pid and s.get("pid") == pid]
        if not same:
            return None
        out.update(session_id=max(same, key=lambda s: s["seen"])["id"], agent_id=session)
    if name == "PermissionDenied":
        out["hook_event_name"] = "PostToolUseFailure"
    if data.get("tool_name"):
        out["tool_name"], out["tool_input"] = tool_call(data["tool_name"], data.get("tool_input"))
    if name == "UserPromptSubmit":
        out["prompt"] = str(data.get("prompt") or "")
        if out["prompt"].startswith("<system-reminder>"):
            out["prompt"] = "A subagent finished"
    elif name == "Stop":
        out["last_assistant_message"] = data.get("last_assistant_message")
    elif name == "StopFailure":
        out["error"] = data["error"] if isinstance(data.get("error"), str) else None
    elif name == "Notification":
        kind = {"permission_prompt": "Approval", "elicitation_dialog": "Question"}.get(data.get("notification_type"))
        if not kind:
            return None
        out["message"] = kind + " waiting in Grok Build"
    return out


def desktop(data):
    name = DESKTOP_EVENTS[data["hook_event_name"]]
    out = {"hook_event_name": name, "session_id": data.get("conversation_id") or data.get("session_id")}
    if data.get("is_background_agent"):
        return None  # runs in the cloud
    if data.get("tool_name"):
        out["tool_name"], out["tool_input"] = tool_call(data["tool_name"], data.get("tool_input"))
    if name == "UserPromptSubmit":
        out["prompt"] = str(data.get("prompt") or "")
    elif name == "Stop" and data.get("status") in ("aborted", "error"):
        out["hook_event_name"] = {"aborted": "Interrupt", "error": "StopFailure"}[data["status"]]
    return out


def update_tasks(pd, base, inp):
    todos = inp.get("todos") if isinstance(inp, dict) else None
    if not isinstance(todos, list):
        return
    path = pd.tasks_path(base["sid"])
    tasks = {t["id"]: t for t in pd.read_json(path, [])} if inp.get("merge") else {}
    for i, todo in enumerate(t for t in todos if isinstance(t, dict)):
        key = str(todo.get("id") or i)
        task = tasks.setdefault(key, {"id": key, "text": "", "s": "p"})
        task["text"] = todo.get("content") or task["text"]
        if todo.get("status"):
            task["s"] = pd.STATUS_CODE.get(todo["status"], "p")
        if todo.get("status") == "cancelled":
            del tasks[key]
    pd.write_json(path, list(tasks.values()))
    pd.push_tasks(base["sid"], list(tasks.values()), base)


def handle_hook(pd, data):
    pd.debug_dump("grok-%s" % data.get("hook_event_name"), data)
    if not pd.load_config():
        return
    more, pid, cwd, ui = {}, None, data.get("cwd"), "cli"
    if data.get("hook_event_name") in DESKTOP_EVENTS:
        step = desktop(data)
        roots = data.get("workspace_roots")
        cwd = roots[0] if isinstance(roots, list) and roots else cwd
        if re.match(r"20\d\d\.", str(data.get("cursor_version"))):  # the CLI's versions are dates
            pid = deck_agents.parent_pid()
        else:
            ui = "vscode"
    else:
        pid = deck_agents.parent_pid()
        step = terminal(pd, data, pid)
        if data.get("transcript_path") and not data.get("subagentType"):
            more["folder"] = os.path.dirname(data["transcript_path"])
    if not step or not step["session_id"]:
        return
    at = milliseconds(data.get("timestamp")) or data.get("received") or pd.now_ms()
    step.update(cwd=cwd or "", transcript_path=data.get("transcript_path"),
                model=data.get("model_id") or data.get("model"), used=data.get("context_usage_percent"))
    deck_agents.follow(pd, sys.modules[__name__], step, at, cwd, ui, pid, **more)
    live = pd.read_json(deck_agents.live_path(pd, deck_agents.deck_sid(sys.modules[__name__], step["session_id"])), None)
    if not live or step.get("agent_id"):
        return
    if step["hook_event_name"] == "PostToolUse" and step.get("tool_name") == "TaskList":
        update_tasks(pd, dict(live["base"], ts=at), data.get("tool_input"))
    elif step["used"] is not None:
        push_usage(pd, step, live["base"])


def push_usage(pd, data, base):
    if data.get("agent_id"):
        return  # a subagent has a context of its own
    marker = os.path.join(pd.STATE_DIR, "ctx-%s" % base["sid"])
    if time.time() - pd.mtime(marker) < pd.CTX_EVERY_S and data.get("used") is None:
        return
    pd.touch(marker)
    signals = {}
    if base["ui"] == "cli" and data.get("transcript_path"):
        signals = pd.read_json(os.path.join(os.path.dirname(data["transcript_path"]), "signals.json"), {})
    model = signals.get("primaryModelId") or data.get("model")
    used = pd.pct_of(signals.get("contextWindowUsage") if signals else data.get("used"))
    payload = dict(base)
    if model and model not in ("unknown", "default"):
        payload["model"] = pd.one_line(str(model), 22)
    if used is not None:
        payload["ctx"] = used
    if len(payload) > len(base):
        pd.send("/api/status", payload)
