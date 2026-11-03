#!/usr/bin/env python3
"""Touch-sized guest Wi-Fi front end for the local host broker (GTK3)."""
import json
import socket
import threading
import gi
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk, GLib


class Panel(Gtk.Window):
    def __init__(self):
        super().__init__(title='StoryCam Wi-Fi / Hardware')
        self.set_default_size(640, 340)
        self.set_border_width(12)
        self.connect('destroy', Gtk.main_quit)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        self.add(box)
        self.network = Gtk.ComboBoxText.new_with_entry()
        self.network.get_child().set_placeholder_text('Wi-Fi SSID')
        box.pack_start(self.network, False, False, 0)
        self.password = Gtk.Entry()
        self.password.set_placeholder_text('Password (or use saved network)')
        self.password.set_visibility(False)
        box.pack_start(self.password, False, False, 0)
        row = Gtk.Box(spacing=8)
        box.pack_start(row, False, False, 0)
        for title, action in [('Scan', 'scan'), ('Connect', 'connect'), ('Saved connect', 'saved-connect'), ('Status', 'status'), ('Bluetooth', 'bluetooth')]:
            b = Gtk.Button(label=title)
            b.set_size_request(-1, 42)
            b.connect('clicked', lambda _, a=action: self.request(a))
            row.pack_start(b, True, True, 0)
        self.info = Gtk.Label(label='Shares camera Wi-Fi driver. No second network manager.\nBluetooth uses vendor BSA, not BlueZ.')
        self.info.set_line_wrap(True)
        box.pack_start(self.info, True, True, 0)
        self.show_all()
        self.request('saved')

    def request(self, action):
        req = {'action': 'connect' if action == 'saved-connect' else action,
               'ssid': self.network.get_child().get_text(),
               'password': self.password.get_text(), 'saved': action == 'saved-connect'}
        self.info.set_text('Working…')

        def work():
            try:
                with socket.socket(socket.AF_UNIX) as sock:
                    sock.settimeout(65)
                    sock.connect('/run/storycam/network.sock')
                    sock.sendall(json.dumps(req).encode() + b'\n')
                    data = b''
                    while b'\n' not in data:
                        chunk = sock.recv(65536)
                        if not chunk:
                            break
                        data += chunk
                msg = json.loads(data)['text']
            except Exception:
                msg = 'Hardware broker unavailable or timed out'
            GLib.idle_add(self.result, action, msg)
        threading.Thread(target=work, daemon=True).start()

    def result(self, action, msg):
        if action in ('scan', 'saved'):
            self.network.remove_all()
            lines = msg.splitlines()[1:] if action == 'scan' else msg.splitlines()
            for line in lines:
                self.network.append_text(line.split('|')[0])
            self.network.set_active(0)
        self.info.set_text(msg[:700])


if __name__ == '__main__':
    Panel()
    Gtk.main()
