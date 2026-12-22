"""What the loader's black box says (garde.h), read through whatever loader of ours answers.   python -I boite.py"""
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import outil

FOUND = ("CONTROL", "WAKEUP_EN", "WAKEUP_POLARITY", "WAKEUP_EVENT", "FREEZE", "WATCHDOG_CS", "IOMATRIX", "IOPOWER", "PLL_CFG",
         "CPU_CLK_CFG", "UIB_CORE_CLK", "GPIO_FAST_CLK", "GPIO_SLOW_CLK", "LPP_POWER", "GPIO_POWER", "UIB_POWER")
USB = ("UIB_POWER", "OTG_CTRL", "DEV_PWR_CS", "PHY_CONF", "PHY_CLK_AND_TEST", "CONTROL", "UIB_CORE_CLK", "DEV_CTRL_INTR")
STEPS = {1: "started", 2: "chip ready", 3: "flash read", 4: "USB started", 9: "USB started, never reached by the PC: restarted the chip itself"}

leap = outil.find(0x0B00, 5) or sys.exit("no loader of ours answers")
first = bytes(leap.ask(outil.IN, 0xA0, 0x40067DF0, length=4))
print("first instructions of the loader:", first.decode("ascii", "replace") if first[:3] == b"DEP" else f"no milestone ({first.hex()})")
box = struct.unpack("<32I", bytes(leap.ask(outil.IN, 0xA0, 0x40067E00, length=128)))
if box[0] != 0x31584F42:
    sys.exit(f"no black box there (first word {box[0]:#010x})")
print(f"got as far as: {STEPS.get(box[1], box[1])}; {box[2]} s in its loop; configured by the PC: {box[4]}; the guard did {box[5]:#x}")
print(f"USB events seen {box[3]:#010x}, DEV_PWR_CS last {box[6]:#010x}")
print("found at its start:")
for name, word in zip(FOUND, box[8:24]):
    print(f"  {name:16} {word:08x}")
print("after its USB start:")
for name, word in zip(USB, box[24:32]):
    print(f"  {name:16} {word:08x}")
