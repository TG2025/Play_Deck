"""Google Antigravity: the CLI (agy) and the desktop app. Both read ~/.gemini/config/hooks.json.

Checked with the CLI 1.6.4; the app doesn't run without an account:
  - Names of its own for events, fields and tools. Subagents have a conversationId of their
    own, and their parent's as rootConversationId.
  - NO APPROVALS FROM THE DECK. PreToolUse can approve, but runs for every tool, and nothing
    in it says whether Antigravity would ask. Usually it wouldn't.
  - No hook tells that it waits for the user, that a turn was interrupted, or that a session
    ended. Its databases next to the transcript do, for the first two.
  - Hooks have no context use or limits. The CLI's status line has, plus the user's email
    address: only the fields in status() go further.
"""

import os
import re
import shutil
import sqlite3
import sys
import time

import deck_agents

ID, NAME, COLOR = "antigravity", "Antigravity", "40C4D0"
KEYS = {"cli": {"talk": "tap f5", "stop": "tap esc"}, "vscode": {"talk": "tap ctrl+m", "stop": ""}}
FIRST_STEPS = "New sessions show on the deck from their first prompt. You approve in Antigravity itself."
GROUP = "playdeck"  # our own entry in hooks.json
TOOL_EVENTS, OTHER_EVENTS = ("PreToolUse", "PostToolUse"), ("SessionStart", "PreInvocation", "Stop")
STEP_WAITING = 9  # in the table "steps"
# The status line runs several times a second. It's needed at the end of a turn and for questions.
STATUS_MATTERS = """grep -qE '"agent_state": ?"idle"|"tool_confirmation_pending": ?true' "$f\""""


# --- Settings ----------------------------------------------------------------
def home():
    return os.path.join(os.path.expanduser("~"), ".gemini")


def hooks_path():
    return os.path.join(home(), "config", "hooks.json")


def cli_settings():
    return os.path.join(home(), "antigravity-cli", "settings.json")


def find_cli():
    return shutil.which("agy") or (os.path.dirname(cli_settings()) if os.path.isdir(os.path.dirname(cli_settings()))
                                   else None)


def found():
    """~/.gemini alone could be from Gemini CLI."""
    if sys.platform == "darwin" and os.path.isdir("/Applications/Antigravity.app"):
        return "/Applications/Antigravity.app"
    folders = [os.path.join(home(), f) for f in ("antigravity", "antigravity-ide")]
    return find_cli() or next((f for f in folders if os.path.isdir(f)), None)


def connected(pd):
    data = pd.read_json(hooks_path(), {})
    return isinstance(data, dict) and isinstance(data.get(GROUP), dict)


def connect(pd):
    this = sys.modules[__name__]
    hook = {"type": "command", "command": deck_agents.background_command(pd, this), "timeout": 10}
    group = {e: [{"matcher": "*", "hooks": [hook]}] for e in TOOL_EVENTS}
    group.update({e: [hook] for e in OTHER_EVENTS})
    changed = deck_agents.edit_json(pd, hooks_path(), lambda data: data.update({GROUP: group}))
    if find_cli() and sys.platform != "win32":  # there, every run would hold it up
        line = {"type": "command", "command": deck_agents.background_command(pd, this, STATUS_MATTERS),
                "stack_with_default": True}  # it prints nothing, so the built-in line stays as it is

        def change(data):
            if not data.get("statusLine") or deck_agents.is_ours(this, data["statusLine"]):
                data["statusLine"] = line
        try:
            changed = deck_agents.edit_json(pd, cli_settings(), change) or changed
        except deck_agents.CantConnect as e:
            return "connected, but without context and limits. %s" % e
        if not deck_agents.is_ours(this, pd.read_json(cli_settings(), {}).get("statusLine")):
            return "connected. Your own status line stays, so the deck won't show context and limits."
    return "connected." if changed else "was already connected."


def disconnect(pd):
    this = sys.modules[__name__]

    def change(data):
        if deck_agents.is_ours(this, data.get("statusLine")):
            del data["statusLine"]

    was = connected(pd)
    if was:
        deck_agents.edit_json(pd, hooks_path(), lambda data: data.pop(GROUP))
    if os.path.exists(cli_settings()):
        deck_agents.edit_json(pd, cli_settings(), change)
    return "disconnected." if was else "was not connected."


# --- Its databases -------------------------------------------------------------
def rows(path, query, *values):
    """[{column: value}], or None if it can't be read: closed, busy, or another version."""
    if not os.path.exists(path):
        return None
    try:
        db = sqlite3.connect("file:%s?mode=ro" % path.replace("\\", "/").replace("%", "%25").replace("?", "%3f")
                             .replace("#", "%23"), uri=True, timeout=1)
        try:
            found_rows = db.execute(query, values)
            names = [c[0] for c in found_rows.description]
            return [dict(zip(names, r)) for r in found_rows.fetchall()]
        finally:
            db.close()
    except sqlite3.Error:
        return None


def look(live):
    """(waits for the user, is running), for a conversation and its subagents; None if unknown."""
    folder = live.get("folder") or ""
    found_rows = rows(os.path.join(folder, "conversation_summaries.db"),
                      "SELECT * FROM conversation_summaries WHERE conversation_id = ? OR parent_conversation_id = ?",
                      live["id"], live["id"])
    main = [r for r in found_rows or [] if r["conversation_id"] == live["id"]]
    if not main or not main[0].get("status"):
        return None
    waiting = any(r.get("has_waiting_steps") or rows(
        os.path.join(folder, "conversations", os.path.basename(r["conversation_id"]) + ".db"),
        "SELECT idx FROM steps WHERE status = ? LIMIT 1", STEP_WAITING) for r in found_rows)
    return waiting, any(not str(r.get("status")).endswith("_IDLE") for r in (main if live["turn"] else found_rows))


# --- For the listener --------------------------------------------------------------
def alive(pd, live):
    return deck_agents.is_alive(live)


def watch(pd, live):
    seen = look(live)
    if not seen:
        return
    waiting, running = seen
    if waiting:
        if not live["waiting"]:
            deck_agents.notice(pd, live, "waiting", "Waiting for you in Antigravity", waiting="watch")
    elif live["waiting"] == "watch" and running:
        deck_agents.notice(pd, live, "tool", live["doing"] or "Working...", waiting="")
    elif not running:
        if live.get("quiet") != live["at"]:  # its Stop hook may be on the way: look again first
            deck_agents.notice(pd, live, None, "", quiet=live["at"])
        elif live["turn"]:
            deck_agents.notice(pd, live, "idle", "Interrupted", turn=False, busy=False, waiting="")
        else:
            deck_agents.notice(pd, live, "done", "Finished - your turn", busy=False, waiting="")


def deliver(pd, live, text):
    return False  # an open session takes no prompt from outside


# --- Hooks -------------------------------------------------------------------
def tool_call(name, args):
    """In Claude Code's words."""
    args = args if isinstance(args, dict) else {}

    def arg(key):
        return args[key] if isinstance(args.get(key), str) else ""
    if name == "run_command":
        return "Bash", {"command": arg("CommandLine"), "description": arg("toolSummary")}
    if name in ("read_file", "write_file", "edit_file"):
        return {"r": "Read", "w": "Write", "e": "Edit"}[name[0]], {"file_path": arg("Path")}
    if name == "search_web":
        return "WebSearch", {"query": arg("query")}
    if name == "update_steps":
        return "TaskList", {}
    if name == "invoke_subagent":
        agents = args.get("Subagents")
        first = agents[0] if isinstance(agents, list) and agents and isinstance(agents[0], dict) else args
        return "Agent", {"description": str(first.get("Role") or "")}
    if name == "call_mcp_tool":
        return "mcp__%s__%s" % (arg("ServerName"), arg("ToolName")), {}
    return str(name).replace("_", " ").capitalize(), {}


def translate(data):
    """The step in Claude Code's words; None for one the deck has no use for."""
    name, me = data.get("hookEventName"), data.get("conversationId")
    main = data.get("rootConversationId") or me
    out = {"hook_event_name": name, "session_id": main, "cwd": data.get("cwd") or ""}
    if me != main:
        out["agent_id"] = me
        if name == "Stop" and data.get("fullyIdle") is not False:
            return dict(out, hook_event_name="SubagentStop")
        if name not in TOOL_EVENTS:
            return None
    call = data.get("toolCall")
    if name in TOOL_EVENTS and isinstance(call, dict):
        if name == "PreToolUse" and call.get("name") == "ask_question":
            return dict(out, hook_event_name="Notification", message="Question waiting in Antigravity")
        out["tool_name"], out["tool_input"] = tool_call(call.get("name"), call.get("args"))
        if name == "PostToolUse" and data.get("error"):
            out["hook_event_name"] = "PostToolUseFailure"
    elif name == "PreInvocation":  # before every request to the model; the first one is a new turn
        if data.get("invocationNum"):
            return None
        out.update(hook_event_name="UserPromptSubmit", prompt=str(data.get("lastUserInput") or ""))
    elif name == "Stop":
        out["still_busy"] = data.get("fullyIdle") is False
        reason = data.get("terminationReason")
        if reason == "USER_CANCELED":
            out["hook_event_name"] = "Interrupt"
        elif reason == "ERROR" or data.get("error"):
            out.update(hook_event_name="StopFailure", error=str(data.get("error") or ""))
    elif name != "SessionStart":
        return None
    return out


def handle_hook(pd, data):
    this = sys.modules[__name__]
    pd.debug_dump("antigravity-%s" % (data.get("hookEventName") or "status"), data)
    if not pd.load_config():
        return
    if "hookEventName" not in data:
        return status(pd, data)
    step = translate(data)
    if not step or not step["session_id"]:
        return
    path = str(data.get("transcriptPath") or "").replace("\\", "/")
    ui = "cli" if "/antigravity-cli/" in path else "vscode"
    more = {} if step.get("agent_id") or "/brain/" not in path else {"folder": path.rsplit("/brain/", 1)[0]}
    at = data.get("received") or pd.now_ms()
    step["model"] = data.get("modelName")
    deck_agents.follow(pd, this, step, at, step["cwd"], ui, deck_agents.parent_pid() if ui == "cli" else None, **more)
    live = pd.read_json(deck_agents.live_path(pd, deck_agents.deck_sid(this, step["session_id"])), None)
    if live and step.get("tool_name") == "TaskList" and data["hookEventName"] == "PostToolUse" and not step.get("agent_id"):
        steps = (data["toolCall"].get("args") or {}).get("steps")
        todos = [{"content": s.get("title", ""), "status": "done" if s.get("status") == "skipped" else s.get("status")}
                 for s in (steps if isinstance(steps, list) else []) if isinstance(s, dict)]
        if todos:
            pd.update_tasks(live["base"]["sid"], dict(live["base"], ts=at), "TodoWrite", {"todos": todos}, None)


# --- Usage ---------------------------------------------------------------------
def push_usage(pd, data, base):
    if base["ui"] == "cli" or not data.get("model") or data.get("agent_id"):
        return  # the CLI's status line has more
    marker = os.path.join(pd.STATE_DIR, "ctx-" + base["sid"])
    if time.time() - pd.mtime(marker) > pd.CTX_EVERY_S:
        pd.touch(marker)
        pd.send("/api/status", dict(base, model=pd.one_line(data["model"], 22)))


def limits(pd, quota, model):
    """Its plan limits for this kind of model, the shorter period first: [(label, % used, seconds)]"""
    def is_gemini(name):
        return str(name).lower().startswith("gemini")
    found_limits = []
    for name, v in (quota.items() if isinstance(quota, dict) else ()):
        if not isinstance(v, dict) or v.get("disabled") or not isinstance(v.get("remaining_fraction"), (int, float)):
            continue
        weekly = "week" in name
        label = "7 DAYS" if weekly else "5H LIMIT" if re.search(r"5|five", name) else "LIMIT"
        found_limits.append((is_gemini(name) != is_gemini(model), weekly, label,
                             pd.pct_of(100 - 100 * v["remaining_fraction"]), v.get("reset_in_seconds")))
    found_limits.sort(key=lambda f: f[:3])
    return [f[2:] for f in found_limits if f[0] == found_limits[0][0]][:2]


def status(pd, data):
    """The CLI's status line."""
    sid = deck_agents.deck_sid(sys.modules[__name__], data.get("conversation_id"))
    live = pd.read_json(deck_agents.live_path(pd, sid), None)
    if not live:
        return
    if data.get("tool_confirmation_pending"):
        if live["busy"] and not live["waiting"]:
            deck_agents.notice(pd, live, "waiting", "Approval waiting in Antigravity", waiting="watch")
        return
    model, window = data.get("model") or {}, data.get("context_window") or {}
    payload = {"model": pd.one_line(model.get("display_name") or model.get("id"), 22)}
    if window.get("context_window_size"):
        payload["ctx"] = pd.pct_of(window.get("used_percentage"))
    for n, (label, used, _) in enumerate(limits(pd, data.get("quota"), model.get("id")), 1):
        payload.update({"l%dn" % n: label, "l%d" % n: used})
    sent_path = os.path.join(pd.STATE_DIR, "ctx-" + sid)
    sent = pd.read_json(sent_path, None)
    if isinstance(sent, dict) and sent["p"] == payload and time.time() - pd.mtime(sent_path) < 60:
        return
    pd.write_json(sent_path, {"p": payload})
    for n, (_, _, left) in enumerate(limits(pd, data.get("quota"), model.get("id")), 1):
        if isinstance(left, (int, float)):
            payload["l%dr" % n] = max(0, int(left))
    pd.send("/api/status", dict(live["base"], ts=pd.now_ms(), **payload))
