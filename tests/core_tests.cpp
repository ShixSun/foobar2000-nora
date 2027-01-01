#include "../core/model.h"

#include <cmath>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

int passed = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED " << message << "\n";
        std::exit(1);
    }
    ++passed;
}

} // namespace

int main() {
    using namespace amber;

    {
        State selection;
        selection.albums.resize(2);
        selection.albums[0].tracks.resize(6);
        selection.albums[1].tracks.resize(2);
        selection.select_track_row(1, false, false);
        selection.select_track_row(4, false, true);
        check(selection.track_action_rows(2) == std::vector<size_t>{1, 2, 3, 4}, "Shift selects an inclusive range");
        selection.select_track_row(2, false, true);
        check(selection.track_action_rows(1) == std::vector<size_t>{1, 2}, "reversing Shift selection shrinks to the original anchor");
        selection.select_track_row(5, true, false);
        selection.select_track_row(4, true, true);
        check(selection.track_action_rows(5) == std::vector<size_t>{1, 2, 4, 5} &&
              selection.track_action_rows(3) == std::vector<size_t>{3}, "disjoint selection preserves display order and outside actions stay single");
        selection.select_track_row(4, true, false);
        check(!selection.track_row_selected(4) && selection.track_row_selected(5), "Ctrl removes an individual selected row");
        selection.select_all_tracks();
        check(selection.track_action_rows(0).size() == 6, "select all is limited to the current album");
        open_album_detail(selection, 1, {0, 0, 1280, 800});
        check(selection.selected_track_rows.empty() && selection.focused_track_index == -1, "another album resets the batch and its anchor");
        selection.select_track_row(0, false, false);
        selection.select_track_row(0, true, false);
        check(selection.focused_track_index == -1 && !selection.track_row_selected(0), "Ctrl on the last selected row leaves no keyboard target");
    }

    for (unsigned rate : {44100u, 96000u}) {
        AudioVisualState audio;
        std::vector<double> bins(4096 * 2);
        const size_t tone_bin = static_cast<size_t>(std::round(1000.0 * 8192 / rate));
        bins[tone_bin * 2 + 1] = .01;
        for (int i = 0; i < 40; ++i) update_spectrum(audio, bins, 2, rate, .025);
        const size_t peak = std::max_element(audio.spectrum.begin(), audio.spectrum.end()) - audio.spectrum.begin();
        check(peak >= 34 && peak <= 37 && audio.spectrum[peak] > .5f,
              "spectrum retains a quiet 1 kHz right-channel tone at different sample rates");
        for (int i = 0; i < 160; ++i) update_spectrum(audio, {}, 0, 0, .025);
        check(*std::max_element(audio.spectrum.begin(), audio.spectrum.end()) < .001f &&
              *std::max_element(audio.spectrum_peaks.begin(), audio.spectrum_peaks.end()) < .001f,
              "spectrum and peak markers decay completely to silence");
    }

    {
        AudioVisualState coarse, fine;
        for (int i = 0; i < 10; ++i) update_level_meter(coarse, .25f, .10f, .03);
        for (int i = 0; i < 30; ++i) update_level_meter(fine, .25f, .10f, .01);
        check(std::abs(coarse.rms_left - fine.rms_left) < .00001f &&
              coarse.rms_left > .22f && coarse.rms_left < .24f && coarse.rms_right < .10f,
              "stereo VU approaches the signal in 300 ms independently of callback cadence");
        update_level_meter(coarse, 0.f, 0.f, .1);
        check(coarse.rms_left > .14f && coarse.rms_left < .18f && coarse.rms_left > coarse.rms_right,
              "VU needles release progressively and preserve separate channel levels");
        for (int i = 0; i < 100; ++i) update_level_meter(coarse, 0.f, 0.f, .05);
        check(coarse.rms_left == 0.f && coarse.rms_right == 0.f, "VU needles settle completely at silence");
    }

    // 1. Wrap-around & modulo math
    check(mod_int(-1, 10) == 9, "mod_int negative wrap");
    check(mod_int(13, 10) == 3, "mod_int positive wrap");
    check(std::abs(wrap_delta(9.0, 10) - (-1.0)) < 1e-6, "wrap_delta shortest arc negative");
    check(std::abs(wrap_delta(-9.0, 10) - 1.0) < 1e-6, "wrap_delta shortest arc positive");
    check(std::abs(wrap_delta(0.0, 10)) < 1e-6, "wrap_delta zero");

    // 2. Symmetric 3D CoverFlow S-curve
    auto left_slot = compute_coverflow_slot(-1.0, 10);
    auto right_slot = compute_coverflow_slot(1.0, 10);
    auto center_slot = compute_coverflow_slot(0.0, 10);
    check(center_slot.is_center && std::abs(center_slot.tx) < 1e-4f, "coverflow center x=0");
    check(std::abs(center_slot.tz - 132.f) < 1e-4f, "coverflow center tz=132");
    check(std::abs(left_slot.tx + right_slot.tx) < 1e-3f, "coverflow symmetric tx");
    check(std::abs(left_slot.rotate_y + right_slot.rotate_y) < 1e-3f, "coverflow symmetric rotateY");
    check(std::abs(left_slot.tz - right_slot.tz) < 1e-3f, "coverflow symmetric tz");
    check(left_slot.opacity > 0.9f && right_slot.opacity > 0.9f, "coverflow wing visible");
    auto far_slot = compute_coverflow_slot(4.6, 10);
    check(far_slot.opacity == 0.f, "coverflow far wing hidden");

    // 3. CoverFlow spring physics & manual-only settling (no auto-cruise)
    State state;
    for (int i = 0; i < 6; ++i) {
        Album a;
        a.key = L"alb-" + std::to_wstring(i);
        a.title = L"Album " + std::to_wstring(i);
        a.artist = L"Artist";
        a.year = L"2025";
        state.albums.push_back(a);
    }
    state.album_mode = AlbumMode::coverflow;
    state.cf.pos = 0.0;
    state.cf.target = 0.0;
    state.cf.pause_remaining = 0.0;
    for (int step = 0; step < 300; ++step) step_coverflow(state, 1.0 / 60.0);
    check(state.cf.target == 0.0, "coverflow stays stationary without auto-cruise");
    set_coverflow_target(state, 3.0, false);
    for (int step = 0; step < 180; ++step) step_coverflow(state, 1.0 / 60.0);
    check(std::abs(state.cf.pos - 3.0) < 0.02, "coverflow spring converges to target");
    {
        State small_cf;
        small_cf.album_mode = AlbumMode::coverflow;
        small_cf.albums.resize(3);
        set_coverflow_target(small_cf, -1.0, false);
        check(small_cf.cf.target == 0.0, "small CoverFlow (3 albums) clamps lower bound linearly without wrap glitch");
        set_coverflow_target(small_cf, 5.0, false);
        check(small_cf.cf.target == 2.0, "small CoverFlow (3 albums) clamps upper bound linearly without wrap glitch");
    }
    state.amber_dashboard = true;
    state.playback.album_key = state.albums[0].key;
    for (int step = 0; step < 600; ++step) step_coverflow(state, 1.0 / 60.0);
    check(std::abs(state.cf.pos - 3.0) < .02 && state.cf.target == 3.0,
          "Amber browsing stays on the chosen album while a different album plays");
    state.amber_dashboard = false;

    // 4. Album grouping, disc/track sorting, and spec formatting
    std::vector<Track> tracks;
    {
        Track t1;
        t1.id = media_id("a.flac", 0);
        t1.title = L"Second";
        t1.artist = L"Claire Vance";
        t1.album = L"Velvet Afterhours";
        t1.year = L"2025-05-01";
        t1.codec = L"FLAC";
        t1.bits = 24;
        t1.rate = 192000;
        t1.number = 2;
        t1.duration = 206.0;
        tracks.push_back(t1);

        Track t2;
        t2.id = media_id("b.flac", 0);
        t2.title = L"First";
        t2.artist = L"Claire Vance";
        t2.album = L"Velvet Afterhours";
        t2.year = L"2025";
        t2.codec = L"FLAC";
        t2.bits = 24;
        t2.rate = 192000;
        t2.number = 1;
        t2.duration = 232.0;
        tracks.push_back(t2);

        Track t3;
        t3.id = media_id("c.dsf", 0);
        t3.title = L"Drift";
        t3.artist = L"Soren";
        t3.album = L"Silent Fjord";
        t3.year = L"2024";
        t3.codec = L"DSD";
        t3.rate = 2822400;
        t3.number = 1;
        t3.duration = 274.0;
        tracks.push_back(t3);
    }
    auto albums = group_albums(tracks);
    check(albums.size() == 2, "group_albums groups into 2 albums");
    check(albums[0].tracks.size() == 2 && albums[0].tracks[0].title == L"First", "group_albums sorts tracks by track number");
    check(albums[0].spec == L"FLAC 24/192", "format_spec produces FLAC 24/192");
    check(albums[0].year == L"2025", "group_albums extracts 4-digit year");
    check(albums[1].spec == L"DSD 64", "format_spec produces DSD 64");
    check(std::abs(albums[0].total_duration - 438.0) < 1e-6, "group_albums sums total duration");

    sort_albums(albums, SortMode::title);
    check(albums[0].title == L"Silent Fjord", "sort_albums by title");
    sort_albums(albums, SortMode::title, SortDirection::descending);
    check(albums[0].title == L"Velvet Afterhours", "sort_albums by title descending");
    sort_albums(albums, SortMode::artist, SortDirection::ascending);
    check(albums[0].artist == L"Claire Vance", "sort_albums by artist ascending");
    sort_albums(albums, SortMode::artist, SortDirection::descending);
    check(albums[0].artist == L"Soren", "sort_albums by artist descending");
    sort_albums(albums, SortMode::year);
    check(albums[0].year == L"2025", "sort_albums by year descending");
    sort_albums(albums, SortMode::year, SortDirection::ascending);
    check(albums[0].year == L"2024", "sort_albums by year ascending");

    // Empty years always sort last in both ascending and descending year sorts; numbers sort naturally
    std::vector<Album> sort_edge(4);
    sort_edge[0].key = L"k1"; sort_edge[0].title = L"Vol 10"; sort_edge[0].artist = L"Beta";  sort_edge[0].year = L"1998";
    sort_edge[1].key = L"k2"; sort_edge[1].title = L"Vol 2";  sort_edge[1].artist = L"Alpha"; sort_edge[1].year = L"";
    sort_edge[2].key = L"k3"; sort_edge[2].title = L"Vol 1";  sort_edge[2].artist = L"";      sort_edge[2].year = L"2024";
    sort_edge[3].key = L"k4"; sort_edge[3].title = L"Vol 3";  sort_edge[3].artist = L"Gamma"; sort_edge[3].year = L"2010";
    sort_albums(sort_edge, SortMode::year, SortDirection::ascending);
    check(sort_edge[0].year == L"1998" && sort_edge[1].year == L"2010" && sort_edge[2].year == L"2024" && sort_edge[3].year.empty(),
          "sort_albums year ascending places empty years last");
    sort_albums(sort_edge, SortMode::year, SortDirection::descending);
    check(sort_edge[0].year == L"2024" && sort_edge[1].year == L"2010" && sort_edge[2].year == L"1998" && sort_edge[3].year.empty(),
          "sort_albums year descending places empty years last");
    sort_albums(sort_edge, SortMode::title, SortDirection::ascending);
    check(sort_edge[0].title == L"Vol 1" && sort_edge[1].title == L"Vol 2" && sort_edge[2].title == L"Vol 3" && sort_edge[3].title == L"Vol 10",
          "sort_albums title ascending uses natural numeric order");
    sort_albums(sort_edge, SortMode::title, SortDirection::descending);
    check(sort_edge[0].title == L"Vol 10" && sort_edge[3].title == L"Vol 1",
          "sort_albums title descending reverses natural numeric order");
    sort_albums(sort_edge, SortMode::artist, SortDirection::ascending);
    check(sort_edge[0].artist == L"Alpha" && sort_edge[3].artist.empty(),
          "sort_albums artist ascending places empty artists last");
    sort_albums(sort_edge, SortMode::artist, SortDirection::descending);
    check(sort_edge[0].artist == L"Gamma" && sort_edge[3].artist.empty(),
          "sort_albums artist descending places empty artists last");

    // 5. Bilingual LRC parsing & same-timestamp pairing
    std::wstring lrc =
        L"[ti:Test]\n"
        L"[00:00.00]细雨把十字路口磨成一面暗镜\n"
        L"[00:00.00]Fine rain polishes the crossing into a dark mirror\n"
        L"[00:26.50][01:02.00]红蓝霓虹在湿润柏油路面拉长\n"
        L"[00:26.52]Crimson and cyan stretch across wet asphalt\n";
    auto lines = parse_lrc(lrc);
    check(lines.size() == 3, "parse_lrc pairs bilingual lines and expands multi-tags");
    check(lines[0].orig == L"细雨把十字路口磨成一面暗镜", "parse_lrc original line");
    check(lines[0].trans == L"Fine rain polishes the crossing into a dark mirror", "parse_lrc translation line");
    check(lines[1].trans == L"Crimson and cyan stretch across wet asphalt", "parse_lrc pairs within 50ms tolerance");

    double sweep = 0.0;
    int idx = active_lyric_index(lines, 13.25, sweep, 200.0);
    check(idx == 0 && sweep > 0.45 && sweep < 0.55, "active_lyric_index computes sweep progress");

    // 5b. Enhanced word-timestamp LRC stripping + unsynced plain lyrics fallback
    bool synced = false;
    auto enh = parse_lrc(L"[00:10.00]<00:10.10>把悲伤<00:11.20>留给自己\n", &synced);
    check(synced && enh.size() == 1 && enh[0].orig == L"把悲伤留给自己", "parse_lrc strips inline enhanced timestamps");
    auto plain = parse_lrc(L"第一行纯文本歌词\n第二行纯文本歌词\n", &synced);
    check(!synced && plain.size() == 2 && plain[0].orig == L"第一行纯文本歌词", "parse_lrc supports unsynced plain lyrics");

    // 5bb. Uniform LRC offset handling regardless of metadata tag placement
    auto lrc_off_top = parse_lrc(L"[offset:500]\n[00:10.00]First\n[00:20.00]Second\n");
    auto lrc_off_bot = parse_lrc(L"[00:10.00]First\n[00:20.00]Second\n[offset:500]\n");
    check(lrc_off_top.size() == 2 && lrc_off_bot.size() == 2, "parse_lrc offset parsing counts");
    check(std::abs(lrc_off_top[0].time - 10.50) < 1e-4 && std::abs(lrc_off_top[1].time - 20.50) < 1e-4, "parse_lrc offset top");
    check(std::abs(lrc_off_bot[0].time - 10.50) < 1e-4 && std::abs(lrc_off_bot[1].time - 20.50) < 1e-4, "parse_lrc offset bottom matches top");

    // 5bc. Multi-release album grouping without track interleaving
    std::vector<Track> tide_tracks;
    Track o1; o1.album = L"Tide"; o1.artist = L"North"; o1.year = L"1998"; o1.disc = 1; o1.number = 1; o1.codec = L"FLAC"; o1.bits = 16; o1.rate = 44100; o1.source_index = 0; tide_tracks.push_back(o1);
    Track o2; o2.album = L"Tide"; o2.artist = L"North"; o2.year = L"1998"; o2.disc = 1; o2.number = 2; o2.codec = L"FLAC"; o2.bits = 16; o2.rate = 44100; o2.source_index = 1; tide_tracks.push_back(o2);
    Track r1; r1.album = L"Tide"; r1.artist = L"North"; r1.year = L"2020"; r1.disc = 1; r1.number = 1; r1.codec = L"FLAC"; r1.bits = 24; r1.rate = 96000; r1.source_index = 2; tide_tracks.push_back(r1);
    Track r2; r2.album = L"Tide"; r2.artist = L"North"; r2.year = L"2020"; r2.disc = 1; r2.number = 2; r2.codec = L"FLAC"; r2.bits = 24; r2.rate = 96000; r2.source_index = 3; tide_tracks.push_back(r2);
    auto tide_albs = group_albums(tide_tracks);
    check(tide_albs.size() == 2, "group_albums separates distinct release editions");
    check(tide_albs[0].tracks.size() == 2 && tide_albs[1].tracks.size() == 2, "group_albums preserves 2 tracks per edition");
    check(tide_albs[0].tracks[0].number == 1 && tide_albs[0].tracks[1].number == 2, "group_albums tracks ordered 1 then 2");
    check(tide_albs[1].tracks[0].number == 1 && tide_albs[1].tracks[1].number == 2, "group_albums tracks ordered 1 then 2 without interleave");

    // 5c. Aspect-fill center crop (object-fit cover)
    auto crop_wide = aspect_fill_crop(1600.f, 900.f, 200.f, 200.f);
    check(std::abs(crop_wide.x - 350.f) < 0.5f && std::abs(crop_wide.w - 900.f) < 0.5f && std::abs(crop_wide.h - 900.f) < 0.5f,
          "aspect_fill_crop center-crops wide cover to square");
    auto crop_tall = aspect_fill_crop(600.f, 1000.f, 200.f, 200.f);
    check(std::abs(crop_tall.y - 200.f) < 0.5f && std::abs(crop_tall.w - 600.f) < 0.5f && std::abs(crop_tall.h - 600.f) < 0.5f,
          "aspect_fill_crop center-crops tall cover to square");

    float fw = 0.f, fh = 0.f;
    fit_cover_size(680.f, 440.f, 400.f, 328.f, fw, fh);
    check(std::abs(fw - 400.f) < 1.f && fh < 300.f && std::abs((fw / fh) - (680.f / 440.f)) < 0.02f,
          "fit_cover_size preserves wide cover natural aspect ratio");
    fit_cover_size(420.f, 560.f, 400.f, 328.f, fw, fh);
    check(std::abs(fh - 328.f) < 1.f && fw < 300.f && std::abs((fw / fh) - (420.f / 560.f)) < 0.02f,
          "fit_cover_size preserves tall cover natural aspect ratio");

    // 6. UTF-16 LE BOM & UTF-8 decoding
    const char utf16_bytes[] = {
        char(0xFF), char(0xFE), '[', 0, '0', 0, '0', 0, ':', 0, '0', 0, '0', 0, ']', 0, 'A', 0
    };
    check(decode_text_bytes(std::string_view(utf16_bytes, sizeof(utf16_bytes))) == L"[00:00]A", "decode_text_bytes UTF-16 LE");

    // 7. Layout invariants at 1440x900, 1000x700, 640x480
    State layout_state;
    auto l1440 = compute_layout(1440.f, 900.f, layout_state);
    check(l1440.grid_cols == 5, "1440x900 album wall uses 5 columns");
    check(std::abs(l1440.fb_btn.cy() - 30.f) < 0.1f, "topbar foobar button centered on y=30");
    check(std::abs(l1440.sidebar_btn.cy() - 30.f) < 0.1f, "topbar sidebar button centered on y=30");
    check(std::abs(l1440.morph_btn.cy() - 30.f) < 0.1f, "topbar morph button centered on y=30");
    check(std::abs(l1440.dock.w - 810.f) < 0.1f && std::abs(l1440.dock.h - 86.f) < 0.1f, "dock size 810x86");
    check(std::abs(l1440.dock.cx() - (232.f + (1440.f - 232.f) * 0.5f)) < 1.f, "dock centered on main stage");
    layout_state.lyrics_open = true;
    layout_state.lyrics_progress = 1.f;
    auto l_lyr = compute_layout(1440.f, 900.f, layout_state);
    check(std::abs(l_lyr.dock.cx() - 720.f) < 1.f, "dock shifts to 50vw in immersive lyrics");

    layout_state.lyrics_open = false;
    layout_state.lyrics_progress = 0.f;
    auto l640 = compute_layout(640.f, 480.f, layout_state);
    check(l640.dock.w <= 604.f && l640.detail_compact, "640x480 compact fallback stays within viewport");

    for (float width : {640.f, 720.f, 1000.f, 1120.f, 1600.f}) {
        const AmberLayout dashboard = compute_amber_layout(width, 900.f);
        if (!dashboard.spectrum_panel.empty()) {
            check(dashboard.main_panel.right() < dashboard.spectrum_panel.x &&
                  dashboard.spectrum_panel.bottom() < dashboard.meter_face.y,
                  "Amber audio instruments share the right listening column with separated spectrum and stereo meters");
        } else {
            check(dashboard.lyrics_panel.empty() && dashboard.meter_panel.empty(),
                  "Amber hides spectrum and VU meters whenever the right lyrics column is hidden");
        }
        check(dashboard.playlist_panel.right() <= dashboard.main_panel.x,
              "Amber playlist column stays left of the main panel");
        check(dashboard.main_panel.right() <= width,
              "Amber main panel stays inside the viewport");
        check((width >= 760.f ? std::abs(dashboard.dock_play.cy() - dashboard.scrubber.cy()) < 1.f : dashboard.dock_play.bottom() <= dashboard.scrubber.y) &&
            dashboard.scrubber.x > dashboard.time_current.right() && dashboard.scrubber.right() < dashboard.time_total.x,
              "Amber waveform shares one row with controls on wide windows and wraps cleanly when narrow");
        if (width >= 1050.f) {
            check(dashboard.main_panel.right() < dashboard.meter_panel.x &&
                  dashboard.meter_panel.right() <= width - 9.f,
                  "Amber meter and lyrics column stays inside the viewport");
        } else if (width >= kAmberRailWidth) {
            check(dashboard.lyrics_panel.empty() && !dashboard.rail && dashboard.spectrum_panel.empty() && dashboard.meter_panel.empty(),
                  "hiding the lyrics column keeps the playlist sidebar full-height without meters");
        } else {
            check(dashboard.lyrics_panel.empty() && dashboard.rail && dashboard.spectrum_panel.empty(),
                  "narrow width folds the sidebar into an icon rail to give the main stage room");
        }
    }
    for (float width : {320.f, 360.f, 599.f, 600.f, 640.f, 719.f, 720.f, 760.f, 839.f, 840.f, 899.f, 900.f, 1000.f, 1049.f, 1050.f, 1179.f, 1180.f, 1440.f, 1920.f}) {
        const AmberLayout dashboard = compute_amber_layout(width, 480.f);
        std::vector<Rect> controls{
            dashboard.dock_prev, dashboard.dock_play, dashboard.dock_next,
            dashboard.scrubber, dashboard.time_current, dashboard.time_total};
        std::vector<Rect> utilities{
            dashboard.dock_cover, dashboard.dock_meta, dashboard.dock_favorite,
            dashboard.dock_order, dashboard.dock_lyrics, dashboard.dock_queue, dashboard.dock_volume};
        check(!dashboard.sidebar_toggle.empty() && !dashboard.search_btn.empty() && !dashboard.playlist_add_btn.empty() &&
              (dashboard.dock_settings.empty() ||
               (dashboard.dock_settings.right() <= dashboard.playlist_panel.right() &&
                dashboard.dock_settings.y >= dashboard.playlist_rows.bottom())) &&
              (dashboard.rail
                  ? (dashboard.sidebar_toggle.bottom() < dashboard.search_btn.y &&
                     dashboard.search_btn.bottom() < dashboard.playlist_add_btn.y &&
                     dashboard.playlist_add_btn.bottom() < dashboard.playlist_favorites.y)
                  : (dashboard.sidebar_toggle.right() < dashboard.search_btn.x &&
                     dashboard.search_btn.right() < dashboard.playlist_add_btn.x &&
                     dashboard.playlist_add_btn.right() <= dashboard.playlist_panel.right() &&
                     dashboard.sidebar_toggle.bottom() < dashboard.playlist_favorites.y)),
              "Amber places global search & create in sidebar header and anchors settings cleanly at sidebar footer");
        bool separated = true;
        for (const Rect a : utilities) {
            if (a.empty()) continue;
            separated &= a.y >= dashboard.dock.y && a.bottom() <= dashboard.dock.bottom();
            controls.push_back(a);
        }
        for (size_t i = 0; i < controls.size(); ++i) {
            const Rect a = controls[i];
            separated &= !a.empty() && a.x >= 0.f && a.right() <= width && a.y >= 0.f && a.bottom() <= dashboard.height;
            if (i < 6) separated &= a.y >= dashboard.dock.y && a.bottom() <= dashboard.dock.bottom();
            for (size_t j = i + 1; j < controls.size(); ++j) {
                const Rect b = controls[j];
                if (b.empty()) continue;
                separated &= !(a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom());
            }
        }
        if (!separated) std::cerr << "Dock width " << width << "\n";
        check(separated, "Amber song transport waveform and utilities share the bottom bar without overlap across breakpoints");
        check(dashboard.scrubber.w >= 100.f && dashboard.dock_play.w >= 40.f &&
              dashboard.dock_prev.w >= 30.f && dashboard.dock_prev.h >= 30.f &&
              dashboard.dock_next.w >= 30.f && dashboard.dock_next.h >= 30.f &&
              dashboard.dock_order.w >= 30.f && dashboard.dock_order.h >= 30.f &&
              dashboard.dock_theme.empty() &&
              dashboard.dock_inline_volume_slider.empty() &&
              dashboard.dock_lyrics.w >= 30.f && dashboard.dock_volume.w >= 30.f,
              "Amber minimalist dock preserves usable seeking, playback order and clean core targets without redundant controls");
        check(dashboard.height - dashboard.dock.y <= (width >= 760.f ? 72.f : 84.f),
              "Amber dock stays compact at 72px wide and 84px stacked");
        check(dashboard.dock_prev.right() < dashboard.dock_play.x && dashboard.dock_play.right() < dashboard.dock_next.x &&
            std::abs(dashboard.dock_prev.cy() - dashboard.dock_play.cy()) < .1f &&
            std::abs(dashboard.dock_next.cy() - dashboard.dock_play.cy()) < .1f &&
            (width >= 760.f ? std::abs(dashboard.scrubber.cy() - dashboard.dock_play.cy()) < 1.f && dashboard.dock_next.right() < dashboard.time_current.x
                            : dashboard.dock_play.bottom() <= dashboard.scrubber.y),
              "Amber transport aligns inline with the waveform on wide windows and stacks cleanly when narrow");
        State volume_state;
        volume_state.vol_open = true;
        const auto volume_layout = compute_amber_layout(width, 480.f, volume_state);
        check(volume_layout.dock_volume.x == dashboard.dock_volume.x,
              "opening volume leaves the toolbar buttons in their original positions");
        check(volume_layout.volume_popup.y >= 10.f && volume_layout.volume_popup.bottom() < volume_layout.dock.y &&
            volume_layout.volume_popup.x >= 10.f && volume_layout.volume_popup.right() <= width - 10.f &&
            volume_layout.volume_popup.h > volume_layout.volume_popup.w &&
            volume_layout.dock_volume_slider.bottom() <= volume_layout.volume_mute.y &&
            volume_layout.volume_mute.bottom() <= volume_layout.volume_popup.bottom(),
              "Amber vertical volume popup fits above the volume icon and stacks slider above mute");
        check(volume_layout.dock_inline_volume_slider.empty(),
              "wide dock uses only a single volume icon opening the vertical popover");
        check((!dashboard.dock_queue.empty() == (width >= 340.f)) && dashboard.queue_popup.empty(),
              "Amber fits the queue button where the dock has room and keeps the popover closed at rest");
    }
    State gallery_state_default;
    gallery_state_default.album_mode = AlbumMode::coverflow;
    const auto amber_gallery_1440 = compute_amber_layout(1440.f, 900.f, gallery_state_default);
    {
        const auto& wide = amber_gallery_1440;
        check(State{}.album_mode == AlbumMode::grid && State{}.amber_options.view == AmberStartView::overview,
              "default browse view across the application is Album Wall");
        check(wide.gallery_art.bottom() < wide.gallery_caption.y &&
            !wide.gallery_play.empty() && !wide.tracks_expand.empty() && wide.track_toggle.empty() &&
            wide.gallery_caption.bottom() < wide.gallery_play.y && wide.gallery_play.bottom() <= wide.dock.y &&
            wide.gallery_play.right() < wide.tracks_expand.x && wide.gallery_now_playing.empty() &&
            wide.track_rows.empty() && wide.stage_art.empty(),
            "wide gallery gives coverflow a balanced showcase with album caption and actions below");
        for (float width : {320.f, 360.f}) {
            const auto portrait = compute_amber_layout(width, 600.f, gallery_state_default);
            check(portrait.gallery_art.bottom() < portrait.gallery_caption.y && portrait.gallery_play.bottom() <= portrait.dock.y &&
                portrait.track_rows.empty() && portrait.dock_cover.w >= 32.f && portrait.dock_cover.right() < portrait.dock_prev.x,
                "portrait gallery keeps its album caption and actions independently accessible");
        }
    }
    {
        bool navigation_clear = true, instruments_clear = true;
        for (float width : {320.f, 360.f, 600.f, 640.f, 1000.f, 1050.f, 1440.f, 1920.f}) {
            State browse;
            browse.album_mode = AlbumMode::coverflow;
            const auto cover = compute_amber_layout(width, 900.f, browse);
            browse.album_mode = AlbumMode::grid;
            const auto wall_l = compute_amber_layout(width, 900.f, browse);
            browse.album_mode = AlbumMode::list;
            const auto list_l = compute_amber_layout(width, 900.f, browse);
            browse.depth = Depth::tracks;
            const auto tracks = compute_amber_layout(width, 900.f, browse);
            const bool wide_switcher = cover.main_panel.w >= 460.f &&
                (cover.view_tabs.w > cover.view_tabs.h + 1.f);
            if (wide_switcher) {
                navigation_clear &= !cover.view_tabs.empty() && !wall_l.view_tabs.empty() && !list_l.view_tabs.empty() &&
                    tracks.view_tabs.empty() &&
                    !cover.view_gallery.empty() && !cover.view_overview.empty() && !cover.view_list.empty() &&
                    cover.view_gallery.right() < cover.view_overview.x &&
                    cover.view_overview.right() < cover.view_list.x &&
                    cover.view_list.right() <= cover.main_panel.right() &&
                    !tracks.stage_back.empty();
            } else {
                navigation_clear &= !cover.view_tabs.empty() && !wall_l.view_tabs.empty() && !list_l.view_tabs.empty() &&
                    tracks.view_tabs.empty() &&
                    !cover.view_overview.empty() && cover.view_gallery.empty() && cover.view_list.empty() &&
                    !wall_l.view_list.empty() && wall_l.view_gallery.empty() && wall_l.view_overview.empty() &&
                    !list_l.view_gallery.empty() && list_l.view_overview.empty() && list_l.view_list.empty() &&
                    cover.view_overview.right() <= cover.main_panel.right() &&
                    !tracks.stage_back.empty();
            }
            if (!cover.meter_panel.empty()) {
                const float meter_limit = cover.lyrics_panel.empty() ? cover.playlist_panel.bottom() : cover.lyrics_panel.bottom();
                instruments_clear &= cover.spectrum_plot.bottom() < cover.meter_face.y &&
                    cover.meter_face.bottom() <= cover.meter_panel.bottom() && cover.meter_panel.bottom() < meter_limit;
                if (!cover.lyrics_panel.empty()) {
                    instruments_clear &= cover.lyrics_rows.bottom() > cover.spectrum_plot.y &&
                        cover.lyrics_rows.bottom() < cover.meter_face.y &&
                        cover.lyrics_rows.x == cover.spectrum_plot.x && cover.lyrics_rows.w == cover.spectrum_plot.w;
                } else {
                    instruments_clear &= cover.playlist_rows.bottom() < cover.meter_panel.y &&
                        cover.meter_panel.right() <= cover.playlist_panel.right();
                }
            }
        }
        check(navigation_clear, "Amber segmented view switcher [Album Wall | CoverFlow] keeps clean targets across widths");
        check(instruments_clear, "Amber lyrics and generous spectrum blend harmoniously within the right listening column");
        State detail_1440_state;
        detail_1440_state.depth = Depth::tracks;
        const auto detail_1440 = compute_amber_layout(1440.f, 900.f, detail_1440_state);
        check(!detail_1440.album_delete.empty() && detail_1440.tracks_expand.right() < detail_1440.album_delete.x &&
            detail_1440.album_delete.right() <= detail_1440.stage_meta.right() &&
            detail_1440.stage_art.h >= 180.f && detail_1440.stage_art.h <= 216.f && detail_1440.track_step >= 48.f &&
            detail_1440.stage_art.bottom() < detail_1440.track_header.y,
            "album detail exposes a non-overlapping delete album action within the proportioned studio header");
        State focus_dock_state;
        const auto default_dock_1440 = compute_amber_layout(1440.f, 900.f, focus_dock_state);
        focus_dock_state.amber_focus_lyrics = true;
        const auto focus_dock_1440 = compute_amber_layout(1440.f, 900.f, focus_dock_state);
        check(std::abs(focus_dock_1440.dock.cx() - focus_dock_1440.width * 0.5f) <= 1.f &&
              default_dock_1440.dock.y == focus_dock_1440.dock.y &&
              default_dock_1440.dock.w == focus_dock_1440.dock.w &&
              default_dock_1440.dock.h == focus_dock_1440.dock.h &&
              default_dock_1440.dock_lyrics.y == focus_dock_1440.dock_lyrics.y,
              "entering immersive lyrics centers the bottom console horizontally while keeping identical vertical position and size");
        State small;
        small.depth = Depth::tracks;
        const auto minimal = compute_amber_layout(320.f, 300.f, small);
        check(minimal.stage_art.empty() && minimal.track_rows.h >= 40.f && minimal.track_rows.bottom() < minimal.dock.y,
            "short album view prioritizes a usable track row above transport");
        const auto short_detail = compute_amber_layout(640.f, 400.f, small);
        check(short_detail.stage_art.w == 56.f &&
              short_detail.gallery_play.y >= short_detail.stage_art.y &&
              short_detail.gallery_play.bottom() <= short_detail.stage_art.bottom() + 1.f,
            "short detail view uses a 56px cover and aligns the actions with the album title");
        const std::array<Color, 4> gray_mesh = {rgba(0x40, 0x40, 0x40), rgba(0x60, 0x60, 0x60), rgba(0x30, 0x30, 0x30), rgba(0x20, 0x20, 0x20)};
        const Color gray_dark = derive_dynamic_accent(gray_mesh, false);
        const Color gray_light = derive_dynamic_accent(gray_mesh, true);
        check(gray_dark.r > gray_dark.g && gray_dark.g > gray_dark.b &&
              gray_light.r > gray_light.g && gray_light.g > gray_light.b,
            "grayscale covers fall back to static amber accent instead of blue");
    }
    const auto amber_gallery_1920 = compute_amber_layout(1920.f, 1080.f, gallery_state_default);
    {
        bool inside = true;
        for (float w : {320.f, 360.f, 600.f, 640.f, 1000.f, 1440.f}) {
            for (float h : {300.f, 400.f, 480.f, 700.f, 900.f}) {
                for (bool tracks : {false, true}) {
                    State state;
                    state.depth = tracks ? Depth::tracks : Depth::albums;
                    const auto l = compute_amber_layout(w, h, state);
                    for (const Rect r : {l.gallery_art, l.gallery_caption, l.gallery_play, l.track_toggle,
                            l.tracks_expand, l.album_prev, l.album_next, l.track_rows}) {
                        if (r.empty()) continue;
                        const bool fits = r.x >= l.main_panel.x && r.right() <= l.main_panel.right() + .01f &&
                            r.y >= l.main_header.bottom() && r.bottom() <= l.main_panel.bottom() + .01f;
                        if (!fits) std::cerr << "Album bounds " << w << "x" << h << " tracks " << tracks << " rect " <<
                            r.x << "," << r.y << "," << r.w << "," << r.h << " bottom " << l.main_panel.bottom() << "\n";
                        inside &= fits;
                    }
                }
            }
        }
        check(inside, "album artwork navigation and track rows stay above playback at short and narrow sizes");
    }
    check(amber_gallery_size(amber_gallery_1440) >= 380.f && amber_gallery_1440.track_header.empty() &&
          amber_gallery_1440.spectrum_plot.h >= 78.f && amber_gallery_1440.spectrum_plot.w >= 210.f &&
          amber_gallery_1440.lyrics_panel.bottom() == amber_gallery_1440.height &&
          amber_gallery_1440.main_panel.bottom() == amber_gallery_1440.height &&
          amber_gallery_1440.dock.x > amber_gallery_1440.playlist_panel.right() &&
          amber_gallery_1440.dock.right() < amber_gallery_1440.lyrics_panel.x,
          "wide cover view keeps full-height columns and a floating glass pill dock centered inside the center stage");
    check(amber_gallery_size(amber_gallery_1920) < amber_gallery_1920.cover_stage.w * .5f &&
          amber_gallery_1920.lyrics_panel.w <= 264.f && amber_gallery_1440.overview_columns >= 4 &&
          amber_gallery_1440.overview_step >= 200.f,
          "large windows keep side sleeves, slim lyrics column and balanced 4-column wall covers within their own regions");
    {
        const auto hidden_lyrics = compute_amber_layout(1440.f, 900.f, false);
        check(hidden_lyrics.lyrics_panel.empty() && !hidden_lyrics.lyrics_show_btn.empty() &&
              hidden_lyrics.lyrics_show_btn.x == amber_gallery_1440.lyrics_show_btn.x &&
              hidden_lyrics.lyrics_show_btn.y == amber_gallery_1440.lyrics_show_btn.y &&
              !hidden_lyrics.dock_lyrics.empty() &&
              hidden_lyrics.main_panel.w > amber_gallery_1440.main_panel.w + 200.f &&
              hidden_lyrics.spectrum_panel.empty() && hidden_lyrics.meter_panel.empty(),
              "hiding lyrics keeps the right toggle at a fixed corner coordinate and keeps sidebar meter-free");
    }
    State amber_playlist_state;
    amber_playlist_state.playlists.resize(8);
    const auto amber_playlist_layout = compute_amber_layout(1440.f, 900.f, amber_playlist_state);
    check(amber_playlist_layout.playlist_panel.h > 500.f &&
          amber_playlist_layout.spectrum_panel.h >= 170.f && amber_playlist_layout.spectrum_panel.h <= 280.f,
          "Amber playlist column stays airy while flagship mastering spectrum has generous vertical presence");
    State amber_detail_state;
    amber_detail_state.depth = Depth::tracks;
    const AmberLayout amber_detail_layout = compute_amber_layout(1440.f, 900.f, amber_detail_state);
    check((!amber_detail_layout.stage_art.empty() || !amber_detail_layout.gallery_art.empty()) && !amber_detail_layout.track_rows.empty(),
          "Amber track depth always lays out album artwork and playable rows");
    const auto compact_detail = compute_amber_layout(640.f, 480.f, amber_detail_state);
    check(compact_detail.stage_art.h == 56.f && compact_detail.track_rows.h >= 4.f * compact_detail.track_step &&
          compact_detail.track_rows.bottom() < compact_detail.dock.y,
          "640x480 Amber detail fits four complete track rows under its compact album header");
    check(compact_detail.gallery_play.x >= compact_detail.stage_meta.x + 112.f &&
          compact_detail.track_toggle.empty() &&
          compact_detail.gallery_play.right() < compact_detail.tracks_expand.x &&
          compact_detail.tracks_expand.right() < compact_detail.album_delete.x &&
          compact_detail.album_delete.bottom() <= compact_detail.stage_art.bottom() &&
          compact_detail.album_delete.right() <= compact_detail.track_header.right(),
          "compact album metadata and header actions have separate space");
    bool scrollbar_separate = true;
    for (float width : {300.f, 320.f, 640.f, 1050.f, 1440.f}) {
        for (float height : {300.f, 480.f, 700.f, 900.f}) {
            const auto layout = compute_amber_layout(width, height, amber_detail_state);
            scrollbar_separate &= layout.track_scrollbar.w >= 16.f &&
                layout.track_scrollbar.x >= layout.track_rows.right() + 2.f &&
                layout.track_scrollbar.right() <= std::min(width, layout.main_panel.right()) - 2.f &&
                layout.track_scrollbar.y == layout.track_rows.y &&
                layout.track_scrollbar.bottom() <= layout.track_rows.bottom() &&
                !layout.locate_btn.empty() && layout.locate_btn.bottom() <= layout.main_panel.bottom() &&
                layout.track_rows.w >= 180.f;
        }
    }
    check(scrollbar_separate, "detail scrollbar has its own right gutter at compact and wide sizes");
    {
        State playing;
        playing.amber_dashboard = true;
        playing.albums.resize(3);
        playing.albums[2].key = L"playing";
        auto& album = playing.albums[2];
        album.tracks.resize(52);
        for (size_t i = 0; i < album.tracks.size(); ++i) album.tracks[i].disc = static_cast<unsigned>(i / 10 + 1);
        for (const Rect viewport : {Rect{0.f, 0.f, 320.f, 600.f}, Rect{0.f, 0.f, 1440.f, 900.f}}) {
            for (size_t index : {0u, 44u, 51u}) {
                open_album_detail(playing, 2, viewport, index);
                const auto layout = compute_amber_layout(viewport.w, viewport.h, playing);
                const float top = amber_detail_track_y(album, index, layout.track_step) - playing.detail_scroll;
                check(playing.detail_album_key == L"playing" && playing.cf_visual_index() == 2 &&
                    playing.focused_track_index == static_cast<int>(index) && top >= 0.f &&
                    top + layout.track_step <= layout.track_rows.h + .01f,
                    "locating first middle and last tracks reveals the whole row at both dashboard sizes");
            }
            const auto layout = compute_amber_layout(viewport.w, viewport.h, playing);
            check(layout.locate_btn.w >= 32.f && layout.locate_btn.right() <= viewport.w &&
                  layout.locate_btn.y > layout.track_header.bottom() &&
                  layout.locate_btn.bottom() <= layout.main_panel.bottom() &&
                  (layout.locate_btn.bottom() < layout.dock.y || layout.locate_btn.x >= layout.dock.right() + 8.f),
                  "unified bottom-right locate button sits cleanly inside main_panel clear of the dock at both dashboard sizes");
            playing.focus_track(0);
            playing.select_track_row(2, true, false);
            playing.detail_scroll = 0.f;
            const auto revision = playing.track_selection_revision;
            locate_playing_album(playing, 2, viewport, 31, PlaybackLocate::reveal_track);
            const float top = amber_detail_track_y(album, 31, layout.track_step) - playing.detail_scroll;
            check(playing.track_selection_revision == revision && playing.track_row_selected(0) &&
                  playing.track_row_selected(2) && playing.focused_track_index == 2 && playing.track_selection_anchor == 2 &&
                  playing.focus_command == Command::locate_playing_track && top >= 0.f &&
                  top + layout.track_step <= layout.track_rows.h + .01f,
                  "locating a distant disc preserves selection and reveals the full row");
            playing.detail_scroll += 4.f;
            const float visible_scroll = playing.detail_scroll;
            locate_playing_album(playing, 2, viewport, 31, PlaybackLocate::reveal_track);
            check(playing.detail_scroll == visible_scroll, "locating an already visible track keeps the scroll position");
        }
    }
    {
        State browsing;
        browsing.amber_dashboard = true;
        browsing.catalog_playlist_id = browsing.active_playlist_id = "list";
        browsing.albums.resize(2);
        auto& first = browsing.albums[0];
        first.key = L"first";
        first.tracks.resize(48);
        browsing.albums[1].key = L"second";
        browsing.albums[1].tracks.push_back(Track{.id = "second-track"});
        for (size_t i = 0; i < first.tracks.size(); ++i) {
            first.tracks[i].disc = static_cast<unsigned>(i / 12 + 1);
            first.tracks[i].id = "track-" + std::to_string(i);
            first.tracks[i].source_index = i;
        }
        first.tracks[24].id = first.tracks[23].id;
        const Rect wide{0.f, 0.f, 1440.f, 900.f}, narrow{0.f, 0.f, 320.f, 600.f};
        open_album_detail(browsing, 0, wide);
        const float wide_step = compute_amber_layout(wide.w, wide.h, browsing).track_step;
        const float wide_scroll = amber_detail_track_y(first, 24, wide_step) + wide_step * .25f;
        browsing.detail_scroll = wide_scroll;
        reflow_detail_scroll(browsing, narrow);
        const float narrow_step = compute_amber_layout(narrow.w, narrow.h, browsing).track_step;
        const float narrow_scroll = amber_detail_track_y(first, 24, narrow_step) + narrow_step * .25f;
        check(wide_step != narrow_step && std::abs(browsing.detail_scroll - narrow_scroll) < .05f,
              "width change keeps the same repeated track and relative offset");
        open_album_detail(browsing, 1, narrow, SIZE_MAX, true);
        open_album_detail(browsing, 0, wide, SIZE_MAX, true);
        check(std::abs(browsing.detail_scroll - wide_scroll) < .05f,
              "reopening a previously browsed album restores its saved track position");
        const auto saved = capture_browse(browsing);
        State reopened;
        reopened.amber_dashboard = true;
        reopened.catalog_playlist_id = reopened.active_playlist_id = browsing.catalog_playlist_id;
        reopened.albums = browsing.albums;
        restore_browse(reopened, saved, narrow);
        check(saved.detail_anchor.row == 24 && reopened.depth == Depth::tracks &&
              std::abs(reopened.detail_scroll - narrow_scroll) < .05f,
              "restored browsing uses the saved track occurrence across window sizes");
        browsing.detail_scroll = amber_detail_track_y(first, 24, wide_step) - 14.f;
        reflow_detail_scroll(browsing, narrow);
        check(std::abs(browsing.detail_scroll - (amber_detail_track_y(first, 24, narrow_step) - 14.f)) < .05f,
              "resizing within a multi-disc header preserves its visible position");
    }
    State amber_lyrics_state;
    amber_lyrics_state.amber_focus_lyrics = true;
    const AmberLayout amber_lyrics_layout = compute_amber_layout(1440.f, 900.f, amber_lyrics_state);
    check(!amber_lyrics_layout.lyrics_stage.empty() && !amber_lyrics_layout.lyrics_close.empty(),
          "Amber lyrics stage remains closable at startup without lyric data");

    // 7b. Dock center axis alignment & scrubber clearance across critical breakpoints
    for (float test_w : {640.f, 760.f, 930.f, 1440.f}) {
        auto lb = compute_layout(test_w, 700.f, layout_state);
        check(std::abs(lb.btn_play.cx() - lb.dock.cx()) < 0.5f, "dock play button dead-center on dock.cx");
        check(lb.scrubber.w >= 60.f, "scrubber width never shrinks below 60 DIP");
        check(lb.scrubber.x >= lb.time_cur.right() + 4.f, "scrubber does not overlap time_cur");
        check(lb.time_dur.x >= lb.scrubber.right() + 4.f, "scrubber does not overlap time_dur");
    }

    // 8. Mesh color extraction from pixels
    Pixels px;
    px.width = 16;
    px.height = 16;
    px.bgra.resize(16 * 16 * 4, 0);
    for (size_t i = 0; i < px.bgra.size(); i += 4) {
        px.bgra[i] = 40;
        px.bgra[i + 1] = 120;
        px.bgra[i + 2] = 220;
        px.bgra[i + 3] = 255;
    }
    auto mesh = extract_mesh_colors(px);
    check(mesh[0].r > 0.7f && mesh[0].b < 0.3f, "extract_mesh_colors extracts dominant color");

    // 9. PanelConfig roundtrip & legacy theme normalization
    State cfg_state;
    cfg_state.sidebar_collapsed = true;
    cfg_state.album_mode = AlbumMode::grid;
    cfg_state.artifact_mode = ArtifactMode::sleeve;
    cfg_state.theme = ThemeId::silver_fog;
    cfg_state.amber_options = {AmberTheme::light, AmberStartView::stage_lyrics,
                               true, false, false, false, true, -6};
    cfg_state.amber_options_mask = 0xffu;
    auto cfg = cfg_state.to_config();
    State restored;
    restored.apply_config(cfg);
    check(restored.sidebar_collapsed && restored.album_mode == AlbumMode::grid &&
          restored.artifact_mode == ArtifactMode::sleeve && restored.theme == ThemeId::silver_fog,
          "PanelConfig roundtrip with silver_fog theme");
    check(restored.amber_options == cfg_state.amber_options && restored.amber_options_mask == 0xffu,
          "PanelConfig roundtrip preserves all Amber options including lyrics start view");
    State start_view;
    Album view_album_a, view_album_b;
    view_album_a.key = L"view-a";
    view_album_b.key = L"view-b";
    start_view.albums = {view_album_a, view_album_b};
    start_view.depth = Depth::tracks;
    start_view.detail_album_index = 1;
    start_view.cf.pos = start_view.cf.target = 0.0;
    start_view.amber_options.view = AmberStartView::overview;
    apply_amber_start_view(start_view);
    check(start_view.depth == Depth::albums && start_view.album_mode == AlbumMode::grid &&
          start_view.cf_visual_index() == 1,
          "overview start view exits track detail and preserves its selected album");
    start_view.amber_options.view = AmberStartView::gallery;
    apply_amber_start_view(start_view);
    check(start_view.depth == Depth::albums && start_view.album_mode == AlbumMode::coverflow &&
          start_view.cf_visual_index() == 1,
          "gallery start view opens CoverFlow at the selected album");
    start_view.cf.pos = start_view.cf.target = 0.0;
    start_view.amber_options.view = AmberStartView::album;
    apply_amber_start_view(start_view);
    check(start_view.depth == Depth::tracks && start_view.detail_album_index == 0 &&
          start_view.detail_album_key == L"view-a",
          "album start view opens the currently focused album detail");
    check(normalize_theme_id(0) == ThemeId::graphite_silver &&
          normalize_theme_id(4) == ThemeId::graphite_silver &&
          normalize_theme_id(5) == ThemeId::silver_fog &&
          normalize_theme_id(6) == ThemeId::graphite_silver &&
          normalize_theme_id(7) == ThemeId::silver_fog &&
          normalize_theme_id(99) == ThemeId::graphite_silver,
          "normalize_theme_id migrates legacy theme indices to dual themes");

    // 10. Dual theme palettes (Graphite Silver Dark & Silver Fog Light)
    for (ThemeId tid : {ThemeId::graphite_silver, ThemeId::silver_fog}) {
        State ts;
        ts.theme = tid;
        ts.fluid.current = mesh;
        auto pal = resolve_theme_palette(ts);
        float bg_luma = 0.2126f * pal.bg_canvas.r + 0.7152f * pal.bg_canvas.g + 0.0722f * pal.bg_canvas.b;
        float ink_luma = 0.2126f * pal.ink_primary.r + 0.7152f * pal.ink_primary.g + 0.0722f * pal.ink_primary.b;
        check(std::abs(ink_luma - bg_luma) > 0.65f, "theme ink has strong luminance contrast against canvas");
        if (tid == ThemeId::silver_fog) {
            check(pal.light && bg_luma > 0.72f && ink_luma < 0.20f, "silver_fog uses soft silver canvas and dark ink");
        } else {
            check(!pal.light && bg_luma < 0.15f && ink_luma > 0.85f, "graphite_silver uses dark graphite canvas and crisp ink");
        }
    }

    // 10b. Order-independent edition identity & multi-disc track Y layout helper
    {
        Track a, b;
        a.id = "track-a";
        a.path = L"Music\\AlbumZ\\02.flac";
        a.album = L"Live 1999";
        a.album_artist = L"Tester";
        a.disc = 2;
        a.number = 1;
        b.id = "track-b";
        b.path = L"Music\\AlbumZ\\01.flac";
        b.album = L"Live 1999";
        b.album_artist = L"Tester";
        b.disc = 1;
        b.number = 1;
        auto g1 = group_albums({a, b});
        auto g2 = group_albums({b, a});
        check(g1.size() == 1 && g2.size() == 1 && g1[0].key == g2[0].key,
              "group_albums derives order-independent folder hash key");
        check(compute_detail_track_y(g1[0], 0) == 30.f && compute_detail_track_y(g1[0], 1) == 110.f,
              "compute_detail_track_y accounts for multi-disc headers");
    }

    // 11. Reduced motion halts auto-cruise and fluid drift
    State rm_state = state;
    rm_state.reduced_motion = true;
    rm_state.cf.pos = 0.0;
    rm_state.cf.target = 0.0;
    rm_state.cf.pause_remaining = 0.0;
    double clk_before = rm_state.fluid.clock;
    for (int step = 0; step < 300; ++step) {
        step_coverflow(rm_state, 1.0 / 60.0);
        step_fluid_mesh(rm_state, 1.0 / 60.0);
    }
    check(rm_state.cf.target == 0.0, "reduced_motion disables coverflow auto-cruise");
    check(std::abs(rm_state.fluid.clock - clk_before) < 1e-6, "reduced_motion freezes fluid drift clock");

    // 11b. CoverFlow auto-returns to currently playing album after idle pause expires
    {
        State auto_ret{};
        auto_ret.albums = albums;
        auto_ret.depth = Depth::albums;
        auto_ret.album_mode = AlbumMode::coverflow;
        size_t target_idx = albums.size() > 1 ? (albums.size() - 1) : 0;
        auto_ret.playback.album_key = albums[target_idx].key;
        auto_ret.cf.pos = 0.0;
        auto_ret.cf.target = 0.0;
        pause_coverflow_auto(auto_ret, 1.0);
        for (int step = 0; step < 30; ++step) step_coverflow(auto_ret, 1.0 / 60.0);
        check(auto_ret.cf_visual_index() == 0, "coverflow stays paused during idle grace window");
        for (int step = 0; step < 240; ++step) step_coverflow(auto_ret, 1.0 / 60.0);
        check(auto_ret.cf_visual_index() == static_cast<int>(target_idx), "coverflow glides back to playing album after idle timeout");
    }

    // 12. Scrollbar thumb math, search filter, favorites aggregation & partitioned sidebar layout
    {
        Rect trk{200.f, 180.f, 8.f, 400.f};
        Rect th0 = compute_scrollbar_thumb(trk, 0.f, 600.f, 400.f);
        Rect th1 = compute_scrollbar_thumb(trk, 600.f, 600.f, 400.f);
        check(std::abs(th0.y - trk.y) < 0.5f && th0.h >= 28.f, "scrollbar thumb at top");
        check(std::abs(th1.bottom() - trk.bottom()) < 0.5f, "scrollbar thumb reaches bottom");
        const Rect short_track{200.f, 180.f, 8.f, 18.f};
        const Rect short_top = compute_scrollbar_thumb(short_track, 0.f, 600.f, 18.f);
        const Rect short_bottom = compute_scrollbar_thumb(short_track, 600.f, 600.f, 18.f);
        check(short_top.h > 0.f && short_top.h < short_track.h && short_top.y == short_track.y &&
              short_bottom.bottom() == short_track.bottom(), "short scrollbars keep a draggable thumb at both ends");

        State fs;
        fs.albums = albums;
        fs.albums[0].tracks[0].favorite = true;
        auto favs = collect_favorite_tracks(fs);
        check(favs.size() == 1 && favs[0].album_index == 0 && favs[0].track_index == 0, "collect_favorite_tracks finds favorited track");

        Layout sl = compute_layout(1440.f, 900.f, fs);
        check(sl.sidebar_divider.y >= sl.sidebar_nav_fav.bottom(), "sidebar divider separates favorites from playlists");
        check(sl.pl_header.y >= sl.sidebar_divider.y, "playlist section sits below favorites partition");
        check(!sl.pl_scrollbar.empty() && sl.pl_scrollbar.right() <= sl.sidebar.right(), "playlist scrollbar fits inside sidebar");
        check(sl.sidebar.contains(sl.theme_btn.cx(), sl.theme_btn.cy()) && sl.sidebar.contains(sl.sidebar_nav_add.cx(), sl.sidebar_nav_add.cy()),
              "theme toggle and add music sit cleanly inside sidebar footer");
        State collapsed_s = fs;
        collapsed_s.sidebar_collapsed = true;
        collapsed_s.sidebar_progress = 0.f;
        Layout sl_col = compute_layout(1440.f, 900.f, collapsed_s);
        check(sl_col.theme_btn.y < 60.f && sl_col.theme_btn.right() <= sl_col.morph_btn.x,
              "theme toggle promotes to topbar when sidebar is collapsed");
        Layout sl_narrow = compute_layout(640.f, 480.f, fs);
        check(sl_narrow.theme_btn.y < 60.f && sl_narrow.theme_btn.right() <= sl_narrow.morph_btn.x,
              "theme toggle promotes to topbar in narrow viewport");
        check(!sl.morph_btn.empty() && !sl.grid_sort_btns[0].empty() && !sl.grid_sort_btns[3].empty() &&
              sl.grid_sort_btns[0].right() <= sl.grid_sort_btns[1].x, "single morph button and Cover Wall sort pills populated");
        check(!sl.cf_prev_btn.empty() && !sl.cf_next_btn.empty() && !sl.cf_quick_play_btn.empty() && !sl.cf_dots_bar.empty(),
              "coverflow stage navigation, quick play and dots bar rects populated");
        check(!sl.vol_mute_btn.empty() && sl.vol_pop.contains(sl.vol_mute_btn.cx(), sl.vol_mute_btn.cy()),
              "volume mute toggle sits inside vol_pop");
        check(sl.lyrics_close.x < 100.f && sl.lyrics_close.y < 80.f,
              "lyrics exit button anchored at top-left");
    }

    // Late folder information and disc numbers must retain the existing grouping rules.
    {
        Track a;
        a.album = L"Compilation";
        a.artist = L"Artist";
        a.disc = 1;
        a.number = 1;
        Track b = a;
        b.number = 2;
        b.path = L"music/edition-a/CD1/two.flac";
        Track c = b;
        c.disc = 2;
        c.number = 1;
        c.path = L"music/edition-a/CD2/one.flac";
        Track d = b;
        d.number = 3;
        d.path = L"music/edition-b/three.flac";
        auto grouped = group_albums({a, b, c, d});
        check(grouped.size() == 2 && grouped[0].tracks.size() == 3 && grouped[1].tracks.size() == 1,
              "grouping preserves late folder discovery and multiple discs");
        b.number = 1;
        check(group_albums({a, b}).size() == 2, "grouping preserves duplicate track number separation");

        // Multi-disc albums with "(Disc 1)"/"(Disc 2)" tags or sibling "CD1"/"CD2" folders merge into one album
        Track md1, md2, md3;
        md1.id = "box/d1/01.flac#0"; md1.album = L"Symphony Anthology (Disc 1)"; md1.artist = L"Philharmonic"; md1.year = L"2021";
        md1.disc = 1; md1.number = 1; md1.path = L"music/Symphony Anthology - Disc 1/01.flac";
        md2.id = "box/d2/01.flac#0"; md2.album = L"Symphony Anthology (Disc 2)"; md2.artist = L"Philharmonic"; md2.year = L"2021";
        md2.disc = 1; md2.number = 1; md2.path = L"music/Symphony Anthology - Disc 2/01.flac";
        md3.id = "box/d2/02.flac#0"; md3.album = L"Symphony Anthology [CD 2]"; md3.artist = L"Philharmonic"; md3.year = L"2021";
        md3.disc = 2; md3.number = 2; md3.path = L"music/Symphony Anthology - CD2/02.flac";
        auto merged = group_albums({md2, md3, md1});
        check(merged.size() == 1 && merged[0].title == L"Symphony Anthology" && merged[0].tracks.size() == 3 &&
              merged[0].tracks[0].disc == 1 && merged[0].tracks[1].disc == 2 && merged[0].tracks[2].disc == 2,
              "group_albums merges Disc 1 and Disc 2 tags and sibling CD folders into one ordered album");

        // Multi-CUE same-folder discs without DISCNUMBER tags and no-space CJK CD1/CD2 folders merge into one album
        Track cue1, cue2, cjk1, cjk2;
        cue1.id = "music/rene/cd1.cue#1"; cue1.album = L"很爱很爱你"; cue1.artist = L"刘若英"; cue1.year = L"1998";
        cue1.disc = 1; cue1.number = 1; cue1.subsong = 1; cue1.path = L"music/很爱很爱你/很爱很爱你.cue";
        cue2.id = "music/rene/cd2.cue#1"; cue2.album = L"很爱很爱你"; cue2.artist = L"刘若英"; cue2.year = L"1998";
        cue2.disc = 1; cue2.number = 1; cue2.subsong = 1; cue2.path = L"music/很爱很爱你/很爱很爱你_bonus.cue";
        auto merged_cue = group_albums({cue1, cue2});
        check(merged_cue.size() == 1 && merged_cue[0].tracks.size() == 2 &&
              merged_cue[0].tracks[0].disc == 1 && merged_cue[0].tracks[1].disc == 2,
              "group_albums merges multiple CUE discs in the same folder without DISCNUMBER tags");

        cjk1.id = "music/cjk1/01.wav#0"; cjk1.album = L"很爱很爱你CD1"; cjk1.artist = L"刘若英"; cjk1.year = L"1998";
        cjk1.disc = 1; cjk1.number = 1; cjk1.path = L"music/很爱很爱你CD1 [WAV]/01.wav";
        cjk2.id = "music/cjk2/01.wav#0"; cjk2.album = L"很爱很爱你CD2"; cjk2.artist = L"刘若英"; cjk2.year = L"1998";
        cjk2.disc = 1; cjk2.number = 1; cjk2.path = L"music/很爱很爱你CD2 [WAV]/01.wav";
        auto merged_cjk = group_albums({cjk1, cjk2});
        check(merged_cjk.size() == 1 && merged_cjk[0].title == L"很爱很爱你" && merged_cjk[0].tracks.size() == 2 &&
              merged_cjk[0].tracks[0].disc == 1 && merged_cjk[0].tracks[1].disc == 2,
              "group_albums merges no-space CJK CD1/CD2 titles and bracketed format folders");
    }

    // Compare the virtualized range to the full geometric visibility calculation.
    {
        State wall;
        wall.album_mode = AlbumMode::grid;
        wall.albums.resize(10000);
        bool complete = true, bounded = true;
        for (float width : {640.f, 1000.f, 1440.f}) {
            auto layout = compute_layout(width, 900.f, wall);
            float extent = layout.grid_card_w * 0.80f + 48.f;
            float stride = extent + layout.grid_gap_y;
            float max_scroll = compute_grid_max_scroll(wall, layout);
            for (float scroll : {0.f, stride - 0.5f, stride + 0.5f, max_scroll * 0.5f, max_scroll}) {
                wall.grid_scroll = scroll;
                auto [begin, end] = visible_grid_range(wall, layout);
                auto [pre_begin, pre_end] = visible_grid_range(wall, layout, 1);
                bounded &= begin <= end && end <= wall.albums.size() && end - begin < 100;
                complete &= pre_begin <= begin && pre_end >= end;
                for (size_t i = 0; i < wall.albums.size(); ++i) {
                    float y = layout.grid_content.y + (i / layout.grid_cols) * stride - scroll;
                    if (y + extent >= layout.grid_content.y - 20.f && y <= layout.main_stage.bottom() + 20.f) {
                        complete &= i >= begin && i < end;
                    }
                }
            }
        }
        check(complete, "virtualized album wall includes every visible card and prefetch covers the viewport");
        check(bounded, "album wall range stays bounded with 10000 albums");
    }

    check(format_time(248.0) == L"4:08", "format_time 248 -> 4:08");

    {
        State cached;
        cached.albums = albums;
        cached.albums.front().tracks.front().favorite = true;
        const auto expected = collect_favorite_tracks(cached).size();
        cached.albums.front().tracks.front().favorite = false;
        cached.invalidate_favorites();
        check(collect_favorite_tracks(cached).size() + 1 == expected, "favorite cache updates after removing a favorite");
        cached.favorites.insert(cached.albums.front().tracks.front().id);
        cached.invalidate_favorites();
        check(!collect_favorite_tracks(cached).empty(), "favorite cache includes state favorites");
        State copy = cached;
        copy.albums.clear();
        check(collect_favorite_tracks(copy).empty() && !collect_favorite_tracks(cached).empty(), "favorite cache does not leak between copied states");
    }
    {
        State wall;
        wall.albums.resize(10000);
        wall.album_mode = AlbumMode::grid;
        bool continuous = true, complete = true, detail_fits = true;
        for (float width : {796.f, 800.f, 1000.f, 1027.f, 1440.f}) {
            Rect previous{};
            float previous_button = 0.f;
            float previous_opacity = 1.f;
            float previous_detail_opacity = 1.f;
            bool previous_compact = true;
            for (int frame = 0; frame <= 100; ++frame) {
                wall.sidebar_progress = frame / 100.f;
                wall.sidebar_collapsed = frame < 50;
                auto layout = compute_layout(width, 900, wall);
                auto cell = grid_card_rect(wall, layout, 6);
                if (frame) {
                    continuous &= std::abs(layout.sidebar_btn.x - previous_button) < 3.f;
                    if (layout.grid_opacity > 0.5f && previous_opacity > 0.5f) {
                        continuous &= std::abs(cell.x - previous.x) < 15.f && std::abs(cell.y - previous.y) < 15.f;
                    }
                    if (layout.detail_opacity > 0.5f && previous_detail_opacity > 0.5f) {
                        detail_fits &= layout.detail_compact == previous_compact;
                    }
                }
                detail_fits &= layout.detail_right_col.right() <= width - 27.f;
                if (frame == 0 || frame == 100) detail_fits &= layout.detail_opacity >= 0.999f;
                previous_detail_opacity = layout.detail_opacity;
                previous_compact = layout.detail_compact;
                previous_opacity = layout.grid_opacity;
                previous = cell;
                previous_button = layout.sidebar_btn.x;
                for (float scroll : {0.f, 500.f, 10000.f}) {
                    wall.grid_scroll = scroll;
                    auto [first, last] = visible_grid_range(wall, layout);
                    for (size_t i = 0; i < wall.albums.size(); ++i) {
                        Rect r = grid_card_rect(wall, layout, i);
                        if (r.bottom() >= layout.grid_content.y - 20.f && r.y <= layout.main_stage.bottom() + 20.f) {
                            complete &= i >= first && i < last;
                        }
                    }
                }
                wall.grid_scroll = 0.f;
            }
        }
        check(continuous, "sidebar button moves continuously and grid column changes happen while faded");
        check(complete, "animated grid range includes every visible card at all sidebar positions");
        check(detail_fits, "detail reflow stays within the window and switches layout while faded");
    }

    {
        State large;
        large.albums.resize(1);
        auto& album = large.albums.front();
        album.tracks.resize(20000);
        for (size_t i = 0; i < album.tracks.size(); ++i) album.tracks[i].disc = static_cast<unsigned>(i / 100 + 1);
        auto layout = compute_layout(1000, 700, large);
        check(compute_detail_track_y(album, 18000) == 905430.f, "deep track location includes every preceding disc header");
        bool complete = true, bounded = true;
        for (float scroll : {0.f, 28.f, 5020.f, 905400.f, 1005500.f}) {
            auto [first, last] = visible_detail_range(album, layout, scroll);
            bounded &= last >= first && last - first < 20;
            for (size_t i = 0; i < album.tracks.size(); ++i) {
                // Independent expected positions for groups of 100 tracks.
                float y = i * 50.f + (i / 100 + 1) * 30.f - scroll;
                float top = y - (i % 100 == 0 ? 30.f : 0.f);
                if (y + 48.f >= -4.f && top <= layout.detail_tracks.h + 4.f) complete &= i >= first && i < last;
            }
        }
        check(complete && bounded, "deep detail traversal includes visible tracks and disc headers with bounded work");
        large.depth = Depth::tracks;
        for (float width : {480.f, 1440.f}) {
            const auto dashboard = compute_amber_layout(width, 900.f, large);
            const float step = dashboard.track_step;
            const float deep_disc_y = 18000.f * step + 181.f * 30.f;
            const float total = 20000.f * step + 200.f * 30.f;
            check(amber_detail_track_y(album, 18000, step) == deep_disc_y &&
                  amber_detail_total_height(album, step) == total,
                  "dashboard height and deep row position agree at both track sizes");
            bool covers_viewport = dashboard.track_rows.h > 0.f;
            for (float scroll : {0.f, 28.f, deep_disc_y - dashboard.track_rows.h - 12.f,
                                 deep_disc_y - 15.f, total - dashboard.track_rows.h}) {
                const auto [first, last] = visible_detail_range(album, dashboard, scroll);
                covers_viewport &= first < last && last - first < 24;
                for (size_t row = 0; row < album.tracks.size(); ++row) {
                    const float y = row * step + (row / 100 + 1) * 30.f - scroll;
                    const float top = y - (row % 100 == 0 ? 30.f : 0.f);
                    if (y + step - 2.f >= -4.f && top <= dashboard.track_rows.h + 4.f)
                        covers_viewport &= row >= first && row < last;
                }
            }
            check(covers_viewport, "dashboard seeks directly to visible tracks and includes partial disc headers");
        }
        amber_detail_track_layout(album, 52.f);
        Album copy = album;
        copy.tracks[0].disc = 3;
        check(amber_detail_track_y(copy, 1, 52.f) == 112.f && compute_detail_track_y(copy, 1) == 110.f,
              "copied album refreshes geometry against its own tracks");
        album.tracks[0].disc = 3;
        album.invalidate_track_layout();
        check(amber_detail_track_y(album, 1, 52.f) == 112.f && compute_detail_track_y(album, 1) == 110.f,
              "in-place disc edit invalidates cached geometry");
        album.tracks.clear();
        check(compute_detail_track_y(album, 0) == 0.f && visible_detail_range(album, layout, 0.f).second == 0,
              "empty album clears cached row geometry");
        bool fixed_rows = true;
        for (float stride : {40.f, 52.f, 54.f}) {
            for (float scroll : {0.f, 53.f, 805143.f}) {
                auto [first, last] = visible_row_range(20000, scroll, 450.f, stride, stride - 2.f);
                fixed_rows &= last >= first && last - first < 16;
                for (size_t i = 0; i < 20000; ++i) {
                    float y = i * stride - scroll;
                    if (y + stride - 2.f >= -4.f && y <= 454.f) fixed_rows &= i >= first && i < last;
                }
            }
        }
        check(fixed_rows, "playlist favorites and queue ranges stay bounded at deep offsets");
        bool separated = true;
        for (float w : {320.f, 640.f, 760.f, 1000.f, 1120.f, 1440.f}) {
            for (float progress : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
                large.sidebar_progress = progress;
                auto l = compute_layout(w, 900.f, large);
                separated &= l.detail_artist.right() <= l.detail_play_btn.x || l.detail_artist.bottom() <= l.detail_play_btn.y;
                separated &= l.detail_play_btn.x >= l.detail_head.x && l.detail_lyrics_btn.right() <= l.detail_head.right();
                separated &= l.detail_tracks.y > l.detail_play_btn.bottom();
            }
        }
        check(separated, "detail artist actions and tracklist do not overlap across widths and sidebar positions");
    }

    {
        bool clear = true, topbar_clear = true, coverflow_clear = true;
        State s;
        s.depth = Depth::tracks;
        auto overlaps = [](Rect a, Rect b) {
            return !a.empty() && !b.empty() && std::min(a.right(), b.right()) > std::max(a.x, b.x) + 0.1f &&
                   std::min(a.bottom(), b.bottom()) > std::max(a.y, b.y) + 0.1f;
        };
        for (float width : {320.f, 360.f, 480.f, 640.f, 760.f, 800.f, 840.f, 930.f, 1440.f}) {
            for (float height : {480.f, 700.f}) {
                for (float progress : {0.f, 0.5f, 1.f}) {
                    s.sidebar_progress = progress;
                    s.sidebar_collapsed = progress < 0.5f;
                    auto l = compute_layout(width, height, s);
                    std::vector<Rect> controls{l.dock_cover, l.dock_meta, l.btn_prev, l.btn_play, l.btn_next,
                                              l.btn_shuffle, l.btn_repeat, l.btn_fav, l.btn_lyrics, l.btn_queue, l.btn_vol, l.scrubber};
                    for (size_t i = 0; i < controls.size(); ++i) {
                        auto r = controls[i];
                        if (r.empty()) continue;
                        clear &= r.x >= l.dock.x && r.right() <= l.dock.right() + 0.1f && r.y >= l.dock.y && r.bottom() <= l.dock.bottom();
                        for (size_t j = i + 1; j < controls.size(); ++j) {
                            if (overlaps(r, controls[j])) {
                                std::cerr << "Dock overlap " << width << 'x' << height << " sidebar " << progress << " controls " << i << ' ' << j << '\n';
                                clear = false;
                            }
                        }
                    }
                    clear &= l.dock.right() <= width && l.scrubber.w >= 60.f;
                    coverflow_clear &= l.cf_dots_bar.bottom() + 8.f <= l.dock.y;
                    controls = {l.fb_btn, l.sidebar_btn, l.back_btn, l.step_label, l.step_prev_btn, l.step_next_btn};
                    if (l.theme_btn.y < 60.f) controls.push_back(l.theme_btn);
                    if (l.density_btn.y < 60.f) controls.push_back(l.density_btn);
                    for (size_t i = 0; i < controls.size(); ++i) {
                        for (size_t j = i + 1; j < controls.size(); ++j) topbar_clear &= !overlaps(controls[i], controls[j]);
                    }
                }
            }
        }
        check(clear, "dock hit areas stay separated and inside the glass surface down to 320 DIP");
        check(topbar_clear, "detail topbar controls remain separated in compact windows");
        check(coverflow_clear, "coverflow metadata and navigation stay above the dock in short windows");
    }

    {
        Track a;
        a.id = "music/edition/one.flac#0";
        a.path = L"music/edition/one.flac";
        a.album = L"Repeated";
        a.artist = L"Artist";
        a.number = 1;
        a.duration = 120;
        Track duplicate = a;
        duplicate.source_index = 8;
        auto grouped = group_albums({a, duplicate});
        check(grouped.size() == 1 && grouped[0].tracks.size() == 2 && grouped[0].tracks[1].source_index == 8 &&
              grouped[0].total_duration == 240, "duplicate media shares album while retaining playlist occurrence and duration");
        State playback;
        playback.playback.track_id = a.id;
        playback.playback.playing = true;
        if (grouped.size() == 1 && grouped[0].tracks.size() == 2) {
            auto& album = grouped[0];
            check(!playback.track_is_current(album, 0) && !playback.track_is_current(album, 1),
                  "playing media without a source position does not highlight ambiguous duplicates");
            album.tracks[1].id = "different-media";
            album.invalidate_track_layout();
            check(playback.track_is_current(album, 0) && !playback.track_is_current(album, 1),
                  "playing media without a source position highlights a unique matching row");
            playback.playback.playing = false;
            check(!playback.track_is_current(album, 0), "stopping playback clears the highlight even with retained metadata");
        }
        Track edition = a;
        edition.id = "music/edition/alternate.flac#0";
        edition.path = L"music/edition/alternate.flac";
        auto collision = group_albums({a, edition});
        auto reversed = group_albums({edition, a});
        check(collision.size() == 2 && collision[0].key != collision[1].key && collision[0].key == reversed[1].key,
              "different media at the same track number receives distinct reorder-stable artwork keys");
        Track late = a;
        late.number = 2;
        late.id += "two";
        late.year = L"2026";
        a.path.clear();
        auto early = group_albums({a, late});
        auto late_first = group_albums({late, a});
        check(early[0].key == late_first[0].key, "late folder and release year do not change final identity with order");
        State browse;
        browse.catalog_playlist_id = browse.active_playlist_id = "playlist-guid";
        browse.albums = collision;
        browse.cf.pos = browse.cf.target = 1;
        browse.detail_album_index = 1;
        browse.depth = Depth::tracks;
        browse.detail_scroll = 700;
        auto position = capture_browse(browse);
        browse.albums = reversed;
        browse.playlist_scroll = 260.f;
        restore_browse(browse, position, {}, false);
        check(browse.cf.pos == 0 && browse.detail_album_index == 0 && browse.detail_scroll == 700 &&
              browse.depth == Depth::tracks && browse.playlist_scroll == 260.f,
              "browse restoration follows media after album reorder while keeping sidebar scroll on playlist switches");
        restore_browse(browse, position, {}, true);
        check(browse.playlist_scroll == 0.f, "startup browse restoration still restores saved sidebar scroll");
        browse.albums.clear();
        restore_browse(browse, position);
        check(browse.depth == Depth::albums && browse.detail_scroll == 0, "missing saved album returns to album browsing safely");
        State fluid;
        auto initial = fluid.fluid.current[0];
        update_fluid_target(fluid);
        check(fluid.fluid.current[0].r == initial.r, "artwork color update preserves current background");
        auto target = fluid.fluid.target[0];
        step_fluid_mesh(fluid, 0.016);
        check(std::abs(fluid.fluid.current[0].r - target.r) < std::abs(initial.r - target.r), "background approaches new artwork color continuously");
        fluid.reduced_motion = true;
        step_fluid_mesh(fluid, 0.016);
        check(fluid.fluid.current[0].r == target.r, "reduced motion applies background immediately");
        double sweep = 0;
        std::vector<LyricLine> lines{{0, L"A", L""}, {1, L"B", L""}, {1, L"C", L""}, {100, L"D", L""}};
        check(active_lyric_index(lines, 1, sweep, 120) == 2 && active_lyric_index(lines, -1, sweep, 120) == 0 &&
              active_lyric_index(lines, 120, sweep, 120) == 3, "lyric lookup handles ties and track boundaries");
    }

    {
        State s;
        s.depth = Depth::tracks;
        s.albums.resize(1);
        s.albums[0].tracks.resize(200);
        for (size_t i = 0; i < 200; ++i) s.albums[0].tracks[i].disc = static_cast<unsigned>(i / 20 + 1);
        const float comfortable_y = compute_detail_track_y(s.albums[0], 80);
        s.density = LayoutDensity::compact;
        auto compact = compute_layout(1440, 900, s);
        const float compact_y = compute_detail_track_y(s.albums[0], 80, s.density);
        check(compact_y < comfortable_y && compute_detail_track_y(s.albums[0], 80) == comfortable_y,
              "disc offsets rebuild correctly when density changes in either direction");
        auto range = visible_detail_range(s.albums[0], compact, compact_y);
        auto row = compute_detail_track_rect(s.albums[0], 80, compact, compact_y);
        check(range.first <= 80 && range.second > 80 && std::abs(row.y - compact.detail_tracks.y) < .01f && row.h < 48.f,
              "compact virtualization and hit rectangles agree on the visible track");
        float limit = compute_detail_max_scroll(s, compact);
        auto last = compute_detail_track_rect(s.albums[0], 199, compact, limit);
        check(last.bottom() <= compact.detail_tracks.bottom() && last.y >= compact.detail_tracks.y,
              "compact multi-disc scroll reaches the last complete row");
        bool title_clear = true, controls_clear = true, density_accessible = true;
        auto overlaps = [](Rect a, Rect b) {
            return !a.empty() && !b.empty() && a.x < b.right() && a.right() > b.x && a.y < b.bottom() && a.bottom() > b.y;
        };
        for (auto density : {LayoutDensity::comfortable, LayoutDensity::compact}) {
            s.density = density;
            for (float width : {320.f, 360.f, 640.f, 760.f, 1000.f, 1440.f}) {
                for (float height : {480.f, 700.f, 900.f}) {
                    for (float progress : {0.f, .5f, 1.f}) {
                        s.sidebar_collapsed = progress < .6f;
                        s.sidebar_progress = progress;
                        s.drawer_open = width < 760.f;
                        auto l = compute_layout(width, height, s);
                        title_clear &= l.detail_title.bottom() <= l.detail_artist.y &&
                            l.detail_title.right() <= width && l.detail_tracks.bottom() <= l.dock.y &&
                            !overlaps(l.detail_title, l.detail_play_btn) && !overlaps(l.detail_artist, l.detail_play_btn);
                        std::vector<Rect> controls{l.fb_btn, l.sidebar_btn, l.back_btn, l.step_label, l.step_prev_btn, l.step_next_btn};
                        if (l.theme_btn.y < 60.f) controls.push_back(l.theme_btn);
                        if (l.density_btn.y < 60.f) controls.push_back(l.density_btn);
                        for (size_t i = 0; i < controls.size(); ++i)
                            for (size_t j = i + 1; j < controls.size(); ++j) controls_clear &= !overlaps(controls[i], controls[j]);
                        density_accessible &= !l.density_btn.empty() && !overlaps(l.density_btn, l.sidebar_nav_add) &&
                            !overlaps(l.density_btn, l.theme_btn) && l.density_btn.right() <= width;
                    }
                }
            }
        }
        check(title_clear, "two-line titles, artists, actions and dock remain separated across densities and widths");
        check(controls_clear, "density control does not overlap compact or moving topbar controls");
        check(density_accessible, "density control remains accessible in footer, collapsed toolbar and narrow drawer");
    }

    {
        State s;
        s.amber_dashboard = true;
        bool fav_slot_clean = true;
        for (float w : {640.f, 1000.f, 1440.f}) {
            auto l = compute_amber_layout(w, 900.f, s);
            fav_slot_clean &= !l.playlist_favorites.empty() &&
                l.playlist_favorites.y >= l.playlist_global_bar.bottom() &&
                l.playlist_favorites.bottom() <= l.playlist_header.y;
        }
        s.favorites_view = true;
        auto fl = compute_amber_layout(1440.f, 900.f, s);
        fav_slot_clean &= !fl.stage_art.empty() && !fl.track_header.empty() &&
            !fl.track_rows.empty() && fl.track_rows.bottom() <= fl.main_panel.bottom();
        check(fav_slot_clean, "Amber sidebar pins Favorites cleanly above playlists and computes Favorites view layout");

        AudioVisualState av{};
        std::array<double, 512> bins{};
        bins[12] = 0.25;
        bins[120] = 0.12;
        update_spectrum(av, bins, 1, 44100, 0.04);
        const bool has_energy = std::any_of(av.spectrum.begin(), av.spectrum.end(), [](float v) { return v > 0.05f; });
        const bool all_finite = std::all_of(av.spectrum.begin(), av.spectrum.end(), [](float v) { return std::isfinite(v) && v >= 0.f && v <= 1.f; });
        check(has_energy && all_finite, "precomputed spectrum bands respond accurately and stay bounded");

        // Search spotlight filtering & ranking
        State ss;
        ss.amber_dashboard = true;
        Album a1; a1.key = L"a1"; a1.title = L"Midnight Shibuya"; a1.artist = L"Kenji"; a1.year = L"2025";
        Track t1; t1.id = "t1"; t1.title = L"Neon Crossing"; t1.artist = L"Kenji"; t1.disc = 1; t1.number = 1;
        a1.tracks.push_back(t1);
        Album a2; a2.key = L"a2"; a2.title = L"Kyoto Rain"; a2.artist = L"Takeshi"; a2.year = L"2024";
        Track t2; t2.id = "t2"; t2.title = L"Moss Courtyard"; t2.artist = L"Takeshi"; t2.disc = 1; t2.number = 1;
        Track t3; t3.id = "t3"; t3.title = L"Bonus Disc Track"; t3.artist = L"Takeshi"; t3.disc = 2; t3.number = 1;
        a2.tracks.push_back(t2);
        a2.tracks.push_back(t3);
        ss.albums = {a1, a2};
        update_search_results(ss);
        check(ss.search_results.size() == 2 && ss.search_selected == 0,
              "empty search query surfaces top albums cleanly");
        ss.search_query = L"neon";
        update_search_results(ss);
        check(ss.search_results.size() == 1 && !ss.search_results[0].is_album && ss.search_results[0].title == L"Neon Crossing",
              "search query matches tracks case-insensitively");
        ss.album_mode = AlbumMode::coverflow;
        auto sl = compute_amber_layout(1440.f, 900.f, ss);
        check(!sl.search_btn.empty() && sl.search_btn.right() <= sl.playlist_panel.right() &&
              sl.wall_sort_btn.empty() && !sl.wall_import_btn.empty() &&
              sl.wall_import_btn.right() < sl.view_tabs.x && !sl.view_tabs.empty(),
              "Flow keeps search in sidebar and exposes only add-music and view switcher in main header");
        ss.album_mode = AlbumMode::grid;
        auto wl = compute_amber_layout(1440.f, 900.f, ss);
        check(!wl.search_btn.empty() && wl.search_btn.right() <= wl.playlist_panel.right() &&
              !wl.wall_import_btn.empty() && !wl.wall_sort_btn.empty() &&
              wl.wall_import_btn.right() < wl.wall_sort_btn.x && wl.wall_sort_btn.right() < wl.view_tabs.x,
              "Album Wall shows only content actions (import, sort, view switcher) in main header without overlap");
        ss.depth = Depth::tracks;
        auto dl = compute_amber_layout(1440.f, 900.f, ss);
        check(!dl.search_btn.empty() && dl.search_btn.right() <= dl.playlist_panel.right() &&
              dl.wall_sort_btn.empty() && dl.wall_import_btn.empty() && dl.view_overview.empty() &&
              !dl.dock_settings.empty() && dl.dock_settings.right() <= dl.playlist_panel.right() &&
              dl.dock_settings.y >= dl.playlist_rows.bottom() && dl.fullscreen_btn.empty() &&
              dl.dock.w <= 740.f,
              "Album Detail keeps main header completely clear while global search and settings live in sidebar");
        State focus_s = ss;
        focus_s.amber_focus_lyrics = true;
        auto fl_fs = compute_amber_layout(1440.f, 900.f, focus_s);
        check(!fl_fs.fullscreen_btn.empty() && fl_fs.lyrics_header.empty(),
              "Focus Lyrics keeps top-right clean with only fullscreen control (lyrics search hidden)");
        State no_lyrics = ss;
        no_lyrics.lyrics_visible = false;
        const auto nl_layout = compute_amber_layout(1440.f, 900.f, no_lyrics);
        check(nl_layout.lyrics_panel.empty() && nl_layout.meter_panel.empty() &&
              nl_layout.spectrum_panel.empty() && nl_layout.meter_face.empty(),
              "hiding the lyrics panel does not place spectrum or VU meters inside the playlist sidebar");

        // Multi-disc layout height & offsets
        check(!album_is_multi_disc(a1) && album_is_multi_disc(a2),
              "multi-disc detection distinguishes single-disc and multi-disc albums");
        check(amber_detail_track_y(a2, 0, 52.f, 30.f) == 30.f &&
              amber_detail_track_y(a2, 1, 52.f, 30.f) == 112.f &&
              amber_detail_total_height(a2, 52.f, 30.f) == 164.f,
              "multi-disc track offsets and total height reserve exact 30px disc section headers");

        // Context-aware locate_playing_album
        ss.depth = Depth::albums;
        ss.album_mode = AlbumMode::coverflow;
        ss.cf.pos = ss.cf.target = 0.0;
        locate_playing_album(ss, 1, {0.f, 0.f, 1440.f, 900.f}, 0);
        check(ss.depth == Depth::albums && ss.album_mode == AlbumMode::coverflow && ss.cf.target == 1.0,
              "locate_playing_album keeps CoverFlow active and targets the playing album");
        ss.album_mode = AlbumMode::grid;
        ss.grid_scroll = 0.f;
        locate_playing_album(ss, 1, {0.f, 0.f, 1440.f, 900.f}, 0);
        check(ss.depth == Depth::albums && ss.album_mode == AlbumMode::grid && ss.detail_album_index == 1,
              "locate_playing_album keeps Album Wall active when locating from Album Wall");
        ss.depth = Depth::tracks;
        locate_playing_album(ss, 1, {0.f, 0.f, 1440.f, 900.f}, 1);
        check(ss.depth == Depth::tracks && ss.detail_album_index == 1 && ss.focused_track_index == 1,
              "locate_playing_album keeps Album Detail active and focuses the playing track");

        // Multi-token search combines artist + year / track title tokens
        ss.search_query = L"Takeshi 2024";
        update_search_results(ss);
        check(!ss.search_results.empty() && ss.search_results.front().is_album &&
              ss.search_results.front().album_key == L"a2",
              "multi-token search matches combined artist and year metadata");
        ss.search_query = L"Takeshi Moss";
        update_search_results(ss);
        check(std::any_of(ss.search_results.begin(), ss.search_results.end(), [](const SearchResult& r) {
            return !r.is_album && r.title == L"Moss Courtyard";
        }), "multi-token search matches combined artist and track title");
    }

    {
        State state;
        Album album;
        album.key = L"concert";
        album.title = L"華語現場";
        album.artist = L"乐队";
        Track song;
        song.id = "duet";
        song.title = L"Café 雨聲 🎵";
        song.artist = L"張學友";
        song.artist_credit = L"張學友 / 張國榮";
        album.tracks.push_back(song);
        state.albums.push_back(album);
        state.search_query = L" 张国荣\u3000CAFE\u0301  ";
        update_search_results(state);
        check(state.search_results.size() == 1 && state.search_results[0].title == song.title &&
              state.search_results[0].subtitle.find(song.artist_credit) != std::wstring::npos,
              "search matches a second artist in simplified script and a decomposed accented title across fields");
        state.search_query = L"CAFE 雨声 🎵";
        update_search_results(state);
        check(state.search_results.size() == 1 && state.search_results[0].track_id == song.id,
              "an unaccented and simplified query keeps the original mixed-script track title");
        state.search_query = L"樂隊";
        update_search_results(state);
        check(state.search_results.size() == 1 && state.search_results[0].is_album && state.search_results[0].title == album.title,
              "a traditional query matches a simplified album artist");
        state.albums[0].tracks[0].title = L"が";
        state.search_query = L"か";
        update_search_results(state);
        check(state.search_results.empty(), "Latin accent matching preserves the distinction between Japanese kana with and without voicing");

        auto& tracks = state.albums[0].tracks;
        tracks.assign(32, song);
        for (size_t i = 0; i < tracks.size(); ++i) {
            tracks[i].title = L"Café Live";
            tracks[i].source_index = i;
        }
        tracks.back().title = L"Café";
        state.search_open = true;
        state.search_query = L"cafe";
        update_search_results(state);
        check(state.search_results.size() == 24 && state.search_results.front().track_index == 31 &&
              state.search_results.back().track_index == 22, "the top 24 keep late exact matches and stable playlist order for ties");
        state.search_selected = 2;
        std::swap(tracks[0], tracks[1]);
        state.albums_changed();
        check(state.search_selected == 1 && state.search_results[1].source_index == 1,
              "a live catalog refresh keeps the selected occurrence when the same file appears twice");
        state.active_playlist_id = "other";
        update_search_results(state);
        check(state.search_results.empty() && state.search_selected < 0,
              "search waits for the active playlist snapshot when switching lists");

        // Regression checks for optimization & correctness fixes
        {
            State zero_state;
            zero_state.amber_dashboard = true;
            zero_state.depth = Depth::tracks;
            const auto zero_layout = compute_amber_layout(0.f, 480.f, zero_state);
            check(zero_layout.track_scrollbar.x >= zero_layout.track_rows.right() && zero_layout.track_rows.w > 0.f,
                  "minimized zero-width layout keeps track scrollbar and rows non-negative");
        }
        {
            State sel;
            sel.albums.resize(1);
            sel.albums[0].key = L"k0";
            sel.albums[0].tracks.resize(3);
            sel.detail_album_index = 0;
            sel.focused_track_index = 99;
            sel.select_track_row(1, true, false);
            check(sel.selected_track_rows.size() == 1 && sel.selected_track_rows.contains(1) && !sel.selected_track_rows.contains(99),
                  "select_track_row ignores stale out-of-bounds focused_track_index");
        }
        {
            std::vector<Track> singles;
            singles.reserve(400);
            for (int i = 0; i < 400; ++i) {
                Track t;
                t.id = "single-" + std::to_string(i);
                t.title = L"Single " + std::to_wstring(i);
                t.album = L"Unknown Album";
                t.artist = L"Unknown Artist";
                t.path = L"music/dir" + std::to_wstring(i) + L"x/track.flac";
                t.number = 1;
                singles.push_back(std::move(t));
            }
            const auto grouped = group_albums(std::move(singles));
            check(grouped.size() == 400, "group_albums splits 400 disparate folders with shared base_key cleanly");
        }
        {
            State bounded;
            bounded.amber_dashboard = true;
            bounded.active_playlist_id = bounded.catalog_playlist_id = "pl-cap";
            bounded.depth = Depth::tracks;
            bounded.detail_scroll_layout = {52.f, 400.f, LayoutDensity::comfortable, true};
            bounded.albums.resize(300);
            for (size_t i = 0; i < 300; ++i) {
                bounded.albums[i].key = L"alb-" + std::to_wstring(i);
                bounded.albums[i].tracks.resize(5);
                bounded.albums[i].tracks[0].id = "t-" + std::to_string(i);
                bounded.detail_album_index = i;
                bounded.detail_scroll = 20.f;
                remember_detail_scroll(bounded);
            }
            check(bounded.album_scroll_positions.size() <= 256,
                  "remember_detail_scroll bounds stored album scroll history");
        }
        {
            State s5;
            s5.active_playlist_id = s5.catalog_playlist_id = "cjk";
            s5.albums.resize(2);
            s5.albums[0].key = L"a0";
            s5.albums[0].title = L"經典精選";
            s5.albums[0].artist = L"張國榮";
            s5.albums[0].tracks.push_back({.id = "t0", .title = L"Café 風繼續吹", .artist = L"張國榮"});
            s5.albums[1].key = L"a1";
            s5.albums[1].title = L"Modern";
            s5.albums[1].artist = L"Beyoncé";
            s5.albums[1].tracks.push_back({.id = "t1", .title = L"Halo", .artist = L"Beyoncé"});
            s5.search_query = L"张国荣 cafe";
            update_search_results(s5);
            check(s5.search_results.size() == 1 && s5.search_results[0].track_id == "t0",
                  "cached search index matches traditional CJK and accented Latin queries");
            s5.search_query = L"beyonce";
            update_search_results(s5);
            check(s5.search_results.size() == 2,
                  "cached search index matches unaccented query against accented artist");
            s5.search_query = L"zgr";
            update_search_results(s5);
            check(s5.search_results.size() == 2 && s5.search_results[0].is_album && s5.search_results[0].album_key == L"a0",
                  "pinyin initials zgr matches traditional CJK artist");
            s5.search_query = L"fjxc";
            update_search_results(s5);
            check(s5.search_results.size() == 1 && s5.search_results[0].track_id == "t0",
                  "pinyin initials fjxc matches traditional CJK track title");
            s5.playlists.push_back({"cjk", L"当前歌单", 2, 2, {}, false});
            s5.playlists.push_back({"pl2", L"深夜爵士", 1, 5, {}, false});
            s5.search_query = L"syjs";
            update_search_results(s5);
            check(s5.search_results.size() == 1 && s5.search_results[0].is_playlist && s5.search_results[0].playlist_index == 1,
                  "search matches other playlists by pinyin initials");
        }
        {
            Track t44{.codec = L"FLAC", .bits = 16, .rate = 44100};
            Track t88{.codec = L"FLAC", .bits = 24, .rate = 88200};
            Track t176{.codec = L"FLAC", .bits = 24, .rate = 176400};
            Track d256{.codec = L"DSD", .rate = 11289600};
            Track d512{.codec = L"DSD", .rate = 22579200};
            check(format_spec(t44) == L"FLAC 16/44.1" && format_spec(t88) == L"FLAC 24/88.2" &&
                  format_spec(t176) == L"FLAC 24/176.4",
                  "format_spec preserves 44.1/88.2/176.4 kHz decimals");
            check(format_spec(d256) == L"DSD 256" && format_spec(d512) == L"DSD 512",
                  "format_spec distinguishes DSD 256 and DSD 512");
            check(format_time(3661.0) == L"1:01:01" && format_time(7205.0) == L"2:00:05",
                  "format_time uses H:MM:SS for durations >= 1 hour");
        }
        {
            const float db_mid = volume_to_db(0.5f);
            check(db_mid < -15.f && db_mid > -30.f && std::abs(db_to_volume(db_mid) - 0.5f) < 0.001f &&
                  volume_to_db(0.f) <= -99.9f && volume_to_db(1.f) == 0.f,
                  "perceptual volume curve maps -100..0 dB smoothly and round-trips");
        }
        {
            bool synced = false;
            auto lines = parse_lrc(L"[00:10.00]<00:10.00>一二<00:12.00>三四<00:14.00>五六\n[00:18.00]下句\n", &synced);
            check(synced && lines.size() == 2 && lines[0].words.size() == 3 && lines[0].orig == L"一二三四五六",
                  "parse_lrc retains word-level timestamps for enhanced LRC");
            double sw = 0.0;
            active_lyric_index(lines, 12.0, sw, 60.0);
            check(std::abs(sw - (2.0 / 6.0)) < 0.05,
                  "active_lyric_index computes word-accurate sweep progress");
        }
        {
            State ta;
            ta.active_playlist_id = ta.catalog_playlist_id = "ta";
            ta.albums.resize(3);
            ta.albums[0].key = L"a0"; ta.albums[0].title = L"Alpha"; ta.albums[0].artist = L"Artist A";
            ta.albums[1].key = L"a1"; ta.albums[1].title = L"經典金曲"; ta.albums[1].artist = L"張國榮";
            ta.albums[1].tracks.push_back({.id = "t0", .title = L"Intro"});
            ta.albums[1].tracks.push_back({.id = "t1", .title = L"風繼續吹"});
            ta.albums[2].key = L"a2"; ta.albums[2].title = L"Midnight"; ta.albums[2].artist = L"Beyoncé";
            check(typeahead_find_album(ta, L"bey") == 2 && typeahead_find_album(ta, L"zgr") == 1,
                  "typeahead_find_album jumps by prefix and pinyin initials");
            check(typeahead_find_track(ta.albums[1], L"fjx") == 1,
                  "typeahead_find_track jumps inside album tracks by pinyin initials");
        }
        {
            bool synced = false;
            auto tri = parse_lrc(L"[00:05.00]夜に駆ける\n[00:05.00]Yoru ni Kakeru\n[00:05.00]奔向夜晚\n", &synced);
            check(synced && tri.size() == 1 && tri[0].orig == L"夜に駆ける" &&
                  tri[0].romaji == L"Yoru ni Kakeru" && tri[0].trans == L"奔向夜晚",
                  "parse_lrc supports three-line orig + romaji + translation lyrics");
        }
        {
            State sys_theme;
            check(sys_theme.amber_options.theme == AmberTheme::system, "default appearance follows Windows system color mode");
            sys_theme.amber_dashboard = true;
            sys_theme.amber_options.theme = AmberTheme::system;
            sys_theme.amber_options_mask = 1u;
            sys_theme.system_light_theme = true;
            check(resolve_theme_palette(sys_theme).light, "AmberTheme::system resolves light when OS uses light theme");
            sys_theme.system_light_theme = false;
            check(!resolve_theme_palette(sys_theme).light, "AmberTheme::system resolves dark when OS uses dark theme");
            const auto cfg = sys_theme.to_config();
            State restored;
            restored.apply_config(cfg);
            check(restored.amber_options.theme == AmberTheme::system, "PanelConfig preserves AmberTheme::system");
        }
        {
            State rec;
            rec.active_playlist_id = rec.catalog_playlist_id = "rec-pl";
            rec.albums.resize(2);
            rec.albums[0].key = L"ra0"; rec.albums[0].title = L"Album Zero"; rec.albums[0].artist = L"Artist A";
            rec.albums[0].tracks.push_back({.id = "rt0", .title = L"Track Zero", .artist = L"Artist A", .source_index = 0});
            rec.albums[1].key = L"ra1"; rec.albums[1].title = L"Album One"; rec.albums[1].artist = L"Artist B";
            rec.albums[1].tracks.push_back({.id = "rt1", .title = L"Track One", .artist = L"Artist B", .source_index = 1});
            rec.recent_tracks.push_back({"rt1", L"Track One", L"Artist B", L"ra1", L"Album One"});
            rec.search_query.clear();
            update_search_results(rec);
            check(!rec.search_results.empty() && rec.search_results.front().is_recent &&
                  rec.search_results.front().track_id == "rt1",
                  "empty search surfaces recent played tracks first with recent tag");
        }
        {
            State loc;
            loc.amber_dashboard = true;
            loc.albums.resize(20);
            for (size_t i = 0; i < loc.albums.size(); ++i) {
                loc.albums[i].key = L"la-" + std::to_wstring(i);
                loc.albums[i].title = L"Album " + std::to_wstring(i);
                loc.albums[i].tracks.resize(15);
                for (size_t t = 0; t < 15; ++t) loc.albums[i].tracks[t].id = "lt-" + std::to_string(i) + "-" + std::to_string(t);
            }
            loc.playback.playing = true;
            loc.playback.album_key = loc.albums[14].key;
            loc.playback.track_id = loc.albums[14].tracks[10].id;
            // Verify locate_btn appears in bottom-right cleanly across coverflow, album wall, track detail, and favorites
            for (int m = 0; m < 4; ++m) {
                loc.favorites_view = (m == 3);
                loc.depth = (m == 2) ? Depth::tracks : Depth::albums;
                loc.album_mode = (m == 1) ? AlbumMode::grid : AlbumMode::coverflow;
                const auto al = compute_amber_layout(1440.f, 900.f, loc);
                check(!al.locate_btn.empty() && al.locate_btn.w >= 36.f && al.locate_btn.h >= 36.f &&
                      al.locate_btn.right() <= al.main_panel.right() &&
                      al.locate_btn.bottom() <= al.main_panel.bottom() &&
                      al.locate_btn.y > al.main_header.bottom(),
                      "unified bottom-right locate_btn appears cleanly across coverflow wall detail and favorites");
            }
            // Verify album wall scrollbar lives in its own right gutter outside cover cards
            loc.favorites_view = false;
            loc.depth = Depth::albums;
            loc.album_mode = AlbumMode::grid;
            const auto wall_sb_l = compute_amber_layout(1440.f, 900.f, loc);
            check(!wall_sb_l.overview_scrollbar.empty() &&
                  wall_sb_l.overview_scrollbar.x >= wall_sb_l.overview.right() + 4.f &&
                  wall_sb_l.overview_scrollbar.bottom() <= wall_sb_l.locate_btn.y - 6.f,
                  "album wall scrollbar sits in its own right gutter without overlapping album covers or locate button");
            // Verify collapsed rail keeps expand toggle near top-left (never teleporting to bottom corner),
            // keeps foobar icon fixed at top-left, and runs full-height sidebar with contracted bottom dock
            loc.sidebar_collapsed = false;
            const auto exp_l = compute_amber_layout(1440.f, 900.f, loc);
            loc.sidebar_collapsed = true;
            const auto rail_l = compute_amber_layout(1440.f, 900.f, loc);
            loc.sidebar_animating = true;
            loc.sidebar_progress = 0.5f;
            const auto mid_l = compute_amber_layout(1440.f, 900.f, loc);
            loc.sidebar_animating = false;
            loc.sidebar_progress = 1.f;
            check(rail_l.rail && !rail_l.sidebar_toggle.empty() && !rail_l.search_btn.empty() && !rail_l.playlist_add_btn.empty() &&
                  rail_l.sidebar_toggle.bottom() < rail_l.search_btn.y &&
                  rail_l.search_btn.bottom() < rail_l.playlist_add_btn.y &&
                  rail_l.playlist_add_btn.bottom() < rail_l.playlist_favorites.y &&
                  rail_l.playlist_favorites.bottom() < rail_l.playlist_rows.y &&
                  mid_l.playlist_panel.w > rail_l.playlist_panel.w &&
                  mid_l.playlist_panel.w < exp_l.playlist_panel.w &&
                  !exp_l.dock_settings.empty() && exp_l.dock_settings.right() <= exp_l.playlist_panel.right() &&
                  exp_l.dock_settings.y >= exp_l.playlist_rows.bottom() &&
                  !rail_l.dock_settings.empty() && rail_l.dock_settings.right() <= rail_l.playlist_panel.right() &&
                  rail_l.dock_settings.y >= rail_l.playlist_rows.bottom() &&
                  std::abs(exp_l.dock_settings.cy() - exp_l.locate_btn.cy()) <= 1.f &&
                  exp_l.dock.w <= 740.f && rail_l.dock.w <= 740.f &&
                  exp_l.playlist_panel.bottom() == 900.f &&
                  exp_l.dock.x > exp_l.playlist_panel.right() &&
                  exp_l.dock.right() < exp_l.lyrics_panel.x &&
                  exp_l.lyrics_panel.bottom() == 900.f &&
                  rail_l.playlist_panel.bottom() == 900.f &&
                  rail_l.dock.x > rail_l.playlist_panel.right(),
                  "full-height sidebar owns search/create at top and dock-aligned settings at bottom while dock stays compact");
            loc.sidebar_collapsed = false;
            loc.favorites_view = false;
            loc.depth = Depth::albums;
            loc.album_mode = AlbumMode::grid;
            loc.grid_scroll = 0.f;
            loc.cf.pos = loc.cf.target = 0.0;
            loc.detail_album_index = 0;
            loc.detail_scroll = 0.f;
            locate_playing_album(loc, 14, {0.f, 0.f, 1440.f, 900.f}, 10, PlaybackLocate::sync_all);
            check(loc.cf.target == 14.0 && loc.grid_scroll > 0.f &&
                  loc.detail_album_index == 14 && loc.detail_scroll > 0.f,
                  "PlaybackLocate::sync_all synchronizes coverflow wall and track detail simultaneously");
        }
        {
            // 0.2.0 layout, search/typeahead, multi-disc grouping, and selection invariant checks
            State s;
            s.amber_dashboard = true;
            s.depth = Depth::tracks;
            s.lyrics_visible = true;
            s.amber_options.lyrics = true;
            s.playback.duration = 4200.0;
            const auto wide = compute_amber_layout(1440.f, 900.f, s);
            const auto mid = compute_amber_layout(640.f, 480.f, s);
            const auto narrow = compute_amber_layout(320.f, 600.f, s);
            check(wide.lyrics_rows.y >= wide.lyrics_header.bottom(),
                  "right lyrics rows start cleanly below lyrics_header without overlapping the menu button");
            check(std::abs((wide.track_header.x - wide.main_panel.x) - (wide.main_panel.right() - wide.track_header.right())) <= 2.f &&
                  mid.track_rows.w >= 180.f && narrow.track_rows.w >= 180.f,
                  "detail tracklist sheet centers symmetrically inside the main stage across widths");
            check(!mid.dock_favorite.empty(), "640x480 dock keeps the favorite heart button visible");
            check(wide.time_current.w >= 48.f && mid.time_current.w >= 46.f,
                  "time labels widen for tracks over one hour");
            s.cover_lightbox_open = true;
            check(!s.track_list_focused(), "cover lightbox blocks track_list_focused");
            s.cover_lightbox_open = false;
            s.signal_path_open = true;
            check(!s.track_list_focused(), "signal path popover blocks track_list_focused");
            s.signal_path_open = false;
            check(normalize_search_text(L"ＡＢＣ１２３") == L"abc123",
                  "normalize_search_text folds full-width ASCII to half-width");
            check(is_pinyin_query(L"jj20"), "is_pinyin_query accepts alphanumeric pinyin queries");
            // Cross-folder multi-disc grouping order invariance
            Track d2{.id = "d2t1", .title = L"Two", .artist = L"Band", .album = L"Live", .year = L"2024", .path = L"music/live/cd2/01.flac", .disc = 2, .number = 1, .source_index = 0};
            Track d1{.id = "d1t1", .title = L"One", .artist = L"Band", .album = L"Live", .year = L"2024", .path = L"music/live/main/01.flac", .disc = 1, .number = 1, .source_index = 1};
            auto g_rev = group_albums({d2, d1});
            auto g_fwd = group_albums({d1, d2});
            check(g_rev.size() == 1 && g_fwd.size() == 1 && g_rev[0].key == g_fwd[0].key,
                  "cross-folder multi-disc grouping merges regardless of disc order with a stable album key");
            // albums_changed prunes out-of-bounds selection indices
            s.albums = g_fwd;
            s.detail_album_index = 0;
            s.select_track_row(0, false, false);
            s.select_track_row(1, true, false);
            s.albums[0].tracks.resize(1);
            s.focus_command = Command::track_select;
            s.focus_index = 4;
            s.albums_changed();
            check(s.selected_track_rows.size() == 1 && !s.selected_track_rows.contains(1) &&
                  s.focused_track_index == 0 && s.focus_index == 0,
                  "albums_changed prunes out-of-bounds track selections and clamps keyboard focus cleanly");

            // albums_changed relocates detail_album_key after earlier album removal & clamps CoverFlow when < 5
            {
                State reloc;
                reloc.albums.resize(3);
                reloc.albums[0].key = L"alb-a";
                reloc.albums[1].key = L"alb-b";
                reloc.albums[2].key = L"alb-c";
                reloc.albums[2].tracks.push_back(Track{.id = "c1", .title = L"C1"});
                reloc.detail_album_index = 2;
                reloc.detail_album_key = L"alb-c";
                reloc.cf.pos = reloc.cf.target = 11.0;
                reloc.cf.vel = 4.0;
                reloc.albums.erase(reloc.albums.begin());
                reloc.albums_changed();
                check(reloc.detail_album_index == 1 && reloc.detail_album_key == L"alb-c" &&
                      reloc.cf.pos >= 0.0 && reloc.cf.pos <= 1.0 && reloc.cf.vel == 0.0,
                      "albums_changed relocates detail_album_key and normalizes wrapped CoverFlow when shrinking below 5");

                // Monochrome B&W cover with faint purple scanner cast extracts pure neutral gray (never purple)
                Pixels bw;
                bw.width = 48;
                bw.height = 48;
                bw.bgra.resize(48u * 48u * 4u, 255);
                for (unsigned y = 0; y < 48; ++y) {
                    for (unsigned x = 0; x < 48; ++x) {
                        const size_t i = (size_t(y) * 48u + x) * 4u;
                        const uint8_t v = static_cast<uint8_t>((x + y) * 2 + 40);
                        bw.bgra[i + 0] = static_cast<uint8_t>(std::min(255, int(v) + 7)); // slight purple B cast
                        bw.bgra[i + 1] = v;
                        bw.bgra[i + 2] = static_cast<uint8_t>(std::min(255, int(v) + 5)); // slight purple R cast
                        bw.bgra[i + 3] = 255;
                    }
                }
                const auto bw_mesh = extract_mesh_colors(bw);
                const float bw_chroma = std::max({bw_mesh[0].r, bw_mesh[0].g, bw_mesh[0].b}) -
                                        std::min({bw_mesh[0].r, bw_mesh[0].g, bw_mesh[0].b});
                check(bw_chroma < 0.01f, "monochrome B&W cover with faint purple scan cast stays neutral grayscale");

                // Dominant ocean-blue cover beats a tiny 2% neon-red sticker
                Pixels blue_cover;
                blue_cover.width = 48;
                blue_cover.height = 48;
                blue_cover.bgra.resize(48u * 48u * 4u, 255);
                for (unsigned y = 0; y < 48; ++y) {
                    for (unsigned x = 0; x < 48; ++x) {
                        const size_t i = (size_t(y) * 48u + x) * 4u;
                        const bool sticker = (x < 6 && y < 6);
                        blue_cover.bgra[i + 0] = sticker ? 20 : 196;
                        blue_cover.bgra[i + 1] = sticker ? 24 : 112;
                        blue_cover.bgra[i + 2] = sticker ? 235 : 44;
                        blue_cover.bgra[i + 3] = 255;
                    }
                }
                const auto blue_mesh = extract_mesh_colors(blue_cover);
                check(blue_mesh[0].b > blue_mesh[0].r + 0.25f, "dominant album color wins over tiny neon sticker");

                // 3- and 4-album playlists keep edge albums visible (non-wrapping threshold >= 5)
                const auto slot3 = compute_coverflow_slot(2.0, 3, 0.f, 0.f);
                const auto slot4 = compute_coverflow_slot(2.0, 4, 0.f, 0.f);
                check(slot3.opacity > 0.f && slot4.opacity > 0.f,
                      "3- and 4-album CoverFlow playlists keep all albums visible without premature wrap fade");
                // Tight ~800px dock keeps scrubber from overlapping time_total, and compact legacy vol_pop stays on screen
                State tight800;
                tight800.amber_dashboard = true;
                tight800.sidebar_collapsed = false;
                tight800.playback.duration = 4200.0;
                const auto l800 = compute_amber_layout(800.f, 600.f, tight800);
                check(l800.scrubber.right() <= l800.time_total.x + 0.1f,
                      "800px dashboard dock keeps scrubber clear of total time on long tracks");
                State compact_legacy;
                compact_legacy.amber_dashboard = false;
                const auto leg280 = compute_layout(640.f, 280.f, compact_legacy);
                check(leg280.vol_pop.y >= 10.f && leg280.cf_footer.w <= leg280.stage_width,
                      "compact legacy viewport keeps volume popup and coverflow footer inside bounds");
            }

            // Single-disc numbered filenames (01.flac..09.flac, Sonata No. 5.flac, Track (2).flac) stay single-disc
            std::vector<Track> numbered_single{
                {.id = "n1", .title = L"Opening", .artist = L"Ensemble", .album = L"Recital", .year = L"2025",
                 .path = L"music/Recital/01.flac", .disc = 1, .number = 1, .source_index = 0},
                {.id = "n2", .title = L"Adagio", .artist = L"Ensemble", .album = L"Recital", .year = L"2025",
                 .path = L"music/Recital/02.flac", .disc = 1, .number = 2, .source_index = 1},
                {.id = "n3", .title = L"Sonata No. 5", .artist = L"Ensemble", .album = L"Recital", .year = L"2025",
                 .path = L"music/Recital/Sonata No. 5.flac", .disc = 1, .number = 3, .source_index = 2},
                {.id = "n4", .title = L"Encore", .artist = L"Ensemble", .album = L"Recital", .year = L"2025",
                 .path = L"music/Recital/Encore (2).flac", .disc = 1, .number = 4, .source_index = 3},
            };
            auto numbered_grouped = group_albums(numbered_single);
            check(numbered_grouped.size() == 1 && !album_is_multi_disc(numbered_grouped[0]) &&
                  numbered_grouped[0].tracks.size() == 4 &&
                  numbered_grouped[0].tracks[0].number == 1 && numbered_grouped[0].tracks[1].number == 2 &&
                  numbered_grouped[0].tracks[2].number == 3 && numbered_grouped[0].tracks[3].number == 4,
                  "single-disc numbered audio filenames are never misclassified as multi-disc");

            // parse_lrc edge cases: UTF-16 BOM, spaced timestamps, non-timestamp brackets, 4+ same-timestamp credits
            bool synced_edge = false;
            const std::wstring edge_lrc =
                L"\xFEFF[00:00.00]Lyrics by A\n"
                L"[00:00.00]Composed by B\n"
                L"[00:00.00]Arranged by C\n"
                L"[00:00.00]Vocals by D\n"
                L"[00:10.00] [00:20.00]Repeated chorus\n"
                L"[00:12.00][Chorus] Sing along\n";
            auto edge_lines = parse_lrc(edge_lrc, &synced_edge);
            check(synced_edge && edge_lines.size() == 7 &&
                  edge_lines[0].orig == L"Lyrics by A" &&
                  edge_lines[3].orig == L"Vocals by D" &&
                  edge_lines[4].orig == L"Repeated chorus" &&
                  edge_lines[5].orig == L"[Chorus] Sing along" &&
                  edge_lines[6].orig == L"Repeated chorus",
                  "parse_lrc handles UTF-16 BOM, spaced multi-tags, lyric brackets, and 4+ same-timestamp lines");

            // DSP & volume NaN resilience
            AudioVisualState nan_av{};
            const double nan_val = std::numeric_limits<double>::quiet_NaN();
            const float nan_f = std::numeric_limits<float>::quiet_NaN();
            std::array<double, 64> nan_bins{};
            nan_bins[4] = 0.2;
            update_spectrum(nan_av, nan_bins, 1, 44100, nan_val);
            update_level_meter(nan_av, nan_f, 0.5f, nan_val);
            update_spectrum(nan_av, nan_bins, 1, 44100, 0.04);
            update_level_meter(nan_av, 0.4f, 0.4f, 0.04);
            const bool av_clean = std::isfinite(nan_av.rms_left) && std::isfinite(nan_av.rms_right) &&
                std::isfinite(nan_av.peak_left) && std::isfinite(nan_av.peak_right) &&
                std::all_of(nan_av.spectrum.begin(), nan_av.spectrum.end(), [](float v) { return std::isfinite(v) && v >= 0.f && v <= 1.f; });
            double nan_sweep = 0.0;
            (void)active_lyric_index(edge_lines, nan_val, nan_sweep, nan_val);
            check(av_clean && std::isfinite(volume_to_db(nan_f)) && std::isfinite(db_to_volume(nan_f)) && std::isfinite(nan_sweep),
                  "DSP meters, volume curves, and lyric timing resist NaN poisoning cleanly");

            // Regression suite for audit fixes
            // 1. update_fluid_target honors amber_options.theme & system_light_theme consistently with resolve_theme_palette
            {
                State ts;
                ts.amber_dashboard = true;
                ts.theme = ThemeId::graphite_silver;
                ts.amber_options.theme = AmberTheme::system;
                ts.system_light_theme = true;
                update_fluid_target(ts);
                const float light_luma = (ts.fluid.target[0].r + ts.fluid.target[0].g + ts.fluid.target[0].b) / 3.f;
                ts.system_light_theme = false;
                update_fluid_target(ts);
                const float dark_luma = (ts.fluid.target[0].r + ts.fluid.target[0].g + ts.fluid.target[0].b) / 3.f;
                check(light_luma > 0.7f && dark_luma < 0.4f,
                      "update_fluid_target tracks amber_options.theme and system_light_theme");
            }
            // 2. PanelConfig v1 legacy theme ID 5 migrates to AmberTheme::light
            {
                PanelConfig cfg{};
                cfg.version = 1;
                cfg.theme = 5;
                State ms;
                ms.apply_config(cfg);
                check(ms.theme == ThemeId::silver_fog && ms.amber_options.theme == AmberTheme::light,
                      "v1 PanelConfig legacy light theme ID 5 migrates to AmberTheme::light");
            }
            // 3. Ordinary numbered album folders ("Led Zeppelin 2", "Symphony No. 9") stay single-disc
            {
                std::vector<Track> ord{
                    {.id = "lz1", .title = L"Whole Lotta Love", .artist = L"Led Zeppelin", .album = L"Led Zeppelin II", .year = L"1969",
                     .path = L"music/Led Zeppelin 2/01.flac", .disc = 1, .number = 1, .source_index = 0},
                    {.id = "lz2", .title = L"What Is and What Should Never Be", .artist = L"Led Zeppelin", .album = L"Led Zeppelin II", .year = L"1969",
                     .path = L"music/Led Zeppelin 2/02.flac", .disc = 1, .number = 2, .source_index = 1},
                };
                auto g = group_albums(ord);
                check(g.size() == 1 && !album_is_multi_disc(g[0]) && g[0].tracks[0].disc == 1 && g[0].tracks[1].disc == 1,
                      "ordinary numbered album folders like Led Zeppelin 2 are not misclassified as multi-disc");
            }
            // 4. Enhanced LRC preserves trailing closing timestamp for final word sweep
            {
                bool syn = false;
                auto lines = parse_lrc(L"[00:10.00]<00:10.00>Hello <00:10.50>world<00:11.00>\n[00:20.00]Next\n", &syn);
                double sw = 0.0;
                int idx = active_lyric_index(lines, 11.0, sw, 30.0);
                check(syn && lines.size() == 2 && idx == 0 && sw >= 0.99,
                      "Enhanced LRC trailing closing timestamp finishes final word sweep on time");
            }
            // 5. Fullwidth digits do not corrupt LRC timestamp parsing
            {
                bool syn = false;
                auto lines = parse_lrc(L"[００:１０.００]Fullwidth digits\n", &syn);
                check(!syn && lines.size() == 1, "fullwidth Unicode digits are not misparsed as ASCII LRC timestamps");
            }
            // 6. Narrow 320x600 detail layout keeps track_rows and track_scrollbar clear of locate_btn
            {
                State ns;
                ns.amber_dashboard = true;
                ns.depth = Depth::tracks;
                ns.albums.resize(1);
                ns.albums[0].key = L"n";
                ns.albums[0].tracks.resize(12);
                const auto nl = compute_amber_layout(320.f, 600.f, ns);
                check(!nl.locate_btn.empty() && nl.track_rows.bottom() <= nl.locate_btn.y - 4.f &&
                      nl.track_scrollbar.bottom() <= nl.locate_btn.y - 4.f,
                      "320x600 detail layout keeps track rows and scrollbar clear of floating locate button");
            }
            // 7. group_albums cross-folder multi-disc merging stays consistent past 8-album bucket threshold
            {
                std::vector<Track> big;
                for (unsigned i = 0; i < 10; ++i) {
                    Track t;
                    t.id = "b" + std::to_string(i);
                    t.album = L"Anthology";
                    t.artist = L"Orchestra";
                    t.year = std::to_wstring(1990 + i);
                    t.path = L"music/y" + std::to_wstring(i) + L"/01.flac";
                    t.disc = 1;
                    t.number = 1;
                    t.source_index = i;
                    big.push_back(t);
                }
                Track d2{.id = "d2", .artist = L"Orchestra", .album = L"Anthology", .year = L"2020",
                         .path = L"music/set_d2/01.flac", .disc = 2, .number = 1, .source_index = 10};
                Track d1{.id = "d1", .artist = L"Orchestra", .album = L"Anthology", .year = L"2020",
                         .path = L"music/set_d1/01.flac", .disc = 1, .number = 1, .source_index = 11};
                big.push_back(d2);
                big.push_back(d1);
                auto grouped = group_albums(big);
                check(grouped.size() == 11 && album_is_multi_disc(grouped.back()) && grouped.back().tracks.size() == 2,
                      "group_albums merges cross-folder disc 1 into disc 2 even when bucket exceeds 8 albums");
            }
            // 8. Same-directory multi-CUE stems (Album_1.cue / Album_2.cue) preserve disc numbers on cache hit
            {
                std::vector<Track> cues{
                    {.id = "c1", .title = L"Opening", .artist = L"Ensemble", .album = L"Live Box", .year = L"2021",
                     .path = L"music/LiveBox/Live_1.cue", .subsong = 1, .disc = 0, .number = 1, .source_index = 0},
                    {.id = "c2", .title = L"Finale", .artist = L"Ensemble", .album = L"Live Box", .year = L"2021",
                     .path = L"music/LiveBox/Live_2.cue", .subsong = 1, .disc = 0, .number = 1, .source_index = 1},
                };
                auto grouped = group_albums(cues);
                check(grouped.size() == 1 && grouped[0].tracks.size() == 2 &&
                      grouped[0].tracks[0].disc == 1 && grouped[0].tracks[1].disc == 2,
                      "same-directory multi-CUE stems preserve disc numbers across directory cache hit");
            }
            // 9. Extreme Cover Art Color Contrast Regression Matrix (Light + Dark themes, 16 extreme covers + 36-hue sweep)
            {
                auto srgb_lin = [](float v) -> float {
                    v = std::clamp(v, 0.f, 1.f);
                    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
                };
                auto rel_lum = [&](Color c) -> float {
                    return 0.2126f * srgb_lin(c.r) + 0.7152f * srgb_lin(c.g) + 0.0722f * srgb_lin(c.b);
                };
                auto wcag = [&](Color a, Color b) -> float {
                    const float la = rel_lum(a), lb = rel_lum(b);
                    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
                };
                auto over = [](Color fg, Color bg) -> Color {
                    const float a = std::clamp(fg.a, 0.f, 1.f);
                    return {fg.r * a + bg.r * (1.f - a), fg.g * a + bg.g * (1.f - a), fg.b * a + bg.b * (1.f - a), 1.f};
                };
                auto valid_color = [](Color c) -> bool {
                    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a) &&
                           c.r >= 0.f && c.r <= 1.f && c.g >= 0.f && c.g <= 1.f && c.b >= 0.f && c.b <= 1.f;
                };
                auto make_solid = [](uint8_t r, uint8_t g, uint8_t b) {
                    Pixels px;
                    px.width = 48; px.height = 48;
                    px.bgra.resize(48u * 48u * 4u);
                    for (size_t i = 0; i < px.bgra.size(); i += 4) {
                        px.bgra[i + 0] = b; px.bgra[i + 1] = g; px.bgra[i + 2] = r; px.bgra[i + 3] = 255;
                    }
                    return px;
                };
                std::vector<Pixels> covers = {
                    make_solid(255, 255, 255), // pure white
                    make_solid(0, 0, 0),       // pure black
                    make_solid(128, 128, 128), // mid gray
                    make_solid(245, 242, 235), // warm alabaster
                    make_solid(16, 16, 18),    // obsidian charcoal
                    make_solid(255, 255, 0),   // neon yellow
                    make_solid(0, 255, 255),   // neon cyan
                    make_solid(0, 255, 0),     // neon green
                    make_solid(255, 0, 0),     // neon red
                    make_solid(0, 0, 255),     // electric blue
                    make_solid(255, 0, 255),   // neon magenta
                    make_solid(18, 0, 72),     // deep indigo
                    make_solid(255, 85, 0),    // burnt orange
                };
                // Checkerboard pure B&W
                {
                    Pixels cb; cb.width = 48; cb.height = 48; cb.bgra.resize(48u * 48u * 4u);
                    for (unsigned y = 0; y < 48; ++y)
                        for (unsigned x = 0; x < 48; ++x) {
                            const uint8_t v = ((x / 4 + y / 4) & 1) ? 255 : 0;
                            const size_t i = (size_t(y) * 48u + x) * 4u;
                            cb.bgra[i] = cb.bgra[i + 1] = cb.bgra[i + 2] = v; cb.bgra[i + 3] = 255;
                        }
                    covers.push_back(std::move(cb));
                }
                // Minimalist dark sleeve with 3% vivid vermilion focal dot
                {
                    Pixels dot = make_solid(12, 12, 14);
                    for (unsigned y = 20; y < 29; ++y)
                        for (unsigned x = 20; x < 28; ++x) {
                            const size_t i = (size_t(y) * 48u + x) * 4u;
                            dot.bgra[i + 0] = 20; dot.bgra[i + 1] = 48; dot.bgra[i + 2] = 242;
                        }
                    covers.push_back(std::move(dot));
                }
                // Duotone neon yellow / electric blue split
                {
                    Pixels duo = make_solid(255, 255, 0);
                    for (unsigned y = 0; y < 48; ++y)
                        for (unsigned x = 24; x < 48; ++x) {
                            const size_t i = (size_t(y) * 48u + x) * 4u;
                            duo.bgra[i + 0] = 255; duo.bgra[i + 1] = 0; duo.bgra[i + 2] = 0;
                        }
                    covers.push_back(std::move(duo));
                }

                bool all_pass = true;
                auto verify_palette = [&](const ThemePalette& p) {
                    const Color dock_c = over(p.dock_tint, p.bg_canvas);
                    const Color pop_c = over(p.pop_tint, p.bg_canvas);
                    const Color hires_c = over(p.hires_bg, p.surface_base);
                    auto min_surf = [&](Color fg) {
                        return std::min({wcag(fg, p.bg_canvas), wcag(fg, p.surface_base), wcag(fg, dock_c), wcag(fg, pop_c)});
                    };
                    all_pass &= valid_color(p.bg_canvas) && valid_color(p.surface_base) && valid_color(p.ink_primary) &&
                                valid_color(p.ink_secondary) && valid_color(p.ink_muted) && valid_color(p.accent) &&
                                valid_color(p.hires_ink) && valid_color(p.play_ink);
                    all_pass &= min_surf(p.ink_primary) >= 10.0f;
                    all_pass &= min_surf(p.ink_secondary) >= 6.0f;
                    all_pass &= min_surf(p.ink_muted) >= 4.5f;
                    all_pass &= min_surf(p.accent) >= 4.5f;
                    all_pass &= wcag(p.hires_ink, hires_c) >= 4.0f && wcag(p.hires_ink, p.surface_base) >= 4.5f;
                    all_pass &= wcag(p.play_ink, p.play_bg_top) >= 10.0f && wcag(p.play_ink, p.play_bg_bot) >= 9.0f;
                };

                for (const auto& px : covers) {
                    const auto mesh = extract_mesh_colors(px);
                    for (ThemeId tid : {ThemeId::silver_fog, ThemeId::graphite_silver}) {
                        State st;
                        st.amber_dashboard = true;
                        st.theme = tid;
                        st.amber_options.theme = (tid == ThemeId::silver_fog) ? AmberTheme::light : AmberTheme::dark;
                        st.albums.resize(1);
                        st.albums[0].key = L"extreme";
                        st.albums[0].mesh_colors = mesh;
                        st.albums[0].has_custom_mesh = true;
                        st.playback.album_key = L"extreme";
                        verify_palette(resolve_theme_palette(st));
                    }
                }
                // Full 36-hue perceptual circle sweep at maximum chroma
                for (int deg = 0; deg < 360; deg += 10) {
                    const float h = static_cast<float>(deg) * 3.14159265f / 180.f;
                    const Color vivid = oklch_to_srgb(0.68f, 0.28f, h, 1.f);
                    for (ThemeId tid : {ThemeId::silver_fog, ThemeId::graphite_silver}) {
                        State st;
                        st.amber_dashboard = true;
                        st.theme = tid;
                        st.amber_options.theme = (tid == ThemeId::silver_fog) ? AmberTheme::light : AmberTheme::dark;
                        st.albums.resize(1);
                        st.albums[0].key = L"hue";
                        st.albums[0].mesh_colors = {vivid, vivid, vivid, vivid};
                        st.albums[0].has_custom_mesh = true;
                        st.playback.album_key = L"hue";
                        verify_palette(resolve_theme_palette(st));
                    }
                }
                check(all_pass,
                      "extreme cover contrast regression matrix guarantees WCAG AA+ readability across all 16 extreme covers and 36 hues in both Light and Dark themes");
            }
            // 10. Bilingual CN/EN helpers and global search overlay layout
            {
                check(!is_english_ui(UiLanguage::zh) && is_english_ui(UiLanguage::en),
                      "UiLanguage::zh and UiLanguage::en override system locale deterministically");
                check(format_track_count(1, true) == L"1 track" && format_track_count(3, true) == L"3 tracks" &&
                      format_track_count(3, false) == L"3 首曲目",
                      "format_track_count formats singular/plural English and Chinese track counts");
                State bi;
                bi.amber_dashboard = true;
                bi.active_playlist_id = bi.catalog_playlist_id = "p0";
                bi.playlists.push_back({"p0", L"Main", 0, 0, {}, false});
                bi.playlists.push_back({"p1", L"Jazz", 1, 5, {}, false});
                bi.amber_options.language = UiLanguage::en;
                bi.search_open = true;
                bi.search_query = L"jazz";
                update_search_results(bi);
                check(bi.search_results.size() == 1 && bi.search_results[0].is_playlist &&
                      bi.search_results[0].subtitle == L"5 tracks",
                      "update_search_results localizes playlist track count subtitle in English mode");
                const auto sl = compute_amber_layout(1440.f, 900.f, bi);
                check(!sl.search_btn.empty() && !sl.search_popup.empty() && !sl.search_input.empty() &&
                      !sl.search_clear.empty() && !sl.search_rows.empty(),
                      "compute_amber_layout provides header search button and centered search overlay rects");
            }
            // 9. Compact 640x480 detail layout keeps track_rows clear of locate_btn so columns stay aligned
            {
                State cs;
                cs.amber_dashboard = true;
                cs.depth = Depth::tracks;
                cs.albums.resize(1);
                cs.albums[0].key = L"c";
                cs.albums[0].tracks.resize(12);
                const auto cl = compute_amber_layout(640.f, 480.f, cs);
                check(!cl.locate_btn.empty() && cl.track_rows.bottom() <= cl.locate_btn.y - 4.f,
                      "640x480 detail layout keeps track rows clear of floating locate button");
            }
            // 10. OKLab/OKLCH color engine: perceptual interpolation, minimal vivid-focal extraction, and uniform hue brightness
            {
                const Color mid = lerp_oklab(rgba(0xe0, 0x30, 0x30), rgba(0x28, 0x60, 0xe8), 0.5f);
                check(srgb_to_oklch(mid).C > 0.11f,
                      "lerp_oklab preserves vivid perceptual chroma across complementary hue transitions");

                // Minimalist dark sleeve with ~4% vermilion moon still extracts red soul color
                Pixels moon{};
                moon.width = 100;
                moon.height = 100;
                moon.bgra.resize(100u * 100u * 4u);
                for (unsigned y = 0; y < 100; ++y) {
                    for (unsigned x = 0; x < 100; ++x) {
                        const size_t i = (size_t(y) * 100u + x) * 4u;
                        const int dx = static_cast<int>(x) - 74;
                        const int dy = static_cast<int>(y) - 26;
                        if (dx * dx + dy * dy <= 11 * 11) {
                            moon.bgra[i + 0] = 0x2c; moon.bgra[i + 1] = 0x3d; moon.bgra[i + 2] = 0xe8; moon.bgra[i + 3] = 0xff;
                        } else {
                            moon.bgra[i + 0] = 0x1e; moon.bgra[i + 1] = 0x18; moon.bgra[i + 2] = 0x14; moon.bgra[i + 3] = 0xff;
                        }
                    }
                }
                const auto moon_mesh = extract_mesh_colors(moon);
                check(moon_mesh[0].r > moon_mesh[0].b + 0.30f,
                      "extract_mesh_colors captures vivid focal subject on minimalist dark sleeve");

                // Across 6 primary hues, OKLCH apply_cover_harmony keeps uniform perceptual lightness in both themes
                const std::array<Color, 6> hues = {
                    rgba(0xe0, 0x32, 0x32), rgba(0xe8, 0xc4, 0x28), rgba(0x2e, 0xc4, 0x62),
                    rgba(0x24, 0xba, 0xc8), rgba(0x36, 0x68, 0xe8), rgba(0xa6, 0x48, 0xe2),
                };
                for (bool light : {false, true}) {
                    float min_L = 1.f, max_L = 0.f;
                    for (Color c : hues) {
                        ThemePalette tp{};
                        tp.light = light;
                        apply_cover_harmony(tp, {c, c, c, c});
                        const float L = srgb_to_oklch(tp.accent).L;
                        min_L = std::min(min_L, L);
                        max_L = std::max(max_L, L);
                    }
                    check((max_L - min_L) < 0.04f,
                          "OKLCH apply_cover_harmony keeps perceptually uniform accent lightness across all hues");
                }
            }
        }
    }

    // Pre-release hardening regression checks
    {
        // UTF-8 BOM file with a single invalid byte stays UTF-8 instead of falling back to GB18030 mojibake
        std::string bom_bad = "\xEF\xBB\xBF[00:01.00]\xE4\xB8\xAD\xE6\x96\x87\xFF";
        const std::wstring decoded = decode_text_bytes(bom_bad);
        check(decoded.find(L"中文") != std::wstring::npos,
              "decode_text_bytes keeps UTF-8 for BOM files with an invalid byte");
        check(decode_text_bytes("\xEF\xBB\xBF").empty(),
              "decode_text_bytes returns empty for BOM-only input");

        // Enhanced LRC with trailing spaces after closing timestamp preserves end_time
        bool synced = false;
        const auto elrc = parse_lrc(L"[00:10.00]<00:10.00>Hello <00:10.50>world<00:11.00>   ", &synced);
        check(synced && elrc.size() == 1 && std::abs(elrc[0].end_time - 11.0) < 0.01,
              "parse_lrc preserves end_time when trailing whitespace follows closing inline timestamp");

        // [offset:] pre-scan ignores unclosed earlier '[' and preserves primary offset over trailing [offset:0]
        const auto off_lrc = parse_lrc(
            L"[Intro\n[offset:1000]\n[00:10.00]主歌词\n[offset:0]\n[00:10.00]//\n[00:12.00]第二行\n[00:12.00]Second line",
            &synced);
        check(synced && off_lrc.size() == 2 &&
              std::abs(off_lrc[0].time - 11.0) < 0.01 &&
              off_lrc[0].trans.empty() &&
              off_lrc[1].trans == L"Second line",
              "parse_lrc parses line-leading offset reliably and filters // translation placeholder");

        // Non-finite dt/scroll guards
        State s_nan{};
        s_nan.fluid.target = {rgba(0x40, 0x80, 0xc0), rgba(0x20, 0x30, 0x40), rgba(0x60, 0x70, 0x80), rgba(0x10, 0x12, 0x14)};
        s_nan.fluid.current = s_nan.fluid.target;
        const double nan_d = std::numeric_limits<double>::quiet_NaN();
        const float nan_f = std::numeric_limits<float>::quiet_NaN();
        step_fluid_mesh(s_nan, nan_d);
        step_coverflow(s_nan, nan_d);
        check(std::isfinite(s_nan.fluid.current[0].r) && std::isfinite(s_nan.fluid.clock),
              "step_fluid_mesh guards against NaN dt");
        const auto vr = visible_row_range(50, nan_f, 400.f, 40.f, 38.f);
        check(vr.first == 0 && vr.second <= 50, "visible_row_range guards against NaN scroll");
        const auto sb = compute_scrollbar_thumb({0.f, 0.f, 6.f, 200.f}, nan_f, 500.f, 200.f);
        check(std::isfinite(sb.y) && sb.h > 0.f, "compute_scrollbar_thumb guards against NaN scroll");

        // Multi-disc folder grouping preserves (上碟) / (下碟) before trailing [FLAC] note
        Track d1{}, d2{};
        d1.id = "disc_a#0"; d1.title = L"一"; d1.artist = L"歌手"; d1.album = L"测试专辑";
        d1.path = L"music/测试专辑 (上碟) [FLAC]/01.flac"; d1.duration = 120.0;
        d2.id = "disc_b#0"; d2.title = L"二"; d2.artist = L"歌手"; d2.album = L"测试专辑";
        d2.path = L"music/测试专辑 (下碟) [FLAC]/01.flac"; d2.duration = std::numeric_limits<double>::infinity();
        const auto grouped = group_albums({d1, d2});
        check(grouped.size() == 1 && grouped[0].tracks.size() == 2 &&
              grouped[0].tracks[0].disc == 1 && grouped[0].tracks[1].disc == 2 &&
              std::isfinite(grouped[0].total_duration) && std::abs(grouped[0].total_duration - 120.0) < 0.01,
              "group_albums preserves 上碟/下碟 folder markers before trailing notes and ignores non-finite durations");
    }

    {
        // Large-library stress test: 1500 tracks across 150 albums, mixed Hi-Res and CD specs, CUE subsongs, untagged tracks
        std::vector<Track> big_tracks;
        big_tracks.reserve(1506);
        for (size_t a = 0; a < 150; ++a) {
            const bool hr = (a % 3 == 0);
            for (size_t t = 0; t < 10; ++t) {
                Track trk{};
                trk.id = "stress-" + std::to_string(a) + "-" + std::to_string(t);
                trk.title = L"Track " + std::to_wstring(a) + L"-" + std::to_wstring(t);
                trk.artist = L"Artist " + std::to_wstring(a % 30);
                trk.album_artist = trk.artist;
                trk.album = L"Album " + std::to_wstring(a);
                trk.year = std::to_wstring(1980 + (a % 46));
                trk.path = L"music/album_" + std::to_wstring(a) + L"/t" + std::to_wstring(t) + L".flac";
                trk.codec = hr ? L"FLAC" : L"FLAC";
                trk.bits = hr ? 24u : 16u;
                trk.rate = hr ? 96000u : 44100u;
                trk.spec = format_spec(trk);
                trk.number = static_cast<unsigned>(t + 1);
                trk.duration = 180.0 + static_cast<double>(t * 15);
                trk.source_index = big_tracks.size();
                big_tracks.push_back(std::move(trk));
            }
        }
        // Edge-case CUE subsongs sharing one file path + untagged entries
        for (uint32_t sub = 1; sub <= 4; ++sub) {
            Track cue{};
            cue.id = media_id("music/live.flac", sub);
            cue.subsong = sub;
            cue.title = L"CUE Part " + std::to_wstring(sub);
            cue.artist = L"Live Ensemble";
            cue.album = L"CUE Live Session";
            cue.path = L"music/live.flac";
            cue.spec = L"DSD 64";
            cue.duration = 240.0;
            cue.source_index = big_tracks.size();
            big_tracks.push_back(std::move(cue));
        }
        Track untagged{};
        untagged.id = media_id("music/unknown_demo.wav", 0);
        untagged.title = L"unknown_demo";
        untagged.path = L"music/unknown_demo.wav";
        untagged.spec = L"WAV 16/44";
        untagged.duration = 95.0;
        untagged.source_index = big_tracks.size();
        big_tracks.push_back(std::move(untagged));

        State big{};
        big.active_playlist_id = "pl-big";
        big.catalog_playlist_id = "pl-big";
        big.albums = group_albums(std::move(big_tracks));
        check(big.albums.size() == 152, "large library groups 150 albums + CUE subsong album + untagged album cleanly");
        check(media_id("music/live.flac", 1) != media_id("music/live.flac", 2), "CUE subsongs produce distinct track IDs");
        sort_albums(big.albums, SortMode::year, SortDirection::descending);
        sort_albums(big.albums, SortMode::title, SortDirection::ascending);
        big.albums_changed();

        const AmberLayout big_layout = compute_amber_layout(1440.f, 900.f, big);
        const float big_max_s = amber_overview_max_scroll(big_layout, big.albums.size());
        check(std::isfinite(big_max_s) && big_max_s > 1000.f, "large library computes finite album wall max scroll");

        big.recent_tracks = {{big.albums[0].tracks[0].id, big.albums[0].tracks[0].title, big.albums[0].artist, big.albums[0].key, big.albums[0].title}};
        big.search_filter = 0;
        big.search_query.clear();
        update_search_results(big);
        check(!big.search_results.empty() && big.search_results[0].is_recent, "search filter All surfaces recent tracks first");

        big.search_filter = 1;
        update_search_results(big);
        check(!big.search_results.empty() && std::all_of(big.search_results.begin(), big.search_results.end(),
                  [&](const SearchResult& r) { return r.is_album && is_hires_spec(big.albums[r.album_index].spec); }),
              "search filter Hi-Res returns only Hi-Res albums in large library");

        big.search_filter = 2;
        update_search_results(big);
        check(big.search_results.size() == 1 && big.search_results[0].is_recent,
              "search filter Recent lists only matched recent tracks");

        // Regression tests for hardening pass: [offset:+500], CR-only LRC, empty timestamp phrase end, Hi-Res without slash, mixed-res album, Recent Pinyin
        {
            bool synced_plus = false;
            const auto plus_lines = parse_lrc(L"[offset:+500]\n[00:10.00]Line A\n[00:20.00]Line B", &synced_plus);
            check(synced_plus && plus_lines.size() == 2 && std::abs(plus_lines[0].time - 10.5) < 0.01,
                  "parse_lrc accepts leading plus sign in [offset:+500]");

            bool synced_cr = false;
            const auto cr_lines = parse_lrc(L"[00:01.00]First\r[00:04.00]Second\r[00:08.00]", &synced_cr);
            check(synced_cr && cr_lines.size() == 2 && std::abs(cr_lines[1].time - 4.0) < 0.01 &&
                  std::abs(cr_lines[1].end_time - 8.0) < 0.01,
                  "parse_lrc handles CR-only line endings and empty timestamp phrase-end markers");

            check(is_hires_spec(L"FLAC 96") && is_hires_spec(L"WAV 192") && !is_hires_spec(L"FLAC 16/44"),
                  "is_hires_spec matches space-prefixed high sample rates without bit depth");

            State mix{};
            mix.active_playlist_id = "pl-mix";
            mix.catalog_playlist_id = "pl-mix";
            Album ma{};
            ma.key = L"mix-alb";
            ma.title = L"Mixed Res";
            ma.spec = L"FLAC 16/44";
            Track t1{};
            t1.id = "t1";
            t1.title = L"星辰大海";
            t1.artist = L"周深";
            t1.spec = L"FLAC 16/44";
            Track t2{};
            t2.id = "t2";
            t2.title = L"Bonus";
            t2.artist = L"周深";
            t2.spec = L"FLAC 24/96";
            ma.tracks = {t1, t2};
            mix.albums = {ma};
            mix.recent_tracks = {{"t1", t1.title, t1.artist, ma.key, ma.title}};
            mix.search_filter = 1;
            mix.search_query.clear();
            update_search_results(mix);
            check(!mix.search_results.empty(), "Hi-Res filter includes mixed-resolution album when any track is Hi-Res");

            mix.search_filter = 2;
            mix.search_query = L"xcdh";
            update_search_results(mix);
            check(mix.search_results.size() == 1 && mix.search_results[0].track_id == "t1",
                  "Recent search filter supports Pinyin initials matching");
        }

        // CoverFlow playback-switch synchronization & exact duplicate-track album matching
        {
            State cfs{};
            cfs.amber_dashboard = true;
            cfs.depth = Depth::albums;
            cfs.album_mode = AlbumMode::coverflow;
            cfs.active_playlist_id = cfs.catalog_playlist_id = "pl-cf";
            for (int i = 0; i < 20; ++i) {
                Album a{};
                a.key = L"cf-alb-" + std::to_wstring(i);
                a.title = L"CF Album " + std::to_wstring(i);
                Track t{};
                t.id = (i == 2 || i == 15) ? "dup-track" : ("trk-" + std::to_string(i));
                t.source_index = static_cast<size_t>(i);
                t.title = L"Track " + std::to_wstring(i);
                a.tracks.push_back(t);
                cfs.albums.push_back(std::move(a));
            }
            cfs.albums_changed();
            cfs.playback.playing = true;
            cfs.playback.playing_playlist_id = "pl-cf";
            cfs.playback.track_id = "dup-track";
            cfs.playback.playing_item_index = 15;
            cfs.playback.album_key = L"stale-fallback-key";
            check(find_playing_album_index(cfs) == 15u &&
                  album_matches_playback(cfs, cfs.albums[15]) &&
                  !album_matches_playback(cfs, cfs.albums[2]),
                  "find_playing_album_index disambiguates duplicate tracks by playlist occurrence even with stale album_key");

            // Visible CoverFlow smoothly glides along shortest circular arc without bumping user_browse_revision
            cfs.cf.pos = cfs.cf.target = 0.0;
            cfs.cf.vel = 0.0;
            const uint64_t rev_before = cfs.user_browse_revision;
            check(sync_coverflow_to_playback(cfs), "sync_coverflow_to_playback locates the playing album");
            check(cfs.user_browse_revision == rev_before && cfs.cf.auto_gliding &&
                  std::abs(cfs.cf.target - (-5.0)) < 0.01,
                  "CoverFlow playback sync glides along shortest wrapped arc without marking manual browse");
            for (int step = 0; step < 240; ++step) step_coverflow(cfs, 1.0 / 60.0);
            check(cfs.cf_visual_index() == 15 && std::abs(cfs.cf.pos - cfs.cf.target) < 0.01,
                  "CoverFlow glide settles cleanly on newly playing album");

            // Large jump (>7 covers away) starts near destination and settles without whipping across all albums
            cfs.playback.track_id = "trk-5";
            cfs.playback.playing_item_index = 5;
            cfs.playback.album_key = cfs.albums[5].key;
            check(sync_coverflow_to_playback(cfs) && std::abs(cfs.cf.target - cfs.cf.pos) <= 4.6,
                  "large CoverFlow playback jump caps initial glide travel cleanly");
            for (int step = 0; step < 240; ++step) step_coverflow(cfs, 1.0 / 60.0);
            check(cfs.cf_visual_index() == 5, "large CoverFlow playback jump settles on destination album");

            // Active drag must never be interrupted by playback sync
            cfs.cf.dragging = true;
            cfs.playback.track_id = "trk-8";
            cfs.playback.playing_item_index = 8;
            cfs.playback.album_key = cfs.albums[8].key;
            check(!sync_coverflow_to_playback(cfs) && cfs.cf_visual_index() == 5,
                  "sync_coverflow_to_playback never interrupts an active CoverFlow drag");
            cfs.cf.dragging = false;

            // Hidden CoverFlow (Album Wall or Stage Lyrics) snaps directly so returning shows the playing album
            cfs.album_mode = AlbumMode::grid;
            check(sync_coverflow_to_playback(cfs) && cfs.cf_visual_index() == 8 &&
                  std::abs(cfs.cf.pos - 8.0) < 0.001 && !cfs.cf.auto_gliding,
                  "sync_coverflow_to_playback snaps cleanly while CoverFlow is hidden in Album Wall");
        }

        // List Mode flat track model, layout, config round-trip, typeahead, and locate sync
        {
            State ls{};
            ls.amber_dashboard = true;
            ls.depth = Depth::albums;
            ls.album_mode = AlbumMode::list;
            ls.active_playlist_id = ls.catalog_playlist_id = "pl-list";
            Album a0{};
            a0.key = L"la0";
            a0.title = L"Midnight Tape";
            a0.artist = L"Sora";
            Track t0{};
            t0.id = "lt-0";
            t0.source_index = 2;
            t0.title = L"Zebra Night";
            t0.artist = L"Sora";
            t0.duration = 210.0;
            Track t1{};
            t1.id = "lt-1";
            t1.source_index = 0;
            t1.title = L"Amber Dawn";
            t1.artist = L"Sora";
            t1.duration = 180.0;
            a0.tracks = {t0, t1};

            Album a1{};
            a1.key = L"la1";
            a1.title = L"Untitled";
            a1.artist = L"Ken";
            Track t2{};
            t2.id = "lt-2";
            t2.source_index = 1;
            t2.title = L"Glass Harbor";
            t2.artist = L"Ken";
            t2.duration = 240.0;
            a1.tracks = {t2};
            ls.albums = {a0, a1};
            ls.albums_changed();

            const auto& flat = flat_playlist_tracks(ls);
            check(flat.size() == 3 &&
                  playlist_track_at(ls, 0)->id == "lt-1" &&
                  playlist_track_at(ls, 1)->id == "lt-2" &&
                  playlist_track_at(ls, 2)->id == "lt-0",
                  "flat_playlist_tracks preserves native playlist source_index order across albums");

            check(typeahead_find_playlist_track(ls, L"gla") == 1 &&
                  typeahead_find_playlist_track(ls, L"zeb") == 2,
                  "typeahead_find_playlist_track locates flat tracks by title or artist");

            ls.playback.playing = true;
            ls.playback.playing_playlist_id = "pl-list";
            ls.playback.track_id = "lt-0";
            ls.playback.playing_item_index = 2;
            check(find_playing_flat_track_index(ls) == 2u && ls.flat_track_is_current(2) && !ls.flat_track_is_current(0),
                  "find_playing_flat_track_index and flat_track_is_current match the active track in List Mode");

            const auto ll = compute_amber_layout(1440.f, 900.f, ls);
            check(!ll.view_gallery.empty() && !ll.view_overview.empty() && !ll.view_list.empty() &&
                  !ll.wall_import_btn.empty() && !ll.wall_sort_btn.empty() &&
                  ll.wall_import_btn.right() < ll.wall_sort_btn.x &&
                  ll.wall_sort_btn.right() < ll.view_tabs.x &&
                  !ll.track_header.empty() && !ll.track_rows.empty() &&
                  ll.overview.empty() && ll.cover_stage.empty() && ll.stage_art.empty(),
                  "List Mode exposes header switcher + sort + editorial track table without cover stage");

            // Scroll limit & locate_playing_album in List Mode
            for (int i = 3; i < 45; ++i) {
                Track extra{};
                extra.id = "lt-" + std::to_string(i);
                extra.source_index = static_cast<size_t>(i);
                extra.title = L"Track " + std::to_wstring(i);
                extra.artist = L"Artist";
                extra.duration = 200.0;
                ls.albums[1].tracks.push_back(extra);
            }
            ls.albums_changed();
            const float list_max = compute_detail_max_scroll(ls, ll);
            check(list_max > 0.f && ls.active_track_count() == 45u,
                  "compute_detail_max_scroll computes scrollable height for List Mode");
            ls.playback.track_id = "lt-40";
            ls.playback.playing_item_index = 40;
            ls.list_scroll = 0.f;
            locate_playing_album(ls, 1, {0.f, 0.f, 1440.f, 900.f}, 39);
            check(ls.is_list_view() && ls.list_scroll > 0.f && ls.focused_track_index == 40,
                  "locate_playing_album scrolls and focuses the playing flat track in List Mode");
            ls.list_scroll = 0.f;
            locate_playing_album(ls, 1, {0.f, 0.f, 1440.f, 900.f}, 39, PlaybackLocate::reveal_track);
            check(ls.is_list_view() && ls.depth == Depth::albums && ls.list_scroll > 0.f,
                  "locate_playing_album reveal_track preserves List Mode and centers playing track");

            // PanelConfig round-trip + StartView::list
            ls.amber_options.view = AmberStartView::list;
            ls.amber_options_mask |= 2u;
            PanelConfig cfg = ls.to_config();
            State restored{};
            restored.apply_config(cfg);
            check(restored.album_mode == AlbumMode::list && restored.amber_options.view == AmberStartView::list,
                  "PanelConfig round-trips AlbumMode::list and AmberStartView::list");
            restored.album_mode = AlbumMode::coverflow;
            restored.depth = Depth::tracks;
            apply_amber_start_view(restored);
            check(restored.depth == Depth::albums && restored.album_mode == AlbumMode::list && !restored.amber_focus_lyrics,
                  "apply_amber_start_view applies AmberStartView::list cleanly");
        }

        // Multi-display & ultrawide responsive layout checks (320px narrow through 3440px ultrawide)
        {
            State wall_s{};
            wall_s.amber_dashboard = true;
            wall_s.album_mode = AlbumMode::grid;
            const auto wall_320 = compute_amber_layout(320.f, 600.f, wall_s);
            const float art_320 = amber_overview_row_height(wall_320) - 64.f;
            check(wall_320.overview_columns == 2 && art_320 <= wall_320.overview_step + .01f && art_320 >= 84.f,
                  "narrow 320x600 album wall keeps cover artwork within column step without horizontal overlap");

            const auto wall_1920 = compute_amber_layout(1920.f, 1080.f, wall_s);
            const auto wall_2560 = compute_amber_layout(2560.f, 1440.f, wall_s);
            check(wall_1920.overview_columns >= 6 && wall_2560.overview_columns >= 8 &&
                  wall_2560.overview_step >= 180.f && wall_2560.overview_step <= 280.f,
                  "2K and 1080p album walls expand columns smoothly to avoid oversized empty gaps");

            State cf_s{};
            cf_s.amber_dashboard = true;
            cf_s.album_mode = AlbumMode::coverflow;
            const auto l_1000 = compute_amber_layout(1000.f, 700.f, cf_s);
            const auto l_1280 = compute_amber_layout(1280.f, 720.f, cf_s);
            check(l_1000.dock.right() + 10.f <= l_1000.locate_btn.x &&
                  std::abs(l_1000.locate_btn.cy() - (l_1000.dock.y + 23.f)) <= 1.5f &&
                  l_1280.dock.right() + 10.f <= l_1280.locate_btn.x &&
                  std::abs(l_1280.locate_btn.cy() - (l_1280.dock.y + 23.f)) <= 1.5f,
                  "1000x700 and 1280x720 keep locate button inline on the floating dock baseline");

            const auto cf_3440 = compute_amber_layout(3440.f, 1440.f, cf_s);
            check(cf_3440.album_prev.x > cf_3440.main_panel.x + 120.f &&
                  cf_3440.album_next.right() < cf_3440.main_panel.right() - 120.f &&
                  cf_3440.gallery_art.w >= 460.f && cf_3440.gallery_art.w <= 520.f,
                  "ultrawide 3440x1440 coverflow keeps navigation arrows flanking the showcase");

            State det_s{};
            det_s.amber_dashboard = true;
            det_s.depth = Depth::tracks;
            const auto det_3440 = compute_amber_layout(3440.f, 1440.f, det_s);
            check(det_3440.track_header.w <= 1480.f &&
                  std::abs(det_3440.track_header.cx() - det_3440.main_panel.cx()) <= 4.f,
                  "ultrawide album detail centers its editorial reading width cleanly");

            State foc_s{};
            foc_s.amber_dashboard = true;
            foc_s.amber_focus_lyrics = true;
            const auto foc_3440 = compute_amber_layout(3440.f, 1440.f, foc_s);
            check(foc_3440.stage_art.x >= 400.f &&
                  foc_3440.lyrics_stage.x - foc_3440.stage_art.right() <= 340.f &&
                  foc_3440.lyrics_stage.w <= 1020.f,
                  "ultrawide immersive lyrics centers artwork and lyrics without excessive middle gap");
        }

        // Random / Shuffle playback history back & forward navigation checks
        {
            PlaybackHistory hist{};
            const auto always_ok = [](const PlayHistoryItem&) { return true; };
            hist.on_track_started({"pl-1", 0, "song-tigers"});
            hist.on_track_started({"pl-1", 7, "song-ducks"});
            hist.on_track_started({"pl-1", 3, "song-stars"});

            PlayHistoryItem target{};
            check(hist.step_back_if(target, always_ok) && target.track_id == "song-ducks",
                  "random history steps back to the immediately preceding track");
            hist.on_track_started(target);
            check(hist.step_back_if(target, always_ok) && target.track_id == "song-tigers",
                  "random history steps back across multiple previous tracks");
            hist.on_track_started(target);
            check(!hist.step_back_if(target, always_ok),
                  "random history reports empty cleanly once back stack is exhausted");

            check(hist.step_forward_if(target, always_ok) && target.track_id == "song-ducks",
                  "random history steps forward through previously visited tracks");
            hist.on_track_started(target);
            // Branching to a new random song clears forward history while preserving back stack
            hist.on_track_started({"pl-1", 9, "song-new"});
            check(!hist.step_forward_if(target, always_ok) &&
                  hist.step_back_if(target, always_ok) && target.track_id == "song-ducks",
                  "new track clears stale forward history and pushes previous track onto back stack");

            // Deleted/missing track entries are skipped cleanly during back navigation
            hist.on_track_started(target);
            hist.on_track_started({"pl-1", 2, "song-deleted"});
            hist.on_track_started({"pl-1", 4, "song-live"});
            check(hist.step_back_if(target, [](const PlayHistoryItem& it) { return it.track_id != "song-deleted"; }) &&
                  target.track_id == "song-ducks",
                  "random history skips deleted tracks and resolves the next valid prior track");
        }
    }

    std::cout << passed << " native core checks passed\n";
    return 0;
}
