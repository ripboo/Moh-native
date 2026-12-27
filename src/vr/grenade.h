// Hand grenade thrown with the arm (vr_main.cpp): what a real grenade let go from the hand would do.
#pragma once

struct GrenadeThrow {
    bool ok;          // a throw (the hand moved at 1.2 m/s or more at the release)
    float speed;      // m/s at the release (mean over the last 60 ms)
    float elev;       // radians above the horizontal
    float yaw_local;  // LOCAL heading of the throw
    float sim_m;      // where a real grenade would land (metres, from 1.4 m above flat ground)
    float peak;       // highest hand speed seen on the path (log only)
    float pos[3];     // LOCAL position of the release (the last sample)
    float vel[3];     // LOCAL velocity of the simulated grenade (m/s, the speed counted as speed)
};
// ts: times (s), ps: positions (x y z per sample, LOCAL metres); the last sample is the release
GrenadeThrow grenade_from_path(const float *ts, const float *ps, int n);
