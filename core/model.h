#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace amber {

struct Color {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    float a = 1.f;
};

constexpr Color rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.f) {
    return {r / 255.f, g / 255.f, b / 255.f, a};
}

constexpr Color lerp_color(Color a, Color b, float t) {
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t,
    };
}

struct Rect {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;

    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float cx() const { return x + w * 0.5f; }
    float cy() const { return y + h * 0.5f; }
    bool empty() const { return w <= 0.f || h <= 0.f; }
    bool contains(float px, float py) const {
        return px >= x && px <= right() && py >= y && py <= bottom();
    }
    Rect inset(float dx, float dy) const {
        return {x + dx, y + dy, w - dx * 2.f, h - dy * 2.f};
    }
};

struct Pixels {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<uint8_t> bgra;
    uint64_t revision = 0;
    std::array<Color, 4> mesh_colors = {
        rgba(0x40, 0x44, 0x56),
        rgba(0x20, 0x22, 0x2c),
        rgba(0x52, 0x58, 0x6e),
        rgba(0x12, 0x13, 0x18),
    };
    bool has_mesh = false;
};

enum class Depth : uint8_t { albums = 0, tracks = 1 };
enum class AlbumMode : uint8_t { coverflow = 0, grid = 1, list = 2 };
enum class ArtifactMode : uint8_t { vinyl = 0, sleeve = 1 };
enum class LayoutDensity : uint8_t { comfortable = 0, compact = 1 };
struct DensityMetrics {
    float playlist = 40.f;
    float track = 50.f;
    float favorite = 52.f;
    float queue = 54.f;
    float disc = 30.f;
    float body = 14.f;
    float secondary = 12.f;
};
constexpr DensityMetrics density_metrics(LayoutDensity density) {
    return density == LayoutDensity::compact ? DensityMetrics{34.f, 42.f, 44.f, 46.f, 26.f, 14.f, 12.f} : DensityMetrics{};
}

constexpr float kAmberRailWidth = 720.f;
constexpr float kAmberCompactDockWidth = 600.f;
constexpr float kAmberDiscHeaderHeight = 30.f;

namespace ui_type {
constexpr float xs = 11.f;
constexpr float sm = 12.f;
constexpr float base = 13.f;
constexpr float md = 14.f;
constexpr float lg = 16.f;
constexpr float xl = 22.f;
constexpr float hero = 28.f;
} // namespace ui_type

namespace ui_radius {
constexpr float sm = 8.f;
constexpr float md = 12.f;
constexpr float lg = 16.f;
} // namespace ui_radius
enum class RepeatMode : uint8_t { off = 0, all = 1, one = 2 };
enum class SortMode : uint8_t { title = 0, artist = 1, year = 2, shuffle = 3 };
enum class SortDirection : uint8_t { ascending = 0, descending = 1 };
constexpr SortDirection default_sort_direction(SortMode mode) {
    return mode == SortMode::year ? SortDirection::descending : SortDirection::ascending;
}
enum class ThemeId : uint8_t {
    graphite_silver = 6,
    silver_fog = 7,
};
constexpr size_t kThemeCount = 2;

struct ThemeSwatch {
    ThemeId id = ThemeId::graphite_silver;
    Color primary;
    Color secondary;
    Color ring;
    bool light = false;
};

struct ThemePalette {
    bool light = false;
    Color bg_canvas;
    Color surface_base;
    Color ink_primary;
    Color ink_secondary;
    Color ink_muted;
    Color accent;
    Color accent_bright;
    Color accent_soft;
    Color heart;
    Color ring_hairline;
    Color ring_strong;
    Color row_hover;
    Color row_active;
    Color play_bg_top;
    Color play_bg_bot;
    Color play_ink;
    Color dock_tint;
    Color btn_tint;
    Color btn_tint_hover;
    Color pop_tint;
    Color sidebar_tint;
    Color drawer_tint;
    Color glass_sheen_hi;
    Color glass_sheen_lo;
    Color glass_rim_hi;
    Color glass_rim_mid;
    Color glass_rim_lo;
    Color veil_center;
    Color veil_edge;
    Color lyric_sweep_hi;
    Color lyric_sweep_lo;
    Color hires_bg;
    Color hires_ink;
    Color hires_ring;
    Color chip_bg;
    Color chip_bg_hover;
    Color chip_border;
    Color chip_border_hover;
    Color divider_subtle;
    Color panel_scrim;
    Color active_pill_bg;
    Color active_pill_border;
    Color specular_edge;
    Color focus_ring;
    float lyric_near_alpha = 0.62f;
    float lyric_mid_alpha = 0.44f;
    float lyric_far_alpha = 0.30f;
    float lyric_trans_near_alpha = 0.58f;
    float lyric_trans_far_alpha = 0.38f;
    float viz_hi_alpha = 0.80f;
    float viz_mid_alpha = 0.62f;
    float viz_lo_alpha = 0.24f;
    float shadow_sm_alpha = 0.24f;
    float shadow_md_alpha = 0.34f;
    float shadow_lg_alpha = 0.44f;
    float fluid_alpha = 0.56f;
    float fluid_lyrics_alpha = 0.74f;
};

struct Track {
    std::string id;
    std::wstring title;
    std::wstring artist;
    std::wstring album_artist;
    std::wstring album;
    std::wstring year;
    std::wstring genre;
    std::wstring composer;
    std::wstring codec;
    std::wstring spec;
    std::wstring path;
    uint64_t file_size = 0;
    uint32_t subsong = 0;
    unsigned bits = 0;
    unsigned rate = 0;
    unsigned bitrate = 0;
    unsigned channels = 2;
    unsigned disc = 1;
    unsigned number = 0;
    size_t source_index = 0;
    double duration = 0.0;
    bool favorite = false;
    std::wstring artist_credit;
    const std::wstring& credited_artists() const { return artist_credit.empty() ? artist : artist_credit; }
};

struct Album {
    std::wstring key;
    std::wstring title;
    std::wstring artist;
    std::wstring year;
    std::wstring spec;
    std::vector<Track> tracks;
    double total_duration = 0.0;
    std::array<Color, 4> mesh_colors = {
        rgba(0x3a, 0x3e, 0x52),
        rgba(0x1c, 0x1e, 0x28),
        rgba(0x50, 0x56, 0x6c),
        rgba(0x10, 0x11, 0x16),
    };
    bool has_custom_mesh = false;
    // Call after editing track order, identities, disc numbers, or bitrates in place.
    void invalidate_track_layout() {
        track_layout.offsets.clear();
        playback_match.tracks = nullptr;
        playback_match.id.clear();
    }
    mutable struct TrackLayout {
        const Track* tracks = nullptr;
        float step = 0.f;
        float disc_header_height = 0.f;
        bool dashboard = false;
        bool multi_disc = false;
        bool has_bitrate = false;
        std::vector<float> offsets;
        std::vector<std::pair<unsigned, size_t>> discs;
    } track_layout;
    mutable struct PlaybackMatch {
        const Track* tracks = nullptr;
        size_t count = 0;
        std::string id;
        size_t first_row = SIZE_MAX;
        bool unique = false;
    } playback_match;
    const PlaybackMatch& match_playback_track(std::string_view track_id) const;
};

struct Playlist {
    std::string id;
    std::wstring name;
    size_t album_count = 0;
    size_t track_count = 0;
    std::vector<std::wstring> mosaic_keys;
    bool is_playing = false;
};

struct QueueEntry {
    std::string track_id;
    std::wstring album_key;
    std::wstring title;
    std::wstring artist;
    double duration = 0.0;
    size_t playlist_index = 0;
    size_t item_index = 0;
    bool active = false;
    size_t entry_id = 0;
};

struct LyricWord {
    double time = 0.0;
    uint32_t start = 0;
    uint32_t length = 0;
};

struct LyricLine {
    double time = 0.0;
    std::wstring orig;
    std::wstring trans;
    std::wstring romaji;
    std::vector<LyricWord> words;
    double end_time = -1.0;
};

// Perceptual dB <-> normalized [0, 1] volume curve covering foobar2000's full -100 dB to 0 dB range.
float volume_to_db(float linear);
float db_to_volume(float db);

struct PlaybackState {
    bool playing = false;
    bool paused = false;
    bool stop_after_current = false;
    bool cursor_follows = true;
    bool playback_follows = false;
    bool seekable = true;
    bool muted = false;
    bool custom_volume = false;
    float volume = 0.74f;
    float volume_db = -10.f;
    double elapsed = 0.0;
    double duration = 0.0;
    unsigned order_index = 0;
    std::wstring order_name = L"Default";
    bool shuffle = false;
    RepeatMode repeat = RepeatMode::off;
    std::string track_id;
    std::wstring album_key;
    std::wstring title;
    std::wstring artist;
    std::wstring album_title;
    std::wstring spec;
    std::wstring codec;
    unsigned sample_rate = 0;
    unsigned bits = 0;
    unsigned channels = 2;
    unsigned bitrate = 0;
    unsigned live_sample_rate = 0;
    unsigned live_channels = 0;
    float replaygain_db = 0.f;
    bool has_replaygain = false;
    unsigned replaygain_mode = 0;
    std::wstring output_device;
    std::string playing_playlist_id;
    size_t playing_item_index = SIZE_MAX;
    bool favorite = false;
};

struct AudioVisualState {
    static constexpr size_t band_count = 64;
    std::array<float, band_count> spectrum{};
    std::array<float, band_count> spectrum_peaks{};
    std::array<float, band_count> spectrum_hold{};
    std::array<float, band_count> spectrum_peak_vel{};
    float rms_left = 0.f;
    float rms_right = 0.f;
    float peak_left = 0.f;
    float peak_right = 0.f;
};

// Interleaved normalized FFT magnitudes, with a fixed 20 Hz to 20 kHz axis.
void update_spectrum(AudioVisualState& state, std::span<const double> bins,
                     unsigned channels, unsigned sample_rate, double elapsed);
void update_level_meter(AudioVisualState& state, float left, float right, double elapsed);

struct TrackWaveform {
    static constexpr size_t columns = 2048;
    std::array<float, columns> positive{}, negative{}, rms{};
};

enum class AmberTheme : uint8_t { panel, dark, light, system };
enum class AmberStartView : uint8_t { panel, gallery, overview, album, stage_lyrics, list };
enum class UiLanguage : uint8_t { auto_detect = 0, zh = 1, en = 2 };

struct AmberOptions {
    AmberTheme theme = AmberTheme::system;
    AmberStartView view = AmberStartView::overview;
    bool lyrics = true;
    bool translated_lyrics = true;
    bool spectrum = true;
    bool waveform = true;
    bool reduce_motion = false;
    int vu_reference = -12;
    UiLanguage language = UiLanguage::auto_detect;
    bool romaji_lyrics = true;
    bool operator==(const AmberOptions&) const = default;
};

struct CoverFlowState {
    double pos = 0.0;
    double target = 0.0;
    double vel = 0.0;
    double pause_remaining = 2.6;
    bool auto_gliding = false;
    bool hovering = false;
    bool dragging = false;
    float tilt_x = 0.f;
    float tilt_y = 0.f;
    float gloss_x = 0.32f;
    float gloss_y = 0.22f;
};

struct FluidMeshState {
    std::array<Color, 4> current = {
        rgba(0x52, 0x26, 0x3b),
        rgba(0x1a, 0x30, 0x48),
        rgba(0x3a, 0x2c, 0x56),
        rgba(0x0d, 0x0e, 0x16),
    };
    std::array<Color, 4> target = current;
    double clock = 0.0;
};

struct PanelConfig {
    uint32_t magic = 0x4E4F5241u;
    uint32_t version = 2;
    uint8_t sidebar_collapsed = 0;
    uint8_t album_mode = 1;
    uint8_t artifact_mode = 0;
    uint8_t theme = static_cast<uint8_t>(ThemeId::graphite_silver);
    uint32_t amber_options_mask = 0;
    uint8_t amber_theme = static_cast<uint8_t>(AmberTheme::system);
    uint8_t amber_view = static_cast<uint8_t>(AmberStartView::overview);
    uint8_t amber_flags = 0;
    int8_t vu_reference = -12;
};

enum class Command : uint16_t {
    none = 0,
    open_native_menu,
    toggle_sidebar,
    select_playlist,
    open_new_playlist,
    commit_new_playlist,
    cancel_new_playlist,
    toggle_morph,
    morph_coverflow,
    morph_grid,
    back_to_albums,
    step_album_prev,
    step_album_next,
    coverflow_slot,
    coverflow_footer,
    coverflow_prev,
    coverflow_next,
    coverflow_quick_play,
    grid_card,
    grid_quick_play,
    turntable_toggle,
    artifact_vinyl,
    artifact_sleeve,
    detail_play,
    detail_shuffle,
    detail_enqueue,
    detail_lyrics,
    track_select,
    track_play,
    track_play_pause,
    track_properties,
    track_copy,
    track_enqueue,
    track_fav,
    track_context,
    album_context,
    playlist_context,
    refresh_artwork,
    begin_rename_playlist,
    commit_rename_playlist,
    cancel_rename_playlist,
    delete_playlist,
    toggle_favorites_view,
    fav_track_select,
    fav_track_play,
    reorder_playlist,
    scroll_playlist,
    scroll_grid,
    scroll_detail,
    scroll_queue,
    dock_cover,
    dock_meta,
    play_pause,
    prev_track,
    next_track,
    stop_playback,
    random_track,
    toggle_shuffle,
    cycle_repeat,
    seek_ratio,
    toggle_fav_now,
    toggle_lyrics,
    toggle_queue,
    close_popovers,
    toggle_vol_pop,
    toggle_mute,
    set_volume,
    queue_select,
    queue_play,
    queue_move_up,
    queue_move_down,
    queue_remove,
    queue_clear,
    queue_context,
    cycle_theme,
    lyric_seek,
    lyrics_context,
    lyrics_search,
    lyrics_reload,
    lyrics_save_local,
    lyrics_import_lrc,
    lyric_offset_earlier,
    lyric_offset_later,
    lyric_offset_reset,
    toggle_lyric_trans,
    lyric_font_larger,
    lyric_font_smaller,
    browse_add_files,
    browse_add_folder,
    locate_playing_track,
    sort_playlist,
    set_playback_order,
    toggle_stop_after,
    toggle_cursor_follows,
    toggle_playback_follows,
    play_playlist,
    toggle_density,
    amber_overview,
    amber_gallery,
    amber_list,
    amber_album,
    amber_tracks,
    amber_stage,
    amber_preferences,
    amber_order,
    amber_order_cycle,
    amber_output,
    amber_fullscreen,
    amber_select_album,
    amber_tools,
    amber_toggle_lyrics_panel,
    lyric_follow,
    fav_track_unfav,
    open_search,
    close_search,
    album_sort_menu,
    fav_track_context,
    delete_album,
    delete_track,
    locate_playing_playlist,
    undo_playlist,
    redo_playlist,
    undo_removal,
    toggle_time_remaining,
    queue_reorder,
    track_drop_to_playlist,
    jump_to_disc,
    lyric_copy_current,
    toggle_cover_lightbox,
    lightbox_prev,
    lightbox_next,
    toggle_signal_path,
    filter_by_artist,
    track_reorder,
    reorder_album,
    cycle_replaygain,
    toggle_mini_mode,
    locate_now_playing,
    search_activate,
    search_clear,
    search_filter,
    sort_tracks,
    list_columns_menu,
    toggle_list_column,
    list_header_sort,
    toggle_lyric_romaji,
};

constexpr uint16_t kListColAlbum      = 1u << 0;
constexpr uint16_t kListColFormat     = 1u << 1;
constexpr uint16_t kListColFavorite   = 1u << 2;
constexpr uint16_t kListColDuration   = 1u << 3;
constexpr uint16_t kListColYear       = 1u << 4;
constexpr uint16_t kListColArtist     = 1u << 5;
constexpr uint16_t kListColGenre      = 1u << 6;
constexpr uint16_t kListColComposer   = 1u << 7;
constexpr uint16_t kListColTrackNo    = 1u << 8;
constexpr uint16_t kListColSampleSpec = 1u << 9;
constexpr uint16_t kListColBitrate    = 1u << 10;
constexpr uint16_t kListColFileSize   = 1u << 11;
constexpr uint16_t kListColCover      = 1u << 12;
constexpr uint16_t kListColDefault    = kListColArtist | kListColAlbum | kListColFormat | kListColFavorite | kListColDuration;
constexpr uint16_t kListColAll        = kListColAlbum | kListColFormat | kListColFavorite | kListColDuration |
                                        kListColYear | kListColArtist | kListColGenre | kListColComposer |
                                        kListColTrackNo | kListColSampleSpec | kListColBitrate | kListColFileSize |
                                        kListColCover;
constexpr size_t   kListColCount      = 13;
constexpr size_t   kTrackSortCount    = 14;

enum class ScrollTarget : uint8_t {
    none = 0,
    playlist,
    grid,
    detail,
    queue,
};

struct FavoriteRow {
    size_t album_index = 0;
    size_t track_index = 0;
};

struct PlaylistTrackRef {
    size_t album_index = 0;
    size_t track_index = 0;
    size_t source_index = 0;
};

struct FavoriteEntry {
    Track track;
    std::wstring album_key;
};

struct RecentTrack {
    std::string track_id;
    std::wstring title;
    std::wstring artist;
    std::wstring album_key;
    std::wstring album_title;
};

struct SearchResult {
    bool is_album = true;
    size_t album_index = 0;
    size_t track_index = 0;
    std::wstring title;
    std::wstring subtitle;
    std::wstring album_key;
    std::string track_id;
    size_t source_index = SIZE_MAX;
    bool is_playlist = false;
    size_t playlist_index = 0;
    bool is_library = false;
    bool is_recent = false;
    std::wstring library_path;
    uint32_t library_subsong = 0;
};

struct Hit {
    Rect rect;
    Command command = Command::none;
    size_t index = 0;
    int z = 0;
};

struct CoverSlotTransform {
    double delta = 0.0;
    double abs_delta = 0.0;
    bool is_center = false;
    float tx = 0.f;
    float tz = 0.f;
    float rotate_y = 0.f;
    float rotate_x = 0.f;
    float scale = 1.f;
    float opacity = 1.f;
    int z_index = 60;
    float shade_opacity = 0.f;
    float spine_opacity = 0.f;
    bool shade_right = true;
};

struct GridMetrics {
    float gap_x = 0.f;
    float gap_y = 0.f;
    size_t columns = 2;
};

struct Layout {
    LayoutDensity density = LayoutDensity::comfortable;
    DensityMetrics rows;
    float width = 1440.f;
    float height = 900.f;
    float rail_width = 232.f;
    float rail_x = 0.f;
    float stage_left = 232.f;
    float stage_width = 1208.f;
    float stage_cx = 836.f;

    Rect topbar;
    Rect fb_btn;
    Rect sidebar_btn;
    Rect stage_heading;
    Rect back_btn;
    Rect theme_btn;
    Rect density_btn;
    Rect morph_btn;
    Rect step_prev_btn;
    Rect step_next_btn;
    Rect step_label;

    Rect sidebar;
    Rect sidebar_nav_fav;
    Rect sidebar_nav_add;
    Rect sidebar_divider;
    Rect pl_header;
    Rect pl_new_btn;
    Rect pl_create_row;
    Rect pl_create_ok;
    Rect pl_list;
    Rect pl_scrollbar;
    Rect sidebar_footer;
    Rect drawer_backdrop;
    Rect drawer_box;
    Rect empty_add_btn;

    Rect main_stage;
    Rect cf_stage;
    Rect cf_center_card;
    Rect cf_prev_btn;
    Rect cf_next_btn;
    Rect cf_quick_play_btn;
    Rect cf_footer;
    Rect cf_dots_bar;
    float cf_card_size = 328.f;

    std::array<Rect, 4> grid_sort_btns{};
    Rect grid_content;
    Rect grid_scrollbar;
    int grid_cols = 5;
    float grid_card_w = 210.f;
    float grid_gap_x = 28.f;
    float grid_gap_y = 32.f;
    GridMetrics grid_expanded;
    GridMetrics grid_collapsed;
    float grid_opacity = 1.f;
    float detail_opacity = 1.f;

    Rect detail_box;
    Rect detail_left_col;
    Rect detail_right_col;
    Rect detail_deck;
    Rect detail_platter;
    Rect detail_sleeve;
    Rect detail_mode_bar;
    Rect detail_mode_vinyl;
    Rect detail_mode_sleeve;
    Rect detail_head;
    Rect detail_title;
    float detail_title_size = 34.f;
    Rect detail_artist;
    Rect detail_play_btn;
    Rect detail_shuffle_btn;
    Rect detail_enqueue_btn;
    Rect detail_lyrics_btn;
    Rect detail_tracks;
    Rect detail_scrollbar;
    Rect favorite_list;
    Rect favorite_scrollbar;
    bool detail_compact = false;
    bool detail_short = false;

    Rect dock;
    Rect dock_cover;
    Rect dock_meta;
    Rect btn_shuffle;
    Rect btn_prev;
    Rect btn_play;
    Rect btn_next;
    Rect btn_repeat;
    Rect time_cur;
    Rect time_dur;
    Rect scrubber;
    Rect btn_fav;
    Rect btn_lyrics;
    Rect btn_queue;
    Rect btn_vol;
    bool dock_compact = false;
    bool dock_stacked = false;

    Rect queue_pop;
    Rect queue_clear_btn;
    Rect queue_close;
    Rect queue_list;
    Rect queue_scrollbar;

    Rect vol_pop;
    Rect vol_slider;
    Rect vol_pct;
    Rect vol_mute_btn;

    Rect lyrics_stage;
    Rect lyrics_close;
    Rect lyrics_cover;
    Rect lyrics_title;
    Rect lyrics_artist;
    Rect lyrics_list;
};

struct AmberLayout {
    float width = 0.f;
    float height = 0.f;
    Rect playlist_panel;
    Rect playlist_global_bar;
    Rect sidebar_toggle;
    Rect playlist_add_btn;
    Rect playlist_favorites;
    Rect playlist_header;
    Rect playlist_create;
    Rect playlist_rows;
    Rect playlist_scrollbar;
    Rect spectrum_panel;
    Rect spectrum_plot;
    Rect main_panel;
    Rect main_header;
    Rect view_tabs;
    Rect view_gallery;
    Rect view_overview;
    Rect view_list;
    Rect search_btn;
    Rect locate_btn;
    Rect fullscreen_btn;
    Rect wall_import_btn;
    Rect wall_sort_btn;
    Rect search_popup;
    Rect search_input;
    Rect search_clear;
    std::array<Rect, 3> search_filter_chips{};
    Rect search_rows;
    Rect search_scrollbar;
    Rect album_prev;
    Rect album_next;
    Rect utility_panel;
    Rect cover_stage;
    Rect gallery_art;
    Rect gallery_caption;
    Rect gallery_now_playing;
    Rect overview;
    Rect overview_scrollbar;
    Rect track_toggle;
    Rect tracks_expand;
    Rect gallery_play;
    Rect album_delete;
    Rect track_header;
    Rect track_rows;
    Rect track_scrollbar;
    Rect meter_panel;
    Rect meter_face;
    Rect lyrics_panel;
    Rect lyrics_header;
    Rect lyrics_rows;
    Rect lyrics_show_btn;
    Rect lyrics_stage;
    Rect lyrics_close;
    Rect stage_back;
    Rect stage_art;
    Rect stage_meta;
    Rect detail_deck;
    Rect detail_platter;
    Rect detail_mode_bar;
    Rect detail_mode_vinyl;
    Rect detail_mode_sleeve;
    Rect dock;
    Rect dock_cover;
    Rect dock_meta;
    Rect dock_prev;
    Rect dock_favorite;
    Rect dock_order;
    Rect dock_play;
    Rect dock_next;
    Rect dock_lyrics;
    Rect dock_queue;
    Rect dock_theme;
    Rect dock_settings;
    Rect sidebar_theme_btn;
    Rect dock_volume;
    Rect dock_volume_slider;
    Rect dock_inline_volume_slider;
    Rect volume_popup;
    Rect volume_mute;
    Rect volume_output;
    Rect time_current;
    Rect time_total;
    Rect scrubber;
    Rect queue_popup;
    Rect queue_rows;
    Rect queue_scrollbar;
    float playlist_step = 64.f;
    float track_step = 50.f;
    float lyric_step = 86.f;
    float queue_step = 52.f;
    float search_step = 48.f;
    float overview_step = 0.f;
    float overview_gap = 24.f;
    int overview_columns = 1;
    bool rail = false;
    bool horizontal_gallery = false;
    bool detail_split = false;
};

struct DetailScrollAnchor {
    std::string track_id;
    int row = -1;
    int source = -1;
    int offset = 0;
    bool operator==(const DetailScrollAnchor&) const = default;
};

struct DetailScrollLayout {
    float step = 0.f;
    float height = 0.f;
    LayoutDensity density = LayoutDensity::comfortable;
    bool dashboard = false;
    bool operator==(const DetailScrollLayout&) const = default;
};

struct State {
    std::vector<Playlist> playlists;
    size_t playlist_index = 0;
    std::string active_playlist_id;
    // Identity of the album snapshot currently committed by the host.
    std::string catalog_playlist_id;
    uint64_t catalog_revision = 0;
    uint64_t user_browse_revision = 0;
    std::vector<Album> albums;
    void albums_changed();
    struct SearchFieldCache {
        std::wstring raw;
        std::wstring norm;
        std::wstring initials;
    };
    struct SearchAlbumIndex {
        SearchFieldCache title;
        SearchFieldCache artist;
        SearchFieldCache year;
        SearchFieldCache spec;
        struct TrackEntry {
            SearchFieldCache title;
            SearchFieldCache artists;
        };
        std::vector<TrackEntry> tracks;
    };
    mutable struct SearchIndexCache {
        std::vector<SearchAlbumIndex> entries;
    } search_index_cache;
    std::vector<QueueEntry> queue;
    std::vector<LyricLine> lyrics;
    uint64_t lyrics_revision = 0;
    bool lyrics_synced = true;
    bool eslyric_available = false;
    bool lyrics_searching = false;
    std::wstring lyrics_source;
    std::wstring lyrics_raw;
    PlaybackState playback;
    AudioVisualState audio;
    std::shared_ptr<const TrackWaveform> waveform;

    Depth depth = Depth::albums;
    bool amber_dashboard = false;
    AmberOptions amber_options;
    bool amber_focus_lyrics = false;
    bool amber_fullscreen = false;
    uint32_t amber_options_mask = 0;
    bool lyrics_visible = true;
    AlbumMode album_mode = AlbumMode::grid;
    ArtifactMode artifact_mode = ArtifactMode::vinyl;
    ThemeId theme = ThemeId::graphite_silver;
    LayoutDensity density = LayoutDensity::comfortable;
    bool sidebar_collapsed = false;
    bool sidebar_animating = false;
    bool lyrics_panel_animating = false;
    bool drawer_open = false;
    bool lyrics_open = false;
    bool queue_open = false;
    bool vol_open = false;
    bool reduced_motion = false;
    bool system_reduced_motion = false;
    bool system_light_theme = false;
    bool host_light_theme = false;
    bool host_light_theme_known = false;
    double visual_time = 0.0;
    Command focus_command = Command::none;
    size_t focus_index = 0;
    bool keyboard_focus_visible = false;
    bool favorites_view = false;
    std::vector<FavoriteEntry> favorite_list;
    bool creating_playlist = false;
    std::wstring create_playlist_text;
    bool renaming_playlist = false;
    size_t rename_playlist_index = 0;
    std::string rename_playlist_id;
    std::wstring rename_playlist_text;
    int drag_pl_index = -1;
    int drag_pl_insert = -1;
    size_t drag_queue_entry = 0;
    int drag_queue_insert = -1;
    int drag_track_row = -1;
    int drag_track_playlist = -1;
    int drag_track_insert = -1;
    bool external_drag_over = false;
    int external_drag_playlist = -1;
    int drag_album_index = -1;
    int drag_album_insert = -1;
    float drag_album_x = 0.f;
    float drag_album_y = 0.f;
    bool show_time_remaining = false;
    bool cover_lightbox_open = false;
    std::wstring cover_lightbox_key;
    size_t cover_lightbox_index = 0;
    size_t cover_lightbox_count = 1;
    bool signal_path_open = false;
    bool amber_mini_mode = false;
    double last_mouse_move_time = 0.0;
    std::vector<RecentTrack> recent_tracks;
    double user_lyric_offset = 0.0;
    bool show_lyric_trans = true;
    bool show_lyric_romaji = true;
    float lyric_font_size = 38.f;
    float focus_lyric_font_size = 38.f;
    std::wstring lyric_font_family;
    bool search_open = false;
    std::wstring search_query;
    int search_filter = 0;
    int search_selected = 0;
    float search_scroll = 0.f;
    std::vector<SearchResult> search_results;
    double wall_scroll_indicator_until = 0.0;
    int focused_track_index = -1;
    int track_selection_anchor = -1;
    uint64_t track_selection_revision = 1;
    std::set<size_t> selected_track_rows;
    bool track_list_focused() const;
    bool is_list_view() const {
        return amber_dashboard && !favorites_view && depth == Depth::albums && album_mode == AlbumMode::list;
    }
    size_t active_track_count() const;
    bool track_is_current(const Album& album, size_t row) const;
    bool flat_track_is_current(size_t flat_row) const;
    void focus_track(int index);
    void select_track_row(size_t row, bool toggle, bool extend);
    void select_all_tracks();
    bool track_row_selected(size_t row) const;
    std::vector<size_t> track_action_rows(size_t row) const;
    int selected_queue_index = -1;
    int queue_row(size_t entry_id) const;
    int selected_fav_index = -1;
    int active_sort_mode = -1;
    bool active_sort_desc = false;
    uint16_t list_columns = kListColDefault;
    ScrollTarget active_scrollbar = ScrollTarget::none;

    size_t detail_album_index = 0;
    std::wstring detail_album_key;
    int hovered_wall_album = -1;

    CoverFlowState cf;
    FluidMeshState fluid;

    float sidebar_progress = 1.f;
    float lyrics_panel_progress = 1.f;
    float lyrics_progress = 0.f;
    float sleeve_progress = 0.f;
    float tonearm_angle = -4.f;
    float vinyl_angle = 0.f;
    float dock_cover_angle = 0.f;
    float eq_phase = 0.f;

    float playlist_scroll = 0.f;
    float grid_scroll = 0.f;
    float list_scroll = 0.f;
    float detail_scroll = 0.f;
    DetailScrollLayout detail_scroll_layout;
    std::map<std::pair<std::string, std::wstring>, DetailScrollAnchor> album_scroll_positions;
    float fav_scroll = 0.f;
    float queue_scroll = 0.f;
    float lyrics_scroll = 0.f;
    double amber_lyric_browse_until = 0.0;
    double locate_pulse_until = 0.0;
    bool locate_pulse_already_here = false;
    int last_lyric_index = -1;

    float mouse_x = -400.f;
    float mouse_y = -400.f;
    Command hover_command = Command::none;
    size_t hover_index = 0;
    Rect hover_rect{};
    double hover_dwell = 0.0;
    Command press_command = Command::none;
    size_t press_index = 0;

    bool scrubbing = false;
    float scrub_hover_ratio = -1.f;
    bool vol_dragging = false;

    std::set<std::string> favorites;
    // Invalidate when the album order, track membership or favorite flags change.
    void invalidate_favorites() { ++favorites_revision; }
    uint64_t favorites_revision = 0;
    mutable uint64_t favorite_cache_revision = UINT64_MAX;
    mutable const Album* favorite_cache_albums = nullptr;
    mutable size_t favorite_cache_album_count = 0;
    mutable std::vector<FavoriteRow> favorite_cache;
    mutable uint64_t flat_tracks_cache_rev = UINT64_MAX;
    mutable const Album* flat_tracks_cache_albums = nullptr;
    mutable size_t flat_tracks_cache_album_count = 0;
    mutable std::vector<PlaylistTrackRef> flat_tracks_cache;
    mutable uint64_t cf_play_cache_rev = UINT64_MAX;
    mutable const Album* cf_play_cache_albums = nullptr;
    mutable size_t cf_play_cache_album_count = 0;
    mutable std::wstring cf_play_cache_key;
    mutable std::string cf_play_cache_track;
    mutable std::string cf_play_cache_pl;
    mutable size_t cf_play_cache_item = SIZE_MAX;
    mutable int cf_play_cache_idx = -1;
    std::wstring status_notice;
    double status_notice_timer = 0.0;
    std::wstring typeahead_preview;
    double typeahead_preview_until = 0.0;
    std::string removal_playlist_id;
    uint64_t removal_revision = 0;
    bool busy = false;

    void show_notice(std::wstring text, double seconds = 1.8);
    void show_removal_notice(std::wstring text, uint64_t revision = 0);
    bool can_undo_removal() const {
        return status_notice_timer > 0.0 && !removal_playlist_id.empty() &&
            removal_playlist_id == active_playlist_id && catalog_playlist_id == active_playlist_id;
    }
    const Album* detail_album() const {
        return detail_album_index < albums.size() ? &albums[detail_album_index] : nullptr;
    }
    const Album* focused_cf_album() const;
    int cf_visual_index() const;
    PanelConfig to_config() const;
    void apply_config(const PanelConfig& config);
};

struct BrowsePosition {
    std::string playlist;
    std::string cover_track;
    std::string detail_track;
    int depth = 0;
    int grid = 0;
    int detail = 0;
    int sidebar = 0;
    DetailScrollAnchor detail_anchor;
    bool operator==(const BrowsePosition&) const = default;
};
BrowsePosition capture_browse(const State& state);
void restore_browse(State& state, const BrowsePosition& position, Rect viewport = {}, bool restore_sidebar = true);
void reflow_detail_scroll(State& state, Rect viewport);
void remember_detail_scroll(State& state);
void apply_amber_start_view(State& state);
void open_album_detail(State& state, size_t album_index, Rect viewport, size_t focused_track = SIZE_MAX, bool restore_rows = false);
enum class PlaybackLocate { preserve_view, select_track, reveal_track, sync_all };
void locate_playing_album(State& state, size_t album_index, Rect viewport, size_t focused_track,
                          PlaybackLocate mode = PlaybackLocate::preserve_view);

int mod_int(int value, int n);
double mod_double(double value, double n);
double wrap_delta(double raw, int n);

CoverSlotTransform compute_coverflow_slot(double delta, int count, float tilt_x = 0.f, float tilt_y = 0.f);
size_t find_playing_album_index(const State& state);
bool album_matches_playback(const State& state, const Album& album);
bool sync_coverflow_to_playback(State& state, bool force_snap = false);
void set_coverflow_target(State& state, double next_target, bool is_auto = false);
void pause_coverflow_auto(State& state, double seconds = 5.5);
void step_coverflow(State& state, double dt);

struct Oklab {
    float L = 0.f;
    float a = 0.f;
    float b = 0.f;
};

struct Oklch {
    float L = 0.f;
    float C = 0.f;
    float h = 0.f; // radians in [0, 2*pi)
};

Oklab srgb_to_oklab(Color c);
Color oklab_to_srgb(Oklab lab, float alpha = 1.f);
Oklch srgb_to_oklch(Color c);
Color oklch_to_srgb(float L, float C, float h_rad, float alpha = 1.f);
Color lerp_oklab(Color a, Color b, float t);

void update_fluid_target(State& state, const std::array<Color, 4>* override_mesh = nullptr);
void step_fluid_mesh(State& state, double dt);
std::array<Color, 4> extract_mesh_colors(const Pixels& pixels);
Color derive_dynamic_accent(const std::array<Color, 4>& mesh, bool light = false);
void populate_palette_tokens(ThemePalette& p);
void apply_cover_harmony(ThemePalette& p, const std::array<Color, 4>& mesh);
ThemeId normalize_theme_id(int raw);
ThemeId resolve_active_theme(const State& state);
ThemePalette resolve_theme_palette(const State& state);
float compute_detail_track_y(const Album& album, size_t track_index, LayoutDensity density = LayoutDensity::comfortable);
const std::vector<float>& detail_track_offsets(const Album& album, LayoutDensity density = LayoutDensity::comfortable);
std::pair<size_t, size_t> visible_detail_range(const Album& album, const Layout& layout, float scroll);
std::pair<size_t, size_t> visible_row_range(size_t count, float scroll, float height, float stride, float row_height);
Rect compute_detail_track_rect(const Album& album, size_t track_index, const Layout& layout, float scroll);

std::wstring decode_text_bytes(std::string_view bytes);
std::vector<LyricLine> parse_lrc(std::wstring_view text, bool* out_synced = nullptr);
int active_lyric_index(const std::vector<LyricLine>& lines, double elapsed, double& out_sweep, double track_duration);
Rect aspect_fill_crop(float src_w, float src_h, float dst_w, float dst_h);
void fit_cover_size(float src_w, float src_h, float max_w, float max_h, float& out_w, float& out_h);

std::string media_id(std::string_view path, uint32_t subsong);
std::wstring format_time(double seconds);
std::wstring format_spec(const Track& track);
bool is_hires_spec(std::wstring_view spec);
std::wstring canonical_album_title(std::wstring_view raw, unsigned* out_disc = nullptr);
std::wstring album_key_for_track(const Track& track);
std::vector<Album> group_albums(std::vector<Track> tracks);
void sort_albums(std::vector<Album>& albums, SortMode mode, SortDirection direction, uint64_t seed = 0);
void sort_albums(std::vector<Album>& albums, SortMode mode, uint64_t seed = 0);

Layout compute_layout(float width, float height, const State& state);
AmberLayout compute_amber_layout(float width, float height, const State& state);
AmberLayout compute_amber_layout(float width, float height, bool lyrics_visible = true);
float amber_overview_max_scroll(const AmberLayout& layout, size_t album_count);
float amber_overview_row_height(const AmberLayout& layout);
float amber_gallery_size(const AmberLayout& layout);
float amber_lyric_scroll_base(const State& state, Rect viewport, float step);
bool album_is_multi_disc(const Album& album);
const Album::TrackLayout& amber_detail_track_layout(const Album& album, float track_step, float disc_header_h = kAmberDiscHeaderHeight);
float amber_detail_track_y(const Album& album, size_t track_index, float track_step, float disc_header_h = kAmberDiscHeaderHeight);
float amber_detail_total_height(const Album& album, float track_step, float disc_header_h = kAmberDiscHeaderHeight);
std::pair<size_t, size_t> visible_detail_range(const Album& album, const AmberLayout& layout, float scroll);
std::wstring normalize_search_text(std::wstring_view text);
std::wstring build_pinyin_initials(std::wstring_view norm);
bool is_pinyin_query(std::wstring_view query);
void update_search_results(State& state);
size_t typeahead_find_album(const State& state, std::wstring_view query);
size_t typeahead_find_track(const Album& album, std::wstring_view query);
size_t typeahead_find_playlist_track(const State& state, std::wstring_view query);
const std::vector<PlaylistTrackRef>& flat_playlist_tracks(const State& state);
const Track* playlist_track_at(const State& state, size_t flat_row, const Album** out_album = nullptr,
                               size_t* out_album_index = nullptr, size_t* out_track_index = nullptr);
size_t find_playing_flat_track_index(const State& state);
const std::vector<FavoriteRow>& collect_favorite_tracks(const State& state);
float compute_playlist_max_scroll(const State& state, const Layout& layout);
float compute_grid_max_scroll(const State& state, const Layout& layout);
Rect grid_card_rect(const State& state, const Layout& layout, size_t index);
std::pair<size_t, size_t> visible_grid_range(const State& state, const Layout& layout, size_t preload_rows = 0);
float compute_detail_max_scroll(const State& state, const Layout& layout);
float compute_detail_max_scroll(const State& state, const AmberLayout& layout);
float compute_queue_max_scroll(const State& state, const Layout& layout);
float compute_search_max_scroll(const State& state, const AmberLayout& layout);
Rect compute_scrollbar_thumb(Rect track, float scroll, float max_scroll, float viewport_h);

bool system_prefers_chinese();
bool is_english_ui(UiLanguage lang);
inline bool is_english_ui(const State& state) { return is_english_ui(state.amber_options.language); }
inline const wchar_t* ui_text(bool en, const wchar_t* zh, const wchar_t* en_text) { return en ? en_text : zh; }
inline const wchar_t* ui_text(const State& state, const wchar_t* zh, const wchar_t* en_text) {
    return is_english_ui(state) ? en_text : zh;
}
inline const wchar_t* ui_text(UiLanguage lang, const wchar_t* zh, const wchar_t* en_text) {
    return is_english_ui(lang) ? en_text : zh;
}
std::wstring format_track_count(size_t count, bool en);
std::wstring format_tracks_short(size_t count, bool en);

struct PlayHistoryItem {
    std::string playlist_id;
    size_t item_index = SIZE_MAX;
    std::string track_id;
    bool empty() const { return track_id.empty(); }
    bool same_track(const PlayHistoryItem& other) const {
        if (track_id != other.track_id) return false;
        if (playlist_id.empty() || other.playlist_id.empty()) return true;
        return playlist_id == other.playlist_id &&
               (item_index == SIZE_MAX || other.item_index == SIZE_MAX || item_index == other.item_index);
    }
};

struct PlaybackHistory {
    static constexpr size_t kMaxEntries = 128;
    enum class PendingNav : uint8_t { none = 0, back = 1, forward = 2 };

    PlayHistoryItem current;
    std::vector<PlayHistoryItem> back;
    std::vector<PlayHistoryItem> forward;
    PendingNav pending_nav = PendingNav::none;
    std::string pending_target_id;

    void on_track_started(const PlayHistoryItem& item);
    void clear_forward() { forward.clear(); }

    template <typename Pred>
    bool step_back_if(PlayHistoryItem& out, Pred&& accept) {
        while (!back.empty()) {
            PlayHistoryItem cand = std::move(back.back());
            back.pop_back();
            if (cand.empty() || (!current.empty() && cand.same_track(current))) continue;
            if (!accept(cand)) continue;
            if (!current.empty() && (forward.empty() || !forward.back().same_track(current))) {
                forward.push_back(current);
                if (forward.size() > kMaxEntries) forward.erase(forward.begin());
            }
            pending_nav = PendingNav::back;
            pending_target_id = cand.track_id;
            out = std::move(cand);
            return true;
        }
        return false;
    }

    template <typename Pred>
    bool step_forward_if(PlayHistoryItem& out, Pred&& accept) {
        while (!forward.empty()) {
            PlayHistoryItem cand = std::move(forward.back());
            forward.pop_back();
            if (cand.empty() || (!current.empty() && cand.same_track(current))) continue;
            if (!accept(cand)) continue;
            if (!current.empty() && (back.empty() || !back.back().same_track(current))) {
                back.push_back(current);
                if (back.size() > kMaxEntries) back.erase(back.begin());
            }
            pending_nav = PendingNav::forward;
            pending_target_id = cand.track_id;
            out = std::move(cand);
            return true;
        }
        return false;
    }
};

} // namespace amber
