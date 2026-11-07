#!/usr/bin/env python3
"""BSA discovery frontend. Does not pretend discovery is pairing/connection."""
import json
import socket
import threading
import gi
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk, GLib


class Panel(Gtk.Window):
    def __init__(self):
        super().__init__(title='蓝牙 · StoryCam BSA')
        self.set_default_size(660, 345)
        self.set_border_width(12)
        self.connect('destroy', Gtk.main_quit)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        self.add(box)
        self.status = Gtk.Label(label='使用相机现有蓝牙服务，不启动第二套驱动。', xalign=0)
        self.status.set_line_wrap(True)
        box.pack_start(self.status, False, False, 0)
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.add(self.rows)
        box.pack_start(scroll, True, True, 0)
        note = Gtk.Label(label='当前阶段：传统蓝牙扫描。让设备进入可发现/配对模式。\n发现设备不代表已配对；连接、音频、键鼠尚未接入。', xalign=0)
        note.set_line_wrap(True)
        box.pack_start(note, False, False, 0)
        self.scan_button = Gtk.Button(label='扫描附近设备')
        self.scan_button.set_size_request(-1, 44)
        self.scan_button.connect('clicked', lambda _: self.request('bluetooth-scan'))
        box.pack_start(self.scan_button, False, False, 0)
        self.show_all()
        self.request('bluetooth-status')

    def request(self, action):
        self.scan_button.set_sensitive(False)
        self.status.set_text('正在扫描（最长约 20 秒）…' if action.endswith('scan') else '检查蓝牙服务…')
        def work():
            try:
                with socket.socket(socket.AF_UNIX) as sock:
                    sock.settimeout(25)
                    sock.connect('/run/storycam/network.sock')
                    sock.sendall(json.dumps({'action': action}).encode() + b'\n')
                    data = b''
                    while b'\n' not in data and len(data) < 262144:
                        part = sock.recv(16384)
                        if not part:
                            break
                        data += part
                    result = json.loads(data)
            except (OSError, ValueError):
                result = {'ok': False, 'text': '蓝牙桥接不可用或超时。'}
            GLib.idle_add(self.result, action, result)
        threading.Thread(target=work, daemon=True).start()

    def result(self, action, response):
        self.scan_button.set_sensitive(True)
        if not response.get('ok'):
            self.status.set_text(str(response.get('text', '扫描失败'))[:250])
            return False
        data = response['text']
        if not data.get('server'):
            self.status.set_text('相机 BSA 服务未运行；请先在相机端启用蓝牙。')
        elif not data.get('scan_supported'):
            self.status.set_text('当前固件 ABI 或桥接库尚不支持；未修改蓝牙驱动。')
        elif action.endswith('scan'):
            for row in self.rows.get_children():
                self.rows.remove(row)
            for device in data['devices']:
                row = Gtk.Label(label=device['name'] + '\n' + device['address'], xalign=0)
                row.set_margin_start(10)
                row.set_margin_top(8)
                row.set_margin_bottom(8)
                self.rows.add(row)
            self.rows.show_all()
            self.status.set_text(f"扫描完成：发现 {len(data['devices'])} 个设备（尚未配对）。")
        else:
            self.status.set_text('BSA 服务可用；点击下方按钮扫描。')
        return False


if __name__ == '__main__':
    Panel()
    Gtk.main()
