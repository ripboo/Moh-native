// VR hands: the hands follow the controllers (fingers close with grip and trigger), one may hold the pistol, and a
// faint ray from the aiming hand shows where it points.
#pragma once
#include <d3d11.h>
#include <vector>

#include "xmath.h"

namespace vrhands {

struct HandState {
    bool valid = false;
    Mat4 grip;            // controller grip pose (LOCAL)
    Mat4 aim;             // controller aim pose (LOCAL): the aim ray runs along its -Z
    float trigger = 0;    // 0..1 index finger
    float squeeze = 0;    // 0..1 other fingers
    float open = 0;       // 0..1 hand flung open (fingers straight)
    bool point = false;   // index straight out (pointing)
    bool pistol = false;  // the hand holds the pistol (fingers round its grip, index on the trigger)
    float kick = 0;       // 0..1 recoil of the pistol (a shot just left it)
    float reload = 0;     // 0..1 the weapon turned in the hand for a reload (muzzle down, on its side)
    float mag_reload = 0; // -1..1 a pistol's reload by the other hand: the pistol tilted a little towards it (sign: the
                          // weapon hand, + right); replaces the turn for the weapons with a magazine in the grip
    float ray_len = 4;    // metres of aim ray drawn; with dot, a bright dot where it ends (what it hits)
    bool ray_dot = false;
    bool no_gun = false;  // pistol: the fingers round a grip, no weapon drawn in it (the Big Joe 5's rear grip, 30/11)
};
// The pistol held by a hand: barrel along the controller's aim -Z, grip through the fist. Muzzle pose (LOCAL, -Z out).
Mat4 pistol_muzzle(const HandState &h);
Mat4 gun_frame(const HandState &h);  // the held weapon model's frame (LOCAL; -Z along the barrel, +Y up, at the fist)

// A textured pistol model (a game's own weapon) used instead of the built-in one: nverts vertices of triangles, each
// x y z, nx ny nz, u v (metres, in the pistol frame: -Z barrel, +Y up, origin at the fist), texture tw x th RGBA (alpha 0
// = transparent). nullptr = the built-in pistol. The pointer must stay valid.
struct PistolModel {
    int tw, th;
    const unsigned char *rgba;
    int nverts;
    const float *mesh;
    float muzzle_y = 0.066f, muzzle_z = -0.152f;  // where the barrel ends (the aim ray starts there)
    bool flame = false;  // a burning flame drawn at flame_p (the bottle bomb's rag: draw_flame, model frame metres)
    float flame_p[3] = {0, 0, 0};
    float muzzle_x = 0.0f;  // (a model shifted sideways in the hand: the barrel off the fist's centre)
    // the spent cases: where they leave (the ejection port), which way (model frame, normalised when used), their size
    // (case_len 0: none - rockets, grenades) and colour; a pump gun throws its case out when pumped, not at the shot
    float eject[3] = {0, 0, 0}, eject_dir[3] = {1, 0.8f, 0.2f};
    float case_r = 0, case_len = 0;
    unsigned case_rgb = 0xb5913c;
    bool eject_on_pump = false;
    float eject_speed = 0;  // m/s the case leaves at (0: 2-3 m/s, thrown well clear); a slow one drops out
    // a magazine in the grip (pistols): the bottom of its well, the way up into the grip, its size
    bool mag = false;
    float mag_base[3] = {0, 0, 0}, mag_axis[3] = {0, 1, 0};
    float mag_len = 0.11f, mag_depth = 0.03f, mag_width = 0.013f;
    // (the Sten's) mag_base is the magazine's outer end when in, mag_inside how much of it goes into the gun (0: all
    // of it, a pistol's); mag_outside: the magazine is drawn by the VR as boxes (not in the mesh), mag_plain: no witness
    // holes; mag_hold: how far along it from its base the other hand holds it (the gun with both hands)
    float mag_inside = 0;
    bool mag_outside = false, mag_plain = false;
    float mag_hold = 0;
    // (with mag_hold) the hold reaches down the magazine to mag_hold_lo from its base: the zone a bar along it, not a
    // point (3 Dec, the MP 40's); below 0: the point alone
    float mag_hold_lo = -1;
    // a curved magazine (the StG 44's): straight for mag_straight from its top, then bent forward (towards the gun's
    // muzzle when in) by mag_curve radians over the rest; drawn so by the VR
    float mag_curve = 0, mag_straight = 0;
    // where the fist holds it (model frame, metres; 0: at the origin): the Big Joe 5 is held fixed by its fore grip, the
    // model's origin staying at its pistol grip (30/11)
    float fist_at[3] = {0, 0, 0};
    // a closed bolt (the StG 44's): the magazine comes out and goes in with the handle forward; a full one put in is
    // loaded when the handle is pulled right back and let go (it springs forward: no notch to hook it in)
    bool bolt_closed = false;
    // a cocking handle (the Sten's) drawn by the VR: its knob stands out of a slot in a round receiver (axis at x 0,
    // y bolt_axis_y; the slot's floor at radius bolt_floor), at rest at z bolt_z and angle bolt_a0 about the axis (0:
    // +x, the right); back by bolt_travel (+z); hooked in the safety notch it is turned up to bolt_a1
    bool bolt = false;
    float bolt_axis_y = 0, bolt_z = 0, bolt_floor = 0.015f, bolt_a0 = 0.3f, bolt_a1 = 0.8f, bolt_travel = 0.1f;
    // where the other hand takes the knob / holds the gun (the magazine's hold point), moved from them by these (model
    // coordinates, m: x right, y up, z back - the MP 40's zones tuned in the headset)
    float bolt_grab_off[3] = {0, 0, 0}, hold_off[3] = {0, 0, 0};
    // the index finger on the trigger: its curl (radians, at the trigger let go) and how much more pulling it adds;
    // index_curl < 0: the hand's own (0.45 + 0.45)
    float index_curl = -1, index_pull = 0.45f;
    float index_splay = 0;  // the index turned at its base about the bone's Y (radians; on a pistol: + raises it)
    float index_roll = 0;   // ... and about the bone's X
    float index_bend = 0;   // the last two joints bent that much more (the finger along the frame, its end on the trigger)
    int tex_rev = 0;  // changed when rgba changes (the texture is uploaded again)
    // texture detail over the palette colours (5 Dec, the G43 first): detail_n tiles of detail_px x detail_px side by side (RGBA, RGB
    // a factor x 128 over the face's colour); slot_tile: for each palette slot (the texture's 16 colours) its tile or
    // -1 (flat); tile_m: the size of each tile on the weapon, metres along the barrel (z) and across. Each face takes
    // the tile laid flat on it from the side it faces most (x: z and y, y: z and x, z: x and y), repeated.
    const unsigned char *detail = nullptr;
    int detail_n = 0, detail_px = 16;  // (detail_px: each tile's texels a side)
    signed char slot_tile[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    float tile_m[8][2] = {};
};
void set_pistol_model(const PistolModel *m);
void set_hold_at_origin(bool b);
const PistolModel *held_model();
// a weapon model drawn anywhere (its frame: as in the fist - the belt's grenades, 5 Dec)
void draw_model(const Mat4 &view_proj, const PistolModel *m, const Mat4 &pose, bool srgb);  // the model set (nullptr: the built-in pistol)

bool init(ID3D11Device *dev, ID3D11DeviceContext *ctx);
// Draw both hands into the bound target (depth tested); ray_hand = hand showing the aim ray (-1 = none).
void draw(const Mat4 &view_proj, const HandState hands[2], int ray_hand, bool srgb);
// Lit boxes (LOCAL poses; sizes in metres): spent cases, magazines
// shape (3 Dec): 0 a box; 1 a round bar along z (sx, sy its diameters, sz its length, flat ends); 2 the same with its
// -z end rounded (a half ball: a shell's tip)
// (mat: a texture of the weapons' over its colour - its tile, 1 the metal: the magazines, 5 Dec; -1 flat)
struct Box3 { Mat4 pose; float sx, sy, sz; unsigned rgb; int shape = 0; int mat = -1; };
// the weapons' textures (tiles of px x px side by side, RGB a factor x 128; each tile's size in metres), for the boxes
void set_detail_atlas(const unsigned char *rgba, int n, int px, const float (*tile_m)[2]);
void draw_boxes(const Mat4 &view_proj, const Box3 *b, int n, bool srgb);
// A pistol's reload with the other hand (t 0..1 over the game's reload): where the other hand's grip is (LOCAL) and how
// far it has left its tracked place for it (0..1); the new magazine's pose and whether it is still to be drawn in the
// hand; the magazine's pose in the well (the old one falling out at the start). False: the held model has no magazine.
struct MagReload { Mat4 grip; float blend = 0; bool mag_shown = false; Mat4 mag; Mat4 old_mag; float size[3]; };
bool mag_reload_pose(const HandState &gun, const HandState &other, float t, MagReload &out);
// The held model's magazine well (LOCAL): origin at the well's bottom, +Y up into the grip, +Z towards the gun's back;
// the magazine's size (width, length, depth). False: no magazine in this model.
bool magwell_frame(const HandState &gun, Mat4 &well, float size[3]);
// A magazine held in a fist (LOCAL, its centre; +Y towards its top, the bullets' end): the fist round its lower end
Mat4 mag_in_fist(const HandState &hand, float mag_len);
// The held model's frame (LOCAL): the model's coordinates (fist at the origin, -Z along the barrel) in the room
Mat4 model_frame(const HandState &gun);
// The cocking handle's knob (LOCAL): origin where it stands out of the slot, +X out of the gun; p 0 (forward) .. 1 (back)
Mat4 bolt_frame(const HandState &gun, float p, float up);  // up 0 (in the slot) .. 1 (hooked in the notch)
// Its look: a spool (a flared foot, a narrow neck, a wide head with a hollow top)
void knob_look(std::vector<Box3> &out, const Mat4 &k);
// The press camera (the papers' item, 27/11): a 4 x 5 folding camera with its flash, held by the strap on its left side
// in the hand whose frame is given (LOCAL; -Z forward, as an aim pose), its lens forward. flash 0..1: the bulb lit.
void camera_look(std::vector<Box3> &out, const Mat4 &hand, float flash = 0);
// The camera's lens (LOCAL: at its front glass, X right, Y up, looking along -Z) and the screen on its back that shows
// what the lens sees (a quad model: x and y -1..1 scaled to the screen, facing back)
void camera_frames(const Mat4 &hand, Mat4 &lens, Mat4 &screen);
// A magazine's look besides its body (m: its centre, +Y its top): base plate, witness holes, the top round / follower
void mag_look(std::vector<Box3> &out, const Mat4 &m, float sx, float sy, float sz, int rounds, bool plain = false);
// A small lit ball (LOCAL position, radius m, colour 0xRRGGBB): the simulated grenade throw
// a small animated flame standing on base (world, metres), rising along world +y; t in seconds
void draw_flame(const Mat4 &view_proj, const float base[3], float t, float scale, bool srgb);
void draw_ball(const Mat4 &view_proj, const float pos[3], float radius, unsigned rgb, bool srgb);

}  // namespace vrhands
