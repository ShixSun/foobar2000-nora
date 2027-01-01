#include "host.h"
#include "context_menu.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>
#include <numeric>
#include <random>

namespace amber {
namespace {

constexpr float kPiF = 3.14159265358979323846f;

struct DemoTrack {
    const wchar_t* title;
    double duration;
};

struct DemoLyric {
    double time;
    const wchar_t* orig;
    const wchar_t* trans;
};

struct DemoAlbum {
    const wchar_t* id;
    const wchar_t* title;
    const wchar_t* artist;
    const wchar_t* year;
    const wchar_t* spec;
    std::array<Color, 4> mesh;
    std::vector<DemoTrack> tracks;
    std::vector<DemoLyric> lyrics;
};

const std::vector<DemoAlbum>& demo_catalog();

struct DemoPlaylistAlbum {
    size_t catalog_index;
    std::vector<size_t> tracks;
};

struct DemoQueueEntry {
    size_t album;
    size_t track;
    size_t id;
};

struct DemoPlaylist {
    DemoPlaylist(std::string key, std::wstring title, std::vector<size_t> order)
        : id(std::move(key)), name(std::move(title)) {
        for (const auto index : order) {
            DemoPlaylistAlbum album{index, std::vector<size_t>(demo_catalog()[index].tracks.size())};
            std::iota(album.tracks.begin(), album.tracks.end(), size_t{0});
            albums.push_back(std::move(album));
        }
    }

    std::string id;
    std::wstring name;
    std::vector<DemoPlaylistAlbum> albums;
};

void blend_pixel(std::vector<uint8_t>& buf, unsigned w, unsigned h, int x, int y, float r, float g, float b, float a) {
    if (x < 0 || y < 0 || x >= int(w) || y >= int(h) || a <= 0.001f) return;
    a = std::clamp(a, 0.f, 1.f);
    size_t idx = (size_t(y) * w + size_t(x)) * 4;
    float inv = 1.f - a;
    buf[idx + 0] = static_cast<uint8_t>(std::clamp(buf[idx + 0] * inv + b * 255.f * a, 0.f, 255.f));
    buf[idx + 1] = static_cast<uint8_t>(std::clamp(buf[idx + 1] * inv + g * 255.f * a, 0.f, 255.f));
    buf[idx + 2] = static_cast<uint8_t>(std::clamp(buf[idx + 2] * inv + r * 255.f * a, 0.f, 255.f));
    buf[idx + 3] = 255;
}

void fill_linear_grad(Pixels& px, Color c0, Color c1, bool diagonal = false) {
    for (unsigned y = 0; y < px.height; ++y) {
        for (unsigned x = 0; x < px.width; ++x) {
            float t = diagonal ? ((float(x) / px.width + float(y) / px.height) * 0.5f) : (float(y) / px.height);
            Color c = lerp_color(c0, c1, std::clamp(t, 0.f, 1.f));
            size_t idx = (size_t(y) * px.width + x) * 4;
            px.bgra[idx + 0] = static_cast<uint8_t>(std::clamp(c.b * 255.f, 0.f, 255.f));
            px.bgra[idx + 1] = static_cast<uint8_t>(std::clamp(c.g * 255.f, 0.f, 255.f));
            px.bgra[idx + 2] = static_cast<uint8_t>(std::clamp(c.r * 255.f, 0.f, 255.f));
            px.bgra[idx + 3] = 255;
        }
    }
}

void add_radial_glow(Pixels& px, float cx, float cy, float radius, Color c, float strength) {
    int x0 = std::max(0, int(std::floor(cx - radius)));
    int x1 = std::min(int(px.width) - 1, int(std::ceil(cx + radius)));
    int y0 = std::max(0, int(std::floor(cy - radius)));
    int y1 = std::min(int(px.height) - 1, int(std::ceil(cy + radius)));
    float inv_r = 1.f / std::max(1.f, radius);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float dx = (x - cx) * inv_r;
            float dy = (y - cy) * inv_r;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d >= 1.f) continue;
            float f = (1.f - d);
            float a = f * f * strength;
            blend_pixel(px.bgra, px.width, px.height, x, y, c.r, c.g, c.b, a);
        }
    }
}

void draw_circle_aa(Pixels& px, float cx, float cy, float radius, Color c) {
    int x0 = std::max(0, int(std::floor(cx - radius - 2.f)));
    int x1 = std::min(int(px.width) - 1, int(std::ceil(cx + radius + 2.f)));
    int y0 = std::max(0, int(std::floor(cy - radius - 2.f)));
    int y1 = std::min(int(px.height) - 1, int(std::ceil(cy + radius + 2.f)));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float d = std::hypot(x - cx, y - cy);
            float a = std::clamp(radius + 0.7f - d, 0.f, 1.f) * c.a;
            if (a > 0.f) blend_pixel(px.bgra, px.width, px.height, x, y, c.r, c.g, c.b, a);
        }
    }
}

void draw_ring_aa(Pixels& px, float cx, float cy, float radius, float thickness, Color c) {
    int x0 = std::max(0, int(std::floor(cx - radius - thickness - 2.f)));
    int x1 = std::min(int(px.width) - 1, int(std::ceil(cx + radius + thickness + 2.f)));
    int y0 = std::max(0, int(std::floor(cy - radius - thickness - 2.f)));
    int y1 = std::min(int(px.height) - 1, int(std::ceil(cy + radius + thickness + 2.f)));
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            float d = std::abs(std::hypot(x - cx, y - cy) - radius);
            float a = std::clamp(thickness * 0.5f + 0.7f - d, 0.f, 1.f) * c.a;
            if (a > 0.f) blend_pixel(px.bgra, px.width, px.height, x, y, c.r, c.g, c.b, a);
        }
    }
}

void add_cover_grain(Pixels& px, uint32_t seed) {
    uint32_t s = seed ^ 0x9E3779B9u;
    for (size_t i = 0; i < px.bgra.size(); i += 4) {
        s = s * 1664525u + 1013904223u;
        int n = int((s >> 24) & 0xFFu) - 128;
        int delta = n / 28;
        px.bgra[i + 0] = static_cast<uint8_t>(std::clamp(int(px.bgra[i + 0]) + delta, 0, 255));
        px.bgra[i + 1] = static_cast<uint8_t>(std::clamp(int(px.bgra[i + 1]) + delta, 0, 255));
        px.bgra[i + 2] = static_cast<uint8_t>(std::clamp(int(px.bgra[i + 2]) + delta, 0, 255));
    }
}

Pixels generate_demo_cover(size_t index, const std::array<Color, 4>& mesh) {
    static constexpr std::pair<unsigned, unsigned> kDims[10] = {
        {512, 512}, {660, 440}, {420, 540}, {680, 440}, {440, 550},
        {640, 460}, {512, 512}, {440, 550}, {660, 440}, {512, 512},
    };
    const auto [cw, ch] = kDims[index % 10];
    Pixels px;
    px.width = cw;
    px.height = ch;
    px.bgra.resize(size_t(px.width) * px.height * 4, 255);
    px.revision = 1;
    px.mesh_colors = mesh;
    px.has_mesh = true;
    const float w = float(px.width), h = float(px.height);
    const float sx = w / 512.f, sy = h / 512.f, sr = std::min(sx, sy);

    switch (index) {
    case 0: { // Solar Eclipse
        fill_linear_grad(px, rgba(0x1c, 0x11, 0x09), rgba(0x0d, 0x08, 0x06), true);
        add_radial_glow(px, w * 0.58f, h * 0.42f, 240.f, rgba(0xba, 0x52, 0x1c), 0.72f);
        add_radial_glow(px, w * 0.60f, h * 0.41f, 165.f, rgba(0xf0, 0xa9, 0x4e), 0.85f);
        add_radial_glow(px, w * 0.62f, h * 0.40f, 88.f, rgba(0xff, 0xf4, 0xd2), 0.92f);
        draw_circle_aa(px, w * 0.48f, h * 0.43f, 108.f, rgba(0x11, 0x0a, 0x06));
        for (unsigned y = unsigned(h * 0.68f); y < px.height; ++y) {
            float t = (y - h * 0.68f) / (h * 0.32f);
            Color c = lerp_color(rgba(0xf0, 0xae, 0x5a), rgba(0x0a, 0x06, 0x04), t);
            float a = 0.24f + t * 0.72f;
            for (unsigned x = 0; x < px.width; ++x) blend_pixel(px.bgra, px.width, px.height, int(x), int(y), c.r, c.g, c.b, a);
        }
        break;
    }
    case 1: { // Silent Fjord
        for (unsigned y = 0; y < px.height; ++y) {
            float t = float(y) / h;
            Color c;
            if (t < 0.44f) c = lerp_color(rgba(0x0b, 0x1e, 0x2c), rgba(0x24, 0x56, 0x6e), t / 0.44f);
            else if (t < 0.56f) c = lerp_color(rgba(0x24, 0x56, 0x6e), rgba(0xa6, 0xdc, 0xe8), (t - 0.44f) / 0.12f);
            else c = lerp_color(rgba(0x19, 0x3e, 0x50), rgba(0x07, 0x13, 0x1c), (t - 0.56f) / 0.44f);
            for (unsigned x = 0; x < px.width; ++x) {
                size_t idx = (size_t(y) * px.width + x) * 4;
                px.bgra[idx + 0] = static_cast<uint8_t>(c.b * 255.f);
                px.bgra[idx + 1] = static_cast<uint8_t>(c.g * 255.f);
                px.bgra[idx + 2] = static_cast<uint8_t>(c.r * 255.f);
            }
        }
        add_radial_glow(px, w * 0.68f, h * 0.30f, 210.f * sr, rgba(0xb0, 0xf6, 0xf0), 0.48f);
        for (unsigned x = 0; x < px.width; ++x) {
            float nx = float(x) / w;
            float ridge1 = (278.f - 48.f * std::sin(nx * kPiF * 1.9f) + 22.f * std::cos(nx * kPiF * 3.1f)) * sy;
            float ridge2 = (330.f - 26.f * std::sin(nx * kPiF * 2.4f + 0.5f)) * sy;
            for (unsigned y = unsigned(std::max(0.f, ridge1)); y < px.height; ++y) {
                blend_pixel(px.bgra, px.width, px.height, int(x), int(y), 0.04f, 0.11f, 0.15f, 0.72f);
            }
            for (unsigned y = unsigned(std::max(0.f, ridge2)); y < px.height; ++y) {
                blend_pixel(px.bgra, px.width, px.height, int(x), int(y), 0.025f, 0.07f, 0.10f, 0.85f);
            }
        }
        break;
    }
    case 2: { // Velvet Afterhours
        fill_linear_grad(px, rgba(0x3a, 0x13, 0x26), rgba(0x0d, 0x05, 0x0a), true);
        add_radial_glow(px, w * 0.34f, h * 0.30f, 340.f, rgba(0x8c, 0x33, 0x58), 0.78f);
        add_radial_glow(px, w * 0.63f, h * 0.43f, 185.f, rgba(0xde, 0x6e, 0x98), 0.62f);
        add_radial_glow(px, w * 0.64f, h * 0.42f, 92.f, rgba(0xff, 0xd6, 0xe4), 0.76f);
        draw_ring_aa(px, 216.f, 286.f, 112.f, 1.8f, rgba(0xff, 0xe4, 0xee, 0.36f));
        break;
    }
    case 3: { // Midnight Shibuya
        fill_linear_grad(px, rgba(0x0b, 0x10, 0x24), rgba(0x09, 0x0a, 0x14), false);
        add_radial_glow(px, w * 0.5f, h * 0.5f, 310.f, rgba(0x1c, 0x22, 0x46), 0.75f);
        struct Pillar { float x; Color col; float r; };
        Pillar pillars[4] = {
            {110.f, rgba(0xff, 0x5e, 0x7e), 110.f},
            {210.f, rgba(0x5c, 0xe1, 0xff), 140.f},
            {310.f, rgba(0xff, 0xb8, 0x66), 120.f},
            {410.f, rgba(0x9e, 0x7c, 0xff), 130.f},
        };
        for (const auto& p : pillars) {
            add_radial_glow(px, p.x, 224.f, p.r, p.col, 0.62f);
            for (int y = 260; y < 480; ++y) {
                float fade = 1.f - float(y - 260) / 220.f;
                for (int x = int(p.x - 16); x <= int(p.x + 16); ++x) {
                    blend_pixel(px.bgra, px.width, px.height, x, y, p.col.r, p.col.g, p.col.b, 0.25f * fade);
                }
            }
        }
        break;
    }
    case 4: { // Kyoto Rain
        fill_linear_grad(px, rgba(0x24, 0x28, 0x2e), rgba(0x0a, 0x0b, 0x0e), false);
        add_radial_glow(px, 348.f, 166.f, 134.f, rgba(0xe8, 0x60, 0x4a), 0.78f);
        draw_circle_aa(px, 348.f, 166.f, 54.f, rgba(0xd9, 0x50, 0x3d));
        for (unsigned x = 0; x < px.width; ++x) {
            float nx = float(x) / w;
            float hill = 300.f - 36.f * std::sin(nx * kPiF * 1.7f) + 18.f * std::cos(nx * kPiF * 3.0f);
            for (unsigned y = unsigned(hill); y < px.height; ++y) {
                blend_pixel(px.bgra, px.width, px.height, int(x), int(y), 0.06f, 0.075f, 0.095f, 0.88f);
            }
        }
        break;
    }
    case 5: { // Brass & Tape
        fill_linear_grad(px, rgba(0x2c, 0x1b, 0x10), rgba(0x10, 0x0a, 0x07), true);
        add_radial_glow(px, 184.f, 218.f, 145.f, rgba(0xf5, 0xc5, 0x7c), 0.45f);
        draw_circle_aa(px, 184.f, 218.f, 114.f, rgba(0xc9, 0x85, 0x3b));
        add_radial_glow(px, 184.f, 218.f, 88.f, rgba(0xf5, 0xc5, 0x7c), 0.75f);
        draw_circle_aa(px, 328.f, 218.f, 114.f, rgba(0x88, 0x48, 0x24, 0.90f));
        draw_circle_aa(px, 184.f, 218.f, 30.f, rgba(0x1c, 0x12, 0x0b));
        draw_circle_aa(px, 328.f, 218.f, 30.f, rgba(0x1c, 0x12, 0x0b));
        break;
    }
    case 6: { // Glass Horizon
        fill_linear_grad(px, rgba(0x09, 0x14, 0x2b), rgba(0x07, 0x0c, 0x18), true);
        add_radial_glow(px, w * 0.5f, h * 0.48f, 260.f, rgba(0x1c, 0x36, 0x64), 0.85f);
        // Prism triangle
        for (int y = 86; y <= 348; ++y) {
            float t = float(y - 86) / float(348 - 86);
            float xl = 256.f - 154.f * t;
            float xr = 256.f + 154.f * t;
            for (int x = int(256); x <= int(xr + 28.f * t); ++x) {
                float fade = 1.f - std::clamp((x - 256.f) / std::max(1.f, xr + 28.f * t - 256.f), 0.f, 1.f);
                blend_pixel(px.bgra, px.width, px.height, x, y, 0.55f, 0.78f, 0.98f, 0.44f * fade);
            }
            blend_pixel(px.bgra, px.width, px.height, int(xl), y, 0.84f, 0.93f, 1.f, 0.82f);
            blend_pixel(px.bgra, px.width, px.height, int(xl) + 1, y, 0.84f, 0.93f, 1.f, 0.62f);
            blend_pixel(px.bgra, px.width, px.height, int(xr), y, 0.84f, 0.93f, 1.f, 0.82f);
            blend_pixel(px.bgra, px.width, px.height, int(xr) - 1, y, 0.84f, 0.93f, 1.f, 0.62f);
        }
        for (int x = 102; x <= 410; ++x) {
            blend_pixel(px.bgra, px.width, px.height, x, 348, 0.84f, 0.93f, 1.f, 0.82f);
            blend_pixel(px.bgra, px.width, px.height, x, 349, 0.84f, 0.93f, 1.f, 0.55f);
        }
        break;
    }
    case 7: { // Paper Shadows
        fill_linear_grad(px, rgba(0xf2, 0xec, 0xe2), rgba(0xdf, 0xd6, 0xc7), true);
        for (int y = 64; y < 350; ++y) {
            for (int x = 72; x < 440; ++x) {
                blend_pixel(px.bgra, px.width, px.height, x, y, 0.835f, 0.792f, 0.722f, 1.f);
            }
        }
        for (int y = 146; y < 350; ++y) {
            float t = float(y - 146) / float(350 - 146);
            int xl = int(282.f - 210.f * t);
            int xr = int(282.f + 158.f * t);
            for (int x = xl; x <= xr; ++x) {
                blend_pixel(px.bgra, px.width, px.height, x, y, 0.15f, 0.125f, 0.102f, 0.90f);
            }
        }
        draw_circle_aa(px, 340.f, 140.f, 32.f, rgba(0xb4, 0x7b, 0x32));
        add_radial_glow(px, 332.f, 132.f, 24.f, rgba(0xe2, 0xb0, 0x62), 0.75f);
        break;
    }
    case 8: { // Greenhouse
        fill_linear_grad(px, rgba(0x0a, 0x1d, 0x17), rgba(0x07, 0x12, 0x0e), true);
        add_radial_glow(px, w * 0.46f, h * 0.42f, 240.f, rgba(0x28, 0x86, 0x64), 0.65f);
        add_radial_glow(px, w * 0.44f, h * 0.38f, 150.f, rgba(0xb0, 0xf5, 0xd4), 0.48f);
        for (int i = 0; i < 4; ++i) {
            float rx = (46.f + i * 32.f) * sx;
            float ry = (118.f - i * 8.f) * sy;
            float ang = -0.35f + i * 0.14f;
            float ca = std::cos(ang), sa = std::sin(ang);
            for (int step = 0; step < 720; ++step) {
                float th = (float(step) / 720.f) * kPiF * 2.f;
                float ex = std::cos(th) * rx;
                float ey = std::sin(th) * ry;
                float px_x = w * 0.5f + ex * ca - ey * sa;
                float px_y = h * 0.45f + ex * sa + ey * ca;
                blend_pixel(px.bgra, px.width, px.height, int(px_x), int(px_y), 0.79f, 0.96f, 0.88f, 0.42f);
                blend_pixel(px.bgra, px.width, px.height, int(px_x) + 1, int(px_y), 0.79f, 0.96f, 0.88f, 0.24f);
            }
        }
        break;
    }
    default: { // Lunar Phase
        fill_linear_grad(px, rgba(0x1d, 0x1a, 0x2a), rgba(0x08, 0x08, 0x0c), true);
        add_radial_glow(px, 256.f, 224.f, 180.f, rgba(0xf4, 0xec, 0xda), 0.52f);
        draw_circle_aa(px, 256.f, 224.f, 72.f, rgba(0xf2, 0xeb, 0xdc));
        draw_circle_aa(px, 286.f, 210.f, 68.f, rgba(0x14, 0x13, 0x1c));
        break;
    }
    }

    add_cover_grain(px, static_cast<uint32_t>(index * 7919 + 131));
    return px;
}

const std::vector<DemoAlbum>& demo_catalog() {
    static const std::vector<DemoAlbum> kAlbums = {
        {
            L"nocturne", L"Solar Eclipse", L"Haruka Sato", L"2025", L"FLAC 24/96",
            {rgba(0xc8, 0x79, 0x30), rgba(0x6b, 0x31, 0x16), rgba(0xf0, 0xb9, 0x6b), rgba(0x2a, 0x16, 0x0c)},
            {{L"Dusk Resonance", 248}, {L"Warm Tube Echo", 214}, {L"Cedar Room", 286}, {L"Stillness After Rain", 198},
             {L"Needle & Dust", 262}, {L"Brass Horizon", 224}, {L"Afterglow 33RPM", 276}},
            {{0, L"暮色落进唱针划开的细纹", L"Dusk settles into the quiet vinyl groove"},
             {18, L"胆管灯丝在暗房里缓缓升温", L"Vacuum filaments glow warm inside the darkroom"},
             {36, L"窗外车流沉入低频的雾气", L"City traffic dissolves into low-frequency mist"},
             {54, L"只有玻璃边缘折射一寸微光", L"Only an edge of clear glass bends a sliver of light"},
             {74, L"时间在三十三转的圆心停驻", L"Time pauses at thirty-three revolutions per minute"},
             {96, L"所有喧嚣退后成柔软的底噪", L"All noise recedes into a gentle analog floor"},
             {120, L"空气里有雪松木与旧唱片的余温", L"Cedarwood and old sleeves linger in the air"},
             {152, L"余音在暗影尽头缓慢散开", L"Resonance slowly fades beyond the horizon"}},
        },
        {
            L"fjord", L"Silent Fjord", L"Soren Lindqvist Trio", L"2024", L"DSD 64",
            {rgba(0x2d, 0x7d, 0x96), rgba(0x16, 0x3b, 0x52), rgba(0x88, 0xdc, 0xe6), rgba(0x0d, 0x22, 0x30)},
            {{L"Iceberg Drift", 274}, {L"Blue Hour Piano", 238}, {L"Northern Brushwork", 256}, {L"Harbor Fog", 304},
             {L"Winter Harbor", 218}, {L"Frost on Glass", 246}, {L"Polar Silence", 288}},
            {{0, L"境界を分かち合うことが", L"Sharing the quiet horizon between snow and sea"},
             {24, L"複数の嘘を生んだ", L"Echoes linger across the silent fjord walls"},
             {50, L"それでも僕に愛を", L"Soft snare brushes sweep over frosted glass"},
             {78, L"不浄では未来さえみるのも難しいよ", L"A faint blue beacon breathes through the winter mist"},
             {114, L"信じていたいだけさ", L"Everything returns to calm translucent blue"}},
        },
        {
            L"velvet", L"Velvet Afterhours", L"Claire Vance", L"2025", L"FLAC 24/192",
            {rgba(0x9c, 0x36, 0x5e), rgba(0x4b, 0x16, 0x30), rgba(0xe6, 0x9a, 0xb8), rgba(0x22, 0x0c, 0x18)},
            {{L"Midnight Burgundy", 232}, {L"Silk Over Glass", 206}, {L"Slow Espresso", 268}, {L"Last Train Home", 244},
             {L"Velvet Corridor", 218}, {L"Candlelight Prelude", 254}, {L"Quiet Curtain Call", 282}},
            {{0, L"Midnight turns the corridor to velvet", L"零点后的走廊收起白日的锋芒"},
             {24, L"Wine light trembles on the glass", L"酒红色暗光映在微凉的杯壁"},
             {52, L"Every beat arrives unhurried", L"每一步节拍都慢得恰到好处"},
             {86, L"Let the low strings carry us home", L"把疲惫交给这一段低沉弦乐"}},
        },
        {
            L"tokyo", L"Midnight Shibuya", L"Kenji Watanabe", L"2025", L"FLAC 24/96",
            {rgba(0xb8, 0x3a, 0x66), rgba(0x2c, 0x68, 0x96), rgba(0x6c, 0x48, 0xa8), rgba(0x12, 0x18, 0x36)},
            {{L"Rain on Crossing", 224}, {L"Neon Reflection", 258}, {L"Yamanote Static", 212}, {L"03 AM Espresso", 276},
             {L"Shibuya Overpass", 234}, {L"Wet Asphalt Echo", 248}, {L"First Morning Train", 264}},
            {{0, L"细雨把十字路口磨成一面暗镜", L"Fine rain polishes the crossing into a dark mirror"},
             {26, L"红蓝霓虹在湿润柏油路面拉长", L"Crimson and cyan stretch across wet asphalt"},
             {58, L"耳机隔开人群只留合成器脉冲", L"Only warm analog pulses remain beyond the crowd"},
             {94, L"整座城市在液态光影里缓慢漂浮", L"The entire city drifts inside liquid reflections"}},
        },
        {
            L"kyoto", L"Kyoto Rain", L"Takeshi Mori", L"2024", L"FLAC 24/88",
            {rgba(0xb5, 0x44, 0x34), rgba(0x2c, 0x34, 0x3d), rgba(0xd8, 0x73, 0x58), rgba(0x14, 0x18, 0x1e)},
            {{L"Moss Courtyard", 226}, {L"Vermilion Seal", 196}, {L"Paper Lantern", 254}, {L"Distant Temple Bell", 312},
             {L"Cedar Eaves", 236}, {L"Ink & Drizzle", 214}, {L"Evening Kamo River", 268}},
            {{0, L"细雨沿着青苔庭院的檐角滑落", L"Rain slips from wooden eaves onto quiet moss"},
             {28, L"木吉他拨动湿润而克制的和弦", L"Acoustic chords breathe softly through damp air"},
             {62, L"朱红印记在墨色雾气中微亮", L"A vermilion moon glows against charcoal mist"},
             {104, L"一切都在水墨留白里安静生长", L"Everything rests in calm negative space"}},
        },
        {
            L"brass", L"Brass & Tape", L"Miles Quartet", L"2022", L"FLAC 16/44",
            {rgba(0xb6, 0x71, 0x2e), rgba(0x5e, 0x2b, 0x14), rgba(0xe6, 0xb4, 0x6e), rgba(0x24, 0x13, 0x0a)},
            {{L"Quarter Inch Reel", 260}, {L"Muted Trumpet", 228}, {L"Basement Session", 294}, {L"Warm Saturation", 242},
             {L"Blue Note Take II", 216}, {L"Upright Walking", 248}, {L"Last Chorus Fade", 274}},
            {{0, L"四分之一英寸开盘磁带开始转动", L"Quarter-inch tape begins its warm steady turn"},
             {30, L"弱音小号吐出带着颗粒的铜色微光", L"Muted brass glows with analog saturation"},
             {68, L"地下录音室木地板轻轻共振", L"Studio floorboards hum beneath upright bass"},
             {114, L"模拟磁带的温润饱和让人忘却时间", L"Warm harmonic grain dissolves the hour"}},
        },
        {
            L"prism", L"Glass Horizon", L"Aether Ensemble", L"2025", L"FLAC 24/96",
            {rgba(0x2d, 0x5d, 0xa0), rgba(0x18, 0x2c, 0x58), rgba(0x84, 0xc2, 0xf8), rgba(0x0e, 0x1a, 0x36)},
            {{L"Refraction", 246}, {L"Suspended Chord", 282}, {L"Night Observatory", 266}, {L"Clear Morning", 220},
             {L"Cobalt Prism", 238}, {L"Cello Overtones", 274}, {L"Horizon Line", 252}},
            {{0, L"一束斜光穿过棱镜裂成清冷微蓝", L"A slant beam bends through prism into cobalt blue"},
             {32, L"大提琴长音在穹顶下缓慢铺开", L"Sustained cello notes open beneath the dome"},
             {72, L"透明的织体悬浮于暗夜地平线", L"Translucent chords hover above the night horizon"}},
        },
        {
            L"paper", L"Paper Shadows", L"Elena Rostova", L"2024", L"FLAC 24/96",
            {rgba(0x9e, 0x76, 0x44), rgba(0x5c, 0x4d, 0x3c), rgba(0xd8, 0xbe, 0x98), rgba(0x33, 0x2a, 0x20)},
            {{L"Gallery Morning", 212}, {L"Linen & Oak", 244}, {L"Quiet Study", 268}, {L"Archival Light", 230},
             {L"Paper Fold", 218}, {L"Warm Dust", 256}, {L"Afternoon Felt", 240}},
            {{0, L"午后斜阳在宣纸墙面拉长倒影", L"Afternoon sun casts calm shadows across linen paper"},
             {28, L"独奏钢琴留下大片温柔的留白", L"Solo piano leaves generous room to breathe"},
             {64, L"橡木琴体发出温润厚实的共鸣", L"Warm oak resonance fills the silent room"}},
        },
        {
            L"emerald", L"Greenhouse", L"Aria Chen", L"2025", L"FLAC 24/96",
            {rgba(0x23, 0x6b, 0x50), rgba(0x0e, 0x2c, 0x22), rgba(0x78, 0xd9, 0xad), rgba(0x09, 0x18, 0x12)},
            {{L"Glass Canopy", 236}, {L"Fern & Rain", 254}, {L"Morning Condensation", 218}, {L"Botanical Dusk", 272},
             {L"Nylon Dew", 226}, {L"Emerald Mist", 248}, {L"Quiet Conservatory", 264}},
            {{0, L"温润雾气在玻璃穹顶下缓缓聚拢", L"Warm mist gathers slowly beneath the glass canopy"},
             {28, L"指弹尼龙弦像水珠落进蕨叶深处", L"Nylon strings fall like droplets into quiet ferns"},
             {62, L"微弱绿光在黄昏边缘保持清澈", L"Emerald light stays lucid along the edge of dusk"}},
        },
        {
            L"lunar", L"Lunar Phase", L"Studio Koto", L"2024", L"DSD 128",
            {rgba(0x68, 0x60, 0x82), rgba(0x26, 0x23, 0x36), rgba(0xd8, 0xcd, 0xb8), rgba(0x10, 0x10, 0x18)},
            {{L"Waxing Crescent", 248}, {L"Silver Tide", 262}, {L"Quiet Orbit", 234}, {L"Before Dawn", 290},
             {L"Koto Harmonics", 222}, {L"Moonlit Pier", 254}, {L"First Horizon", 278}},
            {{0, L"银色月晕把深夜的潮汐轻轻托起", L"Silver lunar light lifts the midnight tide"},
             {30, L"古筝与贝斯在静默轨道上交错", L"Koto harmonics cross upright bass in quiet orbit"},
             {66, L"拂晓前最后一缕微光留在唱针尖", L"A final sliver of dawn rests upon the stylus tip"}},
        },
    };
    return kAlbums;
}

std::shared_ptr<const TrackWaveform> demo_waveform(size_t album, size_t track) {
    auto wave = std::make_shared<TrackWaveform>();
    std::minstd_rand noise(static_cast<unsigned>(37 * album + 11 * track + 1));
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    constexpr float sections[]{.26f, .51f, .38f, .78f, .86f, .42f, .67f, .89f, .52f, .33f};
    float level = 0.f;
    for (size_t i = 0; i < TrackWaveform::columns; ++i) {
        const float position = (i + .5f) / TrackWaveform::columns;
        const size_t section = static_cast<size_t>(position * std::size(sections));
        const float pulse = 1.f - std::fmod(position * (96.f + album * 5.f + track), 1.f);
        const float target = sections[section] * (.66f + .27f * pulse + .19f * unit(noise));
        level = std::lerp(level, target, .052f);
        const float fade = std::clamp(std::min(position / .026f, (1.f - position) / .075f), 0.f, 1.f);
        wave->positive[i] = level * fade * (.72f + .28f * unit(noise));
        wave->negative[i] = level * fade * (.71f + .29f * unit(noise));
        wave->rms[i] = level * fade * (.31f + .15f * pulse);
    }
    return wave;
}

void update_demo_audio(State& state, double elapsed) {
    if (state.playback.playing && state.playback.paused) return;
    std::array<double, 512> bins{};
    const bool playing = state.playback.playing && !state.playback.paused;
    const double beat = state.playback.elapsed * 1.85;
    if (playing && state.amber_options.spectrum) {
        for (size_t i = 1; i < bins.size(); ++i) {
            const double hz = i * (22050.0 / bins.size());
            const double octave = std::log2(hz / 100.0);
            const double bass = 14.0 * std::exp(-0.55 * (octave + 0.55) * (octave + 0.55));
            const double vocal = 11.0 * std::exp(-0.48 * (octave - 1.75) * (octave - 1.75));
            const double air = 7.0 * std::exp(-0.65 * (octave - 4.1) * (octave - 4.1));
            const double pulse = std::pow(1.0 - std::fmod(beat + 0.22 * std::abs(std::sin(octave * 1.3)), 1.0), 1.45);
            const double harmonic = 5.5 * std::sin(octave * 2.8 + beat * 0.65) + 3.0 * std::cos(octave * 5.2 - beat * 1.1);
            const double db = -42.0 + bass + vocal + air + harmonic + 12.0 * (pulse - 0.55) - 2.6 * std::max(0.0, octave - 2.2);
            bins[i] = std::pow(10.0, db / 20.0);
        }
    }
    update_spectrum(state.audio, bins, 1, 44100, elapsed);
    const float amplitude = playing ? static_cast<float>(.08 + .18 * (1.0 - std::fmod(beat, 1.0))) : 0.f;
    update_level_meter(state.audio, amplitude, amplitude * .87f, elapsed);
}

class PreviewHost final : public Host {
public:
    PreviewHost() {
        const auto& catalog = demo_catalog();
        for (size_t i = 0; i < catalog.size(); ++i) {
            covers_[catalog[i].id] = generate_demo_cover(i, catalog[i].mesh);
        }
        playlists_ = {
            {"vinyl", L"暗房深夜黑胶", {0, 2, 4, 5, 8, 9}},
            {"neon", L"雨夜霓虹器乐", {3, 1, 6, 9, 2, 4}},
            {"hires", L"母带 Hi-Res 试音", {0, 1, 3, 6, 8, 7}},
            {"solo", L"静谧独奏空间", {7, 8, 9, 4, 1, 2}},
            {"tokyo", L"东京深夜爵士", {3, 4, 5, 1, 9, 0}},
            {"nordic", L"北欧极简钢琴", {1, 7, 6, 8, 9, 4}},
            {"reel", L"开盘磁带模拟", {5, 0, 2, 4, 7, 8}},
            {"kyoto", L"京都庭院原声", {4, 8, 9, 7, 0, 1}},
            {"synth", L"凌晨三点合成器", {3, 6, 2, 9, 0, 1}},
            {"strings", L"室内乐与弦乐", {6, 7, 2, 8, 1, 9}},
            {"rip", L"经典黑胶转录", {0, 5, 2, 8, 4, 3}},
            {"vocal", L"暗房人声试音", {2, 0, 7, 4, 8, 5}},
            {"rain", L"城市雨声氛围", {3, 4, 1, 8, 6, 9}},
            {"film", L"胶片电影原声", {6, 9, 0, 2, 3, 7}},
            {"favs", L"无损珍藏选集", {0, 1, 2, 3, 4, 5, 6, 7}},
        };
    }

    void bind(HWND window) override { window_ = window; }

    void load_settings(State& state) override {
        state.favorites = {"nocturne-0", "fjord-1", "velvet-0"};
        state.playback.volume = 0.74f;
        state.playback.playing = true;
        state.playback.paused = false;
        state.playback.elapsed = 59.0;
    }

    void save_settings(const State&) override {}

    void refresh(State& state) override {
        if (state.playlist_index >= playlists_.size()) state.playlist_index = 0;
        sync_playlists(state);
        rebuild_albums(state);
        sync_favorite_list(state);
        if (state.playback.track_id.empty()) {
            state.cf.pos = 0.0;
            state.cf.target = 0.0;
            state.detail_album_index = 0;
            start_track(state, 0, 0, true, 59.0);
        } else {
            sync_playback_metadata(state);
        }
        update_fluid_target(state);
        state.fluid.current = state.fluid.target;
    }

    void tick(State& state, double dt) override {
        if (state.amber_dashboard) update_demo_audio(state, dt);
        if (state.playback.playing && !state.playback.paused && state.playback.duration > 0.0) {
            state.playback.elapsed += dt;
            if (state.playback.elapsed >= state.playback.duration) {
                if (state.playback.stop_after_current) {
                    state.playback.playing = false;
                    state.playback.paused = false;
                    state.playback.elapsed = 0.0;
                    state.playback.stop_after_current = false;
                } else if (state.playback.repeat == RepeatMode::one) {
                    state.playback.elapsed = 0.0;
                } else {
                    advance_track(state, 1);
                }
            }
        }
    }

    const Pixels* artwork(const std::wstring& album_key) const override {
        auto it = covers_.find(album_key);
        return it == covers_.end() ? nullptr : &it->second;
    }

    void execute(Command command, size_t index, float value, State& state, HWND parent, POINT screen_anchor) override {
        switch (command) {
        case Command::open_native_menu:
            run_preview_native_menu(parent, screen_anchor, state);
            break;
        case Command::select_playlist:
            if (index < playlists_.size()) {
                state.favorites_view = false;
                bool changed = (index != state.playlist_index);
                state.playlist_index = index;
                state.depth = Depth::albums;
                state.hovered_wall_album = -1;
                if (changed) {
                    state.active_sort_mode = -1;
                    state.active_sort_desc = false;
                    rebuild_albums(state);
                    state.cf.target = 0.0;
                    state.cf.pos = 0.0;
                    state.cf.vel = 0.0;
                    state.grid_scroll = 0.f;
                    state.list_scroll = 0.f;
                }
                sync_playlists(state);
                update_fluid_target(state);
            }
            break;
        case Command::play_playlist:
            if (index < playlists_.size()) {
                const bool changed = (index != state.playlist_index);
                state.playlist_index = index;
                state.favorites_view = false;
                state.depth = Depth::albums;
                state.hovered_wall_album = -1;
                if (changed) {
                    state.active_sort_mode = -1;
                    state.active_sort_desc = false;
                    rebuild_albums(state);
                    state.cf.target = 0.0;
                    state.cf.pos = 0.0;
                    state.cf.vel = 0.0;
                    state.grid_scroll = 0.f;
                    state.list_scroll = 0.f;
                }
                if (!playlists_[index].albums.empty() && !playlists_[index].albums.front().tracks.empty()) {
                    playing_playlist_idx_ = index;
                    const auto& first = playlists_[index].albums.front();
                    start_track(state, first.catalog_index, first.tracks.front(), true, 0.0, false);
                }
                sync_playlists(state);
                update_fluid_target(state);
            }
            break;
        case Command::reorder_playlist: {
            size_t from = index;
            size_t to = static_cast<size_t>(std::lround(value));
            if (from < playlists_.size() && to < playlists_.size() && from != to) {
                std::string active_id = state.playlist_index < playlists_.size() ? playlists_[state.playlist_index].id : "";
                std::string play_id = playing_playlist_idx_ < playlists_.size() ? playlists_[playing_playlist_idx_].id : "";
                auto moved = std::move(playlists_[from]);
                playlists_.erase(playlists_.begin() + static_cast<ptrdiff_t>(from));
                playlists_.insert(playlists_.begin() + static_cast<ptrdiff_t>(to), std::move(moved));
                for (size_t i = 0; i < playlists_.size(); ++i) {
                    if (playlists_[i].id == active_id) state.playlist_index = i;
                    if (playlists_[i].id == play_id) playing_playlist_idx_ = i;
                }
                sync_playlists(state);
            }
            break;
        }
        case Command::lyrics_context:
            lyric_menu::show(*this, parent, screen_anchor, state);
            break;
        case Command::lyrics_reload:
            sync_playback_metadata(state);
            break;
        case Command::lyrics_search:
            state.show_notice(ui_text(state, L"在 foobar2000 中使用 ESLyric 搜索", L"Use ESLyric in foobar2000 to search lyrics"), 3.0);
            break;
        case Command::commit_rename_playlist: {
            size_t idx = state.rename_playlist_index;
            if (!state.rename_playlist_id.empty()) {
                const auto found = std::find_if(playlists_.begin(), playlists_.end(),
                    [&](const auto& playlist) { return playlist.id == state.rename_playlist_id; });
                idx = static_cast<size_t>(found - playlists_.begin());
            }
            std::wstring name = state.rename_playlist_text;
            while (!name.empty() && std::iswspace(name.front())) name.erase(name.begin());
            while (!name.empty() && std::iswspace(name.back())) name.pop_back();
            state.renaming_playlist = false;
            state.rename_playlist_text.clear();
            state.rename_playlist_id.clear();
            if (!name.empty() && idx < playlists_.size()) {
                playlists_[idx].name = name;
                sync_playlists(state);
                state.show_notice(ui_text(state, L"已重命名列表", L"Playlist renamed"));
            }
            break;
        }
        case Command::delete_playlist:
            if (playlists_.size() > 1 && index < playlists_.size()) {
                const bool removing_active = index == state.playlist_index;
                playlists_.erase(playlists_.begin() + static_cast<ptrdiff_t>(index));
                if (index < playing_playlist_idx_) --playing_playlist_idx_;
                else if (playing_playlist_idx_ >= playlists_.size()) playing_playlist_idx_ = 0;
                if (index < state.playlist_index) --state.playlist_index;
                if (state.playlist_index >= playlists_.size()) state.playlist_index = playlists_.size() - 1;
                if (removing_active) {
                    state.favorites_view = false;
                    state.depth = Depth::albums;
                    rebuild_albums(state);
                }
                sync_playlists(state);
                update_fluid_target(state);
                state.show_notice(ui_text(state, L"已删除播放列表", L"Playlist removed"));
            }
            break;
        case Command::playlist_context: {
            if (!parent || !IsWindow(parent)) break;
            const bool target = index < playlists_.size();
            const std::string target_id = target ? playlists_[index].id : std::string{};
            HMENU menu = create_playlist_menu({target, target && !playlists_[index].albums.empty(),
                true, true, playlists_.size() > 1, is_english_ui(state)});
            if (!menu) break;
            HWND fg = GetAncestor(parent, GA_ROOT);
            SetForegroundWindow(fg ? fg : parent);
            int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screen_anchor.x, screen_anchor.y, parent, nullptr);
            DestroyMenu(menu);
            if (!IsWindow(parent)) break;
            PostMessageW(parent, WM_NULL, 0, 0);
            if (choice == 6) {
                state.renaming_playlist = false;
                state.creating_playlist = true;
                state.create_playlist_text.clear();
                break;
            }
            if (choice == 5) {
                const auto& catalog = demo_catalog();
                for (size_t i = 0; i < catalog.size(); ++i) {
                    auto& cover = covers_[catalog[i].id];
                    auto refreshed = generate_demo_cover(i, catalog[i].mesh);
                    refreshed.revision = cover.revision + 1;
                    cover = std::move(refreshed);
                }
                break;
            }
            const auto found = std::find_if(playlists_.begin(), playlists_.end(),
                [&](const auto& playlist) { return playlist.id == target_id; });
            index = static_cast<size_t>(found - playlists_.begin());
            if (!choice || index >= playlists_.size()) break;
            if (choice == 1) {
                execute(Command::play_playlist, index, 0.f, state, parent, screen_anchor);
            } else if (choice == 2) {
                state.renaming_playlist = true;
                state.creating_playlist = false;
                state.rename_playlist_index = index;
                state.rename_playlist_id = target_id;
                state.rename_playlist_text = playlists_[index].name;
            } else if (choice == 3) {
                execute(Command::select_playlist, index, 0.f, state, parent, screen_anchor);
                execute(Command::browse_add_files, 0, 0.f, state, parent, screen_anchor);
            } else if (choice == 4) {
                execute(Command::delete_playlist, index, 0.f, state, parent, screen_anchor);
            }
            break;
        }
        case Command::toggle_favorites_view:
            sync_favorite_list(state);
            break;
        case Command::fav_track_play: {
            if (index < state.favorite_list.size()) {
                const auto& entry = state.favorite_list[index];
                const auto& catalog = demo_catalog();
                for (size_t ai = 0; ai < catalog.size(); ++ai) {
                    if (entry.album_key != catalog[ai].id) continue;
                    const size_t ti = entry.track.number > 0 ? static_cast<size_t>(entry.track.number - 1) : 0;
                    if (ti < catalog[ai].tracks.size()) {
                        start_track(state, ai, ti, true, 0.0, false);
                        break;
                    }
                }
            } else {
                const auto& favs = collect_favorite_tracks(state);
                if (index < favs.size() && state.playlist_index < playlists_.size()) {
                    const auto& fr = favs[index];
                    if (fr.album_index < playlists_[state.playlist_index].albums.size()) {
                        const auto& album = playlists_[state.playlist_index].albums[fr.album_index];
                        if (fr.track_index < album.tracks.size()) {
                            playing_playlist_idx_ = state.playlist_index;
                            start_track(state, album.catalog_index, album.tracks[fr.track_index], true, 0.0, false);
                        }
                    }
                }
            }
            break;
        }
        case Command::fav_track_unfav:
            if (index < state.favorite_list.size()) {
                toggle_fav_key(state, state.favorite_list[index].track.id);
            }
            break;
        case Command::queue_context: {
            const int row = state.queue_row(index);
            if (row < 0) break;
            const auto choice = queue_menu::show(parent, screen_anchor, static_cast<size_t>(row), queued_tracks_.size(), is_english_ui(state));
            if (choice != Command::none) execute(choice, index, 0.f, state, parent, screen_anchor);
            break;
        }
        case Command::commit_new_playlist: {
            std::wstring name = state.create_playlist_text;
            while (!name.empty() && std::iswspace(name.front())) name.erase(name.begin());
            while (!name.empty() && std::iswspace(name.back())) name.pop_back();
            if (name.empty()) name = L"新建播放列表 " + std::to_wstring(playlists_.size() + 1);
            std::vector<size_t> seed = {playing_album_global_};
            for (size_t i = 0; i < 6 && seed.size() < 6; ++i) {
                if (i != playing_album_global_) seed.push_back(i);
            }
            playlists_.insert(playlists_.begin() + 1, DemoPlaylist{"custom-" + std::to_string(++custom_playlist_id_), name, seed});
            if (playing_playlist_idx_ >= 1) ++playing_playlist_idx_;
            state.creating_playlist = false;
            state.create_playlist_text.clear();
            state.playlist_index = 1;
            state.depth = Depth::albums;
            rebuild_albums(state);
            state.cf.target = 0.0;
            state.cf.pos = 0.0;
            state.cf.vel = 0.0;
            sync_playlists(state);
            update_fluid_target(state);
            break;
        }
        case Command::play_pause:
            if (!state.playback.playing) {
                state.playback.playing = true;
                state.playback.paused = false;
            } else {
                state.playback.paused = !state.playback.paused;
            }
            break;
        case Command::stop_playback:
            state.playback.playing = false;
            state.playback.paused = false;
            state.playback.elapsed = 0.0;
            break;
        case Command::prev_track:
            if (state.playback.elapsed > 3.0) state.playback.elapsed = 0.0;
            else advance_track(state, -1);
            break;
        case Command::next_track:
            advance_track(state, 1);
            break;
        case Command::random_track:
            if (!queue_items_.empty()) {
                queue_pos_ = (queue_pos_ + 3) % queue_items_.size();
                auto [ai, ti] = queue_items_[queue_pos_];
                start_track(state, ai, ti, true, 0.0, true);
            }
            break;
        case Command::seek_ratio:
            state.playback.elapsed = std::clamp(double(value), 0.0, 1.0) * state.playback.duration;
            break;
        case Command::lyric_seek:
            if (state.lyrics_synced && index < state.lyrics.size()) {
                state.playback.elapsed = std::clamp(state.lyrics[index].time + state.user_lyric_offset, 0.0, std::max(0.0, state.playback.duration));
            }
            break;
        case Command::set_volume:
            state.playback.muted = false;
            state.playback.volume = std::clamp(value, 0.f, 1.f);
            state.playback.volume_db = volume_to_db(state.playback.volume);
            break;
        case Command::toggle_mute:
            state.playback.muted = !state.playback.muted;
            if (!state.playback.muted && state.playback.volume <= 0.001f) state.playback.volume = 0.5f;
            break;
        case Command::toggle_shuffle:
            state.playback.shuffle = !state.playback.shuffle;
            state.playback.order_index = state.playback.shuffle ? 4u : 0u;
            break;
        case Command::cycle_repeat:
            if (state.playback.repeat == RepeatMode::off) state.playback.repeat = RepeatMode::all;
            else if (state.playback.repeat == RepeatMode::all) state.playback.repeat = RepeatMode::one;
            else state.playback.repeat = RepeatMode::off;
            state.playback.order_index = state.playback.repeat == RepeatMode::one ? 2u : (state.playback.repeat == RepeatMode::all ? 1u : 0u);
            break;
        case Command::amber_order:
        case Command::amber_order_cycle: {
            static constexpr const wchar_t* kOrders[] = {
                L"Default", L"Repeat (playlist)", L"Repeat (track)", L"Random",
                L"Shuffle (tracks)", L"Shuffle (albums)", L"Shuffle (folders)",
            };
            const unsigned cur = state.playback.order_index;
            const unsigned next = cur == 0 ? 1u : cur == 1 ? 2u : cur == 2 ? 4u : 0u;
            state.playback.order_index = next;
            state.playback.order_name = kOrders[next % 7];
            state.playback.shuffle = (next >= 3 && next <= 6);
            state.playback.repeat = next == 2 ? RepeatMode::one : (next == 1 ? RepeatMode::all : RepeatMode::off);
            break;
        }
        case Command::set_playback_order: {
            static constexpr const wchar_t* kOrders[] = {
                L"Default", L"Repeat (playlist)", L"Repeat (track)", L"Random",
                L"Shuffle (tracks)", L"Shuffle (albums)", L"Shuffle (folders)",
            };
            state.playback.order_index = static_cast<unsigned>(index % 7);
            state.playback.order_name = kOrders[state.playback.order_index];
            state.playback.shuffle = (state.playback.order_index >= 3 && state.playback.order_index <= 6);
            state.playback.repeat = state.playback.order_index == 2 ? RepeatMode::one : (state.playback.order_index == 1 ? RepeatMode::all : RepeatMode::off);
            break;
        }
        case Command::toggle_stop_after:
            state.playback.stop_after_current = !state.playback.stop_after_current;
            break;
        case Command::toggle_cursor_follows:
            state.playback.cursor_follows = !state.playback.cursor_follows;
            break;
        case Command::toggle_playback_follows:
            state.playback.playback_follows = !state.playback.playback_follows;
            break;
        case Command::grid_quick_play:
            if (state.playlist_index < playlists_.size() &&
                index < state.albums.size() && index < playlists_[state.playlist_index].albums.size()) {
                const auto& album = playlists_[state.playlist_index].albums[index];
                const auto global_alb = album.catalog_index;
                if (global_alb == playing_album_global_) {
                    execute(Command::play_pause, 0, 0.f, state, parent, screen_anchor);
                } else if (!album.tracks.empty()) {
                    playing_playlist_idx_ = state.playlist_index;
                    start_track(state, global_alb, album.tracks.front(), true, 0.0);
                    sync_playlists(state);
                }
            }
            break;
        case Command::detail_play:
        case Command::turntable_toggle:
            if (state.playlist_index < playlists_.size() &&
                state.detail_album_index < playlists_[state.playlist_index].albums.size()) {
                const auto& album = playlists_[state.playlist_index].albums[state.detail_album_index];
                const auto global_alb = album.catalog_index;
                if (global_alb == playing_album_global_) {
                    execute(Command::play_pause, 0, 0.f, state, parent, screen_anchor);
                } else if (!album.tracks.empty()) {
                    playing_playlist_idx_ = state.playlist_index;
                    start_track(state, global_alb, album.tracks.front(), true, 0.0);
                    sync_playlists(state);
                }
            }
            break;
        case Command::detail_shuffle:
            if (state.playlist_index < playlists_.size() &&
                state.detail_album_index < playlists_[state.playlist_index].albums.size()) {
                state.playback.shuffle = true;
                const auto& album = playlists_[state.playlist_index].albums[state.detail_album_index];
                if (!album.tracks.empty()) {
                    const auto global_alb = album.catalog_index;
                    std::mt19937_64 rng(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
                    size_t ti = album.tracks[static_cast<size_t>(rng() % album.tracks.size())];
                    playing_playlist_idx_ = state.playlist_index;
                    start_track(state, global_alb, ti, true, 0.0);
                    sync_playlists(state);
                }
            }
            break;
        case Command::track_play:
        case Command::track_play_pause:
            if (state.is_list_view()) {
                size_t alb_idx = 0, trk_idx = 0;
                if (state.playlist_index < playlists_.size() &&
                    playlist_track_at(state, index, nullptr, &alb_idx, &trk_idx) &&
                    alb_idx < playlists_[state.playlist_index].albums.size()) {
                    const auto& album = playlists_[state.playlist_index].albums[alb_idx];
                    if (trk_idx >= album.tracks.size()) break;
                    const auto global_alb = album.catalog_index;
                    if (state.playback.playing && state.playlist_index == playing_playlist_idx_ &&
                        global_alb == playing_album_global_ && album.tracks[trk_idx] == playing_track_idx_) {
                        if (command == Command::track_play_pause) state.playback.paused = !state.playback.paused;
                        else state.playback.paused = false;
                    } else {
                        playing_playlist_idx_ = state.playlist_index;
                        start_track(state, global_alb, album.tracks[trk_idx], true, 0.0);
                        sync_playlists(state);
                    }
                }
            } else if (state.playlist_index < playlists_.size() && state.detail_album_index < playlists_[state.playlist_index].albums.size()) {
                const auto& album = playlists_[state.playlist_index].albums[state.detail_album_index];
                const auto global_alb = album.catalog_index;
                if (index >= album.tracks.size()) break;
                if (state.playback.playing && state.playlist_index == playing_playlist_idx_ &&
                    global_alb == playing_album_global_ && album.tracks[index] == playing_track_idx_) {
                    if (command == Command::track_play_pause) state.playback.paused = !state.playback.paused;
                    else state.playback.paused = false;
                } else {
                    playing_playlist_idx_ = state.playlist_index;
                    start_track(state, global_alb, album.tracks[index], true, 0.0);
                    sync_playlists(state);
                }
            }
            break;
        case Command::detail_enqueue: {
            if (state.playlist_index >= playlists_.size()) break;
            const auto& pl_albs = playlists_[state.playlist_index].albums;
            size_t local_alb = state.detail_album_index < state.albums.size() ? state.detail_album_index : index;
            if (local_alb < pl_albs.size()) enqueue_tracks(pl_albs[local_alb], state);
            break;
        }
        case Command::track_enqueue:
            if (state.favorites_view) {
                if (index < state.favorite_list.size()) {
                    const auto& entry = state.favorite_list[index];
                    const auto& catalog = demo_catalog();
                    for (size_t ai = 0; ai < catalog.size(); ++ai) {
                        if (entry.album_key != catalog[ai].id) continue;
                        const size_t ti = entry.track.number > 0 ? static_cast<size_t>(entry.track.number - 1) : 0;
                        if (ti < catalog[ai].tracks.size()) {
                            enqueue_tracks({ai, {ti}}, state, value > 0.f);
                            break;
                        }
                    }
                }
            } else if (state.is_list_view() && state.playlist_index < playlists_.size()) {
                const auto rows = state.track_action_rows(index);
                std::vector<DemoQueueEntry> added;
                for (size_t row : rows) {
                    size_t alb_idx = 0, trk_idx = 0;
                    if (!playlist_track_at(state, row, nullptr, &alb_idx, &trk_idx) ||
                        alb_idx >= playlists_[state.playlist_index].albums.size()) continue;
                    const auto& album = playlists_[state.playlist_index].albums[alb_idx];
                    if (trk_idx < album.tracks.size()) {
                        added.push_back({album.catalog_index, album.tracks[trk_idx], ++queue_entry_sequence_});
                    }
                }
                if (!added.empty()) {
                    queued_tracks_.insert(value > 0.f ? queued_tracks_.begin() : queued_tracks_.end(), added.begin(), added.end());
                    sync_queue(state);
                    state.show_notice(value > 0.f
                        ? ui_text(state, L"已设为下一首播放", L"Queued to play next")
                        : ui_text(state, L"已加入队尾", L"Added to queue"));
                }
            } else if (state.playlist_index < playlists_.size() &&
                       state.detail_album_index < playlists_[state.playlist_index].albums.size()) {
                const auto& album = playlists_[state.playlist_index].albums[state.detail_album_index];
                const auto rows = state.track_action_rows(index);
                if (!rows.empty() && rows.back() < album.tracks.size()) {
                    DemoPlaylistAlbum selection{album.catalog_index, {}};
                    for (const size_t row : rows) selection.tracks.push_back(album.tracks[row]);
                    enqueue_tracks(selection, state, value > 0.f);
                }
            }
            break;
        case Command::toggle_fav_now:
            toggle_fav_key(state, state.playback.track_id);
            break;
        case Command::track_fav:
            if (state.is_list_view()) {
                if (const Track* trk = playlist_track_at(state, index)) toggle_fav_key(state, trk->id);
            } else if (const auto* alb = state.detail_album(); alb && index < alb->tracks.size()) {
                toggle_fav_key(state, alb->tracks[index].id);
            }
            break;
        case Command::locate_playing_playlist: {
            if (!state.playback.playing || playing_playlist_idx_ >= playlists_.size()) {
                state.show_notice(ui_text(state, L"未在播放", L"Not playing"), 2.0);
                break;
            }
            state.favorites_view = false;
            const bool changed = state.playlist_index != playing_playlist_idx_;
            if (changed) {
                state.playlist_index = playing_playlist_idx_;
                rebuild_albums(state);
                sync_playlists(state);
                state.grid_scroll = 0.f;
            }
            const auto& albums = playlists_[playing_playlist_idx_].albums;
            const auto playing = std::find_if(albums.begin(), albums.end(), [&](const auto& album) {
                return album.catalog_index == playing_album_global_ &&
                    std::find(album.tracks.begin(), album.tracks.end(), playing_track_idx_) != album.tracks.end();
            });
            if (playing != albums.end()) {
                const auto track = std::find(playing->tracks.begin(), playing->tracks.end(), playing_track_idx_);
                locate_playing_album(state, static_cast<size_t>(playing - albums.begin()),
                    panel_client_bounds(window_), static_cast<size_t>(track - playing->tracks.begin()), PlaybackLocate::sync_all);
                if (changed && state.depth == Depth::albums && state.album_mode == AlbumMode::coverflow) {
                    state.cf.pos = state.cf.target;
                    state.cf.vel = 0.0;
                }
            }
            update_fluid_target(state);
            break;
        }
        case Command::dock_cover:
        case Command::locate_playing_track:
        case Command::locate_now_playing:
        case Command::dock_meta: {
            if (!state.playback.playing || playing_playlist_idx_ >= playlists_.size()) break;
            const bool preserve_view = (command == Command::dock_cover || command == Command::locate_now_playing);
            const bool playlist_changed = state.playlist_index != playing_playlist_idx_;
            if (playlist_changed) {
                state.playlist_index = playing_playlist_idx_;
                rebuild_albums(state);
                sync_playlists(state);
                state.grid_scroll = 0.f;
            }
            const auto& albums = playlists_[playing_playlist_idx_].albums;
            const auto playing = std::find_if(albums.begin(), albums.end(), [&](const auto& album) {
                return album.catalog_index == playing_album_global_ && std::find(album.tracks.begin(), album.tracks.end(), playing_track_idx_) != album.tracks.end();
            });
            if (playing != albums.end()) {
                const size_t target_idx = static_cast<size_t>(playing - albums.begin());
                const auto track = std::find(playing->tracks.begin(), playing->tracks.end(), playing_track_idx_);
                const auto mode = command == Command::locate_now_playing ? PlaybackLocate::sync_all :
                    preserve_view ? PlaybackLocate::preserve_view :
                    command == Command::locate_playing_track && !playlist_changed ? PlaybackLocate::reveal_track : PlaybackLocate::select_track;
                locate_playing_album(state, target_idx, panel_client_bounds(window_), static_cast<size_t>(track - playing->tracks.begin()), mode);
                if (playlist_changed && preserve_view && state.depth == Depth::albums && state.album_mode == AlbumMode::coverflow) {
                    state.cf.pos = state.cf.target;
                    state.cf.vel = 0.0;
                }
            }
            update_fluid_target(state);
            break;
        }
        case Command::lyric_offset_earlier: {
            const double step = (value > 0.01f && value < 10.f) ? static_cast<double>(value) : 0.5;
            state.user_lyric_offset = std::clamp(state.user_lyric_offset - step, -600.0, 600.0);
            wchar_t msg[40]{};
            swprintf(msg, 40, is_english_ui(state) ? L"Lyrics -%.1fs" : L"歌词提前 %.1fs", step);
            state.show_notice(msg, 2.0);
            break;
        }
        case Command::lyric_offset_later: {
            const double step = (value > 0.01f && value < 10.f) ? static_cast<double>(value) : 0.5;
            state.user_lyric_offset = std::clamp(state.user_lyric_offset + step, -600.0, 600.0);
            wchar_t msg[40]{};
            swprintf(msg, 40, is_english_ui(state) ? L"Lyrics +%.1fs" : L"歌词延后 %.1fs", step);
            state.show_notice(msg, 2.0);
            break;
        }
        case Command::lyric_offset_reset:
            state.user_lyric_offset = 0.0;
            state.show_notice(ui_text(state, L"歌词时序已恢复", L"Lyrics offset reset"), 2.0);
            break;
        case Command::browse_add_files:
        case Command::browse_add_folder:
            break;
        case Command::queue_move_up:
        case Command::queue_move_down: {
            const int row = state.queue_row(index);
            const int adjacent = row + (command == Command::queue_move_up ? -1 : 1);
            if (row >= 0 && adjacent >= 0 && static_cast<size_t>(adjacent) < queued_tracks_.size()) {
                std::swap(queued_tracks_[row], queued_tracks_[adjacent]);
                sync_queue(state);
            }
            break;
        }
        case Command::queue_reorder: {
            const int row = state.queue_row(index);
            if (row < 0 || queued_tracks_.empty()) break;
            const size_t dst = std::min<size_t>(static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                                                queued_tracks_.size() - 1);
            if (dst == static_cast<size_t>(row)) break;
            auto moved = std::move(queued_tracks_[static_cast<size_t>(row)]);
            queued_tracks_.erase(queued_tracks_.begin() + row);
            queued_tracks_.insert(queued_tracks_.begin() + static_cast<ptrdiff_t>(dst), std::move(moved));
            sync_queue(state);
            break;
        }
        case Command::track_drop_to_playlist: {
            if (index >= playlists_.size() || state.playlist_index >= playlists_.size()) break;
            const size_t src_row = static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value))));
            const auto rows = state.track_action_rows(src_row);
            if (rows.empty()) break;
            if (state.is_list_view()) {
                bool added = false;
                const auto& src_albums = playlists_[state.playlist_index].albums;
                for (size_t r : rows) {
                    size_t ai = 0, ti = 0;
                    if (!playlist_track_at(state, r, nullptr, &ai, &ti) || ai >= src_albums.size() || ti >= src_albums[ai].tracks.size()) continue;
                    DemoPlaylistAlbum copy{};
                    copy.catalog_index = src_albums[ai].catalog_index;
                    copy.tracks.push_back(src_albums[ai].tracks[ti]);
                    playlists_[index].albums.push_back(std::move(copy));
                    added = true;
                }
                if (added) {
                    if (index == state.playlist_index) rebuild_albums(state);
                    sync_playlists(state);
                    state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + playlists_[index].name);
                }
                break;
            }
            if (state.detail_album_index >= playlists_[state.playlist_index].albums.size()) break;
            const auto& src_album = playlists_[state.playlist_index].albums[state.detail_album_index];
            auto copy = src_album;
            copy.tracks.clear();
            for (size_t r : rows) {
                if (r < src_album.tracks.size()) copy.tracks.push_back(src_album.tracks[r]);
            }
            if (!copy.tracks.empty()) {
                playlists_[index].albums.push_back(std::move(copy));
                if (index == state.playlist_index) rebuild_albums(state);
                sync_playlists(state);
                state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + playlists_[index].name);
            }
            break;
        }
        case Command::track_reorder: {
            if (state.playlist_index >= playlists_.size()) break;
            if (state.is_list_view()) {
                const auto& flat = flat_playlist_tracks(state);
                if (index >= flat.size() || flat.empty()) break;
                const size_t dst = std::min<size_t>(static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                                                    flat.size() - 1);
                if (dst == index) break;
                const auto src_ref = flat[index];
                const auto dst_ref = flat[dst];
                auto& pl_albs = playlists_[state.playlist_index].albums;
                if (src_ref.album_index < pl_albs.size() && dst_ref.album_index < pl_albs.size() &&
                    src_ref.album_index == dst_ref.album_index) {
                    auto& trks = pl_albs[src_ref.album_index].tracks;
                    if (src_ref.track_index < trks.size() && dst_ref.track_index < trks.size()) {
                        const size_t moved = trks[src_ref.track_index];
                        trks.erase(trks.begin() + static_cast<ptrdiff_t>(src_ref.track_index));
                        trks.insert(trks.begin() + static_cast<ptrdiff_t>(dst_ref.track_index), moved);
                        refresh(state);
                    }
                }
                break;
            }
            if (state.detail_album_index >= playlists_[state.playlist_index].albums.size()) break;
            auto& alb = playlists_[state.playlist_index].albums[state.detail_album_index];
            if (index >= alb.tracks.size()) break;
            const size_t dst = std::min<size_t>(static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                                                alb.tracks.size() - 1);
            if (dst == index) break;
            const size_t moved = alb.tracks[index];
            alb.tracks.erase(alb.tracks.begin() + static_cast<ptrdiff_t>(index));
            alb.tracks.insert(alb.tracks.begin() + static_cast<ptrdiff_t>(dst), moved);
            refresh(state);
            break;
        }
        case Command::cycle_replaygain:
            state.playback.replaygain_mode = (state.playback.replaygain_mode + 1u) % 4u;
            break;
        case Command::queue_remove:
            if (const int row = state.queue_row(index); row >= 0) {
                queued_tracks_.erase(queued_tracks_.begin() + row);
                sync_queue(state);
            }
            break;
        case Command::queue_clear:
            queued_tracks_.clear();
            sync_queue(state);
            break;
        case Command::queue_play:
            if (const int row = state.queue_row(index); row >= 0) play_queue_row(state, static_cast<size_t>(row));
            break;
        case Command::undo_removal:
            if (!state.can_undo_removal() || state.removal_revision != edit_revision_) break;
            [[fallthrough]];
        case Command::undo_playlist:
        case Command::redo_playlist: {
            if (state.playlist_index >= playlists_.size()) break;
            auto& playlist = playlists_[state.playlist_index];
            const bool redo = command == Command::redo_playlist;
            auto& history = (redo ? redo_stacks_ : undo_stacks_)[playlist.id];
            if (history.empty()) break;
            (redo ? undo_stacks_ : redo_stacks_)[playlist.id].push_back(std::move(playlist.albums));
            playlist.albums = std::move(history.back());
            history.pop_back();
            ++edit_revision_;
            rebuild_albums(state);
            if (state.albums.empty()) {
                state.depth = Depth::albums;
                state.detail_album_index = 0;
                state.detail_album_key.clear();
            } else {
                state.detail_album_index = std::min(state.detail_album_index, state.albums.size() - 1);
                state.detail_album_key = state.albums[state.detail_album_index].key;
            }
            sync_playlists(state);
            update_fluid_target(state);
            state.show_notice(redo
                ? ui_text(state, L"已重做列表更改", L"Playlist change redone")
                : ui_text(state, L"已撤销列表更改", L"Playlist change undone"));
            break;
        }
        case Command::delete_track: {
            if (!owns_catalog(state) || state.playlist_index >= playlists_.size()) break;
            if (state.is_list_view()) {
                const auto rows = state.track_action_rows(index);
                if (rows.empty()) break;
                std::vector<std::pair<size_t, size_t>> targets;
                for (size_t row : rows) {
                    size_t ai = 0, ti = 0;
                    if (playlist_track_at(state, row, nullptr, &ai, &ti)) targets.emplace_back(ai, ti);
                }
                if (targets.empty()) break;
                push_playlist_undo(state, state.playlist_index);
                std::sort(targets.begin(), targets.end(), [](const auto& a, const auto& b) {
                    return a.first != b.first ? a.first > b.first : a.second > b.second;
                });
                auto& pl_albs = playlists_[state.playlist_index].albums;
                for (const auto& [ai, ti] : targets) {
                    if (ai < pl_albs.size() && ti < pl_albs[ai].tracks.size()) {
                        pl_albs[ai].tracks.erase(pl_albs[ai].tracks.begin() + static_cast<ptrdiff_t>(ti));
                        if (pl_albs[ai].tracks.empty()) {
                            pl_albs.erase(pl_albs.begin() + static_cast<ptrdiff_t>(ai));
                        }
                    }
                }
                const int prev_focus = state.focused_track_index;
                rebuild_albums(state);
                const size_t remaining = flat_playlist_tracks(state).size();
                state.focus_track(remaining ? std::min(prev_focus, static_cast<int>(remaining) - 1) : -1);
                sync_playlists(state);
                update_fluid_target(state);
                state.show_removal_notice(L"已从列表移除曲目", edit_revision_);
                break;
            }
            if (state.detail_album_index >= state.albums.size() ||
                state.detail_album_index >= playlists_[state.playlist_index].albums.size()) break;
            auto& target_album = state.albums[state.detail_album_index];
            const auto rows = state.track_action_rows(index);
            if (rows.empty() || rows.back() >= target_album.tracks.size()) break;
            push_playlist_undo(state, state.playlist_index);
            auto& tracks = playlists_[state.playlist_index].albums[state.detail_album_index].tracks;
            for (auto row = rows.rbegin(); row != rows.rend(); ++row) {
                if (*row < tracks.size()) tracks.erase(tracks.begin() + static_cast<ptrdiff_t>(*row));
                target_album.total_duration -= std::max(0.0, target_album.tracks[*row].duration);
                target_album.tracks.erase(target_album.tracks.begin() + static_cast<ptrdiff_t>(*row));
            }
            target_album.total_duration = std::max(0.0, target_album.total_duration);
            target_album.invalidate_track_layout();
            if (target_album.tracks.empty()) {
                auto& pl_albs = playlists_[state.playlist_index].albums;
                if (state.detail_album_index < pl_albs.size()) {
                    pl_albs.erase(pl_albs.begin() + static_cast<ptrdiff_t>(state.detail_album_index));
                }
                state.albums.erase(state.albums.begin() + static_cast<ptrdiff_t>(state.detail_album_index));
                state.depth = Depth::albums;
                state.detail_scroll = 0.f;
                state.focus_track(-1);
                if (state.albums.empty()) {
                    state.detail_album_index = 0;
                    state.detail_album_key.clear();
                    state.cf.pos = state.cf.target = state.cf.vel = 0.0;
                } else {
                    if (state.detail_album_index >= state.albums.size()) state.detail_album_index = state.albums.size() - 1;
                    state.detail_album_key = state.albums[state.detail_album_index].key;
                    const double max_pos = static_cast<double>(state.albums.size() - 1);
                    if (state.cf.target > max_pos) state.cf.target = max_pos;
                    if (state.cf.pos > max_pos) state.cf.pos = max_pos;
                    state.cf.vel = 0.0;
                }
                sync_playlists(state);
            } else {
                const int focus = state.focused_track_index;
                const auto before = std::lower_bound(rows.begin(), rows.end(), static_cast<size_t>(std::max(0, focus))) - rows.begin();
                state.focus_track(std::min(focus - static_cast<int>(before), static_cast<int>(target_album.tracks.size()) - 1));
                sync_playlists(state);
            }
            update_fluid_target(state);
            state.albums_changed();
            state.show_removal_notice(L"已从列表移除曲目", edit_revision_);
            break;
        }
        case Command::track_context:
        case Command::fav_track_context: {
            const bool from_fav = command == Command::fav_track_context;
            const auto revision = edit_revision_;
            DemoPlaylistAlbum selection{};
            std::string track_id;
            const auto source_playlist = state.active_playlist_id;
            std::vector<size_t> rows;
            if (from_fav) {
                if (index >= state.favorite_list.size()) break;
                const auto& entry = state.favorite_list[index];
                const auto& catalog = demo_catalog();
                const auto album = std::find_if(catalog.begin(), catalog.end(), [&](const auto& src) { return src.id == entry.album_key; });
                if (album == catalog.end() || !entry.track.number || entry.track.number > album->tracks.size()) break;
                selection = {static_cast<size_t>(album - catalog.begin()), {entry.track.number - 1u}};
                track_id = entry.track.id;
            } else if (state.is_list_view()) {
                size_t ai = 0, ti = 0;
                const Track* trk = playlist_track_at(state, index, nullptr, &ai, &ti);
                if (!owns_catalog(state) || !trk || ai >= playlists_[state.playlist_index].albums.size()) break;
                const auto& entry = playlists_[state.playlist_index].albums[ai];
                if (ti >= entry.tracks.size()) break;
                rows = state.track_action_rows(index);
                selection.catalog_index = entry.catalog_index;
                selection.tracks.push_back(entry.tracks[ti]);
                track_id = trk->id;
            } else {
                const auto* album = state.detail_album();
                if (!owns_catalog(state) || !album || index >= album->tracks.size()) break;
                const auto& entry = playlists_[state.playlist_index].albums[state.detail_album_index];
                rows = state.track_action_rows(index);
                if (rows.empty() || rows.back() >= entry.tracks.size()) break;
                selection.catalog_index = entry.catalog_index;
                for (const auto row : rows) selection.tracks.push_back(entry.tracks[row]);
                track_id = album->tracks[index].id;
            }
            const auto choice = run_media_menu(command, selection, from_fav || state.favorites.contains(track_id),
                                               state, parent, screen_anchor);
            if (!choice) break;
            if (from_fav) {
                if (index >= state.favorite_list.size() || state.favorite_list[index].track.id != track_id) break;
            } else if (state.is_list_view()) {
                const Track* trk = playlist_track_at(state, index);
                if (revision != edit_revision_ || state.active_playlist_id != source_playlist || !trk ||
                    trk->id != track_id || state.track_action_rows(index) != rows) break;
            } else {
                const auto* album = state.detail_album();
                if (revision != edit_revision_ || state.active_playlist_id != source_playlist || !album ||
                    index >= album->tracks.size() || album->tracks[index].id != track_id || state.track_action_rows(index) != rows) break;
            }
            if (choice == media_menu::play)
                execute(from_fav ? Command::fav_track_play : Command::track_play, index, 0.f, state, parent, screen_anchor);
            else if (choice == media_menu::favorite)
                execute(from_fav ? Command::fav_track_unfav : Command::track_fav, index, 0.f, state, parent, screen_anchor);
            else if (choice == media_menu::enqueue || choice == media_menu::play_next)
                enqueue_tracks(selection, state, choice == media_menu::play_next);
            else if (choice == media_menu::remove && !from_fav)
                execute(Command::delete_track, index, 0.f, state, parent, screen_anchor);
            break;
        }
        case Command::delete_album: {
            if (!owns_catalog(state)) break;
            auto& pl_albs = playlists_[state.playlist_index].albums;
            if (index >= state.albums.size() || index >= pl_albs.size()) break;
            push_playlist_undo(state, state.playlist_index);
            const bool deleting_open_detail = (state.depth == Depth::tracks && state.detail_album_index == index);
            pl_albs.erase(pl_albs.begin() + static_cast<ptrdiff_t>(index));
            state.albums.erase(state.albums.begin() + static_cast<ptrdiff_t>(index));
            state.albums_changed();
            if (state.albums.empty()) {
                state.depth = Depth::albums;
                state.detail_album_index = 0;
                state.detail_album_key.clear();
                state.detail_scroll = 0.f;
                state.focus_track(-1);
                state.cf.pos = state.cf.target = state.cf.vel = 0.0;
            } else {
                if (deleting_open_detail) {
                    state.depth = Depth::albums;
                    state.detail_scroll = 0.f;
                    state.focus_track(-1);
                }
                if (state.detail_album_index > index) --state.detail_album_index;
                if (state.detail_album_index >= state.albums.size()) state.detail_album_index = state.albums.size() - 1;
                state.detail_album_key = state.albums[state.detail_album_index].key;
                const double max_pos = static_cast<double>(state.albums.size() - 1);
                if (state.cf.target > max_pos) state.cf.target = max_pos;
                if (state.cf.pos > max_pos) state.cf.pos = max_pos;
                state.cf.vel = 0.0;
            }
            sync_playlists(state);
            update_fluid_target(state);
            state.show_removal_notice(L"已从列表移除专辑", edit_revision_);
            break;
        }
        case Command::album_context: {
            if (!owns_catalog(state) || index >= state.albums.size()) break;
            const auto revision = edit_revision_;
            const auto key = state.albums[index].key;
            const auto selection = playlists_[state.playlist_index].albums[index];
            if (selection.tracks.empty()) break;
            const auto choice = run_media_menu(command, selection, false, state, parent, screen_anchor);
            if (!choice || revision != edit_revision_ || index >= state.albums.size() || state.albums[index].key != key) break;
            if (choice == media_menu::play || choice == media_menu::shuffle) {
                size_t row = 0;
                if (choice == media_menu::shuffle && !selection.tracks.empty()) {
                    state.playback.shuffle = true;
                    std::mt19937_64 rng(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
                    row = static_cast<size_t>(rng() % selection.tracks.size());
                }
                playing_playlist_idx_ = state.playlist_index;
                start_track(state, selection.catalog_index, selection.tracks[row], true, 0.0);
                sync_playlists(state);
            } else if (choice == media_menu::enqueue || choice == media_menu::play_next) {
                enqueue_tracks(selection, state, choice == media_menu::play_next);
            } else if (choice == media_menu::remove) {
                execute(Command::delete_album, index, 0.f, state, parent, screen_anchor);
            }
            break;
        }
        case Command::sort_playlist: {
            if (state.playlist_index >= playlists_.size() || index > static_cast<size_t>(SortMode::shuffle)) break;
            const auto mode = static_cast<SortMode>(index);
            bool desc = false;
            if (mode == SortMode::shuffle) {
                desc = false;
            } else if (value > 0.5f) {
                desc = false;
            } else if (value < -0.5f) {
                desc = true;
            } else if (state.active_sort_mode == static_cast<int>(index)) {
                desc = !state.active_sort_desc;
            } else {
                desc = (default_sort_direction(mode) == SortDirection::descending);
            }
            state.active_sort_mode = static_cast<int>(index);
            state.active_sort_desc = desc;

            auto& indices = playlists_[state.playlist_index].albums;
            const auto& catalog = demo_catalog();
            if (state.albums.size() != indices.size()) rebuild_albums(state);
            push_playlist_undo(state, state.playlist_index);
            const uint64_t seed = 0x51A79E3779B97F4Aull ^ (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
            sort_albums(state.albums, mode, desc ? SortDirection::descending : SortDirection::ascending, seed);
            std::vector<DemoPlaylistAlbum> reordered;
            std::vector<bool> used(indices.size(), false);
            reordered.reserve(state.albums.size());
            for (const auto& alb : state.albums) {
                for (size_t i = 0; i < indices.size(); ++i) {
                    if (!used[i] && catalog[indices[i].catalog_index].id == alb.key) {
                        used[i] = true;
                        reordered.push_back(indices[i]);
                        break;
                    }
                }
            }
            if (reordered.size() == indices.size()) indices = std::move(reordered);
            rebuild_albums(state);
            state.grid_scroll = 0.f;
            state.cf.target = 0.0;
            state.cf.pos = 0.0;
            state.cf.vel = 0.0;
            update_fluid_target(state);
            break;
        }
        case Command::reorder_album: {
            if (!owns_catalog(state) || state.playlist_index >= playlists_.size()) break;
            auto& indices = playlists_[state.playlist_index].albums;
            if (indices.size() < 2) break;
            const size_t from = index;
            const int to_raw = static_cast<int>(std::lround(value));
            if (from >= indices.size() || to_raw < 0) break;
            const size_t to = std::min(static_cast<size_t>(to_raw), indices.size() - 1);
            if (from == to) break;
            push_playlist_undo(state, state.playlist_index);
            auto moved = std::move(indices[from]);
            indices.erase(indices.begin() + static_cast<std::ptrdiff_t>(from));
            indices.insert(indices.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
            state.active_sort_mode = -1;
            const float keep_scroll = state.grid_scroll;
            rebuild_albums(state);
            sync_playlists(state);
            state.grid_scroll = keep_scroll;
            state.cf.target = static_cast<double>(to);
            state.cf.pos = static_cast<double>(to);
            state.cf.vel = 0.0;
            state.show_notice(ui_text(state, L"已调整专辑顺序", L"Album order updated"), 1.4);
            update_fluid_target(state);
            break;
        }
        case Command::sort_tracks: {
            if (index >= kTrackSortCount || state.albums.empty()) break;
            const bool desc = (index != 4) && (value < -0.5f);
            const auto& flat = flat_playlist_tracks(state);
            if (flat.size() < 2) break;
            std::vector<PlaylistTrackRef> order = flat;
            if (index == 4) {
                const uint64_t seed = 0x51A79E3779B97F4Aull ^ (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
                std::mt19937_64 rng(seed);
                std::shuffle(order.begin(), order.end(), rng);
            } else {
                auto lower_w = [](const std::wstring& s) {
                    std::wstring out = s;
                    for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
                    return out;
                };
                auto cmp_w_dir = [&](const std::wstring& x, const std::wstring& y) -> int {
                    const auto lx = lower_w(x), ly = lower_w(y);
                    if (lx.empty() != ly.empty()) return lx.empty() ? 1 : -1;
                    const int c = lx.compare(ly);
                    return desc ? -c : c;
                };
                auto cmp_num_dir = [&](auto x, auto y) -> int {
                    if ((x == 0) != (y == 0)) return (x == 0) ? 1 : -1;
                    if (x == y) return 0;
                    const int c = x < y ? -1 : 1;
                    return desc ? -c : c;
                };
                auto spec_rank = [](const Track& trk) -> uint64_t {
                    if (trk.rate == 0) return 0;
                    if (trk.bits == 1 && trk.rate >= 2822400u) return 100000000000ull + static_cast<uint64_t>(trk.rate);
                    return static_cast<uint64_t>(trk.rate) * static_cast<uint64_t>(std::max(1u, trk.bits));
                };
                std::stable_sort(order.begin(), order.end(), [&](const PlaylistTrackRef& a, const PlaylistTrackRef& b) {
                    const auto& alb_a = state.albums[a.album_index];
                    const auto& alb_b = state.albums[b.album_index];
                    const auto& ta = alb_a.tracks[a.track_index];
                    const auto& tb = alb_b.tracks[b.track_index];
                    switch (index) {
                    case 0:
                        if (int c = cmp_w_dir(ta.title, tb.title); c != 0) return c < 0;
                        break;
                    case 1:
                        if (int c = cmp_w_dir(ta.credited_artists(), tb.credited_artists()); c != 0) return c < 0;
                        break;
                    case 2:
                        if (int c = cmp_w_dir(ta.album.empty() ? alb_a.title : ta.album, tb.album.empty() ? alb_b.title : tb.album); c != 0)
                            return c < 0;
                        break;
                    case 3:
                        if (ta.duration != tb.duration) return desc ? (ta.duration > tb.duration) : (ta.duration < tb.duration);
                        break;
                    case 5:
                        if (int c = cmp_w_dir(ta.year.empty() ? alb_a.year : ta.year, tb.year.empty() ? alb_b.year : tb.year); c != 0)
                            return c < 0;
                        break;
                    case 6:
                        if (int c = cmp_w_dir(!ta.codec.empty() ? ta.codec : ta.spec, !tb.codec.empty() ? tb.codec : tb.spec); c != 0)
                            return c < 0;
                        break;
                    case 7:
                        if (int c = cmp_num_dir(spec_rank(ta), spec_rank(tb)); c != 0) return c < 0;
                        break;
                    case 8:
                        if (int c = cmp_num_dir(ta.bitrate, tb.bitrate); c != 0) return c < 0;
                        break;
                    case 9:
                        if (int c = cmp_num_dir(ta.file_size, tb.file_size); c != 0) return c < 0;
                        break;
                    case 10:
                        if (int c = cmp_w_dir(ta.genre, tb.genre); c != 0) return c < 0;
                        break;
                    case 11:
                        if (int c = cmp_w_dir(ta.composer, tb.composer); c != 0) return c < 0;
                        break;
                    case 12:
                        if (ta.disc != tb.disc) return desc ? (ta.disc > tb.disc) : (ta.disc < tb.disc);
                        if (int c = cmp_num_dir(ta.number, tb.number); c != 0) return c < 0;
                        break;
                    case 13:
                        if (ta.favorite != tb.favorite) return desc ? ta.favorite : !ta.favorite;
                        break;
                    }
                    return a.source_index < b.source_index;
                });
            }
            for (size_t i = 0; i < order.size(); ++i) {
                state.albums[order[i].album_index].tracks[order[i].track_index].source_index = i;
            }
            state.list_scroll = 0.f;
            state.albums_changed();
            break;
        }
        default:
            break;
        }
    }

    void import_paths(const std::vector<std::filesystem::path>&, State&, HWND, size_t = SIZE_MAX) override {}

private:
    void sync_favorite_list(State& state) {
        state.favorite_list.clear();
        const auto& catalog = demo_catalog();
        for (const auto& src : catalog) {
            std::string narrow_id;
            for (wchar_t ch : std::wstring_view(src.id)) narrow_id.push_back(char(ch));
            for (size_t ti = 0; ti < src.tracks.size(); ++ti) {
                std::string tid = narrow_id + "-" + std::to_string(ti);
                if (!state.favorites.count(tid)) continue;
                Track t;
                t.id = std::move(tid);
                t.title = src.tracks[ti].title;
                t.artist = src.artist;
                t.album_artist = src.artist;
                t.album = src.title;
                t.year = src.year;
                t.spec = src.spec;
                {
                    const std::wstring_view sv(src.spec);
                    const size_t sp = sv.find(L' ');
                    t.codec = sp == std::wstring_view::npos ? std::wstring(sv) : std::wstring(sv.substr(0, sp));
                    const unsigned base_br = sv.find(L"128") != std::wstring_view::npos ? 11290u
                        : sv.find(L"DSD") != std::wstring_view::npos ? 5645u
                        : sv.find(L"192") != std::wstring_view::npos ? 4920u
                        : sv.find(L"24/") != std::wstring_view::npos ? 2840u
                        : 942u;
                    const unsigned jitter = sv.find(L"DSD") != std::wstring_view::npos ? 0u : static_cast<unsigned>(((ti * 73u + 19u) % 140u));
                    t.bitrate = base_br + jitter;
                }
                t.number = static_cast<unsigned>(ti + 1);
                t.duration = src.tracks[ti].duration;
                t.favorite = true;
                state.favorite_list.push_back(FavoriteEntry{std::move(t), src.id});
            }
        }
    }

    void toggle_fav_key(State& state, const std::string& id) {
        if (id.empty()) return;
        state.invalidate_favorites();
        if (state.favorites.count(id)) state.favorites.erase(id);
        else state.favorites.insert(id);
        state.playback.favorite = state.favorites.count(state.playback.track_id) > 0;
        for (auto& alb : state.albums) {
            for (auto& trk : alb.tracks) {
                trk.favorite = state.favorites.count(trk.id) > 0;
            }
        }
        sync_favorite_list(state);
    }

    void sync_playlists(State& state) {
        const auto& catalog = demo_catalog();
        state.playlists.clear();
        for (size_t i = 0; i < playlists_.size(); ++i) {
            Playlist pl;
            pl.id = playlists_[i].id;
            pl.name = playlists_[i].name;
            pl.album_count = playlists_[i].albums.size();
            pl.is_playing = (i == playing_playlist_idx_);
            for (size_t k = 0; k < playlists_[i].albums.size(); ++k) {
                const auto& entry = playlists_[i].albums[k];
                const auto ai = entry.catalog_index;
                pl.track_count += entry.tracks.size();
                if (pl.mosaic_keys.size() < 4) pl.mosaic_keys.push_back(catalog[ai].id);
            }
            state.playlists.push_back(std::move(pl));
        }
        if (state.playlist_index < playlists_.size() && state.active_playlist_id != playlists_[state.playlist_index].id) {
            state.active_playlist_id = playlists_[state.playlist_index].id;
            state.removal_playlist_id.clear();
            ++edit_revision_;
        }
    }

    void rebuild_albums(State& state) {
        const auto& catalog = demo_catalog();
        state.focus_track(-1);
        state.albums.clear();
        if (state.playlist_index >= playlists_.size()) {
            state.albums_changed();
            return;
        }
        state.catalog_playlist_id = playlists_[state.playlist_index].id;
        size_t source_seq = 0;
        for (const auto& entry : playlists_[state.playlist_index].albums) {
            const auto& src = catalog[entry.catalog_index];
            Album alb;
            alb.key = src.id;
            alb.title = src.title;
            alb.artist = src.artist;
            alb.year = src.year;
            alb.spec = src.spec;
            alb.mesh_colors = src.mesh;
            alb.has_custom_mesh = true;
            for (const auto ti : entry.tracks) {
                Track t;
                std::string narrow_id;
                for (wchar_t ch : std::wstring_view(src.id)) narrow_id.push_back(char(ch));
                t.id = narrow_id + "-" + std::to_string(ti);
                t.title = src.tracks[ti].title;
                t.artist = src.artist;
                t.album_artist = src.artist;
                t.album = src.title;
                t.year = src.year;
                t.spec = src.spec;
                {
                    const std::wstring_view sv(src.spec);
                    const size_t sp = sv.find(L' ');
                    t.codec = sp == std::wstring_view::npos ? std::wstring(sv) : std::wstring(sv.substr(0, sp));
                    const unsigned base_br = sv.find(L"128") != std::wstring_view::npos ? 11290u
                        : sv.find(L"DSD") != std::wstring_view::npos ? 5645u
                        : sv.find(L"192") != std::wstring_view::npos ? 4920u
                        : sv.find(L"24/") != std::wstring_view::npos ? 2840u
                        : 942u;
                    const unsigned jitter = sv.find(L"DSD") != std::wstring_view::npos ? 0u : static_cast<unsigned>(((ti * 73u + 19u) % 140u));
                    t.bitrate = base_br + jitter;
                    if (sv.find(L"DSD128") != std::wstring_view::npos) { t.bits = 1; t.rate = 5644800; }
                    else if (sv.find(L"DSD") != std::wstring_view::npos) { t.bits = 1; t.rate = 2822400; }
                    else if (sv.find(L"24/192") != std::wstring_view::npos) { t.bits = 24; t.rate = 192000; }
                    else if (sv.find(L"24/96") != std::wstring_view::npos) { t.bits = 24; t.rate = 96000; }
                    else if (sv.find(L"24/88") != std::wstring_view::npos) { t.bits = 24; t.rate = 88200; }
                    else { t.bits = 16; t.rate = 44100; }
                }
                static constexpr const wchar_t* kDemoGenres[] = {
                    L"Ambient Jazz", L"Chamber", L"Neo-Classical", L"Downtempo", L"Acoustic", L"Electronic"
                };
                t.genre = kDemoGenres[entry.catalog_index % 6];
                t.composer = src.artist;
                t.number = static_cast<unsigned>(ti + 1);
                t.source_index = source_seq++;
                t.duration = src.tracks[ti].duration;
                t.file_size = static_cast<uint64_t>(t.duration * static_cast<double>(t.bitrate) * 125.0);
                t.favorite = state.favorites.count(t.id) > 0;
                alb.total_duration += t.duration;
                alb.tracks.push_back(std::move(t));
            }
            state.albums.push_back(std::move(alb));
        }
        state.albums_changed();
    }

    void build_queue_from(size_t pl_idx, size_t start_global_alb) {
        queue_items_.clear();
        if (pl_idx >= playlists_.size()) return;
        const auto& order = playlists_[pl_idx].albums;
        const auto first = std::find_if(order.begin(), order.end(), [&](const auto& entry) {
            return entry.catalog_index == start_global_alb;
        });
        const size_t start = first == order.end() ? 0 : static_cast<size_t>(first - order.begin());
        for (size_t offset = 0; offset < order.size(); ++offset) {
            const auto& entry = order[(start + offset) % order.size()];
            for (auto track : entry.tracks) queue_items_.emplace_back(entry.catalog_index, track);
        }
    }

    void sync_playback_metadata(State& state) {
        const auto& catalog = demo_catalog();
        const auto& alb = catalog[playing_album_global_];
        const auto& trk = alb.tracks[playing_track_idx_];
        std::string narrow_id;
        for (wchar_t ch : std::wstring_view(alb.id)) narrow_id.push_back(char(ch));
        state.playback.track_id = narrow_id + "-" + std::to_string(playing_track_idx_);
        state.playback.album_key = alb.id;
        state.playback.title = trk.title;
        state.playback.artist = alb.artist;
        state.playback.album_title = alb.title;
        state.playback.spec = alb.spec;
        state.playback.codec = L"FLAC";
        state.playback.sample_rate = 96000;
        state.playback.bits = 24;
        state.playback.channels = 2;
        state.playback.bitrate = 2880;
        state.playback.has_replaygain = true;
        state.playback.replaygain_db = -3.40f;
        state.playback.output_device = L"WASAPI Exclusive";
        state.playback.duration = trk.duration;
        state.playback.favorite = state.favorites.count(state.playback.track_id) > 0;
        state.playback.playing_playlist_id = playlists_[playing_playlist_idx_].id;

        ++state.lyrics_revision;
        state.lyrics.clear();
        for (const auto& l : alb.lyrics) {
            state.lyrics.push_back({l.time, l.orig, l.trans});
        }
        state.last_lyric_index = -1;

    }

    void sync_queue(State& state) const {
        const size_t selected = state.selected_queue_index >= 0 && static_cast<size_t>(state.selected_queue_index) < state.queue.size()
            ? state.queue[state.selected_queue_index].entry_id : 0;
        state.queue.clear();
        for (const auto& item : queued_tracks_) {
            const auto& qa = demo_catalog()[item.album];
            const auto& qt = qa.tracks[item.track];
            std::string qid;
            for (wchar_t ch : std::wstring_view(qa.id)) qid.push_back(char(ch));
            qid += "-" + std::to_string(item.track);
            state.queue.push_back({qid, qa.id, qt.title, qa.artist, qt.duration, SIZE_MAX, SIZE_MAX, false, item.id});
        }
        state.selected_queue_index = state.queue_row(selected);
    }

    void play_queue_row(State& state, size_t row) {
        const auto item = queued_tracks_[row];
        queued_tracks_.erase(queued_tracks_.begin() + row);
        sync_queue(state);
        start_track(state, item.album, item.track, true, 0.0);
    }

    void start_track(State& state, size_t global_alb, size_t trk_idx, bool play, double elapsed, bool keep_queue = false) {
        const bool had_track = !state.playback.track_id.empty();
        const auto& catalog = demo_catalog();
        playing_album_global_ = std::min(global_alb, catalog.size() - 1);
        playing_track_idx_ = std::min(trk_idx, catalog[playing_album_global_].tracks.size() - 1);
        state.playback.playing = play;
        state.playback.paused = !play;
        state.playback.elapsed = elapsed;
        state.waveform = demo_waveform(playing_album_global_, playing_track_idx_);
        if (state.amber_dashboard) update_demo_audio(state, .2);
        if (!keep_queue) {
            build_queue_from(playing_playlist_idx_, playing_album_global_);
            const auto playing = std::find(queue_items_.begin(), queue_items_.end(), std::pair{playing_album_global_, playing_track_idx_});
            queue_pos_ = playing == queue_items_.end() ? 0 : static_cast<size_t>(playing - queue_items_.begin());
        }
        sync_playback_metadata(state);
        if (had_track) {
            sync_coverflow_to_playback(state);
        }
        update_fluid_target(state);
    }

    void advance_track(State& state, int step) {
        if (step > 0 && !queued_tracks_.empty()) {
            play_queue_row(state, 0);
            return;
        }
        if (queue_items_.empty()) build_queue_from(playing_playlist_idx_, playing_album_global_);
        if (queue_items_.empty()) return;
        if (state.playback.shuffle && queue_items_.size() > 1) {
            queue_pos_ = (queue_pos_ + 3) % queue_items_.size();
        } else {
            queue_pos_ = static_cast<size_t>(mod_int(int(queue_pos_) + step, int(queue_items_.size())));
        }
        auto [ai, ti] = queue_items_[queue_pos_];
        start_track(state, ai, ti, true, 0.0, true);
    }

    void enqueue_tracks(const DemoPlaylistAlbum& selection, State& state, bool next = false) {
        if (selection.tracks.empty()) return;
        std::vector<DemoQueueEntry> items;
        items.reserve(selection.tracks.size());
        for (const auto row : selection.tracks) items.push_back({selection.catalog_index, row, ++queue_entry_sequence_});
        queued_tracks_.insert(next ? queued_tracks_.begin() : queued_tracks_.end(), items.begin(), items.end());
        sync_queue(state);
        state.show_notice(next
            ? ui_text(state, L"已设为下一首播放", L"Queued to play next")
            : ui_text(state, L"已加入队尾", L"Added to queue"));
    }

    UINT run_media_menu(Command context, const DemoPlaylistAlbum& selection, bool liked, State& state, HWND parent, POINT anchor) {
        if (!parent || !IsWindow(parent)) return 0;
        HMENU menu = CreatePopupMenu();
        if (!menu) return 0;
        const media_menu::Options options{.context = context,
            .multiple = context == Command::track_context && selection.tracks.size() > 1,
            .liked = liked, .can_remove = owns_catalog(state), .search_result = state.search_open,
            .english = is_english_ui(state)};
        HMENU destinations = media_menu::create_destinations(options);
        std::vector<std::string> targets;
        for (const auto& playlist : playlists_) {
            if (context != Command::fav_track_context && playlist.id == state.active_playlist_id) continue;
            if (destinations && AppendMenuW(destinations, MF_STRING, media_menu::first_playlist + targets.size(),
                                            menu_label(playlist.name).c_str()))
                targets.push_back(playlist.id);
        }
        media_menu::append_actions(menu, options, destinations);
        media_menu::append_removal(menu, options);
        HWND fg = GetAncestor(parent, GA_ROOT);
        SetForegroundWindow(fg ? fg : parent);
        const UINT choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                             anchor.x, anchor.y, parent, nullptr);
        DestroyMenu(menu);
        if (!IsWindow(parent)) return 0;
        PostMessageW(parent, WM_NULL, 0, 0);
        if (choice == media_menu::new_playlist) {
            const auto name = media_menu::playlist_name(demo_catalog()[selection.catalog_index].title, [&](const auto& candidate) {
                return std::any_of(playlists_.begin(), playlists_.end(), [&](const auto& p) { return _wcsicmp(p.name.c_str(), candidate.c_str()) == 0; });
            }, options.english);
            playlists_.emplace_back("custom-" + std::to_string(++custom_playlist_id_), name, std::vector<size_t>{});
            playlists_.back().albums.push_back(selection);
            sync_playlists(state);
            state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + name);
            return 0;
        }
        if (choice < media_menu::first_playlist) return choice;
        const auto picked = choice - media_menu::first_playlist;
        if (picked >= targets.size()) return 0;
        const auto dest = std::find_if(playlists_.begin(), playlists_.end(), [&](const auto& p) { return p.id == targets[picked]; });
        if (dest == playlists_.end()) return 0;
        push_playlist_undo(state, static_cast<size_t>(dest - playlists_.begin()));
        const auto album = std::find_if(dest->albums.begin(), dest->albums.end(),
            [&](const auto& entry) { return entry.catalog_index == selection.catalog_index; });
        if (album == dest->albums.end()) dest->albums.push_back(selection);
        else album->tracks.insert(album->tracks.end(), selection.tracks.begin(), selection.tracks.end());
        if (dest->id == state.active_playlist_id) rebuild_albums(state);
        sync_playlists(state);
        state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + dest->name);
        return 0;
    }

    void run_preview_native_menu(HWND parent, POINT anchor, State& state) {
        if (!parent || !IsWindow(parent)) return;
        HMENU root = CreatePopupMenu();
        if (!root) return;
        if (HMENU file_m = CreatePopupMenu()) {
            AppendMenuW(file_m, MF_STRING, 101, L"新建播放列表\tCtrl+N");
            AppendMenuW(file_m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(file_m, MF_STRING, 102, L"退出\tAlt+F4");
            append_submenu(root, file_m, L"文件");
        }
        if (HMENU edit_m = CreatePopupMenu()) {
            if (HMENU sort_m = CreatePopupMenu()) {
                const auto sort_checked = [&](SortMode m, bool desc) -> UINT {
                    return (state.active_sort_mode == static_cast<int>(m) && state.active_sort_desc == desc) ? MF_CHECKED : 0;
                };
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::title, false), 201, L"专辑名称\t正序");
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::title, true), 202, L"专辑名称\t倒序");
                AppendMenuW(sort_m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::artist, false), 203, L"艺术家\t正序");
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::artist, true), 204, L"艺术家\t倒序");
                AppendMenuW(sort_m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::year, false), 205, L"发行年份\t正序");
                AppendMenuW(sort_m, MF_STRING | sort_checked(SortMode::year, true), 206, L"发行年份\t倒序");
                AppendMenuW(sort_m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(sort_m, MF_STRING | (state.active_sort_mode == static_cast<int>(SortMode::shuffle) ? MF_CHECKED : 0), 207, L"随机排序");
                append_submenu(edit_m, sort_m, L"排序");
            }
            append_submenu(root, edit_m, L"编辑");
        }
        if (HMENU view_m = CreatePopupMenu()) {
            AppendMenuW(view_m, MF_STRING | (state.sidebar_collapsed ? 0 : MF_CHECKED), 301, L"播放列表栏");
            AppendMenuW(view_m, MF_STRING | (state.album_mode == AlbumMode::grid ? MF_CHECKED : 0), 302, L"封面墙");
            append_submenu(root, view_m, L"视图");
        }
        if (HMENU play_m = CreatePopupMenu()) {
            AppendMenuW(play_m, MF_STRING, 401, L"播放 / 暂停\tSpace");
            AppendMenuW(play_m, MF_STRING, 402, L"停止");
            AppendMenuW(play_m, MF_STRING, 403, L"上一曲");
            AppendMenuW(play_m, MF_STRING, 404, L"下一曲");
            AppendMenuW(play_m, MF_STRING, 405, L"随机");
            AppendMenuW(play_m, MF_SEPARATOR, 0, nullptr);
            if (HMENU order_m = CreatePopupMenu()) {
                const wchar_t* orders[7] = {L"默认", L"重复 (播放列表)", L"重复 (单曲)", L"随机", L"乱序 (音轨)", L"乱序 (专辑)", L"乱序 (目录)"};
                for (unsigned i = 0; i < 7; ++i) {
                    AppendMenuW(order_m, MF_STRING | (state.playback.order_index == i ? MF_CHECKED : 0), 420 + i, orders[i]);
                }
                append_submenu(play_m, order_m, L"顺序");
            }
            AppendMenuW(play_m, MF_STRING | (state.playback.stop_after_current ? MF_CHECKED : 0), 410, L"播完当前停止");
            append_submenu(root, play_m, L"播放");
        }
        if (HMENU lib_m = CreatePopupMenu()) {
            AppendMenuW(lib_m, MF_STRING, 501, L"专辑列表");
            append_submenu(root, lib_m, L"媒体库");
        }
        if (HMENU help_m = CreatePopupMenu()) {
            AppendMenuW(help_m, MF_STRING, 601, L"关于 foobar2000-shix");
            append_submenu(root, help_m, L"帮助");
        }

        HWND fg = GetAncestor(parent, GA_ROOT);
        SetForegroundWindow(fg ? fg : parent);
        UINT cmd = TrackPopupMenuEx(root, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, anchor.x, anchor.y, parent, nullptr);
        DestroyMenu(root);
        if (!IsWindow(parent)) return;
        PostMessageW(parent, WM_NULL, 0, 0);

        if (cmd == 101) {
            state.sidebar_collapsed = false;
            state.creating_playlist = true;
            state.create_playlist_text.clear();
        } else if (cmd == 102) {
            PostMessageW(parent, WM_CLOSE, 0, 0);
        } else if (cmd == 201 || cmd == 202) {
            execute(Command::sort_playlist, static_cast<size_t>(SortMode::title), cmd == 202 ? -1.f : 1.f, state, parent, anchor);
        } else if (cmd == 203 || cmd == 204) {
            execute(Command::sort_playlist, static_cast<size_t>(SortMode::artist), cmd == 204 ? -1.f : 1.f, state, parent, anchor);
        } else if (cmd == 205 || cmd == 206) {
            execute(Command::sort_playlist, static_cast<size_t>(SortMode::year), cmd == 206 ? -1.f : 1.f, state, parent, anchor);
        } else if (cmd == 207) {
            execute(Command::sort_playlist, static_cast<size_t>(SortMode::shuffle), 1.f, state, parent, anchor);
        } else if (cmd == 301) {
            state.sidebar_collapsed = !state.sidebar_collapsed;
        } else if (cmd == 302) {
            state.depth = Depth::albums;
            state.album_mode = state.album_mode == AlbumMode::coverflow ? AlbumMode::grid : AlbumMode::coverflow;
        } else if (cmd == 401) {
            execute(Command::play_pause, 0, 0.f, state, parent, anchor);
        } else if (cmd == 402) {
            execute(Command::stop_playback, 0, 0.f, state, parent, anchor);
        } else if (cmd == 403) {
            execute(Command::prev_track, 0, 0.f, state, parent, anchor);
        } else if (cmd == 404) {
            execute(Command::next_track, 0, 0.f, state, parent, anchor);
        } else if (cmd == 405) {
            execute(Command::random_track, 0, 0.f, state, parent, anchor);
        } else if (cmd == 410) {
            execute(Command::toggle_stop_after, 0, 0.f, state, parent, anchor);
        } else if (cmd >= 420 && cmd < 427) {
            execute(Command::set_playback_order, cmd - 420, 0.f, state, parent, anchor);
        } else if (cmd == 501) {
            state.depth = Depth::albums;
        }
    }

    bool owns_catalog(const State& state) const {
        return state.playlist_index < playlists_.size() && state.catalog_playlist_id == state.active_playlist_id &&
            state.active_playlist_id == playlists_[state.playlist_index].id;
    }
    using PlaylistHistory = std::vector<std::vector<DemoPlaylistAlbum>>;

    void push_playlist_undo(const State& state, size_t index) {
        const std::string& pid = playlists_[index].id;
        auto& stack = undo_stacks_[pid];
        if (stack.size() >= 16) stack.erase(stack.begin());
        stack.push_back(playlists_[index].albums);
        if (pid == state.active_playlist_id) ++edit_revision_;
        redo_stacks_[pid].clear();
    }

    HWND window_ = nullptr;
    std::map<std::wstring, Pixels> covers_;
    std::vector<DemoPlaylist> playlists_;
    std::map<std::string, PlaylistHistory> undo_stacks_;
    std::map<std::string, PlaylistHistory> redo_stacks_;
    std::vector<std::pair<size_t, size_t>> queue_items_;
    std::vector<DemoQueueEntry> queued_tracks_;
    size_t queue_entry_sequence_ = 0;
    size_t queue_pos_ = 0;
    size_t playing_playlist_idx_ = 0;
    size_t playing_album_global_ = 0;
    size_t playing_track_idx_ = 0;
    uint64_t edit_revision_ = 0;
    uint64_t custom_playlist_id_ = 0;
    uint64_t shuffle_nonce_ = 0;
};

} // namespace

std::unique_ptr<Host> make_preview_host() {
    return std::make_unique<PreviewHost>();
}

} // namespace amber
