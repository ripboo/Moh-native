"""Struct offsets that moved between two versions: python -I tools/offmap.py ref.bin other.bin [off_hex...]
Aligns the code in windows (as codediff.py) and, for every load / store / addiu whose base is not sp / gp / a lui
register, counts the pairs (reference offset -> other offset). With offsets given, prints only those."""
import struct, sys
from collections import Counter, defaultdict
ref = open(sys.argv[1], 'rb').read(); oth = open(sys.argv[2], 'rb').read()
want = set(int(x, 16) for x in sys.argv[3:])
LO, HI = 0x10000, 0x1f0000
def norm(w):
    op = w >> 26
    if op in (2, 3): return op << 26
    if op == 0x0f or op in (0x08, 0x09, 0x0a, 0x0b, 0x0d) or 0x20 <= op <= 0x2e or op in (0x32, 0x3a): return w & 0xffff0000
    return w
R = list(struct.unpack_from('<%dI' % ((HI - LO) // 4), ref, LO)); O = list(struct.unpack_from('<%dI' % ((HI - LO) // 4), oth, LO))
RN = [norm(w) for w in R]; ON = [norm(w) for w in O]
idx = {}
for i in range(len(ON) - 6): idx.setdefault(tuple(ON[i:i + 6]), []).append(i)
pairs = defaultdict(Counter)
i = 0
while i < len(RN) - 6:
    c = idx.get(tuple(RN[i:i + 6]), ())
    if RN[i] == 0 or len(c) != 1:
        i += 1; continue
    j = c[0]
    k = 0
    while i + k < len(RN) and j + k < len(ON) and RN[i + k] == ON[j + k]:
        w, x = R[i + k], O[j + k]; op = w >> 26; base = (w >> 21) & 31
        if (0x20 <= op <= 0x2e or op in (0x32, 0x3a)) and base not in (28, 29, 0):
            # skip lui-based (previous instructions load the base with lui)
            if not any((R[i + k - d] >> 26) == 0x0f and ((R[i + k - d] >> 16) & 31) == base for d in range(1, 6) if i + k - d >= 0):
                a, b = w & 0xffff, x & 0xffff
                pairs[a][b] += 1
        k += 1
    i += max(k, 1)
for a in sorted(pairs):
    if want and a not in want: continue
    tot = sum(pairs[a].values())
    print('%04x: %s' % (a, ', '.join('%04x x%d' % kv for kv in pairs[a].most_common(5))), 'of', tot)
