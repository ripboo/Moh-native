"""Disassemble from a RAM dump (--ramdump): disram.py ram.bin start_hex count"""
import os
import struct
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mips import Ins, disasm

ram = open(sys.argv[1], 'rb').read()
start = int(sys.argv[2], 16)
n = int(sys.argv[3])
for k in range(n):
    a = start + 4 * k
    w = struct.unpack_from('<I', ram, a & 0x1fffff)[0]
    print('%08x %08x  %s' % (a, w, disasm(Ins(a, w))))
