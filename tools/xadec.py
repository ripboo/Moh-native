"""Decode the XA ADPCM audio of a file on the disc image: xadec.py image.bin first_lba nsectors [channel] -> xa_out.npy
(float stereo at the XA rate, rate printed). Used to check the emulator's XA output (correlation with --rawaudio)."""
import sys
import numpy as np

K0 = [0, 60, 115, 98, 122]
K1 = [0, 0, -52, -55, -60]


def decode(path, lba, n, chan=None):
    f = open(path, 'rb')
    out = {0: [], 1: []}
    prev = {0: [0, 0], 1: [0, 0]}
    rate = None
    stereo = None
    for s in range(n):
        f.seek((lba + s) * 2352)
        sec = f.read(2352)
        if len(sec) < 2352:
            break
        fn, ch, sm, ci = sec[16], sec[17], sec[18], sec[19]
        if not (sm & 0x04):
            continue
        if chan is not None and ch != chan:
            continue
        st = ci & 1
        r = 18900 if ci & 4 else 37800
        bits8 = (ci >> 4) & 1
        rate, stereo = r, st
        data = sec[24:24 + 18 * 128]
        for g in range(18):
            grp = data[g * 128:(g + 1) * 128]
            for blk in range(8):
                hdr = grp[4 + blk]
                shift, filt = hdr & 15, (hdr >> 4) & 3
                c = (blk & 1) if st else 0
                p = prev[c]
                samples = []
                for i in range(28):
                    b = grp[16 + i * 4 + blk // 2]
                    nib = (b >> 4) if (blk & 1) else (b & 15)
                    v = nib - 16 if nib >= 8 else nib
                    v = (v << 12) >> shift
                    v = v + (p[0] * K0[filt] + p[1] * K1[filt] + 32) // 64
                    v = max(-32768, min(32767, v))
                    p[1], p[0] = p[0], v
                    samples.append(v)
                out[c].extend(samples)
    L = np.array(out[0], float)
    R = np.array(out[1], float) if stereo else L
    m = min(len(L), len(R))
    return np.stack([L[:m], R[:m]], 1), rate


if __name__ == '__main__':
    a, r = decode(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]) if len(sys.argv) > 4 else None)
    np.save('xa_out.npy', a)
    print('rate', r, 'samples', len(a), 'seconds', len(a) / max(r or 1, 1))
