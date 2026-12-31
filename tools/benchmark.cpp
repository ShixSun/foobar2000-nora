#include "../views/native_view.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <psapi.h>

using namespace amber;
using Clock = std::chrono::steady_clock;

namespace {
class BenchmarkHost : public Host {
public:
    mutable size_t artwork_reads = 0;
    void bind(HWND) override {}
    void load_settings(State&) override {}
    void save_settings(const State&) override {}
    void refresh(State&) override {}
    void tick(State&, double) override {}
    const Pixels* artwork(const std::wstring&) const override { ++artwork_reads; return nullptr; }
    void execute(Command, size_t, float, State&, HWND, POINT) override {}
    void import_paths(const std::vector<std::filesystem::path>&, State&, HWND, size_t = SIZE_MAX) override {}
};

template<typename F> double timed(F&& f) {
    auto start = Clock::now();
    f();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double percentile(std::vector<double> values, double p) {
    std::sort(values.begin(), values.end());
    return values.empty() ? 0.0 : values[static_cast<size_t>((values.size() - 1) * p)];
}

double cpu_ms() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    auto value = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return (value(kernel) + value(user)) / 10000.0;
}

void pump(double seconds) {
    auto start = Clock::now();
    while (std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjectsEx(0, nullptr, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::ofstream out(std::filesystem::path(argv[1]), std::ios::trunc);
    if (!out.is_open()) {
        CoUninitialize();
        return 4;
    }
    out << std::fixed << std::setprecision(4) << "{\n";
    {
        std::vector<Track> tracks;
        for (unsigned i = 0; i < 2000; ++i) {
            Track t;
            t.id = "track-" + std::to_string(i);
            t.title = L"Track " + std::to_wstring(i);
            t.album = L"Large compilation";
            t.artist = L"Artist";
            t.path = L"music/compilation/" + std::to_wstring(i) + L".flac";
            t.number = i + 1;
            tracks.push_back(std::move(t));
        }
        std::vector<Album> grouped;
        double grouping = timed([&] { grouped = group_albums(std::move(tracks)); });
        if (grouped.size() != 1 || grouped.front().tracks.size() != 2000) return 3;
        out << "  \"group_2000_tracks_ms\": " << grouping << ",\n";

        auto host = std::make_unique<BenchmarkHost>();
        auto* probe = host.get();
        NativeView view(std::move(host));
        State& state = view.state();
        state.albums.resize(10000);
        for (size_t i = 0; i < state.albums.size(); ++i) {
            state.albums[i].key = L"album-" + std::to_wstring(i);
            state.albums[i].title = state.albums[i].key;
            state.albums[i].artist = L"Artist";
        }
        state.playback.album_key = state.albums.back().key;
        state.cf.pos = state.cf.target = 9999;
        state.cf.pause_remaining = 0.0;
        state.fluid.current = state.fluid.target;
        std::vector<double> steps;
        for (int i = 0; i < 240; ++i) steps.push_back(timed([&] { view.step(1.0 / 60.0); }));
        out << "  \"step_10000_albums_p95_ms\": " << percentile(steps, 0.95) << ",\n"
            << "  \"step_artwork_lookups\": " << probe->artwork_reads << ",\n";

        auto preview = make_preview_host();
        State scene;
        preview->load_settings(scene);
        preview->refresh(scene);
        Renderer renderer;
        auto art = [&](const std::wstring& key) { return preview->artwork(key); };
        out << "  \"render_wall_ms\": {\n";
        for (int mode = 0; mode < 4; ++mode) {
            scene.depth = mode == 2 ? Depth::tracks : Depth::albums;
            scene.album_mode = mode == 1 ? AlbumMode::grid : AlbumMode::coverflow;
            scene.lyrics_open = mode == 3;
            scene.lyrics_progress = mode == 3 ? 1.f : 0.f;
            if (mode == 3) {
                scene.lyrics.clear();
                for (int i = 0; i < 500; ++i) {
                    scene.lyrics.push_back({double(i * 3), L"Lyric line " + std::to_wstring(i), L"Translation " + std::to_wstring(i)});
                }
                scene.playback.duration = 1500;
            }
            double cold = timed([&] { renderer.snapshot({}, 1440, 900, scene, art); });
            std::vector<double> frames;
            for (int i = 0; i < 90; ++i) {
                scene.playback.elapsed += 1.0 / 60.0;
                scene.vinyl_angle += 0.375f;
                step_fluid_mesh(scene, 1.0 / 60.0);
                frames.push_back(timed([&] { renderer.snapshot({}, 1440, 900, scene, art); }));
            }
            const char* names[] = {"coverflow", "wall", "vinyl", "lyrics_500_lines"};
            out << "    \"" << names[mode] << "\": {\"first\": " << cold
                << ", \"warm_p50\": " << percentile(frames, 0.50)
                << ", \"warm_p95\": " << percentile(frames, 0.95) << "}" << (mode == 3 ? "\n" : ",\n");
        }
        out << "  },\n";
        out << "  \"device_init_ms\": " << renderer.device_init_ms() << ",\n";
        out << "  \"device_worker_ms\": " << renderer.device_worker_ms() << ",\n";
        out << "  \"device_ui_ms\": " << renderer.device_ui_ms() << ",\n";

        // Exercise changing geometry, including first collapse, expansion and rapid reversal.
        out << "  \"sidebar_animation\": {\n";
        for (int mode = 0; mode < 4; ++mode) {
            NativeView animated(make_preview_host());
            animated.host().load_settings(animated.state());
            animated.host().refresh(animated.state());
            State& s = animated.state();
            s.album_mode = mode == 2 ? AlbumMode::grid : AlbumMode::coverflow;
            s.depth = mode == 3 ? Depth::tracks : Depth::albums;
            s.cf.pause_remaining = 1000.0;
            if (mode == 1 && !s.albums.empty()) {
                s.albums.resize(2000, s.albums.front());
                for (auto& album : s.albums) {
                    if (!album.tracks.empty()) album.tracks.resize(100, album.tracks.front());
                }
            }
            unsigned width = mode == 1 ? 1440 : 1000;
            auto lookup = [&](const std::wstring& key) { return animated.host().artwork(key); };
            auto& drawing = animated.renderer();
            drawing.snapshot({}, width, 900, s, lookup);
            auto cards_before = drawing.coverflow_builds();
            auto text_before = drawing.text_layout_builds();
            auto shadows_before = drawing.shadow_builds();
            std::vector<double> frames;
            for (int frame = 0; frame < 120; ++frame) {
                if (frame == 0 || frame == 60 || frame == 74) s.sidebar_collapsed = true;
                if (frame == 30 || frame == 68 || frame == 90) s.sidebar_collapsed = false;
                frames.push_back(timed([&] {
                    animated.step(1.0 / 60.0);
                    drawing.snapshot({}, width, 900, s, lookup);
                }));
            }
            const char* names[] = {"coverflow_1000", "library_200000_tracks", "wall_1000", "detail_1000"};
            out << "    \"" << names[mode] << "\": {\"p50_ms\": " << percentile(frames, 0.5)
                << ", \"p95_ms\": " << percentile(frames, 0.95) << ", \"max_ms\": " << *std::max_element(frames.begin(), frames.end())
                << ", \"cover_builds\": " << drawing.coverflow_builds() - cards_before
                << ", \"text_builds\": " << drawing.text_layout_builds() - text_before
                << ", \"shadow_builds\": " << drawing.shadow_builds() - shadows_before
                << ", \"slowest_frame\": " << std::max_element(frames.begin(), frames.end()) - frames.begin() << "}"
                << (mode == 3 ? "\n" : ",\n");
        }
        out << "  },\n";

        // Long multi-disc lists exercise geometry queries and deep scrolling.
        {
            State large;
            preview->load_settings(large);
            preview->refresh(large);
            large.depth = Depth::tracks;
            auto& album = large.albums.front();
            album.tracks.resize(20000, album.tracks.front());
            for (size_t i = 0; i < album.tracks.size(); ++i) {
                album.tracks[i].id = "long-track-" + std::to_string(i);
                album.tracks[i].title = L"Track " + std::to_wstring(i);
                album.tracks[i].disc = static_cast<unsigned>(i / 100 + 1);
            }
            auto layout = compute_layout(1440, 900, large);
            double checksum = 0.0;
            double cold_query = timed([&] { checksum += compute_detail_track_y(album, 18000); });
            std::vector<double> queries;
            for (size_t i = 0; i < 1000; ++i) {
                queries.push_back(timed([&] {
                    checksum += compute_detail_track_y(album, 18000 + i % 1000);
                    checksum += compute_detail_max_scroll(large, layout);
                }));
            }
            large.detail_scroll = compute_detail_track_y(album, 18000);
            Renderer list_renderer;
            list_renderer.snapshot({}, 1440, 900, large, art);
            std::vector<double> frames;
            for (int i = 0; i < 120; ++i) {
                large.detail_scroll += 12.f;
                large.vinyl_angle += 0.375f;
                frames.push_back(timed([&] { list_renderer.snapshot({}, 1440, 900, large, art); }));
            }
            const double comfortable_render = percentile(frames, .95);
            large.density = LayoutDensity::compact;
            const double compact_query = timed([&] {
                large.detail_scroll = compute_detail_track_y(album, 18000, large.density);
            });
            list_renderer.snapshot({}, 1440, 900, large, art);
            frames.clear();
            for (int i = 0; i < 120; ++i) {
                large.detail_scroll += 12.f;
                large.vinyl_angle += .375f;
                frames.push_back(timed([&] { list_renderer.snapshot({}, 1440, 900, large, art); }));
            }
            out << "  \"detail_20000_tracks\": {\"cold_query_ms\": " << cold_query
                << ", \"query_p95_ms\": " << percentile(queries, 0.95)
                << ", \"render_p95_ms\": " << comfortable_render
                << ", \"compact_relayout_ms\": " << compact_query
                << ", \"compact_render_p95_ms\": " << percentile(frames, .95)
                << ", \"checksum\": " << checksum << "},\n";
        }

        // Production Amber dashboard rendering + 5,000-track CJK search latency benchmark.
        {
            State dash;
            preview->load_settings(dash);
            preview->refresh(dash);
            dash.amber_dashboard = true;
            Renderer dash_renderer;
            out << "  \"dashboard_render_ms\": {\n";
            for (int mode = 0; mode < 4; ++mode) {
                dash.depth = mode == 2 ? Depth::tracks : Depth::albums;
                dash.album_mode = mode == 1 ? AlbumMode::grid : AlbumMode::coverflow;
                dash.amber_focus_lyrics = mode == 3;
                double cold = timed([&] { dash_renderer.snapshot({}, 1440, 900, dash, art); });
                std::vector<double> frames;
                for (int i = 0; i < 60; ++i) {
                    dash.visual_time += 1.0 / 60.0;
                    dash.playback.elapsed += 1.0 / 60.0;
                    frames.push_back(timed([&] { dash_renderer.snapshot({}, 1440, 900, dash, art); }));
                }
                const char* names[] = {"coverflow", "wall", "tracks", "focus_lyrics"};
                out << "    \"" << names[mode] << "\": {\"first\": " << cold
                    << ", \"warm_p50\": " << percentile(frames, 0.50)
                    << ", \"warm_p95\": " << percentile(frames, 0.95) << "}" << (mode == 3 ? "\n" : ",\n");
            }
            out << "  },\n";

            State search_state;
            search_state.active_playlist_id = search_state.catalog_playlist_id = "cjk-5000";
            search_state.albums.resize(500);
            for (size_t a = 0; a < 500; ++a) {
                auto& alb = search_state.albums[a];
                alb.key = L"alb-" + std::to_wstring(a);
                alb.title = L"華語精選輯 " + std::to_wstring(a);
                alb.artist = (a % 5 == 0) ? L"張國榮" : L"陳奕迅";
                alb.year = L"2001";
                alb.tracks.resize(10);
                for (size_t t = 0; t < 10; ++t) {
                    alb.tracks[t].id = "t-" + std::to_string(a) + "-" + std::to_string(t);
                    alb.tracks[t].title = L"風繼續吹 Café " + std::to_wstring(a * 10 + t);
                    alb.tracks[t].artist = alb.artist;
                }
            }
            search_state.search_query = L"张国荣 cafe";
            const double search_cold = timed([&] { update_search_results(search_state); });
            std::vector<double> search_warm;
            const std::wstring queries[] = {L"张国荣", L"风继续吹", L"陈奕迅 cafe", L"华语精选 42", L"张国荣 499"};
            for (int i = 0; i < 50; ++i) {
                search_state.search_query = queries[i % 5];
                search_warm.push_back(timed([&] { update_search_results(search_state); }));
            }
            out << "  \"cjk_search_5000_tracks\": {\"cold_index_ms\": " << search_cold
                << ", \"warm_p50_ms\": " << percentile(search_warm, 0.50)
                << ", \"warm_p95_ms\": " << percentile(search_warm, 0.95) << "},\n";
        }

        HWND hwnd = view.create(nullptr, {0.f, 0.f, 1440.f, 900.f}, false);
        if (!hwnd) return 4;
        state.albums.clear();
        state.playback.playing = true;
        state.lyrics_open = true;
        state.lyrics_progress = 1.f;
        pump(0.5);
        auto frames = view.renderer().frame_count();
        double cpu = cpu_ms();
        pump(2.0);
        out << "  \"visible_playback_frames_2s\": " << view.renderer().frame_count() - frames << ",\n"
            << "  \"visible_playback_cpu_ms_2s\": " << cpu_ms() - cpu << ",\n";
        ShowWindow(hwnd, SW_HIDE);
        pump(0.3);
        frames = view.renderer().frame_count();
        cpu = cpu_ms();
        pump(2.0);
        out << "  \"hidden_frames_2s\": " << view.renderer().frame_count() - frames << ",\n"
            << "  \"hidden_cpu_ms_2s\": " << cpu_ms() - cpu << ",\n";
        PROCESS_MEMORY_COUNTERS memory{};
        K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
        out << "  \"peak_working_set_mib\": " << memory.PeakWorkingSetSize / (1024.0 * 1024.0) << "\n";
        view.destroy();
    }
    NativeView::shutdown();
    CoUninitialize();
    out << "}\n";
    return 0;
}
