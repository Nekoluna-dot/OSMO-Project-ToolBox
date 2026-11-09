#!/usr/bin/env python3
"""Install the opt-in copy service/UI with a device-local file backup.
Does not flash, mount images, select a UI kernel or edit Weston configuration.
"""
import argparse
import hashlib
import tempfile
from pathlib import Path
import shlex
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
SC = '/mnt/media_rw/emulated/StoryCam'


def deployment_bytes(path):
    """ADB push bypasses Git EOL normalization; never ship a CRLF shebang."""
    data = path.read_bytes()
    return data.replace(b'\r\n', b'\n') if path.suffix in ('.py', '.sh', '.service') else data


def enable_command(enabled):
    return f'{"touch" if enabled else "rm -f"} {SC}/external-display-enabled'


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--adb', default='adb')
    p.add_argument('--serial', required=True)
    p.add_argument('--lvgl', action='store_true')
    p.add_argument('--rust', action='store_true')
    p.add_argument('--enable-experimental', action='store_true',
                   help='UNSAFE: opt in to unfinished mirror experiments; disabled by default')
    p.add_argument('--start-desktop', action='store_true', help='explicitly switch from stock UI using existing kiosk launcher')
    args = p.parse_args()
    files = [(ROOT / 'dist/storycam-mirror', f'{SC}/storycam-mirror'),
             (ROOT / 'device/external-display.py', f'{SC}/external-display.py'),
             (ROOT / 'deploy/storycam-display.service', '/etc/systemd/system/storycam-display.service'),
             (ROOT / 'deploy/desktop-ui-run.sh', f'{SC}/bin/desktop-ui-run.sh'),
             (ROOT / 'device/kiosk-exit.sh', f'{SC}/kiosk-exit.sh'),
             (ROOT / 'device/debian-session.sh', f'{SC}/debian-session.sh'),
             (ROOT / 'experimental/debian/display-panel.py', f'{SC}/debian-display-panel.py')]
    if args.lvgl:
        files.append((ROOT / 'dist/lvgl-ui', f'{SC}/lvgl-ui'))
    if args.rust:
        files.append((ROOT / 'dist/storycam-ui', f'{SC}/storycam-ui'))
    for src, _ in files:
        if not src.is_file():
            p.error(f'build/missing file: {src}')
    prefix = [args.adb, '-s', args.serial]

    def adb(*cmd, timeout=15):
        return subprocess.run(prefix + list(cmd), capture_output=True, text=True, timeout=timeout, check=True).stdout

    def shell(command, timeout=15):
        output = adb('shell', '-x', f'({command}); rc=$?; echo __DISPLAY_RC__$rc', timeout=timeout)
        before, marker, code = output.rpartition('__DISPLAY_RC__')
        if not marker or code.strip() != '0':
            raise RuntimeError(f'device command failed: {command}\n{output}')
        return before.strip()

    if shell('id -u') != '0':
        p.error('root ADB required')
    if shell('systemctl is-active desktop-ui.service || true') == 'active':
        p.error('stop desktop-ui first; refusing to overwrite a running UI')
    if shell('systemctl is-active storycam-debian.service || true') == 'active':
        p.error('exit Debian before updating its session script')
    shell(f'test -f {SC}/lvgl-ui && test -f {SC}/kiosk-enter.sh')
    # A future firmware must be re-evaluated, not silently run a private ABI.
    hashes = shell('sha256sum /usr/lib/libweston-10/sdm-backend.so /usr/lib/libweston-desktop-10.so.0.0.2')
    required = ('207c706c8051e15f8155f6d5ac4395b6389daaa81280008f8078211de5088b40',
                'ae99f13adf8b65f008503da7972dd021752881ea6cb91184b603777d345cd9ba')
    if not all(h in hashes for h in required):
        p.error('display library hashes differ; inspect firmware before installing')
    backup = f'/mnt/media_rw/emulated/storycam-display-backup-{time.strftime("%Y%m%d-%H%M%S")}'
    shell(f'mkdir -p {backup} {SC}/bin; cp /etc/xdg/weston/weston.ini {backup}/weston.ini.reference')
    for _, dst in files:
        name = dst.removeprefix('/').replace('/', '__')
        shell(f'if [ -f {shlex.quote(dst)} ]; then cp -p {shlex.quote(dst)} {backup}/{name}; fi')
    shell('systemctl stop storycam-display.service 2>/dev/null || true')
    shell(enable_command(False))
    with tempfile.TemporaryDirectory(prefix='storycam-display-install-') as staging:
        for index, (src, dst) in enumerate(files):
            data = deployment_bytes(src)
            staged = Path(staging) / str(index)
            staged.write_bytes(data)
            print(adb('push', str(staged), dst), end='')
            actual = shell(f'sha256sum {shlex.quote(dst)}').split()[0]
            if actual != hashlib.sha256(data).hexdigest():
                raise RuntimeError(f'deployment hash mismatch: {dst}; service remains disabled')
            shell(f'chmod {"644" if dst.endswith(".service") else "755"} {shlex.quote(dst)}')
    shell(f'{enable_command(args.enable_experimental)}; systemctl daemon-reload')
    print(f'Backup: {backup}')
    print('Installed. Weston configuration and UI selection are unchanged.')
    print('WARNING: mirror is unfinished. ' + ('Experimental service opted in.' if args.enable_experimental else 'Service disabled.'))
    if args.start_desktop:
        shell('systemctl reset-failed desktop-ui.service; systemctl start --no-block desktop-ui.service')
        print('Desktop start requested; verify physical screen before connecting the monitor.')


if __name__ == '__main__':
    main()
