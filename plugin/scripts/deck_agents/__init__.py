"""The coding assistants besides Claude Code. One module per assistant translates what it
reports into the shape of Claude Code's hooks, which playdeck.py already understands:

    ID, NAME, COLOR, KEYS     how the deck knows and shows it
    found()                   is it on this computer?
    connected(pd) / connect(pd) / disconnect(pd)    its own settings
    handle_hook(pd, data)     one call of its hooks, or
    bridge(pd)                a conversation with its plugin
    alive(pd, live), watch(pd, live), deliver(pd, live, text)    for the listener below

pd is the playdeck module. It's passed in because it runs as a script and can't be imported.
Every message carries "agent"; decks from before protocol 2 don't know it, so connect() asks
the deck for its version first.
"""

import contextlib
import glob
import hashlib
import json
import os
import shlex
import signal
import subprocess
import sys
import time

try:
    import fcntl
except ImportError:  # Windows
    fcntl = None

from . import antigravity, codex, copilot, grok, opencode

ALL = {m.ID: m for m in (codex, opencode, copilot, grok, antigravity)}
ALIASES = {"cursor": "grok", "agy": "antigravity", "google": "antigravity"}  # what people may call them
PROTOCOL = 2


def files():
    """What refresh_copy copies, relative to playdeck.py."""
    return ["deck_agents/" + f for f in ("__init__.py", "antigravity.py", "codex.py", "copilot.py", "grok.py", "opencode.py",
                                         "opencode_plugin.js")]


def run(pd, cmd, name, rest=()):
    """playdeck.py hook|bridge --agent <name> [--input <file>, deleted here]. Must never break the assistant that started it."""
    agent = ALL.get(name)
    if not agent:
        return
    try:
        if pd.load_config():
            pd.touch(heard_path(pd, agent))
        if cmd == "bridge":
            return agent.bridge(pd)
        if list(rest[:1]) == ["--input"] and len(rest) == 2:
            data = dict(pd.read_json(rest[1], {}), received=int(pd.mtime(rest[1]) * 1000))
            pd.remove(rest[1])
        else:
            data = pd.read_stdin_json()
        if data.get("hook_event_name") == "PermissionRequest":
            signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # see main() in playdeck.py
        agent.handle_hook(pd, data)
    except Exception as e:
        pd.log_error("%s %s" % (cmd, name), e)


# ---------------------------------------------------------------------------
# Sessions
# ---------------------------------------------------------------------------
def deck_sid(agent, session_id):
    """Ids of sessions started close together begin the same in Codex and OpenCode, so unlike
    Claude Code's they can't be cut to 8 characters."""
    return hashlib.sha256(("%s:%s" % (agent.ID, session_id)).encode("utf-8", "replace")).hexdigest()[:8]


def base_fields(pd, agent, session_id, cwd, ui="cli", send=True):
    proj = os.path.basename((cwd or "").rstrip("/\\")) or agent.NAME
    return {"sid": deck_sid(agent, session_id), "agent": agent.ID, "ts": pd.now_ms(),
            "tz": int(time.localtime().tm_gmtoff or 0), "proj": pd.one_line(proj, 26), "ui": ui, "send": send}


def setting(pd, agent, key, default):
    """The user's own value in config.json: {"agents": {"codex": {"permission_timeout": 30}}}"""
    agents = (pd.load_config() or {}).get("agents")
    mine = agents.get(agent.ID) if isinstance(agents, dict) else None
    return mine.get(key, default) if isinstance(mine, dict) else default


# "Allow for session": Claude Code remembers that itself. For the others it's kept here, for
# exactly the same request in the same session.
def allowed_path(pd, sid):
    return os.path.join(pd.STATE_DIR, "allowed-%s.json" % sid)


def is_allowed(pd, sid, key):
    return key in pd.read_json(allowed_path(pd, sid), [])


def allow_for_session(pd, sid, key):
    keys = pd.read_json(allowed_path(pd, sid), [])
    if key not in keys:
        pd.write_json(allowed_path(pd, sid), keys[-200:] + [key], private=True)


def request_key(*parts):
    return hashlib.sha256(json.dumps(parts, sort_keys=True).encode("utf-8", "replace")).hexdigest()


# ---------------------------------------------------------------------------
# Telling the deck which assistants there are
# ---------------------------------------------------------------------------
def describe(agent, on=True):
    return {"id": agent.ID, "name": agent.NAME, "color": agent.COLOR, "on": on, "keys": agent.KEYS}


def push(pd, cfg=None):
    """At the start of every session, so a restarted deck knows them too. Never marks the deck
    as down: an old firmware doesn't have this and is fine otherwise."""
    cfg = cfg or pd.load_config()
    if not cfg or pd.device_down():
        return False
    on = [describe(a) for a in ALL.values() if a.connected(pd)]
    if not on:
        return False
    for item in on:
        own = setting(pd, ALL[item["id"]], "keys", {})
        if isinstance(own, dict):
            item["keys"] = {ui: dict(item["keys"].get(ui, {}), **(own.get(ui) or {})) for ui in ("cli", "vscode")}
    try:
        pd.call(cfg, "/api/agents", {"agents": on})
        return True
    except pd.DeckError:
        return False


# ---------------------------------------------------------------------------
# The listener
#
# Only Claude Code can wait for a prompt from the deck in a hook of its own. For assistants
# that take prompts from outside instead, one background process per computer asks the deck
# for all their sessions. The first session starts it, and it ends with the last one.
# A session is a file live-<sid>.json, written by the assistant's module.
# ---------------------------------------------------------------------------
LISTENER_QUIET_S = 20       # its heartbeat is older than this: it's gone
CHECK_SESSIONS_S = 15
WATCH_TURNS_S = 4
FORGET_AFTER_S = 12 * 3600


def live_path(pd, sid):
    return os.path.join(pd.STATE_DIR, "live-%s.json" % sid)


def listener_path(pd):
    return os.path.join(pd.STATE_DIR, "listener.pid")


def live_sessions(pd):
    found = {}
    for path in glob.glob(os.path.join(glob.escape(pd.STATE_DIR), "live-*.json")):
        live = pd.read_json(path, None)
        if isinstance(live, dict) and live.get("agent") in ALL and isinstance(live.get("base"), dict):
            found[live["base"].get("sid")] = dict(live, seen=pd.mtime(path))
    return found


def forget(pd, sid):
    for path in (live_path(pd, sid), pd.tasks_path(sid), pd.turn_path(sid), allowed_path(pd, sid),
                 os.path.join(pd.STATE_DIR, "ctx-" + sid), os.path.join(pd.STATE_DIR, "proj-" + sid)):
        pd.remove(path)


def background():
    """subprocess options for a process that outlives the hook that starts it."""
    if sys.platform == "win32":
        return {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True}


def start_listener(pd):
    if time.time() - pd.mtime(listener_path(pd)) < LISTENER_QUIET_S:
        return
    pd.touch(listener_path(pd))  # so that the next hook doesn't start another
    subprocess.Popen([sys.executable, os.path.abspath(pd.__file__), "listen"], stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=pd.STATE_DIR, **background())


def script_version(pd):
    folder = os.path.dirname(os.path.abspath(pd.__file__))
    return [pd.mtime(os.path.join(folder, *f.split("/"))) for f in ["playdeck.py"] + files()]


def cmd_listen(pd, _args):
    try:
        listen(pd)
    except Exception as e:  # nobody sees it; the next session starts a new one
        pd.log_error("listen", e)


def listen(pd, poll_s=1.0):
    path = listener_path(pd)
    me = "%d %f" % (os.getpid(), time.time())
    pd.ensure_state_dir()
    with open(path, "w") as f:
        f.write(me)
    version = script_version(pd)
    checked = watched = 0
    while True:
        try:
            with open(path) as f:
                if f.read() != me:
                    return  # a newer one took over
            os.utime(path)
        except OSError:
            return
        if script_version(pd) != version:  # updated: the next one runs the new code
            pd.remove(path)
            return start_listener(pd)
        sessions = live_sessions(pd)
        if time.time() - checked > CHECK_SESSIONS_S:
            checked = time.time()
            for sid, live in list(sessions.items()):
                if time.time() - live["seen"] > FORGET_AFTER_S or not ALL[live["agent"]].alive(pd, live):
                    pd.send("/api/event", dict(live["base"], ts=pd.now_ms(), st="end", txt=""))
                    forget(pd, sid)
                    del sessions[sid]
        if not sessions:
            pd.remove(path)
            return
        if time.time() - watched > WATCH_TURNS_S:
            watched = time.time()
            for live in sessions.values():
                if live.get("busy"):
                    ALL[live["agent"]].watch(pd, live)
        idle = time.time() - max(live["seen"] for live in sessions.values()) > 600
        time.sleep(poll_s * (3 if idle else 1))
        cfg = pd.load_config()
        if not cfg:
            pd.remove(path)
            return
        try:
            poll(pd, cfg, sessions, lambda sid, text: ALL[sessions[sid]["agent"]].deliver(pd, sessions[sid], text),
                 lambda sid: os.path.exists(live_path(pd, sid)))
        except pd.DeckError as e:
            pause = 30 if isinstance(e, pd.CodeRejected) else 5
            end = time.time() + pause
            while time.time() < end:  # keep the heartbeat going
                time.sleep(min(5, pause))
                if os.path.exists(path):
                    os.utime(path)


def poll(pd, cfg, sessions, deliver, still_open=lambda sid: True):
    """Ask the deck once for prompts picked there. sessions: sid -> {"base": ...}"""
    r = pd.call(cfg, "/api/cmd/poll", {"sids": list(sessions)[:16]})
    for sid in r.get("unknown") or []:  # the deck restarted
        if sid in sessions and still_open(sid):  # or it ended just now
            pd.call(cfg, "/api/event", dict(sessions[sid]["base"], ts=pd.now_ms(), st="idle", txt="Session open"))
    for sid, text in (r.get("cmds") or {}).items():
        if sid not in sessions or not text:
            continue
        base = dict(sessions[sid]["base"], ts=pd.now_ms())
        pd.event(base, "thinking", text)
        if not deliver(sid, text):
            pd.event(dict(base, ts=pd.now_ms()), "error", "The prompt could not be sent")


# ---------------------------------------------------------------------------
# Assistants whose hooks only report (Antigravity, Grok Build)
#
# Their hooks run in the background, so they can overtake each other, and some things call no
# hook at all. So the live file also says where the session stands:
#   at       when the last step happened, in ms
#   turn     the assistant is working on a prompt
#   busy     it, or a subagent or command it left running, is doing something: watch it
#   waiting  the user has to answer on the computer. "hook" or "watch": who noticed
#   doing    the current step, to show again after an answer
# ---------------------------------------------------------------------------
IDLE_END_S = 30 * 60  # without a process to look at: how long a quiet session stays
BUSY_END_S = 3 * 3600


@contextlib.contextmanager
def one_at_a_time(pd):
    """For reading a live file and writing it back. Windows runs these hooks one by one anyway."""
    if not fcntl:
        yield
        return
    pd.ensure_state_dir()
    with open(os.path.join(pd.STATE_DIR, "live.lock"), "w") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        yield


def save_live(pd, live):
    pd.write_json(live_path(pd, live["base"]["sid"]), {k: v for k, v in live.items() if k != "seen"})


def is_alive(live):
    if live.get("pid") and sys.platform != "win32":  # there, signal 0 is Ctrl+C
        try:
            os.kill(live["pid"], 0)
        except ProcessLookupError:
            return False
        except OSError:
            pass
        return True
    return time.time() - live["seen"] < (BUSY_END_S if live.get("busy") else IDLE_END_S)


def parent_pid():
    """The process that ran background_command()."""
    pid = os.environ.get("PLAYDECK_PARENT", "")
    return int(pid) if pid.isdigit() and int(pid) > 1 else None


def follow(pd, agent, data, at, cwd, ui="cli", pid=None, **more):
    """One step in Claude Code's words: remember it, and show it on the deck. A session starts
    with its first prompt; other steps of unknown sessions are ignored. Subagents' steps have
    the session_id of the main one, and an agent_id."""
    name, subagent = data["hook_event_name"], data.get("agent_id")
    sid = deck_sid(agent, data["session_id"])
    left = []
    with one_at_a_time(pd):
        live = pd.read_json(live_path(pd, sid), None)
        new = not isinstance(live, dict) or not isinstance(live.get("base"), dict)
        if new:
            if subagent or name not in ("SessionStart", "UserPromptSubmit"):
                return
            live = {"agent": agent.ID, "id": data["session_id"], "pid": pid, "at": 0, "turn": False, "busy": False,
                    "waiting": "", "doing": "", "base": base_fields(pd, agent, data["session_id"], cwd, ui, send=False)}
            if pid:  # this window now shows another session, and nothing says that the last one ended
                left = [s for s in live_sessions(pd).values()
                        if s["agent"] == agent.ID and s.get("pid") == pid and not s.get("busy")]
        if name == "SessionEnd":
            forget(pd, sid)
        else:
            if name == "SubagentStop":
                if live["turn"]:
                    return
                data = dict(data, hook_event_name="Stop")  # the last thing it was still doing
            elif name == "SessionStart" and live["turn"]:
                return  # overtaken by the prompt
            if at >= live["at"]:
                live.update(more, at=at, waiting="")
                if name in ("Stop", "StopFailure", "Interrupt"):
                    live.update(turn=False, busy=bool(data.get("still_busy")))
                elif name == "SubagentStop":
                    live["busy"] = False
                elif name == "Notification":
                    live["waiting"] = "hook"
                elif name != "SessionStart":
                    live["busy"] = True
                    live["turn"] = live["turn"] or not subagent
                    if name == "PreToolUse":
                        live["doing"] = pd.describe_tool(data.get("tool_name", ""), data.get("tool_input"), cwd)[0]
            save_live(pd, live)
    for s in left:
        pd.send("/api/event", dict(s["base"], ts=pd.now_ms(), st="end", txt=""))
        forget(pd, s["base"]["sid"])
    if new and name != "SessionStart":
        push(pd)
    pd.handle_event(data, dict(live["base"], ts=at), agent)
    if name != "SessionEnd":
        start_listener(pd)


def notice(pd, live, state, text, **changes):
    """Something that called no hook. Not if a hook ran since live was read."""
    with one_at_a_time(pd):
        now = pd.read_json(live_path(pd, live["base"]["sid"]), None)
        if not isinstance(now, dict) or now.get("at") != live.get("at"):
            return
        save_live(pd, dict(now, **changes))
    if state:
        pd.event(dict(live["base"], ts=pd.now_ms()), state, text)


def background_command(pd, agent, only_if=""):
    """The hook command for these: it saves its input to a file, leaves the rest to a process in
    the background and succeeds at once. The file's age says when the step happened.
    only_if: a shell condition about "$f"."""
    if sys.platform == "win32":
        return runner_command(pd, agent)
    run_sh = shlex.quote(os.path.join(pd.HELPER_DIR, "run.sh"))
    return ('f=$(mktemp) || { cat >/dev/null; exit 0; }; cat >"$f"; { [ -f %s ] && %sPLAYDECK_PARENT=$PPID '
            'sh %s hook --agent %s --input "$f"; rm -f "$f"; } >/dev/null 2>&1 </dev/null & exit 0'
            % (run_sh, only_if and only_if + " && ", run_sh, agent.ID))


def is_ours(agent, hook):
    return isinstance(hook, dict) and "hook --agent " + agent.ID in str(hook.get("command", ""))


# ---------------------------------------------------------------------------
# Settings files of the assistants
# ---------------------------------------------------------------------------
class CantConnect(Exception):
    """With a message for the user."""


def runner_command(pd, agent):
    """The command for an assistant's hooks. It runs the copy in HELPER_DIR, whose path never
    changes: Codex asks the user to trust a hook again when its command does."""
    if sys.platform == "win32":
        return ('powershell -NoProfile -ExecutionPolicy Bypass -File "%s" hook --agent %s'
                % (os.path.join(pd.HELPER_DIR, "run.ps1").replace("\\", "/"), agent.ID))
    return 'sh "%s" hook --agent %s' % (os.path.join(pd.HELPER_DIR, "run.sh"), agent.ID)


def edit_json(pd, path, change):
    """Load a settings file, let change(data) edit it, and write it back if that did something.
    The first time, the original is kept next to it."""
    path = os.path.realpath(path)  # may be a link into a dotfiles folder
    before = "{}"
    if os.path.exists(path):
        with open(path, encoding="utf-8-sig") as f:
            before = f.read() or "{}"
    try:
        data = json.loads(before)
    except ValueError:
        data = None
    if not isinstance(data, dict):
        raise CantConnect("%s can't be read as JSON, so it was left alone." % path)
    was = json.dumps(data)
    change(data)
    if json.dumps(data) == was:
        return False
    os.makedirs(os.path.dirname(path), exist_ok=True)
    backup = path + ".before-playdeck"
    if os.path.exists(path) and not os.path.exists(backup):
        with open(backup, "w", encoding="utf-8") as f:
            f.write(before)
    pd.write_json(path, data, indent=2)
    return True


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------
def pick(names):
    if names == ["all"]:
        return [a for a in ALL.values() if a.found()]
    unknown = [n for n in names if known(n) not in ALL]
    if unknown or not names:
        sys.exit("%sKnown assistants: %s, or \"all\" for those on this computer."
                 % ("Unknown: %s. " % ", ".join(unknown) if unknown else "", ", ".join(ALL)))
    return [ALL[n] for n in dict.fromkeys(known(n) for n in names)]


def known(name):
    return ALIASES.get(name.lower(), name.lower())


def heard_path(pd, agent):
    """Exists once one of its hooks has run: until then it's connected, but may still have to be
    restarted, or to be told to trust the hooks."""
    return os.path.join(pd.STATE_DIR, "heard-" + agent.ID)


def person_command(pd, rest):
    """How a person, or an assistant, runs this helper from a terminal."""
    if sys.platform == "win32":
        return 'powershell -ExecutionPolicy Bypass -File "%s" %s' % (os.path.join(pd.HELPER_DIR, "run.ps1"), rest)
    folder = pd.HELPER_DIR
    if folder.startswith(pd.HOME + os.sep) and " " not in folder:
        return "sh ~%s/run.sh %s" % (folder[len(pd.HOME):], rest)
    return 'sh "%s/run.sh" %s' % (folder, rest)


def state(pd, agent):
    if not agent.connected(pd):
        return "NOT connected" if agent.found() else "not on this computer"
    if not os.path.exists(heard_path(pd, agent)):
        return "connected, but nothing heard from it yet. " + agent.FIRST_STEPS
    return "connected"


def cmd_agents(pd, _args):
    """Every assistant has hooks of its own, so each has its own line here."""
    claude = "connected" if pd.claude_connected() else "NOT connected" if pd.find_claude() else "not on this computer"
    print("%-12s %-12s %s" % ("claude", "Claude Code", claude))
    for a in ALL.values():
        print("%-12s %-12s %s" % (a.ID, a.NAME, state(pd, a)))
    if claude == "NOT connected":
        print("To connect Claude Code: " + CLAUDE_STEPS)
    others = unconnected(pd)
    if others:
        print("To connect %s: %s" % (" and ".join(a.NAME for a in others),
                                     person_command(pd, "connect " + " ".join(a.ID for a in others))))


CLAUDE_STEPS = ("it needs its plugin. Run \"claude plugin install playdeck --marketplace TG2025/Play_Deck\", then "
                "/playdeck:setup in a new Claude Code session.")


def take_names(args):
    """Setup's arguments: (assistants to connect, the rest). A pairing code is never one of these names."""
    def is_name(arg):
        return known(arg) in ALL or arg.lower() in ("claude", "all")
    return [known(a) for a in args if is_name(a)], [a for a in args if not is_name(a)]


def unconnected(pd):
    return [a for a in ALL.values() if a.found() and not a.connected(pd)]


def offer(pd):
    """At the end of setup: the assistants on this computer that aren't on the deck yet."""
    others = unconnected(pd)
    if not others:
        return
    names = ", ".join(a.NAME for a in others)
    if sys.stdin and sys.stdin.isatty() and sys.stdout.isatty():
        if input("Also on this computer: %s. Show on the deck too? [Y/n] " % names).strip().lower() in ("", "y", "yes"):
            cmd_connect(pd, [a.ID for a in others])
        return
    print("ALSO ON THIS COMPUTER, NOT CONNECTED: %s. Each assistant has its own hooks, so this setup doesn't cover %s. "
          "To connect: %s" % (names, "it" if len(others) == 1 else "them",
                              person_command(pd, "connect " + " ".join(a.ID for a in others))))


def cmd_connect(pd, args):
    chosen = pick(args)
    cfg = pd.load_config()
    if not cfg:
        sys.exit("Pair with the PlayDeck first: playdeck.py setup")
    try:
        version = pd.call(cfg, "/api/ping", {}, timeout=3, search=True).get("v", 1)
    except pd.DeckError as e:
        sys.exit("No answer from the PlayDeck: %s. It has to be on for this." % e)
    if version < PROTOCOL:
        sys.exit("This PlayDeck's firmware only knows Claude Code. Update it to Playdeck AI 1.1.0 or newer first.")
    pd.mark_up()
    pd.refresh_copy(create=True)
    failed = False
    for a in chosen:
        try:
            said = a.connect(pd)
            if not said.startswith("was already"):
                pd.remove(heard_path(pd, a))
            print("%s: %s %s" % (a.NAME, said, a.FIRST_STEPS))
        except (CantConnect, OSError) as e:
            print("%s: not connected. %s" % (a.NAME, e))
            failed = True
    push(pd, cfg)
    if failed:
        sys.exit(1)


def cmd_disconnect(pd, args):
    chosen = pick(args)
    for a in chosen:
        try:
            print("%s: %s" % (a.NAME, a.disconnect(pd)))
            pd.remove(heard_path(pd, a))
        except (CantConnect, OSError) as e:
            sys.exit("%s: %s" % (a.NAME, e))
        for sid, live in live_sessions(pd).items():
            if live["agent"] == a.ID:
                pd.send("/api/event", dict(live["base"], ts=pd.now_ms(), st="end", txt=""))
                forget(pd, sid)
    cfg = pd.load_config()
    if cfg:
        try:
            pd.call(cfg, "/api/agents", {"agents": [describe(a, on=False) for a in chosen]})
        except pd.DeckError:
            pass
