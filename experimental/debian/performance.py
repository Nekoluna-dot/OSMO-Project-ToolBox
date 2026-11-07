#!/usr/bin/env python3
"""Host CPU/zram configuration. No shell interpolation; runtime errors are visible."""
import ctypes
import glob
import json
import os
from pathlib import Path
import subprocess
import sys

SC = Path('/mnt/media_rw/emulated/StoryCam')
ST = Path('/run/storycam-debian')
CPU = Path('/sys/devices/system/cpu')
CFG = SC / 'debian-settings.cfg'


def read(path, default=''):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return default


def config():
    return dict(line.split('=', 1) for line in read(CFG).splitlines() if '=' in line)


def policies():
    return sorted(CPU.glob('cpufreq/policy*'))


def governors():
    sets = [set(read(p / 'scaling_available_governors').split()) for p in policies()]
    return sorted(set.intersection(*sets)) if sets else []


def status():
    cfg = config()
    cores = []
    for p in sorted(CPU.glob('cpu[0-9]*'), key=lambda p: int(p.name[3:])):
        n = int(p.name[3:])
        cores.append({'id': n, 'online': read(p / 'online', '1') == '1',
                      'enabled': bool(int(cfg.get('mask', '255')) & (1 << n))})
    return {'config': cfg, 'cores': cores, 'governors': governors(),
            'policies': [{'name': p.name, 'governor': read(p / 'scaling_governor'),
                          'min': read(p / 'scaling_min_freq'), 'max': read(p / 'scaling_max_freq')}
                         for p in policies()],
            'swaps': read('/proc/swaps'), 'zram': read('/sys/block/zram0/mm_stat')}


def set_config(key, value):
    cfg = config()
    if key == 'governor':
        if value not in governors():
            raise ValueError('unsupported governor')
    elif key == 'mask':
        value = str(int(value))
        if not 1 <= int(value) <= 255 or not int(value) & 1:
            raise ValueError('CPU0 must stay enabled; mask must be 1..255')
        cfg['cores'] = 'custom'
    elif key == 'mhz':
        value = str(int(value))
        if not 0 <= int(value) <= 4000:
            raise ValueError('frequency must be 0..4000 MHz')
    else:
        raise ValueError('unsupported setting')
    cfg[key] = value
    temp = CFG.with_suffix('.tmp')
    temp.write_text(''.join(f'{k}={v}\n' for k, v in cfg.items()))
    os.replace(temp, CFG)


def apply():
    cfg = config()
    errors = []
    def put(path, value):
        try:
            if read(path) != str(value):
                Path(path).write_text(str(value))
        except OSError as exc:
            errors.append(f'{path}: {exc.strerror}')
    if 'mask' in cfg:
        mask = int(cfg['mask']) | 1
        for p in CPU.glob('cpu[1-9]*/online'):
            put(p, int(bool(mask & (1 << int(p.parent.name[3:])))))
    for p in policies():
        # Offline clusters reject writes on the camera firmware. They are
        # configured on the next apply after a core in that cluster is enabled.
        if not read(p / 'affected_cpus'):
            continue
        gov = cfg.get('governor', 'schedutil')
        if gov in read(p / 'scaling_available_governors').split():
            put(p / 'scaling_governor', gov)
        mhz = int(cfg.get('mhz', '0'))
        lo, hi = int(read(p / 'cpuinfo_min_freq', '0')), int(read(p / 'cpuinfo_max_freq', '0'))
        if hi:
            put(p / 'scaling_min_freq', lo)
            put(p / 'scaling_max_freq', max(lo, min(hi, mhz * 1000)) if mhz else hi)
    if errors:
        raise RuntimeError('; '.join(errors))


def ensure_zram():
    # Preserve firmware zram (including its compression algorithm and priority).
    active = read('/proc/swaps')
    if any('/dev/zram' in line for line in active.splitlines()[1:]):
        return
    node = Path('/sys/block/zram0')
    if not node.exists():
        subprocess.run(['modprobe', 'zram'], check=False, capture_output=True)
    if not node.exists():
        raise RuntimeError('kernel zram unavailable')
    size = int(read(node / 'disksize', '0'))
    if size == 0:
        algorithms = read(node / 'comp_algorithm').replace('[', '').replace(']', '').split()
        if 'lz4' in algorithms:
            (node / 'comp_algorithm').write_text('lz4')
        memory_kb = int(read('/proc/meminfo').split('MemTotal:')[1].split()[0])
        (node / 'disksize').write_text(str(min(2 * 1024**3, memory_kb * 1024 // 2)))
        subprocess.run(['mkswap', '/dev/zram0'], check=True)
    subprocess.run(['swapon', '-p', '100', '/dev/zram0'], check=True)


def main():
    ST.mkdir(parents=True, exist_ok=True)
    action = sys.argv[1] if len(sys.argv) > 1 else 'status'
    with (ST / 'config.lock').open('w') as lock:
        # The camera's minimal Python omits the fcntl extension; libc flock is
        # still available and interoperates with the shell utility.
        libc = ctypes.CDLL(None, use_errno=True)
        if libc.flock(lock.fileno(), 2) != 0:
            raise OSError(ctypes.get_errno(), 'configuration lock failed')
        if action == 'set':
            set_config(*sys.argv[2:4])
            if (ST / 'running').exists():
                apply()
        elif action == 'toggle':
            n = int(sys.argv[2])
            if not 1 <= n <= 7:
                raise ValueError('CPU0 cannot be disabled')
            set_config('mask', str(int(config().get('mask', '255')) ^ (1 << n)))
            if (ST / 'running').exists():
                apply()
        elif action == 'apply':
            apply()
        elif action == 'zram':
            ensure_zram()
        elif action != 'status':
            raise ValueError('unknown action')
    print(json.dumps(status(), ensure_ascii=False))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(1)
