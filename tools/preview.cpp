#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../core/model.h"
#include "../host/host.h"
#include "../render/renderer.h"
#include "../views/native_view.h"

#include <cstdio>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

int run_snapshots(const std::filesystem::path& out_dir) {
    using namespace amber;
    std::filesystem::create_directories(out_dir);

    auto host = make_preview_host();
    Renderer renderer;
    State state;
    state.amber_dashboard = true;
    state.amber_options.theme = AmberTheme::panel;
    host->load_settings(state);
    host->refresh(state);
    state.lyrics_visible = true;
    auto art = [&](const std::wstring& key) { return host->artwork(key); };
    std::ofstream perf(out_dir / "render-metrics.json", std::ios::binary | std::ios::trunc);
    perf << "{\n";

    auto snap = [&](const char* name, unsigned w, unsigned h, float dpi, bool last = false) {
        update_fluid_target(state);
        state.fluid.current = state.fluid.target;
        // Warm caches, then measure CPU wall time for submission, not GPU execution time.
        renderer.snapshot({}, w, h, state, art, dpi);
        renderer.snapshot({}, w, h, state, art, dpi);
        double ms = renderer.last_frame_ms();
        renderer.snapshot(out_dir / name, w, h, state, art, dpi);
        perf << "  \"" << name << "\": {\"width\": " << w << ", \"height\": " << h
             << ", \"dpi\": " << int(dpi) << ", \"frame_ms\": " << ms << "}" << (last ? "\n" : ",\n");
    };

    // 1. CoverFlow Home (matches sc15-01-coverflow-home.png: Midnight Shibuya centered, Solar Eclipse playing)
    state.depth = Depth::albums;
    state.album_mode = AlbumMode::coverflow;
    state.sidebar_collapsed = false;
    state.sidebar_progress = 1.f;
    state.lyrics_open = false;
    state.lyrics_progress = 0.f;
    state.queue_open = false;
    state.vol_open = false;
    state.cf.pos = 3.0;
    state.cf.target = 3.0;
    state.playback.elapsed = 59.0;
    snap("nora-01-coverflow.png", 1440, 900, 96.f);
    snap("nora-coverflow-dpi125.png", 1920, 1125, 120.f);

    {
        State carousel = state;
        const auto folder = out_dir / "coverflow-motion";
        std::filesystem::create_directories(folder);
        for (int frame = 0; frame < 48; ++frame) {
            const float phase = std::clamp((frame - 6.f) / 24.f, 0.f, 1.f);
            carousel.cf.pos = 3.0 + phase * phase * (3.f - 2.f * phase);
            carousel.cf.target = 4.0;
            carousel.visual_time = frame / 30.0;
            renderer.snapshot(folder / ("frame-" + std::to_string(frame) + ".png"), 1440, 900, carousel, art);
        }
    }

    {
        Renderer transition_renderer;
        State transition = state;
        for (int repeat = 0; repeat < 2; ++repeat)
            transition.albums.insert(transition.albums.end(), state.albums.begin(), state.albums.end());
        transition.album_mode = AlbumMode::grid;
        const auto wall = compute_amber_layout(1440.f, 900.f, transition);
        transition.grid_scroll = std::min(amber_overview_max_scroll(wall, transition.albums.size()) * .5f,
            amber_overview_row_height(wall) * .42f);
        const auto folder = out_dir / "browse-motion";
        std::filesystem::create_directories(folder);
        for (int frame = 0; frame < 90; ++frame) {
            transition.visual_time = 1.0 + frame / 30.0;
            const bool detail = (frame >= 20 && frame < 42) || frame >= 79;
            const bool overview = (frame >= 42 && frame < 64) || (frame >= 75 && frame < 77);
            transition.depth = detail ? Depth::tracks : Depth::albums;
            transition.detail_album_index = static_cast<size_t>(transition.cf_visual_index());
            transition.album_mode = overview ? AlbumMode::grid : AlbumMode::coverflow;
            transition_renderer.snapshot(folder / ("frame-" + std::to_string(frame) + ".png"),
                1440, 900, transition, art, 96.f, nullptr, true);
        }
    }

    state.depth = Depth::tracks;
    state.detail_album_index = static_cast<size_t>(state.cf_visual_index());
    snap("nora-07-coverflow-tracks.png", 1440, 900, 96.f);
    snap("nora-gallery-tracks-dpi125.png", 1920, 1125, 120.f);
    const auto bilingual_lyrics = state.lyrics;
    for (auto& line : state.lyrics) line.trans.clear();
    ++state.lyrics_revision;
    snap("nora-lyrics-single.png", 1440, 900, 96.f);
    state.lyrics = bilingual_lyrics;
    ++state.lyrics_revision;
    state.depth = Depth::albums;

    // 2. Pure Album Wall (matches sc15-02-album-wall.png)
    state.album_mode = AlbumMode::grid;
    state.playback.elapsed = 60.0;
    snap("nora-02-album-wall.png", 1440, 900, 96.f);
    snap("nora-wall-dpi125.png", 1920, 1125, 120.f);

    // 3. Open Editorial Album Detail - Velvet Afterhours playing (matches sc15-03-detail-editorial.png)
    state.depth = Depth::tracks;
    state.detail_album_index = 2;
    state.artifact_mode = ArtifactMode::vinyl;
    state.sleeve_progress = 0.f;
    host->execute(Command::track_play, 0, 0.f, state, nullptr, POINT{0, 0});
    state.select_track_row(1, false, false);
    state.select_track_row(3, true, false);
    state.focus_command = Command::track_select;
    state.focus_index = 3;
    state.tonearm_angle = 15.f;
    state.vinyl_angle = 18.f;
    snap("nora-03-detail-editorial.png", 1440, 900, 96.f);
    state.focus_track(-1);

    // 4. Queue Popover - Midnight Shibuya playing (matches sc15-04-queue-popover.png)
    state.detail_album_index = 3;
    host->execute(Command::track_play, 0, 0.f, state, nullptr, POINT{0, 0});
    host->execute(Command::detail_enqueue, 0, 0.f, state, nullptr, POINT{0, 0});
    state.status_notice_timer = 0.0;
    state.queue_open = true;
    state.tonearm_angle = 15.f;
    snap("nora-04-queue-popover.png", 1440, 900, 96.f);

    // 5. Bilingual Optical-Depth Immersive Lyrics (matches sc15-05-immersive-lyrics.png)
    state.queue_open = false;
    state.lyrics_open = true;
    state.lyrics_progress = 1.f;
    state.amber_focus_lyrics = true;
    state.playback.elapsed = 12.0;
    snap("nora-05-immersive-lyrics.png", 1440, 900, 96.f);
    snap("nora-lyrics-compact.png", 640, 480, 96.f);
    const auto preview_lyrics = state.lyrics;
    state.lyrics.clear();
    ++state.lyrics_revision;
    snap("nora-lyrics-search.png", 1000, 700, 96.f);
    state.lyrics = preview_lyrics;
    ++state.lyrics_revision;

    // 6. Original Sleeve Artifact Mode + Volume Capsule
    state.lyrics_open = false;
    state.lyrics_progress = 0.f;
    state.depth = Depth::tracks;
    state.amber_focus_lyrics = false;
    state.artifact_mode = ArtifactMode::sleeve;
    state.sleeve_progress = 1.f;
    state.vol_open = true;
    snap("nora-06-detail-sleeve-vol.png", 1440, 900, 96.f);

    // 7. Responsive & High-DPI viewports
    state.vol_open = false;
    state.depth = Depth::albums;
    state.album_mode = AlbumMode::coverflow;
    state.cf.pos = 3.0;
    state.cf.target = 3.0;
    snap("nora-1600x1000.png", 1600, 1000, 96.f);
    snap("nora-1000x700.png", 1000, 700, 96.f);
    snap("nora-640x480.png", 640, 480, 96.f);
    state.hover_command = Command::seek_ratio;
    state.scrub_hover_ratio = .45f;
    snap("nora-dock-seek.png", 1440, 900, 96.f);
    state.hover_command = Command::none;
    state.scrub_hover_ratio = -1.f;
    state.vol_open = true;
    snap("nora-dock-volume.png", 640, 480, 96.f);
    state.vol_open = false;
    snap("nora-360x700.png", 360, 700, 96.f);
    state.drawer_open = true;
    snap("nora-360-library.png", 360, 700, 96.f);
    state.drawer_open = false;
    state.depth = Depth::tracks;
    state.detail_album_index = static_cast<size_t>(state.cf_visual_index());
    snap("nora-compact-tracks.png", 640, 480, 96.f);
    state.depth = Depth::albums;
    snap("nora-1440x900-dpi150.png", 2160, 1350, 144.f);

    // 8. Dual-theme showcases (Graphite Silver Dark & Silver Fog Light)
    state.theme = ThemeId::graphite_silver;
    state.depth = Depth::albums;
    state.album_mode = AlbumMode::list;
    state.list_scroll = 0.f;
    snap("nora-08-list-mode.png", 1440, 900, 96.f);

    state.album_mode = AlbumMode::coverflow;
    state.cf.pos = 3.0;
    state.cf.target = 3.0;
    snap("nora-theme-graphite.png", 1440, 900, 96.f);

    state.theme = ThemeId::silver_fog;
    snap("nora-theme-silver.png", 1440, 900, 96.f);

    state.album_mode = AlbumMode::grid;
    snap("nora-theme-silver-wall.png", 1440, 900, 96.f);

    state.album_mode = AlbumMode::list;
    state.list_scroll = 0.f;
    snap("nora-theme-silver-list.png", 1440, 900, 96.f);

    state.depth = Depth::tracks;
    state.detail_album_index = 2;
    state.artifact_mode = ArtifactMode::vinyl;
    state.sleeve_progress = 0.f;
    host->execute(Command::track_play, 0, 0.f, state, nullptr, POINT{0, 0});
    state.select_track_row(1, false, false);
    state.select_track_row(3, true, false);
    snap("nora-theme-silver-detail.png", 1440, 900, 96.f);
    state.focus_track(-1);

    state.lyrics_open = true;
    state.lyrics_progress = 1.f;
    state.amber_focus_lyrics = true;
    snap("nora-theme-silver-lyrics.png", 1440, 900, 96.f);

    state.theme = ThemeId::graphite_silver;
    snap("nora-compact-lyrics.png", 640, 480, 96.f);
    state.amber_focus_lyrics = false;
    state.lyrics_open = false;
    state.lyrics_progress = 0.f;
    snap("nora-compact-detail.png", 640, 480, 96.f);
    snap("nora-320-detail.png", 320, 600, 96.f);
    snap("nora-320-short.png", 320, 300, 96.f);
    {
        const auto title = state.albums[state.detail_album_index].title;
        state.albums[state.detail_album_index].title = L"夜行列车驶过城市边缘的录音精选";
        snap("nora-long-title.png", 640, 480, 96.f);
        state.albums[state.detail_album_index].title = title;
    }
    state.queue_open = true;
    if (!state.queue.empty()) {
        state.queue.resize(12, state.queue.front());
        for (size_t i = 0; i < state.queue.size(); ++i) {
            state.queue[i].entry_id = i + 1;
            state.queue[i].title += L" " + std::to_wstring(i + 1);
        }
    }
    state.queue_scroll = 6.f * 52.f;
    snap("nora-compact-queue.png", 640, 480, 96.f);
    state.queue_open = false;
    state.depth = Depth::albums;
    state.album_mode = AlbumMode::grid;
    state.albums.resize(36, state.albums.front());
    state.grid_scroll = 3.f * amber_overview_row_height(compute_amber_layout(1000.f, 700.f, state));
    snap("nora-scrolled-overview.png", 1000, 700, 96.f);

    // 9. First-run / empty library showcase (Light Wall, Dark Wall, Light CoverFlow)
    {
        State empty_state;
        empty_state.amber_dashboard = true;
        empty_state.amber_options.theme = AmberTheme::panel;
        empty_state.lyrics_visible = true;
        empty_state.playlists.push_back({"default", L"默认", 0, 0, {}, false});
        empty_state.playlist_index = 0;
        empty_state.active_playlist_id = "default";
        empty_state.catalog_playlist_id = "default";
        empty_state.depth = Depth::albums;
        empty_state.album_mode = AlbumMode::grid;
        empty_state.theme = ThemeId::silver_fog;
        auto empty_snap = [&](const char* name, unsigned w, unsigned h, bool last = false) {
            update_fluid_target(empty_state);
            empty_state.fluid.current = empty_state.fluid.target;
            renderer.snapshot({}, w, h, empty_state, {}, 96.f);
            renderer.snapshot({}, w, h, empty_state, {}, 96.f);
            double ms = renderer.last_frame_ms();
            renderer.snapshot(out_dir / name, w, h, empty_state, {}, 96.f);
            perf << "  \"" << name << "\": {\"width\": " << w << ", \"height\": " << h
                 << ", \"dpi\": 96, \"frame_ms\": " << ms << "}" << (last ? "\n" : ",\n");
        };
        empty_snap("nora-empty-light.png", 1440, 900);
        empty_state.album_mode = AlbumMode::coverflow;
        empty_snap("nora-empty-coverflow.png", 1440, 900);
        empty_state.album_mode = AlbumMode::grid;
        empty_state.theme = ThemeId::graphite_silver;
        empty_snap("nora-empty-dark.png", 1440, 900, true);
    }

    perf << "}\n";
    return 0;
}

} // namespace

int run_sidebar_snapshots(const std::filesystem::path& out_dir) {
    using namespace amber;
    std::filesystem::create_directories(out_dir);
    auto host = make_preview_host();
    State state;
    host->load_settings(state);
    host->refresh(state);
    Renderer renderer;
    auto art = [&](const std::wstring& key) { return host->artwork(key); };
    for (int mode = 0; mode < 3; ++mode) {
        state.album_mode = mode == 1 ? AlbumMode::grid : AlbumMode::coverflow;
        state.depth = mode == 2 ? Depth::tracks : Depth::albums;
        for (int frame = 0; frame <= 4; ++frame) {
            state.sidebar_collapsed = true;
            state.sidebar_progress = 1.f - frame * 0.25f;
            renderer.snapshot(out_dir / ("sidebar-" + std::to_string(mode) + "-" + std::to_string(frame) + ".png"),
                              1000, 700, state, art);
        }
    }
    return 0;
}

int run_interaction_snapshots(const std::filesystem::path& out_dir) {
    using namespace amber;
    std::filesystem::create_directories(out_dir);
    auto host = make_preview_host();
    State state;
    host->load_settings(state);
    host->refresh(state);
    state.depth = Depth::tracks;
    state.sidebar_collapsed = true;
    state.sidebar_progress = 0.f;
    state.albums.front().title = L"夜色里的回声与漫长旅途 Live Sessions";
    state.albums.front().artist = L"Haruka Sato & The Midnight Orchestra";
    state.hover_command = Command::track_select;
    state.hover_index = 0;
    state.detail_scroll = 20.f;
    Renderer renderer;
    auto art = [&](const std::wstring& key) { return host->artwork(key); };
    for (auto theme : {ThemeId::graphite_silver, ThemeId::silver_fog}) {
        state.amber_options.theme = AmberTheme::panel;
        state.theme = theme;
        const std::string name = theme == ThemeId::silver_fog ? "light" : "dark";
        for (unsigned width : {360u, 640u, 1000u}) {
            renderer.snapshot(out_dir / ("interaction-" + name + "-" + std::to_string(width) + ".png"), width, 700, state, art);
        }
        renderer.snapshot(out_dir / ("interaction-" + name + "-dpi150.png"), 1500, 1050, state, art, 144.f);
    }
    return 0;
}

int run_completion_snapshots(const std::filesystem::path& out_dir) {
    using namespace amber;
    std::filesystem::create_directories(out_dir);
    auto host = make_preview_host();
    State state;
    host->load_settings(state);
    host->refresh(state);
    state.depth = Depth::tracks;
    state.artifact_mode = ArtifactMode::sleeve;
    state.sleeve_progress = 1.f;
    state.detail_album_index = 0;
    state.albums[0].title = L"夜色里的回声与漫长旅途 Live Sessions Expanded Edition";
    state.albums[0].artist = L"Haruka Sato & The Midnight Orchestra";
    state.albums[0].tracks.resize(24, state.albums[0].tracks.front());
    for (size_t i = 0; i < 24; ++i) {
        state.albums[0].tracks[i].disc = static_cast<unsigned>(i / 6 + 1);
        state.albums[0].tracks[i].number = static_cast<unsigned>(i % 6 + 1);
        state.albums[0].tracks[i].source_index = i;
        if (i) state.albums[0].tracks[i].id += "/" + std::to_string(i);
        state.albums[0].tracks[i].title = L"雨夜的回声与遥远星光 Extended Live Recording " + std::to_wstring(i + 1);
    }
    state.albums[0].invalidate_track_layout();
    state.detail_scroll = 310;
    state.focus_command = Command::track_select;
    state.focus_index = 6;
    Renderer renderer;
    for (auto theme : {ThemeId::graphite_silver, ThemeId::silver_fog}) {
        state.amber_options.theme = AmberTheme::panel;
        state.theme = theme;
        update_fluid_target(state);
        state.fluid.current = state.fluid.target;
        std::string name = theme == ThemeId::silver_fog ? "light" : "dark";
        renderer.snapshot(out_dir / ("boundary-" + name + "-dpi125.png"), 1250, 875, state, {}, 120.f);
        renderer.snapshot(out_dir / ("boundary-" + name + "-dpi200.png"), 1280, 960, state, {}, 192.f);
    }
    state = State{};
    host->load_settings(state);
    host->refresh(state);
    state.album_mode = AlbumMode::grid;
    state.sidebar_progress = 0;
    state.sidebar_collapsed = true;
    Renderer transitions;
    bool available = false;
    auto art = [&](const std::wstring& key) -> const Pixels* { return available ? host->artwork(key) : nullptr; };
    for (int i = 0; i < 4; ++i) {
        state.visual_time = i == 0 ? 0 : (i == 1 ? .01 : i == 2 ? .12 : .3);
        available = i > 0;
        transitions.snapshot(out_dir / ("artwork-arrival-" + std::to_string(i) + ".png"), 1000, 700, state, art, 96.f, nullptr, true);
    }
    return 0;
}

int run_style_snapshots(const std::filesystem::path& out_dir) {
    using namespace amber;
    std::filesystem::create_directories(out_dir);
    auto host = make_preview_host();
    State state;
    host->load_settings(state);
    host->refresh(state);
    state.depth = Depth::tracks;
    state.detail_album_index = 2;
    auto& album = state.albums[2];
    album.title = L"夜色里的回声与漫长旅途 Live Sessions Expanded Edition";
    album.artist = L"Haruka Sato & The Midnight Orchestra";
    album.tracks.resize(18, album.tracks.front());
    for (size_t i = 0; i < album.tracks.size(); ++i) {
        auto& track = album.tracks[i];
        track.id += "/" + std::to_string(i);
        track.source_index = i;
        track.disc = static_cast<unsigned>(i / 9 + 1);
        track.number = static_cast<unsigned>(i % 9 + 1);
        track.title = i % 2 ? L"雨夜的回声与遥远星光 Extended Live Recording" : L"Midnight on the Way Home";
        track.artist = i % 2 ? L"Haruka Sato" : album.artist;
        track.favorite = i % 3 == 0;
    }
    album.invalidate_track_layout();
    state.invalidate_favorites();
    host->execute(Command::track_play, 0, 0.f, state, nullptr, POINT{0, 0});
    state.playback.track_id = album.tracks[0].id;
    state.playback.title = album.tracks[0].title;
    state.playback.artist = album.tracks[0].artist;
    state.playback.album_key = album.key;
    state.playback.playing_item_index = 0;
    host->execute(Command::detail_enqueue, 0, 0.f, state, nullptr, POINT{0, 0});
    state.status_notice_timer = 0.0;
    state.focused_track_index = 1;
    state.hover_command = Command::track_select;
    state.hover_index = 2;
    state.focus_command = Command::track_select;
    state.focus_index = 3;
    state.tonearm_angle = 15.f;
    state.vinyl_angle = 18.f;
    Renderer renderer;
    auto art = [&](const std::wstring& key) { return host->artwork(key); };
    for (auto theme : {ThemeId::graphite_silver, ThemeId::silver_fog}) {
        state.amber_options.theme = AmberTheme::panel;
        state.theme = theme;
        update_fluid_target(state);
        state.fluid.current = state.fluid.target;
        const std::string name = theme == ThemeId::silver_fog ? "light" : "dark";
        for (auto density : {LayoutDensity::comfortable, LayoutDensity::compact}) {
            state.density = density;
            const std::string suffix = name + (density == LayoutDensity::compact ? "-compact" : "-comfortable");
            state.depth = Depth::tracks;
            renderer.snapshot(out_dir / ("detail-" + suffix + ".png"), 1440, 900, state, art);
            state.queue_open = true;
            state.selected_queue_index = 1;
            state.focus_command = state.hover_command = Command::queue_select;
            if (state.queue.size() > 1) state.focus_index = state.hover_index = state.queue[1].entry_id;
            renderer.snapshot(out_dir / ("queue-" + suffix + ".png"), 1440, 900, state, art);
            state.queue_open = false;
            state.focus_command = state.hover_command = Command::track_select;
            state.focus_index = 3;
            state.hover_index = 2;
            state.depth = Depth::albums;
            state.album_mode = AlbumMode::grid;
            renderer.snapshot(out_dir / ("wall-" + suffix + ".png"), 1440, 900, state, art);
        }
        state.depth = Depth::tracks;
        state.density = LayoutDensity::compact;
        renderer.snapshot(out_dir / ("detail-" + name + "-dpi150.png"), 1500, 1050, state, art, 144.f);
        renderer.snapshot(out_dir / ("detail-" + name + "-320.png"), 320, 480, state, art);
        renderer.snapshot(out_dir / ("detail-" + name + "-640.png"), 1280, 960, state, art, 192.f);
        state.drawer_open = true;
        renderer.snapshot(out_dir / ("drawer-" + name + ".png"), 360, 700, state, art);
        state.drawer_open = false;
        state.favorites_view = true;
        state.selected_fav_index = 1;
        state.focus_command = Command::fav_track_select;
        state.focus_index = 2;
        state.hover_command = Command::fav_track_select;
        state.hover_index = 3;
        renderer.snapshot(out_dir / ("favorites-" + name + ".png"), 1000, 700, state, art);
        state.favorites_view = false;
        state.focus_command = state.hover_command = Command::track_select;
        state.focus_index = 3;
        state.hover_index = 2;
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_init = SUCCEEDED(com_hr);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg(argv[i]);
        const bool sidebar_snapshots = arg == L"--sidebar-snapshot";
        const bool interaction_snapshots = arg == L"--interaction-snapshot";
        const bool completion_snapshots = arg == L"--completion-snapshot";
        const bool style_snapshots = arg == L"--style-snapshot";
        if (arg == L"--snapshot" || sidebar_snapshots || interaction_snapshots || completion_snapshots || style_snapshots) {
            if (i + 1 >= argc) {
                LocalFree(argv);
                if (com_init) CoUninitialize();
                return 2;
            }
            std::filesystem::path out_dir = argv[i + 1];
            LocalFree(argv);
            int code = 0;
            try {
                code = style_snapshots ? run_style_snapshots(out_dir) : completion_snapshots ? run_completion_snapshots(out_dir) : interaction_snapshots ? run_interaction_snapshots(out_dir) :
                       (sidebar_snapshots ? run_sidebar_snapshots(out_dir) : run_snapshots(out_dir));
            } catch (const std::exception& err) {
                std::ofstream log(out_dir / "snapshot-error.txt", std::ios::binary | std::ios::trunc);
                log << err.what() << "\n";
                code = 2;
            }
            if (com_init) CoUninitialize();
            return code;
        }
    }
    if (argv) LocalFree(argv);

    auto view = std::make_unique<amber::NativeView>(amber::make_preview_host());
    view->state().amber_dashboard = true;
    view->set_enforce_min_size(true);
    if (!view->create(nullptr, {80.f, 60.f, 1440.f, 900.f}, false)) {
        view.reset();
        amber::NativeView::shutdown();
        if (com_init) CoUninitialize();
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    view.reset();
    amber::NativeView::shutdown();
    if (com_init) CoUninitialize();
    return 0;
}
