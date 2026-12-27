#include "assets/asset_loader.hpp"
#include "audio/audio.hpp"
#include "render/player_sprite.hpp"
#include "render/renderer.hpp"
#include "sim/ball.hpp"
#include "sim/match.hpp"

#include <SDL.h>
#include <algorithm>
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

    smash::PlayerSpriteBank sprite_bank;
    std::string sp_err;
    if (!sprite_bank.load(assets_root / "metadata" / "player_sprites.bin", sp_err)) {
        std::cerr << "[FAIL] player_sprites.bin: " << sp_err << "\n";
        return 1;
    }
    if (sprite_bank.players().size() != 26 || sprite_bank.anim_count() != 90) {
        std::cerr << "[FAIL] Unexpected player/anim counts\n";
        return 1;
    }

    // Verify player OAM sprite composition for male (idx 0), female (idx 13), and left-handed (idx 6)
    std::vector<uint8_t> rgba;
    for (int pid : {0, 6, 13}) {
        sprite_bank.compose_frame_rgba(pid, 0, 0, rgba);
        size_t opaque = 0;
        for (size_t i = 3; i < rgba.size(); i += 4) {
            if (rgba[i] > 0) ++opaque;
        }
        if (opaque < 100) {
            std::cerr << "[FAIL] Player sprite composition produced too few pixels for pid=" << pid << "\n";
            return 1;
        }
    }

    // Verify exact ROM $80:C33E court zone checks
    if (bundle.lookup_court_zone(256, 220) != smash::CourtZone::ServiceBox ||
        bundle.lookup_court_zone(256, 320) != smash::CourtZone::BackcourtIn ||
        bundle.lookup_court_zone(116, 320) != smash::CourtZone::DoublesAlley ||
        bundle.lookup_court_zone(40, 250) != smash::CourtZone::Out) {
        std::cerr << "[FAIL] Court zone LUT check failed\n";
        return 1;
    }

    // Verify deterministic CPU vs CPU match simulation (serve, rally, bounce, scoring)
    smash::MatchState match;
    match.init(sprite_bank, 0, 13, 0, true);
    int hit_events = 0;
    int bounce_events = 0;
    for (int f = 0; f < 1800; ++f) {
        const auto ev = match.step(bundle, sprite_bank, smash::InputState{});
        if (ev.sfx_hit) ++hit_events;
        if (ev.sfx_bounce) ++bounce_events;
    }
    if (hit_events < 2 || bounce_events < 2) {
        std::cerr << "[FAIL] CPU vs CPU match simulation did not execute rallies (hits="
                  << hit_events << ", bounces=" << bounce_events << ")\n";
        return 1;
    }

    std::cout << "[PASS] Loaded 10 courts, 26 ROM players, 90 animations, $80:C33E LUT, "
                 "and verified 1800-frame CPU match (hits="
              << hit_events << ", bounces=" << bounce_events
              << ", score=" << match.score_text() << ").\n";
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

    smash::PlayerSpriteBank sprite_bank;
    std::string sp_err;
    if (!sprite_bank.load(assets_dir / "metadata" / "player_sprites.bin", sp_err)) {
        std::cerr << "Failed to load player sprites: " << sp_err << "\n";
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

    int p1_char = 0;  // MIKE
    int p2_char = 13; // SUSAN
    int court_id = 0; // RESORT
    smash::MatchState match;
    match.init(sprite_bank, p1_char, p2_char, court_id, false);

    double cam_x = 128.0;
    double cam_y = 128.0;

    bool running = true;
    constexpr Uint32 kFrameMs = 16; // ~60 Hz base loop
    Uint32 last_ticks = SDL_GetTicks();

    bool prev_drive = false;
    bool prev_slice = false;
    bool prev_lob = false;
    bool prev_smash = false;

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
                    match.court_id = court_id;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_0) {
                    court_id = 9;
                    match.court_id = court_id;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_LEFTBRACKET) {
                    court_id = (court_id + 9) % 10;
                    match.court_id = court_id;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_RIGHTBRACKET) {
                    court_id = (court_id + 1) % 10;
                    match.court_id = court_id;
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_F1) {
                    p1_char = (p1_char + 19) % 20;
                    match.set_characters(sprite_bank, p1_char, p2_char);
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_F2) {
                    p1_char = (p1_char + 1) % 20;
                    match.set_characters(sprite_bank, p1_char, p2_char);
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_F3) {
                    p2_char = (p2_char + 19) % 20;
                    match.set_characters(sprite_bank, p1_char, p2_char);
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_F4) {
                    p2_char = (p2_char + 1) % 20;
                    match.set_characters(sprite_bank, p1_char, p2_char);
                    audio.play_sfx("cursor", 0.6f);
                } else if (key == SDLK_F5) {
                    match.cpu_vs_cpu = !match.cpu_vs_cpu;
                    match.set_characters(sprite_bank, p1_char, p2_char);
                    audio.play_sfx("confirm", 0.6f);
                } else if (key == SDLK_TAB) {
                    match.doubles_lines = !match.doubles_lines;
                    match.ball.doubles_mode = match.doubles_lines;
                    audio.play_sfx("confirm", 0.6f);
                } else if (key == SDLK_r) {
                    match.reset_match(sprite_bank);
                    audio.play_sfx("confirm", 0.6f);
                }
            }
        }

        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        const bool raw_drive = keys[SDL_SCANCODE_Z] || keys[SDL_SCANCODE_SPACE];
        const bool raw_slice = keys[SDL_SCANCODE_X];
        const bool raw_lob = keys[SDL_SCANCODE_C];
        const bool raw_smash = keys[SDL_SCANCODE_V];

        smash::InputState p1_input;
        p1_input.left = keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A];
        p1_input.right = keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D];
        p1_input.up = keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W];
        p1_input.down = keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S];
        p1_input.hit_drive = raw_drive && !prev_drive;
        p1_input.hit_slice = raw_slice && !prev_slice;
        p1_input.hit_lob = raw_lob && !prev_lob;
        p1_input.hit_smash = raw_smash && !prev_smash;

        prev_drive = raw_drive;
        prev_slice = raw_slice;
        prev_lob = raw_lob;
        prev_smash = raw_smash;

        const auto mev = match.step(assets, sprite_bank, p1_input);
        if (mev.sfx_hit) audio.play_sfx("hit", 0.8f);
        if (mev.sfx_bounce) audio.play_sfx("bounce", 0.65f);
        if (mev.sfx_net) audio.play_sfx("net", 0.75f);
        if (mev.sfx_out) audio.play_sfx("out", 0.7f);
        if (mev.sfx_fault) audio.play_sfx("fault", 0.7f);
        if (mev.sfx_win) audio.play_sfx("win", 0.7f);

        // Smooth SNES-range camera tracking around (128, 128)
        const double focus_x = match.ball.active ? match.ball.x : match.players[0].x;
        const double focus_z = match.ball.active ? match.ball.z : (match.players[0].z - 32.0);
        const double target_cx = std::clamp(focus_x - 128.0, 105.0, 156.0);
        const double target_cy = std::clamp(focus_z - 140.0, 97.0, 146.0);
        cam_x += (target_cx - cam_x) * 0.14;
        cam_y += (target_cy - cam_y) * 0.14;

        const int icx = static_cast<int>(std::lround(cam_x));
        const int icy = static_cast<int>(std::lround(cam_y));

        const auto& court = assets.courts[static_cast<size_t>(match.court_id)];
        renderer.begin_frame();
        renderer.draw_court(match.court_id, match.doubles_lines, icx, icy);
        renderer.draw_match_entities(match, sprite_bank, icx, icy);
        renderer.draw_match_hud(match, court, sprite_bank);
        renderer.present();

        const Uint32 now = SDL_GetTicks();
        if (now - last_ticks < kFrameMs) {
            SDL_Delay(kFrameMs - (now - last_ticks));
        }
        last_ticks = SDL_GetTicks();
    }

    audio.shutdown();
    sprite_bank.clear_textures();
    renderer.shutdown();
    SDL_Quit();
    return 0;
}
