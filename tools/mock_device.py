#!/usr/bin/env python3
"""A PlayDeck simulator for developing the computer side without hardware.

Implements the same signed HTTP API as firmware/playdeck-ai/src/deck_server.cpp
and prints what the device would show. Approval requests are answered from
the keyboard (a = allow, s = allow for session, d = deny, t = terminal), or
automatically with --auto. Type "send <sid> <text>" to queue a command for a
session, as if it was picked on the deck's Send screen.

    python3 tools/mock_device.py [--port 8765] [--code ABCDEFGHJKLM] [--auto allow|always|deny|defer] [--v1]

--v1 acts like firmware 1.0, which only knows Claude Code.

Then pair the helper with it:
    python3 plugin/scripts/playdeck.py pair 127.0.0.1:8765 <code>
"""

import argparse
import hashlib
import hmac
import json
import secrets
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"

lock = threading.Lock()
permissions = {}   # id -> dict(decision=..., tool=..., detail=...)
next_id = [1]
pending_cmds = {}  # sid -> command queued on the "deck"
seen_nonces = set()
sessions = set()    # sids the "deck" shows
agents = {}         # id -> what /api/agents said
log_lines = []     # everything received, for tests
V2_PATHS = ("/api/agents", "/api/cmd/poll")


def out(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


class Handler(BaseHTTPRequestHandler):
    code = ""
    auto = None
    v1 = False

    def log_message(self, *args):
        pass

    def _send(self, status, body, nonce=None):
        raw = json.dumps(body, separators=(",", ":"))
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        if nonce:
            sig = hmac.new(self.code.encode(), ("RESP\n%s\n%s" % (nonce, raw)).encode(),
                           hashlib.sha256).hexdigest()
            self.send_header("X-Deck-Sig", sig)
        self.end_headers()
        self.wfile.write(raw.encode())

    def do_GET(self):
        if self.path == "/hello":
            self._send(200, {"app": "claude-deck", "name": "PlayDeck (mock)", "v": 1})
        else:
            self._send(404, {"error": "not found"})

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        nonce = self.headers.get("X-Deck-Nonce", "")
        sig = self.headers.get("X-Deck-Sig", "").lower()
        expect = hmac.new(self.code.encode(), ("POST\n%s\n%s\n%s" % (self.path, nonce, body)).encode(),
                          hashlib.sha256).hexdigest()
        with lock:
            replay = nonce in seen_nonces
            seen_nonces.add(nonce)
        if not (16 <= len(nonce) <= 64) or not hmac.compare_digest(expect, sig) or replay:
            out("REJECTED unsigned/bad request to %s" % self.path)
            return self._send(401, {"error": "unauthorized"})
        if self.v1 and self.path in V2_PATHS:
            return self._send(404, {"error": "not found"})
        req = json.loads(body or "{}")
        with lock:
            log_lines.append({"path": self.path, "req": req})
        self._send(200, self.route(req), nonce)

    def route(self, req):
        p = self.path
        if p == "/api/ping":
            if req.get("show"):
                out("HELLO from %s" % req.get("proj"))
            return dict({"ok": True, "v": 1 if self.v1 else 2, "fw": "mock", "sessions": len(sessions)},
                        **({"shown": True} if req.get("show") else {}))
        if p == "/api/event":
            (sessions.discard if req.get("st") == "end" else sessions.add)(req.get("sid"))
            out("[%s%s] %-8s %s" % (req["agent"] + " " if "agent" in req else "", req.get("proj"), req.get("st", "").upper(), req.get("txt", "")))
            return {"ok": True}
        if p == "/api/tasks":
            items = " | ".join("%s%s" % ({"c": "[x] ", "a": "[>] "}.get(s, "[ ] "), t) for t, s in req.get("items", []))
            out("[%s] TASKS %s/%s  %s" % (req.get("proj"), req.get("done"), req.get("total"), items))
            return {"ok": True}
        if p == "/api/status":
            out("[%s] STATUS model=%s ctx=%s%% cost=$%s 5h=%s%% (resets in %ss) 7d=%s%%%s" % (
                req.get("proj"), req.get("model"), req.get("ctx"), req.get("cost"),
                req.get("h5"), req.get("h5r"), req.get("d7"),
                "".join(" %s=%s%%" % (req.get("l%dn" % i), req["l%d" % i]) for i in (1, 2) if "l%d" % i in req)))
            return {"ok": True}
        if p == "/api/perm":
            with lock:
                pid = next_id[0]
                next_id[0] += 1
                permissions[pid] = {"decision": "pending", "tool": req.get("tool"), "detail": req.get("detail")}
            always = bool(req.get("always"))
            permissions[pid]["always"] = always
            out("APPROVE? #%d %s\n    %s" % (pid, req.get("tool"), req.get("detail", "").replace("\n", "\n    ")))
            if self.auto:
                auto = self.auto if (self.auto != "always" or always) else "allow"
                threading.Timer(0.8, decide, (pid, auto)).start()
            else:
                out("    -> type: a %d (allow)%s / d %d (deny) / t %d (terminal)" % (
                    pid, " / s %d (allow for session)" % pid if always else "", pid, pid))
            return {"id": pid}
        if p == "/api/perm/poll":
            with lock:
                perm = permissions.get(req.get("id"))
                if not perm:
                    return {"decision": "gone"}
                d = perm["decision"]
                if d != "pending":
                    del permissions[req["id"]]
            return {"decision": d}
        if p == "/api/perm/cancel":
            with lock:
                permissions.pop(req.get("id"), None)
            out("approval #%s cancelled (timed out on the computer)" % req.get("id"))
            return {"ok": True}
        if p == "/api/cmd/take":
            with lock:
                cmd = pending_cmds.pop(req.get("sid"), None)
            if cmd:
                out("[%s] command taken: %s" % (req.get("sid"), cmd))
            return {"cmd": cmd} if req.get("sid") in sessions else {"cmd": cmd, "known": False}
        if p == "/api/cmd/poll":
            with lock:
                cmds = {sid: pending_cmds.pop(sid) for sid in req.get("sids", []) if sid in pending_cmds}
            for sid, cmd in cmds.items():
                out("[%s] command taken: %s" % (sid, cmd))
            return {"cmds": cmds, "unknown": [s for s in req.get("sids", []) if s not in sessions]}
        if p == "/api/agents":
            for a in req.get("agents", []):
                agents[a.get("id")] = a
                out("assistant %s: %s" % (a.get("name"), "connected" if a.get("on") else "not connected"))
            return {"ok": True}
        if p == "/api/prompts":
            out("prompts: %s" % " | ".join(req.get("items", [])))
            return {"ok": True}
        return {"error": "unknown endpoint"}


def decide(pid, decision):
    with lock:
        if pid in permissions and permissions[pid]["decision"] == "pending":
            permissions[pid]["decision"] = decision
            out("  #%d -> %s" % (pid, decision))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--code", default="".join(secrets.choice(ALPHABET) for _ in range(12)))
    ap.add_argument("--auto", choices=["allow", "always", "deny", "defer"])
    ap.add_argument("--v1", action="store_true")
    args = ap.parse_args()
    Handler.code = args.code.replace("-", "").upper()
    Handler.auto = args.auto
    Handler.v1 = args.v1
    c = Handler.code
    out("Mock PlayDeck on 127.0.0.1:%d  pairing code %s-%s-%s" % (args.port, c[:4], c[4:8], c[8:]))
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    keys = {"a": "allow", "s": "always", "d": "deny", "t": "defer"}
    try:
        for line in sys.stdin:
            parts = line.split()
            if len(parts) >= 3 and parts[0] == "send":
                with lock:
                    pending_cmds[parts[1]] = " ".join(parts[2:])
                out("  queued for %s" % parts[1])
                continue
            if len(parts) == 2 and parts[0] in keys and parts[1].isdigit():
                decide(int(parts[1]), keys[parts[0]])
        while True:  # stdin closed (e.g. run in the background): keep serving
            time.sleep(3600)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
