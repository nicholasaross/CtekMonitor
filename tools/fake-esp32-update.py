"""fake-esp32-update.py - stands in for the ESP32's update requests on this PC, to test
tools/esp32-ota.ps1 against a link that drops them, without the real ESP32.

    python -I tools/fake-esp32-update.py PORT --key K --new-version V [--version OLD]
        [--drop 0.3] [--lose-after N] [--corrupt-once] [--lose-commit-reply] [--old] [--rollback]
        [--probation-s 5] [--out FILE] [--exit-after 60]

It answers on 127.0.0.1 only, as esp32-camera-stream does: /version, /update/begin, /update/piece,
/update/status, /update/commit, /update/abort, and the whole-image /update. Its rules are
ctek_upload.cpp's: 16 KB pieces, a CRC-32 for each, the whole image's SHA-256 checked before
installing. After an install it "restarts": no answer for 3 s, then V on probation, confirmed
--probation-s later (or, with --rollback, back to OLD with rolled_back set).

Misbehaving, to test the retries:
  --drop P        drops that share of piece requests with no reply, half of them before reading
                  the piece and half after
  --lose-after N  forgets every piece once, after the Nth (as a restart would)
  --corrupt-once  stores one piece wrongly once, so the SHA-256 check fails once
  --lose-commit-reply
                  installs, but sends only the head of the commit's reply and never closes the
                  connection, as the ESP32 did from the box on 20 Dec at 22:38
  --old           firmware from before 2026-12-20: no /version, only the whole-image /update

The installed image goes to --out. It exits after --exit-after seconds without a request.
"""

import argparse
import hashlib
import json
import random
import sys
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PIECE = 16384
MAX_SIZE = 3342336   # the app partition, as on the ESP32

args = None
lock = threading.Lock()
state = {}
last_request = time.time()


def ranges(received):
    out, i = [], 0
    while i < len(received):
        if received[i]:
            i += 1
            continue
        j = i
        while j + 1 < len(received) and not received[j + 1]:
            j += 1
        out.append(f"{i}-{j}" if j > i else str(i))
        i = j + 1
    return ",".join(out)


def upload_json(result=None):
    u = state["upload"]
    d = {}
    if result:
        d["result"] = result
    d.update(active=u is not None, size=u["size"] if u else 0, sha256=u["sha"] if u else "", piece=PIECE,
             pieces=len(u["received"]) if u else 0, have=sum(u["received"]) if u else 0,
             missing=ranges(u["received"]) if u else "", probation=state["probation"])
    return d


def restart(new_version):
    """The ESP32 restarting into new_version: silent for 3 s, then on probation. The new firmware
    has /version and the pieces, even if the old one (--old) didn't."""
    args.old = False
    state.update(down_until=time.time() + 3, boot=time.time() + 3, version=new_version, upload=None,
                 probation=True, confirm_at=time.time() + 3 + args.probation_s)
    print(f"fake: installed; restarting into {new_version}", flush=True)


def tick():
    """Probation ends: confirmed, or (--rollback) back to the old version."""
    if state["probation"] and time.time() >= state["confirm_at"]:
        if args.rollback and state["version"] == args.new_version:
            state.update(down_until=time.time() + 3, boot=time.time() + 3, version=args.version, probation=False,
                         rolled_back={"partition": "app1", "built": "test"})
            print("fake: not healthy: went back to", args.version, flush=True)
        else:
            state["probation"] = False
            print("fake: confirmed", state["version"], flush=True)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):   # quiet: request lines would hold the key
        pass

    def reply(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
        self.close_connection = True

    def drop(self):
        self.close_connection = True   # no reply at all, as over a dead link

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        data = b""
        while len(data) < n:
            chunk = self.rfile.read(n - len(data))
            if not chunk:
                break
            data += chunk
        return data

    def handle_any(self, method):
        global last_request
        last_request = time.time()
        url = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(url.query).items()}
        with lock:
            tick()
            if time.time() < state["down_until"]:
                return self.drop()
            if url.path == "/version" and method == "GET":
                if args.old:
                    return self.reply(404, {"error": "not found"})
                st = "pending" if state["probation"] else "valid"
                return self.reply(200, {"version": state["version"], "built": "test", "partition": "app0", "state": st,
                                        "probation": state["probation"], "rolled_back": state["rolled_back"],
                                        "uptime": int(time.time() - state["boot"])})
            if not (url.path == "/update" or url.path.startswith("/update/")):
                return self.reply(404, {"error": "not found"})
            if q.get("key") != args.key:
                return self.reply(403, {"error": "wrong or missing key"})
            if url.path == "/update" and method == "POST":
                data = self.body()
                open(args.out, "wb").write(data)
                self.reply(200, {"result": "installed"})
                return restart(args.new_version)
            if args.old:
                return self.reply(404, {"error": "not found"})
            if url.path == "/update/status" and method == "GET":
                return self.reply(200, upload_json())
            if method != "POST":
                return self.reply(405, {"error": "use POST"})
            if url.path == "/update/abort":
                state["upload"] = None
                return self.reply(200, upload_json("dropped"))
            if state["probation"]:
                return self.reply(409, {"error": "this firmware is on probation"})
            if url.path == "/update/begin":
                size, sha = int(q.get("size", 0)), q.get("sha256", "").lower()
                if len(sha) != 64 or not 0 < size <= MAX_SIZE:
                    return self.reply(400, {"error": "bad size or sha256"})
                u = state["upload"]
                if not (u and u["size"] == size and u["sha"] == sha):
                    state["upload"] = {"size": size, "sha": sha, "buf": bytearray(size),
                                       "received": [0] * ((size + PIECE - 1) // PIECE)}
                return self.reply(200, upload_json())
            if url.path == "/update/piece":
                u = state["upload"]
                if u is None:
                    return self.reply(409, {"error": "no upload started"})
                i = int(q.get("i", -1))
                n = min(PIECE, u["size"] - i * PIECE) if 0 <= i < len(u["received"]) else 0
                if not n or int(self.headers.get("Content-Length") or 0) != n:
                    return self.reply(400, {"error": "no such piece or wrong length", "expected": n})
                roll = random.random()
                if roll < args.drop / 2:
                    state["dropped"] += 1
                    return self.drop()
                data = self.body()
                if roll < args.drop:
                    state["dropped"] += 1
                    return self.drop()
                if len(data) != n:
                    return self.drop()
                if zlib.crc32(data) != int(q.get("crc", "0"), 16):
                    return self.reply(400, upload_json("CRC-32 doesn't match"))
                if u["received"][i]:
                    return self.reply(200, upload_json("already had it"))
                if args.corrupt_once and not state["corrupted"] and i == 2:
                    data = bytes([data[0] ^ 0xFF]) + data[1:]
                    state["corrupted"] = True
                    print("fake: stored piece 2 wrongly", flush=True)
                u["buf"][i * PIECE:i * PIECE + n] = data
                u["received"][i] = 1
                state["stored"] += 1
                if args.lose_after and not state["lost"] and state["stored"] == args.lose_after:
                    state["lost"] = True
                    state["upload"] = None
                    print(f"fake: forgot the pieces after {args.lose_after} (a restart)", flush=True)
                    return self.drop()
                return self.reply(200, upload_json("stored"))
            if url.path == "/update/commit":
                u = state["upload"]
                if u is None or not all(u["received"]):
                    return self.reply(409, upload_json("not all pieces are here"))
                actual = hashlib.sha256(u["buf"]).hexdigest()
                if actual != u["sha"]:
                    state["upload"] = None
                    print("fake: SHA-256 mismatch at commit: dropped the pieces", flush=True)
                    return self.reply(409, {"error": f"the pieces' SHA-256 is {actual}, not {u['sha']}: dropped them"})
                open(args.out, "wb").write(u["buf"])
                if args.lose_commit_reply:   # the head arrives; the body and the close never do
                    body = json.dumps({"result": "installed; restarting"}).encode()
                    self.send_response(200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(body)))
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.hang = True
                    print("fake: sent the commit reply's head only", flush=True)
                    return restart(args.new_version)
                self.reply(200, {"result": "installed; restarting"})
                return restart(args.new_version)
            return self.reply(404, {"error": "no such update request"})

    def do_GET(self):
        self.handle_any("GET")

    def do_POST(self):
        self.handle_any("POST")
        if getattr(self, "hang", False):   # hold the connection open, silent, until the fake exits
            time.sleep(24 * 3600)


def main():
    global args
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("port", type=int)
    ap.add_argument("--key", required=True)
    ap.add_argument("--version", default="old-version")
    ap.add_argument("--new-version", required=True)
    ap.add_argument("--drop", type=float, default=0.0)
    ap.add_argument("--lose-after", type=int, default=0)
    ap.add_argument("--corrupt-once", action="store_true")
    ap.add_argument("--lose-commit-reply", action="store_true")
    ap.add_argument("--old", action="store_true")
    ap.add_argument("--rollback", action="store_true")
    ap.add_argument("--probation-s", type=float, default=5.0)
    ap.add_argument("--out", default="fake-installed.bin")
    ap.add_argument("--exit-after", type=float, default=60.0)
    args = ap.parse_args()
    random.seed(1)
    state.update(version=args.version, probation=False, rolled_back=None, boot=time.time(), down_until=0,
                 confirm_at=0, upload=None, dropped=0, stored=0, lost=False, corrupted=False)
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"fake ESP32 on 127.0.0.1:{args.port}, running {args.version}", flush=True)
    while time.time() - last_request < args.exit_after:
        time.sleep(0.5)
        with lock:
            tick()
    print(f"fake: done; {state['stored']} pieces stored, {state['dropped']} requests dropped", flush=True)
    server.shutdown()


if __name__ == "__main__":
    sys.exit(main())
