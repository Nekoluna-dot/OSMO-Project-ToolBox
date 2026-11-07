#!/usr/bin/env python3
"""Opt-in guest integration test. Needs live input bridge; injects small-pad motion.
Temporarily changes sensitivity and ALWAYS restores prior settings bytes.
No screenshot/physical-touch claims: this tests evdev -> XTest and live reload.
"""
import os
from pathlib import Path
import struct
import sys
import time
sys.path.insert(0, '/usr/local/bin')
from storycam_touchpad import CONFIG, save_settings
from Xlib import X, display
from Xlib.ext import xtest

EVENT = struct.Struct('@llHHi')
d = display.Display(':79')
old = CONFIG.read_bytes() if CONFIG.exists() else None
fd = None

def send(typ, code, value):
    os.write(fd, EVENT.pack(0, 0, typ, code, value))

def motion(speed):
    save_settings({'pointer_speed': speed, 'scroll_speed': 1.})
    time.sleep(1.2)
    xtest.fake_input(d, X.MotionNotify, x=356, y=200)
    d.sync()
    for code, value in [(47, 0), (57, 29001), (53, 100), (54, 100)]:
        send(3, code, value)
    send(1, 330, 1); send(0, 0, 0)
    time.sleep(.1)
    for code, value in [(53, 140), (54, 140)]:
        send(3, code, value)
    send(0, 0, 0)
    time.sleep(.1)
    send(3, 57, -1); send(1, 330, 0); send(0, 0, 0)
    time.sleep(.1)
    p = d.screen().root.query_pointer()
    return p.root_x, p.root_y

try:
    for p in Path('/sys/class/input').glob('event*/device/name'):
        if p.read_text().strip() == 'fts_ts':
            fd = os.open('/dev/input/' + p.parent.parent.name, os.O_WRONLY)
            break
    assert fd is not None, 'small touchscreen not found'
    slow = motion(.25)
    fast = motion(2.)
    assert slow == (346, 210), slow
    assert fast == (276, 280), fast
    print(f'DEVICE PASS: live sensitivity .25 -> {slow}; 2.0 -> {fast}; horizontal mirrored, vertical preserved')
finally:
    if old is None:
        CONFIG.unlink(missing_ok=True)
    else:
        tmp = CONFIG.with_suffix('.restore')
        tmp.write_bytes(old)
        tmp.replace(CONFIG)
    if fd is not None:
        send(3, 47, 0); send(3, 57, -1); send(1, 330, 0); send(0, 0, 0)
        os.close(fd)
    d.close()
