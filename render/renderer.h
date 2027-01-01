#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite_1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "../core/model.h"

#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace amber {

using Microsoft::WRL::ComPtr;
using ArtworkLookup = std::function<const Pixels*(const std::wstring&)>;
constexpr float kCoverFlowTextureSize = 640.f;
constexpr float kCoverFlowCardMargin = 6.f;

enum class Icon : uint8_t {
    menu,
    more,
    library,
    sidebar,
    sidebar_expand,
    sidebar_right,
    sidebar_right_expand,
    coverflow,
    grid,
    queue,
    play,
    pause,
    prev,
    next,
    shuffle,
    repeat,
    repeat_one,
    order_seq,
    heart,
    vol,
    mute,
    expand,
    fullscreen,
    exit_fullscreen,
    signal,
    close,
    chev_l,
    chev_r,
    chev_u,
    lyrics,
    plus,
    check,
    search,
    locate,
    sun,
    moon,
    density_compact,
    density_comfortable,
    settings,
    sort,
    trash,
    list,
    folder,
};

struct GlassStyle {
    Color tint = rgba(22, 22, 27, 0.34f);
    float radius = 18.f;
    float blur = 3.5f;
    float refract_scale = 0.f;
    bool pill = false;
    bool heavy_pop = false;
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    void draw(HWND window, float dpi, const State& state, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void resize(unsigned width, unsigned height);
    void reset_swapchain();
    void discard_device();
    void invalidate_artwork(const std::wstring& key);
    double last_frame_ms() const { return last_frame_ms_; }
    uint64_t frame_count() const { return frame_count_; }
    uint64_t coverflow_builds() const { return coverflow_builds_; }
    uint64_t text_layout_builds() const { return text_layout_builds_; }
    uint64_t vinyl_resource_builds() const { return vinyl_resource_builds_; }
    uint64_t shadow_builds() const { return shadow_builds_; }
    double device_init_ms() const { return device_init_ms_; }
    double device_worker_ms() const { return device_worker_ms_; }
    double device_ui_ms() const { return device_ui_ms_; }
    bool initializing() const { return !ctx_; }
    bool is_animating() const { return visual_animation_ || initializing() || (focus_motion_.started >= 0.0 && focus_transition_progress() < 0.999f); }
    bool browsing_transition_active() const { return dashboard_page_motion_.started >= 0.0 && dashboard_page_progress() < 1.f; }
    bool browsing_content_hidden() const { return dashboard_page_progress() < .78f; }
    Color caption_tint() const;
    bool caption_tint_light() const { return color_transition_.valid ? color_transition_.light : pal_.light; }
    float lyric_center() const { return lyric_center_; }
    std::pair<float, float> dashboard_lyric_scroll_bounds(const State& state, Rect viewport, float step);

    void snapshot(
        const std::filesystem::path& path,
        unsigned width,
        unsigned height,
        const State& state,
        const ArtworkLookup& artwork = {},
        float dpi = 96.f,
        std::vector<Hit>* controls = nullptr,
        bool animate = false);

    static Pixels decode_image(std::span<const uint8_t> data, unsigned max_dim = 720, IWICImagingFactory* wic = nullptr);
    static std::vector<uint8_t> encode_jpeg(const Pixels& pixels, unsigned max_dim = 280, IWICImagingFactory* wic = nullptr);
    static void balance_lyric_layout(
        IDWriteTextLayout* layout,
        std::wstring_view text,
        float max_w,
        float size,
        DWRITE_TEXT_ALIGNMENT align);

private:
    struct CachedBitmap {
        ComPtr<ID2D1Bitmap1> bitmap;
        uint64_t revision = 0;
        unsigned cap_px = 0;
        std::list<std::wstring>::iterator lru_it;
    };

    struct CoverFlowCardCache {
        ComPtr<ID2D1Bitmap1> card_with_reflect;
        uint64_t revision = 0;
        unsigned card_px = 0;
        float card_w = 0.f;
        float card_h = 0.f;
        Rect face{};
        bool reflection = true;
        bool light = false;
        bool has_art = false;
        std::list<std::wstring>::iterator lru_it;
    };

    struct LyricBlurCache {
        ComPtr<ID2D1Bitmap1> sharp;
        ComPtr<ID2D1Bitmap1> near_blur;
        ComPtr<ID2D1Bitmap1> far_blur;
        float width = 0.f;
        float height = 0.f;
        float orig_h = 0.f;
        float font_size = 30.f;
        bool show_trans = true;
        float dpi = 96.f;
        std::wstring orig;
        std::wstring trans;
    };

    bool ensure_device(bool wait = true);
    struct DeviceBundle {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        HRESULT result = E_FAIL;
        double elapsed_ms = 0.0;
    };
    std::future<DeviceBundle> device_task_;
    void prepare_device();
    void ensure_fluid_bitmap();
    void ensure_scene_targets(unsigned width, unsigned height, float dpi);
    void bind_swapchain(HWND window, unsigned width, unsigned height, float dpi);
    void paint_frame(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_dashboard_focus_ring(const State& state, const std::vector<Hit>& hits);
    void draw_hero_aura(const std::wstring& key, const Pixels* px, Rect cover, float intensity,
        float radius_scale = .96f, float y_offset_frac = .04f);
    void draw_sleeve_finish(Rect cover, float radius);
    void draw_wall_sleeve_shadow(Rect cover, float radius, float hover = 0.f);
    void draw_glass_capsule(Rect r, float radius, float hover = 0.f, bool pressed = false, bool active = false, float alpha_scale = 1.f);
    void draw_play_pill(Rect rect, Command cmd, size_t index, bool is_playing, const State& state, std::vector<Hit>& hits, int z);

    // Primitives & optical materials (primitives.cpp)
    void fill_rect(Rect r, Color color, float radius = 0.f);
    void stroke_rect(Rect r, Color color, float radius = 0.f, float width = 1.f);
    void fill_circle(float cx, float cy, float radius, Color color);
    void stroke_circle(float cx, float cy, float radius, Color color, float width = 1.f);
    void draw_line(float x1, float y1, float x2, float y2, Color color, float width = 1.f);
    void draw_text(
        std::wstring_view value,
        Rect r,
        float size,
        Color color,
        unsigned weight = 400,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        bool mono = false,
        bool ellipsis = true,
        bool wrap = false);
    ComPtr<IDWriteTextLayout> make_text_layout(
        std::wstring_view value,
        float max_w,
        float max_h,
        float size,
        unsigned weight,
        DWRITE_TEXT_ALIGNMENT align,
        bool mono,
        bool wrap,
        bool ellipsis,
        bool lyric = false);
    float measure_text_width(std::wstring_view value, float size, unsigned weight = 400, bool mono = false);

    void draw_fluid_background(const State& state, const Layout& layout);
    void ensure_grain_bitmap();
    ComPtr<ID2D1Bitmap1> get_lens_map(unsigned w, unsigned h, float radius, float bezel);
    bool draw_frosted_backdrop(Rect r, float radius, float blur_sd, float sat = 1.20f, float lift = 0.015f);
    void draw_liquid_glass(Rect r, const GlassStyle& style, const State& state, bool allow_refract = true);
    void ensure_glass_brushes();
    void ensure_vinyl_resources(float radius, float pivot_x, float pivot_y);
    void draw_soft_shadow(Rect r, float radius, float blur_radius, float dy, float opacity);
    void draw_icon(Icon icon, Rect box, Color color, float stroke_w = 1.65f, Color fill = {0, 0, 0, 0});
    void draw_eq_bars(Rect box, float phase, bool active, Color color);
    void draw_detail_track_background(Rect row, float radius, bool current, bool selected, float hover);
    void draw_scrollbar(
        Rect track,
        float scroll,
        float max_scroll,
        float viewport_h,
        Command hit_cmd,
        ScrollTarget target,
        const State& state,
        std::vector<Hit>& hits,
        int z);

    // Dual-level artwork LRU cache (renderer.cpp)
    ID2D1Bitmap1* get_artwork_bitmap(const std::wstring& key, bool thumbnail, const ArtworkLookup& artwork);
    ID2D1Bitmap1* get_reflection_bitmap(const std::wstring& key, const ArtworkLookup& artwork);
    ID2D1Bitmap1* get_coverflow_card(
        const std::wstring& key,
        const ArtworkLookup& artwork,
        float* out_w = nullptr,
        float* out_h = nullptr,
        bool reflection = true,
        Rect* out_face = nullptr);
    void ensure_coverflow_shade_bitmaps();
    void get_fitted_cover_box(
        const std::wstring& key,
        const ArtworkLookup& artwork,
        float max_w,
        float max_h,
        float& out_w,
        float& out_h);
    Rect fit_cover_rect(
        const std::wstring& key,
        const ArtworkLookup& artwork,
        Rect slot,
        bool anchor_bottom = false,
        bool anchor_left = false);
    ID2D1BitmapBrush1* get_bitmap_brush(ID2D1Bitmap1* bmp, bool linear = true);
    void release_bitmap_brush(ID2D1Bitmap1* bmp);
    void draw_rounded_bitmap(ID2D1Bitmap1* bmp, Rect r, float radius, float opacity = 1.f, bool crop_fill = true);
    void draw_circular_bitmap(ID2D1Bitmap1* bmp, Rect r, float angle_deg, float opacity = 1.f);
    void draw_cover_placeholder(Rect r, float radius, bool circular = false, std::wstring_view seed_key = {});

    // Panels & Dock (panels.cpp)
    void draw_sidebar(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_topbar(const State& state, const Layout& layout, std::vector<Hit>& hits);
    void draw_density_button(const State& state, Rect box, std::vector<Hit>& hits, bool topbar);
    void draw_dock(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_amber_dashboard(const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_dashboard_locate_button(Rect rect, Command command, const State& state, std::vector<Hit>& hits, bool enabled = true, bool away_from_playing = false);
    void draw_dashboard_dock(const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_amber_dashboard_overlays(const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_dashboard_instruments(const State& state, const AmberLayout& layout, const ArtworkLookup& artwork);
    void draw_dashboard_waveform(const State& state, Rect plot, float progress);
    void draw_dashboard_surface(const State& state, const AmberLayout& layout, const ArtworkLookup& artwork);
    void apply_smooth_palette(const State& state, const ArtworkLookup& artwork = {});
    void sync_lyric_font(const std::wstring& requested);
    void prepare_dashboard_transition(const State& state, const AmberLayout& layout);
    float dashboard_page_progress() const;
    float focus_transition_progress() const;
    void draw_vinyl_peek_disc(Rect cover, float peek, float disc_r, float alpha, bool spinning, const State& state);
    void draw_dashboard_covers(const State& state, const ArtworkLookup& artwork);

    // Main scenes (scene.cpp)
    void draw_coverflow(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_album_wall(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_album_detail(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_favorites_view(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_vinyl_turntable(const Album& album, const State& state, const Layout& layout, const ArtworkLookup& artwork, bool show_plinth = true, bool flush_mount = false);

    // Overlays & Lyrics (overlays.cpp)
    void draw_queue_popover(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    void draw_volume_popover(const State& state, const Layout& layout, std::vector<Hit>& hits);
    void draw_status_toast(const State& state, const Layout& layout);
    void draw_tooltip(const State& state, const Layout& layout);
    void draw_immersive_lyrics(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork);
    LyricBlurCache& get_lyric_cache(size_t index, const LyricLine& line, float max_w, float font_size, bool show_trans);
    void ensure_lyric_bitmaps(size_t index, const LyricLine& line, float max_w, float font_size, bool show_trans, int blur_tier = 0);

    static void add_hit(std::vector<Hit>& hits, Rect r, Command cmd, size_t index = 0, int z = 0);
    static void clip_hits(std::vector<Hit>& hits, size_t first, Rect bounds);

    ComPtr<ID2D1Factory1> factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID3D11DeviceContext> d3d_ctx_;
    ComPtr<ID2D1Device> d2d_device_;
    ComPtr<ID2D1DeviceContext> ctx_;
    ComPtr<ID2D1DeviceContext> scratch_;
    ComPtr<IDXGISwapChain1> swapchain_;
    ComPtr<ID2D1Bitmap1> window_target_;
    ComPtr<ID2D1Bitmap1> scene_bitmap_;
    ComPtr<ID2D1Bitmap1> fluid_bitmap_;
    ComPtr<ID2D1Bitmap1> grain_bitmap_;
    ComPtr<ID2D1BitmapBrush1> grain_brush_;
    ComPtr<ID2D1Bitmap1> foobar_icon_bitmap_;
    bool foobar_icon_attempted_ = false;
    ID2D1Bitmap1* get_foobar_icon_bitmap();
    ComPtr<ID2D1SolidColorBrush> solid_;
    ComPtr<ID2D1SolidColorBrush> scratch_solid_;
    ComPtr<ID2D1StrokeStyle> round_stroke_;

    ComPtr<ID2D1Effect> blur_fx_;
    ComPtr<ID2D1Effect> scratch_blur_fx_;
    ComPtr<ID2D1Effect> disp_fx_;
    ComPtr<ID2D1Effect> persp_fx_;
    ComPtr<ID2D1Effect> crop_fx_;
    ComPtr<ID2D1Effect> scale_fx_;
    ComPtr<ID2D1Effect> color_fx_;
    ComPtr<ID2D1Effect> vibrancy_fx_;

    HWND target_window_ = nullptr;
    unsigned target_w_ = 0;
    unsigned target_h_ = 0;
    float current_dpi_ = 96.f;
    double last_frame_ms_ = 0.0;
    uint64_t frame_count_ = 0;
    uint64_t coverflow_builds_ = 0;
    uint64_t text_layout_builds_ = 0;
    uint64_t vinyl_resource_builds_ = 0;
    uint64_t shadow_builds_ = 0;
    double device_init_ms_ = 0.0;
    double device_worker_ms_ = 0.0;
    double device_ui_ms_ = 0.0;
    bool visual_animation_ = false;
    double visual_time_ = 0.0;
    bool reduced_motion_ = false;
    void begin_visual_frame(const State& state);
    std::wstring hover_track_title_;
    float hover_progress(Command command, size_t index, bool active);
    struct HoverMotion {
        Command command = Command::none;
        size_t index = 0;
        float value = 0.f;
        double time = 0.0;
    };
    std::vector<HoverMotion> hover_motion_;
    ID2D1LinearGradientBrush* get_accent_grad_brush(bool bright_first);
    ID2D1LinearGradientBrush* get_play_grad_brush();
    ID2D1LinearGradientBrush* get_list_mask_brush();
    ComPtr<ID2D1LinearGradientBrush> accent_grad_brush_[2];
    Color accent_grad_a_[2]{};
    Color accent_grad_b_[2]{};
    ComPtr<ID2D1LinearGradientBrush> play_grad_brush_;
    Color play_grad_top_{};
    Color play_grad_bot_{};
    ComPtr<ID2D1LinearGradientBrush> list_mask_brush_;
    float lyric_center_ = 0.f;
    double lyric_frame_time_ = -1.0;
    double lyric_play_time_ = 0.0;
    bool lyric_mask_dashboard_ = false;
    ComPtr<ID2D1LinearGradientBrush> lyric_mask_brush_;
    struct DashboardLyricMotion {
        float base = 0.f;
        float manual = 0.f;
        float manual_vel = 0.f;
        float height = 0.f;
        float step = 0.f;
        double time = -1.0;
        double playback = 0.0;
        uint64_t revision = 0;
        std::string track;
    } dashboard_lyric_motion_;
    struct DashboardLyricLayout {
        struct Row { float top, height, original, romaji, translation; };
        std::vector<Row> rows;
        const LyricLine* data = nullptr;
        uint64_t revision = 0;
        float width = 0.f, font = 0.f, step = 0.f, total = 0.f;
        int active = -1;
        bool immersive = false, translated = false, romaji = false;
    } dashboard_lyric_layout_;
    struct ActiveLyricSweep {
        ComPtr<IDWriteTextLayout> layout;
        ComPtr<ID2D1SolidColorBrush> swept_brush;
        ComPtr<ID2D1SolidColorBrush> partial_brush;
        ComPtr<ID2D1SolidColorBrush> remain_brush;
        std::wstring text;
        float w = 0.f;
        float h = 0.f;
        float size = 0.f;
        unsigned weight = 0;
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER;
    } active_lyric_sweep_;
    std::shared_ptr<const TrackWaveform> dashboard_waveform_;
    ComPtr<ID2D1PathGeometry> dashboard_waveform_geometry_;
    ComPtr<ID2D1PathGeometry> dashboard_waveform_rms_geometry_;
    float dashboard_waveform_width_ = 0.f;
    float dashboard_waveform_dpi_ = 0.f;
    struct DashboardCover {
        std::wstring key;
        Rect rect, clip;
        float opacity = 1.f;
        float rotation_y = 0.f;
        float distance = 0.f;
        std::wstring title, artist, year, spec;
        Rect title_rect, artist_rect, caption_clip;
        float title_size = 15.f, artist_size = 12.5f;
        DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
        float reflection = 0.f;
        float baseline_y = 0.f;
        float playing_badge = 0.f;
        float hover = 0.f;
        bool is_playing = false;
        bool is_coverflow = false;
        bool is_wall = false;
    };
    struct ViewTabMotion {
        float pos = 1.f;
        double time = -1.0;
        bool valid = false;
    } view_tab_motion_;
    struct DashboardPageMotion {
        int mode = -1;
        int from_mode = -1;
        Rect bounds;
        D2D1_RECT_U capture_rect{};
        float dpi = 0.f;
        bool light = false;
        bool interrupted = false;
        double started = -1.0;
        ComPtr<ID2D1Bitmap1> page;
        ComPtr<ID2D1Bitmap1> outgoing;
        std::vector<DashboardCover> covers;
    } dashboard_page_motion_;
    struct FocusTransition {
        bool initialized = false;
        bool last_focus = false;
        double started = -1.0;
        float dpi = 96.f;
        unsigned width = 0;
        unsigned height = 0;
        ComPtr<ID2D1Bitmap1> outgoing;
    } focus_motion_;
    float search_pop_p_ = 0.f;
    float queue_pop_p_ = 0.f;
    float vol_pop_p_ = 0.f;
    float sig_pop_p_ = 0.f;
    float lightbox_pop_p_ = 0.f;
    double overlay_anim_time_ = -1.0;
    struct HeroAuraEntry {
        std::wstring key;
        uint64_t rev = 0;
        bool light = false;
        uint64_t used = 0;
        ComPtr<ID2D1RadialGradientBrush> aura0, aura1;
    };
    struct DashboardSurface {
        Color accent;
        std::array<Color, 4> lobes{};
        bool light = false;
        bool static_valid = false;
        bool static_light = false;
        bool sleeve_light = false;
        std::wstring fluid_key;
        ComPtr<ID2D1RadialGradientBrush> ambient;
        ComPtr<ID2D1RadialGradientBrush> stage_aurora;
        ComPtr<ID2D1RadialGradientBrush> lyrics_aura;
        ComPtr<ID2D1LinearGradientBrush> dock_floor, dock_gloss, dock_sheen, dock_caustic, dock_rim, top_seam, hero_wash;
        ComPtr<ID2D1LinearGradientBrush> list_fade;
        ComPtr<ID2D1LinearGradientBrush> sleeve_gloss;
        ComPtr<ID2D1LinearGradientBrush> sleeve_rim;
        ComPtr<ID2D1LinearGradientBrush> sleeve_spine_wrap;
        ComPtr<ID2D1LinearGradientBrush> sleeve_spine_shadow;
        ComPtr<ID2D1LinearGradientBrush> sleeve_spine_hi;
        ComPtr<ID2D1LinearGradientBrush> sleeve_top_bevel;
        ComPtr<ID2D1LinearGradientBrush> sleeve_side_bevel;
        ComPtr<ID2D1LinearGradientBrush> glass_pill_fill;
        ComPtr<ID2D1LinearGradientBrush> left_veil;
        ComPtr<ID2D1LinearGradientBrush> right_glass_fill;
        ComPtr<ID2D1LinearGradientBrush> right_glass_rim;
        ComPtr<ID2D1PathGeometry> right_shadow_clip;
        Rect right_shadow_rect{};
        float right_shadow_w = 0.f;
        float right_shadow_h = 0.f;
        ComPtr<ID2D1LinearGradientBrush> sheet_fill;
        ComPtr<ID2D1LinearGradientBrush> sheet_rim;
        ComPtr<ID2D1LinearGradientBrush> liquid_rim;
        ComPtr<ID2D1LinearGradientBrush> liquid_gloss;
        ComPtr<ID2D1LinearGradientBrush> plinth_fill;
        ComPtr<ID2D1LinearGradientBrush> plinth_rim;
        ComPtr<ID2D1LinearGradientBrush> cf_stage_veil;
        ComPtr<ID2D1LinearGradientBrush> cf_edge_fade;
        ComPtr<ID2D1LinearGradientBrush> cf_cover_fade;
        ComPtr<ID2D1RadialGradientBrush> cf_spotlight;
        ComPtr<ID2D1RadialGradientBrush> cf_caption_scrim;
        ComPtr<ID2D1LinearGradientBrush> active_sweep;
        ComPtr<ID2D1LinearGradientBrush> hair_fade;
        ComPtr<ID2D1RadialGradientBrush> dock_play_glow;
        ComPtr<ID2D1RadialGradientBrush> lyric_active_glow;
        ComPtr<ID2D1RadialGradientBrush> fav_aura;
        ComPtr<ID2D1LinearGradientBrush> fav_cover;
        ComPtr<ID2D1LinearGradientBrush> wall_fade;
        uint32_t wall_fade_key = 0;
        ComPtr<ID2D1LinearGradientBrush> playlist_fade;
        uint32_t playlist_fade_key = 0;
        std::array<HeroAuraEntry, 32> hero_auras;
        uint64_t hero_aura_clock = 0;
        std::wstring hero_blur_key;
        uint64_t hero_blur_rev = 0;
        ComPtr<ID2D1Bitmap1> hero_blur_bmp;
        std::wstring cf_backdrop_key;
        uint64_t cf_backdrop_rev = 0;
        bool cf_backdrop_light = false;
        ComPtr<ID2D1Bitmap1> cf_backdrop_bmp;
        ComPtr<ID2D1Bitmap1> prev_cf_backdrop_bmp;
        double cf_backdrop_fade_start = -1.0;
        Color cf_backdrop_top{};
        bool cf_backdrop_top_valid = false;
        Color silk_top_canopy{};
        bool silk_top_valid = false;
        Color top_seam_color{};
        ComPtr<ID2D1Bitmap1> cf_pattern_bmp;
        unsigned cf_pattern_w = 0;
        unsigned cf_pattern_h = 0;
        bool cf_pattern_light = false;
        Color cf_pattern_accent{};
        float cf_pattern_cx = 0.f;
        float cf_pattern_cy = 0.f;
        float cf_pattern_r = 0.f;
        float cf_pattern_dpi = 96.f;
        ComPtr<ID2D1Bitmap1> detail_pattern_bmp;
        unsigned detail_pattern_w = 0;
        unsigned detail_pattern_h = 0;
        bool detail_pattern_light = false;
        Color detail_pattern_accent{};
        float detail_pattern_cx = 0.f;
        float detail_pattern_cy = 0.f;
        float detail_pattern_dpi = 96.f;
        ComPtr<ID2D1Bitmap1> wall_pattern_bmp;
        unsigned wall_pattern_w = 0;
        unsigned wall_pattern_h = 0;
        bool wall_pattern_light = false;
        Color wall_pattern_accent{};
        float wall_pattern_dpi = 96.f;
        ComPtr<ID2D1Bitmap1> focus_pattern_bmp;
        unsigned focus_pattern_w = 0;
        unsigned focus_pattern_h = 0;
        bool focus_pattern_light = false;
        Color focus_pattern_accent{};
        float focus_pattern_cx = 0.f;
        float focus_pattern_cy = 0.f;
        float focus_pattern_dpi = 96.f;
        ComPtr<ID2D1LinearGradientBrush> focus_lyric_mask;
        ComPtr<ID2D1LinearGradientBrush> np_marquee_mask;
        uint32_t np_marquee_mask_key = 0;
        ComPtr<ID2D1Bitmap1> lyrics_pattern_bmp;
        unsigned lyrics_pattern_w = 0;
        unsigned lyrics_pattern_h = 0;
        bool lyrics_pattern_light = false;
        Color lyrics_pattern_accent{};
        float lyrics_pattern_dpi = 96.f;
        ComPtr<ID2D1LinearGradientBrush> hero_blur_mask;
        struct PanelGeoEntry {
            Rect rect{};
            float rtl = 0.f, rtr = 0.f, rbr = 0.f, rbl = 0.f;
            ComPtr<ID2D1PathGeometry> geo;
        };
        std::vector<PanelGeoEntry> panel_geos;
        struct VinylPeekCache {
            float disc_r = 0.f;
            int grooves = 0;
            bool light = false;
            Color accent{};
            Color accent_bright{};
            ComPtr<ID2D1RadialGradientBrush> lacquer;
            ComPtr<ID2D1RadialGradientBrush> inner_label;
            ComPtr<ID2D1LinearGradientBrush> sleeve_shadow;
            ComPtr<ID2D1LinearGradientBrush> rim_bevel;
            ComPtr<ID2D1GeometryGroup> groove_bright;
            ComPtr<ID2D1GeometryGroup> groove_mid;
            ComPtr<ID2D1GeometryGroup> groove_dim;
            ComPtr<ID2D1GeometryGroup> groove_gaps;
            ComPtr<ID2D1GeometryGroup> groove_gap_hi;
            std::array<ComPtr<ID2D1PathGeometry>, 4> fan_geos;
            std::array<ComPtr<ID2D1LinearGradientBrush>, 4> fan_brushes;
        } vinyl_peek;
    } dashboard_surface_;
    std::wstring frame_backdrop_key_;
    const Pixels* frame_backdrop_px_ = nullptr;
    std::string dock_marquee_track_;
    double dock_marquee_start_ = 0.0;
    struct FavoriteDurationCache {
        uint64_t revision = UINT64_MAX;
        size_t count = 0;
        double total = 0.0;
    } fav_duration_cache_;
    ComPtr<ID2D1LinearGradientBrush> lyric_sweep_brush_;
    bool lyric_sweep_light_ = false;
    Color lyric_sweep_accent_{};
    Color lyric_sweep_ink_{};
    bool snapshot_mode_ = false;

    std::wstring sans_family_ = L"Segoe UI";
    std::wstring display_family_;
    std::wstring cjk_family_;
    std::wstring mono_family_ = L"Consolas";
    std::wstring lyric_family_;
    std::wstring default_lyric_family_;
    std::wstring custom_lyric_family_;

    struct FluidCacheState {
        bool valid = false;
        bool light = false;
        Color bg{};
        float alpha = 0.f;
        double clock = 0.0;
        std::array<Color, 4> colors{};
    };
    FluidCacheState fluid_cache_{};
    ComPtr<ID2D1RadialGradientBrush> veil_brush_;
    struct GlassBrushes {
        bool light = false;
        Color accent_bright{};
        ComPtr<ID2D1LinearGradientBrush> sheen;
        ComPtr<ID2D1LinearGradientBrush> rim;
        ComPtr<ID2D1RadialGradientBrush> spot;
        ComPtr<ID2D1RadialGradientBrush> rim_spot;
    } glass_brushes_;
    std::array<ComPtr<ID2D1LinearGradientBrush>, 12> placeholder_brushes_;
    ComPtr<ID2D1RadialGradientBrush> cf_floor_brush_;
    ComPtr<ID2D1LinearGradientBrush> cf_horizon_brush_;
    ComPtr<ID2D1Bitmap1> cf_shade_left_;
    ComPtr<ID2D1Bitmap1> cf_shade_right_;
    bool cf_shade_light_ = false;
    float cf_shade_dpi_ = 0.f;
    Color cf_shade_bg_{};
    bool cf_floor_light_ = false;
    Color cf_floor_accent_{};
    struct DashboardMaterials {
        bool light = false;
        Color primary{};
        Color peak_col{};
        ComPtr<ID2D1LinearGradientBrush> spectrum;
        ComPtr<ID2D1LinearGradientBrush> spectrum_wave;
        ComPtr<ID2D1LinearGradientBrush> spectrum_refl;
        ComPtr<ID2D1LinearGradientBrush> spectrum_edges;
        ComPtr<ID2D1LinearGradientBrush> vu_fill;
        ComPtr<ID2D1LinearGradientBrush> vu_track;
        ComPtr<ID2D1RadialGradientBrush> spec_glow;
    } dashboard_materials_;
    std::array<float, 68> spec_peaks_{};
    std::array<float, 68> spec_hold_{};
    double spec_peak_time_ = -1.0;
    struct WaveformGeoCache {
        const TrackWaveform* source = nullptr;
        float w = 0.f;
        float h = 0.f;
        float dpi = 0.f;
        ComPtr<ID2D1PathGeometry> peak_geo;
        ComPtr<ID2D1PathGeometry> rms_geo;
    } waveform_geo_;
    float vu_needle_l_ = 0.f;
    float vu_needle_r_ = 0.f;
    float vu_peak_l_ = 0.f;
    float vu_peak_r_ = 0.f;
    double vu_time_ = -1.0;
    struct PlaybackMaterials {
        bool light = false;
        Color play_top{};
        ComPtr<ID2D1LinearGradientBrush> play;
    } playback_materials_;
    struct VinylResources {
        float radius = 0.f;
        float pivot_x = 0.f;
        float pivot_y = 0.f;
        ComPtr<ID2D1LinearGradientBrush> rim;
        ComPtr<ID2D1LinearGradientBrush> sheen;
        ComPtr<ID2D1LinearGradientBrush> sheen_warm;
        ComPtr<ID2D1RadialGradientBrush> disc_depth;
        ComPtr<ID2D1RadialGradientBrush> pivot;
        ComPtr<ID2D1EllipseGeometry> disc;
        ComPtr<ID2D1PathGeometry> arm;
        ComPtr<ID2D1GeometryGroup> grooves_bright;
        ComPtr<ID2D1GeometryGroup> grooves_dim;
        ComPtr<ID2D1GeometryGroup> track_bands;
        ComPtr<ID2D1GeometryGroup> strobe_dots;
    } vinyl_resources_;
    std::array<ComPtr<ID2D1RadialGradientBrush>, 4> fluid_brushes_;
    float veil_w_ = 0.f;
    float veil_h_ = 0.f;
    Color veil_center_{};
    Color veil_edge_{};

    struct TextLayoutKey {
        std::wstring text;
        uint64_t fmt_key = 0;
        int max_w_q = 0;
        bool ellipsis = false;
    };
    struct TextLayoutKeyView {
        std::wstring_view text;
        uint64_t fmt_key = 0;
        int max_w_q = 0;
        bool ellipsis = false;
    };
    struct TextLayoutKeyLess {
        using is_transparent = void;
        template<typename A, typename B>
        bool operator()(const A& a, const B& b) const noexcept {
            if (a.fmt_key != b.fmt_key) return a.fmt_key < b.fmt_key;
            if (a.max_w_q != b.max_w_q) return a.max_w_q < b.max_w_q;
            if (a.ellipsis != b.ellipsis) return a.ellipsis < b.ellipsis;
            return std::wstring_view(a.text) < std::wstring_view(b.text);
        }
    };
    struct CachedTextLayout {
        ComPtr<IDWriteTextLayout> layout;
        float max_w = 0.f;
        float max_h = 0.f;
        std::list<TextLayoutKey>::iterator lru_it;
    };

    std::map<uint64_t, ComPtr<IDWriteTextFormat>> formats_;
    std::map<uint64_t, ComPtr<IDWriteInlineObject>> ellipsis_signs_;
    ComPtr<IDWriteTypography> tabular_typo_;
    std::map<TextLayoutKey, CachedTextLayout, TextLayoutKeyLess> text_cache_;
    std::list<TextLayoutKey> text_lru_;
    std::map<uint32_t, std::vector<ComPtr<ID2D1PathGeometry>>> icon_geos_;
    struct BitmapBrushKey {
        ID2D1Bitmap1* bmp = nullptr;
        bool linear = true;
        bool operator==(const BitmapBrushKey&) const = default;
    };
    struct BitmapBrushKeyHash {
        size_t operator()(const BitmapBrushKey& k) const noexcept {
            return std::hash<const void*>{}(k.bmp) ^ (k.linear ? 0x9e3779b9u : 0u);
        }
    };
    std::unordered_map<BitmapBrushKey, ComPtr<ID2D1BitmapBrush1>, BitmapBrushKeyHash> bitmap_brushes_;
    std::map<std::string, ComPtr<ID2D1Bitmap1>> lens_maps_;
    // Neutral nine-slice shadows are independent of surface width, theme and DPI.
    using ShadowKey = std::pair<int, int>;
    struct CachedShadow {
        ComPtr<ID2D1Bitmap1> bitmap;
        std::list<ShadowKey>::iterator lru_it;
    };
    std::map<ShadowKey, CachedShadow> shadow_cache_;
    std::list<ShadowKey> shadow_lru_;
    std::map<ShadowKey, ComPtr<ID2D1RadialGradientBrush>> circle_shadow_cache_;
    ComPtr<IDWriteTextLayout> detail_title_layout_;
    std::wstring detail_title_text_;
    float detail_title_size_ = 0.f;
    ComPtr<ID2D1LinearGradientBrush> dock_vignette_brush_;
    bool dock_vignette_light_ = false;
    Color dock_vignette_bg_{};

    // Dual-level LRU caches
    std::map<std::wstring, CachedBitmap> thumb_cache_;
    std::list<std::wstring> thumb_lru_;
    std::map<std::wstring, CachedBitmap> full_cache_;
    std::list<std::wstring> full_lru_;
    struct CachedReflection {
        ComPtr<ID2D1Bitmap1> bitmap;
        uint64_t revision = 0;
        std::list<std::wstring>::iterator lru_it;
    };
    std::map<std::wstring, CachedReflection> reflection_cache_;
    std::list<std::wstring> reflection_lru_;
    std::map<std::wstring, CoverFlowCardCache> cf_cards_;
    std::list<std::wstring> cf_lru_;
    std::vector<LyricBlurCache> lyric_cache_;
    std::list<size_t> lyric_bitmap_lru_;
    std::vector<float> lyric_y_positions_;
    const LyricLine* lyric_lines_ = nullptr;
    uint64_t lyric_revision_ = 0;
    float lyric_layout_width_ = 0.f;
    float lyric_layout_font_ = 0.f;
    float lyric_layout_dpi_ = 0.f;
    float lyric_total_height_ = 0.f;
    bool lyric_layout_trans_ = false;
    bool lyric_layout_synced_ = false;
    std::string lyric_cache_track_id_;
    bool lyric_cache_light_ = false;
    struct ColorTransition {
        bool valid = false;
        bool light = false;
        double last_time = -1.0;
        Color accent{};
        Color accent_bright{};
        Color bg_canvas{};
        Color surface_base{};
        Color ink_primary{};
        Color ink_secondary{};
        Color ink_muted{};
        Color play_bg_top{};
        Color play_bg_bot{};
        Color play_ink{};
        Color dock_tint{};
        Color sidebar_tint{};
        Color pop_tint{};
        bool lobes_valid = false;
        double lobes_time = -1.0;
        std::array<Color, 4> lobes{};
        bool canopy_valid = false;
        Color top_canopy{};
    } color_transition_;
    ThemePalette pal_{};
};

} // namespace amber
