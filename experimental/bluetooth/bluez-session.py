#!/usr/bin/env python3
"""Local, reversible BlueZ/BlueALSA session for firmware already running BSA.

This is a research harness, not a daemon or installer. It stops the vendor BSA
stack only while `start` is active; `stop` restores the saved vendor processes.
No firmware, GPIO, boot, or partition writes are performed.
"""
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import time

SC = Path('/mnt/media_rw/emulated/StoryCam')
R = SC / 'bluez-runtime/runtime'
D = Path('/run/storycam-bluez-test')
STATE = D / 'state.json'
SOCKET = '/data/misc/bluetooth/bt-daemon-socket'
BIN = R / 'bin'
LIB = R / 'lib'


def env(extra=None):
    value = dict(os.environ)
    value.update({
        'LD_LIBRARY_PATH': str(LIB),
        'DBUS_SYSTEM_BUS_ADDRESS': f'unix:path={D}/bus',
        'HOME': '/tmp',
    })
    value.update(extra or {})
    return value


def processes(name):
    out = []
    for p in Path('/proc').glob('[0-9]*/comm'):
        try:
            if p.read_text().strip() == name:
                out.append({'pid': int(p.parent.name),
                            'start': (p.parent / 'stat').read_text().rsplit(')', 1)[1].split()[19],
                            'argv': (p.parent / 'cmdline').read_bytes().rstrip(b'\0').decode().split('\0')})
        except OSError:
            pass
    return out


def same(p):
    try:
        return Path('/proc', str(p['pid']), 'stat').read_text().rsplit(')', 1)[1].split()[19] == p['start']
    except OSError:
        return False


def ready():
    try:
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(.2)
            sock.connect(SOCKET)
        return True
    except OSError:
        return False


def write_private_bus():
    D.mkdir(mode=0o700, exist_ok=True)
    config = D / 'bus.conf'
    config.write_text('''<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:path=/run/storycam-bluez-test/bus</listen>
<policy context="default"><allow send_destination="*"/><allow own="*"/><allow user="*"/></policy>
</busconfig>\n''', encoding='utf-8')
    r = subprocess.run(['dbus-daemon', '--config-file=' + str(config), '--fork', '--print-address=1'],
                       capture_output=True, text=True, timeout=5)
    if r.returncode:
        raise RuntimeError('private D-Bus failed: ' + r.stderr[-500:])
    return int(r.stdout.strip().splitlines()[-1]) if r.stdout.strip().isdigit() else 0


def wait_hci(timeout=15):
    for _ in range(timeout * 10):
        if Path('/sys/class/bluetooth/hci0').exists():
            return True
        time.sleep(.1)
    return False


def start():
    D.mkdir(mode=0o700, exist_ok=True)
    if STATE.exists():
        raise SystemExit('A session is already recorded; run stop first')
    servers = processes('bsa_server')
    if len(servers) != 1 or not ready():
        raise SystemExit('Need one ready vendor BSA server')
    paused = sum((processes(n) for n in ('dji_network', 'dji_wireless_mic', 'bt_bsa_app', 'dji_bluetooth_service')), [])
    state = {'server': servers[0], 'paused': paused, 'children': []}
    STATE.write_text(json.dumps(state), encoding='utf-8')
    STATE.chmod(0o600)
    try:
        for p in paused:
            if same(p):
                os.kill(p['pid'], signal.SIGSTOP)
        os.kill(servers[0]['pid'], signal.SIGTERM)
        for _ in range(30):
            if not same(servers[0]):
                break
            time.sleep(.1)
        if same(servers[0]):
            raise RuntimeError('vendor BSA did not exit')
        Path('/var/lib/bluetooth').mkdir(parents=True, exist_ok=True)
        hci_log = (D / 'hci.log').open('w')
        hci = subprocess.Popen(['/run/bt-hci-attach', '--probe-existing-firmware', '--hold', '600'],
                               env=env(), stdout=hci_log, stderr=subprocess.STDOUT, start_new_session=True)
        state['children'].append({'pid': hci.pid, 'name': 'bt-hci-attach'})
        STATE.write_text(json.dumps(state), encoding='utf-8')
        if not wait_hci():
            raise RuntimeError('hci0 did not appear')
        dbus_daemon = write_private_bus()
        if dbus_daemon:
            state['children'].append({'pid': dbus_daemon, 'name': 'dbus-daemon'})
        config = R / 'etc/main.conf'
        if not config.exists():
            config = R / 'etc/bluetooth.conf'
        bd_log = (D / 'bluetoothd.log').open('w')
        bd = subprocess.Popen([str(BIN / 'bluetoothd'), '-n', '-d', '-f', str(config)],
                              env=env(), stdout=bd_log, stderr=subprocess.STDOUT, start_new_session=True)
        state['children'].append({'pid': bd.pid, 'name': 'bluetoothd'})
        time.sleep(2)
        if bd.poll() is not None:
            raise RuntimeError('bluetoothd exited; see bluetoothd.log')
        ba_log = (D / 'bluealsa.log').open('w')
        ba = subprocess.Popen([str(BIN / 'bluealsa'), '-p', 'a2dp-source', '-i', 'hci0'],
                              env=env(), stdout=ba_log, stderr=subprocess.STDOUT, start_new_session=True)
        state['children'].append({'pid': ba.pid, 'name': 'bluealsa'})
        time.sleep(1)
        STATE.write_text(json.dumps(state), encoding='utf-8')
        print(json.dumps({'ok': True, 'children': state['children'], 'hci0': Path('/sys/class/bluetooth/hci0').exists()}, ensure_ascii=False))
    except Exception:
        stop()
        raise


def stop():
    if not STATE.exists():
        print(json.dumps({'ok': True, 'stopped': True, 'message': 'nothing recorded'}))
        return
    state = json.loads(STATE.read_text(encoding='utf-8'))
    for child in reversed(state.get('children', [])):
        try:
            os.kill(child['pid'], signal.SIGTERM)
        except ProcessLookupError:
            pass
    time.sleep(.5)
    for child in state.get('children', []):
        try:
            os.kill(child['pid'], signal.SIGKILL)
        except ProcessLookupError:
            pass
    for p in state.get('paused', []):
        if same(p):
            try:
                os.kill(p['pid'], signal.SIGCONT)
            except ProcessLookupError:
                pass
    if not processes('bsa_server'):
        with (D / 'recovery.log').open('ab') as log:
            subprocess.Popen(state['server']['argv'], stdin=subprocess.DEVNULL,
                             stdout=log, stderr=log, start_new_session=True)
    for _ in range(40):
        if ready():
            STATE.unlink(missing_ok=True)
            print(json.dumps({'ok': True, 'stopped': True, 'socket_ready': True}))
            return
        time.sleep(.25)
    raise RuntimeError('BSA recovery incomplete; state retained')


def main():
    if len(sys.argv) != 2 or sys.argv[1] not in ('start', 'stop'):
        raise SystemExit('start|stop required')
    if sys.argv[1] == 'start':
        start()
    else:
        stop()


if __name__ == '__main__':
    main()
