#pragma once

#include "assets/asset_loader.hpp"
#include "sim/ball.hpp"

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
    void draw_ball(const BallState& ball, int cam_x, int cam_y);
    void draw_player_preview(int cam_x, int cam_y);
    void draw_text(int x, int y, const std::string& text, SDL_Color tint = {255, 255, 255, 255});
    void draw_hud_panel(
        const CourtSpec& court,
        bool doubles_mode,
        const BallState& ball,
        int cam_x,
        int cam_y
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
    SDL_Texture* female_body_tex_ = nullptr;
    SDL_Texture* head_tex_ = nullptr;
};

} // namespace smash
