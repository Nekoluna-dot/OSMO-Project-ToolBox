"""Offline tests. Optional real ELF checks: STOCK_DISPLAY_DIR=/path/to/stock.

Requires pyelftools; does not execute vendor code or contact a camera.
"""
import importlib.util
import io
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


capture = module('display_capture', ROOT / 'experimental/external-display/capture.py')
inspector = module('display_elf', ROOT / 'experimental/external-display/inspect-wayland-elf.py')


class MetadataTest(unittest.TestCase):
    def fixture(self):
        blob = bytearray(512)
        struct.pack_into('<QiiQi4xQ', blob, 0, 0x1080, 4, 2, 0x1100, 1, 0x1130)
        blob[0x80:0x80 + 13] = b'xdg_toplevel\0'
        blob[0xa0:0xa0 + 9] = b'destroy\0\0'
        blob[0xb0:0xb0 + 16] = b'set_position\0uu\0'
        blob[0xc0:0xc0 + 12] = b'configure\0u\0'
        struct.pack_into('<QQQ', blob, 0x100, 0x10a0, 0x10a8, 0)
        struct.pack_into('<QQQ', blob, 0x118, 0x10b0, 0x10bd, 0)
        struct.pack_into('<QQQ', blob, 0x130, 0x10c0, 0x10ca, 0)
        reader = inspector.ElfReader.__new__(inspector.ElfReader)
        reader.segments = [(0x1000, bytes(blob))]
        reader.relocations = {}
        return reader

    def test_message_opcodes_and_empty_signature(self):
        interface = self.fixture().interface(0x1000)
        self.assertEqual(interface['name'], 'xdg_toplevel')
        self.assertEqual(interface['requests'][0], {'opcode': 0, 'name': 'destroy', 'signature': ''})
        self.assertEqual(interface['requests'][1]['signature'], 'uu')
        self.assertEqual(interface['events'][0]['name'], 'configure')

    def test_relocation_overrides_unrelocated_word(self):
        reader = self.fixture()
        reader.relocations[0x1000] = 0x10b0
        self.assertEqual(reader.pointer(0x1000), 0x10b0)

    def test_unmapped_pointer_fails(self):
        with self.assertRaises(ValueError):
            self.fixture().read(0xffff, 8)

    def test_bad_counts_fail(self):
        reader = self.fixture()
        blob = bytearray(reader.segments[0][1])
        struct.pack_into('<i', blob, 12, 1000)
        reader.segments = [(0x1000, bytes(blob))]
        with self.assertRaises(ValueError):
            reader.interface(0x1000)

    def test_non_elf_rejected(self):
        with self.assertRaises(Exception):
            inspector.ElfReader(io.BytesIO(b'not ELF'))


class CaptureTest(unittest.TestCase):
    def test_full_gui_name_uses_exe_not_truncated_comm(self):
        with patch.object(capture.os, 'readlink', return_value='/usr/bin/dji_gui_on_disp0'):
            self.assertEqual(capture.process_name(Path('/proc/42')), 'dji_gui_on_disp0')

    def test_process_name_falls_back_when_process_exits(self):
        with patch.object(capture.os, 'readlink', side_effect=FileNotFoundError):
            with patch.object(capture, 'read_text', return_value='weston'):
                self.assertEqual(capture.process_name(Path('/proc/42')), 'weston')

    def test_edid_read_does_not_consult_stat_size(self):
        with patch.object(Path, 'open', return_value=io.BytesIO(b'EDID')):
            self.assertEqual(capture.read_bytes('/sys/fake/edid'), b'EDID')

    def test_read_is_bounded(self):
        with patch.object(Path, 'open', return_value=io.BytesIO(b'x' * 100)):
            self.assertEqual(len(capture.read_bytes('/sys/fake/edid', 16)), 16)

    def test_event_number_and_usb_attributes_preserved(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            files = {'class/input/event17/dev': '13:81',
                     'class/input/event17/device/name': 'USB touchscreen',
                     'class/input/event17/device/id/vendor': '1234',
                     'class/input/event17/device/capabilities/abs': 'ffff',
                     'class/drm/card0-DP-1/status': 'connected',
                     'class/drm/card0-DP-1/modes': '1920x1080\n',
                     'class/drm/card0-DP-1/edid': 'EDID'}
            for name, value in files.items():
                p = root / name
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(value, encoding='utf-8')
            udev_root = root / 'udev'
            udev_root.mkdir()
            (udev_root / 'c13:81').write_text(
                'E:ID_INPUT_TOUCHSCREEN=1\nE:WL_OUTPUT=DP-79\nE:UNRELATED_SECRET=not-collected\n',
                encoding='utf-8')
            with patch.object(capture, 'SYS', root), patch.object(capture, 'UDEV_DATA', udev_root):
                state = capture.topology()
            self.assertIn('event17', state['inputs'])
            self.assertEqual(state['inputs']['event17']['udev'],
                             {'ID_INPUT_TOUCHSCREEN': '1', 'WL_OUTPUT': 'DP-79'})
            self.assertEqual(state['inputs']['event17']['attributes']['id/vendor'], '1234')
            self.assertEqual(state['connectors']['card0-DP-1']['edid_bytes'], 4)

    def test_scene_timeout_retains_partial_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            c = capture.Capture(Path(tmp), time.monotonic() + 20, 4096)
            with patch.object(capture.subprocess, 'run', side_effect=subprocess.TimeoutExpired(
                    'weston-debug', 2, output=b'Output DP-79')):
                c.command('scene.txt', ['weston-debug', 'scene-graph'])
            text = (Path(tmp) / 'scene.txt').read_text(encoding='utf-8')
            self.assertIn('status=timeout', text)
            self.assertIn('Output DP-79', text)

    def test_deadline_prevents_new_commands(self):
        with tempfile.TemporaryDirectory() as tmp:
            c = capture.Capture(Path(tmp), time.monotonic() - 1, 4096)
            with patch.object(capture.subprocess, 'run') as run:
                c.command('scene.txt', ['weston-debug'])
                run.assert_not_called()

    def test_byte_budget_prevents_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            c = capture.Capture(Path(tmp), time.monotonic() + 20, 3)
            with self.assertRaises(RuntimeError):
                c.save('too-big', b'1234')
            self.assertFalse((Path(tmp) / 'too-big').exists())


@unittest.skipUnless(os.environ.get('STOCK_DISPLAY_DIR'), 'stock ELF fixtures kept outside repository')
class StockElfTest(unittest.TestCase):
    def inspect(self, relative, names):
        with (Path(os.environ['STOCK_DISPLAY_DIR']) / relative).open('rb') as f:
            return {x['name']: x for x in inspector.ElfReader(f).find(set(names))}

    def test_three_stock_xdg_request_tables_match(self):
        tables = [self.inspect(p, ['xdg_toplevel'])['xdg_toplevel']['requests'] for p in
                  ['usr/lib/libewbsp_gfx_sender.so', 'usr/lib/libweston-desktop-10.so.0.0.2',
                   'usr/lib/gstreamer-1.0/libgstwaylandsink.so']]
        self.assertEqual(tables[0], tables[1])
        self.assertEqual(tables[1], tables[2])
        self.assertEqual(tables[0][6], {'opcode': 6, 'name': 'set_position', 'signature': 'uu'})
        self.assertEqual(tables[0][12]['name'], 'set_fullscreen')

    def test_gbm_and_power_protocols_decode(self):
        gbm = self.inspect('usr/lib/libewbsp_gfx_sender.so', ['gbm_buffer_params'])
        self.assertEqual(gbm['gbm_buffer_params']['requests'][1]['signature'], 'hhuuui')
        power = self.inspect('usr/lib/libdisplay_controller.so', ['weston_qti_extn'])
        self.assertEqual(power['weston_qti_extn']['requests'][6]['name'], 'new_set_brightness')


if __name__ == '__main__':
    unittest.main()
