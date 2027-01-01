#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace amber {
namespace {
constexpr Color alpha_c(Color color, float alpha) { return {color.r, color.g, color.b, alpha}; }

void dash_rgb_to_hsl(Color c, float& h, float& s, float& l) {
    const float mx = std::max({c.r, c.g, c.b});
    const float mn = std::min({c.r, c.g, c.b});
    l = 0.5f * (mx + mn);
    const float d = mx - mn;
    if (d < 1e-5f) {
        h = 0.f;
        s = 0.f;
        return;
    }
    s = l > 0.5f ? d / (2.f - mx - mn) : d / (mx + mn);
    if (mx == c.r) h = (c.g - c.b) / d + (c.g < c.b ? 6.f : 0.f);
    else if (mx == c.g) h = (c.b - c.r) / d + 2.f;
    else h = (c.r - c.g) / d + 4.f;
    h /= 6.f;
}

Color dash_hsl_to_rgb(float h, float s, float l, float a = 1.f) {
    if (s <= 1e-5f) return {l, l, l, a};
    auto ch = [](float p, float q, float t) {
        if (t < 0.f) t += 1.f;
        if (t > 1.f) t -= 1.f;
        if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
        if (t < 0.5f) return q;
        if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
        return p;
    };
    const float q = l < 0.5f ? l * (1.f + s) : (l + s - l * s);
    const float p = 2.f * l - q;
    return {
        std::clamp(ch(p, q, h + 1.f / 3.f), 0.f, 1.f),
        std::clamp(ch(p, q, h), 0.f, 1.f),
        std::clamp(ch(p, q, h - 1.f / 3.f), 0.f, 1.f),
        a,
    };
}

}

static float responsive_lyric_scale(const State& state, Rect viewport, bool immersive) {
    const float active_sz = immersive ? state.focus_lyric_font_size : state.lyric_font_size;
    float s = std::clamp(active_sz / 30.f, .7f, 2.0f);
    if (immersive) {
        const float vp_fit = std::clamp(std::min(viewport.w / 560.f, viewport.h / 420.f), .66f, 1.0f);
        s *= vp_fit;
    }
    return s;
}

std::pair<float, float> Renderer::dashboard_lyric_scroll_bounds(const State& state, Rect viewport, float step) {
    auto& cache = dashboard_lyric_layout_;
    if (!dwrite_) return {amber_lyric_scroll_base(state, viewport, step),
        std::max(0.f, state.lyrics.size() * step - viewport.h)};
    double sweep{};
    const int active = state.lyrics_synced ? active_lyric_index(state.lyrics,
        std::max(0.0, state.playback.elapsed - state.user_lyric_offset), sweep, state.playback.duration) : -1;
    const float scale = responsive_lyric_scale(state, viewport, state.amber_focus_lyrics);
    const bool full_rebuild = cache.data != state.lyrics.data() || cache.revision != state.lyrics_revision ||
        cache.rows.size() != state.lyrics.size() || cache.width != viewport.w || cache.font != scale ||
        cache.step != step || cache.immersive != state.amber_focus_lyrics ||
        cache.translated != state.show_lyric_trans || cache.romaji != state.show_lyric_romaji;

    auto measure_row = [&](size_t idx, bool is_act) -> DashboardLyricLayout::Row {
        const auto& line = state.lyrics[idx];
        auto height = [&](std::wstring_view text, float size, unsigned weight) {
            auto block = make_text_layout(text, std::max(20.f, viewport.w - (cache.immersive ? 36.f : 0.f)), 100000.f, size, weight,
                DWRITE_TEXT_ALIGNMENT_CENTER, false, true, false, true);
            DWRITE_TEXT_METRICS metrics{};
            if (block) block->GetMetrics(&metrics);
            return std::ceil(std::max(size * 1.16f, metrics.height)) + 1.f;
        };
        const float orig_sz = cache.immersive
            ? ((is_act ? 38.f : 26.f) * scale)
            : ((is_act ? 17.5f : 13.8f) * scale);
        const unsigned orig_wt = is_act ? 600u : (cache.immersive ? 500u : 400u);
        const float trans_sz = cache.immersive
            ? ((is_act ? 19.f : 16.5f) * scale)
            : (13.0f * scale);
        const float original = height(line.orig, orig_sz, orig_wt);
        const float romaji = cache.romaji && !line.romaji.empty()
            ? height(line.romaji, (cache.immersive ? 14.5f : 11.8f) * scale, 400) : 0.f;
        const float translation = cache.translated && !line.trans.empty()
            ? height(line.trans, trans_sz, (cache.immersive && is_act) ? 500u : 400u) : 0.f;
        const float gaps = (romaji > 0.f ? (cache.immersive ? 3.f : 2.f) : 0.f) +
            (translation > 0.f ? (cache.immersive ? 6.5f : 3.5f) : 0.f);
        const float pad = cache.immersive
            ? ((is_act ? 32.f : 24.f) * scale)
            : ((is_act ? 20.f : 15.f) * scale);
        const float row_height = original + romaji + translation + gaps + pad;
        return {0.f, row_height, original, romaji, translation};
    };

    if (full_rebuild) {
        cache = {};
        cache.data = state.lyrics.data();
        cache.revision = state.lyrics_revision;
        cache.width = viewport.w;
        cache.font = scale;
        cache.step = step;
        cache.active = active;
        cache.immersive = state.amber_focus_lyrics;
        cache.translated = state.show_lyric_trans;
        cache.romaji = state.show_lyric_romaji;
        cache.rows.reserve(state.lyrics.size());
        for (size_t i = 0; i < state.lyrics.size(); ++i) {
            auto r = measure_row(i, static_cast<int>(i) == active);
            r.top = cache.total;
            cache.total += r.height;
            cache.rows.push_back(r);
        }
        dashboard_lyric_motion_.time = -1.0;
    } else if (cache.active != active) {
        const int prev = cache.active;
        cache.active = active;
        if (prev >= 0 && prev < static_cast<int>(cache.rows.size())) {
            cache.rows[static_cast<size_t>(prev)] = measure_row(static_cast<size_t>(prev), false);
        }
        if (active >= 0 && active < static_cast<int>(cache.rows.size())) {
            cache.rows[static_cast<size_t>(active)] = measure_row(static_cast<size_t>(active), true);
        }
        float y = 0.f;
        for (auto& r : cache.rows) {
            r.top = y;
            y += r.height;
        }
        cache.total = y;
    }
    const float maximum = std::max(0.f, cache.total - (state.lyrics_synced ? step : viewport.h));
    const auto* row = active >= 0 && active < static_cast<int>(cache.rows.size()) ? &cache.rows[active] : nullptr;
    const float base = state.amber_lyric_browse_until > state.visual_time && dashboard_lyric_motion_.time >= 0.0
        ? dashboard_lyric_motion_.base : row ? std::clamp(row->top + (row->height - step) * .5f, 0.f, maximum) : 0.f;
    return {base, maximum};
}

void Renderer::draw_dashboard_waveform(const State& state, Rect plot, float progress) {
    if (plot.empty()) return;
    const float scale = current_dpi_ / 96.f;
    auto snap = [scale](float v) { return std::round(v * scale) / scale; };
    const float clamped_p = std::clamp(progress, 0.f, 1.f);
    const float head = plot.x + plot.w * clamped_p;
    const float cy = snap(plot.cy());
    const auto plain_track = [&] {
        const Color track_col = state.playback.duration > 0.0
            ? pal_.ring_strong
            : alpha_c(pal_.ink_primary, pal_.light ? .10f : .12f);
        fill_rect({plot.x, cy - 1.5f, plot.w, 3.f}, track_col, 1.5f);
        if (head > plot.x) fill_rect({plot.x, cy - 1.5f, head - plot.x, 3.f}, pal_.accent, 1.5f);
        if (state.playback.duration > 0.0 && clamped_p > .001f) {
            const float cx = std::clamp(snap(head), plot.x + 1.f, std::max(plot.x + 1.f, plot.right() - 1.f));
            fill_rect({cx - .85f, cy - 5.f, 1.7f, 10.f}, pal_.light ? pal_.accent : rgba(0xff, 0xfb, 0xf0, .96f), .85f);
        }
    };
    if (!state.amber_options.waveform || !state.waveform || !factory_) {
        plain_track();
        return;
    }

    // Precision Hi-Fi Acoustic Pill-Bar Waveform (Roon / Plexamp / Apple Studio Aesthetic):
    // Clean, pixel-snapped vertical rounded micro-pills with real musical dynamics, sub-pixel played frontier & zero visual clutter
    const TrackWaveform* src = state.waveform.get();
    const float max_half = std::clamp((plot.h - 10.f) * .45f, 7.f, 10.5f);
    const float bar_w = 2.5f;
    const float pitch = 4.6f;
    const int bars = std::clamp(static_cast<int>(std::floor((plot.w + (pitch - bar_w)) / pitch)), 14, 96);
    const float total_w = static_cast<float>(bars - 1) * pitch + bar_w;
    const float start_x = plot.x + (plot.w - total_w) * .5f;
    const float end_x = start_x + total_w;
    const float head_x = std::clamp(head, start_x, end_x);
    const float axis_y = snap(plot.cy());

    const bool hover_seek = !state.scrubbing && state.hover_command == Command::seek_ratio &&
        state.playback.duration > 0.0 && state.scrub_hover_ratio >= 0.f && !state.queue_open && !state.vol_open;
    const float hover_x = hover_seek
        ? std::clamp(plot.x + plot.w * std::clamp(state.scrub_hover_ratio, 0.f, 1.f), start_x, end_x)
        : -1.f;

    std::array<float, 96> raw_e{};
    float e_min = 1.f, e_max = 0.f;
    for (int i = 0; i < bars; ++i) {
        const size_t first = static_cast<size_t>(i) * TrackWaveform::columns / static_cast<size_t>(bars);
        const size_t end = std::max(first + 1, static_cast<size_t>(i + 1) * TrackWaveform::columns / static_cast<size_t>(bars));
        float peak = 0.f, rms_acc = 0.f;
        for (size_t j = first; j < end && j < TrackWaveform::columns; ++j) {
            peak = std::max({peak, src->positive[j], src->negative[j]});
            rms_acc += src->rms[j];
        }
        const float rms_avg = rms_acc / static_cast<float>(std::max<size_t>(1, end - first));
        const float v = std::clamp(peak * .50f + rms_avg * .60f, 0.f, 1.f);
        raw_e[static_cast<size_t>(i)] = v;
        e_min = std::min(e_min, v);
        e_max = std::max(e_max, v);
    }
    const float dyn_span = std::max(.16f, e_max - e_min * .62f);

    const Color played_col = pal_.light
        ? lerp_oklab(pal_.accent, pal_.accent_bright, .24f)
        : lerp_oklab(pal_.accent, pal_.accent_bright, .62f);
    const Color played_tail = pal_.light
        ? lerp_oklab(pal_.accent, pal_.ink_secondary, .04f)
        : lerp_oklab(pal_.accent, pal_.accent_bright, .18f);
    const Color played_tip = pal_.light
        ? lerp_oklab(pal_.accent_bright, rgba(0xff, 0xff, 0xff), .28f)
        : lerp_oklab(pal_.accent_bright, rgba(0xff, 0xfd, 0xf6), .58f);
    const Color unplayed_col = pal_.light
        ? alpha_c(lerp_oklab(pal_.ink_primary, pal_.accent, .14f), .24f)
        : alpha_c(lerp_oklab(rgba(0xf0, 0xf3, 0xfa), pal_.accent_bright, .14f), .30f);
    const Color preview_col = alpha_c(played_col, pal_.light ? .58f : .64f);

    // Whisper horizontal acoustic axis anchoring the waveform bars cleanly at rest
    fill_rect({start_x, axis_y - .5f, total_w, 1.f},
        pal_.light ? alpha_c(lerp_color(pal_.ink_primary, pal_.accent, .16f), .075f)
                   : alpha_c(rgba(0xff, 0xff, 0xff), .070f));

    const float rad = bar_w * .5f;
    for (int i = 0; i < bars; ++i) {
        const float p0 = raw_e[static_cast<size_t>(std::max(0, i - 1))];
        const float p1 = raw_e[static_cast<size_t>(i)];
        const float p2 = raw_e[static_cast<size_t>(std::min(bars - 1, i + 1))];
        const float smooth_e = p0 * .18f + p1 * .64f + p2 * .18f;
        const float norm = std::clamp((smooth_e - e_min * .56f) / dyn_span, 0.f, 1.f);
        const float edge_dist = static_cast<float>(std::min(i, bars - 1 - i));
        const float edge_taper = edge_dist < 2.f ? (.58f + .21f * edge_dist) : 1.f;
        const float shaped = std::pow(norm, 1.12f) * edge_taper;
        const float half_h = std::max(1.6f, max_half * (.15f + .85f * shaped));
        const float bx = snap(start_x + static_cast<float>(i) * pitch);
        const float by = snap(axis_y - half_h);
        const float bh = std::max(3.2f, snap(half_h * 2.f));
        const Rect bar_rc{bx, by, bar_w, bh};
        const float bcx = bx + bar_w * .5f;

        const bool in_preview = hover_seek && ((hover_x > head_x && bcx > head_x && bcx <= hover_x) ||
            (hover_x < head_x && bcx >= hover_x && bcx <= head_x));

        if (bx + bar_w <= head_x) {
            const float pos_t = bars > 1 ? static_cast<float>(i) / static_cast<float>(bars - 1) : 0.f;
            const float near_head = std::clamp(1.f - (head_x - bcx) / 30.f, 0.f, 1.f);
            Color c = lerp_color(lerp_color(played_tail, played_col, .25f + .75f * pos_t), played_tip, near_head * .70f);
            if (in_preview) c = alpha_c(c, .56f);
            fill_rect(bar_rc, c, rad);
        } else if (bx >= head_x) {
            fill_rect(bar_rc, in_preview ? preview_col : unplayed_col, rad);
        } else {
            // Exact sub-pixel frontier bar straddling head_x: smooth partial fill + subtle luminous accent glow
            fill_rect(bar_rc, in_preview ? preview_col : unplayed_col, rad);
            ctx_->PushAxisAlignedClip(D2D1::RectF(bx, by - 1.f, head_x, by + bh + 1.f), D2D1_ANTIALIAS_MODE_ALIASED);
            fill_rect(bar_rc, played_tip, rad);
            ctx_->PopAxisAlignedClip();
        }
    }

    // Precision playhead glow ONLY when actively hovering or scrubbing (keeps resting waveform pure and architectural)
    if (hover_seek || state.scrubbing) {
        const float gx = std::clamp(snap(state.scrubbing ? head_x : hover_x), start_x, end_x);
        const float gh = max_half * 2.1f;
        const Color cur_c = state.scrubbing
            ? (pal_.light ? pal_.accent : rgba(0xff, 0xfd, 0xf6, .96f))
            : alpha_c(pal_.ink_primary, pal_.light ? .42f : .52f);
        if (state.scrubbing) {
            fill_rect({gx - 3.5f, axis_y - gh * .5f, 7.f, gh},
                alpha_c(played_col, pal_.light ? .20f : .26f), 3.5f);
        }
        fill_rect({gx - .9f, axis_y - gh * .5f, 1.8f, gh}, cur_c, .9f);
    }
}

float Renderer::dashboard_page_progress() const {
    if (dashboard_page_motion_.started < 0.0) return 1.f;
    const float t = static_cast<float>(std::clamp((visual_time_ - dashboard_page_motion_.started) / .24, 0.0, 1.0));
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

float Renderer::focus_transition_progress() const {
    if (focus_motion_.started < 0.0) return 1.f;
    const float t = static_cast<float>(std::clamp((visual_time_ - focus_motion_.started) / .28, 0.0, 1.0));
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

void Renderer::prepare_dashboard_transition(const State& state, const AmberLayout& layout) {
    auto& motion = dashboard_page_motion_;
    const bool direct_page = snapshot_mode_ || reduced_motion_;
    const D2D1_SIZE_U scene_px = scene_bitmap_ ? scene_bitmap_->GetPixelSize() : D2D1::SizeU(0, 0);
    if (!state.amber_dashboard) {
        motion = {};
        focus_motion_ = {};
        return;
    }
    if (!direct_page && focus_motion_.initialized && focus_motion_.last_focus != state.amber_focus_lyrics &&
        scene_bitmap_ && scene_px.width > 1 && scene_px.height > 1 &&
        focus_motion_.width == scene_px.width && focus_motion_.height == scene_px.height &&
        std::abs(focus_motion_.dpi - current_dpi_) <= 0.5f && ctx_) {
        const auto bmp_props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            current_dpi_, current_dpi_);
        if (!focus_motion_.outgoing ||
            focus_motion_.outgoing->GetPixelSize().width != scene_px.width ||
            focus_motion_.outgoing->GetPixelSize().height != scene_px.height) {
            focus_motion_.outgoing.Reset();
            ctx_->CreateBitmap(scene_px, nullptr, 0, bmp_props, &focus_motion_.outgoing);
        }
        if (focus_motion_.outgoing) {
            const HRESULT hr = focus_motion_.outgoing->CopyFromBitmap(nullptr, scene_bitmap_.Get(), nullptr);
            if (SUCCEEDED(hr)) {
                focus_motion_.started = visual_time_;
            } else {
                focus_motion_.outgoing.Reset();
                focus_motion_.started = -1.0;
            }
        }
    } else if (direct_page || focus_motion_.width != scene_px.width || focus_motion_.height != scene_px.height ||
               std::abs(focus_motion_.dpi - current_dpi_) > 0.5f ||
               (focus_motion_.started >= 0.0 && focus_transition_progress() >= 1.f)) {
        focus_motion_.outgoing.Reset();
        focus_motion_.started = -1.0;
    }
    focus_motion_.initialized = true;
    focus_motion_.last_focus = state.amber_focus_lyrics;
    focus_motion_.dpi = current_dpi_;
    focus_motion_.width = scene_px.width;
    focus_motion_.height = scene_px.height;

    if (state.amber_focus_lyrics) {
        motion = {};
        return;
    }
    const int mode = state.favorites_view ? 3 :
        state.depth == Depth::tracks ? 1 :
        state.album_mode == AlbumMode::grid ? 2 :
        state.album_mode == AlbumMode::list ? 4 : 0;
    const float scale = current_dpi_ / 96.f;
    const bool floating_dock = layout.width >= 760.f;
    const float center_bottom = floating_dock ? (layout.dock.y - 2.f) : (layout.dock.y - 6.f);
    const int left_i = std::max(0, static_cast<int>(std::floor((layout.main_panel.x + 4.f) * scale)));
    const int top_i = std::max(0, static_cast<int>(std::floor((layout.main_header.bottom() + 6.f) * scale)));
    const int right_i = static_cast<int>(std::ceil((layout.main_panel.right() - (layout.lyrics_panel.empty() ? (floating_dock ? 8.f : 6.f) : 4.f)) * scale));
    const int bottom_i = static_cast<int>(std::ceil(std::min(layout.main_panel.bottom(), center_bottom) * scale));
    if (right_i <= left_i + 1 || bottom_i <= top_i + 1) {
        motion = {};
        return;
    }
    const auto left = static_cast<UINT32>(left_i);
    const auto top = static_cast<UINT32>(top_i);
    const auto width = static_cast<UINT32>(right_i - left_i);
    const auto height = static_cast<UINT32>(bottom_i - top_i);
    const Rect bounds{left / scale, top / scale, width / scale, height / scale};
    const bool same_surface = motion.bounds.x == bounds.x && motion.bounds.y == bounds.y &&
        motion.bounds.w == bounds.w && motion.bounds.h == bounds.h && motion.dpi == current_dpi_ &&
        motion.light == pal_.light;
    const bool drawer_open = layout.width < kAmberRailWidth && state.drawer_open;
    motion.page.Reset();
    if (direct_page || !same_surface || visual_time_ < motion.started || drawer_open) {
        motion.started = -1.0;
        motion.outgoing.Reset();
    } else if (mode != motion.mode && motion.mode >= 0) {
        if (scene_bitmap_ && ctx_ && motion.capture_rect.right <= scene_px.width &&
            motion.capture_rect.bottom <= scene_px.height &&
            motion.capture_rect.right > motion.capture_rect.left &&
            motion.capture_rect.bottom > motion.capture_rect.top) {
            const auto out_sz = D2D1::SizeU(width, height);
            if (!motion.outgoing ||
                motion.outgoing->GetPixelSize().width != out_sz.width ||
                motion.outgoing->GetPixelSize().height != out_sz.height) {
                motion.outgoing.Reset();
                const auto bmp_props = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    current_dpi_, current_dpi_);
                ctx_->CreateBitmap(out_sz, nullptr, 0, bmp_props, &motion.outgoing);
            }
            if (motion.outgoing) {
                const HRESULT hr = motion.outgoing->CopyFromBitmap(nullptr, scene_bitmap_.Get(), &motion.capture_rect);
                if (FAILED(hr)) motion.outgoing.Reset();
            }
        } else {
            motion.outgoing.Reset();
        }
        motion.from_mode = motion.mode;
        motion.started = visual_time_;
    }
    if (dashboard_page_progress() >= 1.f) {
        motion.interrupted = false;
        motion.started = -1.0;
        motion.outgoing.Reset();
    }
    motion.covers.clear();
    motion.mode = mode;
    motion.bounds = bounds;
    motion.capture_rect = D2D1::RectU(left, top, left + width, top + height);
    motion.dpi = current_dpi_;
    motion.light = pal_.light;
}

void Renderer::draw_hero_aura(const std::wstring& key, const Pixels* px, Rect cover, float intensity,
    float radius_scale, float y_offset_frac) {
    if (!px || px->width == 0 || intensity <= .001f || cover.empty()) return;
    ++dashboard_surface_.hero_aura_clock;
    HeroAuraEntry* hit = nullptr;
    HeroAuraEntry* oldest = &dashboard_surface_.hero_auras[0];
    for (auto& slot : dashboard_surface_.hero_auras) {
        if (slot.key == key && slot.rev == px->revision && slot.light == pal_.light && slot.aura0 && slot.aura1) {
            hit = &slot;
            break;
        }
        if (slot.used < oldest->used) oldest = &slot;
    }
    if (!hit) {
        hit = oldest;
        hit->key = key;
        hit->rev = px->revision;
        hit->light = pal_.light;
        hit->aura0.Reset();
        hit->aura1.Reset();
        auto purify_aura = [&](Color src) -> Color {
            const Oklch lch = srgb_to_oklch(src);
            if (lch.C < 0.024f) {
                return pal_.light ? oklch_to_srgb(.78f, .022f, 4.55f, 1.f)
                                  : oklch_to_srgb(.56f, .068f, 4.62f, 1.f);
            }
            if (pal_.light) {
                return oklch_to_srgb(std::clamp(lch.L, .56f, .76f), std::clamp(lch.C * 1.12f, .09f, .17f), lch.h, 1.f);
            }
            float h = lch.h;
            const bool is_green = (h >= 1.80f && h <= 3.18f);
            if (h >= 1.42f && h < 1.80f) h -= 0.10f;
            else if (is_green) h = std::clamp(h + 0.24f, 2.74f, 3.32f);
            const float c_max = is_green ? .138f : .205f;
            const float l_max = is_green ? .60f : .74f;
            return oklch_to_srgb(std::clamp(lch.L * 1.12f + .16f, .50f, l_max), std::clamp(lch.C * (is_green ? .96f : 1.22f), .10f, c_max), h, 1.f);
        };
        const Color aura0 = purify_aura(px->mesh_colors[0]);
        const Color aura1 = purify_aura(px->mesh_colors[1]);
        const float base_a = pal_.light ? .38f : .42f;
        auto make_aura = [&](Color col, ComPtr<ID2D1RadialGradientBrush>& out) {
            const D2D1_GRADIENT_STOP astops[] = {
                {0.f, D2D1::ColorF(col.r, col.g, col.b, base_a)},
                {.20f, D2D1::ColorF(col.r, col.g, col.b, base_a * .82f)},
                {.42f, D2D1::ColorF(col.r, col.g, col.b, base_a * .50f)},
                {.64f, D2D1::ColorF(col.r, col.g, col.b, base_a * .22f)},
                {.84f, D2D1::ColorF(col.r, col.g, col.b, base_a * .06f)},
                {1.f, D2D1::ColorF(col.r, col.g, col.b, 0.f)},
            };
            ComPtr<ID2D1GradientStopCollection> acoll;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(astops, 6, &acoll)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), acoll.Get(), &out);
        };
        make_aura(aura0, hit->aura0);
        make_aura(aura1, hit->aura1);
    }
    hit->used = dashboard_surface_.hero_aura_clock;
    const float scale_a = (pal_.light ? (.15f / .16f) : (.22f / .24f)) * intensity;
    const float ar = std::max(cover.w, cover.h) * radius_scale;
    auto paint_cached = [&](ID2D1RadialGradientBrush* br, float cx, float cy, float rx, float ry, float op) {
        if (!br || op <= .001f) return;
        br->SetCenter({cx, cy});
        br->SetRadiusX(rx);
        br->SetRadiusY(ry);
        br->SetOpacity(std::clamp(op, 0.f, 1.f));
        ctx_->FillRectangle(D2D1::RectF(cx - rx, cy - ry, cx + rx, cy + ry), br);
    };
    paint_cached(hit->aura0.Get(), cover.cx() - cover.w * .08f, cover.cy() + cover.h * y_offset_frac, ar, ar * .80f, std::min(1.f, scale_a));
    paint_cached(hit->aura1.Get(), cover.cx() + cover.w * .10f, cover.cy() + cover.h * (y_offset_frac * .8f), ar * .86f, ar * .74f, std::min(1.f, scale_a * .66f));
}

void Renderer::draw_sleeve_finish(Rect cover, float radius) {
    if (cover.empty()) return;
    auto& s = dashboard_surface_;
    if (!s.sleeve_gloss || !s.sleeve_rim || !s.sleeve_spine_shadow || !s.sleeve_spine_hi ||
        !s.sleeve_top_bevel || !s.sleeve_side_bevel || s.sleeve_light != pal_.light) {
        s.sleeve_light = pal_.light;
        s.sleeve_gloss.Reset();
        s.sleeve_rim.Reset();
        s.sleeve_spine_wrap.Reset();
        s.sleeve_spine_shadow.Reset();
        s.sleeve_spine_hi.Reset();
        s.sleeve_top_bevel.Reset();
        s.sleeve_side_bevel.Reset();
        auto make_lin = [&](std::span<const D2D1_GRADIENT_STOP> stops, D2D1_POINT_2F end_pt, ComPtr<ID2D1LinearGradientBrush>& out) {
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, end_pt), c.Get(), &out);
        };
        const D2D1_GRADIENT_STOP gloss[] = {
            {0.f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .055f : .042f)},
            {.28f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .012f : .008f)},
            {.58f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
        make_lin(gloss, {1.f, 1.f}, s.sleeve_gloss);
        const Color rc = pal_.light ? rgba(0x14, 0x18, 0x22) : rgba(0xff, 0xff, 0xff);
        const D2D1_GRADIENT_STOP rim_stops[] = {
            {0.f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .085f : .105f)},
            {.46f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .038f : .045f)},
            {1.f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .060f : .065f)}};
        make_lin(rim_stops, {1.f, 1.f}, s.sleeve_rim);
        const D2D1_GRADIENT_STOP wstops[] = {
            {0.f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .11f : .060f)},
            {.28f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)},
            {.76f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .048f : .10f)},
            {1.f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .12f : .22f)}};
        make_lin(wstops, {1.f, 0.f}, s.sleeve_spine_wrap);
        const float sa = pal_.light ? .15f : .34f;
        const D2D1_GRADIENT_STOP sstops[] = {
            {0.f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)},
            {.06f, D2D1::ColorF(0.f, 0.f, 0.f, sa)},
            {.94f, D2D1::ColorF(0.f, 0.f, 0.f, sa)},
            {1.f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)}};
        make_lin(sstops, {0.f, 1.f}, s.sleeve_spine_shadow);
        const float ha = pal_.light ? .24f : .135f;
        const D2D1_GRADIENT_STOP hstops[] = {
            {0.f, D2D1::ColorF(1.f, .99f, .96f, 0.f)},
            {.07f, D2D1::ColorF(1.f, .99f, .96f, ha)},
            {.93f, D2D1::ColorF(1.f, .99f, .96f, ha * .74f)},
            {1.f, D2D1::ColorF(1.f, .99f, .96f, 0.f)}};
        make_lin(hstops, {0.f, 1.f}, s.sleeve_spine_hi);
        const float ta = pal_.light ? .50f : .28f;
        const D2D1_GRADIENT_STOP tstops[] = {
            {0.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)},
            {.14f, D2D1::ColorF(1.f, .99f, .97f, ta)},
            {.86f, D2D1::ColorF(1.f, .99f, .97f, ta)},
            {1.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)}};
        make_lin(tstops, {1.f, 0.f}, s.sleeve_top_bevel);
        const D2D1_GRADIENT_STOP sbstops[] = {
            {0.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)},
            {.08f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .32f : .22f)},
            {.56f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .17f : .135f)},
            {.92f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .08f : .065f)},
            {1.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)}};
        make_lin(sbstops, {0.f, 1.f}, s.sleeve_side_bevel);
    }
    const auto rr = D2D1::RoundedRect(D2D1::RectF(cover.x, cover.y, cover.right(), cover.bottom()), radius, radius);
    const bool large_sleeve = cover.w >= 110.f && cover.h >= 110.f;

    if (dashboard_surface_.sleeve_gloss) {
        dashboard_surface_.sleeve_gloss->SetStartPoint({cover.x, cover.y});
        dashboard_surface_.sleeve_gloss->SetEndPoint({cover.right(), cover.bottom()});
        ctx_->FillRoundedRectangle(rr, dashboard_surface_.sleeve_gloss.Get());
    }

    // Subtle atmospheric top micro-bevel only (removes harsh side white outlines so jackets melt naturally into the backdrop)
    if (large_sleeve && cover.w > radius * 2.f + 8.f && cover.h > radius * 2.f + 8.f) {
        if (dashboard_surface_.sleeve_top_bevel) {
            const float tx0 = cover.x + radius * .70f;
            const float tx1 = cover.right() - radius * .70f;
            dashboard_surface_.sleeve_top_bevel->SetStartPoint({tx0, 0.f});
            dashboard_surface_.sleeve_top_bevel->SetEndPoint({tx1, 0.f});
            dashboard_surface_.sleeve_top_bevel->SetOpacity(pal_.light ? .52f : .38f);
            ctx_->FillRectangle(D2D1::RectF(tx0, cover.y + .5f, tx1, cover.y + 1.35f),
                dashboard_surface_.sleeve_top_bevel.Get());
            dashboard_surface_.sleeve_top_bevel->SetOpacity(1.f);
        }
        fill_rect({cover.x + radius, cover.bottom() - 1.2f, cover.w - radius * 2.f, 0.85f},
            rgba(0x00, 0x00, 0x00, pal_.light ? .08f : .22f));
    } else if (cover.w >= 48.f && cover.w > radius * 2.f + 8.f) {
        fill_rect({cover.x + radius, cover.y + .75f, cover.w - radius * 2.f, 1.f},
            rgba(0xff, 0xff, 0xff, pal_.light ? .26f : .12f));
    }

    if (dashboard_surface_.sleeve_rim) {
        dashboard_surface_.sleeve_rim->SetStartPoint({cover.x, cover.y});
        dashboard_surface_.sleeve_rim->SetEndPoint({cover.right(), cover.bottom()});
        dashboard_surface_.sleeve_rim->SetOpacity(pal_.light ? .48f : .40f);
        const Rect rim = cover.inset(.5f, .5f);
        ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()), radius, radius),
            dashboard_surface_.sleeve_rim.Get(), 1.f);
        dashboard_surface_.sleeve_rim->SetOpacity(1.f);
    }
}

void Renderer::draw_wall_sleeve_shadow(Rect cover, float radius, float hover) {
    if (cover.empty()) return;
    // Ultra-soft wide atmospheric elevation shadow (melts jackets organically into the living canvas without dark cutouts)
    const Rect ambient{cover.x + 5.f, cover.y + 7.f, std::max(1.f, cover.w - 10.f), std::max(1.f, cover.h - 5.f)};
    draw_soft_shadow(ambient, radius, 40.f, 10.f + 5.f * hover,
        (pal_.light ? .082f : .195f) + (pal_.light ? .040f : .095f) * hover);
    const Rect contact{cover.x + cover.w * .10f, cover.bottom() - 2.f, cover.w * .80f, 3.5f};
    draw_soft_shadow(contact, 2.f, 16.f, 2.5f + 2.f * hover,
        (pal_.light ? .068f : .15f) * (1.f - .25f * hover));
}

void Renderer::draw_glass_capsule(Rect r, float radius, float hover, bool pressed, bool active, float alpha_scale) {
    if (r.empty() || alpha_scale <= .005f) return;
    const float cr = std::min(radius, std::min(r.w, r.h) * .5f);
    const auto rr = D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), cr, cr);

    // Luminous Liquid Ambient Glass pill (bright frosted sheen & crisp specular Fresnel rim)
    if (pressed) {
        fill_rect(r, alpha_c(pal_.row_active, pal_.row_active.a * alpha_scale), cr);
    } else if (active) {
        const Color base = pal_.light
            ? lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent, .14f)
            : lerp_oklab(rgba(0xe8, 0xee, 0xfc), pal_.accent_bright, .38f);
        fill_rect(r, alpha_c(base, (pal_.light ? .66f : (.22f + .10f * hover)) * alpha_scale), cr);
    } else if (dashboard_surface_.glass_pill_fill) {
        dashboard_surface_.glass_pill_fill->SetStartPoint({0.f, r.y});
        dashboard_surface_.glass_pill_fill->SetEndPoint({0.f, r.bottom()});
        dashboard_surface_.glass_pill_fill->SetOpacity(std::clamp(alpha_scale, 0.f, 1.f));
        ctx_->FillRoundedRectangle(rr, dashboard_surface_.glass_pill_fill.Get());
        dashboard_surface_.glass_pill_fill->SetOpacity(1.f);
        if (hover > .01f) {
            fill_rect(r, pal_.light ? rgba(0xff, 0xff, 0xff, .26f * hover * alpha_scale)
                                    : rgba(0xff, 0xff, 0xff, .12f * hover * alpha_scale), cr);
        }
    } else {
        fill_rect(r, alpha_c(lerp_color(pal_.chip_bg, pal_.chip_bg_hover, hover), alpha_scale), cr);
    }

    // Soft top refraction specular glint inside wider glass pills
    if (r.w > cr * 2.f + 10.f && r.h >= 24.f && dashboard_surface_.dock_sheen) {
        const float sx0 = r.x + cr * .75f;
        const float sx1 = r.right() - cr * .75f;
        dashboard_surface_.dock_sheen->SetStartPoint({sx0, r.y + .7f});
        dashboard_surface_.dock_sheen->SetEndPoint({sx1, r.y + .7f});
        dashboard_surface_.dock_sheen->SetOpacity((pal_.light ? .72f : .46f) * alpha_scale);
        ctx_->FillRectangle(D2D1::RectF(sx0, r.y + .55f, sx1, r.y + 1.35f), dashboard_surface_.dock_sheen.Get());
        dashboard_surface_.dock_sheen->SetOpacity(1.f);
    }

    // Luminous crystal-clear optical glass rim catching crisp ambient light
    const Rect rim_r = r.inset(.5f, .5f);
    if (active) {
        stroke_rect(rim_r, alpha_c(pal_.light ? pal_.accent : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .42f),
            (pal_.light ? .40f : .44f) * alpha_scale), cr, 1.f);
    } else if (pal_.light) {
        stroke_rect(r.inset(1.f, 1.f), rgba(0xff, 0xff, 0xff, (.94f + .06f * hover) * alpha_scale), std::max(0.f, cr - 1.f), .95f);
        stroke_rect(rim_r, rgba(0x16, 0x1e, 0x30, (.085f + .045f * hover) * alpha_scale), cr, .85f);
    } else {
        stroke_rect(r.inset(1.2f, 1.2f), rgba(0xff, 0xff, 0xff, (.075f + .04f * hover) * alpha_scale), std::max(0.f, cr - 1.2f), .8f);
        stroke_rect(rim_r, rgba(0xff, 0xff, 0xff, (.24f + .12f * hover) * alpha_scale), cr, .9f);
    }
}

void Renderer::draw_play_pill(Rect rect, Command cmd, size_t index, bool is_playing, const State& state, std::vector<Hit>& hits, int z) {
    if (rect.empty()) return;
    const bool in_pill = cmd != Command::fav_track_play || rect.contains(state.mouse_x, state.mouse_y);
    const bool hovered = state.hover_command == cmd && (cmd != Command::fav_track_play || (state.hover_index == index && in_pill));
    const bool pressed = state.press_command == cmd && (cmd != Command::fav_track_play || (state.press_index == index && in_pill));
    const float hover = hover_progress(cmd, 0, hovered);
    const float inset_v = pressed ? 1.0f : (-0.4f * hover);
    const Rect disc = rect.inset(inset_v, inset_v);
    const float radius = disc.h * .5f;
    // Soft ambient stage-light cradle melting the primary pill smoothly into the living backdrop
    if (dashboard_surface_.dock_play_glow) {
        const float gx = disc.w * 1.38f;
        const float gy = disc.h * 1.85f;
        dashboard_surface_.dock_play_glow->SetCenter({disc.cx(), disc.cy() + 2.f});
        dashboard_surface_.dock_play_glow->SetRadiusX(gx);
        dashboard_surface_.dock_play_glow->SetRadiusY(gy);
        dashboard_surface_.dock_play_glow->SetOpacity(pal_.light ? (.78f + .22f * hover) : (.72f + .28f * hover));
        ctx_->FillRectangle(D2D1::RectF(disc.cx() - gx, disc.cy() + 2.f - gy, disc.cx() + gx, disc.cy() + 2.f + gy),
            dashboard_surface_.dock_play_glow.Get());
        dashboard_surface_.dock_play_glow->SetOpacity(1.f);
    }
    if (pal_.light) {
        // Fresh luminous jewel-accent translucent satin glass pill (zero heavy dark brick)
        const Color jewel_top = lerp_oklab(pal_.accent, pal_.accent_bright, .44f);
        const Color jewel_bot = lerp_oklab(pal_.accent, pal_.accent_bright, .08f);
        draw_soft_shadow(disc, radius, 18.f, 5.f + 1.5f * hover, .10f + .04f * hover);
        const D2D1_GRADIENT_STOP jstops[] = {
            {0.f, D2D1::ColorF(jewel_top.r, jewel_top.g, jewel_top.b, .92f)},
            {1.f, D2D1::ColorF(jewel_bot.r, jewel_bot.g, jewel_bot.b, .96f)}};
        ComPtr<ID2D1GradientStopCollection> jc;
        ComPtr<ID2D1LinearGradientBrush> jbr;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(jstops, 2, &jc)) &&
            SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({disc.x, disc.y}, {disc.x, disc.bottom()}), jc.Get(), &jbr))) {
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), radius, radius), jbr.Get());
        } else {
            fill_rect(disc, alpha_c(jewel_top, .94f), radius);
        }
        if (dashboard_surface_.dock_gloss) {
            dashboard_surface_.dock_gloss->SetStartPoint({0.f, disc.y});
            dashboard_surface_.dock_gloss->SetEndPoint({0.f, disc.y + disc.h * .58f});
            dashboard_surface_.dock_gloss->SetOpacity(.48f);
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()),
                radius, radius), dashboard_surface_.dock_gloss.Get());
            dashboard_surface_.dock_gloss->SetOpacity(1.f);
        }
        if (dashboard_surface_.dock_sheen && disc.w > radius * 2.f + 8.f) {
            const float sx0 = disc.x + radius * .72f, sx1 = disc.right() - radius * .72f;
            dashboard_surface_.dock_sheen->SetStartPoint({sx0, disc.y + .8f});
            dashboard_surface_.dock_sheen->SetEndPoint({sx1, disc.y + .8f});
            dashboard_surface_.dock_sheen->SetOpacity(.66f);
            ctx_->FillRectangle(D2D1::RectF(sx0, disc.y + .6f, sx1, disc.y + 1.4f), dashboard_surface_.dock_sheen.Get());
            dashboard_surface_.dock_sheen->SetOpacity(1.f);
        }
        if (hover > .01f) fill_rect(disc, rgba(0xff, 0xff, 0xff, .12f * hover), radius);
        stroke_rect(disc.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .30f), radius, .9f);
    } else {
        // Silky translucent smoked-accent glass pill dissolving smoothly into the dark stage
        draw_soft_shadow(disc, radius, 18.f, 4.f + 1.f * hover, .24f + .06f * hover);
        const Color g_top = lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .38f);
        const Color g_bot = lerp_oklab(rgba(0xd8, 0xe0, 0xf2), pal_.accent, .48f);
        const D2D1_GRADIENT_STOP gstops[] = {
            {0.f, D2D1::ColorF(g_top.r, g_top.g, g_top.b, .26f + .08f * hover)},
            {1.f, D2D1::ColorF(g_bot.r, g_bot.g, g_bot.b, .12f + .06f * hover)}};
        ComPtr<ID2D1GradientStopCollection> gc;
        ComPtr<ID2D1LinearGradientBrush> gbr;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(gstops, 2, &gc)) &&
            SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({disc.x, disc.y}, {disc.x, disc.bottom()}), gc.Get(), &gbr))) {
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), radius, radius), gbr.Get());
        } else {
            fill_rect(disc, alpha_c(g_top, .20f), radius);
        }
        if (dashboard_surface_.dock_sheen && disc.w > radius * 2.f + 8.f) {
            const float sx0 = disc.x + radius * .72f, sx1 = disc.right() - radius * .72f;
            dashboard_surface_.dock_sheen->SetStartPoint({sx0, disc.y + .75f});
            dashboard_surface_.dock_sheen->SetEndPoint({sx1, disc.y + .75f});
            dashboard_surface_.dock_sheen->SetOpacity(.58f);
            ctx_->FillRectangle(D2D1::RectF(sx0, disc.y + .6f, sx1, disc.y + 1.4f), dashboard_surface_.dock_sheen.Get());
            dashboard_surface_.dock_sheen->SetOpacity(1.f);
        }
        if (dashboard_surface_.dock_caustic && disc.w > radius * 2.f + 8.f) {
            const float cx0 = disc.x + radius * .76f, cx1 = disc.right() - radius * .76f;
            dashboard_surface_.dock_caustic->SetStartPoint({cx0, disc.bottom() - 1.2f});
            dashboard_surface_.dock_caustic->SetEndPoint({cx1, disc.bottom() - 1.2f});
            dashboard_surface_.dock_caustic->SetOpacity(.42f);
            ctx_->FillRectangle(D2D1::RectF(cx0, disc.bottom() - 1.6f, cx1, disc.bottom() - .6f), dashboard_surface_.dock_caustic.Get());
            dashboard_surface_.dock_caustic->SetOpacity(1.f);
        }
        stroke_rect(disc.inset(.5f, .5f), alpha_c(lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .32f), .20f + .10f * hover), radius, .9f);
    }
    const Color fg = pal_.light ? pal_.play_ink : rgba(0xff, 0xff, 0xff, .96f);
    const Icon icon = is_playing ? Icon::pause : Icon::play;
    if (disc.w >= 72.f) {
        const std::wstring_view txt = is_playing ? ui_text(state, L"暂停", L"Pause") : ui_text(state, L"播放", L"Play");
        const float tw = measure_text_width(txt, ui_type::base, 600);
        const float sx = disc.cx() - (15.f + 7.f + tw) * .5f;
        draw_icon(icon, {sx + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.5f, 15.f, 15.f}, fg, 1.75f);
        draw_text(txt, {sx + 22.f, disc.y, tw + 4.f, disc.h}, ui_type::base, fg, 600);
    } else {
        draw_icon(icon, {disc.cx() - 7.5f + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.5f, 15.f, 15.f}, fg, 1.75f);
    }
    add_hit(hits, rect, cmd, index, z);
}

void Renderer::draw_vinyl_peek_disc(Rect cover, float peek, float disc_r, float alpha, bool spinning, const State& state) {
    if (peek < 6.f || disc_r < 12.f || alpha <= 0.01f || !ctx_ || !factory_ || !solid_) return;
    const float disc_cx = cover.right() - disc_r + peek;
    const float disc_cy = cover.cy();
    const Rect disc_box{disc_cx - disc_r, disc_cy - disc_r, disc_r * 2.f, disc_r * 2.f};
    const int grooves = disc_r >= 70.f ? 42 : 16;

    auto& vp = dashboard_surface_.vinyl_peek;
    const bool geom_dirty = std::abs(vp.disc_r - disc_r) > 0.5f || vp.grooves != grooves || !vp.groove_bright || !vp.fan_geos[0];
    const bool brush_dirty = geom_dirty || vp.light != pal_.light ||
        std::abs(vp.accent.r - pal_.accent.r) + std::abs(vp.accent.g - pal_.accent.g) + std::abs(vp.accent.b - pal_.accent.b) > 0.012f ||
        std::abs(vp.accent_bright.r - pal_.accent_bright.r) + std::abs(vp.accent_bright.g - pal_.accent_bright.g) + std::abs(vp.accent_bright.b - pal_.accent_bright.b) > 0.012f ||
        !vp.lacquer || !vp.inner_label || !vp.sleeve_shadow || !vp.rim_bevel || !vp.fan_brushes[0];

    if (geom_dirty) {
        vp.disc_r = disc_r;
        vp.grooves = grooves;
        vp.groove_bright.Reset();
        vp.groove_mid.Reset();
        vp.groove_dim.Reset();
        vp.groove_gaps.Reset();
        vp.groove_gap_hi.Reset();
        std::vector<ComPtr<ID2D1EllipseGeometry>> gb_own, gm_own, gd_own, gg_own, ggh_own;
        std::vector<ID2D1Geometry*> gb, gm, gd, gg, ggh;
        for (int g = 0; g < grooves; ++g) {
            const float t = static_cast<float>(g) / static_cast<float>(grooves);
            const float gr = disc_r * (.945f - t * .51f);
            const bool track_gap = grooves >= 30 ? (g == 11 || g == 22 || g == 33) : (g == 5 || g == 10);
            if (track_gap) {
                ComPtr<ID2D1EllipseGeometry> e1, e2;
                if (SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse({0.f, 0.f}, gr, gr), &e1))) {
                    gg.push_back(e1.Get()); gg_own.push_back(std::move(e1));
                }
                if (SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse({0.f, 0.f}, gr - .9f, gr - .9f), &e2))) {
                    ggh.push_back(e2.Get()); ggh_own.push_back(std::move(e2));
                }
            } else {
                ComPtr<ID2D1EllipseGeometry> e;
                if (SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse({0.f, 0.f}, gr, gr), &e))) {
                    if (g % 3 == 0) { gb.push_back(e.Get()); gb_own.push_back(std::move(e)); }
                    else if (g % 2 == 0) { gm.push_back(e.Get()); gm_own.push_back(std::move(e)); }
                    else { gd.push_back(e.Get()); gd_own.push_back(std::move(e)); }
                }
            }
        }
        if (!gb.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, gb.data(), static_cast<UINT32>(gb.size()), &vp.groove_bright);
        if (!gm.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, gm.data(), static_cast<UINT32>(gm.size()), &vp.groove_mid);
        if (!gd.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, gd.data(), static_cast<UINT32>(gd.size()), &vp.groove_dim);
        if (!gg.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, gg.data(), static_cast<UINT32>(gg.size()), &vp.groove_gaps);
        if (!ggh.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, ggh.data(), static_cast<UINT32>(ggh.size()), &vp.groove_gap_hi);

        static constexpr float kSpreads[4] = {.56f, .16f, .44f, .14f};
        const float r_in = disc_r * .385f;
        const float r_out = disc_r - 1.4f;
        for (int i = 0; i < 4; ++i) {
            vp.fan_geos[i].Reset();
            const float sp = kSpreads[i];
            ComPtr<ID2D1PathGeometry> wedge;
            ComPtr<ID2D1GeometrySink> ws;
            if (SUCCEEDED(factory_->CreatePathGeometry(&wedge)) && SUCCEEDED(wedge->Open(&ws))) {
                ws->BeginFigure({std::cos(-sp) * r_in, std::sin(-sp) * r_in}, D2D1_FIGURE_BEGIN_FILLED);
                ws->AddLine({std::cos(-sp) * r_out, std::sin(-sp) * r_out});
                ws->AddArc(D2D1::ArcSegment(
                    {std::cos(sp) * r_out, std::sin(sp) * r_out},
                    D2D1::SizeF(r_out, r_out), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                ws->AddLine({std::cos(sp) * r_in, std::sin(sp) * r_in});
                ws->EndFigure(D2D1_FIGURE_END_CLOSED);
                if (SUCCEEDED(ws->Close())) vp.fan_geos[i] = std::move(wedge);
            }
        }
    }

    if (brush_dirty) {
        vp.light = pal_.light;
        vp.accent = pal_.accent;
        vp.accent_bright = pal_.accent_bright;
        vp.lacquer.Reset();
        vp.inner_label.Reset();
        vp.sleeve_shadow.Reset();
        vp.rim_bevel.Reset();
        // Studio-lit 180g graphite-obsidian audiophile vinyl lacquer with sculpted radial groove bands
        const Color tint = lerp_oklab(rgba(0x11, 0x12, 0x17), pal_.accent, .06f);
        auto lt = [&](float mul, float lift = 0.f) {
            return D2D1::ColorF(
                std::clamp(tint.r * mul + lift, 0.f, 1.f),
                std::clamp(tint.g * mul + lift, 0.f, 1.f),
                std::clamp(tint.b * mul + lift, 0.f, 1.f), .995f);
        };
        const D2D1_GRADIENT_STOP vs[] = {
            {0.000f, lt(.80f, .008f)},
            {0.370f, lt(.95f, .016f)},
            {0.415f, lt(1.38f, .036f)},
            {0.455f, lt(.78f, .008f)},
            {0.630f, lt(1.16f, .026f)},
            {0.785f, lt(.86f, .012f)},
            {0.915f, lt(1.24f, .030f)},
            {0.966f, lt(1.48f, .048f)},
            {1.000f, lt(.68f, .008f)},
        };
        ComPtr<ID2D1GradientStopCollection> vc;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(vs, 9, &vc))) {
            ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0.f, 0.f}, {}, disc_r, disc_r), vc.Get(), &vp.lacquer);
        }

        // Authentic studio dual-wing anisotropic bowtie sheen (crisp pearl-silver & warm cover-tinted luster across grooves)
        const Color pearl = lerp_oklab(rgba(0xf8, 0xfa, 0xff), pal_.accent_bright, .14f);
        const Color pure_hi = lerp_oklab(rgba(0xff, 0xfe, 0xfc), pal_.accent_bright, .08f);
        const Color warm_b = lerp_oklab(rgba(0xff, 0xf2, 0xe2), pal_.accent_bright, .48f);
        static constexpr struct { float spread, alpha; int tone; } kFans[4] = {
            {.56f, .165f, 0}, {.16f, .275f, 1}, {.44f, .125f, 2}, {.14f, .195f, 2}
        };
        for (int i = 0; i < 4; ++i) {
            vp.fan_brushes[i].Reset();
            const Color fc = kFans[i].tone == 1 ? pure_hi : (kFans[i].tone == 2 ? warm_b : pearl);
            const float fa = kFans[i].alpha;
            const D2D1_GRADIENT_STOP gs[] = {
                {0.00f, D2D1::ColorF(fc.r, fc.g, fc.b, 0.f)},
                {0.26f, D2D1::ColorF(fc.r, fc.g, fc.b, fa * .30f)},
                {0.50f, D2D1::ColorF(fc.r, fc.g, fc.b, fa)},
                {0.74f, D2D1::ColorF(fc.r, fc.g, fc.b, fa * .30f)},
                {1.00f, D2D1::ColorF(fc.r, fc.g, fc.b, 0.f)},
            };
            const float span = disc_r * std::max(.16f, std::sin(kFans[i].spread) * 1.12f);
            ComPtr<ID2D1GradientStopCollection> gc;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(gs, 5, &gc))) {
                ctx_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties({disc_r * .72f, -span}, {disc_r * .72f, span}), gc.Get(), &vp.fan_brushes[i]);
            }
        }

        // Crisp sculpted 180g beveled outer rim separating the spinning LP cleanly from flanking covers
        const Color bev_hi = lerp_oklab(rgba(0xff, 0xfd, 0xf8), pal_.accent_bright, .22f);
        const Color bev_lo = lerp_oklab(rgba(0xff, 0xf8, 0xee), pal_.accent_bright, .36f);
        const D2D1_GRADIENT_STOP bs[] = {
            {0.00f, D2D1::ColorF(bev_hi.r, bev_hi.g, bev_hi.b, pal_.light ? .38f : .44f)},
            {0.38f, D2D1::ColorF(bev_hi.r, bev_hi.g, bev_hi.b, .20f)},
            {0.76f, D2D1::ColorF(bev_hi.r, bev_hi.g, bev_hi.b, .09f)},
            {1.00f, D2D1::ColorF(bev_lo.r, bev_lo.g, bev_lo.b, .18f)},
        };
        ComPtr<ID2D1GradientStopCollection> bc;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(bs, 4, &bc))) {
            ctx_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({-disc_r * .3f, -disc_r}, {disc_r * .6f, disc_r}),
                bc.Get(), &vp.rim_bevel);
        }

        const float lr = disc_r * .36f;
        const Color lbl_hi = pal_.light
            ? lerp_oklab(pal_.accent_bright, rgba(0xff, 0xf7, 0xea), .30f)
            : lerp_oklab(pal_.accent_bright, rgba(0xff, 0xf3, 0xe0), .20f);
        const Color lbl_lo = pal_.light
            ? lerp_oklab(pal_.accent, rgba(0x20, 0x14, 0x0c), .24f)
            : lerp_oklab(pal_.accent, rgba(0x18, 0x10, 0x0a), .38f);
        const D2D1_GRADIENT_STOP ls[] = {
            {0.00f, D2D1::ColorF(lbl_hi.r, lbl_hi.g, lbl_hi.b, .97f)},
            {0.62f, D2D1::ColorF(lbl_lo.r, lbl_lo.g, lbl_lo.b, .97f)},
            {1.00f, D2D1::ColorF(lbl_lo.r * .74f, lbl_lo.g * .74f, lbl_lo.b * .74f, .97f)},
        };
        ComPtr<ID2D1GradientStopCollection> lc;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(ls, 3, &lc))) {
            ctx_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties({-lr * .18f, -lr * .22f}, {}, lr * 1.25f, lr * 1.25f), lc.Get(), &vp.inner_label);
        }

        const D2D1_GRADIENT_STOP shs[] = {
            {0.00f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .60f : .78f)},
            {0.30f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .28f : .40f)},
            {0.66f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .08f : .13f)},
            {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)},
        };
        ComPtr<ID2D1GradientStopCollection> sc;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(shs, 4, &sc))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {22.f, 0.f}), sc.Get(), &vp.sleeve_shadow);
        }
    }

    // Strictly clip bottom at cover.bottom() so peeking vinyl never spills shadow or stray reflection below the sleeve horizon
    ctx_->PushAxisAlignedClip(D2D1::RectF(cover.right() - 1.5f, cover.y - 12.f,
        cover.right() + peek + 24.f, cover.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
    draw_soft_shadow(disc_box, disc_r, std::min(20.f, disc_r * .20f), 4.f, (pal_.light ? .14f : .42f) * alpha);

    D2D1_MATRIX_3X2_F prev_xf;
    ctx_->GetTransform(&prev_xf);
    const D2D1_MATRIX_3X2_F disc_xf = D2D1::Matrix3x2F::Translation(disc_cx, disc_cy) * prev_xf;
    ctx_->SetTransform(disc_xf);

    if (vp.lacquer) {
        vp.lacquer->SetOpacity(alpha);
        ctx_->FillEllipse(D2D1::Ellipse({0.f, 0.f}, disc_r, disc_r), vp.lacquer.Get());
        vp.lacquer->SetOpacity(1.f);
    } else {
        fill_circle(0.f, 0.f, disc_r, rgba(0x06, 0x06, 0x08, .99f * alpha));
    }

    const float ph = spinning && !snapshot_mode_ && !reduced_motion_ ? (state.eq_phase * .36f) : .22f;
    const float base_ang = -.68f + std::sin(ph) * .07f;
    static constexpr float kAngOffs[4] = {0.00f, 0.02f, 1.44f, 1.46f};
    constexpr float kRadToDeg = 180.f / 3.14159265f;
    for (int i = 0; i < 4; ++i) {
        if (vp.fan_geos[i] && vp.fan_brushes[i]) {
            ctx_->SetTransform(D2D1::Matrix3x2F::Rotation((base_ang + kAngOffs[i]) * kRadToDeg) * disc_xf);
            vp.fan_brushes[i]->SetOpacity(alpha);
            ctx_->FillGeometry(vp.fan_geos[i].Get(), vp.fan_brushes[i].Get());
            vp.fan_brushes[i]->SetOpacity(1.f);
        }
    }
    ctx_->SetTransform(disc_xf);

    const Color groove_hi = lerp_oklab(rgba(0xff, 0xfd, 0xf8), pal_.accent_bright, .18f);
    if (vp.groove_gaps) {
        solid_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, .68f * alpha));
        ctx_->DrawGeometry(vp.groove_gaps.Get(), solid_.Get(), 1.55f);
    }
    if (vp.groove_gap_hi) {
        solid_->SetColor(D2D1::ColorF(groove_hi.r, groove_hi.g, groove_hi.b, .20f * alpha));
        ctx_->DrawGeometry(vp.groove_gap_hi.Get(), solid_.Get(), .55f);
    }
    if (vp.groove_bright) {
        solid_->SetColor(D2D1::ColorF(groove_hi.r, groove_hi.g, groove_hi.b, .135f * alpha));
        ctx_->DrawGeometry(vp.groove_bright.Get(), solid_.Get(), .52f);
    }
    if (vp.groove_mid) {
        solid_->SetColor(D2D1::ColorF(groove_hi.r, groove_hi.g, groove_hi.b, .072f * alpha));
        ctx_->DrawGeometry(vp.groove_mid.Get(), solid_.Get(), .48f);
    }
    if (vp.groove_dim) {
        solid_->SetColor(D2D1::ColorF(groove_hi.r, groove_hi.g, groove_hi.b, .036f * alpha));
        ctx_->DrawGeometry(vp.groove_dim.Get(), solid_.Get(), .45f);
    }

    if (vp.rim_bevel) {
        vp.rim_bevel->SetOpacity(alpha);
        ctx_->DrawEllipse(D2D1::Ellipse({0.f, 0.f}, disc_r - .75f, disc_r - .75f), vp.rim_bevel.Get(), 1.15f);
        vp.rim_bevel->SetOpacity(1.f);
    } else {
        stroke_circle(0.f, 0.f, disc_r - .75f, rgba(0xff, 0xfd, 0xf8, .32f * alpha), 1.15f);
    }
    stroke_circle(0.f, 0.f, disc_r - .25f, rgba(0x00, 0x00, 0x00, .66f * alpha), .80f);
    stroke_circle(0.f, 0.f, disc_r - 2.8f, alpha_c(groove_hi, .15f * alpha), .58f);
    stroke_circle(0.f, 0.f, disc_r * .415f, alpha_c(groove_hi, .16f * alpha), .70f);

    const float lr = disc_r * .36f;
    if (vp.inner_label) {
        vp.inner_label->SetOpacity(alpha);
        ctx_->FillEllipse(D2D1::Ellipse({0.f, 0.f}, lr, lr), vp.inner_label.Get());
        vp.inner_label->SetOpacity(1.f);
    } else {
        fill_circle(0.f, 0.f, lr, alpha_c(pal_.accent, .94f * alpha));
    }
    stroke_circle(0.f, 0.f, lr - .5f, rgba(0xff, 0xf8, 0xe8, .50f * alpha), .95f);
    stroke_circle(0.f, 0.f, lr * .86f, rgba(0xff, 0xf8, 0xe8, .34f * alpha), .75f);
    stroke_circle(0.f, 0.f, lr * .72f, rgba(0xff, 0xf8, 0xe8, .18f * alpha), .60f);
    stroke_circle(0.f, 0.f, lr * .24f, rgba(0x00, 0x00, 0x00, .28f * alpha), .85f);
    fill_circle(0.f, 0.f, std::max(2.6f, disc_r * .048f), rgba(0x0c, 0x0c, 0x10, .98f * alpha));

    ctx_->SetTransform(prev_xf);
    if (vp.sleeve_shadow) {
        const float sh_w = std::min(22.f, peek * .52f);
        vp.sleeve_shadow->SetStartPoint({cover.right(), disc_cy});
        vp.sleeve_shadow->SetEndPoint({cover.right() + sh_w, disc_cy});
        vp.sleeve_shadow->SetOpacity(alpha);
        ctx_->FillEllipse(D2D1::Ellipse({disc_cx, disc_cy}, disc_r, disc_r), vp.sleeve_shadow.Get());
        vp.sleeve_shadow->SetOpacity(1.f);
    }
    ctx_->PopAxisAlignedClip();
}

void Renderer::draw_dashboard_covers(const State& state, const ArtworkLookup& artwork) {
    bool cf_edge_layer = false;
    ID2D1LinearGradientBrush* cover_fade = dashboard_surface_.cf_cover_fade
        ? dashboard_surface_.cf_cover_fade.Get()
        : dashboard_surface_.cf_edge_fade.Get();
    if (!dashboard_page_motion_.covers.empty() && dashboard_page_motion_.covers.front().is_coverflow && cover_fade) {
        const Rect cb = dashboard_page_motion_.covers.front().clip;
        if (cb.w >= 260.f && cb.h > 40.f) {
            cover_fade->SetStartPoint({cb.x, 0.f});
            cover_fade->SetEndPoint({cb.right(), 0.f});
            ctx_->PushLayer(D2D1::LayerParameters(
                D2D1::RectF(cb.x, cb.y, cb.right(), cb.bottom()), nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f,
                cover_fade), nullptr);
            cf_edge_layer = true;
        }
    }
    for (const auto& cover : dashboard_page_motion_.covers) {
        if (cover.opacity <= .001f || cover.rect.empty()) continue;
        const auto clip = cover.clip;
        ctx_->PushAxisAlignedClip(D2D1::RectF(clip.x, clip.y, clip.right(), clip.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
        const bool need_layer = cover.opacity < .999f;
        if (need_layer) {
            const float pad_x = cover.rect.w * .45f + 24.f;
            const float pad_y_top = cover.rect.h * .30f + 24.f;
            const float pad_y_bot = cover.rect.h * .62f + 48.f;
            const D2D1_RECT_F layer_bounds = D2D1::RectF(
                std::max(clip.x, cover.rect.x - pad_x),
                std::max(clip.y, cover.rect.y - pad_y_top),
                std::min(clip.right(), cover.rect.right() + pad_x),
                std::min(clip.bottom(), cover.rect.bottom() + pad_y_bot));
            ctx_->PushLayer(D2D1::LayerParameters(layer_bounds, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(), cover.opacity), nullptr);
        }
        const float center_blend = std::clamp(1.f - cover.distance * 2.1f, 0.f, 1.f);
        if (persp_fx_ && (cover.is_coverflow || std::abs(cover.rotation_y) > .01f)) {
            ensure_coverflow_shade_bitmaps();
            const float hover_lift = (!reduced_motion_ && !snapshot_mode_ && center_blend > .5f) ? (-6.f * cover.hover) : 0.f;
            const Rect draw_rect{cover.rect.x, cover.rect.y + hover_lift, cover.rect.w, cover.rect.h};
            float width = 0.f, height = 0.f;
            Rect face{};
            if (auto* card = get_coverflow_card(cover.key, artwork, &width, &height, cover.reflection > .01f, &face)) {
                const float margin = kCoverFlowCardMargin;
                const float cx = margin + width * .5f;
                const float cy = margin + height * .5f;
                const float persp_y = margin + height * .45f;
                const float scale_to_tex = width / std::max(1.f, draw_rect.w);
                const float app = std::clamp(cover.distance, 0.f, 1.f);
                const float u = app * app * (3.f - 2.f * app);
                const float tail = std::max(0.f, cover.distance - 1.f);
                const float s_ratio = draw_rect.w / 328.f;
                const float depth_screen = 680.f * s_ratio;
                // Sculptural 50mm-lens 3D Flow perspective: poised curved arc, unified horizon baseline, authentic album aspect ratios
                const float tz = -(u * 155.f + tail * 78.f) * s_ratio;
                const float depth_factor = depth_screen / std::max(240.f * s_ratio, depth_screen - tz);
                const float target_bottom = (cover.baseline_y > 0.f ? cover.baseline_y : draw_rect.bottom())
                    - (u * 7.f + tail * 6.f) * s_ratio + hover_lift;
                const float grounded_cy = cover.is_coverflow
                    ? (target_bottom - draw_rect.h * (0.55f * depth_factor - 0.05f))
                    : (draw_rect.cy() + u * (draw_rect.h * .026f) + tail * (draw_rect.h * .022f));
                const float tex_to_screen_x = draw_rect.w / std::max(1.f, width);
                const float tex_to_screen_y = draw_rect.h / std::max(1.f, height);
                const float fx_ratio = face.w > 1.f ? (face.w / std::max(1.f, width)) : 1.f;
                const float fy_ratio = face.h > 1.f ? (face.h / std::max(1.f, height)) : 1.f;
                const Rect face_screen{
                    draw_rect.cx() + (face.x - cx) * tex_to_screen_x,
                    grounded_cy + (face.y - cy) * tex_to_screen_y,
                    face.w > 1.f ? (face.w * tex_to_screen_x) : draw_rect.w,
                    face.h > 1.f ? (face.h * tex_to_screen_y) : draw_rect.h};

                if (center_blend > .01f) {
                    const float sh_rad = 14.f;
                    // Grounded gallery shadow hugging the actual aspect-ratio hero jacket cleanly
                    draw_soft_shadow(face_screen.inset(std::min(14.f, face_screen.w * .08f), std::min(16.f, face_screen.h * .08f)), sh_rad,
                        pal_.light ? 28.f : 36.f,
                        (pal_.light ? 2.f : 5.f) + 1.5f * cover.hover,
                        (pal_.light ? .11f : .48f) * center_blend);
                    // Playing Hero Album: warm luminous accent backlight + tactile analog vinyl-peek emerging behind right edge
                    if (cover.is_playing && cover.is_coverflow && face_screen.h >= 120.f) {
                        if (dashboard_surface_.lyric_active_glow) {
                            const float arx = face_screen.w * .74f;
                            const float ary = face_screen.h * .72f;
                            dashboard_surface_.lyric_active_glow->SetCenter({face_screen.cx(), face_screen.cy()});
                            dashboard_surface_.lyric_active_glow->SetRadiusX(arx);
                            dashboard_surface_.lyric_active_glow->SetRadiusY(ary);
                            dashboard_surface_.lyric_active_glow->SetOpacity((pal_.light ? .55f : .92f) * center_blend);
                            ctx_->FillRectangle(D2D1::RectF(face_screen.cx() - arx, face_screen.cy() - ary,
                                face_screen.cx() + arx, face_screen.cy() + ary), dashboard_surface_.lyric_active_glow.Get());
                            dashboard_surface_.lyric_active_glow->SetOpacity(1.f);
                        }
                        const bool spinning = state.playback.playing && !state.playback.paused;
                        const float peek = std::clamp(face_screen.h * (spinning ? .106f : .084f), 18.f, 29.f) * center_blend;
                        if (peek >= 6.f) {
                            draw_vinyl_peek_disc(face_screen, peek, face_screen.h * .466f, center_blend, spinning, state);
                        }
                    }
                } else if (cover.distance < 3.6f) {
                    const float cos_ry = std::max(.36f, std::cos(cover.rotation_y * 3.14159265f / 180.f));
                    const float pw = draw_rect.w * fx_ratio * depth_factor * cos_ry;
                    const float ph = draw_rect.h * fy_ratio * depth_factor;
                    const float sh_cy = target_bottom - ph * .5f;
                    Rect ambient_sh{draw_rect.cx() - pw * .40f, sh_cy - ph * .40f, pw * .80f, ph * .80f};
                    draw_soft_shadow(ambient_sh, 10.f, 18.f, 5.f,
                        (pal_.light ? .07f : .28f) * cover.opacity * std::clamp(1.05f - cover.distance * .24f, .10f, 1.f));
                    // Subtle warm accent aura behind tilted playing wing sleeve so your eye finds it immediately
                    if (cover.is_playing && cover.is_coverflow && dashboard_surface_.lyric_active_glow) {
                        const float arx = std::max(54.f, pw * .85f);
                        const float ary = std::max(64.f, ph * .68f);
                        dashboard_surface_.lyric_active_glow->SetCenter({draw_rect.cx(), sh_cy});
                        dashboard_surface_.lyric_active_glow->SetRadiusX(arx);
                        dashboard_surface_.lyric_active_glow->SetRadiusY(ary);
                        dashboard_surface_.lyric_active_glow->SetOpacity(std::min(1.f, (pal_.light ? .68f : 1.f) * cover.opacity));
                        ctx_->FillRectangle(D2D1::RectF(draw_rect.cx() - arx, sh_cy - ary,
                            draw_rect.cx() + arx, sh_cy + ary), dashboard_surface_.lyric_active_glow.Get());
                        dashboard_surface_.lyric_active_glow->SetOpacity(1.f);
                    }
                }

                const bool live_tilt = !reduced_motion_ && !snapshot_mode_ && state.cf.hovering && center_blend > .65f;
                const float rot_x = live_tilt ? (state.cf.tilt_x * .85f * center_blend) : 0.f;
                const float rot_y = cover.rotation_y + (live_tilt ? (state.cf.tilt_y * .85f * center_blend) : 0.f);

                persp_fx_->SetInput(0, card);
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_3DPERSPECTIVETRANSFORM_INTERPOLATION_MODE_ANISOTROPIC);
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_DEPTH, depth_screen * scale_to_tex);
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_PERSPECTIVE_ORIGIN, D2D1::Vector2F(cx, persp_y));
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION_ORIGIN, D2D1::Vector3F(cx, cy, 0.f));
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION, D2D1::Vector3F(rot_x, rot_y, 0.f));
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_LOCAL_OFFSET, D2D1::Vector3F(0.f, 0.f, 0.f));
                persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_GLOBAL_OFFSET, D2D1::Vector3F(0.f, 0.f, tz * scale_to_tex));
                D2D1_MATRIX_3X2_F transform;
                ctx_->GetTransform(&transform);
                ctx_->SetTransform(D2D1::Matrix3x2F::Translation(-cx, -cy) *
                    D2D1::Matrix3x2F::Scale(draw_rect.w / width, draw_rect.h / height) *
                    D2D1::Matrix3x2F::Translation(draw_rect.cx(), grounded_cy) * transform);

                // Smooth atmospheric distance dimming + gentle bokeh only on far outer wings (keep near flanks crisp)
                const bool use_dof = cover.is_coverflow && cover.distance > 1.85f && blur_fx_ != nullptr;
                if (cover.distance > .08f && color_fx_) {
                    const float dim = std::clamp(
                        1.f - (pal_.light ? .035f : .090f) * std::min(3.5f, cover.distance) + .08f * cover.hover,
                        pal_.light ? .84f : .58f, 1.f);
                    const auto dm = D2D1::Matrix5x4F(
                        dim, 0.f, 0.f, 0.f,
                        0.f, dim, 0.f, 0.f,
                        0.f, 0.f, dim, 0.f,
                        0.f, 0.f, 0.f, 1.f,
                        0.f, 0.f, 0.f, 0.f);
                    color_fx_->SetInputEffect(0, persp_fx_.Get());
                    color_fx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, dm);
                    if (use_dof) {
                        const float dof_sd = std::clamp((cover.distance - 1.80f) * 0.95f, .35f, 1.65f) * scale_to_tex;
                        blur_fx_->SetInputEffect(0, color_fx_.Get());
                        blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, dof_sd);
                        blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
                        blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
                        ctx_->DrawImage(blur_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                        blur_fx_->SetInputEffect(0, nullptr);
                    } else {
                        ctx_->DrawImage(color_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                    }
                    color_fx_->SetInputEffect(0, nullptr);
                } else {
                    ctx_->DrawImage(persp_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                }

                // Sculptural directional inner-recessed ambient occlusion fitted strictly to this album's aspect ratio
                if (cover.distance > .06f && color_fx_) {
                    ID2D1Bitmap1* shade_bmp = (cover.rotation_y >= 0.f) ? cf_shade_left_.Get() : cf_shade_right_.Get();
                    if (shade_bmp) {
                        const float shade_op = std::clamp(
                            (pal_.light ? (.10f + cover.distance * .06f) : (.17f + cover.distance * .10f)) - .12f * cover.hover,
                            0.f, pal_.light ? .34f : .54f);
                        if (shade_op > .01f) {
                            const auto alpha_m = D2D1::Matrix5x4F(
                                1.f, 0.f, 0.f, 0.f,
                                0.f, 1.f, 0.f, 0.f,
                                0.f, 0.f, 1.f, 0.f,
                                0.f, 0.f, 0.f, shade_op,
                                0.f, 0.f, 0.f, 0.f);
                            const bool non_square_face = scale_fx_ &&
                                (std::abs(fx_ratio - 1.f) > .01f || std::abs(fy_ratio - 1.f) > .01f);
                            if (non_square_face) {
                                const auto fit_m = D2D1::Matrix3x2F::Translation(-margin, -margin) *
                                    D2D1::Matrix3x2F::Scale(fx_ratio, fy_ratio) *
                                    D2D1::Matrix3x2F::Translation(face.x, face.y);
                                scale_fx_->SetInput(0, shade_bmp);
                                scale_fx_->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, fit_m);
                                persp_fx_->SetInputEffect(0, scale_fx_.Get());
                            } else {
                                persp_fx_->SetInput(0, shade_bmp);
                            }
                            color_fx_->SetInputEffect(0, persp_fx_.Get());
                            color_fx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, alpha_m);
                            ctx_->DrawImage(color_fx_.Get());
                            color_fx_->SetInputEffect(0, nullptr);
                            if (non_square_face) {
                                persp_fx_->SetInputEffect(0, nullptr);
                                scale_fx_->SetInput(0, nullptr);
                            }
                        }
                    }
                }
                persp_fx_->SetInput(0, nullptr);
                ctx_->SetTransform(transform);

                // Luminous accent live-EQ jewel for the playing album (zero flat 2D border rects that clash with 3D perspective tilt!)
                const Color play_acc = pal_.light ? pal_.accent : pal_.accent_bright;
                const bool live_playing = state.playback.playing && !state.playback.paused;
                // Keep center CoverFlow hero artwork 100% unobstructed (vinyl peek + caption EQ already mark playing state);
                // float the compact EQ jewel cleanly above tilted flanking wing albums only.
                if (center_blend <= .45f && cover.is_playing && cover.is_coverflow && cover.distance >= .35f && cover.distance < 3.6f && cover.opacity > .12f) {
                    // Vivid luminous accent EQ jewel floating cleanly above the tilted 3D playing wing album
                    const float ph = draw_rect.h * fy_ratio * depth_factor;
                    const float badge_s = std::clamp(depth_factor, .78f, 1.f);
                    const float bw = std::round(34.f * badge_s);
                    const float bh = std::round(24.f * badge_s);
                    const float top_edge = target_bottom - ph;
                    const Rect pill{draw_rect.cx() - bw * .5f, std::max(clip.y + 6.f, top_edge - bh * .48f), bw, bh};
                    const float pr = bh * .5f;
                    const float ba = std::clamp(cover.opacity * 1.25f, 0.f, 1.f);
                    fill_rect(pill.inset(-3.f, -3.f), alpha_c(play_acc, (pal_.light ? .22f : .32f) * ba), pr + 3.f);
                    fill_rect(pill, alpha_c(play_acc, (pal_.light ? .92f : .90f) * ba), pr);
                    stroke_rect(pill.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .42f * ba), pr, 1.f);
                    const float ew = std::max(11.f, bw * .46f);
                    const float eh = std::max(9.f, bh * .48f);
                    const Color eq_ink = pal_.light ? rgba(0xff, 0xfd, 0xfa) : rgba(0x10, 0x0e, 0x12);
                    draw_eq_bars({pill.cx() - ew * .5f, pill.cy() - eh * .5f, ew, eh}, state.eq_phase, live_playing, alpha_c(eq_ink, ba));
                }
            }
        } else {
            // Unified silky squircle rounding across square, portrait, and landscape sleeves (eliminates jarring mixed radii)
            const float min_dim = std::min(cover.rect.w, cover.rect.h);
            const float radius = min_dim >= 84.f ? std::clamp(min_dim * .082f, 10.f, 14.f) : ui_radius::sm;
            const float lift = (!reduced_motion_ && !snapshot_mode_ && cover.hover > .005f) ? (-5.f * cover.hover) : 0.f;
            const Rect draw_rect{cover.rect.x, cover.rect.y + lift, cover.rect.w, cover.rect.h};
            if (cover.reflection > .01f) {
                if (frame_backdrop_px_) draw_hero_aura(frame_backdrop_key_, frame_backdrop_px_, draw_rect, cover.reflection * .88f);
                if (auto* refl = get_reflection_bitmap(cover.key, artwork)) {
                    const float refl_h = std::min(std::min(108.f, draw_rect.h * .36f), std::max(0.f, clip.bottom() - draw_rect.bottom() - 1.f));
                    if (refl_h > 3.f) {
                        const auto rsz = refl->GetSize();
                        const auto src = D2D1::RectF(0.f, 0.f, rsz.width, rsz.height);
                        ctx_->DrawBitmap(refl, D2D1::RectF(draw_rect.x, draw_rect.bottom() + 1.f, draw_rect.right(), draw_rect.bottom() + 1.f + refl_h),
                            (pal_.light ? .54f : .84f) * cover.reflection, D2D1_INTERPOLATION_MODE_LINEAR, &src);
                    }
                }
                Rect contact{draw_rect.x + draw_rect.w * .05f, draw_rect.bottom() - 1.f, draw_rect.w * .90f, 4.5f};
                draw_soft_shadow(contact, 2.f, 15.f, 1.5f, (pal_.light ? .12f : .48f) * cover.reflection);
            }
            // Wall optical radiosity: cast soft atmospheric shadow FIRST, then illuminate shadow zone with cover's own colored aura
            draw_wall_sleeve_shadow(draw_rect, radius, cover.hover);
            if (cover.is_wall && cover.reflection <= .01f && min_dim >= 84.f && artwork) {
                if (const Pixels* cpx = artwork(cover.key)) {
                    const float glow_i = (pal_.light ? .66f : .82f) + (cover.hover * .24f);
                    draw_hero_aura(cover.key, cpx, draw_rect, glow_i, 1.06f, .08f);
                }
            }
            // Ultra-soft feathered shelf reflection dissolving smoothly above the caption baseline to ground each wall jacket
            if (cover.is_wall && cover.reflection <= .01f && min_dim >= 84.f) {
                if (auto* refl = get_reflection_bitmap(cover.key, artwork)) {
                    const float refl_h = std::min(14.f, draw_rect.h * .085f);
                    if (refl_h > 3.f && draw_rect.bottom() + refl_h <= clip.bottom() + 2.f) {
                        const auto rsz = refl->GetSize();
                        const auto src = D2D1::RectF(0.f, 0.f, rsz.width, rsz.height);
                        ctx_->DrawBitmap(refl,
                            D2D1::RectF(draw_rect.x + 2.f, draw_rect.bottom() + .5f, draw_rect.right() - 2.f, draw_rect.bottom() + .5f + refl_h),
                            (pal_.light ? .18f : .26f) * (1.f - .35f * cover.hover),
                            D2D1_INTERPOLATION_MODE_LINEAR, &src);
                    }
                }
            }
            if (auto* bitmap = get_artwork_bitmap(cover.key, draw_rect.w < 130.f, artwork))
                draw_rounded_bitmap(bitmap, draw_rect, radius);
            else draw_cover_placeholder(draw_rect, radius, false, cover.key);
            // Atmospheric room-light aerial glaze + subtle background-tinted perimeter light-wrap melting edges into the canvas
            if (cover.is_wall && cover.reflection <= .01f && min_dim >= 84.f) {
                const Color room_tint = color_transition_.lobes_valid
                    ? lerp_oklab(color_transition_.lobes[0], color_transition_.lobes[2], .42f)
                    : pal_.accent_bright;
                const float glaze_a = (pal_.light ? .045f : .072f) * (1.f - std::clamp(cover.hover, 0.f, 1.f));
                if (glaze_a > .002f) {
                    fill_rect(draw_rect, alpha_c(room_tint, glaze_a), radius);
                }
                draw_sleeve_finish(draw_rect, radius);
                stroke_rect(draw_rect.inset(.5f, .5f),
                    alpha_c(room_tint, (pal_.light ? .22f : .18f) * (1.f - .5f * cover.hover)),
                    radius, 1.f);
            } else {
                draw_sleeve_finish(draw_rect, radius);
            }
            if (cover.hover > .01f) {
                const Color hov_rim = pal_.light
                    ? lerp_oklab(pal_.ink_primary, pal_.accent, .35f)
                    : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .45f);
                stroke_rect(draw_rect.inset(.5f, .5f),
                    alpha_c(hov_rim, (pal_.light ? .16f : .34f) * cover.hover),
                    radius, 1.15f);
            }
            if (cover.is_playing && !reduced_motion_ && !snapshot_mode_ && state.locate_pulse_until > state.visual_time) {
                const float remain = static_cast<float>(std::clamp((state.locate_pulse_until - state.visual_time) / 0.72, 0.0, 1.0));
                const float prog = 1.f - remain;
                const float ease = 1.f - (1.f - prog) * (1.f - prog);
                const float expand = 2.f + 16.f * ease;
                const float fade = remain * remain;
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                stroke_rect(draw_rect.inset(-expand, -expand), alpha_c(acc, (pal_.light ? .52f : .68f) * fade),
                    radius + expand * .55f, 2.2f * remain + 0.8f);
                stroke_rect(draw_rect.inset(-.5f, -.5f), alpha_c(acc, (pal_.light ? .45f : .65f) * fade),
                    radius, 2.f);
                visual_animation_ = true;
            }
            if (cover.playing_badge > .01f && draw_rect.w >= 72.f) {
                // Luminous frosted Liquid Glass live-EQ pill with crisp specular rim & accent bars
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                const Rect pill{draw_rect.x + 10.f, draw_rect.y + 10.f, 32.f, 22.f};
                const float pr = pill.h * .5f;
                draw_soft_shadow(pill, pr, 10.f, 2.f, (pal_.light ? .16f : .28f) * cover.playing_badge);
                const Color glass_base = lerp_oklab(rgba(0x18, 0x1d, 0x2a), acc, pal_.light ? .26f : .32f);
                fill_rect(pill, alpha_c(glass_base, (pal_.light ? .54f : .48f) * cover.playing_badge), pr);
                if (dashboard_surface_.dock_gloss) {
                    dashboard_surface_.dock_gloss->SetStartPoint({0.f, pill.y});
                    dashboard_surface_.dock_gloss->SetEndPoint({0.f, pill.y + pill.h * .65f});
                    dashboard_surface_.dock_gloss->SetOpacity((pal_.light ? .52f : .62f) * cover.playing_badge);
                    ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(pill.x + .5f, pill.y + .5f, pill.right() - .5f, pill.bottom() - .5f), pr, pr),
                        dashboard_surface_.dock_gloss.Get());
                    dashboard_surface_.dock_gloss->SetOpacity(1.f);
                }
                stroke_rect(pill.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, (pal_.light ? .48f : .46f) * cover.playing_badge), pr, 1.f);
                const Color eq_ink = pal_.light
                    ? lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f)
                    : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .44f);
                draw_eq_bars({pill.x + 9.f, pill.y + 5.5f, 14.f, 11.f}, state.eq_phase,
                    state.playback.playing && !state.playback.paused,
                    alpha_c(eq_ink, cover.playing_badge));
            }
        }
        if (need_layer) ctx_->PopLayer();
        ctx_->PopAxisAlignedClip();
    }
    if (cf_edge_layer) ctx_->PopLayer();
    for (const auto& cover : dashboard_page_motion_.covers) {
        const float opacity = cover.opacity;
        if (opacity <= .001f || cover.title_rect.empty()) continue;
        const auto clip = cover.caption_clip;
        ctx_->PushAxisAlignedClip(D2D1::RectF(clip.x, clip.y, clip.right(), clip.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
        const Color title_ink = cover.is_coverflow
            ? (pal_.light
                ? (cover.is_playing ? lerp_color(rgba(0x16, 0x14, 0x18), pal_.accent, .24f) : rgba(0x14, 0x13, 0x17))
                : (cover.is_playing ? lerp_color(rgba(0xff, 0xfd, 0xf8), pal_.accent_bright, .14f) : rgba(0xff, 0xfd, 0xf9)))
            : (cover.is_playing
                ? lerp_color(pal_.light ? pal_.accent : pal_.accent_bright, pal_.ink_primary, pal_.light ? .08f : .16f)
                : (cover.hover > .01f
                    ? lerp_color(pal_.ink_primary, pal_.light ? pal_.accent : pal_.accent_bright, cover.hover * .32f)
                    : pal_.ink_primary));
        if (!pal_.light && (cover.is_coverflow || cover.alignment == DWRITE_TEXT_ALIGNMENT_LEADING)) {
            // Subtle dark micro-shadow lifts title letters crisply above any bright cover reflection or open silk backdrop
            draw_text(cover.title, {cover.title_rect.x, cover.title_rect.y + 1.1f, cover.title_rect.w, cover.title_rect.h},
                cover.title_size, rgba(0x00, 0x00, 0x00, (cover.is_coverflow ? .48f : .38f) * opacity),
                cover.is_coverflow ? 700 : (cover.is_playing ? 700 : 600), cover.alignment, false, true,
                cover.title_rect.h >= cover.title_size * 2.f);
        }
        draw_text(cover.title, cover.title_rect, cover.title_size,
            alpha_c(title_ink, opacity), cover.is_coverflow ? 700 : (cover.is_playing ? 700 : 600), cover.alignment, false, true,
            cover.title_rect.h >= cover.title_size * 2.f);
        if (!cover.year.empty() && !cover.artist.empty()) {
            const float gap = 10.f;
            const unsigned artist_wt = cover.alignment == DWRITE_TEXT_ALIGNMENT_CENTER ? 600u : 500u;
            const float aw = measure_text_width(cover.artist, cover.artist_size, artist_wt) + 6.f;
            const Color artist_ink = cover.is_coverflow
                ? (pal_.light ? rgba(0x28, 0x26, 0x2b, .92f) : rgba(0xf4, 0xf0, 0xe8, .92f))
                : lerp_color(pal_.ink_primary, pal_.ink_secondary, pal_.light ? .34f : .42f);
            if (cover.alignment == DWRITE_TEXT_ALIGNMENT_CENTER) {
                const bool show_inline_eq = cover.is_coverflow && cover.is_playing;
                const float eq_w = show_inline_eq ? 20.f : 0.f;
                const float ypill_w = cover.is_coverflow
                    ? std::clamp(measure_text_width(cover.year, 13.5f, 600, true) + 20.f, 54.f, 84.f)
                    : (measure_text_width(cover.year, cover.artist_size, 500, true) + 4.f);
                const float total = std::min(cover.artist_rect.w, eq_w + aw + gap + ypill_w);
                const float draw_aw = std::max(16.f, total - eq_w - gap - ypill_w);
                float x0 = cover.artist_rect.cx() - (eq_w + draw_aw + gap + ypill_w) * .5f;
                if (eq_w > 0.f) {
                    draw_eq_bars({x0, cover.artist_rect.cy() - 5.5f, 12.f, 11.f}, state.eq_phase,
                        state.playback.playing && !state.playback.paused,
                        alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, opacity));
                    x0 += eq_w;
                }
                if (cover.is_coverflow && !pal_.light) {
                    draw_text(cover.artist, {x0, cover.artist_rect.y + 1.f, draw_aw, cover.artist_rect.h}, cover.artist_size,
                        rgba(0x00, 0x00, 0x00, .42f * opacity), artist_wt, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                draw_text(cover.artist, {x0, cover.artist_rect.y, draw_aw, cover.artist_rect.h}, cover.artist_size,
                    alpha_c(artist_ink, opacity), artist_wt, DWRITE_TEXT_ALIGNMENT_LEADING);
                x0 += draw_aw + gap;
                if (cover.is_coverflow) {
                    const float yr_h = std::min(22.f, std::max(18.f, cover.artist_rect.h - 2.f));
                    const Rect yr{x0, cover.artist_rect.cy() - yr_h * .5f, ypill_w, yr_h};
                    const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                    fill_rect(yr, pal_.light
                        ? (cover.is_playing ? alpha_c(acc, .12f * opacity) : rgba(0x14, 0x16, 0x1c, .06f * opacity))
                        : (cover.is_playing ? alpha_c(acc, .15f * opacity) : rgba(0xff, 0xff, 0xff, .075f * opacity)), yr_h * .5f);
                    draw_text(cover.year, yr, 13.f,
                        alpha_c(cover.is_playing ? (pal_.light ? pal_.accent : pal_.accent_bright)
                                                 : (pal_.light ? rgba(0x28, 0x26, 0x2c) : rgba(0xe8, 0xe4, 0xdc)), opacity * .92f), 600,
                        DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                } else {
                    draw_text(cover.year, {x0, cover.artist_rect.y + .5f, ypill_w + 4.f, cover.artist_rect.h},
                        cover.artist_size, alpha_c(artist_ink, opacity * .90f), 500,
                        DWRITE_TEXT_ALIGNMENT_LEADING, true, false);
                }
            } else {
                // Album Wall & compact cards: crisp legible Artist + high-contrast tabular Year (effortless open-air readability)
                const float ypill_w = std::clamp(measure_text_width(cover.year, 12.f, 500, true) + 6.f, 34.f, 48.f);
                const float draw_aw = std::max(16.f, cover.artist_rect.w - 8.f - ypill_w);
                const Color wall_art = pal_.light
                    ? rgba(0x28, 0x30, 0x42, .94f)
                    : rgba(0xee, 0xf1, 0xfa, .90f);
                const Color wall_yr = pal_.light
                    ? rgba(0x46, 0x50, 0x64, .88f)
                    : rgba(0xd4, 0xda, 0xea, .82f);
                if (!pal_.light) {
                    draw_text(cover.artist, {cover.artist_rect.x, cover.artist_rect.y + 1.f, draw_aw, cover.artist_rect.h}, cover.artist_size,
                        rgba(0x00, 0x00, 0x00, .28f * opacity), 500, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                draw_text(cover.artist, {cover.artist_rect.x, cover.artist_rect.y, draw_aw, cover.artist_rect.h}, cover.artist_size,
                    alpha_c(wall_art, opacity), 500, DWRITE_TEXT_ALIGNMENT_LEADING);
                const Rect yr{cover.artist_rect.right() - ypill_w, cover.artist_rect.y, ypill_w, cover.artist_rect.h};
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                draw_text(cover.year, yr, 12.f,
                    alpha_c(cover.is_playing ? acc : wall_yr, opacity),
                    cover.is_playing ? 600 : 500, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
            }
        } else {
            const std::wstring& sub = !cover.artist.empty() ? cover.artist : cover.year;
            const Color sub_ink = cover.is_coverflow
                ? (pal_.light ? rgba(0x28, 0x26, 0x2b, .92f) : rgba(0xf4, 0xf0, 0xe8, .92f))
                : lerp_color(pal_.ink_primary, pal_.ink_secondary, .38f);
            const unsigned sub_wt = cover.alignment == DWRITE_TEXT_ALIGNMENT_CENTER ? 600u : 500u;
            if (cover.alignment == DWRITE_TEXT_ALIGNMENT_CENTER && cover.is_coverflow && !sub.empty()) {
                const bool show_inline_eq = cover.is_playing;
                const float eq_w = show_inline_eq ? 20.f : 0.f;
                const float aw = measure_text_width(sub, cover.artist_size, sub_wt) + 6.f;
                const float total = std::min(cover.artist_rect.w, eq_w + aw);
                const float draw_aw = std::max(16.f, total - eq_w);
                float x0 = cover.artist_rect.cx() - (eq_w + draw_aw) * .5f;
                if (eq_w > 0.f) {
                    draw_eq_bars({x0, cover.artist_rect.cy() - 5.5f, 12.f, 11.f}, state.eq_phase,
                        state.playback.playing && !state.playback.paused,
                        alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, opacity));
                    x0 += eq_w;
                }
                if (!pal_.light) {
                    draw_text(sub, {x0, cover.artist_rect.y + 1.f, draw_aw, cover.artist_rect.h}, cover.artist_size,
                        rgba(0x00, 0x00, 0x00, .42f * opacity), sub_wt, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
                draw_text(sub, {x0, cover.artist_rect.y, draw_aw, cover.artist_rect.h}, cover.artist_size,
                    alpha_c(sub_ink, opacity), sub_wt, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else {
                draw_text(sub, cover.artist_rect, cover.artist_size,
                    alpha_c(sub_ink, opacity * .95f), 500, cover.alignment);
            }
        }
        ctx_->PopAxisAlignedClip();
    }
}

void Renderer::apply_smooth_palette(const State& state, const ArtworkLookup& artwork) {
    // When idle on launch (no playing track), keep the signature default Shix atmosphere cleanly without stealing random album colors.
    // Once a track is playing/paused, smoothly harmonize the entire canvas & titlebar to the playing album's cover.
    frame_backdrop_key_ = state.playback.album_key;
    frame_backdrop_px_ = nullptr;
    if (artwork && !frame_backdrop_key_.empty()) {
        const Pixels* px = artwork(frame_backdrop_key_);
        frame_backdrop_px_ = (px && px->width > 0) ? px : nullptr;
        if (frame_backdrop_px_) apply_cover_harmony(pal_, frame_backdrop_px_->mesh_colors);
    }
    auto& ct = color_transition_;
    if (snapshot_mode_ || reduced_motion_ || !ct.valid || ct.light != pal_.light) {
        const bool mode_changed = ct.valid && ct.light != pal_.light;
        ct.valid = true;
        ct.light = pal_.light;
        ct.last_time = visual_time_;
        ct.accent = pal_.accent;
        ct.accent_bright = pal_.accent_bright;
        ct.bg_canvas = pal_.bg_canvas;
        ct.surface_base = pal_.surface_base;
        ct.ink_primary = pal_.ink_primary;
        ct.ink_secondary = pal_.ink_secondary;
        ct.ink_muted = pal_.ink_muted;
        ct.play_bg_top = pal_.play_bg_top;
        ct.play_bg_bot = pal_.play_bg_bot;
        ct.play_ink = pal_.play_ink;
        ct.dock_tint = pal_.dock_tint;
        ct.sidebar_tint = pal_.sidebar_tint;
        ct.pop_tint = pal_.pop_tint;
        if (mode_changed || snapshot_mode_ || reduced_motion_) {
            ct.lobes_valid = false;
            ct.canopy_valid = false;
        }
        return;
    }
    const double dt = std::clamp(visual_time_ - ct.last_time, 0.0, 0.1);
    ct.last_time = visual_time_;
    const float k = static_cast<float>(1.0 - std::exp(-dt * 3.8));
    auto diff = [](Color a, Color b) {
        return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
    };
    const float max_d = std::max({
        diff(ct.accent, pal_.accent),
        diff(ct.accent_bright, pal_.accent_bright),
        diff(ct.bg_canvas, pal_.bg_canvas),
        diff(ct.surface_base, pal_.surface_base),
        diff(ct.play_bg_top, pal_.play_bg_top),
        diff(ct.dock_tint, pal_.dock_tint),
    });
    if (max_d > 0.002f) {
        ct.accent = lerp_oklab(ct.accent, pal_.accent, k);
        ct.accent_bright = lerp_oklab(ct.accent_bright, pal_.accent_bright, k);
        ct.bg_canvas = lerp_oklab(ct.bg_canvas, pal_.bg_canvas, k);
        ct.surface_base = lerp_oklab(ct.surface_base, pal_.surface_base, k);
        ct.ink_primary = lerp_oklab(ct.ink_primary, pal_.ink_primary, k);
        ct.ink_secondary = lerp_oklab(ct.ink_secondary, pal_.ink_secondary, k);
        ct.ink_muted = lerp_oklab(ct.ink_muted, pal_.ink_muted, k);
        ct.play_bg_top = lerp_oklab(ct.play_bg_top, pal_.play_bg_top, k);
        ct.play_bg_bot = lerp_oklab(ct.play_bg_bot, pal_.play_bg_bot, k);
        ct.play_ink = lerp_oklab(ct.play_ink, pal_.play_ink, k);
        ct.dock_tint = lerp_oklab(ct.dock_tint, pal_.dock_tint, k);
        ct.sidebar_tint = lerp_oklab(ct.sidebar_tint, pal_.sidebar_tint, k);
        ct.pop_tint = lerp_oklab(ct.pop_tint, pal_.pop_tint, k);
        visual_animation_ = true;
    } else {
        ct.accent = pal_.accent;
        ct.accent_bright = pal_.accent_bright;
        ct.bg_canvas = pal_.bg_canvas;
        ct.surface_base = pal_.surface_base;
        ct.ink_primary = pal_.ink_primary;
        ct.ink_secondary = pal_.ink_secondary;
        ct.ink_muted = pal_.ink_muted;
        ct.play_bg_top = pal_.play_bg_top;
        ct.play_bg_bot = pal_.play_bg_bot;
        ct.play_ink = pal_.play_ink;
        ct.dock_tint = pal_.dock_tint;
        ct.sidebar_tint = pal_.sidebar_tint;
        ct.pop_tint = pal_.pop_tint;
    }
    pal_.accent = ct.accent;
    pal_.accent_bright = ct.accent_bright;
    pal_.bg_canvas = ct.bg_canvas;
    pal_.surface_base = ct.surface_base;
    pal_.ink_primary = ct.ink_primary;
    pal_.ink_secondary = ct.ink_secondary;
    pal_.ink_muted = ct.ink_muted;
    pal_.play_bg_top = ct.play_bg_top;
    pal_.play_bg_bot = ct.play_bg_bot;
    pal_.play_ink = ct.play_ink;
    pal_.dock_tint = ct.dock_tint;
    pal_.sidebar_tint = ct.sidebar_tint;
    pal_.pop_tint = ct.pop_tint;
    populate_palette_tokens(pal_);
}

Color Renderer::caption_tint() const {
    const Color canvas = color_transition_.valid ? color_transition_.bg_canvas : pal_.bg_canvas;
    if (color_transition_.canopy_valid) {
        // Exact rendered y=0 atmospheric canopy color so foobar2000 titlebar merges with zero step or band
        return color_transition_.top_canopy;
    }
    if (color_transition_.lobes_valid) {
        return lerp_oklab(color_transition_.lobes[0], color_transition_.lobes[1], .34f);
    }
    return canvas;
}

void Renderer::draw_dashboard_surface(const State& state, const AmberLayout& layout, const ArtworkLookup& artwork) {
    (void)artwork;
    const auto canvas = pal_.bg_canvas;
    const std::wstring& color_key = frame_backdrop_key_;
    const Pixels* playing_px = frame_backdrop_px_;
    // Signature default Shix startup atmosphere (used on launch before playback or when a track has no cover art):
    // Dark: Airy Twilight Sapphire + Violet Dusk + Warm Sunset Amber horizon
    // Light: Fresh Sunlit Nordic Porcelain (Clean Sky Blue + Pure Iris-Lilac + Warm Apricot Sunlight + Crisp Porcelain)
    std::array<Color, 4> lobes_col = pal_.light
        ? std::array<Color, 4>{
            oklch_to_srgb(.962f, .007f, 4.42f, 1.f),
            oklch_to_srgb(.958f, .008f, 4.52f, 1.f),
            oklch_to_srgb(.954f, .012f, 1.48f, 1.f),
            oklch_to_srgb(.974f, .004f, 4.45f, 1.f),
          }
        : std::array<Color, 4>{
            oklch_to_srgb(.450f, .086f, 4.62f, 1.f),
            oklch_to_srgb(.395f, .080f, 5.00f, 1.f),
            oklch_to_srgb(.455f, .092f, 1.12f, 1.f),
            oklch_to_srgb(.248f, .054f, 4.62f, 1.f),
          };
    // OKLCH 4-pole perceptual atmospheric stage grader: serene alabaster mist (Light) & lush Borderless Stage Aura (Dark)
    auto lift_backdrop = [&](Color src, size_t idx) -> Color {
        const Oklch lch = srgb_to_oklch(src);
        constexpr float kTwoPi = 6.28318530718f;
        auto wrap_r = [](float r) {
            r = std::fmod(r, kTwoPi);
            return r < 0.f ? (r + kTwoPi) : r;
        };
        if (lch.C < 0.028f) {
            if (pal_.light) {
                if (idx == 0) return oklch_to_srgb(.962f, .007f, 4.42f, 1.f);
                if (idx == 1) return oklch_to_srgb(.958f, .007f, 4.52f, 1.f);
                if (idx == 2) return oklch_to_srgb(.954f, .011f, 1.48f, 1.f);
                return oklch_to_srgb(.974f, .004f, 4.45f, 1.f);
            }
            // Luminous Stage Aura sapphire-indigo & twilight violet + warm sunset horizon glow for monochrome/neutral covers
            if (idx == 0) return oklch_to_srgb(.455f, .092f, 4.60f, 1.f);
            if (idx == 1) return oklch_to_srgb(.385f, .084f, 4.94f, 1.f);
            if (idx == 2) return oklch_to_srgb(.435f, .088f, 1.08f, 1.f);
            return oklch_to_srgb(.245f, .056f, 4.62f, 1.f);
        }
        float h = wrap_r(lch.h);
        const bool warm_amber = (h >= 1.15f && h <= 1.88f);
        if (pal_.light) {
            // Ultra-refined porcelain alabaster daylight mist: whisper-subtle cover chroma, zero harsh pink/purple cast
            const bool px_green = (h >= 1.80f && h <= 3.18f);
            if (px_green) h = std::clamp(h + 0.22f, 2.75f, 3.18f);
            const float L_base = idx == 0 ? .956f : (idx == 1 ? .954f : (idx == 2 ? .948f : .974f));
            const float L_tgt = (warm_amber && idx < 3) ? (L_base + .005f) : L_base;
            const float C_scale = idx == 0 ? .16f : (idx == 1 ? .14f : (idx == 2 ? .22f : .05f));
            const float C_min = idx == 0 ? .008f : (idx == 1 ? .007f : (idx == 2 ? .012f : .004f));
            const float C_max = idx == 0 ? .018f : (idx == 1 ? .016f : (idx == 2 ? .026f : .008f));
            const float C_tgt = std::clamp(lch.C * C_scale, C_min, C_max);
            return oklch_to_srgb(L_tgt, C_tgt, h, 1.f);
        }
        const bool green_band = (h >= 1.80f && h <= 3.18f);
        if (h >= 1.42f && h < 1.80f) h = wrap_r(h - 0.10f);
        else if (green_band) h = std::clamp(h + 0.24f, 2.78f, 3.22f);
        // Gamut-safe airy Stage Aura dark lightness per hue family (zero sRGB channel clipping, refined mineral translucency)
        const float L_tgt = green_band
            ? (idx == 0 ? .445f : (idx == 1 ? .395f : (idx == 2 ? .455f : .255f)))
            : (idx == 0 ? .480f : (idx == 1 ? .395f : (idx == 2 ? .435f : .248f)));
        const float C_scale = green_band
            ? (idx == 0 ? .66f : (idx == 1 ? .62f : (idx == 2 ? .68f : .30f)))
            : (idx == 0 ? 1.05f : (idx == 1 ? .94f : (idx == 2 ? .92f : .40f)));
        const float C_min = green_band
            ? (idx == 0 ? .054f : (idx == 1 ? .050f : (idx == 2 ? .058f : .030f)))
            : (idx == 0 ? .084f : (idx == 1 ? .068f : (idx == 2 ? .064f : .038f)));
        const float C_max = green_band
            ? (idx == 0 ? .074f : (idx == 1 ? .068f : (idx == 2 ? .078f : .040f)))
            : (idx == 0 ? .142f : (idx == 1 ? .118f : (idx == 2 ? .116f : .058f)));
        const float C_tgt = std::clamp(lch.C * C_scale, C_min, C_max);
        return oklch_to_srgb(L_tgt, C_tgt, h, 1.f);
    };
    auto enrich_cinema_harmony = [&](std::array<Color, 4>& cols) {
        const Oklch p0 = srgb_to_oklch(cols[0]);
        if (p0.C < 0.022f) return;
        constexpr float kPi = 3.14159265359f;
        constexpr float kTwoPi = 6.28318530718f;
        auto wrap_r = [](float r) {
            r = std::fmod(r, kTwoPi);
            return r < 0.f ? (r + kTwoPi) : r;
        };
        const float p0_h = wrap_r(p0.h);
        const bool warm_dominant = (p0_h < 1.80f || p0_h >= 5.75f);
        const bool green_dominant = (p0_h >= 1.80f && p0_h <= 3.35f);
        const bool violet_dominant = (p0_h > 4.75f && p0_h < 5.75f);
        float max_hd = 0.f;
        for (size_t i = 1; i <= 2; ++i) {
            const Oklch pi = srgb_to_oklch(cols[i]);
            if (pi.C > 0.020f) {
                float d = std::abs(wrap_r(pi.h) - p0_h);
                if (d > kPi) d = kTwoPi - d;
                max_hd = std::max(max_hd, d);
            }
        }
        if (max_hd < 0.62f) {
            if (pal_.light) {
                // Cohesive alabaster-porcelain daylight mist: gentle analogous tint from cover hue, zero clashing pink/purple dyes
                if (warm_dominant) {
                    cols[0] = oklch_to_srgb(.962f, .009f, 4.42f, 1.f);
                    cols[1] = oklch_to_srgb(.958f, .011f, wrap_r(p0_h + 0.18f), 1.f);
                    cols[2] = oklch_to_srgb(.948f, std::clamp(p0.C * .90f, .016f, .026f), p0_h, 1.f);
                } else if (green_dominant) {
                    const float em_h = std::clamp(p0_h, 2.75f, 3.16f);
                    cols[0] = oklch_to_srgb(.962f, .009f, 4.25f, 1.f);
                    cols[1] = oklch_to_srgb(.958f, .010f, wrap_r(em_h + 0.25f), 1.f);
                    cols[2] = oklch_to_srgb(.950f, std::clamp(p0.C * .85f, .014f, .022f), em_h, 1.f);
                } else if (violet_dominant) {
                    cols[0] = oklch_to_srgb(.962f, .009f, 4.45f, 1.f);
                    cols[1] = oklch_to_srgb(.956f, std::clamp(p0.C * .80f, .012f, .020f), p0_h, 1.f);
                    cols[2] = oklch_to_srgb(.952f, std::clamp(p0.C * .85f, .014f, .022f), wrap_r(p0_h + 0.24f), 1.f);
                } else {
                    cols[0] = oklch_to_srgb(.960f, std::clamp(p0.C * .80f, .010f, .018f), p0_h, 1.f);
                    cols[1] = oklch_to_srgb(.958f, .010f, wrap_r(p0_h + 0.28f), 1.f);
                    cols[2] = oklch_to_srgb(.952f, std::clamp(p0.C * .82f, .012f, .020f), wrap_r(p0_h - 0.22f), 1.f);
                }
            } else if (warm_dominant) {
                // Stage Aura signature luminous twilight balance for warm/amber/crimson covers:
                // Airy sapphire-indigo canopy + luminous twilight violet right sky + radiant warm sunset horizon floor
                cols[0] = oklch_to_srgb(.455f, .088f, 4.62f, 1.f);
                cols[1] = oklch_to_srgb(.395f, .082f, 5.02f, 1.f);
                cols[2] = oklch_to_srgb(.465f, std::clamp(p0.C * .94f, .092f, .155f), p0_h, 1.f);
            } else if (green_dominant) {
                // Gamut-safe Nordic oceanic aurora balance for green/emerald covers (zero sRGB clipping, zero olive mud):
                // Airy slate-ocean upper sky (#375775) + twilight sapphire right glass (#364569) + luminous jade emerald floor (#27634e)
                const float em_h = std::clamp(p0_h, 2.82f, 3.16f);
                cols[0] = oklch_to_srgb(.445f, .062f, 4.32f, 1.f);
                cols[1] = oklch_to_srgb(.395f, .064f, 4.65f, 1.f);
                cols[2] = oklch_to_srgb(.455f, std::clamp(p0.C * .92f, .062f, .076f), em_h, 1.f);
            } else if (violet_dominant) {
                // Dreamy twilight-indigo upper canopy + luminous lavender right sky + warm rose-violet lower glow
                cols[0] = oklch_to_srgb(.435f, .084f, wrap_r(p0_h - 0.42f), 1.f);
                cols[1] = oklch_to_srgb(.390f, std::clamp(p0.C * .84f, .072f, .112f), p0_h, 1.f);
                cols[2] = oklch_to_srgb(.440f, std::clamp(p0.C * .82f, .072f, .114f), wrap_r(p0_h + 0.38f), 1.f);
            } else {
                // Sapphire / cyan covers: luminous slate-sapphire sky + twilight violet right glass + airy glacial-cyan glow
                cols[0] = oklch_to_srgb(.455f, std::clamp(p0.C * .86f, .068f, .092f), p0_h, 1.f);
                cols[1] = oklch_to_srgb(.395f, std::clamp(p0.C * .80f, .064f, .094f), wrap_r(p0_h + 0.48f), 1.f);
                cols[2] = oklch_to_srgb(.445f, std::clamp(p0.C * .78f, .060f, .082f), wrap_r(p0_h - 0.36f), 1.f);
            }
        } else {
            // Multi-hue cover: ensure pole 1 carries the distinct secondary hue behind the right crystal card
            const Oklch p1 = srgb_to_oklch(cols[1]);
            const Oklch p2 = srgb_to_oklch(cols[2]);
            float d2 = std::abs(wrap_r(p2.h) - p0_h);
            if (d2 > kPi) d2 = kTwoPi - d2;
            if (d2 < 0.42f && p1.C > 0.024f) {
                cols[2] = lerp_oklab(cols[1], cols[2], .46f);
            }
        }
        // Anchor pole 3 as crisp luminous porcelain (Light) / gamut-safe translucent midnight sapphire (Dark)
        cols[3] = pal_.light
            ? oklch_to_srgb(.974f, .004f, 4.45f, 1.f)
            : oklch_to_srgb(green_dominant ? .255f : .248f,
                warm_dominant ? .052f : (green_dominant ? .036f : std::clamp(p0.C * .42f, .036f, .054f)),
                warm_dominant ? 4.65f : (green_dominant ? 4.30f : wrap_r(p0_h + 0.14f)), 1.f);
    };
    if (playing_px && playing_px->width > 0) {
        for (size_t i = 0; i < 4; ++i)
            lobes_col[i] = lift_backdrop(playing_px->mesh_colors[i], i);
        enrich_cinema_harmony(lobes_col);
    } else if (!color_key.empty()) {
        for (const auto& alb : state.albums) {
            if (alb.key == color_key && alb.has_custom_mesh) {
                for (size_t i = 0; i < 4; ++i) lobes_col[i] = lift_backdrop(alb.mesh_colors[i], i);
                enrich_cinema_harmony(lobes_col);
                break;
            }
        }
    }
    auto& ct = color_transition_;
    if (snapshot_mode_ || reduced_motion_ || !ct.lobes_valid) {
        ct.lobes = lobes_col;
        ct.lobes_valid = true;
        ct.lobes_time = visual_time_;
    } else {
        const double dt = std::clamp(visual_time_ - ct.lobes_time, 0.0, 0.1);
        ct.lobes_time = visual_time_;
        const float k = static_cast<float>(1.0 - std::exp(-dt * 3.8));
        float max_d = 0.f;
        for (size_t i = 0; i < 4; ++i) {
            max_d = std::max(max_d, std::max({
                std::abs(ct.lobes[i].r - lobes_col[i].r),
                std::abs(ct.lobes[i].g - lobes_col[i].g),
                std::abs(ct.lobes[i].b - lobes_col[i].b),
            }));
        }
        if (max_d > 0.002f) {
            for (size_t i = 0; i < 4; ++i) ct.lobes[i] = lerp_oklab(ct.lobes[i], lobes_col[i], k);
            visual_animation_ = true;
        } else {
            ct.lobes = lobes_col;
        }
        lobes_col = ct.lobes;
    }
    auto& surface = dashboard_surface_;
    auto color_diff = [](Color a, Color b) {
        return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
    };
    bool lobes_changed = color_diff(surface.accent, pal_.accent) > 0.002f;
    for (size_t i = 0; !lobes_changed && i < 4; ++i) {
        if (color_diff(surface.lobes[i], lobes_col[i]) > 0.002f) lobes_changed = true;
    }
    const bool rebuild_static = !surface.static_valid || surface.static_light != pal_.light ||
        !surface.list_fade || !surface.sleeve_gloss || !surface.sleeve_rim ||
        !surface.sleeve_spine_wrap || !surface.sleeve_spine_shadow || !surface.sleeve_spine_hi ||
        !surface.sleeve_top_bevel || !surface.sleeve_side_bevel ||
        !surface.cf_edge_fade || !surface.cf_cover_fade || !surface.cf_caption_scrim ||
        !surface.hero_blur_mask || !surface.fav_aura || !surface.fav_cover || !surface.hair_fade;
    const bool rebuild_dynamic = !surface.ambient || !surface.stage_aurora || !surface.lyrics_aura ||
        !surface.dock_floor || !surface.glass_pill_fill || !surface.left_veil ||
        !surface.right_glass_fill || !surface.right_glass_rim ||
        !surface.sheet_fill || !surface.sheet_rim || !surface.plinth_fill || !surface.plinth_rim ||
        !surface.cf_stage_veil || !surface.cf_spotlight ||
        !surface.dock_gloss || !surface.dock_sheen || !surface.dock_caustic || !surface.dock_rim || !surface.hero_wash ||
        !surface.active_sweep || !surface.dock_play_glow ||
        !surface.lyric_active_glow || surface.light != pal_.light || surface.fluid_key != color_key || lobes_changed;

    // 1. Perceptual Domain-Warped 2D OKLab Silk Mesh (zero sRGB muddy transitions, zero circular spotlight stamps)
    bool fluid_ok = true;
    if (fluid_bitmap_ && scratch_) {
        if (rebuild_dynamic) {
            constexpr UINT32 kSilkW = 160u;
            constexpr UINT32 kSilkH = 100u;
            const Oklab lab0 = srgb_to_oklab(lobes_col[0]);
            const Oklab lab1 = srgb_to_oklab(lobes_col[1]);
            const Oklab lab2 = srgb_to_oklab(lobes_col[2]);
            const Oklab lab3 = srgb_to_oklab(lobes_col[3]);
            const float theta = srgb_to_oklch(lobes_col[0]).h * 0.35f;
            std::vector<uint8_t> silk_buf(static_cast<size_t>(kSilkW) * kSilkH * 4u);
            auto to_u8 = [](float v) -> uint8_t {
                return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.f)), 0, 255));
            };
            constexpr float kPi = 3.14159265f;
            std::vector<Oklab> silk_lab(static_cast<size_t>(kSilkW) * kSilkH);
            Oklab top_avg{0.f, 0.f, 0.f};
            for (UINT32 y = 0; y < kSilkH; ++y) {
                const float v = static_cast<float>(y) / static_cast<float>(kSilkH - 1u);
                const float sin_v = std::sin(v * kPi * 1.15f + theta) * 0.13f;
                for (UINT32 x = 0; x < kSilkW; ++x) {
                    const float u = static_cast<float>(x) / static_cast<float>(kSilkW - 1u);
                    const float sx = sin_v + std::cos((u + v) * kPi * 0.85f - theta * 0.7f) * 0.06f;
                    const float sy = std::cos(u * kPi * 1.05f - theta * 0.8f) * 0.13f
                        + std::sin((u - v) * kPi * 0.90f + theta * 0.5f) * 0.06f;
                    const float wu = std::clamp(u + sx, 0.f, 1.f);
                    const float wv = std::clamp(v + sy, 0.f, 1.f);

                    const float dx0 = (wu - 0.40f) / 0.52f, dy0 = (wv - 0.14f) / 0.46f;
                    const float dx1 = (wu - 0.86f) / 0.48f, dy1 = (wv - 0.24f) / 0.54f;
                    const float dx2 = (wu - 0.72f) / 0.50f, dy2 = (wv - 0.84f) / 0.46f;
                    const float dx3 = (wu - 0.12f) / 0.46f, dy3 = (wv - 0.78f) / 0.58f;

                    const float top_band = std::exp(-((wv / 0.28f) * (wv / 0.28f)));
                    const float w0 = 1.38f * std::exp(-(dx0 * dx0 + dy0 * dy0)) + 0.48f * top_band * (1.f - 0.45f * wu);
                    const float w1 = 1.25f * std::exp(-(dx1 * dx1 + dy1 * dy1)) + 0.26f * top_band * wu;
                    const float w2 = 0.88f * std::exp(-(dx2 * dx2 + dy2 * dy2));
                    const float w3 = 0.16f + 1.08f * std::exp(-(dx3 * dx3 + dy3 * dy3));
                    const float inv_w = 1.f / (w0 + w1 + w2 + w3);

                    Oklab lab{
                        (w0 * lab0.L + w1 * lab1.L + w2 * lab2.L + w3 * lab3.L) * inv_w,
                        (w0 * lab0.a + w1 * lab1.a + w2 * lab2.a + w3 * lab3.a) * inv_w,
                        (w0 * lab0.b + w1 * lab1.b + w2 * lab2.b + w3 * lab3.b) * inv_w,
                    };
                    // Intersecting dual backlit silk folds for tactile sculptural sheen and subtle pearlescent glow
                    const float fold1 = std::sin((wu * 1.48f - wv * 0.94f) * kPi + theta * 0.6f);
                    const float fold2 = std::cos((wu * 0.82f + wv * 1.32f) * kPi - theta * 0.45f);
                    const float fold = 0.70f * fold1 + 0.30f * fold2;
                    const float u_pos = std::clamp(0.5f + 0.5f * fold, 0.f, 1.f);
                    const float u_neg = std::clamp(0.5f - 0.5f * fold, 0.f, 1.f);
                    const float crest = u_pos * u_pos * std::sqrt(u_pos);
                    const float trough = u_neg * u_neg * std::sqrt(u_neg);
                    if (pal_.light) {
                        lab.L = std::clamp(lab.L + 0.016f * crest - 0.009f * trough, 0.920f, 0.990f);
                    } else {
                        lab.L = std::clamp(lab.L + 0.068f * crest - 0.018f * trough, 0.19f, 0.64f);
                        const float pearl = 1.f + 0.14f * crest;
                        lab.a *= pearl;
                        lab.b *= pearl;
                    }
                    silk_lab[static_cast<size_t>(y) * kSilkW + x] = lab;
                    if (y == 0) {
                        top_avg.L += lab.L;
                        top_avg.a += lab.a;
                        top_avg.b += lab.b;
                    }
                }
            }
            const float inv_top = 1.f / static_cast<float>(kSilkW);
            top_avg.L *= inv_top;
            top_avg.a *= inv_top;
            top_avg.b *= inv_top;
            surface.silk_top_canopy = oklab_to_srgb(top_avg, 1.f);
            surface.silk_top_valid = true;
            // Smoothly harmonize the upper 26% of the OKLab silk field into uniform top_avg at y=0 (zero top stripe or seam)
            for (UINT32 y = 0; y < kSilkH; ++y) {
                const float v = static_cast<float>(y) / static_cast<float>(kSilkH - 1u);
                float top_t = 0.f;
                if (v < 0.26f) {
                    const float u = 1.f - v / 0.26f;
                    top_t = u * u * (3.f - 2.f * u);
                }
                for (UINT32 x = 0; x < kSilkW; ++x) {
                    Oklab lab = silk_lab[static_cast<size_t>(y) * kSilkW + x];
                    if (top_t > 0.f) {
                        lab.L += (top_avg.L - lab.L) * top_t;
                        lab.a += (top_avg.a - lab.a) * top_t;
                        lab.b += (top_avg.b - lab.b) * top_t;
                    }
                    const Color c = oklab_to_srgb(lab, 1.f);
                    const size_t oi = (static_cast<size_t>(y) * kSilkW + x) * 4u;
                    silk_buf[oi + 0] = to_u8(c.b);
                    silk_buf[oi + 1] = to_u8(c.g);
                    silk_buf[oi + 2] = to_u8(c.r);
                    silk_buf[oi + 3] = 255u;
                }
            }
            const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
            const auto src_props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, fmt, 96.f, 96.f);
            ComPtr<ID2D1Bitmap1> silk_bmp;
            if (SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(kSilkW, kSilkH), silk_buf.data(), kSilkW * 4u, src_props, &silk_bmp))) {
                scratch_->SetTarget(fluid_bitmap_.Get());
                scratch_->SetDpi(96.f, 96.f);
                scratch_->BeginDraw();
                scratch_->SetTransform(D2D1::Matrix3x2F::Scale(480.f / static_cast<float>(kSilkW), 300.f / static_cast<float>(kSilkH)));
                if (scratch_blur_fx_) {
                    scratch_blur_fx_->SetInput(0, silk_bmp.Get());
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 1.6f);
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
                    scratch_->DrawImage(scratch_blur_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                    scratch_blur_fx_->SetInput(0, nullptr);
                } else {
                    scratch_->DrawBitmap(silk_bmp.Get(), D2D1::RectF(0.f, 0.f, static_cast<float>(kSilkW), static_cast<float>(kSilkH)),
                        1.f, D2D1_INTERPOLATION_MODE_LINEAR);
                }
                fluid_ok = SUCCEEDED(scratch_->EndDraw());
                scratch_->SetTarget(nullptr);
            } else {
                fluid_ok = false;
            }
        }
        ctx_->DrawBitmap(fluid_bitmap_.Get(), D2D1::RectF(0.f, 0.f, layout.width, layout.height),
            1.f, D2D1_INTERPOLATION_MODE_LINEAR);
    } else {
        ctx_->Clear(D2D1::ColorF(canvas.r, canvas.g, canvas.b, 1.f));
    }

    if (rebuild_static) {
        surface.static_valid = true;
        surface.static_light = pal_.light;
        surface.sleeve_light = pal_.light;
        surface.list_fade.Reset();
        surface.sleeve_gloss.Reset();
        surface.sleeve_rim.Reset();
        surface.sleeve_spine_wrap.Reset();
        surface.sleeve_spine_shadow.Reset();
        surface.sleeve_spine_hi.Reset();
        surface.sleeve_top_bevel.Reset();
        surface.sleeve_side_bevel.Reset();
        surface.cf_edge_fade.Reset();
        surface.cf_cover_fade.Reset();
        surface.hair_fade.Reset();
        surface.fav_aura.Reset();
        surface.fav_cover.Reset();
        {
            const D2D1_GRADIENT_STOP mask[] = {
                {0.f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {.93f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {1.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(mask, 3, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.list_fade);
        }
        {
            const D2D1_GRADIENT_STOP gloss[] = {
                {0.f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .060f : .042f)},
                {.28f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .014f : .008f)},
                {.60f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(gloss, 3, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.sleeve_gloss);
        }
        {
            const Color rc = pal_.light ? rgba(0x14, 0x18, 0x22) : rgba(0xe8, 0xee, 0xf8);
            const D2D1_GRADIENT_STOP rim_stops[] = {
                {0.f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .085f : .105f)},
                {.46f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .038f : .045f)},
                {1.f, D2D1::ColorF(rc.r, rc.g, rc.b, pal_.light ? .060f : .065f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(rim_stops, 3, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.sleeve_rim);
        }
        {
            // Cardboard spine left-edge wrap shading into the fold crease
            const D2D1_GRADIENT_STOP wstops[] = {
                {0.f, D2D1::ColorF(1.f, 1.f, 1.f, pal_.light ? .11f : .060f)},
                {.28f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)},
                {.76f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .048f : .10f)},
                {1.f, D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? .12f : .22f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(wstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), collection.Get(), &surface.sleeve_spine_wrap);
        }
        {
            const float sa = pal_.light ? .15f : .34f;
            const D2D1_GRADIENT_STOP sstops[] = {
                {0.f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)},
                {.06f, D2D1::ColorF(0.f, 0.f, 0.f, sa)},
                {.94f, D2D1::ColorF(0.f, 0.f, 0.f, sa)},
                {1.f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.sleeve_spine_shadow);
        }
        {
            const float ha = pal_.light ? .24f : .135f;
            const D2D1_GRADIENT_STOP hstops[] = {
                {0.f, D2D1::ColorF(1.f, .99f, .96f, 0.f)},
                {.07f, D2D1::ColorF(1.f, .99f, .96f, ha)},
                {.93f, D2D1::ColorF(1.f, .99f, .96f, ha * .74f)},
                {1.f, D2D1::ColorF(1.f, .99f, .96f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(hstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.sleeve_spine_hi);
        }
        {
            const float ta = pal_.light ? .52f : .30f;
            const D2D1_GRADIENT_STOP tstops[] = {
                {0.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)},
                {.14f, D2D1::ColorF(1.f, .99f, .97f, ta)},
                {.86f, D2D1::ColorF(1.f, .99f, .97f, ta)},
                {1.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(tstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), collection.Get(), &surface.sleeve_top_bevel);
        }
        {
            const D2D1_GRADIENT_STOP sbstops[] = {
                {0.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)},
                {.08f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .34f : .23f)},
                {.56f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .18f : .14f)},
                {.92f, D2D1::ColorF(1.f, .99f, .97f, pal_.light ? .08f : .065f)},
                {1.f, D2D1::ColorF(1.f, .99f, .97f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sbstops, 5, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.sleeve_side_bevel);
        }
        {
            // Silky horizontal feathering so stage atmosphere melts seamlessly into sidebars
            const D2D1_GRADIENT_STOP efs[] = {
                {0.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                {.12f, D2D1::ColorF(1.f, 1.f, 1.f, .86f)},
                {.24f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {.76f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {.88f, D2D1::ColorF(1.f, 1.f, 1.f, .86f)},
                {1.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(efs, 6, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), c.Get(), &surface.cf_edge_fade);

            // Clean wide-aperture edge mask for flanking CoverFlow sleeves
            const D2D1_GRADIENT_STOP cfs[] = {
                {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                {0.06f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {0.925f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {0.97f, D2D1::ColorF(1.f, 1.f, 1.f, .36f)},
                {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(cfs, 5, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), c.Get(), &surface.cf_cover_fade);
        }
        {
            // Soft dual-feathered horizontal hairline so section rules never look sharp or boxy
            const Color hc = pal_.ink_primary;
            const float ha = pal_.light ? .060f : .052f;
            const D2D1_GRADIENT_STOP hstops[] = {
                {0.f, D2D1::ColorF(hc.r, hc.g, hc.b, 0.f)},
                {.10f, D2D1::ColorF(hc.r, hc.g, hc.b, ha)},
                {.78f, D2D1::ColorF(hc.r, hc.g, hc.b, ha * .62f)},
                {1.f, D2D1::ColorF(hc.r, hc.g, hc.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(hstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.hair_fade);
        }
        {
            const Color sc = pal_.light ? rgba(0xf6, 0xf4, 0xf2) : rgba(0x0c, 0x0e, 0x18);
            const float sa = pal_.light ? .16f : .16f;
            const D2D1_GRADIENT_STOP sstops[] = {
                {0.00f, D2D1::ColorF(sc.r, sc.g, sc.b, sa)},
                {0.52f, D2D1::ColorF(sc.r, sc.g, sc.b, sa * .55f)},
                {1.00f, D2D1::ColorF(sc.r, sc.g, sc.b, 0.f)},
            };
            ComPtr<ID2D1GradientStopCollection> scoll;
            surface.cf_caption_scrim.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sstops, 3, &scoll)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), scoll.Get(), &surface.cf_caption_scrim);
        }
        {
            const float aura_a = pal_.light ? .12f : .22f;
            const D2D1_GRADIENT_STOP fs[] = {
                {0.f, D2D1::ColorF(pal_.heart.r, pal_.heart.g, pal_.heart.b, aura_a)},
                {.52f, D2D1::ColorF(pal_.heart.r, pal_.heart.g, pal_.heart.b, aura_a * .32f)},
                {1.f, D2D1::ColorF(pal_.heart.r, pal_.heart.g, pal_.heart.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(fs, 3, &c)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), c.Get(), &surface.fav_aura);
        }
        {
            const Color c0 = pal_.light ? rgba(0xfb, 0xe4, 0xe8) : rgba(0x3a, 0x16, 0x22);
            const Color c1 = pal_.light ? rgba(0xf4, 0xc8, 0xd4) : rgba(0x18, 0x0d, 0x14);
            const D2D1_GRADIENT_STOP cs[] = {
                {0.f, D2D1::ColorF(c0.r, c0.g, c0.b, 1.f)},
                {1.f, D2D1::ColorF(c1.r, c1.g, c1.b, 1.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(cs, 2, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), c.Get(), &surface.fav_cover);
        }
        {
            // Silky full-height vertical opacity veil so blurred album art dissolves seamlessly without any edge or split
            const D2D1_GRADIENT_STOP mstops[] = {
                {0.f, D2D1::ColorF(1.f, 1.f, 1.f, .52f)},
                {.26f, D2D1::ColorF(1.f, 1.f, 1.f, .92f)},
                {.58f, D2D1::ColorF(1.f, 1.f, 1.f, .54f)},
                {.84f, D2D1::ColorF(1.f, 1.f, 1.f, .16f)},
                {1.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(mstops, 5, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.hero_blur_mask);
        }
    }

    if (rebuild_dynamic) {
        if (surface.light != pal_.light) {
            surface.cf_backdrop_bmp.Reset();
            surface.prev_cf_backdrop_bmp.Reset();
            surface.cf_backdrop_fade_start = -1.0;
            surface.cf_backdrop_top_valid = false;
        }
        surface.accent = pal_.accent;
        surface.lobes = lobes_col;
        surface.light = pal_.light;
        surface.fluid_key = fluid_ok ? color_key : std::wstring{};
        surface.ambient.Reset();
        surface.stage_aurora.Reset();
        surface.lyrics_aura.Reset();
        surface.dock_floor.Reset();
        surface.glass_pill_fill.Reset();
        surface.left_veil.Reset();
        surface.right_glass_fill.Reset();
        surface.right_glass_rim.Reset();
        surface.sheet_fill.Reset();
        surface.sheet_rim.Reset();
        surface.liquid_rim.Reset();
        surface.liquid_gloss.Reset();
        surface.plinth_fill.Reset();
        surface.plinth_rim.Reset();
        surface.cf_stage_veil.Reset();
        surface.cf_spotlight.Reset();
        surface.dock_gloss.Reset();
        surface.dock_sheen.Reset();
        surface.dock_caustic.Reset();
        surface.dock_rim.Reset();
        surface.top_seam.Reset();
        surface.top_seam_color = {};
        surface.hero_wash.Reset();
        surface.active_sweep.Reset();
        surface.dock_play_glow.Reset();
        surface.lyric_active_glow.Reset();
        const float va_max = pal_.light ? .045f : .085f;
        const Color vig_c = pal_.light ? canvas : lerp_oklab(rgba(0x0d, 0x12, 0x22), lobes_col[3], .55f);
        const D2D1_GRADIENT_STOP veil[] = {
            {0.f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, 0.f)},
            {.28f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, va_max * .06f)},
            {.52f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, va_max * .22f)},
            {.72f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, va_max * .50f)},
            {.88f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, va_max * .80f)},
            {1.f, D2D1::ColorF(vig_c.r, vig_c.g, vig_c.b, va_max)}};
        ComPtr<ID2D1GradientStopCollection> stops;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(veil, 6, &stops)))
            ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f),
                stops.Get(), &surface.ambient);
        {
            // Vibrant luminous keylight crown radiating across stage & lyrics (Stage Aura clarity)
            const Color au = lerp_oklab(lobes_col[2], pal_.light ? pal_.accent_bright : pal_.accent_bright, .54f);
            const float aa = pal_.light ? .38f : .42f;
            const D2D1_GRADIENT_STOP au_stops[] = {
                {0.f, D2D1::ColorF(au.r, au.g, au.b, aa)},
                {.20f, D2D1::ColorF(au.r, au.g, au.b, aa * .82f)},
                {.44f, D2D1::ColorF(au.r, au.g, au.b, aa * .48f)},
                {.68f, D2D1::ColorF(au.r, au.g, au.b, aa * .18f)},
                {.86f, D2D1::ColorF(au.r, au.g, au.b, aa * .04f)},
                {1.f, D2D1::ColorF(au.r, au.g, au.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(au_stops, 6, &collection)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), collection.Get(), &surface.stage_aurora);
        }
        {
            // Dedicated companion-hue atmospheric bloom for the right lyrics column & focus lyrics stage
            const Color la = lerp_oklab(lobes_col[2], pal_.light ? pal_.accent_bright : pal_.accent_bright, .50f);
            const float la_a = pal_.light ? .36f : .38f;
            const D2D1_GRADIENT_STOP la_stops[] = {
                {0.f, D2D1::ColorF(la.r, la.g, la.b, la_a)},
                {.26f, D2D1::ColorF(la.r, la.g, la.b, la_a * .74f)},
                {.54f, D2D1::ColorF(la.r, la.g, la.b, la_a * .34f)},
                {.80f, D2D1::ColorF(la.r, la.g, la.b, la_a * .08f)},
                {1.f, D2D1::ColorF(la.r, la.g, la.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(la_stops, 5, &collection)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), collection.Get(), &surface.lyrics_aura);
        }
        {
            // Ultra-Clear Luminous Optical Crystal Panels: full-bodied album color glows vividly through Left, Center & Right!
            const Color s_top = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_color(rgba(0x0d, 0x0e, 0x13), lobes_col[0], .14f);
            const Color s_bot = pal_.light ? rgba(0xfd, 0xfe, 0xff) : lerp_color(rgba(0x08, 0x09, 0x0d), lobes_col[3], .12f);
            const D2D1_GRADIENT_STOP ss[] = {
                {0.f, D2D1::ColorF(s_top.r, s_top.g, s_top.b, pal_.light ? .38f : .26f)},
                {1.f, D2D1::ColorF(s_bot.r, s_bot.g, s_bot.b, pal_.light ? .44f : .34f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(ss, 2, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.sheet_fill);

            // Symmetric wide gallery edge wash (soft whisper so top canopy stays 100% uniform left-to-right across theme switches)
            const Color lv_c = pal_.light
                ? rgba(0xff, 0xff, 0xff)
                : lerp_oklab(rgba(0x09, 0x0a, 0x0f), lobes_col[1], .42f);
            const D2D1_GRADIENT_STOP lv_stops[] = {
                {0.00f, D2D1::ColorF(lv_c.r, lv_c.g, lv_c.b, pal_.light ? .14f : .10f)},
                {0.45f, D2D1::ColorF(lv_c.r, lv_c.g, lv_c.b, pal_.light ? .060f : .040f)},
                {0.80f, D2D1::ColorF(lv_c.r, lv_c.g, lv_c.b, pal_.light ? .015f : .010f)},
                {1.00f, D2D1::ColorF(lv_c.r, lv_c.g, lv_c.b, 0.00f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(lv_stops, 4, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}), c.Get(), &surface.left_veil);

            // Delicate luminous frosted Liquid Glass fill for right lyrics panel:
            // Light: crisp pure-white frosted acrylic floating cleanly above sunlit watercolor silk
            const Color rg0 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[1], .05f)
                : lerp_oklab(rgba(0xd4, 0xdf, 0xf4), lobes_col[1], .44f);
            const Color rg1 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[0], .04f)
                : lerp_oklab(rgba(0xc4, 0xd0, 0xe8), lobes_col[0], .42f);
            const Color rg2 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[2], .08f)
                : lerp_oklab(rgba(0xdc, 0xc8, 0xc2), lobes_col[2], .50f);
            const D2D1_GRADIENT_STOP rg_stops[] = {
                {0.00f, D2D1::ColorF(rg0.r, rg0.g, rg0.b, pal_.light ? .42f : .125f)},
                {0.48f, D2D1::ColorF(rg1.r, rg1.g, rg1.b, pal_.light ? .26f : .070f)},
                {1.00f, D2D1::ColorF(rg2.r, rg2.g, rg2.b, pal_.light ? .38f : .120f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(rg_stops, 3, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), c.Get(), &surface.right_glass_fill);

            // Crystal-clear diagonal Fresnel optical rim (luminous top-left refraction + delicate edge depth)
            const Color rgr_hi = pal_.light
                ? rgba(0xff, 0xff, 0xff)
                : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .14f);
            const Color rgr_mid = pal_.light
                ? rgba(0x16, 0x1e, 0x30)
                : lerp_oklab(rgba(0xf4, 0xf8, 0xff), pal_.accent_bright, .18f);
            const D2D1_GRADIENT_STOP rgr_stops[] = {
                {0.00f, D2D1::ColorF(rgr_hi.r, rgr_hi.g, rgr_hi.b, pal_.light ? 1.00f : .54f)},
                {0.32f, D2D1::ColorF(rgr_mid.r, rgr_mid.g, rgr_mid.b, pal_.light ? .095f : .17f)},
                {0.72f, D2D1::ColorF(rgr_mid.r, rgr_mid.g, rgr_mid.b, pal_.light ? .085f : .13f)},
                {1.00f, D2D1::ColorF(rgr_mid.r, rgr_mid.g, rgr_mid.b, pal_.light ? .145f : .28f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(rgr_stops, 4, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), c.Get(), &surface.right_glass_rim);

            const Color sr = pal_.light
                ? rgba(0x14, 0x18, 0x22)
                : lerp_color(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f);
            const D2D1_GRADIENT_STOP srs[] = {
                {0.f, D2D1::ColorF(sr.r, sr.g, sr.b, pal_.light ? .085f : .135f)},
                {.45f, D2D1::ColorF(sr.r, sr.g, sr.b, pal_.light ? .050f : .060f)},
                {1.f, D2D1::ColorF(sr.r, sr.g, sr.b, pal_.light ? .068f : .080f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(srs, 3, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.sheet_rim);

            // Precision chamfered top-left light-catching 1px optical bevel around each module
            const Color lhi = pal_.light ? rgba(0x14, 0x18, 0x22) : lerp_color(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f);
            const D2D1_GRADIENT_STOP lrim[] = {
                {0.00f, D2D1::ColorF(lhi.r, lhi.g, lhi.b, pal_.light ? .085f : .165f)},
                {0.35f, D2D1::ColorF(lhi.r, lhi.g, lhi.b, pal_.light ? .050f : .078f)},
                {0.75f, D2D1::ColorF(lhi.r, lhi.g, lhi.b, pal_.light ? .045f : .058f)},
                {1.00f, D2D1::ColorF(lhi.r, lhi.g, lhi.b, pal_.light ? .070f : .095f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(lrim, 4, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), c.Get(), &surface.liquid_rim);

            // Subtle optical top-surface skylight catch (crisp crystal depth, zero milky blur)
            const Color lg_top = pal_.light ? rgba(0xff, 0xff, 0xff) : rgba(0xff, 0xff, 0xff);
            const D2D1_GRADIENT_STOP lgloss[] = {
                {0.00f, D2D1::ColorF(lg_top.r, lg_top.g, lg_top.b, pal_.light ? .24f : .055f)},
                {0.18f, D2D1::ColorF(lg_top.r, lg_top.g, lg_top.b, pal_.light ? .05f : .012f)},
                {1.00f, D2D1::ColorF(lg_top.r, lg_top.g, lg_top.b, 0.f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(lgloss, 3, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.liquid_gloss);
        }
        {
            const Color p0 = pal_.light ? lerp_color(pal_.surface_base, pal_.bg_canvas, .40f) : pal_.surface_base;
            const Color p1 = pal_.light ? pal_.bg_canvas : pal_.bg_canvas;
            const D2D1_GRADIENT_STOP ps[] = {
                {0.f, D2D1::ColorF(p0.r, p0.g, p0.b, pal_.light ? .96f : .92f)},
                {1.f, D2D1::ColorF(p1.r, p1.g, p1.b, pal_.light ? .94f : .96f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(ps, 2, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.plinth_fill);

            const Color pr = pal_.light ? pal_.ink_primary : lerp_color(pal_.ink_primary, pal_.accent_bright, .20f);
            const D2D1_GRADIENT_STOP prs[] = {
                {0.f, D2D1::ColorF(pr.r, pr.g, pr.b, pal_.light ? .11f : .15f)},
                {.5f, D2D1::ColorF(pr.r, pr.g, pr.b, pal_.light ? .07f : .065f)},
                {1.f, D2D1::ColorF(pr.r, pr.g, pr.b, pal_.light ? .10f : .08f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(prs, 3, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), c.Get(), &surface.plinth_rim);
        }
        {
            // Open-air atmospheric stage framing (completely open upper/mid sky, whisper velvet grounding near dock only)
            const Color sv = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_oklab(rgba(0x0c, 0x10, 0x1e), lobes_col[3], .50f);
            const D2D1_GRADIENT_STOP svs[] = {
                {0.f, D2D1::ColorF(sv.r, sv.g, sv.b, pal_.light ? .06f : .00f)},
                {.26f, D2D1::ColorF(sv.r, sv.g, sv.b, pal_.light ? .02f : .00f)},
                {.58f, D2D1::ColorF(sv.r, sv.g, sv.b, pal_.light ? .04f : .02f)},
                {.82f, D2D1::ColorF(sv.r, sv.g, sv.b, pal_.light ? .12f : .12f)},
                {1.f, D2D1::ColorF(sv.r, sv.g, sv.b, pal_.light ? .20f : .22f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(svs, 5, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), c.Get(), &surface.cf_stage_veil);

            // Airy luminous atmospheric halo behind hero 3D sleeve (illuminates velvet silver-fog & dark stage equally!)
            const Color sp = pal_.light
                ? lerp_oklab(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .26f)
                : lerp_oklab(rgba(0xf4, 0xec, 0xe4), lerp_oklab(lobes_col[0], pal_.accent_bright, .55f), .72f);
            const float spa = pal_.light ? .52f : .40f;
            const D2D1_GRADIENT_STOP sps[] = {
                {0.f, D2D1::ColorF(sp.r, sp.g, sp.b, spa)},
                {.30f, D2D1::ColorF(sp.r, sp.g, sp.b, spa * .55f)},
                {.64f, D2D1::ColorF(sp.r, sp.g, sp.b, spa * .14f)},
                {1.f, D2D1::ColorF(sp.r, sp.g, sp.b, 0.f)}};
            c.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sps, 4, &c)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), c.Get(), &surface.cf_spotlight);
        }
        {
            // High-Clarity Crystal Liquid Ambient Glass Floating Console:
            // Translucent optical crystal glass with vibrant cover refraction & luminous specular facets
            const Color c0 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lerp_oklab(lobes_col[0], pal_.accent_bright, .34f), .05f)
                : lerp_oklab(rgba(0x2e, 0x36, 0x4c), lerp_oklab(lobes_col[0], pal_.accent_bright, .44f), .26f);
            const Color c1 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[0], .02f)
                : lerp_oklab(rgba(0x22, 0x28, 0x3a), lobes_col[0], .20f);
            const Color c2 = pal_.light
                ? lerp_oklab(rgba(0xfd, 0xfe, 0xff), lobes_col[2], .03f)
                : lerp_oklab(rgba(0x20, 0x26, 0x38), lobes_col[2], .22f);
            const Color c3 = pal_.light
                ? lerp_oklab(rgba(0xf9, 0xfa, 0xfd), lerp_oklab(lobes_col[2], pal_.accent, .30f), .06f)
                : lerp_oklab(rgba(0x28, 0x2e, 0x42), lerp_oklab(lobes_col[2], pal_.accent_bright, .42f), .26f);
            const D2D1_GRADIENT_STOP floor_stops[] = {
                {0.00f, D2D1::ColorF(c0.r, c0.g, c0.b, pal_.light ? .64f : .24f)},
                {0.34f, D2D1::ColorF(c1.r, c1.g, c1.b, pal_.light ? .50f : .16f)},
                {0.70f, D2D1::ColorF(c2.r, c2.g, c2.b, pal_.light ? .54f : .18f)},
                {1.00f, D2D1::ColorF(c3.r, c3.g, c3.b, pal_.light ? .64f : .26f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(floor_stops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), collection.Get(), &surface.dock_floor);

            // Crystal-clear optical button fill with luminous top sheen
            const Color p_top = pal_.light ? rgba(0xff, 0xff, 0xff) : rgba(0xff, 0xff, 0xff);
            const Color p_bot = pal_.light ? rgba(0xf9, 0xfb, 0xff) : rgba(0xff, 0xff, 0xff);
            const D2D1_GRADIENT_STOP pstops[] = {
                {0.f, D2D1::ColorF(p_top.r, p_top.g, p_top.b, pal_.light ? .66f : .18f)},
                {1.f, D2D1::ColorF(p_bot.r, p_bot.g, p_bot.b, pal_.light ? .38f : .05f)}};
            collection.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(pstops, 2, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.glass_pill_fill);
        }
        {
            // Crisp convex crystal Fresnel skylight sweep across upper 40%
            const Color gc = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_color(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .18f);
            const D2D1_GRADIENT_STOP gstops[] = {
                {0.00f, D2D1::ColorF(gc.r, gc.g, gc.b, pal_.light ? .58f : .22f)},
                {0.16f, D2D1::ColorF(gc.r, gc.g, gc.b, pal_.light ? .20f : .065f)},
                {0.40f, D2D1::ColorF(gc.r, gc.g, gc.b, pal_.light ? .03f : .012f)},
                {1.00f, D2D1::ColorF(gc.r, gc.g, gc.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(gstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.dock_gloss);
        }
        {
            const Color spec = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_color(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f);
            const float a = pal_.light ? 1.00f : .72f;
            const D2D1_GRADIENT_STOP sheen_stops[] = {
                {0.f, D2D1::ColorF(spec.r, spec.g, spec.b, 0.f)},
                {.14f, D2D1::ColorF(spec.r, spec.g, spec.b, a * .80f)},
                {.50f, D2D1::ColorF(spec.r, spec.g, spec.b, a)},
                {.86f, D2D1::ColorF(spec.r, spec.g, spec.b, a * .80f)},
                {1.f, D2D1::ColorF(spec.r, spec.g, spec.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sheen_stops, 5, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.dock_sheen);
        }
        {
            // Luminous feathered horizontal lower-lip optical caustic refraction
            const Color ca_l = pal_.light ? pal_.accent : pal_.accent_bright;
            const Color ca_r = pal_.light ? lerp_color(lobes_col[2], pal_.accent, .48f) : lerp_color(lobes_col[2], pal_.accent_bright, .56f);
            const float ca_a = pal_.light ? .38f : .48f;
            const D2D1_GRADIENT_STOP ca_stops[] = {
                {0.00f, D2D1::ColorF(ca_l.r, ca_l.g, ca_l.b, 0.f)},
                {0.18f, D2D1::ColorF(ca_l.r, ca_l.g, ca_l.b, ca_a * .78f)},
                {0.50f, D2D1::ColorF(ca_l.r, ca_l.g, ca_l.b, ca_a)},
                {0.82f, D2D1::ColorF(ca_r.r, ca_r.g, ca_r.b, ca_a * .74f)},
                {1.00f, D2D1::ColorF(ca_r.r, ca_r.g, ca_r.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(ca_stops, 5, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.dock_caustic);
        }
        {
            // 4-stop diagonal Fresnel crystal rim (brilliant top-left facet + crisp cool-slate definition)
            const Color rhi = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .18f);
            const Color rmid = pal_.light ? rgba(0x16, 0x1e, 0x30) : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .16f);
            const Color rlo = pal_.light ? rgba(0x16, 0x1e, 0x30) : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .24f);
            const D2D1_GRADIENT_STOP rstops[] = {
                {0.00f, D2D1::ColorF(rhi.r, rhi.g, rhi.b, pal_.light ? 1.00f : .56f)},
                {0.34f, D2D1::ColorF(rmid.r, rmid.g, rmid.b, pal_.light ? .105f : .18f)},
                {0.72f, D2D1::ColorF(rmid.r, rmid.g, rmid.b, pal_.light ? .095f : .14f)},
                {1.00f, D2D1::ColorF(rlo.r, rlo.g, rlo.b, pal_.light ? .155f : .30f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(rstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 1.f}), collection.Get(), &surface.dock_rim);
        }
        {
            const Color hw = lerp_color(lobes_col[0], pal_.accent, .40f);
            const float ha = pal_.light ? .10f : .15f;
            const D2D1_GRADIENT_STOP wstops[] = {
                {0.f, D2D1::ColorF(hw.r, hw.g, hw.b, 0.f)},
                {.22f, D2D1::ColorF(hw.r, hw.g, hw.b, ha)},
                {.62f, D2D1::ColorF(hw.r, hw.g, hw.b, ha * .38f)},
                {1.f, D2D1::ColorF(hw.r, hw.g, hw.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(wstops, 4, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}), collection.Get(), &surface.hero_wash);
        }
        {
            const Color sw_c = pal_.light ? pal_.accent : pal_.accent_bright;
            const float hi = pal_.light ? .125f : .185f;
            const D2D1_GRADIENT_STOP sweep[] = {
                {0.f, D2D1::ColorF(sw_c.r, sw_c.g, sw_c.b, hi)},
                {.42f, D2D1::ColorF(sw_c.r, sw_c.g, sw_c.b, hi * .36f)},
                {1.f, D2D1::ColorF(sw_c.r, sw_c.g, sw_c.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sweep, 3, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &surface.active_sweep);
        }
        {
            const float glow_a = pal_.light ? .055f : .115f;
            const D2D1_GRADIENT_STOP gs[] = {
                {0.f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, glow_a)},
                {.26f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, glow_a * .70f)},
                {.54f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, glow_a * .28f)},
                {.80f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, glow_a * .06f)},
                {1.f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(gs, 5, &c)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), c.Get(), &surface.dock_play_glow);
        }
        {
            const float lg_a = pal_.light ? .105f : .24f;
            const D2D1_GRADIENT_STOP lgs[] = {
                {0.f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, lg_a)},
                {.26f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, lg_a * .72f)},
                {.54f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, lg_a * .30f)},
                {.80f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, lg_a * .06f)},
                {1.f, D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, 0.f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(lgs, 5, &c)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), c.Get(), &surface.lyric_active_glow);
        }
        // Top seam brush is built dynamically from the exact composited y=0 canopy color below
    }

    if (surface.ambient) {
        const float cx = state.amber_focus_lyrics && !layout.stage_art.empty()
            ? layout.stage_art.cx()
            : (layout.main_panel.empty() ? layout.width * .50f : layout.main_panel.cx());
        surface.ambient->SetCenter({cx, layout.height * .32f});
        surface.ambient->SetRadiusX(layout.width * .68f);
        surface.ambient->SetRadiusY(layout.height * .72f);
        ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), surface.ambient.Get());
    }

    // Shared zero-overhead cached offscreen Gaussian blur helper (reused by continuous shell backdrop & Focus Lyrics)
    auto ensure_blurred_art = [&](const std::wstring& key) -> ID2D1Bitmap1* {
        if (key.empty() || !artwork || !scratch_ || !scratch_blur_fx_) return nullptr;
        const Pixels* px = artwork(key);
        if (!px || px->width == 0) return nullptr;
        if (!surface.hero_blur_bmp || surface.hero_blur_key != key || surface.hero_blur_rev != px->revision) {
            surface.hero_blur_bmp.Reset();
            surface.hero_blur_key = key;
            surface.hero_blur_rev = px->revision;
            if (ID2D1Bitmap1* src_bmp = get_artwork_bitmap(key, true, artwork)) {
                constexpr UINT32 kBlurSz = 160u;
                const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, fmt, 96.f, 96.f);
                ComPtr<ID2D1Bitmap1> tmp_bmp, out_bmp;
                if (SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(kBlurSz, kBlurSz), nullptr, 0, props, &tmp_bmp)) &&
                    SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(kBlurSz, kBlurSz), nullptr, 0, props, &out_bmp))) {
                    const auto ssz = src_bmp->GetSize();
                    const Rect crop = aspect_fill_crop(ssz.width, ssz.height, static_cast<float>(kBlurSz), static_cast<float>(kBlurSz));
                    scratch_->SetTarget(tmp_bmp.Get());
                    scratch_->SetDpi(96.f, 96.f);
                    scratch_->BeginDraw();
                    scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
                    scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
                    scratch_->DrawBitmap(src_bmp, D2D1::RectF(0.f, 0.f, static_cast<float>(kBlurSz), static_cast<float>(kBlurSz)),
                        1.f, D2D1_INTERPOLATION_MODE_LINEAR,
                        D2D1::RectF(crop.x, crop.y, crop.right(), crop.bottom()));
                    if (SUCCEEDED(scratch_->EndDraw())) {
                        scratch_blur_fx_->SetInput(0, tmp_bmp.Get());
                        scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 13.5f);
                        scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
                        scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
                        ComPtr<ID2D1Effect> cm_fx;
                        ID2D1Image* blur_out = nullptr;
                        scratch_blur_fx_->GetOutput(&blur_out);
                        const bool has_cm = blur_out && SUCCEEDED(scratch_->CreateEffect(CLSID_D2D1ColorMatrix, &cm_fx));
                        if (has_cm) {
                            const D2D1_MATRIX_5X4_F m = D2D1::Matrix5x4F(
                                1.06f, -0.02f, -0.02f, 0.f,
                                -0.02f, 1.06f, -0.02f, 0.f,
                                -0.02f, -0.02f, 1.06f, 0.f,
                                0.f, 0.f, 0.f, 1.f,
                                0.032f, 0.030f, 0.028f, 0.f);
                            cm_fx->SetInput(0, blur_out);
                            cm_fx->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, m);
                        }
                        scratch_->SetTarget(out_bmp.Get());
                        scratch_->SetDpi(96.f, 96.f);
                        scratch_->BeginDraw();
                        scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
                        scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
                        scratch_->DrawImage(has_cm ? cm_fx.Get() : scratch_blur_fx_.Get());
                        if (SUCCEEDED(scratch_->EndDraw())) {
                            surface.hero_blur_bmp = out_bmp;
                        }
                        if (has_cm) cm_fx->SetInput(0, nullptr);
                        if (blur_out) blur_out->Release();
                        scratch_blur_fx_->SetInput(0, nullptr);
                    }
                    scratch_->SetTarget(nullptr);
                }
            }
        }
        return surface.hero_blur_bmp.Get();
    };

    // Rich cinema-grade diffused album artwork backdrop with theme-aware cache & smooth crossfade on track switch
    auto ensure_cf_backdrop = [&](const std::wstring& key) -> ID2D1Bitmap1* {
        if (key.empty() || !artwork || !scratch_ || !scratch_blur_fx_) return nullptr;
        const Pixels* px = artwork(key);
        if (!px || px->width == 0) return nullptr;
        const bool theme_switched = surface.cf_backdrop_bmp && surface.cf_backdrop_light != pal_.light;
        if (!surface.cf_backdrop_bmp || surface.cf_backdrop_key != key || surface.cf_backdrop_rev != px->revision || theme_switched) {
            if (surface.cf_backdrop_bmp && !theme_switched && !snapshot_mode_ && !reduced_motion_) {
                surface.prev_cf_backdrop_bmp = surface.cf_backdrop_bmp;
                surface.cf_backdrop_fade_start = visual_time_;
            } else {
                surface.prev_cf_backdrop_bmp.Reset();
                surface.cf_backdrop_fade_start = -1.0;
            }
            surface.cf_backdrop_bmp.Reset();
            surface.cf_backdrop_top_valid = false;
            surface.cf_backdrop_key = key;
            surface.cf_backdrop_rev = px->revision;
            surface.cf_backdrop_light = pal_.light;
            if (px->bgra.size() >= static_cast<size_t>(px->width) * px->height * 4u && px->height > 0) {
                constexpr UINT32 kSrcSz = 64u;
                constexpr UINT32 kOutSz = 192u;
                constexpr float kTwoPi = 6.28318530718f;
                auto wrap_r = [](float r) {
                    r = std::fmod(r, kTwoPi);
                    return r < 0.f ? (r + kTwoPi) : r;
                };
                float max_mc = 0.f;
                for (const auto& mc : px->mesh_colors) {
                    max_mc = std::max(max_mc, srgb_to_oklch(mc).C);
                }
                const bool mono_cover = max_mc < 0.028f;
                const Rect crop = aspect_fill_crop(
                    static_cast<float>(px->width), static_cast<float>(px->height),
                    static_cast<float>(kSrcSz), static_cast<float>(kSrcSz));
                std::vector<uint8_t> buf(static_cast<size_t>(kSrcSz) * kSrcSz * 4u);
                auto to_u8 = [](float v) -> uint8_t {
                    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.f)), 0, 255));
                };
                double cf_top_r = 0.0, cf_top_g = 0.0, cf_top_b = 0.0;
                unsigned cf_top_n = 0u;
                for (UINT32 y = 0; y < kSrcSz; ++y) {
                    const float sy0 = crop.y + (static_cast<float>(y) + 0.25f) * (crop.h / static_cast<float>(kSrcSz));
                    const float sy1 = crop.y + (static_cast<float>(y) + 0.75f) * (crop.h / static_cast<float>(kSrcSz));
                    const unsigned iy0 = std::min(px->height - 1u, static_cast<unsigned>(std::max(0.f, sy0)));
                    const unsigned iy1 = std::min(px->height - 1u, static_cast<unsigned>(std::max(0.f, sy1)));
                    for (UINT32 x = 0; x < kSrcSz; ++x) {
                        const float sx0 = crop.x + (static_cast<float>(x) + 0.25f) * (crop.w / static_cast<float>(kSrcSz));
                        const float sx1 = crop.x + (static_cast<float>(x) + 0.75f) * (crop.w / static_cast<float>(kSrcSz));
                        const unsigned ix0 = std::min(px->width - 1u, static_cast<unsigned>(std::max(0.f, sx0)));
                        const unsigned ix1 = std::min(px->width - 1u, static_cast<unsigned>(std::max(0.f, sx1)));
                        const size_t i00 = (static_cast<size_t>(iy0) * px->width + ix0) * 4u;
                        const size_t i10 = (static_cast<size_t>(iy0) * px->width + ix1) * 4u;
                        const size_t i01 = (static_cast<size_t>(iy1) * px->width + ix0) * 4u;
                        const size_t i11 = (static_cast<size_t>(iy1) * px->width + ix1) * 4u;
                        const float b = (px->bgra[i00] + px->bgra[i10] + px->bgra[i01] + px->bgra[i11]) * (0.25f / 255.f);
                        const float g = (px->bgra[i00 + 1] + px->bgra[i10 + 1] + px->bgra[i01 + 1] + px->bgra[i11 + 1]) * (0.25f / 255.f);
                        const float r = (px->bgra[i00 + 2] + px->bgra[i10 + 2] + px->bgra[i01 + 2] + px->bgra[i11 + 2]) * (0.25f / 255.f);
                        const Oklch lch = srgb_to_oklch({r, g, b, 1.f});
                        float h = wrap_r(lch.h);
                        Color mapped;
                        if (mono_cover) {
                            if (pal_.light) {
                                mapped = oklch_to_srgb(0.970f + (lch.L - 0.5f) * 0.024f, 0.005f, 4.48f, 1.f);
                            } else {
                                // Airy twilight-sapphire tonal wash for monochrome covers (never black)
                                mapped = oklch_to_srgb(0.245f + lch.L * 0.19f, 0.052f + lch.L * 0.028f, 4.62f, 1.f);
                            }
                        } else if (pal_.light) {
                            // Map neutral/dark cover regions to pure bright porcelain (ZERO grey/brown mud!), chromatic regions to clean pastel watercolor
                            const bool px_green = (h >= 1.80f && h <= 3.18f);
                            if (px_green) h = std::clamp(h + 0.22f, 2.75f, 3.18f);
                            const float eff_C = px_green
                                ? std::clamp(lch.C * 0.56f, 0.f, 0.076f)
                                : std::clamp(lch.C * 0.68f, 0.f, 0.105f);
                            const bool warm_amber = (h >= 1.15f && h <= 1.88f);
                            const float L = std::clamp(0.960f - eff_C * 0.54f + (warm_amber ? 0.012f : 0.f), 0.885f, 0.976f);
                            const float chroma_t = std::clamp(eff_C / 0.026f, 0.f, 1.f);
                            mapped = lerp_oklab(oklch_to_srgb(0.962f, 0.008f, 4.45f, 1.f),
                                oklch_to_srgb(L, eff_C, h, 1.f), chroma_t);
                        } else {
                            // Luminous gamut-safe Stage Aura color field: zero clipped neon/industrial green
                            const bool px_green = (h >= 1.80f && h <= 3.18f);
                            if (h >= 1.42f && h < 1.80f) h = wrap_r(h - 0.10f);
                            else if (px_green) h = std::clamp(h + 0.24f, 2.78f, 3.22f);
                            const float eff_C = px_green
                                ? std::clamp(lch.C * 0.66f, 0.f, 0.078f)
                                : std::clamp(lch.C * 1.06f, 0.f, 0.148f);
                            const float L = px_green
                                ? std::clamp(0.255f + eff_C * 1.65f + std::max(0.f, lch.L - 0.22f) * 0.10f, 0.250f, 0.48f)
                                : std::clamp(0.245f + eff_C * 1.48f + std::max(0.f, lch.L - 0.22f) * 0.12f, 0.240f, 0.54f);
                            const float chroma_t = std::clamp(eff_C / 0.026f, 0.f, 1.f);
                            mapped = lerp_oklab(oklch_to_srgb(0.250f, px_green ? 0.036f : 0.050f, px_green ? 4.30f : 4.62f, 1.f),
                                oklch_to_srgb(L, eff_C, h, 1.f), chroma_t);
                        }
                        const size_t oi = (static_cast<size_t>(y) * kSrcSz + x) * 4u;
                        buf[oi + 0] = to_u8(mapped.b);
                        buf[oi + 1] = to_u8(mapped.g);
                        buf[oi + 2] = to_u8(mapped.r);
                        buf[oi + 3] = 255u;
                        if (y >= 10u && y <= 24u) {
                            cf_top_r += mapped.r;
                            cf_top_g += mapped.g;
                            cf_top_b += mapped.b;
                            ++cf_top_n;
                        }
                    }
                }
                if (cf_top_n > 0u) {
                    const float inv_n = 1.f / static_cast<float>(cf_top_n);
                    surface.cf_backdrop_top = {
                        static_cast<float>(cf_top_r) * inv_n,
                        static_cast<float>(cf_top_g) * inv_n,
                        static_cast<float>(cf_top_b) * inv_n, 1.f};
                    surface.cf_backdrop_top_valid = true;
                }
                const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                const auto src_props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, fmt, 96.f, 96.f);
                const auto out_props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, fmt, 96.f, 96.f);
                ComPtr<ID2D1Bitmap1> tmp_bmp, out_bmp;
                if (SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(kSrcSz, kSrcSz), buf.data(), kSrcSz * 4u, src_props, &tmp_bmp)) &&
                    SUCCEEDED(scratch_->CreateBitmap(D2D1::SizeU(kOutSz, kOutSz), nullptr, 0, out_props, &out_bmp))) {
                    scratch_blur_fx_->SetInput(0, tmp_bmp.Get());
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, pal_.light ? 10.5f : 11.5f);
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
                    scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
                    scratch_->SetTarget(out_bmp.Get());
                    scratch_->SetDpi(96.f, 96.f);
                    scratch_->BeginDraw();
                    scratch_->SetTransform(D2D1::Matrix3x2F::Scale(
                        static_cast<float>(kOutSz) / static_cast<float>(kSrcSz),
                        static_cast<float>(kOutSz) / static_cast<float>(kSrcSz)));
                    scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
                    scratch_->DrawImage(scratch_blur_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                    if (SUCCEEDED(scratch_->EndDraw())) {
                        surface.cf_backdrop_bmp = out_bmp;
                    }
                    scratch_blur_fx_->SetInput(0, nullptr);
                    scratch_->SetTarget(nullptr);
                }
            }
        }
        return surface.cf_backdrop_bmp.Get();
    };
    auto draw_crossfaded_backdrop = [&](ID2D1Bitmap1* cur_bmp, float target_alpha, float crop_inset_frac) {
        auto draw_one = [&](ID2D1Bitmap1* bmp, float alpha) {
            if (!bmp || alpha <= 0.002f) return;
            const auto bsz = bmp->GetSize();
            const Rect raw_bc = aspect_fill_crop(bsz.width, bsz.height, layout.width, layout.height);
            const float ix = raw_bc.w * crop_inset_frac;
            const float iy = raw_bc.h * crop_inset_frac;
            const Rect bc{raw_bc.x + ix, raw_bc.y + iy,
                std::max(1.f, raw_bc.w - ix * 2.f), std::max(1.f, raw_bc.h - iy * 2.f)};
            ctx_->DrawBitmap(bmp, D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                alpha, D2D1_INTERPOLATION_MODE_LINEAR,
                D2D1::RectF(bc.x, bc.y, bc.right(), bc.bottom()));
        };
        float blend = 1.f;
        if (surface.prev_cf_backdrop_bmp && surface.cf_backdrop_fade_start >= 0.0 && !snapshot_mode_ && !reduced_motion_) {
            const float raw = static_cast<float>(std::clamp((visual_time_ - surface.cf_backdrop_fade_start) / 0.68, 0.0, 1.0));
            blend = raw * raw * (3.f - 2.f * raw);
            if (raw < 0.999f) {
                visual_animation_ = true;
            } else {
                surface.prev_cf_backdrop_bmp.Reset();
                surface.cf_backdrop_fade_start = -1.0;
                blend = 1.f;
            }
        }
        if (surface.prev_cf_backdrop_bmp && blend < 0.999f) {
            draw_one(surface.prev_cf_backdrop_bmp.Get(), target_alpha * (1.f - blend));
        }
        draw_one(cur_bmp, target_alpha * blend);
    };

    const bool split_shell = !state.amber_focus_lyrics && layout.main_panel.w >= 260.f && layout.dock.y > 40.f;
    const bool cf_active = !state.amber_focus_lyrics && !state.favorites_view &&
        state.depth == Depth::albums && state.album_mode == AlbumMode::coverflow;
    if (state.amber_focus_lyrics) {
        surface.cf_pattern_bmp.Reset();
        surface.detail_pattern_bmp.Reset();
        surface.wall_pattern_bmp.Reset();
        surface.lyrics_pattern_bmp.Reset();
    } else {
        surface.focus_pattern_bmp.Reset();
    }
    const bool wall_active = !state.amber_focus_lyrics && !state.favorites_view &&
        state.depth == Depth::albums && state.album_mode == AlbumMode::grid;
    const bool detail_active = !state.amber_focus_lyrics && !state.favorites_view && state.depth == Depth::tracks;
    // Pure album-native spatial lobe palette: every background motif inherits the exact live hue of the quadrant underneath it
    auto harmonize_lobe = [&](Color c, float lift) -> Color {
        const float mx = std::max({c.r, c.g, c.b, 0.001f});
        const Color pure{std::min(1.f, c.r / mx), std::min(1.f, c.g / mx), std::min(1.f, c.b / mx), 1.f};
        if (pal_.light) {
            return lerp_color(pal_.ink_primary, lerp_color(pure, pal_.accent, .42f), .54f);
        }
        return lerp_color(lerp_color(pure, pal_.accent_bright, .24f), rgba(0xff, 0xff, 0xff), lift);
    };
    const Color lobe_l = harmonize_lobe(lobes_col[1], .14f);
    const Color lobe_m = harmonize_lobe(lobes_col[0], .20f);
    const Color lobe_r = harmonize_lobe(lobes_col[2], .14f);
    const Color lobe_b = harmonize_lobe(lobes_col[3], .10f);
    const Color live_hue = lobe_m;
    const Color unified_motif_ink{
        (lobe_l.r + lobe_m.r * 2.f + lobe_r.r) * .25f,
        (lobe_l.g + lobe_m.g * 2.f + lobe_r.g) * .25f,
        (lobe_l.b + lobe_m.b * 2.f + lobe_r.b) * .25f,
        1.f};
    // Organic luminous compositing: in Dark Mode, additive light (PLUS) melts motifs natively into ANY album color without chalky grey desaturation!
    auto draw_pattern_organic = [&](ID2D1Bitmap1* bmp, Rect dst) {
        if (!bmp || dst.empty()) return;
        if (!pal_.light) {
            const auto bsz = bmp->GetSize();
            if (bsz.width > 0.f && bsz.height > 0.f) {
                D2D1_MATRIX_3X2_F prev_xf;
                ctx_->GetTransform(&prev_xf);
                ctx_->SetTransform(
                    D2D1::Matrix3x2F::Scale(dst.w / bsz.width, dst.h / bsz.height) *
                    D2D1::Matrix3x2F::Translation(dst.x, dst.y) * prev_xf);
                ctx_->DrawImage(bmp, D2D1::Point2F(0.f, 0.f), D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_PLUS);
                ctx_->SetTransform(prev_xf);
                return;
            }
        }
        ctx_->DrawBitmap(bmp, D2D1::RectF(dst.x, dst.y, dst.right(), dst.bottom()), 1.f, D2D1_INTERPOLATION_MODE_LINEAR);
    };

    // Non-split fallback blurred backdrop (split_shell renders its own single pure deep-graded liquid cover backdrop below)
    if (!state.amber_focus_lyrics && !split_shell) {
        if (surface.silk_top_valid) {
            color_transition_.top_canopy = surface.silk_top_canopy;
            color_transition_.canopy_valid = true;
        }
    }
    if (!state.amber_focus_lyrics && !split_shell && !color_key.empty()) {
        if (ID2D1Bitmap1* blur_bmp = ensure_blurred_art(color_key)) {
            const auto bsz = blur_bmp->GetSize();
            const Rect raw_bc = aspect_fill_crop(bsz.width, bsz.height, layout.width, layout.height);
            const float inset_x = raw_bc.w * .08f;
            const float inset_y = raw_bc.h * .08f;
            const Rect bc{raw_bc.x + inset_x, raw_bc.y + inset_y,
                std::max(1.f, raw_bc.w - inset_x * 2.f), std::max(1.f, raw_bc.h - inset_y * 2.f)};
            const float blur_alpha = pal_.light ? .075f : .18f;
            if (surface.hero_blur_mask) {
                surface.hero_blur_mask->SetStartPoint({0.f, 0.f});
                surface.hero_blur_mask->SetEndPoint({0.f, layout.height});
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                    nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f,
                    surface.hero_blur_mask.Get()), nullptr);
                ctx_->DrawBitmap(blur_bmp, D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                    blur_alpha, D2D1_INTERPOLATION_MODE_LINEAR,
                    D2D1::RectF(bc.x, bc.y, bc.right(), bc.bottom()));
                ctx_->PopLayer();
            } else {
                ctx_->DrawBitmap(blur_bmp, D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                    blur_alpha * .78f, D2D1_INTERPOLATION_MODE_LINEAR,
                    D2D1::RectF(bc.x, bc.y, bc.right(), bc.bottom()));
            }
        }
    }

    // Unified Edge-to-Edge Living Atmospheric Canvas + Organically Fused Open-Air Space (Left + Center + Right)
    if (split_shell) {
        const bool floating_dock = layout.width >= 760.f;
        const float top_pad = 0.f;
        const bool has_right_card = !layout.lyrics_panel.empty() && layout.lyrics_panel.w >= 80.f && layout.lyrics_panel.h >= 80.f;
        const bool has_left_card = !layout.playlist_panel.empty() && layout.playlist_panel.w >= 44.f && layout.playlist_panel.h >= 60.f;
        const bool full_left_col = floating_dock && (layout.width - layout.playlist_panel.w >= 600.f);
        const bool dock_in_center = floating_dock && full_left_col && layout.main_panel.w >= 580.f;
        const float center_bottom = dock_in_center
            ? layout.height
            : (floating_dock ? (layout.dock.y - 2.f) : (layout.dock.y - 4.f));
        const Rect center_card{
            layout.main_panel.x,
            top_pad,
            std::max(80.f, layout.main_panel.w),
            std::max(80.f, center_bottom - top_pad)};

        // 1. Expressive Stage Aura Cover Light Diffusion blended cleanly over the OKLCH Multi-Lobe Aurora
        if (!color_key.empty()) {
            if (ID2D1Bitmap1* cf_bmp = ensure_cf_backdrop(color_key)) {
                const float bg_alpha = pal_.light ? .18f : .38f;
                draw_crossfaded_backdrop(cf_bmp, bg_alpha, .08f);
                if (surface.cf_stage_veil) {
                    surface.cf_stage_veil->SetStartPoint({0.f, 0.f});
                    surface.cf_stage_veil->SetEndPoint({0.f, layout.height});
                    surface.cf_stage_veil->SetOpacity(pal_.light ? .08f : .22f);
                    ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                        surface.cf_stage_veil.Get());
                    surface.cf_stage_veil->SetOpacity(1.f);
                }
            }
        }
        if (surface.stage_aurora) {
            const float rx = layout.width * .62f;
            const float ry = layout.height * .62f;
            surface.stage_aurora->SetCenter({layout.main_panel.cx(), layout.height * .36f});
            surface.stage_aurora->SetRadiusX(rx);
            surface.stage_aurora->SetRadiusY(ry);
            surface.stage_aurora->SetOpacity(pal_.light ? .28f : .26f);
            ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                surface.stage_aurora.Get());
            surface.stage_aurora->SetOpacity(1.f);
        }

        // 2. Organically Fused Full-Bleed Atmospheric Space + Asymmetric Hierarchy:
        //    Left = Continuous Architectural Frosted Edge Drawer gliding seamlessly between 60px collapsed rail and expanded width
        //    Right = Floating Rounded Liquid Glass Lyrics Card
        if (has_left_card) {
            const float exp_t = layout.width < kAmberRailWidth
                ? 0.f
                : (state.sidebar_animating ? std::clamp(state.sidebar_progress, 0.f, 1.f) : (layout.rail ? 0.f : 1.f));
            const float ease_t = exp_t * exp_t * (3.f - 2.f * exp_t);
            // Continuous visual weight: calm sheer rail at 0.56 when collapsed -> full refined frosted edge drawer at 1.0 when expanded
            const float drawer_vis = .56f + .44f * ease_t;
            const float dw = layout.playlist_panel.right();
            const float dh = layout.playlist_panel.h;
            const Color d0 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[1], .10f)
                : lerp_oklab(rgba(0x10, 0x12, 0x1c), lobes_col[0], .38f);
            const Color d1 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[0], .12f)
                : lerp_oklab(rgba(0x0c, 0x0e, 0x16), lobes_col[1], .34f);
            const Color d2 = pal_.light
                ? lerp_oklab(rgba(0xff, 0xff, 0xff), lobes_col[2], .14f)
                : lerp_oklab(rgba(0x12, 0x13, 0x1d), lobes_col[2], .38f);
            const D2D1_GRADIENT_STOP dstops[] = {
                {0.00f, D2D1::ColorF(d0.r, d0.g, d0.b, (pal_.light ? .34f : .26f) * drawer_vis)},
                {0.48f, D2D1::ColorF(d1.r, d1.g, d1.b, (pal_.light ? .24f : .20f) * drawer_vis)},
                {1.00f, D2D1::ColorF(d2.r, d2.g, d2.b, (pal_.light ? .32f : .25f) * drawer_vis)}};
            ComPtr<ID2D1GradientStopCollection> dc;
            ComPtr<ID2D1LinearGradientBrush> dbr;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(dstops, 3, &dc)) &&
                SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {0.f, dh}), dc.Get(), &dbr))) {
                ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, dw, dh), dbr.Get());
            }
            // Subtle inner frosted luminosity toward the drawer's right edge
            const Color hi_c = pal_.light ? rgba(0xff, 0xff, 0xff) : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f);
            const D2D1_GRADIENT_STOP hstops[] = {
                {0.00f, D2D1::ColorF(hi_c.r, hi_c.g, hi_c.b, 0.f)},
                {0.78f, D2D1::ColorF(hi_c.r, hi_c.g, hi_c.b, (pal_.light ? .08f : .022f) * drawer_vis)},
                {1.00f, D2D1::ColorF(hi_c.r, hi_c.g, hi_c.b, (pal_.light ? .22f : .052f) * drawer_vis)}};
            dc.Reset();
            ComPtr<ID2D1LinearGradientBrush> hbr;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(hstops, 3, &dc)) &&
                SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {dw, 0.f}), dc.Get(), &hbr))) {
                ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, dw, dh), hbr.Get());
            }
            // Soft rightward ambient elevation shadow cast gently onto the center stage
            const float sh_w = 16.f + 8.f * ease_t;
            const D2D1_GRADIENT_STOP shstops[] = {
                {0.00f, D2D1::ColorF(0.f, 0.f, 0.f, (pal_.light ? .042f : .16f) * drawer_vis)},
                {0.35f, D2D1::ColorF(0.f, 0.f, 0.f, (pal_.light ? .016f : .065f) * drawer_vis)},
                {1.00f, D2D1::ColorF(0.f, 0.f, 0.f, 0.f)}};
            dc.Reset();
            ComPtr<ID2D1LinearGradientBrush> shbr;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(shstops, 3, &dc)) &&
                SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({dw, 0.f}, {dw + sh_w, 0.f}), dc.Get(), &shbr))) {
                ctx_->FillRectangle(D2D1::RectF(dw, 0.f, std::min(layout.width, dw + sh_w), dh), shbr.Get());
            }
            // Whisper-fine vertically tapered glass edge seam (fades to 0 at top & bottom so canopy stays 100% seamless)
            const Color seam_c = pal_.light
                ? rgba(0x16, 0x1e, 0x30)
                : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .24f);
            const D2D1_GRADIENT_STOP sstops[] = {
                {0.00f, D2D1::ColorF(seam_c.r, seam_c.g, seam_c.b, 0.f)},
                {0.10f, D2D1::ColorF(seam_c.r, seam_c.g, seam_c.b, (pal_.light ? .085f : .15f) * drawer_vis)},
                {0.50f, D2D1::ColorF(seam_c.r, seam_c.g, seam_c.b, (pal_.light ? .105f : .18f) * drawer_vis)},
                {0.90f, D2D1::ColorF(seam_c.r, seam_c.g, seam_c.b, (pal_.light ? .085f : .15f) * drawer_vis)},
                {1.00f, D2D1::ColorF(seam_c.r, seam_c.g, seam_c.b, 0.f)}};
            dc.Reset();
            ComPtr<ID2D1LinearGradientBrush> sbr;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(sstops, 5, &dc)) &&
                SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {0.f, dh}), dc.Get(), &sbr))) {
                ctx_->FillRectangle(D2D1::RectF(dw - 1.f, 0.f, dw, dh), sbr.Get());
            }
            if (pal_.light) {
                const D2D1_GRADIENT_STOP glstops[] = {
                    {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                    {0.12f, D2D1::ColorF(1.f, 1.f, 1.f, .52f * drawer_vis)},
                    {0.88f, D2D1::ColorF(1.f, 1.f, 1.f, .46f * drawer_vis)},
                    {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)}};
                dc.Reset();
                ComPtr<ID2D1LinearGradientBrush> glbr;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(glstops, 4, &dc)) &&
                    SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {0.f, dh}), dc.Get(), &glbr))) {
                    ctx_->FillRectangle(D2D1::RectF(dw - 2.f, 0.f, dw - 1.f, dh), glbr.Get());
                }
            }
        }

        // 2b. Gentle Ambient Bloom + Delicate Liquid Ambient Glass Right Lyrics Card
        if (has_right_card) {
            surface.lyrics_pattern_bmp.Reset();
            const float r_raw = state.lyrics_panel_animating ? std::clamp(state.lyrics_panel_progress, 0.f, 1.f) : 1.f;
            const float right_vis = r_raw * r_raw * (3.f - 2.f * r_raw);
            if (surface.lyrics_aura) {
                surface.lyrics_aura->SetCenter({layout.lyrics_panel.cx() + layout.lyrics_panel.w * .10f, layout.lyrics_panel.y + layout.lyrics_panel.h * .30f});
                surface.lyrics_aura->SetRadiusX(std::max(layout.lyrics_panel.w * 2.2f, (layout.width - center_card.x) * .72f));
                surface.lyrics_aura->SetRadiusY(layout.lyrics_panel.h * .62f);
                surface.lyrics_aura->SetOpacity((pal_.light ? .22f : .20f) * right_vis);
                ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), surface.lyrics_aura.Get());
                surface.lyrics_aura->SetOpacity(1.f);
            }
            const Rect rg{
                layout.lyrics_panel.x + 6.f,
                11.f,
                std::max(40.f, layout.lyrics_panel.w - 18.f),
                std::max(80.f, layout.lyrics_panel.h - 26.f)};
            constexpr float rg_r = 24.f;
            const auto rg_rr = D2D1::RoundedRect(D2D1::RectF(rg.x, rg.y, rg.right(), rg.bottom()), rg_r, rg_r);
            const bool need_shadow_clip = !surface.right_shadow_clip ||
                std::abs(surface.right_shadow_rect.x - rg.x) > .5f ||
                std::abs(surface.right_shadow_rect.y - rg.y) > .5f ||
                std::abs(surface.right_shadow_rect.w - rg.w) > .5f ||
                std::abs(surface.right_shadow_rect.h - rg.h) > .5f ||
                std::abs(surface.right_shadow_w - layout.width) > .5f ||
                std::abs(surface.right_shadow_h - layout.height) > .5f;
            if (need_shadow_clip && factory_) {
                surface.right_shadow_clip.Reset();
                ComPtr<ID2D1RectangleGeometry> outer_geo;
                ComPtr<ID2D1RoundedRectangleGeometry> inner_geo;
                ComPtr<ID2D1PathGeometry> combined;
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(factory_->CreateRectangleGeometry(D2D1::RectF(0.f, 0.f, layout.width, layout.height), &outer_geo)) &&
                    SUCCEEDED(factory_->CreateRoundedRectangleGeometry(rg_rr, &inner_geo)) &&
                    SUCCEEDED(factory_->CreatePathGeometry(&combined)) &&
                    SUCCEEDED(combined->Open(&sink))) {
                    if (SUCCEEDED(outer_geo->CombineWithGeometry(inner_geo.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.Get())) &&
                        SUCCEEDED(sink->Close())) {
                        surface.right_shadow_clip = combined;
                        surface.right_shadow_rect = rg;
                        surface.right_shadow_w = layout.width;
                        surface.right_shadow_h = layout.height;
                    }
                }
            }
            if (surface.right_shadow_clip) {
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                    surface.right_shadow_clip.Get(),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE), nullptr);
                draw_soft_shadow(rg, rg_r, 32.f, 6.f, (pal_.light ? .105f : .26f) * right_vis);
                draw_soft_shadow(rg.inset(1.f, 1.f), rg_r, 10.f, 2.f, (pal_.light ? .045f : .12f) * right_vis);
                ctx_->PopLayer();
            } else {
                draw_soft_shadow(rg, rg_r, 32.f, 6.f, (pal_.light ? .105f : .26f) * right_vis);
                draw_soft_shadow(rg.inset(1.f, 1.f), rg_r, 10.f, 2.f, (pal_.light ? .045f : .12f) * right_vis);
            }
            if (surface.right_glass_fill) {
                surface.right_glass_fill->SetStartPoint({rg.x, rg.y});
                surface.right_glass_fill->SetEndPoint({rg.right(), rg.bottom()});
                surface.right_glass_fill->SetOpacity(right_vis);
                ctx_->FillRoundedRectangle(rg_rr, surface.right_glass_fill.Get());
                surface.right_glass_fill->SetOpacity(1.f);
            }
            // Subtle internal refractive color bloom rising from bottom & kissing upper corner of the frosted card
            if (surface.lyrics_aura && !color_key.empty()) {
                surface.lyrics_aura->SetCenter({rg.cx() - rg.w * .12f, rg.bottom() - rg.h * .16f});
                surface.lyrics_aura->SetRadiusX(rg.w * .95f);
                surface.lyrics_aura->SetRadiusY(rg.h * .42f);
                surface.lyrics_aura->SetOpacity((pal_.light ? .26f : .28f) * right_vis);
                ctx_->FillRoundedRectangle(rg_rr, surface.lyrics_aura.Get());
                surface.lyrics_aura->SetOpacity(1.f);
            }
            if (surface.dock_gloss) {
                surface.dock_gloss->SetStartPoint({0.f, rg.y});
                surface.dock_gloss->SetEndPoint({0.f, rg.y + rg.h * .30f});
                surface.dock_gloss->SetOpacity((pal_.light ? .62f : .52f) * right_vis);
                ctx_->FillRoundedRectangle(rg_rr, surface.dock_gloss.Get());
                surface.dock_gloss->SetOpacity(1.f);
            }
            {
                const Rect inner_rg = rg.inset(1.3f, 1.3f);
                stroke_rect(inner_rg,
                    rgba(0xff, 0xff, 0xff, (pal_.light ? .68f : .135f) * right_vis),
                    std::max(0.f, rg_r - 1.3f), .9f);
            }
            if (surface.right_glass_rim) {
                surface.right_glass_rim->SetStartPoint({rg.x, rg.y});
                surface.right_glass_rim->SetEndPoint({rg.right(), rg.bottom()});
                surface.right_glass_rim->SetOpacity(right_vis);
                const Rect rim_rg = rg.inset(.5f, .5f);
                ctx_->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(rim_rg.x, rim_rg.y, rim_rg.right(), rim_rg.bottom()), rg_r, rg_r),
                    surface.right_glass_rim.Get(), 1.f);
                surface.right_glass_rim->SetOpacity(1.f);
            }
            if (surface.dock_sheen && rg.w > rg_r * 2.f + 12.f) {
                const float sx0 = rg.x + rg_r * .85f;
                const float sx1 = rg.right() - rg_r * .85f;
                surface.dock_sheen->SetStartPoint({sx0, rg.y + .7f});
                surface.dock_sheen->SetEndPoint({sx1, rg.y + .7f});
                surface.dock_sheen->SetOpacity((pal_.light ? .88f : .48f) * right_vis);
                ctx_->FillRectangle(D2D1::RectF(sx0, rg.y + .55f, sx1, rg.y + 1.45f), surface.dock_sheen.Get());
                surface.dock_sheen->SetOpacity(1.f);
            }
            if (surface.dock_caustic && rg.w > rg_r * 2.f + 12.f) {
                const float cx0 = rg.x + rg_r * .9f;
                const float cx1 = rg.right() - rg_r * .9f;
                surface.dock_caustic->SetStartPoint({cx0, rg.bottom() - 1.3f});
                surface.dock_caustic->SetEndPoint({cx1, rg.bottom() - 1.3f});
                surface.dock_caustic->SetOpacity((pal_.light ? .58f : .46f) * right_vis);
                ctx_->FillRectangle(D2D1::RectF(cx0, rg.bottom() - 1.95f, cx1, rg.bottom() - .55f),
                    surface.dock_caustic.Get());
                surface.dock_caustic->SetOpacity(1.f);
            }
        }

        // 2c. Page-Local Center Stage Optics (naturally tapered to 0.0 inside center_card — zero clip-wall cliff & zero side-column bleed)
        if (factory_ && center_card.w >= 160.f && center_card.h >= 120.f && (cf_active || detail_active || wall_active)) {
            const auto crect = D2D1::RectF(center_card.x, center_card.y, center_card.right(), center_card.bottom());
            const float pat_dpi = std::max(96.f, current_dpi_);
            const float pat_scale = pat_dpi / 96.f;
            if (cf_active) {
                ctx_->PushAxisAlignedClip(crect, D2D1_ANTIALIAS_MODE_ALIASED);
                    const Rect gcover = !layout.gallery_art.empty()
                        ? layout.gallery_art
                        : Rect{center_card.cx() - 160.f, center_card.cy() - 160.f, 320.f, 320.f};
                    if (playing_px && !color_key.empty()) {
                        draw_hero_aura(color_key, playing_px, gcover, pal_.light ? .68f : .72f);
                    }
                    if (surface.cf_spotlight) {
                        const float max_sp_rx = std::max(80.f, std::min(gcover.cx() - center_card.x, center_card.right() - gcover.cx()) * .98f);
                        const float sp_rx = std::min(max_sp_rx, gcover.w * 1.56f);
                        const float sp_ry = std::max(240.f, center_card.h * .56f);
                        surface.cf_spotlight->SetCenter({gcover.cx(), gcover.cy() - gcover.h * .04f});
                        surface.cf_spotlight->SetRadiusX(sp_rx);
                        surface.cf_spotlight->SetRadiusY(sp_ry);
                        surface.cf_spotlight->SetOpacity(pal_.light ? .62f : .68f);
                        ctx_->FillRectangle(crect, surface.cf_spotlight.Get());
                        surface.cf_spotlight->SetOpacity(1.f);
                    }
                    // Subtle reflective gallery floor glow anchoring 3D CoverFlow reflections (fades to 0 well inside stage edges)
                    const float floor_y = gcover.bottom() + 1.f;
                    if (floor_y > center_card.y + 60.f && floor_y < center_card.bottom() - 24.f && scratch_ && scratch_solid_) {
                        const unsigned pw = std::max(64u, static_cast<unsigned>(std::ceil(center_card.w)));
                        const unsigned ph = std::max(64u, static_cast<unsigned>(std::ceil(center_card.h)));
                        const unsigned pw_px = std::max(64u, static_cast<unsigned>(std::ceil(pw * pat_scale)));
                        const unsigned ph_px = std::max(64u, static_cast<unsigned>(std::ceil(ph * pat_scale)));
                        const float local_cx = gcover.cx() - center_card.x;
                        const float local_floor = floor_y - center_card.y;
                        const float motif_r = std::max(120.f, gcover.w * .5f);
                        const Color pat_acc = unified_motif_ink;
                        const bool rebuild_floor = !surface.cf_pattern_bmp ||
                            surface.cf_pattern_w != pw || surface.cf_pattern_h != ph ||
                            std::abs(surface.cf_pattern_dpi - pat_dpi) > 0.5f ||
                            surface.cf_pattern_light != pal_.light ||
                            std::abs(surface.cf_pattern_cx - local_cx) > 1.5f ||
                            std::abs(surface.cf_pattern_cy - local_floor) > 1.5f ||
                            std::abs(surface.cf_pattern_r - motif_r) > 1.5f ||
                            color_diff(surface.cf_pattern_accent, pat_acc) > .032f;
                        if (rebuild_floor) {
                            const bool reuse_bmp = surface.cf_pattern_bmp &&
                                surface.cf_pattern_w == pw && surface.cf_pattern_h == ph &&
                                std::abs(surface.cf_pattern_dpi - pat_dpi) <= 0.5f;
                            ComPtr<ID2D1Bitmap1> pat_bmp = reuse_bmp ? surface.cf_pattern_bmp : nullptr;
                            if (!reuse_bmp) {
                                surface.cf_pattern_bmp.Reset();
                                const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                                const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, fmt, pat_dpi, pat_dpi);
                                scratch_->CreateBitmap(D2D1::SizeU(pw_px, ph_px), nullptr, 0, props, &pat_bmp);
                            }
                            surface.cf_pattern_w = pw;
                            surface.cf_pattern_h = ph;
                            surface.cf_pattern_dpi = pat_dpi;
                            surface.cf_pattern_light = pal_.light;
                            surface.cf_pattern_accent = pat_acc;
                            surface.cf_pattern_cx = local_cx;
                            surface.cf_pattern_cy = local_floor;
                            surface.cf_pattern_r = motif_r;
                            if (pat_bmp) {
                                scratch_->SetTarget(pat_bmp.Get());
                                scratch_->SetDpi(pat_dpi, pat_dpi);
                                scratch_->BeginDraw();
                                scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
                                scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

                                const float fw = static_cast<float>(pw);
                                const float fh = static_cast<float>(ph);
                                const Color warm_hi = lobe_m;
                                const Color line_c = pal_.light
                                    ? lerp_oklab(pal_.ink_primary, pal_.accent, .42f)
                                    : warm_hi;
                                const float edge_clearance = std::max(64.f, std::min(local_cx, fw - local_cx) * .96f);
                                const float stage_cy = std::max(fh * .38f, local_floor - motif_r * .92f);

                                // Sculpted Acoustic Soundstage Resonance Arcs (pure continuous hairlines, zero dot noise)
                                {
                                    const float arc_r1 = std::min(edge_clearance * .78f, motif_r * 1.48f);
                                    const float arc_r2 = std::min(edge_clearance * .90f, motif_r * 1.88f);
                                    const float arc_r3 = std::min(edge_clearance * .98f, motif_r * 2.28f);
                                    const D2D1_GRADIENT_STOP hms[] = {
                                        {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                                        {0.42f, D2D1::ColorF(1.f, 1.f, 1.f, .88f)},
                                        {0.78f, D2D1::ColorF(1.f, 1.f, 1.f, .40f)},
                                        {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                                    };
                                    ComPtr<ID2D1GradientStopCollection> hmcoll;
                                    ComPtr<ID2D1RadialGradientBrush> hmask;
                                    if (SUCCEEDED(scratch_->CreateGradientStopCollection(hms, 4, &hmcoll))) {
                                        scratch_->CreateRadialGradientBrush(
                                            D2D1::RadialGradientBrushProperties({local_cx, stage_cy - arc_r1 * .08f}, {}, arc_r3 * 1.06f, arc_r3 * 1.00f),
                                            hmcoll.Get(), &hmask);
                                    }
                                    if (hmask) {
                                        scratch_->PushLayer(D2D1::LayerParameters(
                                            D2D1::RectF(0.f, 0.f, fw, fh), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::Matrix3x2F::Identity(), 1.f, hmask.Get()), nullptr);
                                    }
                                    // Atmospheric silk halo softly kissing the inner soundstage ring
                                    scratch_solid_->SetColor(D2D1::ColorF(line_c.r, line_c.g, line_c.b, pal_.light ? .015f : .014f));
                                    scratch_->DrawEllipse(D2D1::Ellipse({local_cx, stage_cy}, arc_r1, arc_r1), scratch_solid_.Get(), 9.f);
                                    // Three graduated precision acoustic hairlines
                                    scratch_solid_->SetColor(D2D1::ColorF(line_c.r, line_c.g, line_c.b, pal_.light ? .068f : .058f));
                                    scratch_->DrawEllipse(D2D1::Ellipse({local_cx, stage_cy}, arc_r1, arc_r1), scratch_solid_.Get(), .82f);
                                    scratch_solid_->SetColor(D2D1::ColorF(line_c.r, line_c.g, line_c.b, pal_.light ? .048f : .040f));
                                    scratch_->DrawEllipse(D2D1::Ellipse({local_cx, stage_cy}, arc_r2, arc_r2), scratch_solid_.Get(), .68f);
                                    scratch_solid_->SetColor(D2D1::ColorF(line_c.r, line_c.g, line_c.b, pal_.light ? .030f : .024f));
                                    scratch_->DrawEllipse(D2D1::Ellipse({local_cx, stage_cy}, arc_r3, arc_r3), scratch_solid_.Get(), .55f);
                                    if (hmask) scratch_->PopLayer();
                                }

                                // Delicate floating perspective platter contour cradling the 3D cover stage
                                if (factory_) {
                                    const float plat_rx = std::min(edge_clearance * .86f, motif_r * 2.08f);
                                    const float plat_ry = std::max(24.f, motif_r * .21f);
                                    const float plat_cy = local_floor + plat_ry * .22f;
                                    const float pa = pal_.light ? .058f : .050f;
                                    const D2D1_GRADIENT_STOP hstops[] = {
                                        {0.00f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, 0.f)},
                                        {0.22f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, pa * .72f)},
                                        {0.50f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, pa)},
                                        {0.78f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, pa * .72f)},
                                        {1.00f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, 0.f)},
                                    };
                                    ComPtr<ID2D1GradientStopCollection> hcoll;
                                    ComPtr<ID2D1LinearGradientBrush> hbr;
                                    if (SUCCEEDED(scratch_->CreateGradientStopCollection(hstops, 5, &hcoll)) &&
                                        SUCCEEDED(scratch_->CreateLinearGradientBrush(
                                            D2D1::LinearGradientBrushProperties({local_cx - plat_rx, plat_cy}, {local_cx + plat_rx, plat_cy}),
                                            hcoll.Get(), &hbr))) {
                                        ComPtr<ID2D1PathGeometry> arc;
                                        ComPtr<ID2D1GeometrySink> sink;
                                        if (SUCCEEDED(factory_->CreatePathGeometry(&arc)) && SUCCEEDED(arc->Open(&sink))) {
                                            sink->BeginFigure({local_cx - plat_rx, plat_cy}, D2D1_FIGURE_BEGIN_HOLLOW);
                                            sink->AddArc(D2D1::ArcSegment(
                                                {local_cx + plat_rx, plat_cy},
                                                D2D1::SizeF(plat_rx, plat_ry),
                                                0.f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                                            sink->EndFigure(D2D1_FIGURE_END_OPEN);
                                            if (SUCCEEDED(sink->Close())) {
                                                hbr->SetOpacity(.24f);
                                                scratch_->DrawGeometry(arc.Get(), hbr.Get(), 6.f);
                                                hbr->SetOpacity(1.f);
                                                scratch_->DrawGeometry(arc.Get(), hbr.Get(), .75f);
                                            }
                                        }
                                    }
                                }

                                // Seamless open-air ambient bounce glow beneath 3D covers (fades smoothly in all directions with zero horizontal divider)
                                const float pool_rx = std::min(edge_clearance, motif_r * 2.65f);
                                const float pool_ry = std::max(96.f, (fh - local_floor) * .72f);
                                const float pool_a = pal_.light ? .10f : .14f;
                                const D2D1_GRADIENT_STOP ps[] = {
                                    {0.00f, D2D1::ColorF(warm_hi.r, warm_hi.g, warm_hi.b, pool_a)},
                                    {0.44f, D2D1::ColorF(lobe_b.r, lobe_b.g, lobe_b.b, pool_a * .44f)},
                                    {1.00f, D2D1::ColorF(lobe_b.r, lobe_b.g, lobe_b.b, 0.f)},
                                };
                                ComPtr<ID2D1GradientStopCollection> pcoll;
                                ComPtr<ID2D1RadialGradientBrush> pbr;
                                if (SUCCEEDED(scratch_->CreateGradientStopCollection(ps, 3, &pcoll)) &&
                                    SUCCEEDED(scratch_->CreateRadialGradientBrush(
                                        D2D1::RadialGradientBrushProperties({local_cx, local_floor + pool_ry * .10f}, {}, pool_rx, pool_ry),
                                        pcoll.Get(), &pbr))) {
                                    scratch_->FillRectangle(D2D1::RectF(0.f, 0.f, fw, fh), pbr.Get());
                                }

                                if (SUCCEEDED(scratch_->EndDraw())) {
                                    surface.cf_pattern_bmp = pat_bmp;
                                }
                                scratch_->SetTarget(nullptr);
                            }
                        }
                        if (surface.cf_pattern_bmp) {
                            draw_pattern_organic(surface.cf_pattern_bmp.Get(), center_card);
                        }
                    }
                ctx_->PopAxisAlignedClip();
            } else if (detail_active && !layout.stage_art.empty()) {
                surface.detail_pattern_bmp.Reset();
                if (surface.stage_aurora) {
                    const float ax = layout.stage_art.cx();
                    const float ay = layout.stage_art.cy();
                    const float max_rx = std::max(80.f, std::min(ax - center_card.x, center_card.right() - ax) * .96f);
                    surface.stage_aurora->SetCenter({ax, ay});
                    surface.stage_aurora->SetRadiusX(std::min(max_rx, center_card.w * .44f));
                    surface.stage_aurora->SetRadiusY(std::min(center_card.h * .36f, layout.stage_art.h * 1.15f));
                    surface.stage_aurora->SetOpacity(pal_.light ? .30f : .44f);
                    ctx_->FillRectangle(crect, surface.stage_aurora.Get());
                    surface.stage_aurora->SetOpacity(1.f);
                }
            } else if (wall_active) {
                // Unified atmospheric balance matching CoverFlow & Track Detail + delicate cached vinyl-line & motif backdrop
                if (surface.cf_spotlight) {
                    surface.cf_spotlight->SetCenter({center_card.cx(), center_card.y + center_card.h * .36f});
                    surface.cf_spotlight->SetRadiusX(center_card.w * .74f);
                    surface.cf_spotlight->SetRadiusY(center_card.h * .58f);
                    surface.cf_spotlight->SetOpacity(pal_.light ? .48f : .44f);
                    ctx_->FillRectangle(crect, surface.cf_spotlight.Get());
                    surface.cf_spotlight->SetOpacity(1.f);
                }
                if (scratch_ && scratch_solid_) {
                    const unsigned pw = std::max(64u, static_cast<unsigned>(std::ceil(center_card.w)));
                    const unsigned ph = std::max(64u, static_cast<unsigned>(std::ceil(center_card.h)));
                    const unsigned pw_px = std::max(64u, static_cast<unsigned>(std::ceil(pw * pat_scale)));
                    const unsigned ph_px = std::max(64u, static_cast<unsigned>(std::ceil(ph * pat_scale)));
                    const Color pat_acc = unified_motif_ink;
                    const bool rebuild_wall_pat = !surface.wall_pattern_bmp ||
                        surface.wall_pattern_w != pw || surface.wall_pattern_h != ph ||
                        std::abs(surface.wall_pattern_dpi - pat_dpi) > 0.5f ||
                        surface.wall_pattern_light != pal_.light ||
                        color_diff(surface.wall_pattern_accent, pat_acc) > .032f;
                    if (rebuild_wall_pat) {
                        const bool reuse_bmp = surface.wall_pattern_bmp &&
                            surface.wall_pattern_w == pw && surface.wall_pattern_h == ph &&
                            std::abs(surface.wall_pattern_dpi - pat_dpi) <= 0.5f;
                        ComPtr<ID2D1Bitmap1> pat_bmp = reuse_bmp ? surface.wall_pattern_bmp : nullptr;
                        if (!reuse_bmp) {
                            surface.wall_pattern_bmp.Reset();
                            const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, fmt, pat_dpi, pat_dpi);
                            scratch_->CreateBitmap(D2D1::SizeU(pw_px, ph_px), nullptr, 0, props, &pat_bmp);
                        }
                        surface.wall_pattern_w = pw;
                        surface.wall_pattern_h = ph;
                        surface.wall_pattern_dpi = pat_dpi;
                        surface.wall_pattern_light = pal_.light;
                        surface.wall_pattern_accent = pat_acc;
                        if (pat_bmp) {
                            scratch_->SetTarget(pat_bmp.Get());
                            scratch_->SetDpi(pat_dpi, pat_dpi);
                            scratch_->BeginDraw();
                            scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
                            scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

                            const float fw = static_cast<float>(pw);
                            const float fh = static_cast<float>(ph);
                            const Color line_c = pal_.light
                                ? lerp_oklab(pal_.ink_primary, pal_.accent, .42f)
                                : lobe_m;

                            // Flowing multi-strand harmonic silk contours across open wall space (zero dot noise)
                            if (factory_) {
                                const float la = pal_.light ? .068f : .060f;
                                const D2D1_GRADIENT_STOP gstops[] = {
                                    {0.00f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, 0.f)},
                                    {0.20f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, la)},
                                    {0.76f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, la * .92f)},
                                    {1.00f, D2D1::ColorF(line_c.r, line_c.g, line_c.b, 0.f)},
                                };
                                ComPtr<ID2D1GradientStopCollection> gcoll;
                                ComPtr<ID2D1LinearGradientBrush> gbr;
                                if (SUCCEEDED(scratch_->CreateGradientStopCollection(gstops, 4, &gcoll)) &&
                                    SUCCEEDED(scratch_->CreateLinearGradientBrush(
                                        D2D1::LinearGradientBrushProperties({fw * .06f, fh * .96f}, {fw * .98f, fh * .32f}), gcoll.Get(), &gbr))) {
                                    // Three organically diverging acoustic silk strands
                                    struct Strand { float y0, cy1, cy2, y1, op, sw; bool halo; };
                                    const Strand strands[] = {
                                        {.94f, .90f, .70f, .34f, 1.00f, .82f, true},
                                        {.97f, .94f, .76f, .44f, .64f,  .66f, false},
                                        {.99f, .98f, .83f, .55f, .38f,  .54f, false},
                                    };
                                    for (const auto& s : strands) {
                                        ComPtr<ID2D1PathGeometry> sweep;
                                        ComPtr<ID2D1GeometrySink> sink;
                                        if (SUCCEEDED(factory_->CreatePathGeometry(&sweep)) && SUCCEEDED(sweep->Open(&sink))) {
                                            sink->BeginFigure({fw * .06f, fh * s.y0}, D2D1_FIGURE_BEGIN_HOLLOW);
                                            sink->AddBezier(D2D1::BezierSegment(
                                                {fw * .38f, fh * s.cy1},
                                                {fw * .72f, fh * s.cy2},
                                                {fw * 1.00f, fh * s.y1}));
                                            sink->EndFigure(D2D1_FIGURE_END_OPEN);
                                            if (SUCCEEDED(sink->Close())) {
                                                if (s.halo) {
                                                    gbr->SetOpacity(.22f);
                                                    scratch_->DrawGeometry(sweep.Get(), gbr.Get(), 11.f);
                                                }
                                                gbr->SetOpacity(s.op);
                                                scratch_->DrawGeometry(sweep.Get(), gbr.Get(), s.sw);
                                                gbr->SetOpacity(1.f);
                                            }
                                        }
                                    }
                                    // Delicate counter-harmonic silk whisper intersecting softly in the lower-right open area
                                    ComPtr<ID2D1PathGeometry> counter;
                                    ComPtr<ID2D1GeometrySink> csink;
                                    if (SUCCEEDED(factory_->CreatePathGeometry(&counter)) && SUCCEEDED(counter->Open(&csink))) {
                                        csink->BeginFigure({fw * .28f, fh * .98f}, D2D1_FIGURE_BEGIN_HOLLOW);
                                        csink->AddBezier(D2D1::BezierSegment(
                                            {fw * .54f, fh * .78f},
                                            {fw * .80f, fh * .74f},
                                            {fw * 1.00f, fh * .64f}));
                                        csink->EndFigure(D2D1_FIGURE_END_OPEN);
                                        if (SUCCEEDED(csink->Close())) {
                                            gbr->SetOpacity(.42f);
                                            scratch_->DrawGeometry(counter.Get(), gbr.Get(), .60f);
                                            gbr->SetOpacity(1.f);
                                        }
                                    }
                                }
                            }

                            if (SUCCEEDED(scratch_->EndDraw())) {
                                surface.wall_pattern_bmp = pat_bmp;
                            }
                            scratch_->SetTarget(nullptr);
                        }
                    }
                    if (surface.wall_pattern_bmp) {
                        draw_pattern_organic(surface.wall_pattern_bmp.Get(), center_card);
                    }
                }
            }
        }
        // Compute exact composited y=0 canopy color (matching fluid_bitmap + cf_backdrop + stage_aurora)
        // so the top edge has ZERO color band/stripe and merges pixel-perfectly with foobar2000's titlebar
        {
            Color eff_top = surface.silk_top_valid
                ? surface.silk_top_canopy
                : lerp_oklab(lobes_col[0], lobes_col[1], .34f);
            if (!color_key.empty() && surface.cf_backdrop_bmp && surface.cf_backdrop_top_valid) {
                eff_top = lerp_color(eff_top, surface.cf_backdrop_top, pal_.light ? .18f : .38f);
            }
            const Color au_col = lerp_oklab(lobes_col[2], pal_.light ? pal_.accent : pal_.accent_bright, .58f);
            eff_top = lerp_color(eff_top, au_col, pal_.light ? .018f : .036f);
            color_transition_.top_canopy = eff_top;
            color_transition_.canopy_valid = true;
            if (!surface.top_seam || color_diff(surface.top_seam_color, eff_top) > 0.002f) {
                surface.top_seam.Reset();
                surface.top_seam_color = eff_top;
                const D2D1_GRADIENT_STOP tstops[] = {
                    {0.00f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .84f)},
                    {0.28f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .40f)},
                    {0.62f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .10f)},
                    {1.00f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, 0.00f)}};
                ComPtr<ID2D1GradientStopCollection> c;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(tstops, 4, &c)))
                    ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), c.Get(), &surface.top_seam);
            }
        }
        if (surface.top_seam) {
            constexpr float seam_h = 96.f;
            surface.top_seam->SetStartPoint({0.f, 0.f});
            surface.top_seam->SetEndPoint({0.f, seam_h});
            if (has_right_card && surface.right_shadow_clip) {
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(0.f, 0.f, layout.width, seam_h),
                    surface.right_shadow_clip.Get(),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE), nullptr);
                ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, seam_h), surface.top_seam.Get());
                ctx_->PopLayer();
            } else {
                ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, seam_h), surface.top_seam.Get());
            }
        }
    } else if (state.amber_focus_lyrics) {
        // Cinema-grade full-bleed diffused album artwork backdrop + rich Stage Aura studio atmosphere with smooth crossfade
        surface.focus_pattern_bmp.Reset();
        bool focus_has_cf = false;
        if (ID2D1Bitmap1* blur_bmp = ensure_cf_backdrop(state.playback.album_key)) {
            draw_crossfaded_backdrop(blur_bmp, pal_.light ? .24f : .48f, .04f);
            fill_rect({0.f, 0.f, layout.width, layout.height},
                pal_.light ? rgba(0xff, 0xff, 0xff, .015f) : rgba(0x06, 0x07, 0x0e, .08f));
            focus_has_cf = true;
        } else if (ID2D1Bitmap1* blur_bmp = ensure_blurred_art(state.playback.album_key)) {
            const auto bsz = blur_bmp->GetSize();
            const Rect bc = aspect_fill_crop(bsz.width, bsz.height, layout.width, layout.height);
            ctx_->DrawBitmap(blur_bmp, D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                pal_.light ? .52f : .68f, D2D1_INTERPOLATION_MODE_LINEAR,
                D2D1::RectF(bc.x, bc.y, bc.right(), bc.bottom()));
            fill_rect({0.f, 0.f, layout.width, layout.height},
                pal_.light ? rgba(0xff, 0xff, 0xff, .12f) : rgba(0x06, 0x07, 0x0c, .18f));
        }
        if (surface.stage_aurora) {
            const float rx1 = layout.width * .56f;
            const float ry1 = layout.height * .62f;
            const float cx1 = !layout.stage_art.empty() ? layout.stage_art.cx() : layout.width * .28f;
            const float cy1 = !layout.stage_art.empty() ? layout.stage_art.cy() : layout.height * .42f;
            surface.stage_aurora->SetCenter({cx1, cy1});
            surface.stage_aurora->SetRadiusX(rx1);
            surface.stage_aurora->SetRadiusY(ry1);
            surface.stage_aurora->SetOpacity(pal_.light ? .18f : .26f);
            ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), surface.stage_aurora.Get());
            surface.stage_aurora->SetOpacity(1.f);
        }
        if (surface.lyrics_aura) {
            const float rx2 = layout.width * .52f;
            const float ry2 = layout.height * .58f;
            const float cx2 = !layout.lyrics_stage.empty() ? layout.lyrics_stage.cx() : layout.width * .72f;
            const float cy2 = !layout.lyrics_stage.empty() ? layout.lyrics_stage.cy() : layout.height * .46f;
            surface.lyrics_aura->SetCenter({cx2, cy2});
            surface.lyrics_aura->SetRadiusX(rx2);
            surface.lyrics_aura->SetRadiusY(ry2);
            surface.lyrics_aura->SetOpacity(pal_.light ? .14f : .22f);
            ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), surface.lyrics_aura.Get());
            surface.lyrics_aura->SetOpacity(1.f);
        }
        Color eff_top = surface.silk_top_valid
            ? surface.silk_top_canopy
            : lerp_oklab(lobes_col[0], lobes_col[1], .34f);
        if (focus_has_cf && surface.cf_backdrop_top_valid) {
            eff_top = lerp_color(eff_top, surface.cf_backdrop_top, pal_.light ? .24f : .48f);
            eff_top = lerp_color(eff_top, pal_.light ? rgba(0xff, 0xff, 0xff) : rgba(0x06, 0x07, 0x0e),
                pal_.light ? .015f : .08f);
        }
        const Color au_col = lerp_oklab(lobes_col[2], pal_.light ? pal_.accent : pal_.accent_bright, .58f);
        eff_top = lerp_color(eff_top, au_col, pal_.light ? .020f : .042f);
        color_transition_.top_canopy = eff_top;
        color_transition_.canopy_valid = true;
        if (!surface.top_seam || color_diff(surface.top_seam_color, eff_top) > 0.002f) {
            surface.top_seam.Reset();
            surface.top_seam_color = eff_top;
            const D2D1_GRADIENT_STOP tstops[] = {
                {0.00f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .84f)},
                {0.28f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .40f)},
                {0.62f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, .10f)},
                {1.00f, D2D1::ColorF(eff_top.r, eff_top.g, eff_top.b, 0.00f)}};
            ComPtr<ID2D1GradientStopCollection> c;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(tstops, 4, &c)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), c.Get(), &surface.top_seam);
        }
    }

    // Silky luminance-matched top canopy bridge melting DWM titlebar imperceptibly into Focus Lyrics
    if (state.amber_focus_lyrics && surface.top_seam) {
        constexpr float seam_h = 96.f;
        surface.top_seam->SetStartPoint({0.f, 0.f});
        surface.top_seam->SetEndPoint({0.f, seam_h});
        ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, seam_h), surface.top_seam.Get());
    }

    // Ultra-fine triangular optical dither micro-grain eliminates 8-bit gradient banding without visible noise
    ensure_grain_bitmap();
    if (grain_brush_) {
        grain_brush_->SetOpacity(pal_.light ? .010f : .014f);
        ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), grain_brush_.Get());
    }
}

void Renderer::draw_amber_dashboard(
    const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    draw_dashboard_surface(state, layout, artwork);
    auto& dock_material = playback_materials_;
    auto mat_diff = [](Color a, Color b) {
        return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
    };
    if (!dock_material.play || dock_material.light != pal_.light ||
        mat_diff(dock_material.play_top, pal_.play_bg_top) > .002f) {
        dock_material = {};
        dock_material.light = pal_.light;
        dock_material.play_top = pal_.play_bg_top;
        const D2D1_GRADIENT_STOP stops[] = {
            {0.f, D2D1::ColorF(pal_.play_bg_top.r, pal_.play_bg_top.g, pal_.play_bg_top.b, 1.f)},
            {1.f, D2D1::ColorF(pal_.play_bg_bot.r, pal_.play_bg_bot.g, pal_.play_bg_bot.b, 1.f)}};
        ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &collection)))
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}),
                collection.Get(), &dock_material.play);
    }
    auto material_fill = [&](Rect rect, ID2D1LinearGradientBrush* brush, Color fallback, float radius) {
        if (!brush) { fill_rect(rect, fallback, radius); return; }
        brush->SetStartPoint({rect.x, rect.y});
        brush->SetEndPoint({rect.x, rect.bottom()});
        ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rect.x, rect.y, rect.right(), rect.bottom()),
            radius, radius), brush);
    };
    auto button = [&](Rect rect, Icon icon, Command command, bool active = false) {
        if (rect.empty()) return;
        const bool hovered = state.hover_command == command;
        const bool pressed = state.press_command == command;
        const float hover = hover_progress(command, 0, hovered);
        const float r = std::min(rect.w, rect.h) * .5f;
        if (pressed || hover > .01f) {
            fill_rect(rect, pressed ? pal_.row_active : alpha_c(pal_.ink_primary, (pal_.light ? .065f : .085f) * hover), r);
        }
        const float size = std::min(17.5f, std::min(rect.w, rect.h) - 11.f);
        draw_icon(icon, {rect.cx() - size * .5f, rect.cy() - size * .5f, size, size},
                  active ? (pal_.light ? pal_.accent : pal_.accent_bright)
                         : lerp_color(pal_.ink_secondary, pal_.ink_primary, .66f + .34f * hover), 1.7f);
        add_hit(hits, rect, command, 0, 72);
    };

    auto lyrics = [&](Rect viewport, bool immersive) {
        if (viewport.empty()) return;
        if (state.lyrics.empty()) {
            const float clear_bottom = (!immersive && !layout.meter_panel.empty())
                ? std::max(viewport.y + 110.f, layout.meter_panel.y - 16.f)
                : viewport.bottom();
            const float clear_cy = (viewport.y + clear_bottom) * .5f;
            const bool en = is_english_ui(state);
            const bool has_track = !state.playback.track_id.empty();
            draw_text(state.lyrics_searching ? ui_text(en, L"正在获取歌词", L"Searching Lyrics") : ui_text(en, L"暂无歌词", L"No Lyrics"),
                      {viewport.x, clear_cy - (has_track ? 38.f : 14.f), viewport.w, 28.f},
                      has_track ? ui_type::lg : ui_type::base,
                      alpha_c(pal_.ink_muted, has_track ? 1.f : (pal_.light ? .76f : .68f)),
                      400, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (has_track) {
                const wchar_t* search_lbl = ui_text(en, L"搜索歌词", L"Find Lyrics");
                const float tw = measure_text_width(search_lbl, ui_type::base, 600);
                const float pill_w = std::max(128.f, tw + 46.f);
                const Rect search{viewport.cx() - pill_w * .5f, clear_cy + 8.f, pill_w, 36.f};
                const float hover = hover_progress(Command::lyrics_search, 0, state.hover_command == Command::lyrics_search);
                const bool prs = state.press_command == Command::lyrics_search;
                const Rect pill = search.inset(prs ? .5f : 0.f, prs ? .5f : 0.f);
                const float r = pill.h * .5f;
                if (pal_.light) draw_soft_shadow(pill, r, 10.f, 2.f, pal_.shadow_sm_alpha + .04f * hover);
                fill_rect(pill, alpha_c(pal_.accent, pal_.active_pill_bg.a + .08f * hover), r);
                stroke_rect(pill.inset(.5f, .5f), alpha_c(pal_.accent, pal_.active_pill_border.a + .12f * hover), r, 1.f);
                const float sx = pill.cx() - (15.f + 7.f + tw) * .5f;
                draw_icon(Icon::search, {sx, pill.cy() - 7.5f, 15.f, 15.f}, pal_.accent, 1.65f);
                draw_text(search_lbl, {sx + 22.f, pill.y, tw + 4.f, pill.h}, ui_type::base, pal_.accent, 600);
                add_hit(hits, search, Command::lyrics_search, 0, 76);
            }
            return;
        }
        double sweep = 0.0;
        const int active = state.lyrics_synced ? active_lyric_index(state.lyrics,
            std::max(0.0, state.playback.elapsed - state.user_lyric_offset), sweep, state.playback.duration) : -1;
        const float step = layout.lyric_step;
        const float font_scale = responsive_lyric_scale(state, viewport, immersive);
        const auto [target, maximum] = dashboard_lyric_scroll_bounds(state, viewport, step);
        const auto& rows = dashboard_lyric_layout_.rows;
        const float visible_center_h = (!immersive && !layout.meter_panel.empty())
            ? std::max(step, std::min(viewport.bottom(), layout.meter_panel.y + 18.f) - viewport.y)
            : viewport.h;
        const float top_padding = state.lyrics_synced
            ? std::max(0.f, (visible_center_h - step) * (immersive ? .46f : .48f))
            : 0.f;
        auto& motion = dashboard_lyric_motion_;
        const bool reset = snapshot_mode_ || reduced_motion_ || motion.time < 0.0 ||
            motion.track != state.playback.track_id || motion.revision != state.lyrics_revision ||
            motion.height != viewport.h || motion.step != step ||
            std::abs(state.playback.elapsed - motion.playback) > 2.0;
        if (reset) {
            motion.base = target;
            motion.manual = state.lyrics_scroll;
            motion.manual_vel = 0.f;
        } else {
            const float ldt = static_cast<float>(std::clamp(visual_time_ - motion.time, 0.0, .05));
            motion.base += (target - motion.base) * (1.f - std::exp(-12.f * ldt));
            // Critically-damped spring smoothing for manual wheel lyric scrolling
            const float mx0 = motion.manual - state.lyrics_scroll;
            if (std::abs(mx0) > .2f || std::abs(motion.manual_vel) > 4.f) {
                constexpr float kLyricOmega = 16.5f;
                const float e = std::exp(-kLyricOmega * ldt);
                const float c2 = motion.manual_vel + kLyricOmega * mx0;
                motion.manual = state.lyrics_scroll + (mx0 + c2 * ldt) * e;
                motion.manual_vel = (c2 - kLyricOmega * (mx0 + c2 * ldt)) * e;
            } else {
                motion.manual = state.lyrics_scroll;
                motion.manual_vel = 0.f;
            }
        }
        if (std::abs(target - motion.base) < .15f) motion.base = target;
        else visual_animation_ = true;
        if (std::abs(state.lyrics_scroll - motion.manual) < .2f && std::abs(motion.manual_vel) <= 4.f) {
            motion.manual = state.lyrics_scroll;
            motion.manual_vel = 0.f;
        } else {
            visual_animation_ = true;
        }
        motion.time = visual_time_;
        motion.playback = state.playback.elapsed;
        motion.track = state.playback.track_id;
        motion.revision = state.lyrics_revision;
        motion.height = viewport.h;
        motion.step = step;
        const float scroll = std::clamp(motion.base + motion.manual, 0.f, maximum);
        const auto first_row = std::lower_bound(rows.begin(), rows.end(), scroll - top_padding,
            [](const auto& row, float value) { return row.top + row.height < value; });
        const size_t first = static_cast<size_t>(first_row - rows.begin());
        const size_t hit_start = hits.size();
        Rect visual_vp = viewport;
        if (!immersive && !layout.meter_panel.empty()) {
            const float meter_top = !layout.spectrum_plot.empty() ? layout.spectrum_plot.y : layout.meter_panel.y;
            visual_vp.h = std::max(0.f, std::min(viewport.bottom(), meter_top - 6.f) - viewport.y);
        }
        ID2D1LinearGradientBrush* active_mask = nullptr;
        if (immersive) {
            if (!dashboard_surface_.focus_lyric_mask) {
                const D2D1_GRADIENT_STOP fstops[] = {
                    {0.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                    {.13f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {.86f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {1.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                };
                ComPtr<ID2D1GradientStopCollection> collection;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(fstops, 4, &collection))) {
                    ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &dashboard_surface_.focus_lyric_mask);
                }
            }
            active_mask = dashboard_surface_.focus_lyric_mask.Get();
        } else {
            if (!lyric_mask_brush_ || !lyric_mask_dashboard_) {
                lyric_mask_brush_.Reset();
                const D2D1_GRADIENT_STOP stops[] = {
                    {0.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                    {.12f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {.80f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {.92f, D2D1::ColorF(1.f, 1.f, 1.f, .36f)},
                    {1.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                };
                ComPtr<ID2D1GradientStopCollection> collection;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 5, &collection)) &&
                    SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &lyric_mask_brush_))) {
                    lyric_mask_dashboard_ = true;
                }
            }
            active_mask = lyric_mask_brush_.Get();
        }
        if (active_mask) {
            active_mask->SetStartPoint({0.f, visual_vp.y});
            active_mask->SetEndPoint({0.f, visual_vp.bottom()});
        }
        ctx_->PushLayer(D2D1::LayerParameters(
            D2D1::RectF(visual_vp.x, visual_vp.y, visual_vp.right(), visual_vp.bottom()), nullptr,
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f, active_mask), nullptr);
        const bool leading_align = immersive && !layout.stage_art.empty();
        const DWRITE_TEXT_ALIGNMENT lyric_align = leading_align ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER;
        auto text_block = [&](std::wstring_view text, Rect rect, float size, Color color, unsigned weight, float sweep_pos = -1.f, bool has_words = false) {
            const bool want_sweep = sweep_pos >= 0.f && sweep_pos <= 1.f && !text.empty();
            ComPtr<IDWriteTextLayout> block;
            DWRITE_TEXT_METRICS m{};
            bool has_metrics = false;
            bool use_per_char_sweep = false;
            if (want_sweep && has_words) {
                use_per_char_sweep = true;
            } else {
                block = make_text_layout(text, rect.w, rect.h, size, weight,
                                         lyric_align, false, true, false, true);
                if (!block) return;
                if (want_sweep) {
                    block->GetMetrics(&m);
                    has_metrics = true;
                    use_per_char_sweep = (m.lineCount > 1);
                }
            }
            if (want_sweep) {
                const Color swept = pal_.light
                    ? lerp_oklab(pal_.ink_primary, pal_.accent, .18f)
                    : alpha_c(lerp_oklab(rgba(0xfd, 0xfb, 0xf7), pal_.accent_bright, .12f), .99f);
                const Color remain = pal_.light
                    ? alpha_c(lerp_oklab(pal_.ink_primary, pal_.accent, .06f), .42f)
                    : alpha_c(rgba(0xee, 0xeb, 0xe6), .42f);
                // Multi-line wrapped lyrics or enhanced word-timed lyrics use per-character DirectWrite drawing effects
                // so wrapped lines sweep cleanly line-by-line rather than sweeping stacked lines simultaneously.
                if (use_per_char_sweep) {
                    auto& sw = active_lyric_sweep_;
                    if (!sw.swept_brush) ctx_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &sw.swept_brush);
                    if (!sw.partial_brush) ctx_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &sw.partial_brush);
                    if (!sw.remain_brush) ctx_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &sw.remain_brush);
                    if (sw.swept_brush && sw.partial_brush && sw.remain_brush) {
                        sw.swept_brush->SetColor(D2D1::ColorF(swept.r, swept.g, swept.b, swept.a));
                        sw.remain_brush->SetColor(D2D1::ColorF(remain.r, remain.g, remain.b, remain.a));
                        const bool need_rebuild = !sw.layout || sw.text != text ||
                            std::abs(sw.w - rect.w) > 0.5f || std::abs(sw.h - rect.h) > 0.5f ||
                            std::abs(sw.size - size) > 0.05f || sw.weight != weight || sw.align != lyric_align;
                        if (need_rebuild) {
                            sw.layout.Reset();
                            const bool use_lyric = !lyric_family_.empty();
                            const auto& fam = use_lyric ? lyric_family_ : sans_family_;
                            ComPtr<IDWriteTextFormat> fmt;
                            if (SUCCEEDED(dwrite_->CreateTextFormat(fam.c_str(), nullptr,
                                    static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt))) {
                                fmt->SetTextAlignment(lyric_align);
                                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                                fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, size * 1.28f, size * 1.00f);
                                if (SUCCEEDED(dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt.Get(),
                                                          std::max(1.f, rect.w), std::max(1.f, rect.h), &sw.layout)) &&
                                    sw.layout) {
                                    ComPtr<IDWriteTextLayout1> layout1;
                                    if (SUCCEEDED(sw.layout.As(&layout1))) {
                                        DWRITE_TEXT_RANGE full{0u, static_cast<UINT32>(text.size())};
                                        layout1->SetCharacterSpacing(0.12f, 0.16f, 0.f, full);
                                    }
                                    if (!use_lyric && !cjk_family_.empty()) {
                                        const auto is_cjk = [](wchar_t ch) {
                                            return (ch >= 0x2e80 && ch <= 0x9fff) || (ch >= 0xf900 && ch <= 0xfaff) ||
                                                   (ch >= 0xac00 && ch <= 0xd7af) || (ch >= 0xff00 && ch <= 0xffef);
                                        };
                                        for (size_t s = 0; s < text.size();) {
                                            if (!is_cjk(text[s])) { ++s; continue; }
                                            size_t e = s + 1;
                                            while (e < text.size() && is_cjk(text[e])) ++e;
                                            sw.layout->SetFontFamilyName(cjk_family_.c_str(),
                                                {static_cast<UINT32>(s), static_cast<UINT32>(e - s)});
                                            s = e;
                                        }
                                    }
                                    balance_lyric_layout(sw.layout.Get(), text, rect.w, size, lyric_align);
                                }
                            }
                            sw.text.assign(text);
                            sw.w = rect.w;
                            sw.h = rect.h;
                            sw.size = size;
                            sw.weight = weight;
                            sw.align = lyric_align;
                        }
                        if (sw.layout) {
                            const UINT32 total_chars = static_cast<UINT32>(text.size());
                            const float exact = std::clamp(sweep_pos * static_cast<float>(total_chars), 0.f, static_cast<float>(total_chars));
                            UINT32 full_lit = std::min<UINT32>(static_cast<UINT32>(std::floor(exact)), total_chars);
                            if (full_lit > 0 && full_lit < total_chars &&
                                text[full_lit] >= 0xDC00 && text[full_lit] <= 0xDFFF &&
                                text[full_lit - 1] >= 0xD800 && text[full_lit - 1] <= 0xDBFF) {
                                --full_lit;
                            }
                            const float frac = exact - static_cast<float>(full_lit);
                            const Color mid = lerp_color(remain, swept, std::clamp(frac, 0.f, 1.f));
                            sw.partial_brush->SetColor(D2D1::ColorF(mid.r, mid.g, mid.b, mid.a));
                            if (full_lit > 0) sw.layout->SetDrawingEffect(sw.swept_brush.Get(), {0u, full_lit});
                            UINT32 rem_start = full_lit;
                            if (full_lit < total_chars && frac > 0.02f) {
                                const UINT32 part_len = (full_lit + 1u < total_chars &&
                                    text[full_lit] >= 0xD800 && text[full_lit] <= 0xDBFF &&
                                    text[full_lit + 1u] >= 0xDC00 && text[full_lit + 1u] <= 0xDFFF) ? 2u : 1u;
                                sw.layout->SetDrawingEffect(sw.partial_brush.Get(), {full_lit, part_len});
                                rem_start = full_lit + part_len;
                            }
                            if (rem_start < total_chars) {
                                sw.layout->SetDrawingEffect(sw.remain_brush.Get(), {rem_start, total_chars - rem_start});
                            }
                            const float sw_draw_x = rect.x + (lyric_align == DWRITE_TEXT_ALIGNMENT_CENTER
                                ? std::max(0.f, (rect.w - sw.layout->GetMaxWidth()) * .5f) : 0.f);
                            ctx_->DrawTextLayout(D2D1::Point2F(sw_draw_x, rect.y), sw.layout.Get(), sw.remain_brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            return;
                        }
                    }
                }
                if (!block) {
                    block = make_text_layout(text, rect.w, rect.h, size, weight,
                                             lyric_align, false, true, false, true);
                    if (!block) return;
                }
                if (!has_metrics) {
                    block->GetMetrics(&m);
                }
                const float draw_x = rect.x + (lyric_align == DWRITE_TEXT_ALIGNMENT_CENTER
                    ? std::max(0.f, (rect.w - block->GetMaxWidth()) * .5f) : 0.f);
                const float x0 = draw_x + m.left;
                const float w_text = std::max(8.f, m.width);
                const float s_lo = std::clamp(sweep_pos - .06f, 0.f, .94f);
                const float s_hi = std::clamp(sweep_pos + .09f, s_lo + .03f, 1.f);
                auto cdiff = [](Color a, Color b) {
                    return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
                };
                if (!lyric_sweep_brush_ || lyric_sweep_light_ != pal_.light ||
                    cdiff(lyric_sweep_accent_, pal_.accent) > .003f ||
                    cdiff(lyric_sweep_ink_, pal_.ink_primary) > .003f) {
                    lyric_sweep_brush_.Reset();
                    lyric_sweep_light_ = pal_.light;
                    lyric_sweep_accent_ = pal_.accent;
                    lyric_sweep_ink_ = pal_.ink_primary;
                    const D2D1_GRADIENT_STOP stops[] = {
                        {0.f, D2D1::ColorF(swept.r, swept.g, swept.b, swept.a)},
                        {1.f, D2D1::ColorF(remain.r, remain.g, remain.b, remain.a)},
                    };
                    ComPtr<ID2D1GradientStopCollection> coll;
                    if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &coll))) {
                        ctx_->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties({0.f, 0.f}, {1.f, 0.f}), coll.Get(), &lyric_sweep_brush_);
                    }
                }
                if (lyric_sweep_brush_) {
                    lyric_sweep_brush_->SetStartPoint({x0 + w_text * s_lo, rect.cy()});
                    lyric_sweep_brush_->SetEndPoint({x0 + w_text * s_hi, rect.cy()});
                    ctx_->DrawTextLayout(D2D1::Point2F(draw_x, rect.y), block.Get(), lyric_sweep_brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    return;
                }
            }
            const float draw_x = rect.x + (lyric_align == DWRITE_TEXT_ALIGNMENT_CENTER
                ? std::max(0.f, (rect.w - block->GetMaxWidth()) * .5f) : 0.f);
            solid_->SetColor(D2D1::ColorF(color.r, color.g, color.b, color.a));
            ctx_->DrawTextLayout(D2D1::Point2F(draw_x, rect.y), block.Get(), solid_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        };
        const Color active_ink = pal_.light
            ? lerp_oklab(pal_.ink_primary, pal_.accent, .16f)
            : alpha_c(lerp_oklab(rgba(0xfd, 0xfb, 0xf7), pal_.accent_bright, .10f), .98f);
        const Color active_trans_ink = pal_.light
            ? lerp_oklab(pal_.ink_secondary, pal_.accent, .24f)
            : lerp_oklab(rgba(0xe4, 0xdf, 0xd8), pal_.accent_bright, .24f);
        const Color inactive_base = pal_.light
            ? lerp_oklab(pal_.ink_primary, pal_.accent, .06f)
            : lerp_oklab(pal_.ink_primary, pal_.accent_bright, .08f);
        const Color inactive_trans_base = pal_.light
            ? lerp_oklab(pal_.ink_secondary, pal_.accent, .10f)
            : lerp_oklab(pal_.ink_primary, pal_.accent_bright, .14f);
        for (size_t index = first; index < rows.size(); ++index) {
            const auto& measured = rows[index];
            const auto& line = state.lyrics[index];
            const bool current = static_cast<int>(index) == active;
            const bool hovered = state.hover_command == Command::lyric_seek && state.hover_index == index;
            const float hover_p = hover_progress(Command::lyric_seek, index + 100000u, hovered);
            Rect row{viewport.x, viewport.y + top_padding + measured.top - scroll, viewport.w, measured.height - 2.f};
            if (row.y >= visual_vp.bottom()) break;
            if (hover_p > .01f && !current) {
                const Rect hpill = row.inset(0.f, immersive ? 4.f : 1.f);
                const float hr = immersive ? 14.f : ui_radius::sm;
                fill_rect(hpill, alpha_c(pal_.light ? rgba(0xff, 0xff, 0xff) : pal_.ink_primary,
                    (pal_.light ? .42f : .065f) * hover_p), hr);
                if (immersive) {
                    stroke_rect(hpill.inset(.5f, .5f),
                        alpha_c(pal_.light ? pal_.ink_primary : rgba(0xff, 0xfb, 0xf2), (pal_.light ? .08f : .12f) * hover_p), hr, .85f);
                }
            }
            const bool has_romaji = state.show_lyric_romaji && !line.romaji.empty();
            const bool translated = state.show_lyric_trans && !line.trans.empty();
            const float trans_gap = immersive ? 6.5f : 3.5f;
            const float romaji_gap = immersive ? 3.f : 2.f;
            const float emphasis = hover_progress(Command::lyric_seek, index, current);
            // Quantize animated immersive font sizes to 0.5px steps to avoid thrashing DirectWrite TextFormat/TextLayout caches.
            const float raw_size = immersive
                ? (26.f + 12.f * emphasis) * font_scale
                : (current ? 17.5f : 13.8f) * font_scale;
            const float size = immersive ? std::round(raw_size * 2.f) * .5f : raw_size;
            const float raw_trans_sz = immersive ? (16.5f + 2.5f * emphasis) * font_scale : (13.0f * font_scale);
            const float trans_sz = immersive ? std::round(raw_trans_sz * 2.f) * .5f : raw_trans_sz;
            // Scale measured line height proportionally for both incoming AND outgoing immersive lines so decaying lines never clip or overlap translations.
            const float measured_orig_base = (immersive && current) ? (38.f * font_scale) : (26.f * font_scale);
            const float measured_trans_base = (immersive && current) ? (19.f * font_scale) : (16.5f * font_scale);
            const float orig_scale_ratio = immersive ? (size / std::max(1.f, measured_orig_base)) : 1.f;
            const float trans_scale_ratio = immersive ? (trans_sz / std::max(1.f, measured_trans_base)) : 1.f;
            const float drawn_orig_h = immersive ? std::ceil(measured.original * orig_scale_ratio) : measured.original;
            const float drawn_trans_h = immersive ? std::ceil(measured.translation * trans_scale_ratio) : measured.translation;
            const float drawn_content_h = drawn_orig_h +
                (has_romaji ? measured.romaji + romaji_gap : 0.f) +
                (translated ? drawn_trans_h + trans_gap : 0.f);
            const float text_y = row.y + (row.h - drawn_content_h) * .5f;
            const float pad_x = immersive ? 18.f : 0.f;
            const int signed_dist = active >= 0 ? (static_cast<int>(index) - active) : 1;
            const float distance = static_cast<float>(std::abs(signed_dist));
            const float past_dim = (immersive && signed_dist < 0) ? .84f : 1.f;
            const float base_inactive_alpha = immersive
                ? (distance <= 1.1f ? .54f : distance <= 2.1f ? .36f : distance <= 3.1f ? .24f : .15f) * past_dim
                : (distance <= 1.1f ? pal_.lyric_near_alpha
                   : distance <= 2.1f ? pal_.lyric_mid_alpha
                   : pal_.lyric_far_alpha);
            const float trans_alpha = immersive
                ? (distance <= 1.1f ? .46f : distance <= 2.1f ? .31f : distance <= 3.1f ? .20f : .13f) * past_dim
                : (distance <= 1.1f ? pal_.lyric_trans_near_alpha : pal_.lyric_trans_far_alpha);
            const Color inactive = alpha_c(inactive_base,
                std::min(.94f, base_inactive_alpha + .28f * hover_p));
            const float time_reserve = (immersive && state.lyrics_synced && hover_p > .05f && !current && row.w >= 260.f) ? 56.f : 0.f;
            const float text_w = std::max(10.f, row.w - pad_x * 2.f - time_reserve);
            // Soft atmospheric focus halo gently illuminating the active lyric line
            if (emphasis > .15f && dashboard_surface_.lyric_active_glow && !line.orig.empty()) {
                const float glow_cx = leading_align ? (row.x + pad_x + std::min(text_w * .38f, 220.f)) : row.cx();
                const float glow_cy = text_y + drawn_content_h * .48f;
                const float glow_rx = std::max(80.f, text_w * (immersive ? .56f : .62f));
                const float glow_ry = std::max(28.f, drawn_content_h * (immersive ? 1.10f : 1.35f));
                dashboard_surface_.lyric_active_glow->SetCenter({glow_cx, glow_cy});
                dashboard_surface_.lyric_active_glow->SetRadiusX(glow_rx);
                dashboard_surface_.lyric_active_glow->SetRadiusY(glow_ry);
                dashboard_surface_.lyric_active_glow->SetOpacity((pal_.light ? .42f : .56f) * emphasis);
                ctx_->FillRectangle(D2D1::RectF(glow_cx - glow_rx, glow_cy - glow_ry,
                    glow_cx + glow_rx, glow_cy + glow_ry), dashboard_surface_.lyric_active_glow.Get());
                dashboard_surface_.lyric_active_glow->SetOpacity(1.f);
            }
            const bool do_sweep = current && state.lyrics_synced && emphasis > .5f &&
                !snapshot_mode_ && !reduced_motion_ && state.playback.playing;
            text_block(line.orig, {row.x + pad_x, text_y, text_w, drawn_orig_h + 4.f},
                       size, lerp_color(inactive, active_ink, emphasis), current ? 600 : (immersive ? 500 : 400),
                       do_sweep ? static_cast<float>(std::clamp(sweep, 0.0, 1.0)) : -1.f, !line.words.empty());
            float sub_y = text_y + drawn_orig_h;
            if (has_romaji) {
                sub_y += romaji_gap;
                text_block(line.romaji, {row.x + pad_x, sub_y, text_w, measured.romaji + 2.f},
                    (immersive ? 14.5f : 11.8f) * font_scale,
                    lerp_color(alpha_c(pal_.ink_muted, std::min(.86f, trans_alpha + .28f * hover_p)), alpha_c(pal_.ink_secondary, .78f), emphasis), 400);
                sub_y += measured.romaji;
            }
            if (translated) {
                sub_y += trans_gap;
                text_block(line.trans, {row.x + pad_x, sub_y, text_w, drawn_trans_h + 4.f},
                    trans_sz,
                    lerp_color(alpha_c(inactive_trans_base, std::min(.92f, trans_alpha + .26f * hover_p)),
                               alpha_c(active_trans_ink, pal_.light ? .80f : .74f), emphasis),
                    immersive && current ? 500 : 400);
            }
            if (time_reserve > 0.f && line.time >= 0.0) {
                const Rect tr{row.right() - pad_x - 46.f, text_y + 2.f, 46.f, 22.f};
                draw_text(format_time(line.time), tr, 11.5f,
                    alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, .86f * hover_p),
                    600, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
            }
            if (state.lyrics_synced) add_hit(hits, row, Command::lyric_seek, index, current ? 35 : 28);
        }
        // Subtle 3-dot breathing interlude indicator in live immersive lyrics only when there is generous vertical breathing room
        if (immersive && !snapshot_mode_ && state.lyrics_synced && state.playback.playing && !state.playback.paused && !state.lyrics.empty()) {
            const double lyric_t = std::max(0.0, state.playback.elapsed - state.user_lyric_offset);
            const bool pre_intro = lyric_t + 1.5 < state.lyrics.front().time && state.lyrics.front().time >= 4.0;
            bool mid_interlude = false;
            if (!pre_intro && active >= 0 && static_cast<size_t>(active + 1) < state.lyrics.size()) {
                const double gap = state.lyrics[static_cast<size_t>(active + 1)].time - state.lyrics[static_cast<size_t>(active)].time;
                if (gap >= 10.0 && lyric_t >= state.lyrics[static_cast<size_t>(active)].time + 5.0 &&
                    lyric_t + 1.5 < state.lyrics[static_cast<size_t>(active + 1)].time) {
                    mid_interlude = true;
                }
            }
            if (pre_intro || mid_interlude) {
                const float dot_y = pre_intro
                    ? std::max(viewport.y + 18.f, viewport.y + top_padding - 26.f)
                    : std::min(visual_vp.bottom() - 16.f, viewport.y + top_padding + rows[static_cast<size_t>(active)].top + rows[static_cast<size_t>(active)].height - scroll - 3.f);
                const float phase = reduced_motion_ ? 0.f : static_cast<float>(visual_time_ * 2.2);
                const float dot_base_x = leading_align ? (viewport.x + 28.f) : viewport.cx();
                for (int d = 0; d < 3; ++d) {
                    const float pulse = reduced_motion_ ? .55f : (.28f + .50f * (.5f + .5f * std::sin(phase - d * .85f)));
                    const float r_dot = 1.9f + pulse * .75f;
                    fill_circle(dot_base_x + (leading_align ? d * 12.f : (d - 1) * 12.f), dot_y, r_dot, alpha_c(pal_.accent, pulse));
                }
                if (!reduced_motion_) visual_animation_ = true;
            }
        }
        ctx_->PopLayer();
        Rect lyric_input = viewport;
        if (!immersive && !layout.meter_panel.empty())
            lyric_input.h = std::max(0.f, std::min(viewport.bottom(), layout.meter_panel.y - 4.f) - viewport.y);
        clip_hits(hits, hit_start, lyric_input);
        if (state.lyrics_synced && state.amber_lyric_browse_until > state.visual_time) {
            const Rect follow{viewport.right() - 36.f, lyric_input.bottom() - 36.f, 32.f, 32.f};
            draw_dashboard_locate_button(follow, Command::lyric_follow, state, hits);
        }
        // Non-intrusive floating timing offset pill: appears when offset != 0 or hovering top lyrics bar
        if (state.lyrics_synced && !state.lyrics.empty()) {
            Rect offset_pill{};
            if (immersive && layout.width >= 420.f) {
                if (!layout.stage_art.empty()) {
                    offset_pill = {viewport.cx() - 58.f, 22.f, 116.f, 28.f};
                } else {
                    offset_pill = {viewport.right() - 120.f, std::max(viewport.y + 4.f, viewport.bottom() - 32.f), 116.f, 28.f};
                }
            } else if (!immersive && !layout.lyrics_header.empty() && layout.lyrics_header.w >= 168.f) {
                offset_pill = {layout.lyrics_header.x + 12.f, std::round(layout.lyrics_header.cy() - 13.f), 112.f, 26.f};
            }
            if (!offset_pill.empty()) {
                const bool has_offset = std::abs(state.user_lyric_offset) >= 0.05;
                const bool hover_bar = !snapshot_mode_ && (offset_pill.inset(-14.f, -10.f).contains(state.mouse_x, state.mouse_y) ||
                    (!immersive && layout.lyrics_header.contains(state.mouse_x, state.mouse_y)) ||
                    state.hover_command == Command::lyric_offset_earlier ||
                    state.hover_command == Command::lyric_offset_later ||
                    state.hover_command == Command::lyric_offset_reset);
                if (has_offset || hover_bar) {
                    const float pr = offset_pill.h * .5f;
                    draw_glass_capsule(offset_pill, pr, hover_bar ? .65f : .25f, false, has_offset, hover_bar ? .92f : .72f);
                    const float btn_w = 28.f;
                    const Rect minus_r{offset_pill.x, offset_pill.y, btn_w, offset_pill.h};
                    const Rect mid_r{offset_pill.x + btn_w, offset_pill.y, offset_pill.w - btn_w * 2.f, offset_pill.h};
                    const Rect plus_r{offset_pill.right() - btn_w, offset_pill.y, btn_w, offset_pill.h};
                    const bool m_hov = state.hover_command == Command::lyric_offset_earlier;
                    const bool r_hov = state.hover_command == Command::lyric_offset_reset;
                    const bool p_hov = state.hover_command == Command::lyric_offset_later;
                    if (m_hov) fill_rect(minus_r.inset(2.f, 2.f), alpha_c(pal_.ink_primary, pal_.light ? .08f : .12f), pr - 2.f);
                    if (p_hov) fill_rect(plus_r.inset(2.f, 2.f), alpha_c(pal_.ink_primary, pal_.light ? .08f : .12f), pr - 2.f);
                    if (r_hov && has_offset) fill_rect(mid_r.inset(1.f, 2.f), alpha_c(pal_.ink_primary, pal_.light ? .06f : .10f), 6.f);
                    const Color m_ink = m_hov ? pal_.ink_primary : alpha_c(pal_.ink_secondary, .88f);
                    const Color p_ink = p_hov ? pal_.ink_primary : alpha_c(pal_.ink_secondary, .88f);
                    draw_line(minus_r.cx() - 4.f, minus_r.cy(), minus_r.cx() + 4.f, minus_r.cy(), m_ink, 1.45f);
                    draw_line(plus_r.cx() - 4.f, plus_r.cy(), plus_r.cx() + 4.f, plus_r.cy(), p_ink, 1.45f);
                    draw_line(plus_r.cx(), plus_r.cy() - 4.f, plus_r.cx(), plus_r.cy() + 4.f, p_ink, 1.45f);
                    wchar_t off_txt[24]{};
                    if (has_offset) std::swprintf(off_txt, std::size(off_txt), L"%+.1fs", state.user_lyric_offset);
                    else std::swprintf(off_txt, std::size(off_txt), L"0.0s");
                    const Color txt_ink = has_offset
                        ? (pal_.light ? pal_.accent : pal_.accent_bright)
                        : alpha_c(pal_.ink_secondary, .78f);
                    draw_text(off_txt, mid_r, 11.5f, txt_ink, has_offset ? 600 : 500,
                        DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                    add_hit(hits, minus_r, Command::lyric_offset_earlier, 0, 74);
                    add_hit(hits, mid_r, Command::lyric_offset_reset, 0, 74);
                    add_hit(hits, plus_r, Command::lyric_offset_later, 0, 74);
                }
            }
        }
    };

    // Shared audiophile 180g collector Vinyl-Peek Disc helper (balanced moderate proportions across Wall, Detail & Focus Lyrics)
    auto draw_vinyl_peek = [&](Rect cover, float peek, bool spinning) {
        if (peek < 5.f || cover.h < 60.f) return;
        const float disc_r = cover.h * .415f;
        draw_vinyl_peek_disc(cover, peek, disc_r, 1.f, spinning, state);
    };

    const bool full_lyrics = state.amber_focus_lyrics;
    if (!full_lyrics) {

    const bool library_overlay = layout.width < kAmberRailWidth && state.drawer_open;
    auto draw_library = [&] {
        if (library_overlay) {
            const bool full_bleed = layout.playlist_panel.w >= layout.width - 1.f;
            if (!full_bleed) {
                fill_rect({0.f, 0.f, layout.width, layout.dock.y},
                    rgba(0, 0, 0, pal_.light ? .18f : .42f));
                add_hit(hits, {0.f, 0.f, layout.width, layout.dock.y}, Command::toggle_sidebar, 0, 10);
                draw_soft_shadow(layout.playlist_panel, ui_radius::lg, 28.f, 6.f, pal_.light ? .18f : .46f);
                fill_rect(layout.playlist_panel, pal_.surface_base, ui_radius::lg);
                stroke_rect(layout.playlist_panel.inset(.5f, .5f), pal_.ring_hairline, ui_radius::lg, 1.f);
            } else {
                fill_rect(layout.playlist_panel, pal_.surface_base, 0.f);
            }
        }
        add_hit(hits, layout.playlist_panel, Command::none, 0, 20);

        // Left Sidebar Footer: unified global Settings anchor (subtle frosted disc at rest, blooms on hover)
        if (!layout.dock_settings.empty()) {
            const Rect rect = layout.dock_settings;
            const float hv = hover_progress(Command::amber_preferences, 0, state.hover_command == Command::amber_preferences);
            const bool prs = state.press_command == Command::amber_preferences;
            const Rect disc = rect.inset(prs ? .6f : (-0.3f * hv), prs ? .6f : (-0.3f * hv));
            const float r = disc.h * .5f;
            if (hv > .03f) draw_soft_shadow(disc, r, 8.f, 1.5f, (pal_.light ? .05f : .12f) * hv);
            draw_glass_capsule(disc, r, hv, prs, false, prs ? .92f : (.42f + .56f * hv));
            const float sz = 18.f;
            draw_icon(Icon::settings, {disc.cx() - sz * .5f, disc.cy() - sz * .5f, sz, sz},
                lerp_color(pal_.ink_secondary, pal_.ink_primary, .52f + .48f * hv), 1.6f);
            add_hit(hits, rect, Command::amber_preferences, 0, 72);
        }

        if (layout.rail) {
            if (!layout.sidebar_toggle.empty()) {
                const Rect rect = layout.sidebar_toggle;
                const bool hovered = state.hover_command == Command::toggle_sidebar;
                const bool pressed = state.press_command == Command::toggle_sidebar;
                const float hv = hover_progress(Command::toggle_sidebar, 0, hovered);
                const Rect disc = rect.inset(pressed ? .6f : (-0.3f * hv), pressed ? .6f : (-0.3f * hv));
                draw_glass_capsule(disc, disc.h * .5f, hv, pressed, false, pressed ? .96f : (.58f + .42f * hv));
                const float sz = 19.5f;
                draw_icon(Icon::sidebar_expand, {disc.cx() - sz * .5f, disc.cy() - sz * .5f, sz, sz},
                    lerp_color(pal_.ink_secondary, pal_.ink_primary, .76f + .24f * hv), 1.7f);
                add_hit(hits, rect, Command::toggle_sidebar, 0, 72);
            }
            if (!layout.search_btn.empty()) {
                const Rect rect = layout.search_btn;
                const bool hovered = state.hover_command == Command::open_search;
                const bool pressed = state.press_command == Command::open_search;
                const float hv = hover_progress(Command::open_search, 0, hovered);
                const Rect disc = rect.inset(pressed ? .6f : (-0.3f * hv), pressed ? .6f : (-0.3f * hv));
                const float r = disc.h * .5f;
                draw_glass_capsule(disc, r, hv, pressed, state.search_open,
                    state.search_open ? (.76f + .24f * hv) : (pressed ? .92f : (.40f + .56f * hv)));
                const float sz = 17.f;
                draw_icon(Icon::search, {disc.cx() - sz * .5f, disc.cy() - sz * .5f, sz, sz},
                    state.search_open ? (pal_.light ? pal_.accent : pal_.accent_bright)
                                      : lerp_color(pal_.ink_secondary, pal_.ink_primary, .58f + .42f * hv), 1.65f);
                add_hit(hits, rect, Command::open_search, 0, 72);
            }
            if (!layout.playlist_add_btn.empty()) {
                const Rect rect = layout.playlist_add_btn;
                const bool hovered = state.hover_command == Command::open_new_playlist;
                const bool pressed = state.press_command == Command::open_new_playlist;
                const float hv = hover_progress(Command::open_new_playlist, 0, hovered);
                const Rect disc = rect.inset(pressed ? .6f : (-0.3f * hv), pressed ? .6f : (-0.3f * hv));
                const float r = disc.h * .5f;
                draw_glass_capsule(disc, r, hv, pressed, state.creating_playlist,
                    state.creating_playlist ? (.76f + .24f * hv) : (pressed ? .92f : (.40f + .56f * hv)));
                const float sz = 17.5f;
                draw_icon(Icon::plus, {disc.cx() - sz * .5f, disc.cy() - sz * .5f, sz, sz},
                    state.creating_playlist ? (pal_.light ? pal_.accent : pal_.accent_bright)
                                            : lerp_color(pal_.ink_secondary, pal_.ink_primary, .58f + .42f * hv), 1.65f);
                add_hit(hits, rect, Command::open_new_playlist, 0, 72);
            }
            if (!layout.playlist_add_btn.empty()) {
                const float sep_y = layout.playlist_add_btn.bottom() + 6.5f;
                fill_rect({layout.sidebar_toggle.cx() - 10.f, sep_y, 20.f, 1.f},
                    alpha_c(pal_.ink_primary, pal_.light ? .08f : .10f), .5f);
            }
        } else {
            if (!layout.sidebar_toggle.empty()) {
                const Rect tog = layout.sidebar_toggle;
                const bool hovered = state.hover_command == Command::toggle_sidebar;
                const bool pressed = state.press_command == Command::toggle_sidebar;
                const float hv = hover_progress(Command::toggle_sidebar, 0, hovered);
                if (pressed || hv > .01f) {
                    draw_glass_capsule(tog, tog.h * .5f, hv, pressed, false, pressed ? .90f : (.62f * hv));
                }
                const float ic_sz = 19.f;
                const Color fg = lerp_color(pal_.ink_secondary, pal_.ink_primary, .62f + .38f * hv);
                draw_icon(Icon::sidebar, {tog.x + 6.f, tog.cy() - ic_sz * .5f, ic_sz, ic_sz}, fg, 1.6f);
                draw_text(ui_text(state, L"播放列表", L"Playlists"), {tog.x + 31.f, tog.y, std::max(24.f, tog.w - 33.f), tog.h},
                    14.f, pal_.ink_primary, 600);
                add_hit(hits, tog, Command::toggle_sidebar, 0, 72);
            }
            if (!layout.search_btn.empty()) {
                const Rect pill = layout.search_btn;
                const bool hovered = state.hover_command == Command::open_search;
                const bool pressed = state.press_command == Command::open_search;
                const float hv = hover_progress(Command::open_search, 0, hovered);
                const Rect disc = pill.inset(pressed ? .5f : (-0.25f * hv), pressed ? .5f : (-0.25f * hv));
                const float r = disc.h * .5f;
                draw_glass_capsule(disc, r, hv, pressed, state.search_open,
                    state.search_open ? (.76f + .24f * hv) : (pressed ? .92f : (.42f + .56f * hv)));
                const Color fg = state.search_open
                    ? (pal_.light ? pal_.accent : pal_.accent_bright)
                    : lerp_color(pal_.ink_secondary, pal_.ink_primary, .54f + .46f * hv);
                const float ic_sz = 15.5f;
                draw_icon(Icon::search, {disc.cx() - ic_sz * .5f, disc.cy() - ic_sz * .5f, ic_sz, ic_sz}, fg, 1.65f);
                add_hit(hits, pill, Command::open_search, 0, 72);
            }
            if (!layout.playlist_add_btn.empty()) {
                const Rect pill = layout.playlist_add_btn;
                const bool hovered = state.hover_command == Command::open_new_playlist;
                const bool pressed = state.press_command == Command::open_new_playlist;
                const float hv = hover_progress(Command::open_new_playlist, 0, hovered);
                const Rect disc = pill.inset(pressed ? .5f : (-0.25f * hv), pressed ? .5f : (-0.25f * hv));
                const float r = disc.h * .5f;
                draw_glass_capsule(disc, r, hv, pressed, state.creating_playlist,
                    state.creating_playlist ? (.76f + .24f * hv) : (pressed ? .92f : (.42f + .56f * hv)));
                const Color fg = state.creating_playlist
                    ? (pal_.light ? pal_.accent : pal_.accent_bright)
                    : lerp_color(pal_.ink_secondary, pal_.ink_primary, .54f + .46f * hv);
                const float ic_sz = 16.5f;
                draw_icon(Icon::plus, {disc.cx() - ic_sz * .5f, disc.cy() - ic_sz * .5f, ic_sz, ic_sz}, fg, 1.65f);
                add_hit(hits, pill, Command::open_new_playlist, 0, 72);
            }
        }

        // Clean editorial Favorites ("我喜欢") nav item harmonized with the floating Playlist Navigation Card
        if (!layout.playlist_favorites.empty()) {
            const Rect fav = layout.playlist_favorites;
            const bool fav_active = state.favorites_view;
            const bool fav_hov = state.hover_command == Command::toggle_favorites_view;
            const bool fav_prs = state.press_command == Command::toggle_favorites_view;
            const float fh = hover_progress(Command::toggle_favorites_view, 0, fav_hov);
            if (layout.rail) {
                const float r = fav.h * .5f;
                fill_rect(fav, fav_active
                    ? alpha_c(pal_.heart, pal_.light ? .16f : .22f)
                    : (fav_prs ? pal_.row_active : alpha_c(pal_.heart, (pal_.light ? .08f : .10f) + .06f * fh)), r);
                if (fav_active || fh > .04f) {
                    stroke_rect(fav.inset(.5f, .5f), alpha_c(pal_.heart, fav_active ? .36f : .22f * fh), r, 1.f);
                }
                draw_icon(Icon::heart, fav.inset(7.5f, 7.5f), pal_.heart, 1.6f, pal_.heart);
                add_hit(hits, fav, Command::toggle_favorites_view, 0, 29);
                const float sep_y = fav.bottom() + 6.f;
                fill_rect({fav.cx() - 10.f, sep_y, 20.f, 1.f},
                    alpha_c(pal_.ink_primary, pal_.light ? .08f : .10f), .5f);
            } else {
                const float r = 10.f;
                if (fav_active) {
                    if (pal_.light) {
                        fill_rect(fav, alpha_c(pal_.heart, .085f), r);
                        fill_rect(fav, rgba(0xff, 0xff, 0xff, .24f), r);
                    } else {
                        fill_rect(fav, alpha_c(pal_.heart, .11f), r);
                    }
                    fill_rect({fav.x + 1.f, fav.cy() - 8.f, 2.5f, 16.f}, pal_.heart, 1.25f);
                } else if (fav_prs || fh > .01f) {
                    fill_rect(fav, fav_prs ? pal_.row_active : alpha_c(rgba(0xff, 0xff, 0xff), (pal_.light ? .28f : .040f) * fh), r);
                }
                const Rect h_badge{fav.x + 9.f, fav.cy() - 9.5f, 19.f, 19.f};
                fill_circle(h_badge.cx(), h_badge.cy(), 9.5f, alpha_c(pal_.heart, pal_.light ? .12f : .18f));
                draw_icon(Icon::heart, h_badge.inset(4.f, 4.f), pal_.heart, 1.45f, pal_.heart);
                const float text_x = fav.x + 36.f;
                float fav_right = fav.right() - 10.f;
                if (!state.favorite_list.empty()) {
                    const std::wstring fcnt = std::to_wstring(state.favorite_list.size());
                    const float cw = measure_text_width(fcnt, 11.f, 500, true) + 4.f;
                    draw_text(fcnt, {fav_right - cw, fav.y, cw, fav.h}, 11.f,
                        fav_active ? alpha_c(pal_.heart, .92f) : alpha_c(pal_.ink_secondary, .78f),
                        500, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                    fav_right -= cw + 6.f;
                }
                draw_text(ui_text(state, L"我喜欢", L"Favorites"), {text_x, fav.y, std::max(10.f, fav_right - text_x), fav.h},
                    ui_type::base, fav_active ? pal_.heart : lerp_color(pal_.ink_secondary, pal_.ink_primary, .46f + .54f * fh),
                    fav_active ? 600 : 500);
                add_hit(hits, fav, Command::toggle_favorites_view, 0, 29);
                const float sep_y = fav.bottom() + 6.f;
                if (dashboard_surface_.hair_fade) {
                    const float hx0 = 18.f;
                    const float hx1 = std::max(hx0 + 4.f, layout.playlist_panel.right() - 18.f);
                    dashboard_surface_.hair_fade->SetStartPoint({hx0, sep_y});
                    dashboard_surface_.hair_fade->SetEndPoint({hx1, sep_y});
                    dashboard_surface_.hair_fade->SetOpacity(.45f);
                    ctx_->FillRectangle(D2D1::RectF(hx0, sep_y, hx1, sep_y + 1.f),
                        dashboard_surface_.hair_fade.Get());
                    dashboard_surface_.hair_fade->SetOpacity(1.f);
                }
            }
        }

    if (!layout.playlist_create.empty()) {
        const Rect create_row = layout.playlist_create;
        fill_rect(create_row, alpha_c(pal_.surface_base, pal_.light ? .88f : .92f), 8.f);
        stroke_rect(create_row.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.6f), 8.f, 1.f);
        const bool create_empty = state.create_playlist_text.empty();
        draw_text(create_empty ? std::wstring(ui_text(state, L"新建播放列表", L"New Playlist")) : state.create_playlist_text,
                  {create_row.x + 10.f, create_row.y, create_row.w - 62.f, create_row.h},
                  12.f, create_empty ? pal_.ink_muted : pal_.ink_primary, 400);
        Rect confirm{create_row.right() - 48.f, create_row.y + 5.f, 26.f, 26.f};
        Rect cancel{create_row.right() - 22.f, create_row.y + 5.f, 20.f, 26.f};
        draw_icon(Icon::check, confirm.inset(6.f, 6.f), pal_.accent, 1.8f);
        draw_icon(Icon::close, cancel.inset(6.f, 6.f), pal_.ink_muted, 1.4f);
        add_hit(hits, confirm, Command::commit_new_playlist, 0, 75);
        add_hit(hits, cancel, Command::cancel_new_playlist, 0, 75);
    }

    const Rect playlist_list = layout.playlist_rows;
    const size_t playlist_hit_start = hits.size();
    const float playlist_step = layout.playlist_step;
    const float playlist_row_h = playlist_step - 6.f;
    const float playlist_max_scroll = std::max(0.f, state.playlists.size() * playlist_step - playlist_list.h);
    const float playlist_scroll = std::clamp(state.playlist_scroll, 0.f, playlist_max_scroll);
    const bool pl_fade_top = !playlist_list.empty() && playlist_max_scroll > 2.f && playlist_scroll > 2.f;
    const bool pl_fade_bot = !playlist_list.empty() && playlist_max_scroll > 2.f && playlist_scroll < playlist_max_scroll - 2.f;
    bool playlist_fade = false;
    if (!playlist_list.empty()) {
        if (pl_fade_top || pl_fade_bot) {
            const float ph = std::max(1.f, playlist_list.h);
            const uint32_t fkey = (pl_fade_top ? 1u : 0u) | (pl_fade_bot ? 2u : 0u) |
                (static_cast<uint32_t>(std::lround(ph)) << 2);
            auto& pfade = dashboard_surface_.playlist_fade;
            if (!pfade || dashboard_surface_.playlist_fade_key != fkey) {
                pfade.Reset();
                dashboard_surface_.playlist_fade_key = fkey;
                const D2D1_GRADIENT_STOP pstops[] = {
                    {0.f, D2D1::ColorF(1.f, 1.f, 1.f, pl_fade_top ? 0.f : 1.f)},
                    {pl_fade_top ? std::min(.10f, 24.f / ph) : 0.f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {pl_fade_bot ? std::max(.86f, 1.f - 28.f / ph) : 1.f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {1.f, D2D1::ColorF(1.f, 1.f, 1.f, pl_fade_bot ? 0.f : 1.f)},
                };
                ComPtr<ID2D1GradientStopCollection> coll;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(pstops, 4, &coll))) {
                    ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, ph}), coll.Get(), &pfade);
                }
            }
            if (pfade) {
                pfade->SetStartPoint({0.f, playlist_list.y});
                pfade->SetEndPoint({0.f, playlist_list.bottom()});
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(playlist_list.x, playlist_list.y, playlist_list.right(), playlist_list.bottom()), nullptr,
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f, pfade.Get()), nullptr);
                playlist_fade = true;
            }
        }
        if (!playlist_fade) {
            ctx_->PushAxisAlignedClip(D2D1::RectF(playlist_list.x, playlist_list.y,
                                                  playlist_list.right(), playlist_list.bottom()),
                                      D2D1_ANTIALIAS_MODE_ALIASED);
        }
    }
    const size_t first_playlist = std::min(state.playlists.size(), static_cast<size_t>(std::floor(playlist_scroll / playlist_step)));
    const size_t playlist_count = playlist_list.empty() ? 0 : std::min(state.playlists.size() - first_playlist,
        static_cast<size_t>(std::ceil(playlist_list.h / playlist_step)) + 2);
    for (size_t visible = 0; visible < playlist_count; ++visible) {
        const size_t index = first_playlist + visible;
        const auto& playlist = state.playlists[index];
        const float y = playlist_list.y + static_cast<float>(index) * playlist_step - playlist_scroll;
        if (y + playlist_row_h < playlist_list.y || y > playlist_list.bottom()) continue;
        Rect row{playlist_list.x, y, playlist_list.w, playlist_row_h};
        const bool active = !state.favorites_view && index == state.playlist_index;
        const bool pl_playing = playlist.is_playing && (state.playback.playing || state.playback.paused);
        const bool hovered = state.hover_command == Command::select_playlist && state.hover_index == index;
        const bool renaming = state.renaming_playlist && index == state.rename_playlist_index;
        const bool focused = state.focus_command == Command::select_playlist && state.focus_index == index;
        const bool dragging_row = state.drag_pl_index >= 0 && index == static_cast<size_t>(state.drag_pl_index);
        const bool track_drop_target = state.drag_track_row >= 0 && state.drag_track_playlist == static_cast<int>(index);
        const bool external_drop_target = state.external_drag_over && state.external_drag_playlist == static_cast<int>(index);
        const bool drop_target = track_drop_target || external_drop_target;
        const float row_r = 10.f;
        const Color pl_acc = pal_.light ? pal_.accent : pal_.accent_bright;
        if (dragging_row || drop_target) {
            if (!layout.rail) {
                fill_rect(row, alpha_c(pal_.accent, pal_.light ? .12f : .18f), row_r);
                stroke_rect(row.inset(.5f, .5f), alpha_c(pal_.accent, drop_target ? .78f : .48f), row_r, drop_target ? 1.5f : 1.f);
            }
        } else if (pl_playing) {
            // Borderless uniform mist wash + whisper accent filament for the playing playlist
            if (!layout.rail) {
                const auto rr = D2D1::RoundedRect(D2D1::RectF(row.x, row.y, row.right(), row.bottom()), row_r, row_r);
                if (pal_.light) {
                    const Color pl_tint = lerp_oklab(rgba(0xff, 0xff, 0xff), dashboard_surface_.lobes[1], .32f);
                    fill_rect(row, alpha_c(pl_tint, active ? .34f : .26f), row_r);
                    if (dashboard_surface_.active_sweep) {
                        dashboard_surface_.active_sweep->SetStartPoint({row.x, row.cy()});
                        dashboard_surface_.active_sweep->SetEndPoint({row.x + row.w * .85f, row.cy()});
                        dashboard_surface_.active_sweep->SetOpacity(active ? .82f : .62f);
                        ctx_->FillRoundedRectangle(rr, dashboard_surface_.active_sweep.Get());
                        dashboard_surface_.active_sweep->SetOpacity(1.f);
                    }
                } else {
                    fill_rect(row, rgba(0xff, 0xff, 0xff, active ? .085f : .058f), row_r);
                    if (dashboard_surface_.active_sweep) {
                        dashboard_surface_.active_sweep->SetStartPoint({row.x, row.cy()});
                        dashboard_surface_.active_sweep->SetEndPoint({row.x + row.w * .88f, row.cy()});
                        dashboard_surface_.active_sweep->SetOpacity(active ? .94f : .72f);
                        ctx_->FillRoundedRectangle(rr, dashboard_surface_.active_sweep.Get());
                        dashboard_surface_.active_sweep->SetOpacity(1.f);
                    }
                    stroke_rect(row.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, active ? .13f : .08f), row_r, .85f);
                }
                fill_rect({row.x + 1.f, row.cy() - 8.f, 2.5f, 16.f}, pl_acc, 1.25f);
            }
        } else if (active || focused) {
            if (!layout.rail) {
                if (active) {
                    if (pal_.light && dashboard_surface_.active_sweep) {
                        dashboard_surface_.active_sweep->SetStartPoint({row.x, row.cy()});
                        dashboard_surface_.active_sweep->SetEndPoint({row.x + row.w * .82f, row.cy()});
                        dashboard_surface_.active_sweep->SetOpacity(.48f);
                        ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                            D2D1::RectF(row.x, row.y, row.right(), row.bottom()), row_r, row_r),
                            dashboard_surface_.active_sweep.Get());
                        dashboard_surface_.active_sweep->SetOpacity(1.f);
                    } else {
                        fill_rect(row, pal_.light ? rgba(0xff, 0xff, 0xff, .26f) : rgba(0xff, 0xff, 0xff, .048f), row_r);
                    }
                } else {
                    fill_rect(row, pal_.light ? alpha_c(pal_.ink_primary, .030f) : alpha_c(pal_.ink_primary, .042f), row_r);
                }
            }
        } else {
            const float ph = hover_progress(Command::select_playlist, index, hovered);
            if (ph > .01f && !layout.rail) {
                fill_rect(row, pal_.light ? rgba(0xff, 0xff, 0xff, .28f * ph) : rgba(0xff, 0xff, 0xff, .036f * ph), row_r);
            }
        }
        if (renaming) {
            fill_rect(row.inset(3.f, 3.f), alpha_c(pal_.surface_base, .90f), ui_radius::sm);
            stroke_rect(row.inset(3.5f, 3.5f), alpha_c(pal_.accent, .45f), ui_radius::sm, 1.f);
        }
        if (layout.rail) {
            // In collapsed rail mode, circular vinyl-disc playlist tokens echoing the circular dock cover & floating card
            const float art_sz = 32.f;
            const float art_r = art_sz * .5f;
            Rect art{row.cx() - art_sz * .5f, row.cy() - art_sz * .5f, art_sz, art_sz};
            const std::wstring& key = playlist.mosaic_keys.empty() ? playlist.name : playlist.mosaic_keys.front();
            if (!renaming) {
                const float rh = hover_progress(Command::select_playlist, index, hovered);
                if (drop_target) {
                    fill_circle(art.cx(), art.cy(), art_r + 4.2f, alpha_c(pl_acc, pal_.light ? .22f : .30f));
                } else if (pl_playing) {
                    fill_rect({row.x - 1.f, row.cy() - 9.f, 3.f, 18.f}, pl_acc, 1.5f);
                    fill_circle(art.cx(), art.cy(), art_r + 3.6f, alpha_c(pl_acc, pal_.light ? .22f : .30f));
                } else if (active) {
                    fill_rect({row.x - 1.f, row.cy() - 7.f, 2.5f, 14.f},
                        alpha_c(pal_.ink_primary, pal_.light ? .42f : .56f), 1.25f);
                    fill_circle(art.cx(), art.cy(), art_r + 2.6f, alpha_c(pal_.ink_primary, pal_.light ? .10f : .14f));
                }
                if (auto* bitmap = get_artwork_bitmap(key, true, artwork)) draw_circular_bitmap(bitmap, art, 0.f, dragging_row ? .78f : 1.f);
                else draw_cover_placeholder(art, art_r, false, key);
                if (pl_playing) {
                    fill_circle(art.cx(), art.cy(), art_r, rgba(0x0b, 0x0a, 0x0d, .52f));
                    draw_eq_bars({art.cx() - 6.5f, art.cy() - 5.5f, 13.f, 11.f}, state.eq_phase, !state.playback.paused,
                        pal_.light ? rgba(0xff, 0xf8, 0xee, .96f) : pal_.accent_bright);
                }
                if (drop_target) {
                    stroke_circle(art.cx(), art.cy(), art_r + 1.1f, alpha_c(pl_acc, .96f), 2.f);
                } else if (pl_playing) {
                    stroke_circle(art.cx(), art.cy(), art_r + .9f, alpha_c(pl_acc, .95f), 1.85f);
                } else if (active) {
                    stroke_circle(art.cx(), art.cy(), art_r + .7f, alpha_c(pal_.ink_primary, pal_.light ? .42f : .56f), 1.4f);
                } else {
                    stroke_circle(art.cx(), art.cy(), art_r - .5f,
                        alpha_c(pal_.ink_primary, (pal_.light ? .10f : .14f) + .22f * rh), .9f);
                }
            }
        } else {
            // Expanded editorial playlist navigation: crisp miniature circular cover badge + clean typography (unified with rail & dock)
            if (!renaming) {
                const float badge_sz = 24.f;
                const Rect badge{row.x + 9.f, row.cy() - badge_sz * .5f, badge_sz, badge_sz};
                const std::wstring& key = playlist.mosaic_keys.empty() ? playlist.name : playlist.mosaic_keys.front();
                if (auto* bitmap = get_artwork_bitmap(key, true, artwork)) {
                    draw_circular_bitmap(bitmap, badge, 0.f, 1.f);
                } else {
                    fill_circle(badge.cx(), badge.cy(), badge_sz * .5f, alpha_c(pal_.ink_primary, pal_.light ? .06f : .08f));
                    draw_icon(Icon::list, badge.inset(5.f, 5.f),
                        active ? alpha_c(pal_.ink_primary, .82f) : alpha_c(pal_.ink_muted, .65f), 1.45f);
                }
                if (pl_playing) {
                    fill_circle(badge.cx(), badge.cy(), badge_sz * .5f, rgba(0x0b, 0x0a, 0x0d, .52f));
                    draw_eq_bars({badge.cx() - 5.5f, badge.cy() - 4.5f, 11.f, 9.f}, state.eq_phase, !state.playback.paused,
                        pal_.light ? rgba(0xff, 0xf8, 0xee, .96f) : pal_.accent_bright);
                }
                stroke_circle(badge.cx(), badge.cy(), badge_sz * .5f - .4f,
                    (active || pl_playing) ? alpha_c(pal_.accent, .62f) : alpha_c(pal_.ink_primary, pal_.light ? .08f : .12f), .9f);
            }
            const float text_x = renaming ? row.x + 10.f : (row.x + 41.f);
            float name_right = row.right() - 8.f;
            if (!renaming) {
                const std::wstring cnt_s = std::to_wstring(playlist.track_count);
                const float cnt_w = std::min(44.f, measure_text_width(cnt_s, 11.f, 500, true) + 4.f);
                const Color cnt_ink = pl_playing
                    ? alpha_c(pal_.ink_secondary, .94f)
                    : (active ? alpha_c(pal_.ink_secondary, .92f) : alpha_c(pal_.ink_secondary, .76f));
                draw_text(cnt_s, {name_right - cnt_w, row.y, cnt_w, row.h}, 11.f,
                    cnt_ink, (active || pl_playing) ? 500 : 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                name_right -= cnt_w + 6.f;
            }
            const Color pl_playing_ink = pal_.light
                ? lerp_color(pal_.ink_primary, pal_.accent, .62f)
                : lerp_color(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .38f);
            draw_text(renaming ? state.rename_playlist_text : playlist.name,
                      {text_x, row.y, std::max(10.f, (renaming ? row.right() - 66.f : name_right) - text_x), row.h},
                      ui_type::base, pl_playing ? pl_playing_ink : (active ? pal_.ink_primary : pal_.ink_secondary),
                      (active || pl_playing) ? 600 : 400);
        }
        add_hit(hits, row, Command::select_playlist, index, 28);
        if (renaming && !layout.rail) {
            Rect confirm{row.right() - 64.f, row.cy() - 16.f, 32.f, 32.f};
            Rect cancel{row.right() - 32.f, row.cy() - 16.f, 28.f, 32.f};
            draw_icon(Icon::check, confirm.inset(8.f, 8.f), pal_.accent, 1.8f);
            draw_icon(Icon::close, cancel.inset(7.f, 9.f), pal_.ink_muted, 1.4f);
            add_hit(hits, confirm, Command::commit_rename_playlist, index, 34);
            add_hit(hits, cancel, Command::cancel_rename_playlist, index, 34);
        } else if (renaming && layout.rail) {
            const float half = std::max(14.f, (row.w - 8.f) * .5f);
            Rect confirm{row.x + 4.f, row.cy() - 14.f, half, 28.f};
            Rect cancel{confirm.right(), row.cy() - 14.f, half, 28.f};
            draw_icon(Icon::check, confirm.inset(4.f, 6.f), pal_.accent, 1.8f);
            draw_icon(Icon::close, cancel.inset(4.f, 6.f), pal_.ink_muted, 1.4f);
            add_hit(hits, confirm, Command::commit_rename_playlist, index, 34);
            add_hit(hits, cancel, Command::cancel_rename_playlist, index, 34);
        }
    }
    if (!playlist_list.empty() && state.drag_pl_index >= 0 && state.drag_pl_insert >= 0) {
        const float min_ly = playlist_list.y + 2.f;
        const float max_ly = std::max(min_ly, playlist_list.bottom() - 2.f);
        const float line_y = std::clamp(
            playlist_list.y + static_cast<float>(state.drag_pl_insert) * playlist_step - playlist_scroll - 2.f,
            min_ly, max_ly);
        const float x0 = playlist_list.x + 6.f;
        const float x1 = playlist_list.right() - 6.f;
        fill_rect({x0, line_y - 1.f, std::max(0.f, x1 - x0), 2.f}, pal_.accent, 1.f);
        fill_circle(x0, line_y, 3.f, pal_.accent);
        fill_circle(x1, line_y, 3.f, pal_.accent);
    }
    if (!playlist_list.empty()) {
        if (playlist_fade) ctx_->PopLayer();
        else ctx_->PopAxisAlignedClip();
        clip_hits(hits, playlist_hit_start, playlist_list);
    }
    draw_scrollbar(layout.playlist_scrollbar, playlist_scroll,
        std::max(0.f, state.playlists.size() * playlist_step - playlist_list.h), playlist_list.h,
        Command::scroll_playlist, ScrollTarget::playlist, state, hits, 38);

    };
    const bool floating_dock = layout.width >= 760.f;
    const float top_pad = 0.f;
    const float half_gap = 0.f;
    const bool has_left_card = !layout.playlist_panel.empty() && layout.playlist_panel.w >= 44.f && layout.playlist_panel.h >= 60.f;
    const bool has_right_card = !layout.lyrics_panel.empty() && layout.lyrics_panel.w >= 80.f && layout.lyrics_panel.h >= 80.f;
    const bool full_left_col = floating_dock && (layout.width - layout.playlist_panel.w >= 600.f);
    const bool dock_in_center = floating_dock && full_left_col && layout.main_panel.w >= 580.f;
    const float center_bottom = dock_in_center
        ? layout.height
        : (floating_dock ? (layout.dock.y - 2.f) : (layout.dock.y - 4.f));
    const Rect center_card{
        layout.main_panel.x + (has_left_card ? half_gap : 0.f),
        top_pad,
        std::max(80.f, layout.main_panel.w - (has_left_card ? half_gap : 0.f) - (has_right_card ? half_gap : 0.f)),
        std::max(80.f, center_bottom - top_pad)};
    if (!library_overlay) {
        const Rect card_clip{
            0.f,
            layout.playlist_panel.y + top_pad,
            std::max(1.f, layout.playlist_panel.w - half_gap),
            std::max(1.f, layout.playlist_panel.h - top_pad)};
        // Silky opacity crossfade + gentle slide during expand/collapse so rail <-> expanded never pops harshly
        float lib_alpha = 1.f;
        float lib_slide_x = 0.f;
        if (state.sidebar_animating && layout.width >= kAmberRailWidth) {
            const float p = std::clamp(state.sidebar_progress, 0.f, 1.f);
            if (layout.rail) {
                lib_alpha = std::clamp(1.f - (p - .12f) / .30f, 0.f, 1.f);
            } else {
                lib_alpha = std::clamp((p - .43f) / .36f, 0.f, 1.f);
                lib_slide_x = -8.f * (1.f - lib_alpha);
            }
        }
        const bool use_lib_layer = lib_alpha < .995f;
        if (use_lib_layer) {
            ctx_->PushLayer(D2D1::LayerParameters(
                D2D1::RectF(card_clip.x, card_clip.y, card_clip.right(), card_clip.bottom()),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                D2D1::Matrix3x2F::Identity(), lib_alpha), nullptr);
        } else {
            ctx_->PushAxisAlignedClip(D2D1::RectF(card_clip.x, card_clip.y,
                card_clip.right(), card_clip.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
        }
        D2D1_MATRIX_3X2_F saved_lib_tx{};
        if (std::abs(lib_slide_x) > .05f) {
            ctx_->GetTransform(&saved_lib_tx);
            ctx_->SetTransform(D2D1::Matrix3x2F::Translation(lib_slide_x, 0.f) * saved_lib_tx);
        }
        draw_library();
        if (std::abs(lib_slide_x) > .05f) {
            ctx_->SetTransform(saved_lib_tx);
        }
        if (use_lib_layer) ctx_->PopLayer();
        else ctx_->PopAxisAlignedClip();
    }

    const bool pushed_center_clip = layout.main_panel.w >= 120.f;
    if (pushed_center_clip) {
        ctx_->PushAxisAlignedClip(
            D2D1::RectF(center_card.x, center_card.y, center_card.right(), center_card.bottom()),
            D2D1_ANTIALIAS_MODE_ALIASED);
    }

    const bool fav_view = state.favorites_view;
    const bool tracks_view = !fav_view && state.depth == Depth::tracks;
    const int center_index = tracks_view ? static_cast<int>(state.detail_album_index) : state.cf_visual_index();
    const Album* album = fav_view ? nullptr : (tracks_view ? state.detail_album() : state.focused_cf_album());
    const bool in_overview = !fav_view && state.album_mode == AlbumMode::grid && !tracks_view;
    const bool in_list = !fav_view && state.album_mode == AlbumMode::list && !tracks_view;
    const bool ui_en = is_english_ui(state);
    const std::wstring playlist_title = state.playlist_index < state.playlists.size()
        ? state.playlists[state.playlist_index].name
        : std::wstring(ui_text(ui_en, L"播放列表", L"Playlists"));
    if (fav_view || tracks_view) {
        // Refined frosted glass back pill (returns from Favorites / Detail)
        const Command back_cmd = fav_view ? Command::toggle_favorites_view : Command::back_to_albums;
        const std::wstring back_label = fav_view ? std::wstring(ui_text(ui_en, L"返回", L"Back")) : playlist_title;
        const float max_w = layout.stage_back.w;
        const float text_w = max_w >= 80.f ? measure_text_width(back_label, 13.5f, 500) : 0.f;
        const float pill_w = max_w >= 80.f ? std::clamp(text_w + 48.f, 82.f, max_w) : max_w;
        const Rect back{layout.stage_back.x, layout.stage_back.y, pill_w, layout.stage_back.h};
        const bool bhov = state.hover_command == back_cmd;
        const bool bprs = state.press_command == back_cmd;
        const float hover = hover_progress(back_cmd, 0, bhov);
        const float br = back.h * .5f;
        draw_glass_capsule(back, br, hover, bprs, false, bprs ? .94f : (.58f + .38f * hover));
        draw_icon(Icon::chev_l, {back.x + 11.f, back.cy() - 7.f, 14.f, 14.f},
            lerp_color(pal_.ink_secondary, pal_.ink_primary, .48f + .52f * hover), 1.75f);
        if (back.w >= 72.f) {
            draw_text(back_label, {back.x + 29.f, back.y, back.w - 40.f, back.h},
                13.5f, lerp_color(pal_.ink_secondary, pal_.ink_primary, .58f + .42f * hover), 500);
        }
        add_hit(hits, back, back_cmd, 0, 74);
    } else {
        const float title_x = layout.main_header.x;
        float right_bound = layout.main_header.right();
        if (!layout.view_tabs.empty()) right_bound = std::min(right_bound, layout.view_tabs.x);
        if (!layout.wall_sort_btn.empty()) right_bound = std::min(right_bound, layout.wall_sort_btn.x);
        if (!layout.wall_import_btn.empty()) right_bound = std::min(right_bound, layout.wall_import_btn.x);
        if (layout.lyrics_panel.empty() && !layout.lyrics_show_btn.empty()) right_bound = std::min(right_bound, layout.lyrics_show_btn.x);
        if (right_bound - title_x >= 96.f) {
            const float title_max_w = std::max(40.f, right_bound - title_x - 16.f);
            const float title_fs = layout.main_panel.w < 380.f ? 17.5f : (layout.main_panel.w < 520.f ? 19.5f : 22.f);
            draw_text(playlist_title, {title_x, layout.main_header.y - 1.f, title_max_w, layout.main_header.h + 2.f},
                      title_fs, pal_.ink_primary, 700);
        }
    }

    // Unified luminous Liquid Glass top-right header controls: cohesive frosted discs ([+] [Sort])
    // paired with a matching frosted segmented switcher ([CoverFlow | Grid | List])
    auto& page_motion = dashboard_page_motion_;
    const float page_progress = dashboard_page_progress();
    const bool segmented_views = !layout.view_gallery.empty() && !layout.view_overview.empty() && !layout.view_list.empty();
    auto fill_vgrad_rr = [&](Rect r, float rad, const D2D1_GRADIENT_STOP* stops, UINT32 count) {
        ComPtr<ID2D1GradientStopCollection> sc;
        ComPtr<ID2D1LinearGradientBrush> br;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, count, &sc)) &&
            SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.x, r.y}, {r.x, r.bottom()}), sc.Get(), &br))) {
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad), br.Get());
        } else if (count > 0) {
            fill_rect(r, {stops[0].color.r, stops[0].color.g, stops[0].color.b, stops[0].color.a}, rad);
        }
    };
    auto stroke_vgrad_rr = [&](Rect r, float rad, float width, const D2D1_GRADIENT_STOP* stops, UINT32 count) {
        ComPtr<ID2D1GradientStopCollection> sc;
        ComPtr<ID2D1LinearGradientBrush> br;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, count, &sc)) &&
            SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.x, r.y}, {r.x, r.bottom()}), sc.Get(), &br))) {
            ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad), br.Get(), width);
        }
    };
    auto draw_header_glass_shell = [&](Rect box, float rad, float hv, bool prs, bool accent_active) {
        draw_soft_shadow(box, rad, 12.f, 2.5f, pal_.light ? (.048f + .025f * hv) : (.18f + .06f * hv));
        draw_frosted_backdrop(box, rad, pal_.light ? 18.f : 20.f, pal_.light ? 1.32f : 1.44f, pal_.light ? 0.024f : 0.020f);
        const auto box_rr = D2D1::RoundedRect(D2D1::RectF(box.x, box.y, box.right(), box.bottom()), rad, rad);
        if (pal_.light) {
            const float a_boost = prs ? .14f : (.10f * hv);
            if (accent_active) {
                const Color tint = lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent, .11f);
                fill_rect(box, alpha_c(tint, .64f + .12f * hv), rad);
            } else {
                const D2D1_GRADIENT_STOP gf[] = {
                    {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, std::min(1.f, .58f + a_boost))},
                    {0.50f, D2D1::ColorF(0xfb / 255.f, 0xfc / 255.f, 0xff / 255.f, std::min(1.f, .36f + a_boost))},
                    {1.00f, D2D1::ColorF(0xf3 / 255.f, 0xf5 / 255.f, 0xfa / 255.f, std::min(1.f, .44f + a_boost))}};
                fill_vgrad_rr(box, rad, gf, 3);
            }
            if (dashboard_surface_.dock_gloss) {
                dashboard_surface_.dock_gloss->SetStartPoint({0.f, box.y});
                dashboard_surface_.dock_gloss->SetEndPoint({0.f, box.bottom()});
                dashboard_surface_.dock_gloss->SetOpacity(.58f);
                ctx_->FillRoundedRectangle(box_rr, dashboard_surface_.dock_gloss.Get());
                dashboard_surface_.dock_gloss->SetOpacity(1.f);
            }
            stroke_rect(box.inset(1.1f, 1.1f), rgba(0xff, 0xff, 0xff, .88f), std::max(0.f, rad - 1.1f), .85f);
            stroke_rect(box.inset(.5f, .5f), accent_active
                ? alpha_c(pal_.accent, .36f + .12f * hv)
                : rgba(0x16, 0x1e, 0x30, .085f + .045f * hv), std::max(0.f, rad - .5f), .8f);
        } else {
            const float a_boost = prs ? .06f : (.05f * hv);
            if (accent_active) {
                const Color tint = lerp_oklab(pal_.surface_base, pal_.accent_bright, .22f);
                fill_rect(box, alpha_c(tint, .26f + .10f * hv), rad);
            } else {
                const D2D1_GRADIENT_STOP gf[] = {
                    {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, .105f + a_boost)},
                    {0.48f, D2D1::ColorF(1.f, 1.f, 1.f, .042f + a_boost * .5f)},
                    {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, .028f + a_boost * .4f)}};
                fill_vgrad_rr(box, rad, gf, 3);
            }
            if (dashboard_surface_.dock_gloss) {
                dashboard_surface_.dock_gloss->SetStartPoint({0.f, box.y});
                dashboard_surface_.dock_gloss->SetEndPoint({0.f, box.bottom()});
                dashboard_surface_.dock_gloss->SetOpacity(.42f + .16f * hv);
                ctx_->FillRoundedRectangle(box_rr, dashboard_surface_.dock_gloss.Get());
                dashboard_surface_.dock_gloss->SetOpacity(1.f);
            }
            if (dashboard_surface_.dock_sheen && box.w > rad * 2.f + 8.f) {
                const float sx0 = box.x + rad * .70f;
                const float sx1 = box.right() - rad * .70f;
                dashboard_surface_.dock_sheen->SetStartPoint({sx0, box.y + .7f});
                dashboard_surface_.dock_sheen->SetEndPoint({sx1, box.y + .7f});
                dashboard_surface_.dock_sheen->SetOpacity(.46f + .18f * hv);
                ctx_->FillRectangle(D2D1::RectF(sx0, box.y + .5f, sx1, box.y + 1.3f), dashboard_surface_.dock_sheen.Get());
                dashboard_surface_.dock_sheen->SetOpacity(1.f);
            }
            const D2D1_GRADIENT_STOP rim[] = {
                {0.00f, accent_active
                    ? D2D1::ColorF(pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, .48f + .12f * hv)
                    : D2D1::ColorF(1.f, 1.f, 1.f, .26f + .12f * hv)},
                {0.46f, D2D1::ColorF(1.f, 1.f, 1.f, .10f + .05f * hv)},
                {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, .09f + .04f * hv)}};
            stroke_vgrad_rr(box.inset(.5f, .5f), std::max(0.f, rad - .5f), .85f, rim, 3);
        }
    };
    auto draw_util_disc = [&](Rect rect, Icon icon, Command cmd, bool active = false, float icon_sz = 18.f) {
        if (rect.empty()) return;
        const bool hov = state.hover_command == cmd;
        const bool prs = state.press_command == cmd;
        const float hv = hover_progress(cmd, 0, hov);
        const Rect disc = rect.inset(prs ? .6f : (-0.2f * hv), prs ? .6f : (-0.2f * hv));
        const float r = disc.h * .5f;
        draw_header_glass_shell(disc, r, hv, prs, active);
        const Color fg = active
            ? (pal_.light ? pal_.accent : pal_.accent_bright)
            : lerp_color(pal_.ink_secondary, pal_.ink_primary, .62f + .38f * hv);
        draw_icon(icon, {std::round(disc.cx() - icon_sz * .5f), std::round(disc.cy() - icon_sz * .5f), icon_sz, icon_sz}, fg, 1.45f);
        add_hit(hits, rect, cmd, 0, 74);
    };
    draw_util_disc(layout.wall_import_btn, Icon::plus, Command::browse_add_files, false, 17.f);
    draw_util_disc(layout.wall_sort_btn, Icon::sort, Command::album_sort_menu, state.active_sort_mode >= 0, 17.f);

    if (segmented_views && !layout.view_tabs.empty()) {
        const Rect tray = layout.view_tabs;
        const float tr = tray.h * .5f;
        draw_header_glass_shell(tray, tr, 0.f, false, false);
        if (pal_.light) {
            fill_rect(tray.inset(1.f, 1.f), rgba(0x16, 0x1e, 0x30, .042f), std::max(0.f, tr - 1.f));
        }
        auto draw_seg = [&](Rect rect, Icon icon, Command cmd, bool active) {
            if (rect.empty()) return;
            const bool hov = state.hover_command == cmd;
            const bool prs = state.press_command == cmd;
            const float hv = hover_progress(cmd, 0, hov);
            const Rect pill = rect.inset(prs ? .6f : 0.f, prs ? .6f : 0.f);
            const float pr = pill.h * .5f;
            if (active) {
                if (pal_.light) {
                    draw_soft_shadow(pill, pr, 5.f, 1.5f, .095f);
                    const D2D1_GRADIENT_STOP cap_fill[] = {
                        {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, .98f)},
                        {1.00f, D2D1::ColorF(0xf6 / 255.f, 0xf7 / 255.f, 0xfb / 255.f, .92f)}};
                    fill_vgrad_rr(pill, pr, cap_fill, 2);
                    stroke_rect(pill.inset(.5f, .5f), rgba(0x16, 0x1e, 0x30, .07f), std::max(0.f, pr - .5f), .8f);
                } else {
                    draw_soft_shadow(pill, pr, 4.5f, 1.2f, .22f);
                    const D2D1_GRADIENT_STOP cap_fill[] = {
                        {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, .24f + .05f * hv)},
                        {0.48f, D2D1::ColorF(1.f, 1.f, 1.f, .14f + .04f * hv)},
                        {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, .09f + .03f * hv)}};
                    fill_vgrad_rr(pill, pr, cap_fill, 3);
                    if (dashboard_surface_.dock_sheen && pill.w > pr * 2.f + 4.f) {
                        const float sx0 = pill.x + pr * .62f;
                        const float sx1 = pill.right() - pr * .62f;
                        dashboard_surface_.dock_sheen->SetStartPoint({sx0, pill.y + .7f});
                        dashboard_surface_.dock_sheen->SetEndPoint({sx1, pill.y + .7f});
                        dashboard_surface_.dock_sheen->SetOpacity(.48f + .14f * hv);
                        ctx_->FillRectangle(D2D1::RectF(sx0, pill.y + .5f, sx1, pill.y + 1.25f), dashboard_surface_.dock_sheen.Get());
                        dashboard_surface_.dock_sheen->SetOpacity(1.f);
                    }
                    const D2D1_GRADIENT_STOP cap_rim[] = {
                        {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, .44f + .10f * hv)},
                        {0.46f, D2D1::ColorF(1.f, 1.f, 1.f, .16f + .05f * hv)},
                        {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, .09f + .03f * hv)}};
                    stroke_vgrad_rr(pill.inset(.5f, .5f), std::max(0.f, pr - .5f), .85f, cap_rim, 3);
                }
            } else if (prs || hv > .01f) {
                fill_rect(pill, pal_.light
                    ? rgba(0x16, 0x1e, 0x30, .05f * (prs ? 1.f : hv))
                    : rgba(0xff, 0xff, 0xff, .075f * (prs ? 1.f : hv)), pr);
            }
            const Color fg = active
                ? pal_.ink_primary
                : alpha_c(pal_.ink_primary, (pal_.light ? .54f : .58f) + (pal_.light ? .38f : .36f) * hv);
            const Color duotone = active
                ? alpha_c(pal_.ink_primary, pal_.light ? .12f : .16f)
                : Color{0.f, 0.f, 0.f, 0.f};
            const float icon_sz = (icon == Icon::list) ? 17.f : 18.f;
            draw_icon(icon, {std::round(pill.cx() - icon_sz * .5f), std::round(pill.cy() - icon_sz * .5f), icon_sz, icon_sz},
                fg, 1.45f, duotone);
            add_hit(hits, rect, cmd, 0, 74);
        };
        draw_seg(layout.view_gallery, Icon::coverflow, Command::amber_gallery, state.album_mode == AlbumMode::coverflow);
        draw_seg(layout.view_overview, Icon::grid, Command::amber_overview, state.album_mode == AlbumMode::grid);
        draw_seg(layout.view_list, Icon::list, Command::amber_list, state.album_mode == AlbumMode::list);
    } else {
        if (!layout.view_gallery.empty()) draw_util_disc(layout.view_gallery, Icon::coverflow, Command::amber_gallery, false, 18.f);
        if (!layout.view_overview.empty()) draw_util_disc(layout.view_overview, Icon::grid, Command::amber_overview, false, 18.f);
        if (!layout.view_list.empty()) draw_util_disc(layout.view_list, Icon::list, Command::amber_list, false, 17.f);
    }
    if (!library_overlay && layout.lyrics_panel.empty() && !layout.lyrics_show_btn.empty() && !layout.view_tabs.empty()) {
        const float sep_x = std::round((layout.view_tabs.right() + layout.lyrics_show_btn.x) * .5f);
        fill_rect({sep_x, layout.view_tabs.cy() - 9.f, 1.f, 18.f},
            pal_.light ? rgba(0x12, 0x16, 0x22, .10f) : rgba(0xff, 0xfb, 0xf2, .11f));
    }
    const size_t content_hit_start = hits.size();
    const bool transitioning = page_motion.started >= 0.0 && page_progress < .999f;
    const float incoming_y = transitioning ? (6.f * (1.f - page_progress)) : 0.f;
    D2D1_MATRIX_3X2_F scene_transform;
    ctx_->GetTransform(&scene_transform);
    bool incoming_layer = false;
    ID2D1Brush* wall_mask = nullptr;
    if (in_overview && !layout.overview.empty() && !page_motion.bounds.empty()) {
        const float maximum = amber_overview_max_scroll(layout, state.albums.size());
        const float scroll = std::clamp(state.grid_scroll, 0.f, maximum);
        const bool fade_top = maximum > 2.f && scroll > 2.f;
        const bool fade_bottom = maximum > 2.f && scroll < maximum - 2.f && layout.overview.bottom() <= layout.dock.y;
        if (fade_top || fade_bottom) {
            const float h = page_motion.bounds.h;
            const uint32_t key = (fade_top ? 1u : 0u) | (fade_bottom ? 2u : 0u) |
                (static_cast<uint32_t>(std::lround(h)) << 2);
            auto& fade = dashboard_surface_.wall_fade;
            if (!fade || dashboard_surface_.wall_fade_key != key) {
                fade.Reset();
                dashboard_surface_.wall_fade_key = key;
                const D2D1_GRADIENT_STOP stops[] = {
                    {0.f, D2D1::ColorF(1.f, 1.f, 1.f, fade_top ? 0.f : 1.f)},
                    {fade_top ? std::min(.08f, 30.f / h) : 0.f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {fade_bottom ? std::max(.84f, 1.f - 48.f / h) : 1.f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {1.f, D2D1::ColorF(1.f, 1.f, 1.f, fade_bottom ? 0.f : 1.f)},
                };
                ComPtr<ID2D1GradientStopCollection> collection;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 4, &collection))) {
                    ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, h}),
                        collection.Get(), &fade);
                }
            }
            if (fade) {
                fade->SetStartPoint({0.f, page_motion.bounds.y});
                fade->SetEndPoint({0.f, page_motion.bounds.bottom()});
                wall_mask = fade.Get();
            }
        }
    }
    if (!page_motion.bounds.empty()) {
        if (transitioning && page_motion.outgoing) {
            const float out_y = -6.f * page_progress;
            const float out_op = (1.f - page_progress) * (1.f - page_progress * 0.25f);
            ctx_->PushAxisAlignedClip(D2D1::RectF(page_motion.bounds.x, page_motion.bounds.y,
                page_motion.bounds.right(), page_motion.bounds.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
            ctx_->DrawBitmap(page_motion.outgoing.Get(),
                D2D1::RectF(page_motion.bounds.x, page_motion.bounds.y + out_y,
                    page_motion.bounds.right(), page_motion.bounds.bottom() + out_y),
                out_op, D2D1_INTERPOLATION_MODE_LINEAR);
            ctx_->PopAxisAlignedClip();
        }
        incoming_layer = transitioning || wall_mask != nullptr;
        if (incoming_layer) {
            const float opacity = !transitioning ? 1.f : page_progress;
            ctx_->PushLayer(D2D1::LayerParameters(
                D2D1::RectF(page_motion.bounds.x, page_motion.bounds.y, page_motion.bounds.right(), page_motion.bounds.bottom()),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), opacity, wall_mask), nullptr);
        }
        if (transitioning && std::abs(incoming_y) > .05f) {
            ctx_->SetTransform(D2D1::Matrix3x2F::Translation(0.f, incoming_y) * scene_transform);
        }
        ctx_->PushAxisAlignedClip(D2D1::RectF(page_motion.bounds.x, page_motion.bounds.y,
            page_motion.bounds.right(), page_motion.bounds.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
    }
    auto page_cover = [&](const std::wstring& key, Rect rect, Rect clip) {
        page_motion.covers.push_back({key, rect, clip});
    };
    auto page_caption = [&](const Album& item, Rect title, Rect artist, float title_size, float artist_size,
                            bool include_summary = false, bool for_wall = false, bool artist_only = false) {
        for (auto it = page_motion.covers.rbegin(); it != page_motion.covers.rend(); ++it) if (it->key == item.key) {
            it->title = item.title;
            it->artist = item.artist;
            it->year = (!artist_only && !item.year.empty()) ? item.year : std::wstring{};
            it->spec = (!for_wall && !tracks_view && !artist_only)
                ? (!item.spec.empty() ? item.spec : (!item.tracks.empty() ? item.tracks.front().spec : std::wstring{}))
                : std::wstring{};
            if (!artist_only && include_summary) {
                if (!it->year.empty()) it->year += L"    ";
                it->year += format_track_count(item.tracks.size(), ui_en);
                if (item.total_duration > 0.0) it->year += L"    " + format_time(item.total_duration);
            }
            it->title_rect = title;
            it->artist_rect = artist;
            it->caption_clip = for_wall ? layout.overview
                : tracks_view ? Rect{title.x, layout.stage_meta.y, title.w, layout.stage_meta.h}
                : layout.gallery_caption;
            it->alignment = (!for_wall && !tracks_view && !layout.horizontal_gallery) ?
                DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING;
            it->title_size = title_size;
            it->artist_size = artist_size;
            break;
        }
    };
    auto expand_pill = [&](Rect rect, bool expanded) {
        if (rect.empty()) return;
        const Command cmd = expanded ? Command::amber_gallery : Command::amber_tracks;
        const bool hovered = state.hover_command == cmd;
        const bool pressed = state.press_command == cmd;
        const float hover = hover_progress(cmd, 0, hovered);
        const Rect pill = rect.inset(pressed ? .6f : 0.f, pressed ? .6f : 0.f);
        const float r = pill.h * .5f;
        draw_soft_shadow(pill, r, 10.f, 2.f + .5f * hover, (pal_.light ? .055f : .16f) + .04f * hover);
        draw_glass_capsule(pill, r, hover, pressed, expanded, 1.f);
        const Color fg = expanded ? (pal_.light ? pal_.accent : pal_.accent_bright)
            : lerp_color(pal_.ink_secondary, pal_.ink_primary, .80f + .20f * hover);
        const Icon ic = expanded ? Icon::chev_u : Icon::list;
        if (!expanded && pill.w >= 72.f) {
            const wchar_t* tr_lbl = ui_text(ui_en, L"曲目", L"Tracks");
            const float tw = measure_text_width(tr_lbl, 13.5f, 500);
            const float sx = pill.cx() - (15.f + 6.f + tw) * .5f;
            draw_icon(ic, {sx, pill.cy() - 7.5f, 15.f, 15.f}, fg, 1.7f);
            draw_text(tr_lbl, {sx + 21.f, pill.y, tw + 4.f, pill.h}, 13.5f, fg, 500, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
        } else {
            draw_icon(ic, pill.inset((pill.w - 16.f) * .5f, (pill.h - 16.f) * .5f), fg, 1.7f);
        }
        add_hit(hits, rect, cmd, 0, 72);
    };
    Rect wall_play;
    size_t wall_play_index = 0;
    float wall_play_alpha = 0.f;
    bool wall_play_playing = false;
    bool wall_play_hovered = false;
    const bool floating_arrows = !fav_view && state.albums.size() > 1 && !tracks_view && !in_overview && !in_list &&
        !layout.horizontal_gallery && layout.album_prev.w >= 35.f;
    if (!fav_view && !tracks_view && !in_overview && !in_list && state.albums.size() > 1 && !floating_arrows) {
        auto draw_inline_arrow = [&](Rect rect, Icon ic, Command cmd) {
            if (rect.empty()) return;
            if (layout.horizontal_gallery) { button(rect, ic, cmd); return; }
            const float hover = hover_progress(cmd, 0, state.hover_command == cmd);
            const bool prs = state.press_command == cmd;
            const Rect disc = rect.inset(prs ? .5f : 0.f, prs ? .5f : 0.f);
            const float r = disc.h * .5f;
            draw_soft_shadow(disc, r, 9.f, 2.f, (pal_.light ? .05f : .14f) + .03f * hover);
            draw_glass_capsule(disc, r, hover, prs, false, 1.f);
            draw_icon(ic, disc.inset((disc.w - 15.f) * .5f, (disc.h - 15.f) * .5f),
                lerp_color(pal_.ink_secondary, pal_.ink_primary, .62f + .38f * hover), 1.65f);
            add_hit(hits, rect, cmd, 0, 72);
        };
        draw_inline_arrow(layout.album_prev, Icon::chev_l, Command::coverflow_prev);
        draw_inline_arrow(layout.album_next, Icon::chev_r, Command::coverflow_next);
    }
    auto draw_album_wall = [&](Rect view) {
        if (view.empty() || state.albums.empty()) return;
        const int cols = std::max(1, layout.overview_columns);
        const float card_w = layout.overview_step;
        const float gap = layout.overview_gap;
        const float row_h = amber_overview_row_height(layout);
        const float art_size = row_h - 64.f;
        const float tile_pad = art_size >= 150.f ? 9.f : 6.f;
        const float sleeve_sz = std::max(48.f, art_size - tile_pad * 2.f);
        const size_t per_row = static_cast<size_t>(cols);
        const float max_scroll = amber_overview_max_scroll(layout, state.albums.size());
        const float scroll = std::clamp(state.grid_scroll, 0.f, max_scroll);
        const size_t first_row = static_cast<size_t>(std::max(0.f, std::floor(scroll / row_h)));
        const size_t rows = (state.albums.size() + per_row - 1) / per_row;
        const size_t last_row = std::min(rows, first_row + static_cast<size_t>(std::ceil(view.h / row_h)) + 2);
        const size_t overview_hit_start = hits.size();
        const float wall_clip_l = std::max(center_card.x + 2.f, view.x - 24.f);
        const float wall_clip_r = std::min(center_card.right() - 2.f, view.right() + 24.f);
        const Rect wall_clip{wall_clip_l, view.y, std::max(0.f, wall_clip_r - wall_clip_l), view.h};
        ctx_->PushAxisAlignedClip(D2D1::RectF(wall_clip.x, wall_clip.y, wall_clip.right(), wall_clip.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
        const int total_albums = static_cast<int>(state.albums.size());
        const bool dragging_wall = state.drag_album_index >= 0 && state.drag_album_index < total_albums;
        const int drag_from = dragging_wall ? state.drag_album_index : -1;
        const int drag_target = dragging_wall
            ? std::clamp(state.drag_album_insert >= 0 ? state.drag_album_insert : drag_from, 0, total_albums - 1)
            : -1;
        for (size_t row = first_row; row < last_row; ++row) {
            const float row_y = view.y + 4.f + static_cast<float>(row) * row_h - scroll;
            if (row_y + row_h < view.y - 12.f || row_y > view.bottom() + 12.f) continue;
            for (int col = 0; col < cols; ++col) {
                const size_t slot_index = row * per_row + static_cast<size_t>(col);
                if (slot_index >= state.albums.size()) break;
                const float x = view.x + col * (card_w + gap);
                const float y = row_y;
                const Rect tile{x + (card_w - art_size) * .5f, y, art_size, art_size + 52.f};
                const float tile_r = 16.f;
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;

                // Live Grid Reflow Preview while dragging: surrounding cards shift smoothly into their post-drop slots,
                // leaving a clear luminous drop target cradle at drag_target.
                if (dragging_wall && static_cast<int>(slot_index) == drag_target) {
                    const Rect drop_slot{tile.x + tile_pad, tile.y + tile_pad, sleeve_sz, sleeve_sz};
                    const Color drop_bg = pal_.light ? alpha_c(acc, .10f) : alpha_c(acc, .14f);
                    const Color drop_rim = alpha_c(acc, pal_.light ? .48f : .62f);
                    fill_rect(tile, drop_bg, tile_r);
                    stroke_rect(tile.inset(.75f, .75f), drop_rim, tile_r, 1.5f);
                    if (drag_target == drag_from) {
                        const Album& orig = state.albums[static_cast<size_t>(drag_from)];
                        const Rect orig_cover = fit_cover_rect(orig.key, artwork, drop_slot, true, false);
                        page_cover(orig.key, orig_cover, wall_clip);
                        page_motion.covers.back().opacity = .24f;
                        page_motion.covers.back().is_playing = false;
                    } else {
                        const Rect inner = drop_slot.inset(6.f, 6.f);
                        fill_rect(inner, alpha_c(acc, pal_.light ? .06f : .08f), 12.f);
                        stroke_rect(inner.inset(.5f, .5f), alpha_c(acc, pal_.light ? .28f : .36f), 12.f, 1.f);
                    }
                    continue;
                }

                int mapped_idx = static_cast<int>(slot_index);
                if (dragging_wall) {
                    const int si = static_cast<int>(slot_index);
                    if (drag_from < drag_target && si >= drag_from && si < drag_target) {
                        mapped_idx = si + 1;
                    } else if (drag_from > drag_target && si > drag_target && si <= drag_from) {
                        mapped_idx = si - 1;
                    }
                }
                const size_t index = static_cast<size_t>(std::clamp(mapped_idx, 0, total_albums - 1));
                const Album& item = state.albums[index];
                const bool hovered = !dragging_wall && state.hover_index == index &&
                    (state.hover_command == Command::grid_card || state.hover_command == Command::grid_quick_play);
                const float wh = hover_progress(Command::grid_card, index, hovered);
                const bool playing_album = (state.playback.playing || state.playback.paused) && album_matches_playback(state, item);

                // Clean Open-Air Borderless Gallery: zero heavy boxes at rest, gentle translucent hover wash only on pointer hover
                const float tile_lift = (!reduced_motion_ && !snapshot_mode_ && wh > .005f) ? (-4.5f * wh) : 0.f;
                const Rect vis_tile{tile.x, tile.y + tile_lift, tile.w, tile.h};
                if (wh > .01f) {
                    fill_rect(vis_tile, pal_.light ? rgba(0xff, 0xff, 0xff, .38f * wh) : rgba(0xff, 0xff, 0xff, .055f * wh), tile_r);
                    stroke_rect(vis_tile.inset(.5f, .5f),
                        pal_.light ? rgba(0xff, 0xff, 0xff, .64f * wh) : rgba(0xff, 0xff, 0xff, .10f * wh), tile_r, .9f);
                }
                // Authentic album aspect-ratio fitting anchored cleanly onto one shared horizontal gallery baseline above captions
                const Rect slot{vis_tile.x + tile_pad, vis_tile.y + tile_pad, sleeve_sz, sleeve_sz};
                Rect cover = fit_cover_rect(item.key, artwork, slot, true, false);
                if (playing_album) {
                    // Borderless gallery spotlight hugging actual cover proportions (unified with global playing album atmosphere)
                    const float peek = std::clamp(std::min(cover.w, cover.h) * .095f, 8.f, 13.f);
                    const float avail_w = std::max(36.f, slot.w - peek);
                    if (cover.w > avail_w) {
                        const float scale = avail_w / cover.w;
                        const float new_w = cover.w * scale;
                        const float new_h = cover.h * scale;
                        cover = {slot.x, slot.bottom() - new_h, new_w, new_h};
                    } else {
                        const float group_w = cover.w + peek;
                        cover.x = slot.x + (slot.w - group_w) * .5f;
                    }
                    if (frame_backdrop_px_) {
                        draw_hero_aura(frame_backdrop_key_, frame_backdrop_px_, cover, pal_.light ? .48f : .82f, .80f, .06f);
                    }
                    // Tactile spinning vinyl disc peeking out from the right edge of the currently playing jacket
                    draw_vinyl_peek(cover, peek, state.playback.playing && !state.playback.paused);
                }
                page_cover(item.key, cover, wall_clip);
                page_motion.covers.back().hover = wh * .55f;
                page_motion.covers.back().is_playing = playing_album;
                page_motion.covers.back().is_wall = true;
                if (playing_album) {
                    page_motion.covers.back().playing_badge = 1.f;
                }
                page_caption(item, {slot.x + 2.f, slot.bottom() + 9.f, slot.w - 4.f, 23.f},
                    {slot.x + 2.f, slot.bottom() + 33.f, slot.w - 4.f, 20.f}, art_size >= 190.f ? 15.5f : 14.5f, 13.2f, false, true, art_size < 150.f);
                add_hit(hits, tile, Command::grid_card, index, 34);
                if (!dragging_wall && (hovered || wh > .05f)) {
                    const float psize = art_size >= 200.f ? 40.f : 34.f;
                    const float lift = (!reduced_motion_ && !snapshot_mode_) ? (-2.f * wh + 3.f * (1.f - wh)) : 0.f;
                    Rect play{cover.right() - psize - 9.f, cover.bottom() - psize - 9.f + lift, psize, psize};
                    if (hovered || (!wall_play_hovered && wh >= wall_play_alpha)) {
                        wall_play = play;
                        wall_play_index = index;
                        wall_play_alpha = hovered ? std::max(wh, .25f) : wh;
                        wall_play_playing = playing_album && state.playback.playing && !state.playback.paused;
                        wall_play_hovered = hovered;
                    }
                    if (hovered) add_hit(hits, {cover.right() - psize - 9.f, cover.bottom() - psize - 9.f, psize, psize}, Command::grid_quick_play, index, 40);
                }
            }
        }
        ctx_->PopAxisAlignedClip();
        clip_hits(hits, overview_hit_start, view);
    };
    if (fav_view) {
        if (fav_duration_cache_.revision != state.favorites_revision || fav_duration_cache_.count != state.favorite_list.size()) {
            double total = 0.0;
            for (const auto& entry : state.favorite_list) total += entry.track.duration;
            fav_duration_cache_ = {state.favorites_revision, state.favorite_list.size(), total};
        }
        const double fav_total_dur = fav_duration_cache_.total;
        if (!layout.stage_art.empty()) {
            const Rect cover = layout.stage_art;
            const float r = 12.f;
            // Warm rose-crimson ambient backlight halo behind the Favorites cover card (cached brush)
            if (dashboard_surface_.fav_aura) {
                const float ar = cover.w * 1.15f;
                dashboard_surface_.fav_aura->SetCenter({cover.cx(), cover.cy()});
                dashboard_surface_.fav_aura->SetRadiusX(ar);
                dashboard_surface_.fav_aura->SetRadiusY(ar * .84f);
                ctx_->FillRectangle(D2D1::RectF(cover.cx() - ar, cover.cy() - ar * .84f, cover.cx() + ar, cover.cy() + ar * .84f),
                    dashboard_surface_.fav_aura.Get());
            }
            draw_soft_shadow(cover, r, 24.f, 8.f, pal_.light ? .12f : .42f);
            if (dashboard_surface_.fav_cover) {
                dashboard_surface_.fav_cover->SetStartPoint({cover.x, cover.y});
                dashboard_surface_.fav_cover->SetEndPoint({cover.right(), cover.bottom()});
                ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(cover.x, cover.y, cover.right(), cover.bottom()), r, r), dashboard_surface_.fav_cover.Get());
            } else {
                fill_rect(cover, pal_.light ? rgba(0xfb, 0xe4, 0xe8) : rgba(0x3a, 0x16, 0x22), r);
            }
            if (dashboard_surface_.sleeve_gloss) {
                dashboard_surface_.sleeve_gloss->SetStartPoint({cover.x, cover.y});
                dashboard_surface_.sleeve_gloss->SetEndPoint({cover.right(), cover.bottom()});
                ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(cover.x, cover.y, cover.right(), cover.bottom()), r, r),
                    dashboard_surface_.sleeve_gloss.Get());
            }
            stroke_rect(cover.inset(.5f, .5f), alpha_c(pal_.heart, pal_.light ? .22f : .30f), r, 1.f);
            const float hs = std::clamp(cover.w * .40f, 34.f, 70.f);
            fill_circle(cover.cx(), cover.cy(), hs * .68f, alpha_c(pal_.heart, pal_.light ? .12f : .18f));
            draw_icon(Icon::heart, {cover.cx() - hs * .5f, cover.cy() - hs * .5f, hs, hs}, pal_.heart, 1.6f, pal_.heart);
        }
        if (!layout.stage_meta.empty()) {
            const Rect meta = layout.stage_meta;
            const bool tight = meta.w < 220.f;
            const float title_sz = tight ? ui_type::lg : (layout.stage_art.h >= 156.f ? ui_type::hero : ui_type::xl);
            const float title_h = tight ? 26.f : (layout.stage_art.h >= 156.f ? 42.f : 34.f);
            const float title_y = meta.y + (tight ? 2.f : 14.f);
            draw_text(ui_text(ui_en, L"我喜欢", L"Favorites"), {meta.x, title_y, meta.w, title_h}, title_sz, pal_.ink_primary, 600);
            std::wstring summary = format_track_count(state.favorite_list.size(), ui_en);
            if (fav_total_dur > 0.0) summary += L"    " + format_time(fav_total_dur);
            draw_text(summary, {meta.x, title_y + title_h + 6.f, meta.w, 22.f}, tight ? ui_type::sm : ui_type::md, pal_.ink_secondary, 400);
        }
        if (!layout.gallery_play.empty() && !state.favorite_list.empty()) {
            const bool fav_playing = state.playback.playing && !state.playback.paused && !state.playback.track_id.empty() &&
                std::any_of(state.favorite_list.begin(), state.favorite_list.end(),
                    [&](const FavoriteEntry& e) { return e.track.id == state.playback.track_id; });
            draw_play_pill(layout.gallery_play, Command::fav_track_play, 0, fav_playing, state, hits, 40);
        }
        const bool fav_sheet = !layout.stage_art.empty() && layout.main_panel.w >= 500.f;
        const float fav_max_scroll_pre = compute_detail_max_scroll(state, layout);
        const bool fav_has_sb = fav_max_scroll_pre > 1.f && !layout.track_scrollbar.empty();
        const float fav_sheet_right = std::max(layout.track_header.right(),
            layout.track_scrollbar.empty() ? layout.track_header.right() : (layout.track_scrollbar.right() + 2.f));
        const float fav_vis_right = fav_sheet
            ? (fav_has_sb ? (layout.track_scrollbar.cx() - 6.f) : (fav_sheet_right - 8.f))
            : layout.track_rows.right();
        const Rect header = layout.track_header;
        if (fav_sheet) {
            // Borderless Open Editorial Favorites Table resting directly on the living canvas
            const float sheet_right = std::max(header.right(),
                layout.track_scrollbar.empty() ? header.right() : (layout.track_scrollbar.right() + 2.f));
            const Rect sheet_rect{header.x, header.y, std::max(80.f, sheet_right - header.x), header.h};
            const Color hdr_ink = pal_.light ? alpha_c(pal_.ink_muted, .94f) : alpha_c(pal_.ink_secondary, .86f);
            const unsigned hdr_wt = pal_.light ? 500u : 600u;
            draw_text(L"#", {layout.track_rows.x + 8.f, header.y, 30.f, header.h},
                12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
            const bool show_alb_col = layout.track_rows.w >= 540.f;
            const float alb_col_w = show_alb_col ? std::min(210.f, layout.track_rows.w * .28f) : 0.f;
            draw_text(ui_text(ui_en, L"曲目", L"Title"), {layout.track_rows.x + 46.f, header.y, std::max(40.f, header.w - 150.f - alb_col_w), header.h},
                12.f, hdr_ink, hdr_wt);
            if (show_alb_col) {
                draw_text(ui_text(ui_en, L"专辑", L"Album"), {fav_vis_right - 96.f - alb_col_w, header.y, alb_col_w - 12.f, header.h},
                    12.f, hdr_ink, hdr_wt);
            }
            draw_text(ui_text(ui_en, L"时长", L"Time"), {fav_vis_right - 58.f, header.y, 44.f, header.h},
                12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_TRAILING, false, false);
            const float hairline = 1.f / std::max(1.f, current_dpi_ / 96.f);
            fill_rect({sheet_rect.x + 14.f, header.bottom(), std::max(0.f, sheet_rect.w - 28.f), hairline},
                alpha_c(pal_.ink_primary, pal_.light ? .075f : .065f));
        } else if (!header.empty()) {
            std::wstring heading = std::wstring(ui_text(ui_en, L"我喜欢    ", L"Favorites    ")) + format_track_count(state.favorite_list.size(), ui_en);
            draw_text(heading, header, ui_type::sm, pal_.ink_muted, 400);
            draw_line(header.x, header.bottom() + 2.f, header.right(), header.bottom() + 2.f, pal_.ring_hairline);
        }
        if (state.favorite_list.empty() && !layout.track_rows.empty()) {
            const float cy = layout.track_rows.y + std::min(72.f, layout.track_rows.h * .42f);
            draw_icon(Icon::heart, {layout.track_rows.cx() - 13.f, cy - 26.f, 26.f, 26.f}, alpha_c(pal_.ink_muted, .55f), 1.45f);
            draw_text(ui_text(ui_en, L"暂无喜欢的曲目", L"No Favorites"), {layout.track_rows.x, cy + 8.f, layout.track_rows.w, 24.f},
                ui_type::md, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (!layout.track_rows.empty()) {
            const size_t fav_count = state.favorite_list.size();
            const float row_step = layout.track_step;
            const float row_height = fav_sheet ? row_step - 4.f : row_step - 2.f;
            const float fav_max_scroll = compute_detail_max_scroll(state, layout);
            const float fav_scroll = std::clamp(state.fav_scroll, 0.f, fav_max_scroll);
            const size_t first_fav = std::min(fav_count, static_cast<size_t>(std::floor(fav_scroll / row_step)));
            const size_t fav_hit_start = hits.size();
            const bool fav_fade = layout.track_rows.bottom() <= layout.dock.y &&
                fav_max_scroll > 2.f && fav_scroll < fav_max_scroll - 2.f && dashboard_surface_.list_fade;
            const float fav_clip_right = std::max(layout.track_rows.right(), fav_vis_right + 1.f);
            if (fav_fade) {
                dashboard_surface_.list_fade->SetStartPoint({0.f, layout.track_rows.y});
                dashboard_surface_.list_fade->SetEndPoint({0.f, layout.track_rows.bottom()});
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(layout.track_rows.x, layout.track_rows.y, fav_clip_right, layout.track_rows.bottom()),
                    nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f,
                    dashboard_surface_.list_fade.Get()), nullptr);
            } else {
                ctx_->PushAxisAlignedClip(D2D1::RectF(layout.track_rows.x, layout.track_rows.y,
                                                      fav_clip_right, layout.track_rows.bottom()),
                                          D2D1_ANTIALIAS_MODE_ALIASED);
            }
            const size_t visible_favs = std::min(fav_count - first_fav,
                static_cast<size_t>(std::ceil(layout.track_rows.h / row_step)) + 2);
            auto is_fav_hovered = [&](size_t idx) {
                return (state.hover_command == Command::fav_track_select || state.hover_command == Command::fav_track_play ||
                    state.hover_command == Command::fav_track_unfav) && state.hover_index == idx;
            };
            const bool show_alb_col = fav_sheet && layout.track_rows.w >= 540.f;
            const float alb_col_w = show_alb_col ? std::min(210.f, layout.track_rows.w * .28f) : 0.f;
            const float fav_pad = fav_sheet ? 8.f : 0.f;
            for (size_t visible = 0; visible < visible_favs; ++visible) {
                const size_t index = first_fav + visible;
                const auto& entry = state.favorite_list[index];
                const auto& track = entry.track;
                const float y = layout.track_rows.y + static_cast<float>(index) * row_step - fav_scroll;
                if (y + row_height < layout.track_rows.y || y > layout.track_rows.bottom()) continue;
                Rect row{layout.track_rows.x, y, std::max(layout.track_rows.w, fav_vis_right - layout.track_rows.x), row_height};
                Rect fav_vrow{row.x + fav_pad, row.y, std::max(0.f, fav_vis_right - (row.x + fav_pad)), row.h};
                const bool active = !state.playback.track_id.empty() && track.id == state.playback.track_id;
                const bool selected = state.selected_fav_index == static_cast<int>(index);
                const bool hovered = is_fav_hovered(index);
                const float idx_x = row.x + (fav_sheet ? 12.f : 5.f);
                draw_detail_track_background(fav_vrow, fav_sheet ? 9.f : ui_radius::sm, active, selected, hovered ? 1.f : 0.f);
                if (!active && !selected && !hovered && index + 1 < fav_count) {
                    if (dashboard_surface_.hair_fade) {
                        const float hx0 = row.x + (fav_sheet ? 50.f : 42.f);
                        const float hx1 = std::max(hx0 + 4.f, fav_vis_right - (fav_sheet ? 14.f : 8.f));
                        dashboard_surface_.hair_fade->SetStartPoint({hx0, row.bottom() + 1.f});
                        dashboard_surface_.hair_fade->SetEndPoint({hx1, row.bottom() + 1.f});
                        ctx_->FillRectangle(D2D1::RectF(hx0, row.bottom() + 1.f, hx1, row.bottom() + 2.f), dashboard_surface_.hair_fade.Get());
                    } else {
                        fill_rect({row.x + (fav_sheet ? 50.f : 42.f), row.bottom() + 1.f,
                            std::max(0.f, fav_vis_right - (row.x + (fav_sheet ? 50.f : 42.f)) - 14.f), 1.f},
                            alpha_c(pal_.divider_subtle, pal_.divider_subtle.a * .55f));
                    }
                }
                if (active) draw_eq_bars({idx_x + 8.f, row.cy() - 7.f, 14.f, 14.f}, state.eq_phase,
                                        state.playback.playing && !state.playback.paused, pal_.accent);
                else if (hovered) draw_icon(Icon::play, {idx_x + 8.f, row.cy() - 7.f, 14.f, 14.f}, pal_.accent, 1.6f);
                else draw_text(std::to_wstring(index + 1), {idx_x, row.y, 30.f, row.h},
                               ui_type::sm, alpha_c(pal_.ink_secondary, .82f), 500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                const bool row_details = row.w >= 240.f;
                const bool show_thumb = row.w >= 280.f && row.h >= 34.f;
                float meta_x = row.x + (fav_sheet ? 50.f : (row_details ? 42.f : 34.f));
                if (show_thumb) {
                    const Rect thumb{meta_x, row.cy() - 15.f, 30.f, 30.f};
                    if (auto* bmp = get_artwork_bitmap(entry.album_key, true, artwork)) draw_rounded_bitmap(bmp, thumb, ui_radius::sm);
                    else draw_cover_placeholder(thumb, ui_radius::sm, false, entry.album_key);
                    stroke_rect(thumb.inset(.5f, .5f), pal_.ring_hairline, ui_radius::sm, 1.f);
                    meta_x = thumb.right() + 10.f;
                }
                const float right_pad = fav_sheet ? 14.f : 6.f;
                const float right_reserved = (row_details ? (82.f + right_pad) : 8.f) + alb_col_w;
                const float title_width = std::max(36.f, fav_vis_right - right_reserved - meta_x);
                const auto& artists = track.credited_artists();
                const bool show_artist = !artists.empty();
                const Color fav_active_title = pal_.light
                    ? lerp_color(pal_.ink_primary, pal_.accent, .62f)
                    : lerp_color(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .36f);
                draw_text(track.title, {meta_x, show_artist ? row.cy() - 18.f : row.y, title_width, show_artist ? 20.f : row.h},
                          fav_sheet ? ui_type::md : ui_type::base, active ? fav_active_title : pal_.ink_primary, active ? 600 : 500);
                if (show_artist) draw_text(artists, {meta_x, row.cy() + 2.f, title_width, 16.f}, 12.5f, alpha_c(pal_.ink_secondary, .90f));
                if (show_alb_col) {
                    draw_text(track.album, {fav_vis_right - right_pad - 82.f - alb_col_w, row.y, alb_col_w - 12.f, row.h},
                        13.f, alpha_c(pal_.ink_secondary, .86f), 400);
                }
                if (row_details) {
                    draw_icon(Icon::heart, {fav_vis_right - right_pad - 68.f, row.cy() - 8.f, 16.f, 16.f},
                        pal_.heart, 1.45f, pal_.heart);
                    draw_text(format_time(track.duration), {fav_vis_right - right_pad - 44.f, row.y, 44.f, row.h},
                        13.f, active ? pal_.ink_primary : alpha_c(pal_.ink_secondary, .94f), active ? 500 : 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                }
                add_hit(hits, row, Command::fav_track_select, index, 28);
                add_hit(hits, {row.x, row.y, fav_sheet ? 46.f : 36.f, row.h}, Command::fav_track_play, index, 31);
                if (row_details) add_hit(hits, {fav_vis_right - right_pad - 74.f, row.y, 28.f, row.h}, Command::fav_track_unfav, index, 32);
            }
            if (fav_fade) ctx_->PopLayer();
            else ctx_->PopAxisAlignedClip();
            const Rect fav_hit_clip{layout.track_rows.x, layout.track_rows.y,
                std::max(layout.track_rows.w, fav_vis_right - layout.track_rows.x), layout.track_rows.h};
            clip_hits(hits, fav_hit_start, fav_hit_clip);
            draw_scrollbar(layout.track_scrollbar, fav_scroll, fav_max_scroll, layout.track_rows.h,
                Command::scroll_detail, ScrollTarget::detail, state, hits, 38);
        }
    } else if (in_overview && !state.albums.empty()) {
        draw_album_wall(layout.overview);
    } else if (in_list && !state.albums.empty()) {
        // Pure typographic borderless editorial song list (zero default cover placeholders, native playlist order)
        const auto& flat = flat_playlist_tracks(state);
        const float list_step = layout.track_step;
        const bool list_sheet = layout.main_panel.w >= 460.f;
        const float list_row_h = list_sheet ? list_step - 4.f : list_step - 2.f;
        const float list_max_scroll = compute_detail_max_scroll(state, layout);
        const bool list_has_sb = list_max_scroll > 1.f && !layout.track_scrollbar.empty();
        const float list_sheet_right = std::max(layout.track_header.right(),
            layout.track_scrollbar.empty() ? layout.track_header.right() : (layout.track_scrollbar.right() + 2.f));
        const float list_vis_right = list_sheet
            ? (list_has_sb ? (layout.track_scrollbar.cx() - 6.f) : (list_sheet_right - 8.f))
            : layout.track_rows.right();
        const float list_pad = list_sheet ? 8.f : 0.f;
        const float list_right_pad = list_sheet ? 14.f : 6.f;
        const uint16_t cols_mask = state.list_columns;
        const bool show_cover = (cols_mask & kListColCover) != 0 && layout.track_rows.w >= 320.f && list_row_h >= 32.f;
        const float list_cover_sz = std::min(30.f, std::max(24.f, list_row_h - 10.f));
        const float list_cover_x = layout.track_rows.x + (list_sheet ? 52.f : 36.f);
        const float list_title_x = show_cover
            ? (list_cover_x + list_cover_sz + 10.f)
            : (layout.track_rows.x + (list_sheet ? 54.f : 36.f));
        const bool want_year   = (cols_mask & kListColYear) != 0 && layout.track_rows.w >= 440.f;
        const bool want_dur    = (cols_mask & kListColDuration) != 0 && layout.track_rows.w >= 200.f;
        const bool want_fav    = (cols_mask & kListColFavorite) != 0 && layout.track_rows.w >= 280.f;
        const bool want_size   = (cols_mask & kListColFileSize) != 0 && layout.track_rows.w >= 540.f;
        const bool want_br     = (cols_mask & kListColBitrate) != 0 && layout.track_rows.w >= 560.f;
        const bool want_sspec  = (cols_mask & kListColSampleSpec) != 0 && layout.track_rows.w >= 560.f;
        const bool want_spec   = (cols_mask & kListColFormat) != 0 && layout.track_rows.w >= 560.f;
        const bool want_trkno  = (cols_mask & kListColTrackNo) != 0 && layout.track_rows.w >= 520.f;
        const bool want_comp   = (cols_mask & kListColComposer) != 0 && layout.track_rows.w >= 620.f;
        const bool want_genre  = (cols_mask & kListColGenre) != 0 && layout.track_rows.w >= 560.f;
        const bool want_alb    = (cols_mask & kListColAlbum) != 0 && layout.track_rows.w >= 500.f;
        const bool want_artist = (cols_mask & kListColArtist) != 0 && layout.track_rows.w >= 520.f;
        constexpr float year_w  = 46.f;
        constexpr float dur_w   = 50.f;
        constexpr float fav_w   = 28.f;
        constexpr float size_w  = 62.f;
        constexpr float br_w    = 74.f;
        constexpr float sspec_w = 62.f;
        constexpr float spec_w  = 56.f;
        constexpr float trkno_w = 48.f;
        const int extra_text_cols = (want_artist ? 1 : 0) + (want_genre ? 1 : 0) + (want_comp ? 1 : 0);
        const float text_scale = extra_text_cols >= 2 ? .78f : (extra_text_cols == 1 ? .88f : 1.f);
        const float alb_w    = want_alb    ? std::clamp(layout.track_rows.w * (.23f * text_scale), 108.f, 280.f) : 0.f;
        const float artist_w = want_artist ? std::clamp(layout.track_rows.w * (.17f * text_scale), 96.f, 224.f) : 0.f;
        const float genre_w  = want_genre  ? std::clamp(layout.track_rows.w * (.11f * text_scale), 76.f, 148.f) : 0.f;
        const float comp_w   = want_comp   ? std::clamp(layout.track_rows.w * (.14f * text_scale), 88.f, 196.f) : 0.f;
        const float breath = list_sheet ? std::clamp((layout.track_rows.w - 500.f) / 360.f, 0.f, 1.f) : 0.f;
        const float col_gap = std::round((extra_text_cols > 0 ? 12.f : 14.f) + (extra_text_cols > 0 ? 8.f : 14.f) * breath);
        const float tight_gap = std::round((extra_text_cols > 0 ? 10.f : 12.f) + (extra_text_cols > 0 ? 8.f : 12.f) * breath);
        // Right-to-left dynamic packing:
        // [Title] [Artist] [Album] [Genre] [Composer] [Track] [Format] [Spec] [Bitrate] [Size] [Favorite] [Duration] [Year]
        struct ListColLayout {
            bool year = false, dur = false, fav = false, size = false, br = false, sspec = false;
            bool spec = false, trkno = false, comp = false, genre = false, alb = false, artist = false;
            float year_x = 0.f, dur_x = 0.f, fav_x = 0.f, size_x = 0.f, br_x = 0.f, sspec_x = 0.f;
            float spec_x = 0.f, trkno_x = 0.f, comp_x = 0.f, genre_x = 0.f, alb_x = 0.f, artist_x = 0.f;
            float first_right = 0.f;
            bool any = false;
        };
        auto pack_list_cols = [&](float right_edge, float base_min_title) -> ListColLayout {
            ListColLayout c{};
            float rp = right_edge - list_right_pad;
            bool hp = false;
            auto try_pack = [&](bool want, float w, float gap, float min_title, bool& out_on, float& out_x) {
                if (!want) return;
                const float cand = rp - (hp ? gap : 0.f) - w;
                if (cand - list_title_x < min_title) return;
                rp = cand;
                out_on = true;
                out_x = cand;
                hp = true;
            };
            try_pack(want_year,   year_w,  col_gap,   std::min(base_min_title, 90.f),  c.year,   c.year_x);
            try_pack(want_dur,    dur_w,   col_gap,   std::min(base_min_title, 80.f),  c.dur,    c.dur_x);
            try_pack(want_fav,    fav_w,   tight_gap, std::min(base_min_title, 80.f),  c.fav,    c.fav_x);
            try_pack(want_size,   size_w,  tight_gap, base_min_title,                  c.size,   c.size_x);
            try_pack(want_br,     br_w,    tight_gap, base_min_title,                  c.br,     c.br_x);
            try_pack(want_sspec,  sspec_w, tight_gap, base_min_title,                  c.sspec,  c.sspec_x);
            try_pack(want_spec,   spec_w,  tight_gap, std::max(base_min_title, 130.f), c.spec,   c.spec_x);
            try_pack(want_trkno,  trkno_w, tight_gap, base_min_title,                  c.trkno,  c.trkno_x);
            try_pack(want_comp,   comp_w,  col_gap,   std::max(base_min_title, 140.f), c.comp,   c.comp_x);
            try_pack(want_genre,  genre_w, col_gap,   std::max(base_min_title, 140.f), c.genre,  c.genre_x);
            try_pack(want_alb,    alb_w,   col_gap,   std::max(base_min_title, 120.f), c.alb,    c.alb_x);
            try_pack(want_artist, artist_w,col_gap,   std::max(base_min_title, 136.f), c.artist, c.artist_x);
            c.any = hp;
            c.first_right = hp ? rp : (right_edge - list_right_pad);
            return c;
        };
        const ListColLayout base_cols = pack_list_cols(list_vis_right, 148.f);
        const float list_first_right = base_cols.first_right;
        auto short_sample_spec_label = [](const Track& track, const std::wstring& fallback_spec) -> std::wstring {
            std::wstring up = track.codec;
            for (auto& ch : up) ch = static_cast<wchar_t>(std::towupper(ch));
            if (track.rate > 0) {
                const bool is_dsd = up.find(L"DSD") != std::wstring::npos || up.find(L"DST") != std::wstring::npos ||
                    (track.bits == 1 && track.rate >= 2822400u);
                if (is_dsd) {
                    const unsigned mult = std::max(1u, static_cast<unsigned>(std::lround(static_cast<double>(track.rate) / 44100.0)));
                    return L"DSD" + std::to_wstring(mult);
                }
                wchar_t rate_buf[24]{};
                if (track.rate % 1000u == 0) {
                    std::swprintf(rate_buf, std::size(rate_buf), L"%u", track.rate / 1000u);
                } else {
                    std::swprintf(rate_buf, std::size(rate_buf), L"%.1f", static_cast<double>(track.rate) / 1000.0);
                }
                if (track.bits > 0) return std::to_wstring(track.bits) + L"/" + rate_buf;
                return std::wstring(rate_buf) + L"k";
            }
            const std::wstring& raw = !track.spec.empty() ? track.spec : fallback_spec;
            const size_t sp = raw.find(L' ');
            if (sp != std::wstring::npos && sp + 1 < raw.size()) return raw.substr(sp + 1);
            return {};
        };
        auto short_file_size_label = [](uint64_t bytes) -> std::wstring {
            if (bytes == 0) return {};
            wchar_t buf[32]{};
            constexpr double kKB = 1024.0;
            constexpr double kMB = 1024.0 * 1024.0;
            constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
            if (bytes >= static_cast<uint64_t>(kGB)) {
                std::swprintf(buf, std::size(buf), L"%.2f GB", static_cast<double>(bytes) / kGB);
            } else if (bytes >= static_cast<uint64_t>(kMB)) {
                const double mb = static_cast<double>(bytes) / kMB;
                std::swprintf(buf, std::size(buf), mb >= 100.0 ? L"%.0f MB" : L"%.1f MB", mb);
            } else {
                std::swprintf(buf, std::size(buf), L"%.0f KB", std::max(1.0, static_cast<double>(bytes) / kKB));
            }
            return buf;
        };
        auto short_track_no_label = [](const Track& track, bool multi_disc) -> std::wstring {
            if (track.number == 0) return {};
            const std::wstring tn = track.number < 10 ? (L"0" + std::to_wstring(track.number)) : std::to_wstring(track.number);
            if (multi_disc || track.disc > 1) return std::to_wstring(std::max(1u, track.disc)) + L"-" + tn;
            return tn;
        };
        auto short_year_label = [](const std::wstring& primary, const std::wstring& fallback) -> std::wstring {
            const std::wstring& raw = !primary.empty() ? primary : fallback;
            if (raw.empty()) return {};
            int run = 0;
            size_t start = 0;
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] >= L'0' && raw[i] <= L'9') {
                    if (run == 0) start = i;
                    if (++run == 4) return raw.substr(start, 4);
                } else {
                    run = 0;
                }
            }
            return raw.size() <= 6 ? raw : raw.substr(0, 4);
        };
        auto short_codec_label = [](const std::wstring& codec, const std::wstring& full_spec) -> std::wstring {
            std::wstring s = !codec.empty() ? codec : full_spec;
            if (s.empty()) return {};
            std::wstring up = s;
            for (auto& ch : up) ch = static_cast<wchar_t>(std::towupper(ch));
            if (up.find(L"FLAC") != std::wstring::npos) return L"FLAC";
            if (up.find(L"ALAC") != std::wstring::npos) return L"ALAC";
            if (up.find(L"DSD") != std::wstring::npos || up.find(L"DST") != std::wstring::npos) return L"DSD";
            if (up.find(L"MONKEY") != std::wstring::npos || up.find(L"APE") != std::wstring::npos) return L"APE";
            if (up.find(L"WAVPACK") != std::wstring::npos) return L"WV";
            if (up.find(L"OPUS") != std::wstring::npos) return L"OPUS";
            if (up.find(L"VORBIS") != std::wstring::npos || up.find(L"OGG") != std::wstring::npos) return L"OGG";
            if (up.find(L"AAC") != std::wstring::npos) return L"AAC";
            if (up.find(L"MP3") != std::wstring::npos || up.find(L"LAYER III") != std::wstring::npos) return L"MP3";
            if (up.find(L"MUSEPACK") != std::wstring::npos) return L"MPC";
            if (up.find(L"WINDOWS MEDIA") != std::wstring::npos || up.find(L"WMA") != std::wstring::npos) return L"WMA";
            if (up.find(L"TTA") != std::wstring::npos) return L"TTA";
            if (up.find(L"TAK") != std::wstring::npos) return L"TAK";
            if (up.find(L"WAV") != std::wstring::npos || up.find(L"PCM") != std::wstring::npos) return L"WAV";
            const size_t cut = up.find_first_of(L" /(");
            if (cut != std::wstring::npos && cut > 0) up.resize(cut);
            return up.size() <= 6 ? up : up.substr(0, 6);
        };
        const bool list_batch = state.selected_track_rows.size() > 1;
        const std::wstring list_batch_lbl = ui_en
            ? (std::to_wstring(state.selected_track_rows.size()) + L" selected")
            : (L"已选 " + std::to_wstring(state.selected_track_rows.size()) + L" 首");
        const Rect hdr = layout.track_header;
        if (!hdr.empty()) {
            const Color hdr_ink = pal_.light ? alpha_c(pal_.ink_muted, .94f) : alpha_c(pal_.ink_secondary, .86f);
            const unsigned hdr_wt = pal_.light ? 500u : 600u;
            draw_text(L"#", {layout.track_rows.x + (list_sheet ? 14.f : 5.f), hdr.y, 28.f, hdr.h},
                12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
            auto draw_hdr_col = [&](const wchar_t* label, Rect cell, size_t sort_id, DWRITE_TEXT_ALIGNMENT align) {
                if (cell.w <= 8.f) return;
                const bool is_sorted = state.active_sort_mode == static_cast<int>(sort_id);
                const bool hov = state.hover_command == Command::list_header_sort && state.hover_index == sort_id;
                const float hv = hover_progress(Command::list_header_sort, sort_id, hov);
                const Rect hit_r{cell.x - 4.f, hdr.y + 3.f, cell.w + 8.f, std::max(16.f, hdr.h - 6.f)};
                if (hv > .02f) {
                    fill_rect(hit_r, alpha_c(pal_.ink_primary, (pal_.light ? .045f : .055f) * hv), 6.f);
                }
                const Color col = is_sorted
                    ? (pal_.light ? pal_.accent : pal_.accent_bright)
                    : lerp_color(hdr_ink, pal_.ink_primary, .62f * hv);
                const unsigned wt = is_sorted ? 600u : hdr_wt;
                const float text_w = measure_text_width(label, 12.f, wt);
                const float arrow_gap = 4.f;
                const float arrow_w = is_sorted ? 7.f : 0.f;
                float arrow_x = cell.x;
                Rect text_r = cell;
                DWRITE_TEXT_ALIGNMENT draw_align = align;
                if (align == DWRITE_TEXT_ALIGNMENT_LEADING) {
                    if (is_sorted) text_r.w = std::max(12.f, cell.w - arrow_w - arrow_gap);
                    arrow_x = std::min(cell.right() - arrow_w, cell.x + text_w + arrow_gap);
                } else if (align == DWRITE_TEXT_ALIGNMENT_TRAILING) {
                    if (is_sorted) text_r.w = std::max(12.f, cell.w - arrow_w - arrow_gap);
                    arrow_x = cell.right() - arrow_w;
                } else {
                    const float total_w = std::min(cell.w, text_w + (is_sorted ? (arrow_gap + arrow_w) : 0.f));
                    const float start_x = cell.x + (cell.w - total_w) * .5f;
                    text_r = {start_x, cell.y, std::max(12.f, total_w - (is_sorted ? (arrow_gap + arrow_w) : 0.f)), cell.h};
                    arrow_x = text_r.right() + arrow_gap;
                    draw_align = DWRITE_TEXT_ALIGNMENT_LEADING;
                }
                draw_text(label, text_r, 12.f, col, wt, draw_align, false, false);
                if (is_sorted) {
                    const float cx = arrow_x + arrow_w * .5f;
                    const float cy = cell.cy() + .5f;
                    const float dy = state.active_sort_desc ? 1.8f : -1.8f;
                    draw_line(cx - 2.6f, cy - dy, cx, cy + dy, col, 1.35f);
                    draw_line(cx, cy + dy, cx + 2.6f, cy - dy, col, 1.35f);
                }
                add_hit(hits, hit_r, Command::list_header_sort, sort_id, 34);
            };
            const float title_hdr_lim = list_first_right - 12.f;
            const wchar_t* title_col = ui_text(ui_en, L"曲目", L"Title");
            const bool title_sorted = state.active_sort_mode == 0;
            const float title_word_w = measure_text_width(title_col, 12.f, title_sorted ? 600u : hdr_wt) + (title_sorted ? 16.f : 6.f);
            const float title_hit_w = list_batch
                ? std::min(std::max(32.f, title_hdr_lim - list_title_x), title_word_w + 8.f)
                : std::max(32.f, title_hdr_lim - list_title_x);
            draw_hdr_col(title_col, {list_title_x, hdr.y, title_hit_w, hdr.h}, 0, DWRITE_TEXT_ALIGNMENT_LEADING);
            if (list_batch) {
                const float pill_x = list_title_x + title_word_w + 10.f;
                if (pill_x + 52.f < title_hdr_lim) {
                    const float bw = std::clamp(measure_text_width(list_batch_lbl, 11.f, 600) + 16.f, 52.f, title_hdr_lim - pill_x);
                    const Rect bpill{pill_x, hdr.cy() - 9.5f, bw, 19.f};
                    fill_rect(bpill, pal_.active_pill_bg, 9.5f);
                    stroke_rect(bpill.inset(.5f, .5f), pal_.active_pill_border, 9.5f, .85f);
                    draw_text(list_batch_lbl, bpill, 11.f, pal_.light ? pal_.accent : pal_.accent_bright, 600,
                        DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
                }
            }
            if (base_cols.artist) {
                draw_hdr_col(ui_text(ui_en, L"艺术家", L"Artist"), {base_cols.artist_x, hdr.y, artist_w - 8.f, hdr.h}, 1, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            if (base_cols.alb) {
                draw_hdr_col(ui_text(ui_en, L"专辑", L"Album"), {base_cols.alb_x, hdr.y, alb_w - 8.f, hdr.h}, 2, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            if (base_cols.genre) {
                draw_hdr_col(ui_text(ui_en, L"流派", L"Genre"), {base_cols.genre_x, hdr.y, genre_w - 8.f, hdr.h}, 10, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            if (base_cols.comp) {
                draw_hdr_col(ui_text(ui_en, L"作曲", L"Composer"), {base_cols.comp_x, hdr.y, comp_w - 8.f, hdr.h}, 11, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            if (base_cols.trkno) {
                draw_hdr_col(ui_text(ui_en, L"音轨", L"Track"), {base_cols.trkno_x, hdr.y, trkno_w, hdr.h}, 12, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (base_cols.spec) {
                draw_hdr_col(ui_text(ui_en, L"格式", L"Format"), {base_cols.spec_x, hdr.y, spec_w, hdr.h}, 6, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (base_cols.sspec) {
                draw_hdr_col(ui_text(ui_en, L"规格", L"Spec"), {base_cols.sspec_x, hdr.y, sspec_w, hdr.h}, 7, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (base_cols.br) {
                draw_hdr_col(ui_text(ui_en, L"码率", L"Bitrate"), {base_cols.br_x, hdr.y, br_w, hdr.h}, 8, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            if (base_cols.size) {
                draw_hdr_col(ui_text(ui_en, L"大小", L"Size"), {base_cols.size_x, hdr.y, size_w, hdr.h}, 9, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            if (base_cols.fav) {
                const bool fav_sorted = state.active_sort_mode == 13;
                const bool fav_hov = state.hover_command == Command::list_header_sort && state.hover_index == 13;
                const float hv = hover_progress(Command::list_header_sort, 13, fav_hov);
                const Rect fhit{base_cols.fav_x - 2.f, hdr.y + 3.f, fav_w + 4.f, std::max(16.f, hdr.h - 6.f)};
                if (hv > .02f) fill_rect(fhit, alpha_c(pal_.ink_primary, (pal_.light ? .045f : .055f) * hv), 6.f);
                if (fav_sorted || hv > .02f) {
                    const Color hc = fav_sorted ? pal_.heart : lerp_color(hdr_ink, pal_.ink_primary, .6f * hv);
                    draw_icon(Icon::heart, {base_cols.fav_x + (fav_w - 12.f) * .5f, hdr.cy() - 6.f, 12.f, 12.f},
                        hc, 1.45f, fav_sorted && state.active_sort_desc ? hc : Color{0, 0, 0, 0});
                }
                add_hit(hits, fhit, Command::list_header_sort, 13, 34);
            }
            if (base_cols.dur) {
                draw_hdr_col(ui_text(ui_en, L"时长", L"Time"), {base_cols.dur_x, hdr.y, dur_w, hdr.h}, 3, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            if (base_cols.year) {
                draw_hdr_col(ui_text(ui_en, L"年份", L"Year"), {base_cols.year_x, hdr.y, year_w, hdr.h}, 5, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            const float hairline = 1.f / std::max(1.f, current_dpi_ / 96.f);
            if (dashboard_surface_.hair_fade) {
                const float hx0 = hdr.x + (list_sheet ? 10.f : 0.f);
                const float hx1 = std::max(hx0 + 4.f, list_sheet_right - (list_sheet ? 10.f : 0.f));
                dashboard_surface_.hair_fade->SetStartPoint({hx0, hdr.bottom()});
                dashboard_surface_.hair_fade->SetEndPoint({hx1, hdr.bottom()});
                ctx_->FillRectangle(D2D1::RectF(hx0, hdr.bottom(), hx1, hdr.bottom() + hairline),
                    dashboard_surface_.hair_fade.Get());
            } else {
                fill_rect({hdr.x + 12.f, hdr.bottom(), std::max(0.f, list_sheet_right - hdr.x - 24.f), hairline},
                    alpha_c(pal_.ink_primary, pal_.light ? .075f : .065f));
            }
        }
        if (!layout.track_rows.empty()) {
            const float list_scroll = std::clamp(state.list_scroll, 0.f, list_max_scroll);
            const auto [first_row, last_row] = visible_row_range(flat.size(), list_scroll, layout.track_rows.h, list_step, list_row_h);
            const size_t list_hit_start = hits.size();
            const float list_clip_right = std::max(layout.track_rows.right(), list_vis_right + 1.f);
            const bool list_fade = layout.track_rows.bottom() <= layout.dock.y &&
                list_max_scroll > 2.f && list_scroll < list_max_scroll - 2.f && dashboard_surface_.list_fade;
            if (list_fade) {
                dashboard_surface_.list_fade->SetStartPoint({0.f, layout.track_rows.y});
                dashboard_surface_.list_fade->SetEndPoint({0.f, layout.track_rows.bottom()});
                ctx_->PushLayer(D2D1::LayerParameters(
                    D2D1::RectF(layout.track_rows.x, layout.track_rows.y, list_clip_right, layout.track_rows.bottom()),
                    nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f,
                    dashboard_surface_.list_fade.Get()), nullptr);
            } else {
                ctx_->PushAxisAlignedClip(D2D1::RectF(layout.track_rows.x, layout.track_rows.y,
                    list_clip_right, layout.track_rows.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
            }
            auto is_list_hovered = [&](size_t idx) {
                return (state.hover_command == Command::track_select || state.hover_command == Command::track_play_pause ||
                    state.hover_command == Command::track_fav) && state.hover_index == idx;
            };
            const Color active_title_ink = pal_.light
                ? lerp_color(pal_.ink_primary, pal_.accent, .62f)
                : lerp_color(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .36f);
            const bool playing_now = state.playback.playing && !state.playback.paused;
            for (size_t index = first_row; index < last_row; ++index) {
                const Album* trk_alb = nullptr;
                size_t alb_idx = 0, trk_idx = 0;
                const Track* trk_ptr = playlist_track_at(state, index, &trk_alb, &alb_idx, &trk_idx);
                if (!trk_ptr || !trk_alb) continue;
                const Track& track = *trk_ptr;
                const float y = layout.track_rows.y + static_cast<float>(index) * list_step - list_scroll;
                if (y + list_row_h < layout.track_rows.y - 4.f || y > layout.track_rows.bottom() + 4.f) continue;
                const Rect row{layout.track_rows.x, y, layout.track_rows.w, list_row_h};
                const Rect visual_row{row.x + list_pad, row.y, std::max(0.f, list_vis_right - (row.x + list_pad)), row.h};
                const bool active = state.track_is_current(*trk_alb, trk_idx);
                const bool selected = state.track_row_selected(index);
                const bool hovered = is_list_hovered(index);
                const float row_hover = hover_progress(Command::track_select, index, hovered);
                const bool key_focused = state.focus_command == Command::track_select && state.focus_index == index;
                const float idx_x = row.x + (list_sheet ? 14.f : 5.f);
                const float row_r = list_sheet ? 10.f : 8.f;
                const bool dragging_row = state.drag_track_row >= 0 && static_cast<size_t>(state.drag_track_row) == index;
                if (dragging_row) {
                    fill_rect(visual_row, alpha_c(pal_.accent, pal_.light ? .10f : .14f), row_r);
                    stroke_rect(visual_row.inset(.5f, .5f), alpha_c(pal_.accent, .52f), row_r, 1.f);
                } else {
                    draw_detail_track_background(visual_row, row_r, active, selected, row_hover);
                }
                if (active && !reduced_motion_ && !snapshot_mode_ && state.locate_pulse_until > state.visual_time) {
                    const float remain = static_cast<float>(std::clamp((state.locate_pulse_until - state.visual_time) / 0.72, 0.0, 1.0));
                    const float fade = remain * remain;
                    const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                    fill_rect(visual_row, alpha_c(acc, (pal_.light ? .14f : .20f) * fade), row_r);
                    stroke_rect(visual_row.inset(.5f, .5f), alpha_c(acc, (pal_.light ? .46f : .62f) * fade), row_r, 1.3f);
                    visual_animation_ = true;
                }
                if (key_focused && !dragging_row && !selected && !active) {
                    fill_rect(visual_row, alpha_c(pal_.light ? pal_.accent : pal_.ink_primary, pal_.light ? .040f : .038f), row_r);
                    stroke_rect(visual_row.inset(.5f, .5f), alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, .28f), row_r, .85f);
                }
                if (list_sheet && !active && !selected && !hovered && index + 1 < flat.size()) {
                    const bool next_emph = state.flat_track_is_current(index + 1) ||
                        state.track_row_selected(index + 1) || is_list_hovered(index + 1);
                    if (!next_emph) {
                        const float hair = 1.f / std::max(1.f, current_dpi_ / 96.f);
                        const float hx0 = list_title_x;
                        const float hx1 = list_vis_right - list_right_pad;
                        if (hx1 > hx0 + 16.f) {
                            if (dashboard_surface_.hair_fade) {
                                dashboard_surface_.hair_fade->SetStartPoint({hx0, row.bottom() + 1.5f});
                                dashboard_surface_.hair_fade->SetEndPoint({hx1, row.bottom() + 1.5f});
                                dashboard_surface_.hair_fade->SetOpacity(pal_.light ? .70f : .62f);
                                ctx_->FillRectangle(D2D1::RectF(hx0, row.bottom() + 1.5f, hx1, row.bottom() + 1.5f + hair),
                                    dashboard_surface_.hair_fade.Get());
                                dashboard_surface_.hair_fade->SetOpacity(1.f);
                            } else {
                                fill_rect({hx0, row.bottom() + 1.5f, hx1 - hx0, hair},
                                    alpha_c(pal_.ink_primary, pal_.light ? .045f : .038f));
                            }
                        }
                    }
                }
                const Rect pb_icon{idx_x + 7.f, row.cy() - 7.f, 14.f, 14.f};
                const bool btn_hov = state.hover_command == Command::track_play_pause && state.hover_index == index;
                if (btn_hov || (hovered && !active)) {
                    fill_circle(pb_icon.cx(), pb_icon.cy(), 11.5f,
                        btn_hov ? pal_.active_pill_bg : alpha_c(pal_.ink_primary, pal_.light ? .06f : .08f));
                    draw_icon(active && playing_now ? Icon::pause : Icon::play, pb_icon, pal_.accent, 1.6f);
                } else if (active) {
                    draw_eq_bars(pb_icon, state.eq_phase, playing_now, pal_.light ? pal_.accent : pal_.accent_bright);
                } else {
                    const size_t disp_num = index + 1;
                    const std::wstring num_str = disp_num < 10 ? (L"0" + std::to_wstring(disp_num)) : std::to_wstring(disp_num);
                    draw_text(num_str, {idx_x, row.y, 28.f, row.h},
                        12.f, pal_.light
                            ? alpha_c(selected ? pal_.ink_secondary : pal_.ink_muted, selected ? .96f : .90f)
                            : alpha_c(pal_.ink_secondary, selected ? .98f : .80f),
                        500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                }

                if (show_cover) {
                    const Rect thumb{list_cover_x, std::round(row.cy() - list_cover_sz * .5f), list_cover_sz, list_cover_sz};
                    const float thumb_r = 6.f;
                    if (auto* bmp = get_artwork_bitmap(trk_alb->key, true, artwork)) draw_rounded_bitmap(bmp, thumb, thumb_r);
                    else draw_cover_placeholder(thumb, thumb_r, false, trk_alb->key);
                    stroke_rect(thumb.inset(.5f, .5f), pal_.ring_hairline, thumb_r, .85f);
                }

                // Avoid overlapping floating locate_btn on rows near the bottom-right corner
                const bool loc_overlaps = !layout.locate_btn.empty() &&
                    row.bottom() > layout.locate_btn.y - 2.f && row.y < layout.locate_btn.bottom() + 2.f &&
                    list_vis_right > layout.locate_btn.x - 6.f;
                const float eff_right = loc_overlaps ? std::min(list_vis_right, layout.locate_btn.x - 6.f) : list_vis_right;
                const ListColLayout rc = loc_overlaps ? pack_list_cols(eff_right, 120.f) : base_cols;
                const float title_right = (rc.any
                    ? std::min(list_first_right, rc.first_right) : (eff_right - list_right_pad)) - 14.f;
                const float title_w = std::max(40.f, title_right - list_title_x);
                const auto& artists = track.credited_artists();
                const bool two_line = !rc.artist && !artists.empty() && list_step >= 46.f;
                const float title_sz = (list_step >= 48.f) ? 14.5f : 13.5f;
                if (state.hover_command == Command::track_select && state.hover_index == index && state.hover_dwell >= .25 &&
                    measure_text_width(track.title, title_sz, active ? 600 : 500) > title_w) {
                    hover_track_title_ = track.title;
                }
                draw_text(track.title,
                    {list_title_x, two_line ? (row.cy() - 17.f) : row.y, title_w, two_line ? 19.f : row.h},
                    title_sz, active ? active_title_ink : pal_.ink_primary, active ? 600 : 500);
                if (two_line) {
                    draw_text(artists, {list_title_x, row.cy() + 2.f, title_w, 16.f}, 12.5f,
                        alpha_c(pal_.ink_secondary, hovered ? .98f : .88f));
                }
                const Color meta_ink = alpha_c(pal_.ink_secondary, active ? .96f : (hovered ? .96f : .86f));
                const Color tech_ink = alpha_c(pal_.ink_secondary, active ? .96f : (hovered ? .94f : .82f));
                if (rc.artist && !artists.empty()) {
                    draw_text(artists, {rc.artist_x, row.y, artist_w - 8.f, row.h}, 13.f, meta_ink, 400);
                }
                if (rc.alb) {
                    const std::wstring& alb_txt = !track.album.empty() ? track.album : trk_alb->title;
                    if (!alb_txt.empty()) {
                        draw_text(alb_txt, {rc.alb_x, row.y, alb_w - 8.f, row.h}, 13.f, meta_ink, 400);
                    }
                }
                if (rc.genre && !track.genre.empty()) {
                    draw_text(track.genre, {rc.genre_x, row.y, genre_w - 8.f, row.h}, 12.5f, tech_ink, 400);
                }
                if (rc.comp && !track.composer.empty()) {
                    draw_text(track.composer, {rc.comp_x, row.y, comp_w - 8.f, row.h}, 12.5f, tech_ink, 400);
                }
                if (rc.trkno) {
                    const std::wstring tn_txt = short_track_no_label(track, album_is_multi_disc(*trk_alb));
                    if (!tn_txt.empty()) {
                        draw_text(tn_txt, {rc.trkno_x, row.y, trkno_w, row.h}, 12.f, tech_ink, 400,
                            DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                    }
                }
                if (rc.spec) {
                    const std::wstring& full_spec = !track.spec.empty() ? track.spec : trk_alb->spec;
                    const std::wstring badge_txt = short_codec_label(track.codec, full_spec);
                    if (!badge_txt.empty()) {
                        const bool hr = is_hires_spec(full_spec);
                        const bool show_pill = active || hovered;
                        const float badge_w = std::min(spec_w, std::max(40.f,
                            measure_text_width(badge_txt, 12.f, (hr && show_pill) ? 600 : 500, true) + 12.f));
                        const Rect sp{rc.spec_x + (spec_w - badge_w) * .5f, row.cy() - 10.5f, badge_w, 21.f};
                        if (hr && show_pill) {
                            fill_rect(sp, alpha_c(pal_.accent, active ? (pal_.light ? .10f : .15f) : (pal_.light ? .065f : .095f)), 10.5f);
                        }
                        const Color sp_ink = (hr && show_pill)
                            ? alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, active ? .98f : .92f)
                            : alpha_c(pal_.ink_secondary, active ? .96f : (hovered ? .94f : .84f));
                        draw_text(badge_txt, sp, 12.f, sp_ink, (hr && show_pill) ? 600 : 500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                    }
                }
                if (rc.sspec) {
                    const std::wstring ss_txt = short_sample_spec_label(track, trk_alb->spec);
                    if (!ss_txt.empty()) {
                        draw_text(ss_txt, {rc.sspec_x, row.y, sspec_w, row.h}, 12.f, tech_ink, 500,
                            DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                    }
                }
                if (rc.br && track.bitrate > 0) {
                    draw_text(std::to_wstring(track.bitrate) + L" kbps", {rc.br_x, row.y, br_w, row.h},
                        12.f, tech_ink, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                }
                if (rc.size) {
                    const std::wstring sz_txt = short_file_size_label(track.file_size);
                    if (!sz_txt.empty()) {
                        draw_text(sz_txt, {rc.size_x, row.y, size_w, row.h}, 12.f, tech_ink, 400,
                            DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                    }
                }
                if (rc.fav) {
                    const bool fav_hov = state.hover_command == Command::track_fav && state.hover_index == index;
                    const float heart_vis = track.favorite ? 1.f
                        : (fav_hov ? 1.f : (row_hover > .02f ? (.34f + row_hover * .46f) : (active ? .44f : (pal_.light ? .34f : .30f))));
                    if (track.favorite) {
                        fill_circle(rc.fav_x + fav_w * .5f, row.cy(), fav_hov ? 11.5f : 9.5f,
                            alpha_c(pal_.heart, fav_hov ? (pal_.light ? .16f : .24f) : (pal_.light ? .09f : .13f)));
                    } else if (fav_hov) {
                        fill_circle(rc.fav_x + fav_w * .5f, row.cy(), 11.f, alpha_c(pal_.ink_primary, pal_.light ? .065f : .09f));
                    }
                    const Color heart_stroke = track.favorite
                        ? pal_.heart
                        : (fav_hov ? pal_.ink_primary : alpha_c(pal_.ink_secondary, heart_vis));
                    draw_icon(Icon::heart, {rc.fav_x + (fav_w - 14.f) * .5f, row.cy() - 7.f, 14.f, 14.f},
                        heart_stroke, 1.5f, track.favorite ? pal_.heart : Color{0, 0, 0, 0});
                }
                if (rc.dur) {
                    draw_text(format_time(track.duration), {rc.dur_x, row.y, dur_w, row.h},
                        13.f, active ? pal_.ink_primary : alpha_c(pal_.ink_secondary, hovered ? 1.f : .94f),
                        active ? 500 : 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                }
                if (rc.year) {
                    const std::wstring yr_txt = short_year_label(track.year, trk_alb->year);
                    if (!yr_txt.empty()) {
                        draw_text(yr_txt, {rc.year_x, row.y, year_w, row.h}, 12.5f,
                            tech_ink, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
                    }
                }
                const Rect row_hit{row.x, row.y, std::max(row.w, list_vis_right - row.x), row.h};
                add_hit(hits, row_hit, Command::track_select, index, 28);
                add_hit(hits, {row.x, row.y, list_sheet ? 48.f : 36.f, row.h}, Command::track_play_pause, index, 31);
                if (rc.fav) add_hit(hits, {rc.fav_x, row.y, fav_w, row.h}, Command::track_fav, index, 32);
            }
            if (state.drag_track_row >= 0 && state.drag_track_playlist < 0 && state.drag_track_insert >= 0) {
                const size_t ins = std::min<size_t>(static_cast<size_t>(state.drag_track_insert), flat.size());
                const float ins_y = layout.track_rows.y + static_cast<float>(ins) * list_step - list_scroll - 1.f;
                if (ins_y >= layout.track_rows.y - 2.f && ins_y <= layout.track_rows.bottom() + 2.f) {
                    fill_rect({layout.track_rows.x + 8.f, ins_y, layout.track_rows.w - 16.f, 2.f}, pal_.accent, 1.f);
                }
            }
            if (list_fade) ctx_->PopLayer();
            else ctx_->PopAxisAlignedClip();
            const Rect list_hit_clip{layout.track_rows.x, layout.track_rows.y,
                std::max(layout.track_rows.w, list_vis_right - layout.track_rows.x), layout.track_rows.h};
            clip_hits(hits, list_hit_start, list_hit_clip);
            draw_scrollbar(layout.track_scrollbar, list_scroll, list_max_scroll, layout.track_rows.h,
                Command::scroll_detail, ScrollTarget::detail, state, hits, 38);
        }
    } else if (album && !layout.gallery_art.empty()) {
        const Rect stage = layout.cover_stage;
        const size_t hit_start = hits.size();
        ctx_->PushAxisAlignedClip(D2D1::RectF(layout.main_panel.x, layout.main_panel.y,
            layout.main_panel.right(), layout.main_panel.bottom()), D2D1_ANTIALIAS_MODE_ALIASED);
        {
            const Rect cover = layout.gallery_art;
            const Rect clip = !layout.horizontal_gallery
                ? Rect{layout.main_panel.x, layout.main_header.bottom() + 6.f,
                    layout.main_panel.w, std::max(0.f, layout.main_panel.bottom() - (layout.main_header.bottom() + 6.f))}
                : stage;
            const int count = static_cast<int>(state.albums.size());
            const bool loop_cf = count >= 5;
            const float visible = layout.width < 600.f ? 2.65f : (stage.w >= 920.f ? 7.25f : (stage.w >= 700.f ? 6.25f : (stage.w >= 520.f ? 4.85f : 3.25f)));
            // Keep bilateral symmetry when wrapping even album counts (avoid a duplicate index showing only on the left flank)
            const float max_delta = loop_cf ? std::min(visible, static_cast<float>(count) * .5f - .05f) : visible;
            struct Sleeve {
                int index;
                float delta;
                float offset = 0.f;
                float size = 0.f;
                float angle = 0.f;
                float cos_ry = 1.f;
                float sl_w_frac = 1.f;
                float sl_h_frac = 1.f;
                float inner_ext = 0.f;
                float outer_ext = 0.f;
                float vinyl_pad = 0.f;
            };
            std::vector<Sleeve> sleeves;
            for (int offset = -7; offset <= 7; ++offset) {
                const int index = loop_cf ? mod_int(center_index + offset, count) : center_index + offset;
                if (index < 0 || index >= count) continue;
                if (std::any_of(sleeves.begin(), sleeves.end(), [&](const auto& item) { return item.index == index; })) continue;
                const double raw_pos = tracks_view ? static_cast<double>(center_index) : state.cf.pos;
                const double position = loop_cf ? raw_pos : std::clamp(raw_pos, 0.0, static_cast<double>(std::max(0, count - 1)));
                const double delta = loop_cf ? wrap_delta(index - position, count) : index - position;
                if (std::abs(delta) < max_delta) sleeves.push_back({index, static_cast<float>(delta)});
            }
            // Sculptural 3D CoverFlow gallery with exact perspective-projected edge-to-edge flush alignment
            auto sleeve_w_frac = [&](int idx) -> float {
                if (idx < 0 || idx >= count || !artwork) return 1.f;
                const Pixels* px = artwork(state.albums[static_cast<size_t>(idx)].key);
                if (!px || px->width == 0 || px->height == 0) return 1.f;
                const float raw_ar = static_cast<float>(px->width) / static_cast<float>(px->height);
                const float aspect = std::abs(raw_ar - 1.f) < 0.06f ? 1.f : std::clamp(raw_ar, 0.66f, 1.48f);
                return aspect < 1.f ? aspect : 1.f;
            };
            auto sleeve_h_frac = [&](int idx) -> float {
                if (idx < 0 || idx >= count || !artwork) return 1.f;
                const Pixels* px = artwork(state.albums[static_cast<size_t>(idx)].key);
                if (!px || px->width == 0 || px->height == 0) return 1.f;
                const float raw_ar = static_cast<float>(px->width) / static_cast<float>(px->height);
                const float aspect = std::abs(raw_ar - 1.f) < 0.06f ? 1.f : std::clamp(raw_ar, 0.66f, 1.48f);
                return aspect > 1.f ? (1.f / aspect) : 1.f;
            };
            const bool vinyl_spinning = state.playback.playing && !state.playback.paused;
            const float half_stage = layout.main_panel.w * .5f;
            const float edge_gap = std::clamp(cover.w * .016f, 4.f, 7.f);
            for (auto& sleeve : sleeves) {
                const float delta = sleeve.delta;
                const float distance = std::abs(delta);
                const float d_lin = std::min(1.f, distance);
                const float u = d_lin * d_lin * (3.f - 2.f * d_lin);
                const float tail = std::max(0.f, distance - 1.f);
                const float s_curve = static_cast<float>(std::atan(static_cast<double>(delta) * 1.80) / (3.14159265358979323846 * 0.5));
                const float scale = 1.f - u * .14f - std::min(6.0f, tail) * .036f;
                sleeve.angle = -s_curve * 63.f;
                sleeve.size = cover.w * scale;
                const float abs_rad = std::abs(sleeve.angle) * 3.14159265f / 180.f;
                sleeve.cos_ry = std::max(.32f, std::cos(abs_rad));
                sleeve.sl_w_frac = sleeve_w_frac(sleeve.index);
                sleeve.sl_h_frac = sleeve_h_frac(sleeve.index);
                // Exact D2D 3DPerspectiveTransform screen-space left/right projected extents from card center
                const float half_w = sleeve.size * sleeve.sl_w_frac * .5f;
                const float s_ratio = sleeve.size / 328.f;
                const float depth_d = 680.f * s_ratio;
                const float tz = -(u * 155.f + tail * 78.f) * s_ratio;
                const float sin_a = std::sin(abs_rad);
                const float x_rot = half_w * sleeve.cos_ry;
                sleeve.inner_ext = x_rot * depth_d / std::max(1.f, depth_d - (tz - half_w * sin_a));
                sleeve.outer_ext = x_rot * depth_d / std::max(1.f, depth_d - (tz + half_w * sin_a));
                // Keep exact bilateral symmetry between the center playing album and both left & right neighbors
                sleeve.vinyl_pad = 0.f;
            }
            // Place sleeves in exact edge-to-edge flush order from center outward (zero overlap, constant hairline gap)
            std::vector<Sleeve*> ordered;
            ordered.reserve(sleeves.size());
            for (auto& sl : sleeves) ordered.push_back(&sl);
            std::sort(ordered.begin(), ordered.end(), [](const Sleeve* a, const Sleeve* b) { return a->delta < b->delta; });
            auto right_it = std::find_if(ordered.begin(), ordered.end(), [](const Sleeve* s) { return s->delta >= 0.f; });
            if (right_it != ordered.end() && right_it != ordered.begin()) {
                Sleeve* left0 = *(right_it - 1);
                Sleeve* right0 = *right_it;
                const float span = std::max(1e-4f, right0->delta - left0->delta);
                const float t = std::clamp(-left0->delta / span, 0.f, 1.f);
                const float pair_dist = left0->inner_ext + edge_gap + left0->vinyl_pad + right0->inner_ext;
                left0->offset = -t * pair_dist;
                right0->offset = (1.f - t) * pair_dist;
                float cursor_r = right0->offset + right0->outer_ext + right0->vinyl_pad;
                for (auto it = right_it + 1; it != ordered.end(); ++it) {
                    (*it)->offset = cursor_r + edge_gap + (*it)->inner_ext;
                    cursor_r = (*it)->offset + (*it)->outer_ext + (*it)->vinyl_pad;
                }
                float cursor_l = left0->offset - left0->outer_ext;
                for (auto it = right_it - 1; it != ordered.begin();) {
                    --it;
                    (*it)->offset = cursor_l - edge_gap - (*it)->inner_ext;
                    cursor_l = (*it)->offset - (*it)->outer_ext;
                }
            } else if (right_it != ordered.end()) {
                Sleeve* right0 = *right_it;
                right0->offset = 0.f;
                float cursor_r = right0->outer_ext + right0->vinyl_pad;
                for (auto it = right_it + 1; it != ordered.end(); ++it) {
                    (*it)->offset = cursor_r + edge_gap + (*it)->inner_ext;
                    cursor_r = (*it)->offset + (*it)->outer_ext + (*it)->vinyl_pad;
                }
            } else if (!ordered.empty()) {
                Sleeve* left0 = ordered.back();
                left0->offset = 0.f;
                float cursor_l = -left0->outer_ext;
                for (auto it = ordered.end() - 1; it != ordered.begin();) {
                    --it;
                    (*it)->offset = cursor_l - edge_gap - (*it)->inner_ext;
                    cursor_l = (*it)->offset - (*it)->outer_ext;
                }
            }
            std::sort(sleeves.begin(), sleeves.end(), [](const Sleeve& a, const Sleeve& b) { return std::abs(a.delta) > std::abs(b.delta); });
            for (const auto& sleeve : sleeves) {
                const float distance = std::abs(sleeve.delta);
                const float angle = sleeve.angle;
                const float size = sleeve.size;
                const float offset = sleeve.offset;
                const Rect image{cover.cx() + offset - size * .5f, cover.cy() - size * .5f, size, size};
                const auto& alb_item = state.albums[sleeve.index];
                const bool slot_hovered = state.hover_command == Command::coverflow_slot && state.hover_index == static_cast<size_t>(sleeve.index);
                const float slot_h = hover_progress(Command::coverflow_slot, sleeve.index, slot_hovered);
                const bool alb_playing = (state.playback.playing || state.playback.paused) && album_matches_playback(state, alb_item);
                page_cover(alb_item.key, image, clip);
                auto& item = page_motion.covers.back();
                item.is_coverflow = true;
                item.rotation_y = angle;
                item.distance = distance;
                item.hover = slot_h;
                item.is_playing = alb_playing;
                item.playing_badge = 0.f;
                item.reflection = (!layout.horizontal_gallery && cover.h >= 210.f) ? 1.f : 0.f;
                item.baseline_y = cover.bottom();
                const float ext_left = sleeve.delta >= 0.f ? sleeve.inner_ext : sleeve.outer_ext;
                const float ext_right = sleeve.delta >= 0.f ? sleeve.outer_ext : sleeve.inner_ext;
                const float projected = ext_left + ext_right;
                // Smooth panoramic fade near outer stage edge & far wings so sleeves fill the stage cleanly
                const float dist_fade = std::clamp(1.f - std::max(0.f, distance - 3.3f) * .16f, 0.f, 1.f);
                const float wing_fade = std::clamp((visible - distance) / .95f, 0.f, 1.f);
                const float stage_clear = (half_stage - (std::abs(offset) + projected * .06f));
                const float stage_fade = distance < 1.05f ? 1.f : std::clamp((stage_clear + 72.f) / 130.f, 0.f, 1.f);
                item.opacity = dist_fade * wing_fade * stage_fade;
                const float left = std::max(image.cx() - ext_left, clip.x);
                const float right = std::min(image.cx() + ext_right, clip.right());
                if (item.opacity > .05f && right > left + 1.f) {
                    const float app = std::clamp(distance, 0.f, 1.f);
                    const float u = app * app * (3.f - 2.f * app);
                    const float tail = std::max(0.f, distance - 1.f);
                    const float s_ratio = size / 328.f;
                    const float depth_screen = 680.f * s_ratio;
                    const float tz = -(u * 155.f + tail * 78.f) * s_ratio;
                    const float depth_factor = depth_screen / std::max(240.f * s_ratio, depth_screen - tz);
                    const float target_bottom = cover.bottom() - (u * 7.f + tail * 6.f) * s_ratio;
                    const float proj_h = std::max(16.f, size * sleeve.sl_h_frac * depth_factor);
                    const float hit_top = std::max(clip.y, target_bottom - proj_h);
                    const float hit_bot = std::min(clip.bottom(), target_bottom);
                    const Rect hit_rect{left, hit_top, right - left, std::max(0.f, hit_bot - hit_top)};
                    if (!hit_rect.empty()) {
                        if (!tracks_view) {
                            add_hit(hits, hit_rect, Command::coverflow_slot, sleeve.index,
                                distance < .5f ? 36 : 33 - static_cast<int>(distance));
                        } else if (distance > .5f) {
                            add_hit(hits, hit_rect, Command::amber_select_album, sleeve.index, 32);
                        } else {
                            add_hit(hits, hit_rect, Command::amber_gallery, 0, 34);
                        }
                    }
                }
            }
            // Poised Flow Exhibition Placard with cached radial readability scrim (zero per-frame brush allocation)
            const Rect footer = layout.gallery_caption;
            if (!layout.horizontal_gallery && dashboard_surface_.cf_caption_scrim) {
                const float gx = footer.cx();
                const float gy = footer.cy() + 10.f;
                const float rx = std::min(footer.w * .52f, 260.f);
                const float ry = 68.f;
                dashboard_surface_.cf_caption_scrim->SetCenter({gx, gy});
                dashboard_surface_.cf_caption_scrim->SetRadiusX(rx);
                dashboard_surface_.cf_caption_scrim->SetRadiusY(ry);
                ctx_->FillRectangle(D2D1::RectF(gx - rx, gy - ry, gx + rx, gy + ry), dashboard_surface_.cf_caption_scrim.Get());
            }
            const bool tall_footer = footer.h >= 66.f;
            const float title_h = tall_footer ? 40.f : 32.f;
            const float line_gap = tall_footer ? 7.f : 5.f;
            const float artist_h = 26.f;
            const float total_h = title_h + line_gap + artist_h;
            const float y0 = footer.y + std::max(0.f, (footer.h - total_h) * .5f);
            const Rect title{footer.x, y0, footer.w, title_h};
            const Rect artist{footer.x, title.bottom() + line_gap, footer.w, artist_h};
            const float title_size = tall_footer ? 32.f : 24.f;
            const float artist_size = tall_footer ? 17.5f : 15.5f;
            page_caption(*album, title, artist, title_size, artist_size, false, false, false);
            add_hit(hits, footer, Command::coverflow_footer, center_index, 40);
        }
        auto action = [&](Rect rect, Icon icon, Command command, bool primary) {
            if (rect.empty()) return;
            if (primary) {
                const bool hovered = state.hover_command == command;
                const bool pressed = state.press_command == command;
                const float hover = hover_progress(command, 0, hovered);
                const float inset_v = pressed ? .75f : (-0.45f * hover);
                const Rect disc = rect.inset(inset_v, inset_v);
                const float r = disc.h * .5f;
                if (pal_.light) {
                    // Soft ambient light cradle + fresh translucent jewel-accent satin pill
                    if (dashboard_surface_.dock_play_glow) {
                        const float gx = disc.w * 1.40f, gy = disc.h * 1.90f;
                        dashboard_surface_.dock_play_glow->SetCenter({disc.cx(), disc.cy() + 2.f});
                        dashboard_surface_.dock_play_glow->SetRadiusX(gx);
                        dashboard_surface_.dock_play_glow->SetRadiusY(gy);
                        dashboard_surface_.dock_play_glow->SetOpacity(.78f + .22f * hover);
                        ctx_->FillRectangle(D2D1::RectF(disc.cx() - gx, disc.cy() + 2.f - gy, disc.cx() + gx, disc.cy() + 2.f + gy),
                            dashboard_surface_.dock_play_glow.Get());
                        dashboard_surface_.dock_play_glow->SetOpacity(1.f);
                    }
                    const Color jewel_top = lerp_oklab(pal_.accent, pal_.accent_bright, .44f);
                    const Color jewel_bot = lerp_oklab(pal_.accent, pal_.accent_bright, .08f);
                    draw_soft_shadow(disc, r, 18.f, 5.f + 1.f * hover, .10f + .04f * hover);
                    const D2D1_GRADIENT_STOP jstops[] = {
                        {0.f, D2D1::ColorF(jewel_top.r, jewel_top.g, jewel_top.b, .92f)},
                        {1.f, D2D1::ColorF(jewel_bot.r, jewel_bot.g, jewel_bot.b, .96f)}};
                    ComPtr<ID2D1GradientStopCollection> jc;
                    ComPtr<ID2D1LinearGradientBrush> jbr;
                    if (SUCCEEDED(ctx_->CreateGradientStopCollection(jstops, 2, &jc)) &&
                        SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({disc.x, disc.y}, {disc.x, disc.bottom()}), jc.Get(), &jbr))) {
                        ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), r, r), jbr.Get());
                    } else {
                        fill_rect(disc, alpha_c(jewel_top, .94f), r);
                    }
                    if (dashboard_surface_.dock_gloss) {
                        dashboard_surface_.dock_gloss->SetStartPoint({0.f, disc.y});
                        dashboard_surface_.dock_gloss->SetEndPoint({0.f, disc.y + disc.h * .58f});
                        dashboard_surface_.dock_gloss->SetOpacity(.48f);
                        ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), r, r),
                            dashboard_surface_.dock_gloss.Get());
                        dashboard_surface_.dock_gloss->SetOpacity(1.f);
                    }
                    if (dashboard_surface_.dock_sheen && disc.w > r * 2.f + 8.f) {
                        const float sx0 = disc.x + r * .72f, sx1 = disc.right() - r * .72f;
                        dashboard_surface_.dock_sheen->SetStartPoint({sx0, disc.y + .8f});
                        dashboard_surface_.dock_sheen->SetEndPoint({sx1, disc.y + .8f});
                        dashboard_surface_.dock_sheen->SetOpacity(.66f);
                        ctx_->FillRectangle(D2D1::RectF(sx0, disc.y + .6f, sx1, disc.y + 1.4f), dashboard_surface_.dock_sheen.Get());
                        dashboard_surface_.dock_sheen->SetOpacity(1.f);
                    }
                    if (hover > .01f) fill_rect(disc, rgba(0xff, 0xff, 0xff, .12f * hover), r);
                    stroke_rect(disc.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .30f), r, .9f);
                    if (disc.w >= 72.f) {
                        const std::wstring_view txt = icon == Icon::pause ? ui_text(ui_en, L"暂停", L"Pause") : ui_text(ui_en, L"播放", L"Play");
                        const float tw = measure_text_width(txt, 13.5f, 600);
                        const float sx = disc.cx() - (14.f + 6.f + tw) * .5f;
                        draw_icon(icon, {sx + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.f, 14.f, 14.f}, pal_.play_ink, 1.75f);
                        draw_text(txt, {sx + 20.f, disc.y, tw + 4.f, disc.h}, 13.5f, pal_.play_ink, 600);
                    } else {
                        draw_icon(icon, {disc.cx() - 7.f + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.f, 14.f, 14.f}, pal_.play_ink, 1.75f);
                    }
                    add_hit(hits, rect, command, center_index, 70);
                    return;
                }
                // Silky translucent smoked-accent glass pill dissolving smoothly into the dark stage
                if (dashboard_surface_.dock_play_glow) {
                    const float gx = disc.w * 1.40f, gy = disc.h * 1.90f;
                    dashboard_surface_.dock_play_glow->SetCenter({disc.cx(), disc.cy() + 2.f});
                    dashboard_surface_.dock_play_glow->SetRadiusX(gx);
                    dashboard_surface_.dock_play_glow->SetRadiusY(gy);
                    dashboard_surface_.dock_play_glow->SetOpacity(.72f + .28f * hover);
                    ctx_->FillRectangle(D2D1::RectF(disc.cx() - gx, disc.cy() + 2.f - gy, disc.cx() + gx, disc.cy() + 2.f + gy),
                        dashboard_surface_.dock_play_glow.Get());
                    dashboard_surface_.dock_play_glow->SetOpacity(1.f);
                }
                const Color acc = pal_.accent_bright;
                draw_soft_shadow(disc, r, 18.f, 4.f + .8f * hover, .24f + .06f * hover);
                const Color g_top = lerp_oklab(rgba(0xff, 0xff, 0xff), acc, .38f);
                const Color g_bot = lerp_oklab(rgba(0xd8, 0xe0, 0xf2), pal_.accent, .48f);
                const D2D1_GRADIENT_STOP gstops[] = {
                    {0.f, D2D1::ColorF(g_top.r, g_top.g, g_top.b, .26f + .08f * hover)},
                    {1.f, D2D1::ColorF(g_bot.r, g_bot.g, g_bot.b, .12f + .06f * hover)}};
                ComPtr<ID2D1GradientStopCollection> gc;
                ComPtr<ID2D1LinearGradientBrush> gbr;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(gstops, 2, &gc)) &&
                    SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({disc.x, disc.y}, {disc.x, disc.bottom()}), gc.Get(), &gbr))) {
                    ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), r, r), gbr.Get());
                } else {
                    fill_rect(disc, alpha_c(g_top, .20f), r);
                }
                if (dashboard_surface_.dock_sheen && disc.w > r * 2.f + 8.f) {
                    const float sx0 = disc.x + r * .72f, sx1 = disc.right() - r * .72f;
                    dashboard_surface_.dock_sheen->SetStartPoint({sx0, disc.y + .75f});
                    dashboard_surface_.dock_sheen->SetEndPoint({sx1, disc.y + .75f});
                    dashboard_surface_.dock_sheen->SetOpacity(.58f);
                    ctx_->FillRectangle(D2D1::RectF(sx0, disc.y + .6f, sx1, disc.y + 1.4f), dashboard_surface_.dock_sheen.Get());
                    dashboard_surface_.dock_sheen->SetOpacity(1.f);
                }
                if (dashboard_surface_.dock_caustic && disc.w > r * 2.f + 8.f) {
                    const float cx0 = disc.x + r * .76f, cx1 = disc.right() - r * .76f;
                    dashboard_surface_.dock_caustic->SetStartPoint({cx0, disc.bottom() - 1.2f});
                    dashboard_surface_.dock_caustic->SetEndPoint({cx1, disc.bottom() - 1.2f});
                    dashboard_surface_.dock_caustic->SetOpacity(.42f);
                    ctx_->FillRectangle(D2D1::RectF(cx0, disc.bottom() - 1.6f, cx1, disc.bottom() - .6f), dashboard_surface_.dock_caustic.Get());
                    dashboard_surface_.dock_caustic->SetOpacity(1.f);
                }
                stroke_rect(disc.inset(.5f, .5f), alpha_c(lerp_oklab(rgba(0xff, 0xff, 0xff), acc, .32f), .20f + .10f * hover), r, .9f);
                const Color fg = rgba(0xff, 0xff, 0xff, .98f);
                if (disc.w >= 72.f) {
                    const std::wstring_view txt = icon == Icon::pause ? ui_text(ui_en, L"暂停", L"Pause") : ui_text(ui_en, L"播放", L"Play");
                    const float tw = measure_text_width(txt, 13.5f, 600);
                    const float sx = disc.cx() - (14.f + 6.f + tw) * .5f;
                    draw_icon(icon, {sx + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.f, 14.f, 14.f}, fg, 1.75f);
                    draw_text(txt, {sx + 20.f, disc.y, tw + 4.f, disc.h}, 13.5f, fg, 600);
                } else {
                    draw_icon(icon, {disc.cx() - 7.f + (icon == Icon::play ? 1.f : 0.f), disc.cy() - 7.f, 14.f, 14.f}, fg, 1.75f);
                }
                add_hit(hits, rect, command, center_index, 70);
                return;
            }
            const bool hovered = state.hover_command == command;
            const bool pressed = state.press_command == command;
            const float hover = hover_progress(command, 0, hovered);
            const Rect disc = rect.inset(pressed ? .5f : 0.f, pressed ? .5f : 0.f);
            const float r = disc.h * .5f;
            draw_soft_shadow(disc, r, 9.f, 2.f, (pal_.light ? .05f : .12f) + .04f * hover);
            draw_glass_capsule(disc, r, hover, pressed, false, 1.f);
            draw_icon(icon, disc.inset((disc.w - 15.f) * .5f, (disc.h - 15.f) * .5f),
                lerp_color(pal_.ink_secondary, pal_.ink_primary, .74f + .26f * hover), 1.7f);
            add_hit(hits, rect, command, center_index, 70);
        };
        const bool playing = album_matches_playback(state, *album) && state.playback.playing && !state.playback.paused;
        action(layout.gallery_play, playing ? Icon::pause : Icon::play,
            tracks_view ? Command::detail_play : Command::coverflow_quick_play, true);
        action(layout.track_toggle, Icon::plus, Command::detail_enqueue, false);
        expand_pill(layout.tracks_expand, tracks_view);
        // Refined continuous carousel pagination indicator (up to 11 dots, smoothly centered, edge-tapered, zero hover shift)
        if (!layout.horizontal_gallery && !tracks_view && state.albums.size() > 1 &&
            !layout.gallery_play.empty() && layout.gallery_play.bottom() + 26.f <= layout.dock.y - 10.f) {
            const int total_albs = static_cast<int>(state.albums.size());
            const int max_dots = std::min(total_albs, 11);
            const bool loop_dots = total_albs >= 5;
            int start_idx = 0;
            if (total_albs > max_dots) {
                start_idx = std::clamp(center_index - max_dots / 2, 0, total_albs - max_dots);
            }
            const float dot_y = layout.gallery_play.bottom() + 18.f;
            const float dot_h = 4.5f;
            const float active_w = 18.f;
            const float idle_w = 4.5f;
            const float dot_gap = 6.5f;
            struct DotEntry { int idx; float w; float h; float close; float edge_s; bool hov; };
            DotEntry dots[11]{};
            float total_w = 0.f;
            for (int di = 0; di < max_dots; ++di) {
                const int idx = start_idx + di;
                const float dist = std::abs(static_cast<float>(
                    loop_dots ? wrap_delta(idx - state.cf.pos, total_albs) : (idx - state.cf.pos)));
                const float close = std::clamp(1.f - dist, 0.f, 1.f);
                const bool hov = state.hover_command == Command::coverflow_slot && state.hover_index == static_cast<size_t>(idx);
                const bool is_edge = total_albs > max_dots &&
                    ((di == 0 && start_idx > 0) || (di == max_dots - 1 && start_idx + max_dots < total_albs));
                const float edge_s = is_edge ? .72f : 1.f;
                const float w = (idle_w + (active_w - idle_w) * close) * (close > .1f ? 1.f : edge_s);
                const float h = dot_h * (close > .1f ? 1.f : edge_s);
                dots[di] = {idx, w, h, close, edge_s, hov};
                total_w += w;
            }
            total_w += static_cast<float>(max_dots - 1) * dot_gap;
            float dx = layout.cover_stage.cx() - total_w * .5f;
            const Color active_c = pal_.light
                ? lerp_color(pal_.ink_primary, pal_.accent, .48f)
                : lerp_color(rgba(0xff, 0xfd, 0xf8), pal_.accent_bright, .24f);
            for (int di = 0; di < max_dots; ++di) {
                const auto& d = dots[di];
                const Rect pill{dx, dot_y - d.h * .5f, d.w, d.h};
                const Color idle_c = d.hov
                    ? alpha_c(active_c, .76f)
                    : alpha_c(pal_.ink_primary, (pal_.light ? .18f : .24f) * (d.edge_s < 1.f ? .65f : 1.f));
                const Color col = lerp_color(idle_c, alpha_c(active_c, pal_.light ? .90f : .94f), d.close);
                fill_rect(pill, col, d.h * .5f);
                if (d.close < .5f) {
                    add_hit(hits, {dx - 3.f, dot_y - 10.f, d.w + 6.f, 20.f}, Command::coverflow_slot, static_cast<size_t>(d.idx), 46);
                }
                dx += d.w + dot_gap;
            }
        }
        ctx_->PopAxisAlignedClip();
        clip_hits(hits, hit_start, layout.main_panel);
    } else if (album && !layout.stage_art.empty()) {
        // Re-architected Borderless Editorial Studio Hero:
        // Left: Canonical 1:1 LP Jacket with Tactile Recessed Vinyl Peek + Soft Aura
        // Right: Generous Editorial Typography, Clean Spec/Metadata Row, and Refined Action Capsules
        const Rect slot = layout.stage_art;
        const Rect cover = fit_cover_rect(album->key, artwork, slot, true, false);
        const bool alb_playing = album_matches_playback(state, *album) && state.playback.playing && !state.playback.paused;
        if (frame_backdrop_px_) draw_hero_aura(frame_backdrop_key_, frame_backdrop_px_, cover, pal_.light ? .68f : .92f);
        const float peek_room = std::max(0.f, layout.stage_meta.x - cover.right() - 22.f);
        if (cover.h >= 120.f && peek_room >= 20.f) {
            draw_vinyl_peek(cover, std::min(peek_room, 36.f), alb_playing);
        }
        const Rect detail_clip{
            layout.main_panel.x,
            layout.main_header.bottom() + 2.f,
            layout.main_panel.w,
            std::max(0.f, layout.main_panel.bottom() - (layout.main_header.bottom() + 2.f))};
        page_cover(album->key, cover, detail_clip);
        add_hit(hits, cover, Command::toggle_cover_lightbox, center_index, 38);

        const Rect meta = layout.stage_meta;
        const bool inline_actions = !layout.gallery_play.empty() && layout.gallery_play.y < meta.y + 42.f;
        const float text_max_w = inline_actions
            ? std::max(40.f, layout.gallery_play.x - meta.x - 10.f)
            : meta.w;
        const bool tight_meta = text_max_w < 220.f || inline_actions;
        const bool hero_banner = !tight_meta && layout.stage_art.h >= 140.f;
        if (hero_banner) {
            // Proportioned Editorial Hierarchy emphasizing Album Name + Artist + Year + Format inside a sleeker hero
            const float top_y = meta.y + 2.f;
            const bool grand_hero = layout.stage_art.h >= 180.f;
            const float max_title_sz = grand_hero ? 32.f : 28.f;
            const float mid_title_sz = grand_hero ? 26.f : 23.f;
            const float big_w = measure_text_width(album->title, max_title_sz, 700);
            const float mid_w = measure_text_width(album->title, mid_title_sz, 700);
            const float avail_above_act = !layout.gallery_play.empty()
                ? (layout.gallery_play.y - top_y - 10.f) : (meta.h - 46.f);
            const bool has_year = !album->year.empty();
            const bool two_line = mid_w > text_max_w * 1.02f && avail_above_act >= (has_year ? 128.f : 104.f);
            const float title_sz = two_line ? (grand_hero ? 24.f : 22.f)
                : (big_w <= text_max_w ? max_title_sz : (mid_w <= text_max_w ? mid_title_sz : 23.f));
            const float title_h = two_line ? (grand_hero ? 54.f : 48.f) : (title_sz >= 30.f ? 38.f : 32.f);
            const float airy = std::clamp((avail_above_act - (two_line ? 118.f : 102.f)) / 42.f, 0.f, 1.f);
            draw_text(album->title, {meta.x, top_y, text_max_w, title_h}, title_sz, pal_.ink_primary, 700,
                DWRITE_TEXT_ALIGNMENT_LEADING, false, true, two_line);

            float cursor_y = top_y + title_h + std::round((two_line ? 5.f : 6.f) + 4.f * airy);
            const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
            if (!album->artist.empty()) {
                const float artist_sz = grand_hero ? 17.5f : 16.f;
                draw_text(album->artist, {meta.x, cursor_y, text_max_w, 24.f}, artist_sz,
                    lerp_color(pal_.ink_primary, pal_.ink_secondary, pal_.light ? .18f : .24f), 600);
                cursor_y += std::round(29.f + 6.f * airy);
            }

            // Single calm inline editorial metadata line (interactive spec pill + clean spaced year, track count, duration)
            const float spec_y = cursor_y;
            const float chip_h = grand_hero ? 24.f : 22.f;
            const float chip_sz = grand_hero ? 12.5f : 11.5f;
            if (layout.gallery_play.empty() || spec_y + chip_h <= layout.gallery_play.y - 6.f) {
                float mx = meta.x;
                const std::wstring& hero_spec = !album->spec.empty()
                    ? album->spec : (!album->tracks.empty() ? album->tracks.front().spec : std::wstring{});
                if (!hero_spec.empty() && mx + 36.f < meta.right()) {
                    const bool hr = is_hires_spec(hero_spec);
                    const bool hov = state.hover_command == Command::toggle_signal_path || state.signal_path_open;
                    const float cw = std::min(meta.right() - mx, measure_text_width(hero_spec, chip_sz, 600, true) + 18.f);
                    const Rect chip{mx, spec_y, cw, chip_h};
                    const Color bg = hr
                        ? (pal_.light ? alpha_c(pal_.accent, hov ? .14f : .08f) : alpha_c(pal_.accent, hov ? .22f : .12f))
                        : (pal_.light ? alpha_c(pal_.ink_primary, hov ? .09f : .045f) : alpha_c(pal_.ink_primary, hov ? .11f : .055f));
                    const Color fg = hr
                        ? (pal_.light ? pal_.accent : pal_.accent_bright)
                        : (hov ? pal_.ink_primary : pal_.ink_secondary);
                    fill_rect(chip, bg, chip_h * .5f);
                    if (hov) {
                        stroke_rect(chip.inset(.5f, .5f),
                            hr ? alpha_c(pal_.accent, pal_.light ? .34f : .44f)
                               : alpha_c(pal_.ink_primary, pal_.light ? .16f : .22f),
                            chip_h * .5f, .85f);
                    }
                    draw_text(hero_spec, chip, chip_sz, alpha_c(fg, hr ? .96f : .88f), 600,
                        DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                    add_hit(hits, chip, Command::toggle_signal_path, 0, 42);
                    mx += cw + 14.f;
                }
                auto draw_meta_text = [&](const std::wstring& txt) {
                    if (txt.empty() || mx + 24.f >= meta.right()) return;
                    const float tw = std::min(meta.right() - mx, measure_text_width(txt, chip_sz, 500, true) + 4.f);
                    draw_text(txt, {mx, spec_y, tw, chip_h}, chip_sz,
                        alpha_c(pal_.ink_secondary, pal_.light ? .82f : .80f), 500,
                        DWRITE_TEXT_ALIGNMENT_LEADING, true, false);
                    mx += tw + 14.f;
                };
                if (has_year) draw_meta_text(album->year);
                if (!album->tracks.empty()) draw_meta_text(format_tracks_short(album->tracks.size(), ui_en));
                if (album->total_duration > 0.0) draw_meta_text(format_time(album->total_duration));
            }
        } else {
            const float title_h = tight_meta ? 24.f : 30.f;
            const float title_y = meta.y + (inline_actions ? (meta.h - title_h - 20.f) * .5f : 0.f);
            const float title_sz = tight_meta ? 15.5f : ui_type::xl;
            const float artist_sz = tight_meta ? ui_type::sm : ui_type::md;
            const float artist_y = title_y + title_h + (tight_meta ? 2.f : 6.f);
            page_caption(*album, {meta.x, title_y, text_max_w, title_h},
                {meta.x, artist_y, text_max_w, 20.f}, title_sz, artist_sz,
                false, false, inline_actions);
        }
        draw_play_pill(layout.gallery_play, Command::detail_play, center_index, alb_playing, state, hits, 40);
        auto draw_hero_action_chip = [&](Rect r, Icon icon, Command cmd, const wchar_t* label = nullptr, bool quiet_danger = false) {
            if (r.empty()) return;
            const bool hov = state.hover_command == cmd;
            const bool prs = state.press_command == cmd;
            const float hover = hover_progress(cmd, 0, hov);
            const Rect disc = r.inset(prs ? .65f : 0.f, prs ? .65f : 0.f);
            const float rad = disc.h * .5f;
            if (quiet_danger && hero_banner) {
                const Rect ghost{disc.cx() - 17.f, disc.cy() - 17.f, 34.f, 34.f};
                const float gr = 17.f;
                if (prs || hover > .01f) {
                    fill_rect(ghost, alpha_c(pal_.heart, (pal_.light ? .10f : .16f) * std::max(hover, prs ? 1.f : 0.f)), gr);
                    stroke_rect(ghost.inset(.5f, .5f), alpha_c(pal_.heart, .42f * std::max(hover, prs ? 1.f : 0.f)), gr, 1.f);
                }
                draw_icon(icon, ghost.inset((ghost.w - 15.f) * .5f, (ghost.h - 15.f) * .5f),
                    lerp_color(alpha_c(pal_.ink_muted, .68f), pal_.heart, hover), 1.6f);
            } else {
                if (quiet_danger && hover > .01f) {
                    draw_soft_shadow(disc, rad, 9.f, 2.f, (pal_.light ? .045f : .12f) * hover);
                    fill_rect(disc, alpha_c(pal_.heart, (pal_.light ? .12f : .18f) * hover), rad);
                    stroke_rect(disc.inset(.5f, .5f), alpha_c(pal_.heart, .46f * hover), rad, 1.f);
                } else {
                    draw_soft_shadow(disc, rad, 10.f, 2.f + .5f * hover, (pal_.light ? .055f : .16f) + .04f * hover);
                    draw_glass_capsule(disc, rad, hover, prs, false, 1.f);
                }
                const Color fg = lerp_color(lerp_color(pal_.ink_secondary, pal_.ink_primary, .76f),
                    quiet_danger ? pal_.heart : pal_.ink_primary, hover);
                if (label && disc.w >= 70.f) {
                    const float tw = measure_text_width(label, 13.f, 500);
                    const float sx = disc.cx() - (15.f + 6.f + tw) * .5f;
                    draw_icon(icon, {sx, disc.cy() - 7.5f, 15.f, 15.f}, fg, 1.7f);
                    draw_text(label, {sx + 21.f, disc.y, tw + 4.f, disc.h}, 13.f, fg, 500, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
                } else {
                    draw_icon(icon, disc.inset((disc.w - 16.f) * .5f, (disc.h - 16.f) * .5f), fg, 1.7f);
                }
            }
            add_hit(hits, r, cmd, center_index, 40);
        };
        draw_hero_action_chip(layout.tracks_expand, Icon::shuffle, Command::detail_shuffle, ui_text(ui_en, L"随机", L"Shuffle"));
        draw_hero_action_chip(layout.track_toggle, Icon::plus, Command::detail_enqueue);
        if (!state.catalog_playlist_id.empty() && state.catalog_playlist_id == state.active_playlist_id) {
            draw_hero_action_chip(layout.album_delete, Icon::trash, Command::delete_album, nullptr, true);
        }
    } else if (!album) {
        // Minimalist First-Run / Empty-Library Stage (centered cleanly across Album Wall and CoverFlow modes)
        const Rect stage = !layout.overview.empty()
            ? layout.overview
            : Rect{
                layout.main_header.x,
                layout.main_header.bottom() + 12.f,
                std::max(0.f, layout.main_header.w),
                std::max(0.f, (dock_in_center ? (layout.dock.y - 16.f) : (center_bottom - 14.f)) - (layout.main_header.bottom() + 12.f))};
        const bool roomy = stage.w >= 420.f && stage.h >= 260.f;
        const bool show_mark = stage.h >= 180.f;
        const float mark_h = roomy ? 30.f : 22.f;
        const float mark_gap = show_mark ? (roomy ? 18.f : 12.f) : 0.f;

        const wchar_t* title_lbl = ui_text(ui_en, L"添加音乐", L"Add Music");
        const wchar_t* folder_lbl = ui_text(ui_en, L"添加文件夹", L"Add Folder");
        const wchar_t* files_lbl = ui_text(ui_en, L"添加文件", L"Add Files");
        const float btn_font = roomy ? 13.f : 12.5f;
        const float fw = measure_text_width(folder_lbl, btn_font, 500);
        const float mw = measure_text_width(files_lbl, btn_font, 500);
        const float btn_h = roomy ? 36.f : 31.f;
        const float p1_w = std::max(roomy ? 128.f : 110.f, fw + 44.f);
        const float p2_w = std::max(roomy ? 114.f : 98.f, mw + 42.f);
        const float btn_gap = 10.f;
        const bool stacked_btns = stage.w < (p1_w + btn_gap + p2_w + 32.f);
        const float actions_h = stacked_btns ? (btn_h * 2.f + 10.f) : btn_h;
        const float title_h = roomy ? 28.f : 24.f;
        const float title_gap = roomy ? 20.f : 14.f;
        const float total_h = (show_mark ? mark_h + mark_gap : 0.f) + title_h + title_gap + actions_h;
        float cursor_y = stage.y + std::max(8.f, (stage.h - total_h) * .45f);

        // Pure minimalist open-air 5-bar acoustic mark (zero card box, zero decorative backdrop)
        if (show_mark) {
            const float cx = std::round(stage.cx());
            const float cy = std::round(cursor_y + mark_h * .5f);
            const float bar_w = roomy ? 2.4f : 2.0f;
            const float bar_gap = roomy ? 5.2f : 4.2f;
            const float heights[5] = {.30f, .62f, 1.0f, .54f, .28f};
            const float total_bw = bar_w * 5.f + bar_gap * 4.f;
            const float bx0 = cx - total_bw * .5f;
            const Color base = pal_.light ? pal_.ink_secondary : pal_.ink_primary;
            for (int bi = 0; bi < 5; ++bi) {
                const float bh = std::max(bar_w, mark_h * heights[bi]);
                const float bx = bx0 + bi * (bar_w + bar_gap);
                const float a = (bi == 2) ? (pal_.light ? .48f : .56f)
                    : ((bi == 1 || bi == 3) ? (pal_.light ? .34f : .38f) : (pal_.light ? .22f : .24f));
                fill_rect({bx, cy - bh * .5f, bar_w, bh}, alpha_c(base, a), bar_w * .5f);
            }
            cursor_y += mark_h + mark_gap;
        }

        draw_text(title_lbl, {stage.x + 12.f, cursor_y, std::max(40.f, stage.w - 24.f), title_h},
            roomy ? 19.f : 16.f, pal_.ink_primary, 500, DWRITE_TEXT_ALIGNMENT_CENTER);
        cursor_y += title_h + title_gap;

        const float row_y = std::round(cursor_y);
        Rect add_folder, add_files;
        if (stacked_btns) {
            const float bw = std::min(std::max(p1_w, p2_w), std::max(120.f, stage.w - 24.f));
            add_folder = {std::round(stage.cx() - bw * .5f), row_y, bw, btn_h};
            add_files = {std::round(stage.cx() - bw * .5f), row_y + btn_h + 10.f, bw, btn_h};
        } else {
            const float total_w = p1_w + btn_gap + p2_w;
            const float row_x = std::round(stage.cx() - total_w * .5f);
            add_folder = {row_x, row_y, p1_w, btn_h};
            add_files = {row_x + p1_w + btn_gap, row_y, p2_w, btn_h};
        }
        // Primary Action: Add Folder (calm frosted glass pill)
        {
            const bool hov = state.hover_command == Command::browse_add_folder;
            const bool prs = state.press_command == Command::browse_add_folder;
            const float hover = hover_progress(Command::browse_add_folder, 0u, hov);
            const Rect pill = add_folder.inset(prs ? .6f : 0.f, prs ? .6f : 0.f);
            const float r = pill.h * .5f;
            if (pal_.light) {
                draw_soft_shadow(pill, r, 10.f, 2.f, .06f + .035f * hover);
                fill_rect(pill, rgba(0xff, 0xff, 0xff, .88f + .10f * hover), r);
                stroke_rect(pill.inset(.5f, .5f), rgba(0x18, 0x1c, 0x26, .09f + .04f * hover), r, .85f);
            } else {
                fill_rect(pill, rgba(0xff, 0xff, 0xff, .12f + .06f * hover), r);
                stroke_rect(pill.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .19f + .07f * hover), r, .85f);
            }
            const Color p_ink = pal_.ink_primary;
            const float sx = pill.cx() - (14.f + 6.5f + fw) * .5f;
            draw_icon(Icon::folder, {sx, pill.cy() - 7.f, 14.f, 14.f}, p_ink, 1.5f);
            draw_text(folder_lbl, {sx + 20.5f, pill.y, fw + 4.f, pill.h}, btn_font, p_ink, 500);
            add_hit(hits, add_folder, Command::browse_add_folder, 0u, 70);
        }
        // Secondary Action: Add Files (quieter sheer glass pill)
        {
            const float hover = hover_progress(Command::browse_add_files, 0u, state.hover_command == Command::browse_add_files);
            const bool prs = state.press_command == Command::browse_add_files;
            const Rect pill = add_files.inset(prs ? .6f : 0.f, prs ? .6f : 0.f);
            const float r = pill.h * .5f;
            if (pal_.light) {
                fill_rect(pill, rgba(0xff, 0xff, 0xff, .46f + .32f * hover), r);
                stroke_rect(pill.inset(.5f, .5f), rgba(0x18, 0x1c, 0x26, .075f + .04f * hover), r, .85f);
            } else {
                fill_rect(pill, rgba(0xff, 0xff, 0xff, .045f + .065f * hover), r);
                stroke_rect(pill.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .10f + .08f * hover), r, .85f);
            }
            const Color fg = lerp_color(pal_.ink_secondary, pal_.ink_primary, .58f + .42f * hover);
            const float sx = pill.cx() - (14.f + 5.5f + mw) * .5f;
            draw_icon(Icon::plus, {sx, pill.cy() - 7.f, 14.f, 14.f}, fg, 1.5f);
            draw_text(files_lbl, {sx + 19.5f, pill.y, mw + 4.f, pill.h}, btn_font, fg, 500);
            add_hit(hits, add_files, Command::browse_add_files, 0u, 70);
        }
    }
    const bool split_detail = tracks_view && album && layout.detail_split;
    const bool track_sheet = tracks_view && album && !layout.stage_art.empty() && layout.main_panel.w >= 500.f;
    const float row_step = layout.track_step;
    const auto* track_layout = tracks_view && album && (track_sheet || !layout.track_rows.empty())
        ? &amber_detail_track_layout(*album, row_step) : nullptr;
    const bool show_track_favorite = layout.track_rows.w >= 240.f;
    const bool show_track_duration = layout.track_rows.w >= 180.f;
    const bool show_track_spec = layout.track_rows.w >= 360.f;
    const bool show_track_bitrate = layout.track_rows.w >= 460.f && track_layout && track_layout->has_bitrate;
    const float track_max_scroll = compute_detail_max_scroll(state, layout);
    const bool has_track_sb = track_max_scroll > 1.f && !layout.track_scrollbar.empty();
    const float sheet_right_edge = std::max(layout.track_header.right(),
        layout.track_scrollbar.empty() ? layout.track_header.right() : (layout.track_scrollbar.right() + 2.f));
    const float visual_row_right = (split_detail || track_sheet)
        ? (has_track_sb ? (layout.track_scrollbar.cx() - 6.f) : (sheet_right_edge - 8.f))
        : layout.track_rows.right();
    const float sheet_pad = track_sheet ? 8.f : 0.f;
    const float row_right_pad = (split_detail || track_sheet) ? 14.f : 6.f;
    constexpr float duration_width = 52.f;
    constexpr float fav_width = 28.f;
    const float bitrate_width = show_track_bitrate ? 78.f : 0.f;
    const float spec_width = show_track_spec ? (layout.track_rows.w >= 560.f ? 92.f : 64.f) : 0.f;
    // Balanced studio-editorial tabular spacing: poised breathing room between Format / Bitrate / Heart / Duration without desert gaps or cramping
    const float track_title_x = layout.track_rows.x + ((split_detail || track_sheet) ? 54.f : 36.f);
    const float col_duration_x = visual_row_right - row_right_pad - duration_width;
    const float breath = (split_detail || track_sheet)
        ? std::clamp((layout.track_rows.w - 480.f) / 360.f, 0.f, 1.f)
        : 0.f;
    const float dur_gap = std::round(16.f + 22.f * breath);
    const float fav_gap = std::round(16.f + 26.f * breath);
    const float br_gap  = std::round(14.f + 24.f * breath);
    const float col_fav_x = show_track_favorite ? (col_duration_x - dur_gap - fav_width) : col_duration_x;
    const float col_bitrate_x = show_track_bitrate
        ? ((show_track_favorite ? col_fav_x : col_duration_x) - fav_gap - bitrate_width)
        : (show_track_favorite ? col_fav_x : col_duration_x);
    const float col_spec_x = show_track_spec
        ? (col_bitrate_x - (show_track_bitrate ? br_gap : fav_gap) - spec_width)
        : col_bitrate_x;
    const float first_right_col_x = show_track_spec ? col_spec_x
        : (show_track_bitrate ? col_bitrate_x
        : (show_track_favorite ? col_fav_x : col_duration_x));
    const bool batch_selected = state.selected_track_rows.size() > 1;
    if (tracks_view && album) {
        const Rect header = layout.track_header;
        const Rect duration_header{col_duration_x, header.y, duration_width, header.h};
        const std::wstring batch_label = ui_en
            ? (std::to_wstring(state.selected_track_rows.size()) + L" selected")
            : (L"已选 " + std::to_wstring(state.selected_track_rows.size()) + L" 首");
        const std::wstring track_heading = batch_selected ? batch_label : std::wstring(ui_text(ui_en, L"曲目", L"Title"));
        if (split_detail || track_sheet) {
            // Borderless Open Editorial Tracklist breathing directly on the living album canvas (no nested outer box border)
            const float sheet_right = std::max(header.right(),
                layout.track_scrollbar.empty() ? header.right() : (layout.track_scrollbar.right() + 2.f));
            const Rect sheet_rect{header.x, header.y, std::max(80.f, sheet_right - header.x), header.h};

            // Clean column header anchored above the open tracklist
            const Color hdr_ink = pal_.light ? alpha_c(pal_.ink_muted, .94f) : alpha_c(pal_.ink_secondary, .86f);
            const unsigned hdr_wt = pal_.light ? 500u : 600u;
            draw_text(L"#", {layout.track_rows.x + 14.f, header.y, 28.f, header.h},
                12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
            const float title_hdr_limit = first_right_col_x - 12.f;
            const wchar_t* title_col = ui_text(ui_en, L"曲目", L"Title");
            const float title_word_w = measure_text_width(title_col, 12.f, hdr_wt) + 6.f;
            draw_text(title_col, {track_title_x, header.y, std::max(32.f, title_hdr_limit - track_title_x), header.h},
                12.f, hdr_ink, hdr_wt);
            float pill_x = track_title_x + title_word_w + 8.f;
            if (batch_selected && pill_x + 56.f < title_hdr_limit) {
                const float bw = std::clamp(measure_text_width(batch_label, 11.f, 600) + 16.f, 52.f, title_hdr_limit - pill_x);
                const Rect bpill{pill_x, header.cy() - 9.5f, bw, 19.f};
                fill_rect(bpill, pal_.active_pill_bg, 9.5f);
                stroke_rect(bpill.inset(.5f, .5f), pal_.active_pill_border, 9.5f, .85f);
                draw_text(batch_label, bpill, 11.f, pal_.light ? pal_.accent : pal_.accent_bright, 600,
                    DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
                pill_x = bpill.right() + 8.f;
            }
            if (track_layout->multi_disc && track_layout->discs.size() >= 2) {
                unsigned current_disc = track_layout->discs.front().first;
                const float cur_scroll = std::max(0.f, state.detail_scroll);
                if (!album->tracks.empty() && track_layout->offsets.size() == album->tracks.size() + 1) {
                    const auto end_it = track_layout->offsets.end() - 1;
                    const auto it = std::lower_bound(track_layout->offsets.begin(), end_it, cur_scroll - row_step * .5f);
                    if (it != end_it) current_disc = std::max(1u, album->tracks[static_cast<size_t>(it - track_layout->offsets.begin())].disc);
                }
                const float pill_limit = title_hdr_limit;
                for (const auto& [d, first_idx] : track_layout->discs) {
                    (void)first_idx;
                    const std::wstring label = L"D" + std::to_wstring(d);
                    const float pw = std::max(26.f, measure_text_width(label, ui_type::xs, 600) + 12.f);
                    if (pill_x + pw > pill_limit) break;
                    const Rect pill{pill_x, header.cy() - 9.f, pw, 18.f};
                    const bool active_d = (d == current_disc);
                    const bool hov_d = state.hover_command == Command::jump_to_disc && state.hover_index == d;
                    fill_rect(pill, active_d ? pal_.active_pill_bg : (hov_d ? pal_.chip_bg_hover : pal_.chip_bg), ui_radius::sm);
                    if (active_d) stroke_rect(pill.inset(.5f, .5f), pal_.active_pill_border, ui_radius::sm, 1.f);
                    draw_text(label, pill, ui_type::xs,
                              active_d ? pal_.accent : (hov_d ? pal_.ink_primary : pal_.ink_muted),
                              active_d ? 600 : 400, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
                    add_hit(hits, pill, Command::jump_to_disc, d, 38);
                    pill_x += pw + 4.f;
                }
            }
            if (show_track_spec) {
                draw_text(ui_text(ui_en, L"格式", L"Format"), {col_spec_x, header.y, spec_width, header.h},
                    12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
            }
            if (show_track_bitrate) {
                draw_text(ui_text(ui_en, L"码率", L"Bitrate"), {col_bitrate_x, header.y, bitrate_width, header.h},
                    12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_TRAILING, false, false);
            }
            draw_text(ui_text(ui_en, L"时长", L"Time"), duration_header,
                12.f, hdr_ink, hdr_wt, DWRITE_TEXT_ALIGNMENT_TRAILING, false, false);
            const float hairline = 1.f / std::max(1.f, current_dpi_ / 96.f);
            if (dashboard_surface_.hair_fade) {
                dashboard_surface_.hair_fade->SetStartPoint({sheet_rect.x + 10.f, header.bottom()});
                dashboard_surface_.hair_fade->SetEndPoint({sheet_rect.right() - 10.f, header.bottom()});
                ctx_->FillRectangle(D2D1::RectF(sheet_rect.x + 10.f, header.bottom(),
                    std::max(sheet_rect.x + 10.f, sheet_rect.right() - 10.f), header.bottom() + hairline),
                    dashboard_surface_.hair_fade.Get());
            } else {
                fill_rect({sheet_rect.x + 14.f, header.bottom(), std::max(0.f, sheet_rect.w - 28.f), hairline},
                    alpha_c(pal_.ink_primary, pal_.light ? .075f : .065f));
            }
        } else {
            if (layout.stage_art.empty()) {
                draw_text(album->title, {header.x, header.y, header.w, header.h}, ui_type::base, pal_.ink_secondary, 600);
            } else if (header.w >= 180.f && header.h >= 24.f) {
                draw_text(L"#", {layout.track_rows.x + 5.f, header.y, 30.f, header.h},
                    ui_type::xs, alpha_c(pal_.ink_secondary, .86f), 600, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
                const float title_right = show_track_duration ? duration_header.x - 8.f : layout.track_rows.right() - row_right_pad;
                draw_text(track_heading, {track_title_x, header.y, std::max(0.f, title_right - track_title_x), header.h},
                    ui_type::xs, alpha_c(pal_.ink_secondary, .86f), 600);
                if (show_track_duration) draw_text(ui_text(ui_en, L"时长", L"Time"), duration_header,
                    ui_type::xs, alpha_c(pal_.ink_secondary, .86f), 600, DWRITE_TEXT_ALIGNMENT_TRAILING, false, false);
            } else if (header.h >= 24.f) {
                std::wstring heading = batch_selected ? track_heading : format_track_count(album->tracks.size(), ui_en);
                if (!batch_selected && album->total_duration > 0.0 && header.w >= 120.f) heading += L"    " + format_time(album->total_duration);
                draw_text(heading, {header.x, header.y, header.w, header.h}, ui_type::sm, pal_.ink_muted, 400);
            }
            if (dashboard_surface_.hair_fade) {
                dashboard_surface_.hair_fade->SetStartPoint({header.x, header.bottom() + 2.f});
                dashboard_surface_.hair_fade->SetEndPoint({header.right(), header.bottom() + 2.f});
                ctx_->FillRectangle(D2D1::RectF(header.x, header.bottom() + 2.f, header.right(), header.bottom() + 3.f),
                    dashboard_surface_.hair_fade.Get());
            } else {
                draw_line(header.x, header.bottom() + 2.f, header.right(), header.bottom() + 2.f, pal_.ring_hairline);
            }
        }
    }

    const float row_height = (split_detail || track_sheet) ? row_step - 4.f : row_step - 2.f;
    const float track_scroll = std::clamp(state.detail_scroll, 0.f, track_max_scroll);
    const auto [first_track, last_track] = track_layout ? visible_detail_range(*album, layout, track_scroll)
        : std::pair<size_t, size_t>{0, 0};
    const size_t track_hit_start = hits.size();
    const float track_clip_right = std::max(layout.track_rows.right(), visual_row_right + 1.f);
    const bool track_fade = tracks_view && album && !layout.track_rows.empty() && layout.track_rows.bottom() <= layout.dock.y &&
        track_max_scroll > 2.f && track_scroll < track_max_scroll - 2.f && dashboard_surface_.list_fade;
    if (tracks_view && album && !layout.track_rows.empty()) {
        if (track_fade) {
            dashboard_surface_.list_fade->SetStartPoint({0.f, layout.track_rows.y});
            dashboard_surface_.list_fade->SetEndPoint({0.f, layout.track_rows.bottom()});
            ctx_->PushLayer(D2D1::LayerParameters(
                D2D1::RectF(layout.track_rows.x, layout.track_rows.y, track_clip_right, layout.track_rows.bottom()),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f,
                dashboard_surface_.list_fade.Get()), nullptr);
        } else {
            ctx_->PushAxisAlignedClip(D2D1::RectF(layout.track_rows.x, layout.track_rows.y,
                                                  track_clip_right, layout.track_rows.bottom()),
                                      D2D1_ANTIALIAS_MODE_ALIASED);
        }
    }
    auto is_track_hovered = [&](size_t idx) {
        return (state.hover_command == Command::track_select || state.hover_command == Command::track_play_pause ||
            state.hover_command == Command::track_fav) && state.hover_index == idx;
    };
    auto starts_disc = [&](size_t idx) {
        return track_layout->multi_disc && (idx == 0 ||
            std::max(1u, album->tracks[idx].disc) != std::max(1u, album->tracks[idx - 1].disc));
    };
    for (size_t index = first_track; index < last_track; ++index) {
        const Track& track = album->tracks[index];
        const float y = layout.track_rows.y + (track_layout->offsets[index] - track_scroll);
        const float disc_header_h = track_layout->disc_header_height;
        const float disc_y = y - disc_header_h;
        if (starts_disc(index) && y >= layout.track_rows.y - 4.f && disc_y <= layout.track_rows.bottom() + 4.f) {
            const float hx = layout.track_rows.x + ((split_detail || track_sheet) ? 16.f : 6.f);
            const std::wstring disc_label = L"DISC " + std::to_wstring(std::max(1u, track.disc));
            const float pill_w = std::clamp(measure_text_width(disc_label, ui_type::xs, 600) + 16.f, 52.f, 84.f);
            const Rect pill{hx, disc_y + (disc_header_h - 19.f) * .5f, pill_w, 19.f};
            fill_rect(pill, pal_.active_pill_bg, ui_radius::sm);
            stroke_rect(pill.inset(.5f, .5f), pal_.active_pill_border, ui_radius::sm, 1.f);
            draw_text(disc_label, pill, ui_type::xs, pal_.accent, 600, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
            const float rule_x = pill.right() + 10.f;
            const float rule_w = visual_row_right - row_right_pad - rule_x;
            if (rule_w > 12.f) fill_rect({rule_x, pill.cy(), rule_w, 1.f}, pal_.divider_subtle);
        }
        if (y + row_height < layout.track_rows.y - 4.f || y > layout.track_rows.bottom() + 4.f) continue;
        Rect row{layout.track_rows.x, y, layout.track_rows.w, row_height};
        Rect visual_row{row.x + sheet_pad, row.y, std::max(0.f, visual_row_right - (row.x + sheet_pad)), row.h};
        const bool active = state.track_is_current(*album, index);
        const bool selected = state.track_row_selected(index);
        const bool hovered = is_track_hovered(index);
        const float row_hover = hover_progress(Command::track_select, index, hovered);
        const bool key_focused = state.focus_command == Command::track_select && state.focus_index == index;
        const float idx_x = row.x + ((split_detail || track_sheet) ? 14.f : 5.f);
        const float row_r = (split_detail || track_sheet) ? 10.f : 8.f;
        const bool dragging_track = state.drag_track_row >= 0 && static_cast<size_t>(state.drag_track_row) == index;
        if (dragging_track) {
            fill_rect(visual_row, alpha_c(pal_.accent, pal_.light ? .10f : .14f), row_r);
            stroke_rect(visual_row.inset(.5f, .5f), alpha_c(pal_.accent, .52f), row_r, 1.f);
        } else {
            draw_detail_track_background(visual_row, row_r, active, selected, row_hover);
        }
        if (active) {
            if (!reduced_motion_ && !snapshot_mode_ && state.locate_pulse_until > state.visual_time) {
                const float remain = static_cast<float>(std::clamp((state.locate_pulse_until - state.visual_time) / 0.72, 0.0, 1.0));
                const float fade = remain * remain;
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                fill_rect(visual_row, alpha_c(acc, (pal_.light ? .14f : .20f) * fade), row_r);
                stroke_rect(visual_row.inset(.5f, .5f), alpha_c(acc, (pal_.light ? .46f : .62f) * fade), row_r, 1.3f);
                visual_animation_ = true;
            }
        }
        if (key_focused && !dragging_track && !selected && !active) {
            fill_rect(visual_row, alpha_c(pal_.light ? pal_.accent : pal_.ink_primary, pal_.light ? .040f : .038f), row_r);
            stroke_rect(visual_row.inset(.5f, .5f), alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, .28f), row_r, .85f);
        }
        if ((split_detail || track_sheet) && !active && !selected && !hovered && index + 1 < album->tracks.size()) {
            const bool next_emph = state.track_is_current(*album, index + 1) ||
                state.track_row_selected(index + 1) || is_track_hovered(index + 1) || starts_disc(index + 1);
            if (!next_emph) {
                const float hair = 1.f / std::max(1.f, current_dpi_ / 96.f);
                const float hx0 = track_title_x;
                const float hx1 = visual_row_right - row_right_pad;
                if (hx1 > hx0 + 16.f) {
                    if (dashboard_surface_.hair_fade) {
                        dashboard_surface_.hair_fade->SetStartPoint({hx0, row.bottom() + 1.5f});
                        dashboard_surface_.hair_fade->SetEndPoint({hx1, row.bottom() + 1.5f});
                        dashboard_surface_.hair_fade->SetOpacity(pal_.light ? .72f : .64f);
                        ctx_->FillRectangle(D2D1::RectF(hx0, row.bottom() + 1.5f, hx1, row.bottom() + 1.5f + hair),
                            dashboard_surface_.hair_fade.Get());
                        dashboard_surface_.hair_fade->SetOpacity(1.f);
                    } else {
                        fill_rect({hx0, row.bottom() + 1.5f, hx1 - hx0, hair},
                            alpha_c(pal_.ink_primary, pal_.light ? .045f : .038f));
                    }
                }
            }
        }
        const Rect playback_icon{idx_x + 7.f, row.cy() - 7.f, 14.f, 14.f};
        const bool button_hovered = state.hover_command == Command::track_play_pause && state.hover_index == index;
        const bool playing = state.playback.playing && !state.playback.paused;
        if (button_hovered || (hovered && !active)) {
            fill_circle(playback_icon.cx(), playback_icon.cy(), 11.5f,
                button_hovered ? pal_.active_pill_bg : alpha_c(pal_.ink_primary, pal_.light ? .06f : .08f));
            draw_icon(active && playing ? Icon::pause : Icon::play, playback_icon, pal_.accent, 1.6f);
        } else if (active) {
            draw_eq_bars(playback_icon, state.eq_phase, playing, pal_.light ? pal_.accent : pal_.accent_bright);
        } else {
            const unsigned num = track.number ? track.number : static_cast<unsigned>(index + 1);
            const std::wstring num_str = num < 10 ? (L"0" + std::to_wstring(num)) : std::to_wstring(num);
            draw_text(num_str, {idx_x, row.y, 28.f, row.h},
                      12.f, pal_.light
                          ? alpha_c(selected ? pal_.ink_secondary : pal_.ink_muted, selected ? .96f : .90f)
                          : alpha_c(pal_.ink_secondary, selected ? .98f : .80f),
                      500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
        }

        // Open editorial row: [# / EQ] [Title (+feat artist)] [Heart] [Format] [Duration]
        const bool loc_overlaps_row = !layout.locate_btn.empty() &&
            row.bottom() > layout.locate_btn.y - 2.f && row.y < layout.locate_btn.bottom() + 2.f &&
            visual_row_right > layout.locate_btn.x - 6.f;
        const float eff_right_edge = loc_overlaps_row ? std::min(visual_row_right, layout.locate_btn.x - 6.f) : visual_row_right;
        const float row_right = eff_right_edge - row_right_pad;
        const float duration_x = loc_overlaps_row ? (eff_right_edge - row_right_pad - duration_width) : col_duration_x;
        const float fav_x = loc_overlaps_row
            ? (show_track_favorite ? (duration_x - dur_gap - fav_width) : duration_x)
            : col_fav_x;
        const float row_bitrate_x = loc_overlaps_row
            ? (show_track_bitrate ? ((show_track_favorite ? fav_x : duration_x) - fav_gap - bitrate_width) : (show_track_favorite ? fav_x : duration_x))
            : col_bitrate_x;
        const float row_spec_x = loc_overlaps_row
            ? (show_track_spec ? (row_bitrate_x - (show_track_bitrate ? br_gap : fav_gap) - spec_width) : row_bitrate_x)
            : col_spec_x;
        const bool row_show_bitrate = show_track_bitrate && (!loc_overlaps_row || (row_bitrate_x - track_title_x >= 96.f));
        const bool row_show_spec = show_track_spec && (!loc_overlaps_row || (row_spec_x - track_title_x >= 96.f));
        const float eff_first_right = loc_overlaps_row
            ? (row_show_spec ? row_spec_x
              : (row_show_bitrate ? row_bitrate_x
              : (show_track_favorite ? fav_x : duration_x)))
            : first_right_col_x;
        const float title_right = (show_track_duration || row_show_spec || show_track_favorite || row_show_bitrate
            ? std::min(first_right_col_x, eff_first_right) : row_right) - 12.f;
        const float title_width = std::max(36.f, title_right - track_title_x);
        const auto& artists = track.credited_artists();
        const bool show_inline_artist = !artists.empty() &&
            normalize_search_text(artists) != normalize_search_text(album->artist);
        const float title_sz = (row_step >= 48.f) ? 14.5f : 13.5f;
        if (state.hover_command == Command::track_select && state.hover_index == index && state.hover_dwell >= .25 &&
            measure_text_width(track.title, title_sz, active ? 600 : 500) > title_width)
            hover_track_title_ = track.title;
        const Color active_title_ink = pal_.light
            ? lerp_color(pal_.ink_primary, pal_.accent, .62f)
            : lerp_color(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .36f);
        draw_text(track.title, {track_title_x, show_inline_artist ? row.cy() - 17.f : row.y, title_width, show_inline_artist ? 19.f : row.h},
                  title_sz, active ? active_title_ink : pal_.ink_primary, active ? 600 : 500);
        if (show_inline_artist) {
            draw_text(artists, {track_title_x, row.cy() + 2.f, title_width, 16.f}, 12.5f, alpha_c(pal_.ink_secondary, .88f));
        }
        if (show_track_favorite) {
            const bool fav_hov = state.hover_command == Command::track_fav && state.hover_index == index;
            const float heart_vis = track.favorite ? 1.f
                : (fav_hov ? 1.f : (row_hover > .02f ? (.34f + row_hover * .46f) : (active ? .44f : (pal_.light ? .34f : .30f))));
            if (track.favorite) {
                fill_circle(fav_x + fav_width * .5f, row.cy(), fav_hov ? 11.5f : 9.5f,
                    alpha_c(pal_.heart, fav_hov ? (pal_.light ? .16f : .24f) : (pal_.light ? .09f : .13f)));
            } else if (fav_hov) {
                fill_circle(fav_x + fav_width * .5f, row.cy(), 11.f, alpha_c(pal_.ink_primary, pal_.light ? .065f : .09f));
            }
            const Color heart_stroke = track.favorite
                ? pal_.heart
                : (fav_hov ? pal_.ink_primary : alpha_c(pal_.ink_secondary, heart_vis));
            draw_icon(Icon::heart, {fav_x + (fav_width - 14.f) * .5f, row.cy() - 7.f, 14.f, 14.f},
                      heart_stroke, 1.5f, track.favorite ? pal_.heart : Color{0, 0, 0, 0});
        }
        if (row_show_spec) {
            // Refined audiophile quality badge: full spec (e.g. FLAC 24/88) when wide, concise codec when narrow
            const std::wstring& full_spec = !track.spec.empty() ? track.spec : album->spec;
            std::wstring badge_txt = (spec_width >= 82.f && !full_spec.empty())
                ? full_spec
                : (!track.codec.empty() ? track.codec : full_spec);
            if (spec_width < 82.f) {
                if (const size_t sp_pos = badge_txt.find(L' '); sp_pos != std::wstring_view::npos) {
                    badge_txt.resize(sp_pos);
                }
            }
            for (auto& ch : badge_txt) ch = static_cast<wchar_t>(std::towupper(ch));
            if (!badge_txt.empty()) {
                const bool hr = is_hires_spec(full_spec);
                const bool show_spec_pill = active || hovered;
                const float badge_w = std::min(spec_width, std::max(48.f, measure_text_width(badge_txt, 12.f, (hr && show_spec_pill) ? 600 : 500, true) + 14.f));
                const Rect sp{row_spec_x + (spec_width - badge_w) * .5f, row.cy() - 10.5f, badge_w, 21.f};
                if (hr && show_spec_pill) {
                    const Color sp_bg = alpha_c(pal_.accent, active ? (pal_.light ? .10f : .15f) : (pal_.light ? .065f : .095f));
                    fill_rect(sp, sp_bg, 10.5f);
                }
                const Color sp_ink = (hr && show_spec_pill)
                    ? alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, active ? .98f : .92f)
                    : alpha_c(pal_.ink_secondary, active ? .96f : (hovered ? .94f : .84f));
                draw_text(badge_txt, sp, 12.f, sp_ink, (hr && show_spec_pill) ? 600 : 500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
            }
        }
        if (row_show_bitrate) {
            const unsigned br = track.bitrate;
            if (br > 0) {
                const std::wstring br_str = std::to_wstring(br) + L" kbps";
                draw_text(br_str, {row_bitrate_x, row.y, bitrate_width, row.h},
                    12.f, alpha_c(pal_.ink_secondary, active ? .94f : (hovered ? .94f : .84f)),
                    400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
            }
        }
        if (show_track_duration) {
            draw_text(format_time(track.duration), {duration_x, row.y, duration_width, row.h},
                      13.f, active ? pal_.ink_primary : alpha_c(pal_.ink_secondary, hovered ? 1.f : .94f),
                      active ? 500 : 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
        }
        const Rect row_hit{row.x, row.y, std::max(row.w, visual_row_right - row.x), row.h};
        add_hit(hits, row_hit, Command::track_select, index, 28);
        add_hit(hits, {row.x, row.y, (split_detail || track_sheet) ? 48.f : 36.f, row.h}, Command::track_play_pause, index, 31);
        if (show_track_favorite) add_hit(hits, {fav_x, row.y, fav_width, row.h}, Command::track_fav, index, 32);
    }
    if (tracks_view && album && track_layout && state.drag_track_row >= 0 &&
        state.drag_track_playlist < 0 && state.drag_track_insert >= 0 && !layout.track_rows.empty()) {
        const size_t ins = std::min<size_t>(static_cast<size_t>(state.drag_track_insert), album->tracks.size());
        const float ins_y = layout.track_rows.y + track_layout->offsets[ins] - track_scroll - 1.f;
        if (ins_y >= layout.track_rows.y - 2.f && ins_y <= layout.track_rows.bottom() + 2.f) {
            fill_rect({layout.track_rows.x + 8.f, ins_y, layout.track_rows.w - 16.f, 2.f}, pal_.accent, 1.f);
        }
    }
    if (tracks_view && album && !layout.track_rows.empty()) {
        if (track_fade) ctx_->PopLayer();
        else ctx_->PopAxisAlignedClip();
        const Rect track_hit_clip{layout.track_rows.x, layout.track_rows.y,
            std::max(layout.track_rows.w, visual_row_right - layout.track_rows.x), layout.track_rows.h};
        clip_hits(hits, track_hit_start, track_hit_clip);
        draw_scrollbar(layout.track_scrollbar, track_scroll,
            track_max_scroll, layout.track_rows.h,
            Command::scroll_detail, ScrollTarget::detail, state, hits, 38);
    }
    // Unified top-right locate_btn handles all views without duplicating a second floating corner button.

    draw_dashboard_covers(state, artwork);
    // Album Wall Lifted Floating Drag Ghost Card (authentic aspect ratio + soft shadow + title pill)
    if (in_overview && !layout.overview.empty() && state.drag_album_index >= 0 &&
        static_cast<size_t>(state.drag_album_index) < state.albums.size()) {
        const float row_h = amber_overview_row_height(layout);
        const float art_size = row_h - 64.f;
        const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
        const Album& drag_alb = state.albums[static_cast<size_t>(state.drag_album_index)];
        const float ghost_max = std::clamp(art_size * .68f, 92.f, 148.f);
        const Rect ghost_box{
            state.drag_album_x - ghost_max * .5f,
            state.drag_album_y - ghost_max * .5f - 8.f,
            ghost_max, ghost_max};
        const Rect ghost = fit_cover_rect(drag_alb.key, artwork, ghost_box, false, true);
        ctx_->PushAxisAlignedClip(D2D1::RectF(center_card.x, center_card.y, center_card.right(), center_card.bottom()),
            D2D1_ANTIALIAS_MODE_ALIASED);
        draw_soft_shadow(ghost, 12.f, 26.f, 12.f, pal_.light ? .22f : .54f);
        const Pixels* gpx = artwork ? artwork(drag_alb.key) : nullptr;
        ID2D1Bitmap1* gbmp = (gpx && gpx->width > 0) ? get_artwork_bitmap(drag_alb.key, true, artwork) : nullptr;
        if (gbmp) draw_rounded_bitmap(gbmp, ghost, 12.f, .94f, true);
        else draw_cover_placeholder(ghost, 12.f, false, drag_alb.key);
        draw_sleeve_finish(ghost, 12.f);
        stroke_rect(ghost.inset(.5f, .5f), alpha_c(acc, .82f), 12.f, 1.5f);
        if (!drag_alb.title.empty()) {
            const float tw = std::min(ghost_max + 56.f, measure_text_width(drag_alb.title, ui_type::xs, 600) + 18.f);
            const Rect pill{ghost.cx() - tw * .5f, ghost.bottom() + 7.f, tw, 22.f};
            draw_soft_shadow(pill, 11.f, 10.f, 3.f, pal_.light ? .10f : .30f);
            fill_rect(pill, pal_.light ? rgba(0xff, 0xff, 0xff, .94f) : rgba(0x16, 0x19, 0x22, .92f), 11.f);
            stroke_rect(pill.inset(.5f, .5f), alpha_c(acc, .42f), 11.f, .9f);
            draw_text(drag_alb.title, pill.inset(7.f, 0.f), ui_type::xs, pal_.ink_primary, 600,
                DWRITE_TEXT_ALIGNMENT_CENTER, true, true);
        }
        ctx_->PopAxisAlignedClip();
    }
    if (!wall_play.empty() && wall_play_alpha > .02f && !layout.overview.empty()) {
        ctx_->PushAxisAlignedClip(
            D2D1::RectF(layout.overview.x, layout.overview.y, layout.overview.right(), layout.overview.bottom()),
            D2D1_ANTIALIAS_MODE_ALIASED);
        const bool wp_layer = wall_play_alpha < .995f;
        if (wp_layer) {
            ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), wall_play_alpha), nullptr);
        }
        const bool wp_prs = state.press_command == Command::grid_quick_play && state.press_index == wall_play_index;
        const bool wp_hov = state.hover_command == Command::grid_quick_play && state.hover_index == wall_play_index;
        const float wp_h = hover_progress(Command::grid_quick_play, wall_play_index, wp_hov);
        const Rect wp = wall_play.inset(wp_prs ? 1.f : -wp_h * .8f, wp_prs ? 1.f : -wp_h * .8f);
        draw_soft_shadow(wp, wp.w * .5f, 12.f + 4.f * wp_h, 3.f, pal_.light ? .20f : .42f);
        material_fill(wp, dock_material.play.Get(), pal_.accent, wp.w * .5f);
        stroke_circle(wp.cx(), wp.cy(), wp.w * .5f - .5f,
            pal_.light ? rgba(255, 255, 255, .20f) : rgba(255, 255, 255, .45f), 1.f);
        Rect glyph = wp.inset(10.f, 10.f);
        if (!wall_play_playing) glyph.x += 1.f;
        draw_icon(wall_play_playing ? Icon::pause : Icon::play, glyph, pal_.play_ink, 1.7f);
        if (wp_layer) ctx_->PopLayer();
        ctx_->PopAxisAlignedClip();
    }
    if (floating_arrows) {
        const bool loop_cf = state.albums.size() >= 5;
        const int cf_idx = state.cf_visual_index();
        const bool can_prev = loop_cf || cf_idx > 0;
        const bool can_next = loop_cf || (cf_idx + 1 < static_cast<int>(state.albums.size()));
        auto draw_stage_arrow = [&](Rect rect, Icon ic, Command cmd, bool enabled) {
            if (rect.empty() || !enabled) return;
            const bool hov = state.hover_command == cmd;
            const bool prs = state.press_command == cmd;
            const float hover = hover_progress(cmd, 0, hov);
            const float optical_bias = (ic == Icon::chev_l ? -.6f : .6f);
            const float nudge = (ic == Icon::chev_l ? -1.6f : 1.6f) * hover;
            const Rect pill = rect.inset(prs ? 1.f : (-0.6f * hover), prs ? 1.f : (-0.6f * hover));
            const float r = std::min(pill.w, pill.h) * .5f;
            const auto pill_rr = D2D1::RoundedRect(D2D1::RectF(pill.x, pill.y, pill.right(), pill.bottom()), r, r);
            const float shell_a = prs ? .96f : (.72f + .28f * hover);
            draw_soft_shadow(pill, r, 14.f, 3.f, (pal_.light ? (.052f + .035f * hover) : (.22f + .10f * hover)) * shell_a);
            draw_frosted_backdrop(pill, r, pal_.light ? 20.f : 22.f, pal_.light ? 1.38f : 1.48f, pal_.light ? 0.028f : 0.022f);
            if (pal_.light) {
                fill_rect(pill, rgba(0xff, 0xff, 0xff, (.54f + .24f * hover) * shell_a), r);
                if (dashboard_surface_.dock_gloss) {
                    dashboard_surface_.dock_gloss->SetStartPoint({0.f, pill.y});
                    dashboard_surface_.dock_gloss->SetEndPoint({0.f, pill.bottom()});
                    dashboard_surface_.dock_gloss->SetOpacity(.62f * shell_a);
                    ctx_->FillRoundedRectangle(pill_rr, dashboard_surface_.dock_gloss.Get());
                    dashboard_surface_.dock_gloss->SetOpacity(1.f);
                }
                stroke_rect(pill.inset(1.1f, 1.1f), rgba(0xff, 0xff, 0xff, .92f * shell_a), std::max(0.f, r - 1.1f), .9f);
                stroke_rect(pill.inset(.5f, .5f), rgba(0x16, 0x1e, 0x30, (.085f + .055f * hover) * shell_a), std::max(0.f, r - .5f), .85f);
            } else {
                fill_rect(pill, rgba(0xff, 0xff, 0xff, (.065f + .075f * hover) * shell_a), r);
                if (dashboard_surface_.dock_gloss) {
                    dashboard_surface_.dock_gloss->SetStartPoint({0.f, pill.y});
                    dashboard_surface_.dock_gloss->SetEndPoint({0.f, pill.bottom()});
                    dashboard_surface_.dock_gloss->SetOpacity((.46f + .24f * hover) * shell_a);
                    ctx_->FillRoundedRectangle(pill_rr, dashboard_surface_.dock_gloss.Get());
                    dashboard_surface_.dock_gloss->SetOpacity(1.f);
                }
                if (hover > .01f) {
                    fill_rect(pill, alpha_c(pal_.accent_bright, .085f * hover), r);
                }
                stroke_rect(pill.inset(1.2f, 1.2f), rgba(0xff, 0xff, 0xff, (.08f + .05f * hover) * shell_a), std::max(0.f, r - 1.2f), .8f);
                if (dashboard_surface_.dock_rim) {
                    dashboard_surface_.dock_rim->SetStartPoint({pill.x, pill.y});
                    dashboard_surface_.dock_rim->SetEndPoint({pill.right(), pill.bottom()});
                    dashboard_surface_.dock_rim->SetOpacity((.68f + .32f * hover) * shell_a);
                    const Rect rim = pill.inset(.5f, .5f);
                    ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()),
                        std::max(0.f, r - .5f), std::max(0.f, r - .5f)), dashboard_surface_.dock_rim.Get(), .95f);
                    dashboard_surface_.dock_rim->SetOpacity(1.f);
                }
            }
            const float ic_sz = 18.f;
            const float ic_a = .72f + .28f * hover;
            const Color ic_col = lerp_color(pal_.ink_secondary, pal_.ink_primary, .64f + .36f * hover);
            draw_icon(ic, {std::round(pill.cx() - ic_sz * .5f + optical_bias + nudge), std::round(pill.cy() - ic_sz * .5f), ic_sz, ic_sz},
                alpha_c(ic_col, ic_col.a * ic_a), 1.65f);
            add_hit(hits, rect, cmd, 0, 72);
        };
        draw_stage_arrow(layout.album_prev, Icon::chev_l, Command::coverflow_prev, can_prev);
        draw_stage_arrow(layout.album_next, Icon::chev_r, Command::coverflow_next, can_next);
    }
    if (!page_motion.bounds.empty()) {
        ctx_->PopAxisAlignedClip();
        ctx_->SetTransform(scene_transform);
        if (incoming_layer) ctx_->PopLayer();
        if (transitioning) {
            if (browsing_content_hidden()) hits.resize(content_hit_start);
            visual_animation_ = true;
        }
    }

    // Draw Overview scrollbar cleanly OUTSIDE the top/bottom wall_mask fade layer so its thumb stays crisp inside center_card
    if (in_overview && !layout.overview.empty() && !state.albums.empty()) {
        const float max_scroll = amber_overview_max_scroll(layout, state.albums.size());
        const float scroll = std::clamp(state.grid_scroll, 0.f, max_scroll);
        const Rect wall_sb = !layout.overview_scrollbar.empty()
            ? layout.overview_scrollbar
            : Rect{center_card.right() - 14.f, layout.overview.y + 4.f, 4.f, std::max(0.f, layout.overview.h - 8.f)};
        draw_scrollbar(wall_sb, scroll, max_scroll, layout.overview.h, Command::scroll_grid, ScrollTarget::grid, state, hits, 36);
    }

    if (state.external_drag_over && state.external_drag_playlist < 0 && !center_card.empty()) {
        const Rect drop_frame = center_card.inset(8.f, 8.f);
        const float drop_r = 18.f;
        const Color drop_acc = pal_.light ? pal_.accent : pal_.accent_bright;
        fill_rect(drop_frame, alpha_c(drop_acc, pal_.light ? .055f : .085f), drop_r);
        stroke_rect(drop_frame.inset(.75f, .75f), alpha_c(drop_acc, pal_.light ? .62f : .74f), drop_r, 1.5f);
    }

    if (pushed_center_clip) ctx_->PopAxisAlignedClip();

    if (!layout.lyrics_panel.empty()) {
        const Rect rg{
            layout.lyrics_panel.x + 8.f,
            13.f,
            std::max(40.f, layout.lyrics_panel.w - 22.f),
            std::max(60.f, layout.lyrics_panel.h - 30.f)};
        const float r_anim = state.lyrics_panel_animating ? std::clamp(state.lyrics_panel_progress, 0.f, 1.f) : 1.f;
        const float r_ease = r_anim * r_anim * (3.f - 2.f * r_anim);
        ctx_->PushAxisAlignedClip(
            D2D1::RectF(rg.x, rg.y, rg.right(), rg.bottom()),
            D2D1_ANTIALIAS_MODE_ALIASED);
        D2D1_MATRIX_3X2_F r_prev_xf{};
        const bool r_fade = r_ease < .999f;
        if (r_fade) {
            ctx_->GetTransform(&r_prev_xf);
            ctx_->SetTransform(D2D1::Matrix3x2F::Translation((1.f - r_ease) * 14.f, 0.f) * r_prev_xf);
            ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), r_ease), nullptr);
        }
        draw_dashboard_instruments(state, layout, artwork);
        lyrics(layout.lyrics_rows, false);
        if (r_fade) {
            ctx_->PopLayer();
            ctx_->SetTransform(r_prev_xf);
        }
        ctx_->PopAxisAlignedClip();
    } else {
        draw_dashboard_instruments(state, layout, artwork);
    }
    // Fixed Top-Right Anchor Toggle for Smooth Right Lyrics Panel Collapse [›|] & Expand [‹|] (zero coordinate shift!)
    if (!layout.lyrics_show_btn.empty() && !library_overlay) {
        const Rect box = layout.lyrics_show_btn;
        const bool is_open = state.lyrics_visible && state.amber_options.lyrics;
        const bool hov = state.hover_command == Command::amber_toggle_lyrics_panel;
        const bool prs = state.press_command == Command::amber_toggle_lyrics_panel;
        const float hv = hover_progress(Command::amber_toggle_lyrics_panel, 0, hov);
        const Rect disc = box.inset(prs ? .5f : (-0.3f * hv), prs ? .5f : (-0.3f * hv));
        const float r = disc.h * .5f;
        if (prs || hv > .01f) {
            if (hv > .03f) draw_soft_shadow(disc, r, 8.f, 1.5f, (pal_.light ? .05f : .14f) * hv);
            draw_glass_capsule(disc, r, hv, prs, false, prs ? .90f : hv);
        }
        const float ic_sz = 19.f;
        const Color ic_c = lerp_color(pal_.ink_secondary, pal_.ink_primary, .48f + .52f * hv);
        draw_icon(is_open ? Icon::sidebar_right : Icon::sidebar_right_expand,
            disc.inset((disc.w - ic_sz) * .5f, (disc.h - ic_sz) * .5f), ic_c, 1.65f);
        add_hit(hits, box, Command::amber_toggle_lyrics_panel, 0, 76);
    }
    if (library_overlay) {
        hits.clear();
        draw_library();
    }
    } else {
        const bool stage_idle_dim = state.playback.playing && !state.playback.paused && !snapshot_mode_ &&
            !reduced_motion_ && !state.queue_open && !state.vol_open && !state.cover_lightbox_open &&
            !state.signal_path_open && state.focus_command == Command::none &&
            state.hover_command != Command::amber_stage && state.hover_command != Command::lyrics_search &&
            state.hover_command != Command::amber_fullscreen &&
            state.last_mouse_move_time > 0.0 && (state.visual_time - state.last_mouse_move_time) > 3.5;
        const float stage_btn_alpha = stage_idle_dim ? .18f : 1.f;
        auto stage_btn = [&](Rect rect, Icon icon, Command command, bool active = false, bool enabled = true) {
            if (rect.empty()) return;
            const bool hovered = enabled && state.hover_command == command;
            const bool pressed = enabled && state.press_command == command;
            const float hover = enabled ? hover_progress(command, 0, hovered) : 0.f;
            const Rect disc = rect.inset(pressed ? .5f : 0.f, pressed ? .5f : 0.f);
            const float r = disc.h * .5f;
            const float dim = enabled ? stage_btn_alpha : (stage_btn_alpha * .38f);
            if (!stage_idle_dim && hover > .04f) draw_soft_shadow(disc, r, 10.f, 2.f, (pal_.light ? .05f : .16f) * hover);
            const float rest_a = pal_.light ? .42f : .24f;
            const float cap_a = (pressed || hover > .01f || active)
                ? dim * (active ? (.72f + .28f * hover) : (pressed ? .90f : std::max(rest_a, hover)))
                : (dim * rest_a);
            draw_glass_capsule(disc, r, hover, pressed, active, cap_a);
            const Color ic_col = active ? (pal_.light ? pal_.accent : pal_.accent_bright)
                : lerp_color(pal_.ink_secondary, pal_.ink_primary, .52f + .48f * hover);
            draw_icon(icon, disc.inset((disc.w - 18.5f) * .5f, (disc.h - 18.5f) * .5f),
                alpha_c(ic_col, ic_col.a * dim), 1.65f);
            if (enabled) add_hit(hits, rect, command, 0, 72);
        };
        stage_btn(layout.lyrics_close, Icon::close, Command::amber_stage);
        stage_btn(layout.lyrics_header, Icon::search, Command::lyrics_search, false, !state.playback.track_id.empty());
        stage_btn(layout.fullscreen_btn, state.amber_fullscreen ? Icon::exit_fullscreen : Icon::fullscreen,
            Command::amber_fullscreen, state.amber_fullscreen, true);
        if (!layout.stage_art.empty()) {
            // Respect natural rectangular/square album proportions cleanly on the Focus Lyrics cinema stage
            const Rect cover = fit_cover_rect(state.playback.album_key, artwork, layout.stage_art, true, false);
            if (artwork) draw_hero_aura(state.playback.album_key, artwork(state.playback.album_key), cover, 1.22f);
            // Cinema Vinyl-Peek Disc emerging gracefully behind the Focus Lyrics showcase artwork
            const bool cinema_playing = state.playback.playing && !state.playback.paused;
            const float vinyl_room = !layout.lyrics_stage.empty() ? (layout.lyrics_stage.x - cover.right()) : 80.f;
            if (cover.h >= 160.f && vinyl_room >= 48.f) {
                const float cinema_peek = std::min(vinyl_room - 24.f, cinema_playing ? 32.f : 24.f);
                draw_vinyl_peek(cover, cinema_peek, cinema_playing);
            }
            draw_soft_shadow(cover, ui_radius::lg, 36.f, 12.f, pal_.light ? .16f : .52f);
            draw_soft_shadow({cover.x + cover.w * .05f, cover.bottom() - 4.f, cover.w * .90f, 6.f}, 3.f, 11.f, 3.f, pal_.light ? .20f : .56f);
            if (auto* bitmap = get_artwork_bitmap(state.playback.album_key, false, artwork)) draw_rounded_bitmap(bitmap, cover, ui_radius::lg);
            else draw_cover_placeholder(cover, ui_radius::lg, false, state.playback.album_key);
            draw_sleeve_finish(cover, ui_radius::lg);
            add_hit(hits, cover, Command::toggle_cover_lightbox, SIZE_MAX, 36);
            const float meta_x = cover.w < layout.stage_art.w - 4.f ? cover.x : layout.stage_meta.x;
            const float meta_w = cover.w < layout.stage_art.w - 4.f ? std::max(cover.w, layout.stage_meta.right() - cover.x) : layout.stage_meta.w;
            const float stage_title_fs = std::clamp(meta_w * 0.085f, 20.f, 27.f);
            draw_text(state.playback.title, {meta_x, layout.stage_meta.y, meta_w, 36.f},
                      stage_title_fs, pal_.ink_primary, 700, DWRITE_TEXT_ALIGNMENT_LEADING);
            float artist_w = meta_w;
            if (!state.playback.spec.empty() && meta_w >= 210.f) {
                const bool hr = is_hires_spec(state.playback.spec);
                const float badge_w = std::min(132.f, measure_text_width(state.playback.spec, 11.f, 600, true) + 20.f);
                const Rect spec_pill{meta_x + meta_w - badge_w, layout.stage_meta.y + 40.f, badge_w, 23.f};
                const bool spec_hov = state.signal_path_open || state.hover_command == Command::toggle_signal_path;
                const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
                fill_rect(spec_pill, hr
                    ? alpha_c(pal_.accent, spec_hov ? (pal_.light ? .16f : .24f) : (pal_.light ? .095f : .14f))
                    : (pal_.light ? alpha_c(pal_.ink_primary, spec_hov ? .09f : .055f) : alpha_c(pal_.ink_primary, spec_hov ? .13f : .075f)),
                    spec_pill.h * .5f);
                if (spec_hov) {
                    stroke_rect(spec_pill.inset(.5f, .5f), hr
                        ? alpha_c(acc, .48f)
                        : alpha_c(pal_.ink_primary, pal_.light ? .16f : .22f),
                        spec_pill.h * .5f, .85f);
                }
                draw_text(state.playback.spec, spec_pill,
                    11.f, (hr || spec_hov) ? acc : pal_.ink_secondary,
                    600, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
                add_hit(hits, spec_pill, Command::toggle_signal_path, 0, 42);
                artist_w = std::max(40.f, meta_w - badge_w - 12.f);
            }
            const Rect stage_artist_r{meta_x, layout.stage_meta.y + 40.f, artist_w, 23.f};
            draw_text(state.playback.artist, stage_artist_r,
                      15.5f, lerp_color(pal_.ink_primary, pal_.ink_secondary, .28f), 500, DWRITE_TEXT_ALIGNMENT_LEADING);
            if (!state.playback.album_title.empty() && state.playback.album_title != state.playback.title &&
                layout.stage_meta.h >= 66.f) {
                draw_text(state.playback.album_title, {meta_x, layout.stage_meta.y + 62.f, artist_w, 18.f},
                          12.5f, alpha_c(pal_.ink_muted, .76f), 400, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            draw_dashboard_instruments(state, layout, artwork);
        } else {
            const float head_x = layout.main_panel.x + 72.f;
            const float head_w = std::max(80.f, layout.main_panel.w - 144.f);
            draw_text(state.playback.title.empty() ? std::wstring(ui_text(state, L"歌词", L"Lyrics")) : state.playback.title,
                  {head_x, layout.main_panel.y + 20.f, head_w, 26.f},
                  ui_type::lg, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (!state.playback.artist.empty()) {
                draw_text(state.playback.artist, {head_x, layout.main_panel.y + 46.f, head_w, 18.f},
                      ui_type::sm, pal_.ink_secondary, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
        lyrics(layout.lyrics_stage, true);
    }
}

void Renderer::draw_dashboard_locate_button(
    Rect rect, Command command, const State& state, std::vector<Hit>& hits, bool enabled, bool away_from_playing) {
    if (rect.empty()) return;
    const float hover = enabled ? hover_progress(command, 0, state.hover_command == command) : 0.f;
    const bool pressed = enabled && state.press_command == command;
    const float inset = pressed ? .75f : (-0.4f * hover);
    const Rect disc = rect.inset(inset, inset);
    const float radius = disc.h * .5f;
    const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
    const float body_a = enabled
        ? (away_from_playing ? (.88f + .12f * hover) : (.64f + .36f * hover))
        : .44f;
    const auto disc_rr = D2D1::RoundedRect(D2D1::RectF(disc.x, disc.y, disc.right(), disc.bottom()), radius, radius);

    // Whisper floating drop shadow + real cropped backdrop blur matching the optical glass dock
    draw_soft_shadow(disc, radius, 14.f, 3.5f, (pal_.light ? (.052f + .03f * hover) : (.19f + .07f * hover)) * body_a);
    draw_soft_shadow(disc.inset(1.f, 1.f), radius, 5.f, 1.5f, (pal_.light ? .032f : .12f) * body_a);
    draw_frosted_backdrop(disc, radius, pal_.light ? 20.f : 22.f, pal_.light ? 1.38f : 1.42f, pal_.light ? 0.030f : 0.015f);

    if (dashboard_surface_.dock_floor) {
        dashboard_surface_.dock_floor->SetStartPoint({disc.x, disc.y});
        dashboard_surface_.dock_floor->SetEndPoint({disc.right(), disc.bottom()});
        dashboard_surface_.dock_floor->SetOpacity(body_a);
        ctx_->FillRoundedRectangle(disc_rr, dashboard_surface_.dock_floor.Get());
        dashboard_surface_.dock_floor->SetOpacity(1.f);
    } else {
        fill_rect(disc, alpha_c(pal_.dock_tint, body_a), radius);
    }
    if (dashboard_surface_.dock_gloss) {
        dashboard_surface_.dock_gloss->SetStartPoint({0.f, disc.y});
        dashboard_surface_.dock_gloss->SetEndPoint({0.f, disc.bottom()});
        dashboard_surface_.dock_gloss->SetOpacity(body_a);
        ctx_->FillRoundedRectangle(disc_rr, dashboard_surface_.dock_gloss.Get());
        dashboard_surface_.dock_gloss->SetOpacity(1.f);
    }
    if (enabled && (hover > .01f || away_from_playing || pressed)) {
        fill_rect(disc, alpha_c(acc, (pal_.light ? .080f : .120f) * std::max({hover, away_from_playing ? .35f : 0.f, pressed ? .90f : 0.f})), radius);
    }
    if (dashboard_surface_.dock_rim) {
        dashboard_surface_.dock_rim->SetStartPoint({disc.x, disc.y});
        dashboard_surface_.dock_rim->SetEndPoint({disc.right(), disc.bottom()});
        dashboard_surface_.dock_rim->SetOpacity(body_a);
        const Rect rim = disc.inset(.5f, .5f);
        ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()), radius, radius),
            dashboard_surface_.dock_rim.Get(), 1.f);
        dashboard_surface_.dock_rim->SetOpacity(1.f);
    }
    if (dashboard_surface_.dock_sheen && disc.w >= 24.f) {
        const float sx0 = disc.x + radius * .55f;
        const float sx1 = disc.right() - radius * .55f;
        if (sx1 > sx0 + 4.f) {
            dashboard_surface_.dock_sheen->SetStartPoint({sx0, disc.y + .8f});
            dashboard_surface_.dock_sheen->SetEndPoint({sx1, disc.y + .8f});
            dashboard_surface_.dock_sheen->SetOpacity(body_a * .85f);
            ctx_->FillRectangle(D2D1::RectF(sx0, disc.y + .6f, sx1, disc.y + 1.45f), dashboard_surface_.dock_sheen.Get());
            dashboard_surface_.dock_sheen->SetOpacity(1.f);
        }
    }
    const float pad = std::max(6.f, (disc.w - 18.5f) * .5f);
    const Color base_ink = enabled
        ? (away_from_playing ? lerp_color(acc, pal_.ink_primary, .18f * (1.f - hover))
                             : lerp_color(lerp_color(pal_.ink_secondary, pal_.ink_primary, .72f), acc, .22f + .78f * hover))
        : pal_.ink_muted;
    draw_icon(Icon::locate, disc.inset(pad, pad), alpha_c(base_ink, enabled ? (.84f + .16f * hover) : .42f), 1.65f);
    if (enabled && away_from_playing) {
        const float dx = disc.right() - 5.5f;
        const float dy = disc.y + 5.5f;
        fill_circle(dx, dy, 3.4f, alpha_c(pal_.surface_base, .90f));
        fill_circle(dx, dy, 2.1f, acc);
    }
    if (enabled && command == Command::locate_now_playing && !reduced_motion_ && !snapshot_mode_ &&
        state.locate_pulse_until > state.visual_time) {
        const float remain = static_cast<float>(std::clamp((state.locate_pulse_until - state.visual_time) / 0.72, 0.0, 1.0));
        const float prog = 1.f - remain;
        const float ease = 1.f - (1.f - prog) * (1.f - prog);
        const float fade = remain * remain;
        const float ring_r = radius + 2.f + 12.f * ease;
        fill_rect(disc, alpha_c(acc, (pal_.light ? .16f : .22f) * fade), radius);
        stroke_circle(disc.cx(), disc.cy(), ring_r, alpha_c(acc, (pal_.light ? .55f : .72f) * fade), 1.8f * remain + .6f);
        visual_animation_ = true;
    }
    if (enabled) add_hit(hits, rect, command, 0, 77);
}

void Renderer::draw_dashboard_dock(
    const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    auto& dock_material = playback_materials_;
    auto material_fill = [&](Rect rect, ID2D1LinearGradientBrush* brush, Color fallback, float radius) {
        if (!brush) { fill_rect(rect, fallback, radius); return; }
        brush->SetStartPoint({rect.x, rect.y});
        brush->SetEndPoint({rect.x, rect.bottom()});
        ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rect.x, rect.y, rect.right(), rect.bottom()),
            radius, radius), brush);
    };

    // Optical Frosted Porcelain (Light) / Deep Smoked Obsidian (Dark) Floating Studio Console
    // Real GPU backdrop Gaussian blur + refined double-layer float shadow + crisp glass chamfer bevel
    {
        const Rect dock = layout.dock;
        const bool wide_dock = layout.width >= 760.f;
        const bool full_left_c = !state.amber_focus_lyrics && wide_dock && (layout.width - layout.playlist_panel.w >= 600.f);
        const bool inside_center_card = !state.amber_focus_lyrics && wide_dock && full_left_c && layout.main_panel.w >= 600.f;
        const Rect dock_card = wide_dock
            ? Rect{dock.x + 2.f, dock.y - 5.f, std::max(0.f, dock.w - 4.f), 56.f}
            : Rect{dock.x + (layout.width < 420.f ? 3.f : 6.f), dock.y + 2.f,
                   std::max(0.f, dock.w - (layout.width < 420.f ? 6.f : 12.f)), std::max(0.f, dock.h - 8.f)};
        const float dock_r = wide_dock ? (dock_card.h * .5f) : (layout.width < 420.f ? 14.f : 18.f);
        const auto dock_rr = D2D1::RoundedRect(D2D1::RectF(dock_card.x, dock_card.y, dock_card.right(), dock_card.bottom()), dock_r, dock_r);

        // Dual-layer soft floating shadow + subtle chromatic ambient underglow (melts gently into floor atmosphere)
        if (pal_.light) {
            draw_soft_shadow(dock_card, dock_r, 22.f,
                inside_center_card ? 5.f : (wide_dock ? 6.f : 4.f), inside_center_card ? .060f : .072f);
            draw_soft_shadow(dock_card.inset(2.f, 1.f), dock_r, 7.f, 1.8f, .034f);
            if (dashboard_surface_.stage_aurora && !state.playback.album_key.empty()) {
                dashboard_surface_.stage_aurora->SetCenter({dock_card.cx(), dock_card.bottom() + 2.f});
                dashboard_surface_.stage_aurora->SetRadiusX(dock_card.w * .44f);
                dashboard_surface_.stage_aurora->SetRadiusY(16.f);
                dashboard_surface_.stage_aurora->SetOpacity(.34f);
                ctx_->FillRectangle(D2D1::RectF(dock_card.x - 12.f, dock_card.y + 8.f, dock_card.right() + 12.f, dock_card.bottom() + 18.f),
                    dashboard_surface_.stage_aurora.Get());
                dashboard_surface_.stage_aurora->SetOpacity(1.f);
            }
        } else {
            draw_soft_shadow(dock_card, dock_r, inside_center_card ? 22.f : 26.f, inside_center_card ? 7.f : 8.f, .36f);
            draw_soft_shadow(dock_card.inset(2.f, 1.f), dock_r, 7.f, 2.f, .20f);
        }

        // High-vibrancy real GPU cropped backdrop Gaussian blur (bright translucent Liquid Ambient Glass transmission)
        draw_frosted_backdrop(dock_card, dock_r, pal_.light ? 24.f : 28.f,
            pal_.light ? 1.44f : 1.62f, pal_.light ? 0.036f : 0.055f);

        // Diagonal dual-tone optical glass body (top-left primary hue refraction -> crystal core -> bottom-right companion tone)
        if (dashboard_surface_.dock_floor) {
            dashboard_surface_.dock_floor->SetStartPoint({dock_card.x, dock_card.y});
            dashboard_surface_.dock_floor->SetEndPoint({dock_card.right(), dock_card.bottom()});
            ctx_->FillRoundedRectangle(dock_rr, dashboard_surface_.dock_floor.Get());
        } else {
            fill_rect(dock_card, pal_.dock_tint, dock_r);
        }
        // Soft internal cover-color light bleed inside the left glass chamber behind the spinning cover
        if (!layout.dock_cover.empty() && dashboard_surface_.stage_aurora && !state.playback.album_key.empty()) {
            const float brx = std::min(dock_card.w * .36f, 210.f);
            const float bry = dock_card.h * 1.25f;
            dashboard_surface_.stage_aurora->SetCenter({layout.dock_cover.cx() + 14.f, dock_card.cy()});
            dashboard_surface_.stage_aurora->SetRadiusX(brx);
            dashboard_surface_.stage_aurora->SetRadiusY(bry);
            dashboard_surface_.stage_aurora->SetOpacity(pal_.light ? .36f : .52f);
            ctx_->FillRoundedRectangle(dock_rr, dashboard_surface_.stage_aurora.Get());
            dashboard_surface_.stage_aurora->SetOpacity(1.f);
        }
        // Subtle companion chromatic bloom echoing gently into the right glass chamber
        if (dashboard_surface_.lyrics_aura && !state.playback.album_key.empty()) {
            dashboard_surface_.lyrics_aura->SetCenter({dock_card.right() - dock_card.w * .18f, dock_card.cy() + 6.f});
            dashboard_surface_.lyrics_aura->SetRadiusX(std::min(dock_card.w * .30f, 180.f));
            dashboard_surface_.lyrics_aura->SetRadiusY(dock_card.h * 1.15f);
            dashboard_surface_.lyrics_aura->SetOpacity(pal_.light ? .24f : .34f);
            ctx_->FillRoundedRectangle(dock_rr, dashboard_surface_.lyrics_aura.Get());
            dashboard_surface_.lyrics_aura->SetOpacity(1.f);
        }
        if (dashboard_surface_.dock_gloss) {
            dashboard_surface_.dock_gloss->SetStartPoint({0.f, dock_card.y});
            dashboard_surface_.dock_gloss->SetEndPoint({0.f, dock_card.bottom()});
            ctx_->FillRoundedRectangle(dock_rr, dashboard_surface_.dock_gloss.Get());
        }
        ensure_glass_brushes();
        if (glass_brushes_.spot && state.mouse_x >= dock_card.x - 140.f && state.mouse_x <= dock_card.right() + 140.f &&
            state.mouse_y >= dock_card.y - 100.f && state.mouse_y <= dock_card.bottom() + 100.f) {
            glass_brushes_.spot->SetCenter({state.mouse_x, state.mouse_y});
            glass_brushes_.spot->SetOpacity(pal_.light ? .14f : .16f);
            ctx_->FillRoundedRectangle(dock_rr, glass_brushes_.spot.Get());
        }
        // Double-chamfer sculpted optical lens perimeter: inner luminous refraction ring + outer Fresnel bevel
        {
            const Rect inner_rim = dock_card.inset(1.4f, 1.4f);
            const float inner_r = std::max(0.f, dock_r - 1.4f);
            stroke_rect(inner_rim,
                pal_.light ? rgba(0xff, 0xff, 0xff, .72f) : rgba(0xff, 0xff, 0xff, .135f),
                inner_r, .9f);
        }
        if (dashboard_surface_.dock_rim) {
            dashboard_surface_.dock_rim->SetStartPoint({dock_card.x, dock_card.y});
            dashboard_surface_.dock_rim->SetEndPoint({dock_card.right(), dock_card.bottom()});
            const Rect rim = dock_card.inset(.5f, .5f);
            ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()), dock_r, dock_r),
                dashboard_surface_.dock_rim.Get(), 1.f);
        }
        if (dashboard_surface_.dock_sheen) {
            const float sx0 = dock_card.x + dock_r * .72f;
            const float sx1 = dock_card.right() - dock_r * .72f;
            if (sx1 > sx0 + 8.f) {
                dashboard_surface_.dock_sheen->SetStartPoint({sx0, dock_card.y + .9f});
                dashboard_surface_.dock_sheen->SetEndPoint({sx1, dock_card.y + .9f});
                ctx_->FillRectangle(D2D1::RectF(sx0, dock_card.y + .55f, sx1, dock_card.y + 1.65f), dashboard_surface_.dock_sheen.Get());
            }
        }
        if (dashboard_surface_.dock_caustic) {
            const float cx0 = dock_card.x + dock_r * .80f;
            const float cx1 = dock_card.right() - dock_r * .80f;
            if (cx1 > cx0 + 16.f) {
                dashboard_surface_.dock_caustic->SetStartPoint({cx0, dock_card.bottom() - 1.2f});
                dashboard_surface_.dock_caustic->SetEndPoint({cx1, dock_card.bottom() - 1.2f});
                ctx_->FillRectangle(D2D1::RectF(cx0, dock_card.bottom() - 2.1f, cx1, dock_card.bottom() - .55f),
                    dashboard_surface_.dock_caustic.Get());
            }
        }
        if (wide_dock) add_hit(hits, dock_card, Command::none, 0, 73);
    }

    if (!layout.dock_cover.empty()) {
        const bool circular_cover = layout.width >= 760.f;
        const float cover_r = circular_cover ? (layout.dock_cover.w * .5f) : ui_radius::sm;
        // Restrained jewel backlight strictly contained inside the 56px console capsule
        if (dashboard_surface_.dock_play_glow && !state.playback.album_key.empty()) {
            const float gr = layout.dock_cover.w * .64f;
            dashboard_surface_.dock_play_glow->SetCenter({layout.dock_cover.cx(), layout.dock_cover.cy()});
            dashboard_surface_.dock_play_glow->SetRadiusX(gr);
            dashboard_surface_.dock_play_glow->SetRadiusY(gr);
            ctx_->FillRectangle(D2D1::RectF(layout.dock_cover.cx() - gr, layout.dock_cover.cy() - gr,
                layout.dock_cover.cx() + gr, layout.dock_cover.cy() + gr), dashboard_surface_.dock_play_glow.Get());
        }
        draw_soft_shadow(layout.dock_cover, cover_r, 12.f, 3.f, pal_.shadow_md_alpha);
        const Pixels* pixels = artwork ? artwork(state.playback.album_key) : nullptr;
        ID2D1Bitmap1* bmp = (pixels && pixels->width > 0) ? get_artwork_bitmap(state.playback.album_key, true, artwork) : nullptr;
        if (circular_cover) {
            const float angle = (snapshot_mode_ || reduced_motion_) ? 0.f : state.dock_cover_angle;
            // Precision turntable outer chamfer lip framing the spinning disc jewel
            stroke_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), cover_r + 1.f,
                pal_.light ? rgba(0x14, 0x18, 0x22, .08f) : rgba(0x00, 0x00, 0x00, .42f), 1.5f);
            if (bmp) draw_circular_bitmap(bmp, layout.dock_cover, angle, 1.f);
            else draw_cover_placeholder(layout.dock_cover, cover_r, true, state.playback.album_key);
            stroke_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), cover_r - .5f,
                pal_.light ? rgba(0xff, 0xff, 0xff, .62f) : rgba(0xff, 0xff, 0xff, .28f), 1.f);
            // Micro analog center spindle ring subtly anchoring the spinning vinyl label
            fill_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), 3.2f, rgba(0x0b, 0x0a, 0x0e, .55f));
            stroke_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), 3.2f, rgba(0xff, 0xff, 0xff, .26f), .8f);
            fill_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), 1.1f, pal_.light ? rgba(0xff, 0xfd, 0xfa, .88f) : pal_.accent_bright);
        } else {
            if (bmp) draw_rounded_bitmap(bmp, layout.dock_cover, cover_r, 1.f, true);
            else draw_cover_placeholder(layout.dock_cover, cover_r, false, state.playback.album_key);
            draw_sleeve_finish(layout.dock_cover, cover_r);
        }
        const float chov = hover_progress(Command::dock_cover, 0, state.hover_command == Command::dock_cover);
        if (chov > .01f) {
            fill_rect(layout.dock_cover, rgba(0x0c, 0x0b, 0x0e, .42f * chov), cover_r);
            const float esz = std::clamp(layout.dock_cover.w * .42f, 14.f, 18.f);
            draw_icon(state.amber_focus_lyrics ? Icon::close : Icon::expand,
                {layout.dock_cover.cx() - esz * .5f, layout.dock_cover.cy() - esz * .5f, esz, esz},
                rgba(0xff, 0xfb, 0xf5, .94f * chov), 1.75f);
            stroke_rect(layout.dock_cover.inset(.5f, .5f), alpha_c(pal_.accent_bright, .62f * chov), cover_r, 1.25f);
        }
        add_hit(hits, layout.dock_cover, Command::dock_cover, 0, 74);
    }
    if (!layout.dock_meta.empty()) {
        const bool idle_meta = state.playback.title.empty();
        const bool has_artist = !state.playback.artist.empty();
        const std::wstring title_str = idle_meta ? std::wstring(ui_text(state, L"未在播放", L"Not Playing")) : state.playback.title;
        const Rect title_box = has_artist
            ? Rect{layout.dock_meta.x, layout.dock_meta.y, layout.dock_meta.w, 21.f}
            : layout.dock_meta;
        if (dock_marquee_track_ != state.playback.track_id) {
            dock_marquee_track_ = state.playback.track_id;
            dock_marquee_start_ = visual_time_;
        }
        const float title_w = measure_text_width(title_str, ui_type::base, idle_meta ? 500 : 600);
        const bool scroll_title = !snapshot_mode_ && !reduced_motion_ &&
            state.playback.playing && !state.playback.paused &&
            !idle_meta && title_w > title_box.w + 2.f && title_box.w >= 48.f;
        if (scroll_title) {
            constexpr float gap = 42.f;
            const float cycle = title_w + gap;
            constexpr double pause_s = 2.4;
            constexpr double speed = 26.0;
            const double move_s = static_cast<double>(cycle) / speed;
            const double period = pause_s + move_s;
            const double phase = std::fmod(std::max(0.0, visual_time_ - dock_marquee_start_), period);
            const float offset = phase <= pause_s ? 0.f : static_cast<float>((phase - pause_s) * speed);
            const bool fade_left = offset > 1.f;
            const uint32_t mask_key = fade_left ? 2u : 1u;
            if (!dashboard_surface_.np_marquee_mask || dashboard_surface_.np_marquee_mask_key != mask_key) {
                dashboard_surface_.np_marquee_mask.Reset();
                dashboard_surface_.np_marquee_mask_key = mask_key;
                const float lf = fade_left ? 0.08f : 0.f;
                const D2D1_GRADIENT_STOP mstops[] = {
                    {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, fade_left ? 0.f : 1.f)},
                    {lf,    D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {0.88f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                    {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                };
                ComPtr<ID2D1GradientStopCollection> mc;
                if (SUCCEEDED(ctx_->CreateGradientStopCollection(mstops, 4, &mc))) {
                    ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}),
                        mc.Get(), &dashboard_surface_.np_marquee_mask);
                }
            }
            const auto tr = D2D1::RectF(title_box.x, title_box.y, title_box.right(), title_box.bottom());
            if (dashboard_surface_.np_marquee_mask) {
                dashboard_surface_.np_marquee_mask->SetStartPoint({title_box.x, 0.f});
                dashboard_surface_.np_marquee_mask->SetEndPoint({title_box.right(), 0.f});
                ctx_->PushLayer(D2D1::LayerParameters(tr, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    D2D1::Matrix3x2F::Identity(), 1.f, dashboard_surface_.np_marquee_mask.Get()), nullptr);
            } else {
                ctx_->PushAxisAlignedClip(tr, D2D1_ANTIALIAS_MODE_ALIASED);
            }
            draw_text(title_str, {title_box.x - offset, title_box.y, title_w + 16.f, title_box.h},
                      ui_type::base, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
            if (offset > 1.f) {
                draw_text(title_str, {title_box.x - offset + cycle, title_box.y, title_w + 16.f, title_box.h},
                          ui_type::base, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
            }
            if (dashboard_surface_.np_marquee_mask) ctx_->PopLayer();
            else ctx_->PopAxisAlignedClip();
            visual_animation_ = true;
        } else {
            draw_text(title_str, title_box, ui_type::base,
                idle_meta ? pal_.ink_muted : pal_.ink_primary, idle_meta ? 500 : 600);
        }
        if (has_artist) {
            draw_text(state.playback.artist, {layout.dock_meta.x, layout.dock_meta.y + 23.f, layout.dock_meta.w, 18.f},
                      ui_type::sm, alpha_c(pal_.ink_secondary, pal_.light ? .86f : .88f), 400);
        }
    }
    auto dock_button = [&](Rect rect, Icon icon, Command command, bool active = false, float icon_size = 18.f,
                           Color active_tint = {0, 0, 0, 0}, bool fill_active = false, bool badge_dot = false) {
        if (rect.empty()) return;
        const float hover = hover_progress(command, 0, state.hover_command == command);
        const bool pressed = state.press_command == command;
        const Color tint = active_tint.a > .01f ? active_tint : (pal_.light ? pal_.accent : pal_.accent_bright);
        const float r = std::min(rect.w, rect.h) * .5f;
        // Clean, confident circular dock controls (zero hanging dot below active buttons)
        if (active && fill_active) {
            fill_circle(rect.cx(), rect.cy(), std::min(14.f, r - 1.f), alpha_c(tint, pal_.light ? .11f : .16f));
            if (hover > .01f || pressed) {
                fill_rect(rect, alpha_c(tint, .09f * hover + (pressed ? .06f : 0.f)), r);
            }
        } else if (active && !badge_dot) {
            fill_rect(rect, alpha_c(tint, (pal_.light ? .12f : .16f) + .06f * hover + (pressed ? .05f : 0.f)), r);
            stroke_rect(rect.inset(.5f, .5f), alpha_c(tint, (pal_.light ? .26f : .34f) + .12f * hover), r, .9f);
        } else if (pressed || hover > .01f) {
            fill_rect(rect, alpha_c(pal_.ink_primary,
                (pal_.light ? .065f : .09f) * hover + (pressed ? .05f : 0.f)), r);
        }
        const float size = icon_size - (pressed ? 1.f : 0.f);
        const Color ink = (active && !badge_dot)
            ? tint
            : lerp_color(pal_.ink_secondary, pal_.ink_primary, .80f + .20f * hover);
        draw_icon(icon, {rect.cx() - size * .5f, rect.cy() - size * .5f, size, size},
            ink, 1.72f, active && fill_active ? ink : Color{0, 0, 0, 0});
        // Crisp minimal top-right jewel indicator when queue has pending items (closed state)
        if (active && !fill_active && badge_dot) {
            const float bx = rect.cx() + size * .38f;
            const float by = rect.cy() - size * .36f;
            fill_circle(bx, by, 3.6f, alpha_c(pal_.surface_base, .92f));
            fill_circle(bx, by, 2.2f, tint);
        }
        add_hit(hits, rect, command, 0, 74);
    };
    dock_button(layout.dock_favorite, Icon::heart, Command::toggle_fav_now, state.playback.favorite, 19.f, pal_.heart, true);
    if (layout.dock.w >= 680.f && !layout.dock_favorite.empty() && !layout.dock_prev.empty() &&
        layout.dock_prev.x > layout.dock_favorite.right() + 6.f) {
        const float div_x = std::round((layout.dock_favorite.right() + layout.dock_prev.x) * .5f);
        fill_rect({div_x, layout.dock_prev.cy() - 9.f, 1.f, 18.f},
            pal_.light ? rgba(0x12, 0x16, 0x22, .065f) : rgba(0xff, 0xff, 0xff, .065f));
    }
    dock_button(layout.dock_prev, Icon::prev, Command::prev_track, false, 20.f);
    const bool play_hovered = state.hover_command == Command::play_pause;
    const bool play_pressed = state.press_command == Command::play_pause;
    const float play_hover = hover_progress(Command::play_pause, 0, play_hovered);
    const float play_inset = play_pressed ? 1.0f : (-0.4f * play_hover);
    const Rect play = layout.dock_play.inset(play_inset, play_inset);
    // Subtle jewel aura behind the central play orb + crisp convex glass reflection
    if (dashboard_surface_.dock_play_glow) {
        const float pgr = play.w * .85f;
        dashboard_surface_.dock_play_glow->SetCenter({play.cx(), play.cy()});
        dashboard_surface_.dock_play_glow->SetRadiusX(pgr);
        dashboard_surface_.dock_play_glow->SetRadiusY(pgr);
        dashboard_surface_.dock_play_glow->SetOpacity(pal_.light ? (.75f + .25f * play_hover) : (.92f + .25f * play_hover));
        ctx_->FillRectangle(D2D1::RectF(play.cx() - pgr, play.cy() - pgr, play.cx() + pgr, play.cy() + pgr),
            dashboard_surface_.dock_play_glow.Get());
        dashboard_surface_.dock_play_glow->SetOpacity(1.f);
    }
    draw_soft_shadow(play, play.w * .5f, 12.f, 2.5f + .5f * play_hover, pal_.light ? (.13f + .05f * play_hover) : (.28f + .08f * play_hover));
    {
        // Harmonized satin jewel/champagne play orb unified with the center action pill (no stark clinical black/white clash)
        const Color orb_top = pal_.light
            ? lerp_oklab(pal_.accent, pal_.accent_bright, .42f)
            : lerp_oklab(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .22f);
        const Color orb_bot = pal_.light
            ? lerp_oklab(pal_.accent, pal_.accent_bright, .06f)
            : lerp_oklab(rgba(0xea, 0xee, 0xf8), pal_.accent, .26f);
        const D2D1_GRADIENT_STOP ostops[] = {
            {0.f, D2D1::ColorF(orb_top.r, orb_top.g, orb_top.b, pal_.light ? .94f : .96f)},
            {1.f, D2D1::ColorF(orb_bot.r, orb_bot.g, orb_bot.b, pal_.light ? .98f : .98f)}};
        ComPtr<ID2D1GradientStopCollection> oc;
        ComPtr<ID2D1LinearGradientBrush> obr;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(ostops, 2, &oc)) &&
            SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({play.x, play.y}, {play.x, play.bottom()}), oc.Get(), &obr))) {
            ctx_->FillEllipse(D2D1::Ellipse({play.cx(), play.cy()}, play.w * .5f, play.h * .5f), obr.Get());
        } else {
            material_fill(play, dock_material.play.Get(), pal_.play_bg_top, play.w * .5f);
        }
    }
    if (dashboard_surface_.dock_gloss) {
        dashboard_surface_.dock_gloss->SetStartPoint({0.f, play.y});
        dashboard_surface_.dock_gloss->SetEndPoint({0.f, play.y + play.h * .58f});
        dashboard_surface_.dock_gloss->SetOpacity(pal_.light ? (.42f + .12f * play_hover) : (.44f + .14f * play_hover));
        ctx_->FillEllipse(D2D1::Ellipse({play.cx(), play.cy()}, play.w * .5f - .8f, play.h * .5f - .8f),
            dashboard_surface_.dock_gloss.Get());
        dashboard_surface_.dock_gloss->SetOpacity(1.f);
    }
    if (play_hover > .01f) fill_circle(play.cx(), play.cy(), play.w * .5f,
        pal_.light ? rgba(255, 255, 255, .10f * play_hover) : rgba(255, 255, 255, .12f * play_hover));
    stroke_circle(play.cx(), play.cy(), play.w * .5f - .5f,
        pal_.light ? rgba(255, 255, 255, .28f) : rgba(255, 255, 255, .42f), .95f);
    const bool is_playing_now = state.playback.playing && !state.playback.paused;
    draw_icon(is_playing_now ? Icon::pause : Icon::play,
              {play.cx() - 10.75f + (is_playing_now ? 0.f : 1.f), play.cy() - 10.75f, 21.5f, 21.5f}, pal_.play_ink, 1.8f);
    if (state.playback.stop_after_current) {
        const Rect sac{play.right() - 9.f, play.bottom() - 9.f, 9.f, 9.f};
        fill_circle(sac.cx(), sac.cy(), 5.5f, pal_.surface_base);
        fill_rect(sac.inset(2.f, 2.f), pal_.accent, 1.5f);
    }
    add_hit(hits, layout.dock_play, Command::play_pause, 0, 74);
    dock_button(layout.dock_next, Icon::next, Command::next_track, false, 20.f);
    // Floating open acoustic waveform directly on the frosted dock (zero bulky pill box)
    const double shown_time = state.scrubbing && state.scrub_hover_ratio >= 0.f
        ? state.playback.duration * state.scrub_hover_ratio : state.playback.elapsed;
    const float progress = state.playback.duration > 0.0
        ? static_cast<float>(std::clamp(shown_time / state.playback.duration, 0.0, 1.0)) : 0.f;
    draw_text(format_time(shown_time), layout.time_current, ui_type::xs,
        lerp_color(pal_.ink_secondary, pal_.ink_primary, .48f), 500,
        DWRITE_TEXT_ALIGNMENT_TRAILING, false, false);
    const bool rem_mode = state.show_time_remaining && state.playback.duration > 0.0;
    const std::wstring total_label = (state.playback.playing && state.playback.duration <= 0.0)
        ? L"--:--"
        : rem_mode ? (L"-" + format_time(std::max(0.0, state.playback.duration - shown_time)))
                   : format_time(state.playback.duration);
    const bool time_hov = state.hover_command == Command::toggle_time_remaining;
    draw_text(total_label, layout.time_total, ui_type::xs, time_hov ? pal_.ink_primary : pal_.ink_secondary, 400,
        DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
    if (!layout.time_total.empty()) add_hit(hits, layout.time_total, Command::toggle_time_remaining, 0, 74);
    const bool active_scrub = !state.scrubbing && state.hover_command == Command::seek_ratio &&
        state.playback.duration > 0.0 && !state.queue_open && !state.vol_open;
    draw_dashboard_waveform(state, layout.scrubber, progress);
    if ((active_scrub || state.scrubbing) && state.scrub_hover_ratio >= 0.f && state.playback.duration > 0.0) {
        const float ratio = std::clamp(state.scrub_hover_ratio, 0.f, 1.f);
        const float x = layout.scrubber.x + layout.scrubber.w * ratio;
        const std::wstring tip = format_time(state.playback.duration * ratio);
        const float tip_w = std::max(40.f, measure_text_width(tip, ui_type::xs, 600) + 14.f);
        const float tip_x = std::clamp(x - tip_w * .5f, layout.scrubber.x, std::max(layout.scrubber.x, layout.scrubber.right() - tip_w));
        const float tip_y = (layout.width >= 760.f)
            ? (layout.dock.y - 24.f) : (layout.dock.y - 14.f);
        const Rect tip_r{tip_x, tip_y, tip_w, 20.f};
        draw_soft_shadow(tip_r, tip_r.h * .5f, 12.f, 2.5f, pal_.shadow_md_alpha);
        fill_rect(tip_r, alpha_c(pal_.pop_tint, .96f), tip_r.h * .5f);
        stroke_rect(tip_r.inset(.5f, .5f), lerp_color(pal_.ring_hairline, pal_.active_pill_border, .42f), tip_r.h * .5f, 1.f);
        fill_rect({tip_r.x + 10.f, tip_r.y + .75f, std::max(0.f, tip_r.w - 20.f), 1.f},
            pal_.light ? rgba(0xff, 0xff, 0xff, .84f) : rgba(0xff, 0xff, 0xff, .22f));
        draw_text(tip, tip_r, ui_type::xs, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
    }
    add_hit(hits, layout.scrubber, Command::seek_ratio, 0, 74);
    // Symmetric vertical hairline separator framing the open right-side utility console (no nested capsule pill)
    if (layout.dock.w >= 680.f && !layout.time_total.empty() && !layout.utility_panel.empty() &&
        layout.utility_panel.x > layout.time_total.right() + 6.f &&
        std::abs(layout.time_total.cy() - layout.utility_panel.cy()) < 6.f) {
        const float div_x = std::round((layout.time_total.right() + layout.utility_panel.x) * .5f);
        fill_rect({div_x, layout.utility_panel.cy() - 9.f, 1.f, 18.f},
            pal_.light ? rgba(0x12, 0x16, 0x22, .075f) : rgba(0xff, 0xff, 0xff, .075f));
    }
    const Icon order_icon = state.playback.shuffle ? Icon::shuffle
        : state.playback.repeat == RepeatMode::one ? Icon::repeat_one
        : state.playback.repeat == RepeatMode::all ? Icon::repeat
        : Icon::order_seq;
    dock_button(layout.dock_order, order_icon, Command::amber_order_cycle, state.playback.order_index != 0, 19.f);
    dock_button(layout.dock_lyrics, Icon::lyrics, Command::toggle_lyrics, state.amber_focus_lyrics, 19.5f);
    dock_button(layout.dock_queue, Icon::queue, Command::toggle_queue, state.queue_open || !state.queue.empty(),
        19.5f, {0, 0, 0, 0}, false, !state.queue_open);
    dock_button(layout.dock_volume, state.playback.muted ? Icon::mute : Icon::vol, Command::toggle_vol_pop,
        state.vol_open || state.playback.muted, 19.5f);
}

void Renderer::draw_amber_dashboard_overlays(
    const State& state, const AmberLayout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    // Pass 2 frosted optical-glass floating locate button and console dock (sampled directly over scene_bitmap_)
    const bool library_overlay = layout.width < kAmberRailWidth && state.drawer_open;
    if (!state.amber_focus_lyrics && !layout.locate_btn.empty() && !library_overlay) {
        const bool fav_view = state.favorites_view;
        const bool in_overview = !fav_view && state.depth == Depth::albums && state.album_mode == AlbumMode::grid;
        const bool in_list = !fav_view && state.depth == Depth::albums && state.album_mode == AlbumMode::list;
        const size_t center_index = state.albums.empty() ? 0 : (state.depth == Depth::tracks
            ? std::min(state.detail_album_index, state.albums.size() - 1)
            : static_cast<size_t>(std::clamp(state.cf_visual_index(), 0, static_cast<int>(state.albums.size()) - 1)));
        const Album* album = state.albums.empty() ? nullptr : &state.albums[center_index];
        const bool has_playback = state.playback.playing || state.playback.paused;
        bool away_playing = false;
        if (has_playback && (!state.playback.album_key.empty() || !state.playback.track_id.empty())) {
            if (in_list) {
                const size_t playing_flat = find_playing_flat_track_index(state);
                if (playing_flat == SIZE_MAX || layout.track_rows.empty()) {
                    away_playing = true;
                } else {
                    const float list_max = compute_detail_max_scroll(state, layout);
                    const float scroll = std::clamp(state.list_scroll, 0.f, list_max);
                    const float row_top = static_cast<float>(playing_flat) * layout.track_step;
                    const float row_bot = row_top + layout.track_step;
                    away_playing = row_bot < scroll + 2.f || row_top > scroll + layout.track_rows.h - 2.f;
                }
            } else {
                away_playing = !album || !album_matches_playback(state, *album) || fav_view || in_overview;
            }
        }
        draw_dashboard_locate_button(layout.locate_btn, Command::locate_now_playing, state, hits, has_playback, away_playing);
    }
    draw_dashboard_dock(state, layout, hits, artwork);

    if (state.status_notice_timer > 0.0 && !state.status_notice.empty()) {
        const float fade = (reduced_motion_ || snapshot_mode_) ? 1.f
            : static_cast<float>(std::clamp(state.status_notice_timer / 0.35, 0.0, 1.0));
        if (fade < 1.f) visual_animation_ = true;
        const bool undo = state.can_undo_removal();
        const float action_width = undo ? 54.f : 0.f;
        const float max_toast_w = !layout.locate_btn.empty()
            ? std::max(120.f, layout.locate_btn.x - layout.main_panel.x - 24.f)
            : std::max(120.f, layout.main_panel.w - 24.f);
        const float toast_width = std::clamp(
            measure_text_width(state.status_notice, ui_type::base, 600) + 38.f + action_width,
            84.f, max_toast_w);
        float toast_x = layout.main_panel.cx() - toast_width * .5f;
        if (!layout.locate_btn.empty() && toast_x + toast_width > layout.locate_btn.x - 10.f) {
            toast_x = std::max(layout.main_panel.x + 12.f, layout.locate_btn.x - 10.f - toast_width);
        }
        const float toast_floor = std::min(layout.main_panel.bottom(), layout.dock.y);
        const Rect toast{toast_x, toast_floor - 50.f, toast_width, 36.f};
        if (fade < .999f) {
            ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), fade), nullptr);
        }
        GlassStyle gs;
        gs.tint = alpha_c(pal_.pop_tint, pal_.light ? .94f : .84f);
        gs.radius = 12.f;
        gs.blur = 12.f;
        gs.refract_scale = 0.f;
        gs.heavy_pop = true;
        draw_liquid_glass(toast, gs, state, false);
        Rect message = toast;
        message.w -= action_width;
        draw_text(state.status_notice, message, ui_type::base, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (undo) {
            const Rect action{message.right(), toast.y + 3.f, action_width - 4.f, toast.h - 6.f};
            if (state.hover_command == Command::undo_removal) fill_rect(action, pal_.row_hover, ui_radius::sm);
            draw_text(ui_text(state, L"撤销", L"Undo"), action, ui_type::base, pal_.accent, 600, DWRITE_TEXT_ALIGNMENT_CENTER);
            add_hit(hits, toast, Command::none, 0, 80);
            add_hit(hits, action, Command::undo_removal, static_cast<size_t>(state.removal_revision), 81);
        }
        if (fade < .999f) ctx_->PopLayer();
    } else if (!state.typeahead_preview.empty() && state.visual_time < state.typeahead_preview_until && !layout.main_panel.empty()) {
        const float remain = static_cast<float>(state.typeahead_preview_until - state.visual_time);
        const float fade = (reduced_motion_ || snapshot_mode_) ? 1.f : std::clamp(remain / 0.30f, 0.f, 1.f);
        if (fade < 1.f) visual_animation_ = true;
        const float pw = std::clamp(measure_text_width(state.typeahead_preview, ui_type::md, 600) + 32.f, 52.f, std::max(52.f, layout.main_panel.w - 48.f));
        const float pill_floor = std::min(layout.main_panel.bottom(), layout.dock.y);
        const Rect pill{layout.main_panel.cx() - pw * .5f, pill_floor - 46.f, pw, 32.f};
        draw_soft_shadow(pill, 16.f, 14.f, 4.f, (pal_.light ? .14f : .40f) * fade);
        fill_rect(pill, alpha_c(pal_.pop_tint, pal_.pop_tint.a * fade), 16.f);
        stroke_rect(pill.inset(.5f, .5f), alpha_c(pal_.active_pill_border, pal_.active_pill_border.a * fade), 16.f, 1.f);
        draw_text(state.typeahead_preview, pill.inset(12.f, 0.f), ui_type::md, alpha_c(pal_.ink_primary, fade), 600, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    auto begin_pop_anim = [&](Rect anchor, float p, D2D1_MATRIX_3X2_F& prev_xf) -> bool {
        if (snapshot_mode_ || reduced_motion_ || p >= 0.995f) return false;
        const float ease = 1.f - (1.f - p) * (1.f - p);
        ctx_->GetTransform(&prev_xf);
        const float sc = 0.97f + 0.03f * ease;
        const float dy = 8.f * (1.f - ease);
        ctx_->SetTransform(
            D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(anchor.cx(), anchor.cy())) *
            D2D1::Matrix3x2F::Translation(0.f, dy) * prev_xf);
        ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), ease), nullptr);
        visual_animation_ = true;
        return true;
    };
    auto end_pop_anim = [&](bool pushed, const D2D1_MATRIX_3X2_F& prev_xf) {
        if (!pushed) return;
        ctx_->PopLayer();
        ctx_->SetTransform(prev_xf);
    };

    if (state.queue_open && !layout.queue_popup.empty()) {
        D2D1_MATRIX_3X2_F q_xf{};
        const bool q_anim = begin_pop_anim(layout.queue_popup, queue_pop_p_, q_xf);
        Layout queue;
        queue.queue_pop = layout.queue_popup;
        queue.queue_list = layout.queue_rows;
        queue.queue_scrollbar = layout.queue_scrollbar;
        queue.rows.queue = layout.queue_step;
        queue.queue_close = {queue.queue_pop.right() - 42.f, queue.queue_pop.y + 13.f, 30.f, 30.f};
        queue.queue_clear_btn = {queue.queue_close.x - 48.f, queue.queue_close.y + 2.f, 42.f, 26.f};
        draw_queue_popover(state, queue, hits, artwork);
        end_pop_anim(q_anim, q_xf);
    }

    if (state.vol_open && !layout.volume_popup.empty()) {
        D2D1_MATRIX_3X2_F v_xf{};
        const bool v_anim = begin_pop_anim(layout.volume_popup, vol_pop_p_, v_xf);
        // Sculpted vertical smoked-obsidian / frosted-porcelain volume popover
        const Rect popup = layout.volume_popup;
        GlassStyle gs;
        gs.tint = alpha_c(pal_.pop_tint, pal_.light ? .92f : .78f);
        gs.pill = true;
        gs.radius = 22.f;
        gs.blur = 12.f;
        gs.refract_scale = 0.f;
        gs.heavy_pop = true;
        draw_liquid_glass(popup, gs, state, false);
        add_hit(hits, popup, Command::none, 0, 90);

        const float amount = state.playback.muted ? 0.f : std::clamp(state.playback.volume, 0.f, 1.f);
        const int pct = static_cast<int>(std::lround(amount * 100.f));
        draw_text(std::to_wstring(pct), {popup.x, popup.y + 8.f, popup.w, 18.f}, ui_type::xs,
            state.playback.muted ? pal_.accent : pal_.ink_muted, 600, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);

        const Rect slider = layout.dock_volume_slider;
        if (!slider.empty()) {
            const float track_w = 4.f;
            const Rect track{slider.cx() - track_w * .5f, slider.y, track_w, slider.h};
            fill_rect(track, alpha_c(pal_.ink_primary, pal_.light ? .12f : .16f), track_w * .5f);
            // Quiet optical fader micro-ticks (25% / 50% / 75%) flanking the vertical groove
            for (float frac : {0.25f, 0.50f, 0.75f}) {
                const float ty = track.bottom() - track.h * frac;
                const Color tk = alpha_c(pal_.ink_primary, pal_.light ? .14f : .13f);
                fill_rect({track.x - 5.f, ty, 3.f, 1.f}, tk);
                fill_rect({track.right() + 2.f, ty, 3.f, 1.f}, tk);
            }
            const float fill_h = track.h * amount;
            if (fill_h > 0.5f) {
                const Rect filled{track.x, track.bottom() - fill_h, track.w, fill_h};
                if (auto* vbrush = get_accent_grad_brush(true)) {
                    vbrush->SetStartPoint({filled.cx(), filled.y});
                    vbrush->SetEndPoint({filled.cx(), filled.bottom()});
                    ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(filled.x, filled.y, filled.right(), filled.bottom()), track_w * .5f, track_w * .5f), vbrush);
                } else {
                    fill_rect(filled, pal_.accent, track_w * .5f);
                }
            }
            const float knob_y = track.bottom() - fill_h;
            const float knob_r = state.vol_dragging ? 6.5f : 5.5f;
            if (dashboard_surface_.dock_play_glow) {
                const float gr = knob_r * 2.6f;
                dashboard_surface_.dock_play_glow->SetCenter({track.cx(), knob_y});
                dashboard_surface_.dock_play_glow->SetRadiusX(gr);
                dashboard_surface_.dock_play_glow->SetRadiusY(gr);
                ctx_->FillRectangle(D2D1::RectF(track.cx() - gr, knob_y - gr, track.cx() + gr, knob_y + gr),
                    dashboard_surface_.dock_play_glow.Get());
            }
            fill_circle(track.cx(), knob_y + 1.5f, knob_r + .5f, rgba(0x00, 0x00, 0x00, pal_.light ? .16f : .44f));
            fill_circle(track.cx(), knob_y, knob_r, pal_.light ? pal_.surface_base : pal_.ink_primary);
            stroke_circle(track.cx(), knob_y, knob_r, pal_.accent, 1.65f);
            fill_circle(track.cx() - 1.2f, knob_y - 1.4f, 1.5f, rgba(0xff, 0xff, 0xff, pal_.light ? .85f : .55f));
            fill_circle(track.cx(), knob_y, 1.6f, pal_.accent);
            add_hit(hits, slider, Command::set_volume, 0, 94);
        }

        if (!layout.volume_mute.empty()) {
            const bool mh = state.hover_command == Command::toggle_mute;
            if (mh || state.playback.muted) {
                fill_circle(layout.volume_mute.cx(), layout.volume_mute.cy(), 13.5f,
                    state.playback.muted ? pal_.active_pill_bg : pal_.row_hover);
            }
            draw_icon(state.playback.muted ? Icon::mute : Icon::vol, layout.volume_mute.inset(7.f, 7.f),
                state.playback.muted ? pal_.accent : (mh ? pal_.ink_primary : pal_.ink_secondary), 1.65f);
            add_hit(hits, layout.volume_mute, Command::toggle_mute, 0, 94);
        }
        if (!layout.volume_output.empty()) {
            const float sep_y = (layout.volume_mute.bottom() + layout.volume_output.y) * .5f;
            fill_rect({popup.x + 11.f, sep_y, popup.w - 22.f, 1.f},
                alpha_c(pal_.ink_primary, pal_.light ? .08f : .10f), .5f);
            const bool oh = state.hover_command == Command::toggle_signal_path;
            if (oh || state.signal_path_open) {
                fill_circle(layout.volume_output.cx(), layout.volume_output.cy(), 13.5f,
                    state.signal_path_open ? pal_.active_pill_bg : pal_.row_hover);
            }
            draw_icon(Icon::signal, layout.volume_output.inset(7.f, 7.f),
                state.signal_path_open ? pal_.accent : (oh ? pal_.ink_primary : pal_.ink_secondary), 1.65f);
            add_hit(hits, layout.volume_output, Command::toggle_signal_path, 0, 94);
        }
        end_pop_anim(v_anim, v_xf);
    }

    if (state.signal_path_open) {
        struct SigRow { std::wstring text; Command cmd = Command::none; bool active = false; bool has_chev = false; };
        std::vector<SigRow> rows;
        std::wstring fmt = state.playback.spec.empty() ? L"PCM" : state.playback.spec;
        if (state.playback.channels > 0) {
            fmt += L"   " + std::to_wstring(state.playback.channels) + L"ch";
        }
        if (state.playback.bitrate > 0) {
            fmt += L"   " + std::to_wstring(state.playback.bitrate) + L" kbps";
        }
        rows.push_back({std::move(fmt), Command::none, true, false});
        if (state.playback.live_sample_rate > 0 && state.playback.sample_rate > 0 &&
            state.playback.live_sample_rate != state.playback.sample_rate) {
            auto fmt_rate = [](unsigned r) {
                wchar_t b[24]{};
                const unsigned t = (r + 50) / 100;
                if (t % 10 == 0) swprintf(b, 24, L"%u kHz", t / 10);
                else swprintf(b, 24, L"%u.%u kHz", t / 10, t % 10);
                return std::wstring(b);
            };
            rows.push_back({fmt_rate(state.playback.sample_rate) + L" → " + fmt_rate(state.playback.live_sample_rate), Command::none, true, false});
        }
        {
            const bool en = is_english_ui(state);
            const wchar_t* rg_modes[] = {
                ui_text(en, L"关闭", L"Off"),
                ui_text(en, L"曲目", L"Track"),
                ui_text(en, L"专辑", L"Album"),
                ui_text(en, L"按顺序", L"By Order"),
            };
            const unsigned mode = std::min(state.playback.replaygain_mode, 3u);
            std::wstring rg_line = std::wstring(L"ReplayGain  ") + rg_modes[mode];
            if (state.playback.has_replaygain && mode != 0) {
                wchar_t db_buf[32]{};
                swprintf(db_buf, 32, L"  %+.2f dB", state.playback.replaygain_db);
                rg_line += db_buf;
            }
            rows.push_back({std::move(rg_line), Command::cycle_replaygain, mode != 0, false});
        }
        {
            const std::wstring out_label = state.playback.output_device.empty()
                ? std::wstring(ui_text(state, L"音频输出设备", L"Audio Output")) : state.playback.output_device;
            rows.push_back({out_label, Command::amber_output, !state.playback.output_device.empty(), true});
        }
        const float pop_w = std::min(324.f, std::max(248.f, layout.width - 32.f));
        const float row_h = 32.f;
        const float pop_h = 20.f + static_cast<float>(rows.size()) * row_h;
        float pop_x = 16.f;
        float pop_y = 16.f;
        const float dock_top_vis = layout.width >= 760.f ? (layout.dock.y - 5.f) : layout.dock.y;
        const float max_pop_y = std::max(16.f, dock_top_vis - pop_h - 10.f);
        if (state.amber_focus_lyrics && !layout.stage_meta.empty()) {
            pop_x = std::clamp(layout.stage_meta.right() - pop_w, 16.f, std::max(16.f, layout.width - pop_w - 16.f));
            pop_y = layout.stage_meta.y + 62.f;
            if (pop_y > max_pop_y) pop_y = std::max(16.f, layout.stage_meta.y - pop_h - 8.f);
        } else {
            const float anchor_r = !layout.dock_volume.empty() ? layout.dock_volume.right() : (layout.dock.right() - 16.f);
            pop_x = std::clamp(anchor_r - pop_w + 16.f, 16.f, std::max(16.f, layout.width - pop_w - 16.f));
            pop_y = max_pop_y;
        }
        pop_y = std::clamp(pop_y, 16.f, max_pop_y);
        const Rect pop{pop_x, pop_y, pop_w, pop_h};
        D2D1_MATRIX_3X2_F s_xf{};
        const bool s_anim = begin_pop_anim(pop, sig_pop_p_, s_xf);
        GlassStyle gs;
        gs.tint = alpha_c(pal_.pop_tint, pal_.light ? .92f : .80f);
        gs.radius = ui_radius::md;
        gs.blur = 12.f;
        gs.refract_scale = 0.f;
        gs.heavy_pop = true;
        draw_liquid_glass(pop, gs, state, false);
        add_hit(hits, pop, Command::none, 0, 94);
        const Color acc = pal_.light ? pal_.accent : pal_.accent_bright;
        for (size_t i = 0; i < rows.size(); ++i) {
            const Rect r{pop.x + 8.f, pop.y + 10.f + static_cast<float>(i) * row_h, pop.w - 16.f, row_h - 2.f};
            const bool clickable = rows[i].cmd != Command::none;
            const bool hov = clickable && state.hover_command == rows[i].cmd;
            if (clickable) {
                if (hov) fill_rect(r, pal_.row_hover, ui_radius::sm);
                add_hit(hits, r, rows[i].cmd, 0, 96);
            }
            // Signal chain vertical connector hairline between consecutive stages
            if (i + 1 < rows.size()) {
                fill_rect({r.x + 9.5f, r.cy() + 5.f, 1.f, row_h - 10.f},
                    alpha_c(pal_.ink_primary, pal_.light ? .12f : .14f));
            }
            fill_circle(r.x + 10.f, r.cy(), 3.f, rows[i].active ? acc : alpha_c(pal_.ink_muted, .55f));
            const float right_pad = rows[i].has_chev ? 22.f : 8.f;
            draw_text(rows[i].text, {r.x + 22.f, r.y, std::max(40.f, r.w - 22.f - right_pad), r.h}, ui_type::sm,
                      (i == 0 || hov) ? pal_.ink_primary : pal_.ink_secondary, i == 0 ? 600 : 500);
            if (rows[i].has_chev) {
                draw_icon(Icon::chev_r, {r.right() - 18.f, r.cy() - 6.5f, 13.f, 13.f},
                    hov ? acc : alpha_c(pal_.ink_muted, .72f), 1.6f);
            }
        }
        end_pop_anim(s_anim, s_xf);
    }

    if (state.search_open && !layout.search_popup.empty()) {
        const bool en = is_english_ui(state);
        const Rect full{0.f, 0.f, layout.width, layout.height};
        const float sp = (snapshot_mode_ || reduced_motion_) ? 1.f : search_pop_p_;
        fill_rect(full, rgba(6, 7, 10, (pal_.light ? .16f : .40f) * sp));
        add_hit(hits, full, Command::close_search, 0, 96);

        const Rect pop = layout.search_popup;
        D2D1_MATRIX_3X2_F sr_xf{};
        const bool sr_anim = begin_pop_anim(pop, sp, sr_xf);
        GlassStyle gs;
        gs.tint = alpha_c(pal_.pop_tint, pal_.light ? .95f : .86f);
        gs.radius = 18.f;
        gs.blur = 16.f;
        gs.refract_scale = 0.f;
        gs.heavy_pop = true;
        draw_liquid_glass(pop, gs, state, false);
        add_hit(hits, pop, Command::none, 0, 97);

        const float input_cy = layout.search_input.cy();
        draw_icon(Icon::search, {pop.x + 17.f, input_cy - 9.f, 18.f, 18.f},
            state.search_query.empty() ? pal_.ink_muted : pal_.accent, 1.75f);

        // Drawn text serves as snapshot/headless fallback; live Win32 EDIT overlays layout.search_input cleanly
        if (state.search_query.empty()) {
            draw_text(ui_text(en, L"搜索", L"Search"), layout.search_input, 15.f,
                alpha_c(pal_.ink_muted, .78f), 400);
        } else {
            draw_text(state.search_query, layout.search_input, 15.f, pal_.ink_primary, 500);
        }

        if (!layout.search_clear.empty()) {
            const bool chov = state.hover_command == Command::search_clear;
            if (chov) fill_circle(layout.search_clear.cx(), layout.search_clear.cy(), 13.f, pal_.row_hover);
            draw_icon(Icon::close, layout.search_clear.inset(8.f, 8.f),
                chov ? pal_.ink_primary : pal_.ink_muted, 1.65f);
            add_hit(hits, layout.search_clear, Command::search_clear, 0, 99);
        }

        const float div_y = pop.y + 54.f;
        fill_rect({pop.x + 14.f, div_y, pop.w - 28.f, 1.f}, pal_.divider_subtle);

        const wchar_t* chip_labels[3] = {
            ui_text(en, L"全部", L"All"),
            L"Hi-Res",
            ui_text(en, L"最近", L"Recent"),
        };
        for (size_t ci = 0; ci < 3; ++ci) {
            const Rect cr = layout.search_filter_chips[ci];
            if (cr.empty()) continue;
            const bool active_c = state.search_filter == static_cast<int>(ci);
            const bool hov_c = state.hover_command == Command::search_filter && state.hover_index == ci;
            const float rad = cr.h * .5f;
            fill_rect(cr, active_c ? pal_.active_pill_bg : (hov_c ? pal_.row_hover : pal_.chip_bg), rad);
            if (active_c) stroke_rect(cr.inset(.5f, .5f), pal_.active_pill_border, rad, .9f);
            draw_text(chip_labels[ci], cr, 11.8f,
                active_c ? (pal_.light ? pal_.accent : pal_.accent_bright) : (hov_c ? pal_.ink_primary : pal_.ink_secondary),
                active_c ? 600 : 500, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
            add_hit(hits, cr, Command::search_filter, ci, 99);
        }

        const Rect rows = layout.search_rows;
        if (state.search_results.empty()) {
            draw_text(ui_text(en, L"无匹配结果", L"No matches"), rows, 13.5f,
                pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (!rows.empty()) {
            const float step = layout.search_step;
            const float max_s = compute_search_max_scroll(state, layout);
            const float scroll = std::clamp(state.search_scroll, 0.f, max_s);
            const bool has_sb = max_s > 1.f;
            const float row_w = rows.w - (has_sb ? 8.f : 0.f);
            ctx_->PushAxisAlignedClip(
                D2D1::RectF(rows.x, rows.y, rows.right(), rows.bottom()),
                D2D1_ANTIALIAS_MODE_ALIASED);
            const size_t first = static_cast<size_t>(std::max(0.f, std::floor(scroll / step)));
            const size_t last = std::min(state.search_results.size(),
                static_cast<size_t>(std::ceil((scroll + rows.h) / step)) + 1u);
            for (size_t i = first; i < last; ++i) {
                const auto& item = state.search_results[i];
                const float ry = rows.y + static_cast<float>(i) * step - scroll;
                const Rect row{rows.x, ry + 2.f, row_w, step - 4.f};
                const bool selected = static_cast<int>(i) == state.search_selected;
                const bool hovered = state.hover_command == Command::search_activate && state.hover_index == i;
                if (selected) {
                    fill_rect(row, pal_.active_pill_bg, 11.f);
                    stroke_rect(row.inset(.5f, .5f), pal_.active_pill_border, 11.f, .9f);
                } else if (hovered) {
                    fill_rect(row, pal_.row_hover, 11.f);
                }
                const Rect thumb{row.x + 10.f, row.cy() - 18.f, 36.f, 36.f};
                if (item.is_playlist) {
                    fill_rect(thumb, pal_.btn_tint, 8.f);
                    draw_icon(Icon::list, thumb.inset(9.f, 9.f),
                        selected ? pal_.accent : pal_.ink_secondary, 1.65f);
                } else {
                    if (auto* bmp = get_artwork_bitmap(item.album_key, true, artwork)) {
                        draw_rounded_bitmap(bmp, thumb, 7.f, 1.f, false);
                    } else {
                        draw_cover_placeholder(thumb, 7.f, false, item.album_key);
                    }
                    stroke_rect(thumb.inset(.5f, .5f), pal_.ring_hairline, 7.f, .8f);
                }
                const float tx = thumb.right() + 12.f;
                const float recent_w = item.is_recent ? (en ? 46.f : 38.f) : 0.f;
                const float tw = std::max(40.f, row.right() - tx - 34.f - (item.is_recent ? (recent_w + 8.f) : 0.f));
                if (item.subtitle.empty()) {
                    draw_text(item.title, {tx, row.y, tw, row.h}, 13.5f,
                        selected ? pal_.ink_primary : lerp_color(pal_.ink_secondary, pal_.ink_primary, .78f),
                        selected ? 600 : 500);
                } else {
                    draw_text(item.title, {tx, row.y + 7.f, tw, 19.f}, 13.5f,
                        selected ? pal_.ink_primary : lerp_color(pal_.ink_secondary, pal_.ink_primary, .78f),
                        selected ? 600 : 500);
                    draw_text(item.subtitle, {tx, row.y + 27.f, tw, 16.f}, 11.8f,
                        pal_.ink_muted, 400);
                }
                if (item.is_recent) {
                    const Rect rtag{row.right() - 32.f - recent_w, row.cy() - 9.f, recent_w, 18.f};
                    fill_rect(rtag, pal_.chip_bg, 9.f);
                    draw_text(ui_text(en, L"最近", L"Recent"), rtag, 10.5f, pal_.ink_muted, 500,
                        DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
                }
                const Icon trail = (!item.is_album && !item.is_playlist) ? Icon::play : Icon::chev_r;
                const float trail_a = (selected || hovered) ? .90f : .32f;
                draw_icon(trail, {row.right() - 25.f, row.cy() - 7.f, 14.f, 14.f},
                    alpha_c(selected ? pal_.accent : pal_.ink_secondary, trail_a), 1.65f);
                const float hx = std::max(row.x, rows.x);
                const float hy = std::max(row.y, rows.y);
                const float hr = std::min(row.right(), rows.right());
                const float hb = std::min(row.bottom(), rows.bottom());
                if (hr > hx && hb > hy) {
                    add_hit(hits, {hx, hy, hr - hx, hb - hy}, Command::search_activate, i, 99);
                }
            }
            ctx_->PopAxisAlignedClip();
            if (has_sb && !layout.search_scrollbar.empty()) {
                const Rect thumb = compute_scrollbar_thumb(layout.search_scrollbar, scroll, max_s, rows.h);
                if (!thumb.empty()) {
                    fill_rect(thumb, alpha_c(pal_.ink_muted, pal_.light ? .34f : .28f), thumb.w * .5f);
                }
            }
        }
        end_pop_anim(sr_anim, sr_xf);
    }

    if (state.cover_lightbox_open) {
        const float lp = (snapshot_mode_ || reduced_motion_) ? 1.f : lightbox_pop_p_;
        const Rect full{0.f, 0.f, layout.width, layout.height};
        fill_rect(full, rgba(6, 7, 10, (pal_.light ? .70f : .82f) * lp));
        add_hit(hits, full, Command::toggle_cover_lightbox, 0, 110);
        const std::wstring& base_key = !state.cover_lightbox_key.empty() ? state.cover_lightbox_key : state.playback.album_key;
        const std::wstring lookup_key = state.cover_lightbox_index > 0
            ? (L"__lightbox__" + base_key + L"#" + std::to_wstring(state.cover_lightbox_index))
            : base_key;
        const float pad = std::clamp(std::min(layout.width, layout.height) * .08f, 28.f, 72.f);
        const Rect slot{pad, pad, std::max(80.f, layout.width - pad * 2.f), std::max(80.f, layout.height - pad * 2.f)};
        float fw = std::min(slot.w, slot.h), fh = fw;
        get_fitted_cover_box(lookup_key, artwork, slot.w, slot.h, fw, fh);
        const Rect box{slot.cx() - fw * .5f, slot.cy() - fh * .5f, fw, fh};
        D2D1_MATRIX_3X2_F lb_xf{};
        const bool lb_anim = begin_pop_anim(box, lp, lb_xf);
        if (artwork) draw_hero_aura(lookup_key, artwork(lookup_key), box, 1.15f);
        draw_soft_shadow(box, ui_radius::lg, 48.f, 16.f, .60f);
        if (auto* bmp = get_artwork_bitmap(lookup_key, false, artwork)) {
            draw_rounded_bitmap(bmp, box, ui_radius::lg, 1.f, false);
        } else {
            draw_cover_placeholder(box, ui_radius::lg, false, base_key);
        }
        draw_sleeve_finish(box, ui_radius::lg);
        add_hit(hits, box, state.cover_lightbox_count > 1 ? Command::lightbox_next : Command::none, 0, 111);
        if (state.cover_lightbox_count > 1) {
            auto lb_nav = [&](Rect btn, Icon ic, Command cmd) {
                const bool hov = state.hover_command == cmd;
                fill_circle(btn.cx(), btn.cy(), btn.w * .5f, rgba(20, 20, 24, hov ? .78f : .56f));
                stroke_circle(btn.cx(), btn.cy(), btn.w * .5f - .5f, rgba(255, 255, 255, hov ? .34f : .18f), 1.f);
                draw_icon(ic, btn.inset(9.f, 9.f), rgba(255, 255, 255, .94f), 1.8f);
                add_hit(hits, btn, cmd, 0, 112);
            };
            lb_nav({18.f, layout.height * .5f - 19.f, 38.f, 38.f}, Icon::chev_l, Command::lightbox_prev);
            lb_nav({std::max(18.f, layout.width - 56.f), layout.height * .5f - 19.f, 38.f, 38.f}, Icon::chev_r, Command::lightbox_next);
            const float dot_d = 5.5f;
            const float act_w = 20.f;
            const float dot_gap = 8.f;
            const float total_w = static_cast<float>(state.cover_lightbox_count) * dot_d + (act_w - dot_d) +
                static_cast<float>(state.cover_lightbox_count - 1) * dot_gap;
            float dx = layout.width * .5f - total_w * .5f;
            const float dy = std::min(layout.height - 22.f, box.bottom() + 20.f);
            for (size_t di = 0; di < state.cover_lightbox_count; ++di) {
                const bool cur = di == state.cover_lightbox_index;
                const float dw = cur ? act_w : dot_d;
                fill_rect({dx, dy - dot_d * .5f, dw, dot_d},
                    cur ? pal_.accent_bright : rgba(255, 255, 255, .36f), dot_d * .5f);
                dx += dw + dot_gap;
            }
        }
        const Rect close_btn{std::max(16.f, layout.width - 52.f), 18.f, 34.f, 34.f};
        const bool chov = state.hover_command == Command::toggle_cover_lightbox;
        fill_circle(close_btn.cx(), close_btn.cy(), 17.f, rgba(20, 20, 24, chov ? .78f : .56f));
        stroke_circle(close_btn.cx(), close_btn.cy(), 16.5f, rgba(255, 255, 255, chov ? .34f : .18f), 1.f);
        draw_icon(Icon::close, close_btn.inset(9.f, 9.f), rgba(255, 255, 255, .94f), 1.8f);
        add_hit(hits, close_btn, Command::toggle_cover_lightbox, 0, 112);
        end_pop_anim(lb_anim, lb_xf);
    }
}

} // namespace amber
