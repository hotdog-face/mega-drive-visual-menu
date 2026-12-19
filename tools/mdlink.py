#!/usr/bin/env python3
"""Talk to the Mega EverDrive PRO over its USB port (a Python port of the parts of
Krikzz's edlink we need; protocol from github.com/krikzz/edlink, MIT).

  mdlink.py info                 device info
  mdlink.py ping                 is Krikzz's menu running? (menu answers 'k')
  mdlink.py screen OUT.png       VRAM dump of Krikzz's menu, rendered
  mdlink.py vram OUT.bin         raw VRAM (64 KB) + CRAM (128 B) dump via the menu
  mdlink.py put LOCAL sd:PATH    copy a file to the SD card
  mdlink.py get sd:PATH LOCAL    copy a file from the SD card
  mdlink.py run ROM [--listen S] upload to sd:usb-games, start it, print its debug output for S s
  mdlink.py shot OUT.png         screenshot of OUR menu (it answers *v)
  mdlink.py key DOWN A ...       press buttons in OUR menu over USB
  mdlink.py listen S             print the running ROM's debug output for S seconds
  mdlink.py reset [soft|hard]    reset the console back into Krikzz's menu
"""
import glob
import os
import struct
import sys
import time

try:
    import serial
except ImportError:  # no pyserial: use the small built-in stand-in
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "_shim")); import serial

CMD_STATUS, CMD_STATUS2, CMD_GET_MODE = 0x10, 0x40, 0x11
CMD_MEM_RD, CMD_MEM_WR, CMD_SYS_INF, CMD_HOST_RST = 0x19, 0x1A, 0x26, 0x29
CMD_F_FOPN, CMD_F_FRD, CMD_F_FWR, CMD_F_FCLOSE, CMD_F_AVB, CMD_F_DIR_MK = 0xC9, 0xCA, 0xCC, 0xCE, 0xD5, 0xD2
FA_READ, FA_WRITE, FA_CREATE_ALWAYS = 0x01, 0x02, 0x08
ADDR_FIFO, ADDR_CFG = 0x1810000, 0x1800000
RST_OFF, RST_SOFT, RST_HARD = 0, 1, 2


class Link:
    def __init__(self, port=None):
        port = port or (glob.glob("/dev/cu.usbmodem*") or [None])[0]
        if not port:
            raise SystemExit("EverDrive not found (no /dev/cu.usbmodem*)")
        self.s = serial.Serial(port, 921600, timeout=2, write_timeout=2)
        self.s.write(bytes(66))
        time.sleep(0.05)
        self.s.reset_input_buffer()
        self.status()

    # framing
    def tx(self, b):
        self.s.write(bytes(b))

    def rx(self, n):
        d = self.s.read(n)
        if len(d) != n:
            raise IOError(f"usb read timeout ({len(d)}/{n})")
        return d

    def cmd(self, c):
        self.tx([ord('+'), ord('+') ^ 0xFF, c, c ^ 0xFF])

    def tx32(self, v):
        self.tx(struct.pack(">I", v & 0xFFFFFFFF))

    def rx32(self):
        return struct.unpack(">I", self.rx(4))[0]

    def tx_str(self, s):
        b = s.encode()
        self.tx(struct.pack(">H", len(b)) + b)

    def status(self):
        self.cmd(CMD_STATUS)
        r = self.rx(2)
        if r[0] != 0xA5:
            raise IOError("bad status " + r.hex())
        return r[1]

    def check(self):
        st = self.status()
        if st:
            raise IOError(f"operation error {st:02X}")

    def tx_ack(self, data, block=1024):
        off = 0
        while off < len(data):
            a = self.rx(1)[0]
            if a:
                raise IOError(f"tx ack {a:02X}")
            self.tx(data[off:off + block])
            off += block

    # memory / fifo
    def mem_wr(self, addr, data):
        self.cmd(CMD_MEM_WR); self.tx32(addr); self.tx32(len(data)); self.tx([0]); self.tx(data)

    def mem_rd(self, addr, n):
        self.cmd(CMD_MEM_RD); self.tx32(addr); self.tx32(n); self.tx([0])
        return self.rx(n)

    def fifo(self, data):
        self.mem_wr(ADDR_FIFO, data.encode() if isinstance(data, str) else data)

    def fifo_str(self, s):
        b = s.encode()
        self.fifo(struct.pack(">H", len(b))); self.fifo(b)

    def host_reset(self, t):
        self.cmd(CMD_HOST_RST); self.tx([t])
        if t != RST_OFF:
            time.sleep(0.05)

    # files
    def mkdir(self, path):
        self.cmd(CMD_F_DIR_MK); self.tx_str(path)
        st = self.status()
        if st not in (0, 8):
            raise IOError(f"mkdir {path}: {st:02X}")

    def fopen(self, path, mode):
        self.cmd(CMD_F_FOPN); self.tx([mode]); self.tx_str(path); self.check()

    def fclose(self):
        self.cmd(CMD_F_FCLOSE); self.check()

    def fdel(self, path):
        self.cmd(0xD3); self.tx_str(path); self.check()

    def put(self, data, path):
        parts = path.split("/")
        for i in range(1, len(parts)):
            if parts[i - 1]:
                self.mkdir("/".join(parts[:i]))
        self.fopen(path, FA_WRITE | FA_CREATE_ALWAYS)
        self.cmd(CMD_F_FWR); self.tx32(len(data)); self.tx_ack(data); self.check()
        self.fclose()

    def get(self, path):
        self.fopen(path, FA_READ)
        self.cmd(CMD_F_AVB); hi = self.rx32(); n = self.rx32() | hi << 32
        self.cmd(CMD_F_FRD); self.tx32(n)
        out, left = bytearray(), n
        while left:
            b = min(4096, left)
            r = self.rx(1)[0]
            if r:
                raise IOError(f"read error {r:02X}")
            out += self.rx(b); left -= b
        self.fclose()
        return bytes(out)

    # menu commands (Krikzz's menu listens on the FIFO)
    def menu_ping(self):
        self.fifo("*t")
        return self.s.read(1) == b"k"

    def vping(self, timeout=15):
        """Wait until our visual menu answers *p."""
        t = time.time()
        while time.time() - t < timeout:
            self.s.read(self.s.in_waiting); self.fifo("*p")
            t1 = time.time(); out = b""
            while time.time() - t1 < 1:
                out += self.s.read(self.s.in_waiting or 1)
                if b"pong" in out: return True
        return False

    def reset_to_menu(self, t=RST_SOFT):
        self.host_reset(t); time.sleep(0.01)
        self.mem_wr(ADDR_CFG, bytes(256))
        self.host_reset(RST_OFF)
        old = self.s.timeout; self.s.timeout = 6 if t == RST_HARD else 2
        r = self.s.read(1); self.s.timeout = old
        if r != b"r":
            raise IOError("menu did not come back: " + r.hex())

    def run(self, rom_path, t=RST_SOFT):
        self.reset_to_menu(t)
        dst = "usb-games/" + os.path.basename(rom_path)
        self.put(open(rom_path, "rb").read(), dst)
        self.fifo("*i"); self.fifo_str(dst)
        r = self.rx(1)[0]
        if r:
            raise IOError(f"app install error {r:02X}")
        self.fifo("*s")

    def vram(self):
        self.fifo("*v")
        a = self.rx32()
        return self.mem_rd(a, 0x10000), self.mem_rd(a + 0x10000, 128)


def render(vram, cram, planes=(0xE000, 0xC000), w=40, h=28):
    from PIL import Image
    pal = []
    for i in range(64):
        c = (cram[i * 2] << 8 | cram[i * 2 + 1]) & 0xEEE
        pal.append(((c & 15) * 17, (c >> 4 & 15) * 17, (c >> 8 & 15) * 17))
    im = Image.new("RGB", (w * 8, h * 8), pal[0])
    px = im.load()
    for base in planes:                      # B first, then A on top
        for ty in range(h):
            for tx in range(w):
                e = vram[base + (ty * 64 + tx) * 2] << 8 | vram[base + (ty * 64 + tx) * 2 + 1]
                t, p, hf, vf = e & 0x7FF, e >> 13 & 3, e >> 11 & 1, e >> 12 & 1
                for y in range(8):
                    for x in range(8):
                        sx, sy = (7 - x if hf else x), (7 - y if vf else y)
                        b = vram[t * 32 + sy * 4 + sx // 2]
                        ci = b >> 4 if sx % 2 == 0 else b & 15
                        if ci:
                            px[tx * 8 + x, ty * 8 + y] = pal[p * 16 + ci]
    return im


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__); return
    if a[0] == "listen":                         # just print the ROM's debug output
        import glob as g
        s = serial.Serial(g.glob("/dev/cu.usbmodem*")[0], 921600, timeout=0.2)
        end = time.time() + float(a[1])
        while time.time() < end:
            d = s.read(4096)
            if d:
                sys.stdout.write(d.decode("latin-1")); sys.stdout.flush()
        return
    L = Link()
    sd = lambda p: p[3:] if p.lower().startswith("sd:") else p
    if a[0] == "info":
        L.cmd(CMD_SYS_INF); b = L.rx(64)
        print("serial", b[20:28].hex(), "boot ctr", struct.unpack(">I", b[28:32])[0],
              "game ctr", struct.unpack(">I", b[32:36])[0], "status", L.status())
    elif a[0] == "ping":
        print("menu answers" if L.menu_ping() else "no answer from menu")
    elif a[0] == "shot":                         # our menu's screenshot (USB remote)
        L.fifo("*v")
        L.s.timeout = 5
        hdr = L.rx(4)
        if hdr != b"VRAM":
            raise IOError("no screenshot answer: " + hdr.hex())
        v = L.rx(0x10000); c = L.rx(128); vs = L.rx(80)
        render(v, c).resize((640, 448), 0).save(a[1]); print("saved", a[1])
    elif a[0] == "key":                          # press buttons in our menu: key DOWN DOWN A
        bits = {"UP": 1, "DOWN": 2, "LEFT": 4, "RIGHT": 8, "B": 0x10, "C": 0x20, "A": 0x40, "START": 0x80}
        for k in a[1:]:
            L.fifo(b"*k" + struct.pack(">H", bits[k.upper()])); time.sleep(0.12)
        print("sent", " ".join(a[1:]))
    elif a[0] in ("screen", "vram"):
        v, c = L.vram()
        if a[0] == "vram":
            open(a[1], "wb").write(v + c)
        else:
            render(v, c).resize((640, 448)).save(a[1])
        print("saved", a[1])
    elif a[0] == "put":
        L.put(open(a[1], "rb").read(), sd(a[2])); print("ok")
    elif a[0] == "get":
        open(a[2], "wb").write(L.get(sd(a[1]))); print("ok")
    elif a[0] == "run":
        L.run(a[1]); print("started", flush=True)
        if "--listen" in a:                      # print what the ROM sends back (dbg lines)
            secs = float(a[a.index("--listen") + 1]); end = time.time() + secs
            L.s.timeout = 0.2
            while time.time() < end:
                d = L.s.read(4096)
                if d:
                    sys.stdout.write(d.decode("latin-1")); sys.stdout.flush()
    elif a[0] == "reset":
        L.reset_to_menu(RST_HARD if a[1:] == ["hard"] else RST_SOFT); print("in menu")


if __name__ == "__main__":
    main()
