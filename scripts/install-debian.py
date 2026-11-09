#!/usr/bin/env python3
"""Opt-in Debian install. Requires an ARM64 Debian desktop rootfs built on a PC.
Existing debian.img/deb.img are deliberately not discovered or touched.
"""
import argparse
import hashlib
from pathlib import Path
import shlex
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parent.parent
SC = '/mnt/media_rw/emulated/StoryCam'
SD = '/mnt/media_rw/sd/StoryCam'


def find_rootfs(directory):
    paths = set()
    for folder in (directory, directory / 'dist', directory / 'rootfs'):
        for pattern in ('*debian*arm64*.tar.*', '*debian*rootfs*.tar.*'):
            paths.update(p for p in folder.glob(pattern) if p.is_file() and not p.name.endswith('.sha256'))
    return sorted(paths)


def choose_rootfs(directory):
    paths = find_rootfs(directory)
    if not paths:
        raise RuntimeError('No Debian ARM64 rootfs found in installation directory/dist/rootfs; use --rootfs or build-rootfs.sh')
    if len(paths) == 1:
        return paths[0]
    for i, path in enumerate(paths, 1):
        print(f'{i}. {path}')
    return paths[int(input('Rootfs number [1]: ').strip() or '1') - 1]


def validate_rootfs(path):
    required = {'usr/bin/weston', 'usr/bin/Xwayland', 'usr/bin/chromium', 'usr/bin/python3'}
    seen = set()
    with tarfile.open(path, 'r|*') as archive:
        for member in archive:
            name = member.name.removeprefix('./').rstrip('/')
            if name.startswith('/') or '..' in name.split('/'):
                raise RuntimeError('Unsafe archive member path')
            if name in required:
                seen.add(name)
    if seen != required:
        raise RuntimeError(f'Rootfs lacks desktop packages: {sorted(required - seen)}; build on PC first')


def sha256(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(8 * 1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--adb', default='adb')
    p.add_argument('--serial', required=True)
    p.add_argument('--rootfs', type=Path)
    p.add_argument('--directory', type=Path, default=ROOT, help='installation directory to search')
    p.add_argument('--storage', choices=['sd', 'internal'])
    p.add_argument('--yes', action='store_true', help='opt in without prompts; default storage SD')
    args = p.parse_args()
    if not args.yes and input('Install experimental Debian subsystem (16 GiB image)? [y/N]: ').strip().lower() != 'y':
        print('Skipped.'); return
    storage = args.storage
    if storage is None:
        storage = 'sd' if args.yes else ('internal' if input('Storage: SD card [default] / internal (type internal): ').strip() == 'internal' else 'sd')
    rootfs = (args.rootfs or choose_rootfs(args.directory)).resolve()
    if not rootfs.is_file():
        p.error(f'Rootfs not found: {rootfs}')
    validate_rootfs(rootfs)
    if not (ROOT / 'dist/qs-daemon').is_file():
        p.error('build dist/qs-daemon first (Debian QS integration is required)')
    prefix = [args.adb, '-s', args.serial]

    def shell(command, timeout=20):
        result = subprocess.run(prefix + ['shell', '-x', f'({command}); r=$?; echo __DEBIAN_RC__$r'], capture_output=True, text=True, timeout=timeout)
        body, marker, status = result.stdout.rpartition('__DEBIAN_RC__')
        if not marker or status.strip() != '0':
            raise RuntimeError(f'Device command failed: {command}\n{result.stdout}\n{result.stderr}')
        return body.strip()

    def push(src, dest, timeout=30):
        subprocess.run(prefix + ['push', str(src), dest], check=True, timeout=timeout)

    if shell('id -u') != '0':
        raise RuntimeError('Root ADB required')
    media = '/mnt/media_rw/sd' if storage == 'sd' else '/mnt/media_rw/emulated'
    folder = SD if storage == 'sd' else SC
    shell(f'grep -q " {media} " /proc/mounts && test -x {SC}/secondary-ui')
    # No installation over an existing NEW image either. Never guess which disk
    # to reuse; deliberately ignore ALL legacy images.
    shell(f'test ! -e {SC}/storycam-debian-v1.img && test ! -e {SD}/storycam-debian-v1.img')
    shell(f'mkdir -p {folder}; test $(df -Pk {media} | tail -1 | awk \'{{print $4}}\') -gt 18500000')
    # Preserve the previous QS binary/unit before installing the integrated one.
    backup = f'{SC}/debian-installer-backup'
    shell(f'mkdir -p {backup}; if [ -f {SC}/qs-daemon ] && [ ! -f {backup}/qs-daemon ]; then cp {SC}/qs-daemon {backup}/qs-daemon; fi')
    qs_on = shell('systemctl is-active qs || true') == 'active'
    shell('systemctl stop qs || true')
    push(ROOT / 'dist/qs-daemon', f'{SC}/qs-daemon')
    push(ROOT / 'experimental/slint-desktop/payload/qs.service', '/etc/systemd/system/qs.service')
    shell(f'chmod 755 {SC}/qs-daemon; touch {SC}/qs-enabled; systemctl daemon-reload')
    if qs_on:
        shell('systemctl start qs')
    for name in ('debian-image.sh', 'debian-session.sh', 'debian-control.sh'):
        push(ROOT / 'device' / name, f'{SC}/{name}')
    push(ROOT / 'experimental/debian/input-bridge.py', f'{SC}/debian-input.py')
    push(ROOT / 'experimental/debian/touchpad.py', f'{SC}/debian-touchpad.py')
    push(ROOT / 'experimental/debian/touchpad-panel.py', f'{SC}/debian-touchpad-panel.py')
    push(ROOT / 'experimental/debian/display-panel.py', f'{SC}/debian-display-panel.py')
    push(ROOT / 'experimental/debian/bluetooth-panel.py', f'{SC}/debian-bluetooth-panel.py')
    push(ROOT / 'device/bluetooth-bsa.py', f'{SC}/bluetooth-bsa.py')
    push(ROOT / 'device/bt-ui.sh', f'{SC}/bt-ui.sh')
    if (ROOT / 'dist/storycam-bsa-probe.so').is_file():
        push(ROOT / 'dist/storycam-bsa-probe.so', f'{SC}/storycam-bsa-probe.so')
    push(ROOT / 'experimental/debian/performance.py', f'{SC}/debian-performance.py')
    push(ROOT / 'experimental/debian/network-broker.py', f'{SC}/debian-network-broker.py')
    push(ROOT / 'experimental/debian/network-panel.py', f'{SC}/debian-network-panel.py')
    push(ROOT / 'experimental/debian/storycam-debian.service', '/etc/systemd/system/storycam-debian.service')
    shell(f'chmod 755 {SC}/debian-*.sh; systemctl daemon-reload')
    archive = f'{folder}/storycam-debian-install.tar.gz'
    print('Transferring PC-built rootfs (no package downloads on camera)...')
    push(rootfs, archive, timeout=300)
    remote = shell(f'sha256sum {archive}', timeout=30).split()[0]
    if remote != sha256(rootfs):
        raise RuntimeError('Rootfs transfer checksum mismatch; archive retained for inspection')
    print('Creating NEW 16 GiB ext4 image; this is the long-running step...')
    print(shell(f'sh {SC}/debian-image.sh create {storage} {archive}', timeout=1200))
    shell(f'rm {archive}; touch {SC}/debian-enabled')
    print('Installed. Debian is not started automatically. Both desktops expose Subsystem → Debian.')
    print(shell(f'sh {SC}/debian-control.sh status'))


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, subprocess.SubprocessError, ValueError, IndexError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        sys.exit(1)
