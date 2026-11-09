"""Offline installer safety tests: no device access."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('display_install', ROOT / 'scripts/install-external-display.py')
install = importlib.util.module_from_spec(spec)
spec.loader.exec_module(install)


class InstallSafetyTests(unittest.TestCase):
    def test_script_crlf_normalized_before_push(self):
        with tempfile.TemporaryDirectory() as tmp:
            for suffix in ('.sh', '.py', '.service'):
                path = Path(tmp) / ('payload' + suffix)
                path.write_bytes(b'#!/bin/sh\r\nexit 0\r\n')
                self.assertEqual(install.deployment_bytes(path), b'#!/bin/sh\nexit 0\n')

    def test_binary_not_normalized(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'storycam-mirror'
            data = b'\x7fELF\r\n\x00'
            path.write_bytes(data)
            self.assertEqual(install.deployment_bytes(path), data)

    def test_disable_removes_marker(self):
        self.assertEqual(install.enable_command(False), f'rm -f {install.SC}/external-display-enabled')
        self.assertEqual(install.enable_command(True), f'touch {install.SC}/external-display-enabled')


if __name__ == '__main__':
    unittest.main()
