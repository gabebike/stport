#pragma once

#include "assets/asset_loader.hpp"
#include "render/player_sprite.hpp"
#include "sim/ball.hpp"

#include <array>
#include <string>

namespace smash {

enum class MatchPhase {
    ServeWait,
    ServeToss,
    Rally,
    PointOver,
    MatchOver,
};

enum class PlayerAction {
    Idle,
    ServeWait,
    ServeToss,
    ServeSwing,
    RunUp,
    RunDown,
    RunLeft,
    RunRight,
    SwingForehand,
    SwingBackhand,
    SwingSmash,
    Dive,
    Celebrate,
};

struct PlayerState {
    int slot = 0;               // 0 = bottom/near (P1), 1 = top/far (CPU/P2)
    int character_idx = 0;
    bool is_near = true;
    bool is_cpu = false;
    bool is_left_handed = false;
    double x = 256.0;
    double z = 340.0;
    double move_speed = 2.0;

    PlayerAction action = PlayerAction::Idle;
    int anim_idx = 0;
    int anim_frame = 0;
    int anim_tick = 0;
    int action_timer = 0;
    int swing_cooldown = 0;
};

struct InputState {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool hit_drive = false;
    bool hit_slice = false;
    bool hit_lob = false;
    bool hit_smash = false;
};

struct MatchStepEvents {
    bool sfx_hit = false;
    bool sfx_bounce = false;
    bool sfx_net = false;
    bool sfx_out = false;
    bool sfx_fault = false;
    bool sfx_win = false;
};

struct MatchState {
    int court_id = 0;
    bool doubles_lines = false;
    bool cpu_vs_cpu = false;

    MatchPhase phase = MatchPhase::ServeWait;
    int server_slot = 0;        // 0 or 1
    int last_hitter_slot = 0;
    int serve_attempt = 1;      // 1 or 2
    bool serve_from_right = true;
    bool serve_must_cross_net = false;
    int phase_timer = 0;
    int banner_timer = 0;
    std::string banner_text;

    std::array<int, 2> points{0, 0}; // 0, 1(15), 2(30), 3(40), 4(AD)
    std::array<int, 2> games{0, 0};
    std::array<int, 2> sets{0, 0};
    int total_games_played = 0;

    std::array<PlayerState, 2> players;
    BallState ball;

    void init(const PlayerSpriteBank& sprite_bank, int p1_char, int p2_char, int initial_court, bool demo_cpu_vs_cpu = false);
    void set_characters(const PlayerSpriteBank& sprite_bank, int p1_char, int p2_char);
    void reset_match(const PlayerSpriteBank& sprite_bank);
    void prepare_point();

    MatchStepEvents step(const AssetBundle& assets, const PlayerSpriteBank& sprite_bank, const InputState& p1_input);
    std::string score_text() const;
};

} // namespace smash
