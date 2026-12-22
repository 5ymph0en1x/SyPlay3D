"""The Leap's flash and the maker's boot code, read through the memory trial (essai3.c). Nothing is ever written.

  python memoire.py id                              who the flash says it is
  python memoire.py marks                           the first byte of both slots
  python memoire.py compare REGISTERS.bin [IMAGE]   calibration and flags against the registers kept; the free slot against IMAGE
  python memoire.py stage1 FILE                     the maker's boot code as it stands in memory, 32 KB
  python memoire.py dump FILE                       the whole flash, read twice; FILE only if both readings are alike
  python memoire.py byte ADDRESS                    one byte and its two neighbours
  python memoire.py diff BACKUP                     the whole flash against a dump kept: every byte that changed
"""
import hashlib
import os
import pathlib
import struct
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))   # python -I leaves the script's own folder out
import outil

TRIAL = outil.HERE.parent / "build" / "libre" / "essai3.img"
IDENTITY, FLASH = 0xBA, 0xBB


def reader():
    """The trial, started if it is not there. It leaves by itself after 30 s without a question."""
    leap = outil.find()
    if leap and leap.product == 0x0B01:
        try:
            leap.ask(outil.IN, IDENTITY, 0, length=4)
            return leap
        except OSError:
            pass                                     # the emitter: back to the loader first
    if leap:
        leap.close()                                 # WinUSB opens a device once
    leap = outil.loader()
    outil.start(leap, TRIAL, 30)
    leap = outil.find(0x0B01, 8)
    if not leap:
        sys.exit("the memory trial did not come up")
    return leap


def identity(leap):
    who = struct.unpack("<I", leap.ask(outil.IN, IDENTITY, 0, length=4))[0]
    if who in (0x000000, 0xFFFFFF):
        sys.exit(f"the memory does not answer (identity {who:06x}): nothing else is read")
    if not 16 <= (who & 0xFF) <= 22:
        sys.exit(f"identity {who:06x}: not a size this tool knows, nothing else is read")
    return who


def size_of(who):
    return 1 << (who & 0xFF)


def read(leap, address, n):
    return b"".join(leap.ask(outil.IN, FLASH, address + at, length=min(4096, n - at)) for at in range(0, n, 4096))


def told(byte):
    return f"0x{byte:02x}" + (f" '{chr(byte)}'" if 32 < byte < 127 else "")


def whole(leap, file, which, size):
    began = time.monotonic()
    with open(file, "wb") as out:
        for at in range(0, size, 4096):
            out.write(leap.ask(outil.IN, FLASH, at, length=4096))
            if at % 0x40000 == 0:
                print(f"  reading {which}: {at >> 10} of {size >> 10} KB, {time.monotonic() - began:.0f} s", flush=True)
    return time.monotonic() - began


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "id"
    leap = reader()
    who = identity(leap)
    if what == "id":
        size = size_of(who)
        print(f"flash identity {who:06x}: maker {who >> 16:02x}, kind {who >> 8 & 0xFF:02x}, {size >> 10} KB")
        here = read(leap, 0x010000, 256) + read(leap, 0x0F0000, 256)
        there = read(leap, size + 0x010000, 256) + read(leap, size + 0x0F0000, 256)
        print(f"past its end the addresses fold back: {'yes' if here == there else 'NO'}")
    elif what == "marks":
        for at in (0x010000, 0x080000):
            print(f"0x{at:06x} = {told(read(leap, at, 1)[0])}")
    elif what == "byte":
        at = int(sys.argv[2], 0)
        print(f"0x{at - 1:06x}..0x{at + 1:06x}: " + " ".join(f"{b:02x}" for b in read(leap, at - 1, 3)))
    elif what == "compare":
        kept, alike = pathlib.Path(sys.argv[2]).read_bytes(), True
        if len(kept) != 160:
            sys.exit("the registers kept are 160 bytes")
        for name, here, there in (("calibration 0x0F0064..0x0F00FF", read(leap, 0x0F0064, 156), kept[4:160]),
                                  ("flags 0x00FF61", read(leap, 0x00FF61, 1), kept[1:2])):
            print(f"{name}: {'same' if here == there else 'DIFFERENT'}")
            alike &= here == there
        if len(sys.argv) > 3:
            image = pathlib.Path(sys.argv[3]).read_bytes()
            here = read(leap, 0x010000, len(image))
            print(f"free slot against {sys.argv[3]} ({len(image)} bytes, its mark apart): {'same' if here[1:] == image[1:] else 'DIFFERENT'}")
            alike &= here[1:] == image[1:]
        serial = read(leap, 0x00FF00, 14)
        print("serial at 0x00FF00:", serial.decode("ascii", "replace"), serial.hex())
        sys.exit(0 if alike else 1)
    elif what == "stage1":
        data = leap.peek(0x40078000, 0x8000)
        pathlib.Path(sys.argv[2]).write_bytes(data)
        print(f"{sys.argv[2]}: {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}, slot byte at 0x4007F000 = {data[0x7000]}")
    elif what == "diff":
        kept = pathlib.Path(sys.argv[2]).read_bytes()
        if len(kept) != size_of(who):
            sys.exit(f"{sys.argv[2]} is {len(kept)} bytes, the flash {size_of(who)}")
        now = read(leap, 0, len(kept))
        apart = [i for i in range(len(kept)) if kept[i] != now[i]]
        for i in apart[:40]:
            print(f"0x{i:06x}: {told(kept[i])} kept, {told(now[i])} now")
        print(f"{len(apart)} bytes differ from {sys.argv[2]}")
    elif what == "dump":
        file = pathlib.Path(sys.argv[2])
        if file.exists():
            sys.exit(f"{file} is already there: nothing is read over it")
        first, second = pathlib.Path(str(file) + ".1"), pathlib.Path(str(file) + ".2")
        try:
            took = whole(leap, first, "one", size_of(who))
            whole(leap, second, "two", size_of(who))
            if first.read_bytes() != second.read_bytes():
                sys.exit("the two readings differ: nothing is kept")
            os.replace(first, file)
            digest = hashlib.sha256(file.read_bytes()).hexdigest()
            pathlib.Path(str(file) + ".sha256").write_text(f"{digest}  {file.name}\n")
            print(f"two readings alike, {file.stat().st_size} bytes, {took:.0f} s each, sha256 {digest}")
        finally:
            for temporary in (first, second):
                if temporary.exists():
                    temporary.unlink()
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
