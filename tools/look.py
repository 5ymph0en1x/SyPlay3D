"""Recorded pictures (.sj3d) as PNG: the colour, and the depth as nearness.

    python tools/look.py <folder or .sj3d ...> <out folder> [--sheet]
"""
import struct
import sys
from pathlib import Path

import cv2
import numpy as np


def load(path):
    """The picture as it is seen (HDR10 brought to ordinary colours, roughly), the depth,
    whether it is reversed, and the interface alone or None."""
    data = Path(path).read_bytes()
    magic, version, w, h, dw, dh, rev = struct.unpack_from("<8s6I", data)
    assert magic == b"SJ3DFRM\n" and 1 <= version <= 4, path
    at = struct.calcsize("<8s6I")
    has = space = 0
    if version > 1:
        _, _, has, space = struct.unpack_from("<2f2I", data, at)
        at += 16
    size = w * h * 4
    if space == 2:
        ten = np.frombuffer(data, np.uint32, w * h, at).reshape(h, w)
        pq = np.stack([(ten >> (10 * c)) & 1023 for c in range(3)], -1) / 1023.0
        m = np.power(pq, 1 / 78.84375)
        nits = 10000 * np.power(np.maximum(m - 0.8359375, 0) / (18.8515625 - 18.6875 * m),
                                1 / 0.1593017578125)
        rgb = np.power(np.clip(nits / 300.0, 0, 1), 1 / 2.2) * 255
        rgba = np.dstack([rgb, np.full((h, w), 255)]).astype(np.uint8)
    else:
        rgba = np.frombuffer(data, np.uint8, size, at).reshape(h, w, 4)
    at += size
    depth = np.frombuffer(data, np.float32, dw * dh, at).reshape(dh, dw)
    at += dw * dh * 4 + (size if has & 1 else 0)
    layer = np.frombuffer(data, np.uint8, size, at).reshape(h, w, 4) if has & 2 else None
    return rgba, depth, bool(rev), layer


def nearness(depth, rev):
    return depth if rev else 1.0 - depth


def depth_picture(q):
    """Equal steps of disparity look equal up to the 98th percentile."""
    top = max(float(np.percentile(q, 98)), 1e-6)
    return cv2.applyColorMap((np.clip(q / top, 0, 1) ** 0.5 * 255).astype(np.uint8),
                             cv2.COLORMAP_TURBO)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--sheet"]
    out = Path(args.pop())
    out.mkdir(parents=True, exist_ok=True)
    files = [f for a in args for f in (sorted(Path(a).glob("*.sj3d")) if Path(a).is_dir()
                                       else [Path(a)])]
    cells = []
    for f in files:
        rgba, depth, rev, layer = load(f)
        q = nearness(depth, rev)
        bgr = cv2.cvtColor(rgba[..., :3], cv2.COLOR_RGB2BGR)
        pict = depth_picture(q)
        p = np.percentile(q, [0, 1, 10, 50, 90, 99, 100])
        print(f.stem, "reversed" if rev else "not reversed", "nearness 0/1/10/50/90/99/100%:",
              " ".join(f"{v:.5f}" for v in p))
        if "--sheet" in sys.argv:
            pair = np.hstack([cv2.resize(x, (640, 360), interpolation=cv2.INTER_AREA)
                              for x in (bgr, pict)])
            cv2.putText(pair, f.stem, (8, 28), 0, 0.9, (255, 255, 255), 2)
            cells.append(pair)
        else:
            cv2.imwrite(str(out / f"{f.stem}_colour.png"), bgr)
            cv2.imwrite(str(out / f"{f.stem}_depth.png"), pict)
            if layer is not None:
                cv2.imwrite(str(out / f"{f.stem}_interface.png"),
                            cv2.cvtColor(layer[..., :3], cv2.COLOR_RGB2BGR))
                cv2.imwrite(str(out / f"{f.stem}_opacity.png"), layer[..., 3])
    for i in range(0, len(cells), 4):
        cv2.imwrite(str(out / f"sheet{i // 4 + 1}.png"), np.vstack(cells[i:i + 4]))
