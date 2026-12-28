"""GitHub Copilot: the terminal version, and whatever else reads ~/.copilot/hooks.

Checked with Copilot CLI 1.0.129:
  - Hooks with Claude Code's event names get Claude Code's field names, except Notification.
  - NO APPROVALS FROM THE DECK. Its PermissionRequest hook runs for every tool, also for those
    allowed anyway, and a hook's "allow" beats the user's own --deny-tool rules. So the deck
    only shows that Copilot asks; the Notification hook runs when it really does.
  - Copilot waits for hooks, and a PreToolUse hook that fails blocks the tool. So the command
    only passes its input on to a process in the background, and always succeeds.
  - That way hooks overtake each other. Their timestamps say what came first.
  - SessionStart comes with the first prompt, not when the window opens.
  - No hook tells of an interrupted turn. The session's events.jsonl does, and it has the
    context use. The task list is in session.db next to it.
  - Subagents have the session id of their parent, plus an agent_id.
"""

import datetime
import json
import os
import shutil
import sqlite3
import sys
import time

import deck_agents

ID, NAME, COLOR = "copilot", "Copilot", "D668BA"
KEYS = {"cli": {"talk": "", "stop": "tap ctrl+c"}, "vscode": {"talk": "", "stop": ""}}
IDLE_END_S = 30 * 60
BUSY_END_S = 3 * 3600
EVENTS = ("SessionStart", "SessionEnd", "UserPromptSubmit", "PreToolUse", "PostToolUse", "PostToolUseFailure",
          "PreCompact", "Notification", "ErrorOccurred", "Stop")


def home():
    return os.environ.get("COPILOT_HOME") or os.path.join(os.path.expanduser("~"), ".copilot")


def found():
    return shutil.which("copilot") or (home() if os.path.isdir(home()) else None)


# --- Settings: a hook file of our own ------------------------------------------
def hooks_path():
    return os.path.join(home(), "hooks", "playdeck.json")


def hook_commands(pd):
    sh = os.path.join(pd.STATE_DIR, "run.sh").replace("\\", "/")
    ps = os.path.join(pd.STATE_DIR, "run.ps1").replace("'", "''")
    return {
        "bash": 'd=$(cat); { [ -f "%s" ] && printf "%%s" "$d" | sh "%s" hook --agent copilot; } >/dev/null 2>&1 & exit 0'
                % (sh, sh),
        # The input goes through a file, which the helper deletes
        "powershell": "try { $r = '%s'; if (Test-Path -LiteralPath $r) { $f = [IO.Path]::GetTempFileName(); "
                      "$i = New-Object IO.StreamReader([Console]::OpenStandardInput(), [Text.Encoding]::UTF8); "
                      "[IO.File]::WriteAllText($f, $i.ReadToEnd()); Start-Process powershell -WindowStyle Hidden "
                      "-ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File \"' + $r + '\" hook --agent copilot "
                      "--input \"' + $f + '\"') } } catch {}; exit 0" % ps,
    }


def connected(pd):
    return os.path.exists(hooks_path())


def connect(pd):
    hook = dict({"type": "command"}, **hook_commands(pd))
    hook["timeoutSec"] = 10
    data = {"version": 1, "hooks": {e: [hook] for e in EVENTS}}
    if pd.read_json(hooks_path(), None) == data:
        return "was already connected."
    os.makedirs(os.path.dirname(hooks_path()), exist_ok=True)
    pd.write_json(hooks_path(), data, indent=2)
    return ("connected. New sessions show on the deck from their first prompt. Copilot's approvals are "
            "answered in Copilot; the deck shows when one is waiting.")


def disconnect(pd):
    if not connected(pd):
        return "was not connected."
    os.remove(hooks_path())
    return "disconnected."


# --- The session's folder --------------------------------------------------------
def session_dir(session_id):
    return os.path.join(home(), "session-state", os.path.basename(str(session_id)))


def last_events(folder):
    """The session's own newest events, newest first, reading only the file's end."""
    try:
        with open(os.path.join(folder, "events.jsonl"), "rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 512 * 1024))
            lines = f.read().decode("utf-8", "replace").splitlines()
    except OSError:
        return
    for line in reversed(lines):
        try:
            e = json.loads(line)
        except ValueError:
            continue
        if isinstance(e, dict) and isinstance(e.get("data"), dict) and not e.get("agentId"):
            yield e


def todos(folder):
    path = os.path.join(folder, "session.db")
    if not os.path.exists(path):
        return []
    try:
        db = sqlite3.connect("file:%s?mode=ro" % path.replace("\\", "/").replace("%", "%25").replace("?", "%3f")
                             .replace("#", "%23"), uri=True, timeout=1)
        try:
            return [{"content": title, "status": status}
                    for title, status in db.execute("SELECT title, status FROM todos ORDER BY rowid LIMIT 100")]
        finally:
            db.close()
    except sqlite3.Error:  # no such table yet, or busy
        return []


# --- For the listener --------------------------------------------------------------
def alive(pd, live):
    if live.get("pid") and sys.platform != "win32":  # there, signal 0 is Ctrl+C
        try:
            os.kill(live["pid"], 0)
        except ProcessLookupError:
            return False
        except OSError:
            pass
        return True
    return time.time() - live["seen"] < (BUSY_END_S if live.get("busy") else IDLE_END_S)


def watch(pd, live):
    """An interrupted turn calls no hook."""
    for e in last_events(session_dir(live["id"])):
        if e.get("type") == "abort":
            save(pd, live, busy=False)
            pd.event(dict(live["base"], ts=pd.now_ms()), "idle", "Interrupted")
            return
        if e.get("type") == "user.message":
            return


def deliver(pd, live, text):
    return False  # nothing in Copilot takes a prompt from outside


# --- Hooks -------------------------------------------------------------------
def timestamp(value):
    """Milliseconds, from either of the two forms it sends."""
    if isinstance(value, (int, float)):
        return int(value)
    try:
        return int(datetime.datetime.strptime(value, "%Y-%m-%dT%H:%M:%S.%fZ")
                   .replace(tzinfo=datetime.timezone.utc).timestamp() * 1000)
    except (TypeError, ValueError):
        return None


def save(pd, live, **changes):
    pd.write_json(deck_agents.live_path(pd, live["base"]["sid"]),
                  {k: v for k, v in dict(live, **changes).items() if k != "seen"})


def session(pd, data):
    this = sys.modules[__name__]
    live = pd.read_json(deck_agents.live_path(pd, deck_agents.deck_sid(this, data["session_id"])), None)
    name = data.get("hook_event_name")
    busy = {"UserPromptSubmit": True, "Stop": False}.get(name)
    if isinstance(live, dict) and isinstance(live.get("base"), dict):
        if busy is not None and not data.get("agent_id"):
            save(pd, live, busy=busy)  # the file's age says when the session was last used
        return live
    pid = os.environ.get("COPILOT_LOADER_PID", "")
    live = {"agent": ID, "id": data["session_id"], "pid": int(pid) if pid.isdigit() else None,
            "busy": name not in ("Stop", "SessionEnd"),
            "base": deck_agents.base_fields(pd, this, data["session_id"], data.get("cwd"),
                                            ui="cli" if os.environ.get("COPILOT_CLI") else "vscode", send=False)}
    if name != "SessionEnd":
        save(pd, live)
    return live


def translate(data):
    """The same step in Claude Code's words; None for one the deck has no use for."""
    name, tool, inp = data.get("hook_event_name"), data.get("tool_name", ""), data.get("tool_input")
    if data.get("agent_id") and name in ("UserPromptSubmit", "Stop", "SessionStart", "SessionEnd"):
        return None  # a subagent's; the session goes on
    out = {k: data.get(k) for k in ("hook_event_name", "session_id", "cwd", "agent_id", "prompt", "tool_name")
           if data.get(k)}
    inp = dict(inp) if isinstance(inp, dict) else {}
    if tool == "sql":
        out["tool_name"], inp = ("TaskList", {}) if "todos" in str(inp.get("query")) else ("Database", {})
    elif tool == "Bash":
        inp = {"command": str(inp.get("command", ""))}
    out["tool_input"] = inp
    if name == "Notification":
        kind = data.get("notification_type")
        if kind == "permission_prompt":
            out["message"] = data.get("message") or "Approval waiting in Copilot"
        elif kind == "elicitation_dialog":
            out["message"] = "Question waiting in Copilot"
        else:
            return None  # it's done, a command ended, ...
    if name == "ErrorOccurred":
        out["hook_event_name"] = "StopFailure"
        error = data.get("error")
        out["error"] = error.get("message") if isinstance(error, dict) else error
        try:  # often the provider's JSON, as text
            out["error"] = json.loads(out["error"])["message"]
        except (KeyError, TypeError, ValueError):
            pass
    return out


def handle_hook(pd, data):
    pd.debug_dump("copilot-%s" % data.get("hook_event_name"), data)
    data = dict(data, session_id=data.get("session_id") or data.get("sessionId"))
    step = translate(data)
    if not step or not data["session_id"] or not pd.load_config():
        return
    live = session(pd, data)
    base = dict(live["base"], ts=timestamp(data.get("timestamp")) or pd.now_ms())
    if step["hook_event_name"] == "PostToolUse" and data.get("tool_name") == "sql" and step["tool_name"] == "TaskList":
        items = todos(session_dir(data["session_id"]))
        if items and not data.get("agent_id"):
            pd.update_tasks(base["sid"], base, "TodoWrite", {"todos": items}, None)
    ended = step["hook_event_name"] == "SessionEnd"
    if ended:
        deck_agents.forget(pd, base["sid"])  # first, or the listener would show it again
    pd.handle_event(step, base, sys.modules[__name__])
    if not ended:
        deck_agents.start_listener(pd)


def push_usage(pd, data, base):
    if data.get("agent_id"):
        return  # a subagent has a context of its own
    marker = os.path.join(pd.STATE_DIR, "ctx-%s" % base["sid"])
    if time.time() - pd.mtime(marker) < pd.CTX_EVERY_S:
        return
    pd.touch(marker)
    for e in last_events(session_dir(data.get("session_id"))):
        usage = e["data"].get("usage")
        if e.get("type") != "session.usage_record" or not isinstance(usage, dict):
            continue
        payload = dict(base, model=pd.one_line(usage.get("modelDisplayName") or usage.get("model"), 22))
        window = usage.get("maxPromptTokens")
        if window:
            payload["ctx"] = pd.pct_of((usage.get("inputTokens") or 0) * 100.0 / window)
        pd.send("/api/status", payload)
        return
