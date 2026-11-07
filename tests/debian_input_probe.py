#!/usr/bin/env python3
"""Guest test window records XTest pointer/buttons during synthetic evdev tests."""
import json
from pathlib import Path
import select
import time
from Xlib import X, display

d = display.Display(':79')
r = d.screen().root
w = r.create_window(0, 0, 712, 400, 0, d.screen().root_depth, X.InputOutput,
                    X.CopyFromParent, background_pixel=0x203040, override_redirect=True,
                    event_mask=X.ButtonPressMask | X.ButtonReleaseMask | X.PointerMotionMask)
w.map()
w.configure(stack_mode=X.Above)
d.sync()
events = []
until = time.monotonic() + 25
Path('/run/storycam/input-test-ready').touch()
try:
    while time.monotonic() < until and not Path('/run/storycam/input-test-stop').exists():
        if not d.pending_events():
            select.select([d.fileno()], [], [], .2)
        while d.pending_events():
            e = d.next_event()
            events.append({'t': time.monotonic(), 'type': e.type, 'button': getattr(e, 'detail', 0),
                           'x': getattr(e, 'root_x', 0), 'y': getattr(e, 'root_y', 0)})
finally:
    Path('/run/storycam/input-test.json').write_text(json.dumps(events))
    Path('/run/storycam/input-test-ready').unlink(missing_ok=True)
    w.destroy()
    d.sync()
    d.close()
