#pragma once

#include "host.h"
#include <algorithm>

namespace amber {

inline void append_submenu(HMENU parent, HMENU child, const wchar_t* label) {
    if (!child) return;
    if (parent && GetMenuItemCount(child) > 0 &&
        AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(child), label)) return;
    DestroyMenu(child);
}

inline std::wstring menu_label(std::wstring_view text) {
    std::wstring label;
    label.reserve(text.size());
    for (const wchar_t c : text) {
        label.push_back(c);
        if (c == L'&') label.push_back(c);
    }
    return label;
}

struct PlaylistMenuOptions {
    bool target = false;
    bool play = false;
    bool rename = false;
    bool add = false;
    bool remove = false;
    bool english = false;
};

inline HMENU create_playlist_menu(PlaylistMenuOptions options) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return nullptr;
    const bool en = options.english;
    auto item = [&](UINT id, const wchar_t* label, bool enabled) {
        AppendMenuW(menu, MF_STRING | (enabled ? 0 : MF_GRAYED), id, label);
    };
    if (options.target) {
        item(1, ui_text(en, L"播放", L"Play"), options.play);
        item(3, ui_text(en, L"添加音乐", L"Add Music"), options.add);
        item(2, ui_text(en, L"重命名\tF2", L"Rename\tF2"), options.rename);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        item(4, ui_text(en, L"删除播放列表", L"Delete Playlist"), options.remove);
    } else {
        item(6, ui_text(en, L"新建播放列表\tCtrl+N", L"New Playlist\tCtrl+N"), true);
        item(5, ui_text(en, L"刷新封面", L"Refresh Artwork"), true);
    }
    return menu;
}

namespace media_menu {
enum : UINT { play = 1, shuffle, favorite, remove, simplify_tags, traditionalize_tags,
              enqueue, new_playlist, play_next, first_playlist = 100 };

template<typename Exists>
std::wstring playlist_name(std::wstring base, Exists exists, bool english = false) {
    if (base.empty()) base = ui_text(english, L"新建播放列表", L"New Playlist");
    std::wstring name = base;
    for (size_t n = 2; name == L"我喜欢" || name == L"Favorites" || exists(name); ++n)
        name = base + L" (" + std::to_wstring(n) + L")";
    return name;
}

struct Options {
    Command context = Command::none;
    bool multiple = false;
    bool liked = false;
    bool can_remove = false;
    bool can_convert_tags = false;
    bool search_result = false;
    bool english = false;

    bool track_shortcuts() const { return context == Command::track_context && !search_result; }
};

inline HMENU create_destinations(const Options& options) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return nullptr;
    const bool en = options.english;
    if (!options.multiple && options.context != Command::album_context)
        AppendMenuW(menu, MF_STRING | (options.liked ? MF_CHECKED : 0), favorite, ui_text(en, L"我喜欢", L"Favorites"));
    AppendMenuW(menu, MF_STRING, new_playlist, ui_text(en, L"新建播放列表", L"New Playlist"));
    return menu;
}

inline void append_actions(HMENU menu, const Options& options, HMENU destinations) {
    const bool album = options.context == Command::album_context;
    const bool en = options.english;
    if (!options.multiple) {
        AppendMenuW(menu, MF_STRING, play, album ? ui_text(en, L"播放专辑", L"Play Album") : ui_text(en, L"从列表播放", L"Play"));
        if (album) AppendMenuW(menu, MF_STRING, shuffle, ui_text(en, L"随机播放", L"Shuffle"));
    }
    AppendMenuW(menu, MF_STRING, play_next, ui_text(en, L"下一首播放", L"Play Next"));
    AppendMenuW(menu, MF_STRING, enqueue,
        options.track_shortcuts() ? ui_text(en, L"加入队尾\tShift+Enter", L"Add to Queue\tShift+Enter")
                                  : ui_text(en, L"加入队尾", L"Add to Queue"));
    append_submenu(menu, destinations, ui_text(en, L"添加到", L"Add To"));
    if (options.can_convert_tags) {
        if (HMENU tags = CreatePopupMenu()) {
            AppendMenuW(tags, MF_STRING, simplify_tags, ui_text(en, L"繁体转简体", L"Traditional to Simplified"));
            AppendMenuW(tags, MF_STRING, traditionalize_tags, ui_text(en, L"简体转繁体", L"Simplified to Traditional"));
            append_submenu(menu, tags, ui_text(en, L"标签转换", L"Convert Tags"));
        }
    }
}

inline void append_removal(HMENU menu, const Options& options) {
    if (options.context == Command::fav_track_context) return;
    if (GetMenuItemCount(menu) > 0) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const bool en = options.english;
    const auto track_label = options.track_shortcuts()
        ? ui_text(en, L"从列表移除\tDelete", L"Remove from Playlist\tDelete")
        : ui_text(en, L"从列表移除", L"Remove from Playlist");
    AppendMenuW(menu, MF_STRING | (options.can_remove ? 0 : MF_GRAYED), remove,
                options.context == Command::album_context ? ui_text(en, L"从列表移除专辑", L"Remove Album") : track_label);
}
} // namespace media_menu

namespace queue_menu {
enum : UINT { play = 1, remove, clear, move_up, move_down };

inline Command show(HWND parent, POINT anchor, size_t row, size_t count, bool english = false) {
    if (!parent || !IsWindow(parent)) return Command::none;
    const HMENU menu = CreatePopupMenu();
    if (!menu) return Command::none;
    const bool en = english;
    AppendMenuW(menu, MF_STRING, play, ui_text(en, L"播放", L"Play"));
    AppendMenuW(menu, MF_STRING | (row == 0 ? MF_GRAYED : 0), move_up, ui_text(en, L"上移\tCtrl+↑", L"Move Up\tCtrl+Up"));
    AppendMenuW(menu, MF_STRING | (count == 0 || row >= count - 1 ? MF_GRAYED : 0), move_down, ui_text(en, L"下移\tCtrl+↓", L"Move Down\tCtrl+Down"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, remove, ui_text(en, L"从队列移除", L"Remove from Queue"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, clear, ui_text(en, L"清空队列", L"Clear Queue"));
    HWND fg = GetAncestor(parent, GA_ROOT);
    SetForegroundWindow(fg ? fg : parent);
    const UINT choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                         anchor.x, anchor.y, parent, nullptr);
    DestroyMenu(menu);
    if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
    switch (choice) {
    case play: return Command::queue_play;
    case move_up: return Command::queue_move_up;
    case move_down: return Command::queue_move_down;
    case remove: return Command::queue_remove;
    case clear: return Command::queue_clear;
    default: return Command::none;
    }
}
} // namespace queue_menu

namespace lyric_menu {
constexpr UINT kFineEarlier = 901;
constexpr UINT kFineLater = 902;
constexpr UINT kFontReset = 903;
constexpr UINT default_font = 1000;
static_assert(static_cast<UINT>(Command::toggle_lyric_romaji) < kFineEarlier,
              "Command enum values must stay below lyric_menu custom command IDs");

inline HMENU create(const State& state, bool real_host, const std::vector<std::wstring>& fonts) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return nullptr;
    const bool en = is_english_ui(state);
    auto item = [](HMENU parent, Command command, const wchar_t* label, UINT flags = 0) {
        AppendMenuW(parent, MF_STRING | flags, static_cast<UINT>(command), label);
    };
    const UINT needs_track = state.playback.track_id.empty() ? MF_GRAYED : 0;
    if (real_host) {
        item(menu, Command::lyrics_search, ui_text(en, L"搜索歌词", L"Find Lyrics"), needs_track);
        item(menu, Command::lyrics_reload, ui_text(en, L"重新获取歌词", L"Reload Lyrics"), needs_track);
    } else {
        item(menu, Command::lyrics_reload, ui_text(en, L"重新获取歌词", L"Reload Lyrics"), needs_track);
    }
    item(menu, Command::toggle_lyrics,
        state.amber_focus_lyrics ? ui_text(en, L"退出沉浸歌词", L"Exit Stage Lyrics") : ui_text(en, L"沉浸歌词", L"Stage Lyrics"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    item(menu, Command::toggle_lyric_trans, ui_text(en, L"双语译文", L"Translations"), state.show_lyric_trans ? MF_CHECKED : 0);
    item(menu, Command::toggle_lyric_romaji, ui_text(en, L"罗马音", L"Romaji"), state.show_lyric_romaji ? MF_CHECKED : 0);
    if (HMENU size_menu = CreatePopupMenu()) {
        const float cur_sz = state.amber_focus_lyrics ? state.focus_lyric_font_size : state.lyric_font_size;
        const float max_sz = state.amber_focus_lyrics ? 60.f : 52.f;
        const float min_sz = state.amber_focus_lyrics ? 24.f : 22.f;
        item(size_menu, Command::lyric_font_larger, ui_text(en, L"放大字号", L"Larger"), cur_sz >= max_sz ? MF_GRAYED : 0);
        item(size_menu, Command::lyric_font_smaller, ui_text(en, L"缩小字号", L"Smaller"), cur_sz <= min_sz ? MF_GRAYED : 0);
        AppendMenuW(size_menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(size_menu, MF_STRING, kFontReset, ui_text(en, L"恢复默认字号", L"Reset Size"));
        append_submenu(menu, size_menu, ui_text(en, L"字号", L"Font Size"));
    }
    if (HMENU family = CreatePopupMenu()) {
        AppendMenuW(family, MF_STRING | (state.lyric_font_family.empty() ? MF_CHECKED : 0), default_font, ui_text(en, L"默认字体", L"Default Font"));
        for (size_t i = 0; i < fonts.size(); ++i)
            AppendMenuW(family, MF_STRING | (state.lyric_font_family == fonts[i] ? MF_CHECKED : 0),
                        default_font + 1 + i, fonts[i].c_str());
        append_submenu(menu, family, ui_text(en, L"字体", L"Font"));
    }
    if (HMENU timing = CreatePopupMenu()) {
        item(timing, Command::lyric_offset_earlier, ui_text(en, L"提前 0.5 秒", L"Earlier 0.5s"), needs_track);
        AppendMenuW(timing, MF_STRING | needs_track, kFineEarlier, ui_text(en, L"提前 0.1 秒", L"Earlier 0.1s"));
        AppendMenuW(timing, MF_STRING | needs_track, kFineLater, ui_text(en, L"延后 0.1 秒", L"Later 0.1s"));
        item(timing, Command::lyric_offset_later, ui_text(en, L"延后 0.5 秒", L"Later 0.5s"), needs_track);
        AppendMenuW(timing, MF_SEPARATOR, 0, nullptr);
        item(timing, Command::lyric_offset_reset, ui_text(en, L"重置偏移", L"Reset Offset"),
            (needs_track || std::abs(state.user_lyric_offset) < 0.01) ? MF_GRAYED : 0);
        std::wstring timing_label = ui_text(en, L"时间偏移", L"Timing Offset");
        if (std::abs(state.user_lyric_offset) >= 0.05) {
            wchar_t buf[32]{};
            swprintf(buf, 32, L" (%+.1fs)", state.user_lyric_offset);
            timing_label += buf;
        }
        append_submenu(menu, timing, timing_label.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    item(menu, Command::lyric_copy_current, ui_text(en, L"复制当前歌词", L"Copy Current Line"), state.lyrics.empty() ? MF_GRAYED : 0);
    if (real_host) {
        item(menu, Command::lyrics_import_lrc, ui_text(en, L"导入本地歌词", L"Import Local Lyrics"), needs_track);
        item(menu, Command::lyrics_save_local, ui_text(en, L"保存到本地", L"Save to Local"), state.lyrics_raw.empty() ? MF_GRAYED : 0);
    }
    return menu;
}

inline void show(Host& host, HWND parent, POINT anchor, State& state, std::weak_ptr<int> alive = {}) {
    if (!parent || !IsWindow(parent)) return;
    static bool s_in_menu = false;
    if (s_in_menu) return;
    struct ReentryGuard { bool& f; ~ReentryGuard() { f = false; } } guard{s_in_menu};
    s_in_menu = true;
    static const std::vector<std::wstring> fonts = [&] {
        std::vector<std::wstring> list;
        if (HDC dc = GetDC(nullptr)) {
            for (const auto* name : {L"MiSans", L"HarmonyOS Sans SC", L"PingFang SC", L"Source Han Sans SC",
                                     L"Noto Sans CJK SC", L"Microsoft YaHei", L"DengXian", L"KaiTi", L"FangSong", L"STSong"}) {
                LOGFONTW font{};
                font.lfCharSet = DEFAULT_CHARSET;
                wcsncpy_s(font.lfFaceName, name, _TRUNCATE);
                bool found = false;
                EnumFontFamiliesExW(dc, &font, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM data) -> int {
                    *reinterpret_cast<bool*>(data) = true;
                    return 0;
                }, reinterpret_cast<LPARAM>(&found), 0);
                if (found) list.emplace_back(name);
            }
            ReleaseDC(nullptr, dc);
        }
        return list;
    }();
    const bool has_alive_token = !alive.expired();
    const std::string opened_track_id = state.playback.track_id;
    const bool opened_focus_lyrics = state.amber_focus_lyrics;
    HMENU menu = create(state, host.is_real_host(), fonts);
    if (!menu) return;
    HWND fg = GetAncestor(parent, GA_ROOT);
    SetForegroundWindow(fg ? fg : parent);
    const UINT choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                         anchor.x, anchor.y, parent, nullptr);
    DestroyMenu(menu);
    if ((has_alive_token && alive.expired()) || !IsWindow(parent)) return;
    PostMessageW(parent, WM_NULL, 0, 0);
    if (!choice) return;
    if (choice == kFineEarlier) {
        if (state.playback.track_id != opened_track_id) return;
        host.execute(Command::lyric_offset_earlier, 0, 0.1f, state, parent, anchor);
        return;
    }
    if (choice == kFineLater) {
        if (state.playback.track_id != opened_track_id) return;
        host.execute(Command::lyric_offset_later, 0, 0.1f, state, parent, anchor);
        return;
    }
    if (choice == kFontReset) {
        if (opened_focus_lyrics) state.focus_lyric_font_size = 38.f;
        else state.lyric_font_size = 38.f;
        host.save_settings(state);
        return;
    }
    if (choice >= default_font) {
        const size_t offset = choice - default_font;
        if (offset > fonts.size()) return;
        state.lyric_font_family = offset ? fonts[offset - 1] : L"";
        host.save_settings(state);
        const bool en = is_english_ui(state);
        state.show_notice(offset
            ? (std::wstring(ui_text(en, L"歌词字体已切换为 ", L"Lyrics font ")) + state.lyric_font_family)
            : std::wstring(ui_text(en, L"已恢复默认歌词字体", L"Default lyrics font restored")), 1.6);
        return;
    }
    const auto command = static_cast<Command>(choice);
    switch (command) {
    case Command::toggle_lyrics:
        state.amber_focus_lyrics = !state.amber_focus_lyrics;
        if (state.amber_focus_lyrics) state.amber_options.lyrics = state.lyrics_visible = true;
        state.lyrics_scroll = 0.f;
        state.queue_open = false;
        break;
    case Command::toggle_lyric_trans:
        state.amber_options.translated_lyrics = state.show_lyric_trans = !state.show_lyric_trans;
        host.save_settings(state);
        state.show_notice(state.show_lyric_trans
            ? ui_text(state, L"已显示双语译文", L"Translations shown")
            : ui_text(state, L"已隐藏双语译文", L"Translations hidden"), 1.6);
        break;
    case Command::toggle_lyric_romaji:
        state.amber_options.romaji_lyrics = state.show_lyric_romaji = !state.show_lyric_romaji;
        host.save_settings(state);
        state.show_notice(state.show_lyric_romaji
            ? ui_text(state, L"已显示罗马音", L"Romaji shown")
            : ui_text(state, L"已隐藏罗马音", L"Romaji hidden"), 1.6);
        break;
    case Command::lyric_font_larger:
    case Command::lyric_font_smaller: {
        const float delta = (command == Command::lyric_font_larger ? 2.f : -2.f);
        if (opened_focus_lyrics) {
            state.focus_lyric_font_size = std::clamp(state.focus_lyric_font_size + delta, 24.f, 60.f);
        } else {
            state.lyric_font_size = std::clamp(state.lyric_font_size + delta, 22.f, 52.f);
        }
        host.save_settings(state);
        break;
    }
    case Command::lyric_copy_current: {
        if (state.lyrics.empty() || state.playback.track_id != opened_track_id) break;
        double sweep = 0.0;
        const int idx = state.lyrics_synced
            ? active_lyric_index(state.lyrics, std::max(0.0, state.playback.elapsed - state.user_lyric_offset),
                                 sweep, state.playback.duration)
            : 0;
        if (idx < 0 || static_cast<size_t>(idx) >= state.lyrics.size()) break;
        const auto& line = state.lyrics[static_cast<size_t>(idx)];
        std::wstring text = line.orig;
        if (state.show_lyric_trans && !line.trans.empty()) {
            if (!text.empty()) text += L"\r\n";
            text += line.trans;
        }
        bool copied = false;
        if (!text.empty() && OpenClipboard(parent)) {
            EmptyClipboard();
            const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                if (void* ptr = GlobalLock(mem)) {
                    memcpy(ptr, text.c_str(), bytes);
                    GlobalUnlock(mem);
                    if (SetClipboardData(CF_UNICODETEXT, mem)) copied = true;
                    else GlobalFree(mem);
                } else {
                    GlobalFree(mem);
                }
            }
            CloseClipboard();
        }
        if (copied) state.show_notice(ui_text(state, L"已复制当前歌词", L"Lyric copied"), 1.5);
        break;
    }
    case Command::lyric_offset_earlier:
    case Command::lyric_offset_later:
    case Command::lyric_offset_reset:
    case Command::lyrics_save_local:
    case Command::lyrics_import_lrc:
    case Command::lyrics_reload:
    case Command::lyrics_search:
        if (state.playback.track_id != opened_track_id) break;
        host.execute(command, 0, 0.f, state, parent, anchor);
        break;
    default:
        host.execute(command, 0, 0.f, state, parent, anchor);
        break;
    }
}
} // namespace lyric_menu

} // namespace amber
