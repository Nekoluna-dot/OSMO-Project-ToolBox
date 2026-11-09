#!/usr/bin/env python3
"""Shared, opt-in display-copy supervisor for LVGL/Slint/nested Debian.
No compositor restarts, modesets, DCS, service takeover or small-screen changes.
"""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time
import uuid

SC = Path('/mnt/media_rw/emulated/StoryCam')
STATE = Path('/run/storycam-display')
CONTROL = Path('/run/storycam-debian/control')
RUNNING = True
MODES = ('device', 'mirror')
DRM = Path('/sys/class/drm')
PERSIST = SC / 'external-display.log'


def log_event(event, **fields):
    """Small persistent diagnostics; never include environment or commands."""
    try:
        if PERSIST.exists() and PERSIST.stat().st_size > 262144:
            data = PERSIST.read_bytes()
            cut = data.rfind(b'\n', max(0, len(data) - 65536))
            PERSIST.write_bytes(data[cut + 1:] if cut >= 0 else data[-65536:])
        record = {'time': time.strftime('%Y-%m-%dT%H:%M:%S'), 'event': event, **fields}
        with PERSIST.open('a', encoding='utf-8') as f:
            f.write(json.dumps(record, ensure_ascii=False) + '\n')
    except OSError:
        pass


def dp_connected():
    """Cheap hotplug gate; no helper process while no DP connector exists."""
    for path in DRM.glob('card*-DP-*'):
        try:
            if (path / 'status').read_text(encoding='ascii').strip() == 'connected':
                return True
        except OSError:
            pass
    return False


def atomic(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix='.' + path.name, dir=path.parent)
    try:
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            f.write(data)
        os.replace(tmp, path)
    finally:
        try:
            os.unlink(tmp)
        except FileNotFoundError:
            pass


def load(path):
    try:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


class Connection:
    """Per-attachment decision. Replug/geometry change gets a fresh token."""
    def __init__(self):
        self.key = None
        self.session = ''
        self.phase = 'disconnected'
        self.mode = 'device'
        self.error = ''
        self.source = None
        self.target = None

    def update(self, inventory):
        outputs = inventory.get('outputs', [])
        source = next((o for o in outputs if o.get('name', '').startswith('DSI-1')), None)
        target = next((o for o in outputs if o.get('name', '').startswith('DP') and o.get('width', 0) > 0), None)
        key = tuple((o.get('name'), o.get('id'), o.get('x'), o.get('y'), o.get('width'), o.get('height'),
                     o.get('native_width'), o.get('native_height'), o.get('transform'))
                    for o in (source, target)) if source and target else None
        self.source, self.target = source, target
        if key == self.key:
            return False
        self.key = key
        self.session = uuid.uuid4().hex if key else ''
        self.phase = 'prompt' if key else 'disconnected'
        self.mode, self.error = 'device', ''
        if key and not (inventory.get('capture') and inventory.get('mirror')):
            self.phase, self.error = 'error', '显示服务缺少捕获或输出协议；未修改主屏。'
        return True

    def choose(self, mode, token):
        if mode not in MODES:
            raise ValueError('该模式尚未实现')
        if not self.key or token != self.session:
            raise ValueError('连接已改变，请重新选择')
        self.mode = mode
        self.phase = 'starting' if mode == 'mirror' else 'ignored'
        self.error = ''

    def status(self):
        messages = {'disconnected': '未连接外接显示器', 'prompt': '检测到外接显示器，请选择显示方式',
                    'ignored': '仅设备屏幕；本次连接不再提示（外屏可能保持黑屏/背光）', 'starting': '正在启动复制画面…',
                    'mirroring': '复制画面已提交（10 FPS 上限；外屏实际画面/触控需人工确认）',
                    'error': self.error or '复制未能启动；设备屏幕保持原状', 'stopped': '显示管理服务已停止'}
        return {'version': 1, 'session': self.session, 'phase': self.phase, 'mode': self.mode,
                'message': messages.get(self.phase, self.phase), 'source': self.source, 'target': self.target,
                'external_only_supported': False, 'external_touch_supported': False}


def publish(connection, extra=None):
    state = connection.status()
    state.update(extra or {})
    text = json.dumps(state, ensure_ascii=False, indent=2) + '\n'
    kv = ''.join(f'{key}={str(state.get(key, "")).replace(chr(10), " ")}\n'
                 for key in ('session', 'phase', 'mode', 'message'))
    for base in [STATE] + ([CONTROL] if CONTROL.is_dir() else []):
        atomic(base / 'external-display.json', text)
        atomic(base / 'external-display.txt', kv)


def request(mode, session, base=STATE):
    if mode not in MODES:
        raise ValueError('仅设备屏幕/复制可用；仅外屏尚未实现')
    if not session or len(session) != 32 or any(c not in '0123456789abcdef' for c in session):
        raise ValueError('无效连接 token')
    atomic(base / 'external-display-request.json', json.dumps({'mode': mode, 'session': session}))


def terminate(worker):
    if worker and worker.poll() is None:
        worker.terminate()
        try:
            worker.wait(timeout=2)
        except subprocess.TimeoutExpired:
            worker.kill()
            worker.wait(timeout=1)


def daemon(binary):
    STATE.mkdir(parents=True, exist_ok=True)
    # Atomic mkdir lock (host Python has no fcntl). systemd owns lifecycle.
    lock = STATE / 'daemon-lock'
    try:
        lock.mkdir()
    except FileExistsError:
        pid = load(lock / 'owner.json').get('pid', 0)
        try:
            if pid > 0:
                os.kill(pid, 0)
                raise RuntimeError('display supervisor already running')
        except ProcessLookupError:
            pass
        (lock / 'owner.json').unlink(missing_ok=True)
        lock.rmdir()
        lock.mkdir()
    atomic(lock / 'owner.json', json.dumps({'pid': os.getpid()}))
    connection = Connection()
    worker = None
    log = None
    extra = {}
    failures = 0
    next_inventory = 0
    fallback_inventory = 0
    last_phase = None
    last_inventory = None
    worker_started = 0.0
    worker_last_event = 0.0
    env = dict(os.environ, XDG_RUNTIME_DIR='/run/user/root', WAYLAND_DISPLAY='wayland-1')
    log_event('daemon-start', pid=os.getpid(), binary=str(binary))
    try:
        while RUNNING:
            now = time.monotonic()
            if now >= next_inventory:
                next_inventory = now + 2.0
                # With no DP connector, avoid spawning a Wayland client every
                # tick; a rare fallback still catches non-sysfs virtual outputs.
                if not dp_connected() and now < fallback_inventory:
                    inventory = {}
                else:
                    if not dp_connected():
                        fallback_inventory = now + 10.0
                    try:
                        p = subprocess.run([str(binary), '--inventory'], env=env, capture_output=True,
                                           text=True, timeout=4, check=True)
                        inventory = json.loads(p.stdout)
                        failures = 0
                    except (OSError, ValueError, subprocess.SubprocessError):
                        failures += 1
                        inventory = None
                if inventory is not None or failures >= 2:
                    if connection.update(inventory or {}):
                        terminate(worker)
                        worker = None
                        extra = {}
                        worker_started = 0.0
                        worker_last_event = 0.0
                        if log:
                            log.close()
                            log = None
                        state = connection.status()
                        log_event('attachment', phase=state['phase'], mode=state['mode'],
                                  source=(state.get('source') or {}).get('name'),
                                  target=(state.get('target') or {}).get('name'),
                                  protocols=inventory or {})
            for base in [STATE] + ([CONTROL] if CONTROL.is_dir() else []):
                path = base / 'external-display-request.json'
                if not path.is_file():
                    continue
                command = load(path)
                path.unlink(missing_ok=True)
                try:
                    connection.choose(command.get('mode'), command.get('session'))
                except ValueError as exc:
                    log_event('request-rejected', error=str(exc))
                    continue  # stale connection/unsupported mode: no side effects
                terminate(worker)
                worker = None
                extra = {}
                worker_started = now
                worker_last_event = now
                if log:
                    log.close()
                    log = None
                log_event('choose', mode=connection.mode, session=connection.session)
                if connection.mode == 'mirror':
                    (STATE / 'mirror.log').write_text('', encoding='utf-8')
                    log = (STATE / 'mirror.log').open('a', encoding='utf-8')
                    try:
                        worker = subprocess.Popen([str(binary), '--source', connection.source['name'],
                            '--target', connection.target['name'], '--fps', '10'], env=env,
                            stdout=log, stderr=subprocess.STDOUT)
                        extra['worker_pid'] = worker.pid
                        log_event('worker-start', pid=worker.pid, source=connection.source['name'],
                                  target=connection.target['name'])
                    except OSError as exc:
                        connection.phase, connection.error = 'error', f'复制启动失败：{exc}'
                        log_event('worker-start-failed', error=str(exc))
            if worker:
                if worker.poll() is not None:
                    connection.phase = 'error'
                    connection.error = '复制已停止；设备屏幕未改动。可重新选择复制。'
                    extra['worker_rc'] = worker.returncode
                    worker_started = 0.0
                    try:
                        tail = (STATE / 'mirror.log').read_text(encoding='utf-8', errors='replace')[-4096:]
                    except OSError:
                        tail = ''
                    log_event('worker-exit', rc=worker.returncode, error=connection.error, log=tail)
                    worker = None
                else:
                    # A committed frame is not proof of physical scanout. Keep
                    # counters separate and UI explicitly says unverified touch.
                    try:
                        path = STATE / 'mirror.log'
                        if path.stat().st_size > 131072:
                            with path.open('rb') as f:
                                f.seek(-32768, 2)
                                tail = f.read()
                            # Worker fd is O_APPEND, so truncate safely resets
                            # the log end instead of leaving sparse holes.
                            path.write_bytes(tail[tail.find(b'\n') + 1:])
                        lines = path.read_text(encoding='utf-8').splitlines()[-8:]
                        for line in reversed(lines):
                            try:
                                event = json.loads(line)
                            except ValueError:
                                continue
                            if event.get('event') in ('frames', 'heartbeat'):
                                worker_last_event = now
                                extra.update({k: event.get(k, 0) for k in ('submitted', 'completed')})
                                if event.get('completed', 0) > 0:
                                    connection.phase = 'mirroring'
                                break
                        if connection.phase == 'starting' and worker_started and now - worker_started > 15:
                            connection.phase = 'error'
                            connection.error = '复制启动超时；设备屏幕保持原状。'
                            try:
                                log_event('worker-timeout', log=path.read_text(encoding='utf-8', errors='replace')[-4096:])
                            except OSError:
                                log_event('worker-timeout')
                            terminate(worker)
                            worker = None
                    except OSError:
                        pass
            state = connection.status()
            if state['phase'] != last_phase:
                log_event('state', phase=state['phase'], mode=state['mode'], message=state['message'],
                          submitted=extra.get('submitted'), completed=extra.get('completed'))
                last_phase = state['phase']
            publish(connection, extra)
            time.sleep(.25)
    finally:
        terminate(worker)
        if log:
            log.close()
        connection.phase = 'stopped'
        log_event('daemon-stop')
        publish(connection)
        (lock / 'owner.json').unlink(missing_ok=True)
        lock.rmdir()


def stop(*_):
    global RUNNING
    RUNNING = False


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('daemon', 'choose', 'status'))
    p.add_argument('--mode', choices=MODES)
    p.add_argument('--session')
    p.add_argument('--binary', type=Path, default=SC / 'storycam-mirror')
    args = p.parse_args()
    if args.action == 'daemon':
        signal.signal(signal.SIGTERM, stop)
        signal.signal(signal.SIGINT, stop)
        daemon(args.binary)
    elif args.action == 'choose':
        if not args.mode or not args.session:
            p.error('choose requires --mode and --session')
        request(args.mode, args.session)
    else:
        print(json.dumps(load(STATE / 'external-display.json'), ensure_ascii=False))


if __name__ == '__main__':
    main()
