// Game-specific knowledge for the 3D capture / VR layer (Medal of Honor: Underground). The core (src/core) and the renderer
// (src/vr/scene.cpp) stay generic; the VR frontend (src/vr/vr_main.cpp) uses this interface.
#pragma once
#include <cstdint>
#include "../core/capture.h"

namespace game {

// Called once at boot: code hooks (cpu_add_hook), the world's projection centre, ...
bool module_on();  // always true (it was a switch while the addresses were being ported from MOH)
void install_capture_hooks();
extern bool g_view_log;  // --view-log: log the drawn view
// Headless runs (--frames): called after each emulated frame (development tests)
void headless_frame(int frame);
// Around each emulated frame (VR emulation thread and headless runs): pre_frame writes the body heading, post_frame
// notices when the game itself placed / turned the player.
void pre_frame();
void post_frame();

// Angles: radians, yaw growing to the right (0..2pi, the game world's heading turned to the VR convention), pitch up +.
// Drawn view: absolute (set_view_abs) or relative to the game's own view (set_view). Frames are stamped with the view
// they were drawn with (CapFrame::game_cam: eye x / y / z at [0] / [1] / [4] in camera units, yaw 65536 per turn at [5];
// cam_pitch).
void set_view(float yaw_right, float pitch_up, bool level_roll = true);
void set_view_abs(float yaw, float pitch_up);
void clear_view();
// The player controls the first-person view (false while a scripted camera flies, in menus and movies)
bool in_control();
bool paused();
bool weapon_reloading();
unsigned player_shots();
// Manual reload: the game does not reload by itself when the magazine runs out (VR: the hand puts a new one in)
void set_manual_reload(bool on);
void set_manual_mode(bool on);
int player_health();
int weapon_capacity(int w);  // a full magazine's rounds for weapon type w (the game's table; 0 unknown)  // the player's health (its object +0x10a; -1 no player)  // the VR's "Reload: MANUAL": the weapons reloaded by hand are not reloaded on raising them
void set_reload_by_hand(bool on);  // Square now comes from the hand's magazine: it may reload
void on_state_loaded();  // a save was loaded while running: forget what was kept of the game
int weapon_mag();      // rounds in the held weapon's magazine (-1: none)
int weapon_reserve();  // rounds in reserve for it
bool action_available();  // something to use in front (doors, switches, vehicles): Square would use it
int weapon_mag_out();             // the magazine taken out: its rounds back to the reserve, the gun at 0 (returns them)
void weapon_mag_in(int rounds);   // the same magazine put back: its rounds from the reserve into the gun  // the player's shots so far (a bullet left the gun; one for the shotgun's pellets)
bool weapon_empty();  // the held weapon has no round left (magazine and reserve 0): Fire is the game's melee blow  // the held weapon is being reloaded (it does not fire): see game.cpp
// VR, on a fixed gun: the player's body at the head (game world x / z): the game keeps it at the gunner's place, 1 m
// behind the pivot along the barrel; the enemies shoot at the body - it is put where the player really is
void set_mounted_body(bool on, float x, float z, bool rel = false);  // (rel: from the gun's pivot)
bool on_ladder();  // the player is on a ladder (control block +0x8c = 0): see stick_walk  // the pause menu is up (0x8009ac04): the game draws it over the world, shown on the virtual screen
// Number of 3D frames the game has drawn
unsigned long long render_count();
// The body (the camera rig the analog stick walks along): its heading, and keeping it on the gaze while in control
float player_heading();
void set_body_heading(bool on, float yaw = 0);
// The body's look pitch (radians, up +; the game limits it to ~59 degrees), written with the heading
void set_body_pitch(float pitch_up);
// True once when the game itself placed / turned the player (new level, scripted move): the frontend turns its world
bool take_placement();
bool take_level_start();  // a level started (since the last call)
// a save state loaded: not a level start; the weapons loaded in its level (saved with it: loaded_mask; -1 unknown:
// those with rounds in their magazine)
void save_loaded(long mask);
unsigned loaded_mask();
void level_started();     // (the weapons raised in it forgotten: each loaded by the game the first time)
// The eye of the last drawn frame (x, z in camera units: UNITS_PER_METER per metre) and the forward direction of a yaw
bool eye_xz(float &x, float &z);
// The player's position now (x, z in camera units; the eye of the next frame), read from the game's object
bool player_xz(float &x, float &z);
bool player_feet_y(float &y);  // the player's feet height (camera units = world x 2, y down)
// Room scale: the stick deflection (0..1) that makes the player walk at this speed (metres per second; the game's own
// curve, measured), the slowest speed it walks at, and the emulated frames a stick change takes to show in the position
float stick_for_speed(float m_per_s, bool forward = true);  // forward / back walk, or sideways
float min_walk_speed();
float speed_for_stick(float m);  // forward walking speed (m/s) for a stick pushed m (0..1)
float speed_for_stick_axis(float m, bool forward);  // the same along one axis: forward / back, or sideways
float run_speed();  // the VR run (left stick click), m/s: the game's forward top speed
constexpr int MOVE_LATENCY_FRAMES = 3;
// Underground (NTSC): 60 video frames a second, the game's logic and drawing every other one (30 steps a second;
// MOH PAL: 50 / 25)
constexpr float LOGIC_HZ = 30.0f;
// room scale (VR frontend): the player starts following the head when it is this far (horizontally) from the eye, and
// keeps following until this close (room_follow itself stops within 2.5 cm)
constexpr float ROOM_START_M = 0.05f, ROOM_KEEP_M = 0.02f;
void forward_xz(float yaw, float &fx, float &fz);
// The game's view of the last drawn frame
float game_pitch_up();
float game_heading();
// Shots fired from now on go towards this direction (absolute yaw, pitch up) instead of the view's (hand aim)
void set_aim(bool on, float yaw = 0, float pitch_up = 0);
// ... and exactly at this point of the game world (world units, y down) when known (what the aim ray hits)
void set_aim_point(bool on, float x = 0, float y = 0, float z = 0);
// ... from the line through this point (the hand's muzzle in the game world, world units, y down)
void set_aim_origin(bool on, float x = 0, float y = 0, float z = 0);
// The captured picture is a movie / full-screen picture (no hands, no pointer)
bool movie_frame(const psx::CapFrame &fr, const uint16_t *vram);
// (development) a game world point -> the frame's scene space (metres from its eye: x right, y up, z back)
void dump_weapon_meshes(const char *dir);  // (development) PSXVR_MESH_DUMP=dir
bool world_to_scene(const psx::CapFrame &fr, const float w[3], float out[3]);
bool picture_feedback();
int equipped_weapon();
// The game's weapon numbers (control block +0x1c8)
// equipped_weapon(): 0x100 + the weapon's type (control block byte +0x55): M1 Garand 12, MP 40 1, hand grenade 3,
// Winchester 1897 4 (the slot at +0x1c8 is shared: the Garand and the Winchester are both slot 7)
constexpr int WPN_GARAND = 0x10c, WPN_MP40 = 0x101, WPN_GRENADE = 0x103, WPN_WINCHESTER = 0x104;
// mission 2 (infiltration): the identity papers 7, the Walther PPK with its suppressor 9
constexpr int WPN_PAPERS = 0x107, WPN_PPK = 0x109;
constexpr int WPN_SPRINGFIELD = 0x105;
constexpr int WPN_THOMPSON = 0x106;  // Thompson M1 (type byte 6: save 20261112_204220)
constexpr int WPN_P38 = 0x100;
constexpr int WPN_BAZOOKA = 0x102;  // M9A1 Bazooka (type byte 2: save 20261113_134734)
constexpr int WPN_BAR = 0x10b;  // Browning Automatic Rifle M1918A2 (type byte 11: save 20261113_104303)
constexpr int WPN_M1911 = 0x108;  // Colt M1911A1 (type byte 8: save 20261113_100659, 7 rounds)  // Walther P38 (type byte 0: save 20261112_081351, 8 rounds)
// Underground's new weapons (type byte at control block +0x5d; saves states/msn*.st, cycling with Circle):
constexpr int WPN_PANZERFAUST = 0x10d;   // Panzerfaust 60 (13: missions 4 and 6, one rocket at a time)
constexpr int WPN_CROSSBOW = 0x10e;      // Big Joe 5 crossbow (14: the dart on the HUD, the train, mission 3; first taken for a Panzerschreck)
constexpr int WPN_BOTTLE = 0x10f;        // the bottle bomb (15: two green bottles on the HUD; thrown)
constexpr int WPN_STEN = 0x110;          // Sten Mk II (16: the magazine out to the left, 30 rounds)
constexpr int WPN_STG44 = 0x111;         // Sturmgewehr 44 (17: 30 rounds)
bool weapon_is_rocket(int weapon);       // fired as a rocket (bazooka, Panzerfaust, Panzerschreck): aimed by the hand
bool weapon_on_shoulder(int weapon);     // carried on the shoulder (bazooka, Panzerschreck)
constexpr int WPN_STICKGRENADE = 0x10a;  // Model 24 Stielhandgranate (thrown as the hand grenade)  // Springfield M1903A4 with the M84 telescopic sight
// A telescopic sight on the weapon's VR model (model frame, metres): its axis height, the eyepiece's and the objective's
// z, the eyepiece glass radius, the magnification
struct WeaponScope { float y, z_eye, z_obj, r_eye, mag; };
bool weapon_scope(int weapon, WeaponScope &out);
bool weapon_is_grenade(int weapon);
// The belt (5 Dec): the grenades / bottle bombs the player has with something left (types as equipped_weapon, their
// counts); the weapon change (Circle) passes them by. want_weapon: the next change takes that one (0: none asked)
int belt_weapons(int out[3], int count[3]);
void want_weapon(int weapon);
bool weapon_switching();  // a weapon change under way (its slot set, the new one not yet raised)
// the Winchester's slide pulled back that far (metres): shown on the model in the hand
void weapon_slide(float back_m);
float camera_flash();  // the game's white flash of a photo in the last frame (0..1; its full-screen quad, hidden)
void papers_shown(float t);  // the papers' model: 0 shut in the fist .. 1 shown (turned to the front and open)
// The Winchester: a shot sent (its own pump sound will be held back), the slide worked by hand (that sound now)
void weapon_fired();
void weapon_pumped();
void crossbow_wound(int steps);  // the Big Joe 5's windlass turned by hand: steps eighths of a turn (its sound)
void set_panzerfaust_empty(bool e);  // the Panzerfaust drawn fired (its tube alone)
// Throw the grenade in hand along (game yaw, pitch up): the body takes that direction for a moment and Fire is pressed
// while throw_fire() is true (the frontend adds it to the pad)
// speed_ms > 0: the grenade leaves at that speed (and follows the real throw's height until it touches something);
// pos: where the hand let it go (game world units), else in front of the player at hand height
void start_throw(float yaw, float pitch_up, float speed_ms = 0, const float *pos = nullptr);
// The game's pitch and speed (m/s) for a throw at the arm's pitch landing that far (metres)
void throw_plan(float metres, float arm_pitch, float &pitch, float &speed);
bool throw_fire();
// The grenade's reach (fixed force): from throw_min_m() to throw_max_m(); the pitch that sends it that far
float throw_min_m();
float throw_max_m();
float throw_pitch_for(float metres);
// Fixed machine gun: true while the player is on one; its aim (game yaw, pitch up) set before each frame (VR: the hands)
bool on_mounted_gun();
// the frontend: Square is sent now by the hands taking the fixed gun (not by the reload button): only that Square
// gets the player on a gun
void square_from_hands(bool on);
bool mounted_gun_xz(float &x, float &z);  // its pivot, world units
// (vehicle: set to whether it is a vehicle's gun - the sidecar's: its object +0x0c 0x13000428, the fixed ones'
// 0x03038000; 5 Dec, saves 20261205_001532 and 180548)
bool gun_near(float p[3], float *heading = nullptr, bool *vehicle = nullptr);  // the gun the player is on, or the nearest within 4 m: its pivot (world units, y down)
void set_mounted_aim(bool on, float yaw = 0, float pitch_up = 0);
const void *weapon_model(int weapon);  // a vrhands::PistolModel, or nullptr (the built-in weapon)

// Pad layout (PsyQ PadRead bits)
enum : unsigned short {
    PAD_L2 = 1 << 0, PAD_R2 = 1 << 1, PAD_L1 = 1 << 2, PAD_R1 = 1 << 3,
    PAD_TRI = 1 << 4, PAD_CIR = 1 << 5, PAD_X = 1 << 6, PAD_SQR = 1 << 7,
    PAD_SEL = 1 << 8, PAD_L3 = 1 << 9, PAD_R3 = 1 << 10, PAD_START = 1 << 11, PAD_UP = 1 << 12, PAD_RIGHT = 1 << 13,
    PAD_DOWN = 1 << 14, PAD_LEFT = 1 << 15,
};
// The game's controls (default configuration, measured in game): DualShock analog - left stick y walk forward / back,
// left stick x turn, right stick x strafe, right stick y look up / down.
constexpr unsigned short PAD_FIRE = PAD_X;
constexpr unsigned short PAD_RELOAD = PAD_SQR;
constexpr unsigned short PAD_NEXT_WEAPON = PAD_CIR;
constexpr unsigned short PAD_JUMP = PAD_TRI;
constexpr unsigned short PAD_CROUCH = PAD_L2;
// Underground's action is Square (doors, switches, the motorcycle: measured, R2 does nothing; MOH's was R2) - the same
// button as the reload: Square tries the action first and reloads only when there was nothing to use
constexpr unsigned short PAD_ACTION = PAD_SQR;
constexpr unsigned short PAD_STRAFE_L = PAD_L1;
constexpr unsigned short PAD_STRAFE_R = PAD_R1;
constexpr unsigned short PAD_SELECT = PAD_SEL;
constexpr unsigned short PAD_PAUSE = PAD_START;
// Menus: D-pad moves, Cross accepts, Triangle goes back
constexpr unsigned short PAD_ACCEPT = PAD_X;
constexpr unsigned short PAD_BACK = PAD_TRI;

}  // namespace game
