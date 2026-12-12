"""Enlarged pieces of several pictures side by side, brightened.

    python tools/zoom.py <out.png> <x,y,w,h> <scale> <gain> <picture.png ...>
"""
import sys

import cv2
import numpy as np

out, box, scale, gain = sys.argv[1], [int(v) for v in sys.argv[2].split(",")], \
    int(sys.argv[3]), float(sys.argv[4])
x, y, w, h = box
cells = []
for name in sys.argv[5:]:
    piece = cv2.imread(name)[y:y + h, x:x + w].astype(np.float32) * gain
    piece = np.clip(piece, 0, 255).astype(np.uint8)
    cells.append(cv2.resize(piece, None, fx=scale, fy=scale, interpolation=cv2.INTER_NEAREST))
    cells.append(np.full((h * scale, 6, 3), 255, np.uint8))
cv2.imwrite(out, np.hstack(cells[:-1]))
