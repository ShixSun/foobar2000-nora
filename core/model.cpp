#include "model.h"

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cwctype>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace amber {
namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr std::array<Color, 4> kDefaultMeshBias = {
    rgba(0x3d, 0x2b, 0x22),
    rgba(0x1c, 0x17, 0x15),
    rgba(0x62, 0x43, 0x2b),
    rgba(0x17, 0x14, 0x13),
};

constexpr std::array<Color, 4> kSilverMesh = {
    rgba(0xc9, 0xb9, 0xa1),
    rgba(0xf0, 0xe8, 0xd9),
    rgba(0xdf, 0xd0, 0xb9),
    rgba(0xf7, 0xf2, 0xe9),
};

constexpr Color with_alpha(Color c, float a) {
    return {c.r, c.g, c.b, a};
}

void rgb_to_hsl(Color c, float& h, float& s, float& l) {
    float mx = std::max({c.r, c.g, c.b});
    float mn = std::min({c.r, c.g, c.b});
    l = 0.5f * (mx + mn);
    float d = mx - mn;
    if (d < 1e-5f) {
        h = 0.f;
        s = 0.f;
        return;
    }
    s = l > 0.5f ? d / (2.f - mx - mn) : d / (mx + mn);
    if (mx == c.r) h = (c.g - c.b) / d + (c.g < c.b ? 6.f : 0.f);
    else if (mx == c.g) h = (c.b - c.r) / d + 2.f;
    else h = (c.r - c.g) / d + 4.f;
    h /= 6.f;
}

float hue_to_rgb(float p, float q, float t) {
    if (t < 0.f) t += 1.f;
    if (t > 1.f) t -= 1.f;
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
}

Color hsl_to_rgb(float h, float s, float l, float a = 1.f) {
    if (s <= 1e-5f) return {l, l, l, a};
    float q = l < 0.5f ? l * (1.f + s) : (l + s - l * s);
    float p = 2.f * l - q;
    return {
        std::clamp(hue_to_rgb(p, q, h + 1.f / 3.f), 0.f, 1.f),
        std::clamp(hue_to_rgb(p, q, h), 0.f, 1.f),
        std::clamp(hue_to_rgb(p, q, h - 1.f / 3.f), 0.f, 1.f),
        a,
    };
}

Color boost_vibrance(Color c, float sat_mul, float min_l, float max_l) {
    float h = 0.f, s = 0.f, l = 0.f;
    rgb_to_hsl(c, h, s, l);
    if (s > 0.04f) {
        s = std::clamp(s * sat_mul, 0.f, 0.90f);
    }
    l = std::clamp(l, min_l, max_l);
    return hsl_to_rgb(h, s, l, 1.f);
}

const std::array<Color, 4>& preset_mesh_for(ThemeId theme) {
    return normalize_theme_id(static_cast<int>(theme)) == ThemeId::silver_fog ? kSilverMesh : kDefaultMeshBias;
}

std::wstring lower_copy(std::wstring_view text) {
    if (text.empty()) return {};
#ifdef _WIN32
    if (text.size() <= static_cast<size_t>(INT_MAX)) {
        int len = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
            text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr, 0);
        if (len > 0) {
            std::wstring out(static_cast<size_t>(len), L'\0');
            if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                    text.data(), static_cast<int>(text.size()), out.data(), len, nullptr, nullptr, 0) > 0) {
                return out;
            }
        }
    }
#endif
    std::wstring out(text);
    for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

std::wstring trim_ws(std::wstring_view text) {
    size_t start = 0;
    while (start < text.size() && std::iswspace(text[start])) ++start;
    size_t end = text.size();
    while (end > start && std::iswspace(text[end - 1])) --end;
    return std::wstring(text.substr(start, end - start));
}

inline bool is_ascii_digit(wchar_t ch) {
    return ch >= L'0' && ch <= L'9';
}

bool parse_lrc_timestamp(std::wstring_view token, double& out_seconds) {
    if (token.size() < 4) return false;
    size_t colon = token.find(L':');
    if (colon == std::wstring_view::npos || colon == 0 || colon > 6) return false;
    for (size_t i = 0; i < colon; ++i) {
        if (!is_ascii_digit(token[i])) return false;
    }
    int minutes = 0;
    for (size_t i = 0; i < colon; ++i) minutes = minutes * 10 + (token[i] - L'0');
    auto rest = token.substr(colon + 1);
    if (rest.empty()) return false;
    size_t dot = rest.find_first_of(L".:");
    auto sec_part = dot == std::wstring_view::npos ? rest : rest.substr(0, dot);
    if (sec_part.empty() || sec_part.size() > 6) return false;
    for (wchar_t ch : sec_part) {
        if (!is_ascii_digit(ch)) return false;
    }
    int secs = 0;
    for (wchar_t ch : sec_part) secs = secs * 10 + (ch - L'0');
    double frac = 0.0;
    if (dot != std::wstring_view::npos) {
        auto frac_part = rest.substr(dot + 1);
        double scale = 0.1;
        for (wchar_t ch : frac_part) {
            if (!is_ascii_digit(ch)) return false;
            frac += (ch - L'0') * scale;
            scale *= 0.1;
        }
    }
    out_seconds = minutes * 60.0 + secs + frac;
    return true;
}

std::wstring uppercase_copy(std::wstring_view text) {
    if (text.empty()) return {};
#ifdef _WIN32
    if (text.size() <= static_cast<size_t>(INT_MAX)) {
        int len = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
            text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr, 0);
        if (len > 0) {
            std::wstring out(static_cast<size_t>(len), L'\0');
            if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
                    text.data(), static_cast<int>(text.size()), out.data(), len, nullptr, nullptr, 0) > 0) {
                return out;
            }
        }
    }
#endif
    std::wstring out(text);
    for (auto& ch : out) ch = static_cast<wchar_t>(std::towupper(ch));
    return out;
}

} // namespace

int mod_int(int value, int n) {
    if (n <= 0) return 0;
    int r = value % n;
    return r < 0 ? r + n : r;
}

double mod_double(double value, double n) {
    if (n <= 0.0) return 0.0;
    double r = std::fmod(value, n);
    return r < 0.0 ? r + n : r;
}

double wrap_delta(double raw, int n) {
    if (n <= 0) return 0.0;
    double d = mod_double(raw, static_cast<double>(n));
    if (d >= n * 0.5) d -= n;
    return d;
}

int State::cf_visual_index() const {
    if (albums.empty()) return 0;
    return mod_int(static_cast<int>(std::llround(cf.pos)), static_cast<int>(albums.size()));
}

void State::show_notice(std::wstring text, double seconds) {
    status_notice = std::move(text);
    status_notice_timer = seconds;
    removal_playlist_id.clear();
}

bool State::track_list_focused() const {
    return (focus_command == Command::none || focus_command == Command::track_select ||
            focus_command == Command::track_play_pause || focus_command == Command::track_fav) &&
        (depth == Depth::tracks || is_list_view()) && !favorites_view && !amber_focus_lyrics && !lyrics_open &&
        !vol_open && !queue_open && !search_open && !drawer_open && !creating_playlist && !renaming_playlist &&
        !cover_lightbox_open && !signal_path_open;
}

size_t State::active_track_count() const {
    if (is_list_view()) return flat_playlist_tracks(*this).size();
    const auto* album = detail_album();
    return album ? album->tracks.size() : 0u;
}

bool State::flat_track_is_current(size_t flat_row) const {
    const Album* album = nullptr;
    size_t track_index = 0;
    if (!playlist_track_at(*this, flat_row, &album, nullptr, &track_index) || !album) return false;
    return track_is_current(*album, track_index);
}

const Album::PlaybackMatch& Album::match_playback_track(std::string_view track_id) const {
    auto& match = playback_match;
    if (match.tracks != tracks.data() || match.count != tracks.size() || match.id != track_id) {
        const auto same_media = [&](const Track& track) { return track.id == track_id; };
        const auto first = std::find_if(tracks.begin(), tracks.end(), same_media);
        match.first_row = first == tracks.end() ? SIZE_MAX : static_cast<size_t>(first - tracks.begin());
        match.unique = first != tracks.end() && std::none_of(first + 1, tracks.end(), same_media);
        match.id = track_id;
        match.tracks = tracks.data();
        match.count = tracks.size();
    }
    return match;
}

bool State::track_is_current(const Album& album, size_t row) const {
    if ((!playback.playing && !playback.paused) || playback.track_id.empty() ||
        row >= album.tracks.size() || album.tracks[row].id != playback.track_id) return false;
    if (playback.playing_item_index != SIZE_MAX) {
        return catalog_playlist_id == playback.playing_playlist_id &&
            album.tracks[row].source_index == playback.playing_item_index;
    }
    // A playback handle without a playlist position cannot distinguish repeated rows.
    return album.match_playback_track(playback.track_id).unique;
}

void State::focus_track(int index) {
    ++track_selection_revision;
    focused_track_index = track_selection_anchor = index;
    selected_track_rows.clear();
    if (focus_command == Command::track_select || focus_command == Command::track_play_pause || focus_command == Command::track_fav) {
        if (index < 0) focus_command = Command::none;
        else focus_index = static_cast<size_t>(index);
    }
}

bool State::track_row_selected(size_t row) const {
    return selected_track_rows.empty() ? focused_track_index >= 0 && row == static_cast<size_t>(focused_track_index)
                                       : selected_track_rows.contains(row);
}

void State::select_track_row(size_t row, bool toggle, bool extend) {
    const size_t track_count = active_track_count();
    if (track_count == 0 || row >= track_count) return;
    if (!toggle && !extend) {
        focus_track(static_cast<int>(row));
        return;
    }
    ++track_selection_revision;
    if (selected_track_rows.empty() && focused_track_index >= 0 &&
        static_cast<size_t>(focused_track_index) < track_count)
        selected_track_rows.insert(static_cast<size_t>(focused_track_index));
    if (extend) {
        if (track_selection_anchor < 0 || static_cast<size_t>(track_selection_anchor) >= track_count)
            track_selection_anchor = (focused_track_index >= 0 && static_cast<size_t>(focused_track_index) < track_count)
                ? focused_track_index : static_cast<int>(row);
        const auto anchor = static_cast<size_t>(track_selection_anchor);
        if (!toggle) selected_track_rows.clear();
        for (size_t i = std::min(anchor, row); i <= std::max(anchor, row); ++i) selected_track_rows.insert(i);
        focused_track_index = static_cast<int>(row);
    } else {
        track_selection_anchor = static_cast<int>(row);
        if (selected_track_rows.erase(row))
            focused_track_index = selected_track_rows.empty() ? -1 : static_cast<int>(*selected_track_rows.rbegin());
        else {
            selected_track_rows.insert(row);
            focused_track_index = static_cast<int>(row);
        }
    }
    if (focus_command == Command::track_select || focus_command == Command::track_play_pause || focus_command == Command::track_fav) {
        if (focused_track_index < 0) focus_command = Command::none;
        else focus_index = static_cast<size_t>(focused_track_index);
    }
}

void State::select_all_tracks() {
    const size_t track_count = active_track_count();
    if (track_count == 0) return;
    ++track_selection_revision;
    if (focused_track_index < 0 || static_cast<size_t>(focused_track_index) >= track_count) focus_track(0);
    track_selection_anchor = focused_track_index;
    selected_track_rows.clear();
    for (size_t i = 0; i < track_count; ++i) selected_track_rows.insert(selected_track_rows.end(), i);
}

std::vector<size_t> State::track_action_rows(size_t row) const {
    const size_t track_count = active_track_count();
    if (track_count == 0 || row >= track_count) return {};
    if (selected_track_rows.contains(row)) return {selected_track_rows.begin(), selected_track_rows.end()};
    return {row};
}

int State::queue_row(size_t entry_id) const {
    if (!entry_id) return -1;
    const auto entry = std::find_if(queue.begin(), queue.end(), [&](const QueueEntry& row) { return row.entry_id == entry_id; });
    return entry == queue.end() ? -1 : static_cast<int>(entry - queue.begin());
}

void State::show_removal_notice(std::wstring text, uint64_t revision) {
    show_notice(std::move(text), 5.0);
    removal_playlist_id = active_playlist_id;
    removal_revision = revision;
}

const Album* State::focused_cf_album() const {
    if (albums.empty()) return nullptr;
    return &albums[static_cast<size_t>(cf_visual_index())];
}

void apply_amber_start_view(State& state) {
    const AmberStartView view = state.amber_options.view;
    state.amber_focus_lyrics = view == AmberStartView::stage_lyrics;
    if (view == AmberStartView::panel || view == AmberStartView::stage_lyrics) return;

    state.favorites_view = false;
    if (view == AmberStartView::overview || view == AmberStartView::gallery || view == AmberStartView::list) {
        const size_t focus = state.depth == Depth::tracks && state.detail_album_index < state.albums.size()
            ? state.detail_album_index : static_cast<size_t>(std::max(0, state.cf_visual_index()));
        state.depth = Depth::albums;
        state.album_mode = view == AmberStartView::overview ? AlbumMode::grid
            : (view == AmberStartView::list ? AlbumMode::list : AlbumMode::coverflow);
        if (!state.albums.empty()) {
            state.cf.pos = state.cf.target = static_cast<double>(std::min(focus, state.albums.size() - 1));
            state.cf.vel = 0.0;
        }
        return;
    }

    if (view == AmberStartView::album) {
        size_t focus = state.detail_album_index;
        if (state.depth != Depth::tracks) focus = static_cast<size_t>(std::max(0, state.cf_visual_index()));
        if (!state.albums.empty()) {
            state.detail_album_index = std::min(focus, state.albums.size() - 1);
            if (state.detail_album_key != state.albums[state.detail_album_index].key) state.focus_track(-1);
            state.detail_album_key = state.albums[state.detail_album_index].key;
        } else {
            state.focus_track(-1);
            state.detail_album_index = 0;
            state.detail_album_key.clear();
        }
        state.depth = Depth::tracks;
    }
}

namespace {

struct DetailTrackPosition {
    float top;
    float step;
    float height;
    float maximum_scroll;

    float centered_scroll() const {
        return std::clamp(top - (height - step) * .5f, 0.f, maximum_scroll);
    }
};

DetailScrollLayout detail_scroll_layout(const State& state, Rect viewport) {
    if (state.amber_dashboard) {
        const auto layout = compute_amber_layout(viewport.w, viewport.h, state);
        return {layout.track_step, layout.track_rows.h, LayoutDensity::comfortable, true};
    }
    const auto layout = compute_layout(viewport.w, viewport.h, state);
    return {layout.rows.track, layout.detail_tracks.h, state.density, false};
}

const std::vector<float>& scroll_track_offsets(const Album& album, const DetailScrollLayout& layout) {
    return layout.dashboard ? amber_detail_track_layout(album, layout.step).offsets : detail_track_offsets(album, layout.density);
}

float detail_maximum(const std::vector<float>& offsets, const DetailScrollLayout& layout) {
    return std::max(0.f, offsets.back() + (layout.dashboard ? 0.f : 40.f) - layout.height);
}

DetailTrackPosition detail_track_position(const Album& album, size_t row, const DetailScrollLayout& layout) {
    const auto& offsets = scroll_track_offsets(album, layout);
    return {offsets[row], layout.step, layout.height, detail_maximum(offsets, layout)};
}

bool browsing_detail(const State& state) {
    return state.depth == Depth::tracks && !state.favorites_view && !state.amber_focus_lyrics && !state.lyrics_open;
}

bool same_track_spacing(const DetailScrollLayout& a, const DetailScrollLayout& b) {
    return a.step == b.step && a.dashboard == b.dashboard && a.density == b.density;
}

float space_before_track(const std::vector<float>& offsets, size_t row, float step) {
    return offsets[row] - (row == 0 ? 0.f : offsets[row - 1] + step);
}

DetailScrollAnchor capture_detail_scroll(const State& state) {
    const auto* album = state.detail_album();
    const auto& layout = state.detail_scroll_layout;
    if (!browsing_detail(state) || !album || album->tracks.empty() || layout.step <= 0.f || layout.height <= 0.f)
        return {};
    const auto& offsets = scroll_track_offsets(*album, layout);
    const float scroll = std::clamp(state.detail_scroll, 0.f, detail_maximum(offsets, layout));
    const auto end = offsets.end() - 1;
    const auto first = std::upper_bound(offsets.begin(), end, scroll - layout.step);
    const size_t row = static_cast<size_t>(std::min(first, end - 1) - offsets.begin());
    const float offset = scroll - offsets[row];
    const float span = offset < 0.f ? std::max(1.f, space_before_track(offsets, row, layout.step)) : layout.step;
    const auto& track = album->tracks[row];
    return {track.id, static_cast<int>(row), track.source_index <= INT_MAX ? static_cast<int>(track.source_index) : -1,
            static_cast<int>(std::lround(1000.f * std::clamp(offset / span, -1.f, .999f)))};
}

float restore_detail_scroll(const Album& album, const DetailScrollLayout& layout, const DetailScrollAnchor& anchor) {
    if (album.tracks.empty()) return 0.f;
    size_t row = std::min(static_cast<size_t>(std::max(0, anchor.row)), album.tracks.size() - 1);
    const auto exact = [&](const Track& track) {
        return track.id == anchor.track_id && (anchor.source < 0 || track.source_index == static_cast<size_t>(anchor.source));
    };
    if (!anchor.track_id.empty() && !exact(album.tracks[row])) {
        auto match = std::find_if(album.tracks.begin(), album.tracks.end(), exact);
        if (match == album.tracks.end() && album.tracks[row].id != anchor.track_id)
            match = std::find_if(album.tracks.begin(), album.tracks.end(), [&](const Track& track) { return track.id == anchor.track_id; });
        if (match != album.tracks.end()) row = static_cast<size_t>(match - album.tracks.begin());
    }
    const auto& offsets = scroll_track_offsets(album, layout);
    const float span = anchor.offset < 0 ? space_before_track(offsets, row, layout.step) : layout.step;
    const float scroll = offsets[row] + std::clamp(anchor.offset, -1000, 999) * span / 1000.f;
    return std::clamp(scroll, 0.f, detail_maximum(offsets, layout));
}

} // namespace

void remember_detail_scroll(State& state) {
    if (state.catalog_playlist_id != state.active_playlist_id || !browsing_detail(state)) return;
    auto anchor = capture_detail_scroll(state);
    if (anchor.row >= 0) {
        const auto key = std::make_pair(state.catalog_playlist_id, state.detail_album()->key);
        if (!state.album_scroll_positions.contains(key) && state.album_scroll_positions.size() >= 256)
            state.album_scroll_positions.erase(state.album_scroll_positions.begin());
        state.album_scroll_positions[key] = std::move(anchor);
    }
}

void reflow_detail_scroll(State& state, Rect viewport) {
    const auto* album = state.detail_album();
    if (viewport.empty() || !browsing_detail(state) || !album) return;
    const auto next = detail_scroll_layout(state, viewport);
    if (next == state.detail_scroll_layout || next.height <= 0.f) return;
    const auto anchor = same_track_spacing(next, state.detail_scroll_layout) ? DetailScrollAnchor{} : capture_detail_scroll(state);
    state.detail_scroll_layout = next;
    if (anchor.row >= 0) state.detail_scroll = restore_detail_scroll(*album, next, anchor);
    else state.detail_scroll = std::clamp(state.detail_scroll, 0.f, detail_maximum(scroll_track_offsets(*album, next), next));
}

void open_album_detail(State& state, size_t album_index, Rect viewport, size_t focused_track, bool restore_rows) {
    if (album_index >= state.albums.size()) return;
    remember_detail_scroll(state);
    const auto& album = state.albums[album_index];
    const bool restore = restore_rows && state.depth == Depth::albums && focused_track == SIZE_MAX && state.detail_album_key == album.key &&
        (state.focused_track_index >= 0 || state.detail_scroll > 0.f);
    if (state.depth != Depth::tracks || state.detail_album_key != album.key) {
        ++state.user_browse_revision;
    }
    state.depth = Depth::tracks;
    state.detail_album_index = album_index;
    state.detail_album_key = album.key;
    state.favorites_view = state.lyrics_open = state.amber_focus_lyrics = false;
    state.drawer_open = state.queue_open = state.vol_open = state.search_open = false;
    if (!restore) {
        state.focus_track(focused_track < album.tracks.size() ? static_cast<int>(focused_track) : -1);
        state.detail_scroll = 0.f;
    }
    if (state.amber_dashboard) {
        state.cf.pos = state.cf.target = static_cast<double>(album_index);
        state.cf.vel = 0.0;
    }

    const auto previous_layout = state.detail_scroll_layout;
    state.detail_scroll_layout = detail_scroll_layout(state, viewport);
    if (restore && same_track_spacing(previous_layout, state.detail_scroll_layout)) {
        const auto& offsets = scroll_track_offsets(album, state.detail_scroll_layout);
        state.detail_scroll = std::clamp(state.detail_scroll, 0.f, detail_maximum(offsets, state.detail_scroll_layout));
        return;
    }
    if (restore_rows && focused_track == SIZE_MAX) {
        const auto saved = state.album_scroll_positions.find({state.catalog_playlist_id, album.key});
        if (saved != state.album_scroll_positions.end()) {
            state.detail_scroll = restore_detail_scroll(album, state.detail_scroll_layout, saved->second);
            return;
        }
    }

    const size_t restore_row = static_cast<size_t>(std::max(0, state.focused_track_index));
    size_t row = restore ? restore_row : focused_track;
    if (row >= album.tracks.size()) {
        const auto playing = std::find_if(album.tracks.begin(), album.tracks.end(), [&](const Track& track) {
            return !state.playback.track_id.empty() && track.id == state.playback.track_id &&
                (state.playback.playing_item_index == SIZE_MAX || state.playback.playing_playlist_id != state.active_playlist_id ||
                 track.source_index == state.playback.playing_item_index);
        });
        if (playing == album.tracks.end()) return;
        row = static_cast<size_t>(playing - album.tracks.begin());
    }
    const auto position = detail_track_position(album, row, state.detail_scroll_layout);
    if (restore) state.detail_scroll = std::clamp(state.detail_scroll, 0.f, position.maximum_scroll);
    else if (state.focused_track_index >= 0 || position.top + position.step > position.height)
        state.detail_scroll = position.centered_scroll();
}

void locate_playing_album(State& state, size_t album_index, Rect viewport, size_t focused_track, PlaybackLocate mode) {
    if (album_index >= state.albums.size()) return;
    const auto& album = state.albums[album_index];
    auto make_layout_probe = [&]() {
        State probe;
        probe.amber_dashboard = state.amber_dashboard;
        probe.amber_options = state.amber_options;
        probe.lyrics_visible = state.lyrics_visible;
        probe.sidebar_collapsed = state.sidebar_collapsed;
        probe.sidebar_animating = state.sidebar_animating;
        probe.sidebar_progress = state.sidebar_progress;
        probe.lyrics_panel_animating = state.lyrics_panel_animating;
        probe.lyrics_panel_progress = state.lyrics_panel_progress;
        probe.lyrics_progress = state.lyrics_progress;
        probe.drawer_open = state.drawer_open;
        probe.density = state.density;
        probe.vol_open = state.vol_open;
        probe.queue_open = state.queue_open;
        probe.creating_playlist = state.creating_playlist;
        probe.lyric_font_size = state.lyric_font_size;
        probe.focus_lyric_font_size = state.focus_lyric_font_size;
        probe.depth = state.depth;
        probe.album_mode = state.album_mode;
        probe.favorites_view = state.favorites_view;
        probe.amber_focus_lyrics = state.amber_focus_lyrics;
        probe.lyrics_open = state.lyrics_open;
        probe.show_time_remaining = state.show_time_remaining;
        probe.playback.duration = state.playback.duration;
        return probe;
    };
    auto sync_wall_and_coverflow = [&]() {
        // Sync CoverFlow via shortest circular path when visibly animating; snap canonically when hidden/reduced
        const bool snap_cf = state.reduced_motion || state.depth == Depth::tracks || state.album_mode != AlbumMode::coverflow;
        double cf_target = static_cast<double>(album_index);
        if (!snap_cf && state.albums.size() >= 5) {
            const int n = static_cast<int>(state.albums.size());
            cf_target = state.cf.target + wrap_delta(cf_target - state.cf.target, n);
            if (std::abs(cf_target - state.cf.pos) > 7.0) {
                const double dir = cf_target >= state.cf.pos ? 1.0 : -1.0;
                state.cf.pos = cf_target - dir * 4.5;
                state.cf.vel = 0.0;
            }
        }
        set_coverflow_target(state, cf_target, false);
        if (snap_cf) {
            state.cf.pos = state.cf.target;
            state.cf.vel = 0.0;
        }
        pause_coverflow_auto(state, 5.5);
        // Sync Album Wall scroll so switching to Album Wall immediately shows the playing album centered
        State wall_probe = make_layout_probe();
        wall_probe.depth = Depth::albums;
        wall_probe.album_mode = AlbumMode::grid;
        wall_probe.favorites_view = false;
        wall_probe.amber_focus_lyrics = false;
        if (state.amber_dashboard) {
            const auto wall_layout = compute_amber_layout(viewport.w, viewport.h, wall_probe);
            const float row_h = amber_overview_row_height(wall_layout);
            const size_t cols = static_cast<size_t>(std::max(1, wall_layout.overview_columns));
            const size_t row = album_index / cols;
            const float max_s = amber_overview_max_scroll(wall_layout, state.albums.size());
            const float target_y = static_cast<float>(row) * row_h - std::max(0.f, (wall_layout.overview.h - row_h) * .5f);
            state.grid_scroll = std::clamp(target_y, 0.f, max_s);

            // Sync List Mode scroll so the playing track is centered in the flat playlist view
            const auto& flat = flat_playlist_tracks(state);
            size_t flat_idx = find_playing_flat_track_index(state);
            if (flat_idx == SIZE_MAX && focused_track < album.tracks.size()) {
                for (size_t fi = 0; fi < flat.size(); ++fi) {
                    if (flat[fi].album_index == album_index && flat[fi].track_index == focused_track) {
                        flat_idx = fi;
                        break;
                    }
                }
            }
            if (flat_idx != SIZE_MAX) {
                State list_probe = make_layout_probe();
                list_probe.depth = Depth::albums;
                list_probe.album_mode = AlbumMode::list;
                list_probe.favorites_view = false;
                list_probe.amber_focus_lyrics = false;
                const auto list_layout = compute_amber_layout(viewport.w, viewport.h, list_probe);
                if (list_layout.track_rows.h > 0.f && list_layout.track_step > 0.f) {
                    const float content_h = static_cast<float>(flat.size()) * list_layout.track_step;
                    const float dock_clearance = list_layout.track_rows.bottom() > list_layout.dock.y
                        ? (list_layout.track_rows.bottom() - list_layout.dock.y + 18.f) : 0.f;
                    const float max_list_s = std::max(0.f, content_h + dock_clearance - list_layout.track_rows.h);
                    const float target_list_y = static_cast<float>(flat_idx) * list_layout.track_step
                        - std::max(0.f, (list_layout.track_rows.h - list_layout.track_step) * .5f);
                    state.list_scroll = std::clamp(target_list_y, 0.f, max_list_s);
                }
            }
        } else {
            const auto wall_layout = compute_layout(viewport.w, viewport.h, wall_probe);
            const float card_h = wall_layout.grid_card_w * 0.80f + 48.f + wall_layout.grid_gap_y;
            const size_t cols = static_cast<size_t>(std::max(1, wall_layout.grid_cols));
            const size_t row = album_index / cols;
            const float max_s = compute_grid_max_scroll(state, wall_layout);
            const float target_y = static_cast<float>(row) * card_h - std::max(0.f, (wall_layout.main_stage.h - card_h) * .5f);
            state.grid_scroll = std::clamp(target_y, 0.f, max_s);
        }
    };
    if (mode == PlaybackLocate::sync_all) {
        state.favorites_view = state.lyrics_open = state.amber_focus_lyrics = false;
        state.drawer_open = state.queue_open = state.vol_open = state.search_open = false;
        state.signal_path_open = state.cover_lightbox_open = false;
        sync_wall_and_coverflow();
        if (state.depth == Depth::tracks) {
            if (state.detail_album() == &album && focused_track < album.tracks.size()) {
                reflow_detail_scroll(state, viewport);
                if (state.detail_scroll_layout.step > 0.f && state.detail_scroll_layout.height > 0.f) {
                    const auto position = detail_track_position(album, focused_track, state.detail_scroll_layout);
                    state.detail_scroll = std::clamp(state.detail_scroll, 0.f, position.maximum_scroll);
                    if (position.top < state.detail_scroll || position.top + position.step > state.detail_scroll + position.height)
                        state.detail_scroll = position.centered_scroll();
                }
                state.focus_command = Command::locate_now_playing;
                state.focus_index = 0;
            } else {
                open_album_detail(state, album_index, viewport, focused_track);
                if (state.focused_track_index >= 0) {
                    state.focus_command = Command::track_select;
                    state.focus_index = static_cast<size_t>(state.focused_track_index);
                }
            }
        } else {
            state.detail_album_index = album_index;
            state.detail_album_key = album.key;
            if (state.is_list_view()) {
                size_t flat_idx = find_playing_flat_track_index(state);
                if (flat_idx == SIZE_MAX && focused_track < album.tracks.size()) {
                    const auto& flat = flat_playlist_tracks(state);
                    for (size_t fi = 0; fi < flat.size(); ++fi) {
                        if (flat[fi].album_index == album_index && flat[fi].track_index == focused_track) {
                            flat_idx = fi;
                            break;
                        }
                    }
                }
                state.focus_track(flat_idx != SIZE_MAX ? static_cast<int>(flat_idx) : -1);
            } else {
                state.focus_track(focused_track < album.tracks.size() ? static_cast<int>(focused_track) : -1);
            }
            // Also pre-compute detail_scroll so entering Track Detail lands on the playing track
            State detail_probe = make_layout_probe();
            detail_probe.depth = Depth::tracks;
            const auto dlayout = detail_scroll_layout(detail_probe, viewport);
            if (focused_track < album.tracks.size() && dlayout.height > 0.f) {
                state.detail_scroll_layout = dlayout;
                state.detail_scroll = detail_track_position(album, focused_track, dlayout).centered_scroll();
            }
        }
        return;
    }
    if (mode == PlaybackLocate::reveal_track && state.is_list_view() &&
        !state.favorites_view && !state.amber_focus_lyrics && !state.lyrics_open && focused_track < album.tracks.size()) {
        sync_wall_and_coverflow();
        state.detail_album_index = album_index;
        state.detail_album_key = album.key;
        state.focus_command = Command::locate_playing_track;
        state.focus_index = 0;
        return;
    }
    if (mode == PlaybackLocate::reveal_track && state.depth == Depth::tracks && state.detail_album() == &album &&
        !state.favorites_view && !state.amber_focus_lyrics && !state.lyrics_open && focused_track < album.tracks.size()) {
        sync_wall_and_coverflow();
        reflow_detail_scroll(state, viewport);
        if (state.detail_scroll_layout.step > 0.f && state.detail_scroll_layout.height > 0.f) {
            const auto position = detail_track_position(album, focused_track, state.detail_scroll_layout);
            state.detail_scroll = std::clamp(state.detail_scroll, 0.f, position.maximum_scroll);
            if (position.top < state.detail_scroll || position.top + position.step > state.detail_scroll + position.height)
                state.detail_scroll = position.centered_scroll();
        }
        state.focus_command = Command::locate_playing_track;
        state.focus_index = 0;
        return;
    }
    if (mode != PlaybackLocate::preserve_view || !state.amber_dashboard || state.depth == Depth::tracks) {
        sync_wall_and_coverflow();
        open_album_detail(state, album_index, viewport, focused_track);
        if (mode != PlaybackLocate::preserve_view && state.focused_track_index >= 0) {
            state.focus_command = Command::track_select;
            state.focus_index = static_cast<size_t>(state.focused_track_index);
        }
        return;
    }
    state.favorites_view = state.lyrics_open = state.amber_focus_lyrics = false;
    state.drawer_open = state.queue_open = state.vol_open = state.search_open = false;
    state.detail_album_index = album_index;
    state.detail_album_key = album.key;
    if (state.is_list_view()) {
        size_t flat_idx = find_playing_flat_track_index(state);
        if (flat_idx == SIZE_MAX && focused_track < album.tracks.size()) {
            const auto& flat = flat_playlist_tracks(state);
            for (size_t fi = 0; fi < flat.size(); ++fi) {
                if (flat[fi].album_index == album_index && flat[fi].track_index == focused_track) {
                    flat_idx = fi;
                    break;
                }
            }
        }
        state.focus_track(flat_idx != SIZE_MAX ? static_cast<int>(flat_idx) : -1);
    } else {
        state.focus_track(focused_track < album.tracks.size() ? static_cast<int>(focused_track) : -1);
    }
    sync_wall_and_coverflow();
}

ThemeId normalize_theme_id(int raw) {
    if (raw == 5 || raw == static_cast<int>(ThemeId::silver_fog)) {
        return ThemeId::silver_fog;
    }
    return ThemeId::graphite_silver;
}

ThemeId resolve_active_theme(const State& state) {
    if (state.amber_dashboard && state.amber_options.theme != AmberTheme::panel) {
        return (state.amber_options.theme == AmberTheme::light ||
                (state.amber_options.theme == AmberTheme::system && state.system_light_theme))
            ? ThemeId::silver_fog
            : ThemeId::graphite_silver;
    }
    return normalize_theme_id(static_cast<int>(state.theme));
}

PanelConfig State::to_config() const {
    PanelConfig cfg{};
    cfg.sidebar_collapsed = sidebar_collapsed ? 1 : 0;
    cfg.album_mode = static_cast<uint8_t>(album_mode);
    cfg.artifact_mode = static_cast<uint8_t>(artifact_mode);
    cfg.theme = static_cast<uint8_t>(normalize_theme_id(static_cast<int>(theme)));
    cfg.amber_options_mask = amber_options_mask;
    cfg.amber_theme = static_cast<uint8_t>(amber_options.theme);
    cfg.amber_view = static_cast<uint8_t>(amber_options.view);
    cfg.amber_flags = static_cast<uint8_t>((amber_options.lyrics ? 1 : 0) |
                                           (amber_options.translated_lyrics ? 2 : 0) |
                                           (amber_options.spectrum ? 4 : 0) |
                                           (amber_options.waveform ? 8 : 0) |
                                           (amber_options.reduce_motion ? 16 : 0));
    cfg.vu_reference = static_cast<int8_t>(amber_options.vu_reference);
    return cfg;
}

void State::apply_config(const PanelConfig& config) {
    if (config.magic != 0x4E4F5241u || (config.version != 1 && config.version != 2)) return;
    sidebar_collapsed = config.sidebar_collapsed != 0;
    sidebar_progress = sidebar_collapsed ? 0.f : 1.f;
    album_mode = config.album_mode == 1 ? AlbumMode::grid
        : (config.album_mode == 2 ? AlbumMode::list : AlbumMode::coverflow);
    artifact_mode = config.artifact_mode == 1 ? ArtifactMode::sleeve : ArtifactMode::vinyl;
    sleeve_progress = artifact_mode == ArtifactMode::sleeve ? 1.f : 0.f;
    theme = normalize_theme_id(config.theme);
    amber_options_mask = 0;
    if (config.version == 1) {
        amber_options.theme = theme == ThemeId::silver_fog
            ? AmberTheme::light : AmberTheme::dark;
        amber_options_mask |= 1u;
        return;
    }
    amber_options_mask = config.amber_options_mask & 0xffu;
    auto has = [&](uint32_t bit) { return (amber_options_mask & bit) != 0; };
    if (has(1u)) amber_options.theme = static_cast<AmberTheme>(std::min<uint8_t>(config.amber_theme, 3));
    if (has(2u)) amber_options.view = static_cast<AmberStartView>(std::min<uint8_t>(config.amber_view, 5));
    if (has(4u)) amber_options.lyrics = (config.amber_flags & 1u) != 0;
    if (has(8u)) amber_options.translated_lyrics = (config.amber_flags & 2u) != 0;
    if (has(16u)) amber_options.spectrum = (config.amber_flags & 4u) != 0;
    if (has(32u)) amber_options.waveform = (config.amber_flags & 8u) != 0;
    if (has(64u)) amber_options.reduce_motion = (config.amber_flags & 16u) != 0;
    if (has(128u)) amber_options.vu_reference = std::clamp<int>(config.vu_reference, -24, -6);
}

void update_spectrum(AudioVisualState& state, std::span<const double> bins,
                     unsigned channels, unsigned sample_rate, double elapsed) {
    struct BandSpec {
        double low;
        double high;
        double tilt;
    };
    static const auto kBands = [] {
        std::array<BandSpec, AudioVisualState::band_count> table{};
        for (size_t i = 0; i < table.size(); ++i) {
            const double low = 20.0 * std::pow(1000.0, double(i) / table.size());
            const double high = 20.0 * std::pow(1000.0, double(i + 1) / table.size());
            const double tilt = std::clamp(3.0 * std::log2(std::sqrt(low * high) / 250.0), -6.0, 15.0);
            table[i] = {low, high, tilt};
        }
        return table;
    }();

    const float dt = std::isfinite(elapsed) ? static_cast<float>(std::clamp(elapsed, 0.0, .25)) : 0.f;
    const size_t count = channels ? bins.size() / channels : 0;
    const double bin_hz = count ? sample_rate / (2.0 * count) : 0.0;
    const double nyquist = sample_rate * .5;
    const float rise = 1.f - std::exp(-dt / .022f);
    const float fall = 1.f - std::exp(-dt / .18f);
    for (size_t i = 0; i < state.spectrum.size(); ++i) {
        if (!std::isfinite(state.spectrum[i])) state.spectrum[i] = 0.f;
        if (!std::isfinite(state.spectrum_peaks[i])) state.spectrum_peaks[i] = 0.f;
        if (!std::isfinite(state.spectrum_hold[i])) state.spectrum_hold[i] = 0.f;
        if (!std::isfinite(state.spectrum_peak_vel[i])) state.spectrum_peak_vel[i] = 0.f;
        const auto& band = kBands[i];
        double amplitude = 0.0;
        if (count > 1 && bin_hz > 0.0 && band.low < nyquist) {
            const size_t first = std::clamp<size_t>(static_cast<size_t>(band.low / bin_hz), 1, count - 1);
            const size_t last = std::clamp<size_t>(static_cast<size_t>(std::ceil(band.high / bin_hz)), first + 1, count);
            if (channels == 2) {
                for (size_t bin = first; bin < last; ++bin) {
                    const double l = std::abs(bins[bin * 2]);
                    const double r = std::abs(bins[bin * 2 + 1]);
                    if (std::isfinite(l) && l > amplitude) amplitude = l;
                    if (std::isfinite(r) && r > amplitude) amplitude = r;
                }
            } else {
                for (size_t bin = first; bin < last; ++bin) {
                    const size_t base = bin * channels;
                    for (unsigned channel = 0; channel < channels; ++channel) {
                        const double value = std::abs(bins[base + channel]);
                        if (std::isfinite(value) && value > amplitude) amplitude = value;
                    }
                }
            }
        }
        // Decibel height retains quiet harmonics; a gentle display tilt keeps
        // treble visible without normalizing silence or changing the audio.
        const float target = amplitude > 1e-8
            ? static_cast<float>(std::clamp((20.0 * std::log10(amplitude) + band.tilt + 78.0) / 66.0, 0.0, 1.0)) : 0.f;
        const float response = target > state.spectrum[i] ? rise : fall;
        state.spectrum[i] += (target - state.spectrum[i]) * response;
        if (state.spectrum[i] < .0001f) state.spectrum[i] = 0.f;
        if (state.spectrum[i] >= state.spectrum_peaks[i]) {
            state.spectrum_peaks[i] = state.spectrum[i];
            state.spectrum_hold[i] = .10f;
            state.spectrum_peak_vel[i] = 0.f;
        } else if ((state.spectrum_hold[i] -= dt) <= 0.f) {
            state.spectrum_peak_vel[i] = std::min(2.2f, state.spectrum_peak_vel[i] + dt * 2.6f);
            state.spectrum_peaks[i] = std::max(state.spectrum[i], state.spectrum_peaks[i] - state.spectrum_peak_vel[i] * dt);
        }
    }
}

void update_level_meter(AudioVisualState& state, float left, float right, double elapsed) {
    const float dt = std::isfinite(elapsed) ? static_cast<float>(std::clamp(elapsed, 0.0, .25)) : 0.f;
    if (!std::isfinite(state.rms_left)) state.rms_left = 0.f;
    if (!std::isfinite(state.rms_right)) state.rms_right = 0.f;
    if (!std::isfinite(state.peak_left)) state.peak_left = 0.f;
    if (!std::isfinite(state.peak_right)) state.peak_right = 0.f;
    auto smooth = [dt](float current, float target) {
        target = std::isfinite(target) ? std::clamp(target, 0.f, 1.f) : 0.f;
        const float response = 1.f - std::exp(-dt / (target > current ? .13f : .28f));
        const float level = current + (target - current) * response;
        return (!std::isfinite(level) || level < .00001f) ? 0.f : level;
    };
    state.rms_left = smooth(state.rms_left, left);
    state.rms_right = smooth(state.rms_right, right);
    state.peak_left = std::max(state.rms_left, state.peak_left - dt * .6f);
    state.peak_right = std::max(state.rms_right, state.peak_right - dt * .6f);
}

CoverSlotTransform compute_coverflow_slot(double delta, int count, float tilt_x, float tilt_y) {
    CoverSlotTransform out{};
    out.delta = delta;
    out.abs_delta = std::abs(delta);
    out.is_center = out.abs_delta < 0.28;

    const bool wrap = count >= 5;
    const double max_vis = wrap ? std::min(4.55, count * 0.5 - 0.25) : 4.55;
    const double fade_start = std::max(1.85, max_vis - 0.90);

    const double s_curve = std::atan(delta * 2.25) / (kPi * 0.5);
    out.rotate_y = static_cast<float>(-s_curve * 61.0) + (out.is_center ? tilt_y : 0.f);
    out.rotate_x = out.is_center ? tilt_x : 0.f;
    out.tx = static_cast<float>(s_curve * 258.0 + delta * 82.0);
    out.tz = static_cast<float>(132.0 - std::min(1.0, out.abs_delta) * 214.0 - std::max(0.0, out.abs_delta - 1.0) * 44.0);
    out.scale = static_cast<float>(1.0 - std::min(1.0, out.abs_delta) * 0.12 - std::max(0.0, out.abs_delta - 1.0) * 0.032);

    if (out.abs_delta >= max_vis) {
        out.opacity = 0.f;
    } else if (out.abs_delta > fade_start) {
        out.opacity = static_cast<float>(std::max(0.0, 1.0 - (out.abs_delta - fade_start) / std::max(0.01, max_vis - fade_start)));
    } else {
        out.opacity = 1.f;
    }

    out.z_index = static_cast<int>(std::llround(60.0 - out.abs_delta * 8.0));
    if (out.abs_delta < 0.06) {
        out.shade_opacity = 0.f;
        out.spine_opacity = 0.f;
    } else {
        out.shade_opacity = static_cast<float>(std::min(0.78, 0.26 + out.abs_delta * 0.14));
        out.spine_opacity = static_cast<float>(std::max(0.18, 0.65 - out.abs_delta * 0.14));
        out.shade_right = delta > 0.0;
    }
    return out;
}

size_t find_playing_album_index(const State& state) {
    const size_t n = state.albums.size();
    if (n == 0 || (state.playback.album_key.empty() && state.playback.track_id.empty())) return SIZE_MAX;
    const bool use_occurrence = !state.playback.track_id.empty() &&
        state.playback.playing_item_index != SIZE_MAX &&
        !state.catalog_playlist_id.empty() &&
        state.catalog_playlist_id == state.playback.playing_playlist_id;
    const size_t cache_item = use_occurrence ? state.playback.playing_item_index : SIZE_MAX;
    const std::string& cache_pl = use_occurrence ? state.catalog_playlist_id : std::string{};
    if (state.cf_play_cache_rev == state.catalog_revision &&
        state.cf_play_cache_albums == state.albums.data() &&
        state.cf_play_cache_album_count == n &&
        state.cf_play_cache_key == state.playback.album_key &&
        state.cf_play_cache_track == state.playback.track_id &&
        state.cf_play_cache_item == cache_item &&
        state.cf_play_cache_pl == cache_pl) {
        return state.cf_play_cache_idx >= 0 ? static_cast<size_t>(state.cf_play_cache_idx) : SIZE_MAX;
    }

    int found = -1;
    // 1. Exact playlist occurrence match (disambiguates duplicate tracks across albums)
    if (use_occurrence) {
        for (size_t i = 0; i < n && found < 0; ++i) {
            for (const auto& t : state.albums[i].tracks) {
                if (t.source_index == state.playback.playing_item_index && t.id == state.playback.track_id) {
                    found = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    // 2. Exact album key match
    if (found < 0 && !state.playback.album_key.empty()) {
        for (size_t i = 0; i < n; ++i) {
            if (state.albums[i].key == state.playback.album_key) {
                found = static_cast<int>(i);
                break;
            }
        }
    }
    // 3. Track ID match (resilient to multi-disc/folder/disambiguated key divergence)
    if (found < 0 && !state.playback.track_id.empty()) {
        for (size_t i = 0; i < n; ++i) {
            if (state.albums[i].match_playback_track(state.playback.track_id).first_row != SIZE_MAX) {
                found = static_cast<int>(i);
                break;
            }
        }
    }

    state.cf_play_cache_rev = state.catalog_revision;
    state.cf_play_cache_albums = state.albums.data();
    state.cf_play_cache_album_count = n;
    state.cf_play_cache_key = state.playback.album_key;
    state.cf_play_cache_track = state.playback.track_id;
    state.cf_play_cache_item = cache_item;
    state.cf_play_cache_pl = cache_pl;
    state.cf_play_cache_idx = found;
    return found >= 0 ? static_cast<size_t>(found) : SIZE_MAX;
}

bool album_matches_playback(const State& state, const Album& album) {
    if (state.playback.album_key.empty() && state.playback.track_id.empty()) return false;
    const size_t playing_idx = find_playing_album_index(state);
    if (!state.albums.empty()) {
        const Album* base = state.albums.data();
        if (&album >= base && &album < base + state.albums.size()) {
            return playing_idx < state.albums.size() && static_cast<size_t>(&album - base) == playing_idx;
        }
    }
    if (playing_idx < state.albums.size()) {
        return album.key == state.albums[playing_idx].key;
    }
    return (!state.playback.album_key.empty() && album.key == state.playback.album_key) ||
           (!state.playback.track_id.empty() && album.match_playback_track(state.playback.track_id).first_row != SIZE_MAX);
}

bool sync_coverflow_to_playback(State& state, bool force_snap) {
    if (state.albums.empty() || state.cf.dragging) return false;
    const size_t playing_idx = find_playing_album_index(state);
    if (playing_idx >= state.albums.size()) return false;

    const bool cf_visible = state.depth == Depth::albums &&
        state.album_mode == AlbumMode::coverflow &&
        !state.favorites_view &&
        !state.amber_focus_lyrics &&
        !state.lyrics_open;
    const bool snap = force_snap || state.reduced_motion || !cf_visible;
    const int n = static_cast<int>(state.albums.size());
    const double canonical = static_cast<double>(playing_idx);

    if (snap) {
        state.cf.pos = canonical;
        state.cf.target = canonical;
        state.cf.vel = 0.0;
        state.cf.auto_gliding = false;
    } else {
        double delta = n >= 5 ? wrap_delta(canonical - state.cf.target, n)
                              : (canonical - state.cf.target);
        if (std::abs(delta) > 0.005) {
            const double next_target = state.cf.target + delta;
            // On large playlists (e.g. shuffle jump across 50+ albums), avoid whipping past dozens of off-screen covers
            if (n >= 5 && std::abs(next_target - state.cf.pos) > 7.0) {
                const double dir = next_target >= state.cf.pos ? 1.0 : -1.0;
                state.cf.pos = next_target - dir * 4.5;
                state.cf.vel = 0.0;
            }
            set_coverflow_target(state, next_target, true);
        } else if (std::abs(state.cf.target - state.cf.pos) > 0.005) {
            state.cf.auto_gliding = true;
        }
    }
    if (state.amber_dashboard && state.depth == Depth::albums && state.album_mode == AlbumMode::coverflow && snap) {
        if (state.detail_album_key != state.albums[playing_idx].key) {
            state.detail_scroll = 0.f;
            state.focus_track(-1);
        }
        state.detail_album_index = playing_idx;
        state.detail_album_key = state.albums[playing_idx].key;
    }
    return true;
}

void pause_coverflow_auto(State& state, double seconds) {
    state.cf.auto_gliding = false;
    state.cf.pause_remaining = std::max(state.cf.pause_remaining, seconds);
}

void set_coverflow_target(State& state, double next_target, bool is_auto) {
    const int n = static_cast<int>(state.albums.size());
    if (n <= 0) return;
    double target = n >= 5 ? next_target : std::clamp(next_target, 0.0, static_cast<double>(n - 1));
    if (target != state.cf.target) {
        state.cf.target = target;
        state.cf.auto_gliding = is_auto;
        if (!is_auto) ++state.user_browse_revision;
    }
    if (!is_auto) pause_coverflow_auto(state, 5.5);
}

void step_coverflow(State& state, double dt) {
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.25) : 0.0;
    if (state.cf.pause_remaining > 0.0) {
        state.cf.pause_remaining = std::max(0.0, state.cf.pause_remaining - dt);
    }
    if (state.cf.dragging || state.depth != Depth::albums || state.album_mode != AlbumMode::coverflow) return;
    const int n = static_cast<int>(state.albums.size());
    if (n <= 0) return;

    // After idle pause expires, smoothly return CoverFlow to the currently playing album (legacy panel only)
    if (!state.amber_dashboard && !state.reduced_motion && !state.lyrics_open && !state.favorites_view &&
        state.cf.pause_remaining <= 0.0 && !state.cf.auto_gliding &&
        (!state.playback.album_key.empty() || !state.playback.track_id.empty())) {
        const size_t playing_idx = find_playing_album_index(state);
        if (playing_idx < state.albums.size() && state.cf_visual_index() != static_cast<int>(playing_idx)) {
            double d = n >= 5 ? wrap_delta(static_cast<double>(playing_idx) - state.cf.target, n)
                              : (static_cast<double>(playing_idx) - state.cf.target);
            if (std::abs(d) > 0.01) {
                set_coverflow_target(state, state.cf.target + d, true);
            }
        }
    }

    const double diff = state.cf.target - state.cf.pos;
    if (std::abs(diff) > 0.0005 || std::abs(state.cf.vel) > 0.0005) {
        // Critically damped spring (zeta ~= 1.0): zero overshoot, zero settling wobble/jitter
        const double step_dt = std::clamp(dt, 0.0, 0.05);
        const double stiff = state.cf.auto_gliding ? 96.0 : 165.0;
        const double damp = state.cf.auto_gliding ? 19.6 : 25.6;
        state.cf.vel = (state.cf.vel + diff * stiff * step_dt) * std::exp(-damp * step_dt);
        state.cf.pos += state.cf.vel * step_dt;
    } else {
        state.cf.pos = state.cf.target;
        state.cf.vel = 0.0;
        state.cf.auto_gliding = false;
        if (n >= 5 && std::abs(state.cf.target) > n * 100.0) {
            const double shift = std::trunc(state.cf.target / n) * n;
            state.cf.target -= shift;
            state.cf.pos -= shift;
        }
    }
}

void update_fluid_target(State& state, const std::array<Color, 4>* override_mesh) {
    std::array<Color, 4> source = kDefaultMeshBias;
    bool has_source = false;
    if (override_mesh) {
        source = *override_mesh;
        has_source = true;
    } else {
        const Album* alb = nullptr;
        if (!state.lyrics_open) {
            if (state.depth == Depth::albums) {
                if (state.album_mode == AlbumMode::grid && state.hovered_wall_album >= 0 &&
                    static_cast<size_t>(state.hovered_wall_album) < state.albums.size()) {
                    alb = &state.albums[static_cast<size_t>(state.hovered_wall_album)];
                } else if (state.album_mode == AlbumMode::coverflow) {
                    alb = state.focused_cf_album();
                }
            } else if (state.depth == Depth::tracks) {
                alb = state.detail_album();
            }
        }
        if (!alb) {
            if (const size_t playing_idx = find_playing_album_index(state); playing_idx < state.albums.size()) {
                alb = &state.albums[playing_idx];
            }
        }
        if (!alb && !state.albums.empty()) alb = &state.albums.front();
        if (alb) {
            source = alb->mesh_colors;
            has_source = true;
        }
    }

    const ThemeId active_theme = resolve_active_theme(state);
    const auto& preset = preset_mesh_for(active_theme);
    const float album_mix = has_source ? 0.12f : 0.f;
    for (size_t i = 0; i < 4; ++i) {
        Color subtle = active_theme == ThemeId::silver_fog
                           ? boost_vibrance(source[i], 0.45f, 0.78f, 0.92f)
                           : boost_vibrance(source[i], 0.65f, 0.14f, 0.42f);
        state.fluid.target[i] = lerp_color(preset[i], subtle, album_mix);
        state.fluid.target[i].a = 1.f;
    }
}

namespace {

inline float srgb_to_linear_ch(float c) {
    c = std::clamp(c, 0.f, 1.f);
    return c <= 0.04045f ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float linear_to_srgb_ch(float c) {
    c = std::clamp(c, 0.f, 1.f);
    return c <= 0.0031308f ? (12.92f * c) : (1.055f * std::pow(c, 1.f / 2.4f) - 0.055f);
}

inline void oklab_to_linear_rgb(Oklab lab, float& r, float& g, float& b) {
    const float l_ = lab.L + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
    const float m_ = lab.L - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
    const float s_ = lab.L - 0.0894841775f * lab.a - 1.2914855480f * lab.b;
    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;
    r = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

inline bool in_srgb_gamut(float r, float g, float b) {
    constexpr float eps = 1e-4f;
    return r >= -eps && r <= 1.f + eps && g >= -eps && g <= 1.f + eps && b >= -eps && b <= 1.f + eps;
}

inline float wrap_rad(float rad) {
    constexpr float kTwoPi = 6.28318530718f;
    rad = std::fmod(rad, kTwoPi);
    return rad < 0.f ? (rad + kTwoPi) : rad;
}

inline float hue_rad_dist(float a, float b) {
    constexpr float kPi = 3.14159265359f;
    constexpr float kTwoPi = 6.28318530718f;
    float d = std::abs(wrap_rad(a) - wrap_rad(b));
    return d > kPi ? (kTwoPi - d) : d;
}

} // namespace

Oklab srgb_to_oklab(Color c) {
    const float r = srgb_to_linear_ch(c.r);
    const float g = srgb_to_linear_ch(c.g);
    const float b = srgb_to_linear_ch(c.b);
    const float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    const float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    const float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;
    const float l_ = std::cbrtf(std::max(0.f, l));
    const float m_ = std::cbrtf(std::max(0.f, m));
    const float s_ = std::cbrtf(std::max(0.f, s));
    return {
        0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
        1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
        0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_,
    };
}

Color oklab_to_srgb(Oklab lab, float alpha) {
    lab.L = std::clamp(lab.L, 0.f, 1.f);
    float r = 0.f, g = 0.f, b = 0.f;
    oklab_to_linear_rgb(lab, r, g, b);
    if (!in_srgb_gamut(r, g, b)) {
        const float C = std::hypot(lab.a, lab.b);
        if (C > 1e-6f) {
            const float ca = lab.a / C;
            const float cb = lab.b / C;
            float lo = 0.f, hi = C;
            for (int it = 0; it < 10; ++it) {
                const float mid = (lo + hi) * 0.5f;
                oklab_to_linear_rgb({lab.L, ca * mid, cb * mid}, r, g, b);
                if (in_srgb_gamut(r, g, b)) lo = mid;
                else hi = mid;
            }
            oklab_to_linear_rgb({lab.L, ca * lo, cb * lo}, r, g, b);
        }
    }
    return {linear_to_srgb_ch(r), linear_to_srgb_ch(g), linear_to_srgb_ch(b), alpha};
}

Oklch srgb_to_oklch(Color c) {
    const Oklab lab = srgb_to_oklab(c);
    const float C = std::hypot(lab.a, lab.b);
    const float h = C > 1e-6f ? wrap_rad(std::atan2(lab.b, lab.a)) : 0.f;
    return {lab.L, C, h};
}

Color oklch_to_srgb(float L, float C, float h_rad, float alpha) {
    L = std::clamp(L, 0.f, 1.f);
    C = std::max(0.f, C);
    return oklab_to_srgb({L, C * std::cos(h_rad), C * std::sin(h_rad)}, alpha);
}

Color lerp_oklab(Color a, Color b, float t) {
    if (!std::isfinite(t) || t <= 0.f) return a;
    if (t >= 1.f) return b;
    const Oklab la = srgb_to_oklab(a);
    const Oklab lb = srgb_to_oklab(b);
    const float ca = std::hypot(la.a, la.b);
    const float cb = std::hypot(lb.a, lb.b);
    const float alpha = a.a + (b.a - a.a) * t;
    // When both endpoints are chromatic, interpolate along the shortest OKLCH hue arc so complementary switches stay vivid
    if (ca >= 0.025f && cb >= 0.025f) {
        constexpr float kPi = 3.14159265359f;
        constexpr float kTwoPi = 6.28318530718f;
        const float ha = wrap_rad(std::atan2(la.b, la.a));
        const float hb = wrap_rad(std::atan2(lb.b, lb.a));
        float dh = hb - ha;
        if (dh > kPi) dh -= kTwoPi;
        else if (dh < -kPi) dh += kTwoPi;
        const float L = la.L + (lb.L - la.L) * t;
        const float C = ca + (cb - ca) * t;
        const float h = wrap_rad(ha + dh * t);
        return oklch_to_srgb(L, C, h, alpha);
    }
    const Oklab mix{
        la.L + (lb.L - la.L) * t,
        la.a + (lb.a - la.a) * t,
        la.b + (lb.b - la.b) * t,
    };
    return oklab_to_srgb(mix, alpha);
}

void step_fluid_mesh(State& state, double dt) {
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.25) : 0.0;
    if (!state.reduced_motion) {
        state.fluid.clock += dt;
    }
    const float k = state.reduced_motion ? 1.f : 1.f - std::exp(static_cast<float>(-dt * 3.4));
    for (size_t i = 0; i < 4; ++i) {
        const auto& c = state.fluid.current[i];
        if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) || !std::isfinite(c.a)) {
            state.fluid.current[i] = state.fluid.target[i];
        } else {
            state.fluid.current[i] = lerp_oklab(c, state.fluid.target[i], k);
        }
    }
}

std::array<Color, 4> extract_mesh_colors(const Pixels& pixels) {
    if (!pixels.width || !pixels.height || pixels.bgra.size() < size_t(pixels.width) * pixels.height * 4) {
        return kDefaultMeshBias;
    }
    constexpr int kBins = 36; // 10-degree OKLCH perceptual hue bins
    constexpr float kTwoPi = 6.28318530718f;
    struct Bin {
        double L = 0, a = 0, b = 0, C = 0, w = 0;
        double vivid_L = 0, vivid_a = 0, vivid_b = 0, vivid_w = 0;
        double area_w = 0;
    };
    std::array<Bin, kBins> hist{};
    std::array<Bin, kBins> field_hist{};
    std::array<Bin, 4> quads{};
    double neutral_L = 0.0, neutral_w = 0.0;
    const unsigned step_x = std::max(1u, pixels.width / 48u);
    const unsigned step_y = std::max(1u, pixels.height / 48u);
    const unsigned half_x = pixels.width / 2u;
    const unsigned half_y = pixels.height / 2u;
    const unsigned margin_x = pixels.width / 14u;
    const unsigned margin_y = pixels.height / 14u;
    int total_samples = 0;
    int chroma_samples = 0;
    int strong_chroma_samples = 0;
    double sum_C = 0.0;
    double sum_delta = 0.0;

    for (unsigned y = 0; y < pixels.height; y += step_y) {
        for (unsigned x = 0; x < pixels.width; x += step_x) {
            ++total_samples;
            const size_t idx = (size_t(y) * pixels.width + x) * 4;
            const float bf = pixels.bgra[idx] / 255.f;
            const float gf = pixels.bgra[idx + 1] / 255.f;
            const float rf = pixels.bgra[idx + 2] / 255.f;
            const float mx = std::max({rf, gf, bf});
            const float mn = std::min({rf, gf, bf});
            const float delta = mx - mn;
            sum_delta += delta;

            const Oklab lab = srgb_to_oklab({rf, gf, bf, 1.f});
            const float C = std::hypot(lab.a, lab.b);
            sum_C += C;

            const size_t q = (y >= half_y ? 2u : 0u) + (x >= half_x ? 1u : 0u);
            const bool edge = (x < margin_x || x + margin_x >= pixels.width || y < margin_y || y + margin_y >= pixels.height);
            const double spatial_w = edge ? 0.72 : 1.0;
            // Favor clean mid-to-upper tones so near-black shadows don't turn colors into muddy brown
            const double mid_bonus = std::max(0.0, 1.0 - std::abs(double(lab.L) - 0.56) * 1.45);
            const bool vivid_px = (C >= 0.070f && delta >= 0.12f && lab.L >= 0.22f && lab.L <= 0.94f);
            if (vivid_px) ++strong_chroma_samples;

            if (C >= 0.014f && delta >= 0.028f && lab.L >= 0.06f && lab.L <= 0.97f) {
                const float fh = wrap_rad(std::atan2(lab.b, lab.a));
                const int fbin = std::clamp(static_cast<int>(std::floor((fh / kTwoPi) * kBins)) % kBins, 0, kBins - 1);
                auto& fb = field_hist[static_cast<size_t>(fbin)];
                fb.L += lab.L * spatial_w;
                fb.a += lab.a * spatial_w;
                fb.b += lab.b * spatial_w;
                fb.C += C * spatial_w;
                fb.w += spatial_w;
                fb.area_w += spatial_w;
            }
            if (C >= 0.028f && delta >= 0.048f && lab.L >= 0.10f && lab.L <= 0.96f) {
                ++chroma_samples;
                const float h = wrap_rad(std::atan2(lab.b, lab.a));
                const int bin = std::clamp(static_cast<int>(std::floor((h / kTwoPi) * kBins)) % kBins, 0, kBins - 1);
                // Area-respecting perceptual chroma weight: large dominant field beats tiny neon stickers
                const double w = spatial_w * (0.40 + double(C) * 5.2 + double(C * C) * 14.0 + mid_bonus * 0.45);
                auto& hb = hist[static_cast<size_t>(bin)];
                hb.L += lab.L * w;
                hb.a += lab.a * w;
                hb.b += lab.b * w;
                hb.C += C * w;
                hb.w += w;
                hb.area_w += spatial_w;
                if (vivid_px || C >= 0.055f) {
                    const double vw = spatial_w * (0.30 + double(C) * 6.5 + mid_bonus * 0.65);
                    hb.vivid_L += lab.L * vw;
                    hb.vivid_a += lab.a * vw;
                    hb.vivid_b += lab.b * vw;
                    hb.vivid_w += vw;
                }
                auto& qb = quads[q];
                qb.L += lab.L * w;
                qb.a += lab.a * w;
                qb.b += lab.b * w;
                qb.C += C * w;
                qb.w += w;
                qb.area_w += spatial_w;
            } else {
                const double w = spatial_w * (0.20 + mid_bonus * 0.35);
                neutral_L += lab.L * w;
                neutral_w += w;
            }
        }
    }

    // Strict Monochrome / B&W cover protection while still catching iconic dark-field + vivid-subject sleeves
    const double avg_delta = total_samples > 0 ? sum_delta / static_cast<double>(total_samples) : 0.0;
    const double avg_C = total_samples > 0 ? sum_C / static_cast<double>(total_samples) : 0.0;
    const double strong_ratio = total_samples > 0 ? static_cast<double>(strong_chroma_samples) / static_cast<double>(total_samples) : 0.0;
    const double chroma_ratio = total_samples > 0 ? static_cast<double>(chroma_samples) / static_cast<double>(total_samples) : 0.0;
    // Allow minimalist dark sleeves that have >= 2.2% strongly vivid subject pixels (e.g. vermilion moon on obsidian)
    const bool has_vivid_focal = (strong_ratio >= 0.022 && avg_C >= 0.014);
    if (!has_vivid_focal && (strong_ratio < 0.055 || avg_delta < 0.042 || chroma_ratio < 0.075)) {
        const float L = neutral_w > 0.001 ? static_cast<float>(std::clamp(neutral_L / neutral_w, 0.32, 0.82)) : 0.54f;
        const Color base = oklab_to_srgb({L, 0.f, 0.f}, 1.f);
        return {base, base, base, base};
    }

    auto bin_dist = [](int a, int b) {
        int d = std::abs(a - b);
        return std::min(d, kBins - d);
    };
    std::array<double, kBins> smooth_w{};
    double total_chroma_w = 0.0;
    for (int i = 0; i < kBins; ++i) {
        const double p = hist[static_cast<size_t>((i + kBins - 1) % kBins)].w;
        const double c = hist[static_cast<size_t>(i)].w;
        const double n = hist[static_cast<size_t>((i + 1) % kBins)].w;
        smooth_w[static_cast<size_t>(i)] = c + 0.30 * (p + n);
        total_chroma_w += c;
    }

    std::vector<int> peaks;
    peaks.reserve(4);
    for (int pass = 0; pass < 4; ++pass) {
        int best = -1;
        double best_score = 0.0;
        const int min_sep = pass == 0 ? 0 : (pass == 1 ? 4 : 3);
        const double min_w = pass == 0 ? 0.01 : std::max(0.01, total_chroma_w * 0.045);
        for (int i = 0; i < kBins; ++i) {
            if (hist[static_cast<size_t>(i)].w < min_w) continue;
            bool too_close = false;
            for (int p : peaks) {
                if (bin_dist(i, p) < min_sep) { too_close = true; break; }
            }
            if (too_close) continue;
            if (smooth_w[static_cast<size_t>(i)] > best_score) {
                best_score = smooth_w[static_cast<size_t>(i)];
                best = i;
            }
        }
        if (best < 0) break;
        peaks.push_back(best);
    }

    auto color_from_bin = [&](int b) -> Color {
        const auto& c0 = hist[static_cast<size_t>((b + kBins - 1) % kBins)];
        const auto& c1 = hist[static_cast<size_t>(b)];
        const auto& c2 = hist[static_cast<size_t>((b + 1) % kBins)];
        // Prefer clean vivid pixels in the cluster so dark shadows never muddy the extracted representative color
        const double vw = c1.vivid_w + 0.15 * (c0.vivid_w + c2.vivid_w);
        Oklab rep{};
        if (vw > 0.05) {
            rep.L = static_cast<float>((c1.vivid_L + 0.15 * (c0.vivid_L + c2.vivid_L)) / vw);
            rep.a = static_cast<float>((c1.vivid_a + 0.15 * (c0.vivid_a + c2.vivid_a)) / vw);
            rep.b = static_cast<float>((c1.vivid_b + 0.15 * (c0.vivid_b + c2.vivid_b)) / vw);
        } else {
            const double ww = c1.w + 0.15 * (c0.w + c2.w);
            if (ww <= 0.001) return kDefaultMeshBias[0];
            rep.L = static_cast<float>((c1.L + 0.15 * (c0.L + c2.L)) / ww);
            rep.a = static_cast<float>((c1.a + 0.15 * (c0.a + c2.a)) / ww);
            rep.b = static_cast<float>((c1.b + 0.15 * (c0.b + c2.b)) / ww);
        }
        const float C = std::hypot(rep.a, rep.b);
        const float h = C > 1e-6f ? wrap_rad(std::atan2(rep.b, rep.a)) : 0.f;
        const float target_L = std::clamp(rep.L, 0.36f, 0.78f);
        const float target_C = std::min(0.26f, C * 1.12f);
        return oklch_to_srgb(target_L, target_C, h, 1.f);
    };

    auto color_from_quad = [&](size_t q) -> std::pair<bool, Color> {
        const auto& qb = quads[q];
        if (qb.w <= 0.05) return {false, {}};
        const Oklab rep{
            static_cast<float>(qb.L / qb.w),
            static_cast<float>(qb.a / qb.w),
            static_cast<float>(qb.b / qb.w),
        };
        const float C = std::hypot(rep.a, rep.b);
        if (C < 0.026f) return {false, {}};
        const float h = wrap_rad(std::atan2(rep.b, rep.a));
        return {true, oklch_to_srgb(std::clamp(rep.L, 0.34f, 0.78f), std::min(0.24f, C * 1.10f), h, 1.f)};
    };

    std::array<Color, 4> out{};
    if (!peaks.empty()) {
        out[0] = color_from_bin(peaks[0]);
        if (peaks.size() >= 2) {
            out[1] = color_from_bin(peaks[1]);
        } else {
            // Check moody dark/pastel ambient field (e.g. midnight-indigo sky behind a bright red focal sun)
            int best_field = -1;
            double best_field_area = static_cast<double>(total_samples) * 0.08;
            for (int i = 0; i < kBins; ++i) {
                if (bin_dist(i, peaks[0]) < 5) continue;
                const double fa = field_hist[static_cast<size_t>(i)].area_w
                    + 0.35 * (field_hist[static_cast<size_t>((i + kBins - 1) % kBins)].area_w
                            + field_hist[static_cast<size_t>((i + 1) % kBins)].area_w);
                if (fa > best_field_area) {
                    best_field_area = fa;
                    best_field = i;
                }
            }
            if (best_field >= 0) {
                const auto& f0 = field_hist[static_cast<size_t>((best_field + kBins - 1) % kBins)];
                const auto& f1 = field_hist[static_cast<size_t>(best_field)];
                const auto& f2 = field_hist[static_cast<size_t>((best_field + 1) % kBins)];
                const double fw = f1.w + 0.25 * (f0.w + f2.w);
                if (fw > 0.01) {
                    const float ra = static_cast<float>((f1.a + 0.25 * (f0.a + f2.a)) / fw);
                    const float rb = static_cast<float>((f1.b + 0.25 * (f0.b + f2.b)) / fw);
                    const float rL = static_cast<float>((f1.L + 0.25 * (f0.L + f2.L)) / fw);
                    const float rC = std::hypot(ra, rb);
                    const float rh = rC > 1e-6f ? wrap_rad(std::atan2(rb, ra)) : 0.f;
                    out[1] = oklch_to_srgb(std::clamp(rL, 0.36f, 0.76f), std::clamp(rC * 2.4f, 0.085f, 0.165f), rh, 1.f);
                } else {
                    out[1] = out[0];
                }
            } else {
                // Single-hue cover: mine genuine spatial contrast from cover quadrants before duplicating
                Color best_q = out[0];
                float best_diff = 0.f;
                const Oklch p0 = srgb_to_oklch(out[0]);
                for (size_t q = 0; q < 4; ++q) {
                    auto [ok, qc] = color_from_quad(q);
                    if (!ok) continue;
                    const Oklch ql = srgb_to_oklch(qc);
                    const float d = hue_rad_dist(ql.h, p0.h) * 0.45f + std::abs(ql.L - p0.L) + std::abs(ql.C - p0.C);
                    if (d > best_diff) {
                        best_diff = d;
                        best_q = qc;
                    }
                }
                out[1] = best_q;
            }
        }
        if (peaks.size() >= 3) {
            out[2] = color_from_bin(peaks[2]);
        } else {
            auto [ok2, q2] = color_from_quad(1);
            out[2] = ok2 ? q2 : out[1];
        }
        if (peaks.size() >= 4) {
            out[3] = color_from_bin(peaks[3]);
        } else {
            auto [ok3, q3] = color_from_quad(2);
            out[3] = ok3 ? q3 : (peaks.size() >= 2 ? out[1] : out[0]);
        }
    } else {
        for (size_t i = 0; i < 4; ++i) {
            auto [ok, qc] = color_from_quad(i);
            if (ok) {
                out[i] = qc;
            } else if (neutral_w > 0.001) {
                const float L = static_cast<float>(std::clamp(neutral_L / neutral_w, 0.30, 0.82));
                out[i] = oklab_to_srgb({L, 0.f, 0.f}, 1.f);
            } else {
                out[i] = kDefaultMeshBias[i];
            }
        }
    }
    return out;
}

Color derive_dynamic_accent(const std::array<Color, 4>& mesh, bool light) {
    constexpr float kRankW[4] = {1.00f, 0.68f, 0.44f, 0.30f};
    float best_score = -1.f;
    Oklch best{};
    for (size_t i = 0; i < 4; ++i) {
        const Oklch lch = srgb_to_oklch(mesh[i]);
        const float score = kRankW[i] * std::min(lch.C, 0.22f) * (0.55f + (1.f - std::abs(lch.L - 0.58f)));
        if (score > best_score) {
            best_score = score;
            best = lch;
        }
    }
    if (best.C < 0.030f) {
        return light ? rgba(0x52, 0x4b, 0x42) : rgba(0xdc, 0xd8, 0xd0);
    }
    if (light) {
        // Perceptually uniform editorial jewel ink on light alabaster canvas (guaranteed crisp contrast across every hue)
        const float target_C = std::clamp(best.C * 0.98f, 0.095f, 0.160f);
        return oklch_to_srgb(0.49f, target_C, best.h, 1.f);
    }
    // Perceptually uniform luminous jewel accent on smoked darkroom canvas (no neon yellow/green, no sunken blue/purple)
    const float target_C = std::clamp(best.C * 1.04f, 0.095f, 0.165f);
    return oklch_to_srgb(0.76f, target_C, best.h, 1.f);
}

void populate_palette_tokens(ThemePalette& p) {
    p.ring_hairline = with_alpha(p.ink_primary, p.light ? 0.072f : 0.068f);
    p.ring_strong = with_alpha(p.ink_primary, p.light ? 0.15f : 0.14f);
    p.row_hover = with_alpha(p.ink_primary, p.light ? 0.042f : 0.052f);
    p.btn_tint = with_alpha(p.ink_primary, p.light ? 0.042f : 0.052f);
    p.btn_tint_hover = with_alpha(p.ink_primary, p.light ? 0.082f : 0.105f);
    p.accent_soft = with_alpha(p.accent, p.light ? 0.075f : 0.11f);
    p.row_active = with_alpha(p.accent, p.light ? 0.068f : 0.095f);
    p.hires_bg = with_alpha(p.accent, p.light ? 0.065f : 0.10f);
    p.hires_ink = p.light ? p.accent : p.accent_bright;
    p.hires_ring = with_alpha(p.accent, p.light ? 0.16f : 0.20f);
    p.veil_center = with_alpha(p.bg_canvas, p.light ? 0.52f : 0.48f);
    p.veil_edge = with_alpha(p.bg_canvas, p.light ? 0.90f : 0.88f);
    p.lyric_sweep_hi = p.light ? p.ink_primary : with_alpha(rgba(0xee, 0xea, 0xe4), 0.95f);
    p.lyric_sweep_lo = with_alpha(p.ink_primary, 0.48f);
    if (p.light) {
        p.glass_rim_mid = with_alpha(p.ink_primary, 0.095f);
        p.glass_rim_lo = with_alpha(p.ink_primary, 0.055f);
    } else {
        p.glass_sheen_lo = with_alpha(p.accent, 0.05f);
    }

    p.chip_bg = p.light ? with_alpha(p.surface_base, 0.68f) : with_alpha(p.ink_primary, 0.055f);
    p.chip_bg_hover = p.light ? with_alpha(p.surface_base, 0.90f) : with_alpha(p.ink_primary, 0.12f);
    p.chip_border = with_alpha(p.ink_primary, p.light ? 0.075f : 0.10f);
    p.chip_border_hover = with_alpha(p.ink_primary, p.light ? 0.12f : 0.15f);
    p.divider_subtle = with_alpha(p.ink_primary, p.light ? 0.065f : 0.06f);
    p.panel_scrim = with_alpha(p.sidebar_tint, p.light ? 0.20f : 0.22f);
    p.active_pill_bg = with_alpha(p.accent, p.light ? 0.072f : 0.10f);
    p.active_pill_border = with_alpha(p.accent, p.light ? 0.18f : 0.22f);
    p.specular_edge = p.light ? with_alpha(p.surface_base, 0.78f) : with_alpha(p.ink_primary, 0.12f);
    p.focus_ring = with_alpha(p.accent, p.light ? 0.88f : 0.85f);

    p.lyric_near_alpha = 0.72f;
    p.lyric_mid_alpha = 0.54f;
    p.lyric_far_alpha = 0.26f;
    p.lyric_trans_near_alpha = 0.54f;
    p.lyric_trans_far_alpha = 0.34f;

    p.viz_hi_alpha = 0.80f;
    p.viz_mid_alpha = 0.62f;
    p.viz_lo_alpha = 0.24f;

    p.shadow_sm_alpha = p.light ? 0.06f : 0.24f;
    p.shadow_md_alpha = p.light ? 0.10f : 0.34f;
    p.shadow_lg_alpha = p.light ? 0.14f : 0.44f;
}

void apply_cover_harmony(ThemePalette& p, const std::array<Color, 4>& mesh) {
    constexpr float kRankW[4] = {1.00f, 0.68f, 0.44f, 0.30f};
    float best_score = -1.f;
    Oklch best{};
    for (size_t i = 0; i < 4; ++i) {
        const Oklch lch = srgb_to_oklch(mesh[i]);
        const float score = kRankW[i] * std::min(lch.C, 0.22f) * (0.55f + (1.f - std::abs(lch.L - 0.58f)));
        if (score > best_score) {
            best_score = score;
            best = lch;
        }
    }
    const bool colorful = best.C >= 0.030f;
    const float h = colorful ? best.h : 1.28f; // neutral warm-stone fallback angle when monochrome
    const float src_C = colorful ? best.C : 0.f;

    // Perceptually uniform OKLCH accent & highlight across all hues (luminous atmospheric richness across light and dark)
    if (!colorful) {
        p.accent = p.light ? rgba(0x4a, 0x45, 0x3e) : rgba(0xe0, 0xce, 0xb8);
        p.accent_bright = p.light ? rgba(0x36, 0x32, 0x2c) : rgba(0xf6, 0xec, 0xde);
    } else if (p.light) {
        const bool green_band = (h >= 1.80f && h <= 3.18f);
        const float h_light = (h >= 1.80f && h <= 2.85f) ? (2.66f + (h - 1.80f) * 0.28f) : h;
        const float acc_C = green_band
            ? std::clamp(src_C * 0.94f, 0.095f, 0.135f)
            : std::clamp(src_C * 1.08f, 0.108f, 0.172f);
        p.accent = oklch_to_srgb(0.465f, acc_C, h_light, 1.f);
        p.accent_bright = oklch_to_srgb(0.595f, std::min(0.185f, acc_C * 1.08f), h_light, 1.f);
    } else {
        // Refine harsh yellow-green hues gently toward gamut-safe translucent mint-emerald for dark-mode glass & spectrum polish
        const bool green_band = (h >= 1.80f && h <= 3.18f);
        const float h_dark = (h >= 1.80f && h <= 2.85f) ? (2.68f + (h - 1.80f) * 0.28f) : h;
        const float acc_C = green_band
            ? std::clamp(src_C * 0.86f, 0.088f, 0.116f)
            : std::clamp(src_C * 1.10f, 0.108f, 0.168f);
        p.accent = oklch_to_srgb(0.765f, acc_C, h_dark, 1.f);
        p.accent_bright = oklch_to_srgb(0.870f, std::clamp(acc_C * 0.88f, 0.088f, 0.145f), h_dark, 1.f);
    }

    if (p.light) {
        // Airy luminous porcelain-alabaster daylight skeleton with crisp cool-neutral clarity & cover-tinted jewel controls
        const float nh = 4.52f;
        const float h_play = (h >= 1.80f && h <= 2.85f) ? (2.66f + (h - 1.80f) * 0.28f) : h;
        const float play_C = colorful ? std::clamp(src_C * 0.42f, 0.024f, 0.058f) : 0.010f;
        p.bg_canvas = lerp_oklab(oklch_to_srgb(0.968f, 0.003f, nh, 1.f),
            oklch_to_srgb(0.964f, 0.007f, h_play, 1.f), colorful ? 0.18f : 0.f);
        p.surface_base = oklch_to_srgb(0.992f, 0.002f, nh, 1.f);
        p.ink_primary = oklch_to_srgb(0.255f, 0.007f, nh, 1.f);
        p.ink_secondary = oklch_to_srgb(0.430f, 0.007f, nh, 1.f);
        p.ink_muted = oklch_to_srgb(0.545f, 0.006f, nh, 1.f);
        p.play_bg_top = oklch_to_srgb(0.245f, play_C, colorful ? h_play : nh, 1.f);
        p.play_bg_bot = oklch_to_srgb(0.172f, play_C * 0.85f, colorful ? h_play : nh, 1.f);
        p.play_ink = rgba(0xff, 0xff, 0xff, 1.f);
        p.dock_tint = with_alpha(rgba(0xff, 0xff, 0xff), 0.80f);
        p.sidebar_tint = with_alpha(p.bg_canvas, 0.72f);
        p.pop_tint = with_alpha(rgba(0xff, 0xff, 0xff), 0.94f);
        p.drawer_tint = with_alpha(rgba(0xfd, 0xfe, 0xff), 0.97f);
    } else {
        // Deep sapphire-obsidian atmospheric stage skeleton infused with cover hue
        const float nh = 4.62f;
        p.bg_canvas = lerp_oklab(oklch_to_srgb(0.095f, 0.016f, nh, 1.f),
            oklch_to_srgb(0.105f, 0.028f, h, 1.f), colorful ? 0.44f : 0.12f);
        p.surface_base = lerp_oklab(oklch_to_srgb(0.155f, 0.014f, nh, 1.f),
            oklch_to_srgb(0.162f, 0.024f, h, 1.f), colorful ? 0.34f : 0.10f);
        p.ink_primary = oklch_to_srgb(0.985f, 0.004f, nh, 1.f);
        p.ink_secondary = oklch_to_srgb(0.895f, 0.006f, nh, 1.f);
        p.ink_muted = oklch_to_srgb(0.785f, 0.007f, nh, 1.f);
        p.play_bg_top = rgba(0xf9, 0xfa, 0xfd, 1.f);
        p.play_bg_bot = rgba(0xe8, 0xea, 0xf1, 1.f);
        p.play_ink = rgba(0x11, 0x13, 0x18, 1.f);
        p.dock_tint = with_alpha(rgba(0x14, 0x16, 0x20), 0.72f);
        p.sidebar_tint = with_alpha(p.bg_canvas, 0.74f);
        p.pop_tint = with_alpha(rgba(0x16, 0x18, 0x24), 0.90f);
        p.drawer_tint = with_alpha(rgba(0x14, 0x16, 0x22), 0.95f);
    }

    // WCAG 2.1 perceptual contrast guard: guarantees readable accent & ink across extreme covers (neon yellow/cyan/blue, pure white/black)
    auto rel_lum = [](Color c) -> float {
        return 0.2126f * srgb_to_linear_ch(c.r) +
               0.7152f * srgb_to_linear_ch(c.g) +
               0.0722f * srgb_to_linear_ch(c.b);
    };
    auto contrast_ratio = [&](Color a, Color b) -> float {
        const float la = rel_lum(a);
        const float lb = rel_lum(b);
        return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
    };
    auto over_bg = [](Color fg, Color bg) -> Color {
        const float a = std::clamp(fg.a, 0.f, 1.f);
        return {fg.r * a + bg.r * (1.f - a), fg.g * a + bg.g * (1.f - a), fg.b * a + bg.b * (1.f - a), 1.f};
    };
    const Color dock_comp = over_bg(p.dock_tint, p.bg_canvas);
    const Color pop_comp = over_bg(p.pop_tint, p.bg_canvas);
    auto min_surface_contrast = [&](Color fg) -> float {
        return std::min({
            contrast_ratio(fg, p.bg_canvas),
            contrast_ratio(fg, p.surface_base),
            contrast_ratio(fg, dock_comp),
            contrast_ratio(fg, pop_comp),
        });
    };
    auto enforce_contrast = [&](Color& c, float min_ratio) {
        if (min_surface_contrast(c) >= min_ratio) return;
        const Oklch base = srgb_to_oklch(c);
        if (p.light) {
            float lo = 0.08f, hi = base.L;
            Color best = oklch_to_srgb(lo, base.C, base.h, c.a);
            for (int it = 0; it < 10; ++it) {
                const float mid = (lo + hi) * 0.5f;
                const Color cand = oklch_to_srgb(mid, base.C, base.h, c.a);
                if (min_surface_contrast(cand) >= min_ratio) {
                    best = cand;
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            c = best;
        } else {
            float lo = base.L, hi = 0.96f;
            Color best = oklch_to_srgb(hi, base.C, base.h, c.a);
            for (int it = 0; it < 10; ++it) {
                const float mid = (lo + hi) * 0.5f;
                const Color cand = oklch_to_srgb(mid, base.C, base.h, c.a);
                if (min_surface_contrast(cand) >= min_ratio) {
                    best = cand;
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            c = best;
        }
    };
    enforce_contrast(p.accent, 4.75f);
    if (!p.light) enforce_contrast(p.accent_bright, 5.20f);
    enforce_contrast(p.ink_muted, p.light ? 4.55f : 5.50f);
    enforce_contrast(p.ink_secondary, p.light ? 6.20f : 7.20f);
    enforce_contrast(p.ink_primary, p.light ? 10.0f : 10.5f);

    populate_palette_tokens(p);
}

ThemePalette resolve_theme_palette(const State& state) {
    ThemePalette p{};
    const ThemeId active_theme = resolve_active_theme(state);
    const Album* color_alb = nullptr;
    if (const size_t playing_idx = find_playing_album_index(state); playing_idx < state.albums.size()) {
        if (state.albums[playing_idx].has_custom_mesh) {
            color_alb = &state.albums[playing_idx];
        }
    }
    if (active_theme == ThemeId::silver_fog) {
        p.light = true;
        p.bg_canvas = rgba(0xf8, 0xf8, 0xfa);
        p.surface_base = rgba(0xff, 0xff, 0xff);
        p.ink_primary = rgba(0x23, 0x25, 0x2c, 1.f);
        p.ink_secondary = rgba(0x52, 0x55, 0x60, 1.f);
        p.ink_muted = rgba(0x70, 0x74, 0x80, 1.f);
        p.accent = rgba(0xc0, 0x73, 0x16, 1.f);
        p.accent_bright = rgba(0xdc, 0x8b, 0x24, 1.f);
        p.heart = rgba(0xd6, 0x45, 0x45, 1.f);
        p.play_bg_top = rgba(0x24, 0x24, 0x28, 1.f);
        p.play_bg_bot = rgba(0x12, 0x12, 0x15, 1.f);
        p.play_ink = rgba(0xff, 0xff, 0xff, 1.f);
        p.dock_tint = rgba(0xff, 0xff, 0xff, 0.78f);
        p.pop_tint = rgba(0xff, 0xff, 0xff, 0.96f);
        p.sidebar_tint = rgba(0xf3, 0xf3, 0xf6, 0.82f);
        p.drawer_tint = rgba(0xff, 0xff, 0xff, 0.98f);
        p.glass_sheen_hi = rgba(0xff, 0xff, 0xff, 0.74f);
        p.glass_sheen_lo = rgba(0xff, 0xff, 0xff, 0.06f);
        p.glass_rim_hi = rgba(0xff, 0xff, 0xff, 0.98f);
        p.fluid_alpha = 0.36f;
        p.fluid_lyrics_alpha = 0.54f;
        if (color_alb) apply_cover_harmony(p, color_alb->mesh_colors);
        else populate_palette_tokens(p);
        return p;
    }

    p.light = false;
    p.bg_canvas = rgba(0x09, 0x09, 0x0b);
    p.surface_base = rgba(0x14, 0x14, 0x18);
    p.ink_primary = rgba(0xf9, 0xf8, 0xf6, 1.f);
    p.ink_secondary = rgba(0xd4, 0xd2, 0xce, 1.f);
    p.ink_muted = rgba(0xaa, 0xa7, 0xa2, 1.f);
    p.accent = rgba(0xe8, 0xaa, 0x4c, 1.f);
    p.accent_bright = rgba(0xf8, 0xcc, 0x7c, 1.f);
    p.heart = rgba(0xe8, 0x5d, 0x5d, 1.f);
    p.play_bg_top = rgba(0xfd, 0xfb, 0xf8, 1.f);
    p.play_bg_bot = rgba(0xea, 0xe5, 0xdc, 1.f);
    p.play_ink = rgba(0x0d, 0x0d, 0x0f, 1.f);
    p.dock_tint = rgba(0x12, 0x12, 0x16, 0.72f);
    p.pop_tint = rgba(0x19, 0x19, 0x1e, 0.94f);
    p.sidebar_tint = rgba(0x0d, 0x0d, 0x10, 0.80f);
    p.drawer_tint = rgba(0x15, 0x15, 0x19, 0.98f);
    p.glass_sheen_hi = rgba(0xff, 0xf8, 0xee, 0.12f);
    p.glass_rim_hi = rgba(0xff, 0xf8, 0xee, 0.44f);
    p.glass_rim_mid = rgba(0xff, 0xf8, 0xee, 0.08f);
    p.glass_rim_lo = rgba(0xff, 0xf8, 0xee, 0.18f);
    p.fluid_alpha = 0.28f;
    p.fluid_lyrics_alpha = 0.62f;
    if (color_alb) apply_cover_harmony(p, color_alb->mesh_colors);
    else populate_palette_tokens(p);
    return p;
}

std::wstring decode_text_bytes(std::string_view bytes) {
    if (bytes.empty()) return {};
    if (bytes.size() >= 4) {
        const uint8_t b0 = static_cast<uint8_t>(bytes[0]);
        const uint8_t b1 = static_cast<uint8_t>(bytes[1]);
        const uint8_t b2 = static_cast<uint8_t>(bytes[2]);
        const uint8_t b3 = static_cast<uint8_t>(bytes[3]);
        const bool utf32_le = (b0 == 0xFF && b1 == 0xFE && b2 == 0x00 && b3 == 0x00);
        const bool utf32_be = (b0 == 0x00 && b1 == 0x00 && b2 == 0xFE && b3 == 0xFF);
        if (utf32_le || utf32_be) {
            std::wstring out;
            out.reserve((bytes.size() - 4) / 4);
            for (size_t i = 4; i + 3 < bytes.size(); i += 4) {
                const uint32_t c0 = static_cast<uint8_t>(bytes[i]);
                const uint32_t c1 = static_cast<uint8_t>(bytes[i + 1]);
                const uint32_t c2 = static_cast<uint8_t>(bytes[i + 2]);
                const uint32_t c3 = static_cast<uint8_t>(bytes[i + 3]);
                const uint32_t cp = utf32_le
                    ? (c0 | (c1 << 8) | (c2 << 16) | (c3 << 24))
                    : ((c0 << 24) | (c1 << 16) | (c2 << 8) | c3);
                if (cp <= 0xFFFFu) {
                    if (cp < 0xD800u || cp > 0xDFFFu) out.push_back(static_cast<wchar_t>(cp));
                } else if (cp <= 0x10FFFFu) {
                    const uint32_t u = cp - 0x10000u;
                    out.push_back(static_cast<wchar_t>(0xD800u + (u >> 10)));
                    out.push_back(static_cast<wchar_t>(0xDC00u + (u & 0x3FFu)));
                }
            }
            return out;
        }
    }
    if (bytes.size() >= 2) {
        const uint8_t b0 = static_cast<uint8_t>(bytes[0]);
        const uint8_t b1 = static_cast<uint8_t>(bytes[1]);
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
            const bool le = (b0 == 0xFF);
            std::wstring out;
            out.reserve((bytes.size() - 2) / 2);
            for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
                uint8_t lo = static_cast<uint8_t>(bytes[i]);
                uint8_t hi = static_cast<uint8_t>(bytes[i + 1]);
                out.push_back(static_cast<wchar_t>(le ? (lo | (hi << 8)) : ((lo << 8) | hi)));
            }
            return out;
        }
    }
    bool had_utf8_bom = false;
    if (bytes.size() >= 3 && static_cast<uint8_t>(bytes[0]) == 0xEF &&
        static_cast<uint8_t>(bytes[1]) == 0xBB && static_cast<uint8_t>(bytes[2]) == 0xBF) {
        bytes.remove_prefix(3);
        had_utf8_bom = true;
    }
    if (bytes.empty() || bytes.size() > static_cast<size_t>(INT_MAX)) return {};
#ifdef _WIN32
    auto convert = [&](UINT cp, DWORD flags) -> std::wstring {
        int len = MultiByteToWideChar(cp, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        if (len <= 0) return {};
        std::wstring out(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(cp, flags, bytes.data(), static_cast<int>(bytes.size()), out.data(), len);
        return out;
    };
    if (auto u8 = convert(CP_UTF8, MB_ERR_INVALID_CHARS); !u8.empty()) return u8;
    if (had_utf8_bom) return convert(CP_UTF8, 0);
    if (auto gb = convert(54936, MB_ERR_INVALID_CHARS); !gb.empty()) return gb;
    if (auto gbk = convert(936, MB_ERR_INVALID_CHARS); !gbk.empty()) return gbk;
    if (auto acp = convert(CP_ACP, MB_ERR_INVALID_CHARS); !acp.empty()) return acp;
    return convert(CP_ACP, 0);
#else
    return std::wstring(bytes.begin(), bytes.end());
#endif
}

namespace {

std::wstring parse_inline_timestamps(std::wstring_view text, double base_time, double offset_sec,
                                     std::vector<LyricWord>& out_words, double* out_end_time = nullptr) {
    out_words.clear();
    if (out_end_time) *out_end_time = -1.0;
    std::wstring raw;
    raw.reserve(text.size());
    struct RawSpan {
        double time;
        size_t start;
        size_t length;
    };
    std::vector<RawSpan> spans;
    bool had_inline = false;
    double cur_time = base_time;
    size_t cur_start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'<') {
            size_t close = text.find(L'>', i + 1);
            if (close != std::wstring_view::npos && close - i <= 14) {
                double ts = 0.0;
                if (parse_lrc_timestamp(text.substr(i + 1, close - i - 1), ts)) {
                    if (raw.size() > cur_start) {
                        spans.push_back({cur_time, cur_start, raw.size() - cur_start});
                    }
                    had_inline = true;
                    cur_time = std::max(0.0, ts + offset_sec);
                    cur_start = raw.size();
                    i = close;
                    continue;
                }
            }
        }
        raw.push_back(text[i]);
    }
    size_t lead = 0;
    while (lead < raw.size() && std::iswspace(raw[lead])) ++lead;
    size_t tail = raw.size();
    while (tail > lead && std::iswspace(raw[tail - 1])) --tail;
    if (had_inline) {
        if (tail > cur_start) {
            spans.push_back({cur_time, cur_start, tail - cur_start});
        } else if (out_end_time && !spans.empty() && cur_time > spans.back().time) {
            *out_end_time = cur_time;
        }
    }
    std::wstring trimmed = raw.substr(lead, tail - lead);
    if (had_inline && !trimmed.empty()) {
        for (const auto& s : spans) {
            const size_t s0 = std::max(s.start, lead);
            const size_t s1 = std::min(s.start + s.length, tail);
            if (s1 > s0) {
                out_words.push_back({s.time, static_cast<uint32_t>(s0 - lead), static_cast<uint32_t>(s1 - s0)});
            }
        }
        std::stable_sort(out_words.begin(), out_words.end(), [](const LyricWord& a, const LyricWord& b) {
            return a.time < b.time;
        });
    }
    return trimmed;
}

} // namespace

float volume_to_db(float linear) {
    if (!std::isfinite(linear)) return -100.f;
    const float v = std::clamp(linear, 0.f, 1.f);
    if (v <= 0.0001f) return -100.f;
    if (v >= 0.9999f) return 0.f;
    return -100.f * std::pow(1.f - v, 2.2f);
}

float db_to_volume(float db) {
    if (!std::isfinite(db) || db <= -99.9f) return 0.f;
    if (db >= 0.f) return 1.f;
    return std::clamp(1.f - std::pow(-db / 100.f, 1.f / 2.2f), 0.f, 1.f);
}

namespace {
bool is_known_lrc_meta_tag(std::wstring_view tag) {
    const size_t colon = tag.find(L':');
    if (colon == std::wstring_view::npos || colon == 0) return false;
    const std::wstring key = lower_copy(tag.substr(0, colon));
    return key == L"ti" || key == L"ar" || key == L"al" || key == L"by" || key == L"au" ||
           key == L"lr" || key == L"re" || key == L"ve" || key == L"length" || key == L"offset" ||
           key == L"id" || key == L"hash" || key == L"sign" || key == L"qq" || key == L"total" ||
           key == L"kana" || key == L"tool" || key == L"la" || key == L"language";
}
} // namespace

std::vector<LyricLine> parse_lrc(std::wstring_view text, bool* out_synced) {
    if (!text.empty() && text.front() == L'\xFEFF') text.remove_prefix(1);
    struct RawEntry {
        double time;
        size_t order;
        std::wstring text;
        std::vector<LyricWord> words;
        double end_time = -1.0;
    };
    std::vector<RawEntry> entries;
    std::vector<std::wstring> plain_lines;
    double offset_sec = 0.0;

    // Scan line-leading [offset:xxx] metadata first so offset applies uniformly without crossing lines or clobbering primary offset with a trailing [offset:0]
    auto next_line_break = [&](size_t start, size_t& next_start) -> size_t {
        size_t nl = text.find_first_of(L"\r\n", start);
        if (nl == std::wstring_view::npos) {
            next_start = text.size() + 1;
            return text.size();
        }
        next_start = (text[nl] == L'\r' && nl + 1 < text.size() && text[nl + 1] == L'\n') ? (nl + 2) : (nl + 1);
        return nl;
    };
    {
        bool has_nonzero_offset = false;
        size_t scan_pos = 0;
        while (scan_pos <= text.size()) {
            size_t next_pos = 0;
            const size_t nl = next_line_break(scan_pos, next_pos);
            auto line = text.substr(scan_pos, nl - scan_pos);
            if (!line.empty() && line.front() == L'\xFEFF') line.remove_prefix(1);
            size_t c = 0;
            while (c < line.size() && std::iswspace(line[c])) ++c;
            while (c < line.size() && line[c] == L'[') {
                const size_t close = line.find(L']', c + 1);
                if (close == std::wstring_view::npos) break;
                const auto tag = line.substr(c + 1, close - c - 1);
                double ts = 0.0;
                if (parse_lrc_timestamp(tag, ts)) {
                    c = close + 1;
                    continue;
                }
                if (!is_known_lrc_meta_tag(tag)) break;
                if (tag.size() > 7 && lower_copy(tag.substr(0, 7)) == L"offset:") {
                    std::string ascii;
                    for (wchar_t ch : tag.substr(7)) {
                        if (ch <= 0x7F && !std::isspace(static_cast<unsigned char>(ch))) ascii.push_back(static_cast<char>(ch));
                    }
                    if (ascii.size() > 1 && ascii[0] == '+' && ascii[1] != '-' && ascii[1] != '+') {
                        ascii.erase(ascii.begin());
                    }
                    double parsed_ms = 0.0;
                    const auto res = std::from_chars(ascii.data(), ascii.data() + ascii.size(), parsed_ms);
                    if (!ascii.empty() && res.ec == std::errc{} && res.ptr == ascii.data() + ascii.size() && std::isfinite(parsed_ms)) {
                        const double parsed = std::clamp(parsed_ms / 1000.0, -3600.0, 3600.0);
                        if (parsed != 0.0) {
                            offset_sec = parsed;
                            has_nonzero_offset = true;
                        } else if (!has_nonzero_offset) {
                            offset_sec = 0.0;
                        }
                    }
                }
                c = close + 1;
            }
            if (nl >= text.size()) break;
            scan_pos = next_pos;
        }
    }

    size_t pos = 0;
    size_t order = 0;

    while (pos <= text.size()) {
        size_t next_pos = 0;
        const size_t nl = next_line_break(pos, next_pos);
        auto line = text.substr(pos, nl - pos);
        if (!line.empty() && line.front() == L'\xFEFF') line.remove_prefix(1);

        std::vector<double> stamps;
        size_t cursor = 0;
        while (cursor < line.size() && std::iswspace(line[cursor])) ++cursor;
        bool had_meta_tag = false;
        while (cursor < line.size()) {
            size_t probe = cursor;
            if (!stamps.empty()) {
                while (probe < line.size() && (line[probe] == L' ' || line[probe] == L'\t')) ++probe;
            }
            if (probe >= line.size() || line[probe] != L'[') break;
            size_t close = line.find(L']', probe + 1);
            if (close == std::wstring_view::npos) break;
            auto tag = line.substr(probe + 1, close - probe - 1);
            double ts = 0.0;
            if (parse_lrc_timestamp(tag, ts)) {
                stamps.push_back(ts);
                cursor = close + 1;
            } else if (stamps.empty() && is_known_lrc_meta_tag(tag)) {
                had_meta_tag = true;
                cursor = close + 1;
            } else {
                // Keep non-timestamp brackets (e.g. [Chorus], [Alice]) as part of the lyric body
                break;
            }
        }
        std::vector<LyricWord> words;
        double end_time = -1.0;
        const double first_ts = stamps.empty() ? 0.0 : std::max(0.0, stamps.front() + offset_sec);
        auto body = parse_inline_timestamps(line.substr(cursor), first_ts, offset_sec, words, &end_time);
        if (!stamps.empty() && !body.empty()) {
            for (size_t si = 0; si < stamps.size(); ++si) {
                const double line_time = std::max(0.0, stamps[si] + offset_sec);
                std::vector<LyricWord> entry_words = (si == 0 && stamps.size() == 1) ? words : std::vector<LyricWord>{};
                const double entry_end = (si == 0 && stamps.size() == 1) ? end_time : -1.0;
                entries.push_back({line_time, order++, body, std::move(entry_words), entry_end});
            }
        } else if (!stamps.empty() && body.empty() && !entries.empty()) {
            const double marker = std::max(0.0, stamps.front() + offset_sec);
            if (marker > entries.back().time && (entries.back().end_time < 0.0 || marker < entries.back().end_time)) {
                entries.back().end_time = marker;
            }
        } else if (stamps.empty() && !had_meta_tag && !body.empty()) {
            plain_lines.push_back(body);
        }
        if (nl >= text.size()) break;
        pos = next_pos;
    }

    if (entries.empty()) {
        if (out_synced) *out_synced = false;
        std::vector<LyricLine> unsynced;
        unsynced.reserve(plain_lines.size());
        for (const auto& pl : plain_lines) {
            unsynced.push_back({-1.0, pl, {}, {}});
        }
        return unsynced;
    }

    if (out_synced) *out_synced = true;
    std::stable_sort(entries.begin(), entries.end(), [](const RawEntry& a, const RawEntry& b) {
        if (a.time != b.time) return a.time < b.time;
        return a.order < b.order;
    });

    std::vector<LyricLine> result;
    result.reserve(entries.size());
    size_t idx = 0;
    while (idx < entries.size()) {
        size_t end = idx + 1;
        while (end < entries.size() && std::abs(entries[end].time - entries[idx].time) <= 0.05) {
            ++end;
        }
        const size_t count = end - idx;
        if (count == 1) {
            result.push_back({entries[idx].time, std::move(entries[idx].text), {}, {}, std::move(entries[idx].words), entries[idx].end_time});
        } else if (count <= 3) {
            // Preserve source-file line order within a same-timestamp bilingual/trilingual cluster
            std::vector<size_t> group(count);
            for (size_t k = 0; k < count; ++k) group[k] = idx + k;
            std::sort(group.begin(), group.end(), [&](size_t a, size_t b) {
                return entries[a].order < entries[b].order;
            });
            LyricLine merged;
            merged.time = entries[idx].time;
            merged.orig = std::move(entries[group[0]].text);
            merged.words = std::move(entries[group[0]].words);
            merged.end_time = entries[group[0]].end_time;
            if (count == 2) {
                if (entries[group[1]].text != L"//") {
                    auto has_kana = [](std::wstring_view s) {
                        for (wchar_t ch : s) {
                            if ((ch >= 0x3040 && ch <= 0x309F) || (ch >= 0x30A0 && ch <= 0x30FF)) return true;
                        }
                        return false;
                    };
                    auto is_latin_reading = [](std::wstring_view s) {
                        bool has_alpha = false;
                        for (wchar_t ch : s) {
                            if ((ch >= 0x3040 && ch <= 0x30FF) || (ch >= 0x4E00 && ch <= 0x9FFF) ||
                                (ch >= 0xAC00 && ch <= 0xD7AF)) return false;
                            if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z')) has_alpha = true;
                        }
                        return has_alpha;
                    };
                    if (has_kana(merged.orig) && is_latin_reading(entries[group[1]].text)) {
                        merged.romaji = std::move(entries[group[1]].text);
                    } else {
                        merged.trans = std::move(entries[group[1]].text);
                    }
                }
            } else {
                if (entries[group[1]].text != L"//") merged.romaji = std::move(entries[group[1]].text);
                if (entries[group[2]].text != L"//") merged.trans = std::move(entries[group[2]].text);
            }
            result.push_back(std::move(merged));
        } else {
            // 4+ lines sharing a timestamp (e.g., [00:00.00] credits or clamped offset lines): keep all lines in order
            for (size_t k = idx; k < end; ++k) {
                result.push_back({entries[k].time, std::move(entries[k].text), {}, {}, std::move(entries[k].words), entries[k].end_time});
            }
        }
        idx = end;
    }
    return result;
}

Rect aspect_fill_crop(float src_w, float src_h, float dst_w, float dst_h) {
    if (src_w <= 0.f || src_h <= 0.f || dst_w <= 0.f || dst_h <= 0.f) {
        return {0.f, 0.f, std::max(0.f, src_w), std::max(0.f, src_h)};
    }
    const float src_aspect = src_w / src_h;
    const float dst_aspect = dst_w / dst_h;
    if (std::abs(src_aspect - dst_aspect) < 0.01f) {
        return {0.f, 0.f, src_w, src_h};
    }
    if (src_aspect > dst_aspect) {
        float crop_w = src_h * dst_aspect;
        return {(src_w - crop_w) * 0.5f, 0.f, crop_w, src_h};
    }
    float crop_h = src_w / dst_aspect;
    return {0.f, (src_h - crop_h) * 0.5f, src_w, crop_h};
}

void fit_cover_size(float src_w, float src_h, float max_w, float max_h, float& out_w, float& out_h) {
    if (src_w <= 0.f || src_h <= 0.f) {
        float sq = std::min(max_w, max_h);
        out_w = sq;
        out_h = sq;
        return;
    }
    float sc = std::min(max_w / src_w, max_h / src_h);
    out_w = std::max(1.f, std::round(src_w * sc));
    out_h = std::max(1.f, std::round(src_h * sc));
}

int active_lyric_index(const std::vector<LyricLine>& lines, double elapsed, double& out_sweep, double track_duration) {
    out_sweep = 0.0;
    if (lines.empty()) return -1;
    if (!std::isfinite(elapsed)) elapsed = 0.0;
    if (!std::isfinite(track_duration)) track_duration = 0.0;
    auto next = std::upper_bound(lines.begin(), lines.end(), elapsed,
                                [](double time, const LyricLine& line) { return time < line.time; });
    int active = std::max(0, static_cast<int>(next - lines.begin()) - 1);
    const auto& cur = lines[static_cast<size_t>(active)];
    const double s0 = cur.time;
    const double s1 = static_cast<size_t>(active + 1) < lines.size()
                          ? lines[static_cast<size_t>(active + 1)].time
                          : std::max(track_duration, s0 + 4.0);
    const double line_end = (cur.end_time > s0 && cur.end_time < s1) ? cur.end_time : s1;
    if (cur.words.size() >= 2 && !cur.orig.empty()) {
        const double total_chars = static_cast<double>(cur.orig.size());
        auto wn = std::upper_bound(cur.words.begin(), cur.words.end(), elapsed,
                                   [](double t, const LyricWord& w) { return t < w.time; });
        if (wn == cur.words.begin()) {
            out_sweep = 0.0;
        } else {
            const size_t wi = static_cast<size_t>(wn - cur.words.begin()) - 1;
            const auto& w = cur.words[wi];
            const double w0 = w.time;
            const double w1 = (wi + 1 < cur.words.size()) ? cur.words[wi + 1].time : line_end;
            const double frac = std::clamp((elapsed - w0) / std::max(0.06, w1 - w0), 0.0, 1.0);
            const double chars = static_cast<double>(w.start) + static_cast<double>(w.length) * frac;
            out_sweep = std::clamp(chars / total_chars, 0.0, 1.0);
        }
        return active;
    }
    out_sweep = std::clamp((elapsed - s0) / std::max(0.5, line_end - s0), 0.0, 1.0);
    return active;
}

std::string media_id(std::string_view path, uint32_t subsong) {
    std::string out(path);
    out.push_back('#');
    out += std::to_string(subsong);
    return out;
}

std::wstring format_time(double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0.0) return L"0:00";
    const double clamped = std::min(seconds, 359999.0);
    const int total = std::max(0, static_cast<int>(std::floor(clamped + 0.0001)));
    const int hours = total / 3600;
    const int mins = (total % 3600) / 60;
    const int secs = total % 60;
    wchar_t buf[32]{};
    if (hours > 0) swprintf(buf, 32, L"%d:%02d:%02d", hours, mins, secs);
    else swprintf(buf, 32, L"%d:%02d", mins, secs);
    return buf;
}

std::wstring format_spec(const Track& track) {
    std::wstring codec = uppercase_copy(track.codec);
    if (codec.empty()) codec = L"PCM";
    if (codec.find(L"DSD") != std::wstring::npos) {
        if (track.rate >= 45158400) return L"DSD 1024";
        if (track.rate >= 22579200) return L"DSD 512";
        if (track.rate >= 11289600) return L"DSD 256";
        if (track.rate >= 5644800) return L"DSD 128";
        return L"DSD 64";
    }
    auto format_khz = [](unsigned rate) -> std::wstring {
        wchar_t kb[16]{};
        const unsigned tenths = (rate + 50) / 100;
        if (tenths % 10 == 0) swprintf(kb, 16, L"%u", tenths / 10);
        else swprintf(kb, 16, L"%u.%u", tenths / 10, tenths % 10);
        return kb;
    };
    if (track.bits > 0 && track.rate > 0) {
        return codec + L" " + std::to_wstring(track.bits) + L"/" + format_khz(track.rate);
    }
    if (track.rate > 0) {
        return codec + L" " + format_khz(track.rate);
    }
    return codec;
}

namespace {

bool parse_cn_disc_digit(wchar_t c, unsigned& out) {
    switch (c) {
    case L'一': out = 1; return true;
    case L'二': out = 2; return true;
    case L'三': out = 3; return true;
    case L'四': out = 4; return true;
    case L'五': out = 5; return true;
    case L'六': out = 6; return true;
    case L'七': out = 7; return true;
    case L'八': out = 8; return true;
    case L'九': out = 9; return true;
    default: return false;
    }
}

bool parse_disc_marker_core(std::wstring_view text, unsigned& out_disc, bool allow_loose_num = false);

std::wstring strip_trailing_bracket_notes(std::wstring_view text) {
    std::wstring s = trim_ws(text);
    for (int pass = 0; pass < 3 && s.size() >= 3; ++pass) {
        const wchar_t close = s.back();
        if (close != L')' && close != L']' && close != L'）' && close != L'】') break;
        size_t open_pos = std::wstring::npos;
        for (size_t i = s.size() - 1; i-- > 0;) {
            if ((s[i] == L'(' && close == L')') || (s[i] == L'[' && close == L']') ||
                (s[i] == L'（' && close == L'）') || (s[i] == L'【' && close == L'】')) {
                open_pos = i;
                break;
            }
        }
        if (open_pos == std::wstring::npos || open_pos == 0) break;
        // Keep trailing bracket if it itself is a disc marker (let canonical_album_title parse it)
        std::wstring_view inside = std::wstring_view(s).substr(open_pos + 1, s.size() - open_pos - 2);
        unsigned tmp_disc = 0;
        if (parse_disc_marker_core(inside, tmp_disc, true)) {
            break;
        }
        s = trim_ws(std::wstring_view(s).substr(0, open_pos));
    }
    return s;
}

bool parse_disc_marker_core(std::wstring_view text, unsigned& out_disc, bool allow_loose_num) {
    std::wstring s = lower_copy(trim_ws(text));
    if (s.empty()) return false;
    if (s == L"上" || s == L"上碟" || s == L"上盘" || s == L"a面" || s == L"side a") { out_disc = 1; return true; }
    if (s == L"下" || s == L"下碟" || s == L"下盘" || s == L"b面" || s == L"side b") { out_disc = 2; return true; }
    if (allow_loose_num && s.size() == 1 && s[0] >= L'1' && s[0] <= L'9') {
        out_disc = static_cast<unsigned>(s[0] - L'0');
        return true;
    }

    size_t pos = 0;
    bool chinese_prefix = false;
    bool prefix_word = false;
    if (s.starts_with(L"disc")) { pos = 4; prefix_word = true; }
    else if (s.starts_with(L"disk")) { pos = 4; prefix_word = true; }
    else if (s.starts_with(L"cd")) { pos = 2; prefix_word = true; }
    else if (s.starts_with(L"第")) { pos = 1; chinese_prefix = true; }
    else if (s.size() >= 2 && s[0] == L'd' && std::iswdigit(s[1])) pos = 1;
    else return false;

    while (pos < s.size() && (std::iswspace(s[pos]) || s[pos] == L'.' || s[pos] == L'-' || s[pos] == L'_' || s[pos] == L'#')) ++pos;
    if (pos >= s.size()) return false;

    unsigned num = 0;
    if (is_ascii_digit(s[pos])) {
        size_t digits = 0;
        while (pos < s.size() && is_ascii_digit(s[pos]) && digits < 3) {
            num = num * 10u + static_cast<unsigned>(s[pos] - L'0');
            ++pos;
            ++digits;
        }
        if (pos < s.size() && is_ascii_digit(s[pos])) return false;
    } else if (chinese_prefix && parse_cn_disc_digit(s[pos], num)) {
        ++pos;
    } else if (prefix_word && s[pos] >= L'a' && s[pos] <= L'd' &&
               (pos + 1 == s.size() || !std::iswalpha(s[pos + 1]))) {
        num = static_cast<unsigned>(s[pos] - L'a' + 1);
        ++pos;
    } else {
        return false;
    }
    if (num == 0 || num > 99) return false;

    if (chinese_prefix) {
        while (pos < s.size() && std::iswspace(s[pos])) ++pos;
        if (pos >= s.size() || (s[pos] != L'碟' && s[pos] != L'盘' && s[pos] != L'张')) return false;
        ++pos;
    }

    std::wstring tail = trim_ws(std::wstring_view(s).substr(pos));
    if (tail.empty()) {
        out_disc = num;
        return true;
    }
    // Allow optional "of M" or "/ M" total-disc suffix (e.g. "Disc 1 of 2", "CD 2/2")
    if (tail.starts_with(L"of ") || tail.starts_with(L"/")) {
        size_t tp = tail.starts_with(L"/") ? 1 : 3;
        while (tp < tail.size() && std::iswspace(tail[tp])) ++tp;
        size_t d2 = 0;
        while (tp < tail.size() && is_ascii_digit(tail[tp])) { ++tp; ++d2; }
        if (d2 > 0 && trim_ws(std::wstring_view(tail).substr(tp)).empty()) {
            out_disc = num;
            return true;
        }
    }
    return false;
}

bool is_sep_char(wchar_t c) {
    return std::iswspace(c) || c == L'-' || c == L'_' || c == L',' || c == L'/' ||
           c == L'–' || c == L'—' || c == static_cast<wchar_t>(0x00B7);
}

std::wstring strip_trailing_seps(std::wstring_view s) {
    size_t end = s.size();
    while (end > 0 && is_sep_char(s[end - 1])) --end;
    size_t start = 0;
    while (start < end && std::iswspace(s[start])) ++start;
    return std::wstring(s.substr(start, end - start));
}

bool match_open_close(wchar_t open, wchar_t close) {
    return (open == L'(' && close == L')') ||
           (open == L'[' && close == L']') ||
           (open == L'（' && close == L'）') ||
           (open == L'【' && close == L'】');
}

bool parse_folder_or_stem_disc(std::wstring_view raw, std::wstring& out_clean, unsigned& out_disc,
                               bool allow_bare_trailing_digit = false) {
    out_disc = 0;
    std::wstring trimmed = strip_trailing_bracket_notes(raw);
    if (trimmed.empty()) return false;

    // Exact pure disc name ("CD1", "Disc 2", "第2碟", "第二碟", "CD A") or bare disc folder ("1", "2", "01", "02")
    if (parse_disc_marker_core(trimmed, out_disc, true) ||
        (trimmed.size() == 2 && trimmed[0] == L'0' && trimmed[1] >= L'1' && trimmed[1] <= L'9' &&
         ((out_disc = static_cast<unsigned>(trimmed[1] - L'0')), true))) {
        out_clean.clear();
        return true;
    }

    // Prefix disc name ("CD1 - Bonus", "Disc 2 (Live)")
    std::wstring lo = lower_copy(trimmed);
    if (lo.starts_with(L"cd") || lo.starts_with(L"disc") || lo.starts_with(L"disk")) {
        size_t pos = lo.starts_with(L"cd") ? 2 : 4;
        while (pos < lo.size() && (std::iswspace(lo[pos]) || lo[pos] == L'.' || lo[pos] == L'-' || lo[pos] == L'_')) ++pos;
        if (pos < lo.size() && is_ascii_digit(lo[pos])) {
            unsigned num = 0;
            size_t digits = 0;
            while (pos < lo.size() && is_ascii_digit(lo[pos]) && digits < 3) {
                num = num * 10u + static_cast<unsigned>(lo[pos] - L'0');
                ++pos;
                ++digits;
            }
            if ((pos == lo.size() || !is_ascii_digit(lo[pos])) && num > 0 && num <= 99 &&
                (pos == lo.size() || is_sep_char(lo[pos]) || lo[pos] == L'(' || lo[pos] == L'[')) {
                out_disc = num;
                out_clean.clear();
                return true;
            }
        }
    }

    // Standard canonical album disc suffix (including no-space "很爱很爱你CD2", "(Disc 2)", "[CD 2]", "第2碟")
    unsigned suffix_disc = 0;
    std::wstring clean = canonical_album_title(trimmed, &suffix_disc);
    if (suffix_disc > 0 && !clean.empty()) {
        out_disc = suffix_disc;
        out_clean = std::move(clean);
        return true;
    }

    // Bracketed loose disc index at end of folder/CUE stem: "很爱很爱你(1)" / "很爱很爱你(2)" / "很爱很爱你[2]"
    if (trimmed.size() >= 4) {
        const wchar_t close = trimmed.back();
        if (close == L')' || close == L']' || close == L'）' || close == L'】') {
            for (size_t i = trimmed.size() - 1; i-- > 0;) {
                if (match_open_close(trimmed[i], close)) {
                    unsigned disc = 0;
                    if (parse_disc_marker_core(std::wstring_view(trimmed).substr(i + 1, trimmed.size() - i - 2), disc, true)) {
                        std::wstring base = strip_trailing_seps(std::wstring_view(trimmed).substr(0, i));
                        if (!base.empty()) {
                            out_disc = disc;
                            out_clean = std::move(base);
                            return true;
                        }
                    }
                    break;
                }
            }
        }
    }
    // Trailing separated single disc digit ONLY for multi-track CUE/image stems ("Album_1.cue" / "Album_2.cue"),
    // never for ordinary album folders like "Led Zeppelin 2" or "Symphony No. 9".
    if (allow_bare_trailing_digit && trimmed.size() >= 3 && trimmed.back() >= L'1' && trimmed.back() <= L'9' &&
        is_sep_char(trimmed[trimmed.size() - 2])) {
        std::wstring base = strip_trailing_seps(std::wstring_view(trimmed).substr(0, trimmed.size() - 2));
        if (!base.empty()) {
            out_disc = static_cast<unsigned>(trimmed.back() - L'0');
            out_clean = std::move(base);
            return true;
        }
    }
    return false;
}

std::wstring extract_parent_folder(std::wstring_view p, unsigned* out_disc = nullptr,
                                   unsigned* out_file_disc = nullptr, std::wstring* out_raw_folder = nullptr,
                                   std::wstring* out_file_name = nullptr) {
    if (out_disc) *out_disc = 0;
    if (out_file_disc) *out_file_disc = 0;
    if (out_raw_folder) out_raw_folder->clear();
    if (out_file_name) out_file_name->clear();
    if (p.empty()) return {};
    try {
        std::filesystem::path fpath(p);
        auto parent = fpath.parent_path();
        if (out_raw_folder) *out_raw_folder = lower_copy(parent.wstring());
        if (out_file_name) *out_file_name = lower_copy(fpath.filename().wstring());

        // Inspect filename stem ONLY for multi-track containers/images (subsong > 0, e.g. "CD2.cue", "Disc 2.flac"),
        // never for individual single-track audio files like "02.flac" or "Sonata No. 2.flac".
        if (out_file_disc) {
            std::wstring stem = fpath.stem().wstring();
            std::wstring stem_clean;
            unsigned fd = 0;
            if (parse_folder_or_stem_disc(stem, stem_clean, fd, true) && fd > 0) {
                *out_file_disc = fd;
            }
        }

        std::wstring leaf = parent.filename().wstring();
        std::wstring clean_leaf;
        unsigned folder_disc = 0;
        if (parse_folder_or_stem_disc(leaf, clean_leaf, folder_disc, false) && folder_disc > 0) {
            if (out_disc) *out_disc = folder_disc;
            if (clean_leaf.empty()) {
                return lower_copy(parent.parent_path().wstring());
            }
            return lower_copy((parent.parent_path() / clean_leaf).wstring());
        }
        return lower_copy(parent.wstring());
    } catch (...) {
        return {};
    }
}

} // namespace

std::wstring canonical_album_title(std::wstring_view raw, unsigned* out_disc) {
    if (out_disc) *out_disc = 0;
    std::wstring trimmed = trim_ws(raw);
    if (trimmed.empty()) return {};

    // 1. Check trailing bracketed disc suffix: "(Disc 1)", "[CD 2]", "（Disc 2）", "【第2碟】", "(上)"
    if (trimmed.size() >= 3) {
        const wchar_t close = trimmed.back();
        if (close == L')' || close == L']' || close == L'）' || close == L'】') {
            for (size_t i = trimmed.size() - 1; i-- > 0;) {
                if (match_open_close(trimmed[i], close)) {
                    unsigned disc = 0;
                    if (parse_disc_marker_core(std::wstring_view(trimmed).substr(i + 1, trimmed.size() - i - 2), disc)) {
                        std::wstring base = strip_trailing_seps(std::wstring_view(trimmed).substr(0, i));
                        if (!base.empty()) {
                            if (out_disc) *out_disc = disc;
                            return base;
                        }
                    }
                    break;
                }
            }
        }
    }

    // 2. Check trailing bare disc suffix separated by space / dash / comma / underscore: "Album - Disc 2", "Album CD1"
    for (size_t i = 0; i < trimmed.size(); ++i) {
        if (!is_sep_char(trimmed[i])) continue;
        size_t next = i + 1;
        while (next < trimmed.size() && is_sep_char(trimmed[next])) ++next;
        if (next >= trimmed.size()) break;
        unsigned disc = 0;
        if (parse_disc_marker_core(std::wstring_view(trimmed).substr(next), disc)) {
            std::wstring base = strip_trailing_seps(std::wstring_view(trimmed).substr(0, i));
            if (!base.empty()) {
                if (out_disc) *out_disc = disc;
                return base;
            }
        }
    }

    // 3. Check trailing attached (no-space) disc suffix common in CJK albums/folders:
    //    "很爱很爱你CD1", "很爱很爱你CD2", "很爱很爱你Disc2", "很爱很爱你第2碟", "很爱很爱你第二碟"
    {
        auto ascii_eq = [](std::wstring_view sv, size_t offset, std::wstring_view lit) {
            if (offset + lit.size() > sv.size()) return false;
            for (size_t k = 0; k < lit.size(); ++k) {
                wchar_t c = sv[offset + k];
                if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
                if (c != lit[k]) return false;
            }
            return true;
        };
        const std::wstring_view sv(trimmed);
        for (size_t i = 1; i < sv.size(); ++i) {
            const bool starts_token =
                ascii_eq(sv, i, L"disc") || ascii_eq(sv, i, L"disk") ||
                ascii_eq(sv, i, L"cd") || sv[i] == L'第';
            if (!starts_token) continue;
            // Avoid splitting inside an ASCII word (e.g. "abcd1"); allow CJK, digits, punctuation, spaces before token
            const wchar_t prev = sv[i - 1];
            if (sv[i] != L'第' && ((prev >= L'a' && prev <= L'z') || (prev >= L'A' && prev <= L'Z'))) continue;
            unsigned disc = 0;
            if (parse_disc_marker_core(sv.substr(i), disc)) {
                std::wstring base = strip_trailing_seps(sv.substr(0, i));
                if (!base.empty()) {
                    if (out_disc) *out_disc = disc;
                    return base;
                }
            }
        }
    }

    // 4. If the entire string is just a disc marker, report disc number without emptying title
    unsigned whole_disc = 0;
    if (parse_disc_marker_core(trimmed, whole_disc)) {
        if (out_disc) *out_disc = whole_disc;
    }
    return trimmed;
}

std::wstring album_key_for_track(const Track& track) {
    const std::wstring_view raw_title = track.album.empty() ? std::wstring_view(L"Unknown Album") : std::wstring_view(track.album);
    std::wstring album_title = canonical_album_title(raw_title);
    if (album_title.empty()) album_title = std::wstring(raw_title);
    const std::wstring_view artist_sv = !track.album_artist.empty()
        ? std::wstring_view(track.album_artist)
        : (!track.artist.empty() ? std::wstring_view(track.artist) : std::wstring_view(L"Unknown Artist"));
    const std::wstring yr = track.year.size() >= 4 ? track.year.substr(0, 4) : track.year;
    const std::wstring folder = extract_parent_folder(track.path);
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t ch : folder) {
        hash ^= ch;
        hash *= 1099511628211ull;
    }
    return lower_copy(album_title) + L"\x1f" + lower_copy(artist_sv) + L"\x1f" + yr + L"\x1f" + std::to_wstring(hash);
}

std::vector<Album> group_albums(std::vector<Track> tracks) {
    std::vector<Album> albums;
    struct CandidateBucket {
        std::vector<size_t> all;
        std::unordered_map<std::wstring, std::vector<size_t>> by_folder;
        bool has_multi_disc = false;
    };
    std::unordered_map<std::wstring, CandidateBucket> candidate_map;
    struct GroupInfo {
        std::wstring base_key;
        std::wstring folder;
        std::set<std::wstring> folders;
        std::set<unsigned> discs;
        std::map<std::wstring, unsigned> container_discs;
        unsigned max_disc = 1;
        std::map<std::pair<unsigned, unsigned>, std::string> track_numbers;
    };
    std::vector<GroupInfo> groups;

    // Cache consecutive tracks sharing the same parent directory and canonical album title
    std::wstring prev_dir_slice;
    std::wstring prev_folder_norm;
    std::wstring prev_raw_folder;
    unsigned prev_folder_disc = 0;

    std::wstring prev_raw_title;
    std::wstring prev_canon_title;
    std::wstring prev_lower_title;
    unsigned prev_title_disc = 0;

    std::wstring prev_artist;
    std::wstring prev_lower_artist;

    for (auto& track : tracks) {
        if (track.spec.empty()) track.spec = format_spec(track);
        unsigned title_disc = 0;
        unsigned folder_disc = 0;
        unsigned file_disc = 0;
        std::wstring raw_folder;
        std::wstring file_name;
        std::wstring_view raw_title = track.album.empty() ? std::wstring_view(L"Unknown Album") : std::wstring_view(track.album);
        std::wstring album_title;
        std::wstring lower_title;
        if (raw_title == prev_raw_title && !prev_canon_title.empty()) {
            album_title = prev_canon_title;
            lower_title = prev_lower_title;
            title_disc = prev_title_disc;
        } else {
            album_title = canonical_album_title(raw_title, &title_disc);
            if (album_title.empty()) album_title = std::wstring(raw_title);
            lower_title = lower_copy(album_title);
            prev_raw_title = std::wstring(raw_title);
            prev_canon_title = album_title;
            prev_lower_title = lower_title;
            prev_title_disc = title_disc;
        }
        std::wstring_view artist_sv = !track.album_artist.empty()
                                          ? std::wstring_view(track.album_artist)
                                          : (!track.artist.empty() ? std::wstring_view(track.artist) : std::wstring_view(L"Unknown Artist"));
        std::wstring artist(artist_sv);
        std::wstring lower_artist;
        if (artist_sv == prev_artist && !prev_lower_artist.empty()) {
            lower_artist = prev_lower_artist;
        } else {
            lower_artist = lower_copy(artist_sv);
            prev_artist = artist;
            prev_lower_artist = lower_artist;
        }
        std::wstring base_key = lower_title + L"\x1f" + lower_artist;
        std::wstring yr = track.year.size() >= 4 ? track.year.substr(0, 4) : track.year;

        std::wstring folder;
        const size_t slash = track.path.find_last_of(L"/\\");
        if (slash != std::wstring::npos && slash > 0 &&
            std::wstring_view(track.path).substr(0, slash) == prev_dir_slice && !prev_folder_norm.empty()) {
            folder = prev_folder_norm;
            raw_folder = prev_raw_folder;
            folder_disc = prev_folder_disc;
            const std::wstring_view fname = std::wstring_view(track.path).substr(slash + 1);
            file_name = lower_copy(fname);
            if (track.subsong > 0) {
                const size_t dot = fname.find_last_of(L'.');
                const std::wstring_view stem = (dot != std::wstring_view::npos && dot > 0) ? fname.substr(0, dot) : fname;
                std::wstring stem_clean;
                unsigned fd = 0;
                if (parse_folder_or_stem_disc(stem, stem_clean, fd, true) && fd > 0) file_disc = fd;
            }
        } else {
            folder = extract_parent_folder(track.path, &folder_disc, track.subsong > 0 ? &file_disc : nullptr, &raw_folder, &file_name);
            if (slash != std::wstring::npos && slash > 0 && !folder.empty()) {
                prev_dir_slice = track.path.substr(0, slash);
                prev_folder_norm = folder;
                prev_raw_folder = raw_folder;
                prev_folder_disc = folder_disc;
            }
        }
        if (track.disc == 0) track.disc = 1;
        if (track.disc <= 1) {
            if (title_disc >= 2) track.disc = title_disc;
            else if (folder_disc >= 2) track.disc = folder_disc;
            else if (file_disc >= 2) track.disc = file_disc;
        }
        const std::wstring container_key = (track.subsong > 0 && !file_name.empty())
            ? (raw_folder + L"/" + file_name)
            : std::wstring{};

        std::string identity = track.id;
        if (identity.empty() && !track.path.empty()) {
            auto path = std::filesystem::path(track.path).generic_u8string();
            identity = media_id(std::string_view(reinterpret_cast<const char*>(path.data()), path.size()), track.subsong);
        }

        size_t target_alb = SIZE_MAX;
        auto& bucket = candidate_map[base_key];
        const bool may_cross_folder = folder.empty() || track.disc >= 2 || title_disc > 0 || folder_disc > 0 || file_disc > 0 || bucket.has_multi_disc;
        const std::vector<size_t>* search_list = &bucket.all;
        if (!may_cross_folder && bucket.all.size() > 8) {
            if (auto fit = bucket.by_folder.find(folder); fit != bucket.by_folder.end()) {
                search_list = &fit->second;
            } else {
                search_list = nullptr;
            }
        }
        if (search_list) {
            for (size_t cand_idx : *search_list) {
                auto& cand = albums[cand_idx];
                auto& group = groups[cand_idx];
                bool conflict = false;
                if (!cand.year.empty() && !yr.empty() && cand.year != yr) {
                    conflict = true;
                }
                unsigned effective_disc = track.disc;
                if (!conflict && !container_key.empty() && !folder.empty() &&
                    (group.folder.empty() || group.folder == folder)) {
                    if (auto cit = group.container_discs.find(container_key); cit != group.container_discs.end()) {
                        effective_disc = cit->second;
                    } else if (!group.container_discs.empty() && track.number > 0 &&
                               group.track_numbers.count({effective_disc, track.number}) > 0) {
                        effective_disc = std::max(group.max_disc, effective_disc) + 1u;
                    }
                }
                if (!conflict && track.number > 0) {
                    auto found = group.track_numbers.find({effective_disc, track.number});
                    conflict = found != group.track_numbers.end() && (identity.empty() || found->second != identity);
                }
                if (!conflict && !folder.empty() && !group.folders.empty() && !group.folders.count(folder)) {
                    const bool distinct_disc = !group.discs.empty() && !group.discs.count(effective_disc) &&
                        (effective_disc >= 2 || group.max_disc >= 2 || title_disc > 0 || folder_disc > 0 || file_disc > 0);
                    if (!distinct_disc) conflict = true;
                }
                if (!conflict) {
                    track.disc = effective_disc;
                    target_alb = cand_idx;
                    break;
                }
            }
        }

        if (target_alb == SIZE_MAX) {
            Album alb{};
            alb.title = album_title;
            alb.artist = artist;
            alb.year = yr;
            alb.spec = track.spec;
            target_alb = albums.size();
            bucket.all.push_back(target_alb);
            albums.push_back(std::move(alb));
            GroupInfo gi;
            gi.base_key = base_key;
            groups.push_back(std::move(gi));
        }

        auto& alb = albums[target_alb];
        auto& group = groups[target_alb];
        if (!folder.empty()) {
            if (group.folders.insert(folder).second) {
                bucket.by_folder[folder].push_back(target_alb);
            }
            if (group.folder.empty()) group.folder = std::move(folder);
        }
        group.discs.insert(track.disc);
        group.max_disc = std::max(group.max_disc, track.disc);
        if (group.max_disc >= 2) bucket.has_multi_disc = true;
        if (!container_key.empty()) group.container_discs.emplace(container_key, track.disc);
        if (track.number > 0) group.track_numbers.emplace(std::make_pair(track.disc, track.number), identity);
        if (alb.year.empty() && !yr.empty()) alb.year = yr;
        if (alb.spec.empty() && !track.spec.empty()) alb.spec = track.spec;
        if (std::isfinite(track.duration) && track.duration > 0.0) {
            alb.total_duration += track.duration;
        }
        alb.tracks.push_back(std::move(track));
    }

    // Finalize keys after all tags have arrived, including late year/folder tags.
    std::unordered_map<std::wstring, std::vector<size_t>> keys;
    keys.reserve(albums.size());
    for (size_t i = 0; i < albums.size(); ++i) {
        auto& alb = albums[i];
        alb.key = groups[i].base_key + L"\x1f" + alb.year;
        const std::wstring& canonical_folder = !groups[i].folders.empty() ? *groups[i].folders.begin() : groups[i].folder;
        uint64_t hash = 14695981039346656037ull;
        for (wchar_t ch : canonical_folder) { hash ^= ch; hash *= 1099511628211ull; }
        alb.key += L"\x1f" + std::to_wstring(hash);
        keys[alb.key].push_back(i);
    }
    for (const auto& [key, indices] : keys) {
        if (indices.size() < 2) continue;
        for (size_t i : indices) {
            std::string anchor;
            for (const auto& t : albums[i].tracks) if (anchor.empty() || t.id < anchor) anchor = t.id;
            uint64_t hash = 14695981039346656037ull;
            for (unsigned char ch : anchor) { hash ^= ch; hash *= 1099511628211ull; }
            albums[i].key += L"\x1f" + std::to_wstring(hash);
            if (anchor.empty()) albums[i].key += L"\x1f" + std::to_wstring(i);
        }
    }
    for (auto& alb : albums) {
        std::stable_sort(alb.tracks.begin(), alb.tracks.end(), [](const Track& a, const Track& b) {
            if (a.disc != b.disc) return a.disc < b.disc;
            if (a.number != b.number) {
                if (a.number == 0) return false;
                if (b.number == 0) return true;
                return a.number < b.number;
            }
            return a.source_index < b.source_index;
        });
    }
    return albums;
}

BrowsePosition capture_browse(const State& state) {
    BrowsePosition p;
    p.playlist = state.catalog_playlist_id;
    auto anchor = [](const Album* album) { return album && !album->tracks.empty() ? album->tracks.front().id : std::string{}; };
    p.cover_track = anchor(state.focused_cf_album());
    p.detail_track = anchor(state.detail_album());
    p.depth = state.depth == Depth::tracks ? 1 : 0;
    p.grid = static_cast<int>(std::clamp(state.grid_scroll, 0.f, 100000000.f));
    p.detail = static_cast<int>(std::clamp(state.detail_scroll, 0.f, 100000000.f));
    p.sidebar = static_cast<int>(std::clamp(state.playlist_scroll, 0.f, 100000000.f));
    p.detail_anchor = capture_detail_scroll(state);
    return p;
}

void restore_browse(State& state, const BrowsePosition& p, Rect viewport, bool restore_sidebar) {
    if (p.playlist.empty() || p.playlist != state.catalog_playlist_id) return;
    bool cover_found = false;
    bool detail_found = false;
    for (size_t i = 0; i < state.albums.size(); ++i) {
        for (const auto& track : state.albums[i].tracks) {
            if (!cover_found && !p.cover_track.empty() && track.id == p.cover_track) {
                state.cf.pos = state.cf.target = static_cast<double>(i);
                cover_found = true;
            }
            if (!detail_found && !p.detail_track.empty() && track.id == p.detail_track) {
                if (state.detail_album_key != state.albums[i].key) state.focus_track(-1);
                state.detail_album_index = i;
                state.detail_album_key = state.albums[i].key;
                detail_found = true;
            }
            if ((cover_found || p.cover_track.empty()) && (detail_found || p.detail_track.empty())) break;
        }
        if ((cover_found || p.cover_track.empty()) && (detail_found || p.detail_track.empty())) break;
    }
    state.depth = p.depth == 1 && detail_found ? Depth::tracks : Depth::albums;
    state.grid_scroll = static_cast<float>(std::max(0, p.grid));
    state.detail_scroll = detail_found ? static_cast<float>(std::max(0, p.detail)) : 0.f;
    if (restore_sidebar) state.playlist_scroll = static_cast<float>(std::max(0, p.sidebar));
    state.cf.vel = 0.0;
    state.detail_scroll_layout = {};
    if (detail_found && p.detail_anchor.row >= 0) {
        const auto& album = *state.detail_album();
        state.album_scroll_positions[{state.catalog_playlist_id, album.key}] = p.detail_anchor;
        if (!viewport.empty() && browsing_detail(state)) {
            state.detail_scroll_layout = detail_scroll_layout(state, viewport);
            state.detail_scroll = restore_detail_scroll(album, state.detail_scroll_layout, p.detail_anchor);
        }
    }
}

namespace {

int parse_year_number(std::wstring_view raw) {
    int year = 0;
    int digits = 0;
    for (wchar_t ch : raw) {
        if (ch >= L'0' && ch <= L'9') {
            year = year * 10 + (ch - L'0');
            if (++digits == 4) return year;
        } else if (digits > 0) {
            break;
        }
    }
    return digits == 4 ? year : 0;
}

std::string make_natural_sort_key(std::wstring_view s) {
    if (s.empty() || s.size() > INT_MAX) return {};
    constexpr DWORD kFlags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
    const int bytes = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kFlags, s.data(), static_cast<int>(s.size()),
                                    nullptr, 0, nullptr, nullptr, 0);
    if (bytes <= 0) return {};
    std::string out(static_cast<size_t>(bytes), '\0');
    if (LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kFlags, s.data(), static_cast<int>(s.size()),
                      reinterpret_cast<LPWSTR>(out.data()), bytes, nullptr, nullptr, 0) != bytes) {
        return {};
    }
    return out;
}

} // namespace

void sort_albums(std::vector<Album>& albums, SortMode mode, SortDirection direction, uint64_t seed) {
    if (albums.size() <= 1) return;
    if (mode == SortMode::shuffle) {
        std::mt19937_64 rng(seed ? seed : 0x9E3779B97F4A7C15ull);
        std::shuffle(albums.begin(), albums.end(), rng);
        return;
    }
    const bool desc = (direction == SortDirection::descending);
    struct SortItem {
        size_t index = 0;
        bool title_empty = true;
        bool artist_empty = true;
        int year = 0;
        std::string title_key;
        std::string artist_key;
    };
    std::vector<SortItem> items(albums.size());
    for (size_t i = 0; i < albums.size(); ++i) {
        items[i].index = i;
        items[i].title_empty = albums[i].title.empty();
        items[i].artist_empty = albums[i].artist.empty();
        items[i].year = parse_year_number(albums[i].year);
        items[i].title_key = make_natural_sort_key(albums[i].title);
        items[i].artist_key = make_natural_sort_key(albums[i].artist);
    }
    std::stable_sort(items.begin(), items.end(), [&](const SortItem& a, const SortItem& b) {
        if (mode == SortMode::title) {
            if (a.title_empty != b.title_empty) return !a.title_empty;
            if (int cmp = a.title_key.compare(b.title_key); cmp != 0) return desc ? (cmp > 0) : (cmp < 0);
            if (int cmp = a.artist_key.compare(b.artist_key); cmp != 0) return cmp < 0;
            if (a.year != b.year) return a.year > b.year;
            return albums[a.index].key < albums[b.index].key;
        }
        if (mode == SortMode::artist) {
            if (a.artist_empty != b.artist_empty) return !a.artist_empty;
            if (int cmp = a.artist_key.compare(b.artist_key); cmp != 0) return desc ? (cmp > 0) : (cmp < 0);
            if (int cmp = a.title_key.compare(b.title_key); cmp != 0) return cmp < 0;
            if (a.year != b.year) return a.year > b.year;
            return albums[a.index].key < albums[b.index].key;
        }
        if ((a.year == 0) != (b.year == 0)) return a.year != 0;
        if (a.year != b.year) return desc ? (a.year > b.year) : (a.year < b.year);
        if (int cmp = a.title_key.compare(b.title_key); cmp != 0) return cmp < 0;
        if (int cmp = a.artist_key.compare(b.artist_key); cmp != 0) return cmp < 0;
        return albums[a.index].key < albums[b.index].key;
    });
    std::vector<Album> ordered;
    ordered.reserve(albums.size());
    for (const auto& it : items) ordered.push_back(std::move(albums[it.index]));
    albums = std::move(ordered);
}

void sort_albums(std::vector<Album>& albums, SortMode mode, uint64_t seed) {
    sort_albums(albums, mode, default_sort_direction(mode), seed);
}

Layout compute_layout(float width, float height, const State& state) {
    Layout L{};
    L.density = state.density;
    L.rows = density_metrics(state.density);
    const bool dense = state.density == LayoutDensity::compact;
    L.width = std::max(320.f, width);
    L.height = std::max(280.f, height);

    const bool auto_collapse = L.width < 760.f;
    const float rail_vis = auto_collapse ? 0.f : (state.sidebar_progress * (1.f - state.lyrics_progress));
    L.rail_width = 232.f;
    L.rail_x = -L.rail_width * (1.f - rail_vis);
    L.stage_left = L.rail_width * rail_vis;
    L.stage_width = std::max(240.f, L.width - L.stage_left);
    L.stage_cx = L.stage_left + L.stage_width * 0.5f;

    // 60px unified single-row topbar (all controls centered on y = 30px)
    L.topbar = {0.f, 0.f, L.width, 60.f};
    L.fb_btn = {18.f, 12.f, 36.f, 36.f};
    L.sidebar_btn = {64.f + (L.rail_width - 48.f) * rail_vis, 11.f, 38.f, 38.f};

    // Single day/night theme button: sidebar footer when rail is expanded, topbar tools when collapsed/narrow
    const bool theme_in_topbar = state.sidebar_collapsed || auto_collapse;
    const float stage_bar_left = L.sidebar_btn.right() + 12.f;
    L.stage_heading = {stage_bar_left, 14.f, std::max(0.f, L.width - stage_bar_left - (theme_in_topbar ? 128.f : 80.f)), 32.f};
    L.back_btn = {stage_bar_left, 12.f, 124.f, 36.f};

    L.morph_btn = {L.width - 24.f - 38.f, 11.f, 38.f, 38.f};
    L.step_next_btn = {L.width - 24.f - 36.f, 12.f, 36.f, 36.f};
    L.step_prev_btn = {L.step_next_btn.x - 6.f - 36.f, 12.f, 36.f, 36.f};
    L.step_label = {L.step_prev_btn.x - 84.f, 18.f, 76.f, 24.f};

    // Left 232px sidebar: Favorites + Playlists + Footer (Add Music + Day/Night Toggle)
    auto layout_sidebar_contents = [&](float rx, float rw, bool in_drawer) {
        L.sidebar = {rx, 0.f, rw, L.height};
        L.sidebar_nav_fav = {rx + 10.f, 66.f, rw - 20.f, 36.f};
        L.sidebar_divider = {rx + 16.f, 109.f, rw - 32.f, 1.f};
        L.pl_header = {rx + 14.f, 118.f, rw - 26.f, 28.f};
        L.pl_new_btn = {rx + rw - 14.f - 28.f, 118.f, 28.f, 28.f};
        L.pl_create_row = {rx + 12.f, 152.f, rw - 24.f, 36.f};
        L.pl_create_ok = {L.pl_create_row.right() - 29.f, L.pl_create_row.y + 6.f, 24.f, 24.f};
        const float pl_top = state.creating_playlist ? 196.f : 152.f;
        const float footer_h = 54.f;
        const float pl_bottom = L.height - footer_h - 10.f;
        L.pl_list = {rx + 10.f, pl_top, rw - 28.f, std::max(60.f, pl_bottom - pl_top)};
        L.pl_scrollbar = {rx + rw - 13.f, pl_top + 4.f, 8.f, std::max(40.f, L.pl_list.h - 8.f)};
        L.sidebar_footer = {rx + 10.f, L.height - footer_h, rw - 20.f, footer_h};
        const float fy = L.sidebar_footer.y + 9.f;
        if (!in_drawer && !theme_in_topbar) {
            L.theme_btn = {rx + rw - 12.f - 36.f, fy, 36.f, 36.f};
            L.density_btn = {L.theme_btn.x - 40.f, fy, 36.f, 36.f};
            L.sidebar_nav_add = {rx + 10.f, fy, std::max(80.f, L.theme_btn.x - (rx + 10.f) - 46.f), 36.f};
        } else {
            L.sidebar_nav_add = {rx + 10.f, fy, rw - 66.f, 36.f};
            if (in_drawer) L.density_btn = {rx + rw - 48.f, fy, 36.f, 36.f};
        }
    };

    layout_sidebar_contents(L.rail_x, L.rail_width, false);
    if (auto_collapse && state.drawer_open) {
        L.drawer_backdrop = {0.f, 0.f, L.width, L.height};
        const float drawer_w = std::min(264.f, L.width * 0.76f);
        L.drawer_box = {0.f, 0.f, drawer_w, L.height};
        layout_sidebar_contents(0.f, drawer_w, true);
    }

    if (theme_in_topbar) {
        if (state.favorites_view) {
            L.theme_btn = {L.width - 24.f - 36.f, 12.f, 36.f, 36.f};
        } else if (state.depth == Depth::albums) {
            L.theme_btn = {L.morph_btn.x - 8.f - 36.f, 12.f, 36.f, 36.f};
        } else {
            L.theme_btn = {std::max(L.back_btn.right() + 12.f, L.step_label.x - 8.f - 36.f), 12.f, 36.f, 36.f};
        }
    }

    if (L.width < 480.f && state.depth == Depth::tracks && !state.favorites_view) {
        L.back_btn.w = 38.f;
        L.step_label = {};
        L.theme_btn = {L.step_prev_btn.x - 8.f - 36.f, 12.f, 36.f, 36.f};
    }

    if (state.sidebar_collapsed && !auto_collapse) {
        L.density_btn = {L.theme_btn.x - 44.f, 12.f, 36.f, 36.f};
        L.stage_heading.w = std::max(0.f, L.density_btn.x - L.stage_heading.x - 12.f);
    }

    // Main stage
    L.main_stage = {L.stage_left, 60.f, L.stage_width, std::max(120.f, L.height - 60.f)};
    L.empty_add_btn = {L.stage_cx - 65.f, L.main_stage.cy() + 18.f, 130.f, 36.f};

    // Floating Amber dock (centered on stage_cx or window cx)
    const float avail_dock_w = L.stage_left > 10.f ? (L.stage_width - 36.f) : (L.width - 44.f);
    const float dock_w = std::clamp(avail_dock_w, 260.f, 810.f);
    // Keep height stable while the sidebar moves at narrow window sizes.
    L.dock_stacked = L.width < 840.f;
    const float dock_h = L.dock_stacked ? (L.height < 520.f ? 132.f : 144.f) : 86.f;
    const float dock_bottom = L.height < 520.f ? 12.f : 18.f;
    float dock_x = L.stage_cx - dock_w * 0.5f;
    float min_dock_x = L.stage_left > 10.f ? (L.stage_left + 18.f) : 18.f;
    dock_x = std::clamp(dock_x, min_dock_x, std::max(min_dock_x, L.width - dock_w - 18.f));
    L.dock = {dock_x, L.height - dock_bottom - dock_h, dock_w, dock_h};
    L.dock_compact = dock_w < 680.f;

    const float center_cx = L.dock.cx();

    const float play_sz = L.dock_compact ? 40.f : 46.f;
    const float nav_sz = L.dock_compact ? 34.f : 42.f;
    const float sub_sz = 38.f;
    const float trans_cy = L.dock.y + (L.dock_compact ? 26.f : 31.f);
    L.btn_play = {center_cx - play_sz * 0.5f, trans_cy - play_sz * 0.5f, play_sz, play_sz};
    L.btn_prev = {L.btn_play.x - 9.f - nav_sz, trans_cy - nav_sz * 0.5f, nav_sz, nav_sz};
    L.btn_next = {L.btn_play.right() + 9.f, trans_cy - nav_sz * 0.5f, nav_sz, nav_sz};
    if (!L.dock_compact) {
        L.btn_shuffle = {L.btn_prev.x - 6.f - sub_sz, trans_cy - sub_sz * 0.5f, sub_sz, sub_sz};
        L.btn_repeat = {L.btn_next.right() + 6.f, trans_cy - sub_sz * 0.5f, sub_sz, sub_sz};
    }

    const float cover_sz = L.dock_compact ? 44.f : 56.f;
    L.dock_cover = {L.dock.x + 14.f, L.dock.cy() - cover_sz * 0.5f, cover_sz, cover_sz};

    // Right tools cluster (4 buttons)
    const float tool_sz = L.dock_compact ? 34.f : 42.f;
    const float tool_gap = L.dock_compact ? 2.f : 4.f;
    const float right_pad = L.dock_compact ? 12.f : 20.f;
    float rx = L.dock.right() - right_pad - tool_sz;
    L.btn_vol = {rx, L.dock.cy() - tool_sz * 0.5f, tool_sz, tool_sz};
    rx -= tool_sz + tool_gap;
    L.btn_queue = {rx, L.dock.cy() - tool_sz * 0.5f, tool_sz, tool_sz};
    rx -= tool_sz + tool_gap;
    L.btn_lyrics = {rx, L.dock.cy() - tool_sz * 0.5f, tool_sz, tool_sz};
    rx -= tool_sz + tool_gap;
    L.btn_fav = {rx, L.dock.cy() - tool_sz * 0.5f, tool_sz, tool_sz};

    // Left metadata title & artist
    float trans_left = L.dock_compact ? L.btn_prev.x : L.btn_shuffle.x;
    float meta_right = trans_left - 14.f;
    float meta_left = L.dock_cover.right() + 10.f;
    L.dock_meta = {meta_left, L.dock.y + 14.f, std::max(40.f, meta_right - meta_left), 46.f};

    // Scrubber row centered on center_cx with clearance guarantees
    const float prog_y = L.dock.bottom() - (L.dock_compact ? 22.f : 26.f);
    const float min_scrub = 60.f;
    const float time_w = 34.f;
    const float gap = 8.f;
    float max_half = std::min(center_cx - (meta_left + 24.f), (L.btn_fav.x - 16.f) - center_cx);
    float scrub_half = std::clamp(dock_w * 0.22f, (min_scrub + time_w * 2.f + gap * 2.f) * 0.5f, std::max(90.f, max_half));
    L.time_cur = {center_cx - scrub_half, prog_y, time_w, 18.f};
    L.time_dur = {center_cx + scrub_half - time_w, prog_y, time_w, 18.f};
    L.scrubber = {L.time_cur.right() + gap, prog_y, std::max(min_scrub, L.time_dur.x - (L.time_cur.right() + gap) - gap), 18.f};

    if (L.dock_stacked) {
        L.dock_compact = true;
        L.btn_shuffle = {};
        L.btn_repeat = {};
        L.dock_cover = {L.dock.x + 14.f, L.dock.y + 10.f, 42.f, 42.f};
        L.btn_vol = {L.dock.right() - 12.f - 30.f, L.dock.y + 16.f, 30.f, 30.f};
        L.btn_fav = {L.btn_vol.x - 4.f - 30.f, L.btn_vol.y, 30.f, 30.f};
        L.dock_meta = {L.dock_cover.right() + 8.f, L.dock.y + 6.f,
                       L.btn_fav.x - L.dock_cover.right() - 14.f, 48.f};
        const float transport_y = L.dock.y + (L.height < 520.f ? 76.f : 82.f);
        L.btn_play = {L.dock.cx() - 20.f, transport_y - 20.f, 40.f, 40.f};
        L.btn_prev = {L.btn_play.x - 6.f - 32.f, transport_y - 16.f, 32.f, 32.f};
        L.btn_next = {L.btn_play.right() + 6.f, transport_y - 16.f, 32.f, 32.f};
        L.btn_lyrics = {L.dock.x + 18.f, transport_y - 16.f, 32.f, 32.f};
        L.btn_queue = {L.dock.right() - 18.f - 32.f, transport_y - 16.f, 32.f, 32.f};
        L.time_cur = {L.dock.x + 16.f, L.dock.bottom() - 26.f, 34.f, 18.f};
        L.time_dur = {L.dock.right() - 16.f - 34.f, L.time_cur.y, 34.f, 18.f};
        L.scrubber = {L.time_cur.right() + 8.f, L.time_cur.y, L.time_dur.x - L.time_cur.right() - 16.f, 18.f};
    }

    // CoverFlow stage (generous artwork centerpiece + title/artist/format/year footer above dock)
    const float usable_h = std::max(220.f, L.dock.y - 60.f);
    const float max_card_by_w = std::max(175.f, (L.stage_width - 96.f) * 0.50f);
    const float max_card_by_h = std::max(120.f, std::min(usable_h * 0.62f, usable_h - 134.f));
    L.cf_card_size = std::clamp(std::min(max_card_by_w, max_card_by_h), 120.f, 460.f);
    const float cf_stage_h = L.cf_card_size + 42.f;
    const float cf_total_h = cf_stage_h + 98.f;
    const float cf_top = 60.f + std::max(6.f, (usable_h - cf_total_h) * 0.44f);
    L.cf_stage = {L.stage_left, cf_top, L.stage_width, cf_stage_h};
    L.cf_center_card = {L.stage_cx - L.cf_card_size * 0.5f, cf_top + 8.f, L.cf_card_size, L.cf_card_size};
    L.cf_prev_btn = {L.stage_left + 20.f, L.cf_center_card.cy() - 20.f, 40.f, 40.f};
    L.cf_next_btn = {L.width - 20.f - 40.f, L.cf_center_card.cy() - 20.f, 40.f, 40.f};
    L.cf_quick_play_btn = {L.cf_center_card.right() - 14.f - 40.f, L.cf_center_card.bottom() - 14.f - 40.f, 40.f, 40.f};
    const float cf_footer_w = std::min(460.f, std::max(120.f, L.stage_width - 24.f));
    L.cf_footer = {L.stage_cx - cf_footer_w * 0.5f, L.cf_center_card.bottom() + 26.f, cf_footer_w, 62.f};
    L.cf_dots_bar = {L.stage_cx - 100.f, L.cf_footer.bottom() + 4.f, 200.f, 14.f};

    // Pure Album Wall Grid (5 columns at 1440px) + top-right sort bar
    const float pad_x = 28.f;
    const float max_shell = std::min(1480.f, std::max(200.f, L.stage_width - pad_x * 2.f));
    const float shell_x = L.stage_left + (L.stage_width - max_shell) * 0.5f;
    const float sb_w = 54.f;
    const float sb_gap = 6.f;
    const float sb_x0 = shell_x + max_shell - (sb_w * 4.f + sb_gap * 3.f);
    for (size_t si = 0; si < 4; ++si) {
        L.grid_sort_btns[si] = {sb_x0 + si * (sb_w + sb_gap), 68.f, sb_w, 30.f};
    }
    L.grid_content = {shell_x, 112.f, max_shell, std::max(120.f, L.height - 112.f)};
    L.grid_scrollbar = {L.width - 12.f, 112.f, 8.f, std::max(60.f, L.dock.y - 126.f)};
    auto grid_metrics = [&](float stage_left) {
        GridMetrics grid;
        const float stage_width = L.width - stage_left;
        const float shell_width = std::min(1480.f, std::max(200.f, stage_width - pad_x * 2.f));
        grid.gap_x = dense ? 16.f : (stage_width < 700.f ? 18.f : 28.f);
        grid.gap_y = dense ? 18.f : (stage_width < 700.f ? 22.f : 32.f);
        const float min_width = dense ? (stage_width < 700.f ? 128.f : 168.f) : (stage_width < 700.f ? 150.f : 204.f);
        grid.columns = static_cast<size_t>(std::max(2.f, std::floor((shell_width + grid.gap_x) / (min_width + grid.gap_x))));
        return grid;
    };
    L.grid_expanded = grid_metrics(auto_collapse ? 0.f : L.rail_width);
    L.grid_collapsed = grid_metrics(0.f);
    // Keep endpoint columns throughout the transition, even when an intermediate
    // width crosses the compact-grid breakpoint.
    L.grid_cols = static_cast<int>(rail_vis >= 0.5f ? L.grid_expanded.columns : L.grid_collapsed.columns);
    L.grid_gap_x = std::lerp(L.grid_collapsed.gap_x, L.grid_expanded.gap_x, rail_vis);
    L.grid_gap_y = std::lerp(L.grid_collapsed.gap_y, L.grid_expanded.gap_y, rail_vis);
    L.grid_card_w = (max_shell - L.grid_gap_x * (L.grid_cols - 1)) / L.grid_cols;
    if (L.grid_expanded.columns != L.grid_collapsed.columns) {
        // Reflow at zero opacity instead of flying cards across occupied rows.
        L.grid_opacity = std::clamp(std::abs(rail_vis - 0.5f) / 0.12f, 0.f, 1.f);
    }

    // Level 3 Open Editorial Album Detail
    const float detail_pad = 28.f;
    const float detail_avail_w = std::max(260.f, L.stage_width - detail_pad * 2.f);
    L.detail_compact = detail_avail_w < 740.f;
    L.detail_short = L.height < 600.f;
    if (!auto_collapse && L.width - L.rail_width - detail_pad * 2.f < 740.f && L.width - detail_pad * 2.f >= 740.f) {
        // Fade around the responsive breakpoint, with fully visible endpoints.
        const float reflow = std::clamp((L.width - detail_pad * 2.f - 740.f) / L.rail_width, 0.12f, 0.88f);
        L.detail_compact = rail_vis >= reflow;
        L.detail_opacity = std::clamp(std::abs(rail_vis - reflow) / 0.12f, 0.f, 1.f);
    }
    const float detail_w = std::min(1016.f, detail_avail_w);
    const float detail_x = L.stage_left + (L.stage_width - detail_w) * 0.5f;
    const float detail_top = L.detail_short ? 64.f : 76.f;
    const float detail_h = std::max(0.f, L.dock.y - detail_top - 8.f);
    L.detail_box = {detail_x, detail_top, detail_w, detail_h};
    if (L.detail_short) {
        L.detail_compact = true;
        L.detail_opacity = 1.f;
    }

    if (!L.detail_compact) {
        const float left_w = 348.f;
        const float detail_gap = 56.f;
        const float block_h = 372.f;
        const float left_y = L.detail_box.y + std::max(12.f, (detail_h - block_h) * 0.44f);
        L.detail_left_col = {detail_x, left_y, left_w, block_h};
        L.detail_deck = {detail_x + 2.f, left_y, 344.f, 320.f};
        L.detail_platter = {detail_x + 2.f, left_y + 7.f, 306.f, 306.f};
        L.detail_sleeve = {detail_x + 18.f, left_y + 8.f, 308.f, 308.f};
        const float bar_w = 148.f;
        L.detail_mode_bar = {detail_x + (left_w - bar_w) * 0.5f, left_y + 340.f, bar_w, 32.f};
        L.detail_mode_vinyl = {L.detail_mode_bar.x + 3.f, L.detail_mode_bar.y + 3.f, (bar_w - 9.f) * 0.5f, 26.f};
        L.detail_mode_sleeve = {L.detail_mode_vinyl.right() + 3.f, L.detail_mode_bar.y + 3.f, (bar_w - 9.f) * 0.5f, 26.f};

        const float right_x = detail_x + left_w + detail_gap;
        const float right_w = std::max(260.f, detail_w - left_w - detail_gap);
        const float right_y = L.detail_box.y + std::max(12.f, (detail_h - 500.f) * 0.28f);
        L.detail_right_col = {right_x, right_y, right_w, std::max(0.f, L.dock.y - right_y - 16.f)};
    } else {
        L.detail_left_col = {};
        L.detail_right_col = {detail_x, L.detail_box.y + 12.f, detail_w, std::max(0.f, L.dock.y - L.detail_box.y - 24.f)};
    }

    // Reserve two title lines so album changes do not move the action row.
    const bool stacked_actions = L.width < 1120.f;
    L.detail_title_size = L.detail_short ? (dense ? 22.f : 24.f) : (dense ? 30.f : 34.f);
    const float title_y = L.detail_right_col.y + (L.detail_short ? 24.f : 28.f);
    const float title_h = L.detail_title_size * 2.4f;
    L.detail_title = {L.detail_right_col.x, title_y, L.detail_right_col.w, title_h};
    const float artist_y = L.detail_title.bottom() + (dense ? 4.f : 6.f);
    const float artist_h = L.detail_short ? 18.f : 22.f;
    const float act_y = stacked_actions ? artist_y + artist_h + (dense ? 6.f : 10.f) : artist_y - 4.f;
    const float head_bottom = act_y + 36.f + (dense ? 12.f : 16.f);
    L.detail_head = {L.detail_right_col.x, L.detail_right_col.y, L.detail_right_col.w, head_bottom - L.detail_right_col.y};
    L.detail_lyrics_btn = {L.detail_head.right() - 36.f, act_y, 36.f, 36.f};
    L.detail_enqueue_btn = {L.detail_lyrics_btn.x - 8.f - 36.f, act_y, 36.f, 36.f};
    L.detail_shuffle_btn = {L.detail_enqueue_btn.x - 8.f - 78.f, act_y, 78.f, 36.f};
    L.detail_play_btn = {L.detail_shuffle_btn.x - 8.f - 88.f, act_y, 88.f, 36.f};
    L.detail_artist = {L.detail_head.x, artist_y,
                       stacked_actions ? L.detail_head.w : std::max(0.f, L.detail_play_btn.x - L.detail_head.x - 16.f), artist_h};
    L.detail_tracks = {L.detail_right_col.x, L.detail_head.bottom() + 8.f, std::max(120.f, L.detail_right_col.w - 12.f),
                       std::max(0.f, L.dock.y - (L.detail_head.bottom() + 22.f))};
    L.detail_scrollbar = {L.detail_tracks.right() + 4.f, L.detail_tracks.y + 4.f, 8.f, std::max(40.f, L.detail_tracks.h - 8.f)};
    if (L.detail_tracks.h < 48.f) L.detail_scrollbar = {};

    const float favorite_pad = std::clamp(L.stage_width * 0.06f, 24.f, 72.f);
    const float favorite_width = std::min(920.f, std::max(240.f, L.stage_width - favorite_pad * 2.f - 14.f));
    L.favorite_list = {L.stage_cx - favorite_width * 0.5f, 76.f, favorite_width, std::max(120.f, L.dock.y - 94.f)};
    L.favorite_scrollbar = {L.favorite_list.right() + 6.f, L.favorite_list.y + 4.f, 8.f, std::max(40.f, L.favorite_list.h - 8.f)};

    // Queue popover (320 x 420 aligned to dock right edge)
    const float qp_w = std::min(324.f, L.width - 36.f);
    const float qp_h = std::min(420.f, std::max(180.f, L.dock.y - 76.f));
    const float qp_x = std::clamp(L.dock.right() - qp_w, 18.f, std::max(18.f, L.width - qp_w - 18.f));
    const float qp_y = std::max(64.f, L.dock.y - 12.f - qp_h);
    L.queue_pop = {qp_x, qp_y, qp_w, qp_h};
    L.queue_close = {L.queue_pop.right() - 16.f - 28.f, L.queue_pop.y + 14.f, 28.f, 28.f};
    L.queue_clear_btn = {L.queue_close.x - 42.f, L.queue_pop.y + 15.f, 38.f, 26.f};
    L.queue_list = {L.queue_pop.x + 12.f, L.queue_pop.y + 52.f, L.queue_pop.w - 28.f, std::max(60.f, L.queue_pop.h - 66.f)};
    L.queue_scrollbar = {L.queue_pop.right() - 12.f, L.queue_list.y + 4.f, 8.f, std::max(40.f, L.queue_list.h - 8.f)};

    // Vertical volume capsule (40 x 162 above volume button, clamped cleanly inside viewport)
    const float vp_w = 40.f;
    const float vp_h = std::min(162.f, std::max(96.f, L.btn_vol.y - 24.f));
    const float vp_y = std::max(10.f, L.btn_vol.y - 14.f - vp_h);
    L.vol_pop = {std::clamp(L.btn_vol.cx() - vp_w * 0.5f, 8.f, std::max(8.f, L.width - vp_w - 8.f)), vp_y, vp_w, vp_h};
    L.vol_slider = {L.vol_pop.x + 9.f, L.vol_pop.y + 14.f, 22.f, std::max(24.f, vp_h - 72.f)};
    L.vol_pct = {L.vol_pop.x, L.vol_pop.bottom() - 52.f, vp_w, 16.f};
    L.vol_mute_btn = {L.vol_pop.cx() - 14.f, L.vol_pop.bottom() - 34.f, 28.f, 28.f};

    // Z3 Immersive Bilingual Lyrics Stage
    L.lyrics_stage = {0.f, 0.f, L.width, L.height};
    L.lyrics_close = {22.f, 18.f, 38.f, 38.f};
    const float lyr_pad_x = std::clamp(L.width * 0.06f, 28.f, 84.f);
    const float lyr_gap = std::clamp(L.width * 0.05f, 28.f, 72.f);
    const float lyr_avail_w = std::max(280.f, L.width - lyr_pad_x * 2.f);
    const float lyr_usable_h = std::max(240.f, L.dock.y - 48.f);

    if (L.width >= 780.f) {
        const float left_col_w = lyr_avail_w * 0.41f;
        const float cover_s = std::clamp(std::min(364.f, std::min(left_col_w * 0.92f, lyr_usable_h * 0.64f)), 180.f, 364.f);
        const float art_x = lyr_pad_x + (left_col_w - cover_s) * 0.5f;
        const float art_y = std::max(68.f, 32.f + (lyr_usable_h - (cover_s + 64.f)) * 0.5f);
        L.lyrics_cover = {art_x, art_y, cover_s, cover_s};
        L.lyrics_title = {lyr_pad_x, L.lyrics_cover.bottom() + 22.f, left_col_w, 30.f};
        L.lyrics_artist = {lyr_pad_x, L.lyrics_title.bottom() + 4.f, left_col_w, 22.f};

        const float list_x = lyr_pad_x + left_col_w + lyr_gap;
        const float list_w = std::max(240.f, L.width - lyr_pad_x - list_x);
        const float list_h = std::min(540.f, lyr_usable_h * 0.86f);
        const float list_y = 28.f + (lyr_usable_h - list_h) * 0.5f;
        L.lyrics_list = {list_x, list_y, list_w, list_h};
    } else {
        L.lyrics_cover = {};
        L.lyrics_title = {lyr_pad_x + 48.f, 20.f, std::max(120.f, lyr_avail_w - 48.f), 26.f};
        L.lyrics_artist = {lyr_pad_x + 48.f, 48.f, std::max(120.f, lyr_avail_w - 48.f), 20.f};
        L.lyrics_list = {lyr_pad_x, 82.f, lyr_avail_w, std::max(120.f, L.dock.y - 98.f)};
    }

    return L;
}

AmberLayout compute_amber_layout(float width, float height, const State& state) {
    AmberLayout layout{};
    layout.width = std::max(320.f, width);
    layout.height = std::max(300.f, height);
    const bool rail_narrow = layout.width < kAmberRailWidth;
    const bool compact_dock = layout.width < kAmberCompactDockWidth;
    const bool single_row_dock = layout.width >= 760.f;
    const bool floating_dock = single_row_dock;
    const bool focus_lyrics = state.amber_focus_lyrics;
    const bool tracks_view = state.depth == Depth::tracks;
    const bool wall = !tracks_view && state.album_mode == AlbumMode::grid;
    const bool list_mode = !tracks_view && state.album_mode == AlbumMode::list;
    const float dock_height = floating_dock ? 72.f : 84.f;
    const float dock_y = layout.height - dock_height;
    const float body_height = std::max(0.f, dock_y);
    const float full_height = floating_dock ? layout.height : body_height;
    const bool can_right = layout.width >= 1050.f && body_height >= 300.f;
    const float expanded_left = layout.width >= 1920.f ? 228.f : (layout.width >= 1180.f ? 214.f : 192.f);
    float left_width = 60.f;
    if (rail_narrow) {
        layout.rail = true;
        left_width = 60.f;
    } else if (state.sidebar_animating) {
        const float p = std::clamp(state.sidebar_progress, 0.f, 1.f);
        left_width = std::round(60.f + (expanded_left - 60.f) * p);
        layout.rail = left_width < 126.f;
    } else {
        layout.rail = state.sidebar_collapsed;
        left_width = layout.rail ? 60.f : expanded_left;
    }
    // Full-height architectural columns when the bottom console is integrated inside the Center Liquid Glass Card
    const bool dock_full_left = floating_dock && (layout.width - left_width >= 600.f);
    const bool full_left = !focus_lyrics && dock_full_left;
    const float sidebar_height = full_left ? layout.height : body_height;
    const float full_right_width = std::floor(std::clamp(layout.width * .184f, 240.f, 264.f));
    float dock_right_width = 0.f;
    if (can_right && state.amber_options.lyrics) {
        if (state.lyrics_panel_animating) {
            dock_right_width = std::round(full_right_width * std::clamp(state.lyrics_panel_progress, 0.f, 1.f));
        } else {
            dock_right_width = state.lyrics_visible ? full_right_width : 0.f;
        }
    }
    const float right_width = focus_lyrics ? 0.f : dock_right_width;
    const bool show_right_panel = right_width >= 20.f;
    const bool dock_show_right = dock_right_width >= 20.f;
    const float middle_x = left_width;
    const float right_x = layout.width - right_width;
    const float middle_right = show_right_panel ? right_x : layout.width;
    const float middle_width = std::max(0.f, middle_right - middle_x);
    const float dock_middle_width = std::max(0.f, (dock_show_right ? (layout.width - dock_right_width) : layout.width) - left_width);
    const float right_height = floating_dock ? layout.height : body_height;
    const bool dock_fits_middle = floating_dock && dock_full_left && dock_middle_width >= 600.f;
    layout.playlist_step = layout.rail ? 44.f : 38.f;
    layout.track_step = middle_width >= 600.f ? 50.f : 40.f;
    layout.playlist_panel = {0.f, 0.f, left_width, sidebar_height};
    // Global navigation utilities (Search + Settings + Theme) live in the Left Sidebar so Main Header stays purely view-content focused
    layout.dock_settings = {};
    layout.sidebar_theme_btn = {};
    layout.search_btn = {};
    const float set_sz = 34.f;
    const float set_y = full_left
        ? std::min(sidebar_height - 22.f - set_sz, dock_y + 23.f - set_sz * .5f)
        : std::max(152.f, sidebar_height - 23.f - set_sz);
    if (layout.rail) {
        // Keep collapsed rail icons rock-steady at x=28 while the drawer glides open/closed (zero sideways drift)
        const float cx = 28.f;
        layout.playlist_global_bar = {0.f, 0.f, left_width, 136.f};
        layout.sidebar_toggle = {cx - 17.f, 19.f, 34.f, 34.f};
        layout.search_btn = {cx - 17.f, 60.f, 34.f, 34.f};
        layout.playlist_add_btn = {cx - 17.f, 100.f, 34.f, 34.f};
        layout.playlist_favorites = {cx - 17.f, 146.f, 34.f, 34.f};
        layout.playlist_header = {cx - 12.f, 186.f, 24.f, 4.f};
        if (!focus_lyrics && sidebar_height >= 240.f) {
            layout.dock_settings = {cx - 17.f, set_y, set_sz, set_sz};
        }
        const float footer_top = !layout.dock_settings.empty() ? layout.dock_settings.y : (sidebar_height - 6.f);
        const float rows_bottom = layout.dock_settings.empty() ? (sidebar_height - 16.f) : (footer_top - 10.f);
        layout.playlist_rows = {4.f, 194.f, std::min(50.f, left_width - 10.f), std::max(0.f, rows_bottom - 194.f)};
    } else {
        // Left Expanded Architectural Edge Drawer (flush left/top/bottom, distinct from the floating Right Lyrics Card)
        layout.playlist_global_bar = {0.f, 0.f, left_width, 54.f};
        layout.playlist_add_btn = {left_width - 14.f - 30.f, 19.f, 30.f, 30.f};
        layout.search_btn = {layout.playlist_add_btn.x - 5.f - 30.f, 19.f, 30.f, 30.f};
        layout.sidebar_toggle = {14.f, 19.f, std::max(60.f, layout.search_btn.x - 18.f), 32.f};
        layout.playlist_favorites = {14.f, 58.f, left_width - 28.f, 36.f};
        layout.playlist_header = {16.f, 100.f, left_width - 32.f, 4.f};
        if (!focus_lyrics && sidebar_height >= 200.f) {
            layout.dock_settings = {14.f, set_y, set_sz, set_sz};
        }
        const float rows_bottom = layout.dock_settings.empty() ? (sidebar_height - 18.f) : (layout.dock_settings.y - 10.f);
        layout.playlist_rows = {14.f, 108.f, left_width - 30.f, std::max(0.f, rows_bottom - 108.f)};
    }
    layout.main_panel = {middle_x, 0.f, middle_width, full_height};
    const float header_pad = compact_dock ? 12.f : 26.f;
    const float chip_sz = compact_dock ? 34.f : 36.f;
    layout.main_header = {middle_x + header_pad, compact_dock ? 14.f : 19.f, middle_width - header_pad * 2.f, chip_sz};
    // Pure content-driven top-right utilities: [Import] [Sort] | [Flow] [Grid] [List] (+ fixed-anchor Right Lyrics toggle)
    layout.view_tabs = {};
    layout.view_overview = {};
    layout.view_gallery = {};
    layout.view_list = {};
    layout.lyrics_show_btn = {};
    layout.wall_import_btn = {};
    layout.wall_sort_btn = {};
    layout.fullscreen_btn = {};
    if (!focus_lyrics) {
        // Fixed top-right anchor for smooth Right Lyrics Panel collapse / expand (button never moves a pixel!)
        if (can_right) {
            layout.lyrics_show_btn = {layout.width - 24.f - chip_sz, layout.main_header.y, chip_sz, chip_sz};
        }
        float right_cursor = layout.main_header.right();
        if (can_right && !show_right_panel && !layout.lyrics_show_btn.empty()) {
            // Reserve space + subtle divider gap before the fixed right-corner lyrics expand button
            right_cursor = std::min(right_cursor, layout.lyrics_show_btn.x - 20.f);
        }
        if (!tracks_view && !state.favorites_view) {
            const float seg_h = compact_dock ? 30.f : 34.f;
            const float seg_y = std::round(layout.main_header.cy() - seg_h * .5f);
            const float pad_in = compact_dock ? 3.f : 3.5f;
            const float seg_w = compact_dock ? 31.f : 36.f;
            const float tab_gap = 2.f;
            const float three_w = pad_in * 2.f + seg_w * 3.f + tab_gap * 2.f;
            const float util_sz = seg_h;
            const float util_y = seg_y;
            if (middle_width >= 460.f && right_cursor - three_w >= layout.main_header.x + 120.f) {
                layout.view_tabs = {right_cursor - three_w, seg_y, three_w, seg_h};
                const float inner_y = seg_y + pad_in;
                const float inner_h = seg_h - pad_in * 2.f;
                layout.view_gallery = {layout.view_tabs.x + pad_in, inner_y, seg_w, inner_h};
                layout.view_overview = {layout.view_gallery.right() + tab_gap, inner_y, seg_w, inner_h};
                layout.view_list = {layout.view_overview.right() + tab_gap, inner_y, seg_w, inner_h};
            } else if (right_cursor - util_sz >= layout.main_header.x + 48.f) {
                layout.view_tabs = {right_cursor - util_sz, util_y, util_sz, util_sz};
                if (wall) layout.view_list = layout.view_tabs;
                else if (list_mode) layout.view_gallery = layout.view_tabs;
                else layout.view_overview = layout.view_tabs;
            }
            if (!layout.view_tabs.empty()) {
                const float sep_gap = (layout.view_tabs.w > util_sz + 4.f)
                    ? (compact_dock ? 8.f : 10.f)
                    : 7.f;
                const float util_gap = compact_dock ? 6.f : 7.f;
                float next_x = layout.view_tabs.x - sep_gap - util_sz;
                if ((wall || list_mode) && !state.albums.empty() && next_x >= layout.main_header.x + 84.f) {
                    layout.wall_sort_btn = {next_x, util_y, util_sz, util_sz};
                    next_x -= (util_sz + util_gap);
                }
                if (next_x >= layout.main_header.x + 84.f) {
                    layout.wall_import_btn = {next_x, util_y, util_sz, util_sz};
                }
            }
        }
    }
    float back_right_limit = layout.main_header.right();
    if (!layout.view_tabs.empty()) back_right_limit = std::min(back_right_limit, layout.view_tabs.x);
    if (!layout.wall_sort_btn.empty()) back_right_limit = std::min(back_right_limit, layout.wall_sort_btn.x);
    if (!layout.wall_import_btn.empty()) back_right_limit = std::min(back_right_limit, layout.wall_import_btn.x);
    if (can_right && !show_right_panel && !layout.lyrics_show_btn.empty())
        back_right_limit = std::min(back_right_limit, layout.lyrics_show_btn.x);
    const float back_max_w = std::max(36.f, back_right_limit - layout.main_header.x - 16.f);
    layout.stage_back = {layout.main_header.x, layout.main_header.y + 2.f, std::min(220.f, back_max_w), 32.f};

    const float content_y = layout.main_header.bottom() + 12.f;
    // Keep all browsing views cleanly framed above the raised floating glass dock inside the Center Liquid Glass Card
    const float center_card_bottom = dock_fits_middle
        ? (dock_y - 8.f)
        : (floating_dock ? (dock_y - 2.f) : (body_height - 6.f));
    const float scroll_content_bottom = center_card_bottom - 8.f;
    const float stage_content_bottom = center_card_bottom - 8.f;
    const Rect content{middle_x + header_pad, content_y, middle_width - header_pad * 2.f,
        std::max(0.f, scroll_content_bottom - content_y)};
    const Rect stage_content{middle_x + header_pad, content_y, middle_width - header_pad * 2.f,
        std::max(0.f, stage_content_bottom - content_y)};
    // Reserve a dedicated right gutter for the Album Wall scrollbar so artwork never overlaps the track
    const float wall_gutter = (wall && content.w >= 260.f) ? 14.f : 0.f;
    const Rect wall_content{content.x, content.y, std::max(0.f, content.w - wall_gutter), content.h};
    layout.overview = wall ? wall_content : Rect{};
    layout.overview_gap = wall_content.w >= 540.f ? 22.f : 14.f;
    layout.overview_columns = wall_content.w >= 540.f
        ? std::max(2, std::min(9, static_cast<int>((wall_content.w + layout.overview_gap) / 216.f)))
        : std::max(2, std::min(3, static_cast<int>((wall_content.w + layout.overview_gap) / 156.f)));
    layout.overview_step = std::max(0.f, (wall_content.w - (layout.overview_columns - 1) * layout.overview_gap) / layout.overview_columns);
    if (state.favorites_view) {
        layout.overview = {};
        const float size = stage_content.h >= 200.f ? std::min({132.f, std::max(72.f, content.w * .22f), stage_content.h * .22f}) : 0.f;
        if (size > 0.f) {
            layout.stage_art = {content.x, content.y + 2.f, size, size};
            const float meta_x = layout.stage_art.right() + (content.w >= 460.f ? 24.f : 14.f);
            const float meta_w = std::max(80.f, content.right() - meta_x);
            const float btn_h = size >= 110.f ? 38.f : 34.f;
            const float act_y = std::max(layout.stage_art.y + (meta_w < 200.f ? 44.f : 62.f), layout.stage_art.bottom() - btn_h);
            layout.stage_meta = {meta_x, layout.stage_art.y, meta_w, std::max(size, (act_y + btn_h) - layout.stage_art.y)};
            layout.gallery_play = {meta_x, act_y, meta_w >= 160.f ? 112.f : 38.f, btn_h};
            const float sep_y = std::max(layout.stage_art.bottom(), layout.stage_meta.bottom()) + (size >= 110.f ? 20.f : 14.f);
            layout.track_header = {content.x, sep_y, content.w, content.w >= 460.f ? 36.f : 28.f};
            const float rows_y = layout.track_header.bottom() + 4.f;
            const float row_inset = content.w >= 460.f ? 8.f : 0.f;
            const float fav_bottom = floating_dock ? (stage_content_bottom - 4.f) : (content.bottom() - (content.w >= 460.f ? 8.f : 0.f));
            layout.track_rows = {content.x + row_inset, rows_y, content.w - row_inset * 2.f,
                std::max(0.f, fav_bottom - rows_y)};
        } else {
            layout.track_header = {content.x, content.y, content.w, 30.f};
            const float rows_y = layout.track_header.bottom() + 6.f;
            const float fav_bottom = floating_dock ? (stage_content_bottom - 4.f) : content.bottom();
            layout.track_rows = {content.x - 4.f, rows_y, content.w + 8.f, std::max(0.f, fav_bottom - rows_y)};
        }
    } else if (tracks_view) {
        const bool wide_detail = content.w >= 460.f;
        const bool short_detail = stage_content.h < (wide_detail ? 440.f : 350.f);
        const float max_detail_w = 1480.f;
        const float detail_w = std::max(120.f, std::min(content.w, max_detail_w));
        const float detail_left = content.x + std::round((content.w - detail_w) * .5f);
        const float detail_right = detail_left + detail_w;
        const bool flagship_hero = detail_w >= 640.f && !short_detail && stage_content.h >= 420.f;
        layout.detail_split = false;
        layout.detail_mode_bar = {};
        layout.detail_mode_vinyl = {};
        layout.detail_mode_sleeve = {};
        if (flagship_hero) {
            // Refined Proportioned Editorial Studio Detail:
            // Compact balanced 2-Part Hero (Trimmed LP Jacket + Vinyl Peek | Crisp Title, Specs & Actions)
            // giving generous room to the Translucent Tracklist Sheet below
            const float cover_sz = std::round(std::clamp(std::min({detail_w * .245f, stage_content.h * .28f, 204.f}), 162.f, 204.f));
            const float hero_y = content.y + 4.f;
            layout.stage_art = {detail_left, hero_y, cover_sz, cover_sz};
            layout.detail_deck = {};
            layout.detail_platter = {};

            const float vinyl_peek = (detail_w >= 680.f && cover_sz >= 158.f)
                ? std::round(std::clamp(cover_sz * .195f, 32.f, 42.f))
                : 0.f;
            const float meta_x = layout.stage_art.right() + vinyl_peek + 24.f;
            const float meta_w = std::max(240.f, detail_right - meta_x);
            const float btn_h = 34.f;
            const float act_y = layout.stage_art.bottom() - btn_h;
            layout.stage_meta = {meta_x, hero_y, meta_w, cover_sz};

            const float gap = 10.f;
            const float play_w = meta_w >= 250.f ? 92.f : btn_h;
            const float shuf_w = meta_w >= 336.f ? 82.f : btn_h;
            const float del_w = 34.f;
            layout.gallery_play = {meta_x, act_y, play_w, btn_h};
            layout.tracks_expand = {layout.gallery_play.right() + gap, act_y, shuf_w, btn_h};
            layout.track_toggle = {};
            const float del_x = std::max(layout.tracks_expand.right() + 10.f, layout.stage_meta.right() - del_w);
            if (del_x + del_w <= layout.stage_meta.right() + .5f) {
                layout.album_delete = {del_x, act_y + (btn_h - del_w) * .5f, del_w, del_w};
            }
            layout.album_prev = {};
            layout.album_next = {};

            const float sep_y = layout.stage_art.bottom() + 16.f;
            layout.track_header = {detail_left, sep_y, detail_w, 36.f};
            const float rows_y = layout.track_header.bottom() + 6.f;
            const float rows_bottom = floating_dock ? (stage_content_bottom - 4.f) : content.bottom();
            layout.track_rows = {detail_left, rows_y, detail_w, std::max(0.f, rows_bottom - rows_y)};
        } else {
            const float size = stage_content.h >= 210.f
                ? (short_detail ? 56.f
                                : std::round(std::min({172.f, std::max(108.f, content.w * .22f), stage_content.h * .25f})))
                : 0.f;
            if (size > 0.f) {
                const bool hero_mode = wide_detail && !short_detail;
                const float vinyl_peek = (hero_mode && size >= 140.f && detail_w >= 540.f) ? 24.f : 0.f;
                layout.stage_art = {detail_left, content.y + (hero_mode ? 4.f : 2.f), size, size};
                const float meta_x = layout.stage_art.right() + vinyl_peek + (hero_mode ? 22.f : 14.f);
                const float meta_w = std::max(80.f, detail_right - meta_x);
                if (short_detail) {
                    constexpr float button_size = 32.f;
                    constexpr float button_gap = 8.f;
                    constexpr float meta_min = 112.f;
                    constexpr float labeled_play_width = 92.f;
                    const float button_step = button_size + button_gap;
                    const int actions = std::clamp(static_cast<int>((meta_w - meta_min) / button_step), 1, 3);
                    const float play_w = meta_w >= meta_min + actions * button_step + labeled_play_width - button_size
                        ? labeled_play_width : button_size;
                    const float act_x = detail_right - play_w - (actions - 1) * button_step;
                    const float act_y = layout.stage_art.cy() - button_size * .5f;
                    layout.stage_meta = {meta_x, layout.stage_art.y, meta_w, size};
                    layout.gallery_play = {act_x, act_y, play_w, button_size};
                    layout.track_toggle = {};
                    if (actions >= 2) layout.tracks_expand = {layout.gallery_play.right() + button_gap, act_y, button_size, button_size};
                    if (actions == 3) layout.album_delete = {layout.tracks_expand.right() + button_gap, act_y, button_size, button_size};
                } else {
                    const float btn_h = size >= 156.f ? 34.f : (size >= 118.f ? 32.f : 30.f);
                    const float min_act_offset = meta_w < 220.f ? 62.f : (size >= 156.f ? 136.f : 86.f);
                    const float act_y = std::max(layout.stage_art.y + min_act_offset, layout.stage_art.bottom() - btn_h);
                    layout.stage_meta = {meta_x, layout.stage_art.y, meta_w, std::max(size, (act_y + btn_h) - layout.stage_art.y)};
                    const float play_w = meta_w >= 170.f ? (btn_h >= 34.f ? 88.f : 82.f) : btn_h;
                    const float shuf_w = (hero_mode && meta_w >= 310.f) ? 80.f : btn_h;
                    const float gap = 10.f;
                    layout.gallery_play = {meta_x, act_y, play_w, btn_h};
                    layout.track_toggle = {};
                    float ax = layout.gallery_play.right() + gap;
                    if (meta_w >= play_w + gap + shuf_w) {
                        layout.tracks_expand = {ax, act_y, shuf_w, btn_h};
                        ax = layout.tracks_expand.right() + gap;
                    }
                    if (!layout.tracks_expand.empty() && ax + btn_h <= layout.stage_meta.right() + .5f) {
                        const float del_w = hero_mode ? 34.f : btn_h;
                        const float del_x = hero_mode
                            ? std::max(ax + 6.f, layout.stage_meta.right() - del_w)
                            : ax;
                        if (del_x + del_w <= layout.stage_meta.right() + .5f) {
                            layout.album_delete = {del_x, act_y + (btn_h - del_w) * .5f, del_w, del_w};
                        }
                    }
                }
                layout.album_prev = {};
                layout.album_next = {};
                const float sep_y = std::max(layout.stage_art.bottom(), layout.stage_meta.bottom()) + (short_detail ? 8.f : 14.f);
                layout.track_header = {detail_left, sep_y, detail_w, hero_mode ? 34.f : 26.f};
                const float rows_y = layout.track_header.bottom() + (hero_mode ? 6.f : 4.f);
                const float rows_bottom = floating_dock ? (stage_content_bottom - 4.f) : content.bottom();
                layout.track_rows = {detail_left, rows_y, detail_w, std::max(0.f, rows_bottom - rows_y)};
            } else {
                layout.track_header = {detail_left, content.y, detail_w, 28.f};
                layout.album_prev = {};
                layout.album_next = {};
                const float rows_y = layout.track_header.bottom() + 6.f;
                const float rows_bottom = floating_dock ? (stage_content_bottom - 4.f) : content.bottom();
                layout.track_rows = {detail_left - 4.f, rows_y, detail_w + 8.f, std::max(0.f, rows_bottom - rows_y)};
            }
        }
    } else if (list_mode) {
        layout.overview = {};
        layout.track_header = {content.x, content.y, content.w, content.w >= 460.f ? 34.f : 28.f};
        const float rows_y = layout.track_header.bottom() + 4.f;
        const float rows_bottom = floating_dock ? (stage_content_bottom - 4.f) : content.bottom();
        layout.track_rows = {content.x, rows_y, content.w, std::max(0.f, rows_bottom - rows_y)};
    } else if (!wall) {
        const Rect cf = stage_content;
        const bool wide = cf.w >= 550.f;
        layout.horizontal_gallery = cf.h < (wide ? 280.f : 230.f);
        if (layout.horizontal_gallery) {
            const float size = std::min({164.f, cf.w * .39f, cf.h - 44.f});
            layout.gallery_art = {cf.x, cf.cy() - (size + 36.f) * .5f, size, size};
            layout.cover_stage = layout.gallery_art;
            const float x = layout.gallery_art.right() + 14.f;
            layout.gallery_caption = {x, cf.cy() - 50.f, cf.right() - x, 54.f};
            layout.gallery_play = {x, layout.gallery_caption.bottom() + 6.f, 36.f, 36.f};
            layout.track_toggle = {};
            layout.tracks_expand = {layout.gallery_play.right() + 8.f, layout.gallery_play.y + 2.f, 32.f, 32.f};
            layout.album_prev = {layout.gallery_art.cx() - 34.f, layout.gallery_art.bottom() + 4.f, 32.f, 32.f};
            layout.album_next = {layout.gallery_art.cx() + 2.f, layout.album_prev.y, 32.f, 32.f};
        } else if (cf.w >= 580.f) {
            // Monumental 3D Flow Showcase: commanding hero jacket + crisp mirror reflection + exhibition placard, actions & index strip
            const float caption_gap = 28.f;
            const float caption_h = 76.f;
            const float act_gap = 12.f;
            const float act_h = 34.f;
            const float dots_pad = 34.f;
            const float total_below = caption_gap + caption_h + act_gap + act_h + dots_pad;
            const float size = std::round(std::min({520.f, cf.w * .47f, cf.h * .615f, cf.h - total_below}));
            const float group_h = size + total_below;
            const float y = cf.y + std::max(4.f, (cf.h - group_h) * .36f);
            layout.cover_stage = {cf.x, y, cf.w, size};
            layout.gallery_art = {cf.cx() - size * .5f, y, size, size};
            layout.gallery_caption = {cf.x + 32.f, layout.gallery_art.bottom() + caption_gap, cf.w - 64.f, caption_h};
            const float act_y = layout.gallery_caption.bottom() + act_gap;
            const float play_w = 92.f;
            const float tracks_w = 84.f;
            const float act_sep = 10.f;
            const float bar_w = play_w + act_sep + tracks_w;
            const float bar_x = cf.cx() - bar_w * .5f;
            layout.gallery_play = {bar_x, act_y, play_w, act_h};
            layout.tracks_expand = {layout.gallery_play.right() + act_sep, act_y, tracks_w, act_h};
            layout.track_toggle = {};
            layout.gallery_now_playing = {};
            const float arrow_inset = std::min(24.f, std::max(18.f, header_pad * .82f));
            constexpr float arrow_sz = 40.f;
            const float max_arrow_reach = std::max(440.f, size * 1.48f);
            const float prev_x = std::max(layout.main_panel.x + arrow_inset, std::round(cf.cx() - max_arrow_reach - arrow_sz));
            const float next_x = std::min(layout.main_panel.right() - arrow_inset - arrow_sz, std::round(cf.cx() + max_arrow_reach));
            layout.album_prev = {prev_x, std::round(layout.gallery_art.cy() - arrow_sz * .5f), arrow_sz, arrow_sz};
            layout.album_next = {next_x, std::round(layout.gallery_art.cy() - arrow_sz * .5f), arrow_sz, arrow_sz};
        } else {
            const float caption_h = 68.f;
            const float gap = 18.f;
            const float act_h = 34.f;
            const float controls_h = gap + caption_h + 12.f + act_h;
            const float size = std::min({276.f, cf.w * .70f, cf.h * .62f, cf.h - controls_h});
            const float group_h = size + controls_h;
            const float y = cf.y + std::max(4.f, (cf.h - group_h) * .38f);
            layout.cover_stage = {cf.x, y, cf.w, size};
            layout.gallery_art = {cf.cx() - size * .5f, y, size, size};
            layout.gallery_caption = {cf.x + 6.f, layout.gallery_art.bottom() + gap, cf.w - 12.f, caption_h};
            const float controls_y = layout.gallery_caption.bottom() + 10.f;
            layout.track_toggle = {};
            layout.gallery_now_playing = {};
            if (cf.w >= 300.f) {
                const float play_w = 80.f;
                const float exp_w = 34.f;
                const float nav_w = 32.f;
                const float g = 8.f;
                const float total = nav_w + g + play_w + g + exp_w + g + nav_w;
                float x = cf.cx() - total * .5f;
                layout.album_prev = {x, controls_y + 1.f, nav_w, 32.f}; x += nav_w + g;
                layout.gallery_play = {x, controls_y, play_w, 34.f}; x += play_w + g;
                layout.tracks_expand = {x, controls_y, exp_w, 34.f}; x += exp_w + g;
                layout.album_next = {x, controls_y + 1.f, nav_w, 32.f};
            } else {
                const float play_w = 38.f;
                const float exp_w = 34.f;
                const float nav_w = 32.f;
                const float g = 8.f;
                const float total = nav_w + g + play_w + g + exp_w + g + nav_w;
                float x = cf.cx() - total * .5f;
                layout.album_prev = {x, controls_y + 2.f, nav_w, 32.f}; x += nav_w + g;
                layout.gallery_play = {x, controls_y, play_w, 36.f}; x += play_w + g;
                layout.tracks_expand = {x, controls_y + 1.f, exp_w, 34.f}; x += exp_w + g;
                layout.album_next = {x, controls_y + 2.f, nav_w, 32.f};
            }
        }
    }

    if (show_right_panel) {
        const bool spectrum = state.amber_options.spectrum && right_height >= 360.f;
        // Organic Spectrum & Stereo Filaments nested symmetrically inside the rounded Right Optical-Glass Card
        // Keep full inner content width during slide animation so lyrics & spectrum glide smoothly without reflow jitter
        const float inner_w = std::max(120.f, full_right_width - 42.f);
        const float plot_height = spectrum ? std::round(std::clamp(right_height * .255f, 172.f, 248.f)) : 0.f;
        const float vu_height = 26.f;
        const float gap = 6.f;
        const float instrument_height = spectrum ? (plot_height + gap + vu_height) : vu_height;
        const float instrument_floor = (floating_dock && !dock_fits_middle) ? dock_y : right_height;
        const float instrument_top = instrument_floor - instrument_height - 21.f;
        layout.meter_panel = {right_x + 18.f, instrument_top, inner_w, instrument_height};
        layout.meter_face = {layout.meter_panel.x, layout.meter_panel.bottom() - vu_height, layout.meter_panel.w, vu_height};
        if (spectrum) {
            layout.spectrum_panel = {layout.meter_panel.x, instrument_top, layout.meter_panel.w, plot_height};
            layout.spectrum_plot = layout.spectrum_panel;
        }
        if (state.amber_options.lyrics && !focus_lyrics) {
            layout.lyrics_panel = {right_x, 0.f, right_width, right_height};
            // Top-right aligned header matching main_header vertical baseline ([Search] + fixed [›|] collapse)
            layout.lyrics_header = {layout.meter_panel.x, layout.main_header.y, layout.meter_panel.w, chip_sz};
            const float lyrics_top = layout.lyrics_header.bottom() + 4.f;
            // Dissolve trailing lyrics smoothly all the way into the spectrum air (zero dividing gap or block)
            const float lyrics_bottom = spectrum
                ? std::max(lyrics_top + 60.f, layout.meter_face.y - 16.f)
                : (instrument_top - 10.f);
            layout.lyrics_rows = {layout.meter_panel.x, lyrics_top, layout.meter_panel.w,
                std::max(0.f, lyrics_bottom - lyrics_top)};
        }
    }

    // Integrated Stage Console: identical vertical baseline & proportions across browsing and Focus Lyrics;
    // horizontally centered in the Center Card when browsing and centered in the full window in Focus Lyrics.
    const float center_left_pad = dock_fits_middle ? 4.f : 0.f;
    const float center_right_pad = dock_fits_middle ? (dock_show_right ? 4.f : 8.f) : 0.f;
    const float span_x = focus_lyrics
        ? 0.f
        : (dock_fits_middle ? (middle_x + center_left_pad) : (dock_full_left ? left_width : 0.f));
    const float span_w = focus_lyrics
        ? layout.width
        : (dock_fits_middle
            ? std::max(0.f, dock_middle_width - center_left_pad - center_right_pad)
            : std::max(0.f, layout.width - span_x));
    float dock_x = span_x;
    float dock_w = span_w;
    if (focus_lyrics && floating_dock) {
        const float max_dock = 720.f;
        const float inner_pad = span_w >= 820.f ? 28.f : (span_w >= 740.f ? 14.f : 6.f);
        dock_w = std::min(std::max(0.f, span_w - inner_pad * 2.f), max_dock);
        dock_x = std::round((layout.width - dock_w) * .5f);
    } else if (dock_fits_middle) {
        const float max_dock = 720.f;
        const float inner_pad = span_w >= 820.f ? 28.f : (span_w >= 740.f ? 14.f : 6.f);
        float target_w = std::min(std::max(0.f, span_w - inner_pad * 2.f), max_dock);
        // Reserve clean inline room for the bottom-right locate button on 1000..1300px windows (e.g. 1080p@150%)
        const float loc_sz_est = compact_dock ? 34.f : 38.f;
        const float loc_mr_est = compact_dock ? 8.f : 14.f;
        const float inline_cap = span_w - 2.f * (loc_sz_est + loc_mr_est + 14.f);
        if (inline_cap >= 640.f && inline_cap < target_w) {
            target_w = std::floor(inline_cap);
        }
        dock_w = target_w;
        dock_x = span_x + std::round((span_w - dock_w) * .5f);
    } else if (floating_dock && span_w > 660.f) {
        const float max_dock = 720.f;
        const float inset = std::round(std::clamp((span_w - 640.f) * .18f, 18.f, 96.f));
        dock_w = std::max(640.f, std::min(span_w - inset * 2.f, max_dock));
        dock_x = span_x + std::round((span_w - dock_w) * .5f);
    }
    layout.dock = {dock_x, dock_y, dock_w, dock_height};
    const float edge = compact_dock ? 10.f : (dock_w < 660.f ? 10.f : 12.f);
    if (single_row_dock) {
        // Unified raised suspended floating Liquid Glass capsule at dock.y-5..dock.y+51 (h=56, cy=dock.y+23)
        const float cy = layout.dock.y + 23.f;
        const bool tight_dock = dock_w < 660.f;
        const float cover_size = tight_dock ? 34.f : 38.f;
        layout.dock_cover = {layout.dock.x + edge, cy - cover_size * .5f, cover_size, cover_size};
        const float meta_x = layout.dock_cover.right() + (tight_dock ? 7.f : 9.f);
        const bool fav_beside_meta = dock_w >= 650.f;
        const float meta_w = tight_dock
            ? std::round(std::clamp(dock_w * .115f, 62.f, 76.f))
            : std::round(std::clamp(dock_w * .142f, 88.f, 108.f));
        layout.dock_meta = {meta_x, cy - 19.f, meta_w, 38.f};
        float left_end = layout.dock_meta.right();
        const float dock_btn = tight_dock ? 30.f : 32.f;
        const float fav_sz = 30.f;
        if (fav_beside_meta) {
            layout.dock_favorite = {left_end + 4.f, cy - fav_sz * .5f, fav_sz, fav_sz};
            left_end = layout.dock_favorite.right();
        }

        const float tgap = tight_dock ? 3.f : 4.f;
        const float play_sz = tight_dock ? 40.f : 42.f;
        const float trans_btn = 30.f;
        const float trans_x = left_end + (tight_dock ? 6.f : 12.f);
        layout.dock_prev = {trans_x, cy - trans_btn * .5f, trans_btn, trans_btn};
        layout.dock_play = {layout.dock_prev.right() + tgap, cy - play_sz * .5f, play_sz, play_sz};
        layout.dock_next = {layout.dock_play.right() + tgap, cy - trans_btn * .5f, trans_btn, trans_btn};
        layout.dock_theme = {};
        layout.dock_volume_slider = {};
        layout.dock_inline_volume_slider = {};

        const float btn = dock_btn;
        const float btn_gap = tight_dock ? 2.f : 3.f;
        const int util_count = fav_beside_meta ? 4 : 5;
        const float util_w = btn * util_count + btn_gap * (util_count - 1);
        const float tools_x = layout.dock.right() - edge - util_w;
        layout.utility_panel = {tools_x, cy - btn * .5f, util_w, btn};
        float ux = tools_x;
        if (!fav_beside_meta) {
            layout.dock_favorite = {ux, cy - btn * .5f, btn, btn};
            ux += btn + btn_gap;
        }
        layout.dock_order = {ux, cy - btn * .5f, btn, btn}; ux += btn + btn_gap;
        layout.dock_lyrics = {ux, cy - btn * .5f, btn, btn}; ux += btn + btn_gap;
        layout.dock_queue = {ux, cy - btn * .5f, btn, btn}; ux += btn + btn_gap;
        layout.dock_volume = {ux, cy - btn * .5f, btn, btn};

        const float scrub_pad = tight_dock ? 5.f : 10.f;
        const float scrub_left = layout.dock_next.right() + scrub_pad;
        const float scrub_right = tools_x - scrub_pad;
        const bool long_track = state.playback.duration >= 3600.0;
        const float time_w = long_track ? 48.f : (state.show_time_remaining ? 42.f : 34.f);
        const float time_gap = tight_dock ? 3.f : 5.f;
        layout.time_current = {scrub_left, cy - 11.f, time_w, 22.f};
        layout.time_total = {std::max(layout.time_current.right() + time_gap * 2.f, scrub_right - time_w), cy - 11.f, time_w, 22.f};
        layout.scrubber = {layout.time_current.right() + time_gap, cy - 18.f,
            std::max(0.f, layout.time_total.x - layout.time_current.right() - time_gap * 2.f), 36.f};
    } else {
        const float dock_edge = layout.width < 380.f ? 8.f : edge;
        const float trans_cy = layout.dock.y + 27.f;
        const float scrub_h = 24.f;
        const float scrub_y = layout.dock.y + 54.f;
        const float btn = 30.f;
        const float btn_gap = compact_dock ? 4.f : 6.f;
        const bool queue_button = layout.width >= 340.f;
        const int util_count = 2 + (queue_button ? 1 : 0);
        const float util_w = btn * util_count + btn_gap * (util_count - 1);
        const float tools_x = layout.width - dock_edge - util_w;
        layout.utility_panel = {tools_x, trans_cy - btn * .5f, util_w, btn};
        float ux = tools_x;
        layout.dock_lyrics = {ux, layout.utility_panel.y, btn, btn};
        ux += btn + btn_gap;
        if (queue_button) {
            layout.dock_queue = {ux, layout.utility_panel.y, btn, btn};
            ux += btn + btn_gap;
        }
        layout.dock_volume = {ux, layout.utility_panel.y, btn, btn};
        layout.dock_theme = {};
        if (compact_dock) {
            const float tgap = layout.width < 380.f ? 4.f : 6.f;
            layout.dock_cover = {dock_edge, trans_cy - 16.f, 32.f, 32.f};
            layout.dock_prev = {layout.dock_cover.right() + (layout.width < 380.f ? 6.f : 10.f), trans_cy - 15.f, 30.f, 30.f};
            layout.dock_play = {layout.dock_prev.right() + tgap, trans_cy - 20.f, 40.f, 40.f};
            layout.dock_next = {layout.dock_play.right() + tgap, trans_cy - 15.f, 30.f, 30.f};
            float left_aux = layout.dock_next.right();
            if (left_aux + tgap + 30.f + 4.f <= tools_x) {
                layout.dock_order = {left_aux + tgap, trans_cy - 15.f, 30.f, 30.f};
                left_aux = layout.dock_order.right();
            }
            if (left_aux + tgap + 30.f + 4.f <= tools_x) {
                layout.dock_favorite = {left_aux + tgap, trans_cy - 15.f, 30.f, 30.f};
            }
        } else {
            const float cx = layout.width * .5f;
            layout.dock_play = {cx - 21.f, trans_cy - 21.f, 42.f, 42.f};
            layout.dock_prev = {layout.dock_play.x - 8.f - 30.f, trans_cy - 15.f, 30.f, 30.f};
            layout.dock_next = {layout.dock_play.right() + 8.f, trans_cy - 15.f, 30.f, 30.f};
            layout.dock_cover = {dock_edge, trans_cy - 18.f, 36.f, 36.f};
            const float meta_x = layout.dock_cover.right() + 10.f;
            layout.dock_meta = {meta_x, trans_cy - 18.f, std::max(40.f, layout.dock_prev.x - meta_x - 10.f), 36.f};
            float right_aux = layout.dock_next.right();
            if (right_aux + 38.f <= tools_x) {
                layout.dock_order = {right_aux + 8.f, trans_cy - 15.f, 30.f, 30.f};
                right_aux = layout.dock_order.right();
            }
            if (right_aux + 38.f <= tools_x)
                layout.dock_favorite = {right_aux + 8.f, trans_cy - 15.f, 30.f, 30.f};
        }
        const bool long_track = state.playback.duration >= 3600.0;
        const float time_w = long_track ? 48.f : (state.show_time_remaining ? 42.f : 36.f);
        layout.time_current = {dock_edge, scrub_y, time_w, scrub_h};
        layout.time_total = {layout.width - dock_edge - time_w, scrub_y, time_w, scrub_h};
        layout.scrubber = {layout.time_current.right() + 8.f, scrub_y,
            std::max(100.f, layout.time_total.x - layout.time_current.right() - 16.f), scrub_h};
    }
    if (state.vol_open) {
        // Sculpted vertical volume popover anchored cleanly above the floating dock (includes Mute & Signal Path/Output switcher)
        const float pop_w = 48.f;
        const float dock_top_vis = single_row_dock ? (dock_y - 5.f) : dock_y;
        const bool show_output_btn = dock_top_vis >= 220.f;
        const float pop_h = std::min(show_output_btn ? 212.f : 176.f, std::max(120.f, dock_top_vis - 20.f));
        const float x = std::clamp(layout.dock_volume.cx() - pop_w * .5f, 10.f, std::max(10.f, layout.width - 10.f - pop_w));
        const float y = std::max(10.f, dock_top_vis - pop_h - 10.f);
        layout.volume_popup = {x, y, pop_w, pop_h};
        if (show_output_btn && pop_h >= 186.f) {
            layout.volume_output = {x + (pop_w - 32.f) * .5f, layout.volume_popup.bottom() - 37.f, 32.f, 32.f};
            layout.volume_mute = {x + (pop_w - 32.f) * .5f, layout.volume_output.y - 36.f, 32.f, 32.f};
        } else {
            layout.volume_output = {};
            layout.volume_mute = {x + (pop_w - 32.f) * .5f, layout.volume_popup.bottom() - 37.f, 32.f, 32.f};
        }
        layout.dock_volume_slider = {x + 8.f, y + 30.f, pop_w - 16.f, std::max(44.f, layout.volume_mute.y - (y + 38.f))};
    }
    if (state.queue_open) {
        const float pop_w = std::min(370.f, layout.width - 24.f);
        const float dock_top_vis = single_row_dock ? (dock_y - 5.f) : dock_y;
        const float pop_h = std::min(408.f, dock_top_vis - 22.f);
        const float qx = std::clamp(layout.dock.right() - pop_w - 8.f, 12.f, std::max(12.f, layout.width - pop_w - 12.f));
        layout.queue_popup = {qx, dock_top_vis - pop_h - 10.f, pop_w, pop_h};
        layout.queue_rows = {layout.queue_popup.x + 12.f, layout.queue_popup.y + 50.f, pop_w - 27.f, std::max(0.f, pop_h - 62.f)};
        layout.queue_scrollbar = {layout.queue_rows.right() + 3.f, layout.queue_rows.y, 6.f, layout.queue_rows.h};
    }

    if (focus_lyrics) {
        layout.main_panel = {0.f, 0.f, layout.width, full_height};
        layout.lyrics_stage = {36.f, 84.f, layout.width - 72.f, std::max(0.f, body_height - 96.f)};
        layout.lyrics_close = {22.f, 18.f, 36.f, 36.f};
        layout.fullscreen_btn = {layout.width - 58.f, 18.f, 36.f, 36.f};
        layout.lyrics_header = {};
        layout.search_btn = {};
        layout.dock_settings = {};
        layout.stage_art = {};
        if (layout.width >= 900.f && body_height >= 400.f) {
            // Keep 2-column immersive lyrics centered within a comfortable max width on 2K/4K/ultrawide displays
            const float stage_w = std::min(layout.width, 1680.f);
            const float stage_x = std::round((layout.width - stage_w) * .5f);
            const float left = stage_w * .43f;
            const bool show_spec = state.amber_options.spectrum && body_height >= 540.f;
            const float extra_h = show_spec ? 132.f : 0.f;
            const float art_cap = body_height >= 860.f ? 460.f : 404.f;
            const float size = std::min({art_cap, left - 68.f, body_height - 168.f - extra_h});
            const float meta_h = 74.f;
            const float group_h = size + 24.f + meta_h + extra_h;
            const float top_y = std::max(54.f, body_height * .485f - group_h * .5f);
            layout.stage_art = {stage_x + (left - size) * .5f, top_y, size, size};
            layout.stage_meta = {layout.stage_art.x, layout.stage_art.bottom() + 24.f, size, meta_h};
            if (show_spec) {
                const float spec_w = std::min(left - 44.f, size + 56.f);
                layout.meter_panel = layout.spectrum_panel = layout.spectrum_plot = {
                    stage_x + (left - spec_w) * .5f, layout.stage_meta.bottom() + 18.f, spec_w, 98.f};
                layout.meter_face = {};
            }
            layout.lyrics_stage = {stage_x + left + 40.f, 44.f, stage_w - left - 84.f, std::max(120.f, body_height - 68.f)};
        }
    }
    const float active_lyric_sz = focus_lyrics ? state.focus_lyric_font_size : state.lyric_font_size;
    layout.lyric_step = (focus_lyrics ? 52.f : 28.f) * std::clamp(active_lyric_sz / 30.f, .7f, 2.0f);
    if (rail_narrow && state.drawer_open && !focus_lyrics) {
        layout.rail = false;
        layout.playlist_step = 42.f;
        layout.playlist_panel = {0.f, 0.f, layout.width, body_height};
        layout.playlist_global_bar = {0.f, 0.f, layout.width, 54.f};
        layout.playlist_add_btn = {layout.width - 16.f - 32.f, 15.f, 32.f, 32.f};
        layout.search_btn = {layout.playlist_add_btn.x - 8.f - 32.f, 15.f, 32.f, 32.f};
        layout.sidebar_toggle = {14.f, 15.f, std::max(84.f, layout.search_btn.x - 20.f), 32.f};
        layout.playlist_favorites = {12.f, 60.f, layout.width - 24.f, 38.f};
        layout.playlist_header = {16.f, 104.f, layout.width - 32.f, 4.f};
        const float footer_y = std::max(140.f, body_height - 48.f);
        layout.dock_settings = {14.f, footer_y + 7.f, 34.f, 34.f};
        layout.playlist_rows = {12.f, 112.f, layout.width - 24.f, std::max(0.f, footer_y - 8.f - 112.f)};
    }
    if (state.creating_playlist) {
        layout.playlist_create = {layout.playlist_rows.x, layout.playlist_rows.y, layout.playlist_rows.w, std::min(36.f, layout.playlist_rows.h)};
        const float reserved = std::min(42.f, layout.playlist_rows.h);
        layout.playlist_rows.y += reserved;
        layout.playlist_rows.h -= reserved;
    }
    if (layout.playlist_rows.h < 36.f) layout.playlist_rows.h = 0.f;
    // Anchor playlist scrollbar cleanly INSIDE the floating glass navigation card (never outside its right rim)
    const bool drawer_mode = rail_narrow && state.drawer_open && !focus_lyrics;
    const float pl_sb_w = layout.rail ? 2.5f : 3.5f;
    const float pl_sb_x = drawer_mode
        ? (layout.playlist_panel.right() - 8.f)
        : (layout.rail ? (layout.playlist_panel.right() - 8.5f) : (layout.playlist_panel.right() - 9.5f));
    const float pl_sb_pad = layout.playlist_rows.h >= 24.f ? 4.f : 0.f;
    layout.playlist_scrollbar = {pl_sb_x, layout.playlist_rows.y + pl_sb_pad, pl_sb_w,
        std::max(0.f, layout.playlist_rows.h - pl_sb_pad * 2.f)};
    constexpr float scrollbar_width = 16.f;
    const float visible_right = width > 0.f ? std::min(width, layout.main_panel.right()) : layout.main_panel.right();
    const float center_card_r = visible_right - (show_right_panel ? 4.f : (floating_dock ? 8.f : 6.f));
    const float scrollbar_right = center_card_r - (compact_dock ? 4.f : 8.f);
    const float scrollbar_left = scrollbar_right - scrollbar_width;
    if (!focus_lyrics && layout.main_panel.w >= 120.f && layout.main_panel.h >= 120.f) {
        const float loc_sz = compact_dock ? 34.f : 38.f;
        const float loc_mr = compact_dock ? 8.f : 14.f;
        const float loc_x = std::max(layout.main_panel.x + 10.f, center_card_r - loc_mr - loc_sz);
        const bool beside_dock = dock_fits_middle && single_row_dock && !layout.dock.empty() &&
            (layout.dock.right() + 12.f <= loc_x);
        const float loc_y = beside_dock
            ? std::min(layout.height - 12.f - loc_sz, layout.dock.y + 23.f - loc_sz * .5f)
            : std::max(layout.main_header.bottom() + 8.f, center_card_bottom - (compact_dock ? 6.f : 4.f) - loc_sz);
        layout.locate_btn = {loc_x, loc_y, loc_sz, loc_sz};
    }
    if (!focus_lyrics && !layout.overview.empty()) {
        // Anchor Overview scrollbar cleanly inside the Center Floating Glass Card's right inner gutter
        const float sb_w = 4.f;
        const float sb_x = std::max(layout.overview.right() + 6.f, center_card_r - 10.f - sb_w);
        const float sb_y = layout.overview.y + 4.f;
        const float sb_bottom = !layout.locate_btn.empty()
            ? std::min(layout.overview.bottom() - 4.f, layout.locate_btn.y - 10.f)
            : (layout.overview.bottom() - 4.f);
        if (sb_bottom > sb_y + 24.f) {
            layout.overview_scrollbar = {sb_x, sb_y, sb_w, sb_bottom - sb_y};
        }
    }
    if (!focus_lyrics && !layout.track_rows.empty() && scrollbar_left > layout.track_rows.x + 2.f) {
        if (!layout.locate_btn.empty() && layout.locate_btn.y < layout.track_rows.bottom() &&
            layout.track_rows.h >= layout.locate_btn.h + 110.f) {
            const float clear_h = layout.locate_btn.y - 6.f - layout.track_rows.y;
            if (clear_h >= 100.f) layout.track_rows.h = clear_h;
        }
        // Center Track Detail / Favorites Tracklist Sheet symmetrically in the Center Card (ignoring ghosted locate_btn)
        // and nest track_scrollbar cleanly INSIDE the sheet's right edge.
        float sb_h = layout.track_rows.h;
        if (!layout.locate_btn.empty() && layout.locate_btn.y < layout.track_rows.bottom()) {
            const float clear_sb_h = layout.locate_btn.y - 8.f - layout.track_rows.y;
            if (clear_sb_h >= 24.f) sb_h = std::min(sb_h, clear_sb_h);
        }
        const float outer_right = std::min(layout.track_rows.right(), center_card_r - 4.f);
        const float inner_sb_x = outer_right - scrollbar_width - 2.f;
        if (inner_sb_x >= layout.track_rows.x + 182.f) {
            layout.track_rows.w = std::max(0.f, inner_sb_x - 2.f - layout.track_rows.x);
            if (!layout.track_header.empty())
                layout.track_header.w = std::min(layout.track_header.w, outer_right - layout.track_header.x);
            layout.track_scrollbar = {inner_sb_x, layout.track_rows.y, scrollbar_width, sb_h};
        } else {
            const float row_right_limit = scrollbar_left - 2.f;
            layout.track_rows.w = std::min(layout.track_rows.w, row_right_limit - layout.track_rows.x);
            if (!layout.track_header.empty())
                layout.track_header.w = std::min(layout.track_header.w, layout.track_rows.right() - layout.track_header.x);
            layout.track_scrollbar = {layout.track_rows.right() + 2.f, layout.track_rows.y, scrollbar_width, sb_h};
        }
    }
    if (state.search_open) {
        layout.search_step = 54.f;
        const float max_w = std::max(240.f, layout.width - 28.f);
        const float pop_w = std::clamp(layout.width * 0.44f, std::min(340.f, max_w), std::min(580.f, max_w));
        const float input_h = 54.f;
        const bool show_chips = layout.height >= 260.f && pop_w >= 260.f;
        const float chip_band_h = show_chips ? 36.f : 0.f;
        const float max_body_h = std::max(layout.search_step * 2.f, layout.height * 0.64f - input_h - chip_band_h - 16.f);
        const float max_rows = std::clamp(std::floor(max_body_h / layout.search_step), 2.f, 7.f);
        const float body_h = state.search_results.empty()
            ? 68.f
            : (std::min(static_cast<float>(state.search_results.size()), max_rows) * layout.search_step + 12.f);
        const float pop_h = std::min(input_h + chip_band_h + body_h, std::max(120.f, layout.height - 40.f));
        const float px = (layout.width - pop_w) * 0.5f;
        const float py = std::clamp(layout.height * 0.14f, 20.f, std::max(20.f, layout.height - pop_h - 20.f));
        layout.search_popup = {px, py, pop_w, pop_h};
        layout.search_clear = {px + pop_w - 40.f, py + 12.f, 30.f, 30.f};
        layout.search_input = {px + 46.f, py + 11.f, std::max(40.f, layout.search_clear.x - (px + 46.f) - 8.f), 32.f};
        layout.search_filter_chips = {};
        if (show_chips) {
            const bool en = is_english_ui(state);
            const float widths[3] = {en ? 50.f : 52.f, 64.f, en ? 68.f : 52.f};
            float cx = px + 14.f;
            const float cy = py + input_h + 7.f;
            for (size_t i = 0; i < 3; ++i) {
                layout.search_filter_chips[i] = {cx, cy, widths[i], 24.f};
                cx += widths[i] + 6.f;
            }
        }
        const float rows_y = py + input_h + chip_band_h + 4.f;
        layout.search_rows = {px + 8.f, rows_y, pop_w - 16.f, std::max(0.f, (py + pop_h) - rows_y - 6.f)};
        layout.search_scrollbar = {layout.search_rows.right() - 4.f, layout.search_rows.y + 4.f, 3.f,
            std::max(0.f, layout.search_rows.h - 8.f)};
    }
    return layout;
}

AmberLayout compute_amber_layout(float width, float height, bool lyrics_visible) {
    State state;
    state.lyrics_visible = lyrics_visible;
    return compute_amber_layout(width, height, state);
}

float amber_lyric_scroll_base(const State& state, Rect viewport, float step) {
    if (!state.lyrics_synced || state.lyrics.empty()) return 0.f;
    double sweep = 0.0;
    const int active = active_lyric_index(state.lyrics, std::max(0.0, state.playback.elapsed - state.user_lyric_offset),
                                         sweep, state.playback.duration);
    const float maximum = std::max(0.f, static_cast<float>(state.lyrics.size()) * step - viewport.h);
    return std::clamp(std::max(0, active) * step - (viewport.h - step) * .45f, 0.f, maximum);
}

float amber_gallery_size(const AmberLayout& layout) {
    return layout.gallery_art.w;
}

bool album_is_multi_disc(const Album& album) {
    unsigned first_disc = 0;
    for (const auto& t : album.tracks) {
        if (t.disc > 1) return true;
        if (first_disc == 0) first_disc = t.disc;
        else if (t.disc != first_disc) return true;
    }
    return false;
}

namespace {

const Album::TrackLayout& cached_detail_track_layout(const Album& album, float track_step, float disc_header_h, bool dashboard) {
    auto& layout = album.track_layout;
    if (layout.tracks == album.tracks.data() && layout.offsets.size() == album.tracks.size() + 1 &&
        layout.step == track_step && layout.disc_header_height == disc_header_h && layout.dashboard == dashboard)
        return layout;

    layout.multi_disc = dashboard ? album_is_multi_disc(album) :
        std::any_of(album.tracks.begin(), album.tracks.end(), [](const Track& track) { return track.disc > 1; });
    layout.has_bitrate = false;
    layout.offsets.resize(album.tracks.size() + 1);
    layout.discs.clear();
    float header_space = 0.f;
    unsigned previous_disc = 0;
    for (size_t i = 0; i < album.tracks.size(); ++i) {
        const auto& track = album.tracks[i];
        const unsigned disc = dashboard ? std::max(1u, track.disc) : track.disc;
        if (layout.multi_disc && disc != previous_disc) {
            previous_disc = disc;
            header_space += disc_header_h;
            layout.discs.emplace_back(disc, i);
        }
        layout.offsets[i] = static_cast<float>(i) * track_step + header_space;
        layout.has_bitrate |= track.bitrate > 0;
    }
    layout.offsets.back() = static_cast<float>(album.tracks.size()) * track_step + header_space;
    layout.tracks = album.tracks.data();
    layout.step = track_step;
    layout.disc_header_height = disc_header_h;
    layout.dashboard = dashboard;
    return layout;
}

std::pair<size_t, size_t> visible_track_offset_range(const std::vector<float>& offsets,
    float scroll, float viewport_height, float track_step, float disc_header_h) {
    if (viewport_height <= 0.f) return {0, 0};
    const auto end = offsets.end() - 1;
    const auto first = std::lower_bound(offsets.begin(), end, scroll - track_step - 2.f);
    // A disc header can be visible while its first track is below the viewport.
    const auto last = std::upper_bound(first, end, scroll + viewport_height + disc_header_h + 4.f);
    return {static_cast<size_t>(first - offsets.begin()), static_cast<size_t>(last - offsets.begin())};
}

} // namespace

const Album::TrackLayout& amber_detail_track_layout(const Album& album, float track_step, float disc_header_h) {
    return cached_detail_track_layout(album, track_step, disc_header_h, true);
}

float amber_detail_track_y(const Album& album, size_t track_index, float track_step, float disc_header_h) {
    const auto& layout = amber_detail_track_layout(album, track_step, disc_header_h);
    if (!layout.multi_disc) return static_cast<float>(track_index) * track_step;
    return layout.offsets[std::min(track_index, album.tracks.size())];
}

float amber_detail_total_height(const Album& album, float track_step, float disc_header_h) {
    return amber_detail_track_layout(album, track_step, disc_header_h).offsets.back();
}

std::pair<size_t, size_t> visible_detail_range(const Album& album, const AmberLayout& layout, float scroll) {
    if (layout.track_rows.empty()) return {0, 0};
    const auto& tracks = amber_detail_track_layout(album, layout.track_step);
    return visible_track_offset_range(tracks.offsets, scroll, layout.track_rows.h, layout.track_step,
                                      tracks.multi_disc ? tracks.disc_header_height : 0.f);
}

namespace {

bool is_combining_diacritic(wchar_t ch) {
    return (ch >= 0x0300 && ch <= 0x036F) ||
           (ch >= 0x1AB0 && ch <= 0x1AFF) ||
           (ch >= 0x1DC0 && ch <= 0x1DFF) ||
           (ch >= 0x20D0 && ch <= 0x20FF) ||
           (ch >= 0xFE20 && ch <= 0xFE2F);
}

} // namespace

std::wstring normalize_search_text(std::wstring_view text) {
    if (text.empty()) return {};
    std::wstring current(text);
    // Fast path: pure ASCII only needs lowercase folding
    bool pure_ascii = true;
    for (wchar_t ch : current) {
        if (ch >= 0x80) { pure_ascii = false; break; }
    }
    if (pure_ascii) {
        for (wchar_t& ch : current) {
            if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch + (L'a' - L'A'));
        }
        return current;
    }

    // Fold full-width ASCII (e.g. ＡＢＣ１２３) to half-width so CJK-tagged titles match standard input.
    if (std::any_of(current.begin(), current.end(), [](wchar_t c) { return c >= 0xFF01 && c <= 0xFF5E; })) {
        for (wchar_t& ch : current) {
            if (ch >= 0xFF01 && ch <= 0xFF5E) ch = static_cast<wchar_t>(ch - 0xFEE0);
        }
    }

    if (current.size() <= INT_MAX && std::any_of(current.begin(), current.end(), [](wchar_t c) { return c >= 0x2e80; })) {
        const auto map = [&](wchar_t* output, int size) {
            return LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, current.data(), static_cast<int>(current.size()),
                                 output, size, nullptr, nullptr, 0);
        };
        const int size = map(nullptr, 0);
        if (size > 0) {
            std::wstring simp(static_cast<size_t>(size), L'\0');
            if (map(simp.data(), size) == size) current = std::move(simp);
        }
    }

    // Decompose only Latin extended characters (e.g. \u00e9 -> e + 0x0301) and strip combining diacritics,
    // leaving Japanese kana voicing (e.g. \u304c vs \u304b) intact.
    const bool has_latin_ext = std::any_of(current.begin(), current.end(), [](wchar_t ch) {
        return (ch >= 0x00C0 && ch <= 0x02AF) || (ch >= 0x1E00 && ch <= 0x1EFF) || is_combining_diacritic(ch);
    });
    if (has_latin_ext) {
        std::wstring stripped;
        stripped.reserve(current.size());
        for (wchar_t ch : current) {
            if ((ch >= 0x00C0 && ch <= 0x02AF) || (ch >= 0x1E00 && ch <= 0x1EFF)) {
                wchar_t buf[8]{};
                const int folded = FoldStringW(MAP_COMPOSITE, &ch, 1, buf, 8);
                if (folded > 0) {
                    for (int k = 0; k < folded; ++k) {
                        if (!is_combining_diacritic(buf[k])) stripped.push_back(buf[k]);
                    }
                    continue;
                }
            }
            if (!is_combining_diacritic(ch)) stripped.push_back(ch);
        }
        current = std::move(stripped);
    }
    return lower_copy(current);
}

namespace {
wchar_t cjk_pinyin_initial(wchar_t ch) {
    // Common Level-2 GB2312/GBK characters frequently appearing in CJK music metadata
    switch (ch) {
    case 0x5955: return L'y'; // 奕
    case 0x5586: return L'z'; // 喆
    case 0x9706: return L't'; // 霆
    case 0x5A67: return L'j'; // 婧
    case 0x7490: return L'l'; // 璐
    case 0x8431: return L'x'; // 萱
    case 0x7199: return L'x'; // 熙
    case 0x831C: return L'q'; // 茜
    case 0x660A: case 0x7693: return L'h'; // 昊 皓
    case 0x665F: return L's'; // 晟
    case 0x6021: return L'y'; // 怡
    case 0x742A: return L'q'; // 琪
    case 0x745C: return L'y'; // 瑜
    case 0x6893: return L'z'; // 梓
    case 0x5BB8: return L'c'; // 宸
    case 0x6615: return L'x'; // 昕
    case 0x6960: return L'n'; // 楠
    case 0x777F: return L'r'; // 睿
    case 0x9E9F: return L'l'; // 麟
    case 0x9CB2: return L'k'; // 鲲
    case 0x4E8E: return L'y'; // 于
    case 0x9B4F: return L'w'; // 魏
    case 0x7779: return L'd'; // 睹
    default: break;
    }
    char gbk[4]{};
    const int n = WideCharToMultiByte(936, 0, &ch, 1, gbk, sizeof(gbk), nullptr, nullptr);
    if (n != 2) return 0;
    const uint16_t code = static_cast<uint16_t>((static_cast<uint8_t>(gbk[0]) << 8) | static_cast<uint8_t>(gbk[1]));
    if (code < 0xB0A1 || code > 0xD7F9) return 0;
    static constexpr uint16_t kBounds[23] = {
        0xB0A1, 0xB0C5, 0xB2C1, 0xB4EE, 0xB6EA, 0xB7A2, 0xB8C1, 0xB9FE,
        0xBBF7, 0xBFA6, 0xC0AC, 0xC2E8, 0xC4C3, 0xC5B6, 0xC5BE, 0xC6DA,
        0xC8BB, 0xC8F6, 0xCBFA, 0xCDDA, 0xCEF4, 0xD1B9, 0xD4D1,
    };
    static constexpr wchar_t kLetters[23] = {
        L'a', L'b', L'c', L'd', L'e', L'f', L'g', L'h',
        L'j', L'k', L'l', L'm', L'n', L'o', L'p', L'q',
        L'r', L's', L't', L'w', L'x', L'y', L'z',
    };
    for (int i = 22; i >= 0; --i) {
        if (code >= kBounds[i]) return kLetters[i];
    }
    return 0;
}
} // namespace

std::wstring build_pinyin_initials(std::wstring_view norm) {
    bool has_cjk = false;
    for (wchar_t ch : norm) {
        if (ch >= 0x4E00 && ch <= 0x9FFF) { has_cjk = true; break; }
    }
    if (!has_cjk) return {};
    std::wstring out;
    out.reserve(norm.size());
    for (wchar_t ch : norm) {
        if (ch >= 0x4E00 && ch <= 0x9FFF) {
            if (wchar_t init = cjk_pinyin_initial(ch)) out.push_back(init);
        } else if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            out.push_back(ch);
        }
    }
    return out;
}

bool is_pinyin_query(std::wstring_view q) {
    if (q.size() < 2) return false;
    bool has_letter = false;
    for (wchar_t ch : q) {
        if (ch >= L'a' && ch <= L'z') has_letter = true;
        else if (!(ch >= L'0' && ch <= L'9')) return false;
    }
    return has_letter;
}

namespace {

int search_score_norm(std::wstring_view text, std::wstring_view query, int exact, int prefix, int substring) {
    if (text.empty() || query.empty()) return 0;
    if (text == query) return exact;
    const size_t pos = text.find(query);
    if (pos == std::wstring_view::npos) return 0;
    return pos == 0 ? prefix : substring;
}

const std::wstring& sync_search_field(State::SearchFieldCache& field, std::wstring_view raw) {
    if (field.raw != raw) {
        field.raw.assign(raw);
        field.norm = normalize_search_text(raw);
        field.initials = build_pinyin_initials(field.norm);
    }
    return field.norm;
}

const std::vector<State::SearchAlbumIndex>& ensure_album_search_index(const State& state) {
    auto& entries = state.search_index_cache.entries;
    entries.resize(state.albums.size());
    for (size_t ai = 0; ai < state.albums.size(); ++ai) {
        const auto& alb = state.albums[ai];
        auto& idx_alb = entries[ai];
        sync_search_field(idx_alb.title, alb.title);
        sync_search_field(idx_alb.artist, alb.artist);
        sync_search_field(idx_alb.year, alb.year);
        sync_search_field(idx_alb.spec, alb.spec);
    }
    return entries;
}

const std::vector<State::SearchAlbumIndex>& ensure_search_index(const State& state) {
    auto& entries = state.search_index_cache.entries;
    entries.resize(state.albums.size());
    for (size_t ai = 0; ai < state.albums.size(); ++ai) {
        const auto& alb = state.albums[ai];
        auto& idx_alb = entries[ai];
        sync_search_field(idx_alb.title, alb.title);
        sync_search_field(idx_alb.artist, alb.artist);
        sync_search_field(idx_alb.year, alb.year);
        sync_search_field(idx_alb.spec, alb.spec);
        idx_alb.tracks.resize(alb.tracks.size());
        for (size_t ti = 0; ti < alb.tracks.size(); ++ti) {
            const auto& trk = alb.tracks[ti];
            sync_search_field(idx_alb.tracks[ti].title, trk.title);
            sync_search_field(idx_alb.tracks[ti].artists, trk.credited_artists());
        }
    }
    return entries;
}

} // namespace

bool is_hires_spec(std::wstring_view spec) {
    return spec.find(L"DSD") != std::wstring_view::npos ||
           spec.find(L"24/") != std::wstring_view::npos ||
           spec.find(L"32/") != std::wstring_view::npos ||
           spec.find(L"/88") != std::wstring_view::npos ||
           spec.find(L"/96") != std::wstring_view::npos ||
           spec.find(L"/176") != std::wstring_view::npos ||
           spec.find(L"/192") != std::wstring_view::npos ||
           spec.find(L"/352") != std::wstring_view::npos ||
           spec.find(L"/384") != std::wstring_view::npos ||
           spec.find(L"/705") != std::wstring_view::npos ||
           spec.find(L"/768") != std::wstring_view::npos ||
           spec.find(L" 88") != std::wstring_view::npos ||
           spec.find(L" 96") != std::wstring_view::npos ||
           spec.find(L" 176") != std::wstring_view::npos ||
           spec.find(L" 192") != std::wstring_view::npos ||
           spec.find(L" 352") != std::wstring_view::npos ||
           spec.find(L" 384") != std::wstring_view::npos ||
           spec.find(L" 705") != std::wstring_view::npos ||
           spec.find(L" 768") != std::wstring_view::npos;
}

void update_search_results(State& state) {
    state.search_results.clear();
    state.search_selected = -1;
    if (state.catalog_playlist_id != state.active_playlist_id) return;
    const int filter = std::clamp(state.search_filter, 0, 2);
    const bool hires_only = (filter == 1);
    const bool recent_only = (filter == 2);
    const auto album_is_hires = [](const Album& alb) {
        if (is_hires_spec(alb.spec)) return true;
        return std::any_of(alb.tracks.begin(), alb.tracks.end(),
            [](const Track& trk) { return is_hires_spec(trk.spec); });
    };
    const auto track_is_hires = [](const Album& alb, const Track& trk) {
        return is_hires_spec(!trk.spec.empty() ? trk.spec : alb.spec);
    };
    const std::wstring q = normalize_search_text(trim_ws(state.search_query));
    constexpr std::wstring_view spaces = L" \t\r\n\v\f\u3000";
    const size_t first = q.find_first_not_of(spaces);

    auto append_recent = [&](size_t cap, std::wstring_view query_norm) {
        std::vector<std::wstring_view> q_tokens;
        bool q_pinyin = false;
        const std::vector<State::SearchAlbumIndex>* idx_ptr = nullptr;
        if (!query_norm.empty()) {
            for (size_t start = 0; start != std::wstring_view::npos;) {
                const size_t end = query_norm.find_first_of(spaces, start);
                q_tokens.push_back(query_norm.substr(start, end - start));
                start = query_norm.find_first_not_of(spaces, end);
            }
            q_pinyin = is_pinyin_query(query_norm);
            idx_ptr = &ensure_search_index(state);
        }
        auto recent_tokens_match = [&](std::initializer_list<std::wstring_view> fields) {
            return std::all_of(q_tokens.begin(), q_tokens.end(), [&](auto token) {
                return std::any_of(fields.begin(), fields.end(), [&](auto field) {
                    return !field.empty() && field.find(token) != std::wstring_view::npos;
                });
            });
        };
        size_t added = 0;
        for (const auto& rt : state.recent_tracks) {
            if (added >= cap) break;
            for (size_t ai = 0; ai < state.albums.size(); ++ai) {
                const auto& alb = state.albums[ai];
                bool matched = false;
                for (size_t ti = 0; ti < alb.tracks.size(); ++ti) {
                    const auto& trk = alb.tracks[ti];
                    if (trk.id != rt.track_id) continue;
                    if (!query_norm.empty() && idx_ptr && ai < idx_ptr->size() && ti < (*idx_ptr)[ai].tracks.size()) {
                        const auto& idx_alb = (*idx_ptr)[ai];
                        const auto& idx_trk = idx_alb.tracks[ti];
                        int sc = search_score_norm(idx_trk.title.norm, query_norm, 100, 80, 60);
                        if (!sc) sc = search_score_norm(idx_trk.artists.norm, query_norm, 60, 50, 40);
                        if (!sc) sc = search_score_norm(idx_alb.title.norm, query_norm, 50, 40, 30);
                        if (!sc && q_pinyin) {
                            sc = search_score_norm(idx_trk.title.initials, query_norm, 60, 50, 40);
                            if (!sc) sc = search_score_norm(idx_trk.artists.initials, query_norm, 50, 40, 30);
                            if (!sc) sc = search_score_norm(idx_alb.title.initials, query_norm, 40, 35, 30);
                        }
                        if (!sc && q_tokens.size() > 1 && recent_tokens_match({
                                idx_trk.title.norm, idx_trk.artists.norm, idx_alb.title.norm, idx_alb.artist.norm,
                                idx_trk.title.initials, idx_trk.artists.initials, idx_alb.title.initials, idx_alb.artist.initials})) {
                            sc = 50;
                        }
                        if (!sc) {
                            matched = true;
                            break;
                        }
                    }
                    const std::wstring credit = trk.credited_artists();
                    std::wstring sub = !credit.empty() ? credit : rt.artist;
                    if (!alb.title.empty()) sub += sub.empty() ? alb.title : (L"  " + alb.title);
                    SearchResult sr{};
                    sr.is_album = false;
                    sr.album_index = ai;
                    sr.track_index = ti;
                    sr.title = trk.title;
                    sr.subtitle = std::move(sub);
                    sr.album_key = alb.key;
                    sr.track_id = rt.track_id;
                    sr.source_index = trk.source_index;
                    sr.is_recent = true;
                    state.search_results.push_back(std::move(sr));
                    ++added;
                    matched = true;
                    break;
                }
                if (matched) break;
            }
        }
    };

    if (recent_only) {
        const std::wstring_view qview = first == std::wstring::npos
            ? std::wstring_view{}
            : std::wstring_view(q).substr(first, q.find_last_not_of(spaces) - first + 1);
        append_recent(12u, qview);
        state.search_selected = state.search_results.empty() ? -1 : 0;
        return;
    }

    if (first == std::wstring::npos) {
        if (!hires_only && !state.recent_tracks.empty()) {
            append_recent(5u, {});
        }
        const size_t remaining = hires_only ? 24u
            : (state.search_results.size() < 10u ? (10u - state.search_results.size()) : 0u);
        size_t added = 0;
        for (size_t ai = 0; ai < state.albums.size() && added < remaining; ++ai) {
            const auto& alb = state.albums[ai];
            if (hires_only && !album_is_hires(alb)) continue;
            std::wstring sub = alb.artist;
            if (!alb.year.empty()) sub += sub.empty() ? alb.year : (L"  " + alb.year);
            if (hires_only && !alb.spec.empty()) sub += sub.empty() ? alb.spec : (L"  " + alb.spec);
            state.search_results.push_back({true, ai, 0, alb.title, std::move(sub), alb.key});
            ++added;
        }
        state.search_selected = state.search_results.empty() ? -1 : 0;
        return;
    }

    const auto phrase = std::wstring_view(q).substr(first, q.find_last_not_of(spaces) - first + 1);
    std::vector<std::wstring_view> tokens;
    for (size_t start = 0; start != std::wstring_view::npos;) {
        const size_t end = phrase.find_first_of(spaces, start);
        tokens.push_back(phrase.substr(start, end - start));
        start = phrase.find_first_not_of(spaces, end);
    }
    auto all_tokens_match = [&](std::initializer_list<std::wstring_view> fields) {
        return std::all_of(tokens.begin(), tokens.end(), [&](auto token) {
            return std::any_of(fields.begin(), fields.end(), [&](auto field) {
                return !field.empty() && field.find(token) != std::wstring_view::npos;
            });
        });
    };

    const bool pinyin_ok = is_pinyin_query(phrase);
    const auto& index = ensure_search_index(state);
    struct Scored {
        int score;
        size_t album;
        std::optional<size_t> track;
        bool is_playlist = false;
    };
    std::vector<Scored> scored;
    scored.reserve(32);

    for (size_t ai = 0; ai < index.size(); ++ai) {
        const auto& idx_alb = index[ai];
        const auto& raw_alb = state.albums[ai];
        const bool alb_hr = !hires_only || album_is_hires(raw_alb);
        if (alb_hr) {
            int score = search_score_norm(idx_alb.title.norm, phrase, 120, 100, 82);
            if (!score) score = search_score_norm(idx_alb.artist.norm, phrase, 74, 74, 62);
            if (!score) score = search_score_norm(idx_alb.year.norm, phrase, 50, 50, 50);
            if (!score) score = search_score_norm(idx_alb.spec.norm, phrase, 44, 44, 44);
            if (!score && pinyin_ok) {
                score = search_score_norm(idx_alb.title.initials, phrase, 72, 66, 54);
                if (!score) score = search_score_norm(idx_alb.artist.initials, phrase, 60, 56, 46);
            }
            if (!score && tokens.size() > 1 && all_tokens_match({
                    idx_alb.title.norm, idx_alb.artist.norm, idx_alb.year.norm, idx_alb.spec.norm,
                    idx_alb.title.initials, idx_alb.artist.initials})) score = 68;
            if (score) scored.push_back({score, ai, std::nullopt, false});
        }

        for (size_t ti = 0; ti < idx_alb.tracks.size(); ++ti) {
            if (hires_only && !track_is_hires(raw_alb, raw_alb.tracks[ti])) continue;
            const auto& idx_trk = idx_alb.tracks[ti];
            int track_score = search_score_norm(idx_trk.title.norm, phrase, 112, 92, 76);
            if (!track_score) track_score = search_score_norm(idx_trk.artists.norm, phrase, 58, 58, 48);
            if (!track_score && pinyin_ok) {
                track_score = search_score_norm(idx_trk.title.initials, phrase, 68, 62, 50);
                if (!track_score) track_score = search_score_norm(idx_trk.artists.initials, phrase, 52, 48, 40);
            }
            if (!track_score && tokens.size() > 1 && all_tokens_match({
                    idx_trk.title.norm, idx_trk.artists.norm, idx_alb.title.norm, idx_alb.artist.norm, idx_alb.year.norm,
                    idx_trk.title.initials, idx_trk.artists.initials, idx_alb.title.initials, idx_alb.artist.initials})) track_score = 64;
            if (track_score) scored.push_back({track_score, ai, ti, false});
        }
    }

    if (!hires_only && state.playlists.size() > 1) {
        for (size_t pi = 0; pi < state.playlists.size(); ++pi) {
            if (state.playlists[pi].id == state.active_playlist_id) continue;
            const auto norm_pl = normalize_search_text(state.playlists[pi].name);
            int pl_score = search_score_norm(norm_pl, phrase, 86, 70, 52);
            if (!pl_score && pinyin_ok) {
                const auto pl_init = build_pinyin_initials(norm_pl);
                pl_score = search_score_norm(pl_init, phrase, 56, 50, 42);
            }
            if (pl_score) scored.push_back({pl_score, pi, std::nullopt, true});
        }
    }

    const size_t limit = std::min<size_t>(scored.size(), 24u);
    std::partial_sort(scored.begin(), scored.begin() + limit, scored.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.is_playlist != b.is_playlist) return !a.is_playlist;
        if (a.album != b.album) return a.album < b.album;
        return a.track < b.track;
    });
    state.search_results.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        const auto& hit = scored[i];
        if (hit.is_playlist) {
            const auto& pl = state.playlists[hit.album];
            std::wstring sub = format_track_count(pl.track_count, is_english_ui(state));
            state.search_results.push_back({false, 0, 0, pl.name, std::move(sub), {}, {}, SIZE_MAX, true, hit.album});
            continue;
        }
        const auto& album = state.albums[hit.album];
        const Track* track = hit.track ? &album.tracks[*hit.track] : nullptr;
        std::wstring subtitle = track && !track->credited_artists().empty() ? track->credited_artists() : album.artist;
        const auto& suffix = track ? album.title : album.year;
        if (!suffix.empty()) {
            if (!subtitle.empty()) subtitle += L"  ";
            subtitle += suffix;
        }
        state.search_results.push_back({!track, hit.album, hit.track.value_or(0), track ? track->title : album.title,
                                        std::move(subtitle), album.key, track ? track->id : std::string{},
                                        track ? track->source_index : SIZE_MAX, false, 0});
    }
    state.search_selected = state.search_results.empty() ? -1 : 0;
}

size_t typeahead_find_album(const State& state, std::wstring_view query) {
    const std::wstring q = normalize_search_text(trim_ws(query));
    if (q.empty() || state.albums.empty()) return SIZE_MAX;
    const auto& index = ensure_album_search_index(state);
    const bool pinyin = is_pinyin_query(q) || (q.size() == 1 && q[0] >= L'a' && q[0] <= L'z');
    size_t fallback = SIZE_MAX;
    for (size_t i = 0; i < index.size(); ++i) {
        if (index[i].title.norm.starts_with(q) || index[i].artist.norm.starts_with(q)) return i;
        if (pinyin && (index[i].title.initials.starts_with(q) || index[i].artist.initials.starts_with(q))) return i;
        if (fallback == SIZE_MAX) {
            if (index[i].title.norm.find(q) != std::wstring::npos || index[i].artist.norm.find(q) != std::wstring::npos) {
                fallback = i;
            }
        }
    }
    return fallback;
}

size_t typeahead_find_track(const Album& album, std::wstring_view query) {
    const std::wstring q = normalize_search_text(trim_ws(query));
    if (q.empty() || album.tracks.empty()) return SIZE_MAX;
    const bool pinyin = is_pinyin_query(q) || (q.size() == 1 && q[0] >= L'a' && q[0] <= L'z');
    size_t fallback = SIZE_MAX;
    for (size_t i = 0; i < album.tracks.size(); ++i) {
        const std::wstring norm_t = normalize_search_text(album.tracks[i].title);
        if (norm_t.starts_with(q)) return i;
        if (pinyin && build_pinyin_initials(norm_t).starts_with(q)) return i;
        if (fallback == SIZE_MAX && norm_t.find(q) != std::wstring::npos) fallback = i;
    }
    return fallback;
}

const std::vector<PlaylistTrackRef>& flat_playlist_tracks(const State& state) {
    if (state.flat_tracks_cache_rev == state.catalog_revision &&
        state.flat_tracks_cache_albums == state.albums.data() &&
        state.flat_tracks_cache_album_count == state.albums.size()) {
        return state.flat_tracks_cache;
    }
    auto& out = state.flat_tracks_cache;
    out.clear();
    size_t total = 0;
    for (const auto& alb : state.albums) total += alb.tracks.size();
    out.reserve(total);
    for (size_t ai = 0; ai < state.albums.size(); ++ai) {
        const auto& tracks = state.albums[ai].tracks;
        for (size_t ti = 0; ti < tracks.size(); ++ti) {
            out.push_back({ai, ti, tracks[ti].source_index});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const PlaylistTrackRef& a, const PlaylistTrackRef& b) {
        return a.source_index < b.source_index;
    });
    state.flat_tracks_cache_rev = state.catalog_revision;
    state.flat_tracks_cache_albums = state.albums.data();
    state.flat_tracks_cache_album_count = state.albums.size();
    return out;
}

const Track* playlist_track_at(const State& state, size_t flat_row, const Album** out_album,
                               size_t* out_album_index, size_t* out_track_index) {
    const auto& flat = flat_playlist_tracks(state);
    if (flat_row >= flat.size()) return nullptr;
    const auto& ref = flat[flat_row];
    if (ref.album_index >= state.albums.size()) return nullptr;
    const auto& alb = state.albums[ref.album_index];
    if (ref.track_index >= alb.tracks.size()) return nullptr;
    if (out_album) *out_album = &alb;
    if (out_album_index) *out_album_index = ref.album_index;
    if (out_track_index) *out_track_index = ref.track_index;
    return &alb.tracks[ref.track_index];
}

size_t find_playing_flat_track_index(const State& state) {
    if ((!state.playback.playing && !state.playback.paused) || state.playback.track_id.empty()) return SIZE_MAX;
    const auto& flat = flat_playlist_tracks(state);
    if (state.playback.playing_item_index != SIZE_MAX) {
        if (state.catalog_playlist_id != state.playback.playing_playlist_id) return SIZE_MAX;
        for (size_t i = 0; i < flat.size(); ++i) {
            const auto& ref = flat[i];
            if (ref.source_index == state.playback.playing_item_index &&
                ref.album_index < state.albums.size() &&
                ref.track_index < state.albums[ref.album_index].tracks.size() &&
                state.albums[ref.album_index].tracks[ref.track_index].id == state.playback.track_id) {
                return i;
            }
        }
        return SIZE_MAX;
    }
    size_t match = SIZE_MAX;
    for (size_t i = 0; i < flat.size(); ++i) {
        const auto& ref = flat[i];
        if (ref.album_index < state.albums.size() &&
            ref.track_index < state.albums[ref.album_index].tracks.size() &&
            state.albums[ref.album_index].tracks[ref.track_index].id == state.playback.track_id) {
            if (match != SIZE_MAX) return SIZE_MAX;
            match = i;
        }
    }
    return match;
}

size_t typeahead_find_playlist_track(const State& state, std::wstring_view query) {
    const std::wstring q = normalize_search_text(trim_ws(query));
    const auto& flat = flat_playlist_tracks(state);
    if (q.empty() || flat.empty()) return SIZE_MAX;
    const auto& index = ensure_search_index(state);
    const bool pinyin = is_pinyin_query(q) || (q.size() == 1 && q[0] >= L'a' && q[0] <= L'z');
    size_t fallback = SIZE_MAX;
    for (size_t i = 0; i < flat.size(); ++i) {
        const auto& ref = flat[i];
        if (ref.album_index >= index.size() || ref.track_index >= index[ref.album_index].tracks.size()) continue;
        const auto& trk = index[ref.album_index].tracks[ref.track_index];
        if (trk.title.norm.starts_with(q) || trk.artists.norm.starts_with(q)) return i;
        if (pinyin && (trk.title.initials.starts_with(q) || trk.artists.initials.starts_with(q))) return i;
        if (fallback == SIZE_MAX &&
            (trk.title.norm.find(q) != std::wstring::npos || trk.artists.norm.find(q) != std::wstring::npos)) {
            fallback = i;
        }
    }
    return fallback;
}

void State::albums_changed() {
    ++catalog_revision;
    ++track_selection_revision;
    invalidate_favorites();
    hovered_wall_album = -1;
    drag_album_index = -1;
    drag_album_insert = -1;
    drag_track_row = -1;
    drag_track_playlist = -1;
    drag_track_insert = -1;
    const auto is_track_focus = [](Command cmd) {
        return cmd == Command::track_select || cmd == Command::track_play_pause || cmd == Command::track_fav;
    };
    if (albums.empty()) {
        detail_album_index = 0;
        detail_album_key.clear();
        selected_track_rows.clear();
        focused_track_index = -1;
        track_selection_anchor = -1;
        detail_scroll = 0.f;
        list_scroll = 0.f;
        cf.pos = 0.0;
        cf.target = 0.0;
        cf.vel = 0.0;
        if (is_track_focus(focus_command) || focus_command == Command::grid_card ||
            focus_command == Command::coverflow_slot) {
            focus_command = Command::none;
            focus_index = 0;
        }
    } else {
        bool relocated = false;
        if (!detail_album_key.empty()) {
            if (detail_album_index < albums.size() && albums[detail_album_index].key == detail_album_key) {
                relocated = true;
            } else {
                for (size_t i = 0; i < albums.size(); ++i) {
                    if (albums[i].key == detail_album_key) {
                        detail_album_index = i;
                        relocated = true;
                        break;
                    }
                }
            }
        }
        if (!relocated) {
            const bool had_key = !detail_album_key.empty();
            if (detail_album_index >= albums.size()) detail_album_index = albums.size() - 1;
            detail_album_key = albums[detail_album_index].key;
            if (had_key) {
                focus_track(-1);
                detail_scroll = 0.f;
            }
        }
        if (albums.size() < 5) {
            const double max_idx = static_cast<double>(albums.size() - 1);
            auto norm_cf = [&](double v) {
                if (v < 0.0 || v > max_idx) {
                    const double n = static_cast<double>(albums.size());
                    double m = std::fmod(v, n);
                    if (m < 0.0) m += n;
                    return std::clamp(m, 0.0, max_idx);
                }
                return v;
            };
            const double new_pos = norm_cf(cf.pos);
            const double new_target = norm_cf(cf.target);
            if (new_pos != cf.pos || new_target != cf.target) {
                cf.pos = new_pos;
                cf.target = new_target;
                cf.vel = 0.0;
            }
        }
        const size_t track_count = is_list_view()
            ? flat_playlist_tracks(*this).size()
            : albums[detail_album_index].tracks.size();
        for (auto it = selected_track_rows.begin(); it != selected_track_rows.end(); ) {
            if (*it >= track_count) it = selected_track_rows.erase(it);
            else ++it;
        }
        if (focused_track_index >= static_cast<int>(track_count)) {
            focused_track_index = !selected_track_rows.empty()
                ? static_cast<int>(*selected_track_rows.rbegin())
                : (track_count ? static_cast<int>(track_count - 1) : -1);
        }
        if (track_selection_anchor >= static_cast<int>(track_count))
            track_selection_anchor = focused_track_index;
        if (is_track_focus(focus_command)) {
            if (track_count == 0) {
                focus_command = Command::none;
                focus_index = 0;
            } else if (focus_index >= track_count) {
                focus_index = track_count - 1;
            }
        } else if ((focus_command == Command::grid_card || focus_command == Command::coverflow_slot) &&
                   focus_index >= albums.size()) {
            focus_index = albums.size() - 1;
        }
    }
    if (!search_open) return;
    std::optional<SearchResult> previous;
    if (search_selected >= 0 && static_cast<size_t>(search_selected) < search_results.size())
        previous = std::move(search_results[search_selected]);
    update_search_results(*this);
    if (previous) {
        const auto it = std::find_if(search_results.begin(), search_results.end(), [&](const SearchResult& row) {
            if (row.is_album != previous->is_album ||
                row.is_playlist != previous->is_playlist ||
                row.is_library != previous->is_library ||
                row.is_recent != previous->is_recent) {
                return false;
            }
            if (row.is_playlist) return row.playlist_index == previous->playlist_index && row.title == previous->title;
            if (row.is_library) return row.library_path == previous->library_path && row.library_subsong == previous->library_subsong;
            if (row.is_album) return row.album_key == previous->album_key;
            return row.track_id == previous->track_id && row.source_index == previous->source_index;
        });
        if (it != search_results.end()) search_selected = static_cast<int>(it - search_results.begin());
    }
}

float amber_overview_row_height(const AmberLayout& layout) {
    const float min_art = std::min(124.f, std::max(84.f, layout.overview_step));
    return std::clamp(std::min(layout.overview_step, std::max(min_art, layout.overview.h * .50f)), min_art, 264.f) + 64.f;
}

float amber_overview_max_scroll(const AmberLayout& layout, size_t album_count) {
    const float row_h = amber_overview_row_height(layout);
    const float rows = static_cast<float>((album_count + static_cast<size_t>(layout.overview_columns) - 1) /
                                          static_cast<size_t>(layout.overview_columns));
    const float dock_clearance = layout.overview.bottom() > layout.dock.y
        ? (layout.overview.bottom() - layout.dock.y + 18.f) : 10.f;
    return std::max(0.f, rows * row_h - layout.overview.h + dock_clearance);
}

const std::vector<FavoriteRow>& collect_favorite_tracks(const State& state) {
    if (state.favorite_cache_revision == state.favorites_revision &&
        state.favorite_cache_albums == state.albums.data() && state.favorite_cache_album_count == state.albums.size()) {
        return state.favorite_cache;
    }
    auto& out = state.favorite_cache;
    out.clear();
    for (size_t ai = 0; ai < state.albums.size(); ++ai) {
        const auto& alb = state.albums[ai];
        for (size_t ti = 0; ti < alb.tracks.size(); ++ti) {
            const auto& trk = alb.tracks[ti];
            if (trk.favorite || state.favorites.count(trk.id) > 0) {
                out.push_back({ai, ti});
            }
        }
    }
    state.favorite_cache_revision = state.favorites_revision;
    state.favorite_cache_albums = state.albums.data();
    state.favorite_cache_album_count = state.albums.size();
    return out;
}

float compute_playlist_max_scroll(const State& state, const Layout& layout) {
    return std::max(0.f, static_cast<float>(state.playlists.size()) * layout.rows.playlist - layout.pl_list.h + 16.f);
}

float compute_grid_max_scroll(const State& state, const Layout& layout) {
    const size_t rows = (state.albums.size() + layout.grid_cols - 1) / layout.grid_cols;
    float content_h = (layout.grid_content.y - 60.f) + 116.f +
        rows * (layout.grid_card_w * 0.80f + 48.f + layout.grid_gap_y);
    return std::max(0.f, content_h - layout.main_stage.h);
}

Rect grid_card_rect(const State& state, const Layout& layout, size_t index) {
    const float height = layout.grid_card_w * 0.80f + 48.f;
    return {layout.grid_content.x + (index % layout.grid_cols) * (layout.grid_card_w + layout.grid_gap_x),
            layout.grid_content.y + (index / layout.grid_cols) * (height + layout.grid_gap_y) - state.grid_scroll,
            layout.grid_card_w, height};
}

std::pair<size_t, size_t> visible_grid_range(const State& state, const Layout& layout, size_t preload_rows) {
    auto lower_bound = [&](auto before) {
        size_t first = 0, last = state.albums.size();
        while (first < last) {
            size_t middle = first + (last - first) / 2;
            if (before(grid_card_rect(state, layout, middle))) first = middle + 1;
            else last = middle;
        }
        return first;
    };
    size_t begin = lower_bound([&](Rect r) { return r.bottom() < layout.grid_content.y - 20.f; });
    size_t end = lower_bound([&](Rect r) { return r.y <= layout.main_stage.bottom() + 20.f; });
    size_t extra = preload_rows * std::max(layout.grid_expanded.columns, layout.grid_collapsed.columns);
    return {begin - std::min(begin, extra), std::min(state.albums.size(), end + extra)};
}

const std::vector<float>& detail_track_offsets(const Album& album, LayoutDensity density) {
    const auto rows = density_metrics(density);
    return cached_detail_track_layout(album, rows.track, rows.disc, false).offsets;
}

float compute_detail_track_y(const Album& album, size_t track_index, LayoutDensity density) {
    return detail_track_offsets(album, density)[std::min(track_index, album.tracks.size())];
}

std::pair<size_t, size_t> visible_detail_range(const Album& album, const Layout& layout, float scroll) {
    if (layout.detail_tracks.h <= 0.f) return {0, 0};
    return visible_track_offset_range(detail_track_offsets(album, layout.density), scroll,
                                      layout.detail_tracks.h, layout.rows.track, layout.rows.disc);
}

std::pair<size_t, size_t> visible_row_range(size_t count, float scroll, float height, float stride, float row_height) {
    if (count == 0 || stride <= 0.f || height <= 0.f) return {0, 0};
    if (!std::isfinite(scroll)) scroll = 0.f;
    auto index = [count](double value) { return static_cast<size_t>(std::clamp(value, 0.0, static_cast<double>(count))); };
    return {index(std::floor((scroll - row_height - 4.f) / stride)),
            index(std::floor((scroll + height + 4.f) / stride) + 1.0)};
}

Rect compute_detail_track_rect(const Album& album, size_t track_index, const Layout& layout, float scroll) {
    float rel_y = compute_detail_track_y(album, track_index, layout.density);
    return {layout.detail_tracks.x, layout.detail_tracks.y + rel_y - scroll, layout.detail_tracks.w, layout.rows.track - 2.f};
}

float compute_detail_max_scroll(const State& state, const Layout& layout) {
    if (state.favorites_view) {
        const auto& favs = collect_favorite_tracks(state);
        float content_h = static_cast<float>(favs.size()) * layout.rows.favorite + 40.f;
        return std::max(0.f, content_h - layout.favorite_list.h);
    }
    const Album* alb = state.detail_album();
    if (!alb) return 0.f;
    float content_h = detail_track_offsets(*alb, layout.density).back() + 40.f;
    return std::max(0.f, content_h - layout.detail_tracks.h);
}

float compute_detail_max_scroll(const State& state, const AmberLayout& layout) {
    if (layout.track_rows.empty()) return 0.f;
    const auto* album = state.detail_album();
    const bool in_list = !state.favorites_view && state.depth == Depth::albums && state.album_mode == AlbumMode::list;
    const float content_h = state.favorites_view
        ? static_cast<float>(state.favorite_list.size()) * layout.track_step
        : in_list
            ? static_cast<float>(flat_playlist_tracks(state).size()) * layout.track_step
            : album ? amber_detail_total_height(*album, layout.track_step) : 0.f;
    const float dock_clearance = layout.track_rows.bottom() > layout.dock.y
        ? (layout.track_rows.bottom() - layout.dock.y + 18.f) : 0.f;
    return std::max(0.f, content_h + dock_clearance - layout.track_rows.h);
}

float compute_queue_max_scroll(const State& state, const Layout& layout) {
    return std::max(0.f, static_cast<float>(state.queue.size()) * layout.rows.queue - layout.queue_list.h + 12.f);
}

float compute_search_max_scroll(const State& state, const AmberLayout& layout) {
    return std::max(0.f, static_cast<float>(state.search_results.size()) * layout.search_step - layout.search_rows.h + 6.f);
}

bool system_prefers_chinese() {
#ifdef _WIN32
    static const bool cached = [] {
        const LANGID lang = GetUserDefaultUILanguage();
        return PRIMARYLANGID(lang) == LANG_CHINESE;
    }();
    return cached;
#else
    return true;
#endif
}

bool is_english_ui(UiLanguage lang) {
    if (lang == UiLanguage::en) return true;
    if (lang == UiLanguage::zh) return false;
    return !system_prefers_chinese();
}

std::wstring format_track_count(size_t count, bool en) {
    if (en) return std::to_wstring(count) + (count == 1 ? L" track" : L" tracks");
    return std::to_wstring(count) + L" 首曲目";
}

std::wstring format_tracks_short(size_t count, bool en) {
    if (en) return std::to_wstring(count) + (count == 1 ? L" track" : L" tracks");
    return std::to_wstring(count) + L" 首";
}

Rect compute_scrollbar_thumb(Rect track, float scroll, float max_scroll, float viewport_h) {
    if (track.empty() || track.h <= 2.f || max_scroll <= 1.f || viewport_h <= 1.f) return {};
    if (!std::isfinite(scroll)) scroll = 0.f;
    float total_h = viewport_h + max_scroll;
    float frac = std::clamp(viewport_h / std::max(1.f, total_h), 0.10f, 1.f);
    float thumb_h = std::clamp(track.h * frac, std::min(28.f, track.h * .5f), track.h - 1.f);
    float ratio = std::clamp(scroll / max_scroll, 0.f, 1.f);
    float ty = track.y + (track.h - thumb_h) * ratio;
    return {track.x, ty, track.w, thumb_h};
}

void PlaybackHistory::on_track_started(const PlayHistoryItem& item) {
    if (item.empty()) return;
    if (pending_nav != PendingNav::none) {
        const bool matched = (item.track_id == pending_target_id);
        pending_nav = PendingNav::none;
        pending_target_id.clear();
        if (matched) {
            current = item;
            return;
        }
    }
    if (!current.empty() && !current.same_track(item)) {
        if (back.empty() || !back.back().same_track(current)) {
            back.push_back(current);
            if (back.size() > kMaxEntries) back.erase(back.begin());
        }
        forward.clear();
    }
    current = item;
}

} // namespace amber
