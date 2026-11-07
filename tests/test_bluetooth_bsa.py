import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location('bt', Path(__file__).parents[1] / 'device/bluetooth-bsa.py')
bt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bt)


class BsaParsing(unittest.TestCase):
    def test_device_and_deduplication(self):
        raw = 'SC_BT_DEVICE 01:02:03:04:05:06 48656164736574\n' * 2
        self.assertEqual(bt.parse_devices(raw), [{'address': '01:02:03:04:05:06', 'name': 'Headset'}])

    def test_unicode_and_control_characters(self):
        name = '测试\n耳机'.encode().hex()
        self.assertEqual(bt.parse_devices('SC_BT_DEVICE AA:BB:CC:DD:EE:FF ' + name)[0]['name'], '测试耳机')

    def test_empty_and_invalid_utf8(self):
        self.assertEqual(bt.parse_devices('SC_BT_DEVICE 01:02:03:04:05:06 ')[0]['name'], '未命名设备')
        self.assertEqual(bt.parse_devices('SC_BT_DEVICE 01:02:03:04:05:06 ff')[0]['name'], '\ufffd')

    def test_ignore_vendor_logs_and_malformed(self):
        self.assertEqual(bt.parse_devices('vendor private information\nSC_BT_DEVICE malformed 1234\nSC_BT_DEVICE 01:02:03:04:05:06 f\nSC_BT_DEVICE 01:02:03:04:05:06 ' + '00'*250), [])


if __name__ == '__main__':
    unittest.main()
