#pragma once

#include <SDL.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace smash {

struct PlayerRecord {
    uint8_t index = 0;
    uint8_t sex_raw = 0;      // 1=male, 0=female
    uint8_t body_id = 0;
    uint8_t head_flag = 0;
    uint8_t handedness = 0;   // 0=right, 1=left
    uint8_t size_flag = 0;
    uint8_t pal_id = 0;
    uint8_t speed_x = 32;
    uint8_t speed_y = 14;
    std::array<uint8_t, 5> stats{};
    std::string name;
};

struct OamQuad {
    int16_t tx = 0;
    int16_t ty = 0;
    uint8_t tnum = 0;
    uint8_t flags = 0; // bit0=hflip, bit1=vflip
};

struct SpritePart {
    uint8_t dma_m = 0;
    uint8_t chr_i = 0;
    uint8_t part_type = 0; // 0=body, 1=head, 2=racket
    int16_t part_dx = 0;
    int16_t part_dy = 0;
    uint32_t base24 = 0;
    uint16_t first_oam = 0;
    uint16_t num_oam = 0;
};

struct AnimDesc {
    uint16_t num_frames = 0;
    uint16_t duration = 1;
    uint16_t loop_frame = 0;
    uint16_t first_frame = 0;
};

class PlayerSpriteBank {
public:
    PlayerSpriteBank() = default;
    ~PlayerSpriteBank();

    PlayerSpriteBank(const PlayerSpriteBank&) = delete;
    PlayerSpriteBank& operator=(const PlayerSpriteBank&) = delete;

    bool load(const std::filesystem::path& bin_path, std::string& err);
    void clear_textures();

    const std::vector<PlayerRecord>& players() const { return players_; }
    const AnimDesc& anim(int anim_idx) const;
    size_t anim_count() const { return anims_.size(); }

    // Compose a 64x64 RGBA8888 sprite frame (origin at x=32, y=48) directly from ROM OAM+CHR+palettes.
    void compose_frame_rgba(int player_idx, int anim_idx, int frame_idx, std::vector<uint8_t>& out_rgba) const;

    // Cached SDL_Texture* lookup/creation for rendering.
    SDL_Texture* get_texture(SDL_Renderer* renderer, int player_idx, int anim_idx, int frame_idx);

private:
    std::vector<PlayerRecord> players_;
    std::vector<uint8_t> palettes_rgba_; // 24 * 2 * 16 * 4
    std::array<uint32_t, 6> body_offsets_{};
    std::vector<AnimDesc> anims_;
    std::vector<SpritePart> frame_parts_; // 3 per frame
    std::vector<OamQuad> oam_quads_;
    std::vector<uint8_t> chr_banks_;     // 327680 bytes ($86..$8F)

    std::unordered_map<uint32_t, SDL_Texture*> tex_cache_;
};

} // namespace smash
