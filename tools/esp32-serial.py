"""Read the ESP32's serial log for a while. Usage: esp32-serial.py [--reset] SECONDS [COMMAND ...]

Opens COM3 with DTR and RTS low so the ESP32 isn't reset. --reset pulses RTS to restart it, to
catch the start-up log. Each COMMAND (e.g. leds, state) is sent as a line, 2 s apart, and the log
is printed as it arrives. Needs pyserial: run it with the uv mpremote tool's Python (see CLAUDE.md).
"""
import sys
import time

import serial

args = sys.argv[1:]
reset = "--reset" in args
args = [a for a in args if a != "--reset"]
seconds = float(args[0])
commands = args[1:]
s = serial.Serial()
s.port = "COM3"
s.baudrate = 115200
s.timeout = 0.2
s.dtr = False
s.rts = False
s.open()
if reset:  # RTS pulls EN low; DTR stays low so GPIO0 is high and it boots normally
    s.rts = True
    time.sleep(0.15)
    s.rts = False
end = time.time() + seconds
sent = 0
next_send = time.time() + 1.0
buf = b""
while time.time() < end:
    if sent < len(commands) and time.time() >= next_send:
        s.write((commands[sent] + "\n").encode())
        sent += 1
        next_send = time.time() + 2.0
    data = s.read(4096)
    if data:
        buf += data
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            print(line.decode("utf-8", "replace").rstrip("\r"), flush=True)
if buf:
    print(buf.decode("utf-8", "replace"), flush=True)
s.close()
