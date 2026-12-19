#!/usr/bin/env python3
"""Tiny two-pass Z80 assembler: just the instructions the PCM driver uses.

usage: z80asm.py IN.asm OUT.bin

Syntax: one instruction per line, `label:` prefixes, `;` comments,
`NAME equ VALUE`, `org ADDR`, `db a,b,...`. Numbers: 0x.., $.., ..h, decimal.
Expressions may use + - * & | >> << and previously defined names/labels.
"""
import re
import sys

R8 = {"b": 0, "c": 1, "d": 2, "e": 3, "h": 4, "l": 5, "(hl)": 6, "a": 7}
R16 = {"bc": 0, "de": 1, "hl": 2, "sp": 3}
CC = {"nz": 0, "z": 1, "nc": 2, "c": 3, "po": 4, "pe": 5, "p": 6, "m": 7}
ALU = {"add": 0, "adc": 1, "sub": 2, "sbc": 3, "and": 4, "xor": 5, "or": 6, "cp": 7}
SIMPLE = {
    "nop": [0x00], "di": [0xF3], "ei": [0xFB], "halt": [0x76], "exx": [0xD9],
    "rrca": [0x0F], "rlca": [0x07], "rra": [0x1F], "rla": [0x17], "ret": [0xC9],
    "im 1": [0xED, 0x56], "ex af,af'": [0x08], "ex de,hl": [0xEB], "scf": [0x37],
    "push ix": [0xDD, 0xE5], "pop ix": [0xDD, 0xE1], "inc ix": [0xDD, 0x23],
    "push iy": [0xFD, 0xE5], "pop iy": [0xFD, 0xE1], "inc iy": [0xFD, 0x23],
    "push af": [0xF5], "pop af": [0xF1], "neg": [0xED, 0x44], "ldi": [0xED, 0xA0],
    "inc ixl": [0xDD, 0x2C], "ld a,ixl": [0xDD, 0x7D], "ld ixl,a": [0xDD, 0x6F],
}


class Asm:
    def __init__(self, text):
        self.lines = text.splitlines()
        self.sym = {}

    def val(self, s, need=True):
        s = s.strip()
        expr = re.sub(r"\$([0-9a-fA-F]+)", r"0x\1", s)
        expr = re.sub(r"\b([0-9][0-9a-fA-F]*)h\b", r"0x\1", expr)

        def name(m):
            n = m.group(0)
            if n[0].isdigit():
                return n
            if n in self.sym:
                return str(self.sym[n])
            if need:
                raise ValueError("undefined symbol " + n)
            return "0"
        expr = re.sub(r"\b0[xX][0-9a-fA-F]+\b|\b\d+\b|[A-Za-z_][A-Za-z_0-9]*", name, expr)
        return int(eval(expr, {"__builtins__": {}}))

    def run(self):
        for pss in (0, 1):
            self.pc = 0
            self.out = bytearray()
            self.base = None
            for ln, raw in enumerate(self.lines, 1):
                line = raw.split(";")[0].rstrip()
                if not line.strip():
                    continue
                m = re.match(r"\s*([A-Za-z_][A-Za-z_0-9]*):", line)
                if m:
                    self.sym[m.group(1)] = self.pc
                    line = line[m.end():]
                    if not line.strip():
                        continue
                try:
                    self.stmt(line.strip(), pss)
                except Exception as e:
                    raise SystemExit("line %d: %s: %s" % (ln, raw.strip(), e))
        return bytes(self.out)

    def emit(self, bs):
        for b in bs:
            self.out.append(b & 0xFF)
        self.pc += len(bs)

    def stmt(self, s, pss):
        need = pss == 1
        m = re.match(r"([A-Za-z_][A-Za-z_0-9]*)\s+equ\s+(.*)$", s, re.I)
        if m:
            self.sym[m.group(1)] = self.val(m.group(2), need)
            return
        op, _, rest = s.partition(" ")
        op = op.lower()
        rest = rest.strip()
        if op == "org":
            a = self.val(rest)
            if a < self.pc:
                raise ValueError("org backwards")
            self.emit([0] * (a - self.pc))
            return
        if op == "db":
            self.emit([self.val(x, need) for x in rest.split(",")])
            return
        args = [a.strip() for a in rest.split(",")] if rest else []
        la = [a.lower().replace(" ", "") for a in args]
        key = (op + " " + ",".join(la)).strip()
        if key in SIMPLE:
            self.emit(SIMPLE[key])
            return
        V = lambda x: self.val(x, need)

        def rel(target):
            d = V(target) - (self.pc + 2)
            if need and not -128 <= d <= 127:
                raise ValueError("jr out of range")
            return d & 0xFF

        if op == "ld":
            d, sx = la
            if d in R8 and sx in R8 and not (d == sx == "(hl)"):
                return self.emit([0x40 | R8[d] << 3 | R8[sx]])
            if d in R8 and not sx.startswith("("):
                return self.emit([0x06 | R8[d] << 3, V(args[1])])
            if d == "a" and sx == "(de)":
                return self.emit([0x1A])
            if d == "a" and sx == "(bc)":
                return self.emit([0x0A])
            if d == "(de)" and sx == "a":
                return self.emit([0x12])
            if d == "(bc)" and sx == "a":
                return self.emit([0x02])
            mi = re.match(r"\((i[xy])([+-].*)?\)$", sx)
            if d in R8 and mi:
                pre = 0xDD if mi.group(1) == "ix" else 0xFD
                return self.emit([pre, 0x46 | R8[d] << 3, V(mi.group(2) or "0")])
            mi = re.match(r"\((i[xy])([+-].*)?\)$", d)
            if mi and sx in R8:
                pre = 0xDD if mi.group(1) == "ix" else 0xFD
                return self.emit([pre, 0x70 | R8[sx], V(mi.group(2) or "0")])
            if d == "a" and sx.startswith("("):
                return self.emit([0x3A] + self.w(V(args[1][1:-1])))
            if d.startswith("(") and sx == "a":
                return self.emit([0x32] + self.w(V(args[0][1:-1])))
            if d in R16 and not sx.startswith("("):
                return self.emit([0x01 | R16[d] << 4] + self.w(V(args[1])))
            if d in ("ix", "iy"):
                pre = 0xDD if d == "ix" else 0xFD
                if sx.startswith("("):
                    return self.emit([pre, 0x2A] + self.w(V(args[1][1:-1])))
                return self.emit([pre, 0x21] + self.w(V(args[1])))
            if d == "hl" and sx.startswith("("):
                return self.emit([0x2A] + self.w(V(args[1][1:-1])))
            if d.startswith("(") and sx == "hl":
                return self.emit([0x22] + self.w(V(args[0][1:-1])))
            if d in R16 and sx.startswith("("):
                return self.emit([0xED, 0x4B | R16[d] << 4] + self.w(V(args[1][1:-1])))
            if d.startswith("(") and sx in R16:
                return self.emit([0xED, 0x43 | R16[sx] << 4] + self.w(V(args[0][1:-1])))
            if d == "sp" and sx == "hl":
                return self.emit([0xF9])
        if op in ("inc", "dec") and len(la) == 1:
            r = la[0]
            if r in R8:
                return self.emit([(0x04 if op == "inc" else 0x05) | R8[r] << 3])
            if r in R16:
                return self.emit([(0x03 if op == "inc" else 0x0B) | R16[r] << 4])
        if op in ALU:
            if op in ("add", "adc", "sbc") and len(la) == 2 and la[0] == "a":
                la, args = la[1:], args[1:]
            if len(la) == 2 and la[0] == "hl" and la[1] in R16 and op == "add":
                return self.emit([0x09 | R16[la[1]] << 4])
            r = la[0]
            if r in R8:
                return self.emit([0x80 | ALU[op] << 3 | R8[r]])
            return self.emit([0xC6 | ALU[op] << 3, V(args[0])])
        if op == "jp":
            if len(la) == 1:
                if la[0] == "(hl)":
                    return self.emit([0xE9])
                return self.emit([0xC3] + self.w(V(args[0])))
            return self.emit([0xC2 | CC[la[0]] << 3] + self.w(V(args[1])))
        if op == "call":
            if len(la) == 1:
                return self.emit([0xCD] + self.w(V(args[0])))
            return self.emit([0xC4 | CC[la[0]] << 3] + self.w(V(args[1])))
        if op == "ret" and len(la) == 1:
            return self.emit([0xC0 | CC[la[0]] << 3])
        if op == "jr":
            if len(la) == 1:
                return self.emit([0x18, rel(args[0])])
            return self.emit([{"nz": 0x20, "z": 0x28, "nc": 0x30, "c": 0x38}[la[0]], rel(args[1])])
        if op == "djnz":
            return self.emit([0x10, rel(args[0])])
        if op in ("push", "pop") and la[0] in ("bc", "de", "hl"):
            return self.emit([(0xC5 if op == "push" else 0xC1) | R16[la[0]] << 4])
        raise ValueError("unsupported instruction")

    @staticmethod
    def w(v):
        return [v & 0xFF, (v >> 8) & 0xFF]


def main():
    src, dst = sys.argv[1], sys.argv[2]
    a = Asm(open(src).read())
    data = a.run()
    open(dst, "wb").write(data)
    if len(sys.argv) > 3:   # optional: write symbol header for C
        with open(sys.argv[3], "w") as f:
            f.write("/* generated by tools/z80asm.py from %s */\n" % src)
            for k, v in sorted(a.sym.items()):
                if k.isupper():
                    f.write("#define Z80_%s 0x%04X\n" % (k, v))
    print("%s: %d bytes" % (dst, len(data)))


if __name__ == "__main__":
    main()
