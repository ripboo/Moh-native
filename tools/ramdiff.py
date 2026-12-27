"""Find RAM words that change in a run: ramdiff.py dir_a dir_b frames...
Each dir holds ram_NNNNN.bin dumps (run the game with --ramdump inside it). Prints 16-bit words (signed) that are
constant in run A (reference, e.g. no button) but change monotonically in run B (button held)."""
import sys
import numpy as np

da, db = sys.argv[1], sys.argv[2]
frames = [int(f) for f in sys.argv[3:]]
def load(d):
    return np.stack([np.fromfile('%s/ram_%05d.bin' % (d, f), dtype=np.int16) for f in frames]).astype(np.int32)
A, B = load(da), load(db)
sa = (A.max(0) == A.min(0))
dB = np.diff(B, axis=0)
mono = (np.all(dB > 0, 0) | np.all(dB < 0, 0))
idx = np.nonzero(sa & mono)[0]
for i in idx[:80]:
    print('%08x' % (0x80000000 + i * 2), ' '.join('%6d' % v for v in B[:, i]), '| ref', A[0, i])
print(len(idx), 'candidates')
