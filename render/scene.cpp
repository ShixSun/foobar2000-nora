#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace amber {
namespace {

constexpr Color alpha_c(Color c, float a) {
    return {c.r, c.g, c.b, a};
}

} // namespace

void Renderer::draw_coverflow(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    const int n = static_cast<int>(state.albums.size());
    if (n <= 0) {
        draw_text(ui_text(state, L"暂无唱片", L"No Albums"), {layout.stage_cx - 100.f, layout.main_stage.cy() - 28.f, 200.f, 22.f}, 14.f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!layout.empty_add_btn.empty()) {
            bool hov = state.hover_command == Command::browse_add_files;
            fill_rect(layout.empty_add_btn, hov ? pal_.btn_tint_hover : pal_.row_active, 18.f);
            stroke_rect(layout.empty_add_btn, pal_.ring_strong, 18.f, 1.f);
            draw_text(ui_text(state, L"添加音乐", L"Add Music"), layout.empty_add_btn, 13.f, pal_.ink_primary, 500, DWRITE_TEXT_ALIGNMENT_CENTER);
            add_hit(hits, layout.empty_add_btn, Command::browse_add_files, 0, 40);
        }
        return;
    }

    // Legacy gallery floor. The dashboard gives covers a clean backdrop.
    if (!state.amber_dashboard) {
        float horizon_y = layout.cf_center_card.bottom() - 2.f;
        Rect floor{layout.stage_left + layout.stage_width * 0.06f, horizon_y,
                   layout.stage_width * 0.88f, 78.f};
        if (!cf_floor_brush_ || !cf_horizon_brush_ || cf_floor_light_ != pal_.light) {
            cf_floor_brush_.Reset();
            cf_horizon_brush_.Reset();
            cf_floor_light_ = pal_.light;
            Color sheen_c = lerp_color(rgba(255, 255, 255), pal_.accent, .45f);
            D2D1_GRADIENT_STOP stops[] = {
                {0.f, D2D1::ColorF(sheen_c.r, sheen_c.g, sheen_c.b, pal_.light ? .075f : .11f)},
                {1.f, D2D1::ColorF(sheen_c.r, sheen_c.g, sheen_c.b, 0.f)},
            };
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &collection)))
                ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0, 0}, {0, 0}, 1.f, 1.f), collection.Get(), &cf_floor_brush_);
            D2D1_GRADIENT_STOP horizon[] = {
                {0.f, D2D1::ColorF(sheen_c.r, sheen_c.g, sheen_c.b, 0.f)},
                {.5f, D2D1::ColorF(sheen_c.r, sheen_c.g, sheen_c.b, pal_.light ? .09f : .13f)},
                {1.f, D2D1::ColorF(sheen_c.r, sheen_c.g, sheen_c.b, 0.f)},
            };
            collection.Reset();
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(horizon, 3, &collection)))
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {1, 1}), collection.Get(), &cf_horizon_brush_);

        }
        if (cf_floor_brush_) {
            cf_floor_brush_->SetCenter({floor.cx(), floor.y});
            cf_floor_brush_->SetRadiusX(floor.w * .46f);
            cf_floor_brush_->SetRadiusY(floor.h * .94f);
            ctx_->FillRectangle(D2D1::RectF(floor.x, floor.y, floor.right(), floor.bottom()), cf_floor_brush_.Get());
        }

        // Subtle horizontal specular reflection seam along the stage horizon
        float line_w = std::min(layout.stage_width * 0.72f, 760.f);
        if (cf_horizon_brush_) {
            cf_horizon_brush_->SetStartPoint({layout.stage_cx - line_w * .5f, horizon_y});
            cf_horizon_brush_->SetEndPoint({layout.stage_cx + line_w * .5f, horizon_y});
            ctx_->FillRectangle(D2D1::RectF(layout.stage_cx - line_w * 0.5f, horizon_y,
                                            layout.stage_cx + line_w * 0.5f, horizon_y + 1.f),
                                cf_horizon_brush_.Get());
        }
    }

    const bool wrap = n >= 3;
    struct DrawItem {
        int idx;
        CoverSlotTransform xf;
    };
    std::vector<DrawItem> order;
    if (n <= 18) {
        order.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            double delta = wrap ? wrap_delta(static_cast<double>(i) - state.cf.pos, n) : (static_cast<double>(i) - state.cf.pos);
            auto xf = compute_coverflow_slot(delta, n, state.cf.tilt_x, state.cf.tilt_y);
            if (xf.opacity > 0.02f) order.push_back({i, xf});
        }
    } else {
        int center_i = static_cast<int>(std::round(state.cf.pos));
        order.reserve(17);
        std::set<int> visited;
        for (int k = -8; k <= 8; ++k) {
            int i = wrap ? mod_int(center_i + k, n) : (center_i + k);
            if (i < 0 || i >= n) continue;
            if (visited.insert(i).second) {
                double delta = wrap ? wrap_delta(static_cast<double>(i) - state.cf.pos, n) : (static_cast<double>(i) - state.cf.pos);
                auto xf = compute_coverflow_slot(delta, n, state.cf.tilt_x, state.cf.tilt_y);
                if (xf.opacity > 0.02f) order.push_back({i, xf});
            }
        }
    }

    if (layout.cf_card_size <= 1.f || layout.stage_width <= 1.f) return;
    if (state.amber_dashboard) {
        // Keep the neighbouring sleeves complete, even beside an expanded track list.
        const float ratio = layout.cf_card_size / 372.f;
        const float flank_width = layout.cf_card_size * .57f;
        const float offset = std::clamp((layout.stage_width * .5f - flank_width * .5f - 12.f) / ratio, 96.f, 232.f);
        for (auto& item : order) {
            auto& xf = item.xf;
            const float distance = static_cast<float>(xf.abs_delta);
            const float sign = xf.delta < 0 ? -1.f : 1.f;
            const float approach = std::min(1.f, distance);
            xf.tx = sign * (approach * offset + std::max(0.f, distance - 1.f) * 120.f);
            xf.tz = 70.f - approach * 145.f;
            xf.scale = 1.f - approach * .34f;
            xf.rotate_y = -sign * approach * 32.f;
            xf.rotate_x = 0.f;
            xf.opacity *= std::clamp((1.6f - distance) / .6f, 0.f, 1.f);
            xf.shade_opacity = approach * .42f;
        }
        std::erase_if(order, [](const DrawItem& item) { return item.xf.opacity <= .01f; });
        ctx_->PushAxisAlignedClip(D2D1::RectF(layout.stage_left, 0.f,
            layout.stage_left + layout.stage_width, layout.cf_center_card.bottom() + 1.f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    // Back-to-front painter's order (largest abs_delta drawn first, center last)
    std::sort(order.begin(), order.end(), [](const DrawItem& a, const DrawItem& b) {
        return a.xf.abs_delta > b.xf.abs_delta;
    });

    const float card_s = layout.cf_card_size;
    const float raster_scale = card_s / kCoverFlowTextureSize;
    const float margin = kCoverFlowCardMargin;
    const float scale_ratio = card_s / 372.f;
    const float cx = layout.stage_cx;
    const float horizon_y = layout.cf_center_card.bottom();
    const float persp_depth = 780.f * (card_s / 328.f);

    for (const auto& item : order) {
        const auto& alb = state.albums[static_cast<size_t>(item.idx)];
        const auto& xf = item.xf;
        float raw_w = card_s, raw_h = card_s;
        ID2D1Bitmap1* card = get_coverflow_card(alb.key, artwork, &raw_w, &raw_h, !state.amber_dashboard);
        if (!card) continue;
        const float card_cx = margin + raw_w * 0.5f;
        const float card_cy = margin + raw_h * 0.5f;
        const float perspective_y = margin + raw_h * 0.44f;
        raw_w *= raster_scale;
        raw_h *= raster_scale;

        bool is_playing_alb = !state.playback.album_key.empty() && (alb.key == state.playback.album_key);
        if (!is_playing_alb && !state.playback.track_id.empty()) {
            for (const auto& t : alb.tracks) {
                if (t.id == state.playback.track_id) {
                    is_playing_alb = true;
                    break;
                }
            }
        }
        const float tx = xf.tx * scale_ratio;
        const float tz = xf.tz * scale_ratio;
        const bool center_hovered =
            xf.is_center &&
            ((state.hover_command == Command::coverflow_slot && state.hover_index == static_cast<size_t>(item.idx)) ||
             state.hover_command == Command::coverflow_quick_play);
        const float hover_lift = -2.f * hover_progress(Command::coverflow_slot, item.idx, center_hovered);

        // Effective projected scale from depth, bottom-aligned on horizon_y
        const float depth_scale = persp_depth / std::max(240.f * card_s / 328.f, persp_depth - tz);
        const float eff_scale = xf.scale * depth_scale;
        const float draw_w = raw_w * eff_scale;
        const float draw_h = raw_h * eff_scale;
        const float cos_ry = std::max(0.28f, std::cos(xf.rotate_y * 3.14159265f / 180.f));
        const float proj_w = draw_w * cos_ry;
        const float center_scale = persp_depth / (persp_depth - 70.f * scale_ratio);
        const float sleeve_lift = state.amber_dashboard ? (card_s * center_scale - draw_h) * .5f : 0.f;
        const float card_bottom = horizon_y - sleeve_lift + hover_lift;

        Rect proj_face{cx + tx - proj_w * 0.5f, card_bottom - draw_h, proj_w, draw_h};
        float cf_sh = pal_.light ? 0.30f : 0.72f;
        // Tight bottom stage-floor contact shadow only (no halo around cover perimeter or perspective wing corners)
        Rect contact{proj_face.x + proj_face.w * 0.09f, card_bottom - 1.f, proj_face.w * 0.82f, 5.f};
        draw_soft_shadow(contact, 2.5f, xf.is_center ? 9.f : 6.f, 1.5f,
                         (xf.is_center ? 0.38f : 0.22f) * xf.opacity * cf_sh);

        // Apply hardware D2D1 3D perspective transform (strictly shape-matched, zero flat rect overhang)
        if (persp_fx_) {
            persp_fx_->SetInput(0, card);
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_3DPERSPECTIVETRANSFORM_INTERPOLATION_MODE_ANISOTROPIC);
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_DEPTH, persp_depth / raster_scale);
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_PERSPECTIVE_ORIGIN,
                                D2D1::Vector2F(card_cx, perspective_y));
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION_ORIGIN,
                                D2D1::Vector3F(card_cx, card_cy, 0.f));
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_ROTATION, D2D1::Vector3F(xf.rotate_x, xf.rotate_y, 0.f));
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_LOCAL_OFFSET, D2D1::Vector3F(0.f, 0.f, 0.f));
            persp_fx_->SetValue(D2D1_3DPERSPECTIVETRANSFORM_PROP_GLOBAL_OFFSET, D2D1::Vector3F(0.f, 0.f, tz / raster_scale));

            D2D1_MATRIX_3X2_F prev;
            ctx_->GetTransform(&prev);
            auto m = D2D1::Matrix3x2F::Translation(-card_cx, -card_cy) *
                     D2D1::Matrix3x2F::Scale(xf.scale * raster_scale, xf.scale * raster_scale) *
                     D2D1::Matrix3x2F::Translation(cx + tx, card_bottom - draw_h * 0.5f) *
                     prev;
            ctx_->SetTransform(m);

            if (xf.opacity < 0.995f) {
                ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                      D2D1::Matrix3x2F::Identity(), xf.opacity),
                                nullptr);
            }
            if (!xf.is_center && xf.shade_opacity > 0.02f && color_fx_) {
                float dim = 1.f - (pal_.light ? 0.12f : 0.26f) * xf.shade_opacity;
                D2D1_MATRIX_5X4_F cm = D2D1::Matrix5x4F(
                    dim, 0.f, 0.f, 0.f,
                    0.f, dim, 0.f, 0.f,
                    0.f, 0.f, dim, 0.f,
                    0.f, 0.f, 0.f, 1.f,
                    0.f, 0.f, 0.f, 0.f);
                color_fx_->SetInputEffect(0, persp_fx_.Get());
                color_fx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, cm);
                ctx_->DrawImage(color_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
                color_fx_->SetInputEffect(0, nullptr);
            } else {
                ctx_->DrawImage(persp_fx_.Get(), D2D1_INTERPOLATION_MODE_LINEAR);
            }
            persp_fx_->SetInput(0, nullptr);

            if (xf.opacity < 0.995f) ctx_->PopLayer();
            ctx_->SetTransform(prev);
        }

        // Playing highlight: subtle frosted EQ pill badge in top-left without jarring outer border ring
        if (is_playing_alb && xf.opacity > 0.35f) {
            Rect eq_pill{proj_face.x + 12.f * eff_scale, proj_face.y + 12.f * eff_scale, 28.f, 22.f};
            fill_rect(eq_pill, pal_.light ? rgba(255, 255, 255, 0.86f * xf.opacity) : rgba(14, 14, 18, 0.72f * xf.opacity), 11.f);
            stroke_rect(eq_pill.inset(0.5f, 0.5f), alpha_c(pal_.ring_strong, 0.72f * xf.opacity), 11.f, 0.9f);
            draw_eq_bars(eq_pill.inset(7.f, 5.f), state.eq_phase, state.playback.playing && !state.playback.paused,
                         alpha_c(pal_.light ? pal_.accent : pal_.accent_bright, xf.opacity));
        }

        if (xf.opacity > 0.12f) {
            add_hit(hits, proj_face, Command::coverflow_slot, static_cast<size_t>(item.idx), xf.z_index);
        }

        // Center card quick play floating pill on hover
        if (center_hovered && !layout.cf_quick_play_btn.empty()) {
            Rect qp{proj_face.right() - 14.f - 40.f, proj_face.bottom() - 14.f - 40.f, 40.f, 40.f};
            bool qp_hov = state.hover_command == Command::coverflow_quick_play;
            bool is_this_playing = (alb.key == state.playback.album_key) && state.playback.playing && !state.playback.paused;
            draw_soft_shadow(qp, qp.w * 0.5f, 14.f, 4.f, 0.45f);
            fill_circle(qp.cx(), qp.cy(), qp.w * 0.5f, qp_hov ? pal_.accent : rgba(20, 21, 28, 0.78f));
            stroke_circle(qp.cx(), qp.cy(), qp.w * 0.5f - 0.5f, alpha_c(pal_.glass_rim_hi, 0.42f), 1.f);
            draw_icon(is_this_playing ? Icon::pause : Icon::play, qp.inset(qp.w * 0.28f, qp.h * 0.28f),
                      rgba(255, 255, 255), 1.6f);
            add_hit(hits, qp, Command::coverflow_quick_play, static_cast<size_t>(item.idx), 70);
        }
    }

    if (state.amber_dashboard) ctx_->PopAxisAlignedClip();
    // Flanking subtle prev/next CoverFlow stage navigation controls
    if (n >= 2 && !layout.cf_prev_btn.empty() && !layout.cf_next_btn.empty()) {
        auto draw_stage_nav = [&](Rect r, Icon ic, Command cmd) {
            bool hov = state.hover_command == cmd;
            fill_rect(r, hov ? pal_.btn_tint_hover : pal_.btn_tint, r.h * .5f);
            draw_icon(ic, r.inset(9.f, 9.f),
                      hov ? pal_.ink_primary : alpha_c(pal_.ink_secondary, 0.78f), 1.75f);
            add_hit(hits, r, cmd, 0, 48);
        };
        draw_stage_nav(layout.cf_prev_btn, Icon::chev_l, Command::coverflow_prev);
        draw_stage_nav(layout.cf_next_btn, Icon::chev_r, Command::coverflow_next);
    }

    // Focused album metadata footer below CoverFlow (title + artist + format-only pill + year)
    if (const Album* focused = state.focused_cf_album(); focused && !layout.cf_footer.empty()) {
        bool f_hov = state.hover_command == Command::coverflow_footer;
        if (f_hov) fill_rect(layout.cf_footer, pal_.row_hover, 14.f);

        const bool compact_footer = layout.cf_footer.h < 60.f;
        Rect title_r{layout.cf_footer.x, layout.cf_footer.y, layout.cf_footer.w, compact_footer ? 28.f : 34.f};
        draw_text(focused->title, title_r, compact_footer ? 22.f : 28.f, pal_.ink_primary, 600, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Extract format name only (e.g. "FLAC 16/44" -> "FLAC", "DSD 64" -> "DSD")
        std::wstring fmt_only;
        if (!focused->spec.empty()) {
            size_t sp = focused->spec.find(L' ');
            fmt_only = sp == std::wstring::npos ? focused->spec : focused->spec.substr(0, sp);
        } else if (!focused->tracks.empty() && !focused->tracks.front().codec.empty()) {
            fmt_only = focused->tracks.front().codec;
        }

        float art_w = std::min(layout.cf_footer.w * 0.56f, measure_text_width(focused->artist, 14.f, 400));
        float fmt_txt_w = fmt_only.empty() ? 0.f : measure_text_width(fmt_only, 11.5f, 500, true);
        float fmt_w = fmt_only.empty() ? 0.f : (fmt_txt_w + 16.f);
        float yr_w = focused->year.empty() ? 0.f : measure_text_width(focused->year, 13.f, 400, true);
        float total_w = art_w + (fmt_w > 0.f ? (10.f + fmt_w) : 0.f) + (yr_w > 0.f ? (10.f + yr_w) : 0.f);
        float sx = layout.cf_footer.cx() - total_w * 0.5f;
        float sy = layout.cf_footer.y + (compact_footer ? 28.f : 38.f);

        draw_text(focused->artist, {sx, sy, art_w + 6.f, 22.f}, 14.f, pal_.ink_secondary, 400);
        sx += art_w + 10.f;
        if (fmt_w > 0.f) {
            Rect chip{sx, sy + 1.f, fmt_w, 20.f};
            bool hr = is_hires_spec(focused->spec);
            Color chip_bg = hr ? pal_.hires_bg
                               : (pal_.light ? rgba(0x0f, 0x17, 0x2a, 0.06f) : rgba(255, 255, 255, 0.08f));
            Color chip_ring = hr ? pal_.hires_ring : pal_.ring_hairline;
            Color chip_ink = hr ? pal_.hires_ink : pal_.ink_secondary;
            fill_rect(chip, chip_bg, 10.f);
            stroke_rect(chip.inset(0.5f, 0.5f), chip_ring, 10.f, 0.85f);
            draw_text(fmt_only, chip, 11.5f, chip_ink, 500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
            sx += fmt_w + 10.f;
        }
        if (yr_w > 0.f) {
            draw_text(focused->year, {sx, sy, yr_w + 8.f, 22.f}, 13.f, pal_.ink_secondary, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }

        add_hit(hits, layout.cf_footer, Command::coverflow_footer, static_cast<size_t>(state.cf_visual_index()), 45);
    }

    // Minimal CoverFlow slot dots / progress indicator bar
    if (n >= 2 && !layout.cf_dots_bar.empty()) {
        int focus_idx = state.cf_visual_index();
        if (n <= 16) {
            const float dot_w = 5.f;
            const float active_w = 18.f;
            const float gap = 7.f;
            float total = static_cast<float>(n - 1) * (dot_w + gap) + active_w;
            float dx = layout.cf_dots_bar.cx() - total * 0.5f;
            float dy = layout.cf_dots_bar.cy() - 2.5f;
            for (int i = 0; i < n; ++i) {
                bool is_cur = (i == focus_idx);
                bool d_hov = state.hover_command == Command::coverflow_slot && state.hover_index == static_cast<size_t>(i);
                float w = is_cur ? active_w : dot_w;
                Rect pill{dx, dy, w, 5.f};
                fill_rect(pill, is_cur ? pal_.accent : (d_hov ? pal_.ink_secondary : alpha_c(pal_.ring_strong, 0.85f)), 2.5f);
                add_hit(hits, {dx - 3.f, layout.cf_dots_bar.y, w + 6.f, layout.cf_dots_bar.h}, Command::coverflow_slot, static_cast<size_t>(i), 46);
                dx += w + gap;
            }
        } else {
            const float track_w = std::min(168.f, layout.cf_dots_bar.w - 20.f);
            Rect track{layout.cf_dots_bar.cx() - track_w * 0.5f, layout.cf_dots_bar.cy() - 2.f, track_w, 4.f};
            fill_rect(track, alpha_c(pal_.ring_strong, 0.55f), 2.f);
            float frac = static_cast<float>(focus_idx) / static_cast<float>(std::max(1, n - 1));
            float thumb_w = std::max(24.f, track_w / static_cast<float>(n));
            Rect thumb{track.x + frac * (track_w - thumb_w), track.y, thumb_w, 4.f};
            fill_rect(thumb, pal_.accent, 2.f);
        }
    }
}

void Renderer::draw_album_wall(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    if (state.albums.empty()) {
        draw_text(ui_text(state, L"暂无唱片", L"No Albums"), {layout.stage_cx - 100.f, layout.main_stage.cy() - 28.f, 200.f, 22.f}, 14.f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!layout.empty_add_btn.empty()) {
            bool hov = state.hover_command == Command::browse_add_files;
            fill_rect(layout.empty_add_btn, hov ? pal_.btn_tint_hover : pal_.row_active, 18.f);
            stroke_rect(layout.empty_add_btn, pal_.ring_strong, 18.f, 1.f);
            draw_text(ui_text(state, L"添加音乐", L"Add Music"), layout.empty_add_btn, 13.f, pal_.ink_primary, 500, DWRITE_TEXT_ALIGNMENT_CENTER);
            add_hit(hits, layout.empty_add_btn, Command::browse_add_files, 0, 40);
        }
        return;
    }

    // Cover Wall compact sort bar at top-right of wall shell
    {
        const bool en = is_english_ui(state);
        const wchar_t* kSortNames[4] = {
            ui_text(en, L"标题", L"Title"),
            ui_text(en, L"艺人", L"Artist"),
            ui_text(en, L"年份", L"Year"),
            ui_text(en, L"随机", L"Shuffle"),
        };
        for (size_t si = 0; si < 4; ++si) {
            const Rect& br = layout.grid_sort_btns[si];
            if (br.empty()) continue;
            bool act = (state.active_sort_mode == static_cast<int>(si));
            bool hov = (state.hover_command == Command::sort_playlist && state.hover_index == si);
            if (act) {
                fill_rect(br, pal_.row_active, 15.f);
                stroke_rect(br.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.55f), 15.f, 1.f);
            } else if (hov) {
                fill_rect(br, pal_.btn_tint_hover, 15.f);
                stroke_rect(br.inset(0.5f, 0.5f), pal_.ring_hairline, 15.f, 0.9f);
            } else {
                fill_rect(br, pal_.light ? rgba(0x14, 0x1b, 0x2b, 0.045f) : rgba(255, 255, 255, 0.045f), 15.f);
                stroke_rect(br.inset(0.5f, 0.5f), pal_.ring_hairline, 15.f, 0.85f);
            }
            std::wstring label = kSortNames[si];
            if (act && si < 3) label += state.active_sort_desc ? L" ↓" : L" ↑";
            draw_text(label, br, 13.f, act ? pal_.ink_primary : (hov ? pal_.ink_primary : pal_.ink_secondary),
                      act ? 500 : 400, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
            add_hit(hits, br, Command::sort_playlist, si, 35);
        }
    }

    if (layout.grid_opacity < 0.999f) {
        ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::Matrix3x2F::Identity(), layout.grid_opacity), nullptr);
    }
    const size_t wall_hit_start = hits.size();
    const Rect wall_hit_clip{layout.grid_content.x - 16.f, layout.grid_content.y - 8.f,
        std::max(0.f, layout.main_stage.right() - (layout.grid_content.x - 16.f)),
        std::max(0.f, layout.main_stage.bottom() - (layout.grid_content.y - 8.f))};
    ctx_->PushAxisAlignedClip(
        D2D1::RectF(wall_hit_clip.x, wall_hit_clip.y, wall_hit_clip.right(), wall_hit_clip.bottom()),
        D2D1_ANTIALIAS_MODE_ALIASED);

    const float meta_h = 48.f;

    const auto [first, last] = visible_grid_range(state, layout);
    for (size_t i = first; i < last; ++i) {
        const Rect cell = grid_card_rect(state, layout, i);
        const float x = cell.x, y = cell.y, cw = cell.w;
        const float slot_h = cw * 0.80f;

        if (y + slot_h + meta_h < layout.grid_content.y - 20.f) continue;
        if (y > layout.main_stage.bottom() + 20.f) break;

        const auto& alb = state.albums[i];
        bool is_playing_alb = !state.playback.album_key.empty() && (alb.key == state.playback.album_key);
        if (!is_playing_alb && !state.playback.track_id.empty()) {
            for (const auto& t : alb.tracks) {
                if (t.id == state.playback.track_id) {
                    is_playing_alb = true;
                    break;
                }
            }
        }
        bool is_actively_playing = is_playing_alb && state.playback.playing && !state.playback.paused;
        bool hovered = (state.hovered_wall_album == static_cast<int>(i)) ||
                       (state.hover_command == Command::grid_quick_play && state.hover_index == i) ||
                       ((state.focus_command == Command::grid_card || state.focus_command == Command::grid_quick_play) && state.focus_index == i);
        float hover = hover_progress(Command::grid_card, i, hovered);

        float fit_w = cw, fit_h = slot_h;
        get_fitted_cover_box(alb.key, artwork, cw, slot_h, fit_w, fit_h);
        Rect cover{x + (cw - fit_w) * 0.5f, y + (slot_h - fit_h) - 4.f * hover, fit_w, fit_h};
        draw_wall_sleeve_shadow(cover, 14.f, hover);

        ID2D1Bitmap1* bmp = get_artwork_bitmap(alb.key, cw <= 240.f, artwork);
        if (bmp) {
            draw_rounded_bitmap(bmp, cover, 14.f, 1.f, false);
        } else {
            draw_cover_placeholder(cover, 14.f, false, alb.key);
        }
        draw_sleeve_finish(cover, 14.f);

        if (is_playing_alb) {
            stroke_rect(cover.inset(0.5f, 0.5f), hovered ? pal_.ring_strong : pal_.ring_hairline, 14.f, 1.f);
            Rect eq_pill{cover.x + 12.f, cover.y + 12.f, 28.f, 22.f};
            fill_rect(eq_pill, pal_.light ? rgba(255, 255, 255, 0.86f) : rgba(14, 14, 18, 0.72f), 11.f);
            stroke_rect(eq_pill.inset(0.5f, 0.5f), pal_.ring_strong, 11.f, 0.9f);
            draw_eq_bars(eq_pill.inset(7.f, 5.f), state.eq_phase, is_actively_playing, pal_.light ? pal_.accent : pal_.accent_bright);
        } else {
            stroke_rect(cover.inset(0.5f, 0.5f), hovered ? pal_.ring_strong : pal_.ring_hairline, 14.f, 1.f);
        }

        // Hover quick play/pause 38px circular FAB in bottom-right
        Rect fab{cover.right() - 12.f - 38.f, cover.bottom() - 12.f - 38.f, 38.f, 38.f};
        if (hovered) {
            bool fab_hov = (state.hover_command == Command::grid_quick_play && state.hover_index == i);
            draw_soft_shadow(fab, 19.f, 14.f, 5.f, 0.42f);
            fill_circle(fab.cx(), fab.cy(), 19.f, fab_hov ? pal_.accent : rgba(16, 15, 20, 0.72f));
            stroke_circle(fab.cx(), fab.cy(), 18.5f, alpha_c(pal_.accent_bright, 0.45f), 1.f);
            draw_icon(is_actively_playing ? Icon::pause : Icon::play, fab.inset(11.f, 11.f),
                      fab_hov ? pal_.play_ink : rgba(0xff, 0xff, 0xff), 1.6f);
            if (layout.grid_opacity > 0.5f) add_hit(hits, fab, Command::grid_quick_play, i, 26);
        }

        // Album title + artist & year below sleeve
        Rect t_r{x, y + slot_h + 10.f, cw, 20.f};
        Color title_col = is_playing_alb ? (pal_.light ? pal_.accent : pal_.accent_bright)
                                         : (hovered ? pal_.ink_primary : alpha_c(pal_.ink_primary, 0.90f));
        draw_text(alb.title, t_r, 14.5f, title_col, is_playing_alb ? 600 : 500);

        float art_w = std::min(cw - 46.f, measure_text_width(alb.artist, 12.5f, 400));
        Rect a_r{x, y + slot_h + 31.f, art_w + 4.f, 16.f};
        Color sub_c = hovered ? pal_.ink_secondary : pal_.ink_muted;
        draw_text(alb.artist, a_r, 12.5f, sub_c, 400);
        if (!alb.year.empty()) {
            Rect y_r{a_r.right() + 6.f, y + slot_h + 31.f, 42.f, 16.f};
            draw_text(alb.year, y_r, 12.5f, sub_c, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }

        Rect card_hit{x, y, cw, slot_h + meta_h};
        if (layout.grid_opacity > 0.5f) add_hit(hits, card_hit, Command::grid_card, i, 22);
    }

    ctx_->PopAxisAlignedClip();
    clip_hits(hits, wall_hit_start, wall_hit_clip);

    if (layout.grid_opacity < 0.999f) ctx_->PopLayer();
    float grid_max = compute_grid_max_scroll(state, layout);
    draw_scrollbar(layout.grid_scrollbar, state.grid_scroll, grid_max, layout.main_stage.h,
                   Command::scroll_grid, ScrollTarget::grid, state, hits, 35);
}

void Renderer::ensure_vinyl_resources(float radius, float pivot_x, float pivot_y) {
    if (radius <= 8.f) return;
    auto& v = vinyl_resources_;
    if (std::abs(v.radius - radius) < 0.01f && std::abs(v.pivot_x - pivot_x) < 0.01f && std::abs(v.pivot_y - pivot_y) < 0.01f &&
        v.rim && v.sheen && v.sheen_warm && v.disc_depth && v.pivot && v.disc && v.arm && v.grooves_bright && v.grooves_dim) return;
    v = {};
    v.radius = radius;
    v.pivot_x = pivot_x;
    v.pivot_y = pivot_y;
    const float disc_radius = radius - 5.2f;
    auto linear = [&](std::span<const D2D1_GRADIENT_STOP> stops, D2D1_POINT_2F from, D2D1_POINT_2F to,
                      ComPtr<ID2D1LinearGradientBrush>& brush) {
        ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), &collection))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(from, to), collection.Get(), &brush);
        }
    };
    const float arm_s = radius / 153.f;
    // Warm brushed champagne-titanium platter bezel
    D2D1_GRADIENT_STOP rim[] = {
        {0.f, D2D1::ColorF(0.84f, 0.82f, 0.79f, 1.f)},
        {0.18f, D2D1::ColorF(0.39f, 0.38f, 0.37f, 1.f)},
        {0.48f, D2D1::ColorF(0.13f, 0.13f, 0.14f, 1.f)},
        {0.80f, D2D1::ColorF(0.24f, 0.24f, 0.25f, 1.f)},
        {1.f, D2D1::ColorF(0.62f, 0.60f, 0.57f, 1.f)},
    };
    linear(rim, {0.f, 0.f}, {radius * 2.f, radius * 2.f}, v.rim);
    // Primary studio key anisotropic specular sweep across vinyl grooves
    D2D1_GRADIENT_STOP sheen[] = {
        {0.f, D2D1::ColorF(1.f, 0.98f, 0.94f, 0.f)},
        {0.31f, D2D1::ColorF(1.f, 0.98f, 0.94f, 0.022f)},
        {0.46f, D2D1::ColorF(0.98f, 0.98f, 1.f, 0.105f)},
        {0.50f, D2D1::ColorF(1.f, 0.99f, 0.96f, 0.145f)},
        {0.54f, D2D1::ColorF(0.98f, 0.98f, 1.f, 0.105f)},
        {0.69f, D2D1::ColorF(1.f, 0.98f, 0.94f, 0.022f)},
        {1.f, D2D1::ColorF(1.f, 0.98f, 0.94f, 0.f)},
    };
    linear(sheen, {radius - disc_radius, radius}, {radius + disc_radius, radius}, v.sheen);
    // Secondary crossed warm fill sheen for authentic bowtie LP luster
    D2D1_GRADIENT_STOP sheen_warm[] = {
        {0.f, D2D1::ColorF(1.f, 0.93f, 0.82f, 0.f)},
        {0.38f, D2D1::ColorF(1.f, 0.93f, 0.82f, 0.018f)},
        {0.50f, D2D1::ColorF(1.f, 0.94f, 0.85f, 0.068f)},
        {0.62f, D2D1::ColorF(1.f, 0.93f, 0.82f, 0.018f)},
        {1.f, D2D1::ColorF(1.f, 0.93f, 0.82f, 0.f)},
    };
    linear(sheen_warm, {radius - disc_radius, radius}, {radius + disc_radius, radius}, v.sheen_warm);
    // Subtle radial pressed-vinyl depth (satin outer lip -> deep grooved mid -> glossy inner run-out)
    {
        D2D1_GRADIENT_STOP dstops[] = {
            {0.f, D2D1::ColorF(0.06f, 0.06f, 0.07f, 1.f)},
            {0.42f, D2D1::ColorF(0.085f, 0.083f, 0.095f, 1.f)},
            {0.76f, D2D1::ColorF(0.048f, 0.048f, 0.056f, 1.f)},
            {0.96f, D2D1::ColorF(0.075f, 0.074f, 0.084f, 1.f)},
            {1.f, D2D1::ColorF(0.035f, 0.035f, 0.042f, 1.f)},
        };
        ComPtr<ID2D1GradientStopCollection> dcoll;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(dstops, 5, &dcoll))) {
            ctx_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties({radius, radius}, {0.f, 0.f}, disc_radius, disc_radius),
                dcoll.Get(), &v.disc_depth);
        }
    }
    D2D1_GRADIENT_STOP pivot[] = {
        {0.f, D2D1::ColorF(0xee / 255.f, 0xec / 255.f, 0xe8 / 255.f, 1.f)},
        {0.50f, D2D1::ColorF(0x98 / 255.f, 0x97 / 255.f, 0x99 / 255.f, 1.f)},
        {1.f, D2D1::ColorF(0x3a / 255.f, 0x3b / 255.f, 0x41 / 255.f, 1.f)},
    };
    ComPtr<ID2D1GradientStopCollection> collection;
    if (SUCCEEDED(ctx_->CreateGradientStopCollection(pivot, 3, &collection))) {
        ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({pivot_x - 6.f * arm_s, pivot_y - 6.f * arm_s}, {0.f, 0.f}, 25.f * arm_s, 25.f * arm_s),
                                       collection.Get(), &v.pivot);
    }
    factory_->CreateEllipseGeometry(D2D1::Ellipse({radius, radius}, disc_radius, disc_radius), &v.disc);
    factory_->CreatePathGeometry(&v.arm);
    ComPtr<ID2D1GeometrySink> sink;
    if (v.arm && SUCCEEDED(v.arm->Open(&sink))) {
        sink->BeginFigure({pivot_x, pivot_y - 11.f * arm_s}, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine({pivot_x, pivot_y + 118.f * arm_s});
        sink->AddBezier(D2D1::BezierSegment({pivot_x, pivot_y + 150.f * arm_s}, {pivot_x - 20.f * arm_s, pivot_y + 168.f * arm_s}, {pivot_x - 44.f * arm_s, pivot_y + 182.f * arm_s}));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
    }
    std::vector<ComPtr<ID2D1EllipseGeometry>> rings;
    std::vector<ID2D1Geometry*> bright, dim, bands;
    const float groove_start = std::max(36.f, radius * .445f);
    const float groove_end = disc_radius - 3.2f;
    const float band_span = std::max(1.f, groove_end - groove_start);
    const float sep_r[3] = {
        groove_start + band_span * .26f,
        groove_start + band_span * .56f,
        groove_start + band_span * .81f,
    };
    for (float r = groove_start; r < groove_end; r += 2.35f) {
        const bool in_band = std::abs(r - sep_r[0]) < 1.9f ||
                             std::abs(r - sep_r[1]) < 1.9f ||
                             std::abs(r - sep_r[2]) < 1.9f;
        if (in_band) continue;
        ComPtr<ID2D1EllipseGeometry> ring;
        if (SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse({radius, radius}, r, r), &ring))) {
            (static_cast<int>(std::lround(r * 10.f)) % 3 == 0 ? bright : dim).push_back(ring.Get());
            rings.push_back(std::move(ring));
        }
    }
    for (float sr : sep_r) {
        ComPtr<ID2D1EllipseGeometry> ring;
        if (SUCCEEDED(factory_->CreateEllipseGeometry(D2D1::Ellipse({radius, radius}, sr, sr), &ring))) {
            bands.push_back(ring.Get());
            rings.push_back(std::move(ring));
        }
    }
    if (!bright.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, bright.data(), static_cast<UINT32>(bright.size()), &v.grooves_bright);
    if (!dim.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, dim.data(), static_cast<UINT32>(dim.size()), &v.grooves_dim);
    if (!bands.empty()) factory_->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, bands.data(), static_cast<UINT32>(bands.size()), &v.track_bands);

    // 48 precision micro-machined strobe dots nestled around the chamfered outer platter bezel
    constexpr int kStrobeCount = 48;
    std::vector<ComPtr<ID2D1EllipseGeometry>> dot_geos;
    std::vector<ID2D1Geometry*> dot_ptrs;
    dot_geos.reserve(kStrobeCount);
    dot_ptrs.reserve(kStrobeCount);
    const float strobe_r = radius - 2.6f;
    const float dot_r = std::clamp(.78f * arm_s, .55f, 1.05f);
    for (int i = 0; i < kStrobeCount; ++i) {
        const float a = static_cast<float>(i) * (6.2831853f / static_cast<float>(kStrobeCount));
        ComPtr<ID2D1EllipseGeometry> dot;
        if (SUCCEEDED(factory_->CreateEllipseGeometry(
                D2D1::Ellipse({radius + std::cos(a) * strobe_r, radius + std::sin(a) * strobe_r}, dot_r, dot_r), &dot))) {
            dot_ptrs.push_back(dot.Get());
            dot_geos.push_back(std::move(dot));
        }
    }
    if (!dot_ptrs.empty()) {
        factory_->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, dot_ptrs.data(), static_cast<UINT32>(dot_ptrs.size()), &v.strobe_dots);
    }
    ++vinyl_resource_builds_;
}

void Renderer::draw_vinyl_turntable(const Album& album, const State& state, const Layout& layout, const ArtworkLookup& artwork, bool show_plinth, bool flush_mount) {
    D2D1_MATRIX_3X2_F scene_transform;
    ctx_->GetTransform(&scene_transform);
    ctx_->SetTransform(D2D1::Matrix3x2F::Translation(layout.detail_platter.x, layout.detail_platter.y) * scene_transform);
    const Rect pl{0.f, 0.f, layout.detail_platter.w, layout.detail_platter.h};
    const float cx = pl.cx();
    const float cy = pl.cy();
    const float r = pl.w * 0.5f;

    const float arm_s = r / 153.f;
    const Rect deck_local{
        layout.detail_deck.x - layout.detail_platter.x,
        layout.detail_deck.y - layout.detail_platter.y,
        layout.detail_deck.w,
        layout.detail_deck.h};
    const bool has_deck_surface = (show_plinth || flush_mount) && !layout.detail_deck.empty() && layout.detail_deck.w >= layout.detail_platter.w + 14.f;
    const bool has_plinth = show_plinth && !flush_mount && has_deck_surface;
    const float right_bay = std::max(0.f, deck_local.right() - (cx + r));
    const float pivot_cx = has_deck_surface && right_bay >= 36.f
        ? (cx + r + right_bay * .50f)
        : (cx + r + std::min(16.f * arm_s, std::max(8.f, right_bay * .52f)));
    const float pivot_cy = has_deck_surface
        ? (deck_local.y + std::clamp(deck_local.h * .19f, 20.f, 44.f))
        : (cy - r * .70f);
    ensure_vinyl_resources(r, pivot_cx, pivot_cy);
    const auto& resources = vinyl_resources_;

    // 0. Minimalist Braun / Beogram-inspired anodized turntable plinth chassis (or flush-mounted console deck)
    const bool track_in_album = (!state.playback.album_key.empty() && album.key == state.playback.album_key) ||
        (!state.playback.track_id.empty() && album.match_playback_track(state.playback.track_id).first_row != SIZE_MAX);
    const bool is_playing_this = state.playback.playing && !state.playback.paused && track_in_album;
    if (has_plinth) {
        const float pr = 18.f;
        const auto prr = D2D1::RoundedRect(
            D2D1::RectF(deck_local.x, deck_local.y, deck_local.right(), deck_local.bottom()), pr, pr);
        draw_soft_shadow(deck_local, pr, 28.f, 10.f, pal_.light ? .14f : .52f);
        draw_soft_shadow(deck_local.inset(2.f, 2.f), pr, 9.f, 3.f, pal_.light ? .08f : .30f);
        if (dashboard_surface_.plinth_fill) {
            dashboard_surface_.plinth_fill->SetStartPoint({deck_local.x, deck_local.y});
            dashboard_surface_.plinth_fill->SetEndPoint({deck_local.x, deck_local.bottom()});
            ctx_->FillRoundedRectangle(prr, dashboard_surface_.plinth_fill.Get());
        } else {
            fill_rect(deck_local, pal_.light ? rgba(0xf3, 0xf1, 0xec, .92f) : rgba(0x13, 0x13, 0x17, .94f), pr);
        }
        if (dashboard_surface_.sleeve_gloss) {
            dashboard_surface_.sleeve_gloss->SetStartPoint({deck_local.x, deck_local.y});
            dashboard_surface_.sleeve_gloss->SetEndPoint({deck_local.right(), deck_local.bottom()});
            dashboard_surface_.sleeve_gloss->SetOpacity(pal_.light ? .42f : .58f);
            ctx_->FillRoundedRectangle(prr, dashboard_surface_.sleeve_gloss.Get());
            dashboard_surface_.sleeve_gloss->SetOpacity(1.f);
        }
        fill_rect({deck_local.x + pr, deck_local.y + .75f, std::max(0.f, deck_local.w - pr * 2.f), 1.f},
            pal_.light ? rgba(0xff, 0xff, 0xff, .86f) : rgba(0xff, 0xfb, 0xf2, .16f));
        if (dashboard_surface_.plinth_rim) {
            dashboard_surface_.plinth_rim->SetStartPoint({deck_local.x, deck_local.y});
            dashboard_surface_.plinth_rim->SetEndPoint({deck_local.right(), deck_local.bottom()});
            const Rect rim = deck_local.inset(.5f, .5f);
            ctx_->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()), pr, pr),
                dashboard_surface_.plinth_rim.Get(), 1.f);
        } else {
            stroke_rect(deck_local.inset(.5f, .5f),
                pal_.light ? rgba(0x14, 0x18, 0x22, .10f) : rgba(0xff, 0xff, 0xff, .09f), pr, 1.f);
        }
    }
    if (has_deck_surface) {
        // Precision recessed platter well + subtle inner milled lip
        fill_circle(cx, cy, r + 4.5f, pal_.light ? rgba(0x18, 0x1a, 0x20, .095f) : rgba(0x04, 0x04, 0x06, .74f));
        stroke_circle(cx, cy, r + 4.5f, pal_.light ? rgba(0xff, 0xff, 0xff, .62f) : rgba(0xff, 0xff, 0xff, .08f), 1.f);
        // Integrated recessed playback progress arc nestled quietly inside the platter well rim (only when playback > 0)
        if (track_in_album && state.playback.duration > 0.0 && state.playback.elapsed > 0.25 && factory_) {
            const float prog = std::clamp(static_cast<float>(state.playback.elapsed / state.playback.duration), 0.008f, .998f);
            const float arc_r = r + 3.2f;
            constexpr float kPi = 3.14159265358979323846f;
            const float start_a = -kPi * .5f;
            const float end_a = start_a + prog * 2.f * kPi;
            const D2D1_POINT_2F p0{cx + arc_r * std::cos(start_a), cy + arc_r * std::sin(start_a)};
            const D2D1_POINT_2F p1{cx + arc_r * std::cos(end_a), cy + arc_r * std::sin(end_a)};
            ComPtr<ID2D1PathGeometry> arc_geo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(factory_->CreatePathGeometry(&arc_geo)) && SUCCEEDED(arc_geo->Open(&sink))) {
                sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(arc_r, arc_r), 0.f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    prog > .5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) {
                    const Color arc_c = pal_.light ? pal_.accent : pal_.accent_bright;
                    solid_->SetColor(D2D1::ColorF(arc_c.r, arc_c.g, arc_c.b, pal_.light ? .18f : .26f));
                    ctx_->DrawGeometry(arc_geo.Get(), solid_.Get(), 3.8f, round_stroke_.Get());
                    solid_->SetColor(D2D1::ColorF(arc_c.r, arc_c.g, arc_c.b, pal_.light ? .82f : .90f));
                    ctx_->DrawGeometry(arc_geo.Get(), solid_.Get(), 1.6f, round_stroke_.Get());
                }
            }
        }
        // Subtle tonearm rest post aligned directly beneath the parked S-arm shaft
        const float rest_x = pivot_cx + 3.f * arm_s;
        const float rest_y = pivot_cy + 102.f * arm_s;
        fill_circle(rest_x, rest_y, 3.2f * arm_s, pal_.light ? rgba(0x18, 0x1a, 0x20, .14f) : rgba(0x06, 0x06, 0x09, .75f));
        stroke_circle(rest_x, rest_y, 3.2f * arm_s, pal_.light ? rgba(0xff, 0xff, 0xff, .45f) : rgba(0xff, 0xfb, 0xf2, .14f), .8f);
        // Micro pilot LED on lower-right corner
        const float led_x = deck_local.right() - 10.f;
        const float led_y = deck_local.bottom() - 10.f;
        if (is_playing_this) {
            fill_circle(led_x, led_y, 6.2f, Color{pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, pal_.light ? .22f : .30f});
            fill_circle(led_x, led_y, 2.4f, pal_.light ? pal_.accent : pal_.accent_bright);
        } else {
            fill_circle(led_x, led_y, 2.2f, pal_.light ? rgba(0x18, 0x1a, 0x20, .18f) : rgba(0xff, 0xff, 0xff, .16f));
        }
        // Minimalist pitch / speed index micro-marks along bottom-left corner
        const float mk_x = deck_local.x + 6.f;
        const float mk_y = deck_local.bottom() - 10.f;
        fill_rect({mk_x, mk_y, 10.f, 1.5f}, pal_.light ? rgba(0x18, 0x1a, 0x20, .15f) : rgba(0xff, 0xff, 0xff, .13f), .75f);
        fill_rect({mk_x, mk_y + 3.5f, 6.f, 1.5f}, pal_.light ? rgba(0x18, 0x1a, 0x20, .09f) : rgba(0xff, 0xff, 0xff, .075f), .75f);
    }

    // 1. Platter dual-pass studio shadow, frameless machined collar & champagne-titanium rim base
    if (!has_deck_surface) {
        const float collar_r = r + 4.5f;
        const Rect collar_box{cx - collar_r, cy - collar_r, collar_r * 2.f, collar_r * 2.f};
        draw_soft_shadow(collar_box, collar_r, 32.f, 10.f, pal_.light ? .16f : .54f);
        draw_soft_shadow(collar_box.inset(2.f, 2.f), collar_r, 10.f, 3.f, pal_.light ? .08f : .30f);
        fill_circle(cx, cy, collar_r, pal_.light ? rgba(0xe8, 0xe4, 0xdc, .86f) : rgba(0x14, 0x14, 0x19, .86f));
        stroke_circle(cx, cy, collar_r - .5f,
            pal_.light ? rgba(0xff, 0xff, 0xff, .72f) : rgba(0xff, 0xfb, 0xf2, .15f), 1.f);
        if (track_in_album && state.playback.duration > 0.0 && state.playback.elapsed > 0.25 && factory_) {
            const float prog = std::clamp(static_cast<float>(state.playback.elapsed / state.playback.duration), 0.008f, .998f);
            const float arc_r = r + 3.0f;
            constexpr float kPi = 3.14159265358979323846f;
            const float start_a = -kPi * .5f;
            const float end_a = start_a + prog * 2.f * kPi;
            const D2D1_POINT_2F p0{cx + arc_r * std::cos(start_a), cy + arc_r * std::sin(start_a)};
            const D2D1_POINT_2F p1{cx + arc_r * std::cos(end_a), cy + arc_r * std::sin(end_a)};
            ComPtr<ID2D1PathGeometry> arc_geo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(factory_->CreatePathGeometry(&arc_geo)) && SUCCEEDED(arc_geo->Open(&sink))) {
                sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(arc_r, arc_r), 0.f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    prog > .5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) {
                    const Color arc_c = pal_.light ? pal_.accent : pal_.accent_bright;
                    solid_->SetColor(D2D1::ColorF(arc_c.r, arc_c.g, arc_c.b, pal_.light ? .18f : .26f));
                    ctx_->DrawGeometry(arc_geo.Get(), solid_.Get(), 3.6f, round_stroke_.Get());
                    solid_->SetColor(D2D1::ColorF(arc_c.r, arc_c.g, arc_c.b, pal_.light ? .84f : .92f));
                    ctx_->DrawGeometry(arc_geo.Get(), solid_.Get(), 1.6f, round_stroke_.Get());
                }
            }
        }
    } else {
        draw_soft_shadow(pl, r, 14.f, 4.f, pal_.light ? .14f : .46f);
    }
    if (resources.rim) ctx_->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), resources.rim.Get());
    stroke_circle(cx, cy, r - 0.5f, rgba(246, 243, 236, pal_.light ? 0.52f : 0.36f), 1.15f);
    if (resources.strobe_dots) {
        solid_->SetColor(D2D1::ColorF(1.f, 0.98f, 0.93f, pal_.light ? 0.28f : 0.22f));
        ctx_->FillGeometry(resources.strobe_dots.Get(), solid_.Get());
    }

    // 2. Vinyl disc body, lead-in bevel, track-band separators & concentric microgrooves
    const float disc_r = r - 5.2f;
    stroke_circle(cx, cy, disc_r + .6f, rgba(0x04, 0x04, 0x06, .78f), 1.4f);
    if (resources.disc_depth) ctx_->FillEllipse(D2D1::Ellipse({cx, cy}, disc_r, disc_r), resources.disc_depth.Get());
    else fill_circle(cx, cy, disc_r, rgba(0x0b, 0x0b, 0x0e));
    // Subtle outer lead-in chamfer catchlight
    stroke_circle(cx, cy, disc_r - 1.1f, rgba(255, 250, 240, 0.11f), .85f);
    solid_->SetColor(D2D1::ColorF(1.f, 0.99f, 0.96f, 0.068f));
    if (resources.grooves_bright) ctx_->DrawGeometry(resources.grooves_bright.Get(), solid_.Get(), 0.78f);
    solid_->SetColor(D2D1::ColorF(1.f, 0.99f, 0.96f, 0.026f));
    if (resources.grooves_dim) ctx_->DrawGeometry(resources.grooves_dim.Get(), solid_.Get(), 0.75f);
    // Glossy unmodulated track separator bands
    if (resources.track_bands) {
        solid_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.42f));
        ctx_->DrawGeometry(resources.track_bands.Get(), solid_.Get(), 2.2f);
        solid_->SetColor(D2D1::ColorF(1.f, 0.97f, 0.92f, 0.045f));
        ctx_->DrawGeometry(resources.track_bands.Get(), solid_.Get(), 0.7f);
    }

    // 3. Dual-axis anisotropic LP bowtie studio reflections across pressed vinyl grooves
    {
        D2D1_MATRIX_3X2_F prev;
        ctx_->GetTransform(&prev);
        ctx_->PushLayer(
            D2D1::LayerParameters(D2D1::RectF(cx - disc_r, cy - disc_r, cx + disc_r, cy + disc_r), resources.disc.Get()),
            nullptr);
        ctx_->SetTransform(D2D1::Matrix3x2F::Rotation(-34.f, D2D1::Point2F(cx, cy)) * prev);
        if (resources.sheen) ctx_->FillEllipse(D2D1::Ellipse({cx, cy}, disc_r, disc_r), resources.sheen.Get());
        ctx_->SetTransform(D2D1::Matrix3x2F::Rotation(56.f, D2D1::Point2F(cx, cy)) * prev);
        if (resources.sheen_warm) ctx_->FillEllipse(D2D1::Ellipse({cx, cy}, disc_r, disc_r), resources.sheen_warm.Get());
        ctx_->SetTransform(prev);
        ctx_->PopLayer();
    }

    // 4. Spinning proportional center album cover label + embossed pressing ring + machined spindle
    const float label_r = std::max(32.f, std::round(r * .37f));
    // Run-out groove delimiter ring just outside the paper label
    stroke_circle(cx, cy, label_r + 6.5f, rgba(255, 250, 240, 0.085f), .8f);
    Rect label{cx - label_r, cy - label_r, label_r * 2.f, label_r * 2.f};
    ID2D1Bitmap1* bmp = get_artwork_bitmap(album.key, false, artwork);
    if (bmp) {
        draw_circular_bitmap(bmp, label, state.vinyl_angle, 1.f);
    } else {
        fill_circle(cx, cy, label_r, rgba(0x28, 0x24, 0x2c));
    }
    // Delicate embossed pressing ring on the paper record label + crisp seated bezel
    stroke_circle(cx, cy, label_r * .64f, rgba(0x00, 0x00, 0x00, 0.16f), 1.f);
    stroke_circle(cx, cy, label_r * .64f - .8f, rgba(255, 255, 255, 0.08f), .75f);
    stroke_circle(cx, cy, label_r + 1.4f, rgba(0x08, 0x08, 0x0a), 2.8f);
    stroke_circle(cx, cy, label_r + 3.2f, rgba(255, 252, 245, 0.22f), .95f);

    // Center machined stainless spindle with subtle cast shadow and gleaming pinhead
    fill_circle(cx + 1.2f, cy + 1.8f, 8.2f, rgba(0x00, 0x00, 0x00, 0.44f));
    fill_circle(cx, cy, 7.6f, rgba(0x16, 0x15, 0x18));
    stroke_circle(cx, cy, 7.6f, rgba(255, 250, 240, 0.24f), .9f);
    fill_circle(cx, cy, 5.1f, rgba(0x88, 0x89, 0x8f));
    fill_circle(cx - .7f, cy - .7f, 3.6f, rgba(0xc8, 0xc7, 0xc4));
    fill_circle(cx - 1.4f, cy - 1.4f, 1.7f, rgba(0xf8, 0xf6, 0xf0));

    // 5. Brushed champagne-titanium tonearm gimbal assembly (base + counterweight + S-arm + headshell)
    const float piv_r = 21.5f * arm_s;
    draw_soft_shadow({pivot_cx - piv_r, pivot_cy - piv_r, piv_r * 2.f, piv_r * 2.f}, piv_r, 12.f, 4.5f, pal_.light ? .20f : .38f);
    if (resources.pivot) ctx_->FillEllipse(D2D1::Ellipse({pivot_cx, pivot_cy}, piv_r, piv_r), resources.pivot.Get());
    stroke_circle(pivot_cx, pivot_cy, piv_r - .5f, rgba(255, 252, 245, 0.40f), 1.f);
    stroke_circle(pivot_cx, pivot_cy, piv_r * .74f, rgba(0x0a, 0x0a, 0x0d, 0.45f), 1.2f);
    fill_circle(pivot_cx, pivot_cy, 11.2f * arm_s, rgba(0x15, 0x15, 0x19));
    stroke_circle(pivot_cx, pivot_cy, 11.2f * arm_s, rgba(255, 250, 240, 0.20f), .9f);
    fill_circle(pivot_cx - 1.2f * arm_s, pivot_cy - 1.2f * arm_s, 4.4f * arm_s, rgba(0xb4, 0xb2, 0xae));
    // Subtle anti-skate jewel / playing pilot LED on the gimbal collar
    if (!has_plinth && is_playing_this) {
        fill_circle(pivot_cx + 15.f * arm_s, pivot_cy + 3.f * arm_s, 5.2f * arm_s,
            Color{pal_.accent_bright.r, pal_.accent_bright.g, pal_.accent_bright.b, pal_.light ? .24f : .34f});
        fill_circle(pivot_cx + 15.f * arm_s, pivot_cy + 3.f * arm_s, 2.3f * arm_s,
            pal_.light ? pal_.accent : pal_.accent_bright);
    } else {
        fill_circle(pivot_cx + 15.f * arm_s, pivot_cy + 3.f * arm_s, 2.0f * arm_s, pal_.accent);
    }

    // Rotated tonearm (15deg playing, -4deg paused or non-playing album)
    D2D1_MATRIX_3X2_F prev;
    ctx_->GetTransform(&prev);
    ctx_->SetTransform(D2D1::Matrix3x2F::Rotation(state.tonearm_angle, D2D1::Point2F(pivot_cx, pivot_cy)) * prev);

    const auto& arm_geo = resources.arm;

    // Soft cast tonearm shadow projected onto vinyl grooves
    {
        D2D1_MATRIX_3X2_F cur;
        ctx_->GetTransform(&cur);
        ctx_->SetTransform(D2D1::Matrix3x2F::Translation(2.f, 6.f) * cur);
        solid_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, pal_.light ? 0.22f : 0.34f));
        if (arm_geo) ctx_->DrawGeometry(arm_geo.Get(), solid_.Get(), 6.8f * arm_s, round_stroke_.Get());
        ctx_->SetTransform(cur);
    }

    // Machined counterweight cylinder with calibrated tracking-force micro-grooves
    const Rect cw{pivot_cx - 5.8f * arm_s, pivot_cy - 19.f * arm_s, 11.6f * arm_s, 21.f * arm_s};
    fill_rect(cw, rgba(0x7c, 0x7d, 0x84), 3.6f * arm_s);
    fill_rect({cw.x + 1.5f * arm_s, cw.y + 1.f * arm_s, cw.w * .38f, cw.h - 2.f * arm_s}, rgba(0xdd, 0xdb, 0xd6, 0.45f), 2.f * arm_s);
    fill_rect({cw.x + 1.f * arm_s, cw.y + 6.5f * arm_s, cw.w - 2.f * arm_s, 1.1f * arm_s}, rgba(0x1c, 0x1b, 0x20, 0.65f));
    fill_rect({cw.x + 1.f * arm_s, cw.y + 11.5f * arm_s, cw.w - 2.f * arm_s, 1.1f * arm_s}, rgba(0x1c, 0x1b, 0x20, 0.65f));
    stroke_rect(cw.inset(.4f, .4f), rgba(255, 252, 245, 0.28f), 3.6f * arm_s, .8f);

    // 3-pass tubular brushed-titanium S-tonearm (dark underside -> titanium core -> specular top filament)
    if (arm_geo) {
        solid_->SetColor(D2D1::ColorF(0x52 / 255.f, 0x54 / 255.f, 0x5c / 255.f, 1.f));
        ctx_->DrawGeometry(arm_geo.Get(), solid_.Get(), 5.4f * arm_s, round_stroke_.Get());
        solid_->SetColor(D2D1::ColorF(0xbd / 255.f, 0xbd / 255.f, 0xc2 / 255.f, 1.f));
        ctx_->DrawGeometry(arm_geo.Get(), solid_.Get(), 3.6f * arm_s, round_stroke_.Get());
        solid_->SetColor(D2D1::ColorF(1.f, 0.99f, 0.96f, 0.56f));
        ctx_->DrawGeometry(arm_geo.Get(), solid_.Get(), 1.05f * arm_s, round_stroke_.Get());
    }

    // Sculpted angled headshell, locking collar, ergonomic finger-lift & cartridge jewel
    {
        const float hx = pivot_cx - 50.f * arm_s;
        const float hy = pivot_cy + 182.f * arm_s;
        D2D1_MATRIX_3X2_F cur;
        ctx_->GetTransform(&cur);
        ctx_->SetTransform(D2D1::Matrix3x2F::Rotation(28.f, D2D1::Point2F(hx, hy)) * cur);
        // Headshell cast shadow
        fill_rect({hx - 7.f * arm_s, hy - 2.f * arm_s, 23.f * arm_s, 12.f * arm_s}, rgba(0x00, 0x00, 0x00, 0.28f), 3.f * arm_s);
        // Integral ergonomic curved finger-lift tab anchored cleanly into the headshell flank
        draw_line(hx + 3.f * arm_s, hy + 5.5f * arm_s, hx + 9.5f * arm_s, hy + 9.5f * arm_s, rgba(0x00, 0x00, 0x00, 0.28f), 2.2f * arm_s);
        draw_line(hx + 3.f * arm_s, hy + 4.5f * arm_s, hx + 9.5f * arm_s, hy + 8.5f * arm_s, rgba(0xc8, 0xc6, 0xc2, 0.94f), 1.65f * arm_s);
        // Locking bayonet collar
        fill_rect({hx + 10.f * arm_s, hy - 3.6f * arm_s, 5.f * arm_s, 9.2f * arm_s}, rgba(0x6e, 0x70, 0x78), 1.5f * arm_s);
        // Brushed headshell body + specular ridge
        const Rect hs{hx - 8.f * arm_s, hy - 5.2f * arm_s, 21.f * arm_s, 12.4f * arm_s};
        fill_rect(hs, rgba(0xb8, 0xb8, 0xbe), 3.2f * arm_s);
        fill_rect({hs.x + 2.f * arm_s, hs.y + 1.2f * arm_s, hs.w - 4.f * arm_s, 2.6f * arm_s}, rgba(255, 253, 248, 0.36f), 1.3f * arm_s);
        stroke_rect(hs.inset(.4f, .4f), rgba(255, 255, 255, 0.30f), 3.2f * arm_s, .75f);
        // Matte phono cartridge body + warm amber stylus jewel
        fill_rect({hx - 12.5f * arm_s, hy - 2.6f * arm_s, 7.5f * arm_s, 7.2f * arm_s}, rgba(0x16, 0x15, 0x18), 1.5f * arm_s);
        fill_circle(hx - 10.8f * arm_s, hy + 1.f * arm_s, 3.2f * arm_s, {pal_.accent.r, pal_.accent.g, pal_.accent.b, 0.28f});
        fill_circle(hx - 10.8f * arm_s, hy + 1.f * arm_s, 1.85f * arm_s, pal_.accent_bright);
        ctx_->SetTransform(cur);
    }

    ctx_->SetTransform(scene_transform);
}

void Renderer::draw_album_detail(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    const Album* alb = state.detail_album();
    if (!alb) return;

    const bool is_same_alb = (!state.playback.album_key.empty() && alb->key == state.playback.album_key) ||
        (!state.playback.track_id.empty() && alb->match_playback_track(state.playback.track_id).first_row != SIZE_MAX);
    const bool is_playing_this = is_same_alb && state.playback.playing && !state.playback.paused;

    // Left column: Single physical artifact focus (Vinyl Turntable <-> Original Sleeve)
    if (!layout.detail_compact) {
        if (state.sleeve_progress < 0.99f) {
            if (state.sleeve_progress > 0.01f) {
                ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                      D2D1::Matrix3x2F::Identity(), 1.f - state.sleeve_progress),
                                nullptr);
            }
            draw_vinyl_turntable(*alb, state, layout, artwork);
            if (state.sleeve_progress > 0.01f) ctx_->PopLayer();
            if (state.artifact_mode == ArtifactMode::vinyl) {
                add_hit(hits, layout.detail_deck, Command::turntable_toggle, 0, 25);
            }
        }

        if (state.sleeve_progress > 0.01f) {
            ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                  D2D1::Matrix3x2F::Identity(), state.sleeve_progress),
                            nullptr);
            float fit_w = layout.detail_sleeve.w, fit_h = layout.detail_sleeve.h;
            get_fitted_cover_box(alb->key, artwork, layout.detail_sleeve.w, layout.detail_sleeve.h, fit_w, fit_h);
            Rect sleeve_r{
                layout.detail_sleeve.cx() - fit_w * 0.5f,
                layout.detail_sleeve.cy() - fit_h * 0.5f,
                fit_w,
                fit_h,
            };
            draw_soft_shadow(sleeve_r, 20.f, 38.f, 18.f, pal_.light ? 0.24f : 0.58f);
            ID2D1Bitmap1* bmp = get_artwork_bitmap(alb->key, false, artwork);
            if (bmp) draw_rounded_bitmap(bmp, sleeve_r, 20.f, 1.f, false);
            else draw_cover_placeholder(sleeve_r, 20.f, false, alb->key);
            draw_sleeve_finish(sleeve_r, 20.f);
            ctx_->PopLayer();
            if (state.artifact_mode == ArtifactMode::sleeve) {
                add_hit(hits, sleeve_r, Command::detail_lyrics, 0, 25);
            }
        }

        // Segmented capsule switcher: 黑胶唱盘 | 原版封套
        fill_rect(layout.detail_mode_bar, pal_.row_hover, 16.f);
        stroke_rect(layout.detail_mode_bar.inset(0.5f, 0.5f), pal_.ring_hairline, 16.f, 1.f);

        bool v_act = state.artifact_mode == ArtifactMode::vinyl;
        if (v_act) {
            fill_rect(layout.detail_mode_vinyl, pal_.row_active, 13.f);
            stroke_rect(layout.detail_mode_vinyl.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.42f), 13.f, 0.9f);
        }
        draw_text(ui_text(state, L"黑胶唱盘", L"Vinyl"), layout.detail_mode_vinyl, 12.f, v_act ? pal_.ink_primary : pal_.ink_muted,
                  v_act ? 500 : 400, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
        add_hit(hits, layout.detail_mode_vinyl, Command::artifact_vinyl, 0, 28);

        bool s_act = state.artifact_mode == ArtifactMode::sleeve;
        if (s_act) {
            fill_rect(layout.detail_mode_sleeve, pal_.row_active, 13.f);
            stroke_rect(layout.detail_mode_sleeve.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.42f), 13.f, 0.9f);
        }
        draw_text(ui_text(state, L"原版封套", L"Sleeve"), layout.detail_mode_sleeve, 12.f, s_act ? pal_.ink_primary : pal_.ink_muted,
                  s_act ? 500 : 400, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
        add_hit(hits, layout.detail_mode_sleeve, Command::artifact_sleeve, 0, 28);
    }

    // Two-line title and stable actions above the density-aware tracklist.
    {
        float mx = layout.detail_head.x;
        float my = layout.detail_head.y;

        if (!alb->spec.empty()) {
            float sw = std::min(measure_text_width(alb->spec, 12.f, 500, true) + 20.f, layout.detail_head.w * .48f);
            Rect chip{mx, my, sw, 22.f};
            bool hr = is_hires_spec(alb->spec);
            fill_rect(chip, hr ? pal_.hires_bg : pal_.accent_soft, 11.f);
            if (hr) stroke_rect(chip.inset(0.5f, 0.5f), pal_.hires_ring, 11.f, 0.85f);
            draw_text(alb->spec, chip.inset(8.f, 0.f), 12.f, hr ? pal_.hires_ink : pal_.accent, 500, DWRITE_TEXT_ALIGNMENT_CENTER, true);
            mx += sw + 10.f;
        }
        if (!alb->year.empty()) {
            float yw = std::min(measure_text_width(alb->year, 12.5f, 400, true) + 4.f, std::max(0.f, layout.detail_head.right() - mx));
            draw_text(alb->year, {mx, my, yw, 22.f}, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            mx += yw + 10.f;
        }
        std::wstring total_meta = format_tracks_short(alb->tracks.size(), is_english_ui(state)) + L"  " + format_time(alb->total_duration);
        draw_text(total_meta, {mx, my, std::max(0.f, layout.detail_head.right() - mx), 22.f}, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);

        if (!detail_title_layout_ || detail_title_text_ != alb->title ||
            std::abs(detail_title_size_ - layout.detail_title_size) > 0.05f) {
            detail_title_layout_.Reset();
            detail_title_text_ = alb->title;
            detail_title_size_ = layout.detail_title_size;
            ComPtr<IDWriteTextFormat> fmt;
            if (SUCCEEDED(dwrite_->CreateTextFormat(sans_family_.c_str(), nullptr,
                    DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    layout.detail_title_size, L"zh-CN", &fmt))) {
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, layout.detail_title_size * 1.2f, layout.detail_title_size * .96f);
                ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis))) {
                    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    fmt->SetTrimming(&trimming, ellipsis.Get());
                }
                if (SUCCEEDED(dwrite_->CreateTextLayout(alb->title.data(), static_cast<UINT32>(alb->title.size()),
                        fmt.Get(), std::max(1.f, layout.detail_title.w), std::max(1.f, layout.detail_title.h),
                        &detail_title_layout_))) {
                    ++text_layout_builds_;
                }
            }
        }
        if (detail_title_layout_) {
            detail_title_layout_->SetMaxWidth(std::max(1.f, layout.detail_title.w));
            detail_title_layout_->SetMaxHeight(std::max(1.f, layout.detail_title.h));
            solid_->SetColor(D2D1::ColorF(pal_.ink_primary.r, pal_.ink_primary.g, pal_.ink_primary.b, pal_.ink_primary.a));
            ctx_->DrawTextLayout(D2D1::Point2F(layout.detail_title.x, layout.detail_title.y), detail_title_layout_.Get(), solid_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Artist + Action buttons row
        draw_text(alb->artist, layout.detail_artist, layout.detail_short ? 13.f : 16.5f, pal_.ink_secondary, 400);

        // Primary CTA: 播放 / 暂停 / 继续
        {
            bool hov = state.hover_command == Command::detail_play;
            draw_soft_shadow(layout.detail_play_btn, 18.f, 12.f, 3.f, pal_.light ? 0.12f : 0.24f);
            fill_rect(layout.detail_play_btn, hov ? pal_.play_bg_top : pal_.play_bg_bot, 18.f);
            draw_icon(is_playing_this ? Icon::pause : Icon::play,
                      {layout.detail_play_btn.x + 17.f, layout.detail_play_btn.cy() - 7.5f, 15.f, 15.f},
                      pal_.play_ink, 1.6f);
            const bool en = is_english_ui(state);
            std::wstring lbl = is_same_alb
                ? (is_playing_this ? ui_text(en, L"暂停", L"Pause") : ui_text(en, L"继续", L"Resume"))
                : ui_text(en, L"播放", L"Play");
            draw_text(lbl, {layout.detail_play_btn.x + 36.f, layout.detail_play_btn.y, 44.f, layout.detail_play_btn.h},
                      13.5f, pal_.play_ink, 500, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
            add_hit(hits, layout.detail_play_btn, Command::detail_play, 0, 28);
        }

        // Glass pill: 随机
        {
            bool hov = state.hover_command == Command::detail_shuffle;
            GlassStyle gs;
            gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
            gs.pill = true;
            gs.blur = 4.f;
            draw_liquid_glass(layout.detail_shuffle_btn, gs, state, false);
            draw_icon(Icon::shuffle, {layout.detail_shuffle_btn.x + 14.f, layout.detail_shuffle_btn.cy() - 7.5f, 15.f, 15.f},
                      hov ? pal_.ink_primary : pal_.ink_secondary, 1.65f);
            draw_text(ui_text(state, L"随机", L"Shuffle"), {layout.detail_shuffle_btn.x + 34.f, layout.detail_shuffle_btn.y, 48.f, layout.detail_shuffle_btn.h},
                      13.5f, hov ? pal_.ink_primary : pal_.ink_secondary, 400, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
            add_hit(hits, layout.detail_shuffle_btn, Command::detail_shuffle, 0, 28);
        }

        // Glass circle: 加入队列
        if (!layout.detail_enqueue_btn.empty()) {
            bool hov = state.hover_command == Command::detail_enqueue;
            GlassStyle gs;
            gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
            gs.pill = true;
            gs.blur = 4.f;
            draw_liquid_glass(layout.detail_enqueue_btn, gs, state, false);
            draw_icon(Icon::plus, layout.detail_enqueue_btn.inset(11.f, 11.f),
                      hov ? pal_.ink_primary : pal_.ink_secondary, 1.75f);
            add_hit(hits, layout.detail_enqueue_btn, Command::detail_enqueue, 0, 28);
        }

        // Glass circle: 歌词
        {
            bool hov = state.hover_command == Command::detail_lyrics;
            GlassStyle gs;
            gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
            gs.pill = true;
            gs.blur = 4.f;
            draw_liquid_glass(layout.detail_lyrics_btn, gs, state, false);
            draw_icon(Icon::lyrics, layout.detail_lyrics_btn.inset(10.5f, 10.5f), hov ? pal_.ink_primary : pal_.ink_secondary, 1.65f);
            add_hit(hits, layout.detail_lyrics_btn, Command::detail_lyrics, 0, 28);
        }

        draw_line(layout.detail_head.x, layout.detail_head.bottom() - 0.5f, layout.detail_head.right(),
                  layout.detail_head.bottom() - 0.5f, pal_.ring_hairline, 1.f);
    }

    const size_t track_hits_begin = hits.size();
    // Tracklist (44px clean rows, single-click select, double-click play, hover quick-play icon, multi-disc headers)
    ctx_->PushAxisAlignedClip(
        D2D1::RectF(layout.detail_tracks.x, layout.detail_tracks.y, layout.detail_tracks.right(), layout.detail_tracks.bottom()),
        D2D1_ANTIALIAS_MODE_ALIASED);

    const auto& offsets = detail_track_offsets(*alb, state.density);
    const auto [first, last] = visible_detail_range(*alb, layout, state.detail_scroll);
    const float row_h = layout.rows.track - 2.f;
    for (size_t i = first; i < last; ++i) {
        const auto& trk = alb->tracks[i];
        const float y = layout.detail_tracks.y + offsets[i] - state.detail_scroll;
        const float previous_end = i ? offsets[i - 1] + layout.rows.track : 0.f;
        if (offsets[i] > previous_end) {
            Rect dh{layout.detail_tracks.x + 12.f, y - layout.rows.disc + 4.f, layout.detail_tracks.w - 24.f, layout.rows.disc - 8.f};
            if (dh.bottom() >= layout.detail_tracks.y - 4.f && dh.y <= layout.detail_tracks.bottom() + 4.f) {
                draw_text(L"Disc " + std::to_wstring(trk.disc), dh, 12.f, pal_.ink_muted, 600, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                draw_line(dh.x + 56.f, dh.cy(), dh.right(), dh.cy(), pal_.ring_hairline, 1.f);
            }
        }
        if (y + row_h < layout.detail_tracks.y - 4.f || y > layout.detail_tracks.bottom() + 4.f) continue;

        Rect row{layout.detail_tracks.x, y, layout.detail_tracks.w, row_h};
        bool active = state.track_is_current(*alb, i);
        bool selected = state.track_row_selected(i);
        bool row_hov = (state.hover_command == Command::track_select && state.hover_index == i) ||
                       (state.hover_command == Command::track_play_pause && state.hover_index == i) ||
                       (state.hover_command == Command::track_enqueue && state.hover_index == i) ||
                       (state.hover_command == Command::track_fav && state.hover_index == i);

        draw_detail_track_background(row, 10.f, active, selected, row_hov ? 1.f : 0.f);
        if (active) fill_rect({row.x + 2.f, row.y + 9.f, 2.5f, row.h - 18.f}, pal_.accent, 1.25f);

        // Index / playing EQ / hover play button
        Rect num_r{row.x + 12.f, row.y, 32.f, row.h};
        if (row_hov) {
            bool play_hov = state.hover_command == Command::track_play_pause && state.hover_index == i;
            if (play_hov) fill_circle(num_r.cx(), num_r.cy(), 13.f, alpha_c(pal_.accent, 0.22f));
            draw_icon((active && is_playing_this) ? Icon::pause : Icon::play,
                      {num_r.cx() - 6.5f, num_r.cy() - 6.5f, 13.f, 13.f},
                      play_hov ? pal_.accent : (active ? pal_.accent : pal_.ink_primary), 1.6f);
            add_hit(hits, num_r, Command::track_play_pause, i, 26);
        } else if (active) {
            draw_eq_bars({num_r.cx() - 7.f, num_r.cy() - 6.f, 14.f, 12.f}, state.eq_phase, is_playing_this,
                         pal_.light ? pal_.accent : pal_.accent_bright);
        } else {
            wchar_t nb[16]{};
            swprintf(nb, 16, L"%02zu", i + 1);
            draw_text(nb, num_r, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
        }

        // Track title (and sub-artist only if compilation track artist differs from album artist)
        Rect fav_r{row.right() - 12.f - 56.f - 10.f - 30.f, row.cy() - 15.f, 30.f, 30.f};
        Rect enq_r{fav_r.x - 32.f, row.cy() - 15.f, 30.f, 30.f};
        Rect dur_r{row.right() - 12.f - 56.f, row.y, 56.f, row.h};
        float title_right = row_hov ? enq_r.x - 8.f : fav_r.x - 8.f;
        Rect main_r{num_r.right() + 10.f, row.y, std::max(0.f, title_right - (num_r.right() + 10.f)), row.h};
        if (state.hover_command == Command::track_select && state.hover_index == i && state.hover_dwell >= .25 &&
            measure_text_width(trk.title, layout.rows.body, active ? 600 : 400) > main_r.w)
            hover_track_title_ = trk.title;

        const auto& artists = trk.credited_artists();
        bool show_sub = !artists.empty() && artists != alb->artist;
        Color title_col = active ? (pal_.light ? pal_.accent : pal_.accent_bright) : pal_.ink_primary;
        if (show_sub) {
            draw_text(trk.title, {main_r.x, main_r.cy() - 18.f, main_r.w, 20.f}, layout.rows.body, title_col, active ? 600 : 400);
            draw_text(artists, {main_r.x, main_r.cy() + 2.f, main_r.w, 16.f}, layout.rows.secondary, pal_.ink_muted, 400);
        } else {
            draw_text(trk.title, main_r, layout.rows.body, title_col, active ? 600 : 400);
        }

        // Hover quick-enqueue (+) button
        if (row_hov) {
            bool eh = state.hover_command == Command::track_enqueue && state.hover_index == i;
            if (eh) fill_circle(enq_r.cx(), enq_r.cy(), 15.f, pal_.row_hover);
            draw_icon(Icon::plus, enq_r.inset(8.f, 8.f), eh ? pal_.accent : pal_.ink_secondary, 1.75f);
            add_hit(hits, enq_r, Command::track_enqueue, i, 26);
        }

        // Favorite heart (visible on hover or when active)
        bool is_fav = trk.favorite || state.favorites.count(trk.id) > 0;
        if (is_fav || row_hov) {
            bool fh = state.hover_command == Command::track_fav && state.hover_index == i;
            if (fh) fill_circle(fav_r.cx(), fav_r.cy(), 15.f, pal_.row_hover);
            draw_icon(Icon::heart, fav_r.inset(7.5f, 7.5f), is_fav ? pal_.heart : pal_.ink_secondary, 1.65f,
                      is_fav ? alpha_c(pal_.heart, 0.30f) : Color{0, 0, 0, 0});
            add_hit(hits, fav_r, Command::track_fav, i, 26);
        }

        draw_text(format_time(trk.duration), dur_r, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
        Rect clip_hit{row.x, std::max(row.y, layout.detail_tracks.y), row.w,
                      std::min(row.bottom(), layout.detail_tracks.bottom()) - std::max(row.y, layout.detail_tracks.y)};
        if (clip_hit.h > 2.f) add_hit(hits, clip_hit, Command::track_select, i, 22);
    }

    ctx_->PopAxisAlignedClip();

    clip_hits(hits, track_hits_begin, layout.detail_tracks);
    float det_max = compute_detail_max_scroll(state, layout);
    draw_scrollbar(layout.detail_scrollbar, state.detail_scroll, det_max, layout.detail_tracks.h,
                   Command::scroll_detail, ScrollTarget::detail, state, hits, 35);
}

void Renderer::draw_favorites_view(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    const auto& favs = collect_favorite_tracks(state);
    if (favs.empty()) {
        draw_text(ui_text(state, L"暂无收藏曲目", L"No Favorites"), {layout.stage_cx - 120.f, layout.main_stage.cy() - 14.f, 240.f, 26.f},
                  14.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    const Rect list_r = layout.favorite_list;
    const size_t track_hits_begin = hits.size();

    ctx_->PushAxisAlignedClip(
        D2D1::RectF(list_r.x, list_r.y, list_r.right(), list_r.bottom()),
        D2D1_ANTIALIAS_MODE_ALIASED);

    const float step = layout.rows.favorite;
    const float row_h = step - 2.f;
    const auto [first, last] = visible_row_range(favs.size(), state.fav_scroll, list_r.h, step, row_h);
    for (size_t i = first; i < last; ++i) {
        float y = list_r.y + i * step - state.fav_scroll;
        if (y + row_h < list_r.y - 4.f) continue;
        if (y > list_r.bottom() + 4.f) break;

        const auto& alb = state.albums[favs[i].album_index];
        const auto& trk = alb.tracks[favs[i].track_index];
        Rect row{list_r.x, y, list_r.w, row_h};
        bool active = (!state.playback.track_id.empty() && trk.id == state.playback.track_id);
        bool selected = (state.selected_fav_index == static_cast<int>(i));
        bool hov = (state.hover_command == Command::fav_track_select && state.hover_index == i) ||
                   (state.hover_command == Command::track_enqueue && state.hover_index == i) ||
                   (state.hover_command == Command::fav_track_play && state.hover_index == i);

        if (selected) {
            fill_rect(row, pal_.row_active, 10.f);
        } else if (hov) {
            fill_rect(row, pal_.row_hover, 10.f);
        }
        if (active) fill_rect({row.x + 2.f, row.y + 9.f, 2.5f, row.h - 18.f}, pal_.accent, 1.25f);

        const float art_size = state.density == LayoutDensity::compact ? 32.f : 36.f;
        Rect cov{row.x + 10.f, row.cy() - art_size * .5f, art_size, art_size};
        ID2D1Bitmap1* bmp = get_artwork_bitmap(alb.key, true, artwork);
        if (bmp) draw_rounded_bitmap(bmp, cov, 8.f, 1.f);
        else draw_cover_placeholder(cov, 8.f, false, alb.key);
        if (hov) {
            fill_rect(cov, rgba(10, 10, 14, 0.55f), 8.f);
            draw_icon(Icon::play, {cov.cx() - 7.f, cov.cy() - 7.f, 14.f, 14.f}, rgba(0xff, 0xff, 0xff), 1.6f);
            add_hit(hits, cov, Command::fav_track_play, i, 26);
        }

        Rect dur_r{row.right() - 14.f - 56.f, row.y, 56.f, row.h};
        Rect enq_r{dur_r.x - 34.f, row.cy() - 15.f, 30.f, 30.f};
        Rect meta_r{cov.right() + 12.f, row.y, std::max(0.f, (hov ? enq_r.x : dur_r.x) - (cov.right() + 20.f)), row.h};
        draw_text(trk.title, {meta_r.x, meta_r.cy() - 18.f, meta_r.w, 20.f}, layout.rows.body, active ? pal_.accent : pal_.ink_primary, active ? 500 : 400);
        const auto& artists = trk.credited_artists();
        std::wstring sub = artists.empty() ? alb.title : (artists + L"  " + alb.title);
        draw_text(sub, {meta_r.x, meta_r.cy() + 2.f, meta_r.w, 16.f}, layout.rows.secondary, pal_.ink_muted, 400);
        if (hov) {
            bool eh = state.hover_command == Command::track_enqueue && state.hover_index == i;
            if (eh) fill_circle(enq_r.cx(), enq_r.cy(), 15.f, pal_.row_hover);
            draw_icon(Icon::plus, enq_r.inset(8.f, 8.f), eh ? pal_.accent : pal_.ink_secondary, 1.75f);
            add_hit(hits, enq_r, Command::track_enqueue, i, 26);
        }
        draw_text(format_time(trk.duration), dur_r, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);

        Rect clip_hit{row.x, std::max(row.y, list_r.y), row.w,
                      std::min(row.bottom(), list_r.bottom()) - std::max(row.y, list_r.y)};
        if (clip_hit.h > 2.f) add_hit(hits, clip_hit, Command::fav_track_select, i, 22);
    }

    ctx_->PopAxisAlignedClip();

    clip_hits(hits, track_hits_begin, list_r);
    const Rect sb_track = layout.favorite_scrollbar;
    float fav_max = std::max(0.f, static_cast<float>(favs.size()) * step + 40.f - list_r.h);
    draw_scrollbar(sb_track, state.fav_scroll, fav_max, list_r.h, Command::scroll_detail, ScrollTarget::detail, state, hits, 35);
}

} // namespace amber
