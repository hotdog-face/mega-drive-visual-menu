"""vls.py PATH: list an SD folder through the running visual menu."""
import sys, time
sys.path.insert(0, __file__.rsplit('/', 1)[0])
import mdlink
L = mdlink.Link(); L.s.read(L.s.in_waiting)
L.fifo("*d"); L.fifo_str(sys.argv[1])
t = time.time(); out = b''
while time.time() - t < 8 and b'end\n' not in out:
    out += L.s.read(L.s.in_waiting or 1)
print(out.decode('latin1'))
