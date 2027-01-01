#include "renderer.h"

#include <algorithm>
#include <cmath>

namespace amber {
namespace {

constexpr Color alpha_c(Color c, float a) {
    return {c.r, c.g, c.b, a};
}

} // namespace

void Renderer::draw_queue_popover(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    GlassStyle gs;
    gs.tint = alpha_c(pal_.pop_tint, pal_.light ? .92f : .78f);
    gs.radius = state.amber_dashboard ? ui_radius::lg : 22.f;
    gs.blur = 12.f;
    gs.refract_scale = 0.f;
    gs.heavy_pop = true;
    draw_liquid_glass(layout.queue_pop, gs, state, false);

    // Header: Up Next + count + Clear button + Close button + crisp hairline separator
    const bool en = is_english_ui(state);
    const wchar_t* q_title = ui_text(en, L"接下来播放", L"Up Next");
    const float head_sz = state.amber_dashboard ? ui_type::md : 15.f;
    const float head_w = measure_text_width(q_title, head_sz, 600);
    draw_text(q_title, {layout.queue_pop.x + 18.f, layout.queue_pop.y + 13.f, head_w + 8.f, 28.f}, head_sz, pal_.ink_primary, 600);
    if (!state.queue.empty()) {
        const float cnt_x = layout.queue_pop.x + 18.f + head_w + 10.f;
        const float cnt_w = std::min(72.f, std::max(0.f, layout.queue_clear_btn.x - 6.f - cnt_x));
        if (cnt_w >= 24.f) {
            std::wstring q_cnt = format_tracks_short(state.queue.size(), en);
            draw_text(q_cnt, {cnt_x, layout.queue_pop.y + 15.f, cnt_w, 24.f},
                      ui_type::sm, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }
        bool clr_hov = state.hover_command == Command::queue_clear;
        if (clr_hov) {
            fill_rect(layout.queue_clear_btn, pal_.row_hover, layout.queue_clear_btn.h * .5f);
            stroke_rect(layout.queue_clear_btn.inset(.5f, .5f), pal_.ring_hairline, layout.queue_clear_btn.h * .5f, .85f);
        }
        draw_text(ui_text(en, L"清空", L"Clear"), layout.queue_clear_btn, ui_type::sm, clr_hov ? pal_.ink_primary : pal_.ink_muted, clr_hov ? 500 : 400, DWRITE_TEXT_ALIGNMENT_CENTER);
        add_hit(hits, layout.queue_clear_btn, Command::queue_clear, 0, 96);
    }
    bool close_hov = state.hover_command == Command::close_popovers;
    if (close_hov) fill_circle(layout.queue_close.cx(), layout.queue_close.cy(), 14.f, pal_.row_hover);
    draw_icon(Icon::close, layout.queue_close.inset(6.5f, 6.5f), close_hov ? pal_.ink_primary : pal_.ink_secondary, 1.75f);
    add_hit(hits, layout.queue_close, Command::close_popovers, 0, 96);
    if (dashboard_surface_.hair_fade) {
        dashboard_surface_.hair_fade->SetStartPoint({layout.queue_pop.x + 14.f, layout.queue_list.y - 4.f});
        dashboard_surface_.hair_fade->SetEndPoint({layout.queue_pop.right() - 14.f, layout.queue_list.y - 4.f});
        ctx_->FillRectangle(D2D1::RectF(layout.queue_pop.x + 14.f, layout.queue_list.y - 4.f,
            layout.queue_pop.right() - 14.f, layout.queue_list.y - 3.f), dashboard_surface_.hair_fade.Get());
    } else {
        fill_rect({layout.queue_pop.x + 14.f, layout.queue_list.y - 4.f, std::max(0.f, layout.queue_pop.w - 28.f), 1.f}, pal_.divider_subtle);
    }

    const size_t queue_hits_begin = hits.size();
    const float q_max = compute_queue_max_scroll(state, layout);
    const float scroll = std::clamp(state.queue_scroll, 0.f, q_max);
    // Scrollable queue entries (single-click select, double-click play, hover quick-remove)
    ID2D1LinearGradientBrush* q_fade_brush = (q_max > 2.f && scroll < q_max - 2.f) ? get_list_mask_brush() : nullptr;
    if (q_fade_brush) {
        q_fade_brush->SetStartPoint(D2D1::Point2F(0.f, layout.queue_list.y));
        q_fade_brush->SetEndPoint(D2D1::Point2F(0.f, layout.queue_list.bottom()));
        ctx_->PushLayer(
            D2D1::LayerParameters(
                D2D1::RectF(layout.queue_list.x, layout.queue_list.y, layout.queue_list.right(), layout.queue_list.bottom()),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f, q_fade_brush),
            nullptr);
    } else {
        ctx_->PushAxisAlignedClip(
            D2D1::RectF(layout.queue_list.x, layout.queue_list.y, layout.queue_list.right(), layout.queue_list.bottom()),
            D2D1_ANTIALIAS_MODE_ALIASED);
    }

    if (state.queue.empty()) {
        draw_text(ui_text(en, L"队列为空", L"Queue is empty"), layout.queue_list, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        const float step = layout.rows.queue;
        const float item_h = step - 4.f;
        const auto [first, last] = visible_row_range(state.queue.size(), scroll, layout.queue_list.h, step, item_h);
        size_t active_queue_index = std::numeric_limits<size_t>::max();
        for (size_t idx = 0; idx < state.queue.size(); ++idx) {
            if (state.queue[idx].active) { active_queue_index = idx; break; }
        }
        if (active_queue_index == std::numeric_limits<size_t>::max() && !state.playback.track_id.empty()) {
            for (size_t idx = 0; idx < state.queue.size(); ++idx) {
                if (state.queue[idx].track_id == state.playback.track_id) { active_queue_index = idx; break; }
            }
        }
        for (size_t i = first; i < last; ++i) {
            float y = layout.queue_list.y + i * step - scroll;
            if (y + item_h < layout.queue_list.y - 4.f) continue;
            if (y > layout.queue_list.bottom() + 4.f) break;

            const auto& entry = state.queue[i];
            Rect row{layout.queue_list.x + 4.f, y, layout.queue_list.w - 8.f, item_h};
            bool active = (i == active_queue_index);
            bool selected = (state.selected_queue_index == static_cast<int>(i));
            bool hov = state.hover_index == entry.entry_id && (state.hover_command == Command::queue_select ||
                       state.hover_command == Command::queue_play || state.hover_command == Command::queue_remove);

            const bool dragging_q = state.drag_queue_entry != 0 && entry.entry_id == state.drag_queue_entry;
            if (dragging_q) {
                fill_rect(row, alpha_c(pal_.accent, pal_.light ? .12f : .16f), 11.f);
                stroke_rect(row.inset(.5f, .5f), alpha_c(pal_.accent, .55f), 11.f, 1.f);
            } else {
                draw_detail_track_background(row, 11.f, active, selected, hov ? 1.f : 0.f);
            }

            const float art_size = state.density == LayoutDensity::compact ? 32.f : 36.f;
            Rect art_r{row.x + 12.f, row.cy() - art_size * .5f, art_size, art_size};
            if (!active && !selected && !hov && i + 1 < state.queue.size()) {
                const bool next_active = (i + 1 == active_queue_index) ||
                    state.selected_queue_index == static_cast<int>(i + 1);
                if (!next_active) {
                    fill_rect({art_r.right() + 10.f, row.bottom() + 1.5f,
                               std::max(0.f, row.right() - 10.f - (art_r.right() + 10.f)), 1.f},
                              alpha_c(pal_.ink_primary, pal_.light ? .05f : .034f));
                }
            }
            ID2D1Bitmap1* bmp = get_artwork_bitmap(entry.album_key, true, artwork);
            if (bmp) draw_rounded_bitmap(bmp, art_r, 8.f, 1.f);
            else draw_cover_placeholder(art_r, 8.f, false, entry.album_key);
            draw_sleeve_finish(art_r, 8.f);
            if (hov) {
                fill_rect(art_r, rgba(10, 10, 14, 0.52f), 8.f);
                draw_icon(Icon::play, {art_r.cx() - 7.f, art_r.cy() - 7.f, 14.f, 14.f}, rgba(0xff, 0xff, 0xff), 1.6f);
                add_hit(hits, art_r, Command::queue_play, entry.entry_id, 95);
            } else if (active) {
                fill_rect(art_r, rgba(10, 10, 14, 0.38f), 8.f);
                draw_eq_bars({art_r.cx() - 6.5f, art_r.cy() - 5.5f, 13.f, 11.f}, state.eq_phase,
                    state.playback.playing && !state.playback.paused, pal_.accent_bright);
            }

            Rect dur_r{row.right() - 60.f, row.y, 52.f, row.h};
            Rect meta_r{art_r.right() + 10.f, row.y, std::max(40.f, dur_r.x - (art_r.right() + 14.f)), row.h};
            const Color q_active_ink = pal_.light
                ? lerp_color(pal_.ink_primary, pal_.accent, .62f)
                : lerp_color(rgba(0xff, 0xfd, 0xfa), pal_.accent_bright, .40f);
            draw_text(entry.title, {meta_r.x, meta_r.cy() - 18.f, meta_r.w, 20.f}, 14.f, active ? q_active_ink : pal_.ink_primary, active ? 600 : 400);
            draw_text(entry.artist, {meta_r.x, meta_r.cy() + 2.f, meta_r.w, 16.f}, 12.f, pal_.ink_secondary, 400);
            if (hov) {
                Rect rm_r{row.right() - 32.f, row.cy() - 12.f, 24.f, 24.f};
                bool rm_h = state.hover_command == Command::queue_remove && state.hover_index == entry.entry_id;
                if (rm_h) fill_circle(rm_r.cx(), rm_r.cy(), 11.f, pal_.row_active);
                draw_icon(Icon::close, rm_r.inset(6.f, 6.f), rm_h ? pal_.ink_primary : pal_.ink_secondary, 1.7f);
                add_hit(hits, rm_r, Command::queue_remove, entry.entry_id, 95);
            } else {
                draw_text(format_time(entry.duration), dur_r, 12.f, pal_.ink_secondary, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);
            }

            Rect clip_hit{row.x, std::max(row.y, layout.queue_list.y), row.w,
                          std::min(row.bottom(), layout.queue_list.bottom()) - std::max(row.y, layout.queue_list.y)};
            if (clip_hit.h > 2.f) add_hit(hits, clip_hit, Command::queue_select, entry.entry_id, 94);
        }
        if (state.drag_queue_entry != 0 && state.drag_queue_insert >= 0) {
            const float ins_y = layout.queue_list.y + state.drag_queue_insert * step - scroll - 1.f;
            if (ins_y >= layout.queue_list.y - 2.f && ins_y <= layout.queue_list.bottom() + 2.f) {
                fill_rect({layout.queue_list.x + 8.f, ins_y, layout.queue_list.w - 16.f, 2.f}, pal_.accent, 1.f);
            }
        }
    }

    if (q_fade_brush) ctx_->PopLayer();
    else ctx_->PopAxisAlignedClip();

    clip_hits(hits, queue_hits_begin, layout.queue_list);
    draw_scrollbar(layout.queue_scrollbar, scroll, q_max, layout.queue_list.h,
                   Command::scroll_queue, ScrollTarget::queue, state, hits, 96);

    // Catch-all background hit so clicks inside popover do not dismiss it
    add_hit(hits, layout.queue_pop, Command::none, 0, 91);
}

void Renderer::draw_volume_popover(const State& state, const Layout& layout, std::vector<Hit>& hits) {
    GlassStyle gs;
    gs.tint = pal_.pop_tint;
    gs.pill = true;
    gs.blur = 10.f;
    gs.heavy_pop = true;
    draw_liquid_glass(layout.vol_pop, gs, state, false);

    const float vol = state.playback.muted ? 0.f : std::clamp(state.playback.volume, 0.f, 1.f);
    Rect track{layout.vol_slider.cx() - 2.f, layout.vol_slider.y, 4.f, layout.vol_slider.h};
    fill_rect(track, pal_.light ? rgba(0x14, 0x1b, 0x2b, 0.14f) : rgba(0xf5, 0xf5, 0xf7, 0.18f), 2.f);

    float fill_h = track.h * vol;
    if (fill_h > 0.5f) {
        Rect fill_r{track.x, track.bottom() - fill_h, track.w, fill_h};
        if (auto* vbrush = get_accent_grad_brush(true)) {
            vbrush->SetStartPoint(D2D1::Point2F(fill_r.cx(), fill_r.y));
            vbrush->SetEndPoint(D2D1::Point2F(fill_r.cx(), fill_r.bottom()));
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fill_r.x, fill_r.y, fill_r.right(), fill_r.bottom()), 2.f, 2.f), vbrush);
        } else {
            fill_rect(fill_r, pal_.accent, 2.f);
        }
    }
    float thumb_y = track.bottom() - fill_h;
    fill_circle(track.cx(), thumb_y + 1.f, 5.5f, rgba(0, 0, 0, pal_.light ? 0.18f : 0.36f));
    fill_circle(track.cx(), thumb_y, 5.5f, pal_.light ? pal_.accent : pal_.ink_primary);

    draw_text(std::to_wstring(static_cast<int>(std::lround(vol * 100.f))), layout.vol_pct, 9.5f, pal_.ink_muted,
              400, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);

    if (!layout.vol_mute_btn.empty()) {
        bool mh = state.hover_command == Command::toggle_mute;
        if (mh || state.playback.muted) {
            fill_circle(layout.vol_mute_btn.cx(), layout.vol_mute_btn.cy(), 13.f,
                        state.playback.muted ? alpha_c(pal_.accent, 0.22f) : pal_.row_hover);
        }
        draw_icon(state.playback.muted ? Icon::mute : Icon::vol, layout.vol_mute_btn.inset(6.f, 6.f),
                  state.playback.muted ? pal_.accent : (mh ? pal_.ink_primary : pal_.ink_secondary), 1.6f);
        add_hit(hits, layout.vol_mute_btn, Command::toggle_mute, 0, 96);
    }

    add_hit(hits, layout.vol_slider, Command::set_volume, 0, 95);
    add_hit(hits, layout.vol_pop, Command::none, 0, 91);
}

void Renderer::draw_status_toast(const State& state, const Layout& layout) {
    if (state.status_notice.empty() || state.status_notice_timer <= 0.01) return;
    float alpha = static_cast<float>(std::clamp(state.status_notice_timer / 0.35, 0.0, 1.0));
    float tw = measure_text_width(state.status_notice, 13.f, 500);
    float pw = std::clamp(tw + 36.f, 88.f, std::max(88.f, std::min(360.f, layout.stage_width - 36.f)));
    float ph = 34.f;
    Rect pill{layout.dock.cx() - pw * 0.5f, layout.dock.y - ph - 12.f, pw, ph};

    if (alpha < 0.99f) {
        ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::Matrix3x2F::Identity(), alpha),
                        nullptr);
    }
    GlassStyle gs;
    gs.tint = pal_.pop_tint;
    gs.pill = true;
    gs.blur = 8.f;
    draw_liquid_glass(pill, gs, state, false);
    stroke_rect(pill.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.42f), ph * 0.5f, 1.f);
    draw_text(state.status_notice, pill, 13.f, pal_.ink_primary, 500, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (alpha < 0.99f) ctx_->PopLayer();
}

void Renderer::draw_tooltip(const State& state, const Layout& layout) {
    if (state.cover_lightbox_open || state.hover_command == Command::none || state.hover_dwell < 0.25 ||
        state.scrubbing || state.vol_dragging || state.active_scrollbar != ScrollTarget::none ||
        state.hover_rect.empty()) {
        return;
    }
    const bool en = is_english_ui(state);
    std::wstring label;
    switch (state.hover_command) {
    case Command::track_select:
        label = hover_track_title_;
        break;
    case Command::open_search:
        label = ui_text(en, L"搜索", L"Search");
        break;
    case Command::amber_order:
    case Command::amber_order_cycle:
        switch (state.playback.order_index) {
        case 0: label = ui_text(en, L"顺序播放", L"Default"); break;
        case 1: label = ui_text(en, L"列表循环", L"Repeat Playlist"); break;
        case 2: label = ui_text(en, L"单曲循环", L"Repeat Track"); break;
        case 3: label = ui_text(en, L"随机播放", L"Random"); break;
        case 4: label = ui_text(en, L"乱序曲目", L"Shuffle Tracks"); break;
        case 5: label = ui_text(en, L"乱序专辑", L"Shuffle Albums"); break;
        case 6: label = ui_text(en, L"乱序目录", L"Shuffle Folders"); break;
        default: label = state.playback.order_name.empty() ? ui_text(en, L"播放顺序", L"Playback Order") : state.playback.order_name; break;
        }
        break;
    case Command::amber_select_album:
        if (state.hover_index < state.albums.size() && !state.albums[state.hover_index].title.empty())
            label = state.albums[state.hover_index].title;
        break;
    case Command::album_sort_menu:
        if (state.is_list_view()) {
            if (state.active_sort_mode == 0)
                label = state.active_sort_desc ? ui_text(en, L"曲目标题 倒序", L"Title Z-A") : ui_text(en, L"曲目标题 正序", L"Title A-Z");
            else if (state.active_sort_mode == 1)
                label = state.active_sort_desc ? ui_text(en, L"艺术家 倒序", L"Artist Z-A") : ui_text(en, L"艺术家 正序", L"Artist A-Z");
            else if (state.active_sort_mode == 2)
                label = state.active_sort_desc ? ui_text(en, L"专辑名称 倒序", L"Album Z-A") : ui_text(en, L"专辑名称 正序", L"Album A-Z");
            else if (state.active_sort_mode == 3)
                label = state.active_sort_desc ? ui_text(en, L"曲目时长 倒序", L"Duration Longest") : ui_text(en, L"曲目时长 正序", L"Duration Shortest");
            else if (state.active_sort_mode == 4)
                label = ui_text(en, L"随机排序", L"Shuffle");
            else
                label = ui_text(en, L"排序", L"Sort");
        } else if (state.active_sort_mode == static_cast<int>(SortMode::title))
            label = state.active_sort_desc ? ui_text(en, L"专辑名称 倒序", L"Album Z-A") : ui_text(en, L"专辑名称 正序", L"Album A-Z");
        else if (state.active_sort_mode == static_cast<int>(SortMode::artist))
            label = state.active_sort_desc ? ui_text(en, L"艺术家 倒序", L"Artist Z-A") : ui_text(en, L"艺术家 正序", L"Artist A-Z");
        else if (state.active_sort_mode == static_cast<int>(SortMode::year))
            label = state.active_sort_desc ? ui_text(en, L"发行年份 倒序", L"Year Newest") : ui_text(en, L"发行年份 正序", L"Year Oldest");
        else if (state.active_sort_mode == static_cast<int>(SortMode::shuffle))
            label = ui_text(en, L"随机排序", L"Shuffle");
        else
            label = ui_text(en, L"排序", L"Sort");
        break;
    case Command::toggle_time_remaining:
        label = state.show_time_remaining ? ui_text(en, L"显示总时长", L"Show Total Time") : ui_text(en, L"显示剩余时间", L"Show Remaining");
        break;
    case Command::cycle_replaygain:
        label = ui_text(en, L"切换 ReplayGain", L"Cycle ReplayGain");
        break;
    case Command::jump_to_disc:
        label = en ? (L"Disc " + std::to_wstring(state.hover_index))
                   : (L"第 " + std::to_wstring(state.hover_index) + L" 碟");
        break;
    case Command::select_playlist:
        if (state.amber_dashboard && state.hover_index < state.playlists.size()) {
            const bool is_rail = (layout.width < kAmberRailWidth) ? !state.drawer_open : state.sidebar_collapsed;
            const auto& pname = state.playlists[state.hover_index].name;
            if (is_rail || measure_text_width(pname, ui_type::base, 600) > std::max(40.f, state.hover_rect.w - 92.f)) {
                label = pname;
            }
        }
        break;
    default:
        break;
    }
    if (label.empty()) return;

    const float tw = measure_text_width(label, 12.f, 500);
    const bool track_title = state.hover_command == Command::track_select;
    const float max_width = std::max(44.f, std::min(track_title ? 520.f : 240.f, layout.width - 24.f));
    const float pw = std::clamp(tw + 22.f, 44.f, max_width);
    const bool wrap = track_title && tw > pw - 22.f;
    float ph = 28.f;
    if (wrap) {
        const float max_height = std::max(28.f, layout.height - 34.f);
        auto text = make_text_layout(label, pw - 22.f, max_height, 12.f, 500, DWRITE_TEXT_ALIGNMENT_CENTER, false, true, false);
        DWRITE_TEXT_METRICS metrics{};
        if (text && SUCCEEDED(text->GetMetrics(&metrics))) ph = std::min(max_height, std::max(ph, metrics.height + 12.f));
    }
    float tx = std::clamp(state.hover_rect.cx() - pw * 0.5f, 12.f, std::max(12.f, layout.width - pw - 12.f));
    float ty = (state.hover_rect.y < 52.f) ? (state.hover_rect.bottom() + 8.f) : (state.hover_rect.y - ph - 8.f);
    ty = std::clamp(ty, 10.f, std::max(10.f, layout.height - ph - 10.f));
    Rect tip{tx, ty, pw, ph};

    draw_soft_shadow(tip, 8.f, 12.f, 3.f, pal_.light ? 0.16f : 0.42f);
    fill_rect(tip, pal_.pop_tint, 8.f);
    stroke_rect(tip.inset(0.5f, 0.5f), pal_.ring_strong, 8.f, 0.9f);
    draw_text(label, tip.inset(11.f, 0.f), 12.f, pal_.ink_primary, 500,
              DWRITE_TEXT_ALIGNMENT_CENTER, false, !wrap, wrap);
}

Renderer::LyricBlurCache& Renderer::get_lyric_cache(size_t index, const LyricLine& line, float max_w, float font_size, bool show_trans) {
    if (lyric_cache_.size() <= index) lyric_cache_.resize(index + 1);
    auto& entry = lyric_cache_[index];
    if (entry.height > 0.f && entry.orig == line.orig && entry.trans == line.trans && std::abs(entry.width - max_w) < 0.1f &&
        std::abs(entry.font_size - font_size) < 0.1f && entry.show_trans == show_trans && entry.dpi == current_dpi_) {
        return entry;
    }

    entry = {};
    entry.orig = line.orig;
    entry.trans = line.trans;
    entry.dpi = current_dpi_;
    entry.width = max_w;
    entry.font_size = font_size;
    entry.show_trans = show_trans;

    auto orig_layout = make_text_layout(line.orig, max_w, 400.f, font_size, 600, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
    DWRITE_TEXT_METRICS om{};
    if (orig_layout) orig_layout->GetMetrics(&om);
    float orig_h = std::max(font_size * 1.25f, om.height);
    entry.orig_h = orig_h;

    float trans_h = 0.f;
    if (show_trans && !line.trans.empty()) {
        float trans_sz = font_size * 0.62f;
        auto trans_layout = make_text_layout(line.trans, max_w, 300.f, trans_sz, 400, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
        DWRITE_TEXT_METRICS tm{};
        if (trans_layout) trans_layout->GetMetrics(&tm);
        trans_h = std::max(trans_sz * 1.3f, tm.height) + 6.f;
    }

    entry.height = orig_h + trans_h;
    return entry;
}

void Renderer::ensure_lyric_bitmaps(size_t index, const LyricLine& line, float max_w, float font_size, bool show_trans, int blur_tier) {
    auto& entry = get_lyric_cache(index, line, max_w, font_size, show_trans);
    lyric_bitmap_lru_.remove(index);
    lyric_bitmap_lru_.push_back(index);
    while (lyric_bitmap_lru_.size() > 32) {
        auto& old = lyric_cache_[lyric_bitmap_lru_.front()];
        old.sharp.Reset();
        old.near_blur.Reset();
        old.far_blur.Reset();
        lyric_bitmap_lru_.pop_front();
    }
    const bool need_sharp = !entry.sharp;
    const bool need_near = blur_tier == 1 && !entry.near_blur;
    const bool need_far = blur_tier == 2 && !entry.far_blur;
    if (!need_sharp && !need_near && !need_far) return;

    ComPtr<IDWriteTextLayout> orig_layout;
    ComPtr<IDWriteTextLayout> trans_layout;
    float orig_h = entry.orig_h;
    if (need_sharp) {
        orig_layout = make_text_layout(line.orig, max_w, 400.f, font_size, 600, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
        if (orig_h <= 0.f) {
            DWRITE_TEXT_METRICS om{};
            if (orig_layout) orig_layout->GetMetrics(&om);
            orig_h = std::max(font_size * 1.25f, om.height);
            entry.orig_h = orig_h;
        }
        if (show_trans && !line.trans.empty()) {
            trans_layout = make_text_layout(line.trans, max_w, 300.f, font_size * 0.62f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
        }
    }

    const float pad = 14.f;
    const float total_h = entry.height;
    const unsigned bw = std::max(8u, static_cast<unsigned>(std::ceil((max_w + pad * 2.f) * current_dpi_ / 96.f)));
    const unsigned bh = std::max(8u, static_cast<unsigned>(std::ceil((total_h + pad * 2.f) * current_dpi_ / 96.f)));

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        current_dpi_, current_dpi_);

    auto make_blurred = [&](ComPtr<ID2D1Bitmap1>& out, float blur_dev) {
        ComPtr<ID2D1Bitmap1> target;
        if (!scratch_ || FAILED(scratch_->CreateBitmap(D2D1::SizeU(bw, bh), nullptr, 0, props, &target))) return;
        scratch_->SetTarget(target.Get());
        scratch_->SetDpi(current_dpi_, current_dpi_);
        scratch_->BeginDraw();
        scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
        scratch_->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
        if (blur_dev <= 0.01f) {
            if (orig_layout) {
                scratch_solid_->SetColor(D2D1::ColorF(pal_.ink_primary.r, pal_.ink_primary.g, pal_.ink_primary.b, 1.f));
                scratch_->DrawTextLayout(D2D1::Point2F(pad, pad), orig_layout.Get(), scratch_solid_.Get());
            }
            if (trans_layout) {
                scratch_solid_->SetColor(D2D1::ColorF(pal_.ink_secondary.r, pal_.ink_secondary.g, pal_.ink_secondary.b, pal_.ink_secondary.a));
                scratch_->DrawTextLayout(D2D1::Point2F(pad, pad + orig_h + 5.f), trans_layout.Get(), scratch_solid_.Get());
            }
        } else if (entry.sharp && scratch_blur_fx_) {
            scratch_blur_fx_->SetInput(0, entry.sharp.Get());
            scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blur_dev);
            scratch_blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
            scratch_->DrawImage(scratch_blur_fx_.Get());
            scratch_blur_fx_->SetInput(0, nullptr);
        }
        const HRESULT hr = scratch_->EndDraw();
        scratch_->SetTarget(nullptr);
        if (SUCCEEDED(hr)) out = std::move(target);
    };

    if (need_sharp) make_blurred(entry.sharp, 0.f);
    if (need_near) make_blurred(entry.near_blur, 0.65f);
    if (need_far) make_blurred(entry.far_blur, 2.35f);
}

void Renderer::draw_immersive_lyrics(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    if (state.lyrics_progress <= 0.01f) return;

    if (state.lyrics_progress < 0.99f) {
        ctx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::Matrix3x2F::Identity(), state.lyrics_progress),
                        nullptr);
    }

    // Left column: natural aspect ratio cover + title & artist/album (no controls below cover — use right-click menu)
    if (!layout.lyrics_cover.empty()) {
        bool hov = state.hover_command == Command::play_pause;
        float fit_w = layout.lyrics_cover.w, fit_h = layout.lyrics_cover.h;
        get_fitted_cover_box(state.playback.album_key, artwork, layout.lyrics_cover.w, layout.lyrics_cover.h, fit_w, fit_h);
        Rect cov{
            layout.lyrics_cover.cx() - fit_w * 0.5f,
            layout.lyrics_cover.bottom() - fit_h,
            fit_w,
            fit_h,
        };
        if (hov) cov = cov.inset(-3.f, -3.f);
        draw_soft_shadow(cov, 22.f, 44.f, 20.f, pal_.light ? 0.24f : 0.56f);
        ID2D1Bitmap1* bmp = get_artwork_bitmap(state.playback.album_key, false, artwork);
        if (bmp) draw_rounded_bitmap(bmp, cov, 22.f, 1.f, false);
        else draw_cover_placeholder(cov, 22.f, false, state.playback.album_key);
        draw_sleeve_finish(cov, 22.f);
        add_hit(hits, cov, Command::play_pause, 0, 50);
    }

    draw_text(state.playback.title.empty() ? ui_text(state, L"未在播放", L"Not Playing") : state.playback.title,
              layout.lyrics_title, 24.f, pal_.ink_primary, 600,
              layout.lyrics_cover.empty() ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);

    std::wstring sub = state.playback.artist;
    if (!state.playback.album_title.empty()) {
        if (!sub.empty()) sub += L"  ";
        sub += state.playback.album_title;
    }
    if (std::abs(state.user_lyric_offset) > 0.01) {
        wchar_t off_buf[32]{};
        swprintf(off_buf, 32, L" [%+.1fs]", state.user_lyric_offset);
        sub += off_buf;
    }
    draw_text(sub, layout.lyrics_artist, 15.f, pal_.ink_secondary, 400,
              layout.lyrics_cover.empty() ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);

    // Right column: Bilingual optical-depth scrolling lyrics
    if (lyric_cache_track_id_ != state.playback.track_id || lyric_cache_light_ != pal_.light) {
        lyric_cache_.clear();
        lyric_bitmap_lru_.clear();
        lyric_y_positions_.clear();
        lyric_cache_track_id_ = state.playback.track_id;
        lyric_cache_light_ = pal_.light;
    }

    const float font_sz = std::clamp(state.lyric_font_size, 22.f, 52.f);
    const bool show_trans = state.show_lyric_trans;

    if (state.lyrics.empty()) {
        draw_text(ui_text(state, L"纯音乐或暂无歌词", L"No Lyrics"), layout.lyrics_list, 20.f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING);
        add_hit(hits, layout.lyrics_list, Command::lyrics_context, 0, 48);
    } else {
        double sweep = 0.0;
        int active_idx = state.lyrics_synced
                             ? active_lyric_index(state.lyrics, std::max(0.0, state.playback.elapsed - state.user_lyric_offset), sweep, state.playback.duration)
                             : -1;

        // Reuse opacity masks while updating only their endpoints on resize.
        if (!lyric_mask_brush_ || lyric_mask_dashboard_) {
            lyric_mask_brush_.Reset();
            D2D1_GRADIENT_STOP stops[4] = {
                {0.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
                {0.18f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {0.82f, D2D1::ColorF(1.f, 1.f, 1.f, 1.f)},
                {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
            };
            ComPtr<ID2D1GradientStopCollection> collection;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 4, &collection)) &&
                SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &lyric_mask_brush_))) {
                lyric_mask_dashboard_ = false;
            }
        }
        if (lyric_mask_brush_) {
            lyric_mask_brush_->SetStartPoint(D2D1::Point2F(0.f, layout.lyrics_list.y));
            lyric_mask_brush_->SetEndPoint(D2D1::Point2F(0.f, layout.lyrics_list.bottom()));
        }

        ctx_->PushLayer(
            D2D1::LayerParameters(
                D2D1::RectF(layout.lyrics_list.x - 16.f, layout.lyrics_list.y, layout.lyrics_list.right() + 16.f, layout.lyrics_list.bottom()),
                nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f, lyric_mask_brush_.Get()),
            nullptr);

        const float max_w = std::max(160.f, layout.lyrics_list.w - 28.f);
        const float pad = 14.f;
        const float gap_y = state.lyrics_synced ? 28.f : 18.f;

        // Reflow only when text, geometry or typography changes, not on every sweep frame.
        if (lyric_lines_ != state.lyrics.data() || lyric_revision_ != state.lyrics_revision ||
            lyric_cache_.size() != state.lyrics.size() ||
            lyric_y_positions_.size() != state.lyrics.size() || lyric_layout_width_ != max_w ||
            lyric_layout_font_ != font_sz || lyric_layout_trans_ != show_trans ||
            lyric_layout_synced_ != state.lyrics_synced || lyric_layout_dpi_ != current_dpi_) {
            lyric_frame_time_ = -1.0;
            lyric_cache_.resize(state.lyrics.size());
            lyric_bitmap_lru_.clear();
            lyric_y_positions_.resize(state.lyrics.size());
            lyric_total_height_ = 0.f;
            for (size_t i = 0; i < state.lyrics.size(); ++i) {
                auto& cache = get_lyric_cache(i, state.lyrics[i], max_w, font_sz, show_trans);
                // Rebuild the bounded GPU working set after reflow.
                cache.sharp.Reset();
                cache.near_blur.Reset();
                cache.far_blur.Reset();
                lyric_y_positions_[i] = lyric_total_height_;
                lyric_total_height_ += cache.height + gap_y;
            }
            lyric_lines_ = state.lyrics.data();
            lyric_revision_ = state.lyrics_revision;
            lyric_layout_width_ = max_w;
            lyric_layout_font_ = font_sz;
            lyric_layout_trans_ = show_trans;
            lyric_layout_synced_ = state.lyrics_synced;
            lyric_layout_dpi_ = current_dpi_;
        }
        const auto& y_pos = lyric_y_positions_;

        float scroll_y = 0.f;
        if (state.lyrics_synced) {
            float center_y = active_idx >= 0 && static_cast<size_t>(active_idx) < y_pos.size()
                                 ? (y_pos[static_cast<size_t>(active_idx)] + lyric_cache_[static_cast<size_t>(active_idx)].height * 0.5f)
                                 : 0.f;
            double dt = lyric_frame_time_ < 0.0 ? 0.0 : std::clamp(state.visual_time - lyric_frame_time_, 0.0, 0.25);
            if (snapshot_mode_ || state.reduced_motion || lyric_frame_time_ < 0.0 ||
                std::abs(state.playback.elapsed - lyric_play_time_) > 1.5) lyric_center_ = center_y;
            else lyric_center_ += (center_y - lyric_center_) * static_cast<float>(1.0 - std::exp(-14.0 * dt));
            if (std::abs(lyric_center_ - center_y) < 0.1f) lyric_center_ = center_y;
            else visual_animation_ = true;
            lyric_frame_time_ = state.visual_time;
            lyric_play_time_ = state.playback.elapsed;
            scroll_y = lyric_center_ - layout.lyrics_list.h * 0.44f + state.lyrics_scroll;
        } else {
            float max_unsynced = std::max(0.f, lyric_total_height_ - layout.lyrics_list.h * 0.65f);
            scroll_y = std::clamp(state.lyrics_scroll, 0.f, max_unsynced) - layout.lyrics_list.h * 0.14f;
        }

        auto first_line = std::lower_bound(y_pos.begin(), y_pos.end(), scroll_y - 40.f);
        size_t first = static_cast<size_t>(first_line - y_pos.begin());
        if (first > 0) --first;
        for (size_t i = first; i < state.lyrics.size(); ++i) {
            float y = layout.lyrics_list.y + y_pos[i] - scroll_y;
            float h = lyric_cache_[i].height;
            if (y + h < layout.lyrics_list.y - 40.f) continue;
            if (y > layout.lyrics_list.bottom() + 40.f) break;

            int dist = state.lyrics_synced ? std::abs(static_cast<int>(i) - active_idx) : 0;
            bool hov = (state.hover_command == Command::lyric_seek && state.hover_index == i);

            float opacity = !state.lyrics_synced ? 0.86f : (dist == 0 ? 1.f : (dist == 1 ? 0.48f : 0.22f));
            float scale = !state.lyrics_synced ? 0.96f : (dist == 0 ? 1.03f : (dist == 1 ? 0.975f : 0.94f));
            if (hov && state.lyrics_synced && dist > 0) {
                opacity = 0.90f;
                scale = 1.0f;
            }

            const float base_x = layout.lyrics_list.x + 12.f;
            D2D1_MATRIX_3X2_F prev;
            ctx_->GetTransform(&prev);
            ctx_->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(base_x, y + h * 0.5f)) * prev);

            if (state.lyrics_synced && dist == 0) {
                // Active line: crisp text with smooth horizontal progress sweep gradient
                const auto& line = state.lyrics[i];
                auto orig_layout = make_text_layout(line.orig, max_w, 400.f, font_sz, 600, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
                DWRITE_TEXT_METRICS om{};
                if (orig_layout) orig_layout->GetMetrics(&om);
                float line_w = std::max(40.f, om.widthIncludingTrailingWhitespace);
                float orig_h = std::max(font_sz * 1.25f, om.height);

                float p0 = static_cast<float>(std::clamp(sweep, 0.0, 1.0));
                const bool sweep_dirty = !lyric_sweep_brush_ || lyric_sweep_light_ != pal_.light ||
                    std::abs(lyric_sweep_accent_.r - pal_.lyric_sweep_hi.r) > 0.003f ||
                    std::abs(lyric_sweep_accent_.g - pal_.lyric_sweep_hi.g) > 0.003f ||
                    std::abs(lyric_sweep_accent_.b - pal_.lyric_sweep_hi.b) > 0.003f;
                if (sweep_dirty) {
                    lyric_sweep_brush_.Reset();
                    D2D1_GRADIENT_STOP stops[2] = {
                        {0.f, D2D1::ColorF(pal_.lyric_sweep_hi.r, pal_.lyric_sweep_hi.g, pal_.lyric_sweep_hi.b, pal_.lyric_sweep_hi.a)},
                        {1.f, D2D1::ColorF(pal_.lyric_sweep_lo.r, pal_.lyric_sweep_lo.g, pal_.lyric_sweep_lo.b, pal_.lyric_sweep_lo.a)},
                    };
                    ComPtr<ID2D1GradientStopCollection> collection;
                    if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &collection)) &&
                        SUCCEEDED(ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), collection.Get(), &lyric_sweep_brush_))) {
                        lyric_sweep_light_ = pal_.light;
                        lyric_sweep_accent_ = pal_.lyric_sweep_hi;
                    }
                }
                if (orig_layout && lyric_sweep_brush_) {
                    lyric_sweep_brush_->SetStartPoint(D2D1::Point2F(base_x + line_w * p0, y));
                    lyric_sweep_brush_->SetEndPoint(D2D1::Point2F(base_x + line_w * std::max(p0 + .001f, std::min(1.f, p0 + .14f)), y));
                    ctx_->DrawTextLayout(D2D1::Point2F(base_x, y), orig_layout.Get(), lyric_sweep_brush_.Get());
                }
                if (show_trans && !line.trans.empty()) {
                    auto trans_layout = make_text_layout(line.trans, max_w, 300.f, font_sz * 0.62f, 400, DWRITE_TEXT_ALIGNMENT_LEADING, false, true, false, true);
                    if (trans_layout) {
                        solid_->SetColor(D2D1::ColorF(pal_.ink_secondary.r, pal_.ink_secondary.g, pal_.ink_secondary.b, pal_.ink_secondary.a));
                        ctx_->DrawTextLayout(D2D1::Point2F(base_x, y + orig_h + 6.f), trans_layout.Get(), solid_.Get());
                    }
                }
            } else {
                const int blur_tier = (!state.lyrics_synced || hov) ? 0 : (dist == 1 ? 1 : 2);
                ensure_lyric_bitmaps(i, state.lyrics[i], max_w, font_sz, show_trans, blur_tier);
                auto& cache = get_lyric_cache(i, state.lyrics[i], max_w, font_sz, show_trans);
                ID2D1Bitmap1* bmp = blur_tier == 0 ? cache.sharp.Get() : (blur_tier == 1 ? cache.near_blur.Get() : cache.far_blur.Get());
                if (bmp) {
                    auto sz = bmp->GetSize();
                    ctx_->DrawBitmap(bmp, D2D1::RectF(base_x - pad, y - pad, base_x - pad + sz.width, y - pad + sz.height),
                                     opacity, D2D1_INTERPOLATION_MODE_LINEAR);
                }
            }

            ctx_->SetTransform(prev);

            if (state.lyrics_synced) {
                Rect hit_r{base_x, std::max(y, layout.lyrics_list.y), max_w,
                           std::min(y + h, layout.lyrics_list.bottom()) - std::max(y, layout.lyrics_list.y)};
                if (hit_r.h > 4.f) add_hit(hits, hit_r, Command::lyric_seek, i, 50);
            }
        }

        ctx_->PopLayer();
        add_hit(hits, layout.lyrics_list, Command::lyrics_context, 0, 48);
    }

    if (state.lyrics_progress < 0.99f) ctx_->PopLayer();
}

} // namespace amber
