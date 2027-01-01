#include <foobar2000/SDK/foobar2000.h>
#include <foobar2000/SDK/coreDarkMode.h>

#include "../core/model.h"
#include "../host/persistence.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

const GUID kAmberPreferencesGuid = {0xd514c366, 0xf4f9, 0x41af, {0x99, 0xa8, 0xf5, 0x57, 0xbf, 0xd3, 0x63, 0xd1}};

enum : int {
    kTheme = 4101,
    kView,
    kPlaybackOrder,
    kLyrics,
    kTranslations,
    kRomaji,
    kLyricSize,
    kFocusLyricSize,
    kSpectrum,
    kWaveform,
    kReducedMotion,
    kReference,
    kLanguage,
};

HFONT create_native_ui_font(UINT dpi) {
    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    using SpiForDpiFn = BOOL(WINAPI*)(UINT, UINT, PVOID, UINT, UINT);
    static SpiForDpiFn s_spi_dpi = []() -> SpiForDpiFn {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        return u32 ? reinterpret_cast<SpiForDpiFn>(GetProcAddress(u32, "SystemParametersInfoForDpi")) : nullptr;
    }();
    const bool got_dpi_metrics = s_spi_dpi && s_spi_dpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    if (got_dpi_metrics || SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        if (!got_dpi_metrics) {
            ncm.lfMessageFont.lfHeight = MulDiv(ncm.lfMessageFont.lfHeight, static_cast<int>(dpi), 96);
        }
        if (HFONT f = CreateFontIndirectW(&ncm.lfMessageFont)) return f;
    }
    return CreateFontW(-MulDiv(9, static_cast<int>(dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH, L"Segoe UI");
}

constexpr wchar_t kPreferencesClassName[] = L"ShixNativePreferencesPage";
bool g_preferences_class_registered = false;

class AmberPreferencesInstance : public preferences_page_instance {
public:
    explicit AmberPreferencesInstance(preferences_page_callback::ptr callback) : callback_(callback) {}
    ~AmberPreferencesInstance() {
        if (font_) DeleteObject(font_);
        if (dark_bg_brush_) DeleteObject(dark_bg_brush_);
    }

    void create(HWND parent) {
        HINSTANCE instance = core_api::get_my_instance();
        if (!g_preferences_class_registered) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = &AmberPreferencesInstance::window_proc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = nullptr;
            wc.lpszClassName = kPreferencesClassName;
            if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) g_preferences_class_registered = true;
            else throw std::runtime_error("Unable to register Shix preferences window");
        }
        parent_ = parent;
        baseline_ = amber::preferences::amber_options();
        hwnd_ = CreateWindowExW(WS_EX_CONTROLPARENT, kPreferencesClassName, L"",
                                WS_CHILD | WS_VISIBLE,
                                0, 0, 1, 1, parent, nullptr, instance, this);
        if (!hwnd_) throw std::runtime_error("Unable to create Shix preferences window");
    }

    HWND get_wnd() override { return hwnd_; }
    t_uint32 get_state() override {
        return preferences_state::resettable | preferences_state::dark_mode_supported |
               (changed() ? preferences_state::changed : 0);
    }

    void apply() override {
        const auto opts = read_controls();
        amber::preferences::set_lyric_font_size(read_lyric_size());
        amber::preferences::set_focus_lyric_font_size(read_focus_lyric_size());
        amber::preferences::set_amber_options(opts);
        apply_playback_order(read_playback_order());
        baseline_ = opts;
        baseline_lyric_size_ = read_lyric_size();
        baseline_focus_lyric_size_ = read_focus_lyric_size();
        lyric_size_dirty_ = false;
        focus_lyric_size_dirty_ = false;
        reference_dirty_ = false;
        baseline_order_ = read_playback_order();
        if (callback_.is_valid()) callback_->on_state_changed();
    }

    void reset() override {
        amber::AmberOptions defaults;
        defaults.view = amber::AmberStartView::panel;
        write_controls(defaults);
        refresh_labels(amber::is_english_ui(defaults.language));
        lyric_size_dirty_ = true;
        focus_lyric_size_dirty_ = true;
        reference_dirty_ = true;
        write_lyric_size(38);
        write_focus_lyric_size(38);
        write_playback_order(0);
        if (callback_.is_valid()) callback_->on_state_changed();
    }

private:
    static constexpr std::array<int, 13> kSidebarFontChoices = {22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 44, 48, 52};
    static constexpr std::array<int, 13> kFocusFontChoices = {24, 28, 30, 32, 34, 36, 38, 40, 44, 48, 52, 56, 60};

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<AmberPreferencesInstance*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            self = static_cast<AmberPreferencesInstance*>(create->lpCreateParams);
            self->hwnd_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->service_add_ref();
        }
        if (!self) return DefWindowProcW(window, message, wparam, lparam);
        try {
            switch (message) {
            case WM_CREATE:
                return self->on_create() ? 0 : -1;
            case WM_ERASEBKGND: {
                HDC hdc = reinterpret_cast<HDC>(wparam);
                RECT rc{};
                GetClientRect(window, &rc);
                HBRUSH br = reinterpret_cast<HBRUSH>(SendMessageW(window, WM_CTLCOLORDLG, wparam, reinterpret_cast<LPARAM>(window)));
                if (!br && self->parent_) {
                    br = reinterpret_cast<HBRUSH>(SendMessageW(self->parent_, WM_CTLCOLORDLG, wparam, reinterpret_cast<LPARAM>(self->parent_)));
                }
                if (!br) {
                    const bool dark = self->dark_hooks_ && static_cast<bool>(*self->dark_hooks_);
                    if (dark) {
                        if (!self->dark_bg_brush_) self->dark_bg_brush_ = CreateSolidBrush(RGB(32, 32, 32));
                        br = self->dark_bg_brush_;
                    } else {
                        br = GetSysColorBrush(COLOR_3DFACE);
                    }
                }
                FillRect(hdc, &rc, br);
                return 1;
            }
            case WM_SIZE:
            case WM_DPICHANGED_AFTERPARENT:
                self->layout();
                InvalidateRect(window, nullptr, TRUE);
                return 0;
            case WM_COMMAND:
                self->on_command(LOWORD(wparam), HIWORD(wparam));
                return 0;
            case WM_NCDESTROY: {
                self->dark_hooks_.reset();
                self->hwnd_ = nullptr;
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                const LRESULT result = DefWindowProcW(window, message, wparam, lparam);
                self->service_release();
                return result;
            }
            }
            return DefWindowProcW(window, message, wparam, lparam);
        } catch (...) {
            return message == WM_CREATE ? -1 : 0;
        }
    }

    HWND add_group(const wchar_t* title) {
        return CreateWindowExW(WS_EX_TRANSPARENT, L"BUTTON", title,
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            0, 0, 100, 100, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    HWND add_label(const wchar_t* text) {
        return CreateWindowExW(0, L"STATIC", text,
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 80, 22, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    HWND add_combo(int id) {
        HWND combo = CreateWindowExW(0, WC_COMBOBOXW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_AUTOHSCROLL,
            0, 0, 140, 220, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
        if (combo) SendMessageW(combo, CB_SETMINVISIBLE, 8, 0);
        return combo;
    }

    HWND add_check(int id, const wchar_t* label) {
        return CreateWindowExW(0, L"BUTTON", label,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            0, 0, 120, 20, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr), nullptr);
    }

    static void fill_combo(HWND combo, std::initializer_list<const wchar_t*> values) {
        for (const wchar_t* value : values) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
    }

    static void refill_combo(HWND combo, std::initializer_list<const wchar_t*> values, int sel) {
        if (!combo) return;
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        for (const wchar_t* value : values) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        const int count = static_cast<int>(values.size());
        SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(std::clamp(sel, 0, std::max(0, count - 1))), 0);
    }

    void refresh_labels(bool en) {
        using amber::ui_text;
        SetWindowTextW(grp_general_, ui_text(en, L"常规", L"General"));
        SetWindowTextW(lbl_theme_, ui_text(en, L"外观", L"Appearance"));
        SetWindowTextW(lbl_lang_, ui_text(en, L"语言", L"Language"));
        SetWindowTextW(lbl_view_, ui_text(en, L"启动视图", L"Start View"));
        SetWindowTextW(lbl_order_, ui_text(en, L"播放顺序", L"Playback Order"));

        SetWindowTextW(grp_lyrics_, ui_text(en, L"歌词", L"Lyrics"));
        SetWindowTextW(chk_lyrics_, ui_text(en, L"显示歌词", L"Show Lyrics"));
        SetWindowTextW(chk_trans_, ui_text(en, L"双语译文", L"Translations"));
        SetWindowTextW(chk_romaji_, ui_text(en, L"罗马音", L"Romaji"));
        SetWindowTextW(lbl_lyric_sz_, ui_text(en, L"侧栏字号", L"Sidebar Size"));
        SetWindowTextW(lbl_focus_sz_, ui_text(en, L"沉浸字号", L"Stage Size"));

        SetWindowTextW(grp_meter_, ui_text(en, L"仪表与动效", L"Meters & Motion"));
        SetWindowTextW(chk_spectrum_, ui_text(en, L"频谱", L"Spectrum"));
        SetWindowTextW(chk_waveform_, ui_text(en, L"波形进度", L"Waveform"));
        SetWindowTextW(chk_reduced_, ui_text(en, L"减少动态效果", L"Reduce Motion"));
        SetWindowTextW(lbl_ref_, ui_text(en, L"VU 参考电平", L"VU Reference"));

        const int theme_sel = std::max(0, static_cast<int>(SendMessageW(theme_, CB_GETCURSEL, 0, 0)));
        const int lang_sel = std::max(0, static_cast<int>(SendMessageW(lang_, CB_GETCURSEL, 0, 0)));
        const int view_sel = std::max(0, static_cast<int>(SendMessageW(view_, CB_GETCURSEL, 0, 0)));
        refill_combo(theme_, {
            ui_text(en, L"跟随面板", L"Panel"),
            ui_text(en, L"深色", L"Dark"),
            ui_text(en, L"浅色", L"Light"),
            ui_text(en, L"跟随系统", L"System"),
        }, theme_sel);
        refill_combo(lang_, {
            ui_text(en, L"跟随系统", L"Auto"),
            L"中文",
            L"English",
        }, lang_sel);
        refill_combo(view_, {
            ui_text(en, L"恢复上次浏览", L"Last View"),
            ui_text(en, L"画廊", L"Gallery"),
            ui_text(en, L"网格", L"Grid"),
            ui_text(en, L"曲目明细", L"Album"),
            ui_text(en, L"专注歌词", L"Stage Lyrics"),
            ui_text(en, L"列表", L"List"),
        }, view_sel);
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    bool on_create() {
        const auto init_opts = amber::preferences::amber_options();
        const bool en = amber::is_english_ui(init_opts.language);
        using amber::ui_text;

        grp_general_ = add_group(ui_text(en, L"常规", L"General"));
        lbl_theme_ = add_label(ui_text(en, L"外观", L"Appearance"));
        theme_ = add_combo(kTheme);
        lbl_lang_ = add_label(ui_text(en, L"语言", L"Language"));
        lang_ = add_combo(kLanguage);
        lbl_view_ = add_label(ui_text(en, L"启动视图", L"Start View"));
        view_ = add_combo(kView);
        lbl_order_ = add_label(ui_text(en, L"播放顺序", L"Playback Order"));
        order_ = add_combo(kPlaybackOrder);

        grp_lyrics_ = add_group(ui_text(en, L"歌词", L"Lyrics"));
        chk_lyrics_ = add_check(kLyrics, ui_text(en, L"显示歌词", L"Show Lyrics"));
        chk_trans_ = add_check(kTranslations, ui_text(en, L"双语译文", L"Translations"));
        chk_romaji_ = add_check(kRomaji, ui_text(en, L"罗马音", L"Romaji"));
        lbl_lyric_sz_ = add_label(ui_text(en, L"侧栏字号", L"Sidebar Size"));
        lyric_size_ = add_combo(kLyricSize);
        lbl_focus_sz_ = add_label(ui_text(en, L"沉浸字号", L"Stage Size"));
        focus_lyric_size_ = add_combo(kFocusLyricSize);

        grp_meter_ = add_group(ui_text(en, L"仪表与动效", L"Meters & Motion"));
        chk_spectrum_ = add_check(kSpectrum, ui_text(en, L"频谱", L"Spectrum"));
        chk_waveform_ = add_check(kWaveform, ui_text(en, L"波形进度", L"Waveform"));
        chk_reduced_ = add_check(kReducedMotion, ui_text(en, L"减少动态效果", L"Reduce Motion"));
        lbl_ref_ = add_label(ui_text(en, L"VU 参考电平", L"VU Reference"));
        reference_ = add_combo(kReference);

        fill_combo(theme_, {
            ui_text(en, L"跟随面板", L"Panel"),
            ui_text(en, L"深色", L"Dark"),
            ui_text(en, L"浅色", L"Light"),
            ui_text(en, L"跟随系统", L"System"),
        });
        fill_combo(lang_, {
            ui_text(en, L"跟随系统", L"Auto"),
            L"中文",
            L"English",
        });
        fill_combo(view_, {
            ui_text(en, L"恢复上次浏览", L"Last View"),
            ui_text(en, L"画廊", L"Gallery"),
            ui_text(en, L"网格", L"Grid"),
            ui_text(en, L"曲目明细", L"Album"),
            ui_text(en, L"专注歌词", L"Stage Lyrics"),
            ui_text(en, L"列表", L"List"),
        });
        if (auto pm = playlist_manager::tryGet(); pm.is_valid()) {
            const size_t n = pm->playback_order_get_count();
            for (size_t i = 0; i < n; ++i) {
                const char* raw = pm->playback_order_get_name(i);
                const int raw_len = raw ? static_cast<int>(std::strlen(raw)) : 0;
                const int wlen = raw_len > 0 ? MultiByteToWideChar(CP_UTF8, 0, raw, raw_len, nullptr, 0) : 0;
                std::wstring wname(wlen > 0 ? static_cast<size_t>(wlen) : 0u, L'\0');
                if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, raw, raw_len, wname.data(), wlen);
                SendMessageW(order_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wname.empty() ? ui_text(en, L"默认", L"Default") : wname.c_str()));
            }
            baseline_order_ = static_cast<int>(pm->playback_order_get_active());
        } else {
            fill_combo(order_, {
                ui_text(en, L"默认", L"Default"),
                ui_text(en, L"列表循环", L"Repeat Playlist"),
                ui_text(en, L"单曲循环", L"Repeat Track"),
                ui_text(en, L"随机播放", L"Random"),
            });
            baseline_order_ = 0;
        }
        for (int sz : kSidebarFontChoices) {
            const std::wstring s = std::to_wstring(sz);
            SendMessageW(lyric_size_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
        }
        for (int sz : kFocusFontChoices) {
            const std::wstring s = std::to_wstring(sz);
            SendMessageW(focus_lyric_size_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
        }
        fill_combo(reference_, {L"-24 dBFS", L"-18 dBFS", L"-12 dBFS", L"-6 dBFS"});

        write_controls(init_opts);
        write_lyric_size(amber::preferences::lyric_font_size());
        write_focus_lyric_size(amber::preferences::focus_lyric_font_size());
        write_playback_order(baseline_order_);
        layout();

        // Native foobar2000 dark/light dialog + control hooks
        dark_hooks_ = std::make_unique<fb2k::CCoreDarkModeHooks>();
        dark_hooks_->AddDialogWithControls(hwnd_);
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);

        return theme_ && lang_ && view_ && order_ && reference_ && lyric_size_ && focus_lyric_size_ &&
               chk_lyrics_ && chk_trans_ && chk_romaji_ && chk_spectrum_ && chk_waveform_ && chk_reduced_;
    }

    void on_command(WORD id, WORD notification) {
        if (notification == CBN_SELCHANGE) {
            if (id == kLyricSize) lyric_size_dirty_ = true;
            else if (id == kFocusLyricSize) focus_lyric_size_dirty_ = true;
            else if (id == kReference) reference_dirty_ = true;
            else if (id == kLanguage) {
                const auto lang = static_cast<amber::UiLanguage>(
                    std::clamp<int>(static_cast<int>(SendMessageW(lang_, CB_GETCURSEL, 0, 0)), 0, 2));
                refresh_labels(amber::is_english_ui(lang));
            }
            if (callback_.is_valid()) callback_->on_state_changed();
            return;
        }
        if (notification == BN_CLICKED &&
            (id == kLyrics || id == kTranslations || id == kRomaji || id == kSpectrum || id == kWaveform || id == kReducedMotion)) {
            if (callback_.is_valid()) callback_->on_state_changed();
        }
    }

    void layout() {
        if (!hwnd_ || !theme_) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        const UINT dpi = std::max(96u, GetDpiForWindow(hwnd_));
        const float scale = dpi / 96.f;
        const auto px = [scale](float value) { return static_cast<int>(std::lround(value * scale)); };

        if (font_dpi_ != dpi || !font_) {
            if (HFONT next = create_native_ui_font(dpi)) {
                for (HWND child = GetWindow(hwnd_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
                    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
                if (font_) DeleteObject(font_);
                font_ = next;
                font_dpi_ = dpi;
            }
        }

        const int mx = px(10.f);
        const int my = px(8.f);
        const int gw = std::max(px(280.f), static_cast<int>(client.right) - mx * 2);
        const int pad_x = px(14.f);
        const int top_pad = px(22.f);
        const int bot_pad = px(12.f);
        const int row_h = px(30.f);
        const int combo_h = px(23.f);
        const int chk_h = px(20.f);
        const int grp_gap = px(12.f);
        const int lbl_w = px(102.f);
        const int inner_w = gw - pad_x * 2;
        const int combo_x = mx + pad_x + lbl_w + px(8.f);
        const int combo_w = std::clamp(inner_w - lbl_w - px(8.f), px(140.f), px(240.f));

        auto place = [](HWND w, int x, int y, int width, int height) {
            if (w) SetWindowPos(w, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        };

        // Group 1: General
        int y = my;
        const int g1_h = top_pad + row_h * 4 + bot_pad - px(4.f);
        place(grp_general_, mx, y, gw, g1_h);
        const std::array<std::pair<HWND, HWND>, 4> g1_rows = {{{lbl_theme_, theme_}, {lbl_lang_, lang_}, {lbl_view_, view_}, {lbl_order_, order_}}};
        for (int i = 0; i < 4; ++i) {
            const int ry = y + top_pad + i * row_h;
            place(g1_rows[static_cast<size_t>(i)].first, mx + pad_x, ry, lbl_w, combo_h);
            place(g1_rows[static_cast<size_t>(i)].second, combo_x, ry, combo_w, px(200.f));
        }
        y += g1_h + grp_gap;

        // Group 2: Lyrics
        const int g2_h = top_pad + row_h * 2 + bot_pad - px(4.f);
        place(grp_lyrics_, mx, y, gw, g2_h);
        const int half_w = inner_w / 2;
        const int r2_0 = y + top_pad;
        const int l1_w = std::max(px(92.f), (inner_w * 34) / 100);
        const int l2_w = std::max(px(92.f), (inner_w * 34) / 100);
        const int l3_w = std::max(px(72.f), inner_w - l1_w - l2_w);
        place(chk_lyrics_, mx + pad_x, r2_0 + px(1.f), l1_w - px(4.f), chk_h);
        place(chk_trans_, mx + pad_x + l1_w, r2_0 + px(1.f), l2_w - px(4.f), chk_h);
        place(chk_romaji_, mx + pad_x + l1_w + l2_w, r2_0 + px(1.f), l3_w, chk_h);

        const int r2_1 = r2_0 + row_h;
        const int sz_gap = px(4.f);
        const int col_gap = px(8.f);
        const int col_avail = std::max(px(110.f), half_w - col_gap);
        const int sz_lbl_w = std::min(px(80.f), std::max(px(54.f), col_avail - px(58.f)));
        const int sz_cb_w = std::clamp(col_avail - sz_lbl_w - sz_gap, px(54.f), px(110.f));
        place(lbl_lyric_sz_, mx + pad_x, r2_1, sz_lbl_w, combo_h);
        place(lyric_size_, mx + pad_x + sz_lbl_w + sz_gap, r2_1, sz_cb_w, px(200.f));
        place(lbl_focus_sz_, mx + pad_x + half_w, r2_1, sz_lbl_w, combo_h);
        place(focus_lyric_size_, mx + pad_x + half_w + sz_lbl_w + sz_gap, r2_1, sz_cb_w, px(200.f));
        y += g2_h + grp_gap;

        // Group 3: 仪表与动效
        const int g3_h = top_pad + row_h * 2 + bot_pad - px(4.f);
        place(grp_meter_, mx, y, gw, g3_h);
        const int r3_0 = y + top_pad;
        const int c1_w = std::max(px(58.f), (inner_w * 24) / 100);
        const int c2_w = std::max(px(76.f), (inner_w * 34) / 100);
        const int c3_w = std::max(px(96.f), inner_w - c1_w - c2_w);
        place(chk_spectrum_, mx + pad_x, r3_0 + px(1.f), c1_w - px(4.f), chk_h);
        place(chk_waveform_, mx + pad_x + c1_w, r3_0 + px(1.f), c2_w - px(4.f), chk_h);
        place(chk_reduced_, mx + pad_x + c1_w + c2_w, r3_0 + px(1.f), c3_w, chk_h);

        const int r3_1 = r3_0 + row_h;
        place(lbl_ref_, mx + pad_x, r3_1, lbl_w, combo_h);
        place(reference_, combo_x, r3_1, std::min(combo_w, px(140.f)), px(160.f));
    }

    static bool is_checked(HWND box) {
        return box && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    }
    static void set_checked(HWND box, bool value) {
        if (box) SendMessageW(box, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    amber::AmberOptions read_controls() const {
        if (!hwnd_ || !theme_ || !lang_ || !view_ || !reference_) return baseline_;
        amber::AmberOptions options;
        options.theme = static_cast<amber::AmberTheme>(std::clamp<int>(static_cast<int>(SendMessageW(theme_, CB_GETCURSEL, 0, 0)), 0, 3));
        options.language = static_cast<amber::UiLanguage>(std::clamp<int>(static_cast<int>(SendMessageW(lang_, CB_GETCURSEL, 0, 0)), 0, 2));
        options.view = static_cast<amber::AmberStartView>(std::clamp<int>(static_cast<int>(SendMessageW(view_, CB_GETCURSEL, 0, 0)), 0, 5));
        options.lyrics = is_checked(chk_lyrics_);
        options.translated_lyrics = is_checked(chk_trans_);
        options.romaji_lyrics = is_checked(chk_romaji_);
        options.spectrum = is_checked(chk_spectrum_);
        options.waveform = is_checked(chk_waveform_);
        options.reduce_motion = is_checked(chk_reduced_);
        constexpr int references[] = {-24, -18, -12, -6};
        const int ref_sel = std::clamp<int>(static_cast<int>(SendMessageW(reference_, CB_GETCURSEL, 0, 0)), 0, 3);
        const int baseline_ref_sel = baseline_.vu_reference <= -21 ? 0 : baseline_.vu_reference <= -15 ? 1 : baseline_.vu_reference <= -9 ? 2 : 3;
        options.vu_reference = (!reference_dirty_ && ref_sel == baseline_ref_sel) ? baseline_.vu_reference : references[ref_sel];
        return options;
    }

    void write_controls(const amber::AmberOptions& options) {
        SendMessageW(theme_, CB_SETCURSEL, static_cast<WPARAM>(options.theme), 0);
        SendMessageW(lang_, CB_SETCURSEL, static_cast<WPARAM>(options.language), 0);
        SendMessageW(view_, CB_SETCURSEL, static_cast<WPARAM>(options.view), 0);
        set_checked(chk_lyrics_, options.lyrics);
        set_checked(chk_trans_, options.translated_lyrics);
        set_checked(chk_romaji_, options.romaji_lyrics);
        set_checked(chk_spectrum_, options.spectrum);
        set_checked(chk_waveform_, options.waveform);
        set_checked(chk_reduced_, options.reduce_motion);
        const int ref = options.vu_reference <= -21 ? 0 : options.vu_reference <= -15 ? 1 : options.vu_reference <= -9 ? 2 : 3;
        SendMessageW(reference_, CB_SETCURSEL, ref, 0);
    }

    static int nearest_choice_index(const std::array<int, 13>& choices, int val) {
        int best = 0;
        int best_diff = std::abs(choices[0] - val);
        for (size_t i = 1; i < choices.size(); ++i) {
            const int d = std::abs(choices[i] - val);
            if (d < best_diff) { best_diff = d; best = static_cast<int>(i); }
        }
        return best;
    }

    int read_lyric_size() const {
        if (!hwnd_ || !lyric_size_) return baseline_lyric_size_;
        const int sel = std::clamp<int>(static_cast<int>(SendMessageW(lyric_size_, CB_GETCURSEL, 0, 0)),
            0, static_cast<int>(kSidebarFontChoices.size()) - 1);
        const int picked = kSidebarFontChoices[static_cast<size_t>(sel)];
        if (!lyric_size_dirty_ && sel == nearest_choice_index(kSidebarFontChoices, baseline_lyric_size_)) return baseline_lyric_size_;
        return picked;
    }
    void write_lyric_size(int sz) {
        if (hwnd_ && lyric_size_) SendMessageW(lyric_size_, CB_SETCURSEL, nearest_choice_index(kSidebarFontChoices, sz), 0);
    }

    int read_focus_lyric_size() const {
        if (!hwnd_ || !focus_lyric_size_) return baseline_focus_lyric_size_;
        const int sel = std::clamp<int>(static_cast<int>(SendMessageW(focus_lyric_size_, CB_GETCURSEL, 0, 0)),
            0, static_cast<int>(kFocusFontChoices.size()) - 1);
        const int picked = kFocusFontChoices[static_cast<size_t>(sel)];
        if (!focus_lyric_size_dirty_ && sel == nearest_choice_index(kFocusFontChoices, baseline_focus_lyric_size_)) return baseline_focus_lyric_size_;
        return picked;
    }
    void write_focus_lyric_size(int sz) {
        if (hwnd_ && focus_lyric_size_) SendMessageW(focus_lyric_size_, CB_SETCURSEL, nearest_choice_index(kFocusFontChoices, sz), 0);
    }

    int read_playback_order() const {
        if (!hwnd_ || !order_) return baseline_order_;
        const int sel = static_cast<int>(SendMessageW(order_, CB_GETCURSEL, 0, 0));
        return sel >= 0 ? sel : baseline_order_;
    }
    void write_playback_order(int idx) {
        if (hwnd_ && order_) SendMessageW(order_, CB_SETCURSEL, static_cast<WPARAM>(std::max(0, idx)), 0);
    }
    static void apply_playback_order(int idx) {
        if (auto pm = playlist_manager::tryGet(); pm.is_valid()) {
            const size_t n = pm->playback_order_get_count();
            if (idx >= 0 && static_cast<size_t>(idx) < n) pm->playback_order_set_active(static_cast<size_t>(idx));
        }
    }

    bool changed() const {
        return read_controls() != baseline_ || read_lyric_size() != baseline_lyric_size_ ||
               read_focus_lyric_size() != baseline_focus_lyric_size_ || read_playback_order() != baseline_order_;
    }

    preferences_page_callback::ptr callback_;
    std::unique_ptr<fb2k::CCoreDarkModeHooks> dark_hooks_;
    amber::AmberOptions baseline_ = amber::preferences::amber_options();
    int baseline_lyric_size_ = amber::preferences::lyric_font_size();
    int baseline_focus_lyric_size_ = amber::preferences::focus_lyric_font_size();
    bool lyric_size_dirty_ = false;
    bool focus_lyric_size_dirty_ = false;
    bool reference_dirty_ = false;
    int baseline_order_ = 0;

    HWND parent_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    HBRUSH dark_bg_brush_ = nullptr;
    UINT font_dpi_ = 0;

    HWND grp_general_ = nullptr, grp_lyrics_ = nullptr, grp_meter_ = nullptr;
    HWND lbl_theme_ = nullptr, lbl_lang_ = nullptr, lbl_view_ = nullptr, lbl_order_ = nullptr;
    HWND lbl_lyric_sz_ = nullptr, lbl_focus_sz_ = nullptr, lbl_ref_ = nullptr;
    HWND theme_ = nullptr, lang_ = nullptr, view_ = nullptr, order_ = nullptr;
    HWND lyric_size_ = nullptr, focus_lyric_size_ = nullptr, reference_ = nullptr;
    HWND chk_lyrics_ = nullptr, chk_trans_ = nullptr, chk_romaji_ = nullptr;
    HWND chk_spectrum_ = nullptr, chk_waveform_ = nullptr, chk_reduced_ = nullptr;
};

class AmberPreferencesPage : public preferences_page_v3 {
public:
    const char* get_name() override { return "Shix"; }
    GUID get_guid() override { return kAmberPreferencesGuid; }
    GUID get_parent_guid() override { return preferences_page::guid_display; }
    preferences_page_instance::ptr instantiate(HWND parent, preferences_page_callback::ptr callback) override {
        auto instance = fb2k::service_new<AmberPreferencesInstance>(callback);
        instance->create(parent);
        return instance;
    }
};

preferences_page_factory_t<AmberPreferencesPage> g_amber_preferences_page;

class AmberPreferencesCleanup : public initquit {
    void on_quit() override {
        if (g_preferences_class_registered) {
            UnregisterClassW(kPreferencesClassName, core_api::get_my_instance());
            g_preferences_class_registered = false;
        }
    }
};

initquit_factory_t<AmberPreferencesCleanup> g_amber_preferences_cleanup;

} // namespace
