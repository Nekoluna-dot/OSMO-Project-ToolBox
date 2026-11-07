#!/usr/bin/env python3
"""Guest integration smoke test for GTK -> UNIX broker -> vendor BSA scan.
Displays a temporary window; prints counts only, never device addresses/names.
Requires the current Debian session and an existing camera BSA server.
"""
import importlib.util
import time
from pathlib import Path
import gi
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk

spec = importlib.util.spec_from_file_location('storycam_bluetooth_panel_test', '/usr/local/bin/storycam-bluetooth-panel.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
panel = module.Panel()

def wait():
    end = time.monotonic() + 26
    while not panel.scan_button.get_sensitive() and time.monotonic() < end:
        while Gtk.events_pending():
            Gtk.main_iteration_do(False)
        time.sleep(.02)
    assert panel.scan_button.get_sensitive(), 'GUI request timed out'

try:
    wait()
    assert 'BSA 服务可用' in panel.status.get_text(), 'BSA status failed'
    panel.request('bluetooth-scan')
    wait()
    assert '扫描完成' in panel.status.get_text(), 'GUI scan failed'
    print('DEVICE PASS: GTK + guest socket + host BSA scan; device_count=' + str(len(panel.rows.get_children())))
finally:
    # No Gtk.main loop in this smoke test; avoid main_quit warning on destroy.
    panel.hide()
