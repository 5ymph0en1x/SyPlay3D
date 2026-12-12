"""Presses keys in the engine's window, for the two-process checks.
   press_keys.py L0L0 0.05 4   (keys, pause in seconds, for how many seconds)"""
import ctypes
import sys
import time

user32 = ctypes.windll.user32
user32.FindWindowW.restype = ctypes.c_void_p
keys, pause, lasting = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
end, sent = time.time() + lasting, 0
while time.time() < end:
    window = user32.FindWindowW('SyLCJeux3D', None)
    if window:
        user32.PostMessageW(ctypes.c_void_p(window), 0x0100, ord(keys[sent % len(keys)]), 0)
        sent += 1
    time.sleep(pause)
print('%d keys' % sent)
