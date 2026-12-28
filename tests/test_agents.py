"""Tests for the assistants besides Claude Code, with what they really sent (tests/fixtures).

    python3 -m unittest discover tests      (from the repo root; macOS, Linux, Windows)
"""

import io
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import threading
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_playdeck import CODE, PLUGIN, Case as BaseCase, mock_device  # noqa: E402

FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")


def recorded(*path):
    with open(os.path.join(FIXTURES, *path), encoding="utf-8") as f:
        return [json.loads(line) for line in f]


class Case(BaseCase):
    def setUp(self):
        super().setUp()
        for v in ("CODEX_HOME", "XDG_CONFIG_HOME"):
            os.environ.pop(v, None)  # BaseCase restores the environment
        self.agents = self.pd.deck_agents
        self.codex, self.opencode = self.agents.codex, self.agents.opencode
        self.pd.pair_with(self.host, CODE)
        mock_device.log_lines.clear()

    def sent(self, path):
        return [r["req"] for r in mock_device.log_lines if r["path"] == path]

    def states(self):
        return [(e["st"], e["txt"]) for e in self.sent("/api/event")]

    def until(self, condition):
        end = time.time() + 8
        while not condition():
            self.assertLess(time.time(), end, "timed out")
            time.sleep(0.02)

    def decide(self, decision):
        self.until(lambda: mock_device.permissions)
        mock_device.decide(max(mock_device.permissions), decision)


class CodexCase(Case):
    def setUp(self):
        super().setUp()
        for name, value in (("start_listener", None), ):
            p = mock.patch.object(self.agents, name, return_value=value)
            p.start()
            self.addCleanup(p.stop)
        p = mock.patch.object(self.codex, "owner", return_value=(None, "codex", False))
        p.start()
        self.addCleanup(p.stop)
        self.printed = []
        p = mock.patch.object(self.codex, "print", self.printed.append, create=True)
        p.start()
        self.addCleanup(p.stop)
        self.rollout = os.path.join(self.home, "rollout.jsonl")
        shutil.copy(os.path.join(FIXTURES, "codex", "rollout.jsonl"), self.rollout)

    def add_to_rollout(self, kind, payload):
        with open(self.rollout, "a", encoding="utf-8") as f:
            f.write(json.dumps({"type": kind, "payload": payload}) + "\n")

    def hook(self, data, **changes):
        self.codex.handle_hook(self.pd, dict(data, transcript_path=self.rollout, **changes))

    def play(self, name):
        for data in recorded("codex", name + ".jsonl"):
            self.hook(data)


class Codex(CodexCase):
    def test_a_turn_with_tasks(self):
        self.play("plan")
        self.assertEqual(self.states()[1], ("thinking", "RUN code"))
        self.assertIn(("tool", "Editing x.txt"), self.states())
        self.assertIn(("tool", "$ cat x.txt"), self.states())
        self.assertEqual(self.states()[-1], ("done", "All done: RUN code"))
        self.assertEqual(self.sent("/api/tasks")[0]["items"], [["One", "c"], ["Two", "a"]])
        for r in mock_device.log_lines:
            if "sid" in r["req"]:
                self.assertEqual((r["req"]["agent"], r["req"]["ui"], r["req"]["send"]), ("codex", "cli", True))

    def test_the_prompt_wins_over_the_session_start(self):
        start, prompt = recorded("codex", "plan.jsonl")[:2]
        self.hook(prompt)
        self.hook(start)
        by_time = sorted(self.sent("/api/event"), key=lambda e: e["ts"])
        self.assertEqual(by_time[-1]["st"], "thinking")

    def test_sessions_that_start_together_stay_apart(self):
        ids = {self.agents.deck_sid(self.codex, d["session_id"])
               for f in ("allow", "deny", "interrupt", "plan") for d in recorded("codex", f + ".jsonl")}
        self.assertEqual(len(ids), 4)

    def test_a_subagent_is_part_of_its_session(self):
        with mock.patch.object(self.pd, "ask_deck", return_value="allow"):
            self.play("subagent")
        self.assertEqual(len({e["sid"] for e in self.sent("/api/event")}), 1)
        self.assertEqual([t for s, t in self.states() if t == "RUN touch"], [])  # said to the subagent, not by the user
        self.assertIn(("tool", "Agent: RUN touch"), self.states())

    def test_nothing_personal_leaves(self):
        self.play("plan")
        text = json.dumps(mock_device.log_lines)
        self.assertNotIn("/home/user", text)
        self.assertNotIn("transcript", text)

    def test_context_and_limits(self):
        soon = int(time.time()) + 600
        self.add_to_rollout("event_msg", {
            "type": "token_count",
            "info": {"last_token_usage": {"total_tokens": 95000}, "model_context_window": 190000},
            "rate_limits": {"primary": {"used_percent": 31.4, "window_minutes": 300, "resets_at": soon},
                            "secondary": {"used_percent": 88, "window_minutes": 10080, "resets_at": soon - 9999}}})
        self.play("plan")
        s = self.sent("/api/status")[-1]
        self.assertEqual((s["model"], s["ctx"]), ("gpt-6.3-astra", 50))
        self.assertEqual((s["l1n"], s["l1"]), ("5H LIMIT", 31))
        self.assertAlmostEqual(s["l1r"], 600, delta=30)
        self.assertEqual((s["l2n"], s["l2"]), ("7 DAYS", 0))  # that one has reset since
        self.assertNotIn("h5", s)

    def test_a_session_ends(self):
        self.play("session-end")
        self.assertEqual(self.states()[-1], ("end", ""))
        self.assertEqual(self.agents.live_sessions(self.pd), {})

    def test_a_failed_turn_is_noticed(self):
        self.play("plan")
        self.hook(recorded("codex", "plan.jsonl")[1])
        sid, live = self.agents.live_sessions(self.pd).popitem()
        self.assertTrue(live["busy"])
        self.codex.watch(self.pd, live)
        self.assertNotEqual(self.states()[-1][0], "error")
        turn = recorded("codex", "rollout.jsonl")[1]["payload"]["turn_id"]
        self.add_to_rollout("event_msg", {"type": "task_complete", "turn_id": turn, "error": {
            "message": json.dumps({"error": {"message": "No credit left"}})}})
        self.codex.watch(self.pd, live)
        self.assertEqual(self.states()[-1], ("error", "No credit left"))
        self.assertFalse(self.agents.live_sessions(self.pd)[sid]["busy"])


class CodexApprovals(CodexCase):
    def setUp(self):
        super().setUp()
        self.request = [d for d in recorded("codex", "allow.jsonl") if d["hook_event_name"] == "PermissionRequest"][0]
        self.after = [d for d in recorded("codex", "allow.jsonl") if d["hook_event_name"] == "PostToolUse"][0]

    def ask(self, **changes):
        t = threading.Thread(target=self.hook, args=(self.request,), kwargs=changes, daemon=True)
        t.start()
        return t

    def answer(self, t):
        t.join(8)
        self.assertFalse(t.is_alive())
        return json.loads(self.printed.pop())["hookSpecificOutput"]["decision"] if self.printed else None

    def test_allow_and_deny(self):
        t = self.ask()
        self.decide("allow")
        self.assertEqual(self.answer(t), {"behavior": "allow"})
        p = self.sent("/api/perm")[0]
        self.assertEqual((p["agent"], p["tool"], p["timeout"], p["always"]), ("codex", "Bash", 20, True))
        self.assertEqual(p["detail"], "touch a1\n\nt\nRuns outside the sandbox.")
        t = self.ask()
        self.decide("deny")
        self.assertEqual(self.answer(t)["behavior"], "deny")

    def test_for_session_means_this_command_in_this_session(self):
        t = self.ask()
        self.decide("always")
        self.assertEqual(self.answer(t), {"behavior": "allow"})
        self.assertEqual(self.answer(self.ask()), {"behavior": "allow"})
        self.assertEqual(len(self.sent("/api/perm")), 1)
        for other in ({"tool_input": {"command": "touch a2", "sandbox_permissions": "require_escalated"}},
                      {"session_id": "another"}, {"cwd": "/elsewhere"}):
            t = self.ask(**other)
            self.decide("deny")
            self.assertEqual(self.answer(t)["behavior"], "deny")

    def test_no_answer_leaves_it_to_codex(self):
        t = self.ask()
        self.decide("defer")
        self.assertIsNone(self.answer(t))
        self.assertEqual(self.states()[-1], ("waiting", "Approval waiting in Codex"))

    def test_a_command_that_ran_was_allowed_there(self):
        t = self.ask()
        self.until(lambda: any(f.startswith("approval-") for f in os.listdir(self.state)))
        self.hook(self.after)
        self.assertIsNone(self.answer(t))
        self.assertEqual(mock_device.permissions, {})

    def test_codexs_own_reviewer_is_not_overruled(self):
        self.add_to_rollout("turn_context", {"approvals_reviewer": "auto_review"})
        self.assertIsNone(self.answer(self.ask()))
        self.assertEqual(self.sent("/api/perm"), [])

    def test_the_deck_is_off(self):
        self.pd.mark_down()
        self.assertIsNone(self.answer(self.ask()))


class OpenCode(Case):
    """The recording has three turns: a shell command, one that was denied, and a todo list."""

    def setUp(self):
        super().setUp()
        self.out = io.StringIO()
        self.bridge = self.opencode.Bridge(self.pd, self.out)

    def slim(self, e):
        """What opencode_plugin.js passes on."""
        d = e["data"]
        m = {"type": e["type"], "event": e["id"], "sessionID": d.get("sessionID"),
             "directory": (e.get("location") or {}).get("directory")}
        m.update({k: d[k] for k in ("id", "name", "input", "model", "tokens", "cost", "text", "action", "resources",
                                    "source", "requestID", "parentID") if k in d})
        if e["type"] == "session.inbox.enqueued":
            m["text"] = d["item"]["payload"]["text"]
        return m

    def feed(self, stop=None, **changes):
        for e in recorded("opencode", "events.jsonl"):
            self.bridge.handle(dict(self.slim(e), **changes))
            if e["type"] == stop:
                return

    def told(self):
        return [json.loads(line) for line in self.out.getvalue().splitlines()]

    def test_turns(self):
        self.bridge.handle({"type": "model", "key": "fake/fake-1", "name": "Fake One", "context": 48200})
        with mock.patch.object(self.bridge, "ask"):
            self.feed()
            self.feed()  # a second window reports the same events
        states = self.states()
        self.assertEqual(states[:4], [("idle", "Session started"), ("thinking", "RUN ocbash"),
                                      ("tool", "$ touch oc1"), ("thinking", "$ touch oc1")])
        self.assertEqual(states.count(("done", "All done")), 3)
        self.assertIn(("thinking", "Failed: $ touch oc1"), states)
        self.assertEqual(self.sent("/api/tasks")[0]["items"], [["One", "c"], ["Two", "a"]])
        s = self.sent("/api/status")
        self.assertEqual([(x["model"], x["ctx"]) for x in s], [("Fake One", 25)])  # only when it changes
        self.assertTrue(all(e["agent"] == "opencode" and e["send"] for e in self.sent("/api/event")))

    def test_answers_from_the_deck(self):
        self.feed(stop="permission.asked")
        self.decide("always")
        self.until(self.told)
        reply = self.told()[0]
        self.assertEqual((reply["do"], reply["decision"]), ("reply", "once"))  # its own "always" is permanent
        self.until(lambda: not self.bridge.asked)
        asked = [self.slim(e) for e in recorded("opencode", "events.jsonl") if e["type"] == "permission.asked"][0]
        self.bridge.handle(dict(asked, event="e2", id="per_2"))
        self.until(lambda: len(self.told()) == 2)
        self.assertEqual((self.told()[1]["requestID"], len(self.sent("/api/perm"))), ("per_2", 1))

    def test_denied_on_the_deck(self):
        self.feed(stop="permission.asked")
        self.decide("deny")
        self.until(self.told)
        self.assertEqual((self.told()[0]["decision"], self.told()[0]["message"]), ("reject", "Denied on the PlayDeck."))

    def test_answered_or_interrupted_in_opencode(self):
        for over in ("permission.replied", "session.execution.interrupted"):
            with self.subTest(over):
                self.bridge.events.clear()
                self.feed(stop="permission.asked")
                self.until(lambda: mock_device.permissions)
                rid = next(iter(self.bridge.asked))
                session = next(iter(self.bridge.sessions))
                self.bridge.handle({"type": over, "sessionID": session, "requestID": rid})
                self.until(lambda: not mock_device.permissions and not self.bridge.asked)
                self.assertEqual(self.told(), [])

    def test_a_subagent_is_part_of_its_session(self):
        with mock.patch.object(self.bridge, "ask"):
            self.feed(stop="session.execution.started")
            self.bridge.handle({"type": "session.created", "sessionID": "child",
                                "parentID": next(iter(self.bridge.sessions))})
            before = len(self.states())
            self.bridge.handle({"type": "session.inbox.enqueued", "sessionID": "child", "text": "Look around"})
            self.bridge.handle({"type": "session.execution.succeeded", "sessionID": "child"})
            self.assertEqual(len(self.states()), before)
            self.bridge.handle({"type": "session.tool.input.started", "sessionID": "child", "id": "c", "name": "read"})
            self.bridge.handle({"type": "session.tool.called", "sessionID": "child", "id": "c", "input": {"path": "a/b.py"}})
        self.assertEqual(self.states()[-1], ("tool", "Reading b.py"))
        self.assertEqual(len({e["sid"] for e in self.sent("/api/event")}), 1)

    def test_a_prompt_from_the_deck(self):
        self.feed(stop="session.created")
        s = next(iter(self.bridge.sessions.values()))
        mock_device.pending_cmds[s.base["sid"]] = "Run the tests"
        t = threading.Thread(target=self.bridge.poll_forever, args=(0.05,), daemon=True)
        t.start()
        self.until(self.told)
        self.bridge.closed = True
        t.join(5)
        self.assertEqual(self.told(), [{"do": "prompt", "sessionID": s.id, "text": "Run the tests"}])
        self.assertEqual(self.states()[-1], ("thinking", "Run the tests"))

    def test_sessions_end_with_opencode(self):
        lines = [json.dumps(self.slim(e)) for e in recorded("opencode", "events.jsonl")[:3]]
        self.opencode.bridge(self.pd, lines + ["not json"], self.out)
        self.assertEqual(self.states()[-1], ("end", ""))

    def test_tools_have_names_the_deck_knows(self):
        for name, inp, line in (("write", {"path": "a/x.py"}, "Writing x.py"), ("glob", {"pattern": "*.c"}, "Searching *.c"),
                                ("edit", {"filePath": "a/x.py"}, "Editing x.py"), ("my_tool", {}, "my_tool"),
                                ("webfetch", {"url": "https://a.b/c"}, "Fetching a.b/c"), (None, None, "Tool")):
            self.assertEqual(self.pd.describe_tool(*self.opencode.tool_call(name, inp), "")[0], line)


class Copilot(Case):
    def setUp(self):
        super().setUp()
        self.copilot = self.agents.copilot
        for name in ("COPILOT_HOME", "COPILOT_LOADER_PID"):
            os.environ.pop(name, None)
        os.environ["COPILOT_CLI"] = "1"
        p = mock.patch.object(self.agents, "start_listener")
        p.start()
        self.addCleanup(p.stop)

    def folder(self, session_id, events=None):
        path = os.path.join(self.home, ".copilot", "session-state", session_id)
        os.makedirs(path, exist_ok=True)
        if events:
            shutil.copy(os.path.join(FIXTURES, "copilot", events), os.path.join(path, "events.jsonl"))
        return path

    def home_dir(self):
        return mock.patch.object(self.copilot, "home", return_value=os.path.join(self.home, ".copilot"))

    def play(self, name, stop_before=None):
        with self.home_dir():
            for data in recorded("copilot", name + ".jsonl"):
                if data["hook_event_name"] == stop_before:
                    return
                self.copilot.handle_hook(self.pd, data)

    def in_order(self):
        return [(e["st"], e["txt"]) for e in sorted(self.sent("/api/event"), key=lambda e: e["ts"])]

    def test_a_turn_with_tasks_and_context(self):
        sid = recorded("copilot", "work.jsonl")[0]["session_id"]
        folder = self.folder(sid, "work-events.jsonl")
        db = sqlite3.connect(os.path.join(folder, "session.db"))
        db.execute("CREATE TABLE todos (id TEXT PRIMARY KEY, title TEXT, status TEXT)")
        db.executemany("INSERT INTO todos VALUES (?, ?, ?)", [("a", "Find the bug", "done"), ("b", "Fix", "in_progress"),
                                                              ("c", "Ask", "blocked")])
        db.commit()
        db.close()
        self.play("work")
        self.assertEqual(self.in_order()[1], ("thinking", "RUN copwork"))  # not in the order they arrived
        self.assertIn(("tool", "Writing n1.txt"), self.states())
        self.assertIn(("tool", "$ ls nowhere"), self.states())
        self.assertEqual([s for s, _ in self.in_order()][-2:], ["done", "end"])
        self.assertEqual(self.sent("/api/tasks")[0]["items"], [["Find the bug", "c"], ["Fix", "a"], ["Ask", "p"]])
        self.assertEqual(self.sent("/api/status")[0]["ctx"], 9)
        self.assertEqual({(e["agent"], e["ui"], e["send"]) for e in self.sent("/api/event")}, {("copilot", "cli", False)})

    def test_shows_that_it_asks_but_never_answers(self):
        self.play("perm", stop_before="PostToolUse")
        self.assertEqual(self.in_order()[-1], ("waiting", "Run command: touch c1"))
        self.assertEqual(self.sent("/api/perm"), [])
        self.assertNotIn("PermissionRequest", self.copilot.EVENTS)  # its "allow" beats the user's deny rules
        self.assertFalse(hasattr(self.copilot, "handle_permission"))

    def test_a_question(self):
        self.play("ask", stop_before="PostToolUse")
        self.assertEqual(self.in_order()[-1], ("waiting", "Question waiting in Copilot"))

    def test_a_subagent_does_not_end_the_turn(self):
        self.play("task", stop_before="SessionEnd")
        states = [s for s, _ in self.in_order()]
        self.assertEqual((states.count("done"), states[-1]), (1, "done"))
        self.assertIn(("tool", "Agent: Look around"), self.states())

    def test_an_error_is_readable(self):
        self.play("error", stop_before="SessionEnd")
        self.assertEqual(self.in_order()[-1], ("error", "No credit left"))

    def test_an_interrupted_turn(self):
        self.play("interrupt", stop_before="SessionEnd")
        live = next(iter(self.agents.live_sessions(self.pd).values()))
        self.assertTrue(live["busy"])
        self.folder(live["id"], "interrupt-events.jsonl")
        with self.home_dir():
            self.copilot.watch(self.pd, live)
        self.assertEqual(self.states()[-1], ("idle", "Interrupted"))
        self.assertFalse(next(iter(self.agents.live_sessions(self.pd).values()))["busy"])

    def test_nothing_personal_leaves(self):
        for name in ("work", "perm", "ask", "task", "error"):
            self.play(name)
        text = json.dumps(mock_device.log_lines)
        self.assertNotIn("/home/user", text)
        self.assertNotIn("3 row(s)", text)

    def test_connect_and_disconnect(self):
        with self.home_dir():
            self.assertIn("connected", self.copilot.connect(self.pd))
            self.assertIn("already", self.copilot.connect(self.pd))
            self.assertTrue(self.copilot.connected(self.pd))
            self.assertIn("disconnected", self.copilot.disconnect(self.pd))
            self.assertFalse(self.copilot.connected(self.pd))

    def hook_command(self):
        command = self.copilot.hook_commands(self.pd)
        if sys.platform == "win32":
            return ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command["powershell"]]
        return ["bash", "-c", command["bash"]]

    def run_hook(self, data):
        r = subprocess.run(self.hook_command(), input=json.dumps(data).encode(), stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, timeout=60)
        self.assertEqual((r.returncode, r.stdout), (0, b""), r.stderr)  # anything else could block the tool

    def test_the_real_hook_command(self):
        self.pd.refresh_copy(create=True)
        data = recorded("copilot", "work.jsonl")[0]
        self.run_hook(dict(data, prompt="It's \"quoted\" $HOME caf\u00e9"))
        end = time.time() + 30  # starting PowerShell twice can take a while
        while not self.sent("/api/event") and time.time() < end:
            time.sleep(0.05)
        self.assertEqual(self.states()[0], ("thinking", 'It\'s "quoted" $HOME cafe'))

    def test_the_hook_command_without_the_helper(self):
        self.run_hook(recorded("copilot", "work.jsonl")[1])


class Listener(Case):
    def setUp(self):
        super().setUp()
        self.live = {"agent": "codex", "id": "abc", "source": "codex-tui", "pid": os.getpid(), "program": "codex",
                     "base": self.agents.base_fields(self.pd, self.codex, "abc", "/x/proj")}
        self.sid = self.live["base"]["sid"]
        self.pd.write_json(self.agents.live_path(self.pd, self.sid), self.live)

    def start(self):
        t = threading.Thread(target=self.agents.listen, args=(self.pd, 0.05), daemon=True)
        t.start()
        return t

    def test_delivers_and_introduces(self):
        got = []
        with mock.patch.object(self.codex, "deliver", lambda pd, live, text: got.append((live["id"], text)) or True):
            t = self.start()
            self.until(lambda: self.sid in mock_device.sessions)  # the deck didn't know it
            mock_device.pending_cmds[self.sid] = "Run the tests"
            self.until(lambda: got)
            self.agents.forget(self.pd, self.sid)
            t.join(5)
        self.assertFalse(t.is_alive())  # the last session is gone
        self.assertEqual(got, [("abc", "Run the tests")])
        self.assertFalse(os.path.exists(self.agents.listener_path(self.pd)))

    def test_a_codex_that_cannot_be_watched_leaves_after_a_while(self):
        live = dict(self.live, pid=None, seen=time.time())
        self.assertTrue(self.codex.alive(self.pd, live))
        self.assertFalse(self.codex.alive(self.pd, dict(live, seen=time.time() - self.codex.IDLE_END_S - 1)))
        with mock.patch.object(sys, "platform", "win32"), mock.patch.object(os, "kill") as kill:
            self.assertTrue(self.codex.alive(self.pd, dict(live, pid=os.getpid())))
        kill.assert_not_called()  # it would send Ctrl+C

    def test_a_dead_codex_leaves_the_deck(self):
        with mock.patch.object(self.codex, "alive", return_value=False):
            t = self.start()
            t.join(5)
        self.assertEqual(self.states(), [("end", "")])
        self.assertEqual(self.agents.live_sessions(self.pd), {})

    def test_a_session_that_just_ended_is_not_shown_again(self):
        sessions = self.agents.live_sessions(self.pd)
        self.agents.forget(self.pd, self.sid)  # its last hook, while the listener was asking
        self.agents.poll(self.pd, self.pd.load_config(), sessions, None,
                         lambda sid: os.path.exists(self.agents.live_path(self.pd, sid)))
        self.assertEqual(self.states(), [])

    def test_a_prompt_that_fails_is_shown(self):
        with mock.patch.object(self.codex, "deliver", return_value=False):
            mock_device.pending_cmds[self.sid] = "Run the tests"
            sessions = self.agents.live_sessions(self.pd)
            self.agents.poll(self.pd, self.pd.load_config(), sessions,
                             lambda sid, text: self.codex.deliver(self.pd, sessions[sid], text))
        self.assertEqual(self.states()[-1][0], "error")

    def test_only_one_runs(self):
        with mock.patch.object(self.agents.subprocess, "Popen") as popen:
            self.agents.start_listener(self.pd)
            self.agents.start_listener(self.pd)
        self.assertEqual(popen.call_count, 1)

    def test_a_prompt_cannot_become_an_option(self):
        with mock.patch.object(self.codex.subprocess, "run") as run:
            run.return_value.returncode = 0
            self.assertTrue(self.codex.deliver(self.pd, self.live, "--help"))
        self.assertEqual(run.call_args[0][0], ["codex", "queue", "--thread=abc", "--message=--help"])


class Connecting(Case):
    def setUp(self):
        super().setUp()
        p = mock.patch.object(shutil, "which", return_value=None)
        p.start()
        self.addCleanup(p.stop)
        self.hooks = os.path.join(self.home, ".codex", "hooks.json")

    def write(self, text):
        os.makedirs(os.path.dirname(self.hooks), exist_ok=True)
        with open(self.hooks, "w", encoding="utf-8") as f:
            f.write(text)

    def read(self):
        with open(self.hooks, encoding="utf-8") as f:
            return f.read()

    def connect(self, *names):
        return self.run_cmd(self.agents.cmd_connect, self.pd, list(names))

    def test_codex_keeps_the_users_hooks(self):
        mine = {"hooks": {"Stop": [{"hooks": [{"type": "command", "command": "say done"}]}]}, "description": "łąka"}
        self.write(json.dumps(mine, ensure_ascii=False))
        self.assertIn("Trust all", self.connect("codex"))
        now = json.loads(self.read())
        self.assertEqual(now["hooks"]["Stop"][0], mine["hooks"]["Stop"][0])  # first: trust goes by position
        self.assertEqual(len(now["hooks"]["Stop"]), 2)
        self.assertEqual(set(now), {"hooks", "description"})  # Codex refuses fields it doesn't know
        self.assertNotIn("async", now["hooks"]["PermissionRequest"][0]["hooks"][0])
        self.assertEqual(mock_device.agents["codex"]["on"], True)
        before = self.read()
        self.assertIn("already", self.connect("codex"))
        self.assertEqual(self.read(), before)
        self.run_cmd(self.agents.cmd_disconnect, self.pd, ["codex"])
        self.assertEqual(json.loads(self.read()), mine)
        self.assertEqual(mock_device.agents["codex"]["on"], False)

    def test_files_it_cannot_read_are_left_alone(self):
        for text in ('{"hooks": {', "[]", '{"hooks": []}', '{"hooks": {"Stop": {}}}'):
            self.write(text)
            with self.assertRaises(SystemExit):
                self.connect("codex")
            self.assertEqual(self.read(), text)

    def test_opencode(self):
        self.assertIn("connected", self.connect("opencode"))
        with open(self.opencode.plugin_path(), encoding="utf-8") as f:
            self.assertIn("deck_agents/opencode_plugin.js", f.read())
        self.assertTrue(os.path.exists(os.path.join(self.state, "deck_agents", "opencode_plugin.js")))
        self.assertTrue(self.opencode.connected(self.pd))
        self.run_cmd(self.agents.cmd_disconnect, self.pd, ["opencode"])
        self.assertFalse(self.opencode.connected(self.pd))

    def test_opencode_1_is_refused(self):
        with mock.patch.object(self.opencode, "version", return_value=1), self.assertRaises(SystemExit):
            self.connect("opencode")
        self.assertFalse(self.opencode.connected(self.pd))

    def test_an_old_deck_needs_an_update(self):
        with mock.patch.object(mock_device.Handler, "v1", True):
            with self.assertRaises(SystemExit) as e:
                self.connect("codex")
            self.assertIn("firmware", str(e.exception))
            self.assertFalse(os.path.exists(self.hooks))
            # Claude Code goes on as before with such a deck
            self.write(json.dumps({"hooks": {"Stop": [{"hooks": [{"command": "x hook --agent codex"}]}]}}))
            self.pd.handle_hook({"hook_event_name": "SessionStart", "session_id": "s1"})
            self.assertFalse(self.pd.device_down())
        self.assertEqual(self.states(), [("idle", "Session started")])

    def test_setup_offers_the_others(self):
        self.write("{}")
        with mock.patch.object(self.pd.time, "sleep"):
            out = self.run_cmd(self.pd.cmd_setup, [])
        self.assertIn("ALSO ON THIS COMPUTER, NOT CONNECTED: Codex", out)
        self.connect("codex")
        with mock.patch.object(self.pd.time, "sleep"):
            self.assertNotIn("ALSO", self.run_cmd(self.pd.cmd_setup, []))

    def test_with_claude_set_up_the_others_still_connect(self):
        """Claude Code's plugin and pairing don't cover the others: each has its own hooks."""
        copilot = self.agents.copilot
        self.write("{}")
        os.makedirs(copilot.home())
        with mock.patch.object(self.pd.time, "sleep"):
            self.assertIn("READY", self.run_cmd(self.pd.cmd_setup, []))
            with mock.patch.dict(os.environ):
                os.environ.pop("CLAUDE_CODE_ENTRYPOINT", None)  # now from Codex, or a terminal
                with mock.patch.object(self.pd, "claude_connected", return_value=True):
                    table = self.run_cmd(self.pd.deck_agents.cmd_agents, self.pd, [])
                    out = self.run_cmd(self.pd.cmd_setup, ["codex", "Copilot"])
                    after = self.run_cmd(self.pd.deck_agents.cmd_agents, self.pd, [])
        self.assertRegex(table, r"claude +Claude Code +connected\n")
        self.assertRegex(table, r"codex +Codex +NOT connected\n")
        self.assertIn("connect codex copilot", table)
        self.assertIn("Already paired", out)
        self.assertIn("Codex: connected.", out)
        self.assertIn("Copilot: connected.", out)
        self.assertNotIn("Claude Code sessions", out)
        self.assertTrue(self.codex.connected(self.pd) and copilot.connected(self.pd))
        self.assertRegex(after, r"codex +Codex +connected, but nothing heard")
        with mock.patch.object(self.pd, "read_stdin_json", return_value=recorded("codex", "plan.jsonl")[1]), \
                mock.patch.object(self.agents, "start_listener"):
            self.agents.run(self.pd, "hook", "codex")
        self.assertRegex(self.run_cmd(self.pd.deck_agents.cmd_agents, self.pd, []), r"codex +Codex +connected\n")

    def test_an_older_plugin_does_not_break_the_others(self):
        """Up to 0.3.1, Claude Code's plugin puts its own playdeck.py in STATE_DIR at every start."""
        self.connect("codex")
        old = os.path.join(self.state, "playdeck.py")
        with open(old, "w", encoding="utf-8") as f:
            f.write("raise SystemExit('knows only Claude Code')")
        self.assertIn(self.pd.HELPER_DIR.replace("\\", "/"), self.agents.runner_command(self.pd, self.codex).replace("\\", "/"))
        r = subprocess.run([sys.executable, os.path.join(self.pd.HELPER_DIR, "playdeck.py"), "agents"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        self.assertIn(b"nothing heard", r.stdout)

    def test_own_keys_reach_the_deck(self):
        self.pd.save_config(dict(self.pd.load_config(), agents={"codex": {"keys": {"cli": {"talk": "tap f5"}}}}))
        self.connect("codex")
        self.assertEqual(mock_device.agents["codex"]["keys"]["cli"], {"talk": "tap f5", "stop": "tap esc"})


class Reporting(Case):
    """Antigravity and Grok Build: hooks in the background that only report."""

    def setUp(self):
        super().setUp()
        self.grok, self.antigravity = self.agents.grok, self.agents.antigravity
        for name in ("GROK_HOME", "GROK_SESSION_ID"):
            os.environ.pop(name, None)
        os.environ["PLAYDECK_PARENT"] = str(os.getpid())
        for p in (mock.patch.object(self.agents, "start_listener"), mock.patch.object(shutil, "which", return_value=None),
                  mock.patch.object(os.path, "expanduser", lambda p: p.replace("~", self.home))):
            p.start()
            self.addCleanup(p.stop)

    def play(self, agent, name, only=None, **changes):
        steps = recorded(agent.ID, name + ".jsonl")
        for data in steps[slice(*only) if only else slice(None)]:
            agent.handle_hook(self.pd, dict(data, **changes))

    def in_order(self):
        return [(e["st"], e["txt"]) for e in sorted(self.sent("/api/event"), key=lambda e: e["ts"])]

    def live(self):
        return list(self.agents.live_sessions(self.pd).values())

    def write(self, path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(data if isinstance(data, str) else json.dumps(data))

    def load(self, path):
        with open(path, encoding="utf-8") as f:
            return json.load(f)


class Grok(Reporting):
    def test_a_turn_that_asks(self):
        self.play(self.grok, "work")
        self.assertEqual(self.in_order()[:1] + self.in_order()[2:], [
            ("idle", "Session started"), ("tool", "$ curl -s http://127.0.0.1:1/x"),
            ("waiting", "Approval waiting in Grok Build"), ("thinking", "$ curl -s http://127.0.0.1:1/x"),
            ("done", "All done."), ("end", "")])
        self.assertEqual(self.live(), [])  # the "shutdown" Stop after the end doesn't bring it back
        first = self.sent("/api/event")[0]
        self.assertEqual((first["agent"], first["ui"], first["send"], first["proj"]), ("grok", "cli", False, "proj"))

    def test_the_prompt_can_come_first(self):
        self.play(self.grok, "question", only=(0, 4))
        self.assertEqual([s for s, _ in self.states()], ["thinking", "tool", "waiting"])
        self.assertEqual(self.states()[-1][1], "Question waiting in Grok Build")
        self.assertTrue(self.sent("/api/agents") or not self.grok.connected(self.pd))

    def test_tasks(self):
        self.play(self.grok, "tasks", only=(0, 4))
        self.assertEqual(self.sent("/api/tasks")[-1]["items"], [["First", "a"], ["Second", "p"]])
        sid = self.live()[0]["base"]
        self.grok.update_tasks(self.pd, sid, {"merge": True, "todos": [
            {"id": "1", "status": "completed"}, {"id": "3", "content": "Third", "status": "in_progress"},
            {"id": "2", "status": "cancelled"}]})
        self.assertEqual(self.sent("/api/tasks")[-1]["items"], [["First", "c"], ["Third", "a"]])

    def test_a_subagent_belongs_to_its_session(self):
        self.play(self.grok, "subagent")
        self.assertEqual(len({e["sid"] for e in self.sent("/api/event")}), 1)
        self.assertEqual(self.in_order()[4:], [
            ("thinking", "Agent: Look around"), ("done", "All done."), ("tool", "$ ls"), ("thinking", "$ ls"),
            ("done", "Finished - your turn"), ("thinking", "A subagent finished"), ("done", "All done."), ("end", "")])

    def test_an_interrupted_turn(self):
        folder = os.path.join(self.home, "session")
        self.write(os.path.join(folder, "updates.jsonl"), "")
        self.play(self.grok, "interrupt", only=(0, 4), transcript_path=os.path.join(folder, "updates.jsonl"))
        self.grok.watch(self.pd, self.live()[0])  # no events.jsonl yet
        events = recorded("grok", "interrupt-events.jsonl")
        self.write(os.path.join(folder, "events.jsonl"), "".join(json.dumps(e) + "\n" for e in events[:7]))
        self.grok.watch(self.pd, self.live()[0])
        self.assertEqual(self.states()[-1][0], "waiting")
        allowed = events[:7] + [dict(events[7], decision="allow")]
        self.write(os.path.join(folder, "events.jsonl"), "".join(json.dumps(e) + "\n" for e in allowed))
        self.grok.watch(self.pd, self.live()[0])
        self.assertEqual(self.states()[-1], ("tool", "$ curl -s http://127.0.0.1:1/x"))
        self.write(os.path.join(folder, "events.jsonl"), "".join(json.dumps(e) + "\n" for e in events))
        self.grok.watch(self.pd, self.live()[0])
        self.assertEqual(self.states()[-1], ("idle", "Interrupted"))
        self.assertFalse(self.live()[0]["busy"])

    def test_context(self):
        path = os.path.join(self.home, "s", "updates.jsonl")
        self.write(os.path.join(self.home, "s", "signals.json"), {"contextWindowUsage": 10, "primaryModelId": "grok-5"})
        self.play(self.grok, "work", only=(0, 6), transcript_path=path)
        self.assertEqual([(s["model"], s["ctx"]) for s in self.sent("/api/status")], [("grok-5", 10)] * 2)

    def test_the_next_session_in_the_same_window(self):
        self.play(self.grok, "tasks", only=(0, 5))
        self.play(self.grok, "work", only=(0, 2))
        self.assertEqual(len(self.live()), 1)
        self.assertEqual([st for st, _ in self.states()].count("end"), 1)

    DESKTOP = {"conversation_id": "c1", "generation_id": "g", "model": "grok-5", "cursor_version": "3.36.17",
               "workspace_roots": ["/Users/me/shop"], "user_email": "someone@example.com", "transcript_path": None}

    def desktop(self, name, **fields):
        self.grok.handle_hook(self.pd, dict(self.DESKTOP, hook_event_name=name, **fields))

    def test_the_desktop_app(self):
        """From its documentation: it can't run without an account."""
        self.desktop("preToolUse", tool_name="Shell", tool_input={"command": "ls"})  # before its first prompt here
        self.assertEqual(self.sent("/api/event"), [])
        self.desktop("beforeSubmitPrompt", prompt="Fix it", attachments=[])
        self.desktop("preToolUse", tool_name="Shell", tool_input={"command": "npm test", "working_directory": "/x"})
        self.desktop("postToolUseFailure", tool_name="Shell", tool_input={"command": "npm test"}, error_message="no")
        self.desktop("preToolUse", tool_name="MCP:search_docs", tool_input={"q": "x"})
        self.desktop("preToolUse", tool_name="Read", tool_input={"file_path": "/Users/me/shop/a.py"})
        self.desktop("preCompact", trigger="auto", context_usage_percent=85)
        self.desktop("stop", status="completed", loop_count=0)
        self.desktop("beforeSubmitPrompt", prompt="Again")
        self.desktop("stop", status="aborted", loop_count=0)
        self.desktop("stop", status="error", loop_count=0)
        self.desktop("sessionEnd", session_id="c1", reason="window_close", is_background_agent=False)
        self.assertEqual(self.states(), [
            ("thinking", "Fix it"), ("tool", "$ npm test"), ("thinking", "Failed: $ npm test"),
            ("tool", "MCP: search_docs"), ("tool", "Reading a.py"), ("thinking", "Compacting the conversation..."),
            ("done", "Finished - your turn"), ("thinking", "Again"), ("idle", "Interrupted"),
            ("error", "The turn failed"), ("end", "")])
        self.assertEqual({(e["ui"], e["proj"]) for e in self.sent("/api/event") if e["st"] != "end"}, {("vscode", "shop")})
        self.assertIn(85, [s.get("ctx") for s in self.sent("/api/status")])
        self.assertNotIn("example.com", json.dumps(mock_device.log_lines))

    def test_agents_in_the_cloud_are_left_out(self):
        self.desktop("beforeSubmitPrompt", prompt="Fix it", is_background_agent=True)
        self.assertEqual(mock_device.log_lines, [])

    def test_how_long_sessions_stay(self):
        self.desktop("beforeSubmitPrompt", prompt="Fix it")
        live = self.live()[0]
        self.assertIsNone(live["pid"])  # the app's processes say nothing about one of its sessions
        self.assertTrue(self.grok.alive(self.pd, dict(live, seen=time.time() - 3600)))
        self.assertFalse(self.grok.alive(self.pd, dict(live, busy=False, seen=time.time() - 3600)))
        self.desktop("beforeSubmitPrompt", prompt="Fix it", cursor_version="2026.12.23-045d656", conversation_id="c2")
        self.assertEqual({s["pid"] for s in self.live()}, {None, os.getpid()})

    def test_settings(self):
        mine = {"version": 1, "hooks": {"stop": [{"command": "say done"}], "afterFileEdit": [{"command": "fmt"}]}}
        self.write(self.grok.desktop_hooks(), mine)
        self.assertIn("the desktop app (Cursor)).", self.run_cmd(self.agents.cmd_connect, self.pd, ["cursor"]))
        self.assertFalse(os.path.exists(self.grok.terminal_hooks()))
        now = self.load(self.grok.desktop_hooks())
        self.assertEqual(now["hooks"]["stop"][0], mine["hooks"]["stop"][0])
        self.assertEqual(now["hooks"]["afterFileEdit"], mine["hooks"]["afterFileEdit"])
        self.assertEqual(set(now["hooks"]), set(self.grok.DESKTOP_EVENTS) | {"afterFileEdit"})
        self.assertIn("already", self.grok.connect(self.pd))
        os.makedirs(self.grok.terminal_home())
        self.assertIn("(Cursor) and the terminal version)", self.grok.connect(self.pd))
        self.assertEqual(set(self.load(self.grok.terminal_hooks())["hooks"]), set(self.grok.TERMINAL_EVENTS))
        self.assertNotIn("PermissionRequest", self.grok.TERMINAL_EVENTS)
        self.run_cmd(self.agents.cmd_disconnect, self.pd, ["grok"])
        self.assertEqual(self.load(self.grok.desktop_hooks()), mine)
        self.assertFalse(self.grok.connected(self.pd))

    def test_settings_it_cannot_read_are_left_alone(self):
        for text in ("{", "[]", '{"hooks": []}', '{"hooks": {"stop": {}}}'):
            self.write(self.grok.desktop_hooks(), text)
            with self.assertRaises(self.agents.CantConnect):
                self.grok.connect(self.pd)
            with open(self.grok.desktop_hooks(), encoding="utf-8") as f:
                self.assertEqual(f.read(), text)


class Antigravity(Reporting):
    def summary(self, status, waiting=0, step=3, parent="", me=None):
        """Its databases, as far as they're used."""
        folder, me = os.path.join(self.home, ".gemini", "antigravity-cli"), me or self.live()[0]["id"]
        os.makedirs(os.path.join(folder, "conversations"), exist_ok=True)
        db = sqlite3.connect(os.path.join(folder, "conversation_summaries.db"))
        db.execute("CREATE TABLE IF NOT EXISTS conversation_summaries (conversation_id text PRIMARY KEY, status text, "
                   "parent_conversation_id text, has_waiting_steps numeric)")
        db.execute("REPLACE INTO conversation_summaries VALUES (?, ?, ?, ?)",
                   (me, "CASCADE_RUN_STATUS_" + status, parent, waiting))
        db.commit()
        db.close()
        db = sqlite3.connect(os.path.join(folder, "conversations", me + ".db"))
        db.execute("CREATE TABLE IF NOT EXISTS steps (idx integer PRIMARY KEY, step_type integer, status integer)")
        db.execute("REPLACE INTO steps VALUES (2, 132, ?)", (step,))
        db.commit()
        db.close()

    def look(self):
        self.antigravity.watch(self.pd, self.live()[0])
        return self.states()[-1]

    def start(self, name, only):
        path = os.path.join(self.home, ".gemini", "antigravity-cli", "brain", "x", "transcript.jsonl")
        self.play(self.antigravity, name, only=only, transcriptPath=path)

    def test_a_turn(self):
        self.play(self.antigravity, "work")
        self.assertEqual(self.in_order()[:1] + self.in_order()[2:], [
            ("idle", "Session started"), ("tool", "$ touch made.txt"), ("thinking", "$ touch made.txt"),
            ("done", "Finished - your turn")])
        first = self.sent("/api/event")[0]
        self.assertEqual((first["agent"], first["ui"], first["send"], first["proj"]), ("antigravity", "cli", False, "proj"))
        self.assertEqual(self.live()[0]["folder"], "/Users/me/.gemini/antigravity-cli")

    def test_tasks(self):
        self.play(self.antigravity, "tasks")
        self.assertEqual(self.sent("/api/tasks")[-1]["items"], [["First", "c"], ["Second", "a"], ["Third", "c"]])

    def test_a_subagent_that_goes_on_alone(self):
        self.play(self.antigravity, "subagent", only=(0, 17))
        self.assertTrue(self.live()[0]["busy"])
        self.play(self.antigravity, "subagent", only=(17, None))
        self.assertEqual(len({e["sid"] for e in self.sent("/api/event")}), 1)
        self.assertEqual([st for st, _ in self.in_order()],
                         ["idle", "thinking", "tool", "thinking", "tool", "done", "thinking", "done", "thinking", "done"])
        self.assertIn(("tool", "Agent: Looker"), self.states())
        self.assertFalse(self.live()[0]["busy"])

    def test_a_question(self):
        self.start("ask", None)
        self.assertEqual(self.states()[-1], ("waiting", "Question waiting in Antigravity"))
        self.summary("RUNNING")
        self.assertEqual(self.look()[0], "waiting")  # a hook said so, and only a hook takes it back

    def test_waiting_for_an_approval(self):
        self.start("work", (0, 3))
        self.assertEqual(self.look()[0], "tool")  # no databases: unknown
        self.summary("RUNNING", step=2)
        self.assertEqual(self.look()[0], "tool")
        self.summary("RUNNING", step=9)
        self.assertEqual(self.look(), ("waiting", "Waiting for you in Antigravity"))
        before = len(self.states())
        self.look()
        self.assertEqual(len(self.states()), before)
        self.summary("RUNNING", step=2)
        self.assertEqual(self.look(), ("tool", "$ touch made.txt"))

    def test_a_subagent_waiting_for_an_approval(self):
        self.start("subagent", (0, 11))
        self.summary("IDLE")
        self.summary("RUNNING", step=9, parent=self.live()[0]["id"], me="child")
        self.assertEqual(self.look()[0], "waiting")

    def test_an_interrupted_turn(self):
        self.start("work", (0, 3))
        self.summary("IDLE", step=6)
        self.assertEqual(self.look()[0], "tool")  # perhaps its Stop hook is on the way
        self.assertEqual(self.look(), ("idle", "Interrupted"))
        self.assertFalse(self.live()[0]["busy"])

    def test_a_hook_is_newer_than_the_databases(self):
        self.start("work", (0, 3))
        self.summary("RUNNING", step=9)
        before = self.live()[0]
        self.start("work", (3, 4))
        self.antigravity.watch(self.pd, before)
        self.assertEqual(self.states()[-1][0], "thinking")

    def test_late_steps_change_nothing(self):
        self.play(self.antigravity, "work", only=(0, 3))
        self.play(self.antigravity, "work", only=(7, 8))
        self.play(self.antigravity, "work", only=(3, 4))
        self.assertFalse(self.live()[0]["turn"] or self.live()[0]["busy"])
        self.assertEqual(self.in_order()[-1][0], "done")

    def test_failures(self):
        stop = recorded("antigravity", "work.jsonl")[-1]
        for fields, state in (({"terminationReason": "ERROR", "error": "No quota"}, ("error", "No quota")),
                              ({"terminationReason": "USER_CANCELED"}, ("idle", "Interrupted"))):
            self.play(self.antigravity, "work", only=(0, 3))
            self.antigravity.handle_hook(self.pd, dict(stop, **fields))
            self.assertEqual(self.states()[-1], state)

    def test_the_status_line(self):
        with open(os.path.join(FIXTURES, "antigravity", "status.json"), encoding="utf-8") as f:
            data = json.load(f)
        self.antigravity.handle_hook(self.pd, data)
        self.assertEqual(mock_device.log_lines, [])  # not before the session's first prompt
        self.play(self.antigravity, "work")
        self.antigravity.handle_hook(self.pd, data)
        self.antigravity.handle_hook(self.pd, data)
        sent = self.sent("/api/status")
        self.assertEqual(len(sent), 1)
        self.assertEqual({k: sent[0].get(k) for k in ("model", "ctx", "l1n", "l1", "l1r", "l2n", "l2", "l2r")}, {
            "model": "Gemini 4 Neon (High)", "ctx": 3, "l1n": "5H LIMIT", "l1": 50, "l1r": 3600, "l2n": "7 DAYS",
            "l2": 6, "l2r": 560580})
        self.assertNotIn("example.com", json.dumps(mock_device.log_lines))

    def test_the_status_line_tells_of_an_approval_first(self):
        self.play(self.antigravity, "work", only=(0, 3))
        self.antigravity.handle_hook(self.pd, {"conversation_id": self.live()[0]["id"], "agent_state": "tool_use",
                                               "tool_confirmation_pending": True})
        self.assertEqual(self.states()[-1], ("waiting", "Approval waiting in Antigravity"))

    def test_settings(self):
        hooks, line = self.antigravity.hooks_path(), self.antigravity.cli_settings()
        mine = {"lint": {"PostToolUse": [{"matcher": "x", "hooks": [{"command": "lint"}]}]}}
        self.write(hooks, mine)
        self.write(line, {"colorScheme": "dark"})
        self.assertIn("Antigravity: connected.", self.run_cmd(self.agents.cmd_connect, self.pd, ["google"]))
        self.assertEqual(self.load(hooks)["lint"], mine["lint"])
        self.assertEqual(set(self.load(hooks)["playdeck"]), {"PreToolUse", "PostToolUse", "SessionStart", "PreInvocation", "Stop"})
        self.assertEqual("statusLine" in self.load(line), sys.platform != "win32")
        self.assertIn("already", self.antigravity.connect(self.pd))
        self.assertEqual(self.antigravity.disconnect(self.pd), "disconnected.")
        self.assertEqual((self.load(hooks), self.load(line)), (mine, {"colorScheme": "dark"}))

    @unittest.skipIf(sys.platform == "win32", "no status line there")
    def test_the_users_status_line_stays(self):
        own = {"statusLine": {"type": "command", "command": "~/mine.sh"}}
        self.write(self.antigravity.cli_settings(), own)
        self.assertIn("Your own status line stays", self.antigravity.connect(self.pd))
        self.antigravity.disconnect(self.pd)
        self.assertEqual(self.load(self.antigravity.cli_settings()), own)

    def test_gemini_cli_is_something_else(self):
        os.makedirs(os.path.join(self.home, ".gemini"))
        self.assertEqual(self.antigravity.find_cli(), None)
        if not os.path.isdir("/Applications/Antigravity.app"):
            self.assertIsNone(self.antigravity.found())


class Names(Case):
    def test_other_names(self):
        self.assertEqual(self.agents.take_names(["Cursor", "agy", "all", "ABCDEFGHJKLM"]),
                         (["grok", "antigravity", "all"], ["ABCDEFGHJKLM"]))
        self.assertEqual([a.ID for a in self.agents.pick(["cursor", "grok", "Google"])], ["grok", "antigravity"])


class InstalledHook(Case):
    def test_the_command_codex_runs(self):
        self.pd.refresh_copy(create=True)
        if sys.platform == "win32":
            with open(os.path.join(self.state, "python"), "w", encoding="utf-8") as f:
                f.write(sys.executable.replace("\\", "/") + "\n")
        self.pd.touch(self.agents.listener_path(self.pd))  # don't leave a real one behind
        r = subprocess.run(self.agents.runner_command(self.pd, self.codex), shell=True, timeout=60,
                           input=json.dumps(recorded("codex", "plan.jsonl")[1]).encode(),
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""))
        self.assertEqual(self.states(), [("thinking", "RUN code")])

    @unittest.skipIf(sys.platform == "win32", "hooks run in the foreground there")
    def test_a_command_in_the_background(self):
        self.pd.refresh_copy(create=True)
        self.pd.touch(self.agents.listener_path(self.pd))
        tmp = os.path.join(self.home, "tmp dir")
        os.makedirs(tmp)
        data = json.dumps(recorded("grok", "work.jsonl")[0]).encode()
        for helper_there in (True, False):
            r = subprocess.run(["sh", "-c", self.agents.background_command(self.pd, self.agents.grok)], timeout=60,
                               input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=dict(os.environ, TMPDIR=tmp))
            self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""))
            self.until(lambda: self.states() and not os.listdir(tmp))  # its input doesn't stay behind
            self.assertEqual(self.states(), [("idle", "Session started")])
            shutil.rmtree(self.pd.HELPER_DIR, ignore_errors=True)
        live = list(self.agents.live_sessions(self.pd).values())[0]
        self.assertEqual(live["pid"], os.getpid())

    def test_the_copy_has_everything(self):
        here = os.path.join(PLUGIN, "scripts", "deck_agents")
        have = {"deck_agents/" + f for f in os.listdir(here) if not f.startswith("__pycache__")}
        self.assertEqual(have, set(self.agents.files()))


if __name__ == "__main__":
    unittest.main()
