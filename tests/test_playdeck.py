"""Tests for the computer's side of Playdeck AI, against tools/mock_device.py's simulator.

    python3 -m unittest discover tests      (from the repo root; macOS, Linux, Windows)
"""

import contextlib
import importlib.util
import io
import json
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLUGIN = os.path.join(ROOT, "plugin")
CODE, OTHER_CODE = "ABCDEFGHJKLM", "MMMMNNNNPPPP"


def load(name, *path):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, *path))
    module = sys.modules[name] = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


mock_device = load("mock_device", "tools", "mock_device.py")
mock_device.out = lambda msg: None


class Case(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.mkdtemp(prefix="play deck ")  # a space, as in many Windows user names
        self.addCleanup(shutil.rmtree, self.home, True)
        self.state = os.path.join(self.home, ".claude", "playdeck")
        env = {"HOME": self.home, "USERPROFILE": self.home, "PLAYDECK_HOME": self.state,
               "CLAUDE_CONFIG_DIR": os.path.join(self.home, ".claude"), "CLAUDE_CODE_ENTRYPOINT": "cli"}
        patch = mock.patch.dict(os.environ, env)
        patch.start()
        self.addCleanup(patch.stop)
        self.pd = load("playdeck", "plugin", "scripts", "playdeck.py")
        mock_device.log_lines.clear()
        mock_device.sessions.clear()
        mock_device.permissions.clear()
        mock_device.pending_cmds.clear()
        mock_device.agents.clear()
        handler = type("Handler", (mock_device.Handler,), {"code": CODE})
        self.port = self.serve(handler)
        self.host = "127.0.0.1:%d" % self.port

    def serve(self, handler, ip="127.0.0.1", port=0):
        srv = ThreadingHTTPServer((ip, port), handler)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        return srv.server_address[1]

    def run_cmd(self, fn, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            fn(*args)
        return out.getvalue()

    def paths(self):
        return [r["path"] for r in mock_device.log_lines]


class Pairing(Case):
    def test_keeps_the_users_settings(self):
        self.pd.save_config({"code": OTHER_CODE, "ip": "192.0.2.1", "deck_prompts": ["Zrób to"],
                             "voice_keys": {"cli": "hold space"}, "permission_timeout": 20})
        self.pd.pair_with(self.host, "abcd-efgh-jklm")
        cfg = self.pd.load_config()
        self.assertEqual((cfg["code"], cfg["port"], cfg["permission_timeout"]), (CODE, self.port, 20))
        self.assertEqual(cfg["deck_prompts"], ["Zrób to"])
        self.assertIn("voice_keys", cfg)

    def test_an_address_is_saved_with_the_name(self):
        with mock.patch.object(self.pd, "call", return_value={"ok": True}):
            cfg = self.pd.pair_with("192.0.2.7", CODE)
        self.assertEqual((cfg["host"], cfg["ip"]), ("playdeck.local", "192.0.2.7"))

    def test_wrong_code_is_not_saved(self):
        with self.assertRaises(self.pd.CodeRejected):
            self.pd.pair_with(self.host, OTHER_CODE)
        self.assertIsNone(self.pd.load_config())


class Reconnecting(Case):
    def paired(self, **extra):
        self.pd.save_config(dict({"host": "deck.test", "ip": "127.0.0.1", "port": self.port, "code": CODE}, **extra))

    def closed_port_config(self):
        """The deck's old address is dead; its name leads to the new one."""
        self.paired(ip="127.0.0.9")
        real = self.pd.http.client.HTTPConnection

        def connect(ip, *args, **kw):
            if ip == "127.0.0.9":
                raise OSError("Host is down")
            return real(ip, *args, **kw)
        for p in (mock.patch.object(self.pd.http.client, "HTTPConnection", connect),):
            p.start()
            self.addCleanup(p.stop)

    def test_finds_a_deck_that_moved(self):
        self.closed_port_config()
        with mock.patch.object(self.pd, "resolve", return_value="127.0.0.1"):
            self.assertEqual(self.pd.send("/api/event", {"sid": "a", "st": "idle"}), {"ok": True})
        self.assertEqual(self.pd.load_config()["ip"], "127.0.0.1")

    def test_hooks_search_only_now_and_then(self):
        self.closed_port_config()
        with mock.patch.object(self.pd, "resolve", return_value=None) as resolve:
            for _ in range(3):
                with self.assertRaises(self.pd.DeckError):
                    self.pd.call(self.pd.load_config(), "/api/ping", {})
            self.assertEqual(resolve.call_count, 1)

    def test_a_new_address_does_not_undo_a_new_pairing(self):
        self.paired()
        stale = self.pd.load_config()
        self.paired(code=OTHER_CODE)
        self.pd.remember_ip(stale, "192.0.2.5")
        self.assertEqual(self.pd.load_config()["code"], OTHER_CODE)
        self.assertEqual(self.pd.load_config()["ip"], "127.0.0.1")

    def test_rejected_code_is_reported_once_per_session(self):
        self.paired(code=OTHER_CODE)

        def prompt(sid):
            return self.run_cmd(self.pd.handle_hook, {"hook_event_name": "UserPromptSubmit",
                                                      "session_id": sid, "prompt": "hi"})
        first = json.loads(prompt("session1"))
        self.assertIn("/playdeck:setup", first["hookSpecificOutput"]["additionalContext"])
        self.assertEqual(prompt("session1"), "")
        self.assertNotEqual(prompt("session2"), "")
        self.pd.pair_with(self.host, CODE)
        self.assertEqual(prompt("session3"), "")

    def test_another_device_at_the_old_address_is_not_a_rejected_code(self):
        class Router(BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_error(401)
            do_POST = do_GET

            def log_message(self, *args):
                pass
        self.paired(port=self.serve(Router))
        with mock.patch.object(self.pd, "resolve", return_value=None):
            self.assertIsNone(self.pd.send("/api/event", {"sid": "a"}))
        self.assertFalse(os.path.exists(self.pd.PROBLEM_PATH))


class Discovery(Case):
    def test_reads_an_mdns_reply(self):
        reply = bytes.fromhex("00008400000100010000000008706c61796465636b056c6f63616c0000018001"
                              "c00c00010001000000780004c0a800b8")  # captured from a deck
        self.assertEqual(self.pd.parse_mdns(reply, "playdeck.local"), "192.168.0.184")
        self.assertIsNone(self.pd.parse_mdns(reply, "printer.local"))
        for cut in range(len(reply)):
            self.assertIsNone(self.pd.parse_mdns(reply[:cut], "playdeck.local"))

    def test_lookup_gives_up_in_time(self):
        start = time.time()
        self.assertIsNone(self.pd.mdns_lookup("no-such-deck.local", 0.6))
        self.assertLess(time.time() - start, 3)

    def test_listing_usb_ports_works_here(self):
        self.assertIsInstance(self.pd.usb_ports(), list)


class Setup(Case):
    def setUp(self):
        super().setUp()
        sleep = mock.patch.object(self.pd.time, "sleep")
        sleep.start()
        self.addCleanup(sleep.stop)

    def usb(self, *answer):
        return mock.patch.object(self.pd, "usb_pairing", return_value=answer)

    def test_over_usb_needs_no_code(self):
        with self.usb(self.host, "ABCD-EFGH-JKLM", ""):
            out = self.run_cmd(self.pd.cmd_setup, [])
        self.assertIn("READY", out)
        self.assertNotIn("ABCD", out)  # the code is the key: keep it out of the conversation
        with open(self.pd.SETTINGS_PATH, encoding="utf-8") as f:
            self.assertIn("statusline", json.load(f)["statusLine"]["command"])
        self.assertIn("Already paired", self.run_cmd(self.pd.cmd_setup, []))

    def test_asks_for_the_code_without_usb(self):
        out = io.StringIO()
        with self.usb("", None, ""), mock.patch.object(self.pd, "find_deck", return_value="192.0.2.1"), \
                contextlib.redirect_stdout(out), self.assertRaises(SystemExit) as e:
            self.pd.cmd_setup([])
        self.assertEqual(e.exception.code, 3)
        self.assertIn("NEEDS CODE", out.getvalue())
        self.assertIn("READY", self.run_cmd(self.pd.cmd_setup, [self.host, CODE]))

    def test_in_a_terminal_it_asks_by_itself(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True
        for found, answers in ((self.host, [CODE]), (None, [self.host, "abcd efgh jklm"])):
            with self.subTest(found=found), self.usb("", None, ""), \
                    mock.patch.object(self.pd, "find_deck", return_value=found), \
                    mock.patch.object(self.pd.deck_agents, "unconnected", return_value=[]), \
                    mock.patch("builtins.input", side_effect=answers), \
                    mock.patch.object(sys, "stdin", Terminal()), \
                    contextlib.redirect_stdout(Terminal()) as out:
                self.pd.cmd_setup([])
                self.assertIn("READY", out.getvalue())
            os.remove(os.path.join(self.state, "config.json"))

    def test_plugged_in_but_not_on_wifi(self):
        with self.usb("", CODE, ""), self.assertRaises(SystemExit) as e:
            self.pd.cmd_setup([])
        self.assertIn("not on WiFi", str(e.exception.code))


class Ping(Case):
    def test_shows_a_hello(self):
        self.pd.pair_with(self.host, CODE)
        out = self.run_cmd(self.pd.cmd_ping, [])
        self.assertIn("showed a hello", out)
        self.assertEqual(mock_device.log_lines[-1]["req"]["proj"], os.path.basename(os.getcwd()))

    def test_older_firmware_gets_a_hello_as_a_session(self):
        route = mock_device.Handler.route

        def old_route(handler, req):
            return {"ok": True, "v": 1} if handler.path == "/api/ping" else route(handler, req)
        self.pd.pair_with(self.host, CODE)
        with mock.patch.object(mock_device.Handler, "route", old_route), mock.patch.object(self.pd.time, "sleep"):
            self.assertIn("showed a hello", self.run_cmd(self.pd.cmd_ping, []))
        self.assertEqual([r["req"].get("st") for r in mock_device.log_lines[-2:]], ["done", "end"])

    def test_says_what_is_wrong(self):
        self.pd.save_config({"host": "127.0.0.1", "ip": "127.0.0.1", "port": self.port, "code": OTHER_CODE})
        with self.assertRaises(SystemExit) as e:
            self.pd.cmd_ping([])
        self.assertIn("another pairing code", str(e.exception.code))


class Waiting(Case):
    """The background hook: takes prompts while Claude is idle, only pings while it's busy."""

    def start(self, sid):
        self.pd.pair_with(self.host, CODE)
        self.pd.BUSY_PING_S = 0
        t = threading.Thread(target=self.pd.cmd_wait, args=([],), daemon=True)
        data = {"session_id": sid, "cwd": "/x/My project"}
        with mock.patch.object(self.pd, "read_stdin_json", return_value=data):
            t.start()
            self.until(lambda: os.path.exists(self.pd.waiter_path(sid)))

        def stop():
            self.pd.remove(self.pd.waiter_path(sid))  # as when the session ends
            t.join(5)
            self.assertFalse(t.is_alive())
        self.addCleanup(stop)

    def until(self, condition):
        end = time.time() + 6
        while not condition():
            self.assertLess(time.time(), end, "timed out")
            time.sleep(0.05)

    def test_one_off_runs_get_no_waiter(self):
        """`claude -p` would never exit: it waits for its background hooks."""
        self.pd.pair_with(self.host, CODE)
        ps = mock.patch.object(self.pd.subprocess, "run")
        for entrypoint, parent, expected in (
                ("sdk-cli", "", True), ("sdk-ts", "", True), ("cli", "claude --model haiku", False),
                ("claude-vscode", "/x y/claude --output-format stream-json --permission-prompt-tool=stdio", False),
                ("claude-vscode", "/x y/claude --model haiku -p Hello", sys.platform != "win32"),
                ("cli", "claude --print Hello", sys.platform != "win32"), ("cli", "/bin/sh -c mkdir -p x", False)):
            with self.subTest(entrypoint=entrypoint, parent=parent), ps as run, \
                    mock.patch.dict(os.environ, {"CLAUDE_CODE_ENTRYPOINT": entrypoint}):
                run.return_value.stdout = parent.encode()
                self.assertEqual(self.pd.one_off_run(), expected)
        with mock.patch.dict(os.environ, {"CLAUDE_CODE_ENTRYPOINT": "sdk-cli"}), \
                mock.patch.object(self.pd, "read_stdin_json", return_value={"session_id": "s9", "cwd": "/x"}):
            self.pd.cmd_wait([])  # returns at once
        self.assertFalse(os.path.exists(self.pd.waiter_path("s9")))

    def test_a_restarted_deck_gets_its_session_back(self):
        self.start("s4")
        self.until(lambda: "s4" in mock_device.sessions)
        mock_device.sessions.clear()
        self.until(lambda: "s4" in mock_device.sessions)
        self.assertEqual([r["req"]["proj"] for r in mock_device.log_lines if r["path"] == "/api/event"][-1],
                         "My project")

    def test_a_busy_claude_keeps_in_touch_but_takes_nothing(self):
        self.start("s5")
        self.until(lambda: "/api/cmd/take" in self.paths())
        self.pd.touch(self.pd.turn_path("s5"))
        self.until(lambda: self.paths()[-2:] == ["/api/ping"] * 2)
        mock_device.pending_cmds["s5"] = "Later"
        seen = len(self.paths())
        self.until(lambda: len(self.paths()) > seen + 1)
        self.assertEqual(mock_device.pending_cmds.pop("s5"), "Later")


class Approvals(Case):
    """Approvals answered in the terminal or VS Code must not stay on the deck."""

    def setUp(self):
        super().setUp()
        self.pd.pair_with(self.host, CODE)
        self.printed = []
        self.pd.print = self.printed.append

    def hook(self, name, command="make", **more):
        self.pd.handle_hook(dict({"hook_event_name": name, "session_id": "s6", "tool_name": "Bash",
                                  "tool_input": {"command": command}}, **more))

    def ask(self, command="make", **more):
        """Claude Code asks for permission; returns the deck's id for it and the waiting hook."""
        before = set(mock_device.permissions)
        t = threading.Thread(target=self.hook, args=("PermissionRequest", command), kwargs=more, daemon=True)
        t.start()
        notes = len(before)
        self.until(lambda: len(self.notes()) > notes)
        return (set(mock_device.permissions) - before).pop(), t

    def notes(self):
        return [f for f in os.listdir(self.state) if f.startswith("approval-") and f.endswith(".json")]

    def until(self, condition):
        end = time.time() + 6
        while not condition():
            self.assertLess(time.time(), end, "timed out")
            time.sleep(0.02)

    def finish(self, *threads):
        for t in threads:
            t.join(5)
            self.assertFalse(t.is_alive())

    def test_answered_on_the_deck(self):
        pid, t = self.ask()
        mock_device.decide(pid, "allow")
        self.finish(t)
        self.assertEqual(json.loads(self.printed[0])["hookSpecificOutput"]["decision"], {"behavior": "allow"})
        self.assertEqual(self.notes(), [])
        self.assertNotIn("/api/perm/cancel", self.paths())

    def test_a_command_that_ran_was_allowed_elsewhere(self):
        first, t1 = self.ask("make")
        other, t2 = self.ask("make install")
        same, t3 = self.ask("make")
        self.hook("PostToolUse", "ls")
        self.assertEqual(set(mock_device.permissions), {first, other, same})
        self.hook("PostToolUse", "make")
        self.assertEqual(set(mock_device.permissions), {other, same})
        self.hook("PostToolUseFailure", "make")
        self.assertEqual(set(mock_device.permissions), {other})
        self.hook("Stop")
        self.finish(t1, t2, t3)
        self.assertEqual((self.printed, mock_device.permissions, self.notes()), ([], {}, []))

    def test_a_denied_command_goes_but_a_subagents_request_stays(self):
        _, t1 = self.ask()
        agents, t2 = self.ask(agent_id="a1")
        self.hook("PostToolBatch", session_id="s7")
        self.assertEqual(len(mock_device.permissions), 2)
        self.hook("PostToolBatch")
        self.assertEqual(set(mock_device.permissions), {agents})
        self.hook("SessionEnd")
        self.finish(t1, t2)
        self.assertEqual((self.printed, mock_device.permissions, self.notes()), ([], {}, []))


class ForeignHosts(Case):
    """Other assistants load Claude Code's hooks as well; those sessions aren't Claude's."""

    def sent(self, env, **data):
        self.pd.pair_with(self.host, CODE)
        mock_device.log_lines.clear()
        with mock.patch.dict(os.environ, env):
            if "CLAUDE_CODE_ENTRYPOINT" not in env:
                os.environ.pop("CLAUDE_CODE_ENTRYPOINT")
            self.run_cmd(self.pd.handle_hook, dict({"hook_event_name": "UserPromptSubmit", "session_id": "f1",
                                                    "prompt": "hi"}, **data))
        return len(mock_device.log_lines)

    def test_they_are_ignored(self):
        for var in ("CURSOR_VERSION", "GROK_SESSION_ID", "COPILOT_PLUGIN_ROOT"):
            self.assertEqual(self.sent({var: "1"}), 0, var)
        self.assertEqual(self.sent({"CLAUDE_CODE_ENTRYPOINT": "cli"}, cursor_version="3.1"), 0)

    def test_claude_in_their_terminal_still_counts(self):
        self.assertEqual(self.sent({"CURSOR_VERSION": "3.1", "CLAUDE_CODE_ENTRYPOINT": "cli"}), 1)
        self.assertEqual(self.sent({}), 1)


class ChatNames(Case):
    """The deck shows the chat's name, and the folder's while it has none."""

    def proj(self, *lines, **data):
        path = os.path.join(self.home, "chat.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(line if isinstance(line, str) else json.dumps(line) for line in lines))
        return self.pd.base_fields(dict({"session_id": "s1", "cwd": "/x/TG", "transcript_path": path}, **data))["proj"]

    AI = {"type": "ai-title", "aiTitle": "Chat session naming", "sessionId": "s1"}
    OWN = {"type": "custom-title", "customTitle": "My chat", "sessionId": "s1"}

    def test_the_users_own_name_comes_first(self):
        self.assertEqual(self.proj(self.AI), "Chat session naming")
        self.assertEqual(self.proj(self.OWN, self.AI), "My chat")
        self.assertEqual(self.proj(self.AI, dict(self.AI, aiTitle="Newer")), "Newer")

    def test_the_folder_until_there_is_a_name(self):
        self.assertEqual(self.proj({"type": "user"}), "TG")
        self.assertEqual(self.proj(transcript_path="/nowhere"), "TG")
        self.assertEqual(self.proj(transcript_path=None), "TG")
        self.assertEqual(self.proj(dict(self.AI, aiTitle="\u8a2d\u5b9a")), "TG")  # nothing the deck's font has
        self.assertEqual(self.proj(cwd=""), "Claude Code")

    def test_only_real_entries_count(self):
        quoted = {"type": "user", "message": {"content": [json.dumps(self.OWN), "ai-title"]}, "x": "custom-title"}
        self.assertEqual(self.proj(self.AI, quoted, '{"type":"ai-title","aiTi'), "Chat session naming")

    def test_a_name_far_back_is_found(self):
        with mock.patch.object(self.pd, "TITLE_TAIL", 50):
            self.assertEqual(self.proj(self.AI, {"type": "user", "text": "x" * 500}), "Chat session naming")


class Gauges(Case):
    """Context and plan limits in VS Code, which doesn't run the status line."""

    def setUp(self):
        super().setUp()
        self.pd.pair_with(self.host, CODE)
        self.base = self.pd.base_fields({"session_id": "s5", "cwd": "/x"})
        self.base["ui"] = "vscode"

    def claude_saw(self, five_hour, seven_day, age=0):
        resets = time.strftime("%Y-%m-%dT%H:%M:%S+00:00", time.gmtime(time.time() + 3600))
        self.pd.write_json(os.path.join(self.home, ".claude", ".claude.json"), {"cachedUsageUtilization": {
            "fetchedAtMs": (time.time() - age) * 1000,
            "utilization": {"five_hour": {"utilization": five_hour, "resets_at": resets},
                            "seven_day": {"utilization": seven_day, "resets_at": None}, "seven_day_opus": None}}})

    def sent(self):
        return [r["req"] for r in mock_device.log_lines if r["path"] == "/api/status"]

    def test_plan_limits_are_refreshed_by_claude_code(self):
        self.claude_saw(10, 1, age=600)
        with mock.patch.object(self.pd, "find_claude", return_value="/x/claude"), \
                mock.patch.object(self.pd.subprocess, "run", side_effect=lambda *a, **k: self.claude_saw(90, 1)) as run:
            self.pd.push_limits(self.base)
            self.pd.push_limits(self.base)  # fresh enough: doesn't ask again
        self.assertEqual(run.call_count, 1)
        self.assertEqual(run.call_args[0][0][:3], ["/x/claude", "-p", "/usage"])
        self.assertEqual([(r["h5"], r["d7"]) for r in self.sent()], [(90, 1)] * 2)
        self.assertAlmostEqual(self.sent()[0]["h5r"], 3600, delta=5)
        self.assertNotIn("d7r", self.sent()[0])

    def test_the_desktop_app_has_the_dictation_key_of_vs_code(self):
        for entrypoint, ui in (("claude-vscode", "vscode"), ("claude-desktop", "vscode"), ("cli", "cli"), ("", "cli")):
            with self.subTest(entrypoint), mock.patch.dict(os.environ, {"CLAUDE_CODE_ENTRYPOINT": entrypoint}):
                self.assertEqual(self.pd.base_fields({})["ui"], ui)

    def test_finds_claude_when_only_an_editor_has_it(self):
        """Hooks get no CLAUDE_CODE_EXECPATH, and VS Code doesn't put claude on PATH."""
        name = "claude.exe" if sys.platform == "win32" else "claude"
        folder = os.path.join(self.home, ".vscode", "extensions", "anthropic.claude-code-2.1.358-x", "resources",
                              "native-binary")
        os.makedirs(folder)
        with open(os.path.join(folder, name), "w"):
            pass
        with mock.patch.dict(os.environ), mock.patch.object(self.pd.shutil, "which", return_value=None):
            os.environ.pop("CLAUDE_CODE_EXECPATH", None)
            self.assertEqual(self.pd.find_claude(), os.path.join(folder, name))

    def test_no_plan_limits_with_an_api_key(self):
        with mock.patch.object(self.pd, "find_claude", return_value="/x/claude"), \
                mock.patch.object(self.pd.subprocess, "run"):
            self.pd.push_limits(self.base)
        self.assertEqual(self.sent(), [])

    def test_context_is_a_percentage_of_the_models_window(self):
        transcript = os.path.join(self.home, "t.jsonl")
        with open(transcript, "w", encoding="utf-8") as f:
            f.write(json.dumps({"type": "assistant", "message": {"model": "m", "usage": {
                "input_tokens": 50000, "cache_read_input_tokens": 200000}}}) + "\n")
        self.pd.push_context({"transcript_path": transcript, "context_window": {"context_window_size": 1000000}},
                             self.base)
        self.assertEqual((self.sent()[0]["ctx"], self.sent()[0].get("ctxk")), (25, None))


class Settings(Case):
    def write(self, text):
        os.makedirs(os.path.dirname(self.pd.SETTINGS_PATH), exist_ok=True)
        with open(self.pd.SETTINGS_PATH, "w", encoding="utf-8") as f:
            f.write(text)

    def test_other_settings_survive(self):
        self.write('{"greeting": "cześć", "hooks": {}}')
        self.assertTrue(self.pd.install_statusline()[0])
        with open(self.pd.SETTINGS_PATH, encoding="utf-8") as f:
            text = f.read()
        self.assertIn("cześć", text)
        self.assertIn("hooks", json.loads(text))

    def test_broken_settings_and_other_status_lines_are_left_alone(self):
        for text in ('{"a": 1,', '{"statusLine": {"command": "mine"}}'):
            self.write(text)
            self.assertFalse(self.pd.install_statusline()[0])
            with open(self.pd.SETTINGS_PATH, encoding="utf-8") as f:
                self.assertEqual(f.read(), text)

    def test_the_copy_follows_the_plugin(self):
        self.pd.refresh_copy()
        self.assertFalse(os.path.exists(os.path.join(self.state, "playdeck.py")))  # not installed: no copy
        self.pd.refresh_copy(create=True)
        copy = os.path.join(self.state, "playdeck.py")
        with open(copy, "w") as f:
            f.write("old")
        self.pd.refresh_copy()
        with open(copy, encoding="utf-8") as f:
            self.assertIn("PlayDeck helper", f.read())

    def test_a_newer_copy_stays(self):
        self.pd.refresh_copy(create=True)
        copy = os.path.join(self.pd.HELPER_DIR, "playdeck.py")
        newer = 'VERSION = "0.10.0"\n'
        with open(copy, "w", encoding="utf-8") as f:
            f.write(newer)
        self.pd.refresh_copy(create=True)
        with open(copy, encoding="utf-8") as f:
            self.assertEqual(f.read(), newer)

    def test_the_version_is_the_plugins(self):
        with open(os.path.join(PLUGIN, ".claude-plugin", "plugin.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f)["version"], self.pd.VERSION)


class RealCommands(Case):
    """What Claude Code runs, through every shell this computer has."""

    def shells(self):
        found = []
        if sys.platform == "win32":
            bash = os.environ.get("GIT_BASH", r"C:\Program Files\Git\bin\bash.exe")
            if os.path.exists(bash):
                found.append([bash, "-c"])
        else:
            found.append(["sh", "-c"])
        if shutil.which("powershell"):
            found.append(["powershell", "-NoProfile", "-Command"])
        return found

    def run_in(self, shell, command, data):
        env = dict(os.environ, CLAUDE_PLUGIN_ROOT=PLUGIN)
        return subprocess.run(shell + [command.replace("${CLAUDE_PLUGIN_ROOT}", PLUGIN)], env=env, timeout=60,
                              input=json.dumps(data, ensure_ascii=False).encode("utf-8"),
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def hook_commands(self, event):
        with open(os.path.join(PLUGIN, "hooks", "hooks.json"), encoding="utf-8") as f:
            return [h["command"] for g in json.load(f)["hooks"][event] for h in g["hooks"]]

    def test_hooks_reach_the_deck(self):
        self.pd.pair_with(self.host, CODE)
        self.assertTrue(self.shells())
        if sys.platform == "win32" and os.environ.get("CI"):
            self.assertEqual(len(self.shells()), 2)  # Git Bash and PowerShell
        for shell in self.shells():
            with self.subTest(shell=shell[0]):
                mock_device.log_lines.clear()
                r = self.run_in(shell, self.hook_commands("UserPromptSubmit")[0],
                                {"hook_event_name": "UserPromptSubmit", "session_id": "s1", "prompt": "Café"})
                self.assertEqual((r.returncode, r.stdout, r.stderr), (0, b"", b""))
                self.assertEqual(mock_device.log_lines[-1]["req"]["txt"], "Cafe")

    @unittest.skipIf(sys.platform == "win32", "Windows ends the hook without asking it to stop")
    def test_an_interrupted_approval_leaves_the_deck(self):
        self.pd.pair_with(self.host, CODE)
        env = dict(os.environ, CLAUDE_PLUGIN_ROOT=PLUGIN)
        p = subprocess.Popen(["sh", "-c", self.hook_commands("PermissionRequest")[0]], env=env,
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(p.kill)
        p.stdin.write(json.dumps({"hook_event_name": "PermissionRequest", "session_id": "s8", "tool_name": "Bash",
                                  "tool_input": {"command": "make"}}).encode())
        p.stdin.close()
        p.stdin = None
        end = time.time() + 20
        while "/api/perm/poll" not in self.paths():
            self.assertLess(time.time(), end, "timed out")
            time.sleep(0.05)
        p.send_signal(signal.SIGTERM)
        self.assertEqual(p.communicate(timeout=10), (b"", b""))
        self.assertEqual((p.returncode, mock_device.permissions), (0, {}))

    def test_a_deck_prompt_wakes_claude(self):
        self.pd.pair_with(self.host, CODE)
        for shell in self.shells():
            with self.subTest(shell=shell[0]):
                mock_device.pending_cmds["s2"] = "Run the tests"
                r = self.run_in(shell, self.hook_commands("Stop")[1], {"session_id": "s2"})
                self.assertEqual(r.returncode, 2)
                self.assertIn(b"Run the tests", r.stderr)

    def test_status_line(self):
        self.pd.pair_with(self.host, CODE)
        self.assertTrue(self.pd.install_statusline()[0])
        if sys.platform == "win32":
            with open(os.path.join(self.state, "python"), "w", encoding="utf-8") as f:
                f.write(sys.executable.replace("\\", "/") + "\n")
        for shell in self.shells():
            with self.subTest(shell=shell[0]):
                r = self.run_in(shell, self.pd.statusline_command(),
                                {"session_id": "s3", "model": {"display_name": "Opus"}})
                self.assertEqual(r.stdout.decode().strip(), "Opus | deck")


if __name__ == "__main__":
    unittest.main()
