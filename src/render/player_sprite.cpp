#include "render/player_sprite.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace smash {

namespace {

constexpr const char* kRosterNames[26] = {
    "MIKE", "DAN", "JOHN", "DARREN", "MATT", "MARK",
    "PETER", "PAUL", "IAN", "TONY", "BRIAN", "STEVE",
    "HELEN", "SUSAN", "JULIE", "ROSE", "CAROL", "MARINA",
    "KIRSTY", "NINA", "RIVAL1", "RIVAL2", "BOSS1", "BOSS2", "CPU24", "CPU25"
};

int linear83_to_chr_offset(uint32_t val24) {
    const uint32_t val16 = val24 & 0xFFFFu;
    const uint32_t bank_byte = (val24 >> 16) & 0xFFu;
    const uint32_t snes_bank = (bank_byte * 2u + ((val16 >= 0x8000u) ? 1u : 0u)) & 0xFFu;
    const uint32_t snes_addr = val16 | 0x8000u;
    const uint32_t rom_off = (snes_bank & 0x7Fu) * 0x8000u + (snes_addr - 0x8000u);
    if (rom_off < 0x30000u || rom_off >= 0x80000u) {
        return -1;
    }
    return static_cast<int>(rom_off - 0x30000u);
}

int dma_row_bytes(uint8_t dma_m) {
    switch (dma_m) {
        case 0:  return 64;
        case 2:  return 128;
        case 4:  return 64;
        case 6:  return 128;
        case 8:  return 192;
        case 10: return 64;
        default: return 64;
    }
}

void decode_4bpp_tile(const uint8_t* raw32, uint8_t out_indices[64]) {
    for (int y = 0; y < 8; ++y) {
        const uint8_t p0 = raw32[y * 2];
        const uint8_t p1 = raw32[y * 2 + 1];
        const uint8_t p2 = raw32[16 + y * 2];
        const uint8_t p3 = raw32[16 + y * 2 + 1];
        for (int x = 0; x < 8; ++x) {
            const int s = 7 - x;
            const uint8_t idx = static_cast<uint8_t>(
                ((p0 >> s) & 1) |
                (((p1 >> s) & 1) << 1) |
                (((p2 >> s) & 1) << 2) |
                (((p3 >> s) & 1) << 3)
            );
            out_indices[y * 8 + x] = idx;
        }
    }
}

} // namespace

PlayerSpriteBank::~PlayerSpriteBank() {
    clear_textures();
}

void PlayerSpriteBank::clear_textures() {
    for (auto& kv : tex_cache_) {
        if (kv.second) {
            SDL_DestroyTexture(kv.second);
        }
    }
    tex_cache_.clear();
}

bool PlayerSpriteBank::load(const std::filesystem::path& bin_path, std::string& err) {
    std::ifstream in(bin_path, std::ios::binary);
    if (!in) {
        err = "Failed to open player_sprites.bin: " + bin_path.string();
        return false;
    }

    struct Header {
        char magic[4];
        uint32_t version;
        uint32_t num_players;
        uint32_t num_anims;
        uint32_t total_frames;
        uint32_t total_oam;
    } hdr{};

    if (!in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
        err = "Failed to read player_sprites.bin header";
        return false;
    }
    if (std::memcmp(hdr.magic, "STSP", 4) != 0 || hdr.version != 1) {
        err = "Invalid STSP magic or version";
        return false;
    }

    players_.clear();
    players_.reserve(hdr.num_players);
    for (uint32_t i = 0; i < hdr.num_players; ++i) {
        uint8_t buf[20]{};
        if (!in.read(reinterpret_cast<char*>(buf), sizeof(buf))) {
            err = "Truncated player records in player_sprites.bin";
            return false;
        }
        PlayerRecord p;
        p.index = buf[0];
        p.sex_raw = buf[1];
        p.body_id = buf[2];
        p.head_flag = buf[3];
        p.handedness = buf[4];
        p.size_flag = buf[5];
        p.pal_id = buf[6];
        p.speed_x = buf[7];
        p.speed_y = buf[8];
        for (int k = 0; k < 5; ++k) {
            p.stats[k] = buf[12 + k];
        }
        p.name = (i < 26) ? kRosterNames[i] : ("PLAYER" + std::to_string(i));
        players_.push_back(std::move(p));
    }

    palettes_rgba_.resize(24 * 2 * 16 * 4);
    if (!in.read(reinterpret_cast<char*>(palettes_rgba_.data()), static_cast<std::streamsize>(palettes_rgba_.size()))) {
        err = "Truncated palettes in player_sprites.bin";
        return false;
    }

    if (!in.read(reinterpret_cast<char*>(body_offsets_.data()), sizeof(body_offsets_))) {
        err = "Truncated body offsets in player_sprites.bin";
        return false;
    }

    anims_.resize(hdr.num_anims);
    for (uint32_t i = 0; i < hdr.num_anims; ++i) {
        uint16_t h[4]{};
        if (!in.read(reinterpret_cast<char*>(h), sizeof(h))) {
            err = "Truncated anim headers in player_sprites.bin";
            return false;
        }
        anims_[i] = AnimDesc{h[0], h[1], h[2], h[3]};
    }

    frame_parts_.resize(static_cast<size_t>(hdr.total_frames) * 3);
    for (size_t i = 0; i < frame_parts_.size(); ++i) {
        uint8_t raw[16]{};
        if (!in.read(reinterpret_cast<char*>(raw), sizeof(raw))) {
            err = "Truncated frame parts in player_sprites.bin";
            return false;
        }
        SpritePart sp;
        sp.dma_m = raw[0];
        sp.chr_i = raw[1];
        sp.part_type = raw[2];
        std::memcpy(&sp.part_dx, raw + 4, 2);
        std::memcpy(&sp.part_dy, raw + 6, 2);
        std::memcpy(&sp.base24, raw + 8, 4);
        std::memcpy(&sp.first_oam, raw + 12, 2);
        std::memcpy(&sp.num_oam, raw + 14, 2);
        frame_parts_[i] = sp;
    }

    oam_quads_.resize(hdr.total_oam);
    for (uint32_t i = 0; i < hdr.total_oam; ++i) {
        uint8_t raw[8]{};
        if (!in.read(reinterpret_cast<char*>(raw), sizeof(raw))) {
            err = "Truncated OAM quads in player_sprites.bin";
            return false;
        }
        OamQuad q;
        std::memcpy(&q.tx, raw, 2);
        std::memcpy(&q.ty, raw + 2, 2);
        q.tnum = raw[4];
        q.flags = raw[5];
        oam_quads_[i] = q;
    }

    chr_banks_.resize(0x50000);
    if (!in.read(reinterpret_cast<char*>(chr_banks_.data()), static_cast<std::streamsize>(chr_banks_.size()))) {
        err = "Truncated CHR banks in player_sprites.bin";
        return false;
    }

    return true;
}

const AnimDesc& PlayerSpriteBank::anim(int anim_idx) const {
    const int clamped = std::clamp(anim_idx, 0, static_cast<int>(anims_.size()) - 1);
    return anims_[static_cast<size_t>(clamped)];
}

void PlayerSpriteBank::compose_frame_rgba(
    int player_idx,
    int anim_idx,
    int frame_idx,
    std::vector<uint8_t>& out_rgba
) const {
    out_rgba.assign(64 * 64 * 4, 0);
    if (players_.empty() || anims_.empty()) {
        return;
    }

    const auto& pl = players_[static_cast<size_t>(std::clamp(player_idx, 0, static_cast<int>(players_.size()) - 1))];
    const auto& an = anim(anim_idx);
    const int fi = std::clamp(frame_idx, 0, std::max(0, static_cast<int>(an.num_frames) - 1));
    const size_t part_base = (static_cast<size_t>(an.first_frame) + static_cast<size_t>(fi)) * 3;

    const uint8_t pal_id = std::min<uint8_t>(pl.pal_id, 23);
    const uint8_t* pal_head = palettes_rgba_.data() + (static_cast<size_t>(pal_id) * 2 + 0) * 16 * 4;
    const uint8_t* pal_body = palettes_rgba_.data() + (static_cast<size_t>(pal_id) * 2 + 1) * 16 * 4;

    uint8_t vram[0x800]{};
    constexpr int kOriginX = 32;
    constexpr int kOriginY = 48;

    for (size_t p = 0; p < 3; ++p) {
        const auto& sp = frame_parts_[part_base + p];
        uint32_t addr24 = sp.base24;
        const uint8_t* pal = pal_head;
        int vcol = 10;

        if (sp.part_type == 0) {
            addr24 += body_offsets_[std::min<uint8_t>(pl.body_id, 5)];
            pal = pal_body;
            vcol = 0;
        } else if (sp.part_type == 1) {
            addr24 += static_cast<uint32_t>(pl.head_flag) << 16;
            pal = pal_head;
            vcol = 4;
        }

        const int chr_off = linear83_to_chr_offset(addr24);
        const int rb = dma_row_bytes(sp.dma_m);
        if (chr_off >= 0 && chr_off + rb * 2 <= static_cast<int>(chr_banks_.size())) {
            const int vram_row0 = vcol * 32;
            const int vram_row1 = vram_row0 + 512;
            if (vram_row1 + rb <= static_cast<int>(sizeof(vram))) {
                std::memcpy(vram + vram_row0, chr_banks_.data() + chr_off, static_cast<size_t>(rb));
                std::memcpy(vram + vram_row1, chr_banks_.data() + chr_off + rb, static_cast<size_t>(rb));
            }
        }

        for (uint16_t ti = 0; ti < sp.num_oam; ++ti) {
            const auto& q = oam_quads_[static_cast<size_t>(sp.first_oam) + ti];
            const bool hflip = (q.flags & 1) != 0;
            const bool vflip = (q.flags & 2) != 0;

            for (int sy = 0; sy < 2; ++sy) {
                for (int sx = 0; sx < 2; ++sx) {
                    const int sub_t = static_cast<int>(q.tnum) + sx + sy * 16;
                    if (sub_t * 32 + 32 > static_cast<int>(sizeof(vram))) {
                        continue;
                    }
                    uint8_t indices[64]{};
                    decode_4bpp_tile(vram + sub_t * 32, indices);

                    const int dsx = hflip ? (1 - sx) : sx;
                    const int dsy = vflip ? (1 - sy) : sy;
                    const int dst_x0 = kOriginX + sp.part_dx + q.tx + dsx * 8;
                    const int dst_y0 = kOriginY + sp.part_dy + q.ty + dsy * 8;

                    for (int py = 0; py < 8; ++py) {
                        const int src_y = vflip ? (7 - py) : py;
                        const int dy = dst_y0 + py;
                        if (dy < 0 || dy >= 64) continue;
                        for (int px = 0; px < 8; ++px) {
                            const int src_x = hflip ? (7 - px) : px;
                            const uint8_t cidx = indices[src_y * 8 + src_x];
                            if (cidx == 0) continue;

                            int dx = dst_x0 + px;
                            if (pl.handedness != 0) {
                                // Left-handed horizontal mirror around origin x=32 ($81:87D2)
                                dx = 63 - dx;
                            }
                            if (dx < 0 || dx >= 64) continue;
                            const uint8_t* rgba = pal + static_cast<size_t>(cidx) * 4;
                            uint8_t* dst = out_rgba.data() + (static_cast<size_t>(dy) * 64 + static_cast<size_t>(dx)) * 4;
                            dst[0] = rgba[0];
                            dst[1] = rgba[1];
                            dst[2] = rgba[2];
                            dst[3] = 255;
                        }
                    }
                }
            }
        }
    }
}

SDL_Texture* PlayerSpriteBank::get_texture(SDL_Renderer* renderer, int player_idx, int anim_idx, int frame_idx) {
    if (!renderer) {
        return nullptr;
    }
    const uint32_t key =
        (static_cast<uint32_t>(player_idx & 0xFF) << 16) |
        (static_cast<uint32_t>(anim_idx & 0xFF) << 8) |
        static_cast<uint32_t>(frame_idx & 0xFF);
    if (auto it = tex_cache_.find(key); it != tex_cache_.end()) {
        return it->second;
    }

    std::vector<uint8_t> rgba;
    compose_frame_rgba(player_idx, anim_idx, frame_idx, rgba);

    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 64, 64);
    if (!tex) {
        return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, rgba.data(), 64 * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    tex_cache_.emplace(key, tex);
    return tex;
}

} // namespace smash
