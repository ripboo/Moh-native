// VR hands (see vr_hands.h): smooth procedural hands (rounded palm, capsule phalanges, nails, sleeve) built
// around the controller grip, lit like the outdoors, plus an additive aim ray.
#include "vr_hands.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../core/psx.h"
#include "vr_glove.h"

namespace vrhands {

namespace {

struct V {
    float p[3], n[3];
    uint8_t c[4];
    float t[2] = {0, 0};  // (a box with a texture: its face's own coordinates, metres)
    int32_t mat = -1;     // (that texture's tile; -1 none)
};
// a point on a box's face (box coordinates lp, the face's normal ln) laid on the texture as the weapons' are: from the
// side it faces most (x: z and y, y: z and x, z: x and y)
static void face_uv(const float lp[3], const float ln[3], float t[2]) {
    float ax = fabsf(ln[0]), ay = fabsf(ln[1]), az = fabsf(ln[2]);
    if (ax >= ay && ax >= az) t[0] = lp[2], t[1] = lp[1];
    else if (ay >= az) t[0] = lp[2], t[1] = lp[0];
    else t[0] = lp[0], t[1] = lp[1];
}
const unsigned char *atlas_rgba = nullptr;
int atlas_n = 0, atlas_px = 16;
float atlas_m[8][2] = {};
int g_box_mat = -1;  // (the texture of the boxes being made: draw_boxes sets it for each)

struct CB {
    Mat4 vp;
    uint32_t srgb, additive, pad[2];
};
struct DCB {  // the textures' constants (register b1)
    int slot_tile[16];
    float tile_m[8][4];
    uint32_t on, px, pad[2];
};
ID3D11Buffer *dcbuf;
ID3D11ShaderResourceView *atlas_srv = nullptr;

ID3D11Device *dev;
ID3D11DeviceContext *ctx;
ID3D11VertexShader *vs;
ID3D11PixelShader *ps;
ID3D11InputLayout *layout;
ID3D11Buffer *cbuf, *vbuf;
UINT vbuf_cap = 0;
ID3D11RasterizerState *raster;
ID3D11DepthStencilState *ds_write, *ds_test;
ID3D11BlendState *bs_opaque, *bs_add;

const char *src = R"(
cbuffer C : register(b0) { row_major float4x4 vp; uint srgb; uint additive; uint2 pad; };
cbuffer D : register(b1) { int4 slot_tile[4]; float4 tile_m[8]; uint det_on; uint det_px; uint2 dpad; };
Texture2D det : register(t1);
struct VI { float3 p : POSITION; float3 n : NORMAL; float4 c : COLOR; float2 t : TEXCOORD0; int mat : TEXCOORD1; };
struct VO { float4 p : SV_Position; float3 n : NORMAL; float4 c : COLOR; float2 t : TEXCOORD0;
            nointerpolation int mat : TEXCOORD1; };
VO vs_main(VI i) { VO o; o.p = mul(vp, float4(i.p, 1)); o.n = i.n; o.c = i.c; o.t = i.t; o.mat = i.mat; return o; }
float4 ps_main(VO i) : SV_Target {
    float3 c = i.c.rgb;
    if (det_on && i.mat >= 0) {  // (a box with the weapons' texture: the magazines)
        int n = (int)det_px;
        float2 f = frac(i.t / tile_m[i.mat].xy);
        c *= det.Load(int3(min((int2)(f * n), n - 1) + int2(i.mat * n, 0), 0)).rgb * (255.0 / 128.0);
    }
    if (!additive) {
        // outdoor light: warm sun from above, blue sky fill, a little warm light scattered through the skin
        float3 n = normalize(i.n);
        float3 sun = normalize(float3(0.35, 0.85, 0.4));
        float d = dot(n, sun);
        float wrap = saturate((d + 0.35) / 1.35);                     // soft terminator
        float sky = 0.5 + 0.5 * n.y;
        float3 light = (float3(0.85, 0.88, 1.0) * wrap * 0.75 + lerp(float3(0.22, 0.2, 0.2), float3(0.30, 0.33, 0.42), sky)) * 0.7;
        float3 sss = float3(0.25, 0.06, 0.03) * saturate(1 - abs(d)) * i.c.a;  // skin only (alpha = skin amount)
        c = c * light + c * sss;
    }
    if (srgb) c = pow(saturate(c), 2.2);
    return float4(c * (additive ? i.c.a : 1), 1);
}
)";

// a box of size s centred on the origin of m (m: local -> LOCAL space); used for the aim ray
void box(std::vector<V> &out, const Mat4 &m, float sx, float sy, float sz, uint32_t rgb, uint8_t alpha = 255) {
    static const float N[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const float U[6][3] = {{0, 1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}};
    uint8_t c[4] = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, alpha};
    const float h[3] = {sx * 0.5f, sy * 0.5f, sz * 0.5f};
    for (int f = 0; f < 6; f++) {
        const float *n = N[f], *u = U[f];
        float w[3] = {n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]};
        V q[4];
        const float cs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int k = 0; k < 4; k++) {
            float lp[3];
            for (int i = 0; i < 3; i++) lp[i] = (n[i] + u[i] * cs[k][0] + w[i] * cs[k][1]) * h[i];
            for (int i = 0; i < 3; i++) {
                q[k].p[i] = m.m[i][0] * lp[0] + m.m[i][1] * lp[1] + m.m[i][2] * lp[2] + m.m[i][3];
                q[k].n[i] = m.m[i][0] * n[0] + m.m[i][1] * n[1] + m.m[i][2] * n[2];
            }
            face_uv(lp, n, q[k].t), q[k].mat = g_box_mat;
            memcpy(q[k].c, c, 4);
        }
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        for (int i : idx) out.push_back(q[i]);
    }
}

// a round bar along z (16 sides), sx / sy its diameters, sz its length; dome: its -z end a half ball (within sz)
void rod_z(std::vector<V> &out, const Mat4 &m, float sx, float sy, float sz, uint32_t rgb, bool dome) {
    const int N = 16, RINGS = 4;
    uint8_t c[4] = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 0};
    const float rx = sx * 0.5f, ry = sy * 0.5f, rd = std::min(rx, ry), z1 = sz * 0.5f, z0 = dome ? -sz * 0.5f + rd : -sz * 0.5f;
    auto put = [&](float x, float y, float z, float nx, float ny, float nz) {
        V v;
        for (int i = 0; i < 3; i++) {
            v.p[i] = m.m[i][0] * x + m.m[i][1] * y + m.m[i][2] * z + m.m[i][3];
            v.n[i] = m.m[i][0] * nx + m.m[i][1] * ny + m.m[i][2] * nz;
        }
        {
            const float lp[3] = {x, y, z}, ln[3] = {nx, ny, nz};
            face_uv(lp, ln, v.t), v.mat = g_box_mat;
        }
        memcpy(v.c, c, 4);
        out.push_back(v);
    };
    for (int k = 0; k < N; k++) {
        float a0 = 6.2831853f * k / N, a1 = 6.2831853f * (k + 1) / N;
        float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
        // the side
        put(rx * c0, ry * s0, z0, c0, s0, 0), put(rx * c1, ry * s1, z0, c1, s1, 0), put(rx * c1, ry * s1, z1, c1, s1, 0);
        put(rx * c0, ry * s0, z0, c0, s0, 0), put(rx * c1, ry * s1, z1, c1, s1, 0), put(rx * c0, ry * s0, z1, c0, s0, 0);
        // the back end (+z), flat
        put(0, 0, z1, 0, 0, 1), put(rx * c0, ry * s0, z1, 0, 0, 1), put(rx * c1, ry * s1, z1, 0, 0, 1);
        if (!dome) {
            put(0, 0, z0, 0, 0, -1), put(rx * c1, ry * s1, z0, 0, 0, -1), put(rx * c0, ry * s0, z0, 0, 0, -1);
            continue;
        }
        // the front end: a half ball, rings of latitude from the bar's edge to the tip
        for (int j = 0; j < RINGS; j++) {
            float b0 = 1.5707963f * j / RINGS, b1 = 1.5707963f * (j + 1) / RINGS;
            float q0 = cosf(b0), q1 = cosf(b1), h0 = sinf(b0), h1 = sinf(b1);
            float p00[3] = {rx * q0 * c0, ry * q0 * s0, z0 - rd * h0}, p01[3] = {rx * q0 * c1, ry * q0 * s1, z0 - rd * h0};
            float p10[3] = {rx * q1 * c0, ry * q1 * s0, z0 - rd * h1}, p11[3] = {rx * q1 * c1, ry * q1 * s1, z0 - rd * h1};
            float n00[3] = {q0 * c0, q0 * s0, -h0}, n01[3] = {q0 * c1, q0 * s1, -h0}, n10[3] = {q1 * c0, q1 * s0, -h1},
                  n11[3] = {q1 * c1, q1 * s1, -h1};
            put(p00[0], p00[1], p00[2], n00[0], n00[1], n00[2]), put(p10[0], p10[1], p10[2], n10[0], n10[1], n10[2]),
                put(p11[0], p11[1], p11[2], n11[0], n11[1], n11[2]);
            put(p00[0], p00[1], p00[2], n00[0], n00[1], n00[2]), put(p11[0], p11[1], p11[2], n11[0], n11[1], n11[2]),
                put(p01[0], p01[1], p01[2], n01[0], n01[1], n01[2]);
        }
    }
}

Mat4 T(float x, float y, float z) { return mat_translate(x, y, z); }
Mat4 M(const Mat4 &a, const Mat4 &b) { return mat_mul(a, b); }

// ---------------------------------------------------------------- smooth hand
struct Vec {
    float x, y, z;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec norm(Vec a) {
    float l = sqrtf(dot(a, a));
    return l > 1e-9f ? a * (1 / l) : Vec{0, 1, 0};
}
// rotate v about the unit axis k by angle a (Rodrigues)
Vec rot(Vec v, Vec k, float a) {
    float c = cosf(a), s = sinf(a);
    return v * c + cross(k, v) * s + k * (dot(k, v) * (1 - c));
}

struct Col {
    float r, g, b, skin;  // skin: how much light scatters through it (0 cloth, 1 skin)
};
const Col SKIN = {0.86f, 0.62f, 0.50f, 1}, SKIN_PALM = {0.90f, 0.66f, 0.56f, 1}, NAIL = {0.93f, 0.76f, 0.70f, 0.4f},
          SLEEVE = {0.24f, 0.17f, 0.50f, 0}, SLEEVE_IN = {0.17f, 0.12f, 0.36f, 0}, CUFF = {0.80f, 0.63f, 0.25f, 0};

// Mesh builder in the hand's own frame (metres): X towards the thumb along the knuckles, Y along the fingers,
// Z out of the palm. 'xf' places it in LOCAL space (it may mirror: the left hand).
struct HandMesh {
    std::vector<V> &out;
    Mat4 xf;
    void vert(Vec p, Vec n, const Col &c) {
        V v;
        v.p[0] = xf.m[0][0] * p.x + xf.m[0][1] * p.y + xf.m[0][2] * p.z + xf.m[0][3];
        v.p[1] = xf.m[1][0] * p.x + xf.m[1][1] * p.y + xf.m[1][2] * p.z + xf.m[1][3];
        v.p[2] = xf.m[2][0] * p.x + xf.m[2][1] * p.y + xf.m[2][2] * p.z + xf.m[2][3];
        v.n[0] = xf.m[0][0] * n.x + xf.m[0][1] * n.y + xf.m[0][2] * n.z;
        v.n[1] = xf.m[1][0] * n.x + xf.m[1][1] * n.y + xf.m[1][2] * n.z;
        v.n[2] = xf.m[2][0] * n.x + xf.m[2][1] * n.y + xf.m[2][2] * n.z;
        v.c[0] = (uint8_t)(c.r * 255); v.c[1] = (uint8_t)(c.g * 255); v.c[2] = (uint8_t)(c.b * 255);
        v.c[3] = (uint8_t)(c.skin * 255);
        out.push_back(v);
    }
    // a grid of points (rows x cols, cols wrapping around) as triangles
    void grid(const std::vector<Vec> &p, const std::vector<Vec> &n, int rows, int cols, const Col &c) {
        for (int r = 0; r + 1 < rows; r++)
            for (int k = 0; k < cols; k++) {
                int k1 = (k + 1) % cols;
                int a = r * cols + k, b = r * cols + k1, d = (r + 1) * cols + k, e = (r + 1) * cols + k1;
                vert(p[a], n[a], c); vert(p[d], n[d], c); vert(p[b], n[b], c);
                vert(p[b], n[b], c); vert(p[d], n[d], c); vert(p[e], n[e], c);
            }
    }
    // tapered capsule from a (radius ra) to b (radius rb); 'up' fixes the seam; flat < 1 squashes it along 'up'
    void capsule(Vec a, Vec b, float ra, float rb, const Col &c, Vec up = {0, 0, 1}, float flat = 1.0f) {
        const int S = 12, CAP = 4;
        Vec ax = norm(b - a), u = norm(cross(ax, cross(up, ax))), w = cross(ax, u);
        std::vector<Vec> P, N;
        int rows = 0;
        auto ring = [&](Vec ctr, float r, float axial_n) {  // axial_n: normal tilt along the axis (-1..1)
            for (int k = 0; k < S; k++) {
                float t = 6.2831853f * k / S, cu = cosf(t), sw = sinf(t);
                Vec radial = u * (cu * flat) + w * sw;
                float rad = sqrtf(std::max(0.0f, 1 - axial_n * axial_n));
                P.push_back(ctr + radial * (r * rad));
                N.push_back(norm(u * (cu / std::max(0.3f, flat)) * rad + w * (sw * rad) + ax * axial_n));
            }
            rows++;
        };
        for (int i = CAP; i >= 1; i--) {  // cap at a
            float t = 1.5707963f * i / CAP;
            ring(a - ax * (ra * sinf(t)), ra, -sinf(t));
        }
        for (int i = 0; i <= 3; i++) {    // body
            float f = i / 3.0f;
            ring(a + (b - a) * f, ra + (rb - ra) * f, 0);
        }
        for (int i = 1; i <= CAP; i++) {  // cap at b
            float t = 1.5707963f * i / CAP;
            ring(b + ax * (rb * sinf(t)), rb, sinf(t));
        }
        grid(P, N, rows, S, c);
    }
    // rounded box (superellipsoid) centred at ctr with half sizes h, exponent e (0.1 = boxy, 1 = ellipsoid)
    void blob(Vec ctr, Vec h, float e, const Col &c) {
        const int R = 12, S = 20;
        auto sp = [](float v, float p) { return (v < 0 ? -1.0f : 1.0f) * powf(fabsf(v), p); };
        std::vector<Vec> P, N;
        for (int i = 0; i <= R; i++) {
            float lat = -1.5707963f + 3.1415927f * i / R;
            for (int k = 0; k < S; k++) {
                float lon = 6.2831853f * k / S;
                float cl = cosf(lat), sl = sinf(lat), co = cosf(lon), so = sinf(lon);
                P.push_back(ctr + Vec{h.x * sp(cl, e) * sp(co, e), h.y * sp(cl, e) * sp(so, e), h.z * sp(sl, e)});
                N.push_back(norm(Vec{sp(cl, 2 - e) * sp(co, 2 - e) / h.x, sp(cl, 2 - e) * sp(so, 2 - e) / h.y,
                                     sp(sl, 2 - e) / h.z}));
            }
        }
        grid(P, N, R + 1, S, c);
    }
};

// One finger: three phalanges from the knuckle 'base', straight along 'dir', each joint flexing by flex[i] towards
// the palm (about 'hinge'). A nail sits on the back of the last one.
void finger(HandMesh &m, Vec base, Vec dir, Vec hinge, const float len[3], float r, const float flex[3]) {
    Vec p = base, d = norm(dir), back = norm(cross(d, hinge));  // back of the finger (away from the palm)
    for (int i = 0; i < 3; i++) {
        d = norm(rot(d, hinge, flex[i]));
        back = norm(cross(d, hinge));
        float r0 = r * (1.0f - 0.1f * i), r1 = r * (0.92f - 0.1f * i);
        Vec q = p + d * len[i];
        m.capsule(p, q, r0, r1, SKIN, back, 0.88f);
        if (i == 2) m.capsule(p + d * (len[i] * 0.45f) + back * (r1 * 0.75f), q + back * (r1 * 0.55f) - d * (r1 * 0.2f),
                              r1 * 0.55f, r1 * 0.5f, NAIL, back, 0.35f);
        p = q;
    }
}

// The hand gripping the controller. OpenXR grip space: -Z along the handle from the little finger to the thumb,
// +X to the right for both hands (into the right palm, out of the left one), +Y = up. So in grip space the right
// hand lies on the +X side of the handle with its palm facing -X; the fingers run from the knuckles round the
// handle; the wrist is towards +Y. side = +1 right, -1 left (mirror image).
void build_hand(std::vector<V> &out, const HandState &h, float side) {
    // hand frame -> grip: X_h = -Z_g (towards the thumb), Y_h = -Y_g (along the fingers), Z_h = -X_g (out of the palm,
    // towards the handle); wrist (origin) placed so the handle runs through the curled fingers
    Mat4 f = mat_identity();
    f.m[0][0] = 0;  f.m[0][1] = 0;  f.m[0][2] = -side;
    f.m[1][0] = 0;  f.m[1][1] = -1; f.m[1][2] = 0;
    f.m[2][0] = -1; f.m[2][1] = 0;  f.m[2][2] = 0;
    f.m[0][3] = side * 0.036f; f.m[1][3] = 0.085f; f.m[2][3] = 0.004f;
    HandMesh m{out, mat_mul(h.grip, f)};
    const Vec X = {1, 0, 0}, Y = {0, 1, 0};

    // palm, slightly thicker at the heel, and the heel of the thumb
    m.blob({-0.002f, 0.048f, 0.0f}, {0.041f, 0.047f, 0.0135f}, 0.32f, SKIN_PALM);
    m.blob({0.022f, 0.026f, 0.007f}, {0.017f, 0.024f, 0.012f}, 0.6f, SKIN_PALM);
    // wrist and forearm in the sleeve
    m.capsule({0, 0.012f, 0}, {0, -0.05f, 0}, 0.024f, 0.026f, SKIN, {0, 0, 1}, 0.62f);
    m.capsule({0, -0.02f, 0}, {0, -0.16f, 0}, 0.034f, 0.042f, SLEEVE, {0, 0, 1}, 0.8f);
    m.capsule({0, -0.022f, 0}, {0, -0.03f, 0}, 0.037f, 0.037f, CUFF, {0, 0, 1}, 0.8f);
    m.capsule({0, -0.012f, 0}, {0, -0.025f, 0}, 0.031f, 0.033f, SLEEVE_IN, {0, 0, 1}, 0.8f);

    // fingers: index on the trigger (straight when lifted: pointing), the others round the handle with the grip
    struct F { float x, y, r, len[3]; };
    const F fs[4] = {{0.027f, 0.093f, 0.0094f, {0.042f, 0.025f, 0.020f}},
                     {0.008f, 0.097f, 0.0098f, {0.046f, 0.029f, 0.021f}},
                     {-0.011f, 0.094f, 0.0092f, {0.043f, 0.027f, 0.020f}},
                     {-0.028f, 0.086f, 0.0080f, {0.034f, 0.020f, 0.018f}}};
    for (int i = 0; i < 4; i++) {
        float c = i == 0 ? h.trigger : h.squeeze;
        float rest = i == 0 ? 0.1f : 0.35f;  // relaxed hand: slightly bent
        float flex[3] = {rest + c * 1.25f, rest * 1.2f + c * 1.45f, rest * 0.8f + c * 0.95f};
        Vec dir = norm(Vec{(fs[i].x) * 0.6f, 1, 0});  // fingers fan out a little
        m.blob({fs[i].x, fs[i].y - 0.004f, -0.002f}, {fs[i].r * 1.05f, fs[i].r * 1.1f, fs[i].r * 0.95f}, 0.9f, SKIN);
        finger(m, {fs[i].x, fs[i].y, -0.001f}, dir, X, fs[i].len, fs[i].r, flex);
    }
    // thumb: from the heel of the hand along the top of the handle, bending in with the grip
    {
        float c = 0.3f + 0.4f * h.squeeze;
        Vec base = {0.03f, 0.03f, 0.008f};
        Vec dir = norm(Vec{0.75f, 0.55f, 0.38f});
        Vec hinge = norm(cross(dir, Vec{0.2f, -0.3f, 1}));
        float len[3] = {0.03f, 0.026f, 0.022f}, flex[3] = {0.15f, 0.2f + c * 0.4f, 0.25f + c * 0.5f};
        finger(m, base, dir, hinge, len, 0.0118f, flex);
    }
    (void)Y;
}

// ---------------------------------------------------------------- pistol
// Built in a frame with the aim pose's orientation at the grip's position (the fist): the grip runs down from there,
// tilted back, the slide sits on top of the fist. Gunmetal, a little lighter slide; kick = recoil (up and back).
const PistolModel *pistol_model = nullptr;
static bool hold_origin = false;  // the model held at its origin, not at fist_at (the Big Joe 5 by its pistol grip: 6 Dec)
Mat4 pistol_frame(const HandState &h) {
    Mat4 f = h.aim;
    for (int r = 0; r < 3; r++) f.m[r][3] = h.grip.m[r][3];
    float k = std::max(0.0f, std::min(1.0f, h.kick));
    // recoil pivots about the top of the grip: muzzle up, the gun pushed back
    Mat4 g = M(f, M(T(0, 0.05f, 0.02f * k), M(mat_rot_x(0.22f * k), T(0, -0.05f, 0))));
    // a reload: turned about the fist (the grip stays in the hand), the muzzle 35 degrees down and the gun rolled 45
    // degrees onto its side (as one tilts a gun to load it) - seen at once that it does not fire now
    float r = std::max(0.0f, std::min(1.0f, h.reload));
    if (r > 0) g = M(g, M(mat_rot_x(-0.61f * r), mat_rot_z(0.79f * r)));
    // a pistol reloaded by the other hand: the muzzle 12 degrees up, the top rolled 20 degrees away from the other hand
    // (the grip's bottom turned to it)
    float q = std::max(-1.0f, std::min(1.0f, h.mag_reload)), qa = fabsf(q);
    if (qa > 0) g = M(g, M(T(0, -0.02f, 0), M(mat_rot_x(0.21f * qa), M(mat_rot_z(-0.35f * q), T(0, 0.02f, 0)))));
    // held elsewhere than at its origin (the Big Joe 5 by its fore grip): that point in the fist
    if (pistol_model && !hold_origin) g = M(g, T(-pistol_model->fist_at[0], -pistol_model->fist_at[1], -pistol_model->fist_at[2]));
    return g;
}

void build_pistol(std::vector<V> &out, const HandState &h) {
    Mat4 f = pistol_frame(h);
    const uint32_t metal = 0x2b2d31, slide = 0x3c3f45, dark = 0x18191b;
    box(out, M(f, M(T(0, 0.004f, 0.008f), mat_rot_x(0.28f))), 0.029f, 0.115f, 0.046f, metal);   // grip
    box(out, M(f, T(0, 0.066f, -0.052f)), 0.030f, 0.033f, 0.195f, slide);                        // slide
    box(out, M(f, T(0, 0.044f, -0.062f)), 0.026f, 0.016f, 0.13f, metal);                         // frame / dust cover
    box(out, M(f, T(0, 0.066f, -0.1505f)), 0.012f, 0.012f, 0.002f, dark);                        // muzzle bore
    box(out, M(f, T(0, 0.0215f, -0.083f)), 0.008f, 0.004f, 0.05f, metal);                        // trigger guard (bottom)
    box(out, M(f, T(0, 0.031f, -0.107f)), 0.008f, 0.024f, 0.004f, metal);                        // trigger guard (front)
    box(out, M(f, M(T(0, 0.028f, -0.072f), mat_rot_x(-0.3f * h.trigger))), 0.006f, 0.02f, 0.006f, dark);  // trigger
    box(out, M(f, T(0, 0.086f, -0.145f)), 0.004f, 0.007f, 0.006f, dark);                         // front sight
    box(out, M(f, T(0, 0.086f, 0.038f)), 0.022f, 0.007f, 0.006f, dark);                          // rear sight
}

void build_ray(std::vector<V> &out, const Mat4 &aim, float len = 4.0f, bool dot = false) {
    // a thin glowing beam along the aim -Z, fading out along its length (drawn additively), a dot where it ends
    const int steps = 8;
    len = std::max(0.1f, std::min(60.0f, len));
    for (int i = 0; i < steps; i++) {
        float z0 = 0.02f + len * i / steps, l = len / steps;
        uint8_t a = (uint8_t)(110 * (1.0f - 0.8f * (float)i / steps));
        box(out, M(aim, T(0, 0, -(z0 + l * 0.5f))), 0.0025f, 0.0025f, l, 0xff4030, a);
    }
    if (dot) {
        float r = 0.012f + 0.004f * len;  // stays visible far away
        box(out, M(aim, T(0, 0, -len)), r, r, r, 0xff3020, 255);
    }
}

void draw_vertices(const std::vector<V> &v, const Mat4 &vp, bool srgb, bool additive) {
    if (v.empty()) return;
    UINT bytes = (UINT)(v.size() * sizeof(V));
    if (bytes > vbuf_cap) {
        if (vbuf) vbuf->Release();
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = vbuf_cap = std::max<UINT>(bytes, 64 * 1024);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, nullptr, &vbuf);
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx->Map(vbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
    memcpy(ms.pData, v.data(), bytes);
    ctx->Unmap(vbuf, 0);
    CB cb = {vp, srgb ? 1u : 0u, additive ? 1u : 0u, {0, 0}};
    ctx->UpdateSubresource(cbuf, 0, nullptr, &cb, 0, 0);
    // the weapons' textures (for the boxes that take one)
    if (atlas_rgba && !atlas_srv) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = atlas_px * atlas_n, td.Height = atlas_px, td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {atlas_rgba, (UINT)td.Width * 4, 0};
        ID3D11Texture2D *t = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &t))) dev->CreateShaderResourceView(t, nullptr, &atlas_srv), t->Release();
    }
    if (dcbuf) {
        DCB d = {};
        d.on = atlas_srv ? 1u : 0u, d.px = (uint32_t)atlas_px;
        for (int k = 0; k < 8; k++) d.tile_m[k][0] = std::max(1e-3f, atlas_m[k][0]), d.tile_m[k][1] = std::max(1e-3f, atlas_m[k][1]);
        ctx->UpdateSubresource(dcbuf, 0, nullptr, &d, 0, 0);
        ctx->PSSetConstantBuffers(1, 1, &dcbuf);
        if (atlas_srv) ctx->PSSetShaderResources(1, 1, &atlas_srv);
    }
    UINT stride = sizeof(V), off = 0;
    ctx->IASetVertexBuffers(0, 1, &vbuf, &stride, &off);
    ctx->IASetInputLayout(layout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &cbuf);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &cbuf);
    ctx->RSSetState(raster);
    ctx->OMSetBlendState(additive ? bs_add : bs_opaque, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(additive ? ds_test : ds_write, 0);
    ctx->Draw((UINT)v.size(), 0);
    ctx->OMSetBlendState(bs_opaque, nullptr, 0xffffffff);
}

// ---------------------------------------------------------------- textured pistol (a game's own model)
struct TV {
    float p[3], n[3], uv[2], lp[3], ln[3];  // (lp, ln: the model's own position and normal, for the texture detail)
};

const char *tsrc = R"(
cbuffer C : register(b0) { row_major float4x4 vp; uint srgb; uint additive; uint2 pad; };
cbuffer D : register(b1) { int4 slot_tile[4]; float4 tile_m[8]; uint det_on; uint det_px; uint2 dpad; };
Texture2D tex : register(t0);
Texture2D det : register(t1);
SamplerState smp : register(s0);
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float3 lp : TEXCOORD1; float3 ln : TEXCOORD2; };
struct VO { float4 p : SV_Position; float3 n : NORMAL; float2 uv : TEXCOORD0; float3 lp : TEXCOORD1;
            nointerpolation float3 ln : TEXCOORD2; };
VO vs_main(VI i) { VO o; o.p = mul(vp, float4(i.p, 1)); o.n = i.n; o.uv = i.uv; o.lp = i.lp; o.ln = i.ln; return o; }
float4 ps_main(VO i) : SV_Target {
    float4 t = tex.Sample(smp, i.uv);
    if (t.a < 0.5) discard;
    if (det_on) {
        int slot = clamp((int)(i.uv.x * 16), 0, 15);
        int tile = slot_tile[slot / 4][slot % 4];
        if (tile >= 0) {
            float3 a = abs(i.ln);
            float2 q = a.x >= a.y && a.x >= a.z ? i.lp.zy : (a.y >= a.z ? i.lp.zx : i.lp.xy);
            float2 f = frac(q / tile_m[tile].xy);
            int n = (int)det_px;
            int2 px = min((int2)(f * n), n - 1) + int2(tile * n, 0);
            t.rgb *= det.Load(int3(px, 0)).rgb * (255.0 / 128.0);
        }
    }
    float3 n = normalize(i.n);
    float3 sun = normalize(float3(0.35, 0.85, 0.4));
    float3 c;
    float wrap = saturate((dot(n, sun) + 0.35) / 1.35);
    float sky = 0.5 + 0.5 * n.y;
    float3 light = (float3(0.85, 0.88, 1.0) * wrap * 0.75 + lerp(float3(0.22, 0.2, 0.2), float3(0.30, 0.33, 0.42), sky)) * 1.1;
    c = t.rgb * light;
    if (srgb) c = pow(saturate(c), 2.2);
    return float4(c, 1);
}
)";
ID3D11VertexShader *tvs;
ID3D11PixelShader *tps;
ID3D11InputLayout *tlayout;
ID3D11Buffer *tvbuf;
UINT tvbuf_cap = 0;
ID3D11SamplerState *tsamp;

bool init_textured() {
    ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(tsrc, strlen(tsrc), "pistol", nullptr, nullptr, "vs_main", "vs_5_0", 0, 0, &vsb, &err)) ||
        FAILED(D3DCompile(tsrc, strlen(tsrc), "pistol", nullptr, nullptr, "ps_main", "ps_5_0", 0, 0, &psb, &err))) {
        if (err) psx::logf("pistol shader: %s", (const char *)err->GetBufferPointer());
        return false;
    }
    dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &tvs);
    dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &tps);
    D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 44, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    dev->CreateInputLayout(el, 5, vsb->GetBufferPointer(), vsb->GetBufferSize(), &tlayout);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = sizeof(DCB), cd.Usage = D3D11_USAGE_DEFAULT, cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&cd, nullptr, &dcbuf);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;  // PS1 texels, as the game shows them
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev->CreateSamplerState(&sd, &tsamp);
    return true;
}

// (each model's textures, made once: the held one and those drawn elsewhere - the belt's - side by side; 5 Dec: one
// slot first, remade whenever the model changed)
struct ModelTex { const PistolModel *m = nullptr; int rev = 0; ID3D11ShaderResourceView *srv = nullptr, *det = nullptr; };
ModelTex model_tex[8];
int model_tex_next = 0;
static ModelTex *textures_of(const PistolModel *m) {
    for (auto &t : model_tex)
        if (t.m == m && t.rev == m->tex_rev) return &t;
    for (auto &t : model_tex)  // (a texture rewritten - the papers' - made again in its own slot)
        if (t.m == m) {
            if (t.srv) t.srv->Release();
            if (t.det) t.det->Release();
            t = ModelTex{};
        }
    ModelTex *t = nullptr;
    for (auto &x : model_tex)
        if (!x.m) { t = &x; break; }
    if (!t) {
        t = &model_tex[model_tex_next++ % 8];
        if (t->srv) t->srv->Release();
        if (t->det) t->det->Release();
        *t = ModelTex{};
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = m->tw, td.Height = m->th, td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {m->rgba, (UINT)m->tw * 4, 0};
    ID3D11Texture2D *tx = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &tx))) dev->CreateShaderResourceView(tx, nullptr, &t->srv), tx->Release();
    if (m->detail && m->detail_n > 0) {
        td.Width = m->detail_px * m->detail_n, td.Height = m->detail_px;
        D3D11_SUBRESOURCE_DATA dd = {m->detail, (UINT)td.Width * 4, 0};
        ID3D11Texture2D *dt = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, &dd, &dt))) dev->CreateShaderResourceView(dt, nullptr, &t->det), dt->Release();
    }
    t->m = m, t->rev = m->tex_rev;
    return t;
}
static void draw_textured_model(const PistolModel *m, const Mat4 &f, const Mat4 &vp, bool srgb);
void draw_textured_pistol(const HandState &h, const Mat4 &vp, bool srgb) {
    if (pistol_model) draw_textured_model(pistol_model, pistol_frame(h), vp, srgb);
}
static void draw_textured_model(const PistolModel *m, const Mat4 &f, const Mat4 &vp, bool srgb) {
    if (!m || !tvs || !m->rgba || !m->mesh) return;
    ModelTex *tc = textures_of(m);
    ID3D11ShaderResourceView *pistol_srv = tc->srv, *detail_srv = tc->det;
    if (!pistol_srv) return;
    std::vector<TV> v((size_t)m->nverts);
    for (int i = 0; i < m->nverts; i++) {
        const float *s = m->mesh + i * 8;
        for (int r = 0; r < 3; r++) {
            v[i].p[r] = f.m[r][0] * s[0] + f.m[r][1] * s[1] + f.m[r][2] * s[2] + f.m[r][3];
            v[i].n[r] = f.m[r][0] * s[3] + f.m[r][1] * s[4] + f.m[r][2] * s[5];
        }
        v[i].uv[0] = s[6], v[i].uv[1] = s[7];
        for (int r = 0; r < 3; r++) v[i].lp[r] = s[r], v[i].ln[r] = s[3 + r];
    }
    UINT bytes = (UINT)(v.size() * sizeof(TV));
    if (bytes > tvbuf_cap) {
        if (tvbuf) tvbuf->Release();
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = tvbuf_cap = std::max<UINT>(bytes, 32 * 1024);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        dev->CreateBuffer(&bd, nullptr, &tvbuf);
    }
    D3D11_MAPPED_SUBRESOURCE ms;
    if (FAILED(ctx->Map(tvbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
    memcpy(ms.pData, v.data(), bytes);
    ctx->Unmap(tvbuf, 0);
    CB cb = {vp, srgb ? 1u : 0u, 0u, {0, 0}};
    ctx->UpdateSubresource(cbuf, 0, nullptr, &cb, 0, 0);
    UINT stride = sizeof(TV), off = 0;
    ctx->IASetVertexBuffers(0, 1, &tvbuf, &stride, &off);
    ctx->IASetInputLayout(tlayout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(tvs, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &cbuf);
    ctx->PSSetShader(tps, nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, &cbuf);
    ctx->PSSetShaderResources(0, 1, &pistol_srv);
    DCB d = {};
    d.on = detail_srv ? 1u : 0u, d.px = (uint32_t)m->detail_px;
    for (int k = 0; k < 16; k++) d.slot_tile[k] = m->slot_tile[k];
    for (int k = 0; k < 8; k++) d.tile_m[k][0] = std::max(1e-3f, m->tile_m[k][0]), d.tile_m[k][1] = std::max(1e-3f, m->tile_m[k][1]);
    ctx->UpdateSubresource(dcbuf, 0, nullptr, &d, 0, 0);
    ctx->PSSetConstantBuffers(1, 1, &dcbuf);
    if (detail_srv) ctx->PSSetShaderResources(1, 1, &detail_srv);
    ctx->PSSetSamplers(0, 1, &tsamp);
    ctx->RSSetState(raster);
    ctx->OMSetBlendState(bs_opaque, nullptr, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_write, 0);
    ctx->Draw((UINT)v.size(), 0);
    ID3D11ShaderResourceView *none[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, none);
}

}  // namespace

void set_pistol_model(const PistolModel *m) { pistol_model = m; }
void set_hold_at_origin(bool b) { hold_origin = b; }
void draw_model(const Mat4 &view_proj, const PistolModel *m, const Mat4 &pose, bool srgb) {
    draw_textured_model(m, pose, view_proj, srgb);  // (init_textured: made by init)
}
void set_detail_atlas(const unsigned char *rgba, int n, int px, const float (*tile_m)[2]) {
    if (rgba == atlas_rgba) return;
    atlas_rgba = rgba, atlas_n = std::min(n, 8), atlas_px = px;
    for (int k = 0; k < atlas_n; k++) atlas_m[k][0] = tile_m[k][0], atlas_m[k][1] = tile_m[k][1];
    if (atlas_srv) atlas_srv->Release(), atlas_srv = nullptr;
}
const PistolModel *held_model() { return pistol_model; }

// A small lit ball (development: the simulated grenade throw), LOCAL position, radius in metres, colour 0xRRGGBB
void draw_ball(const Mat4 &view_proj, const float pos[3], float radius, unsigned rgb, bool srgb) {
    static std::vector<V> v;
    v.clear();
    const int NA = 12, NB = 8;
    uint8_t c[4] = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 0};
    auto pt = [&](int a, int b) {
        float th = 3.1415927f * b / NB, ph = 6.2831853f * a / NA;
        V q;
        q.n[0] = sinf(th) * cosf(ph), q.n[1] = cosf(th), q.n[2] = sinf(th) * sinf(ph);
        for (int i = 0; i < 3; i++) q.p[i] = pos[i] + q.n[i] * radius;
        memcpy(q.c, c, 4);
        return q;
    };
    for (int b = 0; b < NB; b++)
        for (int a = 0; a < NA; a++) {
            V p00 = pt(a, b), p10 = pt(a + 1, b), p01 = pt(a, b + 1), p11 = pt(a + 1, b + 1);
            v.push_back(p00), v.push_back(p10), v.push_back(p11);
            v.push_back(p00), v.push_back(p11), v.push_back(p01);
        }
    draw_vertices(v, view_proj, srgb, false);
}
// A small flame (5 Dec: the bottle bomb's rag burning): nested glowing ellipsoids drawn additively (no depth write),
// stacked from the base upwards (world up, whatever the hand's tilt), each layer narrower; the stack sways and its
// height flickers with t (seconds), a small tongue now and then breaking off at the top. Brightest (yellow-white) inside,
// orange-red outside: the layers add up.
void draw_flame(const Mat4 &view_proj, const float base[3], float t, float scale, bool srgb) {
    static std::vector<V> v;
    v.clear();
    auto blob = [&](const float c[3], float rx, float ry, unsigned rgb, float a) {
        const int NA = 10, NB = 7;
        uint8_t col[4] = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, (uint8_t)std::max(0.0f, std::min(255.0f, a * 255))};
        auto pt = [&](int ia, int ib) {
            float th = 3.1415927f * ib / NB, ph = 6.2831853f * ia / NA;
            V q;
            q.n[0] = sinf(th) * cosf(ph), q.n[1] = cosf(th), q.n[2] = sinf(th) * sinf(ph);
            q.p[0] = c[0] + q.n[0] * rx, q.p[1] = c[1] + q.n[1] * ry, q.p[2] = c[2] + q.n[2] * rx;
            memcpy(q.c, col, 4);
            return q;
        };
        for (int ib = 0; ib < NB; ib++)
            for (int ia = 0; ia < NA; ia++) {
                V p00 = pt(ia, ib), p10 = pt(ia + 1, ib), p01 = pt(ia, ib + 1), p11 = pt(ia + 1, ib + 1);
                v.push_back(p00), v.push_back(p10), v.push_back(p11);
                v.push_back(p00), v.push_back(p11), v.push_back(p01);
            }
    };
    // its height and sway: sums of unrelated waves (never quite repeating)
    float h = scale * 0.045f * (1 + 0.18f * sinf(11.3f * t) + 0.12f * sinf(17.9f * t + 1.1f) + 0.08f * sinf(29.7f * t + 2.3f));
    float sx = scale * 0.006f * (sinf(5.1f * t) + 0.6f * sinf(8.7f * t + 0.5f));
    float sz = scale * 0.006f * (sinf(4.3f * t + 2.0f) + 0.6f * sinf(9.9f * t + 1.4f));
    const int L = 6;
    for (int k = 0; k < L; k++) {
        float u = (k + 0.5f) / L, w = u * u;
        float c[3] = {base[0] + sx * w, base[1] + h * u * 0.85f, base[2] + sz * w};
        float r = scale * 0.0105f * (1.0f - 0.80f * u) * (1 + 0.10f * sinf(23.0f * t + 3 * k)), ry = h / L * 0.95f;
        blob(c, r * 1.35f, ry * 1.5f, 0xb02808, 0.35f);            // outer: red-orange
        blob(c, r, ry * 1.25f, 0xff6a10, 0.40f);                    // orange
        if (u < 0.7f) blob(c, r * 0.55f, ry, 0xffd060, 0.45f);      // core: yellow-white, low in the flame
    }
    // a tongue breaking off at the top (a short rise every ~0.4 s, fading)
    float ph = fmodf(t * 2.6f, 1.0f);
    if (ph < 0.5f) {
        float c[3] = {base[0] + sx * 1.3f, base[1] + h * (0.95f + 0.7f * ph), base[2] + sz * 1.3f};
        float r = scale * 0.0028f * (1 - ph * 1.6f);
        if (r > 0) blob(c, r, r * 1.8f, 0xff7018, 0.7f * (1 - 2 * ph));
    }
    draw_vertices(v, view_proj, srgb, true);
}

const PistolModel *g_preview_pistol = nullptr;  // development (--hands-preview with HANDS_WEAPON)

Mat4 pistol_muzzle(const HandState &h) {
    return pistol_model ? M(pistol_frame(h), T(pistol_model->muzzle_x, pistol_model->muzzle_y, pistol_model->muzzle_z))
                        : M(pistol_frame(h), T(0, 0.066f, -0.152f));
}

Mat4 gun_frame(const HandState &h) { return pistol_frame(h); }

void draw_boxes(const Mat4 &view_proj, const Box3 *bx, int n, bool srgb) {
    static std::vector<V> v;
    v.clear();
    // (alpha 0: no skin shading - with the default 255 the cases, magazines and knob had the hands' reddish glow)
    for (int i = 0; i < n; i++) {
        g_box_mat = atlas_rgba && bx[i].mat < atlas_n ? bx[i].mat : -1;
        if (bx[i].shape) rod_z(v, bx[i].pose, bx[i].sx, bx[i].sy, bx[i].sz, bx[i].rgb, bx[i].shape == 2);
        else box(v, bx[i].pose, bx[i].sx, bx[i].sy, bx[i].sz, bx[i].rgb, 0);
    }
    g_box_mat = -1;
    draw_vertices(v, view_proj, srgb, false);
}

static float smooth01(float x) { x = std::max(0.0f, std::min(1.0f, x)); return x * x * (3 - 2 * x); }
// a rigid pose between two (the position along the line, the axes blended and made orthonormal again)
static Mat4 pose_blend(const Mat4 &a, const Mat4 &b, float w) {
    Mat4 r = a;
    float z[3], y[3], x[3];
    for (int i = 0; i < 3; i++) {
        r.m[i][3] = a.m[i][3] + (b.m[i][3] - a.m[i][3]) * w;
        z[i] = a.m[i][2] + (b.m[i][2] - a.m[i][2]) * w;
        y[i] = a.m[i][1] + (b.m[i][1] - a.m[i][1]) * w;
    }
    float l = sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    if (l < 1e-6f) return w < 0.5f ? a : b;
    for (float &c : z) c /= l;
    float d = y[0] * z[0] + y[1] * z[1] + y[2] * z[2];
    for (int i = 0; i < 3; i++) y[i] -= z[i] * d;
    l = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    if (l < 1e-6f) return w < 0.5f ? a : b;
    for (float &c : y) c /= l;
    x[0] = y[1] * z[2] - y[2] * z[1], x[1] = y[2] * z[0] - y[0] * z[2], x[2] = y[0] * z[1] - y[1] * z[0];
    for (int i = 0; i < 3; i++) r.m[i][0] = x[i], r.m[i][1] = y[i], r.m[i][2] = z[i];
    return r;
}

// The other hand brings a new magazine under the grip and pushes it in, the old one having dropped out (t over the
// game's reload, ~1 s for the pistols): 0-0.40 the hand leaves its place and comes under the grip with the magazine,
// 0.42-0.65 pushes it up into the well, holds, 0.78-1 goes back. The hand holds the magazine's lower end in its fist,
// the fist's hole along the magazine (the grip's -Z towards the gun), its heel under the base.
Mat4 model_frame(const HandState &gun) { return pistol_frame(gun); }
Mat4 bolt_frame(const HandState &gun, float p, float up) {
    const PistolModel *pm = pistol_model;
    Mat4 G = pistol_frame(gun);
    if (!pm || !pm->bolt) return G;
    up = std::max(0.0f, std::min(1.0f, up));
    float a = pm->bolt_a0 + (pm->bolt_a1 - pm->bolt_a0) * up, c = cosf(a), s = sinf(a);
    Mat4 k = mat_identity();  // X out (radial), Y round the tube, Z along it
    k.m[0][0] = c, k.m[1][0] = s, k.m[0][1] = -s, k.m[1][1] = c;
    k.m[0][3] = pm->bolt_floor * c, k.m[1][3] = pm->bolt_axis_y + pm->bolt_floor * s, k.m[2][3] = pm->bolt_z + pm->bolt_travel * p;
    return M(G, k);
}
// The camera (the papers' item, 27/11): a folding rangefinder camera of the war years, its proportions measured on a
// reference model ("Zeiss Ikon 532/16 | WW2 Era Camera", GrostyBoi, CC-BY 4.0, Sketchfab; only measured, its units
// 0.48 mm): the body with round ends, its top plate with the rangefinder housing, the film knob and the release; the
// bed let down in front with its struts, the bellows, the lens standard, the shutter's rings and the lens, the
// rangefinder's arm and window; the flash (as the game's: a reflector on a battery tube) on its right end. Light, as the
// game's (the reference is dark). Built of boxes; round parts as 12-sided rings of bars.
void camera_look(std::vector<Box3> &out, const Mat4 &hand, float flash) {
    const unsigned BODY = 0xa8acb2, TOP = 0xcdd0d5, CHROME = 0xd8dbe0, DARK = 0x55595f, BELLOWS = 0x787c82,
                   BELLOWS2 = 0x868a90, GLASS = 0x26344c, RING = 0x9a9ea5, STRAP = 0x6a5038;
    // the reference's coordinates (x left of the camera, y up, z forward; units 0.48 mm) to the hand's: the body's
    // left end in the hand, at mid height; X right, -Z forward
    const size_t first = out.size();
    const float K = 0.00048f, XC = 11.3f, YC = 110.0f, ZC = -110.0f, OX = 0.097f;
    auto G = [&](float x, float y, float z, float o[3]) { o[0] = OX - (x - XC) * K, o[1] = (y - YC) * K, o[2] = -(z - ZC) * K; };
    auto boxg = [&](float x0, float x1, float y0, float y1, float z0, float z1, unsigned rgb) {
        float a[3], b[3];
        G(x0, y0, z0, a), G(x1, y1, z1, b);
        out.push_back({M(hand, mat_translate((a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f)), fabsf(b[0] - a[0]),
                       fabsf(b[1] - a[1]), fabsf(b[2] - a[2]), rgb});
    };
    // a round part along the frame f's X, from x0 to x1 (m), radius r: six bars turned by 30 degrees (12 sides)
    auto cyl = [&](const Mat4 &f, float x0, float x1, float r, unsigned rgb) {
        Mat4 m = M(f, mat_translate((x0 + x1) * 0.5f, 0, 0));
        for (int i = 0; i < 6; i++) out.push_back({M(m, mat_rot_x(0.5235988f * i)), x1 - x0, 2 * r, 0.536f * r, rgb});
    };
    auto at = [&](float x, float y, float z) {
        float o[3];
        G(x, y, z, o);
        return M(hand, mat_translate(o[0], o[1], o[2]));
    };
    const Mat4 FWD = mat_rot_y(1.5707963f), UP = mat_rot_z(1.5707963f);  // (a part's X: forward / up)
    // the body: its middle and its round ends (half cylinders standing up), the top plate the same in chrome
    boxg(-113.5f, 136.5f, 0, 205, -161, -58, BODY);
    for (float ex : {-113.5f, 136.5f}) {
        cyl(M(at(ex, 0, -109.5f), UP), 0, 205 * K, 51.5f * K, BODY);
        cyl(M(at(ex, 205, -109.5f), UP), 0, 15.5f * K, 51.5f * K, TOP);
    }
    boxg(-113.5f, 136.5f, 205, 221, -161, -58, TOP);
    // the rangefinder and viewfinder housing on top, its two front windows; the film knob, the release, the shoe
    // (each sunk a little into the top plate, not standing on its face: 27/11, the top flickered)
    boxg(-56, 89, 219, 238, -95, -62, CHROME);
    boxg(-48, -28, 225, 235, -63, -59, GLASS);  // (windows clear of the housing's face: 27/11, a part flickered)
    boxg(62, 82, 225, 235, -63, -59, GLASS);
    cyl(M(at(-57, 219, -111), UP), 0, 15 * K, 27 * K, RING);
    cyl(M(at(-57, 234, -111), UP), 0, 3 * K, 22 * K, TOP);
    cyl(M(at(-94, 219, -79), UP), 0, 14 * K, 9 * K, CHROME);
    boxg(0, 45, 219, 226, -155, -100, TOP);
    // the back: the viewfinder's eyepiece and the red window; the strap lugs at the ends
    // (no plate behind the screen: it lies on the back - 28/11, it looked detached)
    cyl(M(at(107, 132, -158), mat_rot_y(-1.5707963f)), 0, 6 * K, 14 * K, 0x8a2a24);
    boxg(-168, -160, 168, 182, -88, -72, CHROME);
    boxg(183, 191, 168, 182, -88, -72, CHROME);
    boxg(184, 194, 40, 150, -126, -96, STRAP);  // (the strap where the hand holds it)
    // the bed let down in front, its rails, its struts up to the body
    boxg(-94, 109, -4, 11, -60, 161, BODY);
    boxg(-80, -70, 11, 15, -50, 150, CHROME);
    boxg(85, 95, 11, 15, -50, 150, CHROME);
    for (float sx : {-74.0f, 91.0f}) {  // (struts: from the bed's middle up to the body's front)
        float a[3], b[3];
        G(sx, 8, 60, a), G(sx, 80, -58, b);
        float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        Mat4 m = M(hand, M(mat_translate((a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f),
                           mat_rot_x(atan2f(d[1], -d[2]))));
        out.push_back({m, 0.004f, 0.004f, l, CHROME});
    }
    // the bellows: from the body's front to the standard, narrowing, folds of two shades
    const int NB = 9;
    for (int k = 0; k < NB; k++) {
        float t = (k + 0.5f) / NB, z0 = -58 + 95.0f * k / NB, z1 = -58 + 95.0f * (k + 1) / NB;
        float hw = (84 - 18 * t) + (k & 1 ? 3 : 0), hh = (84 - 22 * t) + (k & 1 ? 3 : 0), xc = 9, yc = 92;
        boxg(xc - hw, xc + hw, yc - hh, yc + hh, z0, z1, k & 1 ? BELLOWS2 : BELLOWS);
    }
    // the lens standard: its frame and board
    boxg(-76, -66, 23, 159, 36, 67, CHROME);
    boxg(83, 93, 23, 159, 36, 67, CHROME);
    boxg(-76, 93, 149, 159, 36, 67, CHROME);
    boxg(-76, 93, 23, 33, 36, 67, CHROME);
    boxg(-66, 83, 33, 149, 34, 40, BODY);
    // the shutter's rings, its barrel, the lens and its glass; the speed dial and the release lever
    Mat4 lens = M(at(9, 92, 36), M(mat_rot_y(-1.5707963f), mat_identity()));
    lens = M(at(9, 92, 0), FWD);  // (X forward from the reference's z 0)
    auto zl = [&](float z) { return z * K; };
    cyl(lens, zl(36), zl(41), 67 * K, DARK);
    cyl(lens, zl(41), zl(57), 67 * K, RING);
    cyl(lens, zl(57), zl(62), 66 * K, CHROME);
    cyl(lens, zl(62), zl(78), 45 * K, CHROME);
    cyl(lens, zl(78), zl(87), 53 * K, RING);
    cyl(lens, zl(85), zl(90), 40 * K, GLASS);
    cyl(M(at(50, 125, 64), FWD), 0, 5 * K, 18 * K, TOP);
    boxg(-12, -4, 155, 167, 48, 60, CHROME);
    // the rangefinder's arm up from the standard, its round window
    boxg(-48, -22, 150, 206, 60, 78, CHROME);
    cyl(M(at(-35, 186, 76), FWD), 0, 5 * K, 14 * K, GLASS);
    // the flash on the right end: its bracket, the battery tube standing up, the reflector bowl opening forward and
    // the bulb in it (lit: white)
    boxg(-200, -155, 60, 100, -122, -98, CHROME);
    Mat4 tube = M(at(-225, 80, -110), UP);
    cyl(tube, -0.070f, 0.070f, 0.017f, CHROME);
    cyl(tube, -0.078f, -0.070f, 0.015f, DARK);
    Mat4 bowl = M(at(-225, 80 + 0.115f / K, -110), FWD);
    const float rr[5] = {0.016f, 0.028f, 0.038f, 0.046f, 0.051f};
    for (int k = 0; k < 5; k++) cyl(bowl, 0.007f * k, 0.007f * (k + 1), rr[k], k == 4 ? CHROME : TOP);
    cyl(bowl, 0.008f, 0.026f, 0.010f, flash > 0 ? 0xffffff : 0xe6e9ef);
    cyl(M(at(-225, 80 + 0.070f / K, -110), UP), 0, 0.030f, 0.007f, CHROME);
    // the textures (5 Dec, as the weapons'): the body, the bed, the bellows and the strap leatherette (tile 6), the
    // chrome, the rings and the dark parts metal (1); the glass and the bulb plain
    for (size_t i = first; i < out.size(); i++) {
        unsigned c = out[i].rgb;
        out[i].mat = c == BODY || c == BELLOWS || c == BELLOWS2 || c == STRAP ? 6
                     : c == CHROME || c == TOP || c == RING || c == DARK ? 1 : -1;
    }
}
void camera_frames(const Mat4 &hand, Mat4 &lens, Mat4 &screen) {
    // (the same placing as camera_look: the reference's units 0.48 mm, its centre XC / YC / ZC, OX across)
    const float K = 0.00048f, XC = 11.3f, YC = 110.0f, ZC = -110.0f, OX = 0.097f;
    auto G = [&](float x, float y, float z, float o[3]) { o[0] = OX - (x - XC) * K, o[1] = (y - YC) * K, o[2] = -(z - ZC) * K; };
    float l[3], s[3];
    G(9, 92, 92, l);     // the lens's glass, its middle
    G(112, 196, -161.8f, s);  // the screen: the viewfinder's eyepiece, top left of the back, on the back itself (28/11)
    lens = M(hand, mat_translate(l[0], l[1], l[2]));
    // (4:3: the game's viewfinder as the TV shows it - its 512 x 240 pixels are not square, 28/11: it looked squashed)
    screen = M(hand, M(mat_translate(s[0], s[1], s[2]), mat_scale(0.015f, 0.015f * 0.75f, 1)));
}
void knob_look(std::vector<Box3> &out, const Mat4 &k) {
    // the cocking handle's knob, a spool (measured on the inset of sovrapposizione_sten_correzioni.png, 88 px long):
    // its stem in the slot (4 mm), then from the receiver out: a chamfer, the flared foot, the waist (two thirds of the
    // ends' width), the flared head, its chamfered top - 20 mm long, the ends 13 mm across. Each slice round (an
    // octagon: four bars across it, turned by 45 degrees)
    const float L = 0.020f, S = L / 88.0f, R0 = 0.004f;
    struct Sl { float p0, p1, r; unsigned rgb; };  // photo px from the receiver's side, radius px
    const Sl sl[] = {{0, 4, 8, 0x3a3f44}, {4, 12, 21, 0x40454a}, {12, 20, 23, 0x464b50}, {20, 28, 18.5f, 0x40454a},
                     {28, 36, 16, 0x3c4146}, {36, 48, 15, 0x3a3f44}, {48, 60, 16.5f, 0x3c4146}, {60, 68, 18, 0x40454a},
                     {68, 80, 23.5f, 0x4a4f54}, {80, 84, 12, 0x50555a}};
    auto oct = [&](float x0, float x1, float r, unsigned rgb) {
        Mat4 m = M(k, mat_translate((x0 + x1) * 0.5f, 0, 0));
        for (int i = 0; i < 4; i++) out.push_back({M(m, mat_rot_x(0.7853982f * i)), x1 - x0, 2 * r, 0.8284f * r, rgb});
    };
    oct(0, R0, 0.0030f, 0x3c403c);  // the stem down in the slot
    for (const Sl &q : sl) oct(R0 + q.p0 * S, R0 + q.p1 * S, q.r * S, q.rgb);
}
bool magwell_frame(const HandState &gun, Mat4 &well, float size[3]) {
    const PistolModel *pm = pistol_model;
    if (!pm || !pm->mag) return false;
    float Y[3] = {pm->mag_axis[0], pm->mag_axis[1], pm->mag_axis[2]};
    float l = sqrtf(Y[0] * Y[0] + Y[1] * Y[1] + Y[2] * Y[2]);
    for (float &c : Y) c /= l;
    float Z[3] = {0, 0, 1}, d = Z[0] * Y[0] + Z[1] * Y[1] + Z[2] * Y[2];
    for (int i = 0; i < 3; i++) Z[i] -= Y[i] * d;
    l = sqrtf(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);
    for (float &c : Z) c /= l;
    float X[3] = {Y[1] * Z[2] - Y[2] * Z[1], Y[2] * Z[0] - Y[0] * Z[2], Y[0] * Z[1] - Y[1] * Z[0]};
    Mat4 F = mat_identity();
    for (int i = 0; i < 3; i++) F.m[i][0] = X[i], F.m[i][1] = Y[i], F.m[i][2] = Z[i], F.m[i][3] = pm->mag_base[i];
    well = M(pistol_frame(gun), F);
    size[0] = pm->mag_width, size[1] = pm->mag_len, size[2] = pm->mag_depth;
    return true;
}
Mat4 mag_in_fist(const HandState &hand, float L) {
    // the grip's hole along the magazine (its -Z up to the magazine's top), the thumb (+Y) on its back; the fist 1.5 cm
    // above the magazine's bottom
    Mat4 Hm = mat_identity();  // the hand in the magazine's frame
    Hm.m[0][0] = 1, Hm.m[1][0] = 0, Hm.m[2][0] = 0;
    Hm.m[0][1] = 0, Hm.m[1][1] = 0, Hm.m[2][1] = 1;
    Hm.m[0][2] = 0, Hm.m[1][2] = -1, Hm.m[2][2] = 0;
    Hm.m[1][3] = -L * 0.5f + 0.015f;
    return M(hand.grip, mat_rigid_inverse(Hm));
}

// A magazine's look (m: its centre, +Y its top, +Z the gun's back), the P38's (photo 2044186_orig.jpg): the base plate;
// the witness holes on both sides (7, from the top down, nearer its back), brass where a round is behind them (the
// rounds below the top one); with rounds the top one in the lips (brass case, copper bullet towards the gun's front),
// empty the follower (light grey) in the lips
void mag_look(std::vector<Box3> &out, const Mat4 &m, float sx, float sy, float sz, int rounds, bool plain) {
    out.push_back({M(m, mat_translate(0, -sy * 0.5f + 0.002f, 0)), sx * 1.25f, 0.004f, sz * 1.12f, 0x1c1d1f, 0, 1});
    const int holes = 7;
    float step = (sy - 0.03f) / holes, hs = 0.0028f;
    for (int k = 0; k < (plain ? 0 : holes); k++) {
        bool brass = rounds >= k + 2;  // hole k (from the top) shows round k + 2
        float y = sy * 0.5f - 0.014f - k * step;
        for (int side = -1; side <= 1; side += 2)
            out.push_back({M(m, mat_translate(side * (sx * 0.5f + 0.0003f), y, sz * 0.18f)), 0.0007f, hs, hs,
                           brass ? 0xc9a24au : 0x0b0b0cu});
    }
    if (rounds > 0) {
        float r = sx * 0.72f, cl = sz * 0.62f, bl = sz * 0.34f;
        float y = sy * 0.5f + r * 0.35f, z0 = sz * 0.5f - 0.002f;
        out.push_back({M(m, mat_translate(0, y, z0 - cl * 0.5f)), r, r, cl, 0xc9a24a});
        out.push_back({M(m, mat_translate(0, y, z0 - cl - bl * 0.35f)), r * 0.92f, r * 0.92f, bl * 0.7f, 0xa8623a});
        out.push_back({M(m, mat_translate(0, y, z0 - cl - bl * 0.85f)), r * 0.6f, r * 0.6f, bl * 0.3f, 0xa8623a});
    } else {
        out.push_back({M(m, mat_translate(0, sy * 0.5f - 0.003f, 0)), sx * 0.8f, 0.004f, sz * 0.9f, 0x8a8c90});
    }
}
bool mag_reload_pose(const HandState &gun, const HandState &other, float t, MagReload &o) {
    const PistolModel *pm = pistol_model;
    if (!pm || !pm->mag) return false;
    Mat4 G = pistol_frame(gun);
    // the magazine's frame in the model: Y up the well, Z towards the model's back, X across
    float Y[3] = {pm->mag_axis[0], pm->mag_axis[1], pm->mag_axis[2]};
    float l = sqrtf(Y[0] * Y[0] + Y[1] * Y[1] + Y[2] * Y[2]);
    for (float &c : Y) c /= l;
    float Z[3] = {0, 0, 1}, d = Z[1] * Y[1] + Z[2] * Y[2] + Z[0] * Y[0];
    for (int i = 0; i < 3; i++) Z[i] -= Y[i] * d;
    l = sqrtf(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);
    for (float &c : Z) c /= l;
    float X[3] = {Y[1] * Z[2] - Y[2] * Z[1], Y[2] * Z[0] - Y[0] * Z[2], Y[0] * Z[1] - Y[1] * Z[0]};
    Mat4 F = mat_identity();
    for (int i = 0; i < 3; i++) F.m[i][0] = X[i], F.m[i][1] = Y[i], F.m[i][2] = Z[i], F.m[i][3] = pm->mag_base[i];
    Mat4 MF = M(G, F);  // LOCAL
    const float L = pm->mag_len, stick = 0.004f;  // the base plate a little out of the well
    o.size[0] = pm->mag_width, o.size[1] = L, o.size[2] = pm->mag_depth;
    // the new magazine: below the well, then pushed in
    float s = -0.11f + 0.11f * smooth01((t - 0.42f) / 0.23f);
    o.mag = M(MF, T(0, s + L * 0.5f - stick, 0));
    o.mag_shown = t < 0.70f;
    // the old one, sliding out at the start (vr_main lets it fall from there)
    o.old_mag = M(MF, T(0, L * 0.5f - stick - 0.03f * smooth01(t / 0.05f), 0));
    // the hand: the fist round the magazine's lower end; its hole along the magazine (-Z up the well), its thumb
    // (+Y) towards the gun's back
    Mat4 H = mat_identity();
    float hz[3] = {-Y[0], -Y[1], -Y[2]}, hy[3] = {Z[0], Z[1], Z[2]};
    float hx[3] = {hy[1] * hz[2] - hy[2] * hz[1], hy[2] * hz[0] - hy[0] * hz[2], hy[0] * hz[1] - hy[1] * hz[0]};
    for (int i = 0; i < 3; i++) H.m[i][0] = hx[i], H.m[i][1] = hy[i], H.m[i][2] = hz[i];
    // the fist's centre on the magazine: round its lower end (1.5 cm above the base) while it brings it, then, as it pushes
    // it in, sliding under the base to push with the heel of the hand (3.3 cm under it)
    auto hand_at = [&](float hold, float ss) {
        Mat4 h = H;
        h.m[1][3] = ss - stick - hold;
        return M(MF, h);
    };
    float hold = -0.015f + 0.048f * smooth01((t - 0.42f) / 0.23f);
    Mat4 target = hand_at(hold, s);
    float w = t < 0.40f ? smooth01((t - 0.05f) / 0.35f) : t < 0.78f ? 1.0f : 1.0f - smooth01((t - 0.78f) / 0.22f);
    o.blend = w;
    o.grip = pose_blend(other.grip, target, w);
    // until the push the magazine goes with the hand (from wherever the hand is): its place in the fist
    if (t < 0.42f) {
        Mat4 rel = M(mat_rigid_inverse(hand_at(-0.015f, s)), o.mag);
        o.mag = M(o.grip, rel);
    }
    return true;
}

bool init(ID3D11Device *d, ID3D11DeviceContext *c) {
    dev = d;
    ctx = c;
    ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(src, strlen(src), "hands", nullptr, nullptr, "vs_main", "vs_5_0", 0, 0, &vsb, &err)) ||
        FAILED(D3DCompile(src, strlen(src), "hands", nullptr, nullptr, "ps_main", "ps_5_0", 0, 0, &psb, &err))) {
        if (err) psx::logf("hands shader: %s", (const char *)err->GetBufferPointer());
        return false;
    }
    dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_SINT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    dev->CreateInputLayout(el, 5, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(CB);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&bd, nullptr, &cbuf);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &raster);
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    dev->CreateDepthStencilState(&dd, &ds_write);
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev->CreateDepthStencilState(&dd, &ds_test);
    D3D11_BLEND_DESC bld = {};
    bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bld, &bs_opaque);
    auto &rt = bld.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.DestBlend = D3D11_BLEND_ONE;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = rt.DestBlendAlpha = D3D11_BLEND_ONE;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    dev->CreateBlendState(&bld, &bs_add);
    init_textured();
    vrglove::init(d, c);  // realistic gloves when SteamVR's models are there
    return true;
}

// The hands are not drawn (25/11: only the weapon in the hand - the weapon model, the laser, the magazine and the cases;
// the hands' model and poses stay in the code: PSXVR_SHOW_HANDS=1 draws them again)
static bool show_hands() {
    static const bool on = getenv("PSXVR_SHOW_HANDS") != nullptr;
    return on;
}
void draw(const Mat4 &view_proj, const HandState hands[2], int ray_hand, bool srgb) {
    // the mesh is rebuilt only when the hands moved (draw runs once per eye)
    static std::vector<V> solid, glow;
    static HandState last[2];
    static int last_ray = -2;
    static const PistolModel *last_model = nullptr;
    if (last_ray != ray_hand || last_model != pistol_model || memcmp(last, hands, sizeof last) != 0) {
        last_model = pistol_model;
        solid.clear();
        glow.clear();
        for (int h = 0; h < 2; h++)
            if (show_hands() && hands[h].valid && !vrglove::ready()) build_hand(solid, hands[h], h == 0 ? -1.0f : 1.0f);
        for (int h = 0; h < 2; h++)
            if (hands[h].valid && hands[h].pistol && !hands[h].no_gun && !pistol_model) build_pistol(solid, hands[h]);
        for (int h = 0; h < 2; h++)  // ray_hand 0 / 1: that hand, 2: both; from the muzzle when it holds the pistol
            if ((ray_hand == h || ray_hand == 2) && hands[h].valid)
                build_ray(glow, hands[h].pistol ? pistol_muzzle(hands[h]) : hands[h].aim, hands[h].ray_len, hands[h].ray_dot);
        memcpy(last, hands, sizeof last);
        last_ray = ray_hand;
    }
    if (show_hands()) vrglove::draw(view_proj, hands, srgb);
    draw_vertices(solid, view_proj, srgb, false);
    for (int h = 0; h < 2; h++)
        if (pistol_model && hands[h].valid && hands[h].pistol && !hands[h].no_gun) draw_textured_pistol(hands[h], view_proj, srgb);
    draw_vertices(glow, view_proj, srgb, true);
}

}  // namespace vrhands

namespace vrhands {

// Development: render both hands, as if holding the controllers in front of the viewer, into a BMP.
bool preview_bmp(ID3D11Device *d, ID3D11DeviceContext *c, const char *path, float trigger, float squeeze) {
    if (!init(d, c)) return false;
    const int W = 640, H = 480;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *rt, *dt, *st;
    d->CreateTexture2D(&td, nullptr, &rt);
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d->CreateTexture2D(&td, nullptr, &st);
    td.Format = DXGI_FORMAT_D32_FLOAT; td.Usage = D3D11_USAGE_DEFAULT; td.CPUAccessFlags = 0;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    d->CreateTexture2D(&td, nullptr, &dt);
    ID3D11RenderTargetView *rtv; ID3D11DepthStencilView *dsv;
    d->CreateRenderTargetView(rt, nullptr, &rtv);
    d->CreateDepthStencilView(dt, nullptr, &dsv);
    float clear[4] = {0.5f, 0.6f, 0.8f, 1};
    c->ClearRenderTargetView(rtv, clear);
    c->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    c->OMSetRenderTargets(1, &rtv, dsv);
    D3D11_VIEWPORT vp = {0, 0, (float)W, (float)H, 0, 1};
    c->RSSetViewports(1, &vp);
    // controllers held at chest height, 35 cm ahead, handles tilted forward by 40 degrees
    HandState hs[2];
    for (int h = 0; h < 2; h++) {
        hs[h].valid = true;
        hs[h].grip = mat_mul(mat_translate(h ? 0.13f : -0.13f, -0.1f, -0.32f), mat_mul(mat_rot_y(h ? -0.25f : 0.25f), mat_rot_x(0.85f)));  // handle tilted up, as held
        if (const char *e = getenv("HANDS_TURN")) {  // look at them from another side, turned around their centre
            float t = (float)atof(e);
            hs[h].grip = mat_mul(mat_translate(0, -0.1f, -0.32f), mat_mul(mat_rot_y(t), mat_mul(mat_translate(0, 0.1f, 0.32f), hs[h].grip)));
        }
        if (const char *e = getenv("HANDS_TILT")) {  // and tipped forward round the same centre (positive: seen from above)
            float t = (float)atof(e);
            hs[h].grip = mat_mul(mat_translate(0, -0.1f, -0.32f), mat_mul(mat_rot_x(t), mat_mul(mat_translate(0, 0.1f, 0.32f), hs[h].grip)));
        }
        hs[h].aim = mat_mul(hs[h].grip, mat_rot_x(-0.85f));
        hs[h].trigger = trigger;
        hs[h].squeeze = squeeze;
    }
    Mat4 proj = mat_frustum(-0.6f, 0.6f, -0.45f, 0.45f, 0.03f, 50.0f);
    if (getenv("HANDS_EYE")) {
        // as seen from the eyes: hands at chest height 35 cm ahead, the head looking down 35 degrees
        for (int h = 0; h < 2; h++) {
            hs[h].grip = mat_mul(mat_translate(h ? 0.17f : -0.17f, -0.35f, -0.35f), mat_mul(mat_rot_y(h ? -0.2f : 0.2f), mat_rot_x(0.75f)));
            hs[h].aim = mat_mul(hs[h].grip, mat_rot_x(-0.85f));
        }
        proj = mat_mul(proj, mat_rot_x(0.6f));
    }
    if (getenv("HANDS_FAR")) {  // the same view, everything moved 20 m away from the origin (skinning check)
        for (int h = 0; h < 2; h++) {
            hs[h].grip = mat_mul(mat_translate(12, 3, -15), hs[h].grip);
            hs[h].aim = mat_mul(mat_translate(12, 3, -15), hs[h].aim);
        }
        proj = mat_mul(proj, mat_translate(-12, -3, 15));
    }
    if (const char *z = getenv("HANDS_ZOOM")) {  // "zoom,x,y": a closer look (field of view / zoom, centred on x,y)
        float k = 1, cx = 0, cy = 0;
        sscanf(z, "%f,%f,%f", &k, &cx, &cy);
        proj = mat_frustum(cx - 0.6f / k, cx + 0.6f / k, cy - 0.45f / k, cy + 0.45f / k, 0.03f, 50.0f);
    }
    if (getenv("HANDS_OPEN"))
        for (int h = 0; h < 2; h++) hs[h].open = 1;
    if (getenv("HANDS_TIP"))  // development: the ray starts at the index fingertip (pointing hand)
        for (int h = 0; h < 2; h++) {
            hs[h].trigger = 0;
            hs[h].squeeze = 1;
            float tip[3];
            if (vrglove::index_tip(h, hs[h], tip)) {
                for (int r = 0; r < 3; r++) hs[h].aim.m[r][3] = tip[r];
                hs[h].aim = mat_mul(hs[h].aim, mat_translate(0, 0, 0.05f));  // the ray begins 5 cm along -Z
            }
        }
    if (const char *pe = getenv("HANDS_PISTOL")) { hs[1].pistol = true; hs[1].kick = (float)atof(pe); }  // right hand holds the pistol (value = recoil)
    if (const char *re = getenv("HANDS_RELOAD")) hs[1].reload = (float)atof(re);  // the reload's turn (0..1)
    extern const PistolModel *g_preview_pistol;
    if (g_preview_pistol) set_pistol_model(g_preview_pistol);
    // HANDS_MAGLOAD=t: a pistol's reload by the left hand at t (0..1); HANDS_CASES=1: a spent case's path (one every
    // 30 ms for 0.3 s, as thrown at 2.5 m/s without the random part)
    std::vector<Box3> boxes;
    if (const char *ml = getenv("HANDS_MAGLOAD")) {
        float t = (float)atof(ml);
        hs[1].mag_reload = t < 0.75f ? smooth01(t / 0.15f) : 1.0f - smooth01((t - 0.75f) / 0.2f);
        MagReload mr;
        if (mag_reload_pose(hs[1], hs[0], t, mr)) {
            Mat4 rel = mat_mul(mat_rigid_inverse(hs[0].grip), hs[0].aim);
            hs[0].grip = mr.grip, hs[0].aim = mat_mul(mr.grip, rel);
            hs[0].squeeze = std::max(hs[0].squeeze, mr.blend), hs[0].trigger = std::max(hs[0].trigger, mr.blend * 0.8f);
            hs[0].valid = true;
            if (mr.mag_shown) boxes.push_back({mr.mag, mr.size[0], mr.size[1], mr.size[2], 0x2a2b2e});
        }
    }
    // HANDS_MAGPULL=pull,rounds: the gun's magazine pulled out of the grip by pull (m), and one in the left fist
    if (const char *mp = getenv("HANDS_MAGPULL")) {
        float pull = 0; int rounds = 8;
        sscanf(mp, "%f,%d", &pull, &rounds);
        Mat4 well; float sz[3];
        if (magwell_frame(hs[1], well, sz)) {
            Mat4 m = M(well, mat_translate(0, sz[1] * 0.5f - 0.004f - pull, 0));
            boxes.push_back({m, sz[0], sz[1], sz[2], 0x2a2b2e});
            mag_look(boxes, m, sz[0], sz[1], sz[2], rounds);
            Mat4 f = mag_in_fist(hs[0], sz[1]);
            boxes.push_back({f, sz[0], sz[1], sz[2], 0x2a2b2e});
            mag_look(boxes, f, sz[0], sz[1], sz[2], 8);
        }
    }
    // a magazine standing out of the gun and a cocking handle (the Sten's), drawn as the VR does: HANDS_BOLT=p,hooked,pull
    // (the handle 0..1 back, 1: in the notch; the magazine pulled out by pull m)
    if (pistol_model && (pistol_model->mag_outside || pistol_model->bolt)) {
        float bp = 0, pull = 0;
        int hooked = 0;
        if (const char *bo = getenv("HANDS_BOLT")) sscanf(bo, "%f,%d,%f", &bp, &hooked, &pull);
        const PistolModel *pm = pistol_model;
        Mat4 well; float sz[3];
        if (pm->mag_outside && magwell_frame(hs[1], well, sz)) {
            Mat4 m = M(well, mat_translate(0, sz[1] * 0.5f - pull, 0));
            boxes.push_back({m, sz[0], sz[1], sz[2], 0x2a2b2e});
            mag_look(boxes, m, sz[0], sz[1], sz[2], 32, pm->mag_plain);
        }
        if (pm->bolt) knob_look(boxes, bolt_frame(hs[1], bp, hooked ? 1.0f : 0.0f));
    }
    // HANDS_CAMERA: the press camera in the left hand (as the VR draws it with the papers)
    if (getenv("HANDS_CAMERA")) {
        Mat4 hf = hs[0].aim;
        for (int r = 0; r < 3; r++) hf.m[r][3] = hs[0].grip.m[r][3];
        hf = M(hf, M(mat_translate(0, 0.050f, 0), mat_rot_x(-0.30f)));  // (as vr_main: 5 cm higher, 17 degrees down)
        camera_look(boxes, hf);
    }
    if (getenv("HANDS_CASES") && pistol_model && pistol_model->case_len > 0) {
        const PistolModel *pm = pistol_model;
        Mat4 G = pistol_frame(hs[1]);
        float p[3], v[3], l = 0;
        for (int r = 0; r < 3; r++) {
            p[r] = G.m[r][0] * pm->eject[0] + G.m[r][1] * pm->eject[1] + G.m[r][2] * pm->eject[2] + G.m[r][3];
            v[r] = G.m[r][0] * pm->eject_dir[0] + G.m[r][1] * pm->eject_dir[1] + G.m[r][2] * pm->eject_dir[2];
            l += v[r] * v[r];
        }
        l = sqrtf(l);
        for (int i = 0; i <= 10; i++) {
            float t = i * 0.03f;
            Mat4 m = G;
            float sp = pm->eject_speed > 0 ? pm->eject_speed : 2.5f;
            for (int r = 0; r < 3; r++) m.m[r][3] = p[r] + v[r] / l * sp * t - (r == 1 ? 4.905f * t * t : 0);
            boxes.push_back({m, pm->case_len, 2 * pm->case_r, 2 * pm->case_r, pm->case_rgb});
        }
    }
    draw(proj, hs, 1, false);
    if (getenv("HANDS_DEBUG")) {
        Mat4 G = pistol_frame(hs[1]);
        printf("preview boxes %d; gun at %.3f %.3f %.3f\n", (int)boxes.size(), G.m[0][3], G.m[1][3], G.m[2][3]);
        for (auto &b : boxes) printf("  box at %.3f %.3f %.3f size %.3f %.3f %.3f\n", b.pose.m[0][3], b.pose.m[1][3], b.pose.m[2][3], b.sx, b.sy, b.sz);
    }
    if (!boxes.empty()) draw_boxes(proj, boxes.data(), (int)boxes.size(), false);
    if (pistol_model && pistol_model->flame && hs[1].pistol) {  // (the bottle's flame; HANDS_FLAME_T: its time)
        Mat4 F = M(pistol_frame(hs[1]), T(pistol_model->flame_p[0], pistol_model->flame_p[1], pistol_model->flame_p[2]));
        float p[3] = {F.m[0][3], F.m[1][3], F.m[2][3]};
        draw_flame(proj, p, getenv("HANDS_FLAME_T") ? (float)atof(getenv("HANDS_FLAME_T")) : 0.3f, 1.0f, false);
    }
    if (getenv("HANDS_TIPLOG") && hs[1].pistol) {  // the right index fingertip in the held model's frame (metres)
        float tip[3];
        if (vrglove::index_tip(1, hs[1], tip)) {
            Mat4 inv = mat_rigid_inverse(pistol_frame(hs[1]));
            float q[3];
            for (int r = 0; r < 3; r++) q[r] = inv.m[r][0] * tip[0] + inv.m[r][1] * tip[1] + inv.m[r][2] * tip[2] + inv.m[r][3];
            printf("index tip (model frame): x %.4f y %.4f z %.4f\n", q[0], q[1], q[2]);
            for (const char *bn : {"finger_index_0", "finger_index_1", "finger_index_2", "finger_thumb_2", "finger_middle_0"}) {
                float bp[3];
                if (!vrglove::bone_pos(1, hs[1], bn, bp)) continue;
                for (int r = 0; r < 3; r++) q[r] = inv.m[r][0] * bp[0] + inv.m[r][1] * bp[1] + inv.m[r][2] * bp[2] + inv.m[r][3];
                printf("%s (model frame): x %.4f y %.4f z %.4f\n", bn, q[0], q[1], q[2]);
            }
        }
    }
    c->CopyResource(st, rt);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    uint32_t size = 54 + W * H * 3, off = 54, ihs = 40, pb = 1 | (24 << 16);
    int w = W, hgt = H;
    uint8_t hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4); memcpy(hdr + 10, &off, 4); memcpy(hdr + 14, &ihs, 4);
    memcpy(hdr + 18, &w, 4); memcpy(hdr + 22, &hgt, 4); memcpy(hdr + 26, &pb, 4);
    fwrite(hdr, 1, 54, f);
    for (int y = H - 1; y >= 0; y--) {
        const uint8_t *s = (const uint8_t *)m.pData + y * m.RowPitch;
        for (int x = 0; x < W; x++) { uint8_t px[3] = {s[x * 4 + 2], s[x * 4 + 1], s[x * 4]}; fwrite(px, 1, 3, f); }
    }
    fclose(f);
    c->Unmap(st, 0);
    return true;
}

}  // namespace vrhands
