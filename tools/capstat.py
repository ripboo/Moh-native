"""Statistics of a --capdump by GTE instruction: capstat.py cap.txt -> pc, vertices, z range, texture pages, prim range"""
import re
import sys
from collections import defaultdict
st = defaultdict(lambda: [0, 1e9, -1e9, set(), 1e9, -1])
for l in open(sys.argv[1]):
    idx = l.split()[0] if l.strip() else ''
    for m in re.finditer(r'\[(-?[\d.]+) (-?[\d.]+) (-?[\d.]+) @([0-9a-f]+)', l):
        z = float(m.group(3)); s = st[m.group(4)]
        s[0] += 1; s[1] = min(s[1], z); s[2] = max(s[2], z)
        s[3].add(re.search(r'tp (\w+)', l).group(1))
        if idx.isdigit(): s[4] = min(s[4], int(idx)); s[5] = max(s[5], int(idx))
for k, v in sorted(st.items()):
    print(k, v[0], 'z %.0f..%.0f' % (v[1], v[2]), 'prims %d..%d' % (v[4], v[5]), sorted(v[3])[:8])
