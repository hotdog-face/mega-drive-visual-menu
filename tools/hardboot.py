"""Reboot the cart into our menu over USB: hard reset, reload megaos.dat, wait for the menu to answer."""
import sys, time; import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mdlink
def hardboot():
    L = mdlink.Link(); L.host_reset(mdlink.RST_HARD); time.sleep(0.3); L.cmd(0x12); L.tx([0xA0]); L.s.close()
    for _ in range(60):
        time.sleep(0.5)
        try: L = mdlink.Link(); break
        except BaseException: pass
    time.sleep(10)   # let the menu boot and read the root folder before any ping (pings share its FIFO)
    for _ in range(3):
        if L.vping(10): L.s.read(L.s.in_waiting); return L
        L.host_reset(mdlink.RST_HARD); time.sleep(0.1); L.host_reset(mdlink.RST_OFF); time.sleep(4)
    raise IOError("menu not answering")


if __name__ == "__main__":
    hardboot(); print("menu up")
