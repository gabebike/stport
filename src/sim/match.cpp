#include "sim/match.hpp"

#include <algorithm>
#include <cmath>

namespace smash {

namespace {

int action_to_anim_idx(PlayerAction action, bool is_near) {
    int base = 0;
    switch (action) {
        case PlayerAction::Idle:          base = 0;  break;
        case PlayerAction::ServeWait:     base = 2;  break;
        case PlayerAction::ServeToss:     base = 4;  break;
        case PlayerAction::ServeSwing:    base = 40; break;
        case PlayerAction::RunUp:         base = 64; break;
        case PlayerAction::RunDown:       base = 66; break;
        case PlayerAction::RunRight:      base = 80; break;
        case PlayerAction::RunLeft:       base = 82; break;
        case PlayerAction::SwingForehand: base = 16; break;
        case PlayerAction::SwingBackhand: base = 22; break;
        case PlayerAction::SwingSmash:    base = 40; break;
        case PlayerAction::Dive:          base = 58; break;
        case PlayerAction::Celebrate:     base = 46; break;
    }
    return is_near ? base : (base + 1);
}

void set_player_action(PlayerState& p, const PlayerSpriteBank& bank, PlayerAction next, int hold_frames = 0) {
    const int next_anim = action_to_anim_idx(next, p.is_near);
    if (p.action != next || p.anim_idx != next_anim) {
        p.action = next;
        p.anim_idx = next_anim;
        p.anim_frame = 0;
        p.anim_tick = 0;
        p.action_timer = hold_frames;
        (void)bank;
    }
}

void advance_player_anim(PlayerState& p, const PlayerSpriteBank& bank) {
    const auto& an = bank.anim(p.anim_idx);
    if (an.num_frames <= 1) {
        return;
    }
    p.anim_tick += 1;
    const int dur = std::max<int>(1, static_cast<int>(an.duration));
    if (p.anim_tick >= dur) {
        p.anim_tick = 0;
        p.anim_frame += 1;
        if (p.anim_frame >= static_cast<int>(an.num_frames)) {
            p.anim_frame = std::min<int>(an.loop_frame, static_cast<int>(an.num_frames) - 1);
        }
    }
}

void predict_ball_landing(
    const BallState& ball,
    double target_half_sign, // +1 for near (z > 247), -1 for far (z < 247)
    double& out_x,
    double& out_z
) {
    BallState sim = ball;
    out_x = ball.x;
    out_z = ball.z;
    for (int f = 0; f < 90; ++f) {
        const double g = (sim.vy >= 0.0) ? sim.gravity_up : sim.gravity_down;
        sim.vy -= g;
        double scale = 1.0;
        if (sim.z < 200.0) scale = 0xCC / 256.0;
        else if (sim.z < 240.0) scale = 0xD9 / 256.0;
        else if (sim.z < 280.0) scale = 0xE6 / 256.0;
        else if (sim.z < 320.0) scale = 0xF3 / 256.0;

        sim.x += sim.vx * scale;
        sim.z += sim.vz * scale;
        sim.y += sim.vy;

        if ((target_half_sign < 0.0 && sim.z < 247.0) || (target_half_sign > 0.0 && sim.z > 247.0)) {
            out_x = sim.x;
            out_z = sim.z;
            if (sim.y <= 14.0) {
                break;
            }
        }
        if (sim.y <= 0.0) {
            out_x = sim.x;
            out_z = sim.z;
            break;
        }
    }
}

} // namespace

void MatchState::init(
    const PlayerSpriteBank& sprite_bank,
    int p1_char,
    int p2_char,
    int initial_court,
    bool demo_cpu_vs_cpu
) {
    court_id = std::clamp(initial_court, 0, 9);
    cpu_vs_cpu = demo_cpu_vs_cpu;
    set_characters(sprite_bank, p1_char, p2_char);
    reset_match(sprite_bank);
}

void MatchState::set_characters(const PlayerSpriteBank& sprite_bank, int p1_char, int p2_char) {
    const int n = static_cast<int>(sprite_bank.players().size());
    const int c1 = std::clamp(p1_char, 0, std::max(0, n - 1));
    const int c2 = std::clamp(p2_char, 0, std::max(0, n - 1));

    const auto& r1 = sprite_bank.players()[static_cast<size_t>(c1)];
    const auto& r2 = sprite_bank.players()[static_cast<size_t>(c2)];

    players[0].slot = 0;
    players[0].character_idx = c1;
    players[0].is_near = true;
    players[0].is_cpu = cpu_vs_cpu;
    players[0].is_left_handed = (r1.handedness != 0);
    players[0].move_speed = 1.65 + (static_cast<double>(r1.speed_x) - 30.0) * 0.04;

    players[1].slot = 1;
    players[1].character_idx = c2;
    players[1].is_near = false;
    players[1].is_cpu = true;
    players[1].is_left_handed = (r2.handedness != 0);
    players[1].move_speed = 1.55 + (static_cast<double>(r2.speed_x) - 30.0) * 0.035;
}

void MatchState::reset_match(const PlayerSpriteBank& sprite_bank) {
    points = {0, 0};
    games = {0, 0};
    sets = {0, 0};
    total_games_played = 0;
    server_slot = 0;
    serve_attempt = 1;
    banner_text = "PLAY!";
    banner_timer = 75;
    (void)sprite_bank;
    prepare_point();
}

void MatchState::prepare_point() {
    phase = MatchPhase::ServeWait;
    serve_must_cross_net = false;
    phase_timer = 0;

    // Even point sum = deuce court (server on right from their perspective)
    const bool even_pts = ((points[0] + points[1]) % 2) == 0;
    serve_from_right = even_pts;

    const double near_serve_x = serve_from_right ? 310.0 : 202.0;
    const double far_serve_x = serve_from_right ? 216.0 : 296.0;
    const double near_recv_x = serve_from_right ? 320.0 : 192.0;
    const double far_recv_x = serve_from_right ? 210.0 : 302.0;

    // Place near and far players according to which side each currently occupies
    if (players[0].is_near) {
        players[0].x = (server_slot == 0) ? near_serve_x : near_recv_x;
        players[0].z = (server_slot == 0) ? 344.0 : 340.0;
        players[1].x = (server_slot == 1) ? far_serve_x : far_recv_x;
        players[1].z = (server_slot == 1) ? 174.0 : 176.0;
    } else {
        players[0].x = (server_slot == 0) ? far_serve_x : far_recv_x;
        players[0].z = (server_slot == 0) ? 174.0 : 176.0;
        players[1].x = (server_slot == 1) ? near_serve_x : near_recv_x;
        players[1].z = (server_slot == 1) ? 344.0 : 340.0;
    }

    for (auto& pl : players) {
        pl.action = (pl.slot == server_slot) ? PlayerAction::ServeWait : PlayerAction::Idle;
        pl.anim_idx = action_to_anim_idx(pl.action, pl.is_near);
        pl.anim_frame = 0;
        pl.anim_tick = 0;
        pl.action_timer = 0;
        pl.swing_cooldown = 0;
    }

    const auto& srv = players[static_cast<size_t>(server_slot)];
    ball.active = false;
    ball.doubles_mode = doubles_lines;
    ball.x = srv.x + (srv.is_left_handed ? -6.0 : 6.0);
    ball.z = srv.z;
    ball.y = 14.0;
    ball.vx = 0.0;
    ball.vy = 0.0;
    ball.vz = 0.0;
    ball.bounce_count = 0;
    ball.last_call = (serve_attempt == 1) ? "1ST SERVE" : "2ND SERVE";
}

std::string MatchState::score_text() const {
    if (points[0] >= 3 && points[1] >= 3) {
        if (points[0] == points[1]) return "DEUCE";
        return (points[0] > points[1]) ? "ADV P1" : "ADV P2";
    }
    static constexpr const char* kPts[] = {"0", "15", "30", "40"};
    const char* s0 = kPts[std::clamp(points[0], 0, 3)];
    const char* s1 = kPts[std::clamp(points[1], 0, 3)];
    return std::string(s0) + "-" + s1;
}

MatchStepEvents MatchState::step(
    const AssetBundle& assets,
    const PlayerSpriteBank& sprite_bank,
    const InputState& p1_input
) {
    MatchStepEvents out;
    if (banner_timer > 0) {
        banner_timer -= 1;
    }

    auto award_point = [&](int winner_slot, const std::string& call_banner) {
        phase = MatchPhase::PointOver;
        phase_timer = 80;
        ball.active = false;
        serve_attempt = 1;

        points[static_cast<size_t>(winner_slot)] += 1;
        const int w = points[static_cast<size_t>(winner_slot)];
        const int l = points[static_cast<size_t>(1 - winner_slot)];

        std::string msg = call_banner;
        if (w >= 4 && (w - l) >= 2) {
            points = {0, 0};
            games[static_cast<size_t>(winner_slot)] += 1;
            total_games_played += 1;
            server_slot = 1 - server_slot;

            const int gw = games[static_cast<size_t>(winner_slot)];
            const int gl = games[static_cast<size_t>(1 - winner_slot)];
            if (gw >= 6 && (gw - gl) >= 2) {
                sets[static_cast<size_t>(winner_slot)] += 1;
                games = {0, 0};
                msg = (winner_slot == 0) ? "SET P1!" : "SET P2!";
                if (sets[static_cast<size_t>(winner_slot)] >= 2) {
                    phase = MatchPhase::MatchOver;
                    msg = (winner_slot == 0) ? "MATCH P1!" : "MATCH P2!";
                }
            } else if ((total_games_played % 2) == 0) {
                // Authentic Smash Tennis court side change every 2 games
                players[0].is_near = !players[0].is_near;
                players[1].is_near = !players[1].is_near;
                msg = "CHANGE COURT";
            } else {
                msg = (winner_slot == 0) ? "GAME P1!" : "GAME P2!";
            }
            out.sfx_win = true;
        }
        banner_text = msg;
        banner_timer = 75;
        set_player_action(players[static_cast<size_t>(winner_slot)], sprite_bank, PlayerAction::Celebrate, 75);
    };

    auto trigger_fault = [&]() {
        out.sfx_fault = true;
        if (serve_attempt == 1) {
            serve_attempt = 2;
            phase = MatchPhase::PointOver;
            phase_timer = 55;
            ball.active = false;
            banner_text = "FAULT!";
            banner_timer = 55;
            ball.last_call = "FAULT";
        } else {
            banner_text = "DBL FAULT!";
            ball.last_call = "DBL FAULT";
            award_point(1 - server_slot, "DBL FAULT!");
        }
    };

    // Handle PointOver / MatchOver pause
    if (phase == MatchPhase::PointOver || phase == MatchPhase::MatchOver) {
        phase_timer -= 1;
        for (auto& pl : players) {
            advance_player_anim(pl, sprite_bank);
        }
        if (phase_timer <= 0) {
            if (phase == MatchPhase::MatchOver) {
                reset_match(sprite_bank);
            } else {
                prepare_point();
            }
        }
        return out;
    }

    // Determine inputs for player 0 and player 1 (CPU or human)
    std::array<InputState, 2> inputs{};
    if (!players[0].is_cpu) {
        inputs[0] = p1_input;
    }
    for (int slot = 0; slot < 2; ++slot) {
        auto& pl = players[static_cast<size_t>(slot)];
        if (!pl.is_cpu) continue;

        InputState ai;
        if (phase == MatchPhase::ServeWait && server_slot == slot) {
            if (phase_timer > 40) {
                ai.hit_drive = true;
            }
        } else if (phase == MatchPhase::ServeToss && server_slot == slot) {
            if (ball.y >= 34.0 && ball.vy <= 0.4) {
                ai.hit_drive = true;
            }
        } else if (phase == MatchPhase::Rally) {
            const bool ball_to_me = pl.is_near ? (ball.vz > 0.0 || ball.z > 246.0) : (ball.vz < 0.0 || ball.z < 248.0);
            if (ball_to_me && ball.active) {
                double px = ball.x;
                double pz = ball.z;
                predict_ball_landing(ball, pl.is_near ? 1.0 : -1.0, px, pz);
                const double home_z = pl.is_near ? 336.0 : 178.0;
                const double tgt_x = std::clamp(px, 108.0, 404.0);
                const double tgt_z = pl.is_near
                    ? std::clamp(pz + 14.0, 268.0, 378.0)
                    : std::clamp(pz - 14.0, 146.0, 226.0);
                const double dx = tgt_x - pl.x;
                const double dz = tgt_z - pl.z;
                if (dx < -4.0) ai.left = true;
                if (dx > 4.0) ai.right = true;
                if (dz < -4.0) ai.up = true;
                if (dz > 4.0) ai.down = true;
                (void)home_z;

                const double dist_x = std::abs(ball.x - pl.x);
                const double dist_z = std::abs(ball.z - pl.z);
                if (dist_x < 20.0 && dist_z < 16.0 && ball.y < 34.0 && last_hitter_slot != slot && pl.swing_cooldown == 0) {
                    const auto& opp = players[static_cast<size_t>(1 - slot)];
                    ai.left = (opp.x > 256.0);
                    ai.right = (opp.x <= 256.0);
                    if (ball.y > 22.0 && std::abs(pl.z - 248.0) < 55.0) {
                        ai.hit_smash = true;
                    } else if (std::abs(opp.z - 248.0) < 42.0) {
                        ai.hit_lob = true;
                    } else {
                        ai.hit_drive = true;
                    }
                }
            } else {
                const double home_x = 256.0;
                const double home_z = pl.is_near ? 336.0 : 178.0;
                if (pl.x < home_x - 5.0) ai.right = true;
                if (pl.x > home_x + 5.0) ai.left = true;
                if (pl.z < home_z - 5.0) ai.down = true;
                if (pl.z > home_z + 5.0) ai.up = true;
            }
        }
        inputs[static_cast<size_t>(slot)] = ai;
    }

    phase_timer += 1;

    // ServeWait & ServeToss phases
    if (phase == MatchPhase::ServeWait || phase == MatchPhase::ServeToss) {
        auto& srv = players[static_cast<size_t>(server_slot)];
        const auto& sinp = inputs[static_cast<size_t>(server_slot)];
        const bool any_hit = sinp.hit_drive || sinp.hit_slice || sinp.hit_lob || sinp.hit_smash;

        if (phase == MatchPhase::ServeWait) {
            // Allow server lateral positioning before toss
            const double min_x = serve_from_right ? (srv.is_near ? 260.0 : 140.0) : (srv.is_near ? 140.0 : 260.0);
            const double max_x = serve_from_right ? (srv.is_near ? 372.0 : 252.0) : (srv.is_near ? 252.0 : 372.0);
            if (sinp.left) srv.x -= srv.move_speed * 0.7;
            if (sinp.right) srv.x += srv.move_speed * 0.7;
            srv.x = std::clamp(srv.x, min_x, max_x);
            ball.x = srv.x + (srv.is_left_handed ? -6.0 : 6.0);
            ball.z = srv.z;
            ball.y = 14.0;

            if (any_hit) {
                phase = MatchPhase::ServeToss;
                phase_timer = 0;
                ball.active = true;
                ball.x = srv.x + (srv.is_left_handed ? -6.0 : 6.0);
                ball.z = srv.z;
                ball.y = 16.0;
                ball.vx = 0.0;
                ball.vz = 0.0;
                ball.vy = 2.65;
                ball.gravity_up = 0.09;
                ball.gravity_down = 0.09;
                ball.bounce_count = 0;
                set_player_action(srv, sprite_bank, PlayerAction::ServeToss, 20);
            }
        } else {
            // ServeToss: update ball vertical toss arc
            ball.vy -= 0.09;
            ball.y += ball.vy;

            if (ball.y <= 0.0) {
                // Missed toss -> Fault!
                ball.y = 0.0;
                trigger_fault();
                return out;
            }

            if (any_hit && phase_timer > 8 && ball.y >= 18.0) {
                // Strike serve diagonally into opposite service box
                const double dir_near_to_far = srv.is_near ? -1.0 : 1.0;
                const double tgt_z = srv.is_near ? 222.0 : 272.0;
                double tgt_x = (srv.x > 256.0) ? 205.0 : 307.0;
                if (sinp.left) tgt_x -= 22.0;
                if (sinp.right) tgt_x += 22.0;
                (void)dir_near_to_far;

                ball.launch_shot(ShotType::Serve, srv.x, ball.y, srv.z, tgt_x, tgt_z);
                phase = MatchPhase::Rally;
                phase_timer = 0;
                last_hitter_slot = server_slot;
                serve_must_cross_net = true;
                srv.swing_cooldown = 18;
                set_player_action(srv, sprite_bank, PlayerAction::ServeSwing, 22);
                out.sfx_hit = true;
            }
        }

        for (auto& pl : players) {
            advance_player_anim(pl, sprite_bank);
        }
        return out;
    }

    // Rally phase: move players & check swings
    for (int slot = 0; slot < 2; ++slot) {
        auto& pl = players[static_cast<size_t>(slot)];
        const auto& inp = inputs[static_cast<size_t>(slot)];

        if (pl.swing_cooldown > 0) pl.swing_cooldown -= 1;
        if (pl.action_timer > 0) pl.action_timer -= 1;

        double dx = 0.0;
        double dz = 0.0;
        if (inp.left) dx -= 1.0;
        if (inp.right) dx += 1.0;
        if (inp.up) dz -= 1.0;
        if (inp.down) dz += 1.0;

        if (dx != 0.0 && dz != 0.0) {
            dx *= 0.7071;
            dz *= 0.7071;
        }

        const double speed_scale = (pl.action_timer > 0) ? 0.55 : 1.0;
        pl.x = std::clamp(pl.x + dx * pl.move_speed * speed_scale, 70.0, 442.0);
        if (pl.is_near) {
            pl.z = std::clamp(pl.z + dz * pl.move_speed * speed_scale * 0.85, 256.0, 405.0);
        } else {
            pl.z = std::clamp(pl.z + dz * pl.move_speed * speed_scale * 0.85, 118.0, 240.0);
        }

        if (pl.action_timer == 0) {
            if (std::abs(dx) > 0.1 || std::abs(dz) > 0.1) {
                if (std::abs(dx) >= std::abs(dz)) {
                    set_player_action(pl, sprite_bank, (dx < 0.0) ? PlayerAction::RunLeft : PlayerAction::RunRight);
                } else {
                    set_player_action(pl, sprite_bank, (dz < 0.0) ? PlayerAction::RunUp : PlayerAction::RunDown);
                }
            } else {
                set_player_action(pl, sprite_bank, PlayerAction::Idle);
            }
        }

        const bool want_hit = inp.hit_drive || inp.hit_slice || inp.hit_lob || inp.hit_smash;
        if (want_hit && pl.swing_cooldown == 0) {
            const bool forehand = pl.is_left_handed ? (ball.x <= pl.x) : (ball.x >= pl.x);
            PlayerAction swing_act = forehand ? PlayerAction::SwingForehand : PlayerAction::SwingBackhand;
            if (inp.hit_smash || (ball.y > 22.0 && std::abs(pl.z - 248.0) < 55.0)) {
                swing_act = PlayerAction::SwingSmash;
            }
            set_player_action(pl, sprite_bank, swing_act, 16);
            pl.swing_cooldown = 16;

            // Check ball hit box (cannot double-hit own shot before crossing net/opponent hits)
            const double hit_dx = std::abs(ball.x - pl.x);
            const double hit_dz = std::abs(ball.z - pl.z);
            if (ball.active && last_hitter_slot != slot && hit_dx < 24.0 && hit_dz < 18.0 && ball.y < 38.0) {
                ShotType st = ShotType::Drive;
                if (inp.hit_lob) st = ShotType::Lob;
                else if (inp.hit_slice) st = ShotType::Slice;

                double tgt_x = 256.0;
                if (inp.left) tgt_x = pl.is_near ? 148.0 : 158.0;
                else if (inp.right) tgt_x = pl.is_near ? 364.0 : 354.0;
                else tgt_x = 256.0 + (pl.x - 256.0) * -0.45;

                double tgt_z = pl.is_near ? 194.0 : 318.0;
                if (inp.up) tgt_z = pl.is_near ? 182.0 : 284.0;
                if (inp.down) tgt_z = pl.is_near ? 226.0 : 332.0;

                ball.launch_shot(st, ball.x, std::max(8.0, ball.y), ball.z, tgt_x, tgt_z);
                last_hitter_slot = slot;
                serve_must_cross_net = false;
                out.sfx_hit = true;
            }
        }

        advance_player_anim(pl, sprite_bank);
    }

    // Step ball physics using active court restitution ($0166/$0168)
    const auto& court = assets.courts[static_cast<size_t>(std::clamp(court_id, 0, static_cast<int>(assets.courts.size()) - 1))];
    const auto bev = ball.step(assets, court.bounce_h_0166, court.bounce_v_0168);

    if (bev.hit_net) {
        out.sfx_net = true;
        if (serve_must_cross_net) {
            trigger_fault();
            return out;
        }
        award_point(1 - last_hitter_slot, "NET!");
        return out;
    }

    if (bev.bounced) {
        out.sfx_bounce = true;
        if (ball.bounce_count == 1) {
            bool near_side = false;
            const CourtZone zone = assets.lookup_court_zone(
                static_cast<int>(std::lround(ball.x)),
                static_cast<int>(std::lround(ball.z)),
                nullptr,
                &near_side
            );
            const auto& hitter = players[static_cast<size_t>(last_hitter_slot)];
            const bool landed_on_hitter_side = (near_side == hitter.is_near);

            if (serve_must_cross_net) {
                // Must land in opponent's opposite service box!
                const bool correct_lr = (hitter.x > 256.0) ? (ball.x <= 258.0) : (ball.x >= 254.0);
                if (landed_on_hitter_side || zone != CourtZone::ServiceBox || !correct_lr) {
                    trigger_fault();
                    return out;
                }
                serve_must_cross_net = false;
                serve_attempt = 1;
            } else {
                const bool in_bounds = (zone == CourtZone::ServiceBox) ||
                                       (zone == CourtZone::BackcourtIn) ||
                                       (doubles_lines && zone == CourtZone::DoublesAlley);
                if (!in_bounds || landed_on_hitter_side) {
                    out.sfx_out = true;
                    award_point(1 - last_hitter_slot, "OUT!");
                    return out;
                }
            }
        } else if (ball.bounce_count >= 2) {
            // Double bounce -> hitter wins the point
            award_point(last_hitter_slot, "POINT!");
            return out;
        }
    }

    if (!ball.active && phase == MatchPhase::Rally) {
        award_point(1 - last_hitter_slot, "OUT!");
    }

    return out;
}

} // namespace smash
