#include "sim/ball.hpp"

#include <algorithm>
#include <cmath>

namespace smash {

namespace {

double z_depth_scale(double z) {
    // Exact thresholds from $81:925E..$81:928B in ROM
    if (z < 200.0) return 0xCC / 256.0;
    if (z < 240.0) return 0xD9 / 256.0;
    if (z < 280.0) return 0xE6 / 256.0;
    if (z < 320.0) return 0xF3 / 256.0;
    return 1.0;
}

} // namespace

void BallState::launch_shot(
    ShotType type,
    double from_x,
    double from_y,
    double from_z,
    double target_x,
    double target_z
) {
    x = from_x;
    y = from_y;
    z = from_z;
    bounce_count = 0;
    active = true;

    double frames = 44.0;
    switch (type) {
        case ShotType::Drive:
            gravity_up = 0.135;   // Faster climb / dip (topspin feel via G1 > G2)
            gravity_down = 0.075;
            frames = 40.0;
            vy = 2.6;
            last_call = "DRIVE";
            break;
        case ShotType::Slice:
            gravity_up = 0.065;
            gravity_down = 0.095;
            frames = 54.0;
            vy = 1.9;
            last_call = "SLICE";
            break;
        case ShotType::Lob:
            gravity_up = 0.095;
            gravity_down = 0.095;
            frames = 78.0;
            vy = 3.7;
            last_call = "LOB";
            break;
        case ShotType::Serve:
            gravity_up = 0.125;
            gravity_down = 0.080;
            frames = 36.0;
            vy = 1.65;
            last_call = "SERVE";
            break;
    }

    // Approximate compensating inverse depth scale so shots reach target_x/target_z reliably
    const double mid_scale = z_depth_scale(0.5 * (from_z + target_z));
    vx = (target_x - from_x) / (frames * mid_scale);
    vz = (target_z - from_z) / (frames * mid_scale);
}

BallStepEvents BallState::step(const AssetBundle& assets, uint16_t bounce_h_0166, uint16_t bounce_v_0168) {
    BallStepEvents events;
    if (!active) {
        return events;
    }

    const double prev_z = z;

    // Dual gravity ($81:922D): G1 while ascending (vy >= 0), G2 while descending (vy < 0)
    const double g = (vy >= 0.0) ? gravity_up : gravity_down;
    vy -= g;

    const double scale = z_depth_scale(z);
    x += vx * scale;
    z += vz * scale;
    y += vy;

    // Net collision ($81:9775): Z = 0xF9 (249) moving far, 0xF5 (245) moving near; width singles [128,384) / doubles [104,408)
    const double net_z = (vz < 0.0) ? 249.0 : 245.0;
    const bool crossed_net = ((prev_z < net_z && z >= net_z) || (prev_z > net_z && z <= net_z));
    const double min_net_x = doubles_mode ? 104.0 : 128.0;
    const double max_net_x = doubles_mode ? 408.0 : 384.0;
    if (crossed_net && x >= min_net_x && x < max_net_x && y < 16.0) {
        z = prev_z;
        if (y >= 15.0) {
            events.clipped_net_cord = true;
            vx *= 0.85;
            vz *= 0.85;
            vy = std::max(vy, 0.8);
            last_call = "NET CORD";
            events.call_text = last_call;
        } else {
            events.hit_net = true;
            vz = -vz * 0.28;
            vx *= 0.35;
            vy = std::min(vy, 0.2);
            last_call = "NET!";
            events.call_text = last_call;
        }
    }

    // Ground bounce ($81:980E & per-court $0166/$0168)
    if (y <= 0.0) {
        y = 0.0;
        if (std::abs(vy) > 0.35) {
            const double rh = static_cast<double>(bounce_h_0166) / 256.0;
            const double rv = static_cast<double>(bounce_v_0168) / 256.0;
            vx *= rh;
            vz *= rh;
            vy = -vy * rv;
            events.bounced = true;
            bounce_count += 1;

            if (bounce_count == 1) {
                bool is_line = false;
                const CourtZone zone = assets.lookup_court_zone(
                    static_cast<int>(std::lround(x)),
                    static_cast<int>(std::lround(z)),
                    &is_line
                );
                if (zone == CourtZone::ServiceBox) {
                    last_call = is_line ? "LINE IN!" : "SERVICE IN";
                } else if (zone == CourtZone::BackcourtIn) {
                    last_call = is_line ? "LINE IN!" : "IN";
                } else if (zone == CourtZone::DoublesAlley) {
                    last_call = doubles_mode ? "DOUBLES IN" : "OUT";
                } else {
                    last_call = "OUT";
                }
                events.call_text = last_call;
            }
        } else {
            vy = 0.0;
            vx *= 0.85;
            vz *= 0.85;
            if (std::abs(vx) < 0.04 && std::abs(vz) < 0.04) {
                active = false;
            }
        }
    }

    // Clamp to 512x512 world bounds
    if (x < 8.0 || x > 504.0 || z < 8.0 || z > 504.0) {
        active = false;
        last_call = "OUT OF PLAY";
        events.call_text = last_call;
    }

    return events;
}

} // namespace smash
