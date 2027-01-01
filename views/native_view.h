#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "../core/model.h"
#include "../host/host.h"
#include "../render/renderer.h"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace amber {

constexpr UINT kHostNotifyMessage = WM_APP + 101;

class NativeView {
public:
    explicit NativeView(std::unique_ptr<Host> host);
    ~NativeView();

    HWND create(HWND parent, Rect bounds, bool child = true);
    void destroy();
    HWND window() const { return hwnd_; }
    State& state() { return state_; }
    const State& state() const { return state_; }
    Host& host() { return *host_; }
    Renderer& renderer() { return renderer_; }

    PanelConfig config() const { return state_.to_config(); }
    void set_config(const PanelConfig& config);
    void invoke(Command command, size_t index = 0, float value = 0.f);
    void step(double dt);
    void render_now();
    void render_frame_only();
    struct TimingSamples {
        std::vector<double> frame_intervals;
        std::vector<double> draw_ms;
        std::vector<double> input_ms;
    };
    void begin_measurement();
    const TimingSamples& timings() const { return timings_; }
    void set_on_destroy(std::function<void()> callback) { on_destroy_ = std::move(callback); }
    void set_on_size_limits_changed(std::function<void()> callback) { on_size_limits_changed_ = std::move(callback); }
    void set_enforce_min_size(bool enforce);
    void sync_root_minmax_hook();
    void on_host_theme_changed();
    SIZE min_track_size_px() const;

    static void shutdown();

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    float dpi() const;
    void dip_point(LPARAM lp, float& x, float& y) const;
    const Hit* hit_test(float x, float y) const;
    POINT dip_to_screen(float x, float y) const;

    void on_mouse_move(float x, float y);
    void on_lbutton_down(float x, float y, WPARAM keys);
    void on_lbutton_up(float x, float y);
    void on_lbutton_dblclk(float x, float y, WPARAM keys);
    void on_rbutton_up(float x, float y, bool full_native_menu);
    void on_wheel(int delta, bool ctrl, float x, float y);
    void on_hwheel(int delta, float x, float y);
    void on_keydown(WPARAM vk, bool is_repeat = false);
    std::vector<Hit> keyboard_targets() const;
    void on_char(wchar_t ch);
    void on_drop_files(HDROP drop);
    void update_external_drag(POINTL pt_screen);
    void clear_external_drag();
    bool handle_external_drop(IDataObject* data, POINTL pt_screen);
    void revoke_drag_drop();
    class DropTarget;

    void open_album(size_t album_index, bool auto_play);
    void back_to_albums();
    void step_album(int delta);
    void focus_track_row();
    void focus_queue_row(size_t entry_id);
    void reveal_playlist_row(size_t index);
    void update_scrubber(float x, bool commit = true);
    void update_volume_drag(float y);
    void update_scrollbar_drag(float y);
    void update_album_drag_target(float x, float y);
    void cancel_album_drag();
    void animate_scroll(size_t slot, float delta, float maximum, bool high_res = false);
    void step_scroll(double dt);
    std::array<float*, 6> scroll_positions();
    struct ScrollMotion {
        float start = 0.f;
        float target = 0.f;
        float observed = 0.f;
        float velocity = 0.f;
        double elapsed = 0.0;
        bool active = false;
        bool high_res = false;
    };
    std::array<ScrollMotion, 6> scroll_motion_{};
    bool is_active_motion() const;
    bool is_animating() const;
    bool is_visible() const;
    bool is_focus_target_visible() const;
    void update_timer();
    void invalidate();
    void sync_dwm_caption(bool reset = false);
    void toggle_amber_fullscreen();
    void toggle_mini_mode();
    void init_taskbar();
    void sync_taskbar_progress();
    void update_playlist_editor();
    void update_search_editor();
    void ensure_search_selection_visible();
    static LRESULT CALLBACK playlist_edit_proc(HWND window, UINT message, WPARAM wp, LPARAM lp,
        UINT_PTR subclass, DWORD_PTR reference);
    static LRESULT CALLBACK search_edit_proc(HWND window, UINT message, WPARAM wp, LPARAM lp,
        UINT_PTR subclass, DWORD_PTR reference);
    static LRESULT CALLBACK root_minmax_proc(HWND window, UINT message, WPARAM wp, LPARAM lp,
        UINT_PTR subclass, DWORD_PTR reference);
    void detach_root_minmax_hook();
    void show_popover(Command opener);
    void dismiss_popovers(bool restore_focus = true);
    HWND playlist_editor_ = nullptr;
    HFONT playlist_editor_font_ = nullptr;
    HBRUSH playlist_editor_brush_ = nullptr;
    UINT playlist_editor_dpi_ = 0;
    COLORREF playlist_editor_bg_ = 0xFFFFFFFFu;
    COLORREF playlist_editor_fg_ = 0xFFFFFFFFu;
    RECT playlist_editor_rect_{};
    bool playlist_editor_visible_ = false;
    bool playlist_editor_creating_ = false;
    bool playlist_editor_composing_ = false;
    bool playlist_editor_syncing_ = false;
    std::string playlist_editor_rename_id_;
    HWND search_editor_ = nullptr;
    HFONT search_editor_font_ = nullptr;
    HBRUSH search_editor_brush_ = nullptr;
    UINT search_editor_dpi_ = 0;
    COLORREF search_editor_bg_ = 0xFFFFFFFFu;
    COLORREF search_editor_fg_ = 0xFFFFFFFFu;
    RECT search_editor_rect_{};
    bool search_editor_visible_ = false;
    bool search_editor_composing_ = false;
    bool search_editor_syncing_ = false;
    Command popover_opener_ = Command::none;
    bool amber_overview_scroll_drag_ = false;
    double lyric_scroll_hold_ = 0.0;

    std::unique_ptr<Host> host_;
    Renderer renderer_;
    State state_;
    std::vector<Hit> hits_;
    HWND hwnd_ = nullptr;
    bool destroying_ = false;
    bool created_as_child_ = false;
    UINT_PTR timer_id_ = 0;
    UINT timer_interval_ = 0;
    bool was_visible_ = false;
    DWORD last_dwm_caption_ = 0xFFFFFFFFu;
    DWORD last_dwm_text_ = 0xFFFFFFFFu;
    ULONGLONG last_dwm_tick_ = 0;
    HWND dwm_root_ = nullptr;
    bool last_dwm_dark_ = true;
    bool dwm_synced_ = false;
    std::chrono::steady_clock::time_point last_tick_{};
    bool dirty_ = true;
    bool panel_focused_ = false;
    BrowsePosition observed_browse_;
    double browse_settle_ = 0.0;
    bool has_custom_config_ = false;
    PanelConfig custom_config_{};
    HWND fullscreen_parent_ = nullptr;
    LONG_PTR fullscreen_style_ = 0;
    LONG_PTR fullscreen_ex_style_ = 0;
    RECT fullscreen_bounds_{};
    bool fullscreen_filled_parent_ = false;
    WINDOWPLACEMENT fullscreen_placement_{sizeof(WINDOWPLACEMENT)};
    bool fullscreen_has_placement_ = false;
    bool amber_fullscreen_active_ = false;
    RECT mini_restore_bounds_{};
    WINDOWPLACEMENT mini_restore_placement_{sizeof(WINDOWPLACEMENT)};
    bool mini_has_placement_ = false;
    bool amber_mini_active_ = false;
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar_;
    Microsoft::WRL::ComPtr<DropTarget> drop_target_;
    bool ole_initialized_ = false;
    bool drag_drop_registered_ = false;
    UINT taskbar_created_msg_ = 0;
    bool taskbar_buttons_added_ = false;
    bool taskbar_playing_icon_ = false;
    HICON taskbar_icons_[4]{};
    int last_taskbar_state_ = -1;
    int last_taskbar_permille_ = -1;
    size_t last_queue_press_ = 0;

    bool cf_drag_armed_ = false;
    std::string pressed_playlist_id_;
    std::wstring pressed_album_key_;
    bool ignore_browse_double_click_ = false;
    bool cf_drag_moved_ = false;
    float cf_drag_start_x_ = 0.f;
    double cf_drag_start_pos_ = 0.0;
    bool pl_drag_armed_ = false;
    bool pl_drag_moved_ = false;
    size_t pl_drag_index_ = 0;
    std::string pl_drag_id_;
    float pl_drag_start_y_ = 0.f;
    bool queue_drag_armed_ = false;
    bool queue_drag_moved_ = false;
    size_t queue_drag_entry_ = 0;
    float queue_drag_start_y_ = 0.f;
    bool track_drag_armed_ = false;
    bool track_drag_moved_ = false;
    size_t track_drag_row_ = 0;
    uint64_t track_drag_revision_ = 0;
    std::wstring track_drag_album_key_;
    float track_drag_start_x_ = 0.f;
    float track_drag_start_y_ = 0.f;
    bool album_drag_armed_ = false;
    bool album_drag_moved_ = false;
    size_t album_drag_index_ = 0;
    uint64_t album_drag_revision_ = 0;
    std::wstring album_drag_key_;
    float album_drag_start_x_ = 0.f;
    float album_drag_start_y_ = 0.f;
    std::wstring typeahead_query_;
    double typeahead_last_time_ = -10.0;
    float scrollbar_drag_offset_ = -1.f;
    int wheel_accum_ = 0;
    std::chrono::steady_clock::time_point last_wheel_{};
    size_t last_scroll_slot_ = SIZE_MAX;
    int last_scroll_dir_ = 0;
    int scroll_wheel_streak_ = 0;
    std::chrono::steady_clock::time_point last_scroll_wheel_{};
    int hwheel_accum_ = 0;
    std::chrono::steady_clock::time_point last_hwheel_{};
    bool tracking_mouse_ = false;
    bool enforce_min_size_ = false;
    HWND minmax_root_ = nullptr;
    bool measuring_ = false;
    TimingSamples timings_;
    std::chrono::steady_clock::time_point last_present_{};
    std::chrono::steady_clock::time_point pending_input_{};
    std::function<void()> on_destroy_;
    std::function<void()> on_size_limits_changed_;
};

} // namespace amber
