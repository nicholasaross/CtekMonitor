#!/usr/bin/env python3
"""Clock server for measuring camera latency, used with record-latency.py.

GET /      a page showing this server's clock (mod 100 s) as seconds over milliseconds, big,
           in six places. The page syncs to the server with /time (lowest round trip wins),
           so whatever device shows it displays this server's time, not its own.
GET /time  this server's clock in ms since the epoch, as text.

record-latency.py syncs to the same /time, so the server's own clock needn't be right; it only
has to be reachable from the screen showing the page and from the PC. Run it on the Pi:

    scp tools/latency-clock.py claude@ctek-pi:/tmp/
    ssh claude@ctek-pi python3 /tmp/latency-clock.py 8080      # Ctrl+C to stop

then open http://ctek-pi:8080/ on a phone held in front of both cameras.
Uses only the Python standard library.
"""
import http.server
import sys
import time

PAGE = b"""<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>Latency clock</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
html,body{margin:0;height:100%;background:#fff;color:#000;overflow:hidden}
body{display:grid;grid-template-columns:1fr 1fr;grid-template-rows:repeat(3,1fr) auto;
  font:bold min(20vw,13vh)/0.95 Consolas,"Courier New",monospace}
.c{display:flex;flex-direction:column;justify-content:center;padding-left:2vw;border:1px solid #ddd}
.c:nth-child(even){align-items:flex-end;padding:0 2vw 0 0}
#s{grid-column:1/3;font:12px sans-serif;color:#888;padding:2px 4px}
</style></head>
<body><div class=c></div><div class=c></div><div class=c></div><div class=c></div><div class=c></div><div class=c></div>
<div id=s>syncing...</div>
<script>
let offset = 0, best = Infinity;
async function sync() {
  for (let i = 0; i < 15; i++) {
    const t0 = performance.now(), w0 = Date.now();
    const r = await fetch('/time?' + Math.random(), {cache: 'no-store'});
    const server = Number(await r.text());
    const rtt = performance.now() - t0;
    if (rtt < best) { best = rtt; offset = server - (w0 + rtt / 2); }
  }
  document.getElementById('s').textContent =
    'synced to the Pi: offset ' + offset.toFixed(0) + ' ms, best round trip ' + best.toFixed(1) + ' ms';
  best *= 1.5;  // let later syncs replace it if they are nearly as good
}
sync(); setInterval(sync, 15000);
const cells = document.querySelectorAll('.c');
function tick() {
  const t = Math.round(Date.now() + offset) % 100000;
  const html = String(Math.floor(t / 1000)).padStart(2, '0') + '.<br>' + String(t % 1000).padStart(3, '0');
  for (const c of cells) c.innerHTML = html;
  requestAnimationFrame(tick);
}
tick();
</script></body></html>
"""


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/time"):
            body = str(round(time.time() * 1000, 1)).encode()
            ctype = "text/plain"
        elif self.path == "/":
            body, ctype = PAGE, "text/html; charset=utf-8"
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
    http.server.ThreadingHTTPServer(("", port), Handler).serve_forever()
