// VR models of the weapons held in the hand (vrhands::PistolModel): built in code from measures, since the game's own
// first-person weapon is drawn for a fixed camera (arms included) and does not make an object to hold.
#pragma once
#include <cstdint>

#include "../vr/vr_hands.h"

namespace weapons {
const vrhands::PistolModel *garand();   // M1 Garand: 1.107 m, wooden stock, held at the wrist of the stock
const vrhands::PistolModel *mp40();     // MP 40: 0.833 m with the stock unfolded, held at the pistol grip
const vrhands::PistolModel *winchester();  // Winchester 1897 trench gun: 1.0 m, held at the wrist of the stock
const vrhands::PistolModel *grenade();
const vrhands::PistolModel *stick_grenade();  // Model 24 Stielhandgranate: 36.5 cm, held by the handle, the head up
const vrhands::PistolModel *springfield();  // Springfield M1903A4 with the M84 sight: 1.097 m, held at the wrist
// the M84's axis height, its eyepiece's and objective's z, the eyepiece's glass radius (model frame, metres)
bool springfield_scope(float &y, float &z_eye, float &z_obj, float &r_eye);
const vrhands::PistolModel *gewehr43();  // Gewehr 43 with the ZF 4: 1.117 m, held at the wrist (Underground's sniper rifle, type 5)
bool g43_scope(float &y, float &z_eye, float &z_obj, float &r_eye);  // (the ZF 4's, as springfield_scope)
const vrhands::PistolModel *bazooka();  // M9A1 Bazooka: 1.55 m, held at the pistol grip, the tube over the shoulder (type 2)
const vrhands::PistolModel *thompson();  // Thompson M1: 0.813 m, held at the pistol grip
const vrhands::PistolModel *bar();  // BAR M1918A2: 1.214 m, held at the wrist of the stock (type 11)
const vrhands::PistolModel *p38();
const vrhands::PistolModel *m1911();  // Colt M1911A1: 0.210 m, held at the grip (type 8)     // Walther P38: 0.216 m, held at the grip
const vrhands::PistolModel *ppk();     // Walther PPK with its suppressor: 0.29 m, held at the grip
// Underground's own (no photo traced: the real weapons' measures, see weapons.cpp)
const vrhands::PistolModel *panzerfaust();
const vrhands::PistolModel *panzerfaust_empty();  // the same fired: its tube alone    // Panzerfaust 60: 1.04 m, the tube held under its sight, the warhead ahead
const vrhands::PistolModel *panzerschreck();  // RPzB 54: 1.64 m, 88 mm, held at the pistol grip, over the shoulder (unused: type 14 is the crossbow)
const vrhands::PistolModel *crossbow();       // Big Joe 5: the frame 16 in (0.406 m) across, held at the pistol grip and the fore grip
// The crossbow's moving parts (model frame, metres; 30/11, from "Big Joe 5 new.jpg"): the upper front bar's z, the end
// posts' x, the dart's axis height; the bridging piece's z forward (at rest) and wound back to the lock; the dart's length
// (13 7/8 in); the windlass's axle (on the right) and its handle's arm, the turns that wind it back; the bundles' inner
// ends (where the cords start)
constexpr float CB_ZF = -0.3354f, CB_XP = 0.203f, CB_DART_Y = 0.079f;
constexpr float CB_CARRIER_FWD = -0.2685f, CB_CARRIER_BACK = -0.0455f, CB_DART_LEN = 0.352f;
constexpr float CB_CRANK_X = 0.043f, CB_CRANK_Y = 0.091f, CB_CRANK_Z = 0.0377f, CB_CRANK_ARM = 0.077f, CB_CRANK_TURNS = 4.0f;
constexpr float CB_BUNDLE_X = 0.118f, CB_BUNDLE_Z = -0.290f;
// the rear sight's sliding crosspiece: its middle's height (set in the headset 30/11 with PSXVR_SIGHT_TUNE: 0.1514 m,
// 5.2 mm over the photo's y 1440 - the sights then meet the dart's line), its z (x 647.5); the uprights' span
constexpr float CB_SIGHT_Y = 0.1514f, CB_SIGHT_Z = 0.02113f, CB_SIGHT_LO = 0.1120f, CB_SIGHT_HI = 0.1720f;
const vrhands::PistolModel *bottle();         // a bottle bomb: 30 cm, a rag in its neck, held round the body
const vrhands::PistolModel *sten();           // Sten Mk II: 0.762 m, the magazine out to the left, held at the trigger
const vrhands::PistolModel *stg44();          // Sturmgewehr 44: 0.94 m, held at the pistol grip
const vrhands::PistolModel *papers();  // the identity papers: a folded card held in the fist
// how far the papers are shown (0 folded, upright in the fist .. 1 hanging open below the hand, facing the player)
void set_papers_shown(float t);
// the papers wear the game's own texture once it is found in this VRAM (1024 x 512 halfwords); true when it is
bool papers_texture(const uint16_t *vram);
// how far the Winchester's slide is pulled back (metres, 0..0.09): the model's slide moves with it
void set_winchester_slide(float back_m);  // Mk 2 hand grenade: 11.4 cm with the fuze, held in the fist
}
