"""Frame-based touchpad gestures, independent of evdev/X11 for unit testing."""
import json
import math
from pathlib import Path

CONFIG = Path('/root/.config/storycam/touchpad.json')
DEFAULTS = {'pointer_speed': 1.7, 'scroll_speed': 1.0}


def settings(values):
    result = DEFAULTS.copy()
    if not isinstance(values, dict):
        return result
    for key in result:
        value = values.get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value):
            result[key] = max(.25, min(4., float(value)))
    return result


def load_settings(path=CONFIG):
    try:
        return settings(json.loads(path.read_text()))
    except (OSError, ValueError):
        return DEFAULTS.copy()


def save_settings(values, path=CONFIG):
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix('.tmp')
    temp.write_text(json.dumps(settings(values)) + '\n')
    temp.replace(path)


class TouchFrames:
    """Protocol-B evdev decoder. Publish contacts only at SYN_REPORT.

    After SYN_DROPPED, discard the gesture until BTN_TOUCH reports all-up.
    Replaying the incomplete frame can otherwise synthesize a stray click.
    """
    def __init__(self):
        self.reset()

    def reset(self):
        self.slot = 0
        self.ids = [-1] * 32
        self.x = [None] * 32
        self.y = [None] * 32
        self.dropped = False
        self.all_up = False

    def feed(self, typ, code, val):
        if typ == 0 and code == 3:
            self.reset()
            self.dropped = True
            return 'cancel', {}
        if typ == 1 and code == 330:
            self.all_up = not bool(val)
        if self.dropped:
            if typ == 0 and code == 0 and self.all_up:
                self.reset()
            return None
        if typ == 3:
            if code == 47:
                self.slot = val
            elif 0 <= self.slot < 32:
                if code == 57:
                    self.ids[self.slot] = val
                    if val >= 0:
                        self.all_up = False
                elif code == 53:
                    self.x[self.slot] = val
                elif code == 54:
                    self.y[self.slot] = val
        elif typ == 0 and code == 0:
            if self.all_up:
                self.ids = [-1] * 32
            points = {self.ids[i]: (self.x[i], self.y[i]) for i in range(32)
                      if self.ids[i] >= 0 and self.x[i] is not None and self.y[i] is not None}
            return 'frame', points
        return None


class PadGesture:
    def __init__(self):
        self.configure(DEFAULTS)
        self.reset()

    def configure(self, values):
        cfg = settings(values)
        self.pointer_speed = cfg['pointer_speed']
        self.scroll_speed = cfg['scroll_speed']
        # No leftover fractions when changing gain.
        self.motion = [0., 0.]
        self.wheel = [0., 0.]

    def reset(self):
        self.contacts = ()
        self.last = None
        self.started = 0
        self.max_fingers = 0
        self.origins = {}
        self.moved = False
        self.wheel = [0., 0.]
        self.motion = [0., 0.]
        self.scrolled = False

    def frame(self, points, now):
        """points: {tracking_id: (x,y)}. Returns ('move',dx,dy)/('click',button).

        Consume complete SYN_REPORT frames, not individual axis updates. Finger
        additions/lifts never create a centroid jump. Once a gesture has used
        two fingers, its trailing finger cannot move the cursor or left-click.
        """
        events = []
        ids = tuple(sorted(points))
        if not ids:
            if self.contacts and now - self.started <= .45 and not self.moved and not self.scrolled:
                if self.max_fingers in (1, 2):
                    events.append(('click', 3 if self.max_fingers == 2 else 1))
            self.reset()
            return events
        xy = tuple(sum(points[i][axis] for i in ids) / len(ids) for axis in (0, 1))
        if not self.contacts:
            self.started = now
        self.max_fingers = max(self.max_fingers, len(ids))
        for ident in ids:
            origin = self.origins.setdefault(ident, points[ident])
            # Use displacement of EACH finger rather than total noisy path
            # length or centroid displacement (opposite motions can cancel).
            if math.hypot(points[ident][0] - origin[0], points[ident][1] - origin[1]) >= 18:
                self.moved = True
        if ids == self.contacts and self.last is not None:
            dx, dy = self.last[0] - xy[0], xy[1] - self.last[1]
            if len(ids) == 2 and self.max_fingers == 2:
                self.wheel[0] += dx * self.scroll_speed
                self.wheel[1] += dy * self.scroll_speed
                for axis, negative, positive in ((1, 4, 5), (0, 6, 7)):
                    while abs(self.wheel[axis]) >= 16:
                        events.append(('click', positive if self.wheel[axis] > 0 else negative))
                        self.wheel[axis] += -16 if self.wheel[axis] > 0 else 16
                        self.scrolled = True
            elif len(ids) == 1 and self.max_fingers == 1:
                # Accumulate subpixels so low sensitivity never drops slow
                # 1-pixel evdev motion (rounding each frame would lose it).
                self.motion[0] += dx * self.pointer_speed
                self.motion[1] += dy * self.pointer_speed
                move = tuple(math.trunc(v) for v in self.motion)
                for axis in (0, 1):
                    self.motion[axis] -= move[axis]
                if any(move):
                    events.append(('move', *move))
        else:
            self.wheel = [0., 0.]
            self.motion = [0., 0.]
        self.contacts, self.last = ids, xy
        return events
