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
    p.add_argument('--rust', action='store_true', help='install experimental Rust desktop (does not select it)')
    p.add_argument('--qs', action='store_true', help='install and enable QS for desktop sessions')
    p.add_argument('--browser', action='store_true', help='install browser/OSK integration')
    p.add_argument('--chrome', type=Path, help='local Chrome directory (used if device has no Chrome)')
    p.add_argument('--debian', action='store_true', help='opt in to the new Debian subsystem (16 GiB)')
    p.add_argument('--rootfs', type=Path, help='PC-built Debian ARM64 desktop rootfs archive')
    p.add_argument('--storage', choices=['sd', 'internal'], help='Debian storage; default SD')
    p.add_argument('--yes', action='store_true', help='noninteractive; only selected components are installed')
    args = p.parse_args()
    if not args.yes and not args.debian:
        args.debian = input('Install experimental Debian subsystem? [y/N]: ').strip().lower() == 'y'
    if not (args.rust or args.qs or args.browser or args.debian):
        p.error('specify --rust, --qs, --browser and/or --debian')
    chrome = args.chrome or ROOT.parent / 'Action-Desktop' / 'payload' / 'chrome'
    for name, enabled in (('storycam-ui', args.rust), ('qs-daemon', args.qs)):
        if enabled and not (ROOT / 'dist' / name).is_file():
            p.error(f'build dist/{name} first')
    prefix = [args.adb, '-s', args.serial]
    def adb(*cmd, capture=False):
        # Some camera adbd builds sporadically return 255 after producing output.
        # Our shell commands here are all idempotent, so retry transport failures.
        for attempt in range(5):
            r = subprocess.run(prefix + list(cmd), text=True, capture_output=capture)
            if r.returncode == 0:
                return r.stdout
            if r.returncode != 255 or attempt == 4:
                r.check_returncode()
    def shell(cmd):
        # -x avoids broken shell-v2 exit status on some camera adbd versions.
        out = adb('shell', '-x', f'({cmd}); rc=$?; echo __STORYCAM_RC__$rc', capture=True)
        before, marker, status = out.rpartition('__STORYCAM_RC__')
        if not marker or status.strip() != '0':
            raise RuntimeError(f'device command failed: {cmd}: {out}')
        return before.strip()
    def push(src, dst):
        adb('push', str(src), dst)
    if shell('id -u') != '0':
        raise RuntimeError('root ADB required')
    if (args.rust or args.qs or args.browser) and shell('systemctl is-active desktop-ui || true') == 'active':
        raise RuntimeError('stop desktop-ui before installing; back up your existing files first')
    if shell(f'test -f {SC}/lvgl-ui && echo yes || true') != 'yes':
        raise RuntimeError('install the existing LVGL deployment first')
    if args.browser and shell(f'test -x {SC}/chrome/chrome && echo yes || true') != 'yes' and not (chrome / 'chrome').is_file():
        raise RuntimeError(f'Chrome missing on device and locally: {chrome}; use --chrome')
    shell(f'mkdir -p {SC}/bin')
    if args.rust or args.qs:
        base = ROOT / 'experimental' / 'slint-desktop' / 'payload'
        if args.rust:
            push(ROOT / 'dist' / 'storycam-ui', f'{SC}/storycam-ui')
            for name in ('bt.sh', 'wifi-saved.sh'):
                push(base / name, f'{SC}/{name}')
            shell(f'chmod 755 {SC}/storycam-ui {SC}/bt.sh {SC}/wifi-saved.sh')
        if args.qs:
            push(ROOT / 'dist' / 'qs-daemon', f'{SC}/qs-daemon')
            push(base / 'qs.service', '/etc/systemd/system/qs.service')
            shell(f'chmod 755 {SC}/qs-daemon && chmod 644 /etc/systemd/system/qs.service && touch {SC}/qs-enabled && systemctl daemon-reload')
        push(ROOT / 'deploy' / 'desktop-ui-run.sh', f'{SC}/bin/desktop-ui-run.sh')
        push(ROOT / 'device' / 'kiosk-exit.sh', f'{SC}/kiosk-exit.sh')
        shell(f'chmod 755 {SC}/bin/desktop-ui-run.sh {SC}/kiosk-exit.sh')
        print('Optional components installed; desktop selection is unchanged.')
    if args.debian:
        import sys
        cmd = [sys.executable, str(ROOT / 'scripts' / 'install-debian.py'), '--adb', args.adb, '--serial', args.serial, '--yes']
        if args.rootfs:
            cmd += ['--rootfs', str(args.rootfs)]
        storage = args.storage
        if storage is None and not args.yes:
            storage = 'internal' if input('Debian storage: SD [default] / internal: ').strip() == 'internal' else 'sd'
        cmd += ['--storage', storage or 'sd']
        subprocess.run(cmd, check=True)
    if args.browser:
        base = ROOT / 'experimental' / 'browser'
        for name in ('browser-session.sh', 'osk-session.sh', 'browser-test-page.html', 'osk', 'wayland-seat-proxy'):
            push(base / 'sc' / name, f'{SC}/{name}')
        for name in ('chrome-libs', 'chrome-libs-full'):
            shell(f'mkdir -p {SC}/{name}')
            push(str(base / 'sc' / name) + '/.', f'{SC}/{name}/')
        for name in ('storycam-browser.sh', 'storycam-osk.sh'):
            push(base / 'data' / name, f'/data/{name}')
        shell(f'chmod 755 {SC}/browser-session.sh {SC}/osk-session.sh {SC}/osk {SC}/wayland-seat-proxy /data/storycam-browser.sh /data/storycam-osk.sh')
        if shell(f'test -x {SC}/chrome/chrome && echo yes || true') != 'yes':
            shell(f'mkdir -p {SC}/chrome')
            push(str(chrome) + '/.', f'{SC}/chrome/')
            shell(f'chmod 755 {SC}/chrome/chrome')
        print('Browser integration installed; existing Chrome profile is preserved.')


if __name__ == '__main__':
    main()
