#!/usr/bin/env python3
"""Live full-screen UWB distance display for demo/video recording.

Reads the initiator UART stream (8-column pure CSV) and serves a local web
page (http://localhost:8321) showing:
- the current distance in very large digits
- the number of raw jumps >20 cm and >10 cm since start
- the current rate and validity

Open the page, press F for browser fullscreen, R to reset counters.
Stop with Ctrl+C in the terminal.
"""

import argparse
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import serial

CSV_COLS = 8  # ms,sample,dist,cppm,valid,dist_filt,dist_smooth,rx_fail


class Stats:
    def __init__(self):
        self.lock = threading.Lock()
        self._reset()

    def _reset(self):
        self.dist = None
        self.smooth = None
        self.valid = 0
        self.total = 0
        self.jumps10 = 0
        self.jumps20 = 0
        self.max_jump_cm = 0.0
        self.last_valid_dist = None
        self.t0 = time.time()
        self.samples_window = []
        # Scrolling history: (bucket_time, min, max) per 50 ms bucket, ~20 s.
        self.history = []
        self.bucket_t = None
        self.bucket_min = None
        self.bucket_max = None

    def reset(self):
        with self.lock:
            self._reset()

    def update(self, dist, valid, smooth):
        with self.lock:
            self.total += 1
            now = time.time()
            self.samples_window.append(now)
            cutoff = now - 2.0
            while self.samples_window and self.samples_window[0] < cutoff:
                self.samples_window.pop(0)
            self.smooth = smooth
            if valid:
                self.valid += 1
                self.dist = dist
                # 50 ms min/max buckets so short spikes stay visible.
                bucket = int(now * 20)
                if bucket != self.bucket_t:
                    if self.bucket_t is not None:
                        self.history.append(
                            (self.bucket_min, self.bucket_max))
                        if len(self.history) > 400:
                            self.history.pop(0)
                    self.bucket_t = bucket
                    self.bucket_min = dist
                    self.bucket_max = dist
                else:
                    if dist < self.bucket_min:
                        self.bucket_min = dist
                    if dist > self.bucket_max:
                        self.bucket_max = dist
                if self.last_valid_dist is not None:
                    jump = abs(dist - self.last_valid_dist)
                    if jump > 0.10:
                        self.jumps10 += 1
                    if jump > 0.20:
                        self.jumps20 += 1
                    if jump * 100 > self.max_jump_cm:
                        self.max_jump_cm = jump * 100
                self.last_valid_dist = dist

    def snapshot(self):
        with self.lock:
            hz = len(self.samples_window) / 2.0
            valid_pct = 100.0 * self.valid / self.total if self.total else 0.0
            return {
                "dist": self.dist,
                "smooth": self.smooth,
                "hz": round(hz),
                "valid_pct": round(valid_pct, 1),
                "jumps10": self.jumps10,
                "jumps20": self.jumps20,
                "max_jump_cm": round(self.max_jump_cm),
                "elapsed": round(time.time() - self.t0),
                "history": [[round(lo, 3), round(hi, 3)]
                            for lo, hi in self.history],
            }


STATS = Stats()


def reader_thread(port, baud, stop):
    ser = serial.Serial(port, baud, timeout=0.1)
    ser.reset_input_buffer()
    buf = bytearray()
    while not stop.is_set():
        chunk = ser.read(4096)
        if not chunk:
            continue
        buf.extend(chunk)
        while b"\n" in buf:
            line, _, buf = buf.partition(b"\n")
            text = line.decode("ascii", "replace").strip()
            if not text or text.startswith("#") or not text[0].isdigit():
                continue
            parts = text.split(",")
            if len(parts) != CSV_COLS:
                continue
            try:
                dist = float(parts[2])
                valid = parts[4] == "1"
                smooth = float(parts[6])
            except ValueError:
                continue
            STATS.update(dist, valid, smooth)
    ser.close()


PAGE = """<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<title>UWB Live</title>
<style>
  html, body { margin:0; height:100%; background:#000; color:#eee;
    font-family: "Helvetica Neue", Helvetica, Arial, sans-serif;
    display:flex; flex-direction:column; align-items:center;
    justify-content:flex-start; overflow:hidden; }
  #dist { font-size: 17vw; font-weight: 800; color:#4da6ff; line-height:1.1;
    margin-top:4vh; font-variant-numeric: tabular-nums; }
  #dist.alert { color:#ff3333; }
  #peaks { font-size: 4vw; font-weight: 700; color:#ff5555; margin-top:1vh;
    font-variant-numeric: tabular-nums; }
  #info { font-size: 1.8vw; color:#888; margin-top:1.5vh; }
  #chart { width:96vw; height:34vh; margin-top:2vh; }
  #hint { position:fixed; bottom:1vh; right:1vw; font-size:1.2vw; color:#444; }
</style>
</head>
<body>
  <div id="dist">--.---</div>
  <div id="peaks"></div>
  <div id="info"></div>
  <canvas id="chart"></canvas>
  <div id="hint">F fullscreen &middot; R reset</div>
<script>
let lastJump20 = 0, alertUntil = 0;

function drawChart(hist) {
  const c = document.getElementById('chart');
  const dpr = window.devicePixelRatio || 1;
  const w = c.clientWidth, h = c.clientHeight;
  if (c.width !== w * dpr) { c.width = w * dpr; c.height = h * dpr; }
  const ctx = c.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  if (!hist || hist.length < 2) return;

  let lo = Infinity, hi = -Infinity;
  for (const [a, b] of hist) { if (a < lo) lo = a; if (b > hi) hi = b; }
  const pad = Math.max(0.05, (hi - lo) * 0.15);
  lo -= pad; hi += pad;
  const y = v => h - (v - lo) / (hi - lo) * h;
  const n = 400;                       // fixed window = 20 s
  const x = i => (i + (n - hist.length)) / (n - 1) * w;

  // scale labels
  ctx.fillStyle = '#555';
  ctx.font = '14px Helvetica';
  ctx.fillText(hi.toFixed(2) + ' m', 6, 16);
  ctx.fillText(lo.toFixed(2) + ' m', 6, h - 6);

  // peak envelope (min..max per bucket) in red
  ctx.strokeStyle = '#ff4444';
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  for (let i = 0; i < hist.length; i++) {
    ctx.moveTo(x(i), y(hist[i][0]));
    ctx.lineTo(x(i), y(hist[i][1]));
  }
  ctx.stroke();

  // measurement line (bucket midpoint) in blue on top
  ctx.strokeStyle = '#4da6ff';
  ctx.lineWidth = 2.5;
  ctx.beginPath();
  for (let i = 0; i < hist.length; i++) {
    const m = (hist[i][0] + hist[i][1]) / 2;
    i === 0 ? ctx.moveTo(x(i), y(m)) : ctx.lineTo(x(i), y(m));
  }
  ctx.stroke();
}

async function poll() {
  try {
    const r = await fetch('/data');
    const s = await r.json();
    const d = s.dist;
    const el = document.getElementById('dist');
    el.textContent = (d === null) ? '--.---' : d.toFixed(3) + ' m';
    if (s.jumps20 > lastJump20) { alertUntil = Date.now() + 500; }
    lastJump20 = s.jumps20;
    el.className = (Date.now() < alertUntil) ? 'alert' : '';
    document.getElementById('peaks').textContent =
      'jumps >20 cm: ' + s.jumps20 + '    >10 cm: ' + s.jumps10;
    document.getElementById('info').textContent =
      s.hz + ' Hz   valid ' + s.valid_pct + '%   max jump ' +
      s.max_jump_cm + ' cm   t=' + s.elapsed + 's';
    drawChart(s.history);
  } catch (e) {}
  setTimeout(poll, 66);
}
document.addEventListener('keydown', ev => {
  const k = ev.key.toLowerCase();
  if (k === 'f') {
    document.fullscreenElement ? document.exitFullscreen()
      : document.documentElement.requestFullscreen();
  } else if (k === 'r') {
    fetch('/reset', {method: 'POST'});
  }
});
poll();
</script>
</body>
</html>
"""


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def _send(self, code, body, ctype):
        data = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/data":
            self._send(200, json.dumps(STATS.snapshot()), "application/json")
        elif self.path == "/":
            self._send(200, PAGE, "text/html")
        else:
            self._send(404, "not found", "text/plain")

    def do_POST(self):
        if self.path == "/reset":
            STATS.reset()
            self._send(200, "ok", "text/plain")
        else:
            self._send(404, "not found", "text/plain")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/cu.usbserial-0001")
    ap.add_argument("--baud", type=int, default=1_000_000)
    ap.add_argument("--http-port", type=int, default=8321)
    args = ap.parse_args()

    stop = threading.Event()
    t = threading.Thread(target=reader_thread,
                         args=(args.port, args.baud, stop), daemon=True)
    t.start()

    server = ThreadingHTTPServer(("127.0.0.1", args.http_port), Handler)
    print(f"UWB live display: http://localhost:{args.http_port}  (Ctrl+C to stop)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        server.server_close()


if __name__ == "__main__":
    main()
