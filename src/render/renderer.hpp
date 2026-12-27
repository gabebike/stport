#pragma once

#include "assets/asset_loader.hpp"
#include "render/player_sprite.hpp"
#include "sim/ball.hpp"
#include "sim/match.hpp"

#include <SDL.h>
#include <string>
#include <vector>

namespace smash {

constexpr int kSnesWidth = 256;
constexpr int kSnesHeight = 224;

class SnesRenderer {
public:
    SnesRenderer() = default;
    ~SnesRenderer();

    SnesRenderer(const SnesRenderer&) = delete;
    SnesRenderer& operator=(const SnesRenderer&) = delete;

    bool init(const AssetBundle& assets, std::string& err);
    void shutdown();

    void begin_frame();
    void draw_court(int court_id, bool doubles_mode, int cam_x, int cam_y);
    void draw_match_entities(
        const MatchState& match,
        PlayerSpriteBank& sprite_bank,
        int cam_x,
        int cam_y
    );
    void draw_ball(const BallState& ball, int cam_x, int cam_y);
    void draw_player(
        const PlayerState& player,
        PlayerSpriteBank& sprite_bank,
        int cam_x,
        int cam_y
    );
    void draw_text(int x, int y, const std::string& text, SDL_Color tint = {255, 255, 255, 255});
    void draw_match_hud(
        const MatchState& match,
        const CourtSpec& court,
        const PlayerSpriteBank& sprite_bank
    );
    void present();

private:
    struct CourtTextures {
        SDL_Texture* doubles_tex = nullptr;
        SDL_Texture* singles_tex = nullptr;
    };

    SDL_Texture* create_texture(const RawImage& img);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* snes_target_ = nullptr;

    std::vector<CourtTextures> court_textures_;
    SDL_Texture* font_tex_ = nullptr;
    SDL_Texture* ball_tex_ = nullptr;
    SDL_Texture* obj_common_tex_ = nullptr;
};

} // namespace smash
