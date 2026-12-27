#include "assets/asset_loader.hpp"
#include "audio/audio.hpp"
#include "render/renderer.hpp"
#include "sim/ball.hpp"

#include <SDL.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

int run_headless_verification(const std::filesystem::path& assets_root) {
    smash::AssetBundle bundle;
    if (!smash::load_asset_bundle(assets_root, bundle)) {
        std::cerr << "[FAIL] load_asset_bundle: " << bundle.error << "\n";
        return 1;
    }

    if (bundle.courts.size() != 10) {
        std::cerr << "[FAIL] Expected 10 courts, got " << bundle.courts.size() << "\n";
        return 1;
    }

    // Verify exact ROM $80:C33E court zone checks
    if (bundle.lookup_court_zone(256, 220) != smash::CourtZone::ServiceBox) {
        std::cerr << "[FAIL] Center service box check failed\n";
        return 1;
    }
    if (bundle.lookup_court_zone(256, 320) != smash::CourtZone::BackcourtIn) {
        std::cerr << "[FAIL] Near backcourt check failed\n";
        return 1;
    }
    if (bundle.lookup_court_zone(116, 320) != smash::CourtZone::DoublesAlley) {
        std::cerr << "[FAIL] Doubles alley check failed\n";
        return 1;
    }
    if (bundle.lookup_court_zone(40, 250) != smash::CourtZone::Out) {
        std::cerr << "[FAIL] Out-of-bounds check failed\n";
        return 1;
    }

    // Verify deterministic ball trajectory (dual gravity + net clearance + bounce call)
    smash::BallState ball;
    ball.doubles_mode = false;
    ball.launch_shot(smash::ShotType::Drive, 256.0, 12.0, 325.0, 230.0, 215.0);
    bool saw_bounce = false;
    for (int f = 0; f < 120; ++f) {
        const auto ev = ball.step(bundle, bundle.courts[0].bounce_h_0166, bundle.courts[0].bounce_v_0168);
        if (ev.bounced) {
            saw_bounce = true;
            break;
        }
    }
    if (!saw_bounce) {
        std::cerr << "[FAIL] Simulated drive shot did not bounce within 120 frames\n";
        return 1;
    }

    std::cout << "[PASS] Loaded 10 ROM courts, $98:E0D4 font, $81:8D85 ball, sprite banks, "
                 "$80:C33E zone LUT (88x80), and verified ball physics (call="
              << ball.last_call << ").\n";
    return 0;
}

std::filesystem::path find_assets_dir(const char* explicit_arg) {
    if (explicit_arg && *explicit_arg) {
        return std::filesystem::path(explicit_arg);
    }
    const std::filesystem::path candidates[] = {
        std::filesystem::current_path() / "assets" / "extracted",
        std::filesystem::current_path() / ".." / "assets" / "extracted",
        std::filesystem::current_path() / ".." / ".." / "assets" / "extracted",
    };
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c / "raw" / "font_98E0D4.rgba")) {
            return std::filesystem::weakly_canonical(c);
        }
    }
    return candidates[0];
}

} // namespace

int main(int argc, char* argv[]) {
    bool verify_only = false;
    const char* assets_arg = nullptr;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--verify-assets") {
            verify_only = true;
        } else if (arg == "--assets" && i + 1 < argc) {
            assets_arg = argv[++i];
        }
    }

    const auto assets_dir = find_assets_dir(assets_arg);
    if (verify_only) {
        return run_headless_verification(assets_dir);
    }

    smash::AssetBundle assets;
    if (!smash::load_asset_bundle(assets_dir, assets)) {
        std::cerr << "Failed to load assets from " << assets_dir << ": " << assets.error << "\n";
        return 1;
    }

    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

    smash::SnesRenderer renderer;
    std::string err;
    if (!renderer.init(assets, err)) {
        std::cerr << "Renderer init failed: " << err << "\n";
        SDL_Quit();
        return 1;
    }

    smash::AudioEngine audio;
    std::string audio_err;
    if (!audio.init(assets.audio_wav_dir, audio_err)) {
        std::cerr << "Audio init warning: " << audio_err << "\n";
    }

    int court_id = 0;
    bool doubles_mode = true;
    bool follow_ball = true;
    double cam_x = 128.0; // SNES resting H_scroll = 128
    double cam_y = 128.0; // SNES resting V_scroll = 128

    smash::BallState ball;
    ball.doubles_mode = doubles_mode;
    ball.x = 256.0;
    ball.y = 0.0;
    ball.z = 325.0;

    bool running = true;
    constexpr Uint32 kFrameMs = 16; // ~60 Hz base loop
    Uint32 last_ticks = SDL_GetTicks();

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
            } else if (ev.type == SDL_KEYDOWN) {
                const SDL_Keycode key = ev.key.keysym.sym;
                if (key == SDLK_ESCAPE) {
                    running = false;
                } else if (key >= SDLK_1 && key <= SDLK_9) {
                    court_id = static_cast<int>(key - SDLK_1);
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_0) {
                    court_id = 9;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_LEFTBRACKET) {
                    court_id = (court_id + 9) % 10;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_RIGHTBRACKET) {
                    court_id = (court_id + 1) % 10;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_TAB) {
                    doubles_mode = !doubles_mode;
                    ball.doubles_mode = doubles_mode;
                    audio.play_sfx("confirm", 0.6f);
                } else if (key == SDLK_SPACE) {
                    ball.launch_shot(smash::ShotType::Drive, 256.0, 12.0, 330.0, 224.0, 210.0);
                    follow_ball = true;
                    audio.play_sfx("hit", 0.8f);
                } else if (key == SDLK_z) {
                    ball.launch_shot(smash::ShotType::Slice, 200.0, 10.0, 320.0, 315.0, 200.0);
                    follow_ball = true;
                    audio.play_sfx("hit", 0.8f);
                } else if (key == SDLK_x) {
                    ball.launch_shot(smash::ShotType::Lob, 305.0, 10.0, 320.0, 185.0, 185.0);
                    follow_ball = true;
                    audio.play_sfx("hit", 0.8f);
                } else if (key == SDLK_r) {
                    cam_x = 128.0;
                    cam_y = 128.0;
                    follow_ball = false;
                }
            }
        }

        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        const double pan_speed = 2.5;
        if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A]) {
            cam_x -= pan_speed;
            follow_ball = false;
        }
        if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D]) {
            cam_x += pan_speed;
            follow_ball = false;
        }
        if (keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W]) {
            cam_y -= pan_speed;
            follow_ball = false;
        }
        if (keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S]) {
            cam_y += pan_speed;
            follow_ball = false;
        }

        const auto& court = assets.courts[static_cast<size_t>(court_id)];
        const auto ball_events = ball.step(assets, court.bounce_h_0166, court.bounce_v_0168);
        if (ball_events.bounced) {
            audio.play_sfx("bounce", 0.7f);
        }
        if (ball_events.hit_net || ball_events.clipped_net_cord) {
            audio.play_sfx("net", 0.75f);
        }

        if (follow_ball && ball.active) {
            const double target_cx = std::clamp(ball.x - 128.0, 105.0, 156.0);
            const double target_cy = std::clamp(ball.z - 144.0, 96.0, 150.0);
            cam_x += (target_cx - cam_x) * 0.15;
            cam_y += (target_cy - cam_y) * 0.15;
        }

        cam_x = std::clamp(cam_x, 0.0, 256.0);
        cam_y = std::clamp(cam_y, 0.0, 288.0);

        const int icx = static_cast<int>(std::lround(cam_x));
        const int icy = static_cast<int>(std::lround(cam_y));

        renderer.begin_frame();
        renderer.draw_court(court_id, doubles_mode, icx, icy);
        renderer.draw_player_preview(icx, icy);
        renderer.draw_ball(ball, icx, icy);
        renderer.draw_hud_panel(court, doubles_mode, ball, icx, icy);
        renderer.present();

        const Uint32 now = SDL_GetTicks();
        if (now - last_ticks < kFrameMs) {
            SDL_Delay(kFrameMs - (now - last_ticks));
        }
        last_ticks = SDL_GetTicks();
    }

    audio.shutdown();
    renderer.shutdown();
    SDL_Quit();
    return 0;
}
