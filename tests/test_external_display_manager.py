"""Pure offline attachment/session tests; no ADB, Wayland or system services."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('external_display', ROOT / 'device/external-display.py')
display = importlib.util.module_from_spec(spec)
spec.loader.exec_module(display)


def inventory(dp=True, dp_id=24, width=1920, protocols=True):
    outputs = [dict(name='DSI-1-61', id=16, x=0, y=0, width=712, height=400,
                    native_width=400, native_height=712, transform=3),
               dict(name='DSI-2-73', id=17, x=712, y=0, width=342, height=342,
                    native_width=342, native_height=342, transform=0)]
    if dp:
        outputs.append(dict(name='DP-79', id=dp_id, x=1054, y=0, width=width, height=1080,
                            native_width=width, native_height=1080, transform=0))
    return dict(outputs=outputs, capture=protocols, mirror=protocols)


class ConnectionTests(unittest.TestCase):
    def test_sysfs_dp_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dp = root / 'card0-DP-1'
            dp.mkdir()
            (dp / 'status').write_text('disconnected\n')
            old = display.DRM
            display.DRM = root
            try:
                self.assertFalse(display.dp_connected())
                (dp / 'status').write_text('connected\n')
                self.assertTrue(display.dp_connected())
            finally:
                display.DRM = old

    def test_no_dp_never_prompts(self):
        c = display.Connection()
        c.update(inventory(False))
        self.assertEqual(c.phase, 'disconnected')
        self.assertEqual(c.session, '')

    def test_connect_prompts_and_selects_by_name(self):
        c = display.Connection()
        c.update(inventory())
        self.assertEqual(c.phase, 'prompt')
        self.assertEqual(c.source['name'], 'DSI-1-61')
        self.assertEqual(c.target['name'], 'DP-79')
        self.assertEqual(len(c.session), 32)

    def test_ignore_lasts_for_this_attachment(self):
        c = display.Connection()
        c.update(inventory())
        c.choose('device', c.session)
        token = c.session
        self.assertFalse(c.update(inventory()))
        self.assertEqual(c.phase, 'ignored')
        self.assertEqual(c.session, token)

    def test_unplug_then_replug_reprompts(self):
        c = display.Connection()
        c.update(inventory())
        token = c.session
        c.choose('device', token)
        c.update(inventory(False))
        self.assertIsNone(c.target)
        c.update(inventory())
        self.assertEqual(c.phase, 'prompt')
        self.assertNotEqual(c.session, token)

    def test_registry_id_change_detects_quick_replug(self):
        c = display.Connection()
        c.update(inventory())
        token = c.session
        c.choose('device', token)
        c.update(inventory(dp_id=30))
        self.assertEqual(c.phase, 'prompt')
        self.assertNotEqual(c.session, token)

    def test_stale_ui_cannot_choose_for_new_connection(self):
        c = display.Connection()
        c.update(inventory())
        token = c.session
        c.update(inventory(width=1280))
        with self.assertRaises(ValueError):
            c.choose('mirror', token)
        self.assertEqual(c.phase, 'prompt')

    def test_mirror_never_moves_source(self):
        c = display.Connection()
        c.update(inventory())
        c.choose('mirror', c.session)
        self.assertEqual(c.phase, 'starting')
        self.assertEqual((c.source['x'], c.source['y']), (0, 0))
        self.assertEqual((c.target['x'], c.target['y']), (1054, 0))

    def test_external_only_rejected(self):
        c = display.Connection()
        c.update(inventory())
        with self.assertRaises(ValueError):
            c.choose('external', c.session)
        self.assertFalse(c.status()['external_only_supported'])
        self.assertFalse(c.status()['external_touch_supported'])

    def test_missing_protocols_fail_without_config_fallback(self):
        c = display.Connection()
        c.update(inventory(protocols=False))
        self.assertEqual(c.phase, 'error')
        self.assertEqual(c.mode, 'device')

    def test_request_token_and_mode_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            with self.assertRaises(ValueError):
                display.request('mirror', 'shell;injection', p)
            with self.assertRaises(ValueError):
                display.request('external', 'f' * 32, p)
            self.assertEqual(list(p.iterdir()), [])
            display.request('device', 'f' * 32, p)
            self.assertEqual(json.loads((p / 'external-display-request.json').read_text()),
                             {'mode': 'device', 'session': 'f' * 32})

    def test_atomic_publication_replaces_and_leaves_no_temp(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / 'state.json'
            display.atomic(p, 'old')
            display.atomic(p, 'new')
            self.assertEqual(p.read_text(), 'new')
            self.assertEqual(list(p.parent.iterdir()), [p])


if __name__ == '__main__':
    unittest.main()
