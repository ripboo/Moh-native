// Windows frontend: window + D3D11 presentation, XAudio2 sound, keyboard/XInput pad.
// Also supports a headless test mode used during development:
//   psxvr.exe --frames N [--shot file.bmp] [--vram file.bmp] [--input "frame:buttons,..."]
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <xaudio2.h>
#include <xinput.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <array>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../core/psx.h"
#include "../core/capture.h"
#include "../core/state.h"
#include "../vr/scene.h"
#include "../game/game.h"
#include "../vr/vr_hands.h"
namespace vrhands { bool preview_bmp(ID3D11Device *, ID3D11DeviceContext *, const char *, float, float); }

using namespace psx;

namespace psx {
bool cdrom_read_file(const std::string &path, std::vector<u8> &out);
bool hw_take_vblank();
extern u64 g_frame_end;
extern std::map<u32, u32> g_pc_hist;
extern std::map<u32, u32> g_gte_hist;
extern bool g_pc_sample;
extern std::map<u32, u32> g_call_hist;
extern bool g_call_log;
static int g_calls_from = -1, g_calls_to = -1;
// --trace-pc addr[,addr...]: print a0..a3 / ra each time the game executes one of these instructions (first 200)
static void trace_pc_hook() {
    static int n = 0;
    if (++n > 20000) return;
    printf("trace pc %08x: a0 %08x a1 %08x a2 %08x a3 %08x ra %08x v0 %08x t0 %08x s0 %08x s5 %08x\n", M.cpu.pc,
           M.cpu.r[4], M.cpu.r[5], M.cpu.r[6], M.cpu.r[7], M.cpu.r[31], M.cpu.r[2], M.cpu.r[8], M.cpu.r[16], M.cpu.r[21]);
}  // --calls from,to: log call targets in that frame range
extern bool g_log_bios;
}

// PsyQ PadRead bit layout (pressed = 1)
enum : u16 {
    PAD_L2 = 1 << 0, PAD_R2 = 1 << 1, PAD_L1 = 1 << 2, PAD_R1 = 1 << 3,
    PAD_TRI = 1 << 4, PAD_CIR = 1 << 5, PAD_X = 1 << 6, PAD_SQR = 1 << 7,
    PAD_SEL = 1 << 8, PAD_START = 1 << 11, PAD_UP = 1 << 12, PAD_RIGHT = 1 << 13, PAD_DOWN = 1 << 14,
    PAD_LEFT = 1 << 15,
};

static std::string exe_dir() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string s = buf;
    return s.substr(0, s.find_last_of("\\/") + 1);
}

static std::string find_cue() {
    // the first .cue image in the working folder, next to the program or up to two folders above it
    std::vector<std::string> dirs = {"", exe_dir(), exe_dir() + "..\\", exe_dir() + "..\\..\\"};
    for (auto &d : dirs) {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((d + "*.cue").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            FindClose(h);
            return d + fd.cFileName;
        }
    }
    return "";
}

static std::string g_save_state, g_load_state;  // --save-state file@frame, --load-state file (development)
static int g_save_state_frame = -1;
static int g_port_types[2] = {PAD_DUALSHOCK, PAD_NONE};  // --port1 / --port2

static bool boot(const std::string &cue) {
    M.ram = new u8[RAM_SIZE]();
    if (!cdrom_open(cue)) {
        MessageBoxA(nullptr, ("Cannot open disc image: " + cue).c_str(), GAME_TITLE, MB_OK);
        return false;
    }
    std::vector<u8> sys, exe;
    std::string boot_name = "PSX.EXE";  // replaced by SYSTEM.CNF
    if (cdrom_read_file("SYSTEM.CNF", sys)) {
        std::string s(sys.begin(), sys.end());
        size_t p = s.find("cdrom:");
        if (p != std::string::npos) {
            size_t a = s.find_first_not_of("\\", p + 6);
            size_t b = s.find_first_of(";\r\n", a);
            boot_name = s.substr(a, b - a);
        }
    }
#ifdef GAME_DISC
    // the game module knows one version of the game (its addresses): any other disc would not work
    if (boot_name.find(GAME_DISC) == std::string::npos) {
        MessageBoxA(nullptr, ("This disc (" + boot_name + ") is not the version this program is made for: " GAME_DISC ".")
                        .c_str(),
                    GAME_TITLE, MB_OK);
        return false;
    }
#endif
    if (!cdrom_read_file(boot_name, exe) || exe.size() < 0x800) return false;
    u32 pc, gp, taddr, tsize, sp, spoff;
    memcpy(&pc, &exe[0x10], 4);
    memcpy(&gp, &exe[0x14], 4);
    memcpy(&taddr, &exe[0x18], 4);
    memcpy(&tsize, &exe[0x1c], 4);
    memcpy(&sp, &exe[0x30], 4);
    memcpy(&spoff, &exe[0x34], 4);
    memcpy(ram_ptr(taddr), &exe[0x800], std::min<size_t>(tsize, exe.size() - 0x800));
    gpu_init();
    spu_init();
    mdec_init();
    cdrom_init();
    pad_init();
    g_pads[0].type = g_port_types[0];
    g_pads[1].type = g_port_types[1];
    bios_init();
    hw_init();
    cpu_reset(pc, gp, sp ? sp + spoff : 0x801ffff0);
    logf("boot %s pc=%08x", boot_name.c_str(), pc);
    return true;
}

// ------------------------------------------------------------------ image output
static void display_to_rgba(std::vector<u32> &px, int &w, int &h) {
    DisplayInfo d = gpu_display();
    w = d.w;
    h = d.h;
    px.assign((size_t)w * h, 0xff000000);
    if (!d.enabled) return;
    const u16 *vr = gpu_vram();
    for (int y = 0; y < h; y++) {
        int vy = (d.y + y) & 511;
        if (d.rgb24) {
            const u8 *row = (const u8 *)(vr + vy * 1024);
            for (int x = 0; x < w; x++) {
                size_t o = (size_t)(d.x * 2 + x * 3) % 2048;
                u8 r = row[o], g = row[(o + 1) % 2048], b = row[(o + 2) % 2048];
                px[(size_t)y * w + x] = 0xff000000 | r | (g << 8) | (b << 16);
            }
        } else {
            for (int x = 0; x < w; x++) {
                u16 p = vr[vy * 1024 + ((d.x + x) & 1023)];
                u32 r = (p & 31) << 3, g = ((p >> 5) & 31) << 3, b = ((p >> 10) & 31) << 3;
                px[(size_t)y * w + x] = 0xff000000 | r | (g << 8) | (b << 16);
            }
        }
    }
}

static void save_bmp(const char *path, const std::vector<u32> &px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int row = w * 3, pad = (4 - row % 4) % 4;
    u32 size = 54 + (row + pad) * h;
    u8 hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4);
    u32 off = 54, ihs = 40, planes_bpp = 1 | (24 << 16);
    memcpy(hdr + 10, &off, 4);
    memcpy(hdr + 14, &ihs, 4);
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    memcpy(hdr + 26, &planes_bpp, 4);
    fwrite(hdr, 1, 54, f);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            u32 p = px[(size_t)y * w + x];
            u8 bgr[3] = {(u8)(p >> 16), (u8)(p >> 8), (u8)p};
            fwrite(bgr, 1, 3, f);
        }
        u8 z[3] = {0, 0, 0};
        fwrite(z, 1, pad, f);
    }
    fclose(f);
}

static void save_vram_bmp(const char *path) {
    std::vector<u32> px(1024 * 512);
    const u16 *vr = gpu_vram();
    size_t pl = strlen(path);
    if (pl > 4 && !strcmp(path + pl - 4, ".raw")) {  // the 16-bit words as they are (indexed textures need bit 15)
        if (FILE *f = fopen(path, "wb")) { fwrite(vr, 2, 1024 * 512, f); fclose(f); }
        return;
    }
    for (int i = 0; i < 1024 * 512; i++) {
        u16 p = vr[i];
        px[i] = ((p & 31) << 3) | ((((p >> 5) & 31) << 3) << 8) | ((((p >> 10) & 31) << 3) << 16);
    }
    save_bmp(path, px, 1024, 512);
}

// ------------------------------------------------------------------ headless mode
// GunCon aim in input scripts: "g160/120" = the gun points at that pixel of the displayed image, "goff" = off screen
struct GunAim { bool set = false, on = false; float x = 0, y = 0; };
static std::map<int, GunAim> g_script_gun;
static float g_mg_aim_yaw = 0, g_mg_aim_pitch = 0, g_mg_aim_rate = 0;  // --mg-aim (testing)
// DualShock sticks in input scripts: "L128/0" left stick (x/y, 0..255, 128 = centre, 0 = left / up), "R255/128" right
// stick; they stay until the next script entry (which centres the sticks it does not name)
struct Sticks { u8 lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80; };
static std::map<int, Sticks> g_script_sticks;
static int g_script_port = 0;  // --script-port 2: the scripted buttons / aim go to controller port 2

static std::map<int, u16> parse_input_script(const std::string &s) {
    // "120:start,300:x,301:" -> buttons held from that frame on (empty = release)
    std::map<int, u16> m;
    static const std::map<std::string, u16> names = {
        {"start", PAD_START}, {"select", PAD_SEL}, {"x", PAD_X}, {"o", PAD_CIR}, {"tri", PAD_TRI},
        {"sqr", PAD_SQR}, {"up", PAD_UP}, {"down", PAD_DOWN}, {"left", PAD_LEFT}, {"right", PAD_RIGHT},
        {"l1", PAD_L1}, {"l2", PAD_L2}, {"r1", PAD_R1}, {"r2", PAD_R2}};
    size_t i = 0;
    while (i < s.size()) {
        size_t c = s.find(',', i);
        std::string item = s.substr(i, c == std::string::npos ? std::string::npos : c - i);
        size_t colon = item.find(':');
        if (colon != std::string::npos) {
            int fr = atoi(item.substr(0, colon).c_str());
            u16 b = 0;
            std::string btns = item.substr(colon + 1);
            size_t j = 0;
            Sticks st;
            while (j < btns.size()) {
                size_t pl = btns.find('+', j);
                std::string nm = btns.substr(j, pl == std::string::npos ? std::string::npos : pl - j);
                auto it = names.find(nm);
                if (it != names.end()) b |= it->second;
                else if (nm == "goff") g_script_gun[fr] = {true, false, 0, 0};
                else if (nm.size() > 1 && nm[0] == 'g') {
                    GunAim g{true, true, 0, 0};
                    if (sscanf(nm.c_str() + 1, "%f/%f", &g.x, &g.y) == 2) g_script_gun[fr] = g;
                } else if (nm.size() > 1 && (nm[0] == 'L' || nm[0] == 'R')) {
                    int x = 128, y = 128;
                    sscanf(nm.c_str() + 1, "%d/%d", &x, &y);
                    if (nm[0] == 'L') st.lx = (u8)std::clamp(x, 0, 255), st.ly = (u8)std::clamp(y, 0, 255);
                    else st.rx = (u8)std::clamp(x, 0, 255), st.ry = (u8)std::clamp(y, 0, 255);
                }
                if (pl == std::string::npos) break;
                j = pl + 1;
            }
            m[fr] = b;
            g_script_sticks[fr] = st;
        }
        if (c == std::string::npos) break;
        i = c + 1;
    }
    return m;
}

namespace psx { extern bool g_log_spu; void bios_dump_events(); void defer_event(u32 cls, u32 spec); void spu_dump_voices(); extern bool g_log_cd; extern const char *g_log_name; }
void spu_dump_voices_pub() { psx::spu_dump_voices(); }
static FILE *g_wav = nullptr;
static int g_rwatch_frame = -1;  // --rwatch lo-hi@frame
static unsigned g_rwatch_range[2];
static const char *g_preview = nullptr;
static float g_mc_view[2], g_view_abs[2];
static bool g_view_abs_on = false;
static bool g_mc_view_on = false;
namespace psx { extern u32 g_dbg_derived[4]; }
static std::vector<int> g_ramdump_frames;
struct Poke { u32 addr; u16 val; int frame; bool once; };
// --poke addr=value@frame (hex addr; value decimal or 0x-hex), applied every frame from then on, or only on that
// frame with a trailing ! (e.g. links in object lists, which the game itself keeps changing)
static std::vector<Poke> g_pokes;

// Render the last captured frame in 3D from several cameras (development check of the VR renderer)
static void preview_3d(const char *prefix) {
    ID3D11Device *d = nullptr;
    ID3D11DeviceContext *c = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d,
                                 nullptr, &c)))
        return;
    if (!scene::init(d, c)) { printf("scene init failed\n"); return; }
    if (const char *br = getenv("PSXVR_BRIGHT")) scene::set_brightness((float)atof(br));  // test of the VR option
    printf("derived seen %u, not-world %u, frame-mismatch %u (delta %d)\n", psx::g_dbg_derived[0], psx::g_dbg_derived[1], psx::g_dbg_derived[2], (int)psx::g_dbg_derived[3]);
    auto tu0 = std::chrono::steady_clock::now();
    bool is3d = false;
    for (int k = 0; k < 20; k++) is3d = scene::update(g_cap_done, gpu_vram());
    printf("scene update: %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tu0).count() / 20);
    {
        char hn[512];
        snprintf(hn, sizeof hn, "%s_hud.bmp", prefix);
        scene::hud_bmp(hn);
    }
    // development: PSXVR_RAY_TEST=ox,oy,oz,dx,dy,dz - the aim ray (scene space: metres, x right, y up, z back, from the
    // frame's eye): what it hits and where that is on the game's screen
    if (const char *rt = getenv("PSXVR_RAY_TEST")) {
        float o[3] = {0, 0, 0}, dd[3] = {0, 0, -1}, t = 0, sx = 0, sy = 0;
        sscanf(rt, "%f,%f,%f,%f,%f,%f", &o[0], &o[1], &o[2], &dd[0], &dd[1], &dd[2]);
        float l = sqrtf(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
        for (float &x : dd) x /= l;
        bool hit = scene::raycast(o, dd, t);
        float p[3] = {o[0] + dd[0] * t, o[1] + dd[1] * t, o[2] + dd[2] * t};
        bool on = hit && scene::project_to_screen(p, sx, sy);
        printf("ray: hit %d t %.2f point %.2f %.2f %.2f screen %d %.0f %.0f\n", hit, t, p[0], p[1], p[2], on, sx, sy);
        for (float tt : {5.0f, 10.0f, 20.0f, 40.0f, 80.0f}) {
            float q[3] = {o[0] + dd[0] * tt, o[1] + dd[1] * tt, o[2] + dd[2] * tt};
            if (scene::project_to_screen(q, sx, sy)) printf("ray at %.0f m: screen %.0f %.0f\n", tt, sx, sy);
        }
    }
    // development: PSXVR_RAY_WORLD=x,y,z[;x,y,z...] - the ray from the frame's eye through that game world point:
    // what the scene hits along it, and how far that is from the point (shot tests: was the soldier in the line?)
    if (const char *rw = getenv("PSXVR_RAY_WORLD")) {
        for (const char *q = rw; q && *q; q = strchr(q, ';') ? strchr(q, ';') + 1 : nullptr) {
            float w[3], s[3], t = 0;
            if (sscanf(q, "%f,%f,%f", &w[0], &w[1], &w[2]) != 3 || !game::world_to_scene(g_cap_done, w, s)) continue;
            float l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]), o[3] = {0, 0, 0}, dd[3] = {s[0] / l, s[1] / l, s[2] / l};
            bool hit = scene::raycast(o, dd, t);
            printf("ray world %.0f %.0f %.0f: point at %.2f m (scene %.3f %.3f %.3f), scene hit %d at %.2f m (%+.2f)\n", w[0], w[1], w[2], l, s[0], s[1], s[2], hit, t, hit ? t - l : 0.0f);
        }
    }
    auto &stt = scene::stats();
    printf("preview: 3d=%d world=%d sprites=%d (anchored %d, fitted %d) hud=%d dropped=%d\n", is3d, stt.world_prims, stt.sprite_prims, stt.anchored, stt.fitted,
           stt.hud_prims, stt.dropped);
    struct Cam { const char *name; Mat4 pose; float fov; } cams[] = {
        {"game", mat_identity(), 64.0f},
        {"side", mat_mul(mat_translate(1.2f, 0.4f, 0.5f), mat_rot_y(0.6f)), 90.0f},
        {"low", mat_mul(mat_translate(0.6f, -1.2f, -0.5f), mat_rot_y(0.25f)), 90.0f},
        {"top", mat_mul(mat_translate(0.0f, 6.0f, -4.0f), mat_rot_x(-1.45f)), 90.0f},
        {"wide", mat_identity(), 110.0f},
        {"scope", mat_identity(), 7.0f},  // as narrow as the telescopic sight's view (M84, 2.2x)
        {"head", mat_mul(mat_rot_y(-g_cap_done.cam_yaw * (6.2831853f / 65536.0f)), mat_rot_x(g_cap_done.cam_pitch * (6.2831853f / 65536.0f))), 100.0f},
    };
    for (auto &cm : cams) {
        char nm[512];
        snprintf(nm, sizeof nm, "%s_%s.bmp", prefix, cm.name);
        float fy = g_cap_done.cam_yaw * (6.2831853f / 65536.0f), fp = g_cap_done.cam_pitch * (6.2831853f / 65536.0f);
        scene::preview_bmp(nm, 640, 480, cm.pose, cm.fov, mat_mul(mat_rot_y(-fy), mat_rot_x(fp)));
    }
}

// development: --model-dump tpage,clut,file writes the captured primitives with that texture page / CLUT (camera space
// points, UVs, colours) and their texture decoded from VRAM (RGBA, 0 = transparent), to turn a game model into a VR one
static const char *g_model_dump = nullptr;
static void dump_model(const char *spec) {
    unsigned tp = 0, cl = 0;
    char path[400] = {0};
    if (sscanf(spec, "%x,%x,%399s", &tp, &cl, path) != 3) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    const CapFrame &fr = g_cap_done;
    const u16 *vr = gpu_vram();
    int umin = 255, vmin = 255, umax = 0, vmax = 0, n = 0;
    for (const CapPrim &p : fr.prims)
        if ((p.tpage & 0x1ff) == tp && p.clut == cl)
            for (int k = 0; k < p.nv; k++)
                umin = std::min<int>(umin, p.v[k].u), umax = std::max<int>(umax, p.v[k].u),
                vmin = std::min<int>(vmin, p.v[k].v), vmax = std::max<int>(vmax, p.v[k].v);
    int tx = (tp & 0xf) * 64, ty = ((tp >> 4) & 1) * 256, depth = (tp >> 7) & 3;
    int cx = (cl & 0x3f) * 16, cy = (cl >> 6) & 0x1ff;
    int w = umax - umin + 1, h = vmax - vmin + 1;
    fprintf(f, "tex %d %d %d %d\n", umin, vmin, w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int u = umin + x, v = vmin + y;
            u16 c;
            if (depth == 0) {
                u16 wd = vr[(ty + v) * 1024 + tx + u / 4];
                c = vr[cy * 1024 + cx + ((wd >> ((u & 3) * 4)) & 0xf)];
            } else if (depth == 1) {
                u16 wd = vr[(ty + v) * 1024 + tx + u / 2];
                c = vr[cy * 1024 + cx + ((wd >> ((u & 1) * 8)) & 0xff)];
            } else {
                c = vr[(ty + v) * 1024 + tx + u];
            }
            unsigned r = (c & 31) << 3, g = ((c >> 5) & 31) << 3, b = ((c >> 10) & 31) << 3, a = c ? 255 : 0;
            fprintf(f, "%02x%02x%02x%02x", r, g, b, a);
        }
        fprintf(f, "\n");
    }
    for (const CapPrim &p : fr.prims) {
        if ((p.tpage & 0x1ff) != tp || p.clut != cl) continue;
        fprintf(f, "prim %d", p.nv);
        for (int k = 0; k < p.nv; k++) {
            const CapVert &v = p.v[k];
            fprintf(f, " %d %.1f %.1f %.1f %d %d %d %d %d", (int)v.has3d, v.x, v.y, v.z, v.u, v.v, v.r, v.g, v.b);
        }
        fprintf(f, "\n");
        n++;
    }
    fclose(f);
    printf("model dump: %d primitives, texture %dx%d\n", n, w, h);
}

static const char *g_capdump = nullptr;

static void dump_capture(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    const CapFrame &fr = g_cap_done;
    fprintf(f, "frame %llu y_shift %d prims %zu ofx %f ofy %f h %d disp %d,%d %dx%d eyez %d\n", (unsigned long long)fr.number,
            fr.y_shift, fr.prims.size(), fr.gte_ofx / 65536.0, fr.gte_ofy / 65536.0, fr.gte_h, fr.disp_x, fr.disp_y, fr.disp_w,
            fr.disp_h, fr.game_cam[4]);
    fprintf(f, "game_cam %d %d %d %d valid %d yaw16 %d pitch16 %d\n", fr.game_cam[0], fr.game_cam[1], fr.game_cam[2], fr.game_cam[3], fr.game_cam_valid, fr.game_cam[5], fr.cam_pitch);
    if (!fr.game_data.empty()) {
        std::string bp = std::string(path) + ".map";
        if (FILE *b = fopen(bp.c_str(), "wb")) { fwrite(fr.game_data.data(), 1, fr.game_data.size(), b); fclose(b); }
    }
    for (size_t i = 0; i < fr.prims.size(); i++) {
        const CapPrim &p = fr.prims[i];
        fprintf(f, "%4zu k%d node %08x tex%d g%d semi%d/%d tp %03x clut %04x tw %05x off %d,%d uv", i, p.kind, p.node,
                p.textured, p.gouraud, p.semi, p.blend, p.tpage, p.clut, p.tw, p.off_x, p.off_y);
        for (int k = 0; k < p.nv; k++) fprintf(f, " %d,%d", p.v[k].u, p.v[k].v);
        fprintf(f, " |");
        for (int k = 0; k < p.nv; k++) {
            const CapVert &v = p.v[k];
            if (v.has3d) fprintf(f, " (%d,%d)[%.0f %.0f %.0f @%x c%d]", v.sx, v.sy, v.x, v.y, v.z, v.src_pc, v.r);
            else if (v.derived) fprintf(f, " (%d,%d)<%.0f %.0f %.0f @%x>", v.sx, v.sy, v.ax, v.ay, v.az, v.src_pc);
            else if (v.hud_reproj) fprintf(f, " (%d,%d)H[%.0f %.0f %.0f @%x]", v.sx, v.sy, v.x, v.y, v.z, v.src_pc);
            else fprintf(f, " (%d,%d){%x}", v.sx, v.sy, v.addr);
        }
        fprintf(f, "\n");
    }
    fclose(f);
}


void room_follow(bool active, float gaze, float tx, float tz, float &lx, float &ly);  // vr_main.cpp
void room_local_to_game(float world_yaw, float dx, float dz, float &gx, float &gz);  // vr_main.cpp
void room_game_to_local(float world_yaw, float gx, float gz, float &dx, float &dz);  // vr_main.cpp
unsigned room_blocked_seq();  // vr_main.cpp
#include "../vr/grenade.h"
namespace vrhands { extern const PistolModel *g_preview_pistol; }  // vr_hands.cpp (development)
bool stick_walk(float mx, float my, float &lx, float &ly);  // vr_main.cpp
static int run_headless(int frames, const char *shot, const char *vram_shot, const std::string &input,
                        int shot_every) {
    auto script = parse_input_script(input);
    auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < frames && !M.quit; f++) {
        static u16 script_pad = 0;
        auto it = script.find(f);
        if (it != script.end()) {
            script_pad = it->second;
            if (g_script_port == 1) g_pads[1].buttons = script_pad;
            else g_pad_buttons = script_pad;
        }
        auto si = g_script_sticks.find(f);
        if (si != g_script_sticks.end()) {
            PadPort &sp = g_pads[g_script_port];
            sp.lx = si->second.lx; sp.ly = si->second.ly; sp.rx = si->second.rx; sp.ry = si->second.ry;
        }
        if (g_mg_aim_rate != 0)  // --mg-aim with a turning rate: the gun turned as the hands turn it
            game::set_mounted_aim(true, (g_mg_aim_yaw + g_mg_aim_rate * f) * 0.0174533f, g_mg_aim_pitch * 0.0174533f);
        auto gi = g_script_gun.find(f);
        if (gi != g_script_gun.end()) {
            PadPort &gp = g_pads[g_script_port];
            gp.gun_onscreen = gi->second.on;
            gp.gun_x = gi->second.x;
            gp.gun_y = gi->second.y;
            gp.gun_raw = false;
        }
        for (auto &pk : g_pokes)
            if (pk.once ? f == pk.frame : f >= pk.frame) write16(pk.addr, pk.val);
        if (g_rwatch_frame >= 0 && f == g_rwatch_frame) { extern u32 g_rwatch_pub(u32, u32); g_rwatch_pub(g_rwatch_range[0], g_rwatch_range[1]); }
        g_call_log = f >= g_calls_from && f < g_calls_to;
        // development: PSXVR_FOLLOW_TEST=forward_m,right_m,frame[,forward2_m,right2_m,frame2...] - from that frame the
        // room-scale controller of the VR frontend (room_follow) walks the player to that point (relative to the eye
        // and the gaze at the first one: points in the room), as when the player steps physically in the headset.
        // PSXVR_FOLLOW_WALK=vx,vy,frame0,frame1: the point moves at vx / vy m/s (forward / right) between the frames
        if (const char *ft = getenv("PSXVR_FOLLOW_TEST")) {
            static std::vector<float> fv;
            static bool parsed = false, on = false;
            static float tx = 0, tz = 0, ox = 0, oz = 0, og = 0;
            static bool have_o = false;
            if (!parsed) {
                parsed = true;
                std::string t = ft;
                for (char *p = strtok(&t[0], ","); p; p = strtok(nullptr, ",")) fv.push_back((float)atof(p));
            }
            for (size_t k = 0; k + 2 < fv.size(); k += 3)
                if (f == (int)fv[k + 2]) {
                    float ex, ez, g, fx, fz, rx, rz;
                    if (!have_o && game::player_xz(ox, oz)) og = game::player_heading(), have_o = true;
                    ex = ox, ez = oz, g = og;
                    if (have_o) {
                        game::forward_xz(g, fx, fz);
                        game::forward_xz(g + 1.5707963f, rx, rz);
                        const float U = scene::UNITS_PER_METER;
                        tx = ex + (fx * fv[k] + rx * fv[k + 1]) * U, tz = ez + (fz * fv[k] + rz * fv[k + 1]) * U;
                        on = true;
                        logf("follow test: from %.0f %.0f to %.0f %.0f", ex, ez, tx, tz);
                    }
                }
            float wv[4];
            if (const char *fw = getenv("PSXVR_FOLLOW_WALK"))
                if (have_o && sscanf(fw, "%f,%f,%f,%f", &wv[0], &wv[1], &wv[2], &wv[3]) == 4 && f >= wv[2] && f < wv[3]) {
                    float fx, fz, rx, rz;
                    game::forward_xz(og, fx, fz);
                    game::forward_xz(og + 1.5707963f, rx, rz);
                    const float U = scene::UNITS_PER_METER / (float)FRAME_HZ;
                    tx += (fx * wv[0] + rx * wv[1]) * U, tz += (fz * wv[0] + rz * wv[1]) * U;
                    logf("follow test: from %.0f %.0f to %.0f %.0f", ox, oz, tx, tz);
                }
            if (on) {
                float lx = 0, ly = 0;
                // as the headset: the point kept 1.0 m from the nearest fixed gun's pivot (vr_main: follow target)
                float cx = tx, cz = tz, gp[3];
                if (game::gun_near(gp)) {
                    float gx = cx - gp[0], gz = cz - gp[2], gl = sqrtf(gx * gx + gz * gz);
                    if (gl < 150.0f && gl > 1) cx = gp[0] + gx / gl * 150.0f, cz = gp[2] + gz / gl * 150.0f;
                }
                room_follow(true, game::player_heading(), cx, cz, lx, ly);
                g_pads[0].ly = (u8)std::max(0, std::min(255, (int)lroundf(128 - ly * 127)));
                g_pads[0].rx = (u8)std::max(0, std::min(255, (int)lroundf(128 + lx * 127)));
                g_pads[0].lx = g_pads[0].ry = 128;
            }
        }
        // development: PSXVR_ROOM_TEST=right_m,ahead_m,frame[,world_yaw_deg[,vx,vy,frame1]] - the whole room-scale loop of
        // the VR frontend, as in the headset: at that frame the head steps that far (from where the player looks) in the
        // room; the VR side's target (eye of the last captured frame + head offset, room_local_to_game), room_follow,
        // and the world's anchor moved by every step the captured eye takes (room_game_to_local). Optionally the head
        // then walks at vx / vy m/s (ahead / right) until frame1. Logs the head's offset from the anchor (what the
        // player sees as "not where I am"). PSXVR_ROOM_OLD=1: the way back of the Alien frontend (for comparison).
        static const char *room_t = getenv("PSXVR_ROOM_TEST");
        static float rt_head[2] = {0, 0}, rt_ref[2] = {0, 0}, rt_eye[2] = {0, 0}, rt_wy = 0, rt_l = 0;
        static bool rt_have_eye = false, rt_following = false;
        static u64 rt_seen = 0;
        if (room_t) {
            float r = 0, a = 0, w = 0, vx = 0, vy = 0;
            int hf = 0, f1 = 0;
            sscanf(room_t, "%f,%f,%d,%f,%f,%f,%d", &r, &a, &hf, &w, &vx, &vy, &f1);
            rt_wy = w * 0.0174533f;
            if (f == hf) {
                rt_l = game::player_heading() + rt_wy;  // LOCAL yaw the player looks along
                rt_head[0] += sinf(rt_l) * a + cosf(rt_l) * r, rt_head[1] += -cosf(rt_l) * a + sinf(rt_l) * r;
            }
            if (f > hf && f < f1) {
                rt_head[0] += (sinf(rt_l) * vx + cosf(rt_l) * vy) / (float)FRAME_HZ;
                rt_head[1] += (-cosf(rt_l) * vx + sinf(rt_l) * vy) / (float)FRAME_HZ;
            }
            float dx = rt_head[0] - rt_ref[0], dz = rt_head[1] - rt_ref[1], d = sqrtf(dx * dx + dz * dz);
            rt_following = rt_following ? d > game::ROOM_KEEP_M : d > game::ROOM_START_M;
            float lx = 0, ly = 0;
            if (rt_following && rt_have_eye) {
                float gx, gz;
                room_local_to_game(rt_wy, dx, dz, gx, gz);
                room_follow(true, game::player_heading(), rt_eye[0] + gx, rt_eye[1] + gz, lx, ly);
            } else {
                room_follow(false, 0, 0, 0, lx, ly);
            }
            g_pads[0].ly = (u8)std::max(0, std::min(255, (int)lroundf(128 - ly * 127)));
            g_pads[0].rx = (u8)std::max(0, std::min(255, (int)lroundf(128 + lx * 127)));
            g_pads[0].lx = g_pads[0].ry = 128;
        }
        // development: PSXVR_STICK_TEST=x,y[,frame0,frame1[,x2,y2,frame2,frame3...]] - the VR left stick (x right, y
        // forward) as the headset sends it to the game (stick_walk), from frame0 to frame1 (then the next pushes)
        if (const char *st = getenv("PSXVR_STICK_TEST")) {
            static std::vector<float> sv;
            static bool parsed = false;
            if (!parsed) {
                parsed = true;
                std::string t = st;
                for (char *p = strtok(&t[0], ","); p; p = strtok(nullptr, ",")) sv.push_back((float)atof(p));
                if (sv.size() == 2) sv.push_back(0), sv.push_back((float)(1 << 30));
            }
            float sx = 0, sy = 0, lx = 0, ly = 0;
            bool on = false;
            for (size_t k = 0; k + 3 < sv.size(); k += 4)
                if (f >= (int)sv[k + 2] && f < (int)sv[k + 3]) sx = sv[k], sy = sv[k + 1], on = true;
            if (on) stick_walk(sx, sy, lx, ly);
            else stick_walk(0, 0, lx, ly);
            g_pads[0].ly = (u8)std::max(0, std::min(255, (int)lroundf(128 - ly * 127)));
            g_pads[0].rx = (u8)std::max(0, std::min(255, (int)lroundf(128 + lx * 127)));
            g_pads[0].lx = g_pads[0].ry = 128;
        }
        // development: PSXVR_PUMP_TEST=shot_frame,pump_frame - the Winchester's shot as the headset reports it (its pump
        // sound held back) and the slide worked by hand later (the sound then)
        if (const char *pt = getenv("PSXVR_PUMP_TEST")) {
            int sf = 0, pf = 0;
            sscanf(pt, "%d,%d", &sf, &pf);
            if (f == sf) game::weapon_fired();
            if (f == pf) game::weapon_pumped(), logf("pump test: slide worked at frame %d", f);
        }
        // development: PSXVR_VIEW_TEST=yaw_deg,pitch_deg - the drawn view held there (as the headset does with the head:
        // set_view_abs, the body's pitch), to reproduce a frame seen in VR
        if (const char *vt = getenv("PSXVR_VIEW_TEST")) {
            float vy = 0, vp = 0;
            sscanf(vt, "%f,%f", &vy, &vp);
            game::set_view_abs(vy / 57.29578f, vp / 57.29578f);
            game::set_body_pitch(vp / 57.29578f);
        }
        // development: PSXVR_KICKCARD=frame - the memory card's "done" events (SwCARD / HwCARD, IOE) at that frame, as
        // the BIOS sends them when a card operation ends (to see what a game waiting for them does next)
        if (const char *kc = getenv("PSXVR_KICKCARD"))
            if (f == atoi(kc)) psx::defer_event(0xf0000011, 4), psx::defer_event(0xf4000001, 4);
        // development: PSXVR_GESTURE_TEST=speed_m_s,angle_deg,heading_deg[,frame[,slow_ms]] - the whole arm throw as in the
        // headset (slow_ms: the hand slows down to a quarter of its speed for that long before the trigger is let go):
        // a hand path (a 0.3 s swing speeding up evenly to that speed, in that direction; 90 samples a second, a little
        // tracking noise) goes through grenade_from_path, its reach to game::throw_pitch_for, and the game throws it
        // (heading = the game heading given). Logs the simulated reach and the pitch; where it stops is measured by the
        // caller (the grenade object).
        if (const char *gt = getenv("PSXVR_GESTURE_TEST")) {
            float gv = 0, ga = 0, gh = 0;
            int gf = 10, slow = 0;
            sscanf(gt, "%f,%f,%f,%d,%d", &gv, &ga, &gh, &gf, &slow);
            if (f == gf) {
                std::vector<float> ts, ps;
                const float T = 0.3f, ar = ga * 0.0174533f;
                float d[3] = {0, sinf(ar), -cosf(ar)};  // LOCAL: ahead = -z, up = +y (heading given to the game directly)
                unsigned seed = 12345;
                int ns = 27 + (int)lroundf(slow * 0.09f);
                for (int i = 0; i <= ns; i++) {
                    float t = i / 90.0f, s;
                    if (t <= T) s = gv * t * t / (2 * T);
                    else {  // slowing down evenly from gv to gv / 4 over slow_ms
                        float u = t - T, D = slow / 1000.0f, vv = gv - 0.75f * gv * std::min(u, D) / D;
                        s = gv * T / 2 + (gv + vv) / 2 * std::min(u, D) + vv * std::max(0.0f, u - D);
                    }
                    ts.push_back(t);
                    for (int c = 0; c < 3; c++) {
                        seed = seed * 1103515245u + 12345u;
                        float noise = ((seed >> 16) % 1000 / 1000.0f - 0.5f) * 0.002f;  // +-1 mm
                        ps.push_back(d[c] * s + noise);
                    }
                }
                GrenadeThrow g = grenade_from_path(ts.data(), ps.data(), (int)ts.size());
                float pitch = std::max(-1.02f, std::min(1.02f, g.elev)), speed = g.speed;
                logf("gesture test: hand %.1f m/s at %.0f deg -> measured %.2f m/s at %.1f deg -> real grenade %.2f m -> game pitch %.1f deg speed %.1f m/s%s",
                     gv, ga, g.speed, g.elev * 57.3f, g.sim_m, pitch * 57.3f, speed, g.ok ? "" : " (no throw)");
                if (g.ok) game::start_throw(gh * 0.0174533f, pitch, speed);
            }
            {  // Fire while the throw asks for it; released after (the script's own presses are left alone)
                static bool held = false;
                if (game::throw_fire()) g_pad_buttons |= game::PAD_FIRE, held = true;
                else if (held) g_pad_buttons &= (u16)~game::PAD_FIRE, held = false;
            }
        }
        // development: PSXVR_THROW_TEST=frame,yaw_deg,pitch_deg - a grenade thrown with the arm in that direction at that
        // frame (game::start_throw, Fire while game::throw_fire(), as the VR frontend does)
        if (const char *tt = getenv("PSXVR_THROW_TEST")) {
            int tf = 0;
            float ty = 0, tp = 0, tv = 0;
            sscanf(tt, "%d,%f,%f,%f", &tf, &ty, &tp, &tv);  // [,speed_m_s]
            if (f == tf) game::start_throw(ty * 0.0174533f, tp * 0.0174533f, tv);
            {  // Fire while the throw asks for it; released after (the script's own presses are left alone)
                static bool held = false;
                if (game::throw_fire()) g_pad_buttons |= game::PAD_FIRE, held = true;
                else if (held) g_pad_buttons &= (u16)~game::PAD_FIRE, held = false;
            }
        }
        game::pre_frame();
        cpu_run_frame();
        game::post_frame();
        if (room_t && g_cap_done.number != rt_seen) {
            rt_seen = g_cap_done.number;
            if (g_cap_done.game_cam_valid) {
                float ex = (float)g_cap_done.game_cam[0], ez = (float)g_cap_done.game_cam[4];
                if (rt_have_eye) {
                    float wx = ex - rt_eye[0], wz = ez - rt_eye[1], L = sqrtf(wx * wx + wz * wz);
                    if (L > 0.0005f * scene::UNITS_PER_METER && L < 0.4f * scene::UNITS_PER_METER) {
                        float mx, mz;
                        if (getenv("PSXVR_ROOM_OLD")) {
                            float f0x, f0z;
                            game::forward_xz(0, f0x, f0z);
                            float g = atan2f(-wx * f0z + wz * f0x, wx * f0x + wz * f0z) + rt_wy;
                            mx = sinf(g) * L / scene::UNITS_PER_METER, mz = -cosf(g) * L / scene::UNITS_PER_METER;
                        } else {
                            room_game_to_local(rt_wy, wx, wz, mx, mz);
                        }
                        rt_ref[0] += mx, rt_ref[1] += mz;
                    }
                }
                rt_eye[0] = ex, rt_eye[1] = ez, rt_have_eye = true;
            }
            float dx = rt_head[0] - rt_ref[0], dz = rt_head[1] - rt_ref[1];
            // offset in the head's terms: ahead / right of where the player looks
            logf("room test f%d: head - anchor %.1f cm (ahead %.1f right %.1f)  stick fwd %d right %d  blocked %u", f,
                 sqrtf(dx * dx + dz * dz) * 100, (sinf(rt_l) * dx - cosf(rt_l) * dz) * 100,
                 (cosf(rt_l) * dx + sinf(rt_l) * dz) * 100, 128 - (int)g_pads[0].ly, (int)g_pads[0].rx - 128, room_blocked_seq());
        }
        // development: PSXVR_WEAPON_PREVIEW=file.bmp - the VR model of the equipped weapon (game::weapon_model), drawn
        // in the VR hand at the end of the run
        // development: PSXVR_PRIMLOG=1 - primitives of each captured frame (world ones: with 3D vertices)
        static const bool primlog = getenv("PSXVR_PRIMLOG") != nullptr;
        if (primlog) {
            static u64 pseen = 0;
            if (g_cap_done.number != pseen) {
                pseen = g_cap_done.number;
                int w = 0;
                int behind = 0, near_ = 0;
                double cs[8][2] = {};
                for (const CapPrim &p : g_cap_done.prims) {
                    w += p.nv > 0 && p.v[0].has3d && !p.hidden;
                    float zm = 1e9f;
                    bool all3 = p.nv > 0;
                    for (int k = 0; k < p.nv; k++) all3 &= p.v[k].has3d, zm = std::min(zm, p.v[k].z);
                    if (all3) behind += zm <= 0, near_ += zm > 0 && zm < 80;
                    static int sb = 0;
                    if (all3 && zm <= 0 && p.semi) sb++;
                    if (getenv("PSXVR_PURPLELOG") && p.nv && p.v[0].r > p.v[0].g * 2 && p.v[0].b > p.v[0].g * 2) {
                        logf("  purple: pc %08x tex %d semi %d gour %d tp %03x col %d %d %d 3d %d z %.0f %.0f %.0f", p.v[0].src_pc, p.textured, p.semi, p.gouraud,
                             p.tpage & 0x1ff, p.v[0].r, p.v[0].g, p.v[0].b, (int)all3, p.v[0].z, p.v[1].z, p.v[2].z);
                    }
                    if (all3) {  // colour against depth (camera units), for PSXVR_BEHINDLOG
                        int bucket = zm <= 0 ? 0 : zm < 80 ? 1 : zm < 200 ? 2 : zm < 400 ? 3 : zm < 800 ? 4 : zm < 1600 ? 5 : 6;
                        cs[bucket][0] += (p.v[0].r + p.v[0].g + p.v[0].b) / 3.0, cs[bucket][1] += 1;
                    }
                    if (all3 && zm <= 0 && getenv("PSXVR_BEHINDLOG")) {
                        char t[256]; int n = 0;
                        for (int k = 0; k < p.nv; k++) n += snprintf(t + n, sizeof t - n, " (%.0f %.0f %.0f | %d %d)", p.v[k].x, p.v[k].y, p.v[k].z, p.v[k].sx, p.v[k].sy);
                        logf("  behind: pc %08x tp %03x col %d %d %d%s", p.v[0].src_pc, p.tpage & 0x1ff, p.v[0].r, p.v[0].g, p.v[0].b, t);
                    }
                    if (&p == &g_cap_done.prims.back()) logf("  semi-transparent with a vertex behind: %d", sb), sb = 0;
                }
                logf("prims f%d: %zu, 3d %d (a vertex behind the camera %d, nearer than 80 %d)", f, g_cap_done.prims.size(), w, behind, near_);
                if (getenv("PSXVR_BEHINDLOG"))
                    logf("  colour by depth: behind %.0f(%g) <80 %.0f(%g) <200 %.0f(%g) <400 %.0f(%g) <800 %.0f(%g) <1600 %.0f(%g) far %.0f(%g)",
                         cs[0][0] / std::max(1.0, cs[0][1]), cs[0][1], cs[1][0] / std::max(1.0, cs[1][1]), cs[1][1], cs[2][0] / std::max(1.0, cs[2][1]), cs[2][1],
                         cs[3][0] / std::max(1.0, cs[3][1]), cs[3][1], cs[4][0] / std::max(1.0, cs[4][1]), cs[4][1], cs[5][0] / std::max(1.0, cs[5][1]), cs[5][1],
                         cs[6][0] / std::max(1.0, cs[6][1]), cs[6][1]);
                if (getenv("PSXVR_PRIMPCS")) {  // the projecting routines and the depth range of their primitives
                    std::map<u32, std::array<float, 3>> h;  // pc -> count, zmin, zmax
                    for (const CapPrim &p : g_cap_done.prims) {
                        if (!p.nv || !p.v[0].has3d || p.hidden) continue;
                        auto &e = h[p.v[0].src_pc];
                        if (e[0] == 0) e[1] = 1e9f, e[2] = -1e9f;
                        e[0]++;
                        for (int k = 0; k < p.nv; k++) e[1] = std::min(e[1], p.v[k].z), e[2] = std::max(e[2], p.v[k].z);
                    }
                    for (auto &kv : h) logf("  pc %08x: %d prims, z %.0f..%.0f", kv.first, (int)kv.second[0], kv.second[1], kv.second[2]);
                }
            }
        }
        // development: PSXVR_SPUWAV=folder (with PSXVR_SPULOG) - at the end, each sound started during the run saved as a
        // WAV (folder/NN_frame_sample.wav, at the pitch it was played), to listen to which is which
        if (const char *wd = getenv("PSXVR_SPUWAV"))
            if (f + 1 == frames) {
                CreateDirectoryA(wd, nullptr);
                std::vector<u32> done;
                int k = 0;
                for (auto &st : psx::g_spu_started) {
                    if (std::find(done.begin(), done.end(), st.start) != done.end()) continue;
                    done.push_back(st.start);
                    std::vector<s16> pcm;
                    psx::spu_decode_sample(st.start, pcm);
                    u32 rate = std::max(4000u, std::min(96000u, (u32)(44100.0 * st.pitch / 4096.0)));
                    char nm[512];
                    snprintf(nm, sizeof nm, "%s/%02d_fotogramma%u_campione%05x.wav", wd, k++, st.frame, st.start);
                    if (FILE *wf = fopen(nm, "wb")) {
                        u32 bytes = (u32)pcm.size() * 2, v32;
                        u16 v16;
                        fwrite("RIFF", 1, 4, wf); v32 = 36 + bytes; fwrite(&v32, 4, 1, wf); fwrite("WAVEfmt ", 1, 8, wf);
                        v32 = 16; fwrite(&v32, 4, 1, wf); v16 = 1; fwrite(&v16, 2, 1, wf); fwrite(&v16, 2, 1, wf);
                        fwrite(&rate, 4, 1, wf); v32 = rate * 2; fwrite(&v32, 4, 1, wf); v16 = 2; fwrite(&v16, 2, 1, wf);
                        v16 = 16; fwrite(&v16, 2, 1, wf); fwrite("data", 1, 4, wf); fwrite(&bytes, 4, 1, wf);
                        fwrite(pcm.data(), 2, pcm.size(), wf);
                        fclose(wf);
                    }
                }
            }
        static const char *wprev = getenv("PSXVR_WEAPON_PREVIEW");
        if (wprev) {
            if (f + 1 == frames) {
                const void *m = game::weapon_model(game::equipped_weapon());
                printf("weapon %d model %p\n", game::equipped_weapon(), m);
                if (const char *pt = getenv("PSXVR_PAPERS_T")) game::papers_shown((float)atof(pt));  // the papers shown (0..1)
                if (const char *dump = getenv("PSXVR_WEAPON_DUMP"))  // development: the model's triangles (x y z per vertex)
                    if (FILE *df = m ? fopen(dump, "w") : nullptr) {
                        const vrhands::PistolModel *pm = (const vrhands::PistolModel *)m;
                        for (int i = 0; i < pm->nverts; i++)
                            fprintf(df, "%.4f %.4f %.4f %.3f\n", pm->mesh[i * 8], pm->mesh[i * 8 + 1], pm->mesh[i * 8 + 2], pm->mesh[i * 8 + 6]);
                        fclose(df);
                    }
                ID3D11Device *d;
                ID3D11DeviceContext *c;
                if (m && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c))) {
                    vrhands::g_preview_pistol = (const vrhands::PistolModel *)m;
                    printf("weapon preview: %d\n", (int)vrhands::preview_bmp(d, c, wprev, 0, 0));
                }
            }
        }
        game::headless_frame(f);
        // development: PSXVR_SWEEP=1 rebuilds the VR scene from every captured frame (with PSXVR_SCENECHK: glitches
        // over a whole run, not only the last frame)
        static const bool sweep = getenv("PSXVR_SWEEP") && g_capture;
        if (sweep) {
            static bool inited = false;
            static u64 seen = 0;
            if (!inited) {
                ID3D11Device *d = nullptr;
                ID3D11DeviceContext *c = nullptr;
                inited = true;
                if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)))
                    scene::init(d, c);
            }
            if (g_cap_done.number != seen) {
                seen = g_cap_done.number;
                if (getenv("PSXVR_SCENECHK")) printf("frame %d\n", f);
                scene::update(g_cap_done, gpu_vram());
            }
        }
        // test of the VR options' "Load save": PSXVR_LOAD_AT=frame:path loads that save while running; PSXVR_SNAP_AT=frame
        // saves a snapshot as the VR does
        static const char *load_at = getenv("PSXVR_LOAD_AT");
        if (load_at && f == atoi(load_at)) {
            const char *path = strchr(load_at, ':') + 1;
            bool ok = state_load(path);
            game::on_state_loaded();
            printf("load at %d %s: %d\n", f, path, (int)ok);
        }
        static const bool gunlog = getenv("PSXVR_GUNLOG") != nullptr;  // (development: the fixed gun near, game::gun_near)
        if (gunlog && f % 30 == 29) { float gp[3], gh; if (!game::gun_near(gp, &gh)) logf("gun: none near"); }
        static const int snap_at = getenv("PSXVR_SNAP_AT") ? atoi(getenv("PSXVR_SNAP_AT")) : -1;
        if (f == snap_at) { extern std::string frontend_snapshot(const std::string &); frontend_snapshot("headless test"); }
        if (f == g_save_state_frame) printf("save state %s: %d\n", g_save_state.c_str(), (int)state_save(g_save_state.c_str()));
        if (f + 1 == g_calls_to) {
            FILE *cf = fopen("calls.txt", "w");
            for (auto &c : g_call_hist) fprintf(cf, "%08x %u\n", c.first, c.second);
            fclose(cf);
        }
        for (int rf : g_ramdump_frames)
            if (rf == f) {
                char nm[256];
                snprintf(nm, sizeof nm, "ram_%05d.bin", f);
                FILE *rfp = fopen(nm, "wb");
                if (rfp) { fwrite(M.ram, 1, RAM_SIZE, rfp); fclose(rfp); }
            }
        s16 tmp[2048 * 2];
        int got;
        while ((got = spu_fetch(tmp, 2048)) > 0) {
            if (g_wav) fwrite(tmp, 4, got, g_wav);
            if (got < 2048) break;
        }
        if (shot_every > 0 && f % shot_every == 0 && shot) {
            std::vector<u32> px;
            int w, h;
            display_to_rgba(px, w, h);
            char nm[512];
            snprintf(nm, sizeof nm, "%s_%05d.bmp", shot, f);
            save_bmp(nm, px, w, h);
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    double secs = std::chrono::duration<double>(t1 - t0).count();
    printf("ran %d frames in %.2fs (%.1f fps), pc=%08x\n", frames, secs, frames / secs, M.cpu.pc);
    if (getenv("PSXVR_REGS"))  // development: the CPU registers at the end
        for (int i = 0; i < 32; i++) printf("r%-2d %08x%s", i, M.cpu.r[i], i % 8 == 7 ? "\n" : "  ");
    if (shot && shot_every <= 0) {
        std::vector<u32> px;
        int w, h;
        display_to_rgba(px, w, h);
        save_bmp(shot, px, w, h);
    }
    if (vram_shot) save_vram_bmp(vram_shot);
    if (const char *gp = getenv("PSXVR_GRID_PREVIEW")) { extern void save_grid_preview(const char *); save_grid_preview(gp); }
    if (g_capdump) dump_capture(g_capdump);
    if (g_preview) preview_3d(g_preview);
    if (g_model_dump) dump_model(g_model_dump);
    extern void spu_dump_voices_pub();
    spu_dump_voices_pub();
    if (g_pc_sample) {
        std::vector<std::pair<u32, u32>> v(g_pc_hist.begin(), g_pc_hist.end());
        std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.second > b.second; });
        for (size_t i = 0; i < v.size() && i < 25; i++) printf("  %08x %u\n", v[i].first, v[i].second);
        // GTE commands executed: address, GTE opcode (low 6 bits), count
        printf("GTE commands:\n");
        for (auto &g : g_gte_hist) printf("  gte %08x op %02x %u\n", g.first, read32(g.first) & 0x3f, g.second);
    }
    return 0;
}

// ------------------------------------------------------------------ D3D11 presenter
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static IDXGISwapChain *swap;
static ID3D11RenderTargetView *rtv;
static ID3D11Texture2D *frame_tex;
static ID3D11ShaderResourceView *frame_srv;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11SamplerState *sampler;
static int tex_w = 0, tex_h = 0;
static HWND hwnd;

static const char *shader_src = R"(
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut vs_main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uv;
    return o;
}
float4 ps_main(VSOut i) : SV_Target { return tex.Sample(smp, i.uv); }
)";

static bool d3d_init(HWND h) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = h;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                             D3D11_SDK_VERSION, &sd, &swap, &dev, nullptr, &ctx)))
        return false;
    ID3D11Texture2D *bb;
    swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb);
    dev->CreateRenderTargetView(bb, nullptr, &rtv);
    bb->Release();
    ID3DBlob *vsb, *psb, *err;
    if (FAILED(D3DCompile(shader_src, strlen(shader_src), nullptr, nullptr, nullptr, "vs_main", "vs_5_0", 0, 0, &vsb,
                          &err)))
        return false;
    if (FAILED(D3DCompile(shader_src, strlen(shader_src), nullptr, nullptr, nullptr, "ps_main", "ps_5_0", 0, 0, &psb,
                          &err)))
        return false;
    dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    D3D11_SAMPLER_DESC smp = {};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev->CreateSamplerState(&smp, &sampler);
    return true;
}

static void d3d_resize() {
    if (!swap) return;
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    rtv->Release();
    swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
    ID3D11Texture2D *bb;
    swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb);
    dev->CreateRenderTargetView(bb, nullptr, &rtv);
    bb->Release();
}

static void d3d_present_frame() {
    std::vector<u32> px;
    int w, h;
    display_to_rgba(px, w, h);
    if (w != tex_w || h != tex_h) {
        if (frame_srv) frame_srv->Release();
        if (frame_tex) frame_tex->Release();
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&td, nullptr, &frame_tex);
        dev->CreateShaderResourceView(frame_tex, nullptr, &frame_srv);
        tex_w = w;
        tex_h = h;
    }
    ctx->UpdateSubresource(frame_tex, 0, nullptr, px.data(), w * 4, 0);
    RECT rc;
    GetClientRect(hwnd, &rc);
    float cw = (float)(rc.right - rc.left), ch = (float)(rc.bottom - rc.top);
    // 4:3 letterbox
    float vw = cw, vh = cw * 3.0f / 4.0f;
    if (vh > ch) { vh = ch; vw = ch * 4.0f / 3.0f; }
    D3D11_VIEWPORT vp = {(cw - vw) / 2, (ch - vh) / 2, vw, vh, 0, 1};
    float black[4] = {0, 0, 0, 1};
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->ClearRenderTargetView(rtv, black);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &frame_srv);
    ctx->PSSetSamplers(0, 1, &sampler);
    ctx->Draw(3, 0);
    swap->Present(0, 0);
}

// ------------------------------------------------------------------ audio
// Audio output device: --audio "<name part>" picks a device; in VR mode we prefer the headset.
std::string g_audio_filter;
bool g_audio_prefer_vr = false;

static std::wstring pick_audio_device() {
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                (void **)&en)))
        return L"";
    auto name_of = [](IMMDevice *d) {
        std::wstring name;
        IPropertyStore *ps;
        if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.pwszVal) name = v.pwszVal;
            PropVariantClear(&v);
            ps->Release();
        }
        return name;
    };
    IMMDevice *def = nullptr;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &def))) {
        logf("audio: default device: %ls", name_of(def).c_str());
        def->Release();
    }
    std::wstring chosen, chosen_name;
    IMMDeviceCollection *col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) {
        UINT n = 0;
        col->GetCount(&n);
        static const wchar_t *vr_words[] = {L"Index", L"Rift", L"Oculus", L"Quest", L"Meta", L"Steam Streaming",
                                            L"Virtual Desktop", L"Pico", L"Vive", L"HMD", L"Reverb", L"Bigscreen",
                                            L"Pimax", L"VR"};
        std::wstring filt(g_audio_filter.begin(), g_audio_filter.end());
        for (UINT i = 0; i < n; i++) {
            IMMDevice *d;
            if (FAILED(col->Item(i, &d))) continue;
            LPWSTR id = nullptr;
            d->GetId(&id);
            std::wstring name = name_of(d);
            logf("audio: device %u: %ls", i, name.c_str());
            bool match = false;
            if (!filt.empty()) match = name.find(filt) != std::wstring::npos;
            else if (g_audio_prefer_vr)
                for (auto w : vr_words) match |= name.find(w) != std::wstring::npos;
            if (match && chosen.empty() && id) { chosen = id; chosen_name = name; }
            if (id) CoTaskMemFree(id);
            d->Release();
        }
        col->Release();
    }
    en->Release();
    if (!chosen.empty()) logf("audio: using %ls", chosen_name.c_str());
    else logf("audio: using the Windows default device");
    return chosen;
}

struct AudioOut : IXAudio2VoiceCallback {
    IXAudio2 *xa = nullptr;
    IXAudio2MasteringVoice *master = nullptr;
    IXAudio2SourceVoice *voice = nullptr;
    std::vector<std::vector<s16>> bufs;
    int next = 0;
    bool init() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT hr = XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
        if (FAILED(hr)) { logf("audio: XAudio2Create failed %08x", (unsigned)hr); return false; }
        std::wstring dev = pick_audio_device();
        hr = xa->CreateMasteringVoice(&master, 0, 0, 0, dev.empty() ? nullptr : dev.c_str());
        if (FAILED(hr) && !dev.empty()) hr = xa->CreateMasteringVoice(&master);
        if (FAILED(hr)) { logf("audio: CreateMasteringVoice failed %08x", (unsigned)hr); return false; }
        WAVEFORMATEX wf = {};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = 2;
        wf.nSamplesPerSec = 44100;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = 4;
        wf.nAvgBytesPerSec = 44100 * 4;
        if (FAILED(xa->CreateSourceVoice(&voice, &wf, 0, 2.0f, this))) return false;
        bufs.resize(8);
        voice->Start();
        return true;
    }
    void pump() {
        XAUDIO2_VOICE_STATE st;
        voice->GetState(&st);
        // the sound waiting beyond what is queued kept at most 100 ms (cut back to 33 ms): see spu_pending
        static int dropped = 0, peak = 0;
        static auto last_log = std::chrono::steady_clock::now();
        int pend = spu_pending();
        peak = std::max(peak, pend);
        if (pend > 4410) dropped += spu_drop(pend - 1470);
        auto now = std::chrono::steady_clock::now();
        if (now - last_log > std::chrono::seconds(10)) {
            if (peak > 2205 || dropped) logf("audio: waiting up to %d ms, dropped %d ms in 10 s", peak * 1000 / 44100, dropped * 1000 / 44100);
            peak = 0, dropped = 0, last_log = now;
        }
        while (st.BuffersQueued < 4) {
            auto &b = bufs[next];
            b.resize(735 * 2);
            spu_fetch(b.data(), 735);
            XAUDIO2_BUFFER xb = {};
            xb.AudioBytes = (UINT32)(b.size() * 2);
            xb.pAudioData = (const BYTE *)b.data();
            voice->SubmitSourceBuffer(&xb);
            next = (next + 1) % (int)bufs.size();
            st.BuffersQueued++;
        }
    }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void *) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void *) override {}
    void STDMETHODCALLTYPE OnLoopEnd(void *) override {}
    void STDMETHODCALLTYPE OnVoiceError(void *, HRESULT) override {}
};

// ------------------------------------------------------------------ input
// Medal of Honor, DualShock in analog mode (the game's default layout: left stick y walk, x turn; right stick x strafe,
// y look): W / S = walk (left stick y), A / D = strafe (right stick x), arrows = D-pad (walk / turn; menus), Page Up /
// Page Down = look up / down (right stick y). Ctrl = fire (Cross; Enter too, accept in menus), Space = jump (Triangle;
// Backspace too, back in menus), R = reload (Square), E = action (R2), Q = next weapon (Circle), C = crouch (L2),
// Z / X = strafe left / right (L1 / R1), Tab = Select, Esc = pause (Start). XInput pad: as a DualShock.
static u16 poll_input() {
    u16 b = 0;
    float lx = 0, ly = 0, rx = 0, ry = 0;
    auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    if (GetForegroundWindow() == hwnd) {
        if (key('W')) ly -= 1;
        if (key('S')) ly += 1;
        if (key('A')) rx -= 1;
        if (key('D')) rx += 1;
        if (key(VK_PRIOR)) ry -= 1;
        if (key(VK_NEXT)) ry += 1;
        if (key(VK_UP)) b |= PAD_UP;
        if (key(VK_DOWN)) b |= PAD_DOWN;
        if (key(VK_LEFT)) b |= PAD_LEFT;
        if (key(VK_RIGHT)) b |= PAD_RIGHT;
        if (key(VK_ESCAPE)) b |= PAD_START;
        if (key(VK_TAB)) b |= PAD_SEL;
        if (key(VK_CONTROL) || key(VK_RETURN)) b |= PAD_X;
        if (key(VK_SPACE) || key(VK_BACK)) b |= PAD_TRI;
        if (key('R')) b |= PAD_SQR;
        if (key('E')) b |= PAD_R2;
        if (key('Q')) b |= PAD_CIR;
        if (key('C')) b |= PAD_L2;
        if (key('Z')) b |= PAD_L1;
        if (key('X')) b |= PAD_R1;
    }
    XINPUT_STATE xs;
    if (XInputGetState(0, &xs) == ERROR_SUCCESS) {
        WORD w = xs.Gamepad.wButtons;
        auto ax = [](SHORT v) { float f = v / 32767.0f; return fabsf(f) < 0.12f ? 0.0f : f; };
        lx += ax(xs.Gamepad.sThumbLX), ly -= ax(xs.Gamepad.sThumbLY);
        rx += ax(xs.Gamepad.sThumbRX), ry -= ax(xs.Gamepad.sThumbRY);
        if (w & XINPUT_GAMEPAD_DPAD_UP) b |= PAD_UP;
        if (w & XINPUT_GAMEPAD_DPAD_DOWN) b |= PAD_DOWN;
        if (w & XINPUT_GAMEPAD_DPAD_LEFT) b |= PAD_LEFT;
        if (w & XINPUT_GAMEPAD_DPAD_RIGHT) b |= PAD_RIGHT;
        if (w & XINPUT_GAMEPAD_START) b |= PAD_START;
        if (w & XINPUT_GAMEPAD_BACK) b |= PAD_SEL;
        if (w & XINPUT_GAMEPAD_A) b |= PAD_X;
        if (w & XINPUT_GAMEPAD_B) b |= PAD_CIR;
        if (w & XINPUT_GAMEPAD_X) b |= PAD_SQR;
        if (w & XINPUT_GAMEPAD_Y) b |= PAD_TRI;
        if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= PAD_L1;
        if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= PAD_R1;
        if (w & XINPUT_GAMEPAD_LEFT_THUMB) b |= 1 << 9;   // L3
        if (w & XINPUT_GAMEPAD_RIGHT_THUMB) b |= 1 << 10;  // R3
        if (xs.Gamepad.bLeftTrigger > 100) b |= PAD_L2;
        if (xs.Gamepad.bRightTrigger > 100) b |= PAD_R2;
    }
    auto to_byte = [](float v) { return (u8)std::max(0, std::min(255, (int)lroundf(128 + std::max(-1.0f, std::min(1.0f, v)) * 127))); };
    g_pads[0].lx = to_byte(lx), g_pads[0].ly = to_byte(ly), g_pads[0].rx = to_byte(rx), g_pads[0].ry = to_byte(ry);
    return b;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_SIZE: d3d_resize(); return 0;
    default: return DefWindowProcA(h, msg, wp, lp);
    }
}

// ------------------------------------------------------------------ services for the VR frontend
static AudioOut g_audio;
void frontend_get_frame(std::vector<u32> &px, int &w, int &h) { display_to_rgba(px, w, h); }
bool frontend_audio_init() { return g_audio.init(); }
void frontend_audio_pump() { g_audio.pump(); }
u16 frontend_poll_xinput() { return poll_input(); }  // keyboard part is inactive without a focused window

// Snapshot for analysis (VR: left stick click / F5; desktop: F5): the whole machine state (loadable with --load-state),
// the 3D capture of the last frame, a screenshot and the caller's notes, as states/<name>.*  Returns the name.
std::string frontend_snapshot(const std::string &notes) {
    CreateDirectoryA("states", nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char name[64];
    snprintf(name, sizeof name, "states/snap_%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
             t.wSecond);
    std::string base = name;
    bool ok = state_save((base + ".st").c_str());
    if (g_capture) dump_capture((base + "_cap.txt").c_str());
    std::vector<u32> px;
    int w, h;
    display_to_rgba(px, w, h);
    save_bmp((base + ".bmp").c_str(), px, w, h);
    if (FILE *f = fopen((base + ".txt").c_str(), "w")) {
        fprintf(f, "state %s\nport1 %d\ngte_h_override %d\n%s\n", ok ? "ok" : "FAILED", g_pads[0].type, g_gte_h_override,
                notes.c_str());
        fclose(f);
    }
    logf("snapshot %s (%s)", base.c_str(), ok ? "ok" : "failed");
    return base.substr(7);
}

int vr_main(int argc, char **argv);  // vr/vr_main.cpp

int main(int argc, char **argv) {
    int frames = -1, shot_every = 0;
    const char *shot = nullptr, *vram_shot = nullptr;
    std::string input, cue;
    bool vr = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) {
            frames = atoi(argv[++i]);
            psx::g_log_name = "psxvr_test.log";  // test runs keep the game's own log
        }
        else if (a == "--shot" && i + 1 < argc) shot = argv[++i];
        else if (a == "--shot-every" && i + 1 < argc) shot_every = atoi(argv[++i]);
        else if (a == "--vram" && i + 1 < argc) vram_shot = argv[++i];
        else if (a == "--rawaudio" && i + 1 < argc) g_wav = fopen(argv[++i], "wb");
        else if (a == "--logcd") psx::g_log_cd = true;
        else if (a == "--input" && i + 1 < argc) input = argv[++i];
        else if (a == "--input-file" && i + 1 < argc) {  // the input script from a file (long scripts exceed the command line)
            if (FILE *inf = fopen(argv[++i], "rb")) {
                char buf[4096];
                size_t got;
                while ((got = fread(buf, 1, sizeof buf, inf)) > 0) input.append(buf, got);
                fclose(inf);
                while (!input.empty() && (unsigned char)input.back() < 32) input.pop_back();
            }
        }
        else if (a == "--cue" && i + 1 < argc) cue = argv[++i];
        else if (a == "--trace") g_trace = true;
        else if (a == "--pcs") g_pc_sample = true;
        else if (a == "--trace-pc" && i + 1 < argc) {
            for (char *t = strtok(argv[++i], ","); t; t = strtok(nullptr, ",")) cpu_add_hook((u32)strtoul(t, nullptr, 16), trace_pc_hook);
        }
        else if (a == "--calls" && i + 1 < argc) sscanf(argv[++i], "%d,%d", &g_calls_from, &g_calls_to);
        else if (a == "--rwatch" && i + 1 < argc) {
            sscanf(argv[++i], "%x-%x@%d", &g_rwatch_range[0], &g_rwatch_range[1], &g_rwatch_frame);
            g_rwatch_range[0] &= 0x1fffffff;
            g_rwatch_range[1] &= 0x1fffffff;
        }
        else if (a == "--watch" && i + 1 < argc) {
            extern u32 g_watch_lo_pub(u32, u32);
            unsigned lo, hi;
            if (sscanf(argv[++i], "%x-%x", &lo, &hi) == 2) g_watch_lo_pub(lo & 0x1fffffff, hi & 0x1fffffff);
        }
        else if (a == "--poke" && i + 1 < argc) {
            unsigned ad, val;
            int fr = 0;
            const char *arg = argv[++i];
            if (sscanf(arg, "%x=%i@%d", &ad, (int *)&val, &fr) >= 2) g_pokes.push_back({ad, (u16)val, fr, strchr(arg, '!') != nullptr});
        }
        else if (a == "--ramdump" && i + 1 < argc) {
            for (char *t = strtok(argv[++i], ","); t; t = strtok(nullptr, ",")) g_ramdump_frames.push_back(atoi(t));
        }
        else if (a == "--gte-h" && i + 1 < argc) g_gte_h_override = (u16)atoi(argv[++i]);
        else if (a == "--cpu-cycles" && i + 1 < argc) g_cpu_instr_cycles = (u32)std::max(1, atoi(argv[++i]));  // overclock: 1
        else if (a == "--view-log") game::g_view_log = true;
        else if (a == "--mg-body" && i + 1 < argc) {  // x,z (game world): the head on a fixed gun, as the headset gives it
            float x = 0, z = 0;
            sscanf(argv[++i], "%f,%f", &x, &z);
            game::set_mounted_body(true, x, z);
        }
        else if (a == "--mg-aim" && i + 1 < argc) {  // yaw_deg,pitch_deg[,deg_per_frame]: aim of a mounted machine gun
            float y = 0, p = 0;                         // (testing; turning by deg_per_frame from frame 0)
            sscanf(argv[++i], "%f,%f,%f", &y, &p, &g_mg_aim_rate);
            g_mg_aim_yaw = y, g_mg_aim_pitch = p;
            game::set_mounted_aim(true, y * 0.0174533f, p * 0.0174533f);
        }
        else if (a == "--aim" && i + 1 < argc) {  // yaw_deg,pitch_deg: shots aimed there (testing)
            float y = 0, p = 0;
            sscanf(argv[++i], "%f,%f", &y, &p);
            game::set_aim(true, y * 0.0174533f, p * 0.0174533f);
        }
        else if (a == "--aim-point" && i + 1 < argc) {  // x,y,z: shots aimed at that point of the game world (testing)
            float x = 0, y = 0, z = 0;
            sscanf(argv[++i], "%f,%f,%f", &x, &y, &z);
            game::set_aim(true, 0, 0);
            game::set_aim_point(true, x, y, z);
        }
        else if (a == "--aim-origin" && i + 1 < argc) {  // x,y,z: the hand's muzzle in the game world (testing)
            float x = 0, y = 0, z = 0;
            sscanf(argv[++i], "%f,%f,%f", &x, &y, &z);
            game::set_aim_origin(true, x, y, z);
        }
        else if (a == "--view-abs" && i + 1 < argc) {  // yaw_deg,pitch_deg: absolute view in the game world (testing)
            float y = 0, p = 0;
            sscanf(argv[++i], "%f,%f", &y, &p);
            g_view_abs[0] = y * 0.0174533f; g_view_abs[1] = p * 0.0174533f; g_view_abs_on = true;
        }
        else if (a == "--body" && i + 1 < argc) game::set_body_heading(true, (float)atof(argv[++i]) * 0.0174533f);  // testing
        else if (a == "--view" && i + 1 < argc) {  // yaw_deg,pitch_deg: fixed head orientation (testing)
            float y = 0, p = 0;
            sscanf(argv[++i], "%f,%f", &y, &p);
            g_mc_view[0] = y * 0.0174533f; g_mc_view[1] = p * 0.0174533f; g_mc_view_on = true;
        }
        else if (a == "--hands-preview" && i + 1 < argc) {  // file.bmp[,trigger,squeeze]: draw the VR hands
            psx::g_log_name = "psxvr_test.log";  // (a test too: the game's own log is kept)
            char fn[512] = {};
            float tr = 0, sq = 0;
            sscanf(argv[++i], "%511[^,],%f,%f", fn, &tr, &sq);
            ID3D11Device *d;
            ID3D11DeviceContext *c;
            if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d,
                                            nullptr, &c))) {
                // PSXVR_FORCE_MODEL=name: that weapon in the hand
                if (getenv("PSXVR_FORCE_MODEL")) vrhands::g_preview_pistol = (const vrhands::PistolModel *)game::weapon_model(0);
                printf("hands preview: %d\n", (int)vrhands::preview_bmp(d, c, fn, tr, sq));
            }
            return 0;
        }
        else if (a == "--preview3d" && i + 1 < argc) g_preview = argv[++i], g_pgxp = g_capture = true;
        else if (a == "--capdump" && i + 1 < argc) g_capdump = argv[++i], g_pgxp = g_capture = true;
        else if (a == "--logbios") g_log_bios = true;
        else if (a == "--model-dump" && i + 1 < argc) g_model_dump = argv[++i], g_pgxp = g_capture = true;
        else if ((a == "--port1" || a == "--port2") && i + 1 < argc) {  // none | digital | dualshock | guncon
            std::string t = argv[++i];
            int type = t == "none" ? PAD_NONE : t == "digital" ? PAD_DIGITAL : t == "guncon" ? PAD_GUNCON : PAD_DUALSHOCK;
            g_port_types[a == "--port1" ? 0 : 1] = type;
        }
        else if (a == "--save-state" && i + 1 < argc) {  // file@frame (headless): the whole machine state
            std::string v = argv[++i];
            size_t at = v.rfind('@');
            g_save_state = v.substr(0, at);
            g_save_state_frame = at == std::string::npos ? 0 : atoi(v.c_str() + at + 1);
        }
        else if (a == "--load-state" && i + 1 < argc) g_load_state = argv[++i];
        else if (a == "--script-port" && i + 1 < argc) g_script_port = atoi(argv[++i]) == 2 ? 1 : 0;
        else if (a == "--vr") vr = true;
        else if (a == "--audio" && i + 1 < argc) g_audio_filter = argv[++i];
    }
    // development: PSXVR_THROW_REPLAY=log - each throw's hand path written in a log ("grenade path:") through the throw's
    // reading again (grenade_from_path), the result printed; then quit
    if (const char *rp = getenv("PSXVR_THROW_REPLAY")) {
        FILE *f = fopen(rp, "r");
        static char line[65536];
        int k = 0;
        while (f && fgets(line, sizeof line, f)) {
            const char *p = strstr(line, "grenade path:");
            if (!p) continue;
            p += 13;
            std::vector<float> ts, ps;
            float t, x, y, z;
            int n;
            while (sscanf(p, " %f,%f,%f,%f%n", &t, &x, &y, &z, &n) == 4) ts.push_back(t), ps.insert(ps.end(), {x, y, z}), p += n;
            GrenadeThrow g = grenade_from_path(ts.data(), ps.data(), (int)ts.size());
            printf("throw %d: %zu samples, peak %.1f m/s -> %.1f m/s at %.0f deg -> %.1f m (from 1.4 m)%s\n", ++k, ts.size(), g.peak,
                   g.speed, g.elev * 57.3f, g.sim_m, g.ok ? "" : " (no throw)");
        }
        if (f) fclose(f);
        return 0;
    }
    if (const char *md = getenv("PSXVR_MESH_DUMP")) {  // development: the weapons' meshes as text, then quit
        game::dump_weapon_meshes(md);
        return 0;
    }
    if (getenv("PSXVR_ROOM_TEST") || getenv("PSXVR_WEAPON_PREVIEW") || getenv("PSXVR_PRIMLOG")) g_pgxp = g_capture = true;
    if (cue.empty()) cue = find_cue();
    if (cue.empty()) {
        MessageBoxA(nullptr,
                    "Disc image not found: put your own copy of the game (.cue + .bin) next to the program.",
                    GAME_TITLE, MB_OK);
        return 1;
    }
    if (!boot(cue)) {
        fprintf(stderr, "boot failed (cue: %s)\n", cue.c_str());
        return 1;
    }
    if (!g_load_state.empty() && !state_load(g_load_state.c_str())) {
        fprintf(stderr, "cannot load state %s\n", g_load_state.c_str());
        return 1;
    }
    if (getenv("PSXVR_EVLOG")) psx::bios_dump_events();
    if (getenv("PSXVR_SPULOG")) psx::g_log_spu = true;  // development: every sound started (voice, sample, caller)
    game::install_capture_hooks();
    if (g_mc_view_on) game::set_view(g_mc_view[0], g_mc_view[1]);
    if (g_view_abs_on) game::set_view_abs(g_view_abs[0], g_view_abs[1]);
    if (frames >= 0) return run_headless(frames, shot, vram_shot, input, shot_every);
    if (vr) return vr_main(argc, argv);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = "MOHUVR";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);
    RECT r = {0, 0, 960, 720};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("MOHUVR", GAME_TITLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                         wc.hInstance, nullptr);
    if (!d3d_init(hwnd)) {
        MessageBoxA(hwnd, "Direct3D 11 init failed", GAME_TITLE, MB_OK);
        return 1;
    }
    AudioOut audio;
    bool have_audio = audio.init();

    using clk = std::chrono::steady_clock;
    const auto frame_dur = std::chrono::nanoseconds(1000000000 / FRAME_HZ);
    auto next = clk::now();
    MSG msg;
    while (!M.quit) {
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) M.quit = true;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        g_pad_buttons = poll_input();
        game::pre_frame();
        cpu_run_frame();
        game::post_frame();
        {
            static bool f5_was = false;
            bool f5 = GetForegroundWindow() == hwnd && (GetAsyncKeyState(VK_F5) & 0x8000);
            if (f5 && !f5_was) frontend_snapshot("desktop");
            f5_was = f5;
        }
        if (have_audio) audio.pump();
        d3d_present_frame();
        next += frame_dur;
        auto now = clk::now();
        if (next > now) std::this_thread::sleep_until(next);
        else if (now - next > std::chrono::milliseconds(100)) next = now;
    }
    return 0;
}
