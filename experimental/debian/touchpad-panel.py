#!/usr/bin/env python3
"""Guest-local touchpad gain settings; live reload, no host performance changes."""
import gi
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk, GLib
from storycam_touchpad import DEFAULTS, load_settings, save_settings


class Panel(Gtk.Window):
    def __init__(self):
        super().__init__(title='小屏触控板 · StoryCam')
        self.set_default_size(620, 310)
        self.set_border_width(16)
        self.connect('destroy', Gtk.main_quit)
        self.pending = 0
        self.scales = {}
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        self.add(box)
        hint = Gtk.Label(label='单指移动 / 轻点左键；双指轻点右键 / 滑动滚动\n左右反转、上下不变；速度独立调节，保存后约 1 秒生效。', xalign=0)
        box.pack_start(hint, False, False, 0)
        cfg = load_settings()
        for key, title in [('pointer_speed', '指针灵敏度'), ('scroll_speed', '滚动灵敏度')]:
            box.pack_start(Gtk.Label(label=title, xalign=0), False, False, 0)
            scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, .25, 4., .05)
            scale.set_digits(2)
            scale.set_value(cfg[key])
            scale.set_size_request(-1, 42)
            scale.connect('value-changed', self.changed)
            self.scales[key] = scale
            box.pack_start(scale, False, False, 0)
        footer = Gtk.Box(spacing=10)
        self.status = Gtk.Label(label='配置保存在 Debian 内，重启保留。', xalign=0)
        footer.pack_start(self.status, True, True, 0)
        reset = Gtk.Button(label='恢复默认')
        reset.connect('clicked', self.reset)
        footer.pack_end(reset, False, False, 0)
        box.pack_start(footer, False, False, 0)
        self.show_all()

    def changed(self, _):
        if self.pending:
            GLib.source_remove(self.pending)
        self.pending = GLib.timeout_add(200, self.save)

    def save(self):
        self.pending = 0
        try:
            save_settings({key: scale.get_value() for key, scale in self.scales.items()})
            self.status.set_text('已保存，约 1 秒内生效。')
        except OSError:
            self.status.set_text('保存失败，请检查磁盘空间和权限。')
        return False

    def reset(self, _):
        for key, scale in self.scales.items():
            scale.set_value(DEFAULTS[key])


if __name__ == '__main__':
    Panel()
    Gtk.main()
