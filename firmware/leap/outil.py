"""Trials of our programs in the Leap, from the PC, through WinUSB. Memory only: nothing is ever written to its flash.

  python outil.py state                       who answers
  python outil.py loader                      from an emitter back to the loader
  python outil.py try PROGRAM.img HOW_FAR [seconds]   runs a trial up to that step, waits for the Leap, shows the journal
  python outil.py journal                     the journal of the last trial
Anywhere on the line: --loader LOADER.img (which loader is put back; ours, build/libre/chargeur.img, unless told), --copy IMAGE.img (what the trial comes back to instead of the loader), --slot N (left for the trial at 0x4005FFF4).
"""
import ctypes as C
import pathlib
import struct
import sys
import time
from ctypes import wintypes as W

HERE = pathlib.Path(__file__).resolve().parent


def option(name, default):
    """`name VALUE` taken out of the command line, wherever it stands."""
    if name not in sys.argv:
        return default
    at = sys.argv.index(name)
    value = sys.argv[at + 1]
    del sys.argv[at:at + 2]
    return value


LOADER = pathlib.Path(option("--loader", HERE.parent / "build" / "libre" / "chargeur.img"))   # the loader put back in memory
LEFT = option("--copy", None)                      # what a trial comes back to, left at COPY: the loader unless told
SLOT = int(option("--slot", "0"), 0)               # trials: what to leave at 0x4007F000; 0: as it is
COPY, JOURNAL = 0x40050000, 0x40060000
OUT, IN = 0x40, 0xC0
cfg, k32, usb = C.WinDLL("cfgmgr32"), C.WinDLL("kernel32", use_last_error=True), C.WinDLL("winusb", use_last_error=True)


class Guid(C.Structure):
    _fields_ = [("a", C.c_uint32), ("b", C.c_uint16), ("c", C.c_uint16), ("d", C.c_ubyte * 8)]


class Setup(C.Structure):
    _pack_ = 1
    _fields_ = [("type", C.c_ubyte), ("request", C.c_ubyte), ("value", C.c_uint16), ("index", C.c_uint16), ("length", C.c_uint16)]


OURS = Guid(0x6E2B5F0C, 0x3C1D, 0x4B7A, (C.c_ubyte * 8)(0x9E, 0x55, 0x5D, 0x2C, 0x1A, 0x7F, 0x3D, 0x60))
k32.CreateFileW.restype = W.HANDLE
k32.CreateFileW.argtypes = [W.LPCWSTR, W.DWORD, W.DWORD, C.c_void_p, W.DWORD, W.DWORD, W.HANDLE]
k32.CloseHandle.argtypes = [W.HANDLE]
usb.WinUsb_Initialize.argtypes = [W.HANDLE, C.POINTER(C.c_void_p)]
usb.WinUsb_Free.argtypes = [C.c_void_p]
usb.WinUsb_ControlTransfer.argtypes = [C.c_void_p, Setup, C.c_void_p, C.c_ulong, C.POINTER(C.c_ulong), C.c_void_p]
usb.WinUsb_GetDescriptor.argtypes = [C.c_void_p, C.c_ubyte, C.c_ubyte, C.c_uint16, C.c_void_p, C.c_ulong, C.POINTER(C.c_ulong)]
usb.WinUsb_SetPipePolicy.argtypes = [C.c_void_p, C.c_ubyte, C.c_ulong, C.c_ulong, C.c_void_p]


def paths():
    size = C.c_ulong()
    cfg.CM_Get_Device_Interface_List_SizeW(C.byref(size), C.byref(OURS), None, 0)
    if size.value < 2:
        return []
    text = C.create_unicode_buffer(size.value)
    if cfg.CM_Get_Device_Interface_ListW(C.byref(OURS), None, text, size, 0):
        return []
    return [p for p in text[:size.value].split("\0") if p]


class Leap:
    def __init__(self, path):
        self.usb, self.file = C.c_void_p(), k32.CreateFileW(path, 0xC0000000, 3, None, 3, 0x40000000, None)
        if self.file in (None, W.HANDLE(-1).value) or not usb.WinUsb_Initialize(self.file, C.byref(self.usb)):
            self.close()
            raise OSError("not open")
        d, got = (C.c_ubyte * 18)(), C.c_ulong()
        if not usb.WinUsb_GetDescriptor(self.usb, 1, 0, 0, d, 18, C.byref(got)):
            self.close()
            raise OSError("no descriptor")
        self.product = d[10] | d[11] << 8
        patience = C.c_ulong(1000)
        usb.WinUsb_SetPipePolicy(self.usb, 0, 3, 4, C.byref(patience))

    def close(self):
        if self.usb:
            usb.WinUsb_Free(self.usb)
        if self.file not in (None, W.HANDLE(-1).value):
            k32.CloseHandle(self.file)
        self.usb, self.file = C.c_void_p(), None

    def ask(self, kind, request, value, data=b"", length=None):
        n = len(data) if length is None else length
        room, done = C.create_string_buffer(bytes(data), max(n, 1)), C.c_ulong()
        ok = usb.WinUsb_ControlTransfer(self.usb, Setup(kind, request, value & 0xFFFF, value >> 16, n), room, n, C.byref(done), None)
        if not ok or done.value != n:
            raise OSError(f"request {request:#x} at {value:#x} refused, error {C.get_last_error()}")
        return room.raw[:n]

    def put(self, address, data):
        data = bytes(data) + bytes(-len(data) % 4)
        for at in range(0, len(data), 2048):
            part = data[at:at + 2048]
            self.ask(OUT, 0xA0, address + at, part)
            if self.ask(IN, 0xA0, address + at, length=len(part)) != part:
                raise OSError(f"not the same read back at {address + at:#x}")

    def peek(self, address, n):
        return b"".join(self.ask(IN, 0xA0, address + at, length=min(2048, n - at)) for at in range(0, n, 2048))

    def load(self, image):
        at, parts, total = 4, [], 0
        while True:
            words, address = struct.unpack_from("<II", image, at)
            at += 8
            if not words:
                break
            parts.append((address, image[at:at + 4 * words]))
            total += sum(struct.unpack_from(f"<{words}I", image, at))
            at += 4 * words
        if struct.unpack_from("<I", image, at)[0] != total & 0xFFFFFFFF:
            raise OSError("wrong checksum")
        for where, data in parts:
            self.put(where, data)
        self.ask(OUT, 0xA0, address)
        self.close()


def find(product=None, patience=0.0):
    end = time.monotonic() + patience
    while True:
        for path in paths():
            try:
                leap = Leap(path)
            except OSError:
                continue
            if product in (None, leap.product):
                return leap
            leap.close()
        if time.monotonic() >= end:
            return None
        time.sleep(0.05)


def journal(leap):
    head = struct.unpack("<48I", leap.peek(JOURNAL, 192))
    says, step, fault, where, count = head[:5]
    if says != 0x4E4F5445:
        print("no journal there")
        return
    print(f"step {step}, fault {fault} at {where:#010x}, {count} lines")
    for i in range(0, 43, 8):
        if any(head[5 + i:13 + i]):
            print("  seen", i, " ".join(f"{v:08x}" for v in head[5 + i:13 + i]))
    n = min(count, 400)
    if not n:
        return
    data, last = leap.peek(JOURNAL + 192, 16 * n), None
    for i in range(n):
        at, what, a, b = struct.unpack_from("<4I", data, 16 * i)
        print(f"  {at / 100800:10.3f} ms {'' if last is None else f'+{((at - last) & 0xFFFFFFFF) / 100.8:9.1f} us':>13}  {what:4d}  {a:08x} {b:08x}   {a:10d} {b:10d}")
        last = at


def loader():
    leap = find()
    if not leap:
        sys.exit("our programs do not answer: is the Leap running its maker's firmware?")
    if leap.product == 0x0B00:
        return leap
    leap.load(LOADER.read_bytes())
    leap = find(0x0B00, 8)
    return leap or sys.exit("the loader did not come up")


def start(leap, program, how_far, left=None, slot=None):
    """A trial program started through the loader `leap`: what it comes back to, an empty journal, its two words."""
    leap.put(COPY, pathlib.Path(left or LEFT or LOADER).read_bytes())
    leap.put(JOURNAL, bytes(192))
    leap.put(0x4005FFF0, struct.pack("<II", how_far, SLOT if slot is None else slot))
    leap.load(pathlib.Path(program).read_bytes())


def main():
    what = sys.argv[1] if len(sys.argv) > 1 else "state"
    if what == "state":
        leap = find()
        print(f"f182:{leap.product:04x}" if leap else "nobody")
    elif what == "loader":
        print(f"f182:{loader().product:04x}")
    elif what == "journal":
        journal(loader())
    elif what == "try":
        leap = loader()
        began = time.monotonic()
        start(leap, sys.argv[2], int(sys.argv[3]))
        while paths() and time.monotonic() - began < 3:     # the loader itself is still there for a moment
            time.sleep(0.002)
        print(f"the loader left after {time.monotonic() - began:.2f} s")
        leap = find(None, float(sys.argv[4]) if len(sys.argv) > 4 else 15)
        print(f"after {time.monotonic() - began:.1f} s:", f"f182:{leap.product:04x}" if leap else "nobody came back")
        if leap and leap.product == 0x0B00:
            journal(leap)
        sys.exit(0 if leap else 1)


if __name__ == "__main__":
    main()
