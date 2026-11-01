import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

spec = importlib.util.spec_from_file_location('software_manager', Path(__file__).resolve().parents[1] / 'device' / 'software-manager.py')
sm = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sm)


class SoftwareManagerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        sm.ROOT = self.root / 'apps'
        self.archive = self.root / 'package.zip'

    def make_zip(self, extra=(), manifest=None):
        with zipfile.ZipFile(self.archive, 'w') as z:
            z.writestr('manifest.json', json.dumps(manifest or {'id': 'example', 'name': 'Example', 'version': '1'}))
            z.writestr('icon.png', b'icon')
            z.writestr('start.sh', 'exit 0\n')
            z.writestr('stop.sh', 'exit 0\n')
            z.writestr('app/main', 'hello')
            for path, content in extra:
                z.writestr(path, content)

    def test_install_list_and_duplicate(self):
        self.make_zip()
        self.assertEqual(sm.install(self.archive)['id'], 'example')
        self.assertEqual(sm.list_packages()[0]['name'], 'Example')
        self.assertEqual((sm.ROOT / 'example' / 'app' / 'main').read_text(), 'hello')
        with self.assertRaises(sm.PackageError):
            sm.install(self.archive)

    def test_reject_path_traversal_and_no_partial_install(self):
        self.make_zip([('app/../../escape', 'bad')])
        with self.assertRaises(sm.PackageError):
            sm.install(self.archive)
        self.assertFalse((self.root / 'escape').exists())
        self.assertEqual(sm.list_packages(), [])

    def test_reject_symlink_and_bad_id(self):
        self.make_zip(manifest={'id': '../outside', 'name': 'X', 'version': '1'})
        with self.assertRaises(sm.PackageError):
            sm.install(self.archive)
        self.make_zip()
        with zipfile.ZipFile(self.archive, 'a') as z:
            info = zipfile.ZipInfo('app/link')
            info.create_system = 3
            info.external_attr = 0o120777 << 16
            z.writestr(info, '/etc')
        with self.assertRaises(sm.PackageError):
            sm.install(self.archive)

    def test_missing_image_refuses_default_root(self):
        sm.ROOT = sm.DEFAULT_ROOT
        with patch.object(sm.subprocess, 'run') as run:
            run.return_value.returncode = 1
            with self.assertRaises(sm.PackageError):
                sm.ensure_storage()

    def test_low_space_does_not_extract(self):
        self.make_zip()
        with patch.object(sm.shutil, 'disk_usage', return_value=type('Usage', (), {'free': 1})()):
            with self.assertRaises(sm.PackageError):
                sm.install(self.archive)
        self.assertFalse((sm.ROOT / 'example').exists())

    def test_stop_and_uninstall_stay_scoped(self):
        self.make_zip()
        sm.install(self.archive)
        with patch.object(sm.subprocess, 'run') as run:
            sm.uninstall('example')
        self.assertEqual(run.call_args_list[-1].args[0], ['systemctl', 'stop', 'storydesk-app-example.service'])
        self.assertFalse((sm.ROOT / 'example').exists())


if __name__ == '__main__':
    unittest.main()
