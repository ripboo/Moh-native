"""Decode a raw SPU-ADPCM stream (.VB music of Medal of Honor) to a numpy array: vbdec.py file.vb out.npy"""
import sys
import numpy as np

K0 = [0, 60, 115, 98, 122]
K1 = [0, 0, -52, -55, -60]


def decode(d):
    n = len(d) // 16
    b = np.frombuffer(d[:n * 16], np.uint8).reshape(n, 16).astype(int)
    out = np.zeros(n * 28)
    p1 = p2 = 0
    for i in range(n):
        sh = b[i, 0] & 15
        f = min(b[i, 0] >> 4, 4)
        k0, k1 = K0[f], K1[f]
        for j in range(28):
            by = b[i, 2 + j // 2]
            nib = (by >> 4) if j & 1 else (by & 15)
            v = nib - 16 if nib >= 8 else nib
            v = (v << 12) >> sh if sh <= 12 else 0
            v = v + (p1 * k0 + p2 * k1 + 32) // 64
            v = max(-32768, min(32767, v))
            p2, p1 = p1, v
            out[i * 28 + j] = v
    return out


if __name__ == '__main__':
    np.save(sys.argv[2], decode(open(sys.argv[1], 'rb').read()))
