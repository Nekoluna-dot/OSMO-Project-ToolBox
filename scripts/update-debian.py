#!/usr/bin/env python3
"""Update installed Debian integration/UI without replacing or transferring rootfs."""
import argparse
from datetime import datetime
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parent.parent
SC = '/mnt/media_rw/emulated/StoryCam'
FILES = {
    **{f'device/{name}': name for name in ('debian-control.sh', 'debian-image.sh', 'debian-session.sh', 'debian-update-packages.sh')},
    'experimental/debian/input-bridge.py': 'debian-input.py',
    'experimental/debian/touchpad.py': 'debian-touchpad.py',
    'experimental/debian/performance.py': 'debian-performance.py',
    'experimental/debian/network-broker.py': 'debian-network-broker.py',
    'experimental/debian/network-panel.py': 'debian-network-panel.py',
    'experimental/debian/display-panel.py': 'debian-display-panel.py',
    'experimental/debian/touchpad-panel.py': 'debian-touchpad-panel.py',
    **{f'dist/{name}': name for name in ('qs-daemon', 'storycam-ui', 'lvgl-ui', 'secondary-ui')},
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--adb', default='adb')
    parser.add_argument('--packages', type=Path, help='optional offline .deb directory (dependencies included)')
    args = parser.parse_args()
    prefix = [args.adb, '-s', args.serial]
    def shell(cmd, timeout=30):
        r = subprocess.run(prefix + ['shell', '-x', f'({cmd}); rc=$?; echo __UPDATE_RC__$rc'], text=True, capture_output=True, timeout=timeout)
        out, marker, status = r.stdout.rpartition('__UPDATE_RC__')
        if not marker or status.strip() != '0':
            raise RuntimeError(out + r.stderr)
        return out.strip()
    def push(src, dest):
        subprocess.run(prefix + ['push', str(src), dest], check=True, timeout=120)
    for src in FILES:
        if not (ROOT / src).is_file():
            raise RuntimeError(f'Build/prepare {src} first')
    shell(f'test -f {SC}/debian-enabled; test $(id -u) = 0')
    shell('systemctl stop storycam-debian; systemctl stop desktop-ui secondary-ui qs', timeout=60)
    backup = f'{SC}/update-backup-{datetime.now():%Y%m%d-%H%M%S}'
    shell(f'mkdir -p {backup}; rm -f /tmp/storycam-screen-locked /run/storycam-debian/control/screen-locked')
    for src, name in FILES.items():
        shell(f'if [ -f {SC}/{name} ]; then cp {SC}/{name} {backup}/{name}; fi')
        push(ROOT / src, f'{SC}/{name}.update')
        shell(f'chmod 755 {SC}/{name}.update && mv {SC}/{name}.update {SC}/{name}')
    if args.packages:
        folder = f'{SC}/debian-update-packages'
        shell(f'mkdir -p {folder}')
        for package in sorted(args.packages.glob('*.deb')):
            # File names are controlled by Debian/GitHub, never command arguments.
            push(package, f'{folder}/{package.name}')
        print(shell(f'unshare -m sh {SC}/debian-update-packages.sh {folder}', timeout=300))
    shell('systemctl start desktop-ui', timeout=30)
    print('Updated scripts and both desktops. Backup:', backup)
    print(shell(f'sh {SC}/debian-control.sh status'))


if __name__ == '__main__':
    main()
