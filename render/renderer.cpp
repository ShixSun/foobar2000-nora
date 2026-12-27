#include "renderer.h"

#include <webp/decode.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <shellapi.h>
#include <stdexcept>

namespace amber {
namespace {

constexpr size_t kMaxThumbCache = 512;
constexpr size_t kMaxFullCache = 128;

void check_hr(HRESULT hr, const char* context) {
    if (FAILED(hr)) throw std::runtime_error(context);
}

bool font_exists(IDWriteFactory* dwrite, const wchar_t* family) {
    ComPtr<IDWriteFontCollection> coll;
    if (FAILED(dwrite->GetSystemFontCollection(&coll))) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(coll->FindFamilyName(family, &index, &exists)) && exists;
}

bool is_webp_data(std::span<const uint8_t> data) {
    return data.size() >= 12 &&
           std::memcmp(data.data(), "RIFF", 4) == 0 &&
           std::memcmp(data.data() + 8, "WEBP", 4) == 0;
}

Pixels resize_bgra(const uint8_t* src, unsigned sw, unsigned sh, unsigned dw, unsigned dh) {
    Pixels out;
    out.width = dw;
    out.height = dh;
    out.bgra.resize(size_t(dw) * dh * 4);
    for (unsigned y = 0; y < dh; ++y) {
        float sy = (y + 0.5f) * (float(sh) / float(dh)) - 0.5f;
        int y0 = std::clamp(int(std::floor(sy)), 0, int(sh) - 1);
        int y1 = std::clamp(y0 + 1, 0, int(sh) - 1);
        float fy = std::clamp(sy - y0, 0.f, 1.f);
        for (unsigned x = 0; x < dw; ++x) {
            float sx = (x + 0.5f) * (float(sw) / float(dw)) - 0.5f;
            int x0 = std::clamp(int(std::floor(sx)), 0, int(sw) - 1);
            int x1 = std::clamp(x0 + 1, 0, int(sw) - 1);
            float fx = std::clamp(sx - x0, 0.f, 1.f);
            const uint8_t* p00 = src + (size_t(y0) * sw + x0) * 4;
            const uint8_t* p10 = src + (size_t(y0) * sw + x1) * 4;
            const uint8_t* p01 = src + (size_t(y1) * sw + x0) * 4;
            const uint8_t* p11 = src + (size_t(y1) * sw + x1) * 4;
            uint8_t* dst = out.bgra.data() + (size_t(y) * dw + x) * 4;
            for (int c = 0; c < 4; ++c) {
                float top = p00[c] * (1.f - fx) + p10[c] * fx;
                float bot = p01[c] * (1.f - fx) + p11[c] * fx;
                dst[c] = static_cast<uint8_t>(std::clamp(top * (1.f - fy) + bot * fy + 0.5f, 0.f, 255.f));
            }
        }
    }
    return out;
}

} // namespace

Renderer::Renderer() {
    D2D1_FACTORY_OPTIONS options{};
    check_hr(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options, &factory_),
             "D2D1CreateFactory");
    check_hr(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())),
             "DWriteCreateFactory");
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));

    for (const wchar_t* name : {L"Segoe UI Variable Text", L"Inter", L"Segoe UI", L"Microsoft YaHei UI"}) {
        if (font_exists(dwrite_.Get(), name)) {
            sans_family_ = name;
            break;
        }
    }
    for (const wchar_t* name : {L"Segoe UI Variable Display", L"Inter", L"Segoe UI Variable Text", L"Segoe UI"}) {
        if (font_exists(dwrite_.Get(), name)) {
            display_family_ = name;
            break;
        }
    }
    for (const wchar_t* name : {L"HarmonyOS Sans SC", L"MiSans", L"PingFang SC", L"Noto Sans SC", L"Noto Sans CJK SC",
                                L"Source Han Sans SC", L"Microsoft YaHei UI", L"Microsoft YaHei", L"DengXian"}) {
        if (font_exists(dwrite_.Get(), name)) {
            cjk_family_ = name;
            break;
        }
    }
    // Use refined tabular sans-serif (paired with tnum OpenType figures) for timecodes, indices, and format badges
    for (const wchar_t* name : {L"Segoe UI Variable Small", L"Segoe UI Variable Text", L"Inter", L"Segoe UI", L"Cascadia Mono", L"Consolas"}) {
        if (font_exists(dwrite_.Get(), name)) {
            mono_family_ = name;
            break;
        }
    }
    default_lyric_family_ = !cjk_family_.empty() ? cjk_family_ : sans_family_;
    lyric_family_ = default_lyric_family_;

    D2D1_STROKE_STYLE_PROPERTIES stroke_props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory_->CreateStrokeStyle(stroke_props, nullptr, 0, &round_stroke_);
    prepare_device();
}

Renderer::~Renderer() {
    discard_device();
}

void Renderer::discard_device() {
    if (device_task_.valid()) {
        try {
            if (device_task_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                (void)device_task_.get();
            }
        } catch (...) {}
    }
    if (ctx_) ctx_->SetTarget(nullptr);
    if (scratch_) scratch_->SetTarget(nullptr);
    if (blur_fx_) blur_fx_->SetInput(0, nullptr);
    if (scratch_blur_fx_) scratch_blur_fx_->SetInput(0, nullptr);
    if (disp_fx_) {
        disp_fx_->SetInput(0, nullptr);
        disp_fx_->SetInput(1, nullptr);
    }
    if (vibrancy_fx_) vibrancy_fx_->SetInput(0, nullptr);
    if (crop_fx_) crop_fx_->SetInput(0, nullptr);
    if (scale_fx_) scale_fx_->SetInput(0, nullptr);
    if (persp_fx_) persp_fx_->SetInput(0, nullptr);
    if (color_fx_) color_fx_->SetInputEffect(0, nullptr);
    hover_motion_.clear();
    lyric_frame_time_ = -1.0;
    lyric_mask_brush_.Reset();
    lyric_mask_dashboard_ = false;
    accent_grad_brush_[0].Reset();
    accent_grad_brush_[1].Reset();
    play_grad_brush_.Reset();
    list_mask_brush_.Reset();
    dashboard_lyric_motion_ = {};
    dashboard_lyric_layout_ = {};
    active_lyric_sweep_ = {};
    dashboard_waveform_.reset();
    dashboard_waveform_geometry_.Reset();
    dashboard_waveform_rms_geometry_.Reset();
    dashboard_page_motion_ = {};
    focus_motion_ = {};
    search_pop_p_ = queue_pop_p_ = vol_pop_p_ = sig_pop_p_ = lightbox_pop_p_ = 0.f;
    overlay_anim_time_ = -1.0;
    dashboard_surface_ = {};
    frame_backdrop_key_.clear();
    frame_backdrop_px_ = nullptr;
    color_transition_ = {};
    lyric_sweep_brush_.Reset();
    thumb_cache_.clear();
    thumb_lru_.clear();
    for (auto& brush : placeholder_brushes_) brush.Reset();
    full_cache_.clear();
    full_lru_.clear();
    bitmap_brushes_.clear();
    reflection_cache_.clear();
    reflection_lru_.clear();
    cf_cards_.clear();
    cf_lru_.clear();
    lyric_cache_.clear();
    lyric_bitmap_lru_.clear();
    lyric_y_positions_.clear();
    lens_maps_.clear();
    shadow_cache_.clear();
    shadow_lru_.clear();
    circle_shadow_cache_.clear();
    detail_title_layout_.Reset();
    detail_title_text_.clear();
    dock_vignette_brush_.Reset();
    cf_floor_brush_.Reset();
    cf_horizon_brush_.Reset();
    cf_shade_left_.Reset();
    cf_shade_right_.Reset();
    cf_shade_dpi_ = 0.f;
    fluid_cache_.valid = false;
    veil_brush_.Reset();
    glass_brushes_ = {};
    dashboard_materials_ = {};
    waveform_geo_ = {};
    playback_materials_ = {};
    vinyl_resources_ = {};
    fluid_brushes_ = {};
    grain_brush_.Reset();
    grain_bitmap_.Reset();
    foobar_icon_bitmap_.Reset();
    foobar_icon_attempted_ = false;
    fluid_bitmap_.Reset();
    scene_bitmap_.Reset();
    window_target_.Reset();
    swapchain_.Reset();
    solid_.Reset();
    scratch_solid_.Reset();
    blur_fx_.Reset();
    scratch_blur_fx_.Reset();
    disp_fx_.Reset();
    persp_fx_.Reset();
    crop_fx_.Reset();
    scale_fx_.Reset();
    color_fx_.Reset();
    vibrancy_fx_.Reset();
    scratch_.Reset();
    ctx_.Reset();
    d2d_device_.Reset();
    d3d_ctx_.Reset();
    d3d_.Reset();
    target_window_ = nullptr;
    target_w_ = 0;
    target_h_ = 0;
}

void Renderer::invalidate_artwork(const std::wstring& key) {
    if (auto it = thumb_cache_.find(key); it != thumb_cache_.end()) {
        release_bitmap_brush(it->second.bitmap.Get());
        thumb_lru_.erase(it->second.lru_it);
        thumb_cache_.erase(it);
    }
    if (auto it = full_cache_.find(key); it != full_cache_.end()) {
        release_bitmap_brush(it->second.bitmap.Get());
        full_lru_.erase(it->second.lru_it);
        full_cache_.erase(it);
    }
    if (auto it = reflection_cache_.find(key); it != reflection_cache_.end()) {
        reflection_lru_.erase(it->second.lru_it);
        reflection_cache_.erase(it);
    }
    if (auto it = cf_cards_.find(key); it != cf_cards_.end()) {
        cf_lru_.erase(it->second.lru_it);
        cf_cards_.erase(it);
    }
    for (auto& slot : dashboard_surface_.hero_auras) {
        if (slot.key == key) {
            slot = {};
        }
    }
    if (dashboard_surface_.fluid_key == key) {
        dashboard_surface_.fluid_key.clear();
    }
    if (dashboard_surface_.hero_blur_key == key) {
        dashboard_surface_.hero_blur_key.clear();
        dashboard_surface_.hero_blur_bmp.Reset();
    }
    if (dashboard_surface_.cf_backdrop_key == key) {
        dashboard_surface_.cf_backdrop_key.clear();
        dashboard_surface_.cf_backdrop_bmp.Reset();
    }
}

void Renderer::prepare_device() {
    if (device_task_.valid() || d3d_) return;
    // Only D3D creation runs here. D2D's single-threaded factory stays on the UI thread.
    // The owning future joins before Renderer destruction and component unload.
    device_task_ = std::async(std::launch::async, [] {
        DeviceBundle bundle;
        auto start = std::chrono::steady_clock::now();
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        bundle.result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
            static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &bundle.device, nullptr, &bundle.context);
        if (FAILED(bundle.result)) bundle.result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels,
            static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &bundle.device, nullptr, &bundle.context);
        if (SUCCEEDED(com)) CoUninitialize();
        bundle.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return bundle;
    });
}

bool Renderer::ensure_device(bool wait) {
    if (d3d_ && d2d_device_ && ctx_ && scratch_ && solid_ && scratch_solid_) return true;
    if (d3d_ || d2d_device_ || ctx_ || scratch_ || solid_ || scratch_solid_) discard_device();
    prepare_device();
    if (!device_task_.valid()) return false;
    if (!wait && device_task_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    auto bundle = device_task_.get();
    check_hr(bundle.result, "D3D11CreateDevice");
    d3d_ = std::move(bundle.device);
    d3d_ctx_ = std::move(bundle.context);
    device_worker_ms_ = bundle.elapsed_ms;
    auto init_start = std::chrono::steady_clock::now();

    ComPtr<IDXGIDevice> dxgi_device;
    check_hr(d3d_.As(&dxgi_device), "Query IDXGIDevice");
    ComPtr<IDXGIDevice1> latency_device;
    if (SUCCEEDED(d3d_.As(&latency_device))) latency_device->SetMaximumFrameLatency(2);
    check_hr(factory_->CreateDevice(dxgi_device.Get(), &d2d_device_), "CreateD2DDevice");
    check_hr(d2d_device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx_), "CreateDeviceContext");
    check_hr(d2d_device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &scratch_), "CreateScratchContext");
    ctx_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    ctx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    check_hr(ctx_->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &solid_), "CreateSolidBrush");
    scratch_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    scratch_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    check_hr(scratch_->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &scratch_solid_), "CreateScratchSolidBrush");

    ctx_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_fx_);
    scratch_->CreateEffect(CLSID_D2D1GaussianBlur, &scratch_blur_fx_);
    ctx_->CreateEffect(CLSID_D2D1DisplacementMap, &disp_fx_);
    ctx_->CreateEffect(CLSID_D2D13DPerspectiveTransform, &persp_fx_);
    ctx_->CreateEffect(CLSID_D2D1Crop, &crop_fx_);
    ctx_->CreateEffect(CLSID_D2D12DAffineTransform, &scale_fx_);
    ctx_->CreateEffect(CLSID_D2D1ColorMatrix, &color_fx_);
    ctx_->CreateEffect(CLSID_D2D1ColorMatrix, &vibrancy_fx_);
    device_ui_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - init_start).count();
    device_init_ms_ = device_worker_ms_ + device_ui_ms_;
    return true;
}

void Renderer::ensure_fluid_bitmap() {
    if (fluid_bitmap_ || !ctx_) return;
    D2D1_BITMAP_PROPERTIES1 fprops = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ctx_->CreateBitmap(D2D1::SizeU(480, 300), nullptr, 0, fprops, &fluid_bitmap_);
}

void Renderer::ensure_scene_targets(unsigned width, unsigned height, float dpi) {
    width = std::max(1u, width);
    height = std::max(1u, height);
    ensure_fluid_bitmap();
    if (scene_bitmap_) {
        auto sz = scene_bitmap_->GetPixelSize();
        float bx = 96.f, by = 96.f;
        scene_bitmap_->GetDpi(&bx, &by);
        if (sz.width == width && sz.height == height && std::abs(bx - dpi) < 0.5f) return;
    }
    if (crop_fx_) crop_fx_->SetInput(0, nullptr);
    if (scale_fx_) scale_fx_->SetInput(0, nullptr);
    if (persp_fx_) persp_fx_->SetInput(0, nullptr);
    if (color_fx_) color_fx_->SetInputEffect(0, nullptr);
    scene_bitmap_.Reset();
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi, dpi);
    check_hr(ctx_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, props, &scene_bitmap_), "CreateSceneBitmap");
}

void Renderer::bind_swapchain(HWND window, unsigned width, unsigned height, float dpi) {
    width = std::max(1u, width);
    height = std::max(1u, height);

    if (target_window_ != window) {
        if (ctx_) ctx_->SetTarget(nullptr);
        window_target_.Reset();
        swapchain_.Reset();
        if (d3d_ctx_) d3d_ctx_->Flush();
        target_window_ = window;
        target_w_ = 0;
        target_h_ = 0;
    }

    if (!swapchain_) {
        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> dxgi_factory;
        check_hr(d3d_.As(&dxgi_device), "Query IDXGIDevice");
        check_hr(dxgi_device->GetAdapter(&adapter), "GetAdapter");
        check_hr(adapter->GetParent(IID_PPV_ARGS(&dxgi_factory)), "GetParent Factory2");

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

        HRESULT hr = dxgi_factory->CreateSwapChainForHwnd(d3d_.Get(), window, &desc, nullptr, nullptr, &swapchain_);
        if (FAILED(hr)) {
            desc.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;
            check_hr(dxgi_factory->CreateSwapChainForHwnd(d3d_.Get(), window, &desc, nullptr, nullptr, &swapchain_),
                     "CreateSwapChainForHwnd");
        }
        dxgi_factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        target_w_ = width;
        target_h_ = height;
    } else if (target_w_ != width || target_h_ != height) {
        if (ctx_) ctx_->SetTarget(nullptr);
        if (crop_fx_) crop_fx_->SetInput(0, nullptr);
        if (scale_fx_) scale_fx_->SetInput(0, nullptr);
        if (persp_fx_) persp_fx_->SetInput(0, nullptr);
        if (color_fx_) color_fx_->SetInputEffect(0, nullptr);
        window_target_.Reset();
        scene_bitmap_.Reset();
        dashboard_page_motion_ = {};
        focus_motion_ = {};
        if (d3d_ctx_) d3d_ctx_->Flush();
        HRESULT hr = swapchain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            discard_device();
            ensure_device();
            bind_swapchain(window, width, height, dpi);
            return;
        }
        target_w_ = width;
        target_h_ = height;
    }

    if (!window_target_) {
        ComPtr<IDXGISurface> back_buffer;
        check_hr(swapchain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer)), "GetBuffer");
        D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            dpi, dpi);
        check_hr(ctx_->CreateBitmapFromDxgiSurface(back_buffer.Get(), &props, &window_target_), "CreateTargetBitmap");
    } else {
        float bx = 96.f, by = 96.f;
        window_target_->GetDpi(&bx, &by);
        if (std::abs(bx - dpi) > 0.5f) {
            ctx_->SetTarget(nullptr);
            window_target_.Reset();
            ComPtr<IDXGISurface> back_buffer;
            check_hr(swapchain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer)), "GetBuffer DPI");
            D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                dpi, dpi);
            check_hr(ctx_->CreateBitmapFromDxgiSurface(back_buffer.Get(), &props, &window_target_), "CreateTargetBitmap DPI");
        }
    }
    current_dpi_ = dpi;
    ensure_fluid_bitmap();
}

void Renderer::reset_swapchain() {
    if (ctx_) ctx_->SetTarget(nullptr);
    if (crop_fx_) crop_fx_->SetInput(0, nullptr);
    if (scale_fx_) scale_fx_->SetInput(0, nullptr);
    if (persp_fx_) persp_fx_->SetInput(0, nullptr);
    if (color_fx_) color_fx_->SetInputEffect(0, nullptr);
    window_target_.Reset();
    scene_bitmap_.Reset();
    swapchain_.Reset();
    dashboard_page_motion_ = {};
    focus_motion_ = {};
    if (d3d_ctx_) d3d_ctx_->Flush();
    target_window_ = nullptr;
    target_w_ = 0;
    target_h_ = 0;
}

void Renderer::resize(unsigned width, unsigned height) {
    if (!swapchain_ || !width || !height) return;
    if (width == target_w_ && height == target_h_) return;
    if (ctx_) ctx_->SetTarget(nullptr);
    if (crop_fx_) crop_fx_->SetInput(0, nullptr);
    if (scale_fx_) scale_fx_->SetInput(0, nullptr);
    if (persp_fx_) persp_fx_->SetInput(0, nullptr);
    if (color_fx_) color_fx_->SetInputEffect(0, nullptr);
    window_target_.Reset();
    scene_bitmap_.Reset();
    dashboard_page_motion_ = {};
    focus_motion_ = {};
    if (d3d_ctx_) d3d_ctx_->Flush();
    HRESULT hr = swapchain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        discard_device();
        return;
    }
    target_w_ = width;
    target_h_ = height;
}

void Renderer::sync_lyric_font(const std::wstring& requested) {
    if (requested == custom_lyric_family_) return;
    custom_lyric_family_ = requested;
    std::wstring next = default_lyric_family_;
    if (!requested.empty() && font_exists(dwrite_.Get(), requested.c_str())) {
        next = requested;
    }
    if (next != lyric_family_) {
        lyric_family_ = std::move(next);
        formats_.clear();
        ellipsis_signs_.clear();
        text_cache_.clear();
        text_lru_.clear();
        detail_title_layout_.Reset();
        detail_title_text_.clear();
        active_lyric_sweep_ = {};
        dashboard_lyric_layout_ = {};
        lyric_cache_.clear();
        lyric_bitmap_lru_.clear();
        lyric_y_positions_.clear();
        lyric_lines_ = nullptr;
    }
}

void Renderer::draw(HWND window, float dpi, const State& state, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    if (!window) return;
    RECT rc{};
    if (!GetClientRect(window, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) return;
    unsigned pw = static_cast<unsigned>(rc.right - rc.left);
    unsigned ph = static_cast<unsigned>(rc.bottom - rc.top);
    if (!std::isfinite(dpi) || dpi < 48.f) dpi = 96.f;

    auto t0 = std::chrono::steady_clock::now();
    try {
        if (!ensure_device(false)) {
            auto color = resolve_theme_palette(state).bg_canvas;
            if (HDC dc = GetDC(window)) {
                HBRUSH brush = CreateSolidBrush(RGB(static_cast<BYTE>(color.r * 255), static_cast<BYTE>(color.g * 255), static_cast<BYTE>(color.b * 255)));
                if (brush) {
                    FillRect(dc, &rc, brush);
                    DeleteObject(brush);
                }
                ReleaseDC(window, dc);
            }
            return;
        }
        begin_visual_frame(state);
        bind_swapchain(window, pw, ph, dpi);

        const float dip_w = pw * 96.f / dpi;
        const float dip_h = ph * 96.f / dpi;
        sync_lyric_font(state.lyric_font_family);
        pal_ = resolve_theme_palette(state);
        apply_smooth_palette(state, artwork);
        hits.clear();

        const AmberLayout amber_layout = state.amber_dashboard ? compute_amber_layout(dip_w, dip_h, state) : AmberLayout{};
        const Layout layout = state.amber_dashboard ? Layout{} : compute_layout(dip_w, dip_h, state);
        if (state.amber_dashboard) prepare_dashboard_transition(state, amber_layout);

        // Always render base dashboard into scene_bitmap_ so floating optical-glass dock, locate button, and popovers receive real GPU backdrop blur.
        const bool direct_dashboard = false;

        if (!direct_dashboard) ensure_scene_targets(pw, ph, dpi);
        else scene_bitmap_.Reset();

        // Pass 1: Resting dashboard renders single-pass directly to window_target_ (zero copy);
        // popovers and legacy mode render base scene into scene_bitmap_ for real backdrop blur in Pass 2.
        ctx_->SetTarget(direct_dashboard ? window_target_.Get() : scene_bitmap_.Get());
        ctx_->SetDpi(dpi, dpi);
        ctx_->BeginDraw();
        ctx_->SetTransform(D2D1::Matrix3x2F::Identity());
        if (state.amber_dashboard) {
            draw_amber_dashboard(state, amber_layout, hits, artwork);
            if (direct_dashboard) {
                draw_amber_dashboard_overlays(state, amber_layout, hits, artwork);
                Layout tip_layout{};
                tip_layout.width = dip_w;
                tip_layout.height = dip_h;
                draw_tooltip(state, tip_layout);
                draw_dashboard_focus_ring(state, hits);
            }
        } else {
            draw_fluid_background(state, layout);
            if (state.lyrics_progress < 0.99f) {
                if (state.lyrics_progress > 0.01f) {
                    ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                          D2D1::Matrix3x2F::Identity(), 1.f - state.lyrics_progress),
                                    nullptr);
                }
                if (state.favorites_view) {
                    draw_favorites_view(state, layout, hits, artwork);
                } else if (state.depth == Depth::albums) {
                    if (state.album_mode == AlbumMode::coverflow) {
                        draw_coverflow(state, layout, hits, artwork);
                    } else {
                        draw_album_wall(state, layout, hits, artwork);
                    }
                } else {
                    const size_t hit_start = hits.size();
                    if (layout.detail_opacity < 0.999f) ctx_->PushLayer(D2D1::LayerParameters(
                        D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                        D2D1::Matrix3x2F::Identity(), layout.detail_opacity), nullptr);
                    draw_album_detail(state, layout, hits, artwork);
                    if (layout.detail_opacity < 0.999f) ctx_->PopLayer();
                    if (layout.detail_opacity <= 0.5f) hits.resize(hit_start);
                }
                if (layout.drawer_box.empty()) draw_sidebar(state, layout, hits, artwork);
                if (state.lyrics_progress > 0.01f) ctx_->PopLayer();
            }
            if (state.lyrics_progress > 0.01f) {
                draw_immersive_lyrics(state, layout, hits, artwork);
            }
        }
        auto is_device_lost_hr = [](HRESULT hr) {
            return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
                   hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
                   hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
        };
        HRESULT hr1 = ctx_->EndDraw();
        if (FAILED(hr1)) {
            ctx_->SetTarget(nullptr);
            if (is_device_lost_hr(hr1)) discard_device();
            return;
        }

        if (!direct_dashboard) {
            // Pass 2: Composite scene_bitmap_ + blurred popovers / overlays onto swapchain
            ctx_->SetTarget(window_target_.Get());
            ctx_->SetDpi(dpi, dpi);
            ctx_->BeginDraw();
            ctx_->SetTransform(D2D1::Matrix3x2F::Identity());
            ctx_->DrawBitmap(scene_bitmap_.Get(), D2D1::RectF(0.f, 0.f, dip_w, dip_h));
            if (state.amber_dashboard && focus_motion_.outgoing && focus_motion_.started >= 0.0) {
                const float fp = focus_transition_progress();
                if (fp < 0.999f) {
                    D2D1_MATRIX_3X2_F prev_xf;
                    ctx_->GetTransform(&prev_xf);
                    const float sc = state.amber_focus_lyrics ? (1.f + 0.022f * fp) : (1.f - 0.018f * fp);
                    const float op = (1.f - fp) * (1.f - fp * 0.20f);
                    ctx_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(dip_w * 0.5f, dip_h * 0.5f)) * prev_xf);
                    ctx_->DrawBitmap(focus_motion_.outgoing.Get(), D2D1::RectF(0.f, 0.f, dip_w, dip_h),
                        op, D2D1_INTERPOLATION_MODE_LINEAR);
                    ctx_->SetTransform(prev_xf);
                    visual_animation_ = true;
                } else {
                    focus_motion_.outgoing.Reset();
                    focus_motion_.started = -1.0;
                }
            }
            if (state.amber_dashboard) {
                draw_amber_dashboard_overlays(state, amber_layout, hits, artwork);
                Layout tip_layout{};
                tip_layout.width = dip_w;
                tip_layout.height = dip_h;
                draw_tooltip(state, tip_layout);
                draw_dashboard_focus_ring(state, hits);
            } else {
                paint_frame(state, layout, hits, artwork);
            }

            HRESULT hr2 = ctx_->EndDraw();
            ctx_->SetTarget(nullptr);
            if (FAILED(hr2)) {
                if (is_device_lost_hr(hr2)) discard_device();
                return;
            }
        } else {
            ctx_->SetTarget(nullptr);
        }
        HRESULT hrp = swapchain_->Present(1, 0);
        if (SUCCEEDED(hrp)) {
            ++frame_count_;
        } else if (is_device_lost_hr(hrp)) {
            discard_device();
        } else if (hrp != DXGI_ERROR_WAS_STILL_DRAWING) {
            reset_swapchain();
        }
    } catch (...) {
        discard_device();
    }
    auto t1 = std::chrono::steady_clock::now();
    last_frame_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void Renderer::draw_dashboard_focus_ring(const State& state, const std::vector<Hit>& hits) {
    if (!state.keyboard_focus_visible || state.focus_command == Command::none ||
        state.focus_command == Command::coverflow_slot) return;
    for (const auto& hit : hits) {
        if (hit.command == state.focus_command && hit.index == state.focus_index && hit.rect.h >= 16.f && hit.rect.w >= 12.f) {
            if (state.queue_open && hit.z < 90) continue;
            if (state.signal_path_open && hit.z < 94) continue;
            if (state.vol_open && hit.command != Command::toggle_mute && hit.command != Command::toggle_vol_pop &&
                hit.command != Command::toggle_signal_path && hit.command != Command::amber_output &&
                hit.command != Command::set_volume) continue;
            const Hit* top = nullptr;
            for (const auto& candidate : hits) {
                if (candidate.rect.contains(hit.rect.cx(), hit.rect.cy()) && (!top || candidate.z >= top->z)) top = &candidate;
            }
            if (!top || top->command != hit.command || top->index != hit.index) continue;
            Rect focus_rect = hit.rect;
            float focus_r = (hit.rect.h <= 44.f && hit.rect.w <= 140.f)
                ? std::min(hit.rect.w, hit.rect.h) * 0.5f
                : std::min(ui_radius::sm, hit.rect.h * 0.5f);
            if (hit.command == Command::grid_card && hit.rect.h > hit.rect.w + 20.f) {
                // Hug only the square cover sleeve on Album Wall so keyboard focus never draws a ghost box over captions
                focus_rect.h = hit.rect.w;
                focus_r = hit.rect.w >= 170.f ? ui_radius::md : ui_radius::sm;
            }
            Color halo = pal_.accent;
            halo.a = pal_.light ? .18f : .24f;
            stroke_rect(focus_rect.inset(-.5f, -.5f), halo, focus_r + 1.f, 3.5f);
            stroke_rect(focus_rect.inset(1.f, 1.f), pal_.focus_ring, focus_r, 1.85f);
            break;
        }
    }
}

void Renderer::paint_frame(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    const bool drawer = !state.amber_dashboard && !layout.drawer_box.empty() && state.lyrics_progress < .99f;
    if (state.lyrics_progress < 0.99f) {
        if (state.lyrics_progress > 0.01f) {
            ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                  D2D1::Matrix3x2F::Identity(), 1.f - state.lyrics_progress),
                            nullptr);
        }
        draw_topbar(state, layout, hits);
        if (state.lyrics_progress > 0.01f) ctx_->PopLayer();
    } else {
        // Top-left close button in immersive lyrics mode
        bool hov = state.hover_command == Command::toggle_lyrics;
        GlassStyle gs;
        gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.radius = layout.lyrics_close.w * 0.5f;
        gs.blur = 4.f;
        draw_liquid_glass(layout.lyrics_close, gs, state, false);
        draw_icon(Icon::close, layout.lyrics_close.inset(11.f, 11.f),
                  hov ? pal_.ink_primary : pal_.ink_secondary, 1.75f);
        add_hit(hits, layout.lyrics_close, Command::toggle_lyrics, 0, 90);
    }

    draw_dock(state, layout, hits, artwork);
    draw_status_toast(state, layout);

    if (state.queue_open) draw_queue_popover(state, layout, hits, artwork);
    if (state.vol_open) draw_volume_popover(state, layout, hits);
    if (drawer) {
        const size_t first = hits.size();
        draw_sidebar(state, layout, hits, artwork);
        for (size_t i = first; i < hits.size(); ++i) hits[i].z += 100;
    }
    draw_tooltip(state, layout);
    if (state.focus_command != Command::none) {
        for (const auto& hit : hits) {
            if (hit.command == state.focus_command && hit.index == state.focus_index && hit.rect.h >= 24.f && hit.rect.w >= 12.f) {
                if (drawer && hit.z < 120) continue;
                if (state.queue_open && hit.z < 90) continue;
                if (state.vol_open && hit.command != Command::toggle_mute && hit.command != Command::toggle_vol_pop) continue;
                const Hit* top = nullptr;
                for (const auto& candidate : hits) {
                    if (candidate.rect.contains(hit.rect.cx(), hit.rect.cy()) && (!top || candidate.z >= top->z)) top = &candidate;
                }
                if (!top || top->command != hit.command || top->index != hit.index) continue;
                Color focus = pal_.accent;
                focus.a = pal_.light ? .78f : .70f;
                stroke_rect(hit.rect.inset(2.f, 2.f), focus, std::min(8.f, hit.rect.h * 0.5f), 1.f);
                break;
            }
        }
    }
}

void Renderer::snapshot(
    const std::filesystem::path& path,
    unsigned width,
    unsigned height,
    const State& state,
    const ArtworkLookup& artwork,
    float dpi,
    std::vector<Hit>* controls,
    bool animate) {
    ensure_device();
    snapshot_mode_ = !animate;
    struct SnapshotGuard {
        bool& flag;
        ~SnapshotGuard() { flag = false; }
    } snapshot_guard{snapshot_mode_};
    begin_visual_frame(state);
    if (!std::isfinite(dpi) || dpi < 48.f) dpi = 96.f;
    current_dpi_ = dpi;
    width = std::max(1u, width);
    height = std::max(1u, height);
    ensure_scene_targets(width, height, dpi);

    D2D1_BITMAP_PROPERTIES1 target_props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi, dpi);
    ComPtr<ID2D1Bitmap1> out_bmp;
    check_hr(ctx_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, target_props, &out_bmp), "CreateSnapshotTarget");

    const float dip_w = width * 96.f / dpi;
    const float dip_h = height * 96.f / dpi;
    sync_lyric_font(state.lyric_font_family);
    pal_ = resolve_theme_palette(state);
    apply_smooth_palette(state, artwork);
    Layout layout = state.amber_dashboard ? Layout{.width = dip_w, .height = dip_h} : compute_layout(dip_w, dip_h, state);
    AmberLayout amber_layout = state.amber_dashboard ? compute_amber_layout(dip_w, dip_h, state) : AmberLayout{};
    std::vector<Hit> local_hits;
    prepare_dashboard_transition(state, amber_layout);

    auto is_device_lost_hr = [](HRESULT hr) {
        return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
               hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
    };
    struct TargetGuard {
        ID2D1DeviceContext* c = nullptr;
        bool in_draw = false;
        ~TargetGuard() {
            if (c) {
                if (in_draw) c->EndDraw();
                c->SetTarget(nullptr);
            }
        }
    } target_guard{ctx_.Get(), false};
    auto t0 = std::chrono::steady_clock::now();
    ctx_->SetTarget(scene_bitmap_.Get());
    ctx_->SetDpi(dpi, dpi);
    ctx_->BeginDraw();
    target_guard.in_draw = true;
    ctx_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (state.amber_dashboard) {
        draw_amber_dashboard(state, amber_layout, local_hits, artwork);
    } else {
        draw_fluid_background(state, layout);
    if (state.lyrics_progress < 0.99f) {
        if (state.favorites_view) {
            draw_favorites_view(state, layout, local_hits, artwork);
        } else if (state.depth == Depth::albums) {
            if (state.album_mode == AlbumMode::coverflow) {
                draw_coverflow(state, layout, local_hits, artwork);
            } else {
                draw_album_wall(state, layout, local_hits, artwork);
            }
        } else {
            const size_t hit_start = local_hits.size();
            if (layout.detail_opacity < 0.999f) ctx_->PushLayer(D2D1::LayerParameters(
                D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(), layout.detail_opacity), nullptr);
            draw_album_detail(state, layout, local_hits, artwork);
            if (layout.detail_opacity < 0.999f) ctx_->PopLayer();
            if (layout.detail_opacity <= 0.5f) local_hits.resize(hit_start);
        }
        if (layout.drawer_box.empty()) draw_sidebar(state, layout, local_hits, artwork);
    }
    if (state.lyrics_progress > 0.01f) {
        draw_immersive_lyrics(state, layout, local_hits, artwork);
    }
    }
    target_guard.in_draw = false;
    const HRESULT hr1 = ctx_->EndDraw();
    if (is_device_lost_hr(hr1)) { ctx_->SetTarget(nullptr); target_guard.c = nullptr; discard_device(); }
    check_hr(hr1, "EndDraw Snapshot Pass1");

    ctx_->SetTarget(out_bmp.Get());
    ctx_->SetDpi(dpi, dpi);
    ctx_->BeginDraw();
    target_guard.in_draw = true;
    ctx_->SetTransform(D2D1::Matrix3x2F::Identity());
    ctx_->DrawBitmap(scene_bitmap_.Get(), D2D1::RectF(0.f, 0.f, dip_w, dip_h));
    if (state.amber_dashboard && !snapshot_mode_ && focus_motion_.outgoing && focus_motion_.started >= 0.0) {
        const float fp = focus_transition_progress();
        if (fp < 0.999f) {
            D2D1_MATRIX_3X2_F prev_xf;
            ctx_->GetTransform(&prev_xf);
            const float sc = state.amber_focus_lyrics ? (1.f + 0.022f * fp) : (1.f - 0.018f * fp);
            const float op = (1.f - fp) * (1.f - fp * 0.20f);
            ctx_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(dip_w * 0.5f, dip_h * 0.5f)) * prev_xf);
            ctx_->DrawBitmap(focus_motion_.outgoing.Get(), D2D1::RectF(0.f, 0.f, dip_w, dip_h),
                op, D2D1_INTERPOLATION_MODE_LINEAR);
            ctx_->SetTransform(prev_xf);
            visual_animation_ = true;
        } else {
            focus_motion_.outgoing.Reset();
            focus_motion_.started = -1.0;
        }
    }
    if (state.amber_dashboard) {
        draw_amber_dashboard_overlays(state, amber_layout, local_hits, artwork);
        draw_tooltip(state, layout);
        draw_dashboard_focus_ring(state, local_hits);
    } else {
        paint_frame(state, layout, local_hits, artwork);
    }
    target_guard.in_draw = false;
    const HRESULT hr2 = ctx_->EndDraw();
    ctx_->SetTarget(nullptr);
    target_guard.c = nullptr;
    if (is_device_lost_hr(hr2)) discard_device();
    check_hr(hr2, "EndDraw Snapshot Pass2");

    auto t1 = std::chrono::steady_clock::now();
    last_frame_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    snapshot_mode_ = false;
    if (controls) *controls = std::move(local_hits);

    if (path.empty() || !wic_) return;

    D2D1_BITMAP_PROPERTIES1 cpu_props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi, dpi);
    ComPtr<ID2D1Bitmap1> cpu_bmp;
    check_hr(ctx_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, cpu_props, &cpu_bmp), "CreateCpuReadBitmap");
    check_hr(cpu_bmp->CopyFromBitmap(nullptr, out_bmp.Get(), nullptr), "CopySnapshotToCpu");

    D2D1_MAPPED_RECT mapped{};
    check_hr(cpu_bmp->Map(D2D1_MAP_OPTIONS_READ, &mapped), "MapSnapshot");
    struct MapGuard {
        ID2D1Bitmap1* bmp;
        ~MapGuard() { if (bmp) bmp->Unmap(); }
    } map_guard{cpu_bmp.Get()};

    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    check_hr(wic_->CreateStream(&stream), "WIC CreateStream");
    check_hr(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "WIC InitFile");
    check_hr(wic_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "WIC CreateEncoder");
    check_hr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "WIC InitEncoder");
    check_hr(encoder->CreateNewFrame(&frame, nullptr), "WIC CreateFrame");
    check_hr(frame->Initialize(nullptr), "WIC InitFrame");
    check_hr(frame->SetSize(width, height), "WIC SetSize");
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
    check_hr(frame->SetPixelFormat(&fmt), "WIC SetFormat");
    if (IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        std::vector<uint8_t> straight(size_t(mapped.pitch) * height);
        for (unsigned y = 0; y < height; ++y) {
            const uint8_t* src = mapped.bits + size_t(y) * mapped.pitch;
            uint8_t* dst = straight.data() + size_t(y) * mapped.pitch;
            for (unsigned x = 0; x < width; ++x) {
                const uint8_t b = src[x * 4 + 0];
                const uint8_t g = src[x * 4 + 1];
                const uint8_t r = src[x * 4 + 2];
                const uint8_t a = src[x * 4 + 3];
                if (a == 0 || a == 255) {
                    dst[x * 4 + 0] = b;
                    dst[x * 4 + 1] = g;
                    dst[x * 4 + 2] = r;
                    dst[x * 4 + 3] = a;
                } else {
                    dst[x * 4 + 0] = static_cast<uint8_t>(std::min(255u, (uint32_t(b) * 255u + a / 2u) / a));
                    dst[x * 4 + 1] = static_cast<uint8_t>(std::min(255u, (uint32_t(g) * 255u + a / 2u) / a));
                    dst[x * 4 + 2] = static_cast<uint8_t>(std::min(255u, (uint32_t(r) * 255u + a / 2u) / a));
                    dst[x * 4 + 3] = a;
                }
            }
        }
        check_hr(frame->WritePixels(height, mapped.pitch, static_cast<UINT>(straight.size()), straight.data()), "WIC WritePixels");
    } else {
        check_hr(frame->WritePixels(height, mapped.pitch, mapped.pitch * height, mapped.bits), "WIC WritePixels");
    }
    map_guard.bmp->Unmap();
    map_guard.bmp = nullptr;
    check_hr(frame->Commit(), "WIC Frame Commit");
    check_hr(encoder->Commit(), "WIC Encoder Commit");
}

Pixels Renderer::decode_image(std::span<const uint8_t> data, unsigned max_dim, IWICImagingFactory* shared_wic) {
    Pixels result;
    constexpr size_t kMaxEncodedBytes = 256u * 1024u * 1024u;
    constexpr unsigned kMaxSourceDim = 16384u;
    constexpr uint64_t kMaxSourcePixels = 64'000'000ull;
    if (data.empty() || data.size() > kMaxEncodedBytes || max_dim == 0) return result;
    const unsigned safe_max_dim = std::min(max_dim, 4096u);

    if (is_webp_data(data)) {
        int w = 0, h = 0;
        if (!WebPGetInfo(data.data(), data.size(), &w, &h) || w <= 0 || h <= 0) return result;
        const unsigned uw = static_cast<unsigned>(w), uh = static_cast<unsigned>(h);
        if (uw > kMaxSourceDim || uh > kMaxSourceDim || uint64_t(uw) * uh > kMaxSourcePixels) return result;
        unsigned dw = uw, dh = uh;
        bool need_scale = false;
        if (uw > safe_max_dim || uh > safe_max_dim) {
            const double scale = double(safe_max_dim) / double(std::max(uw, uh));
            dw = std::max(1u, static_cast<unsigned>(std::lround(uw * scale)));
            dh = std::max(1u, static_cast<unsigned>(std::lround(uh * scale)));
            need_scale = true;
        }
        WebPDecoderConfig config{};
        if (!WebPInitDecoderConfig(&config)) return result;
        config.options.use_scaling = need_scale ? 1 : 0;
        config.options.scaled_width = static_cast<int>(dw);
        config.options.scaled_height = static_cast<int>(dh);
        config.output.colorspace = MODE_bgrA; // premultiplied BGRA matching D2D1_ALPHA_MODE_PREMULTIPLIED
        config.output.is_external_memory = 1;
        result.width = dw;
        result.height = dh;
        result.bgra.resize(size_t(dw) * dh * 4);
        config.output.u.RGBA.rgba = result.bgra.data();
        config.output.u.RGBA.stride = static_cast<int>(dw * 4);
        config.output.u.RGBA.size = result.bgra.size();
        const VP8StatusCode status = WebPDecode(data.data(), data.size(), &config);
        WebPFreeDecBuffer(&config.output);
        if (status != VP8_STATUS_OK) return {};
        result.mesh_colors = extract_mesh_colors(result);
        result.has_mesh = true;
        return result;
    }

    struct ComInitGuard {
        bool uninit = false;
        ~ComInitGuard() { if (uninit) CoUninitialize(); }
    } com_guard;
    ComPtr<IWICImagingFactory> owned_wic;
    IWICImagingFactory* wic = shared_wic;
    if (!wic) {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&owned_wic));
        if (hr == CO_E_NOTINITIALIZED) {
            if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
                com_guard.uninit = true;
                hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&owned_wic));
            }
        }
        if (FAILED(hr) || !owned_wic) return result;
        wic = owned_wic.Get();
    }
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return result;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data.data()), static_cast<DWORD>(data.size())))) {
        return result;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return result;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return result;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || !w || !h) return result;
    if (w > kMaxSourceDim || h > kMaxSourceDim || uint64_t(w) * h > kMaxSourcePixels) return result;
    ComPtr<IWICBitmapSource> source = frame;

    if (w > safe_max_dim || h > safe_max_dim) {
        double scale = double(safe_max_dim) / double(std::max(w, h));
        UINT dw = std::max(1u, static_cast<UINT>(std::lround(w * scale)));
        UINT dh = std::max(1u, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(), dw, dh, WICBitmapInterpolationModeFant))) {
            return result;
        }
        source = scaler;
        w = dw;
        h = dh;
    }

    const uint64_t byte_size = uint64_t(w) * h * 4ull;
    if (byte_size == 0 || byte_size > kMaxEncodedBytes) return result;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return result;
    if (FAILED(conv->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.f,
                                WICBitmapPaletteTypeCustom))) {
        return result;
    }
    result.width = w;
    result.height = h;
    result.bgra.resize(static_cast<size_t>(byte_size));
    if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(byte_size), result.bgra.data()))) {
        return {};
    }
    result.mesh_colors = extract_mesh_colors(result);
    result.has_mesh = true;
    return result;
}

std::vector<uint8_t> Renderer::encode_jpeg(const Pixels& pixels, unsigned max_dim, IWICImagingFactory* shared_wic) {
    if (!pixels.width || !pixels.height || max_dim == 0 ||
        pixels.width > 16384u || pixels.height > 16384u ||
        pixels.bgra.size() < uint64_t(pixels.width) * pixels.height * 4ull) return {};

    Pixels scaled;
    const Pixels* src = &pixels;
    const unsigned safe_max_dim = std::min(max_dim, 4096u);
    if (pixels.width > safe_max_dim || pixels.height > safe_max_dim) {
        double ratio = double(safe_max_dim) / double(std::max(pixels.width, pixels.height));
        unsigned dw = std::max(1u, static_cast<unsigned>(std::lround(pixels.width * ratio)));
        unsigned dh = std::max(1u, static_cast<unsigned>(std::lround(pixels.height * ratio)));
        scaled = resize_bgra(pixels.bgra.data(), pixels.width, pixels.height, dw, dh);
        src = &scaled;
    }

    struct ComInitGuard {
        bool uninit = false;
        ~ComInitGuard() { if (uninit) CoUninitialize(); }
    } com_guard;
    ComPtr<IWICImagingFactory> owned_wic;
    IWICImagingFactory* wic = shared_wic;
    if (!wic) {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&owned_wic));
        if (hr == CO_E_NOTINITIALIZED) {
            if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
                com_guard.uninit = true;
                hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&owned_wic));
            }
        }
        if (FAILED(hr) || !owned_wic) return {};
        wic = owned_wic.Get();
    }
    ComPtr<IStream> mem_stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem_stream))) return {};
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))) return {};
    if (FAILED(encoder->Initialize(mem_stream.Get(), WICBitmapEncoderNoCache))) return {};

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&frame, &props))) return {};
    if (props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT val{};
        val.vt = VT_R4;
        val.fltVal = 0.88f;
        props->Write(1, &opt, &val);
    }
    if (FAILED(frame->Initialize(props.Get()))) return {};
    if (FAILED(frame->SetSize(src->width, src->height))) return {};

    const uint64_t bgr_bytes = uint64_t(src->width) * src->height * 3ull;
    if (bgr_bytes == 0 || bgr_bytes > 256ull * 1024ull * 1024ull) return {};
    // Convert BGRA -> 24bpp BGR for JPEG encoding
    std::vector<uint8_t> bgr(static_cast<size_t>(bgr_bytes));
    const unsigned stride = src->width * 3u;
    for (size_t i = 0, j = 0; i < size_t(src->width) * src->height; ++i, j += 3) {
        bgr[j + 0] = src->bgra[i * 4 + 0];
        bgr[j + 1] = src->bgra[i * 4 + 1];
        bgr[j + 2] = src->bgra[i * 4 + 2];
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->SetPixelFormat(&fmt)) || !IsEqualGUID(fmt, GUID_WICPixelFormat24bppBGR)) return {};
    if (FAILED(frame->WritePixels(src->height, stride, static_cast<UINT>(bgr_bytes), bgr.data()))) return {};
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};

    STATSTG stat{};
    if (FAILED(mem_stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart == 0) return {};
    HGLOBAL hglobal = nullptr;
    if (FAILED(GetHGlobalFromStream(mem_stream.Get(), &hglobal)) || !hglobal) return {};
    const SIZE_T cap = GlobalSize(hglobal);
    const size_t exact_len = std::min<size_t>(static_cast<size_t>(stat.cbSize.QuadPart), static_cast<size_t>(cap));
    if (!exact_len) return {};
    void* ptr = GlobalLock(hglobal);
    if (!ptr) return {};
    std::vector<uint8_t> out(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + exact_len);
    GlobalUnlock(hglobal);
    return out;
}

ID2D1Bitmap1* Renderer::get_artwork_bitmap(const std::wstring& key, bool thumbnail, const ArtworkLookup& artwork) {
    if (key.empty() || !artwork || !ctx_) return nullptr;
    const Pixels* px = artwork(key);
    if (!px || !px->width || !px->height || px->width > 16384u || px->height > 16384u ||
        px->bgra.size() < uint64_t(px->width) * px->height * 4ull) return nullptr;

    auto& cache = thumbnail ? thumb_cache_ : full_cache_;
    auto& lru = thumbnail ? thumb_lru_ : full_lru_;
    const size_t limit = thumbnail ? kMaxThumbCache : kMaxFullCache;
    const unsigned thumb_cap = thumbnail
        ? std::clamp(static_cast<unsigned>(std::lround(240.0 * current_dpi_ / 96.0)), 240u, 480u)
        : 0u;

    auto it = cache.find(key);
    if (it != cache.end() && it->second.revision == px->revision && it->second.cap_px == thumb_cap && it->second.bitmap) {
        // True LRU promotion on hit
        lru.splice(lru.end(), lru, it->second.lru_it);
        return it->second.bitmap.Get();
    }
    if (it != cache.end()) {
        release_bitmap_brush(it->second.bitmap.Get());
        lru.erase(it->second.lru_it);
        cache.erase(it);
    }

    while (cache.size() >= limit && !lru.empty()) {
        if (auto old = cache.find(lru.front()); old != cache.end()) {
            release_bitmap_brush(old->second.bitmap.Get());
        }
        cache.erase(lru.front());
        lru.pop_front();
    }

    Pixels small_px;
    const Pixels* src = px;
    if (thumbnail && (px->width > thumb_cap + 80u || px->height > thumb_cap + 80u)) {
        double ratio = double(thumb_cap) / double(std::max(px->width, px->height));
        unsigned dw = std::max(1u, static_cast<unsigned>(std::lround(px->width * ratio)));
        unsigned dh = std::max(1u, static_cast<unsigned>(std::lround(px->height * ratio)));
        small_px = resize_bgra(px->bgra.data(), px->width, px->height, dw, dh);
        src = &small_px;
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(ctx_->CreateBitmap(D2D1::SizeU(src->width, src->height), src->bgra.data(), src->width * 4, props, &bmp))) {
        return nullptr;
    }
    lru.push_back(key);
    auto lru_it = std::prev(lru.end());
    cache[key] = {bmp, px->revision, thumb_cap, lru_it};
    return bmp.Get();
}

ID2D1Bitmap1* Renderer::get_reflection_bitmap(const std::wstring& key, const ArtworkLookup& artwork) {
    if (key.empty() || !artwork || !ctx_) return nullptr;
    const Pixels* px = artwork(key);
    if (!px || !px->width || !px->height || px->bgra.size() < size_t(px->width) * px->height * 4) return nullptr;

    auto it = reflection_cache_.find(key);
    if (it != reflection_cache_.end() && it->second.revision == px->revision && it->second.bitmap) {
        reflection_lru_.splice(reflection_lru_.end(), reflection_lru_, it->second.lru_it);
        return it->second.bitmap.Get();
    }
    if (it != reflection_cache_.end()) {
        reflection_lru_.erase(it->second.lru_it);
        reflection_cache_.erase(it);
    }
    while (reflection_cache_.size() >= 48 && !reflection_lru_.empty()) {
        reflection_cache_.erase(reflection_lru_.front());
        reflection_lru_.pop_front();
    }

    const float raw_aspect = static_cast<float>(px->width) / static_cast<float>(px->height);
    const float clamped_aspect = std::clamp(raw_aspect, 0.62f, 1.62f);
    const Rect crop = aspect_fill_crop(static_cast<float>(px->width), static_cast<float>(px->height), clamped_aspect, 1.f);
    const float scale = std::min(1.f, 192.f / std::max(crop.w, crop.h));
    const unsigned width = std::max(1u, static_cast<unsigned>(std::lround(crop.w * scale)));
    const unsigned height = std::max(1u, static_cast<unsigned>(std::lround(crop.h * scale)));
    const unsigned reflection_height = std::max(1u, static_cast<unsigned>(std::lround(height * .13f)));
    const unsigned reflected_source_rows = std::max(1u, static_cast<unsigned>(std::lround(height * .15f)));
    std::vector<uint8_t> raw(size_t(width) * reflection_height * 4);
    for (unsigned y = 0; y < reflection_height; ++y) {
        const float t = reflection_height > 1 ? static_cast<float>(y) / (reflection_height - 1) : 0.f;
        const unsigned offset = reflection_height > 1
            ? static_cast<unsigned>(std::lround(t * reflected_source_rows)) : 0u;
        const unsigned sample_y = height - 1u - std::min(height - 1u, offset);
        const unsigned source_y = std::min(px->height - 1u,
            static_cast<unsigned>(crop.y + (static_cast<float>(sample_y) / static_cast<float>(height)) * crop.h));
        // Rapid atmospheric dissolve reaching true zero well before the bottom edge
        const float v_env = std::clamp(1.f - t / .72f, 0.f, 1.f);
        const float v_opacity = .24f * v_env * v_env * v_env;
        for (unsigned x = 0; x < width; ++x) {
            const float nx = width > 1 ? static_cast<float>(x) / (width - 1) : .5f;
            const float edge = std::min(nx, 1.f - nx);
            const float h_env = std::clamp(edge / .14f, 0.f, 1.f);
            const float opacity = v_opacity * (h_env * h_env * (3.f - 2.f * h_env));
            const unsigned source_x = std::min(px->width - 1u,
                static_cast<unsigned>(crop.x + (static_cast<float>(x) / static_cast<float>(width)) * crop.w));
            const size_t src = (size_t(source_y) * px->width + source_x) * 4;
            const size_t dst = (size_t(y) * width + x) * 4;
            for (size_t channel = 0; channel < 4; ++channel) {
                raw[dst + channel] = static_cast<uint8_t>(std::lround(px->bgra[src + channel] * opacity));
            }
        }
    }
    // Gentle satin table blur (5-tap horizontal + 3-tap vertical) so reflections feel frosted and organic
    std::vector<uint8_t> tmp(raw.size());
    for (unsigned y = 0; y < reflection_height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const unsigned x0 = x >= 2 ? x - 2 : 0;
            const unsigned x1 = x >= 1 ? x - 1 : 0;
            const unsigned x2 = x;
            const unsigned x3 = std::min(width - 1u, x + 1);
            const unsigned x4 = std::min(width - 1u, x + 2);
            const size_t row = size_t(y) * width;
            const size_t dst = (row + x) * 4;
            for (size_t c = 0; c < 4; ++c) {
                const unsigned sum = raw[(row + x0) * 4 + c] + raw[(row + x1) * 4 + c] * 2u +
                    raw[(row + x2) * 4 + c] * 4u + raw[(row + x3) * 4 + c] * 2u + raw[(row + x4) * 4 + c];
                tmp[dst + c] = static_cast<uint8_t>(sum / 10u);
            }
        }
    }
    std::vector<uint8_t> pixels(raw.size());
    for (unsigned y = 0; y < reflection_height; ++y) {
        const unsigned ym = y >= 1 ? y - 1 : 0;
        const unsigned yp = std::min(reflection_height - 1u, y + 1);
        for (unsigned x = 0; x < width; ++x) {
            const size_t dst = (size_t(y) * width + x) * 4;
            for (size_t c = 0; c < 4; ++c) {
                const unsigned sum = tmp[(size_t(ym) * width + x) * 4 + c] +
                    tmp[(size_t(y) * width + x) * 4 + c] * 2u + tmp[(size_t(yp) * width + x) * 4 + c];
                pixels[dst + c] = static_cast<uint8_t>(sum / 4u);
            }
        }
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(ctx_->CreateBitmap(D2D1::SizeU(width, reflection_height), pixels.data(), width * 4, props, &bitmap))) {
        return nullptr;
    }
    reflection_lru_.push_back(key);
    auto lru_it = std::prev(reflection_lru_.end());
    reflection_cache_[key] = {bitmap, px->revision, lru_it};
    return bitmap.Get();
}

void Renderer::get_fitted_cover_box(
    const std::wstring& key,
    const ArtworkLookup& artwork,
    float max_w,
    float max_h,
    float& out_w,
    float& out_h) {
    float src_w = 0.f, src_h = 0.f;
    if (artwork) {
        if (const Pixels* px = artwork(key); px && px->width > 0 && px->height > 0) {
            src_w = static_cast<float>(px->width);
            src_h = static_cast<float>(px->height);
        }
    }
    fit_cover_size(src_w, src_h, max_w, max_h, out_w, out_h);
}

Rect Renderer::fit_cover_rect(
    const std::wstring& key,
    const ArtworkLookup& artwork,
    Rect slot,
    bool anchor_bottom,
    bool anchor_left) {
    if (slot.empty() || !artwork || key.empty()) return slot;
    const Pixels* px = artwork(key);
    if (!px || px->width == 0 || px->height == 0) return slot;
    const float raw_aspect = static_cast<float>(px->width) / static_cast<float>(px->height);
    if (std::abs(raw_aspect - 1.f) < 0.06f && std::abs(slot.w - slot.h) < 1.f) return slot;
    const float aspect = std::clamp(raw_aspect, 0.66f, 1.48f);
    float w = slot.w, h = slot.h;
    if (aspect >= slot.w / std::max(1.f, slot.h)) {
        w = slot.w;
        h = std::max(1.f, w / aspect);
    } else {
        h = slot.h;
        w = std::max(1.f, h * aspect);
    }
    const float x = anchor_left ? slot.x : (slot.cx() - w * .5f);
    const float y = anchor_bottom ? (slot.bottom() - h) : (slot.cy() - h * .5f);
    return {x, y, w, h};
}

ID2D1Bitmap1* Renderer::get_coverflow_card(
    const std::wstring& key,
    const ArtworkLookup& artwork,
    float* out_w,
    float* out_h,
    bool reflection,
    Rect* out_face) {
    if (key.empty() || !ctx_) return nullptr;
    // Rasterize once at the largest supported card size; animate with GPU transforms.
    constexpr float card_size = kCoverFlowTextureSize;
    uint64_t rev = 0;
    const Pixels* px = artwork ? artwork(key) : nullptr;
    const bool want_art = (px != nullptr && px->width > 0 && px->height > 0);
    if (px) rev = px->revision;
    const float tex_dpi = std::clamp(current_dpi_, 96.f, 192.f);
    const unsigned px_size = static_cast<unsigned>(std::lround(card_size * (tex_dpi / 96.f)));
    const size_t limit = reflection ? 32u : 24u;
    auto it = cf_cards_.find(key);
    if (it != cf_cards_.end() && it->second.revision == rev && it->second.has_art == want_art &&
        it->second.card_px == px_size &&
        it->second.reflection == reflection && it->second.light == pal_.light && it->second.card_with_reflect) {
        cf_lru_.splice(cf_lru_.end(), cf_lru_, it->second.lru_it);
        if (out_w) *out_w = it->second.card_w;
        if (out_h) *out_h = it->second.card_h;
        if (out_face) *out_face = it->second.face;
        return it->second.card_with_reflect.Get();
    }
    ID2D1Bitmap1* art = get_artwork_bitmap(key, false, artwork);
    if (it != cf_cards_.end()) {
        cf_lru_.erase(it->second.lru_it);
        cf_cards_.erase(it);
    }
    while (cf_cards_.size() >= limit && !cf_lru_.empty()) {
        cf_cards_.erase(cf_lru_.front());
        cf_lru_.pop_front();
    }

    // Honor authentic album artwork aspect ratios (1:1 LP/CD, portrait digipak/SACD, landscape gatefold/EP)
    // anchored cleanly to one unified mirror horizon baseline inside the canonical 3D perspective coordinate box.
    const float card_w = card_size;
    const float card_h = card_size;
    float aspect = 1.f;
    if (art) {
        const auto asz = art->GetSize();
        if (asz.width > 1.f && asz.height > 1.f) {
            const float raw_ar = asz.width / asz.height;
            aspect = std::abs(raw_ar - 1.f) < 0.06f ? 1.f : std::clamp(raw_ar, 0.66f, 1.48f);
        }
    }

    // Refined optical mirror reflection (25% of card height) — crisp glossy reflection that fades cleanly BEFORE caption text
    const float margin = kCoverFlowCardMargin;
    const float ref_h = reflection ? std::round(card_h * 0.25f) : 0.f;
    const float total_w = card_w + margin * 2.f;
    const float total_h = card_h + ref_h + margin * 2.f;
    const unsigned bw = std::max(4u, static_cast<unsigned>(std::ceil(total_w * tex_dpi / 96.f)));
    const unsigned bh = std::max(4u, static_cast<unsigned>(std::ceil(total_h * tex_dpi / 96.f)));

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        tex_dpi, tex_dpi);
    ComPtr<ID2D1Bitmap1> card_bmp;
    if (!scratch_ || FAILED(scratch_->CreateBitmap(D2D1::SizeU(bw, bh), nullptr, 0, props, &card_bmp))) return nullptr;

    scratch_->SetDpi(tex_dpi, tex_dpi);

    const float rad = ui_radius::md * (card_size / 328.f);
    float face_w = card_w;
    float face_h = card_h;
    if (aspect > 1.001f) {
        face_w = card_w;
        face_h = std::round(card_w / aspect);
    } else if (aspect < 0.999f) {
        face_h = card_h;
        face_w = std::round(card_h * aspect);
    }
    const Rect face{
        margin + std::round((card_w - face_w) * 0.5f),
        margin + (card_h - face_h),
        face_w,
        face_h};

    uint64_t key_hash = 14695981039346656037ull;
    for (wchar_t ch : key) { key_hash ^= static_cast<uint64_t>(ch); key_hash *= 1099511628211ull; }
    static constexpr std::pair<Color, Color> kSleeveDarkGrads[6] = {
        {rgba(0x2d, 0x26, 0x42), rgba(0x14, 0x16, 0x24)},
        {rgba(0x3f, 0x28, 0x1d), rgba(0x19, 0x13, 0x14)},
        {rgba(0x1b, 0x35, 0x3f), rgba(0x10, 0x18, 0x22)},
        {rgba(0x3e, 0x1e, 0x2f), rgba(0x18, 0x11, 0x1a)},
        {rgba(0x1d, 0x37, 0x2b), rgba(0x11, 0x19, 0x17)},
        {rgba(0x28, 0x2f, 0x45), rgba(0x13, 0x15, 0x20)},
    };
    static constexpr std::pair<Color, Color> kSleeveLightGrads[6] = {
        {rgba(0xd9, 0xc7, 0xa9), rgba(0xf1, 0xe8, 0xd9)},
        {rgba(0xed, 0xd2, 0xb3), rgba(0xf8, 0xed, 0xde)},
        {rgba(0xc9, 0xd2, 0xc2), rgba(0xe9, 0xeb, 0xdf)},
        {rgba(0xe4, 0xc0, 0xb4), rgba(0xf5, 0xe3, 0xd9)},
        {rgba(0xc9, 0xd1, 0xb9), rgba(0xe7, 0xeb, 0xd9)},
        {rgba(0xd9, 0xc9, 0xb5), rgba(0xf0, 0xe6, 0xd7)},
    };
    const auto& grad_pair = (pal_.light ? kSleeveLightGrads : kSleeveDarkGrads)[key_hash % 6];

    ComPtr<ID2D1Bitmap1> ref_src;
    if (reflection && ref_h >= 12.f && scratch_blur_fx_) {
        const unsigned rw = std::max(4u, static_cast<unsigned>(std::ceil(face.w * tex_dpi / 96.f)));
        const unsigned rh = std::max(4u, static_cast<unsigned>(std::ceil(ref_h * tex_dpi / 96.f)));
        if (SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(rw, rh), nullptr, 0, props, &ref_src))) {
            scratch_->SetTarget(ref_src.Get());
            scratch_->BeginDraw();
            scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
            scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
            ComPtr<ID2D1RoundedRectangleGeometry> rclip;
            factory_->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(0.f, 0.f, face.w, face.h), rad, rad), &rclip);
            if (rclip) {
                scratch_->PushLayer(
                    D2D1::LayerParameters(D2D1::RectF(0.f, 0.f, face.w, ref_h), rclip.Get()), nullptr);
            }
            scratch_->SetTransform(D2D1::Matrix3x2F::Scale(1.f, -1.f, D2D1::Point2F(face.w * .5f, 0.f)));
            if (art) {
                auto asz = art->GetSize();
                const auto crop = aspect_fill_crop(asz.width, asz.height, face.w, face.h);
                auto sr = D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom());
                scratch_->DrawBitmap(art, D2D1::RectF(0.f, -face.h, face.w, 0.f), 1.f,
                                     D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &sr);
            } else {
                scratch_solid_->SetColor(D2D1::ColorF(grad_pair.second.r, grad_pair.second.g, grad_pair.second.b, 1.f));
                scratch_->FillRectangle(D2D1::RectF(0.f, -face.h, face.w, 0.f), scratch_solid_.Get());
            }
            scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
            if (rclip) scratch_->PopLayer();
            if (FAILED(scratch_->EndDraw())) ref_src.Reset();
            scratch_->SetTarget(nullptr);
        }
    }

    scratch_->SetTarget(card_bmp.Get());
    scratch_->BeginDraw();
    scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
    scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

    // Optical mirror reflection with rounded top corners matching the LP jacket, tight contact occlusion, and silky exponential falloff
    if (reflection && ref_h >= 8.f) {

        const float ref_y = face.bottom() + 0.5f;
        const float ref_top = pal_.light ? 0.30f : 0.54f;
        D2D1_GRADIENT_STOP vstops[6] = {
            {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, ref_top)},
            {0.18f, D2D1::ColorF(1.f, 1.f, 1.f, ref_top * 0.54f)},
            {0.44f, D2D1::ColorF(1.f, 1.f, 1.f, ref_top * 0.20f)},
            {0.72f, D2D1::ColorF(1.f, 1.f, 1.f, ref_top * 0.048f)},
            {0.90f, D2D1::ColorF(1.f, 1.f, 1.f, ref_top * 0.008f)},
            {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.00f)},
        };
        ComPtr<ID2D1GradientStopCollection> vcoll;
        ComPtr<ID2D1LinearGradientBrush> vmask;
        if (SUCCEEDED(scratch_->CreateGradientStopCollection(vstops, 6, &vcoll)) && vcoll) {
            scratch_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, ref_y), D2D1::Point2F(0.f, ref_y + ref_h)),
                vcoll.Get(), &vmask);
        }

        D2D1_GRADIENT_STOP hstops[4] = {
            {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.00f)},
            {0.03f, D2D1::ColorF(1.f, 1.f, 1.f, 1.00f)},
            {0.97f, D2D1::ColorF(1.f, 1.f, 1.f, 1.00f)},
            {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.00f)},
        };
        ComPtr<ID2D1GradientStopCollection> hcoll;
        ComPtr<ID2D1LinearGradientBrush> hmask;
        if (SUCCEEDED(scratch_->CreateGradientStopCollection(hstops, 4, &hcoll)) && hcoll) {
            scratch_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, 0.f), D2D1::Point2F(face.right(), 0.f)),
                hcoll.Get(), &hmask);
        }

        const D2D1_RECT_F ref_bounds = D2D1::RectF(face.x, ref_y, face.right(), ref_y + ref_h);
        scratch_->PushLayer(
            D2D1::LayerParameters(ref_bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                  D2D1::Matrix3x2F::Identity(), 1.f, hmask.Get()),
            nullptr);
        scratch_->PushLayer(
            D2D1::LayerParameters(ref_bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                  D2D1::Matrix3x2F::Identity(), 1.f, vmask.Get()),
            nullptr);
        if (ref_src && scratch_blur_fx_) {
            scratch_blur_fx_->SetInput(0, ref_src.Get());
            scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 1.35f);
            scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
            scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
            scratch_->DrawImage(scratch_blur_fx_.Get(), D2D1::Point2F(face.x, ref_y));
            scratch_blur_fx_->SetInput(0, nullptr);
        } else {
            ComPtr<ID2D1RoundedRectangleGeometry> fb_clip;
            factory_->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(face.x, ref_y, face.right(), ref_y + face.h), rad, rad), &fb_clip);
            if (fb_clip) {
                scratch_->PushLayer(D2D1::LayerParameters(ref_bounds, fb_clip.Get()), nullptr);
            }
            scratch_->SetTransform(D2D1::Matrix3x2F::Scale(1.f, -1.f, D2D1::Point2F(face.cx(), face.bottom())));
            if (art) {
                auto asz = art->GetSize();
                const auto crop = aspect_fill_crop(asz.width, asz.height, face.w, face.h);
                auto sr = D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom());
                scratch_->DrawBitmap(art, D2D1::RectF(face.x, face.y, face.right(), face.bottom()), 1.f,
                                     D2D1_INTERPOLATION_MODE_LINEAR, &sr);
            } else {
                scratch_solid_->SetColor(D2D1::ColorF(grad_pair.second.r, grad_pair.second.g, grad_pair.second.b, 1.f));
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), scratch_solid_.Get());
            }
            scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
            if (fb_clip) scratch_->PopLayer();
        }
        scratch_->PopLayer();
        scratch_->PopLayer();

        // Grounding ambient contact crease right where the LP jacket kisses its mirror reflection
        D2D1_GRADIENT_STOP cstops[3] = {
            {0.00f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.16f : 0.42f)},
            {0.35f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.05f : 0.14f)},
            {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, 0.00f)},
        };
        ComPtr<ID2D1GradientStopCollection> ccoll;
        ComPtr<ID2D1LinearGradientBrush> cbr;
        if (SUCCEEDED(scratch_->CreateGradientStopCollection(cstops, 3, &ccoll)) &&
            SUCCEEDED(scratch_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.bottom() - 0.5f), D2D1::Point2F(0.f, face.bottom() + 7.f)),
                ccoll.Get(), &cbr))) {
            scratch_->FillRectangle(D2D1::RectF(face.x + rad * 0.45f, face.bottom() - 0.5f, face.right() - rad * 0.45f, face.bottom() + 7.f), cbr.Get());
        }
    }

    // Draw main rounded sleeve face with restrained physical cardboard spine crease & chamfered bevel edges
    {
        ComPtr<ID2D1RoundedRectangleGeometry> face_geo;
        factory_->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), rad, rad), &face_geo);
        scratch_->PushLayer(
            D2D1::LayerParameters(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), face_geo.Get()),
            nullptr);
        if (art) {
            auto asz = art->GetSize();
            const auto crop = aspect_fill_crop(asz.width, asz.height, face.w, face.h);
            auto sr = D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom());
            scratch_->DrawBitmap(art, D2D1::RectF(face.x, face.y, face.right(), face.bottom()), 1.f,
                                 D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &sr);
        } else {
            const auto& g = grad_pair;
            D2D1_GRADIENT_STOP gstops[2] = {
                {0.f, D2D1::ColorF(g.first.r, g.first.g, g.first.b, 1.f)},
                {1.f, D2D1::ColorF(g.second.r, g.second.g, g.second.b, 1.f)},
            };
            ComPtr<ID2D1GradientStopCollection> gcoll;
            ComPtr<ID2D1LinearGradientBrush> gbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(gstops, 2, &gcoll)) && gcoll) {
                scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, face.y), D2D1::Point2F(face.right(), face.bottom())),
                    gcoll.Get(), &gbrush);
            }
            if (gbrush) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), gbrush.Get());
            } else {
                scratch_solid_->SetColor(D2D1::ColorF(g.second.r, g.second.g, g.second.b, 1.f));
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), scratch_solid_.Get());
            }
            const float ring_rgb = pal_.light ? 0.08f : 1.f;
            scratch_solid_->SetColor(D2D1::ColorF(ring_rgb, ring_rgb, ring_rgb, 0.08f));
            scratch_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(face.cx(), face.cy()), face.w * 0.28f, face.h * 0.28f),
                                  scratch_solid_.Get(), 1.2f);
            scratch_solid_->SetColor(D2D1::ColorF(ring_rgb, ring_rgb, ring_rgb, 0.05f));
            scratch_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(face.cx(), face.cy()), face.w * 0.19f, face.h * 0.19f),
                                  scratch_solid_.Get(), 0.9f);
            scratch_solid_->SetColor(D2D1::ColorF(ring_rgb, ring_rgb, ring_rgb, 0.11f));
            scratch_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(face.cx(), face.cy()), face.w * 0.10f, face.h * 0.10f),
                                  scratch_solid_.Get(), 1.f);
        }

        // Restrained physical cardboard spine wrap & crease fold on left edge of LP jacket
        {
            const float spine_x = face.x + face.w * 0.036f;
            D2D1_GRADIENT_STOP wstops[4] = {
                {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? 0.11f : 0.060f)},
                {0.28f, D2D1::ColorF(0.f, 0.f, 0.f, 0.00f)},
                {0.78f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.05f : 0.11f)},
                {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.13f : 0.25f)},
            };
            ComPtr<ID2D1GradientStopCollection> wcoll;
            ComPtr<ID2D1LinearGradientBrush> wbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(wstops, 4, &wcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, 0.f), D2D1::Point2F(spine_x, 0.f)),
                    wcoll.Get(), &wbrush))) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, spine_x, face.bottom()), wbrush.Get());
            }

            const float groove_a = pal_.light ? 0.17f : 0.36f;
            D2D1_GRADIENT_STOP gstops[4] = {
                {0.00f, D2D1::ColorF(0.f, 0.f, 0.f, 0.00f)},
                {0.05f, D2D1::ColorF(0.f, 0.f, 0.f, groove_a)},
                {0.95f, D2D1::ColorF(0.f, 0.f, 0.f, groove_a)},
                {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> gcoll;
            ComPtr<ID2D1LinearGradientBrush> gbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(gstops, 4, &gcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.y), D2D1::Point2F(0.f, face.bottom())),
                    gcoll.Get(), &gbrush))) {
                scratch_->FillRectangle(D2D1::RectF(spine_x, face.y, spine_x + 1.8f, face.bottom()), gbrush.Get());
            }

            const float ridge_a = pal_.light ? 0.18f : 0.105f;
            D2D1_GRADIENT_STOP hstops[4] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.00f)},
                {0.06f, D2D1::ColorF(1.f, 0.99f, 0.96f, ridge_a)},
                {0.94f, D2D1::ColorF(1.f, 0.99f, 0.96f, ridge_a * 0.72f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> hcoll;
            ComPtr<ID2D1LinearGradientBrush> hbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(hstops, 4, &hcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.y), D2D1::Point2F(0.f, face.bottom())),
                    hcoll.Get(), &hbrush))) {
                scratch_->FillRectangle(D2D1::RectF(spine_x + 1.8f, face.y, spine_x + 3.2f, face.bottom()), hbrush.Get());
            }

            D2D1_GRADIENT_STOP fstops[2] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, pal_.light ? 0.050f : 0.028f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> fcoll;
            ComPtr<ID2D1LinearGradientBrush> fbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(fstops, 2, &fcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(spine_x + 3.2f, 0.f), D2D1::Point2F(spine_x + 8.5f, 0.f)),
                    fcoll.Get(), &fbrush))) {
                scratch_->FillRectangle(D2D1::RectF(spine_x + 3.2f, face.y, spine_x + 8.5f, face.bottom()), fbrush.Get());
            }
        }

        // Overhead diagonal satin laminate sheen + subtle museum-glass specular sweep
        {
            D2D1_GRADIENT_STOP sstops[4] = {
                {0.00f, D2D1::ColorF(1.f, 0.995f, 0.98f, pal_.light ? 0.19f : 0.145f)},
                {0.26f, D2D1::ColorF(1.f, 0.995f, 0.98f, pal_.light ? 0.055f : 0.042f)},
                {0.52f, D2D1::ColorF(1.f, 1.f, 1.f, 0.00f)},
                {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.025f : 0.085f)},
            };
            ComPtr<ID2D1GradientStopCollection> scoll;
            ComPtr<ID2D1LinearGradientBrush> sbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(sstops, 4, &scoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, face.y), D2D1::Point2F(face.right(), face.bottom())),
                    scoll.Get(), &sbrush))) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), sbrush.Get());
            }
        }

        // Delicate feathered top & dual-side chamfer bevels (sculpted LP jacket edges under 3D perspective)
        {
            D2D1_GRADIENT_STOP tstops[4] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, 0.00f)},
                {0.15f, D2D1::ColorF(1.f, 0.99f, 0.97f, pal_.light ? 0.48f : 0.34f)},
                {0.85f, D2D1::ColorF(1.f, 0.99f, 0.97f, pal_.light ? 0.48f : 0.34f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> tcoll;
            ComPtr<ID2D1LinearGradientBrush> tbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(tstops, 4, &tcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, 0.f), D2D1::Point2F(face.right(), 0.f)),
                    tcoll.Get(), &tbrush))) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.right(), face.y + 2.0f), tbrush.Get());
            }
            D2D1_GRADIENT_STOP tslope[2] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, pal_.light ? 0.13f : 0.095f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> tscoll;
            ComPtr<ID2D1LinearGradientBrush> tsbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(tslope, 2, &tscoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.y + 2.0f), D2D1::Point2F(0.f, face.y + 7.5f)),
                    tscoll.Get(), &tsbrush))) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y + 2.0f, face.right(), face.y + 7.5f), tsbrush.Get());
            }

            D2D1_GRADIENT_STOP sbstops[4] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, 0.00f)},
                {0.12f, D2D1::ColorF(1.f, 0.99f, 0.97f, pal_.light ? 0.30f : 0.22f)},
                {0.76f, D2D1::ColorF(1.f, 0.99f, 0.97f, pal_.light ? 0.14f : 0.11f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.97f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> sbcoll;
            ComPtr<ID2D1LinearGradientBrush> sbbrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(sbstops, 4, &sbcoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.y), D2D1::Point2F(0.f, face.bottom())),
                    sbcoll.Get(), &sbbrush))) {
                scratch_->FillRectangle(D2D1::RectF(face.x, face.y, face.x + 2.0f, face.bottom()), sbbrush.Get());
                scratch_->FillRectangle(D2D1::RectF(face.right() - 2.0f, face.y, face.right(), face.bottom()), sbbrush.Get());
            }

            scratch_solid_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.14f : 0.34f));
            scratch_->FillRectangle(D2D1::RectF(face.x, face.bottom() - 2.2f, face.right(), face.bottom()), scratch_solid_.Get());
        }
        scratch_->PopLayer();
    }
    {
        const float rim_rgb = pal_.light ? 0.08f : 1.f;
        D2D1_GRADIENT_STOP rstops[3] = {
            {0.00f, D2D1::ColorF(rim_rgb, rim_rgb, rim_rgb, pal_.light ? 0.16f : 0.30f)},
            {0.48f, D2D1::ColorF(rim_rgb, rim_rgb, rim_rgb, pal_.light ? 0.07f : 0.115f)},
            {1.00f, D2D1::ColorF(rim_rgb, rim_rgb, rim_rgb, pal_.light ? 0.11f : 0.155f)},
        };
        ComPtr<ID2D1GradientStopCollection> rcoll;
        ComPtr<ID2D1LinearGradientBrush> rbrush;
        if (SUCCEEDED(scratch_->CreateGradientStopCollection(rstops, 3, &rcoll)) &&
            SUCCEEDED(scratch_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(face.x, face.y), D2D1::Point2F(face.right(), face.bottom())),
                rcoll.Get(), &rbrush))) {
            scratch_->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(face.x + 0.65f, face.y + 0.65f, face.right() - 0.65f, face.bottom() - 0.65f), rad, rad),
                rbrush.Get(), 1.30f);
        } else {
            scratch_solid_->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.14f));
            scratch_->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(face.x + 0.5f, face.y + 0.5f, face.right() - 0.5f, face.bottom() - 0.5f), rad, rad),
                scratch_solid_.Get(), 1.0f);
        }
    }

    const HRESULT end_hr = scratch_->EndDraw();
    scratch_->SetTarget(nullptr);
    if (FAILED(end_hr)) return nullptr;

    cf_lru_.push_back(key);
    cf_cards_[key] = {card_bmp, rev, px_size, card_w, card_h, face, reflection, pal_.light, art != nullptr, std::prev(cf_lru_.end())};
    ++coverflow_builds_;
    if (out_w) *out_w = card_w;
    if (out_h) *out_h = card_h;
    if (out_face) *out_face = face;
    return card_bmp.Get();
}

void Renderer::ensure_coverflow_shade_bitmaps() {
    if (!ctx_ || !scratch_ || !factory_) return;
    auto cdiff = [](Color a, Color b) {
        return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
    };
    const Color target_col = pal_.light ? pal_.bg_canvas : lerp_color(rgba(0x04, 0x04, 0x07), pal_.bg_canvas, .65f);
    const float tex_dpi = std::clamp(current_dpi_, 96.f, 192.f);
    if (cf_shade_left_ && cf_shade_right_ && cf_shade_light_ == pal_.light &&
        std::abs(cf_shade_dpi_ - tex_dpi) < .5f && cdiff(cf_shade_bg_, target_col) < .015f) {
        return;
    }
    cf_shade_left_.Reset();
    cf_shade_right_.Reset();
    cf_shade_light_ = pal_.light;
    cf_shade_dpi_ = tex_dpi;
    cf_shade_bg_ = target_col;

    constexpr float card_size = kCoverFlowTextureSize;
    constexpr float margin = kCoverFlowCardMargin;
    const float rad = ui_radius::md * (card_size / 328.f);
    const float total_dip = card_size + margin * 2.f;
    const unsigned sz = std::max(4u, static_cast<unsigned>(std::ceil(total_dip * tex_dpi / 96.f)));
    const Rect face{margin, margin, card_size, card_size};
    const auto props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        tex_dpi, tex_dpi);

    auto build_side = [&](bool left_wing, ComPtr<ID2D1Bitmap1>& out) {
        ComPtr<ID2D1Bitmap1> bmp;
        if (FAILED(scratch_->CreateBitmap(D2D1::SizeU(sz, sz), nullptr, 0, props, &bmp))) return;
        scratch_->SetTarget(bmp.Get());
        scratch_->SetDpi(tex_dpi, tex_dpi);
        scratch_->BeginDraw();
        scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
        scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

        // Volumetric 3D CoverFlow studio shading: inner half recessed behind hero gathers soft shadow,
        // while exposed viewer-facing shoulder catches crisp gallery keylight.
        const float inner_a = pal_.light ? 0.26f : 0.72f;
        const float mid_a = pal_.light ? 0.08f : 0.28f;
        const float outer_a = pal_.light ? 0.01f : 0.04f;
        D2D1_GRADIENT_STOP stops[3] = {
            {0.00f, D2D1::ColorF(target_col.r, target_col.g, target_col.b, inner_a)},
            {0.46f, D2D1::ColorF(target_col.r, target_col.g, target_col.b, mid_a)},
            {1.00f, D2D1::ColorF(target_col.r, target_col.g, target_col.b, outer_a)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> brush;
        const D2D1_POINT_2F p0 = left_wing ? D2D1::Point2F(face.right(), 0.f) : D2D1::Point2F(face.x, 0.f);
        const D2D1_POINT_2F p1 = left_wing ? D2D1::Point2F(face.x, 0.f) : D2D1::Point2F(face.right(), 0.f);
        if (SUCCEEDED(scratch_->CreateGradientStopCollection(stops, 3, &coll)) &&
            SUCCEEDED(scratch_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(p0, p1), coll.Get(), &brush))) {
            scratch_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(face.x, face.y, face.right(), face.bottom()), rad, rad),
                brush.Get());
        }
        // Physical 180g LP gatefold cardboard spine thickness & leading shoulder catchlight (gives angled sleeves real 3D slab volume)
        {
            const float slab_x = left_wing ? (face.x + 0.8f) : (face.right() - 4.4f);
            const float seam_x = left_wing ? (face.x + 4.4f) : (face.right() - 5.8f);
            const float peak_a = pal_.light ? 0.58f : 0.44f;
            D2D1_GRADIENT_STOP estops[4] = {
                {0.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.00f)},
                {0.08f, D2D1::ColorF(1.f, 0.99f, 0.96f, peak_a)},
                {0.86f, D2D1::ColorF(1.f, 0.99f, 0.96f, peak_a * 0.68f)},
                {1.00f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> ecoll;
            ComPtr<ID2D1LinearGradientBrush> ebrush;
            if (SUCCEEDED(scratch_->CreateGradientStopCollection(estops, 4, &ecoll)) &&
                SUCCEEDED(scratch_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, face.y), D2D1::Point2F(0.f, face.bottom())),
                    ecoll.Get(), &ebrush))) {
                scratch_->FillRectangle(D2D1::RectF(slab_x, face.y + rad * .32f, slab_x + 3.4f, face.bottom() - rad * .32f), ebrush.Get());
            }
            scratch_solid_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.16f : 0.42f));
            scratch_->FillRectangle(D2D1::RectF(seam_x, face.y + rad * .36f, seam_x + 1.4f, face.bottom() - rad * .36f), scratch_solid_.Get());
        }
        if (SUCCEEDED(scratch_->EndDraw())) out = bmp;
        scratch_->SetTarget(nullptr);
    };

    build_side(true, cf_shade_left_);
    build_side(false, cf_shade_right_);
}

void Renderer::begin_visual_frame(const State& state) {
    visual_animation_ = false;
    hover_track_title_.clear();
    visual_time_ = state.visual_time;
    reduced_motion_ = state.reduced_motion;
    const bool snap = snapshot_mode_ || reduced_motion_;
    const double dt = (overlay_anim_time_ < 0.0 || visual_time_ < overlay_anim_time_)
        ? 0.016 : std::clamp(visual_time_ - overlay_anim_time_, 0.0, 0.1);
    overlay_anim_time_ = visual_time_;
    const float k = static_cast<float>(1.0 - std::exp(-22.0 * dt));
    auto step_pop = [&](float& cur, bool open) {
        const float target = open ? 1.f : 0.f;
        if (snap) { cur = target; return; }
        cur += (target - cur) * k;
        if (std::abs(target - cur) < 0.005f) cur = target;
        else if (open) visual_animation_ = true;
    };
    step_pop(search_pop_p_, state.search_open);
    step_pop(queue_pop_p_, state.queue_open);
    step_pop(vol_pop_p_, state.vol_open);
    step_pop(sig_pop_p_, state.signal_path_open);
    step_pop(lightbox_pop_p_, state.cover_lightbox_open);
    for (size_t i = 0; i < hover_motion_.size();) {
        if (visual_time_ - hover_motion_[i].time > 1.0) {
            hover_motion_[i] = hover_motion_.back();
            hover_motion_.pop_back();
        } else {
            ++i;
        }
    }
}

float Renderer::hover_progress(Command command, size_t index, bool active) {
    if (snapshot_mode_ || reduced_motion_) return active ? 1.f : 0.f;
    size_t found = hover_motion_.size();
    for (size_t i = 0; i < hover_motion_.size(); ++i) {
        if (hover_motion_[i].command == command && hover_motion_[i].index == index) {
            found = i;
            break;
        }
    }
    if (found == hover_motion_.size()) {
        if (!active) return 0.f;
        hover_motion_.push_back(HoverMotion{command, index, 0.f, visual_time_});
        visual_animation_ = true;
        return 0.f;
    }
    auto& motion = hover_motion_[found];
    const float target = active ? 1.f : 0.f;
    const double dt = std::clamp(visual_time_ - motion.time, 0.0, 0.25);
    motion.time = visual_time_;
    if (dt > 0.0) {
        motion.value += (target - motion.value) * static_cast<float>(1.0 - std::exp(-24.0 * dt));
    }
    if (std::abs(target - motion.value) < 0.005f) {
        motion.value = target;
        if (!active) {
            hover_motion_[found] = hover_motion_.back();
            hover_motion_.pop_back();
            return 0.f;
        }
    } else {
        visual_animation_ = true;
    }
    return motion.value;
}

ID2D1LinearGradientBrush* Renderer::get_accent_grad_brush(bool bright_first) {
    if (!ctx_) return nullptr;
    const size_t slot = bright_first ? 1u : 0u;
    const Color c0 = bright_first ? pal_.accent_bright : pal_.accent;
    const Color c1 = bright_first ? pal_.accent : pal_.accent_bright;
    auto same = [](Color a, Color b) {
        return std::abs(a.r - b.r) < 0.002f && std::abs(a.g - b.g) < 0.002f && std::abs(a.b - b.b) < 0.002f;
    };
    if (!accent_grad_brush_[slot] || !same(accent_grad_a_[slot], c0) || !same(accent_grad_b_[slot], c1)) {
        accent_grad_brush_[slot].Reset();
        const D2D1_GRADIENT_STOP stops[2] = {
            {0.f, D2D1::ColorF(c0.r, c0.g, c0.b, 1.f)},
            {1.f, D2D1::ColorF(c1.r, c1.g, c1.b, 1.f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &coll))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), coll.Get(), &accent_grad_brush_[slot]);
            accent_grad_a_[slot] = c0;
            accent_grad_b_[slot] = c1;
        }
    }
    return accent_grad_brush_[slot].Get();
}

ID2D1LinearGradientBrush* Renderer::get_play_grad_brush() {
    if (!ctx_) return nullptr;
    auto same = [](Color a, Color b) {
        return std::abs(a.r - b.r) < 0.002f && std::abs(a.g - b.g) < 0.002f && std::abs(a.b - b.b) < 0.002f;
    };
    if (!play_grad_brush_ || !same(play_grad_top_, pal_.play_bg_top) || !same(play_grad_bot_, pal_.play_bg_bot)) {
        play_grad_brush_.Reset();
        const D2D1_GRADIENT_STOP stops[2] = {
            {0.f, D2D1::ColorF(pal_.play_bg_top.r, pal_.play_bg_top.g, pal_.play_bg_top.b, 1.f)},
            {1.f, D2D1::ColorF(pal_.play_bg_bot.r, pal_.play_bg_bot.g, pal_.play_bg_bot.b, 1.f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &coll))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), coll.Get(), &play_grad_brush_);
            play_grad_top_ = pal_.play_bg_top;
            play_grad_bot_ = pal_.play_bg_bot;
        }
    }
    return play_grad_brush_.Get();
}

ID2D1LinearGradientBrush* Renderer::get_list_mask_brush() {
    if (!ctx_) return nullptr;
    if (!list_mask_brush_) {
        const D2D1_GRADIENT_STOP mask_stops[3] = {
            {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
            {0.88f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
            {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(mask_stops, 3, &coll))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), coll.Get(), &list_mask_brush_);
        }
    }
    return list_mask_brush_.Get();
}

ID2D1Bitmap1* Renderer::get_foobar_icon_bitmap() {
    if (foobar_icon_bitmap_) return foobar_icon_bitmap_.Get();
    if (foobar_icon_attempted_ || !ctx_) return nullptr;
    foobar_icon_attempted_ = true;
    wchar_t exe_path[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_path, static_cast<DWORD>(std::size(exe_path)));
    if (len == 0 || len >= std::size(exe_path)) return nullptr;
    std::wstring lower_path(exe_path, len);
    std::transform(lower_path.begin(), lower_path.end(), lower_path.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (lower_path.find(L"foobar2000") == std::wstring::npos) return nullptr;

    HICON hicon = nullptr;
    UINT icon_id = 0;
    if (PrivateExtractIconsW(exe_path, 0, 48, 48, &hicon, &icon_id, 1, LR_DEFAULTCOLOR) == 0 || !hicon) {
        ExtractIconExW(exe_path, 0, &hicon, nullptr, 1);
    }
    if (!hicon) return nullptr;
    if (!wic_) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
    }
    if (wic_) {
        ComPtr<IWICBitmap> wic_bmp;
        ComPtr<IWICFormatConverter> conv;
        if (SUCCEEDED(wic_->CreateBitmapFromHICON(hicon, &wic_bmp)) &&
            SUCCEEDED(wic_->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(wic_bmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.f, WICBitmapPaletteTypeCustom))) {
            D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            ctx_->CreateBitmapFromWicBitmap(conv.Get(), &props, &foobar_icon_bitmap_);
        }
    }
    DestroyIcon(hicon);
    return foobar_icon_bitmap_.Get();
}

ID2D1BitmapBrush1* Renderer::get_bitmap_brush(ID2D1Bitmap1* bmp, bool linear) {
    if (!bmp || !ctx_) return nullptr;
    const BitmapBrushKey bkey{bmp, linear};
    auto it = bitmap_brushes_.find(bkey);
    if (it != bitmap_brushes_.end()) return it->second.Get();
    if (bitmap_brushes_.size() > 1280) bitmap_brushes_.clear();
    D2D1_BITMAP_BRUSH_PROPERTIES1 props = D2D1::BitmapBrushProperties1(
        D2D1_EXTEND_MODE_CLAMP,
        D2D1_EXTEND_MODE_CLAMP,
        linear ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    ComPtr<ID2D1BitmapBrush1> brush;
    if (FAILED(ctx_->CreateBitmapBrush(bmp, props, &brush))) return nullptr;
    auto* raw = brush.Get();
    bitmap_brushes_.emplace(bkey, std::move(brush));
    return raw;
}

void Renderer::release_bitmap_brush(ID2D1Bitmap1* bmp) {
    if (!bmp) return;
    bitmap_brushes_.erase({bmp, true});
    bitmap_brushes_.erase({bmp, false});
}

void Renderer::draw_rounded_bitmap(ID2D1Bitmap1* bmp, Rect r, float radius, float opacity, bool crop_fill) {
    if (!bmp || !ctx_ || r.empty()) return;
    auto bsz = bmp->GetSize();
    auto sr = D2D1::RectF(0.f, 0.f, bsz.width, bsz.height);
    if (crop_fill) {
        auto crop = aspect_fill_crop(bsz.width, bsz.height, r.w, r.h);
        sr = D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom());
    }
    auto dr = D2D1::RectF(r.x, r.y, r.right(), r.bottom());
    if (radius <= 0.5f) {
        ctx_->DrawBitmap(bmp, dr, opacity, D2D1_INTERPOLATION_MODE_LINEAR, &sr);
        return;
    }
    // Hardware-accelerated single-pass FillRoundedRectangle via cached ID2D1BitmapBrush1
    // (eliminates CreateRoundedRectangleGeometry + PushLayer/PopLayer offscreen surface switches)
    if (auto* brush = get_bitmap_brush(bmp, true)) {
        const float sw = std::max(1.f, sr.right - sr.left);
        const float sh = std::max(1.f, sr.bottom - sr.top);
        const auto xform =
            D2D1::Matrix3x2F::Translation(-sr.left, -sr.top) *
            D2D1::Matrix3x2F::Scale(r.w / sw, r.h / sh) *
            D2D1::Matrix3x2F::Translation(r.x, r.y);
        brush->SetTransform(xform);
        brush->SetOpacity(std::clamp(opacity, 0.f, 1.f));
        ctx_->FillRoundedRectangle(D2D1::RoundedRect(dr, radius, radius), brush);
        return;
    }
    ComPtr<ID2D1RoundedRectangleGeometry> geo;
    factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(dr, radius, radius), &geo);
    ctx_->PushLayer(
        D2D1::LayerParameters(dr, geo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), opacity),
        nullptr);
    ctx_->DrawBitmap(bmp, dr, 1.f, D2D1_INTERPOLATION_MODE_LINEAR, &sr);
    ctx_->PopLayer();
}

void Renderer::draw_circular_bitmap(ID2D1Bitmap1* bmp, Rect r, float angle_deg, float opacity) {
    if (!bmp || !ctx_ || r.empty()) return;
    auto bsz = bmp->GetSize();
    auto crop = aspect_fill_crop(bsz.width, bsz.height, r.w, r.h);
    auto sr = D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom());
    if (auto* brush = get_bitmap_brush(bmp, true)) {
        const float sw = std::max(1.f, sr.right - sr.left);
        const float sh = std::max(1.f, sr.bottom - sr.top);
        auto xform =
            D2D1::Matrix3x2F::Translation(-sr.left, -sr.top) *
            D2D1::Matrix3x2F::Scale(r.w / sw, r.h / sh) *
            D2D1::Matrix3x2F::Translation(r.x, r.y);
        if (std::abs(angle_deg) > 0.01f) {
            xform = xform * D2D1::Matrix3x2F::Rotation(angle_deg, D2D1::Point2F(r.cx(), r.cy()));
        }
        brush->SetTransform(xform);
        brush->SetOpacity(std::clamp(opacity, 0.f, 1.f));
        ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.cx(), r.cy()), r.w * 0.5f, r.h * 0.5f), brush);
        return;
    }
    auto dr = D2D1::RectF(r.x, r.y, r.right(), r.bottom());
    ComPtr<ID2D1EllipseGeometry> geo;
    factory_->CreateEllipseGeometry(
        D2D1::Ellipse(D2D1::Point2F(r.cx(), r.cy()), r.w * 0.5f, r.h * 0.5f), &geo);
    ctx_->PushLayer(
        D2D1::LayerParameters(dr, geo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), opacity),
        nullptr);
    D2D1_MATRIX_3X2_F prev;
    ctx_->GetTransform(&prev);
    if (std::abs(angle_deg) > 0.01f) {
        ctx_->SetTransform(D2D1::Matrix3x2F::Rotation(angle_deg, D2D1::Point2F(r.cx(), r.cy())) * prev);
    }
    ctx_->DrawBitmap(bmp, dr, 1.f, D2D1_INTERPOLATION_MODE_LINEAR, &sr);
    ctx_->SetTransform(prev);
    ctx_->PopLayer();
}

void Renderer::draw_cover_placeholder(Rect r, float radius, bool circular, std::wstring_view seed_key) {
    if (r.empty()) return;
    uint64_t h = 14695981039346656037ull;
    for (wchar_t ch : seed_key) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
    static constexpr std::pair<Color, Color> kDarkGrads[6] = {
        {rgba(0x52, 0x36, 0x28), rgba(0x1e, 0x18, 0x16)},
        {rgba(0x5a, 0x32, 0x23), rgba(0x20, 0x16, 0x14)},
        {rgba(0x3b, 0x3a, 0x2d), rgba(0x18, 0x19, 0x17)},
        {rgba(0x5a, 0x2e, 0x2a), rgba(0x20, 0x15, 0x16)},
        {rgba(0x3c, 0x43, 0x33), rgba(0x17, 0x1b, 0x17)},
        {rgba(0x4d, 0x3b, 0x28), rgba(0x1d, 0x18, 0x15)},
    };
    static constexpr std::pair<Color, Color> kLightGrads[6] = {
        {rgba(0xd9, 0xc7, 0xa9), rgba(0xf1, 0xe8, 0xd9)},
        {rgba(0xed, 0xd2, 0xb3), rgba(0xf8, 0xed, 0xde)},
        {rgba(0xc9, 0xd2, 0xc2), rgba(0xe9, 0xeb, 0xdf)},
        {rgba(0xe4, 0xc0, 0xb4), rgba(0xf5, 0xe3, 0xd9)},
        {rgba(0xc9, 0xd1, 0xb9), rgba(0xe7, 0xeb, 0xd9)},
        {rgba(0xd9, 0xc9, 0xb5), rgba(0xf0, 0xe6, 0xd7)},
    };
    const size_t idx = seed_key.empty() ? 0u : static_cast<size_t>(h % 6);
    const auto& grad = (pal_.light ? kLightGrads : kDarkGrads)[idx];
    auto& brush = placeholder_brushes_[(pal_.light ? 6u : 0u) + idx];
    if (!brush) {
        D2D1_GRADIENT_STOP stops[2] = {
            {0.f, D2D1::ColorF(grad.first.r, grad.first.g, grad.first.b, 1.f)},
            {1.f, D2D1::ColorF(grad.second.r, grad.second.g, grad.second.b, 1.f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &coll))) {
            ctx_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, 0.f), D2D1::Point2F(1.f, 1.f)),
                coll.Get(), &brush);
        }
    }
    if (brush) {
        brush->SetStartPoint(D2D1::Point2F(r.x, r.y));
        brush->SetEndPoint(D2D1::Point2F(r.right(), r.bottom()));
    }

    Color ring_c = pal_.light ? rgba(0x14, 0x1b, 0x2b, 0.12f) : rgba(255, 255, 255, 0.09f);
    Color ring_soft = pal_.light ? rgba(0x14, 0x1b, 0x2b, 0.06f) : rgba(255, 255, 255, 0.048f);

    if (circular) {
        if (brush) {
            ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.cx(), r.cy()), r.w * 0.5f, r.h * 0.5f), brush.Get());
        } else {
            fill_circle(r.cx(), r.cy(), r.w * 0.5f, grad.second);
        }
        stroke_circle(r.cx(), r.cy(), r.w * 0.30f, ring_soft, 1.f);
        stroke_circle(r.cx(), r.cy(), r.w * 0.12f, ring_c, 1.f);
        return;
    }
    if (brush) {
        if (radius > 0.1f) {
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), radius, radius), brush.Get());
        } else {
            ctx_->FillRectangle(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), brush.Get());
        }
    } else {
        fill_rect(r, grad.second, radius);
    }
    if (r.w >= 48.f) {
        stroke_circle(r.cx(), r.cy(), r.w * 0.28f, ring_soft, 1.2f);
        stroke_circle(r.cx(), r.cy(), r.w * 0.19f, ring_soft, 0.9f);
        stroke_circle(r.cx(), r.cy(), r.w * 0.10f, ring_c, 1.1f);
        fill_circle(r.cx(), r.cy(), std::max(2.f, r.w * 0.025f), ring_c);
    }
}

void Renderer::clip_hits(std::vector<Hit>& hits, size_t first, Rect bounds) {
    auto begin = hits.begin() + first;
    for (auto it = begin; it != hits.end(); ++it) {
        auto& r = it->rect;
        const float right = std::min(r.right(), bounds.right());
        const float bottom = std::min(r.bottom(), bounds.bottom());
        r.x = std::max(r.x, bounds.x);
        r.y = std::max(r.y, bounds.y);
        r.w = std::max(0.f, right - r.x);
        r.h = std::max(0.f, bottom - r.y);
    }
    hits.erase(std::remove_if(begin, hits.end(), [](const Hit& hit) { return hit.rect.empty(); }), hits.end());
}

void Renderer::add_hit(std::vector<Hit>& hits, Rect r, Command cmd, size_t index, int z) {
    if (!r.empty() && (cmd != Command::none || z > 0)) {
        hits.push_back({r, cmd, index, z});
    }
}

} // namespace amber
