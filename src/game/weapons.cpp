#include <chrono>
// VR weapon models, built from measures (see weapons.h). Frame of vrhands::PistolModel: metres, -Z along the barrel,
// +Y up, origin at the fist. One small palette texture: each face samples one colour.
#include "weapons.h"
#include "tex_armi.h"  // (tools/texture_armi.py: wood, metal, paint, bakelite, through ps1style.py)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace weapons {
namespace {

enum Col { WOOD, WOOD_DARK, METAL, METAL_LIGHT, OLIVE, OLIVE_DARK, LEVER, BAKELITE, COVER, PAPER, INK, EMBLEM, PHOTO, WOOD_LIGHT, FIELD_GREY, GRIP_BLACK, NCOL };
const unsigned char PALETTE[NCOL][3] = {
    {118, 60, 34}, {88, 44, 24}, {40, 41, 44}, {72, 73, 78}, {78, 84, 50}, {56, 61, 36}, {120, 112, 78}, {38, 30, 26},
    {168, 138, 94}, {188, 160, 116}, {62, 46, 34}, {52, 40, 30}, {118, 116, 110}, {170, 128, 82}, {74, 82, 64},
    {21, 20, 20}};
constexpr int TW = 16, TH = 1;

struct Builder {
    std::vector<float> mesh;
    // polygon reduction (5 Dec, a try on the G43): the sides of every round part (bars, tubes, discs, rings, bodies
    // of revolution) and the steps of the rounded edges times lod, each kept to a least (a bar at least 6 sides)
    float lod = 1.0f;
    float bevel_min = 0;  // (with lod < 1) bevels narrower than this (metres) left out
    int S(int n, int least) const { return n <= least ? n : std::max(least, (int)lroundf(n * lod)); }
    void tri(const float a[3], const float b[3], const float c[3], const float out[3], int col) {
        float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l < 1e-9f) return;
        if (n[0] * out[0] + n[1] * out[1] + n[2] * out[2] < 0) l = -l;  // the normal faces out
        const float *v[3] = {a, b, c};
        for (int k = 0; k < 3; k++) {
            mesh.insert(mesh.end(), {v[k][0], v[k][1], v[k][2], n[0] / l, n[1] / l, n[2] / l, (col + 0.5f) / TW, 0.5f});
        }
    }
    void quad(const float a[3], const float b[3], const float c[3], const float d[3], const float centre[3], int col) {
        float fc[3], out[3];
        for (int i = 0; i < 3; i++) fc[i] = (a[i] + b[i] + c[i] + d[i]) / 4, out[i] = fc[i] - centre[i];
        tri(a, b, c, out, col);
        tri(a, c, d, out, col);
    }
    // A block along z (z0 behind, z1 ahead: z1 < z0), its top / bottom (y) and half width at each end
    void block(float z0, float z1, float t0, float b0, float t1, float b1, float hw0, float hw1, int col, float xc = 0) {
        float p[8][3] = {{xc - hw0, t0, z0}, {xc + hw0, t0, z0}, {xc + hw0, b0, z0}, {xc - hw0, b0, z0},
                         {xc - hw1, t1, z1}, {xc + hw1, t1, z1}, {xc + hw1, b1, z1}, {xc - hw1, b1, z1}};
        float c[3] = {xc, (t0 + b0 + t1 + b1) / 4, (z0 + z1) / 2};
        quad(p[0], p[1], p[2], p[3], c, col);  // back
        quad(p[4], p[5], p[6], p[7], c, col);  // front
        quad(p[0], p[1], p[5], p[4], c, col);  // top
        quad(p[3], p[2], p[6], p[7], c, col);  // bottom
        quad(p[0], p[3], p[7], p[4], c, col);  // left
        quad(p[1], p[2], p[6], p[5], c, col);  // right
    }
    // Any six-faced body: its corners in the order of block's (back face top-left, top-right, bottom-right,
    // bottom-left, then the front face the same)
    void hexa(const float p[8][3], int col) {
        float c[3] = {0, 0, 0};
        for (int i = 0; i < 8; i++)
            for (int k = 0; k < 3; k++) c[k] += p[i][k] / 8;
        quad(p[0], p[1], p[2], p[3], c, col);
        quad(p[4], p[5], p[6], p[7], c, col);
        quad(p[0], p[1], p[5], p[4], c, col);
        quad(p[3], p[2], p[6], p[7], c, col);
        quad(p[0], p[3], p[7], p[4], c, col);
        quad(p[1], p[2], p[6], p[5], c, col);
    }
    // A round bar along z, centre height y, radius r
    void bar(float z0, float z1, float y, float r, int col, int sides = 8) {
        sides = S(sides, 6);
        for (int i = 0; i < sides; i++) {
            float a0 = 6.2831853f * i / sides, a1 = 6.2831853f * (i + 1) / sides;
            float p0[3] = {r * cosf(a0), y + r * sinf(a0), z0}, p1[3] = {r * cosf(a1), y + r * sinf(a1), z0};
            float q0[3] = {p0[0], p0[1], z1}, q1[3] = {p1[0], p1[1], z1};
            float c[3] = {0, y, (z0 + z1) / 2};
            quad(p0, p1, q1, q0, c, col);
            float cb[3] = {0, y, z0}, cf[3] = {0, y, z1}, ob[3] = {0, 0, 1}, of[3] = {0, 0, -1};
            if (z1 < z0) ob[2] = 1, of[2] = -1; else ob[2] = -1, of[2] = 1;
            tri(cb, p0, p1, ob, col);
            tri(cf, q0, q1, of, col);
        }
    }
    // A round tube along z (from z0 to z1, z1 < z0 ahead) with grooves cut into its wall: each cut a range of z (zb
    // behind, zf ahead) and of angle about the tube's axis (radians: 0 at +x, +pi/2 up), depth metres; the groove's
    // floor and walls in fcol
    struct Cut { float zb, zf, a0, a1, depth; };
    void tube_cut(float z0, float z1, float y, float r, int col, int fcol, const std::vector<Cut> &cuts, int sides = 36,
                  bool caps = false) {
        sides = S(sides, 8);
        if (caps)  // its two ends closed (a wider tube's end shows round a narrower one)
            for (int i = 0; i < sides; i++) {
                float a0 = 6.2831853f * i / sides, a1 = 6.2831853f * (i + 1) / sides;
                for (float z : {z0, z1}) {
                    float c[3] = {0, y, z}, p0[3] = {r * cosf(a0), y + r * sinf(a0), z}, p1[3] = {r * cosf(a1), y + r * sinf(a1), z};
                    float n[3] = {0, 0, (z == std::max(z0, z1)) ? 1.0f : -1.0f};
                    tri(c, p0, p1, n, col);
                }
            }
        std::vector<float> as, zs = {z0, z1};
        for (int i = 0; i <= sides; i++) as.push_back(6.2831853f * i / sides - 3.1415927f);
        for (const Cut &c : cuts) as.push_back(c.a0), as.push_back(c.a1), zs.push_back(c.zb), zs.push_back(c.zf);
        std::sort(as.begin(), as.end()), std::sort(zs.begin(), zs.end());
        as.erase(std::unique(as.begin(), as.end(), [](float a, float b) { return fabsf(a - b) < 1e-4f; }), as.end());
        zs.erase(std::unique(zs.begin(), zs.end(), [](float a, float b) { return fabsf(a - b) < 1e-5f; }), zs.end());
        const float zlo = std::min(z0, z1), zhi = std::max(z0, z1);
        auto depth = [&](float a, float z) {
            for (const Cut &c : cuts)
                if (a > c.a0 && a < c.a1 && z < std::max(c.zb, c.zf) && z > std::min(c.zb, c.zf)) return c.depth;
            return 0.0f;
        };
        auto P = [&](float a, float rr, float z, float *o) { o[0] = rr * cosf(a), o[1] = y + rr * sinf(a), o[2] = z; };
        for (size_t j = 0; j + 1 < zs.size(); j++) {
            float za = zs[j], zb = zs[j + 1];
            if (za < zlo - 1e-6f || zb > zhi + 1e-6f) continue;
            float zm = (za + zb) / 2;
            for (size_t i = 0; i + 1 < as.size(); i++) {
                float a0 = as[i], a1 = as[i + 1], am = (a0 + a1) / 2;
                float d = depth(am, zm), rr = r - d;
                float p0[3], p1[3], p2[3], p3[3], c[3] = {0, y, zm};
                P(a0, rr, za, p0), P(a1, rr, za, p1), P(a1, rr, zb, p2), P(a0, rr, zb, p3);
                quad(p0, p1, p2, p3, c, d > 0 ? fcol : col);
                if (d <= 0) continue;
                // the groove's walls where the next cell (round the tube, along it) is not cut so deep
                float an = (i + 2 < as.size()) ? (as[i + 1] + as[i + 2]) / 2 : am + 0.1f, ap = i > 0 ? (as[i - 1] + as[i]) / 2 : am - 0.1f;
                for (int sd = 0; sd < 2; sd++) {
                    float aw = sd ? a1 : a0, ao = sd ? an : ap;
                    if (depth(ao, zm) >= d) continue;
                    float w0[3], w1[3], w2[3], w3[3], wc[3];
                    P(aw, r, za, w0), P(aw, rr, za, w1), P(aw, rr, zb, w2), P(aw, r, zb, w3);
                    P(am + (sd ? -0.3f : 0.3f), r - d * 0.5f, zm, wc);  // (seen from inside the groove)
                    float out[3] = {2 * (w0[0] + w2[0]) / 2 - wc[0], 2 * (w0[1] + w2[1]) / 2 - wc[1], 2 * (w0[2] + w2[2]) / 2 - wc[2]};
                    quad(w0, w1, w2, w3, out, fcol);
                }
                for (int sd = 0; sd < 2; sd++) {
                    float zw = sd ? zb : za, zo = sd ? (j + 2 < zs.size() ? (zs[j + 1] + zs[j + 2]) / 2 : zb + 1) : (j > 0 ? (zs[j - 1] + zs[j]) / 2 : za - 1);
                    if (depth(am, zo) >= d) continue;
                    float w0[3], w1[3], w2[3], w3[3];
                    P(a0, r, zw, w0), P(a1, r, zw, w1), P(a1, rr, zw, w2), P(a0, rr, zw, w3);
                    float out[3] = {(w0[0] + w2[0]) / 2, (w0[1] + w2[1]) / 2, zw + (sd ? 1.0f : -1.0f)};  // (the solid side)
                    quad(w0, w1, w2, w3, out, fcol);
                }
            }
        }
    }
    // A body of revolution round y: profile (radius, height) from bottom to top
    void lathe(const std::vector<std::pair<float, float>> &prof, float yc, int col, int sides = 14) {
        sides = S(sides, 6);
        for (size_t j = 0; j + 1 < prof.size(); j++)
            for (int i = 0; i < sides; i++) {
                float a0 = 6.2831853f * i / sides, a1 = 6.2831853f * (i + 1) / sides;
                float r0 = prof[j].first, y0 = prof[j].second + yc, r1 = prof[j + 1].first, y1 = prof[j + 1].second + yc;
                float p00[3] = {r0 * cosf(a0), y0, r0 * sinf(a0)}, p01[3] = {r0 * cosf(a1), y0, r0 * sinf(a1)};
                float p10[3] = {r1 * cosf(a0), y1, r1 * sinf(a0)}, p11[3] = {r1 * cosf(a1), y1, r1 * sinf(a1)};
                float am = (a0 + a1) / 2, out[3] = {cosf(am), 0, sinf(am)};
                if (r0 < 1e-4f) out[1] = -1;
                if (r1 < 1e-4f) out[1] = 1;
                tri(p00, p01, p11, out, col);
                tri(p00, p11, p10, out, col);
            }
    }
};

// Parts traced on a side photo: x / y px (y down) -> the model frame (z along the barrel, y up), the fist at (x0, y0);
// dir -1 when the muzzle is at the photo's right (z decreases towards it), +1 when at its left.
struct Outline {
    Builder &b;
    float s, x0, y0, dir;
    float Z(float x) const { return dir * (x - x0) * s; }
    float Y(float y) const { return -(y - y0) * s; }
    // a convex outline (px, in order round it) made solid from xc - hw to xc + hw, its edges bevelled by ch (metres):
    // the faces at +-hw are the outline drawn in by ch (each side moved in by ch), joined to the full outline at
    // +-(hw - ch)
    void prism(std::initializer_list<std::pair<float, float>> px, float xc, float hw, float ch, int col) {
        std::vector<std::pair<float, float>> v(px);
        prism_v(v, xc, hw, ch, col);
    }
    void prism_v(const std::vector<std::pair<float, float>> &px, float xc, float hw, float r, int col, int layers = 1,
                 const std::vector<int> &flat = {}, const std::vector<float> &fac = {}) {
        std::vector<std::pair<float, float>> o;  // (z, y)
        float cz = 0, cy = 0;
        for (auto &q : px) o.push_back({Z(q.first), Y(q.second)}), cz += Z(q.first), cy += Y(q.second);
        cz /= o.size(), cy /= o.size();
        const size_t n = o.size();
        // the outline drawn in by d: every side moved in by d along its normal (corners where the moved sides meet)
        float area = 0;
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            area += o[i].first * o[j].second - o[j].first * o[i].second;
        }
        const float sg = area > 0 ? 1.0f : -1.0f;
        // side i (vertex i to i + 1) moved in by d, or kept where it is when it is a joint with the next piece
        std::vector<float> nz(n), ny(n), keep(n, 1.0f);
        for (size_t i = 0; i < n && i < fac.size(); i++) keep[i] = fac[i];
        for (int f : flat)
            if (f >= 0 && (size_t)f < n) keep[(size_t)f] = 0;
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            float dz = o[j].first - o[i].first, dy = o[j].second - o[i].second, l = sqrtf(dz * dz + dy * dy);
            nz[i] = l > 1e-9f ? -dy / l * sg : 0, ny[i] = l > 1e-9f ? dz / l * sg : 0;  // towards the inside
        }
        auto inset = [&](float d) {
            std::vector<std::pair<float, float>> v(n);
            for (size_t i = 0; i < n; i++) {
                size_t ip = (i + n - 1) % n;
                float d1 = d * keep[ip], d2 = d * keep[i];
                float az = nz[ip], ay = ny[ip], bz = nz[i], by = ny[i];
                if (az == 0 && ay == 0) az = bz, ay = by;
                if (bz == 0 && by == 0) bz = az, by = ay;
                // the two moved lines: a . p = a . o + d1, b . p = b . o + d2
                float c1 = az * o[i].first + ay * o[i].second + d1, c2 = bz * o[i].first + by * o[i].second + d2;
                float det = az * by - ay * bz;
                float vz, vy;
                if (fabsf(det) > 0.2f) {
                    vz = (c1 * by - c2 * ay) / det, vy = (az * c2 - bz * c1) / det;
                } else {  // (nearly) straight on: along the two normals
                    vz = o[i].first + (az * d1 + bz * d2) * 0.5f, vy = o[i].second + (ay * d1 + by * d2) * 0.5f;
                    if (d1 == 0 || d2 == 0) vz = o[i].first + (az * d1 + bz * d2), vy = o[i].second + (ay * d1 + by * d2);
                }
                float mz = vz - o[i].first, my = vy - o[i].second, lim = 3.0f * d + 1e-6f;
                float ml = sqrtf(mz * mz + my * my);
                if (ml > lim) vz = o[i].first + mz * lim / ml, vy = o[i].second + my * lim / ml;
                v[i] = {vz, vy};
            }
            return v;
        };
        // the layers round the edge: at angle a (0 .. 90 degrees) the outline drawn in by r (1 - cos a), at the half
        // width hw - r + r sin a (one layer: a plain bevel of r)
        // (reduced: a bevel under b.bevel_min metres, too small to see, left out - its ring of faces)
        if (b.lod < 1 && r < b.bevel_min) r = 0;
        if (r <= 0) layers = 0;
        layers = b.S(layers, 1);
        std::vector<std::vector<std::pair<float, float>>> L;
        std::vector<float> X;
        for (int k = 0; k <= layers; k++) {
            float a = layers ? 1.5707963f * k / layers : 0;
            L.push_back(k ? inset(r * (1 - cosf(a))) : o);
            X.push_back(hw - r + r * sinf(a));
        }
        float c[3] = {xc, cy, cz};
        for (int sd = -1; sd <= 1; sd += 2) {
            float out[3] = {(float)sd, 0, 0};
            const auto &cap = L.back();
            float xf = xc + sd * X.back();
            for (size_t i = 1; i + 1 < n; i++) {
                float p0[3] = {xf, cap[0].second, cap[0].first}, p1[3] = {xf, cap[i].second, cap[i].first},
                      p2[3] = {xf, cap[i + 1].second, cap[i + 1].first};
                b.tri(p0, p1, p2, out, col);
            }
            for (int k = 0; k < layers; k++)
                for (size_t i = 0; i < n; i++) {
                    size_t j = (i + 1) % n;
                    const auto &A = L[k + 1], &B = L[k];
                    float xa = xc + sd * X[k + 1], xb = xc + sd * X[k];
                    float a0[3] = {xa, A[i].second, A[i].first}, a1[3] = {xa, A[j].second, A[j].first},
                          b1[3] = {xb, B[j].second, B[j].first}, b0[3] = {xb, B[i].second, B[i].first};
                    b.quad(a0, a1, b1, b0, c, col);
                }
        }
        float wo = X[0];
        for (size_t i = 0; i < n; i++) {
            size_t j = (i + 1) % n;
            float a0[3] = {xc - wo, o[i].second, o[i].first}, a1[3] = {xc - wo, o[j].second, o[j].first},
                  b1[3] = {xc + wo, o[j].second, o[j].first}, b0[3] = {xc + wo, o[i].second, o[i].first};
            b.quad(a0, a1, b1, b0, c, col);
        }
    }
    // the same with its edges rounded (radius r, metres: up to the half width - a wooden stock's section is flat at
    // the sides and round above and below, as a real one: the M1 Garand's reference model, ~2 cm of 4)
    // a prism whose sides are bevelled each by its own share of ch (fac: one per side, side i from vertex i to i + 1;
    // 1 = a 45-degree bevel of ch, 0 = none, between: steeper) - a pistol's slide: wide bevels along its top, small ones
    // below
    void eprism(std::initializer_list<std::pair<float, float>> px, float xc, float hw, float ch, int col,
                std::initializer_list<float> fac) {
        std::vector<std::pair<float, float>> v(px);
        prism_v(v, xc, hw, ch, col, 1, {}, std::vector<float>(fac));
    }
    // rounded, each side by its own share of r (fac, as eprism's): a slide round along its top only
    void rprism_f(std::initializer_list<std::pair<float, float>> px, float xc, float hw, float r, int col,
                  std::initializer_list<float> fac) {
        std::vector<std::pair<float, float>> v(px);
        prism_v(v, xc, hw, std::min(r, hw), col, 4, {}, std::vector<float>(fac));
    }
    // flat: the sides (side i: from vertex i to i + 1) that are joints with the next piece or a band: kept straight
    // there, so one piece's rounded section runs on into the next one's without a pinch
    void rprism(std::initializer_list<std::pair<float, float>> px, float xc, float hw, float r, int col,
                std::initializer_list<int> flat = {}) {
        std::vector<std::pair<float, float>> v(px);
        prism_v(v, xc, hw, std::min(r, hw), col, 5, std::vector<int>(flat));
    }
    // a bent strip along a line of points (px), w0 px wide at the start to w1 at the end, as overlapping pieces
    void strip(const std::vector<std::pair<float, float>> &pts, float w0, float w1, float xc, float hw, int col) {
        for (size_t i = 0; i + 1 < pts.size(); i++) {
            float xa = pts[i].first, ya = pts[i].second, xb = pts[i + 1].first, yb = pts[i + 1].second;
            float dx = xb - xa, dy = yb - ya, l = sqrtf(dx * dx + dy * dy);
            float nx = -dy / l, ny = dx / l;
            float wa = (w0 + (w1 - w0) * i / (pts.size() - 1)) / 2, wb = (w0 + (w1 - w0) * (i + 1) / (pts.size() - 1)) / 2;
            float ex = dx / l * 0.8f, ey = dy / l * 0.8f;
            prism({{xa - ex + nx * wa, ya - ey + ny * wa}, {xb + ex + nx * wb, yb + ey + ny * wb},
                   {xb + ex - nx * wb, yb + ey - ny * wb}, {xa - ex - nx * wa, ya - ey - ny * wa}},
                  xc, hw, 0.0006f, col);
        }
    }
    // a ring of pieces round (cx, cy) px, radii rx / ry px, t px thick, from angle d0 to d1 (degrees, y down)
    void ring(float cx, float cy, float rx, float ry, float t, float d0, float d1, int segs, float xc, float hw, float ch,
              int col) {
        segs = b.S(segs, std::max(2, (int)fabsf(d1 - d0) / 60));
        for (int i = 0; i < segs; i++) {
            float a0 = (d0 + (d1 - d0) * i / segs) * 0.0174533f, a1 = (d0 + (d1 - d0) * (i + 1) / segs) * 0.0174533f;
            prism({{cx + rx * cosf(a0), cy + ry * sinf(a0)}, {cx + (rx + t) * cosf(a0), cy + (ry + t) * sinf(a0)},
                   {cx + (rx + t) * cosf(a1), cy + (ry + t) * sinf(a1)}, {cx + rx * cosf(a1), cy + ry * sinf(a1)}},
                  xc, hw, ch, col);
        }
    }
    // a flat plate (a convex outline, px) with a round hole through it (centre, radius px; inside the outline), from
    // xc - hw to xc + hw: pieces round the hole out to the outline
    void holed(const std::vector<std::pair<float, float>> &poly, float cx, float cy, float rad, float xc, float hw, int col,
               int segs = 28) {
        segs = b.S(segs, 8);
        auto edge = [&](float a, float &ex, float &ey) {  // where the ray from the centre at angle a leaves the outline
            float dx = cosf(a), dy = sinf(a), best = 1e9f;
            for (size_t i = 0; i < poly.size(); i++) {
                auto p = poly[i], q = poly[(i + 1) % poly.size()];
                float sx = q.first - p.first, sy = q.second - p.second, den = dx * sy - dy * sx;
                if (fabsf(den) < 1e-9f) continue;
                float t = ((p.first - cx) * sy - (p.second - cy) * sx) / den, u = ((p.first - cx) * dy - (p.second - cy) * dx) / den;
                if (t > 0 && u >= -1e-4f && u <= 1 + 1e-4f) best = std::min(best, t);
            }
            ex = cx + dx * best, ey = cy + dy * best;
        };
        for (int i = 0; i < segs; i++) {
            float a0 = 6.2831853f * i / segs, a1 = 6.2831853f * (i + 1) / segs;
            float ox0, oy0, ox1, oy1;
            edge(a0, ox0, oy0), edge(a1, ox1, oy1);
            float ix0 = cx + rad * cosf(a0), iy0 = cy + rad * sinf(a0), ix1 = cx + rad * cosf(a1), iy1 = cy + rad * sinf(a1);
            float pts[4][2] = {{ix0, iy0}, {ix1, iy1}, {ox1, oy1}, {ox0, oy0}};
            float p[8][3];
            for (int k = 0; k < 4; k++)
                for (int sd = 0; sd < 2; sd++) {
                    float *v = p[sd * 4 + k];
                    v[0] = xc + (sd ? -hw : hw), v[1] = Y(pts[k][1]), v[2] = Z(pts[k][0]);
                }
            b.hexa(p, col);
        }
    }
    // a round knob or screw head standing out of a side: a disc (px radius) facing x
    void disc(float cx, float cy, float r, float xc, float hw, int col, int segs = 10) {
        segs = b.S(segs, 6);
        std::vector<std::pair<float, float>> v;
        for (int i = 0; i < segs; i++) v.push_back({cx + r * cosf(6.2831853f * i / segs), cy + r * sinf(6.2831853f * i / segs)});
        prism_v(v, xc, hw, std::min(hw * 0.6f, r * s * 0.3f), col);
    }
};

// A model's own colours over the shared palette: each weapon's from the game's own first-person model (the average
// texel of each part's texture, as the game's model shows it: the arm and hand left out), so the hand holds the
// weapon in the colours of the 2D game. Parts the game's model does not show (hidden by its hand, or seen only from
// the front) keep the palette's.
struct Recol { int col; unsigned char r, g, b; };
std::vector<unsigned char> palette_texture(std::initializer_list<Recol> own = {}) {
    std::vector<unsigned char> t(TW * TH * 4, 255);
    for (int i = 0; i < NCOL; i++)
        for (int k = 0; k < 3; k++) t[i * 4 + k] = PALETTE[i][k];
    // the game lights its weapon white (on screen the parts keep the texture's hue), the VR hand's light is cooler
    // (a face towards it: red 1, green 1.03, blue 1.18): taken out, else a greyish red wood (the Garand's) turned violet
    for (const Recol &c : own)
        t[c.col * 4] = c.r, t[c.col * 4 + 1] = (unsigned char)(c.g / 1.03f + 0.5f),
                     t[c.col * 4 + 2] = (unsigned char)(c.b / 1.18f + 0.5f);
    return t;
}

// The textures over the palette's colours (5 Dec: tried on the G43, then every weapon): wood, metal, paint (olive,
// field grey) and bakelite (tools/texture_armi.py, through ps1style.py: block 18, 16 colours), each in the weapon's own
// colours; ink, paper, covers, photos and the levers' yellow stay flat. PSXVR_NO_DETAIL=1: none (to compare).
void add_detail(vrhands::PistolModel &m) {
    if (getenv("PSXVR_NO_DETAIL")) return;
    m.detail = ARMI_DETAIL, m.detail_n = ARMI_TILES, m.detail_px = ARMI_TILE;
    vrhands::set_detail_atlas(ARMI_DETAIL, ARMI_TILES, ARMI_TILE, ARMI_TILE_M);  // (the magazines' too)
    for (int c : {WOOD, WOOD_DARK, WOOD_LIGHT}) m.slot_tile[c] = 0;
    for (int c : {METAL, METAL_LIGHT}) m.slot_tile[c] = 1;
    for (int c : {OLIVE, OLIVE_DARK, FIELD_GREY}) m.slot_tile[c] = 2;
    for (int c : {BAKELITE, GRIP_BLACK}) m.slot_tile[c] = 3;
    for (int k = 0; k < ARMI_TILES && k < 8; k++) m.tile_m[k][0] = ARMI_TILE_M[k][0], m.tile_m[k][1] = ARMI_TILE_M[k][1];
}

// the spent case of a weapon: where it leaves (model frame, metres), which way, its radius / length, colour
void eject(vrhands::PistolModel &m, float x, float y, float z, float dx, float dy, float dz, float r, float len,
           unsigned rgb = 0xb5913c) {
    m.eject[0] = x, m.eject[1] = y, m.eject[2] = z, m.eject_dir[0] = dx, m.eject_dir[1] = dy, m.eject_dir[2] = dz;
    m.case_r = r, m.case_len = len, m.case_rgb = rgb;
}
// a pistol's magazine well: the bottom of the well and a point up the grip (model frame), the magazine's size
void magwell(vrhands::PistolModel &m, float y0, float z0, float y1, float z1, float len, float depth, float width, float x = 0) {
    float dy = y1 - y0, dz = z1 - z0, l = sqrtf(dy * dy + dz * dz);
    m.mag = true, m.mag_base[0] = x, m.mag_base[1] = y0, m.mag_base[2] = z0;
    m.mag_axis[0] = 0, m.mag_axis[1] = dy / l, m.mag_axis[2] = dz / l;
    m.mag_len = len, m.mag_depth = depth, m.mag_width = width;
}
}  // namespace

// M1 Garand, from a side photo of the rifle (M1_Garand.jpg, its right side, the muzzle at the right: 790 px = 1.107 m):
// x px from the butt, y px from the top. The fist holds the wrist of the stock (x 228, y 72); the other hand the
// fore-end. Each part is its outline traced on the photo, made solid with bevelled edges (Outline, as the P38's).
const vrhands::PistolModel *garand() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 1.107f / 790.0f, 228, 72, -1};
    const float s = t.s, RIGHT = 1.0f, RCV = 0.0145f;
    // the stock: the butt (its steel plate behind), the wrist down to the trigger guard, the long middle under the
    // receiver and the fore-end; the rear sling swivel under the butt
    t.prism({{2, 64}, {8, 64}, {10, 152}, {3, 153}}, 0, 0.0205f, 0.0020f, METAL);
    t.rprism({{7, 64}, {155, 60}, {166, 62}, {166, 112}, {100, 123}, {57, 137}, {9, 152}}, 0, 0.0210f, 0.0175f, WOOD,
             {2, 6});
    t.rprism({{176, 115}, {162, 113}, {162, 61}, {178, 65}, {195, 56}, {210, 50}, {226, 47}, {226, 88}, {207, 90}, {197, 97},
             {187, 107}},
            0, 0.0165f, 0.0140f, WOOD, {1, 6});
    t.rprism({{222, 46}, {545, 40}, {545, 66}, {450, 77}, {350, 86}, {263, 84}, {224, 88}}, 0, 0.0195f, 0.0130f, WOOD,
             {1, 6});
    t.ring(63, 146, 6, 4, 2.5f, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    // the receiver, its rear sight (the housing and the two knobs), the ejection opening and the bolt on the right
    t.prism({{218, 36}, {225, 31}, {372, 29}, {378, 33}, {378, 47}, {218, 48}}, 0, RCV, 0.0030f, METAL);
    t.prism({{249, 33}, {255, 19}, {272, 19}, {283, 33}}, 0, 0.0100f, 0.0020f, METAL);
    for (float sd : {-1.0f, 1.0f}) t.disc(262, 25, 6.5f, sd * 0.0125f, 0.0030f, METAL_LIGHT);
    t.prism({{259, 15}, {266, 15}, {266, 20}, {259, 20}}, 0, 0.0040f, 0.0010f, METAL);  // the aperture's top
    t.prism({{278, 31}, {300, 31}, {300, 38}, {278, 38}}, RIGHT * (RCV + 0.0001f), 0.0004f, 0.0f, INK);
    t.prism({{300, 31}, {340, 31}, {340, 36}, {300, 36}}, RIGHT * (RCV + 0.0006f), 0.0008f, 0.0003f, METAL_LIGHT);
    // the operating rod along the right side to its handle, ending pointed under the rear hand guard
    t.prism({{340, 30}, {352, 26}, {372, 27}, {377, 33}, {372, 44}, {340, 44}}, RIGHT * (RCV + 0.0030f), 0.0040f, 0.0012f,
            METAL);
    t.prism({{372, 37}, {462, 38}, {474, 41}, {462, 44}, {372, 45}}, RIGHT * 0.0175f, 0.0030f, 0.0010f, METAL);
    // the trigger guard (its lower half), the trigger and the safety at the guard's front; the floor plate
    t.ring(243, 88, 18, 9, 3.5f, 0, 180, 12, 0, 0.0050f, 0.0010f, METAL);
    t.prism({{223, 84}, {228, 84}, {228, 92}, {223, 92}}, 0, 0.0050f, 0.0010f, METAL);
    t.strip({{240, 84}, {238, 90}, {234, 96}}, 4.0f, 2.5f, 0, 0.0032f, METAL);
    t.prism({{259, 82}, {265, 82}, {266, 94}, {261, 95}}, 0, 0.0040f, 0.0010f, METAL);
    t.prism({{288, 80}, {344, 80}, {344, 86}, {288, 87}}, 0, 0.0120f, 0.0015f, METAL);
    // the rear hand guard over the barrel, the lower band, the front hand guard and fore-end, the front sling swivel
    // (its lower part sunk into the stock: two rounded sections only touching left a deep groove along the rifle)
    t.rprism({{373, 30}, {380, 25}, {538, 25}, {545, 28}, {545, 54}, {373, 54}}, 0, 0.0175f, 0.0110f, WOOD, {3, 5});
    t.prism({{540, 26}, {553, 26}, {553, 65}, {540, 66}}, 0, 0.0215f, 0.0020f, METAL);
    t.rprism({{553, 28}, {684, 28}, {690, 32}, {690, 58}, {684, 62}, {553, 63}}, 0, 0.0185f, 0.0150f, WOOD, {5});
    t.ring(689, 66, 5, 4, 2.5f, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    // the barrel, the gas cylinder under it with its lock band and plug, the front sight (ears round the post), the
    // bayonet lug, the bore
    const float BY = t.Y(38);
    b.bar(t.Z(545), t.Z(797), BY, 0.0075f, METAL, 16);
    b.bar(t.Z(686), t.Z(790), t.Y(49), 0.0082f, METAL, 14);
    b.bar(t.Z(686), t.Z(696), t.Y(44), 0.0135f, METAL, 14);
    b.bar(t.Z(786), t.Z(793), t.Y(49), 0.0070f, METAL_LIGHT, 12);
    t.prism({{758, 33}, {783, 33}, {783, 42}, {758, 42}}, 0, 0.0085f, 0.0015f, METAL);
    for (float sd : {-1.0f, 1.0f})
        t.prism({{763, 33}, {765, 21}, {771, 15}, {777, 21}, {779, 33}}, sd * 0.0045f, 0.0014f, 0.0005f, METAL);
    t.prism({{768, 33}, {769, 21}, {773, 21}, {774, 33}}, 0, 0.0012f, 0.0003f, METAL);
    t.prism({{719, 54}, {732, 54}, {732, 62}, {719, 62}}, 0, 0.0040f, 0.0010f, METAL);
    b.bar(t.Z(797), t.Z(798.5f), BY, 0.0030f, INK, 12);
    tex = palette_texture({{WOOD, 84, 68, 56}, {METAL, 54, 50, 44}, {METAL_LIGHT, 86, 90, 81}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = t.Z(798.5f);
    (void)s;
    {  // the spent cases (the ejection port, right side; the Garand throws them up)
        const float MY = m.muzzle_y;
        eject(m, 0.004f, MY + 0.025f, -0.12f, 0.35f, 1.0f, 0.15f, 0.0060f, 0.063f);
    }
    return &m;
}

// MP 40, from a side photo (MP40.jpg: 740 px from the butt plate to the muzzle = 0.833 m with the stock unfolded): x px
// from the left, y px from the top. The fist holds the pistol grip (x 240, y 120); the magazine hangs straight down in
// front of it. Each part is its outline traced on the photo, made solid with bevelled edges (Outline).
const vrhands::PistolModel *mp40() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.833f / 740.0f, 240, 120, -1};
    const float LEFT = -1.0f, RY = t.Y(40);
    // (27/11, the overlay's corrections sovrapposizione_mp40_correzioni.png - the edges measured on the photo, its dark
    // pixels column by column: the rear cap sloping, not round; the tube 18 px round (top at y 22) and the lower
    // housing up into it (a gap showed between them); the rear sight further right, the front sight's hood up to
    // y 5; the rest under the barrel smaller; the barrel and its housing thicker; the grip's back in, its bottom
    // longer; the trigger guard larger and lower; the housing's front lower, the magazine well narrower at its back)
    const float TR = 0.0200f;
    // the receiver tube with the cocking handle's slot and its safety notch cut into its left side (27/11: black, cut
    // in as the Sten's - drawn on, the strip half sank into the round tube): the slot y 34-42 from x 272 to the knob's
    // rest at 446 (on round the tube's left, angle pi: two cuts), the notch up to y 25 at x 304-322
    {
        const float px = t.s;
        auto up = [&](float ypx) { return asinf(std::max(-1.0f, std::min(1.0f, (40.0f - ypx) * px / TR))); };
        const float PI = 3.14159265f, D = 0.0040f;
        auto cuts = [&](float zb, float zf) {
            return std::vector<Builder::Cut>{{zb, zf, PI - up(34), PI, D}, {zb, zf, -PI, -PI - up(42), D}};
        };
        std::vector<Builder::Cut> c1 = cuts(t.Z(272), t.Z(452));
        c1.push_back({t.Z(304), t.Z(322), PI - up(25), PI - up(34) - 0.001f, D});
        b.tube_cut(t.Z(236), t.Z(418), RY, TR, METAL, INK, c1, 40);
        b.tube_cut(t.Z(415), t.Z(454), RY, 0.0203f, METAL, INK, cuts(t.Z(415), t.Z(452)), 40);
    }
    // the rear cap, sloping, with the sling slot through it (an opening: 27/11, the slot marked to be cut): column
    // slices, from its sloping edge down to the housing, the slot left out
    {
        auto top = [](float x) {
            return x < 214 ? 54 - (x - 204) * 1.8f : x < 224 ? 36 - (x - 214) * 0.8f : 28 - (x - 224) * 0.5f;
        };
        auto slot = [](float x, float &a, float &b) {  // the slot between two slanted lines, 3 px apart
            float yl = 56 - (x - 210.5f) * 20 / 9.0f, yr = 56 - (x - 213.5f) * 20 / 9.0f;
            a = std::max(36.0f, yr), b = std::min(56.0f, yl);
            return b > a + 0.5f;
        };
        for (float x = 204; x < 237; x += 1) {
            float x1 = x + 1, a0, b0, a1, b1;
            bool s0 = slot(x, a0, b0), s1 = slot(x1, a1, b1);
            if (s0 && s1) {
                t.prism({{x, top(x)}, {x1 + 0.2f, top(x1)}, {x1 + 0.2f, a1}, {x, a0}}, 0, TR, 0.0f, METAL);
                t.prism({{x, b0}, {x1 + 0.2f, b1}, {x1 + 0.2f, 58}, {x, 58}}, 0, TR, 0.0f, METAL);
            } else {
                t.prism({{x, top(x)}, {x1 + 0.2f, top(x1)}, {x1 + 0.2f, 58}, {x, 58}}, 0, TR, 0.0f, METAL);
            }
        }
    }
    for (float sd : {-1.0f, 1.0f}) {
        for (float y : {30.0f, 50.0f}) {
            if (sd < 0 && y < 40) {  // (on the left the upper one stops at the safety notch, x 304-322)
                t.prism({{240, y}, {302, y}, {302, y + 2.5f}, {240, y + 2.5f}}, sd * (TR - 0.0004f), 0.0006f, 0.0f, METAL_LIGHT);
                t.prism({{324, y}, {410, y}, {410, y + 2.5f}, {324, y + 2.5f}}, sd * (TR - 0.0004f), 0.0006f, 0.0f, METAL_LIGHT);
                continue;
            }
            t.prism({{240, y}, {410, y}, {410, y + 2.5f}, {240, y + 2.5f}}, sd * (TR - 0.0004f), 0.0006f, 0.0f, METAL_LIGHT);
        }
    }
    b.bar(t.Z(454), t.Z(464), RY, 0.0222f, METAL, 18);
    // (the ejection port cut into its upper right quarter - between the right side and the top - over the magazine
    // well: x 464-520, from 8 to 70 degrees above the right (28/11))
    {
        const float HR = 0.0197f;
        b.tube_cut(t.Z(462), t.Z(566), t.Y(40.5f), HR, METAL, INK, {{t.Z(464), t.Z(520), 0.14f, 1.22f, 0.0060f}}, 32);
    }
    b.bar(t.Z(565), t.Z(584), t.Y(40), 0.0169f, METAL, 16);
    b.bar(t.Z(526), t.Z(532), t.Y(40.5f), 0.0214f, METAL, 16);
    // the cocking handle's slot on the left (the knob is the VR's, as the Sten's: manual reload) - measured on the
    // reference model mp40.glb (27/11): the slot from x 272 to the knob at rest (x 446), just above the tube's middle
    // (y 34-42); the safety notch a hook up to y 25 at x 304-322
    // (cut into the tube above)
    // (27/11, third / fourth look: a wide block standing on the tube, a hump on it and the thin leaf)
    t.prism({{353, 26.5f}, {353.5f, 19.5f}, {382, 19.5f}, {382.5f, 26.5f}}, 0, 0.0085f, 0.0008f, METAL);
    t.prism({{360, 19.5f}, {362, 16}, {370, 16}, {371, 19.5f}}, 0, 0.0065f, 0.0008f, METAL);
    t.prism({{370, 17}, {370, 13.5f}, {372.5f, 13.5f}, {372.5f, 17}}, 0, 0.0040f, 0.0003f, METAL);
    // the lower housing: steel behind (the stock's hinge), the bakelite front with its slots, the trigger guard and
    // trigger, the pistol grip (bakelite, sloping back)
    t.prism({{204, 84}, {204, 56}, {212, 50}, {240, 48}, {240, 90}, {226, 90}}, 0, 0.0140f, 0.0025f, METAL);
    t.prism({{238, 48}, {362, 48}, {362, 90}, {238, 90}}, 0, 0.0140f, 0.0010f, METAL);  // (inside the bakelite)
    t.prism({{210, 88}, {262, 90}, {262, 98}, {228, 98}, {222, 94}, {210, 93}}, 0, 0.0140f, 0.0025f, METAL);
    t.prism({{318, 89}, {362, 89}, {362, 93}, {318, 93}}, 0, 0.0140f, 0.0010f, METAL);
    t.disc(205, 76, 9, 0, 0.0165f, METAL);
    // the bakelite: the whole side of the lower housing, from the hinge to the magazine well (x 237-458), up the
    // tube's sides to y 44, its back top corner rounded, a little wider than the tube (the reference model mp40.glb,
    // 27/11: before only its front, from x 360)
    t.rprism({{237, 52}, {242, 44}, {452, 44}, {458, 62}, {452, 82}, {444, 94}, {432, 100}, {418, 101}, {404, 98},
              {390, 95}, {320, 91}, {240, 91}}, 0, 0.0190f, 0.0060f, BAKELITE);
    for (float sd : {-1.0f, 1.0f})
        for (float x : {378.0f, 400.0f, 422.0f})
            t.prism({{x, 68}, {x + 14, 68}, {x + 14, 74}, {x, 74}}, sd * 0.0190f, 0.0004f, 0.0f, INK);
    // the trigger guard and the trigger (and the guard's back on the grip): slices between the photo's columns, each
    // one a dark run of the photo there (x0, top, bottom, x1, top, bottom px) - the guard drawn as a ring did not
    // follow it (27/11: its opening too small, its bottom too high)
    {
        static const float Q[][6] = {
{262, 90, 93, 264, 90, 91},
{262, 98, 123, 264, 95, 121},
{264, 90, 91, 266, 91, 120},
{264, 95, 121, 266, 91, 120},
{266, 91, 120, 268, 90, 119},
{268, 90, 119, 270, 90, 119},
{270, 90, 119, 272, 90, 97},
{270, 90, 119, 272, 112, 119},
{272, 90, 97, 274, 90, 95},
{272, 112, 119, 274, 114, 119},
{274, 90, 95, 276, 90, 93},
{274, 114, 119, 276, 118, 120},
{276, 90, 93, 278, 90, 92},
{276, 118, 120, 278, 117, 121},
{278, 90, 92, 280, 90, 91},
{278, 117, 121, 280, 118, 121},
{280, 90, 91, 282, 90, 103},
{280, 118, 121, 282, 118, 122},
{282, 90, 103, 284, 90, 109},
{282, 118, 122, 284, 119, 122},
{284, 90, 109, 286, 90, 111},
{284, 119, 122, 286, 118, 122},
{286, 90, 111, 288, 90, 113},
{286, 118, 122, 288, 119, 122},
{288, 90, 113, 290, 90, 98},
{288, 90, 113, 290, 105, 114},
{288, 119, 122, 290, 118, 122},
{290, 90, 98, 292, 90, 93},
{290, 105, 114, 292, 111, 115},
{290, 118, 122, 292, 119, 122},
{292, 111, 115, 294, 114, 115},
{292, 119, 122, 294, 119, 122},
{294, 119, 122, 296, 119, 122},
{296, 119, 122, 298, 119, 122},
{298, 119, 122, 300, 119, 122},
{300, 119, 122, 302, 119, 122},
{302, 119, 122, 304, 118, 121},
{304, 90, 91, 306, 90, 91},
{304, 118, 121, 306, 118, 121},
{306, 90, 91, 308, 90, 92},
{306, 118, 121, 308, 117, 120},
{308, 90, 92, 310, 90, 94},
{308, 117, 120, 310, 115, 119},
{310, 90, 94, 312, 90, 96},
{310, 115, 119, 312, 113, 118},
{312, 90, 96, 314, 90, 99},
{312, 113, 118, 314, 110, 117},
{314, 90, 99, 316, 90, 114},
{314, 110, 117, 316, 90, 114},
{316, 90, 114, 318, 90, 111},
{318, 90, 111, 320, 90, 100},
{320, 90, 100, 322, 90, 96}};
        for (const auto &q : Q) {
            float hw = q[0] < 272 ? 0.0100f : (q[0] >= 280 && q[3] <= 296 && q[2] < 117 && q[5] < 117) ? 0.0035f : 0.0055f;
            t.prism({{q[0], q[1]}, {q[3] + 0.3f, q[4]}, {q[3] + 0.3f, q[5] + (q[5] >= 116 ? 2.5f : 0.6f)}, {q[0], q[2] + (q[2] >= 116 ? 2.5f : 0.6f)}},
                    0, hw, 0.0f, METAL);  // (the guard's bottom 2 px lower, as marked)
        }
    }
    t.rprism({{227, 96}, {266, 94}, {265, 112}, {225, 112}}, 0, 0.0160f, 0.0120f, BAKELITE, {0, 2});
    t.rprism({{224, 111}, {265, 111}, {262, 125}, {250, 145}, {236, 165}, {226, 177}, {220, 180}, {210, 178}, {198, 173},
              {195, 162}, {196, 152}}, 0,
             0.0160f, 0.0120f, BAKELITE, {0});
    for (float sd : {-1.0f, 1.0f})  // the grip's ribs
        for (float y = 116; y < 170; y += 8) {
            float xf = y < 125 ? 265 - (y - 111) * 3 / 14.0f : y < 145 ? 262 - (y - 125) * 0.6f : 250 - (y - 145) * 0.7f;
            float xb = y < 152 ? 224 - (y - 111) * 28 / 41.0f : 196;
            if (xf - xb < 24) continue;
            t.prism({{xb + 9, y}, {xf - 9, y}, {xf - 9, y + 3}, {xb + 9, y + 3}}, sd * 0.0161f, 0.0005f, 0.0f, METAL);
        }
    // the magazine well and the magazine
    t.prism({{456, 50}, {522, 50}, {522, 64}, {520, 78}, {480, 78}, {462, 74}, {456, 67}}, 0, 0.0140f, 0.0025f, METAL);
    t.prism({{485, 77}, {520, 77}, {520, 99}, {485, 99}}, 0, 0.0140f, 0.0020f, METAL);
    t.prism({{520, 92}, {521, 92}, {524, 98}, {520, 98}}, 0, 0.0140f, 0.0005f, METAL);  // (its lip flaring at the front)
    t.prism({{483, 98}, {524, 98}, {524, 102}, {483, 102}}, 0, 0.0145f, 0.0010f, METAL);  // (its lip at the bottom)
    // (the magazine is the VR's: taken out and put in by hand)
    // the barrel, the rest under it, the front sight's hood and post, the muzzle nut, the bore
    b.bar(t.Z(584), t.Z(590), t.Y(41), 0.0122f, METAL, 16);
    b.bar(t.Z(588), t.Z(668), t.Y(42), 0.0118f, METAL, 14);
    b.bar(t.Z(666), t.Z(734), t.Y(39.5f), 0.0096f, METAL, 14);
    t.prism({{669, 46}, {702, 46}, {701, 50}, {684, 60}, {678, 63.5f}, {673, 62}, {669, 57}}, 0, 0.0070f, 0.0015f, METAL);
    // the front sight: a ring hood (27/11, the photo from the front "mp40 frontale.jpg": a ring about 14 mm across, its
    // wall ~2 mm, seen end-on; from the side 711-729 px long, its top at y 5), the post inside it up to its middle, on a
    // narrow base down to the barrel
    {
        const float z0 = t.Z(711), z1 = t.Z(729), ro = 0.0070f, ri = 0.0052f, yc = t.Y(5) - ro;
        const int N = 20;
        for (int i = 0; i < N; i++) {
            float a0 = 6.2831853f * i / N, a1 = 6.2831853f * (i + 1) / N;
            float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
            // (narrower at its top, as the side photo shows: 8 px along the gun there, 18 at its base)
            const float pt[4][2] = {{ro * c0, yc + ro * s0}, {ro * c1, yc + ro * s1}, {ri * c1, yc + ri * s1}, {ri * c0, yc + ri * s0}};
            float q[8][3];
            for (int k = 0; k < 4; k++) {
                float u = std::max(0.0f, std::min(1.0f, (yc + ro - pt[k][1]) / (2 * ro)));  // 0 at the top .. 1 at the bottom
                float h = (z1 - z0) * 0.5f * (0.45f + 0.55f * u), zm = (z0 + z1) * 0.5f;
                q[k][0] = q[k + 4][0] = pt[k][0], q[k][1] = q[k + 4][1] = pt[k][1];
                q[k][2] = zm - h, q[k + 4][2] = zm + h;
            }
            b.hexa(q, METAL);
        }
        t.prism({{712, 31}, {712, 18}, {728, 18}, {728, 31}}, 0, 0.0028f, 0.0006f, METAL);  // (the base under the ring)
        t.prism({{719, 18}, {719, 11}, {721, 11}, {721, 18}}, 0, 0.0008f, 0.0002f, METAL);  // (the post, to the ring's middle)
    }
    b.bar(t.Z(730), t.Z(741), t.Y(38.5f), 0.0092f, METAL, 14);
    b.bar(t.Z(741), t.Z(742.5f), t.Y(38.5f), 0.0040f, INK, 12);
    // the folding stock unfolded (27/11, the photos from the front and the back and a reference model mp40.glb, only
    // measured): the two rods (~1 cm) close together at the hinge, spreading in the first 5 cm to ~4 cm apart, then
    // nearly parallel to the butt; the butt an oval ring standing across the gun (~11 cm high, 4.3 cm wide, its bar
    // ~5 mm), curved forward at its middle as the side photo shows, the rods meeting its sides at mid height
    {
        auto ry = [](float x) { return 78 + (208 - x) * 32 / 180.0f; };  // the rods' line in the side photo
        const float seg[][4] = {{208, 196, 0.0060f, 0.0120f}, {196, 184, 0.0120f, 0.0170f}, {184, 170, 0.0170f, 0.0190f},
                                {170, 100, 0.0190f, 0.0182f}, {100, 24, 0.0182f, 0.0175f}};
        for (const auto &g : seg)
            for (float sd : {-1.0f, 1.0f})
                t.strip({{g[0], ry(g[0])}, {g[1], ry(g[1])}}, 10.0f, 10.0f, sd * (g[2] + g[3]) * 0.5f, 0.0050f, METAL);
        // the ring: its middle line in the side photo (x px at height y px), 66..165 px high
        auto rx = [](float y) {
            const float P[][2] = {{66, 12}, {82, 18}, {102, 22}, {130, 22}, {165, 20}};
            if (y <= P[0][0]) return P[0][1];
            for (int i = 0; i < 4; i++)
                if (y <= P[i + 1][0]) return P[i][1] + (P[i + 1][1] - P[i][1]) * (y - P[i][0]) / (P[i + 1][0] - P[i][0]);
            return P[4][1];
        };
        const float yc = 115.5f, bo = 49.5f, bi = 49.5f - 5.0f, ao = 0.0215f, ai = 0.0165f, d = 0.0035f;
        const int N = 32;
        for (int i = 0; i < N; i++) {
            float a0 = 6.2831853f * i / N, a1 = 6.2831853f * (i + 1) / N;
            float pts[4][2] = {{ao * cosf(a0), yc + bo * sinf(a0)}, {ao * cosf(a1), yc + bo * sinf(a1)},
                               {ai * cosf(a1), yc + bi * sinf(a1)}, {ai * cosf(a0), yc + bi * sinf(a0)}};
            float q[8][3];
            for (int k = 0; k < 4; k++) {
                float z = t.Z(rx(pts[k][1]));
                q[k][0] = q[k + 4][0] = pts[k][0];
                q[k][1] = q[k + 4][1] = t.Y(pts[k][1]);
                q[k][2] = z - d, q[k + 4][2] = z + d;
            }
            b.hexa(q, METAL);
        }
    }
    tex = palette_texture({{METAL, 60, 62, 70}, {METAL_LIGHT, 76, 80, 87}, {INK, 14, 14, 16}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = t.Y(38.5f), m.muzzle_z = t.Z(742.5f);
    {  // the spent cases (the ejection port, right side)
        const float MY = m.muzzle_y;
        (void)MY;  // (28/11: out of the ejection port over the magazine well, not 7 cm before the grip)
        // (from the port's middle, 40 degrees above the right: thrown right and up)
        eject(m, 0.0197f * cosf(0.70f), t.Y(40.5f) + 0.0197f * sinf(0.70f), t.Z(492), 1.0f, 0.85f, 0.15f, 0.0050f, 0.019f);
    }
    // Manual reload as the Sten's (27/11): the cases thrown a little harder than the Sten's (0.55 m/s); the magazine
    // straight down out of its well (its base at y 254, 30 x 21 mm, 0.218 m long, 45 mm of it up in the well); the
    // cocking handle on the LEFT of the tube (mp40.glb: at rest at x 446, y 38, standing 4 cm out of the axis), back
    // 15 cm to the safety notch (x 313, turned up to y 27).
    m.eject_speed = 0.90f;
    m.mag = true, m.mag_outside = true, m.mag_plain = true;
    m.mag_base[0] = 0, m.mag_base[1] = t.Y(254), m.mag_base[2] = t.Z(503);
    m.mag_axis[0] = 0, m.mag_axis[1] = 1, m.mag_axis[2] = 0;
    // held by the magazine as the Sten (27/11, the zones the user drew: red the magazine and its well to hold the gun,
    // green the front of the receiver for the cocking handle): 12 cm up from its base (y 147 px)
    // (3 Dec, asked: taken lower too - anywhere along it from 3 cm over its base up to 12 cm)
    m.mag_len = 0.218f, m.mag_inside = 0.045f, m.mag_depth = 0.034f, m.mag_width = 0.021f, m.mag_hold = 0.12f;
    m.mag_hold_lo = 0.03f;
    {
        const float px = t.s;
        auto up = [&](float ypx) { return asinf(std::max(-1.0f, std::min(1.0f, (40.0f - ypx) * px / TR))); };
        m.bolt = true;
        m.bolt_axis_y = RY, m.bolt_z = t.Z(446), m.bolt_floor = TR - 0.0040f;
        m.bolt_a0 = 3.14159265f - up(38), m.bolt_a1 = 3.14159265f - up(27), m.bolt_travel = t.Z(313) - t.Z(446);
        // (27/11, tuned in the headset: the knob taken 7 cm behind it and 3 cm higher - by the magazine it was taken
        // instead of the gun; the hold on the magazine 3 cm higher and 3 cm forward)
        m.bolt_grab_off[1] = 0.03f, m.bolt_grab_off[2] = 0.07f;
        m.hold_off[1] = 0.03f, m.hold_off[2] = -0.03f;
    }
    return &m;
}

static size_t win_slide_begin = 0, win_slide_end = 0;
static std::vector<float> win_slide_z;     // the slide's vertices' z at rest
static std::vector<float> *win_mesh = nullptr;
void set_winchester_slide(float back_m) {
    if (!win_mesh) return;
    float k = std::max(0.0f, std::min(0.09f, back_m));
    for (size_t i = win_slide_begin, j = 0; i < win_slide_end; i += 8, j++) (*win_mesh)[i + 2] = win_slide_z[j] + k;
}

// Winchester Model 1897 (trench / riot gun), from a side photo (1200px-WinchesterM1897.jpg, its right side: 1180 px
// from the butt to the muzzle = 1.0 m): x px from the left, y px from the top. The fist holds the wrist of the stock
// behind the trigger guard (x 390, y 95: the muzzle 0.674 m ahead, as before); the other hand the slide. Each part is
// its outline traced on the photo, made solid with bevelled edges (Outline); the slide's ribs are round.
const vrhands::PistolModel *winchester() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 1.0f / 1180.0f, 390, 95, -1};
    const float RIGHT = 1.0f, RCV = 0.0200f;
    // the stock: the butt plate, the butt, the comb's nose and the wrist curving down into a grip
    t.prism({{6, 76}, {13, 75}, {16, 222}, {9, 222}}, 0, 0.0205f, 0.0020f, METAL);
    t.rprism({{12, 76}, {275, 58}, {275, 143}, {150, 180}, {50, 217}, {16, 222}}, 0, 0.0210f, 0.0170f, WOOD, {1, 5});
    t.rprism({{270, 58}, {282, 60}, {297, 77}, {290, 146}, {270, 143}}, 0, 0.0190f, 0.0150f, WOOD, {2, 4});
    t.rprism({{320, 147}, {305, 151}, {290, 146}, {284, 100}, {296, 78}, {350, 66}, {410, 43}, {412, 92}, {360, 108},
             {340, 125}},
            0, 0.0175f, 0.0140f, WOOD, {2, 3, 6});
    // the receiver (flat sided, its back sloping down into the wrist), its front ring, the screws, the ejection port
    // on the right with the bolt in it, the exposed hammer
    // (3 Dec, 2nd corrections: its back's top lower, as the photo: y 44 at x 406, 37 at 420, 31 at 435, 26 at 448, 17 at
    // 470, 12 at 485)
    // (3 Dec: its floor left open for the loading port - the body down to y 70, the floor round the port in pieces)
    t.prism({{406, 45}, {420, 39}, {436, 33}, {448, 28}, {462, 20}, {475, 12}, {485, 10}, {600, 10}, {608, 14}, {608, 70}, {430, 70},
             {410, 90}},
            0, RCV, 0.0030f, METAL_LIGHT);
    t.prism({{410, 90}, {430, 70}, {475, 70}, {475, 82}, {430, 82}}, 0, RCV, 0.0030f, METAL_LIGHT);
    t.prism({{567, 70}, {608, 70}, {608, 78}, {600, 82}, {567, 82}}, 0, RCV, 0.0030f, METAL_LIGHT);
    t.prism({{600, 10}, {620, 10}, {620, 80}, {600, 80}}, 0, 0.0190f, 0.0020f, METAL_LIGHT);
    // the loading port under the receiver (3 Dec, asked twice: an opening, not a dark patch): the receiver's floor open
    // 21 mm across from x 475 to 567 (8 cm), its sides the floor's walls (to the receiver's flanks), inside a dark well
    // 14 mm deep up to the body, the carrier's plate at its top, a lip round its mouth
    {
        const float yb = t.Y(82), yt = t.Y(70), z0 = t.Z(567), z1 = t.Z(475), hw = 0.0105f, rim = 0.0025f, d = 0.0015f;
        for (float sd : {-1.0f, 1.0f}) {
            b.block(z0, z1, yt, yb, yt, yb, (RCV - hw) / 2, (RCV - hw) / 2, METAL_LIGHT, sd * (RCV + hw) / 2);  // the walls
            b.block(z0, z1, yt, yb, yt, yb, 0.0003f, 0.0003f, INK, sd * (hw + 0.0003f));                      // their inner faces
        }
        b.block(z0, z0 - 0.0006f, yt, yb, yt, yb, hw, hw, INK);   // the well's ends, dark
        b.block(z1 + 0.0006f, z1, yt, yb, yt, yb, hw, hw, INK);
        b.block(z0, z1, yt + 0.0002f, yt - 0.0008f, yt + 0.0002f, yt - 0.0008f, hw, hw, INK);  // its top (the body's floor)
        b.block(z0 - 0.004f, z1 + 0.006f, yt - 0.0035f, yt - 0.0060f, yt - 0.0035f, yt - 0.0060f, hw - 0.0015f, hw - 0.0015f,
                METAL);  // the carrier
        b.block(z0 + rim, z0, yb, yb - d, yb, yb - d, hw + rim, hw + rim, METAL);   // the lip
        b.block(z1, z1 - rim, yb, yb - d, yb, yb - d, hw + rim, hw + rim, METAL);
        for (float sd : {-1.0f, 1.0f})
            b.block(z0, z1, yb, yb - d, yb, yb - d, rim / 2, rim / 2, METAL, sd * (hw + rim / 2));
    }
    for (auto &p : std::initializer_list<std::pair<float, float>>{{468, 55}, {540, 62}, {500, 70}})
        t.disc(p.first, p.second, 4.5f, RIGHT * (RCV + 0.0006f), 0.0008f, METAL);
    t.prism({{487, 14}, {578, 14}, {578, 40}, {487, 40}}, RIGHT * (RCV + 0.0001f), 0.0004f, 0.0f, INK);
    t.prism({{500, 22}, {570, 22}, {570, 34}, {500, 34}}, RIGHT * (RCV + 0.0004f), 0.0006f, 0.0002f, METAL);
    // the hammer (3 Dec, 3rd corrections: thinner)
    // (measured on the photo row by row: the tip at x 456, y 2, the spur 3 - 4 px wide down to x 461 at y 10, then the
    // body to the receiver)
    t.prism({{455, 1}, {458, 2}, {461, 4}, {463, 7}, {465, 10}, {468, 12}, {468, 20}, {460, 20}, {460, 10}, {457, 5}}, 0, 0.0045f,
            0.0010f, METAL);
    // the trigger guard (a round loop) and the trigger
    t.ring(438, 103, 23, 16, 5, -30, 210, 16, 0, 0.0050f, 0.0010f, METAL);  // (3rd corrections: the hole x 418 - 458, y 89 - 117)
    // (3 Dec, corrections: the guard's top joined to the receiver on both sides of its hole; the trigger curved, its
    // tip down and forward of where it was - measured on the photo: x 432 at y 86 to 421 at y 110)
    t.prism({{403, 82}, {433, 82}, {425, 90}, {418, 96}, {410, 98}}, 0, 0.0050f, 0.0010f, METAL);
    t.prism({{443, 82}, {466, 82}, {463, 95}, {458, 92}, {451, 88}}, 0, 0.0050f, 0.0010f, METAL);
    t.strip({{432, 86}, {426, 92}, {422, 100}, {421, 110}}, 5.0f, 3.0f, 0, 0.0030f, METAL);
    // (2nd corrections: the guard's top over the trigger's base, down to y 93; the loop's front below the web)
    t.prism({{429, 80}, {450, 80}, {450, 87}, {429, 91}}, 0, 0.0050f, 0.0010f, METAL);
    t.prism({{403, 93}, {411, 92}, {411, 99}, {408, 99}}, 0, 0.0050f, 0.0010f, METAL);
    // the barrel (12 gauge) with its bead, the magazine tube under it, the band joining them and the tube's cap
    const float BY = t.Y(28);
    // (3 Dec, corrections: the barrel to x 1197, as the photo - it stopped 1 cm short; the bead at x 1181)
    b.bar(t.Z(615), t.Z(1197), BY, 0.0110f, METAL, 16);
    b.bar(t.Z(1182), t.Z(1197), BY, 0.0118f, METAL, 16);
    t.disc(1181, 15, 2.2f, 0, 0.0022f, METAL_LIGHT);
    b.bar(t.Z(1197), t.Z(1198.5f), BY, 0.0085f, INK, 12);
    // the dark rail between the barrel and the magazine tube behind the slide (x 620 - 750)
    t.prism({{619, 37}, {750, 37}, {750, 48}, {619, 48}}, 0, 0.0060f, 0.0010f, METAL);
    b.bar(t.Z(615), t.Z(1060), t.Y(60), 0.0125f, METAL_LIGHT, 14);
    t.prism({{1010, 16}, {1036, 16}, {1036, 78}, {1010, 78}}, 0, 0.0135f, 0.0030f, METAL_LIGHT);
    t.disc(1023, 47, 5, RIGHT * 0.0140f, 0.0008f, METAL);
    b.bar(t.Z(1050), t.Z(1066), t.Y(60), 0.0135f, METAL_LIGHT, 14);
    // the slide: round, grooved (ribs of 10 px), round the magazine tube; its vertices are kept apart so it can slide
    // back with the hand working it (set_winchester_slide)
    win_slide_begin = b.mesh.size();
    for (int x = 748; x < 950; x += 10)
        b.bar(t.Z((float)x), t.Z((float)std::min(x + 10, 950)), t.Y(62), (x / 10) % 2 ? 0.0215f : 0.0198f, WOOD, 16);
    b.bar(t.Z(946), t.Z(956), t.Y(62), 0.0175f, WOOD, 16);
    win_slide_end = b.mesh.size();
    for (size_t i = win_slide_begin; i < win_slide_end; i += 8) win_slide_z.push_back(b.mesh[i + 2]);
    win_mesh = &b.mesh;
    tex = palette_texture({{WOOD, 37, 28, 27}, {METAL, 44, 50, 56}, {METAL_LIGHT, 60, 66, 72}, {INK, 12, 12, 13}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = t.Z(1198.5f);
    {  // the spent cases (the ejection port, right side)
        const float MY = m.muzzle_y;
        eject(m, 0.014f, MY + 0.008f, -0.12f, 1.0f, 0.5f, 0.3f, 0.0102f, 0.065f, 0x9a2a20);
        m.eject_on_pump = true;  // thrown out by the pump
    }
    return &m;
}

// Springfield M1903A4 with its M84 telescopic sight, from a side photo (1990 px from the butt to the muzzle = 1.097 m):
// x px from the left, y px from the top. The fist holds the wrist of the stock behind the trigger guard (x 540, y 195).
static const float SPR_S = 1.097f / 1990.0f;
static float spr_z(float x) { return -(x - 540.0f) * SPR_S; }
static float spr_y(float y) { return -(y - 195.0f) * SPR_S; }
bool springfield_scope(float &y, float &z_eye, float &z_obj, float &r_eye) {
    y = spr_y(55), z_eye = spr_z(565), z_obj = spr_z(1140), r_eye = 0.0200f;  // (0.0165 at first: made a little larger, asked in the headset)
    return true;
}
const vrhands::PistolModel *springfield() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, SPR_S, 540, 195, -1};
    auto Z = spr_z;
    auto Y = spr_y;
    const float RIGHT = 1.0f;
    // the stock: the butt plate, the butt, the wrist with its pistol-grip swell, the body under the action, the
    // fore-end with the upper hand guard over it, the lower band, the forward part, the upper band; the swivels
    t.prism({{3, 200}, {12, 200}, {14, 404}, {5, 404}}, 0, 0.0205f, 0.0020f, METAL);
    t.rprism({{10, 200}, {400, 185}, {420, 186}, {420, 318}, {300, 350}, {150, 385}, {40, 402}, {14, 400}}, 0, 0.0210f,
             0.0170f, WOOD, {2, 7});
    t.rprism({{470, 332}, {445, 328}, {410, 318}, {410, 186}, {445, 198}, {500, 188}, {600, 152}, {600, 240}, {560, 250},
             {520, 282}, {495, 320}},
            0, 0.0175f, 0.0140f, WOOD, {2, 6});
    t.rprism({{590, 152}, {940, 138}, {940, 212}, {800, 228}, {660, 238}, {590, 240}}, 0, 0.0180f, 0.0145f, WOOD, {1, 5});
    t.rprism({{930, 118}, {1345, 116}, {1345, 198}, {1100, 202}, {940, 212}, {930, 212}}, 0, 0.0170f, 0.0135f, WOOD,
             {1, 5});
    t.rprism({{930, 104}, {940, 97}, {1345, 98}, {1345, 134}, {930, 134}}, 0, 0.0140f, 0.0110f, WOOD, {2, 4});
    t.prism({{1343, 100}, {1366, 100}, {1366, 202}, {1343, 202}}, 0, 0.0185f, 0.0020f, METAL);
    t.rprism({{1364, 104}, {1750, 106}, {1776, 112}, {1776, 182}, {1700, 188}, {1364, 198}}, 0, 0.0155f, 0.0125f, WOOD,
             {2, 5});
    t.prism({{1774, 110}, {1810, 110}, {1810, 184}, {1774, 184}}, 0, 0.0150f, 0.0020f, METAL);
    t.ring(190, 392, 9, 6, 3, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    t.ring(1355, 208, 9, 6, 3, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    // the action: the receiver with its front ring, the bolt (its body seen on the right, the sleeve and the knurled
    // cocking piece behind), the bolt handle's arm and round knob on the right
    t.prism({{598, 120}, {610, 104}, {930, 100}, {936, 106}, {936, 148}, {598, 152}}, 0, 0.0130f, 0.0030f, METAL);
    t.prism({{612, 108}, {870, 106}, {870, 122}, {612, 124}}, RIGHT * 0.0128f, 0.0012f, 0.0004f, METAL_LIGHT);
    t.prism({{690, 110}, {860, 109}, {860, 114}, {690, 115}}, RIGHT * 0.0141f, 0.0003f, 0.0f, INK);
    b.bar(Z(560), Z(602), Y(132), 0.0090f, METAL, 14);
    b.bar(Z(530), Z(562), Y(132), 0.0085f, METAL_LIGHT, 12);
    t.strip({{648, 145}, {644, 170}, {636, 195}}, 12.0f, 10.0f, RIGHT * 0.0190f, 0.0040f, METAL);
    t.disc(630, 206, 15, RIGHT * 0.0245f, 0.0085f, METAL_LIGHT, 12);
    // the trigger guard with the floor plate in front of it, the trigger
    t.ring(628, 250, 28, 30, 6, 0, 180, 14, 0, 0.0045f, 0.0010f, METAL);
    t.prism({{655, 226}, {832, 222}, {832, 236}, {655, 240}}, 0, 0.0100f, 0.0020f, METAL);
    t.strip({{608, 238}, {602, 255}, {604, 270}}, 9.0f, 6.0f, 0, 0.0030f, METAL);
    // the barrel out of the upper band, the front sight's base and blade, the bore
    const float BY = Y(131);
    b.bar(Z(1805), Z(1995), BY, 0.0075f, METAL, 14);
    t.prism({{1810, 114}, {1850, 116}, {1850, 150}, {1810, 152}}, 0, 0.0090f, 0.0020f, METAL);
    t.prism({{1824, 104}, {1836, 104}, {1838, 116}, {1822, 116}}, 0, 0.0015f, 0.0004f, METAL);
    b.bar(Z(1995), Z(1996.5f), BY, 0.0030f, INK, 12);
    // the M84 sight: eyepiece bell (with its rim), the tube, the objective's bell, the base on the receiver, the two
    // mount rings round the tube and the turret (the sight's sizes are its view's: springfield_scope)
    b.bar(Z(565), Z(572), Y(55), 0.0235f, METAL_LIGHT, 18);
    b.bar(Z(570), Z(660), Y(55), 0.0225f, METAL, 18);
    b.bar(Z(658), Z(672), Y(55), 0.0160f, METAL, 16);
    b.bar(Z(670), Z(1040), Y(55), 0.0110f, METAL, 16);
    b.bar(Z(1030), Z(1044), Y(55), 0.0135f, METAL, 16);
    b.bar(Z(1042), Z(1140), Y(55), 0.0160f, METAL, 18);
    b.bar(Z(1132), Z(1140), Y(55), 0.0168f, METAL_LIGHT, 18);
    t.prism({{690, 88}, {920, 88}, {920, 102}, {690, 102}}, 0, 0.0085f, 0.0020f, METAL);
    for (float x : {700.0f, 885.0f}) {
        b.bar(Z(x), Z(x + 32), Y(55), 0.0135f, METAL, 16);
        t.prism({{x + 4, 62}, {x + 28, 62}, {x + 30, 90}, {x + 2, 90}}, 0, 0.0080f, 0.0015f, METAL);
    }
    t.prism({{945, 40}, {948, 8}, {996, 8}, {1000, 40}}, 0, 0.0105f, 0.0025f, METAL);
    t.disc(972, 24, 13, RIGHT * 0.0115f, 0.0030f, METAL_LIGHT, 12);
    tex = palette_texture({{WOOD, 84, 69, 56}, {METAL, 40, 42, 47}, {METAL_LIGHT, 76, 72, 65}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = Z(1996.5f);
    {  // the spent cases (the ejection port, right side)
        const float MY = m.muzzle_y;
        eject(m, 0.012f, MY + 0.010f, -0.10f, 1.0f, 0.9f, 0.2f, 0.0060f, 0.063f);
    }
    return &m;
}

// M9A1 Bazooka, from a side photo (1200px-M9A1_Bazooka.jpg: the tube from x 35 to 1188 = 1.55 m, 66 mm across): x px
// from the left, y px from the top. The rear (left) end has the wire guard, the muzzle (right) the bell; behind the
// pistol grip the bent strap of the shoulder rest. The fist holds the pistol grip (x 540, y 110); the tube goes over
// the shoulder, 0.71 m of it behind the fist. The tube is round bars; the other parts are their outlines traced on the
// photo, made solid with bevelled edges (Outline).
const vrhands::PistolModel *bazooka() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 1.55f / 1153.0f, 540, 110, -1};
    const float s = t.s, yc = t.Y(50), LEFT = -1.0f;
    // the tube: the rear end (the breech with its latch), the rear part wire-wrapped (a little thicker, darker), the
    // coupling, the front part, the muzzle's bell flaring out to its rolled rim
    b.bar(t.Z(30), t.Z(100), yc, 0.0335f, OLIVE, 18);
    b.bar(t.Z(94), t.Z(104), yc, 0.0352f, OLIVE, 18);
    b.bar(t.Z(104), t.Z(450), yc, 0.0345f, OLIVE_DARK, 18);
    b.bar(t.Z(442), t.Z(462), yc, 0.0362f, OLIVE, 18);
    b.bar(t.Z(460), t.Z(1150), yc, 0.0320f, OLIVE, 18);
    const float bell[][3] = {{1148, 1155, 0.0335f}, {1155, 1161, 0.0360f}, {1161, 1167, 0.0395f}, {1167, 1173, 0.0440f},
                             {1173, 1179, 0.0480f}, {1179, 1185, 0.0505f}, {1185, 1189, 0.0490f}};
    for (auto &r : bell) b.bar(t.Z(r[0]), t.Z(r[1]), yc, r[2], OLIVE, 20);
    // the clamping bands: of the shoulder rest (x 237, 377) and of the front sight (x 580-613, its boss on top)
    for (float x : {232.0f, 370.0f}) b.bar(t.Z(x), t.Z(x + 16), yc, 0.0372f, OLIVE, 18);
    b.bar(t.Z(580), t.Z(613), yc, 0.0360f, OLIVE, 18);
    t.prism({{584, 22}, {588, 15}, {606, 15}, {610, 22}}, 0, 0.0120f, 0.0025f, OLIVE);
    t.prism({{582, 70}, {612, 70}, {612, 84}, {582, 84}}, 0, 0.0150f, 0.0025f, OLIVE_DARK);
    t.prism({{372, 76}, {384, 76}, {386, 86}, {370, 86}}, 0, 0.0080f, 0.0015f, OLIVE_DARK);
    // the rear sight's bracket on the breech (rising to the back), the latch and clamp under it
    t.prism({{48, 26}, {52, 18}, {92, 12}, {100, 16}, {98, 26}}, LEFT * 0.0150f, 0.0120f, 0.0020f, OLIVE_DARK);
    t.prism({{60, 66}, {96, 66}, {96, 82}, {64, 82}}, 0, 0.0200f, 0.0030f, OLIVE_DARK);
    t.prism({{108, 74}, {126, 74}, {126, 84}, {108, 84}}, 0, 0.0100f, 0.0020f, METAL);
    // the rear wire guard: a hoop round the tube's end and its four stays to the tube
    {
        const float R = 37 * s, w = 0.0028f, zr = t.Z(16), zs = t.Z(48);
        for (int i = 0; i < 20; i++) {
            float a0 = 6.2831853f * i / 20, a1 = 6.2831853f * (i + 1) / 20;
            float p[8][3] = {{R * cosf(a0) - w, yc + R * sinf(a0) + w, zr + w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, zr + w},
                             {R * cosf(a1) + w, yc + R * sinf(a1) - w, zr + w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, zr + w},
                             {R * cosf(a0) - w, yc + R * sinf(a0) + w, zr - w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, zr - w},
                             {R * cosf(a1) + w, yc + R * sinf(a1) - w, zr - w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, zr - w}};
            b.hexa(p, METAL);
        }
        for (int i = 0; i < 4; i++) {
            float a = 6.2831853f * (i + 0.5f) / 4, x = cosf(a), y = sinf(a), r0 = 0.032f;
            float p[8][3] = {{R * x - w, yc + R * y + w, zr}, {R * x + w, yc + R * y + w, zr}, {R * x + w, yc + R * y - w, zr},
                             {R * x - w, yc + R * y - w, zr}, {r0 * x - w, yc + r0 * y + w, zs}, {r0 * x + w, yc + r0 * y + w, zs},
                             {r0 * x + w, yc + r0 * y - w, zs}, {r0 * x - w, yc + r0 * y - w, zs}};
            b.hexa(p, METAL);
        }
    }
    // the shoulder rest: the bent steel strap from the rear band, down in its S to the foot, and the straight strut
    // from the front band down to it; the thin rod forward from the front band
    t.strip({{237, 80}, {250, 83}, {280, 75}, {300, 77}, {317, 87}, {327, 110}, {328, 123}, {347, 128}, {370, 137},
             {383, 150}, {392, 173}, {398, 193}},
            4.5f, 4.5f, 0, 0.0105f, OLIVE_DARK);
    t.strip({{389, 74}, {396, 130}, {403, 190}}, 4.5f, 4.5f, 0, 0.0090f, OLIVE_DARK);
    t.strip({{396, 62}, {408, 74}, {458, 76}}, 2.5f, 2.5f, 0, 0.0020f, METAL);
    // the battery / firing box under the tube in front of the rest, the ring clamp on its left
    t.prism({{448, 76}, {514, 76}, {514, 95}, {450, 95}}, 0, 0.0165f, 0.0025f, OLIVE_DARK);
    t.prism({{496, 48}, {521, 48}, {521, 82}, {496, 82}}, LEFT * 0.0300f, 0.0060f, 0.0015f, OLIVE_DARK);
    // the pistol grip slanting back (its mount at the tube), the paddle trigger, the guard wire
    t.prism({{530, 72}, {580, 72}, {580, 92}, {530, 92}}, 0, 0.0130f, 0.0020f, OLIVE_DARK);
    t.prism({{537, 74}, {574, 74}, {570, 100}, {551, 177}, {517, 173}, {515, 162}, {532, 100}}, 0, 0.0145f, 0.0040f,
            BAKELITE);
    t.disc(526, 164, 3.5f, LEFT * 0.0150f, 0.0008f, METAL);
    t.prism({{575, 92}, {585, 92}, {598, 114}, {591, 119}, {580, 104}}, 0, 0.0040f, 0.0010f, METAL);
    t.strip({{550, 177}, {565, 178}, {585, 173}, {600, 163}, {611, 140}, {614, 115}, {608, 98}, {604, 84}}, 2.0f, 2.0f, 0,
            0.0015f, METAL);
    tex = palette_texture({{OLIVE, 62, 67, 60}, {OLIVE_DARK, 47, 53, 43}, {METAL, 46, 50, 45}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = yc, m.muzzle_z = t.Z(1189);
    return &m;
}

// Model 24 Stielhandgranate, its profile traced on the photo 24-43_grenade.jpg (351 px = 36.5 cm; the head 7 cm across,
// 9.5 cm long, painted field grey; the narrow neck and the steel collar; the wooden handle; the screw cap at its end)
// and turned round its axis. Held in the fist by the handle, the head up (+y); the fist round the handle's lower part.
const vrhands::PistolModel *stick_grenade() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    // the photo lies on its side, the head at the left: x px -> up (y), the handle's lower end (x 342) at y -0.048 as
    // before; its half thickness in px -> the radius
    const float s = 0.365f / 351.0f;
    auto Y = [&](float x) { return -(x - 296.0f) * s; };
    auto R = [&](float px) { return px * s; };
    // the screw cap at the handle's end
    b.lathe({{0.0f, Y(362)}, {R(14.5f), Y(362)}, {R(15.7f), Y(359)}, {R(15.7f), Y(344)}, {R(14.9f), Y(341)}}, 0, METAL, 16);
    // the wooden handle: a little thicker towards its end
    b.lathe({{R(14.9f), Y(342)}, {R(15.4f), Y(300)}, {R(15.2f), Y(200)}, {R(14.9f), Y(137)}}, 0, WOOD_LIGHT, 16);
    // the steel collar where the handle screws into the head
    b.lathe({{R(14.4f), Y(137)}, {R(18.7f), Y(134)}, {R(19.2f), Y(121)}, {R(16.8f), Y(118)}}, 0, METAL, 16);
    // the head: the narrow neck, the step out to the can, the can with its rounded top
    b.lathe({{R(16.8f), Y(118)}, {R(26.0f), Y(116)}, {R(26.4f), Y(103)}, {R(31.7f), Y(101)}, {R(33.7f), Y(98)},
             {R(33.8f), Y(20)}, {R(33.2f), Y(15)}, {R(28.8f), Y(12)}, {R(19.2f), Y(11)}, {0.0f, Y(11)}},
            0, FIELD_GREY, 22);
    tex = palette_texture({{FIELD_GREY, 59, 65, 52}, {WOOD_LIGHT, 104, 86, 36}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = 0.22f, m.muzzle_z = 0.0f;
    return &m;
}

// Walther PPK with its suppressor, from a side photo (WaltherPPKSuppressed.jpg, its right side: the pistol, 318 px from
// the hammer to the slide's front, is 155 mm): x px from the left, y px from the top. The fist holds the grip (x 75,
// y 155). Each part is its outline traced on the photo, made solid with bevelled edges (Outline).
const vrhands::PistolModel *ppk() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.155f / 318.0f, 75, 155, -1};
    const float RIGHT = 1.0f, SLIDE = 0.0110f, FRAME = 0.0105f;
    // the slide: its top round (r 9 mm of its 11 mm half width, nearly a half circle, as a real PPK's) and its back,
    // small edges below; the grip grooves (both sides), the ejection port on the right, the sights
    // (26/11, the overlay's corrections sovrapposizione_ppk-correzioni.png: the slide began 33 px too far back, over the
    // ring hammer; the grip's back stood out behind the backstrap and missed its bottom corner; the frame hung under
    // the slide's front and missed the web between the grip and the trigger guard - the edges now measured on the
    // photo, its dark pixels column by column)
    t.rprism_f({{63, 29}, {66, 21}, {325, 18}, {330, 24}, {330, 72}, {63, 74}}, 0, SLIDE, 0.0090f, METAL,
               {1, 1, 1, 0.3f, 0.15f, 0.6f});
    for (int x = 64; x < 128; x += 6)
        for (float sd : {-1.0f, 1.0f})
            t.prism({{(float)x, 42}, {x + 3.0f, 42}, {x + 3.0f, 72}, {(float)x, 72}}, sd * (SLIDE + 0.0002f), 0.0005f, 0.0f,
                    METAL_LIGHT);
    t.prism({{158, 30}, {215, 30}, {215, 47}, {158, 47}}, RIGHT * (SLIDE + 0.0001f), 0.0004f, 0.0f, INK);  // (below the round top)
    t.prism({{73, 20}, {75, 13}, {83, 13}, {85, 20}}, 0, 0.0045f, 0.0010f, METAL);
    t.prism({{71, 24}, {72, 19}, {86, 19}, {87, 24}}, 0, 0.0058f, 0.0008f, METAL);  // (its base in the dovetail, 27/11)
    t.prism({{306, 18}, {308, 11}, {318, 11}, {320, 18}}, 0, 0.0015f, 0.0005f, METAL);
    // the ring hammer (its hole 7 px across at (46.5, 36.5)), the frame behind the slide and its tang over the hand
    t.ring(46.5f, 36.5f, 3.5f, 3.5f, 7, 0, 360, 14, 0, 0.0030f, 0.0008f, METAL);
    t.prism({{40, 44}, {64, 40}, {64, 106}, {42, 106}, {34, 98}, {30, 68}}, 0, FRAME, 0.0020f, METAL);
    t.prism({{50, 38}, {54, 32}, {63, 29}, {64, 44}, {50, 46}}, 0, FRAME, 0.0010f, METAL);  // (where the ring meets the slide)
    t.prism({{30, 68}, {34, 98}, {14, 92}, {11, 87}}, 0, FRAME, 0.0020f, METAL);
    // the frame under the slide: behind, then slices down to its measured lower edge (the web between the grip and
    // the trigger guard, the top of the guard's opening, the dust cover tapering to the slide's front)
    t.prism({{64, 72}, {127, 72}, {127, 104}, {64, 104}}, 0, FRAME, 0.0f, METAL);
    {
        const float P[][2] = {{126, 150}, {130, 146}, {134, 142}, {140, 141}, {157, 140}, {158, 104}, {160, 97}, {162, 94},
                              {164, 91}, {166, 90}, {168, 88}, {170, 88}, {172, 90}, {192, 90}, {194, 97}, {196, 93},
                              {198, 90}, {200, 87}, {202, 84}, {208, 84}, {210, 85}, {216, 85}, {218, 86}, {222, 87},
                              {224, 88}, {226, 89}, {228, 91}, {230, 92}, {232, 94}, {234, 97}, {236, 100}, {238, 107},
                              {240, 121}, {242, 114}, {244, 106}, {246, 101}, {248, 97}, {252, 94}, {260, 90}, {268, 85},
                              {276, 83}, {284, 79}, {292, 76}, {300, 75}, {310, 72}, {325, 72}};
        const int n = (int)(sizeof P / sizeof P[0]);
        for (int k = 0; k + 1 < n; k++)
            if (P[k + 1][1] > 72.5f || P[k][1] > 72.5f)
                t.prism({{P[k][0], 72}, {P[k + 1][0] + 0.5f, 72}, {P[k + 1][0] + 0.5f, P[k + 1][1]}, {P[k][0], P[k][1]}}, 0, FRAME,
                        0.0f, METAL);
    }
    // the trigger guard and the trigger, measured on the photo column by column (26/11, the overlay retouched: the
    // guard is not an ellipse - squarer, flat at its bottom, thick at its back corner; the trigger fuller at its root):
    // x px, top and bottom of the guard's lower part / of the trigger
    {
        const float G[][3] = {{158, 119, 139}, {160, 123, 139}, {162, 127, 140}, {164, 130, 140}, {166, 131, 141},
                              {168, 132, 141}, {170, 134, 141}, {172, 135, 141}, {174, 136, 142}, {176, 137, 142},
                              {180, 138, 142}, {186, 139, 143}, {208, 139, 143}, {210, 138, 142}, {214, 138, 142},
                              {216, 138, 141}, {218, 137, 140}, {220, 136, 140}, {222, 135, 139}, {224, 134, 138},
                              {226, 133, 137}, {228, 132, 136}, {230, 130, 135}, {232, 128, 133}, {234, 125, 131},
                              {236, 121, 128}, {238, 113, 125}, {240, 104, 121}};
        const float T[][3] = {{172, 88, 91}, {174, 88, 94}, {176, 88, 97}, {178, 88, 98}, {180, 88, 100}, {182, 88, 101},
                              {184, 88, 111}, {186, 88, 118}, {188, 88, 121}, {190, 88, 124}, {192, 88, 126},
                              {194, 112, 128}, {196, 118, 130}, {198, 122, 131}, {200, 125, 132}, {202, 127, 133},
                              {204, 128, 133}, {206, 129, 134}, {208, 130, 134}, {210, 131, 134}, {212, 132.5f, 134.5f}};
        auto slices = [&](const float (*A)[3], int n, float hw) {
            for (int k = 0; k + 1 < n; k++)
                t.prism({{A[k][0], A[k][1]}, {A[k + 1][0] + 0.3f, A[k + 1][1]}, {A[k + 1][0] + 0.3f, A[k + 1][2] + 0.5f},
                         {A[k][0], A[k][2] + 0.5f}}, 0, hw, 0.0f, METAL);
        };
        slices(G, (int)(sizeof G / sizeof G[0]), 0.0045f);
        slices(T, (int)(sizeof T / sizeof T[0]), 0.0030f);
    }
    // the grip: the frame round it (two pieces, joined flat at y 150: its back curves), the black checkered plates
    // with the screw, the magazine's base and finger rest
    t.rprism({{42, 104}, {130, 96}, {126, 150}, {33, 150}}, 0, 0.0098f, 0.0070f, METAL, {0, 2});
    t.rprism({{33, 150}, {126, 150}, {110, 228}, {7, 228}, {6, 212}, {14, 188}, {25, 166}}, 0, 0.0098f, 0.0070f, METAL, {0});
    const float PL = 0.0098f, PH = 0.0028f;  // the plates: 25 mm across, as a real PPK's grip
    // the plates' back edge (px x at height y)
    auto plate_back = [](float y) { return y < 135 ? 50 - (y - 108) * 12 / 27.0f : y < 195 ? 38 - (y - 135) / 3.0f : 18 + (y - 195) * 4 / 27.0f; };
    for (float sd : {-1.0f, 1.0f}) {
        t.rprism({{50, 108}, {118, 108}, {114, 150}, {100, 222}, {22, 222}, {18, 195}, {38, 135}}, sd * (PL + PH / 2 - 0.0004f),
                 PH / 2, 0.0012f, GRIP_BLACK);
        for (float y = 114; y < 218; y += 6) {  // the checkering: a grid of fine ridges
            float xf = y < 150 ? 116 - (y - 108) * 0.1f : 114 - (y - 150) * 0.19f, xb = plate_back(y + 0.8f);
            t.prism({{xb + 2, y}, {xf - 2, y}, {xf - 2, y + 1.6f}, {xb + 2, y + 1.6f}}, sd * (PL + PH + 0.0001f), 0.0003f,
                    0.0f, METAL);
        }
        for (float x = 22; x < 114; x += 6) {
            // from the plate's back edge (where it passes this x) down to its bottom
            float y0 = 112;
            if (x < 50) y0 = std::max(112.0f, x >= 38 ? 108 + (50 - x) * 27 / 12.0f : 135 + (38 - x) * 3) + 2;
            // ... down to its bottom or its slanted front edge (118,108)-(114,150)-(100,222), whichever comes first
            // (27/11: the front ridges ran down past that edge, out of the plate)
            float xr = x + 1.6f + 2;
            float y1 = 218;
            if (xr > 114) y1 = std::min(y1, 108 + (118 - xr) * 42 / 4.0f);
            else if (xr > 100) y1 = std::min(y1, 150 + (114 - xr) * 72 / 14.0f);
            if (x < 20 || y0 > 214 || y1 < y0 + 2) continue;
            t.prism({{x, y0}, {x + 1.6f, y0}, {x + 1.6f, y1}, {x, y1}}, sd * (PL + PH + 0.0001f), 0.0003f, 0.0f, METAL);
        }
        t.disc(54, 169, 10, sd * (PL + PH + 0.0004f), 0.0006f, METAL_LIGHT);
    }
    t.prism({{35, 228}, {41, 228}, {40, 235}, {36, 240}}, 0, 0.0030f, 0.0005f, METAL);  // (the small heel under the grip)
    t.prism({{46, 228}, {108, 228}, {118, 258}, {105, 263}, {48, 250}, {46, 244}}, 0, 0.0100f, 0.0020f, METAL);
    // the suppressor: the coupling on the barrel, the tube with its rounded ends, the bore
    const float SY = t.Y(41);
    b.bar(t.Z(326), t.Z(340), SY, 0.0085f, METAL, 14);
    b.bar(t.Z(338), t.Z(343), SY, 0.0118f, METAL, 18);
    b.bar(t.Z(342), t.Z(585), SY, 0.0128f, METAL, 18);
    b.bar(t.Z(584), t.Z(590), SY, 0.0118f, METAL, 18);
    b.bar(t.Z(590), t.Z(591.5f), SY, 0.0035f, INK, 12);
    tex = palette_texture({{METAL, 40, 38, 49}, {METAL_LIGHT, 67, 67, 78}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = SY, m.muzzle_z = t.Z(591.5f);
    // 7.65 mm cases to the right; the magazine (85 x 26 x 11 mm) up the grip from (78, 228) towards (72, 110) px
    eject(m, 0.009f, SY + 0.012f, t.Z(200), 1.0f, 0.8f, 0.2f, 0.0045f, 0.017f);
    magwell(m, t.Y(228), t.Z(78), t.Y(110), t.Z(72), 0.085f, 0.026f, 0.011f);
    return &m;
}

// Walther P38, from a side photo (P38Black.jpg: its left side, the muzzle at the left; 630 px from the muzzle to the
// frame's back are 216 mm): x px from the left, y px from the top. The fist holds the grip (x 550, y 245). Each part is
// its outline traced on the photo (px), made solid across the gun with its edges bevelled (prism); the left side's
// levers stand out of the left face (-x).
const vrhands::PistolModel *p38() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.216f / 630.0f, 550, 245, 1};
    const float s = t.s;
    auto Z = [&](float x) { return t.Z(x); };
    auto Y = [&](float y) { return t.Y(y); };
    auto prism = [&](std::initializer_list<std::pair<float, float>> px, float xc, float hw, float ch, int col) {
        t.prism(px, xc, hw, ch, col);
    };
    auto strip = [&](const std::vector<std::pair<float, float>> &pts, float w0, float w1, float xc, float hw, int col) {
        t.strip(pts, w0, w1, xc, hw, col);
    };
    auto ring = [&](float cx, float cy, float rx, float ry, float th, float d0, float d1, int segs, float xc, float hw,
                    float ch, int col) { t.ring(cx, cy, rx, ry, th, d0, d1, segs, xc, hw, ch, col); };
    const float SLIDE = 0.0140f, FRAME = 0.0105f, LEFT = -1.0f;
    // the barrel: out of the slide and seen in its open top, the band at the muzzle and the bore
    const float BY = Y(51), BR = 19.5f * s;
    b.bar(Z(14), Z(380), BY, BR, METAL, 16);
    b.bar(Z(9), Z(58), BY, BR * 1.05f, METAL, 16);
    for (float x : {20.0f, 36.0f, 52.0f}) b.bar(Z(x), Z(x + 1.5f), BY, BR * 1.07f, METAL_LIGHT, 16);
    b.bar(Z(8), Z(9.5f), BY, BR * 0.42f, INK, 12);
    // the front sight: a blade on the barrel, sloping down at its back
    prism({{20, 6}, {27, 3}, {33, 5}, {54, 31}, {54, 36}, {20, 36}}, 0, 0.0019f, 0.0005f, METAL);
    // the slide: its front, the open middle (the side walls under the barrel's top), the rear with the sights
    // (sections measured on a reference model, walther_p38.glb, scaled to 216 mm: the slide 28-29 mm wide, its top a
    // flat ~8 mm wide with 45-degree bevels down ~10 mm to the sides; the bottom edges small)
    t.eprism({{205, 30}, {211, 22}, {241, 22}, {241, 99}, {205, 99}}, 0, SLIDE, 0.0090f, METAL, {1, 1, 0, 0.15f, 0.3f});
    t.eprism({{238, 38}, {380, 38}, {380, 99}, {238, 99}}, 0, SLIDE, 0.0060f, METAL, {1, 0, 0.2f, 0});
    t.eprism({{377, 26}, {383, 20}, {592, 20}, {600, 30}, {600, 99}, {377, 99}}, 0, SLIDE, 0.0095f, METAL,
             {1, 1, 1, 0.3f, 0.15f, 0});
    prism({{552, 8}, {575, 8}, {578, 22}, {549, 22}}, 0, 0.0055f, 0.0012f, METAL);  // rear sight
    b.block(Z(560), Z(567), Y(7), Y(16), Y(7), Y(16), 0.0012f, 0.0012f, INK);         // its notch
    // the slanted grooves at the slide's back (both sides) and the safety / decocking lever on its left
    for (int i = 0; i < 9; i++) {
        float x = 540.0f + i * 7.0f;
        for (float sd : {-1.0f, 1.0f})
            prism({{x + 6, 50}, {x + 9, 50}, {x - 1, 95}, {x - 4, 95}}, sd * (SLIDE + 0.0003f), 0.0004f, 0.0f, METAL_LIGHT);
    }
    prism({{512, 50}, {520, 42}, {538, 40}, {550, 48}, {550, 62}, {538, 68}, {522, 66}}, LEFT * (SLIDE + 0.0012f), 0.0016f,
          0.0007f, METAL);
    // the hammer: its body and the spur curving back
    prism({{597, 46}, {610, 38}, {618, 50}, {606, 84}, {597, 84}}, 0, 0.0042f, 0.0010f, METAL);
    prism({{608, 41}, {622, 24}, {633, 21}, {634, 27}, {618, 49}}, 0, 0.0040f, 0.0010f, METAL);
    // the frame under the slide (its front sloping down to the guard) and over the grip, out to the tang behind
    prism({{212, 98}, {445, 98}, {448, 130}, {300, 130}, {244, 120}, {212, 108}}, 0, FRAME, 0.0015f, METAL);
    prism({{440, 98}, {600, 98}, {645, 110}, {643, 122}, {610, 130}, {440, 132}}, 0, FRAME, 0.0015f, METAL);
    // the takedown lever and the slide stop, on the left
    prism({{232, 104}, {290, 102}, {298, 108}, {292, 116}, {236, 116}}, LEFT * (FRAME + 0.0010f), 0.0012f, 0.0005f,
          METAL_LIGHT);
    prism({{414, 104}, {468, 102}, {476, 110}, {468, 122}, {420, 120}}, LEFT * (FRAME + 0.0010f), 0.0012f, 0.0005f, METAL);
    // the frame where the photo shows it and the model had nothing (the green of sovrapposizione_p38da fixare.png): behind
    // the slide's back under the hammer; in front of the guard, sloping from under the slide down into the guard's
    // front, and the guard's front bar thicker; above the guard's opening at its front and behind the trigger; the web
    // between the guard's back and the grip's front strap
    prism({{606, 73}, {612, 78}, {619, 89}, {625, 98}, {632, 106}, {598, 106}, {597, 84}}, 0, FRAME, 0.0015f, METAL);
    prism({{234, 117}, {300, 121}, {300, 157}, {288, 159}, {262, 138}}, 0, FRAME, 0.0015f, METAL);
    prism({{288, 156}, {312, 157}, {311, 186}, {302, 190}, {290, 165}}, 0, 0.0048f, 0.0008f, METAL);
    prism({{311, 128}, {335, 128}, {335, 131}, {312, 151}}, 0, FRAME, 0.0012f, METAL);
    prism({{393, 128}, {433, 128}, {433, 153}, {428, 150}}, 0, FRAME, 0.0012f, METAL);
    prism({{446, 156}, {454, 156}, {457, 205}, {459, 241}, {418, 208}}, 0, FRAME, 0.0012f, METAL);
    // the trigger guard: an oval below the frame (its lower part, from the front round to the back), its front and back
    // rising into the frame
    ring(372, 172, 67, 38, 9, 160, -20, 18, 0, 0.0048f, 0.0008f, METAL);
    prism({{296, 124}, {311, 124}, {311, 162}, {296, 166}}, 0, 0.0048f, 0.0008f, METAL);
    prism({{432, 128}, {450, 128}, {448, 162}, {434, 160}}, 0, 0.0048f, 0.0008f, METAL);
    // the trigger: a curved blade, its tip forward
    strip({{388, 124}, {384, 146}, {375, 168}, {362, 188}, {346, 202}, {334, 205}}, 11.0f, 6.0f, 0, 0.0036f, METAL);
    // the grip: the frame's straps round it, the black grooved plates on both sides with their screw, the magazine's
    // base and the lanyard ring on the left
    // The grip's back strap follows the photo's edge (measured row by row on P38Black.jpg): from the tang it curves in to
    // x 583 at y 170 and out again to 634 at y 296 (before: a straight back, up to 14 mm too far back above - the red of
    // sovrapposizione_p38da fixare.png). A curve in is not a convex outline: the grip and its plates are built in
    // horizontal slices, their joints kept straight (flat) so the rounded section runs on without a pinch.
    static const float BACK[][2] = {{126, 630}, {134, 613}, {140, 598}, {146, 589}, {152, 586}, {164, 584}, {176, 583},
                                    {188, 587}, {200, 593}, {212, 598}, {224, 607}, {236, 611}, {248, 616}, {260, 620},
                                    {272, 625}, {284, 629}, {296, 634}, {308, 636}, {320, 637}, {338, 639}, {356, 639},
                                    {374, 637}, {394, 636}};
    const int NB = sizeof BACK / sizeof BACK[0];
    auto back = [&](float y) {
        if (y <= BACK[0][0]) return BACK[0][1];
        for (int k = 0; k + 1 < NB; k++)
            if (y <= BACK[k + 1][0])
                return BACK[k][1] + (y - BACK[k][0]) / (BACK[k + 1][0] - BACK[k][0]) * (BACK[k + 1][1] - BACK[k][1]);
        return BACK[NB - 1][1];
    };
    auto slices = [&](float y0, float y1, float xf0, float xf1, float inset, float yb_last, float xc, float hw, float r, int layers,
                      int col) {
        std::vector<float> ys;
        ys.push_back(y0);
        for (int k = 0; k < NB; k++)
            if (BACK[k][0] > y0 + 2 && BACK[k][0] < y1 - 2) ys.push_back(BACK[k][0]);
        ys.push_back(y1);
        for (size_t k = 0; k + 1 < ys.size(); k++) {
            float ya = ys[k], yb = ys[k + 1];
            float fa = xf0 + (xf1 - xf0) * (ya - y0) / (y1 - y0), fb = xf0 + (xf1 - xf0) * (yb - y0) / (y1 - y0);
            float ybf = k + 2 == ys.size() ? yb_last : yb;  // the bottom's front corner (the base slopes a little)
            std::vector<std::pair<float, float>> v = {{fa, ya}, {back(ya) - inset, ya}, {back(yb) - inset, yb}, {fb, ybf}};
            std::vector<int> flat;
            if (k > 0) flat.push_back(0);
            if (k + 2 < ys.size()) flat.push_back(2);
            t.prism_v(v, xc, hw, std::min(r, hw), col, layers, flat);
        }
    };
    // (26/11: the grip 30 mm across, was 36 - too thick in the hand without the hands drawn; PSXVR_P38_GRIP=half_mm)
    float GH = 0.0150f;
    if (const char *e = getenv("PSXVR_P38_GRIP")) GH = (float)atof(e) / 1000.0f;
    const float PH = 0.0045f, PL = GH - PH;  // the plates: their inner face on the frame, their thickness
    slices(126, 394, 447, 476, 0, 398, 0, PL + 0.0005f, std::min(0.0090f, PL), 5, METAL);
    for (float sd : {-1.0f, 1.0f}) {
        slices(138, 386, 458, 484, 6, 388, sd * (PL + PH / 2 - 0.0004f), PH / 2, 0.0012f, 1, GRIP_BLACK);
        for (float y = 146; y < 382; y += 7) {  // the grooves: fine ridges across each plate
            float f = (y - 138.0f) / 250.0f;
            float xf = 461 + 26 * f;
            float xb = back(y + 1.3f) - 6;
            if (y > 212 && y < 238 && xf < 557) {  // round the screw: the ridge in two
                prism({{xf, y}, {553, y}, {553, y + 2.6f}, {xf, y + 2.6f}}, sd * (PL + PH + 0.0001f), 0.0004f, 0.0f, METAL);
                prism({{581, y}, {xb - 4, y}, {xb - 4, y + 2.6f}, {581, y + 2.6f}}, sd * (PL + PH + 0.0001f), 0.0004f, 0.0f,
                      METAL);
                continue;
            }
            prism({{xf, y}, {xb - 4, y}, {xb - 4, y + 2.6f}, {xf, y + 2.6f}}, sd * (PL + PH + 0.0001f), 0.0004f, 0.0f,
                  METAL);
        }
        prism({{557, 225}, {562, 214}, {572, 214}, {577, 225}, {572, 236}, {562, 236}}, sd * (PL + PH + 0.0003f), 0.0007f,
              0.0004f, METAL_LIGHT);
        b.block(Z(559), Z(575), Y(224), Y(226.5f), Y(224), Y(226.5f), 0.0004f, 0.0004f, INK, sd * (PL + PH + 0.0010f));
    }
    prism({{474, 391}, {636, 391}, {641, 404}, {636, 411}, {474, 411}}, 0, PL + 0.0003f, 0.0015f, METAL);  // (was 0.0128)
    ring(590, 376, 15, 15, 3.5f, 0, 360, 14, LEFT * (PL + PH + 0.0012f), 0.0010f, 0.0003f, METAL_LIGHT);
    // the pistol in the hand: where the fist point traced on the photo puts it (26/11: back there - the hands are not
    // drawn; with them it was 2 cm back and 1 cm right: PSXVR_P38_SHIFT=0.010,0.020). PSXVR_P38_SHIFT=right_m,back_m.
    float shx = 0.0f, shz = 0.0f;
    if (const char *e = getenv("PSXVR_P38_SHIFT")) sscanf(e, "%f,%f", &shx, &shz);
    for (size_t k = 0; k < b.mesh.size(); k += 8) b.mesh[k] += shx, b.mesh[k + 2] += shz;
    tex = palette_texture({{METAL, 41, 36, 43}, {METAL_LIGHT, 75, 72, 80}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_x = shx, m.muzzle_y = BY, m.muzzle_z = Z(8) + shz;  // the laser along the shifted barrel
    // 9 x 19 mm cases thrown up and to the left (the P38's port is on the slide's top left); the 8-round magazine
    // (115 x 32 x 13 mm) up the grip from the well's bottom (x 548, y 395 on the photo) towards (522, 140)
    eject(m, shx - 0.006f, BY + 0.014f, Z(470) + shz, -1.0f, 1.2f, 0.2f, 0.0049f, 0.019f);
    magwell(m, Y(395), Z(548) + shz, Y(140), Z(522) + shz, 0.115f, 0.032f, 0.013f, shx);
    // the index stretched forward to the trigger (it lies further forward than the hand's own pose reached, and the
    // bent finger stood out to the side): less curl. PSXVR_P38_INDEX=curl,pull,splay,roll,bend to try others.
    // (25/11, measured in the model's frame with HANDS_TIPLOG: the knuckle is on the frame's right side, 3.3 cm off
    // the middle, the trigger 4-5 cm ahead of it: the first bone along the frame's right side at the trigger's height,
    // the last two bent round the trigger - before, the finger ran across the gun at the barrel's height and out the
    // left side by 2.7 cm)
    m.index_curl = 0.05f, m.index_pull = 0.30f, m.index_splay = -0.35f, m.index_roll = -0.30f, m.index_bend = 1.05f;
    if (const char *e = getenv("PSXVR_P38_INDEX"))
        sscanf(e, "%f,%f,%f,%f,%f", &m.index_curl, &m.index_pull, &m.index_splay, &m.index_roll, &m.index_bend);
    return &m;
}

// Thompson M1, from a side photo (1200px-Tommy_m1.jpg: its right side, the muzzle at the right; 1176 px from the butt
// to the muzzle are 813 mm): x px from the left, y px from the top. The fist holds the pistol grip (x 543, y 210); the
// other hand the horizontal fore-grip (0.19-0.41 m ahead) or the magazine. Grey (parkerized) receiver and barrel,
// walnut stock, grip and fore-grip, a blued box magazine.
const vrhands::PistolModel *thompson() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.813f / 1176.0f, 543, 210, -1};
    const float s = t.s, RIGHT = 1.0f, RCV = 0.0180f;
    // the butt stock: its broad back and the neck to the receiver; the butt plate, the stock's bolt, the sling swivel
    t.rprism({{14, 181}, {200, 143}, {200, 273}, {110, 321}, {32, 352}, {16, 342}}, 0, 0.0200f, 0.0160f, WOOD, {1, 5});
    t.rprism({{198, 143}, {286, 120}, {302, 124}, {330, 132}, {330, 214}, {198, 274}}, 0, 0.0175f, 0.0140f, WOOD, {3, 5});
    t.rprism({{330, 132}, {345, 118}, {474, 116}, {474, 150}, {330, 214}}, 0, 0.0175f, 0.0140f, WOOD, {2, 4});
    t.prism({{10, 182}, {16, 181}, {18, 343}, {12, 345}}, 0, 0.0190f, 0.0015f, METAL);
    for (float sd : {-1.0f, 1.0f}) t.disc(395, 133, 9, sd * 0.0180f, 0.0012f, METAL);
    t.ring(108, 330, 8, 5, 3, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    // the receiver: the upper with its rear sight's guard ears, the cocking slot and knob on the right; the lower
    // (trigger housing) under it
    t.prism({{333, 54}, {338, 48}, {688, 48}, {698, 53}, {818, 53}, {818, 106}, {333, 106}}, 0, RCV, 0.0030f, METAL_LIGHT);
    t.prism({{372, 50}, {381, 16}, {420, 16}, {454, 44}, {454, 50}}, 0, 0.0075f, 0.0015f, METAL_LIGHT);
    t.prism({{386, 22}, {402, 22}, {402, 34}, {386, 34}}, 0, 0.0078f, 0.0f, INK);  // the peep sight's opening
    t.prism({{512, 61}, {662, 61}, {662, 76}, {512, 76}}, RIGHT * (RCV + 0.0001f), 0.0003f, 0.0f, INK);
    t.disc(658, 68, 8, RIGHT * (RCV + 0.0045f), 0.0045f, METAL_LIGHT);
    for (float sd : {-1.0f, 1.0f})  // the step along the receiver's side
        t.prism({{340, 86}, {815, 86}, {815, 90}, {340, 90}}, sd * (RCV + 0.0002f), 0.0004f, 0.0f, METAL);
    t.prism({{468, 104}, {700, 104}, {700, 140}, {604, 142}, {474, 132}}, 0, 0.0150f, 0.0025f, METAL_LIGHT);
    // the selector and safety levers on the right side
    t.prism({{530, 105}, {556, 102}, {560, 110}, {534, 114}}, RIGHT * (0.0150f + 0.0012f), 0.0012f, 0.0004f, METAL);
    t.prism({{572, 110}, {598, 108}, {600, 116}, {574, 119}}, RIGHT * (0.0150f + 0.0012f), 0.0012f, 0.0004f, METAL);
    // the trigger guard (its lower half) and the trigger
    t.ring(645, 160, 34, 20, 8, 0, 180, 14, 0, 0.0055f, 0.0010f, METAL_LIGHT);
    t.prism({{603, 136}, {613, 136}, {613, 162}, {603, 162}}, 0, 0.0055f, 0.0010f, METAL_LIGHT);
    t.strip({{640, 138}, {637, 152}, {631, 165}, {623, 175}}, 8.0f, 5.0f, 0, 0.0035f, METAL);
    // the pistol grip, sloping back
    t.rprism({{524, 136}, {600, 146}, {603, 182}, {578, 230}, {550, 290}, {530, 289}, {490, 263}, {478, 236}, {481, 214}},
             0, 0.0160f, 0.0125f, WOOD, {0});
    // the magazine well and the box magazine
    t.prism({{668, 84}, {750, 84}, {750, 110}, {746, 188}, {668, 188}}, 0, 0.0160f, 0.0020f, METAL_LIGHT);
    t.prism({{680, 186}, {740, 186}, {740, 300}, {680, 300}}, 0, 0.0125f, 0.0015f, GRIP_BLACK);
    t.prism({{676, 299}, {744, 299}, {744, 307}, {676, 307}}, 0, 0.0135f, 0.0010f, METAL);
    // the barrel, the front sight's collar and blade at the muzzle, the bore
    const float BY = t.Y(65), BR = 10.0f * s;
    b.bar(t.Z(810), t.Z(1186), BY, BR, METAL_LIGHT, 16);
    b.bar(t.Z(1160), t.Z(1186), BY, BR * 1.55f, METAL_LIGHT, 16);
    t.prism({{1166, 50}, {1172, 36}, {1182, 36}, {1186, 50}}, 0, 0.0018f, 0.0005f, METAL_LIGHT);
    b.bar(t.Z(1186), t.Z(1187.5f), BY, BR * 0.55f, INK, 12);
    // the horizontal fore-grip under the barrel, a finger groove along each side, and its sling swivel
    t.rprism({{820, 74}, {1128, 72}, {1135, 80}, {1135, 118}, {1128, 128}, {1050, 130}, {890, 132}, {822, 132}}, 0,
             0.0210f, 0.0160f, WOOD);
    for (float sd : {-1.0f, 1.0f})
        t.prism({{860, 96}, {1100, 96}, {1100, 101}, {860, 101}}, sd * 0.0208f, 0.0006f, 0.0f, WOOD_DARK);
    t.ring(1068, 134, 9, 5, 3, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    tex = palette_texture({{WOOD, 69, 48, 35}, {WOOD_DARK, 52, 36, 26}, {METAL, 73, 69, 70}, {METAL_LIGHT, 100, 101, 102}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = t.Z(1187.5f);
    {  // the spent cases (the ejection port, right side)
        const float MY = m.muzzle_y;
        eject(m, 0.012f, MY + 0.008f, -0.09f, 1.0f, 0.6f, 0.2f, 0.0060f, 0.023f);
    }
    return &m;
}

// Colt M1911A1, traced on a side photo of its left side (M1911Colt.jpg, 1 Dec: the muzzle x 13 at the left to the grip
// safety's tang x 686 = 210 mm, 0.313 mm a px; x px from the left, y px from the top) with the overlay method; the
// widths are the real pistol's (slide 23.2 mm, frame 20, grips 32). The thumb safety and the slide stop on the left (in
// the photo), the ejection port on the right. The fist holds the grip (x 558, y 277: where the old model, traced on
// the reference m1911a1.glb, had it).
const vrhands::PistolModel *m1911() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.210f / 673.0f, 558, 277, 1};
    const float SLIDE = 0.0116f, FRAME = 0.0100f, RIGHT = 1.0f, LEFT = -1.0f;
    // the slide: its long rear part and the deeper front round the recoil spring's plug (the step at x 148), its top
    // rounded; the grooves at the back (both sides), the ejection port on the right, the sights
    // (1 Dec, corrections: its top 4 px lower from x 306 to 410, as the photo; its back corner rounder)
    t.rprism_f({{148, 23}, {306, 23}, {306, 101}, {148, 101}}, 0, SLIDE, 0.0080f, METAL_LIGHT, {1, 0, 0.15f, 0});
    t.rprism_f({{304, 27}, {412, 27}, {412, 101}, {304, 101}}, 0, SLIDE, 0.0080f, METAL_LIGHT, {1, 0, 0.15f, 0});
    t.rprism_f({{410, 24}, {588, 24}, {595, 32}, {603, 40}, {610, 50}, {612, 62}, {612, 100}, {410, 101}}, 0, SLIDE, 0.0080f,
               METAL_LIGHT, {1, 1, 1, 1, 0.3f, 0.3f, 0.15f, 0});
    // (1 Dec, 3rd corrections: its front's top corner rounder, as measured on the photo: x 19 at y 32, 16 from y 42)
    t.rprism_f({{19, 30}, {23, 23}, {150, 23}, {150, 137}, {22, 137}, {16, 131}, {16, 42}}, 0, SLIDE, 0.0080f, METAL_LIGHT,
               {0.3f, 1, 0, 0.15f, 0.15f, 0.3f, 0.3f});
    for (int i = 0; i < 17; i++)
        for (float sd : {LEFT, RIGHT}) {
            float x = 462.0f + i * 6.0f;
            t.prism({{x, 46}, {x + 3, 46}, {x + 3, 99}, {x, 99}}, sd * (SLIDE + 0.0002f), 0.0004f, 0.0f, METAL);
        }
    t.prism({{255, 38}, {335, 38}, {335, 70}, {255, 70}}, RIGHT * (SLIDE + 0.0001f), 0.0004f, 0.0f, INK);
    t.prism({{33, 23}, {36, 17}, {56, 17}, {58, 23}}, 0, 0.0012f, 0.0003f, METAL);
    t.prism({{548, 25}, {550, 12}, {562, 12}, {565, 25}}, 0, 0.0050f, 0.0010f, METAL);
    // the barrel's bushing and the bore
    const float BY = t.Y(79);
    b.bar(t.Z(20), t.Z(12), BY, 0.0085f, METAL_LIGHT, 18);
    b.bar(t.Z(12), t.Z(11), BY, 0.0057f, INK, 14);
    // the frame under the slide (the dust cover in front), the hammer, the grip safety's tang
    t.eprism({{148, 101}, {612, 101}, {616, 148}, {420, 153}, {345, 153}, {300, 145}, {148, 144}}, 0, FRAME, 0.0015f, METAL_LIGHT,
             {0.5f, 1, 1, 1, 1, 1, 0.5f});
    // (the hammer and the tang measured on the photo row by row - 1 Dec, corrections)
    t.prism({{606, 47}, {630, 44}, {641, 39}, {650, 39}, {654, 45}, {644, 51}, {633, 57}, {624, 63}, {619, 69}, {615, 77},
             {613, 90}, {612, 97}, {606, 97}},
            0, 0.0040f, 0.0010f, METAL);
    t.rprism({{612, 99}, {616, 105}, {623, 117}, {631, 123}, {651, 129}, {678, 135}, {686, 147}, {685, 155}, {646, 159}, {630, 158},
              {612, 150}},
             0, 0.0090f, 0.0040f, METAL_LIGHT);
    // the thumb safety and the slide stop (its thumb piece and its pin) on the left
    t.prism({{560, 118}, {570, 105}, {600, 111}, {606, 124}, {575, 129}}, LEFT * (FRAME + 0.0012f), 0.0012f, 0.0005f, METAL);
    t.prism({{350, 112}, {420, 107}, {466, 108}, {466, 128}, {360, 130}, {348, 122}}, LEFT * (FRAME + 0.0012f), 0.0012f,
            0.0005f, METAL);
    t.disc(456, 207, 10, LEFT * (FRAME + 0.0010f), 0.0010f, METAL);
    // the trigger guard (round the trigger, out of the frame) and the trigger
    // (1 Dec, corrections: measured on the photo - the hole x 320-413, y 150-228; the guard 8 px thick, its front
    // running up into the dust cover from x 286)
    t.ring(366, 189, 50, 42, 8, 20, 250, 18, 0, 0.0050f, 0.0010f, METAL_LIGHT);
    t.prism({{288, 144}, {350, 144}, {322, 160}, {311, 172}, {303, 156}}, 0, 0.0050f, 0.0010f, METAL_LIGHT);
    t.strip({{411, 154}, {411, 188}, {407, 222}}, 6.0f, 5.0f, 0, 0.0040f, METAL);
    // the grip: the frame round it (the back strap's checkered housing behind), the brown checkered plates with their
    // screws, the magazine's base, the lanyard loop
    // (its edges measured on the photo row by row, 1 Dec, after the corrections: 2 px in from the back strap, 3 px back
    // from the front strap, its bottom sloping up from y 440 at the front to 420 at the back) - in two: above and below
    // y 240 (the grip safety's hollow behind, the trigger's hole in front)
    t.rprism({{400, 146}, {612, 146}, {642, 158}, {628, 170}, {620, 180}, {615, 195}, {615, 210}, {617, 222}, {621, 232}, {625, 244},
              {448, 244}, {429, 236}, {404, 230}, {405, 224}, {411, 212}, {415, 200}, {416, 185}, {414, 170}, {408, 158}},
             0, FRAME, 0.0070f, METAL_LIGHT, {0, 9});
    t.rprism({{452, 240}, {624, 240}, {630, 252}, {634, 262}, {638, 280}, {645, 290}, {650, 300}, {662, 320}, {672, 340}, {681, 360},
              {688, 380}, {688, 405}, {684, 415}, {678, 419}, {662, 420}, {640, 421}, {620, 424}, {580, 431}, {540, 438}, {524, 440}, {521, 420},
              {513, 390}, {503, 360}, {494, 330}, {485, 300}, {476, 270}, {465, 250}},
             0, FRAME, 0.0070f, METAL_LIGHT, {0});
    const float PL = 0.0098f, PH = 0.0062f;  // the plates' inner face and thickness: 32 mm across
    for (float sd : {LEFT, RIGHT}) {
        t.rprism({{462, 125}, {480, 116}, {565, 116}, {590, 125}, {625, 215}, {660, 350}, {655, 414}, {640, 419}, {530, 431},
                  {520, 410}, {500, 310}},
                 sd * (PL + PH / 2), PH / 2, 0.0028f, BAKELITE);
        for (float y = 128; y < 428; y += 9) {  // the checkering: fine ridges across
            float xf = 470 + (y - 125) * 0.16f + 4, xb = (y < 215 ? 590 + (y - 125) * 0.39f : y < 350 ? 625 + (y - 215) * 0.26f : 655) - 4;
            t.prism({{xf, y}, {xb, y}, {xb, y + 3}, {xf, y + 3}}, sd * (PL + PH + 0.0001f), 0.0003f, 0.0f, METAL);
        }
        for (auto &sc : std::initializer_list<std::pair<float, float>>{{518, 153}, {600, 393}}) {
            t.ring(sc.first, sc.second, 11, 11, 4, 0, 360, 12, sd * (PL + PH + 0.0002f), 0.0005f, 0.0002f, BAKELITE);
            t.disc(sc.first, sc.second, 8, sd * (PL + PH + 0.0004f), 0.0006f, METAL_LIGHT);
        }
    }
    for (float y = 270; y < 420; y += 8) {  // the housing's checkering: a band along the back strap
        float back = y < 300 ? 636 + (y - 270) * 14 / 30.0f : y < 360 ? 650 + (y - 300) * 31 / 60.0f : y < 405 ? 681 + (y - 360) * 7 / 45.0f
                                                                                                 : 688 - (y - 405) * 10 / 15.0f;
        for (float sd : {LEFT, RIGHT})
            t.prism({{back - 22, y}, {back - 3, y}, {back - 3, y + 3}, {back - 22, y + 3}}, sd * (FRAME + 0.0001f), 0.0003f, 0.0f, METAL);
    }
    t.prism({{510, 433}, {545, 433}, {545, 442}, {512, 442}}, 0, 0.0105f, 0.0010f, METAL);
    {  // the lanyard loop under the housing: a ring facing back (1 Dec: it had been made along the grip), 9 mm across
        const float zc = t.Z(672), yc = t.Y(428), R = 0.0042f, w = 0.0008f;
        for (int i = 0; i < 14; i++) {
            float a0 = 6.2831853f * i / 14, a1 = 6.2831853f * (i + 1) / 14;
            float p[8][3] = {{R * cosf(a0) - w, yc + R * sinf(a0) + w, zc + w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, zc + w},
                             {R * cosf(a1) + w, yc + R * sinf(a1) - w, zc + w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, zc + w},
                             {R * cosf(a0) - w, yc + R * sinf(a0) + w, zc - w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, zc - w},
                             {R * cosf(a1) + w, yc + R * sinf(a1) - w, zc - w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, zc - w}};
            b.hexa(p, METAL);
        }
    }
    // (1 Dec, asked: the metal dark - blued, as the photo - it looked light grey)
    tex = palette_texture({{METAL, 26, 27, 29}, {METAL_LIGHT, 38, 40, 42}, {BAKELITE, 92, 52, 34}, {INK, 10, 10, 11}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = t.Z(11);
    // .45 ACP cases to the right; the 7-round magazine (110 x 31 x 14.5 mm) up the grip from its base (535, 432) along
    // the grip's front edge towards (453, 215)
    eject(m, 0.010f, BY + 0.010f, t.Z(295), 1.0f, 0.8f, 0.25f, 0.0060f, 0.023f);
    magwell(m, t.Y(432), t.Z(535), t.Y(215), t.Z(453), 0.110f, 0.031f, 0.0145f);
    return &m;
}

// Browning Automatic Rifle M1918A2, from a side photo (BAR.jpg: 1117 px from the butt to the flash hider = 1.214 m):
// x px from the left, y px from the top. The fist holds the wrist of the stock behind the trigger guard (x 285, y 88);
// the other hand the fore-end. Widths are the real rifle's (the reference model m1918a2_bar.glb, Sketchfab, only looked
// at; its side grip left out: the game has none). The charging handle and its slot on the left; the bipod's legs open.
const vrhands::PistolModel *bar() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 1.214f / 1117.0f, 285, 88, -1};
    const float LEFT = -1.0f, RCV = 0.0190f;
    // the stock (black, rounded), its butt plate and the hinged shoulder rest on top, the wrist's swell, the swivel
    t.prism({{18, 64}, {26, 62}, {28, 175}, {22, 176}}, 0, 0.0205f, 0.0020f, METAL);
    t.prism({{20, 58}, {28, 52}, {56, 58}, {52, 68}, {24, 70}}, 0, 0.0080f, 0.0015f, METAL);
    t.rprism({{24, 68}, {238, 48}, {238, 100}, {200, 108}, {150, 125}, {100, 150}, {50, 177}, {28, 174}}, 0, 0.0205f,
             0.0160f, BAKELITE, {1, 7});
    t.rprism({{228, 96}, {242, 92}, {252, 118}, {242, 124}, {226, 110}}, 0, 0.0165f, 0.0120f, BAKELITE);
    t.ring(122, 142, 6, 4, 2.5f, 0, 180, 8, 0, 0.0025f, 0.0005f, METAL);
    // the receiver (sloping down into the stock behind), its rear sight, the slot and the charging handle on the left,
    // the screws
    t.prism({{236, 48}, {262, 32}, {285, 20}, {505, 20}, {505, 94}, {300, 96}, {250, 96}, {236, 90}}, 0, RCV, 0.0030f,
            METAL_LIGHT);
    t.prism({{285, 20}, {290, 8}, {345, 8}, {350, 20}}, 0, 0.0100f, 0.0020f, METAL);
    t.prism({{300, 11}, {312, 11}, {312, 17}, {300, 17}}, 0, 0.0102f, 0.0f, INK);
    t.prism({{410, 26}, {492, 26}, {492, 40}, {410, 40}}, LEFT * (RCV + 0.0001f), 0.0003f, 0.0f, INK);
    t.prism({{412, 28}, {440, 26}, {445, 36}, {415, 38}}, LEFT * (RCV + 0.0025f), 0.0025f, 0.0008f, METAL);
    for (float sd : {-1.0f, 1.0f})
        for (auto &p : std::initializer_list<std::pair<float, float>>{{377, 58}, {480, 78}})
            t.disc(p.first, p.second, 4, sd * (RCV + 0.0005f), 0.0008f, METAL);
    // the trigger guard, the trigger, the housing in front of it (the magazine's catch), the magazine
    t.ring(340, 100, 22, 12, 5, -20, 200, 14, 0, 0.0050f, 0.0010f, METAL_LIGHT);
    t.strip({{340, 92}, {337, 102}, {342, 112}}, 5.0f, 3.5f, 0, 0.0035f, METAL);
    t.prism({{370, 90}, {420, 90}, {420, 112}, {372, 114}}, 0, 0.0140f, 0.0020f, METAL_LIGHT);
    // (the magazine: drawn by the VR - taken out and put in by hand, 5 Dec; below)
    // the wooden fore-end (rounded), its screw
    t.rprism({{505, 48}, {690, 47}, {697, 53}, {697, 92}, {690, 98}, {550, 100}, {510, 96}, {505, 90}}, 0, 0.0200f, 0.0150f,
             WOOD, {7});
    for (float sd : {-1.0f, 1.0f}) t.disc(630, 73, 3.5f, sd * 0.0201f, 0.0007f, METAL);
    // the barrel, the band holding the gas cylinder, the gas cylinder under it with its plug, the front sight's collar
    // and blade, the flash hider, the bore
    const float BY = t.Y(38);
    b.bar(t.Z(500), t.Z(900), BY, 0.0115f, METAL, 16);
    b.bar(t.Z(898), t.Z(1042), BY, 0.0105f, METAL, 16);
    t.prism({{895, 26}, {920, 26}, {920, 70}, {895, 70}}, 0, 0.0140f, 0.0020f, METAL);
    b.bar(t.Z(695), t.Z(945), t.Y(60), 0.0095f, METAL, 14);
    b.bar(t.Z(940), t.Z(953), t.Y(60), 0.0105f, METAL_LIGHT, 14);
    b.bar(t.Z(1000), t.Z(1040), BY, 0.0130f, METAL, 16);
    t.prism({{1008, 26}, {1012, 10}, {1030, 10}, {1034, 26}}, 0, 0.0040f, 0.0010f, METAL);
    b.bar(t.Z(1040), t.Z(1135), t.Y(36), 0.0145f, METAL, 18);
    b.bar(t.Z(1135), t.Z(1136.5f), t.Y(36), 0.0060f, INK, 12);
    // the bipod: its clamp behind the flash hider and the two legs folded back, as the game's model has them (save
    // 20261113_104303: each leg ~20 cm from the clamp towards the stock, 30 degrees out to its side and a little
    // down, a flat foot across its end)
    t.prism({{1040, 24}, {1075, 24}, {1075, 56}, {1040, 56}}, 0, 0.0170f, 0.0025f, METAL_LIGHT);
    for (float sd : {-1.0f, 1.0f}) {
        const float w = 0.0045f;
        float a[3] = {sd * 0.010f, t.Y(55), t.Z(1058)};
        float c[3] = {a[0] + sd * 0.098f, a[1] - 0.033f, a[2] + 0.168f};
        float p[8][3] = {{a[0] - w, a[1] + w, a[2]}, {a[0] + w, a[1] + w, a[2]}, {a[0] + w, a[1] - w, a[2]},
                         {a[0] - w, a[1] - w, a[2]}, {c[0] - w, c[1] + w, c[2]}, {c[0] + w, c[1] + w, c[2]},
                         {c[0] + w, c[1] - w, c[2]}, {c[0] - w, c[1] - w, c[2]}};
        b.hexa(p, METAL_LIGHT);
        // the foot: a plate across the barrel, standing, at the leg's end
        b.block(c[2] + 0.002f, c[2] - 0.002f, c[1] + 0.022f, c[1] - 0.022f, c[1] + 0.022f, c[1] - 0.022f, 0.030f, 0.030f,
                METAL_LIGHT, c[0]);
    }
    tex = palette_texture({{WOOD, 52, 39, 30}, {METAL, 71, 77, 77}, {METAL_LIGHT, 77, 83, 75}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = t.Y(36), m.muzzle_z = t.Z(1136.5f);
    {  // the spent cases (the ejection port, right side)
        const float MY = m.muzzle_y;
        eject(m, 0.014f, MY + 0.010f, -0.16f, 1.0f, 0.6f, 0.2f, 0.0060f, 0.063f);
    }
    // Manual reload (5 Dec, asked). The 20-round magazine straight up into the receiver, its front and back at x 403
    // and 487 (91 mm), 27 mm across, out of it down to y 178 (the photo's bottom slants from 168 to 188: its middle),
    // 2 cm of it inside above y 94. No handle to work: the BAR fires from an open bolt, held back after the last round
    // - a full magazine in and it fires again.
    m.mag = true, m.mag_outside = true, m.mag_plain = true;
    m.mag_axis[0] = 0, m.mag_axis[1] = 1, m.mag_axis[2] = 0;
    m.mag_base[0] = 0, m.mag_base[1] = t.Y(178), m.mag_base[2] = t.Z(445);
    m.mag_inside = 0.020f, m.mag_len = (178 - 94) * (1.214f / 1117.0f) + m.mag_inside;
    m.mag_depth = 84 * (1.214f / 1117.0f), m.mag_width = 0.0270f;
    m.mag_hold = 0;
    return &m;
}

// The papers: the game's Wehrpass, a booklet held by its top edge, hanging open below the hand with its spine across
// (as the game shows it: the front cover above the spine, the back cover below, both seen from outside, the covers'
// print turned on its side). Built shown: the top edge in the fist, its outside towards +Z, to the left of the hand;
// each cover 10 x 8.4 cm (the proportions of the game's texture). set_papers_shown places it each frame: at 0 shut
// (the back cover behind the front), upright in the fist with its face to the side; towards 1 it turns to face the
// player, comes down and the lower half unfolds.
// The covers wear the game's own texture, read from VRAM (papers_texture); until it is found, a card in plain colours.
static std::vector<float> doc_rest;   // the mesh as built
static std::vector<float> *doc_mesh = nullptr;
static size_t doc_fold_begin = 0, doc_fold_end = 0;  // the lower half's vertices (it unfolds)
static float doc_t = 0;  // how far shown
static float doc_clock = 0;  // seconds, for the sheet's stir
// (27/11: a sheet, 17 x 20 cm open - before a booklet 10 x 17)
static const float DOC_TOP = 0.010f, DOC_HALF = 0.100f, DOC_FOLD_Y = DOC_TOP - DOC_HALF, DOC_BOT = DOC_FOLD_Y - DOC_HALF;
static const float DOC_HW = 0.085f, DOC_XC = -0.064f, DOC_BACK_Z = -0.0006f;  // the fold: across, at its back
void set_papers_shown(float t) {
    if (!doc_mesh) return;
    t = doc_t = std::max(0.0f, std::min(1.0f, t));
    {
        static auto t0 = std::chrono::steady_clock::now();
        doc_clock = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
    }
    auto smooth = [](float a, float b, float x) {
        float u = std::max(0.0f, std::min(1.0f, (x - a) / (b - a)));
        return u * u * (3 - 2 * u);
    };
    float turn = smooth(0.0f, 0.6f, t), open = smooth(0.3f, 1.0f, t);
    float al = 3.14159265f * (1 - open);
    // a soft sheet (27/11: it opened stiff, as a card): the lower half bends along its length - the further from the
    // fold, the more open (it sags), most half way, flat when shut and when open: its direction at s from the fold
    // phi(s) = al - b s
    const float bend = 0.6f * sinf(3.14159265f * open), b = al * bend / DOC_HALF;
    float ph = 1.5707963f * (1 - turn), cp = cosf(ph), sp = sinf(ph);
    std::vector<float> &m = *doc_mesh;
    for (size_t i = 0; i < m.size(); i += 8) {
        float p[3] = {doc_rest[i], doc_rest[i + 1], doc_rest[i + 2]}, n[3] = {doc_rest[i + 3], doc_rest[i + 4], doc_rest[i + 5]};
        if (i >= doc_fold_begin && i < doc_fold_end) {  // folded up behind the upper half, bending (round the fold, x axis)
            float s = std::max(0.0f, DOC_FOLD_Y - p[1]), dz = p[2] - DOC_BACK_Z;
            float ph = al - b * s, c = cosf(ph), sn = sinf(ph);
            // the point along the bent sheet: the integral of its direction (straight down turned by phi)
            float py, pz;
            if (fabsf(b) < 1e-4f) py = -s * cosf(al), pz = -s * sinf(al);
            else py = -(sinf(al) - sinf(al - b * s)) / b, pz = -(cosf(al - b * s) - cosf(al)) / b;
            p[1] = DOC_FOLD_Y + py - dz * sn, p[2] = DOC_BACK_Z + pz + dz * c;
            float ny = n[1], nz = n[2];
            n[1] = ny * c - nz * sn, n[2] = ny * sn + nz * c;
        }
        // soft paper (27/11: it still looked a card): held at its top edge near the fist (x 0), the far side sags under
        // its weight, the sheet curls a little across and bows back along its length, and it stirs slightly - most when
        // open; nothing when shut
        if (open > 0) {
            float away = std::max(0.0f, -p[0]);                      // how far from the fist across ("far" is a Windows macro)
            float down = std::max(0.0f, DOC_TOP - p[1]);              // how far down from the top edge
            float cx = p[0] - DOC_XC;                                 // from the sheet's middle across
            float stir = 0.0025f * sinf(doc_clock * 2.6f + p[0] * 18.0f + p[1] * 9.0f);
            p[1] -= open * 0.9f * away * away * (0.4f + 4.0f * down);  // (sags more lower down)
            p[2] += open * (1.4f * cx * cx + 0.35f * down * down + stir * down * 6.0f);
            float nz0 = n[2];
            n[0] += open * -2.8f * cx * nz0, n[1] += open * -0.7f * down * nz0;  // (the shading follows the curl)
            float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (nl > 1e-6f) n[0] /= nl, n[1] /= nl, n[2] /= nl;
        }
        // the booklet turned round y (shut: its face to the side, along the forearm) and raised out of the fist
        float x = p[0], z = p[2];
        p[0] = x * cp + z * sp, p[2] = -x * sp + z * cp;
        p[1] += 0.05f * (1 - turn);
        float nx = n[0], nz = n[2];
        n[0] = nx * cp + nz * sp, n[2] = -nx * sp + nz * cp;
        for (int k = 0; k < 3; k++) m[i + k] = p[k], m[i + 3 + k] = n[k];
    }
}

static vrhands::PistolModel doc_model;
static Builder doc_plain, doc_tex;  // the card in plain colours, the booklet with the game's texture
static size_t doc_plain_fold[2], doc_tex_fold[2];
static void doc_use(Builder &b, const size_t fold[2]) {
    doc_rest = b.mesh;
    doc_mesh = &b.mesh;
    doc_fold_begin = fold[0], doc_fold_end = fold[1];
    set_papers_shown(doc_t);
    doc_model.nverts = (int)(b.mesh.size() / 8), doc_model.mesh = b.mesh.data();
}

const vrhands::PistolModel *papers() {
    static std::vector<unsigned char> tex;
    static bool built = false;
    if (built) return &doc_model;
    built = true;
    // (the camera in the other hand wears the weapons' textures: the atlas set even when no weapon was made yet)
    if (!getenv("PSXVR_NO_DETAIL")) vrhands::set_detail_atlas(ARMI_DETAIL, ARMI_TILES, ARMI_TILE, ARMI_TILE_M);
    const float hw = DOC_HW, xc = DOC_XC, top = DOC_TOP, fy = DOC_FOLD_Y, bot = DOC_BOT;
    const float z0 = DOC_BACK_Z, z1 = 0.0f, d0 = 0.0f, d1 = 0.0003f;  // the card's back and face, the print on the face
    Builder &b = doc_plain;
    auto mark = [&](float x, float y0, float y1, float w) { b.block(d0, d1, y0, y1, y0, y1, w, w, INK, x); };
    // the upper half: a dark emblem at the left, short lines of print at the right
    b.block(z0, z1, top, fy, top, fy, hw, hw, COVER, xc);
    {  // a stamped seal: a square ring and a mark in it
        const float ex = xc - 0.015f, ey0 = -0.014f, ey1 = -0.048f, r = 0.017f, w = 0.0025f;
        b.block(d0, d1, ey0, ey0 - w, ey0, ey0 - w, r, r, EMBLEM, ex);
        b.block(d0, d1, ey1 + w, ey1, ey1 + w, ey1, r, r, EMBLEM, ex);
        b.block(d0, d1, ey0, ey1, ey0, ey1, w / 2, w / 2, EMBLEM, ex - r + w / 2);
        b.block(d0, d1, ey0, ey1, ey0, ey1, w / 2, w / 2, EMBLEM, ex + r - w / 2);
        b.block(d0, d1, -0.026f, -0.036f, -0.026f, -0.036f, 0.007f, 0.007f, EMBLEM, ex);
    }
    for (int i = 0; i < 4; i++) mark(xc + 0.018f + i * 0.007f, -0.008f, -0.054f + i * 0.004f, 0.0012f);
    // the lower half (unfolds): its face lighter, heavy lines of print and finer ones under them
    doc_plain_fold[0] = b.mesh.size();
    const int NS = 14;  // (the lower half in strips across: it bends)
    for (int k = 0; k < NS; k++) {
        float ya = fy + (bot - fy) * k / NS, yb = fy + (bot - fy) * (k + 1) / NS;
        b.block(z0, z1, ya, yb, ya, yb, hw, hw, PAPER, xc);
    }
    mark(xc, fy - 0.010f, fy - 0.015f, 0.040f);
    mark(xc - 0.004f, fy - 0.020f, fy - 0.025f, 0.036f);
    for (int i = 0; i < 4; i++) mark(xc, fy - 0.034f - i * 0.009f, fy - 0.0355f - i * 0.009f, 0.044f);
    doc_plain_fold[1] = b.mesh.size();
    // the sheet (its print is the texture's): a fine grid of thin pieces, so it bends both ways as paper (27/11)
    const int NC = 10, NU = 10;
    auto grid = [&](Builder &g, float ya, float yb, int rows) {
        for (int k = 0; k < rows; k++)
            for (int c = 0; c < NC; c++) {
                float y0 = ya + (yb - ya) * k / rows, y1 = ya + (yb - ya) * (k + 1) / rows, cw = hw / NC;
                g.block(z0, z1, y0, y1, y0, y1, cw, cw, COVER, xc - hw + cw * (2 * c + 1));
            }
    };
    grid(doc_tex, top, fy, NU);
    doc_tex_fold[0] = doc_tex.mesh.size();
    grid(doc_tex, fy, bot, NS);
    doc_tex_fold[1] = doc_tex.mesh.size();
    tex = palette_texture();
    doc_model.tw = TW, doc_model.th = TH, doc_model.rgba = tex.data();
    doc_model.muzzle_y = 0.05f, doc_model.muzzle_z = -0.03f;
    doc_use(doc_plain, doc_plain_fold);
    return &doc_model;
}

// The game's picture of the papers (27/11): Underground's first-person papers are a sheet shown by a hand when Fire is
// pressed (the camera in the other); its texture lies in VRAM while the item is held - page 0x01e (896,256, 4 bits per
// texel), u 64..126 v 28..90, its CLUT 0x4320 (512,268) - recognised by a checksum of its texels. The folded sheet wears
// it: its upper half (in the fist) the sheet's top, the half that unfolds its bottom - open, the whole sheet; the back
// plain paper. (MOH's Wehrpass lay elsewhere: page 0x9e - never found here, the card stayed in plain colours.)
// Texture of the model: 64 x 68, the sheet in rows 0..62, under them the plain colours of the back and of the edges.
bool papers_texture(const uint16_t *vram) {
    static bool done = false;
    static std::vector<unsigned char> tex;
    if (done || !vram) return done;
    papers();
    const int PX = 896, PY = 256, U0 = 64, V0 = 28, IW = 63, IH = 63, TXW = 64, TXH = 68;
    auto texel = [&](int u, int v) { return (vram[(PY + v) * 1024 + PX + u / 4] >> ((u & 3) * 4)) & 15; };
    uint32_t h = 2166136261u;
    for (int v = V0; v < V0 + IH; v++)
        for (int u = U0; u < U0 + IW; u++) h = (h ^ (uint32_t)texel(u, v)) * 16777619u;
    if (h != 0xcf9cf63fu) return false;
    // Its CLUT is not always in the same place (29/11): after a game loaded from the memory card it lay at 0x7b10
    // (256,492), and 0x4320 held other data - the sheet came out in wrong colours. So the palette is recognised by
    // its 16 colours wherever it is (0x4320 first); until found, the plain card stays.
    static const uint16_t PAL[16] = {0xb5d8, 0xc25a, 0xd2db, 0xdb1c, 0xe35d, 0xce73, 0xe77c, 0xeb9e,
                                     0xe79d, 0xd6f9, 0xeb9d, 0xefbe, 0xe35b, 0xe77c, 0xdf3a, 0xd2d7};
    auto pal_at = [&](int x, int y) { return !memcmp(&vram[y * 1024 + x], PAL, sizeof PAL); };
    int CX = 512, CY = 268;
    if (!pal_at(CX, CY)) {
        CX = -1;
        for (int y = 0; y < 512 && CX < 0; y++)
            for (int x = 0; x < 1024; x += 16)
                if (pal_at(x, y)) { CX = x, CY = y; break; }
        if (CX < 0) return false;
    }
    done = true;
    tex.assign(TXW * TXH * 4, 255);
    double sum[3] = {0, 0, 0};
    for (int v = 0; v < IH; v++)
        for (int u = 0; u < IW; u++) {
            uint16_t c = vram[CY * 1024 + CX + texel(U0 + u, V0 + v)];
            unsigned char *o = &tex[(v * TXW + u) * 4];
            float rgb[3] = {(c & 31) * 255 / 31.0f, ((c >> 5) & 31) * 255 / 31.0f, ((c >> 10) & 31) * 255 / 31.0f};
            rgb[1] /= 1.03f, rgb[2] /= 1.18f;  // the VR hand's cooler light taken out (as palette_texture)
            for (int k = 0; k < 3; k++) o[k] = (unsigned char)std::min(255.0f, rgb[k] + 0.5f), sum[k] += rgb[k];
        }
    // the plain colours: 0 the edges (the sheet's average, a little darker), 1 its back (the average)
    const int n = IW * IH;
    const unsigned char plain[2][3] = {{(unsigned char)(sum[0] / n * 0.85), (unsigned char)(sum[1] / n * 0.85),
                                        (unsigned char)(sum[2] / n * 0.85)},
                                       {(unsigned char)(sum[0] / n), (unsigned char)(sum[1] / n), (unsigned char)(sum[2] / n)}};
    for (int y = 64; y < TXH; y++)
        for (int x = 0; x < 8; x++)
            for (int k = 0; k < 3; k++) tex[(y * TXW + x) * 4 + k] = plain[x / 4][k];
    std::vector<float> &m = doc_tex.mesh;
    for (size_t i = 0; i < m.size(); i += 8) {
        float x = m[i], y = m[i + 1], nz = m[i + 5], &tu = m[i + 6], &tv = m[i + 7];
        bool lower = i >= doc_tex_fold[0] && i < doc_tex_fold[1];
        if (nz > 0.9f) {
            float a = (x - (DOC_XC - DOC_HW)) / (2 * DOC_HW);
            float s = lower ? 0.5f + 0.5f * (DOC_FOLD_Y - y) / DOC_HALF : 0.5f * (1 - (y - DOC_FOLD_Y) / DOC_HALF);
            tu = (0.5f + a * (IW - 1)) / TXW, tv = (0.5f + s * (IH - 1)) / TXH;
        } else {
            tu = ((nz < -0.9f ? 4 : 0) + 2.0f) / TXW, tv = 66.0f / TXH;
        }
    }
    doc_model.tw = TXW, doc_model.th = TXH, doc_model.rgba = tex.data();
    doc_use(doc_tex, doc_tex_fold);
    doc_model.tex_rev++;
    return true;
}

// Mk 2 hand grenade, from the photo MK2_grenade_DoD.jpg (the body 59 mm across, 88 mm tall): the body's outline traced
// and turned round its axis as the core, with 6 rows of 8 raised segments on it; the yellow band at its neck, the fuze
// and the flat parts traced on the photo (the ears of the fuze's head, the lever down the side, the pull ring and the
// pin). Held in the fist, the body's centre at the origin.
const vrhands::PistolModel *grenade() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    // MK2_grenade_DoD.jpg: the body 270 px across = 59 mm; its axis at x 222, its centre (y 382) at the origin
    Outline t{b, 0.059f / 270.0f, 222, 382, 1};
    const float R_BAND_PX = 58, R_FUZE_PX = 41;  // the neck's yellow band, the fuze body (px)
    const float s = t.s;
    // the body's outline: its half width (px) at a height (px)
    // (measured on the photo's right edge, where the lever is not: the segments' outline, the grooves left out)
    const float out_t[][2] = {{182, 63}, {194, 69}, {206, 73}, {218, 77}, {230, 82}, {242, 87}, {254, 92}, {260, 94},
                              {268, 112}, {278, 121}, {290, 125}, {302, 128}, {320, 128}, {338, 133}, {356, 137},
                              {380, 137}, {398, 135}, {410, 136}, {428, 132}, {440, 128}, {458, 117}, {470, 120},
                              {488, 114}, {506, 105}, {518, 90}, {530, 93}, {548, 82}, {566, 70}, {572, 65}, {578, 40},
                              {582, 0}};
    auto out_r = [&](float py) {
        const int n = sizeof out_t / sizeof out_t[0];
        if (py <= out_t[0][0]) return out_t[0][1] * s;
        for (int i = 0; i + 1 < n; i++)
            if (py <= out_t[i + 1][0]) {
                float u = (py - out_t[i][0]) / (out_t[i + 1][0] - out_t[i][0]);
                return (out_t[i][1] + u * (out_t[i + 1][1] - out_t[i][1])) * s;
            }
        return 0.0f;
    };
    // the core under the segments (the grooves' depth), its neck with the yellow band and the bottom's plug
    {
        std::vector<std::pair<float, float>> prof = {{0.0f, t.Y(583)}};
        for (float py = 580; py >= 184; py -= 6) prof.push_back({out_r(py) * 0.86f, t.Y(py)});
        b.lathe(prof, 0, OLIVE_DARK, 24);
        b.lathe({{out_r(184) * 0.86f, t.Y(184)}, {R_BAND_PX * s, t.Y(184)}, {R_BAND_PX * s, t.Y(172)}, {0.0f, t.Y(172)}},
                0, LEVER, 20);
        b.lathe({{0.0f, t.Y(585)}, {0.0060f, t.Y(585)}, {0.0062f, t.Y(578)}}, 0, OLIVE_DARK, 12);
    }
    // the segments: 6 rows of 8 raised blocks, their outer faces on the body's outline (each made of two slices round
    // the body so it curves with it)
    const float rows[] = {184, 263, 329, 389, 449, 515, 578};
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 8; j++)
            for (int h = 0; h < 2; h++) {
                const float gap_a = 0.06f, gap_y = 6;
                float a0 = 6.2831853f * j / 8 + gap_a, a1 = 6.2831853f * (j + 1) / 8 - gap_a, am = (a0 + a1) / 2;
                float b0 = h ? am : a0, b1 = h ? a1 : am;
                float y0 = rows[i] + gap_y, y1 = rows[i + 1] - gap_y;
                float ri0 = out_r(y0) * 0.86f, ri1 = out_r(y1) * 0.86f, ro0 = out_r(y0), ro1 = out_r(y1);
                float ya = t.Y(y0), yb = t.Y(y1);
                float p[8][3] = {{ri0 * cosf(b0), ya, ri0 * sinf(b0)}, {ri0 * cosf(b1), ya, ri0 * sinf(b1)},
                                 {ri1 * cosf(b1), yb, ri1 * sinf(b1)}, {ri1 * cosf(b0), yb, ri1 * sinf(b0)},
                                 {ro0 * cosf(b0), ya, ro0 * sinf(b0)}, {ro0 * cosf(b1), ya, ro0 * sinf(b1)},
                                 {ro1 * cosf(b1), yb, ro1 * sinf(b1)}, {ro1 * cosf(b0), yb, ro1 * sinf(b0)}};
                b.hexa(p, OLIVE);
            }
    // the fuze: its round body and the ears of its head holding the lever's hinge
    b.lathe({{0.0f, t.Y(172)}, {R_FUZE_PX * s, t.Y(172)}, {R_FUZE_PX * s, t.Y(122)}, {(R_FUZE_PX - 6) * s, t.Y(76)},
             {0.0f, t.Y(74)}},
            0, METAL_LIGHT, 16);
    t.prism({{150, 74}, {170, 62}, {290, 64}, {306, 80}, {300, 112}, {160, 112}}, 0, 0.0060f, 0.0015f, METAL_LIGHT);
    // the lever: from its hinge over the top, down the side and out a little from the body
    t.strip({{305, 80}, {260, 66}, {200, 62}, {150, 70}, {110, 95}, {92, 140}, {80, 220}, {70, 330}, {62, 430}, {57, 520}},
            6.0f, 6.0f, 0, 0.0075f, METAL_LIGHT);
    // the pull ring and the pin through the fuze's head
    t.ring(150, 58, 50, 40, 11, 0, 360, 20, 0, 0.0013f, 0.0004f, METAL_LIGHT);
    t.strip({{196, 96}, {232, 102}, {268, 106}}, 6.0f, 6.0f, 0, 0.0012f, METAL);
    tex = palette_texture({{OLIVE, 74, 92, 74}, {OLIVE_DARK, 58, 72, 58}, {METAL_LIGHT, 80, 92, 80}, {LEVER, 80, 92, 80}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = 0.05f, m.muzzle_z = -0.03f;
    return &m;
}


// ---------------------------------------------------------------- Underground's weapons
// Built from the real weapons' measures (no photo traced): metres in the model frame (-z towards the muzzle, +y up, the
// fist at the origin), plain bodies (bars, blocks, bodies of revolution).
namespace {
// a thin plate (a block standing across z) from x0 to x1, y0 to y1, at z, t thick
void plate(Builder &b, float x0, float x1, float y0, float y1, float z, float t, int col) {
    b.block(z + t / 2, z - t / 2, y1, y0, y1, y0, y0 == y1 ? 0 : (x1 - x0) / 2, (x1 - x0) / 2, col, (x0 + x1) / 2);
}
// a ring of wire round the z axis at height yc (a hoop of n pieces), radius R, wire half-thickness w
void hoop(Builder &b, float z, float yc, float R, float w, int col, int n = 20) {
    for (int i = 0; i < n; i++) {
        float a0 = 6.2831853f * i / n, a1 = 6.2831853f * (i + 1) / n;
        float p[8][3] = {{R * cosf(a0) - w, yc + R * sinf(a0) + w, z + w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, z + w},
                         {R * cosf(a1) + w, yc + R * sinf(a1) - w, z + w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, z + w},
                         {R * cosf(a0) - w, yc + R * sinf(a0) + w, z - w}, {R * cosf(a1) + w, yc + R * sinf(a1) + w, z - w},
                         {R * cosf(a1) + w, yc + R * sinf(a1) - w, z - w}, {R * cosf(a0) - w, yc + R * sinf(a0) - w, z - w}};
        b.hexa(p, col);
    }
}
// a body of revolution along -z (profile: radius, distance ahead), its axis at height yc
void lathe_z(Builder &b, const std::vector<std::pair<float, float>> &prof, float z0, float yc, int col, int sides = 18) {
    sides = b.S(sides, 6);
    for (size_t j = 0; j + 1 < prof.size(); j++)
        for (int i = 0; i < sides; i++) {
            float a0 = 6.2831853f * i / sides, a1 = 6.2831853f * (i + 1) / sides;
            float r0 = prof[j].first, d0 = z0 - prof[j].second, r1 = prof[j + 1].first, d1 = z0 - prof[j + 1].second;
            float p00[3] = {r0 * cosf(a0), yc + r0 * sinf(a0), d0}, p01[3] = {r0 * cosf(a1), yc + r0 * sinf(a1), d0};
            float p10[3] = {r1 * cosf(a0), yc + r1 * sinf(a0), d1}, p11[3] = {r1 * cosf(a1), yc + r1 * sinf(a1), d1};
            float am = (a0 + a1) / 2, out[3] = {cosf(am), sinf(am), 0};
            if (r0 < 1e-4f) out[2] = 1;
            if (r1 < 1e-4f) out[2] = -1;
            b.tri(p00, p01, p11, out, col);
            b.tri(p00, p11, p10, out, col);
        }
}
}  // namespace

// Panzerfaust 60 (type 13). 1 Dec: measured on a reference model of it (panzerfaust_60.glb: only measured, its geometry
// is not in the game; scaled to the real 1.04 m - the tube 0.80 m and 49 mm across, the warhead 147 mm at its rim),
// coloured as its paint (a greenish dark yellow, as in the game), the brown ring where the warhead sits in the tube.
// The tube with its thicker rear end; the warhead: the rounded tail out of the tube, the long cone forward to its rim
// (the steel band round it), the short cone to the flat nose; on the tube's front part the sight and trigger
// assembly as the reference has it - the front leaf rising back to the hinge (12 cm behind the tube's front), the
// rear arm down from it over the trigger, the base along the tube with the pull ring at its front. Model frame: the
// fist at the tube's underside below the hinge's rear, the tube's axis 4 cm above it.
static void panzerfaust_build(Builder &b, vrhands::PistolModel &m, std::vector<unsigned char> &tex, bool warhead) {
    const float yc = 0.040f;                 // the tube's axis above the fist
    const float zr = 0.55f, zf = -0.25f;     // the tube's rear and front end
    b.bar(zr - 0.032f, zf, yc, 0.0240f, OLIVE, 18);
    b.bar(zr, zr - 0.032f, yc, 0.0252f, OLIVE, 18);                 // the rear end
    b.bar(zr + 0.0005f, zr - 0.001f, yc, 0.0200f, INK, 16);       // its mouth
    // the warhead (radius, ahead of the tube's front): measured every 4 mm on the reference
    if (warhead) {  // (fired: the tube alone, its mouth open - 1 Dec, the manual reload)
        b.bar(zf + 0.004f, zf - 0.006f, yc, 0.0262f, OLIVE_DARK, 18);  // the ring where it sits in the tube
        lathe_z(b, {{0.0262f, 0.006f}, {0.0300f, 0.008f}, {0.0335f, 0.011f}, {0.0400f, 0.022f}, {0.0664f, 0.138f}, {0.0705f, 0.146f},
                    {0.0730f, 0.150f}, {0.0730f, 0.154f}, {0.0686f, 0.166f}, {0.0550f, 0.182f}, {0.0222f, 0.238f}, {0.0f, 0.238f}},
                zf, yc, COVER, 24);
        hoop(b, zf - 0.149f, yc, 0.0738f, 0.0012f, METAL, 28);          // the steel band at its rim
    } else {
        b.bar(zf + 0.0005f, zf - 0.0005f, yc, 0.0200f, INK, 16);       // the front's mouth
    }
    // the sight and trigger assembly (its outline traced on the reference's side, 21 mm across): the base on the tube,
    // the front leaf, the rear arm, the trigger's slanted strap, the button, the pull ring
    // a convex outline (z, y metres) made solid from xc - hw to xc + hw: a wedge from its middle to each side
    auto side = [&](std::initializer_list<std::pair<float, float>> zy, float hw, int col, float xc = 0) {
        std::vector<std::pair<float, float>> o(zy);
        const size_t n = o.size();
        float cz = 0, cy = 0;
        for (auto &q : o) cz += q.first / n, cy += q.second / n;
        for (size_t i = 0; i < n; i++) {
            const auto &u = o[i], &w = o[(i + 1) % n];
            float h[8][3] = {{xc - hw, u.second, u.first}, {xc + hw, u.second, u.first}, {xc + hw, w.second, w.first}, {xc - hw, w.second, w.first},
                             {xc - hw, cy, cz},           {xc + hw, cy, cz},           {xc + hw, cy, cz},           {xc - hw, cy, cz}};
            b.hexa(h, col);
        }
    };
    side({{-0.165f, 0.0605f}, {0.088f, 0.0605f}, {0.088f, 0.0665f}, {-0.165f, 0.0665f}}, 0.0095f, OLIVE);
    side({{-0.258f, 0.064f}, {-0.258f, 0.073f}, {-0.105f, 0.114f}, {-0.097f, 0.106f}, {-0.097f, 0.090f}, {-0.103f, 0.078f}, {-0.125f, 0.066f}},
         0.0105f, OLIVE);
    side({{-0.103f, 0.112f}, {-0.080f, 0.104f}, {0.000f, 0.093f}, {0.088f, 0.088f}, {0.088f, 0.064f}, {0.005f, 0.064f}, {-0.030f, 0.077f},
          {-0.075f, 0.092f}},
         0.0105f, OLIVE);
    side({{-0.100f, 0.064f}, {-0.030f, 0.076f}, {-0.034f, 0.080f}, {-0.100f, 0.069f}}, 0.0090f, OLIVE_DARK);
    b.block(-0.098f, -0.112f, 0.0745f, 0.0685f, 0.0745f, 0.0685f, 0.0060f, 0.0060f, METAL);       // the trigger button
    b.block(-0.116f, -0.124f, 0.100f, 0.090f, 0.100f, 0.090f, 0.0215f, 0.0215f, OLIVE);           // the hinge's cross piece
    hoop(b, -0.245f, 0.060f, 0.0060f, 0.0008f, METAL, 14);                                         // the pull ring
    // (1 Dec, asked twice: greener, as in the game - the reference's paint, 177 160 92, was still too yellow)
    tex = palette_texture({{OLIVE, 112, 122, 70}, {OLIVE_DARK, 78, 62, 40}, {COVER, 118, 128, 74}, {METAL, 96, 100, 80}, {INK, 20, 18, 16}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = yc, m.muzzle_z = zf - 0.238f;
}
const vrhands::PistolModel *panzerfaust() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (!built) built = true, panzerfaust_build(b, m, tex, true);
    return &m;
}
const vrhands::PistolModel *panzerfaust_empty() {  // fired: the tube without its warhead
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (!built) built = true, panzerfaust_build(b, m, tex, false);
    return &m;
}

// RPzB 54 Panzerschreck (type 14): the 88 mm tube, 1.64 m long (92 mm outside), the wire rings at both ends, the blast
// shield (0.36 x 0.47 m, its sighting window on the left) clamped in the tube's front third, the front and rear sights
// on its left side, the pistol grip with the cocking lever, the shoulder rest pad, the small box of the firing
// magneto under the tube. Dark yellow. Held at the pistol grip; the tube over the shoulder as the bazooka (0.62 m of it
// behind the fist).
const vrhands::PistolModel *panzerschreck() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    const float yc = 0.085f, R = 0.046f, zr = 0.62f, zf = -1.02f, LEFT = -1.0f;
    b.bar(zr, zf, yc, R, OLIVE, 20);
    for (float z : {zr - 0.02f, zr - 0.30f, -0.40f, zf + 0.05f}) b.bar(z, z - 0.03f, yc, R + 0.0035f, OLIVE_DARK, 20);  // bands
    hoop(b, zr + 0.015f, yc, R + 0.010f, 0.003f, METAL);   // the rear ring
    hoop(b, zf - 0.010f, yc, R + 0.004f, 0.003f, METAL);   // the front ring
    for (int i = 0; i < 4; i++) {                           // the rear ring's stays
        float a = 6.2831853f * (i + 0.5f) / 4, x = cosf(a), y = sinf(a), w = 0.0025f, r1 = R + 0.010f;
        float p[8][3] = {{r1 * x - w, yc + r1 * y + w, zr + 0.015f}, {r1 * x + w, yc + r1 * y + w, zr + 0.015f},
                         {r1 * x + w, yc + r1 * y - w, zr + 0.015f}, {r1 * x - w, yc + r1 * y - w, zr + 0.015f},
                         {R * x - w, yc + R * y + w, zr - 0.04f},   {R * x + w, yc + R * y + w, zr - 0.04f},
                         {R * x + w, yc + R * y - w, zr - 0.04f},   {R * x - w, yc + R * y - w, zr - 0.04f}};
        b.hexa(p, METAL);
    }
    // the shield: a plate round the tube, wider to the left, with its window (left, above the tube) as four strips
    {
        const float z = -0.62f, t = 0.004f, x0 = -0.25f, x1 = 0.11f, y0 = yc - 0.17f, y1 = yc + 0.30f;
        const float wx0 = -0.20f, wx1 = -0.11f, wy0 = yc + 0.05f, wy1 = yc + 0.15f;
        plate(b, x0, x1, y0, wy0, z, t, OLIVE);
        plate(b, x0, x1, wy1, y1, z, t, OLIVE);
        plate(b, x0, wx0, wy0, wy1, z, t, OLIVE);
        plate(b, wx1, x1, wy0, wy1, z, t, OLIVE);
        b.block(z + 0.02f, z - 0.02f, y1, y1 - 0.012f, y1, y1 - 0.012f, (x1 - x0) / 2, (x1 - x0) / 2, OLIVE_DARK, (x0 + x1) / 2);
    }
    // the sights on the left: the front one (a post in a frame) and the rear one (a notch plate)
    b.block(-0.70f, -0.715f, yc + 0.065f, yc - 0.005f, yc + 0.065f, yc - 0.005f, 0.004f, 0.004f, METAL, LEFT * (R + 0.012f));
    b.block(-0.68f, -0.735f, yc + 0.005f, yc - 0.010f, yc + 0.005f, yc - 0.010f, 0.008f, 0.008f, METAL, LEFT * (R + 0.006f));
    b.block(-0.10f, -0.112f, yc + 0.060f, yc - 0.005f, yc + 0.060f, yc - 0.005f, 0.012f, 0.012f, METAL, LEFT * (R + 0.012f));
    // the pistol grip (slanting back) under the tube, its mount, the trigger guard; the cocking lever ahead of it
    b.block(0.045f, -0.050f, yc - R + 0.005f, yc - R - 0.022f, yc - R + 0.005f, yc - R - 0.022f, 0.016f, 0.016f, OLIVE_DARK);
    {
        float p[8][3] = {{-0.016f, 0.030f, 0.030f},  {0.016f, 0.030f, 0.030f},  {0.016f, -0.085f, 0.060f},  {-0.016f, -0.085f, 0.060f},
                         {-0.016f, 0.030f, -0.012f}, {0.016f, 0.030f, -0.012f}, {0.016f, -0.085f, 0.018f}, {-0.016f, -0.085f, 0.018f}};
        b.hexa(p, BAKELITE);
    }
    b.block(-0.020f, -0.060f, yc - R - 0.020f, yc - R - 0.030f, yc - R - 0.020f, yc - R - 0.030f, 0.004f, 0.004f, METAL);
    b.block(-0.055f, -0.062f, yc - R - 0.002f, yc - R - 0.030f, yc - R - 0.002f, yc - R - 0.030f, 0.004f, 0.004f, METAL);
    b.block(-0.080f, -0.130f, yc - R + 0.004f, yc - R - 0.026f, yc - R + 0.004f, yc - R - 0.026f, 0.014f, 0.014f, OLIVE_DARK);
    // the shoulder rest: a pad on two struts under the rear part
    b.block(0.28f, 0.40f, yc - R - 0.030f, yc - R - 0.050f, yc - R - 0.030f, yc - R - 0.050f, 0.022f, 0.022f, OLIVE_DARK);
    b.block(0.30f, 0.31f, yc - R + 0.004f, yc - R - 0.030f, yc - R + 0.004f, yc - R - 0.030f, 0.004f, 0.004f, METAL);
    b.block(0.37f, 0.38f, yc - R + 0.004f, yc - R - 0.030f, yc - R + 0.004f, yc - R - 0.030f, 0.004f, 0.004f, METAL);
    tex = palette_texture({{OLIVE, 128, 112, 70}, {OLIVE_DARK, 92, 82, 52}, {METAL, 50, 52, 50}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = yc, m.muzzle_z = zf;
    return &m;
}

// The bottle bomb (type 15): as the game shows it, a green glass bottle with a grey rag wrapped over its mouth, its end
// sticking out to one side. 30 cm tall, 7.5 cm across. Held round the body's lower half, the neck up (+y), as the game's hand
// holds it.
const vrhands::PistolModel *bottle() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    const float y0 = -0.085f;  // the base, below the fist
    // (5 Dec, asked rounder: 48 sides, was 24; the profiles smoothed - each run of points through a Catmull-Rom curve,
    // 4 steps a span - so the base's edge, the shoulder and the neck are curves, not corners)
    const int SIDES = 36;  // (48 first, then 36 asked)
    auto smooth = [](const std::vector<std::pair<float, float>> &p) {
        std::vector<std::pair<float, float>> o;
        const int n = (int)p.size(), STEPS = 4;
        for (int i = 0; i + 1 < n; i++) {
            auto P = [&](int k) { return p[std::max(0, std::min(n - 1, k))]; };
            auto p0 = P(i - 1), p1 = P(i), p2 = P(i + 1), p3 = P(i + 2);
            for (int s = 0; s < STEPS; s++) {
                float t = (float)s / STEPS, t2 = t * t, t3 = t2 * t;
                auto cr = [&](float a, float b, float c, float d) {
                    return 0.5f * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (-a + 3 * b - 3 * c + d) * t3);
                };
                o.push_back({std::max(0.0f, cr(p0.first, p1.first, p2.first, p3.first)),
                             cr(p0.second, p1.second, p2.second, p3.second)});
            }
        }
        o.push_back(p.back());
        return o;
    };
    // the glass: the base's push-up ring darker, the body, the shoulder, the long neck, the lip
    static const std::vector<std::pair<float, float>> prof = {
        {0.0f, 0.010f}, {0.026f, 0.0f}, {0.0355f, 0.004f}, {0.0375f, 0.016f}, {0.0375f, 0.180f}, {0.0355f, 0.198f},
        {0.029f, 0.214f}, {0.020f, 0.230f}, {0.0150f, 0.246f}, {0.0135f, 0.262f}, {0.0135f, 0.284f}, {0.0160f, 0.287f},
        {0.0160f, 0.297f}, {0.0125f, 0.299f}, {0.0f, 0.299f}};
    b.lathe(smooth(prof), y0, OLIVE, SIDES);
    b.lathe(smooth({{0.0f, 0.0105f}, {0.0262f, 0.0005f}, {0.0357f, 0.0045f}, {0.0377f, 0.016f}, {0.0377f, 0.022f}}), y0,
            OLIVE_DARK, SIDES);
    b.lathe({{0.0162f, 0.2865f}, {0.0162f, 0.2975f}}, y0, OLIVE_DARK, SIDES);  // the lip's ring
    // the rag (as in the game, 1200px-Molotov.jpg): wrapped round the neck's top like a hood over the mouth, its end
    // sticking out to one side (the left, a little forward) and drooping at its tip like a beak
    // (5 Dec, asked less regular, less symmetric: the hood was a lathe and the end a tube of even section - now the
    // hood has folds and a ragged hem, the end a lumpy, twisted section on a wandering line, and a second shorter flap
    // hangs on the other side)
    // smooth "noise" round the neck: whole waves in the angle (the seam meets), mixed with the height / the length
    auto wob = [](float a, float y, float s) {
        return 0.45f * sinf(3 * a + 41 * y + 1.3f + s) + 0.30f * sinf(5 * a - 67 * y + 0.4f + 2 * s) +
               0.20f * sinf(2 * a + 113 * y + 2.1f - s) + 0.15f * sinf(7 * a + 29 * y + 4.0f + 3 * s);
    };
    {
        // the hood: the profile turned round the neck, each ring pushed in and out by folds, its hem (the lowest
        // rings, the folded edge darker) up and down round the neck, its top crumpled a little to one side
        const auto hp = smooth({{0.0150f, 0.262f}, {0.0165f, 0.270f}, {0.0180f, 0.288f}, {0.0188f, 0.300f},
                                {0.0172f, 0.311f}, {0.0125f, 0.319f}, {0.0f, 0.322f}});
        const int HS = 32, HR = (int)hp.size();
        std::vector<std::array<float, 3>> g((size_t)HR * HS);
        for (int r = 0; r < HR; r++) {
            float t = (float)r / (HR - 1), lowness = std::max(0.0f, 1 - t / 0.35f);
            for (int j = 0; j < HS; j++) {
                float a = 6.2831853f * j / HS, y = hp[r].second;
                float rr = hp[r].first * (1 + 0.13f * wob(a, y, 0.0f) * (0.4f + 0.6f * sinf(3.1415927f * std::min(1.0f, t * 1.4f))));
                if (t < 0.2f) rr = std::max(rr, 0.0147f);  // (the hem clear of the glass)
                y += lowness * 0.0055f * (0.6f * sinf(2 * a + 0.7f) + 0.4f * sinf(5 * a + 2.0f) + 0.25f * sinf(9 * a + 1.1f) - 0.3f);
                y += 0.004f * t * t * cosf(a - 2.4f);  // (the top pulled down on one side, up on the other)
                g[(size_t)r * HS + j] = {rr * cosf(a), y + y0, rr * sinf(a)};
            }
        }
        for (int r = 0; r + 1 < HR; r++)
            for (int j = 0; j < HS; j++) {
                int jn = (j + 1) % HS;
                float cen[3] = {0, (g[(size_t)r * HS][1] + g[(size_t)(r + 1) * HS][1]) / 2, 0};
                b.quad(g[(size_t)r * HS + j].data(), g[(size_t)r * HS + jn].data(), g[(size_t)(r + 1) * HS + jn].data(),
                       g[(size_t)(r + 1) * HS + j].data(), cen, r < 4 ? COVER : PAPER);
            }
        // the hem's underside (the cloth's thickness: from the hem in to the glass)
        for (int j = 0; j < HS; j++) {
            int jn = (j + 1) % HS;
            float a0 = 6.2831853f * j / HS, a1 = 6.2831853f * jn / HS;
            const float *p0 = g[j].data(), *p1 = g[jn].data();
            float q0[3] = {0.0136f * cosf(a0), p0[1] + 0.001f, 0.0136f * sinf(a0)}, q1[3] = {0.0136f * cosf(a1), p1[1] + 0.001f, 0.0136f * sinf(a1)};
            float cen[3] = {0, p0[1] + 0.02f, 0};
            b.quad(p0, p1, q1, q0, cen, COVER);
        }
    }
    // a loose end: a flattened, tapering tube along a smooth curve through pts (model metres, from the hood out), its
    // section lumpy and turning along it, closed at a blunt, uneven tip
    auto flap = [&](const std::vector<std::array<float, 3>> &pts, const std::vector<float> &hw, const std::vector<float> &hd,
                    float twist, float seed) {
        const int N = (int)pts.size(), STEPS = 4, RN = (N - 1) * STEPS + 1, SEG = 12;
        std::vector<std::array<float, 3>> rp(RN);
        std::vector<float> rw(RN), rd(RN);
        for (int r = 0; r < RN; r++) {
            int i = std::min(N - 2, r / STEPS);
            float t = (float)(r - i * STEPS) / STEPS, t2 = t * t, t3 = t2 * t;
            auto Pk = [&](int k) { return pts[std::max(0, std::min(N - 1, k))].data(); };
            const float *p0 = Pk(i - 1), *p1 = Pk(i), *p2 = Pk(i + 1), *p3 = Pk(i + 2);
            for (int c = 0; c < 3; c++)
                rp[r][c] = 0.5f * (2 * p1[c] + (-p0[c] + p2[c]) * t + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * t2 +
                                   (-p0[c] + 3 * p1[c] - 3 * p2[c] + p3[c]) * t3);
            rw[r] = hw[i] + (hw[i + 1] - hw[i]) * t, rd[r] = hd[i] + (hd[i + 1] - hd[i]) * t;
        }
        std::vector<std::array<float, 3>> ring((size_t)RN * SEG);
        for (int r = 0; r < RN; r++) {
            int ka = std::max(0, r - 1), kb = std::min(RN - 1, r + 1);
            float d[3] = {rp[kb][0] - rp[ka][0], rp[kb][1] - rp[ka][1], rp[kb][2] - rp[ka][2]};
            float dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float &c : d) c /= dl;
            float up[3] = {-d[1] * d[0], 1 - d[1] * d[1], -d[1] * d[2]}, ul = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
            for (float &c : up) c /= ul;
            float sd[3] = {d[1] * up[2] - d[2] * up[1], d[2] * up[0] - d[0] * up[2], d[0] * up[1] - d[1] * up[0]};
            float u = (float)r / (RN - 1), tw = twist * u;  // (its flat side turning along it)
            for (int j = 0; j < SEG; j++) {
                float a = 6.2831853f * j / SEG;
                float lump = 1 + 0.22f * wob(a, 0.004f * r, seed) + 0.10f * sinf(4 * a + 1.7f * r + seed);
                float cu = cosf(a) * rw[r] * lump, cs = sinf(a) * rd[r] * lump;
                float cu2 = cu * cosf(tw) - cs * sinf(tw), cs2 = cu * sinf(tw) + cs * cosf(tw);
                for (int c = 0; c < 3; c++) ring[(size_t)r * SEG + j][c] = rp[r][c] + up[c] * cu2 + sd[c] * cs2 + (c == 1 ? y0 : 0.0f);
            }
        }
        for (int r = 0; r + 1 < RN; r++) {
            float cen[3] = {(rp[r][0] + rp[r + 1][0]) / 2, (rp[r][1] + rp[r + 1][1]) / 2 + y0, (rp[r][2] + rp[r + 1][2]) / 2};
            for (int j = 0; j < SEG; j++) {
                int jn = (j + 1) % SEG;
                b.quad(ring[(size_t)r * SEG + j].data(), ring[(size_t)r * SEG + jn].data(), ring[(size_t)(r + 1) * SEG + jn].data(),
                       ring[(size_t)(r + 1) * SEG + j].data(), cen, PAPER);
            }
        }
        // the tip: closed on a point pushed a little off the line (a frayed end, not a cone)
        float tip[3] = {rp[RN - 1][0] + 0.002f * sinf(seed), rp[RN - 1][1] + y0 - 0.002f, rp[RN - 1][2] + 0.002f * cosf(seed)};
        float out[3] = {rp[RN - 1][0] - rp[RN - 2][0], rp[RN - 1][1] - rp[RN - 2][1], rp[RN - 1][2] - rp[RN - 2][2]};
        for (int j = 0; j < SEG; j++)
            b.tri(ring[(size_t)(RN - 1) * SEG + j].data(), ring[(size_t)(RN - 1) * SEG + (j + 1) % SEG].data(), tip, out, PAPER);
    };
    // the end, out to the left and a little forward, wandering and drooping like a beak (as in the game)
    flap({{-0.010f, 0.306f, -0.002f}, {-0.024f, 0.310f, -0.008f}, {-0.036f, 0.306f, -0.007f}, {-0.046f, 0.301f, -0.014f},
          {-0.053f, 0.292f, -0.012f}, {-0.057f, 0.282f, -0.017f}},
         {0.0105f, 0.0080f, 0.0072f, 0.0050f, 0.0036f, 0.0016f}, {0.0080f, 0.0066f, 0.0050f, 0.0040f, 0.0026f, 0.0012f},
         1.1f, 0.7f);
    // a shorter flap on the other side (right, a little back), hanging down over the shoulder
    flap({{0.012f, 0.290f, 0.006f}, {0.020f, 0.283f, 0.010f}, {0.024f, 0.272f, 0.012f}, {0.025f, 0.262f, 0.016f}},
         {0.0060f, 0.0052f, 0.0038f, 0.0014f}, {0.0030f, 0.0026f, 0.0020f, 0.0010f}, -0.8f, 2.3f);
    tex = palette_texture({{OLIVE, 52, 128, 82}, {OLIVE_DARK, 32, 88, 56}, {PAPER, 150, 158, 146}, {COVER, 112, 120, 108}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    // the textures (5 Dec): the glass and the rag's cloth, not the paint and the paper's flat
    add_detail(m);
    for (int c : {OLIVE, OLIVE_DARK}) m.slot_tile[c] = 4;
    for (int c : {PAPER, COVER}) m.slot_tile[c] = 5;
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = y0 + 0.34f, m.muzzle_z = 0.0f;
    // the flame on the long flap's end (5 Dec: its tip at about -0.056, 0.280, -0.016 over the base; the flame stands a
    // little back over the last 2 cm of cloth)
    m.flame = true, m.flame_p[0] = -0.052f, m.flame_p[1] = y0 + 0.283f, m.flame_p[2] = -0.014f;
    return &m;
}

namespace {
// a round rod from a to b (any direction), radius r
void rod(Builder &b, const float a[3], const float c[3], float r, int col, int sides = 8) {
    sides = b.S(sides, 6);
    float d[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l < 1e-6f) return;
    for (float &k : d) k /= l;
    float h[3] = {0, 1, 0};
    if (fabsf(d[1]) > 0.9f) h[0] = 1, h[1] = 0;
    float u[3] = {d[1] * h[2] - d[2] * h[1], d[2] * h[0] - d[0] * h[2], d[0] * h[1] - d[1] * h[0]};
    float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    for (float &k : u) k /= ul;
    float v[3] = {d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
    float m[3] = {(a[0] + c[0]) / 2, (a[1] + c[1]) / 2, (a[2] + c[2]) / 2};
    for (int i = 0; i < sides; i++) {
        float a0 = 6.2831853f * i / sides, a1 = 6.2831853f * (i + 1) / sides, p[4][3];
        for (int k = 0; k < 3; k++) {
            float o0 = r * (cosf(a0) * u[k] + sinf(a0) * v[k]), o1 = r * (cosf(a1) * u[k] + sinf(a1) * v[k]);
            p[0][k] = a[k] + o0, p[1][k] = a[k] + o1, p[2][k] = c[k] + o1, p[3][k] = c[k] + o0;
        }
        b.quad(p[0], p[1], p[2], p[3], m, col);
        float na[3] = {-d[0], -d[1], -d[2]};
        b.tri(a, p[0], p[1], na, col);
        b.tri(c, p[3], p[2], d, col);
    }
}
}  // namespace

// Big Joe 5 (type 14: the dart on the HUD), the OSS's rubber-powered crossbow. 30/11 remade from "Big Joe 5 new.jpg" (a
// book page: a side view of its left side, the muzzle at the left, and a top view) and the measures in Credland, "The
// Crossbow and the Bow in Modern Warfare": the frame of steel tubing 16 in across the front, the stock 16.5 in, the
// darts 13 7/8 in. Side view 0.65 mm a px (x px from the page's left, y px from its top: the origin at the pistol grip,
// 615, 1665; held by the fore grip, fist_at), the top view's widths 0.333 mm a px (its axis at y 1067). A plywood stock with a steel plate on its side,
// a fore grip and a pistol grip; the steel box of the lock over the grip, the windlass on its right (its handle turned
// by the VR), a folding rear sight on top; at the front two cross bars (the upper one 9 cm over the lower, which is 2.6 cm
// further back) joined at their ends by posts that pass through the two bundles of rubber rings, four rods from their
// ends back to two posts at the lock's front; a skeleton stock of two wire loops behind. The rack with its claw, the
// bridging piece and its cords to the bundles, the windlass handle and the dart move: drawn by the VR.
const vrhands::PistolModel *crossbow() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.00065f, 615, 1665, 1};
    // the stock: its front part to the frame (behind the bundles), the rest down to the fore grip's back; the steel plate
    // on each side with its screws
    t.rprism({{108, 1562}, {152, 1562}, {152, 1600}, {108, 1600}}, 0, 0.0115f, 0.003f, WOOD, {1});
    t.rprism({{150, 1562}, {560, 1562}, {560, 1650}, {168, 1650}, {150, 1634}}, 0, 0.0120f, 0.004f, WOOD, {1});
    for (float sd : {-1.0f, 1.0f}) {
        t.prism({{175, 1580}, {545, 1580}, {545, 1619}, {175, 1619}}, sd * 0.0126f, 0.0007f, 0.0003f, METAL);
        for (float x : {250.0f, 322.0f, 395.0f, 465.0f, 530.0f}) t.disc(x, 1600, 3.5f, sd * 0.0136f, 0.0008f, METAL_LIGHT, 8);
    }
    // the fore grip, the pistol grip under the lock (its top, then the grip itself)
    t.rprism({{178, 1648}, {240, 1648}, {236, 1680}, {243, 1715}, {238, 1740}, {222, 1752}, {195, 1752}, {178, 1740}, {172, 1712},
              {180, 1680}},
             0, 0.0135f, 0.008f, WOOD, {0});
    t.rprism({{555, 1618}, {714, 1618}, {706, 1631}, {662, 1643}, {556, 1652}}, 0, 0.0150f, 0.005f, WOOD, {0});
    t.rprism({{562, 1647}, {650, 1647}, {650, 1700}, {657, 1745}, {650, 1758}, {592, 1758}, {585, 1735}, {586, 1690}}, 0, 0.0135f,
             0.008f, WOOD, {0});
    // the trigger guard (a wire loop) and the trigger
    t.strip({{470, 1645}, {478, 1661}, {495, 1672}, {520, 1672}, {537, 1662}, {545, 1646}}, 4.5f, 4.5f, 0, 0.0030f, METAL);
    t.strip({{535, 1648}, {538, 1656}, {533, 1665}}, 5.0f, 4.0f, 0, 0.0030f, METAL_LIGHT);
    // the lock's box: the front part (its posts in front), the raised part behind carrying the windlass, its back under
    t.prism({{553, 1497}, {655, 1497}, {655, 1622}, {553, 1622}}, 0, 0.0217f, 0.0015f, METAL);
    t.prism({{655, 1503}, {700, 1503}, {700, 1622}, {655, 1622}}, 0, 0.0190f, 0.0015f, METAL);
    t.prism({{699, 1552}, {715, 1552}, {715, 1622}, {699, 1622}}, 0, 0.0160f, 0.0012f, METAL);
    // the windlass's housing on the right, the axle's boss; on the left the winder's cover and the direction lever, the
    // safety catch on the top left
    t.prism({{652, 1503}, {702, 1503}, {702, 1562}, {652, 1562}}, 0.0300f, 0.0105f, 0.0015f, METAL);
    t.disc(673, 1525, 10, 0.0415f, 0.0012f, METAL_LIGHT, 12);
    t.disc(620, 1575, 23, -0.0225f, 0.0012f, METAL_LIGHT, 16);
    t.disc(620, 1541, 12, -0.0225f, 0.0015f, METAL, 12);
    t.strip({{612, 1541}, {590, 1528}}, 5.0f, 4.0f, -0.0250f, 0.0015f, METAL_LIGHT);
    b.block(t.Z(691), t.Z(660), t.Y(1497) + 0.004f, t.Y(1497) - 0.002f, t.Y(1497) + 0.004f, t.Y(1497) - 0.002f, 0.0080f, 0.0080f, METAL, -0.030f);
    b.block(t.Z(672), t.Z(664), t.Y(1497) + 0.012f, t.Y(1497) + 0.004f, t.Y(1497) + 0.012f, t.Y(1497) + 0.004f, 0.0012f, 0.0012f, METAL, -0.034f);
    // the folding rear sight: its base on top, two uprights (the sliding crosspiece: the VR's)
    b.block(t.Z(662), t.Z(594), t.Y(1497) + 0.002f, t.Y(1497), t.Y(1497) + 0.002f, t.Y(1497), 0.0075f, 0.0075f, METAL_LIGHT);
    for (float sd : {-1.0f, 1.0f})
        b.block(t.Z(650), t.Z(645), t.Y(1395), t.Y(1497), t.Y(1395), t.Y(1497), 0.0010f, 0.0010f, METAL_LIGHT, sd * 0.0045f);
    // (its sliding crosspiece: drawn by the VR at CB_SIGHT_Y - it is set by hand, 30/11)
    // the frame: the upper and the lower cross bars, the posts at their ends (a wing nut over and under), the washers
    // either side of each bundle; the four rods back to the two posts at the lock's front; the front sight's collar on
    // the upper bar
    const float XP = CB_XP, ZU = t.Z(99), YU = t.Y(1450), ZL = t.Z(135), YL = t.Y(1583);
    const float ZA = t.Z(559), YA0 = t.Y(1495), YA1 = t.Y(1632), XA = 0.023f;
    {
        float a[3] = {-XP - 0.012f, YU, ZU}, c[3] = {XP + 0.012f, YU, ZU};
        rod(b, a, c, 0.0055f, METAL_LIGHT, 10);
        float d[3] = {-XP - 0.012f, YL, ZL}, e[3] = {XP + 0.012f, YL, ZL};
        rod(b, d, e, 0.0055f, METAL_LIGHT, 10);
    }
    for (float sd : {-1.0f, 1.0f}) {
        const float x = sd * XP, k = (ZL - ZU) / (YL - YU);  // (the post leans: from the upper bar's end to the lower's)
        auto pz = [&](float y) { return ZU + (y - YU) * k; };
        float p0[3] = {x, t.Y(1402), pz(t.Y(1402))}, p1[3] = {x, t.Y(1645), pz(t.Y(1645))};
        rod(b, p0, p1, 0.0045f, METAL_LIGHT, 10);
        for (float y : {t.Y(1405), t.Y(1640)}) {  // the wing nuts
            float w0[3] = {x, y - 0.004f, pz(y)}, w1[3] = {x, y + 0.004f, pz(y)};
            rod(b, w0, w1, 0.0060f, METAL, 8);
            b.block(pz(y) + 0.003f, pz(y) - 0.003f, y + 0.009f, y - 0.003f, y + 0.009f, y - 0.003f, 0.012f, 0.012f, METAL, x);
        }
        for (float y : {t.Y(1443), t.Y(1598)}) {  // the washers
            float w0[3] = {x, y - 0.0012f, pz(y)}, w1[3] = {x, y + 0.0012f, pz(y)};
            rod(b, w0, w1, 0.0150f, METAL, 14);
        }
        float u0[3] = {x, YU, ZU}, u1[3] = {sd * XA, YA0, ZA}, l0[3] = {x, YL, ZL}, l1[3] = {sd * XA, YA1, ZA};
        rod(b, u0, u1, 0.0045f, METAL_LIGHT, 10);
        rod(b, l0, l1, 0.0045f, METAL_LIGHT, 10);
        float q0[3] = {sd * XA, t.Y(1486), ZA}, q1[3] = {sd * XA, t.Y(1642), ZA};
        rod(b, q0, q1, 0.0045f, METAL_LIGHT, 10);
        for (float y : {YA0, YA1}) {  // the joints: a boss round each rod's end
            float j0[3] = {sd * XA, y - 0.006f, ZA}, j1[3] = {sd * XA, y + 0.006f, ZA};
            rod(b, j0, j1, 0.0075f, METAL, 10);
        }
        // the bundle of rubber rings round the post, drawn in towards the middle and back by the cords: from the post
        // (y 1443 - 1598) to its inner end (x 0.118, z -0.29), and a few loose loops hanging out of it
        {
            const float yt = t.Y(1446), yb = t.Y(1596), zi = CB_BUNDLE_Z, xi = sd * CB_BUNDLE_X, xo = sd * (XP + 0.016f);
            float p[8][3] = {{xo, yt, pz(yt) + 0.034f}, {xi, yt - 0.025f, zi + 0.012f}, {xi, yb + 0.030f, zi + 0.012f}, {xo, yb, pz(yb) + 0.034f},
                             {xo, yt, pz(yt) - 0.014f}, {xi, yt - 0.025f, zi - 0.010f}, {xi, yb + 0.030f, zi - 0.010f}, {xo, yb, pz(yb) - 0.014f}};
            b.hexa(p, GRIP_BLACK);
            for (int i = 0; i < 4; i++) {
                float yy = yt - 0.025f - 0.030f * i, a0[3] = {sd * (XP - 0.02f), yy, pz(yy)},
                      a1[3] = {sd * (XP - 0.04f - 0.01f * i), yy - 0.030f - 0.012f * i, pz(yy) + 0.035f + 0.01f * i};
                rod(b, a0, a1, 0.0030f, GRIP_BLACK, 6);
            }
        }
    }
    {
        float c0[3] = {-0.008f, YU, ZU}, c1[3] = {0.008f, YU, ZU};
        rod(b, c0, c1, 0.0085f, METAL, 10);
        b.block(ZU + 0.003f, ZU - 0.003f, YU + 0.016f, YU + 0.006f, YU + 0.016f, YU + 0.006f, 0.0012f, 0.0010f, METAL);
        float s0[3] = {0.004f, YU - 0.004f, ZU - 0.008f}, s1[3] = {0.004f, YU - 0.004f, ZU - 0.020f};
        rod(b, s0, s1, 0.0025f, METAL, 6);
        float k0[3] = {0.004f, YU - 0.004f, ZU - 0.020f}, k1[3] = {0.004f, YU - 0.004f, ZU - 0.025f};
        rod(b, k0, k1, 0.0060f, METAL, 10);
    }
    // the skeleton stock: a loop of wire on each side (from the lock's top back to the butt, round its bend down and up,
    // forward under it into the lock's back), the plate with its wing nut over them behind the lock
    {
        const std::vector<std::pair<float, float>> P = {{700, 1505}, {800, 1512}, {870, 1517}, {950, 1508}, {1003, 1497}, {1022, 1502},
                                                        {1045, 1560}, {1060, 1630}, {1052, 1656}, {1036, 1662}, {1022, 1646}, {1013, 1580},
                                                        {992, 1541}, {940, 1530}, {870, 1528}, {800, 1546}, {742, 1574}, {706, 1600}};
        for (float sd : {-1.0f, 1.0f})
            for (size_t i = 0; i + 1 < P.size(); i++) {
                float a[3] = {sd * 0.017f, t.Y(P[i].second), t.Z(P[i].first)}, c[3] = {sd * 0.017f, t.Y(P[i + 1].second), t.Z(P[i + 1].first)};
                rod(b, a, c, 0.0032f, METAL, 8);
            }
        b.block(t.Z(794), t.Z(736), t.Y(1508) + 0.004f, t.Y(1508) + 0.001f, t.Y(1513) + 0.004f, t.Y(1513) + 0.001f, 0.0180f, 0.0180f, METAL);
        float n0[3] = {0, t.Y(1508) + 0.004f, t.Z(765)}, n1[3] = {0, t.Y(1508) + 0.010f, t.Z(765)};
        rod(b, n0, n1, 0.0045f, METAL_LIGHT, 8);
    }
    tex = palette_texture({{METAL, 46, 47, 48}, {METAL_LIGHT, 34, 35, 36}, {WOOD, 104, 58, 38}, {GRIP_BLACK, 20, 20, 22}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = CB_DART_Y, m.muzzle_z = ZU;
    // (30/11, asked) held fixed by the fore grip in the hand that is not the weapon hand (the left for the right-handed):
    // its fist at (208, 1668); the weapon hand free for the windlass, the darts and the trigger
    m.fist_at[1] = t.Y(1668), m.fist_at[2] = t.Z(208);
    return &m;
}

// Gewehr 43 with its ZF 4 sight (30/11: Underground's sniper rifle, type 5 - MOH's was the Springfield), from a side photo
// of its right side (1599px-Gew_43.jpg: the butt plate's back x 14 to the muzzle x 1582 = 1.117 m, 0.712 mm a px; x px
// from the left, y px from the top) and, for what the photo hides, Michael Karel's renders of a model of it (the
// michael-karel-*.jpg: the ZF 4's mount on the right of the receiver - its frame with a window, the dovetail base with
// its slot and the "fest" lever - the sight's square middle with the turret on top and the windage knob on the right,
// the bolt handle's knob on the left, the ribbed receiver end, the tangent rear sight). The fist holds the wrist behind
// the trigger guard (x 410, y 190).
static const float G43_S = 1.117f / 1568.0f;
bool g43_scope(float &y, float &z_eye, float &z_obj, float &r_eye) {
    y = -(42 - 190) * G43_S, z_eye = -(415 - 410) * G43_S, z_obj = -(642 - 410) * G43_S, r_eye = 0.0155f;  // (the eyepiece's radius: 30/11, asked)
    return true;
}
const vrhands::PistolModel *gewehr43() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    // polygon reduction (5 Dec, tried: half, 56%, the least - 35%; not liked: the full model kept). PSXVR_LOD=x,
    // PSXVR_BEVEL_MIN=m to look at a reduction again
    b.lod = getenv("PSXVR_LOD") ? (float)atof(getenv("PSXVR_LOD")) : 1.0f;
    b.bevel_min = getenv("PSXVR_BEVEL_MIN") ? (float)atof(getenv("PSXVR_BEVEL_MIN")) : 0.0f;
    Outline t{b, G43_S, 410, 190, -1};
    const float RIGHT = 1.0f, LEFT = -1.0f;
    // the stock: the steel butt plate, the butt, the comb and the wrist (its semi pistol grip), the body under the
    // receiver, the fore-end; the upper hand guard over it (a joint along y 133); the sling slots, the stock screw
    t.prism({{14, 183}, {34, 167}, {40, 175}, {48, 305}, {62, 325}, {35, 330}, {26, 322}}, 0, 0.0215f, 0.0020f, METAL_LIGHT);
    t.rprism({{36, 167}, {300, 149}, {300, 238}, {60, 324}, {46, 305}, {40, 176}}, 0, 0.0210f, 0.0150f, WOOD, {2});
    t.rprism({{298, 149}, {318, 148}, {340, 155}, {360, 165}, {362, 262}, {345, 260}, {325, 248}, {298, 238}}, 0, 0.0195f, 0.0140f,
             WOOD, {0, 3});
    t.rprism({{358, 165}, {380, 163}, {405, 155}, {432, 148}, {432, 208}, {415, 216}, {400, 228}, {380, 250}, {360, 262}}, 0,
             0.0175f, 0.0130f, WOOD, {3});
    t.rprism({{430, 148}, {610, 148}, {610, 204}, {430, 208}}, 0, 0.0180f, 0.0120f, WOOD, {0, 1});
    t.rprism({{605, 131}, {912, 129}, {912, 192}, {800, 194}, {660, 200}, {605, 203}}, 0, 0.0180f, 0.0120f, WOOD, {3});
    t.rprism({{908, 132}, {1300, 136}, {1300, 174}, {1290, 177}, {908, 191}}, 0, 0.0170f, 0.0120f, WOOD, {0});
    t.rprism({{908, 95}, {1288, 100}, {1300, 106}, {1300, 136}, {908, 132}}, 0, 0.0150f, 0.0110f, WOOD, {4});
    for (float sd : {LEFT, RIGHT}) {
        t.prism({{1196, 131}, {1214, 131}, {1214, 140}, {1196, 140}}, sd * 0.0168f, 0.0008f, 0.0f, INK);
        t.prism({{1246, 131}, {1264, 131}, {1264, 140}, {1246, 140}}, sd * 0.0168f, 0.0008f, 0.0f, INK);
        t.prism({{244, 178}, {262, 178}, {262, 219}, {244, 219}}, sd * 0.0205f, 0.0010f, 0.0f, INK);
        t.disc(830, 162, 10, sd * 0.0182f, 0.0015f, METAL, 12);
        t.disc(830, 162, 3, sd * 0.0195f, 0.0006f, INK, 8);
    }
    // the receiver: its rear part (the scope's base on its right), the front part with the bolt carrier's cover; the
    // ejection port on the right, the bolt handle's stem and knob on the left; the tangent rear sight with its spring
    t.prism({{430, 112}, {606, 112}, {606, 148}, {430, 148}}, 0, 0.0150f, 0.0025f, METAL);
    t.prism({{436, 100}, {470, 100}, {470, 113}, {436, 113}}, 0, 0.0110f, 0.0020f, METAL);
    t.rprism({{604, 112}, {655, 101}, {912, 96}, {918, 101}, {918, 132}, {604, 132}}, 0, 0.0150f, 0.0050f, METAL, {4});
    t.prism({{690, 104}, {850, 102}, {850, 124}, {690, 125}}, RIGHT * 0.0150f, 0.0006f, 0.0f, INK);
    t.prism({{700, 108}, {840, 107}, {840, 120}, {700, 121}}, RIGHT * 0.0140f, 0.0008f, 0.0002f, METAL_LIGHT);
    // (the bolt handle's knob: the VR's - it is pulled by hand; its slot along the receiver's top left, where the knob's
    // root runs: x 552 - 690)
    b.block(t.Z(552), t.Z(690), t.Y(100) + 0.0007f, t.Y(100) - 0.0020f, t.Y(102) + 0.0007f, t.Y(102) - 0.0020f, 0.0016f, 0.0016f, INK,
            LEFT * 0.0045f);
    t.prism({{785, 101}, {792, 91}, {900, 86}, {906, 101}}, 0, 0.0090f, 0.0015f, METAL);
    t.prism({{884, 80}, {902, 80}, {906, 92}, {882, 92}}, 0, 0.0080f, 0.0012f, METAL);
    {
        float a[3] = {0.0045f, t.Y(88), t.Z(800)}, c[3] = {0.0045f, t.Y(86), t.Z(884)};
        rod(b, a, c, 0.0022f, METAL_LIGHT, 6);
    }
    t.disc(808, 88, 7, 0, 0.0085f, METAL, 12);
    // the trigger guard (a loop) and the trigger; the magazine well's steel mouth
    t.strip({{478, 206}, {480, 226}, {488, 245}, {502, 256}, {560, 256}, {568, 244}, {570, 212}}, 5.0f, 5.0f, 0, 0.0045f, METAL);
    t.strip({{506, 210}, {501, 228}, {509, 248}}, 6.0f, 3.5f, 0, 0.0030f, METAL);
    // (the magazine: the VR's - taken out and put in by hand, 30/11; its well's mouth in the stock's bottom)
    t.prism({{658, 193}, {802, 188}, {802, 197}, {658, 202}}, 0, 0.0150f, 0.0010f, METAL);
    // the nose cap, the barrel, the muzzle, the front sight's hood and post, the cleaning rod
    const float BY = t.Y(145);
    t.prism({{1300, 112}, {1318, 113}, {1345, 125}, {1345, 172}, {1300, 177}}, 0, 0.0165f, 0.0020f, METAL);
    b.bar(t.Z(1343), t.Z(1522), BY, 0.0075f, METAL, 14);
    b.bar(t.Z(1520), t.Z(1582), BY, 0.0092f, METAL, 16);
    b.bar(t.Z(1582), t.Z(1583), BY, 0.0040f, INK, 12);
    t.prism({{1520, 138}, {1526, 124}, {1540, 118}, {1566, 118}, {1572, 130}, {1572, 138}}, 0, 0.0060f, 0.0010f, METAL);
    {  // the hood: a ring round the post, its axis along the barrel (30/11: it had been made across it), x 1532 - 1568
        const float yc = t.Y(104), z0 = t.Z(1532), z1 = t.Z(1568), ro = 15.5f * G43_S, ri = ro - 0.0022f;
        for (int i = 0; i < 20; i++) {
            float a0 = 6.2831853f * i / 20, a1 = 6.2831853f * (i + 1) / 20, c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
            float p[8][3] = {{ro * c0, yc + ro * s0, z0}, {ro * c1, yc + ro * s1, z0}, {ri * c1, yc + ri * s1, z0}, {ri * c0, yc + ri * s0, z0},
                             {ro * c0, yc + ro * s0, z1}, {ro * c1, yc + ro * s1, z1}, {ri * c1, yc + ri * s1, z1}, {ri * c0, yc + ri * s0, z1}};
            b.hexa(p, METAL);
        }
    }
    t.prism({{1547, 106}, {1553, 106}, {1554, 120}, {1546, 120}}, 0, 0.0012f, 0.0004f, METAL);
    b.bar(t.Z(1300), t.Z(1440), t.Y(166), 0.0028f, METAL_LIGHT, 8);
    // the ZF 4: the eyepiece, the rear ring, the square middle (its turret on top, the windage knob on the right), the
    // front ring, the objective; the bar under the rings; the mount's frame (its window) down on the right to the
    // dovetail base (its slot) on the receiver's right; the "fest" lever and its pivot
    const float SY = t.Y(42);
    b.bar(t.Z(414), t.Z(416), SY, 0.0130f, INK, 16);
    b.bar(t.Z(415), t.Z(447), SY, 0.0155f, METAL, 18);
    b.bar(t.Z(445), t.Z(479), SY, 0.0175f, METAL, 18);
    b.bar(t.Z(470), t.Z(615), SY, 0.0125f, METAL, 16);
    t.rprism({{478, 29}, {585, 29}, {585, 61}, {478, 61}}, 0, 0.0115f, 0.0060f, METAL);
    t.rprism({{511, 29}, {513, 17}, {542, 17}, {544, 29}}, 0, 0.0100f, 0.0040f, METAL);
    t.disc(522, 45, 13, RIGHT * 0.0130f, 0.0030f, METAL, 14);
    t.disc(522, 45, 6, RIGHT * 0.0160f, 0.0006f, METAL_LIGHT, 10);
    b.bar(t.Z(579), t.Z(611), SY, 0.0175f, METAL, 18);
    b.bar(t.Z(609), t.Z(642), SY, 0.0155f, METAL, 18);
    b.bar(t.Z(641), t.Z(643), SY, 0.0135f, INK, 16);
    t.prism({{447, 60}, {610, 60}, {610, 71}, {447, 71}}, 0.0030f, 0.0090f, 0.0015f, METAL);
    for (float x : {455.0f, 595.0f}) t.disc(x, 66, 4, RIGHT * 0.0125f, 0.0012f, METAL_LIGHT, 8);  // (the rings' screws)
    const float MX = 0.0140f, MW = 0.0030f;
    t.prism({{478, 71}, {592, 71}, {592, 86}, {478, 86}}, MX, MW, 0.0008f, METAL);
    t.prism({{478, 85}, {500, 85}, {500, 119}, {478, 119}}, MX, MW, 0.0008f, METAL);
    t.prism({{568, 85}, {592, 85}, {592, 119}, {568, 119}}, MX, MW, 0.0008f, METAL);
    t.prism({{430, 118}, {602, 118}, {602, 148}, {430, 148}}, 0.0185f, 0.0040f, 0.0010f, METAL);
    t.prism({{468, 131}, {560, 131}, {560, 140}, {468, 140}}, 0.0226f, 0.0003f, 0.0f, INK);
    t.strip({{606, 97}, {586, 100}, {560, 106}, {536, 113}}, 8.0f, 5.0f, 0.0200f, 0.0020f, METAL_LIGHT);
    t.disc(556, 108, 5, 0.0215f, 0.0020f, METAL, 10);
    tex = palette_texture({{WOOD, 112, 54, 32}, {METAL, 38, 40, 43}, {METAL_LIGHT, 64, 66, 69}, {INK, 14, 14, 15}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    if (getenv("PSXVR_LOD")) fprintf(stderr, "g43: %d triangles (lod %.2f)\n", m.nverts / 3, b.lod);
    m.muzzle_y = BY, m.muzzle_z = t.Z(1583);
    // the spent cases out of the port on the right
    eject(m, 0.014f, t.Y(112), t.Z(770), 1.0f, 0.9f, 0.2f, 0.0060f, 0.063f);
    // Manual reload (30/11, asked: as the StG 44's). The magazine (10 rounds): straight up into the stock, its sides x 660
    // and 800 (0.100 m along the gun, 27 mm across), its bottom at y 262 (the photo's slants from 255 to 270), its top
    // at y 160 - 26 mm of it in the well; taken 1.5 cm over its bottom. The bolt handle's knob on the left (x 676), up and
    // out from the receiver (1.95 rad from the right, round y 118), pulled back 8.5 cm into a notch (turned 0.3 rad up)
    // where it stays; let go short of it, or out of it, it goes forward and loads a full magazine put in (closed bolt).
    m.mag = true, m.mag_outside = true, m.mag_plain = true;
    m.mag_axis[0] = 0, m.mag_axis[1] = 1, m.mag_axis[2] = 0;
    m.mag_base[0] = 0, m.mag_base[1] = t.Y(262), m.mag_base[2] = t.Z(730);
    m.mag_len = (262 - 160) * G43_S, m.mag_inside = (196 - 160) * G43_S, m.mag_depth = 140 * G43_S, m.mag_width = 0.0270f;
    m.mag_hold = 0, m.hold_off[1] = 0.015f;
    m.bolt = true, m.bolt_closed = true;
    m.bolt_axis_y = t.Y(118), m.bolt_z = t.Z(676), m.bolt_floor = 0.0115f;
    m.bolt_a0 = 1.95f, m.bolt_a1 = 1.95f - 0.30f, m.bolt_travel = 0.085f;
    return &m;
}

// Sten Mk II (type 16), from a side photo (Sten.jpg, its right side, the muzzle at the right: 1992 px from the butt
// plate to the muzzle = 0.762 m): x px from the left, y px from the top. The fist holds the stock's front strut behind
// the trigger (x 650, y 290); the other hand the magazine standing out to the left (not in the photo: 32 rounds, 34 x
// 24 mm, 0.20 m of it, 4.5 cm in the housing). Each part is its outline traced on the photo, made solid (Outline). The
// magazine and the cocking handle's knob are drawn by the VR (they move: the reload by hand).
const vrhands::PistolModel *sten() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.762f / 1992.0f, 650, 290, -1};
    const float LEFT = -1.0f, RIGHT = 1.0f, RY = t.Y(101);
    // the receiver tube (y 52-150) with the cocking slot cut into its right side (y 72-100, x 800-1172: the photo's
    // edges) and the safety notch up from its back (to y 57, x 868-930; 26/11: cut in, not drawn on), its rear cap,
    // the peep sight on it
    const float RR = 0.0187f, px = 0.762f / 1992.0f;
    auto ang = [&](float ypx) { return asinf(std::max(-1.0f, std::min(1.0f, (101.0f - ypx) * px / RR))); };
    b.tube_cut(t.Z(702), t.Z(1292), RY, RR, METAL, INK,
               {{t.Z(800), t.Z(1172), ang(100), ang(72), 0.0040f}, {t.Z(868), t.Z(930), ang(72) - 0.001f, ang(57), 0.0040f}}, 40);
    b.bar(t.Z(664), t.Z(705), RY, 0.0199f, METAL_LIGHT, 18);
    t.prism({{700, 50}, {700, 14}, {706, 4}, {716, 4}, {722, 14}, {722, 50}}, 0, 0.0040f, 0.0010f, METAL);
    t.disc(711, 15, 4, 0, 0.0042f, INK, 8);
    // the ejection port housing (the magazine housing on its left) with the port cut through its right side, as big as
    // the magazine's section (26/11, the left side photo C_1.jpg: 34 mm along the gun, 24 mm high, across from the
    // magazine) - an opening, not drawn on: the dark inside 9 mm deep
    {
        const float HR = 0.0215f, HY = t.Y(103), half = 0.024f * 0.5f / HR;
        const float zc = t.Z(1385), hz = 0.034f * 0.5f;
        b.tube_cut(t.Z(1290), t.Z(1500), HY, HR, METAL, INK, {{zc + hz, zc - hz, -asinf(half), asinf(half), 0.0090f}}, 40,
                   true);  // (closed ends: the ring round the receiver and the barrel nut showed its inside)
    }
    t.prism({{1330, 66}, {1440, 66}, {1440, 140}, {1330, 140}}, LEFT * 0.0400f, 0.0200f, 0.0015f, METAL);  // the housing
    t.prism({{1338, 74}, {1432, 74}, {1432, 132}, {1338, 132}}, LEFT * 0.0598f, 0.0006f, 0.0f, INK);      // its mouth
    // the front sight, the barrel nut, the perforated sleeve, the barrel and its bore
    t.prism({{1510, 50}, {1526, 24}, {1538, 22}, {1546, 50}}, 0, 0.0015f, 0.0004f, METAL);
    b.bar(t.Z(1498), t.Z(1566), RY, 0.0192f, METAL_LIGHT, 18);
    b.bar(t.Z(1564), t.Z(1766), RY, 0.0190f, METAL, 18);
    for (float sd : {LEFT, RIGHT})
        for (float x : {1605.0f, 1658.0f, 1712.0f, 1745.0f})
            for (float y : {78.0f, 124.0f}) t.disc(x, y, 8, sd * 0.0172f, 0.0018f, INK, 8);
    b.bar(t.Z(1764), t.Z(1995), t.Y(104), 0.0085f, METAL, 14);
    b.bar(t.Z(1995), t.Z(1996), t.Y(104), 0.0045f, INK, 12);
    // the trigger housing under the tube: its rear block and the plate sloping up to the front, the guard, the trigger
    t.prism({{705, 148}, {872, 148}, {872, 254}, {705, 254}}, 0, 0.0120f, 0.0020f, METAL);
    t.prism({{870, 148}, {1290, 148}, {1085, 250}, {1005, 279}, {945, 289}, {890, 286}, {870, 272}}, 0, 0.0105f, 0.0020f, METAL);
    t.disc(905, 185, 16, RIGHT * 0.0105f, 0.0035f, METAL_LIGHT);  // the change lever's pin
    t.disc(1078, 192, 9, RIGHT * 0.0105f, 0.0020f, METAL_LIGHT);  // a screw
    t.strip({{737, 254}, {737, 328}, {748, 342}, {852, 342}, {865, 328}, {865, 252}}, 9.0f, 9.0f, 0, 0.0035f, METAL);
    t.strip({{771, 252}, {773, 282}, {778, 306}, {784, 324}}, 10.0f, 6.0f, 0, 0.0030f, METAL_LIGHT);
    // the rear plate joining the tube and the stock (its top and back inside the cap: no faces on the cap's own -
    // they flickered)
    t.prism({{668, 62}, {706, 62}, {706, 250}, {684, 250}, {668, 160}}, 0, 0.0150f, 0.0020f, METAL);
    // the skeleton stock: the tube down to the butt, the strut under it round its hole, the T butt plate with its holes
    t.strip({{682, 160}, {60, 360}}, 44.0f, 44.0f, 0, 0.0085f, METAL);  // (to the butt plate: it was 1 cm short)
    // the strut: a plate from the tube down to its point with a round hole through it (centre 588, 268, radius 32)
    t.holed({{497, 238}, {690, 174}, {690, 252}, {632, 312}, {600, 337}}, 588, 268, 32, 0, 0.0070f, METAL, 32);
    // the butt plate across the stock's end (26/11: its face to the shoulder - square to the gun, not along it), 22 mm
    // wide, 4 mm thick, along the photo's line (30, 218) - (108, 498), with its two holes through (32, 262), (88, 455)
    {
        float A[2] = {t.Y(216), t.Z(28)}, B[2] = {t.Y(500), t.Z(106)};  // (y, z)
        float U[2] = {B[0] - A[0], B[1] - A[1]}, L = sqrtf(U[0] * U[0] + U[1] * U[1]);
        U[0] /= L, U[1] /= L;
        float N[2] = {-U[1], U[0]};  // the plate's face (in y z, square to its length)
        const float W = 0.011f, T = 0.002f, HR = 20 * px;
        auto at = [&](float x, float u, float n, float *o) { o[0] = x, o[1] = A[0] + U[0] * u + N[0] * n, o[2] = A[1] + U[1] * u + N[1] * n; };
        auto along = [&](float ypx, float zpx) {  // a photo point's place along the plate
            return (t.Y(ypx) - A[0]) * U[0] + (t.Z(zpx) - A[1]) * U[1];
        };
        float h1 = along(262, 32), h2 = along(455, 88);
        auto solid = [&](float u0, float u1) {
            if (u1 - u0 < 1e-4f) return;
            float p[8][3];
            at(-W, u0, T, p[0]), at(W, u0, T, p[1]), at(W, u1, T, p[2]), at(-W, u1, T, p[3]);
            at(-W, u0, -T, p[4]), at(W, u0, -T, p[5]), at(W, u1, -T, p[6]), at(-W, u1, -T, p[7]);
            b.hexa(p, METAL);
        };
        auto holed_sq = [&](float uc) {  // a square of the plate round a hole
            const int S = 24;
            for (int i = 0; i < S; i++) {
                float a0 = 6.2831853f * i / S, a1 = 6.2831853f * (i + 1) / S;
                auto outer = [&](float a, float &x, float &u) {
                    float c = cosf(a), sn = sinf(a), m = std::max(fabsf(c), fabsf(sn));
                    x = c / m * W, u = uc + sn / m * W;
                };
                float ox0, ou0, ox1, ou1;
                outer(a0, ox0, ou0), outer(a1, ox1, ou1);
                float q[4][2] = {{HR * cosf(a0), uc + HR * sinf(a0)}, {HR * cosf(a1), uc + HR * sinf(a1)}, {ox1, ou1}, {ox0, ou0}};
                float p[8][3];
                for (int k = 0; k < 4; k++) at(q[k][0], q[k][1], T, p[k]), at(q[k][0], q[k][1], -T, p[4 + k]);
                b.hexa(p, METAL);
            }
        };
        solid(0, h1 - W), holed_sq(h1), solid(h1 + W, h2 - W), holed_sq(h2), solid(h2 + W, L);
    }
    tex = palette_texture({{METAL, 50, 54, 50}, {METAL_LIGHT, 70, 74, 70}, {INK, 18, 19, 18}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = t.Y(104), m.muzzle_z = t.Z(1996);
    // 9 mm cases out of the port on the right; the magazine out to the left (its base 0.215 m out, its top in the
    // housing), held 9 cm out; the cocking handle's knob at the front of its slot, back 11 cm to the notch (x 900)
    eject(m, 0.022f, t.Y(103), t.Z(1385), 1.0f, 0.15f, 0.1f, 0.0049f, 0.019f);
    m.eject_speed = 0.55f;  // (out of the port barely: they seem to drop out)
    m.mag = true, m.mag_outside = true, m.mag_plain = true;
    m.mag_base[0] = LEFT * 0.215f, m.mag_base[1] = t.Y(103), m.mag_base[2] = t.Z(1385);
    m.mag_axis[0] = 1, m.mag_axis[1] = 0, m.mag_axis[2] = 0;
    m.mag_len = 0.200f, m.mag_inside = 0.045f, m.mag_depth = 0.034f, m.mag_width = 0.024f, m.mag_hold = 0.06f;
    // the knob stands out of the slot's floor at its middle (y 86) at the front (x 1195); back to x 900, up the notch
    // to y 64 - turned about the tube's axis
    m.bolt = true;
    m.bolt_axis_y = RY, m.bolt_z = t.Z(1190), m.bolt_floor = RR - 0.0040f;
    m.bolt_a0 = ang(86), m.bolt_a1 = ang(64), m.bolt_travel = t.Z(898) - t.Z(1190);
    return &m;
}

// Sturmgewehr 44 (type 17), from a side photo (Sturmgewehr_44.jpg, its left side, the muzzle at the left: 783 px from
// the muzzle to the butt plate = 0.94 m): x px from the left, y px from the top. The fist holds the pistol grip (x 540,
// y 135); the other hand the magazine or the handguard. Each part is its outline traced on the photo, made solid
// (Outline, as the Sten's): the muzzle nut, the front sight, the barrel and the cleaning rod under the gas tube; the
// gas block and the handguard round the gas tube; the receiver with the rear sight's base, its end cap; the trigger
// housing, the guard, the trigger, the pistol grip; the magazine well and the curved 30-round magazine (in pieces); the
// wooden stock. The cocking handle's knob on the left.
const vrhands::PistolModel *stg44() {
    static std::vector<unsigned char> tex;
    static Builder b;
    static vrhands::PistolModel m;
    static bool built = false;
    if (built) return &m;
    built = true;
    Outline t{b, 0.94f / 783.0f, 540, 135, 1};
    const float LEFT = -1.0f, BY = t.Y(65);  // the barrel's axis
    // the muzzle nut, the front sight on its base, the barrel (thicker behind), the cleaning rod and its knob
    b.bar(t.Z(9), t.Z(22), BY, 0.0096f, METAL, 14);
    t.prism({{18, 54}, {22, 54}, {22, 58}, {18, 58}}, 0, 0.0060f, 0.0010f, METAL);  // (29/11 corrections: the nut's top)
    b.bar(t.Z(46), t.Z(92), BY, 0.0072f, METAL, 14);
    b.bar(t.Z(92), t.Z(135), BY, 0.0078f, METAL, 14);
    b.bar(t.Z(94), t.Z(134), t.Y(43.5f), 0.0024f, METAL_LIGHT, 8);
    b.bar(t.Z(89), t.Z(95), t.Y(43.5f), 0.0045f, METAL_LIGHT, 10);
    t.prism({{126, 39}, {133, 39}, {133, 48}, {126, 48}}, 0, 0.0045f, 0.0010f, METAL_LIGHT);  // the rod's ferrule at the gas block
    // the gas block and the handguard round the gas tube (round above and below)
    t.rprism({{133, 35}, {168, 35}, {168, 73}, {133, 72}}, 0, 0.0130f, 0.0070f, METAL, {1, 3});
    // (29/11, its section on stg_44.glb: a pear - the round gas tube on top, 20 mm, over the part round the barrel, 30
    // mm across; it was a box 30 mm across up to its top)
    t.rprism({{167, 51}, {316, 51}, {316, 80}, {300, 79}, {180, 75}, {167, 74}}, 0, 0.0150f, 0.0070f, METAL_LIGHT, {0, 5});
    b.bar(t.Z(316), t.Z(167), 0.1101f, 0.0100f, METAL_LIGHT, 20);
    // the receiver, the rear sight's base on it, its end cap and the ring before the stock
    // (29/11, its section on stg_44.glb: the bolt's housing on top round and narrower - 20 mm - over the lower part, 31
    // mm across; it was a box 33 mm across)
    t.rprism({{316, 50}, {548, 50}, {548, 88}, {360, 88}, {345, 82}, {316, 80}}, 0, 0.0155f, 0.0060f, METAL, {0, 1, 5});
    t.rprism({{316, 34}, {548, 34}, {548, 56}, {316, 56}}, 0, 0.0102f, 0.0102f, METAL, {1, 3});
    // (glb: a pear as the receiver - round on top, 23 mm, over the lower part, 31 mm)
    t.rprism({{548, 50}, {582, 50}, {582, 90}, {548, 90}}, 0, 0.0155f, 0.0080f, METAL_LIGHT, {1, 3});
    t.rprism({{548, 34}, {582, 34}, {582, 60}, {548, 60}}, 0, 0.0115f, 0.0115f, METAL_LIGHT, {1, 3});
    t.rprism({{582, 33}, {598, 33}, {598, 91}, {582, 91}}, 0, 0.0178f, 0.0080f, METAL, {1, 3});
    t.prism({{310, 80}, {341, 80}, {348, 83}, {348, 86}, {310, 86}}, 0, 0.0160f, 0.0015f, METAL);  // the receiver's lower edge, front
    // the trigger housing, the guard, the trigger; the pistol grip
    t.prism({{400, 87}, {548, 87}, {547, 93}, {540, 102}, {510, 110}, {455, 116}, {450, 128}, {412, 128}, {403, 122}, {400, 110}}, 0, 0.0130f,
            0.0020f, METAL);
    t.strip({{452, 110}, {454, 132}, {463, 144}, {494, 145}, {503, 134}, {505, 108}}, 5.0f, 5.0f, 0, 0.0070f, METAL);  // (glb: 14-20 mm across)
    t.strip({{481, 112}, {486, 124}, {483, 136}}, 4.0f, 2.5f, 0, 0.0030f, METAL_LIGHT);
    t.prism({{503, 108}, {515, 108}, {515, 121}, {506, 130}}, 0, 0.0060f, 0.0010f, METAL);  // the guard's rear foot
    // (29/11 corrections, the green on sovrapposizione_stg44_correzioni.png: the web from the housing down to the grip's
    // top, the guard's inner corners, the strut from the guard down the grip's front)
    t.prism({{514, 112}, {516, 108}, {542, 98}, {545, 104}, {516, 116}}, 0, 0.0130f, 0.0015f, METAL);
    t.prism({{492, 112}, {502, 112}, {502, 122}, {500, 122}, {492, 114}}, 0, 0.0080f, 0.0010f, METAL);
    t.prism({{454, 115}, {461, 115}, {460, 119}, {455, 121}}, 0, 0.0060f, 0.0010f, METAL);
    t.prism({{502, 135}, {507, 127}, {512, 124}, {517, 129}, {516, 136}, {506, 138}}, 0, 0.0100f, 0.0015f, METAL);  // (cut back: 2nd corrections)
    t.rprism({{511, 120}, {534, 106}, {544, 105}, {578, 164}, {577, 172}, {550, 188}, {542, 186}, {538, 178}}, 0, 0.0150f, 0.0060f,
             BAKELITE, {1});
    // the magazine well (the magazine is the VR's: taken out and put in by hand - curved, mag_curve)
    // (30/11, stg_44.glb: its mouth 25 mm under the axis, not 20, its front 6 mm further back)
    t.prism({{359, 86}, {410, 86}, {410, 114}, {357, 114}}, 0, 0.0160f, 0.0020f, METAL);
    // the wooden stock: the wrist from the ring, then the butt down to the plate
    // (29/11, stg_44.glb: the stock 28-31 mm across, well rounded above and below - it was 42 mm)
    t.rprism({{598, 35}, {625, 37}, {645, 47}, {645, 96}, {598, 90}}, 0, 0.0150f, 0.0100f, WOOD, {3});
    t.rprism({{645, 47}, {720, 52}, {785, 57}, {792, 64}, {790, 155}, {782, 162}, {750, 158}, {645, 96}}, 0, 0.0148f, 0.0090f, WOOD,
             {7});
    // ---- the details (29/11, a pass over the photo enlarged: 1.2 mm a pixel). On the sides: a plate standing proud of
    // a face (face: that part's half width, m), the left (1), the right (2) or both (3) sides; a dark one is an opening
    // or a recess, a lighter one a pressed rib or a raised panel
    auto side_plate = [&](std::initializer_list<std::pair<float, float>> px, float face, float proud, int col, int sides) {
        for (float sd : {-1.0f, 1.0f})
            if ((sd < 0 && (sides & 1)) || (sd > 0 && (sides & 2))) t.prism(px, sd * (face + proud / 2 - 0.0002f), proud / 2 + 0.0002f, 0.0f, col);
    };
    auto side_disc = [&](float cx, float cy, float r, float face, float proud, int col, int sides) {
        for (float sd : {-1.0f, 1.0f})
            if ((sd < 0 && (sides & 1)) || (sd > 0 && (sides & 2))) t.disc(cx, cy, r, sd * (face + proud / 2 - 0.0002f), proud / 2 + 0.0002f, col, 12);
    };
    auto side_strip = [&](const std::vector<std::pair<float, float>> &pts, float w, float face, float proud, int col, int sides) {
        for (float sd : {-1.0f, 1.0f})
            if ((sd < 0 && (sides & 1)) || (sd > 0 && (sides & 2))) t.strip(pts, w, w, sd * (face + proud / 2 - 0.0002f), std::max(0.0007f, proud / 2 + 0.0002f), col);
    };
    const int L1 = 1, R2 = 2, BOTH = 3;
    // the muzzle nut knurled (rings), the barrel's thin step behind the sight base; the front sight's hood a little
    // wider than its web, the web's recess, the base's screw
    for (int i = 0; i < 6; i++) b.bar(t.Z(9.5f + 2.0f * i), t.Z(10.5f + 2.0f * i), BY, 0.0100f, METAL_LIGHT, 14);
    b.bar(t.Z(46), t.Z(50), BY, 0.0064f, METAL, 14);
    // the gas block's window, the small hole behind it on the handguard; the handguard's pressed panel with its four
    // vent holes
    side_plate({{142, 47}, {158, 47}, {158, 57}, {142, 57}}, 0.0130f, 0.0006f, INK, BOTH);
    side_plate({{186, 52}, {298, 52}, {292, 70}, {194, 71}, {188, 66}}, 0.0150f, 0.0010f, FIELD_GREY, BOTH);
    for (float hx : {204.0f, 225.0f, 246.0f, 267.0f}) side_disc(hx, 66.0f + (hx - 204) / 63.0f * 2, 1.8f, 0.0160f, 0.0006f, INK, BOTH);
    // the receiver: its two front vent slots, the pressed ribs, the cocking handle's hole and the bolt's slot on the
    // left, the ejection port on the right; the window plate over the trigger housing; the pins; the selector's button
    side_plate({{321, 61}, {325, 61}, {325, 76}, {321, 76}}, 0.0155f, 0.0006f, INK, BOTH);
    side_plate({{335, 61}, {339, 61}, {339, 76}, {335, 76}}, 0.0155f, 0.0006f, INK, BOTH);
    side_strip({{340, 63.5f}, {435, 63.5f}}, 3.0f, 0.0155f, 0.0012f, FIELD_GREY, BOTH);
    side_strip({{447, 66}, {544, 66}}, 3.0f, 0.0155f, 0.0012f, FIELD_GREY, BOTH);
    // (on the round upper part: at its widest, 10.2 mm out)
    side_disc(402, 43, 4.0f, 0.0100f, 0.0006f, INK, L1);
    side_plate({{431, 41}, {549, 41}, {549, 46}, {431, 46}}, 0.0100f, 0.0006f, INK, L1);
    side_plate({{541, 37}, {549, 37}, {549, 42}, {541, 42}}, 0.0100f, 0.0006f, INK, L1);  // (the notch at its rear end)
    side_plate({{440, 39}, {495, 39}, {495, 49}, {440, 49}}, 0.0100f, 0.0006f, INK, R2);
    side_plate({{444, 71}, {475, 71}, {475, 86}, {444, 86}}, 0.0155f, 0.0008f, FIELD_GREY, BOTH);
    for (auto pin : {std::array<float, 3>{422.5f, 79, 3}, {414, 86, 2.5f}, {427, 86, 2.5f}, {531, 82.5f, 2}})
        side_disc(pin[0], pin[1], pin[2], 0.0155f, 0.0010f, METAL_LIGHT, BOTH);
    for (auto pin : {std::array<float, 3>{424, 114, 3}, {491, 95, 2.5f}}) side_disc(pin[0], pin[1], pin[2], 0.0130f, 0.0010f, METAL_LIGHT, BOTH);
    side_disc(519, 85, 5.0f, 0.0155f, 0.0030f, METAL_LIGHT, L1);  // the selector's push button (left), its end on the right
    side_disc(519, 85, 3.5f, 0.0155f, 0.0015f, METAL_LIGHT, R2);
    // the magazine release button (left) and the ribs of the magazine well; the safety lever by the grip's top
    side_disc(417.5f, 99, 7.0f, 0.0130f, 0.0025f, METAL_LIGHT, L1);
    side_disc(417.5f, 99, 4.5f, 0.0130f, 0.0040f, METAL, L1);
    side_strip({{366, 99.5f}, {392, 99.5f}}, 2.0f, 0.0160f, 0.0010f, FIELD_GREY, BOTH);
    side_strip({{366, 108}, {400, 108}}, 2.0f, 0.0160f, 0.0010f, FIELD_GREY, BOTH);
    side_strip({{502, 101}, {505, 111}, {508, 121}}, 3.5f, 0.0130f, 0.0024f, METAL_LIGHT, L1);
    // the grip's grooves (ridges across it, rising to its back, inside its rounded edges) and its screw
    for (int i = 0; i < 11; i++) {
        float u = 0.10f + 0.08f * i;
        float fx = 511 + 27 * u + 5, fy = 120 + 58 * u, bx = 544 + 34 * u - 5, by = 105 + 59 * u;
        side_strip({{fx, fy}, {bx, by}}, 1.4f, 0.0150f, 0.0008f, EMBLEM, BOTH);
    }
    side_disc(548, 150, 3.0f, 0.0150f, 0.0015f, METAL, BOTH);
    // the end cap's screw; the stock's sling plate (an oval let into the wood) with its slot; the butt plate with its
    // heel tang along the top and its toe along the bottom
    side_disc(565, 79, 3.0f, 0.0155f, 0.0012f, METAL_LIGHT, BOTH);
    {
        std::vector<std::pair<float, float>> ov;
        for (int i = 0; i < 16; i++) {
            float a = 6.2831853f * i / 16;
            ov.push_back({705 + 26 * cosf(a), 100 + 16 * sinf(a) - 4 * cosf(a)});  // (its front end a little lower)
        }
        for (float sd : {-1.0f, 1.0f}) t.prism_v(ov, sd * (0.0148f + 0.0004f), 0.0006f, 0.0f, WOOD_DARK);
        side_strip({{711, 93}, {706, 110}}, 3.0f, 0.0154f, 0.0010f, INK, BOTH);
    }
    t.prism({{783, 58}, {792, 64}, {790, 155}, {782, 162}, {779, 160}, {781, 150}}, 0, 0.0152f, 0.0010f, METAL);
    t.strip({{724, 53.5f}, {752, 55}, {782, 58}}, 3.0f, 3.0f, 0, 0.0110f, METAL);
    t.strip({{746, 156}, {782, 161}}, 3.0f, 3.0f, 0, 0.0120f, METAL);
    // ---- the sights (29/11, asked: "cura meglio i mirini"), measured on a reference model of the StG 44 (stg_44.glb,
    // its front_sight_* and rear_sight_* parts; only measured - its geometry is not in the game): 4.8 of its units from
    // the muzzle to the butt = 0.94 m, put on the photo's muzzle and barrel axis (its front sight's top 70 mm over the
    // axis, as in the photo). Model frame, metres.
    auto hx = [&](float xa, float xb, std::initializer_list<std::array<float, 2>> back, std::initializer_list<std::array<float, 2>> front,
                  int col) {  // a body from xa to xb across, its side outline (y, z) at the back face and the front face
        float p[8][3];
        auto bk = back.begin(), fr = front.begin();
        const int ord[4] = {0, 1, 1, 0};
        for (int i = 0; i < 4; i++) {
            const auto &q = bk[i < 2 ? 0 : 1], &r = fr[i < 2 ? 0 : 1];
            float x = ord[i] ? xb : xa;
            p[i][0] = x, p[i][1] = q[0], p[i][2] = q[1], p[4 + i][0] = x, p[4 + i][1] = r[0], p[4 + i][2] = r[1];
        }
        b.hexa(p, col);
    };
    // Front sight: the clamp round the barrel and the block over it (16 mm across), its two cross pins; the web (8.8 mm
    // thick) straight in front, its back slanting forward to the hood, a recess in each side; the post - a blade 9 mm
    // long tapering to its point (1.2 mm at its tip); round it the hood, an open band of sheet steel 1.2 mm thick (17.4
    // x 23 mm outside, 19 mm long) - it was a solid block
    {
        const float zf = -0.6216f, zb = -0.5938f;
        b.bar(zb, zf, BY, 0.0080f, METAL, 18);
        b.block(zb - 0.0006f, zf, 0.1000f, BY, 0.1000f, BY, 0.0079f, 0.0079f, METAL);
        hx(-0.0044f, 0.0044f, {{0.1370f, -0.6020f}, {0.0995f, -0.5944f}}, {{0.1370f, zf}, {0.0995f, zf}}, METAL);
        for (float sd : {-1.0f, 1.0f})  // the recess in each side of the web
            hx(sd * 0.0044f, sd * 0.0048f, {{0.1335f, -0.6040f}, {0.1035f, -0.5975f}}, {{0.1335f, zf + 0.0030f}, {0.1035f, zf + 0.0030f}}, LEVER);
        const float pa[3] = {-0.0046f, 0.0922f, -0.61235f}, pb[3] = {0.0046f, 0.0922f, -0.61235f};
        const float qa[3] = {-0.0081f, 0.09205f, -0.59875f}, qb[3] = {0.0081f, 0.09205f, -0.59875f};
        rod(b, pa, pb, 0.0020f, METAL_LIGHT, 12), rod(b, qa, qb, 0.00145f, METAL_LIGHT, 10);
        {  // the post
            float p[8][3] = {{-0.0005f, 0.1452f, -0.6092f}, {0.0005f, 0.1452f, -0.6092f}, {0.0015f, 0.1365f, -0.6092f}, {-0.0015f, 0.1365f, -0.6092f},
                             {-0.0005f, 0.1452f, -0.6142f}, {0.0005f, 0.1452f, -0.6142f}, {0.0015f, 0.1365f, -0.6180f}, {-0.0015f, 0.1365f, -0.6180f}};
            b.hexa(p, METAL_LIGHT);
        }
        // the hood: a rounded-square band (a superellipse, exponent 3) round (0, 142.7 mm)
        const int N = 32;
        const float cy = 0.1427f, A = 0.0087f, B = 0.0115f, T = 0.0012f, z0 = -0.6027f, z1 = -0.6220f;
        auto se = [&](float a, float ra, float rb, float &x, float &y) {
            float c = cosf(a), sn = sinf(a);
            x = ra * (c < 0 ? -1.0f : 1.0f) * powf(fabsf(c), 2.0f / 3.0f), y = cy + rb * (sn < 0 ? -1.0f : 1.0f) * powf(fabsf(sn), 2.0f / 3.0f);
        };
        for (int i = 0; i < N; i++) {
            float a0 = 6.2831853f * i / N, a1 = 6.2831853f * (i + 1) / N, ox0, oy0, ox1, oy1, ix0, iy0, ix1, iy1;
            se(a0, A, B, ox0, oy0), se(a1, A, B, ox1, oy1), se(a0, A - T, B - T, ix0, iy0), se(a1, A - T, B - T, ix1, iy1);
            float p[8][3] = {{ox0, oy0, z0}, {ox1, oy1, z0}, {ix1, iy1, z0}, {ix0, iy0, z0},
                             {ox0, oy0, z1}, {ox1, oy1, z1}, {ix1, iy1, z1}, {ix0, iy0, z1}};
            b.hexa(p, METAL);
        }
    }
    // Rear sight: on the receiver a flange and the base (15 mm across, its ends sloping); the bed plate on it, the
    // hinge's ears at its front with their pin, the leaf spring's wedge under the leaf; the leaf (11.8 mm across, 4 mm
    // thick) from the hinge back to the notch plate (16.6 mm across, leaning back, its U notch 2 mm wide and 2 mm deep);
    // the slider round the leaf with its two round knobs standing out of the sides (32.8 mm across them)
    {
        b.block(-0.1600f, -0.2516f, 0.1230f, 0.1212f, 0.1230f, 0.1212f, 0.0075f, 0.0075f, METAL);
        hx(-0.0075f, 0.0075f, {{0.1335f, -0.1787f}, {0.1230f, -0.1754f}}, {{0.1335f, -0.2365f}, {0.1230f, -0.2407f}}, METAL);
        b.block(-0.1788f, -0.2364f, 0.1361f, 0.1335f, 0.1361f, 0.1335f, 0.0075f, 0.0075f, METAL);
        hx(-0.0060f, 0.0060f, {{0.1361f, -0.1790f}, {0.1355f, -0.1790f}}, {{0.1395f, -0.2200f}, {0.1355f, -0.2200f}}, METAL);
        b.block(-0.2205f, -0.2355f, 0.1430f, 0.1335f, 0.1430f, 0.1335f, 0.0075f, 0.0075f, METAL);
        {
            const float ea[3] = {-0.0075f, 0.1430f, -0.2283f}, eb[3] = {0.0075f, 0.1430f, -0.2283f};
            const float pa[3] = {-0.0079f, 0.14215f, -0.22765f}, pb[3] = {0.0079f, 0.14215f, -0.22765f};
            rod(b, ea, eb, 0.0033f, METAL, 14), rod(b, pa, pb, 0.00105f, METAL_LIGHT, 10);
        }
        b.block(-0.1820f, -0.2340f, 0.1440f, 0.1400f, 0.1440f, 0.1400f, 0.0059f, 0.0059f, METAL_LIGHT);
        for (float sd : {-1.0f, 1.0f})  // the notch plate's two halves either side of the notch
            hx(sd * 0.0010f, sd * 0.0083f, {{0.1478f, -0.1762f}, {0.1433f, -0.1762f}}, {{0.1478f, -0.1820f}, {0.1400f, -0.1820f}}, METAL_LIGHT);
        hx(-0.0010f, 0.0010f, {{0.1458f, -0.1762f}, {0.1433f, -0.1762f}}, {{0.1458f, -0.1820f}, {0.1400f, -0.1820f}}, METAL_LIGHT);
        b.block(-0.1900f, -0.1983f, 0.1472f, 0.1372f, 0.1472f, 0.1372f, 0.0080f, 0.0080f, METAL);  // (the slider: its knobs bigger than its body)
        for (float sd : {-1.0f, 1.0f}) {
            const float ka[3] = {sd * 0.0079f, 0.14205f, -0.19415f}, kb[3] = {sd * 0.0138f, 0.14205f, -0.19415f};
            const float ca[3] = {sd * 0.0137f, 0.14205f, -0.19415f}, cb[3] = {sd * 0.0164f, 0.14205f, -0.19415f};
            rod(b, ka, kb, 0.00595f, METAL, 18), rod(b, ca, cb, 0.00395f, METAL_LIGHT, 14);
        }
    }
    tex = palette_texture({{METAL, 44, 45, 47}, {METAL_LIGHT, 64, 65, 66}, {WOOD, 150, 84, 40}, {BAKELITE, 104, 56, 30},
                           {FIELD_GREY, 56, 57, 60}, {LEVER, 30, 31, 33}, {INK, 12, 12, 13}, {EMBLEM, 70, 36, 18},
                           {WOOD_DARK, 112, 58, 28}});
    m.tw = TW, m.th = TH, m.rgba = tex.data();
    add_detail(m);
    m.nverts = (int)(b.mesh.size() / 8), m.mesh = b.mesh.data();
    m.muzzle_y = BY, m.muzzle_z = t.Z(9);
    // the spent cases (the ejection port on the right, over the trigger housing)
    eject(m, 0.018f, t.Y(48), t.Z(470), 1.0f, 0.6f, 0.2f, 0.0060f, 0.033f);
    // Manual reload (29/11): the magazine taken by its curved bottom (hold_off), put in from below.
    // 30/11, measured on stg_44.glb instead: an arc of one circle all along (its middle line 0.4737 m round a centre
    // level with its top, 0.47 m ahead), upright at its top (y 0.0477, z -0.1847), 0.218 m round to the floor plate's
    // bottom = 0.46 rad; 55 x 22.2 mm, 23 mm of it in the well. The details are drawn by the VR (mag_boxes).
    m.eject_speed = 0.8f;
    {
        const float L = 0.218f, top[3] = {0, 0.0477f, -0.1847f};
        m.mag = true, m.mag_outside = true, m.mag_plain = true;
        m.mag_axis[0] = 0, m.mag_axis[1] = 1, m.mag_axis[2] = 0;
        for (int r = 0; r < 3; r++) m.mag_base[r] = top[r] - m.mag_axis[r] * L;
        m.mag_len = L, m.mag_inside = 0.0234f, m.mag_depth = 0.0550f, m.mag_width = 0.0222f, m.mag_hold = 0;
        m.mag_straight = 0, m.mag_curve = 0.460f;
        m.hold_off[1] = 0.080f, m.hold_off[2] = -0.040f;  // (30/11, asked higher three times: 8 cm up from its bottom)
    }
    // the cocking handle on the left at the receiver's front (x 402, y 42), straight back 9 cm and let go: no notch
    m.bolt = true, m.bolt_closed = true;
    m.bolt_axis_y = t.Y(43), m.bolt_z = t.Z(402), m.bolt_floor = 0.0100f;  // (its hole: x 402)
    // (30/11, asked: it went back only 9 cm and did not lock) back to the slot's rear end (x 545) and turned up into the
    // notch there (0.3 rad: the knob 3 mm up) - it stays back; out of the notch it goes forward and loads
    m.bolt_a0 = 3.14159265f, m.bolt_a1 = 3.14159265f - 0.30f, m.bolt_travel = t.Z(545) - t.Z(402);
    m.bolt_grab_off[2] = 0.050f;  // (30/11: taken further back, asked twice: 5 cm)
    return &m;
}

}  // namespace weapons
