#!/usr/bin/env python3
"""Live MJPEG stream from the Raspberry Pi camera, viewable in any browser.

  http://<pi>:8000/              web page with the live stream
  http://<pi>:8000/stream.mjpg   raw MJPEG stream (VLC, Home Assistant, etc.)
  http://<pi>:8000/snapshot.jpg  latest single frame as a JPEG

JPEG encoding is done by the Pi's hardware encoder (Picamera2 MJPEGEncoder),
so even a Pi 1 B+ can keep up.
"""
import io
import logging
import os
import socketserver
from http import server
from threading import Condition

from picamera2 import Picamera2
from picamera2.encoders import MJPEGEncoder
from picamera2.outputs import FileOutput

WIDTH = int(os.environ.get("STREAM_WIDTH", 640))
HEIGHT = int(os.environ.get("STREAM_HEIGHT", 480))
FPS = int(os.environ.get("STREAM_FPS", 15))
PORT = int(os.environ.get("STREAM_PORT", 8000))
# Sensor readout mode. The ov5647 (camera v1.3) gives corrupted, truncated
# frames in its native 640x480 mode on this Pi, so read out the clean 1296x972
# binned mode and let the ISP scale it down to WIDTH x HEIGHT.
SENSOR_W, SENSOR_H = (int(v) for v in os.environ.get("STREAM_SENSOR_MODE", "1296x972").split("x"))
FRAME_WAIT_S = 5  # give up on a client if no frame arrives for this long

PAGE = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ctek-pi camera</title>
<style>
  body {{ margin: 0; background: #111; color: #ddd; font-family: system-ui, sans-serif; text-align: center; }}
  h1 {{ font-size: 1.1rem; font-weight: 500; margin: 0.8em 0; }}
  img {{ max-width: 100%; height: auto; background: #000; }}
  a {{ color: #8ab4f8; }}
</style>
</head>
<body>
<h1>ctek-pi camera &middot; {WIDTH}&times;{HEIGHT} @ {FPS} fps</h1>
<img src="stream.mjpg" width="{WIDTH}" height="{HEIGHT}" alt="Live camera stream">
<p><a href="snapshot.jpg" download>Download snapshot</a></p>
</body>
</html>
"""


class StreamingOutput(io.BufferedIOBase):
    """Holds the most recent JPEG frame and wakes up waiting clients."""

    def __init__(self):
        self.frame = None
        self.condition = Condition()

    def write(self, buf):
        with self.condition:
            self.frame = buf
            self.condition.notify_all()
        return len(buf)

    def next_frame(self):
        with self.condition:
            if not self.condition.wait(timeout=FRAME_WAIT_S):
                return None
            return self.frame


class StreamingHandler(server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path in ("/", "/index.html"):
            self._send_bytes(PAGE.encode("utf-8"), "text/html; charset=utf-8")
        elif self.path == "/snapshot.jpg":
            frame = output.frame or output.next_frame()
            if frame is None:
                self.send_error(503, "No frame available from camera")
            else:
                self._send_bytes(frame, "image/jpeg")
        elif self.path == "/stream.mjpg":
            self._stream()
        else:
            self.send_error(404)

    def _send_bytes(self, body, content_type):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-cache, private")
        self.end_headers()
        self.wfile.write(body)

    def _stream(self):
        self.send_response(200)
        self.send_header("Age", "0")
        self.send_header("Cache-Control", "no-cache, private")
        self.send_header("Pragma", "no-cache")
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=FRAME")
        self.end_headers()
        try:
            while True:
                frame = output.next_frame()
                if frame is None:
                    logging.warning("No frame from camera for %ss; closing %s",
                                    FRAME_WAIT_S, self.client_address[0])
                    break
                self.wfile.write(b"--FRAME\r\n")
                self.send_header("Content-Type", "image/jpeg")
                self.send_header("Content-Length", str(len(frame)))
                self.end_headers()
                self.wfile.write(frame)
                self.wfile.write(b"\r\n")
        except (BrokenPipeError, ConnectionResetError):
            logging.info("Client %s disconnected", self.client_address[0])

    def log_message(self, fmt, *args):
        logging.info("%s %s", self.client_address[0], fmt % args)


class StreamingServer(socketserver.ThreadingMixIn, server.HTTPServer):
    allow_reuse_address = True
    daemon_threads = True


logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")

picam2 = Picamera2()
frame_us = int(1_000_000 / FPS)
picam2.configure(picam2.create_video_configuration(
    main={"size": (WIDTH, HEIGHT), "format": "YUV420"},  # YUV420 feeds the HW encoder directly
    sensor={"output_size": (SENSOR_W, SENSOR_H), "bit_depth": 10},
    controls={"FrameDurationLimits": (frame_us, frame_us)},
))
output = StreamingOutput()
picam2.start_recording(MJPEGEncoder(), FileOutput(output))
logging.info("Streaming %dx%d @ %d fps (sensor mode %dx%d) on port %d",
             WIDTH, HEIGHT, FPS, SENSOR_W, SENSOR_H, PORT)

try:
    StreamingServer(("", PORT), StreamingHandler).serve_forever()
finally:
    picam2.stop_recording()
