#include <foobar2000/SDK/foobar2000.h>
#include <columns_ui-sdk/ui_extension.h>
#include <columns_ui-sdk/columns_ui.h>

#include "../core/model.h"
#include "../host/host.h"
#include "../host/context_menu.h"
#include "../host/eslyric.h"
#include "../host/persistence.h"
#include "../render/renderer.h"
#include "../views/native_view.h"
#include "../version.h"

#include <chrono>
#include <algorithm>
#include <array>
#include <cmath>
#include <psapi.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
#include <functional>
#include <initializer_list>

DECLARE_COMPONENT_VERSION("Nora Host Checks", NORA_NATIVE_VERSION, "Isolated integration checks.");
VALIDATE_COMPONENT_FILENAME("foo_nora_checks.dll");

namespace {

const GUID kAmberPanelGuid = {0x815ca598, 0x4616, 0x45e5, {0x9e, 0x04, 0x2d, 0x86, 0x34, 0xe0, 0x4c, 0xd1}};
const GUID kAmberPreferencesGuid = {0xd514c366, 0xf4f9, 0x41af, {0x99, 0xa8, 0xf5, 0x57, 0xbf, 0xd3, 0x63, 0xd1}};
constexpr int kPreferencesThemeControl = 4101;
constexpr int kPreferencesReferenceControl = 4111;

class HostPreferencesCallback : public preferences_page_callback {
public:
    FB2K_MAKE_SERVICE_INTERFACE(HostPreferencesCallback, preferences_page_callback);
public:
    void on_state_changed() override {}
};
const GUID HostPreferencesCallback::class_guid = {
    0x1f90670a, 0x2de3, 0x4b75, {0xa8, 0x1d, 0xbe, 0x92, 0x63, 0x1c, 0x8d, 0xbf}};

struct CheckItem {
    std::string name;
    bool passed = false;
};

class SelectionCommand : public contextmenu_item_simple {
public:
    static inline std::vector<std::string> files;
    unsigned get_num_items() override { return 2; }
    void get_item_name(unsigned index, pfc::string_base& name) override {
        name = index == 0 ? "Nora selection check" : "Nora hidden selection check";
    }
    bool get_item_description(unsigned, pfc::string_base&) override { return false; }
    GUID get_item_guid(unsigned index) override {
        return {0x2b89a73d, 0x4710, 0x4f92, {0x93, 0x8b, 0x64, 0xe6, 0x18, 0xe0, 0x8a, static_cast<BYTE>(0x14 + index)}};
    }
    GUID get_parent() override { return contextmenu_groups::root; }
    t_enabled_state get_enabled_state(unsigned index) override { return index == 0 ? DEFAULT_ON : DEFAULT_OFF; }
    void context_command(unsigned, metadb_handle_list_cref items, const GUID&) override {
        files.clear();
        for (size_t i = 0; i < items.get_count(); ++i)
            files.push_back(amber::media_id(items[i]->get_path(), items[i]->get_subsong_index()));
    }
};
static contextmenu_item_factory_t<SelectionCommand> selection_command;

void modified_key(HWND window, UINT key, std::initializer_list<BYTE> modifiers, UINT message = WM_KEYDOWN) {
    std::array<BYTE, 256> original{};
    GetKeyboardState(original.data());
    auto keys = original;
    for (BYTE modifier : modifiers) keys[modifier] |= 0x80;
    SetKeyboardState(keys.data());
    SendMessageW(window, message, key, 0);
    SetKeyboardState(original.data());
}

struct MenuProbe {
    HWND owner{};
    UINT choice{};
    bool opened = false;
    bool play_enabled = false;
    bool labels_valid = true;
    int target_position = -1;
    int child_position = -1;
    std::wstring submenu;
    std::wstring command_label;
    std::map<std::wstring, std::vector<std::wstring>> children;
    std::vector<std::wstring> labels;
    std::vector<UINT> selected;
    bool dispatched = false;
    bool timed_out = false;
    std::function<void()> before_choice;
    std::function<bool()> ready_to_choose;
    size_t count_label(std::wstring_view caption) const {
        return std::count_if(labels.begin(), labels.end(), [&](const auto& label) {
            return std::wstring_view(label).substr(0, label.find(L'\t')) == caption;
        });
    }
    static inline MenuProbe* active = nullptr;
    static BOOL CALLBACK find_popup(HWND window, LPARAM data) {
        wchar_t name[32]{};
        if (!IsWindowVisible(window) || !GetClassNameW(window, name, 32) || std::wstring_view(name) != L"#32768")
            return TRUE;
        const HMENU menu = reinterpret_cast<HMENU>(SendMessageW(window, MN_GETHMENU, 0, 0));
        if (!IsMenu(menu)) return TRUE;
        *reinterpret_cast<HMENU*>(data) = menu;
        return FALSE;
    }
    void inspect_and_choose(HMENU menu) {
        opened = true;
        play_enabled = !(GetMenuState(menu, 1, MF_BYCOMMAND) & (MF_DISABLED | MF_GRAYED));
        int item_position = 0;
        for (int i = 0; i < GetMenuItemCount(menu); ++i) {
            MENUITEMINFOW info{sizeof(info)};
            info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
            if (!GetMenuItemInfoW(menu, i, TRUE, &info) || (info.fType & MFT_SEPARATOR)) continue;
            wchar_t label[128]{};
            GetMenuStringW(menu, i, label, 128, MF_BYPOSITION);
            if (*label) {
                labels.emplace_back(label);
                labels_valid &= std::wstring_view(label).find(L"??") == std::wstring_view::npos;
            }
            std::wstring caption(label);
            std::erase(caption, L'&');
            const bool match = command_label.empty() ? info.wID == choice : caption == command_label;
            if (submenu.empty() && !info.hSubMenu && match && !(info.fState & MFS_DISABLED))
                target_position = item_position;
            if (const HMENU sub = info.hSubMenu) {
                auto& entries = children[label];
                for (int j = 0; j < GetMenuItemCount(sub); ++j) {
                    MENUITEMINFOW entry{sizeof(entry)};
                    entry.fMask = info.fMask;
                    if (!GetMenuItemInfoW(sub, j, TRUE, &entry) || (entry.fType & MFT_SEPARATOR)) continue;
                    if (submenu == label && !entry.hSubMenu && entry.wID == choice && !(entry.fState & MFS_DISABLED)) {
                        target_position = item_position;
                        child_position = static_cast<int>(entries.size());
                    }
                    wchar_t child[256]{};
                    GetMenuStringW(sub, j, child, 256, MF_BYPOSITION);
                    entries.emplace_back(child);
                }
            }
            ++item_position;
        }
        auto key = [&](UINT vk) { PostMessageW(owner, WM_KEYDOWN, vk, 0); };
        dispatched = true;
        if (target_position < 0) {
            key(VK_ESCAPE);
            return;
        }
        // A newly opened root popup has no highlighted item.
        for (int i = 0; i <= target_position; ++i) key(VK_DOWN);
        if (child_position >= 0) {
            key(VK_RIGHT);
            key(VK_HOME);
            for (int i = 0; i < child_position; ++i) key(VK_DOWN);
        }
        key(VK_RETURN);
    }
    static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp) {
        if (code >= 0 && active) {
            const auto* message = reinterpret_cast<CWPSTRUCT*>(lp);
            if (message->hwnd == active->owner && message->message == WM_MENUSELECT)
                active->selected.push_back(LOWORD(message->wParam));
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    void run(const std::function<void()>& open) {
        active = this;
        HHOOK handle = SetWindowsHookExW(WH_CALLWNDPROC, hook, nullptr, GetCurrentThreadId());
        // SDK popups use TPM_NONOTIFY, so read the visible Windows menu itself.
        const UINT_PTR poll = SetTimer(nullptr, 0, 100, [](HWND, UINT, UINT_PTR, DWORD) {
            if (!active || active->opened) return;
            HMENU menu = nullptr;
            EnumThreadWindows(GetCurrentThreadId(), find_popup, reinterpret_cast<LPARAM>(&menu));
            if (!menu) return;
            if (active->before_choice) {
                auto prepare = std::move(active->before_choice);
                active->before_choice = {};
                prepare();
            }
            if (!active->ready_to_choose || active->ready_to_choose()) active->inspect_and_choose(menu);
        });
        const UINT_PTR timeout = SetTimer(nullptr, 0, 2000, [](HWND, UINT, UINT_PTR id, DWORD) {
            KillTimer(nullptr, id);
            if (active) active->timed_out = true;
            EndMenu();
        });
        open();
        KillTimer(nullptr, timeout);
        KillTimer(nullptr, poll);
        UnhookWindowsHookEx(handle);
        active = nullptr;
        std::ofstream trace(amber::preferences::profile_dir() / "menu-probe.log", std::ios::app);
        trace << "choice=" << choice << " position=" << target_position << " dispatch=" << dispatched << " timeout=" << timed_out << " selected=";
        for (auto id : selected) trace << id << ',';
        trace << '\n';
        for (const auto& label : labels) {
            trace << "  " << pfc::stringcvt::string_utf8_from_wide(label.c_str()).get_ptr();
            if (auto it = children.find(label); it != children.end()) {
                for (const auto& entry : it->second)
                    trace << " | " << pfc::stringcvt::string_utf8_from_wide(entry.c_str()).get_ptr();
            }
            trace << '\n';
        }
    }
};

struct PropertiesProbe {
    static inline HWND dialog = nullptr;

    static BOOL CALLBACK find_dialog(HWND window, LPARAM) {
        if (!IsWindowVisible(window)) return TRUE;
        wchar_t caption[256]{};
        GetWindowTextW(window, caption, 256);
        const std::wstring_view title(caption);
        if (title.find(L"属性") == title.npos && title.find(L"Properties") == title.npos) return TRUE;
        dialog = window;
        PostMessageW(window, WM_CLOSE, 0, 0);
        return FALSE;
    }

    static void CALLBACK poll(HWND, UINT, UINT_PTR, DWORD) {
        if (!dialog) EnumThreadWindows(GetCurrentThreadId(), find_dialog, 0);
    }
};

void capture_preferences(HWND window, const std::filesystem::path& path) {
    RECT client{};
    GetClientRect(window, &client);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (dc && bitmap && pixels) {
        const HGDIOBJ previous = SelectObject(dc, bitmap);
        FillRect(dc, &client, GetSysColorBrush(COLOR_WINDOW));
        SendMessageW(window, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        GdiFlush();
        BITMAPFILEHEADER header{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
        const DWORD size = client.right * client.bottom * 4;
        header.bfSize = header.bfOffBits + size;
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(&header), sizeof(header));
        file.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(BITMAPINFOHEADER));
        file.write(static_cast<const char*>(pixels), size);
        SelectObject(dc, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
}

std::string portable_track_key(const amber::Track& track) {
    const auto profile = amber::preferences::profile_dir();
    const auto portable_root = profile.parent_path().parent_path();
    std::error_code error;
    const auto relative = std::filesystem::relative(std::filesystem::path(track.path), portable_root, error);
    if (error || relative.empty() || relative.begin()->wstring() == L"..") return {};

    const auto encoded = relative.generic_u8string();
    std::string key = "portable:";
    key.append(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    key += "#" + std::to_string(track.subsong);
    return key;
}

std::array<double, 3> artwork_average_color(const amber::Pixels* pixels) {
    std::array<double, 3> average{};
    if (!pixels || pixels->width == 0 || pixels->height == 0 ||
        pixels->bgra.size() < size_t(pixels->width) * pixels->height * 4) return average;
    std::array<uint64_t, 3> sums{};
    const size_t count = size_t(pixels->width) * pixels->height;
    for (size_t i = 0; i < count; ++i) {
        sums[0] += pixels->bgra[i * 4 + 2];
        sums[1] += pixels->bgra[i * 4 + 1];
        sums[2] += pixels->bgra[i * 4];
    }
    for (size_t channel = 0; channel < average.size(); ++channel)
        average[channel] = static_cast<double>(sums[channel]) / count;
    return average;
}

double artwork_color_distance(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    double distance = 0.0;
    for (size_t channel = 0; channel < a.size(); ++channel)
        distance += std::abs(a[channel] - b[channel]);
    return distance / a.size();
}

std::mutex g_lyric_log_mutex;
std::filesystem::path g_lyric_log_path;

class LyricCheckLog : public console_receiver {
public:
    void print(const char* message, t_size size) override {
        if (!message) return;
        if (size == pfc::infinite_size) size = std::char_traits<char>::length(message);
        const std::string_view text(message, size);
        if (text.find("ESLyric") == std::string_view::npos) return;
        std::lock_guard lock(g_lyric_log_mutex);
        if (g_lyric_log_path.empty()) return;
        std::ofstream file(g_lyric_log_path, std::ios::binary | std::ios::app);
        file.write(message, size);
        file << '\n';
    }
};
static service_factory_single_t<LyricCheckLog> g_lyric_check_log;

class HostCheckRunner : public initquit {
public:
    void on_init() override {
        auto dir = amber::preferences::profile_dir();
        if (dir.empty()) return;
        if (std::filesystem::exists(dir / "bootstrap-cui-nora")) {
            dir_ = dir;
            bootstrap_cui_ = true;
            timer_wnd_ = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
            SetWindowLongPtrW(timer_wnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetWindowLongPtrW(timer_wnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HostCheckRunner::wnd_proc));
            SetTimer(timer_wnd_, 1, 350, nullptr);
            return;
        }
        if (!std::filesystem::exists(dir / "run-host-checks")) return;
        dir_ = dir;
        if (std::filesystem::exists(dir_ / "check-eslyric")) {
            std::lock_guard lock(g_lyric_log_mutex);
            g_lyric_log_path = dir_ / "eslyric-console.txt";
        }
        relocated_ = std::filesystem::exists(dir_ / "relocation-stage");

        timer_wnd_ = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(timer_wnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowLongPtrW(timer_wnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HostCheckRunner::wnd_proc));
        SetTimer(timer_wnd_, 1, 200, nullptr);
    }

    void on_quit() override {
        {
            std::lock_guard lock(g_lyric_log_mutex);
            g_lyric_log_path.clear();
        }
        if (timer_wnd_) {
            KillTimer(timer_wnd_, 1);
            DestroyWindow(timer_wnd_);
            timer_wnd_ = nullptr;
        }
        if (view_ && !dir_.empty() && std::filesystem::exists(dir_ / "relocation-stage")) {
            const auto* album = view_->state().detail_album();
            const std::string anchor = album && !album->tracks.empty()
                ? portable_track_key(album->tracks.front()) : std::string{};
            std::ofstream shutdown_anchor(dir_ / "shutdown-browse-anchor", std::ios::binary | std::ios::trunc);
            shutdown_anchor << anchor;
            std::ofstream expected_anchor(dir_ / "expected-browse-anchor", std::ios::binary | std::ios::trunc);
            expected_anchor << anchor;
        }
        view_.reset();
    }

private:
    static double cpu_ms() {
        FILETIME creation{}, exit{}, kernel{}, user{};
        GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
        ULARGE_INTEGER k{}, u{};
        k.LowPart = kernel.dwLowDateTime; k.HighPart = kernel.dwHighDateTime;
        u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
        return (k.QuadPart + u.QuadPart) / 10000.0;
    }

    static double memory_mb() {
        PROCESS_MEMORY_COUNTERS counters{};
        counters.cb = sizeof(counters);
        GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
        return counters.WorkingSetSize / (1024.0 * 1024.0);
    }

    static double percentile(std::vector<double> values, double q) {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[static_cast<size_t>((values.size() - 1) * q)];
    }

    void write_metrics() {
        std::ofstream out(dir_ / "window-performance.json", std::ios::binary);
        const auto& t = view_->timings();
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - measure_start_).count();
        out << "{\n  \"duration_seconds\": " << seconds
            << ",\n  \"frames\": " << t.draw_ms.size()
            << ",\n  \"input_samples\": " << t.input_ms.size()
            << ",\n  \"cpu_ms\": " << cpu_ms() - cpu_start_
            << ",\n  \"cpu_percent_one_core\": " << (cpu_ms() - cpu_start_) / (seconds * 10.0)
            << ",\n  \"working_set_start_mb\": " << memory_start_
            << ",\n  \"working_set_end_mb\": " << memory_mb()
            << ",\n  \"working_set_peak_mb\": " << memory_peak_
            << ",\n  \"device_worker_ms\": " << view_->renderer().device_worker_ms()
            << ",\n  \"device_ui_ms\": " << view_->renderer().device_ui_ms()
            << ",\n  \"view_create_ms\": " << create_ms_;
        auto series = [&](const char* name, const std::vector<double>& values) {
            out << ",\n  \"" << name << "\": {\"p50\": " << percentile(values, .50)
                << ", \"p95\": " << percentile(values, .95) << ", \"p99\": " << percentile(values, .99)
                << ", \"max\": " << percentile(values, 1.0) << ", \"samples\": [";
            for (size_t i = 0; i < values.size(); ++i) { if (i) out << ','; out << values[i]; }
            out << "]}";
        };
        series("frame_interval_ms", t.frame_intervals);
        series("draw_ms", t.draw_ms);
        series("input_to_present_return_ms", t.input_ms);
        out << ",\n  \"measurement\": \"Real foobar2000 window on a private desktop. Present return cadence and input dispatch to paint completion, not physical display latency. Includes idle gaps and scene changes. CPU covers the whole host process.\"\n}\n";
    }

    bool prepare_showcase_playlists() {
        auto pm = playlist_manager::get();
        if (pm->get_playlist_count() == 0) return false;
        const size_t original_count = pm->playlist_get_item_count(0);
        if (original_count == 0) return false;
        std::vector<metadb_handle_ptr> source;
        source.reserve(original_count);
        for (size_t i = 0; i < original_count; ++i) source.push_back(pm->playlist_get_item_handle(0, i));

        bool ready = pm->playlist_rename(0, "UI space and motion", pfc::infinite_size);
        metadb_handle_list additional;
        for (size_t i = original_count; i < 42; ++i) additional.add_item(source[i % source.size()]);
        if (additional.get_count() > 0)
            ready = pm->playlist_add_items(0, additional, pfc::bit_array_false()) && ready;

        for (size_t i = 0; i < 7; ++i) {
            const std::string name = "Playlist 0" + std::to_string(i);
            const size_t index = pm->create_playlist(name.c_str(), name.size(), pfc::infinite_size);
            if (index == pfc::infinite_size) {
                ready = false;
                continue;
            }
            metadb_handle_list one;
            one.add_item(source[(i * 2) % source.size()]);
            ready = pm->playlist_add_items(index, one, pfc::bit_array_false()) && ready;
        }
        pm->set_active_playlist(0);
        view_->host().refresh(view_->state());
        return ready;
    }

    void check_playlist_context() {
        KillTimer(timer_wnd_, 1);
        auto pm = playlist_manager::get();
        auto pm5 = playlist_manager_v5::get();
        auto& state = view_->state();
        const HWND window = view_->window();
        const auto active_id = state.active_playlist_id;
        const size_t target = pm->create_playlist("Menu target", pfc::infinite_size, pfc::infinite_size);
        const GUID target_guid = pm5->playlist_get_guid(target);
        view_->host().refresh(state);
        state.sidebar_collapsed = true;
        state.lyrics_open = true;
        view_->render_now();
        auto open_row = [&](size_t index) {
            state.focus_command = amber::Command::select_playlist;
            state.focus_index = index;
            RECT bounds{};
            GetClientRect(window, &bounds);
            const float scale = GetDpiForWindow(window) / 96.f;
            const auto layout = amber::compute_amber_layout(bounds.right / scale, bounds.bottom / scale, state);
            state.playlist_scroll = std::max(0.f, (index + 1) * layout.playlist_step - layout.playlist_rows.h);
            view_->render_now();
            SendMessageW(window, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window), MAKELPARAM(-1, -1));
        };
        MenuProbe cancel{window, 0};
        cancel.run([&] { open_row(target); });
        record(cancel.opened && cancel.labels_valid && !cancel.play_enabled && state.active_playlist_id == active_id &&
            !state.renaming_playlist, "playlist keyboard context targets the row, disables empty playback and cancels without navigation");
        record(cancel.labels == std::vector<std::wstring>{L"播放", L"添加音乐", L"重命名\tF2", L"删除播放列表"},
               "the playlist row menu contains only actions for that playlist");
        std::ofstream menu_report(dir_ / "playlist-menu.json");
        menu_report << "[";
        for (size_t i = 0; i < cancel.labels.size(); ++i) {
            std::string label = pfc::stringcvt::string_utf8_from_wide(cancel.labels[i].c_str()).get_ptr();
            std::replace(label.begin(), label.end(), '\t', ' ');
            menu_report << (i ? "," : "") << '"' << label << '"';
        }
        menu_report << "]\n";
        MenuProbe rename{window, 2};
        rename.run([&] { open_row(target); });
        HWND editor = GetDlgItem(window, 4201);
        record(rename.opened && state.renaming_playlist && !state.sidebar_collapsed && editor && GetFocus() == editor &&
            state.active_playlist_id == active_id, "playlist context rename expands the collapsed sidebar and focuses a native editor");
        if (editor) {
            capture_preferences(editor, dir_ / "native-playlist-rename.bmp");
            SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"菜单重命名验证"));
            view_->invoke(amber::Command::reorder_playlist, target, static_cast<float>(target - 1));
            SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
            const auto renamed = pm5->find_playlist_by_guid(target_guid);
            pfc::string8 name;
            pm->playlist_get_name(renamed, name);
            record(std::wstring(pfc::stringcvt::string_wide_from_utf8(name.c_str()).get_ptr()) == L"菜单重命名验证" && !state.renaming_playlist,
                "real playlist rename commits Unicode to the original playlist after reordering");
            view_->invoke(amber::Command::reorder_playlist, renamed, static_cast<float>(target));
        }
        const auto previous_depth = state.depth;
        const auto previous_detail_key = state.detail_album_key;
        state.depth = amber::Depth::tracks;
        state.detail_album_key = state.albums.front().key;
        const auto detail_key = state.detail_album_key;
        MenuProbe remove{window, 4};
        remove.run([&] { open_row(pm5->find_playlist_by_guid(target_guid)); });
        record(remove.opened && pm5->find_playlist_by_guid(target_guid) >= pm->get_playlist_count() &&
            state.active_playlist_id == active_id && state.depth == amber::Depth::tracks && state.detail_album_key == detail_key,
            "playlist menu deletion removes its target and preserves the current playlist and album view");
        state.depth = previous_depth;
        state.detail_album_key = previous_detail_key;
        state.lyrics_open = false;
        view_->host().refresh(state);
        MenuProbe blank{window, 6};
        blank.run([&] {
            RECT client{};
            GetClientRect(window, &client);
            const float scale = GetDpiForWindow(window) / 96.f;
            const auto layout = amber::compute_amber_layout(client.right / scale, client.bottom / scale, state);
            view_->render_now();
            SendMessageW(window, WM_RBUTTONUP, 0, MAKELPARAM(
                static_cast<int>(layout.playlist_panel.cx() * scale), static_cast<int>((layout.playlist_panel.bottom() - 4.f) * scale)));
        });
        record(blank.opened && blank.labels == std::vector<std::wstring>{L"新建播放列表\tCtrl+N", L"刷新封面"} && state.creating_playlist,
            "blank library right click opens playlist creation instead of an unrelated row menu");
        view_->invoke(amber::Command::cancel_new_playlist);
        state.focus_command = amber::Command::none;
        state.playlist_scroll = 0.f;
        view_->host().refresh(state);
        SetTimer(timer_wnd_, 1, 200, nullptr);
    }

    void check_media_menus() {
        KillTimer(timer_wnd_, 1);
        auto pm = playlist_manager::get();
        auto& state = view_->state();
        const HWND window = view_->window();
        auto open_focused = [&](amber::Command command, size_t index) {
            view_->render_now();
            state.focus_command = command;
            state.focus_index = index;
            SendMessageW(window, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window), MAKELPARAM(-1, -1));
        };

        view_->invoke(amber::Command::amber_overview);
        view_->render_now();
        view_->step(.25);
        MenuProbe album{window, 0};
        album.run([&] { open_focused(amber::Command::grid_card, 0); });
        record(!album.labels.empty() && album.labels.front() == L"播放专辑" && album.labels.back() == L"从列表移除专辑" &&
               album.count_label(L"下一首播放") == 1 && album.count_label(L"加入队尾") == 1 &&
               album.count_label(L"属性") == 1 && album.count_label(L"打开所在文件夹") == 1 &&
               album.children.contains(L"转换") && album.children.contains(L"播放增益") &&
               album.children[L"标签转换"] == std::vector<std::wstring>{L"繁体转简体", L"简体转繁体"},
               "ordinary album menus include native properties, folder, converter and ReplayGain alongside Amber commands");

        view_->invoke(amber::Command::grid_card, 0);
        view_->render_now();
        view_->step(.25);
        const auto before = pm->playlist_get_item_count(0);
        const auto handle = pm->playlist_get_item_handle(duplicate_playlist_, 1);
        MenuProbe track{window, amber::media_menu::first_playlist};
        track.submenu = L"添加到";
        track.run([&] { open_focused(amber::Command::track_select, 1); });
        const auto& destinations = track.children[L"添加到"];
        record(!track.labels.empty() && track.labels.front() == L"从列表播放" && track.labels.back() == L"从列表移除\tDelete" &&
               track.count_label(L"下一首播放") == 1 && track.count_label(L"加入队尾") == 1 &&
               track.count_label(L"播放") == 1 && track.count_label(L"属性") == 1 && track.count_label(L"打开所在文件夹") == 1 &&
               track.children.contains(L"转换") && track.children.contains(L"播放增益") &&
               destinations.size() >= 2 && destinations[0] == L"我喜欢" && destinations[1] == L"新建播放列表" &&
               track.children[L"标签转换"] == album.children[L"标签转换"],
               "an ordinary track menu offers Amber destinations and native media commands");
        const bool added = pm->playlist_get_item_count(0) == before + 1;
        record(added && pm->playlist_get_item_handle(0, before) == handle && pm->playlist_get_item_count(duplicate_playlist_) == 2,
               "choosing a playlist from the submenu adds the exact track to that destination");
        if (added) pm->playlist_undo_restore(0);

        view_->invoke(amber::Command::toggle_lyrics);
        view_->render_now();
        const auto bounds = amber::panel_client_bounds(window);
        const auto layout = amber::compute_amber_layout(bounds.w, bounds.h, state);
        const float scale = GetDpiForWindow(window) / 96.f;
        MenuProbe lyrics{window, 0};
        lyrics.run([&] {
            SendMessageW(window, WM_RBUTTONUP, 0, MAKELPARAM(static_cast<int>(layout.main_panel.cx() * scale),
                                                            static_cast<int>(layout.main_panel.cy() * scale)));
        });
        record(lyrics.labels == std::vector<std::wstring>{
                   L"搜索歌词", L"重新获取歌词", L"退出沉浸歌词", L"双语译文", L"字号", L"字体", L"时间偏移",
                   L"复制当前歌词", L"导入本地歌词", L"保存到本地"} &&
               lyrics.children[L"字号"] == std::vector<std::wstring>{L"放大字号", L"缩小字号", L"恢复默认字号"} &&
               lyrics.children[L"时间偏移"] == std::vector<std::wstring>{L"提前 0.5 秒", L"提前 0.1 秒", L"延后 0.1 秒", L"延后 0.5 秒", L"重置偏移"},
               "right clicking lyrics exposes search, display controls, timing and file actions");
        view_->invoke(amber::Command::toggle_lyrics);
        state.focus_command = amber::Command::none;
        SetTimer(timer_wnd_, 1, 200, nullptr);
    }

    void prepare_tag_checks() {
        const auto folder = dir_.parent_path().parent_path() / "music" / "tag-checks";
        metadb_handle_list items;
        const std::array files{L"first.wav", L"second.wav", L"third.wav"};
        for (size_t i = 0; i < files.size(); ++i) {
            const auto path = folder / files[i];
            pfc::string8 url;
            filesystem::g_get_canonical_path(pfc::stringcvt::string_utf8_from_wide(path.c_str()), url);
            input_info_writer::ptr writer;
            input_entry::g_open_for_info_write(writer, nullptr, url, fb2k::noAbort);
            file_info_impl info;
            writer->get_info(0, info, fb2k::noAbort);
            info.meta_set("ARTIST", "張學友");
            info.meta_set("ALBUM", "華語音樂");
            info.meta_set("ALBUM ARTIST", "群星樂團");
            info.meta_set("COMMENT", "保留原文與標點");
            info.meta_set("TRACKNUMBER", std::to_string(i + 1).c_str());
            if (i == 0) {
                info.meta_set("TITLE", "愛與夢 / Live 🎵");
                info.meta_add("ARTIST", "張國榮");
                info.meta_set("GENRE", "輕音樂");
            }
            writer->set_info(0, info, fb2k::noAbort);
            writer->commit(fb2k::noAbort);
            const auto handle = metadb::get()->handle_create(url, 0);
            items.add_item(handle);
            if (i == 1) items.add_item(handle);
        }
        auto pm = playlist_manager::get();
        tag_playlist_ = pm->create_playlist("Tag checks", pfc::infinite_size, pfc::infinite_size);
        if (tag_playlist_ == pfc::infinite_size || !pm->playlist_add_items(tag_playlist_, items, pfc::bit_array_false()))
            throw std::runtime_error("Could not prepare the tag test playlist");
        view_->invoke(amber::Command::select_playlist, tag_playlist_);
    }

    bool disk_tags_match(size_t row, bool simplified) {
        const bool first = row == 0;
        const auto handle = playlist_manager::get()->playlist_get_item_handle(tag_playlist_, row);
        input_info_reader::ptr reader;
        input_entry::g_open_for_info_read(reader, nullptr, handle->get_path(), fb2k::noAbort);
        file_info_impl info;
        reader->get_info(handle->get_subsong_index(), info, fb2k::noAbort);
        auto value = [&](const char* name, size_t index = 0) -> std::string_view {
            const char* text = info.meta_get(name, index);
            return text ? text : "";
        };
        return value("ALBUM") == (simplified ? "华语音乐" : "華語音樂") &&
               value("ARTIST") == (simplified ? "张学友" : "張學友") &&
               info.meta_get_count_by_name("ARTIST") == (first ? 2u : 1u) &&
               value("ALBUM ARTIST") == "群星樂團" && value("COMMENT") == "保留原文與標點" &&
               value("TRACKNUMBER") == (first ? "1" : row == 3 ? "3" : "2") && info.info_get_int("samplerate") == 44100 &&
               std::abs(info.get_length() - 0.25) < 0.001 &&
               (first ? value("TITLE") == (simplified ? "爱与梦 / Live 🎵" : "愛與夢 / Live 🎵") &&
                        value("ARTIST", 1) == (simplified ? "张国荣" : "張國榮") &&
                        value("GENRE") == (simplified ? "轻音乐" : "輕音樂")
                      : !info.meta_exists("TITLE") && !info.meta_exists("GENRE"));
    }

    void choose_tag_command(amber::Command context, size_t index, UINT choice) {
        KillTimer(timer_wnd_, 1);
        const HWND window = view_->window();
        POINT point{50, 50};
        ClientToScreen(window, &point);
        MenuProbe menu{window, choice};
        menu.submenu = L"标签转换";
        menu.run([&] { view_->host().execute(context, index, 0.f, view_->state(), window, point); });
        SetTimer(timer_wnd_, 1, 200, nullptr);
        record(menu.dispatched && !menu.timed_out && menu.child_position >= 0 &&
               menu.count_label(L"属性") == 1,
               "chooses a tag conversion with first-level properties in phase " + std::to_string(phase_));
    }

    bool wait_for_ui(const std::function<bool()>& ready) const {
        const auto deadline = GetTickCount64() + 1500;
        while (GetTickCount64() < deadline) {
            if (ready()) return true;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) {
                    PostQuitMessage(static_cast<int>(message.wParam));
                    return false;
                }
                if (message.hwnd == timer_wnd_ && message.message == WM_TIMER && message.wParam == 1) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return ready();
    }

    void check_track_shortcuts(const std::vector<std::string>& expected) {
        auto pm = playlist_manager::get();
        auto selection = ui_selection_manager_v2::get();
        const HWND window = view_->window();
        const auto ids = [](metadb_handle_list_cref items) {
            std::vector<std::string> result;
            for (size_t i = 0; i < items.get_count(); ++i)
                result.push_back(amber::media_id(items[i]->get_path(), items[i]->get_subsong_index()));
            return result;
        };
        metadb_handle_list selected;
        selection->get_selection(selected, ui_selection_manager_v2::flag_no_now_playing);
        record(ids(selected) == expected, "foobar publishes the focused Amber track selection for component commands");
        const auto ole = ole_interaction::get();
        const auto object = ole->create_dataobject(selected);
        metadb_handle_list decoded;
        record(object.is_valid() && SUCCEEDED(ole->parse_dataobject_immediate(object, decoded)) && ids(decoded) == expected,
               "foobar's native clipboard representation round-trips the selected tracks in order");

        view_->invoke(amber::Command::open_new_playlist);
        const auto editor = GetDlgItem(window, 4201);
        auto peer = selection->acquire();
        metadb_handle_list other;
        other.add_item(pm->playlist_get_item_handle(tag_playlist_, 1));
        peer->set_selection(other);
        view_->step(.01);
        selection->get_selection(selected, ui_selection_manager_v2::flag_no_now_playing);
        const bool released = editor && GetFocus() == editor && ids(selected) == ids(other);
        peer.release();
        view_->invoke(amber::Command::cancel_new_playlist);
        SetFocus(window);
        selection->get_selection(selected, ui_selection_manager_v2::flag_no_now_playing);
        record(released && ids(selected) == expected, "inline editor yields shared selection to the focused control and restores the multi-selection on return");

        PropertiesProbe::dialog = nullptr;
        const UINT_PTR watcher = SetTimer(nullptr, 0, 50, PropertiesProbe::poll);
        if (watcher) {
            modified_key(window, VK_RETURN, {VK_MENU}, WM_SYSKEYDOWN);
            wait_for_ui([] { return PropertiesProbe::dialog && !IsWindow(PropertiesProbe::dialog); });
            KillTimer(nullptr, watcher);
        }
        record(PropertiesProbe::dialog != nullptr, "Alt+Enter opens the real foobar Properties window for the focused track list");
    }

    void check_queue_entries(size_t other_playlist) {
        auto pm = playlist_manager::get();
        auto pc = playback_control::get();
        auto& state = view_->state();
        const HWND window = view_->window();
        size_t original_playlist = 0, original_item = 0;
        const bool had_location = pm->get_playing_item_location(&original_playlist, &original_item);
        const bool paused = pc->is_paused();
        const double elapsed = pc->playback_get_position();
        pm->queue_flush();
        pm->queue_add_item_playlist(tag_playlist_, 0);
        pm->queue_add_item_playlist(tag_playlist_, 1);
        pm->queue_add_item_playlist(other_playlist, 0);
        view_->step(.01);
        view_->invoke(amber::Command::toggle_queue);
        view_->render_now();
        const auto bounds = amber::panel_client_bounds(window);
        const auto layout = amber::compute_amber_layout(bounds.w, bounds.h, state);
        const float scale = GetDpiForWindow(window) / 96.f;
        const LPARAM row = MAKELPARAM(static_cast<int>(layout.queue_rows.cx() * scale),
            static_cast<int>((layout.queue_rows.y + layout.queue_step * 1.5f) * scale));
        MenuProbe remove{window, amber::queue_menu::remove};
        remove.before_choice = [&] { pc->next(); };
        remove.ready_to_choose = [&] { return pm->queue_get_count() == 2; };
        remove.run([&] { SendMessageW(window, WM_RBUTTONUP, 0, row); });
        pfc::list_t<t_playback_queue_item> queue;
        pm->queue_get_contents(queue);
        const bool removed = remove.dispatched && !remove.timed_out && queue.get_count() == 1 &&
            queue[0].m_playlist == other_playlist && queue[0].m_item == 0;
        record(removed, "a queue menu removes the clicked occurrence after advancement shifts a matching track from another playlist into its row" +
            (removed ? std::string{} : " (remaining " + std::to_string(queue.get_count()) + ", menu timeout " + std::to_string(remove.timed_out) + ")"));

        pm->queue_flush();
        pm->queue_add_item_playlist(tag_playlist_, 0);
        pm->queue_add_item_playlist(tag_playlist_, 1);
        pm->queue_add_item_playlist(other_playlist, 0);
        view_->step(.01);
        view_->render_now();
        const size_t moved_id = state.queue.size() == 3 ? state.queue[1].entry_id : 0;
        MenuProbe move_down{window, amber::queue_menu::move_down};
        move_down.before_choice = [&] { pc->next(); };
        move_down.ready_to_choose = [&] { return pm->queue_get_count() == 2; };
        move_down.run([&] { SendMessageW(window, WM_RBUTTONUP, 0, row); });
        pm->queue_get_contents(queue);
        record(move_down.dispatched && !move_down.timed_out && move_down.count_label(L"下移") == 1 &&
               queue.get_count() == 2 && queue[0].m_playlist == other_playlist &&
               queue[1].m_playlist == tag_playlist_ && queue[1].m_item == 1 && moved_id &&
               state.queue_row(moved_id) == 1 && state.selected_queue_index == 1,
               "moving a queue occurrence after playback advances preserves its identity and never restores the consumed row");
        modified_key(window, VK_UP, {VK_CONTROL});
        pm->queue_get_contents(queue);
        record(queue.get_count() == 2 && queue[0].m_playlist == tag_playlist_ && queue[0].m_item == 1 &&
               queue[1].m_playlist == other_playlist && state.queue_row(moved_id) == 0 && state.selected_queue_index == 0,
               "Ctrl+Up moves the same queue entry and keeps it selected");

        pm->queue_flush();
        pm->queue_add_item_playlist(other_playlist, 0);
        const auto detached = pm->playlist_get_item_handle(tag_playlist_, 3);
        pm->queue_add_item(detached);
        view_->step(.01);
        if (state.queue.size() == 2) view_->invoke(amber::Command::queue_play, state.queue[1].entry_id);
        metadb_handle_ptr playing;
        wait_for_ui([&] { return pc->get_now_playing(playing) && playing == detached && pm->queue_get_count() == 1; });
        pm->queue_get_contents(queue);
        pc->get_now_playing(playing);
        const bool played = playing == detached && queue.get_count() == 1 && queue[0].m_playlist == other_playlist && queue[0].m_item == 0;
        record(played, "playing a detached queue item consumes that entry and keeps other sources in order" +
            (played ? std::string{} : " (remaining " + std::to_string(queue.get_count()) + ", playback matched " + std::to_string(playing == detached) + ")"));

        pm->queue_flush();
        pm->queue_add_item_playlist(other_playlist, 0);
        view_->step(.01);
        const auto previous_id = state.queue.empty() ? 0 : state.queue[0].entry_id;
        pm->queue_flush();
        pm->queue_add_item_playlist(other_playlist, 0);
        pm->queue_add_item_playlist(tag_playlist_, 1);
        view_->invoke(amber::Command::queue_move_down, previous_id);
        view_->invoke(amber::Command::queue_remove, previous_id);
        pm->queue_get_contents(queue);
        record(previous_id && queue.get_count() == 2 && queue[0].m_playlist == other_playlist && state.queue_row(previous_id) < 0,
               "stale queue movement and removal leave a newly added identical entry in place");
        pm->queue_flush();
        view_->invoke(amber::Command::toggle_queue);
        if (had_location) {
            pm->set_playing_playlist(original_playlist);
            pm->playlist_execute_default_action(original_playlist, original_item);
            pc->playback_seek(elapsed);
            pc->pause(paused);
        } else pc->stop();
    }

    void check_failed_state_write() {
        namespace preferences = amber::preferences;
        const auto path = dir_ / "state.json";
        const auto backup = dir_ / "state.json.bak";
        const auto read = [](const std::filesystem::path& file) {
            std::ifstream input(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), {});
        };
        const std::string track = "portable:amber-persistence-check#0";
        preferences::set_lyric_offset(track, 3.25);
        preferences::flush();
        const auto before = read(path);
        const HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (lock != INVALID_HANDLE_VALUE) {
            preferences::set_lyric_offset(track, 4.75);
            preferences::flush();
            record(!before.empty() && read(path) == before && read(backup) == before,
                   "a locked state file keeps a readable primary and recovery snapshot after save fails");
            CloseHandle(lock);
        } else record(false, "the settings save failure fixture locked its primary");
        preferences::flush();
        record(read(path).find("\"" + track + "\": 4750") != std::string::npos && read(backup) == before,
               "the pending save succeeds after the lock clears and keeps the preceding valid settings");
        preferences::set_lyric_offset(track, 0);
        preferences::flush();
    }

    void check_batch_actions() {
        auto pm = playlist_manager::get();
        auto& state = view_->state();
        const auto window = view_->window();
        view_->invoke(amber::Command::grid_card, 0);
        view_->render_now();
        for (int frame = 0; frame < 6 && view_->renderer().browsing_transition_active(); ++frame) {
            view_->step(.1);
            view_->render_now();
        }
        const auto bounds = amber::panel_client_bounds(window);
        const auto layout = amber::compute_amber_layout(bounds.w, bounds.h, state);
        const float scale = GetDpiForWindow(window) / 96.f;
        auto row_point = [&](size_t row, float x = -1.f) {
            const float top = amber::amber_detail_track_y(*state.detail_album(), row, layout.track_step);
            state.detail_scroll = std::clamp(state.detail_scroll, std::max(0.f, top + layout.track_step - layout.track_rows.h), top);
            view_->render_now();
            const float y = layout.track_rows.y + top - state.detail_scroll + layout.track_step * .5f;
            return MAKELPARAM(static_cast<int>((x < 0.f ? layout.track_rows.cx() : x) * scale), static_cast<int>(y * scale));
        };
        auto click_row = [&](size_t row, WPARAM keys, float x = -1.f) {
            const auto point = row_point(row, x);
            SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | keys, point);
            SendMessageW(window, WM_LBUTTONUP, keys, point);
        };
        modified_key(window, 'A', {VK_CONTROL});
        record(state.track_action_rows(0).size() == 4, "Ctrl+A selects every row of the visible album");
        click_row(0, 0);
        modified_key(window, VK_DOWN, {VK_SHIFT});
        record(state.track_action_rows(0) == std::vector<size_t>{0, 1} &&
               state.focus_command == amber::Command::track_select && state.focus_index == 1,
               "Shift+Down extends selection and moves the keyboard focus to one row");
        click_row(0, 0);
        click_row(2, MK_SHIFT);
        click_row(0, MK_CONTROL);
        record(state.track_action_rows(1) == std::vector<size_t>{1, 2}, "mouse modifiers select the two separate occurrences of a repeated song");
        KillTimer(timer_wnd_, 1);
        MenuProbe create{window, amber::media_menu::new_playlist};
        create.submenu = L"添加到";
        const auto before = pm->get_playlist_count();
        create.run([&] { modified_key(window, VK_F10, {VK_SHIFT}, WM_SYSKEYDOWN); });
        const auto repeated = pm->playlist_get_item_handle(tag_playlist_, 1);
        const bool created = pm->get_playlist_count() == before + 1;
        record(!create.labels.empty() && create.labels.front() == L"下一首播放" && create.labels.back() == L"从列表移除\tDelete" &&
               create.count_label(L"属性") == 1 && create.children.contains(L"标签转换") &&
               created && pm->playlist_get_item_count(before) == 2 && pm->playlist_get_item_handle(before, 0) == repeated &&
               pm->playlist_get_item_handle(before, 1) == repeated && pm->get_active_playlist() == tag_playlist_,
               "the keyboard context menu creates a populated playlist without switching away or dropping duplicate occurrences");
        MenuProbe enqueue{window, amber::media_menu::enqueue};
        const auto old_queue = pm->queue_get_count();
        enqueue.run([&] { SendMessageW(window, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window), MAKELPARAM(-1, -1)); });
        pfc::list_t<t_playback_queue_item> queue;
        pm->queue_get_contents(queue);
        record(queue.get_count() == old_queue + 2 && queue[old_queue].m_playlist == tag_playlist_ &&
               queue[old_queue].m_item == 1 && queue[old_queue + 1].m_item == 2,
               "batch queueing uses each original playlist position once in visible order");
        pm->queue_flush();
        pm->queue_add_item_playlist(tag_playlist_, 0);
        MenuProbe play_next_menu{window, amber::media_menu::play_next};
        play_next_menu.run([&] { SendMessageW(window, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window), MAKELPARAM(-1, -1)); });
        pm->queue_get_contents(queue);
        record(play_next_menu.dispatched && queue.get_count() == 3 && queue[0].m_playlist == tag_playlist_ &&
               queue[0].m_item == 1 && queue[1].m_item == 2 && queue[2].m_item == 0,
               "Play Next prepends distinct occurrences in visual order and leaves the earlier queue behind them");
        pm->queue_flush();
        metadb_handle_ptr playing_before, playing_after;
        auto pc = playback_control::get();
        pc->get_now_playing(playing_before);
        const bool paused_before = pc->is_paused();
        modified_key(window, VK_RETURN, {VK_SHIFT});
        pc->get_now_playing(playing_after);
        record(pm->queue_get_count() == 2 && playing_before == playing_after && pc->is_paused() == paused_before,
               "Shift+Enter appends the selection and keeps the playing or paused song in place");
        pm->queue_flush();
        click_row(0, 0);
        const bool favorite_before = state.detail_album()->tracks[2].favorite;
        click_row(2, MK_SHIFT, layout.track_rows.right() - 82.f);
        record(state.track_action_rows(0) == std::vector<size_t>{0, 1, 2} &&
               state.detail_album()->tracks[2].favorite == favorite_before,
               "Shift-clicking the favorite button extends the range without changing favorites");
        click_row(0, 0);
        const LPARAM play_button = row_point(3, layout.track_rows.x + 16.f);
        SendMessageW(window, WM_LBUTTONDBLCLK, MK_LBUTTON | MK_CONTROL, play_button);
        SendMessageW(window, WM_LBUTTONUP, 0, play_button);
        pc->get_now_playing(playing_after);
        record(state.track_action_rows(0) == std::vector<size_t>{0, 3} && playing_before == playing_after &&
               paused_before == pc->is_paused(), "Ctrl on the play button changes selection without playing even on a double-click message");
        const auto& tracks = state.detail_album()->tracks;
        const std::vector<std::string> expected{tracks[0].id, tracks[3].id};
        check_track_shortcuts(expected);
        SelectionCommand::files.clear();
        MenuProbe native{window, 0};
        native.command_label = L"Nora selection check";
        native.run([&] { SendMessageW(window, WM_RBUTTONUP, 0, row_point(0)); });
        record(native.dispatched && !native.timed_out && SelectionCommand::files == expected &&
               native.children.contains(L"标签转换") && native.children.contains(L"添加到") &&
               native.count_label(L"Nora hidden selection check") == 0,
               "ordinary right-click runs a native component command on both selected files and respects hidden commands");
        SelectionCommand::files.clear();
        MenuProbe extended{window, 0};
        extended.command_label = L"Nora hidden selection check";
        extended.run([&] { SendMessageW(window, WM_RBUTTONUP, MK_SHIFT, row_point(0)); });
        record(extended.dispatched && !extended.timed_out && SelectionCommand::files == expected &&
               !extended.children.contains(L"标签转换") && !extended.children.contains(L"添加到"),
               "Shift-right-click can still run a hidden native command on both selected files");
        MenuProbe outside{window, 0};
        outside.run([&] { SendMessageW(window, WM_RBUTTONUP, 0, row_point(1)); });
        record(!outside.labels.empty() && outside.labels.front() == L"从列表播放" && state.track_action_rows(1) == std::vector<size_t>{1},
               "right clicking outside a batch opens the normal single-track menu");
        if (created) check_queue_entries(before);
        click_row(1, 0);
        click_row(2, MK_CONTROL);
        SetTimer(timer_wnd_, 1, 200, nullptr);
        SendMessageW(window, WM_KEYDOWN, VK_DELETE, 0);
        record(pm->playlist_get_item_count(tag_playlist_) == 2 && state.can_undo_removal() &&
               pm->playlist_get_item_handle(tag_playlist_, 0) != repeated && pm->playlist_get_item_handle(tag_playlist_, 1) != repeated,
               "one Delete removes exactly the two selected occurrences");
        view_->invoke(amber::Command::undo_playlist);
        record(pm->playlist_get_item_count(tag_playlist_) == 4 && pm->playlist_get_item_handle(tag_playlist_, 1) == repeated &&
               pm->playlist_get_item_handle(tag_playlist_, 2) == repeated, "one undo restores the complete batch in order");
        if (created) pm->remove_playlist(before);
    }

    void check_tag_search() {
        auto& state = view_->state();
        state.search_query = L"张国荣 爱与梦";
        amber::update_search_results(state);
        record(state.search_results.size() == 1 && state.search_results[0].title == L"愛與夢 / Live 🎵" &&
               state.search_results[0].subtitle.find(L"張學友 / 張國榮") != std::wstring::npos && disk_tags_match(0, false),
               "searching in simplified Chinese finds the second tagged artist and leaves traditional file tags intact");
        state.search_query.clear();
        state.search_results.clear();
    }

    void advance_tag_checks() {
        view_->step(.05);
        auto& state = view_->state();
        if (++phase_ticks_ > 40) {
            record(false, "timed out waiting for converted tags in phase " + std::to_string(phase_));
            return;
        }
        if (state.busy || state.catalog_playlist_id != state.active_playlist_id) return;
        if (phase_ <= 91) {
            const auto title = phase_ == 91 ? L"华语音乐" : L"華語音樂";
            if (state.albums.size() != 1 || state.albums[0].title != title || state.albums[0].tracks.size() != 4) return;
            if (phase_ == 89) {
                check_batch_actions();
            } else if (phase_ == 90) {
                check_tag_search();
                choose_tag_command(amber::Command::album_context, 0, amber::media_menu::simplify_tags);
            } else {
                state.search_query = L"张国荣 爱与梦";
                amber::update_search_results(state);
                record(state.search_results.size() == 1 &&
                       state.search_results[0].title == L"爱与梦 / Live 🎵" &&
                       state.search_results[0].subtitle.find(L"张学友 / 张国荣") != std::wstring::npos,
                       "tag matching picks up rewritten titles and all artist values");
                state.search_query.clear();
                state.search_results.clear();
                record(disk_tags_match(0, true) && disk_tags_match(1, true) && disk_tags_match(3, true),
                       "album simplification writes all files, preserving multiple artists, absent tags and audio properties");
                view_->invoke(amber::Command::grid_card, 0);
                view_->invoke(amber::Command::track_fav, 0);
                state.select_track_row(0, false, false);
                state.select_track_row(3, true, false);
                choose_tag_command(amber::Command::track_context, 0, amber::media_menu::traditionalize_tags);
            }
        } else if (phase_ == 92) {
            if (state.albums.size() != 2) return;
            if (std::none_of(state.albums.begin(), state.albums.end(), [](const auto& album) {
                return album.title == L"華語音樂" && album.tracks.size() == 2;
            })) return;
            record(disk_tags_match(0, false) && disk_tags_match(1, true) && disk_tags_match(3, false),
                   "disjoint tag conversion writes both chosen files and skips the intervening file");
            view_->invoke(amber::Command::select_playlist, 0);
            view_->invoke(amber::Command::toggle_favorites_view);
        } else {
            const auto handle = playlist_manager::get()->playlist_get_item_handle(tag_playlist_, 0);
            const auto id = amber::media_id(handle->get_path(), handle->get_subsong_index());
            const auto fav = std::find_if(state.favorite_list.begin(), state.favorite_list.end(),
                [&](const auto& row) { return row.track.id == id; });
            if (fav == state.favorite_list.end() ||
                fav->track.title != (phase_ == 93 ? L"愛與夢 / Live 🎵" : L"爱与梦 / Live 🎵")) return;
            const auto index = static_cast<size_t>(fav - state.favorite_list.begin());
            if (phase_ == 93) {
                choose_tag_command(amber::Command::fav_track_context, index, amber::media_menu::simplify_tags);
            } else {
                record(disk_tags_match(0, true) && disk_tags_match(3, false), "a single favorite outside the active playlist refreshes after the file is rewritten");
                view_->invoke(amber::Command::fav_track_unfav, index);
                view_->invoke(amber::Command::toggle_favorites_view);
                playlist_manager::get()->remove_playlist(tag_playlist_);
            }
        }
        ++phase_;
        phase_ticks_ = 0;
        write_report(false);
    }

    void check_playlist_removal() {
        auto pm = playlist_manager::get();
        auto& state = view_->state();
        const size_t source_count = pm->playlist_get_item_count(0);
        view_->invoke(amber::Command::grid_card, 0);
        const bool no_selection = state.focused_track_index < 0;
        state.focus_command = amber::Command::track_select;
        state.focus_index = 1;
        SendMessageW(view_->window(), WM_KEYDOWN, VK_DELETE, 0);
        record(no_selection && pm->playlist_get_item_count(duplicate_playlist_) == 2,
               "Delete with no selected track leaves the real album intact");
        view_->invoke(amber::Command::track_select, 1);
        SendMessageW(view_->window(), WM_KEYDOWN, VK_DELETE, 0);
        size_t pl = 0, item = 0;
        record(pm->playlist_get_item_count(duplicate_playlist_) == 1 &&
               pm->get_playing_item_location(&pl, &item) && pl == duplicate_playlist_ && item == 0,
               "removes only the selected duplicate and preserves the playing occurrence");
        view_->invoke(amber::Command::undo_removal, static_cast<size_t>(state.removal_revision));
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2, "removal notice restores the real playlist");
        view_->invoke(amber::Command::redo_playlist);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 1, "redo reapplies the real track removal");
        view_->invoke(amber::Command::undo_playlist);

        view_->invoke(amber::Command::select_playlist, 0);
        record(state.catalog_playlist_id != state.active_playlist_id,
               "overlapping playlists expose the previous catalog while the new snapshot is pending");
        view_->invoke(amber::Command::grid_card, 0);
        view_->invoke(amber::Command::delete_track, 0);
        view_->invoke(amber::Command::delete_album, 0);
        record(pm->playlist_get_item_count(0) == source_count && pm->playlist_get_item_count(duplicate_playlist_) == 2,
               "neither removal changes an overlapping playlist while its catalog is pending");
    }

    void check_stale_playlist_removal() {
        auto pm = playlist_manager::get();
        auto& state = view_->state();
        const auto source_count = pm->playlist_get_item_count(0);
        view_->invoke(amber::Command::grid_card, 0);
        view_->invoke(amber::Command::delete_track, 1);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 1 && state.can_undo_removal(),
               "a new removal offers undo before another panel edits the playlist");
        view_->invoke(amber::Command::track_select, 0);
        state.focus_command = amber::Command::track_select;
        state.focus_index = 0;
        const auto notice = state.removal_revision;
        metadb_handle_list inserted;
        inserted.add_item(pm->playlist_get_item_handle(0, 0));
        pm->playlist_undo_backup(duplicate_playlist_);
        pm->playlist_insert_items(duplicate_playlist_, 0, inserted, pfc::bit_array_false());
        view_->host().refresh(state);

        view_->invoke(amber::Command::undo_removal, static_cast<size_t>(notice));
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2,
               "an older removal notice cannot undo a newer insertion into the same playlist");
        view_->invoke(amber::Command::delete_track, 0);
        view_->invoke(amber::Command::delete_album, 0);
        size_t pl = 0, item = 0;
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2 &&
               pm->get_playing_item_location(&pl, &item) && pl == duplicate_playlist_ && item == 1,
               "a stale row cannot remove identical media inserted before the playing occurrence");

        const std::string saved_pl_id = state.active_playlist_id;
        state.active_playlist_id = "stale-playlist-id";
        view_->invoke(amber::Command::undo_playlist);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2 && pm->playlist_get_item_count(0) == source_count,
               "undo ignores a panel whose playlist state does not match its browsed playlist");
        state.active_playlist_id = saved_pl_id;

        pm->set_active_playlist(0);
        view_->invoke(amber::Command::undo_playlist);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 1 && pm->playlist_get_item_count(0) == source_count,
               "undo operates on Amber's browsed playlist even when another host playlist is activated");
        view_->invoke(amber::Command::redo_playlist);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2 && pm->playlist_get_item_count(0) == source_count,
               "redo operates on Amber's browsed playlist even when another host playlist is activated");
        pm->set_active_playlist(duplicate_playlist_);
        record(pm->playlist_get_item_count(duplicate_playlist_) == 2, "the selected playlist keeps its own undo history");
    }

    void check_playback_menu() {
        KillTimer(timer_wnd_, 1);
        auto& state = view_->state();
        const bool favorite = state.playback.favorite;
        MenuProbe menu{view_->window(), 5};
        menu.run([&] { view_->invoke(amber::Command::amber_tools); });
        record(menu.opened && menu.labels_valid && state.playback.favorite != favorite &&
            std::find(menu.labels.begin(), menu.labels.end(), L"播放顺序") != menu.labels.end() &&
            std::find(menu.labels.begin(), menu.labels.end(), L"音频输出") != menu.labels.end(),
            "playback more menu keeps favorite, playback order and output available in the simplified dock");
        if (state.playback.favorite != favorite) view_->invoke(amber::Command::toggle_fav_now);
        const size_t order_before = playlist_manager::get()->playback_order_get_active();
        const size_t order_next = (order_before + 1) % playlist_manager::get()->playback_order_get_count();
        MenuProbe order{view_->window(), static_cast<UINT>(order_next + 1)};
        order.run([&] { view_->invoke(amber::Command::amber_order); });
        record(order.opened && !order.timed_out && playlist_manager::get()->playback_order_get_active() == order_next,
            "playback order control opens the native menu and applies its selection");
        playlist_manager::get()->playback_order_set_active(order_before);
        SetTimer(timer_wnd_, 1, 200, nullptr);
    }

    void run_cui_bootstrap() {
        KillTimer(timer_wnd_, 1);
        struct ExportFb : cui::fcl::t_export_feedback {
            void add_required_panels(const pfc::list_base_const_t<GUID>&) override {}
        };
        struct ImportFb : cui::fcl::t_import_feedback {
            void add_required_panel(const char*, const GUID&) override {}
        };
        auto ascii_lower = [](std::string s) {
            for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            return s;
        };
        const bool dump_mode = std::filesystem::exists(dir_ / "dump-cui-fcl");
        std::ofstream dump_out;
        if (dump_mode) dump_out.open(dir_ / "cui-fcl-dump.txt", std::ios::binary | std::ios::trunc);

        static constexpr GUID kCuiLayoutDataset = {0x2cf00365, 0xf2d7, 0x4e78, {0x9f, 0xca, 0xc1, 0xd5, 0x6e, 0x27, 0x07, 0xd8}};
        static constexpr GUID kCuiMiscLayoutDataset = {0x78aa8894, 0x4b2c, 0x477d, {0xb2, 0x33, 0xe7, 0xa7, 0xa7, 0x66, 0x3d, 0x24}};
        static constexpr GUID kCuiToolbarsDataset = {0x2f802663, 0x0bd1, 0x4d3d, {0xae, 0x7e, 0x06, 0x63, 0x00, 0x7a, 0x9c, 0x2b}};
        static constexpr GUID kCuiStatusBarCmd = {0x5f944522, 0x843b, 0x43d2, {0x87, 0x14, 0xe3, 0xca, 0x1b, 0x78, 0x2b, 0x1f}};
        static constexpr GUID kCuiStatusPaneCmd = {0x6ffa8da6, 0x05cd, 0x403e, {0xa4, 0x87, 0x7e, 0x57, 0x2b, 0xb0, 0xc3, 0x20}};
        static constexpr GUID kCuiLightModeCmd = {0x18f3f46b, 0xb2ad, 0x49b0, {0xa9, 0x78, 0x62, 0x07, 0xc0, 0xd1, 0x35, 0x5b}};
        static constexpr GUID kCuiDarkModeCmd = {0x39913e3f, 0xab8e, 0x4678, {0x86, 0x16, 0x59, 0x99, 0x73, 0x6f, 0xe9, 0xe0}};
        static constexpr GUID kCuiSystemModeCmd = {0x4da59c73, 0x185b, 0x4553, {0x86, 0xa1, 0x1c, 0xa6, 0xba, 0xa9, 0x7c, 0x17}};
        const bool want_dark = std::filesystem::exists(dir_ / "bootstrap-cui-dark");
        const bool want_light = std::filesystem::exists(dir_ / "bootstrap-cui-light");

        auto push_u32 = [](std::vector<uint8_t>& out, uint32_t v) {
            for (int b = 0; b < 4; ++b) out.push_back(static_cast<uint8_t>((v >> (b * 8)) & 0xFF));
        };
        auto push_bytes = [](std::vector<uint8_t>& out, const void* ptr, size_t n) {
            const auto* p = static_cast<const uint8_t*>(ptr);
            out.insert(out.end(), p, p + n);
        };

        std::vector<uint8_t> layout_buf;
        push_u32(layout_buf, 0); // active preset
        push_u32(layout_buf, 0); // version
        push_u32(layout_buf, 1); // preset count
        push_bytes(layout_buf, &kAmberPanelGuid, sizeof(kAmberPanelGuid));
        push_u32(layout_buf, 4);
        push_bytes(layout_buf, "Nora", 4);
        push_u32(layout_buf, 0); // default panel config

        std::vector<uint8_t> misc_buf;
        push_u32(misc_buf, 0); push_u32(misc_buf, 4); push_u32(misc_buf, 0); // divider = 0
        push_u32(misc_buf, 1); push_u32(misc_buf, 1); misc_buf.push_back(0); // show toolbars = false
        push_u32(misc_buf, 2); push_u32(misc_buf, 1); misc_buf.push_back(0); // show status pane = false
        push_u32(misc_buf, 3); push_u32(misc_buf, 1); misc_buf.push_back(0); // show status bar = false

        std::vector<uint8_t> toolbars_buf;
        push_u32(toolbars_buf, 0);
        push_u32(toolbars_buf, 0); // zero toolbar bands

        cui::fcl::dataset_list datasets;
        abort_callback_dummy abort;
        for (size_t i = 0; i < datasets.get_count(); ++i) {
            auto ds = datasets[i];
            const GUID dg = ds->get_guid();
            ImportFb ifb;
            try {
                if (dg == kCuiLayoutDataset) {
                    ds->set_data_from_ptr(layout_buf.data(), layout_buf.size(), cui::fcl::type_public, ifb, abort);
                } else if (dg == kCuiMiscLayoutDataset) {
                    ds->set_data_from_ptr(misc_buf.data(), misc_buf.size(), cui::fcl::type_public, ifb, abort);
                } else if (dg == kCuiToolbarsDataset) {
                    ds->set_data_from_ptr(toolbars_buf.data(), toolbars_buf.size(), cui::fcl::type_public, ifb, abort);
                }
            } catch (const std::exception& err) {
                std::ofstream(dir_ / "bootstrap-cui-error.txt", std::ios::app) << err.what() << "\n";
            }
        }

        // Apply official Columns UI mainmenu commands to hide status bar/pane and follow Windows color mode by default
        const GUID target_mode_cmd = want_dark ? kCuiDarkModeCmd
            : want_light ? kCuiLightModeCmd : kCuiSystemModeCmd;
        service_enum_t<mainmenu_commands> e;
        service_ptr_t<mainmenu_commands> mc;
        while (e.next(mc)) {
            const uint32_t cnt = mc->get_command_count();
            for (uint32_t i = 0; i < cnt; ++i) {
                pfc::string8 name;
                t_uint32 flags = 0;
                if (!mc->get_display(i, name, flags)) continue;
                const GUID cmd = mc->get_command(i);
                const bool checked = (flags & mainmenu_commands::flag_checked) != 0;
                if ((cmd == kCuiStatusBarCmd || cmd == kCuiStatusPaneCmd) && checked) {
                    mc->execute(i, nullptr);
                } else if (cmd == target_mode_cmd && !checked) {
                    mc->execute(i, nullptr);
                }
            }
        }

        // Enable Columns UI "Close to system tray icon" / "关闭时最小化到系统托盘" via official advconfig_entry_checkbox
        bool close_to_tray_set = false;
        for (service_enum_t<advconfig_entry> ae; !ae.finished(); ++ae) {
            pfc::string8 name;
            (*ae)->get_name(name);
            const std::string low = ascii_lower(name.c_str());
            advconfig_entry_checkbox::ptr cb;
            if ((*ae)->service_query_t(cb)) {
                if ((low.find("close") != std::string::npos && low.find("tray") != std::string::npos) ||
                    low.find("关闭时最小化到系统托盘") != std::string::npos ||
                    (low.find("关闭") != std::string::npos && low.find("托盘") != std::string::npos)) {
                    cb->set_state(true);
                    close_to_tray_set = true;
                }
            }
        }

        // Enable "Always show icon" (1028) and "Minimise to icon" (1029) on Columns UI's System tray / 分栏用户界面 tab
        bool tray_prefs_set = false;
        {
            struct DummyPrefCb : preferences_page_callback {
                void on_state_changed() override {}
            };
            auto try_check_tray_in_subtree = [](HWND root) -> bool {
                struct Scan {
                    HWND btn_always = nullptr;
                    HWND btn_min = nullptr;
                    bool has_tray_group = false;
                } scan{};
                auto visit = [](HWND w, LPARAM lp) -> BOOL {
                    auto* s = reinterpret_cast<Scan*>(lp);
                    const int id = GetDlgCtrlID(w);
                    wchar_t cls[32]{};
                    wchar_t txt[128]{};
                    GetClassNameW(w, cls, 32);
                    GetWindowTextW(w, txt, 128);
                    if (id == 1168 && (wcsstr(txt, L"tray") != nullptr || wcsstr(txt, L"Tray") != nullptr ||
                                       wcsstr(txt, L"托盘") != nullptr || wcsstr(txt, L"通知") != nullptr)) {
                        s->has_tray_group = true;
                    }
                    if (_wcsicmp(cls, L"Button") == 0) {
                        if (id == 1028) s->btn_always = w;
                        else if (id == 1029) s->btn_min = w;
                    }
                    return TRUE;
                };
                EnumChildWindows(root, visit, reinterpret_cast<LPARAM>(&scan));
                if (scan.has_tray_group && scan.btn_always && scan.btn_min) {
                    for (HWND btn : {scan.btn_always, scan.btn_min}) {
                        const int id = GetDlgCtrlID(btn);
                        SendMessageW(btn, BM_SETCHECK, BST_CHECKED, 0);
                        if (HWND parent = GetParent(btn)) {
                            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(btn));
                        }
                    }
                    return true;
                }
                return false;
            };

            auto scan_page_hwnd = [&](HWND pwnd, preferences_page_instance::ptr inst) -> bool {
                if (!pwnd) return false;
                if (try_check_tray_in_subtree(pwnd)) {
                    if (inst.is_valid()) inst->apply();
                    return true;
                }
                HWND tab = nullptr;
                EnumChildWindows(pwnd, [](HWND w, LPARAM lp) -> BOOL {
                    wchar_t cls[64]{};
                    GetClassNameW(w, cls, 64);
                    if (_wcsicmp(cls, L"SysTabControl32") == 0) {
                        *reinterpret_cast<HWND*>(lp) = w;
                        return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&tab));
                if (tab) {
                    const int count = static_cast<int>(SendMessageW(tab, 0x1304 /*TCM_GETITEMCOUNT*/, 0, 0));
                    for (int t = 0; t < count; ++t) {
                        SendMessageW(tab, 0x130C /*TCM_SETCURSEL*/, static_cast<WPARAM>(t), 0);
                        NMHDR nm{tab, static_cast<UINT_PTR>(GetDlgCtrlID(tab)), static_cast<UINT>(-551) /*TCN_SELCHANGE*/};
                        SendMessageW(GetParent(tab), WM_NOTIFY, nm.idFrom, reinterpret_cast<LPARAM>(&nm));
                        if (try_check_tray_in_subtree(pwnd)) {
                            if (inst.is_valid()) inst->apply();
                            return true;
                        }
                    }
                }
                return false;
            };

            HWND host_wnd = timer_wnd_;
            if (host_wnd) {
                for (service_enum_t<preferences_page> pe; !pe.finished() && !tray_prefs_set; ++pe) {
                    const auto page = *pe;
                    pfc::string8 pname = page->get_name();
                    const std::string lower = ascii_lower(pname.c_str());
                    if (lower.find("column") == std::string::npos &&
                        lower.find("notification") == std::string::npos &&
                        lower.find("system tray") == std::string::npos &&
                        lower.find("main") == std::string::npos &&
                        lower.find("分栏") == std::string::npos &&
                        lower.find("后台") == std::string::npos &&
                        lower.find("通知") == std::string::npos &&
                        lower.find("托盘") == std::string::npos) {
                        continue;
                    }
                    preferences_page_v3::ptr page_v3;
                    if (page->service_query_t(page_v3)) {
                        try {
                            auto cb = fb2k::service_new<DummyPrefCb>();
                            auto inst = page_v3->instantiate(host_wnd, cb);
                            if (inst.is_valid() && inst->get_wnd()) {
                                HWND pwnd = inst->get_wnd();
                                tray_prefs_set = scan_page_hwnd(pwnd, inst);
                                DestroyWindow(pwnd);
                            }
                        } catch (...) {
                        }
                    } else {
                        try {
                            HWND pwnd = page->create(host_wnd);
                            if (pwnd) {
                                tray_prefs_set = scan_page_hwnd(pwnd, nullptr);
                                DestroyWindow(pwnd);
                            }
                        } catch (...) {
                        }
                    }
                }
            }
        }
        std::ofstream(dir_ / "bootstrap-cui-done", std::ios::binary | std::ios::trunc)
            << "ok close_to_tray=" << (close_to_tray_set ? 1 : 0)
            << " tray_prefs=" << (tray_prefs_set ? 1 : 0) << "\n";
        fb2k::inMainThread([] {
            if (HWND main_wnd = core_api::get_main_window(); main_wnd && IsWindow(main_wnd)) {
                const UINT dpi = std::max(96u, GetDpiForWindow(main_wnd));
                HMONITOR mon = MonitorFromWindow(main_wnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                int work_x = 0, work_y = 0, work_w = 1920, work_h = 1080;
                if (GetMonitorInfoW(mon, &mi)) {
                    work_x = mi.rcWork.left;
                    work_y = mi.rcWork.top;
                    work_w = mi.rcWork.right - mi.rcWork.left;
                    work_h = mi.rcWork.bottom - mi.rcWork.top;
                }
                const int target_w = std::min(static_cast<int>(work_w * 0.88), MulDiv(1400, static_cast<int>(dpi), 96));
                const int target_h = std::min(static_cast<int>(work_h * 0.88), MulDiv(880, static_cast<int>(dpi), 96));
                const int x = work_x + std::max(0, (work_w - target_w) / 2);
                const int y = work_y + std::max(0, (work_h - target_h) / 2);
                SetWindowPos(main_wnd, nullptr, x, y, target_w, target_h, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            standard_commands::main_exit();
        });
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<HostCheckRunner*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_TIMER && wp == 1 && self) {
            if (self->bootstrap_cui_) self->run_cui_bootstrap();
            else self->advance();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void record(bool cond, const std::string& name) {
        checks_.push_back({name, cond});
        if (!cond && error_.empty()) error_ = "Failed " + name;
    }

    static std::string json_escape(std::string_view input) {
        std::string out;
        out.reserve(input.size() + 8);
        for (unsigned char c : input) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8]{};
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        return out;
    }

    void write_report(bool completed) {
        std::filesystem::create_directories(dir_);
        auto tmp = dir_ / "host-check-results.json.tmp";
        auto dst = dir_ / "host-check-results.json";
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << "{\n";
        out << "  \"phase\": " << phase_ << ",\n";
        out << "  \"completed\": " << (completed ? "true" : "false") << ",\n";
        if (!error_.empty()) out << "  \"error\": \"" << json_escape(error_) << "\",\n";
        out << "  \"checks\": [\n";
        for (size_t i = 0; i < checks_.size(); ++i) {
            out << "    {\"name\": \"" << json_escape(checks_[i].name) << "\", \"passed\": " << (checks_[i].passed ? "true" : "false") << "}"
                << (i + 1 < checks_.size() ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
        out.close();
        std::error_code ec;
        std::filesystem::rename(tmp, dst, ec);
        if (ec) {
            std::filesystem::copy_file(tmp, dst, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmp, ec);
        }
    }

    void advance() {
        ++ticks_;
        if (!error_.empty()) {
            write_report(false);
            return;
        }
        try {
            if (phase_ == 0) {
                // Verify CUI & DUI service registrations
                bool has_dui = false;
                for (service_enum_t<ui_element> e; !e.finished(); ++e) {
                    if ((*e)->get_guid() == kAmberPanelGuid) has_dui = true;
                }
                record(has_dui, "Default UI element registered");

                bool has_cui = false;
                for (service_enum_t<uie::window> e; !e.finished(); ++e) {
                    if ((*e)->get_extension_guid() == kAmberPanelGuid) has_cui = true;
                }
                record(has_cui, "Columns UI panel registered");

                bool has_preferences = false;
                bool preferences_under_display = false;
                preferences_page_v3::ptr amber_preferences_page;
                for (service_enum_t<preferences_page> e; !e.finished(); ++e) {
                    const auto page = *e;
                    if (page->get_guid() == kAmberPreferencesGuid) {
                        has_preferences = true;
                        preferences_under_display = page->get_parent_guid() == preferences_page::guid_display;
                        page->service_query_t(amber_preferences_page);
                    }
                }
                record(has_preferences, "foobar2000 native Amber preferences page registered");
                record(preferences_under_display, "Amber preferences page appears under Display");

                // Verify all 6 native mainmenu_manager groups build real menus
                const GUID groups[6] = {
                    mainmenu_groups::file, mainmenu_groups::edit, mainmenu_groups::view,
                    mainmenu_groups::playback, mainmenu_groups::library, mainmenu_groups::help,
                };
                int total_items = 0;
                for (const auto& g : groups) {
                    auto mgr = standard_api_create_t<mainmenu_manager>();
                    mgr->instantiate(g);
                    HMENU hm = CreatePopupMenu();
                    mgr->generate_menu_win32(hm, 1000, 1000, mainmenu_manager::flag_show_shortcuts);
                    total_items += GetMenuItemCount(hm);
                    DestroyMenu(hm);
                }
                record(total_items >= 12, "native mainmenu_manager populates six groups");

                auto create_start = std::chrono::steady_clock::now();
                view_ = std::make_unique<amber::NativeView>(amber::make_foobar_host());
                HWND w = view_->create(core_api::get_main_window(), {40.f, 40.f, 1440.f, 900.f}, false);
                create_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - create_start).count();
                record(w != nullptr, "live NativeView creates inside foobar2000 x64");

                if (amber_preferences_page && w) {
                    auto callback = fb2k::service_new<HostPreferencesCallback>();
                    auto instance = amber_preferences_page->instantiate(w, callback);
                    HWND page_window = instance->get_wnd();
                    ShowWindow(page_window, SW_HIDE);
                    HWND theme = GetDlgItem(page_window, kPreferencesThemeControl);
                    HWND reference = GetDlgItem(page_window, kPreferencesReferenceControl);
                    record(theme && reference && (instance->get_state() & preferences_state::resettable),
                           "Amber preferences page creates native controls");
                    record(reference && SendMessageW(reference, CB_GETCOUNT, 0, 0) == 4,
                           "VU reference choices match supported config values");
                    bool controls_fit = true;
                    for (int id : {4101, 4102, 4103, 4106, 4107, 4111})
                        controls_fit &= SendMessageW(GetDlgItem(page_window, id), CB_GETCURSEL, 0, 0) != CB_ERR;
                    for (int width : {440, 580, 780}) {
                        SetWindowPos(page_window, nullptr, 0, 0, width, 560, SWP_NOZORDER | SWP_NOACTIVATE);
                        for (HWND child = GetWindow(page_window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                            RECT bounds{};
                            GetWindowRect(child, &bounds);
                            MapWindowPoints(nullptr, page_window, reinterpret_cast<POINT*>(&bounds), 2);
                            HFONT font = reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0));
                            LOGFONTW info{};
                            controls_fit &= font && GetObjectW(font, sizeof(info), &info) && info.lfWeight == FW_NORMAL &&
                                bounds.left >= 0 && bounds.right <= width && bounds.top >= 0 && bounds.bottom <= 560;
                        }
                    }
                    record(controls_fit, "preferences use normal UI fonts and fit narrow and wide pages");
                    SetWindowPos(page_window, nullptr, 0, 0, 580, 560, SWP_NOZORDER | SWP_NOACTIVATE);
                    ShowWindow(page_window, SW_SHOWNOACTIVATE);
                    RedrawWindow(page_window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
                    capture_preferences(page_window, dir_ / "native-preferences.bmp");
                    ShowWindow(page_window, SW_HIDE);
                    if (theme) {
                        const auto saved_options = amber::preferences::amber_options();
                        const auto next_theme = saved_options.theme == amber::AmberTheme::dark
                            ? amber::AmberTheme::light : amber::AmberTheme::dark;
                        SendMessageW(theme, CB_SETCURSEL, static_cast<WPARAM>(next_theme), 0);
                        SendMessageW(page_window, WM_COMMAND,
                                     MAKEWPARAM(kPreferencesThemeControl, CBN_SELCHANGE), reinterpret_cast<LPARAM>(theme));
                        record((instance->get_state() & preferences_state::changed) != 0,
                               "Amber preferences page tracks pending edits");
                        instance->apply();
                        record(amber::preferences::amber_options().theme == next_theme,
                               "Amber preferences page applies settings to foobar2000 configStore");
                        amber::preferences::set_amber_options(saved_options);
                        view_->step(.05);
                    }
                    if (page_window) DestroyWindow(page_window);
                }
                phase_ = 1;
                write_report(false);
            } else if (phase_ == 1) {
                view_->step(0.05);
                if (view_->state().albums.empty() && ticks_ < 45) return;

                auto restored_album_metadata = [&] {
                    const auto* album = view_->state().detail_album();
                    if (!album || album->title == L"Unknown Album" || album->artist == L"Unknown Artist" ||
                        album->tracks.empty()) return false;
                    return std::all_of(album->tracks.begin(), album->tracks.end(), [](const auto& track) {
                        return !track.title.empty() && track.duration > 0.0;
                    });
                };
                if (relocated_ && !restored_album_metadata() && ticks_ < 45) return;

                if (!relocated_) {
                    int art_loaded = 0;
                    for (const auto& alb : view_->state().albums) {
                        if (view_->host().artwork(alb.key) != nullptr) ++art_loaded;
                    }
                    if (art_loaded < static_cast<int>(view_->state().albums.size()) && ticks_ < 45) return;
                    if (!presentation_playlists_prepared_) {
                        record(prepare_showcase_playlists(), "prepares a realistic Amber playlist showcase");
                        check_playlist_context();
                        presentation_playlists_prepared_ = true;
                        view_->step(.05);
                        return;
                    }
                    const auto& playlists = view_->state().playlists;
                    const bool showcase_playlists = playlists.size() >= 8 && playlists[0].track_count == 42 &&
                        playlists[0].name == L"UI space and motion";
                    if (!showcase_playlists && ticks_ < 100) return;
                    record(showcase_playlists, "loads the expanded Amber showcase playlist list");
                    const auto showcase_layout = amber::compute_amber_layout(1440.f, 900.f, view_->state());
                    const size_t visible_rows = std::min<size_t>(view_->state().playlists.size(), 8);
                    record(showcase_layout.playlist_rows.h >= showcase_layout.playlist_step * visible_rows &&
                           showcase_layout.spectrum_plot.h >= 60.f &&
                           showcase_layout.spectrum_panel.x > showcase_layout.main_panel.right(),
                           "sidebar fits eight complete real playlists with audio instruments in the playback column");
                }

                record(!view_->state().playlists.empty(), "reads real foobar playlists");
                record(!view_->state().albums.empty(), "groups real playlist tracks into albums");

                if (!relocated_) {
                    const auto& playlists = view_->state().playlists;
                    const auto playlist_layout = amber::compute_amber_layout(1440.f, 900.f, view_->state());
                    const size_t visible = std::min(playlists.size(), static_cast<size_t>(
                        std::ceil(playlist_layout.playlist_rows.h / playlist_layout.playlist_step)));
                    const auto flac_album = std::find_if(view_->state().albums.begin(), view_->state().albums.end(),
                        [](const amber::Album& album) {
                            return std::any_of(album.tracks.begin(), album.tracks.end(), [](const amber::Track& track) {
                                return std::filesystem::path(track.path).extension() == L".flac";
                            });
                        });
                    bool mosaic_keys_ready = visible > 0;
                    bool visible_art_ready = visible > 0;
                    for (size_t i = 0; i < visible; ++i) {
                        if (playlists[i].track_count > 0 && playlists[i].mosaic_keys.empty()) mosaic_keys_ready = false;
                        for (const auto& key : playlists[i].mosaic_keys) {
                            if (!view_->host().artwork(key)) visible_art_ready = false;
                        }
                    }
                    const bool embedded_mosaic_ready = flac_album != view_->state().albums.end() &&
                        !playlists.empty() && std::find(playlists.front().mosaic_keys.begin(),
                            playlists.front().mosaic_keys.end(), flac_album->key) != playlists.front().mosaic_keys.end();
                    if ((!mosaic_keys_ready || !visible_art_ready || !embedded_mosaic_ready) && ticks_ < 100) return;
                    record(mosaic_keys_ready, "builds artwork mosaic keys for visible playlists");
                    record(visible_art_ready, "loads artwork for every visible playlist mosaic");
                    record(embedded_mosaic_ready,
                           "samples playlist mosaics across the full playlist including embedded artwork");
                }

                if (relocated_) {
                    record(restored_album_metadata(), "restores selected album metadata after portable relocation");
                    record(view_->state().album_mode == amber::AlbumMode::grid, "restores album_mode after portable relocation");
                    record(view_->state().artifact_mode == amber::ArtifactMode::sleeve, "restores artifact_mode after portable relocation");
                    record(view_->state().theme == amber::ThemeId::silver_fog, "restores dual theme after portable relocation");
                    record(view_->state().density == amber::LayoutDensity::compact, "restores compact density after portable relocation");
                    record(!view_->state().favorites.empty(), "restores favorites after portable relocation");
                    bool track_fav_found = false;
                    for (const auto& alb : view_->state().albums) {
                        for (const auto& trk : alb.tracks) {
                            if (trk.favorite) { track_fav_found = true; break; }
                        }
                        if (track_fav_found) break;
                    }
                    record(track_fav_found, "restores track favorite status after portable relocation");
                    bool offset_found = false;
                    for (const auto& alb : view_->state().albums) for (const auto& track : alb.tracks) {
                        if (amber::preferences::lyric_offset(track.id) == 1.0) offset_found = true;
                    }
                    record(offset_found, "restores per-track lyric timing after portable relocation");
                    auto& state = view_->state();
                    std::ifstream anchor_file(dir_ / "expected-browse-anchor", std::ios::binary);
                    std::string expected_anchor((std::istreambuf_iterator<char>(anchor_file)), {});
                    bool browse_restored = state.depth == amber::Depth::tracks &&
                        state.detail_album_index < state.albums.size() && !expected_anchor.empty();
                    if (browse_restored) {
                        browse_restored = false;
                        for (const auto& track : state.albums[state.detail_album_index].tracks) {
                            if (portable_track_key(track) == expected_anchor) {
                                browse_restored = true;
                                break;
                            }
                        }
                    }
                    std::string browse_check = "restores album browsing position after portable relocation";
                    if (!browse_restored) {
                        browse_check += " expected=" + expected_anchor;
                        browse_check += " index=" + std::to_string(state.detail_album_index);
                        if (state.detail_album_index < state.albums.size()) {
                            for (const auto& track : state.albums[state.detail_album_index].tracks) {
                                browse_check += " id=" + track.id + " portable=" + portable_track_key(track);
                            }
                        }
                    }
                    record(browse_restored, browse_check);
                    std::vector<amber::Hit> restored_hits;
                    view_->renderer().snapshot(dir_ / "native-host-restored.png", 1440, 900, view_->state(),
                                               [this](const std::wstring& k) { return view_->host().artwork(k); },
                                               96.f, &restored_hits);
                    const bool restored_grid = std::any_of(restored_hits.begin(), restored_hits.end(), [](const amber::Hit& hit) {
                        return hit.command == amber::Command::grid_card;
                    });
                    const bool restored_tracks = std::any_of(restored_hits.begin(), restored_hits.end(), [](const amber::Hit& hit) {
                        return hit.command == amber::Command::track_play_pause;
                    });
                    record(!restored_grid && restored_tracks,
                           "restored album detail replaces the overview grid without overlapping tracks");
                    const auto detail_layout = amber::compute_amber_layout(1440.f, 900.f, view_->state());
                    record(detail_layout.gallery_art.empty() && !detail_layout.stage_art.empty() &&
                           detail_layout.stage_art.bottom() < detail_layout.track_header.y &&
                           detail_layout.track_header.bottom() <= detail_layout.track_rows.y,
                           "restored detail keeps its sleeve and playable rows in separate regions");
                    phase_ = 4;
                    write_report(true);
                    return;
                }


                int art_loaded = 0;
                for (const auto& alb : view_->state().albums) {
                    if (view_->host().artwork(alb.key) != nullptr) ++art_loaded;
                }
                record(art_loaded == static_cast<int>(view_->state().albums.size()), "loads artwork for all albums in active playlist");

                auto wall_state = view_->state();
                wall_state.depth = amber::Depth::albums;
                wall_state.album_mode = amber::AlbumMode::grid;
                wall_state.favorites_view = false;
                wall_state.lyrics_open = false;
                wall_state.queue_open = false;
                wall_state.vol_open = false;
                wall_state.amber_focus_lyrics = false;
                wall_state.grid_scroll = 0.f;
                std::vector<amber::Hit> wall_hits;
                view_->renderer().snapshot(dir_ / "native-host-album-wall.png", 1440, 900, wall_state,
                    [this](const std::wstring& key) { return view_->host().artwork(key); }, 96.f, &wall_hits);
                const bool wall_cards = std::any_of(wall_hits.begin(), wall_hits.end(), [](const amber::Hit& hit) {
                    return hit.command == amber::Command::grid_card;
                });
                record(wall_cards && art_loaded == static_cast<int>(view_->state().albums.size()),
                       "renders loaded cover artwork in the live album wall");
                auto embedded_album = std::find_if(view_->state().albums.begin(), view_->state().albums.end(),
                    [](const amber::Album& album) {
                        return std::any_of(album.tracks.begin(), album.tracks.end(), [](const amber::Track& track) {
                            return std::filesystem::path(track.path).extension() == L".flac";
                        });
                    });
                if (embedded_album != view_->state().albums.end()) {
                    const bool embedded_art_loaded =
                        view_->host().artwork(embedded_album->key) && view_->host().artwork(embedded_album->key)->width > 0;
                    record(embedded_art_loaded, "loads embedded FLAC artwork from the local regression track");
                    if (embedded_art_loaded) {
                        auto embedded_state = wall_state;
                        embedded_state.depth = amber::Depth::albums;
                        embedded_state.album_mode = amber::AlbumMode::coverflow;
                        embedded_state.cf.pos = static_cast<double>(embedded_album - view_->state().albums.begin());
                        embedded_state.cf.target = embedded_state.cf.pos;
                        embedded_state.cf.vel = 0.0;
                        embedded_state.cf.pause_remaining = 1000.0;
                        view_->renderer().snapshot(dir_ / "native-host-embedded-art.png", 1440, 900, embedded_state,
                            [this](const std::wstring& key) { return view_->host().artwork(key); });
                    }
                }
                view_->renderer().snapshot(dir_ / "native-host-playlist-art.png", 1440, 900, view_->state(),
                    [this](const std::wstring& key) { return view_->host().artwork(key); });

                const auto saved_options = amber::preferences::amber_options();
                auto verify_start_view = [&](amber::AmberStartView start_view, amber::Command expected_content,
                                             const char* name) {
                    auto options = saved_options;
                    options.view = start_view;
                    amber::preferences::set_amber_options(options);
                    view_->step(0.05);
                    std::vector<amber::Hit> view_hits;
                    view_->renderer().snapshot({}, 1440, 900, view_->state(),
                        [this](const std::wstring& key) { return view_->host().artwork(key); }, 96.f, &view_hits);
                    const bool content_present = std::any_of(view_hits.begin(), view_hits.end(), [&](const amber::Hit& hit) {
                        return hit.command == expected_content;
                    });
                    record(content_present, name);
                };
                verify_start_view(amber::AmberStartView::overview, amber::Command::grid_card,
                                  "overview preference displays album cards after restoring detail state");
                verify_start_view(amber::AmberStartView::gallery, amber::Command::coverflow_slot,
                                  "gallery preference displays CoverFlow after restoring detail state");
                verify_start_view(amber::AmberStartView::album, amber::Command::track_play_pause,
                                  "album preference displays the selected album tracklist");
                auto staged_options = saved_options;
                staged_options.view = amber::AmberStartView::stage_lyrics;
                staged_options.waveform = false;
                staged_options.translated_lyrics = false;
                staged_options.vu_reference = -6;
                amber::preferences::set_amber_options(staged_options);
                view_->step(0.05);
                record(amber::preferences::amber_options() == staged_options,
                       "foobar configStore persists Amber preferences including lyrics start view");
                record(view_->state().amber_options.view == amber::AmberStartView::stage_lyrics &&
                       view_->state().amber_focus_lyrics && !view_->state().amber_options.waveform &&
                       !view_->state().show_lyric_trans && view_->state().amber_options.vu_reference == -6,
                       "native Amber preferences update an already open panel");
                amber::preferences::set_amber_options(saved_options);
                view_->step(0.05);
                auto thumb_dir = dir_ / "cache" / "thumbs";
                size_t thumb_files = 0;
                if (std::filesystem::is_directory(thumb_dir)) {
                    for (const auto& entry : std::filesystem::directory_iterator(thumb_dir)) {
                        if (entry.is_regular_file()) ++thumb_files;
                    }
                }
                record(thumb_files > 0, "persists portable disk thumbnail cache");

                // Capture real host coverflow snapshot
                view_->renderer().snapshot(dir_ / "native-host-coverflow.png", 1440, 900, view_->state(),
                                           [this](const std::wstring& k) { return view_->host().artwork(k); });

                if (!view_->state().albums.empty()) {
                    art_refresh_key_ = view_->state().albums.front().key;
                    if (const auto* pixels = view_->host().artwork(art_refresh_key_)) {
                        art_refresh_revision_ = pixels->revision;
                        art_refresh_original_color_ = artwork_average_color(pixels);
                    }
                    auto& art_state = view_->state();
                    art_state.depth = amber::Depth::albums;
                    art_state.album_mode = amber::AlbumMode::grid;
                    art_state.favorites_view = false;
                    art_state.lyrics_open = false;
                    art_state.grid_scroll = 0.f;
                    art_state.playlist_scroll = 0.f;

                    if (!art_state.albums.front().tracks.empty()) {
                        const auto profile = amber::preferences::profile_dir();
                        const auto fixture_root = profile.parent_path().parent_path() / "music" / "fixtures";
                        art_refresh_cover_ = std::filesystem::path(art_state.albums.front().tracks.front().path).parent_path() / "cover.jpg";
                        art_refresh_backup_ = dir_ / "cover-refresh-original.jpg";
                        std::error_code ec;
                        const auto relative_cover = std::filesystem::relative(art_refresh_cover_, fixture_root, ec);
                        const bool inside_fixture = !ec && !relative_cover.empty() &&
                            relative_cover.begin()->wstring() != L"..";
                        std::filesystem::path replacement;
                        if (inside_fixture) {
                            for (std::filesystem::recursive_directory_iterator it(fixture_root, ec), end;
                                 !ec && it != end; it.increment(ec)) {
                                if (it->is_regular_file(ec) && it->path().filename() == L"cover.jpg" &&
                                    it->path() != art_refresh_cover_) {
                                    replacement = it->path();
                                    break;
                                }
                            }
                        }
                        if (!replacement.empty()) {
                            std::filesystem::copy_file(art_refresh_cover_, art_refresh_backup_,
                                std::filesystem::copy_options::overwrite_existing, ec);
                            if (!ec) std::filesystem::copy_file(replacement, art_refresh_cover_,
                                std::filesystem::copy_options::overwrite_existing, ec);
                        }
                        record(!ec && !replacement.empty(), "prepares a second isolated cover to verify refresh");
                    }
                    view_->invoke(amber::Command::refresh_artwork);
                    view_->step(.05);
                    const auto* visible = view_->host().artwork(art_refresh_key_);
                    record(art_refresh_revision_ && visible && visible->revision >= art_refresh_revision_ &&
                           visible->width && visible->height,
                           "manual cover refresh keeps the current cover visible during the background reload");
                    phase_ = 11;
                    phase_ticks_ = 0;
                    write_report(false);
                    return;
                }

                // Test starting real playback on first track of first album
                view_->state().depth = amber::Depth::tracks;
                view_->state().detail_album_index = 0;
                view_->invoke(amber::Command::track_play, 0);
                phase_ = 2;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 11) {
                ++phase_ticks_;
                view_->step(.05);
                const auto* refreshed = view_->host().artwork(art_refresh_key_);
                if ((!refreshed || refreshed->revision <= art_refresh_revision_) && phase_ticks_ < 60) return;
                const bool changed = refreshed && refreshed->revision > art_refresh_revision_ &&
                    artwork_color_distance(artwork_average_color(refreshed), art_refresh_original_color_) > 8.0;
                std::error_code restore_error;
                if (!art_refresh_backup_.empty() && std::filesystem::is_regular_file(art_refresh_backup_)) {
                    std::filesystem::copy_file(art_refresh_backup_, art_refresh_cover_,
                        std::filesystem::copy_options::overwrite_existing, restore_error);
                    std::error_code remove_error;
                    std::filesystem::remove(art_refresh_backup_, remove_error);
                }
                record(changed, "manual cover refresh replaces the old disk thumbnail with updated artwork");
                record(!restore_error, "restores the isolated fixture artwork after refresh verification");
                if (!changed || restore_error) {
                    write_report(false);
                    return;
                }
                art_refresh_revision_ = refreshed->revision;
                view_->invoke(amber::Command::refresh_artwork);
                view_->step(.05);
                phase_ = 12;
                phase_ticks_ = 0;
                write_report(false);
                return;
            } else if (phase_ == 12) {
                ++phase_ticks_;
                view_->step(.05);
                const auto* refreshed = view_->host().artwork(art_refresh_key_);
                if ((!refreshed || refreshed->revision <= art_refresh_revision_) && phase_ticks_ < 60) return;
                record(refreshed && refreshed->revision > art_refresh_revision_ &&
                       artwork_color_distance(artwork_average_color(refreshed), art_refresh_original_color_) < 6.0,
                       "restores the original cover after the refresh test");
                view_->state().depth = amber::Depth::tracks;
                view_->state().detail_album_index = embedded_album_index();
                view_->invoke(amber::Command::track_play, 0);
                phase_ = 2;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 2) {
                ++phase_ticks_;
                view_->step(0.05);
                auto pc = playback_control::get();
                if ((!pc->is_playing() || view_->state().playback.title.empty()) && phase_ticks_ < 30) return;
                if (!eslyric_checked_ && std::filesystem::exists(dir_ / "check-eslyric")) {
                    eslyric_checked_ = true;
                    record(view_->state().eslyric_available, "connects to installed ESLyric automation without registry changes");
                    metadb_handle_ptr now;
                    if (pc->get_now_playing(now)) {
                        pfc::string8 native;
                        if (filesystem::g_get_native_path(now->get_path(), native)) {
                            auto file = std::filesystem::path(reinterpret_cast<const char8_t*>(native.c_str()));
                            file.replace_extension(L".lrc");
                            eslyric_fixture_paths_.push_back(file);
                            std::ofstream lyric(file, std::ios::binary | std::ios::trunc);
                            lyric << "[00:00.00]ESLyric integration fixture\n[00:05.00]Native callback received\n";
                        }
                    }
                    const auto lyrics_dir = dir_.parent_path() / "lyrics";
                    std::filesystem::create_directories(lyrics_dir);
                    auto clean_name = [](std::wstring text) {
                        for (auto& ch : text) if (std::wstring_view(L"<>:\"/\\|?*").find(ch) != std::wstring_view::npos) ch = L'_';
                        return text;
                    };
                    const auto& playing = view_->state().playback;
                    for (const auto& name : {playing.title, playing.artist + L" - " + playing.title}) {
                        const auto file = lyrics_dir / (clean_name(name) + L".lrc");
                        eslyric_fixture_paths_.push_back(file);
                        std::ofstream lyric(file, std::ios::binary | std::ios::trunc);
                        lyric << "[00:00.00]ESLyric integration fixture\n[00:05.00]Native callback received\n";
                    }
                    lyric_observer_ = std::make_unique<amber::ESLyricBridge>();
                    record(lyric_observer_->connect(nullptr), "connects a second ESLyric panel independently");
                    lyric_observer_->track(playing.track_id, playing.title, playing.artist, {});
                    stale_lyric_observer_ = std::make_unique<amber::ESLyricBridge>();
                    record(stale_lyric_observer_->connect(nullptr), "connects an ESLyric panel with another track identity");
                    stale_lyric_observer_->track("old-track", L"An obsolete song", L"Previous artist", {});
                    {
                        amber::ESLyricBridge temporary;
                        record(temporary.connect(nullptr), "connects and unloads a temporary ESLyric panel");
                    }
                    view_->invoke(amber::Command::lyrics_reload);
                    phase_ = 13;
                    phase_ticks_ = 0;
                    write_report(false);
                    return;
                }
                if (!view_->state().waveform && phase_ticks_ < 60) return;
                // Cached waveform decoding can finish before audio output starts.
                // Seek into the musical passage and wait for the output clock.
                if (!spectrum_seeked_) {
                    pc->playback_seek(45.0);
                    spectrum_seeked_ = true;
                    phase_ticks_ = 0;
                    return;
                }
                if (pc->playback_get_position() < 46.0 && phase_ticks_ < 40) return;
                if (audio_motion_frames_ < 64) {
                    if (audio_motion_frames_ == 0) {
                        std::filesystem::create_directories(dir_ / "audio-motion");
                        SetTimer(timer_wnd_, 1, 50, nullptr);
                    }
                    auto motion = view_->state();
                    motion.depth = amber::Depth::tracks;
                    motion.detail_album_index = embedded_album_index();
                    motion.amber_focus_lyrics = false;
                    motion.hover_command = amber::Command::none;
                    const auto frame = dir_ / "audio-motion" / ("frame-" + std::to_string(audio_motion_frames_) + ".png");
                    motion_renderer_.snapshot(frame, 1440, 900, motion,
                        [this](const std::wstring& key) { return view_->host().artwork(key); }, 96.f, nullptr, true);
                    ++audio_motion_frames_;
                    if (audio_motion_frames_ == 64) SetTimer(timer_wnd_, 1, 200, nullptr);
                    return;
                }
                record(pc->is_playing(), "real playback starts from album detail");
                record(!view_->state().playback.title.empty(), "playback metadata populates dock");
                record(view_->state().waveform != nullptr, "decodes the active track into a real waveform");

                auto playing_coverflow = view_->state();
                playing_coverflow.depth = amber::Depth::albums;
                playing_coverflow.album_mode = amber::AlbumMode::coverflow;
                playing_coverflow.cf.pos = static_cast<double>(embedded_album_index());
                playing_coverflow.cf.target = playing_coverflow.cf.pos;
                playing_coverflow.cf.vel = 0.0;
                playing_coverflow.cf.pause_remaining = 1000.0;
                view_->renderer().snapshot(dir_ / "native-host-coverflow-playing.png", 1440, 900, playing_coverflow,
                                           [this](const std::wstring& k) { return view_->host().artwork(k); });
                playing_coverflow.depth = amber::Depth::tracks;
                playing_coverflow.detail_album_index = embedded_album_index();
                view_->renderer().snapshot(dir_ / "native-host-gallery-tracks.png", 1920, 1125, playing_coverflow,
                                           [this](const std::wstring& k) { return view_->host().artwork(k); }, 120.f);
                // Composition fixture transcribed from the user's supplied screenshot.
                // Only this copied render state changes; the host library is untouched.
                auto reference = playing_coverflow;
                auto& record_album = reference.albums[embedded_album_index()];
                record_album.title = L"一场游戏一场梦";
                record_album.artist = L"王杰";
                const std::array<std::pair<const wchar_t*, double>, 10> songs{{
                    {L"一场游戏一场梦", 258}, {L"只因我爱你", 240}, {L"别再说想我", 251},
                    {L"惦记这一些", 270}, {L"心里的呼唤", 271}, {L"安妮", 254},
                    {L"风和雾", 255}, {L"故事的角色", 329}, {L"说声珍重", 316}, {L"一场游戏一场梦II", 198}}};
                const auto template_track = record_album.tracks.front();
                record_album.tracks.clear();
                for (size_t i = 0; i < songs.size(); ++i) {
                    auto track = template_track;
                    track.title = songs[i].first;
                    track.duration = songs[i].second;
                    track.artist = L"王杰";
                    track.number = static_cast<unsigned>(i + 1);
                    track.id = "reference-track-" + std::to_string(i);
                    track.source_index = i;
                    record_album.tracks.push_back(std::move(track));
                }
                reference.playback.title = record_album.tracks.front().title;
                reference.playback.track_id = record_album.tracks.front().id;
                reference.playback.playing_item_index = 0;
                reference.playback.duration = 258;
                reference.playback.elapsed = 48;
                reference.focused_track_index = -1;
                reference.status_notice_timer = 0;
                reference.lyrics = {{0, L"作词  王文清", {}}, {12, L"作曲  王文清", {}},
                    {24, L"不要谈什么分离", {}}, {36, L"我不会因为这样而哭泣", {}},
                    {48, L"那只是昨夜的一场梦而已", {}}, {60, L"不要说愿不愿意", {}},
                    {72, L"我不会因为这样而在意", {}}, {84, L"那只是昨夜的一场游戏", {}},
                    {96, L"那只是一场游戏一场梦", {}}};
                ++reference.lyrics_revision;
                reference.lyrics_synced = true;
                reference.lyrics_scroll = 0;
                reference.user_lyric_offset = 0;
                const std::array<const wchar_t*, 8> names{L"侯德健", L"童安格", L"周治平", L"王杰", L"陈升", L"华语群星", L"中島みゆき", L"Dire Straits"};
                reference.playlists.resize(26, reference.playlists.front());
                for (size_t i = 0; i < reference.playlists.size(); ++i) {
                    reference.playlists[i].name = names[i % names.size()];
                    reference.playlists[i].mosaic_keys = {reference.albums[i % reference.albums.size()].key};
                }
                reference.playlist_index = 3;
                reference.playlists[3].mosaic_keys = {record_album.key};
                view_->renderer().snapshot(dir_ / "reference-layout-dpi125.png", 1920, 1125, reference,
                    [this](const std::wstring& key) { return view_->host().artwork(key); }, 120.f);
                reference.depth = amber::Depth::albums;
                view_->renderer().snapshot(dir_ / "reference-coverflow-dpi125.png", 1920, 1125, reference,
                    [this](const std::wstring& key) { return view_->host().artwork(key); }, 120.f);
                reference.album_mode = amber::AlbumMode::grid;
                view_->renderer().snapshot(dir_ / "reference-wall-dpi125.png", 1920, 1125, reference,
                    [this](const std::wstring& key) { return view_->host().artwork(key); }, 120.f);
                const auto& bands = view_->state().audio.spectrum;
                {
                    std::ofstream spectrum_report(dir_ / "spectrum-levels.json");
                    spectrum_report << "[";
                    for (size_t i = 0; i < bands.size(); ++i) spectrum_report << (i ? "," : "") << bands[i];
                    spectrum_report << "]\n";
                }
                record(*std::max_element(bands.begin(), bands.end()) > .18f &&
                       std::count_if(bands.begin(), bands.end(), [](float value) { return value > .10f; }) >= 8,
                       "real music drives a visible spectrum across multiple frequency bands");

                // Test stop-after-current toggle
                check_playback_menu();
                bool before_stop = pc->get_stop_after_current();
                view_->invoke(amber::Command::toggle_stop_after);
                record(pc->get_stop_after_current() != before_stop, "stop-after-current toggles on real host");
                view_->invoke(amber::Command::toggle_stop_after);

                // Test pause & resume
                view_->invoke(amber::Command::play_pause);
                record(pc->is_paused(), "real playback pauses");
                view_->renderer().snapshot(dir_ / "native-host-detail.png", 1440, 900, view_->state(),
                                           [this](const std::wstring& k) { return view_->host().artwork(k); });
                view_->invoke(amber::Command::play_pause);

                // Test playlist creation
                auto pm = playlist_manager::get();
                size_t pl_before = pm->get_playlist_count();
                view_->invoke(amber::Command::open_new_playlist);
                HWND create_editor = GetDlgItem(view_->window(), 4201);
                record(create_editor && view_->state().creating_playlist, "new playlist opens a native text editor in the real host");
                if (create_editor) {
                    SetWindowTextW(create_editor, L"Amber 夜间收藏");
                    SendMessageW(create_editor, WM_IME_STARTCOMPOSITION, 0, 0);
                    SendMessageW(create_editor, WM_KEYDOWN, VK_RETURN, 0);
                    record(view_->state().creating_playlist && pm->get_playlist_count() == pl_before,
                        "IME confirmation keeps the real new-playlist editor open");
                    SendMessageW(create_editor, WM_IME_ENDCOMPOSITION, 0, 0);
                    SendMessageW(create_editor, WM_KEYDOWN, VK_RETURN, 0);
                }
                pfc::string8 created_name;
                pm->playlist_get_name(pm->get_active_playlist(), created_name);
                record(pm->get_playlist_count() == pl_before + 1 &&
                    std::wstring(pfc::stringcvt::string_wide_from_utf8(created_name.c_str()).get_ptr()) == L"Amber 夜间收藏", "creates a real foobar playlist with its complete Unicode name");
                view_->invoke(amber::Command::open_new_playlist);
                if (HWND cancel_editor = GetDlgItem(view_->window(), 4201)) {
                    SetWindowTextW(cancel_editor, L"Cancel");
                    SendMessageW(cancel_editor, WM_KEYDOWN, VK_ESCAPE, 0);
                }
                record(!view_->state().creating_playlist && pm->get_playlist_count() == pl_before + 1,
                    "Escape cancels real playlist creation without changing the library");
                view_->invoke(amber::Command::select_playlist, 0);

                // Test queue add & flush
                if (pm->playlist_get_item_count(0) > 0) {
                    pm->queue_add_item_playlist(0, 0);
                    view_->step(0.05);
                    record(pm->queue_get_count() >= 1 && !view_->state().queue.empty(), "reads real playback queue");
                    view_->invoke(amber::Command::queue_clear);
                    record(pm->queue_get_count() == 0, "flushes real playback queue");
                }

                // Test portable persistence state for relocation verification
                check_failed_state_write();
                auto preferences_before = amber::preferences::revision();
                bool sidebar_before = view_->state().sidebar_collapsed;
                for (int i = 0; i < 30; ++i) view_->invoke(amber::Command::toggle_sidebar);
                record(amber::preferences::revision() == preferences_before,
                       "sidebar toggles do not invalidate library favorites");
                amber::preferences::flush();
                std::ifstream saved_file(dir_ / "state.json", std::ios::binary);
                std::string saved((std::istreambuf_iterator<char>(saved_file)), {});
                record(saved.find(std::string("\"sidebar_collapsed\": ") + (sidebar_before ? "true" : "false")) != std::string::npos,
                       "rapid sidebar toggles persist the latest state");
                view_->invoke(amber::Command::toggle_fav_now);
                view_->state().album_mode = amber::AlbumMode::grid;
                view_->state().artifact_mode = amber::ArtifactMode::sleeve;
                view_->state().theme = amber::ThemeId::silver_fog;
                view_->host().save_settings(view_->state());
                amber::preferences::flush();
                record(std::filesystem::is_regular_file(dir_ / "state.json"), "persists portable state.json");
                // Exercise the same command used by the native playlist context menu.
                duplicate_playlist_ = pl_before;
                metadb_handle_list repeated;
                auto handle = pm->playlist_get_item_handle(0, 0);
                repeated.add_item(handle);
                repeated.add_item(handle);
                pm->playlist_add_items(duplicate_playlist_, repeated, pfc::bit_array_false());
                view_->invoke(amber::Command::play_playlist, duplicate_playlist_);
                phase_ = 5;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 13) {
                ++phase_ticks_;
                view_->step(.05);
                const auto& state = view_->state();
                const bool received_local = state.lyrics_source.starts_with(L"ESLyric") &&
                    state.lyrics_raw.find(L"ESLyric integration fixture") != std::wstring::npos;
                if (!received_local && phase_ticks_ < 100) return;
                record(received_local,
                       "receives and displays real ESLyric lyrics after a manual reload");
                const auto observer_lyric = lyric_observer_->take();
                record(observer_lyric && observer_lyric->text.find(L"ESLyric integration fixture") != std::wstring::npos,
                       "multiple panels receive lyrics after another panel unloads");
                record(!stale_lyric_observer_->take(), "ignores ESLyric callbacks belonging to another track");
                lyric_observer_.reset();
                stale_lyric_observer_.reset();
                for (const auto& path : eslyric_fixture_paths_) std::filesystem::remove(path);
                std::ofstream marker(dir_ / "eslyric-search-opening");
                marker << "ready";
                marker.close();
                view_->invoke(amber::Command::lyrics_search);
                phase_ = 14;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 14) {
                ++phase_ticks_;
                view_->step(.05);
                const bool selected = view_->state().lyrics_raw.find(L"ESLyric search selection verified") != std::wstring::npos;
                if ((!std::filesystem::exists(dir_ / "eslyric-search-verified") || !selected) && phase_ticks_ < 125) return;
                record(std::filesystem::exists(dir_ / "eslyric-search-verified"),
                       "opens the real ESLyric search dialog from Amber while playback continues");
                record(selected, "selecting a result in native ESLyric search updates Amber lyrics");
                record(view_->state().lyrics_source.find(L"Amber integration fixture") != std::wstring::npos,
                       "preserves the selected ESLyric provider source");
                std::ofstream(dir_ / "eslyric-selection-verified") << "selected";
                view_->renderer().snapshot(dir_ / "native-host-eslyric.png", 1440, 900, view_->state(),
                    [this](const std::wstring& key) { return view_->host().artwork(key); });
                phase_ = 2;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 5 || phase_ == 51 || phase_ == 52) {
                view_->step(.05);
                size_t playing_playlist = 0, playing_item = 0;
                const bool started = playlist_manager::get()->get_playing_item_location(&playing_playlist, &playing_item) &&
                    playing_playlist == duplicate_playlist_ && playing_item == 0;
                if ((view_->state().busy || !started) && ++phase_ticks_ < 50) return;
                auto& state = view_->state();
                record(state.playlist_index == duplicate_playlist_ && state.catalog_playlist_id == state.active_playlist_id &&
                       state.playlists[duplicate_playlist_].id == state.active_playlist_id, "playlist context playback commits the selected playlist identity");
                record(state.albums.size() == 1 && state.albums[0].tracks.size() == 2, "duplicate playlist entries stay in one real album");
                if (phase_ != 52 && state.albums.size() == 1 && state.albums[0].tracks.size() == 2) {
                    if (phase_ == 5) {
                        check_media_menus();
                        check_playlist_removal();
                        phase_ = 51;
                    } else {
                        check_stale_playlist_removal();
                        phase_ = 52;
                    }
                    view_->invoke(amber::Command::play_playlist, duplicate_playlist_);
                    phase_ticks_ = 0;
                    return;
                }
                if (phase_ == 52) {
                    SendMessageW(view_->window(), WM_KEYDOWN, VK_DELETE, 0);
                    record(state.focused_track_index == -1 && state.focus_command != amber::Command::track_select &&
                           playlist_manager::get()->playlist_get_item_count(duplicate_playlist_) == 2,
                           "a rebuilt playlist cannot inherit a destructive keyboard target from an older row");
                }
                state.depth = amber::Depth::tracks;
                state.detail_album_index = 0;
                view_->invoke(amber::Command::track_play, 1);
                phase_ = 6;
                phase_ticks_ = 0;
            } else if (phase_ == 6) {
                view_->step(.05);
                auto pm = playlist_manager::get();
                size_t pl = 0, item = 0;
                const bool selected = pm->get_playing_item_location(&pl, &item) && pl == duplicate_playlist_ && item == 1;
                const auto& state = view_->state();
                const bool metadata_ready = !state.playback.track_id.empty() && !state.albums.empty() &&
                    state.albums[0].tracks.size() > 1 && state.playback.track_id == state.albums[0].tracks[1].id;
                if ((!selected || !metadata_ready) && ++phase_ticks_ < 25) return;
                std::ofstream(dir_ / "repeated-playback.log") << "playlist=" << pl << " expected=" << duplicate_playlist_
                    << " item=" << item << " metadata=" << metadata_ready << " wait_ticks=" << phase_ticks_ << '\n';
                record(selected,
                       "playing a repeated track uses its exact playlist occurrence");
                record(metadata_ready, "playback metadata is ready before per-track lyric adjustments");
                SetFocus(view_->window());
                view_->invoke(amber::Command::track_select, 0);
                const auto* album = state.detail_album();
                record(album && state.track_row_selected(0) && !state.track_row_selected(1) &&
                       state.focus_index == 0 && !state.track_is_current(*album, 0) && state.track_is_current(*album, 1),
                       "selecting the first repeated row keeps the playback highlight on the second occurrence");
                auto pc = playback_control::get();
                pc->pause(true);
                view_->step(.05);
                album = state.detail_album();
                record(album && state.playback.paused && state.track_row_selected(0) &&
                       !state.track_is_current(*album, 0) && state.track_is_current(*album, 1),
                       "pausing preserves the playback highlight independently of the selected row");
                const float scroll = state.detail_scroll;
                click_navigation(amber::Command::locate_now_playing);
                record(state.focus_command == amber::Command::locate_now_playing &&
                       state.track_row_selected(0) && !state.track_row_selected(1) && state.detail_scroll == scroll &&
                       pc->is_paused() && pm->get_playing_item_location(&pl, &item) && pl == duplicate_playlist_ && item == 1,
                       "the unified locate button keeps the visible paused occurrence and the existing selection");
                view_->invoke(amber::Command::track_select, 1);
                SendMessageW(view_->window(), WM_KEYDOWN, VK_RETURN, 0);
                const bool resumed = !pc->is_paused();
                SendMessageW(view_->window(), WM_KEYDOWN, VK_RETURN, 0);
                record(resumed && !pc->is_paused() && pm->get_playing_item_location(&pl, &item) &&
                       pl == duplicate_playlist_ && item == 1, "Enter resumes and keeps playing the selected repeated occurrence");
                view_->invoke(amber::Command::track_play_pause, 1);
                record(pc->is_paused(), "the track playback button can pause the current native occurrence");
                pc->pause(true);
                view_->invoke(amber::Command::lyric_offset_reset);
                view_->invoke(amber::Command::lyric_offset_later);
                view_->invoke(amber::Command::lyric_offset_later);
                timing_track_ = view_->state().playback.track_id;
                record(amber::preferences::lyric_offset(timing_track_) == 1.0, "per-track lyric timing is saved");
                amber::preferences::set_lyric_offset("temporary-check#0", -2.0);
                amber::preferences::set_lyric_offset("temporary-check#0", 0.0);
                record(amber::preferences::lyric_offset("temporary-check#0") == 0.0, "lyric reset removes only that track adjustment");
                navigation_options_ = amber::preferences::amber_options();
                auto options = navigation_options_;
                options.view = amber::AmberStartView::overview;
                amber::preferences::set_amber_options(options);
                view_->step(.05);
                click_navigation(amber::Command::dock_cover);
                record(state.amber_focus_lyrics && !state.busy,
                       "bottom artwork opens immersive lyrics");
                click_navigation(amber::Command::dock_cover);
                record(!state.amber_focus_lyrics && state.depth == amber::Depth::albums &&
                       state.album_mode == amber::AlbumMode::grid && !state.busy,
                       "clicking bottom artwork again returns to the album wall");
                view_->invoke(amber::Command::select_playlist, 0);
                phase_ = 61;
                phase_ticks_ = 0;
            } else if (phase_ == 61) {
                view_->step(.05);
                if (view_->state().busy && ++phase_ticks_ < 50) return;
                view_->invoke(amber::Command::amber_overview);
                view_->invoke(amber::Command::grid_card, 0);
                click_navigation(amber::Command::locate_now_playing);
                phase_ = 7;
                phase_ticks_ = 0;
            } else if (phase_ == 7) {
                view_->step(.05);
                if (view_->state().busy && ++phase_ticks_ < 50) return;
                auto& state = view_->state();
                record(state.playlist_index == duplicate_playlist_ && state.depth == amber::Depth::tracks &&
                       state.focused_track_index == 1 && state.focus_command == amber::Command::track_select &&
                       state.focus_index == 1 && state.catalog_playlist_id == state.active_playlist_id,
                       "the detail locate button waits for the playing playlist and focuses the exact repeated row");
                auto options = amber::preferences::amber_options();
                options.spectrum = !options.spectrum;
                amber::preferences::set_amber_options(options);
                view_->step(.05);
                record(state.depth == amber::Depth::tracks && state.focused_track_index == 1 &&
                       state.detail_album_key == state.playback.album_key && playback_control::get()->is_paused(),
                       "unrelated preferences leave the paused playing album and its selected occurrence in place");
                view_->invoke(amber::Command::track_enqueue, 1);
                pfc::list_t<t_playback_queue_item> queue;
                playlist_manager::get()->queue_get_contents(queue);
                record(queue.get_count() > 0 && queue[queue.get_count() - 1].m_playlist == duplicate_playlist_ &&
                       queue[queue.get_count() - 1].m_item == 1, "enqueue after locate uses the located playlist occurrence");
                view_->invoke(amber::Command::queue_clear);
                view_->invoke(amber::Command::back_to_albums);
                record(state.depth == amber::Depth::albums && state.album_mode == amber::AlbumMode::grid,
                       "Back from the playing album returns to the wall");
                view_->invoke(amber::Command::select_playlist, 0);
                click_navigation(amber::Command::locate_now_playing);
                view_->invoke(amber::Command::amber_gallery);
                phase_ = 71;
                phase_ticks_ = 0;
            } else if (phase_ == 71) {
                view_->step(.05);
                if (view_->state().busy && ++phase_ticks_ < 50) return;
                record(view_->state().depth == amber::Depth::albums && view_->state().album_mode == amber::AlbumMode::coverflow,
                       "a newer gallery selection takes priority over an in-flight locate navigation");
                view_->invoke(amber::Command::select_playlist, 0);
                click_navigation(amber::Command::locate_now_playing);
                view_->invoke(amber::Command::select_playlist, 0);
                amber::preferences::set_amber_options(navigation_options_);
                phase_ = 8;
                phase_ticks_ = 0;
            } else if (phase_ == 8) {
                view_->step(.05);
                if (view_->state().busy && ++phase_ticks_ < 50) return;
                record(view_->state().playlist_index == 0 && view_->state().catalog_playlist_id == view_->state().active_playlist_id,
                       "later playlist selection cancels pending locate results");
                view_->invoke(amber::Command::grid_card, saved_album_index());
                view_->host().save_browse(view_->state());
                view_->invoke(amber::Command::select_playlist, duplicate_playlist_);
                view_->invoke(amber::Command::select_playlist, 0);
                phase_ = 9;
                phase_ticks_ = 0;
            } else if (phase_ == 9) {
                view_->step(.05);
                if (view_->state().busy && ++phase_ticks_ < 50) return;
                record(view_->state().depth == amber::Depth::tracks && view_->state().detail_album_index == saved_album_index(),
                       "switching playlists restores the saved album");
                prepare_tag_checks();
                phase_ = 89;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ >= 89 && phase_ <= 94) {
                advance_tag_checks();
            } else if (phase_ == 95) {
                view_->begin_measurement();
                measure_start_ = std::chrono::steady_clock::now();
                cpu_start_ = cpu_ms();
                memory_peak_ = memory_start_ = memory_mb();
                phase_ = 10;
                phase_ticks_ = 0;
                write_report(false);
            } else if (phase_ == 10) {
                ++phase_ticks_;
                memory_peak_ = std::max(memory_peak_, memory_mb());
                if (phase_ticks_ == 1) view_->invoke(amber::Command::morph_coverflow);
                if (phase_ticks_ == 41) view_->invoke(amber::Command::morph_grid);
                if (phase_ticks_ == 81) view_->invoke(amber::Command::grid_card, saved_album_index());
                if (phase_ticks_ == 121) view_->invoke(amber::Command::toggle_lyrics);
                RECT rc{};
                GetClientRect(view_->window(), &rc);
                float scale = GetDpiForWindow(view_->window()) / 96.f;
                const bool is_dash = view_->state().amber_dashboard;
                amber::Rect button{};
                amber::Rect stage{};
                if (is_dash) {
                    auto dash = amber::compute_amber_layout(rc.right / scale, rc.bottom / scale, view_->state());
                    button = dash.sidebar_toggle;
                    stage = dash.main_panel;
                } else {
                    auto layout = amber::compute_layout(rc.right / scale, rc.bottom / scale, view_->state());
                    button = layout.sidebar_btn;
                    stage = layout.main_stage;
                }
                if (phase_ticks_ <= 120 && phase_ticks_ % 3 == 0 && !button.empty()) {
                    LPARAM point = MAKELPARAM(static_cast<int>(button.cx() * scale), static_cast<int>(button.cy() * scale));
                    PostMessageW(view_->window(), WM_LBUTTONDOWN, MK_LBUTTON, point);
                    PostMessageW(view_->window(), WM_LBUTTONUP, 0, point);
                } else if (phase_ticks_ % 2 == 0 && !stage.empty()) {
                    POINT point{static_cast<LONG>(stage.cx() * scale), static_cast<LONG>(stage.cy() * scale)};
                    ClientToScreen(view_->window(), &point);
                    PostMessageW(view_->window(), WM_MOUSEWHEEL, MAKEWPARAM(0, phase_ticks_ % 4 ? 120 : -120), MAKELPARAM(point.x, point.y));
                }
                if (phase_ticks_ < 160) return;
                write_metrics();
                record(view_->timings().draw_ms.size() > 100 && view_->timings().input_ms.size() > 20,
                       "sustained real-window interaction records frames and input latency");
                view_->invoke(amber::Command::toggle_density);
                record(view_->state().density == amber::LayoutDensity::compact, "density control switches real host to compact layout");
                view_->state().lyrics_open = false;
                view_->state().lyrics_progress = 0.f;
                playback_control::get()->stop();
                for (int i = 0; i < 8 && playback_control::get()->is_playing(); ++i) view_->step(.05);
                view_->invoke(amber::Command::grid_card, saved_album_index());
                view_->state().album_mode = amber::AlbumMode::grid;
                view_->state().artifact_mode = amber::ArtifactMode::sleeve;
                view_->state().theme = amber::ThemeId::silver_fog;
                view_->state().amber_options.theme = amber::AmberTheme::light;
                view_->state().amber_options_mask |= 1u;
                amber::preferences::set_amber_options(view_->state().amber_options);
                view_->host().save_settings(view_->state());
                view_->host().save_browse(view_->state());
                amber::preferences::flush();
                const auto* browse_album = view_->state().detail_album();
                const std::string browse_anchor = browse_album && !browse_album->tracks.empty()
                    ? portable_track_key(browse_album->tracks.front()) : std::string{};
                std::ofstream expected_anchor(dir_ / "expected-browse-anchor", std::ios::binary | std::ios::trunc);
                expected_anchor << browse_anchor;
                record(!browse_anchor.empty(), "records portable album browsing anchor");
                std::ifstream saved_state_file(dir_ / "state.json", std::ios::binary);
                std::string saved_state((std::istreambuf_iterator<char>(saved_state_file)), {});
                record(!browse_anchor.empty() && saved_state.find(browse_anchor) != std::string::npos,
                       "persists the selected portable album browsing anchor");
                std::ofstream marker(dir_ / "relocation-stage", std::ios::binary);
                marker << "ready\n";
                phase_ = 3;
                write_report(true);
            }
        } catch (const std::exception& ex) {
            error_ = ex.what();
            write_report(false);
        }
    }

    std::filesystem::path dir_;
    size_t saved_album_index() const { return view_->state().albums.size() > 1 ? 1 : 0; }
    size_t embedded_album_index() const {
        const auto& albums = view_->state().albums;
        for (size_t i = 0; i < albums.size(); ++i) {
            if (std::any_of(albums[i].tracks.begin(), albums[i].tracks.end(), [](const amber::Track& track) {
                return std::filesystem::path(track.path).extension() == L".flac";
            })) return i;
        }
        return 0;
    }
    void click_navigation(amber::Command command) {
        view_->render_now();
        const HWND window = view_->window();
        const auto bounds = amber::panel_client_bounds(window);
        const auto layout = amber::compute_amber_layout(bounds.w, bounds.h, view_->state());
        const auto& target = (command == amber::Command::locate_playing_track || command == amber::Command::locate_now_playing)
            ? layout.locate_btn :
            command == amber::Command::dock_meta ? layout.dock_meta : layout.dock_cover;
        const float scale = GetDpiForWindow(window) / 96.f;
        const LPARAM point = MAKELPARAM(static_cast<SHORT>(target.cx() * scale), static_cast<SHORT>(target.cy() * scale));
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(window, WM_LBUTTONUP, 0, point);
    }
    amber::AmberOptions navigation_options_;
    size_t duplicate_playlist_ = 0;
    size_t tag_playlist_ = pfc::infinite_size;
    std::string timing_track_;
    std::wstring art_refresh_key_;
    uint64_t art_refresh_revision_ = 0;
    std::array<double, 3> art_refresh_original_color_{};
    std::filesystem::path art_refresh_cover_;
    std::filesystem::path art_refresh_backup_;
    double create_ms_ = 0.0;
    double cpu_start_ = 0.0;
    double memory_start_ = 0.0;
    double memory_peak_ = 0.0;
    std::chrono::steady_clock::time_point measure_start_;
    bool relocated_ = false;
    bool bootstrap_cui_ = false;
    bool presentation_playlists_prepared_ = false;
    HWND timer_wnd_ = nullptr;
    std::unique_ptr<amber::NativeView> view_;
    int phase_ = 0;
    bool eslyric_checked_ = false;
    bool spectrum_seeked_ = false;
    int audio_motion_frames_ = 0;
    amber::Renderer motion_renderer_;
    std::unique_ptr<amber::ESLyricBridge> lyric_observer_, stale_lyric_observer_;
    std::vector<std::filesystem::path> eslyric_fixture_paths_;
    int ticks_ = 0;
    int phase_ticks_ = 0;
    std::vector<CheckItem> checks_;
    std::string error_;
};

initquit_factory_t<HostCheckRunner> g_host_check_factory;

} // namespace
