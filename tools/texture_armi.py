# Textures of the weapons (5 Dec: tried on the Gewehr 43, then all the weapons and the magazines): wood, metal, paint
# (olive, field grey) and bakelite made by program, 288 x 288 and seamless (they repeat along the weapon), then passed
# through ps1style.py's own method: block 18, "Pixel Art" (the average of each 18 x 18 block: Image.resize BOX to
# 16 x 16, then NEAREST back up) and its palette (quantize, MEDIANCUT). Written to textures/ (armi_*_src.png the
# source, armi_*_ps1.png the ps1style image) and to src/game/tex_armi.h (the 16 x 16 grids, which is what ps1style's
# image is, block for block, and each tile's size on the weapon). Each weapon takes them in its own colours.
#   python tools/texture_armi.py --keep --colori 16    as it is now (the sources kept: edited by hand they stay)
#   python tools/texture_armi.py --colori 16           the sources made again
#   --dither                                           the palette with Floyd-Steinberg dithering
import os, sys
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'textures')
SIZE, BLOCK = 2304, 18  # (5 Dec: 288 first - 16 x 16 squares, repeated every 8-20 cm: regular patterns on a long
                        # weapon, the Winchester's; now 128 x 128 squares of the same size, 0.4-1.6 m without repeating)
COLORS = int(sys.argv[sys.argv.index('--colori') + 1]) if '--colori' in sys.argv else 0
DITHER = '--dither' in sys.argv
rng = np.random.default_rng(43)
KX = np.fft.fftfreq(SIZE) * SIZE  # (whole waves over the image: what comes out repeats seamlessly)

def fnoise(beta, ax=1.0, ay=1.0, lo=1.0):
    # seamless random noise (no waves to see: white noise filtered, 1 / f^beta), stretched: ax > 1 long along the weapon
    # (u), ay > 1 long across it; lo: the largest feature (1: the whole image); mean 0, deviation 1
    w = rng.normal(size=(SIZE, SIZE))
    ky, kx = np.meshgrid(KX, KX, indexing='ij')
    f = np.sqrt((kx * ax) ** 2 + (ky * ay) ** 2)
    filt = np.where(f >= lo, 1.0 / np.maximum(f, 1e-9) ** beta, 0.0)
    n = np.real(np.fft.ifft2(np.fft.fft2(w) * filt))
    return (n - n.mean()) / n.std()

def tint(lum, rgb):
    base = np.array(rgb) / 255.0
    return np.clip(lum[..., None] * base[None, None, :] * 255, 0, 255)

# (5 Dec: with the whole image's waves the variation was all at 0.5-1.6 m - a part of the weapon looked plain, 6 of 255
# at most: now nothing larger than about an eighth of the image, ~10-20 cm, as the first small tiles had)
LO = 8

def wood():
    # fibres along the weapon (noise long along it, short across), their strength itself varying; a soft figure
    fib = fnoise(1.3, ax=8, lo=LO)
    figure = fnoise(2.0, lo=LO)
    dark = np.clip(fib, 0, None) ** 1.5 * (0.7 + 0.3 * np.tanh(fnoise(1.8, ax=3, lo=LO)))
    return tint(1.0 - 0.10 * dark + 0.04 * figure + 0.02 * fnoise(0.8, ax=6, lo=LO), (112, 54, 32))

def metal():
    # blued steel: mottling, faint lengthwise polishing marks, a few worn lighter patches
    mott = fnoise(1.8, lo=LO)
    lines = fnoise(1.0, ax=12, lo=LO)
    wear = np.clip(fnoise(1.6, lo=LO) - 1.7, 0, None)
    return tint(1.0 + 0.06 * mott + 0.05 * lines + 0.35 * wear, (38, 40, 43))

def paint():
    # painted steel (olive drab, field grey): an even coat, faintly mottled, small chips here and there (lighter: the
    # primer, bare metal), darker grime in patches
    mott = fnoise(1.8, lo=LO)
    chips = np.clip(fnoise(1.0, lo=2 * LO) - 2.2, 0, None)
    grime = np.clip(-fnoise(1.8, lo=LO) - 1.0, 0, None)
    return tint(1.0 + 0.05 * mott + 0.5 * chips - 0.25 * grime, (78, 84, 50))

def bakelite():
    # bakelite (grips): smooth, marbling of lighter and darker resin
    return tint(1.0 + 0.06 * fnoise(2.0, lo=LO) + 0.04 * np.tanh(2 * fnoise(1.6, lo=LO)), (92, 52, 34))

def glass():
    # the molotov's bottle glass: nearly even, faint streaks along the bottle (the glass drawn as it was blown) and a
    # few small bubbles
    streaks = fnoise(1.2, ay=6, lo=LO)
    bubbles = np.clip(fnoise(0.6, lo=4 * LO) - 2.8, 0, None)
    return tint(1.0 + 0.035 * fnoise(1.8, lo=LO) + 0.03 * streaks + 0.5 * bubbles, (52, 128, 82))

def cloth():
    # the rag: a coarse fabric, uneven threads both ways (no regular weave), dirty, darker where soaked in fuel
    threads = 0.5 * fnoise(0.9, ax=10, lo=4 * LO) + 0.5 * fnoise(0.9, ay=10, lo=4 * LO)
    soaked = np.clip(fnoise(1.9, lo=LO) - 0.3, 0, None)
    return tint(1.0 + 0.06 * threads - 0.18 * soaked + 0.04 * fnoise(1.6, lo=LO), (150, 158, 146))

def leather():
    # the camera's leatherette (body, bellows, strap): a pebbled grain - irregular pebbles (no two alike, no rows)
    # parted by darker creases (where the grain's noise crosses zero: a net of crooked lines), a faint mottling
    # (5 Dec: first finer than the blocks - ps1style's average left 4 % of it; now pebbles of 2-4 blocks)
    grain = fnoise(2.5, lo=2.5 * LO)
    crease = np.exp(-(grain / 0.35) ** 2)
    return tint(1.0 + 0.08 * np.tanh(grain) - 0.28 * crease + 0.04 * fnoise(1.8, lo=LO), (70, 70, 72))

# the tiles in order (their index is the one the weapons use) and each one's size on the weapon (metres along the
# barrel, across): the wood's grain long, the bakelite's small; the camera's leatherette 0.15 m (5 Dec: a texel
# 1.2 mm, its pebbles 2-4 texels)
TILES = (('legno', wood, 1.60, 0.64), ('metallo', metal, 0.64, 0.64), ('vernice', paint, 0.80, 0.80),
         ('bachelite', bakelite, 0.40, 0.40), ('vetro', glass, 0.40, 0.40), ('stoffa', cloth, 0.30, 0.30),
         ('pelle', leather, 0.15, 0.15))  # (the squares as before: 12.5 x 5 mm, 5, 6, 3 mm)

def ps1style(img):
    # ps1style.py's code: the block grid by BOX, then NEAREST back to the size ("Pixel Art"); with --colori its
    # palette on that image (quantize, MEDIANCUT), as it does it
    w, h = img.size
    sw, sh = max(1, (w + BLOCK - 1) // BLOCK), max(1, (h + BLOCK - 1) // BLOCK)
    small = img.resize((sw, sh), Image.Resampling.BOX)
    big = small.resize((w, h), Image.Resampling.NEAREST)
    if COLORS:
        big = big.quantize(colors=COLORS, method=Image.Quantize.MEDIANCUT,
                           dither=Image.Dither.FLOYDSTEINBERG if DITHER else Image.Dither.NONE).convert('RGB')
        # the grid read back from the blocks' centres (without dithering each block is one colour; with it, the
        # centre's texel of the dithered block)
        xs = [min(w - 1, int((i + 0.5) * w / sw)) for i in range(sw)]
        ys = [min(h - 1, int((j + 0.5) * h / sh)) for j in range(sh)]
        small = Image.fromarray(np.asarray(big)[np.ix_(ys, xs)].astype(np.uint8), 'RGB')
    return small, big

os.makedirs(OUT, exist_ok=True)
keep = '--keep' in sys.argv
grids = []
for i, (name, make, _, _) in enumerate(TILES):
    rng = np.random.default_rng(43 + i)
    src = os.path.join(OUT, f'armi_{name}_src.png')
    if not (keep and os.path.exists(src)):
        Image.fromarray(make().astype(np.uint8), 'RGB').save(src)
    small, big = ps1style(Image.open(src).convert('RGB'))
    big.save(os.path.join(OUT, f'armi_{name}_ps1.png'))
    grids.append((name, np.asarray(small)))

# the header: each tile N x N RGB, as a factor over its mean (128 = the palette's colour), so each weapon keeps the
# colours it had on average
with open(os.path.join(ROOT, 'src', 'game', 'tex_armi.h'), 'w') as f:
    n, N = len(grids), grids[0][1].shape[0]
    f.write(f'// Made by tools/texture_armi.py (ps1style.py, block {BLOCK}, {COLORS or "all"} colours): the weapons\' '
            + ', '.join(g[0] for g in grids) + ',\n// side by side; each texel its colour over the tile\'s mean x 128\n'
            '#pragma once\n')
    f.write(f'static const int ARMI_TILES = {n}, ARMI_TILE = {N};\n'
            f'static const unsigned char ARMI_DETAIL[{N} * {N * n} * 4] = {{\n')
    rows = []
    for y in range(N):
        row = []
        for name, g in grids:
            mean = g.reshape(-1, 3).astype(float).mean(0)
            for x in range(N):
                for k in range(3):
                    row.append(int(min(255, round(g[y, x, k] / mean[k] * 128))))
                row.append(255)
        rows.append(', '.join(map(str, row)))
    f.write(',\n'.join(rows) + '};\n')
    f.write('// each tile\'s size on the weapon: metres along the barrel, across\n')
    f.write(f'static const float ARMI_TILE_M[{n}][2] = {{' +
            ', '.join('{%gf, %gf}' % (a, b) for _, _, a, b in TILES) + '};\n')
print('ok:', [g[0] for g in grids])
