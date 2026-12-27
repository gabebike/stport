#include "assets/asset_loader.hpp"

#include <cstring>
#include <fstream>

namespace smash {

namespace {

bool read_exact(std::ifstream& in, void* dst, size_t bytes) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(dst), static_cast<std::streamsize>(bytes)));
}

bool load_binary_file(const std::filesystem::path& path, std::vector<uint8_t>& out, std::string& err) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        err = "Failed to open binary file: " + path.string();
        return false;
    }
    const auto sz = in.tellg();
    if (sz <= 0) {
        err = "Empty binary file: " + path.string();
        return false;
    }
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (!read_exact(in, out.data(), out.size())) {
        err = "Failed to read binary file: " + path.string();
        return false;
    }
    return true;
}

} // namespace

bool load_rgba_image(const std::filesystem::path& path, RawImage& out, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        err = "Failed to open RGBA image: " + path.string();
        return false;
    }
    uint32_t dims[2] = {0, 0};
    if (!read_exact(in, dims, sizeof(dims))) {
        err = "Failed to read RGBA header: " + path.string();
        return false;
    }
    if (dims[0] == 0 || dims[1] == 0 || dims[0] > 4096 || dims[1] > 4096) {
        err = "Invalid RGBA image dimensions in: " + path.string();
        return false;
    }
    const size_t pixel_bytes = static_cast<size_t>(dims[0]) * static_cast<size_t>(dims[1]) * 4;
    out.width = dims[0];
    out.height = dims[1];
    out.rgba.resize(pixel_bytes);
    if (!read_exact(in, out.rgba.data(), pixel_bytes)) {
        err = "Truncated RGBA payload: " + path.string();
        return false;
    }
    return true;
}

bool load_asset_bundle(const std::filesystem::path& extracted_root, AssetBundle& out) {
    out = AssetBundle{};

    struct CourtMetaDef {
        int id;
        const char* label;
        const char* display_name;
        uint16_t bounce_h;
        uint16_t bounce_v;
    };

    // Exact values extracted from $82:C3D7..$82:C8C3
    constexpr CourtMetaDef kCourtDefs[] = {
        {0, "court_00_resort", "RESORT", 0x00CF, 0x00B3},
        {1, "court_01_stadium", "STADIUM", 0x00D4, 0x00A6},
        {2, "court_02_temple", "TEMPLE", 0x00CC, 0x00AB},
        {3, "court_03_beach", "BEACH", 0x00B3, 0x0080},
        {4, "court_04_mountain", "MOUNTAIN", 0x00E6, 0x00C0},
        {5, "court_05_grass", "GRASS", 0x00D9, 0x0099},
        {6, "court_06_hard", "HARD", 0x00D4, 0x00AB},
        {7, "court_07_clay", "CLAY", 0x00CC, 0x00A6},
        {8, "court_08_grass_alt", "GRASS ALT", 0x00D9, 0x0099},
        {9, "court_09_hard_alt", "HARD ALT", 0x00D4, 0x00AB},
    };

    const auto raw_dir = extracted_root / "raw";
    const auto meta_dir = extracted_root / "metadata";

    for (const auto& def : kCourtDefs) {
        CourtSpec spec;
        spec.id = def.id;
        spec.label = def.label;
        spec.display_name = def.display_name;
        spec.bounce_h_0166 = def.bounce_h;
        spec.bounce_v_0168 = def.bounce_v;

        const auto d_path = raw_dir / "courts" / (std::string(def.label) + "_doubles.rgba");
        const auto s_path = raw_dir / "courts" / (std::string(def.label) + "_singles.rgba");
        if (!load_rgba_image(d_path, spec.doubles_img, out.error)) {
            return false;
        }
        if (!load_rgba_image(s_path, spec.singles_img, out.error)) {
            return false;
        }
        out.courts.push_back(std::move(spec));
    }

    if (!load_rgba_image(raw_dir / "font_98E0D4.rgba", out.font_img, out.error)) {
        return false;
    }
    if (!load_rgba_image(raw_dir / "ball_818D85.rgba", out.ball_img, out.error)) {
        return false;
    }
    if (!load_rgba_image(raw_dir / "court0_obj_4000.rgba", out.obj_common_img, out.error)) {
        return false;
    }
    if (!load_rgba_image(raw_dir / "sprites" / "bank_8C_4bpp.rgba", out.female_body_img, out.error)) {
        return false;
    }
    if (!load_rgba_image(raw_dir / "sprites" / "bank_89_4bpp.rgba", out.male_body_img, out.error)) {
        return false;
    }
    if (!load_rgba_image(raw_dir / "sprites" / "bank_86_4bpp.rgba", out.head_img, out.error)) {
        return false;
    }

    if (!load_binary_file(meta_dir / "court_zones_80C33E.bin", out.court_zones_lut, out.error)) {
        return false;
    }
    if (out.court_zones_lut.size() != 88 * 80) {
        out.error = "Unexpected court_zones_80C33E.bin size";
        return false;
    }

    if (!load_binary_file(meta_dir / "gimmick_maps_80F6E2.bin", out.gimmick_maps, out.error)) {
        return false;
    }

    out.audio_wav_dir = extracted_root / "audio" / "wav";
    if (!std::filesystem::exists(out.audio_wav_dir)) {
        out.error = "Missing audio wav directory: " + out.audio_wav_dir.string();
        return false;
    }

    out.loaded = true;
    return true;
}

uint8_t AssetBundle::lookup_court_zone_raw(int x, int z) const {
    if (z < 0xA8 || z >= 0xA8 + 88 * 2) {
        return 0x06; // Out of bounds
    }
    int xm = x;
    if (xm >= 256) {
        xm = 511 - xm;
    }
    if (xm < 0x60) {
        return (z >= 0xF8) ? 0x07 : 0x06;
    }
    const int col = (xm - 0x60) >> 1;
    const int row = (z - 0xA8) >> 1;
    if (row < 0 || row >= 88 || col < 0 || col >= 80) {
        return 0x06;
    }
    return court_zones_lut[static_cast<size_t>(row) * 80 + static_cast<size_t>(col)];
}

CourtZone AssetBundle::lookup_court_zone(int x, int z, bool* is_line, bool* near_side) const {
    const uint8_t raw = lookup_court_zone_raw(x, z);
    if (is_line) {
        *is_line = (raw & 0x10) != 0;
    }
    if (near_side) {
        *near_side = (raw & 0x01) != 0;
    }
    switch (raw & 0x06) {
        case 0x00: return CourtZone::ServiceBox;
        case 0x02: return CourtZone::BackcourtIn;
        case 0x04: return CourtZone::DoublesAlley;
        default:   return CourtZone::Out;
    }
}

} // namespace smash
