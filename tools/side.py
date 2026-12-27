"""Side by side: python -I tools/side.py ref.bin other.bin ref_addr other_addr [before after]"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mips import Ins, disasm
r = open(sys.argv[1], 'rb').read(); o = open(sys.argv[2], 'rb').read()
a, b = int(sys.argv[3], 16), int(sys.argv[4], 16)
nb = int(sys.argv[5]) if len(sys.argv) > 5 else 6; na = int(sys.argv[6]) if len(sys.argv) > 6 else 8
for k in range(-nb, na + 1):
    x, y = a + 4 * k, b + 4 * k
    wx = struct.unpack_from('<I', r, x & 0x1fffff)[0]; wy = struct.unpack_from('<I', o, y & 0x1fffff)[0]
    print('%s %08x %08x %-36s | %08x %08x %s' % ('>' if k == 0 else ' ', x, wx, disasm(Ins(x, wx)), y, wy, disasm(Ins(y, wy))))
