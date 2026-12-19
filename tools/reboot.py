"""reboot.py: restart the cart controller (reloads MEGA/megaos.dat) and wait for USB."""
import sys, time
sys.path.insert(0, __file__.rsplit('/', 1)[0])
import mdlink
def reboot(wait=8):
    L = mdlink.Link(); L.cmd(0x12); L.tx([0xA0]); L.s.close()
    for _ in range(60):
        time.sleep(0.5)
        try:
            L = mdlink.Link(); break
        except BaseException: pass
    time.sleep(2)
    if not L.vping(10):
        L.host_reset(mdlink.RST_HARD); time.sleep(0.1); L.host_reset(mdlink.RST_OFF)
        if not L.vping(15): raise IOError('menu not answering')
    L.s.read(L.s.in_waiting); return L
if __name__ == "__main__":
    reboot(); print("rebooted")
