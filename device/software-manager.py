#!/usr/bin/env python3
"""Experimental StoryDesk ZIP package backend. Only install packages you trust.

Commands emit JSON and return nonzero on error. This backend is not yet wired
into either desktop; installing a package does not execute its scripts.
"""
import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

DEFAULT_ROOT = Path('/data/storydesk/apps')
ROOT = Path(os.environ.get('STORYDESK_APP_ROOT', str(DEFAULT_ROOT)))
ID = re.compile(r'^[a-z0-9][a-z0-9_-]{0,47}$')
MAX_FILES = 4096
MAX_BYTES = 512 * 1024 * 1024
RESERVE_BYTES = 8 * 1024 * 1024


class PackageError(Exception):
    pass


def validate_id(value):
    if not isinstance(value, str) or not ID.fullmatch(value):
        raise PackageError('invalid package id')
    return value


def read_manifest(raw):
    if len(raw) > 65536:
        raise PackageError('manifest too large')
    try:
        data = json.loads(raw.decode('utf-8'))
    except (ValueError, UnicodeError) as e:
        raise PackageError('invalid manifest JSON') from e
    if not isinstance(data, dict):
        raise PackageError('manifest must be an object')
    validate_id(data.get('id'))
    for key in ('name', 'version'):
        if not isinstance(data.get(key), str) or not data[key].strip() or len(data[key]) > 128:
            raise PackageError('invalid ' + key)
    return {'id': data['id'], 'name': data['name'], 'version': data['version']}


def inspect(z):
    infos = z.infolist()
    if len(infos) > MAX_FILES:
        raise PackageError('too many files')
    names = set()
    total = 0
    for item in infos:
        name = item.filename
        path = PurePosixPath(name)
        if (not name or '\\' in name or name.startswith('/') or
                any(part in ('', '.', '..') for part in name.rstrip('/').split('/')) or
                path.parts[0] not in ('manifest.json', 'icon.png', 'start.sh', 'stop.sh', 'app')):
            raise PackageError('unsafe or unexpected archive path: ' + name)
        mode = item.external_attr >> 16
        if stat.S_ISLNK(mode) or (stat.S_IFMT(mode) not in (0, stat.S_IFREG, stat.S_IFDIR)):
            raise PackageError('special files and symlinks are not supported')
        canonical = name.rstrip('/')
        if canonical in names:
            raise PackageError('duplicate archive path: ' + name)
        names.add(canonical)
        total += item.file_size
        if total > MAX_BYTES:
            raise PackageError('package exceeds size limit')
    for required in ('manifest.json', 'icon.png', 'start.sh', 'stop.sh'):
        if required not in names or z.getinfo(required).is_dir():
            raise PackageError('missing ' + required)
    if not any(n.startswith('app/') for n in names):
        raise PackageError('app/ must contain application files')
    if z.getinfo('manifest.json').file_size > 65536:
        raise PackageError('manifest too large')
    manifest = read_manifest(z.read('manifest.json'))
    return infos, total, manifest


def ensure_storage():
    # Never silently install into the tiny /data overlay if the SD image failed
    # to mount. Explicit alternate roots are useful for isolated testing.
    if ROOT == DEFAULT_ROOT:
        status = subprocess.run(['/bin/sh', '/mnt/media_rw/emulated/StoryCam/storydesk-storage.sh', 'status'],
                                check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if status.returncode:
            raise PackageError('StoryDesk storage image is not mounted')


def install(archive):
    ensure_storage()
    ROOT.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive) as z:
        infos, total, manifest = inspect(z)
        dest = ROOT / manifest['id']
        if dest.exists() or dest.is_symlink():
            raise PackageError('package already installed; uninstall first')
        if shutil.disk_usage(ROOT).free < total + RESERVE_BYTES:
            raise PackageError('insufficient space; installation cancelled')
        temp = Path(tempfile.mkdtemp(prefix='.install-', dir=ROOT))
        try:
            for item in infos:
                target = temp.joinpath(*PurePosixPath(item.filename).parts)
                if item.is_dir():
                    target.mkdir(parents=True, exist_ok=True)
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                with z.open(item) as src, target.open('xb') as out:
                    shutil.copyfileobj(src, out, 1024 * 1024)
                # Only preserve the executable bits, not ownership/setuid bits.
                mode = item.external_attr >> 16
                target.chmod(0o755 if mode & 0o111 or item.filename in ('start.sh', 'stop.sh') else 0o644)
            os.rename(temp, dest)
        finally:
            if temp.exists():
                shutil.rmtree(temp)
    return manifest


def package(app_id):
    ensure_storage()
    validate_id(app_id)
    path = ROOT / app_id
    if path.is_symlink() or not path.is_dir():
        raise PackageError('package not installed')
    manifest = read_manifest((path / 'manifest.json').read_bytes())
    if manifest['id'] != app_id:
        raise PackageError('manifest id mismatch')
    return path, manifest


def list_packages():
    ensure_storage()
    result = []
    if not ROOT.exists():
        return result
    for entry in sorted(ROOT.iterdir()):
        if not ID.fullmatch(entry.name):
            continue
        try:
            path, meta = package(entry.name)
            meta['icon'] = str(path / 'icon.png')
            result.append(meta)
        except (OSError, PackageError):
            continue
    return result


def service_name(app_id):
    return 'storydesk-app-' + validate_id(app_id) + '.service'


def start(app_id):
    path, meta = package(app_id)
    # The systemd cgroup, not a reusable PID file, owns the complete app tree.
    subprocess.run(['systemd-run', '--collect', '--unit=' + service_name(app_id),
                    '--working-directory=' + str(path), '/bin/sh', str(path / 'start.sh')], check=True)
    return meta


def stop(app_id):
    path, meta = package(app_id)
    # Run package-specific cleanup, then terminate remaining processes even if
    # cleanup fails or hangs. systemd stop is scoped to this app's cgroup.
    try:
        subprocess.run(['/bin/sh', str(path / 'stop.sh')], cwd=path, timeout=10, check=False)
    except (OSError, subprocess.TimeoutExpired):
        pass
    subprocess.run(['systemctl', 'stop', service_name(app_id)], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return meta


def uninstall(app_id):
    path, meta = package(app_id)
    stop(app_id)
    shutil.rmtree(path)
    return meta


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('list', 'install', 'start', 'stop', 'uninstall'))
    parser.add_argument('argument', nargs='?')
    args = parser.parse_args()
    try:
        if args.command == 'list':
            if args.argument:
                parser.error('list takes no argument')
            result = list_packages()
        else:
            if not args.argument:
                parser.error(args.command + ' needs an argument')
            result = {'install': install, 'start': start, 'stop': stop, 'uninstall': uninstall}[args.command](args.argument)
        print(json.dumps({'ok': True, 'result': result}, ensure_ascii=False))
        return 0
    except (PackageError, OSError, zipfile.BadZipFile, RuntimeError, subprocess.CalledProcessError) as e:
        print(json.dumps({'ok': False, 'error': str(e)}, ensure_ascii=False))
        return 1


if __name__ == '__main__':
    sys.exit(main())
