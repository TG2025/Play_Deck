"""OpenCode 2, in the terminal and as a desktop app.

OpenCode has plugins in JavaScript instead of hooks. Ours (opencode_plugin.js) starts
`playdeck.py bridge` and passes events to it, one JSON line each; the bridge answers with
    {"do": "reply", "sessionID", "requestID", "decision": "once" | "reject", "message"}
    {"do": "prompt", "sessionID", "text"}

Checked with OpenCode 2.6.7:
  - Its own permission prompt stays open while the deck asks, so either can answer.
  - Its "always" is permanent, so "allow for session" is remembered here instead.
  - One background server runs all windows, and closing one ends nothing: a session that
    was quiet for a while leaves the deck.
  - It loads a new plugin, and drops a removed one, while it's running.
  - Todos exist only with "experimental": {"todo": true} in its settings.
"""

import collections
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time

import deck_agents

ID, NAME, COLOR = "opencode", "OpenCode", "B0D060"
KEYS = {"cli": {"talk": "", "stop": "tap esc x2"}, "vscode": {"talk": "", "stop": "tap esc x2"}}
FIRST_STEPS = "It shows on the deck from your next prompt; if not, run: opencode service restart"
PERMISSION_TIMEOUT_S = 120
IDLE_END_S = 30 * 60
STUB = """// Shows OpenCode on a PlayDeck. Added by `playdeck.py connect opencode`; remove it with
// `playdeck.py disconnect opencode`.
export { default } from %s
"""


def config_dir():
    return os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config"), "opencode")


def plugin_path():
    return os.path.join(config_dir(), "plugins", "playdeck.js")


def found():
    installed = os.path.join(os.path.expanduser("~"), ".opencode", "bin", "opencode")
    return (shutil.which("opencode") or (installed if os.path.exists(installed) else None)
            or (config_dir() if os.path.isdir(config_dir()) else None))


def connected(pd):
    return os.path.exists(plugin_path())


def version():
    """The major version, or None if it can't be told (the desktop app, for example)."""
    program = found()
    if not program or os.path.isdir(program):
        return None
    try:
        out = subprocess.run([program, "--version"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             stdin=subprocess.DEVNULL, timeout=20).stdout.decode("utf-8", "replace")
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.search(r"(\d+)\.\d+\.\d+", out)
    return int(m.group(1)) if m else None


def connect(pd):
    if (version() or 2) < 2:
        raise deck_agents.CantConnect("It needs OpenCode 2 or newer; plugins work differently in version 1.")
    target = os.path.join(pd.HELPER_DIR, "deck_agents", "opencode_plugin.js").replace("\\", "/")
    if sys.platform == "win32":
        target = "file:///" + target.replace(" ", "%20")
    text = STUB % json.dumps(target)
    try:
        with open(plugin_path(), encoding="utf-8") as f:
            if f.read() == text:
                return "was already connected."
    except OSError:
        pass
    os.makedirs(os.path.dirname(plugin_path()), exist_ok=True)
    with open(plugin_path(), "w", encoding="utf-8") as f:
        f.write(text)
    return "connected."


def disconnect(pd):
    if not connected(pd):
        return "was not connected."
    os.remove(plugin_path())
    return "disconnected."


# The bridge does what the listener does for the others
def alive(pd, live):
    return True


def watch(pd, live):
    pass


def deliver(pd, live, text):
    return False


# --- Translation ---------------------------------------------------------------
def tool_call(name, inp):
    """OpenCode's tool in Claude Code's words, for describe_tool."""
    inp = inp if isinstance(inp, dict) else {}
    path = inp.get("filePath") or inp.get("path") or ""
    if name in ("shell", "bash"):
        return "Bash", {"command": str(inp.get("command", "")), "description": inp.get("description", "")}
    if name == "todowrite":
        return "TodoWrite", {"todos": [t for t in inp.get("todos") or [] if isinstance(t, dict)]}
    if name == "edit":
        return "Edit", {"file_path": path, "old_string": inp.get("oldString", ""), "new_string": inp.get("newString", "")}
    if name == "write":
        return "Write", {"file_path": path, "content": inp.get("content", "")}
    if name in ("patch", "apply_patch"):
        return "apply_patch", {"command": str(inp.get("patchText") or inp.get("patch") or "")}
    if name in ("task", "subagent"):
        return "Agent", {"description": inp.get("description", ""), "prompt": inp.get("prompt", "")}
    same = {"read": "Read", "grep": "Grep", "glob": "Glob", "webfetch": "WebFetch", "websearch": "WebSearch"}
    if name in same:
        return same[name], dict(inp, file_path=path) if name == "read" else inp
    return name or "Tool", inp


class Session:
    def __init__(self, session_id, base, cwd):
        self.id, self.base, self.cwd = session_id, base, cwd
        self.tools = {}         # call id -> (name, input)
        self.text = ""          # its last words
        self.model = ""         # "provider/id"
        self.sent = None        # the last status the deck got
        self.cost = None
        self.tokens = 0
        self.busy = False
        self.seen = time.time()


class Bridge:
    def __init__(self, pd, out):
        self.pd, self.out = pd, out
        self.sessions = {}      # OpenCode's id -> Session
        self.parents = {}       # subagent's session -> the one it works for
        self.models = {}        # "provider/id" -> {"name", "context"}
        self.asked = {}         # open permission request -> its session, None once settled
        self.events = collections.OrderedDict()
        self.lock = threading.Lock()
        self.closed = False

    # -- to OpenCode
    def tell(self, **message):
        with self.lock:
            self.out.write(json.dumps(message) + "\n")
            self.out.flush()

    # -- from OpenCode
    def root(self, session_id):
        for _ in range(10):
            if session_id not in self.parents:
                break
            session_id = self.parents[session_id]
        return session_id

    def session(self, m):
        sid = self.root(m["sessionID"])
        s = self.sessions.get(sid)
        if not s:
            this = sys.modules[__name__]
            cwd = m.get("directory") or ""
            s = Session(sid, deck_agents.base_fields(self.pd, this, sid, cwd), cwd)
            self.sessions[sid] = s
            self.step(s, "SessionStart", source="started")
        s.seen = time.time()
        return s

    def step(self, s, name, **fields):
        data = dict({"hook_event_name": name, "session_id": s.id, "cwd": s.cwd}, **fields)
        self.pd.handle_event(data, dict(s.base, ts=self.pd.now_ms()), sys.modules[__name__])

    def new(self, m):
        """Each project folder's plugin can report the same event."""
        key = m.get("event")
        if not key:
            return True
        if key in self.events:
            return False
        self.events[key] = True
        if len(self.events) > 500:
            self.events.popitem(last=False)
        return True

    def handle(self, m):
        kind = m.get("type")
        if kind == "model":
            self.models[m.get("key")] = {"name": m.get("name"), "context": m.get("context")}
            return
        if kind == "failed":
            self.pd.log_error("opencode %s" % m.get("what"), m.get("error"))
            return
        if not m.get("sessionID") or not self.new(m):
            return
        if kind == "session.created" and m.get("parentID"):
            self.parents[m["sessionID"]] = m["parentID"]
            return
        child = m["sessionID"] in self.parents
        if kind == "session.deleted":
            if not child:
                self.end(self.root(m["sessionID"]))
            self.parents.pop(m["sessionID"], None)
            return
        s = self.session(m)
        if isinstance(m.get("model"), dict) and not child:
            s.model = "%s/%s" % (m["model"].get("providerID"), m["model"].get("id"))
        if kind == "session.tool.input.started":
            s.tools[m.get("id")] = (m.get("name"), {})
        elif kind == "session.tool.called":
            name = s.tools.get(m.get("id"), ("", {}))[0]
            s.tools[m.get("id")] = (name, m.get("input"))
            tool, inp = tool_call(name, m.get("input"))
            self.step(s, "PreToolUse", tool_name=tool, tool_input=inp)
        elif kind in ("session.tool.success", "session.tool.failed"):
            tool, inp = tool_call(*s.tools.pop(m.get("id"), ("", {})))
            self.step(s, "PostToolUse" if kind.endswith("success") else "PostToolUseFailure",
                      tool_name=tool, tool_input=inp)
        elif kind == "permission.asked":
            self.asked[m.get("id")] = s.id
            threading.Thread(target=self.ask, args=(s, m), daemon=True).start()
        elif kind == "permission.replied":
            if m.get("requestID") in self.asked:
                self.asked[m["requestID"]] = None
        elif kind == "form.created":
            self.pd.event(dict(s.base, ts=self.pd.now_ms()), "waiting", "Question waiting in OpenCode")
        elif child:
            return  # the rest of a subagent's life isn't the user's session's
        elif kind == "session.inbox.enqueued":
            s.busy = True
            self.step(s, "UserPromptSubmit", prompt=m.get("text"))
        elif kind == "session.text.ended":
            s.text = m.get("text") or ""
        elif kind == "session.usage.updated":
            s.cost = m.get("cost")
        elif kind == "session.step.ended":
            t = m.get("tokens") or {}
            cache = t.get("cache") or {}
            s.tokens = sum(int(v or 0) for v in (t.get("input"), t.get("output"), t.get("reasoning"),
                                                 cache.get("read"), cache.get("write")))
            self.push_status(s)
        elif kind == "session.execution.succeeded":
            s.busy = False
            self.step(s, "Stop", last_assistant_message=s.text)
            self.push_status(s)
        elif kind == "session.execution.failed":
            s.busy = False
            self.settle(s)
            self.step(s, "StopFailure", error=m.get("message"))
        elif kind == "session.execution.interrupted":
            s.busy = False
            self.settle(s)
            self.step(s, "Interrupt")

    def settle(self, s):
        """The turn is over, so nobody waits for its permission requests any more."""
        for rid, session_id in list(self.asked.items()):
            if session_id == s.id:
                self.asked[rid] = None

    def push_status(self, s):
        model = self.models.get(s.model) or {}
        status = {"model": self.pd.one_line(model.get("name") or s.model.partition("/")[2], 22)}
        if s.tokens and model.get("context"):
            status["ctx"] = self.pd.pct_of(s.tokens * 100.0 / model["context"])
        elif s.tokens:
            status["ctxk"] = int(round(s.tokens / 1000.0))
        if s.cost:  # free and local models cost nothing: show no $0.00
            status["cost"] = round(float(s.cost), 2)
        if status != s.sent:
            s.sent = status
            self.pd.send("/api/status", dict(s.base, ts=self.pd.now_ms(), **status))

    def end(self, session_id):
        s = self.sessions.pop(session_id, None)
        if s:
            self.settle(s)
            self.step(s, "SessionEnd")

    # -- permission requests; each waits in a thread of its own
    def ask(self, s, m):
        try:
            self.ask_deck(s, m)
        except Exception as e:
            self.pd.log_error("opencode permission", e)
        finally:
            self.asked.pop(m.get("id"), None)

    def ask_deck(self, s, m):
        pd, rid = self.pd, m.get("id")
        call_id = (m.get("source") or {}).get("id")
        if call_id in s.tools and s.tools[call_id][1]:
            tool, inp = tool_call(*s.tools[call_id])
        else:
            tool, inp = tool_call(m.get("action"), {"command": "\n".join(map(str, m.get("resources") or []))})
        action, resources = m.get("action"), [str(r) for r in m.get("resources") or []]
        # A tool can ask for more than it is, such as a folder outside the project
        note = "" if action in ("shell", "bash", "edit", "write") else "%s: %s" % (action, ", ".join(resources))
        key = deck_agents.request_key(action, resources, tool, inp, s.cwd)
        data = {"session_id": s.id, "cwd": s.cwd, "tool_name": tool, "tool_input": inp, "agent_id": rid}
        base = dict(s.base, ts=pd.now_ms())
        if deck_agents.is_allowed(pd, base["sid"], key):
            decision = "allow"
        elif not pd.load_config() or pd.device_down():
            return
        else:
            timeout = int(deck_agents.setting(pd, sys.modules[__name__], "permission_timeout", PERMISSION_TIMEOUT_S))
            decision = pd.ask_deck(data, base, timeout, True, note, settled=lambda: not self.asked.get(rid))
        if not self.asked.get(rid):
            return  # answered in OpenCode meanwhile
        if decision == "always":
            deck_agents.allow_for_session(pd, base["sid"], key)
        if decision in ("allow", "always"):
            self.tell(do="reply", sessionID=m["sessionID"], requestID=rid, decision="once")
        elif decision == "deny":
            self.tell(do="reply", sessionID=m["sessionID"], requestID=rid, decision="reject",
                      message="Denied on the PlayDeck.")
        elif decision:
            pd.event(dict(base, ts=pd.now_ms()), "waiting", "Approval waiting in OpenCode")

    # -- prompts from the deck
    def deliver(self, sessions, sid, text):
        self.tell(do="prompt", sessionID=sessions[sid]["id"], text=text)
        return True

    def poll_forever(self, poll_s=1.0):
        while not self.closed:
            quiet = time.time() - max([s.seen for s in list(self.sessions.values())] or [0]) > 600
            time.sleep(poll_s * (3 if quiet else 1))
            try:
                for s in list(self.sessions.values()):
                    if not s.busy and time.time() - s.seen > IDLE_END_S:
                        self.end(s.id)
                cfg = self.pd.load_config()
                mine = {s.base["sid"]: {"id": s.id, "base": s.base} for s in list(self.sessions.values())}
                if cfg and mine:
                    deck_agents.poll(self.pd, cfg, mine, lambda sid, text: self.deliver(mine, sid, text))
            except self.pd.DeckError as e:
                time.sleep(30 if isinstance(e, self.pd.CodeRejected) else 5)
            except Exception as e:
                self.pd.log_error("opencode poll", e)
                time.sleep(5)


def bridge(pd, lines=None, out=None):
    b = Bridge(pd, out or sys.stdout)
    threading.Thread(target=b.poll_forever, daemon=True).start()
    for line in lines or iter(sys.stdin.buffer.readline, b""):
        try:
            m = json.loads(line if isinstance(line, str) else line.decode("utf-8", "replace"))
        except ValueError:
            continue
        try:
            b.handle(m)
        except Exception as e:
            pd.log_error("opencode %s" % (m.get("type") if isinstance(m, dict) else ""), e)
    b.closed = True  # OpenCode is gone
    for session_id in list(b.sessions):
        b.end(session_id)


def push_usage(pd, data, base):
    pass  # Bridge.push_status does it
