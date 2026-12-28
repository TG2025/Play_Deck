"""OpenAI Codex: the terminal version, the desktop app and the VS Code extension.

Codex has hooks much like Claude Code's, in ~/.codex/hooks.json, shared by all three. The
differences, checked with Codex 0.180.0:
  - SessionStart comes with the first prompt, not when the window opens.
  - All hooks of a moment start at once, so SessionStart can arrive after the prompt.
  - While PermissionRequest waits, Codex shows no prompt of its own, so the wait is short.
  - The approval has more fields than the call that follows ("description", ...).
  - The terminal version usually runs in a shared background server. Closing the window
    then ends nothing, and no SessionEnd comes.
  - Context use and plan limits are only in the transcript, and so is a turn that failed.
  - Subagents have the session id of their parent, plus an agent_id.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import time

import deck_agents

ID, NAME, COLOR = "codex", "Codex", "8A7CF6"
KEYS = {"cli": {"talk": "", "stop": "tap esc"}, "vscode": {"talk": "", "stop": "tap esc"}}
FIRST_STEPS = ("Quit and reopen Codex, then let it run the new hooks: \"Trust all and continue\" in the terminal, or "
               "Settings > Hooks in the app. Nothing shows on the deck until then, and until you send a prompt.")
PERMISSION_TIMEOUT_S = 20
IDLE_END_S = 30 * 60      # a quiet session in the background server: its window may be long gone
BUSY_END_S = 3 * 3600

# Event -> (timeout, in the background). Codex waits for the others, so nothing here may be slow.
HOOKS = {
    "SessionStart": (10, True), "UserPromptSubmit": (10, True), "PreToolUse": (10, True),
    "PostToolUse": (10, True), "PreCompact": (10, True), "Stop": (10, True),
    "PermissionRequest": (120, False), "Interrupt": (3, False), "SessionEnd": (3, False),
}


def home():
    return os.environ.get("CODEX_HOME") or os.path.join(os.path.expanduser("~"), ".codex")


def hooks_path():
    return os.path.join(home(), "hooks.json")


def found():
    return shutil.which("codex") or (home() if os.path.isdir(home()) else None)


# --- Settings ----------------------------------------------------------------
def is_ours(group):
    hooks = group.get("hooks") if isinstance(group, dict) else None
    return isinstance(hooks, list) and any(
        isinstance(h, dict) and str(h.get("command", "")).endswith("hook --agent codex") for h in hooks)


def connected(pd):
    data = pd.read_json(hooks_path(), {})
    events = data.get("hooks") if isinstance(data, dict) else None
    return isinstance(events, dict) and any(is_ours(g) for v in events.values() if isinstance(v, list) for g in v)


def connect(pd):
    command = deck_agents.runner_command(pd, sys.modules[__name__])

    def change(data):
        events = data.setdefault("hooks", {})
        if not isinstance(events, dict):
            raise deck_agents.CantConnect("%s has an unexpected format, so it was left alone." % hooks_path())
        for event, (timeout, background) in HOOKS.items():
            hook = {"type": "command", "command": command, "timeout": timeout}
            if background:
                hook["async"] = True
            if event == "PermissionRequest":
                hook["statusMessage"] = "Waiting for the PlayDeck..."
            groups = events.setdefault(event, [])
            if not isinstance(groups, list):
                raise deck_agents.CantConnect("%s has an unexpected format, so it was left alone." % hooks_path())
            # In place: Codex remembers what the user trusted by position
            mine = [i for i, g in enumerate(groups) if is_ours(g)]
            if mine:
                groups[mine[0]] = {"hooks": [hook]}
            else:
                groups.append({"hooks": [hook]})

    changed = deck_agents.edit_json(pd, hooks_path(), change)
    return "connected." if changed else "was already connected."


def disconnect(pd):
    def change(data):
        events = data.get("hooks")
        for event in list(events) if isinstance(events, dict) else []:
            if isinstance(events[event], list):
                events[event] = [g for g in events[event] if not is_ours(g)]
                if not events[event]:
                    del events[event]

    if not os.path.exists(hooks_path()):
        return "was not connected."
    return "disconnected." if deck_agents.edit_json(pd, hooks_path(), change) else "was not connected."


# --- The transcript ------------------------------------------------------------
def first_line(path):
    try:
        with open(path, "rb") as f:
            return json.loads(f.readline(4 << 20).decode("utf-8", "replace")).get("payload") or {}
    except (OSError, TypeError, ValueError, AttributeError):
        return {}


def last_entries(path, wanted):
    """The newest payload of each wanted kind, reading only the file's end."""
    out = {}
    try:
        with open(path, "rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 512 * 1024))
            lines = f.read().decode("utf-8", "replace").splitlines()
    except (OSError, TypeError):
        return out
    for line in reversed(lines):
        if len(out) == len(wanted):
            break
        if not any('"%s"' % w in line for w in wanted if w not in out):
            continue
        try:
            entry = json.loads(line)
            payload = entry.get("payload") or {}
            kind = payload.get("type") if entry.get("type") == "event_msg" else entry.get("type")
        except (ValueError, AttributeError):
            continue
        if kind in wanted and kind not in out:
            out[kind] = payload
    return out


# --- Sessions ----------------------------------------------------------------
def owner():
    """(pid, path, in the shared server) of the Codex that started this hook, for sending
    prompts later; there may be a shell in between."""
    pid = os.getppid()
    if sys.platform == "win32":
        return None, shutil.which("codex"), False
    for _ in range(4):
        try:
            line = subprocess.run(["ps", "-o", "ppid=,command=", "-p", str(pid)], stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, timeout=2).stdout.decode("utf-8", "replace").split(None, 1)
        except (OSError, subprocess.SubprocessError):
            break
        if len(line) < 2 or pid <= 1:
            break
        program = line[1].split(" app-server")[0].split(" --")[0].strip()
        if os.path.basename(program.split(" ")[0]) == "codex" or os.path.basename(program) == "codex":
            path = program if os.path.isfile(program) else program.split(" ")[0]
            return pid, path if os.path.isfile(path) else shutil.which("codex"), " app-server" in line[1]
        pid = int(line[0])
    return None, shutil.which("codex"), False


def session(pd, data):
    """Its live-<sid>.json, made with the first hook."""
    this = sys.modules[__name__]
    path = deck_agents.live_path(pd, deck_agents.deck_sid(this, data.get("session_id")))
    live = pd.read_json(path, None)
    busy = {"UserPromptSubmit": True, "Stop": False, "Interrupt": False}.get(data.get("hook_event_name"))
    if isinstance(live, dict) and live.get("source"):
        if busy is not None and not data.get("agent_id"):
            pd.write_json(path, dict(live, busy=busy))  # its age says when the session was last used
        return live
    # Terminal ("codex-tui"), one-off run ("codex_exec"), or the desktop app or VS Code. ("source"
    # doesn't tell: it says "vscode" for a terminal that uses the shared server.) Sending is
    # only known to work in the terminal version.
    source = str("" if data.get("agent_id") else first_line(data.get("transcript_path")).get("originator") or "")
    base = deck_agents.base_fields(pd, this, data.get("session_id"), data.get("cwd"),
                                   ui="cli" if re.search("tui|exec|cli|^$", source) else "vscode", send="tui" in source)
    pid, program, shared = owner()
    live = {"agent": ID, "id": data.get("session_id"), "base": base, "source": source, "pid": pid,
            "program": program, "shared": shared, "home": home(), "busy": bool(busy),
            "transcript": "" if data.get("agent_id") else data.get("transcript_path")}
    if data.get("hook_event_name") != "SessionEnd":
        pd.write_json(path, live)
    return live


def windows_open():
    """Is any terminal running Codex? Unknown counts as yes."""
    try:
        out = subprocess.run(["ps", "-axo", "tty=,command="], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, timeout=5).stdout.decode("utf-8", "replace")
    except (OSError, subprocess.SubprocessError):
        return True
    for line in out.splitlines():
        tty, _, command = line.strip().partition(" ")
        if not tty.startswith("?") and " app-server" not in command and (
                os.path.basename(command.split()[0] if command.split() else "") == "codex" or "/codex " in command + " "):
            return True
    return False


def alive(pd, live):
    if live.get("pid") and sys.platform != "win32":  # there, signal 0 is Ctrl+C
        try:
            os.kill(live["pid"], 0)
        except ProcessLookupError:
            return False
        except OSError:
            pass
    if live.get("shared") and live["base"].get("ui") == "cli" and not windows_open():
        return False
    if live.get("shared") or not live.get("pid"):  # its process says nothing about this session
        return time.time() - live["seen"] < (BUSY_END_S if live.get("busy") else IDLE_END_S)
    return True


def watch(pd, live):
    """A turn that fails, for example at a usage limit, calls no hook."""
    last = last_entries(live.get("transcript"), ("task_complete", "turn_context"))
    end = last.get("task_complete") or {}
    if not end.get("error") or end.get("turn_id") != last.get("turn_context", {}).get("turn_id"):
        return
    message = end["error"].get("message") if isinstance(end["error"], dict) else end["error"]
    try:  # often the provider's JSON, as text
        message = json.loads(message)["error"]["message"]
    except (KeyError, TypeError, ValueError):
        pass
    pd.write_json(deck_agents.live_path(pd, live["base"]["sid"]),
                  {k: v for k, v in dict(live, busy=False).items() if k != "seen"})
    pd.event(dict(live["base"], ts=pd.now_ms()), "error", message or "The turn failed")


def deliver(pd, live, text):
    if not live.get("program"):
        return False
    env = dict(os.environ, CODEX_HOME=live["home"]) if live.get("home") else None
    try:
        r = subprocess.run([live["program"], "queue", "--thread=" + live["id"], "--message=" + text], env=env,
                           stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=30,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    except (OSError, subprocess.SubprocessError) as e:
        pd.log_error("codex queue", e)
        return False
    if r.returncode:
        pd.log_error("codex queue", r.stderr.decode("utf-8", "replace")[-300:])
    return r.returncode == 0


# --- Hooks -------------------------------------------------------------------
def translate(data):
    """The same step in Claude Code's words; None for one the deck has no use for."""
    name, tool, inp = data.get("hook_event_name"), data.get("tool_name", ""), data.get("tool_input")
    out = {k: data.get(k) for k in ("hook_event_name", "session_id", "cwd", "transcript_path", "model", "agent_id",
                                    "source", "prompt", "tool_name", "last_assistant_message") if data.get(k)}
    if name == "UserPromptSubmit" and data.get("agent_id"):
        return None  # Codex talking to its own subagent
    inp = dict(inp) if isinstance(inp, dict) else {}
    if tool == "update_plan":
        out["tool_name"] = "TodoWrite"
        inp = {"todos": [{"content": p.get("step", ""), "status": p.get("status")}
                         for p in inp.get("plan") or [] if isinstance(p, dict)]}
    elif tool == "spawn_agent":
        out["tool_name"], inp = "Agent", {"description": inp.get("message", "")}
    elif tool in ("Bash", "apply_patch"):
        inp = {"command": str(inp.get("command", ""))}
    out["tool_input"] = inp
    return out


def handle_hook(pd, data):
    pd.debug_dump("codex-%s" % data.get("hook_event_name"), data)
    step = translate(data)
    if not step or not data.get("session_id") or not pd.load_config():
        return
    live = session(pd, data)
    base = dict(live["base"], ts=pd.now_ms())
    name = step["hook_event_name"]
    if name == "SessionStart":
        base["ts"] -= 5000  # it starts together with the first prompt, which must win
    if name == "PermissionRequest":
        step["request"] = data.get("tool_input") if isinstance(data.get("tool_input"), dict) else {}
    if name == "PreToolUse" and step.get("tool_name") == "request_user_input":
        return pd.event(base, "waiting", "Question waiting in Codex")
    if name == "SessionEnd":
        deck_agents.forget(pd, base["sid"])  # first, or the listener would show it again
    pd.handle_event(step, base, sys.modules[__name__])
    if name != "SessionEnd":
        deck_agents.start_listener(pd)


def handle_permission(pd, data, base):
    """Blocking: ask the deck, wait for a button, print the decision. No output: Codex asks."""
    if not pd.load_config() or pd.device_down():
        return
    context = last_entries(data.get("transcript_path"), ("turn_context",)).get("turn_context", {})
    if context.get("approvals_reviewer", "user") != "user":
        return  # Codex's own reviewer decides, not the user
    request = data.get("request", {})
    outside = request.get("sandbox_permissions") not in (None, "", "use_default")
    key = deck_agents.request_key(data.get("tool_name"), data.get("tool_input"), request.get("sandbox_permissions"),
                                  data.get("cwd"))
    if deck_agents.is_allowed(pd, base["sid"], key):
        decision = "allow"
    else:
        note = "\n".join(filter(None, [str(request.get("description") or ""),
                                       "Runs outside the sandbox." if outside else ""]))
        timeout = int(deck_agents.setting(pd, sys.modules[__name__], "permission_timeout", PERMISSION_TIMEOUT_S))
        decision = pd.ask_deck(data, base, timeout, True, note)
    if decision == "always":
        deck_agents.allow_for_session(pd, base["sid"], key)
    if decision in ("allow", "always"):
        out = {"behavior": "allow"}
    elif decision == "deny":
        out = {"behavior": "deny", "message": "Denied on the PlayDeck."}
    else:
        if decision:  # None: the deck didn't take the request
            pd.event(dict(base, ts=pd.now_ms()), "waiting", "Approval waiting in Codex")
        return
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "PermissionRequest", "decision": out}}))


def limit_label(minutes):
    if not minutes:
        return "LIMIT"
    if minutes < 24 * 60:
        return "%dH LIMIT" % round(minutes / 60)
    days = round(minutes / (24 * 60))
    return "%d DAYS" % days if days > 1 else "1 DAY"


def push_usage(pd, data, base):
    if data.get("agent_id"):
        return  # a subagent has a context of its own
    marker = os.path.join(pd.STATE_DIR, "ctx-%s" % base["sid"])
    if time.time() - pd.mtime(marker) < pd.CTX_EVERY_S:
        return
    pd.touch(marker)
    usage = last_entries(data.get("transcript_path"), ("token_count",)).get("token_count", {})
    payload = dict(base, model=pd.one_line(data.get("model"), 22))
    info = usage.get("info") or {}
    tokens, window = (info.get("last_token_usage") or {}).get("total_tokens"), info.get("model_context_window")
    if tokens and window:
        payload["ctx"] = pd.pct_of(tokens * 100.0 / window)
    limits = usage.get("rate_limits") or {}
    n = 0
    for v in (limits.get("primary"), limits.get("secondary")):
        if not isinstance(v, dict) or pd.pct_of(v.get("used_percent")) is None:
            continue
        n += 1
        left = pd.seconds_until(v.get("resets_at"))
        payload["l%dn" % n] = limit_label(v.get("window_minutes"))
        payload["l%d" % n] = 0 if left == 0 else pd.pct_of(v["used_percent"])  # it reset since
        if left:
            payload["l%dr" % n] = left
    pd.send("/api/status", payload)
