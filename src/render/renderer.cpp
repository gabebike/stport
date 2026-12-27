#include "render/renderer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace smash {

SnesRenderer::~SnesRenderer() {
    shutdown();
}

SDL_Texture* SnesRenderer::create_texture(const RawImage& img) {
    if (!renderer_ || img.width == 0 || img.height == 0) {
        return nullptr;
    }
    SDL_Texture* tex = SDL_CreateTexture(
        renderer_,
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STATIC,
        static_cast<int>(img.width),
        static_cast<int>(img.height)
    );
    if (!tex) {
        return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, img.rgba.data(), static_cast<int>(img.width * 4));
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    return tex;
}

bool SnesRenderer::init(const AssetBundle& assets, std::string& err) {
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0"); // Crisp nearest-neighbor SNES pixels

    window_ = SDL_CreateWindow(
        "Smash Tennis (SNES Native PC Port)",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        kSnesWidth * 4,
        kSnesHeight * 4,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE
    );
    if (!window_) {
        err = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        return false;
    }

    renderer_ = SDL_CreateRenderer(
        window_,
        -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );
    if (!renderer_) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        err = std::string("SDL_CreateRenderer failed: ") + SDL_GetError();
        return false;
    }

    SDL_RenderSetLogicalSize(renderer_, kSnesWidth, kSnesHeight);

    snes_target_ = SDL_CreateTexture(
        renderer_,
        SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_TARGET,
        kSnesWidth,
        kSnesHeight
    );
    if (!snes_target_) {
        err = std::string("Failed to create 256x224 render target: ") + SDL_GetError();
        return false;
    }

    court_textures_.reserve(assets.courts.size());
    for (const auto& court : assets.courts) {
        CourtTextures ct;
        ct.doubles_tex = create_texture(court.doubles_img);
        ct.singles_tex = create_texture(court.singles_img);
        if (!ct.doubles_tex || !ct.singles_tex) {
            err = "Failed to upload court texture for " + court.label;
            return false;
        }
        court_textures_.push_back(ct);
    }

    font_tex_ = create_texture(assets.font_img);
    ball_tex_ = create_texture(assets.ball_img);
    obj_common_tex_ = create_texture(assets.obj_common_img);
    female_body_tex_ = create_texture(assets.female_body_img);
    head_tex_ = create_texture(assets.head_img);

    if (!font_tex_ || !ball_tex_ || !obj_common_tex_ || !female_body_tex_ || !head_tex_) {
        err = "Failed to upload extracted sprite/font textures";
        return false;
    }

    return true;
}

void SnesRenderer::shutdown() {
    for (auto& ct : court_textures_) {
        if (ct.doubles_tex) SDL_DestroyTexture(ct.doubles_tex);
        if (ct.singles_tex) SDL_DestroyTexture(ct.singles_tex);
    }
    court_textures_.clear();

    auto destroy = [](SDL_Texture*& t) {
        if (t) {
            SDL_DestroyTexture(t);
            t = nullptr;
        }
    };
    destroy(font_tex_);
    destroy(ball_tex_);
    destroy(obj_common_tex_);
    destroy(female_body_tex_);
    destroy(head_tex_);
    destroy(snes_target_);

    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
}

void SnesRenderer::begin_frame() {
    SDL_SetRenderTarget(renderer_, snes_target_);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
}

void SnesRenderer::draw_court(int court_id, bool doubles_mode, int cam_x, int cam_y) {
    if (court_id < 0 || court_id >= static_cast<int>(court_textures_.size())) {
        return;
    }
    SDL_Texture* tex = doubles_mode
        ? court_textures_[court_id].doubles_tex
        : court_textures_[court_id].singles_tex;

    const int clamped_x = std::clamp(cam_x, 0, 512 - kSnesWidth);
    const int clamped_y = std::clamp(cam_y, 0, 512 - kSnesHeight);

    SDL_Rect src{clamped_x, clamped_y, kSnesWidth, kSnesHeight};
    SDL_Rect dst{0, 0, kSnesWidth, kSnesHeight};
    SDL_RenderCopy(renderer_, tex, &src, &dst);
}

void SnesRenderer::draw_ball(const BallState& ball, int cam_x, int cam_y) {
    // Draw shadow from obj_common_tex (tile row 4 col 3..5 in 16-tile sheet -> small/med shadow)
    const int sx = static_cast<int>(std::lround(ball.x)) - cam_x;
    const int sy = static_cast<int>(std::lround(ball.z)) - cam_y;

    SDL_Rect shadow_src{3 * 8, 4 * 8, 8, 8};
    SDL_Rect shadow_dst{sx - 4, sy - 4, 8, 8};
    SDL_RenderCopy(renderer_, obj_common_tex_, &shadow_src, &shadow_dst);

    // Select ball tile size from height & Z depth ($81:8D85 has 11 columns x 2 rows of 8x8 ball frames)
    const int size_frame = std::clamp(static_cast<int>((ball.z - 160.0) / 48.0), 0, 2);
    const int ball_y_px = static_cast<int>(std::lround(ball.z - ball.y)) - cam_y;

    SDL_Rect ball_src{size_frame * 8, 0, 8, 8};
    SDL_Rect ball_dst{sx - 4, ball_y_px - 4, 8, 8};
    SDL_RenderCopy(renderer_, ball_tex_, &ball_src, &ball_dst);
}

void SnesRenderer::draw_player_preview(int cam_x, int cam_y) {
    // Draw chair umpire sprite from extracted court0 obj_4000 (sitting umpire + chair tiles)
    // and sample player sprite tiles from extracted bank_8C/bank_86 to verify OAM rendering.
    const int ump_x = 390 - cam_x;
    const int ump_y = 224 - cam_y;
    SDL_Rect ump_src{0, 6 * 8, 24, 24};
    SDL_Rect ump_dst{ump_x, ump_y, 24, 24};
    SDL_RenderCopy(renderer_, obj_common_tex_, &ump_src, &ump_dst);
}

void SnesRenderer::draw_text(int x, int y, const std::string& text, SDL_Color tint) {
    SDL_SetTextureColorMod(font_tex_, tint.r, tint.g, tint.b);
    int cx = x;
    for (unsigned char raw_ch : text) {
        const unsigned char ch = static_cast<unsigned char>(std::toupper(raw_ch));
        if (ch >= 0x20 && ch <= 0x5F) {
            const int col = ch % 16;
            const int row = ch / 16;
            SDL_Rect src{col * 8, row * 8, 8, 8};
            SDL_Rect dst{cx, y, 8, 8};
            SDL_RenderCopy(renderer_, font_tex_, &src, &dst);
        }
        cx += 8;
    }
    SDL_SetTextureColorMod(font_tex_, 255, 255, 255);
}

void SnesRenderer::draw_hud_panel(
    const CourtSpec& court,
    bool doubles_mode,
    const BallState& ball,
    int cam_x,
    int cam_y
) {
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, 10, 14, 28, 185);
    SDL_Rect bar_top{0, 0, kSnesWidth, 20};
    SDL_RenderFillRect(renderer_, &bar_top);

    char top_buf[64];
    std::snprintf(
        top_buf,
        sizeof(top_buf),
        "%d:%-8s %s",
        court.id,
        court.display_name.c_str(),
        doubles_mode ? "DOUBLES" : "SINGLES"
    );
    draw_text(4, 2, top_buf, {255, 240, 120, 255});

    char call_buf[64];
    std::snprintf(
        call_buf,
        sizeof(call_buf),
        "CALL:%-10s CAM:%3d,%3d",
        ball.last_call.c_str(),
        cam_x,
        cam_y
    );
    draw_text(4, 11, call_buf, {220, 245, 255, 255});

    SDL_Rect bar_bot{0, kSnesHeight - 12, kSnesWidth, 12};
    SDL_RenderFillRect(renderer_, &bar_bot);
    draw_text(4, kSnesHeight - 10, "1-0:CRT TAB:MOD SPC/Z/X:HIT", {190, 220, 255, 255});
}

void SnesRenderer::present() {
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, snes_target_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);
}

} // namespace smash
