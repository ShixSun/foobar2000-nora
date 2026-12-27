#include "renderer.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace amber {
namespace {
Color opacity(Color c, float a) { c.a = a; return c; }
D2D1_COLOR_F color(Color c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
float color_dist(Color a, Color b) {
    return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
}
} // namespace

void Renderer::draw_dashboard_instruments(
    const State& state, const AmberLayout& layout, const ArtworkLookup& artwork) {
    (void)artwork;
    if (layout.meter_panel.empty()) return;

    const Rect plot = layout.spectrum_plot;
    const Rect meter = layout.meter_face;
    const bool has_spec = !plot.empty();
    const bool has_vu = !meter.empty();

    auto& material = dashboard_materials_;
    const float scale = current_dpi_ / 96.f;
    auto snap = [scale](float v) { return std::round(v * scale) / scale; };
    const float pixel = 1.f / scale;

    // Swiss hi-fi architectural ink-to-accent filament palette
    const Color primary_tone = pal_.light
        ? lerp_oklab(pal_.ink_secondary, pal_.accent, .62f)
        : lerp_oklab(rgba(0xd0, 0xd4, 0xe0), pal_.accent_bright, .58f);
    const Color mid_tone = pal_.light
        ? lerp_oklab(pal_.ink_primary, pal_.accent, .52f)
        : lerp_oklab(rgba(0xe8, 0xea, 0xf2), pal_.accent_bright, .44f);
    const Color crown_tone = pal_.light
        ? lerp_oklab(pal_.ink_primary, pal_.accent, .36f)
        : lerp_oklab(rgba(0xf6, 0xf7, 0xfa), pal_.accent_bright, .24f);
    const Color hot_tone = pal_.light ? rgba(0xc8, 0x3e, 0x2e) : rgba(0xec, 0x62, 0x4c);

    const bool rebuild = !material.spectrum || !material.spectrum_refl ||
        !material.vu_fill || !material.vu_track || !material.spec_glow ||
        material.light != pal_.light ||
        color_dist(material.primary, primary_tone) > .003f ||
        color_dist(material.peak_col, crown_tone) > .003f;
    if (rebuild) {
        material = {};
        material.light = pal_.light;
        material.primary = primary_tone;
        material.peak_col = crown_tone;

        // Silky vertical liquid-light filament gradient (luminous crown -> velvety body -> completely feathered air base)
        const D2D1_GRADIENT_STOP fill_stops[] = {
            {0.f, color(opacity(crown_tone, pal_.light ? .72f : .86f))},
            {.30f, color(opacity(mid_tone, pal_.light ? .46f : .60f))},
            {.74f, color(opacity(primary_tone, pal_.light ? .18f : .24f))},
            {1.f, color(opacity(primary_tone, 0.f))}};
        ComPtr<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(fill_stops, 4, &coll)))
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}),
                coll.Get(), &material.spectrum);

        // Crisp bar-aligned darkroom glass floor reflection gradient
        const D2D1_GRADIENT_STOP refl_stops[] = {
            {0.f, color(opacity(mid_tone, pal_.light ? .08f : .12f))},
            {.46f, color(opacity(primary_tone, pal_.light ? .024f : .036f))},
            {1.f, color(opacity(primary_tone, 0.f))}};
        coll.Reset();
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(refl_stops, 3, &coll)))
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {0.f, 1.f}),
                coll.Get(), &material.spectrum_refl);

        // Whisper-soft stereo filament gradient fading gracefully from left ambient air into peak glow
        const D2D1_GRADIENT_STOP vu_stops[] = {
            {0.f, color(opacity(primary_tone, pal_.light ? .24f : .28f))},
            {.25f, color(opacity(primary_tone, pal_.light ? .66f : .70f))},
            {.75f, color(opacity(mid_tone, pal_.light ? .88f : .92f))},
            {.92f, color(opacity(crown_tone, pal_.light ? .94f : .98f))},
            {1.f, color(opacity(hot_tone, pal_.light ? .90f : .94f))}};
        coll.Reset();
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(vu_stops, 5, &coll)))
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}),
                coll.Get(), &material.vu_fill);

        // Horizontal feathered stereo track dissolving cleanly at both left and right ends
        const float trk_a = pal_.light ? .055f : .075f;
        const D2D1_GRADIENT_STOP trk_stops[] = {
            {0.00f, color(opacity(pal_.ink_primary, 0.f))},
            {0.10f, color(opacity(pal_.ink_primary, trk_a))},
            {0.88f, color(opacity(pal_.ink_primary, trk_a))},
            {1.00f, color(opacity(pal_.ink_primary, 0.f))}};
        coll.Reset();
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(trk_stops, 4, &coll)))
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {1.f, 0.f}),
                coll.Get(), &material.vu_track);

        // Feather-soft unclipped atmospheric bloom rising smoothly from spectrum without forming any bounding box
        const D2D1_GRADIENT_STOP glow_stops[] = {
            {0.f, color(opacity(primary_tone, pal_.light ? .075f : .145f))},
            {.38f, color(opacity(mid_tone, pal_.light ? .038f : .072f))},
            {.72f, color(opacity(primary_tone, pal_.light ? .012f : .024f))},
            {1.f, color(opacity(primary_tone, 0.f))}};
        coll.Reset();
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(glow_stops, 4, &coll)))
            ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f),
                coll.Get(), &material.spec_glow);
    }

    // -------------------------------------------------------------------------
    // 1. Sculpted Hi-Fi Capsule Spectrum Analyzer + Smooth Ballistic Peak Pills
    // -------------------------------------------------------------------------
    if (has_spec) {
        const float top_y = snap(plot.y + (has_vu ? std::clamp(plot.h * .08f, 6.f, 12.f) : 6.f));
        const float base_y = snap(plot.bottom() - (has_vu ? 8.f : 16.f));
        const float active_h = std::max(36.f, base_y - top_y);
        const float left_x = snap(plot.x);
        const float active_w = std::max(40.f, plot.w);

        const int bands = active_w >= 320.f ? 40 : (active_w >= 210.f ? 34 : 28);
        const float pitch = active_w / static_cast<float>(bands);
        const float bar_w = std::max(pixel * 1.9f, snap(std::clamp(pitch * .44f, 2.0f, 3.2f)));
        const float start_x = left_x + (pitch - bar_w) * .5f;
        const float bar_r = bar_w * .5f;
        const float cap_h = std::max(pixel * 1.8f, 2.0f);

        auto resample = [&](const std::array<float, AudioVisualState::band_count>& src, int b) {
            const float u = bands > 1 ? static_cast<float>(b) / static_cast<float>(bands - 1) : 0.f;
            const float pos = u * static_cast<float>(AudioVisualState::band_count - 1);
            const int i0 = std::clamp(static_cast<int>(std::floor(pos)), 0, static_cast<int>(AudioVisualState::band_count) - 1);
            const int i1 = std::min(i0 + 1, static_cast<int>(AudioVisualState::band_count) - 1);
            const float t = std::clamp(pos - static_cast<float>(i0), 0.f, 1.f);
            const float v0 = src[static_cast<size_t>(i0)];
            const float v1 = src[static_cast<size_t>(i1)];
            const float s0 = std::isfinite(v0) ? v0 : 0.f;
            const float s1 = std::isfinite(v1) ? v1 : 0.f;
            return std::clamp(s0 * (1.f - t) + s1 * t, 0.f, 1.f);
        };

        std::array<float, 64> raw_levels{};
        std::array<float, 64> levels{};
        std::array<float, 64> audio_peaks{};
        float avg_energy = 0.f;
        float energy_x_sum = 0.f;
        float energy_w_sum = 0.f;
        for (int b = 0; b < bands; ++b) {
            const float u = bands > 1 ? static_cast<float>(b) / static_cast<float>(bands - 1) : .5f;
            const float tilt = .94f + .16f * u;
            const float raw = resample(state.audio.spectrum, b);
            const float raw_pk = resample(state.audio.spectrum_peaks, b);
            const float v = std::pow(std::clamp(raw * tilt, 0.f, 1.f), 1.42f);
            const float pk = std::max(v, std::pow(std::clamp(raw_pk * tilt, 0.f, 1.f), 1.42f));
            raw_levels[static_cast<size_t>(b)] = v;
            audio_peaks[static_cast<size_t>(b)] = pk;
        }
        // Subtle 3-tap spatial smoothing + wide bell-shaped edge taper so the spectrum dissolves naturally into open air
        std::array<float, 64> edge_alphas{};
        for (int b = 0; b < bands; ++b) {
            const float prev_l = raw_levels[static_cast<size_t>(std::max(0, b - 1))];
            const float cur_l = raw_levels[static_cast<size_t>(b)];
            const float next_l = raw_levels[static_cast<size_t>(std::min(bands - 1, b + 1))];
            const float u = bands > 1 ? static_cast<float>(b) / static_cast<float>(bands - 1) : .5f;
            const float edge_dist = std::min(u, 1.f - u);
            const float edge_taper = edge_dist < .24f
                ? (.22f + .78f * std::sin((edge_dist / .24f) * 1.5707963f))
                : 1.f;
            const float edge_alpha = edge_dist < .22f
                ? (.26f + .74f * std::sin((edge_dist / .22f) * 1.5707963f))
                : 1.f;
            edge_alphas[static_cast<size_t>(b)] = edge_alpha;
            const float v = (prev_l * .15f + cur_l * .70f + next_l * .15f) * edge_taper;
            levels[static_cast<size_t>(b)] = v;
            audio_peaks[static_cast<size_t>(b)] = std::max(audio_peaks[static_cast<size_t>(b)] * edge_taper, v);
            avg_energy += v;
            const float bx_c = start_x + static_cast<float>(b) * pitch + bar_w * .5f;
            const float wt = v * v;
            energy_x_sum += bx_c * wt;
            energy_w_sum += wt;
        }
        avg_energy /= static_cast<float>(std::max(1, bands));

        // Unclipped organic rising spectral aura breathing smoothly upward into the lyrics air (zero rectangular clip edge!)
        if (material.spec_glow && (avg_energy > .001f || snapshot_mode_)) {
            const float glow_cx = energy_w_sum > 1e-4f
                ? std::clamp(energy_x_sum / energy_w_sum, left_x + active_w * .22f, left_x + active_w * .78f)
                : plot.cx();
            const float glow_cy = base_y - active_h * .36f;
            const float rx = active_w * .68f;
            const float ry = active_h * 1.15f;
            const float fade_in = snapshot_mode_ ? 1.f : std::clamp(avg_energy / .04f, 0.f, 1.f);
            material.spec_glow->SetCenter({glow_cx, glow_cy});
            material.spec_glow->SetRadiusX(rx);
            material.spec_glow->SetRadiusY(ry);
            material.spec_glow->SetOpacity(std::clamp((.48f + avg_energy * .72f) * fade_in, 0.f, 1.f));
            ctx_->FillEllipse(D2D1::Ellipse({glow_cx, glow_cy}, rx, ry), material.spec_glow.Get());
            material.spec_glow->SetOpacity(1.f);
        }

        const double dt = (spec_peak_time_ >= 0.0 && !snapshot_mode_)
            ? std::clamp(visual_time_ - spec_peak_time_, 0.0, 0.1)
            : 0.0;
        spec_peak_time_ = visual_time_;

        // Anchor vertical gradients across full spectrum dynamic range so louder bands visibly brighten
        if (material.spectrum) {
            material.spectrum->SetStartPoint({0.f, top_y});
            material.spectrum->SetEndPoint({0.f, base_y});
        }
        const float max_refl = has_vu ? 7.5f : 14.f;
        if (material.spectrum_refl) {
            material.spectrum_refl->SetStartPoint({0.f, base_y + pixel});
            material.spectrum_refl->SetEndPoint({0.f, base_y + pixel + max_refl});
        }

        const bool playing_active = state.playback.playing && !state.playback.paused;
        const bool paused_freeze = state.playback.playing && state.playback.paused;
        for (int b = 0; b < bands; ++b) {
            const float level = levels[static_cast<size_t>(b)];
            const float incoming_peak = audio_peaks[static_cast<size_t>(b)];
            float& peak = spec_peaks_[static_cast<size_t>(b)];
            float& hold = spec_hold_[static_cast<size_t>(b)];
            if (paused_freeze) {
                // Freeze pre-pause spectrum peaks cleanly in place
                if (!std::isfinite(peak)) peak = incoming_peak;
            } else if (snapshot_mode_ || reduced_motion_) {
                peak = incoming_peak;
                hold = 0.f;
            } else if (incoming_peak >= peak) {
                peak = incoming_peak;
                hold = .26f;
            } else if (hold > 0.f) {
                hold = std::max(0.f, hold - static_cast<float>(dt));
                if (peak > level + .004f) visual_animation_ = true;
            } else {
                peak = std::max(incoming_peak, peak - static_cast<float>(dt * .46));
                if (peak > level + .004f) visual_animation_ = true;
            }

            const float ea = edge_alphas[static_cast<size_t>(b)];
            const float bx = snap(start_x + static_cast<float>(b) * pitch);
            const float h = level > .004f ? std::max(3.f, level * active_h) : 0.f;
            if (h > 0.f) {
                const float by = snap(base_y - h);
                const float r = std::min(bar_r, h * .48f);
                if (material.spectrum) {
                    material.spectrum->SetOpacity(ea);
                    ctx_->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bar_w, base_y), r, r),
                        material.spectrum.Get());
                } else {
                    fill_rect({bx, by, bar_w, base_y - by}, opacity(primary_tone, ea), r);
                }
                // Soft inner filament sheen along the upper core of tall bars
                if (h >= 16.f && bar_w >= 2.2f) {
                    const float core_w = std::max(pixel, bar_w * .32f);
                    const float core_h = std::min(h * .44f, 26.f);
                    fill_rect({bx + (bar_w - core_w) * .5f, by + r * .7f, core_w, core_h},
                        opacity(pal_.light ? rgba(0xff, 0xff, 0xff) : crown_tone, (pal_.light ? .20f : .24f) * ea), core_w * .5f);
                }
                // Crisp bar-aligned darkroom glass-deck reflection (dark mode only)
                if (material.spectrum_refl && h >= 4.f && !pal_.light) {
                    material.spectrum_refl->SetOpacity(ea);
                    const float rh = std::min(max_refl, h * .18f);
                    ctx_->FillRectangle(D2D1::RectF(bx, base_y + pixel, bx + bar_w, base_y + pixel + rh),
                        material.spectrum_refl.Get());
                }
            }

            // Velvety floating spark peak-hold dot gliding smoothly above active columns (never a harsh ceiling dash)
            if (!std::isfinite(peak)) peak = 0.f;
            if (peak > .05f && (playing_active || paused_freeze || snapshot_mode_ || peak > level + .020f)) {
                const float bar_top = h > 0.f ? (base_y - h) : base_y;
                const float dot_h = std::max(pixel * 1.4f, 1.6f);
                const float max_py = std::max(top_y, bar_top - dot_h - 2.f);
                const float py = std::clamp(snap(base_y - peak * active_h - dot_h - 3.5f), top_y, max_py);
                if (py < base_y - 5.f) {
                    const float pk_a = std::clamp(.26f + peak * .34f, 0.f, .60f) * ea;
                    fill_rect({bx + .20f, py, std::max(1.4f, bar_w - .4f), dot_h}, opacity(crown_tone, pk_a), dot_h * .5f);
                }
            }
        }
        if (material.spectrum) material.spectrum->SetOpacity(1.f);
        if (material.spectrum_refl) material.spectrum_refl->SetOpacity(1.f);

        // Spectrum rises organically out of the glass card with zero dividing horizon bar
    }

    if (!has_vu) return;

    // -------------------------------------------------------------------------
    // 2. Crisp Mastering Stereo Level Bars (L / R) + Precision Peak Ticks
    // -------------------------------------------------------------------------
    auto to_vu = [&](float amplitude) {
        if (!std::isfinite(amplitude) || amplitude < .00001f) return 0.f;
        const float db = 20.f * std::log10(amplitude) - state.amber_options.vu_reference;
        return std::clamp((db + 30.f) / 33.f, 0.f, 1.f);
    };

    const float tgt_l = to_vu(state.audio.rms_left);
    const float tgt_r = to_vu(state.audio.rms_right);
    const float tgt_pl = to_vu(state.audio.peak_left);
    const float tgt_pr = to_vu(state.audio.peak_right);
    const double vdt = (vu_time_ >= 0.0 && !snapshot_mode_)
        ? std::clamp(visual_time_ - vu_time_, 0.0, 0.1)
        : 0.0;
    vu_time_ = visual_time_;

    const bool vu_paused_freeze = state.playback.playing && state.playback.paused;
    auto step_level = [&](float& cur, float tgt) {
        if (vu_paused_freeze) {
            if (!std::isfinite(cur)) cur = tgt;
            return;
        }
        if (!std::isfinite(cur) || snapshot_mode_ || reduced_motion_ || vdt <= 0.0) {
            cur = tgt;
            return;
        }
        const float rate = tgt > cur ? 24.f : 8.5f;
        cur += (tgt - cur) * (1.f - std::exp(-static_cast<float>(vdt) * rate));
        if (std::abs(tgt - cur) > .003f) visual_animation_ = true;
    };
    auto step_peak = [&](float& cur, float tgt) {
        if (vu_paused_freeze) {
            if (!std::isfinite(cur)) cur = tgt;
            return;
        }
        if (!std::isfinite(cur) || snapshot_mode_ || reduced_motion_ || tgt >= cur) {
            cur = tgt;
        } else {
            cur = std::max(tgt, cur - static_cast<float>(vdt * .34));
            if (cur > tgt + .004f) visual_animation_ = true;
        }
    };
    step_level(vu_needle_l_, tgt_l);
    step_level(vu_needle_r_, tgt_r);
    step_peak(vu_peak_l_, tgt_pl);
    step_peak(vu_peak_r_, tgt_pr);

    const float label_w = 14.f;
    const float bar_x = snap(meter.x + label_w);
    const float bar_w = std::max(36.f, meter.right() - bar_x - 4.f);
    const float bar_h = 2.0f;
    const float bar_r = bar_h * .5f;
    const float row_gap = 10.5f;
    const float y0 = snap(meter.y + std::max(2.f, (meter.h - (bar_h + row_gap)) * .5f));

    if (material.vu_fill) {
        material.vu_fill->SetStartPoint({bar_x, y0});
        material.vu_fill->SetEndPoint({bar_x + bar_w, y0});
    }
    if (material.vu_track) {
        material.vu_track->SetStartPoint({bar_x, y0});
        material.vu_track->SetEndPoint({bar_x + bar_w, y0});
    }
    const Color track_col = opacity(pal_.ink_primary, pal_.light ? .045f : .065f);

    const float levels[2] = {vu_needle_l_, vu_needle_r_};
    const float peaks[2] = {vu_peak_l_, vu_peak_r_};
    for (int ch = 0; ch < 2; ++ch) {
        const float ry = snap(y0 + static_cast<float>(ch) * row_gap);
        draw_text(ch == 0 ? L"L" : L"R", {meter.x, ry - 4.5f, 11.f, 11.f}, 8.5f,
            opacity(pal_.ink_secondary, pal_.light ? .48f : .52f), 500, DWRITE_TEXT_ALIGNMENT_LEADING, true, false);

        // Feathered stereo filament channel dissolving smoothly at both left and right ends
        if (material.vu_track) {
            ctx_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bar_x, ry, bar_x + bar_w, ry + bar_h), bar_r, bar_r),
                material.vu_track.Get());
        } else {
            fill_rect({bar_x, ry, bar_w, bar_h}, track_col, bar_r);
        }

        const float fill_w = std::clamp(levels[ch], 0.f, 1.f) * bar_w;
        if (fill_w > 1.f) {
            if (!pal_.light && fill_w > 6.f) {
                fill_rect({bar_x + fill_w - 6.f, ry - 1.2f, 8.f, bar_h + 2.4f},
                    opacity(primary_tone, .18f), 2.0f);
            }
            if (material.vu_fill) {
                ctx_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(bar_x, ry, bar_x + fill_w, ry + bar_h), bar_r, bar_r),
                    material.vu_fill.Get());
            } else {
                fill_rect({bar_x, ry, fill_w, bar_h}, primary_tone, bar_r);
            }
        }

        const float pk = std::clamp(peaks[ch], 0.f, 1.f);
        if (pk > .02f) {
            const float px = snap(bar_x + pk * (bar_w - 1.5f));
            const Color pk_c = pk >= .90f ? hot_tone : (pal_.light ? pal_.accent : rgba(0xf8, 0xf4, 0xe8));
            fill_rect({px, ry - .8f, 1.5f, bar_h + 1.6f}, opacity(pk_c, .78f), .75f);
        }
    }
}

} // namespace amber
