#!/usr/bin/env python3
"""Touch-friendly Wi-Fi picker. Network ownership remains with the camera."""
import json
import socket
import threading
import gi
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk, GLib


class Panel(Gtk.Window):
    def __init__(self):
        super().__init__(title='Wi-Fi · StoryCam')
        self.set_default_size(680, 365)
        self.set_border_width(12)
        self.connect('destroy', Gtk.main_quit)
        self.saved = set()
        self.busy = False
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        self.add(box)
        header = Gtk.Box(spacing=8)
        self.status = Gtk.Label(label='读取连接状态…', xalign=0)
        self.status.set_line_wrap(True)
        header.pack_start(self.status, True, True, 0)
        self.scan = Gtk.Button(label='刷新网络')
        self.scan.set_size_request(110, 42)
        self.scan.connect('clicked', lambda _: self.request('networks'))
        header.pack_end(self.scan, False, False, 0)
        box.pack_start(header, False, False, 0)
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.SINGLE)
        self.rows.connect('row-selected', self.selected)
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.add(self.rows)
        box.pack_start(scroll, True, True, 0)
        entry = Gtk.Box(spacing=8)
        self.ssid = Gtk.Entry(placeholder_text='选择上方网络，或输入隐藏网络名称')
        self.ssid.set_size_request(-1, 40)
        entry.pack_start(self.ssid, True, True, 0)
        self.password = Gtk.Entry(placeholder_text='密码；已保存的网络可留空', visibility=False)
        self.password.set_input_purpose(Gtk.InputPurpose.PASSWORD)
        self.password.connect('activate', lambda _: self.connect_network())
        entry.pack_start(self.password, True, True, 0)
        eye = Gtk.CheckButton(label='显示')
        eye.connect('toggled', lambda w: self.password.set_visibility(w.get_active()))
        entry.pack_end(eye, False, False, 0)
        box.pack_start(entry, False, False, 0)
        footer = Gtk.Box(spacing=8)
        self.info = Gtk.Label(label='轻点网络后连接；与相机共享 Wi-Fi，不另启网络服务。', xalign=0)
        self.info.set_line_wrap(True)
        footer.pack_start(self.info, True, True, 0)
        self.connect_button = Gtk.Button(label='连接')
        self.connect_button.set_size_request(100, 44)
        self.connect_button.connect('clicked', lambda _: self.connect_network())
        footer.pack_end(self.connect_button, False, False, 0)
        box.pack_start(footer, False, False, 0)
        self.show_all()
        self.request('networks')

    def selected(self, _, row):
        if row:
            self.ssid.set_text(row.ssid)
            self.password.set_text('')
            self.info.set_text('已保存：直接连接，或输入新密码。' if row.ssid in self.saved else '输入密码后连接；开放网络可留空。')

    def connect_network(self):
        ssid = self.ssid.get_text()
        if not ssid:
            self.info.set_text('请先选择或输入网络名称。')
            return
        self.request('connect', ssid=ssid, password=self.password.get_text(),
                     saved=ssid in self.saved and not self.password.get_text())

    def request(self, action, **kwargs):
        if self.busy:
            return
        self.busy = True
        self.scan.set_sensitive(False)
        self.connect_button.set_sensitive(False)
        self.info.set_text('正在扫描附近网络…' if action == 'networks' else '正在连接，请稍候…')
        req = {'action': action, **kwargs}
        def work():
            try:
                with socket.socket(socket.AF_UNIX) as sock:
                    sock.settimeout(65)
                    sock.connect('/run/storycam/network.sock')
                    sock.sendall(json.dumps(req).encode() + b'\n')
                    data = b''
                    while b'\n' not in data and len(data) < 262144:
                        chunk = sock.recv(16384)
                        if not chunk:
                            break
                        data += chunk
                result = json.loads(data)
            except (OSError, ValueError):
                result = {'ok': False, 'text': '网络服务不可用或操作超时，请重试。'}
            GLib.idle_add(self.result, action, result)
        threading.Thread(target=work, daemon=True).start()

    def result(self, action, result):
        self.busy = False
        self.scan.set_sensitive(True)
        self.connect_button.set_sensitive(True)
        if result.get('ok') and action == 'networks':
            data = result['text']
            self.saved = set(data['saved'])
            self.status.set_text(data['status'])
            for row in self.rows.get_children():
                self.rows.remove(row)
            for net in data['networks']:
                row = Gtk.ListBoxRow()
                row.ssid = net['ssid']
                line = Gtk.Box(spacing=12)
                line.set_border_width(10)
                line.pack_start(Gtk.Label(label=net['ssid'], xalign=0), True, True, 0)
                desc = ('已保存 · ' if net['ssid'] in self.saved else '') + net['security']
                line.pack_end(Gtk.Label(label=f"{desc}   {net['signal']} dBm"), False, False, 0)
                row.add(line)
                self.rows.add(row)
            self.rows.show_all()
            self.info.set_text(f"发现 {len(data['networks'])} 个网络。轻点选择，再按连接。")
        else:
            self.info.set_text(str(result.get('text', '操作失败'))[:350])
            if action == 'connect' and result.get('ok'):
                self.password.set_text('')
                self.request('networks')
        return False


if __name__ == '__main__':
    Panel()
    Gtk.main()
