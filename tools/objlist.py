"""List the game's objects from a RAM dump: objlist.py ram.bin  (Alien Resurrection: list nodes of 0x58 bytes,
+8 prev, +0xc next, +0x34 object; object +0x2c type, +0x28 flags, +0x30.. position 16.16, +0x3c pitch, +0x3e heading)"""
import struct, sys
r = open(sys.argv[1], 'rb').read()
U = lambda a: struct.unpack_from('<I', r, a & 0x1fffff)[0]
I = lambda a: struct.unpack_from('<i', r, a & 0x1fffff)[0]
H = lambda a: struct.unpack_from('<h', r, a & 0x1fffff)[0]
start = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x13ed74
# go back to the head
n, seen = start, set()
while U(n + 8) & 0x1fffff and (U(n + 8) & 0x1fffff) not in seen and len(seen) < 5000:
    seen.add(n); n = U(n + 8) & 0x1fffff
seen = set()
while n and n not in seen and len(seen) < 5000:
    seen.add(n)
    o = U(n + 0x34) & 0x1fffff
    if o:
        print('node %06x obj %06x type %06x flags %08x pos %7.1f %7.1f %7.1f h %5d' % (n, o, U(o + 0x2c), U(o + 0x28),
              I(o + 0x30) / 65536, I(o + 0x34) / 65536, I(o + 0x38) / 65536, H(o + 0x3e)))
    n = U(n + 0xc) & 0x1fffff
