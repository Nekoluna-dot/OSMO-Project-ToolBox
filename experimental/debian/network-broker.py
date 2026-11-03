#!/usr/bin/env python3
"""Local-only guest hardware control through host-tested Wi-Fi scripts.
Shares one existing driver/stack; never runs guest NetworkManager/bluetoothd.
"""
import json
from pathlib import Path
import shutil
import socket
import subprocess

SC = Path('/mnt/media_rw/emulated/StoryCam')
ST = Path('/run/storycam-debian')
SOCK = ST / 'control/network.sock'
ROOT = ST / 'root'


def run(name, *args, timeout=35):
    return subprocess.run(['sh', str(SC / name), *args], capture_output=True,
                          text=True, timeout=timeout).stdout.strip()


def handle(req):
    action = req.get('action')
    if action == 'status':
        return run('wifi-status.sh')
    if action == 'scan':
        run('wifi-scan.sh')
        return Path('/tmp/wifi-scan.out').read_text()
    if action == 'saved':
        return run('wifi-saved.sh', 'list')
    if action == 'connect':
        ssid, password = str(req.get('ssid', '')), str(req.get('password', ''))
        if not 1 <= len(ssid.encode()) <= 32 or any(c in ssid for c in '\r\n"'):
            raise ValueError('unsupported SSID')
        if req.get('saved'):
            password = run('wifi-saved.sh', 'psk', ssid)
        run('wifi-connect.sh', ssid, password, timeout=55)
        # The camera DHCP client updates its resolver after association.
        shutil.copyfile('/etc/resolv.conf', ROOT / 'etc/resolv.conf')
        return Path('/tmp/wifi-conn.out').read_text()
    if action == 'bluetooth':
        return run('bt.sh', 'status', timeout=10) + '\nVendor BSA stack: standard BlueZ is unavailable. Use host Bluetooth page for pairing.'
    raise ValueError('unknown action')


def main():
    SOCK.unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX) as server:
        server.bind(str(SOCK))
        SOCK.chmod(0o600)
        server.listen(2)
        while True:
            conn, _ = server.accept()
            with conn:
                conn.settimeout(5)
                try:
                    raw = b''
                    while b'\n' not in raw and len(raw) < 4096:
                        data = conn.recv(4096 - len(raw))
                        if not data:
                            break
                        raw += data
                    result = {'ok': True, 'text': handle(json.loads(raw))}
                except Exception as exc:
                    # Do not put request/password into logs or error strings.
                    result = {'ok': False, 'text': type(exc).__name__ + ': operation failed'}
                try:
                    conn.sendall(json.dumps(result, ensure_ascii=False).encode() + b'\n')
                except OSError:
                    pass


if __name__ == '__main__':
    main()
