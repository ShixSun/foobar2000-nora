#include <foobar2000/SDK/foobar2000.h>
#include <columns_ui-sdk/ui_extension.h>
#include <columns_ui-sdk/colours.h>

#include "../views/native_view.h"
#include "../host/persistence.h"
#include "../version.h"

#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>

DECLARE_COMPONENT_VERSION(
    "Nora for foobar2000",
    NORA_NATIVE_VERSION,
    "Native x64 Nora music panel for foobar2000.\n"
    "D3D11, DXGI, Direct2D 1.1, DirectWrite, WIC and libwebp.\n"
    "Columns UI and Default UI.");
VALIDATE_COMPONENT_FILENAME("foo_uie_nora.dll");

namespace {

// Fresh unique GUIDs for Nora for foobar2000
const GUID kPanelGuid = {0x815ca598, 0x4616, 0x45e5, {0x9e, 0x04, 0x2d, 0x86, 0x34, 0xe0, 0x4c, 0xd1}};
const GUID kMenuGuid = {0x1c5257ac, 0xe88c, 0x4c1f, {0xb4, 0x99, 0x21, 0xe0, 0x81, 0xb3, 0xc0, 0x1e}};

class CuiAmberPanel : public uie::window, private cui::colours::common_callback {
public:
    const GUID& get_extension_guid() const override { return kPanelGuid; }
    void get_name(pfc::string_base& out) const override { out = "Nora"; }
    void get_category(pfc::string_base& out) const override { out = "Panels"; }
    unsigned get_type() const override { return uie::type_panel; }
    bool is_available(const uie::window_host_ptr&) const override { return true; }
    HWND get_wnd() const override { return view_ ? view_->window() : nullptr; }

    HWND create_or_transfer_window(
        HWND parent,
        const uie::window_host_ptr& host,
        const ui_helpers::window_position_t& position) override {
        if (view_ && view_->window()) {
            ShowWindow(view_->window(), SW_HIDE);
            SetParent(view_->window(), parent);
            if (host_.is_valid()) host_->relinquish_ownership(view_->window());
            host_ = host;
            SetWindowPos(view_->window(), nullptr, position.x, position.y,
                         static_cast<int>(position.cx), static_cast<int>(position.cy),
                         SWP_NOZORDER | SWP_NOACTIVATE);
            view_->sync_root_minmax_hook();
            if (host_.is_valid()) {
                host_->on_size_limit_change(view_->window(),
                    uie::size_limit_minimum_width | uie::size_limit_minimum_height);
            }
        } else {
            view_ = std::make_unique<amber::NativeView>(amber::make_foobar_host());
            if (has_config_) view_->set_config(config_);
            host_ = host;
            HWND created = view_->create(parent, {float(position.x), float(position.y), float(position.cx), float(position.cy)}, true);
            if (!created) {
                view_.reset();
                host_.release();
                return nullptr;
            }
            sync_cui_dark_mode();
            register_cui_colours();
            view_->set_on_size_limits_changed([this] {
                if (host_.is_valid() && view_ && view_->window()) {
                    host_->on_size_limit_change(view_->window(),
                        uie::size_limit_minimum_width | uie::size_limit_minimum_height);
                }
            });
            if (host_.is_valid()) {
                host_->on_size_limit_change(created,
                    uie::size_limit_minimum_width | uie::size_limit_minimum_height);
            }
        }
        return view_->window();
    }

    void get_size_limits(uie::size_limit_t& p_out) const override {
        const SIZE min_sz = view_ ? view_->min_track_size_px() : SIZE{960, 640};
        p_out.min_width = min_sz.cx;
        p_out.min_height = min_sz.cy;
        p_out.max_width = MAXLONG;
        p_out.max_height = MAXLONG;
    }

    void destroy_window() override {
        deregister_cui_colours();
        if (view_) {
            config_ = view_->config();
            has_config_ = true;
            view_->set_on_size_limits_changed({});
            view_.reset();
        }
        host_.release();
    }

    void set_config(stream_reader* reader, size_t size, abort_callback& abort) override {
        if (size == sizeof(config_)) {
            amber::PanelConfig parsed{};
            reader->read_object(&parsed, sizeof(parsed), abort);
            if (parsed.magic == 0x4E4F5241u) {
                config_ = parsed;
                has_config_ = true;
                if (view_) view_->set_config(config_);
            }
        } else if (size == 12) {
            amber::PanelConfig parsed{};
            reader->read_object(&parsed, 12, abort);
            if (parsed.magic == 0x4E4F5241u) {
                parsed.version = 1;
                config_ = parsed;
                has_config_ = true;
                if (view_) view_->set_config(config_);
            }
        }
    }

    void get_config(stream_writer* writer, abort_callback& abort) const override {
        auto cfg = view_ ? view_->config() : config_;
        writer->write_object(&cfg, sizeof(cfg), abort);
    }

    ~CuiAmberPanel() { destroy_window(); }

private:
    void sync_cui_dark_mode() const {
        if (!view_) return;
        try {
            cui::colours::manager::ptr mgr;
            standard_api_create_t(mgr);
            if (mgr.is_valid()) {
                const bool host_light = !cui::colours::is_dark_mode_active();
                auto& st = view_->state();
                st.host_light_theme = host_light;
                st.host_light_theme_known = true;
                if (st.amber_options.theme == amber::AmberTheme::panel) {
                    st.theme = host_light ? amber::ThemeId::silver_fog : amber::ThemeId::graphite_silver;
                }
                view_->on_host_theme_changed();
            }
        } catch (...) {
        }
    }

    void register_cui_colours() {
        if (cui_colours_registered_) return;
        try {
            cui::colours::manager::ptr mgr;
            standard_api_create_t(mgr);
            if (mgr.is_valid()) {
                mgr->register_common_callback(this);
                cui_colours_registered_ = true;
            }
        } catch (...) {
        }
    }

    void deregister_cui_colours() {
        if (!cui_colours_registered_) return;
        cui_colours_registered_ = false;
        try {
            if (core_api::are_services_available()) {
                cui::colours::manager::ptr mgr;
                standard_api_create_t(mgr);
                if (mgr.is_valid()) {
                    mgr->deregister_common_callback(this);
                }
            }
        } catch (...) {
        }
    }

    void on_colour_changed(uint32_t) const override {}
    void on_bool_changed(uint32_t changed_items_mask) const override {
        if (changed_items_mask & cui::colours::bool_flag_dark_mode_enabled) {
            sync_cui_dark_mode();
        }
    }

    std::unique_ptr<amber::NativeView> view_;
    amber::PanelConfig config_;
    bool has_config_ = false;
    bool cui_colours_registered_ = false;
    uie::window_host_ptr host_;
};

uie::window_factory<CuiAmberPanel> g_cui_factory;

class DuiAmberInstance : public ui_element_instance {
public:
    DuiAmberInstance(HWND parent, ui_element_config::ptr config, ui_element_instance_callback_ptr callback)
        : callback_(callback) {
        view_ = std::make_unique<amber::NativeView>(amber::make_foobar_host());
        set_configuration(config);
        RECT r{};
        GetClientRect(parent, &r);
        if (!view_->create(parent, {0.f, 0.f, float(r.right), float(r.bottom)}, true)) {
            const DWORD err = GetLastError();
            view_.reset();
            throw exception_win32(err ? err : ERROR_CREATE_FAILED);
        }
        if (callback_.is_valid() && view_) {
            const bool host_light = !callback_->is_dark_mode();
            auto& st = view_->state();
            st.host_light_theme = host_light;
            st.host_light_theme_known = true;
            if (st.amber_options.theme == amber::AmberTheme::panel) {
                st.theme = host_light ? amber::ThemeId::silver_fog : amber::ThemeId::graphite_silver;
            }
            view_->on_host_theme_changed();
            view_->set_on_size_limits_changed([this] {
                if (callback_.is_valid()) callback_->on_min_max_info_change();
            });
            auto cb = callback_;
            std::weak_ptr<int> alive = alive_;
            fb2k::inMainThread([cb, alive] {
                if (alive.expired() || !core_api::are_services_available()) return;
                if (cb.is_valid()) cb->on_min_max_info_change();
            });
        }
    }

    ~DuiAmberInstance() {
        alive_.reset();
        if (view_) view_->set_on_size_limits_changed({});
        view_.reset();
    }

    HWND get_wnd() override { return view_ ? view_->window() : nullptr; }
    GUID get_guid() override { return kPanelGuid; }
    GUID get_subclass() override { return ui_element_subclass_utility; }

    ui_element_min_max_info get_min_max_info() override {
        ui_element_min_max_info info;
        if (view_) {
            const SIZE min_sz = view_->min_track_size_px();
            info.m_min_width = static_cast<t_uint32>(std::max<LONG>(0, min_sz.cx));
            info.m_min_height = static_cast<t_uint32>(std::max<LONG>(0, min_sz.cy));
        }
        return info;
    }

    void set_configuration(ui_element_config::ptr data) override {
        if (view_ && data.is_valid() && data->get_guid() == kPanelGuid &&
            (data->get_data_size() == sizeof(amber::PanelConfig) || data->get_data_size() == 12)) {
            amber::PanelConfig cfg{};
            std::memcpy(&cfg, data->get_data(), std::min(data->get_data_size(), sizeof(cfg)));
            if (cfg.magic == 0x4E4F5241u) {
                if (data->get_data_size() == 12) cfg.version = 1;
                view_->set_config(cfg);
            }
        }
    }

    ui_element_config::ptr get_configuration() override {
        amber::PanelConfig cfg{};
        if (view_) cfg = view_->config();
        return ui_element_config::g_create(kPanelGuid, &cfg, sizeof(cfg));
    }

    void notify(const GUID& what, size_t, const void*, size_t) override {
        if (!view_) return;
        if (what == ui_element_notify_colors_changed && callback_.is_valid()) {
            const bool host_light = !callback_->is_dark_mode();
            auto& st = view_->state();
            st.host_light_theme = host_light;
            st.host_light_theme_known = true;
            if (st.amber_options.theme == amber::AmberTheme::panel) {
                st.theme = host_light ? amber::ThemeId::silver_fog : amber::ThemeId::graphite_silver;
            }
            view_->on_host_theme_changed();
            return;
        }
        if (view_->window()) InvalidateRect(view_->window(), nullptr, FALSE);
    }

    void set_default_focus() override {
        if (view_ && view_->window()) SetFocus(view_->window());
    }

private:
    ui_element_instance_callback_ptr callback_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(1);
    std::unique_ptr<amber::NativeView> view_;
};

class DuiAmberElement : public ui_element {
public:
    GUID get_guid() override { return kPanelGuid; }
    GUID get_subclass() override { return ui_element_subclass_utility; }
    void get_name(pfc::string_base& out) override { out = "Nora"; }

    ui_element_instance_ptr instantiate(
        HWND parent,
        ui_element_config::ptr config,
        ui_element_instance_callback_ptr callback) override {
        return new service_impl_t<DuiAmberInstance>(parent, config, callback);
    }

    ui_element_config::ptr get_default_configuration() override {
        return ui_element_config::g_create_empty(kPanelGuid);
    }

    ui_element_children_enumerator_ptr enumerate_children(ui_element_config::ptr) override { return nullptr; }
    bool get_description(pfc::string_base& out) override {
        out = "Nora for foobar2000 native optical glass music panel";
        return true;
    }
};

service_factory_single_t<DuiAmberElement> g_dui_factory;

void save_floating_window_bounds(HWND w) {
    if (!w || !IsWindow(w)) return;
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (!GetWindowPlacement(w, &wp)) return;
    RECT norm = wp.rcNormalPosition;
    // Convert workspace coordinates from GetWindowPlacement to screen coordinates for CreateWindowExW.
    // Query monitor from rcNormalPosition rather than HWND so minimized/multi-monitor windows map to the right work area.
    HMONITOR mon = MonitorFromRect(&norm, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const int dx = mi.rcWork.left - mi.rcMonitor.left;
        const int dy = mi.rcWork.top - mi.rcMonitor.top;
        OffsetRect(&norm, dx, dy);
    }
    amber::preferences::FloatingWindowBounds fb;
    fb.x = norm.left;
    fb.y = norm.top;
    fb.w = norm.right - norm.left;
    fb.h = norm.bottom - norm.top;
    fb.maximized = (wp.showCmd == SW_SHOWMAXIMIZED) ||
                   (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED) != 0);
    fb.valid = (fb.w >= 320 && fb.h >= 280);
    amber::preferences::save_floating_bounds(fb);
}

std::unique_ptr<amber::NativeView> g_floating_view;

class ViewAmberMenu : public mainmenu_commands {
public:
    uint32_t get_command_count() override { return 1; }
    GUID get_command(uint32_t) override { return kMenuGuid; }
    void get_name(uint32_t, pfc::string_base& out) override { out = "Nora"; }
    bool get_description(uint32_t, pfc::string_base& out) override {
        out = "Open Nora for foobar2000";
        return true;
    }
    GUID get_parent() override { return mainmenu_groups::view; }
    void execute(uint32_t, service_ptr_t<service_base>) override {
        if (!g_floating_view || !g_floating_view->window()) {
            g_floating_view = std::make_unique<amber::NativeView>(amber::make_foobar_host());
            amber::Rect bounds{80.f, 48.f, 1520.f, 940.f};
            if (HWND main_wnd = core_api::get_main_window()) {
                const UINT dpi = std::max(96u, GetDpiForWindow(main_wnd));
                HMONITOR mon = MonitorFromWindow(main_wnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(mon, &mi)) {
                    const int work_w = std::max(320, static_cast<int>(mi.rcWork.right - mi.rcWork.left));
                    const int work_h = std::max(280, static_cast<int>(mi.rcWork.bottom - mi.rcWork.top));
                    const int w = std::min(static_cast<int>(work_w * 0.88), MulDiv(1400, static_cast<int>(dpi), 96));
                    const int h = std::min(static_cast<int>(work_h * 0.88), MulDiv(880, static_cast<int>(dpi), 96));
                    const int x = static_cast<int>(mi.rcWork.left) + std::max(0, (work_w - w) / 2);
                    const int y = static_cast<int>(mi.rcWork.top) + std::max(0, (work_h - h) / 2);
                    bounds = {float(x), float(y), float(w), float(h)};
                }
            }
            bool maximized = false;
            if (const auto saved = amber::preferences::load_floating_bounds(); saved.valid) {
                const int64_t sx = std::clamp<int64_t>(saved.x, -32768, 32768);
                const int64_t sy = std::clamp<int64_t>(saved.y, -32768, 32768);
                const int64_t sw = std::clamp<int64_t>(saved.w, 320, 16384);
                const int64_t sh = std::clamp<int64_t>(saved.h, 280, 16384);
                RECT rc{static_cast<LONG>(sx), static_cast<LONG>(sy),
                        static_cast<LONG>(sx + sw), static_cast<LONG>(sy + sh)};
                HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(mon, &mi)) {
                    const int max_w = std::max(320, static_cast<int>(mi.rcWork.right - mi.rcWork.left));
                    const int max_h = std::max(280, static_cast<int>(mi.rcWork.bottom - mi.rcWork.top));
                    const int w = std::clamp(static_cast<int>(sw), 320, max_w);
                    const int h = std::clamp(static_cast<int>(sh), 280, max_h);
                    const int min_x = static_cast<int>(mi.rcWork.left);
                    const int min_y = static_cast<int>(mi.rcWork.top);
                    const int max_x = std::max(min_x, static_cast<int>(mi.rcWork.right) - w);
                    const int max_y = std::max(min_y, static_cast<int>(mi.rcWork.bottom) - h);
                    const int x = std::clamp(static_cast<int>(sx), min_x, max_x);
                    const int y = std::clamp(static_cast<int>(sy), min_y, max_y);
                    bounds = {float(x), float(y), float(w), float(h)};
                }
                maximized = saved.maximized;
            }
            amber::NativeView* floating_ptr = g_floating_view.get();
            HWND wnd = g_floating_view->create(core_api::get_main_window(), bounds, false);
            if (!wnd) {
                g_floating_view.reset();
                return;
            }
            g_floating_view->set_on_destroy([floating_ptr, wnd] {
                save_floating_window_bounds(wnd);
                if (core_api::are_services_available() && g_floating_view.get() == floating_ptr) {
                    fb2k::inMainThread([floating_ptr] {
                        if (g_floating_view.get() == floating_ptr && !g_floating_view->window()) {
                            g_floating_view.reset();
                        }
                    });
                }
            });
            if (maximized) ShowWindow(wnd, SW_SHOWMAXIMIZED);
            else ShowWindow(wnd, SW_SHOWNORMAL);
            SetForegroundWindow(wnd);
            return;
        }
        HWND existing = g_floating_view->window();
        ShowWindow(existing, IsIconic(existing) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(existing);
    }
};

mainmenu_commands_factory_t<ViewAmberMenu> g_view_menu_factory;

class AmberLifecycle : public initquit {
public:
    void on_init() override {
        console::print("Nora for foobar2000 " NORA_NATIVE_VERSION " native x64 panel registered");
        try {
            pfc::string8 local;
            if (!filesystem::g_get_native_path(core_api::get_profile_path(), local)) return;
            auto dir = std::filesystem::path(reinterpret_cast<const char8_t*>(local.c_str())) / "nora-native";
            std::filesystem::create_directories(dir);
            std::ofstream out(dir / "component-status.json", std::ios::binary | std::ios::trunc);
            out << "{\"version\":\"" NORA_NATIVE_VERSION "\",\"architecture\":\"x64\",\"cui\":true,\"dui\":true}\n";
        } catch (const std::exception& err) {
            console::print((std::string("Nora init error ") + err.what()).c_str());
        }
    }

    void on_quit() override {
        // g_floating_view.reset() restores mini/fullscreen placement before WM_DESTROY fires on_destroy_
        // which calls save_floating_window_bounds() once with the true normal bounds.
        g_floating_view.reset();
        amber::NativeView::shutdown();
    }
};

initquit_factory_t<AmberLifecycle> g_lifecycle_factory;

} // namespace
