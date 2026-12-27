"""overlay.py mesh_dir photo_dir out_dir: each weapon model drawn from the side over the photo it was traced from
(the same px scale and fist point as in weapons.cpp): the photo, the model's solid outline in colour (40 %), the
muzzle point as a cross; and a strip of the photo alone above it"""
import sys, os
from PIL import Image, ImageDraw
mesh_dir, photo_dir, out_dir = sys.argv[1:4]
os.makedirs(out_dir, exist_ok=True)
M = {  # name: photo, metres per px, fist x / y px, dir (-1: the muzzle at the photo's right)
    'garand': ('M1_Garand.jpg', 1.107 / 790, 228, 72, -1),
    'mp40': ('MP40.jpg', 0.833 / 740, 240, 120, -1),
    'winchester': ('1200px-WinchesterM1897.jpg', 1.0 / 1180, 390, 95, -1),
    'springfield': ('Rifle_Springfield_M1903A4_with_M84_sight.jpg', 1.097 / 1990, 540, 195, -1),
    'ppk': ('WaltherPPKSuppressed.jpg', 0.155 / 318, 75, 155, -1),
    'p38': ('P38Black.jpg', 0.216 / 630, 550, 245, 1),
    'thompson': ('1200px-Tommy_m1.jpg', 0.813 / 1176, 543, 210, -1),
    'bazooka': ('1200px-M9A1_Bazooka.jpg', 1.55 / 1153, 540, 110, -1),
    # the grenades: their axis is up (y); dir 0 = the Mk 2 standing (photo x = z), 2 = the Model 24 lying, its head at
    # the photo's left (photo x = -y, photo y = the axis' height + z)
    'mk2': ('MK2_grenade_DoD.jpg', 0.059 / 270, 222, 382, 1),
    'bar': ('BAR.jpg', 1.214 / 1117, 285, 88, -1),
    # the M1911A1: its reference model drawn from the side (4 px per mm from (20, 20)), the fist at (43, 80) mm
    'm1911': ('M1911Colt.jpg', 0.210 / 673, 558, 277, 1),
    'stick_grenade': ('24-43_grenade.jpg', 0.365 / 351, 296, 50, 2),
    'sten': ('Sten.jpg', 0.762 / 1992, 650, 290, -1),
    'stg44': ('Sturmgewehr_44.jpg', 0.94 / 783, 540, 135, 1),
    'crossbow': ('Big Joe 5 new.jpg', 0.00065, 615, 1665, 1),
    'g43': ('1599px-Gew_43.jpg', 1.117 / 1568, 410, 190, -1),
    'panzerfaust': ('Panzerfaust.jpg', 0.80 / 1510, 1043, 226, -1),
}
only = sys.argv[4:]  # (names: only those)
for name, (photo, s, x0, y0, d) in M.items():
    if only and name not in only: continue
    im = Image.open(os.path.join(photo_dir, photo)).convert('RGB')
    k = max(1, round(1400 / im.width))
    W, H = im.width * k, im.height * k
    base = im.resize((W, H), Image.LANCZOS)
    layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    dr = ImageDraw.Draw(layer)
    verts, muzzle = [], None
    for line in open(os.path.join(mesh_dir, name + '.txt')):
        p = line.split()
        if p[0] == 'muzzle': muzzle = (float(p[1]), float(p[2])); continue
        x, y, z = float(p[0]), float(p[1]), float(p[2])
        if d == 2: verts.append(((x0 - y / s) * k, (y0 + z / s) * k))
        else: verts.append(((x0 + z / (d * s)) * k, (y0 - y / s) * k))
    for i in range(0, len(verts) - 2, 3):
        dr.polygon(verts[i:i + 3], fill=(0, 220, 255, 255))
    a = layer.split()[3].point(lambda v: 105 if v else 0)
    tint = Image.new('RGB', (W, H), (0, 200, 255))
    over = Image.composite(tint, base, a)
    # the model's outline: the edge of its silhouette, drawn solid
    sil = layer.split()[3].point(lambda v: 255 if v else 0)
    edge = Image.new('L', (W, H), 0)
    px, ex = sil.load(), edge.load()
    for yy in range(1, H - 1):
        for xx in range(1, W - 1):
            if px[xx, yy] and not (px[xx - 1, yy] and px[xx + 1, yy] and px[xx, yy - 1] and px[xx, yy + 1]): ex[xx, yy] = 255
    over.paste((255, 40, 200), mask=edge)
    if muzzle and d != 2 and name != 'mk2':
        mx, my = (x0 + muzzle[1] / (d * s)) * k, (y0 - muzzle[0] / s) * k
        o = ImageDraw.Draw(over)
        o.line([(mx - 12, my), (mx + 12, my)], fill=(255, 0, 0), width=2)
        o.line([(mx, my - 12), (mx, my + 12)], fill=(255, 0, 0), width=2)
    fx, fy = x0 * k, y0 * k
    o = ImageDraw.Draw(over)
    o.ellipse([fx - 6, fy - 6, fx + 6, fy + 6], outline=(255, 255, 0), width=2)
    out = Image.new('RGB', (W, H * 2 + 6), (255, 255, 255))
    out.paste(base, (0, 0))
    out.paste(over, (0, H + 6))
    out.save(os.path.join(out_dir, 'sovrapposizione_%s.png' % name))
    print(name, W, H)
