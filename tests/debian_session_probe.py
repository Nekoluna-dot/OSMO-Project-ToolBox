#!/usr/bin/env python3
"""Run inside the active NEW Debian chroot (DISPLAY=:79). Records X11 pixels,
not a claim of physical display or real-finger verification.
"""
import json
from pathlib import Path
from Xlib import X, display

d = display.Display(':79')
root = d.screen().root
g = root.get_geometry()
p = root.query_pointer()
info = {'width': g.width, 'height': g.height, 'pointer': [p.root_x, p.root_y],
        'windows': [w.id for w in root.query_tree().children]}
Path('/run/storycam/screen.json').write_text(json.dumps(info))
Path('/run/storycam/screen.bgrx').write_bytes(root.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data)
print(json.dumps(info))
d.close()
