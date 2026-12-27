#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace smash {

struct RawImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct CourtSpec {
    int id = 0;
    std::string label;
    std::string display_name;
    uint16_t bounce_h_0166 = 0x00D4;
    uint16_t bounce_v_0168 = 0x00AB;
    RawImage doubles_img;
    RawImage singles_img;
};

enum class CourtZone : uint8_t {
    ServiceBox = 0,
    BackcourtIn = 1,
    DoublesAlley = 2,
    Out = 3,
};

struct AssetBundle {
    std::vector<CourtSpec> courts;
    RawImage font_img;          // $98:E0D4 (128x96, 8x8 ASCII glyphs at 0x20..0x5F)
    RawImage ball_img;          // $81:8D85 (88x16, 22 tiles of 8x8)
    RawImage obj_common_img;    // Court 0 VRAM $4000 OBJ tiles (128x128)
    RawImage female_body_img;   // Bank $8C 4bpp uncompressed sprites
    RawImage male_body_img;     // Bank $89 4bpp uncompressed sprites/heads
    RawImage head_img;          // Bank $86 4bpp heads & rackets
    std::vector<uint8_t> court_zones_lut; // 88 rows x 80 bytes ($80:C33E)
    std::vector<uint8_t> gimmick_maps;    // 6 x 4096 bytes ($80:F6E2)
    std::filesystem::path audio_wav_dir;

    bool loaded = false;
    std::string error;

    // Lookup exact ROM court zone from $80:C33E for 512x512 world coordinates (x, z)
    CourtZone lookup_court_zone(int x, int z, bool* is_line = nullptr, bool* near_side = nullptr) const;
    uint8_t lookup_court_zone_raw(int x, int z) const;
};

bool load_rgba_image(const std::filesystem::path& path, RawImage& out, std::string& err);
bool load_asset_bundle(const std::filesystem::path& extracted_root, AssetBundle& out);

} // namespace smash
