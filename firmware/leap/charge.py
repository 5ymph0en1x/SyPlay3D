"""The emitter under load: it beats while the PC writes and reads its memory as fast as USB allows; then the PC goes silent.

  python charge.py [seconds] [beats a second]
"""
import os
import struct
import sys
import time

import outil

seconds, hertz = float(sys.argv[1]) if len(sys.argv) > 1 else 60, float(sys.argv[2]) if len(sys.argv) > 2 else 48
leap = outil.find(0x0B01) or sys.exit("no emitter")


def state():
    now, ticks, sent, skipped, late, on, errors, version, free = struct.unpack("<Q8I", leap.ask(outil.IN, 0xB0, 0, length=40))
    return dict(now=now, ticks=ticks, sent=sent, skipped=skipped, late=late / 100.8, on=on, errors=errors, version=version, free=free)


first = state()
beat = int(first["ticks"] / hertz * 2 ** 32)
anchor, rounds, moved, told = first["now"], 0, 0, -1.0
end = time.monotonic() + seconds
while time.monotonic() < end:
    if time.monotonic() - told > 0.25:
        leap.ask(outil.OUT, 0xB1, 0, struct.pack("<QQII", anchor, beat, 105840, 7))
        told = time.monotonic()
        anchor += round((state()["now"] - anchor) * 2 ** 32 / beat) * beat >> 32
    size = (64, 2048, 100, 4096, 512, 4, 1500)[rounds % 7]
    data, where = os.urandom(size), 0x40068000 + (rounds * 4096) % 0x7000
    leap.ask(outil.OUT, 0xA0, where, data)
    if leap.ask(outil.IN, 0xA0, where, length=size) != data:
        sys.exit(f"not the same back, round {rounds}, {size} bytes")
    rounds += 1
    moved += 2 * size
    for bad in ((outil.IN, 0xB9, 0, 4), (outil.IN, 0xA0, 0x40000000, 4)) if rounds % 50 == 0 else ():   # refused, and nothing else
        try:
            leap.ask(*bad[:3], length=bad[3])
            sys.exit("a wrong request was answered")
        except OSError:
            pass
last = state()
sent = last["sent"] - first["sent"]
print(f"{rounds} rounds, {moved / 1e6:.1f} MB moved and the same back; {sent} orders ({sent / (4 * hertz * seconds):.3f} of those due), "
      f"{last['skipped'] - first['skipped']} skipped, latest {last['late']:.1f} us late")
time.sleep(3.5)
print("3.5 s without news, LEDs", state()["on"], end="; ")
time.sleep(2.5)
quiet = state()
time.sleep(1)
print("6 s, LEDs", quiet["on"], "and orders", "still leaving" if state()["sent"] != quiet["sent"] else "stopped")
sys.exit(0 if last["skipped"] == first["skipped"] and not quiet["on"] else 1)
