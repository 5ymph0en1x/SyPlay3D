"""Rehearsals of the preparation image, in the Leap's memory: entered again and again from every state we can make, each
time the loader it carries must come up and say what its guard did.

  python repetition.py MODE [times] [--image IMAGE.img] [--reading]

MODE   first      loaded by the first loader (the one made with Cypress's library)
       free       loaded by our loader
       emitter    our emitter loaded and beating two seconds, back to our loader, then the image
       maker      the chip brought to what the maker's boot code leaves (essai4.c), by our own writes
       exit       the same, entered through the maker's own way out
       cold       as `maker`, and the main power and clock bits of GCTL_CONTROL off (what the first flash seemed to have met)
       found      as `maker`, and the registers as the black box found them at the true cold start (analog switch on, ...)
       switch     as `maker`, and the analog switch alone
       noswitch   as `found`, but the analog switch
       other      as `maker`, but the maker's byte says it started the other slot: nothing may be asked of the flash
--reading: the image is the read-only one (essai-lecture.img): it must tell the flash's identity and the mark.
Stops at the first round that is not as expected, exit 1.
"""
import os
import pathlib
import struct
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import outil

BUILD = outil.HERE.parent / "build"
OUT = pathlib.Path(os.environ.get("LEAP_OUT", outil.HERE / "build"))   # where compile.sh put its outputs
FIRST, FREE = BUILD / "fw" / "chargeur.img", OUT / "chargeur.img"
TOOL = BUILD / "Release" / "leap_usb.exe"
EMITTER = pathlib.Path(os.environ.get("LEAP_EMITTER", OUT / "emetteur.img"))
IDENTITY = 0xC22014


def told(leap):
    """MarkState of the loader, or None from the first loader, which has none."""
    try:
        return struct.unpack("<5I", leap.ask(outil.IN, 0xB8, 0, length=20))
    except OSError:
        return None


def loader(free):
    """The Leap on the loader asked for, whatever runs now."""
    leap = outil.find()
    if not leap:
        sys.exit("our programs do not answer: is the Leap running its maker's firmware?")
    wanted = FREE if free else FIRST
    if leap.product != 0x0B00:
        leap.load(wanted.read_bytes())                    # an emitter or a trial: they take a loader and start it
    elif (told(leap) is not None) != free:
        outil.start(leap, OUT / "essai1.img", 1, left=wanted)   # through a trial that returns at once
    else:
        return leap
    gone()
    return outil.find(0x0B00, 8) or sys.exit("the loader did not come up")


def gone():
    began = time.monotonic()
    while outil.paths() and time.monotonic() - began < 3:
        time.sleep(0.002)


def run(*words):
    done = subprocess.run([str(TOOL), *map(str, words)], capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"leap_usb {' '.join(map(str, words))}: {done.stdout.strip()}")


def one(mode, image):
    if mode == "emitter":
        loader(True).close()
        run("load", EMITTER)
        run("beat", 60, 2)
        run("again", FREE)
    leap = loader(mode != "first")
    began = time.monotonic()
    if mode in ("first", "free", "emitter"):
        leap.load(image.read_bytes())
    else:
        outil.start(leap, OUT / "essai4.img", {"exit": 3, "cold": 4, "found": 5, "switch": 6, "noswitch": 7}.get(mode, 2), left=image, slot=8 if mode == "other" else 1)
    gone()
    leap = outil.find(0x0B00, 15)
    if not leap:
        return None, time.monotonic() - began
    said = told(leap)
    leap.close()
    return said, time.monotonic() - began


def main():
    arguments = sys.argv[1:]
    reading = "--reading" in arguments
    if reading:
        arguments.remove("--reading")
    image = OUT / ("essai-lecture.img" if reading else "leap_slot0-libre.img")
    if "--image" in arguments:
        at = arguments.index("--image")
        image = pathlib.Path(arguments[at + 1])
        del arguments[at:at + 2]
    if not arguments or arguments[0] not in ("first", "free", "emitter", "maker", "exit", "cold", "found", "switch", "noswitch", "other"):
        sys.exit(__doc__)
    mode, times, worst = arguments[0], int(arguments[1]) if len(arguments) > 1 else 1, 0
    for round_ in range(1, times + 1):
        said, took = one(mode, image)
        if said is None:
            print(f"{mode} {round_}/{times}: no loader of ours came back after {took:.1f} s")
            sys.exit(1)
        version, slot, did, polls, mark = said
        if reading:
            right = (version, slot, did, polls, mark) == (1, 8 if mode == "other" else 1, IDENTITY, 0x41, 0x41)
            print(f"{mode} {round_}/{times}: back in {took:.1f} s, slot {slot}, flash {did:06x}, mark read by the guard 0x{polls:02x}, by the loader 0x{mark:02x}"
                  + ("" if right else "   <-- NOT as expected"))
        else:
            right = (version, slot, did, mark) == ((1, 8, 0, 0x41) if mode == "other" else (1, 1, 1, 0x41)) and polls < 100
            print(f"{mode} {round_}/{times}: back in {took:.1f} s, slot {slot}, guard {did} after {polls} polls, mark 0x{mark:02x}"
                  + ("" if right else "   <-- NOT as expected"))
            worst = max(worst, polls)
        if not right:
            sys.exit(1)
    if mode == "other":                                   # the maker's byte put back as it was, by the image that only reads
        said, _ = one("maker", OUT / "essai-lecture.img")
        if said is None or said[1] != 1:
            sys.exit("the maker's byte could not be put back to 1")
        print("the maker's byte is 1 again")
    print(f"{mode}: {times} rounds as expected" + ("" if reading else f", {worst} polls at most"))


if __name__ == "__main__":
    main()
