#!/usr/bin/env python3
"""Read-only host capability gate for a proposed Android container.
No images/devices/boot partitions are created or modified. Namespace tests run
only in disposable child processes. Existing host binder services are untouched.
"""
import json
from pathlib import Path
import platform
import subprocess


def run(args):
    try:
        p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           text=True, timeout=3)
        return {'rc': p.returncode, 'stdout': p.stdout.strip(), 'stderr': p.stderr.strip()}
    except (OSError, subprocess.TimeoutExpired) as e:
        return {'rc': -1, 'stdout': '', 'stderr': type(e).__name__}


def main():
    config = run(['zcat', '/proc/config.gz'])
    names = ['NAMESPACES', 'PID_NS', 'IPC_NS', 'SYSVIPC', 'USER_NS', 'NET_NS',
             'CGROUPS', 'MEMCG', 'SECCOMP', 'OVERLAY_FS', 'ANDROID_BINDER_IPC',
             'ANDROID_BINDERFS', 'ASHMEM', 'KVM']
    lines = set(config['stdout'].splitlines())
    flags = {n: ('y' if 'CONFIG_' + n + '=y' in lines else
                 'm' if 'CONFIG_' + n + '=m' in lines else 'disabled/absent') for n in names}
    tests = {name: run(['unshare', *options, '/bin/true']) for name, options in
             [('mount', ['-m']), ('pid', ['-p', '-f']), ('ipc', ['-i']), ('net', ['-n'])]}
    blockers = [name + ' namespace unavailable: ' + result['stderr']
                for name, result in tests.items() if result['rc'] != 0]
    if flags['ANDROID_BINDER_IPC'] != 'y':
        blockers.append('Binder IPC not confirmed built in')
    if flags['SYSVIPC'] != 'y':
        blockers.append('System V IPC absent; runtime/image compatibility requires review')
    if not Path('/dev/binderfs/binder-control').exists():
        blockers.append('binderfs allocator not present; do not reuse host binder devices')
    report = {
        'kernel': platform.release(), 'architecture': platform.machine(),
        'config_readable': config['rc'] == 0, 'config': flags, 'namespaces': tests,
        'kvm_device_present': Path('/dev/kvm').exists(),
        'host_binder_in_use': Path('/dev/binderfs/binder').exists(),
        'blockers': blockers,
        'container_prerequisites_pass': not blockers,
        'android_installed_by_this_feature': False,
        'note': 'Prerequisites only: passing is NOT Android/GApps/root/GPU validation. Never patch camera boot images with a container Magisk installer.'
    }
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 2 if blockers else 0


if __name__ == '__main__':
    raise SystemExit(main())
