"""Screenshot the PlayDeck over WiFi, using the firmware's signed debug endpoints.

    python3 screenshot.py out.png                              # whatever is on screen now
    python3 screenshot.py "mood heart 800" heart.png           # run a command, then capture
    python3 screenshot.py "boot 700" a.png "boot 2500" b.png   # several in a row

Arguments run in order: a name ending in .png saves a screenshot, anything else is sent
as a debug command (see uiDebugCommand in firmware/claude-deck/src/ui.cpp):
    boot [ms]           replay the boot animation, or freeze it at <ms>
    mood <name> [ms]    force a pet mood (idle thinking working attention done error
                        heart denied dizzy sleep happy), optionally frozen at <ms>; "mood off"
    screen <name>       show approval / setup / connecting / pair / tasks / home / clock /
                        status / ping; "screen auto"

Uses the pairing from ~/.claude/playdeck/config.json (run `playdeck.py pair` first).
The image is the firmware's own framebuffer, so it is exactly what the panel shows.
No dependencies beyond the Python standard library.
"""
import hashlib
import hmac
import http.client
import json
import os
import re
import secrets
import struct
import sys
import time
import zlib

W, H = 320, 240
CONFIG = os.path.join(os.environ.get("PLAYDECK_HOME", os.path.expanduser("~/.claude/playdeck")), "config.json")


def load_cfg():
    try:
        with open(CONFIG) as f:
            return json.load(f)
    except (OSError, ValueError):
        sys.exit("not paired: run plugin/scripts/playdeck.py pair <ip> <code> first")


def post(cfg, path, payload, timeout=10):
    key = re.sub(r"[^A-Z0-9]", "", cfg["code"].upper()).encode()
    body = json.dumps(payload, separators=(",", ":"))
    nonce = secrets.token_hex(16)
    sig = hmac.new(key, ("POST\n%s\n%s\n%s" % (path, nonce, body)).encode(), hashlib.sha256).hexdigest()
    conn = http.client.HTTPConnection(cfg.get("ip") or cfg["host"], cfg.get("port", 80), timeout=timeout)
    conn.request("POST", path, body=body, headers={
        "Content-Type": "application/json", "X-Deck-Nonce": nonce, "X-Deck-Sig": sig, "Connection": "close"})
    resp = conn.getresponse()
    data = resp.read()
    conn.close()
    if resp.status != 200:
        sys.exit("%s: HTTP %d %s" % (path, resp.status, data[:200]))
    return data


def write_png(path, rgb565_be):
    raw = bytearray()
    for y in range(H):
        raw.append(0)
        row = rgb565_be[y * W * 2:(y + 1) * W * 2]
        for i in range(0, len(row), 2):
            v = (row[i] << 8) | row[i + 1]
            r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
            raw += bytes(((r * 527 + 23) >> 6, (g * 259 + 33) >> 6, (b * 527 + 23) >> 6))

    def chunk(kind, data):
        c = struct.pack(">I", len(data)) + kind + data
        return c + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def main():
    steps = sys.argv[1:]
    if not steps or steps[0] in ("-h", "--help"):
        sys.exit(__doc__)
    cfg = load_cfg()
    for step in steps:
        if step.lower().endswith(".png"):
            data = post(cfg, "/api/shot", {})
            if len(data) != W * H * 2:
                sys.exit("short screenshot: %d bytes" % len(data))
            write_png(step, data)
            print("saved", step)
        else:
            print(json.loads(post(cfg, "/api/debug", {"cmd": step})).get("result"))
            time.sleep(0.3)


main()
