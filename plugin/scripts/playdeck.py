#!/usr/bin/env python3
"""PlayDeck helper for Claude Code and other coding assistants.

Claude Code runs this from hooks and from the status line; it forwards what
Claude is doing to a PlayDeck on the local network and, for permission
requests, waits for the Allow / Deny buttons. The folder deck_agents next to this
file does the same for the other assistants.

    playdeck.py setup [<name>...] [[<host-or-ip>] <code>]
                                                   find the deck, pair, say hello, and connect the assistants named
    playdeck.py find                               look for a PlayDeck on the network
    playdeck.py pair [<host-or-ip>] <pairing-code> pair with a device (finds it when no host is given)
    playdeck.py install-statusline                 add the status line to ~/.claude/settings.json
    playdeck.py ping                               say hello on the deck, or explain what is wrong
    playdeck.py test                               send a short demo to the device
    playdeck.py status                             show the saved pairing
    playdeck.py agents                             list the assistants on this computer and which are connected
    playdeck.py connect <name>... | all            show another assistant on the deck too (codex, opencode, copilot,
                                                   cursor or grok, antigravity)
    playdeck.py disconnect <name>...               undo connect
    playdeck.py hook                               (called by Claude Code hooks)
    playdeck.py wait                               (background hook: delivers commands sent from the deck)
    playdeck.py statusline                         (called by Claude Code's status line)
    playdeck.py hook --agent <name>                (called by another assistant's hooks)
    playdeck.py listen                             (background: delivers deck prompts to assistants without "wait")
    playdeck.py bridge --agent <name>              (background: talks to an assistant's own plugin over stdin/stdout)

Standard library only, for macOS, Linux and Windows; works with the Python 3.9 that
ships with macOS. run.sh and run.ps1 next to this file find Python and start it.

Protocol: every request is a POST with a JSON body, signed with
HMAC-SHA256(pairing code, "POST\\n" + path + "\\n" + nonce + "\\n" + body).
The device signs its replies with HMAC(code, "RESP\\n" + nonce + "\\n" + body),
so a reply that doesn't verify is ignored. The code never leaves the computer.
"""

import hashlib
import hmac
import glob
import http.client
import json
import os
import re
import secrets
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import unicodedata

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import deck_agents  # noqa: E402  (the other assistants; next to this file)

VERSION = "0.5.0"  # the plugin's; tests check that they match
HOME = os.path.expanduser("~")
STATE_DIR = os.environ.get("PLAYDECK_HOME", os.path.join(HOME, ".claude", "playdeck"))
HELPER_DIR = os.path.join(STATE_DIR, "helper")  # the copy that the other assistants run
CONFIG_PATH = os.path.join(STATE_DIR, "config.json")
DOWN_PATH = os.path.join(STATE_DIR, "down-until")
PROBLEM_PATH = os.path.join(STATE_DIR, "problem.json")  # why the paired deck can't be used
LOOKUP_PATH = os.path.join(STATE_DIR, "last-lookup")
SETTINGS_PATH = os.path.join(os.environ.get("CLAUDE_CONFIG_DIR") or os.path.join(HOME, ".claude"), "settings.json")

DECK_NAME = "playdeck.local"
LOOKUP_EVERY_S = 30        # how often hooks may search the network for a deck that moved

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
    return read_json(CONFIG_PATH, None)


def save_config(cfg):
    write_json(CONFIG_PATH, cfg, indent=2, private=True)


def read_json(path, default):
    try:
        with open(path, encoding="utf-8-sig") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def write_json(path, data, indent=None, private=False):
    ensure_state_dir()
    tmp = "%s.%d.tmp" % (path, os.getpid())
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600 if private else 0o644)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=indent, ensure_ascii=indent is None)
        if indent:
            f.write("\n")
    replace_file(tmp, path)


def replace_file(tmp, path):
    """os.replace; Windows refuses while another process has the file open, so try again."""
    for attempt in range(10):
        try:
            return os.replace(tmp, path)
        except PermissionError:
            if attempt == 9:
                remove(tmp)
                raise
            time.sleep(0.05)


def remove(path):
    try:
        os.remove(path)
    except OSError:
        pass


def read_stdin_json():
    """Claude Code sends UTF-8; Windows would decode stdin with its own code page."""
    try:
        return json.loads(sys.stdin.buffer.read().decode("utf-8", "replace"))
    except ValueError:
        return {}


def debug_dump(name, data):
    """With PLAYDECK_DEBUG=1, keep the raw input Claude Code sent us."""
    if os.environ.get("PLAYDECK_DEBUG") or (load_config() or {}).get("debug"):
        write_json(os.path.join(STATE_DIR, "debug-%s.json" % name), data)


def log_error(where, e):
    try:
        ensure_state_dir()
        with open(os.path.join(STATE_DIR, "error.log"), "a", encoding="utf-8") as f:
            f.write("%s %s: %r\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), where, e))
    except OSError:
        pass


# ---------------------------------------------------------------------------
# Transport
# ---------------------------------------------------------------------------
class DeckError(Exception):
    pass


class CodeRejected(DeckError):
    """A PlayDeck answered, but it has another pairing code."""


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
    remove(DOWN_PATH)
    remove(PROBLEM_PATH)


# ---------------------------------------------------------------------------
# Finding the deck on the network
#
# The deck answers to playdeck.local (mDNS). Asking for it ourselves works without a
# system resolver for .local names, which many Linux installs lack, and has a short
# timeout. The system resolver is the fallback.
# ---------------------------------------------------------------------------
def local_addresses():
    """This computer's IPv4 addresses: with a VPN or virtual adapters the question has to
    go out on each, or it may never reach the WiFi network."""
    found = []
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.0.2.1", 9))  # sends nothing; picks the default route's address
            found.append(s.getsockname()[0])
    except OSError:
        pass
    if sys.platform == "win32":  # elsewhere this can be a slow DNS lookup
        try:
            found += socket.gethostbyname_ex(socket.gethostname())[2]
        except OSError:
            pass
    return [ip for ip in dict.fromkeys(found) if not ip.startswith("127.")]


def skip_name(data, pos):
    while data[pos]:
        if data[pos] & 0xC0:  # pointer to an earlier name
            return pos + 2
        pos += data[pos] + 1
    return pos + 1


def parse_mdns(data, name):
    """The IPv4 address for name in an mDNS reply, or None."""
    try:
        _, flags, questions, answers = struct.unpack(">HHHH", data[:8])
        if not flags & 0x8000 or name.split(".")[0].lower().encode() not in data.lower():
            return None
        pos = 12
        for _ in range(questions):
            pos = skip_name(data, pos) + 4
        for _ in range(answers):
            pos = skip_name(data, pos)
            kind, _, _, size = struct.unpack(">HHIH", data[pos:pos + 10])
            pos += 10
            if kind == 1 and size == 4:
                return socket.inet_ntoa(data[pos:pos + 4])
            pos += size
    except (IndexError, struct.error, OSError):
        pass
    return None


def mdns_lookup(name, timeout=1.5):
    labels = b"".join(bytes([len(p)]) + p.encode() for p in name.split("."))
    query = struct.pack(">6H", 0, 0, 1, 0, 0, 0) + labels + b"\0" + struct.pack(">HH", 1, 0x8001)
    socks = []
    try:
        for ip in local_addresses():
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            socks.append(s)
            try:
                s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 255)
                s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(ip))
                s.bind((ip, 0))
            except OSError:
                pass
        end = time.time() + timeout
        ask_again = 0
        while socks and time.time() < end:
            if time.time() >= ask_again:  # UDP gets lost, more so on WiFi
                ask_again = time.time() + 0.5
                for s in socks:
                    try:
                        s.sendto(query, ("224.0.0.251", 5353))
                    except OSError:
                        pass
            for s in select.select(socks, [], [], 0.1)[0]:
                try:
                    ip = parse_mdns(s.recv(4096), name)
                except OSError:
                    continue
                if ip:
                    return ip
    except OSError:
        pass
    finally:
        for s in socks:
            s.close()
    return None


def system_lookup(name, timeout=2):
    """gethostbyname, given up on after a while: for .local it can block for many seconds."""
    result = []

    def run():
        try:
            result.append(socket.gethostbyname(name))
        except (OSError, UnicodeError):
            pass

    t = threading.Thread(target=run, daemon=True)
    t.start()
    t.join(timeout)
    return result[0] if result else None


def is_ip(host):
    return bool(re.match(r"^\d+\.\d+\.\d+\.\d+$", host or ""))


def resolve(name):
    if is_ip(name):
        return name
    return (mdns_lookup(name) if name.endswith(".local") else None) or system_lookup(name)


def deck_addresses(cfg, search):
    """Addresses to try, best first. The router can give the deck a new one at any time, so
    when the last known address fails, look it up by name; hooks do that only now and then."""
    tried = set()
    if cfg.get("ip"):
        tried.add(cfg["ip"])
        yield cfg["ip"]
    names = [cfg.get("host")]
    if cfg.get("port", 80) == 80:  # another port is the simulator, not a deck
        names.append(DECK_NAME)
    if not search and cfg.get("ip"):
        if time.time() - mtime(LOOKUP_PATH) < LOOKUP_EVERY_S:
            return
        touch(LOOKUP_PATH)
    for name in dict.fromkeys(n for n in names if n):
        ip = resolve(name)
        if ip and ip not in tried:
            tried.add(ip)
            yield ip


def call(cfg, path, payload, timeout=EVENT_TIMEOUT_S, search=False):
    """Signed POST to the device. Returns the verified JSON reply or raises DeckError.
    search: look the deck up by name even if that was done a moment ago."""
    key = normalize_code(cfg["code"]).encode()
    body = json.dumps(payload, separators=(",", ":"), ensure_ascii=True)
    port = cfg.get("port", 80)
    error = None
    for ip in deck_addresses(cfg, search):
        nonce = secrets.token_hex(16)
        sig = hmac.new(key, ("POST\n%s\n%s\n%s" % (path, nonce, body)).encode(), hashlib.sha256).hexdigest()
        try:
            conn = http.client.HTTPConnection(ip, port, timeout=timeout)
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
            error = error or DeckError("cannot reach the device (%s)" % e)
            continue
        # Something else may have the deck's old address by now: try the next one
        if resp.status == 401:
            if hello("%s:%d" % (ip, port), timeout):
                error = CodeRejected("the device rejected the pairing code")
            continue
        expect = hmac.new(key, ("RESP\n%s\n%s" % (nonce, raw)).encode(), hashlib.sha256).hexdigest()
        if not hmac.compare_digest(expect.encode(), rsig.lower().encode("utf-8", "replace")):
            if not isinstance(error, CodeRejected):
                error = DeckError("reply from %s was not signed by the paired device" % ip)
            continue
        if ip != cfg.get("ip"):
            remember_ip(cfg, ip)
        try:
            return json.loads(raw)
        except ValueError:
            raise DeckError("bad reply: %r" % raw[:200])
    error = error or DeckError("cannot find the device on the network")
    if isinstance(error, CodeRejected):
        note_rejected(cfg)
    raise error


def remember_ip(cfg, ip):
    """Keep the deck's new address. Only that: the deck may have been paired again since
    this process read the config."""
    cfg["ip"] = ip
    saved = load_config()
    if saved and saved.get("code") == cfg.get("code") and saved.get("ip") != ip:
        saved["ip"] = ip
        save_config(saved)


def note_rejected(cfg):
    saved = load_config()
    if saved and saved.get("code") == cfg.get("code") and not os.path.exists(PROBLEM_PATH):
        write_json(PROBLEM_PATH, {"problem": "code"})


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


def tell_user_once(sid):
    """A deck that is switched off is normal, but a rejected code never fixes itself: say
    so in Claude, once per session. Async hook output reaches Claude, not the user, so it
    asks Claude to pass it on."""
    problem = read_json(PROBLEM_PATH, None)
    if not isinstance(problem, dict) or sid in problem.get("told", []):
        return
    problem["told"] = (problem.get("told") or [])[-20:] + [sid]
    write_json(PROBLEM_PATH, problem)
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "UserPromptSubmit", "additionalContext":
          "From the playdeck plugin: the user's PlayDeck is on the network but rejects this computer's pairing "
          "code (it was reset or re-flashed), so it shows nothing from Claude Code. Mention this to the user in "
          "one sentence and say that /playdeck:setup reconnects it."}}))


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

    if name == "apply_patch":
        files = re.findall(r"^\*\*\* (?:Add|Update|Delete) File: (.+)$", inp.get("command", ""), re.M)
        more = " +%d" % (len(files) - 1) if len(files) > 1 else ""
        return "Editing " + (os.path.basename(files[0]) if files else "files") + more, inp.get("command", "")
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
def foreign_host(data):
    """True when another assistant runs these hooks. Grok Build (Cursor) and Copilot load Claude
    Code's hooks too, and would show up on the deck as Claude. Their variables can also reach a
    real Claude Code started in their terminal, but only Claude Code sets its own entrypoint."""
    if data.get("cursor_version"):
        return True
    return (not os.environ.get("CLAUDE_CODE_ENTRYPOINT")
            and any(os.environ.get(v) for v in ("CURSOR_VERSION", "GROK_SESSION_ID", "COPILOT_PLUGIN_ROOT")))


def now_ms():
    return int(time.time() * 1000)


TITLE_TAIL = 4 * 1024 * 1024


def session_title(transcript_path):
    """The chat's name as Claude Code lists it: the user's own (/rename), else the one Claude gave
    it after the first prompt, else "". Claude Code repeats it in the transcript as that grows, so
    the file's tail nearly always has it."""
    try:
        with open(transcript_path, "rb") as f:
            size = f.seek(0, 2)
            f.seek(max(0, size - TITLE_TAIL))
            title = find_title(f.read())
            if not title and size > TITLE_TAIL:
                f.seek(0)
                title = find_title(f.read())
            return title
    except (OSError, TypeError):
        return ""


def find_title(raw):
    for kind, key in ((b"custom-title", "customTitle"), (b"ai-title", "aiTitle")):
        end = len(raw)
        while True:
            at = raw.rfind(b'"%s"' % kind, 0, end)
            if at < 0:
                break
            start = raw.rfind(b"\n", 0, at) + 1
            stop = raw.find(b"\n", at)
            end = start
            try:
                o = json.loads(raw[start:stop if stop >= 0 else len(raw)].decode("utf-8", "replace"))
            except ValueError:
                continue  # cut off, or still being written
            if isinstance(o, dict) and o.get("type") == kind.decode() and o.get(key):
                return str(o[key])
    return ""


def base_fields(data):
    sid = str(data.get("session_id", "unknown"))[:8]
    # "proj" is the name the deck shows: the chat's, or the folder's until the chat has one
    proj = (one_line(session_title(data.get("transcript_path")), 26)
            or one_line(os.path.basename(data.get("cwd") or ""), 26) or "Claude Code")
    # ts doubles as the deck's clock source; tz is the local UTC offset in seconds
    tz = int(time.localtime().tm_gmtoff or 0)
    # The VS Code extension and the terminal use different voice keys (see push_prompts)
    # and the desktop app uses the same one as VS Code. A terminal must never get that key:
    # outside macOS it's Ctrl+D, which exits Claude Code there.
    entrypoint = os.environ.get("CLAUDE_CODE_ENTRYPOINT", "")
    ui = "vscode" if "vscode" in entrypoint or "desktop" in entrypoint else "cli"
    return {"sid": sid, "ts": now_ms(), "tz": tz, "proj": proj, "ui": ui}


def event(base, state, text):
    send("/api/event", dict(base, st=state, txt=one_line(text, 118)))


# When the user answers in the terminal or VS Code instead of on the deck, Claude Code leaves
# the PermissionRequest hook running and tells nobody. So each waiting approval has a note
# here, and the hooks that show it's settled take it off the deck (clear_approvals).
def approval_key(data):
    call_ = json.dumps([data.get("tool_name"), data.get("tool_input")], sort_keys=True)
    return hashlib.sha256(call_.encode("utf-8", "replace")).hexdigest()


def approval_prefix(sid):
    return "approval-%s-" % re.sub(r"[^A-Za-z0-9_-]", "", sid)


def clear_approvals(data, sid, name):
    if name in ("PostToolUse", "PostToolUseFailure"):
        settled = "call"  # that call ran, so it was allowed
    elif name in ("PostToolBatch", "Stop", "StopFailure", "Interrupt"):
        settled = "agent"  # nothing this agent asked for is open; a subagent's request may be
    elif name == "SessionEnd":
        settled = "session"
    else:
        return
    try:
        found = sorted(f for f in os.listdir(STATE_DIR) if f.startswith(approval_prefix(sid)) and f.endswith(".json"))
    except OSError:
        return
    for f in found:
        path = os.path.join(STATE_DIR, f)
        note = read_json(path, None)
        if not isinstance(note, dict):
            continue  # just answered
        if settled != "session" and note.get("agent") != (data.get("agent_id") or ""):
            continue
        if settled == "call" and note.get("key") != approval_key(data):
            continue
        remove(path)
        send("/api/perm/cancel", {"id": note.get("id")})
        if settled == "call":
            return  # the same command can be waiting twice


def ask_deck(data, base, timeout, always, note="", settled=None):
    """Blocking: show the request on the deck and wait for a button. Returns allow, always, deny or
    defer, or something else when nobody answered there. settled: tells if it was answered on the
    computer meanwhile."""
    cfg = load_config()
    _, detail = describe_tool(data.get("tool_name", ""), data.get("tool_input") or {}, data.get("cwd", ""))
    if note:
        detail = "%s\n\n%s" % (detail, note)
    try:
        r = call(cfg, "/api/perm", dict(base, tool=one_line(data.get("tool_name", "").replace("mcp__", ""), 26),
                                       detail=ascii_text(detail, 630), timeout=timeout, always=always))
    except DeckError:
        mark_down()
        return None
    pid = r.get("id")
    if not pid:
        return None  # deck busy

    path = os.path.join(STATE_DIR, "%s%d-%d.json" % (approval_prefix(base["sid"]), now_ms(), os.getpid()))
    decision = "pending"
    try:
        write_json(path, {"id": pid, "agent": data.get("agent_id") or "", "key": approval_key(data)})
        decision = wait_for_decision(cfg, pid, timeout, settled)
    finally:  # also when the assistant stops this hook (see main)
        remove(path)
        if decision == "pending":
            try:
                call(cfg, "/api/perm/cancel", {"id": pid})
            except DeckError:
                pass
    return decision


def handle_permission(data, base):
    """Blocking: ask the deck, wait for a button, print Claude Code's decision JSON."""
    cfg = load_config()
    if not cfg or device_down():
        return  # no output = normal terminal prompt
    if data.get("tool_name", "") in TERMINAL_ONLY_TOOLS:
        event(base, "waiting", "Question waiting in the terminal")
        return

    # "Allow for session" is offered only when Claude Code has a rule to suggest
    suggestions = [s for s in (data.get("permission_suggestions") or [])
                   if isinstance(s, dict) and s.get("type") == "addRules"]
    decision = ask_deck(data, base, int(cfg.get("permission_timeout", PERMISSION_TIMEOUT_S)), bool(suggestions))
    if decision == "allow":
        out = {"behavior": "allow"}
    elif decision == "always" and suggestions:
        # Same as the terminal's "don't ask again", but only for this session
        out = {"behavior": "allow",
               "updatedPermissions": [dict(s, destination="session") for s in suggestions]}
    elif decision == "deny":
        out = {"behavior": "deny", "message": "Denied on the PlayDeck."}
    else:
        return  # no answer, "terminal", or already settled: Claude Code's own prompt decides
    print(json.dumps({"hookSpecificOutput": {"hookEventName": "PermissionRequest", "decision": out}}))


def wait_for_decision(cfg, pid, timeout, settled=None):
    """The deck's answer: "pending" if there was none in time, "gone" if the deck is."""
    deadline = time.time() + timeout
    failures = 0
    while time.time() < deadline:
        time.sleep(0.4)
        if settled and settled():
            return "pending"  # and off the deck with it
        try:
            decision = call(cfg, "/api/perm/poll", {"id": pid}).get("decision", "gone")
            failures = 0
        except DeckError:
            failures += 1
            if failures >= 5:
                return "gone"  # lost the device: fall back to the terminal
            continue
        if decision != "pending":
            return decision
    return "pending"


def handle_hook(data):
    if foreign_host(data):
        return
    debug_dump("hook-" + data.get("hook_event_name", ""), data)
    handle_event(data, base_fields(data))


def handle_event(data, base, agent=None):
    """One step of a session, in the shape of Claude Code's hooks. agent: the module in
    deck_agents that translated it, None for Claude Code itself."""
    name = data.get("hook_event_name", "")
    tool = data.get("tool_name", "")
    inp = data.get("tool_input") or {}
    cwd = data.get("cwd", "")

    clear_approvals(data, base["sid"], name)
    if name == "PermissionRequest":
        agent.handle_permission(sys.modules[__name__], data, base) if agent else handle_permission(data, base)
    elif name == "SessionStart":
        if not agent:
            refresh_copy()
        event(base, "idle", "Session %s" % (data.get("source") or "started"))
        push_prompts()
        deck_agents.push(sys.modules[__name__])
        push_project_prompts(data, base)
    elif name == "UserPromptSubmit":
        touch(turn_path(base["sid"]))  # a running waiter steps aside for this turn
        event(base, "thinking", data.get("prompt") or "Thinking...")
        if not agent:
            tell_user_once(base["sid"])
    elif name == "PreToolUse":
        if tool in ("TodoWrite",):
            update_tasks(base["sid"], base, tool, inp, None)
        activity, _ = describe_tool(tool, inp, cwd)
        event(base, "tool", activity)
    elif name in ("PostToolUse", "PostToolUseFailure"):
        push_usage(data, base, agent)
        if tool in ("TaskCreate", "TaskUpdate"):
            update_tasks(base["sid"], base, tool, inp, data.get("tool_response"))
        activity, _ = describe_tool(tool, inp, cwd)
        event(base, "thinking", ("Failed: " if name == "PostToolUseFailure" else "") + activity)
    elif name == "Notification":
        event(base, "waiting", data.get("message") or "%s needs your input" % (agent.NAME if agent else "Claude"))
    elif name == "PreCompact":
        event(base, "thinking", "Compacting the conversation...")
    elif name == "Stop":
        touch_ctx = os.path.join(STATE_DIR, "ctx-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
        try:
            os.remove(touch_ctx)  # always refresh at the end of a turn
        except OSError:
            pass
        push_usage(data, base, agent)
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
                     proj_marker, deck_agents.allowed_path(sys.modules[__name__], base["sid"])):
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
# and a waiter stops taking commands when the user starts a turn in the terminal (the
# Stop hook at the end of that turn starts the next waiter). Until then it only
# pings, so the deck's status screen can tell a busy Claude from a lost connection.
# ---------------------------------------------------------------------------
WAIT_MAX_S = 23 * 3600
BUSY_PING_S = 5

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


def one_off_run():
    """True for `claude -p` and Agent SDK programs. They wait for background hooks before
    they exit, so a waiter would keep them from ever finishing."""
    if os.environ.get("CLAUDE_CODE_ENTRYPOINT", "").startswith("sdk"):
        return True
    if sys.platform == "win32":
        return False
    # Started from inside another Claude session, it inherits that one's entrypoint
    try:
        parent = subprocess.run(["ps", "-o", "command=", "-p", str(os.getppid())], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=5).stdout.decode("utf-8", "replace")
    except (OSError, subprocess.SubprocessError):
        return False
    program, _, options = parent.partition(" -")
    return "claude" in program and any(o in ("-p", "--print") for o in ("-" + options).split())


def cmd_wait(_args):
    data = read_stdin_json()
    if data.get("stop_hook_active"):
        return  # Claude is continuing on its own; the next Stop starts a waiter
    if not load_config() or foreign_host(data) or one_off_run():
        return
    sid = base_fields(data)["sid"]
    me = "%d %f" % (os.getpid(), time.time())
    pidfile = waiter_path(sid)

    with open(pidfile, "w") as f:
        f.write(me)
    start = time.time()
    parent = os.getppid()
    pinged = 0
    has_statusline = os.environ.get("CLAUDE_CODE_ENTRYPOINT", "cli") == "cli"
    limits_sent = 0

    while time.time() - start < WAIT_MAX_S:
        idle_s = time.time() - start
        time.sleep(1 if idle_s < 600 else 3)
        if os.getppid() != parent:
            return  # Claude Code is gone without a SessionEnd: don't keep its session alive
        try:
            with open(pidfile) as f:
                if f.read() != me:
                    return  # replaced by a newer waiter, or the session ended
        except OSError:
            return
        cfg = load_config()  # each time: the deck may have been paired again
        if not cfg:
            return
        try:  # no device_down() check: the waiter is in the background, it can afford to retry
            busy = mtime(turn_path(sid)) > start  # the user typed in the terminal
            if not has_statusline and time.time() - limits_sent > (LIMITS_BUSY_S if busy else LIMITS_IDLE_S):
                limits_sent = time.time()
                push_limits(base_fields(data))  # the chat may have got its name meanwhile
            if busy:
                if time.time() - pinged >= BUSY_PING_S:
                    call(cfg, "/api/ping", {"sid": sid})
                    pinged = time.time()
                continue
            r = call(cfg, "/api/cmd/take", {"sid": sid})
            if r.get("known") is False:  # the deck restarted
                call(cfg, "/api/event", dict(base_fields(data), st="idle", txt="Session open"))
                limits_sent = 0
            cmd = r.get("cmd")
        except DeckError as e:
            time.sleep(30 if isinstance(e, CodeRejected) else 5)
            continue
        if cmd:
            event(base_fields(data), "thinking", cmd)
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


def push_usage(data, base, agent):
    if agent:
        agent.push_usage(sys.modules[__name__], data, base)
    else:
        push_context(data, base)


def push_context(data, base):
    if base.get("ui") == "cli":
        return  # the status line does it
    if data.get("agent_id"):
        return  # a subagent has a context of its own
    marker = os.path.join(STATE_DIR, "ctx-%s" % re.sub(r"[^A-Za-z0-9_-]", "", base["sid"]))
    if time.time() - mtime(marker) < CTX_EVERY_S:
        return
    touch(marker)
    model_id, tokens = last_usage(data.get("transcript_path"))
    if not tokens:
        return
    window = ((load_config() or {}).get("context_window")
              or (data.get("context_window") or {}).get("context_window_size")  # Claude Code 2.1.345 and newer
              or read_json(WINDOWS_PATH, {}).get(model_id))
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


# VS Code and the desktop app don't run status lines, so there the waiter asks Claude Code
# itself: `claude -p /usage` uses no model turn and refreshes the plan limits that Claude
# Code keeps in .claude.json.
LIMITS_BUSY_S = 300
LIMITS_IDLE_S = 1800


def cached_limits():
    """(age in seconds, {"five_hour": {...}, "seven_day": {...}}) as Claude Code last saw them."""
    folder = os.environ.get("CLAUDE_CONFIG_DIR") or os.path.expanduser("~")
    data = read_json(os.path.join(folder, ".claude.json"), {})
    cached = (data.get("cachedUsageUtilization") if isinstance(data, dict) else None) or {}
    try:
        return time.time() - cached["fetchedAtMs"] / 1000.0, cached["utilization"]
    except (KeyError, TypeError):
        return None, {}


def find_claude():
    """Path of Claude Code. Hooks aren't told it, and with only VS Code it isn't on PATH."""
    parent = ""
    try:  # it started this hook
        if sys.platform.startswith("linux"):
            parent = os.readlink("/proc/%d/exe" % os.getppid())
        elif sys.platform != "win32":
            parent = subprocess.run(["ps", "-o", "comm=", "-p", str(os.getppid())], stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, timeout=5).stdout.decode("utf-8", "replace").strip()
    except (OSError, subprocess.SubprocessError):
        pass
    if os.path.basename(parent) == "claude" and os.path.isfile(parent):
        return parent
    found = os.environ.get("CLAUDE_CODE_EXECPATH") or shutil.which("claude")
    if found:
        return found
    in_editors = glob.glob(os.path.join(HOME, ".*", "extensions", "anthropic.claude-code-*", "resources",
                                        "native-binary", "claude.exe" if sys.platform == "win32" else "claude"))
    return max(in_editors, key=mtime) if in_editors else None


def push_limits(base):
    age, _ = cached_limits()
    if age is None or age > 60:
        claude = find_claude()
        if not claude:
            return
        try:
            subprocess.run([claude, "-p", "/usage", "--output-format", "json", "--no-session-persistence",
                            "--strict-mcp-config", "--settings", '{"disableAllHooks":true}'],
                           cwd=STATE_DIR, timeout=30, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except (OSError, subprocess.SubprocessError):
            return
    age, limits = cached_limits()
    if age is None or age > LIMITS_IDLE_S or not isinstance(limits, dict):
        return  # an API key, for example, has no plan limits
    payload = dict(base, ts=now_ms())
    for window, key in (("five_hour", "h5"), ("seven_day", "d7")):
        v = limits.get(window)
        if isinstance(v, dict) and pct_of(v.get("utilization")) is not None:
            payload[key] = pct_of(v["utilization"])  # already 0-100 here
            left = seconds_until(v.get("resets_at"))
            if left is not None:
                payload[key + "r"] = left
    if "h5" in payload or "d7" in payload:
        send("/api/status", payload)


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
        if os.path.exists(PROBLEM_PATH):
            parts.append("deck: run /playdeck:setup")
        else:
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
NOT_PAIRED = "Not paired. Run /playdeck:setup in Claude Code, or `playdeck.py setup` in a terminal."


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


def find_deck():
    """The deck's IP address, or None."""
    for ip in dict.fromkeys([resolve(DECK_NAME), (load_config() or {}).get("ip")]):
        if ip and hello(ip):
            return ip
    return None


def not_found_help():
    text = ("No PlayDeck found on this network. Check that it shows a pairing code or a session (not the "
            "WiFi setup screen) and is on the same network as this computer, not a guest network.")
    if sys.platform == "darwin":
        text += (" On a Mac, also allow the app Claude Code runs in (Terminal, VS Code, ...) under System "
                 "Settings > Privacy & Security > Local Network.")
    elif sys.platform.startswith("linux") and "microsoft" in os.uname().release.lower():
        text += " WSL usually can't search the WiFi network, so the address is needed here."
    return text + " Or use the IP address shown on its screen (hold the knob for 3 seconds)."


def cmd_find(_args):
    ip = find_deck()
    if not ip:
        sys.exit(not_found_help())
    print("PlayDeck found: %s (%s)" % (DECK_NAME, ip))


# --- The pairing code over USB ---------------------------------------------
#
# Plugged into this computer, the deck tells its address and pairing code over its USB
# serial port ("pair", see serialCommand() in the firmware), so nobody has to type it.
USB_VID, USB_PID = 0x303A, 0x1001  # any ESP32-S3 has these; only a deck answers "pair"
PAIR_REPLY = re.compile(r"^pair (\S*) ((?:[A-Z2-9]{4}-){2}[A-Z2-9]{4}) \(", re.M)


def usb_ports():
    if sys.platform == "darwin":
        import plistlib
        raw = subprocess.run(["ioreg", "-a", "-r", "-c", "IOUSBHostDevice", "-l"],
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=10).stdout
        ports = []

        def walk(node, ours):
            if "idVendor" in node:
                ours = node["idVendor"] == USB_VID and node.get("idProduct") == USB_PID
            if ours and node.get("IOCalloutDevice"):
                ports.append(node["IOCalloutDevice"])
            for child in node.get("IORegistryEntryChildren", []):
                walk(child, ours)

        for root in plistlib.loads(raw) if raw else []:
            walk(root, False)
        return list(dict.fromkeys(ports))
    if sys.platform == "win32":
        import winreg
        ports = []
        present = set()
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM") as k:
                for i in range(winreg.QueryInfoKey(k)[1]):
                    present.add(winreg.EnumValue(k, i)[1])
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Enum\USB") as usb:
                for i in range(winreg.QueryInfoKey(usb)[0]):
                    dev = winreg.EnumKey(usb, i)
                    if not dev.upper().startswith("VID_%04X&PID_%04X" % (USB_VID, USB_PID)):
                        continue
                    with winreg.OpenKey(usb, dev) as d:
                        for j in range(winreg.QueryInfoKey(d)[0]):
                            try:
                                with winreg.OpenKey(d, winreg.EnumKey(d, j) + r"\Device Parameters") as params:
                                    port = winreg.QueryValueEx(params, "PortName")[0]
                            except OSError:
                                continue  # the keyboard half of the deck has no port
                            if port in present:
                                ports.append(port)
        except OSError:
            pass
        return list(dict.fromkeys(ports))
    ports = []
    for tty in sorted(glob.glob("/sys/class/tty/ttyACM*")):
        usb = os.path.dirname(os.path.realpath(os.path.join(tty, "device")))
        try:
            ids = []
            for name in ("idVendor", "idProduct"):
                with open(os.path.join(usb, name)) as f:
                    ids.append(int(f.read(), 16))
        except (OSError, ValueError):
            continue
        if ids == [USB_VID, USB_PID]:
            ports.append("/dev/" + os.path.basename(tty))
    return ports


def ask_serial_posix(port, line, done, timeout):
    import termios
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attr = termios.tcgetattr(fd)
        attr[0] = attr[1] = attr[3] = 0  # raw: no echo, no line editing, no translation
        attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attr[4] = attr[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attr)
        time.sleep(0.3)
        os.write(fd, line)
        out = b""
        end = time.time() + timeout
        while time.time() < end and not done(out):
            if select.select([fd], [], [], 0.1)[0]:
                out += os.read(fd, 4096)
        return out
    finally:
        os.close(fd)


def ask_serial_windows(port, line, done, timeout):
    import ctypes
    from ctypes import wintypes

    class DCB(ctypes.Structure):
        _fields_ = [("DCBlength", wintypes.DWORD), ("BaudRate", wintypes.DWORD), ("flags", wintypes.DWORD),
                    ("wReserved", wintypes.WORD), ("XonLim", wintypes.WORD), ("XoffLim", wintypes.WORD),
                    ("ByteSize", ctypes.c_ubyte), ("Parity", ctypes.c_ubyte), ("StopBits", ctypes.c_ubyte),
                    ("chars", ctypes.c_char * 5), ("wReserved1", wintypes.WORD)]

    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = wintypes.HANDLE
    k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                              wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    for fn in (k.ReadFile, k.WriteFile):
        fn.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.DWORD,
                       ctypes.POINTER(wintypes.DWORD), wintypes.LPVOID]
    k.BuildCommDCBW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(DCB)]
    k.GetCommState.argtypes = k.SetCommState.argtypes = [wintypes.HANDLE, ctypes.POINTER(DCB)]
    k.SetCommTimeouts.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD * 5)]
    k.CloseHandle.argtypes = [wintypes.HANDLE]

    def check(ok):
        if not ok:
            raise ctypes.WinError(ctypes.get_last_error())

    h = k.CreateFileW("\\\\.\\" + port, 0xC0000000, 0, None, 3, 0, None)  # read+write, existing
    if h is None or h == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        dcb = DCB()
        dcb.DCBlength = ctypes.sizeof(DCB)
        check(k.GetCommState(h, ctypes.byref(dcb)))
        # the deck only answers while DTR is on
        check(k.BuildCommDCBW("baud=115200 parity=N data=8 stop=1 dtr=on rts=on", ctypes.byref(dcb)))
        check(k.SetCommState(h, ctypes.byref(dcb)))
        # a read returns after 100 ms with whatever has arrived; writes give up after 1 s
        check(k.SetCommTimeouts(h, ctypes.byref((wintypes.DWORD * 5)(20, 0, 100, 0, 1000))))
        time.sleep(0.3)
        n = wintypes.DWORD()
        check(k.WriteFile(h, ctypes.create_string_buffer(line), len(line), ctypes.byref(n), None))
        buf = ctypes.create_string_buffer(4096)
        out = b""
        end = time.time() + timeout
        while time.time() < end and not done(out):
            check(k.ReadFile(h, buf, len(buf), ctypes.byref(n), None))
            out += buf.raw[:n.value]
        return out
    finally:
        k.CloseHandle(h)


def usb_pairing():
    """(ip, code, note) from a deck plugged into this computer; ip is "" while it isn't on
    WiFi. Without an answer code is None, and note says why if the user can do something."""
    note = ""
    try:
        ports = usb_ports()
    except (OSError, ValueError, subprocess.SubprocessError):
        ports = []
    ask = ask_serial_windows if sys.platform == "win32" else ask_serial_posix
    for port in ports:
        try:
            raw = ask(port, b"\npair\n", lambda b: PAIR_REPLY.search(b.decode("ascii", "replace")), 2)
        except PermissionError:
            note = "A device on USB port %s can't be opened: " % port
            note += ("your user needs access to serial ports (sudo usermod -aG dialout $USER, or the group uucp "
                     "on Arch, then log in again)." if sys.platform.startswith("linux")
                     else "another program, such as a serial monitor, is using it.")
            continue
        except Exception:  # unplugged, busy, odd driver: typing the code still works
            continue
        m = PAIR_REPLY.search(raw.decode("ascii", "replace"))
        if m:
            return m.group(1), m.group(2), ""
    return "", None, note


# --- Pairing ----------------------------------------------------------------
def pair_with(host, code):
    """Check the code against the deck and save it. Raises DeckError."""
    port = 80
    if re.match(r"^[^:]+:\d+$", host):  # host:port, e.g. for tools/mock_device.py
        host, port = host.split(":")[0], int(host.split(":")[1])
    cfg = dict(load_config() or {})  # keep the user's prompts, voice keys and timeout
    cfg.pop("ip", None)
    # The name outlives the address, which the router can change
    cfg.update(host=DECK_NAME if port == 80 and is_ip(host) else host, code=normalize_code(code), port=port)
    cfg.setdefault("permission_timeout", PERMISSION_TIMEOUT_S)
    if is_ip(host):
        cfg["ip"] = host
    r = call(cfg, "/api/ping", {}, timeout=5, search=True)
    if not r.get("ok"):
        raise DeckError("unexpected reply %r" % r)
    save_config(cfg)
    mark_up()
    return cfg


def cmd_pair(args):
    if not 1 <= len(args) <= 2:
        sys.exit("usage: playdeck.py pair [<host-or-ip>] <pairing-code>")
    code = args[-1]
    if len(normalize_code(code)) != 12:
        sys.exit("The pairing code has 12 letters/digits, like ABCD-EFGH-JKLM.")
    host = args[0] if len(args) == 2 else find_deck()
    if not host:
        sys.exit(not_found_help())
    try:
        cfg = pair_with(host, code)
    except CodeRejected:
        sys.exit("Pairing failed: the PlayDeck has another code. Check it on the deck's screen "
                 "(hold the knob for 3 seconds).")
    except DeckError as e:
        sys.exit("Pairing failed: %s" % e)
    push_prompts()
    print("Paired with the PlayDeck at %s." % cfg.get("ip", host))


# --- Status line -------------------------------------------------------------
def refresh_copy(create=False):
    """The status line runs a copy of this script in STATE_DIR and the other assistants one in
    HELPER_DIR, because the plugin's own folder changes with every update. Keep them up to date.

    Two copies, because plugins before 0.4.0 put their own playdeck.py in STATE_DIR at every
    start of Claude Code. It doesn't know the other assistants, whose hooks would stop working."""
    here = os.path.realpath(os.path.dirname(os.path.abspath(__file__)))
    if here in (os.path.realpath(STATE_DIR), os.path.realpath(HELPER_DIR)):
        return
    for folder in (STATE_DIR, HELPER_DIR):
        copy = os.path.join(folder, "playdeck.py")
        # The plugin and install.sh update on their own: the older of the two leaves the newer alone
        if (create or os.path.exists(copy)) and script_version(copy) <= script_version(__file__):
            copy_helper(here, folder, create)


def script_version(path):
    try:
        with open(path, encoding="utf-8") as f:
            found = re.search(r'^VERSION = "([\d.]+)"', f.read(), re.M)
    except (OSError, ValueError):
        found = None
    return [int(n) for n in found.group(1).split(".") if n] if found else []


def copy_helper(here, folder, create):
    # deck_agents goes first: playdeck.py can't start without
    for name in deck_agents.files() + ["playdeck.py", "run.sh", "run.ps1"]:
        src, dst = os.path.join(here, *name.split("/")), os.path.join(folder, *name.split("/"))
        try:
            with open(src, "rb") as f:
                new = f.read()
            old = None
            if os.path.exists(dst):
                with open(dst, "rb") as f:
                    old = f.read()
            if new != old:
                ensure_state_dir()
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                tmp = "%s.%d.tmp" % (dst, os.getpid())
                with open(tmp, "wb") as f:
                    f.write(new)
                replace_file(tmp, dst)
        except OSError:
            if create:
                raise


def statusline_command():
    if sys.platform == "win32":  # runs in Git Bash or PowerShell; this works in both
        return ('powershell -NoProfile -ExecutionPolicy Bypass -File "%s" statusline'
                % os.path.join(STATE_DIR, "run.ps1").replace("\\", "/"))
    return 'python3 "%s" statusline' % os.path.join(STATE_DIR, "playdeck.py")


def install_statusline():
    """Point Claude Code's status line at the copy. Returns (installed, message)."""
    path = os.path.realpath(SETTINGS_PATH)  # may be a link into a dotfiles folder
    settings = {}
    if os.path.exists(path):
        settings = read_json(path, None)
        if not isinstance(settings, dict):
            return False, "%s can't be read as JSON, so it was left alone." % path
    command = statusline_command()
    existing = (settings.get("statusLine") or {}).get("command")
    if existing and existing != command:
        return False, ("There is already a status line (%s), so it was left alone. To use the PlayDeck one, "
                       "set statusLine.command to:\n  %s" % (existing, command))
    refresh_copy(create=True)
    if not existing:
        settings["statusLine"] = {"type": "command", "command": command, "refreshInterval": 30}
        os.makedirs(os.path.dirname(path), exist_ok=True)
        write_json(path, settings, indent=2)
    return True, "Status line installed: usage limits show on the deck from the next terminal session."


def cmd_install_statusline(_args):
    ok, message = install_statusline()
    if not ok:
        sys.exit(message)
    print(message)


def claude_connected():
    """Is this plugin on in Claude Code? For the other assistants see deck_agents."""
    if os.environ.get("CLAUDE_PLUGIN_ROOT"):
        return True
    folder = os.path.dirname(SETTINGS_PATH)
    installed = read_json(os.path.join(folder, "plugins", "installed_plugins.json"), {})
    settings = read_json(SETTINGS_PATH, {})
    plugins = installed.get("plugins") if isinstance(installed, dict) else None
    enabled = settings.get("enabledPlugins") if isinstance(settings, dict) else None
    return any(p.split("@")[0] == "playdeck" and (enabled if isinstance(enabled, dict) else {}).get(p) is not False
               for p in (plugins if isinstance(plugins, dict) else {}))


def cmd_setup(args):
    """Everything from a new deck to a working one; safe to run again. /playdeck:setup runs
    this and reads the output: exit code 3 means it needs the code (or address) as arguments.
    With names, it also connects those assistants, whatever is connected already."""
    names, args = deck_agents.take_names(args)
    if sys.platform == "win32":
        ensure_state_dir()  # where run.sh and run.ps1 find Python when it isn't on PATH
        with open(os.path.join(STATE_DIR, "python"), "w", encoding="utf-8", newline="\n") as f:
            f.write(sys.executable.replace("\\", "/") + "\n")

    cfg = load_config()
    if args:
        cmd_pair(args)
    else:
        working = False
        if cfg:
            try:
                call(cfg, "/api/ping", {}, timeout=3, search=True)
                mark_up()
                working = True
                print("Already paired with the PlayDeck at %s." % cfg.get("ip"))
            except DeckError:
                pass
        if not working:
            ip, code, note = usb_pairing()
            if code and not ip:
                sys.exit("The PlayDeck is plugged in but not on WiFi yet. Scan the QR code on its screen with a "
                         "phone, choose this computer's WiFi network, then run setup again.")
            if code:
                try:
                    pair_with(ip, code)
                except DeckError as e:
                    sys.exit("The PlayDeck is plugged in and on WiFi at %s, but this computer can't reach it there "
                             "(%s). %s" % (ip, e, not_found_help()))
                print("Paired over USB with the PlayDeck at %s; no code needed." % ip)
                push_prompts()
            else:
                if note:
                    print(note)
                found = find_deck()
                if sys.stdin and sys.stdin.isatty() and sys.stdout.isatty():
                    cmd_pair(ask_for_code(found))
                elif found:
                    print("PlayDeck found at %s. NEEDS CODE: run setup again with the 12-character code from its "
                          "screen (if it's not showing, hold the knob for 3 seconds)." % found)
                    sys.exit(3)
                else:
                    print(not_found_help() + " NEEDS ADDRESS AND CODE: run setup again with both.")
                    sys.exit(3)

    refresh_copy(create=True)
    has_claude = bool(os.environ.get("CLAUDE_CODE_ENTRYPOINT")) or claude_connected()
    if has_claude and not names:
        print(install_statusline()[1])
    try:
        shown = say_hello(load_config())[0]
    except DeckError:
        sys.exit("Paired, but the deck stopped answering just now. Run setup again in a moment.")
    hello = "the deck showed a hello, and " if shown else ""
    if has_claude and not names:
        print("READY: %sClaude Code sessions now appear on the deck." % hello)
    else:
        print("PAIRED: %sthis computer is paired. Each assistant still has to be connected itself." % hello)
    here = sys.modules[__name__]
    if "claude" in names and not has_claude:
        print("Claude Code: " + deck_agents.CLAUDE_STEPS)
    others = [n for n in names if n != "claude"]
    if others:
        deck_agents.cmd_connect(here, others)
        print("READY")
    else:
        deck_agents.offer(here)
        if not has_claude:
            deck_agents.cmd_agents(here, [])


def ask_for_code(found):
    """Setup in a terminal, without Claude to ask for these. Returns the arguments for cmd_pair."""
    if found:
        print("PlayDeck found at %s." % found)
    else:
        print(not_found_help())
        found = input("Address on the deck's screen (like 192.168.1.42): ").strip()
        if not found:
            sys.exit("Stopped: without the address it can't be paired.")
    print("Its screen shows a 12-character code. If not, hold the knob for 3 seconds.")
    return [found, input("Pairing code: ").strip()]


def say_hello(cfg):
    """Greet the user on the deck's screen. Returns (shown, milliseconds, reply)."""
    proj = one_line(os.path.basename(os.getcwd()) or "Claude Code", 26)
    call(cfg, "/api/ping", {}, timeout=3, search=True)  # finds a deck that moved, so the next call is timed right
    start = time.time()
    r = call(cfg, "/api/ping", {"show": True, "proj": proj, "ts": now_ms()}, timeout=3)
    ms = int((time.time() - start) * 1000)
    mark_up()
    if "shown" in r:
        return bool(r["shown"]), ms, r
    # Firmware from before the greeting: show it as a session for a moment
    base = {"sid": "hello001", "proj": proj}
    call(cfg, "/api/event", dict(base, ts=now_ms(), st="done", txt="Hello! This computer is connected."))
    time.sleep(4)
    call(cfg, "/api/event", dict(base, ts=now_ms(), st="end", txt=""))
    return True, ms, r


def cmd_ping(_args):
    cfg = load_config()
    if not cfg:
        sys.exit(NOT_PAIRED)
    try:
        shown, ms, r = say_hello(cfg)
    except CodeRejected:
        sys.exit("The PlayDeck is on the network but has another pairing code. Run /playdeck:setup to reconnect it.")
    except DeckError as e:
        sys.exit("No answer from the PlayDeck: %s. Is it on and past the WiFi setup screen? "
                 "/playdeck:setup looks for it and reconnects it." % e)
    print("The PlayDeck answered in %d ms at %s%s." % (ms, cfg.get("ip"), ", firmware " + r["fw"] if r.get("fw") else ""))
    print("It showed a hello on its screen." if shown else
          "Its screen is busy (an approval is waiting, for example), so it didn't show the hello.")
    if "sessions" in r:
        print("Sessions on the deck: %d." % r["sessions"])


def cmd_status(_args):
    cfg = load_config()
    if not cfg:
        print(NOT_PAIRED)
        return
    try:
        call(cfg, "/api/ping", {}, timeout=3, search=True)
        mark_up()
        print("Device: %s (%s)\nReachable, pairing OK." % (cfg.get("host"), cfg.get("ip")))
    except CodeRejected:
        print("The PlayDeck is on the network but has another pairing code. Run /playdeck:setup to reconnect it.")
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
    here = sys.modules[__name__]
    if len(args) >= 2 and args[0] == "--agent" and cmd in ("hook", "bridge"):
        return deck_agents.run(here, cmd, args[1], args[2:])
    if cmd in ("hook", "statusline"):
        data = read_stdin_json()
        if data.get("hook_event_name") == "PermissionRequest":
            # Claude Code stops this hook when it's interrupted: leave through the "finally" there
            signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
        try:
            (handle_hook if cmd == "hook" else handle_statusline)(data)
        except Exception as e:  # a broken helper must never break Claude Code
            log_error(cmd, e)
        return
    commands = {"find": cmd_find, "pair": cmd_pair, "install-statusline": cmd_install_statusline,
                "status": cmd_status, "test": cmd_test, "wait": cmd_wait, "setup": cmd_setup,
                "ping": cmd_ping, "agents": lambda a: deck_agents.cmd_agents(here, a),
                "connect": lambda a: deck_agents.cmd_connect(here, a),
                "disconnect": lambda a: deck_agents.cmd_disconnect(here, a),
                "listen": lambda a: deck_agents.cmd_listen(here, a)}
    if cmd not in commands:
        sys.exit("unknown command %r\n\n%s" % (cmd, __doc__))
    commands[cmd](args)


if __name__ == "__main__":
    main()
