#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../core/model.h"
#include "../host/host.h"
#include "../host/context_menu.h"
#include "../render/renderer.h"
#include "../views/native_view.h"

#include <cmath>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <vector>

namespace {

int passed = 0;
const char* last_passed_check = "(before first check)";

LONG WINAPI crash_filter(EXCEPTION_POINTERS* info) {
    const DWORD code = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionCode : 0u;
    const void* addr = (info && info->ExceptionRecord) ? info->ExceptionRecord->ExceptionAddress : nullptr;
    std::fprintf(stderr, "FAILED unhandled SEH 0x%08lX at %p after check #%d (%s)\n",
        static_cast<unsigned long>(code), addr, passed, last_passed_check ? last_passed_check : "");
    std::fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

void check(bool condition, const char* name) {
    if (!condition) {
        std::cerr << "FAILED " << name << "\n";
        std::exit(1);
    }
    ++passed;
    last_passed_check = name;
}

} // namespace

int main() {
    SetUnhandledExceptionFilter(&crash_filter);
    using namespace amber;
    // Keep keyboard state and temporary windows independent of the user's desktop.
    const std::wstring desktop_name = L"AmberViewChecks" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(desktop_name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        std::cerr << "FAILED isolated view test desktop\n";
        return 1;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    {
        HMENU empty = create_playlist_menu({true, false, false, false, false});
        check(GetMenuItemCount(empty) == 5 && GetMenuItemID(empty, 4) == 4 &&
              (GetMenuState(empty, 1, MF_BYCOMMAND) & (MF_DISABLED | MF_GRAYED)) &&
              (GetMenuState(empty, 2, MF_BYCOMMAND) & (MF_DISABLED | MF_GRAYED)) &&
              (GetMenuState(empty, 3, MF_BYCOMMAND) & (MF_DISABLED | MF_GRAYED)) &&
              (GetMenuState(empty, 4, MF_BYCOMMAND) & (MF_DISABLED | MF_GRAYED)),
              "playlist menu labels are readable and unavailable actions are disabled");
        DestroyMenu(empty);
        HMENU blank = create_playlist_menu({});
        wchar_t refresh[64]{};
        GetMenuStringW(blank, 5, refresh, 64, MF_BYCOMMAND);
        check(GetMenuItemCount(blank) == 2 && GetMenuItemID(blank, 0) == 6 && std::wstring(refresh) == L"刷新封面",
              "only library-wide creation and cover refresh appear on the background");
        DestroyMenu(blank);

        HMENU track = CreatePopupMenu();
        const media_menu::Options track_options{.context = Command::track_context, .can_convert_tags = true};
        HMENU targets = media_menu::create_destinations(track_options);
        AppendMenuW(targets, MF_STRING, media_menu::first_playlist, menu_label(L"R&B").c_str());
        media_menu::append_actions(track, track_options, targets);
        media_menu::append_removal(track, track_options);
        wchar_t name[16]{};
        GetMenuStringW(targets, media_menu::first_playlist, name, 16, MF_BYCOMMAND);
        const HMENU tags = GetSubMenu(track, 4);
        check(GetMenuItemCount(track) == 7 && GetSubMenu(track, 3) == targets && std::wstring(name) == L"R&&B" &&
              GetMenuItemID(track, 1) == media_menu::play_next && GetMenuItemID(track, 2) == media_menu::enqueue &&
              GetMenuItemID(track, 6) == media_menu::remove &&
              (GetMenuState(track, 6, MF_BYPOSITION) & MF_GRAYED) && GetMenuItemCount(tags) == 2 &&
              GetMenuItemID(tags, 0) == media_menu::simplify_tags && GetMenuItemID(tags, 1) == media_menu::traditionalize_tags,
              "a track offers both tag directions and disabled removal on a locked playlist");
        DestroyMenu(track);
        HMENU favorite = CreatePopupMenu();
        const media_menu::Options favorite_options{.context = Command::fav_track_context, .liked = true};
        HMENU add = media_menu::create_destinations(favorite_options);
        media_menu::append_actions(favorite, favorite_options, add);
        media_menu::append_removal(favorite, favorite_options);
        check(GetMenuItemCount(favorite) == 4 && GetSubMenu(favorite, 3) == add &&
              GetMenuItemID(favorite, 1) == media_menu::play_next && GetMenuItemID(favorite, 2) == media_menu::enqueue &&
              (GetMenuState(add, media_menu::favorite, MF_BYCOMMAND) & MF_CHECKED) &&
              GetMenuItemID(add, 1) == media_menu::new_playlist,
              "a favorite offers both queue actions at the root and keeps membership in destinations");
        DestroyMenu(favorite);

        const auto taken = [](const std::wstring& name) { return name == L"精选" || name == L"精选 (2)"; };
        check(media_menu::playlist_name(L"精选", taken) == L"精选 (3)" &&
              media_menu::playlist_name(L"我喜欢", taken) == L"我喜欢 (2)",
              "new destinations avoid existing and reserved favorite playlist names");

        State lyrics;
        lyrics.show_lyric_trans = true;
        lyrics.lyric_font_family = L"MiSans";
        HMENU lyric = lyric_menu::create(lyrics, true, {L"MiSans"});
        HMENU family = GetSubMenu(lyric, 6);
        check(GetMenuItemID(lyric, 0) == static_cast<UINT>(Command::lyrics_search) &&
              GetMenuItemID(lyric, 1) == static_cast<UINT>(Command::lyrics_reload) &&
              (GetMenuState(lyric, static_cast<UINT>(Command::toggle_lyric_trans), MF_BYCOMMAND) & MF_CHECKED) &&
              family && (GetMenuState(family, lyric_menu::default_font + 1, MF_BYCOMMAND) & MF_CHECKED) &&
              (GetMenuState(lyric, static_cast<UINT>(Command::lyrics_save_local), MF_BYCOMMAND) & MF_GRAYED),
              "lyric menu surfaces translation and search directly, keeps the selected font checked, and disables saving empty lyrics");
        DestroyMenu(lyric);
    }

    {
        NativeView editor_view(make_preview_host());
        HWND editor_window = editor_view.create(nullptr, {0.f, 0.f, 640.f, 600.f}, false);
        ShowWindow(editor_window, SW_HIDE);
        auto& state = editor_view.state();
        state.amber_dashboard = true;
        state.sidebar_collapsed = true;
        state.playlist_scroll = 0.f;
        const size_t target = state.playlists.size() - 1;
        const std::string target_id = state.playlists[target].id;
        editor_view.invoke(Command::begin_rename_playlist, target);
        HWND input = GetDlgItem(editor_window, 4201);
        DWORD begin{}, end{};
        SendMessageW(input, EM_GETSEL, reinterpret_cast<WPARAM>(&begin), reinterpret_cast<LPARAM>(&end));
        check(input && !state.sidebar_collapsed && state.playlist_scroll > 0.f && begin == 0 &&
              end == state.playlists[target].name.size(),
              "rename expands the sidebar, reveals its row and selects the original name in a native editor");
        const std::wstring replacement = L"夜间收藏 - 现场录音与钢琴作品完整播放列表";
        SendMessageW(input, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(replacement.c_str()));
        check(state.rename_playlist_text == replacement,
              "native rename accepts selected Unicode replacement beyond the old 24-character limit");
        editor_view.host().execute(Command::reorder_playlist, target, 0.f, state, editor_window, {});
        SendMessageW(input, WM_KEYDOWN, VK_RETURN, 0);
        check(!state.renaming_playlist && !GetDlgItem(editor_window, 4201) &&
              state.playlists.front().id == target_id && state.playlists.front().name == replacement,
              "renaming follows playlist identity across reorder and removes the editor on commit");
        editor_view.invoke(Command::begin_rename_playlist, 0);
        input = GetDlgItem(editor_window, 4201);
        SetWindowTextW(input, L"Cancelled");
        SendMessageW(input, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!state.renaming_playlist && state.playlists.front().name == replacement,
              "Escape cancels native rename without changing the playlist name");
        const auto active_id = state.active_playlist_id;
        state.depth = Depth::tracks;
        const auto album_key = state.albums.front().key;
        editor_view.invoke(Command::delete_playlist, 0);
        check(state.active_playlist_id == active_id && state.depth == Depth::tracks && state.albums.front().key == album_key,
              "deleting an earlier inactive playlist preserves the current playlist and album view");
        editor_view.invoke(Command::begin_rename_playlist, 0);
        input = GetDlgItem(editor_window, 4201);
        SetWindowTextW(input, L"Tab commit");
        SendMessageW(input, WM_KEYDOWN, VK_TAB, 0);
        check(!state.renaming_playlist && state.playlists.front().name == L"Tab commit" && !GetDlgItem(editor_window, 4201),
              "Tab saves a playlist name and leaves the native input");
        editor_view.invoke(Command::begin_rename_playlist, 0);
        input = GetDlgItem(editor_window, 4201);
        SetWindowTextW(input, L"Click commit");
        SendMessageW(editor_window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(450, 400));
        SendMessageW(editor_window, WM_LBUTTONUP, 0, MAKELPARAM(450, 400));
        check(!state.renaming_playlist && state.playlists.front().name == L"Click commit",
              "clicking outside the rename input saves it before the next action");
        editor_view.invoke(Command::begin_rename_playlist, state.playlists.size() - 1);
        SetWindowPos(editor_window, nullptr, 0, 0, 360, 480, SWP_NOZORDER | SWP_NOACTIVATE);
        editor_view.render_now();
        RECT input_bounds{};
        input = GetDlgItem(editor_window, 4201);
        GetClientRect(input, &input_bounds);
        check(state.drawer_open && input_bounds.right >= 100 && (GetWindowLongPtrW(input, GWL_STYLE) & WS_VISIBLE),
              "resizing during rename keeps the last row visible inside the narrow library drawer");
        SetWindowTextW(input, L"Scroll commit");
        POINT wheel_point{80, 140};
        ClientToScreen(editor_window, &wheel_point);
        SendMessageW(editor_window, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(wheel_point.x, wheel_point.y));
        check(!state.renaming_playlist && state.playlists.back().name == L"Scroll commit",
              "scrolling the library saves the visible rename input before moving its row");

        const auto playlist_count = state.playlists.size();
        editor_view.invoke(Command::open_new_playlist);
        input = GetDlgItem(editor_window, 4201);
        check(input && state.creating_playlist, "new playlist uses the native Unicode editor in the narrow library");
        const std::wstring created_name = L"夜色中的 Amber 音乐收藏";
        SetWindowTextW(input, created_name.c_str());
        SendMessageW(input, WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(input, WM_KEYDOWN, VK_RETURN, 0);
        check(state.creating_playlist && state.playlists.size() == playlist_count,
            "confirming an IME composition does not prematurely create the playlist");
        SendMessageW(input, WM_IME_ENDCOMPOSITION, 0, 0);
        SendMessageW(input, WM_KEYDOWN, VK_RETURN, 0);
        check(!state.creating_playlist && state.playlists.size() == playlist_count + 1 &&
            state.playlists[state.playlist_index].name == created_name, "native new playlist editor commits its complete Unicode value");
        editor_view.invoke(Command::open_new_playlist);
        input = GetDlgItem(editor_window, 4201);
        SetWindowTextW(input, L"Cancel new playlist");
        SendMessageW(input, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!state.creating_playlist && state.playlists.size() == playlist_count + 1 && !GetDlgItem(editor_window, 4201),
            "Escape removes the native new playlist editor without creating a playlist");
    }

    {
        NativeView dock_view(make_preview_host());
        HWND window = dock_view.create(nullptr, {0.f, 0.f, 1920.f, 900.f}, false);
        ShowWindow(window, SW_HIDE);
        auto& state = dock_view.state();
        state.amber_dashboard = true;
        state.vol_open = state.queue_open = false;
        dock_view.renderer().snapshot({}, 1920, 900, state, {});
        RECT bounds{};
        GetClientRect(window, &bounds);
        const float scale = GetDpiForWindow(window) / 96.f;
        const auto layout = compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state);
        auto click = [&](Rect rect) {
            dock_view.render_now();
            const LPARAM point = MAKELPARAM(static_cast<SHORT>(rect.cx() * scale), static_cast<SHORT>(rect.cy() * scale));
            SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(window, WM_LBUTTONUP, 0, point);
        };
        click(layout.dock_volume);
        const auto volume = compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state);
        click(volume.dock_volume_slider);
        check(!volume.dock_volume_slider.empty() && std::abs(state.playback.volume - .5f) < .02f && state.vol_open,
            "bottom volume popup changes playback level with an independent slider");
        const bool favorite = state.playback.favorite;
        click(layout.dock_favorite);
        check(state.playback.favorite != favorite && !state.vol_open, "bottom favorite dismisses the popup and acts on the playing song in one click");
        click(layout.dock_volume);
        check(state.vol_open && !compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state).volume_popup.empty(),
            "bottom volume reopens without moving its toolbar button");
        state.vol_open = false;
        bool seek_accurate = true;
        for (float ratio : {.1f, .5f, .9f}) {
            const Rect target{layout.scrubber.x + layout.scrubber.w * ratio - .5f, layout.scrubber.y, 1.f, layout.scrubber.h};
            click(target);
            seek_accurate &= std::abs(state.playback.elapsed / state.playback.duration - ratio) < .01;
        }
        check(seek_accurate, "persistent waveform seeks accurately across its full width");
        dock_view.render_now();
        auto seek_point = [&](float ratio) {
            return MAKELPARAM(static_cast<SHORT>((layout.scrubber.x + layout.scrubber.w * ratio) * scale),
                static_cast<SHORT>(layout.scrubber.cy() * scale));
        };
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, seek_point(.2f));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, seek_point(.67f));
        SendMessageW(window, WM_LBUTTONUP, 0, seek_point(.75f));
        check(std::abs(state.playback.elapsed / state.playback.duration - .75) < .01 && GetCapture() != window,
            "dragging the waveform seeks to the release point and releases pointer capture");
        const auto playing_id = state.playback.track_id;
        const auto playing_playlist = state.active_playlist_id;
        const auto playing_time = state.playback.elapsed;
        dock_view.invoke(Command::amber_overview);
        check(!state.amber_focus_lyrics, "starts outside immersive lyrics");
        click(layout.dock_cover);
        check(state.amber_focus_lyrics && state.playback.elapsed == playing_time,
            "clicking the bottom sleeve enters immersive lyrics");
        const auto focus_layout = compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state);
        click(focus_layout.dock_cover);
        check(!state.amber_focus_lyrics && state.depth == Depth::albums && state.album_mode == AlbumMode::grid,
            "clicking the bottom sleeve again returns to the previous browse view");
        const auto meta_before_depth = state.depth;
        const auto meta_before_focus = state.amber_focus_lyrics;
        click(layout.dock_meta);
        check(state.depth == meta_before_depth && state.amber_focus_lyrics == meta_before_focus,
            "clicking the bottom track title/artist area does nothing");
        dock_view.invoke(Command::select_playlist, 1);
        dock_view.invoke(Command::locate_now_playing);
        check(state.active_playlist_id == playing_playlist && state.depth == Depth::albums &&
            state.album_mode == AlbumMode::grid && state.detail_album_key == state.playback.album_key,
            "bottom-right locate button returns to the playing album across playlists");
        dock_view.invoke(Command::amber_gallery);
        dock_view.invoke(Command::amber_select_album, 3);
        state.cf.pos = state.cf.target = 3.0;
        dock_view.invoke(Command::locate_now_playing);
        check(state.depth == Depth::albums && state.album_mode == AlbumMode::coverflow &&
            state.detail_album_key == state.playback.album_key &&
            static_cast<size_t>(std::llround(state.cf.target)) == state.detail_album_index,
            "bottom-right locate button returns to the playing album in CoverFlow");
        dock_view.invoke(Command::amber_select_album, 3);
        dock_view.invoke(Command::amber_tracks);
        dock_view.invoke(Command::locate_now_playing);
        check(state.depth == Depth::tracks && state.detail_album_key == state.playback.album_key &&
            state.focused_track_index >= 0 && state.detail_album()->tracks[state.focused_track_index].id == playing_id,
            "bottom-right locate button jumps to the playing album and track in Album Detail");
        auto config = state.to_config();
        config.amber_options_mask |= 2u;
        config.amber_view = static_cast<uint8_t>(AmberStartView::overview);
        dock_view.set_config(config);
        dock_view.invoke(Command::amber_tracks);
        config.amber_flags ^= 32u;
        dock_view.set_config(config);
        check(state.depth == Depth::tracks, "changing an unrelated panel option keeps the playing album open");
    }

    {
        NativeView carousel(make_preview_host());
        HWND window = carousel.create(nullptr, {0.f, 0.f, 1920.f, 1125.f}, false);
        ShowWindow(window, SW_HIDE);
        auto& state = carousel.state();
        state.system_reduced_motion = false;
        state.reduced_motion = false;
        state.amber_dashboard = true;
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::coverflow;
        state.amber_focus_lyrics = false;
        state.cf.pos = state.cf.target = 3.0;
        RECT client{};
        GetClientRect(window, &client);
        const float scale = GetDpiForWindow(window) / 96.f;
        auto art = [&](const std::wstring& key) { return carousel.host().artwork(key); };
        std::vector<Hit> hits;
        carousel.renderer().snapshot({}, client.right, client.bottom, state, art, scale * 96.f, &hits);
        const auto layout = compute_amber_layout(client.right / scale, client.bottom / scale, state);
        const auto left = std::find_if(hits.begin(), hits.end(), [](const Hit& hit) {
            return hit.command == Command::coverflow_slot && hit.index == 2;
        });
        check(left != hits.end() && left->rect.x < layout.gallery_art.x - 8.f,
            "perspective flank exposes a clickable area outside the center artwork");
        const float flank_x = (left->rect.x + layout.gallery_art.x) * .5f;
        auto point = [&](float x, float y) { return MAKELPARAM(static_cast<SHORT>(x * scale), static_cast<SHORT>(y * scale)); };
        const auto playing = state.playback.track_id;
        carousel.render_now();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point(flank_x, layout.gallery_art.cy()));
        SendMessageW(window, WM_LBUTTONUP, 0, point(flank_x, layout.gallery_art.cy()));
        check(state.cf.target == 2.0 && state.depth == Depth::albums && state.playback.track_id == playing,
            "clicking a perspective flank moves the carousel without playing or opening an album");
        state.cf.pos = state.cf.target = 3.0;
        POINT wheel{static_cast<LONG>(flank_x * scale), static_cast<LONG>(layout.gallery_art.cy() * scale)};
        ClientToScreen(window, &wheel);
        SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-120)), MAKELPARAM(wheel.x, wheel.y));
        check(state.cf.target == 4.0 && state.detail_scroll == 0.f,
            "wheel over a perspective flank advances albums without entering a tracklist");
        state.cf.pos = state.cf.target = 3.0;
        carousel.render_now();
        const float x = layout.gallery_art.cx(), y = layout.gallery_art.cy();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point(x, y));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, point(x - layout.gallery_art.w * .8f, y));
        SendMessageW(window, WM_LBUTTONUP, 0, point(x - layout.gallery_art.w * .8f, y));
        check(state.cf.target > 3.0 && !state.cf.dragging && GetCapture() != window && state.depth == Depth::albums,
            "dragging a sleeve advances the carousel and releases capture without opening the album");
        state.cf.pos = state.cf.target = 3.0;
        state.cf.vel = 0.0;
        carousel.render_now();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point(x, y));
        SendMessageW(window, WM_LBUTTONUP, 0, point(x, y));
        check(state.depth == Depth::tracks && state.detail_album_index == 3 && state.playback.track_id == playing,
            "center sleeve click opens its tracklist without changing playback");
        carousel.invoke(Command::amber_gallery);
        carousel.render_now();
        carousel.step(.2);
        carousel.step(.2);
        carousel.render_now();
        state.focused_track_index = 4;
        state.detail_scroll = 126.f;
        state.cf.pos = state.cf.target = 2.0;
        carousel.render_now();
        check(state.detail_album_index == 2 && state.detail_album_key == state.albums[2].key &&
            state.focused_track_index == -1 && state.detail_scroll == 0.f,
            "changing the visible sleeve resets the previous album selection and scroll before showing its tracks");
        carousel.invoke(Command::amber_tracks);
        carousel.render_now();
        carousel.step(.25);
        carousel.render_now();
        const auto detail = compute_amber_layout(client.right / scale, client.bottom / scale, state);
        const auto song = point(detail.track_rows.x + 16.f, detail.track_rows.y + detail.track_step + 18.f);
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, song);
        SendMessageW(window, WM_LBUTTONUP, 0, song);
        check(state.playback.track_id == state.albums[2].tracks[1].id && state.depth == Depth::tracks,
            "the track page plays the row from the album selected in the gallery");
    }

    {
    NativeView view(make_preview_host());
    HWND hwnd = view.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
    check(hwnd != nullptr, "create top-level NativeView window");
    ShowWindow(hwnd, SW_HIDE);
    view.state().system_reduced_motion = false;
    view.state().reduced_motion = false;

    check(view.state().playlists.size() == 15, "preview host loads 15 curated playlists without all-music");
    check(view.state().albums.size() == 6, "preview host loads active playlist albums");
    check(view.state().depth == Depth::albums, "starts at Level 2 albums");
    check(view.state().album_mode == AlbumMode::grid, "starts in Album Wall mode by default");

    {
        State saved = view.state();
        State& state = view.state();
        state.amber_dashboard = true;
        state.album_mode = AlbumMode::grid;
        state.depth = Depth::tracks;
        state.detail_album_index = 0;
        std::vector<Hit> hits;
        auto artwork = [&](const std::wstring& key) { return view.host().artwork(key); };
        view.renderer().snapshot({}, 1440, 900, state, artwork, 96.f, &hits);
        const bool overview_cards = std::any_of(hits.begin(), hits.end(), [](const Hit& hit) {
            return hit.command == Command::grid_card;
        });
        const bool detail_tracks = std::any_of(hits.begin(), hits.end(), [](const Hit& hit) {
            return hit.command == Command::track_play_pause;
        });
        check(!overview_cards && detail_tracks,
              "Amber album detail replaces the overview grid instead of overlapping its tracklist");
        const auto detail = compute_amber_layout(1440.f, 900.f, state);
        check(!detail.stage_art.empty() && detail.gallery_art.empty() && !detail.track_rows.empty() && !detail.stage_back.empty() &&
            std::none_of(hits.begin(), hits.end(), [](const Hit& h) { return h.command == Command::coverflow_slot; }),
            "expanded tracks view presents the full detailed tracklist with album art and back breadcrumb");
        for (const auto& [width, height] : std::vector<std::pair<float, float>>{
                 {1440.f, 900.f}, {1200.f, 700.f}, {1000.f, 700.f}, {640.f, 480.f}, {320.f, 600.f}}) {
            const auto layout = compute_amber_layout(width, height, state);
            const bool art_clear_of_tracks = layout.detail_split
                ? (layout.stage_art.right() <= layout.track_header.x && layout.detail_deck.right() <= layout.track_rows.x)
                : (layout.stage_art.bottom() < layout.track_header.y);
            check(layout.stage_art.right() <= layout.stage_meta.x && art_clear_of_tracks &&
                layout.stage_meta.bottom() < layout.track_header.y && layout.track_header.bottom() <= layout.track_rows.y &&
                layout.track_rows.bottom() <= layout.main_panel.bottom(),
                "album art, album metadata and detailed track rows occupy separate regions");
        }
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::coverflow;
        const auto showcase = compute_amber_layout(1440.f, 900.f, state);
        std::vector<Hit> gallery_hits;
        auto gallery_artwork = [&](const std::wstring& key) { return view.host().artwork(key); };
        view.renderer().snapshot({}, 1440, 900, state, gallery_artwork, 96.f, &gallery_hits);
        int flanks = 0;
        bool center_square = false;
        for (const auto& hit : gallery_hits) {
            if (hit.command == Command::coverflow_slot) {
                check(hit.rect.x >= showcase.main_panel.x && hit.rect.right() <= showcase.main_panel.right(),
                    "carousel hit targets stay inside the main panel");
                if (hit.index == static_cast<size_t>(state.cf_visual_index()))
                    center_square = std::abs(hit.rect.w - hit.rect.h) < .1f && hit.rect.w >= 380.f;
                else if (hit.rect.w >= 24.f) ++flanks;
            }
            check(hit.command != Command::track_play_pause, "gallery exposes no hidden track targets");
        }
        check(center_square && flanks >= 2 && showcase.track_rows.empty(),
            "gallery presents a grand interactive carousel with large hero artwork");
        State two_albums = state;
        two_albums.albums.resize(2);
        two_albums.cf.pos = two_albums.cf.target = 1.0;
        bool narrow_navigation = true;
        bool portrait_tracks = true;
        for (unsigned narrow_width : {320, 360}) for (unsigned narrow_height : {600, 700}) {
            const auto narrow_gallery = compute_amber_layout(static_cast<float>(narrow_width), static_cast<float>(narrow_height), two_albums);
            std::vector<Hit> narrow_gallery_hits;
            view.renderer().snapshot({}, narrow_width, narrow_height, two_albums, gallery_artwork, 96.f, &narrow_gallery_hits);
            State narrow_detail = two_albums;
            narrow_detail.depth = Depth::tracks;
            narrow_detail.detail_album_index = 1;
            std::vector<Hit> narrow_tracks;
            view.renderer().snapshot({}, narrow_width, narrow_height, narrow_detail, gallery_artwork, 96.f, &narrow_tracks);
            portrait_tracks &= std::none_of(narrow_gallery_hits.begin(), narrow_gallery_hits.end(), [](const Hit& hit) {
                return hit.command == Command::track_play_pause;
            }) && std::count_if(narrow_tracks.begin(), narrow_tracks.end(), [&](const Hit& hit) {
                return hit.command == Command::track_play_pause && hit.rect.h >= narrow_gallery.track_step - 2.f;
            }) >= 3;
            std::vector<Rect> narrow_actions;
            for (Command command : {Command::coverflow_prev, Command::coverflow_next,
                    Command::amber_overview, Command::coverflow_quick_play, Command::amber_tracks}) {
                const auto found = std::find_if(narrow_gallery_hits.begin(), narrow_gallery_hits.end(),
                    [&](const Hit& hit) { return hit.command == command; });
                narrow_navigation &= found != narrow_gallery_hits.end();
                if (found != narrow_gallery_hits.end()) {
                    const auto rect = found->rect;
                    narrow_navigation &= rect.w >= 30.f && rect.h >= 30.f &&
                        rect.y >= narrow_gallery.main_panel.y && rect.bottom() <= narrow_gallery.main_panel.bottom();
                    narrow_actions.push_back(rect);
                }
            }
            for (size_t i = 0; i < narrow_actions.size(); ++i) for (size_t j = i + 1; j < narrow_actions.size(); ++j) {
                const auto a = narrow_actions[i], b = narrow_actions[j];
                narrow_navigation &= !(a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom());
            }
            narrow_navigation &= std::any_of(narrow_gallery_hits.begin(), narrow_gallery_hits.end(),
                [&](const Hit& hit) { return hit.command == Command::coverflow_slot && hit.index == 1 &&
                    std::max(hit.rect.w, hit.rect.h) >= (narrow_height >= 700 ? 150.f : 110.f) &&
                    std::min(hit.rect.w, hit.rect.h) >= 100.f; });
        }
        check(narrow_navigation,
            "Amber narrow gallery keeps its selected cover large and navigation independently clickable");
        check(portrait_tracks, "portrait detail has at least three playable rows and the gallery has none");
        std::vector<Hit> compact_hits;
        view.renderer().snapshot({}, 640, 480, state, gallery_artwork, 96.f, &compact_hits);
        const std::vector<Command> compact_commands{
            Command::dock_cover, Command::prev_track, Command::play_pause, Command::next_track,
            Command::seek_ratio, Command::toggle_lyrics, Command::toggle_queue, Command::toggle_vol_pop};
        check(std::any_of(compact_hits.begin(), compact_hits.end(), [](const Hit& h) {
            return h.command == Command::amber_preferences && h.rect.x < 40.f && h.rect.y > 280.f;
        }) && std::any_of(compact_hits.begin(), compact_hits.end(), [](const Hit& h) {
            return h.command == Command::toggle_sidebar && h.rect.x < 40.f && h.rect.y < 32.f;
        }) && std::any_of(compact_hits.begin(), compact_hits.end(), [](const Hit& h) {
            return h.command == Command::open_search && h.rect.x < 40.f && h.rect.y >= 48.f && h.rect.y < 96.f;
        }) && std::any_of(compact_hits.begin(), compact_hits.end(), [](const Hit& h) {
            return h.command == Command::open_new_playlist && h.rect.x < 40.f && h.rect.y >= 88.f && h.rect.y < 136.f;
        }), "Amber rail stacks library toggle, global search, and create at top while anchoring settings at rail footer");
        std::vector<Rect> dock_controls;
        bool compact_dock_complete = true;
        for (Command command : compact_commands) {
            const auto found = std::find_if(compact_hits.begin(), compact_hits.end(),
                [&](const Hit& hit) { return hit.command == command; });
            compact_dock_complete &= found != compact_hits.end();
            if (found != compact_hits.end()) dock_controls.push_back(found->rect);
        }
        auto overlaps = [](Rect a, Rect b) {
            return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
        };
        bool compact_dock_separated = compact_dock_complete;
        for (size_t i = 0; i < dock_controls.size(); ++i)
            for (size_t j = i + 1; j < dock_controls.size(); ++j)
                compact_dock_separated &= !overlaps(dock_controls[i], dock_controls[j]);
        check(compact_dock_separated,
              "Amber compact dock keeps transport, seeking, volume and utility controls independently clickable");
        const auto resting_layout = compute_amber_layout(640.f, 480.f, state);
        check(std::any_of(compact_hits.begin(), compact_hits.end(), [&](const Hit& hit) {
            return hit.command == Command::amber_order_cycle && resting_layout.dock.contains(hit.rect.cx(), hit.rect.cy());
        }), "Amber bottom bar includes the playback order toggle button");
        check(std::all_of(compact_hits.begin(), compact_hits.end(), [&](const Hit& hit) {
            return !resting_layout.dock.contains(hit.rect.cx(), hit.rect.cy()) ||
                hit.command == Command::none ||
                hit.command == Command::prev_track || hit.command == Command::play_pause ||
                hit.command == Command::next_track || hit.command == Command::seek_ratio ||
                hit.command == Command::dock_cover || hit.command == Command::toggle_fav_now ||
                hit.command == Command::amber_order_cycle ||
                hit.command == Command::toggle_lyrics || hit.command == Command::toggle_queue ||
                hit.command == Command::toggle_vol_pop || hit.command == Command::toggle_time_remaining;
        }), "Amber bottom bar groups song transport waveform and playback utilities");
        state.depth = Depth::albums;
        view.renderer().snapshot({}, 640, 480, state, gallery_artwork, 96.f, &compact_hits);
        const auto compact_layout = compute_amber_layout(640.f, 480.f, state);
        const auto center_hit = std::find_if(compact_hits.begin(), compact_hits.end(), [&](const Hit& h) {
            return h.command == Command::coverflow_slot && h.index == static_cast<size_t>(state.cf_visual_index());
        });
        check(center_hit != compact_hits.end() && center_hit->rect.w >= 96.f &&
              center_hit->rect.y >= compact_layout.main_header.bottom() &&
              center_hit->rect.bottom() < compact_layout.main_panel.bottom() &&
              !overlaps(center_hit->rect, compact_layout.gallery_play) &&
              !overlaps(center_hit->rect, compact_layout.track_toggle),
              "Amber compact gallery keeps large artwork and its actions independently clickable");
        state.playlists.resize(8);
        const AmberLayout amber_layout = compute_amber_layout(1440.f, 900.f, state);
        check(amber_layout.playlist_rows.h >= amber_layout.playlist_step * 8.f,
              "Amber sidebar fits eight complete playlist rows before scrolling");
        state.playlists.resize(26, state.playlists.front());
        state.depth = Depth::tracks;
        const auto gallery_index = static_cast<size_t>(state.cf_visual_index());
        state.albums[gallery_index].tracks.resize(40, state.albums[gallery_index].tracks.front());
        state.playlist_scroll = state.detail_scroll = 0.f;
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        const float dpi_scale = GetDpiForWindow(hwnd) / 96.f;
        const auto scrolling = compute_amber_layout(bounds.right / dpi_scale, bounds.bottom / dpi_scale, state);
        view.render_now();
        auto drag_to_end = [&](Rect bar, float maximum, float position, float viewport_height) {
            const Rect thumb = compute_scrollbar_thumb(bar, position, maximum, viewport_height);
            const auto point = [&](float y) { return MAKELPARAM(static_cast<SHORT>(bar.cx() * dpi_scale), static_cast<SHORT>(y * dpi_scale)); };
            SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point(thumb.cy()));
            SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, point(bar.bottom()));
            SendMessageW(hwnd, WM_LBUTTONUP, 0, point(bar.bottom()));
        };
        const float library_max = state.playlists.size() * scrolling.playlist_step - scrolling.playlist_rows.h;
        drag_to_end(scrolling.playlist_scrollbar, library_max, state.playlist_scroll, scrolling.playlist_rows.h);
        check(state.playlist_scroll >= library_max - 1.f && state.detail_scroll == 0.f,
              "Amber library scrollbar reaches the last playlist without moving the tracklist");
        view.render_now();
        const float tracks_max = compute_detail_max_scroll(state, scrolling);
        drag_to_end(scrolling.track_scrollbar, tracks_max, state.detail_scroll, scrolling.track_rows.h);
        check(state.detail_scroll >= tracks_max - 1.f && state.playlist_scroll >= library_max - 1.f,
              "Amber track scrollbar reaches the final track independently of the library");
        state.detail_scroll = 0.f;
        state.focus_track(1);
        view.render_now();
        const auto bar = scrolling.track_scrollbar;
        const auto thumb = compute_scrollbar_thumb(bar, 0.f, tracks_max, scrolling.track_rows.h);
        const auto bar_point = [&](float y) {
            return MAKELPARAM(static_cast<SHORT>((bar.x + 2.f) * dpi_scale), static_cast<SHORT>(y * dpi_scale));
        };
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, bar_point(thumb.cy()));
        check(state.active_scrollbar == ScrollTarget::detail && state.detail_scroll < 1.f,
              "the full track gutter grabs the thumb without jumping");
        SendMessageW(hwnd, WM_LBUTTONUP, 0, bar_point(bar.bottom()));
        check(state.active_scrollbar == ScrollTarget::none && state.detail_scroll >= tracks_max - 1.f &&
              state.track_row_selected(1), "the track thumb uses the release position and preserves selection");
        POINT track_wheel{static_cast<LONG>(bar.cx() * dpi_scale), static_cast<LONG>(bar.cy() * dpi_scale)};
        ClientToScreen(hwnd, &track_wheel);
        state.detail_scroll = tracks_max + 100.f;
        SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(track_wheel.x, track_wheel.y));
        const float scroll_after_tick = (view.step(1.0 / 60.0), state.detail_scroll);
        check(scroll_after_tick < tracks_max && scroll_after_tick > tracks_max - 92.f,
              "dashboard wheel scrolling eases smoothly with damped interpolation");
        for (int s = 0; s < 45; ++s) view.step(1.0 / 60.0);
        check(std::abs(state.detail_scroll - (tracks_max - 92.f)) < 0.5f && state.playlist_scroll >= library_max - 1.f &&
              state.track_row_selected(1), "the wheel works over the scrollbar and clamps a stale track position first");
        state.detail_scroll = tracks_max;
        state.creating_playlist = true;
        state.playlist_scroll = 0.f;
        const auto editing = compute_amber_layout(bounds.right / dpi_scale, bounds.bottom / dpi_scale, state);
        view.render_now();
        const float editing_max = state.playlists.size() * editing.playlist_step - editing.playlist_rows.h;
        drag_to_end(editing.playlist_scrollbar, editing_max, state.playlist_scroll, editing.playlist_rows.h);
        check(editing.playlist_create.bottom() < editing.playlist_rows.y &&
              state.playlist_scroll >= editing_max - 1.f && state.detail_scroll >= tracks_max - 1.f,
              "Amber library scrollbar reaches the last playlist while the new-playlist editor is open");
        std::vector<Hit> editing_hits;
        view.renderer().snapshot({}, bounds.right, bounds.bottom, state, gallery_artwork, dpi_scale * 96.f, &editing_hits);
        check(std::any_of(editing_hits.begin(), editing_hits.end(), [](const Hit& hit) {
                  return hit.command == Command::commit_new_playlist;
              }) && std::all_of(editing_hits.begin(), editing_hits.end(), [&](const Hit& hit) {
                  return hit.command != Command::select_playlist || hit.rect.y >= editing.playlist_rows.y;
              }), "Amber new-playlist editor stays clickable and clear of scrolled playlist rows");
        state.creating_playlist = false;
        auto& tracks_album = state.albums[gallery_index];
        for (size_t i = 0; i < tracks_album.tracks.size(); ++i) tracks_album.tracks[i].disc = static_cast<unsigned>(i / 2 + 1);
        tracks_album.invalidate_track_layout();
        state.focus_track(0);
        state.detail_scroll = 0.f;
        view.render_now();
        SendMessageW(hwnd, WM_KEYDOWN, VK_NEXT, 0);
        const size_t selected = static_cast<size_t>(state.focused_track_index);
        const float first_top = amber_detail_track_y(tracks_album, 0, scrolling.track_step);
        const float page_limit = first_top + scrolling.track_rows.h;
        check(selected > 0 && selected + 1 < tracks_album.tracks.size() &&
              amber_detail_track_y(tracks_album, selected, scrolling.track_step) <= page_limit &&
              amber_detail_track_y(tracks_album, selected + 1, scrolling.track_step) > page_limit,
              "Page Down counts the disc headers when finding the next page of tracks");
        SendMessageW(hwnd, WM_KEYDOWN, VK_PRIOR, 0);
        check(state.focused_track_index == 0, "Page Up returns to the previous page of a multi-disc album");
        state = std::move(saved);
    }

    {
        NativeView view(make_preview_host());
        HWND hwnd = view.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(hwnd, SW_HIDE);
        view.state().system_reduced_motion = false;
        view.state().reduced_motion = false;
        State saved = view.state();
        State& state = view.state();
        state.amber_dashboard = true;
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::grid;
        state.albums.resize(40, state.albums.front());
        auto artwork = [&](const std::wstring& key) { return view.host().artwork(key); };
        auto inside = [](Rect rect, Rect bounds) {
            return !rect.empty() && rect.x >= bounds.x && rect.y >= bounds.y &&
                rect.right() <= bounds.right() + .01f && rect.bottom() <= bounds.bottom() + .01f;
        };
        const AmberLayout grid = compute_amber_layout(1000.f, 700.f, state);
        state.grid_scroll = amber_overview_max_scroll(grid, state.albums.size());
        std::vector<Hit> hits;
        view.renderer().snapshot({}, 1000, 700, state, artwork, 96.f, &hits);
        bool last_album = false, grid_clipped = true;
        for (const Hit& hit : hits) if (hit.command == Command::grid_card) {
            last_album |= hit.index == state.albums.size() - 1;
            grid_clipped &= inside(hit.rect, grid.overview);
        }
        check(last_album && grid_clipped, "Amber overview scroll reaches the final album with visible hit regions");

        state.queue_open = false;
        const AmberLayout compact = compute_amber_layout(640.f, 480.f, state);
        view.renderer().snapshot({}, 640, 480, state, artwork, 96.f, &hits);
        const bool has_queue_button = std::any_of(hits.begin(), hits.end(), [&](const Hit& hit) {
            return hit.command == Command::toggle_queue && compact.dock.contains(hit.rect.cx(), hit.rect.cy());
        });
        const bool has_lyrics_toggle = std::any_of(hits.begin(), hits.end(), [&](const Hit& hit) {
            return hit.command == Command::toggle_lyrics && compact.dock.contains(hit.rect.cx(), hit.rect.cy());
        });
        const bool no_dock_theme = std::none_of(hits.begin(), hits.end(), [&](const Hit& hit) {
            return hit.command == Command::cycle_theme && compact.dock.contains(hit.rect.cx(), hit.rect.cy());
        });
        check(has_queue_button && has_lyrics_toggle && no_dock_theme,
              "Amber minimalist compact dock exposes lyrics toggle and queue without redundant theme button");
        state.playback.order_index = 0;
        view.invoke(Command::amber_order_cycle);
        check(state.playback.order_index == 1, "amber_order_cycle cycles sequential to repeat playlist");
        view.invoke(Command::amber_order_cycle);
        check(state.playback.order_index == 2, "amber_order_cycle cycles repeat playlist to repeat single track");
        view.invoke(Command::amber_order_cycle);
        check(state.playback.order_index == 4, "amber_order_cycle cycles repeat single track to shuffle");
        view.invoke(Command::amber_order_cycle);
        check(state.playback.order_index == 0, "amber_order_cycle cycles shuffle back to sequential");

        // Auto-updating Favorites list: toggling favorite on playing track updates favorite_list immediately
        const size_t fav_before = state.favorite_list.size();
        const bool was_fav = state.playback.favorite;
        view.invoke(Command::toggle_fav_now);
        const bool fav_updated_once = state.playback.favorite != was_fav &&
            state.favorite_list.size() == (was_fav ? fav_before - 1 : fav_before + 1);
        view.invoke(Command::toggle_fav_now);
        const bool fav_restored = state.playback.favorite == was_fav && state.favorite_list.size() == fav_before;
        check(fav_updated_once && fav_restored,
              "toggling favorite immediately auto-updates the Favorites list");
        view.invoke(Command::toggle_favorites_view);
        std::vector<Hit> fav_hits;
        view.renderer().snapshot({}, 1440, 900, state, artwork, 96.f, &fav_hits);
        const bool has_fav_rows = state.favorites_view &&
            std::any_of(fav_hits.begin(), fav_hits.end(), [](const Hit& h) { return h.command == Command::fav_track_play; }) &&
            std::any_of(fav_hits.begin(), fav_hits.end(), [](const Hit& h) { return h.command == Command::fav_track_unfav; });
        view.invoke(Command::toggle_favorites_view);
        check(has_fav_rows && !state.favorites_view,
              "Favorites view renders playable and unfavorite-able tracks and toggles cleanly");

        RECT client{};
        GetClientRect(hwnd, &client);
        const float scale = GetDpiForWindow(hwnd) / 96.f;
        const float width = client.right / scale, height = client.bottom / scale;
        auto wheel = [&](Rect rect, int delta) {
            POINT point{static_cast<LONG>(rect.cx() * scale), static_cast<LONG>(rect.cy() * scale)};
            ClientToScreen(hwnd, &point);
            SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(delta)), MAKELPARAM(point.x, point.y));
        };
        state.queue_open = false;
        state.grid_scroll = 0.f;
        auto click = [&](Rect rect) {
            const LPARAM point = MAKELPARAM(static_cast<SHORT>(rect.cx() * scale), static_cast<SHORT>(rect.cy() * scale));
            view.render_now();
            SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(hwnd, WM_LBUTTONUP, 0, point);
        };
        click(compute_amber_layout(width, height, state).dock_volume);
        check(state.vol_open && !state.queue_open, "Amber volume button opens its own adjustment popup");
        auto volume_layout = compute_amber_layout(width, height, state);
        const float volume_before = state.playback.volume;
        wheel(volume_layout.volume_popup, -120);
        check(state.playback.volume < volume_before && state.grid_scroll == 0.f,
            "volume popup wheel changes volume without scrolling covered albums");
        const int track_before_volume_key = state.focused_track_index;
        const float volume_before_key = state.playback.volume;
        SendMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0);
        check(std::abs(state.playback.volume - volume_before_key + .05f) < .01f &&
            state.focused_track_index == track_before_volume_key && state.vol_open,
            "volume popup arrow keys adjust the level without navigating background content");
        SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!state.vol_open, "Escape dismisses the volume popup");
        click(volume_layout.dock_volume);
        const bool mute_before = state.playback.muted;
        click(volume_layout.volume_mute);
        check(state.playback.muted != mute_before && state.vol_open, "popup mute keeps the volume controls open");
        click(volume_layout.dock_volume_slider);
        check(std::abs(state.playback.volume - .5f) < .02f && state.vol_open,
            "volume slider updates the selected level without closing the popup");
        click(volume_layout.dock_play);
        check(!state.vol_open, "using a playback control dismisses the volume popup");
        state.playback.duration = 300.0;
        const auto playback_layout = compute_amber_layout(width, height, state);
        click(playback_layout.scrubber);
        check(std::abs(state.playback.elapsed - 150.0) < 1.0 && !state.scrubbing,
            "the centered progress track seeks accurately and releases capture");
        state.amber_focus_lyrics = true;
        state.lyrics_synced = true;
        state.lyrics.clear();
        for (int i = 0; i < 30; ++i) state.lyrics.push_back({i * 10.0, L"A long lyric line that wraps within the panel", L"一段用于检查换行和裁切的双语歌词"});
        state.playback.elapsed = 150.0;
        state.playback.duration = 300.0;
        state.user_lyric_offset = 3.0;
        state.lyrics_scroll = 0.f;
        view.renderer().snapshot({}, 640, 480, state, artwork, 96.f, &hits);
        const AmberLayout focused = compute_amber_layout(640.f, 480.f, state);
        bool lyric_clipped = true, active_offset = false, hidden_targets = false;
        for (const Hit& hit : hits) {
            if (hit.command == Command::lyric_seek) {
                lyric_clipped &= inside(hit.rect, focused.lyrics_stage);
                active_offset |= hit.index == 14 && hit.z == 35;
            }
            hidden_targets |= hit.command == Command::select_playlist || hit.command == Command::grid_card ||
                hit.command == Command::track_play_pause || hit.command == Command::amber_overview;
        }
        check(lyric_clipped && active_offset && !hidden_targets,
              "Amber focused lyrics honor timing offsets and exclude clipped or hidden controls");
        const AmberLayout focused_window = compute_amber_layout(width, height, state);
        wheel(focused_window.lyrics_stage, 120);
        check(state.lyrics_scroll < 0.f, "Amber lyrics can scroll back before the current line");
        const float manual_scroll = state.lyrics_scroll;
        view.step(.1);
        check(state.lyrics_scroll == manual_scroll, "Amber manual lyric scrolling holds position before following playback");
        state.queue_open = true;
        state.selected_queue_index = -1;
        SendMessageW(hwnd, WM_KEYDOWN, VK_END, 0);
        check(state.selected_queue_index == static_cast<int>(state.queue.size()) - 1,
              "Amber queue keyboard navigation works above focused lyrics");
        SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!state.queue_open && state.amber_focus_lyrics,
              "Amber Escape closes the queue before leaving focused lyrics");
        state.album_mode = AlbumMode::coverflow;
        const double album_position = state.cf.target;
        const double elapsed = state.playback.elapsed;
        SendMessageW(hwnd, WM_KEYDOWN, VK_LEFT, 0);
        check(state.cf.target == album_position && std::abs(state.playback.elapsed - (elapsed - 5.0)) < .01,
              "Amber focused lyric arrows seek playback without navigating hidden albums");
        state.lyrics_synced = false;
        state.lyrics_scroll = 0.f;
        view.renderer().snapshot({}, 640, 480, state, artwork, 96.f, &hits);
        check(std::none_of(hits.begin(), hits.end(), [](const Hit& hit) { return hit.command == Command::lyric_seek; }),
              "Amber untimed lyrics do not expose seek actions");
        state.amber_focus_lyrics = false;
        state.depth = Depth::tracks;
        state.detail_album_index = 0;
        state.albums[0].tracks.resize(40, state.albums[0].tracks.front());
        state.focused_track_index = -1;
        state.focus_command = Command::none;
        SendMessageW(hwnd, WM_KEYDOWN, VK_END, 0);
        check(state.focused_track_index == 39 && state.detail_scroll > 0.f,
              "Amber album view keyboard navigation reveals the selected track");
        SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        view.invoke(Command::toggle_lyrics);
        check(state.amber_focus_lyrics, "Amber compact lyric button opens the focused lyric view");
        view.invoke(Command::toggle_lyrics);
        check(!state.amber_focus_lyrics, "Amber compact lyric button returns to album browsing");
        view.invoke(Command::open_new_playlist);
        check(state.creating_playlist && state.drawer_open,
              "Amber narrow playlist editor opens inside the visible library drawer below 720px");
        view.invoke(Command::cancel_new_playlist);
        state.drawer_open = false;
        SetWindowPos(hwnd, nullptr, 0, 0, 760, 480, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        view.invoke(Command::open_new_playlist);
        check(state.creating_playlist && !state.drawer_open,
              "Amber expanded-sidebar playlist editor opens without an invisible drawer intercepting clicks");
        view.invoke(Command::cancel_new_playlist);
        SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::coverflow;
        state.cf.pos = state.cf.target = 3.0;
        state.detail_album_index = 0;
        view.invoke(Command::amber_gallery);
        check(state.cf_visual_index() == 3, "Amber selected gallery tab preserves the browsed album");
        view.invoke(Command::amber_album);
        state.detail_scroll = 43.f;
        state.focused_track_index = 2;
        view.invoke(Command::amber_album);
        check(state.depth == Depth::tracks && state.detail_album_index == 3,
              "Amber album tab consistently shows details of the browsed album");
        check(state.detail_scroll == 43.f && state.focused_track_index == 2,
            "selecting the active track tab preserves its scroll and selection");
        view.invoke(Command::amber_overview);
        state.grid_scroll = 76.f;
        view.invoke(Command::amber_overview);
        check(state.grid_scroll == 76.f, "selecting the active album wall preserves its scroll position");
        view.invoke(Command::amber_gallery);
        view.invoke(Command::coverflow_quick_play);
        check(state.depth == Depth::albums &&
              state.playback.album_key == state.albums[3].key,
              "Amber gallery play action plays the selected album without leaving the gallery");

        SetWindowPos(hwnd, nullptr, 0, 0, 360, 700, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        view.invoke(Command::toggle_sidebar);
        const auto expanded = compute_amber_layout(360.f, 700.f, state);
        view.renderer().snapshot({}, 360, 700, state, artwork, 96.f, &hits);
        const bool library_actions = std::any_of(hits.begin(), hits.end(), [](const Hit& h) {
            return h.command == Command::open_new_playlist;
        });
        const bool covered_hits = std::any_of(hits.begin(), hits.end(), [](const Hit& h) {
            return h.command == Command::coverflow_slot || h.command == Command::amber_gallery;
        });
        check(state.drawer_open && !expanded.rail && expanded.playlist_rows.w > 250.f && library_actions && !covered_hits,
              "Amber narrow library expands to readable names and excludes hidden album controls");
        view.render_now();
        RECT narrow_client{};
        GetClientRect(hwnd, &narrow_client);
        const auto narrow_layout = compute_amber_layout(narrow_client.right / scale, narrow_client.bottom / scale, state);
        const LPARAM play_point = MAKELPARAM(static_cast<SHORT>(narrow_layout.dock_play.cx() * scale),
                                             static_cast<SHORT>(narrow_layout.dock_play.cy() * scale));
        const bool was_paused = state.playback.paused;
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, play_point);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, play_point);
        check(state.drawer_open && state.playback.paused != was_paused,
              "Amber expanded library keeps dock playback controls directly clickable");
        click(narrow_layout.dock_volume);
        const auto narrow_volume = compute_amber_layout(narrow_client.right / scale, narrow_client.bottom / scale, state);
        const bool muted_before_context = state.playback.muted;
        const auto playlist_before_context = state.active_playlist_id;
        auto right_click_volume = [&] {
            const UINT_PTR menu_timeout = SetTimer(nullptr, 0, 100, [](HWND, UINT, UINT_PTR id, DWORD) {
                KillTimer(nullptr, id);
                EndMenu();
            });
            view.render_now();
            const auto current_volume = compute_amber_layout(narrow_client.right / scale, narrow_client.bottom / scale, state);
            SendMessageW(hwnd, WM_RBUTTONUP, 0, MAKELPARAM(static_cast<SHORT>(current_volume.volume_mute.cx() * scale),
                static_cast<SHORT>(current_volume.volume_mute.cy() * scale)));
            KillTimer(nullptr, menu_timeout);
        };
        right_click_volume();
        check(state.playback.muted != muted_before_context && state.vol_open && state.active_playlist_id == playlist_before_context,
            "volume popup right click stays above the expanded playlist drawer");
        state.amber_focus_lyrics = true;
        right_click_volume();
        check(state.playback.muted == muted_before_context && state.vol_open && state.amber_focus_lyrics,
            "volume popup right click stays above focused lyrics");
        state.amber_focus_lyrics = false;
        view.invoke(Command::close_popovers);
        state.album_mode = AlbumMode::grid;
        state.grid_scroll = state.playlist_scroll = 0.f;
        wheel(expanded.playlist_rows, -120);
        view.step(0.04);
        check(state.playlist_scroll > 0.f && state.grid_scroll == 0.f,
              "Amber expanded library receives scrolling ahead of the covered album grid");
        const int focused_before = state.focused_track_index;
        SendMessageW(hwnd, WM_KEYDOWN, VK_END, 0);
        check(state.playlist_scroll > 100.f && state.focused_track_index == focused_before,
              "Amber expanded library keyboard scrolling leaves covered tracks untouched");
        SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!state.drawer_open, "Amber Escape returns from the narrow library to album browsing");
        view.invoke(Command::open_new_playlist);
        check(state.drawer_open && state.creating_playlist,
              "Amber narrow playlist creation opens the visible library editor");
        view.invoke(Command::cancel_new_playlist);
        state.drawer_open = false;
        state.albums.clear();
        state.album_mode = AlbumMode::grid;
        view.renderer().snapshot({}, 640, 480, state, artwork, 96.f, &hits);
        check(std::any_of(hits.begin(), hits.end(), [](const Hit& h) { return h.command == Command::browse_add_files; }),
              "Amber empty overview provides a direct action to add music");
        state = std::move(saved);
    }

    {
        NativeView album_mgmt(make_preview_host());
        HWND window = album_mgmt.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(window, SW_HIDE);
        State& state = album_mgmt.state();
        state.amber_dashboard = true;
        auto artwork = [&](const std::wstring& key) { return album_mgmt.host().artwork(key); };
        const size_t initial_count = state.albums.size();
        check(initial_count >= 3, "preview playlist starts with multiple albums for delete verification");

        // Album wall should show playlist title cleanly without duplicating a left back pill
        state.album_mode = AlbumMode::grid;
        state.depth = Depth::albums;
        std::vector<Hit> wall_hits;
        album_mgmt.renderer().snapshot({}, 1440, 900, state, artwork, 96.f, &wall_hits);
        const AmberLayout wall_layout = compute_amber_layout(1440.f, 900.f, state);
        const bool no_wall_back_pill = std::none_of(wall_hits.begin(), wall_hits.end(), [&](const Hit& h) {
            return h.command == Command::amber_gallery && wall_layout.stage_back.contains(h.rect.cx(), h.rect.cy());
        });
        check(no_wall_back_pill, "Album Wall top-left shows playlist title without a duplicate back pill");

        // Album detail exposes delete_album hit target and deletes active album cleanly back to albums view
        album_mgmt.invoke(Command::grid_card, 1);
        check(state.depth == Depth::tracks && state.detail_album_index == 1, "opens target album detail before deleting");
        const std::wstring deleted_key = state.albums[1].key;
        std::vector<Hit> detail_hits;
        album_mgmt.renderer().snapshot({}, 1440, 900, state, artwork, 96.f, &detail_hits);
        check(std::any_of(detail_hits.begin(), detail_hits.end(), [](const Hit& h) {
            return h.command == Command::delete_album;
        }), "Album Detail renders a direct delete_album button");
        album_mgmt.invoke(Command::delete_album, 1);
        const bool key_removed = std::none_of(state.albums.begin(), state.albums.end(), [&](const Album& a) {
            return a.key == deleted_key;
        });
        check(state.albums.size() == initial_count - 1 && key_removed && state.depth == Depth::albums,
              "deleting the open album removes it from the playlist and returns to album browsing");

        // Browsing a sleeve does not select it for removal.
        state.album_mode = AlbumMode::coverflow;
        state.cf.pos = state.cf.target = 0.0;
        const std::wstring first_key = state.albums[0].key;
        SendMessageW(window, WM_KEYDOWN, VK_DELETE, 0);
        check(state.albums.size() == initial_count - 1 && state.albums.front().key == first_key,
              "Delete in CoverFlow leaves the centered album in the playlist");

        // Deleting all remaining albums transitions cleanly to empty state without out-of-bounds indices
        while (!state.albums.empty()) {
            album_mgmt.invoke(Command::delete_album, state.albums.size() - 1);
        }
        check(state.albums.empty() && state.depth == Depth::albums && state.detail_album_index == 0 && state.cf.pos == 0.0,
              "deleting the last album leaves playlist state cleanly empty");
    }

    {
        // Track deletion, playlist drag reorder & locate playing playlist in Amber dashboard
        NativeView pl_ops(make_preview_host());
        HWND window = pl_ops.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(window, SW_HIDE);
        State& state = pl_ops.state();
        state.amber_dashboard = true;
        auto artwork = [&](const std::wstring& key) { return pl_ops.host().artwork(key); };

        // 1. Delete single track via VK_DELETE when track focused; deleting final track removes album
        pl_ops.invoke(Command::grid_card, 0);
        check(state.depth == Depth::tracks && state.detail_album_index == 0, "enters album detail for track deletion");
        const size_t track_count_before = state.albums[0].tracks.size();
        const std::string removed_track_id = state.albums[0].tracks[0].id;
        const std::string next_track_id = state.albums[0].tracks[1].id;
        SendMessageW(window, WM_KEYDOWN, VK_DELETE, 0);
        check(state.albums[0].tracks.size() == track_count_before && state.depth == Depth::tracks,
              "Delete in an album without a selected track leaves the whole album intact");
        state.focused_track_index = 0;
        SendMessageW(window, WM_KEYDOWN, VK_DELETE, 0);
        check(state.albums[0].tracks.size() == track_count_before - 1 &&
              std::none_of(state.albums[0].tracks.begin(), state.albums[0].tracks.end(), [&](const Track& t) {
                  return t.id == removed_track_id;
              }),
              "Delete key with focused track removes that single track from the album");
        pl_ops.invoke(Command::track_play, 0);
        check(state.playback.track_id == next_track_id, "the first remaining row plays its original media after a removal");
        pl_ops.invoke(Command::select_playlist, 1);
        pl_ops.invoke(Command::select_playlist, 0);
        pl_ops.invoke(Command::grid_card, 0);
        check(state.albums[0].tracks.size() == track_count_before - 1 && state.albums[0].tracks.front().id == next_track_id &&
              !state.can_undo_removal(), "returning to the playlist preserves the track removal and dismisses its old undo action");
        const size_t album_count_before_empty = state.albums.size();
        while (state.depth == Depth::tracks && !state.albums.empty() && state.detail_album_index < state.albums.size()) {
            pl_ops.invoke(Command::delete_track, 0);
        }
        check(state.depth == Depth::albums && state.albums.size() == album_count_before_empty - 1,
              "deleting the final track of an album removes the empty album and returns to albums view");

        // 2. Playlist drag reorder via mouse events in Amber dashboard
        pl_ops.renderer().snapshot({}, 1440, 900, state, artwork);
        pl_ops.render_now();
        RECT client{};
        GetClientRect(window, &client);
        const float scale = GetDpiForWindow(window) / 96.f;
        const AmberLayout dash = compute_amber_layout(client.right / scale, client.bottom / scale, state);
        const std::string pl0_id = state.playlists[0].id;
        const std::string pl1_id = state.playlists[1].id;
        const float row0_x = dash.playlist_rows.cx();
        const float row0_y = dash.playlist_rows.y + dash.playlist_step * 0.5f;
        const float row2_y = dash.playlist_rows.y + dash.playlist_step * 2.1f;
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(static_cast<SHORT>(row0_x * scale), static_cast<SHORT>(row0_y * scale)));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(static_cast<SHORT>(row0_x * scale), static_cast<SHORT>(row2_y * scale)));
        check(state.drag_pl_index == 0 && state.drag_pl_insert >= 2, "dragging a playlist row activates visual drag-reorder state");
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(static_cast<SHORT>(row0_x * scale), static_cast<SHORT>(row2_y * scale)));
        check(state.drag_pl_index == -1 && state.playlists[0].id == pl1_id && state.playlists[1].id == pl0_id,
              "releasing playlist drag reorders playlists in Amber dashboard");

        // 3. Unified bottom-right locate button switches back and reveals playing playlist row without duplicating a sidebar button
        std::vector<Hit> sidebar_hits;
        pl_ops.renderer().snapshot({}, 1440, 900, state, artwork, 96.f, &sidebar_hits);
        check(std::none_of(sidebar_hits.begin(), sidebar_hits.end(), [](const Hit& h) {
            return h.command == Command::locate_playing_playlist;
        }) && std::any_of(sidebar_hits.begin(), sidebar_hits.end(), [](const Hit& h) {
            return h.command == Command::locate_now_playing;
        }), "unified bottom-right locate button replaces the redundant sidebar playlist locate button");
        const size_t last_pl = state.playlists.size() - 1;
        pl_ops.invoke(Command::select_playlist, last_pl);
        state.playlist_scroll = 9999.f;
        pl_ops.invoke(Command::locate_now_playing);
        const float playing_top = static_cast<float>(state.playlist_index) * dash.playlist_step;
        check(state.playlists[state.playlist_index].is_playing &&
              playing_top >= state.playlist_scroll &&
              playing_top + dash.playlist_step <= state.playlist_scroll + dash.playlist_rows.h,
              "locate_now_playing switches to the playing playlist and scrolls it into view");

        // 4. Undo & redo restore deleted album cleanly
        const size_t albums_before_undo_test = state.albums.size();
        const std::wstring undo_key = state.albums[0].key;
        pl_ops.invoke(Command::delete_album, 0);
        check(state.albums.size() == albums_before_undo_test - 1, "deletes album prior to undo check");
        std::vector<Hit> notice_hits;
        pl_ops.renderer().snapshot({}, client.right, client.bottom, state, artwork, scale * 96.f, &notice_hits);
        const auto undo = std::find_if(notice_hits.begin(), notice_hits.end(), [](const Hit& hit) {
            return hit.command == Command::undo_removal;
        });
        check(undo != notice_hits.end(), "successful removal exposes an undo action on its notice");
        pl_ops.render_now();
        const auto undo_point = MAKELPARAM(static_cast<SHORT>(undo->rect.cx() * scale), static_cast<SHORT>(undo->rect.cy() * scale));
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, undo_point);
        SendMessageW(window, WM_LBUTTONUP, 0, undo_point);
        check(state.albums.size() == albums_before_undo_test && state.albums[0].key == undo_key,
              "clicking Undo on the removal notice restores the album to its original position");
        pl_ops.invoke(Command::redo_playlist);
        check(state.albums.size() == albums_before_undo_test - 1,
              "redo_playlist reapplies the undone album removal");
        pl_ops.invoke(Command::undo_playlist);

        // 5. Album Wall keyboard scrolling and protection against deleting a hovered card
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::grid;
        state.grid_scroll = 0.f;
        SendMessageW(window, WM_KEYDOWN, VK_END, 0);
        const float wall_max = amber_overview_max_scroll(compute_amber_layout(client.right / scale, client.bottom / scale, state), state.albums.size());
        check(wall_max <= 0.f || std::abs(state.grid_scroll - wall_max) < 1.f,
              "End key scrolls Album Wall to the bottom");
        SendMessageW(window, WM_KEYDOWN, VK_HOME, 0);
        check(state.grid_scroll == 0.f, "Home key returns Album Wall to the top");
        const size_t wall_before_del = state.albums.size();
        state.hover_command = Command::grid_card;
        state.hover_index = 0;
        SendMessageW(window, WM_KEYDOWN, VK_DELETE, 0);
        check(state.albums.size() == wall_before_del,
              "Delete in Album Wall leaves a merely hovered album in the playlist");

        // 6. Double-clicking another playlist row immediately plays that playlist
        const size_t target_pl_idx = state.playlists[0].is_playing ? 1 : 0;
        state.playlist_scroll = 0.f;
        pl_ops.render_now();
        const float target_y = dash.playlist_rows.y + (static_cast<float>(target_pl_idx) + 0.5f) * dash.playlist_step;
        SendMessageW(window, WM_LBUTTONDBLCLK, MK_LBUTTON,
            MAKELPARAM(static_cast<SHORT>(dash.playlist_rows.cx() * scale), static_cast<SHORT>(target_y * scale)));
        check(state.playlists[target_pl_idx].is_playing,
              "double-clicking a playlist row starts playing that playlist");
    }

    {
        NativeView browsing(make_preview_host());
        HWND window = browsing.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(window, SW_HIDE);
        State& state = browsing.state();
        state.system_reduced_motion = false;
        state.reduced_motion = false;
        state.amber_dashboard = true;
        state.album_mode = AlbumMode::grid;
        state.grid_scroll = 37.f;
        const auto playing = state.playback.track_id;
        browsing.invoke(Command::grid_card, 2);
        check(state.depth == Depth::tracks && state.detail_album_index == 2 && state.playback.track_id == playing,
              "opening an Amber album shows its tracks without starting playback");
        SendMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
        check(state.depth == Depth::albums && state.album_mode == AlbumMode::grid && state.grid_scroll == 37.f,
              "Amber back restores the album wall and its scroll position");
        browsing.invoke(Command::amber_gallery);
        browsing.invoke(Command::amber_select_album, 3);
        for (int i = 0; i < 100; ++i) browsing.step(.04);
        check(state.cf_visual_index() == 3 && state.depth == Depth::albums && state.playback.track_id == playing,
              "album thumbnails only browse and remain selected during playback");
        browsing.invoke(Command::amber_tracks);
        browsing.renderer().snapshot({}, 1440, 900, state, {});
        browsing.render_now();
        RECT bounds{};
        GetClientRect(window, &bounds);
        const float scale = GetDpiForWindow(window) / 96.f;
        auto layout = compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state);
        const auto mouse = [&](UINT message, float x, float y) {
            SendMessageW(window, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON,
                MAKELPARAM(static_cast<SHORT>(x * scale), static_cast<SHORT>(y * scale)));
        };
        const float x = layout.track_rows.x + 100.f;
        const float y = layout.track_rows.y + layout.track_step + 20.f;
        mouse(WM_LBUTTONDBLCLK, x, y);
        check(state.playback.track_id == playing,
              "the second click of opening an album cannot play a newly revealed track underneath");
        browsing.invoke(Command::toggle_vol_pop);
        browsing.render_now();
        mouse(WM_LBUTTONDOWN, layout.track_rows.x + 16.f, y);
        mouse(WM_LBUTTONUP, layout.track_rows.x + 16.f, y);
        mouse(WM_LBUTTONDBLCLK, layout.track_rows.x + 16.f, y);
        check(!state.vol_open && state.playback.track_id == playing,
            "dismissing a popover over a track does not play it even when double-clicked");
        browsing.render_now();
        mouse(WM_LBUTTONDOWN, layout.dock_play.cx(), layout.dock_play.cy());
        check(state.press_command == Command::play_pause, "play control enters its pressed state on mouse down");
        ReleaseCapture();
        check(state.press_command == Command::none, "losing mouse capture clears the pressed control");
        mouse(WM_LBUTTONDOWN, x, y);
        mouse(WM_LBUTTONUP, x, y);
        if (state.focused_track_index != 1 || state.playback.track_id != playing)
            std::cerr << "Track click selected " << state.focused_track_index << " depth " << static_cast<int>(state.depth)
                << " old " << playing << " new " << state.playback.track_id << " point " << x << "," << y
                << " scroll " << state.detail_scroll << "\n";
        check(state.focused_track_index == 1 && state.playback.track_id == playing,
              "single-clicking a track selects it without interrupting playback");
        mouse(WM_LBUTTONDBLCLK, x, y);
        check(state.playback.track_id == state.albums[3].tracks[1].id,
              "double-clicking the selected track plays that track");
        state.playback.elapsed = 11.0;
        mouse(WM_LBUTTONDBLCLK, x, y);
        SendMessageW(window, WM_KEYDOWN, VK_RETURN, 0);
        check(state.playback.playing && !state.playback.paused && state.playback.elapsed == 11.0,
              "double click and Enter keep the same playing track at its current position");
        mouse(WM_LBUTTONDOWN, layout.track_rows.x + 16.f, y);
        mouse(WM_LBUTTONUP, layout.track_rows.x + 16.f, y);
        check(state.playback.paused, "the row playback button pauses the current track");
        SendMessageW(window, WM_KEYDOWN, VK_RETURN, 0);
        check(!state.playback.paused && state.playback.elapsed == 11.0, "Enter resumes the paused row in place");
        const auto album_index = state.detail_album_index;
        POINT point{static_cast<LONG>(layout.main_header.cx() * scale), static_cast<LONG>(layout.main_header.cy() * scale)};
        ClientToScreen(window, &point);
        SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-120)), MAKELPARAM(point.x, point.y));
        check(state.detail_album_index == album_index,
              "wheeling over the page heading does not change the browsed album");
        browsing.invoke(Command::toggle_lyrics);
        check(state.amber_focus_lyrics, "Amber lyric button opens the same focus view in wide windows");
        browsing.invoke(Command::toggle_lyrics);
        check(!state.amber_focus_lyrics && state.detail_album_index == album_index && state.depth == Depth::tracks,
              "leaving focused lyrics restores the exact album browsing context");
        state.amber_lyric_browse_until = state.visual_time + 6.0;
        state.lyrics_scroll = -80.f;
        browsing.invoke(Command::lyric_follow);
        check(state.amber_lyric_browse_until == 0.0 && state.lyrics_scroll == 0.f,
              "return to current lyric immediately resumes playback following");
        state.albums[album_index].tracks.resize(50, state.albums[album_index].tracks.front());
        state.detail_scroll = 200.f;
        state.select_track_row(4, false, false);
        state.select_track_row(6, true, false);
        const auto current_playback = state.playback.track_id;
        browsing.invoke(Command::amber_gallery);
        browsing.invoke(Command::amber_tracks);
        check(state.detail_album_index == album_index && state.detail_scroll == 200.f && state.focused_track_index == 6 &&
            state.track_action_rows(6) == std::vector<size_t>{4, 6},
            "switching from tracks to the cover and back restores scroll and the whole selection");
        browsing.invoke(Command::amber_overview);
        browsing.invoke(Command::amber_tracks);
        check(state.detail_scroll == 200.f && state.focused_track_index == 6 && state.playback.track_id == current_playback,
            "switching through the album wall preserves track browsing without interrupting playback");
        browsing.invoke(Command::amber_gallery);
        state.cf.pos = state.cf.target = static_cast<double>((album_index + 1) % state.albums.size());
        browsing.invoke(Command::amber_tracks);
        check(state.detail_album_index != album_index && state.focused_track_index == -1 && state.detail_scroll == 0.f,
            "opening a different album does not reuse the previous album row selection");
    }

    {
        NativeView navigation(make_preview_host());
        HWND window = navigation.create(nullptr, {40.f, 40.f, 640.f, 480.f}, false);
        ShowWindow(window, SW_HIDE);
        State& state = navigation.state();
        state.amber_dashboard = true;
        state.system_reduced_motion = false;
        state.reduced_motion = false;
        state.album_mode = AlbumMode::grid;
        const size_t album_index = state.albums.size() - 1;
        auto key = [&](WPARAM vk, HWND target = nullptr) {
            SendMessageW(target ? target : window, WM_KEYDOWN, vk, 0);
        };
        auto click = [&](Rect rect) {
            const float scale = GetDpiForWindow(window) / 96.f;
            const auto point = MAKELPARAM(static_cast<SHORT>(rect.cx() * scale), static_cast<SHORT>(rect.cy() * scale));
            SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(window, WM_LBUTTONUP, 0, point);
        };
        auto settle_page = [&] {
            navigation.step(.25);
            navigation.step(.06);
            navigation.render_now();
        };

        navigation.invoke(Command::grid_card, album_index);
        navigation.renderer().snapshot({}, 640, 480, state);
        navigation.render_now();
        state.grid_scroll = 0.f;
        key(VK_ESCAPE);
        navigation.render_now();
        check(navigation.renderer().browsing_content_hidden() && state.focus_command == Command::grid_card &&
              state.focus_index == album_index && state.grid_scroll > 0.f,
              "return to the album wall reveals and remembers the correct card while page input is held");
        key(VK_RETURN);
        check(state.depth == Depth::albums, "Enter waits for the returning card to become visible");
        settle_page();
        key(VK_RETURN);
        check(state.depth == Depth::tracks && state.detail_album_index == album_index,
              "Enter reopens the album at restored wall focus");
        navigation.render_now();
        const auto bounds = panel_client_bounds(window);
        const auto layout = compute_amber_layout(bounds.w, bounds.h, state);
        const bool playing = state.playback.playing && !state.playback.paused;
        click(layout.dock_play);
        check(navigation.renderer().browsing_content_hidden() &&
              (state.playback.playing && !state.playback.paused) != playing && state.depth == Depth::tracks,
              "a dock click still controls playback while the page is changing");

        navigation.invoke(Command::amber_gallery);
        navigation.invoke(Command::amber_tracks);
        navigation.render_now();
        settle_page();
        key(VK_ESCAPE);
        navigation.render_now();
        settle_page();
        check(state.focus_command == Command::coverflow_slot && state.focus_index == album_index &&
              state.cf_visual_index() == static_cast<int>(album_index),
              "return to CoverFlow restores focus to the centered album");

        navigation.invoke(Command::toggle_queue);
        navigation.render_now();
        key(VK_TAB);
        key(VK_ESCAPE);
        navigation.render_now();
        check(!state.queue_open && state.focus_command == Command::toggle_queue,
              "closing the queue with Escape restores focus to its opener");
        key(VK_RETURN);
        navigation.render_now();
        click(layout.dock_queue);
        check(!state.queue_open && state.focus_command == Command::toggle_queue,
              "the queue opener toggles it shut and keeps keyboard focus");

        navigation.invoke(Command::toggle_vol_pop);
        navigation.render_now();
        click(layout.main_header);
        navigation.render_now();
        check(!state.vol_open && state.focus_command == Command::toggle_vol_pop,
              "dismissing the volume popup on the backdrop restores its dock focus");

        // Global overlay search E2E: open, filter, keyboard navigate, activate, clear, Esc & backdrop close
        navigation.invoke(Command::open_search);
        navigation.render_now();
        check(state.search_open && !state.search_results.empty(),
              "global search overlay opens and populates initial results");
        const size_t initial_count = state.search_results.size();
        if (initial_count >= 2) {
            const int sel0 = state.search_selected;
            key(VK_DOWN);
            check(state.search_selected != sel0, "Down arrow advances global search selection");
            key(VK_UP);
            check(state.search_selected == sel0, "Up arrow returns global search selection");
        }
        state.search_query = state.albums[0].title;
        update_search_results(state);
        navigation.render_now();
        check(!state.search_results.empty(), "global search filters results by query");
        navigation.invoke(Command::search_clear);
        check(state.search_open && state.search_query.empty(), "first search_clear clears query while staying open");
        navigation.invoke(Command::search_clear);
        check(!state.search_open, "second search_clear closes search when query is empty");
        navigation.invoke(Command::open_search);
        navigation.render_now();
        key(VK_ESCAPE);
        check(!state.search_open && state.focus_command == Command::open_search,
              "Escape closes global search overlay and restores opener focus");
        navigation.invoke(Command::open_search);
        navigation.render_now();
        // Click dimmed backdrop outside popup to dismiss
        click({12.f, 12.f});
        navigation.render_now();
        check(!state.search_open, "clicking backdrop dismisses global search overlay");

        // Bilingual English UI context menu & snapshot verification
        {
            HMENU en_pl = create_playlist_menu({true, true, true, true, true, true});
            wchar_t lbl[64]{};
            GetMenuStringW(en_pl, 1, lbl, 64, MF_BYCOMMAND);
            DestroyMenu(en_pl);
            check(std::wstring(lbl) == L"Play", "English playlist context menu renders Play label");
            State en_state = state;
            en_state.amber_options.language = UiLanguage::en;
            en_state.search_open = true;
            update_search_results(en_state);
            std::vector<Hit> en_hits;
            navigation.renderer().snapshot({}, 1280, 760, en_state, {}, 96.f, &en_hits);
            check(std::any_of(en_hits.begin(), en_hits.end(), [](const Hit& h) { return h.command == Command::search_activate; }) &&
                  std::any_of(en_hits.begin(), en_hits.end(), [](const Hit& h) { return h.command == Command::close_search; }),
                  "global search overlay renders interactive result and backdrop hits cleanly in English mode");
        }

        // DirectWrite sidebar lyric orphan-character wrapping verification
        {
            Microsoft::WRL::ComPtr<IDWriteFactory> dw;
            const HRESULT dhr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
            if (SUCCEEDED(dhr) && dw) {
                Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
                if (SUCCEEDED(dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 17.5f, L"zh-CN", &fmt))) {
                    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                    auto last_line_len = [](IDWriteTextLayout* layout) -> UINT32 {
                        DWRITE_TEXT_METRICS m{};
                        if (FAILED(layout->GetMetrics(&m)) || m.lineCount < 2) return 0;
                        std::vector<DWRITE_LINE_METRICS> lm(m.lineCount);
                        UINT32 actual = 0;
                        if (FAILED(layout->GetLineMetrics(lm.data(), m.lineCount, &actual)) || actual < 2) return 0;
                        return lm[actual - 1].length - lm[actual - 1].trailingWhitespaceLength;
                    };
                    // Pick width that deliberately strands 1 CJK character on the last line
                    const std::wstring sample = L"微风吹过山坡的时候你在等我";
                    Microsoft::WRL::ComPtr<IDWriteTextLayout> raw;
                    dw->CreateTextLayout(sample.data(), static_cast<UINT32>(sample.size()), fmt.Get(), 1000.f, 200.f, &raw);
                    DWRITE_TEXT_METRICS full_m{};
                    raw->GetMetrics(&full_m);
                    // Set max width to ~92% of single-line width -> greedy wrap puts 12 chars on line 1, 1 char on line 2
                    const float orphan_w = full_m.width * 0.93f;
                    Microsoft::WRL::ComPtr<IDWriteTextLayout> ly;
                    dw->CreateTextLayout(sample.data(), static_cast<UINT32>(sample.size()), fmt.Get(), orphan_w, 200.f, &ly);
                    DWRITE_TEXT_METRICS before_m{};
                    ly->GetMetrics(&before_m);
                    const UINT32 before_last = last_line_len(ly.Get());
                    Renderer::balance_lyric_layout(ly.Get(), sample, orphan_w, 17.5f, DWRITE_TEXT_ALIGNMENT_CENTER);
                    DWRITE_TEXT_METRICS after_m{};
                    ly->GetMetrics(&after_m);
                    const UINT32 after_last = last_line_len(ly.Get());
                    check(before_m.lineCount == 2 && before_last <= 2 &&
                          after_m.lineCount == before_m.lineCount && after_last >= 4,
                          "sidebar lyric orphan-word balancer eliminates 1-2 char trailing CJK orphans without adding lines");
                }
            }
        }

        // Verify mouse click never leaves a visible focus outline, while Tab enables keyboard focus ring
        click(layout.main_header);
        check(!state.keyboard_focus_visible, "mouse click clears visible keyboard focus outline");
        key(VK_TAB);
        check(state.keyboard_focus_visible, "Tab navigation activates keyboard focus outline");

        // Verify right-side lyrics collapse/restore and bottom dock immersive lyrics toggle
        const float wscale = GetDpiForWindow(window) / 96.f;
        SetWindowPos(window, nullptr, 0, 0, static_cast<int>(std::ceil(1280.f * wscale)),
                     static_cast<int>(std::ceil(760.f * wscale)),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
        const bool was_vis = state.lyrics_visible;
        navigation.invoke(Command::amber_toggle_lyrics_panel);
        check(state.lyrics_visible == !was_vis, "right-side lyrics button toggles right lyrics column visibility");
        navigation.invoke(Command::amber_toggle_lyrics_panel);
        check(state.lyrics_visible == was_vis, "right-side lyrics button restores right lyrics column visibility");
        navigation.invoke(Command::toggle_lyrics);
        check(state.amber_focus_lyrics, "bottom dock lyrics button enters immersive lyrics mode");
        navigation.invoke(Command::toggle_lyrics);
        check(!state.amber_focus_lyrics, "bottom dock lyrics button exits immersive lyrics mode");

        // Verify dragging a slider (scrubber / scrollbar) keeps spectrum & playback visuals alive even when WM_TIMER is starved
        state.playback.playing = true;
        state.playback.paused = false;
        state.amber_options.spectrum = true;
        SetWindowPos(window, nullptr, -4000, -4000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        const double before_vtime = state.visual_time;
        Sleep(25);
        InvalidateRect(window, nullptr, FALSE);
        UpdateWindow(window);
        ShowWindow(window, SW_HIDE);
        check(state.visual_time > before_vtime,
              "WM_PAINT advances live audio/spectrum tick during high-rate slider drags when WM_TIMER is starved");
    }

    {
        Renderer renderer;
        State state;
        state.amber_dashboard = state.amber_focus_lyrics = true;
        state.playback.track_id = "dashboard-lyric-follow";
        state.playback.duration = 30.0;
        state.show_lyric_trans = false;
        for (int i = 0; i < 25; ++i) state.lyrics.push_back({static_cast<double>(i), L"Line " + std::to_wstring(i), L""});
        state.playback.elapsed = 10.01;
        state.visual_time = 1.0;
        std::vector<Hit> controls;
        auto line_y = [&] {
            renderer.snapshot({}, 640, 480, state, {}, 96.f, &controls, true);
            const auto found = std::find_if(controls.begin(), controls.end(), [](const Hit& h) {
                return h.command == Command::lyric_seek && h.index == 11;
            });
            return found == controls.end() ? -1000.f : found->rect.y;
        };
        const float first = line_y();
        state.playback.elapsed = 11.01;
        state.visual_time += .016;
        const float moving = line_y();
        state.reduced_motion = true;
        const float target = line_y();
        check(first > moving && moving > target && target >= 0.f,
              "Amber dashboard lyric follow interpolates and honors reduced motion");
        state.amber_lyric_browse_until = state.visual_time + 6.0;
        const float held = line_y();
        state.playback.elapsed += 1.0;
        state.visual_time += 1.0;
        check(std::abs(line_y() - held) < .1f,
              "manually browsing lyrics holds the viewport when the next playback line starts");
        state.amber_lyric_browse_until = 0.0;
        const float old_step = compute_amber_layout(640.f, 480.f, state).lyric_step;
        state.focus_lyric_font_size = 48.f;
        check(compute_amber_layout(640.f, 480.f, state).lyric_step > old_step,
              "Amber dashboard immersive lyric font changes also expand row spacing");
        state.focus_lyric_font_size = 38.f;
        state.amber_focus_lyrics = false;
        const float old_side_step = compute_amber_layout(1440.f, 900.f, state).lyric_step;
        state.lyric_font_size = 46.f;
        check(compute_amber_layout(1440.f, 900.f, state).lyric_step > old_side_step,
              "Amber dashboard sidebar lyric font changes expand row spacing independently");
        state.lyric_font_size = 38.f;
        state.amber_focus_lyrics = true;
        state.playback.elapsed = 0.f;
        state.show_lyric_trans = true;
        state.lyrics = {{0, L"Short line", L"Translation"}, {10, L"Following line", L""}};
        ++state.lyrics_revision;
        auto second_line_y = [&] {
            renderer.snapshot({}, 640, 700, state, {}, 96.f, &controls);
            for (const auto& hit : controls) if (hit.command == Command::lyric_seek && hit.index == 1) return hit.rect.y;
            return -1.f;
        };
        const float short_y = second_line_y();
        state.lyrics[0].orig = L"First line\nSecond line\nThird line\nFourth line\nFifth line";
        ++state.lyrics_revision;
        const float long_y = second_line_y();
        check(long_y > short_y + 40.f, "dashboard lyrics allocate space for complete multiline content");
        auto first_height = [&] {
            for (const auto& hit : controls) if (hit.command == Command::lyric_seek && hit.index == 0) return hit.rect.h;
            return -1.f;
        };
        const float bilingual_height = first_height();
        state.show_lyric_trans = false;
        second_line_y();
        check(first_height() < bilingual_height, "dashboard lyric reflow removes hidden translation space");
        state.lyrics.clear();
        ++state.lyrics_revision;
        bool search_fits = true;
        for (const auto [width, height] : std::vector<std::pair<unsigned, unsigned>>{{360, 700}, {640, 480}, {1440, 900}}) {
            renderer.snapshot({}, width, height, state, {}, 96.f, &controls);
            const auto panel = compute_amber_layout(static_cast<float>(width), static_cast<float>(height), state).main_panel;
            size_t search_count = 0;
            bool close_btn = false;
            for (const auto& hit : controls) {
                if (hit.command == Command::lyrics_search) {
                    ++search_count;
                    search_fits &= hit.rect.x >= panel.x && hit.rect.right() <= panel.right() &&
                        hit.rect.y >= panel.y && hit.rect.bottom() <= panel.bottom() && hit.rect.w >= 32.f;
                }
                close_btn |= hit.command == Command::amber_stage;
            }
            search_fits &= search_count >= 1 && close_btn;
        }
        check(search_fits, "empty dashboard lyrics expose usable search and close controls at all sizes");
        state.amber_focus_lyrics = false;
        renderer.snapshot({}, 1440, 900, state, {}, 96.f, &controls);
        check(std::any_of(controls.begin(), controls.end(), [](const Hit& h) { return h.command == Command::lyrics_search; }),
              "dashboard sidebar exposes lyric search when no lyrics are available");
    }

    {
        auto host = make_preview_host();
        State state;
        host->load_settings(state);
        host->refresh(state);
        state.amber_dashboard = true;
        state.visual_time = 10.0;
        state.playback.elapsed = 59.0;
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::coverflow;
        Renderer renderer;
        std::vector<Hit> hits;
        auto frame = [&](unsigned width = 1440, unsigned height = 900, float dpi = 96.f) {
            renderer.snapshot({}, width, height, state, {}, dpi, &hits, true);
        };
        auto has = [&](Command command) {
            return std::any_of(hits.begin(), hits.end(), [&](const Hit& hit) { return hit.command == command; });
        };
        auto lyric_y = [&] {
            for (const auto& hit : hits) if (hit.command == Command::lyric_seek) return hit.rect.y;
            return -1.f;
        };
        frame();
        const float initial_lyric_y = lyric_y();
        const auto playing = state.playback.track_id;
        state.album_mode = AlbumMode::grid;
        state.visual_time += .02;
        frame();
        check(renderer.browsing_transition_active() && renderer.is_animating() && !has(Command::grid_card) && !has(Command::coverflow_slot) &&
            has(Command::amber_gallery) && has(Command::play_pause) && has(Command::seek_ratio),
            "page transition blocks outgoing and incoming content while keeping navigation and transport live");
        check(initial_lyric_y >= 0.f && lyric_y() == initial_lyric_y && state.playback.track_id == playing,
            "browsing transition preserves the current lyric position and playing track");
        const auto listening = compute_amber_layout(1440.f, 900.f, state);
        check(std::all_of(hits.begin(), hits.end(), [&](const Hit& hit) {
            return hit.command != Command::lyric_seek || hit.rect.bottom() < listening.meter_panel.y;
        }), "lyrics fading into the spectrum cannot seek when clicking the audio visualization");
        state.visual_time += .08;
        frame();
        state.depth = Depth::tracks;
        state.visual_time += .01;
        frame();
        check(!has(Command::track_play_pause) && has(Command::back_to_albums),
            "rapid mode switching restarts from the displayed frame without exposing hidden tracks");
        state.visual_time += .35;
        frame();
        check(has(Command::track_play_pause) && !has(Command::grid_card),
            "settled page transition exposes only the final mode actions");
        state.depth = Depth::albums;
        state.album_mode = AlbumMode::coverflow;
        state.reduced_motion = true;
        frame();
        check(has(Command::coverflow_slot), "reduced motion makes the new browsing mode immediately usable");
        state.reduced_motion = false;
        state.album_mode = AlbumMode::grid;
        frame();
        state.visual_time += .04;
        frame(1500, 1050, 144.f);
        check(has(Command::grid_card), "resizing and DPI changes cancel stale page captures");
        state.depth = Depth::tracks;
        frame(1500, 1050, 144.f);
        renderer.discard_device();
        frame(1500, 1050, 144.f);
        check(has(Command::track_play_pause), "device recreation restores page input without a stale transition");
    }

    // Render initial frame & test device-loss recovery
    view.render_now();
    // Offline snapshots explicitly wait for asynchronous device creation.
    view.renderer().snapshot({}, 640, 480, view.state());
    view.renderer().discard_device();
    view.render_now();
    view.renderer().snapshot({}, 640, 480, view.state());
    const auto recovery_frames = view.renderer().frame_count();
    view.render_now();
    // First swapchain presentation includes cold resources; benchmark it separately.
    check(!view.renderer().initializing() && view.renderer().frame_count() > recovery_frames,
          "device-loss recovery presents a new window frame");
    std::cout << "Recovered window first draw " << view.renderer().last_frame_ms() << " ms\n";

    // Resize stress test across all target resolutions
    for (auto [w, h] : std::vector<std::pair<int, int>>{{1600, 1000}, {1000, 700}, {640, 480}, {1440, 900}}) {
        SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
        view.step(1.0 / 60.0);
        view.render_now();
    }
    check(true, "continuous multi-resolution resize without crash");

    // Morph gestures: toggle_morph, Esc from album wall returns to coverflow
    view.invoke(Command::amber_gallery);
    check(view.state().album_mode == AlbumMode::coverflow, "amber_gallery switches into CoverFlow");
    view.invoke(Command::toggle_morph);
    check(view.state().album_mode == AlbumMode::grid, "toggle_morph enters album wall");
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(view.state().album_mode == AlbumMode::coverflow, "Esc from album wall returns to coverflow");
    view.invoke(Command::toggle_morph);
    check(view.state().album_mode == AlbumMode::grid, "toggle_morph switches to album wall");
    view.invoke(Command::sort_playlist, 0);
    check(view.state().active_sort_mode == 0 && !view.state().active_sort_desc,
          "Cover Wall sort defaults title to ascending");
    const std::wstring first_title_asc = view.state().albums.empty() ? L"" : view.state().albums.front().title;
    view.invoke(Command::sort_playlist, 0);
    check(view.state().active_sort_mode == 0 && view.state().active_sort_desc,
          "Re-invoking active sort toggles title to descending");
    const std::wstring first_title_desc = view.state().albums.empty() ? L"" : view.state().albums.front().title;
    check(!first_title_asc.empty() && first_title_asc != first_title_desc,
          "Title descending reverses album order");
    view.invoke(Command::sort_playlist, static_cast<size_t>(SortMode::year), 1.f);
    check(view.state().active_sort_mode == static_cast<int>(SortMode::year) && !view.state().active_sort_desc,
          "Explicit year ascending sets active_sort_desc = false");
    const std::wstring first_year_asc = view.state().albums.empty() ? L"" : view.state().albums.front().year;
    view.invoke(Command::sort_playlist, static_cast<size_t>(SortMode::year), -1.f);
    check(view.state().active_sort_mode == static_cast<int>(SortMode::year) && view.state().active_sort_desc,
          "Explicit year descending sets active_sort_desc = true");
    const std::wstring first_year_desc = view.state().albums.empty() ? L"" : view.state().albums.front().year;
    check(!first_year_asc.empty() && !first_year_desc.empty() && first_year_asc <= first_year_desc,
          "Year ascending and descending order albums cleanly");
    view.invoke(Command::sort_playlist, static_cast<size_t>(SortMode::artist), -1.f);
    check(view.state().active_sort_mode == static_cast<int>(SortMode::artist) && view.state().active_sort_desc,
          "Explicit artist descending updates sort state");
    view.invoke(Command::sort_playlist, static_cast<size_t>(SortMode::artist), 1.f);
    check(view.state().active_sort_mode == static_cast<int>(SortMode::artist) && !view.state().active_sort_desc,
          "Explicit artist ascending updates sort state");
    view.invoke(Command::sort_playlist, 0, 1.f);
    check(view.state().active_sort_mode == 0 && !view.state().active_sort_desc,
          "Cover Wall sort updates active_sort_mode");
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(view.state().album_mode == AlbumMode::coverflow, "Esc returns from grid to coverflow");

    // CoverFlow navigation & detail drill-down
    double prev_target = view.state().cf.target;
    SendMessageW(hwnd, WM_KEYDOWN, VK_RIGHT, 0);
    check(view.state().cf.target == prev_target + 1.0, "Right arrow advances coverflow target");
    for (int i = 0; i < 90; ++i) view.step(1.0 / 60.0);
    check(std::abs(view.state().cf.pos - view.state().cf.target) < 0.05, "coverflow settles smoothly");

    view.invoke(Command::coverflow_footer);
    check(view.state().depth == Depth::tracks, "clicking coverflow footer enters Level 3 detail");

    // Detail artifact mode toggle: vinyl <-> sleeve
    view.invoke(Command::artifact_sleeve);
    check(view.state().artifact_mode == ArtifactMode::sleeve, "switches to original sleeve artifact");
    view.invoke(Command::artifact_vinyl);
    check(view.state().artifact_mode == ArtifactMode::vinyl, "switches back to vinyl turntable");

    // Step album in playlist
    size_t cur_alb = view.state().detail_album_index;
    view.invoke(Command::step_album_next);
    check(view.state().detail_album_index != cur_alb, "detail album stepper advances");

    // Queue & volume popovers & Esc stack
    view.invoke(Command::toggle_queue);
    check(view.state().queue_open, "queue popover opens");
    view.invoke(Command::toggle_vol_pop);
    check(view.state().vol_open && !view.state().queue_open, "volume capsule opens and closes queue");
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(!view.state().vol_open && view.state().depth == Depth::tracks, "first Esc closes volume popover only");

    // Immersive lyrics enter, seek, Esc exit
    view.invoke(Command::toggle_lyrics);
    check(view.state().lyrics_open, "enters immersive lyrics");
    for (int i = 0; i < 40; ++i) view.step(1.0 / 60.0);
    view.render_now();
    if (view.state().lyrics.size() > 1) {
        view.invoke(Command::lyric_seek, 1);
        check(std::abs(view.state().playback.elapsed - view.state().lyrics[1].time) < 0.1, "lyric click seeks playback");
    }
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(!view.state().lyrics_open && view.state().depth == Depth::tracks, "Esc exits lyrics to detail");
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(view.state().depth == Depth::albums, "Esc exits detail back to albums");

    // Inline playlist creation
    size_t before_pl = view.state().playlists.size();
    view.invoke(Command::open_new_playlist);
    check(view.state().creating_playlist, "opens inline playlist create input");
    SendMessageW(hwnd, WM_CHAR, L'A', 0);
    SendMessageW(hwnd, WM_CHAR, L'B', 0);
    SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
    check(!view.state().creating_playlist && view.state().playlists.size() == before_pl + 1, "Enter creates new playlist");
    check(view.state().playlists[1].name == L"AB", "new playlist has typed name");

    // Corrupt artwork decode safety
    const uint8_t corrupt[] = {'b', 'a', 'd', 'i', 'm', 'g'};
    auto bad_px = Renderer::decode_image(corrupt);
    check(bad_px.width == 0 && bad_px.height == 0, "decode_image safely rejects corrupt bytes");

    // Narrow window drawer toggle and Esc dismissal
    SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    view.step(1.0 / 60.0);
    view.invoke(Command::toggle_sidebar);
    check(view.state().drawer_open, "narrow window sidebar button opens drawer");
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(!view.state().drawer_open, "Esc dismisses drawer");

    // Cover wall card browsing without auto-play
    view.invoke(Command::toggle_morph);
    check(view.state().album_mode == AlbumMode::grid, "enters album wall");
    view.invoke(Command::grid_card, 2);
    check(view.state().depth == Depth::tracks, "grid_card opens album detail for browsing");
    view.invoke(Command::back_to_albums);

    // Lyric offset, translation toggle, and font size adjustments
    view.invoke(Command::toggle_lyrics);
    view.invoke(Command::lyric_offset_later);
    check(view.state().user_lyric_offset > 0.4, "lyric_offset_later adds offset");
    view.invoke(Command::lyric_offset_reset);
    check(std::abs(view.state().user_lyric_offset) < 1e-6, "lyric_offset_reset zeroes offset");
    float fs0 = view.state().lyric_font_size;
    view.invoke(Command::lyric_font_larger);
    check(view.state().lyric_font_size > fs0, "lyric_font_larger increases font size");
    view.invoke(Command::lyric_font_smaller);
    check(std::abs(view.state().lyric_font_size - fs0) < 0.1f, "lyric_font_smaller restores font size");
    view.invoke(Command::toggle_lyric_trans);
    check(!view.state().show_lyric_trans, "toggle_lyric_trans hides bilingual translation");
    view.render_now();
    view.invoke(Command::toggle_lyric_trans);
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);

    // Dual-theme toggle button & 'T' hotkey (with repeat and text-input guards)
    check(view.state().theme == ThemeId::graphite_silver, "starts with graphite_silver theme");
    view.invoke(Command::cycle_theme);
    check(view.state().theme == ThemeId::silver_fog, "cycle_theme switches to silver_fog");
    view.render_now();
    view.invoke(Command::cycle_theme);
    check(view.state().theme == ThemeId::graphite_silver, "cycle_theme toggles back to graphite_silver");
    SendMessageW(hwnd, WM_KEYDOWN, 'T', 0);
    check(view.state().theme == ThemeId::silver_fog, "T hotkey toggles theme to silver_fog");
    SendMessageW(hwnd, WM_KEYDOWN, 'T', static_cast<LPARAM>(1LL << 30));
    check(view.state().theme == ThemeId::silver_fog, "T auto-repeat is ignored");
    view.invoke(Command::open_new_playlist);
    SendMessageW(hwnd, WM_KEYDOWN, 'T', 0);
    check(view.state().theme == ThemeId::silver_fog, "T hotkey suppressed during text input");
    view.invoke(Command::cancel_new_playlist);
    view.invoke(Command::cycle_theme);
    check(view.state().theme == ThemeId::graphite_silver, "restores graphite_silver default");
    view.render_now();

    // Single-click track selects without playing; Enter/double-click plays selected track
    view.invoke(Command::grid_card, 1);
    check(view.state().depth == Depth::tracks, "grid_card opens detail without auto-play");
    std::string before_tid = view.state().playback.track_id;
    view.invoke(Command::track_select, 1);
    check(view.state().focused_track_index == 1 && view.state().playback.track_id == before_tid,
          "single-click track_select selects row without interrupting playback");
    SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
    check(view.state().playback.track_id != before_tid, "Enter plays focused track");
    view.invoke(Command::back_to_albums);

    // Drag-and-drop playlist reorder via host
    std::wstring pl0 = view.state().playlists[0].name;
    std::wstring pl1 = view.state().playlists[1].name;
    view.host().execute(Command::reorder_playlist, 0, 1.f, view.state(), hwnd, POINT{0, 0});
    check(view.state().playlists[0].name == pl1 && view.state().playlists[1].name == pl0, "reorder_playlist moves playlist order cleanly");

    // Favorites view & inline playlist rename
    view.invoke(Command::toggle_favorites_view);
    check(view.state().favorites_view, "toggle_favorites_view enters favorites view");
    view.render_now();
    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
    check(!view.state().favorites_view, "Esc exits favorites view");

    view.invoke(Command::begin_rename_playlist, 1);
    check(view.state().renaming_playlist, "begin_rename_playlist starts inline rename");
    view.state().rename_playlist_text = L"Renamed";
    SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
    check(!view.state().renaming_playlist && view.state().playlists[1].name == L"Renamed", "Enter commits playlist rename");

    // Segmented CoverFlow / grid switcher, stage prev/next & quick play
    view.invoke(Command::morph_coverflow);
    check(view.state().depth == Depth::albums && view.state().album_mode == AlbumMode::coverflow,
          "morph_coverflow activates coverflow view");
    double cf_t0 = view.state().cf.target;
    view.invoke(Command::coverflow_next);
    check(view.state().cf.target > cf_t0, "coverflow_next advances target");
    view.invoke(Command::coverflow_prev);
    check(std::abs(view.state().cf.target - cf_t0) < 0.01, "coverflow_prev returns target");
    view.invoke(Command::coverflow_quick_play);
    check(view.state().playback.playing, "coverflow_quick_play starts playback");
    view.invoke(Command::morph_grid);
    check(view.state().album_mode == AlbumMode::grid, "morph_grid switches to album wall");

    // Track and album queue enqueue
    size_t q_before = view.state().queue.size();
    view.invoke(Command::grid_card, 0);
    view.invoke(Command::track_enqueue, 0);
    check(view.state().queue.size() == q_before + 1, "track_enqueue appends track to queue");
    size_t alb_tracks = view.state().detail_album() ? view.state().detail_album()->tracks.size() : 0;
    view.invoke(Command::detail_enqueue);
    check(view.state().queue.size() == q_before + 1 + alb_tracks, "detail_enqueue appends full album");

    // Hover dwell accumulates for tooltip trigger without blocking
    view.state().hover_command = Command::toggle_queue;
    view.state().hover_rect = {100.f, 100.f, 40.f, 40.f};
    view.state().hover_dwell = 0.0;
    for (int i = 0; i < 20; ++i) view.step(0.016);
    check(view.state().hover_dwell >= 0.25, "hover dwell crosses 0.25s tooltip threshold");
    view.render_now();

    // Timer/worker redraw requests coalesce, and hidden windows stop drawing.
    {
        auto count = view.renderer().frame_count();
        SendMessageW(hwnd, WM_TIMER, 1, 0);
        SendMessageW(hwnd, kHostNotifyMessage, 0, 0);
        SendMessageW(hwnd, WM_PAINT, 0, 0);
        check(view.renderer().frame_count() == count, "hidden window ignores timer and paint rendering");
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
        count = view.renderer().frame_count();
        SendMessageW(hwnd, WM_TIMER, 1, 0);
        SendMessageW(hwnd, kHostNotifyMessage, 0, 0);
        SendMessageW(hwnd, kHostNotifyMessage, 0, 0);
        check(view.renderer().frame_count() == count, "timer and host notifications defer drawing to WM_PAINT");
        UpdateWindow(hwnd);
        check(view.renderer().frame_count() == count + 1, "multiple redraw requests produce one frame");
        ShowWindow(hwnd, SW_HIDE);
    }

    // Replacing lyrics with the same count must invalidate layout and hit geometry.
    {
        Renderer renderer;
        State lyrics;
        lyrics.lyrics_open = true;
        lyrics.lyrics_progress = 1.f;
        lyrics.playback.track_id = "lyric-layout-check";
        lyrics.playback.duration = 30;
        lyrics.lyrics = {{0, L"Short", L"Translation"}, {10, L"Next", L"Translation"}};
        auto line_height = [&] {
            std::vector<Hit> controls;
            renderer.snapshot({}, 1000, 700, lyrics, {}, 96.f, &controls);
            for (const auto& h : controls) {
                if (h.command == Command::lyric_seek && h.index == 0) return h.rect.h;
            }
            return 0.f;
        };
        float first = line_height();
        lyrics.lyrics[0].orig = L"First line\nSecond line\nThird line";
        ++lyrics.lyrics_revision;
        float multiline = line_height();
        check(first > 0.f && multiline > first + 30.f, "same-count lyric replacement updates wrapped layout");
        lyrics.show_lyric_trans = false;
        check(line_height() < multiline - 10.f, "translation toggle invalidates lyric height cache");
        float smaller_height = line_height();
        lyrics.lyric_font_size = 50.f;
        check(line_height() > smaller_height + 15.f, "font size change invalidates lyric height cache");
        renderer.discard_device();
        check(line_height() > 0.f, "lyric layout recovers after device loss");
    }

    // Wheel motion accumulates input, reverses cleanly and yields to direct input.
    {
        State saved = view.state();
        auto& state = view.state();
        state.lyrics_open = false;
        state.lyrics_progress = 0.f;
        state.queue_open = false;
        state.vol_open = false;
        state.favorites_view = false;
        state.depth = Depth::tracks;
        state.detail_album_index = 0;
        state.detail_album_key = state.albums.front().key;
        state.albums.front().tracks.resize(2000, state.albums.front().tracks.front());
        state.albums.front().invalidate_track_layout();
        state.detail_scroll = 0.f;
        auto wheel = [&](int delta) {
            POINT point{1000, 400};
            ClientToScreen(hwnd, &point);
            SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(delta)), MAKELPARAM(point.x, point.y));
        };
        wheel(-120);
        check(state.detail_scroll == 0.f, "wheel queues a transition without jumping the list");
        view.step(0.04);
        check(state.detail_scroll > 0.f && state.detail_scroll < 72.f, "wheel transition advances between its endpoints");
        view.step(0.2);
        check(std::abs(state.detail_scroll - 72.f) < 0.01f, "wheel motion settles at the requested offset");
        wheel(-240);
        view.step(0.04);
        wheel(120);
        view.step(0.2);
        check(std::abs(state.detail_scroll - 144.f) < 0.01f, "rapid wheel reversal preserves accumulated distance");
        wheel(-120);
        view.step(0.04);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 0));
        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(0, 0));
        float stopped = state.detail_scroll;
        view.step(0.2);
        check(state.detail_scroll == stopped, "direct pointer input cancels wheel momentum");
        wheel(-120);
        state.detail_scroll = 0.f;
        view.step(0.2);
        check(state.detail_scroll == 0.f, "host scroll reset cancels an outdated wheel target");
        state.reduced_motion = true;
        wheel(-120);
        state.lyrics_open = true;
        state.artifact_mode = ArtifactMode::sleeve;
        view.step(0.016);
        check(state.detail_scroll == 72.f && state.lyrics_progress == 1.f && state.sleeve_progress == 1.f,
              "reduced motion uses immediate scroll lyrics and sleeve transitions");
        state = std::move(saved);
    }

    view.destroy();
    }
    {
        NativeView animated(make_preview_host());
        animated.host().load_settings(animated.state());
        animated.host().refresh(animated.state());
        auto& s = animated.state();
        s.album_mode = AlbumMode::coverflow;
        s.cf.pause_remaining = 1000;
        auto art = [&](const std::wstring& key) { return animated.host().artwork(key); };
        auto& r = animated.renderer();
        r.snapshot({}, 1000, 900, s, art);
        auto builds = r.coverflow_builds();
        bool toggle_visible = true;
        for (int i = 0; i < 60; ++i) {
            s.sidebar_collapsed = i < 30;
            animated.step(1.0 / 60.0);
            std::vector<Hit> controls;
            r.snapshot({}, 1000, 900, s, art, 96.f, &controls);
            toggle_visible &= std::any_of(controls.begin(), controls.end(), [](const Hit& h) { return h.command == Command::toggle_sidebar; });
        }
        check(toggle_visible, "sidebar toggle stays hit-testable throughout animation");
        check(r.coverflow_builds() == builds, "sidebar animation reuses coverflow textures without rebuilding");
        s.sidebar_progress = 0.f;
        s.sidebar_collapsed = false;
        s.reduced_motion = true;
        animated.step(1.0 / 60.0);
        check(s.sidebar_progress == 1.f, "reduced motion opens sidebar without tweening");
        auto before_dpi = r.coverflow_builds();
        r.snapshot({}, 1500, 1350, s, art, 144.f);
        check(r.coverflow_builds() > before_dpi, "DPI change rebuilds coverflow textures at the correct resolution");
        auto before_art = r.coverflow_builds();
        r.invalidate_artwork(s.albums.front().key);
        r.snapshot({}, 1500, 1350, s, art, 144.f);
        check(r.coverflow_builds() > before_art, "artwork invalidation rebuilds visible coverflow texture");
        auto interactive_content = [&](Command command) {
            std::vector<Hit> controls;
            r.snapshot({}, 1000, 900, s, art, 96.f, &controls);
            return std::any_of(controls.begin(), controls.end(), [command](const Hit& h) { return h.command == command; });
        };
        s.album_mode = AlbumMode::grid;
        s.hovered_wall_album = 0;
        s.sidebar_progress = 0.5f;
        bool hidden_wall = !interactive_content(Command::grid_card) && !interactive_content(Command::grid_quick_play);
        s.sidebar_progress = 0.f;
        check(hidden_wall && interactive_content(Command::grid_card), "faded grid cards and quick play cannot receive clicks during reflow");
        s.depth = Depth::tracks;
        s.sidebar_progress = (1000.f - 56.f - 740.f) / 232.f;
        bool hidden_detail = !interactive_content(Command::track_select);
        s.sidebar_progress = 0.f;
        check(hidden_detail && interactive_content(Command::track_select), "detail track hit zones follow visibility during reflow");
    }
    {
        NativeView preview(make_preview_host());
        preview.host().load_settings(preview.state());
        preview.host().refresh(preview.state());
        auto& state = preview.state();
        state.depth = Depth::tracks;
        auto art = [&](const std::wstring& key) { return preview.host().artwork(key); };
        auto& renderer = preview.renderer();
        renderer.snapshot({}, 1440, 900, state, art);
        auto builds = renderer.vinyl_resource_builds();
        for (int i = 0; i < 12; ++i) {
            state.sidebar_progress = i / 11.f;
            state.vinyl_angle += 12.f;
            state.tonearm_angle += 0.5f;
            renderer.snapshot({}, 1440, 900, state, art);
        }
        check(builds > 0 && renderer.vinyl_resource_builds() == builds, "vinyl rotation and sidebar motion reuse brushes and groove geometry");
        state.theme = ThemeId::silver_fog;
        renderer.snapshot({}, 2160, 1350, state, art, 144.f);
        check(renderer.vinyl_resource_builds() == builds, "vinyl vector resources support theme and DPI changes without rebuilding");
        renderer.discard_device();
        renderer.snapshot({}, 1440, 900, state, art);
        check(renderer.vinyl_resource_builds() > builds, "vinyl resources recover after device loss");
        auto& album = state.albums.front();
        album.tracks.resize(10000, album.tracks.front());
        album.invalidate_track_layout();
        state.detail_scroll = 450020.f;
        state.hover_command = Command::track_select;
        state.hover_index = 9000;
        auto layout = compute_layout(1440, 900, state);
        std::vector<Hit> hits;
        renderer.snapshot({}, 1440, 900, state, art, 96.f, &hits);
        bool clipped = true, deep_row = false;
        size_t track_hits = 0;
        for (const auto& h : hits) {
            if (h.command == Command::track_select || h.command == Command::track_play_pause ||
                h.command == Command::track_enqueue || h.command == Command::track_fav) {
                ++track_hits;
                deep_row |= h.index >= 9000;
                clipped &= h.rect.y >= layout.detail_tracks.y && h.rect.bottom() <= layout.detail_tracks.bottom();
            }
        }
        check(clipped && deep_row && track_hits < 40, "deep list render exposes only visible track actions within the viewport");
        state.amber_dashboard = true;
        for (size_t i = 0; i < album.tracks.size(); ++i) album.tracks[i].disc = static_cast<unsigned>(i / 100 + 1);
        album.invalidate_track_layout();
        const auto dashboard = compute_amber_layout(1440, 900, state);
        state.detail_scroll = amber_detail_track_y(album, 9000, dashboard.track_step) - 15.f;
        renderer.snapshot({}, 1440, 900, state, art, 96.f, &hits);
        const auto deep_hit = std::find_if(hits.begin(), hits.end(), [](const Hit& hit) {
            return hit.command == Command::track_select && hit.index == 9000;
        });
        check(deep_hit != hits.end() && std::abs(deep_hit->rect.y - dashboard.track_rows.y - 15.f) < .1f &&
              deep_hit->rect.bottom() <= dashboard.track_rows.bottom(),
              "dashboard track hits follow cached geometry after scrolling into a partial disc header");
        state.amber_dashboard = false;
        for (auto& track : album.tracks) track.favorite = true;
        state.invalidate_favorites();
        state.favorites_view = true;
        state.fav_scroll = compute_detail_max_scroll(state, layout);
        float last_bottom = layout.favorite_list.y + 9999.f * 52.f + 50.f - state.fav_scroll;
        check(last_bottom <= layout.favorite_list.bottom() && last_bottom > layout.favorite_list.y,
              "favorites scroll limit keeps the final row fully visible");
    }
    {
        NativeView view(make_preview_host());
        HWND hwnd = view.create(nullptr, {40.f, 40.f, 320.f, 300.f}, false);
        ShowWindow(hwnd, SW_HIDE);
        auto& state = view.state();
        state.amber_dashboard = true;
        view.invoke(Command::grid_card, 0);
        const auto* album = state.detail_album();
        check(album && album->tracks.size() > 2, "compact locate fixture opens a scrollable album");
        if (album && album->tracks.size() > 2) {
            const size_t row = album->tracks.size() - 1;
            view.invoke(Command::track_play, row);
            const auto bounds = panel_client_bounds(hwnd);
            const auto layout = compute_amber_layout(bounds.w, bounds.h, state);
            state.detail_scroll = 0.f;
            state.select_track_row(0, false, false);
            state.select_track_row(1, true, false);
            const auto locate_hit = [&] {
                RECT client{};
                GetClientRect(hwnd, &client);
                std::vector<Hit> hits;
                view.renderer().snapshot({}, client.right, client.bottom, state, {}, static_cast<float>(GetDpiForWindow(hwnd)), &hits);
                const auto it = std::find_if(hits.begin(), hits.end(), [](const Hit& hit) {
                    return hit.command == Command::locate_now_playing;
                });
                return it != hits.end() ? it->rect : Rect{};
            };
            const Rect initial_locate = locate_hit();
            view.render_now();
            state.focus_command = Command::back_to_albums;
            state.focus_index = 0;
            for (int i = 0; state.focus_command != Command::locate_now_playing && i < 80; ++i)
                SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
            check(state.focus_command == Command::locate_now_playing, "Tab reaches the unified header locate button");
            SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
            const float top = amber_detail_track_y(*album, row, layout.track_step) - state.detail_scroll;
            check(state.detail_scroll > 0.f && top >= 0.f && top + layout.track_step <= layout.track_rows.h + .01f &&
                  state.track_is_current(*album, row) && state.track_row_selected(0) && state.track_row_selected(1),
                  "Enter locates the playing row and preserves the compact track selection");
            const Rect scrolled_locate = locate_hit();
            check(!initial_locate.empty() &&
                  initial_locate.bottom() <= layout.main_panel.bottom() &&
                  initial_locate.right() <= layout.main_panel.right() &&
                  scrolled_locate.x == initial_locate.x && scrolled_locate.y == initial_locate.y,
                  "the unified bottom-right locate hit stays pinned when scrolling");
            view.invoke(Command::stop_playback);
            view.render_now();
            check(state.focus_command != Command::locate_now_playing,
                  "stopping playback removes the disabled locate button from keyboard targets");
        }
    }
    {
        NativeView view(make_preview_host());
        HWND hwnd = view.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(hwnd, SW_HIDE);
        view.renderer().snapshot({}, 640, 480, view.state());
        State saved = view.state();
        auto& s = view.state();
        s = State{};
        view.host().refresh(s);
        s.lyrics_open = false;
        s.lyrics_progress = 0;
        s.queue_open = s.vol_open = false;
        view.render_now();
        SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        check(s.focus_command != Command::none, "Tab focuses a visible control");
        int visited = 0;
        while (s.focus_command != Command::toggle_sidebar && ++visited < 150) SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        check(s.focus_command == Command::toggle_sidebar, "keyboard traversal reaches sidebar control");
        bool collapsed = s.sidebar_collapsed;
        SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
        check(s.sidebar_collapsed != collapsed, "Enter activates the focused control");
        SendMessageW(hwnd, WM_KILLFOCUS, 0, 0);
        check(s.focus_command == Command::none, "focus ring clears when the panel loses keyboard focus");
        s.creating_playlist = true;
        SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        check(s.focus_command == Command::none, "playlist text editing keeps keyboard traversal isolated");
        s.creating_playlist = false;
        s.lyrics_open = true;
        s.lyrics_progress = 1.f;
        s.playback.track_id = "smooth-lyrics";
        s.playback.elapsed = 0;
        s.playback.duration = 20;
        s.lyrics = {{0, L"First", L""}, {1, L"Second", L""}, {2, L"Third", L""}};
        ++s.lyrics_revision;
        s.reduced_motion = false;
        s.visual_time = 0;
        view.render_now();
        float first_center = view.renderer().lyric_center();
        s.playback.elapsed = 1.01;
        s.visual_time = .016;
        view.render_now();
        float moving_center = view.renderer().lyric_center();
        s.reduced_motion = true;
        view.render_now();
        float target_center = view.renderer().lyric_center();
        check(first_center < moving_center && moving_center < target_center, "lyric line movement interpolates before reaching the next center");
        s.reduced_motion = false;
        s.playback.elapsed = 10;
        s.visual_time += .016;
        view.render_now();
        check(view.renderer().lyric_center() > target_center, "large lyric seek resets movement without scrolling through intermediate lines");
        view.state() = std::move(saved);
    }
    {
        NativeView view(make_preview_host());
        HWND hwnd = view.create(nullptr, {40.f, 40.f, 1440.f, 900.f}, false);
        ShowWindow(hwnd, SW_HIDE);
        view.renderer().snapshot({}, 640, 480, view.state());
        auto& s = view.state();
        State saved = s;
        s = State{};
        view.host().refresh(s);
        s.depth = Depth::tracks;
        s.detail_album_index = 0;
        auto& album = s.albums.front();
        album.tracks.resize(200, album.tracks.front());
        for (size_t i = 0; i < 200; ++i) album.tracks[i].disc = static_cast<unsigned>(i / 20 + 1);
        album.invalidate_track_layout();
        s.detail_scroll = compute_detail_track_y(album, 80) + 10.f;
        const float before = s.detail_scroll;
        view.invoke(Command::toggle_density);
        check(s.density == LayoutDensity::compact &&
            std::abs(s.detail_scroll - compute_detail_track_y(album, 80, s.density) - 8.4f) < .1f,
            "density toggle preserves the top track and its relative offset in a multi-disc list");
        view.invoke(Command::toggle_density);
        check(std::abs(s.detail_scroll - before) < .1f, "switching density back preserves the original detail position");
        s.detail_scroll = 0;
        view.invoke(Command::toggle_density);
        check(s.detail_scroll == 0, "density toggle keeps the first disc header at the top");
        s.focus_command = Command::none;
        view.render_now();
        int visited = 0;
        while (s.focus_command != Command::toggle_density && ++visited < 150) SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        check(s.focus_command == Command::toggle_density, "keyboard traversal reaches the density button");
        SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
        check(s.density == LayoutDensity::comfortable, "Enter switches density through the visible control");
        s.focus_command = Command::track_select;
        s.focus_index = 0;
        view.invoke(Command::toggle_queue);
        view.render_now();
        check(s.focus_command == Command::none, "opening the queue clears background keyboard focus");
        view.invoke(Command::close_popovers);
        Renderer renderer;
        auto art = [&](const std::wstring& key) { return view.host().artwork(key); };
        renderer.snapshot({}, 1440, 900, s, art);
        auto builds = renderer.shadow_builds();
        for (int i = 0; i < 12; ++i) {
            s.sidebar_progress = i / 11.f;
            renderer.snapshot({}, 1440, 900, s, art);
        }
        check(builds > 0 && builds == renderer.shadow_builds(), "soft shadows reuse cached masks throughout sidebar movement");
        s.theme = ThemeId::silver_fog;
        renderer.snapshot({}, 2160, 1350, s, art, 144.f);
        check(builds == renderer.shadow_builds(), "soft shadow masks survive theme and DPI changes");
        renderer.discard_device();
        renderer.snapshot({}, 1440, 900, s, art);
        check(renderer.shadow_builds() > builds, "soft shadow masks recover after device loss");
        s.drawer_open = true;
        s.focus_command = Command::none;
        std::vector<Hit> controls;
        renderer.snapshot({}, 360, 700, s, art, 96.f, &controls);
        const Hit* density_hit = nullptr;
        for (const auto& h : controls) if (h.command == Command::toggle_density) density_hit = &h;
        const Hit* top_hit = nullptr;
        if (density_hit) for (const auto& h : controls)
            if (h.rect.contains(density_hit->rect.cx(), density_hit->rect.cy()) && (!top_hit || h.z >= top_hit->z)) top_hit = &h;
        check(density_hit && top_hit && top_hit->command == Command::toggle_density && top_hit->z >= 120,
              "narrow drawer density control is above the dock and receives its own clicks");
        const Hit* playlist_hit = nullptr;
        for (const auto& h : controls) if (h.command == Command::select_playlist && h.index == 0) playlist_hit = &h;
        top_hit = nullptr;
        if (playlist_hit) for (const auto& h : controls)
            if (h.rect.contains(playlist_hit->rect.cx(), playlist_hit->rect.cy()) && (!top_hit || h.z >= top_hit->z)) top_hit = &h;
        check(top_hit && top_hit->command == Command::select_playlist, "drawer background does not intercept playlist selection");
        s = std::move(saved);
    }
    // Regression checks for optimization & interaction bug fixes
    {
        NativeView dview(make_preview_host());
        HWND dhwnd = dview.create(nullptr, {0.f, 0.f, 360.f, 220.f}, false);
        check(dhwnd != nullptr, "short dashboard window creates cleanly");
        auto& ds = dview.state();
        ds.system_reduced_motion = false;
        ds.reduced_motion = false;
        ds.amber_dashboard = true;
        dview.render_now();
        // 1. Short window rename must not trigger std::clamp UB
        dview.invoke(Command::begin_rename_playlist, 0);
        check(ds.renaming_playlist && ds.playlist_scroll >= 0.f,
              "begin_rename_playlist handles short viewport without scroll clamp UB");
        dview.invoke(Command::cancel_rename_playlist);
        // 2. Global search opens cleanly and playlist rename dismisses it
        dview.invoke(Command::open_search);
        check(ds.search_open, "global search overlay opens in short viewport");
        dview.invoke(Command::begin_rename_playlist, 0);
        check(!ds.search_open && ds.renaming_playlist,
              "begin_rename_playlist dismisses open search and activates cleanly");
        dview.invoke(Command::cancel_rename_playlist);
        // 3. F2 does not penetrate open popovers
        dview.invoke(Command::toggle_queue);
        SendMessageW(dhwnd, WM_KEYDOWN, VK_F2, 0);
        check(!ds.renaming_playlist, "F2 does not start playlist rename while queue popover is open");
        dview.invoke(Command::close_popovers);
        // 4. Static toast does not force 10ms active motion; clearing toast invalidates cleanly
        ds.playback.playing = false;
        ds.show_notice(L"已移除", 0.15);
        dview.step(0.20);
        check(ds.status_notice.empty() && ds.status_notice_timer == 0.0,
              "toast expires cleanly on step");
        // 5. Remaining time toggle, queue reorder, track drop to playlist, and media APPCOMMAND
        dview.invoke(Command::toggle_time_remaining);
        check(ds.show_time_remaining, "toggle_time_remaining switches dock total time to remaining mode");
        dview.invoke(Command::toggle_time_remaining);
        check(!ds.show_time_remaining, "toggle_time_remaining switches back to total duration");
        dview.invoke(Command::detail_enqueue, 0);
        if (ds.queue.size() >= 3) {
            const size_t first_id = ds.queue[0].entry_id;
            const size_t second_id = ds.queue[1].entry_id;
            dview.host().execute(Command::queue_reorder, first_id, 2.f, ds, dhwnd, POINT{0, 0});
            check(ds.queue[0].entry_id == second_id && ds.queue[2].entry_id == first_id,
                  "queue_reorder moves queue entry to arbitrary dragged target row");
        }
        if (ds.playlists.size() >= 2 && !ds.albums.empty()) {
            ds.depth = Depth::tracks;
            ds.detail_album_index = 0;
            const size_t before_tracks = ds.playlists[1].track_count;
            dview.host().execute(Command::track_drop_to_playlist, 1, 0.f, ds, dhwnd, POINT{0, 0});
            check(ds.playlists[1].track_count == before_tracks + 1,
                  "track_drop_to_playlist appends dragged track to target sidebar playlist");
        }
        const bool was_paused = ds.playback.paused;
        ds.playback.playing = true;
        SendMessageW(dhwnd, WM_APPCOMMAND, reinterpret_cast<WPARAM>(dhwnd), MAKELPARAM(0, APPCOMMAND_MEDIA_PLAY_PAUSE));
        check(ds.playback.paused != was_paused, "WM_APPCOMMAND media play/pause toggles playback state");
        // 6. Cover lightbox, signal path popover, multi-disc jump, and type-ahead quick jump
        dview.invoke(Command::toggle_cover_lightbox, 0);
        check(ds.cover_lightbox_open && !ds.cover_lightbox_key.empty(), "toggle_cover_lightbox opens cover preview");
        SendMessageW(dhwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!ds.cover_lightbox_open, "Escape closes cover lightbox");
        dview.invoke(Command::toggle_signal_path);
        check(ds.signal_path_open, "toggle_signal_path opens audio signal path popover");
        SendMessageW(dhwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!ds.signal_path_open, "Escape closes audio signal path popover");
        if (!ds.albums.empty()) {
            ds.depth = Depth::tracks;
            ds.detail_album_index = 0;
            auto& multi = ds.albums[0];
            const auto saved_tracks = multi.tracks;
            multi.tracks.resize(24, saved_tracks.front());
            for (size_t i = 0; i < multi.tracks.size(); ++i) multi.tracks[i].disc = (i < 12) ? 1u : 2u;
            multi.invalidate_track_layout();
            ds.detail_scroll = 0.f;
            dview.invoke(Command::jump_to_disc, 2);
            check(ds.detail_scroll > 0.f, "jump_to_disc scrolls multi-disc album directly to target disc");
            multi.tracks = saved_tracks;
            multi.invalidate_track_layout();
        }
        // 7. Artist click no longer opens removed search, ReplayGain cycle, track reorder, mini mode, and 3-line wrapped lyrics render
        if (!ds.albums.empty() && !ds.albums[0].artist.empty()) {
            dview.invoke(Command::filter_by_artist, 0);
            check(!ds.search_open, "filter_by_artist does not open removed search overlay");
        }
        const unsigned rg0 = ds.playback.replaygain_mode;
        dview.invoke(Command::cycle_replaygain);
        check(ds.playback.replaygain_mode == (rg0 + 1u) % 4u, "cycle_replaygain advances ReplayGain mode");
        if (!ds.albums.empty() && ds.albums[0].tracks.size() >= 2) {
            ds.depth = Depth::tracks;
            ds.detail_album_index = 0;
            const std::string t0 = ds.albums[0].tracks[0].id;
            const std::string t1 = ds.albums[0].tracks[1].id;
            dview.host().execute(Command::track_reorder, 0, 1.f, ds, dhwnd, POINT{0, 0});
            check(ds.albums[0].tracks[0].id == t1 && ds.albums[0].tracks[1].id == t0,
                  "track_reorder swaps track order within active playlist album");
        }
        if (ds.albums.size() >= 3) {
            ds.depth = Depth::albums;
            ds.album_mode = AlbumMode::grid;
            ds.favorites_view = false;
            ds.active_sort_mode = 1;
            const std::wstring a0 = ds.albums[0].key;
            const std::wstring a1 = ds.albums[1].key;
            const std::wstring a2 = ds.albums[2].key;
            dview.host().execute(Command::reorder_album, 0, 2.f, ds, dhwnd, POINT{0, 0});
            check(ds.albums[0].key == a1 && ds.albums[1].key == a2 && ds.albums[2].key == a0 && ds.active_sort_mode == -1,
                  "reorder_album moves album order manually on the album wall and clears active sort mode");
            dview.host().execute(Command::reorder_album, 2, 0.f, ds, dhwnd, POINT{0, 0});
            check(ds.albums[0].key == a0 && ds.albums[1].key == a1 && ds.albums[2].key == a2,
                  "reorder_album restores original album wall order cleanly");
        }
        // End-to-end mouse drag-and-drop manual reordering on the album wall (live reflow target, Esc cancel, drop reorder, undo)
        {
            NativeView drag_view(make_preview_host());
            HWND wnd = drag_view.create(nullptr, {40.f, 40.f, 1280.f, 800.f}, false);
            if (wnd) {
                SetWindowPos(wnd, nullptr, 0, 0, 1280, 800, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
                auto& ws = drag_view.state();
                ws.system_reduced_motion = false;
                ws.reduced_motion = false;
                ws.amber_dashboard = true;
                ws.depth = Depth::albums;
                ws.album_mode = AlbumMode::grid;
                ws.favorites_view = false;
                ws.grid_scroll = 0.f;
                ws.active_sort_mode = 0;
                drag_view.renderer().snapshot({}, 1280, 800, ws, {});
                drag_view.render_now();
                RECT cr{};
                GetClientRect(wnd, &cr);
                const float scale = GetDpiForWindow(wnd) / 96.f;
                const auto wl = compute_amber_layout((cr.right - cr.left) / scale, (cr.bottom - cr.top) / scale, ws);
                const float row_h = amber_overview_row_height(wl);
                const float art_sz = row_h - 64.f;
                auto card_pt = [&](int col, int row) {
                    const float cx = wl.overview.x + col * (wl.overview_step + wl.overview_gap) + wl.overview_step * .5f;
                    const float cy = wl.overview.y + 4.f + row * row_h + art_sz * .5f;
                    return MAKELPARAM(static_cast<int>(std::lround(cx * scale)), static_cast<int>(std::lround(cy * scale)));
                };
                if (ws.albums.size() >= 3 && wl.overview_columns >= 3) {
                    const std::wstring k0 = ws.albums[0].key;
                    const std::wstring k1 = ws.albums[1].key;
                    const std::wstring k2 = ws.albums[2].key;
                    // Drag card 0 -> card 2 then press Esc to cancel
                    SendMessageW(wnd, WM_LBUTTONDOWN, MK_LBUTTON, card_pt(0, 0));
                    SendMessageW(wnd, WM_MOUSEMOVE, MK_LBUTTON, card_pt(2, 0));
                    const int d_idx = ws.drag_album_index;
                    const int d_ins = ws.drag_album_insert;
                    check(d_idx == 0 && d_ins == 2,
                          "album wall drag arms source index and computes live target slot");
                    SendMessageW(wnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    SendMessageW(wnd, WM_LBUTTONUP, 0, card_pt(2, 0));
                    check(ws.drag_album_index == -1 && ws.albums[0].key == k0 && ws.depth == Depth::albums,
                          "Esc cancels album wall drag cleanly without reordering");

                    // Drag card 0 -> card 2 and drop to reorder manually (even if catalog_revision advances mid-drag)
                    SendMessageW(wnd, WM_LBUTTONDOWN, MK_LBUTTON, card_pt(0, 0));
                    SendMessageW(wnd, WM_MOUSEMOVE, MK_LBUTTON, card_pt(2, 0));
                    ++ws.catalog_revision;
                    SendMessageW(wnd, WM_LBUTTONUP, 0, card_pt(2, 0));
                    check(ws.depth == Depth::albums && ws.active_sort_mode == -1 &&
                          ws.albums[0].key == k1 && ws.albums[1].key == k2 && ws.albums[2].key == k0 &&
                          ws.focus_command == Command::grid_card && ws.focus_index == 2,
                          "album wall mouse drag-and-drop reorders albums reliably across background catalog refreshes");

                    // Undo restores original order
                    drag_view.invoke(Command::undo_playlist);
                    check(ws.albums[0].key == k0 && ws.albums[1].key == k1 && ws.albums[2].key == k2,
                          "undo_playlist restores album wall order after manual drag reorder");
                }
                drag_view.destroy();
            }
        }
        dview.invoke(Command::toggle_mini_mode);
        check(ds.amber_mini_mode, "toggle_mini_mode enters compact topmost mini player");
        dview.invoke(Command::toggle_mini_mode);
        check(!ds.amber_mini_mode, "toggle_mini_mode restores normal floating window");
        {
            State tri_s = ds;
            tri_s.amber_focus_lyrics = true;
            tri_s.playback.playing = true;
            tri_s.playback.paused = false;
            tri_s.playback.elapsed = 12.5;
            tri_s.playback.duration = 200.0;
            tri_s.show_lyric_trans = true;
            bool syn = false;
            tri_s.lyrics = parse_lrc(
                L"[00:10.00]<00:10.00>这是一段很长很长的多行折行逐字测试歌词用于验证逐行精准着色效果\n"
                L"[00:10.00]Zhe shi yi duan hen chang de romaji\n"
                L"[00:10.00]A long wrapped translated subtitle line\n", &syn);
            tri_s.lyrics_synced = syn;
            ++tri_s.lyrics_revision;
            std::vector<Hit> tri_hits;
            const auto before_cnt = dview.renderer().frame_count();
            dview.renderer().snapshot({}, 640, 480, tri_s, [&](const std::wstring& k) { return dview.host().artwork(k); }, 96.f, &tri_hits, true);
            check(!tri_hits.empty() && dview.renderer().frame_count() >= before_cnt,
                  "three-line wrapped per-character lyric sweep renders cleanly with interactive hits");
        }
        // 8. Unified locate_now_playing button responds across detail, wall, coverflow, and playlist simultaneously
        {
            ds.amber_focus_lyrics = false;
            ds.favorites_view = false;
            ds.playback.playing = true;
            ds.playback.paused = false;
            // Verify hit exists in coverflow, wall, and track detail
            for (int mode = 0; mode < 3; ++mode) {
                ds.depth = (mode == 2) ? Depth::tracks : Depth::albums;
                ds.album_mode = (mode == 1) ? AlbumMode::grid : AlbumMode::coverflow;
                std::vector<Hit> lh;
                dview.renderer().snapshot({}, 1440, 900, ds, [&](const std::wstring& k) { return dview.host().artwork(k); }, 96.f, &lh);
                check(std::any_of(lh.begin(), lh.end(), [](const Hit& h) { return h.command == Command::locate_now_playing; }),
                      "unified locate_now_playing hit is exposed across coverflow wall and detail");
            }
            if (ds.playlists.size() >= 2) {
                dview.invoke(Command::select_playlist, 1);
                ds.depth = Depth::albums;
                ds.album_mode = AlbumMode::coverflow;
                ds.cf.pos = ds.cf.target = 0.0;
                dview.invoke(Command::locate_now_playing);
                check(ds.playlist_index == 0 && !ds.favorites_view,
                      "locate_now_playing switches back to the playing playlist and synchronizes current view");
            }
        }
        // 9. Lightbox input isolation, typeahead T/Backspace, Disc 1 jump, signal path dismissal, and Back navigation
        {
            ds.depth = Depth::tracks;
            ds.detail_album_index = 0;
            ds.favorites_view = false;
            ds.amber_focus_lyrics = false;
            ds.signal_path_open = true;
            dview.invoke(Command::amber_stage);
            check(!ds.signal_path_open, "switching Stage Lyrics dismisses the Signal Path popover");
            dview.invoke(Command::amber_stage);
            if (!ds.albums.empty() && ds.albums[0].tracks.size() >= 3) {
                auto& alb = ds.albums[0];
                alb.tracks[0].disc = 1;
                alb.tracks[1].disc = 2;
                alb.tracks[2].disc = 2;
                alb.invalidate_track_layout();
                ds.detail_scroll = 90.f;
                dview.invoke(Command::jump_to_disc, 1);
                check(ds.detail_scroll == 0.f, "jump_to_disc(1) scrolls to 0 so the Disc 1 header remains visible");
                alb.tracks[0].disc = alb.tracks[1].disc = alb.tracks[2].disc = 1;
                alb.invalidate_track_layout();
            }
            const size_t tracks_before_lb = ds.albums.empty() ? 0 : ds.albums[0].tracks.size();
            ds.focus_track(0);
            dview.invoke(Command::toggle_cover_lightbox, 0);
            SendMessageW(dhwnd, WM_KEYDOWN, VK_DELETE, 0);
            check(ds.cover_lightbox_open && (ds.albums.empty() || ds.albums[0].tracks.size() == tracks_before_lb),
                  "cover lightbox blocks background Delete key from removing tracks");
            dview.invoke(Command::toggle_cover_lightbox);
            // Typing 'b' then 't' mid-typeahead must not toggle theme
            const auto theme_before = ds.amber_options.theme;
            ds.visual_time = 10.0;
            SendMessageW(dhwnd, WM_CHAR, L'b', 0);
            SendMessageW(dhwnd, WM_KEYDOWN, 'T', 0);
            SendMessageW(dhwnd, WM_CHAR, L't', 0);
            check(ds.amber_options.theme == theme_before && ds.typeahead_preview == L"bt",
                  "pressing T during active typeahead extends query without toggling theme");
            SendMessageW(dhwnd, WM_KEYDOWN, VK_BACK, 0);
            check(ds.typeahead_preview == L"b", "Backspace trims active typeahead query");
            // Expire typeahead then verify Backspace returns from Track Detail to Albums
            ds.visual_time = 15.0;
            SendMessageW(dhwnd, WM_KEYDOWN, VK_BACK, 0);
            check(ds.depth == Depth::albums, "Backspace navigates back from Track Detail to Albums");
            ds.depth = Depth::tracks;
            SendMessageW(dhwnd, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 0);
            check(ds.depth == Depth::albums, "mouse XBUTTON1 navigates back from Track Detail to Albums");
            // CoverFlow exposes wrapped flanking cover slots cleanly (no cluttered pagination dots) and glides via shortest wrapped arc
            dview.invoke(Command::amber_gallery);
            ds.cf.pos = ds.cf.target = 0.0;
            std::vector<Hit> cf_hits;
            dview.renderer().snapshot({}, 1440, 900, ds, nullptr, 96.f, &cf_hits);
            const size_t last_alb = ds.albums.size() > 1 ? ds.albums.size() - 1 : 0;
            const auto flank_hit = std::find_if(cf_hits.begin(), cf_hits.end(), [&](const Hit& h) {
                return h.command == Command::coverflow_slot && h.index == last_alb;
            });
            check(flank_hit != cf_hits.end(), "CoverFlow exposes interactive flanking cover slots along wrapped stage");
            if (flank_hit != cf_hits.end() && ds.albums.size() >= 5) {
                dview.invoke(Command::amber_select_album, last_alb);
                check(std::abs(ds.cf.target - (-1.0)) < 0.01,
                      "CoverFlow selects wrapped album along shortest arc");
            }
            // Horizontal wheel / touchpad swipe advances CoverFlow smoothly
            dview.invoke(Command::amber_gallery);
            ds.cf.pos = ds.cf.target = 2.0;
            RECT crc{};
            GetClientRect(dhwnd, &crc);
            POINT hpt{crc.right / 2, crc.bottom / 2};
            ClientToScreen(dhwnd, &hpt);
            SendMessageW(dhwnd, WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(hpt.x, hpt.y));
            check(std::abs(ds.cf.target - 3.0) < 0.01, "WM_MOUSEHWHEEL advances CoverFlow to the next album");
            // Locate button triggers an already-here pulse when playback target is already centered
            ds.reduced_motion = false;
            ds.visual_time = 20.0;
            dview.invoke(Command::locate_now_playing);
            dview.invoke(Command::locate_now_playing);
            check(ds.locate_pulse_until > ds.visual_time && ds.locate_pulse_already_here,
                  "locate button triggers an already-here confirmation pulse when already focused on playing album");
            // Minimum window size enforcement via WM_GETMINMAXINFO
            dview.set_enforce_min_size(true);
            MINMAXINFO mmi{};
            SendMessageW(dhwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi));
            const SIZE expected_min = dview.min_track_size_px();
            check(mmi.ptMinTrackSize.x >= expected_min.cx && mmi.ptMinTrackSize.y >= expected_min.cy &&
                  expected_min.cx >= 600 && expected_min.cy >= 400,
                  "WM_GETMINMAXINFO locks minimum window track size");
            // Embedded child panel locks its host top-level ancestor window via root subclass
            HWND host_frame = CreateWindowExW(0, L"STATIC", L"HostFrame", WS_OVERLAPPEDWINDOW,
                100, 100, 1280, 820, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (host_frame) {
                NativeView child_view(make_preview_host());
                child_view.set_enforce_min_size(true);
                HWND child_hwnd = child_view.create(host_frame, {0.f, 0.f, 1240.f, 760.f}, true);
                ShowWindow(host_frame, SW_SHOWNOACTIVATE);
                MINMAXINFO host_mmi{};
                SendMessageW(host_frame, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&host_mmi));
                const SIZE cmin = child_view.min_track_size_px();
                check(child_hwnd != nullptr && host_mmi.ptMinTrackSize.x >= cmin.cx && host_mmi.ptMinTrackSize.y >= cmin.cy,
                      "embedded Amber panel enforces minimum track size on its host top-level window");
                child_view.destroy();
                DestroyWindow(host_frame);
            }
            // Collapsed lyrics + expanded playlist keeps all visible CoverFlow sleeves overlapped edge-to-edge
            {
                State cf_state = ds;
                cf_state.depth = Depth::albums;
                cf_state.album_mode = AlbumMode::coverflow;
                cf_state.favorites_view = false;
                cf_state.amber_focus_lyrics = false;
                cf_state.lyrics_open = false;
                cf_state.sidebar_collapsed = false;
                cf_state.sidebar_progress = 1.f;
                cf_state.lyrics_visible = false;
                cf_state.lyrics_panel_progress = 0.f;
                cf_state.amber_options.lyrics = true;
                for (bool center_playing : {false, true}) {
                    if (center_playing && !cf_state.albums.empty()) {
                        cf_state.cf.pos = cf_state.cf.target = 0.0;
                        cf_state.playback.album_key = cf_state.albums[0].key;
                        cf_state.playback.playing = true;
                        cf_state.playback.paused = false;
                    } else if (cf_state.albums.size() > 2) {
                        cf_state.cf.pos = cf_state.cf.target = 2.0;
                        cf_state.playback.album_key = cf_state.albums[0].key;
                    }
                    std::vector<Hit> cf_hits;
                    dview.renderer().snapshot({}, 1600, 960, cf_state,
                        [&](const std::wstring& k) { return dview.host().artwork(k); }, 96.f, &cf_hits);
                    std::vector<Rect> slots;
                    for (const auto& h : cf_hits) {
                        if (h.command == Command::coverflow_slot && h.rect.h > 80.f) slots.push_back(h.rect);
                    }
                    std::sort(slots.begin(), slots.end(), [](const Rect& a, const Rect& b) { return a.cx() < b.cx(); });
                    bool flush_aligned = slots.size() >= 3;
                    for (size_t i = 1; i < slots.size(); ++i) {
                        const float gap = slots[i].x - slots[i - 1].right();
                        const bool is_playing_right_edge = center_playing && slots[i - 1].w >= slots[i].w * 1.15f;
                        const float max_gap = is_playing_right_edge ? 44.f : 10.f;
                        if (gap < -1.f || gap > max_gap) flush_aligned = false;
                    }
                    check(flush_aligned, center_playing
                        ? "collapsed lyrics with expanded playlist keeps playing CoverFlow sleeves edge-flush"
                        : "collapsed lyrics with expanded playlist keeps browsing CoverFlow sleeves edge-flush");
                }
            }
        }
        // 10. Destroy hook fires while HWND is still valid (for floating bounds persistence on quit)
        bool destroyed = false;
        bool hwnd_valid_in_destroy = false;
        dview.set_on_destroy([&] {
            destroyed = true;
            hwnd_valid_in_destroy = (dview.window() != nullptr);
        });
        dview.destroy();
        check(destroyed && hwnd_valid_in_destroy, "on_destroy hook fires while NativeView window handle is still valid");

        // 11. Synchronous deletion inside on_destroy_ does not UAF, and tearing down while playlist editor is focused does not commit
        {
            auto ep = std::make_unique<NativeView>(make_preview_host());
            HWND ew = ep->create(nullptr, {0.f, 0.f, 1280.f, 800.f}, false);
            ep->state().amber_dashboard = true;
            const size_t initial_pls = ep->state().playlists.size();
            ep->invoke(Command::open_new_playlist);
            ep->render_now();
            if (HWND ed = GetDlgItem(ew, 4201)) SetWindowTextW(ed, L"ShouldNotCommitOnTeardown");
            bool sync_deleted = false;
            ep->set_on_destroy([&] {
                sync_deleted = true;
                ep.reset();
            });
            DestroyWindow(ew);
            check(sync_deleted && !ep, "synchronous deletion inside on_destroy_ completes without UAF");

            NativeView teardown_view(make_preview_host());
            HWND tw = teardown_view.create(nullptr, {0.f, 0.f, 1280.f, 800.f}, false);
            teardown_view.state().amber_dashboard = true;
            const size_t before_pls = teardown_view.state().playlists.size();
            teardown_view.invoke(Command::open_new_playlist);
            teardown_view.render_now();
            if (HWND ed = GetDlgItem(tw, 4201)) {
                SetWindowTextW(ed, L"UncommittedDraft");
                SetFocus(ed);
            }
            teardown_view.destroy();
            check(teardown_view.state().playlists.size() == before_pls && before_pls == initial_pls,
                  "destroying NativeView while playlist editor is focused does not spuriously commit draft");
        }

        // 12. Theme toggle button removed from sidebar, empty playlist dual import pills, search filter chips, and rapid focus transitions
        {
            NativeView nv(make_preview_host());
            nv.create(nullptr, {0.f, 0.f, 1440.f, 900.f}, false);
            auto& ns = nv.state();
            ns.system_reduced_motion = false;
            ns.reduced_motion = false;
            ns.amber_dashboard = true;
            std::vector<Hit> nhits;
            const AmberLayout wl = compute_amber_layout(1440.f, 900.f, ns);
            check(wl.sidebar_theme_btn.empty(), "sidebar theme toggle button is removed from dashboard layout");
            nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
            check(std::none_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::cycle_theme; }),
                  "dashboard emits no clickable theme toggle button hit target");

            // Search filter chips & rendering
            ns.search_open = true;
            ns.search_filter = 1;
            update_search_results(ns);
            const AmberLayout sl = compute_amber_layout(1440.f, 900.f, ns);
            check(!sl.search_filter_chips[0].empty() && !sl.search_filter_chips[1].empty() && !sl.search_filter_chips[2].empty(),
                  "search popup exposes All, Hi-Res, and Recent filter chips");
            nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
            check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::search_filter && h.index == 1; }),
                  "search filter chip hit targets are active");
            ns.search_open = false;

            // Empty playlist dual onboarding buttons (Add Folder + Add Files) in both Album Wall and CoverFlow modes
            for (AlbumMode empty_mode : {AlbumMode::grid, AlbumMode::coverflow}) {
                State empty_s = ns;
                empty_s.albums.clear();
                empty_s.albums_changed();
                empty_s.album_mode = empty_mode;
                empty_s.depth = Depth::albums;
                nv.renderer().snapshot({}, 1440, 900, empty_s, {}, 96.f, &nhits);
                const auto folder_hit = std::find_if(nhits.begin(), nhits.end(), [](const Hit& h) {
                    return h.command == Command::browse_add_folder && h.index == 0u;
                });
                const auto files_hit = std::find_if(nhits.begin(), nhits.end(), [](const Hit& h) {
                    return h.command == Command::browse_add_files && h.rect.y > 100.f;
                });
                check(folder_hit != nhits.end() && files_hit != nhits.end() &&
                      folder_hit->rect.x > 200.f && folder_hit->rect.y > 100.f &&
                      files_hit->rect.x > 200.f && files_hit->rect.y > 100.f,
                      "empty playlist exposes centered Add Folder and Add Files buttons across view modes");
            }

            // External drag-over stage highlight and sidebar playlist targeting render cleanly in expanded and rail modes
            {
                State drag_s = ns;
                drag_s.external_drag_over = true;
                drag_s.external_drag_playlist = -1;
                nv.renderer().snapshot({}, 1440, 900, drag_s, {}, 96.f, &nhits);
                const bool stage_ok = !nhits.empty();
                drag_s.external_drag_playlist = 0;
                nv.renderer().snapshot({}, 1440, 900, drag_s, {}, 96.f, &nhits);
                const bool pl_ok = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) {
                    return h.command == Command::select_playlist && h.index == 0u;
                });
                drag_s.sidebar_collapsed = true;
                drag_s.sidebar_progress = 0.f;
                nv.renderer().snapshot({}, 1440, 900, drag_s, {}, 96.f, &nhits);
                const bool rail_ok = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) {
                    return h.command == Command::select_playlist && h.index == 0u;
                });
                check(stage_ok && pl_ok && rail_ok,
                      "external drag-over feedback renders cleanly on stage, expanded playlist row, and rail token");
            }

            // Rapid Focus Lyrics <-> Dashboard <-> Wall <-> Detail animated transitions settle cleanly
            ns.reduced_motion = false;
            ns.visual_time = 2.0;
            for (int step = 0; step < 6; ++step) {
                ns.amber_focus_lyrics = (step % 2 == 1);
                ns.album_mode = (step % 3 == 0) ? AlbumMode::grid : AlbumMode::coverflow;
                ns.depth = (step == 4) ? Depth::tracks : Depth::albums;
                ns.visual_time += 0.05;
                nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits, true);
            }
            ns.visual_time += 0.50;
            ns.amber_focus_lyrics = false;
            ns.depth = Depth::albums;
            ns.album_mode = AlbumMode::grid;
            nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits, true);
            check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::grid_card; }),
                  "rapid multi-view transitions settle cleanly without blocking input");

            // CoverFlow automatically follows playback bar track switches across albums (both visible glide and hidden snap)
            {
                nv.invoke(Command::amber_gallery);
                ns.reduced_motion = false;
                const std::wstring start_alb = ns.playback.album_key;
                int guard = 0;
                while (ns.playback.album_key == start_alb && guard++ < 24) {
                    nv.invoke(Command::next_track);
                }
                check(ns.playback.album_key != start_alb, "next_track advances playback to another album");
                for (int step = 0; step < 180; ++step) nv.step(1.0 / 60.0);
                const Album* focused = ns.focused_cf_album();
                check(focused && album_matches_playback(ns, *focused),
                      "CoverFlow glides to the newly playing album when playback switches in the dock");

                // Switch to Album Wall, advance to yet another album, then return to CoverFlow -> immediately on playing album
                nv.invoke(Command::amber_overview);
                const std::wstring second_alb = ns.playback.album_key;
                guard = 0;
                while (ns.playback.album_key == second_alb && guard++ < 24) {
                    nv.invoke(Command::next_track);
                }
                nv.invoke(Command::amber_gallery);
                const Album* after_wall = ns.focused_cf_album();
                check(after_wall && album_matches_playback(ns, *after_wall),
                      "CoverFlow stays synced with playback switches that occurred while viewing Album Wall");

                // Stage Lyrics over CoverFlow: Left/Right seeks playback instead of moving hidden CoverFlow, Enter stays in Stage Lyrics
                nv.invoke(Command::amber_stage);
                const double cf_in_stage = ns.cf.target;
                ns.playback.elapsed = 20.0;
                SendMessageW(nv.window(), WM_KEYDOWN, VK_RIGHT, 0);
                SendMessageW(nv.window(), WM_KEYDOWN, VK_RETURN, 0);
                check(ns.amber_focus_lyrics && std::abs(ns.cf.target - cf_in_stage) < 0.01 && ns.playback.elapsed > 24.0,
                      "Stage Lyrics over CoverFlow seeks on Right arrow and ignores Enter without disturbing CoverFlow");

                // Exiting Stage Lyrics via locate_now_playing is not treated as already-here
                nv.invoke(Command::locate_now_playing);
                check(!ns.amber_focus_lyrics && !ns.locate_pulse_already_here,
                      "locate_now_playing from Stage Lyrics exits cleanly without false already-here pulse");

                // Favorites view header wheel does not scroll hidden CoverFlow behind Favorites
                nv.invoke(Command::toggle_favorites_view);
                const double cf_in_fav = ns.cf.target;
                POINT fav_pt{720, 120};
                ClientToScreen(nv.window(), &fav_pt);
                SendMessageW(nv.window(), WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), MAKELPARAM(fav_pt.x, fav_pt.y));
                check(ns.favorites_view && std::abs(ns.cf.target - cf_in_fav) < 0.01,
                      "wheel over Favorites header does not move hidden CoverFlow");
                nv.invoke(Command::toggle_favorites_view);

                // List Mode view switching, hit targets, track playback, favorite, multi-select, sort, delete, and empty onboarding
                nv.invoke(Command::amber_list);
                check(ns.is_list_view() && ns.album_mode == AlbumMode::list && ns.depth == Depth::albums,
                      "amber_list activates List Mode cleanly");
                ns.list_scroll = 0.f;
                nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
                const bool has_gal = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::amber_gallery; });
                const bool has_ov = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::amber_overview; });
                const bool has_ls = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::amber_list; });
                const bool has_sel = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::track_select && h.index == 0u; });
                const bool has_fav = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::track_fav && h.index == 0u; });
                const bool has_sort = std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::album_sort_menu; });
                check(has_gal && has_ov && has_ls,
                      "List Mode renders 3-icon header switcher hits");
                check(has_sort, "List Mode renders header sort control hit");
                check(has_sel && has_fav,
                      "List Mode renders interactive editorial track row and favorite hits");

                const size_t flat_count_before = flat_playlist_tracks(ns).size();
                check(flat_count_before > 3u, "List Mode preview playlist contains multiple flat tracks");
                const std::string target_id = playlist_track_at(ns, 1)->id;
                nv.invoke(Command::track_play, 1);
                check(ns.playback.track_id == target_id && ns.flat_track_is_current(1),
                      "playing a row in List Mode starts that exact playlist track");

                const bool fav_before = ns.favorites.contains(target_id);
                nv.invoke(Command::track_fav, 1);
                check(ns.favorites.contains(target_id) != fav_before,
                      "toggling favorite in List Mode updates track favorite state");

                ns.select_track_row(0, false, false);
                ns.select_track_row(2, false, true);
                check(ns.selected_track_rows.size() == 3u && ns.track_row_selected(1),
                      "Shift range selection works across flat tracks in List Mode");

                // Regression: playback moving CoverFlow to a different album must not wipe List Mode multi-selection on play/click
                if (ns.albums.size() >= 2) {
                    ns.detail_album_index = 0;
                    ns.detail_album_key = ns.albums[0].key;
                    ns.cf.pos = ns.cf.target = 1.0;
                    nv.invoke(Command::track_play, 1);
                    check(ns.selected_track_rows.size() == 3u && ns.track_row_selected(0) && ns.track_row_selected(2),
                          "List Mode preserves multi-selection when CoverFlow points at a different album");
                }

                // Regression: amber_overview and amber_gallery exit focused lyrics cleanly
                ns.amber_focus_lyrics = true;
                nv.invoke(Command::amber_overview);
                check(!ns.amber_focus_lyrics && ns.album_mode == AlbumMode::grid,
                      "amber_overview exits focused lyrics cleanly");
                ns.amber_focus_lyrics = true;
                nv.invoke(Command::amber_gallery);
                check(!ns.amber_focus_lyrics && ns.album_mode == AlbumMode::coverflow,
                      "amber_gallery exits focused lyrics cleanly");
                nv.invoke(Command::amber_list);

                nv.invoke(Command::sort_tracks, 0);
                check(flat_playlist_tracks(ns).size() == flat_count_before,
                      "sort_tracks sorts flat playlist tracks without dropping entries");

                // List Mode column customization: defaults match Plan C (Artist, Album, Format, Favorite, Duration)
                check(ns.list_columns == kListColDefault &&
                      (ns.list_columns & (kListColArtist | kListColAlbum | kListColFormat | kListColFavorite | kListColDuration)) == kListColDefault &&
                      (ns.list_columns & kListColCover) == 0,
                      "List Mode defaults to Artist, Album, Format, Favorite, Duration");
                nv.invoke(Command::toggle_list_column, 2); // kListColFavorite
                check((ns.list_columns & kListColFavorite) == 0,
                      "toggle_list_column disables Favorite column bit");
                nv.invoke(Command::toggle_list_column, 12); // kListColCover
                nv.invoke(Command::toggle_list_column, 6);  // kListColGenre
                nv.invoke(Command::toggle_list_column, 9);  // kListColSampleSpec
                nv.invoke(Command::toggle_list_column, 10); // kListColBitrate
                nv.invoke(Command::toggle_list_column, 11); // kListColFileSize
                check((ns.list_columns & (kListColCover | kListColGenre | kListColSampleSpec | kListColBitrate | kListColFileSize)) ==
                      (kListColCover | kListColGenre | kListColSampleSpec | kListColBitrate | kListColFileSize),
                      "toggle_list_column enables cover thumbnails and extended list columns");
                ns.list_scroll = 0.f;
                nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
                check(std::none_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::track_fav; }),
                      "disabling Favorite column hides heart hit targets in List Mode");
                check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::list_header_sort && h.index == 0; }) &&
                      std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::list_header_sort && h.index == 1; }),
                      "List Mode exposes clickable column headers for direct sorting");
                nv.invoke(Command::list_header_sort, 1);
                check(ns.active_sort_mode == 1 && !ns.active_sort_desc,
                      "clicking Artist header sorts ascending first");
                nv.invoke(Command::list_header_sort, 1);
                check(ns.active_sort_mode == 1 && ns.active_sort_desc,
                      "clicking active Artist header again toggles descending sort");
                nv.invoke(Command::list_header_sort, 8);
                check(ns.active_sort_mode == 8 && ns.active_sort_desc,
                      "clicking Bitrate header sorts highest first");
                nv.invoke(Command::toggle_list_column, SIZE_MAX);
                check(ns.list_columns == kListColDefault,
                      "toggle_list_column with SIZE_MAX resets List Mode columns to Plan C defaults");

                // Independent Romaji lyrics toggle & timing offset pill rendering
                check(ns.show_lyric_romaji, "Romaji lyrics default to enabled");
                nv.invoke(Command::toggle_lyric_romaji);
                check(!ns.show_lyric_romaji, "toggle_lyric_romaji disables Romaji independently of translations");
                nv.invoke(Command::toggle_lyric_romaji);
                check(ns.show_lyric_romaji, "toggle_lyric_romaji re-enables Romaji");
                ns.user_lyric_offset = 0.5;
                nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
                check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::lyric_offset_earlier; }) &&
                      std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::lyric_offset_reset; }) &&
                      std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::lyric_offset_later; }),
                      "non-zero lyric timing offset exposes inline adjust/reset pill controls");
                ns.user_lyric_offset = 0.0;

                // English UI mode smoke test across List Mode with all columns + CoverFlow + Wall
                ns.amber_options.language = UiLanguage::en;
                ns.list_columns = kListColAll;
                nv.renderer().snapshot({}, 1440, 900, ns, {}, 96.f, &nhits);
                check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::list_header_sort; }),
                      "English UI List Mode renders all 13 columns and interactive sort headers cleanly");
                ns.amber_options.language = UiLanguage::auto_detect;
                ns.list_columns = kListColDefault;

                ns.focus_track(0);
                nv.invoke(Command::delete_track, 0);
                check(flat_playlist_tracks(ns).size() == flat_count_before - 1u,
                      "delete_track removes the targeted row in List Mode");

                // Empty List Mode shows dual Add Folder + Add Files onboarding and hides Sort button
                State empty_list = ns;
                empty_list.albums.clear();
                empty_list.albums_changed();
                nv.renderer().snapshot({}, 1440, 900, empty_list, {}, 96.f, &nhits);
                check(std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::browse_add_folder; }) &&
                      std::any_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::browse_add_files && h.rect.y > 100.f; }) &&
                      std::none_of(nhits.begin(), nhits.end(), [](const Hit& h) { return h.command == Command::album_sort_menu; }),
                      "empty List Mode displays minimalist onboarding and hides Sort button");

                // Hardware media keys arriving via WM_KEYDOWN control playback cleanly when focused
                const std::string id_before_media = ns.playback.track_id;
                SendMessageW(nv.window(), WM_KEYDOWN, VK_MEDIA_NEXT_TRACK, 0);
                const std::string id_after_next = ns.playback.track_id;
                SendMessageW(nv.window(), WM_KEYDOWN, VK_MEDIA_PREV_TRACK, 0);
                const bool was_paused = ns.playback.paused;
                SendMessageW(nv.window(), WM_KEYDOWN, VK_MEDIA_PLAY_PAUSE, 0);
                check(id_after_next != id_before_media &&
                      ns.playback.track_id == id_before_media &&
                      ns.playback.paused != was_paused,
                      "hardware media keys in WM_KEYDOWN advance, return, and toggle playback cleanly");
            }
            nv.destroy();
        }
    }
    NativeView::shutdown();
    CoUninitialize();
    CloseDesktop(desktop);

    std::cout << passed << " native view checks passed\n";
    return 0;
}
