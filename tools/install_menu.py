"""install_menu.py [MENU]: back up the cart's megaos.dat, install MENU (default build/vmenu.md), reboot to it."""
import sys, time, os
sys.path.insert(0, __file__.rsplit('/', 1)[0])
import mdlink
root = __file__.rsplit('/', 2)[0]
L = mdlink.Link()
# Hold the 68000 in reset: the menu must not use the card while we write
# (2026-12-17: a write during the menu's boot failed with error 04 and left
# megaos.dat at 0 bytes).
L.host_reset(mdlink.RST_HARD); time.sleep(0.3)
old = L.get("MEGA/megaos.dat")
# Keep every earlier menu: a second install must not overwrite the original.
stamp = time.strftime("%Y%m%d-%H%M%S")
open(os.path.join(root, "backup", f"megaos-{stamp}.dat"), "wb").write(old)
orig = os.path.join(root, "backup", "megaos-original.dat")
if not os.path.exists(orig) and not os.path.exists(os.path.join(root, "backup", "megaos-prev.dat")):
    open(orig, "wb").write(old)
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "vmenu.md")
new = open(src, "rb").read()
for attempt in range(3):
    try:
        L.put(new, "MEGA/megaos.dat")
        if L.get("MEGA/megaos.dat") == new: break
    except IOError as e:
        print("retry:", e); time.sleep(1)
assert L.get("MEGA/megaos.dat") == new
L.cmd(0x12); L.tx([0xA0]); L.s.close()
print("installed, rebooting")
