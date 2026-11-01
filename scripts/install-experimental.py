#!/usr/bin/env python3
"""Install opt-in Action-Desktop components without replacing the LVGL binary."""
import argparse
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SC = '/mnt/media_rw/emulated/StoryCam'


def main():
    p = argparse.ArgumentParser(description='Install experimental Rust desktop and/or browser support')
    p.add_argument('--adb', default='adb')
    p.add_argument('--serial', required=True)
    p.add_argument('--rust', action='store_true', help='install experimental Rust desktop and QS (does not select it)')
    p.add_argument('--browser', action='store_true', help='install browser/OSK integration; Chrome itself is not included')
    args = p.parse_args()
    if not (args.rust or args.browser):
        p.error('specify --rust and/or --browser')
    prefix = [args.adb, '-s', args.serial]
    def adb(*cmd, capture=False):
        return subprocess.run(prefix + list(cmd), check=True, text=True, capture_output=capture).stdout
    def shell(cmd):
        return adb('shell', cmd, capture=True).strip()
    def push(src, dst):
        adb('push', str(src), dst)
    if shell('id -u') != '0':
        raise RuntimeError('root ADB required')
    if shell('systemctl is-active desktop-ui || true') == 'active':
        raise RuntimeError('stop desktop-ui before installing; back up your existing files first')
    if shell(f'test -f {SC}/lvgl-ui && echo yes || true') != 'yes':
        raise RuntimeError('install the existing LVGL deployment first')
    adb('shell', f'mkdir -p {SC}/bin')
    if args.rust:
        base = ROOT / 'experimental' / 'slint-desktop' / 'payload'
        for name in ('storycam-ui', 'qs-daemon', 'bt.sh', 'wifi-saved.sh'):
            push(base / name, f'{SC}/{name}')
        push(base / 'qs.service', '/etc/systemd/system/qs.service')
        # These are the upstream launcher and exit scripts with opt-in Rust support.
        push(ROOT / 'deploy' / 'desktop-ui-run.sh', f'{SC}/bin/desktop-ui-run.sh')
        push(ROOT / 'device' / 'kiosk-exit.sh', f'{SC}/kiosk-exit.sh')
        adb('shell', f'chmod 755 {SC}/storycam-ui {SC}/qs-daemon {SC}/bt.sh {SC}/wifi-saved.sh {SC}/bin/desktop-ui-run.sh {SC}/kiosk-exit.sh; chmod 644 /etc/systemd/system/qs.service; systemctl daemon-reload')
        print('Rust installed, not selected. Set ui-kernel.cfg to slint explicitly; see docs/experimental-rust.md.')
    if args.browser:
        base = ROOT / 'experimental' / 'browser'
        for name in ('browser-session.sh', 'osk-session.sh', 'browser-test-page.html', 'osk', 'wayland-seat-proxy'):
            push(base / 'sc' / name, f'{SC}/{name}')
        for name in ('chrome-libs', 'chrome-libs-full'):
            adb('shell', f'mkdir -p {SC}/{name}')
            push(str(base / 'sc' / name) + '/.', f'{SC}/{name}/')
        for name in ('storycam-browser.sh', 'storycam-osk.sh'):
            push(base / 'data' / name, f'/data/{name}')
        adb('shell', f'chmod 755 {SC}/browser-session.sh {SC}/osk-session.sh {SC}/osk {SC}/wayland-seat-proxy /data/storycam-browser.sh /data/storycam-osk.sh')
        print('Browser integration installed. Supply Chrome separately at $SC/chrome/chrome.')


if __name__ == '__main__':
    main()
