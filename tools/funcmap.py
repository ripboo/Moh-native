"""Map instructions between two versions of a program function by function (for addresses addrmap.py scores badly).

usage: python -I tools/funcmap.py ref_ram.bin other_ram.bin [-v] addr [addr...]
For each reference address: the function containing it (from its `addiu sp, sp, -N` back to the `jr ra` after it), the
same function in the other program (every instruction of the function votes, through windows of normalized
instructions, for where the function starts there), then the two functions aligned instruction by instruction
(difflib on normalized instructions): the address that matches. -v prints the two functions side by side around it.
"""
import difflib
import os
import struct
import sys
from collections import Counter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mips import Ins, disasm  # noqa: E402

args = [a for a in sys.argv[1:] if a != '-v']
verbose = '-v' in sys.argv
ref = open(args[0], 'rb').read()
oth = open(args[1], 'rb').read()
CODE_LO, CODE_HI = 0x10000, 0x1f0000


def norm(w):
    op = w >> 26
    if op in (2, 3):
        return op << 26
    if op == 0x0f or op in (0x08, 0x09, 0x0a, 0x0b, 0x0d) or 0x20 <= op <= 0x2e or op in (0x32, 0x3a):
        return w & 0xffff0000
    return w


R = list(struct.unpack_from('<%dI' % ((CODE_HI - CODE_LO) // 4), ref, CODE_LO))
O = list(struct.unpack_from('<%dI' % ((CODE_HI - CODE_LO) // 4), oth, CODE_LO))
RN = [norm(w) for w in R]
ON = [norm(w) for w in O]
idx = {}
for i in range(len(ON) - 4):
    idx.setdefault(tuple(ON[i:i + 4]), []).append(i)


def is_frame(w):  # addiu sp, sp, -N
    return (w >> 16) == 0x27bd and (w & 0x8000)


def bounds(W, i):
    s = i
    while s > 0 and not is_frame(W[s]):
        if W[s] == 0x03e00008 and s < i - 1:  # jr ra of the previous function
            s += 2
            break
        s -= 1
    e = i
    while e < len(W) - 2 and W[e] != 0x03e00008:
        e += 1
    # functions with several returns: go on while the next instruction is not a new frame
    while e + 2 < len(W) and not is_frame(W[e + 2]) and W[e + 2] != 0 and e - s < 3000:
        n = e + 2
        while n < len(W) - 2 and W[n] != 0x03e00008 and not is_frame(W[n]):
            n += 1
        if is_frame(W[n]):
            break
        e = n
    return s, e + 2


def find_func(s, e):
    votes = Counter()
    for k in range(s, e - 4):
        key = tuple(RN[k:k + 4])
        c = idx.get(key, ())
        if len(c) > 6:
            continue
        for j in c:
            votes[j - (k - s)] += 1
    return votes.most_common(3)


for a in args[2:]:
    addr = int(a, 16)
    i = ((addr & 0x1fffff) - CODE_LO) // 4
    s, e = bounds(R, i)
    v = find_func(s, e)
    if not v:
        print('%08x: function %08x..%08x not found' % (addr, 0x80000000 + CODE_LO + 4 * s, 0x80000000 + CODE_LO + 4 * e))
        continue
    os_ = v[0][0]
    os2, oe = bounds(O, os_ + 1)
    oe = max(oe, os_ + (e - s) + 8)
    os_ = min(os_, os2) if abs(os2 - os_) < 4 else os_
    sm = difflib.SequenceMatcher(None, RN[s:e], ON[os_:oe], autojunk=False)
    res = None
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if i1 <= i - s < i2:
            if tag == 'equal' or (tag == 'replace' and i2 - i1 == j2 - j1):
                res = (os_ + j1 + (i - s - i1), tag)
            else:
                res = (os_ + j1, tag)
    oa = 0x80000000 + CODE_LO + 4 * res[0]
    same = R[i] == O[res[0]]
    print('%08x -> %08x  [%s%s] function %08x (%d ins) -> %08x, votes %s, ratio %.2f' % (
        addr, oa, res[1], ', same word' if same else '', 0x80000000 + CODE_LO + 4 * s, e - s,
        0x80000000 + CODE_LO + 4 * os_, v[0][1], sm.ratio()))
    if verbose:
        for k in range(-6, 7):
            ra, ob = i + k, res[0] + k
            print('   %08x %-34s | %08x %s' % (0x80000000 + CODE_LO + 4 * ra, disasm(Ins(0x80000000 + CODE_LO + 4 * ra, R[ra])),
                                           0x80000000 + CODE_LO + 4 * ob, disasm(Ins(0x80000000 + CODE_LO + 4 * ob, O[ob]))))
