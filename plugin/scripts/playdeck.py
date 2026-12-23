#!/usr/bin/env python3
"""PlayDeck helper for Claude Code.

Claude Code runs this from hooks and from the status line; it forwards what
Claude is doing to a PlayDeck on the local network and, for permission
requests, waits for the Allow / Deny buttons.

    playdeck.py find                               look for a PlayDeck on the network
    playdeck.py pair [<host-or-ip>] <pairing-code> pair with a device (finds it when no host is given)
    playdeck.py install-statusline                 add the status line to ~/.claude/settings.json
    playdeck.py test                               send a short demo to the device
    playdeck.py status                             show the saved pairing
    playdeck.py hook                               (called by Claude Code hooks)
    playdeck.py wait                               (background hook: delivers commands sent from the deck)
    playdeck.py statusline                         (called by Claude Code's status line)

Standard library only; works with the Python 3.9 that ships with macOS.

Protocol: every request is a POST with a JSON body, signed with
HMAC-SHA256(pairing code, "POST\\n" + path + "\\n" + nonce + "\\n" + body).
The device signs its replies with HMAC(code, "RESP\\n" + nonce + "\\n" + body),
so a reply that doesn't verify is ignored. The code never leaves the computer.
"""

import hashlib
import hmac
import http.client
import json
import os
import re
import secrets
import shutil
import socket
import sys
import time
import unicodedata

HOME = os.path.expanduser("~")
STATE_DIR = os.environ.get("PLAYDECK_HOME", os.path.join(HOME, ".claude", "playdeck"))
CONFIG_PATH = os.path.join(STATE_DIR, "config.json")
DOWN_PATH = os.path.join(STATE_DIR, "down-until")
SETTINGS_PATH = os.path.join(HOME, ".claude", "settings.json")

PERMISSION_TIMEOUT_S = 60  # how long to wait for a button before falling back to the terminal
EVENT_TIMEOUT_S = 1.5
DOWN_BACKOFF_S = 20        # after a failed request, stay quiet this long (no hook delays)

# Tools whose permission prompt is really a question for the user, not a yes/no.
TERMINAL_ONLY_TOOLS = {"AskUserQuestion", "ExitPlanMode"}


# ---------------------------------------------------------------------------
# Config / state files
# ---------------------------------------------------------------------------
def ensure_state_dir():
    os.makedirs(STATE_DIR, mode=0o700, exist_ok=True)


def load_config():
    try:
        with open(CONFIG_PATH) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def save_config(cfg):
    ensure_state_dir()
    tmp = CONFIG_PATH + ".tmp"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CONFIG_PATH)


def read_json(path, default):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def write_json(path, data):
    ensure_state_dir()
    tmp = "%s.%d.tmp" % (path, os.getpid())
    with open(tmp, "w") as f:
        json.dump(data, f)
    os.replace(tmp, path)


def debug_dump(name, data):
    """With PLAYDECK_DEBUG=1, keep the raw input Claude Code sent us."""
    if os.environ.get("PLAYDECK_DEBUG") or (load_config() or {}).get("debug"):
        write_json(os.path.join(STATE_DIR, "debug-%s.json" % name), data)


# ---------------------------------------------------------------------------
# Transport
# ---------------------------------------------------------------------------
class DeckError(Exception):
    pass


def normalize_code(code):
    return re.sub(r"[^A-Z0-9]", "", code.upper())


def device_down():
    try:
        with open(DOWN_PATH) as f:
            return time.time() < float(f.read().strip() or 0)
    except (OSError, ValueError):
        return False


def mark_down():
    try:
        ensure_state_dir()
        with open(DOWN_PATH, "w") as f:
            f.write(str(time.time() + DOWN_BACKOFF_S))
    except OSError:
        pass


def mark_up():
    try:
        os.remove(DOWN_PATH)
    except OSError:
        pass


def call(cfg, path, payload, timeout=EVENT_TIMEOUT_S):
    """Signed POST to the device. Returns the verified JSON reply or raises DeckError."""
    key = normalize_code(cfg["code"]).encode()
    body = json.dumps(payload, separators=(",", ":"), ensure_ascii=True)
    nonce = secrets.token_hex(16)
    sig = hmac.new(key, ("POST\n%s\n%s\n%s" % (path, nonce, body)).encode(), hashlib.sha256).hexdigest()

    hosts = [cfg.get("ip"), cfg.get("host")]
    last_err = None
    for host in [h for h in hosts if h]:
        try:
            conn = http.client.HTTPConnection(host, cfg.get("port", 80), timeout=timeout)
            conn.request("POST", path, body=body, headers={
                "Content-Type": "application/json",
                "X-Deck-Nonce": nonce,
                "X-Deck-Sig": sig,
                "Connection": "close",
            })
            resp = conn.getresponse()
            raw = resp.read().decode("utf-8", "replace")
            rsig = resp.getheader("X-Deck-Sig", "")
            conn.close()
        except (OSError, http.client.HTTPException) as e:
            last_err = e
            continue
        if resp.status == 401:
            raise DeckError("the device rejected the pairing code (re-pair with `playdeck.py pair`)")
        expect = hmac.new(key, ("RESP\n%s\n%s" % (nonce, raw)).encode(), hashlib.sha256).hexdigest()
        if not hmac.compare_digest(expect, rsig.lower()):
            raise DeckError("reply from %s was not signed by the paired device" % host)
        if host != cfg.get("ip"):
            remember_ip(cfg, host)
        try:
            return json.loads(raw)
        except ValueError:
            raise DeckError("bad reply: %r" % raw[:200])
    raise DeckError("cannot reach the device (%s)" % last_err)


def remember_ip(cfg, host):
    """Cache the resolved IP so later calls skip .local lookups."""
    try:
        ip = socket.gethostbyname(host)
    except OSError:
        return
    if ip and ip != cfg.get("ip"):
        cfg["ip"] = ip
        save_config(cfg)


def send(path, payload, timeout=EVENT_TIMEOUT_S):
    """Fire-and-forget: never raises, never slows Claude down when the deck is off."""
    cfg = load_config()
    if not cfg or device_down():
        return None
    try:
        r = call(cfg, path, payload, timeout)
        mark_up()
        return r
    except DeckError:
        mark_down()
        return None


# ---------------------------------------------------------------------------
# Text helpers — the deck's fonts are ASCII only
# ---------------------------------------------------------------------------
REPLACEMENTS = {"…": "...", "—": "-", "–": "-", "‘": "'", "’": "'",
                "“": '"', "”": '"', "→": "->", "•": "*", "\t": "  "}


def ascii_text(s, limit):
    s = "".join(REPLACEMENTS.get(c, c) for c in str(s or ""))
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    s = "".join(c for c in s if c == "\n" or 32 <= ord(c) < 127)
    return s if len(s) <= limit else s[: limit - 3] + "..."


def one_line(s, limit):
    return ascii_text(" ".join(str(s or "").split()), limit)


def short_path(p, cwd):
    if not p:
        return ""
    try:
        if cwd and os.path.isabs(p) and os.path.commonpath([p, cwd]) == cwd:
            return os.path.relpath(p, cwd)
    except ValueError:
        pass
    return p.replace(HOME, "~", 1) if p.startswith(HOME) else p


def describe_tool(name, inp, cwd):
    """(activity line for the home screen, longer detail for the approval screen)."""
    inp = inp if isinstance(inp, dict) else {}
    path = short_path(inp.get("file_path") or inp.get("notebook_path") or inp.get("path") or "", cwd)
    base = os.path.basename(path) if path else ""

    if name in ("TodoWrite", "TaskCreate", "TaskUpdate", "TaskList", "TaskGet"):
        return "Updating the task list", name
    if name == "Bash":
        cmd = inp.get("command", "")
        detail = cmd
        if inp.get("description"):
            detail = "%s\n\n%s" % (cmd, inp["description"])
        return "$ " + one_line(cmd, 110), detail
    if name in ("Edit", "MultiEdit"):
        old, new = inp.get("old_string", ""), inp.get("new_string", "")
        detail = path
        if old or new:
            detail += "\n\n- %s\n+ %s" % (one_line(old, 240), one_line(new, 240))
        return "Editing " + base, detail
    if name == "Write":
        return "Writing " + base, "%s\n\n%s" % (path, ascii_text(inp.get("content", ""), 400))
    if name == "NotebookEdit":
        return "Editing " + base, path
    if name == "Read":
        return "Reading " + base, path
    if name in ("Grep", "Glob"):
        pat = inp.get("pattern", "")
        return "Searching " + one_line(pat, 80), "%s in %s" % (pat, path or ".")
    if name == "WebFetch":
        url = inp.get("url", "")
        return "Fetching " + one_line(re.sub(r"^https?://", "", url), 90), url
    if name == "WebSearch":
        return "Searching the web: " + one_line(inp.get("query", ""), 80), inp.get("query", "")
    if name in ("Task", "Agent"):
        d = inp.get("description") or inp.get("subagent_type") or ""
        return "Agent: " + one_line(d, 90), inp.get("prompt", d)
    if name.startswith("mcp__"):
        parts = name.split("__")
        label = "%s: %s" % (parts[1], parts[-1]) if len(parts) >= 3 else name
        return label, json.dumps(inp, indent=1)[:600]
    return name, json.dumps(inp, indent=1)[:600] if inp else name


# ---------------------------------------------------------------------------
# Session task list (TodoWrite, or the TaskCreate / TaskUpdate tools)
# ---------------------------------------------------------------------------
def tasks_path(sid):
    return os.path.join(STATE_DIR, "tasks-%s.json" % sid)


STATUS_CODE = {"completed": "c", "done": "c", "in_progress": "a", "active": "a"}


def push_tasks(sid, items, base):
    done = sum(1 for t in items if t["s"] == "c")
    total = len(items)
    # Keep what matters on a small screen: last finished, the active one, then pending.
    if total > 12:
        active = [t for t in items if t["s"] == "a"]
        pending = [t for t in items if t["s"] == "p"]
        finished = [t for t in items if t["s"] == "c"]
        items = (finished[-2:] + active + pending)[:12]
    payload = dict(base, done=done, total=total,
                   items=[[one_line(t["text"], 50), t["s"]] for t in items])
    send("/api/tasks", payload)


def update_tasks(sid, base, tool, inp, resp):
    path = tasks_path(sid)
    tasks = read_json(path, [])
    changed = False

    if tool == "TodoWrite":
        tasks = [{"id": str(i), "text": t.get("activeForm") if t.get("status") == "in_progress"
                  and t.get("activeForm") else t.get("content", ""),
                  "s": STATUS_CODE.get(t.get("status"), "p")}
                 for i, t in enumerate(inp.get("todos") or [])]
        changed = True
    elif tool == "TaskCreate":
        tid = None
        if isinstance(resp, dict):
            task = resp.get("task") if isinstance(resp.get("task"), dict) else resp
            tid = task.get("id") or task.get("taskId")
        if tid is None:
            m = re.search(r"#?(\d+)", json.dumps(resp) if resp is not None else "")
            tid = m.group(1) if m else str(len(tasks) + 1)
        tasks.append({"id": str(tid), "text": inp.get("subject") or inp.get("description", ""), "s": "p"})
        changed = True
    elif tool == "TaskUpdate":
        tid = str(inp.get("taskId") or inp.get("id") or "")
        for t in tasks:
            if t["id"] == tid:
                st = inp.get("status")
                if st == "deleted":
                    tasks.remove(t)
                elif st:
                    t["s"] = STATUS_CODE.get(st, "p")
                if inp.get("activeForm") and t.get("s") == "a":
                    t["text"] = inp["activeForm"]
                elif inp.get("subject"):
                    t["text"] = inp["subject"]
                changed = True
                break

    if changed:
        write_json(path, tasks)
        push_tasks(sid, tasks, base)


# ---------------------------------------------------------------------------
# Hooks
# ---------------------------------------------------------------------------
def now_ms():
    return int(time.time() * 1000)


def base_fields(data):
    sid = str(data.get("session_id", "unknown"))[:8]
    proj = os.path.basename(data.get("cwd") or "") or "Claude Code"
    # ts doubles as the deck's clock source; tz is the local UTC offset in seconds
    tz = int(time.localtime().tm_gmtoff or 0)
    # The VS Code extension and the terminal use different voice keys (see push_prompts)
    ui = "vscode" if "vscode" in os.environ.get("CLAUDE_CODE_ENTRYPOINT", "") else "cli"
    return {"sid": sid, "ts": now_ms(), "tz": tz, "proj": one_line(proj, 26), "ui": ui}


def event(base, state, text):
    send("/api/event", dict(base, st=state, txt=one_line(text, 118)))


def handle_permission(data, base):
    """Blocking: ask the deck, wait for a button, print Claude Code's decision JSON."""
    tool = data.get("tool_name", "")
    inp = data.get("tool_input") or {}
    cwd = data.get("cwd", "")
    cfg = load_config()
    if not cfg or device_down():
        return  # no output = normal terminal prompt

    if tool in TERMINAL_ONLY_TOOLS:
        event(base, "waiting", "Question waiting in the terminal")
        return

    _, detail = describe_tool(tool, inp, cwd)
    timeout = int(cfg.get("permission_timeout", PERMISSION_TIMEOUT_S))
    # "Allow for session" is offered only when Claude Code has a rule to suggest
    suggestions = [s for s in (data.get("permission_suggestions") or [])
                   if isinstance(s, dict) and s.get("type") == "addRules"]
    try:
        r = call(cfg, "/api/perm", dict(base, tool=one_line(tool.replace("mcp__", ""), 26),
                                       detail=ascii_text(detail, 630), timeout=timeout,
                                       always=bool(suggestions)))
    except DeckError:
        mark_down()
        return
    pid = r.get("id")
    if not pid:
        return  # deck busy

    deadline = time.time() + timeout
    decision = "pending"
    failures = 0
    while time.time() < deadline:
        time.sleep(0.4)
        try:
            decision = call(cfg, "/api/perm/poll", {"id": pid}).get("decision", "gone")
            failures = 0
        except DeckError:
            failures += 1
            if failures >= 5:
                return  # lost the device: fall back to the terminal
            continue
        if decision != "pending":
            break
    else:
        try:
            call(cfg, "/api/perm/cancel", {"id": pid})
        except DeckError:
            pass
        return

    if decision == "allow":
        out = {"behavior": "allow"}
    elif decision == "always" and suggestions:
        # Same as the terminal's "don't ask again", but only for this session
        out = {"behavior": "allow",
               "updatedPermissions": [dict(s, destination="session") for s in suggestions]}
    elif decision == "deny":
        out = {"behavior": "deny", "message": "Denied on the PlayDeck."}
    else:
        return  # defer / gone: let the terminal prompt appear
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "PermissionRequest", "decision": out}}))


def handle_hook(data):
    name = data.get("hook_event_name", "")
    debug_dump("hook-" + name, data)
    base = base_fields(data)
    tool = data.get("tool_name", "")
    inp = data.get("tool_input") or {}
    cwd = data.get("cwd", "")

    if name == "PermissionRequest":
        handle_permission(data, base)
    elif name == "SessionStart":
        event(base, "idle", "Session %s" % (data.get("source") or "started"))
        push_prompts()
        push_project_prompts(data, base)
    elif name == "UserPromptSubmit":
        touch(turn_path(base["sid"]))  # a running waiter steps aside for this turn
        event(base, "thinking", data.get("prompt") or "Thinking...")
    elif name == "PreToolUse":
        if tool in ("TodoWrite",):
            update_tasks(base["sid"], base, tool, inp, None)
        activity, _ = describe_tool(tool, inp, cwd)
        event(base, "tool", activity)
    elif name in ("PostToolUse", "PostToolUseFailure"):
        push_context(data, base)
        if tool in ("TaskCreate", "TaskUpdate"):
            update_tasks(base["sid"], base, tool, inp, data.get("tool_response"))
        activity, _ = describe_tool(tool, inp, cwd)
        event(base, "thinking", ("Failed: " if name == "PostToolUseFailure" else "") + activity)
    elif name == "Notification":
        event(base, "waiting", data.get("message") or "Claude needs your input")
    elif name == "PreCompact":
        event(base, "thinking", "Compacting the conversation...")
    elif name == "Stop":
        touch_ctx = os.path.join(STATE_DIR, "ctx-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
        try:
            os.remove(touch_ctx)  # always refresh at the end of a turn
        except OSError:
            pass
        push_context(data, base)
        push_project_prompts(data, base)
        # Newer Claude Code versions include the final reply; show its start in the pet's bubble
        event(base, "done", data.get("last_assistant_message") or "Finished - your turn")
    elif name == "StopFailure":
        event(base, "error", data.get("error") or data.get("message") or "The turn failed")
    elif name == "Interrupt":
        event(base, "idle", "Interrupted")
    elif name == "SessionEnd":
        send("/api/event", dict(base, st="end", txt=""))
        ctx_marker = os.path.join(STATE_DIR, "ctx-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
        proj_marker = os.path.join(STATE_DIR, "proj-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
        for path in (tasks_path(base["sid"]), turn_path(base["sid"]), waiter_path(base["sid"]), ctx_marker,
                     proj_marker):
            try:
                os.remove(path)
            except OSError:
                pass


# ---------------------------------------------------------------------------
# Commands from the deck
#
# On SessionStart and Stop, Claude Code starts `playdeck.py wait` as an
# asyncRewake hook: it runs in the background and polls the deck for a
# command the user picked there. Exiting with code 2 wakes Claude with stderr
# as the message. One waiter per session: a newer one replaces an older one,
# and a waiter steps aside when the user starts a turn in the terminal (the
# Stop hook at the end of that turn starts the next waiter).
# ---------------------------------------------------------------------------
WAIT_MAX_S = 23 * 3600

def turn_path(sid):
    return os.path.join(STATE_DIR, "turn-%s" % re.sub(r"[^A-Za-z0-9_-]", "", sid))


def waiter_path(sid):
    return os.path.join(STATE_DIR, "waiter-%s.pid" % re.sub(r"[^A-Za-z0-9_-]", "", sid))


def touch(path):
    try:
        ensure_state_dir()
        with open(path, "w") as f:
            f.write(str(time.time()))
    except OSError:
        pass


def mtime(path):
    try:
        return os.path.getmtime(path)
    except OSError:
        return 0


def push_prompts():
    """Send the user's own prompts (config "deck_prompts") and voice keys (config
    "voice_keys", e.g. {"vscode": "tap cmd+d", "cli": "hold space"}) to the deck."""
    cfg = load_config() or {}
    payload = {}
    items = cfg.get("deck_prompts")
    if isinstance(items, list) and items:
        payload["items"] = [one_line(str(i), 63) for i in items[:8]]
    keys = dict(cfg.get("voice_keys") or {})
    if sys.platform != "darwin":
        keys.setdefault("vscode", "tap ctrl+d")  # VS Code's dictation shortcut outside macOS
    if keys:
        payload["keys"] = {k: str(v)[:39] for k, v in keys.items() if k in ("vscode", "cli")}
    if payload:
        send("/api/prompts", payload)


def project_prompts_file(cwd):
    """.claude/playdeck.json in the working folder or, failing that, the repo root."""
    d = os.path.abspath(cwd or ".")
    while True:
        p = os.path.join(d, ".claude", "playdeck.json")
        if os.path.isfile(p):
            return p
        if os.path.exists(os.path.join(d, ".git")) or os.path.dirname(d) == d:
            return None
        d = os.path.dirname(d)


def push_project_prompts(data, base):
    """Send the project's prompts ({"prompts": [...]} in .claude/playdeck.json) for this
    session; sent at session start and after each turn, so edits show up and a
    restarted deck gets them back."""
    path = project_prompts_file(data.get("cwd"))
    marker = os.path.join(STATE_DIR, "proj-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
    if path:
        conf = read_json(path, {})
        items = conf.get("prompts") if isinstance(conf, dict) else None
        if not isinstance(items, list):
            return
        send("/api/prompts", dict(base, items=[one_line(str(i), 63) for i in items[:8] if str(i).strip()]))
        touch(marker)
    elif os.path.exists(marker):  # the file went away: clear the list on the deck
        send("/api/prompts", dict(base, items=[]))
        try:
            os.remove(marker)
        except OSError:
            pass


def cmd_wait(_args):
    try:
        data = json.load(sys.stdin)
    except ValueError:
        data = {}
    if data.get("stop_hook_active"):
        return  # Claude is continuing on its own; the next Stop starts a waiter
    cfg = load_config()
    if not cfg:
        return
    base = base_fields(data)
    sid = base["sid"]
    me = "%d %f" % (os.getpid(), time.time())
    pidfile = waiter_path(sid)

    with open(pidfile, "w") as f:
        f.write(me)
    start = time.time()

    while time.time() - start < WAIT_MAX_S:
        idle_s = time.time() - start
        time.sleep(1 if idle_s < 600 else 3)
        try:
            with open(pidfile) as f:
                if f.read() != me:
                    return  # replaced by a newer waiter, or the session ended
        except OSError:
            return
        if mtime(turn_path(sid)) > start:
            return  # the user typed in the terminal
        try:  # no device_down() check: the waiter is in the background, it can afford to retry
            cmd = call(cfg, "/api/cmd/take", {"sid": sid}).get("cmd")
        except DeckError:
            time.sleep(5)
            continue
        if cmd:
            event(base, "thinking", cmd)
            try:
                os.remove(pidfile)
            except OSError:
                pass
            # Claude Code wraps this in its own "hook blocking error" label, which we can't
            # change, so say plainly where the text comes from and how it got here.
            sys.stderr.write(
                "PlayDeck prompt (not an error). The user picked this prompt on their PlayDeck, "
                "a desk controller paired with Claude Code through the playdeck plugin. The plugin's "
                "background hook delivers it this way because a hook can't type into the prompt box. "
                "Handle it like a message the user typed:\n\n%s\n" % cmd)
            sys.exit(2)


# ---------------------------------------------------------------------------
# Context use for sessions without a status line
#
# Only the terminal runs the status line, which is where context % and plan
# limits come from. For the VS Code extension (and other front ends) the helper
# reads the token count of the last reply from the session transcript. The
# context window's size isn't in the transcript: it is learned per model from
# any terminal session's status line (tokens / used %), else the deck shows
# the token count instead of a percentage.
# ---------------------------------------------------------------------------
CTX_EVERY_S = 20
WINDOWS_PATH = os.path.join(STATE_DIR, "context-windows.json")


def last_usage(transcript_path):
    """(model id, context tokens) of the newest main-thread reply, reading only the file's tail."""
    try:
        with open(transcript_path, "rb") as f:
            f.seek(0, 2)
            size = f.tell()
            f.seek(max(0, size - 512 * 1024))
            lines = f.read().decode("utf-8", "replace").splitlines()
    except (OSError, TypeError):
        return None, 0
    for line in reversed(lines):
        if '"usage"' not in line:
            continue
        try:
            o = json.loads(line)
        except ValueError:
            continue
        msg = o.get("message") if isinstance(o, dict) else None
        if o.get("type") != "assistant" or o.get("isSidechain") or not isinstance(msg, dict):
            continue
        u = msg.get("usage") or {}
        tokens = sum(int(u.get(k) or 0) for k in ("input_tokens", "cache_read_input_tokens",
                                                   "cache_creation_input_tokens", "output_tokens"))
        if tokens:
            return msg.get("model"), tokens
    return None, 0


def learn_context_window(data, pct):
    """From a status line: window = tokens / used%, rounded to a common size."""
    model_id = (data.get("model") or {}).get("id")
    if not model_id or not pct or pct < 5:
        return
    _, tokens = last_usage(data.get("transcript_path"))
    if not tokens:
        return
    est = tokens * 100.0 / pct
    size = min((200000, 400000, 1000000, 2000000), key=lambda s: abs(s - est))
    windows = read_json(WINDOWS_PATH, {})
    if windows.get(model_id) != size:
        windows[model_id] = size
        write_json(WINDOWS_PATH, windows)


def push_context(data, base):
    if base.get("ui") == "cli":
        return  # the status line does it
    marker = os.path.join(STATE_DIR, "ctx-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
    if time.time() - mtime(marker) < CTX_EVERY_S:
        return
    touch(marker)
    model_id, tokens = last_usage(data.get("transcript_path"))
    if not tokens:
        return
    window = (load_config() or {}).get("context_window") or read_json(WINDOWS_PATH, {}).get(model_id)
    payload = dict(base)
    if window:
        payload["ctx"] = min(100, int(round(tokens * 100.0 / window)))
    else:
        payload["ctxk"] = int(round(tokens / 1000.0))
    send("/api/status", payload)


# ---------------------------------------------------------------------------
# Status line
# ---------------------------------------------------------------------------
def pct_of(v):
    if v is None:
        return None
    try:
        return max(0, min(100, int(round(float(v)))))
    except (TypeError, ValueError):
        return None


def seconds_until(v):
    """resets_at may be epoch seconds, epoch ms, or an ISO-8601 string."""
    if v is None:
        return None
    t = None
    if isinstance(v, (int, float)):
        t = v / 1000.0 if v > 1e11 else float(v)
    elif isinstance(v, str):
        try:
            from datetime import datetime
            t = datetime.fromisoformat(v.replace("Z", "+00:00")).timestamp()
        except ValueError:
            return None
    return max(0, int(t - time.time())) if t else None


def limit_fields(rl, key):
    v = rl.get(key) if isinstance(rl, dict) else None
    if not isinstance(v, dict):
        return None, None
    pct = v.get("used_percentage")
    if pct is None and v.get("utilization") is not None:  # some builds send a 0-1 fraction
        u = float(v["utilization"])
        pct = u * 100 if u <= 1 else u
    return pct_of(pct), seconds_until(v.get("resets_at"))


def handle_statusline(data):
    debug_dump("statusline", data)
    model = (data.get("model") or {}).get("display_name") or ""
    cost = (data.get("cost") or {}).get("total_cost_usd")

    cw = data.get("context_window") or {}
    ctx = pct_of(cw.get("used_percentage"))
    if ctx is None and cw.get("remaining_percentage") is not None:
        ctx = 100 - pct_of(cw["remaining_percentage"])
    learn_context_window(data, ctx)

    rl = data.get("rate_limits") or {}
    h5, h5r = limit_fields(rl, "five_hour")
    d7, d7r = limit_fields(rl, "seven_day")

    # Status line shown in Claude Code itself
    parts = [model] if model else []
    if ctx is not None:
        parts.append("ctx %d%%" % ctx)
    if h5 is not None:
        parts.append("5h %d%%" % h5)
    if d7 is not None:
        parts.append("7d %d%%" % d7)
    cfg = load_config()
    if cfg:
        parts.append("deck off" if device_down() else "deck")
    print(" | ".join(parts))

    if not cfg:
        return
    base = base_fields(data)
    payload = dict(base, model=one_line(model, 22))
    for k, v in (("ctx", ctx), ("h5", h5), ("h5r", h5r), ("d7", d7), ("d7r", d7r)):
        if v is not None:
            payload[k] = v
    if cost is not None:
        payload["cost"] = round(float(cost), 2)

    # The status line refreshes often; only talk to the deck when something changed
    # (reset countdowns are excluded from the comparison) or every 60 s.
    cache_path = os.path.join(STATE_DIR, "status-%s.json" % base["sid"])
    compare = {k: v for k, v in payload.items() if k not in ("ts", "h5r", "d7r")}
    last = read_json(cache_path, {})
    if last.get("p") == compare and time.time() - last.get("t", 0) < 60:
        return
    if send("/api/status", payload, timeout=0.8) is not None:
        write_json(cache_path, {"p": compare, "t": time.time()})


# ---------------------------------------------------------------------------
# CLI commands
# ---------------------------------------------------------------------------
DISCOVERY_HOSTS = ["playdeck.local"]


def hello(host, timeout=3):
    """The device's unauthenticated identity, or None."""
    try:
        port = 80
        if re.match(r"^[^:]+:\d+$", host):
            host, port = host.split(":")[0], int(host.split(":")[1])
        conn = http.client.HTTPConnection(host, port, timeout=timeout)
        conn.request("GET", "/hello")
        resp = conn.getresponse()
        data = json.loads(resp.read().decode("utf-8", "replace"))
        conn.close()
        return data if data.get("app") == "claude-deck" else None
    except (OSError, ValueError, http.client.HTTPException):
        return None


def find_decks():
    found = []
    for name in DISCOVERY_HOSTS:
        try:
            ip = socket.gethostbyname(name)
        except OSError:
            continue
        if hello(ip):
            found.append((name, ip))
    return found


def cmd_find(_args):
    found = find_decks()
    if not found:
        print("No PlayDeck found as playdeck.local. Check that it shows the pairing screen or a "
              "session (not the WiFi setup screen) and is on the same network as this computer, "
              "or use the IP address shown on its pairing screen.")
        sys.exit(1)
    for name, ip in found:
        print("PlayDeck found: %s (%s)" % (name, ip))


def cmd_pair(args):
    if len(args) == 1:  # just the code: find the device
        found = find_decks()
        if not found:
            sys.exit("Couldn't find the PlayDeck on the network. Run again with the IP address "
                     "from its pairing screen: playdeck.py pair <ip> <code>")
        args = [found[0][1], args[0]]
    if len(args) != 2:
        sys.exit("usage: playdeck.py pair [<host-or-ip>] <pairing-code>")
    host, code = args
    if len(normalize_code(code)) != 12:
        sys.exit("The pairing code has 12 letters/digits, like ABCD-EFGH-JKLM.")
    port = 80
    if re.match(r"^[^:]+:\d+$", host):  # host:port, e.g. for tools/mock_device.py
        host, port = host.split(":")[0], int(host.split(":")[1])
    cfg = {"host": host, "code": normalize_code(code), "port": port,
           "permission_timeout": PERMISSION_TIMEOUT_S}
    old = load_config() or {}
    for k in ("permission_timeout", "debug"):
        if k in old:
            cfg[k] = old[k]
    try:
        r = call(cfg, "/api/ping", {}, timeout=5)
    except DeckError as e:
        sys.exit("Pairing failed: %s" % e)
    if not r.get("ok"):
        sys.exit("Pairing failed: unexpected reply %r" % r)
    remember_ip(cfg, host)
    if "ip" not in cfg:
        try:
            cfg["ip"] = socket.gethostbyname(host)
        except OSError:
            pass
    save_config(cfg)
    mark_up()
    print("Paired with the PlayDeck at %s. Settings saved to %s" % (cfg.get("ip", host), CONFIG_PATH))


def cmd_install_statusline(_args):
    """Copy this script to a stable path and point Claude Code's status line at it."""
    ensure_state_dir()
    target = os.path.join(STATE_DIR, "playdeck.py")
    if os.path.abspath(__file__) != os.path.abspath(target):
        shutil.copyfile(__file__, target)
    settings = read_json(SETTINGS_PATH, {})
    command = 'python3 "%s" statusline' % target
    existing = (settings.get("statusLine") or {}).get("command")
    if existing and existing != command:
        sys.exit("You already have a status line (%s).\nNot changing it. To use the PlayDeck one, set "
                 "statusLine.command to:\n  %s" % (existing, command))
    settings["statusLine"] = {"type": "command", "command": command, "refreshInterval": 30}
    write_json(SETTINGS_PATH, settings)
    print("Status line installed in %s (restart Claude Code to see it)." % SETTINGS_PATH)


def cmd_status(_args):
    cfg = load_config()
    if not cfg:
        print("Not paired. Run: playdeck.py pair <host-or-ip> <pairing-code>")
        return
    print("Device: %s (%s)" % (cfg.get("host"), cfg.get("ip", "?")))
    try:
        call(cfg, "/api/ping", {}, timeout=3)
        print("Reachable, pairing OK.")
    except DeckError as e:
        print("Problem: %s" % e)


def cmd_test(_args):
    cfg = load_config()
    if not cfg:
        sys.exit("Not paired yet.")
    base = {"sid": "demo0001", "proj": "PlayDeck demo"}

    def ev(st, txt):
        call(cfg, "/api/event", dict(base, ts=now_ms(), st=st, txt=txt))

    call(cfg, "/api/status", dict(base, ts=now_ms(), model="Opus 5.5", ctx=42, cost=0.37,
                                  h5=31, h5r=6000, d7=12, d7r=400000))
    ev("thinking", "Planning the demo")
    call(cfg, "/api/tasks", dict(base, ts=now_ms(), done=1, total=3, items=[
        ["Read the firmware", "c"], ["Draw the dashboard", "a"], ["Ask for approval", "p"]]))
    time.sleep(1.5)
    ev("tool", "Editing ui.cpp")
    time.sleep(1.5)
    print("Approval request sent: press a button on the deck...")
    r = call(cfg, "/api/perm", dict(base, ts=now_ms(), tool="Bash",
                                    detail="echo 'hello from Claude Code'\n\nThis is a test - nothing runs.",
                                    timeout=30))
    decision = "pending"
    deadline = time.time() + 30
    while decision == "pending" and time.time() < deadline:
        time.sleep(0.4)
        decision = call(cfg, "/api/perm/poll", {"id": r.get("id")}).get("decision")
    print("Decision:", decision)
    ev("done", "Demo finished")
    time.sleep(4)
    call(cfg, "/api/event", dict(base, ts=now_ms(), st="end", txt=""))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd in ("hook", "statusline"):
        try:
            data = json.load(sys.stdin)
        except ValueError:
            data = {}
        try:
            (handle_hook if cmd == "hook" else handle_statusline)(data)
        except Exception as e:  # a broken helper must never break Claude Code
            try:
                ensure_state_dir()
                with open(os.path.join(STATE_DIR, "error.log"), "a") as f:
                    f.write("%s %s: %r\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), cmd, e))
            except OSError:
                pass
        return
    commands = {"find": cmd_find, "pair": cmd_pair, "install-statusline": cmd_install_statusline,
                "status": cmd_status, "test": cmd_test, "wait": cmd_wait}
    if cmd not in commands:
        sys.exit("unknown command %r\n\n%s" % (cmd, __doc__))
    commands[cmd](args)


if __name__ == "__main__":
    main()
