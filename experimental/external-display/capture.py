#!/usr/bin/env python3
"""Bounded, read-only stock-display capture; writes ONLY under --output.

No service/property/config changes, DRM modesets, DCS, input grabs, screenshots,
or Wayland protocol injection. Run manually on device BEFORE switching cables.
Captured runtime files are private/local evidence, not repository assets.
"""
import argparse
import datetime as dt
import glob
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import time

SYS = Path('/sys')
UDEV_DATA = Path('/run/udev/data')
STOP = False


def read_bytes(path, limit=65536):
    # sysfs binary attributes (including EDID) can have st_size == 0.
    try:
        with Path(path).open('rb') as stream:
            return stream.read(limit)
    except OSError:
        return b''


def read_text(path, limit=65536):
    return read_bytes(path, limit).decode('utf-8', 'replace').strip()


def timestamp():
    return dt.datetime.now(dt.timezone.utc).isoformat()


def process_name(path):
    # Linux comm truncates at 15 characters: dji_gui_on_disp0/1 both lose
    # their distinguishing last digit. Resolve exe without reading argv.
    try:
        return Path(os.readlink(path / 'exe')).name
    except OSError:
        return read_text(path / 'comm')


def topology():
    connectors = {}
    for p in sorted((SYS / 'class/drm').glob('card*-*')):
        if not (p / 'status').exists():
            continue
        edid = read_bytes(p / 'edid', 4096)
        connectors[p.name] = {
            'path': os.path.realpath(p),
            'status': read_text(p / 'status'),
            'enabled': read_text(p / 'enabled'),
            'modes': read_text(p / 'modes'),
            'edid_bytes': len(edid),
            'edid_sha256': hashlib.sha256(edid).hexdigest() if edid else None,
            'edid_hex': edid.hex(),
        }
    inputs = {}
    for p in sorted((SYS / 'class/input').glob('event*')):
        dev = p / 'device'
        values = {}
        for pattern in ('name', 'phys', 'uniq', 'properties', 'uevent', 'id/*', 'capabilities/*'):
            for f in sorted(dev.glob(pattern)):
                if f.is_file():
                    values[f.relative_to(dev).as_posix()] = read_text(f)
        number = read_text(p / 'dev')
        udev = {}
        if number and all(c in '0123456789:' for c in number):
            for line in read_text(UDEV_DATA / ('c' + number)).splitlines():
                if not line.startswith('E:'):
                    continue
                key, sep, value = line[2:].partition('=')
                if sep and (key.startswith(('ID_INPUT', 'LIBINPUT_', 'WL_OUTPUT')) or key in
                            ('ID_BUS', 'ID_VENDOR_ID', 'ID_MODEL_ID', 'ID_PATH', 'ID_USB_INTERFACE_NUM')):
                    udev[key] = value
        inputs[p.name] = {'path': os.path.realpath(p), 'attributes': values, 'udev': udev}
    typec = {}
    for name in ('data_role', 'power_role', 'usb_role', 'orientation', 'active', 'svid', 'mode'):
        for p in sorted((SYS / 'class/typec').glob(f'*/{name}')):
            typec[str(p)] = read_text(p)
    usb = {}
    for p in sorted((SYS / 'bus/usb/devices').glob('*')):
        if (p / 'idVendor').exists():
            usb[p.name] = {k: read_text(p / k) for k in
                           ('idVendor', 'idProduct', 'manufacturer', 'product', 'bDeviceClass', 'speed')}
    return {'connectors': connectors, 'inputs': inputs, 'typec': typec, 'usb': usb}


class Capture:
    def __init__(self, output, deadline, max_bytes):
        self.output = output
        self.deadline = deadline
        self.max_bytes = max_bytes
        self.bytes = 0

    def save(self, name, data):
        if not isinstance(data, bytes):
            data = data.encode('utf-8')
        if self.bytes + len(data) > self.max_bytes:
            raise RuntimeError('Capture byte budget reached')
        target = self.output / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        self.bytes += len(data)

    def json(self, name, value):
        self.save(name, json.dumps(value, ensure_ascii=True, indent=2) + '\n')

    def command(self, name, argv, timeout=3, env=None):
        remaining = self.deadline - time.monotonic()
        if STOP or remaining <= 0:
            return
        started = timestamp()
        try:
            proc = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=min(timeout, remaining), env=env, check=False)
            output, status = proc.stdout, proc.returncode
        except subprocess.TimeoutExpired as exc:
            output, status = exc.stdout or b'', 'timeout'
        except OSError as exc:
            output, status = str(exc).encode(), 'unavailable'
        # weston-debug subscriptions normally run until timeout; not an error
        # proving that a connector or compositor has failed.
        limit = 1024 * 1024
        self.save(name, (f'started={started}\nstatus={status}\n'
                         f'output_bytes={len(output)}\ntruncated={len(output) > limit}\n').encode()
                  + output[:limit])

    def processes(self, prefix):
        selected = []
        for p in Path('/proc').glob('[0-9]*'):
            name = process_name(p)
            if name not in ('weston', 'dji_gui_on_disp0', 'dji_gui_on_disp1', 'dji_gui_on_disp', 'dji_camera3',
                            'lvgl-ui', 'storycam-ui', 'secondary-ui'):
                continue
            selected.append({'pid': int(p.name), 'executable': name, 'comm': read_text(p / 'comm')})
            maps = read_text(p / 'maps', 2 * 1024 * 1024)
            self.save(f'{prefix}/proc-{p.name}-display-maps.txt', '\n'.join(
                line for line in maps.splitlines() if any(s in line.lower() for s in
                ('weston', 'libwfix', 'sdm', 'sdedrm', 'wayland', 'libew', 'libqcom_adapter', 'gst'))))
            # Explicit allowlist: never dump arbitrary environment/arguments.
            allow = {'WAYLAND_DISPLAY', 'XDG_RUNTIME_DIR', 'DISPLAY_DEVICE', 'LD_PRELOAD', 'LD_LIBRARY_PATH'}
            env = {}
            for item in read_bytes(p / 'environ').split(b'\0'):
                key, sep, value = item.partition(b'=')
                key = key.decode('ascii', 'replace')
                if sep and key in allow:
                    env[key] = value.decode('utf-8', 'replace')
            self.json(f'{prefix}/proc-{p.name}-display-env.json', env)
        self.json(f'{prefix}/processes.json', selected)

    def snapshot(self, index, state, reason):
        prefix = f'{index:03d}'
        self.json(f'{prefix}/topology.json', {'utc': timestamp(), 'monotonic': time.monotonic(),
                                             'reason': reason, **state})
        self.save(f'{prefix}/proc-input-devices.txt', read_bytes('/proc/bus/input/devices'))
        self.processes(prefix)
        env = dict(os.environ, XDG_RUNTIME_DIR='/run/user/root', WAYLAND_DISPLAY='wayland-1')
        self.command(f'{prefix}/scene-graph.txt', ['weston-debug', 'scene-graph'], 2, env)
        self.command(f'{prefix}/services.txt', ['systemctl', 'show', '--no-pager',
                     '-p', 'Id,ActiveState,SubState,MainPID,ExecMainStatus',
                     'init_display.service', 'gui.service', 'sub_gui.service',
                     'dji_camera3.service', 'desktop-ui.service', 'secondary-ui.service'])
        for log in ('/tmp/logcat.weston.log', '/tmp/weston.out', '/tmp/wfix.log'):
            # Keep the most recent bounded tail, not every historical line.
            try:
                with open(log, 'rb') as f:
                    f.seek(0, 2)
                    f.seek(max(0, f.tell() - 262144))
                    self.save(f'{prefix}/{Path(log).name}', f.read(262144))
            except OSError:
                pass
        # Do not collect all kernel logs: unrelated BSA/vendor logs can be private.
        for pattern in ('/sys/kernel/debug/dri/*/state', '/sys/kernel/debug/dri/*/summary'):
            for path in glob.glob(pattern):
                rel = path.removeprefix('/sys/kernel/debug/dri/').replace('/', '-')
                self.save(f'{prefix}/drm-{rel}.txt', read_bytes(path, 262144))


def stop(_sig, _frame):
    global STOP
    STOP = True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='New directory; existing paths refused')
    parser.add_argument('--seconds', type=int, default=300, choices=range(10, 901), metavar='10..900')
    parser.add_argument('--interval', type=float, default=2.0)
    parser.add_argument('--max-snapshots', type=int, default=48)
    args = parser.parse_args()
    if not 0.5 <= args.interval <= 30 or not 1 <= args.max_snapshots <= 64:
        parser.error('interval must be 0.5..30; max-snapshots must be 1..64')
    args.output.mkdir(parents=True, exist_ok=False)
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    start = time.monotonic()
    capture = Capture(args.output, start + args.seconds, 32 * 1024 * 1024)
    capture.json('capture.json', {'started_utc': timestamp(), 'duration_limit': args.seconds,
                                'max_snapshots': args.max_snapshots, 'kernel': os.uname().release,
                                'readonly': True})
    for path in ('/etc/xdg/weston/weston.ini', '/etc/initscripts/init_qti_display',
                 '/etc/systemd/system/gui.service', '/etc/systemd/system/sub_gui.service'):
        capture.save('baseline/' + path.lstrip('/'), read_bytes(path))
    hashes = {}
    for path in ('/usr/lib/libweston-10/sdm-backend.so', '/usr/lib/weston/libexec_weston.so.0.0.0',
                 '/usr/lib/libweston-desktop-10.so.0.0.2', '/usr/lib/libewbsp_gfx_sender.so',
                 '/usr/lib/libgst_frwk_base.so', '/usr/lib/gstreamer-1.0/libgstwaylandsink.so'):
        try:
            h = hashlib.sha256()
            with open(path, 'rb') as f:
                for block in iter(lambda: f.read(65536), b''):
                    h.update(block)
            hashes[path] = h.hexdigest()
        except OSError as exc:
            hashes[path] = {'error': str(exc)}
    capture.json('baseline/hashes.json', hashes)
    for prop in ('vendor.display.max_secondary_fetch_layers', 'vendor.display.disable_system_load_check'):
        capture.command('baseline/' + prop + '.txt', ['getprop', prop], 1)
    previous = None
    last_snapshot = 0
    count = 0
    result = 'duration-limit'
    try:
        while not STOP and time.monotonic() < capture.deadline and count < args.max_snapshots:
            state = topology()
            changed = state != previous
            if changed or time.monotonic() - last_snapshot >= 30:
                capture.snapshot(count, state, 'topology-change' if changed else 'heartbeat')
                previous = state
                last_snapshot = time.monotonic()
                count += 1
            time.sleep(max(0, min(args.interval, capture.deadline - time.monotonic())))
        if STOP:
            result = 'signal'
        elif count >= args.max_snapshots:
            result = 'snapshot-limit'
    except RuntimeError as exc:
        result = str(exc)
    # Small final status even if the evidence budget was exhausted.
    (args.output / 'finished.json').write_text(json.dumps({'utc': timestamp(), 'result': result,
        'snapshots': count, 'bytes': capture.bytes, 'elapsed': time.monotonic() - start}, indent=2)+'\n',
        encoding='utf-8')
    print(args.output)


if __name__ == '__main__':
    main()
