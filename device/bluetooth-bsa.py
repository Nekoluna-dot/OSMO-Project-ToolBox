#!/usr/bin/env python3
"""Experimental non-destructive host BSA scan bridge (not a BlueZ daemon).
Uses exported client functions from this device's own firmware. No vendor code,
keys, device lists or binary copies are distributed with the project.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import ctypes
import shutil
import subprocess
import socket
import time

APP = Path('/usr/bin/bt_bsa_app')
LIB = Path('/mnt/media_rw/emulated/StoryCam/storycam-bsa-probe.so')
STATE = Path('/run/storycam-bsa')
SOCKET = Path('/data/misc/bluetooth/bt-daemon-socket')
SUPPORTED_SHA256 = 'd58f09db8d40e6343368b7e7e38a2c89b1c4e757f8d1d70fcfa028c2dbcdfe64'


def server_ready():
    if not SOCKET.is_socket():
        return False
    try:
        with socket.socket(socket.AF_UNIX) as client:
            client.settimeout(.4)
            client.connect(str(SOCKET))
        return True
    except OSError:
        return False


def ensure_server():
    if server_ready():
        return True
    # dji_network can lose the boot race and remain failed. Starting it after
    # boot restores the vendor BSA server. Never start a second stack.
    subprocess.run(['systemctl', 'reset-failed', 'dji_network'], capture_output=True, timeout=5)
    subprocess.run(['systemctl', 'start', 'dji_bluetooth_service', 'dji_network'],
                   capture_output=True, timeout=15)
    for _ in range(40):
        if server_ready():
            return True
        time.sleep(.25)
    return False


def status():
    compatible = APP.is_file() and hashlib.sha256(APP.read_bytes()).hexdigest() == SUPPORTED_SHA256
    return {'backend': 'vendor-bsa', 'server': server_ready(),
            'firmware_compatible': compatible, 'bridge_installed': LIB.is_file(),
            'scan_supported': compatible and LIB.is_file(),
            'pair_supported': compatible and LIB.is_file(), 'pair_confirmation_supported': False,
            'audio_supported': False, 'hid_supported': False}


def parse_devices(text):
    devices = {}
    for line in text.splitlines():
        match = re.fullmatch(r'SC_BT_DEVICE ([0-9A-F]{2}(?::[0-9A-F]{2}){5}) ([0-9a-f]*)', line)
        if not match:
            continue
        address, encoded = match.groups()
        if len(encoded) > 498 or len(encoded) % 2:
            continue
        name = bytes.fromhex(encoded).decode('utf-8', errors='replace')
        name = ''.join(c for c in name if c.isprintable()).strip()
        devices[address] = {'address': address, 'name': name or '未命名设备'}
    return list(devices.values())


def sinks():
    result = subprocess.run(['pactl', 'list', 'short', 'sinks'], capture_output=True, text=True, timeout=5)
    values = []
    for line in result.stdout.splitlines():
        parts = line.split('\t')
        if len(parts) >= 2:
            values.append({'id': parts[0], 'name': parts[1]})
    default = subprocess.run(['pactl', 'get-default-sink'], capture_output=True, text=True, timeout=5).stdout.strip()
    return {'sinks': values, 'default': default}


def set_sink(name):
    if not re.fullmatch(r'[A-Za-z0-9_.:-]{1,128}', name):
        raise ValueError('Invalid sink name')
    result = subprocess.run(['pactl', 'set-default-sink', name], capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise RuntimeError('Audio output switch failed')
    return sinks()


def bridge(action, extra_env=None):
    state = status()
    if not state['firmware_compatible']:
        raise RuntimeError('Firmware ABI not verified; refusing to load bridge')
    if not ensure_server():
        raise RuntimeError('Camera BSA service did not start; check dji_network')
    if not state['bridge_installed']:
        raise RuntimeError('Build/install storycam-bsa-probe.so first')
    STATE.mkdir(mode=0o700, exist_ok=True)
    STATE.chmod(0o700)
    runtime = STATE / 'bridge.so'
    temp = STATE / ('bridge.' + str(os.getpid()) + '.tmp')
    shutil.copyfile(LIB, temp)
    temp.chmod(0o700)
    temp.replace(runtime)
    check = ctypes.CDLL(str(runtime))
    if check.storycam_bsa_probe_version() != 1:
        raise RuntimeError('Unexpected bridge version')
    settings = {'STORYCAM_BSA_PROBE': action, 'LD_PRELOAD': str(runtime)}
    settings.update(extra_env or {})
    command = ['timeout', '-k', '2', '32' if action == 'pair' else '16', 'env']
    command += [k + '=' + v for k, v in settings.items()]
    command.append(str(APP))
    with (STATE / 'scan.lock').open('a') as lock:
        libc = ctypes.CDLL(None, use_errno=True)
        if libc.flock(lock.fileno(), 2 | 4) != 0:
            raise RuntimeError('Another Bluetooth operation is running')
        return subprocess.run(command, cwd=STATE, capture_output=True,
                              text=True, errors='replace', timeout=36 if action == 'pair' else 20)


def pair(address):
    if not re.fullmatch(r'(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}', address):
        raise ValueError('Invalid Bluetooth address')
    result = bridge('pair', {'STORYCAM_BSA_ADDR': address.upper()})
    if result.returncode or 'SC_BT_PAIR bond=0' not in result.stdout.splitlines():
        raise RuntimeError('Pairing request failed or was not confirmed; keep the device in pairing mode')
    # bond=0 acknowledges the request only; no authentication callback is wired.
    return {'address': address.upper(), 'requested': True, 'confirmed': False,
            'message': '配对请求已接受，认证结果尚未确认；不代表连接或音频可用'}


def scan():
    state = status()
    result = bridge('scan')
    if result.returncode or 'SC_BT_COMPLETE 1' not in result.stdout.splitlines():
        raise RuntimeError('BSA scan failed, busy or incomplete; no successful result claimed')
    return {'devices': parse_devices(result.stdout), 'completed': True, **state}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=('status', 'scan', 'scan-lines', 'pair', 'sinks', 'set-sink'))
    parser.add_argument('value', nargs='?')
    args = parser.parse_args()
    try:
        if args.action == 'scan-lines':
            result = scan()
            for dev in result['devices']:
                print(dev['name'].replace('|', ' ') + '|' + dev['address'])
            return 0
        if args.action == 'sinks':
            value = sinks()
        elif args.action == 'pair':
            value = pair(args.value or '')
        elif args.action == 'set-sink':
            value = set_sink(args.value or '')
        else:
            value = scan() if args.action == 'scan' else status()
        print(json.dumps({'ok': True, 'result': value}, ensure_ascii=False))
        return 0
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as e:
        message = str(e) if isinstance(e, RuntimeError) else type(e).__name__
        print(json.dumps({'ok': False, 'error': message}))
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
