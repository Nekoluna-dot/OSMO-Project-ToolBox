#!/usr/bin/env python3
"""Native evdev -> XTest. Main screen = absolute touch, black small screen = pad.
No network server, no event-number assumptions; grabs are released on exit.
"""
import fcntl
import glob
import os
from pathlib import Path
import select
import signal
import struct
import time
from Xlib import X, display
from Xlib.ext import xtest, shape
from storycam_touchpad import PadGesture, TouchFrames, load_settings

EVENT = struct.Struct('@llHHi')
GRAB = 0x40044590
running = True


def stop(*_):
    global running
    running = False


class SoftwareCursor:
    """Rootful Xwayland has no wl_pointer on this camera. Draw an input-
    transparent shaped X11 arrow instead of depending on compositor cursors."""
    def __init__(self, d):
        self.d = d
        self.position = None
        root = d.screen().root
        self.window = root.create_window(350, 190, 20, 27, 0, d.screen().root_depth,
                                         X.InputOutput, X.CopyFromParent,
                                         background_pixel=d.screen().white_pixel,
                                         override_redirect=True)
        mask = root.create_pixmap(20, 27, 1)
        gc = mask.create_gc(foreground=0)
        mask.fill_rectangle(gc, 0, 0, 20, 27)
        gc.change(foreground=1)
        points = [(1, 1), (1, 21), (6, 16), (10, 25), (14, 23), (10, 15), (18, 15)]
        mask.fill_poly(gc, X.Complex, X.CoordModeOrigin, points)
        self.window.shape_mask(shape.SO.Set, shape.SK.Bounding, 0, 0, mask)
        self.window.shape_rectangles(shape.SO.Set, shape.SK.Input, X.YXBanded, 0, 0, [])
        outline = self.window.create_gc(foreground=d.screen().black_pixel)
        self.window.poly_line(outline, X.CoordModeOrigin, points + [points[0]])
        gc.free()
        mask.free()
        outline.free()
        self.window.map()
        self.update()

    def update(self):
        pos = self.d.screen().root.query_pointer()
        new_pos = (pos.root_x, pos.root_y)
        if new_pos == self.position:
            return
        self.position = new_pos
        self.window.configure(x=pos.root_x, y=pos.root_y, stack_mode=X.Above)
        self.d.flush()


class Touch:
    def __init__(self, name, path):
        self.name = name
        self.fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        self.frames = TouchFrames()
        self.down = False
        self.last = None
        self.start = None
        self.when = 0
        self.moved = 0
        self.pad = PadGesture()
        self.pad.configure(load_settings())
        try:
            fcntl.ioctl(self.fd, GRAB, 1)
        except OSError:
            os.close(self.fd)
            raise
        self.grabbed = True

    def frame(self, d, points):
        down = bool(points)
        if self.name == 'fts_ts':
            for event in self.pad.frame(points, time.monotonic()):
                if event[0] == 'click':
                    xtest.fake_input(d, X.ButtonPress, event[1])
                    xtest.fake_input(d, X.ButtonRelease, event[1])
                else:
                    pos = d.screen().root.query_pointer()
                    xtest.fake_input(d, X.MotionNotify,
                                     x=max(0, min(711, pos.root_x + round(event[1]))),
                                     y=max(0, min(399, pos.root_y + round(event[2]))))
            self.down = down
            d.flush()
            return
        if down:
            xy = next(iter(points.values()))
            if not self.down:
                self.start = xy
                self.when = time.monotonic()
                self.moved = 0
            # Main panel's native 400x712 portrait -> 712x400 landscape.
            xtest.fake_input(d, X.MotionNotify, x=max(0, min(711, xy[1])), y=max(0, min(399, 400 - xy[0])))
            if not self.down:
                xtest.fake_input(d, X.ButtonPress, 1)
            self.last = xy
        elif self.down:
            xtest.fake_input(d, X.ButtonRelease, 1)
            self.last = None
        self.down = down
        d.flush()

    def event(self, typ, code, val, d):
        result = self.frames.feed(typ, code, val)
        if result is not None:
            kind, points = result
            if kind == 'cancel':
                self.pad.reset()
            self.frame(d, points)


def main():
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    d = display.Display()
    devices = []
    button = None
    menu_mode = False
    locked = False
    cursor = SoftwareCursor(d)
    try:
        for sys in glob.glob('/sys/class/input/event*'):
            with open(sys + '/device/name') as f:
                name = f.read().strip()
            path = '/dev/input/' + os.path.basename(sys)
            if name in ('fts_ts', 'cyttsp5_mt', 'fts_ts_3269'):
                devices.append(Touch(name, path))
            elif name == 'gpio-keys':
                button = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        if not any(t.name != 'fts_ts' for t in devices):
            raise RuntimeError('main touchscreen not found')
        print('input bridge ready:', ', '.join(t.name for t in devices), flush=True)
        by_fd = {t.fd: t for t in devices}
        fds = list(by_fd) + ([button] if button is not None else [])
        next_config = 0.
        last_config = None
        while running:
            now = time.monotonic()
            if now >= next_config:
                cfg = load_settings()
                if cfg != last_config:
                    for touch in devices:
                        touch.pad.configure(cfg)
                    last_config = cfg
                next_config = now + 1.
            menu_now = Path('/run/storycam/qs-menu').exists()
            lock_now = Path('/run/storycam/screen-locked').exists()
            if menu_now != menu_mode or lock_now != locked:
                for touch in devices:
                    touch.frames.reset()
                    touch.down = False
                    touch.last = None
                    touch.pad.reset()
                xtest.fake_input(d, X.ButtonRelease, 1)
                d.flush()
                menu_mode, locked = menu_now, lock_now
            for touch in devices:
                want_grab = touch.name == 'fts_ts' or not menu_mode
                if want_grab != touch.grabbed:
                    try:
                        fcntl.ioctl(touch.fd, GRAB, int(want_grab))
                        touch.grabbed = want_grab
                    except OSError:
                        # QS/browser may need one tick to release their grab.
                        # Never kill the desktop over a transient hand-off.
                        pass
            for fd in select.select(fds, [], [], .05)[0]:
                data = os.read(fd, EVENT.size * 64)
                for off in range(0, len(data) - EVENT.size + 1, EVENT.size):
                    _, _, typ, code, val = EVENT.unpack_from(data, off)
                    if fd != button and not menu_mode and not locked and by_fd[fd].grabbed:
                        by_fd[fd].event(typ, code, val, d)
            if not menu_mode and not locked:
                cursor.update()
    finally:
        for touch in devices:
            fcntl.ioctl(touch.fd, GRAB, 0)
            os.close(touch.fd)
        if button is not None:
            os.close(button)
        xtest.fake_input(d, X.ButtonRelease, 1)
        cursor.window.destroy()
        d.sync()
        d.close()


if __name__ == '__main__':
    main()
