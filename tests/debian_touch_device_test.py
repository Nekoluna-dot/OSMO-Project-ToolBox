#!/usr/bin/env python3
"""Explicit synthetic evdev test on host with the guest probe already running."""
import json
import os
from pathlib import Path
import struct
import subprocess
import time

ST = Path('/run/storycam-debian/control')
EVENT = struct.Struct('@llHHi')

def find(name):
    for p in Path('/sys/class/input').glob('event*/device/name'):
        if p.read_text().strip() == name:
            return os.open('/dev/input/' + p.parent.parent.name, os.O_WRONLY)
    raise RuntimeError('input device missing: ' + name)

small = find('fts_ts')
keys = find('gpio-keys')

def ev(fd, typ, code, value):
    os.write(fd, EVENT.pack(0, 0, typ, code, value))

def sync(fd):
    ev(fd, 0, 0, 0)

def point(slot, ident=None, x=None, y=None):
    ev(small, 3, 47, slot)
    if ident is not None:
        ev(small, 3, 57, ident)
    if x is not None:
        ev(small, 3, 53, x)
    if y is not None:
        ev(small, 3, 54, y)

def key():
    subprocess.run(['sh', '/tmp/device-input.sh', 'key', 'QS', '1'], check=True)
    time.sleep(.15)
    subprocess.run(['sh', '/tmp/device-input.sh', 'key', 'QS', '0'], check=True)
    time.sleep(.5)

try:
    ev(keys, 1, 357, 0); sync(keys); time.sleep(.2)
    if Path('/tmp/storycam-screen-locked').exists():
        key()
    for _ in range(100):
        if (ST / 'input-test-ready').exists():
            break
        time.sleep(.1)
    assert (ST / 'input-test-ready').exists()
    # Two-finger tap, including staggered release.
    point(0, 9001, 100, 100); point(1, 9002, 200, 100); sync(small)
    time.sleep(.1)
    point(0, -1); sync(small); time.sleep(.03)
    point(1, -1); sync(small); time.sleep(.3)
    # Two-finger scroll. No accidental right/left click on lift.
    point(0, 9003, 100, 100); point(1, 9004, 200, 100); sync(small)
    time.sleep(.08)
    for y in (112, 128, 144, 164):
        point(0, x=100, y=y); point(1, x=200, y=y); sync(small); time.sleep(.05)
    point(0, -1); point(1, -1); sync(small); time.sleep(.3)
    key()
    assert Path('/tmp/storycam-screen-locked').exists(), 'QS did not lock touch'
    start = time.monotonic()
    point(0, 9005, 100, 100); sync(small); time.sleep(.1)
    point(0, x=200, y=200); sync(small); time.sleep(.1)
    point(0, -1); sync(small)
    time.sleep(.3)
    end = time.monotonic()
    key()
    assert not Path('/tmp/storycam-screen-locked').exists(), 'QS did not unlock'
    point(0, 9006, 100, 100); sync(small); time.sleep(.08)
    point(0, x=130, y=130); sync(small); time.sleep(.08)
    point(0, -1); sync(small); time.sleep(.4)
    (ST / 'input-test-stop').touch()
    for _ in range(50):
        if (ST / 'input-test.json').exists():
            break
        time.sleep(.1)
    events = json.loads((ST / 'input-test.json').read_text())
    buttons = [e['button'] for e in events if e['type'] == 4]
    assert buttons.count(3) == 1, buttons
    assert buttons.count(5) == 4, buttons
    assert 1 not in buttons, buttons
    assert not [e for e in events if start <= e['t'] <= end], 'touch leaked while locked'
    assert any(e['type'] == 6 and e['t'] > end for e in events), 'pointer did not resume'
    print('DEVICE PASS: two-finger right-click, four wheel steps, QS locked input suppression, wake resumes pointer')
finally:
    os.close(small)
    os.close(keys)
