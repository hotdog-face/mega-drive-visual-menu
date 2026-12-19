"""usbpad.py BUTTON[:polls] ...: press buttons in the running visual menu over USB (*p), like the pad.
Names: UP DOWN LEFT RIGHT A B C START. polls default 4 (~4 frames)."""
import sys, time
sys.path.insert(0, __file__.rsplit('/', 1)[0])
import mdlink
M = dict(UP=1, DOWN=2, LEFT=4, RIGHT=8, B=0x10, C=0x20, A=0x40, START=0x80)
L = mdlink.Link()
for a in sys.argv[1:]:
    n, _, k = a.partition(":")
    m = 0
    for x in n.split("+"): m |= M[x]
    L.fifo(b"*p" + bytes([m >> 8, m & 255, int(k or 4)]))
    time.sleep(0.4)
