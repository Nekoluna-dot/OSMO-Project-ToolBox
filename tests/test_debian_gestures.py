import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('pad', Path(__file__).parents[1] / 'experimental/debian/touchpad.py')
pad = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pad)


class Gestures(unittest.TestCase):
    def test_tap(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10)}, 0)
        self.assertEqual(g.frame({}, .1), [('click', 1)])

    def test_two_finger_staggered_tap(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10)}, 0)
        self.assertEqual(g.frame({1: (10, 10), 2: (200, 200)}, .04), [])
        self.assertEqual(g.frame({2: (200, 200)}, .1), [])
        self.assertEqual(g.frame({}, .15), [('click', 3)])

    def test_scroll_never_clicks_or_moves_cursor(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10), 2: (20, 20)}, 0)
        self.assertEqual(g.frame({1: (10, 43), 2: (20, 53)}, .1), [('click', 5), ('click', 5)])
        self.assertEqual(g.frame({1: (10, 43)}, .2), [])
        self.assertEqual(g.frame({}, .25), [])

    def test_horizontal_scroll(self):
        g = pad.PadGesture()
        g.frame({1: (20, 10), 2: (40, 20)}, 0)
        self.assertEqual(g.frame({1: (37, 10), 2: (57, 20)}, .1), [('click', 6)])

    def test_drag_not_tap(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10)}, 0)
        self.assertEqual(g.frame({1: (30, 40)}, .1), [('move', -34., 51.)])
        self.assertEqual(g.frame({}, .2), [])

    def test_reset_cancels_tap_and_wheel_residue(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10), 2: (20, 20)}, 0)
        g.frame({1: (10, 24), 2: (20, 34)}, .1)
        g.reset()
        self.assertEqual(g.frame({}, .15), [])
        g.frame({3: (10, 10), 4: (20, 20)}, 1)
        self.assertEqual(g.frame({3: (10, 14), 4: (20, 24)}, 1.1), [])


class Robustness(unittest.TestCase):
    def test_noisy_tap(self):
        g = pad.PadGesture()
        for i in range(20):
            g.frame({1: (100+i%2*2, 100), 2: (200+i%2*2, 100)}, i*.01)
        self.assertEqual(g.frame({}, .25), [('click', 3)])

    def test_opposite_motion_is_not_a_tap(self):
        g = pad.PadGesture()
        g.frame({1: (100, 100), 2: (200, 100)}, 0)
        g.frame({1: (70, 100), 2: (230, 100)}, .1)
        self.assertEqual(g.frame({}, .2), [])

    def test_three_fingers_cancel(self):
        g = pad.PadGesture()
        g.frame({1: (10, 10), 2: (20, 20), 3: (30, 30)}, 0)
        g.frame({1: (10, 10), 2: (20, 20)}, .1)
        self.assertEqual(g.frame({1: (10, 50), 2: (20, 60)}, .15), [])
        self.assertEqual(g.frame({}, .2), [])

    def test_small_slow_motion_accumulates(self):
        g = pad.PadGesture()
        g.configure({'pointer_speed': .25})
        g.frame({1: (100, 100)}, 0)
        events = []
        for i in range(1, 5):
            events += g.frame({1: (100+i, 100+i)}, i*.02)
        self.assertEqual(events, [('move', -1, 1)])

    def test_scroll_gain(self):
        g = pad.PadGesture()
        g.configure({'scroll_speed': 2.})
        g.frame({1: (10, 10), 2: (20, 20)}, 0)
        self.assertEqual(g.frame({1: (10, 26), 2: (20, 36)}, .1), [('click', 5), ('click', 5)])

    def test_bad_settings(self):
        self.assertEqual(pad.settings({'pointer_speed': float('nan'), 'scroll_speed': 'bad'}), pad.DEFAULTS)
        self.assertEqual(pad.settings({'pointer_speed': 999, 'scroll_speed': -3}), {'pointer_speed': 4., 'scroll_speed': .25})

    def test_settings_roundtrip(self):
        import tempfile
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'settings.json'
            self.assertEqual(pad.load_settings(path), pad.DEFAULTS)
            pad.save_settings({'pointer_speed': .5, 'scroll_speed': 2.}, path)
            self.assertEqual(pad.load_settings(path), {'pointer_speed': .5, 'scroll_speed': 2.})

    def test_protocol_b_complete_frames(self):
        f = pad.TouchFrames()
        for slot in (0, 1):
            for code, value in [(47, slot), (57, slot+100), (53, 100+slot*50), (54, 100)]:
                self.assertIsNone(f.feed(3, code, value))
        self.assertEqual(f.feed(0, 0, 0), ('frame', {100: (100, 100), 101: (150, 100)}))
        f.feed(3, 57, -1)
        self.assertEqual(f.feed(0, 0, 0), ('frame', {100: (100, 100)}))
        f.feed(1, 330, 0)
        self.assertEqual(f.feed(0, 0, 0), ('frame', {}))

    def test_dropped_frame_cancels_until_release(self):
        f = pad.TouchFrames()
        self.assertEqual(f.feed(0, 3, 0), ('cancel', {}))
        for code, value in [(47, 0), (57, 100), (53, 10), (54, 20)]:
            f.feed(3, code, value)
        self.assertIsNone(f.feed(0, 0, 0))
        f.feed(1, 330, 0)
        self.assertIsNone(f.feed(0, 0, 0))
        self.assertEqual(f.feed(0, 0, 0), ('frame', {}))


if __name__ == '__main__':
    unittest.main()
