// OpenXR frontend (D3D11) for Medal of Honor. While the player is in control the world is redrawn in true stereo 3D
// from the captured primitives (scene.cpp), with the game's view driven by the headset (game.cpp); menus, the pause
// and movies are shown on a virtual screen. A DualShock is plugged into port 1: the left stick walks / strafes with the
// body turned where the head looks, the weapon hand's trigger fires towards where the hand points (game::set_aim), the
// other buttons are the game's own, so shooting, damage, enemies and rules stay the original ones.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <map>
#include <atomic>
#include <mutex>
#include <thread>

#include "../core/psx.h"
#include "../core/capture.h"
#include "../core/state.h"
#include "scene.h"
#include "grenade.h"
#include "../game/game.h"
#include "../game/weapons.h"
#include "vr_hands.h"
#include "vr_glove.h"

using namespace psx;

// provided by platform/main_win32.cpp
void frontend_get_frame(std::vector<u32> &px, int &w, int &h);
bool frontend_audio_init();
void frontend_audio_pump();
std::string frontend_snapshot(const std::string &notes);

namespace {

const char *APP_TITLE = GAME_TITLE;  // (CMake: "Medal of Honor Underground VR")

void fail(const char *what, XrResult r = XR_SUCCESS) {
    char buf[512];
    snprintf(buf, sizeof buf, "OpenXR error: %s (XrResult %d)", what, (int)r);
    logf("%s", buf);
    fprintf(stderr, "%s\n", buf);
    MessageBoxA(nullptr, buf, APP_TITLE, MB_OK | MB_ICONERROR);
}

#define XRCHECK(call)                       \
    do {                                    \
        XrResult _r = (call);               \
        if (XR_FAILED(_r)) {                \
            fail(#call, _r);                \
            return 1;                       \
        }                                   \
    } while (0)

// ---------------------------------------------------------------- math helpers (see xmath.h)
Mat4 mul(const Mat4 &a, const Mat4 &b) { return mat_mul(a, b); }
Mat4 identity() { return mat_identity(); }
Mat4 projection(const XrFovf &fov, float n, float f) {
    return mat_frustum(tanf(fov.angleLeft), tanf(fov.angleRight), tanf(fov.angleDown), tanf(fov.angleUp), n, f);
}
Mat4 pose_matrix(const XrPosef &p) {
    return mat_pose(p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w, p.position.x, p.position.y,
                    p.position.z);
}
Mat4 view_from_pose(const XrPosef &p) { return mat_rigid_inverse(pose_matrix(p)); }
float wrap_pi(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

// ---------------------------------------------------------------- D3D11 resources
ID3D11Device *dev;
ID3D11DeviceContext *ctx;
ID3D11VertexShader *vs;
ID3D11PixelShader *ps;
ID3D11PixelShader *ps_disc = nullptr;
ID3D11Buffer *cbuf;
ID3D11SamplerState *sampler;
ID3D11RasterizerState *raster;
ID3D11BlendState *bs_none, *bs_alpha;
ID3D11DepthStencilState *ds_off;
ID3D11Texture2D *game_tex;
ID3D11ShaderResourceView *game_srv;
// 1 x 1 opaque textures: black (cut-scene bands), red (the aim dot on the virtual screen)
ID3D11ShaderResourceView *solid_srv(uint32_t abgr) {
    static std::map<uint32_t, ID3D11ShaderResourceView *> made;
    ID3D11ShaderResourceView *&srv = made[abgr];
    if (!srv) {
        const uint32_t px = abgr;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {&px, 4, 0};
        ID3D11Texture2D *t = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &t))) dev->CreateShaderResourceView(t, nullptr, &srv), t->Release();
    }
    return srv;
}
ID3D11ShaderResourceView *black_srv() { return solid_srv(0xff000000u); }
int game_w = 0, game_h = 0;
bool srgb = false;

const char *shader_src = R"(
cbuffer C : register(b0) { row_major float4x4 mvp; float4 uvr; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; float2 lc : TEXCOORD1; };
VSOut vs_main(uint id : SV_VertexID) {
    float2 c[6] = { float2(-1,-1), float2(-1,1), float2(1,1), float2(-1,-1), float2(1,1), float2(1,-1) };
    VSOut o;
    o.pos = mul(mvp, float4(c[id], 0, 1));
    o.uv = uvr.xy + float2(c[id].x * 0.5 + 0.5, 0.5 - c[id].y * 0.5) * uvr.zw;
    o.lc = c[id];
    return o;
}
float4 ps_main(VSOut i) : SV_Target { return tex.Sample(smp, i.uv); }
// round: only the disc inscribed in the quad, its rim darkened (a lens seen through its tube)
float4 ps_disc(VSOut i) : SV_Target {
    float r = length(i.lc);
    if (r > 1) discard;
    float4 c = tex.Sample(smp, i.uv);
    c.rgb *= saturate((1 - r) * 10);
    return c;
}
)";

bool create_pipeline() {
    ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(shader_src, strlen(shader_src), nullptr, nullptr, nullptr, "vs_main", "vs_5_0", 0, 0, &vsb,
                          &err)))
        return false;
    if (FAILED(D3DCompile(shader_src, strlen(shader_src), nullptr, nullptr, nullptr, "ps_main", "ps_5_0", 0, 0, &psb,
                          &err)))
        return false;
    dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
    dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
    if (SUCCEEDED(D3DCompile(shader_src, strlen(shader_src), nullptr, nullptr, nullptr, "ps_disc", "ps_5_0", 0, 0, &psb, &err)))
        dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_disc);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(Mat4) + 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dev->CreateBuffer(&bd, nullptr, &cbuf);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev->CreateSamplerState(&sd, &sampler);
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &raster);
    D3D11_BLEND_DESC bld = {};
    bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bld, &bs_none);
    auto &rt = bld.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    dev->CreateBlendState(&bld, &bs_alpha);
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dev->CreateDepthStencilState(&dsd, &ds_off);
    return true;
}

// Textured quad (unit square scaled by the model matrix) showing the sub-rectangle (u0,v0)-(u1,v1) of the texture.
void draw_quad_uv(const Mat4 &mvp, ID3D11ShaderResourceView *srv, bool alpha, float u0, float v0, float u1, float v1,
                  ID3D11BlendState *blend = nullptr, const float *factor = nullptr) {
    struct { Mat4 m; float uv[4]; } cb = {mvp, {u0, v0, u1 - u0, v1 - v0}};
    ctx->UpdateSubresource(cbuf, 0, nullptr, &cb, 0, 0);
    ctx->RSSetState(raster);
    ctx->OMSetBlendState(blend ? blend : alpha ? bs_alpha : bs_none, factor, 0xffffffff);
    ctx->OMSetDepthStencilState(ds_off, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &cbuf);
    ctx->PSSetShader(ps, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &srv);
    ctx->PSSetSamplers(0, 1, &sampler);
    ctx->Draw(6, 0);
    ctx->OMSetBlendState(bs_none, nullptr, 0xffffffff);
}
void draw_quad(const Mat4 &mvp, ID3D11ShaderResourceView *srv, bool alpha) { draw_quad_uv(mvp, srv, alpha, 0, 0, 1, 1); }
// The same, only the disc inscribed in the quad
void draw_disc(const Mat4 &mvp, ID3D11ShaderResourceView *srv) {
    if (!ps_disc) return;
    ID3D11PixelShader *keep = ps;
    ps = ps_disc;
    draw_quad_uv(mvp, srv, false, 0, 0, 1, 1);
    ps = keep;
}

// Telescopic sight: the world seen through it is rendered into a texture (from the objective, towards the point the
// shot will hit, as narrow as the magnification makes it), its reticle drawn over it, and shown on the eyepiece's glass.
struct ScopeRT {
    ID3D11Texture2D *tex = nullptr, *depth = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11DepthStencilView *dsv = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    bool tried = false, srgb = false;
    static constexpr int SIZE = 512;
    bool ready(bool want_srgb) {
        if (tried && srgb == want_srgb) return srv != nullptr;
        release();
        tried = true, srgb = want_srgb;
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = SIZE, td.MipLevels = td.ArraySize = 1, td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) return false;
        DXGI_FORMAT f = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = f, rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = f, sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sd.Texture2D.MipLevels = 1;
        td.Format = DXGI_FORMAT_D32_FLOAT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(dev->CreateRenderTargetView(tex, &rd, &rtv)) || FAILED(dev->CreateTexture2D(&td, nullptr, &depth)) ||
            FAILED(dev->CreateDepthStencilView(depth, nullptr, &dsv)) || FAILED(dev->CreateShaderResourceView(tex, &sd, &srv))) {
            release();
            return false;
        }
        return true;
    }
    void release() {
        if (srv) srv->Release(), srv = nullptr;
        if (dsv) dsv->Release(), dsv = nullptr;
        if (depth) depth->Release(), depth = nullptr;
        if (rtv) rtv->Release(), rtv = nullptr;
        if (tex) tex->Release(), tex = nullptr;
    }
};
ScopeRT scope_rt;
ScopeRT cam_rt;  // the camera's screen: what its lens sees (27/11)


// Picture feedback (the opening: the hero waking up, blurred): the game draws the previous picture over the new one at
// 50 % each drawn frame (25 per second), a trail that fades. VR does the same with each eye's (and the mirror's) own
// previous image, the share kept scaled to the headset's rate so the trail lasts as long as in the original.
struct Ghost {
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    UINT w = 0, h = 0;
    bool valid = false;
};
Ghost ghosts[4];
ID3D11BlendState *bs_const = nullptr;
void ghost_reset() { for (Ghost &g : ghosts) g.valid = false; }
void ghost_apply(int slot, ID3D11RenderTargetView *rtv, float keep) {
    if (slot < 0 || slot >= 4) return;
    Ghost &g = ghosts[slot];
    ID3D11Resource *res = nullptr;
    rtv->GetResource(&res);
    ID3D11Texture2D *tex = nullptr;
    if (!res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&tex))) { if (res) res->Release(); return; }
    res->Release();
    D3D11_TEXTURE2D_DESC td;
    tex->GetDesc(&td);
    if (!g.tex || g.w != td.Width || g.h != td.Height) {
        if (g.srv) g.srv->Release(), g.srv = nullptr;
        if (g.tex) g.tex->Release(), g.tex = nullptr;
        D3D11_RENDER_TARGET_VIEW_DESC rd;
        rtv->GetDesc(&rd);
        D3D11_TEXTURE2D_DESC hd = td;
        hd.MipLevels = hd.ArraySize = 1;
        hd.SampleDesc.Count = 1, hd.SampleDesc.Quality = 0;
        hd.Usage = D3D11_USAGE_DEFAULT;
        hd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        hd.CPUAccessFlags = hd.MiscFlags = 0;
        if (FAILED(dev->CreateTexture2D(&hd, nullptr, &g.tex))) { tex->Release(); return; }
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = rd.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(g.tex, &sd, &g.srv))) { g.tex->Release(), g.tex = nullptr; tex->Release(); return; }
        g.w = td.Width, g.h = td.Height, g.valid = false;
    }
    if (g.valid) {
        if (!bs_const) {
            D3D11_BLEND_DESC bd = {};
            auto &rt = bd.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
            rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_BLEND_FACTOR;
            rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            dev->CreateBlendState(&bd, &bs_const);
        }
        float f[4] = {keep, keep, keep, keep};
        draw_quad_uv(mat_identity(), g.srv, false, 0, 0, 1, 1, bs_const, f);
        ID3D11ShaderResourceView *none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }
    ctx->CopyResource(g.tex, tex);
    g.valid = true;
    tex->Release();
}

void upload_game_frame(const std::vector<u32> &px, int w, int h) {
    if (w != game_w || h != game_h) {
        if (game_srv) game_srv->Release();
        if (game_tex) game_tex->Release();
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w;
        td.Height = h;
        td.MipLevels = td.ArraySize = 1;
        td.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        dev->CreateTexture2D(&td, nullptr, &game_tex);
        dev->CreateShaderResourceView(game_tex, nullptr, &game_srv);
        game_w = w;
        game_h = h;
    }
    ctx->UpdateSubresource(game_tex, 0, nullptr, px.data(), w * 4, 0);
}

// ---------------------------------------------------------------- input actions
// PS VR2 Sense / Touch layout:
//   weapon hand trigger = fire (Cross)      weapon hand grip = action (R2: doors, mounted guns)
//   left stick = walk / strafe (towards the gaze)      right stick x = snap turn, up = next weapon (Circle), down = Select
//   A (right, Cross) = jump (Triangle)       B (right, Circle) = crouch (L2)
//   X (left, Square) = reload (Square); in a menu: VR options      Y (left, Triangle) = next weapon (Circle)
//   Menu (Options / Create) = pause (Start)
//   right stick click = save a snapshot (short press) / recentre (held 0.6 s)
// In menus (2D screens) the sticks are the D-pad, A / trigger = Cross (accept), B = Triangle (back).
enum Btn { B_A, B_B, B_X, B_Y, B_MENU, B_RUN, B_COUNT };
const char *BTN_NAMES[B_COUNT] = {"jump", "crouch", "reload", "next_weapon", "pause", "stick_click"};  // stick_click: pause / VR options
const char *BTN_LABELS[B_COUNT] = {"Jump / accept", "Crouch / back", "Reload / VR options", "Next weapon", "Pause",
                                   "Left stick click"};

struct Input {
    XrActionSet set = XR_NULL_HANDLE;
    XrAction move = XR_NULL_HANDLE, turn = XR_NULL_HANDLE, recenter = XR_NULL_HANDLE;
    XrAction btn[B_COUNT] = {};
    XrAction grip_pose = XR_NULL_HANDLE, aim_pose = XR_NULL_HANDLE, trigger = XR_NULL_HANDLE, squeeze = XR_NULL_HANDLE;
    XrAction haptic = XR_NULL_HANDLE;
    XrPath hand_path[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace grip_space[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE}, aim_space[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
};
Input in;

XrPath path(XrInstance inst, const char *s) {
    XrPath p;
    xrStringToPath(inst, s, &p);
    return p;
}

void suggest(XrInstance inst, const char *profile, std::vector<std::pair<XrAction, const char *>> b) {
    std::vector<XrActionSuggestedBinding> v;
    for (auto &x : b) v.push_back({x.first, path(inst, x.second)});
    XrInteractionProfileSuggestedBinding s = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    s.interactionProfile = path(inst, profile);
    s.suggestedBindings = v.data();
    s.countSuggestedBindings = (uint32_t)v.size();
    XrResult r = xrSuggestInteractionProfileBindings(inst, &s);
    if (XR_FAILED(r)) logf("binding suggestion for %s failed (%d)", profile, (int)r);
}

XrAction make_action(XrActionType t, const char *name, const char *label, bool per_hand = false) {
    XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
    ci.actionType = t;
    if (per_hand) {
        ci.countSubactionPaths = 2;
        ci.subactionPaths = in.hand_path;
    }
    strcpy(ci.actionName, name);
    strcpy(ci.localizedActionName, label);
    XrAction a = XR_NULL_HANDLE;
    xrCreateAction(in.set, &ci, &a);
    return a;
}

bool create_actions(XrInstance inst, XrSession sess) {
    XrActionSetCreateInfo si = {XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(si.actionSetName, "medalofhonor");
    strcpy(si.localizedActionSetName, "Medal of Honor");
    if (XR_FAILED(xrCreateActionSet(inst, &si, &in.set))) return false;
    in.move = make_action(XR_ACTION_TYPE_VECTOR2F_INPUT, "move", "Walk");
    in.turn = make_action(XR_ACTION_TYPE_VECTOR2F_INPUT, "turn", "Snap turn / weapon");
    in.recenter = make_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "recenter", "Recenter view");
    for (int i = 0; i < B_COUNT; i++) in.btn[i] = make_action(XR_ACTION_TYPE_BOOLEAN_INPUT, BTN_NAMES[i], BTN_LABELS[i]);
    in.hand_path[0] = path(inst, "/user/hand/left");
    in.hand_path[1] = path(inst, "/user/hand/right");
    in.grip_pose = make_action(XR_ACTION_TYPE_POSE_INPUT, "grip_pose", "Hand", true);
    in.aim_pose = make_action(XR_ACTION_TYPE_POSE_INPUT, "aim_pose", "Weapon aim", true);
    in.trigger = make_action(XR_ACTION_TYPE_FLOAT_INPUT, "trigger", "Trigger", true);
    in.squeeze = make_action(XR_ACTION_TYPE_FLOAT_INPUT, "finger_grip", "Fingers", true);
    in.haptic = make_action(XR_ACTION_TYPE_VIBRATION_OUTPUT, "recoil", "Recoil", true);
    XrAction *b = in.btn;
    static std::vector<std::string> keep;
    keep.reserve(64);
    auto hands = [&](std::vector<std::pair<XrAction, const char *>> v, const char *trig, const char *sq) {
        for (int h = 0; h < 2; h++) {
            std::string side = h ? "/user/hand/right/" : "/user/hand/left/";
            keep.push_back(side + "input/grip/pose");
            v.push_back({in.grip_pose, keep.back().c_str()});
            keep.push_back(side + "input/aim/pose");
            v.push_back({in.aim_pose, keep.back().c_str()});
            keep.push_back(side + "output/haptic");
            v.push_back({in.haptic, keep.back().c_str()});
            if (trig) { keep.push_back(side + "input/" + trig); v.push_back({in.trigger, keep.back().c_str()}); }
            if (sq) { keep.push_back(side + "input/" + sq); v.push_back({in.squeeze, keep.back().c_str()}); }
        }
        return v;
    };
    // Touch layout (SteamVR offers it for the PS VR2 Sense controllers too: Cross = A, Circle = B, Square = X,
    // Triangle = Y, Options / Create = menu)
    suggest(inst, "/interaction_profiles/oculus/touch_controller", hands(
            {{in.move, "/user/hand/left/input/thumbstick"},
             {in.turn, "/user/hand/right/input/thumbstick"},
             {in.recenter, "/user/hand/right/input/thumbstick/click"},
             {b[B_A], "/user/hand/right/input/a/click"},
             {b[B_B], "/user/hand/right/input/b/click"},
             {b[B_X], "/user/hand/left/input/x/click"},
             {b[B_Y], "/user/hand/left/input/y/click"},
             {b[B_MENU], "/user/hand/left/input/menu/click"},
             {b[B_RUN], "/user/hand/left/input/thumbstick/click"}}, "trigger/value", "squeeze/value"));
    suggest(inst, "/interaction_profiles/valve/index_controller", hands(
            {{in.move, "/user/hand/left/input/thumbstick"},
             {in.turn, "/user/hand/right/input/thumbstick"},
             {in.recenter, "/user/hand/right/input/thumbstick/click"},
             {b[B_A], "/user/hand/right/input/a/click"},
             {b[B_B], "/user/hand/right/input/b/click"},
             {b[B_X], "/user/hand/left/input/a/click"},
             {b[B_Y], "/user/hand/left/input/b/click"},
             {b[B_RUN], "/user/hand/left/input/thumbstick/click"}}, "trigger/value", "squeeze/value"));
    suggest(inst, "/interaction_profiles/htc/vive_controller", hands(
            {{in.move, "/user/hand/left/input/trackpad"},
             {in.turn, "/user/hand/right/input/trackpad"},
             {b[B_A], "/user/hand/right/input/trackpad/click"},
             {b[B_B], "/user/hand/right/input/squeeze/click"},
             {b[B_X], "/user/hand/left/input/menu/click"},
             {b[B_Y], "/user/hand/left/input/squeeze/click"},
             {b[B_MENU], "/user/hand/right/input/menu/click"}}, "trigger/value", "squeeze/click"));
    suggest(inst, "/interaction_profiles/khr/simple_controller", hands(
            {{b[B_Y], "/user/hand/left/input/menu/click"},
             {b[B_A], "/user/hand/left/input/select/click"}}, "select/click", nullptr));
    for (int h = 0; h < 2; h++) {
        XrActionSpaceCreateInfo asi = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asi.subactionPath = in.hand_path[h];
        asi.poseInActionSpace.orientation.w = 1;
        asi.action = in.grip_pose;
        xrCreateActionSpace(sess, &asi, &in.grip_space[h]);
        asi.action = in.aim_pose;
        xrCreateActionSpace(sess, &asi, &in.aim_space[h]);
    }
    XrSessionActionSetsAttachInfo at = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1;
    at.actionSets = &in.set;
    return XR_SUCCEEDED(xrAttachSessionActionSets(sess, &at));
}

float stick_move[2], stick_turn[2];  // x right, y forward
bool recenter_state = false;
bool btn_state[B_COUNT];

bool get_bool(XrSession sess, XrAction a) {
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(sess, &gi, &st)) && st.isActive && st.currentState;
}

void get_stick(XrSession sess, XrAction a, float out[2]) {
    out[0] = out[1] = 0;
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    XrActionStateVector2f st = {XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(sess, &gi, &st)) && st.isActive) {
        out[0] = st.currentState.x;
        out[1] = st.currentState.y;
    }
}

float get_float(XrSession sess, XrAction a, XrPath sub) {
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = sub;
    XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(sess, &gi, &st)) && st.isActive ? st.currentState : 0.0f;
}

void haptic_pulse(XrSession sess, int hand, float amplitude, float seconds) {
    XrHapticActionInfo hi = {XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = in.haptic;
    hi.subactionPath = in.hand_path[hand];
    XrHapticVibration v = {XR_TYPE_HAPTIC_VIBRATION};
    v.amplitude = amplitude;
    v.duration = (XrDuration)(seconds * 1e9);
    v.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(sess, &hi, (XrHapticBaseHeader *)&v);
}

// Hands in LOCAL space at the predicted display time
void locate_hands(XrSession sess, XrSpace local, XrTime t, vrhands::HandState hs[2]) {
    for (int h = 0; h < 2; h++) {
        hs[h].valid = false;
        XrSpaceLocation g = {XR_TYPE_SPACE_LOCATION}, a = {XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
        if (in.grip_space[h] && XR_SUCCEEDED(xrLocateSpace(in.grip_space[h], local, t, &g)) &&
            (g.locationFlags & need) == need) {
            hs[h].valid = true;
            hs[h].grip = pose_matrix(g.pose);
            hs[h].aim = hs[h].grip;
            if (XR_SUCCEEDED(xrLocateSpace(in.aim_space[h], local, t, &a)) && (a.locationFlags & need) == need)
                hs[h].aim = pose_matrix(a.pose);
        }
        hs[h].trigger = get_float(sess, in.trigger, in.hand_path[h]);
        hs[h].squeeze = get_float(sess, in.squeeze, in.hand_path[h]);
    }
}

void poll_actions(XrSession sess) {
    XrActiveActionSet aas = {in.set, XR_NULL_PATH};
    XrActionsSyncInfo sync = {XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &aas;
    stick_move[0] = stick_move[1] = stick_turn[0] = stick_turn[1] = 0;
    recenter_state = false;
    for (bool &b : btn_state) b = false;
    if (XR_FAILED(xrSyncActions(sess, &sync))) return;
    for (int i = 0; i < B_COUNT; i++) btn_state[i] = get_bool(sess, in.btn[i]);
    get_stick(sess, in.move, stick_move);
    get_stick(sess, in.turn, stick_turn);
    recenter_state = get_bool(sess, in.recenter);
}

// Digital decisions from analog values: on past 'on', off under 'off' (the game reads its input on its own logic
// frames, every two video frames: a flickering value would be caught or missed at random).
struct Hyst {
    bool on = false;
    bool step(float v, float hi = 0.35f, float lo = 0.25f) {
        on = on ? v > lo : v > hi;
        return on;
    }
};

// ---------------------------------------------------------------- VR options
// X in a menu screen (the pause, the title...) opens the VR options panel: the stick picks a line, A changes it, B or
// X closes it. Saved to vr_options.ini next to the game.
struct VrOptions {
    int weapon_hand = 1;   // 0 left, 1 right
    bool laser = false;    // the aim ray and its dot (off by default)
    int turn = 1;          // 0 none, 1 snap 30, 2 snap 45, 3 smooth
    bool hud = true;       // the game's HUD (compass with health, ammunition) on a panel below the view
    int hud_dist = 1;      // 0 near (1.0 m), 1 normal (1.3 m), 2 far (1.8 m), 3 in the left palm (compass, ammunition)
    int bright = 0;        // brightness of the world: 0 as the game (default) ... 4 much lighter (scene::set_brightness)
    bool manual_reload = true;  // reloaded by hand (magazines, cocking handles, the crossbow's windlass) or by the game
    bool grip_loss = true;      // hit by a burst, the hand on a long gun's fore-end loses its hold
    bool two_hands = true; // long guns need both hands (else one sinks them; the Winchester is pumped by hand), or
                           // one hand is enough (held level; the Winchester pumps itself when held with one)
    float bright_exp() const { static const float e[5] = {1.0f, 0.85f, 0.75f, 0.65f, 0.55f}; return e[bright]; }
    void load() {
        if (FILE *f = fopen("vr_options.ini", "r")) {
            char line[128];
            while (fgets(line, sizeof line, f)) {
                int v = 0;
                if (sscanf(line, "weapon_hand=%d", &v) == 1) weapon_hand = v ? 1 : 0;
                else if (sscanf(line, "laser=%d", &v) == 1) laser = v != 0;
                else if (sscanf(line, "turn=%d", &v) == 1) turn = std::max(0, std::min(3, v));
                else if (sscanf(line, "hud=%d", &v) == 1) hud = v != 0;
                else if (sscanf(line, "hud_dist=%d", &v) == 1) hud_dist = std::max(0, std::min(3, v));
                else if (sscanf(line, "brightness=%d", &v) == 1) bright = std::max(0, std::min(4, v));
                else if (sscanf(line, "two_hands=%d", &v) == 1) two_hands = v != 0;
                else if (sscanf(line, "manual_reload=%d", &v) == 1) manual_reload = v != 0;
                else if (sscanf(line, "grip_loss=%d", &v) == 1) grip_loss = v != 0;
            }
            fclose(f);
        }
    }
    void save() const {
        if (FILE *f = fopen("vr_options.ini", "w")) {
            fprintf(f, "weapon_hand=%d\nlaser=%d\nturn=%d\nhud=%d\nhud_dist=%d\nbrightness=%d\ntwo_hands=%d\nmanual_reload=%d\ngrip_loss=%d\n",
                    weapon_hand, laser ? 1 : 0, turn, hud ? 1 : 0, hud_dist, bright, two_hands ? 1 : 0, manual_reload ? 1 : 0,
                    grip_loss ? 1 : 0);
            fclose(f);
        }
    }
};

// A panel of text drawn with GDI into a texture (redrawn only when it changes).
struct TextPanel {
    int w = 0, h = 0;
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    std::string shown;
    // lines: '\t' splits a label from its value; a line starting with '>' is highlighted; '#' = title
    void render(const std::vector<std::string> &lines, int pw, int ph) {
        std::string key;
        for (auto &l : lines) key += l + "\n";
        if (srv && key == shown && pw == w && ph == h) return;
        shown = key;
        if (!tex || pw != w || ph != h) {
            if (srv) srv->Release(), srv = nullptr;
            if (tex) tex->Release(), tex = nullptr;
            w = pw, h = ph;
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = w;
            td.Height = h;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) return;
            dev->CreateShaderResourceView(tex, nullptr, &srv);
        }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;  // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(dc, bmp);
        RECT all = {0, 0, w, h};
        HBRUSH bg = CreateSolidBrush(RGB(26, 22, 22));
        FillRect(dc, &all, bg);
        DeleteObject(bg);
        RECT frame = {4, 4, w - 4, h - 4};
        HBRUSH red = CreateSolidBrush(RGB(170, 30, 25));
        FrameRect(dc, &frame, red);
        DeleteObject(red);
        int lh = h / (int)std::max<size_t>(lines.size() + 1, 1);
        HFONT font = CreateFontA(-(lh * 6 / 10), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                                 0, "Segoe UI");
        HGDIOBJ oldf = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        for (size_t i = 0; i < lines.size(); i++) {
            std::string l = lines[i];
            bool hi = !l.empty() && l[0] == '>', title = !l.empty() && l[0] == '#';
            if (hi || title) l = l.substr(1);
            int y = (int)(lh / 2 + i * lh);
            if (hi) {
                RECT bar = {14, y, w - 14, y + lh};
                HBRUSH b = CreateSolidBrush(RGB(90, 30, 28));
                FillRect(dc, &bar, b);
                DeleteObject(b);
            }
            SetTextColor(dc, title ? RGB(230, 60, 45) : hi ? RGB(255, 255, 255) : RGB(200, 195, 190));
            size_t tab = l.find('\t');
            RECT r = {30, y, w - 30, y + lh};
            if (title) {
                DrawTextA(dc, l.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            } else {
                DrawTextA(dc, l.substr(0, tab).c_str(), -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                if (tab != std::string::npos) {
                    SetTextColor(dc, hi ? RGB(255, 210, 140) : RGB(215, 170, 120));
                    DrawTextA(dc, l.substr(tab + 1).c_str(), -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                }
            }
        }
        GdiFlush();
        uint8_t *p = (uint8_t *)bits;
        for (int i = 0; i < w * h; i++) p[i * 4 + 3] = 255;
        ctx->UpdateSubresource(tex, 0, nullptr, bits, w * 4, 0);
        SelectObject(dc, oldf);
        DeleteObject(font);
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
};

// ---------------------------------------------------------------- saves to load
// (as in RE Survivor VR 1.2) The snapshots, newest first (states/snap_*.st: the name holds the date and time).
static std::vector<std::string> list_saves() {
    std::vector<std::string> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("states\\snap_*.st", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do out.push_back(fd.cFileName);
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), std::greater<std::string>());
    return out;
}
// "snap_20261126_193105.st" -> "26/11 19:31:05"
static std::string save_label(const std::string &file) {
    size_t i = file.find("snap_");
    if (i == std::string::npos || file.size() < i + 20) return file;
    std::string d = file.substr(i + 5, 15);
    return d.substr(6, 2) + "/" + d.substr(4, 2) + " " + d.substr(9, 2) + ":" + d.substr(11, 2) + ":" + d.substr(13, 2);
}

// The saves to load, as a grid of pictures: 3 columns x 5 rows a page (each save's screenshot, states/<name>.bmp, with
// its date and time under it), the chosen one framed in red; more pages when there are more than 15. Drawn with GDI
// into a texture, again only when the page or the choice changes.
struct SaveGrid {
    static constexpr int COLS = 3, ROWS = 5, PER_PAGE = COLS * ROWS;
    static constexpr int CELL_W = 370, CELL_H = 312, THUMB_W = 352, THUMB_H = 264, HEAD = 96, FOOT = 72, MARGIN = 26;
    static constexpr int W = MARGIN * 2 + COLS * CELL_W, H = HEAD + ROWS * CELL_H + FOOT;
    ID3D11Texture2D *tex = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    std::string shown;
    std::map<std::string, HBITMAP> thumbs;  // (loaded once each)
    HBITMAP thumb(const std::string &st_name) {
        auto it = thumbs.find(st_name);
        if (it != thumbs.end()) return it->second;
        std::string bmp = "states\\" + st_name.substr(0, st_name.size() - 3) + ".bmp";
        HBITMAP b = (HBITMAP)LoadImageA(nullptr, bmp.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
        thumbs[st_name] = b;
        return b;
    }
    void render(const std::vector<std::string> &saves, int sel, const char *bmp_out = nullptr) {
        int page = sel / PER_PAGE, pages = std::max(1, ((int)saves.size() + PER_PAGE - 1) / PER_PAGE);
        std::string key = std::to_string(sel) + "/" + std::to_string(saves.size()) + (saves.empty() ? "" : saves[0]);
        if (!bmp_out && srv && key == shown) return;
        shown = key;
        if (!tex && !bmp_out) {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = W, td.Height = H, td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex))) return;
            dev->CreateShaderResourceView(tex, nullptr, &srv);
        }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = W, bi.bmiHeader.biHeight = -H, bi.bmiHeader.biPlanes = 1, bi.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(dc, bmp);
        auto fill = [&](RECT r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); };
        auto frame = [&](RECT r, COLORREF c, int t) {
            for (int i = 0; i < t; i++) {
                HBRUSH b = CreateSolidBrush(c);
                FrameRect(dc, &r, b);
                DeleteObject(b);
                InflateRect(&r, -1, -1);
            }
        };
        fill({0, 0, W, H}, RGB(26, 22, 22));
        frame({4, 4, W - 4, H - 4}, RGB(170, 30, 25), 2);
        SetBkMode(dc, TRANSPARENT);
        HFONT big = CreateFontA(-44, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
        HFONT fsmall = CreateFontA(-28, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
        HGDIOBJ oldf = SelectObject(dc, big);
        SetTextColor(dc, RGB(230, 60, 45));
        RECT hr = {MARGIN, 0, W - MARGIN, HEAD};
        DrawTextA(dc, "LOAD SAVE", -1, &hr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, fsmall);
        SetTextColor(dc, RGB(215, 170, 120));
        std::string pg = saves.empty() ? "" : "page " + std::to_string(page + 1) + " / " + std::to_string(pages);
        DrawTextA(dc, pg.c_str(), -1, &hr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        if (saves.empty()) {
            SetTextColor(dc, RGB(200, 195, 190));
            RECT r = {MARGIN, HEAD, W - MARGIN, H - FOOT};
            DrawTextA(dc, "No saves yet: click the right stick while playing to save.", -1, &r,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        HDC tdc = CreateCompatibleDC(dc);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        for (int k = 0; k < PER_PAGE; k++) {
            int i = page * PER_PAGE + k;
            if (i >= (int)saves.size()) break;
            int cx = MARGIN + (k % COLS) * CELL_W + (CELL_W - THUMB_W) / 2, cy = HEAD + (k / COLS) * CELL_H;
            RECT tr = {cx, cy, cx + THUMB_W, cy + THUMB_H};
            fill(tr, RGB(10, 10, 10));
            if (HBITMAP tb = thumb(saves[i])) {
                BITMAP bm;
                GetObject(tb, sizeof bm, &bm);
                HGDIOBJ o = SelectObject(tdc, tb);
                StretchBlt(dc, cx, cy, THUMB_W, THUMB_H, tdc, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
                SelectObject(tdc, o);
            }
            bool on = i == sel;
            RECT fr = tr;
            InflateRect(&fr, 5, 5);
            frame(fr, on ? RGB(230, 50, 35) : RGB(70, 60, 58), on ? 5 : 1);
            SetTextColor(dc, on ? RGB(255, 255, 255) : RGB(200, 195, 190));
            RECT lr = {cx, cy + THUMB_H + 6, cx + THUMB_W, cy + CELL_H - 4};
            std::string lab = save_label(saves[i]);
            DrawTextA(dc, lab.c_str(), -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        DeleteDC(tdc);
        SetTextColor(dc, RGB(200, 195, 190));
        RECT fr = {MARGIN, H - FOOT, W - MARGIN, H - 8};
        DrawTextA(dc, "Stick: choose     A: load     B / X: back", -1, &fr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        GdiFlush();
        uint8_t *p = (uint8_t *)bits;
        for (int i = 0; i < W * H; i++) p[i * 4 + 3] = 255;
        if (bmp_out) {  // (development: the panel as a picture, PSXVR_GRID_PREVIEW)
            if (FILE *f = fopen(bmp_out, "wb")) {
                BITMAPFILEHEADER fh = {0x4d42, (DWORD)(sizeof fh + sizeof bi.bmiHeader + W * H * 4), 0, 0,
                                       (DWORD)(sizeof fh + sizeof bi.bmiHeader)};
                fwrite(&fh, sizeof fh, 1, f), fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f), fwrite(bits, 4, (size_t)W * H, f);
                fclose(f);
            }
        } else {
            ctx->UpdateSubresource(tex, 0, nullptr, bits, W * 4, 0);
        }
        SelectObject(dc, oldf);
        DeleteObject(big);
        DeleteObject(fsmall);
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
    void forget_thumbs() {
        for (auto &t : thumbs)
            if (t.second) DeleteObject(t.second);
        thumbs.clear();
    }
};

// (development) the grid of saves drawn into a picture: PSXVR_GRID_PREVIEW=out.bmp[,chosen index] at the end of a
// headless run
void save_grid_preview_impl(const char *spec) {
    std::string out = spec;
    int sel = 0;
    size_t c = out.find(',');
    if (c != std::string::npos) sel = atoi(out.c_str() + c + 1), out = out.substr(0, c);
    SaveGrid g;
    auto saves = list_saves();
    g.render(saves, std::max(0, std::min((int)saves.size() - 1, sel)), out.c_str());
}

// ---------------------------------------------------------------- desktop window
// Shows the game on the monitor while it is played in the headset (for recording videos): 16:9, 80% of the usable
// desktop height, its own view from the head as wide as both eyes together. Closing it ends the game.
// MOHVR_NO_WINDOW=1: none.
bool g_mirror_closed = false;
LRESULT CALLBACK mirror_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_CLOSE) { g_mirror_closed = true; return 0; }
    return DefWindowProcA(w, m, wp, lp);
}
struct Mirror {
    HWND wnd = nullptr;
    IDXGISwapChain1 *sc = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11DepthStencilView *dsv = nullptr;
    int w = 0, h = 0;
    bool srgb = false;
    bool ready() const { return sc && rtv; }
    bool create(ID3D11Device *d, IDXGIFactory1 *f1, bool srgb_rtv) {
        srgb = srgb_rtv;
        WNDCLASSA wc = {};
        wc.lpfnWndProc = mirror_proc;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = "mohuvr_mirror";
        RegisterClassA(&wc);
        RECT work;
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
        int uw = work.right - work.left, uh = work.bottom - work.top;
        int ch = uh * 8 / 10, cw = std::min(uw * 9 / 10, ch * 16 / 9);
        ch = cw * 9 / 16;
        DWORD style = WS_OVERLAPPEDWINDOW;
        RECT r = {0, 0, cw, ch};
        AdjustWindowRect(&r, style, FALSE);
        int ww = r.right - r.left, wh = r.bottom - r.top;
        wnd = CreateWindowA("mohuvr_mirror", APP_TITLE, style, work.left + (uw - ww) / 2, work.top + (uh - wh) / 2, ww, wh,
                            nullptr, nullptr, wc.hInstance, nullptr);
        if (!wnd) return false;
        IDXGIFactory2 *f2 = nullptr;
        if (FAILED(f1->QueryInterface(__uuidof(IDXGIFactory2), (void **)&f2))) return false;
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        HRESULT hr = f2->CreateSwapChainForHwnd(d, wnd, &sd, nullptr, nullptr, &sc);
        f2->Release();
        if (FAILED(hr)) { sc = nullptr; return false; }
        ShowWindow(wnd, SW_SHOWNORMAL);
        fit(d);
        return ready();
    }
    // follow the window's size (it may be resized or maximised)
    void fit(ID3D11Device *d) {
        RECT r;
        GetClientRect(wnd, &r);
        int nw = std::max(1, (int)(r.right - r.left)), nh = std::max(1, (int)(r.bottom - r.top));
        if (rtv && nw == w && nh == h) return;
        if (rtv) rtv->Release(), rtv = nullptr;
        if (dsv) dsv->Release(), dsv = nullptr;
        if (FAILED(sc->ResizeBuffers(0, nw, nh, DXGI_FORMAT_UNKNOWN, 0))) return;
        w = nw, h = nh;
        ID3D11Texture2D *back = nullptr;
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back))) return;
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        d->CreateRenderTargetView(back, &rd, &rtv);
        back->Release();
        D3D11_TEXTURE2D_DESC dd = {};
        dd.Width = w;
        dd.Height = h;
        dd.MipLevels = dd.ArraySize = 1;
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.SampleDesc.Count = 1;
        dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D *dtex = nullptr;
        if (SUCCEEDED(d->CreateTexture2D(&dd, nullptr, &dtex))) {
            d->CreateDepthStencilView(dtex, nullptr, &dsv);
            dtex->Release();
        }
    }
};

struct SwapImage {
    ID3D11Texture2D *tex;
    ID3D11RenderTargetView *rtv;
};
struct EyeSwap {
    XrSwapchain sc;
    int w, h;
    std::vector<SwapImage> imgs;
    ID3D11DepthStencilView *dsv = nullptr;
};

// Ray (origin o, direction d, LOCAL) against the virtual screen (model = rotation / translation, then scale sx, sy
// of the unit square): the hit in the game picture's pixels (w x h), false if it misses.
bool screen_hit(const Mat4 &rigid, float sx, float sy, const float o[3], const float d[3], int w, int h, float &px,
                float &py, float &dist) {
    Mat4 inv = mat_rigid_inverse(rigid);
    float lo[3], ld[3];
    for (int r = 0; r < 3; r++) {
        lo[r] = inv.m[r][0] * o[0] + inv.m[r][1] * o[1] + inv.m[r][2] * o[2] + inv.m[r][3];
        ld[r] = inv.m[r][0] * d[0] + inv.m[r][1] * d[1] + inv.m[r][2] * d[2];
    }
    if (fabsf(ld[2]) < 1e-5f) return false;
    float t = -lo[2] / ld[2];
    if (t <= 0) return false;
    float x = (lo[0] + ld[0] * t) / sx, y = (lo[1] + ld[1] * t) / sy;
    px = (x * 0.5f + 0.5f) * w;
    py = (0.5f - y * 0.5f) * h;
    dist = t;
    return fabsf(x) <= 1.05f && fabsf(y) <= 1.05f;
}

// ---------------------------------------------------------------- emulation thread
// The PS1 runs on its own thread at the console's cadence (NTSC 60 Hz for Underground): a frame of the game with the 3D capture costs a few ms and
// the headset (90 / 120 Hz) cannot wait for it. The headset thread hands over its input (EmuIn), takes the results
// (EmuOut) and the latest captured frame (copied with its VRAM), and draws the latest one at its own rate.
struct EmuIn {
    float mx = 0, my = 0;         // left stick (x right, y forward)
    float tx = 0, ty = 0;         // right stick
    bool fire = false;            // the weapon hand's trigger (with hysteresis)
    bool melee = false;           // a swing of the hand holding an empty weapon: Fire (the game's melee blow)
    bool action = false;          // the weapon hand's grip
    bool mg_grab = false;         // both hands took the fixed gun's handles: get on it (Square)
    bool mg_release = false;      // both hands let go of it: get off (Square)
    bool follow = false;          // room scale: walk the player's eye to where the player physically is
    float follow_tx = 0, follow_tz = 0;  // that point in the game world (x, z, camera units)
    unsigned throw_seq = 0;       // a grenade thrown with the arm (counter): direction (game yaw, pitch up)
    float throw_yaw = 0, throw_pitch = 0, throw_speed = 0;
    bool throw_pos_ok = false;
    float throw_pos[3] = {0, 0, 0};  // where the hand let it go (game world units)
    unsigned pump_seq = 0;            // the Winchester's slide worked by hand (counter)
    bool manual_mode = false;         // the VR option "Reload: MANUAL"
    unsigned wind_seq = 0;            // the Big Joe 5's windlass: eighths of a turn turned by hand (counter)
    bool mg_on = false;           // on a fixed machine gun: where the hands point it (game yaw, pitch up)
    float mg_yaw = 0, mg_pitch = 0;
    bool aim_on = false;          // the weapon hand's direction in the game world (shots go that way)
    float aim_yaw = 0, aim_pitch = 0;
    bool aim_pt_on = false;       // what the aim ray hits, in the game world (world units): shots go exactly there
    float aim_pt[3] = {0, 0, 0};
    bool aim_org_on = false;      // the muzzle in the game world (world units): the shot starts on the hand's line
    float aim_org[3] = {0, 0, 0};
    bool head_on = false;         // the head in the game world (world units): on a fixed gun the player's body is put there
    bool head_rel = false;        // (head_game then from the gun's pivot as the frame was drawn: on a vehicle, 4 Dec)
    float head_game[3] = {0, 0, 0};
    bool btn[B_COUNT] = {};
    bool vr_menu_open = false;
    bool freeze = false;          // the VR options are up over the 3D world: the game stops (the world stays still)
    bool manual_reload = false;   // the held weapon is reloaded by hand (its magazine put in by the other hand)
    unsigned reload_seq = 0;      // a full magazine put in by hand (counter): the game's reload (Square)
    unsigned photo_seq = 0;       // a photo taken (counter): the game's camera - R2 held (its viewfinder), then Fire
    bool camera_r2 = false;       // the camera held up to the eye: R2 held (the game's viewfinder)
    unsigned belt_seq = 0;        // a grenade / bottle taken from the belt (counter): belt_weapon equipped (Circle)
    int belt_weapon = 0;
    unsigned mag_out_seq = 0;     // the magazine taken out of the gun (counter): the gun at 0 rounds
    unsigned mag_back_seq = 0;    // the one taken out put back (counter) with mag_back_rounds
    int mag_back_rounds = 0;
    bool mag_out = false;         // the magazine has been taken out of the gun by hand (it does not fire)
    int swallow = 0;              // emulated frames without input after the VR options closed (added by the VR thread)
    float view_yaw = 0, view_pitch = 0;  // what the game should draw (game yaw, pitch up)
    float gaze_yaw = 0;           // where the head looks now (game yaw): the body faces it
    float head_yaw = 0;           // LOCAL, for a placement
    bool is3d = false;            // the last update of the scene was a 3D view
    unsigned placement_ack = 0;   // the last placement the VR thread has taken over
    bool snap = false;            // save a snapshot after the next frame
    std::string snap_notes;
    std::string load_path;        // load this save (VR options' "Load save")
    bool running = false;
};
struct EmuOut {
    u64 frames = 0, last_render = 0, last_cap = 0;
    unsigned placement_seq = 0;
    unsigned level_seq = 0;       // a level started (counter)
    float placement_world_yaw = 0;
    unsigned shots = 0;           // shots sent to the game (VR: recoil vibration)
    unsigned bullets = 0;         // the player's shots that left the gun (game::player_shots): a spent case each
    float player_heading = 0;
    bool in_control = false;
    bool paused = false;          // the pause menu (game::paused): the virtual screen, not the 3D view
    bool reloading = false;       // the held weapon reloads (game::weapon_reloading): turned in the hand
    bool weapon_empty = false;    // no round left (game::weapon_empty): a swing is the melee blow
    int weapon = 0;               // equipped weapon (game::equipped_weapon)
    int mag = -1, reserve = -1;   // its magazine and reserve (game::weapon_mag / weapon_reserve)
    int health = -1;              // the player's health (game::player_health)
    unsigned snaps = 0;
    std::string snap_name;
    unsigned loads = 0;           // saves loaded (VR: the message)
    bool load_ok = false;
    unsigned room_blocked = 0;    // room_blocked_seq(): the room-scale walk ran into something
    bool mounted = false;         // the player is on a fixed machine gun (game::on_mounted_gun)
    float mg_x = 0, mg_z = 0;     // its pivot (game world units)
    bool feet_ok = false;         // the player's feet height (camera units, y down: game::player_feet_y)
    float feet_y = 0;
    bool gun_near = false;        // a fixed gun within 4 m (or the one the player is on): game::gun_near
    float gun[3] = {0, 0, 0};     // its pivot (game world units, y down)
    float gun_heading = 0;        // its barrel's way (radians, game world: forward (sin, cos) in x / z)
    bool gun_vehicle = false;     // it is a vehicle's (the sidecar's)
    int belt_n = 0, belt[3] = {}, belt_count[3] = {};  // the grenades / bottles on the belt (game::belt_weapons)
};
struct EmuShared {
    std::mutex m;
    EmuIn in;
    EmuOut out;
    bool cap_new = false;
    CapFrame cap;
    std::vector<u16> vram;
    bool pix_new = false;
    std::vector<u32> pix;
    int pix_w = 0, pix_h = 0;
    std::atomic<bool> quit{false};
};
EmuShared emu;

}  // namespace

// Room scale controller (once per emulated frame): walks the player's eye to (tx, tz) (game world, camera units) with
// the game's own walking. The game has no inertia but a steep stick curve (full: 5.8 m/s, 23 cm per logic step) and a
// delay of 1-4 frames: driving the stick at a fixed 45-100% overshot the point by more than the stopping distance and
// the player swung back and forth. Here the wanted speed is proportional to the distance left (there in ~0.15 s, at
// most 2.5 m/s, at least the slowest walk), the distance already on its way (the speeds asked for in the last frames,
// not yet in the position) is taken off, and the game's curve gives the stick (forward and sideways separately).
// Stops within 2.5 cm. Used by the VR emulation thread and by the headless test PSXVR_FOLLOW_TEST.
// Blocked (a wall, a crate: the game's collision): over the last BLK_WIN frames the player moved less than a third of
// what was asked (the asks from before the delay). Counted in room_blocked_seq() for the VR side, which then pulls the
// world along with the head instead of walking into the obstacle. Measured on the live position against the asks, so
// starting, stopping and the delay are not taken for an obstacle.
static unsigned g_room_blocked_seq = 0;
unsigned room_blocked_seq() { return g_room_blocked_seq; }
void room_follow(bool active, float gaze, float tx, float tz, float &lx, float &ly) {
    const int BLK_WIN = 10;
    static float hist[24][2];  // asked velocity (x, z, camera units per frame) of the last frames, newest first
    static float phist[24][2];  // the live position of the last frames, newest first
    static int active_frames = 0, blk_cool = 0;
    static float ptx = 0, ptz = 0, tvx = 0, tvz = 0;  // the point last frame, its velocity (smoothed)
    static bool have_pt = false;
    float ex, ez;
    if (!active || !game::player_xz(ex, ez)) {
        memset(hist, 0, sizeof hist);
        have_pt = false;
        tvx = tvz = 0;
        active_frames = 0;
        return;
    }
    memmove(phist[1], phist[0], sizeof phist - sizeof phist[0]);
    phist[0][0] = ex, phist[0][1] = ez;
    active_frames++;
    if (blk_cool > 0) blk_cool--;
    if (active_frames > game::MOVE_LATENCY_FRAMES + BLK_WIN + 1 && blk_cool == 0) {
        float ax = 0, az = 0;  // asked, that should be in the position by now
        for (int i = game::MOVE_LATENCY_FRAMES + 1; i <= game::MOVE_LATENCY_FRAMES + BLK_WIN; i++) ax += hist[i - 1][0], az += hist[i - 1][1];
        float al = sqrtf(ax * ax + az * az);
        float mx = phist[0][0] - phist[BLK_WIN][0], mz = phist[0][1] - phist[BLK_WIN][1];
        if (al > 0.06f * scene::UNITS_PER_METER && (mx * ax + mz * az) / al < al * 0.33f) {
            g_room_blocked_seq++;
            blk_cool = BLK_WIN;
            static const bool log = getenv("PSXVR_FOLLOWLOG") != nullptr;
            if (log) logf("follow: blocked (asked %.0f, moved %.0f along)", al, (mx * ax + mz * az) / al);
        }
    }
    const float U = scene::UNITS_PER_METER;
    // how fast the point moves (the head walking in the room): followed at that speed too, so the player does not trail
    // behind by the distance the delay and the approach take (10-20 cm at a walk without it)
    if (have_pt) {
        float mx = tx - ptx, mz = tz - ptz;
        if (mx * mx + mz * mz > (0.2f * U) * (0.2f * U)) mx = mz = 0;  // a jump (the world turned): not a walk
        tvx += (mx - tvx) * 0.3f, tvz += (mz - tvz) * 0.3f;
    }
    ptx = tx, ptz = tz, have_pt = true;
    float px = 0, pz = 0;  // still on its way
    for (int i = 0; i < game::MOVE_LATENCY_FRAMES; i++) px += hist[i][0], pz += hist[i][1];
    // where the point will be when this frame's stick shows in the position
    float ax = tx + tvx * game::MOVE_LATENCY_FRAMES, az = tz + tvz * game::MOVE_LATENCY_FRAMES;
    float wx = ax - ex - px, wz = az - ez - pz, d = sqrtf(wx * wx + wz * wz);
    float vx = 0, vz = 0;
    lx = ly = 0;
    // wanted velocity (camera units per frame): the point's own + closing the gap in ~0.15 s
    float k = 1.0f / (0.15f * (float)FRAME_HZ);
    float cx = tvx + wx * k, cz = tvz + wz * k, cv = sqrtf(cx * cx + cz * cz);
    float v = cv * (float)FRAME_HZ / U;  // m/s
    if (d > 0.025f * U || v > 0.15f) {
        v = std::min(2.5f, std::max(game::min_walk_speed(), v));
        v = std::min(v, (d / U) * (float)FRAME_HZ + sqrtf(tvx * tvx + tvz * tvz) * (float)FRAME_HZ / U);  // never past the point in a frame
        if (cv < 1e-4f) cv = 1e-4f;
        float fx, fz, rx, rz;
        game::forward_xz(gaze, fx, fz);
        game::forward_xz(gaze + 1.5707963f, rx, rz);
        float vf = v * (cx * fx + cz * fz) / cv, vr = v * (cx * rx + cz * rz) / cv;  // m/s along the gaze / to its right
        float sf = game::stick_for_speed(fabsf(vf), true), sr = game::stick_for_speed(fabsf(vr), false);
        // a component too slow for the game's dead zone: left out (the other one carries the move)
        if (fabsf(vf) < game::min_walk_speed() * 0.5f) sf = 0, vf = 0;
        if (fabsf(vr) < game::min_walk_speed() * 0.5f) sr = 0, vr = 0;
        ly = vf < 0 ? -sf : sf;
        lx = vr < 0 ? -sr : sr;
        vx = (fx * vf + rx * vr) * U / (float)FRAME_HZ, vz = (fz * vf + rz * vr) * U / (float)FRAME_HZ;
    }
    memmove(hist[1], hist[0], sizeof hist - sizeof hist[0]);
    hist[0][0] = vx, hist[0][1] = vz;
    static const bool log = getenv("PSXVR_FOLLOWLOG") != nullptr;
    if (log) logf("follow: eye %.0f %.0f target %.0f %.0f pending %.0f %.0f -> stick fwd %.2f right %.2f", ex, ez, tx, tz, px, pz, ly, lx);
}

// Left stick -> the game's sticks (forward / back = left y, sideways = right x), as the 2D game with a DualShock: the
// axis the stick leans most towards gets exactly the stick's tilt (pushed that far, the game walks as with a DualShock
// pushed that far: nothing below 38/127, 0.26 m/s at 38, 6.96 m/s at the end); the other axis gets the share that makes
// the game walk in the stick's direction (each axis through the game's own curve). The game then adds the two as in 2D
// with both sticks: a diagonal at the end 5.73 m/s, as the 2D game's (both sticks at the end). Before, one speed from
// the tilt was shared out between the axes: a diagonal went at 7.3 m/s (work/spd2). False: centred.
// ---------------------------------------------------------------- spent cases, dropped magazines
// Small lit boxes thrown out of the gun (a case at each shot, from the ejection port of the held model, or at the pump for
// the Winchester) or dropped (a pistol's empty magazine): gravity, a tumble, bouncing on the game's floor; gone after a
// few seconds. VR only (drawn with the hands).
struct Debris {
    float p[3], v[3];
    Mat4 rot;
    float ax[3], w;
    float life;
    float sx, sy, sz;
    unsigned rgb, rgb2;  // rgb2: a second colour on one end (the shotgun shell's brass head), 0 = none
    bool round;          // a case: drawn as two boxes turned 45 degrees about its length (an octagon)
    int mag = 0;         // a magazine: its rounds + 1 (0: not a magazine): its look (mag_top_boxes)
    float mag_straight = 0, mag_curve = 0;  // a curved magazine's (PistolModel's): drawn by curved_mag_boxes
};
static std::vector<Debris> g_debris;
static unsigned g_rng = 12345;
static float frand() { g_rng = g_rng * 1103515245u + 12345u; return ((g_rng >> 8) & 0xffff) / 65535.0f; }
static Mat4 axis_rot(const float a[3], float ang) {
    float c = cosf(ang), s = sinf(ang), t = 1 - c, x = a[0], y = a[1], z = a[2];
    Mat4 r = identity();
    r.m[0][0] = t * x * x + c, r.m[0][1] = t * x * y - s * z, r.m[0][2] = t * x * z + s * y;
    r.m[1][0] = t * x * y + s * z, r.m[1][1] = t * y * y + c, r.m[1][2] = t * y * z - s * x;
    r.m[2][0] = t * x * z - s * y, r.m[2][1] = t * y * z + s * x, r.m[2][2] = t * z * z + c;
    return r;
}
static void debris_add(const Debris &d) {
    if (g_debris.size() >= 48) g_debris.erase(g_debris.begin());
    g_debris.push_back(d);
}
// a spent case out of the held model's port (G: the model's frame, LOCAL)
static void spawn_case(const vrhands::PistolModel *pm, const Mat4 &G) {
    Debris d = {};
    float dir[3], l = 0;
    for (int r = 0; r < 3; r++) {
        d.p[r] = G.m[r][0] * pm->eject[0] + G.m[r][1] * pm->eject[1] + G.m[r][2] * pm->eject[2] + G.m[r][3];
        dir[r] = G.m[r][0] * pm->eject_dir[0] + G.m[r][1] * pm->eject_dir[1] + G.m[r][2] * pm->eject_dir[2];
        l += dir[r] * dir[r];
    }
    l = sqrtf(l);
    float sp = pm->eject_speed > 0 ? pm->eject_speed * (0.8f + frand() * 0.4f) : 2.0f + frand() * 1.0f;
    for (int r = 0; r < 3; r++) d.v[r] = dir[r] / l * sp + (frand() - 0.5f) * 0.5f;
    d.rot = G;
    for (int r = 0; r < 3; r++) d.rot.m[r][3] = 0;
    float ax[3] = {G.m[0][1] + G.m[0][2] * 0.5f, G.m[1][1] + G.m[1][2] * 0.5f, G.m[2][1] + G.m[2][2] * 0.5f};
    float al = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    for (int r = 0; r < 3; r++) d.ax[r] = ax[r] / al;
    d.w = 18.0f + frand() * 16.0f;
    d.life = 4.0f;
    d.sx = pm->case_len, d.sy = d.sz = 2 * pm->case_r;  // its length across the gun (the model's x)
    d.rgb = pm->case_rgb;
    d.rgb2 = pm->case_rgb != 0xb5913c ? 0xb5913c : 0;
    d.round = true;
    debris_add(d);
}
static void debris_step(float dt, float floor_y) {
    for (auto &d : g_debris) {
        d.life -= dt;
        bool rest = d.v[0] == 0 && d.v[1] == 0 && d.v[2] == 0;
        if (rest) continue;
        d.v[1] -= 9.81f * dt;
        for (int r = 0; r < 3; r++) d.p[r] += d.v[r] * dt;
        if (d.w > 0) d.rot = mul(axis_rot(d.ax, d.w * dt), d.rot);
        float lo = floor_y + std::min(d.sy, d.sz) * 0.5f;
        if (d.p[1] < lo) {
            d.p[1] = lo;
            if (d.v[1] < 0) d.v[1] = -d.v[1] * 0.35f;
            d.v[0] *= 0.55f, d.v[2] *= 0.55f, d.w *= 0.5f;
            if (d.v[1] < 0.25f && fabsf(d.v[0]) + fabsf(d.v[2]) < 0.15f) {
                d.v[0] = d.v[1] = d.v[2] = 0, d.w = 0;
                d.life = std::min(d.life, 1.5f);  // on the floor: gone 1.5 s later
                // lying on the floor: its length level
                float a[3] = {d.rot.m[0][0], 0, d.rot.m[2][0]}, al = sqrtf(a[0] * a[0] + a[2] * a[2]);
                if (al > 1e-3f) {
                    Mat4 r = identity();
                    r.m[0][0] = a[0] / al, r.m[2][0] = a[2] / al, r.m[0][2] = -a[2] / al, r.m[2][2] = a[0] / al;
                    d.rot = r;
                }
            }
        }
    }
    g_debris.erase(std::remove_if(g_debris.begin(), g_debris.end(), [](const Debris &d) { return d.life <= 0; }), g_debris.end());
}
// A curved magazine (the StG 44's, PistolModel::mag_curve) about its frame m (as a straight one's box: size s, its top
// at +y): an arc from its top, straight for `straight` then bending forward (-z) by `curve` radians down to its bottom.
// (30/11, stg_44.glb) its body; on each side the band round its top (1.7 mm proud, 37 mm long: 15 mm of it under the
// well) with its two windows, the pressed grooves (four, and a short fifth low between the pairs); its floor plate
// 25.6 mm across and the tab under it
static void curved_mag_boxes(std::vector<vrhands::Box3> &out, const Mat4 &m, const float s[3], float straight, float curve) {
    const float L = s[1], W = s[0], D = s[2], s0 = std::min(L, straight);
    const float k = curve / std::max(0.01f, L - s0);
    auto at = [&](float u) {  // the frame u along its middle line from the top (y: back up the line, z: its depth)
        float th = u > s0 ? (u - s0) * k : 0.0f;
        Mat4 S = mat_identity();
        S.m[1][1] = cosf(th), S.m[2][1] = sinf(th), S.m[1][2] = -sinf(th), S.m[2][2] = cosf(th);
        S.m[1][3] = L / 2 - std::min(u, s0) - (u > s0 ? sinf(th) / k : 0.0f);
        S.m[2][3] = u > s0 ? -(1.0f - cosf(th)) / k : 0.0f;
        return S;
    };
    // a piece along it from ua to ub (out x, at depth z), cut in lengths of 2.8 cm at most
    auto piece = [&](float ua, float ub, float x, float z, float sx, float sz, unsigned col) {
        int n = std::max(1, (int)ceilf((ub - ua) / 0.028f));
        float du = (ub - ua) / n;
        for (int i = 0; i < n; i++) out.push_back({mul(m, mul(at(ua + (i + 0.5f) * du), mat_translate(x, 0, z))), sx, du * 1.03f, sz, col, 0, 1});
    };
    piece(0, L - 0.007f, 0, 0, W, D, 0x2a2b2e);
    piece(L - 0.007f, L, 0, 0, 0.0256f, D + 0.001f, 0x3a3b3e);
    piece(L, L + 0.003f, 0, 0, 0.0106f, D - 0.007f, 0x3a3b3e);
    for (float sd : {-1.0f, 1.0f}) {
        piece(0, 0.0366f, sd * (W / 2 + 0.00085f), 0, 0.0017f, 0.0488f, 0x323337);
        for (float z : {-0.0125f, 0.0143f}) piece(0.025f, 0.030f, sd * (W / 2 + 0.0017f), z, 0.0004f, 0.008f, 0x0e0e10);
        for (float z : {-0.0185f, -0.0100f, 0.0070f, 0.0155f}) piece(0.042f, 0.205f, sd * W / 2, z, 0.0006f, 0.0030f, 0x1a1b1e);
        piece(0.183f, 0.205f, sd * W / 2, -0.0015f, 0.0006f, 0.0030f, 0x1a1b1e);
    }
}
// A wire box (a grab zone shown: PSXVR_GRAB_ZONES=1): its edges 3 mm thick round c, half size h, turned as R's axes
static void wire_box(std::vector<vrhands::Box3> &out, const float c[3], float h, unsigned rgb, const Mat4 &R) {
    const float T = 0.003f;
    Mat4 C = R;
    C.m[0][3] = c[0], C.m[1][3] = c[1], C.m[2][3] = c[2];
    for (int i = -1; i <= 1; i += 2)
        for (int j = -1; j <= 1; j += 2) {
            out.push_back({mul(C, mat_translate(0, i * h, j * h)), 2 * h + T, T, T, rgb});
            out.push_back({mul(C, mat_translate(i * h, j * h, 0)), T, T, 2 * h + T, rgb});
            out.push_back({mul(C, mat_translate(i * h, 0, j * h)), T, 2 * h + T, T, rgb});
        }
}
// the distance from p to the segment a - b, and where along it (0 at a .. 1 at b) the nearest point is
static float seg_dist(const float p[3], const float a[3], const float b[3], float *t_out = nullptr) {
    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    float dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2], t = dd > 1e-12f ? (w[0] * d[0] + w[1] * d[1] + w[2] * d[2]) / dd : 0.0f;
    t = std::max(0.0f, std::min(1.0f, t));
    if (t_out) *t_out = t;
    float e[3] = {w[0] - d[0] * t, w[1] - d[1] * t, w[2] - d[2] * t};
    return sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
}
// A full magazine's rounds (the game's full count, seen in the saves: 5 Dec), 0 not known
static int mag_full(int w) {
    if (int n = game::weapon_capacity(w)) return n;  // (the game's own table, 5 Dec; this list if it is not found)
    switch (w) {
    case game::WPN_P38: return 8;
    case game::WPN_MP40: return 32;
    case game::WPN_SPRINGFIELD: return 5;   // (the game's sniper rifle: 5, its own value kept - 5 Dec, asked)
    case game::WPN_M1911: return 7;
    case game::WPN_PPK: return 7;
    case game::WPN_STEN: return 32;
    case game::WPN_STG44: return 30;
    case game::WPN_BAR: return 20;
    default: return 0;
    }
}
static void debris_boxes(std::vector<vrhands::Box3> &out) {
    for (const auto &d : g_debris) {
        Mat4 m = d.rot;
        for (int r = 0; r < 3; r++) m.m[r][3] = d.p[r];
        if (d.mag_curve != 0) {
            const float sz[3] = {d.sx, d.sy, d.sz};
            curved_mag_boxes(out, m, sz, d.mag_straight, d.mag_curve);
            continue;
        }
        out.push_back({m, d.sx, d.sy, d.sz, d.rgb, 0, (d.mag || d.rgb == 0x2a2b2e) ? 1 : -1});  // (a magazine: the metal)
        if (d.round) out.push_back({mul(m, mat_rot_x(0.785f)), d.sx, d.sy, d.sz, d.rgb});
        if (d.rgb2) out.push_back({mul(m, mat_translate(d.sx * 0.42f, 0, 0)), d.sx * 0.18f, d.sy * 1.04f, d.sz * 1.04f, d.rgb2});
        if (d.mag) vrhands::mag_look(out, m, d.sx, d.sy, d.sz, d.mag - 1);
    }
}

bool stick_walk(float mx, float my, float &lx, float &ly) {
    lx = ly = 0;
    float m = sqrtf(mx * mx + my * my);
    // Wedged: in some corners the game lets the player out only with the stick pushed to the end (127 of 127, or the
    // D-pad): below that it stays put whatever the direction (save 20261113_101850: forward into the corner, then
    // back at 120 or less did not move it, the D-pad did). The VR stick never goes there (its walking speed), and the
    // player stayed stuck. Pushed while the player has not moved for 8 frames: the game's full push that way for 5 frames
    // (then 60 frames before another try; 15 frames against crates pushed the player 25 cm in and the collision threw it
    // back - a jolt: save 20261113_112141).
    static float px = 0, pz = 0, dx = 0, dy = 0;
    static int still = 0, boost = 0, rest = 0;
    if (m < 0.2f) {
        still = boost = rest = 0;
        return false;
    }
    // the walk the stick asks for (through the game's curve); none (a stick barely tilted: below the game's dead zone)
    // -> the player stands, and that is no wedge: the try below only when a walk is asked (a barely tilted stick gave a
    // jolt every second: standing still was taken for stuck)
    {
        float t = std::min(1.0f, m);  // the tilt (a stick reporting past 1 on a diagonal: as at the end)
        bool fwd = fabsf(my) >= fabsf(mx);
        float v0 = game::speed_for_stick_axis(t, fwd);  // the main axis: the tilt itself
        if (v0 > 0) {
            float ratio = fwd ? fabsf(mx) / fabsf(my) : fabsf(my) / fabsf(mx);  // tan of the angle off the main axis
            float v1 = v0 * ratio, s1 = game::stick_for_speed(v1, !fwd);
            if (v1 < game::min_walk_speed() * 0.5f) s1 = 0;  // too slow for the game's dead zone
            float sf = fwd ? t : s1, sr = fwd ? s1 : t;
            ly = my < 0 ? -sf : sf;
            lx = mx < 0 ? -sr : sr;
        }
    }
    if (lx == 0 && ly == 0) {
        still = boost = rest = 0;
        return true;
    }
    // a new direction (over ~30 degrees away): its own try at once (after the 8 frames), not after the last one's pause
    // (deep in the corner of save 20261113_101252 only forward-left gets out: pushed back first, then forward-left,
    // the try waited and went the old way)
    if ((mx * dx + my * dy) / m < 0.87f) rest = 0, boost = 0;
    dx = mx / m, dy = my / m;
    {
        float x, z;
        if (game::player_xz(x, z)) {
            if (fabsf(x - px) + fabsf(z - pz) < 1.0f) still++;
            else still = 0;
            px = x, pz = z;
        }
        if (rest > 0) rest--;
        if (boost > 0 && --boost == 0) rest = 60;
        else if (boost == 0 && rest == 0 && still >= 8) boost = 5, still = 0;
    }
    if (boost > 0) {
        float k = 1.0f / std::max(fabsf(mx), fabsf(my));
        lx = mx * k, ly = my * k;
        return true;
    }
    // on a ladder: up / down at the game's full push (its D-pad), else it does not step off at the top (game::on_ladder)
    if (game::on_ladder() && fabsf(my) > 0.5f * m) ly = my > 0 ? 1.0f : -1.0f;
    return true;
}

// Hand grenade thrown with the arm: what a real grenade let go from the hand would do. The hand's path (LOCAL metres,
// times in seconds, the last sample at the trigger's release). The trigger is let go a moment after the arm's snap,
// when the hand is already slowing down (in the headset: 10-12 m/s at the snap, 2-4 m/s at the release): the throw is
// the hand's fastest moment within the last 0.25 s - its velocity as a straight fit over 60 ms (one tracking glitch
// does not decide it), at most 15 m/s, with the direction it had then. A real grenade leaving at that speed and angle
// from 1.4 m above the ground lands at R = v cos a / g (v sin a + sqrt((v sin a)^2 + 2 g h)) - a soft lob 1-2 m, an easy
// throw 4-5 m, a hard one 9-10 m. Under 1.2 m/s it is no throw. The game then gets the pitch that makes its own throw
// (fixed force) land as near as it can to R (game::throw_pitch_for). Used by the headset and by the headless test
// PSXVR_GESTURE_TEST.
static bool fit_velocity(const float *ts, const float *ps, int i0, int i1, float v[3]) {
    int k = i1 - i0 + 1;
    if (k < 3) return false;
    float tm = 0, pm[3] = {0, 0, 0};
    for (int i = i0; i <= i1; i++) {
        tm += ts[i] / k;
        for (int c = 0; c < 3; c++) pm[c] += ps[i * 3 + c] / k;
    }
    float stt = 0, stp[3] = {0, 0, 0};
    for (int i = i0; i <= i1; i++) {
        float dt = ts[i] - tm;
        stt += dt * dt;
        for (int c = 0; c < 3; c++) stp[c] += dt * (ps[i * 3 + c] - pm[c]);
    }
    if (stt <= 1e-9f) return false;
    for (int c = 0; c < 3; c++) v[c] = stp[c] / stt;
    return true;
}
GrenadeThrow grenade_from_path(const float *ts, const float *ps, int n) {
    GrenadeThrow g{};
    if (n < 3) return g;
    const float t_end = ts[n - 1];
    float best[3] = {0, 0, 0}, best_sp = -1;
    for (int i1 = n - 1; i1 >= 2 && t_end - ts[i1] <= 0.25f; i1--) {
        int i0 = i1;
        while (i0 > 0 && ts[i1] - ts[i0 - 1] <= 0.06f) i0--;
        if (i1 - i0 < 2) i0 = std::max(0, i1 - 2);
        float v[3];
        if (!fit_velocity(ts, ps, i0, i1, v)) continue;
        float sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (sp > best_sp) best_sp = sp, memcpy(best, v, sizeof best);
    }
    if (best_sp < 0) return g;
    float *v = best;
    float hv = sqrtf(v[0] * v[0] + v[2] * v[2]), sp = best_sp;
    for (int i = 1; i < n; i++) {
        float dt = ts[i] - ts[i - 1];
        if (dt <= 0) continue;
        float d = 0;
        for (int c = 0; c < 3; c++) d += (ps[i * 3 + c] - ps[(i - 1) * 3 + c]) * (ps[i * 3 + c] - ps[(i - 1) * 3 + c]);
        g.peak = std::max(g.peak, sqrtf(d) / dt);
    }
    // An arm swung in the room with a controller goes slower than a real throw (logged in the headset: 2-4 m/s for a
    // soft throw, 5-6.5 m/s for a strong one): the release speed is taken 1.5 times (strong -> ~9-10 m, soft -> ~2 m)
    const float GAIN = 1.5f;
    g.speed = std::min(15.0f, sp * GAIN);
    for (int c = 0; c < 3; c++) g.pos[c] = ps[(n - 1) * 3 + c], g.vel[c] = sp > 0 ? v[c] / sp * g.speed : 0;
    g.elev = atan2f(v[1], std::max(1e-4f, hv));
    g.yaw_local = atan2f(v[0], -v[2]);
    if (g.speed < 1.2f || hv < 0.05f) return g;
    const float G = 9.81f, H = 1.4f;
    float vs = g.speed * sinf(g.elev), vh = g.speed * cosf(g.elev);
    g.sim_m = vh / G * (vs + sqrtf(vs * vs + 2 * G * H));
    g.ok = true;
    return g;
}

static unsigned g_wind_seq_vr = 0;  // (-> EmuIn::wind_seq)
static unsigned g_pump_seq_vr = 0;  // the Winchester's slide worked by hand (VR thread -> emulation thread)

// Room (LOCAL, metres: x right, -z ahead) <-> game world (camera units), for the room scale. A LOCAL yaw l (from -z
// towards +x) is the game heading l - world_yaw, and game heading g walks along game::forward_xz(g). The way back
// projects on forward_xz(0) and forward_xz(90 deg), so it holds whatever the game's convention (MoH: (sin, cos);
// Alien: (-sin, cos) - the atan2 taken from Alien assumed the latter and mirrored every MoH step).
void room_local_to_game(float world_yaw, float dx, float dz, float &gx, float &gz) {
    float d = sqrtf(dx * dx + dz * dz), fx, fz;
    game::forward_xz(atan2f(dx, -dz) - world_yaw, fx, fz);
    gx = fx * d * scene::UNITS_PER_METER, gz = fz * d * scene::UNITS_PER_METER;
}
void room_game_to_local(float world_yaw, float gx, float gz, float &dx, float &dz) {
    float f0x, f0z, f1x, f1z;
    game::forward_xz(0, f0x, f0z);
    game::forward_xz(1.5707963f, f1x, f1z);
    float g = atan2f(gx * f1x + gz * f1z, gx * f0x + gz * f0z), L = sqrtf(gx * gx + gz * gz) / scene::UNITS_PER_METER;
    float l = g + world_yaw;
    dx = sinf(l) * L, dz = -cosf(l) * L;
}

namespace {

u8 stick_byte(float v) { return (u8)std::max(0, std::min(255, (int)lroundf(128.0f + v * 127.0f))); }

void emu_thread_main() {
    using clk = std::chrono::steady_clock;
    PadPort &pad = g_pads[0];
    u64 frames = 0, last_render_emu = 0, last_render = 0, last_cap = 0, last_cap_emu = 0;
    unsigned placement_seq = 0, shots = 0, snaps = 0, level_seq = 0;
    float placed_world_yaw = 0;
    std::string snap_name;
    unsigned loads = 0;
    bool load_ok = false;
    int swallow = 0;
    Hyst wpn_up, wpn_dn, menu_h[4];
    bool prev_fire = false;
    auto t0 = clk::now();
    bool was_running = false;
    while (!emu.quit && !M.quit) {
        EmuIn in;
        // one-off requests (save, load a save) are taken out of the shared input into these and kept until a frame
        // runs: taken and dropped on a turn that only waited for its time (or frozen under the VR options, or the VR
        // side not running yet), a save was lost now and then (as in RE Survivor VR before its 1.2)
        static bool pending_snap = false;
        static std::string pending_notes, pending_load;
        {
            std::lock_guard<std::mutex> lk(emu.m);
            in = emu.in;
            swallow += emu.in.swallow;
            emu.in.swallow = 0;
            if (emu.in.snap) pending_snap = true, pending_notes = emu.in.snap_notes;
            if (!emu.in.load_path.empty()) pending_load = emu.in.load_path;
            emu.in.snap = false;
            emu.in.load_path.clear();
        }
        if (!in.running) { was_running = false; std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        // the VR options opened while playing: the game waits, its last 3D frame stays (in the headset and in the desktop
        // window, behind the panel); the pacing starts again when they close
        if (in.freeze) { was_running = false; std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        if (!was_running) { t0 = clk::now(); frames = 0; last_render_emu = last_cap_emu = 0; was_running = true; }
        // pacing: frame n starts at t0 + n / FRAME_HZ s (after a stall, at most 4 frames are caught up)
        double elapsed = std::chrono::duration<double>(clk::now() - t0).count();
        u64 due = (u64)(elapsed * FRAME_HZ);
        if (due > frames + 4) {
            t0 += std::chrono::duration_cast<clk::duration>(std::chrono::duration<double>((double)(due - frames - 4) / FRAME_HZ));
            due = frames + 4;
        }
        if (frames >= due) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        // a save picked in the VR options: the whole machine is put back (the game's code hooks stay); what the game
        // module kept (headings, throws, the reload) starts again as after a load at start
        if (!pending_load.empty()) {
            load_ok = state_load(pending_load.c_str());
            logf("vr: load %s: %s", pending_load.c_str(), load_ok ? "ok" : "FAILED");
            std::string pending_load_txt = pending_load;
            if (pending_load_txt.size() > 3 && pending_load_txt.compare(pending_load_txt.size() - 3, 3, ".st") == 0)
                pending_load_txt.replace(pending_load_txt.size() - 3, 3, ".txt");
            // (5 Dec: a save loaded keeps its weapons as saved; which ones were loaded in its level comes with it - its
            // .txt - else from its magazines: those known from before, another level's, are not kept)
            if (load_ok) {
                long mask = -1;
                std::string txt = pending_load_txt;
                if (FILE *f = fopen(txt.c_str(), "r")) {
                    char line[256];
                    unsigned m;
                    while (fgets(line, sizeof line, f))
                        if (sscanf(line, "loaded_mask %x", &m) == 1) mask = (long)m;
                    fclose(f);
                }
                game::save_loaded(mask);
            }
            pending_load.clear();
            game::on_state_loaded();
            last_render_emu = last_cap_emu = frames;
            swallow = 12;
            loads++;
        }
        bool control = game::in_control();
        bool in3d = frames - last_render_emu < 25 && in.is3d;
        bool playing = in3d && control && !in.vr_menu_open;
        // the faster CPU (see the VR setup) only while playing: menus, the pause screen and movies keep the game's own
        // timing (the title's figures moved faster, movies stuttered with it)
        {
            static const u32 fast = getenv("PSXVR_CPU_CYCLES") ? (u32)std::max(1, atoi(getenv("PSXVR_CPU_CYCLES"))) : 1;
            g_cpu_instr_cycles = playing ? fast : 2;
        }
        // after a placement, until the VR thread has turned its world, the view and the body come from it
        float view_yaw = in.view_yaw, gaze = in.gaze_yaw;
        if (in.placement_ack != placement_seq) {
            gaze = wrap_pi(in.head_yaw - placed_world_yaw);
            if (gaze < 0) gaze += 6.2831853f;
            view_yaw = gaze;
        }
        game::set_view_abs(view_yaw, in.view_pitch);
        // The body (the camera rig the left stick walks along) always faces where the head looks: forward on the stick
        // walks towards the gaze, sideways strafes, as the game's own dual-stick control does
        game::set_body_heading(playing, gaze);
        game::set_body_pitch(in.view_pitch);
        // on a fixed machine gun the hands aim the gun (its shots go along its barrel, within its limits); the player
        // does not walk (the left stick would move the gun)
        bool mounted = game::on_mounted_gun();
        game::set_aim(playing && in.aim_on && !mounted, in.aim_yaw, in.aim_pitch);
        game::set_aim_point(playing && in.aim_on && in.aim_pt_on && !mounted, in.aim_pt[0], in.aim_pt[1], in.aim_pt[2]);
        game::set_aim_origin(playing && in.aim_on && in.aim_org_on && !mounted, in.aim_org[0], in.aim_org[1], in.aim_org[2]);
        game::set_mounted_body(playing && in.head_on, in.head_game[0], in.head_game[2], in.head_rel);
        game::set_mounted_aim(playing && mounted && in.mg_on, in.mg_yaw, in.mg_pitch);
        static unsigned pumps_seen = 0;
        if (in.pump_seq != pumps_seen) pumps_seen = in.pump_seq, game::weapon_pumped();
        {
            static unsigned winds_seen = 0;
            if (in.wind_seq != winds_seen) game::crossbow_wound((int)std::min(8u, in.wind_seq - winds_seen)), winds_seen = in.wind_seq;
        }
        static unsigned throws_seen = 0;
        if (in.throw_seq != throws_seen) {
            throws_seen = in.throw_seq;
            if (playing) game::start_throw(in.throw_yaw, in.throw_pitch, in.throw_speed, in.throw_pos_ok ? in.throw_pos : nullptr);
        }
        u16 b = 0;
        float lx = 0, ly = 0;
        if (playing) {
            // left stick: the direction only, always at the same speed (walk_speed; run = the game's full speed, as
            // its D-pad). The game's own analog speed is very steep (1.6 m/s at 2/3, 5.8 at full): a stick a bit more or
            // less pushed made the walk go faster and slower.
            if (mounted) {
                room_follow(false, gaze, 0, 0, lx, ly);
                lx = ly = 0;
            } else if (stick_walk(in.mx, in.my, lx, ly)) {
                room_follow(false, gaze, 0, 0, lx, ly);
            } else {
                // room scale: without the stick the player steps after the headset (the game's own walking, with its
                // collision): see room_follow
                room_follow(in.follow, gaze, in.follow_tx, in.follow_tz, lx, ly);
            }
            // a grenade goes with the arm's throw (below), not on the trigger
            // (an empty weapon: the trigger does nothing - the game's melee blow comes from the swing, below)
            // manual reload: the game does not reload by itself; an empty magazine does not fire (no shot, no vibration)
            game::set_manual_reload(in.manual_reload);
            game::set_manual_mode(in.manual_mode);
            bool dry = in.manual_reload && (game::weapon_mag() == 0 || in.mag_out);  // (no magazine in: no shot)
            if (in.fire && !dry && !game::weapon_is_grenade(game::equipped_weapon()) && !game::weapon_empty()) b |= game::PAD_FIRE;
            {  // a magazine put in by hand: the game's reload (Square, held 6 frames)
                static unsigned reload_seen = 0;
                static int reload_hold = 0, by_hand_t = 0, check_t = -1, mag_before = 0;
                // (30/11: the Big Joe 5's dart laid in the headset did not reload - save 20261130_194303, where Square
                // reloads it headless. The Square from the hand now lets the game reload for 40 frames, not only the 6
                // it is held (the game may see it a frame or more late), and the result is logged 90 frames later.)
                if (in.reload_seq != reload_seen) {
                    reload_seen = in.reload_seq, reload_hold = 6, by_hand_t = 40, check_t = 90, mag_before = game::weapon_mag();
                    logf("reload by hand: Square sent (weapon %d, mag %d, reserve %d)", game::equipped_weapon(), mag_before,
                         game::weapon_reserve());
                }
                if (check_t >= 0 && check_t-- == 0)
                    logf("reload by hand: mag %d -> %d (reserve %d)%s", mag_before, game::weapon_mag(), game::weapon_reserve(),
                         game::weapon_mag() > mag_before ? "" : " - NOT RELOADED");
                if (by_hand_t > 0) by_hand_t--;
                static unsigned out_seen = 0, back_seen = 0;
                if (in.mag_out_seq != out_seen) out_seen = in.mag_out_seq, game::weapon_mag_out();
                if (in.mag_back_seq != back_seen) back_seen = in.mag_back_seq, game::weapon_mag_in(in.mag_back_rounds);
                game::set_reload_by_hand(reload_hold > 0 || by_hand_t > 0 || (in.btn[B_X] && !mounted && !in.manual_reload));
                if (reload_hold > 0) b |= game::PAD_RELOAD, reload_hold--;
            }
            {  // a photo (the papers' item: the camera): R2 held - the game's viewfinder - and Fire pressed in it (27/11,
               // measured: R2 + Cross takes the picture, the screen flashes white; Cross alone shows the papers)
                static unsigned photo_seen = 0;
                static int photo_t = -1;
                if (in.photo_seq != photo_seen) photo_seen = in.photo_seq, photo_t = in.camera_r2 ? 10 : 0;  // (up: Fire only)
                if (in.camera_r2) b |= game::PAD_R2;
                if (photo_t >= 0) {
                    if (photo_t < 34) b |= game::PAD_R2;
                    if (photo_t >= 10 && photo_t < 16) b |= game::PAD_FIRE;
                    if (++photo_t >= 34) photo_t = -1;
                }
            }
            if (in.melee) b |= game::PAD_FIRE;  // the swing of an empty weapon: the game's melee blow
            if (game::throw_fire()) b |= game::PAD_FIRE;
            {  // the action (Square): a short press when the grip closes (held, Square would reload a long gun again and again)
                static bool prev = false;
                static int hold = 0;
                // X: the action too (Square, as the game's own button: doors, switches - and the reload of the weapons
                // not reloaded by hand); on a fixed gun nothing (Square there gets off it: only the hands do that)
                static bool prev_x = false;
                bool x = in.btn[B_X] && !mounted;
                if ((in.action && !prev) || (x && !prev_x)) hold = 6;
                prev = in.action, prev_x = x;
                if (hold > 0) b |= game::PAD_ACTION, hold--;
            }
            // the fixed gun is taken and left with the hands (see "Fixed machine gun" in the VR thread): Square gets
            // on it and off it (save 183809: on it 7 frames after Square from where the player stood, 1.35 m away)
            bool sq_hands = (in.mg_grab && !mounted) || (in.mg_release && mounted);
            if (sq_hands) b |= game::PAD_SQR;
            game::square_from_hands(sq_hands);
            if (in.btn[B_A]) b |= game::PAD_JUMP;
            if (in.btn[B_B]) b |= game::PAD_CROUCH;
            if (in.btn[B_Y]) b |= game::PAD_NEXT_WEAPON;
            {  // a grenade / bottle taken from the belt (5 Dec): the next weapon change takes that one (game::want_weapon)
                static unsigned belt_seen = 0;
                static int circle_hold = 0;
                static int want = 0, want_t = 0;
                if (in.belt_seq != belt_seen) {
                    belt_seen = in.belt_seq;
                    want = 0;
                    if (game::equipped_weapon() != in.belt_weapon)
                        game::want_weapon(in.belt_weapon), circle_hold = 4, want = in.belt_weapon, want_t = 0;
                    logf("belt: weapon %x asked (held %x)", in.belt_weapon, game::equipped_weapon());
                }
                // (Circle not taken - in the middle of a throw, a raise: pressed again every half second, for 3 s)
                // (never while a change is under way: Circle then broke it off halfway - save 20261205_223043)
                if (want) {
                    if (game::equipped_weapon() == want || ++want_t > 180) want = 0;
                    else if (want_t % 30 == 0 && !game::weapon_switching()) game::want_weapon(want), circle_hold = 4;
                }
                if (circle_hold > 0) b |= game::PAD_NEXT_WEAPON, circle_hold--;
            }
            // right stick up: next weapon; down: Select
            if (wpn_up.step(in.ty, 0.7f, 0.4f)) b |= game::PAD_NEXT_WEAPON;
            if (wpn_dn.step(-in.ty, 0.7f, 0.4f)) b |= game::PAD_SELECT;
            if (in.fire && !prev_fire) shots++, game::weapon_fired();
        } else {
            // menu mode (the pause, the title, the inventory screens, the opening): the sticks are the D-pad, A
            // accepts (Cross), B goes back (Triangle); the trigger accepts too
            float sx = fabsf(in.mx) > fabsf(in.tx) ? in.mx : in.tx, sy = fabsf(in.my) > fabsf(in.ty) ? in.my : in.ty;
            if (menu_h[0].step(sy, 0.6f, 0.35f)) b |= game::PAD_UP;
            if (menu_h[1].step(-sy, 0.6f, 0.35f)) b |= game::PAD_DOWN;
            if (menu_h[2].step(-sx, 0.6f, 0.35f)) b |= game::PAD_LEFT;
            if (menu_h[3].step(sx, 0.6f, 0.35f)) b |= game::PAD_RIGHT;
            if (in.btn[B_A] || in.fire) b |= game::PAD_ACCEPT;
            if (in.btn[B_B]) b |= game::PAD_BACK;
            if (in.btn[B_Y]) b |= game::PAD_TRI;
        }
        prev_fire = in.fire;
        if (in.btn[B_MENU]) b |= game::PAD_PAUSE;
        if (in.vr_menu_open || swallow > 0) b = 0, lx = ly = 0;  // the game waits while the VR options are up
        if (swallow > 0) swallow--;
        g_pad_buttons = 0;
        pad.buttons = b;
        // Medal of Honor's analog layout: left stick y walks, right stick x strafes; the left stick x (turn) and the
        // right stick y (look) stay centred: turning and looking are the head's (and the snap turn's). In menus the
        // sticks are the D-pad (above).
        pad.ly = stick_byte(-ly);
        pad.rx = stick_byte(lx);
        pad.lx = pad.ry = 0x80;
        game::pre_frame();
        cpu_run_frame();
        game::post_frame();
        frames++;
        // The game placed the player (a new level, a scripted move): the world is turned so that the player looks the
        // way the game turned it, wherever the head faces now.
        if (game::take_placement()) {
            placed_world_yaw = wrap_pi(in.head_yaw - game::player_heading());
            placement_seq++;
            logf("placement: heading %.0f deg, world turned", game::player_heading() * 57.2958f);
        }
        if (game::take_level_start()) {  // (5 Dec: the VR recentres and has the weapon in the hand loaded)
            level_seq++;
            game::level_started();
            logf("level start");
        }
        if (game::render_count() != last_render) last_render = game::render_count(), last_render_emu = frames;
        if (pending_snap) {
            pending_snap = false;
            {  // (the weapons loaded in the level saved with it: game::save_loaded)
                char m[48];
                snprintf(m, sizeof m, "\nloaded_mask %08x", game::loaded_mask());
                snap_name = frontend_snapshot(pending_notes + m);
            }
            snaps++;
        }
        // hand over the results, the latest captured frame and the game's picture
        bool new_cap = g_cap_done.number != last_cap;
        std::vector<u32> px;
        int pw = 0, phh = 0;
        frontend_get_frame(px, pw, phh);
        {
            std::lock_guard<std::mutex> lk(emu.m);
            if (new_cap) {
                last_cap = g_cap_done.number;
                last_cap_emu = frames;
                emu.cap = g_cap_done;
                emu.vram.assign(gpu_vram(), gpu_vram() + 1024 * 512);
                emu.cap_new = true;
            }
            emu.pix.swap(px);
            emu.pix_w = pw, emu.pix_h = phh;
            emu.pix_new = true;
            EmuOut &o = emu.out;
            o.frames = frames;
            o.last_render = last_render_emu;
            o.last_cap = last_cap_emu;
            o.placement_seq = placement_seq, o.level_seq = level_seq;
            o.placement_world_yaw = placed_world_yaw;
            o.shots = shots;
            o.bullets = game::player_shots();
            o.player_heading = game::player_heading();
            o.in_control = control;
            o.paused = game::paused();
            o.reloading = game::weapon_reloading();
            o.weapon_empty = game::weapon_empty();
            o.weapon = game::equipped_weapon();
            o.mag = game::weapon_mag(), o.reserve = game::weapon_reserve(), o.health = game::player_health();
            o.snaps = snaps;
            o.snap_name = snap_name;
            o.loads = loads, o.load_ok = load_ok;
            o.room_blocked = room_blocked_seq();
            o.mounted = game::mounted_gun_xz(o.mg_x, o.mg_z);
            o.feet_ok = game::player_feet_y(o.feet_y);
            o.gun_near = game::gun_near(o.gun, &o.gun_heading, &o.gun_vehicle);
            o.belt_n = game::belt_weapons(o.belt, o.belt_count);
        }
    }
}

}  // namespace

int vr_main(int, char **) {
    // ---- instance
    const char *exts[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ci = {XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy(ci.applicationInfo.applicationName, "Medal of Honor Underground VR");
    ci.applicationInfo.applicationVersion = 1;
    strcpy(ci.applicationInfo.engineName, "psxvr");
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = 1;
    ci.enabledExtensionNames = exts;
    XrInstance inst;
    XRCHECK(xrCreateInstance(&ci, &inst));
    {
        XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
        xrGetInstanceProperties(inst, &ip);
        logf("OpenXR runtime: %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
             XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));
    }
    XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId sys;
    XRCHECK(xrGetSystem(inst, &sgi, &sys));

    // ---- D3D11 device on the headset's adapter
    PFN_xrGetD3D11GraphicsRequirementsKHR getReq = nullptr;
    XRCHECK(xrGetInstanceProcAddr(inst, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction *)&getReq));
    XrGraphicsRequirementsD3D11KHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    XRCHECK(getReq(inst, sys, &req));
    IDXGIFactory1 *factory;
    CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&factory);
    IDXGIAdapter1 *adapter = nullptr, *a;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        if (memcmp(&d.AdapterLuid, &req.adapterLuid, sizeof(LUID)) == 0) { adapter = a; break; }
        a->Release();
    }
    D3D_FEATURE_LEVEL fl = std::max(req.minFeatureLevel, D3D_FEATURE_LEVEL_11_0);
    if (FAILED(D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                 &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
        fail("D3D11CreateDevice");
        return 1;
    }

    // ---- session
    XrGraphicsBindingD3D11KHR gb = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    gb.device = dev;
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb;
    sci.systemId = sys;
    XrSession sess;
    XRCHECK(xrCreateSession(inst, &sci, &sess));

    XrReferenceSpaceCreateInfo rs = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rs.poseInReferenceSpace.orientation.w = 1;
    XrSpace space;
    XRCHECK(xrCreateReferenceSpace(sess, &rs, &space));

    // ---- swapchains
    uint32_t nfmt;
    xrEnumerateSwapchainFormats(sess, 0, &nfmt, nullptr);
    std::vector<int64_t> fmts(nfmt);
    xrEnumerateSwapchainFormats(sess, nfmt, &nfmt, fmts.data());
    int64_t fmt = fmts.empty() ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : fmts[0];
    for (int64_t f : fmts)
        if (f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) { fmt = f; break; }
    srgb = fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;

    uint32_t nviews;
    xrEnumerateViewConfigurationViews(inst, sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &nviews, nullptr);
    std::vector<XrViewConfigurationView> vcv(nviews, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xrEnumerateViewConfigurationViews(inst, sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, nviews, &nviews, vcv.data());
    std::vector<EyeSwap> eyes(nviews);
    for (uint32_t e = 0; e < nviews; e++) {
        XrSwapchainCreateInfo sc = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sc.format = fmt;
        sc.sampleCount = 1;
        sc.width = vcv[e].recommendedImageRectWidth;
        sc.height = vcv[e].recommendedImageRectHeight;
        sc.faceCount = sc.arraySize = sc.mipCount = 1;
        XRCHECK(xrCreateSwapchain(sess, &sc, &eyes[e].sc));
        eyes[e].w = sc.width;
        eyes[e].h = sc.height;
        uint32_t n;
        xrEnumerateSwapchainImages(eyes[e].sc, 0, &n, nullptr);
        std::vector<XrSwapchainImageD3D11KHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        xrEnumerateSwapchainImages(eyes[e].sc, n, &n, (XrSwapchainImageBaseHeader *)imgs.data());
        for (auto &im : imgs) {
            D3D11_RENDER_TARGET_VIEW_DESC rd = {};
            rd.Format = (DXGI_FORMAT)fmt;
            rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            ID3D11RenderTargetView *rtv;
            dev->CreateRenderTargetView(im.texture, &rd, &rtv);
            eyes[e].imgs.push_back({im.texture, rtv});
        }
        D3D11_TEXTURE2D_DESC dd = {};
        dd.Width = eyes[e].w;
        dd.Height = eyes[e].h;
        dd.MipLevels = dd.ArraySize = 1;
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.SampleDesc.Count = 1;
        dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D *dtex;
        dev->CreateTexture2D(&dd, nullptr, &dtex);
        dev->CreateDepthStencilView(dtex, nullptr, &eyes[e].dsv);
    }
    logf("VR: %u views %dx%d, format %lld", nviews, eyes[0].w, eyes[0].h, (long long)fmt);
    Mirror mirror;
    if (!getenv("MOHUVR_NO_WINDOW")) {
        if (mirror.create(dev, factory, srgb)) logf("desktop window: %dx%d", mirror.w, mirror.h);
        else logf("desktop window: not available");
    }

    if (!create_pipeline()) { fail("shader compile"); return 1; }
    if (!vrhands::init(dev, ctx)) { fail("hands shader compile"); return 1; }
    VrOptions opt;
    opt.load();
    scene::set_brightness(opt.bright_exp());
    TextPanel menu_panel, hint_panel;
    SaveGrid save_grid;                  // the saves to load, as pictures (the VR options' "Load save")
    bool grid_open = false;
    int grid_sel = 0;
    std::string load_request;            // load this save (-> EmuIn::load_path)
    std::vector<std::string> load_list;  // the saves, newest first
    std::string load_msg;
    int menu_sel = 0;
    bool vr_menu_open = false;
    bool menu_over_3d = false;    // the VR options were opened over the 3D world (the game waits, the world stays)
    int menu_swallow = 0;  // emulated frames the game still gets no input after the panel closed
    Mat4 menu_pose = identity(), hint_pose = identity();
    auto hint_until = std::chrono::steady_clock::now();
    int held_weapon = 0;            // the equipped weapon (from the emulation thread)
    bool emu_in_control = false;    // the player controls the game (from the emulation thread, last exchange)
    bool emu_mounted = false;       // the player is on a fixed machine gun (the hands aim it)
    float eo_mg[2] = {0, 0};        // its pivot (game world units)
    bool eo_feet_ok = false;        // the player's feet (camera units, y down)
    unsigned eo_bullets = 0;        // the player's shots so far (EmuOut)
    int eo_mag = -1, eo_reserve = -1;  // the held weapon's magazine and reserve (EmuOut)
    int eo_health = -1;                // the player's health (EmuOut)
    bool grip_slip = false;            // hit by a burst: the other hand's hold on a long gun slipped (until it opens)
    unsigned g_reload_seq_vr = 0;   // full magazines put in by hand (-> EmuIn::reload_seq)
    unsigned g_photo_seq_vr = 0;    // photos taken with the camera hand's trigger (-> EmuIn::photo_seq)
    bool g_cam_on = false, g_cam_raised = false;  // the camera drawn this frame; held up to the eye (-> EmuIn::camera_r2)
    Mat4 g_cam_lens, g_cam_screen;
    float vf_crop[4] = {38 / 512.0f, 14 / 240.0f, 478 / 512.0f, 221 / 240.0f};  // the game's viewfinder window (u0 v0 u1 v1)
    unsigned g_mag_out_seq_vr = 0, g_mag_back_seq_vr = 0;  // (-> EmuIn::mag_out_seq / mag_back_seq)
    int g_mag_back_rounds_vr = 0;
    bool manual_reload_vr = false;  // the held weapon is reloaded by hand
    bool mag_out_vr = false;        // its magazine taken out by hand
    bool bolt_back_vr = false;      // the Sten's cocking handle hooked back in its safety notch (no shot)
    bool rack_needed_vr = false;    // (a closed bolt, the StG 44's) a full magazine in, the handle not yet pulled (no shot)
    bool reload_hand_busy_vr = false;  // the free hand holds a magazine or the cocking handle
    bool xb_manual_vr = false, xb_not_ready_vr = false;
    bool pf_manual_vr = false, pf_not_ready_vr = false;
    bool wn_manual_vr = false;  // the Winchester loaded by hand, shell by shell  // the Panzerfaust reloaded by hand; fired and not yet changed
    bool sight_tune_vr = false;  // (PSXVR_SIGHT_TUNE=1) the right stick sets the Big Joe 5's rear sight crosspiece
    bool xb_rear_vr = false;  // the Big Joe 5's pistol grip taken by the weapon hand (it shoots only so)
    Mat4 xb_rear_pose = mat_identity();  // (its frame: the gun's model frame, its origin the pistol grip's fist)  // the crossbow reloaded by hand; not cocked or no dart (no shot)
    unsigned reload_epoch_vr = 0;   // changes when a save is loaded (the manual reload starts again)
    Mat4 sten_shown;                // the held gun's frame as drawn last frame (the two hands' hold on its magazine)
    bool sten_shown_ok = false;
    float eo_feet_y = 0;
    bool eo_gun_near = false;       // a fixed gun near (or the one the player is on)
    float eo_gun[3] = {0, 0, 0};    // its pivot (game world units, y down)
    float eo_gun_heading = 0;       // its barrel's way (game world, radians)
    bool eo_gun_vehicle = false;    // a vehicle's gun (the sidecar's): the handles' place differs
    int eo_belt_n = 0, eo_belt[3] = {}, eo_belt_count[3] = {};  // the grenades / bottles on the belt (EmuOut)
    unsigned g_belt_seq_vr = 0;     // taken from the belt (-> EmuIn::belt_seq / belt_weapon)
    int g_belt_weapon_vr = 0;
    int g_grenade_hand = -1;        // the hand that took the grenade / bottle from the belt (it holds it), -1 the weapon hand
    bool g_molotov_lit = false;     // the bottle's rag lit (by the lighter in the other hand: 6 Dec)
    bool g_lighter_on = false;      // the lighter drawn this frame; its flame (LOCAL)
    float g_lighter_flame[3] = {0, 0, 0};
    bool g_belt_grip = false;       // the grip that took it from the belt still closed: opening it throws (as the trigger's let go)
    int g_return_weapon = 0;        // the quick throw: the weapon held before the belt's grenade, taken again after the throw
    std::chrono::steady_clock::time_point g_return_at{};  // (when: the throw's time after it left the hand)
    std::chrono::steady_clock::time_point g_belt_t{};  // when (the hand kept for it while the change is on its way)
    std::vector<std::pair<const vrhands::PistolModel *, Mat4>> g_belt_draw;  // the belt's models this frame (drawn per eye)
    bool g_near_belt[2] = {false, false};  // a hand over a belt item (its grip takes it, not the action)
    bool mg_grab = false, mg_release = false;  // to the emulation thread (EmuIn)
    bool mg_by_action = false;  // on the gun by the action button (X): seated - the head's moves left out, off by X again
    bool mg_pinned = false;     // on a gun: its pivot kept at one place in the room (the vehicle it is on goes by)
    bool mg_on_handles = false; // both hands squeezed on the gun's handles (the yellow cubes)
    float mg_pin_at[3] = {0, 0, 0};  // (that place: x, z; applied right before the world is drawn)
    bool mg_dy_drop = false;    // (a recentre: the height still being given back after a gun dropped)
    float gun_local[3] = {0, 0, 0}; // the near gun's pivot in the room (LOCAL), when gun_local_ok
    bool gun_local_ok = false;
    float gun_fwd[3] = {0, 0, -1};  // the near gun's barrel way in the room (LOCAL, level), when gun_local_ok
    bool following = false, follow_blocked = false, have_prev_eye = false;  // room scale (see below)
    // "Out of body" after getting off a fixed gun: the game puts the player ~1.7 m back while the head is still at the
    // handles. The player is left there (no room-scale walking, the world still), the head free; walking back to it
    // (the head within 0.35 m of the game's eye) joins them again; the stick, a turn, going 3 m off or losing control
    // joins them with a short blink (0.16 s black, the world moved to the head halfway).
    bool detached = false;
    bool emu_reloading = false;    // the held weapon reloads (EmuOut)
    bool emu_weapon_empty = false; // no round left (EmuOut)
    std::chrono::steady_clock::time_point blink_t{};
    bool blink_pending = false;
    float follow_block_yaw = 0, follow_dir_local = 0, prev_eye[2] = {0, 0};
    std::chrono::steady_clock::time_point follow_until{}, stick_quiet{};
    bool snap_request = false;      // right stick click / F5 / options panel: save a snapshot after the emulated frames
    bool scope_dump = false;        // (development) with the snapshot, the telescopic sight's picture too
    std::string snap_name;
    auto snap_until = std::chrono::steady_clock::now();
    TextPanel snap_panel;
    std::string snap_text;
    Mat4 snap_pose = identity();
    bool show_hint = false;
    if (!scene::init(dev, ctx)) { fail("scene shader compile"); return 1; }
    // True 3D: track vertices, capture primitives, widen the game's field of view, drive its view.
    g_pgxp = g_capture = true;
    if (!g_gte_h_override) g_gte_h_override = 115;  // ~116 deg horizontal, ~100 deg vertical (368 x 240, y x 0.91)
    // The wider view takes in several times more of the level: the game's frames got heavier and its rate fell from 25
    // to 15-22 where much is in sight (the headset never missed a picture: the game's steps did). While playing the
    // emulated CPU runs twice as fast (one cycle per instruction): a steady 25 in the same places, the emulator still
    // ~2x faster than real time. PSXVR_CPU_CYCLES=2 for the PS1's own speed.
    // (set each emulated frame by the emulation thread: only while playing)
    XrReferenceSpaceCreateInfo vsi = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    vsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    vsi.poseInReferenceSpace.orientation.w = 1;
    XrSpace view_space;
    XRCHECK(xrCreateReferenceSpace(sess, &vsi, &view_space));
    u64 last_cap = 0, last_cap_emu = 0, last_render = 0, last_render_emu = 0;
    float head_yaw = 0, head_pitch = 0;
    // LOCAL yaw of the game's world: LOCAL heading = game heading + world_yaw. Turning round for real turns the view
    // (the game draws what the head faces); the snap turn moves world_yaw.
    float world_yaw = 0;
    bool world_init = false;
    float screen_yaw = 0;              // the virtual screen / menus face this LOCAL yaw (set by recentring)
    float pos_ref[3] = {0, 0, 0};      // LOCAL position of the game's eye (set by recentring)
    Mat4 head_mat = identity();
    bool is3d = false, prev_recenter = false;
    vrhands::HandState hands[2];
    float frame_pitch = 0, frame_abs_yaw = 0;
    bool cine_on = false;           // a cut-scene in 3D: the game's camera, placed in front of where the player looked
    float cine_yaw = 0;             // LOCAL yaw the scene's camera faces (the head's when the scene began)
    size_t screen_prims = 0;        // primitives of the last captured picture (a movie has only one or two)
    bool screen_movie = false;      // the last captured picture is a movie playing (game::movie_frame)
    bool picture_feedback = false;  // the frame shown blends the previous picture over itself (the game's blur)
    int disp_w = 320, disp_h = 240;
    CapFrame aim_frame;          // stamp (eye, heading, pitch) of the frame the world is drawn from
    float aim_world[3] = {0, 0, 0};
    bool aim_world_ok = false;
    bool frame_abs_valid = false;
    ID3D11ShaderResourceView *hud_srv = nullptr;
    if (!create_actions(inst, sess)) logf("VR: action setup failed, controller input disabled");
    bool have_audio = frontend_audio_init();
    std::thread emu_thread(emu_thread_main);
    float aim_dist = 4;                // metres to what the ray hits (drawn ray length)
    float aim_yaw = 0, aim_pitch = 0;  // the weapon hand's direction in the game world
    bool aim_on = false;
    bool aim_pt_on = false;            // the ray hit the world: that point in the game world (world units)
    float aim_pt[3] = {0, 0, 0};
    bool aim_org_on = false;           // the muzzle in the game world (world units)
    float aim_org[3] = {0, 0, 0};
    bool head_game_on = false;         // the head in the game world (world units)
    bool head_game_rel = false;        // (from the mounted gun's pivot in the drawn frame)
    float head_game[3] = {0, 0, 0};
    Hyst trig_h, turn_l, turn_r;
    bool prev_btn[B_COUNT] = {};

    // ---- main loop
    using clk = std::chrono::steady_clock;
    auto t0 = clk::now();
    auto prev_loop = clk::now();
    u64 emu_frames = 0;
    bool running = false, quit = false;
    while (!quit && !M.quit) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        if (g_mirror_closed) break;  // the desktop window was closed: end the game
        XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(inst, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto *sc = (XrEventDataSessionStateChanged *)&ev;
                logf("VR: session state %d", (int)sc->state);
                if (sc->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    xrBeginSession(sess, &bi);
                    running = true;
                    emu_frames = 0;
                } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(sess);
                    running = false;
                    std::lock_guard<std::mutex> lk(emu.m);
                    emu.in.running = false;  // the game pauses while the headset is off
                } else if (sc->state == XR_SESSION_STATE_EXITING || sc->state == XR_SESSION_STATE_LOSS_PENDING) {
                    quit = true;
                }
            } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                quit = true;
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (!running) {
            Sleep(10);
            continue;
        }

        XrFrameState fs = {XR_TYPE_FRAME_STATE};
        if (XR_FAILED(xrWaitFrame(sess, nullptr, &fs))) break;
        xrBeginFrame(sess, nullptr);
        float dt = std::min(0.1f, std::chrono::duration<float>(clk::now() - prev_loop).count());
        prev_loop = clk::now();
        {
            // timing log (psxvr.log every 5 s): headset frame interval, slow frames, emulated frames, captured frames
            static int n = 0, slow = 0;
            static float sum = 0, worst = 0;
            static auto since = clk::now();
            static u64 emu0 = 0, cap0 = 0;
            n++, sum += dt, worst = std::max(worst, dt);
            if (dt > 0.016f) slow++;
            float span = std::chrono::duration<float>(clk::now() - since).count();
            if (span >= 5) {
                logf("timing: headset %.1f fps (worst %.1f ms, %d frames over 16 ms), game %.1f fps, 3D frames %.1f/s",
                     n / span, worst * 1000, slow, (emu_frames - emu0) / span, (last_cap - cap0) / span);
                n = slow = 0, sum = worst = 0, since = clk::now(), emu0 = emu_frames, cap0 = last_cap;
            }
        }

        // Head pose in LOCAL space
        {
            XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xrLocateSpace(view_space, space, fs.predictedDisplayTime, &loc)) &&
                (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
                const XrQuaternionf &q = loc.pose.orientation;
                // forward = R * (0,0,-1)
                float fx = -2 * (q.x * q.z + q.y * q.w), fy = -2 * (q.y * q.z - q.x * q.w);
                float fz = -(1 - 2 * (q.x * q.x + q.y * q.y));
                head_yaw = atan2f(fx, -fz);
                head_pitch = asinf(std::max(-1.0f, std::min(1.0f, fy)));
                head_mat = pose_matrix(loc.pose);
            }
        }
        poll_actions(sess);
        bool pressed[B_COUNT];
        for (int i = 0; i < B_COUNT; i++) pressed[i] = btn_state[i] && !prev_btn[i], prev_btn[i] = btn_state[i];
        // Left stick click: a short click is the game's pause (Start), held 0.6 s it opens / closes the VR options
        // anywhere. (The controllers' own menu buttons are not always passed on: the PS VR2's Options belongs to
        // SteamVR.)
        bool vr_options_toggle = false;
        {
            static clk::time_point down{}, pause_until{};
            static bool was = false, held_long = false;
            bool on = btn_state[B_RUN];
            auto now = clk::now();
            if (on && !was) down = now, held_long = false;
            if (on && !held_long && now - down >= std::chrono::milliseconds(600)) held_long = true, vr_options_toggle = true;
            if (!on && was && !held_long) pause_until = now + std::chrono::milliseconds(150);
            was = on;
            if (now < pause_until) btn_state[B_MENU] = true;
        }
        locate_hands(sess, space, fs.predictedDisplayTime, hands);
        {
            static bool f5_was = false;
            bool f5 = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
#ifdef PSXVR_DEV
            if (f5 && !f5_was) snap_request = true;  // (states for analysis: development build only)
#endif
            f5_was = f5;
        }
        // (the hand holding the weapon; the Big Joe 5 in the other one, by its fore grip - 30/11, asked: the left for the
        // right-handed - the weapon hand free for its windlass, the darts and the trigger)
        // (a grenade / bottle taken from the belt: in the hand that took it, either - 5 Dec; given back to the weapon hand
        // once something else is held, the change asked for having had its time)
        if (g_grenade_hand >= 0 && !game::weapon_is_grenade(held_weapon) &&
            clk::now() - g_belt_t > std::chrono::milliseconds(2500))
            g_grenade_hand = -1;
        // (6 Dec, asked: reloaded by the game - "Reload: AUTOMATIC" - the Big Joe 5 is a two-hand gun as the others:
        // in the weapon hand by its pistol grip, the other hand takes its fore grip; one hand alone sinks it, unless
        // the option "two hands" is off)
        const bool xb_auto = held_weapon == game::WPN_CROSSBOW && !opt.manual_reload;
        const int ph = held_weapon == game::WPN_CROSSBOW && !xb_auto                         ? 1 - opt.weapon_hand
                       : game::weapon_is_grenade(held_weapon) && g_grenade_hand >= 0 ? g_grenade_hand
                                                                                       : opt.weapon_hand;
        // the weapon in the hand (the game's own picture of it is hidden)
        vrhands::set_pistol_model((const vrhands::PistolModel *)game::weapon_model(held_weapon));
        vrhands::set_hold_at_origin(xb_auto);
        // A pistol's reload (a magazine in its grip: the held model's mag): the other hand brings a new magazine under the
        // grip and pushes it in, the empty one dropping out, over ~1 s (the game's reload of the pistols: 58 frames);
        // the pistol only tilts a little towards that hand. The other weapons: turned in the hand as before.
        static clk::time_point mag_t0{};
        static bool mag_was = false, mag_dropped = true;
        const vrhands::PistolModel *held_pm = vrhands::held_model();
        bool mag_model = held_weapon != 0 && held_pm && held_pm->mag && !emu_mounted;
        if (mag_model && emu_reloading && !mag_was) mag_t0 = clk::now(), mag_dropped = false;
        mag_was = emu_reloading;
        float mag_t = mag_t0 == clk::time_point{} ? 2.0f : std::chrono::duration<float>(clk::now() - mag_t0).count() / 0.97f;
        // (the pistols are reloaded by hand now: the animation only with PSXVR_AUTO_MAG=1, the game reloading by itself)
        // (30/11: or the VR option "Reload: AUTOMATIC" - the game reloads; a pistol shown with its magazine brought in, a
        // long gun's magazine and handle shown in place, the long guns turned in the hand while the game reloads)
        static const bool auto_env = getenv("PSXVR_AUTO_MAG") != nullptr;
        const bool auto_mag = auto_env || !opt.manual_reload;
        manual_reload_vr = mag_model && !auto_mag;
        const bool mag_outside_model = mag_model && held_pm->mag_outside;
        bool mag_anim = mag_model && auto_mag && mag_t < 1.0f && !mag_outside_model;
        for (int h = 0; h < 2; h++) {
            hands[h].pistol = h == ph && held_weapon != 0;
            hands[h].kick = 0;  // no visual recoil (it moved the aim right after a shot)
            {
                float q = 0;
                if (h == ph && mag_anim) {
                    auto sm = [](float x) { x = std::max(0.0f, std::min(1.0f, x)); return x * x * (3 - 2 * x); };
                    q = mag_t < 0.75f ? sm(mag_t / 0.15f) : 1.0f - sm((mag_t - 0.75f) / 0.2f);
                    q *= ph == 1 ? 1.0f : -1.0f;
                }
                hands[h].mag_reload = q;
            }
            // reloading: the weapon turned in the hand (eased in / out in ~0.15 s), as long as the game reloads
            static float rl[2] = {0, 0};
            float want = (h == ph && held_weapon != 0 && emu_reloading && !emu_mounted && !(mag_model && (manual_reload_vr || !mag_outside_model)) &&
                           held_weapon != game::WPN_CROSSBOW && !(held_weapon == game::WPN_PANZERFAUST && opt.manual_reload))
                               ? 1.0f : 0.0f;  // (the crossbow: its windlass shown turning; the Panzerfaust by hand: changed at the back)
            rl[h] += (want - rl[h]) * std::min(1.0f, dt * 12.0f);
            hands[h].reload = rl[h];
            hands[h].ray_dot = false;
            hands[h].ray_len = 4;
        }
        bool in_3d_now = emu_frames - last_render_emu < 25 && is3d && emu_frames - last_cap_emu < 20;
        vrhands::MagReload mag_pose;
        bool mag_pose_on = mag_anim && hands[ph].valid && hands[1 - ph].valid &&
                           vrhands::mag_reload_pose(hands[ph], hands[1 - ph], mag_t, mag_pose);

        // ---- VR options panel (X in a menu screen): the stick picks, A changes, B / X closes
        {
            static int stick_dir = 0, stick_xdir = 0;
            float sy = fabsf(stick_move[1]) > fabsf(stick_turn[1]) ? stick_move[1] : stick_turn[1];
            int dir = sy > 0.6f ? 1 : sy < -0.6f ? -1 : (fabsf(sy) < 0.3f ? 0 : stick_dir);
            int step = dir != stick_dir ? dir : 0;
            stick_dir = dir;
            float sx = fabsf(stick_move[0]) > fabsf(stick_turn[0]) ? stick_move[0] : stick_turn[0];
            int xdir = sx > 0.6f ? 1 : sx < -0.6f ? -1 : (fabsf(sx) < 0.3f ? 0 : stick_xdir);
            int xstep = xdir != stick_xdir ? xdir : 0;
            stick_xdir = xdir;
            auto ahead = [&](float dist, float down) {
                float hx = head_mat.m[0][3], hy = head_mat.m[1][3], hz = head_mat.m[2][3];
                return mul(mat_translate(hx + sinf(head_yaw) * dist, hy - down, hz - cosf(head_yaw) * dist), mat_rot_y(-head_yaw));
            };
            static bool prev_menu_screen = false;
            bool menu_screen = !in_3d_now;
            prev_menu_screen = menu_screen;
            // the hint only for a few seconds after the player opens the game's menu (Y), not on every screen
            show_hint = false;  // no "X: VR options" reminder (the player knows the key)
            (void)hint_until;
            if (!vr_menu_open && ((menu_screen && pressed[B_X]) || vr_options_toggle)) {
                vr_menu_open = true;
                grid_open = false;
                menu_over_3d = in_3d_now;
                menu_sel = 0;
                load_list = list_saves();
                menu_pose = ahead(1.0f, 0.12f);
            } else if (vr_menu_open && grid_open) {
                // the grid of saves (as in RE Survivor VR 1.2): the stick moves the frame (a row down / up, a column
                // right / left; across pages at the ends), A loads that save, B / X go back to the options
                int n = (int)load_list.size();
                if (pressed[B_X] || pressed[B_B]) grid_open = false;
                else if (vr_options_toggle) vr_menu_open = grid_open = false, menu_swallow = 12;
                else if (n > 0) {
                    if (step) grid_sel -= step * SaveGrid::COLS;  // (step +1 = stick up)
                    if (xstep) grid_sel += xstep;
                    grid_sel = std::max(0, std::min(n - 1, grid_sel));
                    if (pressed[B_A]) {
                        load_request = "states/" + load_list[grid_sel];
                        vr_menu_open = false, grid_open = false, menu_swallow = 12;
                    }
                }
            } else if (vr_menu_open) {
                if (pressed[B_X] || pressed[B_B] || vr_options_toggle) vr_menu_open = false, menu_swallow = 12;
                // line 7 opens the saves to load; the last (save a state for analysis) only in a development build
#ifdef PSXVR_DEV
                const int N = 11;
#else
                const int N = 10;
#endif
                if (step) menu_sel = (menu_sel - step + N) % N;  // stick up = previous line
                int change = pressed[B_A] ? 1 : xstep;
                if (change) {
                    if (menu_sel == 0) opt.weapon_hand ^= 1;
                    if (menu_sel == 1) opt.laser = !opt.laser;
                    if (menu_sel == 2) opt.turn = pressed[B_A] ? (opt.turn + 1) % 4 : std::max(0, std::min(3, opt.turn + change));
                    if (menu_sel == 3) opt.hud = !opt.hud;
                    if (menu_sel == 4) opt.hud_dist = pressed[B_A] ? (opt.hud_dist + 1) % 4 : std::max(0, std::min(3, opt.hud_dist + change));
                    if (menu_sel == 5) opt.bright = pressed[B_A] ? (opt.bright + 1) % 5 : std::max(0, std::min(4, opt.bright + change));
                    if (menu_sel == 6) opt.two_hands = !opt.two_hands;
                    if (menu_sel == 7) opt.manual_reload = !opt.manual_reload;
                    if (menu_sel == 8) opt.grip_loss = !opt.grip_loss;
                    if (menu_sel == 9 && pressed[B_A]) {  // the saves, with their pictures (the newest first)
                        load_list = list_saves();
                        save_grid.forget_thumbs();
                        grid_open = true, grid_sel = 0;
                    }
                    if (menu_sel == 10 && pressed[B_A]) snap_request = true;
                    opt.save();
                    scene::set_brightness(opt.bright_exp());
                }
            }
            if (vr_menu_open) {
                static const char *turn_names[4] = {"<  NONE  >", "<  SNAP 30\xB0  >", "<  SNAP 45\xB0  >", "<  SMOOTH  >"};
                static const char *dist_names[4] = {"<  NEAR  >", "<  NORMAL  >", "<  FAR  >", "<  LEFT PALM  >"};
                static const char *bright_names[5] = {"<  ORIGINAL  >", "<  +1  >", "<  +2  >", "<  +3  >", "<  +4  >"};
                std::vector<std::string> lines = {
                    "#VR OPTIONS",
                    std::string(menu_sel == 0 ? ">" : "") + "Weapon hand\t" + (opt.weapon_hand ? "RIGHT" : "LEFT"),
                    std::string(menu_sel == 1 ? ">" : "") + "Aiming laser\t" + (opt.laser ? "ON" : "OFF"),
                    std::string(menu_sel == 2 ? ">" : "") + "Right stick turning\t" + turn_names[opt.turn],
                    std::string(menu_sel == 3 ? ">" : "") + "Game HUD\t" + (opt.hud ? "ON" : "OFF"),
                    std::string(menu_sel == 4 ? ">" : "") + "HUD position\t" + dist_names[opt.hud_dist],
                    std::string(menu_sel == 5 ? ">" : "") + "Brightness\t" + bright_names[opt.bright],
                    std::string(menu_sel == 6 ? ">" : "") + "Long guns\t" + (opt.two_hands ? "<  2 HANDS  >" : "<  1 OR 2 HANDS  >"),
                    std::string(menu_sel == 7 ? ">" : "") + "Reload\t" + (opt.manual_reload ? "<  MANUAL  >" : "<  AUTOMATIC  >"),
                    std::string(menu_sel == 8 ? ">" : "") + "Hits loosen grip\t" + (opt.grip_loss ? "ON" : "OFF"),
                    std::string(menu_sel == 9 ? ">" : "") + "Load save\t" +
                        (load_list.empty() ? std::string("NONE") : std::to_string(load_list.size()) + "  >"),
                    std::string(menu_sel == 10 ? ">" : "") + "Save debug state\t" + (snap_name.empty() ? "A" : snap_name),
                };
#ifndef PSXVR_DEV
                lines.pop_back();
#endif
                lines.push_back("Stick: select / adjust     A: change / open     B / X: close");
                lines.push_back("Right stick click: save");
                menu_panel.render(lines, 1024, 640);
                if (grid_open) save_grid.render(load_list, grid_sel);
            } else if (show_hint) {
                hint_panel.render({"X: VR options"}, 512, 96);
            }
        }

        // ---- orientation of the game world in LOCAL, snap turn, recentre
        float body = emu.out.player_heading;  // (read without the lock: only for the first alignment)
        if (!world_init) {
            world_yaw = head_yaw - body;  // start looking where the player faces
            screen_yaw = head_yaw;
            for (int c = 0; c < 3; c++) pos_ref[c] = head_mat.m[c][3];
            world_init = true;
        }
        // right stick click: a short press saves a snapshot, held 0.6 s it recentres (virtual screen, eye position)
        {
            static float rc_held = 0;
            static bool rc_done = false;
            if (recenter_state) {
                rc_held += dt;
                if (!rc_done && rc_held >= 0.6f) {
                    screen_yaw = head_yaw;
                    for (int c = 0; c < 3; c++) pos_ref[c] = head_mat.m[c][3];
                    rc_done = true;
                    haptic_pulse(sess, 1, 0.3f, 0.05f);
                }
            } else {
                if (prev_recenter && !rc_done) snap_request = true;  // a short click: save (load it from the VR options)
                rc_held = 0, rc_done = false;
            }
        }
        prev_recenter = recenter_state;
        if (in_3d_now && !vr_menu_open) {
            float tx = stick_turn[0];
            if (opt.turn == 1 || opt.turn == 2) {
                float step = opt.turn == 1 ? 0.5235988f : 0.7853982f;
                static bool was_r = false, was_l = false;
                bool r = turn_r.step(tx, 0.6f, 0.3f), l = turn_l.step(-tx, 0.6f, 0.3f);
                // turning right: the world turns left round the player (its LOCAL yaw decreases)
                if (r && !was_r) world_yaw -= step;
                if (l && !was_l) world_yaw += step;
                was_r = r, was_l = l;
            } else if (opt.turn == 3 && fabsf(tx) > 0.2f) {
                world_yaw -= (fabsf(tx) - 0.2f) / 0.8f * (tx > 0 ? 1.0f : -1.0f) * 2.0f * dt;  // up to ~115 deg/s
            }
            world_yaw = wrap_pi(world_yaw);
        }
        // The game draws what the head faces: game heading = LOCAL yaw - world_yaw, the head's pitch, level horizon
        float view_game_yaw = wrap_pi(head_yaw - world_yaw);
        float view_lead_yaw = 0, view_lead_pitch = 0;
        if (view_game_yaw < 0) view_game_yaw += 6.2831853f;
        // The game draws 25 frames a second from where the head looks when a frame starts; turning, the edge of what
        // it drew trailed the gaze in steps. It is asked to draw where the head will look ~70 ms later (head turn rate,
        // smoothed); each frame is still placed exactly with the view it was drawn with.
        static float prev_hy = 0, prev_hp = 0, rate_y = 0, rate_p = 0;
        static bool have_prev = false;
        if (have_prev && dt > 0.0005f) {
            float ry = wrap_pi(head_yaw - prev_hy) / dt, rp = (head_pitch - prev_hp) / dt;
            float k = std::min(1.0f, dt * 12.0f);
            rate_y += (ry - rate_y) * k;
            rate_p += (rp - rate_p) * k;
        }
        prev_hy = head_yaw, prev_hp = head_pitch, have_prev = true;
        const float LEAD = 0.0f;  // no prediction: the game draws where the head looks (hysteresis in game.cpp)
        float lead_y = std::max(-0.35f, std::min(0.35f, rate_y * LEAD)), lead_p = std::max(-0.3f, std::min(0.3f, rate_p * LEAD));
        // (handed to the emulation thread below)
        view_lead_yaw = wrap_pi(view_game_yaw + lead_y);
        if (view_lead_yaw < 0) view_lead_yaw += 6.2831853f;
        view_lead_pitch = std::max(-1.4f, std::min(1.4f, head_pitch + lead_p));
        // the camera up at the eye: the game draws where its lens looks, not the head (28/11: the viewfinder followed
        // the head) - its picture is the camera's screen
        if (g_cam_raised) {
            float fx = -g_cam_lens.m[0][2], fy = -g_cam_lens.m[1][2], fz = -g_cam_lens.m[2][2];
            float fl = sqrtf(fx * fx + fy * fy + fz * fz);
            if (fl > 1e-4f) {
                fx /= fl, fy /= fl, fz /= fl;
                view_lead_yaw = wrap_pi(atan2f(fx, -fz) - world_yaw);
                if (view_lead_yaw < 0) view_lead_yaw += 6.2831853f;
                view_lead_pitch = std::max(-1.4f, std::min(1.4f, asinf(std::max(-1.0f, std::min(1.0f, fy)))));
            }
        }

        // ---- the weapon hand: where it points (LOCAL -> the game world's yaw / pitch, for the shots)
        Mat4 scene_to_local = identity();
        {
            float cam_local_yaw = cine_on ? cine_yaw : frame_abs_valid ? frame_abs_yaw + world_yaw : head_yaw;
            scene_to_local = mul(mat_translate(pos_ref[0], pos_ref[1], pos_ref[2]),
                                 mul(mat_rot_y(-cam_local_yaw), mat_rot_x(frame_pitch)));
        }
        // ---- spent cases (a shot, or the Winchester's pump) and the pistol's empty magazine dropping out
        std::vector<vrhands::Box3> frame_boxes;
        {
            static unsigned bullets_seen = 0, pumps_seen_c = 0;
            static bool seen_init = false;
            if (!seen_init) bullets_seen = eo_bullets, pumps_seen_c = g_pump_seq_vr, seen_init = true;
            int new_cases = 0;
            if (eo_bullets != bullets_seen) {
                unsigned d = eo_bullets - bullets_seen;
                bullets_seen = eo_bullets;
                if (held_pm && !held_pm->eject_on_pump) new_cases = (int)std::min(3u, d);
            }
            if (g_pump_seq_vr != pumps_seen_c) {
                pumps_seen_c = g_pump_seq_vr;
                if (held_pm && held_pm->eject_on_pump) new_cases = 1;
            }
            bool can = held_pm && held_pm->case_len > 0 && hands[ph].valid && in_3d_now && !emu_mounted;
            // (from the gun as drawn: last frame's - turned by the two hands' hold and the sinking of a long gun after
            // this point; 26/11 the Sten's cases came out above its port, the gun held by its magazine)
            for (int k = 0; k < new_cases && can; k++)
                spawn_case(held_pm, sten_shown_ok ? sten_shown : vrhands::gun_frame(hands[ph]));
            if (mag_pose_on && !mag_dropped && mag_t >= 0.04f) {
                mag_dropped = true;
                Debris d = {};
                d.rot = mag_pose.old_mag;
                for (int r = 0; r < 3; r++) d.p[r] = d.rot.m[r][3], d.rot.m[r][3] = 0, d.v[r] = -d.rot.m[r][1] * 0.7f;
                d.ax[0] = d.rot.m[0][0], d.ax[1] = d.rot.m[1][0], d.ax[2] = d.rot.m[2][0];
                d.w = 3.0f, d.life = 6.0f;
                d.sx = mag_pose.size[0], d.sy = mag_pose.size[1], d.sz = mag_pose.size[2];
                d.rgb = 0x2a2b2e, d.rgb2 = 0, d.round = false;
                if (held_pm) d.mag_straight = held_pm->mag_straight, d.mag_curve = held_pm->mag_curve;
                debris_add(d);
            }
            // the game's floor under the eye (the player's feet), else 1.6 m under the head
            float floor_y = head_mat.m[1][3] - 1.6f;
            if (eo_feet_ok && aim_frame.game_cam_valid)
                floor_y = scene_to_local.m[1][3] - (eo_feet_y - aim_frame.game_cam[1]) / scene::UNITS_PER_METER;
            if (!in_3d_now || cine_on) g_debris.clear();
            debris_step(std::min(dt, 0.05f), floor_y);
            debris_boxes(frame_boxes);
            if (mag_pose_on && mag_pose.mag_shown && held_pm && held_pm->mag_curve != 0)
                curved_mag_boxes(frame_boxes, mag_pose.mag, mag_pose.size, held_pm->mag_straight, held_pm->mag_curve);
            else if (mag_pose_on && mag_pose.mag_shown) {
                frame_boxes.push_back({mag_pose.mag, mag_pose.size[0], mag_pose.size[1], mag_pose.size[2], 0x2a2b2e, 0, 1});
                // its base plate, a little wider
                frame_boxes.push_back({mul(mag_pose.mag, mat_translate(0, -mag_pose.size[1] * 0.5f + 0.002f, 0)),
                                       mag_pose.size[0] * 1.25f, 0.004f, mag_pose.size[2] * 1.12f, 0x1c1d1f, 0, 1});
            }
        }
        // virtual screen for menus / movies: 2.4 m x 1.8 m (4:3), 2.2 m ahead of the recentred forward
        Mat4 screen_rigid = mul(mat_translate(pos_ref[0], pos_ref[1], pos_ref[2]),
                                mul(mat_rot_y(-screen_yaw), mat_translate(0, 0, -2.2f)));
        const float SCR_W = 1.2f, SCR_H = 0.9f;
        Mat4 screen_model = mul(screen_rigid, mat_scale(SCR_W, SCR_H, 1));
        // The rifle is held with two hands. One hand alone (at the wrist of the stock) cannot keep it up: its barrel
        // sinks towards the ground (~50 degrees down within ~0.6 s). The other hand closing (grip) on the front of the
        // rifle as it is shown (anywhere 15-75 cm ahead of the stock's hand, within 12 cm of the barrel's line) takes
        // it: the barrel then runs from the hand at the stock to that hand (aimed as a real rifle), the roll from the
        // hand at the stock; let go (grip open, or hands too far apart) and it sinks.
        // Hit by a burst (5 Dec, asked): the hand holding a long gun's fore-end loses its hold - three hits within a
        // second, or 25 of the health lost in a second (a single shot does not); a jolt in both hands. It takes the
        // gun again once it has opened.
        {
            static int prev_h = -1;
            static std::vector<std::pair<clk::time_point, int>> hits;
            auto now = clk::now();
            if (eo_health >= 0 && prev_h >= 0 && eo_health < prev_h && prev_h - eo_health < 100) {
                hits.push_back({now, prev_h - eo_health});
                haptic_pulse(sess, 0, 0.25f, 0.03f), haptic_pulse(sess, 1, 0.25f, 0.03f);
            }
            prev_h = eo_health;
            while (!hits.empty() && now - hits.front().first > std::chrono::seconds(1)) hits.erase(hits.begin());
            int lost = 0;
            for (auto &h : hits) lost += h.second;
            if (!grip_slip && opt.grip_loss && (hits.size() >= 3 || lost >= 25)) {  // (the VR option "Hits loosen grip")
                grip_slip = true, hits.clear();
                haptic_pulse(sess, 1 - opt.weapon_hand, 0.9f, 0.12f), haptic_pulse(sess, opt.weapon_hand, 0.6f, 0.08f);
                logf("hit by a burst: the fore-end slips out of the hand");
            }
        }
        static bool rifle_two = false;
        static Mat4 xb_shown = mat_identity();  // the Big Joe 5 held by its pistol grip (automatic reload): as drawn last frame
        static float rifle_hands_d = 0;  // distance between the two hands while the long gun is held with both
        static float rifle_shown[3] = {0, 0, -1};  // the barrel's direction as drawn last frame (with its sinking)
        {
            static float droop = 0;
            bool &two = rifle_two;
            const int oh = 1 - ph;
            if (grip_slip && (!hands[oh].valid || hands[oh].squeeze < 0.3f)) grip_slip = false;  // (opened: it may take it again)
            // where the other hand holds each long gun (metres ahead of the hand at the grip, along the barrel): the
            // Garand's fore-end, the MP 40's magazine housing (shown in the headset: 0.30 m), the Winchester's slide
            float zone0 = 0.15f, zone1 = 0.75f;
            if (held_weapon == game::WPN_MP40) zone0 = 0.12f, zone1 = 0.55f;
            if (held_weapon == game::WPN_THOMPSON) zone0 = 0.07f, zone1 = 0.48f;  // its magazine and fore-grip
            if (game::weapon_on_shoulder(held_weapon)) zone0 = 0.10f, zone1 = 0.80f;   // the tube in front of the grip
            if (held_weapon == game::WPN_STEN) zone0 = 0.06f, zone1 = 0.35f;        // its magazine housing and sleeve
            if (held_weapon == game::WPN_STG44) zone0 = 0.17f, zone1 = 0.50f;       // the handguard (30/11: 5 cm back, asked twice)
            if (held_weapon == game::WPN_PANZERFAUST) zone0 = 0.05f, zone1 = 0.55f; // the tube behind the warhead
            if (held_weapon == game::WPN_BAR) zone0 = 0.24f, zone1 = 0.75f;         // the fore-end (its magazine before it: taken out by hand, 5 Dec)
            bool rifle = (held_weapon == game::WPN_GARAND || held_weapon == game::WPN_MP40 || held_weapon == game::WPN_WINCHESTER ||
                          held_weapon == game::WPN_THOMPSON || held_weapon == game::WPN_BAR || held_weapon == game::WPN_BAZOOKA ||
                          held_weapon == game::WPN_SPRINGFIELD || held_weapon == game::WPN_STEN || held_weapon == game::WPN_STG44 ||
                          held_weapon == game::WPN_PANZERFAUST || xb_auto) &&  // (the Big Joe 5 by hand: held fixed by its fore grip, 30/11)
                         !emu_mounted && hands[ph].valid && in_3d_now;
            if (!rifle) {
                droop = 0, two = false;
            } else {
                Mat4 &A = hands[ph].aim;
                float G[3] = {hands[ph].grip.m[0][3], hands[ph].grip.m[1][3], hands[ph].grip.m[2][3]};
                float f[3] = {-A.m[0][2], -A.m[1][2], -A.m[2][2]}, u[3] = {A.m[0][1], A.m[1][1], A.m[2][1]};
                // The Sten is held by its magazine, out to the left of the gun (not on the barrel's line): taken with the
                // other hand's grip within 8 cm of the magazine's hold point; the gun then turned (the least turn from
                // where the weapon hand points it) so that the hold point lies towards that hand. Not while the free
                // hand reloads (the magazine out, the cocking handle back, a magazine or the handle in that hand).
                const vrhands::PistolModel *hpm = vrhands::held_model();
                bool by_mag = hpm && hpm->mag_outside && hpm->mag_hold > 0;
                if (by_mag && hands[oh].valid) {
                    // (3 Dec: with mag_hold_lo the zone runs down the magazine; the gun then held where it was taken)
                    static float hold_s = 0;
                    const float s_hi = hpm->mag_hold, s_lo = hpm->mag_hold_lo >= 0 ? std::min(hpm->mag_hold_lo, s_hi) : s_hi;
                    if (!two) hold_s = s_hi;
                    float Pm[3], Pm_lo[3];
                    for (int r = 0; r < 3; r++)
                        Pm[r] = hpm->mag_base[r] + hpm->mag_axis[r] * hold_s + hpm->hold_off[r],
                        Pm_lo[r] = hpm->mag_base[r] + hpm->mag_axis[r] * s_lo + hpm->hold_off[r];
                    Mat4 F = vrhands::model_frame(hands[ph]);
                    float O[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
                    float Pw[3], v0[3], v1[3], l0 = 0, l1 = 0;
                    for (int r = 0; r < 3; r++) {
                        Pw[r] = F.m[r][0] * Pm[0] + F.m[r][1] * Pm[1] + F.m[r][2] * Pm[2] + F.m[r][3];
                        v0[r] = Pw[r] - G[r], v1[r] = O[r] - G[r];
                        l0 += v0[r] * v0[r], l1 += v1[r] * v1[r];
                    }
                    l0 = sqrtf(l0), l1 = sqrtf(l1);
                    // the hold point where the gun is drawn (last frame: sunk when held with one hand - 26/11: looked
                    // for where the hand alone points it, the magazine seen elsewhere could not be taken)
                    float Ps[3], Ps_hi[3], Ps_lo[3], ts = 1;
                    const Mat4 &SF = sten_shown_ok ? sten_shown : F;
                    float Ph[3];
                    for (int r = 0; r < 3; r++) Ph[r] = hpm->mag_base[r] + hpm->mag_axis[r] * s_hi + hpm->hold_off[r];
                    for (int r = 0; r < 3; r++) {
                        Ps[r] = SF.m[r][0] * Pm[0] + SF.m[r][1] * Pm[1] + SF.m[r][2] * Pm[2] + SF.m[r][3];
                        Ps_hi[r] = SF.m[r][0] * Ph[0] + SF.m[r][1] * Ph[1] + SF.m[r][2] * Ph[2] + SF.m[r][3];
                        Ps_lo[r] = SF.m[r][0] * Pm_lo[0] + SF.m[r][1] * Pm_lo[1] + SF.m[r][2] * Pm_lo[2] + SF.m[r][3];
                    }
                    float dp = seg_dist(O, Ps_lo, Ps_hi, &ts);
                    (void)Ps;
                    bool may = !mag_out_vr && !bolt_back_vr && !reload_hand_busy_vr;
                    if (grip_slip) two = false;
                    if (!two && may && !grip_slip && hands[oh].squeeze > 0.4f && dp < 0.08f) two = true, hold_s = s_lo + (s_hi - s_lo) * ts;
                    else if (two && (!may || hands[oh].squeeze < 0.3f || fabsf(l1 - l0) > 0.15f)) two = false;
                    rifle_hands_d = l1;
                    if (two && l0 > 1e-3f && l1 > 1e-3f) {
                        for (int r = 0; r < 3; r++) v0[r] /= l0, v1[r] /= l1;
                        // the turn taking v0 to v1 (Rodrigues), applied to the barrel and the up
                        float ax[3] = {v0[1] * v1[2] - v0[2] * v1[1], v0[2] * v1[0] - v0[0] * v1[2], v0[0] * v1[1] - v0[1] * v1[0]};
                        float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = v0[0] * v1[0] + v0[1] * v1[1] + v0[2] * v1[2];
                        if (sn > 1e-5f) {
                            for (float &c : ax) c /= sn;
                            auto rot = [&](float v[3]) {
                                float kv[3] = {ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2], ax[0] * v[1] - ax[1] * v[0]};
                                float kd = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
                                for (int r = 0; r < 3; r++) v[r] = v[r] * cs + kv[r] * sn + ax[r] * kd * (1 - cs);
                            };
                            rot(f), rot(u);
                        }
                    }
                    // (reloading: the gun stays up in the one hand)
                    if (!may) two = true;
                } else if (xb_auto && hands[oh].valid && hpm) {
                    // the Big Joe 5 (6 Dec): its fore grip (fist_at, under the stock ahead of the pistol grip) taken where
                    // it is shown (within 12 cm); held, the gun turned by the least turn that lays the line from the
                    // pistol grip to the fore grip from hand to hand. Let go: the grip opened, or the hands 15 cm further
                    // apart or closer than the two grips.
                    float O[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
                    float v0[3], v1[3], ps[3], l0 = 0, l1 = 0, dp = 0;
                    for (int r = 0; r < 3; r++) {
                        v0[r] = A.m[r][0] * hpm->fist_at[0] + A.m[r][1] * hpm->fist_at[1] + A.m[r][2] * hpm->fist_at[2];
                        ps[r] = G[r] + xb_shown.m[r][0] * hpm->fist_at[0] + xb_shown.m[r][1] * hpm->fist_at[1] +
                                xb_shown.m[r][2] * hpm->fist_at[2];
                        v1[r] = O[r] - G[r];
                        l0 += v0[r] * v0[r], l1 += v1[r] * v1[r], dp += (O[r] - ps[r]) * (O[r] - ps[r]);
                    }
                    l0 = sqrtf(l0), l1 = sqrtf(l1), dp = sqrtf(dp);
                    rifle_hands_d = l1;
                    if (grip_slip) two = false;
                    else if (!two && hands[oh].squeeze > 0.4f && dp < 0.12f) two = true;
                    else if (two && (hands[oh].squeeze < 0.3f || fabsf(l1 - l0) > 0.15f)) two = false;
                    if (two && l0 > 1e-3f && l1 > 1e-3f) {
                        for (int r = 0; r < 3; r++) v0[r] /= l0, v1[r] /= l1;
                        float ax[3] = {v0[1] * v1[2] - v0[2] * v1[1], v0[2] * v1[0] - v0[0] * v1[2], v0[0] * v1[1] - v0[1] * v1[0]};
                        float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = v0[0] * v1[0] + v0[1] * v1[1] + v0[2] * v1[2];
                        if (sn > 1e-5f) {
                            for (float &c : ax) c /= sn;
                            auto rot = [&](float v[3]) {
                                float kv[3] = {ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2], ax[0] * v[1] - ax[1] * v[0]};
                                float kd = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
                                for (int r = 0; r < 3; r++) v[r] = v[r] * cs + kv[r] * sn + ax[r] * kd * (1 - cs);
                            };
                            rot(f), rot(u);
                        }
                    }
                } else if (hands[oh].valid) {
                    float O[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
                    // where the other hand is along the rifle as shown, and how far from its line
                    float t = 0, dg = 0, dl = 0;
                    for (int r = 0; r < 3; r++) t += (O[r] - G[r]) * rifle_shown[r], dg += (O[r] - G[r]) * (O[r] - G[r]);
                    dg = sqrtf(dg);
                    rifle_hands_d = dg;
                    dl = sqrtf(std::max(0.0f, dg * dg - t * t));
                    // (30/11, asked: the two-hand hold's zone among the wire cubes, PSXVR_GRAB_ZONES=1) yellow: a box
                    // along the gun as shown from zone0 to zone1 ahead of the grip hand, 12 cm round its line
                    static const bool zones_on = getenv("PSXVR_GRAB_ZONES") && atoi(getenv("PSXVR_GRAB_ZONES")) == 1;
                    if (zones_on) {
                        float zb[3] = {-rifle_shown[0], -rifle_shown[1], -rifle_shown[2]}, yu[3], d = 0, l = 0;
                        for (int r = 0; r < 3; r++) d += u[r] * zb[r];
                        for (int r = 0; r < 3; r++) yu[r] = u[r] - zb[r] * d, l += yu[r] * yu[r];
                        l = sqrtf(l);
                        if (l > 1e-3f) {
                            for (float &c : yu) c /= l;
                            Mat4 C = mat_identity();
                            for (int r = 0; r < 3; r++) {
                                C.m[r][0] = yu[(r + 1) % 3] * zb[(r + 2) % 3] - yu[(r + 2) % 3] * zb[(r + 1) % 3];
                                C.m[r][1] = yu[r], C.m[r][2] = zb[r];
                                C.m[r][3] = G[r] + rifle_shown[r] * (zone0 + zone1) * 0.5f;
                            }
                            const float T = 0.003f, h = 0.12f, hz = (zone1 - zone0) * 0.5f;
                            for (int i = -1; i <= 1; i += 2)
                                for (int j = -1; j <= 1; j += 2) {
                                    frame_boxes.push_back({mul(C, mat_translate(0, i * h, j * hz)), 2 * h + T, T, T, 0xe0c020});
                                    frame_boxes.push_back({mul(C, mat_translate(i * h, j * h, 0)), T, T, 2 * hz + T, 0xe0c020});
                                    frame_boxes.push_back({mul(C, mat_translate(i * h, 0, j * hz)), T, 2 * h + T, T, 0xe0c020});
                                }
                        }
                    }
                    // (not while the free hand reloads: the MP 40's cocking handle is in the zone - 27/11)
                    bool may = !mag_out_vr && !bolt_back_vr && !reload_hand_busy_vr;
                    // Distinct grips (27/11, the MP 40's overlapped): a hand by the cocking handle's knob (6 cm) or by
                    // the magazine's base (8 cm) takes that, not the gun - the same distances the reload takes them at
                    bool near_part = false;
                    if (manual_reload_vr && hpm) {
                        auto d3 = [&](const float a[3]) {
                            float e = 0;
                            for (int r = 0; r < 3; r++) e += (O[r] - a[r]) * (O[r] - a[r]);
                            return sqrtf(e);
                        };
                        if (hpm->bolt) {
                            Mat4 k = vrhands::bolt_frame(hands[ph], 0, 0);
                            float kn[3];
                            Mat4 MF = vrhands::model_frame(hands[ph]);
                            for (int r = 0; r < 3; r++)
                                kn[r] = k.m[r][3] + k.m[r][0] * 0.014f + MF.m[r][0] * hpm->bolt_grab_off[0] +
                                        MF.m[r][1] * hpm->bolt_grab_off[1] + MF.m[r][2] * hpm->bolt_grab_off[2];
                            near_part |= d3(kn) < 0.08f;
                        }
                        Mat4 w;
                        float wsz[3];
                        if (hpm->mag_outside && hpm->mag_hold <= 0 && vrhands::magwell_frame(hands[ph], w, wsz)) {
                            float mb[3] = {w.m[0][3], w.m[1][3], w.m[2][3]};
                            near_part |= d3(mb) < 0.08f;
                        }
                    }
                    if (!may || grip_slip) two = false;
                    else if (!two && !near_part && !grip_slip && hands[oh].squeeze > 0.4f && t > zone0 && t < zone1 && dl < 0.12f) two = true;
                    // let go below the zone's start (with a margin): at a fixed 0.15 m the Thompson held at its
                    // magazine (0.14 m, save 20261112_215633) was taken and let go on alternate frames - the gun
                    // jumped between the two hands' line and the right hand's own, seen double
                    else if (two && (hands[oh].squeeze < 0.3f || dg < std::max(0.04f, zone0 - 0.03f) || dg > 0.9f)) two = false;
                    if (two) {
                        // the barrel from hand to hand; the up turned with it by the least turn from where the weapon hand
                        // points (30/11: the up kept as it was lost the hand's roll with the hands crossed - the gun far
                        // off the controller's own line, its roll about that line went along the barrel)
                        float v0[3] = {f[0], f[1], f[2]}, v1[3];
                        for (int r = 0; r < 3; r++) v1[r] = (O[r] - G[r]) / dg;
                        float ax[3] = {v0[1] * v1[2] - v0[2] * v1[1], v0[2] * v1[0] - v0[0] * v1[2], v0[0] * v1[1] - v0[1] * v1[0]};
                        float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = v0[0] * v1[0] + v0[1] * v1[1] + v0[2] * v1[2];
                        if (sn > 1e-5f) {
                            for (float &c : ax) c /= sn;
                            float kv[3] = {ax[1] * u[2] - ax[2] * u[1], ax[2] * u[0] - ax[0] * u[2], ax[0] * u[1] - ax[1] * u[0]};
                            float kd = ax[0] * u[0] + ax[1] * u[1] + ax[2] * u[2];
                            for (int r = 0; r < 3; r++) u[r] = u[r] * cs + kv[r] * sn + ax[r] * kd * (1 - cs);
                        }
                        for (int r = 0; r < 3; r++) f[r] = v1[r];
                    }
                } else {
                    two = false;
                }
                // The bazooka rests on the shoulder, a pivot behind (as the fixed gun's, but behind the hands: the
                // muzzle goes the way the hand goes). Its shoulder rest (on the tube, 24 cm behind the grip) stays at a
                // point by the head on the weapon hand's side (10 cm out, 8 cm down, 5 cm back from the eye: the eye
                // beside the sights on the tube's left); the tube runs from there towards where the hand is (its
                // position, not where the controller points), kept upright (no roll). The weapon hand is put at its
                // grip; the other hand may hold the tube. (First the gun stayed at the hand, the tube only aimed from
                // the shoulder, and it rolled with the wrist.)
                if (game::weapon_on_shoulder(held_weapon)) {
                    const Mat4 &hm = head_mat;
                    float hr[3] = {hm.m[0][0], 0, hm.m[2][0]}, hl = sqrtf(hr[0] * hr[0] + hr[2] * hr[2]);  // the head's right
                    float hf[3] = {-hm.m[0][2], 0, -hm.m[2][2]}, hfl = sqrtf(hf[0] * hf[0] + hf[2] * hf[2]);
                    if (hl > 1e-3f && hfl > 1e-3f) {
                        hr[0] /= hl, hr[2] /= hl, hf[0] /= hfl, hf[2] /= hfl;
                        float side = ph == 1 ? 1.0f : -1.0f;
                        float S[3];
                        for (int r = 0; r < 3; r++) S[r] = hm.m[r][3] + hr[r] * side * 0.10f - hf[r] * 0.05f;
                        S[1] -= 0.08f;
                        // the tube over the hand: 8 cm above the fist
                        float T[3] = {G[0], G[1] + 0.08f, G[2]};
                        float fa[3] = {T[0] - S[0], T[1] - S[1], T[2] - S[2]};
                        float fl = sqrtf(fa[0] * fa[0] + fa[1] * fa[1] + fa[2] * fa[2]);
                        float rl = hands[ph].reload;  // (the pistols' turn about the fist is not used)
                        hands[ph].reload = 0;
                        float rt[3] = {-fa[2], 0, fa[0]}, rtl = sqrtf(rt[0] * rt[0] + rt[2] * rt[2]);  // level: upright
                        if (fl > 0.05f && rtl > 1e-3f) {
                            for (float &x : fa) x /= fl;
                            rt[0] /= rtl, rt[2] /= rtl;
                            float up[3] = {rt[1] * fa[2] - rt[2] * fa[1], rt[2] * fa[0] - rt[0] * fa[2], rt[0] * fa[1] - rt[1] * fa[0]};
                            for (int r = 0; r < 3; r++) f[r] = fa[r], u[r] = up[r];
                            // the gun's origin (the fist at the grip): the shoulder rest's point (0, 0.08, +0.24 in
                            // the model, Z back = -f) at S
                            float O[3];
                            for (int r = 0; r < 3; r++) O[r] = S[r] - up[r] * 0.08f + fa[r] * 0.24f;
                            for (int r = 0; r < 3; r++) hands[ph].grip.m[r][3] = O[r], A.m[r][3] = O[r];
                            G[0] = O[0], G[1] = O[1], G[2] = O[2];
                            // Reloading: turned about the fist, the muzzle 70 degrees towards the other side and 15
                            // down, the back end out on the weapon hand's side, away from the head. (Turned muzzle
                            // down as the pistols, the back of the tube went up into the head; taken off the shoulder
                            // to chest height, it went into the shoulder.) Worked out without the headset for the
                            // hand 20 cm out / 12-20 cm down / 30-35 cm ahead of the eye: the tube stays 22 cm from
                            // the eye and 18 cm from the shoulders.
                            if (rl > 0) {
                                float ya = rl * 1.22f * side, pd = rl * 0.26f;
                                float cy = cosf(ya), sy = sinf(ya);
                                float nf[3] = {fa[0] * cy + fa[2] * sy, fa[1] - sinf(pd), -fa[0] * sy + fa[2] * cy};
                                float nl = sqrtf(nf[0] * nf[0] + nf[1] * nf[1] + nf[2] * nf[2]);
                                float nr[3] = {-nf[2], 0, nf[0]}, nrl = sqrtf(nr[0] * nr[0] + nr[2] * nr[2]);
                                if (nl > 1e-3f && nrl > 1e-3f) {
                                    for (float &x : nf) x /= nl;
                                    nr[0] /= nrl, nr[2] /= nrl;
                                    float nu[3] = {nr[1] * nf[2] - nr[2] * nf[1], nr[2] * nf[0] - nr[0] * nf[2], nr[0] * nf[1] - nr[1] * nf[0]};
                                    for (int r = 0; r < 3; r++) f[r] = nf[r], u[r] = nu[r];
                                }
                            }
                        }
                    }
                    two = true;  // (held: no sinking)
                }
                // (VR option "one hand is enough": held with one hand it stays level, as held with both)
                bool held = two || !opt.two_hands;
                droop = held ? std::max(0.0f, droop - dt / 0.15f) : std::min(1.0f, droop + dt / 0.6f);
                if (droop > 0) {
                    // sunk: the barrel's heading kept, pitched down 50 degrees (as far as the hand turns it)
                    float hl = sqrtf(f[0] * f[0] + f[2] * f[2]);
                    float hx = hl > 1e-3f ? f[0] / hl : 0, hz = hl > 1e-3f ? f[2] / hl : -1;
                    const float c = cosf(0.87f), sn = sinf(0.87f);
                    float down[3] = {hx * c, -sn, hz * c};
                    float k = droop * 0.85f;
                    for (int r = 0; r < 3; r++) f[r] = f[r] * (1 - k) + down[r] * k;
                }
                float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
                if (fl > 1e-4f) {
                    for (float &x : f) x /= fl;
                    // orientation: -Z along the barrel, up from the hand at the stock
                    for (int r = 0; r < 3; r++) rifle_shown[r] = f[r];
                    float Z[3] = {-f[0], -f[1], -f[2]};
                    float X[3] = {u[1] * Z[2] - u[2] * Z[1], u[2] * Z[0] - u[0] * Z[2], u[0] * Z[1] - u[1] * Z[0]};
                    float xl = sqrtf(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
                    if (xl > 1e-4f) {
                        for (float &x : X) x /= xl;
                        float Y[3] = {Z[1] * X[2] - Z[2] * X[1], Z[2] * X[0] - Z[0] * X[2], Z[0] * X[1] - Z[1] * X[0]};
                        for (int r = 0; r < 3; r++) A.m[r][0] = X[r], A.m[r][1] = Y[r], A.m[r][2] = Z[r];
                    }
                }
                xb_shown = A;  // (the gun as drawn: where its fore grip is seen)
            }
        }
        // The Big Joe 5 aimed with both hands (30/11, asked): its pistol grip held by the weapon hand (xb_rear_vr, last
        // frame's), it is turned about the fist at its fore grip (the least turn from where that hand points it) so that
        // its line from the pistol grip to the fore grip runs from the weapon hand to the other: roll from the hand at the
        // pistol grip (6 Dec; before: the fore grip's). Let go when the hands are 15 cm further apart or closer than the two grips are.
        if (xb_rear_vr && held_weapon == game::WPN_CROSSBOW && hands[ph].valid && hands[1 - ph].valid) {
            // (6 Dec, asked: the roll from the hand at the pistol grip. As the rifles: the gun as that hand holds it -
            // its aim's axes - turned by the least turn that lays its line from the pistol grip to the fore grip from
            // that hand to the other. Before, turned from the fore hand's axes (the roll of the left wrist); then that
            // turn with its roll matched to the right hand's up seen across the line - still rolled a little when the
            // right hand pointed off the line.)
            const vrhands::PistolModel *xpm = vrhands::held_model();
            Mat4 &A = hands[ph].aim;
            const Mat4 &R = hands[1 - ph].aim;
            float d0[3] = {0, 0, 0}, v0[3], v1[3], l0 = 0, l1 = 0;
            for (int r = 0; r < 3; r++) d0[r] = xpm ? xpm->fist_at[r] : 0;  // (the model's line: origin to fist_at)
            for (int r = 0; r < 3; r++) {
                v0[r] = R.m[r][0] * d0[0] + R.m[r][1] * d0[1] + R.m[r][2] * d0[2];
                v1[r] = hands[ph].grip.m[r][3] - hands[1 - ph].grip.m[r][3];
                l0 += v0[r] * v0[r], l1 += v1[r] * v1[r];
            }
            l0 = sqrtf(l0), l1 = sqrtf(l1);
            if (l1 > l0 + 0.15f || l1 < l0 - 0.15f) {
                xb_rear_vr = false;
            } else if (l0 > 1e-3f && l1 > 1e-3f) {
                for (int r = 0; r < 3; r++) v0[r] /= l0, v1[r] /= l1;
                float ax[3] = {v0[1] * v1[2] - v0[2] * v1[1], v0[2] * v1[0] - v0[0] * v1[2], v0[0] * v1[1] - v0[1] * v1[0]};
                float sn = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]), cs = v0[0] * v1[0] + v0[1] * v1[1] + v0[2] * v1[2];
                if (sn > 1e-5f) for (float &c : ax) c /= sn;
                for (int k = 0; k < 3; k++) {  // each axis of the right hand's aim turned (Rodrigues)
                    float v[3] = {R.m[0][k], R.m[1][k], R.m[2][k]};
                    if (sn <= 1e-5f) { for (int r = 0; r < 3; r++) A.m[r][k] = v[r]; continue; }
                    float kv[3] = {ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2], ax[0] * v[1] - ax[1] * v[0]};
                    float kd = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
                    for (int r = 0; r < 3; r++) A.m[r][k] = v[r] * cs + kv[r] * sn + ax[r] * kd * (1 - cs);
                }
            }
        }
        // ---- manual reload (the pistols and the Sten). The free hand takes the magazine out (its grip closed on it: a
        // pistol's base under the grip; the Sten's magazine standing out to the left, once its cocking handle is
        // hooked back in the safety notch), lets it go (it falls), takes a new one from the belt (its own hip) and puts
        // it in: the game reloads (Square) - a pistol at once, the Sten when its handle is let forward out of the notch.
        // The same magazine put back in keeps its rounds. Without a magazine in (or the Sten's handle back) the gun does
        // not fire. (The game's rule stays: the rounds of the magazine taken out are not lost: back in the reserve.)
        {
            static int held = 0;  // in the free hand: 0 nothing, 1 the gun's magazine (taken out), 2 a new one (the belt),
                                  // 3 the gun's magazine being pulled out (it slides along the well)
            static int held_rounds = 8;  // the rounds in the one held (its look)
            static float pull_y0 = 0, pull = 0;  // the hand's place along the well when it took it; how far out
            static clk::time_point fist_t{};     // when the pulled one left the well (its short way into the fist)
            static float prev_sq = 0;
            static float bf[2] = {0, -1};
            static clk::time_point insert_t{};
            static int last_weapon = -1;
            // the Sten's cocking handle: where along its slot (0 forward .. 1 back), taken by the free hand, and what
            // its going forward out of the notch does (0 nothing, 1 the game's reload: a full magazine, 2 the same one
            // put back: pending_rounds)
            static float bolt_p = 0, bolt_a0 = 0, bolt_p0 = 0;
            static bool bolt_grab = false, bolt_unhooked = false;
            static int pending = 0, pending_rounds = 0;
            const int oh = 1 - ph;
            const vrhands::PistolModel *pm = vrhands::held_model();
            static unsigned epoch_seen = 0;
            // Each gun's state kept between switches (1 Dec, asked: a gun put away and taken up again came back loaded):
            // its magazine out or in, its handle hooked back, a magazine put in and waiting for the handle; the game no
            // longer reloads it on raising it (game::set_manual_mode). A save loaded: every gun as new.
            struct GunState { bool mag_out, bolt_back; int pending, pending_rounds; };
            static std::map<int, GunState> kept;
            if (reload_epoch_vr != epoch_seen) epoch_seen = reload_epoch_vr, last_weapon = -1, kept.clear();  // (a save loaded)
            if (held_weapon != last_weapon) {  // another gun: as it was left, else its magazine in, its handle forward
                if (last_weapon > 0) kept[last_weapon] = {mag_out_vr, bolt_back_vr, pending, pending_rounds};
                auto k = kept.find(held_weapon);
                GunState g0 = k != kept.end() ? k->second : GunState{false, false, 0, 0};
                last_weapon = held_weapon, mag_out_vr = g0.mag_out, bolt_back_vr = g0.bolt_back, held = 0, bolt_grab = false,
                bolt_p = g0.bolt_back ? 1.0f : 0.0f, pending = g0.pending, pending_rounds = g0.pending_rounds;
            }
            Mat4 well;
            float msz[3] = {0.013f, 0.11f, 0.03f};
            // (automatic reload: a long gun's magazine and handle still drawn in place - they are not in its model - but
            // nothing taken by hand)
            bool has_well = (manual_reload_vr || mag_outside_model) && hands[ph].valid && vrhands::magwell_frame(hands[ph], well, msz);
            bool usable = has_well && manual_reload_vr && in_3d_now && emu_in_control && !cine_on && !vr_menu_open;
            if (!manual_reload_vr) mag_out_vr = false, bolt_back_vr = false;
            const bool outside = has_well && pm && pm->mag_outside, plain = has_well && pm && pm->mag_plain;
            const bool has_bolt = has_well && pm && pm->bolt;
            // how much of the magazine goes into the gun (a pistol's: all of it); the well's mouth along its axis
            const float inside = has_well && pm && pm->mag_inside > 0 ? pm->mag_inside : msz[1];
            const float mouth = msz[1] - inside;
            const float in_off = outside ? 0.0f : 0.004f;  // (a pistol's sits 4 mm low in its grip)
            // the body's forward follows the head's slowly (the belt does not swing with every look)
            {
                float fx = -head_mat.m[0][2], fz = -head_mat.m[2][2], fl = sqrtf(fx * fx + fz * fz);
                if (fl > 0.2f) {
                    float k = std::min(1.0f, dt * 2.5f);
                    bf[0] += (fx / fl - bf[0]) * k, bf[1] += (fz / fl - bf[1]) * k;
                    float l = sqrtf(bf[0] * bf[0] + bf[1] * bf[1]);
                    if (l > 1e-3f) bf[0] /= l, bf[1] /= l;
                }
            }
            auto mag_boxes = [&](const Mat4 &m, int rounds = 8) {
                if (pm && pm->mag_curve != 0) {  // a curved one (the StG 44's)
                    (void)rounds;
                    curved_mag_boxes(frame_boxes, m, msz, pm->mag_straight, pm->mag_curve);
                    return;
                }
                frame_boxes.push_back({m, msz[0], msz[1], msz[2], 0x2a2b2e, 0, 1});
                vrhands::mag_look(frame_boxes, m, msz[0], msz[1], msz[2], rounds, plain);
            };
            const bool closed = has_well && pm && pm->bolt && pm->bolt_closed;  // (the StG 44's: see PistolModel)
            static bool racked = false;  // (closed) the handle pulled right back while held
            auto drop = [&](const Mat4 &P, const float v[3], float w, int rounds) {
                Debris d = {};
                d.rot = P;
                for (int r = 0; r < 3; r++) d.p[r] = P.m[r][3], d.rot.m[r][3] = 0, d.v[r] = v[r];
                d.ax[0] = 1, d.w = w, d.life = 6.0f;
                d.sx = msz[0], d.sy = msz[1], d.sz = msz[2], d.rgb = 0x2a2b2e, d.mag = rounds + 1;
                if (pm) d.mag_straight = pm->mag_straight, d.mag_curve = pm->mag_curve;  // (30/11: it fell straight)
                debris_add(d);
            };
            auto along_well = [&](const Mat4 &W) {  // the free hand's place along the well's axis
                float a = 0;
                for (int r = 0; r < 3; r++) a += (hands[oh].grip.m[r][3] - W.m[r][3]) * W.m[r][1];
                return a;
            };
            float g[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
            auto dist = [&](const float *q) {
                return sqrtf((g[0] - q[0]) * (g[0] - q[0]) + (g[1] - q[1]) * (g[1] - q[1]) + (g[2] - q[2]) * (g[2] - q[2]));
            };
            const float BELT_R = 0.10f;  // the belt pouch's reach (30/11, asked smaller: it was 15 cm)
            float side = ph == 1 ? -1.0f : 1.0f;  // the free hand's hip
            float rx = -bf[1], rz = bf[0];         // the body's right
            float belt[3] = {head_mat.m[0][3] + rx * side * 0.17f + bf[0] * 0.06f, head_mat.m[1][3] - 0.62f,
                             head_mat.m[2][3] + rz * side * 0.17f + bf[1] * 0.06f};
            bool on_belt = usable && eo_reserve > 0 && held != 2;
            if (on_belt) {  // upright in its pouch, the base plate up
                Mat4 m = identity();
                m.m[0][0] = rx, m.m[2][0] = rz;
                m.m[1][1] = -1;
                m.m[0][2] = -bf[0], m.m[2][2] = -bf[1];
                for (int r = 0; r < 3; r++) m.m[r][3] = belt[r];
                mag_boxes(m);
                frame_boxes.push_back({mul(m, mat_translate(0, msz[1] * 0.15f, msz[2] * 0.55f)), msz[0] * 1.6f, msz[1] * 0.75f, 0.004f, 0x3a2a1c});
            }
            // the cocking handle: its knob along the slot (model frame: forward at rest, back by bolt_travel, up by
            // bolt_notch in the notch)
            Mat4 G = has_bolt ? vrhands::model_frame(hands[ph]) : identity();
            auto knob_at = [&](float p, bool hooked, float out[3]) {  // (the knob's middle: 1.4 cm out of the slot)
                Mat4 k = vrhands::bolt_frame(hands[ph], p, hooked ? 1.0f : 0.0f);
                for (int r = 0; r < 3; r++) out[r] = k.m[r][3] + k.m[r][0] * 0.014f;
            };
            auto knob_grab_at = [&](float p, bool hooked, float out[3]) {  // (where the hand takes it: a little behind)
                knob_at(p, hooked, out);
                if (!pm) return;
                Mat4 MF = vrhands::model_frame(hands[ph]);
                for (int r = 0; r < 3; r++)
                    out[r] += MF.m[r][0] * pm->bolt_grab_off[0] + MF.m[r][1] * pm->bolt_grab_off[1] + MF.m[r][2] * pm->bolt_grab_off[2];
            };
            // The handle let go out of the notch goes forward under its spring - moving, not at once (26/11: it
            // seemed to jump there): it drops out of the notch (0.03 s), then runs forward gathering speed (0.12 s).
            static bool springing = false;
            static float spring_from = 0, spring_up = 0;
            static clk::time_point spring_t0{};
            auto bolt_home = [&](bool load = true) {  // the handle springs forward: the magazine put in is loaded
                springing = true, spring_from = bolt_p, spring_up = bolt_back_vr ? 1.0f : 0.0f, spring_t0 = clk::now();
                bolt_back_vr = false, haptic_pulse(sess, ph, 0.6f, 0.05f);
                if (!load) { logf("manual reload: handle let go short of the back (nothing loaded)"); return; }
                // (5 Dec, asked: it fires at once - the game's reload by Square kept the gun busy until its sound had
                // ended: the full magazine's rounds counted in instead, game::weapon_mag_in, which also clears the
                // game's "to be reloaded" mark)
                if (pending == 1) {
                    if (int n = mag_full(held_weapon)) g_mag_back_seq_vr++, g_mag_back_rounds_vr = n;
                    else g_reload_seq_vr++;
                }
                if (pending == 2) g_mag_back_seq_vr++, g_mag_back_rounds_vr = pending_rounds;
                logf("manual reload: cocking handle forward (%s)", pending == 1 ? "reload" : pending == 2 ? "same magazine" : "nothing to load");
                pending = 0;
            };
            auto hand_along_gun = [&]() {  // the free hand's place along the gun (its +Z, back)
                float a = 0;
                for (int r = 0; r < 3; r++) a += (g[r] - G.m[r][3]) * G.m[r][2];
                return a;
            };
            // The grab zones shown as wire cubes (27/11, asked to see them; PSXVR_GRAB_ZONES=0 hides them): red where the
            // other hand holds the gun / takes its magazine out (8 cm), green the cocking handle (8 cm), blue the belt
            // pouch for a full magazine (15 cm). Each cube as wide as its zone's reach.
            {
                // (off unless PSXVR_GRAB_ZONES=1: shown while the zones were tuned, 27/11)
                static const bool zones_off = !(getenv("PSXVR_GRAB_ZONES") && atoi(getenv("PSXVR_GRAB_ZONES")) == 1);
                // (turned with the gun: the cube's axes those of the frame R - 27/11, they stood still in the room)
                // (hy: its half height along R's y, when longer than h - the MP 40's magazine zone, 3 Dec)
                auto wire = [&](const float c[3], float h, unsigned rgb, const Mat4 &R, float hy = 0) {
                    const float T = 0.003f;
                    if (hy < h) hy = h;
                    Mat4 C = R;
                    C.m[0][3] = c[0], C.m[1][3] = c[1], C.m[2][3] = c[2];
                    for (int i = -1; i <= 1; i += 2)
                        for (int j = -1; j <= 1; j += 2) {
                            frame_boxes.push_back({mul(C, mat_translate(0, i * hy, j * h)), 2 * h + T, T, T, rgb});
                            frame_boxes.push_back({mul(C, mat_translate(i * h, j * hy, 0)), T, T, 2 * h + T, rgb});
                            frame_boxes.push_back({mul(C, mat_translate(i * h, 0, j * h)), T, 2 * hy + T, T, rgb});
                        }
                };
                if (!zones_off && usable && outside && hands[oh].valid) {
                    float hold_p[3];
                    Mat4 MF = vrhands::model_frame(hands[ph]);
                    const float s_hi = pm->mag_hold, s_lo = pm->mag_hold_lo >= 0 ? std::min(pm->mag_hold_lo, s_hi) : s_hi;
                    for (int r = 0; r < 3; r++)
                        hold_p[r] = well.m[r][3] + well.m[r][1] * (s_hi + s_lo) * 0.5f + MF.m[r][0] * pm->hold_off[0] +
                                    MF.m[r][1] * pm->hold_off[1] + MF.m[r][2] * pm->hold_off[2];
                    // (30/11, asked: only while the magazine can be let go - the same test as taking it, below: in,
                    // the free hand empty and not holding the gun, the bolt back unless closed)
                    const bool can_take = !mag_out_vr && (!has_bolt || bolt_back_vr || closed) && held == 0 && !bolt_grab &&
                                          !(rifle_two && !(pm->mag_outside && pm->mag_hold > 0));
                    if (can_take) wire(hold_p, 0.08f, 0xe03030, well, 0.08f + (s_hi - s_lo) * 0.5f);
                    if (has_bolt) {
                        float kz[3];
                        knob_grab_at(bolt_p, bolt_back_vr, kz);
                        wire(kz, 0.08f, 0x30d040, well);
                    }
                    if (on_belt) wire(belt, BELT_R, 0x3070ff, mat_identity());
                }
            }
            float sq = hands[oh].valid ? hands[oh].squeeze : 0;
            // (a hand holding the gun at its zone takes nothing else - the grips distinct, 27/11; the Sten's hold is
            // its magazine, taken out from that same hold)
            const bool holding_gun = rifle_two && !(pm && pm->mag_outside && pm->mag_hold > 0);
            if (usable && held == 0 && !bolt_grab && !holding_gun && sq > 0.6f && prev_sq <= 0.6f) {
                // the gun's magazine where the hand takes it: a pistol's base, the Sten's along it (mag_hold)
                float base[3], base_lo[3];
                float hold = outside ? pm->mag_hold : 0.0f;
                float hold_lo = outside && pm->mag_hold_lo >= 0 ? std::min(pm->mag_hold_lo, hold) : hold;
                {
                    Mat4 MF = vrhands::model_frame(hands[ph]);
                    for (int r = 0; r < 3; r++) {
                        float off = outside ? MF.m[r][0] * pm->hold_off[0] + MF.m[r][1] * pm->hold_off[1] + MF.m[r][2] * pm->hold_off[2] : 0.0f;
                        base[r] = well.m[r][3] + well.m[r][1] * hold + off;
                        base_lo[r] = well.m[r][3] + well.m[r][1] * hold_lo + off;
                    }
                }
                float kn[3] = {0, 0, 0};
                if (has_bolt) knob_grab_at(bolt_p, bolt_back_vr, kn);
                if (!mag_out_vr && (!has_bolt || bolt_back_vr || closed) && seg_dist(g, base_lo, base) < (outside ? 0.08f : 0.07f)) {
                    held = 3, pull_y0 = along_well(well), pull = 0, held_rounds = std::max(0, eo_mag);
                    if (closed) pending = 0;  // (a full one put in and taken out again before the handle: nothing waits)
                    haptic_pulse(sess, oh, 0.4f, 0.03f), haptic_pulse(sess, ph, 0.3f, 0.03f);  // the catch let go
                } else if (has_bolt && !springing && dist(kn) < 0.08f) {  // (8 cm: 27/11, the MP 40's was hard to take)
                    bolt_grab = true, bolt_a0 = hand_along_gun(), bolt_p0 = bolt_p, bolt_unhooked = false;
                    haptic_pulse(sess, oh, 0.3f, 0.03f);
                } else if (on_belt && dist(belt) < BELT_R) {
                    held = 2, held_rounds = 8, haptic_pulse(sess, oh, 0.4f, 0.04f);
                }
            }
            // the one taken out brought to the belt (15 cm): changed for a full one there - only one with rounds left in
            // it (6 Dec, asked: no topping up an empty one; it is dropped, a new one taken from the belt)
            if (held == 1 && held_rounds > 0 && usable && eo_reserve > 0 && hands[oh].valid && dist(belt) < BELT_R)
                held = 2, held_rounds = 8, haptic_pulse(sess, oh, 0.4f, 0.04f);
            prev_sq = sq;
            if (held && (!usable || !hands[oh].valid)) {
                if (held == 3 && pull < 0.02f) mag_out_vr = false;  // (hardly moved: still in)
                held = 0;
            }
            // the cocking handle taken: it follows the hand along its slot; at the back it hooks into the notch; out of
            // the notch (the hand 1.5 cm forward) and let go it springs forward - and the magazine put in is loaded
            if (bolt_grab) {
                if (!usable || !hands[oh].valid || sq < 0.3f) {
                    bolt_grab = false;
                    if (!bolt_back_vr && bolt_p > 0) bolt_home(!closed || racked);
                    racked = false;
                } else {
                    float travel = std::max(0.01f, pm->bolt_travel);
                    float moved = (hand_along_gun() - bolt_a0) / travel;
                    if (bolt_back_vr) {
                        // out of the notch (pushed 1 cm forward): it springs forward at once, as the real one under its
                        // spring - 26/11: it followed the hand and, the hand going back while letting go, hooked
                        // itself in again (the log: "back in the safety notch" twice, never forward: no reload)
                        if (moved < -0.010f / travel) bolt_grab = false, bolt_home(), haptic_pulse(sess, oh, 0.4f, 0.03f);
                    } else {
                        bolt_p = std::max(0.0f, std::min(1.0f, bolt_p0 + moved));
                        if (closed && bolt_p >= 0.97f && !racked)  // right back: felt (let go there, it loads)
                            racked = true, haptic_pulse(sess, oh, 0.5f, 0.04f), haptic_pulse(sess, ph, 0.3f, 0.03f);
                        // (30/11: the StG 44's hooks in its notch too, asked - out of it, it loads)
                        if (bolt_p >= 0.97f && !bolt_unhooked) {
                            bolt_p = 1, bolt_back_vr = true, haptic_pulse(sess, oh, 0.6f, 0.04f), haptic_pulse(sess, ph, 0.4f, 0.04f);
                            logf("manual reload: cocking handle back in the safety notch");
                        }
                        if (bolt_p < 0.9f) bolt_unhooked = false;
                    }
                }
            }
            // ... or knocked out of the notch: the open hand (not taking it) against the hooked knob, pushed 1 cm forward
            {
                static bool knock_near = false;
                static float a0 = 0;
                float kn[3] = {0, 0, 0};
                if (has_bolt && bolt_back_vr && !bolt_grab && held == 0 && usable && hands[oh].valid) {
                    knob_at(1, true, kn);
                    if (dist(kn) < 0.05f) {
                        if (!knock_near) knock_near = true, a0 = hand_along_gun();
                        else if (hand_along_gun() - a0 < -0.010f) knock_near = false, bolt_home();
                    } else {
                        knock_near = false;
                    }
                } else {
                    knock_near = false;
                }
            }
            if (!has_bolt) bolt_back_vr = false;
            // pulled out: it slides along the well with the hand (only along it), out when its top leaves the well; let
            // go on its way, it drops out if it was well started, else it slides back in
            if (held == 3) {
                pull = std::max(0.0f, std::min(msz[1], pull_y0 - along_well(well)));
                if (pull > 0.01f) mag_out_vr = true;  // (out of its place: the gun does not fire)
                Mat4 m = mul(well, mat_translate(0, msz[1] * 0.5f - in_off - pull, 0));
                if (sq < 0.3f) {
                    if (pull > std::min(0.03f, inside * 0.5f)) {
                        float v[3] = {-well.m[0][1] * 0.3f, -well.m[1][1] * 0.3f - 0.05f, -well.m[2][1] * 0.3f};
                        drop(m, v, 1.5f, held_rounds);
                        g_mag_out_seq_vr++;
                        logf("manual reload: magazine dropped out (%d rounds)", held_rounds);
                    } else {
                        mag_out_vr = false;
                    }
                    held = 0;
                } else if (pull >= inside - 0.006f) {
                    held = 1, fist_t = clk::now(), mag_out_vr = true;
                    g_mag_out_seq_vr++;  // the gun at 0, its rounds back to the reserve
                    haptic_pulse(sess, oh, 0.5f, 0.04f);
                    logf("manual reload: magazine out (%d rounds left in it)", held_rounds);
                } else {
                    mag_boxes(m, held_rounds);
                }
            }
            if (held == 1 || held == 2) {
                Mat4 P = vrhands::mag_in_fist(hands[oh], msz[1]);
                if (sq < 0.3f) {  // let go: it falls
                    float v[3] = {0, -0.05f, 0};  // (moving: a debris standing still counts as lying on the floor)
                    drop(P, v, 2.0f, held_rounds);
                    held = 0;
                } else {
                    // put in (the gun empty of its magazine): its top at the well's mouth (within 3 cm across, from
                    // 5 cm short to 3 cm in), lined up with the well (within ~40 degrees)
                    float top[3], d[3], along = 0, lat = 0, cosang = 0;
                    for (int r = 0; r < 3; r++)
                        top[r] = P.m[r][3] + P.m[r][1] * msz[1] * 0.5f, d[r] = top[r] - (well.m[r][3] + well.m[r][1] * mouth);
                    for (int r = 0; r < 3; r++) along += d[r] * well.m[r][1], cosang += P.m[r][1] * well.m[r][1];
                    for (int r = 0; r < 3; r++) { float e = d[r] - along * well.m[r][1]; lat += e * e; }
                    lat = sqrtf(lat);
                    // (the one just taken out goes in only after it has left the well: 6 cm away)
                    static bool away = false;
                    if (held == 1 && (lat > 0.06f || along < -0.06f)) away = true;
                    if (held == 2) away = true;
                    // (the Sten's goes in only with the handle hooked back: let forward without a magazine, the bolt
                    // closes the way - 26/11, it went in and loaded the gun)
                    if (mag_out_vr && away && (!has_bolt || bolt_back_vr || closed) && lat < 0.03f && along > -0.05f && along < 0.03f &&
                        cosang > 0.75f) {
                        int held_was = held;
                        held = 0, away = false, mag_out_vr = false;
                        insert_t = clk::now();
                        int kind = held_was == 2 ? 1 : 2;  // a full one: the game's reload; the same one: its rounds
                        if ((has_bolt && bolt_back_vr) || (closed && kind == 1)) {  // (closed: a full one waits for the handle)
                            pending = kind, pending_rounds = held_rounds;  // (loaded when the handle goes forward)
                        } else if (kind == 1) {  // (at once: the full magazine's rounds counted in - 5 Dec, see bolt_home)
                            if (int n = mag_full(held_weapon)) g_mag_back_seq_vr++, g_mag_back_rounds_vr = n;
                            else g_reload_seq_vr++;
                        } else {
                            g_mag_back_seq_vr++, g_mag_back_rounds_vr = held_rounds;
                        }
                        haptic_pulse(sess, oh, 0.7f, 0.05f), haptic_pulse(sess, ph, 0.5f, 0.05f);
                        logf("manual reload: magazine in (%.0f mm across, %.0f mm along, %.0f deg)", lat * 1000, along * 1000,
                             acosf(std::min(1.0f, cosang)) * 57.3f);
                    } else {
                        // just out of the well: 0.1 s from where it left the well to the fist
                        float ft = held == 1 && fist_t != clk::time_point{} ? std::chrono::duration<float>(clk::now() - fist_t).count() / 0.1f : 1.0f;
                        if (ft < 1.0f) {
                            Mat4 w0 = mul(well, mat_translate(0, msz[1] * 0.5f - in_off - inside, 0));
                            for (int r = 0; r < 3; r++) P.m[r][3] = w0.m[r][3] + (P.m[r][3] - w0.m[r][3]) * ft;
                        }
                        mag_boxes(P, held_rounds);
                    }
                    if (held == 0) away = false;
                }
            }
            // the last of its way in (0.12 s): it slides into the gun; a magazine standing out of the gun (the Sten's)
            // drawn while it is in
            float it = insert_t == clk::time_point{} ? 1.0f : std::chrono::duration<float>(clk::now() - insert_t).count() / 0.12f;
            if (it < 1.0f && has_well) mag_boxes(mul(well, mat_translate(0, msz[1] * 0.5f - in_off - 0.03f * (1.0f - it), 0)));
            else if (outside && !mag_out_vr && held != 3 && hands[ph].valid && in_3d_now)
                mag_boxes(mul(well, mat_translate(0, msz[1] * 0.5f, 0)), std::max(0, eo_mag));
            // the cocking handle's knob (and its stem into the slot)
            // its way forward under the spring
            float knob_up = bolt_back_vr ? 1.0f : 0.0f;
            if (springing) {
                float t = std::chrono::duration<float>(clk::now() - spring_t0).count();
                float td = std::min(1.0f, t / 0.03f), tf = std::max(0.0f, std::min(1.0f, (t - 0.03f) / 0.12f));
                knob_up = spring_up * (1 - td);
                bolt_p = spring_from * (1 - tf * tf);  // (gathering speed)
                if (tf >= 1) springing = false, bolt_p = 0, haptic_pulse(sess, ph, 0.4f, 0.03f);  // (it hits home)
            }
            // A shot: the bolt runs back and forward again, the handle with it (as the real one under fire): back in
            // 0.03 s, forward in 0.06 s from the shot (the game's bullets that leave the gun)
            float knob_p = bolt_p;
            {
                static unsigned shots_seen_k = 0;
                static clk::time_point shot_t0{};
                if (eo_bullets != shots_seen_k) {
                    shots_seen_k = eo_bullets;
                    if (has_bolt && !bolt_grab && !springing && !bolt_back_vr) shot_t0 = clk::now();
                }
                float c = shot_t0 == clk::time_point{} ? 1.0f : std::chrono::duration<float>(clk::now() - shot_t0).count() / 0.09f;
                if (c < 1) {
                    float q = c < 0.33f ? c / 0.33f : 1 - (c - 0.33f) / 0.67f;
                    knob_p = std::max(knob_p, q);
                }
            }
            if (has_bolt && hands[ph].valid && in_3d_now) vrhands::knob_look(frame_boxes, vrhands::bolt_frame(hands[ph], knob_p, knob_up));
            reload_hand_busy_vr = held != 0 || bolt_grab;
            rack_needed_vr = closed && pending == 1;
        }
        // ---- the crossbow's reload by hand (Big Joe 5, 29/11). After a shot the carrier is forward by the frame, the cords
        // slack, no dart. 1) The free hand takes the carrier (within 7 cm) and pulls it back along the track: at the lock
        // it hooks (a click in both hands); let go before, it flies forward again. 2) The hand takes a dart from the quiver
        // at its hip (15 cm). 3) Laid on the track (its middle within 6 cm of its place, pointing along the gun within
        // ~37 degrees) it settles there: the game's reload (Square). Not cocked or no dart: the trigger does nothing. The
        // shot (the game's dart gone): the carrier flies forward. A dart let go falls.
        {
            static bool cocked = true, dart_on = true, grab = false, springing = false;
            static bool dart_held = false;
            static float car_p = 1, crank_a = 0, hand_a = 0, tick_a = 0, spring_from = 0, prev_sq = 0, bfx = 0, bfz = -1;
            static clk::time_point spring_t0{};
            static int last_w = -1, prev_mag = -1;
            static unsigned epoch_seen = 0;
            static bool kept_cocked = false;  // (1 Dec: wound back without a dart, put away: still wound when taken up)
            // oh: the weapon hand, free (it reloads); gh: the one holding the crossbow by its fore grip
            const int oh = 1 - ph, gh = ph;
            const bool xb_held = held_weapon == game::WPN_CROSSBOW && !emu_mounted;
            xb_manual_vr = xb_held && opt.manual_reload;
            if (reload_epoch_vr != epoch_seen) epoch_seen = reload_epoch_vr, last_w = -1, kept_cocked = false;  // (a save loaded)
            if (held_weapon != last_w) {  // taken up: as the game has it (a dart in: cocked and loaded)
                if (last_w == game::WPN_CROSSBOW) kept_cocked = cocked && !dart_on;
                last_w = held_weapon;
                dart_on = eo_mag > 0, cocked = dart_on || (held_weapon == game::WPN_CROSSBOW && kept_cocked);
                car_p = cocked ? 1.0f : 0.0f, grab = dart_held = springing = false;
                prev_mag = eo_mag;
            }
            if (xb_held && hands[ph].valid) {
                using namespace weapons;
                const bool usable = xb_manual_vr && in_3d_now && emu_in_control && !cine_on && !vr_menu_open;
                const Mat4 G = vrhands::model_frame(hands[ph]);
                const float travel = CB_CARRIER_BACK - CB_CARRIER_FWD;  // (+z: back)
                auto at = [&](float x, float y, float z, float o[3]) {
                    for (int r = 0; r < 3; r++) o[r] = G.m[r][0] * x + G.m[r][1] * y + G.m[r][2] * z + G.m[r][3];
                };
                // a box in the gun's frame (centre, sizes), and one from a to b (model frame, square section t)
                auto gbox = [&](float x, float y, float z, float sx, float sy, float sz, unsigned rgb) {
                    frame_boxes.push_back({mul(G, mat_translate(x, y, z)), sx, sy, sz, rgb});
                };
                auto seg = [&](const Mat4 &F, const float a[3], const float b[3], float t, unsigned rgb) {
                    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    if (l < 1e-5f) return;
                    for (float &k : d) k /= l;
                    float h[3] = {0, 1, 0};
                    if (fabsf(d[1]) > 0.9f) h[0] = 1, h[1] = 0;
                    float x[3] = {h[1] * d[2] - h[2] * d[1], h[2] * d[0] - h[0] * d[2], h[0] * d[1] - h[1] * d[0]};
                    float xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
                    for (float &k : x) k /= xl;
                    float y[3] = {d[1] * x[2] - d[2] * x[1], d[2] * x[0] - d[0] * x[2], d[0] * x[1] - d[1] * x[0]};
                    Mat4 m = mat_identity();
                    for (int r = 0; r < 3; r++) m.m[r][0] = x[r], m.m[r][1] = y[r], m.m[r][2] = d[r], m.m[r][3] = (a[r] + b[r]) / 2;
                    frame_boxes.push_back({mul(F, m), t, t, l, rgb});
                };
                // a dart (D: its middle, -Z towards its point; 13 7/8 in): the aluminium tube, the steel leaf-shaped
                // head, the two flights (one flat across, a little behind its middle-back), the convex nock
                auto dart_look = [&](const Mat4 &D) {
                    const float L = CB_DART_LEN;
                    frame_boxes.push_back({D, 0.008f, 0.008f, L, 0xa8acb0});
                    frame_boxes.push_back({mul(D, mat_translate(0, 0, -L / 2 - 0.016f)), 0.012f, 0.004f, 0.026f, 0x55585c});
                    frame_boxes.push_back({mul(D, mat_translate(0, 0, -L / 2 - 0.034f)), 0.004f, 0.003f, 0.012f, 0x55585c});
                    frame_boxes.push_back({mul(D, mat_translate(0, 0, L / 2 - 0.060f)), 0.060f, 0.0012f, 0.050f, 0x9a9ea2});
                    frame_boxes.push_back({mul(D, mat_translate(0, 0, L / 2 - 0.030f)), 0.034f, 0.0012f, 0.020f, 0x9a9ea2});
                    frame_boxes.push_back({mul(D, mat_translate(0, 0, L / 2 + 0.003f)), 0.009f, 0.009f, 0.006f, 0x8a8e92});
                };
                float g[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
                auto dist = [&](const float *q) {
                    return sqrtf((g[0] - q[0]) * (g[0] - q[0]) + (g[1] - q[1]) * (g[1] - q[1]) + (g[2] - q[2]) * (g[2] - q[2]));
                };
                // the shot: the game's dart gone - the rack, its claw and the bridging piece fly forward (30/11: as the
                // claw would be wound forward to pick the bridge up again - left out, asked for a few turns only)
                if (prev_mag > 0 && eo_mag <= 0 && cocked && dart_on) {  // (the last dart: -1, the slot emptied)
                    cocked = dart_on = grab = false, springing = true, spring_from = car_p, spring_t0 = clk::now();
                    logf("crossbow: shot, the bridge forward");
                }
                if (eo_mag > 0 && !dart_on && !dart_held && !grab)  // (a dart the game has: shown cocked and loaded)
                    cocked = dart_on = true, car_p = 1, springing = false;
                prev_mag = eo_mag;
                // (automatic reload: the windlass shown turning while the game reloads - 4 turns in ~2.4 s)
                if (!xb_manual_vr && !cocked && !springing && emu_reloading) {
                    float dp = std::min(1.0f - car_p, std::min(dt, 0.05f) / 2.4f);
                    car_p += dp, crank_a -= dp * 6.2831853f * CB_CRANK_TURNS;
                    if (crank_a < -62.8f) crank_a += 62.8318531f;
                }
                if (springing) {
                    float tf = std::min(1.0f, std::chrono::duration<float>(clk::now() - spring_t0).count() / 0.06f);
                    car_p = spring_from * (1 - tf * tf);
                    if (tf >= 1) springing = false, car_p = 0, haptic_pulse(sess, gh, 0.5f, 0.04f);
                }
                // the quiver at the weapon hand's hip (the right for the right-handed: 30/11, asked; the body's forward
                // follows the head's slowly)
                {
                    float fx = -head_mat.m[0][2], fz = -head_mat.m[2][2], fl = sqrtf(fx * fx + fz * fz);
                    if (fl > 0.2f) {
                        float k = std::min(1.0f, dt * 2.5f);
                        bfx += (fx / fl - bfx) * k, bfz += (fz / fl - bfz) * k;
                        float l = sqrtf(bfx * bfx + bfz * bfz);
                        if (l > 1e-3f) bfx /= l, bfz /= l;
                    }
                }
                const float side = opt.weapon_hand == 1 ? 1.0f : -1.0f, rx = -bfz, rz = bfx;
                float belt[3] = {head_mat.m[0][3] + rx * side * 0.17f + bfx * 0.06f, head_mat.m[1][3] - 0.62f,
                                 head_mat.m[2][3] + rz * side * 0.17f + bfz * 0.06f};
                const float QUIVER_R = 0.15f;
                const bool quiver = usable && eo_reserve > 0;
                if (quiver) {
                    Mat4 Q = mat_identity();  // X the body's right, Y up, Z back
                    Q.m[0][0] = rx, Q.m[2][0] = rz, Q.m[0][2] = -bfx, Q.m[2][2] = -bfz;
                    for (int r = 0; r < 3; r++) Q.m[r][3] = belt[r];
                    frame_boxes.push_back({Q, 0.070f, 0.20f, 0.040f, 0x3a2a1c});
                    Mat4 down = mat_identity();  // the darts point down into it
                    down.m[1][1] = 0, down.m[2][1] = -1, down.m[1][2] = 1, down.m[2][2] = 0;
                    for (float dx : {-0.016f, 0.016f})
                        if (!(dart_held && dx > 0)) dart_look(mul(Q, mul(mat_translate(dx, 0.16f, 0), down)));
                }
                // the windlass's handle: the knob at the end of its arm, turned round the axle (model frame)
                auto knob_at = [&](float a, float o[3]) {
                    at(CB_CRANK_X + 0.036f, CB_CRANK_Y + CB_CRANK_ARM * sinf(a), CB_CRANK_Z + CB_CRANK_ARM * cosf(a), o);
                };
                auto hand_angle = [&]() {  // the free hand's angle round the axle (in the gun's y z), and how far out
                    float d[3] = {g[0] - G.m[0][3], g[1] - G.m[1][3], g[2] - G.m[2][3]}, ly = 0, lz = 0;
                    for (int r = 0; r < 3; r++) ly += d[r] * G.m[r][1], lz += d[r] * G.m[r][2];
                    return atan2f(ly - CB_CRANK_Y, lz - CB_CRANK_Z);
                };
                // the pistol grip: where the weapon hand takes it to shoot (its fist: the model's origin)
                float rear_p[3];
                at(0, 0, 0, rear_p);
                const float REAR_R = 0.08f;
                float knob[3], place[3];
                knob_at(crank_a, knob);
                at(0, CB_DART_Y, CB_CARRIER_BACK - 0.005f - CB_DART_LEN / 2, place);
                float sq = hands[oh].valid ? hands[oh].squeeze : 0;
                const float KNOB_R = 0.08f;
                if (xb_rear_vr && (!usable || !hands[oh].valid || sq < 0.3f)) xb_rear_vr = false;  // (let go)
                if (usable && hands[oh].valid && sq > 0.6f && prev_sq <= 0.6f && !grab && !dart_held && !xb_rear_vr) {
                    const bool can_turn = !cocked && !springing && dist(knob) < KNOB_R;
                    if (dist(rear_p) < REAR_R && !(can_turn && dist(knob) < dist(rear_p))) {
                        xb_rear_vr = true, haptic_pulse(sess, oh, 0.3f, 0.03f);
                    } else if (can_turn) {
                        grab = true, hand_a = hand_angle(), tick_a = crank_a, haptic_pulse(sess, oh, 0.3f, 0.03f);
                    } else if (quiver && dist(belt) < QUIVER_R) {
                        dart_held = true, haptic_pulse(sess, oh, 0.4f, 0.04f);
                    }
                }
                prev_sq = sq;
                // Turned (30/11, asked: a few real turns): the knob follows the hand round the axle one way only - over
                // the top towards the player (the angle going down) - the pawl on the rack holding it the other way; 4
                // turns wind the bridge from the frame back to the lock. A click felt each eighth of a turn.
                if (grab) {
                    if (!usable || !hands[oh].valid || sq < 0.3f || dist(knob) > 0.16f) {
                        grab = false;  // (let go: the pawl holds it where it is)
                    } else {
                        float a = hand_angle(), da = a - hand_a;
                        if (da > 3.14159265f) da -= 6.2831853f;
                        if (da < -3.14159265f) da += 6.2831853f;
                        hand_a = a;
                        if (da < 0) {
                            crank_a += da;
                            car_p = std::min(1.0f, car_p - da / (6.2831853f * CB_CRANK_TURNS));
                            if (tick_a - crank_a > 0.785f) tick_a -= 0.785f, g_wind_seq_vr++, haptic_pulse(sess, oh, 0.25f, 0.015f), haptic_pulse(sess, gh, 0.15f, 0.015f);
                            if (car_p >= 1.0f) {
                                cocked = true, grab = false;
                                // (wound right back: a stronger, longer pulse than the clicks - 30/11, asked)
                                haptic_pulse(sess, oh, 1.0f, 0.15f), haptic_pulse(sess, gh, 0.8f, 0.12f);
                                logf("crossbow: wound back, cocked");
                            }
                        }
                        if (crank_a < -62.8f) crank_a += 62.8318531f;  // (10 turns: kept small)
                    }
                }
                if (dart_held) {
                    // in the fist, held at its rear third, pointing the way the crossbow points (29/11, asked: it
                    // pointed where the hand did - turned with the gun it lies straight onto the track)
                    Mat4 D = G;
                    for (int r = 0; r < 3; r++) D.m[r][3] = g[r] - D.m[r][2] * 0.06f;
                    if (!usable || !hands[oh].valid || sq < 0.3f) {  // let go: it falls
                        Debris d = {};
                        d.rot = D;
                        for (int r = 0; r < 3; r++) d.p[r] = D.m[r][3], d.rot.m[r][3] = 0, d.v[r] = 0;
                        d.v[1] = -0.05f, d.ax[0] = 1, d.w = 1.5f, d.life = 4.0f;
                        d.sx = 0.008f, d.sy = 0.008f, d.sz = CB_DART_LEN, d.rgb = 0xa8acb0, d.rgb2 = 0x55585c;
                        debris_add(d);
                        dart_held = false;
                    } else {
                        float cosang = 0;
                        float mid[3] = {D.m[0][3], D.m[1][3], D.m[2][3]};
                        for (int r = 0; r < 3; r++) cosang += D.m[r][2] * G.m[r][2];
                        if (cocked && !dart_on) {
                            float dd = sqrtf((mid[0] - place[0]) * (mid[0] - place[0]) + (mid[1] - place[1]) * (mid[1] - place[1]) +
                                             (mid[2] - place[2]) * (mid[2] - place[2]));
                            if (dd < 0.06f && cosang > 0.8f) {
                                // (the game's own reload, Square: a dart only counted in - weapon_mag_in - is not shot
                                // by the game, measured 30/11 on save 20261130_194303)
                                dart_on = true, dart_held = false, g_reload_seq_vr++;
                                haptic_pulse(sess, oh, 0.6f, 0.05f), haptic_pulse(sess, gh, 0.4f, 0.05f);
                                logf("crossbow: dart laid on the track (%.0f mm off, %.0f deg)", dd * 1000, acosf(std::min(1.0f, cosang)) * 57.3f);
                            }
                        }
                        if (dart_held) dart_look(D);
                    }
                }
                // the grab zones (PSXVR_GRAB_ZONES=1, as the magazines'): green the windlass's knob (while it can be
                // turned), blue the quiver, red where the dart is laid (cocked, no dart, one in the hand), yellow the
                // pistol grip (not held)
                {
                    static const bool zones_on = getenv("PSXVR_GRAB_ZONES") && atoi(getenv("PSXVR_GRAB_ZONES")) == 1;
                    if (zones_on && usable) {
                        if (!cocked && !springing) wire_box(frame_boxes, knob, KNOB_R, 0x30d040, G);
                        if (quiver) wire_box(frame_boxes, belt, QUIVER_R, 0x3070ff, mat_identity());
                        if (!xb_rear_vr) wire_box(frame_boxes, rear_p, REAR_R, 0xe0c020, G);
                        if (cocked && !dart_on && dart_held) wire_box(frame_boxes, place, 0.06f, 0xe03030, G);
                    }
                }
                // the rear sight's sliding crosspiece (30/11: set by hand - with PSXVR_SIGHT_TUNE=1 the right stick up / down
                // moves it, 2 cm/s, between the uprights; each new height logged and written to work/sight_tune.txt)
                static float sight_y = CB_SIGHT_Y;
                {
                    static const bool tune = getenv("PSXVR_SIGHT_TUNE") && atoi(getenv("PSXVR_SIGHT_TUNE")) == 1;
                    static bool moved = false;
                    sight_tune_vr = tune && usable;
                    float sy = sight_tune_vr ? stick_turn[1] : 0.0f;
                    if (fabsf(sy) > 0.2f) {
                        sight_y = std::max(CB_SIGHT_LO, std::min(CB_SIGHT_HI, sight_y + sy * 0.02f * std::min(dt, 0.05f)));
                        moved = true;
                    } else if (moved) {
                        moved = false;
                        float px = 1665.0f - sight_y / 0.00065f;
                        logf("sight: crosspiece middle y %.4f m (photo y %.1f), %+.1f mm from the set one", sight_y, px, (sight_y - CB_SIGHT_Y) * 1000);
                        if (FILE *f = fopen("work/sight_tune.txt", "w")) fprintf(f, "%.5f %.1f\n", sight_y, px), fclose(f);
                    }
                }
                if (in_3d_now) {
                    gbox(0, sight_y, CB_SIGHT_Z, 0.013f, 0.0052f, 0.0045f, 0x2e2f30);
                    // the bridging piece (2 7/8 in, its two pillars, the cords from the bundles to them), the claw behind
                    // it on the rack's front, the rack (its teeth on top) back through the lock
                    const float cz = CB_CARRIER_FWD + travel * car_p, by = CB_DART_Y;
                    gbox(0, by, cz, 0.066f, 0.007f, 0.009f, 0x3a3c40);
                    for (float sd : {-1.0f, 1.0f}) {
                        gbox(sd * 0.033f, by + 0.002f, cz, 0.007f, 0.030f, 0.007f, 0x2c2e30);
                        gbox(sd * 0.033f, by, cz, 0.016f, 0.008f, 0.016f, 0x3a3c40);
                        for (int k = 0; k < 7; k++) {
                            float a[3] = {sd * CB_BUNDLE_X, 0.062f + 0.010f * k, CB_BUNDLE_Z}, b[3] = {sd * 0.034f, by - 0.010f + 0.0035f * k, cz};
                            seg(G, a, b, 0.0024f, 0xc8b88e);
                        }
                    }
                    gbox(0, by + 0.012f, cz + 0.012f, 0.012f, 0.007f, 0.018f, 0x2c2e30);  // the claw's hook over the bridge
                    gbox(0, 0.0875f, cz + 0.0325f, 0.033f, 0.033f, 0.025f, 0x3a3c40);     // the claw
                    const float RL = 0.289f, rz0 = cz + 0.045f;
                    gbox(0, 0.0714f, rz0 + RL / 2, 0.012f, 0.0068f, RL, 0x2a2b2d);
                    for (float z = rz0 + 0.006f; z < rz0 + RL; z += 0.010f) gbox(0, 0.0757f, z, 0.012f, 0.0024f, 0.004f, 0x4a4c4e);
                    // the windlass's handle: the arm from the axle, the knob's shaft out to the right, the knob
                    float ax[3] = {CB_CRANK_X, CB_CRANK_Y, CB_CRANK_Z},
                          ae[3] = {CB_CRANK_X, CB_CRANK_Y + CB_CRANK_ARM * sinf(crank_a), CB_CRANK_Z + CB_CRANK_ARM * cosf(crank_a)};
                    seg(G, ax, ae, 0.008f, 0x2a2b2d);
                    float ks[3] = {ae[0] + 0.026f, ae[1], ae[2]};
                    seg(G, ae, ks, 0.008f, 0x2a2b2d);
                    gbox(ae[0] + 0.036f, ae[1], ae[2], 0.020f, 0.036f, 0.036f, 0x1c1d1e);
                    gbox(ae[0] + 0.036f, ae[1], ae[2], 0.016f, 0.042f, 0.026f, 0x1c1d1e);
                    gbox(ae[0] + 0.036f, ae[1], ae[2], 0.016f, 0.026f, 0.042f, 0x1c1d1e);
                    if (dart_on && cocked) dart_look(mul(G, mat_translate(0, by, CB_CARRIER_BACK - 0.005f - CB_DART_LEN / 2)));
                }
                if (grab || dart_held) reload_hand_busy_vr = true;
                xb_rear_pose = G;
            } else {
                grab = dart_held = xb_rear_vr = false;
            }
            xb_not_ready_vr = xb_manual_vr && !(cocked && dart_on);
        }
        // The Panzerfaust's manual reload (1 Dec, asked). It is used once and thrown away: fired, the hand holds its tube
        // alone (weapons::panzerfaust_empty); the weapon hand brought back over its shoulder (18 cm round a point 15 cm
        // out to its side, 12 cm behind and 5 cm under the eyes) lets the empty tube fall and comes back with a new one -
        // the game's reload (Square). Not ready, it does not fire. Reloaded by the game (the VR option), the tube alone
        // is shown from the shot until the game has the next one.
        {
            static bool empty = false, swapped = false;
            static int last_w = -1, prev_mag = -1;
            static unsigned epoch_seen = 0;
            static float bfx = 0, bfz = -1;
            const bool pf = held_weapon == game::WPN_PANZERFAUST && !emu_mounted;
            pf_manual_vr = pf && opt.manual_reload;
            if (reload_epoch_vr != epoch_seen) epoch_seen = reload_epoch_vr, last_w = -1;  // (a save loaded)
            if (held_weapon != last_w) last_w = held_weapon, empty = eo_mag <= 0, swapped = false, prev_mag = eo_mag;
            if (pf) {
                if (prev_mag > 0 && eo_mag <= 0) empty = true, swapped = false;  // the shot
                if (eo_mag > 0) empty = false, swapped = false;                  // the game has the next one
                prev_mag = eo_mag;
                float fx = -head_mat.m[0][2], fz = -head_mat.m[2][2], fl = sqrtf(fx * fx + fz * fz);
                if (fl > 0.2f) {
                    float k = std::min(1.0f, dt * 2.5f);
                    bfx += (fx / fl - bfx) * k, bfz += (fz / fl - bfz) * k;
                    float l = sqrtf(bfx * bfx + bfz * bfz);
                    if (l > 1e-3f) bfx /= l, bfz /= l;
                }
                const bool usable = pf_manual_vr && in_3d_now && emu_in_control && !cine_on && !vr_menu_open && hands[ph].valid;
                if (usable && empty && !swapped && eo_reserve > 0) {
                    const float side = ph == 1 ? 1.0f : -1.0f, rx = -bfz, rz = bfx, R = 0.18f;
                    float back[3] = {head_mat.m[0][3] + rx * side * 0.15f - bfx * 0.12f, head_mat.m[1][3] - 0.05f,
                                     head_mat.m[2][3] + rz * side * 0.15f - bfz * 0.12f};
                    float d = 0;
                    for (int r = 0; r < 3; r++) d += (hands[ph].grip.m[r][3] - back[r]) * (hands[ph].grip.m[r][3] - back[r]);
                    static const bool zones_on = getenv("PSXVR_GRAB_ZONES") && atoi(getenv("PSXVR_GRAB_ZONES")) == 1;
                    if (zones_on) wire_box(frame_boxes, back, R, 0x3070ff, mat_identity());
                    if (sqrtf(d) < R) {
                        // the empty tube falls from where it is held (its middle: 15 cm behind the fist, 4 cm over it)
                        Mat4 G = vrhands::model_frame(hands[ph]);
                        Debris dd = {};
                        dd.rot = G;
                        for (int r = 0; r < 3; r++)
                            dd.p[r] = G.m[r][3] + G.m[r][1] * 0.040f + G.m[r][2] * 0.15f, dd.rot.m[r][3] = 0, dd.v[r] = 0;
                        dd.v[1] = -0.3f, dd.ax[0] = 1, dd.w = 1.0f, dd.life = 6.0f;
                        dd.sx = 0.048f, dd.sy = 0.048f, dd.sz = 0.80f, dd.rgb = 0x707a46;
                        debris_add(dd);
                        swapped = true, g_reload_seq_vr++;
                        haptic_pulse(sess, ph, 0.8f, 0.08f);
                        logf("panzerfaust: the empty tube dropped, a new one taken from the back");
                    }
                }
                game::set_panzerfaust_empty(empty && !swapped);
            } else {
                game::set_panzerfaust_empty(false);
            }
            pf_not_ready_vr = pf_manual_vr && empty && !swapped;
        }
        // The Winchester's manual reload (3 Dec, asked): as the real one, its tube loaded a shell at a time through the
        // loading port under the receiver. The free hand takes a shell from the pouch at its hip (10 cm), brings it under
        // the port (6 cm round a point under it, 11 cm ahead of the fist) and pushes it 3.5 cm forward: one round from the
        // reserve into the tube (game::weapon_mag_in, as a magazine put back - the game fires those: measured 3 Dec on
        // the Sten's save 20261126_215335; the HUD's text rewritten with it), up to 8, the game's full tube. The pump as
        // before.
        {
            static bool shell_held = false, engaged = false;
            static float push_z0 = 0;
            static int full = 8, last_w = -1;  // (the game's tube holds 8: 3 Dec, the user - and its table, below)
            static float prev_sq = 0, bfx = 0, bfz = -1;
            const bool wn = held_weapon == game::WPN_WINCHESTER && !emu_mounted;
            if (wn) if (int n = game::weapon_capacity(game::WPN_WINCHESTER)) full = n;  // (the game's own value)
            wn_manual_vr = wn && opt.manual_reload;
            if (held_weapon != last_w) last_w = held_weapon, shell_held = engaged = false;
            const int oh = 1 - ph;
            const bool usable = wn_manual_vr && in_3d_now && emu_in_control && !cine_on && !vr_menu_open && hands[ph].valid &&
                                hands[oh].valid;
            if (wn) {
                float fx = -head_mat.m[0][2], fz = -head_mat.m[2][2], fl = sqrtf(fx * fx + fz * fz);
                if (fl > 0.2f) {
                    float k = std::min(1.0f, dt * 2.5f);
                    bfx += (fx / fl - bfx) * k, bfz += (fz / fl - bfz) * k;
                    float l = sqrtf(bfx * bfx + bfz * bfz);
                    if (l > 1e-3f) bfx /= l, bfz /= l;
                }
            }
            // a 12-gauge shell (S: its middle, its length along S's z, the brass head at +z): a round red body with a
            // round tip, the brass head with its rim (3 Dec, asked: round, not the prisms' star)
            auto shell_look = [&](const Mat4 &S) {
                frame_boxes.push_back({mul(S, mat_translate(0, 0, -0.006f)), 0.0185f, 0.0185f, 0.058f, 0x9a2a20, 2});
                frame_boxes.push_back({mul(S, mat_translate(0, 0, 0.0285f)), 0.0190f, 0.0190f, 0.013f, 0xb08a3a, 1});
                frame_boxes.push_back({mul(S, mat_translate(0, 0, 0.0345f)), 0.0210f, 0.0210f, 0.0016f, 0xb08a3a, 1});
            };
            if (usable) {
                const Mat4 G = vrhands::model_frame(hands[ph]);
                const float side = ph == 1 ? -1.0f : 1.0f, rx = -bfz, rz = bfx;  // (the free hand's hip)
                float pouch[3] = {head_mat.m[0][3] + rx * side * 0.17f + bfx * 0.06f, head_mat.m[1][3] - 0.62f,
                                  head_mat.m[2][3] + rz * side * 0.17f + bfz * 0.06f};
                float port[3];
                // (the port's middle, x 521, 1.5 cm under the receiver's floor: the hand holding the shell under it)
                const float pz = -(521.0f - 390.0f) / 1180.0f, py = -(82.0f - 95.0f) / 1180.0f - 0.015f;
                for (int r = 0; r < 3; r++) port[r] = G.m[r][1] * py + G.m[r][2] * pz + G.m[r][3];
                float g[3] = {hands[oh].grip.m[0][3], hands[oh].grip.m[1][3], hands[oh].grip.m[2][3]};
                auto dist = [&](const float *q) {
                    return sqrtf((g[0] - q[0]) * (g[0] - q[0]) + (g[1] - q[1]) * (g[1] - q[1]) + (g[2] - q[2]) * (g[2] - q[2]));
                };
                const float sq = hands[oh].squeeze;
                const bool room = eo_mag < full && eo_reserve > 0;
                // the pouch on the belt with a few shells standing in it
                Mat4 Q = mat_identity();  // X the body's right, Y up, Z back
                Q.m[0][0] = rx, Q.m[2][0] = rz, Q.m[0][2] = -bfx, Q.m[2][2] = -bfz;
                for (int r = 0; r < 3; r++) Q.m[r][3] = pouch[r];
                if (eo_reserve > 0) {
                    frame_boxes.push_back({Q, 0.060f, 0.055f, 0.030f, 0x3a2a1c});
                    Mat4 up = mat_identity();  // (standing: the shell's length up, its head on top)
                    up.m[1][1] = 0, up.m[2][1] = -1, up.m[1][2] = 1, up.m[2][2] = 0;
                    for (int i = 0; i < std::min(3, eo_reserve); i++)
                        shell_look(mul(Q, mul(mat_translate(-0.020f + 0.020f * i, 0.035f, 0), up)));
                }
                static const bool zones_on = getenv("PSXVR_GRAB_ZONES") && atoi(getenv("PSXVR_GRAB_ZONES")) == 1;
                if (zones_on) {
                    if (!shell_held && room) wire_box(frame_boxes, pouch, 0.10f, 0x3070ff, mat_identity());
                    if (shell_held) wire_box(frame_boxes, port, 0.06f, 0xe03030, G);
                }
                if (!shell_held && room && sq > 0.6f && prev_sq <= 0.6f && !rifle_two && dist(pouch) < 0.10f)
                    shell_held = true, haptic_pulse(sess, oh, 0.3f, 0.03f);
                if (shell_held) {
                    // (3 Dec, the user: put in from below and pushed forward) under the port (6 cm) it goes into it, lying
                    // along the gun; pushed forward 3.5 cm along the gun it slides into the tube; the hand drawn away
                    // (10 cm) it comes out again
                    float along = 0;
                    for (int r = 0; r < 3; r++) along += (g[r] - G.m[r][3]) * G.m[r][2];
                    if (!engaged && dist(port) < 0.06f) engaged = true, push_z0 = along, haptic_pulse(sess, oh, 0.2f, 0.02f);
                    if (engaged && dist(port) > 0.10f) engaged = false;
                    const float zf = -(567.0f - 390.0f) / 1180.0f, zb = -(475.0f - 390.0f) / 1180.0f;  // the port's ends
                    Mat4 D = G;
                    if (engaged) {  // in the port: its middle at the hand's place along it, its tip forward
                        float zc = std::max(zf + 0.030f, std::min(zb - 0.005f, along));
                        for (int r = 0; r < 3; r++) D.m[r][3] = G.m[r][1] * (-(76.0f - 95.0f) / 1180.0f) + G.m[r][2] * zc + G.m[r][3];
                    } else {        // in the fist, pointing along the gun (its brass head back)
                        for (int r = 0; r < 3; r++) D.m[r][3] = g[r];
                    }
                    shell_look(D);
                    if (sq < 0.3f) {
                        shell_held = engaged = false;  // (let go before it is in: back in the pouch)
                    } else if (engaged && along < push_z0 - 0.035f) {
                        shell_held = engaged = false, g_mag_back_seq_vr++, g_mag_back_rounds_vr = 1;
                        haptic_pulse(sess, oh, 0.5f, 0.04f), haptic_pulse(sess, ph, 0.3f, 0.03f);
                        logf("winchester: a shell pushed in (%d -> %d of %d)", eo_mag, eo_mag + 1, full);
                    }
                }
                if (shell_held) reload_hand_busy_vr = true;
            } else {
                shell_held = engaged = false;
            }
            prev_sq = hands[1 - ph].valid ? hands[1 - ph].squeeze : 0;
        }
        sten_shown_ok = hands[ph].valid && held_weapon != 0;
        if (sten_shown_ok) sten_shown = vrhands::model_frame(hands[ph]);
        aim_on = false;
        aim_pt_on = false;
        aim_org_on = false;
        head_game_on = false;
        if (hands[ph].valid) {
            Mat4 mz = held_weapon ? vrhands::pistol_muzzle(hands[ph]) : hands[ph].aim;
            float o[3] = {mz.m[0][3], mz.m[1][3], mz.m[2][3]}, d[3] = {-mz.m[0][2], -mz.m[1][2], -mz.m[2][2]};
            aim_yaw = wrap_pi(atan2f(d[0], -d[2]) - world_yaw);
            if (aim_yaw < 0) aim_yaw += 6.2831853f;
            aim_pitch = asinf(std::max(-1.0f, std::min(1.0f, d[1])));
            aim_on = in_3d_now;
            if (in_3d_now) {
                Mat4 inv = mat_rigid_inverse(scene_to_local);
                float so[3], sd[3];
                for (int r = 0; r < 3; r++) {
                    so[r] = inv.m[r][0] * o[0] + inv.m[r][1] * o[1] + inv.m[r][2] * o[2] + inv.m[r][3];
                    sd[r] = inv.m[r][0] * d[0] + inv.m[r][1] * d[1] + inv.m[r][2] * d[2];
                }
                float t = 0;
                bool hit = scene::raycast(so, sd, t) && t < 60;
                aim_dist = hit ? t : 30;
                // The game fires from its own gun's muzzle (right of and below its eye), not from the hand: the shot is
                // aimed at the point the ray hits, so it lands where the dot is (no parallax). Scene space -> game world:
                // undo the frame's pitch, then its heading h (forward (sin h, cos h), right (cos h, -sin h), y down),
                // from the frame's eye (camera units = world x 2).
                auto to_game = [&](const float sp[3], float out[3]) {
                    Mat4 px = mat_rot_x(frame_pitch);
                    float v[3];
                    for (int r = 0; r < 3; r++) v[r] = px.m[r][0] * sp[0] + px.m[r][1] * sp[1] + px.m[r][2] * sp[2];
                    float h = frame_abs_yaw, U = scene::UNITS_PER_METER;
                    float fx = sinf(h), fz = cosf(h), rx = cosf(h), rz = -sinf(h);
                    out[0] = (aim_frame.game_cam[0] + (rx * v[0] - fx * v[2]) * U) * 0.5f;
                    out[1] = (aim_frame.game_cam[1] - v[1] * U) * 0.5f;
                    out[2] = (aim_frame.game_cam[4] + (rz * v[0] - fz * v[2]) * U) * 0.5f;
                };
                if (hit && frame_abs_valid) {
                    float sp[3] = {so[0] + sd[0] * t, so[1] + sd[1] * t, so[2] + sd[2] * t};
                    to_game(sp, aim_pt);
                    aim_pt_on = true;
                }
                // the muzzle in the game world too: the game's bullet starts 3-5 m ahead of its eye along the view,
                // and is put on the hand's line (game::set_aim_origin)
                aim_org_on = frame_abs_valid;
                if (aim_org_on) to_game(so, aim_org);
                // the head too: on a fixed gun the player's body is kept there (game::set_mounted_body)
                if (frame_abs_valid) {
                    float hl[3] = {head_mat.m[0][3], head_mat.m[1][3], head_mat.m[2][3]}, sh[3];
                    for (int r = 0; r < 3; r++)
                        sh[r] = inv.m[r][0] * hl[0] + inv.m[r][1] * hl[1] + inv.m[r][2] * hl[2] + inv.m[r][3];
                    to_game(sh, head_game);
                    head_game_on = true;
                    // (4 Dec) on a gun: from its pivot in the same frame - on a vehicle the frame is behind the game by
                    // a few frames (up to a metre at speed); the game puts the body at its pivot now plus that
                    head_game_rel = emu_mounted && aim_frame.game_cam[11];
                    if (head_game_rel) head_game[0] -= aim_frame.game_cam[8] * 0.5f, head_game[2] -= aim_frame.game_cam[10] * 0.5f;
                }
                hands[ph].ray_dot = true;
                hands[ph].ray_len = aim_dist;
            }
        }
        // Fixed machine gun: a lever on its pedestal. The hands hold its back: the barrel points from the hands through
        // the pivot (hands to the right -> barrel to the left), hands lower -> barrel higher (from the height the hands
        // had when the player got on it: level there). The pivot is the gun's position in the game, brought into the
        // room through the last drawn frame (the world is held still in the room while on the gun, below). Either
        // trigger fires.
        bool mg_on = false;
        float mg_yaw = 0, mg_pitch = 0, trig = hands[ph].valid ? hands[ph].trigger : 0.0f;
        // (the Big Joe 5: held by the other hand at its fore grip, fired by the weapon hand's trigger only while that hand
        // holds its pistol grip - 30/11, asked)
        if (held_weapon == game::WPN_CROSSBOW && !xb_auto) trig = xb_rear_vr && hands[1 - ph].valid ? hands[1 - ph].trigger : 0.0f;
        {
            static bool was_mounted = false;
            static float rest_y = 0;
            float hm[3] = {0, 0, 0};
            int nh = 0;
            for (int h = 0; h < 2; h++)
                if (hands[h].valid) {
                    for (int r = 0; r < 3; r++) hm[r] += hands[h].grip.m[r][3];
                    trig = std::max(trig, hands[h].trigger);
                    nh++;
                }
            if (nh) for (int r = 0; r < 3; r++) hm[r] /= nh;
            if (emu_mounted && !was_mounted) rest_y = nh ? hm[1] : head_mat.m[1][3] - 0.35f;
            // (5 Dec: the hands on the yellow cubes - the gun level with them there, 25 cm over the pivot; on it by X the
            // hands were elsewhere when getting on)
            // (6 Dec, asked: the fixed guns' cubes 1.5 times their size lower - 18 cm: 7 cm over the pivot; the sidecar's
            // stay at 25 cm)
            const float handle_up = eo_gun_vehicle ? 0.250f : 0.250f - 1.5f * 0.12f;
            if (emu_mounted && gun_local_ok) rest_y = gun_local[1] + handle_up;
            was_mounted = emu_mounted;
            // The gun's pivot in the room (on it or near it): game world -> the frame's camera (heading h: forward
            // (sin h, cos h), right (cos h, -sin h); camera units = world x 2, y down) -> LOCAL
            gun_local_ok = false;
            if (eo_gun_near && frame_abs_valid && in_3d_now) {
                float h = frame_abs_yaw, U = scene::UNITS_PER_METER;
                // (on a gun: its pivot as the drawn frame was built - on a vehicle the emulation's latest is ahead of
                // the picture by the frames in between, up to a metre at speed)
                const bool fp = emu_mounted && aim_frame.game_cam[11];
                float gx = (fp ? aim_frame.game_cam[8] : 2.0f * eo_gun[0]) - aim_frame.game_cam[0];
                float gz = (fp ? aim_frame.game_cam[10] : 2.0f * eo_gun[2]) - aim_frame.game_cam[4];
                float gy = (fp ? aim_frame.game_cam[9] : 2.0f * eo_gun[1]) - aim_frame.game_cam[1];
                float v0 = (cosf(h) * gx - sinf(h) * gz) / U, v2 = -(sinf(h) * gx + cosf(h) * gz) / U;
                Mat4 cl = mul(scene_to_local, mat_rot_x(-frame_pitch));
                gun_local[0] = cl.m[0][0] * v0 + cl.m[0][2] * v2 + cl.m[0][3];
                gun_local[2] = cl.m[2][0] * v0 + cl.m[2][2] * v2 + cl.m[2][3];
                gun_local[1] = cl.m[1][3] - gy / U;
                gun_local_ok = true;
                // its barrel's way: the same turn, without the move
                float fx = sinf(eo_gun_heading), fz = cosf(eo_gun_heading);
                float f0 = cosf(h) * fx - sinf(h) * fz, f2 = -(sinf(h) * fx + cosf(h) * fz);
                float lx = cl.m[0][0] * f0 + cl.m[0][2] * f2, lz = cl.m[2][0] * f0 + cl.m[2][2] * f2, ll = sqrtf(lx * lx + lz * lz);
                if (ll > 1e-4f) gun_fwd[0] = lx / ll, gun_fwd[1] = 0, gun_fwd[2] = lz / ll;
            }
            // Taken and left with the hands, no button: both hands squeezed on its back (each within 0.8 m of the
            // pivot across, from 0.6 m below to 0.4 m above it) send Square until the game puts the player on it
            // (again every 1.5 s while it does not); both hands open for 0.4 s on the gun send Square (off).
            {
                static clk::time_point grab_t{}, open_t{};
                auto now = clk::now();
                bool both = hands[0].valid && hands[1].valid && hands[0].squeeze > 0.6f && hands[1].squeeze > 0.6f;
                // (5 Dec, asked: the hold where the yellow cubes are - each hand within 12 cm of its own: the left the
                // left one, the right the right one; it was anywhere within 0.8 m of the pivot)
                bool on_handles = both && gun_local_ok;
                // the handles behind the pivot: the sidecar's 14.4 cm, the fixed guns' much further back (5 Dec, asked:
                // save 20261205_180548 - the sidecar's place there was too far forward); PSXVR_MG_BACK=m to try
                static const float fixed_back = getenv("PSXVR_MG_BACK") ? (float)atof(getenv("PSXVR_MG_BACK")) : 0.60f;  // (0.40, then 1 m, then 40 cm forward: asked)
                const float handle_back = eo_gun_vehicle ? 0.144f : fixed_back;
                for (int h = 0; h < 2 && on_handles; h++) {
                    const float side = h == 0 ? -1.0f : 1.0f, rgt[3] = {-gun_fwd[2], 0, gun_fwd[0]};
                    float d2 = 0;
                    for (int r = 0; r < 3; r++) {
                        float c = gun_local[r] - gun_fwd[r] * handle_back + rgt[r] * 0.116f * side + (r == 1 ? handle_up : 0.0f);
                        d2 += (hands[h].grip.m[r][3] - c) * (hands[h].grip.m[r][3] - c);
                    }
                    if (d2 > 0.12f * 0.12f) on_handles = false;
                }
                mg_on_handles = on_handles;
                // Where to put the hands (26/11: the guns differ, it was not clear where to hold them): two small yellow
                // wire cubes at the back, behind the pivot along the barrel, either side, at the pivot's height - only a
                // guide (the zone above stays as it is, it holds them); shown while the gun can be taken, not while on
                // it. PSXVR_MG_GUIDE=back,side,height,size (m) to try other places.
                // (5 Dec, asked: on it by X too - seated, the hands go there to aim it; they turn with the gun)
                // (5 Dec, asked: hidden while the hands hold the handles, back when they let go - only the look)
                if (gun_local_ok && (!emu_mounted || mg_by_action) && !on_handles && emu_in_control && !cine_on && !vr_menu_open) {
                    static float gb = 0.35f, gs = 0.15f, gh = 0.0f, gz = 0.12f;
                    static bool read_env = false;
                    if (!read_env) {
                        read_env = true;
                        if (const char *e = getenv("PSXVR_MG_GUIDE")) sscanf(e, "%f,%f,%f,%f", &gb, &gs, &gh, &gz);
                    }
                    Mat4 Z = mat_identity();
                    float rgt[3] = {-gun_fwd[2], 0, gun_fwd[0]};
                    for (int r = 0; r < 3; r++) Z.m[r][0] = rgt[r], Z.m[r][1] = r == 1 ? 1.0f : 0.0f, Z.m[r][2] = -gun_fwd[r];
                    const float T = 0.006f, w = gz * 0.5f;
                    const unsigned YEL = 0xffd21e;
                    // (5 Dec, the user's hands on the handles - save 20261205_001532, the sidecar's gun: the left 27.7 cm behind
                    // the pivot, 3.9 cm to its left, 26.5 cm over it; the right 25 cm behind, 19.3 cm to its right, 23.6
                    // cm over it - made even either side, asked: 26.4 cm behind, 11.6 cm to each side (their spread), 25
                    // cm over; PSXVR_MG_GUIDE still puts them as before)
                    static const bool guide_env = getenv("PSXVR_MG_GUIDE") != nullptr;
                    // (moved forward by their size, 12 cm: 14.4 cm behind - 5 Dec, asked)
                    const float hb[2] = {handle_back, handle_back}, hs[2] = {-0.116f, 0.116f}, hh[2] = {handle_up, handle_up};
                    for (int side = -1; side <= 1; side += 2) {
                        Mat4 C = Z;
                        const int k = side > 0;
                        const float b_ = guide_env ? gb : hb[k], s_ = guide_env ? gs * side : hs[k], h_ = guide_env ? gh : hh[k];
                        for (int r = 0; r < 3; r++)
                            C.m[r][3] = gun_local[r] - gun_fwd[r] * b_ + rgt[r] * s_ + (r == 1 ? h_ : 0.0f);
                        for (int i = -1; i <= 1; i += 2)
                            for (int j = -1; j <= 1; j += 2) {
                                frame_boxes.push_back({mul(C, mat_translate(0, i * w, j * w)), gz + T, T, T, YEL});
                                frame_boxes.push_back({mul(C, mat_translate(i * w, j * w, 0)), T, T, gz + T, YEL});
                                frame_boxes.push_back({mul(C, mat_translate(i * w, 0, j * w)), T, gz + T, T, YEL});
                            }
                    }
                }
                mg_grab = false;
                // (5 Dec: off the gun - the game put the player down at the end of the sidecar's ride - with the hands
                // still squeezed on its handles, the hands' Square went again and again, putting the player back on it /
                // spoiling the recentring after the ride: once off, the handles are taken again only after both hands
                // have let go)
                static bool let_go_first = false;
                {
                    static bool was_m = false;
                    if (was_m && !emu_mounted) let_go_first = true;
                    was_m = emu_mounted;
                    bool none = !(hands[0].valid && hands[0].squeeze > 0.3f) && !(hands[1].valid && hands[1].squeeze > 0.3f);
                    if (none) let_go_first = false;
                }
                if (!emu_mounted && on_handles && !let_go_first && emu_in_control && !cine_on) {
                    if (grab_t == clk::time_point{} || now - grab_t > std::chrono::milliseconds(1500)) grab_t = now;
                    mg_grab = now - grab_t < std::chrono::milliseconds(300);
                } else if (!on_handles) {
                    grab_t = clk::time_point{};
                }
                // got off as soon as both grips are let go (60 ms against a flickering grip sensor; the game puts the
                // player off 3-5 frames after Square): it waited 0.4 s, by then the player had stepped away and it
                // seemed to let go only on walking away
                bool open = !(hands[0].valid && hands[0].squeeze > 0.3f) && !(hands[1].valid && hands[1].squeeze > 0.3f);
                if (!emu_mounted || !open) open_t = now;
                mg_release = emu_mounted && now - open_t > std::chrono::milliseconds(60) &&
                             now - open_t < std::chrono::milliseconds(360);
                // (4 Dec, asked) Got on by the action button too: X within 2 m of a gun's pivot sends Square (the game puts
                // the player on it); on it so, the player sits at the gunner's place (seated, below) and letting go of
                // the grips does not get off: X again does
                {
                    static clk::time_point x_on{}, x_off{};
                    static bool was_on = false;
                    float hx = head_mat.m[0][3] - gun_local[0], hz = head_mat.m[2][3] - gun_local[2];
                    bool by_gun = gun_local_ok && hx * hx + hz * hz < 2.0f * 2.0f;
                    if (pressed[B_X] && !vr_menu_open && emu_in_control && !cine_on) {
                        if (!emu_mounted && by_gun) x_on = now, logf("mg: X by the gun - getting on");
                        else if (emu_mounted && mg_by_action) x_off = now, logf("mg: X on the gun - getting off");
                    }
                    if (!emu_mounted && now - x_on < std::chrono::milliseconds(300)) mg_grab = true;
                    if (emu_mounted && !was_on && now - x_on < std::chrono::milliseconds(2000)) mg_by_action = true;
                    if (!emu_mounted) mg_by_action = false;
                    if (mg_by_action) mg_release = emu_mounted && now - x_off < std::chrono::milliseconds(300);
                    was_on = emu_mounted;
                }
                // in the log: when the grips were let go, when Square went, when the game put the player off (the
                // release's timing in the headset)
                {
                    static bool was_open = false, was_rel = false, was_m = false;
                    static clk::time_point t_open{};
                    auto ms = [&](clk::time_point t) { return (long)std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count(); };
                    if (emu_mounted && open && !was_open) {
                        t_open = now;
                        logf("mg release: both grips open (squeeze %.2f / %.2f)", hands[0].valid ? hands[0].squeeze : -1.0f,
                             hands[1].valid ? hands[1].squeeze : -1.0f);
                    }
                    if (emu_mounted && !open && was_open) logf("mg release: a grip closed again after %ld ms", ms(t_open));
                    if (mg_release && !was_rel) logf("mg release: Square sent %ld ms after the grips opened", ms(t_open));
                    if (was_m && !emu_mounted) logf("mg release: off the gun %ld ms after the grips opened", ms(t_open));
                    if (!was_m && emu_mounted) logf("mg grab: on the gun");
                    was_open = emu_mounted && open, was_rel = mg_release, was_m = emu_mounted;
                }
            }
            // On a gun the player stays put relative to it (4 Dec, the user: on the sidecar the place was wrong - the
            // world was moved by the pivot's moves but turned round the eye, so in the curves the player drifted): its
            // pivot is kept at one place in the room, whatever the vehicle does (the world still turns with it, below
            // in the frame's capture) - where the hands took it (by the handles), or 57 cm ahead of the head along the
            // barrel (on it by X: the game's own gunner's place, 86 units behind the pivot, save 20261204_215255), 0.4 s
            // after getting on, the head's own moves then given to it too (seated: rising, crouching, leaning leave the
            // view at the gunner's place; the height as before: the gunner's eye 40 cm over the pivot)
            {
                static bool pinned = false;
                static clk::time_point on_t{};
                // the gun's way at rest, before getting on it (the vehicle's: by X the hands turn the gun at once)
                static float rest_fwd[2] = {0, -1};
                if (gun_local_ok && !emu_mounted) rest_fwd[0] = gun_fwd[0], rest_fwd[1] = gun_fwd[2];
                static float G0[3] = {0, 0, 0}, head0[3] = {0, 0, 0}, head_prev[3] = {0, 0, 0};
                static bool was = false;
                float head[3] = {head_mat.m[0][3], head_mat.m[1][3], head_mat.m[2][3]};
                const bool on = emu_mounted && gun_local_ok && frame_abs_valid;
                if (on && !was) on_t = clk::now();
                if (!on) pinned = false;
                if (on && !pinned) {
                    if (!mg_by_action) {
                        for (int r = 0; r < 3; r++) G0[r] = gun_local[r], head0[r] = head[r];
                        pinned = true;
                        logf("mg: the gun held where the hands took it");
                    } else if (clk::now() - on_t > std::chrono::milliseconds(400)) {
                        // (5 Dec, from the user's place on it by the handles - save 20261205_000714, after a left turn:
                        // the head 0.44 m behind the pivot along the vehicle, 6 mm to its side - along the gun's way at
                        // rest: the gun's own way then was the hands' (anywhere), the place came out wrong)
                        // (5 Dec, asked: a little further back and higher - 52 cm behind the pivot, the eye 48 cm over it)
                        G0[0] = head[0] + rest_fwd[0] * 0.52f, G0[2] = head[2] + rest_fwd[1] * 0.52f;
                        pos_ref[1] += head[1] - (gun_local[1] + 0.53f);  // (5 Dec: 5 cm higher again, asked)
                        for (int r = 0; r < 3; r++) head0[r] = head_prev[r] = head[r];
                        pinned = true;
                        logf("mg: seated at the gunner's place");
                    }
                }
                // (the place; the world is moved there right before it is drawn - below. 5 Dec, asked: the head free on
                // it by X too - it was kept at the gunner's place, its own moves given to the world)
                if (pinned) mg_pin_at[0] = G0[0], mg_pin_at[2] = G0[2];
                (void)head0;
                for (int r = 0; r < 3; r++) head_prev[r] = head[r];
                mg_pinned = pinned;
                // At the end of a ride (5 Dec, asked): off a gun that went over 2 m while on it (a vehicle's), 0.5 s
                // after getting off (the game has put the player down beside it) the view is recentred - the eye at
                // the head, as the right stick held down does
                {
                    static float start[3] = {0, 0, 0}, went = 0;
                    static bool ride = false;
                    static clk::time_point off_t{};
                    if (on && !was) for (int r = 0; r < 3; r++) start[r] = (float)aim_frame.game_cam[8 + r], went = 0;
                    if (on && aim_frame.game_cam[11]) {
                        float dx = aim_frame.game_cam[8] - start[0], dz = aim_frame.game_cam[10] - start[2];
                        went = std::max(went, sqrtf(dx * dx + dz * dz) / scene::UNITS_PER_METER);
                    }
                    if (!on && was && went > 2.0f) ride = true, off_t = clk::now();
                    // (5 Dec: 0.5 s was too early - the game was still putting the player down: now once its eye has
                    // been still 0.4 s, from 0.8 s after getting off, at the latest 3 s)
                    static float eye_last[2] = {0, 0};
                    static clk::time_point still_t{};
                    {
                        static float ey_last = 0;
                        float ex = (float)aim_frame.game_cam[0], ez = (float)aim_frame.game_cam[4], ey = (float)aim_frame.game_cam[1];
                        float mv = sqrtf((ex - eye_last[0]) * (ex - eye_last[0]) + (ez - eye_last[1]) * (ez - eye_last[1]) +
                                         (ey - ey_last) * (ey - ey_last)) / scene::UNITS_PER_METER;
                        if (mv > 0.02f || !ride) still_t = clk::now();
                        eye_last[0] = ex, eye_last[1] = ez, ey_last = ey;
                    }
                    auto since_off = clk::now() - off_t;
                    bool settled = since_off > std::chrono::milliseconds(800) && clk::now() - still_t > std::chrono::milliseconds(400);
                    if (ride && !emu_mounted && (settled || since_off > std::chrono::milliseconds(3000))) {
                        ride = false;
                        screen_yaw = head_yaw;
                        for (int c = 0; c < 3; c++) pos_ref[c] = head_mat.m[c][3];
                        mg_dy_drop = true;  // (the height still to give back after the gun: not given on top of this)
                        haptic_pulse(sess, 1, 0.3f, 0.05f);
                        logf("mg: off the vehicle's gun after %.0f m - recentred", went);
                    }
                    if (emu_mounted) ride = false;
                }
                was = on;
            }
            // (on it by X: aimed only while the hands hold its handles; let go, it stays where it was)
            if (emu_mounted && nh && frame_abs_valid && (!mg_by_action || mg_on_handles)) {
                // the pivot in the room: game world -> the frame's camera (heading h: forward (sin h, cos h), right
                // (cos h, -sin h), camera units = world x 2) -> LOCAL (scene_to_local without its pitch)
                float h = frame_abs_yaw, U = scene::UNITS_PER_METER;
                const bool fp = aim_frame.game_cam[11] != 0;  // (the pivot as the drawn frame was built: 4 Dec, vehicles)
                float gx = (fp ? aim_frame.game_cam[8] : 2.0f * eo_mg[0]) - aim_frame.game_cam[0];
                float gz = (fp ? aim_frame.game_cam[10] : 2.0f * eo_mg[1]) - aim_frame.game_cam[4];
                float v0 = (cosf(h) * gx - sinf(h) * gz) / U, v2 = -(sinf(h) * gx + cosf(h) * gz) / U;
                Mat4 cl = mul(scene_to_local, mat_rot_x(-frame_pitch));
                float px = cl.m[0][0] * v0 + cl.m[0][2] * v2 + cl.m[0][3], pz = cl.m[2][0] * v0 + cl.m[2][2] * v2 + cl.m[2][3];
                float dx = px - hm[0], dz = pz - hm[2], hd = sqrtf(dx * dx + dz * dz);
                if (hd > 0.05f) {
                    mg_on = true;
                    mg_yaw = wrap_pi(atan2f(dx, -dz) - world_yaw);
                    mg_pitch = atan2f(rest_y - hm[1], std::max(0.3f, hd));
                }
            }
        }
        bool trigger_held = trig_h.step(trig, 0.55f, 0.35f);
        // Winchester 1897: a pump gun. After a shot the trigger does nothing until the slide is worked: with both hands
        // on the gun, the hand on the slide pulled back (the hands at least 6 cm closer) and pushed forward again (4 cm);
        // a pulse in that hand when it is done, and the trigger must be let go and pulled again.
        float slide_back = 0;  // how far the Winchester's slide is drawn back (m)
        {
            static bool pump_needed = false, pulled = false, prev_raw = false;
            static float d_ref = 0, d_rest = 0;  // d_rest: the hands' distance with the slide forward
            static clk::time_point shot_t{};
            bool raw = trigger_held;
            auto now = clk::now();
            if (held_weapon != game::WPN_WINCHESTER || emu_mounted) {
                if (pump_needed) game::weapon_slide(0);  // left half way: forward again
                pump_needed = false;
            } else {
                // the model's slide follows the hand on it only while the gun waits to be pumped (after a shot); at
                // any other time it stays forward, wherever the hands are
                if (!pump_needed || !rifle_two) d_rest = rifle_hands_d;
                float back = rifle_two && pump_needed ? d_rest - rifle_hands_d : 0;
                slide_back = back > 0.01f ? std::min(back, 0.09f) : 0;
                game::weapon_slide(slide_back);
                if (!pump_needed && raw && !prev_raw) {  // this pull fires (held 150 ms for the game to see it)
                    pump_needed = true, pulled = false, d_ref = 0, shot_t = now;
                }
                trigger_held = pump_needed && raw && now - shot_t < std::chrono::milliseconds(150);
                // VR option "one hand is enough": held with one hand, the gun pumps itself 0.45 s after the shot (the
                // pump sound as after a pump by hand); with both hands on it the slide is still worked by hand
                if (!opt.two_hands && !rifle_two && pump_needed && now - shot_t >= std::chrono::milliseconds(450)) {
                    pump_needed = false;
                    g_pump_seq_vr++;
                }
                if (pump_needed && now - shot_t >= std::chrono::milliseconds(150) && rifle_two) {
                    if (!pulled) {
                        d_ref = std::max(d_ref, rifle_hands_d);
                        if (rifle_hands_d < d_ref - 0.06f) pulled = true, d_ref = rifle_hands_d;
                    } else {
                        d_ref = std::min(d_ref, rifle_hands_d);
                        if (rifle_hands_d > d_ref + 0.04f) {
                            pump_needed = false;
                            g_pump_seq_vr++;
                            haptic_pulse(sess, 1 - ph, 0.7f, 0.05f);
                        }
                    }
                }
            }
            prev_raw = raw;
        }
        // The other hand on the long gun, held with both: put on the gun where it holds it (shown in the headset, saves
        // 20261114_085759 / 095402: from the hand at the grip, along the barrel and up from its line), turned as the
        // gun (its aim along the barrel, the controller's own grip offset kept). The Thompson in front of its magazine
        // (13.3 cm, 3.3 cm up); the Winchester on its slide (38.2 cm, on the line), moving back with the slide.
        {
            const int oh = 1 - ph;
            float along = 0, up = 0;
            if (held_weapon == game::WPN_THOMPSON) along = 0.133f, up = 0.033f;
            if (held_weapon == game::WPN_WINCHESTER) along = 0.382f - slide_back;
            if (along > 0 && rifle_two && !emu_mounted && hands[ph].valid && hands[oh].valid && hands[ph].reload <= 0) {
                const Mat4 &A = hands[ph].aim;
                Mat4 na = A;
                for (int r = 0; r < 3; r++)
                    na.m[r][3] = hands[ph].grip.m[r][3] - A.m[r][2] * along + A.m[r][1] * up;
                Mat4 rel = mat_mul(mat_rigid_inverse(hands[oh].aim), hands[oh].grip);  // aim -> grip of that controller
                hands[oh].aim = na;
                hands[oh].grip = mat_mul(na, rel);
                // (the grip's origin goes to the point: the offset is taken back out)
                for (int r = 0; r < 3; r++) {
                    float d = hands[oh].grip.m[r][3] - na.m[r][3];
                    hands[oh].grip.m[r][3] -= d, hands[oh].aim.m[r][3] -= d;
                }
            }
        }
        // The papers: pulling the trigger shows them (the game gets the trigger as always): the folded card turns from
        // the fist to face the player and unfolds hanging below the hand (as the game shows it), in ~0.4 s; it stays
        // shown while the trigger is held, at least 1.5 s.
        {
            static float shown = 0;
            static bool prev = false;
            static clk::time_point last = clk::now(), pull_t{};
            auto now = clk::now();
            float dt = std::min(0.1f, std::chrono::duration<float>(now - last).count());
            last = now;
            bool doc = held_weapon == game::WPN_PAPERS && !emu_mounted;
            if (doc && trigger_held && !prev) pull_t = now;
            prev = doc && trigger_held;
            bool show = doc && (trigger_held || now - pull_t < std::chrono::milliseconds(1500));
            shown = doc ? std::max(0.0f, std::min(1.0f, shown + (show ? dt : -dt) * 2.5f)) : 0;
            game::papers_shown(shown);
            // the press camera in the other hand (27/11: the game's item 7 is the papers and the camera)
            const int oh_doc = 1 - opt.weapon_hand;
            // its trigger takes a photo (the game's R2 + Fire): the bulb flashes, the hand feels the shutter
            static bool cam_prev = false;
            static clk::time_point flash_t{};
            bool cam_trig = doc && hands[oh_doc].valid && hands[oh_doc].trigger > 0.6f && emu_in_control && !vr_menu_open;
            if (cam_trig && !cam_prev) {
                g_photo_seq_vr++, flash_t = now;
                haptic_pulse(sess, oh_doc, 0.5f, 0.04f);
            }
            cam_prev = doc && hands[oh_doc].valid && hands[oh_doc].trigger > 0.3f;
            if (doc && hands[oh_doc].valid && in_3d_now) {
                Mat4 hf = hands[oh_doc].aim;
                for (int r = 0; r < 3; r++) hf.m[r][3] = hands[oh_doc].grip.m[r][3];
                hf = mul(hf, mul(mat_translate(0, 0.050f, 0), mat_rot_x(-0.30f)));  // (5 cm higher, 17 degrees down: 28/11)
                // (lit with the game's white flash: 10 frames after its Fire, 1/3 s from the trigger - measured)
                float lit = flash_t != clk::time_point{} && now - flash_t > std::chrono::milliseconds(320) &&
                                    now - flash_t < std::chrono::milliseconds(470) ? 1.0f : 0.0f;
                vrhands::camera_look(frame_boxes, hf, lit);
                // its screen and lens; held up to the eye (its screen within 15 cm of the eye, facing it): the game's
                // viewfinder (R2 held), its frame drawn on the screen
                vrhands::camera_frames(hf, g_cam_lens, g_cam_screen);
                float d[3], dl = 0, fz = 0;
                for (int r = 0; r < 3; r++) d[r] = head_mat.m[r][3] - g_cam_screen.m[r][3], dl += d[r] * d[r];
                dl = sqrtf(dl);
                for (int r = 0; r < 3; r++) fz += g_cam_screen.m[r][2] * d[r];  // (the screen's +Z is towards its back)
                fz /= std::max(1e-4f, dl * sqrtf(g_cam_screen.m[0][2] * g_cam_screen.m[0][2] + g_cam_screen.m[1][2] * g_cam_screen.m[1][2] +
                                                g_cam_screen.m[2][2] * g_cam_screen.m[2][2]));
                bool up = dl < (g_cam_raised ? 0.26f : 0.22f) && fz > 0.5f;  // (a little hysteresis; 28/11: 15 cm was too near)
                if (up != g_cam_raised) haptic_pulse(sess, oh_doc, 0.2f, 0.02f);
                g_cam_raised = up && emu_in_control && !vr_menu_open;
                g_cam_on = true;
            } else {
                g_cam_on = false, g_cam_raised = false;
            }
        }
        // The belt (5 Dec, asked): the grenades and the bottle bombs hang on the right hip (ahead of the magazine pouch's
        // place when that is on the right too: the left-handed), upright, a strap behind each; a hand over one (10 cm)
        // closing its grip takes it - either hand: it is held in that one (g_grenade_hand). The game's weapon change
        // (Y) passes them by (game::want_weapon). The last one in the hand is not on the belt any more.
        {  // the quick throw's return: the grenade gone, the weapon held before taken again (Circle, game::want_weapon)
            auto now = clk::now();
            if (g_return_weapon && g_return_at != clk::time_point{} && now >= g_return_at) {
                if (game::weapon_is_grenade(held_weapon)) g_belt_seq_vr++, g_belt_weapon_vr = g_return_weapon;
                logf("belt: quick throw done, back to weapon %x (held %x)", g_return_weapon, held_weapon);
                g_return_weapon = 0, g_return_at = {};
            }
            // (changed by hand meanwhile - Y: nothing to go back to)
            if (g_return_weapon && g_return_at == clk::time_point{} && !game::weapon_is_grenade(held_weapon) &&
                now - g_belt_t > std::chrono::milliseconds(2500))
                g_return_weapon = 0;
        }
        {
            g_belt_draw.clear();
            static bool latch[2] = {false, false};  // (the grip closed over the belt: no action until it opens)
            static float prev_sq[2] = {0, 0};
            static float bfx = 0, bfz = -1;
            static clk::time_point last = clk::now();
            auto now = clk::now();
            float dtb = std::min(0.1f, std::chrono::duration<float>(now - last).count());
            last = now;
            {  // the body's forward: the head's, followed slowly (the belt does not swing with every look)
                float fx = -head_mat.m[0][2], fz = -head_mat.m[2][2], fl = sqrtf(fx * fx + fz * fz);
                if (fl > 0.2f) {
                    float k = std::min(1.0f, dtb * 2.5f);
                    bfx += (fx / fl - bfx) * k, bfz += (fz / fl - bfz) * k;
                    float l = sqrtf(bfx * bfx + bfz * bfz);
                    if (l > 1e-3f) bfx /= l, bfz /= l;
                }
            }
            bool nearb[2] = {false, false};
            const bool usable = in_3d_now && emu_in_control && !emu_mounted && !vr_menu_open;
            if (usable) {
                const float rx = -bfz, rz = bfx;  // the body's right
                const float f0 = opt.weapon_hand == 1 ? 0.03f : -0.08f;
                for (int k = 0; k < eo_belt_n; k++) {
                    const int w = eo_belt[k];
                    const bool in_hand = held_weapon == w;
                    if (in_hand && eo_belt_count[k] <= 1) continue;
                    const float f = f0 - 0.10f * k;
                    float p[3] = {head_mat.m[0][3] + rx * 0.18f + bfx * f, head_mat.m[1][3] - 0.62f, head_mat.m[2][3] + rz * 0.18f + bfz * f};
                    // X the body's left, Y down, Z its back (the model's -Z forward): hung head down (6 Dec, asked -
                    // turned half round about the forward axis)
                    Mat4 m = identity();
                    m.m[0][0] = -rx, m.m[2][0] = -rz, m.m[1][1] = -1, m.m[0][2] = -bfx, m.m[2][2] = -bfz;
                    for (int r = 0; r < 3; r++) m.m[r][3] = p[r];
                    if (const auto *pm = (const vrhands::PistolModel *)game::weapon_model(w)) g_belt_draw.push_back({pm, m});
                    // the strap holding it to the belt (behind it, against the body)
                    frame_boxes.push_back({mul(m, mat_translate(0, 0.005f, 0.036f)), 0.026f, 0.06f, 0.006f, 0x3a2a1c});
                    for (int h = 0; h < 2; h++) {
                        if (!hands[h].valid) continue;
                        float d2 = 0;
                        for (int r = 0; r < 3; r++) d2 += (hands[h].grip.m[r][3] - p[r]) * (hands[h].grip.m[r][3] - p[r]);
                        if (d2 > 0.10f * 0.10f) continue;
                        nearb[h] = true;
                        if (hands[h].squeeze > 0.6f && prev_sq[h] <= 0.4f) {
                            if (!in_hand) {
                                g_belt_seq_vr++, g_belt_weapon_vr = w;
                                if (held_weapon && !game::weapon_is_grenade(held_weapon)) g_return_weapon = held_weapon;
                            }
                            g_grenade_hand = h, g_belt_t = now, g_belt_grip = true;  // (already held: now in this hand)
                            haptic_pulse(sess, h, 0.5f, 0.05f);
                            logf("belt: hand %d takes weapon %x%s", h, w, in_hand ? " (already held)" : "");
                        }
                    }
                }
            }
            for (int h = 0; h < 2; h++) {
                float sq = hands[h].valid ? hands[h].squeeze : 0;
                if (nearb[h] && sq > 0.6f) latch[h] = true;
                if (sq < 0.3f) latch[h] = false;
                g_near_belt[h] = nearb[h] || latch[h];
                prev_sq[h] = sq;
            }
            // (the grip opened: let go - the grenade block below sees the release and throws)
            if (g_belt_grip && (g_grenade_hand < 0 || !hands[g_grenade_hand].valid || hands[g_grenade_hand].squeeze < 0.35f))
                g_belt_grip = false;
        }
        // Hand grenade: close the grip on it (the grenade is taken), swing the arm and let go: thrown as a real grenade would
        // fly from the hand's release (grenade_from_path), as near as the game's own throw can get.
        static unsigned throw_seq = 0;
        static float throw_yaw = 0, throw_pitch = 0, throw_speed = 0, throw_pos[3] = {0, 0, 0};
        static bool throw_pos_ok = false;
        // The bottle bomb lit by hand (6 Dec, asked): taken, its rag is not burning; a trench lighter, open and lit, is in
        // the other hand - its flame brought to the rag's end (3.5 cm) lights it, and the lighter is put away. Thrown (or
        // another weapon taken) the next one starts unlit. On the belt it is never lit.
        {
            static unsigned throw_seen = 0;
            const bool bottle = held_weapon == game::WPN_BOTTLE;
            if (!bottle || throw_seq != throw_seen) g_molotov_lit = false;
            throw_seen = throw_seq;
            g_lighter_on = false;
            const int lh = 1 - ph;
            if (bottle && !g_molotov_lit && in_3d_now && emu_in_control && !emu_mounted && !vr_menu_open && hands[lh].valid &&
                hands[ph].valid) {
                // the lighter upright in the fist, the thumb's side: the aim's axes at the grip, a little up
                Mat4 L = hands[lh].aim;
                for (int r = 0; r < 3; r++) L.m[r][3] = hands[lh].grip.m[r][3];
                L = mul(L, mat_translate(0, 0.030f, -0.012f));
                const unsigned BRASS = 0x9c7a48, CHROME = 0xc4c6c9, DARK = 0x3a3b3e;
                frame_boxes.push_back({L, 0.013f, 0.040f, 0.036f, BRASS, 0, 1});                       // the case
                frame_boxes.push_back({mul(L, mat_translate(0, 0.0205f, 0.0)), 0.0135f, 0.0012f, 0.0365f, DARK});  // the seam
                // the chimney round the wick (its holes: dark bands), the lid standing open behind it, the striking wheel
                Mat4 C = mul(L, mat_translate(0, 0.0275f, -0.004f));
                frame_boxes.push_back({C, 0.011f, 0.014f, 0.016f, CHROME, 0, 1});
                for (float y : {-0.003f, 0.003f}) frame_boxes.push_back({mul(C, mat_translate(0, y, 0)), 0.0115f, 0.0018f, 0.0165f, DARK});
                frame_boxes.push_back({mul(L, mat_translate(0, 0.034f, 0.0145f)), 0.013f, 0.028f, 0.004f, BRASS, 0, 1});
                frame_boxes.push_back({mul(L, mat_translate(0, 0.035f, 0.0075f)), 0.004f, 0.007f, 0.007f, DARK, 1});
                Mat4 FL = mul(L, mat_translate(0, 0.0365f, -0.004f));
                for (int r = 0; r < 3; r++) g_lighter_flame[r] = FL.m[r][3];
                g_lighter_on = true;
                // the rag's end in the room: lit when the lighter's flame is at it
                if (const auto *pm = (const vrhands::PistolModel *)game::weapon_model(held_weapon); pm && pm->flame) {
                    Mat4 F = mul(vrhands::model_frame(hands[ph]), mat_translate(pm->flame_p[0], pm->flame_p[1], pm->flame_p[2]));
                    float d2 = 0;
                    for (int r = 0; r < 3; r++) d2 += (F.m[r][3] - g_lighter_flame[r]) * (F.m[r][3] - g_lighter_flame[r]);
                    if (d2 < 0.035f * 0.035f) {
                        g_molotov_lit = true, g_lighter_on = false;
                        haptic_pulse(sess, ph, 0.5f, 0.08f), haptic_pulse(sess, lh, 0.3f, 0.05f);
                        logf("molotov: lit");
                    }
                }
            }
        }
        // The simulated throw shown as an orange ball: from the release, with the simulation's velocity, under gravity,
        // down to the ground the simulation assumes (1.4 m under the hand); it rests there for 2 s. Only drawn.
        static struct { bool on = false; float p0[3], v0[3], ground; clk::time_point t0; } sim_ball;
        float sim_ball_pos[3] = {0, 0, 0};
        bool sim_ball_show = false;
        if (sim_ball.on) {
            float t = std::chrono::duration<float>(clk::now() - sim_ball.t0).count();
            // when it reaches the ground: p0y + v0y t - g t^2 / 2 = ground
            float a = 0.5f * 9.81f, b = -sim_ball.v0[1], c = sim_ball.ground - sim_ball.p0[1];
            float tl = (-b + sqrtf(std::max(0.0f, b * b - 4 * a * c))) / (2 * a);
            float tt = std::min(t, tl);
            for (int r = 0; r < 3; r++) sim_ball_pos[r] = sim_ball.p0[r] + sim_ball.v0[r] * tt;
            sim_ball_pos[1] -= 0.5f * 9.81f * tt * tt;
            sim_ball_show = true;
            if (t > tl + 2.0f) sim_ball.on = false;
        }
        {
            static std::vector<float> pt, pp;  // the hand's path: times (s), positions (LOCAL)
            static bool armed = false;
            static const clk::time_point t0 = clk::now();
            bool grenade = game::weapon_is_grenade(held_weapon) && in_3d_now && emu_in_control && !emu_mounted && !vr_menu_open &&
                           hands[ph].valid;
            if (!grenade) {
                armed = false, pt.clear(), pp.clear();
            } else {
                float now = std::chrono::duration<float>(clk::now() - t0).count();
                pt.push_back(now);
                for (int r = 0; r < 3; r++) pp.push_back(hands[ph].grip.m[r][3]);
                while (pt.size() > 3 && now - pt.front() > 0.5f) pt.erase(pt.begin()), pp.erase(pp.begin(), pp.begin() + 3);
                // Thrown with the grip only (6 Dec, asked - the trigger no longer throws): the grip closed on the
                // grenade holds it, opened lets it go. Taken from the belt and let go at once (too slow: no throw), it
                // stays in the hand: the grip closed again takes it up.
                static bool grip_q = false;
                const float sq = hands[ph].squeeze;
                if (sq > 0.6f) grip_q = true;
                else if (sq < 0.35f) grip_q = false;
                (void)trigger_held;
                // an unlit bottle bomb is not thrown (6 Dec, asked): held, nothing happens until the lighter lights it
                if (held_weapon == game::WPN_BOTTLE && !g_molotov_lit) armed = false;
                else if (grip_q || (g_belt_grip && ph == g_grenade_hand)) armed = true;
                else if (armed) {
                    armed = false;
                    GrenadeThrow g = grenade_from_path(pt.data(), pp.data(), (int)pt.size());
                    {  // the hand's path in the log (time from the release, LOCAL position): PSXVR_THROW_REPLAY=log
                        std::string s;
                        char b[64];
                        for (size_t i = 0; i < pt.size(); i++)
                            snprintf(b, sizeof b, " %.4f,%.4f,%.4f,%.4f", pt[i] - pt.back(), pp[i * 3], pp[i * 3 + 1], pp[i * 3 + 2]), s += b;
                        logf("grenade path:%s", s.c_str());
                    }
                    if (g.ok) {
                        // the simulated grenade, drawn as a ball (it does not touch the game)
                        memcpy(sim_ball.p0, g.pos, sizeof g.pos);
                        memcpy(sim_ball.v0, g.vel, sizeof g.vel);
                        sim_ball.ground = g.pos[1] - 1.4f;
                        sim_ball.t0 = clk::now();
                        sim_ball.on = true;
                        // the game's grenade at the arm's angle (within its look limit), at the speed that makes it
                        // land where the simulated one lands (the ball)
                        throw_yaw = wrap_pi(g.yaw_local - world_yaw);
                        // the game's grenade: the arm's angle and speed (as the ball), from the hand - its position in
                        // the game world through the last drawn frame (as the aim point)
                        throw_pitch = std::max(-1.02f, std::min(1.02f, g.elev));
                        throw_speed = g.speed;
                        throw_pos_ok = false;
                        if (frame_abs_valid) {
                            Mat4 inv = mat_rigid_inverse(scene_to_local);
                            float sp[3], v[3];
                            for (int r = 0; r < 3; r++)
                                sp[r] = inv.m[r][0] * g.pos[0] + inv.m[r][1] * g.pos[1] + inv.m[r][2] * g.pos[2] + inv.m[r][3];
                            Mat4 px = mat_rot_x(frame_pitch);
                            for (int r = 0; r < 3; r++) v[r] = px.m[r][0] * sp[0] + px.m[r][1] * sp[1] + px.m[r][2] * sp[2];
                            float h = frame_abs_yaw, U = scene::UNITS_PER_METER;
                            float fx = sinf(h), fz = cosf(h), rx = cosf(h), rz = -sinf(h);
                            throw_pos[0] = (aim_frame.game_cam[0] + (rx * v[0] - fx * v[2]) * U) * 0.5f;
                            throw_pos[1] = (aim_frame.game_cam[1] - v[1] * U) * 0.5f;
                            throw_pos[2] = (aim_frame.game_cam[4] + (rz * v[0] - fz * v[2]) * U) * 0.5f;
                            throw_pos_ok = true;
                            // the ball comes down on the game's floor (the player's feet) under the hand, not 1.4 m
                            // under it: a throw from the waist is that much lower
                            if (eo_feet_ok) {
                                float vf[3] = {v[0], (aim_frame.game_cam[1] - eo_feet_y) / U, v[2]}, sf[3];
                                Mat4 pb = mat_rot_x(-frame_pitch);
                                for (int r = 0; r < 3; r++) sf[r] = pb.m[r][0] * vf[0] + pb.m[r][1] * vf[1] + pb.m[r][2] * vf[2];
                                float fl = scene_to_local.m[1][0] * sf[0] + scene_to_local.m[1][1] * sf[1] +
                                           scene_to_local.m[1][2] * sf[2] + scene_to_local.m[1][3];
                                float h = g.pos[1] - fl;
                                if (h > 0.05f && h < 4.0f) {
                                    sim_ball.ground = fl;
                                    float vs = g.vel[1], vh = sqrtf(g.vel[0] * g.vel[0] + g.vel[2] * g.vel[2]);
                                    g.sim_m = vh / 9.81f * (vs + sqrtf(vs * vs + 2 * 9.81f * h));
                                }
                                logf("grenade: the hand %.2f m above the game's floor", h);
                            }
                        }
                        throw_seq++;
                        // the quick throw (5 Dec): taken from the belt, thrown - the weapon before it back in its hand
                        if (g_return_weapon) g_return_at = clk::now() + std::chrono::milliseconds(900);
                        haptic_pulse(sess, ph, 0.6f, 0.08f);
                    }
                    logf("grenade: release %.1f m/s at %.0f deg (peak %.1f) -> a real grenade lands at %.1f m -> %s", g.speed,
                         g.elev * 57.3f, g.peak, g.sim_m, g.ok ? "thrown" : "no throw (too slow)");
                    if (g.ok) logf("grenade: to the game %.0f deg, %.1f m/s, from the hand %s", throw_pitch * 57.3f, throw_speed,
                                   throw_pos_ok ? "(placed)" : "(not placed: no 3D frame)");
                }
            }
        }

        // ---- hand the input to the emulation thread, take its results
        static unsigned shots_seen = 0, snaps_seen = 0, placement_taken = 0;
        EmuOut eo;
        bool got_cap = false, got_pix = false;
        static CapFrame cap;          // the frame the scene is built from (this thread's copy)
        static std::vector<u16> cap_vram;
        static std::vector<u32> pix;
        static int pix_w = 0, pix_h = 0;
        // ---- room scale: the player's eye follows the headset. When the head is more than 10 cm (horizontally) from
        // the game's eye and the stick is not used, the game is asked to step that way (its walking, so walls, doors,
        // pick-ups and enemies see the player where the player really is); each step the eye takes moves the anchor
        // of the world by as much (pos_ref, below), so the world stays still in the room. Against a wall (the eye does
        // not move) it stops trying until the head goes another way.
        bool follow_now = false;
        float follow_tx = 0, follow_tz = 0;
        {
            // where the player should be: the head, but not inside a fixed gun - near its pivot the game's collision
            // stops the player (0.88 m, save 20261112_232919); the head may go on to the handles. The target stays at
            // 1.0 m: the gunner's place, where getting off now leaves the player (game.cpp: the place to go back to is
            // kept at the gunner's), so after getting off it does not move. (Before, getting off the game put the
            // player back where it had stood, up to 1.7 m away, while the head was at the handles; the target was
            // then kept at 1.15 m.)
            static const bool mg_old_off = getenv("PSXVR_MG_OLD_DISMOUNT") != nullptr;
            float tgt[2] = {head_mat.m[0][3], head_mat.m[2][3]};
            if (gun_local_ok) {
                float gx = tgt[0] - gun_local[0], gz = tgt[1] - gun_local[2], gl = sqrtf(gx * gx + gz * gz);
                const float R = mg_old_off ? 1.15f : 1.0f;
                if (gl < R && gl > 0.01f) tgt[0] = gun_local[0] + gx / gl * R, tgt[1] = gun_local[2] + gz / gl * R;
            }
            float dx = tgt[0] - pos_ref[0], dz = tgt[1] - pos_ref[2];
            float d = sqrtf(dx * dx + dz * dz);
            float sm = sqrtf(stick_move[0] * stick_move[0] + stick_move[1] * stick_move[1]);
            // out of body (see detached): only with the old getting off (PSXVR_MG_OLD_DISMOUNT), which put the player
            // back away from the head; now the player is left at the gunner's place, by the head, and simply walks on
            {
                static bool m_prev = false;
                static float wy_prev = 0;
                if (m_prev && !emu_mounted && mg_old_off) detached = true;
                if (emu_mounted) detached = false;
                m_prev = emu_mounted;
                bool turned = fabsf(wrap_pi(world_yaw - wy_prev)) > 0.01f;
                wy_prev = world_yaw;
                if (detached && !blink_pending) {
                    float hx = head_mat.m[0][3] - pos_ref[0], hz = head_mat.m[2][3] - pos_ref[2];
                    float hd = sqrtf(hx * hx + hz * hz);
                    if (hd < 0.35f) detached = false;  // walked back into the body
                    else if (sm >= 0.2f || turned || hd > 3.0f || !emu_in_control || cine_on || !in_3d_now)
                        blink_pending = true, blink_t = clk::now();
                }
                if (blink_pending && clk::now() - blink_t > std::chrono::milliseconds(80)) {
                    // halfway through the black: the world moved so that the player's eye is at the head
                    pos_ref[0] = head_mat.m[0][3], pos_ref[2] = head_mat.m[2][3];
                    blink_pending = false, detached = false;
                    dx = dz = d = 0;
                }
            }
            bool can = in_3d_now && emu_in_control && !cine_on && !vr_menu_open && sm < 0.2f && !emu_mounted && !detached &&
                       !blink_pending;
            // the stick's walking is not a room-scale step: the eye's moves (shown a few frames later) leave the anchor
            if (sm >= 0.2f) stick_quiet = clk::now() + std::chrono::milliseconds(300);
            float lyaw = atan2f(dx, -dz);  // LOCAL yaw of the way to the head
            // blocked: stays so while the head keeps pushing that way (the drag keeps it at the wall); free again when it
            // turns away from the obstacle (more than ~45 degrees) or the stick is used
            if (follow_blocked && ((d > 0.06f && fabsf(wrap_pi(lyaw - follow_block_yaw)) > 0.8f) || !can)) follow_blocked = false;
            following = can && !follow_blocked && (following ? d > game::ROOM_KEEP_M : d > game::ROOM_START_M);
            // only when the player cannot get there (a wall, a crate... the game's collision stops the steps) the world
            // is pulled along with the head, so one never walks into them; otherwise the player follows at any distance
            // (only the part of the offset that goes into the obstacle: moving along a wall the player follows again)
            // ... except at a fixed gun (the head within 1.5 m of its pivot): the player stops at it (its collision)
            // and the head goes on to its handles, the world staying where it is
            bool at_gun = false;
            if (gun_local_ok) {
                float gx = head_mat.m[0][3] - gun_local[0], gz = head_mat.m[2][3] - gun_local[2];
                at_gun = gx * gx + gz * gz < 1.5f * 1.5f;
            }
            if (follow_blocked && in_3d_now && emu_in_control && !cine_on && !at_gun) {
                float bx = sinf(follow_block_yaw), bz = -cosf(follow_block_yaw);
                float into = dx * bx + dz * bz;
                if (into > 0) {
                    float k = std::min(1.0f, dt * 12.0f) * into;
                    pos_ref[0] += bx * k, pos_ref[2] += bz * k;
                }
                dx = tgt[0] - pos_ref[0], dz = tgt[1] - pos_ref[2];
                d = sqrtf(dx * dx + dz * dz);
                lyaw = atan2f(dx, -dz);
            }
            if (following && have_prev_eye) {
                // where the head is, in the game world: the eye of the last captured frame (pos_ref) + the head's offset
                // (LOCAL yaw l -> game heading l - world_yaw; game forward (-sin g, -cos g), 1 unit = 1 mm). It stays
                // put while the player walks: each step moves the eye and pos_ref together.
                float gx, gz;
                room_local_to_game(world_yaw, dx, dz, gx, gz);
                follow_now = true;
                follow_tx = prev_eye[0] + gx;
                follow_tz = prev_eye[1] + gz;
                follow_dir_local = lyaw;
                follow_until = clk::now() + std::chrono::milliseconds(300);
            }
        }
        {
            std::lock_guard<std::mutex> lk(emu.m);
            EmuIn &ei = emu.in;
            ei.mx = stick_move[0], ei.my = stick_move[1];
            ei.tx = stick_turn[0], ei.ty = sight_tune_vr && xb_manual_vr ? 0.0f : stick_turn[1];  // (the sight tuned: no weapon change)
            ei.follow = follow_now, ei.follow_tx = follow_tx, ei.follow_tz = follow_tz;
            ei.mg_on = mg_on, ei.mg_yaw = mg_yaw, ei.mg_pitch = mg_pitch;
            ei.throw_seq = throw_seq, ei.throw_yaw = throw_yaw, ei.throw_pitch = throw_pitch, ei.throw_speed = throw_speed;
            ei.throw_pos_ok = throw_pos_ok;
            ei.pump_seq = g_pump_seq_vr, ei.wind_seq = g_wind_seq_vr;
            ei.photo_seq = g_photo_seq_vr, ei.camera_r2 = g_cam_raised;
            ei.belt_seq = g_belt_seq_vr, ei.belt_weapon = g_belt_weapon_vr;
            ei.manual_mode = opt.manual_reload;
            ei.manual_reload = manual_reload_vr || xb_manual_vr || pf_manual_vr || wn_manual_vr, ei.reload_seq = g_reload_seq_vr,
            ei.mag_out = mag_out_vr || bolt_back_vr || xb_not_ready_vr || pf_not_ready_vr || rack_needed_vr;
            ei.mag_out_seq = g_mag_out_seq_vr, ei.mag_back_seq = g_mag_back_seq_vr, ei.mag_back_rounds = g_mag_back_rounds_vr;
            memcpy(ei.throw_pos, throw_pos, sizeof throw_pos);

            ei.fire = trigger_held;
            // Melee: with an empty weapon (no round in the magazine nor in reserve) Fire is the game's own blow (its
            // hit test and damage). A swing of the hand holding it (over 2.5 m/s, as fast over ~50 ms) sends Fire for
            // 100 ms; again after 0.5 s. With rounds left a swing does nothing.
            {
                static float prev[3] = {0, 0, 0};
                static bool have = false;
                static float speed = 0;
                static clk::time_point melee_until{}, melee_next{};
                auto now = clk::now();
                bool ok = hands[ph].valid && held_weapon != 0 && emu_weapon_empty && emu_in_control && !emu_mounted && in_3d_now;
                // the point that strikes: a pistol is swung with the hand; a long gun strikes with its stock - its
                // rearmost point (from the model, 0.26-0.37 m behind the fist), followed as the gun is held (with both
                // hands too: gun_frame), so a butt stroke counts by the stock's speed, not the hand's
                bool long_gun = held_weapon == game::WPN_GARAND || held_weapon == game::WPN_SPRINGFIELD ||
                                held_weapon == game::WPN_WINCHESTER || held_weapon == game::WPN_THOMPSON ||
                                held_weapon == game::WPN_MP40 || held_weapon == game::WPN_BAR || held_weapon == game::WPN_STEN ||
                                held_weapon == game::WPN_STG44;
                static const vrhands::PistolModel *butt_of = nullptr;
                static float butt_z = 0, butt_y = 0;
                if (const vrhands::PistolModel *pm = vrhands::held_model(); pm && pm != butt_of && pm->mesh) {
                    butt_of = pm, butt_z = 0, butt_y = 0;
                    for (int i = 0; i < pm->nverts; i++) butt_z = std::max(butt_z, pm->mesh[8 * i + 2]);
                    // the middle of the butt: the vertices within 1 cm of the rearmost
                    float sy = 0, sz = 0;
                    int n = 0;
                    for (int i = 0; i < pm->nverts; i++)
                        if (pm->mesh[8 * i + 2] > butt_z - 0.01f) sy += pm->mesh[8 * i + 1], sz += pm->mesh[8 * i + 2], n++;
                    if (n) butt_y = sy / n, butt_z = sz / n;
                }
                if (hands[ph].valid) {
                    float p[3] = {hands[ph].grip.m[0][3], hands[ph].grip.m[1][3], hands[ph].grip.m[2][3]};
                    if (long_gun && butt_of == vrhands::held_model() && butt_z > 0.1f) {
                        Mat4 g = vrhands::gun_frame(hands[ph]);
                        for (int r = 0; r < 3; r++) p[r] = g.m[r][1] * butt_y + g.m[r][2] * butt_z + g.m[r][3];
                    }
                    if (have && dt > 0.0005f) {
                        float d = sqrtf((p[0] - prev[0]) * (p[0] - prev[0]) + (p[1] - prev[1]) * (p[1] - prev[1]) +
                                        (p[2] - prev[2]) * (p[2] - prev[2])) / dt;
                        float k = std::min(1.0f, dt / 0.05f);
                        speed += (d - speed) * k;
                    }
                    memcpy(prev, p, sizeof p);
                    have = true;
                } else {
                    have = false, speed = 0;
                }
                if (ok && speed > 2.5f && now >= melee_next) {
                    melee_until = now + std::chrono::milliseconds(100);
                    melee_next = now + std::chrono::milliseconds(500);
                    logf("melee: swing %.1f m/s", speed);
                }
                ei.melee = ok && now < melee_until;
            }
            // (not with both hands squeezed at a free fixed gun: R2 held stops Square from getting on it, save 201236)
            bool both_sq = hands[0].valid && hands[1].valid && hands[0].squeeze > 0.6f && hands[1].squeeze > 0.6f;
            ei.action = hands[ph].valid && hands[ph].squeeze > 0.6f && !(gun_local_ok && !emu_mounted && both_sq) && !g_near_belt[ph];
            ei.mg_grab = mg_grab, ei.mg_release = mg_release;
            ei.aim_on = aim_on, ei.aim_yaw = aim_yaw, ei.aim_pitch = aim_pitch;
            ei.aim_pt_on = aim_pt_on;
            memcpy(ei.aim_pt, aim_pt, sizeof aim_pt);
            ei.aim_org_on = aim_org_on;
            memcpy(ei.aim_org, aim_org, sizeof aim_org);
            ei.head_on = head_game_on, ei.head_rel = head_game_rel;
            memcpy(ei.head_game, head_game, sizeof head_game);
            for (int k = 0; k < B_COUNT; k++) ei.btn[k] = btn_state[k];
            ei.vr_menu_open = vr_menu_open;
            ei.freeze = vr_menu_open && menu_over_3d;
            ei.swallow += menu_swallow;
            menu_swallow = 0;
            ei.view_yaw = view_lead_yaw, ei.view_pitch = view_lead_pitch;
            ei.gaze_yaw = view_game_yaw;
            ei.head_yaw = head_yaw;
            ei.is3d = is3d;
            ei.running = true;
            eo = emu.out;
            emu_reloading = eo.reloading;
            eo_mag = eo.mag, eo_reserve = eo.reserve, eo_health = eo.health;
            emu_weapon_empty = eo.weapon_empty;
            held_weapon = eo.weapon;
            emu_in_control = eo.in_control;
            emu_mounted = eo.mounted;
            eo_mg[0] = eo.mg_x, eo_mg[1] = eo.mg_z;
            eo_feet_ok = eo.feet_ok, eo_feet_y = eo.feet_y;
            eo_bullets = eo.bullets;
            eo_gun_near = eo.gun_near;
            memcpy(eo_gun, eo.gun, sizeof eo_gun);
            eo_gun_heading = eo.gun_heading;
            eo_gun_vehicle = eo.gun_vehicle;
            eo_belt_n = eo.belt_n;
            memcpy(eo_belt, eo.belt, sizeof eo_belt), memcpy(eo_belt_count, eo.belt_count, sizeof eo_belt_count);
            // A level started (5 Dec, asked): the view recentred (as the right stick held down) and the weapon in the hand
            // loaded by the game (Square: by hand it started at 0; the others are loaded the first time they are taken
            // up in the level - game.cpp, first_raise)
            {
                static unsigned level_taken = 0;
                if (eo.level_seq != level_taken) {
                    level_taken = eo.level_seq;
                    screen_yaw = head_yaw;
                    for (int c = 0; c < 3; c++) pos_ref[c] = head_mat.m[c][3];
                    g_reload_seq_vr++;
                    logf("level start: recentred, the weapon in the hand loaded");
                }
            }
            if (eo.placement_seq != placement_taken) {
                world_yaw = eo.placement_world_yaw;  // the game placed the player: look the way it turned it
                placement_taken = eo.placement_seq;
                // and stand where the player was put (room scale: no steps to catch up with an old offset)
                pos_ref[0] = head_mat.m[0][3], pos_ref[2] = head_mat.m[2][3];
                following = follow_blocked = false;
            }
            ei.placement_ack = placement_taken;
            if (snap_request) {
                snap_request = false;
                char notes[2048];
                Mat4 mz = hands[ph].valid ? vrhands::pistol_muzzle(hands[ph]) : identity();
                snprintf(notes, sizeof notes,
                         "head_yaw_deg %.2f\nhead_pitch_deg %.2f\nworld_yaw_deg %.2f\nview_game_yaw_deg %.2f\n"
                         "player_heading_deg %.2f\nin_control %d\nin_3d %d\naim_yaw_deg %.2f\naim_pitch_deg %.2f\naim_on %d\naim_dist_m %.2f\n"
                         "trigger %.2f\nmuzzle_local %.3f %.3f %.3f dir %.3f %.3f %.3f\nhead_local %.3f %.3f %.3f\n"
                         "pos_ref %.3f %.3f %.3f\nframe_yaw_deg %.2f frame_pitch_deg %.2f\noptions hand %d laser %d turn %d hud %d\n"
                         "left_grip %d %.3f %.3f %.3f squeeze %.2f\nright_grip %d %.3f %.3f %.3f squeeze %.2f\nweapon %d rifle_two %d "
                         "rifle_dir %.3f %.3f %.3f\nmanual_reload %d mag_out %d bolt_back %d mag %d reserve %d\n",
                         head_yaw * 57.2958f, head_pitch * 57.2958f, world_yaw * 57.2958f, view_game_yaw * 57.2958f,
                         eo.player_heading * 57.2958f, (int)eo.in_control, (int)in_3d_now, aim_yaw * 57.2958f, aim_pitch * 57.2958f, (int)aim_on,
                         aim_dist, hands[ph].trigger, mz.m[0][3], mz.m[1][3], mz.m[2][3], -mz.m[0][2], -mz.m[1][2], -mz.m[2][2],
                         head_mat.m[0][3], head_mat.m[1][3], head_mat.m[2][3], pos_ref[0], pos_ref[1], pos_ref[2],
                         frame_abs_yaw * 57.2958f, frame_pitch * 57.2958f, opt.weapon_hand, (int)opt.laser, opt.turn, (int)opt.hud,
                         (int)hands[0].valid, hands[0].grip.m[0][3], hands[0].grip.m[1][3], hands[0].grip.m[2][3], hands[0].squeeze,
                         (int)hands[1].valid, hands[1].grip.m[0][3], hands[1].grip.m[1][3], hands[1].grip.m[2][3], hands[1].squeeze,
                         held_weapon, (int)rifle_two, rifle_shown[0], rifle_shown[1], rifle_shown[2], (int)manual_reload_vr,
                         (int)mag_out_vr, (int)bolt_back_vr, eo_mag, eo_reserve);
                ei.snap = true;
                ei.snap_notes = notes;
            }
            if (!load_request.empty()) {
                ei.load_path = load_request;
                load_msg = save_label(load_request.substr(7));
                load_request.clear();
#ifdef PSXVR_DEV
                scope_dump = true;
#endif
            }
            if (emu.cap_new) { std::swap(cap, emu.cap); cap_vram.swap(emu.vram); emu.cap_new = false; got_cap = true; }
            if (emu.pix_new) { pix.swap(emu.pix); pix_w = emu.pix_w, pix_h = emu.pix_h; emu.pix_new = false; got_pix = true; }
        }
        emu_frames = eo.frames;
        last_render_emu = eo.last_render;
        last_cap_emu = eo.last_cap;
        // blocked: the emulation thread saw the room-scale walk ask for steps the game did not take (room_follow). The
        // old test here (the eye not moving for a fifth of a second) also fired on a step right after standing still
        // (the delay) and pulled the world along with the head in the open.
        {
            static unsigned blocked_seen = 0;
            if (eo.room_blocked != blocked_seen) {
                blocked_seen = eo.room_blocked;
                if (following) follow_blocked = true, follow_block_yaw = follow_dir_local;
            }
        }
        // the recoil's vibration: when a bullet really leaves the gun (not on an empty magazine, nor on a trigger pulled
        // while the gun cannot fire); the rockets and grenades on the shot sent
        if (eo.shots != shots_seen) {
            if (game::weapon_is_rocket(held_weapon) || game::weapon_is_grenade(held_weapon)) haptic_pulse(sess, ph, 0.9f, 0.06f);
            shots_seen = eo.shots;
        }
        {
            static unsigned bullets_felt = 0;
            static bool felt_init = false;
            if (!felt_init) bullets_felt = eo_bullets, felt_init = true;
            if (eo_bullets != bullets_felt) haptic_pulse(sess, ph, 0.9f, 0.06f), bullets_felt = eo_bullets;
        }

        if (eo.snaps != snaps_seen) {
            snaps_seen = eo.snaps;
            snap_name = eo.snap_name;
            snap_text = "State saved: " + save_label(snap_name + ".st");
            snap_until = clk::now() + std::chrono::seconds(3);
            haptic_pulse(sess, 0, 0.5f, 0.1f);
        }
        {
            static unsigned loads_seen = 0;
            if (eo.loads != loads_seen) {
                loads_seen = eo.loads;
                snap_text = (eo.load_ok ? "State loaded: " : "Loading failed: ") + load_msg;
                snap_until = clk::now() + std::chrono::seconds(3);
                haptic_pulse(sess, 0, 0.5f, 0.1f);
                // what VR kept of the gun in the hands is another moment's: the magazine in, the handle forward
                mag_out_vr = false, bolt_back_vr = false, reload_epoch_vr++;
            }
        }
        if (clk::now() < snap_until) {
            snap_panel.render({snap_text}, 1024, 128);
            float hx = head_mat.m[0][3], hy = head_mat.m[1][3], hz = head_mat.m[2][3];
            snap_pose = mul(mat_translate(hx + sinf(head_yaw) * 1.1f, hy + 0.25f, hz - cosf(head_yaw) * 1.1f), mat_rot_y(-head_yaw));
        }
        if (got_pix && pix_w > 0) upload_game_frame(pix, pix_w, pix_h);
        // The game's viewfinder window inside its picture (28/11: in VR it stays the small frame in the middle, without
        // the headset it opens to the whole screen). 30/11: it was looked for each picture (the black run from the middle
        // out), but dark things inside it stopped the search short or beyond (saves snap_20261129_200756 and 200948: the
        // top at y 26, the right at x 464); it is the same in every save (snap_20261128_203145, 205923, 20261129_200619,
        // 200756, 200948: x 181 - 329, y 84 - 153 of 512 x 240, the frame's outer edge), drawn by the game at a fixed place
        // in front of its eye - so that window, as fractions of the picture
        if (g_cam_raised) {
            vf_crop[0] = 181.0f / 512.0f, vf_crop[2] = 330.0f / 512.0f;
            vf_crop[1] = 84.0f / 240.0f, vf_crop[3] = 154.0f / 240.0f;
        }
        if (have_audio) frontend_audio_pump();
        if (got_cap && !cap_vram.empty()) {
            last_cap = cap.number;
            is3d = scene::update(cap, cap_vram.data());
            // room scale: the eye moved by a following step -> the world's anchor moves with it (game world -> LOCAL:
            // game heading g = LOCAL yaw - world_yaw; the game's x is mirrored: forward (-sin g, -cos g))
            if (cap.game_cam_valid) {
                float ex = (float)cap.game_cam[0], ez = (float)cap.game_cam[4];
                // At a fixed gun the world stays still in the room, whatever the game does with the player: getting on
                // it (the game places the player behind it), on it (it moves the player round its pivot, and up and
                // down with the pitch), getting off (placed back, over a few frames: 1.5 s after) and any jump at a gun
                // (the placement may come a frame before the flag).
                static clk::time_point mg_change_t{};
                static bool mg_was = false;
                if (emu_mounted != mg_was) mg_change_t = clk::now(), mg_was = emu_mounted;
                // After getting off: once 1.5 s (the game put the player back up to 1.7 m away over a few frames), and
                // the stick's walking was absorbed as well - off the gun the world stayed still for 1.5 s, as if still
                // held there (save 20261113_001646: off 150 ms after the grips, then the stick pulled back). Now the
                // player is left by the head (game.cpp): 0.25 s, and never while the stick walks.
                static const bool mg_old_off = getenv("PSXVR_MG_OLD_DISMOUNT") != nullptr;
                auto since_change = clk::now() - mg_change_t;
                bool mg_hold = emu_mounted || (mg_old_off ? since_change < std::chrono::milliseconds(1500)
                                                          : since_change < std::chrono::milliseconds(250) &&
                                                                clk::now() > stick_quiet);
                // (4 Dec) a gun on a vehicle (the sidecar): the pivot's own moves are not held - the world goes by, the
                // player rides with it; only the eye's moves round the pivot are (camera units = world x 2)
                static float prev_piv[3] = {0, 0, 0}, piv_dy = 0;
                static bool piv_ok = false;
                float dpx = 0, dpy = 0, dpz = 0;
                if (emu_mounted && cap.game_cam[11]) {  // (the pivot as this frame was built: camera units)
                    if (piv_ok) dpx = cap.game_cam[8] - prev_piv[0], dpy = cap.game_cam[9] - prev_piv[1], dpz = cap.game_cam[10] - prev_piv[2];
                    for (int r = 0; r < 3; r++) prev_piv[r] = (float)cap.game_cam[8 + r];
                    piv_ok = true;
                    if (fabsf(dpx) + fabsf(dpz) > 4.0f * scene::UNITS_PER_METER) dpx = dpy = dpz = 0;  // (another gun)
                } else {
                    piv_ok = false;
                }
                // ... and its turns: the world turned with it round the eye, so the vehicle stays the same way round the
                // player. Its way is the way it moves (the gun's base heading is that: 4 Dec, save 20261204_215255 - moving
                // (39, 279) the gun's heading 8.1 = atan2(39, 279), moving (-327, -60) -101); taken while it moves over
                // 25 cm/s (1 cm a frame)
                {
                    // (smoothed: the way of one frame's step is noisy - a third of the change taken each frame; only from
                    // steps over 2 cm, 50 cm/s)
                    static float veh_h = 0, veh_applied = 0;
                    static bool veh_ok = false;
                    float step = sqrtf(dpx * dpx + dpz * dpz) / scene::UNITS_PER_METER;
                    if (emu_mounted && piv_ok && step > 0.02f) {
                        float hv = atan2f(dpx, dpz);
                        if (!veh_ok) veh_h = veh_applied = hv, veh_ok = true;
                        float d = wrap_pi(hv - veh_h);
                        if (fabsf(d) < 0.5f) veh_h = wrap_pi(veh_h + d * 0.33f);
                        float turn = wrap_pi(veh_h - veh_applied);
                        world_yaw = wrap_pi(world_yaw - turn), veh_applied = veh_h;
                    } else if (!emu_mounted || !piv_ok) {
                        veh_ok = false;
                    }
                }
                if (have_prev_eye) {
                    float wx = ex - prev_eye[0] - dpx, wz = ez - prev_eye[1] - dpz, L = sqrtf(wx * wx + wz * wz);
                    float U = scene::UNITS_PER_METER;
                    // near a gun, a move not from the stick is the game placing the player (getting on: 0.34 m, a
                    // frame before the flag, save 183809), or a room-scale step (absorbed anyway)
                    bool gun_jump = gun_local_ok && clk::now() > stick_quiet;
                    if ((mg_hold || gun_jump) && !mg_pinned && L > 0.0005f * U && L < 4.0f * U) {  // (pinned: kept there instead)
                        float mlx, mlz;
                        room_game_to_local(world_yaw, wx, wz, mlx, mlz);
                        pos_ref[0] += mlx;
                        pos_ref[2] += mlz;
                    } else if ((clk::now() < follow_until && clk::now() > stick_quiet) && L > 0.0005f * U && L < 0.4f * U) {
                        float mlx, mlz;
                        room_game_to_local(world_yaw, wx, wz, mlx, mlz);
                        pos_ref[0] += mlx;
                        pos_ref[2] += mlz;
                    }
                }
                // on a fixed gun the game also raises / lowers the eye with the gun's pitch: the world stays still in
                // the room vertically too (camera y down); the height is given back when the player leaves the gun
                {
                    // (not while the game is putting the player on the gun - the first second - nor a jump: that is the
                    // game moving the player to the gun's height, not the gun's pitch; held still it lifted the player
                    // 0.6 m off the ground, save 093728)
                    // The eye's height follows the gun's pitch (aiming 20 degrees down raised it 0.35 m, 15 up lowered it
                    // 0.26 m, often in one frame): the compensation is the whole difference from the height it had once
                    // on the gun (not the sum of small steps: the steps over 10 cm, when the gun was swung fast, were
                    // left out and the player rose bit by bit, save 170558)
                    // On the gun the eye also sits 74 units (0.25 m) higher above the feet than standing (479; save
                    // 184341, dismounted in place: 553 vs 479): the reference is now the feet, so the eye is kept at the
                    // standing height above them whatever the pitch and the gun (the feet move with the placement, so
                    // that is no longer taken for a lift); eased in over the first second on the gun.
                    // On other guns (saves 192656 / 192701) the game moves the whole player, feet too, with the pitch
                    // (0.7 m between -25 and +15 degrees): the reference is the ground the player stood on before
                    // getting on the gun (the feet then), held while on it (loaded on a gun: the feet at the start).
                    // Now (the gun taken with the hands): the world held still vertically from the moment the player
                    // gets on to 1.5 s after getting off - the reference is the eye's height half a second before
                    // getting on (the placement may come before the flag); then any rest is given back slowly.
                    static float mg_dy = 0, ey_hist[12] = {};
                    static int ey_n = 0;
                    static float ey_ref = 0;
                    static bool hold_was = false;
                    float ey = (float)cap.game_cam[1];
                    if (mg_dy_drop) mg_dy = 0, mg_dy_drop = false;
                    if (!mg_hold) {
                        ey_hist[ey_n++ % 12] = ey;
                        if (fabsf(mg_dy) > 0.002f) pos_ref[1] -= mg_dy * 0.1f, mg_dy *= 0.9f;
                        else pos_ref[1] -= mg_dy, mg_dy = 0;
                    } else {
                        if (!hold_was) ey_ref = ey_n >= 12 ? ey_hist[ey_n % 12] : ey_n ? ey_hist[0] : ey, piv_dy = 0;
                        piv_dy += dpy;  // (the vehicle's rises and falls: followed)
                        float comp = -(ey - ey_ref - piv_dy) / scene::UNITS_PER_METER;
                        if (fabsf(comp) < 2.0f) pos_ref[1] += comp - mg_dy, mg_dy = comp;
                    }
                    hold_was = mg_hold;
                }
                prev_eye[0] = ex, prev_eye[1] = ez, have_prev_eye = true;
            } else {
                have_prev_eye = false;
            }
            picture_feedback = is3d && game::picture_feedback();
            screen_prims = cap.prims.size();
            screen_movie = game::movie_frame(cap, cap_vram.data());
            frame_abs_valid = cap.game_cam_valid;
            memcpy(aim_frame.game_cam, cap.game_cam, sizeof cap.game_cam);
            aim_frame.cam_pitch = cap.cam_pitch;
            frame_abs_yaw = cap.game_cam[5] * (6.2831853f / 65536.0f);  // heading it was drawn with
            frame_pitch = cap.cam_pitch * (6.2831853f / 65536.0f);
            disp_w = cap.disp_w, disp_h = cap.disp_h;
            hud_srv = scene::render_hud(srgb);
        }
        // Menus, cut-scenes and movies are not the player's 3D view: show the game's screen instead, placed in front of
        // where the player looks when it appears.
        // the pause menu too: the game draws it over the world (a full-screen picture, not part of the 3D view)
        bool show3d = !eo.paused && is3d && emu_frames - last_cap_emu < 20 && emu_frames - last_render_emu < 25 && frame_abs_valid;
        // the camera up at the eye (the game's viewfinder: 28/11, the VR turned to its 2D screen): the world stays in 3D,
        // the game's picture - its viewfinder - goes onto the camera's screen
        if (g_cam_raised && !eo.paused && is3d) show3d = true;
        // Cut-scenes (the player not in control) in 3D: the game's camera alone (the head does not turn it), each frame
        // placed with the camera facing where the player looked when the scene began (and the camera's own pitch)
        {
            bool cine = show3d && !eo.in_control;
            if (cine && !cine_on) cine_yaw = head_yaw;
            cine_on = cine;
        }
        // the game's picture feedback (blurred waking up): the previous image kept at 0.5 per drawn frame (25 Hz)
        bool blur_on = show3d && picture_feedback;
        if (!blur_on) ghost_reset();
        float ghost_keep = powf(0.5f, std::max(0.004f, dt) * game::LOGIC_HZ);
        {
            static bool prev_show3d = true;
            if (prev_show3d && !show3d) {
                screen_yaw = head_yaw;
                screen_rigid = mul(mat_translate(pos_ref[0], pos_ref[1], pos_ref[2]),
                                   mul(mat_rot_y(-screen_yaw), mat_translate(0, 0, -2.2f)));
                screen_model = mul(screen_rigid, mat_scale(SCR_W, SCR_H, 1));
            }
            prev_show3d = show3d;
        }

        std::vector<XrCompositionLayerProjectionView> pviews(nviews, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
        XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        bool rendered = false;
        if (fs.shouldRender) {
            XrViewLocateInfo li = {XR_TYPE_VIEW_LOCATE_INFO};
            li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            li.displayTime = fs.predictedDisplayTime;
            li.space = space;
            XrViewState vstate = {XR_TYPE_VIEW_STATE};
            std::vector<XrView> views(nviews, {XR_TYPE_VIEW});
            uint32_t nv;
            xrLocateViews(sess, &li, &vstate, nviews, &nv, views.data());
            if ((vstate.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) && game_srv) {
                // On a gun (4 Dec): its pivot put back at its place in the room with the frame about to be drawn - done
                // above with the frame before, a new frame (the vehicle ahead by up to tens of cm) was drawn once before
                // being put right: the world shook at the game's 25 frames a second
                if (mg_pinned && emu_mounted && frame_abs_valid && aim_frame.game_cam[11]) {
                    float h = frame_abs_yaw, U = scene::UNITS_PER_METER, cy = frame_abs_yaw + world_yaw;
                    float gx = (float)(aim_frame.game_cam[8] - aim_frame.game_cam[0]), gz = (float)(aim_frame.game_cam[10] - aim_frame.game_cam[4]);
                    float v0 = (cosf(h) * gx - sinf(h) * gz) / U, v2 = -(sinf(h) * gx + cosf(h) * gz) / U;
                    Mat4 R = mat_rot_y(-cy);  // (scene_to_local without its pitch and move)
                    float px = R.m[0][0] * v0 + R.m[0][2] * v2 + pos_ref[0], pz = R.m[2][0] * v0 + R.m[2][2] * v2 + pos_ref[2];
                    pos_ref[0] += mg_pin_at[0] - px, pos_ref[2] += mg_pin_at[2] - pz;
                }
                // the world as the frame was drawn (recomputed: the frame may have changed since the aim above)
                float cam_local_yaw = cine_on ? cine_yaw : frame_abs_valid ? frame_abs_yaw + world_yaw : head_yaw;
                Mat4 s2l = mul(mat_translate(pos_ref[0], pos_ref[1], pos_ref[2]),
                               mul(mat_rot_y(-cam_local_yaw), mat_rot_x(frame_pitch)));
                // HUD: the game's 2D overlay on a panel in front of the camera that drew the frame, ~52 degrees wide,
                // a little below the horizon (its weapon / bullets / condition bar sits at the bottom of the picture)
                const float hud_dists[3] = {1.0f, 1.3f, 1.8f};
                const float hud_dist = hud_dists[std::min(2, opt.hud_dist)], hud_half_w = hud_dist * 0.49f, hud_down = 0.10f;
                // the HUD follows the head smoothly (with the frame camera it moved in 25 Hz steps when turning)
                static float hud_y = 0, hud_p = 0;
                static bool hud_init = false;
                if (!hud_init) hud_y = head_yaw, hud_p = head_pitch, hud_init = true;
                {
                    float k = std::min(1.0f, dt * 8.0f);
                    hud_y = wrap_pi(hud_y + wrap_pi(head_yaw - hud_y) * k);
                    hud_p += (head_pitch - hud_p) * k;
                }
                Mat4 hud_rot = mul(mat_rot_y(-hud_y), mat_rot_x(hud_p));
                Mat4 hud_model = mul(mat_translate(head_mat.m[0][3], head_mat.m[1][3], head_mat.m[2][3]),
                                     mul(hud_rot, mul(mat_rot_x(-hud_down), mul(mat_translate(0, 0, -hud_dist),
                                                      mat_scale(hud_half_w, hud_half_w * 0.75f, 1)))));
                // The camera's screen (the papers' item, 27/11): the world from its lens, 44 x 33 degrees, on the screen on
                // its back; held up to the eye (R2: the game's viewfinder) a frame over it - dark edges and a cross
                // The photo's flash in the world (28/11): the game's white flash (its full-screen quad, kept off the HUD
                // panel - game::camera_flash) lights the scene from the camera's lens, fading in ~0.1 s
                {
                    static float flash_i = 0;
                    flash_i = std::max(flash_i * expf(-dt / 0.10f), game::camera_flash());
                    if (flash_i > 0.01f && g_cam_on) {
                        Mat4 l2s = mat_rigid_inverse(s2l);
                        const Mat4 &L = g_cam_lens;
                        float p[3];
                        for (int r = 0; r < 3; r++)
                            p[r] = l2s.m[r][0] * L.m[0][3] + l2s.m[r][1] * L.m[1][3] + l2s.m[r][2] * L.m[2][3] + l2s.m[r][3];
                        scene::set_flash(p[0], p[1], p[2], flash_i);
                    } else {
                        scene::set_flash(0, 0, 0, 0);
                    }
                }
                bool cam_screen_on = false;
                if (show3d && !cine_on && g_cam_on && g_cam_raised && game_srv) {
                    cam_screen_on = true;  // (the game's own picture: drawn below)
                } else if (show3d && !cine_on && g_cam_on && cam_rt.ready(srgb)) {
                    Mat4 cam = g_cam_lens;
                    Mat4 vp = mul(mat_frustum(-0.40f, 0.40f, -0.30f, 0.30f, 0.05f, 400.0f), mat_rigid_inverse(cam));
                    float clear[4] = {0, 0, 0, 1};
                    ctx->ClearRenderTargetView(cam_rt.rtv, clear);
                    ctx->ClearDepthStencilView(cam_rt.dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
                    ctx->OMSetRenderTargets(1, &cam_rt.rtv, cam_rt.dsv);
                    D3D11_VIEWPORT cvp = {0, 0, (float)ScopeRT::SIZE, (float)ScopeRT::SIZE, 0, 1};
                    ctx->RSSetViewports(1, &cvp);
                    scene::draw_world(mul(vp, s2l), srgb);
                    if (g_cam_raised) {
                        const float E = 0.07f;  // (the frame: four dark bands, corner blocks, a fine cross)
                        draw_quad(mul(mat_translate(0, 1 - E, 0), mat_scale(1, E, 1)), black_srv(), false);
                        draw_quad(mul(mat_translate(0, -1 + E, 0), mat_scale(1, E, 1)), black_srv(), false);
                        draw_quad(mul(mat_translate(1 - E, 0, 0), mat_scale(E, 1, 1)), black_srv(), false);
                        draw_quad(mul(mat_translate(-1 + E, 0, 0), mat_scale(E, 1, 1)), black_srv(), false);
                        for (float cx : {-1.0f, 1.0f})
                            for (float cy : {-1.0f, 1.0f})
                                draw_quad(mul(mat_translate(cx * (1 - 2.2f * E), cy * (1 - 2.2f * E), 0), mat_scale(1.3f * E, 1.3f * E, 1)),
                                          black_srv(), false);
                        draw_quad(mat_scale(0.12f, 0.006f, 1), black_srv(), false);
                        draw_quad(mat_scale(0.006f, 0.16f, 1), black_srv(), false);
                    }
                    cam_screen_on = true;
                }
                // The telescopic sight (game::weapon_scope): the camera at the objective, looking at the point the aim
                // ray hits (the reticle's centre is where the shot lands), its field the eyepiece's apparent size from
                // the eye divided by the magnification
                bool scope_on = false;
                Mat4 scope_model = identity();
                game::WeaponScope sc;
                if (show3d && !cine_on && !emu_mounted && hands[ph].valid && game::weapon_scope(held_weapon, sc) &&
                    scope_rt.ready(srgb)) {
                    Mat4 G = vrhands::gun_frame(hands[ph]);
                    auto at = [&](float y, float z, float out[3]) {
                        for (int r = 0; r < 3; r++) out[r] = G.m[r][1] * y + G.m[r][2] * z + G.m[r][3];
                    };
                    float eyep[3], obj[3], H[3], f[3], fl = 0;
                    at(sc.y, sc.z_eye, eyep);
                    at(sc.y, sc.z_obj, obj);
                    Mat4 mz = vrhands::pistol_muzzle(hands[ph]);
                    for (int r = 0; r < 3; r++) H[r] = mz.m[r][3] - mz.m[r][2] * aim_dist, f[r] = H[r] - obj[r], fl += f[r] * f[r];
                    fl = sqrtf(fl);
                    if (fl > 0.05f) {
                        for (float &x : f) x /= fl;
                        float up[3] = {G.m[0][1], G.m[1][1], G.m[2][1]};
                        float Zc[3] = {-f[0], -f[1], -f[2]};
                        float X[3] = {up[1] * Zc[2] - up[2] * Zc[1], up[2] * Zc[0] - up[0] * Zc[2], up[0] * Zc[1] - up[1] * Zc[0]};
                        float xl = sqrtf(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
                        if (xl > 1e-4f) {
                            for (float &x : X) x /= xl;
                            float Yc[3] = {Zc[1] * X[2] - Zc[2] * X[1], Zc[2] * X[0] - Zc[0] * X[2], Zc[0] * X[1] - Zc[1] * X[0]};
                            Mat4 cam = identity();
                            for (int r = 0; r < 3; r++) cam.m[r][0] = X[r], cam.m[r][1] = Yc[r], cam.m[r][2] = Zc[r], cam.m[r][3] = obj[r];
                            float ed = 0;
                            for (int r = 0; r < 3; r++) ed += (head_mat.m[r][3] - eyep[r]) * (head_mat.m[r][3] - eyep[r]);
                            ed = std::max(0.04f, sqrtf(ed));
                            float tn = tanf(atanf(sc.r_eye / ed)) / sc.mag;
                            Mat4 vp = mul(mat_frustum(-tn, tn, -tn, tn, 0.05f, 400.0f), mat_rigid_inverse(cam));
                            float clear[4] = {0, 0, 0, 1};
                            ctx->ClearRenderTargetView(scope_rt.rtv, clear);
                            ctx->ClearDepthStencilView(scope_rt.dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
                            ctx->OMSetRenderTargets(1, &scope_rt.rtv, scope_rt.dsv);
                            D3D11_VIEWPORT svp = {0, 0, (float)ScopeRT::SIZE, (float)ScopeRT::SIZE, 0, 1};
                            ctx->RSSetViewports(1, &svp);
                            scene::draw_world(mul(vp, s2l), srgb);
                            // the M84's reticle: a post from below up to the centre, a fine horizontal line; a small red
                            // dot where the shot lands
                            draw_quad(mul(mat_translate(0, -0.5f, 0), mat_scale(0.018f, 0.5f, 1)), black_srv(), false);
                            draw_quad(mat_scale(1.0f, 0.005f, 1), black_srv(), false);
                            draw_disc(mat_scale(0.022f, 0.022f, 1), solid_srv(0xff2020e0u));
                            scope_model = mul(G, mul(mat_translate(0, sc.y, sc.z_eye + 0.002f), mat_scale(sc.r_eye, sc.r_eye, 1)));
                            scope_on = true;
                            // (development) the snapshot's moment: the sight's picture as drawn (states/scope_*.bmp)
                            // and its geometry, to compare with where the shot goes
                            if (scope_dump) {
                                scope_dump = false;
                                D3D11_TEXTURE2D_DESC td;
                                scope_rt.tex->GetDesc(&td);
                                td.BindFlags = 0, td.Usage = D3D11_USAGE_STAGING, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                                ID3D11Texture2D *st = nullptr;
                                if (SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &st))) {
                                    ctx->CopyResource(st, scope_rt.tex);
                                    D3D11_MAPPED_SUBRESOURCE mp;
                                    if (SUCCEEDED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &mp))) {
                                        SYSTEMTIME tm;
                                        GetLocalTime(&tm);
                                        char nm[128];
                                        snprintf(nm, sizeof nm, "states/scope_%04d%02d%02d_%02d%02d%02d.bmp", tm.wYear, tm.wMonth, tm.wDay,
                                                 tm.wHour, tm.wMinute, tm.wSecond);
                                        const int W = ScopeRT::SIZE;
                                        if (FILE *bf = fopen(nm, "wb")) {
                                            unsigned char hd[54] = {'B', 'M'};
                                            auto put = [&](int o, uint32_t v) { for (int k = 0; k < 4; k++) hd[o + k] = (unsigned char)(v >> (8 * k)); };
                                            put(2, 54 + W * W * 3), put(10, 54), put(14, 40), put(18, W), put(22, W);
                                            hd[26] = 1, hd[28] = 24;
                                            fwrite(hd, 1, 54, bf);
                                            std::vector<unsigned char> row(W * 3);
                                            for (int y = W - 1; y >= 0; y--) {
                                                const unsigned char *src = (const unsigned char *)mp.pData + y * mp.RowPitch;
                                                for (int x = 0; x < W; x++) row[x * 3] = src[x * 4 + 2], row[x * 3 + 1] = src[x * 4 + 1], row[x * 3 + 2] = src[x * 4];
                                                fwrite(row.data(), 1, row.size(), bf);
                                            }
                                            fclose(bf);
                                        }
                                        ctx->Unmap(st, 0);
                                        // the centre's ray (from the objective) and the barrel's, in the scene
                                        Mat4 inv = mat_rigid_inverse(s2l);
                                        auto sp = [&](const float l[3], float w, float o[3]) {
                                            for (int r = 0; r < 3; r++) o[r] = inv.m[r][0] * l[0] + inv.m[r][1] * l[1] + inv.m[r][2] * l[2] + inv.m[r][3] * w;
                                        };
                                        float so[3], sd[3], bo[3], bd[3], md[3] = {-mz.m[0][2], -mz.m[1][2], -mz.m[2][2]}, mo[3] = {mz.m[0][3], mz.m[1][3], mz.m[2][3]};
                                        sp(obj, 1, so), sp(f, 0, sd), sp(mo, 1, bo), sp(md, 0, bd);
                                        float t1 = 0, t2 = 0;
                                        bool h1 = scene::raycast(so, sd, t1), h2 = scene::raycast(bo, bd, t2);
                                        logf("scope picture %s: aim_dist %.2f, eye %.3f m from the eyepiece, field +-%.4f; objective (scene) %.3f %.3f %.3f "
                                             "dir %.4f %.4f %.4f hits %d at %.2f; muzzle %.3f %.3f %.3f dir %.4f %.4f %.4f hits %d at %.2f",
                                             nm, aim_dist, ed, tn, so[0], so[1], so[2], sd[0], sd[1], sd[2], (int)h1, t1, bo[0], bo[1], bo[2],
                                             bd[0], bd[1], bd[2], (int)h2, t2);
                                    }
                                    st->Release();
                                }
                            }
                        }
                    }
                }
                auto draw_view = [&](ID3D11RenderTargetView *rtv, ID3D11DepthStencilView *dsv, int w, int h,
                                     const Mat4 &view_proj, int slot) {
                    float clear[4] = {0.0f, 0.0f, 0.0f, 1};
                    ctx->ClearRenderTargetView(rtv, clear);
                    ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
                    ctx->OMSetRenderTargets(1, &rtv, dsv);
                    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
                    ctx->RSSetViewports(1, &vp);
                    if (show3d) {
                        scene::draw_world(mul(view_proj, s2l), srgb);
                        if (blur_on) ghost_apply(slot, rtv, ghost_keep);
                        if (hud_srv && opt.hud && opt.hud_dist < 3) draw_quad(mul(view_proj, hud_model), hud_srv, true);
                        // cut-scene bands (test): black above and below the gaze, fixed to the head, a window of about
                        // +-30 degrees between them, as a film's letterbox: the player sees at once it is a scene
                        // the blink that joins the head to the player again (out of body, see detached)
                        if (black_srv() && blink_t != std::chrono::steady_clock::time_point{} &&
                            clk::now() - blink_t < std::chrono::milliseconds(160))
                            draw_quad(mul(view_proj, mul(head_mat, mul(mat_translate(0, 0, -0.06f), mat_scale(0.5f, 0.5f, 1)))),
                                      black_srv(), false);
                        if (cine_on && black_srv()) {
                            Mat4 hm = head_mat;
                            const float dist = 0.5f, edge = dist * 0.58f, h = 1.2f;  // window +-30 degrees
                            for (int b = -1; b <= 1; b += 2) {
                                Mat4 m = mul(hm, mul(mat_translate(0, b * (edge + h * 0.5f), -dist), mat_scale(2.5f, h * 0.5f, 1)));
                                draw_quad(mul(view_proj, m), black_srv(), false);
                            }
                        }
                    } else {
                        draw_quad(mul(view_proj, screen_model), game_srv, false);
                    }
                    if (vr_menu_open && grid_open && save_grid.srv)
                        draw_quad(mul(view_proj, mul(menu_pose, mat_scale(0.42f * SaveGrid::W / (float)SaveGrid::H, 0.42f, 1))),
                                  save_grid.srv, false);
                    else if (vr_menu_open && menu_panel.srv)
                        draw_quad(mul(view_proj, mul(menu_pose, mat_scale(0.4f, 0.25f, 1))), menu_panel.srv, false);
                    else if (show_hint && !show3d && hint_panel.srv)
                        draw_quad(mul(view_proj, mul(hint_pose, mat_scale(0.16f, 0.03f, 1))), hint_panel.srv, false);
                    if (clk::now() < snap_until && snap_panel.srv)
                        draw_quad(mul(view_proj, mul(snap_pose, mat_scale(0.3f, 0.04f, 1))), snap_panel.srv, false);
                    // hands and laser: in play (the laser if chosen) and on the virtual screen for menus (a 2D picture
                    // with something to point at); never in cut-scenes, whether shown in 3D or on the screen (a 3D
                    // picture the frontend could not place), nor in movies (one or two primitives)
                    // hands, pistol and laser only while playing; on the virtual screen only a small red dot where the
                    // pistol points (the title's NEW GAME and other light-gun menus are chosen by shooting at them), not
                    // in movies / full-screen pictures
                    if (show3d && !cine_on) {
                        // on a fixed gun the hands close round its handles
                        vrhands::HandState hd[2] = {hands[0], hands[1]};
                        if (emu_mounted)
                            for (auto &x : hd) x.squeeze = 1, x.trigger = std::max(x.trigger, 0.5f), x.ray_dot = false;
                        // the pistol's reload: the other hand drawn where it brings the magazine (not where it is)
                        if (mag_pose_on && mag_pose.blend > 0) {
                            vrhands::HandState &o = hd[1 - ph];
                            Mat4 rel = mul(mat_rigid_inverse(o.grip), o.aim);
                            o.grip = mag_pose.grip, o.aim = mul(mag_pose.grip, rel);
                            o.squeeze = std::max(o.squeeze, mag_pose.blend), o.trigger = std::max(o.trigger, mag_pose.blend * 0.8f);
                            o.open = 0, o.point = false;
                        }
                        // the Big Joe 5's pistol grip held: the weapon hand drawn round it (its grip at the gun's origin, turned
                        // as the gun; no second weapon in it)
                        if (xb_rear_vr && held_weapon == game::WPN_CROSSBOW) {
                            vrhands::HandState &o = hd[1 - ph];
                            Mat4 rel = mul(mat_rigid_inverse(o.grip), o.aim);
                            o.grip = mul(xb_rear_pose, mat_rigid_inverse(rel));
                            for (int r = 0; r < 3; r++) o.grip.m[r][3] = xb_rear_pose.m[r][3];
                            o.aim = mul(o.grip, rel);
                            o.pistol = true, o.no_gun = true, o.open = 0, o.point = false;
                        }
                        bool laser = opt.laser && held_weapon && !game::weapon_is_grenade(held_weapon);
                        vrhands::draw(view_proj, hd, laser ? ph : -1, srgb);
                        if (!frame_boxes.empty()) vrhands::draw_boxes(view_proj, frame_boxes.data(), (int)frame_boxes.size(), srgb);
                        for (auto &bd : g_belt_draw) vrhands::draw_model(view_proj, bd.first, bd.second, srgb);  // (the belt)
                        // the bottle bomb's rag burning (5 Dec): a small flame on its end, flickering, always rising
                        if (g_lighter_on) {  // (the lighter's flame: small, its own flicker)
                            static const auto t0l = std::chrono::steady_clock::now();
                            float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0l).count();
                            vrhands::draw_flame(view_proj, g_lighter_flame, t * 1.3f + 7.0f, 0.35f, srgb);
                        }
                        if (g_molotov_lit && held_weapon == game::WPN_BOTTLE && hd[ph].valid && hd[ph].pistol && !hd[ph].no_gun) {
                            const auto *pm = (const vrhands::PistolModel *)game::weapon_model(held_weapon);
                            if (pm && pm->flame) {
                                static const auto t0 = std::chrono::steady_clock::now();
                                float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
                                Mat4 F = mul(vrhands::model_frame(hd[ph]), mat_translate(pm->flame_p[0], pm->flame_p[1], pm->flame_p[2]));
                                float p[3] = {F.m[0][3], F.m[1][3], F.m[2][3]};
                                vrhands::draw_flame(view_proj, p, t, 1.0f, srgb);
                            }
                        }
                        if (scope_on) draw_disc(mul(view_proj, scope_model), scope_rt.srv);
                        // (6 Dec: only seen from its back - from the front, through the camera's body, its picture
                        // showed; the screen's +Z is towards its back)
                        float cam_side = 0;
                        for (int r = 0; r < 3; r++) cam_side += g_cam_screen.m[r][2] * (head_mat.m[r][3] - g_cam_screen.m[r][3]);
                        if (cam_screen_on && cam_side > 0) {
                            // the game's viewfinder zoomed to fill the screen: its window (x 38-477, y 14-220 of 512 x 240) to
                            // the screen's edges, its frame on the screen's frame (28/11)
                            if (g_cam_raised && game_srv)
                                draw_quad_uv(mul(view_proj, g_cam_screen), game_srv, false, vf_crop[0], vf_crop[1], vf_crop[2], vf_crop[3]);
                            else
                                draw_quad(mul(view_proj, g_cam_screen), cam_rt.srv, false);
                        }
                        // The HUD in the left palm (VR option; first tried on the back of the wrist, as a watch): the
                        // compass (with the health ring) and below it the ammunition, cut out of the game's HUD picture
                        // (512 x 256: the compass in 0-112 x 0-64, the ammunition in 380-500 x 0-28; its pixels 2:3,
                        // the 4:3 screen), on a dark plate. Grip space (OpenXR): -Z where the controller points, +Y the
                        // thumb; the left hand lies on the -X side of the handle, its fingers curled round to the +X
                        // side. The plate floats just past the curled fingers (4.5 cm out of the palm, +X) facing out
                        // of it: the palm turned to the face (the controller pointing up) reads it upright, its top
                        // where the controller points, its right away from the thumb.
                        if (hud_srv && opt.hud && opt.hud_dist == 3 && hands[0].valid) {
                            const Mat4 &W = hands[0].grip;
                            float R[3], U[3], N[3], C[3];
                            for (int r = 0; r < 3; r++) {
                                R[r] = -W.m[r][1], U[r] = -W.m[r][2], N[r] = W.m[r][0];
                                C[r] = W.m[r][3] + N[r] * 0.045f;
                            }
                            auto quad = [&](float up, float hw, float hh, float lift) {
                                Mat4 m = identity();
                                for (int r = 0; r < 3; r++)
                                    m.m[r][0] = R[r] * hw, m.m[r][1] = U[r] * hh, m.m[r][2] = N[r],
                                    m.m[r][3] = C[r] + U[r] * up + N[r] * lift;
                                return mul(view_proj, m);
                            };
                            const float cw = 0.030f, ch = cw / 1.17f, aw = 0.030f, ah = aw / 2.86f, gap = 0.003f;
                            const float top = ch + ah + gap * 0.5f;
                            draw_quad(quad(0, cw + 0.004f, top + 0.004f, 0), black_srv(), false);
                            draw_quad_uv(quad(top - ch, cw, ch, 0.001f), hud_srv, true, 0, 0, 112 / 512.0f, 64 / 256.0f);
                            draw_quad_uv(quad(-top + ah, aw, ah, 0.001f), hud_srv, true, 380 / 512.0f, 0, 500 / 512.0f, 28 / 256.0f);
                        }
                        // (development aid, off: shown only with PSXVR_BALL=1)
                        static const bool ball_on = getenv("PSXVR_BALL") != nullptr;
                        if (sim_ball_show && ball_on) vrhands::draw_ball(view_proj, sim_ball_pos, 0.035f, 0xff8a20, srgb);

                    }

                };
                for (uint32_t e = 0; e < nviews; e++) {
                    uint32_t idx;
                    XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                    xrAcquireSwapchainImage(eyes[e].sc, &ai, &idx);
                    XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                    wi.timeout = XR_INFINITE_DURATION;
                    xrWaitSwapchainImage(eyes[e].sc, &wi);
                    draw_view(eyes[e].imgs[idx].rtv, eyes[e].dsv, eyes[e].w, eyes[e].h,
                              mul(projection(views[e].fov, 0.03f, 400.0f), view_from_pose(views[e].pose)), (int)e);
                    XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                    xrReleaseSwapchainImage(eyes[e].sc, &ri);
                    pviews[e].pose = views[e].pose;
                    pviews[e].fov = views[e].fov;
                    pviews[e].subImage.swapchain = eyes[e].sc;
                    pviews[e].subImage.imageRect = {{0, 0}, {eyes[e].w, eyes[e].h}};
                }
                layer.space = space;
                layer.viewCount = nviews;
                layer.views = pviews.data();
                rendered = true;
                // The desktop window (for videos): its own view from the head, as wide as both eyes see together,
                // as tall as the window's 16:9 shape leaves; menus and movies fill it with the game's screen.
                if (mirror.ready() && !IsIconic(mirror.wnd)) {
                    mirror.fit(dev);
                    if (show3d) {
                        float l = 0, r = 0, mid = 0;
                        for (uint32_t e = 0; e < nviews; e++) {
                            l = std::min(l, tanf(views[e].fov.angleLeft));
                            r = std::max(r, tanf(views[e].fov.angleRight));
                            mid += (tanf(views[e].fov.angleUp) + tanf(views[e].fov.angleDown)) / (2.0f * nviews);
                        }
                        if (r - l < 0.1f) l = -1, r = 1;
                        float half = (r - l) / 2 * mirror.h / (float)mirror.w;
                        XrFovf fov = {atanf(l), atanf(r), atanf(mid + half), atanf(mid - half)};
                        draw_view(mirror.rtv, mirror.dsv, mirror.w, mirror.h,
                                  mul(projection(fov, 0.03f, 400.0f), mat_rigid_inverse(head_mat)), 3);
                    } else {
                        float black[4] = {0, 0, 0, 1};
                        ctx->ClearRenderTargetView(mirror.rtv, black);
                        ctx->OMSetRenderTargets(1, &mirror.rtv, nullptr);
                        D3D11_VIEWPORT vp = {0, 0, (float)mirror.w, (float)mirror.h, 0, 1};
                        ctx->RSSetViewports(1, &vp);
                        float sx = (4.0f / 3.0f) * mirror.h / mirror.w, sy = 1;  // the game's 4:3 picture
                        if (sx > 1) sy = 1 / sx, sx = 1;
                        draw_quad(mat_scale(sx, sy, 1), game_srv, false);
                        // the VR options over the game's picture, as in the headset (in Magic Carpet they were missing)
                        float pw = 0.62f * sx, ph = pw * 0.25f / 0.4f * mirror.w / mirror.h;
                        if (vr_menu_open && grid_open && save_grid.srv) {
                            float aspect = mirror.w / (float)mirror.h, gh = 0.92f, gw = gh * SaveGrid::W / (float)SaveGrid::H / aspect;
                            draw_quad(mat_scale(gw, gh, 1), save_grid.srv, false);
                        } else if (vr_menu_open && menu_panel.srv) {
                            draw_quad(mat_scale(pw, ph, 1), menu_panel.srv, false);
                        }
                    }
                    mirror.sc->Present(0, 0);
                }
            }
        }
        const XrCompositionLayerBaseHeader *layers[1] = {(XrCompositionLayerBaseHeader *)&layer};
        XrFrameEndInfo fe = {XR_TYPE_FRAME_END_INFO};
        fe.displayTime = fs.predictedDisplayTime;
        fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fe.layerCount = rendered ? 1 : 0;
        fe.layers = layers;
        xrEndFrame(sess, &fe);
    }
    emu.quit = true;
    if (emu_thread.joinable()) emu_thread.join();
    xrDestroySession(sess);
    xrDestroyInstance(inst);
    return 0;
}

// (development) the grid of saves as a picture: PSXVR_GRID_PREVIEW=out.bmp[,chosen index] (headless)
void save_grid_preview(const char *spec) { save_grid_preview_impl(spec); }
