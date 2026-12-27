#include "renderer.h"

#include <algorithm>
#include <cmath>

namespace amber {
namespace {

constexpr Color alpha_c(Color c, float a) {
    return {c.r, c.g, c.b, a};
}

} // namespace

void Renderer::draw_sidebar(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    if (layout.sidebar.right() <= 1.f) return;

    if (!layout.drawer_box.empty()) {
        fill_rect(layout.drawer_backdrop, rgba(0, 0, 0, pal_.light ? 0.28f : 0.52f));
        draw_soft_shadow(layout.drawer_box, 0.f, 28.f, 10.f, pal_.light ? 0.22f : 0.45f);
        fill_rect(layout.drawer_box, alpha_c(pal_.drawer_tint, 1.f));
        draw_line(layout.drawer_box.right() - 0.5f, 0.f, layout.drawer_box.right() - 0.5f, layout.height, pal_.ring_strong, 1.f);
        Rect backdrop_dismiss{layout.drawer_box.right(), 0.f, layout.width - layout.drawer_box.right(), layout.height};
        add_hit(hits, backdrop_dismiss, Command::toggle_sidebar, 0, 0);
        add_hit(hits, layout.drawer_box, Command::none, 0, 1);
        Rect close{layout.drawer_box.right() - 48.f, 12.f, 36.f, 36.f};
        if (state.hover_command == Command::toggle_sidebar) fill_rect(close, pal_.row_hover, 10.f);
        draw_icon(Icon::close, close.inset(10.f, 10.f), pal_.ink_secondary, 1.6f);
        add_hit(hits, close, Command::toggle_sidebar, 0, 26);
    } else {
        // Quiet translucent sidebar rail + 1px right hairline
        fill_rect(layout.sidebar, pal_.sidebar_tint);
        draw_line(layout.sidebar.right() - 0.5f, 0.f, layout.sidebar.right() - 0.5f, layout.height, pal_.ring_hairline, 1.f);
    }

    // Upper quick-nav section: 喜欢
    {
        bool fav_active = state.favorites_view;
        bool fav_hov = state.hover_command == Command::toggle_favorites_view;
        if (fav_active) {
            fill_rect(layout.sidebar_nav_fav, pal_.row_active, 10.f);
        } else if (fav_hov) {
            fill_rect(layout.sidebar_nav_fav, pal_.row_hover, 10.f);
        }
        Rect h_ic{layout.sidebar_nav_fav.x + 12.f, layout.sidebar_nav_fav.cy() - 8.f, 16.f, 16.f};
        draw_icon(Icon::heart, h_ic, (fav_active || fav_hov) ? pal_.heart : pal_.ink_secondary, 1.65f,
                  fav_active ? alpha_c(pal_.heart, 0.28f) : Color{0, 0, 0, 0});
        Rect h_lbl{h_ic.right() + 10.f, layout.sidebar_nav_fav.y, layout.sidebar_nav_fav.w - 64.f, layout.sidebar_nav_fav.h};
        draw_text(ui_text(state, L"喜欢", L"Favorites"), h_lbl, 14.f, (fav_active || fav_hov) ? pal_.ink_primary : pal_.ink_secondary, fav_active ? 500 : 400);
        size_t fav_cnt = collect_favorite_tracks(state).size();
        if (fav_cnt > 0) {
            Rect c_r{layout.sidebar_nav_fav.right() - 36.f, layout.sidebar_nav_fav.y, 26.f, layout.sidebar_nav_fav.h};
            draw_text(std::to_wstring(fav_cnt), c_r, 12.f, fav_active ? pal_.heart : alpha_c(pal_.ink_muted, pal_.ink_muted.a * 0.85f),
                      400, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        }
        add_hit(hits, layout.sidebar_nav_fav, Command::toggle_favorites_view, 0, 25);

        draw_line(layout.sidebar_divider.x, layout.sidebar_divider.y, layout.sidebar_divider.right(), layout.sidebar_divider.y, pal_.ring_hairline, 1.f);
    }

    // Partitioned playlist header: 播放列表 + count + '+' button
    const wchar_t* pl_hdr = ui_text(state, L"播放列表", L"Playlists");
    Rect title_r{layout.pl_header.x + 8.f, layout.pl_header.y, 76.f, layout.pl_header.h};
    draw_text(pl_hdr, title_r, 12.5f, pal_.ink_muted, 600);

    std::wstring total_str = std::to_wstring(state.playlists.size());
    float title_w = measure_text_width(pl_hdr, 12.5f, 600);
    Rect count_r{title_r.x + title_w + 6.f, layout.pl_header.y + 1.f, 44.f, layout.pl_header.h};
    draw_text(total_str, count_r, 11.5f, alpha_c(pal_.ink_muted, pal_.ink_muted.a * 0.78f), 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);

    bool new_hov = state.hover_command == Command::open_new_playlist;
    if (new_hov || state.creating_playlist) {
        fill_rect(layout.pl_new_btn, state.creating_playlist ? pal_.row_active : pal_.row_hover, 8.f);
    }
    draw_icon(Icon::plus, layout.pl_new_btn.inset(6.5f, 6.5f), new_hov ? pal_.ink_primary : pal_.ink_secondary, 1.85f);
    add_hit(hits, layout.pl_new_btn, Command::open_new_playlist, 0, 25);

    // Inline create playlist input row
    if (state.creating_playlist) {
        fill_rect(layout.pl_create_row, pal_.row_active, 10.f);
        stroke_rect(layout.pl_create_row.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.65f), 10.f, 1.f);

        Rect input_r{layout.pl_create_row.x + 10.f, layout.pl_create_row.y, layout.pl_create_row.w - 44.f, layout.pl_create_row.h};
        if (state.create_playlist_text.empty()) {
            draw_text(ui_text(state, L"新播放列表名称", L"New Playlist"), input_r, 13.5f, pal_.ink_muted, 400);
        } else {
            draw_text(state.create_playlist_text, input_r, 13.5f, pal_.ink_primary, 400);
        }
        float caret_x = input_r.x + std::min(input_r.w - 2.f, measure_text_width(state.create_playlist_text, 13.5f, 400) + 1.f);
        draw_line(caret_x, input_r.y + 9.f, caret_x, input_r.bottom() - 9.f, pal_.accent, 1.4f);

        fill_rect(layout.pl_create_ok, pal_.accent, 6.f);
        draw_icon(Icon::check, layout.pl_create_ok.inset(5.5f, 5.5f), pal_.play_ink, 2.f);
        add_hit(hits, layout.pl_create_ok, Command::commit_new_playlist, 0, 26);
    }

    // Playlist rows (clean borderless rows, track count, drag-and-drop insertion indicator)
    ID2D1LinearGradientBrush* fade_brush = get_list_mask_brush();
    if (fade_brush) {
        fade_brush->SetStartPoint(D2D1::Point2F(0.f, layout.pl_list.y));
        fade_brush->SetEndPoint(D2D1::Point2F(0.f, layout.pl_list.bottom()));
    }

    ctx_->PushLayer(
        D2D1::LayerParameters(
            D2D1::RectF(layout.pl_list.x, layout.pl_list.y, layout.pl_list.right(), layout.pl_list.bottom()),
            nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), 1.f, fade_brush),
        nullptr);

    const size_t playlist_hits_begin = hits.size();
    const float row_step = layout.rows.playlist;
    const float row_h = row_step - 2.f;
    const auto [first, last] = visible_row_range(state.playlists.size(), state.playlist_scroll, layout.pl_list.h, row_step, row_h);
    for (size_t i = first; i < last; ++i) {
        float y = layout.pl_list.y + i * row_step - state.playlist_scroll;
        if (y + row_h < layout.pl_list.y - 4.f) continue;
        if (y > layout.pl_list.bottom() + 4.f) break;

        Rect row{layout.pl_list.x + 2.f, y, layout.pl_list.w - 4.f, row_h};
        const auto& pl = state.playlists[i];
        bool renaming = state.renaming_playlist && state.rename_playlist_index == i;
        bool active = !state.favorites_view && (i == state.playlist_index);
        bool hovered = (state.hover_command == Command::select_playlist && state.hover_index == i);
        bool dragging = (state.drag_pl_index == static_cast<int>(i));

        if (renaming) {
            fill_rect(row, pal_.row_active, 10.f);
            stroke_rect(row.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.72f), 10.f, 1.1f);
            Rect edit_r{row.x + 10.f, row.y, row.w - 40.f, row.h};
            draw_text(state.rename_playlist_text, edit_r, 13.5f, pal_.ink_primary, 400);
            float caret_x = edit_r.x + std::min(edit_r.w - 2.f, measure_text_width(state.rename_playlist_text, 13.5f, 400) + 1.f);
            draw_line(caret_x, edit_r.y + 9.f, caret_x, edit_r.bottom() - 9.f, pal_.accent, 1.4f);
            Rect ok_r{row.right() - 28.f, row.cy() - 11.f, 22.f, 22.f};
            fill_rect(ok_r, pal_.accent, 6.f);
            draw_icon(Icon::check, ok_r.inset(4.5f, 4.5f), pal_.play_ink, 2.f);
            add_hit(hits, ok_r, Command::commit_rename_playlist, i, 26);
            continue;
        }

        if (active) {
            fill_rect(row, pal_.row_active, 10.f);
        } else if (hovered) {
            fill_rect(row, pal_.row_hover, 10.f);
        }
        if (pl.is_playing) fill_rect({row.x + 2.f, row.y + 9.f, 2.5f, row.h - 18.f}, pal_.accent, 1.25f);

        float row_alpha = dragging ? 0.42f : 1.f;
        Rect name_r{row.x + 14.f, row.y, std::max(40.f, row.w - 50.f), row.h};
        Color name_col = pl.is_playing ? (pal_.light ? pal_.accent : pal_.accent_bright)
                                       : (active ? pal_.ink_primary : (hovered ? pal_.ink_primary : pal_.ink_secondary));
        draw_text(pl.name, name_r, 14.f, alpha_c(name_col, name_col.a * row_alpha),
                  pl.is_playing ? 600 : (active ? 500 : 400));

        // Right indicator: playing EQ or track count
        if (pl.is_playing) {
            Rect eq_r{row.right() - 22.f, row.cy() - 5.5f, 14.f, 11.f};
            draw_eq_bars(eq_r, state.eq_phase, state.playback.playing && !state.playback.paused, alpha_c(pal_.accent, row_alpha));
        } else {
            Rect cnt_r{row.right() - 36.f, row.y, 28.f, row.h};
            draw_text(std::to_wstring(pl.track_count), cnt_r, 12.f, alpha_c(pal_.ink_muted, pal_.ink_muted.a * 0.78f * row_alpha),
                      400, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        }

        if (state.drag_pl_index >= 0 && state.drag_pl_insert == static_cast<int>(i)) {
            fill_rect({row.x + 10.f, row.y - 1.f, row.w - 20.f, 2.f}, pal_.accent, 1.f);
        }

        Rect hit_r{row.x, std::max(row.y, layout.pl_list.y), row.w,
                   std::min(row.bottom(), layout.pl_list.bottom()) - std::max(row.y, layout.pl_list.y)};
        if (hit_r.h > 2.f) add_hit(hits, hit_r, Command::select_playlist, i, 20);
    }

    if (state.drag_pl_index >= 0 && state.drag_pl_insert == static_cast<int>(state.playlists.size()) && !state.playlists.empty()) {
        float y = layout.pl_list.y + state.playlists.size() * row_step - state.playlist_scroll;
        if (y >= layout.pl_list.y - 4.f && y <= layout.pl_list.bottom() + 4.f) {
            fill_rect({layout.pl_list.x + 12.f, y - 1.f, layout.pl_list.w - 24.f, 2.f}, pal_.accent, 1.f);
        }
    }

    ctx_->PopLayer();

    // Visible draggable playlist scrollbar
    clip_hits(hits, playlist_hits_begin, layout.pl_list);
    float pl_max = compute_playlist_max_scroll(state, layout);
    draw_scrollbar(layout.pl_scrollbar, state.playlist_scroll, pl_max, layout.pl_list.h,
                   Command::scroll_playlist, ScrollTarget::playlist, state, hits, 28);

    // Sidebar footer: Add music pill + 4-dot theme palette trigger
    if (!layout.sidebar_footer.empty()) {
        draw_line(layout.sidebar_footer.x + 4.f, layout.sidebar_footer.y, layout.sidebar_footer.right() - 4.f,
                  layout.sidebar_footer.y, pal_.ring_hairline, 1.f);

        bool add_hov = state.hover_command == Command::browse_add_files;
        if (add_hov) fill_rect(layout.sidebar_nav_add, pal_.row_hover, 10.f);
        Rect a_ic{layout.sidebar_nav_add.x + 10.f, layout.sidebar_nav_add.cy() - 8.f, 16.f, 16.f};
        draw_icon(Icon::plus, a_ic, add_hov ? pal_.accent : pal_.ink_secondary, 1.75f);
        Rect a_lbl{a_ic.right() + 9.f, layout.sidebar_nav_add.y, layout.sidebar_nav_add.w - 36.f, layout.sidebar_nav_add.h};
        draw_text(ui_text(state, L"添加音乐", L"Add Music"), a_lbl, 13.5f, add_hov ? pal_.ink_primary : pal_.ink_secondary, 400);
        add_hit(hits, layout.sidebar_nav_add, Command::browse_add_files, 0, 25);

        if (!layout.density_btn.empty() && layout.density_btn.y > 100.f)
            draw_density_button(state, layout.density_btn, hits, false);

        if (!layout.theme_btn.empty() && layout.theme_btn.y > 100.f) {
            bool th_hov = state.hover_command == Command::cycle_theme;
            if (th_hov) fill_rect(layout.theme_btn, pal_.row_hover, 10.f);
            draw_icon(pal_.light ? Icon::moon : Icon::sun, layout.theme_btn.inset(9.5f, 9.5f),
                      th_hov ? pal_.ink_primary : pal_.ink_secondary, 1.65f);
            add_hit(hits, layout.theme_btn, Command::cycle_theme, 0, 26);
        }
    }
    (void)artwork;
}

void Renderer::draw_density_button(const State& state, Rect box, std::vector<Hit>& hits, bool topbar) {
    bool hovered = state.hover_command == Command::toggle_density;
    if (topbar) {
        GlassStyle glass;
        glass.tint = hovered ? pal_.btn_tint_hover : pal_.btn_tint;
        glass.pill = true;
        draw_liquid_glass(box, glass, state, false);
    } else if (hovered) {
        fill_rect(box, pal_.row_hover, 10.f);
    }
    draw_icon(state.density == LayoutDensity::comfortable ? Icon::density_compact : Icon::density_comfortable,
              box.inset(9.f, 9.f), hovered ? pal_.ink_primary : pal_.ink_secondary, 1.5f);
    add_hit(hits, box, Command::toggle_density, 0, topbar ? 60 : 26);
}

void Renderer::draw_topbar(const State& state, const Layout& layout, std::vector<Hit>& hits) {
    // 1. Left 36px foobar2000 native menu trigger button
    {
        bool hov = state.hover_command == Command::open_native_menu;
        GlassStyle gs;
        gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.pill = true;
        gs.blur = 4.f;
        draw_liquid_glass(layout.fb_btn, gs, state, false);
        draw_icon(Icon::menu, layout.fb_btn.inset(9.5f, 9.5f), hov ? pal_.ink_primary : pal_.ink_secondary, 1.85f);
        add_hit(hits, layout.fb_btn, Command::open_native_menu, 0, 60);
    }

    // 2. 38px sidebar collapse toggle button
    {
        bool hov = state.hover_command == Command::toggle_sidebar;
        bool open = !state.sidebar_collapsed;
        GlassStyle gs;
        gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.pill = true;
        gs.blur = 4.f;
        draw_liquid_glass(layout.sidebar_btn, gs, state, false);
        draw_icon(Icon::sidebar, layout.sidebar_btn.inset(10.f, 10.f),
                  (open || hov) ? pal_.ink_primary : pal_.ink_secondary, 1.65f,
                  open ? alpha_c(pal_.accent, 0.26f) : Color{0, 0, 0, 0});
        add_hit(hits, layout.sidebar_btn, Command::toggle_sidebar, 0, 60);
    }

    const bool en = is_english_ui(state);
    std::wstring pl_name = state.playlist_index < state.playlists.size()
                               ? state.playlists[state.playlist_index].name
                               : std::wstring(ui_text(en, L"播放列表", L"Playlists"));

    // 3. Stage-left heading (Level 2 / Favorites) OR back pill (Level 3)
    if (state.favorites_view) {
        std::wstring fav_title = ui_text(en, L"喜欢", L"Favorites");
        float name_w = measure_text_width(fav_title, 20.f, 600);
        Rect h2{layout.stage_heading.x, 12.f, std::max(0.f, std::min(layout.stage_heading.w - (layout.stage_heading.w >= 180.f ? 88.f : 0.f), name_w + 4.f)), 36.f};
        draw_text(fav_title, h2, 20.f, pal_.ink_primary, 600);

        std::wstring cnt = format_tracks_short(collect_favorite_tracks(state).size(), en);
        Rect cr{h2.right() + 10.f, 16.f, 76.f, 30.f};
        if (layout.stage_heading.w >= 180.f) draw_text(cnt, cr, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    } else if (state.depth == Depth::albums) {
        float name_w = measure_text_width(pl_name, 20.f, 600);
        Rect h2{layout.stage_heading.x, 12.f, std::max(0.f, std::min(layout.stage_heading.w - (layout.stage_heading.w >= 180.f ? 88.f : 0.f), name_w + 4.f)), 36.f};
        draw_text(pl_name, h2, 20.f, pal_.ink_primary, 600);

        size_t total_tracks = 0;
        for (const auto& a : state.albums) total_tracks += a.tracks.size();
        std::wstring cnt = format_tracks_short(total_tracks, en);
        Rect cr{h2.right() + 10.f, 16.f, 76.f, 30.f};
        if (layout.stage_heading.w >= 180.f) draw_text(cnt, cr, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    } else {
        std::wstring back_lbl = ui_text(en, L"返回", L"Back");
        float label_w = measure_text_width(back_lbl, 13.5f, 500);
        Rect back = layout.back_btn;
        if (back.w >= 80.f) back.w = std::clamp(label_w + 42.f, 80.f, 140.f);
        bool hov = state.hover_command == Command::back_to_albums;
        GlassStyle gs;
        gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.pill = true;
        gs.blur = 4.f;
        draw_liquid_glass(back, gs, state, false);
        draw_icon(Icon::chev_l, {back.x + 11.f, back.cy() - 7.5f, 15.f, 15.f}, pal_.ink_primary, 1.75f);
        if (back.w >= 80.f) draw_text(back_lbl, {back.x + 29.f, back.y, back.w - 40.f, back.h}, 13.5f, pal_.ink_primary, 500);
        add_hit(hits, back, Command::back_to_albums, 0, 60);
    }

    // 4. Day/Night theme button (when sidebar collapsed or narrow) + View morph or Album stepper
    if (!layout.density_btn.empty() && layout.density_btn.y < 100.f)
        draw_density_button(state, layout.density_btn, hits, true);
    if (!layout.theme_btn.empty() && layout.theme_btn.y < 100.f) {
        bool th_hov = state.hover_command == Command::cycle_theme;
        GlassStyle gs;
        gs.tint = th_hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.pill = true;
        gs.blur = 4.f;
        draw_liquid_glass(layout.theme_btn, gs, state, false);
        draw_icon(pal_.light ? Icon::moon : Icon::sun, layout.theme_btn.inset(9.5f, 9.5f),
                  th_hov ? pal_.ink_primary : pal_.ink_secondary, 1.65f);
        add_hit(hits, layout.theme_btn, Command::cycle_theme, 0, 60);
    }
    if (state.depth == Depth::albums && !state.favorites_view) {
        bool hov = state.hover_command == Command::toggle_morph;
        GlassStyle gs;
        gs.tint = hov ? pal_.btn_tint_hover : pal_.btn_tint;
        gs.pill = true;
        gs.blur = 4.f;
        draw_liquid_glass(layout.morph_btn, gs, state, false);
        Icon next_icon = (state.album_mode == AlbumMode::coverflow) ? Icon::grid : Icon::coverflow;
        draw_icon(next_icon, layout.morph_btn.inset(10.f, 10.f), hov ? pal_.ink_primary : pal_.ink_secondary, 1.65f);
        add_hit(hits, layout.morph_btn, Command::toggle_morph, 0, 60);
    } else if (!state.favorites_view && !state.albums.empty()) {
        std::wstring idx_txt = std::to_wstring(state.detail_album_index + 1) + L" / " + std::to_wstring(state.albums.size());
        if (!layout.step_label.empty()) draw_text(idx_txt, layout.step_label, 12.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true);

        bool p_hov = state.hover_command == Command::step_album_prev;
        bool n_hov = state.hover_command == Command::step_album_next;
        GlassStyle gs;
        gs.pill = true;
        gs.blur = 4.f;

        gs.tint = p_hov ? pal_.btn_tint_hover : pal_.btn_tint;
        draw_liquid_glass(layout.step_prev_btn, gs, state, false);
        draw_icon(Icon::chev_l, layout.step_prev_btn.inset(10.5f, 10.5f), p_hov ? pal_.ink_primary : pal_.ink_secondary, 1.75f);
        add_hit(hits, layout.step_prev_btn, Command::step_album_prev, 0, 60);

        gs.tint = n_hov ? pal_.btn_tint_hover : pal_.btn_tint;
        draw_liquid_glass(layout.step_next_btn, gs, state, false);
        draw_icon(Icon::chev_r, layout.step_next_btn.inset(10.5f, 10.5f), n_hov ? pal_.ink_primary : pal_.ink_secondary, 1.75f);
        add_hit(hits, layout.step_next_btn, Command::step_album_next, 0, 60);
    }
}

void Renderer::draw_dock(const State& state, const Layout& layout, std::vector<Hit>& hits, const ArtworkLookup& artwork) {
    // Subtle bottom vignette beneath dock so scrolled album grid text never clashes with dock controls
    if (state.depth == Depth::albums && state.album_mode == AlbumMode::grid && !state.lyrics_open) {
        const float top_y = std::max(60.f, layout.dock.y - 34.f);
        const bool bg_changed = dock_vignette_light_ != pal_.light ||
            std::abs(dock_vignette_bg_.r - pal_.bg_canvas.r) > 0.002f ||
            std::abs(dock_vignette_bg_.g - pal_.bg_canvas.g) > 0.002f ||
            std::abs(dock_vignette_bg_.b - pal_.bg_canvas.b) > 0.002f;
        if (!dock_vignette_brush_ || bg_changed) {
            dock_vignette_brush_.Reset();
            D2D1_GRADIENT_STOP vstops[2] = {
                {0.f, D2D1::ColorF(pal_.bg_canvas.r, pal_.bg_canvas.g, pal_.bg_canvas.b, 0.00f)},
                {1.f, D2D1::ColorF(pal_.bg_canvas.r, pal_.bg_canvas.g, pal_.bg_canvas.b, pal_.light ? 0.78f : 0.72f)},
            };
            ComPtr<ID2D1GradientStopCollection> vcoll;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(vstops, 2, &vcoll))) {
                ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({}, {}), vcoll.Get(), &dock_vignette_brush_);
                dock_vignette_light_ = pal_.light;
                dock_vignette_bg_ = pal_.bg_canvas;
            }
        }
        if (dock_vignette_brush_) {
            dock_vignette_brush_->SetStartPoint(D2D1::Point2F(0.f, top_y));
            dock_vignette_brush_->SetEndPoint(D2D1::Point2F(0.f, layout.height));
            ctx_->FillRectangle(D2D1::RectF(layout.stage_left, top_y, layout.width, layout.height), dock_vignette_brush_.Get());
        }
    }

    // 810 x 86px floating Amber capsule with Snell's law optical refraction
    GlassStyle dock_style;
    dock_style.tint = pal_.dock_tint;
    dock_style.pill = !layout.dock_stacked;
    dock_style.radius = 28.f;
    dock_style.blur = 8.5f;
    dock_style.refract_scale = 18.f;
    draw_liquid_glass(layout.dock, dock_style, state, true);

    // Left: 56px spinning circular cover + track title & artist
    {
        bool cov_hov = state.hover_command == Command::dock_cover;
        ID2D1Bitmap1* bmp = get_artwork_bitmap(state.playback.album_key, true, artwork);
        if (bmp) {
            draw_circular_bitmap(bmp, layout.dock_cover, state.dock_cover_angle, 1.f);
        } else {
            draw_cover_placeholder(layout.dock_cover, 0.f, true, state.playback.album_key);
        }
        if (cov_hov || state.lyrics_open) {
            fill_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), layout.dock_cover.w * 0.5f, rgba(10, 9, 12, 0.42f));
            draw_icon(Icon::expand, layout.dock_cover.inset(layout.dock_cover.w * 0.28f, layout.dock_cover.h * 0.28f), rgba(0xff, 0xff, 0xff), 1.75f);
        }
        stroke_circle(layout.dock_cover.cx(), layout.dock_cover.cy(), layout.dock_cover.w * 0.5f,
                      cov_hov ? alpha_c(pal_.accent, 0.85f) : pal_.ring_strong, cov_hov ? 1.5f : 1.f);
        add_hit(hits, layout.dock_cover, Command::dock_cover, 0, 75);

        bool meta_hov = state.hover_command == Command::dock_meta;
        if (meta_hov) fill_rect(layout.dock_meta, pal_.row_hover, 10.f);
        std::wstring title = state.playback.title.empty() ? std::wstring(ui_text(state, L"未在播放", L"Not Playing")) : state.playback.title;
        std::wstring artist = state.playback.artist;
        float text_w = std::max(40.f, layout.dock_meta.w - (meta_hov ? 26.f : 10.f));
        Rect tr{layout.dock_meta.x + 6.f, layout.dock_meta.y + 3.f, text_w, 22.f};
        Rect ar{layout.dock_meta.x + 6.f, layout.dock_meta.y + 27.f, text_w, 18.f};
        draw_text(title, tr, 15.f, pal_.ink_primary, 500);
        if (!artist.empty()) draw_text(artist, ar, 13.f, pal_.ink_muted, 400);
        if (meta_hov && !state.playback.title.empty()) {
            draw_icon(Icon::locate, {layout.dock_meta.right() - 18.f, layout.dock_meta.cy() - 7.f, 14.f, 14.f},
                      pal_.accent, 1.6f);
        }
        add_hit(hits, layout.dock_meta, Command::dock_meta, 0, 74);
    }

    auto draw_dock_btn = [&](Rect r, Command cmd, Icon icon, float icon_sz, bool active, bool coral = false, bool dot = false) {
        if (r.empty()) return;
        bool hov = state.hover_command == cmd;
        if (hov) fill_circle(r.cx(), r.cy(), r.w * 0.5f, pal_.row_hover);
        Color col = active ? (coral ? pal_.heart : pal_.accent) : (hov ? pal_.ink_primary : pal_.ink_secondary);
        Color fill = active ? (coral ? alpha_c(pal_.heart, 0.30f) : alpha_c(pal_.accent, 0.22f)) : Color{0, 0, 0, 0};
        float pad = (r.w - icon_sz) * 0.5f;
        draw_icon(icon, r.inset(pad, pad), col, 1.65f, fill);
        if (dot && active) {
            fill_circle(r.cx(), r.bottom() - 4.f, 1.8f, pal_.accent);
        }
        add_hit(hits, r, cmd, 0, 75);
    };

    // Center transport controls
    if (!layout.dock_compact) {
        draw_dock_btn(layout.btn_shuffle, Command::toggle_shuffle, Icon::shuffle, 19.f, state.playback.shuffle, false, true);
    }
    draw_dock_btn(layout.btn_prev, Command::prev_track, Icon::prev, 22.f, false);

    // Primary 46px play/pause circle with subtle theme-tinted sheen
    {
        bool hov = state.hover_command == Command::play_pause;
        Rect pb = layout.btn_play;
        if (hov) pb = {pb.x - 1.5f, pb.y - 1.5f, pb.w + 3.f, pb.h + 3.f};
        draw_soft_shadow(pb, pb.w * 0.5f, 12.f, 3.f, pal_.light ? 0.12f : 0.24f);
        if (auto* pbrush = get_play_grad_brush()) {
            pbrush->SetStartPoint(D2D1::Point2F(pb.x, pb.y));
            pbrush->SetEndPoint(D2D1::Point2F(pb.right(), pb.bottom()));
            ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pb.cx(), pb.cy()), pb.w * 0.5f, pb.h * 0.5f), pbrush);
        }
        bool is_playing = state.playback.playing && !state.playback.paused;
        float pad = (pb.w - 22.f) * 0.5f;
        draw_icon(is_playing ? Icon::pause : Icon::play, pb.inset(pad, pad), pal_.play_ink, 1.6f);
        add_hit(hits, layout.btn_play, Command::play_pause, 0, 76);
    }

    draw_dock_btn(layout.btn_next, Command::next_track, Icon::next, 22.f, false);
    if (!layout.dock_compact) {
        bool rep_active = state.playback.repeat != RepeatMode::off;
        draw_dock_btn(layout.btn_repeat, Command::cycle_repeat, Icon::repeat, 19.f, rep_active, false, true);
        if (state.playback.repeat == RepeatMode::one) {
            draw_text(L"1", {layout.btn_repeat.right() - 13.f, layout.btn_repeat.y + 3.f, 10.f, 10.f},
                      8.5f, pal_.accent, 600, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
        }
    }

    // Center linear scrubber + tabular mono timestamps
    {
        draw_text(format_time(state.playback.elapsed), layout.time_cur, 11.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_LEADING, true, false);
        draw_text(format_time(state.playback.duration), layout.time_dur, 11.5f, pal_.ink_muted, 400, DWRITE_TEXT_ALIGNMENT_TRAILING, true, false);

        bool active_scrub = state.scrubbing || state.hover_command == Command::seek_ratio;
        float track_h = active_scrub ? 5.f : 4.f;
        Rect track{layout.scrubber.x, layout.scrubber.cy() - track_h * 0.5f, layout.scrubber.w, track_h};
        fill_rect(track, pal_.light ? rgba(0x14, 0x1b, 0x2b, 0.14f) : rgba(255, 255, 255, 0.18f), track_h * 0.5f);

        float ratio = state.playback.duration > 0.01
                          ? static_cast<float>(std::clamp(state.playback.elapsed / state.playback.duration, 0.0, 1.0))
                          : 0.f;
        if (ratio > 0.001f) {
            Rect filled{track.x, track.y, track.w * ratio, track.h};
            if (auto* fbrush = get_accent_grad_brush(false)) {
                fbrush->SetStartPoint(D2D1::Point2F(filled.x, filled.cy()));
                fbrush->SetEndPoint(D2D1::Point2F(filled.right(), filled.cy()));
                ctx_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(filled.x, filled.y, filled.right(), filled.bottom()), track_h * 0.5f, track_h * 0.5f),
                    fbrush);
            } else {
                fill_rect(filled, pal_.accent, track_h * 0.5f);
            }
        }
        float thumb_x = track.x + track.w * ratio;
        float thumb_r = active_scrub ? 6.2f : 4.8f;
        if (active_scrub) {
            fill_circle(thumb_x, track.cy(), thumb_r + 3.5f, alpha_c(pal_.accent, 0.28f));
        }
        fill_circle(thumb_x, track.cy() + 1.f, thumb_r, rgba(0, 0, 0, pal_.light ? 0.18f : 0.34f));
        fill_circle(thumb_x, track.cy(), thumb_r, pal_.light ? pal_.accent : pal_.ink_primary);

        // Hover / drag time preview tooltip
        if ((active_scrub && state.scrub_hover_ratio >= 0.f) && state.playback.duration > 0.0) {
            float hr = std::clamp(state.scrub_hover_ratio, 0.f, 1.f);
            float tx = track.x + track.w * hr;
            std::wstring tip = format_time(hr * state.playback.duration);
            Rect tip_r{tx - 24.f, layout.scrubber.y - 26.f, 48.f, 20.f};
            fill_rect(tip_r, pal_.pop_tint, 7.f);
            stroke_rect(tip_r.inset(0.5f, 0.5f), pal_.ring_strong, 7.f, 1.f);
            draw_text(tip, tip_r, 10.5f, pal_.ink_primary, 500, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
        }

        add_hit(hits, layout.scrubber, Command::seek_ratio, 0, 76);
    }

    // Right 42px 4-button tool cluster (Heart, Lyrics, Queue, Volume)
    draw_dock_btn(layout.btn_fav, Command::toggle_fav_now, Icon::heart, 21.f, state.playback.favorite, true, false);
    draw_dock_btn(layout.btn_lyrics, Command::toggle_lyrics, Icon::lyrics, 21.f, state.lyrics_open, false, true);
    draw_dock_btn(layout.btn_queue, Command::toggle_queue, Icon::queue, 21.f, state.queue_open, false, false);
    if (!state.queue.empty()) {
        std::wstring qn = state.queue.size() > 99 ? L"99+" : std::to_wstring(state.queue.size());
        float bw = qn.size() >= 3 ? 22.f : (qn.size() == 2 ? 17.f : 14.f);
        Rect badge{layout.btn_queue.right() - bw + 2.f, layout.btn_queue.y - 1.f, bw, 13.f};
        fill_rect(badge, pal_.pop_tint, 6.5f);
        stroke_rect(badge.inset(0.5f, 0.5f), alpha_c(pal_.accent, 0.65f), 6.5f, 0.9f);
        draw_text(qn, badge, 9.f, pal_.accent, 600, DWRITE_TEXT_ALIGNMENT_CENTER, true, false);
    }
    bool is_muted = state.playback.muted || state.playback.volume <= 0.005f;
    draw_dock_btn(layout.btn_vol, Command::toggle_vol_pop, is_muted ? Icon::mute : Icon::vol, 21.f, state.vol_open, false, false);
}


} // namespace amber
