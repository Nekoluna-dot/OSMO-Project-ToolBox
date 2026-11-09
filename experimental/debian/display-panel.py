#!/usr/bin/env python3
"""Debian's UI for the same host-side compositor mirror; no guest display driver."""
import argparse
import json
import os
from pathlib import Path
import tempfile
import gi

gi.require_version('Gtk', '3.0')
from gi.repository import GLib, Gtk

CONTROL = Path('/run/storycam')


def read_state():
    try:
        return json.loads((CONTROL / 'external-display.json').read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


class Panel:
    def __init__(self, watch):
        self.watch = watch
        self.seen = ''
        self.session = ''
        self.window = Gtk.Window(title='StoryCam 外接显示器')
        self.window.set_default_size(660, 340)
        self.window.set_position(Gtk.WindowPosition.CENTER)
        self.window.set_keep_above(True)
        self.window.connect('delete-event', self.close)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=18)
        box.set_border_width(20)
        self.window.add(box)
        title = Gtk.Label()
        title.set_markup('<big><b>外接显示器</b></big>')
        box.pack_start(title, False, False, 0)
        self.label = Gtk.Label(label='显示管理未启动')
        self.label.set_line_wrap(True)
        box.pack_start(self.label, False, False, 0)
        row = Gtk.Box(spacing=18)
        for text, mode in [('仅设备屏幕', 'device'), ('复制屏幕', 'mirror')]:
            button = Gtk.Button(label=text)
            button.set_size_request(280, 48)
            button.connect('clicked', lambda _, value=mode: self.choose(value))
            row.pack_start(button, True, True, 0)
        box.pack_start(row, False, False, 0)
        disabled = Gtk.Button(label='仅外置屏幕 · 主屏触控板 / 键盘（后续实现）')
        disabled.set_sensitive(False)
        box.pack_start(disabled, False, False, 0)
        hint = Gtk.Label(label='复制主屏全部画面并保留比例；外屏触控尚未适配。\n仅设备屏幕忽略本次连接；拔插后重新询问。')
        hint.set_line_wrap(True)
        box.pack_end(hint, False, False, 0)
        self.tick()
        if not watch:
            self.window.show_all()
        GLib.timeout_add(500, self.tick)

    def choose(self, mode):
        if len(self.session) != 32 or any(c not in '0123456789abcdef' for c in self.session):
            return
        fd, tmp = tempfile.mkstemp(prefix='.display-request-', dir=CONTROL)
        try:
            with os.fdopen(fd, 'w', encoding='utf-8') as f:
                json.dump({'mode': mode, 'session': self.session}, f)
            os.replace(tmp, CONTROL / 'external-display-request.json')
        finally:
            if os.path.exists(tmp):
                os.unlink(tmp)
        self.window.hide()
        if not self.watch:
            Gtk.main_quit()

    def close(self, *_):
        if read_state().get('phase') == 'prompt':
            self.choose('device')
        else:
            self.window.hide()
            if not self.watch:
                Gtk.main_quit()
        return True

    def tick(self):
        state = read_state()
        self.session = state.get('session', '')
        self.label.set_text(state.get('message', '显示管理未启动'))
        if state.get('phase') == 'prompt' and self.session and self.session != self.seen:
            self.seen = self.session
            self.window.show_all()
            self.window.present()
        elif self.watch and state.get('phase') != 'prompt':
            self.window.hide()
        return True


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--watch', action='store_true')
    args = p.parse_args()
    panel = Panel(args.watch)
    Gtk.main()


if __name__ == '__main__':
    main()
