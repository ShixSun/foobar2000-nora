#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../core/model.h"

#include <filesystem>
#include <memory>
#include <vector>

namespace amber {

inline Rect panel_client_bounds(HWND window) {
    RECT bounds{};
    if (!window || !GetClientRect(window, &bounds)) return {0.f, 0.f, 1440.f, 900.f};
    const UINT dpi = GetDpiForWindow(window);
    const float scale = dpi >= 48 ? 96.f / dpi : 1.f;
    return {0.f, 0.f, bounds.right * scale, bounds.bottom * scale};
}

class Host {
public:
    virtual ~Host() = default;
    virtual void bind(HWND window) = 0;
    virtual void load_settings(State& state) = 0;
    virtual AmberOptions amber_options() const { return {}; }
    virtual void save_settings(const State& state) = 0;
    virtual void save_browse(const State&) {}
    virtual void cancel_pending_navigation() {}
    virtual void refresh(State& state) = 0;
    virtual void tick(State& state, double dt) = 0;
    virtual void update_ui_selection(const State*) {}
    virtual const Pixels* artwork(const std::wstring& album_key) const = 0;
    virtual const Pixels* artwork_at(const std::wstring& album_key, size_t index, size_t* out_count = nullptr) const {
        const Pixels* primary = artwork(album_key);
        if (out_count) *out_count = primary ? 1u : 0u;
        return index == 0 ? primary : nullptr;
    }
    virtual void execute(Command command, size_t index, float value, State& state, HWND parent, POINT screen_anchor) = 0;
    virtual void import_paths(const std::vector<std::filesystem::path>& paths, State& state, HWND parent,
                              size_t target_playlist = SIZE_MAX) = 0;
    virtual bool is_real_host() const { return false; }
};

std::unique_ptr<Host> make_foobar_host();
std::unique_ptr<Host> make_preview_host();

} // namespace amber
