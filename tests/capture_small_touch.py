#!/usr/bin/env python3
"""Explicit physical-touch diagnostic: temporarily grab ONLY the fts_ts pad.
Run on host with Debian/secondary-ui stopped. Does not inject input or write
controller registers. Releases grab on timeout/signal. Capture is runtime-only.
"""
import argparse
import ctypes
import json
import os
from pathlib import Path
import select
import signal
import struct
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--seconds', type=int, default=45)
    parser.add_argument('--output', default='/run/storycam-small-touch.json')
    args = parser.parse_args()
    if not 1 <= args.seconds <= 120:
        parser.error('duration must be 1..120 seconds')
    candidates = [p for p in Path('/sys/class/input').glob('event*/device/name')
                  if p.read_text().strip() == 'fts_ts']
    if len(candidates) != 1:
        raise RuntimeError('exactly one fts_ts device required')
    device = '/dev/input/' + candidates[0].parent.parent.name
    fd = os.open(device, os.O_RDONLY | os.O_NONBLOCK)
    libc = ctypes.CDLL(None, use_errno=True)
    def grab(value):
        if libc.ioctl(fd, ctypes.c_ulong(0x40044590), ctypes.c_int(value)) < 0:
            error = ctypes.get_errno()
            raise OSError(error, os.strerror(error))
    ev = struct.Struct('@llHHi')
    samples = []
    running = True
    grabbed = False
    def stop(*_):
        nonlocal running
        running = False
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    start = time.monotonic()
    try:
        grab(1)
        grabbed = True
        print('READY: physical small-screen capture; no injected events', flush=True)
        while running and time.monotonic() - start < args.seconds:
            if not select.select([fd], [], [], .2)[0]:
                continue
            raw = os.read(fd, ev.size * 128)
            for off in range(0, len(raw), ev.size):
                sec, usec, typ, code, value = ev.unpack_from(raw, off)
                samples.append([sec + usec / 1e6, typ, code, value])
                if len(samples) >= 100000:
                    running = False
    finally:
        if grabbed:
            grab(0)
        os.close(fd)
        Path(args.output).write_text(json.dumps({'device_name': 'fts_ts', 'events': samples}))
        slots, active, current, maximum = set(), {}, 0, 0
        for _, typ, code, value in samples:
            if typ == 3 and code == 47:
                current = value
                slots.add(value)
            elif typ == 3 and code == 57:
                active[current] = value
            elif typ == 0 and code == 0:
                maximum = max(maximum, sum(v >= 0 for v in active.values()))
        print(json.dumps({'events': len(samples), 'slots_seen': sorted(slots),
                          'max_contacts': maximum}), flush=True)


if __name__ == '__main__':
    main()
