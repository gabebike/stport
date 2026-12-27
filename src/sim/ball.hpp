#pragma once

#include "assets/asset_loader.hpp"

#include <cstdint>
#include <string>

namespace smash {

enum class ShotType {
    Drive,
    Slice,
    Lob,
    Serve,
};

struct BallStepEvents {
    bool bounced = false;
    bool hit_net = false;
    bool clipped_net_cord = false;
    std::string call_text;
};

struct BallState {
    double x = 256.0;
    double y = 0.0;
    double z = 325.0;
    double vx = 0.0;
    double vy = 0.0;
    double vz = 0.0;
    double gravity_up = 0.11;
    double gravity_down = 0.07;
    bool active = false;
    bool doubles_mode = true;
    int bounce_count = 0;
    std::string last_call = "READY";

    void launch_shot(ShotType type, double from_x, double from_y, double from_z, double target_x, double target_z);
    BallStepEvents step(const AssetBundle& assets, uint16_t bounce_h_0166, uint16_t bounce_v_0168);
};

} // namespace smash
