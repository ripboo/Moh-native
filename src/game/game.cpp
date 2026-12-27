// Medal of Honor: Underground (NTSC, SLUS-012.70: SHELL.BIN menus, LEVEL.BIN missions): game knowledge for the 3D
// capture / VR layer. Ported from the Medal of Honor module (PAL, SLES-024.70, the same engine): every address and
// structure offset is in the table below (README.md, "Indirizzi portati da MOH"). See README.md, "Note tecniche".
#include "game.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cstdio>

#include "../core/psx.h"
#include "../core/capture.h"
#include "../core/pgxp.h"
#include "../vr/scene.h"
#include "../vr/vr_hands.h"
#include "weapons.h"
#include <vector>
#include <map>
#include <array>
#include <string>

using namespace psx;

namespace game {

// ================================================================ addresses (Underground, SLUS_012.70)
// Each one found from the European Medal of Honor's (in the comments: "MOH 0x...") with tools/addrmap.py,
// tools/funcmap.py (function by function) and tools/offmap.py (structure offsets), then checked instruction by
// instruction (tools/side.py). Hooks that test an instruction word check Underground's word.
namespace A {
// data
constexpr u32 PLAYER_PTR = 0x800aa17c;  // MOH 0x8009dc44: the player object
constexpr u32 OBJ_TABLE = 0x800aa1a0;   // MOH 0x8009dc68: the object table
constexpr u32 CAM_PTR = 0x800aa160;     // MOH 0x8009dc28: the camera object
constexpr u32 PAUSED = 0x800a7134;      // MOH 0x8009ac04: the pause menu is up
// code: view and capture
constexpr u32 RENDER = 0x80053d4c;      // MOH 0x80050708: the frame's renderer (a0 = the view holder)
constexpr u32 LOOKAT = 0x8004c2bc;      // MOH 0x800490ac: builds the look-at matrix
constexpr u32 LOOKAT_RET = 0x8004c5b8;  // MOH 0x800493a8: after it
constexpr u32 WORLD = 0x80010cf0;       // MOH 0x80010b60: the level's polygons (GTE holds the view)
constexpr u32 WORLD_CALL = 0x8009a514, WORLD_CALL_W = 0x0c00433c;  // MOH 0x8008c5a4: jal WORLD
constexpr u32 WORLD_DONE = 0x8009a51c;  // MOH 0x8008c5ac: the next jal (v0 = the end of the polygons)
constexpr u32 VIS_CALL = 0x8009a4f8, VIS_CALL_W = 0x0c026658;  // MOH 0x8008c55c: jal (pick the level's parts)
constexpr u32 VIS_DONE = 0x8009a500;    // MOH 0x8008c564
constexpr u32 OBJ_MODEL = 0x80079b48, OBJ_MODEL_W = 0x0c0244e8;  // MOH 0x8006d584: jal (an object's model)
constexpr u32 OBJ_MODEL_RET = 0x80079b50;  // MOH 0x8006d58c
constexpr u32 TRI_TEST = 0x80011424;    // MOH 0x80011214: a level triangle, start of the test
constexpr u32 TRI_FACING_DONE = 0x800114b4;  // MOH 0x800112dc: t3 = the facing decision (1 = kept), MAC0 = NCLIP
constexpr u32 COMPASS = 0x8006c69c, COMPASS_RET = 0x8006c86c, COMPASS_RTPT = 0x8006c780;  // MOH 0x80060b14 / cf4 / bf8
constexpr u32 STARS = 0x8009785c;       // MOH 0x80088ac4: RTPS of the stars
constexpr u32 TRACER_HEAD = 0x80047a98, TRACER_TAIL = 0x80047b54;  // MOH 0x80044b84 / 0x80044c3c: RTPS of the bullet line
constexpr u32 FX_SHOT = 0x8007afe8, FX_SHOT_W = 0x3c0400ff;  // MOH 0x8006ea08: shot sparks / glow corners written
constexpr u32 FX_FIRE = 0x800823c8, FX_FIRE_W = 0x25080028;  // MOH 0x8007496c: a flame's corners written (t0 += 40)
constexpr u32 SKY_GRID = 0x8007b720;    // MOH 0x8006f140 (scene.cpp comment only)
// code: shots, grenades
constexpr u32 SHOT = 0x80048d04;        // MOH 0x80045c30: a shot (a0 = the shooter)
constexpr u32 SHOT_RET = 0x8008cf3c;    // MOH 0x8007ddb8
constexpr u32 BULLET_DIR = 0x80047df0;  // MOH 0x80044ed0: turns a bullet at the aimed point
constexpr u32 BULLET_DIR_RET = 0x800481b4;  // MOH 0x80045294 (also the return address of that call)
constexpr u32 THROW_ANGLES = 0x80047fd4;  // MOH 0x800450b4: a launched object's angles in v0 / v1 (a1 = its +pitch)
constexpr u32 HAND_PITCH = 0x8008f9ac;  // MOH 0x80080724: sw v0, +pitch(s4) - the hand's pitch copy
constexpr u32 GROUND_SNAP = 0x80079994;  // MOH 0x8006d3f0: slt v0, v0, a0 (an object put on the floor)
constexpr u32 WALL_MARK = 0x800454e4, WALL_MARK_W = 0x0c014775;  // MOH 0x800434b0: jal (mark on a wall), bullet in s2
constexpr u32 ACTION = 0x80061380, ACTION_W = 0x00069080;  // MOH 0x80057fb0: an AI action's index (a2), table in v0
constexpr u32 ACTION_ERR = 0x800613cc;  // MOH 0x80057fc8: addiu a0, zero, 1; jal error screen
constexpr u32 ERROR_SCREEN = 0x8009871c;  // MOH 0x8008a0d4
// code: fixed machine gun (save states/mg.st: mission 5 level 3, the gun 0x800db070)
constexpr u32 MG_PLACED = 0x80089038, MG_PLACED_W = 0xae230228;  // MOH 0x8007abf4: after sw v1, +z(s1) at 0x80089034
constexpr u32 MOUNT_SQUARE = 0x8008b6fc, MOUNT_SQUARE_W = 0x10400055;
// the automatic reload (Underground only, found by watching the magazine): 0x80089ee4 jal 0x800494c4(player, 1) when the
// weapon is free, its magazine (+0x6e + 2 slot) is 0 and its reserve (+0x5e + 2 slot) is not; at 0x80089edc
// "beq v0 (the reserve), zero" skips it
constexpr u32 AUTO_RELOAD = 0x80089edc, AUTO_RELOAD_W = 0x10400003;
// Square (Underground's action button: doors, switches, the motorcycle - and the reload): 0x80089710 tests it, then
// 0x80093784 tries to use what is in front (+0x148 set when it did), then 0x80089774 jal 0x800494c4(player, 1) reloads;
// at 0x8008976c "bne v0 (the weapon's flag), zero" skips the reload
constexpr u32 SQUARE_RELOAD = 0x8008976c, SQUARE_RELOAD_W = 0x14400008;  // MOH 0x8007c888: beq v0 (Square held), zero
// a weapon raised (the switch to it, 0x8008d6ac jal 0x800494c4(player, 0)) is reloaded when its magazine is not full; at
// 0x8008d6a4 "bne v0 (the weapon's flag), zero" skips it (1 Dec: save 20261129_211429, the StG 44 at 14 of 30 switched
// away and back came back at 30)
constexpr u32 SWITCH_RELOAD = 0x8008d6a4, SWITCH_RELOAD_W = 0x14400008;
}  // namespace A

// The player object: Underground's fields from +0xf0 on are 0x14 further than MOH's (tools/offmap.py: +0x100 ->
// +0x114, +0x20c -> +0x220, +0x388 -> +0x39c, ...); up to +0xe0 they are the same (+0x08, +0x0c, +0x14, +0x70, +0x80).
// The control block *(player + 0x39c): +0x00 .. +0x02 the same, +0x54 .. +0x12c moved by 8, +0x178 on by 0xc.
// The camera's control block keeps +0x24 .. +0x2e (the fixed gun's aim vector) and +0xc8 (the visibility planes).
constexpr u32 O_CTRL = 0x39c, O_KIND = 0x114, O_SCRIPT = 0x12c, O_SPEED = 0x214, O_VSPEED = 0x230, O_LADDER = 0x298,
              O_HIT = 0x32c, O_HITTRI = 0x33c, O_Y16 = 0x222, O_Y16_PLAYER = 0x21e /* MOH +0x20a */,
              O_GUNY16 = 0x226 /* MOH +0x212 */;
constexpr u32 C_SLOT = 0x5c, C_TYPE = 0x5d, C_RESERVE = 0x5e, C_MAG = 0x6e, C_MAGS = 0x68, C_LADDER = 0x94,
              C_THROW = 0x12c, C_BULLET_START = 0x1a4, C_GUN_IDX = 0x1bc, C_BACK_X = 0x1c0, C_BACK_Z = 0x1c8;

bool g_view_log = false;
static unsigned long long g_render_count = 0;
static u64 last_render_frame = 0;

static u64 emu_frame() { return M.cycles / CYCLES_PER_FRAME; }
static float wrap2pi(float a) {
    a = fmodf(a, 6.2831853f);
    return a < 0 ? a + 6.2831853f : a;
}
static float wrappi(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}
// Game angles: 4096 per turn, stored 16.16. Heading grows to the RIGHT, pitch grows UP (measured: the right stick up
// raises +0x228, the left stick right raises +0x22c). The VR layer uses radians, yaw right +, pitch up +.
constexpr float U2R = 6.2831853f / 4096.0f;
static float units_to_yaw(float h) { return wrap2pi(h * U2R); }

// ---------------------------------------------------------------- objects
// *(0x8009dc44) = the player object (0x800ee860 in the first level). Fields: +0x20c / +0x210 / +0x214 position 16.16
// (y down), +0x228 pitch / +0x22c heading / +0x230 roll (16.16, 4096 per turn), +0x240 / +0x244 / +0x248 offsets added
// to them by the view only (bob, recoil, hits), +0x340 the object's matrix. +8 = 1: first-person camera.
static bool level_code();
static u32 mounted_gun();  // (fixed machine gun, below)
static bool glow_line(const CapFrame &fr, float o[3], float d[3]);  // (the hand's barrel line in a frame's camera)
static void cam_dir(const CapFrame &fr, const float w[3], float out[3], bool point);
static bool hit_puff_place(const CapFrame &fr, const CapPrim &p, float y_scale, float pos[4][3]);
static void track_bullet(u32 b);
static u64 player_shot_frame = 0;  // when the player's last bullet left (on_bullet_dir)
static unsigned shots_fired = 0;   // the player's shots (bullets that left the gun): a spent case each in VR
static void impacts_frame();
static void reload_frame(u32 c);  // (the reload seen in the control block, below)
static void cull_report();  // (development, below)
constexpr u32 PLAYER_PTR = A::PLAYER_PTR;
// (MOH: +0x20c, +0x228, +0x22c, +0x230, +0x240.. - all 0x14 further in Underground)
constexpr u32 O_POS = 0x220, O_PITCH = 0x23c, O_HEAD = 0x240, O_ROLL = 0x244, O_DPITCH = 0x254, O_DHEAD = 0x258,
              O_DROLL = 0x25c;

static u32 player() {
    if (!level_code()) return 0;
    u32 p = read32(PLAYER_PTR);
    return ((p >> 24) == 0x80 && (p & 0x1fffff) < 0x1ff000) ? p : 0;
}
// The mission code (LEVEL.BIN) is loaded over the menus' (SHELL.BIN) at the same addresses: every hook first checks
// that the mission code is there (a few of its instructions), so nothing is read or written while the menus run.
static bool level_code() {
    return read32(A::RENDER) == 0x3c02800b && read32(A::LOOKAT) == 0x27bdff58 && read32(A::SHOT) == 0x27bdff90 &&
           read32(A::OBJ_MODEL) == A::OBJ_MODEL_W;
}
static float ang(u32 o, u32 f) { return (s32)read32(o + f) / 65536.0f; }  // game units (4096 per turn)
// The player's control block *(player + 0x388) (0x800eec2c): the authoritative look angles, 16.16 game units: +0x178
// pitch (up +, limited to +-672 ~ 59 degrees), +0x184 heading (the turn speed +0x188 is added to it each logic frame);
// the player's +0x228 / +0x22c are copies (plus bob / recoil) made from these.
constexpr u32 C_PITCH = 0x184, C_HEAD = 0x190, C_TURN = 0x194;  // (MOH +0x178, +0x184, +0x188)
static u32 ctrl_block(u32 o) {
    u32 c = o ? read32(o + O_CTRL) : 0;
    return ((c >> 24) == 0x80 && (c & 0x1fffff) < 0x1ff000) ? c : 0;
}

// ---------------------------------------------------------------- view
// The world's view is a look-at camera: 0x800492fc (logic, a0 = the view holder, a head object that goes with the
// player) fills a block at *(holder + 0x388) + 0xe4 = { +0 the looked-at point, +0xc the eye (the holder's position),
// integer world units, y down; +0x18 roll } and calls 0x800490ac(block, holder), which builds the view matrix (forward
// = point - eye) at block + 0x1c; the renderer copies it (0x80050708, a0 = the holder) into the GTE.
// The VR moves the looked-at point onto the head's direction (roll 0) just for that call and gives the game's values
// back at its return (0x800493a8): the game's logic never sees them.
// (0x8008dc40 builds the weapon held in front of the camera from the player's angles: not the world's view.)
constexpr u32 PC_LOOKAT = A::LOOKAT, PC_LOOKAT_RET = A::LOOKAT_RET, PC_RENDER = A::RENDER;
static bool view_on = false, view_abs = false;
static float view_yaw = 0, view_pitch = 0;  // radians: absolute yaw (right +) or relative to the body; pitch up
static bool lent = false;
static u32 lent_blk = 0;
static u32 saved[7];
static float drawn_y = -100, drawn_p = 0;  // hysteresis: the view last drawn
static u32 view_holder = 0;

static void on_render() {
    if (!level_code()) return;
    g_render_count++;
    last_render_frame = emu_frame();
    view_holder = M.cpu.r[4];
}

static void on_lookat() {
    u32 blk = M.cpu.r[4], holder = M.cpu.r[5];
    u32 o = player();
    if (!o || holder != view_holder) return;
    s32 pt[3], eye[3];
    for (int i = 0; i < 3; i++) pt[i] = (s32)read32(blk + 4 * i), eye[i] = (s32)read32(blk + 12 + 4 * i);
    if (getenv("PSXVR_ANGLOG"))
        logf("lookat %llu frame %llu: eye %d %d %d point %d %d %d roll %d | body h %.1f p %.1f", g_render_count, emu_frame(), eye[0],
             eye[1], eye[2], pt[0], pt[1], pt[2], (s32)read32(blk + 0x18), ang(o, O_HEAD), ang(o, O_PITCH));
    if (!view_on) return;
    float yaw = view_abs ? view_yaw : player_heading() + view_yaw;
    float pitch = view_pitch;
    // Hysteresis (GUIDA_MOTORE): the game's camera follows the head only past ~0.6 degrees; the headset still shows the
    // exact head direction (each frame is placed with the view it was drawn with).
    const float HYST = 0.0105f;
    if (getenv("PSXVR_NOHYST") || drawn_y < -50 || fabsf(wrappi(yaw - drawn_y)) > HYST || fabsf(pitch - drawn_p) > HYST)
        drawn_y = yaw, drawn_p = pitch;
    float p = std::max(-1.50f, std::min(1.50f, drawn_p)), cp = cosf(p);
    float dir[3] = {sinf(drawn_y) * cp, -sinf(p), cosf(drawn_y) * cp};
    for (int i = 0; i < 7; i++) saved[i] = read32(blk + 4 * i);
    const float D = 1024.0f;
    for (int i = 0; i < 3; i++) write32(blk + 4 * i, (u32)(s32)lroundf(eye[i] + dir[i] * D));
    write32(blk + 0x18, 0);
    lent = true;
    lent_blk = blk;
}

static void on_lookat_ret() {
    if (!lent) return;
    if (getenv("PSXVR_ANGLOG")) {
        char b[256];
        int n = 0;
        for (int i = 0; i < 8; i++) n += snprintf(b + n, sizeof b - n, "%08x ", read32(lent_blk + 0x1c + 4 * i));
        logf("lookat matrix: %s", b);
    }
    // On a fixed gun the game's look-at takes its "up" from the gun: with the head turned well away from the gun's
    // direction the matrix came out rolled (94 degrees off: roll 0.93), the frame was taken for a cut-scene and the VR
    // world followed the game's camera. There the view matrix is rebuilt level (the same eye, the lent direction):
    // rows right (cos h, 0, -sin h) x 2.0, down (sin h sin p, cos p, cos h sin p) x 1.25, forward x 2.0, T = -R eye.
    if (mounted_gun()) {
        u32 m = lent_blk + 0x1c;
        double r[3][3], t[3];
        for (int i = 0; i < 9; i++) r[i / 3][i % 3] = (s16)read16(m + 2 * i);
        for (int i = 0; i < 3; i++) t[i] = (s32)read32(m + 0x14 + 4 * i);
        double a = r[0][0], b = r[0][1], c = r[0][2], d = r[1][0], e = r[1][1], f = r[1][2], g = r[2][0], h = r[2][1], k = r[2][2];
        double det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
        if (fabs(det) > 1e-6) {
            double inv[3][3] = {{(e * k - f * h) / det, (c * h - b * k) / det, (b * f - c * e) / det},
                                {(f * g - d * k) / det, (a * k - c * g) / det, (c * d - a * f) / det},
                                {(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det}};
            double eye[3];
            for (int i = 0; i < 3; i++) eye[i] = -4096.0 * (inv[i][0] * t[0] + inv[i][1] * t[1] + inv[i][2] * t[2]);
            double yw = drawn_y, p = std::max(-1.50f, std::min(1.50f, drawn_p));
            double R[3][3] = {{cos(yw) * 8192, 0, -sin(yw) * 8192},
                              {sin(yw) * sin(p) * 5120, cos(p) * 5120, cos(yw) * sin(p) * 5120},
                              {sin(yw) * cos(p) * 8192, -sin(p) * 8192, cos(yw) * cos(p) * 8192}};
            for (int i = 0; i < 9; i++) write16(m + 2 * i, (u16)(s16)lround(R[i / 3][i % 3]));
            for (int i = 0; i < 3; i++)
                write32(m + 0x14 + 4 * i, (u32)(s32)lround(-(R[i][0] * eye[0] + R[i][1] * eye[1] + R[i][2] * eye[2]) / 4096.0));
        }
    }
    lent = false;
    for (int i = 0; i < 7; i++) write32(lent_blk + 4 * i, saved[i]);
}

// Frame stamp: the world renderer (0x80010b60, called for each visible part of the level) starts with the view matrix
// in the GTE: rows = right / down / forward times a scale (x, z 8192 = 2.0, y 5120 = 1.25), T = -R eye.
constexpr u32 PC_WORLD = A::WORLD;
static unsigned long long stamped_render = ~0ull;
static float eye_pos[3] = {0, 0, 0};  // camera-space units (world units x 2)
static bool have_eye = false;
static float stamp_yaw = 0, stamp_pitch = 0;
static float y_scale = 0.625f;
static bool rolled_view = false;
static u64 rolled_frame = 0;

static void on_world() {
    if (!level_code()) return;
    if (stamped_render == g_render_count) return;
    stamped_render = g_render_count;
    const s32 *c = M.gte.ctrl;
    float r[3][3];
    for (int i = 0; i < 9; i++) {
        u32 w = (u32)c[i / 2];
        r[i / 3][i % 3] = (float)(s16)((i & 1) ? (w >> 16) : (w & 0xffff));
    }
    r[2][2] = (float)(s16)(c[4] & 0xffff);
    float t[3] = {(float)c[5], (float)c[6], (float)c[7]};
    float n[3];
    for (int i = 0; i < 3; i++) n[i] = sqrtf(r[i][0] * r[i][0] + r[i][1] * r[i][1] + r[i][2] * r[i][2]);
    if (n[0] < 1 || n[1] < 1 || n[2] < 1) return;
    y_scale = n[1] / n[0];
    scene::set_camera_y_scale(y_scale);
    // eye: camera = R v / 4096 + T = 0 -> v = -4096 R^-1 T. The look-at matrix is not exactly orthogonal (built in fixed
    // point): the true inverse, not the transpose (with the transpose the eye wandered by ~0.4 m with the view's
    // direction). Stored in camera-space units (world x 2).
    {
        double a = r[0][0], b = r[0][1], cc = r[0][2], d = r[1][0], e = r[1][1], f = r[1][2], g = r[2][0], h = r[2][1],
               i = r[2][2];
        double det = a * (e * i - f * h) - b * (d * i - f * g) + cc * (d * h - e * g);
        if (fabs(det) < 1e-6) return;
        double inv[3][3] = {{(e * i - f * h) / det, (cc * h - b * i) / det, (b * f - cc * e) / det},
                            {(f * g - d * i) / det, (a * i - cc * g) / det, (cc * d - a * f) / det},
                            {(d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det}};
        // camera-space units: the nominal x / z scale of the view matrix (8192 / 4096 = 2) - not the row norm, which
        // wobbles by 0.3-0.5% with the direction (fixed point): on positions of ~26000 units that moved the eye by ~0.4 m
        const float k = 2.0f;
        for (int j = 0; j < 3; j++)
            eye_pos[j] = (float)(-4096.0 * (inv[j][0] * t[0] + inv[j][1] * t[1] + inv[j][2] * t[2])) * k;
    }
    have_eye = true;
    float f[3] = {r[2][0] / n[2], r[2][1] / n[2], r[2][2] / n[2]};  // forward in the GTE world (y down)
    rolled_view = fabsf(r[0][1] / n[0]) > 0.17f;
    if (rolled_view) rolled_frame = emu_frame();
    // heading h (right +) looks along (sin h, cos h) in x / z
    stamp_yaw = wrap2pi(atan2f(f[0], f[2]));
    stamp_pitch = asinf(std::max(-1.0f, std::min(1.0f, -f[1])));
    g_cam_inject[0] = 0;
    g_cam_inject[1] = (s32)lroundf(stamp_pitch * 65536.0f / 6.2831853f);
    if (g_capture) {
        s32 *cam = g_game_cam_pending;
        cam[0] = (s32)lroundf(eye_pos[0]);
        cam[1] = (s32)lroundf(eye_pos[1]);
        cam[2] = (s32)lroundf(stamp_yaw * 2048.0f / 6.2831853f) & 0x7ff;
        cam[3] = g_cam_inject[1];
        cam[4] = (s32)lroundf(eye_pos[2]);
        cam[5] = (s32)lroundf(stamp_yaw * 65536.0f / 6.2831853f) & 0xffff;
        // the player's feet (y, same units as the eye; cam[7] 1 = valid): the VR keeps the eye's height above them on a
        // fixed gun (README, Sollevato sulla mitragliatrice)
        {
            u32 o = player();
            cam[6] = o ? (s32)lroundf(2 * ang(o, O_POS + 4)) : 0;
            cam[7] = o ? 1 : 0;
        }
        // the gun the player is on: its pivot as this frame was built (4 Dec: on a vehicle it moves - the VR keeps it
        // at one place in the room, from the frame it draws, not the emulation's latest frame)
        if (u32 g = mounted_gun()) {
            for (int i = 0; i < 3; i++) cam[8 + i] = (s32)lroundf(2 * ang(g, O_POS + 4 * i));
            cam[11] = 1;
        } else {
            cam[11] = 0;
        }
        g_game_cam_pending_valid = !rolled_view;
    }
    if (g_view_log) {
        u32 o = player();
        logf("view: R %08x %08x %08x %08x %08x eye %.0f %.0f %.0f yaw %.1f pitch %.1f yscale %.4f | T %d %d %d | player x2 %.0f %.0f %.0f", c[0], c[1], c[2], c[3], c[4], eye_pos[0],
             eye_pos[1], eye_pos[2], stamp_yaw * 57.2958f, stamp_pitch * 57.2958f, y_scale, c[5], c[6], c[7],
             o ? 2 * ang(o, O_POS) : 0.0f, o ? 2 * ang(o, O_POS + 4) : 0.0f, o ? 2 * ang(o, O_POS + 8) : 0.0f);
        if (u32 g = mounted_gun()) logf("view: gun x2 %.0f %.0f %.0f", 2 * ang(g, O_POS), 2 * ang(g, O_POS + 4), 2 * ang(g, O_POS + 8));
    }
}

// ---------------------------------------------------------------- mounted machine gun
// Action next to a fixed machine gun mounts it: the control block's word +0 gets 0x4000 and +0x1b0 the gun's index in
// the object table 0x8009dc68. 0x8005dbe4 (a0 = the gun) runs it while its +0x70 is set: its heading +0x22c moves with
// the left stick x and is kept within +-0x294 (58 degrees) of its base; its pitch +0x228 = -atan2(y - s3, 200) from an
// aim vector in the camera's control block (*(*(0x8009dc28) + 0x388) + 0x24: x 0, y, z 200, 16.16) whose y the left
// stick y moves, kept within s3 - 60 .. s3 + 110 (s3 = gun y - (player +0x20a + 95)): 16.7 degrees up, 28.8 down.
// 0x8007a9d0 (player) then copies the gun's heading to the player and places the player behind it.
// In VR the hands aim it: the heading and the aim vector's y are written before each frame (the game keeps its limits).
constexpr u32 OBJ_TABLE = A::OBJ_TABLE, CAM_PTR = A::CAM_PTR;
static u32 mounted_gun() {
    u32 o = player(), c = ctrl_block(o);
    if (!c || !(read32(c) & 0x4000)) return 0;
    u32 idx = read32(c + C_GUN_IDX) & 0xffff;
    if (!idx || idx > 2048) return 0;
    u32 g = read32(OBJ_TABLE + 4 * idx);
    if ((g >> 24) != 0x80 || (g & 0x1fffff) >= 0x1ff000 || !read32(g + 0x70)) return 0;
    return g;
}
bool on_mounted_gun() { return mounted_gun() != 0; }

// Visibility on a fixed gun: the level's parts are picked (0x8008b9c8, called at 0x8008c55c) against six planes the
// game builds from its camera's direction - on the gun that is the gun's, not the head's (the view itself is lent the
// head's direction, on_lookat): with the head turned away from the gun the ground and the walls went missing (save
// 184341: only the objects were left). The planes (*(*(*(0x8009dc28) + 0x388) + 0xc8), 6 x 0x1c from +0x44: a point,
// the normal (16.16) at +0xc, d at +0x18; the first is the front plane, its normal the camera's forward) are turned for
// that call from the gun's direction to the drawn one, then given back.
static u32 vis_planes = 0;
static s32 vis_saved[6][3];
static u32 vis_far = 0;
static void on_vis_call() {
    vis_planes = 0;
    if (read32(A::VIS_CALL) != A::VIS_CALL_W) return;  // jal (overlay code)
    // Widened too, always: the four side planes open +-33 degrees across and +-24.5 up/down (the 2D screen), the headset
    // shows about +-50: far parts of the level at the sides of the view were left out and came back when the head
    // turned to them (saves 183704 / 183708). Half-angle PSXVR_VIS_WIDE (degrees, default 58; 0 = the game's).
    static const float wide = (getenv("PSXVR_VIS_WIDE") ? (float)atof(getenv("PSXVR_VIS_WIDE")) : 58.0f) * 0.0174533f;
    bool turn = view_on && drawn_y > -50 && mounted_gun();
    if (!turn && wide <= 0) return;
    u32 cam = read32(CAM_PTR);
    if ((cam >> 24) != 0x80) return;
    u32 c = read32(cam + O_CTRL);
    if ((c >> 24) != 0x80) return;
    u32 p = read32(c + 0xc8);
    if ((p >> 24) != 0x80) return;
    auto nrm = [&](int k, int i) { return p + 0x44 + 0x1c * k + 0xc + 4 * i; };
    double f0[3];
    for (int i = 0; i < 3; i++) f0[i] = (s32)read32(nrm(0, i)) / 65536.0;
    double fl = sqrt(f0[0] * f0[0] + f0[1] * f0[1] + f0[2] * f0[2]);
    if (fl < 0.9 || fl > 1.1) return;
    // bases (right, down, forward) of the gun's view and the drawn one (forward (sin h cos p, -sin p, cos h cos p))
    auto basis = [](double h, double pu, double B[3][3]) {
        double r[3] = {cos(h), 0, -sin(h)}, d[3] = {sin(h) * sin(pu), cos(pu), cos(h) * sin(pu)},
               f[3] = {sin(h) * cos(pu), -sin(pu), cos(h) * cos(pu)};
        for (int i = 0; i < 3; i++) B[0][i] = r[i], B[1][i] = d[i], B[2][i] = f[i];
    };
    double B0[3][3], B1[3][3];
    basis(atan2(f0[0], f0[2]), asin(std::max(-1.0, std::min(1.0, -f0[1] / fl))), B0);
    if (turn) basis(drawn_y, std::max(-1.50f, std::min(1.50f, drawn_p)), B1);
    else memcpy(B1, B0, sizeof B1);
    for (int k = 0; k < 6; k++) {
        double n[3], loc[3];
        for (int i = 0; i < 3; i++) vis_saved[k][i] = (s32)read32(nrm(k, i)), n[i] = vis_saved[k][i];
        for (int j = 0; j < 3; j++) loc[j] = B0[j][0] * n[0] + B0[j][1] * n[1] + B0[j][2] * n[2];
        // a side plane (through the eye, inward normal): its forward part is sin(half-angle)
        double L = sqrt(loc[0] * loc[0] + loc[1] * loc[1]), len = sqrt(L * L + loc[2] * loc[2]);
        if (k >= 1 && k <= 4 && wide > 0 && L > 1e-3 && loc[2] > 0 && loc[2] / len < sin(wide)) {
            double f = sin(wide) * len, l = cos(wide) * len / L;
            loc[0] *= l, loc[1] *= l, loc[2] = f;
        }
        for (int i = 0; i < 3; i++)
            write32(nrm(k, i), (u32)(s32)lround(loc[0] * B1[0][i] + loc[1] * B1[1][i] + loc[2] * B1[2][i]));
    }
    vis_planes = p;
    // The reach (+0x40, 16.16: 6200 units, ~41 m), measured along the view: far parts straight ahead were left out
    // and came back with the head turned a little (they then lie at the side, nearer along the view): the end of the
    // valley in save 163257, there in 163250 from the same place. Doubled (830 -> 912 polygons there, the emulation
    // ~2.5% slower). PSXVR_VIS_FAR = factor (1 = the game's).
    static const double far_k = getenv("PSXVR_VIS_FAR") ? atof(getenv("PSXVR_VIS_FAR")) : 2.0;
    vis_far = read32(p + 0x40);
    if (far_k > 0) write32(p + 0x40, (u32)(s32)((s32)vis_far * far_k));
    if (getenv("PSXVR_VISLOG")) {
        char b[256];
        int n = 0;
        for (int k = 0; k < 6; k++)
            n += snprintf(b + n, sizeof b - n, " (%d %d %d)", (s32)read32(nrm(k, 0)), (s32)read32(nrm(k, 1)), (s32)read32(nrm(k, 2)));
        logf("vis: planes%s", b);
    }
}
static void on_vis_done() {
    if (!vis_planes) return;
    write32(vis_planes + 0x40, vis_far);
    for (int k = 0; k < 6; k++)
        for (int i = 0; i < 3; i++) write32(vis_planes + 0x44 + 0x1c * k + 0xc + 4 * i, (u32)vis_saved[k][i]);
    vis_planes = 0;
}
// The fixed machine gun the player is on, or else the nearest within 4 m (600 units): objects of type 0x1772 (+0x08;
// +0x0c 0x03038000, made by 0x8005e46c) in the object table. Its pivot (world units, y down).
bool gun_near(float p[3], float *heading, bool *vehicle) {
    u32 g = mounted_gun();
    if (!g) {
        u32 o = player();
        if (!o) return false;
        float px = ang(o, O_POS), pz = ang(o, O_POS + 8), best = 600.0f * 600.0f;
        for (u32 i = 1; i < 2048; i++) {
            u32 q = read32(OBJ_TABLE + 4 * i);
            if ((q >> 24) != 0x80 || (q & 0x1fffff) >= 0x1ff000) continue;
            if (read32(q + 8) != 0x1772) continue;  // (Underground: +0x0c is 0x13000428 there, MOH 0x03038000)
            float dx = ang(q, O_POS) - px, dz = ang(q, O_POS + 8) - pz, d2 = dx * dx + dz * dz;
            if (d2 < best) best = d2, g = q;
        }
        if (!g) return false;
    }
    for (int i = 0; i < 3; i++) p[i] = ang(g, O_POS + 4 * i);
    if (vehicle) *vehicle = read32(g + 0x0c) == 0x13000428;
    // its heading (the barrel's way, radians: forward (sin h, cos h) in world x / z, as the player's)
    if (heading) *heading = ang(g, O_HEAD) * (6.2831853f / 4096.0f);
    static const bool log = getenv("PSXVR_GUNLOG") != nullptr;  // (development)
    if (log) logf("gun %08x on %d use %x/%x pivot %.0f %.0f %.0f heading %.1f pitch %.1f deg (player %.0f %.0f %.0f heading %.1f)", g, (int)(mounted_gun() != 0), player() ? read32(player() + 0x3a4) : 0, player() ? read32(player() + 0x3a8) : 0, p[0], p[1], p[2],
                  ang(g, O_HEAD) * 360 / 4096.0f, ang(g, O_PITCH) * 360 / 4096.0f, ang(player(), O_POS), ang(player(), O_POS + 4),
                  ang(player(), O_POS + 8), ang(player(), O_HEAD) * 360 / 4096.0f);
    return true;
}
bool mounted_gun_xz(float &x, float &z) {  // the gun's pivot (world units)
    u32 g = mounted_gun();
    if (!g) return false;
    x = ang(g, O_POS), z = ang(g, O_POS + 8);
    return true;
}
static bool mg_on = false;
static float mg_yaw = 0, mg_pitch = 0;
void set_mounted_aim(bool on, float yaw, float pitch_up) { mg_on = on, mg_yaw = yaw, mg_pitch = pitch_up; }
// On a fixed gun the game keeps the player at the gunner's place, 1.0 m behind the pivot along the barrel (placed by
// 0x8007ab90 .. 0x8007abf0 when the gun is got on and every frame it turns); the head, at the handles, may be 0.6 m
// from the pivot or to a side. The enemies shoot at the body, so it is put at the head (x / z; the height is the
// game's): before each frame and right after the game's placing (0x8007abf4), kept 0.4 .. 1.6 m from the pivot.
// (rel: x / z from the gun's pivot, not the world's origin - on a vehicle the VR's frame is behind the game: 4 Dec)
static bool mb_on = false, mb_rel = false;
static float mb_x = 0, mb_z = 0;
void set_mounted_body(bool on, float x, float z, bool rel) { mb_on = on, mb_x = x, mb_z = z, mb_rel = rel; }
static void mounted_body_write() {
    static const bool off = getenv("PSXVR_MG_BODY_GAME") != nullptr;
    u32 g = mounted_gun(), o = player();
    if (off || !g || !o || !mb_on) return;
    float gx = ang(g, O_POS), gz = ang(g, O_POS + 8), dx = mb_rel ? mb_x : mb_x - gx, dz = mb_rel ? mb_z : mb_z - gz;
    float d = sqrtf(dx * dx + dz * dz);
    if (d < 1) return;
    float k = std::max(0.4f * 150.0f, std::min(1.6f * 150.0f, d)) / d;
    write32(o + O_POS, (u32)(s32)lroundf((gx + dx * k) * 65536.0f));
    write32(o + O_POS + 8, (u32)(s32)lroundf((gz + dz * k) * 65536.0f));
}
static void on_mg_placed() {
    if (read32(A::MG_PLACED - 4) != A::MG_PLACED_W || M.cpu.r[17] != player()) return;  // sw v1, +z(s1); s1 = the player
    mounted_body_write();
}
static void mounted_gun_pre_frame() {
    mounted_body_write();
    u32 g = mounted_gun();
    if (!g || !mg_on) return;
    float wy = wrap2pi(mg_yaw);
    if (wy > 3.1415927f) wy -= 6.2831853f;  // the game keeps it within -2048 .. 2048
    write32(g + O_HEAD, (u32)((s32)lroundf(wy / U2R) << 16));
    u32 cam = read32(CAM_PTR), cc = ((cam >> 24) == 0x80 && (cam & 0x1fffff) < 0x1ff000) ? ctrl_block(cam) : 0;
    if (!cc) return;
    // Underground (0x8006826c): s3 = gun y + K - player y, K a halfword of the gun's kind (*(*(gun + 0x114) + 8) + 0xdc;
    // MOH: a fixed 95). The aim's y is kept within s3 - 60 .. s3 + 110 (on a vehicle's gun -15 .. +27: not here)
    s32 K = 95;
    if (u32 kd = read32(g + O_KIND); (kd >> 24) == 0x80)
        if (u32 k2 = read32(kd + 8); (k2 >> 24) == 0x80) K = (s16)read16(k2 + 0xdc);
    s32 s3 = (s16)read16(g + O_GUNY16) + K - (s16)read16(player() + O_Y16_PLAYER);
    float x = (s16)read16(cc + 0x26), z = (s16)read16(cc + 0x2e), d = sqrtf(x * x + z * z);
    if (d < 1) return;
    float dy = std::max(-60.0f, std::min(110.0f, -tanf(std::max(-1.2f, std::min(1.2f, mg_pitch))) * d));
    write32(cc + 0x28, (u32)(s32)lroundf((s3 + dy) * 65536.0f));
}

// ---------------------------------------------------------------- body, placement
static bool body_on = false;
static float body_yaw = 0, body_pitch = 0;
static bool placement = false;
static bool level_start = false;  // (a level started: take_level_start)
static s32 written_h = 0;
static bool written = false;
static float last_pos[3] = {0, 0, 0};
static bool have_last_pos = false;

// Hand grenade: the game throws it with a fixed force along the player's heading, farther the higher the player looks
// (C_PITCH). The VR throws it with the arm: start_throw gives the game the direction the hand moved in at the release
// (heading and pitch, within the game's look limit) for THROW_FRAMES frames while Fire is pressed for the first few.
// The grenade leaves ~21 frames after Fire. Its direction comes from 0x800450a8(object a0, out a1), which copies the
// object's angles (+0x228 pitch, +0x22c heading, +0x230 roll) - called for the player only when a grenade leaves:
// at 0x800450b4 (angles loaded in v0 / v1, not yet stored) the throw's pitch and heading replace them, for that call.
// Giving them to the body instead (C_PITCH) also made the game cull the level for that pitch: looking at the ground
// and throwing high, most of the floor in front vanished for the moment of the throw.
constexpr int THROW_FRAMES = 60, THROW_FIRE_FRAMES = 4;  // (Fire held 4 frames: 2 lost the stick grenade's throw)
static int throw_frames = 0;
// the game's gravity on a thrown object, world units per logic step added to its vertical speed (+O_VSPEED) each step
static float GAME_GRAVITY = 2.5f;  // (measured: +3 / +2 a step alternately; MOH 5)
static float throw_yaw = 0, throw_pitch = 0;
static bool throw_aim_pending = false;
static bool thr_body_now = false;  // the frames before the grenade leaves (pre_frame)
// 0x80080724 stores the player's pitch copy (+0x228, v0; s4 = the player) from the control block: the throw's instead
static int hand_pitch_lent = 0;  // frames the hand got the throw's pitch (logged with the throw)
static void on_hand_pitch() {
    u32 o = player();
    if (!thr_body_now || !o || M.cpu.r[20] != o) return;
    hand_pitch_lent++;
    s32 pu = (s32)lroundf(std::max(-672.0f, std::min(672.0f, throw_pitch / U2R)));
    M.cpu.r[2] = (u32)(pu << 16);
}  // the throw's aim point still to be given (on_bullet_dir)
// The grenade object moves along its own angles (+0x228 pitch, +0x22c heading) at the speed in +0x200 (16.16 world
// units per logic step of 1/25 s: the game sets 59, ~9.8 m/s, for every throw - the "fixed force"); gravity, bounces
// and walls are its own. With a speed given (m/s, the arm's throw), +0x200 takes it as the grenade is made, so it
// leaves as the arm threw it, the game doing the rest.
static float throw_speed = 0;
static bool throw_pos_on = false;
static float throw_pos[3];  // world units: where the hand let it go
// The grenade in flight, held on the simulated throw's path (fly_*): see on_throw_angles / fly_frame
static u32 fly_g = 0;
static int fly_frames = 0;
static float fly_y0 = 0, fly_vs = 0, fly_speed_set = 0;
static float fly_x0 = 0, fly_z0 = 0, fly_vh = 0;  // (fly_vh: its speed across, m/s)  // where it left (the touch is logged with the distance)  // (+0x21c: its vertical speed, see fly_frame)
// Where the grenade first touches the ground (metres from the player) for a throw at a pitch (rows: 0, 15, 30, 45
// degrees) and a speed (columns: 6, 9, 12, 16, 20, 25 m/s), measured with PSXVR_THROW_TEST from the save 083409 towards
// the house (an open road; a few points that hit something or bounced unseen are filled from their neighbours). The
// game's flight is not a real one (its gravity is about twice the real one, the grenade starts ~2 m ahead), so the
// speed that sends it as far as the simulated throw is read from here.
static const float TT_PITCH[4] = {0, 15, 30, 45};
static const float TT_SPEED[11] = {0.5f, 1, 2, 3, 4, 6, 9, 12, 16, 20, 25};
// (pitch 0: where it stops - it leaves from the hand, 0.2 m ahead; pitched up the game makes it ~2 m ahead, so nothing
// under ~3 m: short throws go at pitch 0)
static const float TT_DIST[4][11] = {{0.8f, 1.0f, 1.3f, 1.6f, 1.9f, 2.5f, 4.4f, 5.4f, 7.3f, 9.1f, 13.2f},
                                     {3.1f, 3.3f, 3.9f, 4.5f, 4.7f, 5.4f, 7.5f, 9.6f, 12.7f, 16.8f, 21.5f},
                                     {3.0f, 3.3f, 3.9f, 4.5f, 4.6f, 5.7f, 8.0f, 11.5f, 16.0f, 22.1f, 30.4f},
                                     {2.8f, 3.0f, 3.5f, 4.0f, 4.5f, 5.2f, 7.8f, 10.5f, 13.8f, 21.9f, 32.2f}};
static float tt_speed(float metres, float pd) {
    int r = std::min(2, (int)(pd / 15));
    float u = (pd - TT_PITCH[r]) / 15;
    float d[11];
    for (int c = 0; c < 11; c++) d[c] = TT_DIST[r][c] + u * (TT_DIST[r + 1][c] - TT_DIST[r][c]);
    int c = 0;
    while (c < 9 && metres > d[c + 1]) c++;
    float t = (metres - d[c]) / std::max(0.1f, d[c + 1] - d[c]);
    float s = TT_SPEED[c] + t * (TT_SPEED[c + 1] - TT_SPEED[c]);
    return std::max(0.3f, std::min(32.0f, s));
}
static float tt_min(float pd) {  // the shortest throw at that pitch
    int r = std::min(2, (int)(pd / 15));
    float u = (pd - TT_PITCH[r]) / 15;
    return TT_DIST[r][0] + u * (TT_DIST[r + 1][0] - TT_DIST[r][0]);
}
// The game's pitch and speed for a throw at the arm's pitch landing that far: the arm's pitch when the game can throw
// that short at it, else level (from the hand) at the speed that gives it.
void throw_plan(float metres, float arm_pitch, float &pitch, float &speed) {
    float pd = std::max(0.0f, std::min(45.0f, arm_pitch * 57.29578f));
    pitch = arm_pitch;
    if (metres < tt_min(pd)) pitch = 0, pd = 0;
    speed = tt_speed(metres, pd);
}
void start_throw(float yaw, float pitch_up, float speed_ms, const float *pos) {
    throw_yaw = yaw, throw_pitch = pitch_up, throw_speed = speed_ms, throw_frames = THROW_FRAMES, throw_aim_pending = true;
    throw_pos_on = pos != nullptr;
    if (pos) memcpy(throw_pos, pos, sizeof throw_pos);
}
// Each frame (post_frame): the grenade thrown with the arm follows the simulated throw - it leaves from the hand, its
// horizontal motion is the game's own (constant: the speed given times cos pitch, as the simulation's), its height is
// set to the simulation's (real gravity; the game's is about twice). The first time the game makes it touch something
// (ground, wall, door: its speed drops) it is left to the game (bounces, rolling, the explosion). At most 5 s.
static void fly_frame() {
    if (!fly_g) return;
    if (++fly_frames > 5 * (int)FRAME_HZ) { fly_g = 0; return; }
    // the game keeps the horizontal speed there (it turns the speed given into speed x cos pitch at its first step):
    // the reference is what it holds after that; a drop from it is a touch
    float sp = (s32)read32(fly_g + O_SPEED) / 65536.0f;
    if (const char *fl = getenv("PSXVR_FLYLOG")) {  // development: the grenade object each frame (from offset, words)
        int from = 0x1c0, n = 40;
        sscanf(fl, "%x,%d", &from, &n);
        std::string s;
        char b[16];
        for (int i = 0; i < n; i++) snprintf(b, sizeof b, " %x", read32(fly_g + from + 4 * i)), s += b;
        logf("fly %d pos %.0f %.0f %.0f |%s", fly_frames, ang(fly_g, O_POS), ang(fly_g, O_POS + 4), ang(fly_g, O_POS + 8), s.c_str());
    }
    if (fly_frames <= 3) { if (sp > 0) fly_speed_set = sp; }
    else if (sp < fly_speed_set * 0.9f) {
        static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
        if (log) {
            float dx = ang(fly_g, O_POS) - fly_x0, dz = ang(fly_g, O_POS + 8) - fly_z0;
            logf("grenade: touched something after %d frames, %.2f m from the hand, %.2f m under it", fly_frames,
                 sqrtf(dx * dx + dz * dz) / 150.0f, (ang(fly_g, O_POS + 4) - fly_y0) / 150.0f);
        }
        fly_g = 0;
        return;
    }
    // the time along the real flight: from how far the game has moved it (its speed across is the throw's): the height
    // is then the real path's at that distance, whenever the game moves it (it starts a step after it is made - timed
    // from its making, it fell that much early: 12 m/s level, 5.3 m instead of 5.9)
    static const bool told = getenv("PSXVR_GROUND_SNAP_OLD") != nullptr;
    float t = fly_frames / (float)FRAME_HZ;
    if (!told && fly_vh > 0.3f) {
        float dx = ang(fly_g, O_POS) - fly_x0, dz = ang(fly_g, O_POS + 8) - fly_z0;
        t = sqrtf(dx * dx + dz * dz) / 150.0f / fly_vh;
    }
    float up_m = fly_vs * t - 0.5f * 9.81f * t * t;
    write32(fly_g + O_POS + 4, (u32)(s32)lroundf((fly_y0 - up_m * 150.0f) * 65536.0f));
    // its vertical speed too (+0x21c, world units per logic step of 1/25 s, down +; the game adds its gravity to it each
    // step): left to the game it grew twice as fast as the real one, and a step of it went down that much - a low throw
    // was taken to the ground early (14 m/s level from 1.2 m: touched after 0.38 s, the real one flies 0.49 s), and at the
    // touch it bounced with the game's speed, not the real one's
    // (the game's step: speed += its gravity, 5 units, then height += speed: the speed written makes that step end on
    // the real path one step - 1/25 s - further; at the floor it bounces with about the real speed)
    float t1 = t + 1.0f / LOGIC_HZ, up1 = fly_vs * t1 - 0.5f * 9.81f * t1 * t1;
    float vy_down = -(up1 - up_m) * 150.0f - GAME_GRAVITY;
    static const bool vold = getenv("PSXVR_GROUND_SNAP_OLD") != nullptr;
    if (!vold) write32(fly_g + O_VSPEED, (u32)(s32)lroundf(vy_down * 65536.0f));
}
// A character's action (its AI script's command, 0x80057f5c(object, command): the low 12 bits of the command index the
// table of its kind, *(*(object + 0x100) + 0x78)) that its kind does not have: the game stops on its error screen (a
// red / blue gradient whose corners encode the codes, 0x8008a0d4(1, 256)) and never comes back (save
// 20261114_104405, mission 9: a soldier ~16 m away asked for 0x109, its kind has 0x104-0x108). Underground (A::ACTION,
// 0x80061380: a2 = the index - copied to s1 later -, v0 = the table, s4 = the object, s3 = the command; it prints a
// debug line and checks again before its error screen) gets the nearest index the kind has instead, logged.
static void on_missing_action() {
    if (read32(A::ACTION) != A::ACTION_W || read32(A::ACTION_ERR) != 0x24040001 ||
        read32(A::ACTION_ERR + 4) != (0x0c000000 | ((A::ERROR_SCREEN & 0x0fffffff) >> 2)))
        return;
    u32 table = M.cpu.r[2], id = M.cpu.r[6];
    if (getenv("PSXVR_ACTIONLOG")) {  // development: every action asked (object, index, the command word's top bits)
        static std::map<u64, int> seen;
        u64 k = ((u64)M.cpu.r[20] << 16) | id;
        if (seen[k]++ == 0 || id >= 0x100) {
            u32 c = M.cpu.r[19];
            logf("action: object %08x index %x type %d frame %llu ra %08x cmd@%08x %04x %04x %04x %04x", M.cpu.r[20], id,
                 (int)(s32)M.cpu.r[21], (unsigned long long)emu_frame(), M.cpu.r[31], c, read16(c), read16(c + 2), read16(c + 4),
                 read16(c + 6));
        }
    }
    // (development: PSXVR_ACTION_TEST=hex - that index taken as missing, to try this)
    static const int test = getenv("PSXVR_ACTION_TEST") ? (int)strtol(getenv("PSXVR_ACTION_TEST"), nullptr, 16) : -1;
    if ((table >> 24) != 0x80 || id >= 0x1000 || (read32(table + 4 * id) && (int)id != test)) return;
    u32 use = id;
    for (u32 d = 1; d <= 64 && use == id; d++) {
        if (id >= d && read32(table + 4 * (id - d)) && (int)(id - d) != test) use = id - d;
        else if (id + d < 0x1000 && read32(table + 4 * (id + d))) use = id + d;
    }
    logf("game: character %08x asked for action %x, which its kind does not have (the game would stop on its error "
         "screen): %x instead", M.cpu.r[20], id, use);
    if (use != id) M.cpu.r[6] = use;
}
// An object up to 48 + 16 world units (0.43 m) above the floor is put down on it (0x8006d3f0 in the routine that
// finds the floor under an object, 0x8006d258..: v0 = the allowance, a0 = how far above; a0 > v0 leaves it in the air)
// - made for walking down a step. The grenade in the simulated flight was put on the ground there: a low throw early
// (14 m/s level from 1.2 m: 0.1 s and 1.4 m short), a throw from low down at once, a lob coming down steeply hardly at
// all. While it follows the simulation it stays in the air until it is really at the floor (the game's own throws as
// they were).
static void on_ground_snap() {
    static const bool off = getenv("PSXVR_GROUND_SNAP_OLD") != nullptr;  // (development: as before, to compare)
    if (fly_g && M.cpu.r[16] == fly_g && !off) M.cpu.r[4] = 0x7fff;
}
bool throw_fire() { return throw_frames > THROW_FRAMES - THROW_FIRE_FRAMES; }
// Where it stops (metres from the player; it bounces and rolls) against the throw's pitch: measured from
// states/grenade.st with PSXVR_THROW_TEST in the two open directions (90 / 180 degrees: 0 -> 5.9 / 6.0, 20 -> 8.6,
// 40 -> 8.8 / 9.6, 59 -> 7.7), the hand placed as the game places it for that pitch (see on_hand_pitch).
static const float THROW_PITCH_DEG[] = {-59, -40, -20, 0, 10, 20, 30, 40};
static const float THROW_DIST_M[] = {1.7f, 2.4f, 3.3f, 5.95f, 7.75f, 8.6f, 9.1f, 9.2f};
constexpr int THROW_N = sizeof THROW_DIST_M / sizeof THROW_DIST_M[0];
float throw_min_m() { return THROW_DIST_M[0]; }
float throw_max_m() { return THROW_DIST_M[THROW_N - 1]; }
float throw_pitch_for(float metres) {
    if (metres <= THROW_DIST_M[0]) return THROW_PITCH_DEG[0] * 0.0174533f;
    for (int i = 0; i + 1 < THROW_N; i++)
        if (metres <= THROW_DIST_M[i + 1]) {
            float t = (metres - THROW_DIST_M[i]) / (THROW_DIST_M[i + 1] - THROW_DIST_M[i]);
            return (THROW_PITCH_DEG[i] + t * (THROW_PITCH_DEG[i + 1] - THROW_PITCH_DEG[i])) * 0.0174533f;
        }
    return THROW_PITCH_DEG[THROW_N - 1] * 0.0174533f;
}

// A level begins (the player appears after the menus, the briefing, a loading): the game turns the player to where the
// level starts it. The first frame in control the body is not written (start_pending): post_frame reports that heading
// as a placement, so the VR world is turned to face it - before, the gaze's heading of the previous level was written
// over it at once and the player started looking elsewhere than in the 2D game.
static bool start_pending = true;
void save_loaded(long mask);  // (below)
static void note_loaded();  // (the weapon in the hand seen with rounds in it this level, below)
static void want_check();   // (the weapon asked for from the belt: taken, or given up)
// The module is always on: every address is Underground's (table A at the top). (Until the port it was switched on by
// PSXVR_MOH_MODULE=1: the European MOH's addresses would have corrupted this game.)
bool module_on() { return true; }
void pre_frame() {
    if (!module_on()) return;
    u32 o = player();
    if (!o) { written = false, throw_frames = 0, start_pending = true; return; }
    mounted_gun_pre_frame();
    if (throw_frames > 0) throw_frames--;
    // the grenade's throw: it leaves from the hand, which the game places each frame from the player's pitch (the
    // weapon's matrix, 0x8008dc7c): from 12 frames after Fire until it leaves (21-24 in the headset) that copy takes the throw's
    // pitch (on_hand_pitch) - as when the player looks that way, without turning the body (whose pitch also decides
    // what is drawn: given to the body, the floor in front vanished for those frames)
    int thr_el = THROW_FRAMES - throw_frames;
    static int tb0 = getenv("PSXVR_THROW_BODY") ? atoi(getenv("PSXVR_THROW_BODY")) : 12;
    static int tb1 = getenv("PSXVR_THROW_BODY") ? atoi(strchr(getenv("PSXVR_THROW_BODY"), ',') + 1) : THROW_FRAMES;
    bool thr_body = throw_frames > 0 && thr_el >= tb0 && thr_el <= tb1;
    thr_body_now = thr_body;
    if (body_on && in_control() && !mounted_gun() && !start_pending) {
        u32 c = ctrl_block(o);
        if (!c) { written = false; return; }
        float by = body_yaw, bp = body_pitch;
        // heading: keep the game's whole turns (the value is not wrapped), set the angle within the turn
        s32 cur = (s32)read32(c + C_HEAD) >> 16;
        s32 h = (s32)lroundf(wrap2pi(by) / U2R);
        s32 d = ((h - cur) % 4096 + 4096 + 2048) % 4096 - 2048;
        written_h = cur + d;
        write32(c + C_HEAD, (u32)(written_h << 16));
        write32(c + C_TURN, 0);
        // the look pitch too (the game's own limit): the game picks what it draws, and aims, from these angles
        s32 pu = (s32)lroundf(std::max(-672.0f, std::min(672.0f, bp / U2R)));
        write32(c + C_PITCH, (u32)(pu << 16));
        written_h = h;
        written = true;
    } else {
        written = false;
    }
}

static void snd_check();
void post_frame() {
    snd_check();
    if (!module_on()) return;
    cull_report();
    fly_frame();
    impacts_frame();
    // The throw's wind-up: once Fire starts it the game counts the throw's progress (control block +0x124, one a frame
    // it draws: 2..17) and makes the grenade after 17 - 24 emulated frames after Fire for the Mk 2, 42 for the stick
    // grenade, while the VR ball leaves the hand at once. For the arm's throws the count is taken to its end as soon
    // as it starts: the grenade leaves 12 frames after the release (0.24 s), with the same speed, angle and flight
    // (PSXVR_GESTURE_TEST, both grenades). The game's own throws (no VR throw pending) keep their wind-up.
    // PSXVR_THROW_WINDUP=k: start the count at k instead (17 = straight to the end; 0 = the game's own).
    {
        static const int windup = getenv("PSXVR_THROW_WINDUP") ? atoi(getenv("PSXVR_THROW_WINDUP")) : 17;
        if (u32 c = ctrl_block(player()); c && throw_frames > 0 && windup > 0) {
            int v = (s16)read16(c + C_THROW);
            if (v >= 1 && v < windup) write16(c + C_THROW, (u16)windup);
        }
    }
    u32 o = player();
    if (!o) { have_last_pos = false; return; }
    float pos[3];
    for (int i = 0; i < 3; i++) pos[i] = (s32)read32(o + O_POS + 4 * i) / 65536.0f;
    static const bool poslog = getenv("PSXVR_POSLOG") != nullptr;
    if (poslog) {
        float ex = 0, ez = 0;
        eye_xz(ex, ez);
        logf("pos f%llu %.2f %.2f %.2f | stamped eye x2 %.0f %.0f | render %llu | ctl %d paused %u lastr %llu rolled %llu | pad lx %d ly %d rx %d ry %d", emu_frame(), pos[0], pos[1],
             pos[2], ex, ez, g_render_count, (int)in_control(), read32(A::PAUSED), (unsigned long long)last_render_frame, (unsigned long long)rolled_frame, g_pads[0].lx, g_pads[0].ly, g_pads[0].rx, g_pads[0].ry);
    }
    bool jump = have_last_pos && (fabsf(pos[0] - last_pos[0]) + fabsf(pos[2] - last_pos[2]) > 150.0f);  // > ~1 m at once
    memcpy(last_pos, pos, sizeof pos);
    have_last_pos = true;
    u32 c = ctrl_block(o);
    // Getting off a fixed gun (Square) the game puts the player back where it stood before getting on: the control
    // block's +0x1b4 / +0x1bc (x / z, 16.16), written at 0x8007aab4. In VR the hands take the handles with the player
    // up to 1.5 m behind (the room scale does not drag it there), so getting off put it back there while the head was
    // still at the handles - a jump the headset then had to hide (save 20261112_232919: three guns, switched between
    // quickly). While on the gun the place to go back to is kept at the gunner's own (the player's place on the gun,
    // 1.0 m behind the pivot, where the head is; walking, the gun's collision stops the player at 0.88 m): getting off
    // the player stays where it is. The height is the one saved (the ground; on the gun the game raises the player).
    // (With the body at the head - set_mounted_body - the place to go back to is the body's, moved out to 0.9 m from
    // the pivot when nearer: walking, the gun's collision stops the player at 0.88 m; got off inside it, the game
    // pushes the player out at once.)
    reload_frame(c);
    static const bool mg_old_off = getenv("PSXVR_MG_OLD_DISMOUNT") != nullptr;
    if (u32 g = c && !mg_old_off ? mounted_gun() : 0) {
        float x = ang(o, O_POS), z = ang(o, O_POS + 8), gx = ang(g, O_POS), gz = ang(g, O_POS + 8);
        float dx = x - gx, dz = z - gz, d = sqrtf(dx * dx + dz * dz);
        if (d > 1 && d < 0.9f * 150.0f) x = gx + dx * 0.9f * 150.0f / d, z = gz + dz * 0.9f * 150.0f / d;
        write32(c + C_BACK_X, (u32)(s32)lroundf(x * 65536.0f));
        write32(c + C_BACK_Z, (u32)(s32)lroundf(z * 65536.0f));
    }
    s32 d = c ? ((((s32)read32(c + C_HEAD) >> 16) - written_h) % 4096 + 4096 + 2048) % 4096 - 2048 : 0;
    note_loaded();
    want_check();
    // (5 Dec: killed and the level started again the player object stays - no start was seen; the health at 0 or
    // below, then the player in control with some again: a new start)
    {
        static bool dead = false;
        int h = (s16)read16(o + 0x10a);
        if (h <= 0) dead = true;
        else if (dead && in_control()) dead = false, start_pending = true;
    }
    if (start_pending && in_control()) {
        start_pending = false;
        placement = true, level_start = true;
        level_started();
        if (g_view_log) logf("placement: level start, heading %d", c ? (s32)read32(c + C_HEAD) >> 16 : 0);
        return;
    }
    // on a mounted gun the game turns the player with the gun: not a placement; nor next to one (within 4 m): getting
    // on it the game turns and moves the player a frame before the gun's flag, getting off it places the player
    // back - taken for a placement, the VR world turned (4.7 degrees, saves 201955 -> 201959). The VR keeps the world
    // still in the room there.
    float gp_[3];
    if (((written && abs(d) > 40) || jump) && !mounted_gun() && !gun_near(gp_)) {
        placement = true;
        if (g_view_log) logf("placement: heading %d (written %d) jump %d", c ? (s32)read32(c + C_HEAD) >> 16 : 0, written_h, (int)jump);
    }
}

// ---------------------------------------------------------------- the weapon held in front of the camera
// 0x8006d534 (a0 = an object) draws each object: its matrix (0x8008dc40 for the first-person player: the weapon held in
// front of the camera), then its model (0x80082aa0 at 0x8006d584). The player's model is the weapon (and the hand
// throwing a grenade): in VR the hand holds the frontend's weapon, so the points projected for it are marked with a
// made-up GTE address that the capture leaves out (g_hide_rtps_pc).
constexpr u32 PC_OBJ_MODEL = A::OBJ_MODEL, PC_OBJ_MODEL_RET = A::OBJ_MODEL_RET, GUN_MARK = 0x00000ee0;
static u32 gun_vstart = 0;
static bool gun_drawing = false;
static bool hide_gun = true;
static void on_obj_model() {
    u32 o = M.cpu.r[16];
    gun_drawing = o == player() && read32(o + 8) == 1;
    gun_vstart = g_vcount;
}
static void on_obj_model_ret() {
    if (!gun_drawing) return;
    gun_drawing = false;
    if (!hide_gun) return;
    for (u32 v = gun_vstart; v != g_vcount; v++) g_vring[v & (VRING - 1)].pc = GUN_MARK;
}

// ---------------------------------------------------------------- sky
// Outdoors the game first fills the screen with 8 shaded bands (untextured gouraud quads 512 x 32, flat on the screen,
// no 3D): a sky gradient that does not cover the VR's wider view and would end up on the HUD panel. They are left out
// and their colours, remembered per elevation (the bands are fixed on the screen: each row is a direction above or
// below the horizon given the drawn pitch), colour a dome around the eye.
static float sky_col[181][3];  // elevation -90..90 degrees
static bool sky_known[181];
static int sky_frames_without = 1000;

constexpr u32 PC_STARS = A::STARS;
static bool is_band(const CapPrim &p) {
    if (p.textured || p.kind == CapPrim::LINE || p.nv != 4) return false;
    int x0 = 99999, x1 = -99999, y0 = 99999, y1 = -99999;
    for (int i = 0; i < 4; i++) {
        if (p.v[i].has3d || p.v[i].derived) return false;
        x0 = std::min<int>(x0, p.v[i].sx - p.off_x), x1 = std::max<int>(x1, p.v[i].sx - p.off_x);
        y0 = std::min<int>(y0, p.v[i].sy - p.off_y), y1 = std::max<int>(y1, p.v[i].sy - p.off_y);
    }
    return x0 <= 0 && x1 >= 500 && y1 - y0 <= 64 && y1 - y0 >= 8;
}

static float flash_seen = 0;
float camera_flash() { return flash_seen; }
static void world_extra(const CapFrame &fr, std::vector<uint8_t> &hide, std::vector<scene::ExtraPrim> &extra) {
    // The photo's flash (28/11): the game lays a white additive quad over the whole screen (untextured, semi-transparent
    // mode 1; save 20261127_225518, R2 then Cross): left out of the HUD panel (it covered the view as a white window);
    // its strength lights the VR's world from the camera instead (camera_flash)
    flash_seen = 0;
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (p.textured || !p.semi || p.blend != 1 || p.nv != 4 || p.kind == CapPrim::LINE) continue;
        int x0 = 99999, x1 = -99999, y0 = 99999, y1 = -99999;
        for (int k = 0; k < 4; k++) {
            x0 = std::min<int>(x0, p.v[k].sx - p.off_x), x1 = std::max<int>(x1, p.v[k].sx - p.off_x);
            y0 = std::min<int>(y0, p.v[k].sy - p.off_y), y1 = std::max<int>(y1, p.v[k].sy - p.off_y);
        }
        if (x0 > 0 || y0 > 0 || x1 < fr.disp_w - 1 || y1 < fr.disp_h - 1) continue;
        hide[i] = 1;
        flash_seen = std::max(flash_seen, std::max(p.v[0].r, std::max(p.v[0].g, p.v[0].b)) / 255.0f);
    }
    // The camera's viewfinder frame (28/11): 8 black untextured polygons the game draws ~20 cm before its eye (projected
    // by 0x8008a8f0, the frontmost slot; save 20261128_205923) - in VR they hung in the world round the view. Left out:
    // the camera's screen shows the game's own picture, frame included.
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (p.textured || p.nv < 3 || p.v[0].src_pc != 0x8008a8f0u) continue;
        bool dark = true;
        for (int k = 0; k < p.nv; k++) dark &= p.v[k].r < 8 && p.v[k].g < 8 && p.v[k].b < 8;
        if (dark) hide[i] = 1;
    }
    // the characters' extra fog in VR: none unless the game draws its sky this frame (below)
    scene::set_char_fog_color(0, 0, 0);
    // where people and things stand: the player's feet under the frame's eye (y down; the eye in camera units = world
    // x 2), for the scene's "models into the floor" (set_model_pcs below)
    if (u32 o = player(); o && fr.game_cam_valid) {
        float below = (ang(o, O_POS + 4) - fr.game_cam[1] * 0.5f) / 150.0f;
        scene::set_actor_ground(below > 0.5f && below < 2.5f ? below : 0.0f);
    }
    float pitch = fr.game_cam_valid ? fr.game_cam[3] * 6.2831853f / 65536.0f : 0.0f;
    float H = (float)fr.gte_h_game, oy = fr.gte_ofy / 65536.0f;
    bool any = false;
    // (the bands are among the first primitives, or in the farthest ordering-table slot with the far objects drawn
    // before them: save 20261126_223120, a street at night, 166 primitives of node 1 first - the bands were left on
    // the HUD panel as a dark 2D window)
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (i >= 24 && p.node > 1) continue;
        if (!is_band(p)) continue;
        hide[i] = 1;
        any = true;
        for (int k = 0; k < 4; k++) {
            // the row's ray: camera y = (sy - ofy) / H (scaled by the view's y scale), elevation = pitch - atan
            float sy = (float)(p.v[k].sy - p.off_y);
            float e = pitch - atanf((sy - oy) / (H * y_scale));
            int ei = (int)lroundf(e * 57.2958f) + 90;
            if (ei < 0 || ei > 180) continue;
            sky_col[ei][0] = p.v[k].r, sky_col[ei][1] = p.v[k].g, sky_col[ei][2] = p.v[k].b;
            sky_known[ei] = true;
        }
    }
    // the fog's colour: the sky at the horizon (the sand storm's yellow; the GTE's far colour FC is greyer) - only
    // while the game draws that sky (indoors the last sky's colour would fog the characters there)
    for (int d = 0; d <= 30 && any; d++) {
        int e = sky_known[90 + d] ? 90 + d : sky_known[90 - d] ? 90 - d : -1;
        if (e < 0) continue;
        scene::set_char_fog_color(sky_col[e][0] / 255.0f, sky_col[e][1] / 255.0f, sky_col[e][2] / 255.0f);
        break;
    }
    // The bullet's glow (the shot effects' routine, page 0x02f / CLUT 0x3e7e, the 32 x 32 glow): the game draws it for
    // one frame ~1.7 m in front of its own camera, a little right of the middle (save 184147) - in the 2D picture the
    // bullet leaving its gun; the shot itself reaches the hit in that same frame, where the sparks / puffs (CLUT
    // 0x3ebe) are, at the right depth. In VR it floated before the face: it is moved onto the hand's barrel line,
    // 0.8 m past the muzzle, the same size (as the 2D: the bullet leaving the gun in the hand). Without the hand's
    // line (no VR aim) it is left out, as before. (The Medal of Honor recomp's VR mod gets these effects as in 2D
    // by having the game draw the whole scene again for each eye; here the scene is rebuilt in 3D once.)
    // Only the player's own: a glow while no bullet of the player's has just left is a soldier's muzzle flash, at its
    // place (save 213125: one upstairs, 2 m above and 3 m off, was taken for the player's and put on the gun below).
    float lo[3], ld[3];
    bool line = glow_line(fr, lo, ld);
    bool mine = player_shot_frame && emu_frame() - player_shot_frame < 8;
    for (size_t i = 0; i < fr.prims.size() && mine; i++) {
        const CapPrim &p = fr.prims[i];
        if (p.nv != 4 || (p.tpage & 0x1ff) != 0x02f || p.clut != 0x3e7e || !p.v[0].has3d || p.v[0].src_pc != A::FX_SHOT)
            continue;
        if (p.v[0].z >= 3.0f * scene::UNITS_PER_METER) continue;
        hide[i] = 1;
        if (!line) continue;
        float c[3] = {0, 0, 0};
        for (int k = 0; k < 4; k++) c[0] += p.v[k].x * 0.25f, c[1] += p.v[k].y / y_scale * 0.25f, c[2] += p.v[k].z * 0.25f;
        const float past = 0.8f * scene::UNITS_PER_METER;
        float t[3] = {lo[0] + ld[0] * past, lo[1] + ld[1] * past, lo[2] + ld[2] * past};
        scene::ExtraPrim e = {};
        e.p = p;
        for (int k = 0; k < 4; k++) {
            e.pos[k][0] = t[0] + p.v[k].x - c[0];
            e.pos[k][1] = t[1] + p.v[k].y / y_scale - c[1];
            e.pos[k][2] = t[2] + p.v[k].z - c[2];
        }
        extra.push_back(e);
    }
    // Hit puffs (hit_puff_place): to the impact they show, in 3D
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (p.nv != 4 || !p.textured || (p.tpage & 0x1ff) != 0x02f || p.clut != 0x3eff || p.v[0].has3d) continue;
        scene::ExtraPrim e = {};
        if (!hit_puff_place(fr, p, y_scale, e.pos)) continue;
        e.p = p;
        for (int c = 0; c < 4; c++) e.p.v[c].has3d = true, e.p.v[c].derived = false;
        hide[i] = 1;
        extra.push_back(e);
    }
    // The bullet in flight: a shaded line (0x80044b84 the bright head at the bullet, 0x80044c3c the dark tail ~1.2 m
    // behind; save 163257, a few frames from the gun to the hit) - in the 2D picture the bullet one sees travel. Both
    // ends are 3D; the scene does not draw lines, so it was never seen in VR. Drawn as a thin ribbon facing the eye
    // (1.2 cm across at the head, 0.4 at the tail), the line's own shading.
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (p.kind != CapPrim::LINE || p.nv < 2 || !p.v[0].has3d || !p.v[1].has3d) continue;
        if (p.v[0].src_pc != A::TRACER_HEAD && p.v[0].src_pc != A::TRACER_TAIL) continue;
        float a[3] = {p.v[0].x, p.v[0].y / y_scale, p.v[0].z}, b[3] = {p.v[1].x, p.v[1].y / y_scale, p.v[1].z};
        float ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        float m[3] = {(a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f};  // eye at the origin
        float s[3] = {ab[1] * m[2] - ab[2] * m[1], ab[2] * m[0] - ab[0] * m[2], ab[0] * m[1] - ab[1] * m[0]};
        float sl = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        if (sl < 1e-3f) continue;
        for (float &c : s) c /= sl;
        bool a_head = p.v[0].src_pc == A::TRACER_HEAD;
        float wa = (a_head ? 0.006f : 0.002f) * scene::UNITS_PER_METER, wb = (a_head ? 0.002f : 0.006f) * scene::UNITS_PER_METER;
        scene::ExtraPrim e = {};
        e.p = p;
        e.p.kind = CapPrim::QUAD;
        e.p.nv = 4;
        e.p.textured = false;
        const CapVert *src[4] = {&p.v[0], &p.v[0], &p.v[1], &p.v[1]};
        const float *end[4] = {a, a, b, b};
        float w[4] = {wa, -wa, wb, -wb};
        for (int c = 0; c < 4; c++) {
            e.p.v[c] = *src[c];
            e.p.v[c].has3d = true, e.p.v[c].derived = false;
            for (int j = 0; j < 3; j++) e.pos[c][j] = end[c][j] + s[j] * w[c];
        }
        hide[i] = 1;
        extra.push_back(e);
    }
    // Stars: 1-pixel squares around a projected point (0x80088ac4); built from the game's pixels they grow with the
    // VR's wider view (1.5 degrees across). Redrawn as small squares (~0.12 degrees) in their exact direction.
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        if (p.nv != 4 || p.textured || p.v[0].src_pc != PC_STARS) continue;
        const CapVert &v0 = p.v[0];
        if (!v0.has3d && !v0.derived) continue;
        hide[i] = 1;
        float a[3] = {v0.has3d ? v0.x : v0.ax, (v0.has3d ? v0.y : v0.ay) / y_scale, v0.has3d ? v0.z : v0.az};
        float d = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        if (d < 1) continue;
        float k = d * 0.0011f;  // half size
        // two axes across the direction
        float n[3] = {a[0] / d, a[1] / d, a[2] / d};
        float ux[3] = {n[2], 0, -n[0]};
        float ul = sqrtf(ux[0] * ux[0] + ux[2] * ux[2]);
        if (ul < 1e-3f) ux[0] = 1, ux[2] = 0, ul = 1;
        for (float &c : ux) c /= ul;
        float uy[3] = {n[1] * ux[2] - n[2] * ux[1], n[2] * ux[0] - n[0] * ux[2], n[0] * ux[1] - n[1] * ux[0]};
        scene::ExtraPrim e = {};
        e.p = p;
        e.p.kind = CapPrim::QUAD;
        static const float sgn[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int c = 0; c < 4; c++) {
            for (int j = 0; j < 3; j++) e.pos[c][j] = a[j] + (ux[j] * sgn[c][0] + uy[j] * sgn[c][1]) * k;
            e.p.v[c] = p.v[0];
            e.p.v[c].has3d = true, e.p.v[c].derived = false;
        }
        extra.push_back(e);
    }
    sky_frames_without = any ? 0 : sky_frames_without + 1;
    if (sky_frames_without > 50) return;  // indoors / no sky: no dome
    // fill unknown elevations from the nearest known ones
    float col[181][3];
    int last = -1;
    for (int e = 0; e <= 180; e++) {
        if (sky_known[e]) last = e;
        if (last >= 0) memcpy(col[e], sky_col[last], sizeof col[e]);
    }
    if (last < 0) return;
    int first = -1;
    for (int e = 180; e >= 0; e--) {
        if (sky_known[e]) first = e;
        if (!sky_known[e] && (e < 0 || first >= 0) && e < first) memcpy(col[e], sky_col[first], sizeof col[e]);
    }
    // dome: rows of 10 degrees from -90 to 90, 24 columns; positions in the frame's camera space (real y, PS1 units)
    const float R = 195.0f * scene::UNITS_PER_METER, cp = cosf(pitch), sp = sinf(pitch);
    auto put = [&](float az, float el, float out[3], CapVert &v) {
        float x = cosf(el) * sinf(az), u = sinf(el), f = cosf(el) * cosf(az);
        float f2 = f * cp + u * sp, u2 = u * cp - f * sp;
        out[0] = x * R, out[1] = -u2 * R, out[2] = f2 * R;
        int ei = std::max(0, std::min(180, (int)lroundf(el * 57.2958f) + 90));
        v.r = (u8)col[ei][0], v.g = (u8)col[ei][1], v.b = (u8)col[ei][2];
        v.has3d = true;
    };
    for (int r = -9; r < 9; r++)
        for (int c = 0; c < 24; c++) {
            scene::ExtraPrim e = {};
            e.p.kind = CapPrim::QUAD;
            e.p.nv = 4;
            e.p.gouraud = true;
            float a0 = c * 6.2831853f / 24, a1 = (c + 1) * 6.2831853f / 24;
            float e0 = r * 0.174533f, e1 = (r + 1) * 0.174533f;
            put(a0, e1, e.pos[0], e.p.v[0]);
            put(a1, e1, e.pos[1], e.p.v[1]);
            put(a0, e0, e.pos[2], e.p.v[2]);
            put(a1, e0, e.pos[3], e.p.v[3]);
            extra.push_back(e);
        }
}

// ---------------------------------------------------------------- compass
// 0x80060b14 draws the compass face: it projects three points with its own H (400) at 0x80060bf8 and builds the face's
// corners from them in 2D. With the VR's wider view (H forced smaller for the world) the face shrank and its corners,
// derived from world-centred points, were taken for a sprite in the world. The forced H is suspended for this routine
// and its points belong to the HUD.
constexpr u32 PC_COMPASS = A::COMPASS, PC_COMPASS_RET = A::COMPASS_RET, PC_COMPASS_RTPT = A::COMPASS_RTPT;
static u16 compass_saved_h = 0;
static bool in_compass = false;
static void on_compass() {
    if (!level_code()) return;
    compass_saved_h = g_gte_h_override;
    g_gte_h_override = 0;
    in_compass = true;
}
static void on_compass_ret() {
    if (!in_compass) return;
    in_compass = false;
    g_gte_h_override = compass_saved_h;
}

static void on_shot();
static void on_shot_ret();
static void on_bullet_dir();
static void on_wall_mark();  // (a bullet's mark on a wall, below)
static void on_bullet_dir_ret();
static u32 dbg_bullet = 0;  // development (PSXVR_AIMLOG): the player's last bullet object
constexpr u32 PC_BULLET_DIR = A::BULLET_DIR, PC_BULLET_DIR_RET = A::BULLET_DIR_RET;
static void on_throw_angles();  // (grenade throw, below)
// Development (PSXVR_CULLLOG=1): why the level's triangles are dropped by the game's test 0x80011214 - GTE error, facing
// away (screen winding), too near, too far, off the screen - and by the near-triangle cutter's piece drop (0x80010ac8);
// split by whether a vertex is within 80 units of the camera (pgxp). Printed each frame by post_frame.
static int cull_n[6][2];
static int cull_near() {
    if (!g_pgxp) return 0;
    for (int i = 0; i < 3; i++)
        if (vid_valid(g_sxy_vid[i]) && vid_get(g_sxy_vid[i]).z < 80) return 1;
    return 0;
}
// Level triangles with a vertex near or behind the camera (z < 80 units: the GTE divide saturates under H/2, behind it
// the point mirrors): their screen points mean nothing, so the game's facing test (screen winding, 0x800112dc) and
// off-screen test (common outcode, 0x80011484) drop some that face the camera and are in view - holes near the
// player (in the original game too). For those only, the facing is taken from the camera-space vertices (pgxp:
// agrees with the screen winding on 99% of the clear cases) and the off-screen test is left to the 3D view.
// PSXVR_NEARFIX=0 off, 1 facing only (default), 2 off-screen only, 3 both. The off-screen part let through polygons
// that came out as dark slivers on the ground (save 215457): off by default.
static int near_fix() {
    static int v = getenv("PSXVR_NEARFIX") ? atoi(getenv("PSXVR_NEARFIX")) : 1;
    return v;
}
static int face_sign = 0;
static bool tri_near = false;
// Underground's triangle test (A::TRI_TEST, 0x80011424) starts with the polygon's flags in s6: 0x2000 = no facing test,
// 0x8000 = the screen points swapped, 0x4000 = facing flipped. At A::TRI_FACING_DONE (0x800114b4, after both ways) t3 is
// the game's decision (1 = kept), the GTE's MAC0 still the NCLIP of the three points.
static u32 tri_flags = 0;
static void on_tri_test() { tri_near = false, tri_flags = M.cpu.r[22]; }
static void on_tri_facing() {
    if (!g_pgxp || !near_fix() || (tri_flags & 0x2000)) return;
    const Vert3 *v[3];
    for (int i = 0; i < 3; i++) {
        if (!vid_valid(g_sxy_vid[i])) return;
        v[i] = &vid_get(g_sxy_vid[i]);
    }
    float e1[3] = {v[1]->x - v[0]->x, v[1]->y - v[0]->y, v[1]->z - v[0]->z};
    float e2[3] = {v[2]->x - v[0]->x, v[2]->y - v[0]->y, v[2]->z - v[0]->z};
    float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    float f = n[0] * v[0]->x + n[1] * v[0]->y + n[2] * v[0]->z;
    s32 mac0 = (s32)M.gte.data[24];
    float zmin = std::min(v[0]->z, std::min(v[1]->z, v[2]->z)), zmax = std::max(v[0]->z, std::max(v[1]->z, v[2]->z));
    if (zmin >= 80) {  // the screen winding is right here: learn which 3D sign it means
        if (mac0 != 0 && f != 0) face_sign = (mac0 > 0) == (f > 0) ? 1 : -1;
        return;
    }
    if (zmax < 16 || !face_sign || f == 0) return;  // all behind the camera: not seen
    bool front = (f > 0) == (face_sign > 0);
    if (!front) return;
    tri_near = true;
    if ((near_fix() & 1) && !(tri_flags & 0x4000) && M.cpu.r[11] == 0) M.cpu.r[11] = 1;
}
static void on_cull_flag() { if (M.cpu.r[14]) cull_n[0][cull_near()]++; }
static void on_cull_back() { if ((s32)M.cpu.r[24] <= 0) cull_n[1][cull_near()]++; }
static void on_cull_nearz() { cull_n[2][cull_near()]++; }
static void on_cull_far() { cull_n[3][cull_near()]++; }
static void on_cull_off() { cull_n[4][cull_near()]++; }
static void on_cull_piece() { cull_n[5][cull_near()]++; }
static void cull_report() {
    static const bool log = getenv("PSXVR_CULLLOG") != nullptr;
    if (!log) return;
    int tot = 0;
    for (auto &c : cull_n) tot += c[0] + c[1];
    if (tot)
        logf("cull f%llu: gte %d/%d back %d/%d nearz %d/%d far %d/%d offscreen %d/%d piece %d/%d (far from / near the camera)",
             emu_frame(), cull_n[0][0], cull_n[0][1], cull_n[1][0], cull_n[1][1], cull_n[2][0], cull_n[2][1], cull_n[3][0],
             cull_n[3][1], cull_n[4][0], cull_n[4][1], cull_n[5][0], cull_n[5][1]);
    memset(cull_n, 0, sizeof cull_n);
}
// The level's primitives (0x80010b60, called at 0x8008c5a4 with a0 = the packet buffer pointer, a1 = its end) stop
// when the buffer is nearly full (fewer than 640 bytes left: 0x80010c60 / 0x80010d40). The game's buffer is 72000
// bytes for the whole frame, sized for its own narrow view: the VR's wide view takes in several times more of the
// level, the buffer ran out and the rest was not drawn - whole floors and walls missing (mission 2, black wedges in the
// game's picture too). The level is now built in the extra memory (psx XRAM: 512 KB per frame, two alternating like
// the game's own), the game's pointer handed back untouched for the rest of the frame.
static u32 world_saved_ptr = 0, world_cur = 0, world_end = 0;
static bool world_redirected = false;
// After a save is loaded (29/11): which half the game was filling is not in the save (only here), and the frame in
// progress has already linked primitives of its half into its ordering table. Going on in a half chosen from this
// side's own count overwrote them: the GPU's list closed on itself ("GPU DMA list loop") and the game stood still -
// the save of 21:14:29 loaded at the start (its title, its logo), every time. So the rest of that frame keeps the
// game's own buffer (its pointer is in the save, never moved by the extra memory); the halves take turns again from
// the next frame (the frame of the save sent by then: nothing of it is written over).
static unsigned long long world_frame = ~0ull;
static int world_skip = 0;
static void on_world_call() {
    if (read32(A::WORLD_CALL) != A::WORLD_CALL_W || !g_xram_on) return;  // jal WORLD (overlay code)
    // it is called several times a frame (one per part of the level in view): each frame takes the other half, the
    // calls of one frame one after the other in it
    static int half = 0;
    unsigned long long &frame = world_frame;
    if (frame != g_render_count && world_skip > 0) frame = g_render_count, world_skip--;
    if (world_skip > 0) return;  // (the frame of a save just loaded: the game's own buffer)
    if (frame != g_render_count) {
        frame = g_render_count, half ^= 1;
        world_cur = 0x80000000u | (XRAM_BASE + half * (XRAM_SIZE / 2));
        world_end = world_cur + XRAM_SIZE / 2 - 64;
    }
    world_saved_ptr = M.cpu.r[4], world_redirected = true;
    M.cpu.r[4] = world_cur, M.cpu.r[5] = world_end;
}
static void on_world_done() {  // 0x8008c5ac: jal 0x80053db4 (the new pointer v0 -> the game's), v0 = where it ended
    if (!world_redirected) return;
    world_redirected = false;
    static const bool log = getenv("PSXVR_WORLDBUF") != nullptr;
    if (log) logf("level primitives: %u bytes so far this frame", (M.cpu.r[2] - (0x80000000u | XRAM_BASE)) & 0x7ffff);
    if (M.cpu.r[2] > world_cur && M.cpu.r[2] <= world_end) world_cur = (M.cpu.r[2] + 3) & ~3u;
    M.cpu.r[2] = world_saved_ptr;
}
// Effects drawn as small textured squares - the flames of fires (0x80074640..0x8007496c), the bullet's glow and the
// sparks / puffs where it hits (0x8006e7a0..0x8006ea08): the game projects three points (GTE, the screen points kept
// at +44/+48/+52 of a work block) and builds the square's corners from them with plain arithmetic on the screen, so
// the corners carried no 3D position: the VR left them on the flat HUD panel (no flames on the fires, the hits'
// sparks out of place). Once the corners are written (the primitive's corners at +8/+16/+24/+32) each is given the 3D
// point the same combination of the three projected points makes (vertex tracking): drawn in the world.
static void fx_place(u32 pts, u32 prim) {
    static const bool fxlog = getenv("PSXVR_FXLOG") != nullptr;  // (development: why a flame was not placed)
    if (!g_pgxp) return;
    const Vert3 *P[3];
    float S[3][2];
    for (int k = 0; k < 3; k++) {
        u32 a = pts + 4 * k, v = read32(a), vid = shadow_vid(a, v);
        if (!vid_valid(vid) || (vid & VID_DERIVED)) {
            if (fxlog) logf("fx %08x: point %d no 3D (vid %08x)", prim, k, vid);
            return;
        }
        P[k] = &vid_get(vid);
        if (P[k]->kind != 1) {
            if (fxlog) logf("fx %08x: point %d kind %d", prim, k, P[k]->kind);
            return;
        }
        S[k][0] = (float)(s16)(v & 0xffff), S[k][1] = (float)(s16)(v >> 16);
    }
    float e1[2] = {S[1][0] - S[0][0], S[1][1] - S[0][1]}, e2[2] = {S[2][0] - S[0][0], S[2][1] - S[0][1]};
    float det = e1[0] * e2[1] - e1[1] * e2[0];
    // two independent points: the corners are combinations of both; else (the flames: the centre and one corner
    // offset, the third point the same) a square facing the camera: x from the first offset's x, y from its y
    bool two = fabsf(det) >= 0.5f;
    if (fxlog) logf("fx %08x: points (%.0f %.0f) (%.0f %.0f) (%.0f %.0f) det %.1f", prim, S[0][0], S[0][1], S[1][0], S[1][1], S[2][0], S[2][1], det);
    if (!two && (fabsf(e1[0]) < 1 || fabsf(e1[1]) < 1)) return;
    float out[4][3];
    for (int c = 0; c < 4; c++) {
        u32 v = read32(prim + 8 + 8 * c);
        float d[2] = {(float)(s16)(v & 0xffff) - S[0][0], (float)(s16)(v >> 16) - S[0][1]};
        if (two) {
            float ka = (d[0] * e2[1] - d[1] * e2[0]) / det, kb = (e1[0] * d[1] - e1[1] * d[0]) / det;
            if (fabsf(ka) > 8 || fabsf(kb) > 8) return;  // not built from these points (a branch that wrote no corners)
            for (int j = 0; j < 3; j++) {
                const float p0 = (&P[0]->x)[j];
                out[c][j] = p0 + ka * ((&P[1]->x)[j] - p0) + kb * ((&P[2]->x)[j] - p0);
            }
        } else {
            float kx = d[0] / e1[0], ky = d[1] / e1[1];
            if (fabsf(kx) > 8 || fabsf(ky) > 8) return;
            out[c][0] = P[0]->x + kx * (P[1]->x - P[0]->x);
            out[c][1] = P[0]->y + ky * (P[1]->y - P[0]->y);
            out[c][2] = P[0]->z;
        }
    }
    for (int c = 0; c < 4; c++) {
        u32 a = prim + 8 + 8 * c, v = read32(a);
        pgxp_store(a, v, vid_new(out[c][0], out[c][1], out[c][2], 1, (s16)(v & 0xffff), (s16)(v >> 16)));
    }
}
static void on_fx_shot() {  // 0x8006ea08: s1 = the work block, s2 = the primitive
    if (read32(A::FX_SHOT) == A::FX_SHOT_W) fx_place(M.cpu.r[17] + 44, M.cpu.r[18]);
}
static void on_fx_fire() {  // Underground 0x800823c8 (addiu t0, t0, 40): s0 = the work block, t0 = the primitive + 34
    if (read32(A::FX_FIRE) == A::FX_FIRE_W) fx_place(M.cpu.r[16] + 44, M.cpu.r[8] - 34);
}
// The fires a bottle bomb leaves (0x80049730, up to 10 per fire: 6 Dec, save 20261206_094611 - the flames shown on the
// flat panel, out of place): each flame's point is projected (RTPS, its screen point kept at sp+24) and the square
// built round it on screen, +-v1 pixels (v1 from its depth and age), corners at a2+2/+10/+18/+26 (the primitive at
// a2-6). Once written (0x80049a78) each corner is given the 3D point at the flame's depth: a square facing the camera,
// its size the game's own (the offsets in the game's H).
constexpr u32 FX_MOLOTOV = 0x80049a78, FX_MOLOTOV_W = 0x16800005;
static void on_fx_molotov() {
    if (!g_pgxp || read32(FX_MOLOTOV) != FX_MOLOTOV_W) return;
    const u32 sp = M.cpu.r[29], a = sp + 24, v = read32(a), vid = shadow_vid(a, v);
    static const bool fxlog = getenv("PSXVR_FXLOG") != nullptr;
    if (!vid_valid(vid) || (vid & VID_DERIVED)) {
        if (fxlog) logf("fx molotov: no 3D point (%08x)", vid);
        return;
    }
    const Vert3 &P = vid_get(vid);
    if (P.kind != 1 || P.z < 1) return;
    const float H = std::max(1.0f, (float)(u16)M.gte.ctrl[26]);
    const float sx = (float)(s16)(v & 0xffff), sy = (float)(s16)(v >> 16), k = P.z / H;
    const u32 prim = M.cpu.r[6] - 6;
    for (int c = 0; c < 4; c++) {
        u32 ca = prim + 8 + 8 * c, cv = read32(ca);
        float dx = (float)(s16)(cv & 0xffff) - sx, dy = (float)(s16)(cv >> 16) - sy;
        if (fabsf(dx) > 400 || fabsf(dy) > 400) return;
        pgxp_store(ca, cv, vid_new(P.x + dx * k, P.y + dy * k, P.z, 1, (s16)(cv & 0xffff), (s16)(cv >> 16)));
    }
    if (fxlog) logf("fx molotov: placed at %.0f %.0f %.0f", P.x, P.y, P.z);
}
constexpr u32 PC_SHOT = A::SHOT, PC_SHOT_RET = A::SHOT_RET;
// The level's triangle test (0x80011214) drops a triangle whose depth (t7 = (3 max + min) / 16 of its vertices' SZ,
// its ordering-table slot, kept at s3 + 0x3a8) is 2048 or more (0x80011388: srl 2, sltiu 512): a depth along the view,
// not a distance - looking straight at the end of a valley it was black, with the head turned a little the same place
// lay at the side, nearer along the view, and showed (saves 20261113_144502 / 144508: 318 / 185 triangles dropped as
// far). The parts' reach (+0x40) is already doubled (on_vis_call); here a triangle up to PSXVR_TRI_FAR times the
// limit is kept in the last slot (2047) instead: the VR scene places it by its own 3D points (the slot only orders
// surfaces in one slot), the PS1's depth cueing still darkens it. Off by default (1): those triangles were wholly black
// in the fog anyway, and ~350 more of them in the frame (save 20261113_150201, the first played with it on: the VR
// showed a 2D picture - not shown to be the cause).
[[maybe_unused]] static void on_tri_far() {
    static const float k = getenv("PSXVR_TRI_FAR") ? (float)atof(getenv("PSXVR_TRI_FAR")) : 1.0f;
    u32 t7 = M.cpu.r[15];
    if (t7 < 2048 || k <= 1 || t7 >= (u32)(2048 * k)) return;
    if (read32(0x8001138c) != 0x2f180200) return;  // sltiu t8, t8, 512
    M.cpu.r[15] = 2047;
    write32(M.cpu.r[19] + 0x3a8, 2047);
}
// The level's fog: the game darkens each vertex of a level triangle towards the night colour (DPCS) by (SZ - start) x 2
// / 4096, start = *(k1 + 0xcc), over its depth along the view (two copies: 0x80010ef4 / 0x80012a3c; the SZ at s3 + 26 /
// 34 / 42, the screen points at s3 + 44 / 48 / 52). With the VR's wide view a place at the side lies much nearer along
// the view than its distance: looking straight at the end of a valley it was black, with the head turned ~45 degrees
// the same place showed from the corner of the eye (saves 20261113_144502 / 144508); in the headset what was ahead
// showed less far than at the side, enemies shot before they were seen. The fog is given the distance from the eye
// (the depth over the cosine of the angle off the view's axis, from the screen point and the projection's H) times
// PSXVR_FOG_DIST (0.7 = cos 46 degrees: ahead as far as was seen 46 degrees aside; the same everywhere). Off by default
// (0 = the game's own): what was missing far away were the soldiers (the GTE's depth cueing, gte.cpp), and the game's
// own fading looked better in the headset.
static float fog_k() {
    static const float k = getenv("PSXVR_FOG_DIST") ? (float)atof(getenv("PSXVR_FOG_DIST")) : 0.0f;
    return k;
}
static u32 fog_depth(int i) {
    u32 s3 = M.cpu.r[19];
    float z = read16(s3 + 26 + 8 * i);
    u32 sxy = read32(s3 + 44 + 4 * i);
    float h = g_gte_h_override ? g_gte_h_override : (u16)M.gte.ctrl[26];
    if (h < 1) return (u32)z;
    float dx = ((s16)(sxy & 0xffff) - M.gte.ctrl[24] / 65536.0f) / h, dy = ((s16)(sxy >> 16) - M.gte.ctrl[25] / 65536.0f) / h;
    float r = z * sqrtf(1 + dx * dx + dy * dy) * fog_k();
    return (u32)std::min(65535.0f, r);
}
// ---------------------------------------------------------------- getting on a fixed gun only with the hands
// Touching a fixed gun (object type 0x1772), 0x8007c7c0 puts the player on it (control block +0 |= 0x4000, at
// 0x8007c904) when 0x80075998(pad, 5) says Square is held (the call at 0x8007c880, its answer tested at 0x8007c888).
// In VR Square is also the reload button (X): only the Square the frontend sends for both hands squeezed on the gun's
// back gets the player on it; X near a gun just reloads.
constexpr u32 PC_MOUNT_SQUARE = A::MOUNT_SQUARE;
static bool sq_hands = false;
void square_from_hands(bool on) { sq_hands = on; }
static void on_mount_square() {  // beq v0, zero (v0 = Square held)
    static const bool any = getenv("PSXVR_SQUARE_MOUNTS") != nullptr;  // (testing: any Square, as the game)
    if (read32(M.cpu.pc) != A::MOUNT_SQUARE_W || sq_hands || any) return;
    M.cpu.r[2] = 0;
}

static void on_fog_enter() {  // sltu t8, t7 (start), t8 (the slot x 4): fogged at all
    if (fog_k() <= 0 || M.cpu.r[24] == 0 || read32(M.cpu.pc) != 0x01f8c02b) return;
    u32 m = std::max(fog_depth(0), std::max(fog_depth(1), fog_depth(2)));
    M.cpu.r[24] = m;
}
static void on_fog_depths() {  // subu t9, t9, t7: the three SZ in t9, t0, v1
    if (fog_k() <= 0 || read32(M.cpu.pc) != 0x032fc823) return;
    M.cpu.r[25] = fog_depth(0), M.cpu.r[8] = fog_depth(1), M.cpu.r[3] = fog_depth(2);
}

static void on_auto_reload();  // (the automatic reload skipped: manual reload, below)
static void on_switch_reload();  // (the reload on raising a weapon skipped: the weapons reloaded by hand, below)
static void on_next_slot();      // (the next weapon's choice: the grenades left to the belt, below)
static void on_switch_none();    // (a change asked for from the belt that found no next slot, below)
constexpr u32 NEXT_SLOT_TEST = 0x80088b38, NEXT_SLOT_TEST_W = 0x10480003;  // (see on_next_slot)
static void on_square_reload();
void install_capture_hooks() {
    if (!module_on()) return;
    cpu_add_hook(PC_SHOT, on_shot);
    cpu_add_hook(PC_SHOT_RET, on_shot_ret);
    cpu_add_hook(PC_BULLET_DIR, on_bullet_dir);
    cpu_add_hook(A::WALL_MARK, on_wall_mark);
    cpu_add_hook(A::THROW_ANGLES, on_throw_angles);
    cpu_add_hook(A::GROUND_SNAP, on_ground_snap);
    cpu_add_hook(A::ACTION, on_missing_action);
    cpu_add_hook(A::HAND_PITCH, on_hand_pitch);
    if (!getenv("PSXVR_FX_FLAT")) cpu_add_hook(A::FX_SHOT, on_fx_shot), cpu_add_hook(A::FX_FIRE, on_fx_fire);
    if (!getenv("PSXVR_FX_FLAT")) cpu_add_hook(FX_MOLOTOV, on_fx_molotov);
    if (!getenv("PSXVR_WORLDBUF_GAME")) {  // development: the game's own buffer
        g_xram_on = true;
        cpu_add_hook(A::WORLD_CALL, on_world_call);
        cpu_add_hook(A::WORLD_DONE, on_world_done);
    }
    if (!getenv("PSXVR_MG_VIS_GAME")) cpu_add_hook(A::VIS_CALL, on_vis_call), cpu_add_hook(A::VIS_DONE, on_vis_done);
    cpu_add_hook(A::MG_PLACED, on_mg_placed);
    cpu_add_hook(A::TRI_TEST, on_tri_test);
    cpu_add_hook(A::TRI_FACING_DONE, on_tri_facing);
    // (MOH's off-screen test, far triangles' drop, fog and the cull counters are not ported: Underground keeps far
    // triangles itself - in its last slot, 0x80011598 sltiu 509 - and the fog change was off in MOH too; the near
    // fix's off-screen part, PSXVR_NEARFIX 2 / 3, was off by default)
    cpu_add_hook(PC_MOUNT_SQUARE, on_mount_square);
    cpu_add_hook(A::AUTO_RELOAD, on_auto_reload);
    cpu_add_hook(A::SQUARE_RELOAD, on_square_reload);
    cpu_add_hook(A::SWITCH_RELOAD, on_switch_reload);
    cpu_add_hook(NEXT_SLOT_TEST, on_next_slot);
    cpu_add_hook(0x800891f0, on_switch_none);
    if (getenv("PSXVR_KONLOG"))  // (development: every sound started - voice, sample, its length - logged)
        g_spu_kon_filter = [](int voice, u32 start) {
            std::vector<s16> pcm;
            spu_decode_sample(start, pcm);
            u16 r[8];
            spu_voice_regs(voice, r);
            logf("frame %llu: sound %05x voice %d, %u samples, pitch %04x, volumes %04x %04x", emu_frame(), start, voice,
                 (unsigned)pcm.size(), r[2], r[0], r[1]);
            if (getenv("PSXVR_KONDUMP")) {  // each one as raw 16-bit mono (work/sounds/<start>.raw)
                char path[64];
                snprintf(path, sizeof path, "work/sounds/%05x.raw", start);
                if (FILE *f = fopen(path, "wb")) fwrite(pcm.data(), 2, pcm.size(), f), fclose(f);
            }
            return true;
        };
    if (getenv("PSXVR_RELOADLOG"))  // (development: who calls the reload, 0x800494c4)
        cpu_add_hook(0x800494c4, [] { logf("frame %llu: reload called from 0x%08x (a1 %u)", emu_frame(), M.cpu.r[31], M.cpu.r[5]); });
    (void)on_fog_enter, (void)on_fog_depths;
    (void)on_cull_flag, (void)on_cull_back, (void)on_cull_nearz, (void)on_cull_far, (void)on_cull_off, (void)on_cull_piece;
    cpu_add_hook(PC_BULLET_DIR_RET, on_bullet_dir_ret);
    cpu_add_hook(PC_COMPASS, on_compass);
    cpu_add_hook(PC_COMPASS_RET, on_compass_ret);
    g_hud_rtps_pc[0] = PC_COMPASS_RTPT;
    scene::set_world_extra(world_extra);
    // The routines that transform things and people (not the level): weapons and ammunition on the ground (0x80080fbc),
    // the soldiers and other models. The PS1 draws them over the floor whole; in VR (depth) the part under the floor
    // vanished - the guns left by the dead lay half sunk. The scene pulls such points to the floor's surface.
    // (MOH 0x80080fbc, 0x80081580, 0x800815d8, 0x8008167c; MOH's 0x8008246c has no counterpart there: see README)
    static const uint32_t MODEL_PCS[] = {0x800903f0, 0x8009096c, 0x800909c8, 0x80090a6c};
    scene::set_model_pcs(MODEL_PCS, sizeof MODEL_PCS / sizeof MODEL_PCS[0]);
    // the characters' extra fog also on what they carry (27/11, in the sand storm the rifle and the gas mask stayed
    // dark: drawn by 0x80014d18 / 0x80015110, save 20261127_212423)
    // ... and on the level's objects drawn as models (the gate far down the street, save 20261127_220131: 0x80014b9c /
    // 0x800148b8, lit points - the level's own polygons get the game's fog in their palettes, these stood out)
    static const uint32_t FOG_PCS[] = {0x80014d18, 0x80015110, 0x80014b9c, 0x800148b8};
    scene::set_fog_pcs(FOG_PCS, sizeof FOG_PCS / sizeof FOG_PCS[0]);
    // no VR haze: the game already darkens far polygons itself (depth cueing towards its night colour)
    scene::set_fog(0, 0);
    cpu_add_hook(PC_OBJ_MODEL, on_obj_model);
    cpu_add_hook(PC_OBJ_MODEL_RET, on_obj_model_ret);
    g_hide_rtps_pc[0] = GUN_MARK;
    // Underground: 512 x 240 picture, the world projected around 256,120 (H 400; MOH, PAL 512 x 256: 256,128)
    g_world_ofx = 256 << 16;
    g_world_ofy = 120 << 16;
    cpu_add_hook(PC_RENDER, on_render);
    cpu_add_hook(PC_LOOKAT, on_lookat);
    cpu_add_hook(PC_LOOKAT_RET, on_lookat_ret);
    cpu_add_hook(PC_WORLD, on_world);
}

// development (headless): PSXVR_HEAD_TEST=deg_per_frame turns the view and the body like a head looking round (and up
// / down +-35 degrees)
void headless_frame(int f) {
    if (!module_on()) return;
    // development: PSXVR_SPAWN_SWEEP=half_size,step,frames[,type_hex] - the player is moved over a grid round where it
    // starts (world units), a point every `frames` frames, until the game makes an object of that type (default
    // 0x1772, the fixed machine gun): its place and the frame are logged (to make a save next to it)
    // development: PSXVR_TELEPORT=x,z,frame - the player put there (world units) at that frame (to make saves)
    // development: PSXVR_MAG_TEST=out_frame,in_frame,rounds - the magazine taken out / put back by hand (logged)
    // development: PSXVR_XB_TEST=shot_frame,wind_frame - the frontend's calls for a Big Joe 5 shot sent at shot_frame and
    // its windlass turned an eighth every 4 frames from wind_frame (32 times)
    if (const char *xt = getenv("PSXVR_XB_TEST")) {
        int fs = 0, fw = 0;
        sscanf(xt, "%d,%d", &fs, &fw);
        if (f == fs) weapon_fired();
        if (f >= fw && f < fw + 128 && (f - fw) % 4 == 0) crossbow_wound(1), logf("xbtest: wound an eighth at frame %d", f);
    }
    // development: PSXVR_POKE8=addr_hex:value:frame - a byte written at that frame
    if (const char *pk = getenv("PSXVR_POKE8")) {
        unsigned ad = 0, v = 0;
        int fr = 0;
        if (sscanf(pk, "%x:%u:%d", &ad, &v, &fr) == 3 && f == fr) write8(ad, (u8)v), logf("poke %08x = %u", ad, v);
    }
    if (const char *mt = getenv("PSXVR_MAG_TEST")) {
        int fo = 0, fi = 0, n = 0;
        sscanf(mt, "%d,%d,%d", &fo, &fi, &n);
        if (f == fo) { int m = weapon_mag_out(); logf("magtest out: %d rounds -> mag %d reserve %d", m, weapon_mag(), weapon_reserve()); }
        if (f == fi) { weapon_mag_in(n); logf("magtest in %d: mag %d reserve %d", n, weapon_mag(), weapon_reserve()); }
        if (f == fo - 1 || f == fi + 60) logf("magtest frame %d: mag %d reserve %d", f, weapon_mag(), weapon_reserve());
    }
    if (const char *tp = getenv("PSXVR_TELEPORT")) {
        float x = 0, z = 0;
        int at = 0;
        sscanf(tp, "%f,%f,%d", &x, &z, &at);
        if (u32 o = player(); o && f == at) {
            write32(o + O_POS, (u32)(s32)lroundf(x * 65536.0f));
            write32(o + O_POS + 8, (u32)(s32)lroundf(z * 65536.0f));
        }
    }
    if (const char *sw = getenv("PSXVR_SPAWN_SWEEP")) {
        static float half = 20000, step = 1500, x0 = 0, z0 = 0;
        static int per = 20, type = 0x1772, k = -1;
        static bool done = false;
        u32 o = player();
        if (!done && o) {
            if (k < 0) {
                sscanf(sw, "%f,%f,%d,%x", &half, &step, &per, &type);
                x0 = ang(o, O_POS), z0 = ang(o, O_POS + 8), k = 0;
            }
            for (u32 i = 1; i < 1024; i++) {
                u32 q = read32(OBJ_TABLE + 4 * i);
                if ((q >> 24) != 0x80 || (q & 0x1fffff) >= 0x1ff000 || (q & 3)) continue;
                if ((int)read32(q + 8) != type) continue;
                static std::map<u32, int> seen;
                if (seen[q]++) continue;
                logf("sweep: frame %d: object %08x (index %u) type %x +0c %08x at %.0f %.0f %.0f heading %.0f (player at %.0f %.0f %.0f)", f,
                     q, i, type, read32(q + 0xc), ang(q, O_POS), ang(q, O_POS + 4), ang(q, O_POS + 8), ang(q, O_HEAD), ang(o, O_POS),
                     ang(o, O_POS + 4), ang(o, O_POS + 8));
                if (getenv("PSXVR_SWEEP_STOP")) done = true;
            }
            int n = (int)(2 * half / step) + 1;
            if (!done && f % per == 0 && k < n * n) {
                float x = x0 - half + step * (k % n), z = z0 - half + step * (k / n);
                write32(o + O_POS, (u32)(s32)lroundf(x * 65536.0f));
                write32(o + O_POS + 8, (u32)(s32)lroundf(z * 65536.0f));
                k++;
            }
        }
    }
    // development: PSXVR_FXLOG=1 - the shot effects in each new capture (glow 0x3e7e, sparks 0x3ebe, puffs 0x3eff,
    // tracer lines): where they are in the frame's camera (metres; y down) and the player's eye
    if (getenv("PSXVR_FXLOG") && g_capture) {
        static u64 seen = ~0ull;
        const CapFrame &fr = g_cap_done;
        if (fr.number != seen) {
            seen = fr.number;
            for (const CapPrim &p : fr.prims) {
                bool fx = (p.tpage & 0x1ff) == 0x02f && (p.clut == 0x3e7e || p.clut == 0x3ebe || p.clut == 0x3eff);
                bool tr = p.kind == CapPrim::LINE && p.nv >= 2 && (p.v[0].src_pc == A::TRACER_HEAD || p.v[0].src_pc == A::TRACER_TAIL);
                if (!fx && !tr) continue;
                float c[3] = {0, 0, 0};
                for (int k = 0; k < p.nv; k++) c[0] += p.v[k].x / p.nv, c[1] += p.v[k].y / p.nv, c[2] += p.v[k].z / p.nv;
                const float U = scene::UNITS_PER_METER;
                logf("fx f%d: %s clut %04x 3d %d src %08x cam %.2f %.2f %.2f m (dist %.2f) scr %d,%d", f, tr ? "line" : "quad", p.clut,
                     (int)p.v[0].has3d, p.v[0].src_pc, c[0] / U, c[1] / U, c[2] / U,
                     sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]) / U, p.v[0].sx - p.off_x, p.v[0].sy - p.off_y);
            }
        }
    }
    // development: PSXVR_AIMLOG=1 - the player's last bullet (its object, from on_bullet_dir) frame by frame
    if (getenv("PSXVR_AIMLOG") && dbg_bullet) {
        u32 b = dbg_bullet;
        logf("frame %d: bullet %08x pos %.0f %.0f %.0f p %.1f h %.1f +14 %08x +200 %d", f, b, ang(b, O_POS), ang(b, O_POS + 4),
             ang(b, O_POS + 8), ang(b, O_PITCH), ang(b, O_HEAD), read32(b + 0x14), (s32)read32(b + O_SPEED));
    }
    // development: PSXVR_WPNLOG=1 - the weapon type byte (control block +0x55) and the fixed-gun state, when they change
    if (getenv("PSXVR_WPNLOG")) {
        static int last = -1;
        u32 c = ctrl_block(player());
        int t = c ? read8(c + C_TYPE) | (mounted_gun() ? 0x1000 : 0) : -2;
        if (t != last) {
            float gp[3];
            bool gn = gun_near(gp);
            logf("frame %d: weapon type %d%s; gun near %d at %.0f %.0f %.0f", f, t & 0xfff, (t & 0x1000) ? " (on a fixed gun)" : "", gn,
                 gp[0], gp[1], gp[2]);
            if (c) {  // (the control block's bytes round the weapon's: slot, type, the reserves and magazines)
                char hx[200]; int n = 0;
                for (int i = 0x50; i < 0x80 && n < 190; i++) n += snprintf(hx + n, sizeof hx - n, "%02x", read8(c + i));
                logf("  ctrl +0x50..0x7f %s; +0x1d4 %08x", hx, read32(c + 0x1d4));
            }
            last = t;
        }
    }
    // development: PSXVR_FPSLOG=1 - the game's drawn frames per second of emulated time (every 100 frames)
    static const bool fps_log = getenv("PSXVR_FPSLOG") != nullptr;
    static unsigned long long fps_r0 = 0;
    if (fps_log && f % 100 == 99) logf("frames %d: the game drew %.1f per second", f, (g_render_count - fps_r0) * FRAME_HZ / 100.0f), fps_r0 = g_render_count;
    if (const char *t = getenv("PSXVR_HEAD_TEST")) {
        float y = wrap2pi(f * (float)atof(t) * 0.0174533f), p = 0.61f * sinf(f * 0.05f);
        set_view_abs(y, p);
        set_body_heading(true, y);
        set_body_pitch(p);
    }
    // PSXVR_BODYVIEW=1 with --view-abs: the body follows the tested view (as in VR)
    static const bool bv = getenv("PSXVR_BODYVIEW") != nullptr;
    if (bv && view_on && view_abs) set_body_heading(true, view_yaw), set_body_pitch(view_pitch);
}

void set_view(float yaw_right, float pitch_up, bool) {
    view_on = true, view_abs = false, view_yaw = yaw_right, view_pitch = pitch_up;
}
void set_view_abs(float yaw, float pitch_up) { view_on = true, view_abs = true, view_yaw = yaw, view_pitch = pitch_up; }
void clear_view() { view_on = false; }
unsigned long long render_count() { return g_render_count; }
// 0x8009ac04 = 1 while the pause menu is up (the game keeps drawing the world under it, its logic stopped)
constexpr u32 PAUSED = A::PAUSED;
bool paused() { return player() && read32(PAUSED) != 0; }
// Reloading (automatic when the magazine is empty, or Square): the control block's halfword +2 bit 0x80 is the weapon
// being busy - set for a few frames at each shot and all through a reload (1.3 s Springfield / Winchester, 2 s MP 40 /
// Thompson); the reload fills the magazine at once, at its start (the held weapon's magazine: +0x6a, the Thompson's
// +0x68; the reserve +0x5a / +0x58; saves 163716, 171907, 213127, 204220). A reload is a magazine growing while the
// weapon is busy; it lasts until the weapon is free again. (Firing only lowers the magazine.)
static bool reloading = false;
static bool reload_forget = false;  // a save loaded: the magazines seen before are another moment's
static void reload_frame(u32 c) {
    // the magazines: +0x60 .. +0x6e (the held weapon's is one of them: Garand +0x66, Thompson +0x68, MP 40 /
    // Springfield / Winchester +0x6a); the one that changed last is the held weapon's
    constexpr int N = 8;
    static s16 prev[N] = {};
    static bool have = false;
    static int cur = -1;
    if (reload_forget) have = false, cur = -1, reload_forget = false;
    if (!c) { reloading = have = false; cur = -1; return; }
    s16 m[N];
    for (int i = 0; i < N; i++) m[i] = (s16)read16(c + C_MAGS + 2 * i);
    bool busy = (read16(c + 2) & 0x80) != 0;
    bool was = reloading;
    // (with Square the magazine fills 2 frames before the weapon turns busy: a growth within the last 8 frames counts)
    static u64 grew = 0;
    if (have)
        for (int i = 0; i < N; i++)
            if (m[i] != prev[i]) {
                cur = i;
                if (m[i] > prev[i]) grew = emu_frame();
            }
    if (busy && grew && emu_frame() - grew < 8) reloading = true;
    // the last round fired: the weapon stays busy until the reload refills it (the Garand: the clip thrown out, refilled
    // 0.8 s later, ready 2.2 s after the shot - save 20261113_094104) - shown from the empty magazine on
    if (busy && cur >= 0 && m[cur] == 0) reloading = true;
    if (!busy) reloading = false;
    static const bool log = getenv("PSXVR_WPNLOG") != nullptr;
    if (log && was != reloading)
        logf("frame %llu: reload %s (magazine +0x%02x = %d)", emu_frame(), reloading ? "starts" : "ends", cur >= 0 ? (int)C_MAGS + 2 * cur : 0,
             cur >= 0 ? m[cur] : -1);
    memcpy(prev, m, sizeof m);
    have = true;
}
bool weapon_reloading() { return reloading; }
// Manual reload (VR, the weapons whose magazine the hand puts in): the game's own reload when the magazine runs out is
// skipped (the reserve taken for empty at A::AUTO_RELOAD); the hands' reload sends Square (the game's reload)
static bool manual_reload = false;
static int reload_by_hand = -1;  // -1: never set (the 2D build: Square reloads as in the game)
void set_manual_reload(bool on) { manual_reload = on; }
void set_reload_by_hand(bool on) { reload_by_hand = on ? 1 : 0; }
// Square is also the action: it reloads only when the VR says so (X with the long guns, the hand's magazine with the
// pistols) - the action (the grip) opens doors without reloading. (The 2D build never sets it: Square as in the game.)
static void on_square_reload() {
    static const bool test = getenv("PSXVR_MANUAL_RELOAD") != nullptr;  // (development: headless, Square reloads)
    static const bool block = getenv("PSXVR_NO_SQUARE_RELOAD") != nullptr;  // (development: headless, the VR's rule)
    if (!test && (reload_by_hand == 0 || block) && read32(A::SQUARE_RELOAD) == A::SQUARE_RELOAD_W) M.cpu.r[2] = 1;
}
// The reload on raising a weapon: skipped for the weapons the VR reloads by hand (with "Reload: MANUAL"), so a weapon
// switched away from and back to keeps what it had (1 Dec, asked). The weapon raised is the one held now.
static bool manual_mode = false;
void set_manual_mode(bool on) { manual_mode = on; }
// Each weapon is loaded by the game as it would be until it has had rounds in it in this level (5 Dec, asked: by hand
// they started the level at 0 - also after being killed): the game's own reloads (its automatic one, the one on
// raising a weapon) are let through for a weapon until it is seen with rounds in it while held (a bit each, by type)
static u32 loaded_in_level = 0;
void level_started() { loaded_in_level = 0; }
unsigned loaded_mask() { return loaded_in_level; }
// A save loaded (5 Dec): not a level start - its weapons stay as they were saved (no reload, no recentring of its own).
// The weapons already loaded in its level as the save has them (its .txt: "loaded_mask"); a save without it: those with
// rounds in their magazine - one at 0 taken as not yet raised there (the game loads it when it is: the Winchester at 0
// in save 20261205_220217, never raised in that level)
void save_loaded(long mask) {
    start_pending = false;
    if (mask >= 0) {
        loaded_in_level = (u32)mask;
    } else {
        loaded_in_level = 0;
        u32 c = ctrl_block(player());
        int slots = c ? std::min<int>(8, (int)read32(0x800ab5b4)) : 0;
        for (int s = 0; s < slots; s++)
            if ((s16)read16(c + C_MAG + 2 * s) > 0) loaded_in_level |= 1u << (read8(0x800abad4 + s) & 31);
    }
    logf("save loaded: weapons loaded in the level %08x%s", loaded_in_level, mask >= 0 ? "" : " (from the magazines)");
}static bool first_raise(int w) { return !(loaded_in_level & (1u << (w & 31))); }
static void note_loaded() {  // (each frame: the weapon in the hand with rounds in it)
    u32 c = ctrl_block(player());
    if (!c || mounted_gun()) return;
    u32 slot = read8(c + C_SLOT);
    int t = read8(c + C_TYPE);
    if (slot <= 7 && t != 0x80 && (s16)read16(c + C_MAG + 2 * slot) > 0) loaded_in_level |= 1u << (t & 31);
}
static void on_switch_reload() {
    static const bool test = getenv("PSXVR_MANUAL_RELOAD") != nullptr;  // (development: headless)
    if (!(manual_mode || test) || read32(A::SWITCH_RELOAD) != A::SWITCH_RELOAD_W) return;
    if (first_raise(equipped_weapon())) return;  // (not yet loaded in this level: the game loads it)
    // (those whose VR model has a magazine taken out by hand - weapons.cpp: mag - and the crossbow and the Panzerfaust;
    // a fixed list: the models are not built from this thread)
    switch (equipped_weapon()) {
    case WPN_MP40: case WPN_PPK: case WPN_P38: case WPN_M1911: case WPN_SPRINGFIELD: case WPN_STEN: case WPN_STG44: case WPN_BAR:
    case WPN_CROSSBOW: case WPN_PANZERFAUST: case WPN_WINCHESTER:
        M.cpu.r[2] = 1;
        break;
    default:
        break;
    }
}
static void on_auto_reload() {
    static const bool test = getenv("PSXVR_MANUAL_RELOAD") != nullptr;  // (development: headless)
    if (first_raise(equipped_weapon())) return;  // (not yet loaded in this level: the game loads it)
    if ((manual_reload || test) && read32(A::AUTO_RELOAD) == A::AUTO_RELOAD_W) M.cpu.r[2] = 0;
}
int weapon_mag() {
    u32 c = ctrl_block(player());
    u32 slot = c ? read8(c + C_SLOT) : 99;
    return slot <= 7 ? (s16)read16(c + C_MAG + 2 * slot) : -1;
}
// The HUD's ammunition is text the game writes in the control block when it changes them itself (a shot, its reload):
// +0x110 the magazine ("%2d"), +0x114 the reserve ("%3d") (3 Dec: save 20261203_233129, the Winchester with 2 shells
// put in by hand still showed 0 / 24; the StG 44's save 20261129_211429 shows "14", " 30"). Rewritten after the
// counts are changed by hand.
static void play_shell_in();  // (the Winchester's shell put in by hand: its click, below)
static void play_mag_in(int w);  // (a magazine put in by hand: the weapon's reload sound, below)
static void hud_ammo_text(u32 c, int mag, int reserve) {
    char t[16];
    snprintf(t, sizeof t, "%2d", std::max(0, std::min(99, mag)));
    for (int i = 0; i < 4; i++) write8(c + 0x110 + i, i < (int)strlen(t) ? (u8)t[i] : 0);
    snprintf(t, sizeof t, "%3d", std::max(0, std::min(999, reserve)));
    for (int i = 0; i < 8; i++) write8(c + 0x114 + i, i < (int)strlen(t) ? (u8)t[i] : 0);
}
// The magazine taken out by hand: its rounds back to the reserve (the game's rule: they are not lost), the gun at 0.
// Put back in (the same one): its rounds out of the reserve again.
int weapon_mag_out() {
    u32 c = ctrl_block(player());
    u32 slot = c ? read8(c + C_SLOT) : 99;
    if (slot > 7) return -1;
    s16 m = (s16)read16(c + C_MAG + 2 * slot), r = (s16)read16(c + C_RESERVE + 2 * slot);
    if (m <= 0) return 0;
    write16(c + C_RESERVE + 2 * slot, (u16)(r + m));
    write16(c + C_MAG + 2 * slot, 0);
    hud_ammo_text(c, 0, r + m);
    return m;
}
void weapon_mag_in(int rounds) {
    u32 c = ctrl_block(player());
    u32 slot = c ? read8(c + C_SLOT) : 99;
    if (slot > 7) return;
    s16 m = (s16)read16(c + C_MAG + 2 * slot), r = (s16)read16(c + C_RESERVE + 2 * slot);
    int n = std::max(0, std::min(rounds, (int)r));
    write16(c + C_RESERVE + 2 * slot, (u16)(r - n));
    write16(c + C_MAG + 2 * slot, (u16)(m + n));
    hud_ammo_text(c, m + n, r - n);
    // Emptied, the game marks the player's weapon as wanting its reload (the player's byte +0x8c = 1) and does not
    // fire it whatever its count, until its own reload clears it (3 Dec: save 20261203_233129, the Winchester with 2
    // shells put in by hand did not fire; cleared, it fires): rounds put in by hand clear it too
    if (n > 0)
        if (u32 o = player(); o && read8(o + 0x8c) == 1) write8(o + 0x8c, 0);
    if (n > 0 && equipped_weapon() == WPN_WINCHESTER) play_shell_in();
    else if (n > 0) play_mag_in(equipped_weapon());
}
// Something to use in front (a door, a switch, a vehicle): the game's use (0x80093784, Square) looks at the player's
// +0x3a4 (its zone's index, 0xffff none) and +0x3a8 (what can be done there, 0 nothing). Measured: 0 at mission 0's
// start, 0x18 by the motorcycle of mission 5.
bool action_available() {
    u32 p = player();
    if (!p) return false;
    return read32(p + 0x3a4) != 0xffff && read32(p + 0x3a8) != 0;
}
// The player's health: its object's +0x10a (5 Dec: on the sidecar's ride, save 20261205_000705, it went 120 110 106 97
// as the player was shot; 84 and 128 in other saves); -1 no player
// The weapons' table: a record every 0x44 bytes, by type; at 0x800ab616 + 0x44 x type the magazine's full count (5 Dec,
// save 20261205_131813: P38 8, MP 40 32, Winchester 8, the sniper rifle 5, Thompson 20, M1911 7, PPK 7, BAR 20, Garand
// 8, Sten 32, StG 44 30; the halfword before it the reserve's most). Checked by two of its known values.
constexpr u32 WTAB_CAP = 0x800ab616, WTAB_STRIDE = 0x44;
static bool wtab_ok() { return read16(WTAB_CAP + WTAB_STRIDE * 1) == 32 && read16(WTAB_CAP + WTAB_STRIDE * 17) == 30; }
int weapon_capacity(int w) {
    int t = w & 0xff;
    if (t > 17 || !wtab_ok()) return 0;
    return (s16)read16(WTAB_CAP + WTAB_STRIDE * t);
}
int player_health() {
    u32 o = player();
    return o ? (s16)read16(o + 0x10a) : -1;
}
// The belt (5 Dec, asked): the grenades and the bottle bombs hang on the belt and are taken from there by hand; the
// weapon change (Circle: Y, the right stick) passes them by. The game's next weapon is chosen by 0x80088ae0(player):
// from the held slot + 1 round to the slot count (0x800ab5b4), the first slot the player has - its reserve (control
// block +0x5e + 2 * slot) not -1; 0x8008d52c then raises it, its type from the level's slot table (0x800abad4 + slot;
// 5 Dec: states msn*.st, e.g. msn6: slots 5 G43, 17 StG 44, 15 bottles). At 0x80088b38 (beq v0, t0: v0 the candidate
// slot's reserve, v1 the slot) a slot left out is given -1 there: passed by as not owned. Grenades are always left
// out, except the one asked for from the belt (want_weapon): then everything else is.
constexpr u32 SLOT_COUNT = 0x800ab5b4, SLOT_TYPES = 0x800abad4;
static int wanted_weapon = 0;
static int wanted_frames = 0;
void want_weapon(int w) { wanted_weapon = w, wanted_frames = w ? 120 : 0; }
static void on_next_slot() {
    if (!level_code() || read32(NEXT_SLOT_TEST) != NEXT_SLOT_TEST_W) return;
    int slot = (int)M.cpu.r[3];
    if (slot < 0 || slot > 7 || (s32)M.cpu.r[2] == -1) return;
    int w = 0x100 | read8(SLOT_TYPES + slot);
    bool skip = wanted_weapon ? w != wanted_weapon : weapon_is_grenade(w);
    if (skip) M.cpu.r[2] = (u32)-1;
}
int belt_weapons(int out[3], int count[3]) {
    u32 c = ctrl_block(player());
    if (!c || !wtab_ok()) return 0;
    int n = 0, slots = std::min<int>(8, (int)read32(SLOT_COUNT));
    for (int s = 0; s < slots && n < 3; s++) {
        int w = 0x100 | read8(SLOT_TYPES + s);
        s16 res = (s16)read16(c + C_RESERVE + 2 * s), mag = (s16)read16(c + C_MAG + 2 * s);
        if (!weapon_is_grenade(w) || res < 0 || res + std::max<s16>(0, mag) <= 0) continue;
        out[n] = w, count[n] = res + std::max<s16>(0, mag), n++;
    }
    return n;
}
// A change under way: the slot is set when it starts, the type only when the new weapon is raised (0x8008d52c): they
// differ meanwhile (slot's type in the level's table, the type byte)
// 5 Dec (save 20261205_224145): a change has two parts - Circle lowers the weapon (0x8008fbe0: the control block's
// +0x148 = 1, the slot not yet changed), and when that is over 0x800891ac takes the next slot from the held one and
// raises it. Circle again while it is lowered takes the next slot at once and 0x800891ac then the one after it: asked
// for from the belt, nothing after it - the slot left on the grenades with the old weapon raised (the Winchester lowers
// slower than the pistol: the half-second retry fell in it).
static bool slot_type_odd(u32 c) {
    int slot = read8(c + C_SLOT), t = read8(c + C_TYPE);
    return slot <= 7 && t != 0x80 && read8(SLOT_TYPES + slot) != t;
}
bool weapon_switching() {
    u32 c = ctrl_block(player());
    return c && (read32(c + 0x148) != 0 || slot_type_odd(c));
}
// 0x800891ac's next slot found none (at 0x800891f0, a1 = -1): the slot already set is the one asked for - it is raised
// (a1 and s0 that slot) instead of the change stopping there
constexpr u32 SWITCH_NONE = 0x800891f0, SWITCH_NONE_W = 0x10b3002e;
static void on_switch_none() {
    if (!level_code() || read32(SWITCH_NONE) != SWITCH_NONE_W || !wanted_weapon || (s32)M.cpu.r[5] != -1) return;
    u32 c = ctrl_block(player());
    if (!c) return;
    int slot = read8(c + C_SLOT);
    if (slot <= 7 && (0x100 | read8(SLOT_TYPES + slot)) == wanted_weapon) {
        M.cpu.r[5] = M.cpu.r[16] = (u32)slot;
        logf("belt: the change kept on slot %d (the one asked for)", slot);
    }
}
// (each frame: the weapon asked for is held - or not taken within 2 s: asked no more)
// 5 Dec (save 20261205_223043): Circle sent again in the middle of a change left the slot on the grenades' (2) with the
// Winchester (type 4) raised - the HUD the grenades' count, the belt's grenade never taken (the next slot from the
// grenades' own is never it), Y then held back by the belt's ask. A slot and type that disagree for 2 s are put back
// together: the slot whose type is the one held.
static void want_check() {
    static int odd = 0;
    if (const char *wt = getenv("PSXVR_WANT_TEST")) {  // (development, headless: "frame:weapon" - asked as from the belt)
        static int fr = 0;
        int at = 0, w = 0;
        if (sscanf(wt, "%d:%x", &at, &w) == 2 && ++fr == at) want_weapon(w), logf("want test: %x asked", w);
    }
    u32 cb = ctrl_block(player());
    if (cb && slot_type_odd(cb)) {
        if (++odd > 120) {
            u32 c = ctrl_block(player());
            int t = read8(c + C_TYPE), slots = std::min<int>(8, (int)read32(SLOT_COUNT));
            for (int s = 0; s < slots; s++)
                if (read8(SLOT_TYPES + s) == t) {
                    logf("weapon: slot %d had type %d (its own %d): slot %d set", read8(c + C_SLOT), t,
                         read8(SLOT_TYPES + read8(c + C_SLOT)), s);
                    write8(c + C_SLOT, (u8)s);
                    hud_ammo_text(c, (s16)read16(c + C_MAG + 2 * s), (s16)read16(c + C_RESERVE + 2 * s));
                    break;
                }
            odd = 0;
        }
    } else {
        odd = 0;
    }
    if (!wanted_weapon) return;
    if (equipped_weapon() == wanted_weapon || --wanted_frames <= 0) wanted_weapon = 0;
}
int weapon_reserve() {
    u32 c = ctrl_block(player());
    u32 slot = c ? read8(c + C_SLOT) : 99;
    return slot <= 7 ? (s16)read16(c + C_RESERVE + 2 * slot) : -1;
}
unsigned player_shots() { return shots_fired; }
// The held weapon's slot: the control block's byte +0x54; its magazine +0x66 + 2 * slot, its reserve +0x56 + 2 * slot
// (saves 100659 Colt 7 / 8 slot 0, 204220 Thompson 15 / 260 slot 1, 094104 Garand 1 / 24 slot 0, 081351 P38 8 / 9).
// Both 0: Fire is the game's own melee blow (the weapon swung across, save 20261113_102819: 63 of the soldier's 100 at
// ~1.5 m, through the soldier's hit handler 0x80055a24 as a shot's).
bool weapon_empty() {
    u32 c = ctrl_block(player());
    int w = equipped_weapon();
    if (!c || !w || weapon_is_grenade(w) || w == WPN_PAPERS) return false;
    u32 slot = read8(c + C_SLOT);
    if (slot > 7) return false;
    return read16(c + C_MAG + 2 * slot) == 0 && read16(c + C_RESERVE + 2 * slot) == 0;
}
// On a ladder the control block's halfword +0x8c is 0 (1 everywhere else: 39 saves walking, on guns, in the menus'
// pause; also the player object's +0x284). Measured in save 20261112_171907 (at the top of a ladder): climbing,
// stopped and climbing down 0; on the wall's top and on the ground 1. From the top the game steps off onto the wall only
// with the stick pushed almost to the end (124 of 127 or the D-pad): at 120 the player stays on the ladder, swaying.
bool on_ladder() {
    u32 c = ctrl_block(player());
    return c && read16(c + C_LADDER) == 0;
}
bool in_control() {
    return player() && read32(PAUSED) == 0 && emu_frame() - last_render_frame < 8 && emu_frame() - rolled_frame > 8;
}
float player_heading() {
    u32 c = ctrl_block(player());
    return c ? units_to_yaw(ang(c, C_HEAD)) : 0.0f;
}
void set_body_heading(bool on, float yaw) { body_on = on, body_yaw = yaw; }
void set_body_pitch(float pitch_up) { body_pitch = pitch_up; }
// A level's start (5 Dec, asked: there the VR recentres and the weapons are loaded - by hand they started at 0)
bool take_level_start() {
    bool p = level_start;
    level_start = false;
    return p;
}
bool take_placement() {
    bool p = placement;
    placement = false;
    return p;
}
bool eye_xz(float &x, float &z) {
    if (!have_eye) return false;
    x = eye_pos[0], z = eye_pos[2];
    return true;
}
bool player_feet_y(float &y) {
    u32 o = player();
    if (!o) return false;
    y = 2.0f * ang(o, O_POS + 4);
    return true;
}
bool player_xz(float &x, float &z) {
    u32 o = player();
    if (!o) return false;
    x = 2.0f * ang(o, O_POS), z = 2.0f * ang(o, O_POS + 8);
    return true;
}
// Walking speed against the DualShock's analog sticks (left y walks forward / back, right x strafes), measured in the 2D
// game (work/spd2: saves msn4 / msn5_1 / msn0 at 8 headings, the obstacle-free ones; a third of a second from the
// start - the game has no inertia - so a fast walk does not reach a wall): deflection (of 127) -> metres per second.
// Nothing below 38; 38 -> 0.26 (the slowest walk); 127 -> 6.96 forward, back and sideways. Underground moves the player
// as far per frame as MOH did, at 60 frames a second: 20% faster than MOH. Both sticks together: the game adds the two
// axes' speeds (a diagonal ~1.41 times a straight walk up to 120: 7.53 m/s) but with both at the end it keeps 5.73.
static const float SPEED_DEFL[] = {37, 38, 48, 64, 80, 96, 104, 112, 116, 120, 124, 127};
static const float SPEED_FWD[] = {0, 0.26f, 0.46f, 0.90f, 1.34f, 2.19f, 2.79f, 3.66f, 4.10f, 5.19f, 6.29f, 6.96f};
static const float SPEED_SIDE[] = {0, 0.26f, 0.49f, 0.93f, 1.36f, 2.24f, 2.89f, 3.76f, 4.38f, 5.46f, 6.56f, 6.96f};
constexpr int SPEED_N = sizeof SPEED_DEFL / sizeof SPEED_DEFL[0];
float min_walk_speed() { return SPEED_FWD[1]; }
// The walking speed (m/s) for a stick pushed that far (0..1) along one axis: forward / back (left y) or sideways
// (right x), as the game gives it
float speed_for_stick_axis(float m, bool forward) {
    const float *V = forward ? SPEED_FWD : SPEED_SIDE;
    float d = std::min(1.0f, m) * 127.0f;
    if (d < SPEED_DEFL[0]) return 0;
    for (int i = 0; i + 1 < SPEED_N; i++)
        if (d <= SPEED_DEFL[i + 1]) {
            float t = (d - SPEED_DEFL[i]) / (SPEED_DEFL[i + 1] - SPEED_DEFL[i]);
            return V[i] + t * (V[i + 1] - V[i]);
        }
    return V[SPEED_N - 1];
}
float speed_for_stick(float m) { return speed_for_stick_axis(m, true); }
float run_speed() { return SPEED_FWD[SPEED_N - 1]; }  // (not used: the VR stick is the DualShock's)
// The deflection (0..1) that makes the game walk at this speed along one axis (forward / back, or sideways)
float stick_for_speed(float ms, bool forward) {
    if (ms <= 0) return 0;
    const float *V = forward ? SPEED_FWD : SPEED_SIDE;
    if (ms <= V[1]) return SPEED_DEFL[1] / 127.0f;
    for (int i = 1; i + 1 < SPEED_N; i++)
        if (ms <= V[i + 1]) {
            float t = (ms - V[i]) / (V[i + 1] - V[i]);
            return (SPEED_DEFL[i] + t * (SPEED_DEFL[i + 1] - SPEED_DEFL[i])) / 127.0f;
        }
    return 1.0f;
}
void forward_xz(float yaw, float &fx, float &fz) { fx = sinf(yaw), fz = cosf(yaw); }
float game_pitch_up() { return stamp_pitch; }
float game_heading() { return stamp_yaw; }
bool movie_frame(const CapFrame &fr, const uint16_t *) { return fr.prims.size() <= 6; }
bool picture_feedback() { return false; }
// ---------------------------------------------------------------- the weapon in the VR hand
// The equipped weapon: the player's control block +0x1c8 (7 M1 Garand, 9 hand grenade in the first mission; switching
// with Circle writes it). On a mounted gun the hands are empty (0). The hand holds a model made for VR (weapons.cpp):
// the game's own first-person weapon is drawn for a fixed camera (arms included, perspective-stretched) and does not
// make a good object in the hand.
constexpr u32 C_WEAPON = 0x1d4;  // (MOH +0x1c8)
// The weapon's last ammunition gone (30/11, save 20261130_202222: the Big Joe 5's last dart shot): its slot becomes 0xff
// and its type 0x80, but the game goes on showing that weapon, empty (the HUD 0 / 0) - the last real type is kept (none
// known after a save loaded in that state: no weapon in the hand then)
static int last_real_weapon = 0;
int equipped_weapon() {
    u32 o = player(), c = ctrl_block(o);
    if (!c || mounted_gun()) return 0;
    int t = read8(c + C_TYPE);  // the weapon's type (the slot +0x1c8 is shared by different weapons)
    if (t == 0x80) return last_real_weapon;
    return last_real_weapon = 0x100 | t;
}
bool weapon_is_grenade(int w) { return w == WPN_GRENADE || w == WPN_STICKGRENADE || w == WPN_BOTTLE; }
bool weapon_is_rocket(int w) { return w == WPN_BAZOOKA || w == WPN_PANZERFAUST || w == WPN_CROSSBOW; }  // (the dart: launched as a rocket, to the laser)
bool weapon_on_shoulder(int w) { return w == WPN_BAZOOKA; }
// The Winchester's shot and pump are one sample in the game (0.87 s: the shot, then the slide worked by itself). In VR
// the slide is worked by hand: the shot's sample (the first sound started in the 12 frames after a Winchester shot
// whose length is ~18000 samples) is cut at WIN_SHOT_END; when the hand has worked the slide the pump sound plays:
// suoni/pompata_winchester.wav (44.1 kHz mono 16 bit) at the shot voice's volumes, or without that file the sample's
// own part from WIN_PUMP_FROM (it overlaps the shot's tail).
static std::vector<s16> pump_wav;
static bool pump_wav_tried = false;
// a sound file next to the game (suoni/<name>: 44.1 kHz mono 16-bit WAV) into out; false if missing or not usable
static bool load_wav44(const char *name, std::vector<s16> &out) {
    for (const char *dir : {"", "../", "../../"}) {
        std::string path = std::string(dir) + "suoni/" + name;
        FILE *f = fopen(path.c_str(), "rb");
        if (!f) continue;
        std::vector<unsigned char> b;
        unsigned char tmp[4096];
        size_t got;
        while ((got = fread(tmp, 1, sizeof tmp, f)) > 0) b.insert(b.end(), tmp, tmp + got);
        fclose(f);
        // RIFF chunks: "fmt " (PCM, 1 channel, 16 bit, 44100) and "data"
        bool fmt_ok = false;
        for (size_t p = 12; p + 8 <= b.size();) {
            u32 len;
            memcpy(&len, &b[p + 4], 4);
            if (p + 8 + len > b.size()) len = (u32)(b.size() - p - 8);
            if (!memcmp(&b[p], "fmt ", 4) && len >= 16) {
                u16 tag, ch, bits;
                u32 rate;
                memcpy(&tag, &b[p + 8], 2), memcpy(&ch, &b[p + 10], 2), memcpy(&rate, &b[p + 12], 4), memcpy(&bits, &b[p + 22], 2);
                fmt_ok = tag == 1 && ch == 1 && bits == 16 && rate == 44100;
            } else if (!memcmp(&b[p], "data", 4) && fmt_ok) {
                out.resize(len / 2);
                memcpy(out.data(), &b[p + 8], out.size() * 2);
            }
            p += 8 + len + (len & 1);
        }
        logf("sound: %s %s", path.c_str(), out.empty() ? "not usable (44.1 kHz mono 16 bit WAV needed)" : "loaded");
        return !out.empty();
    }
    return false;
}
static void load_pump_wav() {
    if (pump_wav_tried) return;
    pump_wav_tried = true;
    load_wav44("pompata_winchester.wav", pump_wav);
}
// The Winchester loaded by hand (3 Dec, asked): a shell put in makes the click of the game's own loading -
// suoni/cartuccia_winchester.wav, cut from the game's reload sample (0x68010, 11 kHz: its loudest click, 0.25 - 0.38 s)
// A magazine put in by hand (5 Dec, asked: the rounds are counted in at once, but the reload's sound must be heard):
// the game's own reload sound of that weapon - suoni/ricarica_<weapon>.wav, recorded from the game's reload in the
// saves (11 kHz samples: P38 0x53580, MP 40 0x4f680, G43 0x64d00, M1911 0x60610, PPK 0x62350, Sten 0x5abc0, StG 44
// 0x6b570), at its voice's volumes
// The game's own reload sound of a weapon, taken from the sound memory (6 Dec: the sounds are the game's, not shipped
// with the program - made from the player's own disc as the game has them loaded). As the game's reload (0x800494c4)
// plays it: the weapon's record (0x800ab60c + 0x44 x type) gives the sound's bank (+34; negative: the player's type
// record's +0xc8) and its number in the bank (+32); 0x80043fb0 / 0x80043dc0: the bank's sound memory base
// *(0x8009dc68 + 4 bank) (bytes), its loaded flag *(0x8009dca8 + 4 bank), its length table *(0x8009dc88 + 4 bank) (u16,
// 8-byte units: the sound n starts after entries 0..n and is entry n+1 long), its pitch (0x8009e2dc + 2 bank + 16 n)
// at the reload's full level (x 32767 >> 16). Decoded and brought to 44.1 kHz (linear). False: not loaded now.
static bool game_reload_pcm(int w, std::vector<s16> &out) {
    out.clear();
    const int type = w & 0xff;
    if (!(w & 0x100) || type >= 18) return false;
    const u32 rec = 0x800ab60c + 0x44 * type;
    int bank = (s16)read16(rec + 34), n = (s16)read16(rec + 32);
    if (n < 0) return false;
    if (bank < 0) {
        u32 o = player();
        u32 t = o ? read32(o + 0x114) : 0;
        u32 d = t ? read32(t + 8) : 0;
        if (!d) return false;
        bank = (s16)read16(d + 0xc8);
    }
    if (bank < 0 || bank >= 8 || !read32(0x8009dc68 + 0x40 + 4 * bank)) return false;
    const u32 base = read32(0x8009dc68 + 4 * bank), lens = read32(0x8009dc68 + 0x20 + 4 * bank);
    if (!lens || (lens & 0x1fffffff) >= 0x200000) return false;
    u32 off = 0;
    for (int i = 0; i <= n; i++) off += read16(lens + 2 * i) * 8u;
    const u32 len = read16(lens + 2 * n + 2) * 8u;
    if (len < 13 * 8) return false;
    const u32 start = (base + off) & 0x7fff0;
    const float pitch = (float)(((s32)(s16)read16(0x8009e2dc + 2 * bank + 16 * n) * 32767) >> 16);
    if (pitch < 64 || pitch > 0x4000) return false;
    std::vector<s16> pcm;
    spu_decode_sample(start, pcm);
    const size_t want = len / 16 * 28;  // (16-byte blocks of 28 samples)
    if (pcm.size() > want + 28) pcm.resize(want);
    if (pcm.size() < 28) return false;
    const float step = pitch / 4096.0f;
    for (float t = 0; t + 1 < (float)pcm.size(); t += step) {
        size_t i = (size_t)t;
        float f = t - (float)i;
        out.push_back((s16)((float)pcm[i] * (1 - f) + (float)pcm[i + 1] * f));
    }
    static const bool log = getenv("PSXVR_SNDLOG") != nullptr;
    if (log) logf("reload sound of %x: bank %d sound %d at %05x, %u bytes, pitch %04x -> %zu samples", w, bank, n, start, len,
                  (unsigned)pitch, out.size());
    return !out.empty();
}
static void play_mag_in(int w) {
    // the game's sound (the WAV next to the program only if the game's is not found)
    {
        static std::vector<s16> pcm;
        if (game_reload_pcm(w, pcm)) { spu_play_pcm(pcm.data(), (u32)pcm.size(), 0x29c0, 0x29c0); return; }
    }
    struct S { int w; const char *file; std::vector<s16> pcm; bool tried; };
    static S sounds[] = {{WPN_P38, "ricarica_p38.wav", {}, false},      {WPN_MP40, "ricarica_mp40.wav", {}, false},
                         {WPN_SPRINGFIELD, "ricarica_g43.wav", {}, false}, {WPN_M1911, "ricarica_m1911.wav", {}, false},
                         {WPN_PPK, "ricarica_ppk.wav", {}, false},      {WPN_STEN, "ricarica_sten.wav", {}, false},
                         {WPN_STG44, "ricarica_stg44.wav", {}, false}};
    for (auto &e : sounds)
        if (e.w == w) {
            if (!e.tried) e.tried = true, load_wav44(e.file, e.pcm);
            if (!e.pcm.empty()) spu_play_pcm(e.pcm.data(), (u32)e.pcm.size(), 0x29c0, 0x29c0);
            return;
        }
}
// (development: PSXVR_SNDCHECK=dir - every weapon's reload sound as the game has it, dir/reload_<type>.raw, once)
static void snd_check() {
    static const char *dir = getenv("PSXVR_SNDCHECK");
    if (!dir) return;
    const char *d = dir;
    dir = nullptr;
    for (int t = 0; t < 18; t++) {
        std::vector<s16> pcm;
        if (!game_reload_pcm(0x100 | t, pcm)) continue;
        char path[260];
        snprintf(path, sizeof path, "%s/reload_%02d.raw", d, t);
        if (FILE *f = fopen(path, "wb")) fwrite(pcm.data(), 2, pcm.size(), f), fclose(f);
    }
}
static void play_shell_in() {
    // the click of the Winchester's own reload sound (its loudest, 0.25 - 0.38 s)
    {
        static std::vector<s16> pcm, cut;
        if (game_reload_pcm(WPN_WINCHESTER, pcm) && pcm.size() > 16758) {
            cut.assign(pcm.begin() + 11025, pcm.begin() + 16758);
            for (size_t i = 0; i < 220; i++) {  // (5 ms fades at both ends)
                float k = (float)i / 220.0f;
                cut[i] = (s16)(cut[i] * k), cut[cut.size() - 1 - i] = (s16)(cut[cut.size() - 1 - i] * k);
            }
            spu_play_pcm(cut.data(), (u32)cut.size(), 0x29c0, 0x29c0);
            return;
        }
    }
    static std::vector<s16> wav;
    static bool tried = false;
    if (!tried) tried = true, load_wav44("cartuccia_winchester.wav", wav);
    if (!wav.empty()) spu_play_pcm(wav.data(), (u32)wav.size(), 0x29c0, 0x29c0);
}
static const u32 WIN_SHOT_END = 378 * 16, WIN_PUMP_FROM = 304 * 16;  // bytes from the sample's start (0.51 s, 0.41 s)
static u64 win_shot_frame = 0;
static bool win_shot = false, win_pump_ok = false;
static std::array<u16, 8> win_pump;
static bool pump_kon_filter(int voice, u32 start) {
    if (!win_shot) return true;
    u64 d = emu_frame() - win_shot_frame;
    if (d > 12) { win_shot = false; return true; }
    std::vector<s16> pcm;
    spu_decode_sample(start, pcm);
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    if (pcm.size() < 17000 || pcm.size() > 19000) return true;
    spu_voice_stop_at(voice, start + WIN_SHOT_END);
    spu_voice_regs(voice, win_pump.data());
    win_pump[3] = (u16)((start + WIN_PUMP_FROM) / 8);
    win_pump_ok = true, win_shot = false;
    if (log) logf("winchester: shot sound %05x (voice %d, %llu frames after the shot) cut, pump part kept", start, voice,
                  (unsigned long long)d);
    return true;
}
// The Big Joe 5's shot (30/11, asked): the game plays one sample after it (2.6 s at the voice's pitch): the shot (to
// 0.38 s), a pause, then from 0.76 s the windlass wound back by itself - ratchet clicks. In VR the windlass is turned by
// hand: the sample is cut after the shot (0.72 s) and its winding part, cut in 32 pieces (one an eighth of a turn of
// the 4), is played a piece for each eighth turned - the hand stops, the sound stops.
static bool xb_shot = false;
static u64 xb_shot_frame = 0;
static std::vector<std::vector<s16>> xb_pieces;
static size_t xb_next = 0;
static u16 xb_vol[2] = {0x1f40, 0x1f40};
static bool xb_kon_filter(int voice, u32 start) {
    if (!xb_shot) return true;
    u64 d = emu_frame() - xb_shot_frame;
    if (d > 12) { xb_shot = false; return true; }
    std::vector<s16> pcm;
    spu_decode_sample(start, pcm);
    if (pcm.size() < 50000 || pcm.size() > 58000) return true;
    u16 r[8];
    spu_voice_regs(voice, r);
    const float rate = 44100.0f * r[2] / 4096.0f;  // (the voice's pitch: 0x0794, ~20.9 kHz)
    if (rate < 4000) return true;
    const u32 cut = (u32)(0.72f * rate) / 28 * 16;  // (28 samples a 16-byte block)
    spu_voice_stop_at(voice, start + cut);
    xb_vol[0] = r[0], xb_vol[1] = r[1];
    // the winding part at 44.1 kHz (the PCM player's rate), in 32 pieces, each faded in and out over 3 ms
    const size_t from = (size_t)(0.74f * rate);
    std::vector<s16> w;
    for (double t = from; t + 1 < pcm.size(); t += rate / 44100.0) {
        size_t i = (size_t)t;
        double f = t - i;
        w.push_back((s16)(pcm[i] * (1 - f) + pcm[i + 1] * f));
    }
    xb_pieces.assign(32, {});
    const size_t n = w.size() / 32, fade = 132;
    for (size_t k = 0; k < 32 && n > 2 * fade; k++) {
        auto &q = xb_pieces[k];
        q.assign(w.begin() + k * n, w.begin() + (k + 1) * n);
        for (size_t i = 0; i < fade; i++) {
            float g = (float)i / fade;
            q[i] = (s16)(q[i] * g), q[n - 1 - i] = (s16)(q[n - 1 - i] * g);
        }
    }
    xb_next = 0, xb_shot = false;
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    if (log) logf("crossbow: shot sound %05x (voice %d) cut at %.2f s, winding part kept (%zu samples)", start, voice, 0.72f, w.size());
    return true;
}
void crossbow_wound(int steps) {  // the frontend: the windlass turned by `steps` eighths of a turn
    for (int i = 0; i < steps && xb_next < xb_pieces.size(); i++) {
        auto &q = xb_pieces[xb_next++];
        if (!q.empty()) spu_play_pcm(q.data(), (u32)q.size(), xb_vol[0], xb_vol[1]);
    }
}
void weapon_fired() {  // the frontend: a shot was sent to the game
    if (equipped_weapon() == WPN_CROSSBOW) {
        if (!manual_reload) return;  // (the game reloading it: its winding sound left whole)
        xb_shot = true, xb_shot_frame = emu_frame();
        g_spu_kon_filter = xb_kon_filter;
        return;
    }
    if (equipped_weapon() != WPN_WINCHESTER) return;
    win_shot = true, win_shot_frame = emu_frame();
    g_spu_kon_filter = pump_kon_filter;
}
void weapon_pumped() {  // the frontend: the slide was worked by hand
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    load_pump_wav();
    if (log) logf("winchester: pump sound %s", !win_pump_ok ? "(no shot before)" : pump_wav.empty() ? "from the game's sample" : "from the WAV");
    if (win_pump_ok) {
        if (!pump_wav.empty()) spu_play_pcm(pump_wav.data(), (u32)pump_wav.size(), win_pump[0], win_pump[1]);
        else spu_play_regs(win_pump.data());
    }
    win_pump_ok = false;
}
void weapon_slide(float back_m) { weapons::set_winchester_slide(back_m); }
void papers_shown(float t) { weapons::set_papers_shown(t); }
bool weapon_scope(int w, WeaponScope &o) {
    if (w != WPN_SPRINGFIELD) return false;
    o.mag = 4.0f;  // the ZF 4 (30/11: Underground's sniper rifle is the Gewehr 43, not MOH's Springfield with the M84, 2.2)
    return weapons::g43_scope(o.y, o.z_eye, o.z_obj, o.r_eye);
}
// (development) every VR weapon model's triangles, one text file each in dir (name.txt: per vertex "x y z colour",
// model frame metres), for overlays on the photos they were traced from
void dump_weapon_meshes(const char *dir) {
    struct M { const char *n; const vrhands::PistolModel *m; } ms[] = {
        {"garand", weapons::garand()},   {"mp40", weapons::mp40()},     {"winchester", weapons::winchester()},
        {"springfield", weapons::springfield()}, {"g43", weapons::gewehr43()}, {"ppk", weapons::ppk()}, {"p38", weapons::p38()},
        {"thompson", weapons::thompson()}, {"bazooka", weapons::bazooka()},
        {"mk2", weapons::grenade()}, {"m1911", weapons::m1911()}, {"bar", weapons::bar()},     {"stick_grenade", weapons::stick_grenade()},
        {"panzerfaust", weapons::panzerfaust()}, {"panzerschreck", weapons::panzerschreck()}, {"crossbow", weapons::crossbow()}, {"bottle", weapons::bottle()},
        {"sten", weapons::sten()}, {"stg44", weapons::stg44()}};
    for (auto &e : ms) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.txt", dir, e.n);
        FILE *f = fopen(path, "w");
        if (!f) continue;
        for (int i = 0; i < e.m->nverts; i++) {
            const float *v = e.m->mesh + 8 * i;
            fprintf(f, "%.5f %.5f %.5f %d\n", v[0], v[1], v[2], (int)(v[6] * e.m->tw));
        }
        fprintf(f, "muzzle %.5f %.5f\n", e.m->muzzle_y, e.m->muzzle_z);
        fclose(f);
    }
}
// the Panzerfaust fired and not yet changed for a new one (the VR's manual reload): its tube alone
static bool pf_empty = false;
void set_panzerfaust_empty(bool e) { pf_empty = e; }
const void *weapon_model(int w) {
    // development: PSXVR_FORCE_MODEL=bazooka - that model whatever is held (to look at a model not yet in the game)
    if (const char *fm = getenv("PSXVR_FORCE_MODEL"))
        {
            if (!strcmp(fm, "bazooka")) return weapons::bazooka();
            if (!strcmp(fm, "garand")) return weapons::garand();
            if (!strcmp(fm, "mp40")) return weapons::mp40();
            if (!strcmp(fm, "winchester")) return weapons::winchester();
            if (!strcmp(fm, "springfield")) return weapons::springfield();
            if (!strcmp(fm, "g43")) return weapons::gewehr43();
            if (!strcmp(fm, "ppk")) return weapons::ppk();
            if (!strcmp(fm, "p38")) return weapons::p38();
            if (!strcmp(fm, "thompson")) return weapons::thompson();
            if (!strcmp(fm, "mk2")) return weapons::grenade();
            if (!strcmp(fm, "m1911")) return weapons::m1911();
            if (!strcmp(fm, "bar")) return weapons::bar();
            if (!strcmp(fm, "stick_grenade")) return weapons::stick_grenade();
            if (!strcmp(fm, "panzerfaust")) return weapons::panzerfaust();
            if (!strcmp(fm, "panzerschreck")) return weapons::panzerschreck();
            if (!strcmp(fm, "crossbow")) return weapons::crossbow();
            if (!strcmp(fm, "bottle")) return weapons::bottle();
            if (!strcmp(fm, "sten")) return weapons::sten();
            if (!strcmp(fm, "stg44")) return weapons::stg44();
        }
    if (w == WPN_GARAND) return weapons::garand();
    if (w == WPN_MP40) return weapons::mp40();
    if (w == WPN_GRENADE) return weapons::grenade();
    if (w == WPN_STICKGRENADE) return weapons::stick_grenade();
    if (w == WPN_WINCHESTER) return weapons::winchester();
    if (w == WPN_PPK) return weapons::ppk();
    if (w == WPN_P38) return weapons::p38();
    if (w == WPN_BAZOOKA) return weapons::bazooka();
    if (w == WPN_PANZERFAUST) return pf_empty ? weapons::panzerfaust_empty() : weapons::panzerfaust();
    if (w == WPN_CROSSBOW) return weapons::crossbow();
    if (w == WPN_BOTTLE) return weapons::bottle();
    if (w == WPN_STEN) return weapons::sten();
    if (w == WPN_STG44) return weapons::stg44();
    if (w == WPN_BAR) return weapons::bar();
    if (w == WPN_M1911) return weapons::m1911();
    if (w == WPN_THOMPSON) return weapons::thompson();
    if (w == WPN_SPRINGFIELD) return weapons::gewehr43();  // (Underground's: the Gewehr 43)
    if (w == WPN_PAPERS) {
        weapons::papers_texture(gpu_vram());  // (until found: tried each time)
        return weapons::papers();
    }
    return nullptr;  // the built-in pistol
}

// ---------------------------------------------------------------- hand aim
// A shot: the weapon logic calls 0x80045c30(player, ...) (return at 0x8007ddb8), which launches the bullet object
// (0x800454e4 -> 0x80045368 -> 0x8004523c(player, bullet)); the bullet starts at the muzzle and is turned by
// 0x80044ed0(bullet + 0x20c = origin, aimed point, out angles) towards the player's aimed point: the control block's
// +0x1a4 (x / y / z 16.16, ~7 m ahead of the view, moved onto an enemy by the game's auto-aim). Then it flies (moved
// each frame by 0x80044628). While the VR hand aims, the aimed point is moved onto the hand's direction from the
// bullet's origin, at the same distance (at least ~7 m), just for that call (given back at 0x80045294): the bullet
// leaves along the hand; damage, spread and ammunition are the game's.
constexpr u32 C_AIMPT = 0x1b0;  // (MOH +0x1a4)
static bool aim_on = false;
static float aim_yaw = 0, aim_pitch = 0;
static bool aim_lent = false;
static u32 aim_pt = 0, aim_saved[3];
static bool aim_pt_on = false;
static float aim_ptv[3] = {0, 0, 0};
static bool aim_org_on = false;
static float aim_orgv[3] = {0, 0, 0};
static void on_shot() {
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    u32 o = M.cpu.r[4];
    if (log) logf("shot: obj %08x p %.1f h %.1f aim %d %.1f %.1f", o, ang(o, O_PITCH), ang(o, O_HEAD), (int)aim_on, aim_yaw * 57.3f, aim_pitch * 57.3f);
}
static void on_shot_ret() {}
constexpr u32 PC_THROW_ANGLES = A::THROW_ANGLES;
// The bazooka's rocket is launched as a grenade (0x800454e4 -> 0x80045368: its place from 0x80044fc4, its angles from
// 0x800450a8 = the player's pitch / heading, here in v0 / v1), not turned at the aimed point as a bullet: it flew where
// the head looked, not along the hand's aim (save 20261113_134734, in the headset). While the hand aims it is put on
// the hand's line (as a bullet, on_bullet_dir) and given the angles towards what the aim ray hits (else the hand's
// yaw / pitch); its speed, damage and blast are the game's.
static bool rocket_angles(u32 o) {
    if (!aim_on || !weapon_is_rocket(equipped_weapon())) return false;
    u32 g = M.cpu.r[5] - O_PITCH;  // a1 = the rocket's +0x228
    float a[3];
    for (int i = 0; i < 3; i++) a[i] = ang(g, O_POS + 4 * i);
    float cp = cosf(aim_pitch);
    float dir[3] = {sinf(aim_yaw) * cp, -sinf(aim_pitch), cosf(aim_yaw) * cp};
    if (aim_org_on) {
        float org[3] = {aim_orgv[0], aim_orgv[1], aim_orgv[2]}, l = 1e9f;
        if (aim_pt_on) {
            float v[3] = {aim_ptv[0] - org[0], aim_ptv[1] - org[1], aim_ptv[2] - org[2]};
            l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1.0f) for (int i = 0; i < 3; i++) dir[i] = v[i] / l;
        }
        float s = (a[0] - org[0]) * dir[0] + (a[1] - org[1]) * dir[1] + (a[2] - org[2]) * dir[2];
        s = std::max(0.0f, std::min(s, l - 50.0f));
        for (int i = 0; i < 3; i++) a[i] = org[i] + dir[i] * s;
        for (int i = 0; i < 3; i++) write32(g + O_POS + 4 * i, (u32)(s32)lroundf(a[i] * 65536.0f));
    } else if (aim_pt_on) {
        float v[3] = {aim_ptv[0] - a[0], aim_ptv[1] - a[1], aim_ptv[2] - a[2]};
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 150.0f) for (int i = 0; i < 3; i++) dir[i] = v[i] / l;
    }
    float yaw = atan2f(dir[0], dir[2]), pitch = asinf(std::max(-1.0f, std::min(1.0f, -dir[1])));  // up +
    s32 cur = (s32)M.cpu.r[3] >> 16, h = (s32)lroundf(wrap2pi(yaw) / U2R);
    s32 d = ((h - cur) % 4096 + 4096 + 2048) % 4096 - 2048;
    s32 pu = (s32)lroundf(std::max(-1000.0f, std::min(1000.0f, pitch / U2R)));
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    if (log)
        logf("rocket: from %.0f %.0f %.0f pitch %d (game %d) heading %d (game %d)", a[0], a[1], a[2], pu,
             (s32)M.cpu.r[2] >> 16, cur + d, cur);
    M.cpu.r[2] = (u32)(pu << 16);
    M.cpu.r[3] = (u32)((cur + d) << 16);
    return true;
}
static void on_throw_angles() {
    u32 o = player();
    if (!o || M.cpu.r[4] != o) return;
    if (throw_frames <= 0) {
        rocket_angles(o);
        return;
    }
    if (throw_speed > 0) {  // a1 = the grenade's +0x228
        u32 g = M.cpu.r[5] - O_PITCH;
        float units = throw_speed * 150.0f / LOGIC_HZ;  // per logic step
        s32 was = (s32)read32(g + O_SPEED);
        write32(g + O_SPEED, (u32)(s32)lroundf(units * 65536.0f));
        // it leaves from the hand (the game makes it ~2 m ahead along the look): given, or guessed from the player
        float p[3];
        if (throw_pos_on) memcpy(p, throw_pos, sizeof p);
        else {
            float fx, fz;
            forward_xz(throw_yaw, fx, fz);
            p[0] = ang(o, O_POS) + fx * 45, p[1] = ang(o, O_POS + 4) - 1.2f * 150, p[2] = ang(o, O_POS + 8) + fz * 45;
        }
        for (int k = 0; k < 3; k++) write32(g + O_POS + 4 * k, (u32)(s32)lroundf(p[k] * 65536.0f));
        fly_g = g, fly_frames = 0, fly_y0 = p[1], fly_speed_set = units;
        fly_x0 = p[0], fly_z0 = p[2];
        fly_vs = throw_speed * sinf(std::max(-1.02f, std::min(1.02f, throw_pitch)));
        fly_vh = throw_speed * cosf(std::max(-1.02f, std::min(1.02f, throw_pitch)));
        logf("grenade %08x: %.1f m/s at %.0f deg from the hand (%.0f %.0f %.0f), the game's speed was %.1f units", g, throw_speed,
             throw_pitch * 57.3f, p[0], p[1], p[2], was / 65536.0f);
    }
    s32 cur = (s32)M.cpu.r[3] >> 16, h = (s32)lroundf(wrap2pi(throw_yaw) / U2R);
    s32 d = ((h - cur) % 4096 + 4096 + 2048) % 4096 - 2048;
    s32 pu = (s32)lroundf(std::max(-672.0f, std::min(672.0f, throw_pitch / U2R)));
    M.cpu.r[2] = (u32)(pu << 16);
    M.cpu.r[3] = (u32)((cur + d) << 16);
    // in the log at every throw: when it left (frames after Fire; the hand gets the throw's pitch 22-24) and whether
    // the hand had it - a throw leaving at another moment would start from the hand at the player's own pitch
    logf("grenade left %d frames after Fire, hand at the throw's pitch %d frames, pitch %.0f deg (player's %.0f)",
         THROW_FRAMES - throw_frames, hand_pitch_lent, pu * 360.0f / 4096.0f, ((s32)read32(o + O_PITCH) >> 16) * 360.0f / 4096.0f);
    hand_pitch_lent = 0;
    throw_frames = 0;
}
// The mark of a bullet on a wall. The game stops a bullet on its collision blocks, which stand up to ~2 m out from the
// walls and crates drawn, then 0x8004e7a4 (a0 = bullet + 0x318, x y z halfwords) moves that point onto the wall along
// one axis: fine for a shot straight at the wall, but a slanting one got its mark 1.5 m to the side (sniper saves
// 20261114_150250 / 150311: on the crates to the right instead of where the reticle was). At 0x800434c0 (that
// is called) the player's bullet aimed by the hand ray gets the point the ray hits instead - when the game
// stopped it short of that point or near it (not when it flew on past: a soldier the ray hit and the shot missed).
// Set before the call (0x800434b0): the function places the mark itself from the point it is given.
// (Starting the bullet 1 m before the point hit instead let it start inside the block and fly through the crate.)
static struct { u32 obj = 0; u64 frame = 0; float start[3], pt[3]; } shot_mark[4];
static void on_wall_mark() {
    if (read32(A::WALL_MARK) != A::WALL_MARK_W) return;
    u32 b = M.cpu.r[18];  // Underground: the bullet in s2 (MOH s3)
    for (auto &m : shot_mark) {
        if (!m.obj || m.obj != b) continue;
        m.obj = 0;
        if (emu_frame() - m.frame > 50) return;
        float dg = 0, dv = 0;
        for (int j = 0; j < 3; j++) {
            float p = ang(b, O_POS + 4 * j);
            dg += (p - m.start[j]) * (p - m.start[j]), dv += (m.pt[j] - m.start[j]) * (m.pt[j] - m.start[j]);
        }
        dg = sqrtf(dg), dv = sqrtf(dv);
        static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
        if (log)
            logf("wall mark: game %d %d %d (stopped %.0f out), ray hit %.0f %.0f %.0f (%.0f out)%s", (s16)read16(b + O_HIT),
                 (s16)read16(b + O_HIT + 2), (s16)read16(b + O_HIT + 4), dg, m.pt[0], m.pt[1], m.pt[2], dv, dg <= dv + 75 ? " -> there" : "");
        if (dg > dv + 75) return;
        // (and the bullet there: the function takes the mark's height from its position)
        for (int j = 0; j < 3; j++)
            write16(b + O_HIT + 2 * j, (u16)(s16)lroundf(m.pt[j])), write32(b + O_POS + 4 * j, (u32)(s32)lroundf(m.pt[j] * 65536.0f));
        // 0x8004e348 keeps the mark inside the collision triangle hit (its corners' first two coordinates at +0x328,
        // +0x330, +0x338): that one, not the drawn wall the point is on, put it 0.45 m higher - made wide round it
        for (int k = 0; k < 3; k++)
            for (int j = 0; j < 2; j++) {
                float c = m.pt[j] + (k == 2 ? 0.0f : k == 0 ? -2000.0f : 2000.0f);
                write16(b + O_HITTRI + 8 * k + 2 * j, (u16)(s16)std::max(-32768.0f, std::min(32767.0f, c)));
            }
        return;
    }
}
static void on_bullet_dir() {
    u32 c = ctrl_block(player());
    // the grenade leaves through here too, towards the player's aim point (as a bullet): its throw direction, not the
    // hand's pointing (the hand holding a grenade points anywhere) - with the angles (on_throw_angles) it then flies as
    // the game throws when the player looks that way
    bool throwing = throw_aim_pending && throw_frames > 0;
    if (getenv("PSXVR_AIMLOG"))
        logf("bullet dir call: a0 %08x a1 %08x ra %08x ctrl+aimpt %08x", M.cpu.r[4], M.cpu.r[5], M.cpu.r[31], c ? c + C_AIMPT : 0);
    if ((!aim_on && !throwing) || !c || (M.cpu.r[5] & 0x1fffff) != ((c + C_AIMPT) & 0x1fffff)) return;
    u32 A = M.cpu.r[4], B = M.cpu.r[5];
    float a[3], b[3];
    for (int i = 0; i < 3; i++) a[i] = (s32)read32(A + 4 * i) / 65536.0f, b[i] = (s32)read32(B + 4 * i) / 65536.0f;
    float d = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
    d = std::max(d, 1000.0f);
    float ay = throwing ? throw_yaw : aim_yaw, ap = throwing ? std::max(-1.02f, std::min(1.02f, throw_pitch)) : aim_pitch;
    float cp = cosf(ap);
    float dir[3] = {sinf(ay) * cp, -sinf(ap), cosf(ay) * cp};  // heading right +, y down
    // the point the ray hits (when it hits something more than ~1 m from the muzzle): straight there, no parallax
    // between the hand and the game's own muzzle
    if (throwing) throw_aim_pending = false;
    else if (aim_pt_on) {
        float v[3] = {aim_ptv[0] - a[0], aim_ptv[1] - a[1], aim_ptv[2] - a[2]};
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l > 150.0f) for (int i = 0; i < 3; i++) dir[i] = v[i] / l;
    }
    // The bullet (a0 = its position, just copied from the control block +0x198) starts 3-5 m ahead of the game's eye
    // along the view, not at the hand: aimed from there only by direction (nothing hit within reach: a far target,
    // the sky) it flew parallel to the hand's line, 0.5-0.7 m off it at any distance when the gun pointed away from
    // the head's direction (sniper saves 184131-185246). It is put on the hand's line (the point of that line nearest
    // its start, not past what the ray hits) and sent along it.
    if (!throwing && aim_org_on && M.cpu.r[31] == A::BULLET_DIR_RET) {
        float o[3] = {aim_orgv[0], aim_orgv[1], aim_orgv[2]}, u[3];
        if (aim_pt_on) {
            float v[3] = {aim_ptv[0] - o[0], aim_ptv[1] - o[1], aim_ptv[2] - o[2]};
            float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1.0f) for (int i = 0; i < 3; i++) u[i] = v[i] / l;
            else for (int i = 0; i < 3; i++) u[i] = dir[i];
            float s = (a[0] - o[0]) * u[0] + (a[1] - o[1]) * u[1] + (a[2] - o[2]) * u[2];
            s = std::max(0.0f, std::min(s, l - 50.0f));
            for (int i = 0; i < 3; i++) a[i] = o[i] + u[i] * s, dir[i] = u[i];
        } else {
            float cp2 = cosf(aim_pitch);
            float w[3] = {sinf(aim_yaw) * cp2, -sinf(aim_pitch), cosf(aim_yaw) * cp2};
            float s = std::max(0.0f, (a[0] - o[0]) * w[0] + (a[1] - o[1]) * w[1] + (a[2] - o[2]) * w[2]);
            for (int i = 0; i < 3; i++) a[i] = o[i] + w[i] * s, dir[i] = w[i];
        }
        for (int i = 0; i < 3; i++) write32(A + 4 * i, (u32)(s32)lroundf(a[i] * 65536.0f));
    }
    if (M.cpu.r[6] > O_PITCH && M.cpu.r[31] == A::BULLET_DIR_RET)  // a2 = the bullet's +pitch
    {
        dbg_bullet = M.cpu.r[6] - O_PITCH, track_bullet(dbg_bullet);
        if (player_shot_frame != emu_frame()) shots_fired++;  // (the shotgun's pellets: one shot)
        player_shot_frame = emu_frame();
    }
    // the bullet's start and the point the ray hits, for its mark on a wall (on_wall_mark)
    if (!throwing && aim_pt_on && M.cpu.r[6] > O_PITCH && M.cpu.r[31] == A::BULLET_DIR_RET) {
        int k = 0;
        for (int i = 1; i < 4; i++)
            if (shot_mark[i].frame < shot_mark[k].frame) k = i;
        shot_mark[k].obj = M.cpu.r[6] - O_PITCH, shot_mark[k].frame = emu_frame();
        memcpy(shot_mark[k].start, a, sizeof a), memcpy(shot_mark[k].pt, aim_ptv, sizeof aim_ptv);
    }
    for (int i = 0; i < 3; i++) aim_saved[i] = read32(B + 4 * i);
    for (int i = 0; i < 3; i++) write32(B + 4 * i, (u32)(s32)lroundf((a[i] + dir[i] * d) * 65536.0f));
    aim_lent = true;
    aim_pt = B;
    static const bool log = getenv("PSXVR_AIMLOG") != nullptr;
    if (log) logf("aim: origin %.0f %.0f %.0f point was %.0f %.0f %.0f -> dir %.3f %.3f %.3f x %.0f", a[0], a[1], a[2], b[0], b[1], b[2], dir[0], dir[1], dir[2], d);
}
static void on_bullet_dir_ret() {
    if (!aim_lent) return;
    aim_lent = false;
    for (int i = 0; i < 3; i++) write32(aim_pt + 4 * i, aim_saved[i]);
}
void set_aim(bool on, float yaw, float pitch_up) { aim_on = on, aim_yaw = yaw, aim_pitch = pitch_up; }
void set_aim_point(bool on, float x, float y, float z) { aim_pt_on = on, aim_ptv[0] = x, aim_ptv[1] = y, aim_ptv[2] = z; }
void set_aim_origin(bool on, float x, float y, float z) { aim_org_on = on, aim_orgv[0] = x, aim_orgv[1] = y, aim_orgv[2] = z; }

// The hand's barrel line (the muzzle and the shot's direction: at what the aim ray hits, else the hand's yaw / pitch)
// in a captured frame's camera space (camera units = world x 2; x right, y down unscaled, z forward). Game world ->
// the frame's level camera (heading h: right (cos h, -sin h), forward (sin h, cos h), the inverse of vr_main's
// aim point) -> its pitch.
static bool glow_line(const CapFrame &fr, float o[3], float d[3]) {
    if (!aim_on || !aim_org_on || !fr.game_cam_valid) return false;
    float w[3];
    if (aim_pt_on) {
        float v[3] = {aim_ptv[0] - aim_orgv[0], aim_ptv[1] - aim_orgv[1], aim_ptv[2] - aim_orgv[2]};
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (l < 1.0f) return false;
        for (int i = 0; i < 3; i++) w[i] = v[i] / l;
    } else {
        float cp = cosf(aim_pitch);
        w[0] = sinf(aim_yaw) * cp, w[1] = -sinf(aim_pitch), w[2] = cosf(aim_yaw) * cp;
    }
    cam_dir(fr, aim_orgv, o, true);
    cam_dir(fr, w, d, false);
    return true;
}

// A game world point (world units, y down; point = true) or direction -> a captured frame's camera space (camera
// units = world x 2; x right, y down unscaled, z forward): the frame's heading h (right (cos h, -sin h), forward
// (sin h, cos h)), then its pitch.
static void cam_dir(const CapFrame &fr, const float w[3], float out[3], bool point) {
    float h = fr.game_cam[5] * (6.2831853f / 65536.0f), fp = fr.cam_pitch * (6.2831853f / 65536.0f);
    float D[3] = {w[0], w[1], w[2]};
    if (point) D[0] = 2 * w[0] - fr.game_cam[0], D[1] = 2 * w[1] - fr.game_cam[1], D[2] = 2 * w[2] - fr.game_cam[4];
    float X = cosf(h) * D[0] - sinf(h) * D[2], Z = sinf(h) * D[0] + cosf(h) * D[2], Y = D[1];
    // level scene (x, up, back) -> the pitched one: mat_rot_x(-fp)
    float up = -Y, back = -Z, a = -fp;
    float up2 = cosf(a) * up - sinf(a) * back, back2 = sinf(a) * up + cosf(a) * back;
    out[0] = X, out[1] = -up2, out[2] = -back2;
}

// (development) a game world point -> the frame's scene space (metres from the frame's eye: x right, y up, z back)
bool world_to_scene(const CapFrame &fr, const float w[3], float out[3]) {
    if (!fr.game_cam_valid) return false;
    float c[3];
    cam_dir(fr, w, c, true);
    const float U = scene::UNITS_PER_METER;
    out[0] = c[0] / U, out[1] = -c[1] / U, out[2] = -c[2] / U;
    return true;
}

// Where the player's bullets stopped (game world units), for the hit puffs (world_extra): up to 8 bullets followed
// from their shot (on_bullet_dir) until their +0x14 gets 0x08000000 (stopped: save 184147), at most 40 frames.
static struct { u32 obj = 0; u64 from = 0; float start[3], last[3]; int still = 0; } shot_track[8];
static struct { float p[3]; u64 frame = 0; bool on = false; } impacts[8];
static void track_bullet(u32 b) {
    int k = 0;
    for (int i = 1; i < 8; i++)
        if (shot_track[i].from < shot_track[k].from) k = i;
    shot_track[k].obj = b, shot_track[k].from = emu_frame(), shot_track[k].still = 0;
    for (int j = 0; j < 3; j++) shot_track[k].start[j] = shot_track[k].last[j] = (s32)read32(M.cpu.r[4] + 4 * j) / 65536.0f;
}
static void impacts_frame() {
    u64 f = emu_frame();
    for (auto &t : shot_track) {
        if (!t.obj) continue;
        if (f - t.from > 40) { t.obj = 0; continue; }
        // stopped: its flag (a hit on the ground) or still for 3 frames after moving (a hit on a soldier keeps the flag
        // clear: save 163257; in flight it moves every other frame, the game's 25 a second)
        float p[3];
        for (int j = 0; j < 3; j++) p[j] = ang(t.obj, O_POS + 4 * j);
        bool still = p[0] == t.last[0] && p[1] == t.last[1] && p[2] == t.last[2];
        bool moved = p[0] != t.start[0] || p[1] != t.start[1] || p[2] != t.start[2];
        memcpy(t.last, p, sizeof p);
        t.still = still && moved ? t.still + 1 : 0;
        if (!(read32(t.obj + 0x14) & 0x08000000) && t.still < 3) continue;
        int k = 0;
        for (int i = 1; i < 8; i++)
            if (impacts[i].frame < impacts[k].frame) k = i;
        for (int j = 0; j < 3; j++) impacts[k].p[j] = ang(t.obj, O_POS + 4 * j);
        impacts[k].frame = f, impacts[k].on = true;
        t.obj = 0;
    }
}

// A hit puff (page 0x02f, CLUT 0x3eff, a ~16 x 8 pixel see-through square drawn straight on the screen, no 3D: save
// 163257, after every hit on the soldier on the bridge) -> 3D: at the recent impact (last 60 frames) whose point
// projects nearest its middle (within 48 pixels), 10 cm towards the eye, its pixel size at that depth (the game's H).
static bool hit_puff_place(const CapFrame &fr, const CapPrim &p, float y_scale, float pos[4][3]) {
    if (!fr.game_cam_valid) return false;
    float cx = 0, cy = 0;
    for (int k = 0; k < 4; k++) cx += (p.v[k].sx - p.off_x) * 0.25f, cy += (p.v[k].sy - p.off_y) * 0.25f;
    float H = (float)fr.gte_h, Hg = (float)fr.gte_h_game, ofx = fr.gte_ofx / 65536.0f, ofy = fr.gte_ofy / 65536.0f;
    u64 f = emu_frame();
    int best = -1;
    float best_d = 48.0f * 48.0f, bc[3] = {0, 0, 0};
    for (int i = 0; i < 8; i++) {
        if (!impacts[i].on || f - impacts[i].frame > 60) continue;
        float c[3];
        cam_dir(fr, impacts[i].p, c, true);
        if (c[2] < 20) continue;
        float sx = ofx + c[0] * H / c[2], sy = ofy + c[1] * y_scale * H / c[2];
        float d2 = (sx - cx) * (sx - cx) + (sy - cy) * (sy - cy);
        if (getenv("PSXVR_AIMLOG"))
            logf("puff at %.0f %.0f: impact %d (%.0f %.0f %.0f, %llu frames ago) cam %.0f %.0f %.0f -> screen %.0f %.0f", cx, cy, i,
                 impacts[i].p[0], impacts[i].p[1], impacts[i].p[2], (unsigned long long)(f - impacts[i].frame), c[0], c[1], c[2], sx, sy);
        if (d2 < best_d) best_d = d2, best = i, memcpy(bc, c, sizeof bc);
    }
    if (best < 0) return false;
    float l = sqrtf(bc[0] * bc[0] + bc[1] * bc[1] + bc[2] * bc[2]);
    float pull = std::min(0.1f * scene::UNITS_PER_METER, l * 0.5f) / l;
    for (float &c : bc) c -= c * pull;
    for (int k = 0; k < 4; k++) {
        float dx = (p.v[k].sx - p.off_x) - cx, dy = (p.v[k].sy - p.off_y) - cy;
        pos[k][0] = bc[0] + dx * bc[2] / Hg;
        pos[k][1] = bc[1] + dy * bc[2] / (Hg * y_scale);
        pos[k][2] = bc[2];
    }
    return true;
}

// A save loaded while running (VR options' "Load save"): what the module kept of the game from the frames before is
// stale (the loaded RAM is another moment, maybe another level): the player's heading is taken from the game again (a
// placement), nothing written back, no throw in flight, the reload not in progress, the sky's colours learnt again.
void on_state_loaded() {
    last_real_weapon = 0;
    placement = true;
    world_frame = ~0ull, world_skip = 2;  // (the rest of the loaded frame in the game's own buffer: on_world_call)
    written = false, have_last_pos = false;
    throw_frames = 0, throw_aim_pending = false, thr_body_now = false, fly_g = 0, fly_frames = 0;
    reloading = false, reload_forget = true;
    for (bool &k : sky_known) k = false;
    sky_frames_without = 1000;
    have_eye = false, rolled_view = false, drawn_y = -100;
}
}  // namespace game
