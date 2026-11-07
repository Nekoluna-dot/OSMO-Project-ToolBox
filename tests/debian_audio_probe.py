#!/usr/bin/env python3
"""Run inside guest: prove ALSA default routes to host PulseAudio, not raw ALSA."""
import math
import os
from pathlib import Path
import struct
import subprocess
import wave

path = Path('/run/storycam/audio-test.wav')
with wave.open(str(path), 'wb') as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(48000)
    w.writeframes(b''.join(struct.pack('<hh', *(int(3000 * math.sin(2 * math.pi * 440 * i / 48000)),) * 2)
                          for i in range(48000 * 4)))
p = subprocess.Popen(['aplay', '-D', 'default', str(path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
import time
time.sleep(1)
env = dict(os.environ, PULSE_SERVER='unix:/run/pulse/native')
streams = subprocess.check_output(['pactl', 'list', 'short', 'sink-inputs'], env=env, text=True)
print('ACTIVE_STREAMS:', streams)
out, err = p.communicate(timeout=10)
print(err.decode())
path.unlink(missing_ok=True)
assert p.returncode == 0 and streams.strip(), 'ALSA -> PulseAudio stream not observed'
print('ALSA PulseAudio routing passed (physical audibility requires listening).')
