#include "native_view.h"

#include <ole2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <unordered_map>

namespace amber {
namespace {

constexpr wchar_t kWindowClass[] = L"ShixNativeView";
constexpr UINT_PTR kTimerId = 1;
constexpr UINT_PTR kDwmSyncTimerId = 2;
constexpr UINT_PTR kRootMinMaxSubclassId = 0x414D4253u;
constexpr int kPlaylistEditorId = 4201;
constexpr int kSearchEditorId = 4202;
constexpr UINT kTaskbarPrevId = 9101;
constexpr UINT kTaskbarPlayId = 9102;
constexpr UINT kTaskbarNextId = 9103;
bool g_class_registered = false;
std::unordered_map<HWND, std::vector<NativeView*>> g_root_minmax_views;

bool query_system_light_theme() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return false;
}

HICON create_taskbar_glyph_icon(int kind) {
    // 20x20 32-bit premultiplied BGRA glyph icon: 0=prev, 1=play, 2=pause, 3=next
    constexpr int S = 20;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = S;
    bi.bV5Height = -S;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color_bmp || !bits) {
        if (color_bmp) DeleteObject(color_bmp);
        return nullptr;
    }
    auto* px = static_cast<uint8_t*>(bits);
    std::fill(px, px + S * S * 4, uint8_t{0});
    auto set_px = [&](int x, int y, float a) {
        if (x < 0 || x >= S || y < 0 || y >= S || a <= 0.01f) return;
        const uint8_t v = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(a * 255.f)), 0, 255));
        const size_t i = static_cast<size_t>(y * S + x) * 4;
        px[i + 0] = std::max(px[i + 0], v);
        px[i + 1] = std::max(px[i + 1], v);
        px[i + 2] = std::max(px[i + 2], v);
        px[i + 3] = std::max(px[i + 3], v);
    };
    auto fill_bar = [&](float x0, float y0, float x1, float y1) {
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                const float fx = x + 0.5f, fy = y + 0.5f;
                const float dx = std::max(x0 - fx, fx - x1);
                const float dy = std::max(y0 - fy, fy - y1);
                const float d = std::max(dx, dy);
                if (d < 0.7f) set_px(x, y, std::clamp(0.7f - d, 0.f, 1.f));
            }
        }
    };
    auto fill_tri = [&](float x0, float y0, float x1, float y1, float x2, float y2) {
        auto edge = [](float ax, float ay, float bx, float by, float cx, float cy) {
            return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
        };
        const float area = edge(x0, y0, x1, y1, x2, y2);
        const float sgn = area >= 0.f ? 1.f : -1.f;
        for (int y = 0; y < S; ++y) {
            for (int x = 0; x < S; ++x) {
                int hits = 0;
                for (int sy = 0; sy < 2; ++sy) {
                    for (int sx = 0; sx < 2; ++sx) {
                        const float fx = x + 0.25f + sx * 0.5f;
                        const float fy = y + 0.25f + sy * 0.5f;
                        if (edge(x0, y0, x1, y1, fx, fy) * sgn >= 0.f &&
                            edge(x1, y1, x2, y2, fx, fy) * sgn >= 0.f &&
                            edge(x2, y2, x0, y0, fx, fy) * sgn >= 0.f) {
                            ++hits;
                        }
                    }
                }
                if (hits > 0) set_px(x, y, hits * 0.25f);
            }
        }
    };
    if (kind == 0) { // prev: bar + left-pointing triangle
        fill_bar(3.5f, 4.5f, 5.5f, 15.5f);
        fill_tri(15.5f, 4.5f, 15.5f, 15.5f, 6.8f, 10.0f);
    } else if (kind == 1) { // play: right-pointing triangle
        fill_tri(5.5f, 3.8f, 16.0f, 10.0f, 5.5f, 16.2f);
    } else if (kind == 2) { // pause: two vertical bars
        fill_bar(5.0f, 4.0f, 8.2f, 16.0f);
        fill_bar(11.8f, 4.0f, 15.0f, 16.0f);
    } else { // next: right-pointing triangle + bar
        fill_tri(4.5f, 4.5f, 13.2f, 10.0f, 4.5f, 15.5f);
        fill_bar(14.5f, 4.5f, 16.5f, 15.5f);
    }
    const size_t mask_stride = ((S + 15) / 16) * 2;
    std::vector<uint8_t> mask_bits(mask_stride * S, 0);
    HBITMAP mask_bmp = CreateBitmap(S, S, 1, 1, mask_bits.data());
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask_bmp;
    ii.hbmColor = color_bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color_bmp);
    if (mask_bmp) DeleteObject(mask_bmp);
    return icon;
}

float smooth_approach(float cur, float target, float speed, double dt) {
    float k = 1.f - std::exp(static_cast<float>(-dt * speed));
    float next = cur + (target - cur) * k;
    return std::abs(next - target) < 0.002f ? target : next;
}

void select_dashboard_album(State& state) {
    if (!state.amber_dashboard || state.depth != Depth::albums || state.album_mode == AlbumMode::list) return;
    const int index = state.cf_visual_index();
    if (index >= 0 && static_cast<size_t>(index) < state.albums.size()) {
        if (state.detail_album_key != state.albums[index].key) {
            state.detail_scroll = 0.f;
            state.focus_track(-1);
        }
        state.detail_album_index = static_cast<size_t>(index);
        state.detail_album_key = state.albums[index].key;
    }
}

bool is_track_row(Command command) {
    return command == Command::track_select || command == Command::track_play_pause || command == Command::track_fav;
}

bool is_queue_row(Command command) {
    return command == Command::queue_select || command == Command::queue_play || command == Command::queue_remove;
}

} // namespace

class NativeView::DropTarget final : public IDropTarget {
public:
    explicit DropTarget(NativeView* owner) : owner_(owner) {}

    void detach() {
        owner_ = nullptr;
        accepts_ = false;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refs_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = --refs_;
        if (next == 0) delete this;
        return next;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL pt, DWORD* effect) override {
        if (!effect) return E_INVALIDARG;
        accepts_ = owner_ && has_hdrop(data);
        if (accepts_) {
            owner_->update_external_drag(pt);
            *effect = choose_effect(*effect);
        } else {
            *effect = DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* effect) override {
        if (!effect) return E_INVALIDARG;
        if (owner_ && accepts_) {
            owner_->update_external_drag(pt);
            *effect = choose_effect(*effect);
        } else {
            *effect = DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        accepts_ = false;
        if (owner_) owner_->clear_external_drag();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL pt, DWORD* effect) override {
        if (!effect) return E_INVALIDARG;
        const bool ok = owner_ && accepts_ && data && owner_->handle_external_drop(data, pt);
        accepts_ = false;
        if (owner_) owner_->clear_external_drag();
        *effect = ok ? choose_effect(*effect) : DROPEFFECT_NONE;
        return S_OK;
    }

private:
    static bool has_hdrop(IDataObject* data) {
        if (!data) return false;
        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return data->QueryGetData(&fmt) == S_OK;
    }

    static DWORD choose_effect(DWORD allowed) {
        if (allowed & DROPEFFECT_COPY) return DROPEFFECT_COPY;
        if (allowed & DROPEFFECT_LINK) return DROPEFFECT_LINK;
        return DROPEFFECT_NONE;
    }

    std::atomic<ULONG> refs_{1};
    NativeView* owner_ = nullptr;
    bool accepts_ = false;
};

NativeView::NativeView(std::unique_ptr<Host> host)
    : host_(std::move(host)), last_tick_(std::chrono::steady_clock::now()),
      enforce_min_size_(host_ && host_->is_real_host()) {}

void NativeView::set_enforce_min_size(bool enforce) {
    enforce_min_size_ = enforce;
    sync_root_minmax_hook();
}

void NativeView::detach_root_minmax_hook() {
    if (!minmax_root_) return;
    HWND root = minmax_root_;
    minmax_root_ = nullptr;
    auto it = g_root_minmax_views.find(root);
    if (it != g_root_minmax_views.end()) {
        auto& list = it->second;
        list.erase(std::remove(list.begin(), list.end(), this), list.end());
        if (list.empty()) {
            g_root_minmax_views.erase(it);
            if (IsWindow(root)) {
                RemoveWindowSubclass(root, &NativeView::root_minmax_proc, kRootMinMaxSubclassId);
            }
        }
    }
}

void NativeView::sync_root_minmax_hook() {
    HWND target = nullptr;
    if (enforce_min_size_ && hwnd_ && IsWindow(hwnd_) &&
        (GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD)) {
        HWND root = GetAncestor(hwnd_, GA_ROOT);
        if (root && root != hwnd_ && IsWindow(root)) target = root;
    }
    if (target == minmax_root_) return;
    detach_root_minmax_hook();
    if (!target) return;
    auto& list = g_root_minmax_views[target];
    const bool first = list.empty();
    if (std::find(list.begin(), list.end(), this) == list.end()) {
        list.push_back(this);
    }
    if (first) {
        if (!SetWindowSubclass(target, &NativeView::root_minmax_proc, kRootMinMaxSubclassId, 0)) {
            g_root_minmax_views.erase(target);
            return;
        }
    }
    minmax_root_ = target;
}

LRESULT CALLBACK NativeView::root_minmax_proc(HWND root, UINT msg, WPARAM wp, LPARAM lp,
                                              UINT_PTR subclass, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        auto it = g_root_minmax_views.find(root);
        if (it != g_root_minmax_views.end()) {
            for (NativeView* v : it->second) {
                if (v && v->minmax_root_ == root) v->minmax_root_ = nullptr;
            }
            g_root_minmax_views.erase(it);
        }
        RemoveWindowSubclass(root, &NativeView::root_minmax_proc, subclass);
        return DefSubclassProc(root, msg, wp, lp);
    }
    auto compute_required_min = [&]() -> SIZE {
        SIZE req{0, 0};
        auto it = g_root_minmax_views.find(root);
        if (it == g_root_minmax_views.end() || it->second.empty()) return req;
        LONG max_min_w = 16384;
        LONG max_min_h = 16384;
        HMONITOR mon = MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            max_min_w = std::max<LONG>(320, static_cast<LONG>((mi.rcWork.right - mi.rcWork.left) * 0.90));
            max_min_h = std::max<LONG>(240, static_cast<LONG>((mi.rcWork.bottom - mi.rcWork.top) * 0.90));
        }
        LONG frame_w = 0;
        LONG frame_h = 0;
        RECT adj{0, 0, 0, 0};
        const DWORD rstyle = static_cast<DWORD>(GetWindowLongPtrW(root, GWL_STYLE));
        const DWORD rex = static_cast<DWORD>(GetWindowLongPtrW(root, GWL_EXSTYLE));
        const UINT rdpi = GetDpiForWindow(root);
        const BOOL has_menu = GetMenu(root) != nullptr ? TRUE : FALSE;
        if (AdjustWindowRectExForDpi(&adj, rstyle, has_menu, rex, rdpi ? rdpi : 96u)) {
            frame_w = std::max<LONG>(0, adj.right - adj.left);
            frame_h = std::max<LONG>(0, adj.bottom - adj.top);
        }
        RECT root_wr{};
        const bool root_rect_ok = !IsIconic(root) && GetWindowRect(root, &root_wr);
        for (NativeView* view : it->second) {
            if (!view || !view->enforce_min_size_ || !view->hwnd_ || !IsWindow(view->hwnd_) ||
                !IsWindowVisible(view->hwnd_) || view->amber_fullscreen_active_) {
                continue;
            }
            SIZE min_client = view->min_track_size_px();
            LONG extra_w = frame_w;
            LONG extra_h = frame_h;
            RECT view_cr{};
            if (root_rect_ok && GetClientRect(view->hwnd_, &view_cr) &&
                (view_cr.right - view_cr.left) >= 120 && (view_cr.bottom - view_cr.top) >= 120) {
                const LONG root_w = root_wr.right - root_wr.left;
                const LONG root_h = root_wr.bottom - root_wr.top;
                const LONG view_w = view_cr.right - view_cr.left;
                const LONG view_h = view_cr.bottom - view_cr.top;
                const LONG chrome_cap = static_cast<LONG>(std::lround(120.f * (rdpi ? rdpi : 96u) / 96.f));
                // In multi-pane split layouts, cap non-view overhead so sibling resizable panes don't inflate ptMinTrackSize to 90% of screen.
                const LONG raw_extra_w = std::max<LONG>(0, root_w - view_w - frame_w);
                const LONG raw_extra_h = std::max<LONG>(0, root_h - view_h - frame_h);
                extra_w = frame_w + std::min(raw_extra_w, chrome_cap);
                extra_h = frame_h + std::min(raw_extra_h, chrome_cap);
            }
            req.cx = std::max(req.cx, std::min(max_min_w, min_client.cx + extra_w));
            req.cy = std::max(req.cy, std::min(max_min_h, min_client.cy + extra_h));
        }
        return req;
    };
    if (msg == WM_GETMINMAXINFO) {
        DefSubclassProc(root, msg, wp, lp);
        if (auto* mmi = reinterpret_cast<MINMAXINFO*>(lp)) {
            const SIZE req = compute_required_min();
            if (req.cx > 0) mmi->ptMinTrackSize.x = std::max(mmi->ptMinTrackSize.x, req.cx);
            if (req.cy > 0) mmi->ptMinTrackSize.y = std::max(mmi->ptMinTrackSize.y, req.cy);
        }
        return 0;
    }
    if (msg == WM_SIZING) {
        LRESULT res = DefSubclassProc(root, msg, wp, lp);
        if (auto* r = reinterpret_cast<RECT*>(lp)) {
            const SIZE req = compute_required_min();
            if (req.cx > 0 && (r->right - r->left) < req.cx) {
                if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - req.cx;
                else r->right = r->left + req.cx;
            }
            if (req.cy > 0 && (r->bottom - r->top) < req.cy) {
                if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - req.cy;
                else r->bottom = r->top + req.cy;
            }
        }
        return res;
    }
    return DefSubclassProc(root, msg, wp, lp);
}

SIZE NativeView::min_track_size_px() const {
    const float scale = dpi() / 96.f;
    const float min_dip_w = amber_mini_active_ ? 400.f : 960.f;
    const float min_dip_h = amber_mini_active_ ? 260.f : 640.f;
    LONG w = std::max<LONG>(240, static_cast<LONG>(std::lround(min_dip_w * scale)));
    LONG h = std::max<LONG>(180, static_cast<LONG>(std::lround(min_dip_h * scale)));
    if (hwnd_) {
        HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            const LONG work_w = std::max<LONG>(320, mi.rcWork.right - mi.rcWork.left);
            const LONG work_h = std::max<LONG>(240, mi.rcWork.bottom - mi.rcWork.top);
            w = std::min(w, static_cast<LONG>(work_w * 0.85));
            h = std::min(h, static_cast<LONG>(work_h * 0.85));
        }
    }
    return SIZE{w, h};
}

namespace {
HINSTANCE self_module_instance() {
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&self_module_instance), &mod) && mod) {
        return mod;
    }
    return GetModuleHandleW(nullptr);
}
} // namespace

NativeView::~NativeView() {
    destroying_ = true;
    lifetime_.reset();
    destroy();
    if (ole_initialized_) {
        OleUninitialize();
        ole_initialized_ = false;
    }
}

void NativeView::shutdown() {
    if (g_class_registered) {
        if (UnregisterClassW(kWindowClass, self_module_instance()) ||
            GetLastError() == ERROR_CLASS_DOES_NOT_EXIST) {
            g_class_registered = false;
        }
    }
}

HWND NativeView::create(HWND parent, Rect bounds, bool child) {
    destroying_ = false;
    created_as_child_ = child;
    HINSTANCE inst = self_module_instance();
    if (!g_class_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = &NativeView::wnd_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWindowClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_class_registered = true;
        }
    }

    DWORD style = child ? (WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS)
                        : (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
    DWORD ex_style = child ? 0 : WS_EX_APPWINDOW;

    hwnd_ = CreateWindowExW(
        ex_style, kWindowClass, L"foobar2000-shix", style,
        static_cast<int>(std::lround(bounds.x)),
        static_cast<int>(std::lround(bounds.y)),
        std::max(1, static_cast<int>(std::lround(bounds.w))),
        std::max(1, static_cast<int>(std::lround(bounds.h))),
        parent, nullptr, inst, this);

    if (hwnd_) {
        BOOL anim_enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim_enabled, 0)) {
            state_.system_reduced_motion = !anim_enabled;
            state_.reduced_motion = state_.system_reduced_motion || state_.amber_options.reduce_motion;
        }
        state_.system_light_theme = query_system_light_theme();
        if (!child) {
            taskbar_created_msg_ = RegisterWindowMessageW(L"TaskbarButtonCreated");
            init_taskbar();
        }
        if (!ole_initialized_) {
            const HRESULT ole_hr = OleInitialize(nullptr);
            ole_initialized_ = SUCCEEDED(ole_hr);
        }
        drop_target_.Attach(new DropTarget(this));
        if (SUCCEEDED(RegisterDragDrop(hwnd_, drop_target_.Get()))) {
            drag_drop_registered_ = true;
        } else {
            drop_target_->detach();
            drop_target_.Reset();
            DragAcceptFiles(hwnd_, TRUE);
        }
        host_->bind(hwnd_);
        host_->load_settings(state_);
        if (has_custom_config_) set_config(custom_config_);
        host_->refresh(state_);
        sync_dwm_caption(false);
        last_tick_ = std::chrono::steady_clock::now();
        sync_root_minmax_hook();
        if (!child) ShowWindow(hwnd_, SW_SHOWNORMAL);
        update_timer();
    }
    return hwnd_;
}

void NativeView::destroy() {
    destroying_ = true;
    detach_root_minmax_hook();
    if (playlist_editor_ && IsWindow(playlist_editor_)) {
        playlist_editor_syncing_ = true;
        RemoveWindowSubclass(playlist_editor_, playlist_edit_proc, 1);
        DestroyWindow(playlist_editor_);
        playlist_editor_ = nullptr;
        playlist_editor_composing_ = false;
        playlist_editor_syncing_ = false;
    }
    if (search_editor_ && IsWindow(search_editor_)) {
        search_editor_syncing_ = true;
        RemoveWindowSubclass(search_editor_, search_edit_proc, 1);
        DestroyWindow(search_editor_);
        search_editor_ = nullptr;
        search_editor_composing_ = false;
        search_editor_syncing_ = false;
    }
    if (hwnd_) {
        if (amber_fullscreen_active_) {
            amber_fullscreen_active_ = false;
            state_.amber_fullscreen = false;
            if (!created_as_child_ && fullscreen_has_placement_) {
                SetWindowLongPtrW(hwnd_, GWL_STYLE, fullscreen_style_ & ~(WS_CHILD | WS_VISIBLE | WS_MAXIMIZE | WS_MINIMIZE));
                SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, fullscreen_ex_style_);
                SetWindowPlacement(hwnd_, &fullscreen_placement_);
                fullscreen_has_placement_ = false;
            }
        }
        if (amber_mini_active_ && !created_as_child_) {
            amber_mini_active_ = false;
            state_.amber_mini_mode = false;
            if (mini_has_placement_) {
                SetWindowPlacement(hwnd_, &mini_restore_placement_);
            }
        }
        host_->save_browse(state_);
        sync_dwm_caption(true);
        if (timer_id_) {
            KillTimer(hwnd_, timer_id_);
            timer_id_ = 0;
            timer_interval_ = 0;
        }
        revoke_drag_drop();
        taskbar_.Reset();
        if (playlist_editor_font_) { DeleteObject(playlist_editor_font_); playlist_editor_font_ = nullptr; }
        if (playlist_editor_brush_) { DeleteObject(playlist_editor_brush_); playlist_editor_brush_ = nullptr; }
        if (search_editor_font_) { DeleteObject(search_editor_font_); search_editor_font_ = nullptr; }
        if (search_editor_brush_) { DeleteObject(search_editor_brush_); search_editor_brush_ = nullptr; }
        for (auto& ic : taskbar_icons_) {
            if (ic) { DestroyIcon(ic); ic = nullptr; }
        }
        std::weak_ptr<int> alive = lifetime_;
        HWND h = hwnd_;
        DestroyWindow(h);
        if (!alive.expired()) {
            hwnd_ = nullptr;
            renderer_.discard_device();
        }
        return;
    }
    renderer_.discard_device();
    if (playlist_editor_font_) { DeleteObject(playlist_editor_font_); playlist_editor_font_ = nullptr; }
    if (playlist_editor_brush_) { DeleteObject(playlist_editor_brush_); playlist_editor_brush_ = nullptr; }
    if (search_editor_font_) { DeleteObject(search_editor_font_); search_editor_font_ = nullptr; }
    if (search_editor_brush_) { DeleteObject(search_editor_brush_); search_editor_brush_ = nullptr; }
    for (auto& ic : taskbar_icons_) {
        if (ic) { DestroyIcon(ic); ic = nullptr; }
    }
}

LRESULT CALLBACK NativeView::playlist_edit_proc(HWND window, UINT message, WPARAM wp, LPARAM lp,
    UINT_PTR subclass, DWORD_PTR reference) {
    auto* view = reinterpret_cast<NativeView*>(reference);
    if (message == WM_GETDLGCODE) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (message == WM_IME_STARTCOMPOSITION) view->playlist_editor_composing_ = true;
    if (message == WM_IME_ENDCOMPOSITION) view->playlist_editor_composing_ = false;
    if (message == WM_KILLFOCUS) {
        view->playlist_editor_composing_ = false;
        HWND next_focus = reinterpret_cast<HWND>(wp);
        if (!view->destroying_ && !view->playlist_editor_syncing_ && IsWindowVisible(window) &&
            next_focus != nullptr && next_focus != view->hwnd_ && !IsChild(view->hwnd_, next_focus) &&
            (view->state_.creating_playlist || view->state_.renaming_playlist)) {
            std::weak_ptr<int> alive = view->lifetime_;
            const bool creating = view->state_.creating_playlist;
            const Command cmd = creating
                ? (view->state_.create_playlist_text.empty() ? Command::cancel_new_playlist : Command::commit_new_playlist)
                : Command::commit_rename_playlist;
            view->invoke(cmd);
            // invoke() -> update_playlist_editor() may synchronously DestroyWindow(window) & RemoveWindowSubclass().
            if (alive.expired() || !IsWindow(window) || view->playlist_editor_ != window) return 0;
        }
    }
    if (message == WM_KEYDOWN) {
        if (!view->playlist_editor_composing_ && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB)) {
            std::weak_ptr<int> alive = view->lifetime_;
            const bool creating = view->state_.creating_playlist;
            const Command cmd = wp == VK_ESCAPE
                ? (creating ? Command::cancel_new_playlist : Command::cancel_rename_playlist)
                : (creating
                    ? ((wp == VK_TAB && view->state_.create_playlist_text.empty()) ? Command::cancel_new_playlist : Command::commit_new_playlist)
                    : Command::commit_rename_playlist);
            view->invoke(cmd);
            if (wp == VK_TAB && !alive.expired() && view->hwnd_) view->on_keydown(VK_TAB, false);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(window, EM_SETSEL, 0, -1);
            return 0;
        }
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, playlist_edit_proc, subclass);
        view->playlist_editor_ = nullptr;
        view->playlist_editor_composing_ = false;
    }
    return DefSubclassProc(window, message, wp, lp);
}

namespace {
void sync_edit_visuals(
    HWND parent, HWND edit, Rect field, float scale, UINT current_dpi, Color bg, Color fg,
    bool visible, bool created, HBRUSH& brush, COLORREF& cached_bg, COLORREF& cached_fg,
    HFONT& font, UINT& cached_dpi, RECT& cached_rect, bool& cached_visible) {
    auto to_u8 = [](float v) -> BYTE { return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(v * 255.f)), 0, 255)); };
    const COLORREF bg_ref = RGB(to_u8(bg.r), to_u8(bg.g), to_u8(bg.b));
    const COLORREF fg_ref = RGB(to_u8(fg.r), to_u8(fg.g), to_u8(fg.b));
    if (!brush || cached_bg != bg_ref || cached_fg != fg_ref) {
        if (brush) DeleteObject(brush);
        brush = CreateSolidBrush(bg_ref);
        cached_bg = bg_ref;
        cached_fg = fg_ref;
        InvalidateRect(edit, nullptr, TRUE);
    }
    if (!font || cached_dpi != current_dpi) {
        HFONT previous = font;
        font = CreateFontW(-static_cast<int>(std::lround(14.f * scale)), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Microsoft YaHei UI");
        cached_dpi = current_dpi;
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (previous) DeleteObject(previous);
    } else if (created) {
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    const RECT next_rect{
        static_cast<LONG>(std::lround(field.x * scale)),
        static_cast<LONG>(std::lround(field.y * scale)),
        static_cast<LONG>(std::lround((field.x + field.w) * scale)),
        static_cast<LONG>(std::lround((field.y + field.h) * scale)),
    };
    if (created || !EqualRect(&next_rect, &cached_rect) || visible != cached_visible) {
        const bool was_focused = !visible && GetFocus() == edit;
        cached_rect = next_rect;
        cached_visible = visible;
        SetWindowPos(edit, HWND_TOP, next_rect.left, next_rect.top,
            next_rect.right - next_rect.left, next_rect.bottom - next_rect.top,
            SWP_NOACTIVATE | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        if (was_focused) SetFocus(parent);
    }
    if (created && visible) {
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
    }
}
} // namespace

void NativeView::update_playlist_editor() {
    if (!hwnd_) return;
    struct SyncGuard {
        bool& flag;
        SyncGuard(bool& f) : flag(f) { flag = true; }
        ~SyncGuard() { flag = false; }
    } sync_guard{playlist_editor_syncing_};
    if (state_.renaming_playlist && !state_.rename_playlist_id.empty()) {
        const auto found = std::find_if(state_.playlists.begin(), state_.playlists.end(),
            [&](const auto& playlist) { return playlist.id == state_.rename_playlist_id; });
        if (found == state_.playlists.end()) state_.renaming_playlist = false;
        else state_.rename_playlist_index = static_cast<size_t>(found - state_.playlists.begin());
    }
    if (playlist_editor_ &&
        (playlist_editor_creating_ != state_.creating_playlist ||
         (!state_.creating_playlist && playlist_editor_rename_id_ != state_.rename_playlist_id))) {
        const bool focused = GetFocus() == playlist_editor_;
        DestroyWindow(playlist_editor_);
        if (focused) SetFocus(hwnd_);
    }
    if ((!state_.renaming_playlist && !state_.creating_playlist) || !state_.amber_dashboard || state_.amber_focus_lyrics) {
        if (playlist_editor_) {
            const bool focused = GetFocus() == playlist_editor_;
            DestroyWindow(playlist_editor_);
            if (focused) SetFocus(hwnd_);
        }
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float scale = dpi() / 96.f;
    auto layout = compute_amber_layout(client.right / scale, client.bottom / scale, state_);
    if (layout.rail) {
        if (layout.width < kAmberRailWidth) state_.drawer_open = true;
        else state_.sidebar_collapsed = false;
        layout = compute_amber_layout(client.right / scale, client.bottom / scale, state_);
    }
    const float row_height = layout.playlist_step - 4.f;
    if (!state_.creating_playlist && layout.playlist_rows.h >= row_height) {
        const float top = state_.rename_playlist_index * layout.playlist_step;
        const float maximum = std::max(0.f, state_.playlists.size() * layout.playlist_step - layout.playlist_rows.h);
        state_.playlist_scroll = std::min(maximum, std::clamp(state_.playlist_scroll,
            std::max(0.f, top + row_height - layout.playlist_rows.h), top));
    }
    const float y = state_.creating_playlist ? layout.playlist_create.y :
        layout.playlist_rows.y + state_.rename_playlist_index * layout.playlist_step - state_.playlist_scroll;
    const Rect field = state_.creating_playlist ? Rect{layout.playlist_create.x + 10.f, y + 6.f,
        layout.playlist_create.w - 68.f, 24.f} : Rect{layout.playlist_rows.x + 10.f, y + (row_height - 24.f) * .5f, layout.playlist_rows.w - 76.f, 24.f};
    const bool visible = state_.creating_playlist ? layout.playlist_create.h >= 30.f :
        y >= layout.playlist_rows.y && y + row_height <= layout.playlist_rows.bottom();
    const bool created = !playlist_editor_;
    if (created) {
        playlist_editor_creating_ = state_.creating_playlist;
        playlist_editor_rename_id_ = state_.creating_playlist ? std::string{} : state_.rename_playlist_id;
        playlist_editor_rect_ = {};
        playlist_editor_visible_ = false;
        const auto& text = state_.creating_playlist ? state_.create_playlist_text : state_.rename_playlist_text;
        playlist_editor_ = CreateWindowExW(0, L"EDIT", text.c_str(),
            WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPlaylistEditorId)),
            self_module_instance(), nullptr);
        if (!playlist_editor_) return;
        SetWindowSubclass(playlist_editor_, playlist_edit_proc, 1, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(playlist_editor_, EM_SETLIMITTEXT, 128, 0);
        if (state_.creating_playlist) SendMessageW(playlist_editor_, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(ui_text(state_, L"新建播放列表", L"New Playlist")));
    }
    const ThemePalette pal = resolve_theme_palette(state_);
    sync_edit_visuals(hwnd_, playlist_editor_, field, scale, static_cast<UINT>(dpi()),
        pal.surface_base, pal.ink_primary, visible, created,
        playlist_editor_brush_, playlist_editor_bg_, playlist_editor_fg_,
        playlist_editor_font_, playlist_editor_dpi_, playlist_editor_rect_, playlist_editor_visible_);
}

void NativeView::ensure_search_selection_visible() {
    if (!hwnd_ || !state_.search_open || state_.search_results.empty() || state_.search_selected < 0) return;
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float scale = dpi() / 96.f;
    const auto layout = compute_amber_layout(client.right / scale, client.bottom / scale, state_);
    if (layout.search_rows.empty()) return;
    const float step = layout.search_step;
    const float top = static_cast<float>(state_.search_selected) * step;
    const float bot = top + step;
    const float max_s = compute_search_max_scroll(state_, layout);
    if (top < state_.search_scroll) state_.search_scroll = top;
    else if (bot > state_.search_scroll + layout.search_rows.h) state_.search_scroll = bot - layout.search_rows.h;
    state_.search_scroll = std::clamp(state_.search_scroll, 0.f, max_s);
}

LRESULT CALLBACK NativeView::search_edit_proc(
    HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR subclass, DWORD_PTR reference) {
    auto* view = reinterpret_cast<NativeView*>(reference);
    if (message == WM_GETDLGCODE) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (message == WM_IME_STARTCOMPOSITION) view->search_editor_composing_ = true;
    if (message == WM_IME_ENDCOMPOSITION) view->search_editor_composing_ = false;
    if (message == WM_KEYDOWN) {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl && (wp == 'F' || wp == 'K')) {
            if (wp == 'K') {
                view->invoke(Command::close_search);
            } else {
                SendMessageW(window, EM_SETSEL, 0, -1);
            }
            return 0;
        }
        if (ctrl && wp == 'A') {
            SendMessageW(window, EM_SETSEL, 0, -1);
            return 0;
        }
        if (!view->search_editor_composing_) {
            if (wp == VK_ESCAPE) {
                view->invoke(Command::close_search);
                return 0;
            }
            if (wp == VK_DOWN || wp == VK_UP) {
                const int n = static_cast<int>(view->state_.search_results.size());
                if (n > 0) {
                    int next = view->state_.search_selected;
                    if (next < 0) next = 0;
                    else next = (next + (wp == VK_DOWN ? 1 : -1) + n) % n;
                    view->state_.search_selected = next;
                    view->ensure_search_selection_visible();
                    view->invalidate();
                }
                return 0;
            }
            if (wp == VK_RETURN) {
                if (view->state_.search_selected >= 0 &&
                    static_cast<size_t>(view->state_.search_selected) < view->state_.search_results.size()) {
                    view->invoke(Command::search_activate, static_cast<size_t>(view->state_.search_selected), shift ? 1.f : 0.f);
                }
                return 0;
            }
        }
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, search_edit_proc, subclass);
        view->search_editor_ = nullptr;
        view->search_editor_composing_ = false;
    }
    return DefSubclassProc(window, message, wp, lp);
}

void NativeView::update_search_editor() {
    if (!hwnd_) return;
    struct SyncGuard {
        bool& flag;
        SyncGuard(bool& f) : flag(f) { flag = true; }
        ~SyncGuard() { flag = false; }
    } sync_guard{search_editor_syncing_};
    if (!state_.search_open || !state_.amber_dashboard) {
        if (search_editor_) {
            const bool focused = GetFocus() == search_editor_;
            DestroyWindow(search_editor_);
            if (focused && hwnd_) SetFocus(hwnd_);
        }
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float scale = dpi() / 96.f;
    const auto layout = compute_amber_layout(client.right / scale, client.bottom / scale, state_);
    const Rect field{layout.search_input.x, layout.search_input.y + 5.f, layout.search_input.w, std::max(20.f, layout.search_input.h - 10.f)};
    const bool visible = !layout.search_input.empty() && field.w >= 32.f;
    const bool created = !search_editor_;
    if (created) {
        search_editor_rect_ = {};
        search_editor_visible_ = false;
        search_editor_ = CreateWindowExW(0, L"EDIT", state_.search_query.c_str(),
            WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSearchEditorId)),
            self_module_instance(), nullptr);
        if (!search_editor_) return;
        SetWindowSubclass(search_editor_, search_edit_proc, 1, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(search_editor_, EM_SETLIMITTEXT, 128, 0);
        SendMessageW(search_editor_, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(ui_text(state_, L"搜索", L"Search")));
    }
    const ThemePalette pal = resolve_theme_palette(state_);
    const float pa = std::clamp(pal.pop_tint.a, 0.f, 1.f);
    const Color edit_bg{
        pal.pop_tint.r * pa + pal.bg_canvas.r * (1.f - pa),
        pal.pop_tint.g * pa + pal.bg_canvas.g * (1.f - pa),
        pal.pop_tint.b * pa + pal.bg_canvas.b * (1.f - pa),
        1.f,
    };
    sync_edit_visuals(hwnd_, search_editor_, field, scale, static_cast<UINT>(dpi()),
        edit_bg, pal.ink_primary, visible, created,
        search_editor_brush_, search_editor_bg_, search_editor_fg_,
        search_editor_font_, search_editor_dpi_, search_editor_rect_, search_editor_visible_);
}

void NativeView::on_host_theme_changed() {
    update_fluid_target(state_);
    dwm_synced_ = false;
    if (hwnd_) {
        SetTimer(hwnd_, kDwmSyncTimerId, 110, nullptr);
        invalidate();
    }
}

void NativeView::sync_dwm_caption(bool reset) {
    if (!hwnd_) return;
    if (amber_fullscreen_active_ && !reset) return;
    HWND root = GetAncestor(hwnd_, GA_ROOT);
    if (!root) root = hwnd_;

    using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static DwmSetAttrFn s_dwm_set = []() -> DwmSetAttrFn {
        HMODULE mod = LoadLibraryW(L"dwmapi.dll");
        return mod ? reinterpret_cast<DwmSetAttrFn>(GetProcAddress(mod, "DwmSetWindowAttribute")) : nullptr;
    }();
    if (!s_dwm_set) return;

    constexpr DWORD kDwmUseDarkMode = 20;
    constexpr DWORD kDwmBorderColor = 34;
    constexpr DWORD kDwmCaptionColor = 35;
    constexpr DWORD kDwmTextColor = 36;
    constexpr COLORREF kDwmDefaultColor = 0xFFFFFFFFu;

    if (reset) {
        if (dwm_synced_) {
            HWND target = (dwm_root_ && IsWindow(dwm_root_)) ? dwm_root_ : root;
            if (target && IsWindow(target)) {
                COLORREF def_col = kDwmDefaultColor;
                s_dwm_set(target, kDwmBorderColor, &def_col, sizeof(def_col));
                s_dwm_set(target, kDwmCaptionColor, &def_col, sizeof(def_col));
                s_dwm_set(target, kDwmTextColor, &def_col, sizeof(def_col));
            }
            dwm_synced_ = false;
            dwm_root_ = nullptr;
        }
        return;
    }

    ThemePalette pal = resolve_theme_palette(state_);
    Color cap;
    if (state_.amber_dashboard) {
        // Wait for the renderer to paint the new theme before pushing DWM caption tint (eliminates light/dark switch top flash & mismatch)
        if (renderer_.caption_tint_light() != pal.light) {
            dwm_synced_ = false;
            return;
        }
        cap = renderer_.caption_tint();
    } else {
        cap = lerp_color(pal.bg_canvas, state_.fluid.current[0], pal.light ? 0.14f : 0.22f);
    }
    Color border = lerp_color(cap, pal.ink_primary, pal.light ? 0.08f : 0.09f);
    auto to_u8 = [](float v) -> BYTE {
        return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(v * 255.f)), 0, 255));
    };
    COLORREF cap_ref = RGB(to_u8(cap.r), to_u8(cap.g), to_u8(cap.b));
    COLORREF border_ref = RGB(to_u8(border.r), to_u8(border.g), to_u8(border.b));
    COLORREF txt_ref = RGB(to_u8(pal.ink_primary.r), to_u8(pal.ink_primary.g), to_u8(pal.ink_primary.b));
    bool is_dark = !pal.light;

    auto chan_delta = [](COLORREF a, COLORREF b) {
        return std::max({
            std::abs(static_cast<int>(GetRValue(a)) - static_cast<int>(GetRValue(b))),
            std::abs(static_cast<int>(GetGValue(a)) - static_cast<int>(GetGValue(b))),
            std::abs(static_cast<int>(GetBValue(a)) - static_cast<int>(GetBValue(b))),
        });
    };
    const ULONGLONG now_tick = GetTickCount64();
    const bool mode_changed = !dwm_synced_ || is_dark != last_dwm_dark_ || txt_ref != last_dwm_text_;
    const bool color_changed = cap_ref != last_dwm_caption_;
    const int delta = chan_delta(cap_ref, last_dwm_caption_);
    const bool due = !renderer_.is_animating() || (now_tick - last_dwm_tick_ >= 16) || delta >= 1;
    if (mode_changed || (color_changed && due)) {
        BOOL dark_val = is_dark ? TRUE : FALSE;
        if (mode_changed) {
            // Reset custom caption color before flipping Win11 immersive dark mode so titlebar chrome & icons cleanly re-theme
            COLORREF def_col = kDwmDefaultColor;
            s_dwm_set(root, kDwmCaptionColor, &def_col, sizeof(def_col));
        }
        s_dwm_set(root, kDwmUseDarkMode, &dark_val, sizeof(dark_val));
        s_dwm_set(root, kDwmBorderColor, &border_ref, sizeof(border_ref));
        s_dwm_set(root, kDwmCaptionColor, &cap_ref, sizeof(cap_ref));
        s_dwm_set(root, kDwmTextColor, &txt_ref, sizeof(txt_ref));
        if (mode_changed) {
            SetWindowPos(root, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            RedrawWindow(root, nullptr, nullptr, RDW_FRAME);
        } else if (delta >= 6) {
            RedrawWindow(root, nullptr, nullptr, RDW_FRAME);
        }
        last_dwm_caption_ = cap_ref;
        last_dwm_text_ = txt_ref;
        last_dwm_dark_ = is_dark;
        last_dwm_tick_ = now_tick;
        dwm_root_ = root;
        dwm_synced_ = true;
    }
}

void NativeView::toggle_amber_fullscreen() {
    if (!hwnd_) return;
    auto set_dwm_fullscreen_attrs = [](HWND target, bool fullscreen) {
        using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        static DwmSetAttrFn s_dwm_set = []() -> DwmSetAttrFn {
            HMODULE mod = LoadLibraryW(L"dwmapi.dll");
            return mod ? reinterpret_cast<DwmSetAttrFn>(GetProcAddress(mod, "DwmSetWindowAttribute")) : nullptr;
        }();
        if (!s_dwm_set) return;
        constexpr DWORD kDwmWindowCornerPreference = 33;
        constexpr DWORD kDwmBorderColor = 34;
        constexpr DWORD kDwmCornerDefault = 0;
        constexpr DWORD kDwmCornerDoNotRound = 1;
        constexpr COLORREF kDwmColorNone = 0xFFFFFFFEu;
        constexpr COLORREF kDwmColorDefault = 0xFFFFFFFFu;
        const DWORD corner = fullscreen ? kDwmCornerDoNotRound : kDwmCornerDefault;
        const COLORREF border = fullscreen ? kDwmColorNone : kDwmColorDefault;
        s_dwm_set(target, kDwmWindowCornerPreference, &corner, sizeof(corner));
        s_dwm_set(target, kDwmBorderColor, &border, sizeof(border));
    };
    if (!amber_fullscreen_active_) {
        if (amber_mini_active_) toggle_mini_mode();
        fullscreen_parent_ = GetParent(hwnd_);
        fullscreen_style_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
        fullscreen_ex_style_ = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        const bool is_child = (fullscreen_style_ & WS_CHILD) != 0;
        GetWindowRect(hwnd_, &fullscreen_bounds_);
        HMONITOR selected = MonitorFromRect(&fullscreen_bounds_, MONITOR_DEFAULTTONEAREST);
        fullscreen_filled_parent_ = false;
        if (is_child && fullscreen_parent_ && IsWindow(fullscreen_parent_)) {
            MapWindowPoints(nullptr, fullscreen_parent_, reinterpret_cast<POINT*>(&fullscreen_bounds_), 2);
            RECT parent_client{};
            if (GetClientRect(fullscreen_parent_, &parent_client)) {
                fullscreen_filled_parent_ =
                    std::abs(fullscreen_bounds_.left - parent_client.left) <= 2 &&
                    std::abs(fullscreen_bounds_.top - parent_client.top) <= 2 &&
                    std::abs(fullscreen_bounds_.right - parent_client.right) <= 2 &&
                    std::abs(fullscreen_bounds_.bottom - parent_client.bottom) <= 2;
            }
        }
        fullscreen_placement_ = {sizeof(WINDOWPLACEMENT)};
        fullscreen_has_placement_ = !is_child && GetWindowPlacement(hwnd_, &fullscreen_placement_);
        // Release the DXGI flip-model swapchain before reparenting / stripping non-client chrome so DWM never
        // composites a stale offset child/caption surface at the top of the fullscreen monitor (while preserving GPU artwork caches).
        renderer_.reset_swapchain();
        amber_fullscreen_active_ = true;
        detach_root_minmax_hook();
        ShowWindow(hwnd_, SW_HIDE);
        SetWindowLongPtrW(hwnd_, GWL_STYLE, WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, WS_EX_APPWINDOW | WS_EX_ACCEPTFILES);
        if (is_child) SetParent(hwnd_, nullptr);
        set_dwm_fullscreen_attrs(hwnd_, true);
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(selected, &monitor)) {
            SetWindowPos(hwnd_, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top,
                         monitor.rcMonitor.right - monitor.rcMonitor.left,
                         monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        } else {
            ShowWindow(hwnd_, SW_SHOW);
        }
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
    } else {
        amber_fullscreen_active_ = false;
        const bool had_parent = fullscreen_parent_ && IsWindow(fullscreen_parent_);
        const bool was_child = (fullscreen_style_ & WS_CHILD) != 0;
        renderer_.reset_swapchain();
        ShowWindow(hwnd_, SW_HIDE);
        set_dwm_fullscreen_attrs(hwnd_, false);
        if (had_parent && was_child) {
            SetWindowLongPtrW(hwnd_, GWL_STYLE, fullscreen_style_ & ~WS_VISIBLE);
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, fullscreen_ex_style_);
            SetParent(hwnd_, fullscreen_parent_);
            sync_root_minmax_hook();
            RECT client{};
            const bool have_client = GetClientRect(fullscreen_parent_, &client) && client.right > 0 && client.bottom > 0;
            const RECT restore = fullscreen_bounds_;
            const int rw = restore.right - restore.left;
            const int rh = restore.bottom - restore.top;
            if (fullscreen_filled_parent_ && have_client) {
                SetWindowPos(hwnd_, nullptr, 0, 0, client.right, client.bottom,
                             SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
            } else if (rw > 0 && rh > 0) {
                SetWindowPos(hwnd_, nullptr, restore.left, restore.top, rw, rh,
                             SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
            } else if (have_client) {
                SetWindowPos(hwnd_, nullptr, 0, 0, client.right, client.bottom,
                             SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
            }
            if (HWND host_root = GetAncestor(fullscreen_parent_, GA_ROOT); host_root && IsWindow(host_root)) {
                SetForegroundWindow(host_root);
            }
            SetFocus(hwnd_);
        } else {
            const LONG_PTR restore_style = was_child
                ? static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN)
                : (fullscreen_style_ & ~(WS_CHILD | WS_VISIBLE | WS_MAXIMIZE | WS_MINIMIZE));
            const LONG_PTR restore_ex = was_child ? static_cast<LONG_PTR>(WS_EX_APPWINDOW) : fullscreen_ex_style_;
            SetWindowLongPtrW(hwnd_, GWL_STYLE, restore_style);
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, restore_ex);
            if (!was_child && fullscreen_has_placement_) {
                SetWindowPlacement(hwnd_, &fullscreen_placement_);
                SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                             SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
            } else {
                RECT restore = fullscreen_bounds_;
                const int rw = std::max<int>(640, restore.right - restore.left);
                const int rh = std::max<int>(480, restore.bottom - restore.top);
                SetWindowPos(hwnd_, nullptr, restore.left, restore.top, rw, rh,
                             SWP_FRAMECHANGED | SWP_NOZORDER | SWP_SHOWWINDOW);
            }
            SetForegroundWindow(hwnd_);
            SetFocus(hwnd_);
        }
        fullscreen_has_placement_ = false;
        fullscreen_filled_parent_ = false;
        dwm_synced_ = false;
        sync_dwm_caption();
    }
    state_.amber_fullscreen = amber_fullscreen_active_;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

void NativeView::toggle_mini_mode() {
    if (!hwnd_) return;
    if ((GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD) ||
        (amber_fullscreen_active_ && (fullscreen_style_ & WS_CHILD))) {
        state_.show_notice(ui_text(state_, L"迷你模式仅支持独立窗口", L"Mini mode requires floating window"), 2.0);
        invalidate();
        return;
    }
    if (amber_fullscreen_active_) toggle_amber_fullscreen();
    if (!amber_mini_active_) {
        mini_restore_placement_ = {sizeof(WINDOWPLACEMENT)};
        mini_has_placement_ = GetWindowPlacement(hwnd_, &mini_restore_placement_) != FALSE;
        if (IsIconic(hwnd_) || IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        GetWindowRect(hwnd_, &mini_restore_bounds_);
        const float scale = dpi() / 96.f;
        const int mw = static_cast<int>(std::lround(420.f * scale));
        const int mh = static_cast<int>(std::lround(310.f * scale));
        int mx = mini_restore_bounds_.left;
        int my = mini_restore_bounds_.top;
        HMONITOR mon = MonitorFromRect(&mini_restore_bounds_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            mx = std::clamp<int>(mx, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - mw));
            my = std::clamp<int>(my, mi.rcWork.top, std::max<int>(mi.rcWork.top, mi.rcWork.bottom - mh));
        }
        amber_mini_active_ = true;
        SetWindowPos(hwnd_, HWND_TOPMOST, mx, my, mw, mh, SWP_SHOWWINDOW);
    } else {
        amber_mini_active_ = false;
        SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (mini_has_placement_) {
            SetWindowPlacement(hwnd_, &mini_restore_placement_);
        } else {
            const int rw = std::max(320, static_cast<int>(mini_restore_bounds_.right - mini_restore_bounds_.left));
            const int rh = std::max(280, static_cast<int>(mini_restore_bounds_.bottom - mini_restore_bounds_.top));
            SetWindowPos(hwnd_, HWND_NOTOPMOST, mini_restore_bounds_.left, mini_restore_bounds_.top, rw, rh, SWP_SHOWWINDOW);
        }
        mini_has_placement_ = false;
    }
    state_.amber_mini_mode = amber_mini_active_;
    if (on_size_limits_changed_) on_size_limits_changed_();
    invalidate();
}

void NativeView::init_taskbar() {
    if (!hwnd_ || (GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD)) return;
    if (!taskbar_) {
        Microsoft::WRL::ComPtr<ITaskbarList3> tb;
        if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tb))) &&
            SUCCEEDED(tb->HrInit())) {
            taskbar_ = std::move(tb);
        }
    }
    if (taskbar_ && !taskbar_buttons_added_) {
        for (int i = 0; i < 4; ++i) {
            if (!taskbar_icons_[i]) taskbar_icons_[i] = create_taskbar_glyph_icon(i);
        }
        const bool is_playing = state_.playback.playing && !state_.playback.paused;
        const bool en = is_english_ui(state_);
        THUMBBUTTON buttons[3]{};
        buttons[0].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        buttons[0].iId = kTaskbarPrevId;
        buttons[0].hIcon = taskbar_icons_[0];
        wcsncpy_s(buttons[0].szTip, ui_text(en, L"上一曲", L"Previous"), _TRUNCATE);
        buttons[0].dwFlags = THBF_ENABLED;

        buttons[1].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        buttons[1].iId = kTaskbarPlayId;
        buttons[1].hIcon = taskbar_icons_[is_playing ? 2 : 1];
        wcsncpy_s(buttons[1].szTip, is_playing ? ui_text(en, L"暂停", L"Pause") : ui_text(en, L"播放", L"Play"), _TRUNCATE);
        buttons[1].dwFlags = THBF_ENABLED;

        buttons[2].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        buttons[2].iId = kTaskbarNextId;
        buttons[2].hIcon = taskbar_icons_[3];
        wcsncpy_s(buttons[2].szTip, ui_text(en, L"下一曲", L"Next"), _TRUNCATE);
        buttons[2].dwFlags = THBF_ENABLED;

        if (SUCCEEDED(taskbar_->ThumbBarAddButtons(hwnd_, 3, buttons))) {
            taskbar_buttons_added_ = true;
            taskbar_playing_icon_ = is_playing;
        }
    }
}

void NativeView::sync_taskbar_progress() {
    if (!taskbar_ || !hwnd_ || (GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD)) return;
    const bool is_playing = state_.playback.playing && !state_.playback.paused;
    if (taskbar_buttons_added_ && is_playing != taskbar_playing_icon_) {
        THUMBBUTTON btn{};
        btn.dwMask = THB_ICON | THB_TOOLTIP;
        btn.iId = kTaskbarPlayId;
        btn.hIcon = taskbar_icons_[is_playing ? 2 : 1];
        wcsncpy_s(btn.szTip, is_playing ? ui_text(state_, L"暂停", L"Pause") : ui_text(state_, L"播放", L"Play"), _TRUNCATE);
        taskbar_->ThumbBarUpdateButtons(hwnd_, 1, &btn);
        taskbar_playing_icon_ = is_playing;
    }
    int next_state = TBPF_NOPROGRESS;
    int next_permille = 0;
    if (state_.playback.playing && state_.playback.duration > 0.1) {
        next_state = state_.playback.paused ? TBPF_PAUSED : TBPF_NORMAL;
        next_permille = std::clamp(static_cast<int>(std::lround((state_.playback.elapsed / state_.playback.duration) * 1000.0)), 0, 1000);
    }
    if (next_state != last_taskbar_state_) {
        taskbar_->SetProgressState(hwnd_, static_cast<TBPFLAG>(next_state));
        last_taskbar_state_ = next_state;
    }
    if (next_state != TBPF_NOPROGRESS && next_permille != last_taskbar_permille_) {
        taskbar_->SetProgressValue(hwnd_, static_cast<ULONGLONG>(next_permille), 1000ull);
        last_taskbar_permille_ = next_permille;
    }
}

void NativeView::set_config(const PanelConfig& config) {
    const auto previous_start_view = state_.amber_options.view;
    custom_config_ = config;
    has_custom_config_ = true;
    state_.apply_config(config);
    const AmberOptions defaults = host_->amber_options();
    auto option_is_local = [&](uint32_t flag) { return (state_.amber_options_mask & flag) != 0; };
    if (!option_is_local(1u)) state_.amber_options.theme = defaults.theme;
    if (!option_is_local(2u)) state_.amber_options.view = defaults.view;
    if (!option_is_local(4u)) state_.amber_options.lyrics = defaults.lyrics;
    if (!option_is_local(8u)) state_.amber_options.translated_lyrics = defaults.translated_lyrics;
    if (!option_is_local(16u)) state_.amber_options.spectrum = defaults.spectrum;
    if (!option_is_local(32u)) state_.amber_options.waveform = defaults.waveform;
    if (!option_is_local(64u)) state_.amber_options.reduce_motion = defaults.reduce_motion;
    if (!option_is_local(128u)) state_.amber_options.vu_reference = defaults.vu_reference;
    state_.lyrics_visible = state_.lyrics_visible && state_.amber_options.lyrics;
    state_.lyrics_panel_progress = state_.lyrics_visible ? 1.f : 0.f;
    state_.show_lyric_trans = state_.amber_options.translated_lyrics;
    state_.show_lyric_romaji = state_.amber_options.romaji_lyrics;
    state_.reduced_motion = state_.system_reduced_motion || state_.amber_options.reduce_motion;
    if (previous_start_view != state_.amber_options.view ||
        (state_.catalog_playlist_id.empty() && state_.amber_options.view != AmberStartView::panel)) {
        if (!state_.catalog_playlist_id.empty()) host_->cancel_pending_navigation();
        apply_amber_start_view(state_);
    }
    if (hwnd_) invalidate();
}

float NativeView::dpi() const {
    if (!hwnd_) return 96.f;
    UINT d = GetDpiForWindow(hwnd_);
    return d >= 48 ? static_cast<float>(d) : 96.f;
}

void NativeView::dip_point(LPARAM lp, float& x, float& y) const {
    float scale = 96.f / dpi();
    x = GET_X_LPARAM(lp) * scale;
    y = GET_Y_LPARAM(lp) * scale;
}

POINT NativeView::dip_to_screen(float x, float y) const {
    float scale = dpi() / 96.f;
    POINT pt{static_cast<LONG>(std::lround(x * scale)), static_cast<LONG>(std::lround(y * scale))};
    if (hwnd_) ClientToScreen(hwnd_, &pt);
    return pt;
}

const Hit* NativeView::hit_test(float x, float y) const {
    const Hit* best = nullptr;
    for (const auto& h : hits_) {
        if (h.rect.contains(x, y)) {
            if (!best || h.z >= best->z) best = &h;
        }
    }
    return best;
}

bool NativeView::is_active_motion() const {
    if (renderer_.is_animating()) return true;
    if (album_drag_moved_) return true;
    if (state_.sidebar_animating || state_.lyrics_panel_animating) return true;
    for (const auto& motion : scroll_motion_) if (motion.active) return true;
    if (state_.depth == Depth::albums && state_.album_mode == AlbumMode::coverflow && !state_.lyrics_open && !state_.amber_focus_lyrics && !state_.favorites_view &&
        (state_.cf.dragging || std::abs(state_.cf.target - state_.cf.pos) > 0.0008 || std::abs(state_.cf.vel) > 0.0008)) return true;
    if (state_.lyrics_synced && lyric_scroll_hold_ <= 0.0 && !state_.scrubbing && std::abs(state_.lyrics_scroll) > 0.3f) return true;
    if (state_.depth == Depth::tracks && !state_.favorites_view && !state_.amber_focus_lyrics && !state_.lyrics_open) {
        if (std::abs(state_.sleeve_progress - (state_.artifact_mode == ArtifactMode::sleeve ? 1.f : 0.f)) > 0.003f) return true;
        if (std::abs(state_.tonearm_angle - (-4.f)) > 0.05f && std::abs(state_.tonearm_angle - 15.f) > 0.05f) return true;
    }
    if (!state_.amber_dashboard) {
        if (state_.lyrics_open && state_.lyrics_synced && state_.playback.playing && !state_.playback.paused) return true;
        if (std::abs(state_.sidebar_progress - (state_.sidebar_collapsed ? 0.f : 1.f)) > 0.003f) return true;
        if (std::abs(state_.lyrics_progress - (state_.lyrics_open ? 1.f : 0.f)) > 0.003f) return true;
        if (!state_.reduced_motion && state_.playback.playing && !state_.playback.paused) {
            if (state_.depth == Depth::tracks && state_.artifact_mode == ArtifactMode::vinyl && !state_.lyrics_open && !state_.favorites_view) {
                const Album* detail_alb = state_.detail_album();
                bool match = detail_alb && (detail_alb->key == state_.playback.album_key ||
                    (!state_.playback.track_id.empty() && detail_alb->match_playback_track(state_.playback.track_id).first_row != SIZE_MAX));
                if (match) return true;
            }
        }
        for (size_t i = 0; i < 4; ++i) {
            if (std::abs(state_.fluid.current[i].r - state_.fluid.target[i].r) > 0.004f ||
                std::abs(state_.fluid.current[i].g - state_.fluid.target[i].g) > 0.004f ||
                std::abs(state_.fluid.current[i].b - state_.fluid.target[i].b) > 0.004f) {
                return true;
            }
        }
    }
    return false;
}

bool NativeView::is_animating() const {
    if (is_active_motion()) return true;
    if (state_.locate_pulse_until > state_.visual_time) return true;
    if (!state_.typeahead_preview.empty() && state_.visual_time < state_.typeahead_preview_until) return true;
    if (state_.playback.playing && !state_.playback.paused) {
        if (!state_.amber_dashboard) return true;
        if (state_.amber_options.spectrum) {
            const Rect bounds = panel_client_bounds(hwnd_);
            if (state_.lyrics_visible && state_.amber_options.lyrics && !state_.amber_focus_lyrics &&
                bounds.w >= 1050.f && bounds.h >= 440.f) return true;
            if (state_.amber_focus_lyrics && bounds.w >= 900.f && bounds.h >= 612.f) return true;
        }
        if (state_.amber_options.lyrics && (state_.lyrics_visible || state_.amber_focus_lyrics) &&
            state_.lyrics_synced && !state_.lyrics.empty()) return true;
        if (!state_.reduced_motion && (state_.depth == Depth::tracks || state_.favorites_view ||
            state_.album_mode == AlbumMode::grid || state_.album_mode == AlbumMode::coverflow)) return true;
    }
    return false;
}

bool NativeView::is_visible() const {
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return false;
    HWND root = GetAncestor(hwnd_, GA_ROOT);
    return !root || !IsIconic(root);
}

void NativeView::update_timer() {
    if (!hwnd_) return;
    const bool hover_waiting = state_.hover_command != Command::none && state_.hover_dwell < 0.25;
    const bool playing_live = state_.playback.playing && !state_.playback.paused;
    const bool pending_ui_timers = hover_waiting || state_.status_notice_timer > 0.0 ||
        browse_settle_ > 0.0 || state_.lyrics_searching || state_.locate_pulse_until > state_.visual_time ||
        state_.visual_time < state_.wall_scroll_indicator_until ||
        state_.visual_time < state_.amber_lyric_browse_until ||
        (!state_.typeahead_preview.empty() && state_.visual_time < state_.typeahead_preview_until);

    if (!is_visible() && !playing_live && !pending_ui_timers && !is_active_motion()) {
        if (timer_id_) {
            KillTimer(hwnd_, timer_id_);
            timer_id_ = 0;
            timer_interval_ = 0;
        }
        return;
    }

    UINT interval = hover_waiting ? 50
        : (state_.status_notice_timer > 0.0 || browse_settle_ > 0.0 || playing_live || state_.lyrics_searching ||
           state_.visual_time < state_.wall_scroll_indicator_until ||
           state_.visual_time < state_.amber_lyric_browse_until) ? 100
        : 500;
    if (!is_visible()) interval = 1000;
    else if (is_active_motion()) interval = 10;
    else if (is_animating()) {
        const Rect bounds = panel_client_bounds(hwnd_);
        const bool has_live_spec = state_.amber_options.spectrum &&
            ((state_.lyrics_visible && state_.amber_options.lyrics && !state_.amber_focus_lyrics && bounds.w >= 1050.f && bounds.h >= 440.f) ||
             (state_.amber_focus_lyrics && bounds.w >= 900.f && bounds.h >= 612.f));
        const bool has_live_lyrics = state_.amber_options.lyrics && (state_.lyrics_visible || state_.amber_focus_lyrics) &&
            state_.lyrics_synced && !state_.lyrics.empty();
        interval = (!state_.amber_dashboard || has_live_spec || has_live_lyrics) ? 16 : 33;
    }
    if (timer_id_ && timer_interval_ == interval) return;
    if (interval <= 16 && (timer_interval_ == 0 || timer_interval_ >= 50)) {
        const auto now = std::chrono::steady_clock::now();
        const auto recent = now - std::chrono::milliseconds(8);
        if (last_tick_ < recent) last_tick_ = recent;
    }
    timer_id_ = SetTimer(hwnd_, kTimerId, interval, nullptr);
    timer_interval_ = interval;
}

void NativeView::invalidate() {
    dirty_ = true;
    if (hwnd_) {
        if (panel_focused_) host_->update_ui_selection(&state_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        update_timer();
    }
}

void NativeView::render_frame_only() {
    if (!hwnd_) return;
    if (state_.album_mode == AlbumMode::coverflow) select_dashboard_album(state_);
    if (state_.depth == Depth::tracks) reflow_detail_scroll(state_, panel_client_bounds(hwnd_));
    dirty_ = false;
    auto before_frame = renderer_.frame_count();
    renderer_.draw(hwnd_, dpi(), state_, hits_, [this](const std::wstring& key) -> const Pixels* {
        constexpr std::wstring_view kLbPrefix = L"__lightbox__";
        if (key.starts_with(kLbPrefix)) {
            const size_t hash = key.rfind(L'#');
            if (hash != std::wstring::npos && hash > kLbPrefix.size()) {
                const std::wstring base = key.substr(kLbPrefix.size(), hash - kLbPrefix.size());
                size_t idx = 0;
                try { idx = static_cast<size_t>(std::stoul(key.substr(hash + 1))); } catch (...) {}
                return host_->artwork_at(base, idx);
            }
        }
        return host_->artwork(key);
    });
    if (measuring_ && renderer_.frame_count() != before_frame && timings_.draw_ms.size() < 8192) {
        auto now = std::chrono::steady_clock::now();
        if (last_present_.time_since_epoch().count()) timings_.frame_intervals.push_back(std::chrono::duration<double, std::milli>(now - last_present_).count());
        timings_.draw_ms.push_back(renderer_.last_frame_ms());
        if (pending_input_.time_since_epoch().count()) {
            timings_.input_ms.push_back(std::chrono::duration<double, std::milli>(now - pending_input_).count());
            pending_input_ = {};
        }
        last_present_ = now;
    }
    const auto focus = state_.focus_command;
    const bool hidden_page_focus = renderer_.browsing_content_hidden() &&
        (is_track_row(focus) || focus == Command::coverflow_slot || focus == Command::grid_card);
    if (renderer_.frame_count() != before_frame && focus != Command::none && !hidden_page_focus) {
        if (!is_focus_target_visible()) state_.focus_command = Command::none;
    }
    if (panel_focused_) host_->update_ui_selection(&state_);
    update_timer();
}

void NativeView::render_now() {
    if (!hwnd_) return;
    update_playlist_editor();
    update_search_editor();
    render_frame_only();
    sync_dwm_caption(false);
    sync_taskbar_progress();
}

bool NativeView::is_focus_target_visible() const {
    const auto focus = state_.focus_command;
    if (focus == Command::none ||
        focus == Command::scroll_playlist || focus == Command::scroll_grid ||
        focus == Command::scroll_detail || focus == Command::scroll_queue ||
        focus == Command::seek_ratio || focus == Command::set_volume ||
        focus == Command::lyrics_context) return false;
    const bool drawer_visible = state_.drawer_open &&
        std::any_of(hits_.begin(), hits_.end(), [](const Hit& h) { return h.z >= 120; });
    for (const auto& hit : hits_) {
        if (hit.command != focus || hit.index != state_.focus_index) continue;
        if (hit.rect.h < 24.f || hit.rect.empty()) continue;
        if (hit.command == Command::close_popovers && hit.z < 90) continue;
        if (drawer_visible && hit.z < 120) continue;
        if (state_.queue_open && hit.z < 90) continue;
        if (state_.signal_path_open && hit.z < 94) continue;
        if (state_.vol_open && hit.command != Command::toggle_mute && hit.command != Command::toggle_vol_pop &&
            hit.command != Command::toggle_signal_path && hit.command != Command::amber_output) continue;
        const Hit* top = hit_test(hit.rect.cx(), hit.rect.cy());
        if (top && top->command == hit.command && top->index == hit.index) return true;
    }
    return false;
}

void NativeView::begin_measurement() {
    timings_ = {};
    timings_.draw_ms.reserve(8192);
    timings_.frame_intervals.reserve(8192);
    timings_.input_ms.reserve(8192);
    last_present_ = pending_input_ = {};
    measuring_ = true;
}

std::vector<Hit> NativeView::keyboard_targets() const {
    std::vector<Hit> result;
    const bool drawer_visible = state_.drawer_open && std::any_of(hits_.begin(), hits_.end(), [](const Hit& h) { return h.z >= 120; });
    for (const auto& hit : hits_) {
        if (hit.rect.h < 24.f || hit.rect.empty() || hit.command == Command::none || (hit.command == Command::close_popovers && hit.z < 90) ||
            hit.command == Command::scroll_playlist || hit.command == Command::scroll_grid ||
            hit.command == Command::scroll_detail || hit.command == Command::scroll_queue ||
            hit.command == Command::seek_ratio || hit.command == Command::set_volume ||
            hit.command == Command::lyrics_context) continue;
        const Hit* top = hit_test(hit.rect.cx(), hit.rect.cy());
        if (!top || top->command != hit.command || top->index != hit.index) continue;
        if (drawer_visible && hit.z < 120) continue;
        if (state_.queue_open && hit.z < 90) continue;
        if (state_.signal_path_open && hit.z < 94) continue;
        if (state_.vol_open && hit.command != Command::toggle_mute && hit.command != Command::toggle_vol_pop &&
            hit.command != Command::toggle_signal_path && hit.command != Command::amber_output) continue;
        if (std::any_of(result.begin(), result.end(), [&](const Hit& h) { return h.command == hit.command && h.index == hit.index; })) continue;
        result.push_back(hit);
    }
    std::stable_sort(result.begin(), result.end(), [](const Hit& a, const Hit& b) {
        int row_a = static_cast<int>(a.rect.cy() / 24.f), row_b = static_cast<int>(b.rect.cy() / 24.f);
        if (row_a != row_b) return row_a < row_b;
        return a.rect.x < b.rect.x;
    });
    return result;
}

void NativeView::step(double dt) {
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.25) : 0.0;
    state_.visual_time += dt;
    if (!state_.typeahead_preview.empty() && state_.visual_time >= state_.typeahead_preview_until) {
        state_.typeahead_preview.clear();
        dirty_ = true;
    }
    const bool prev_light_theme = resolve_theme_palette(state_).light;
    host_->tick(state_, dt);
    if (resolve_theme_palette(state_).light != prev_light_theme) {
        dwm_synced_ = false;
        dirty_ = true;
        if (hwnd_) SetTimer(hwnd_, kDwmSyncTimerId, 110, nullptr);
    }
    if (hwnd_ && state_.depth == Depth::tracks) reflow_detail_scroll(state_, panel_client_bounds(hwnd_));
    if (panel_focused_) host_->update_ui_selection(&state_);
    step_scroll(dt);
    if (!state_.busy && !state_.catalog_playlist_id.empty()) {
        auto position = capture_browse(state_);
        if (position != observed_browse_) {
            observed_browse_ = std::move(position);
            browse_settle_ = 0.8;
        } else if (browse_settle_ > 0.0) {
            browse_settle_ -= dt;
            if (browse_settle_ <= 0.0) host_->save_browse(state_);
        }
    }

    // Hosts update mesh colors when artwork arrives. Do not scan the library every tick.
    int prev_cf = state_.cf_visual_index();
    for (double remaining = dt; remaining > 0.0;) {
        double slice = std::min(remaining, 1.0 / 60.0);
        step_coverflow(state_, slice);
        remaining -= slice;
    }
    if (state_.cf_visual_index() != prev_cf && state_.depth == Depth::albums &&
        state_.album_mode == AlbumMode::coverflow && !state_.lyrics_open) {
        update_fluid_target(state_);
    }
    step_fluid_mesh(state_, dt);

    const float sidebar_target = state_.sidebar_collapsed ? 0.f : 1.f;
    state_.sidebar_progress = state_.reduced_motion ? sidebar_target : smooth_approach(state_.sidebar_progress, sidebar_target, 16.f, dt);
    if (state_.sidebar_animating && std::abs(state_.sidebar_progress - sidebar_target) < 0.004f) {
        state_.sidebar_progress = sidebar_target;
        state_.sidebar_animating = false;
    }
    const float rpanel_target = state_.lyrics_visible ? 1.f : 0.f;
    state_.lyrics_panel_progress = state_.reduced_motion ? rpanel_target : smooth_approach(state_.lyrics_panel_progress, rpanel_target, 16.f, dt);
    if (state_.lyrics_panel_animating && std::abs(state_.lyrics_panel_progress - rpanel_target) < 0.004f) {
        state_.lyrics_panel_progress = rpanel_target;
        state_.lyrics_panel_animating = false;
    }
    const float lyrics_target = state_.lyrics_open ? 1.f : 0.f;
    const float sleeve_target = state_.artifact_mode == ArtifactMode::sleeve ? 1.f : 0.f;
    state_.lyrics_progress = state_.reduced_motion ? lyrics_target : smooth_approach(state_.lyrics_progress, lyrics_target, 11.f, dt);
    state_.sleeve_progress = state_.reduced_motion ? sleeve_target : smooth_approach(state_.sleeve_progress, sleeve_target, 12.f, dt);

    const bool playing_now = state_.playback.playing && !state_.playback.paused;
    const Album* detail_alb = state_.detail_album();
    const bool detail_active = playing_now && detail_alb && album_matches_playback(state_, *detail_alb);

    state_.tonearm_angle = smooth_approach(state_.tonearm_angle, detail_active ? 15.f : -4.f, 6.5f, dt);
    if (detail_active && !state_.reduced_motion) {
        state_.vinyl_angle = std::fmod(state_.vinyl_angle + static_cast<float>(dt * (360.0 / 16.0)), 360.f);
    }
    if (playing_now) {
        if (!state_.reduced_motion) {
            state_.dock_cover_angle = std::fmod(state_.dock_cover_angle + static_cast<float>(dt * (360.0 / 28.0)), 360.f);
        }
        state_.eq_phase += static_cast<float>(dt);
    }
    lyric_scroll_hold_ = std::max(0.0, lyric_scroll_hold_ - dt);
    if (state_.lyrics_synced && lyric_scroll_hold_ <= 0.0 && std::abs(state_.lyrics_scroll) > 0.2f && !state_.scrubbing) {
        state_.lyrics_scroll = smooth_approach(state_.lyrics_scroll, 0.f, 2.2f, dt);
    }
    if (album_drag_armed_ && album_drag_moved_ && state_.amber_dashboard && !state_.favorites_view &&
        state_.depth == Depth::albums && state_.album_mode == AlbumMode::grid && !state_.albums.empty() && hwnd_) {
        const Rect bounds = panel_client_bounds(hwnd_);
        const auto dashboard = compute_amber_layout(bounds.w, bounds.h, state_);
        const Rect view = dashboard.overview;
        const float max_scroll = amber_overview_max_scroll(dashboard, state_.albums.size());
        if (!view.empty() && max_scroll > 0.f) {
            constexpr float kEdgeZone = 44.f;
            float speed = 0.f;
            if (state_.drag_album_y < view.y + kEdgeZone) {
                const float ratio = std::clamp((view.y + kEdgeZone - state_.drag_album_y) / kEdgeZone, 0.f, 1.f);
                speed = -(110.f + 330.f * ratio * ratio);
            } else if (state_.drag_album_y > view.bottom() - kEdgeZone) {
                const float ratio = std::clamp((state_.drag_album_y - (view.bottom() - kEdgeZone)) / kEdgeZone, 0.f, 1.f);
                speed = 110.f + 330.f * ratio * ratio;
            }
            if (speed != 0.f) {
                const float next_scroll = std::clamp(state_.grid_scroll + speed * static_cast<float>(dt), 0.f, max_scroll);
                if (std::abs(next_scroll - state_.grid_scroll) > 0.05f) {
                    state_.grid_scroll = next_scroll;
                    update_album_drag_target(state_.drag_album_x, state_.drag_album_y);
                    dirty_ = true;
                }
            }
        }
    }
    if (state_.status_notice_timer > 0.0) {
        state_.status_notice_timer = std::max(0.0, state_.status_notice_timer - dt);
        if (state_.status_notice_timer <= 0.0) {
            state_.status_notice.clear();
            dirty_ = true;
        }
    }
    if (state_.wall_scroll_indicator_until > 0.0 && state_.visual_time >= state_.wall_scroll_indicator_until - 0.5) {
        dirty_ = true;
        if (state_.visual_time >= state_.wall_scroll_indicator_until) state_.wall_scroll_indicator_until = 0.0;
    }
    if (state_.amber_lyric_browse_until > 0.0 && state_.visual_time >= state_.amber_lyric_browse_until) {
        state_.amber_lyric_browse_until = 0.0;
        dirty_ = true;
    }
    double prev_dwell = state_.hover_dwell;
    if (state_.hover_command != Command::none) {
        state_.hover_dwell = std::min(10.0, state_.hover_dwell + dt);
        if (prev_dwell < 0.25 && state_.hover_dwell >= 0.25) dirty_ = true;
    } else {
        state_.hover_dwell = 0.0;
    }
}

void NativeView::open_album(size_t album_index, bool auto_play) {
    if (album_index >= state_.albums.size()) return;
    const bool focus_album = state_.focus_command == Command::coverflow_slot || state_.focus_command == Command::grid_card;
    host_->cancel_pending_navigation();
    open_album_detail(state_, album_index, panel_client_bounds(hwnd_), SIZE_MAX, !auto_play);
    if (focus_album || GetFocus() == hwnd_) focus_track_row();
    if (focus_album && state_.focused_track_index < 0) {
        state_.focus_command = Command::back_to_albums;
        state_.focus_index = 0;
    }
    if (state_.amber_dashboard) ignore_browse_double_click_ = !auto_play;
    if (auto_play) {
        if (!album_matches_playback(state_, state_.albums[album_index])) {
            host_->execute(Command::detail_play, album_index, 0.f, state_, hwnd_, POINT{0, 0});
        } else if (!state_.playback.playing || state_.playback.paused) {
            host_->execute(Command::play_pause, 0, 0.f, state_, hwnd_, POINT{0, 0});
        }
    }
    update_fluid_target(state_);
    invalidate();
}

void NativeView::focus_track_row() {
    if (state_.focused_track_index < 0) return;
    state_.focus_command = Command::track_select;
    state_.focus_index = static_cast<size_t>(state_.focused_track_index);
}

void NativeView::focus_queue_row(size_t entry_id) {
    state_.selected_queue_index = state_.queue_row(entry_id);
    if (state_.selected_queue_index < 0) return;
    state_.focus_command = Command::queue_select;
    state_.focus_index = entry_id;
    if (!state_.queue_open) return;
    const Rect bounds = panel_client_bounds(hwnd_);
    float step, height, maximum;
    if (state_.amber_dashboard) {
        const auto layout = compute_amber_layout(bounds.w, bounds.h, state_);
        step = layout.queue_step;
        height = layout.queue_rows.h;
        maximum = std::max(0.f, static_cast<float>(state_.queue.size()) * step - height + 12.f);
    } else {
        const auto layout = compute_layout(bounds.w, bounds.h, state_);
        step = layout.rows.queue;
        height = layout.queue_list.h;
        maximum = compute_queue_max_scroll(state_, layout);
    }
    const float top = state_.selected_queue_index * step;
    if (top < state_.queue_scroll) state_.queue_scroll = top;
    else if (top + step > state_.queue_scroll + height) state_.queue_scroll = top + step - height;
    state_.queue_scroll = std::clamp(state_.queue_scroll, 0.f, maximum);
}

void NativeView::back_to_albums() {
    host_->cancel_pending_navigation();
    remember_detail_scroll(state_);
    select_dashboard_album(state_);
    size_t focus = state_.detail_album_index;
    state_.depth = Depth::albums;
    if (focus < state_.albums.size()) {
        state_.cf.target = static_cast<double>(focus);
        state_.cf.pos = static_cast<double>(focus);
        state_.cf.vel = 0.0;
        if (state_.amber_dashboard) {
            state_.focus_command = state_.album_mode == AlbumMode::grid ? Command::grid_card
                : (state_.album_mode == AlbumMode::coverflow ? Command::coverflow_slot : Command::none);
            state_.focus_index = state_.album_mode == AlbumMode::list ? 0 : focus;
            if (state_.album_mode == AlbumMode::grid) {
                const Rect viewport = panel_client_bounds(hwnd_);
                const auto layout = compute_amber_layout(viewport.w, viewport.h, state_);
                const float row_height = amber_overview_row_height(layout);
                const size_t row = focus / static_cast<size_t>(layout.overview_columns);
                const float center = 6.f + row * row_height + (row_height - 10.f) * .5f;
                const float max_scroll = amber_overview_max_scroll(layout, state_.albums.size());
                const float scroll = std::clamp(state_.grid_scroll, 0.f, max_scroll);
                if (center < scroll || center >= scroll + layout.overview.h)
                    state_.grid_scroll = std::clamp(center - layout.overview.h * .5f, 0.f, max_scroll);
            }
        }
    }
    pause_coverflow_auto(state_, 2.6);
    update_fluid_target(state_);
    invalidate();
}

void NativeView::step_album(int delta) {
    if (state_.albums.empty()) return;
    host_->cancel_pending_navigation();
    const auto destination = static_cast<size_t>(
        mod_int(static_cast<int>(state_.detail_album_index) + delta, static_cast<int>(state_.albums.size())));
    if (state_.depth == Depth::tracks && !state_.favorites_view) {
        open_album_detail(state_, destination, panel_client_bounds(hwnd_), SIZE_MAX, true);
        update_fluid_target(state_);
        invalidate();
        return;
    }
    state_.detail_album_index = destination;
    state_.detail_album_key = state_.albums[state_.detail_album_index].key;
    state_.detail_scroll = 0.f;
    if (state_.amber_dashboard) {
        state_.cf.pos = state_.cf.target = static_cast<double>(state_.detail_album_index);
        state_.focus_track(-1);
    }
    update_fluid_target(state_);
    invalidate();
}

void NativeView::reveal_playlist_row(size_t index) {
    if (index >= state_.playlists.size()) return;
    RECT rc{};
    if (hwnd_) GetClientRect(hwnd_, &rc);
    const float dip_w = std::max(320.f, (rc.right - rc.left) * 96.f / dpi());
    const float dip_h = std::max(280.f, (rc.bottom - rc.top) * 96.f / dpi());
    float viewport_h = 0.f;
    float step = 40.f;
    if (state_.amber_dashboard) {
        const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
        viewport_h = dashboard.playlist_rows.h;
        step = dashboard.playlist_step;
    } else {
        const auto layout = compute_layout(dip_w, dip_h, state_);
        viewport_h = layout.pl_list.h;
        step = layout.rows.playlist;
    }
    if (viewport_h <= 0.f || step <= 0.f) return;
    const float max_scroll = std::max(0.f, static_cast<float>(state_.playlists.size()) * step - viewport_h);
    const float row_top = static_cast<float>(index) * step;
    const float row_bottom = row_top + step;
    if (row_top < state_.playlist_scroll || row_bottom > state_.playlist_scroll + viewport_h) {
        state_.playlist_scroll = std::clamp(row_top - (viewport_h - step) * 0.5f, 0.f, max_scroll);
    } else {
        state_.playlist_scroll = std::clamp(state_.playlist_scroll, 0.f, max_scroll);
    }
}

void NativeView::show_popover(Command opener) {
    dismiss_popovers(false);
    popover_opener_ = opener;
    state_.focus_command = Command::none;
    if (opener == Command::toggle_vol_pop) {
        state_.vol_open = true;
    } else {
        state_.queue_open = true;
    }
}

void NativeView::dismiss_popovers(bool restore_focus) {
    if (!state_.search_open && !state_.queue_open && !state_.vol_open &&
        !state_.signal_path_open && !state_.cover_lightbox_open) return;
    const Command opener = popover_opener_;
    popover_opener_ = Command::none;
    state_.search_open = state_.queue_open = state_.vol_open = state_.signal_path_open = state_.cover_lightbox_open = false;
    state_.cover_lightbox_key.clear();

    state_.focus_command = restore_focus ? opener : Command::none;
    state_.focus_index = 0;
    if (!restore_focus || !state_.amber_dashboard) return;
    const Rect viewport = panel_client_bounds(hwnd_);
    const auto layout = compute_amber_layout(viewport.w, viewport.h, state_);
    if (opener == Command::toggle_queue && layout.dock_queue.empty())
        state_.focus_command = state_.amber_focus_lyrics ? Command::toggle_lyrics : Command::amber_tools;
}

void NativeView::invoke(Command command, size_t index, float value) {
    std::weak_ptr<int> alive = lifetime_;
    scroll_motion_ = {};
    const Rect viewport = panel_client_bounds(hwnd_);
    reflow_detail_scroll(state_, viewport);
    remember_detail_scroll(state_);
    RECT rc{};
    if (hwnd_) GetClientRect(hwnd_, &rc);
    float dip_w = std::max(320.f, (rc.right - rc.left) * 96.f / dpi());
    float dip_h = std::max(280.f, (rc.bottom - rc.top) * 96.f / dpi());
    Layout layout = state_.amber_dashboard ? Layout{.width = dip_w, .height = dip_h} : compute_layout(dip_w, dip_h, state_);

    switch (command) {
    case Command::open_search:
        if (state_.amber_dashboard) {
            state_.queue_open = false;
            state_.vol_open = false;
            state_.signal_path_open = false;
            state_.cover_lightbox_open = false;
            state_.cover_lightbox_key.clear();
            state_.creating_playlist = false;
            state_.renaming_playlist = false;
            state_.drawer_open = false;
            popover_opener_ = Command::open_search;
            state_.search_open = true;
            state_.search_filter = 0;
            state_.search_scroll = 0.f;
            update_search_results(state_);
            if (search_editor_ && IsWindow(search_editor_)) {
                SetFocus(search_editor_);
                SendMessageW(search_editor_, EM_SETSEL, 0, -1);
            }
        }
        break;
    case Command::close_search:
        if (state_.search_open) {
            state_.search_filter = 0;
            dismiss_popovers();
        }
        break;
    case Command::search_filter:
        if (state_.search_open) {
            state_.search_filter = std::clamp(static_cast<int>(index), 0, 2);
            state_.search_scroll = 0.f;
            update_search_results(state_);
            if (search_editor_ && IsWindow(search_editor_)) SetFocus(search_editor_);
        }
        break;
    case Command::search_clear:
        if (state_.search_open) {
            if (!state_.search_query.empty()) {
                state_.search_query.clear();
                state_.search_scroll = 0.f;
                update_search_results(state_);
                if (search_editor_ && IsWindow(search_editor_)) {
                    search_editor_syncing_ = true;
                    SetWindowTextW(search_editor_, L"");
                    search_editor_syncing_ = false;
                    SetFocus(search_editor_);
                }
            } else {
                dismiss_popovers();
            }
        }
        break;
    case Command::search_activate:
        if (state_.search_open && index < state_.search_results.size()) {
            const SearchResult chosen = state_.search_results[index];
            const bool alt_action = value > 0.5f;
            dismiss_popovers(false);
            if (chosen.is_playlist) {
                if (chosen.playlist_index < state_.playlists.size()) {
                    invoke(Command::select_playlist, chosen.playlist_index);
                    return;
                }
            } else if (chosen.is_album) {
                if (chosen.album_index < state_.albums.size()) {
                    state_.amber_focus_lyrics = false;
                    state_.favorites_view = false;
                    open_album(chosen.album_index, alt_action);
                }
            } else if (chosen.album_index < state_.albums.size() &&
                       chosen.track_index < state_.albums[chosen.album_index].tracks.size()) {
                state_.amber_focus_lyrics = false;
                state_.favorites_view = false;
                size_t target_row = chosen.track_index;
                if (state_.is_list_view()) {
                    const auto& flat = flat_playlist_tracks(state_);
                    for (size_t fi = 0; fi < flat.size(); ++fi) {
                        if (flat[fi].album_index == chosen.album_index && flat[fi].track_index == chosen.track_index) {
                            target_row = fi;
                            break;
                        }
                    }
                    const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
                    if (!dashboard.track_rows.empty() && dashboard.track_step > 0.f) {
                        const float max_s = compute_detail_max_scroll(state_, dashboard);
                        const float row_y = static_cast<float>(target_row) * dashboard.track_step;
                        state_.list_scroll = std::clamp(row_y - (dashboard.track_rows.h - dashboard.track_step) * .5f, 0.f, max_s);
                    }
                } else if (state_.depth == Depth::tracks) {
                    open_album_detail(state_, chosen.album_index, panel_client_bounds(hwnd_), chosen.track_index, false);
                } else {
                    state_.detail_album_index = chosen.album_index;
                    state_.detail_album_key = state_.albums[chosen.album_index].key;
                }
                state_.cf.pos = state_.cf.target = static_cast<double>(chosen.album_index);
                state_.cf.vel = 0.0;
                if (alt_action) {
                    host_->execute(Command::track_enqueue, target_row, 0.f, state_, hwnd_, POINT{});
                } else {
                    state_.select_track_row(target_row, false, false);
                    host_->execute(Command::track_play, target_row, 0.f, state_, hwnd_, POINT{});
                }
            }
        }
        break;
    case Command::toggle_time_remaining:
        state_.show_time_remaining = !state_.show_time_remaining;
        host_->save_settings(state_);
        break;
    case Command::jump_to_disc: {
        select_dashboard_album(state_);
        if (const auto* album = state_.detail_album(); album && !album->tracks.empty()) {
            const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
            const unsigned target_disc = static_cast<unsigned>(std::max<size_t>(1u, index));
            const bool multi = album_is_multi_disc(*album);
            for (size_t ti = 0; ti < album->tracks.size(); ++ti) {
                if (std::max(1u, album->tracks[ti].disc) == target_disc) {
                    const float y = amber_detail_track_y(*album, ti, dashboard.track_step);
                    const float header_pull = multi ? kAmberDiscHeaderHeight : 0.f;
                    const float max_s = compute_detail_max_scroll(state_, dashboard);
                    state_.detail_scroll = std::clamp(std::max(0.f, y - header_pull), 0.f, max_s);
                    break;
                }
            }
        }
        break;
    }
    case Command::toggle_cover_lightbox:
        if (state_.cover_lightbox_open) {
            state_.cover_lightbox_open = false;
            state_.cover_lightbox_key.clear();
            state_.cover_lightbox_index = 0;
            state_.cover_lightbox_count = 1;
        } else {
            dismiss_popovers(false);
            if (index != SIZE_MAX && index < state_.albums.size()) {
                state_.cover_lightbox_key = state_.albums[index].key;
            } else {
                state_.cover_lightbox_key = state_.playback.album_key;
            }
            if (!state_.cover_lightbox_key.empty()) {
                size_t total = 1;
                (void)host_->artwork_at(state_.cover_lightbox_key, 0, &total);
                state_.cover_lightbox_index = 0;
                state_.cover_lightbox_count = std::max<size_t>(1u, total);
                state_.cover_lightbox_open = true;
            }
        }
        break;
    case Command::lightbox_prev:
    case Command::lightbox_next:
        if (state_.cover_lightbox_open && state_.cover_lightbox_count > 1) {
            const int delta = (command == Command::lightbox_next) ? 1 : -1;
            state_.cover_lightbox_index = static_cast<size_t>(
                mod_int(static_cast<int>(state_.cover_lightbox_index) + delta,
                        static_cast<int>(state_.cover_lightbox_count)));
        }
        break;
    case Command::toggle_signal_path:
        if (state_.signal_path_open) {
            state_.signal_path_open = false;
        } else {
            dismiss_popovers(false);
            state_.signal_path_open = true;
        }
        break;
    case Command::filter_by_artist:
        state_.search_open = false;
        break;
    case Command::cycle_replaygain:
        host_->execute(Command::cycle_replaygain, 0, 0.f, state_, hwnd_, POINT{0, 0});
        break;
    case Command::toggle_mini_mode:
        toggle_mini_mode();
        break;
    case Command::album_sort_menu: {
        dismiss_popovers(false);
        HMENU menu = CreatePopupMenu();
        if (!menu) break;
        const bool en = is_english_ui(state_);
        const bool in_list = state_.is_list_view();
        if (in_list) {
            const auto is_checked = [&](int m, bool desc) -> UINT {
                return (state_.active_sort_mode == m && state_.active_sort_desc == desc) ? MF_CHECKED : 0;
            };
            AppendMenuW(menu, MF_STRING | is_checked(0, false), 10, ui_text(en, L"曲目名称\t正序", L"Title\tA-Z"));
            AppendMenuW(menu, MF_STRING | is_checked(0, true), 11, ui_text(en, L"曲目名称\t倒序", L"Title\tZ-A"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(1, false), 20, ui_text(en, L"艺术家\t正序", L"Artist\tA-Z"));
            AppendMenuW(menu, MF_STRING | is_checked(1, true), 21, ui_text(en, L"艺术家\t倒序", L"Artist\tZ-A"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(2, false), 30, ui_text(en, L"专辑名称\t正序", L"Album\tA-Z"));
            AppendMenuW(menu, MF_STRING | is_checked(2, true), 31, ui_text(en, L"专辑名称\t倒序", L"Album\tZ-A"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(3, false), 40, ui_text(en, L"时长\t从短到长", L"Duration\tShortest"));
            AppendMenuW(menu, MF_STRING | is_checked(3, true), 41, ui_text(en, L"时长\t从长到短", L"Duration\tLongest"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(5, true), 42, ui_text(en, L"年份\t最新优先", L"Year\tNewest"));
            AppendMenuW(menu, MF_STRING | is_checked(5, false), 43, ui_text(en, L"年份\t最早优先", L"Year\tOldest"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(8, true), 44, ui_text(en, L"码率\t从高到低", L"Bitrate\tHighest"));
            AppendMenuW(menu, MF_STRING | is_checked(9, true), 45, ui_text(en, L"文件大小\t从大到小", L"Size\tLargest"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | (state_.active_sort_mode == 4 ? MF_CHECKED : 0), 50, ui_text(en, L"随机排序", L"Shuffle"));
            if (HMENU col_menu = CreatePopupMenu()) {
                const auto col_checked = [&](uint16_t bit) -> UINT {
                    return (state_.list_columns & bit) ? MF_CHECKED : 0;
                };
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColArtist),     65, ui_text(en, L"艺术家", L"Artist"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColAlbum),      60, ui_text(en, L"专辑", L"Album"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColFormat),     61, ui_text(en, L"格式", L"Format"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColFavorite),   62, ui_text(en, L"喜爱", L"Favorite"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColDuration),   63, ui_text(en, L"时长", L"Duration"));
                AppendMenuW(col_menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColCover),      72, ui_text(en, L"封面", L"Cover"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColYear),       64, ui_text(en, L"年份", L"Year"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColGenre),      66, ui_text(en, L"流派", L"Genre"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColComposer),   67, ui_text(en, L"作曲", L"Composer"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColTrackNo),    68, ui_text(en, L"音轨", L"Track"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColSampleSpec), 69, ui_text(en, L"规格", L"Spec"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColBitrate),    70, ui_text(en, L"码率", L"Bitrate"));
                AppendMenuW(col_menu, MF_STRING | col_checked(kListColFileSize),   71, ui_text(en, L"大小", L"Size"));
                AppendMenuW(col_menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(col_menu, MF_STRING | (state_.list_columns == kListColDefault ? MF_GRAYED : 0), 79, ui_text(en, L"恢复默认列", L"Reset Columns"));
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(col_menu), ui_text(en, L"显示列", L"Visible Columns"));
            }
        } else {
            const auto is_checked = [&](SortMode m, bool desc) -> UINT {
                return (state_.active_sort_mode == static_cast<int>(m) && state_.active_sort_desc == desc) ? MF_CHECKED : 0;
            };
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::title, false), 10, ui_text(en, L"专辑名称\t正序", L"Album\tA-Z"));
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::title, true), 11, ui_text(en, L"专辑名称\t倒序", L"Album\tZ-A"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::artist, false), 20, ui_text(en, L"艺术家\t正序", L"Artist\tA-Z"));
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::artist, true), 21, ui_text(en, L"艺术家\t倒序", L"Artist\tZ-A"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::year, false), 30, ui_text(en, L"发行年份\t正序", L"Year\tOldest"));
            AppendMenuW(menu, MF_STRING | is_checked(SortMode::year, true), 31, ui_text(en, L"发行年份\t倒序", L"Year\tNewest"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | (state_.active_sort_mode == static_cast<int>(SortMode::shuffle) ? MF_CHECKED : 0), 40, ui_text(en, L"随机排序", L"Shuffle"));
        }
        const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
        const Rect anchor_rect = !dashboard.wall_sort_btn.empty() ? dashboard.wall_sort_btn : dashboard.main_header;
        const POINT point = !anchor_rect.empty()
            ? dip_to_screen(anchor_rect.right(), anchor_rect.bottom() + 4.f)
            : dip_to_screen(dip_w - 16.f, 44.f);
        std::weak_ptr<int> alive = lifetime_;
        HWND fg = GetAncestor(hwnd_, GA_ROOT);
        SetForegroundWindow(fg ? fg : hwnd_);
        const int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN,
            point.x, point.y, hwnd_, nullptr);
        DestroyMenu(menu);
        if (alive.expired() || !hwnd_) return;
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        if (in_list) {
            if (choice == 10 || choice == 11) invoke(Command::sort_tracks, 0, choice == 11 ? -1.f : 1.f);
            else if (choice == 20 || choice == 21) invoke(Command::sort_tracks, 1, choice == 21 ? -1.f : 1.f);
            else if (choice == 30 || choice == 31) invoke(Command::sort_tracks, 2, choice == 31 ? -1.f : 1.f);
            else if (choice == 40 || choice == 41) invoke(Command::sort_tracks, 3, choice == 41 ? -1.f : 1.f);
            else if (choice == 42 || choice == 43) invoke(Command::sort_tracks, 5, choice == 42 ? -1.f : 1.f);
            else if (choice == 44) invoke(Command::sort_tracks, 8, -1.f);
            else if (choice == 45) invoke(Command::sort_tracks, 9, -1.f);
            else if (choice == 50) invoke(Command::sort_tracks, 4, 1.f);
            else if (choice >= 60 && choice < 60 + static_cast<int>(kListColCount)) invoke(Command::toggle_list_column, static_cast<size_t>(choice - 60));
            else if (choice == 79) invoke(Command::toggle_list_column, SIZE_MAX);
        } else {
            if (choice == 10 || choice == 11) {
                invoke(Command::sort_playlist, static_cast<size_t>(SortMode::title), choice == 11 ? -1.f : 1.f);
            } else if (choice == 20 || choice == 21) {
                invoke(Command::sort_playlist, static_cast<size_t>(SortMode::artist), choice == 21 ? -1.f : 1.f);
            } else if (choice == 30 || choice == 31) {
                invoke(Command::sort_playlist, static_cast<size_t>(SortMode::year), choice == 31 ? -1.f : 1.f);
            } else if (choice == 40) {
                invoke(Command::sort_playlist, static_cast<size_t>(SortMode::shuffle), 1.f);
            }
        }
        break;
    }
    case Command::list_columns_menu: {
        dismiss_popovers(false);
        HMENU menu = CreatePopupMenu();
        if (!menu) break;
        const bool en = is_english_ui(state_);
        const auto col_checked = [&](uint16_t bit) -> UINT {
            return (state_.list_columns & bit) ? MF_CHECKED : 0;
        };
        AppendMenuW(menu, MF_STRING | col_checked(kListColArtist),     15, ui_text(en, L"艺术家", L"Artist"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColAlbum),      10, ui_text(en, L"专辑", L"Album"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColFormat),     11, ui_text(en, L"格式", L"Format"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColFavorite),   12, ui_text(en, L"喜爱", L"Favorite"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColDuration),   13, ui_text(en, L"时长", L"Duration"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | col_checked(kListColCover),      22, ui_text(en, L"封面", L"Cover"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColYear),       14, ui_text(en, L"年份", L"Year"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColGenre),      16, ui_text(en, L"流派", L"Genre"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColComposer),   17, ui_text(en, L"作曲", L"Composer"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColTrackNo),    18, ui_text(en, L"音轨", L"Track"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColSampleSpec), 19, ui_text(en, L"规格", L"Spec"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColBitrate),    20, ui_text(en, L"码率", L"Bitrate"));
        AppendMenuW(menu, MF_STRING | col_checked(kListColFileSize),   21, ui_text(en, L"大小", L"Size"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (state_.list_columns == kListColDefault ? MF_GRAYED : 0), 29, ui_text(en, L"恢复默认列", L"Reset Columns"));
        const POINT point = dip_to_screen(state_.mouse_x, state_.mouse_y);
        std::weak_ptr<int> alive = lifetime_;
        HWND fg = GetAncestor(hwnd_, GA_ROOT);
        SetForegroundWindow(fg ? fg : hwnd_);
        const int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
            point.x, point.y, hwnd_, nullptr);
        DestroyMenu(menu);
        if (alive.expired() || !hwnd_) return;
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        if (choice >= 10 && choice < 10 + static_cast<int>(kListColCount)) invoke(Command::toggle_list_column, static_cast<size_t>(choice - 10));
        else if (choice == 29) invoke(Command::toggle_list_column, SIZE_MAX);
        break;
    }
    case Command::toggle_list_column:
        if (index < kListColCount) {
            state_.list_columns ^= static_cast<uint16_t>(1u << index);
        } else {
            state_.list_columns = kListColDefault;
        }
        host_->save_settings(state_);
        break;
    case Command::amber_overview:
        host_->cancel_pending_navigation();
        if (state_.is_list_view()) {
            state_.focus_track(-1);
            state_.active_sort_mode = -1;
            state_.active_sort_desc = false;
        }
        state_.depth = Depth::albums;
        state_.favorites_view = false;
        state_.amber_focus_lyrics = false;
        state_.album_mode = AlbumMode::grid;
        state_.cf.pos = state_.cf.target;
        state_.cf.vel = 0.0;
        for (auto& sm : scroll_motion_) sm.active = false;
        pause_coverflow_auto(state_, 4.f);
        host_->save_settings(state_);
        break;
    case Command::amber_gallery: {
        host_->cancel_pending_navigation();
        const bool from_detail = state_.depth == Depth::tracks;
        const bool was_hidden = state_.album_mode != AlbumMode::coverflow || state_.favorites_view || state_.amber_focus_lyrics;
        if (state_.is_list_view()) {
            state_.focus_track(-1);
            state_.active_sort_mode = -1;
            state_.active_sort_desc = false;
        }
        state_.depth = Depth::albums;
        state_.favorites_view = false;
        state_.amber_focus_lyrics = false;
        state_.album_mode = AlbumMode::coverflow;
        for (auto& sm : scroll_motion_) sm.active = false;
        if (from_detail && !state_.albums.empty()) {
            const size_t focus = std::min(state_.detail_album_index, state_.albums.size() - 1);
            state_.cf.target = static_cast<double>(focus);
            state_.cf.pos = static_cast<double>(focus);
            state_.cf.vel = 0.0;
        } else if (was_hidden) {
            state_.cf.pos = state_.cf.target;
            state_.cf.vel = 0.0;
        }
        pause_coverflow_auto(state_, 4.f);
        host_->save_settings(state_);
        break;
    }
    case Command::amber_list:
        host_->cancel_pending_navigation();
        if (!state_.is_list_view()) {
            state_.focus_track(-1);
            state_.active_sort_mode = -1;
            state_.active_sort_desc = false;
        }
        state_.depth = Depth::albums;
        state_.favorites_view = false;
        state_.amber_focus_lyrics = false;
        state_.album_mode = AlbumMode::list;
        state_.cf.pos = state_.cf.target;
        state_.cf.vel = 0.0;
        for (auto& sm : scroll_motion_) sm.active = false;
        pause_coverflow_auto(state_, 4.f);
        host_->save_settings(state_);
        break;
    case Command::amber_album:
    case Command::amber_tracks: {
        host_->cancel_pending_navigation();
        state_.favorites_view = false;
        state_.amber_focus_lyrics = false;
        if (state_.depth == Depth::tracks) break;
        if (state_.is_list_view()) {
            size_t alb_idx = SIZE_MAX;
            if (state_.focused_track_index >= 0) {
                playlist_track_at(state_, static_cast<size_t>(state_.focused_track_index), nullptr, &alb_idx, nullptr);
            }
            if (alb_idx >= state_.albums.size()) {
                const size_t playing_alb = find_playing_album_index(state_);
                alb_idx = playing_alb < state_.albums.size()
                    ? playing_alb
                    : static_cast<size_t>(std::max(0, state_.cf_visual_index()));
            }
            if (alb_idx < state_.albums.size()) {
                state_.detail_album_index = alb_idx;
                state_.detail_album_key = state_.albums[alb_idx].key;
            }
        } else if (state_.depth == Depth::albums) {
            select_dashboard_album(state_);
        }
        open_album(state_.detail_album_index, false);
        break;
    }
    case Command::amber_select_album:
        host_->cancel_pending_navigation();
        if (index < state_.albums.size()) {
            if (state_.depth == Depth::tracks) {
                open_album(index, false);
            } else {
                const int n = static_cast<int>(state_.albums.size());
                if (n >= 5) {
                    const double delta = wrap_delta(static_cast<double>(index) - state_.cf.target, n);
                    set_coverflow_target(state_, state_.cf.target + std::round(delta), false);
                } else {
                    set_coverflow_target(state_, static_cast<double>(index), false);
                }
            }
        }
        break;
    case Command::lyric_follow:
        state_.amber_lyric_browse_until = 0.0;
        state_.lyrics_scroll = 0.f;
        lyric_scroll_hold_ = 0.0;
        break;
    case Command::lyric_seek:
        state_.amber_lyric_browse_until = 0.0;
        state_.lyrics_scroll = 0.f;
        lyric_scroll_hold_ = 0.0;
        host_->execute(command, index, value, state_, hwnd_, dip_to_screen(state_.mouse_x, state_.mouse_y));
        break;
    case Command::amber_stage:
        host_->cancel_pending_navigation();
        dismiss_popovers(false);
        state_.creating_playlist = false;
        state_.renaming_playlist = false;
        state_.lyrics_scroll = 0.f;
        lyric_scroll_hold_ = 0.0;
        if (state_.amber_focus_lyrics) {
            state_.amber_focus_lyrics = false;
        } else {
            state_.amber_focus_lyrics = true;
            state_.amber_options.lyrics = true;
            state_.lyrics_visible = true;
            state_.cf.pos = state_.cf.target;
            state_.cf.vel = 0.0;
            state_.cf.auto_gliding = false;
        }
        state_.amber_lyric_browse_until = 0.0;
        break;
    case Command::amber_toggle_lyrics_panel:
        host_->cancel_pending_navigation();
        state_.signal_path_open = false;
        if (state_.amber_focus_lyrics) {
            state_.amber_focus_lyrics = false;
        } else if (dip_w >= 1050.f && dip_h >= 372.f) {
            state_.lyrics_visible = !state_.lyrics_visible;
            if (state_.lyrics_visible) state_.amber_options.lyrics = true;
            if (state_.reduced_motion) {
                state_.lyrics_panel_progress = state_.lyrics_visible ? 1.f : 0.f;
                state_.lyrics_panel_animating = false;
            } else {
                state_.lyrics_panel_animating = true;
            }
            host_->save_settings(state_);
        } else {
            invoke(Command::toggle_lyrics);
            return;
        }
        break;
    case Command::amber_tools: {
        state_.queue_open = state_.vol_open = false;
        HMENU menu = CreatePopupMenu();
        if (!menu) break;
        const bool en = is_english_ui(state_);
        AppendMenuW(menu, MF_STRING | (state_.lyrics_visible && state_.amber_options.lyrics ? MF_CHECKED : 0), 6, ui_text(en, L"显示歌词栏", L"Show Lyrics Panel"));
        AppendMenuW(menu, MF_STRING | (state_.playback.favorite ? MF_CHECKED : 0), 5, ui_text(en, L"喜欢当前曲目", L"Favorite Track"));
        AppendMenuW(menu, MF_STRING, 7, ui_text(en, L"播放队列", L"Playback Queue"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 2, ui_text(en, L"播放顺序", L"Playback Order"));
        AppendMenuW(menu, MF_STRING, 1, ui_text(en, L"音频输出", L"Audio Output"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 3, state_.amber_fullscreen ? ui_text(en, L"退出全屏\tF11", L"Exit Fullscreen\tF11") : ui_text(en, L"全屏\tF11", L"Fullscreen\tF11"));
        AppendMenuW(menu, MF_STRING, 4, ui_text(en, L"设置", L"Preferences"));
        const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
        const bool bottom_anchor = dashboard.dock_settings.y > dip_h * 0.5f;
        const POINT point = dip_to_screen(dashboard.dock_settings.x,
            bottom_anchor ? (dashboard.dock_settings.y - 4.f) : (dashboard.dock_settings.bottom() + 4.f));
        SetForegroundWindow(GetAncestor(hwnd_, GA_ROOT));
        std::weak_ptr<int> alive = lifetime_;
        const int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN |
            (bottom_anchor ? TPM_BOTTOMALIGN : TPM_TOPALIGN),
            point.x, point.y, hwnd_, nullptr);
        DestroyMenu(menu);
        if (alive.expired() || !hwnd_) return;
        PostMessageW(hwnd_, WM_NULL, 0, 0);
        if (choice == 1) invoke(Command::amber_output);
        else if (choice == 2) invoke(Command::amber_order);
        else if (choice == 3) invoke(Command::amber_fullscreen);
        else if (choice == 4) invoke(Command::amber_preferences);
        else if (choice == 5) invoke(Command::toggle_fav_now);
        else if (choice == 6) invoke(Command::amber_toggle_lyrics_panel);
        else if (choice == 7) show_popover(Command::amber_tools);
        if (alive.expired() || !hwnd_) return;
        break;
    }
    case Command::amber_preferences:
    case Command::amber_output:
        host_->execute(command, index, value, state_, hwnd_, dip_to_screen(state_.mouse_x, state_.mouse_y));
        if (alive.expired() || !hwnd_) return;
        break;
    case Command::amber_order: {
        const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
        const POINT anchor = (state_.amber_dashboard && !dashboard.dock_order.empty())
            ? dip_to_screen(dashboard.dock_order.x, dashboard.dock_order.y)
            : dip_to_screen(state_.mouse_x, state_.mouse_y);
        host_->execute(command, index, value, state_, hwnd_, anchor);
        if (alive.expired() || !hwnd_) return;
        break;
    }
    case Command::amber_order_cycle:
        host_->execute(command, index, value, state_, hwnd_, POINT{0, 0});
        break;
    case Command::amber_fullscreen:
        toggle_amber_fullscreen();
        break;
    case Command::open_native_menu: {
        state_.queue_open = false;
        state_.vol_open = false;
        POINT anchor = dip_to_screen(layout.fb_btn.x, layout.fb_btn.bottom() + 6.f);
        host_->execute(Command::open_native_menu, 0, 0.f, state_, hwnd_, anchor);
        if (alive.expired() || !hwnd_) return;
        break;
    }
    case Command::toggle_sidebar:
        if (state_.amber_dashboard) {
            if (layout.width < kAmberRailWidth) state_.drawer_open = !state_.drawer_open;
            else {
                state_.sidebar_collapsed = !state_.sidebar_collapsed;
                if (state_.reduced_motion) {
                    state_.sidebar_progress = state_.sidebar_collapsed ? 0.f : 1.f;
                    state_.sidebar_animating = false;
                } else {
                    state_.sidebar_animating = true;
                }
            }
            state_.creating_playlist = state_.renaming_playlist = false;
            host_->save_settings(state_);
        } else if (layout.width < 760.f) {
            state_.drawer_open = !state_.drawer_open;
            if (state_.drawer_open) state_.queue_open = state_.vol_open = false;
            if (state_.drawer_open) state_.creating_playlist = false;
        } else {
            state_.sidebar_collapsed = !state_.sidebar_collapsed;
            if (state_.sidebar_collapsed) state_.creating_playlist = false;
            host_->save_settings(state_);
        }
        break;
    case Command::select_playlist:
    case Command::play_playlist:
        if (state_.drawer_open) state_.drawer_open = false;
        state_.renaming_playlist = false;
        state_.favorites_view = false;
        host_->execute(command, index, value, state_, hwnd_, POINT{0, 0});
        break;
    case Command::toggle_favorites_view:
        host_->cancel_pending_navigation();
        if (state_.drawer_open) state_.drawer_open = false;
        state_.favorites_view = !state_.favorites_view;
        if (state_.favorites_view) {
            state_.cf.pos = state_.cf.target;
            state_.cf.vel = 0.0;
            state_.cf.auto_gliding = false;
        }
        state_.amber_focus_lyrics = false;
        state_.lyrics_open = false;
        state_.queue_open = false;
        state_.vol_open = false;
        state_.signal_path_open = false;
        state_.fav_scroll = 0.f;
        state_.selected_fav_index = -1;
        host_->execute(Command::toggle_favorites_view, 0, 0.f, state_, hwnd_, POINT{0, 0});
        break;
    case Command::open_new_playlist:
        dismiss_popovers(false);
        if (state_.amber_dashboard) state_.amber_focus_lyrics = false;
        if (layout.width < (state_.amber_dashboard ? kAmberRailWidth : 760.f)) {
            state_.drawer_open = true;
            state_.sidebar_collapsed = false;
        } else state_.sidebar_collapsed = false;
        state_.sidebar_animating = false;
        state_.sidebar_progress = 1.f;
        state_.renaming_playlist = false;
        state_.creating_playlist = !state_.creating_playlist;
        state_.create_playlist_text.clear();
        break;
    case Command::cancel_new_playlist:
        state_.creating_playlist = false;
        state_.create_playlist_text.clear();
        break;
    case Command::begin_rename_playlist:
        if (index < state_.playlists.size()) {
            dismiss_popovers(false);
            if (state_.amber_dashboard) state_.amber_focus_lyrics = false;
            if (layout.width < (state_.amber_dashboard ? kAmberRailWidth : 760.f)) {
                state_.drawer_open = true;
                state_.sidebar_collapsed = false;
            } else state_.sidebar_collapsed = false;
            state_.sidebar_animating = false;
            state_.sidebar_progress = 1.f;
            state_.creating_playlist = false;
            state_.renaming_playlist = true;
            state_.rename_playlist_index = index;
            state_.rename_playlist_id = state_.playlists[index].id;
            state_.rename_playlist_text = state_.playlists[index].name;
            if (state_.amber_dashboard) {
                const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
                const float top = static_cast<float>(index) * dashboard.playlist_step;
                const float lo = std::max(0.f, top + dashboard.playlist_step - dashboard.playlist_rows.h);
                state_.playlist_scroll = lo <= top ? std::clamp(state_.playlist_scroll, lo, top) : top;
            }
        }
        break;
    case Command::cancel_rename_playlist:
        state_.renaming_playlist = false;
        state_.rename_playlist_text.clear();
        state_.rename_playlist_id.clear();
        break;
    case Command::track_select:
        select_dashboard_album(state_);
        state_.select_track_row(index, false, false);
        if (GetFocus() == hwnd_ || state_.focus_command != Command::none) focus_track_row();
        break;
    case Command::detail_enqueue:
        select_dashboard_album(state_);
        host_->execute(command, index, value, state_, hwnd_, dip_to_screen(state_.mouse_x, state_.mouse_y));
        break;
    case Command::track_play:
    case Command::track_play_pause:
        if (state_.amber_dashboard) {
            select_dashboard_album(state_);
            if (!state_.track_row_selected(index)) state_.select_track_row(index, false, false);
            else state_.focused_track_index = static_cast<int>(index);
            if (GetFocus() == hwnd_ || state_.focus_command != Command::none) focus_track_row();
        }
        host_->execute(command, index, value, state_, hwnd_, dip_to_screen(state_.mouse_x, state_.mouse_y));
        break;
    case Command::queue_move_up:
    case Command::queue_move_down:
        host_->execute(command, index, 0.f, state_, hwnd_, POINT{});
        [[fallthrough]];
    case Command::queue_select:
        focus_queue_row(index);
        break;
    case Command::fav_track_select:
        state_.selected_fav_index = static_cast<int>(index);
        break;
    case Command::toggle_morph:
        host_->cancel_pending_navigation();
        state_.favorites_view = false;
        state_.depth = Depth::albums;
        state_.album_mode = state_.album_mode == AlbumMode::coverflow ? AlbumMode::grid : AlbumMode::coverflow;
        state_.hovered_wall_album = -1;
        state_.grid_scroll = 0.f;
        pause_coverflow_auto(state_, 2.6);
        host_->save_settings(state_);
        update_fluid_target(state_);
        break;
    case Command::morph_coverflow:
        host_->cancel_pending_navigation();
        state_.favorites_view = false;
        state_.depth = Depth::albums;
        state_.album_mode = AlbumMode::coverflow;
        state_.hovered_wall_album = -1;
        pause_coverflow_auto(state_, 2.6);
        host_->save_settings(state_);
        update_fluid_target(state_);
        break;
    case Command::morph_grid:
        host_->cancel_pending_navigation();
        state_.favorites_view = false;
        state_.depth = Depth::albums;
        state_.album_mode = AlbumMode::grid;
        state_.hovered_wall_album = -1;
        state_.grid_scroll = 0.f;
        host_->save_settings(state_);
        update_fluid_target(state_);
        break;
    case Command::coverflow_prev:
        host_->cancel_pending_navigation();
        if (!state_.albums.empty()) set_coverflow_target(state_, state_.cf.target - 1.0, false);
        break;
    case Command::coverflow_next:
        host_->cancel_pending_navigation();
        if (!state_.albums.empty()) set_coverflow_target(state_, state_.cf.target + 1.0, false);
        break;
    case Command::coverflow_quick_play:
        if (!state_.albums.empty()) {
            size_t ci = static_cast<size_t>(state_.cf_visual_index());
            if (ci < state_.albums.size()) {
                host_->execute(Command::grid_quick_play, ci, 0.f, state_, hwnd_, POINT{0, 0});
            }
        }
        break;
    case Command::delete_album:
        host_->cancel_pending_navigation();
        state_.vol_open = false;
        state_.queue_open = false;
        state_.search_open = false;
        if (index < state_.albums.size()) {
            host_->execute(Command::delete_album, index, 0.f, state_, hwnd_, POINT{0, 0});
            update_fluid_target(state_);
        }
        break;
    case Command::delete_track:
        host_->cancel_pending_navigation();
        state_.vol_open = false;
        state_.queue_open = false;
        state_.search_open = false;
        if (!state_.favorites_view && (state_.depth == Depth::tracks || state_.is_list_view())) {
            host_->execute(Command::delete_track, index, 0.f, state_, hwnd_, POINT{0, 0});
            update_fluid_target(state_);
        }
        break;
    case Command::undo_removal:
        if (!state_.can_undo_removal() || index != state_.removal_revision) break;
        [[fallthrough]];
    case Command::undo_playlist:
    case Command::redo_playlist:
        host_->cancel_pending_navigation();
        state_.vol_open = false;
        state_.queue_open = false;
        state_.search_open = false;
        host_->execute(command, 0, 0.f, state_, hwnd_, POINT{0, 0});
        update_fluid_target(state_);
        break;
    case Command::back_to_albums:
        if (state_.favorites_view) {
            state_.favorites_view = false;
        } else {
            back_to_albums();
        }
        break;
    case Command::step_album_prev:
        select_dashboard_album(state_);
        step_album(-1);
        break;
    case Command::step_album_next:
        select_dashboard_album(state_);
        step_album(1);
        break;
    case Command::coverflow_slot: {
        host_->cancel_pending_navigation();
        const int n = static_cast<int>(state_.albums.size());
        if (n <= 0 || index >= state_.albums.size()) break;
        double vis_delta = n >= 5 ? wrap_delta(static_cast<double>(index) - state_.cf.pos, n)
                                  : (static_cast<double>(index) - state_.cf.pos);
        if (std::abs(vis_delta) > 0.36) {
            double tgt_delta = n >= 5 ? wrap_delta(static_cast<double>(index) - state_.cf.target, n)
                                      : (static_cast<double>(index) - state_.cf.target);
            set_coverflow_target(state_, state_.cf.target + std::round(tgt_delta), false);
        } else {
            open_album(index, false);
        }
        break;
    }
    case Command::coverflow_footer:
        open_album(static_cast<size_t>(state_.cf_visual_index()), false);
        break;
    case Command::grid_card:
        open_album(index, false);
        break;
    case Command::artifact_vinyl:
        state_.artifact_mode = ArtifactMode::vinyl;
        host_->save_settings(state_);
        break;
    case Command::artifact_sleeve:
        state_.artifact_mode = ArtifactMode::sleeve;
        host_->save_settings(state_);
        break;
    case Command::detail_lyrics:
        if (const auto* alb = state_.detail_album(); alb && alb->key != state_.playback.album_key) {
            host_->execute(Command::detail_play, state_.detail_album_index, 0.f, state_, hwnd_, POINT{0, 0});
        }
        state_.lyrics_open = true;
        state_.queue_open = false;
        state_.vol_open = false;
        state_.lyrics_scroll = 0.f;
        update_fluid_target(state_);
        break;
    case Command::dock_cover:
        invoke(Command::toggle_lyrics);
        return;
    case Command::locate_playing_playlist:
        host_->cancel_pending_navigation();
        state_.favorites_view = false;
        state_.vol_open = false;
        state_.queue_open = false;
        state_.search_open = false;
        host_->execute(Command::locate_playing_playlist, 0, 0.f, state_, hwnd_, POINT{0, 0});
        reveal_playlist_row(state_.playlist_index);
        update_fluid_target(state_);
        break;
    case Command::toggle_lyrics:
        host_->cancel_pending_navigation();
        dismiss_popovers(false);
        state_.creating_playlist = false;
        state_.renaming_playlist = false;
        if (state_.amber_dashboard) {
            state_.amber_focus_lyrics = !state_.amber_focus_lyrics;
            if (state_.amber_focus_lyrics) {
                state_.cf.pos = state_.cf.target;
                state_.cf.vel = 0.0;
                state_.cf.auto_gliding = false;
            }
            if (state_.amber_focus_lyrics || state_.lyrics_visible) state_.amber_options.lyrics = true;
            state_.lyrics_scroll = 0.f;
            lyric_scroll_hold_ = 0.0;
            state_.amber_lyric_browse_until = 0.0;
        } else {
            state_.lyrics_open = !state_.lyrics_open;
            if (state_.lyrics_open) {
                state_.lyrics_scroll = 0.f;
                state_.cf.pos = state_.cf.target;
                state_.cf.vel = 0.0;
                state_.cf.auto_gliding = false;
            }
            update_fluid_target(state_);
        }
        break;
    case Command::dock_meta:
    case Command::locate_playing_track:
    case Command::locate_now_playing: {
        const size_t previous_playlist = state_.playlist_index;
        const bool was_favorites = state_.favorites_view;
        const bool was_focus_lyrics = state_.amber_focus_lyrics;
        const bool was_lyrics_open = state_.lyrics_open;
        const double prev_cf_target = state_.cf.target;
        const float prev_grid_scroll = state_.grid_scroll;
        const float prev_list_scroll = state_.list_scroll;
        const float prev_detail_scroll = state_.detail_scroll;
        const size_t prev_detail_idx = state_.detail_album_index;
        const bool has_playback = state_.playback.playing || state_.playback.paused;
        state_.favorites_view = false;
        state_.drawer_open = false;
        scroll_motion_ = {};
        host_->execute(command, 0, 0.f, state_, hwnd_, POINT{0, 0});
        if (command == Command::dock_meta || command == Command::locate_now_playing || state_.playlist_index != previous_playlist)
            reveal_playlist_row(state_.playlist_index);
        if (has_playback && !state_.reduced_motion &&
            (command == Command::locate_now_playing || command == Command::locate_playing_track)) {
            const bool same_pl = (state_.playlist_index == previous_playlist) && !was_favorites && !was_focus_lyrics && !was_lyrics_open;
            bool already_here = false;
            if (same_pl) {
                if (state_.depth == Depth::tracks) {
                    already_here = (state_.detail_album_index == prev_detail_idx) &&
                        std::abs(state_.detail_scroll - prev_detail_scroll) < 4.f;
                } else if (state_.album_mode == AlbumMode::grid) {
                    already_here = std::abs(state_.grid_scroll - prev_grid_scroll) < 4.f;
                } else if (state_.album_mode == AlbumMode::list) {
                    already_here = std::abs(state_.list_scroll - prev_list_scroll) < 4.f;
                } else {
                    already_here = std::abs(state_.cf.target - prev_cf_target) < 0.05;
                }
            }
            state_.locate_pulse_already_here = already_here;
            state_.locate_pulse_until = state_.visual_time + 0.72;
        }
        update_fluid_target(state_);
        break;
    }
    case Command::toggle_queue:
        if (state_.queue_open) dismiss_popovers();
        else show_popover(command);
        break;
    case Command::toggle_vol_pop:
        if (state_.vol_open) dismiss_popovers();
        else show_popover(command);
        break;
    case Command::cycle_theme:
        if (state_.amber_options.theme == AmberTheme::panel || state_.amber_options.theme == AmberTheme::system) {
            state_.amber_options.theme = resolve_theme_palette(state_).light ? AmberTheme::dark : AmberTheme::light;
        } else {
            state_.amber_options.theme = state_.amber_options.theme == AmberTheme::light
                ? AmberTheme::dark : AmberTheme::light;
        }
        state_.amber_options_mask |= 1u;
        state_.theme = state_.amber_options.theme == AmberTheme::light ? ThemeId::silver_fog : ThemeId::graphite_silver;
        update_fluid_target(state_);
        host_->save_settings(state_);
        dwm_synced_ = false;
        if (hwnd_) SetTimer(hwnd_, kDwmSyncTimerId, 110, nullptr);
        break;
    case Command::toggle_density: {
        const auto previous = state_.amber_dashboard ? compute_layout(dip_w, dip_h, state_) : layout;
        size_t grid_anchor = static_cast<size_t>(std::max(0.f, std::floor(state_.grid_scroll /
            (previous.grid_card_w * .8f + 48.f + previous.grid_gap_y)))) * previous.grid_cols;
        state_.density = state_.density == LayoutDensity::comfortable ? LayoutDensity::compact : LayoutDensity::comfortable;
        auto next = compute_layout(dip_w, dip_h, state_);
        state_.playlist_scroll *= next.rows.playlist / previous.rows.playlist;
        state_.fav_scroll *= next.rows.favorite / previous.rows.favorite;
        state_.queue_scroll *= next.rows.queue / previous.rows.queue;
        state_.grid_scroll = static_cast<float>(grid_anchor / next.grid_cols) * (next.grid_card_w * .8f + 48.f + next.grid_gap_y);
        state_.playlist_scroll = std::clamp(state_.playlist_scroll, 0.f, compute_playlist_max_scroll(state_, next));
        state_.grid_scroll = std::clamp(state_.grid_scroll, 0.f, compute_grid_max_scroll(state_, next));
        bool favorites = state_.favorites_view;
        state_.favorites_view = false;
        reflow_detail_scroll(state_, viewport);
        state_.favorites_view = true;
        state_.fav_scroll = std::clamp(state_.fav_scroll, 0.f, compute_detail_max_scroll(state_, next));
        state_.favorites_view = favorites;
        state_.queue_scroll = std::clamp(state_.queue_scroll, 0.f, compute_queue_max_scroll(state_, next));
        host_->save_settings(state_);
        host_->save_browse(state_);
        break;
    }
    case Command::close_popovers:
        dismiss_popovers();
        break;
    case Command::toggle_lyric_trans:
        state_.amber_options.translated_lyrics = state_.show_lyric_trans = !state_.show_lyric_trans;
        host_->save_settings(state_);
        state_.show_notice(state_.show_lyric_trans
            ? ui_text(state_, L"已显示双语译文", L"Translations shown")
            : ui_text(state_, L"已隐藏双语译文", L"Translations hidden"), 1.6);
        break;
    case Command::toggle_lyric_romaji:
        state_.amber_options.romaji_lyrics = state_.show_lyric_romaji = !state_.show_lyric_romaji;
        host_->save_settings(state_);
        state_.show_notice(state_.show_lyric_romaji
            ? ui_text(state_, L"已显示罗马音", L"Romaji shown")
            : ui_text(state_, L"已隐藏罗马音", L"Romaji hidden"), 1.6);
        break;
    case Command::lyric_font_larger:
        if (state_.amber_focus_lyrics) state_.focus_lyric_font_size = std::min(60.f, state_.focus_lyric_font_size + 2.f);
        else state_.lyric_font_size = std::min(52.f, state_.lyric_font_size + 2.f);
        host_->save_settings(state_);
        break;
    case Command::lyric_font_smaller:
        if (state_.amber_focus_lyrics) state_.focus_lyric_font_size = std::max(24.f, state_.focus_lyric_font_size - 2.f);
        else state_.lyric_font_size = std::max(22.f, state_.lyric_font_size - 2.f);
        host_->save_settings(state_);
        break;
    case Command::sort_playlist: {
        if (index > static_cast<size_t>(SortMode::shuffle)) break;
        const auto mode = static_cast<SortMode>(index);
        bool desc = false;
        if (mode == SortMode::shuffle) {
            desc = false;
        } else if (value > 0.5f) {
            desc = false;
        } else if (value < -0.5f) {
            desc = true;
        } else if (state_.active_sort_mode == static_cast<int>(index)) {
            desc = !state_.active_sort_desc;
        } else {
            desc = (default_sort_direction(mode) == SortDirection::descending);
        }
        state_.active_sort_mode = static_cast<int>(index);
        state_.active_sort_desc = desc;
        state_.grid_scroll = 0.f;
        host_->execute(command, index, desc ? -1.f : 1.f, state_, hwnd_, POINT{0, 0});
        if (alive.expired() || !hwnd_) return;
        if (state_.active_sort_mode == static_cast<int>(index) && !state_.albums.empty()) {
            const bool en = is_english_ui(state_);
            switch (mode) {
            case SortMode::title: state_.show_notice(desc ? ui_text(en, L"已按名称倒序排序", L"Sorted by album Z-A") : ui_text(en, L"已按名称正序排序", L"Sorted by album A-Z"), 1.6); break;
            case SortMode::artist: state_.show_notice(desc ? ui_text(en, L"已按艺人倒序排序", L"Sorted by artist Z-A") : ui_text(en, L"已按艺人正序排序", L"Sorted by artist A-Z"), 1.6); break;
            case SortMode::year: state_.show_notice(desc ? ui_text(en, L"已按年份倒序排序", L"Sorted by year newest") : ui_text(en, L"已按年份正序排序", L"Sorted by year oldest"), 1.6); break;
            case SortMode::shuffle: state_.show_notice(ui_text(en, L"已随机排序", L"Shuffled playlist"), 1.6); break;
            }
        }
        break;
    }
    case Command::list_header_sort: {
        if (index >= kTrackSortCount || index == 4) break;
        const bool default_desc = (index == 3 || index == 5 || index == 7 || index == 8 || index == 9 || index == 13);
        const bool next_desc = (state_.active_sort_mode == static_cast<int>(index))
            ? !state_.active_sort_desc
            : default_desc;
        invoke(Command::sort_tracks, index, next_desc ? -1.f : 1.f);
        break;
    }
    case Command::sort_tracks: {
        if (index >= kTrackSortCount) break;
        const bool desc = (index != 4) && (value < -0.5f);
        state_.active_sort_mode = static_cast<int>(index);
        state_.active_sort_desc = desc;
        state_.list_scroll = 0.f;
        host_->execute(command, index, desc ? -1.f : 1.f, state_, hwnd_, POINT{0, 0});
        if (alive.expired() || !hwnd_) return;
        if (state_.active_sort_mode == static_cast<int>(index) && !state_.albums.empty()) {
            const bool en = is_english_ui(state_);
            switch (index) {
            case 0: state_.show_notice(desc ? ui_text(en, L"已按曲名倒序排序", L"Sorted by title Z-A") : ui_text(en, L"已按曲名正序排序", L"Sorted by title A-Z"), 1.6); break;
            case 1: state_.show_notice(desc ? ui_text(en, L"已按艺人倒序排序", L"Sorted by artist Z-A") : ui_text(en, L"已按艺人正序排序", L"Sorted by artist A-Z"), 1.6); break;
            case 2: state_.show_notice(desc ? ui_text(en, L"已按专辑倒序排序", L"Sorted by album Z-A") : ui_text(en, L"已按专辑正序排序", L"Sorted by album A-Z"), 1.6); break;
            case 3: state_.show_notice(desc ? ui_text(en, L"已按时长降序排序", L"Sorted by duration longest") : ui_text(en, L"已按时长升序排序", L"Sorted by duration shortest"), 1.6); break;
            case 4: state_.show_notice(ui_text(en, L"已随机排序", L"Shuffled tracks"), 1.6); break;
            case 5: state_.show_notice(desc ? ui_text(en, L"已按年份降序排序", L"Sorted by year newest") : ui_text(en, L"已按年份升序排序", L"Sorted by year oldest"), 1.6); break;
            case 6: state_.show_notice(desc ? ui_text(en, L"已按格式倒序排序", L"Sorted by format Z-A") : ui_text(en, L"已按格式正序排序", L"Sorted by format A-Z"), 1.6); break;
            case 7: state_.show_notice(desc ? ui_text(en, L"已按规格从高到低排序", L"Sorted by spec highest") : ui_text(en, L"已按规格从低到高排序", L"Sorted by spec lowest"), 1.6); break;
            case 8: state_.show_notice(desc ? ui_text(en, L"已按码率从高到低排序", L"Sorted by bitrate highest") : ui_text(en, L"已按码率从低到高排序", L"Sorted by bitrate lowest"), 1.6); break;
            case 9: state_.show_notice(desc ? ui_text(en, L"已按大小从大到小排序", L"Sorted by size largest") : ui_text(en, L"已按大小从小到大排序", L"Sorted by size smallest"), 1.6); break;
            case 10: state_.show_notice(desc ? ui_text(en, L"已按流派倒序排序", L"Sorted by genre Z-A") : ui_text(en, L"已按流派正序排序", L"Sorted by genre A-Z"), 1.6); break;
            case 11: state_.show_notice(desc ? ui_text(en, L"已按作曲倒序排序", L"Sorted by composer Z-A") : ui_text(en, L"已按作曲正序排序", L"Sorted by composer A-Z"), 1.6); break;
            case 12: state_.show_notice(desc ? ui_text(en, L"已按音轨倒序排序", L"Sorted by track desc") : ui_text(en, L"已按音轨正序排序", L"Sorted by track asc"), 1.6); break;
            case 13: state_.show_notice(desc ? ui_text(en, L"已按喜爱优先排序", L"Sorted by favorites first") : ui_text(en, L"已按非喜爱优先排序", L"Sorted by unfavorited first"), 1.6); break;
            }
        }
        break;
    }
    default: {
        host_->execute(command, index, value, state_, hwnd_, dip_to_screen(state_.mouse_x, state_.mouse_y));
        if (alive.expired() || !hwnd_) return;
        break;
    }
    }
    if (alive.expired() || !hwnd_) return;
    if (state_.depth == Depth::tracks) reflow_detail_scroll(state_, panel_client_bounds(hwnd_));
    update_playlist_editor();
    update_search_editor();
    invalidate();
}

void NativeView::update_scrubber(float x, bool commit) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float width = (rc.right - rc.left) * 96.f / dpi();
    const float height = (rc.bottom - rc.top) * 96.f / dpi();
    const Rect scrubber = state_.amber_dashboard
        ? compute_amber_layout(width, height, state_).scrubber
        : compute_layout(width, height, state_).scrubber;
    float ratio = std::clamp((x - scrubber.x) / std::max(1.f, scrubber.w), 0.f, 1.f);
    state_.scrub_hover_ratio = ratio;
    if (commit) {
        host_->execute(Command::seek_ratio, 0, ratio, state_, hwnd_, POINT{0, 0});
    }
}

void NativeView::update_volume_drag(float y) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float width = (rc.right - rc.left) * 96.f / dpi();
    const float height = (rc.bottom - rc.top) * 96.f / dpi();
    float vol = 0.f;
    if (state_.amber_dashboard) {
        const auto dashboard = compute_amber_layout(width, height, state_);
        const Rect slider = dashboard.dock_volume_slider;
        vol = std::clamp((slider.bottom() - y) / std::max(1.f, slider.h), 0.f, 1.f);
    } else {
        const Rect slider = compute_layout(width, height, state_).vol_slider;
        vol = std::clamp((slider.bottom() - y) / std::max(1.f, slider.h), 0.f, 1.f);
    }
    host_->execute(Command::set_volume, 0, vol, state_, hwnd_, POINT{0, 0});
}

void NativeView::update_scrollbar_drag(float y) {
    if (state_.active_scrollbar == ScrollTarget::none) return;
    if (state_.amber_dashboard && (state_.active_scrollbar == ScrollTarget::playlist ||
        state_.active_scrollbar == ScrollTarget::detail)) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const auto dashboard = compute_amber_layout(rc.right * 96.f / dpi(), rc.bottom * 96.f / dpi(), state_);
        const bool library = state_.active_scrollbar == ScrollTarget::playlist;
        if (!library && !state_.favorites_view && !state_.is_list_view()) select_dashboard_album(state_);
        const Rect viewport = library ? dashboard.playlist_rows : dashboard.track_rows;
        const Rect track = library ? dashboard.playlist_scrollbar : dashboard.track_scrollbar;
        const float maximum = library ? std::max(0.f, state_.playlists.size() * dashboard.playlist_step - viewport.h)
                                      : compute_detail_max_scroll(state_, dashboard);
        float& scroll = library ? state_.playlist_scroll
            : (state_.favorites_view ? state_.fav_scroll
            : (state_.is_list_view() ? state_.list_scroll : state_.detail_scroll));
        const Rect thumb = compute_scrollbar_thumb(track, scroll, maximum, viewport.h);
        if (thumb.empty()) return;
        const float top = scrollbar_drag_offset_ >= 0.f ? y - scrollbar_drag_offset_ : y - thumb.h * .5f;
        scroll = std::clamp((top - track.y) / std::max(1.f, track.h - thumb.h), 0.f, 1.f) * maximum;
        return;
    }
    if (state_.amber_dashboard && state_.active_scrollbar == ScrollTarget::queue) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const auto dashboard = compute_amber_layout((rc.right - rc.left) * 96.f / dpi(),
                                                    (rc.bottom - rc.top) * 96.f / dpi(), state_);
        const float maximum = std::max(0.f, static_cast<float>(state_.queue.size()) * dashboard.queue_step - dashboard.queue_rows.h + 12.f);
        if (maximum <= 1.f) return;
        const Rect track = dashboard.queue_scrollbar;
        const Rect thumb = compute_scrollbar_thumb(track, state_.queue_scroll, maximum, dashboard.queue_rows.h);
        if (thumb.empty()) return;
        const float top = scrollbar_drag_offset_ >= 0.f ? y - scrollbar_drag_offset_ : y - thumb.h * .5f;
        state_.queue_scroll = std::clamp((top - track.y) / std::max(1.f, track.h - thumb.h), 0.f, 1.f) * maximum;
        return;
    }
    if (state_.amber_dashboard && amber_overview_scroll_drag_ &&
        state_.active_scrollbar == ScrollTarget::grid) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const auto dashboard = compute_amber_layout((rc.right - rc.left) * 96.f / dpi(),
                                                    (rc.bottom - rc.top) * 96.f / dpi(), state_);
        const Rect track = !dashboard.overview_scrollbar.empty()
            ? dashboard.overview_scrollbar
            : Rect{dashboard.overview.right() - 5.f, dashboard.overview.y + 8.f,
                   3.5f, std::max(0.f, dashboard.overview.h - 14.f)};
        const float maximum = amber_overview_max_scroll(dashboard, state_.albums.size());
        if (maximum <= 1.f) return;
        const Rect thumb = compute_scrollbar_thumb(track, state_.grid_scroll, maximum, dashboard.overview.h);
        const float travel = std::max(1.f, track.h - thumb.h);
        const float top = scrollbar_drag_offset_ >= 0.f ? y - scrollbar_drag_offset_ : y - thumb.h * .5f;
        state_.grid_scroll = std::clamp((top - track.y) / travel, 0.f, 1.f) * maximum;
        if (state_.albums.size() >= 12) state_.wall_scroll_indicator_until = state_.visual_time + 1.15;
        return;
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    Layout layout = compute_layout((rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);

    Rect track{};
    float max_s = 0.f;
    float view_h = 0.f;
    float* scroll_ptr = nullptr;
    switch (state_.active_scrollbar) {
    case ScrollTarget::playlist:
        track = layout.pl_scrollbar;
        max_s = compute_playlist_max_scroll(state_, layout);
        view_h = layout.pl_list.h;
        scroll_ptr = &state_.playlist_scroll;
        break;
    case ScrollTarget::grid:
        track = layout.grid_scrollbar;
        max_s = compute_grid_max_scroll(state_, layout);
        view_h = layout.main_stage.h;
        scroll_ptr = &state_.grid_scroll;
        break;
    case ScrollTarget::detail:
        track = state_.favorites_view ? layout.favorite_scrollbar : layout.detail_scrollbar;
        max_s = compute_detail_max_scroll(state_, layout);
        view_h = state_.favorites_view ? layout.favorite_list.h : layout.detail_tracks.h;
        scroll_ptr = state_.favorites_view ? &state_.fav_scroll : &state_.detail_scroll;
        break;
    case ScrollTarget::queue:
        track = layout.queue_scrollbar;
        max_s = compute_queue_max_scroll(state_, layout);
        view_h = layout.queue_list.h;
        scroll_ptr = &state_.queue_scroll;
        break;
    default:
        return;
    }
    if (!scroll_ptr || max_s <= 1.f || track.h <= 1.f) return;
    Rect cur_thumb = compute_scrollbar_thumb(track, *scroll_ptr, max_s, view_h);
    float travel = std::max(1.f, track.h - cur_thumb.h);
    float target_top = scrollbar_drag_offset_ >= 0.f ? (y - scrollbar_drag_offset_) : (y - cur_thumb.h * 0.5f);
    float ratio = std::clamp((target_top - track.y) / travel, 0.f, 1.f);
    *scroll_ptr = ratio * max_s;
}

void NativeView::update_album_drag_target(float x, float y) {
    state_.drag_album_x = x;
    state_.drag_album_y = y;
    if (album_drag_moved_ && state_.drag_album_index < 0 && !album_drag_key_.empty()) {
        const auto it = std::find_if(state_.albums.begin(), state_.albums.end(),
            [&](const Album& a) { return a.key == album_drag_key_; });
        if (it == state_.albums.end()) {
            cancel_album_drag();
            return;
        }
        state_.drag_album_index = static_cast<int>(it - state_.albums.begin());
        album_drag_index_ = static_cast<size_t>(state_.drag_album_index);
    }
    int next_target = -1;
    if (state_.amber_dashboard && !state_.favorites_view &&
        state_.depth == Depth::albums && state_.album_mode == AlbumMode::grid &&
        !state_.albums.empty() && hwnd_) {
        const Rect bounds = panel_client_bounds(hwnd_);
        const auto dashboard = compute_amber_layout(bounds.w, bounds.h, state_);
        const Rect view = dashboard.overview;
        if (!view.empty()) {
            const int cols = std::max(1, dashboard.overview_columns);
            const float card_w = dashboard.overview_step;
            const float gap = dashboard.overview_gap;
            const float row_h = amber_overview_row_height(dashboard);
            const float max_scroll = amber_overview_max_scroll(dashboard, state_.albums.size());
            const float scroll = std::clamp(state_.grid_scroll, 0.f, max_scroll);
            const int total = static_cast<int>(state_.albums.size());
            const int total_rows = (total + cols - 1) / cols;
            const int row = std::clamp(
                static_cast<int>(std::floor((y - (view.y + 4.f) + scroll) / std::max(1.f, row_h))),
                0, std::max(0, total_rows - 1));
            const float col_step = std::max(1.f, card_w + gap);
            const int col = std::clamp(
                static_cast<int>(std::floor((x - view.x + gap * .5f) / col_step)),
                0, cols - 1);
            next_target = std::clamp(row * cols + col, 0, total - 1);
        }
    }
    state_.drag_album_insert = next_target;
}

void NativeView::cancel_album_drag() {
    if (!album_drag_armed_ && state_.drag_album_index < 0) return;
    const bool had_capture = hwnd_ && GetCapture() == hwnd_;
    album_drag_armed_ = false;
    album_drag_moved_ = false;
    state_.drag_album_index = -1;
    state_.drag_album_insert = -1;
    state_.press_command = Command::none;
    if (had_capture) ReleaseCapture();
    invalidate();
}

void NativeView::on_mouse_move(float x, float y) {
    state_.mouse_x = x;
    state_.mouse_y = y;
    state_.last_mouse_move_time = state_.visual_time;

    if (!tracking_mouse_ && hwnd_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        tracking_mouse_ = true;
    }

    if (state_.active_scrollbar != ScrollTarget::none) {
        update_scrollbar_drag(y);
        invalidate();
        return;
    }
    if (state_.scrubbing) {
        update_scrubber(x, false);
        invalidate();
        return;
    }
    if (state_.vol_dragging) {
        update_volume_drag(y);
        invalidate();
        return;
    }
    if (queue_drag_armed_) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const float dip_w = (rc.right - rc.left) * 96.f / dpi();
        const float dip_h = (rc.bottom - rc.top) * 96.f / dpi();
        Rect list_rect;
        float row_step = 52.f;
        if (state_.amber_dashboard) {
            const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
            list_rect = dashboard.queue_rows;
            row_step = dashboard.queue_step;
        } else {
            const Layout layout = compute_layout(dip_w, dip_h, state_);
            list_rect = layout.queue_list;
            row_step = layout.rows.queue;
        }
        if (std::abs(y - queue_drag_start_y_) >= 6.f) {
            queue_drag_moved_ = true;
            state_.drag_queue_entry = queue_drag_entry_;
        }
        if (queue_drag_moved_ && row_step > 0.f) {
            const float max_scroll = std::max(0.f, static_cast<float>(state_.queue.size()) * row_step - list_rect.h + 12.f);
            if (!list_rect.empty() && max_scroll > 0.f) {
                if (y < list_rect.y + 20.f) state_.queue_scroll = std::max(0.f, state_.queue_scroll - 14.f);
                else if (y > list_rect.bottom() - 20.f) state_.queue_scroll = std::min(max_scroll, state_.queue_scroll + 14.f);
            }
            const float rel_y = y - list_rect.y + state_.queue_scroll + row_step * .5f;
            state_.drag_queue_insert = std::clamp(static_cast<int>(std::floor(rel_y / row_step)),
                                                  0, static_cast<int>(state_.queue.size()));
            invalidate();
        }
        return;
    }
    if (album_drag_armed_) {
        const float dx = x - album_drag_start_x_;
        const float dy = y - album_drag_start_y_;
        if (!album_drag_moved_ && (dx * dx + dy * dy) >= 36.f) {
            album_drag_moved_ = true;
            state_.drag_album_index = static_cast<int>(album_drag_index_);
            state_.press_command = Command::none;
            if (GetCapture() != hwnd_) SetCapture(hwnd_);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        }
        if (album_drag_moved_) {
            update_album_drag_target(x, y);
            invalidate();
            return;
        }
    }
    if (track_drag_armed_) {
        const float dx = x - track_drag_start_x_;
        const float dy = y - track_drag_start_y_;
        if (!track_drag_moved_ && (dx * dx + dy * dy) >= 64.f) {
            track_drag_moved_ = true;
            state_.drag_track_row = static_cast<int>(track_drag_row_);
            state_.press_command = Command::none;
            if (GetCapture() != hwnd_) SetCapture(hwnd_);
        }
        if (track_drag_moved_) {
            if (state_.catalog_revision != track_drag_revision_) {
                track_drag_armed_ = track_drag_moved_ = false;
                state_.drag_track_row = -1;
                state_.drag_track_playlist = -1;
                state_.drag_track_insert = -1;
                if (GetCapture() == hwnd_) ReleaseCapture();
                invalidate();
                return;
            }
            int next_pl = -1;
            int next_ins = -1;
            if (const Hit* h = hit_test(x, y); h && h->command == Command::select_playlist &&
                h->index < state_.playlists.size() && h->index != state_.playlist_index) {
                next_pl = static_cast<int>(h->index);
            } else if (state_.amber_dashboard && !state_.favorites_view && (state_.depth == Depth::tracks || state_.is_list_view())) {
                const Rect bounds = panel_client_bounds(hwnd_);
                const auto dashboard = compute_amber_layout(bounds.w, bounds.h, state_);
                if (state_.is_list_view()) {
                    const size_t flat_n = flat_playlist_tracks(state_).size();
                    if (flat_n > 0 && dashboard.track_rows.contains(x, y)) {
                        const float prev_scroll = state_.list_scroll;
                        const float max_scroll = compute_detail_max_scroll(state_, dashboard);
                        if (max_scroll > 0.f) {
                            if (y < dashboard.track_rows.y + 20.f) state_.list_scroll = std::max(0.f, state_.list_scroll - 14.f);
                            else if (y > dashboard.track_rows.bottom() - 20.f) state_.list_scroll = std::min(max_scroll, state_.list_scroll + 14.f);
                        }
                        const float rel_y = y - dashboard.track_rows.y + state_.list_scroll + dashboard.track_step * .5f;
                        next_ins = std::clamp(static_cast<int>(std::floor(rel_y / std::max(1.f, dashboard.track_step))), 0, static_cast<int>(flat_n));
                        if (state_.list_scroll != prev_scroll) invalidate();
                    }
                } else if (const auto* album = state_.detail_album(); album && !album->tracks.empty() &&
                    dashboard.track_rows.contains(x, y)) {
                    const auto& tlayout = amber_detail_track_layout(*album, dashboard.track_step);
                    const float prev_scroll = state_.detail_scroll;
                    const float max_scroll = compute_detail_max_scroll(state_, dashboard);
                    if (max_scroll > 0.f) {
                        if (y < dashboard.track_rows.y + 20.f) state_.detail_scroll = std::max(0.f, state_.detail_scroll - 14.f);
                        else if (y > dashboard.track_rows.bottom() - 20.f) state_.detail_scroll = std::min(max_scroll, state_.detail_scroll + 14.f);
                    }
                    const float rel_y = y - dashboard.track_rows.y + state_.detail_scroll;
                    const float half_step = dashboard.track_step * .5f;
                    const auto it = std::upper_bound(tlayout.offsets.begin(),
                        tlayout.offsets.begin() + static_cast<std::ptrdiff_t>(album->tracks.size()),
                        rel_y - half_step);
                    next_ins = static_cast<int>(it - tlayout.offsets.begin());
                    if (state_.detail_scroll != prev_scroll) invalidate();
                }
            }
            if (state_.drag_track_playlist != next_pl || state_.drag_track_insert != next_ins) {
                state_.drag_track_playlist = next_pl;
                state_.drag_track_insert = next_ins;
                invalidate();
            }
            return;
        }
    }
    if (pl_drag_armed_) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const float dip_w = (rc.right - rc.left) * 96.f / dpi();
        const float dip_h = (rc.bottom - rc.top) * 96.f / dpi();
        Rect list_rect;
        float row_step = 40.f;
        if (state_.amber_dashboard) {
            const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
            list_rect = dashboard.playlist_rows;
            row_step = dashboard.playlist_step;
        } else {
            const Layout layout = compute_layout(dip_w, dip_h, state_);
            list_rect = layout.pl_list;
            row_step = layout.rows.playlist;
        }
        if (std::abs(y - pl_drag_start_y_) >= 6.f) {
            pl_drag_moved_ = true;
            state_.drag_pl_index = static_cast<int>(pl_drag_index_);
        }
        if (pl_drag_moved_ && row_step > 0.f) {
            const float max_scroll = std::max(0.f, static_cast<float>(state_.playlists.size()) * row_step - list_rect.h);
            if (!list_rect.empty() && max_scroll > 0.f) {
                if (y < list_rect.y + 22.f) {
                    state_.playlist_scroll = std::max(0.f, state_.playlist_scroll - 14.f);
                } else if (y > list_rect.bottom() - 22.f) {
                    state_.playlist_scroll = std::min(max_scroll, state_.playlist_scroll + 14.f);
                }
            }
            const float rel_y = y - list_rect.y + state_.playlist_scroll + row_step * .5f;
            const int ins = static_cast<int>(std::floor(rel_y / row_step));
            state_.drag_pl_insert = std::clamp(ins, 0, static_cast<int>(state_.playlists.size()));
            invalidate();
        }
        return;
    }
    if (cf_drag_armed_) {
        float dx = x - cf_drag_start_x_;
        if (std::abs(dx) > 8.f) {
            cf_drag_moved_ = true;
            state_.cf.dragging = true;
        }
        if (cf_drag_moved_) {
            const int n = static_cast<int>(state_.albums.size());
            double sensitivity = 220.0;
            if (state_.amber_dashboard) {
                RECT rc{};
                GetClientRect(hwnd_, &rc);
                const auto dashboard = compute_amber_layout((rc.right - rc.left) * 96.f / dpi(),
                                                            (rc.bottom - rc.top) * 96.f / dpi(), state_);
                sensitivity = amber_gallery_size(dashboard) * .8f;
            }
            if (n <= 1) return;
            double next_pos = cf_drag_start_pos_ - dx / std::max(80.0, sensitivity);
            if (n < 5) next_pos = std::clamp(next_pos, -0.25, std::max(0.0, double(n) - 0.75));
            state_.cf.vel = (next_pos - state_.cf.pos) * 14.0;
            state_.cf.pos = next_pos;
            state_.cf.target = n < 5 ? std::clamp(std::round(state_.cf.pos), 0.0, std::max(0.0, double(n - 1)))
                                     : std::round(state_.cf.pos);
            ++state_.user_browse_revision;
            update_fluid_target(state_);
            invalidate();
        }
        return;
    }

    const Command prev_cmd = state_.hover_command;
    const size_t prev_idx = state_.hover_index;
    const float prev_scrub = state_.scrub_hover_ratio;
    const int prev_wall = state_.hovered_wall_album;
    const bool prev_cf_hover = state_.cf.hovering;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float dip_w = (rc.right - rc.left) * 96.f / dpi();
    const float dip_h = (rc.bottom - rc.top) * 96.f / dpi();

    Rect carousel{};
    Rect scrubber{};
    Rect legacy_cf_center{};
    if (state_.amber_dashboard) {
        const auto dashboard = compute_amber_layout(dip_w, dip_h, state_);
        carousel = dashboard.cover_stage;
        scrubber = dashboard.scrubber;
    } else {
        const Layout layout = compute_layout(dip_w, dip_h, state_);
        carousel = layout.cf_stage;
        scrubber = layout.scrubber;
        legacy_cf_center = layout.cf_center_card;
    }
    state_.cf.hovering = (!state_.amber_focus_lyrics && state_.depth == Depth::albums && state_.album_mode == AlbumMode::coverflow &&
                          !state_.lyrics_open && carousel.contains(x, y));
    if (state_.cf.hovering) {
        pause_coverflow_auto(state_, 3.5);
    }

    if (scrubber.contains(x, y)) {
        state_.scrub_hover_ratio = std::clamp((x - scrubber.x) / std::max(1.f, scrubber.w), 0.f, 1.f);
    } else {
        state_.scrub_hover_ratio = -1.f;
    }

    const Hit* hit = hit_test(x, y);
    Command next_cmd = hit ? hit->command : Command::none;
    size_t next_idx = hit ? hit->index : 0;
    if (next_cmd != state_.hover_command || next_idx != state_.hover_index) {
        state_.hover_dwell = 0.0;
    }
    state_.hover_command = next_cmd;
    state_.hover_index = next_idx;
    state_.hover_rect = hit ? hit->rect : Rect{};

    // Legacy CoverFlow center hover tilt & specular gloss (unused in Amber dashboard)
    if (!state_.amber_dashboard && state_.depth == Depth::albums && state_.album_mode == AlbumMode::coverflow &&
        !state_.lyrics_open && legacy_cf_center.contains(x, y)) {
        float nx = (x - legacy_cf_center.x) / std::max(1.f, legacy_cf_center.w);
        float ny = (y - legacy_cf_center.y) / std::max(1.f, legacy_cf_center.h);
        state_.cf.tilt_y = (nx - 0.5f) * 9.f;
        state_.cf.tilt_x = (0.5f - ny) * 7.f;
        state_.cf.gloss_x = nx;
        state_.cf.gloss_y = ny;
    } else {
        state_.cf.tilt_x = 0.f;
        state_.cf.tilt_y = 0.f;
    }

    // Album Wall hover dominant-color fluid breathing
    int next_wall = -1;
    if (state_.depth == Depth::albums && state_.album_mode == AlbumMode::grid && !state_.lyrics_open) {
        if (hit && (hit->command == Command::grid_card || hit->command == Command::grid_quick_play)) {
            next_wall = static_cast<int>(hit->index);
        }
    }
    if (next_wall != state_.hovered_wall_album) {
        state_.hovered_wall_album = next_wall;
        update_fluid_target(state_);
    }

    if (!state_.amber_dashboard) {
        invalidate();
    } else {
        const bool scrub_changed = (next_cmd == Command::seek_ratio || prev_cmd == Command::seek_ratio) &&
                                   std::abs(state_.scrub_hover_ratio - prev_scrub) > 0.001f;
        if (next_cmd != prev_cmd || next_idx != prev_idx || next_wall != prev_wall ||
            state_.cf.hovering != prev_cf_hover || scrub_changed) {
            invalidate();
        }
    }
}

void NativeView::on_lbutton_down(float x, float y, WPARAM keys) {
    ignore_browse_double_click_ = false;
    state_.focus_command = Command::none;
    state_.keyboard_focus_visible = false;
    state_.press_command = Command::none;
    scroll_motion_ = {};
    SetFocus(hwnd_);
    const Hit* hit = hit_test(x, y);
    last_queue_press_ = hit && is_queue_row(hit->command) ? hit->index : 0;

    std::weak_ptr<int> alive = lifetime_;
    const bool had_inline_edit = state_.renaming_playlist || state_.creating_playlist;
    const bool closed_rename = state_.renaming_playlist && (!hit || (hit->command != Command::commit_rename_playlist &&
        hit->command != Command::cancel_rename_playlist));
    if (closed_rename) invoke(Command::commit_rename_playlist);
    if (alive.expired() || !hwnd_) return;
    const bool closed_create = state_.creating_playlist && (!hit || (hit->command != Command::commit_new_playlist &&
        hit->command != Command::cancel_new_playlist && hit->command != Command::open_new_playlist &&
        hit->command != Command::scroll_playlist));
    if (closed_create)
        invoke(state_.create_playlist_text.empty() ? Command::cancel_new_playlist : Command::commit_new_playlist);
    if (alive.expired() || !hwnd_) return;
    if (had_inline_edit && (closed_rename || closed_create)) {
        // Re-query hit after synchronous invoke() so we never dereference a stale/dangling Hit*,
        // and avoid activating a shifted playlist row when collapsing the inline create box.
        hit = hit_test(x, y);
        if (closed_create && hit && hit->command == Command::select_playlist) return;
    }

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float click_w = (rc.right - rc.left) * 96.f / dpi();
    const float click_h = (rc.bottom - rc.top) * 96.f / dpi();
    Layout layout = state_.amber_dashboard ? Layout{.width = std::max(320.f, click_w), .height = std::max(280.f, click_h)} : compute_layout(click_w, click_h, state_);

    // Dismiss drawer when clicking outside drawer_box in narrow mode
    if (!state_.amber_dashboard && state_.drawer_open && !layout.drawer_box.contains(x, y)) {
        state_.drawer_open = false;
        state_.creating_playlist = false;
        invalidate();
        return;
    }

    // Dismiss popovers when clicking outside them
    if (state_.queue_open || state_.vol_open || state_.signal_path_open) {
        bool inside_pop = hit && (hit->z >= 90 || hit->command == Command::toggle_queue ||
                                  hit->command == Command::toggle_vol_pop || hit->command == Command::toggle_signal_path);
        if (!inside_pop) {
            dismiss_popovers();
            if (state_.amber_dashboard) {
                invalidate();
                const auto dashboard = compute_amber_layout(rc.right * 96.f / dpi(), rc.bottom * 96.f / dpi(), state_);
                if (!dashboard.dock.contains(x, y) && !dashboard.utility_panel.contains(x, y)) {
                    ignore_browse_double_click_ = true;
                    return;
                }
            }
        }
    }

    if (state_.amber_dashboard && hit && (hit->command == Command::scroll_playlist || hit->command == Command::scroll_detail)) {
        const auto dashboard = compute_amber_layout(rc.right * 96.f / dpi(), rc.bottom * 96.f / dpi(), state_);
        const bool library = hit->command == Command::scroll_playlist;
        if (!library && !state_.favorites_view && !state_.is_list_view()) select_dashboard_album(state_);
        const Rect viewport = library ? dashboard.playlist_rows : dashboard.track_rows;
        const Rect track = library ? dashboard.playlist_scrollbar : dashboard.track_scrollbar;
        const float scroll = library ? state_.playlist_scroll
            : (state_.favorites_view ? state_.fav_scroll
            : (state_.is_list_view() ? state_.list_scroll : state_.detail_scroll));
        const float maximum = library ? std::max(0.f, state_.playlists.size() * dashboard.playlist_step - viewport.h)
                                      : compute_detail_max_scroll(state_, dashboard);
        if (!library) host_->cancel_pending_navigation();
        const Rect thumb = compute_scrollbar_thumb(track, scroll, maximum, viewport.h);
        if (thumb.empty()) return;
        scrollbar_drag_offset_ = (y >= thumb.y && y <= thumb.bottom()) ? (y - thumb.y) : -1.f;
        state_.active_scrollbar = library ? ScrollTarget::playlist : ScrollTarget::detail;
        SetCapture(hwnd_);
        update_scrollbar_drag(y);
        invalidate();
        return;
    }
    if (state_.amber_dashboard && hit && hit->command == Command::scroll_queue) {
        const AmberLayout dashboard = compute_amber_layout(
            (rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
        const float maximum = std::max(0.f, static_cast<float>(state_.queue.size()) * dashboard.queue_step - dashboard.queue_rows.h + 12.f);
        if (maximum <= 1.f) return;
        const Rect thumb = compute_scrollbar_thumb(dashboard.queue_scrollbar, state_.queue_scroll, maximum, dashboard.queue_rows.h);
        if (thumb.empty()) return;
        scrollbar_drag_offset_ = (y >= thumb.y && y <= thumb.bottom()) ? (y - thumb.y) : -1.f;
        state_.active_scrollbar = ScrollTarget::queue;
        SetCapture(hwnd_);
        update_scrollbar_drag(y);
        invalidate();
        return;
    }
    if (state_.amber_dashboard && hit && hit->command == Command::scroll_grid) {
        const AmberLayout dashboard = compute_amber_layout(
            (rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
        const float maximum = amber_overview_max_scroll(dashboard, state_.albums.size());
        if (maximum > 1.f) {
            const Rect track = !dashboard.overview_scrollbar.empty()
                ? dashboard.overview_scrollbar
                : Rect{dashboard.overview.right() - 5.f, dashboard.overview.y + 8.f,
                       3.5f, std::max(0.f, dashboard.overview.h - 14.f)};
            const Rect thumb = compute_scrollbar_thumb(track, state_.grid_scroll, maximum, dashboard.overview.h);
            scrollbar_drag_offset_ = y >= thumb.y && y <= thumb.bottom() ? y - thumb.y : -1.f;
            amber_overview_scroll_drag_ = true;
            host_->cancel_pending_navigation();
            state_.active_scrollbar = ScrollTarget::grid;
            SetCapture(hwnd_);
            update_scrollbar_drag(y);
            invalidate();
        }
        return;
    }

    if (hit && (hit->command == Command::scroll_playlist || hit->command == Command::scroll_grid ||
                hit->command == Command::scroll_detail || hit->command == Command::scroll_queue)) {
        ScrollTarget tgt = ScrollTarget::none;
        Rect track{};
        float cur_scroll = 0.f, max_s = 0.f, view_h = 0.f;
        if (hit->command == Command::scroll_playlist) {
            tgt = ScrollTarget::playlist;
            track = layout.pl_scrollbar;
            cur_scroll = state_.playlist_scroll;
            max_s = compute_playlist_max_scroll(state_, layout);
            view_h = layout.pl_list.h;
        } else if (hit->command == Command::scroll_grid) {
            tgt = ScrollTarget::grid;
            track = layout.grid_scrollbar;
            cur_scroll = state_.grid_scroll;
            max_s = compute_grid_max_scroll(state_, layout);
            view_h = layout.main_stage.h;
        } else if (hit->command == Command::scroll_detail) {
            tgt = ScrollTarget::detail;
            track = state_.favorites_view ? layout.favorite_scrollbar : layout.detail_scrollbar;
            cur_scroll = state_.favorites_view ? state_.fav_scroll : state_.detail_scroll;
            max_s = compute_detail_max_scroll(state_, layout);
            view_h = state_.favorites_view ? layout.favorite_list.h : layout.detail_tracks.h;
        } else {
            tgt = ScrollTarget::queue;
            track = layout.queue_scrollbar;
            cur_scroll = state_.queue_scroll;
            max_s = compute_queue_max_scroll(state_, layout);
            view_h = layout.queue_list.h;
        }
        Rect thumb = compute_scrollbar_thumb(track, cur_scroll, max_s, view_h);
        scrollbar_drag_offset_ = (y >= thumb.y && y <= thumb.bottom()) ? (y - thumb.y) : -1.f;
        state_.active_scrollbar = tgt;
        SetCapture(hwnd_);
        update_scrollbar_drag(y);
        invalidate();
        return;
    }

    if (hit && hit->command == Command::seek_ratio) {
        if (state_.playback.duration > 0.0 && state_.playback.seekable) {
            state_.scrub_hover_ratio = -1.f;
            state_.scrubbing = true;
            SetCapture(hwnd_);
            update_scrubber(x, false);
            invalidate();
        }
        return;
    }
    if (hit && hit->command == Command::set_volume) {
        state_.vol_dragging = true;
        SetCapture(hwnd_);
        update_volume_drag(y);
        invalidate();
        return;
    }

    Rect carousel = layout.cf_stage;
    if (state_.amber_dashboard && state_.depth == Depth::albums &&
        state_.album_mode == AlbumMode::coverflow) {
        const AmberLayout dashboard = compute_amber_layout(
            (rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
        carousel = dashboard.cover_stage;
    }
    if (!state_.amber_focus_lyrics && state_.depth == Depth::albums && !state_.favorites_view && state_.album_mode == AlbumMode::coverflow && !state_.lyrics_open &&
        !state_.queue_open && !state_.vol_open && !state_.search_open && !state_.cover_lightbox_open && !state_.signal_path_open &&
        !(state_.amber_dashboard && click_w < kAmberRailWidth && state_.drawer_open) &&
        !renderer_.browsing_transition_active() && carousel.contains(x, y) &&
        (!hit || hit->command == Command::coverflow_slot)) {
        cf_drag_armed_ = true;
        host_->cancel_pending_navigation();
        cf_drag_moved_ = false;
        cf_drag_start_x_ = x;
        cf_drag_start_pos_ = state_.cf.pos;
        state_.cf.vel = 0.0;
        pause_coverflow_auto(state_, 4.5);
        SetCapture(hwnd_);
        return;
    }

    if (hit && hit->command == Command::select_playlist && !state_.renaming_playlist && !state_.creating_playlist) {
        pl_drag_armed_ = true;
        pl_drag_moved_ = false;
        pl_drag_index_ = hit->index;
        pl_drag_id_ = hit->index < state_.playlists.size() ? state_.playlists[hit->index].id : std::string{};
        pl_drag_start_y_ = y;
        SetCapture(hwnd_);
        return;
    }

    if (hit && hit->command == Command::queue_select && state_.queue_open && state_.queue.size() >= 2) {
        queue_drag_armed_ = true;
        queue_drag_moved_ = false;
        queue_drag_entry_ = hit->index;
        queue_drag_start_y_ = y;
        SetCapture(hwnd_);
        return;
    }

    if (hit && hit->command != Command::none) {
        if (is_track_row(hit->command) && (keys & (MK_CONTROL | MK_SHIFT))) {
            select_dashboard_album(state_);
            state_.select_track_row(hit->index, (keys & MK_CONTROL) != 0, (keys & MK_SHIFT) != 0);
            focus_track_row();
            invalidate();
            return;
        }
        if (hit->command == Command::grid_card && state_.amber_dashboard && !state_.favorites_view &&
            state_.depth == Depth::albums && state_.album_mode == AlbumMode::grid &&
            state_.albums.size() > 1 && hit->index < state_.albums.size() &&
            !renderer_.browsing_transition_active()) {
            album_drag_armed_ = true;
            album_drag_moved_ = false;
            album_drag_index_ = hit->index;
            album_drag_revision_ = state_.catalog_revision;
            album_drag_key_ = state_.albums[hit->index].key;
            album_drag_start_x_ = x;
            album_drag_start_y_ = y;
        }
        if (hit->command == Command::track_select && state_.amber_dashboard && !state_.favorites_view &&
            (state_.depth == Depth::tracks || state_.is_list_view())) {
            track_drag_armed_ = true;
            track_drag_moved_ = false;
            track_drag_row_ = hit->index;
            track_drag_revision_ = state_.catalog_revision;
            track_drag_album_key_ = state_.is_list_view() ? std::wstring{} : state_.detail_album_key;
            track_drag_start_x_ = x;
            track_drag_start_y_ = y;
        }
        if (hit->command == Command::delete_album) {
            if (hit->index >= state_.albums.size()) return;
            pressed_playlist_id_ = state_.catalog_playlist_id;
            pressed_album_key_ = state_.albums[hit->index].key;
        }
        state_.press_command = hit->command;
        state_.press_index = hit->index;
        SetCapture(hwnd_);
        invalidate();
    }
}

void NativeView::on_lbutton_up(float x, float y) {
    if (state_.active_scrollbar != ScrollTarget::none) {
        if (state_.amber_dashboard && state_.active_scrollbar == ScrollTarget::detail) update_scrollbar_drag(y);
        state_.active_scrollbar = ScrollTarget::none;
        amber_overview_scroll_drag_ = false;
        scrollbar_drag_offset_ = -1.f;
        ReleaseCapture();
        invalidate();
        return;
    }
    if (state_.scrubbing) {
        update_scrubber(x, true);
        state_.scrubbing = false;
        ReleaseCapture();
        invalidate();
        return;
    }
    if (state_.vol_dragging) {
        state_.vol_dragging = false;
        ReleaseCapture();
        invalidate();
        return;
    }
    if (queue_drag_armed_) {
        const bool moved = queue_drag_moved_;
        const size_t entry_id = queue_drag_entry_;
        const int ins = state_.drag_queue_insert;
        queue_drag_armed_ = false;
        queue_drag_moved_ = false;
        state_.drag_queue_entry = 0;
        state_.drag_queue_insert = -1;
        ReleaseCapture();
        if (moved && ins >= 0) {
            const int from_row = state_.queue_row(entry_id);
            if (from_row >= 0 && ins != from_row && ins != from_row + 1) {
                const int to_row = ins > from_row ? (ins - 1) : ins;
                host_->execute(Command::queue_reorder, entry_id, static_cast<float>(to_row), state_, hwnd_, POINT{0, 0});
                focus_queue_row(entry_id);
            }
            invalidate();
            return;
        }
        if (const Hit* up_hit = hit_test(x, y); up_hit && up_hit->command == Command::queue_select && up_hit->index == entry_id) {
            invoke(Command::queue_select, entry_id);
        } else {
            invalidate();
        }
        return;
    }
    if (album_drag_armed_) {
        const bool moved = album_drag_moved_;
        size_t from_idx = album_drag_index_;
        const std::wstring drag_key = album_drag_key_;
        const int target_slot = state_.drag_album_insert;
        album_drag_armed_ = false;
        album_drag_moved_ = false;
        state_.drag_album_index = -1;
        state_.drag_album_insert = -1;
        if (moved) {
            state_.press_command = Command::none;
            if (GetCapture() == hwnd_) ReleaseCapture();
            // Resolve source album by stable key so background art/metadata refreshes never drop a user drag
            bool found = (from_idx < state_.albums.size() && state_.albums[from_idx].key == drag_key);
            if (!found && !drag_key.empty()) {
                for (size_t i = 0; i < state_.albums.size(); ++i) {
                    if (state_.albums[i].key == drag_key) {
                        from_idx = i;
                        found = true;
                        break;
                    }
                }
            }
            if (found && target_slot >= 0 && !state_.albums.empty()) {
                const int to_i = std::clamp(target_slot, 0, static_cast<int>(state_.albums.size()) - 1);
                if (to_i != static_cast<int>(from_idx)) {
                    const float keep_scroll = state_.grid_scroll;
                    host_->execute(Command::reorder_album, from_idx, static_cast<float>(to_i), state_, hwnd_, POINT{0, 0});
                    state_.grid_scroll = keep_scroll;
                    if (static_cast<size_t>(to_i) < state_.albums.size()) {
                        state_.focus_command = Command::grid_card;
                        state_.focus_index = static_cast<size_t>(to_i);
                    }
                }
            }
            invalidate();
            return;
        }
    }
    if (track_drag_armed_) {
        const bool moved = track_drag_moved_;
        const size_t src_row = track_drag_row_;
        const int dst_pl = state_.drag_track_playlist;
        const int dst_ins = state_.drag_track_insert;
        track_drag_armed_ = false;
        track_drag_moved_ = false;
        state_.drag_track_row = -1;
        state_.drag_track_playlist = -1;
        state_.drag_track_insert = -1;
        if (moved) {
            ReleaseCapture();
            const bool still_valid = state_.catalog_revision == track_drag_revision_ &&
                (state_.is_list_view()
                    ? src_row < flat_playlist_tracks(state_).size()
                    : (state_.detail_album_key == track_drag_album_key_ &&
                       state_.detail_album() && src_row < state_.detail_album()->tracks.size()));
            if (still_valid) {
                if (dst_pl >= 0 && static_cast<size_t>(dst_pl) < state_.playlists.size()) {
                    host_->execute(Command::track_drop_to_playlist, static_cast<size_t>(dst_pl),
                                   static_cast<float>(src_row), state_, hwnd_, POINT{0, 0});
                } else if (dst_ins >= 0) {
                    const int from_i = static_cast<int>(src_row);
                    if (dst_ins != from_i && dst_ins != from_i + 1) {
                        const int to_i = dst_ins > from_i ? (dst_ins - 1) : dst_ins;
                        host_->execute(Command::track_reorder, src_row, static_cast<float>(to_i), state_, hwnd_, POINT{0, 0});
                    }
                }
            }
            invalidate();
            return;
        }
    }
    if (pl_drag_armed_) {
        bool moved = pl_drag_moved_;
        size_t from_idx = pl_drag_index_;
        std::string from_id = std::move(pl_drag_id_);
        int ins = state_.drag_pl_insert;
        pl_drag_armed_ = false;
        pl_drag_moved_ = false;
        state_.drag_pl_index = -1;
        state_.drag_pl_insert = -1;
        ReleaseCapture();
        if (!from_id.empty()) {
            const auto found = std::find_if(state_.playlists.begin(), state_.playlists.end(),
                [&](const Playlist& p) { return p.id == from_id; });
            from_idx = found != state_.playlists.end() ? static_cast<size_t>(found - state_.playlists.begin()) : SIZE_MAX;
        } else if (from_idx >= state_.playlists.size()) {
            from_idx = SIZE_MAX;
        }
        if (moved && ins >= 0 && from_idx < state_.playlists.size()) {
            int from_i = static_cast<int>(from_idx);
            if (ins != from_i && ins != from_i + 1) {
                int to_i = ins > from_i ? (ins - 1) : ins;
                host_->execute(Command::reorder_playlist, from_idx, static_cast<float>(to_i), state_, hwnd_, POINT{0, 0});
            }
            invalidate();
            return;
        }
        if (from_idx < state_.playlists.size()) {
            if (const Hit* up_hit = hit_test(x, y); up_hit && up_hit->command == Command::select_playlist && up_hit->index == from_idx) {
                invoke(Command::select_playlist, from_idx);
                return;
            }
        }
        invalidate();
        return;
    }
    if (cf_drag_armed_) {
        bool moved = cf_drag_moved_;
        cf_drag_armed_ = false;
        cf_drag_moved_ = false;
        state_.cf.dragging = false;
        ReleaseCapture();
        if (moved) {
            set_coverflow_target(state_, std::round(state_.cf.pos + state_.cf.vel * 0.12), false);
            invalidate();
            return;
        }
        // Not dragged: treat as normal CoverFlow slot click
        if (const Hit* hit = hit_test(x, y); hit && hit->command == Command::coverflow_slot) {
            invoke(Command::coverflow_slot, hit->index);
        }
        return;
    }

    const Hit* hit = hit_test(x, y);
    Command pressed = state_.press_command;
    size_t pressed_idx = state_.press_index;
    state_.press_command = Command::none;
    if (GetCapture() == hwnd_) ReleaseCapture();
    invalidate();

    if (hit && hit->command == pressed && hit->index == pressed_idx && pressed != Command::none) {
        if (pressed == Command::delete_album && (pressed_playlist_id_ != state_.catalog_playlist_id ||
            pressed_playlist_id_ != state_.active_playlist_id ||
            pressed_idx >= state_.albums.size() || pressed_album_key_ != state_.albums[pressed_idx].key)) return;
        if (is_track_row(pressed)) select_dashboard_album(state_);
        invoke(pressed, pressed_idx);
    }
    if ((state_.creating_playlist || state_.renaming_playlist) &&
        playlist_editor_ && IsWindowVisible(playlist_editor_) && GetFocus() == hwnd_) {
        SetFocus(playlist_editor_);
    } else if (state_.search_open &&
        search_editor_ && IsWindowVisible(search_editor_) && GetFocus() == hwnd_) {
        SetFocus(search_editor_);
    }
}

void NativeView::on_lbutton_dblclk(float x, float y, WPARAM keys) {
    if (state_.amber_dashboard && ignore_browse_double_click_) {
        ignore_browse_double_click_ = false;
        state_.press_command = Command::none;
        return;
    }
    const Hit* hit = hit_test(x, y);
    if (hit) {
        if (is_track_row(hit->command) && (keys & (MK_CONTROL | MK_SHIFT))) {
            on_lbutton_down(x, y, keys);
            return;
        }
        if (hit->command == Command::track_select || hit->command == Command::track_play_pause) {
            select_dashboard_album(state_);
            invoke(Command::track_play, hit->index);
            return;
        }
        if (is_queue_row(hit->command)) {
            if (hit->command != Command::queue_remove && (!last_queue_press_ || last_queue_press_ == hit->index)) {
                state_.selected_queue_index = state_.queue_row(hit->index);
                invoke(Command::queue_play, hit->index);
            }
            last_queue_press_ = 0;
            return;
        }
        if (hit->command == Command::fav_track_select || hit->command == Command::fav_track_play) {
            state_.selected_fav_index = static_cast<int>(hit->index);
            invoke(Command::fav_track_play, hit->index);
            return;
        }
        if (hit->command == Command::select_playlist && !state_.renaming_playlist && !state_.creating_playlist) {
            invoke(Command::play_playlist, hit->index);
            return;
        }
        if (hit->command == Command::grid_card) {
            open_album(hit->index, !state_.amber_dashboard);
            return;
        }
        if (hit->command == Command::coverflow_slot) {
            open_album(hit->index, !state_.amber_dashboard);
            return;
        }
        if (state_.amber_dashboard && hit->command == Command::lyric_seek &&
            !state_.queue_open && !state_.vol_open && !state_.cover_lightbox_open) {
            invoke(Command::toggle_lyrics);
            return;
        }
        return;
    }
    if (state_.amber_dashboard) {
        if (!state_.queue_open && !state_.vol_open && !state_.cover_lightbox_open) {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const auto dash = compute_amber_layout((rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
            if ((!state_.amber_focus_lyrics && dash.lyrics_rows.contains(x, y)) ||
                (state_.amber_focus_lyrics && dash.lyrics_stage.contains(x, y))) {
                invoke(Command::toggle_lyrics);
            }
        }
        return;
    }
    if (state_.depth != Depth::albums || state_.favorites_view || state_.lyrics_open || state_.amber_focus_lyrics || state_.queue_open || state_.vol_open) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    Layout layout = compute_layout((rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
    if (layout.main_stage.contains(x, y)) {
        invoke(Command::toggle_morph);
    }
}

void NativeView::on_rbutton_up(float x, float y, bool full_native_menu) {
    SetFocus(hwnd_);
    state_.press_command = Command::none;
    if (state_.cover_lightbox_open) return;
    std::weak_ptr<int> alive = lifetime_;
    if (state_.renaming_playlist) {
        invoke(Command::commit_rename_playlist);
        if (alive.expired() || !hwnd_) return;
    }
    if (state_.creating_playlist) {
        invoke(state_.create_playlist_text.empty() ? Command::cancel_new_playlist : Command::commit_new_playlist);
        if (alive.expired() || !hwnd_) return;
    }
    const Hit* hit = hit_test(x, y);
    if (state_.amber_dashboard) {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const auto dashboard = compute_amber_layout(client.right * 96.f / dpi(), client.bottom * 96.f / dpi(), state_);
        if (state_.search_open) {
            if (dashboard.search_popup.contains(x, y)) return;
            dismiss_popovers(false);
            update_search_editor();
            invalidate();
            return;
        }
        if (state_.vol_open && dashboard.volume_popup.contains(x, y)) {
            if (hit && hit->command == Command::toggle_mute) invoke(Command::toggle_mute);
            return;
        }
        if (state_.signal_path_open && hit && hit->z >= 90) {
            return;
        }
        if (state_.queue_open && dashboard.queue_popup.contains(x, y)) {
            // Allow queue popup right-click handling downstream (if any) without leaking into playlists/lyrics
        } else if (state_.vol_open || state_.queue_open || state_.signal_path_open) {
            dismiss_popovers(false);
            invalidate();
        }
        if (!state_.amber_focus_lyrics && (!state_.queue_open || !dashboard.queue_popup.contains(x, y)) &&
            dashboard.playlist_panel.contains(x, y)) {
            const size_t index = hit && hit->command == Command::select_playlist ? hit->index : SIZE_MAX;
            if (hit && hit->command == Command::scroll_playlist) return;
            state_.focus_command = index < state_.playlists.size() ? Command::select_playlist : Command::none;
            state_.focus_index = index;
            host_->execute(Command::playlist_context, index, 0.f, state_, hwnd_, dip_to_screen(x, y));
            if (alive.expired() || !hwnd_) return;
            if (state_.renaming_playlist) invoke(Command::begin_rename_playlist, state_.rename_playlist_index);
            else if (state_.creating_playlist) {
                state_.creating_playlist = false;
                invoke(Command::open_new_playlist);
            }
            if (alive.expired() || !hwnd_) return;
            state_.hover_command = Command::none;
            state_.hover_dwell = 0.0;
            invalidate();
            return;
        }
    }
    if (state_.amber_dashboard) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const AmberLayout dashboard = compute_amber_layout(
            (rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);
        if ((!state_.queue_open || !dashboard.queue_popup.contains(x, y)) &&
            (state_.amber_focus_lyrics ? dashboard.main_panel.contains(x, y) : dashboard.lyrics_panel.contains(x, y))) {
            host_->execute(Command::lyrics_context, 0, 0.f, state_, hwnd_, dip_to_screen(x, y));
            if (!alive.expired() && hwnd_) invalidate();
            return;
        }
        if (!state_.favorites_view && !state_.amber_focus_lyrics && state_.is_list_view() &&
            !dashboard.track_header.empty() && dashboard.track_header.contains(x, y)) {
            state_.mouse_x = x;
            state_.mouse_y = y;
            invoke(Command::list_columns_menu);
            if (!alive.expired() && hwnd_) invalidate();
            return;
        }
        if (!state_.favorites_view && !state_.amber_focus_lyrics && state_.depth == Depth::tracks &&
            state_.detail_album_index < state_.albums.size() &&
            (!hit || hit->z <= 40) &&
            (dashboard.stage_art.contains(x, y) || dashboard.stage_meta.contains(x, y))) {
            host_->execute(Command::album_context, state_.detail_album_index, full_native_menu, state_, hwnd_, dip_to_screen(x, y));
            if (!alive.expired() && hwnd_) invalidate();
            return;
        }
    }
    if (!state_.amber_dashboard && state_.lyrics_open) {
        host_->execute(Command::lyrics_context, 0, 0.f, state_, hwnd_, dip_to_screen(x, y));
        if (!alive.expired() && hwnd_) invalidate();
        return;
    }
    if (!hit) return;
    if (is_track_row(hit->command)) {
        select_dashboard_album(state_);
        if (!state_.track_row_selected(hit->index)) state_.select_track_row(hit->index, false, false);
        else state_.focused_track_index = static_cast<int>(hit->index);
        state_.focus_command = Command::track_select;
        state_.focus_index = hit->index;
        invalidate();
        host_->execute(Command::track_context, hit->index, full_native_menu, state_, hwnd_, dip_to_screen(x, y));
        if (!alive.expired() && hwnd_) invalidate();
    } else if (hit->command == Command::fav_track_select || hit->command == Command::fav_track_play || hit->command == Command::fav_track_unfav) {
        state_.selected_fav_index = static_cast<int>(hit->index);
        host_->execute(Command::fav_track_context, hit->index, full_native_menu, state_, hwnd_, dip_to_screen(x, y));
        if (!alive.expired() && hwnd_) invalidate();
    } else if (is_queue_row(hit->command)) {
        const size_t entry_id = hit->index;
        state_.selected_queue_index = state_.queue_row(entry_id);
        host_->execute(Command::queue_context, entry_id, 0.f, state_, hwnd_, dip_to_screen(x, y));
        if (alive.expired() || !hwnd_) return;
        focus_queue_row(entry_id);
        invalidate();
    } else if (hit->command == Command::select_playlist) {
        host_->execute(Command::playlist_context, hit->index, 0.f, state_, hwnd_, dip_to_screen(x, y));
        if (alive.expired() || !hwnd_) return;
        if (state_.renaming_playlist) invoke(Command::begin_rename_playlist, state_.rename_playlist_index);
        invalidate();
    } else if (hit->command == Command::toggle_vol_pop) {
        invoke(Command::toggle_mute);
        if (alive.expired() || !hwnd_) return;
        state_.show_notice(state_.playback.muted
            ? ui_text(state_, L"已静音", L"Muted")
            : ui_text(state_, L"已取消静音", L"Unmuted"), 1.5);
        invalidate();
    } else if (hit->command == Command::amber_order_cycle || hit->command == Command::amber_order) {
        invoke(Command::amber_order);
        if (!alive.expired() && hwnd_) invalidate();
    } else if (hit->command == Command::grid_card || hit->command == Command::grid_quick_play ||
               hit->command == Command::coverflow_slot || hit->command == Command::amber_select_album ||
               hit->command == Command::coverflow_footer ||
               (hit->command == Command::toggle_cover_lightbox && hit->index < state_.albums.size())) {
        host_->execute(Command::album_context, hit->index, full_native_menu, state_, hwnd_, dip_to_screen(x, y));
        if (!alive.expired() && hwnd_) invalidate();
    }
}

std::array<float*, 6> NativeView::scroll_positions() {
    return {&state_.playlist_scroll, &state_.grid_scroll, &state_.detail_scroll,
            &state_.queue_scroll, &state_.fav_scroll, &state_.list_scroll};
}

void NativeView::animate_scroll(size_t slot, float delta, float maximum, bool high_res) {
    auto& motion = scroll_motion_[slot];
    float& position = *scroll_positions()[slot];
    position = std::clamp(position, 0.f, maximum);
    const bool continuing = motion.active && motion.observed == position;
    const float from = continuing ? motion.target : position;
    const float target = std::clamp(from + delta, 0.f, maximum);
    const float remaining = target - position;
    float vel = continuing ? motion.velocity : 0.f;
    const float omega = state_.amber_dashboard ? (high_res ? 28.f : 16.5f) : 24.f;
    // Reverse cleanly when changing direction, and seed an overshoot-safe initial velocity (0.36 < 1.0)
    // so the very first frame responds crisply with zero harsh jump and mathematically zero overshoot.
    if (remaining == 0.f) {
        vel = 0.f;
    } else if (!continuing || (vel * remaining < 0.f)) {
        vel = remaining * (high_res ? 0.48f : 0.36f) * omega;
    } else {
        const float min_vel = remaining * 0.28f * omega;
        const float max_vel = remaining * 0.92f * omega;
        if (remaining > 0.f) vel = std::clamp(vel, min_vel, max_vel);
        else vel = std::clamp(vel, max_vel, min_vel);
    }
    motion = {position, target, position, vel, 0.0, target != position, high_res};
    if (state_.reduced_motion) {
        position = target;
        motion.velocity = 0.f;
        motion.active = false;
    }
    if (slot == 1 && state_.albums.size() >= 12 && maximum > 1.f && target != position) {
        state_.wall_scroll_indicator_until = state_.visual_time + 1.15;
    }
    state_.hover_command = Command::none;
    state_.hover_rect = {};
    state_.hover_dwell = 0.0;
    if (state_.hovered_wall_album != -1) {
        state_.hovered_wall_album = -1;
        update_fluid_target(state_);
    }
}

void NativeView::step_scroll(double dt) {
    if (std::none_of(scroll_motion_.begin(), scroll_motion_.end(), [](const ScrollMotion& m) { return m.active; })) return;
    RECT rc{};
    if (hwnd_) GetClientRect(hwnd_, &rc);
    const float w = (rc.right - rc.left) * 96.f / dpi();
    const float h = (rc.bottom - rc.top) * 96.f / dpi();
    const AmberLayout dashboard = state_.amber_dashboard ? compute_amber_layout(w, h, state_) : AmberLayout{};
    const Layout layout = state_.amber_dashboard ? Layout{} : compute_layout(w, h, state_);
    const auto positions = scroll_positions();
    for (size_t i = 0; i < scroll_motion_.size(); ++i) {
        auto& motion = scroll_motion_[i];
        if (!motion.active) continue;
        float& position = *positions[i];
        // Navigation, keyboard positioning and host updates take precedence.
        if (position != motion.observed) { motion.active = false; motion.velocity = 0.f; continue; }
        float maximum = 0.f;
        if (state_.amber_dashboard) {
            if (i == 0) maximum = std::max(0.f, static_cast<float>(state_.playlists.size()) * dashboard.playlist_step - dashboard.playlist_rows.h);
            if (i == 1) maximum = amber_overview_max_scroll(dashboard, state_.albums.size());
            if (i == 2 || i == 4 || i == 5) maximum = compute_detail_max_scroll(state_, dashboard);
            if (i == 3) maximum = std::max(0.f, static_cast<float>(state_.queue.size()) * dashboard.queue_step - dashboard.queue_rows.h + 12.f);
        } else {
            if (i == 0) maximum = compute_playlist_max_scroll(state_, layout);
            if (i == 1) maximum = compute_grid_max_scroll(state_, layout);
            if (i == 2 || i == 4) maximum = compute_detail_max_scroll(state_, layout);
            if (i == 3) maximum = compute_queue_max_scroll(state_, layout);
        }
        motion.target = std::clamp(motion.target, 0.f, maximum);
        motion.elapsed += dt;
        const bool legacy_cutoff = !state_.amber_dashboard && motion.elapsed >= 0.20;
        const bool hard_safety = motion.elapsed >= 1.2;
        if (state_.reduced_motion || legacy_cutoff || hard_safety ||
            (std::abs(motion.target - position) <= 0.2f && std::abs(motion.velocity) <= 6.f)) {
            position = motion.target;
            motion.velocity = 0.f;
            motion.observed = position;
            motion.active = false;
        } else {
            // Exact analytical critically-damped spring: C1-continuous velocity, unconditionally stable, zero overshoot
            const float step_dt = static_cast<float>(std::clamp(dt, 0.0, 0.05));
            const float omega = state_.amber_dashboard ? (motion.high_res ? 28.f : 16.5f) : 24.f;
            const float x0 = position - motion.target;
            const float v0 = motion.velocity;
            const float e = std::exp(-omega * step_dt);
            const float c2 = v0 + omega * x0;
            const float next_x = (x0 + c2 * step_dt) * e;
            const float next_v = (c2 - omega * (x0 + c2 * step_dt)) * e;
            const float next_pos = std::clamp(motion.target + next_x, 0.f, maximum);
            position = next_pos;
            motion.velocity = (next_pos <= 0.f || next_pos >= maximum) ? 0.f : next_v;
            if (std::abs(motion.target - position) <= 0.2f && std::abs(motion.velocity) <= 6.f) {
                position = motion.target;
                motion.velocity = 0.f;
                motion.active = false;
            }
            motion.observed = position;
        }
    }
}

void NativeView::on_wheel(int delta, bool ctrl, float x, float y) {
    if (state_.cover_lightbox_open) {
        if (state_.cover_lightbox_count > 1 && delta != 0) {
            invoke(delta < 0 ? Command::lightbox_next : Command::lightbox_prev);
        }
        return;
    }
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float width = (rc.right - rc.left) * 96.f / dpi();
    const float height = (rc.bottom - rc.top) * 96.f / dpi();
    if (state_.amber_dashboard) {
        const AmberLayout dashboard = compute_amber_layout(width, height, state_);
        if (state_.renaming_playlist && dashboard.playlist_panel.contains(x, y))
            invoke(Command::commit_rename_playlist);
        const bool high_res = std::abs(delta) < WHEEL_DELTA;
        const float notches = -(delta / 120.f);
        const bool fine_vol = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const float vol_step = (delta / 120.f) * (fine_vol ? 0.015f : 0.05f);
        auto scroll_list = [&](size_t slot, float base_step, float maximum) {
            float accel = 1.f;
            if (!high_res && delta != 0) {
                const auto now = std::chrono::steady_clock::now();
                const int dir = delta > 0 ? 1 : -1;
                const double gap = std::chrono::duration<double>(now - last_scroll_wheel_).count();
                if (slot == last_scroll_slot_ && dir == last_scroll_dir_ && gap >= 0.0 && gap <= 0.16) {
                    scroll_wheel_streak_ = std::min(scroll_wheel_streak_ + 1, 5);
                } else {
                    scroll_wheel_streak_ = 0;
                }
                last_scroll_slot_ = slot;
                last_scroll_dir_ = dir;
                last_scroll_wheel_ = now;
                accel = 1.f + 0.15f * static_cast<float>(scroll_wheel_streak_);
            } else if (high_res) {
                scroll_wheel_streak_ = 0;
            }
            animate_scroll(slot, notches * base_step * accel, maximum, high_res);
        };
        const Rect track_area{dashboard.track_rows.x, dashboard.track_rows.y,
            std::max(dashboard.track_rows.right(), dashboard.track_scrollbar.right()) - dashboard.track_rows.x,
            dashboard.track_rows.h};
        const Rect overview_area = dashboard.overview.empty() ? Rect{} : Rect{
            dashboard.overview.x, dashboard.overview.y,
            std::max(dashboard.overview.right(), dashboard.overview_scrollbar.right() + 8.f) - dashboard.overview.x,
            dashboard.overview.h};
        if (state_.search_open) {
            if (dashboard.search_popup.contains(x, y)) {
                const float max_s = compute_search_max_scroll(state_, dashboard);
                if (max_s > 0.f) {
                    state_.search_scroll = std::clamp(state_.search_scroll + notches * (dashboard.search_step * 1.4f), 0.f, max_s);
                    invalidate();
                }
            }
            return;
        }
        if (state_.signal_path_open) {
            if (const Hit* h = hit_test(x, y); h && h->z >= 90) return;
        }
        if (state_.vol_open && dashboard.volume_popup.contains(x, y)) {
            const float next_volume = std::clamp(state_.playback.volume + vol_step, 0.f, 1.f);
            host_->execute(Command::set_volume, 0, next_volume, state_, hwnd_, POINT{0, 0});
        } else if (state_.queue_open && dashboard.queue_popup.contains(x, y)) {
            const float maximum = std::max(0.f, static_cast<float>(state_.queue.size()) * dashboard.queue_step - dashboard.queue_rows.h + 12.f);
            scroll_list(3, 88.f, maximum);
        } else if (width < kAmberRailWidth && state_.drawer_open && dashboard.playlist_panel.contains(x, y)) {
            const float maximum = std::max(0.f, state_.playlists.size() * dashboard.playlist_step - dashboard.playlist_rows.h);
            scroll_list(0, 88.f, maximum);
        } else if (state_.amber_focus_lyrics ? dashboard.lyrics_stage.contains(x, y) :
            dashboard.lyrics_rows.contains(x, y)) {
            if (state_.lyrics.empty()) return;
            const Rect viewport = state_.amber_focus_lyrics ? dashboard.lyrics_stage : dashboard.lyrics_rows;
            const auto [base, maximum] = renderer_.dashboard_lyric_scroll_bounds(state_, viewport, dashboard.lyric_step);
            if (maximum <= 0.f) return;
            const float lyric_step_px = std::max(56.f, dashboard.lyric_step * 1.35f);
            state_.lyrics_scroll = std::clamp(state_.lyrics_scroll + notches * lyric_step_px, -base, maximum - base);
            lyric_scroll_hold_ = 6.0;
            state_.amber_lyric_browse_until = state_.visual_time + 6.0;
        } else if (renderer_.browsing_transition_active() && overview_area.contains(x, y)) {
            return;
        } else if (!state_.amber_focus_lyrics && !overview_area.empty() && overview_area.contains(x, y) &&
            state_.depth == Depth::albums) {
            host_->cancel_pending_navigation();
            const float maximum = amber_overview_max_scroll(dashboard, state_.albums.size());
            scroll_list(1, 156.f, maximum);
        } else if (!state_.amber_focus_lyrics && dashboard.playlist_panel.contains(x, y)) {
            const float maximum = std::max(0.f, static_cast<float>(state_.playlists.size()) * dashboard.playlist_step - dashboard.playlist_rows.h);
            scroll_list(0, 88.f, maximum);
        } else if (!state_.amber_focus_lyrics && !track_area.empty() && track_area.contains(x, y)) {
            host_->cancel_pending_navigation();
            if (!state_.favorites_view && !state_.is_list_view()) select_dashboard_album(state_);
            const float maximum = compute_detail_max_scroll(state_, dashboard);
            const size_t slot = state_.favorites_view ? 4u : (state_.is_list_view() ? 5u : 2u);
            scroll_list(slot, 92.f, maximum);
        } else if (dashboard.dock_volume_slider.contains(x, y) ||
            dashboard.dock_volume.contains(x, y)) {
            const float next_volume = std::clamp(state_.playback.volume + vol_step, 0.f, 1.f);
            host_->execute(Command::set_volume, 0, next_volume, state_, hwnd_, POINT{0, 0});
        } else if (!state_.amber_focus_lyrics && !state_.favorites_view && state_.depth == Depth::albums &&
            state_.album_mode == AlbumMode::coverflow &&
            dashboard.main_panel.contains(x, y) && !dashboard.dock.contains(x, y) && !state_.albums.empty()) {
            host_->cancel_pending_navigation();
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(now - last_wheel_).count() > 0.30 ||
                (wheel_accum_ != 0 && ((wheel_accum_ > 0) != (delta > 0)))) wheel_accum_ = 0;
            last_wheel_ = now;
            wheel_accum_ += delta;
            constexpr int kStep = WHEEL_DELTA;
            int steps = 0;
            while (std::abs(wheel_accum_) >= kStep && steps < 4) {
                const bool go_prev = wheel_accum_ > 0;
                wheel_accum_ += go_prev ? -kStep : kStep;
                invoke(go_prev ? Command::coverflow_prev : Command::coverflow_next);
                ++steps;
            }
            return;
        } else {
            return;
        }
        invalidate();
        return;
    }
    Layout layout = compute_layout((rc.right - rc.left) * 96.f / dpi(), (rc.bottom - rc.top) * 96.f / dpi(), state_);

    // Volume wheel on volume button or volume popover
    if (layout.btn_vol.contains(x, y) || (state_.vol_open && layout.vol_pop.contains(x, y))) {
        float next_vol = std::clamp(state_.playback.volume + (delta > 0 ? 0.05f : -0.05f), 0.f, 1.f);
        host_->execute(Command::set_volume, 0, next_vol, state_, hwnd_, POINT{0, 0});
        invalidate();
        return;
    }

    // Queue popover scrolling
    if (state_.queue_open && layout.queue_pop.contains(x, y)) {
        float max_s = compute_queue_max_scroll(state_, layout);
        animate_scroll(3, -(delta / 120.f) * 56.f, max_s);
        invalidate();
        return;
    }

    // Left playlist sidebar scrolling (also works when narrow drawer is open)
    if (((!state_.sidebar_collapsed && layout.width >= 760.f) || state_.drawer_open) && !state_.lyrics_open && layout.sidebar.contains(x, y)) {
        float max_s = compute_playlist_max_scroll(state_, layout);
        animate_scroll(0, -(delta / 120.f) * 56.f, max_s);
        invalidate();
        return;
    }

    // Immersive lyrics manual scroll
    if (state_.lyrics_open) {
        if (state_.lyrics_synced) {
            state_.lyrics_scroll = std::clamp(state_.lyrics_scroll - (delta / 120.f) * 64.f, -360.f, 360.f);
            lyric_scroll_hold_ = 6.0;
        } else {
            float max_u = std::max(0.f, static_cast<float>(state_.lyrics.size()) * 64.f);
            state_.lyrics_scroll = std::clamp(state_.lyrics_scroll - (delta / 120.f) * 72.f, 0.f, max_u);
        }
        invalidate();
        return;
    }

    // Favorites view scrolling
    if (state_.favorites_view) {
        float max_s = compute_detail_max_scroll(state_, layout);
        animate_scroll(4, -(delta / 120.f) * 72.f, max_s);
        invalidate();
        return;
    }

    // Ctrl + Wheel morph gesture in Level 2
    if (ctrl && state_.depth == Depth::albums) {
        if (delta < 0 && state_.album_mode == AlbumMode::coverflow) invoke(Command::toggle_morph);
        else if (delta > 0 && state_.album_mode == AlbumMode::grid) invoke(Command::toggle_morph);
        return;
    }

    if (state_.depth == Depth::albums) {
        if (state_.album_mode == AlbumMode::coverflow) {
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(now - last_wheel_).count() > 0.24 ||
                (wheel_accum_ != 0 && ((wheel_accum_ > 0) != (delta > 0)))) wheel_accum_ = 0;
            last_wheel_ = now;
            wheel_accum_ += delta;
            constexpr int kStep = WHEEL_DELTA;
            int steps = 0;
            while (std::abs(wheel_accum_) >= kStep && steps < 4) {
                const int step = wheel_accum_ < 0 ? 1 : -1;
                wheel_accum_ += step < 0 ? -kStep : kStep;
                set_coverflow_target(state_, state_.cf.target + step, false);
                ++steps;
            }
            if (steps > 0) invalidate();
        } else {
            float max_s = compute_grid_max_scroll(state_, layout);
            animate_scroll(1, -(delta / 120.f) * 86.f, max_s);
            invalidate();
        }
    } else if (state_.detail_album()) {
        float max_s = compute_detail_max_scroll(state_, layout);
        animate_scroll(2, -(delta / 120.f) * 72.f, max_s);
        invalidate();
    }
}

void NativeView::on_hwheel(int delta, float x, float y) {
    if (delta == 0) return;
    if (state_.cover_lightbox_open) {
        if (state_.cover_lightbox_count > 1) {
            invoke(delta > 0 ? Command::lightbox_next : Command::lightbox_prev);
        }
        return;
    }
    if (state_.vol_open || state_.queue_open || state_.search_open || state_.signal_path_open ||
        state_.favorites_view || state_.amber_focus_lyrics || state_.lyrics_open) return;
    if (state_.depth != Depth::albums || state_.album_mode != AlbumMode::coverflow || state_.albums.empty()) return;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float width = (rc.right - rc.left) * 96.f / dpi();
    const float height = (rc.bottom - rc.top) * 96.f / dpi();
    if (state_.amber_dashboard) {
        const AmberLayout dashboard = compute_amber_layout(width, height, state_);
        if (width < kAmberRailWidth && state_.drawer_open && dashboard.playlist_panel.contains(x, y)) return;
        if (!dashboard.main_panel.empty() && !dashboard.main_panel.contains(x, y)) return;
        host_->cancel_pending_navigation();
    } else {
        const Layout layout = compute_layout(width, height, state_);
        if (!layout.main_stage.contains(x, y)) return;
    }

    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double>(now - last_hwheel_).count() > 0.28 ||
        (hwheel_accum_ != 0 && ((hwheel_accum_ > 0) != (delta > 0)))) hwheel_accum_ = 0;
    last_hwheel_ = now;
    hwheel_accum_ += delta;
    constexpr int kStep = WHEEL_DELTA;
    int steps = 0;
    while (std::abs(hwheel_accum_) >= kStep && steps < 4) {
        const bool go_next = hwheel_accum_ > 0;
        hwheel_accum_ += go_next ? -kStep : kStep;
        if (state_.amber_dashboard) {
            invoke(go_next ? Command::coverflow_next : Command::coverflow_prev);
        } else {
            set_coverflow_target(state_, state_.cf.target + (go_next ? 1 : -1), false);
            invalidate();
        }
        ++steps;
    }
}

void NativeView::on_keydown(WPARAM vk, bool is_repeat) {
    scroll_motion_ = {};
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool win_key = ((GetKeyState(VK_LWIN) & 0x8000) != 0) || ((GetKeyState(VK_RWIN) & 0x8000) != 0);

    if (state_.creating_playlist) {
        if (vk == VK_RETURN) {
            invoke(Command::commit_new_playlist);
        } else if (vk == VK_ESCAPE) {
            invoke(Command::cancel_new_playlist);
        } else if (vk == VK_BACK && !state_.create_playlist_text.empty()) {
            state_.create_playlist_text.pop_back();
            if (playlist_editor_) {
                playlist_editor_syncing_ = true;
                SetWindowTextW(playlist_editor_, state_.create_playlist_text.c_str());
                playlist_editor_syncing_ = false;
            }
            invalidate();
        }
        return;
    }
    if (state_.renaming_playlist) {
        if (vk == VK_RETURN) {
            invoke(Command::commit_rename_playlist);
        } else if (vk == VK_ESCAPE) {
            invoke(Command::cancel_rename_playlist);
        } else if (vk == VK_BACK && !state_.rename_playlist_text.empty()) {
            state_.rename_playlist_text.pop_back();
            if (playlist_editor_) {
                playlist_editor_syncing_ = true;
                SetWindowTextW(playlist_editor_, state_.rename_playlist_text.c_str());
                playlist_editor_syncing_ = false;
            }
            invalidate();
        }
        return;
    }

    if (vk == VK_TAB && !ctrl && !alt && !win_key) {
        auto targets = keyboard_targets();
        if (!targets.empty()) {
            auto it = std::find_if(targets.begin(), targets.end(), [&](const Hit& h) {
                return h.command == state_.focus_command && h.index == state_.focus_index;
            });
            bool reverse = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            int next = it == targets.end() ? (reverse ? static_cast<int>(targets.size()) - 1 : 0) :
                mod_int(static_cast<int>(it - targets.begin()) + (reverse ? -1 : 1), static_cast<int>(targets.size()));
            state_.focus_command = targets[next].command;
            state_.focus_index = targets[next].index;
            state_.keyboard_focus_visible = true;
            invalidate();
        }
        return;
    }
    if (state_.queue_open && ctrl && !alt && !shift && !win_key && (vk == VK_UP || vk == VK_DOWN)) {
        const int row = state_.selected_queue_index;
        if (row >= 0 && static_cast<size_t>(row) < state_.queue.size())
            invoke(vk == VK_UP ? Command::queue_move_up : Command::queue_move_down, state_.queue[row].entry_id);
        return;
    }
    const bool track_keys = state_.track_list_focused();
    if (track_keys && vk == 'C' && ctrl && !shift && !alt && !win_key && host_->is_real_host()) {
        if (!is_repeat && state_.focused_track_index >= 0)
            invoke(Command::track_copy, static_cast<size_t>(state_.focused_track_index));
        return;
    }
    if (track_keys && !alt && !win_key && ctrl && !shift && vk == 'A') {
        if (!is_repeat) {
            if (is_track_row(state_.focus_command)) state_.focused_track_index = static_cast<int>(state_.focus_index);
            state_.select_all_tracks();
            focus_track_row();
        }
        invalidate();
        return;
    }
    if (track_keys && !alt && !win_key && !ctrl && shift && vk == VK_RETURN) {
        const int row = state_.focused_track_index;
        if (!is_repeat && row >= 0) invoke(Command::track_enqueue, static_cast<size_t>(row));
        return;
    }
    if (track_keys && vk == VK_RETURN && !ctrl && !alt && !win_key && state_.focus_command != Command::track_fav) {
        const int row = state_.focus_command == Command::none ? state_.focused_track_index : static_cast<int>(state_.focus_index);
        if (!is_repeat && row >= 0 && !renderer_.browsing_content_hidden())
            invoke(Command::track_play, static_cast<size_t>(row));
        return;
    }
    const auto space_activates_focus = [&]() {
        if (!state_.keyboard_focus_visible) return false;
        switch (state_.focus_command) {
        case Command::none:
        case Command::track_select:
        case Command::fav_track_select:
        case Command::queue_select:
        case Command::grid_card:
        case Command::coverflow_slot:
        case Command::select_playlist:
            return false;
        default:
            return true;
        }
    };
    if ((vk == VK_RETURN || (vk == VK_SPACE && space_activates_focus())) &&
        state_.focus_command != Command::none && !ctrl && !alt && !win_key) {
        auto targets = keyboard_targets();
        auto it = std::find_if(targets.begin(), targets.end(), [&](const Hit& h) {
            return h.command == state_.focus_command && h.index == state_.focus_index;
        });
        if (it != targets.end() && !is_repeat) {
            auto cmd = it->command;
            if (cmd == Command::track_select) cmd = Command::track_play;
            if (cmd == Command::fav_track_select) cmd = Command::fav_track_play;
            if (cmd == Command::queue_select) cmd = Command::queue_play;
            invoke(cmd, it->index);
        }
        return;
    }
    const int track_cursor = is_track_row(state_.focus_command) ? static_cast<int>(state_.focus_index) : state_.focused_track_index;
    if (vk == VK_ESCAPE || vk == VK_UP || vk == VK_DOWN) state_.focus_command = Command::none;
    if (vk == VK_PROCESSKEY) return;
    if (state_.cover_lightbox_open) {
        if (!ctrl && !alt && !win_key) {
            if (vk == VK_LEFT) invoke(Command::lightbox_prev);
            else if (vk == VK_RIGHT) invoke(Command::lightbox_next);
            else if (vk == VK_ESCAPE) invoke(Command::toggle_cover_lightbox);
            else if (vk == VK_SPACE && !is_repeat) invoke(Command::play_pause);
        }
        return;
    }
    const bool typeahead_active = !typeahead_query_.empty() && (state_.visual_time - typeahead_last_time_) <= 0.9;
    if (vk == 'T' && !ctrl && !alt && !win_key && !is_repeat && !typeahead_active &&
        !state_.search_open && !state_.creating_playlist && !state_.renaming_playlist) {
        invoke(Command::cycle_theme);
        return;
    }
    if (vk == VK_BACK && !ctrl && !alt && !win_key &&
        !state_.creating_playlist && !state_.renaming_playlist && !state_.search_open) {
        if (typeahead_active) {
            typeahead_query_.pop_back();
            typeahead_last_time_ = state_.visual_time;
            state_.typeahead_preview = typeahead_query_;
            state_.typeahead_preview_until = typeahead_query_.empty() ? 0.0 : (state_.visual_time + 1.15);
            invalidate();
            return;
        }
        if (!state_.queue_open && !state_.vol_open && !state_.drawer_open && !state_.amber_focus_lyrics && !state_.lyrics_open && !is_repeat) {
            if (state_.favorites_view) { invoke(Command::toggle_favorites_view); return; }
            if (state_.depth == Depth::tracks) { invoke(Command::back_to_albums); return; }
        }
    }
    if (alt && vk == VK_LEFT && !ctrl && !win_key && !is_repeat &&
        !state_.creating_playlist && !state_.renaming_playlist && !state_.queue_open && !state_.vol_open && !state_.drawer_open) {
        if (state_.amber_focus_lyrics) { invoke(Command::amber_stage); return; }
        if (state_.favorites_view) { invoke(Command::toggle_favorites_view); return; }
        if (state_.depth == Depth::tracks) { invoke(Command::back_to_albums); return; }
    }

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float key_w = (rc.right - rc.left) * 96.f / dpi();
    const float key_h = (rc.bottom - rc.top) * 96.f / dpi();
    Layout layout = state_.amber_dashboard ? Layout{.width = std::max(320.f, key_w), .height = std::max(280.f, key_h)} : compute_layout(key_w, key_h, state_);

    if (state_.search_open && state_.amber_dashboard) {
        if (vk == VK_ESCAPE) {
            invoke(Command::close_search);
            return;
        }
        if (ctrl && !alt && !win_key && !is_repeat && (vk == 'K' || vk == 'F')) {
            if (vk == 'K') invoke(Command::close_search);
            else if (search_editor_ && IsWindow(search_editor_)) {
                SetFocus(search_editor_);
                SendMessageW(search_editor_, EM_SETSEL, 0, -1);
            }
            return;
        }
        if (vk == VK_DOWN || vk == VK_UP) {
            const int n = static_cast<int>(state_.search_results.size());
            if (n > 0) {
                int next = state_.search_selected;
                if (next < 0) next = 0;
                else next = (next + (vk == VK_DOWN ? 1 : -1) + n) % n;
                state_.search_selected = next;
                ensure_search_selection_visible();
                invalidate();
            }
            return;
        }
        if (vk == VK_RETURN && !is_repeat) {
            if (state_.search_selected >= 0 &&
                static_cast<size_t>(state_.search_selected) < state_.search_results.size()) {
                invoke(Command::search_activate, static_cast<size_t>(state_.search_selected), shift ? 1.f : 0.f);
            }
            return;
        }
        if (vk == VK_BACK && !ctrl && !alt && !win_key && !state_.search_query.empty()) {
            state_.search_query.pop_back();
            state_.search_scroll = 0.f;
            update_search_results(state_);
            if (search_editor_ && IsWindow(search_editor_)) {
                search_editor_syncing_ = true;
                SetWindowTextW(search_editor_, state_.search_query.c_str());
                search_editor_syncing_ = false;
            }
            invalidate();
            return;
        }
        return;
    }

    if (ctrl && (vk == 'F' || vk == 'K') && state_.amber_dashboard && !alt && !win_key && !is_repeat &&
        !state_.creating_playlist && !state_.renaming_playlist) {
        invoke(Command::open_search);
        return;
    }

    if (ctrl && vk == 'M' && state_.amber_dashboard && !alt && !win_key && !is_repeat &&
        !state_.creating_playlist && !state_.renaming_playlist && !state_.search_open) {
        invoke(Command::toggle_mini_mode);
        return;
    }
    if (ctrl && vk == 'L' && state_.amber_dashboard && !state_.amber_focus_lyrics &&
        !state_.creating_playlist && !state_.renaming_playlist && !is_repeat) {
        invoke(Command::locate_now_playing);
        return;
    }
    if (ctrl && !alt && !win_key && !is_repeat &&
        !state_.creating_playlist && !state_.renaming_playlist) {
        if (vk == 'Z') {
            invoke(shift ? Command::redo_playlist : Command::undo_playlist);
            return;
        }
        if (vk == 'Y' && !shift) {
            invoke(Command::redo_playlist);
            return;
        }
    }

    if (ctrl && vk == 'N') {
        if (state_.amber_dashboard) {
            if (!state_.creating_playlist) invoke(Command::open_new_playlist);
            return;
        }
        if (layout.width < 760.f) state_.drawer_open = true;
        else state_.sidebar_collapsed = false;
        state_.renaming_playlist = false;
        state_.creating_playlist = true;
        state_.create_playlist_text.clear();
        invalidate();
        return;
    }

    if (vk == VK_APPS || (vk == VK_F10 && (GetKeyState(VK_SHIFT) & 0x8000))) {
        SendMessageW(hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd_), MAKELPARAM(-1, -1));
        return;
    }
    if (vk == VK_F2 && !ctrl && !alt && !win_key && !state_.queue_open && !state_.vol_open && !state_.search_open &&
        state_.playlist_index < state_.playlists.size()) {
        invoke(Command::begin_rename_playlist, state_.focus_command == Command::select_playlist ? state_.focus_index : state_.playlist_index);
        return;
    }

    if (vk == VK_ESCAPE) {
        if (album_drag_armed_ || state_.drag_album_index >= 0) {
            cancel_album_drag();
            return;
        }
        if (track_drag_armed_ || pl_drag_armed_ || queue_drag_armed_ || cf_drag_armed_ ||
            state_.scrubbing || state_.vol_dragging || state_.active_scrollbar != ScrollTarget::none ||
            amber_overview_scroll_drag_) {
            if (hwnd_ && GetCapture() == hwnd_) ReleaseCapture();
            state_.press_command = Command::none;
            state_.scrubbing = state_.vol_dragging = false;
            state_.scrub_hover_ratio = -1.f;
            scrollbar_drag_offset_ = -1.f;
            last_queue_press_ = 0;
            state_.active_scrollbar = ScrollTarget::none;
            state_.cf.dragging = false;
            cf_drag_armed_ = cf_drag_moved_ = pl_drag_armed_ = pl_drag_moved_ = false;
            queue_drag_armed_ = queue_drag_moved_ = track_drag_armed_ = track_drag_moved_ = false;
            state_.drag_pl_index = state_.drag_pl_insert = -1;
            state_.drag_queue_entry = 0;
            state_.drag_queue_insert = -1;
            state_.drag_track_row = state_.drag_track_playlist = state_.drag_track_insert = -1;
            amber_overview_scroll_drag_ = false;
            invalidate();
            return;
        }
        if (state_.cover_lightbox_open || state_.signal_path_open) {
            dismiss_popovers();
            invalidate();
            return;
        }
        if (state_.amber_dashboard && (state_.queue_open || state_.vol_open)) {
            dismiss_popovers();
        } else if (amber_fullscreen_active_) {
            toggle_amber_fullscreen();
        } else if (state_.amber_focus_lyrics) {
            state_.amber_focus_lyrics = false;
            host_->cancel_pending_navigation();
        } else if (state_.drawer_open) {
            state_.drawer_open = false;
            state_.creating_playlist = false;
            state_.renaming_playlist = false;
        } else if (state_.queue_open || state_.vol_open) {
            dismiss_popovers();
        } else if (state_.lyrics_open) {
            state_.lyrics_open = false;
            update_fluid_target(state_);
        } else if (state_.favorites_view) {
            state_.favorites_view = false;
        } else if (state_.depth == Depth::tracks) {
            back_to_albums();
        } else if (state_.is_list_view() && (!state_.selected_track_rows.empty() || state_.focused_track_index >= 0)) {
            state_.focus_track(-1);
        } else if (!state_.amber_dashboard && state_.album_mode == AlbumMode::grid) {
            invoke(Command::toggle_morph);
        }
        invalidate();
        return;
    }

    if (state_.amber_dashboard && !ctrl && !win_key && !is_repeat &&
        (vk == VK_F11 || (alt && vk == VK_RETURN))) {
        invoke(Command::amber_fullscreen);
        return;
    }
    if (state_.amber_dashboard && state_.vol_open && !ctrl && !alt && !win_key) {
        if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END) {
            const float next = vk == VK_HOME ? 0.f : vk == VK_END ? 1.f :
                std::clamp(state_.playback.volume + (vk == VK_LEFT || vk == VK_DOWN ? -.05f : .05f), 0.f, 1.f);
            host_->execute(Command::set_volume, 0, next, state_, hwnd_, POINT{0, 0});
            invalidate();
        } else if (vk == VK_RETURN && !is_repeat) invoke(Command::toggle_mute);
        else if (vk == VK_SPACE && !is_repeat) invoke(Command::play_pause);
        return;
    }

    if (state_.amber_dashboard && vk == VK_F5 && !ctrl && !alt && !win_key && !is_repeat) {
        invoke(Command::amber_stage);
        return;
    }

    if (state_.amber_dashboard && layout.width < kAmberRailWidth && state_.drawer_open &&
        !state_.amber_focus_lyrics && !state_.queue_open && !ctrl && !alt && !win_key) {
        const AmberLayout dashboard = compute_amber_layout(layout.width, layout.height, state_);
        if (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT) {
            const int direction = vk == VK_UP || vk == VK_PRIOR ? 1 : -1;
            const int steps = vk == VK_PRIOR || vk == VK_NEXT ? 4 : 1;
            on_wheel(direction * steps * WHEEL_DELTA, false, dashboard.playlist_rows.cx(), dashboard.playlist_rows.cy());
        } else if (vk == VK_HOME || vk == VK_END) {
            state_.playlist_scroll = vk == VK_HOME ? 0.f : std::max(0.f,
                state_.playlists.size() * dashboard.playlist_step - dashboard.playlist_rows.h);
            invalidate();
        } else if (vk == VK_SPACE && !is_repeat) invoke(Command::play_pause);
        return;
    }

    if (state_.amber_dashboard && state_.amber_focus_lyrics && !state_.queue_open && !ctrl && !alt && !win_key) {
        const AmberLayout dashboard = compute_amber_layout(layout.width, layout.height, state_);
        if (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT) {
            const int direction = vk == VK_UP || vk == VK_PRIOR ? 1 : -1;
            const int steps = vk == VK_PRIOR || vk == VK_NEXT ? 3 : 1;
            on_wheel(direction * steps * WHEEL_DELTA, false, dashboard.lyrics_stage.cx(), dashboard.lyrics_stage.cy());
        } else if (vk == VK_SPACE && !is_repeat) {
            invoke(Command::play_pause);
        } else if ((vk == VK_LEFT || vk == VK_RIGHT) && state_.playback.duration > .5) {
            const double elapsed = std::clamp(state_.playback.elapsed + (vk == VK_RIGHT ? 5.0 : -5.0), 0.0, state_.playback.duration - .5);
            host_->execute(Command::seek_ratio, 0, static_cast<float>(elapsed / state_.playback.duration), state_, hwnd_, POINT{0, 0});
            invalidate();
        }
        return;
    }

    if (!ctrl && !alt && !win_key && (state_.queue_open || (state_.amber_dashboard && !state_.amber_focus_lyrics))) {
        const AmberLayout dashboard = compute_amber_layout(layout.width, layout.height, state_);
        const bool queue = state_.queue_open;
        if (queue || !dashboard.track_rows.empty()) {
            const bool fav = !queue && state_.favorites_view;
            const bool list_view = !queue && !fav && state_.is_list_view();
            if (!queue && !fav && !list_view) select_dashboard_album(state_);
            const Album* album = (fav || list_view) ? nullptr : state_.detail_album();
            const size_t count = queue ? state_.queue.size()
                : fav ? state_.favorite_list.size()
                : list_view ? flat_playlist_tracks(state_).size()
                : album ? album->tracks.size() : 0;
            int& selected = queue ? state_.selected_queue_index
                : fav ? state_.selected_fav_index : state_.focused_track_index;
            float& scroll = queue ? state_.queue_scroll
                : fav ? state_.fav_scroll
                : list_view ? state_.list_scroll : state_.detail_scroll;
            const Rect viewport = queue ? (state_.amber_dashboard ? dashboard.queue_rows : layout.queue_list) : dashboard.track_rows;
            const float step = queue ? (state_.amber_dashboard ? dashboard.queue_step : layout.rows.queue) : dashboard.track_step;
            if (count && (vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT)) {
                int next = !fav && !queue ? track_cursor : selected;
                if (vk == VK_HOME) next = 0;
                else if (vk == VK_END) next = static_cast<int>(count) - 1;
                else if (next < 0) next = vk == VK_UP || vk == VK_PRIOR ? static_cast<int>(count) - 1 : 0;
                else if (!queue && !fav && !list_view && album && (vk == VK_PRIOR || vk == VK_NEXT)) {
                    const auto& offsets = amber_detail_track_layout(*album, step).offsets;
                    const auto end = offsets.end() - 1;
                    next = std::min(next, static_cast<int>(count) - 1);
                    const float page = std::max(step, viewport.h);
                    if (vk == VK_PRIOR) {
                        const auto row = std::lower_bound(offsets.begin(), end, offsets[next] - page);
                        next = std::min(next - 1, static_cast<int>(row - offsets.begin()));
                    } else {
                        const auto row = std::upper_bound(offsets.begin(), end, offsets[next] + page);
                        next = std::max(next + 1, static_cast<int>(row - offsets.begin()) - 1);
                    }
                } else {
                    const int page = std::max(1, static_cast<int>(viewport.h / step));
                    next += vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : vk == VK_PRIOR ? -page : page;
                }
                next = std::clamp(next, 0, static_cast<int>(count) - 1);
                if (!fav && !queue) state_.select_track_row(static_cast<size_t>(next), false, shift);
                else selected = next;
                const float top = (!queue && !fav && !list_view && album)
                    ? amber_detail_track_y(*album, static_cast<size_t>(selected), step) : (selected * step);
                const float maximum = queue ? std::max(0.f, static_cast<float>(count) * step - viewport.h + 12.f) : compute_detail_max_scroll(state_, dashboard);
                if (top < scroll) scroll = top;
                else if (top + step > scroll + viewport.h) scroll = top + step - viewport.h;
                scroll = std::clamp(scroll, 0.f, maximum);
                if (queue) {
                    state_.focus_command = Command::queue_select;
                    state_.focus_index = state_.queue[selected].entry_id;
                } else if (!fav) focus_track_row();
                else state_.focus_command = Command::none;
                invalidate();
                return;
            }
            if (selected >= 0 && static_cast<size_t>(selected) < count && !is_repeat) {
                if (vk == VK_RETURN) {
                    invoke(queue ? Command::queue_play : fav ? Command::fav_track_play : Command::track_play,
                           queue ? state_.queue[selected].entry_id : static_cast<size_t>(selected));
                    return;
                }
                if (queue && vk == VK_DELETE) {
                    const int prev_selected = selected;
                    invoke(Command::queue_remove, state_.queue[selected].entry_id);
                    if (state_.queue.empty()) {
                        state_.selected_queue_index = -1;
                        state_.queue_scroll = 0.f;
                        if (state_.focus_command == Command::queue_select || state_.focus_command == Command::queue_play) {
                            state_.focus_command = Command::none;
                            state_.focus_index = 0;
                        }
                    } else {
                        state_.selected_queue_index = std::clamp(prev_selected, 0, static_cast<int>(state_.queue.size()) - 1);
                        const float max_q = std::max(0.f, static_cast<float>(state_.queue.size()) * step - viewport.h + 12.f);
                        state_.queue_scroll = std::clamp(state_.queue_scroll, 0.f, max_q);
                        if (state_.focus_command == Command::queue_select || state_.focus_command == Command::queue_play) {
                            state_.focus_index = state_.queue[static_cast<size_t>(state_.selected_queue_index)].entry_id;
                        }
                    }
                    invalidate();
                    return;
                }
            }
        }
    }

    // Track list keyboard navigation (Up/Down select, Enter plays) — legacy non-dashboard path only
    if (!state_.amber_dashboard && !state_.lyrics_open && !state_.queue_open && (state_.favorites_view || state_.depth == Depth::tracks)) {
        if (state_.favorites_view) {
            const auto& favs = collect_favorite_tracks(state_);
            if (!favs.empty()) {
                if (vk == VK_UP || vk == VK_DOWN) {
                    int n = static_cast<int>(favs.size());
                    int cur = state_.selected_fav_index;
                    if (cur < 0) cur = (vk == VK_DOWN) ? 0 : (n - 1);
                    else cur = std::clamp(cur + (vk == VK_DOWN ? 1 : -1), 0, n - 1);
                    state_.selected_fav_index = cur;
                    float row_y = cur * layout.rows.favorite;
                    if (row_y < state_.fav_scroll) state_.fav_scroll = row_y;
                    else if (row_y + layout.rows.favorite > state_.fav_scroll + layout.favorite_list.h) {
                        state_.fav_scroll = std::max(0.f, row_y + layout.rows.favorite - layout.favorite_list.h);
                    }
                    invalidate();
                    return;
                } else if (vk == VK_RETURN && state_.selected_fav_index >= 0 &&
                           static_cast<size_t>(state_.selected_fav_index) < favs.size()) {
                    invoke(Command::fav_track_play, static_cast<size_t>(state_.selected_fav_index));
                    return;
                }
            }
        } else if (const Album* alb = state_.detail_album(); alb && !alb->tracks.empty()) {
            if (vk == VK_UP || vk == VK_DOWN) {
                int n = static_cast<int>(alb->tracks.size());
                int cur = track_cursor;
                if (cur < 0) cur = (vk == VK_DOWN) ? 0 : (n - 1);
                else cur = std::clamp(cur + (vk == VK_DOWN ? 1 : -1), 0, n - 1);
                state_.select_track_row(static_cast<size_t>(cur), false, shift);
                focus_track_row();
                float row_y = compute_detail_track_y(*alb, static_cast<size_t>(cur), state_.density);
                if (row_y < state_.detail_scroll) state_.detail_scroll = row_y;
                else if (row_y + layout.rows.track > state_.detail_scroll + layout.detail_tracks.h) {
                    state_.detail_scroll = std::max(0.f, row_y + layout.rows.track - layout.detail_tracks.h);
                }
                invalidate();
                return;
            } else if (vk == VK_RETURN && state_.focused_track_index >= 0 &&
                       static_cast<size_t>(state_.focused_track_index) < alb->tracks.size()) {
                invoke(Command::track_play, static_cast<size_t>(state_.focused_track_index));
                return;
            }
        }
    }

    if (vk == VK_SPACE && !is_repeat && !ctrl && !alt && !win_key) {
        invoke(Command::play_pause);
    } else if (vk == VK_UP && !ctrl && !alt && !win_key) {
        float next_vol = std::clamp(state_.playback.volume + 0.05f, 0.f, 1.f);
        host_->execute(Command::set_volume, 0, next_vol, state_, hwnd_, POINT{0, 0});
        invalidate();
    } else if (vk == VK_DOWN && !ctrl && !alt && !win_key) {
        float next_vol = std::clamp(state_.playback.volume - 0.05f, 0.f, 1.f);
        host_->execute(Command::set_volume, 0, next_vol, state_, hwnd_, POINT{0, 0});
        invalidate();
    } else if (!ctrl && !alt && !win_key && state_.depth == Depth::albums && !state_.favorites_view &&
               state_.album_mode == AlbumMode::coverflow && !state_.lyrics_open && !state_.amber_focus_lyrics &&
               !state_.vol_open && !state_.queue_open && !state_.search_open && !state_.cover_lightbox_open &&
               !state_.drawer_open && !state_.albums.empty()) {
        if (vk == VK_LEFT) {
            host_->cancel_pending_navigation();
            set_coverflow_target(state_, state_.cf.target - 1.0, false);
            invalidate();
        } else if (vk == VK_RIGHT) {
            host_->cancel_pending_navigation();
            set_coverflow_target(state_, state_.cf.target + 1.0, false);
            invalidate();
        } else if (vk == VK_RETURN) {
            open_album(static_cast<size_t>(state_.cf_visual_index()), !state_.amber_dashboard);
        }
    } else if (vk == VK_DELETE && !is_repeat && !ctrl && !alt && !win_key &&
               (state_.depth == Depth::tracks || state_.is_list_view()) && !state_.favorites_view && !state_.albums.empty() &&
               !state_.amber_focus_lyrics && !state_.lyrics_open && !state_.vol_open && !state_.queue_open &&
               !state_.search_open) {
        if (track_keys && state_.focused_track_index >= 0) {
            invoke(Command::delete_track, static_cast<size_t>(state_.focused_track_index));
        }
    } else if (state_.amber_dashboard && state_.depth == Depth::albums && state_.album_mode == AlbumMode::grid &&
               !state_.favorites_view && !state_.amber_focus_lyrics && !state_.vol_open && !state_.queue_open &&
               !state_.search_open && !ctrl && !alt && !win_key &&
               (vk == VK_PRIOR || vk == VK_NEXT || vk == VK_HOME || vk == VK_END)) {
        const AmberLayout dashboard = compute_amber_layout(layout.width, layout.height, state_);
        const float maximum = amber_overview_max_scroll(dashboard, state_.albums.size());
        const float page = std::max(160.f, dashboard.overview.h * 0.85f);
        if (vk == VK_HOME) state_.grid_scroll = 0.f;
        else if (vk == VK_END) state_.grid_scroll = maximum;
        else state_.grid_scroll = std::clamp(state_.grid_scroll + (vk == VK_NEXT ? page : -page), 0.f, maximum);
        invalidate();
    } else if ((vk == VK_LEFT || vk == VK_RIGHT) && !ctrl && !alt && !win_key) {
        if (state_.playback.duration > 0.5) {
            double target = std::clamp(state_.playback.elapsed + (vk == VK_RIGHT ? 5.0 : -5.0), 0.0, state_.playback.duration - 0.5);
            host_->execute(Command::seek_ratio, 0, static_cast<float>(target / state_.playback.duration), state_, hwnd_, POINT{0, 0});
            invalidate();
        }
    }
}

void NativeView::on_char(wchar_t ch) {
    if (ch < 0x20 || (playlist_editor_ && IsWindowVisible(playlist_editor_))) return;
    if (state_.search_open) {
        if (search_editor_ && IsWindowVisible(search_editor_) && GetFocus() == search_editor_) return;
        if (state_.search_query.size() < 128) {
            state_.search_query.push_back(ch);
            state_.search_scroll = 0.f;
            update_search_results(state_);
            if (search_editor_ && IsWindow(search_editor_)) {
                search_editor_syncing_ = true;
                SetWindowTextW(search_editor_, state_.search_query.c_str());
                search_editor_syncing_ = false;
            }
            invalidate();
        }
        return;
    }
    if (state_.creating_playlist) {
        if (state_.create_playlist_text.size() < 128) {
            state_.create_playlist_text.push_back(ch);
            if (playlist_editor_) {
                playlist_editor_syncing_ = true;
                SetWindowTextW(playlist_editor_, state_.create_playlist_text.c_str());
                playlist_editor_syncing_ = false;
            }
            invalidate();
        }
        return;
    }
    if (state_.renaming_playlist) {
        if (state_.rename_playlist_text.size() < 128) {
            state_.rename_playlist_text.push_back(ch);
            if (playlist_editor_) {
                playlist_editor_syncing_ = true;
                SetWindowTextW(playlist_editor_, state_.rename_playlist_text.c_str());
                playlist_editor_syncing_ = false;
            }
            invalidate();
        }
        return;
    }
    // Type-ahead quick jump in Amber dashboard album wall / CoverFlow / track detail
    if (!state_.amber_dashboard || state_.amber_focus_lyrics || state_.favorites_view ||
        state_.queue_open || state_.vol_open || state_.search_open || state_.cover_lightbox_open ||
        state_.drawer_open || ch == L' ') return;
    if ((GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return;
    const bool expired = (state_.visual_time - typeahead_last_time_) > 0.9;
    if (expired && (ch == L't' || ch == L'T')) return; // Preserve 'T' theme toggle shortcut
    if (expired) typeahead_query_.clear();
    typeahead_last_time_ = state_.visual_time;
    if (typeahead_query_.size() < 16) typeahead_query_.push_back(ch);
    state_.typeahead_preview = typeahead_query_;
    state_.typeahead_preview_until = state_.visual_time + 1.15;
    const Rect bounds = panel_client_bounds(hwnd_);
    const auto dashboard = compute_amber_layout(bounds.w, bounds.h, state_);
    bool matched = false;
    if (state_.is_list_view() && !state_.albums.empty()) {
        const size_t hit = typeahead_find_playlist_track(state_, typeahead_query_);
        if (hit != SIZE_MAX) {
            state_.focus_track(static_cast<int>(hit));
            focus_track_row();
            const float y = static_cast<float>(hit) * dashboard.track_step;
            const float max_s = compute_detail_max_scroll(state_, dashboard);
            if (y < state_.list_scroll || y + dashboard.track_step > state_.list_scroll + dashboard.track_rows.h) {
                state_.list_scroll = std::clamp(y - dashboard.track_rows.h * .25f, 0.f, max_s);
            }
            matched = true;
        }
    } else if (state_.depth == Depth::albums && !state_.albums.empty()) {
        const size_t hit = typeahead_find_album(state_, typeahead_query_);
        if (hit < state_.albums.size()) {
            if (state_.album_mode == AlbumMode::coverflow) {
                double cf_target = static_cast<double>(hit);
                if (state_.albums.size() >= 5) {
                    const int n = static_cast<int>(state_.albums.size());
                    cf_target = state_.cf.target + wrap_delta(cf_target - state_.cf.target, n);
                }
                set_coverflow_target(state_, cf_target, false);
            } else {
                const int cols = std::max(1, dashboard.overview_columns);
                const float row_h = amber_overview_row_height(dashboard);
                const float max_s = amber_overview_max_scroll(dashboard, state_.albums.size());
                state_.grid_scroll = std::clamp(static_cast<float>(hit / static_cast<size_t>(cols)) * row_h, 0.f, max_s);
            }
            state_.detail_album_index = hit;
            state_.detail_album_key = state_.albums[hit].key;
            matched = true;
        }
    } else if (state_.depth == Depth::tracks) {
        select_dashboard_album(state_);
        if (const auto* alb = state_.detail_album()) {
            const size_t hit = typeahead_find_track(*alb, typeahead_query_);
            if (hit < alb->tracks.size()) {
                state_.focus_track(static_cast<int>(hit));
                focus_track_row();
                const float y = amber_detail_track_y(*alb, hit, dashboard.track_step);
                const float max_s = compute_detail_max_scroll(state_, dashboard);
                if (y < state_.detail_scroll || y + dashboard.track_step > state_.detail_scroll + dashboard.track_rows.h) {
                    state_.detail_scroll = std::clamp(y - dashboard.track_rows.h * .25f, 0.f, max_s);
                }
                matched = true;
            }
        }
    }
    (void)matched;
    invalidate();
}

void NativeView::revoke_drag_drop() {
    clear_external_drag();
    if (drop_target_) {
        drop_target_->detach();
    }
    if (drag_drop_registered_ && hwnd_ && IsWindow(hwnd_)) {
        RevokeDragDrop(hwnd_);
        drag_drop_registered_ = false;
    }
    drop_target_.Reset();
}

void NativeView::update_external_drag(POINTL pt_screen) {
    if (!hwnd_) return;
    POINT pt{pt_screen.x, pt_screen.y};
    ScreenToClient(hwnd_, &pt);
    const float scale = 96.f / dpi();
    const float x = static_cast<float>(pt.x) * scale;
    const float y = static_cast<float>(pt.y) * scale;
    int next_pl = -1;
    if (const Hit* h = hit_test(x, y); h && h->command == Command::select_playlist &&
        h->index < state_.playlists.size()) {
        next_pl = static_cast<int>(h->index);
    }
    if (!state_.external_drag_over || state_.external_drag_playlist != next_pl) {
        state_.external_drag_over = true;
        state_.external_drag_playlist = next_pl;
        invalidate();
    }
}

void NativeView::clear_external_drag() {
    if (state_.external_drag_over || state_.external_drag_playlist != -1) {
        state_.external_drag_over = false;
        state_.external_drag_playlist = -1;
        invalidate();
    }
}

bool NativeView::handle_external_drop(IDataObject* data, POINTL pt_screen) {
    if (!data || !hwnd_) return false;
    update_external_drag(pt_screen);
    const size_t target_pl = state_.external_drag_playlist >= 0
        ? static_cast<size_t>(state_.external_drag_playlist) : SIZE_MAX;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (FAILED(data->GetData(&fmt, &stg))) return false;
    std::vector<std::filesystem::path> paths;
    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
        HDROP drop = reinterpret_cast<HDROP>(stg.hGlobal);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            if (!len) continue;
            std::wstring buf(len + 1, L'\0');
            DragQueryFileW(drop, i, buf.data(), len + 1);
            buf.resize(len);
            paths.emplace_back(std::move(buf));
        }
    }
    ReleaseStgMedium(&stg);
    clear_external_drag();
    if (!paths.empty()) {
        host_->import_paths(paths, state_, hwnd_, target_pl);
        invalidate();
        return true;
    }
    return false;
}

void NativeView::on_drop_files(HDROP drop) {
    UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
    std::vector<std::filesystem::path> paths;
    paths.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(drop, i, nullptr, 0);
        if (!len) continue;
        std::wstring buf(len + 1, L'\0');
        DragQueryFileW(drop, i, buf.data(), len + 1);
        buf.resize(len);
        paths.emplace_back(std::move(buf));
    }
    DragFinish(drop);
    if (!paths.empty()) {
        host_->import_paths(paths, state_, hwnd_);
        invalidate();
    }
}

LRESULT CALLBACK NativeView::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    NativeView* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<NativeView*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<NativeView*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_message(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT NativeView::handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (measuring_ && !pending_input_.time_since_epoch().count() &&
        (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEWHEEL || msg == WM_KEYDOWN)) {
        pending_input_ = std::chrono::steady_clock::now();
    }
    if (taskbar_created_msg_ && msg == taskbar_created_msg_) {
        taskbar_buttons_added_ = false;
        init_taskbar();
        last_taskbar_state_ = -1;
        sync_taskbar_progress();
        return 0;
    }
    switch (msg) {
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            LPCWSTR cursor = IDC_ARROW;
            if (pl_drag_moved_ || queue_drag_moved_) {
                cursor = IDC_SIZENS;
            } else if (album_drag_moved_) {
                cursor = IDC_SIZEALL;
            } else if (track_drag_moved_) {
                cursor = state_.drag_track_playlist >= 0 ? IDC_HAND : IDC_SIZEALL;
            } else if (cf_drag_moved_) {
                cursor = IDC_SIZEWE;
            } else if (state_.scrubbing || state_.vol_dragging || state_.active_scrollbar != ScrollTarget::none ||
                       (state_.hover_command != Command::none && state_.hover_command != Command::close_popovers)) {
                cursor = IDC_HAND;
            }
            SetCursor(LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        break;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTTAB | DLGC_WANTCHARS;
    case WM_SETFOCUS:
        panel_focused_ = true;
        invalidate();
        return 0;
    case WM_KILLFOCUS:
        panel_focused_ = false;
        host_->update_ui_selection(nullptr);
        state_.focus_command = Command::none;
        invalidate();
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lp) == hwnd_) return 0;
        state_.press_command = Command::none;
        state_.scrubbing = state_.vol_dragging = false;
        state_.scrub_hover_ratio = -1.f;
        scrollbar_drag_offset_ = -1.f;
        last_queue_press_ = 0;
        state_.active_scrollbar = ScrollTarget::none;
        state_.cf.dragging = false;
        cf_drag_armed_ = cf_drag_moved_ = pl_drag_armed_ = pl_drag_moved_ = false;
        queue_drag_armed_ = queue_drag_moved_ = track_drag_armed_ = track_drag_moved_ = false;
        album_drag_armed_ = album_drag_moved_ = false;
        state_.drag_pl_index = state_.drag_pl_insert = -1;
        state_.drag_queue_entry = 0;
        state_.drag_queue_insert = -1;
        state_.drag_track_row = state_.drag_track_playlist = state_.drag_track_insert = -1;
        state_.drag_album_index = state_.drag_album_insert = -1;
        amber_overview_scroll_drag_ = false;
        invalidate();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE: {
        unsigned w = LOWORD(lp), h = HIWORD(lp);
        if (w > 0 && h > 0) {
            if (enforce_min_size_ && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)) {
                sync_root_minmax_hook();
            }
            renderer_.resize(w, h);
            if (hwnd_ && state_.depth == Depth::tracks) reflow_detail_scroll(state_, panel_client_bounds(hwnd_));
            update_playlist_editor();
            update_search_editor();
            invalidate();
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        if (enforce_min_size_) {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            if (mmi) {
                SIZE min_sz = min_track_size_px();
                const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
                if (!(style & WS_CHILD)) {
                    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                    RECT rc{0, 0, min_sz.cx, min_sz.cy};
                    const UINT wdpi = static_cast<UINT>(std::lround(dpi()));
                    if (AdjustWindowRectExForDpi(&rc, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(ex_style), wdpi)) {
                        min_sz.cx = rc.right - rc.left;
                        min_sz.cy = rc.bottom - rc.top;
                    }
                }
                mmi->ptMinTrackSize.x = std::max(mmi->ptMinTrackSize.x, min_sz.cx);
                mmi->ptMinTrackSize.y = std::max(mmi->ptMinTrackSize.y, min_sz.cy);
                return 0;
            }
        }
        break;
    }
    case WM_DPICHANGED: {
        if (amber_fullscreen_active_) {
            HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(mon, &mi)) {
                SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                             mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                             SWP_NOACTIVATE);
            }
        } else {
            auto* suggested = reinterpret_cast<RECT*>(lp);
            if (suggested && !(GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD)) {
                SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        update_playlist_editor();
        update_search_editor();
        if (on_size_limits_changed_) on_size_limits_changed_();
        invalidate();
        return 0;
    }
    case 0x02E3: // WM_DPICHANGED_AFTERPARENT
        update_playlist_editor();
        update_search_editor();
        if (on_size_limits_changed_) on_size_limits_changed_();
        invalidate();
        return 0;
    case WM_TIMER:
        if (wp == kDwmSyncTimerId) {
            KillTimer(hwnd_, kDwmSyncTimerId);
            dwm_synced_ = false;
            sync_dwm_caption(false);
            return 0;
        }
        if (wp == kTimerId) {
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - last_tick_).count();
            last_tick_ = now;
            if (!is_visible()) {
                was_visible_ = false;
                if (browse_settle_ > 0.0) {
                    browse_settle_ = 0.0;
                    host_->save_browse(state_);
                }
                if (state_.status_notice_timer > 0.0) {
                    state_.status_notice_timer = std::max(0.0, state_.status_notice_timer - dt);
                    if (state_.status_notice_timer <= 0.0) state_.status_notice.clear();
                }
                if (state_.hover_command != Command::none) {
                    state_.hover_command = Command::none;
                    state_.hover_dwell = 0.0;
                }
                if (!state_.typeahead_preview.empty()) {
                    state_.typeahead_preview.clear();
                }
                for (auto& m : scroll_motion_) m.active = false;
                if (taskbar_ && !(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)) {
                    host_->tick(state_, dt);
                    sync_taskbar_progress();
                }
                update_timer();
                return 0;
            }
            if (!was_visible_) {
                dirty_ = true;
                was_visible_ = true;
            }
            const bool animating_before_step = is_animating();
            step(dt);
            // Let WM_PAINT merge timer, input and worker invalidations into one frame.
            if (dirty_ || animating_before_step || is_animating()) InvalidateRect(hwnd_, nullptr, FALSE);
            update_timer();
            return 0;
        }
        break;
    case kHostNotifyMessage: {
        const bool prev_light_theme = resolve_theme_palette(state_).light;
        host_->tick(state_, 0.0);
        if (resolve_theme_palette(state_).light != prev_light_theme) {
            dwm_synced_ = false;
            if (hwnd_) SetTimer(hwnd_, kDwmSyncTimerId, 110, nullptr);
        }
        if (!is_visible() && taskbar_ && !(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)) {
            sync_taskbar_progress();
        }
        invalidate();
        return 0;
    }
    case WM_PAINT: {
        // Advance animations, host state & child EDIT positioning BEFORE BeginPaint so any SetFocus/InvalidateRect
        // is validated by BeginPaint rather than triggering a redundant back-to-back WM_PAINT.
        if (is_visible() && is_animating()) {
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
            if (elapsed >= 0.012) {
                last_tick_ = now;
                step(std::min(elapsed, 0.032));
            }
        }
        const bool vis = is_visible();
        if (vis) {
            update_playlist_editor();
            update_search_editor();
        }
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        if (vis) {
            render_frame_only();
        }
        EndPaint(hwnd, &ps);
        if (vis && hwnd_) {
            sync_dwm_caption(false);
            sync_taskbar_progress();
        }
        return 0;
    }
    case WM_SHOWWINDOW:
        if (wp) {
            last_tick_ = std::chrono::steady_clock::now();
            invalidate();
        }
        break;
    case WM_MOUSEMOVE: {
        float x = 0.f, y = 0.f;
        dip_point(lp, x, y);
        on_mouse_move(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_mouse_ = false;
        state_.mouse_x = -400.f;
        state_.mouse_y = -400.f;
        state_.hover_command = Command::none;
        state_.hover_index = 0;
        state_.hover_rect = Rect{};
        state_.hover_dwell = 0.0;
        state_.cf.hovering = false;
        state_.cf.tilt_x = 0.f;
        state_.cf.tilt_y = 0.f;
        state_.scrub_hover_ratio = -1.f;
        if (state_.hovered_wall_album != -1) {
            state_.hovered_wall_album = -1;
            update_fluid_target(state_);
        }
        invalidate();
        return 0;
    case WM_LBUTTONDOWN: {
        float x = 0.f, y = 0.f;
        dip_point(lp, x, y);
        on_lbutton_down(x, y, wp);
        return 0;
    }
    case WM_LBUTTONUP: {
        float x = 0.f, y = 0.f;
        dip_point(lp, x, y);
        on_lbutton_up(x, y);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        float x = 0.f, y = 0.f;
        dip_point(lp, x, y);
        on_lbutton_dblclk(x, y, wp);
        return 0;
    }
    case WM_RBUTTONUP: {
        float x = 0.f, y = 0.f;
        dip_point(lp, x, y);
        on_rbutton_up(x, y, (wp & MK_SHIFT) != 0);
        return 0;
    }
    case WM_CONTEXTMENU: {
        if (GET_X_LPARAM(lp) == -1 && GET_Y_LPARAM(lp) == -1) {
            const bool full_native_menu = (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000);
            Command command = state_.focus_command;
            size_t index = state_.focus_index;
            if (command == Command::none) {
                if (state_.queue_open && state_.selected_queue_index >= 0 &&
                    static_cast<size_t>(state_.selected_queue_index) < state_.queue.size()) {
                    command = Command::queue_select;
                    index = state_.queue[state_.selected_queue_index].entry_id;
                } else if (!state_.queue_open && !state_.amber_focus_lyrics && state_.favorites_view && state_.selected_fav_index >= 0) {
                    command = Command::fav_track_select;
                    index = static_cast<size_t>(state_.selected_fav_index);
                } else if (!state_.queue_open && !state_.favorites_view && !state_.amber_focus_lyrics &&
                           (state_.depth == Depth::tracks || state_.is_list_view()) && state_.focused_track_index >= 0) {
                    command = Command::track_select;
                    index = static_cast<size_t>(state_.focused_track_index);
                } else {
                    command = Command::select_playlist;
                    index = state_.playlist_index;
                }
            }
            const auto found = std::find_if(hits_.begin(), hits_.end(), [&](const Hit& hit) {
                return hit.command == command && hit.index == index;
            });
            if (found != hits_.end()) on_rbutton_up(found->rect.cx(), found->rect.cy(), full_native_menu);
            else if (!state_.cover_lightbox_open && command == Command::track_select && state_.track_row_selected(index) &&
                     (state_.depth == Depth::tracks || state_.is_list_view()) && !state_.favorites_view && !state_.queue_open && !state_.vol_open &&
                     !state_.search_open && !state_.amber_focus_lyrics && !state_.lyrics_open && !state_.drawer_open &&
                     !renderer_.browsing_transition_active()) {
                const Rect bounds = panel_client_bounds(hwnd_);
                const Rect rows = state_.amber_dashboard ? compute_amber_layout(bounds.w, bounds.h, state_).track_rows
                                                         : compute_layout(bounds.w, bounds.h, state_).detail_tracks;
                if (!rows.empty()) {
                    std::weak_ptr<int> alive = lifetime_;
                    host_->execute(Command::track_context, index, full_native_menu, state_, hwnd_, dip_to_screen(rows.cx(), rows.cy()));
                    if (!alive.expired() && hwnd_) invalidate();
                }
            }
        } else {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &point);
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            if (!PtInRect(&cr, point)) break;
            on_rbutton_up(point.x * 96.f / dpi(), point.y * 96.f / dpi(), (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        }
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == THBN_CLICKED) {
            const UINT btn = LOWORD(wp);
            if (btn == kTaskbarPrevId) invoke(Command::prev_track);
            else if (btn == kTaskbarPlayId) invoke(Command::play_pause);
            else if (btn == kTaskbarNextId) invoke(Command::next_track);
            return 0;
        }
        if (LOWORD(wp) == kPlaylistEditorId && HIWORD(wp) == EN_CHANGE && playlist_editor_ && !playlist_editor_syncing_) {
            std::wstring text(static_cast<size_t>(GetWindowTextLengthW(playlist_editor_)) + 1, L'\0');
            text.resize(static_cast<size_t>(GetWindowTextW(playlist_editor_, text.data(), static_cast<int>(text.size()))));
            if (state_.creating_playlist) state_.create_playlist_text = std::move(text);
            else state_.rename_playlist_text = std::move(text);
            invalidate();
            return 0;
        }
        if (LOWORD(wp) == kSearchEditorId && HIWORD(wp) == EN_CHANGE && search_editor_ && !search_editor_syncing_) {
            std::wstring text(static_cast<size_t>(GetWindowTextLengthW(search_editor_)) + 1, L'\0');
            text.resize(static_cast<size_t>(GetWindowTextW(search_editor_, text.data(), static_cast<int>(text.size()))));
            state_.search_query = std::move(text);
            state_.search_scroll = 0.f;
            update_search_results(state_);
            invalidate();
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lp) == playlist_editor_) {
            const HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, playlist_editor_fg_);
            SetBkColor(dc, playlist_editor_bg_);
            return reinterpret_cast<LRESULT>(playlist_editor_brush_);
        }
        if (reinterpret_cast<HWND>(lp) == search_editor_) {
            const HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, search_editor_fg_);
            SetBkColor(dc, search_editor_bg_);
            return reinterpret_cast<LRESULT>(search_editor_brush_);
        }
        break;
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &pt);
        float scale = 96.f / dpi();
        on_wheel(GET_WHEEL_DELTA_WPARAM(wp), (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0, pt.x * scale, pt.y * scale);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &pt);
        float scale = 96.f / dpi();
        on_hwheel(GET_WHEEL_DELTA_WPARAM(wp), pt.x * scale, pt.y * scale);
        return 0;
    }
    case WM_SYSKEYDOWN: {
        const bool alt_only = (GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_CONTROL) & 0x8000) &&
                              !(GetKeyState(VK_SHIFT) & 0x8000) && !(GetKeyState(VK_LWIN) & 0x8000) && !(GetKeyState(VK_RWIN) & 0x8000);
        if (wp == VK_LEFT && alt_only) {
            on_keydown(wp, (lp & (1LL << 30)) != 0);
            return 0;
        }
        if (wp == VK_RETURN && alt_only) {
            if (host_->is_real_host() && state_.track_list_focused()) {
                if (!(lp & (1LL << 30)) && state_.focused_track_index >= 0)
                    invoke(Command::track_properties, static_cast<size_t>(state_.focused_track_index));
                return 0;
            }
            if (state_.amber_dashboard) {
                on_keydown(wp, (lp & (1LL << 30)) != 0);
                return 0;
            }
        }
        if (wp != VK_F10 || !(GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) break;
        [[fallthrough]];
    }
    case WM_KEYDOWN: {
        // Let system hardware volume keys pass through to DefWindowProc -> WM_APPCOMMAND / OS mixer
        if (wp == VK_VOLUME_MUTE || wp == VK_VOLUME_DOWN || wp == VK_VOLUME_UP) break;
        if (wp == VK_MEDIA_PLAY_PAUSE) {
            if (!(lp & (1LL << 30))) invoke(Command::play_pause);
            return 0;
        }
        if (wp == VK_MEDIA_STOP) {
            if (!(lp & (1LL << 30))) invoke(Command::stop_playback);
            return 0;
        }
        if (wp == VK_MEDIA_NEXT_TRACK) {
            if (!(lp & (1LL << 30))) invoke(Command::next_track);
            return 0;
        }
        if (wp == VK_MEDIA_PREV_TRACK) {
            if (!(lp & (1LL << 30))) invoke(Command::prev_track);
            return 0;
        }
        WPARAM vk = wp;
        if (vk == VK_PROCESSKEY && !state_.search_open && !state_.creating_playlist && !state_.renaming_playlist) {
            const UINT sc = static_cast<UINT>((lp >> 16) & 0xFFu);
            if (sc != 0) {
                const UINT mapped = MapVirtualKeyW(sc, MAPVK_VSC_TO_VK);
                if (mapped != 0) vk = mapped;
            }
        }
        on_keydown(vk, (lp & (1LL << 30)) != 0);
        return 0;
    }
    case WM_CHAR:
        on_char(static_cast<wchar_t>(wp));
        return 0;
    case WM_SETTINGCHANGE: {
        BOOL anim_enabled = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim_enabled, 0)) {
            state_.system_reduced_motion = !anim_enabled;
            state_.reduced_motion = state_.system_reduced_motion || state_.amber_options.reduce_motion;
        }
        state_.system_light_theme = query_system_light_theme();
        update_fluid_target(state_);
        dwm_synced_ = false;
        if (hwnd_) SetTimer(hwnd_, kDwmSyncTimerId, 110, nullptr);
        invalidate();
        return 0;
    }
    case WM_ACTIVATE:
        dwm_synced_ = false;
        sync_dwm_caption(false);
        break;
    case WM_CLOSE:
        // Never allow Alt+F4 in fullscreen to destroy an embedded CUI/DUI panel; exit fullscreen cleanly instead.
        if (amber_fullscreen_active_ && (fullscreen_style_ & WS_CHILD) != 0) {
            toggle_amber_fullscreen();
            return 0;
        }
        break;
    case WM_DROPFILES:
        on_drop_files(reinterpret_cast<HDROP>(wp));
        return 0;
    case WM_APPCOMMAND: {
        const UINT cmd = GET_APPCOMMAND_LPARAM(lp);
        switch (cmd) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: invoke(Command::play_pause); return TRUE;
        case APPCOMMAND_MEDIA_PLAY:
            if (!state_.playback.playing || state_.playback.paused) invoke(Command::play_pause);
            return TRUE;
        case APPCOMMAND_MEDIA_PAUSE:
            if (state_.playback.playing && !state_.playback.paused) invoke(Command::play_pause);
            return TRUE;
        case APPCOMMAND_MEDIA_STOP: invoke(Command::stop_playback); return TRUE;
        case APPCOMMAND_MEDIA_NEXTTRACK: invoke(Command::next_track); return TRUE;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: invoke(Command::prev_track); return TRUE;
        case APPCOMMAND_VOLUME_MUTE: invoke(Command::toggle_mute); return TRUE;
        default: break;
        }
        break;
    }
    case WM_XBUTTONUP:
        if (GET_XBUTTON_WPARAM(wp) == XBUTTON1) {
            if (state_.creating_playlist || state_.renaming_playlist) {
                state_.creating_playlist = false;
                state_.renaming_playlist = false;
                update_playlist_editor();
                invalidate();
            } else if (state_.cover_lightbox_open) invoke(Command::toggle_cover_lightbox);
            else if (state_.search_open || state_.queue_open || state_.vol_open || state_.signal_path_open) {
                dismiss_popovers();
                update_search_editor();
                invalidate();
            } else if (state_.drawer_open) {
                state_.drawer_open = false;
                invalidate();
            } else if (state_.amber_focus_lyrics) invoke(Command::amber_stage);
            else if (state_.favorites_view) invoke(Command::toggle_favorites_view);
            else if (state_.depth == Depth::tracks) invoke(Command::back_to_albums);
            return TRUE;
        }
        break;
    case WM_DESTROY: {
        panel_focused_ = false;
        const bool was_fullscreen = amber_fullscreen_active_;
        amber_fullscreen_active_ = false;
        const bool was_mini = amber_mini_active_;
        amber_mini_active_ = false;
        state_.amber_fullscreen = false;
        state_.amber_mini_mode = false;
        if (was_mini && (GetWindowLongPtrW(hwnd_, GWL_STYLE) & WS_CHILD) == 0 && mini_has_placement_) {
            SetWindowPlacement(hwnd_, &mini_restore_placement_);
            mini_has_placement_ = false;
        }
        destroying_ = true;
        if (playlist_editor_ && IsWindow(playlist_editor_)) {
            playlist_editor_syncing_ = true;
            RemoveWindowSubclass(playlist_editor_, playlist_edit_proc, 1);
            playlist_editor_ = nullptr;
            playlist_editor_composing_ = false;
            playlist_editor_syncing_ = false;
        }
        if (search_editor_ && IsWindow(search_editor_)) {
            search_editor_syncing_ = true;
            RemoveWindowSubclass(search_editor_, search_edit_proc, 1);
            search_editor_ = nullptr;
            search_editor_composing_ = false;
            search_editor_syncing_ = false;
        }
        if (was_fullscreen) {
            if (!created_as_child_ && fullscreen_has_placement_) {
                SetWindowLongPtrW(hwnd_, GWL_STYLE, fullscreen_style_ & ~(WS_CHILD | WS_VISIBLE | WS_MAXIMIZE | WS_MINIMIZE));
                SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, fullscreen_ex_style_);
                SetWindowPlacement(hwnd_, &fullscreen_placement_);
                fullscreen_has_placement_ = false;
            }
        }
        revoke_drag_drop();
        taskbar_.Reset();
        taskbar_buttons_added_ = false;
        last_taskbar_state_ = -1;
        last_taskbar_permille_ = -1;
        host_->update_ui_selection(nullptr);
        host_->save_browse(state_);
        sync_dwm_caption(true);
        host_->bind(nullptr);
        const bool post_quit = !created_as_child_ && !host_->is_real_host();
        if (timer_id_) {
            KillTimer(hwnd_, timer_id_);
            timer_id_ = 0;
            timer_interval_ = 0;
        }
        KillTimer(hwnd_, kDwmSyncTimerId);
        detach_root_minmax_hook();
        auto destroy_cb = std::move(on_destroy_);
        std::weak_ptr<int> alive = lifetime_;
        renderer_.discard_device();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (destroy_cb) destroy_cb();
        if (!alive.expired()) hwnd_ = nullptr;
        if (post_quit) {
            PostQuitMessage(0);
        }
        return 0;
    }
    case WM_NCDESTROY:
        detach_root_minmax_hook();
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        hwnd_ = nullptr;
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace amber
