#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace amber {
namespace {

D2D1_COLOR_F to_d2d(Color c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

} // namespace

void Renderer::fill_rect(Rect r, Color color, float radius) {
    if (r.empty() || color.a <= 0.001f) return;
    solid_->SetColor(to_d2d(color));
    auto dr = D2D1::RectF(r.x, r.y, r.right(), r.bottom());
    if (radius > 0.25f) {
        float cr = std::min(radius, std::min(r.w, r.h) * 0.5f);
        ctx_->FillRoundedRectangle(D2D1::RoundedRect(dr, cr, cr), solid_.Get());
    } else {
        ctx_->FillRectangle(dr, solid_.Get());
    }
}

void Renderer::stroke_rect(Rect r, Color color, float radius, float width) {
    if (r.empty() || color.a <= 0.001f) return;
    solid_->SetColor(to_d2d(color));
    auto dr = D2D1::RectF(r.x, r.y, r.right(), r.bottom());
    if (radius > 0.25f) {
        float cr = std::min(radius, std::min(r.w, r.h) * 0.5f);
        ctx_->DrawRoundedRectangle(D2D1::RoundedRect(dr, cr, cr), solid_.Get(), width);
    } else {
        ctx_->DrawRectangle(dr, solid_.Get(), width);
    }
}

void Renderer::fill_circle(float cx, float cy, float radius, Color color) {
    if (radius <= 0.f || color.a <= 0.001f) return;
    solid_->SetColor(to_d2d(color));
    ctx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), solid_.Get());
}

void Renderer::stroke_circle(float cx, float cy, float radius, Color color, float width) {
    if (radius <= 0.f || color.a <= 0.001f) return;
    solid_->SetColor(to_d2d(color));
    ctx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), solid_.Get(), width);
}

void Renderer::draw_line(float x1, float y1, float x2, float y2, Color color, float width) {
    if (color.a <= 0.001f) return;
    solid_->SetColor(to_d2d(color));
    ctx_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), solid_.Get(), width, round_stroke_.Get());
}

ComPtr<IDWriteTextLayout> Renderer::make_text_layout(
    std::wstring_view value,
    float max_w,
    float max_h,
    float size,
    unsigned weight,
    DWRITE_TEXT_ALIGNMENT align,
    bool mono,
    bool wrap,
    bool ellipsis,
    bool lyric) {
    const bool use_lyric = lyric && !lyric_family_.empty();
    // Reserve Display optical cut for monumental >= 36px headlines; keep 20-35px album titles on sturdy, crisp sans/CJK text faces
    const bool use_display = !use_lyric && !mono && !lyric && size >= 36.f && !display_family_.empty();
    uint64_t fmt_key = (static_cast<uint64_t>(std::lround(size * 10.f)) << 24) |
                       (static_cast<uint64_t>(weight) << 8) |
                       (static_cast<uint64_t>(align) << 5) |
                       (use_display ? 16ull : 0ull) |
                       (lyric ? 8ull : 0ull) |
                       (use_lyric ? 4ull : 0ull) |
                       (wrap ? 2ull : 0ull) |
                       (mono ? 1ull : 0ull);
    max_w = std::max(1.f, max_w);
    max_h = std::max(1.f, max_h);
    const int max_w_q = wrap ? static_cast<int>(std::lround(max_w)) : 0;
    const bool use_cache = (value.size() <= 256);
    if (use_cache) {
        TextLayoutKeyView lookup{value, fmt_key, max_w_q, ellipsis};
        if (auto cit = text_cache_.find(lookup); cit != text_cache_.end()) {
            text_lru_.splice(text_lru_.end(), text_lru_, cit->second.lru_it);
            auto& cached = cit->second;
            if (!wrap && cached.max_w != max_w) {
                cached.layout->SetMaxWidth(max_w);
                cached.max_w = max_w;
            }
            if (cached.max_h != max_h) {
                cached.layout->SetMaxHeight(max_h);
                cached.max_h = max_h;
            }
            return cached.layout;
        }
    }

    auto it = formats_.find(fmt_key);
    ComPtr<IDWriteTextFormat> fmt;
    if (it != formats_.end()) {
        fmt = it->second;
    } else {
        if (formats_.size() >= 256) {
            formats_.clear();
            ellipsis_signs_.clear();
        }
        const auto& family = use_lyric ? lyric_family_ : (mono ? mono_family_ : (use_display ? display_family_ : sans_family_));
        dwrite_->CreateTextFormat(
            family.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt);
        if (fmt) {
            fmt->SetTextAlignment(align);
            fmt->SetParagraphAlignment(lyric ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            if (lyric) {
                fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, size * 1.28f, size * 1.00f);
            }
            formats_[fmt_key] = fmt;
        }
    }
    if (!fmt) return nullptr;
    ComPtr<IDWriteTextLayout> layout;
    ++text_layout_builds_;
    dwrite_->CreateTextLayout(value.data(), static_cast<UINT32>(value.size()), fmt.Get(),
                              max_w, max_h, &layout);
    if (layout && !use_lyric && !cjk_family_.empty()) {
        const auto cjk = [](wchar_t ch) {
            return (ch >= 0x2e80 && ch <= 0x9fff) || (ch >= 0xf900 && ch <= 0xfaff) ||
                   (ch >= 0xac00 && ch <= 0xd7af) || (ch >= 0xff00 && ch <= 0xffef);
        };
        for (size_t start = 0; start < value.size();) {
            if (!cjk(value[start])) { ++start; continue; }
            size_t end = start + 1;
            while (end < value.size() && cjk(value[end])) ++end;
            layout->SetFontFamilyName(cjk_family_.c_str(),
                {static_cast<UINT32>(start), static_cast<UINT32>(end - start)});
            start = end;
        }
    }
    // Optical letter-spacing: open crisp tracking on titles, badges & lyrics; gentle tightening only on monumental pure-Latin headlines
    if (layout && !value.empty()) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)) && layout1) {
            const DWRITE_TEXT_RANGE full{0u, static_cast<UINT32>(value.size())};
            bool has_cjk = false;
            for (wchar_t ch : value) {
                if (ch >= 0x2e80) { has_cjk = true; break; }
            }
            if (use_display && !has_cjk && size >= 36.f) {
                const float tight = -std::min(0.45f, size * 0.010f);
                layout1->SetCharacterSpacing(tight * 0.5f, tight * 0.5f, 0.f, full);
            } else if (!lyric && !mono && size >= 22.f) {
                layout1->SetCharacterSpacing(0.10f, 0.14f, 0.f, full);
            } else if (mono && size <= 14.5f) {
                layout1->SetCharacterSpacing(0.18f, 0.22f, 0.f, full);
            } else if (lyric) {
                layout1->SetCharacterSpacing(0.12f, 0.16f, 0.f, full);
            }
        }
    }
    if (layout && ellipsis) {
        auto& sign = ellipsis_signs_[fmt_key];
        if (!sign) dwrite_->CreateEllipsisTrimmingSign(fmt.Get(), &sign);
        if (sign) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            layout->SetTrimming(&trim, sign.Get());
        }
    }
    if (layout && !lyric) {
        if (!tabular_typo_ && SUCCEEDED(dwrite_->CreateTypography(&tabular_typo_))) {
            tabular_typo_->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        }
        if (tabular_typo_) {
            layout->SetTypography(tabular_typo_.Get(), {0, static_cast<UINT32>(value.size())});
        }
    }
    if (layout && lyric && wrap) {
        balance_lyric_layout(layout.Get(), value, max_w, size, align);
    }
    if (layout && use_cache) {
        while (text_cache_.size() >= 1024 && !text_lru_.empty()) {
            text_cache_.erase(text_lru_.front());
            text_lru_.pop_front();
        }
        TextLayoutKey tkey{std::wstring(value), fmt_key, max_w_q, ellipsis};
        text_lru_.push_back(tkey);
        text_cache_[std::move(tkey)] = {layout, layout->GetMaxWidth(), max_h, std::prev(text_lru_.end())};
    }
    return layout;
}

void Renderer::balance_lyric_layout(
    IDWriteTextLayout* layout,
    std::wstring_view text,
    float max_w,
    float size,
    DWRITE_TEXT_ALIGNMENT align) {
    if (!layout || text.size() < 5 || max_w < size * 4.5f) return;
    if (text.find(L'\n') != std::wstring_view::npos || text.find(L'\r') != std::wstring_view::npos) return;

    DWRITE_TEXT_METRICS m{};
    if (FAILED(layout->GetMetrics(&m)) || m.lineCount <= 1 || m.lineCount > 12) return;

    auto is_cjk_char = [](wchar_t ch) {
        return (ch >= 0x2e80 && ch <= 0x9fff) || (ch >= 0xf900 && ch <= 0xfaff) ||
               (ch >= 0xac00 && ch <= 0xd7af) || (ch >= 0x3040 && ch <= 0x30ff);
    };
    auto is_punct_or_space = [](wchar_t ch) {
        if (ch <= 0x20 || ch == 0x3000 || ch == 0x00A0) return true;
        switch (ch) {
        case L',': case L'.': case L'!': case L'?': case L';': case L':':
        case L'"': case L'\'': case L'(': case L')': case L'[': case L']':
        case L'-': case L'~': case L'/':
        case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E: case 0xFF01:
        case 0xFF1F: case 0xFF1B: case 0xFF1A: case 0x300C: case 0x300D:
        case 0x300E: case 0x300F: case 0x3010: case 0x3011: case 0xFF08:
        case 0xFF09: case 0x2014: case 0x2026: case 0x2018: case 0x2019:
        case 0x201C: case 0x201D: case 0x300A: case 0x300B: case 0xFF5E:
            return true;
        default:
            return false;
        }
    };
    auto count_content = [&](size_t start, size_t len, bool& has_cjk, bool& has_space) -> size_t {
        size_t count = 0;
        has_cjk = false;
        has_space = false;
        const size_t end = std::min(text.size(), start + len);
        size_t s = start;
        while (s < end && (text[s] <= 0x20 || text[s] == 0x3000)) ++s;
        size_t e = end;
        while (e > s && (text[e - 1] <= 0x20 || text[e - 1] == 0x3000)) --e;
        for (size_t i = s; i < e; ++i) {
            const wchar_t ch = text[i];
            if (ch <= 0x20 || ch == 0x3000) {
                has_space = true;
                continue;
            }
            if (ch >= 0xDC00 && ch <= 0xDFFF) continue;
            if (is_cjk_char(ch)) has_cjk = true;
            if (!is_punct_or_space(ch)) ++count;
        }
        return count;
    };

    bool text_has_cjk = false, dummy_sp = false;
    const size_t total_content = count_content(0, text.size(), text_has_cjk, dummy_sp);
    if (total_content < 5) return;

    auto inspect_last_line = [&](UINT32 line_count, size_t& out_content, bool& out_has_cjk, bool& out_has_space) -> bool {
        std::vector<DWRITE_LINE_METRICS> lines(line_count);
        UINT32 actual = 0;
        if (FAILED(layout->GetLineMetrics(lines.data(), line_count, &actual)) || actual < 2) return false;
        size_t start = 0;
        for (UINT32 i = 0; i + 1 < actual; ++i) start += lines[i].length;
        const size_t len = lines[actual - 1].length > lines[actual - 1].trailingWhitespaceLength
            ? (lines[actual - 1].length - lines[actual - 1].trailingWhitespaceLength)
            : 0;
        out_content = count_content(start, len, out_has_cjk, out_has_space);
        return true;
    };

    const UINT32 orig_lines = m.lineCount;
    size_t last_content = 0;
    bool last_cjk = false, last_space = false;
    if (!inspect_last_line(orig_lines, last_content, last_cjk, last_space)) return;

    const bool cjk_orphan = (text_has_cjk || last_cjk) &&
        (last_content <= 2 || (orig_lines == 2 && total_content >= 7 && last_content * 3 < total_content));
    const bool latin_orphan = !(text_has_cjk || last_cjk) && !last_space && last_content >= 1 && last_content <= 6;
    if (!cjk_orphan && !latin_orphan) return;

    const float min_ratio = (align == DWRITE_TEXT_ALIGNMENT_CENTER) ? 0.54f : 0.62f;
    float lo = std::max(size * 3.0f, max_w * min_ratio);
    float hi = max_w;
    if (lo >= hi - 2.f) return;

    float best_w = max_w;
    for (int it = 0; it < 7; ++it) {
        const float mid = (lo + hi) * 0.5f;
        layout->SetMaxWidth(mid);
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm)) && tm.lineCount <= orig_lines) {
            best_w = mid;
            hi = mid;
        } else {
            lo = mid;
        }
    }

    const float final_w = std::min(max_w, std::ceil(best_w) + 1.f);
    layout->SetMaxWidth(final_w);
    DWRITE_TEXT_METRICS fm{};
    size_t new_last_content = 0;
    bool new_cjk = false, new_space = false;
    if (FAILED(layout->GetMetrics(&fm)) || fm.lineCount != orig_lines ||
        !inspect_last_line(fm.lineCount, new_last_content, new_cjk, new_space) ||
        new_last_content <= last_content) {
        layout->SetMaxWidth(max_w);
    }
}

void Renderer::draw_text(
    std::wstring_view value,
    Rect r,
    float size,
    Color color,
    unsigned weight,
    DWRITE_TEXT_ALIGNMENT align,
    bool mono,
    bool ellipsis,
    bool wrap) {
    if (value.empty() || r.empty() || color.a <= 0.001f) return;
    auto layout = make_text_layout(value, r.w, r.h, size, weight, align, mono, wrap, ellipsis);
    if (!layout) return;
    solid_->SetColor(to_d2d(color));
    ctx_->DrawTextLayout(D2D1::Point2F(r.x, r.y), layout.Get(), solid_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float Renderer::measure_text_width(std::wstring_view value, float size, unsigned weight, bool mono) {
    if (value.empty()) return 0.f;
    auto layout = make_text_layout(value, 2000.f, 100.f, size, weight, DWRITE_TEXT_ALIGNMENT_LEADING, mono, false, false);
    if (!layout) return 0.f;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

void Renderer::ensure_grain_bitmap() {
    if (grain_brush_) return;
    constexpr unsigned N = 256;
    std::vector<uint8_t> pixels(N * N * 4);
    uint32_t seed = 0x12345678u;
    auto next_u8 = [&]() -> int {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 24) & 0xFFu);
    };
    // Deterministic triangular-PDF signed optical dither (eliminates 8-bit radial gradient banding)
    for (unsigned i = 0; i < N * N; ++i) {
        const int tri = next_u8() - next_u8(); // [-255, +255] centered at 0
        const uint8_t a = static_cast<uint8_t>(std::min(255, std::abs(tri)));
        const uint8_t c = tri >= 0 ? 255u : 0u;
        const uint8_t premul = static_cast<uint8_t>((static_cast<unsigned>(c) * a) / 255u);
        pixels[i * 4 + 0] = premul;
        pixels[i * 4 + 1] = premul;
        pixels[i * 4 + 2] = premul;
        pixels[i * 4 + 3] = a;
    }
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    if (SUCCEEDED(ctx_->CreateBitmap(D2D1::SizeU(N, N), pixels.data(), N * 4, props, &grain_bitmap_))) {
        D2D1_BITMAP_BRUSH_PROPERTIES1 bprops = D2D1::BitmapBrushProperties1(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        ctx_->CreateBitmapBrush(grain_bitmap_.Get(), bprops, &grain_brush_);
    }
}

void Renderer::draw_fluid_background(const State& state, const Layout& layout) {
    // 1. Render 4-lobe fluid light field into 480x300 offscreen bitmap via scratch_ context (dirty-checked)
    if (fluid_bitmap_ && scratch_) {
        const float alpha = pal_.fluid_alpha + state.lyrics_progress * (pal_.fluid_lyrics_alpha - pal_.fluid_alpha);
        auto col_diff = [](Color a, Color b) {
            return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
        };
        bool dirty_fluid = !fluid_cache_.valid ||
                           fluid_cache_.light != pal_.light ||
                           col_diff(fluid_cache_.bg, pal_.bg_canvas) > 0.002f ||
                           std::abs(fluid_cache_.alpha - alpha) > 0.004f ||
                           std::abs(state.fluid.clock - fluid_cache_.clock) >= 0.035;
        if (!dirty_fluid) {
            for (size_t i = 0; i < 4; ++i) {
                if (col_diff(fluid_cache_.colors[i], state.fluid.current[i]) > 0.002f) {
                    dirty_fluid = true;
                    break;
                }
            }
        }
        if (dirty_fluid) {
            scratch_->SetTarget(fluid_bitmap_.Get());
            scratch_->SetDpi(96.f, 96.f);
            scratch_->BeginDraw();
            scratch_->SetTransform(D2D1::Matrix3x2F::Identity());
            scratch_->Clear(D2D1::ColorF(pal_.bg_canvas.r, pal_.bg_canvas.g, pal_.bg_canvas.b, 1.f));

            const float w = 480.f, h = 300.f;
            const double t = state.fluid.clock * 0.22;

            struct Lobe { float cx, cy, rad; Color col; };
            Lobe lobes[4] = {
                {static_cast<float>(0.24 + std::sin(t * 1.1) * 0.14), static_cast<float>(0.28 + std::cos(t * 0.9) * 0.14), 0.68f, state.fluid.current[0]},
                {static_cast<float>(0.78 + std::cos(t * 0.85) * 0.14), static_cast<float>(0.26 + std::sin(t * 1.05) * 0.14), 0.62f, state.fluid.current[1]},
                {static_cast<float>(0.54 + std::sin(t * 0.72 + 2.1) * 0.18), static_cast<float>(0.74 + std::cos(t * 0.95) * 0.14), 0.66f, state.fluid.current[2]},
                {static_cast<float>(0.18 + std::cos(t * 0.65 + 1.2) * 0.12), static_cast<float>(0.80 + std::sin(t * 0.8) * 0.12), 0.58f, state.fluid.current[3]},
            };

            auto prev_blend = scratch_->GetPrimitiveBlend();
            scratch_->SetPrimitiveBlend(pal_.light ? D2D1_PRIMITIVE_BLEND_SOURCE_OVER : D2D1_PRIMITIVE_BLEND_ADD);
            for (size_t i = 0; i < 4; ++i) {
                const auto& l = lobes[i];
                D2D1_GRADIENT_STOP stops[2] = {
                    pal_.light
                        ? D2D1_GRADIENT_STOP{0.f, D2D1::ColorF(l.col.r, l.col.g, l.col.b, alpha * 0.72f)}
                        : D2D1_GRADIENT_STOP{0.f, D2D1::ColorF(l.col.r * alpha, l.col.g * alpha, l.col.b * alpha, alpha)},
                    {1.f, D2D1::ColorF(l.col.r, l.col.g, l.col.b, 0.f)},
                };
                float rad = l.rad * std::max(w, h);
                auto& brush = fluid_brushes_[i];
                if (!brush || fluid_cache_.light != pal_.light || fluid_cache_.alpha != alpha ||
                    col_diff(fluid_cache_.colors[i], l.col) > 0.f) {
                    brush.Reset();
                    ComPtr<ID2D1GradientStopCollection> coll;
                    if (SUCCEEDED(scratch_->CreateGradientStopCollection(stops, 2, &coll)) && coll) {
                        scratch_->CreateRadialGradientBrush(
                            D2D1::RadialGradientBrushProperties({0.f, 0.f}, {0.f, 0.f}, rad, rad), coll.Get(), &brush);
                    }
                }
                if (brush) {
                    brush->SetCenter(D2D1::Point2F(l.cx * w, l.cy * h));
                    scratch_->FillRectangle(D2D1::RectF(0.f, 0.f, w, h), brush.Get());
                }
            }
            scratch_->SetPrimitiveBlend(prev_blend);
            const HRESULT hr_fluid = scratch_->EndDraw();
            scratch_->SetTarget(nullptr);

            if (SUCCEEDED(hr_fluid)) {
                fluid_cache_.valid = true;
                fluid_cache_.light = pal_.light;
                fluid_cache_.bg = pal_.bg_canvas;
                fluid_cache_.alpha = alpha;
                fluid_cache_.clock = state.fluid.clock;
                fluid_cache_.colors = state.fluid.current;
            }
        }

        ctx_->DrawBitmap(fluid_bitmap_.Get(), D2D1::RectF(0.f, 0.f, layout.width, layout.height),
                         1.f, D2D1_INTERPOLATION_MODE_LINEAR);
    } else {
        ctx_->Clear(D2D1::ColorF(pal_.bg_canvas.r, pal_.bg_canvas.g, pal_.bg_canvas.b, 1.f));
    }

    // 2. Ambient radial veil (cached gradient brush across frames with same size & palette)
    {
        auto col_same = [](Color a, Color b) {
            return std::abs(a.r - b.r) < 0.001f && std::abs(a.g - b.g) < 0.001f &&
                   std::abs(a.b - b.b) < 0.001f && std::abs(a.a - b.a) < 0.001f;
        };
        if (!veil_brush_ || std::abs(veil_w_ - layout.width) > 0.5f || std::abs(veil_h_ - layout.height) > 0.5f ||
            !col_same(veil_center_, pal_.veil_center) || !col_same(veil_edge_, pal_.veil_edge)) {
            veil_brush_.Reset();
            D2D1_GRADIENT_STOP stops[2] = {
                {0.f, D2D1::ColorF(pal_.veil_center.r, pal_.veil_center.g, pal_.veil_center.b, pal_.veil_center.a)},
                {1.f, D2D1::ColorF(pal_.veil_edge.r, pal_.veil_edge.g, pal_.veil_edge.b, pal_.veil_edge.a)},
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &coll)) && coll) {
                ctx_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(
                        D2D1::Point2F(layout.width * 0.5f, layout.height * 0.34f),
                        D2D1::Point2F(0.f, 0.f),
                        layout.width * 0.72f,
                        layout.height * 0.72f),
                    coll.Get(), &veil_brush_);
            }
            veil_w_ = layout.width;
            veil_h_ = layout.height;
            veil_center_ = pal_.veil_center;
            veil_edge_ = pal_.veil_edge;
        }
        if (veil_brush_) ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), veil_brush_.Get());
    }

    // 3. Subtle film grain texture
    ensure_grain_bitmap();
    if (grain_brush_) {
        grain_brush_->SetOpacity(pal_.light ? 0.032f : 0.055f);
        ctx_->FillRectangle(D2D1::RectF(0.f, 0.f, layout.width, layout.height), grain_brush_.Get());
    }
}

ComPtr<ID2D1Bitmap1> Renderer::get_lens_map(unsigned w, unsigned h, float radius, float bezel) {
    w = std::max(8u, (w + 7u) & ~7u);
    h = std::max(8u, (h + 7u) & ~7u);
    char keybuf[64]{};
    snprintf(keybuf, sizeof(keybuf), "%ux%u-%.0f-%.0f", w, h, radius, bezel);
    auto it = lens_maps_.find(keybuf);
    if (it != lens_maps_.end()) return it->second;

    std::vector<uint8_t> pixels(size_t(w) * h * 4);
    const float r = std::min({radius, w * 0.5f, h * 0.5f});
    const float hw = w * 0.5f - r;
    const float hh = h * 0.5f - r;

    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            const float px = x + 0.5f - w * 0.5f;
            const float py = y + 0.5f - h * 0.5f;
            const float qx = std::abs(px) - hw;
            const float qy = std::abs(py) - hh;
            const float ox = std::max(qx, 0.f);
            const float oy = std::max(qy, 0.f);
            const float out_len = std::hypot(ox, oy);
            const float sdf = out_len + std::min(std::max(qx, qy), 0.f) - r;
            float dx = 0.f, dy = 0.f;
            if (sdf < 0.f) {
                float nx = 0.f, ny = 0.f;
                const float sx = px >= 0.f ? 1.f : -1.f;
                const float sy = py >= 0.f ? 1.f : -1.f;
                if (out_len > 0.0001f) {
                    nx = -sx * (ox / out_len);
                    ny = -sy * (oy / out_len);
                } else if (qx > qy) {
                    nx = -sx;
                } else {
                    ny = -sy;
                }
                if (-sdf < bezel) {
                    // Authentic convex Liquid Glass meniscus refraction: strong optical edge magnification tapering smoothly into glass core
                    const float t = std::clamp(-sdf / bezel, 0.001f, 1.f);
                    const float u = 1.f - t;
                    const float denom = std::max(0.20f, std::pow(1.f - std::pow(u, 4.f), 0.72f));
                    const float mag = std::min(1.f, (std::pow(u, 1.85f) / denom) * 0.92f + 0.04f);
                    dx = nx * mag;
                    dy = ny * mag;
                } else {
                    // Subtle interior convex lens dome magnification across the clear glass body
                    const float rx = std::clamp(px / std::max(1.f, w * 0.5f), -1.f, 1.f);
                    const float ry = std::clamp(py / std::max(1.f, h * 0.5f), -1.f, 1.f);
                    dx = -rx * 0.055f;
                    dy = -ry * 0.055f;
                }
            }
            const size_t idx = (size_t(y) * w + x) * 4;
            // BGRA byte order: B=128, G=dy, R=dx, A=255
            pixels[idx + 0] = 128;
            pixels[idx + 1] = static_cast<uint8_t>(std::clamp(int(std::lround(128.f + dy * 127.f)), 0, 255));
            pixels[idx + 2] = static_cast<uint8_t>(std::clamp(int(std::lround(128.f + dx * 127.f)), 0, 255));
            pixels[idx + 3] = 255;
        }
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    ComPtr<ID2D1Bitmap1> bmp;
    if (SUCCEEDED(ctx_->CreateBitmap(D2D1::SizeU(w, h), pixels.data(), w * 4, props, &bmp))) {
        if (lens_maps_.size() >= 64) lens_maps_.erase(lens_maps_.begin());
        lens_maps_[keybuf] = bmp;
    }
    return bmp;
}

void Renderer::draw_soft_shadow(Rect r, float radius, float blur_radius, float dy, float opacity) {
    if (r.empty() || opacity <= 0.001f) return;
    const float rad = std::max(0.f, std::min(radius, std::min(r.w, r.h) * .5f));
    const ShadowKey key{static_cast<int>(std::floor(rad * 2.f)),
                        std::max(2, static_cast<int>(std::lround(blur_radius * .64f)))};
    const float cr = key.first * .5f;
    const float sigma = key.second * .5f;
    const float pad = std::ceil(sigma * 3.f);
    const float corner = cr + pad;
    const unsigned side = std::min(512u, static_cast<unsigned>(std::ceil(corner * 2.f + 2.f)));
    if (std::abs(r.w - r.h) < 1.f && rad >= r.w * 0.49f && side > 128u) {
        auto cit = circle_shadow_cache_.find(key);
        if (cit == circle_shadow_cache_.end()) {
            const float outer = cr + pad;
            D2D1_GRADIENT_STOP stops[9]{};
            for (int i = 0; i < 9; ++i) {
                const float pos = (i == 0) ? 0.f : std::clamp((cr - sigma * 2.f + (static_cast<float>(i - 1) / 7.f) * (pad + sigma * 2.f)) / outer, 0.f, 1.f);
                const float dist = pos * outer - cr;
                const float a = std::clamp(0.5f * std::erfc(dist / (sigma * 1.41421356f)), 0.f, 1.f);
                stops[i] = {pos, D2D1::ColorF(0.f, 0.f, 0.f, i == 8 ? 0.f : a)};
            }
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1RadialGradientBrush> br;
            if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 9, &coll)) &&
                SUCCEEDED(ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1.f, 1.f), coll.Get(), &br))) {
                if (circle_shadow_cache_.size() >= 16) circle_shadow_cache_.erase(circle_shadow_cache_.begin());
                cit = circle_shadow_cache_.emplace(key, br).first;
                ++shadow_builds_;
            }
        }
        if (cit != circle_shadow_cache_.end() && cit->second) {
            const float outer = cr + pad;
            cit->second->SetCenter({r.cx(), r.cy() + dy});
            cit->second->SetRadiusX(outer);
            cit->second->SetRadiusY(outer);
            cit->second->SetOpacity(std::clamp(opacity, 0.f, 1.f));
            ctx_->FillEllipse(D2D1::Ellipse({r.cx(), r.cy() + dy}, outer, outer), cit->second.Get());
            return;
        }
    }
    auto it = shadow_cache_.find(key);
    if (it == shadow_cache_.end()) {
        // Evaluate the Gaussian falloff once; large vinyl masks then use a cheap lookup.
        static const auto coverage = [] {
            std::array<uint8_t, 1025> values{};
            for (size_t i = 0; i < values.size(); ++i) {
                const float distance = (static_cast<float>(i) - 512.f) / 128.f;
                values[i] = static_cast<uint8_t>(std::lround(127.5f * std::erfc(distance / 1.41421356f)));
            }
            return values;
        }();
        std::vector<uint32_t> pixels(static_cast<size_t>(side) * side);
        const float center = side * .5f;
        for (unsigned y = 0; y < side; ++y) {
            for (unsigned x = 0; x < side; ++x) {
                const float qx = std::abs(x + .5f - center) - 1.f;
                const float qy = std::abs(y + .5f - center) - 1.f;
                const float ax = std::max(qx, 0.f), ay = std::max(qy, 0.f);
                const float distance = std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.f) - cr;
                const auto sample = static_cast<size_t>(std::clamp(distance * (128.f / sigma) + 512.5f, 0.f, 1024.f));
                pixels[static_cast<size_t>(y) * side + x] = static_cast<uint32_t>(coverage[sample]) << 24;
            }
        }
        ComPtr<ID2D1Bitmap1> bitmap;
        auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (FAILED(ctx_->CreateBitmap(D2D1::SizeU(side, side), pixels.data(), side * 4, properties, &bitmap))) return;
        while (shadow_cache_.size() >= 48) {
            shadow_cache_.erase(shadow_lru_.front());
            shadow_lru_.pop_front();
        }
        shadow_lru_.push_back(key);
        it = shadow_cache_.emplace(key, CachedShadow{bitmap, std::prev(shadow_lru_.end())}).first;
        ++shadow_builds_;
    } else {
        shadow_lru_.splice(shadow_lru_.end(), shadow_lru_, it->second.lru_it);
    }
    const float source[] = {0.f, corner, corner + 2.f, static_cast<float>(side)};
    const float dx[] = {r.x - pad, r.x + cr, r.right() - cr, r.right() + pad};
    const float dy_pos[] = {r.y + dy - pad, r.y + dy + cr, r.bottom() + dy - cr, r.bottom() + dy + pad};
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            if (dx[x + 1] <= dx[x] || dy_pos[y + 1] <= dy_pos[y]) continue;
            const auto src = D2D1::RectF(source[x], source[y], source[x + 1], source[y + 1]);
            ctx_->DrawBitmap(it->second.bitmap.Get(), D2D1::RectF(dx[x], dy_pos[y], dx[x + 1], dy_pos[y + 1]),
                             std::clamp(opacity, 0.f, 1.f), D2D1_INTERPOLATION_MODE_LINEAR, &src);
        }
    }
}

void Renderer::ensure_glass_brushes() {
    auto& b = glass_brushes_;
    const float accent_diff = std::max({
        std::abs(b.accent_bright.r - pal_.accent_bright.r),
        std::abs(b.accent_bright.g - pal_.accent_bright.g),
        std::abs(b.accent_bright.b - pal_.accent_bright.b),
    });
    if (b.sheen && b.rim && b.spot && b.rim_spot && b.light == pal_.light && accent_diff <= 0.003f) return;
    b = {};
    b.light = pal_.light;
    b.accent_bright = pal_.accent_bright;
    auto linear = [&](std::span<const D2D1_GRADIENT_STOP> stops, ComPtr<ID2D1LinearGradientBrush>& brush) {
        ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), &collection))) {
            ctx_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {1, 1}), collection.Get(), &brush);
        }
    };
    auto radial = [&](Color c, float alpha, float radius, ComPtr<ID2D1RadialGradientBrush>& brush) {
        D2D1_GRADIENT_STOP stops[] = {{0.f, D2D1::ColorF(c.r, c.g, c.b, alpha)}, {1.f, D2D1::ColorF(c.r, c.g, c.b, 0.f)}};
        ComPtr<ID2D1GradientStopCollection> collection;
        if (SUCCEEDED(ctx_->CreateGradientStopCollection(stops, 2, &collection))) {
            ctx_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0, 0}, {0, 0}, radius, radius), collection.Get(), &brush);
        }
    };
    // Subtle overhead studio skylight sheen (clean sculpted obsidian/porcelain glass, zero fake bottom mirror bar)
    D2D1_GRADIENT_STOP sheen[] = {
        {0.00f, D2D1::ColorF(1.f, 0.995f, 0.985f, pal_.light ? 0.44f : 0.095f)},
        {0.28f, D2D1::ColorF(1.f, 0.995f, 0.985f, pal_.light ? 0.09f : 0.018f)},
        {0.58f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
        {1.00f, D2D1::ColorF(1.f, 1.f, 1.f, 0.f)},
    };
    // Refined 1px architectural hairline perimeter rim (matches docked glass & elevated sheets)
    const Color rim_c = pal_.light ? rgba(20, 24, 34) : lerp_color(rgba(255, 255, 255), pal_.accent_bright, 0.14f);
    D2D1_GRADIENT_STOP rim[] = {
        {0.00f, D2D1::ColorF(rim_c.r, rim_c.g, rim_c.b, pal_.light ? 0.105f : 0.18f)},
        {0.34f, D2D1::ColorF(rim_c.r, rim_c.g, rim_c.b, pal_.light ? 0.075f : 0.085f)},
        {0.68f, D2D1::ColorF(rim_c.r, rim_c.g, rim_c.b, pal_.light ? 0.070f : 0.055f)},
        {1.00f, D2D1::ColorF(rim_c.r, rim_c.g, rim_c.b, pal_.light ? 0.095f : 0.11f)},
    };
    linear(sheen, b.sheen);
    linear(rim, b.rim);
    radial(lerp_color(rgba(255, 255, 255), pal_.accent_bright, 0.22f), pal_.light ? 0.18f : 0.12f, 180.f, b.spot);
    radial(lerp_color(rgba(255, 255, 255), pal_.accent_bright, 0.26f), pal_.light ? 0.42f : 0.36f, 150.f, b.rim_spot);
}

bool Renderer::draw_frosted_backdrop(Rect r, float radius, float blur_sd, float sat, float lift) {
    if (r.empty() || !scene_bitmap_ || !blur_fx_ || !crop_fx_ || !factory_) return false;
    ComPtr<ID2D1Image> cur_target;
    ctx_->GetTarget(&cur_target);
    if (cur_target.Get() == scene_bitmap_.Get()) return false;

    const float rad = std::min(radius, std::min(r.w, r.h) * 0.5f);
    ComPtr<ID2D1RoundedRectangleGeometry> clip_geo;
    factory_->CreateRoundedRectangleGeometry(
        D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad), &clip_geo);
    if (!clip_geo) return false;

    const float pad = std::max(18.f, blur_sd * 2.5f);
    const auto sz = scene_bitmap_->GetSize();
    D2D1_VECTOR_4F crop_rect{
        std::max(0.f, r.x - pad),
        std::max(0.f, r.y - pad),
        std::min(sz.width, r.right() + pad),
        std::min(sz.height, r.bottom() + pad),
    };
    if (crop_rect.z <= crop_rect.x + 1.f || crop_rect.w <= crop_rect.y + 1.f) return false;

    ctx_->PushLayer(
        D2D1::LayerParameters(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), clip_geo.Get(),
                              D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
        nullptr);
    crop_fx_->SetInput(0, scene_bitmap_.Get());
    crop_fx_->SetValue(D2D1_CROP_PROP_RECT, crop_rect);
    blur_fx_->SetInputEffect(0, crop_fx_.Get());
    blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blur_sd);
    blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
    ID2D1Effect* glass_src = blur_fx_.Get();
    if (vibrancy_fx_) {
        const float sr = (1.f - sat) * 0.2126f;
        const float sg = (1.f - sat) * 0.7152f;
        const float sb = (1.f - sat) * 0.0722f;
        const D2D1_MATRIX_5X4_F vm = D2D1::Matrix5x4F(
            sr + sat, sr, sr, 0.f,
            sg, sg + sat, sg, 0.f,
            sb, sb, sb + sat, 0.f,
            0.f, 0.f, 0.f, 1.f,
            lift, lift, lift, 0.f);
        vibrancy_fx_->SetInputEffect(0, blur_fx_.Get());
        vibrancy_fx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, vm);
        glass_src = vibrancy_fx_.Get();
    }
    ctx_->DrawImage(glass_src);
    if (vibrancy_fx_) vibrancy_fx_->SetInputEffect(0, nullptr);
    blur_fx_->SetInputEffect(0, nullptr);
    crop_fx_->SetInput(0, nullptr);
    ctx_->PopLayer();
    return true;
}

void Renderer::draw_liquid_glass(Rect r, const GlassStyle& style, const State& state, bool allow_refract) {
    if (r.empty()) return;
    const float rad = style.pill ? std::min(r.w, r.h) * 0.5f : std::min(style.radius, std::min(r.w, r.h) * 0.5f);

    // 1. Soft multi-layer ambient drop shadow suspending the crystal surface
    const bool button = !allow_refract && !style.heavy_pop;
    const float shadow_scale = pal_.light ? .58f : 1.f;
    if (!button) {
        draw_soft_shadow(r, rad, style.heavy_pop ? 32.f : 24.f,
                         style.heavy_pop ? 11.f : 7.f, (style.heavy_pop ? .38f : .26f) * shadow_scale);
        draw_soft_shadow(r.inset(2.f, 1.f), rad, style.heavy_pop ? 10.f : 8.f,
                         3.f, (style.heavy_pop ? .18f : .12f) * shadow_scale);
    }

    // Dashboard mode: unified Liquid Ambient Glass for heavy popovers (queue/volume/signal chain/search/toast)
    if (state.amber_dashboard) {
        const Color base = style.tint.a > 0.01f ? style.tint : pal_.pop_tint;
        const bool blurred = style.heavy_pop && draw_frosted_backdrop(
            r, rad, std::max(22.f, style.blur), pal_.light ? 1.34f : 1.50f, pal_.light ? 0.032f : 0.044f);
        const Color pop_bg{base.r, base.g, base.b, blurred ? (pal_.light ? .74f : .62f) : (pal_.light ? .92f : .86f)};
        const auto rr = D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad);
        fill_rect(r, pop_bg, rad);
        if (dashboard_surface_.dock_gloss) {
            dashboard_surface_.dock_gloss->SetStartPoint({0.f, r.y});
            dashboard_surface_.dock_gloss->SetEndPoint({0.f, r.bottom()});
            dashboard_surface_.dock_gloss->SetOpacity(pal_.light ? .72f : .80f);
            ctx_->FillRoundedRectangle(rr, dashboard_surface_.dock_gloss.Get());
            dashboard_surface_.dock_gloss->SetOpacity(1.f);
        }
        if (style.heavy_pop && r.w > 24.f && r.h > 24.f) {
            const Rect inner = r.inset(1.3f, 1.3f);
            const float inner_r = std::max(0.f, rad - 1.3f);
            stroke_rect(inner,
                pal_.light ? rgba(0xff, 0xff, 0xff, .38f) : rgba(0xff, 0xff, 0xff, .055f),
                inner_r, .85f);
        }
        if (dashboard_surface_.dock_rim) {
            dashboard_surface_.dock_rim->SetStartPoint({r.x, r.y});
            dashboard_surface_.dock_rim->SetEndPoint({r.right(), r.bottom()});
            const Rect rim = r.inset(.5f, .5f);
            ctx_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rim.x, rim.y, rim.right(), rim.bottom()), rad, rad),
                dashboard_surface_.dock_rim.Get(), 1.f);
        } else {
            const Color rim_base = pal_.light
                ? pal_.ink_primary
                : lerp_color(rgba(0xff, 0xff, 0xff), pal_.accent_bright, .18f);
            const Color pop_rim{rim_base.r, rim_base.g, rim_base.b, pal_.light ? .09f : .16f};
            stroke_rect(r.inset(.5f, .5f), pop_rim, rad, 1.f);
        }
        if (r.w > rad * 2.f + 12.f) {
            const float sx0 = r.x + rad * .72f;
            const float sx1 = r.right() - rad * .72f;
            if (dashboard_surface_.dock_sheen) {
                dashboard_surface_.dock_sheen->SetStartPoint({sx0, r.y + .9f});
                dashboard_surface_.dock_sheen->SetEndPoint({sx1, r.y + .9f});
                ctx_->FillRectangle(D2D1::RectF(sx0, r.y + .55f, sx1, r.y + 1.55f), dashboard_surface_.dock_sheen.Get());
            } else {
                fill_rect({sx0, r.y + .75f, sx1 - sx0, 1.f},
                    pal_.light ? rgba(0xff, 0xff, 0xff, .86f) : rgba(0xff, 0xff, 0xff, .16f));
            }
            if (style.heavy_pop && dashboard_surface_.dock_caustic && sx1 > sx0 + 24.f) {
                dashboard_surface_.dock_caustic->SetStartPoint({sx0, r.bottom() - 1.2f});
                dashboard_surface_.dock_caustic->SetEndPoint({sx1, r.bottom() - 1.2f});
                dashboard_surface_.dock_caustic->SetOpacity(.78f);
                ctx_->FillRectangle(D2D1::RectF(sx0, r.bottom() - 2.0f, sx1, r.bottom() - .55f),
                    dashboard_surface_.dock_caustic.Get());
                dashboard_surface_.dock_caustic->SetOpacity(1.f);
            }
        }
        return;
    }

    // Fast direct-fill glass path for small interactive pills
    const bool use_backdrop_blur = allow_refract || style.heavy_pop;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad);

    if (use_backdrop_blur) {
        ComPtr<ID2D1RoundedRectangleGeometry> clip_geo;
        factory_->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), rad, rad), &clip_geo);

        ctx_->PushLayer(
            D2D1::LayerParameters(D2D1::RectF(r.x, r.y, r.right(), r.bottom()), clip_geo.Get(),
                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
            nullptr);

        // 2. Real cropped backdrop blur + optical vibrancy lift + Snell curved-lens displacement
        ComPtr<ID2D1Image> cur_target;
        ctx_->GetTarget(&cur_target);
        bool can_sample_scene = scene_bitmap_ && blur_fx_ && crop_fx_ && (cur_target.Get() != scene_bitmap_.Get());
        if (can_sample_scene) {
            const float pad = std::max(12.f, style.blur * 2.5f + style.refract_scale);
            auto sz = scene_bitmap_->GetSize();
            D2D1_VECTOR_4F crop_rect{
                std::max(0.f, r.x - pad),
                std::max(0.f, r.y - pad),
                std::min(sz.width, r.right() + pad),
                std::min(sz.height, r.bottom() + pad),
            };
            if (crop_rect.z > crop_rect.x + 1.f && crop_rect.w > crop_rect.y + 1.f) {
            crop_fx_->SetInput(0, scene_bitmap_.Get());
            crop_fx_->SetValue(D2D1_CROP_PROP_RECT, crop_rect);

            blur_fx_->SetInputEffect(0, crop_fx_.Get());
            blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, style.blur);
            blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            blur_fx_->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);

            ID2D1Effect* glass_src = blur_fx_.Get();
            if (vibrancy_fx_) {
                const float s = pal_.light ? 1.36f : 1.46f;
                const float sr = (1.f - s) * 0.2126f;
                const float sg = (1.f - s) * 0.7152f;
                const float sb = (1.f - s) * 0.0722f;
                const float lift = pal_.light ? 0.045f : 0.035f;
                const D2D1_MATRIX_5X4_F vm = D2D1::Matrix5x4F(
                    sr + s, sr, sr, 0.f,
                    sg, sg + s, sg, 0.f,
                    sb, sb, sb + s, 0.f,
                    0.f, 0.f, 0.f, 1.f,
                    lift, lift, lift, 0.f);
                vibrancy_fx_->SetInputEffect(0, blur_fx_.Get());
                vibrancy_fx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, vm);
                glass_src = vibrancy_fx_.Get();
            }

            if (allow_refract && style.refract_scale > 0.5f && disp_fx_ && scale_fx_) {
                unsigned mw = static_cast<unsigned>(std::clamp(r.w, 64.f, 320.f));
                unsigned mh = static_cast<unsigned>(std::clamp(r.h, 36.f, 160.f));
                float map_rad = rad * (float(mh) / std::max(1.f, r.h));
                auto lens = get_lens_map(mw, mh, map_rad, std::min(24.f, std::min(mw, mh) * 0.36f));
                if (lens) {
                    const auto lsz = lens->GetSize();
                    const float lw = std::max(1.f, lsz.width);
                    const float lh = std::max(1.f, lsz.height);
                    D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Scale(r.w / lw, r.h / lh) *
                                          D2D1::Matrix3x2F::Translation(r.x, r.y);
                    scale_fx_->SetInput(0, lens.Get());
                    scale_fx_->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, m);
                    disp_fx_->SetInputEffect(0, glass_src);
                    disp_fx_->SetInputEffect(1, scale_fx_.Get());
                    disp_fx_->SetValue(D2D1_DISPLACEMENTMAP_PROP_SCALE, style.refract_scale);
                    disp_fx_->SetValue(D2D1_DISPLACEMENTMAP_PROP_X_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_R);
                    disp_fx_->SetValue(D2D1_DISPLACEMENTMAP_PROP_Y_CHANNEL_SELECT, D2D1_CHANNEL_SELECTOR_G);
                    ctx_->DrawImage(disp_fx_.Get());
                    scale_fx_->SetInput(0, nullptr);
                    disp_fx_->SetInputEffect(0, nullptr);
                    disp_fx_->SetInputEffect(1, nullptr);
                } else {
                    ctx_->DrawImage(glass_src);
                }
            } else {
                ctx_->DrawImage(glass_src);
            }
            if (vibrancy_fx_) vibrancy_fx_->SetInputEffect(0, nullptr);
            blur_fx_->SetInputEffect(0, nullptr);
            crop_fx_->SetInput(0, nullptr);
            }
        }

        // 3. Translucent crystal glass body tint
        fill_rect(r, style.tint, 0.f);
    } else {
        fill_rect(r, style.tint, rad);
    }

    ensure_glass_brushes();
    auto& brushes = glass_brushes_;
    if (brushes.sheen) {
        brushes.sheen->SetOpacity(button ? .54f : (style.heavy_pop ? .78f : .92f));
        brushes.sheen->SetStartPoint(D2D1::Point2F(r.x, r.y));
        brushes.sheen->SetEndPoint(D2D1::Point2F(r.x, r.bottom()));
        if (use_backdrop_blur) ctx_->FillRectangle(rr.rect, brushes.sheen.Get());
        else ctx_->FillRoundedRectangle(rr, brushes.sheen.Get());
    }
    if (brushes.spot && state.mouse_x >= r.x - 190.f && state.mouse_x <= r.right() + 190.f &&
        state.mouse_y >= r.y - 190.f && state.mouse_y <= r.bottom() + 190.f) {
        brushes.spot->SetCenter(D2D1::Point2F(state.mouse_x, state.mouse_y));
        brushes.spot->SetOpacity(button ? .36f : .68f);
        if (use_backdrop_blur) ctx_->FillRectangle(rr.rect, brushes.spot.Get());
        else ctx_->FillRoundedRectangle(rr, brushes.spot.Get());
    }
    if (use_backdrop_blur) ctx_->PopLayer();
    const auto rim_rect = D2D1::RoundedRect(D2D1::RectF(r.x + 0.5f, r.y + 0.5f, r.right() - 0.5f, r.bottom() - 0.5f), rad, rad);
    if (brushes.rim) {
        brushes.rim->SetOpacity(button ? .75f : .95f);
        brushes.rim->SetStartPoint(D2D1::Point2F(r.x, r.y));
        brushes.rim->SetEndPoint(D2D1::Point2F(r.right(), r.bottom()));
        ctx_->DrawRoundedRectangle(rim_rect, brushes.rim.Get(), 1.0f);
    }
    if (brushes.rim_spot && state.mouse_x >= r.x - 150.f && state.mouse_x <= r.right() + 150.f &&
        state.mouse_y >= r.y - 150.f && state.mouse_y <= r.bottom() + 150.f) {
        brushes.rim_spot->SetCenter(D2D1::Point2F(state.mouse_x, state.mouse_y));
        brushes.rim_spot->SetOpacity(button ? .42f : .76f);
        ctx_->DrawRoundedRectangle(rim_rect, brushes.rim_spot.Get(), 1.15f);
    }
}

void Renderer::draw_icon(Icon icon, Rect box, Color color, float stroke_w, Color fill) {
    D2D1_MATRIX_3X2_F prev;
    ctx_->GetTransform(&prev);
    float s = std::min(box.w, box.h) / 24.f;
    float ox = box.x + (box.w - 24.f * s) * 0.5f;
    float oy = box.y + (box.h - 24.f * s) * 0.5f;
    ctx_->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(ox, oy) * prev);

    auto stroke_geo = [&](ID2D1PathGeometry* g, float w = -1.f, Color c = Color{0.f, 0.f, 0.f, -1.f}) {
        if (!g) return;
        const Color col = c.a < 0.f ? color : c;
        if (col.a <= 0.001f) return;
        solid_->SetColor(to_d2d(col));
        ctx_->DrawGeometry(g, solid_.Get(), w > 0.f ? w : stroke_w, round_stroke_.Get());
    };
    auto fill_geo = [&](ID2D1PathGeometry* g, Color c) {
        if (!g || c.a <= 0.001f) return;
        solid_->SetColor(to_d2d(c));
        ctx_->FillGeometry(g, solid_.Get());
    };
    auto cached_path = [&](unsigned sub, auto&& fn) -> ID2D1PathGeometry* {
        const uint32_t key = 200u + static_cast<uint32_t>(icon) * 4u + sub;
        auto& bucket = icon_geos_[key];
        if (!bucket.empty()) return bucket[0].Get();
        ComPtr<ID2D1PathGeometry> g;
        factory_->CreatePathGeometry(&g);
        ComPtr<ID2D1GeometrySink> sink;
        if (g && SUCCEEDED(g->Open(&sink))) {
            fn(sink.Get());
            sink->Close();
        }
        bucket.push_back(g);
        return g.Get();
    };

    switch (icon) {
    case Icon::density_compact:
    case Icon::density_comfortable: {
        const float spacing = icon == Icon::density_compact ? 5.f : 8.f;
        for (int i = -1; i <= 1; ++i) {
            const float y = 12.f + i * spacing;
            draw_line(4.f, y, 20.f, y, color, stroke_w);
        }
        break;
    }
    case Icon::settings: {
        // Refined 8-tooth modern precision gear with smooth beveled crowns
        auto* gear = cached_path(0u, [](ID2D1GeometrySink* k) {
            constexpr float r_in = 6.9f, r_out = 9.4f;
            constexpr float pi = 3.14159265f;
            auto pt = [](float r, float a) { return D2D1::Point2F(12.f + std::cos(a) * r, 12.f + std::sin(a) * r); };
            constexpr int teeth = 8;
            const float step = 2.f * pi / teeth;
            for (int i = 0; i < teeth; ++i) {
                const float base = i * step - pi * .5f;
                const float a0 = base - step * .18f;
                const float a1 = base + step * .18f;
                const float a2 = base + step * .30f;
                const float a3 = base + step * .70f;
                const float a4 = base + step * .82f;
                if (i == 0) k->BeginFigure(pt(r_out, a0), D2D1_FIGURE_BEGIN_HOLLOW);
                else k->AddLine(pt(r_out, a0));
                k->AddArc(D2D1::ArcSegment(pt(r_out, a1), D2D1::SizeF(r_out, r_out), 0.f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->AddLine(pt(r_in, a2));
                k->AddArc(D2D1::ArcSegment(pt(r_in, a3), D2D1::SizeF(r_in, r_in), 0.f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->AddLine(pt(r_out, a4));
            }
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        stroke_geo(gear, 1.55f);
        stroke_circle(12.f, 12.f, 3.1f, color, 1.55f);
        break;
    }
    case Icon::more:
        fill_circle(5.f, 12.f, 1.5f, color);
        fill_circle(12.f, 12.f, 1.5f, color);
        fill_circle(19.f, 12.f, 1.5f, color);
        break;
    case Icon::menu:
        draw_line(5.2f, 7.2f, 18.8f, 7.2f, color, stroke_w);
        draw_line(5.2f, 12.0f, 18.8f, 12.0f, color, stroke_w);
        draw_line(5.2f, 16.8f, 15.6f, 16.8f, color, stroke_w);
        break;
    case Icon::library: {
        // Sleek rounded-cap music library / vinyl rack glyph (two upright spines + gently leaning album)
        draw_line(5.0f, 5.4f, 5.0f, 18.6f, color, 1.85f);
        draw_line(9.6f, 5.4f, 9.6f, 18.6f, color, 1.85f);
        auto* lean = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(14.0f, 6.4f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(14.0f, 5.2f), D2D1::Point2F(15.2f, 5.6f)));
            k->AddLine(D2D1::Point2F(18.6f, 6.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(19.6f, 7.3f), D2D1::Point2F(19.6f, 8.4f)));
            k->AddLine(D2D1::Point2F(19.6f, 17.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(19.6f, 18.6f), D2D1::Point2F(18.6f, 18.6f)));
            k->AddLine(D2D1::Point2F(15.0f, 18.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(14.0f, 18.6f), D2D1::Point2F(14.0f, 17.6f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(lean, Color{color.r, color.g, color.b, color.a * .12f});
        stroke_geo(lean, 1.65f);
        break;
    }
    case Icon::sidebar:
    case Icon::sidebar_expand: {
        // Airy Lucide / SF-Symbols dual-pane left sidebar glyph ([|<] collapse / [|>] expand)
        const bool collapse = (icon == Icon::sidebar);
        stroke_rect({3.2f, 4.4f, 17.6f, 15.2f}, color, 3.6f, 1.5f);
        draw_line(9.2f, 4.8f, 9.2f, 19.2f, color, 1.4f);
        fill_rect({4.0f, 5.2f, 4.4f, 13.6f}, Color{color.r, color.g, color.b, color.a * .15f}, 2.0f);
        auto* chev = cached_path(collapse ? 1u : 0u, [collapse](ID2D1GeometrySink* k) {
            if (collapse) {
                k->BeginFigure(D2D1::Point2F(16.4f, 9.4f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(13.6f, 12.0f));
                k->AddLine(D2D1::Point2F(16.4f, 14.6f));
            } else {
                k->BeginFigure(D2D1::Point2F(13.6f, 9.4f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(16.4f, 12.0f));
                k->AddLine(D2D1::Point2F(13.6f, 14.6f));
            }
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(chev, 1.55f);
        break;
    }
    case Icon::sidebar_right:
    case Icon::sidebar_right_expand: {
        // Minimal open-air right-drawer dock chevron + edge bar (›| collapse right / ‹| expand from right; zero clunky box)
        const bool collapse = (icon == Icon::sidebar_right);
        draw_line(18.0f, 5.2f, 18.0f, 18.8f, Color{color.r, color.g, color.b, color.a * .82f}, 1.75f);
        auto* chev = cached_path(collapse ? 1u : 0u, [collapse](ID2D1GeometrySink* k) {
            if (collapse) {
                k->BeginFigure(D2D1::Point2F(6.2f, 7.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(11.4f, 12.0f));
                k->AddLine(D2D1::Point2F(6.2f, 16.8f));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
                k->BeginFigure(D2D1::Point2F(11.6f, 8.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(15.0f, 12.0f));
                k->AddLine(D2D1::Point2F(11.6f, 15.4f));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
            } else {
                k->BeginFigure(D2D1::Point2F(14.0f, 7.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(8.8f, 12.0f));
                k->AddLine(D2D1::Point2F(14.0f, 16.8f));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
                k->BeginFigure(D2D1::Point2F(8.6f, 8.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(5.2f, 12.0f));
                k->AddLine(D2D1::Point2F(8.6f, 15.4f));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
            }
        });
        stroke_geo(chev, 1.7f);
        break;
    }
    case Icon::coverflow: {
        // Refined 3-card stacked CoverFlow carousel: clean center sleeve with tucked-behind left and right cards
        const bool active = fill.a > 0.001f;
        const float sw = active ? 1.58f : 1.48f;
        if (active) {
            fill_rect({6.667f, 6.0f, 10.666f, 12.0f}, fill, 1.6f);
        }
        stroke_rect({6.667f, 6.0f, 10.666f, 12.0f}, color, 1.6f, sw);
        const Color wing_col{color.r, color.g, color.b, color.a * (active ? .78f : .72f)};
        auto* left_card = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(6.4f, 8.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.3f, 8.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(3.333f, 8.0f), D2D1::Point2F(3.333f, 9.0f)));
            k->AddLine(D2D1::Point2F(3.333f, 15.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(3.333f, 16.0f), D2D1::Point2F(4.3f, 16.0f)));
            k->AddLine(D2D1::Point2F(6.4f, 16.0f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        auto* right_card = cached_path(1u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(17.6f, 8.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.7f, 8.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.667f, 8.0f), D2D1::Point2F(20.667f, 9.0f)));
            k->AddLine(D2D1::Point2F(20.667f, 15.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.667f, 16.0f), D2D1::Point2F(19.7f, 16.0f)));
            k->AddLine(D2D1::Point2F(17.6f, 16.0f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(left_card, 1.42f, wing_col);
        stroke_geo(right_card, 1.42f, wing_col);
        break;
    }
    case Icon::grid: {
        // Airy refined 2x2 rounded album wall frames (light architectural stroke + whisper duotone tint when active)
        const bool active = fill.a > 0.001f;
        const float sw = active ? 1.56f : 1.46f;
        if (active) {
            fill_rect({4.0f, 4.0f, 6.4f, 6.4f}, fill, 1.4f);
            fill_rect({13.6f, 4.0f, 6.4f, 6.4f}, fill, 1.4f);
            fill_rect({4.0f, 13.6f, 6.4f, 6.4f}, fill, 1.4f);
            fill_rect({13.6f, 13.6f, 6.4f, 6.4f}, fill, 1.4f);
        }
        stroke_rect({4.0f, 4.0f, 6.4f, 6.4f}, color, 1.4f, sw);
        stroke_rect({13.6f, 4.0f, 6.4f, 6.4f}, color, 1.4f, sw);
        stroke_rect({4.0f, 13.6f, 6.4f, 6.4f}, color, 1.4f, sw);
        stroke_rect({13.6f, 13.6f, 6.4f, 6.4f}, color, 1.4f, sw);
        break;
    }
    case Icon::queue: {
        // Harmonious Hi-Fi Up-Next glyph: crisp top-left play badge paired with evenly spaced horizontal track bars
        auto* tri = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.4f, 5.4f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.4f, 4.4f), D2D1::Point2F(5.3f, 4.9f)));
            k->AddLine(D2D1::Point2F(8.6f, 6.7f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(9.4f, 7.2f), D2D1::Point2F(8.6f, 7.7f)));
            k->AddLine(D2D1::Point2F(5.3f, 9.5f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.4f, 10.0f), D2D1::Point2F(4.4f, 9.0f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(tri, color);
        draw_line(11.8f, 7.2f, 19.6f, 7.2f, color, 1.65f);
        draw_line(4.4f, 12.6f, 19.6f, 12.6f, color, 1.65f);
        draw_line(4.4f, 17.8f, 16.2f, 17.8f, color, 1.65f);
        break;
    }
    case Icon::play: {
        // Optical-centered rounded-corner Play glyph
        auto* tri = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(7.6f, 6.4f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(7.6f, 4.5f), D2D1::Point2F(9.3f, 5.4f)));
            k->AddLine(D2D1::Point2F(18.6f, 10.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.2f, 12.0f), D2D1::Point2F(18.6f, 13.1f)));
            k->AddLine(D2D1::Point2F(9.3f, 18.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(7.6f, 19.5f), D2D1::Point2F(7.6f, 17.6f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(tri, color);
        break;
    }
    case Icon::pause:
        fill_rect({6.6f, 4.8f, 3.8f, 14.4f}, color, 1.85f);
        fill_rect({13.6f, 4.8f, 3.8f, 14.4f}, color, 1.85f);
        break;
    case Icon::prev: {
        // Classic unmistakable solid skip-previous: sleek rounded stop bar + optical rounded triangle
        fill_rect({4.8f, 5.6f, 2.3f, 12.8f}, color, 1.15f);
        auto* tri = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(19.0f, 6.8f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(19.0f, 5.2f), D2D1::Point2F(17.5f, 6.0f)));
            k->AddLine(D2D1::Point2F(9.4f, 10.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(8.0f, 12.0f), D2D1::Point2F(9.4f, 13.1f)));
            k->AddLine(D2D1::Point2F(17.5f, 18.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(19.0f, 18.8f), D2D1::Point2F(19.0f, 17.2f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(tri, color);
        break;
    }
    case Icon::next: {
        // Classic unmistakable solid skip-next: optical rounded triangle + sleek rounded stop bar
        fill_rect({16.9f, 5.6f, 2.3f, 12.8f}, color, 1.15f);
        auto* tri = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(5.0f, 6.8f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(5.0f, 5.2f), D2D1::Point2F(6.5f, 6.0f)));
            k->AddLine(D2D1::Point2F(14.6f, 10.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(16.0f, 12.0f), D2D1::Point2F(14.6f, 13.1f)));
            k->AddLine(D2D1::Point2F(6.5f, 18.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(5.0f, 18.8f), D2D1::Point2F(5.0f, 17.2f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(tri, color);
        break;
    }
    case Icon::shuffle: {
        // Refined symmetrical acoustic shuffle S-curves with crisp optical crossing gap & compact arrowheads
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            // Top-left to bottom-right continuous S-ribbon
            k->BeginFigure(D2D1::Point2F(4.2f, 7.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(6.4f, 7.6f));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.0f, 7.6f), D2D1::Point2F(12.2f, 16.4f), D2D1::Point2F(16.2f, 16.4f)));
            k->AddLine(D2D1::Point2F(19.4f, 16.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            // Bottom-left to top-right underpass with clean breathing gap at crossing
            k->BeginFigure(D2D1::Point2F(4.2f, 16.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(6.4f, 16.4f));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(8.0f, 16.4f), D2D1::Point2F(9.1f, 15.1f), D2D1::Point2F(10.0f, 13.7f)));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(12.6f, 10.3f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(13.5f, 8.9f), D2D1::Point2F(14.6f, 7.6f), D2D1::Point2F(16.2f, 7.6f)));
            k->AddLine(D2D1::Point2F(19.4f, 7.6f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            // Compact balanced arrowheads
            k->BeginFigure(D2D1::Point2F(17.3f, 5.5f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.6f, 7.6f));
            k->AddLine(D2D1::Point2F(17.3f, 9.7f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(17.3f, 14.3f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.6f, 16.4f));
            k->AddLine(D2D1::Point2F(17.3f, 18.5f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.6f);
        break;
    }
    case Icon::repeat:
    case Icon::repeat_one: {
        // Sculpted pill-stadium loop with smooth generous arcs & crisp compact directional chevrons
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.6f, 11.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.6f, 10.4f));
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(8.6f, 6.4f), D2D1::SizeF(4.0f, 4.0f), 0.f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            k->AddLine(D2D1::Point2F(19.0f, 6.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(19.4f, 12.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.4f, 13.6f));
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(15.4f, 17.6f), D2D1::SizeF(4.0f, 4.0f), 0.f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            k->AddLine(D2D1::Point2F(5.0f, 17.6f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(16.9f, 4.3f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.2f, 6.4f));
            k->AddLine(D2D1::Point2F(16.9f, 8.5f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(7.1f, 15.5f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.8f, 17.6f));
            k->AddLine(D2D1::Point2F(7.1f, 19.7f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.6f);
        if (icon == Icon::repeat_one) {
            // Crisp minimal "1" centered cleanly inside the stadium loop
            auto* one = cached_path(1u, [](ID2D1GeometrySink* k) {
                k->BeginFigure(D2D1::Point2F(10.8f, 10.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddLine(D2D1::Point2F(12.2f, 9.4f));
                k->AddLine(D2D1::Point2F(12.2f, 14.6f));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            stroke_geo(one, 1.65f);
        }
        break;
    }
    case Icon::order_seq: {
        // Refined minimalist sequential-playback glyph: sleek parallel forward arrows with balanced light tips
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.8f, 8.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(18.6f, 8.6f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(16.4f, 6.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(18.8f, 8.6f));
            k->AddLine(D2D1::Point2F(16.4f, 10.8f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(4.8f, 15.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(18.6f, 15.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);

            k->BeginFigure(D2D1::Point2F(16.4f, 13.2f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(18.8f, 15.4f));
            k->AddLine(D2D1::Point2F(16.4f, 17.6f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.55f);
        break;
    }
    case Icon::heart: {
        auto* h = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(12.f, 19.6f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(6.6f, 16.0f), D2D1::Point2F(3.4f, 13.1f), D2D1::Point2F(3.4f, 9.4f)));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(3.4f, 6.5f), D2D1::Point2F(5.6f, 5.0f), D2D1::Point2F(8.2f, 5.2f)));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.0f, 5.4f), D2D1::Point2F(11.3f, 6.5f), D2D1::Point2F(12.0f, 7.8f)));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(12.7f, 6.5f), D2D1::Point2F(14.0f, 5.4f), D2D1::Point2F(15.8f, 5.2f)));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(18.4f, 5.0f), D2D1::Point2F(20.6f, 6.5f), D2D1::Point2F(20.6f, 9.4f)));
            k->AddBezier(D2D1::BezierSegment(D2D1::Point2F(20.6f, 13.1f), D2D1::Point2F(17.4f, 16.0f), D2D1::Point2F(12.0f, 19.6f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        if (fill.a > 0.001f) fill_geo(h, fill);
        stroke_geo(h, 1.65f);
        break;
    }
    case Icon::vol:
    case Icon::mute: {
        // Sculpted SF-Symbol style acoustic speaker silhouette + geometrically concentric sound waves
        auto* spk = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.2f, 10.4f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.2f, 9.2f), D2D1::Point2F(5.4f, 9.2f)));
            k->AddLine(D2D1::Point2F(7.8f, 9.2f));
            k->AddLine(D2D1::Point2F(11.6f, 6.2f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(12.8f, 5.3f), D2D1::Point2F(12.8f, 6.8f)));
            k->AddLine(D2D1::Point2F(12.8f, 17.2f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(12.8f, 18.7f), D2D1::Point2F(11.6f, 17.8f)));
            k->AddLine(D2D1::Point2F(7.8f, 14.8f));
            k->AddLine(D2D1::Point2F(5.4f, 14.8f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.2f, 14.8f), D2D1::Point2F(4.2f, 13.6f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        if (fill.a > 0.001f) fill_geo(spk, fill);
        else fill_geo(spk, Color{color.r, color.g, color.b, color.a * .14f});
        stroke_geo(spk, 1.6f);
        if (icon == Icon::vol) {
            auto* waves = cached_path(1u, [](ID2D1GeometrySink* k) {
                k->BeginFigure(D2D1::Point2F(15.6f, 9.3f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddArc(D2D1::ArcSegment(D2D1::Point2F(15.6f, 14.7f), D2D1::SizeF(4.0f, 4.0f), 0.f,
                                           D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
                k->BeginFigure(D2D1::Point2F(18.2f, 7.1f), D2D1_FIGURE_BEGIN_HOLLOW);
                k->AddArc(D2D1::ArcSegment(D2D1::Point2F(18.2f, 16.9f), D2D1::SizeF(6.8f, 6.8f), 0.f,
                                           D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                k->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            stroke_geo(waves, 1.6f);
        } else {
            draw_line(15.8f, 9.5f, 20.2f, 14.5f, color, 1.65f);
            draw_line(20.2f, 9.5f, 15.8f, 14.5f, color, 1.65f);
        }
        break;
    }
    case Icon::expand: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(14.2f, 4.8f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.2f, 4.8f));
            k->AddLine(D2D1::Point2F(19.2f, 9.8f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(9.8f, 19.2f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.8f, 19.2f));
            k->AddLine(D2D1::Point2F(4.8f, 14.2f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.7f);
        draw_line(18.8f, 5.2f, 13.8f, 10.2f, color, 1.7f);
        draw_line(5.2f, 18.8f, 10.2f, 13.8f, color, 1.7f);
        break;
    }
    case Icon::fullscreen: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.8f, 9.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.8f, 4.8f));
            k->AddLine(D2D1::Point2F(9.4f, 4.8f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(14.6f, 4.8f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.2f, 4.8f));
            k->AddLine(D2D1::Point2F(19.2f, 9.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(19.2f, 14.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(19.2f, 19.2f));
            k->AddLine(D2D1::Point2F(14.6f, 19.2f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(9.4f, 19.2f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(4.8f, 19.2f));
            k->AddLine(D2D1::Point2F(4.8f, 14.6f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.75f);
        break;
    }
    case Icon::exit_fullscreen: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(9.4f, 4.8f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(9.4f, 9.4f));
            k->AddLine(D2D1::Point2F(4.8f, 9.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(14.6f, 4.8f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(14.6f, 9.4f));
            k->AddLine(D2D1::Point2F(19.2f, 9.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(19.2f, 14.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(14.6f, 14.6f));
            k->AddLine(D2D1::Point2F(14.6f, 19.2f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(4.8f, 14.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(9.4f, 14.6f));
            k->AddLine(D2D1::Point2F(9.4f, 19.2f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.75f);
        break;
    }
    case Icon::signal: {
        // Audiophile Signal Path / Audio Output glyph: precision vertical acoustic wave bars + output node
        draw_line(4.5f, 12.f, 4.5f, 12.f, color, 2.2f);
        draw_line(8.2f, 8.6f, 8.2f, 15.4f, color, 1.85f);
        draw_line(12.0f, 5.2f, 12.0f, 18.8f, color, 1.85f);
        draw_line(15.8f, 8.2f, 15.8f, 15.8f, color, 1.85f);
        draw_line(19.5f, 10.6f, 19.5f, 13.4f, color, 1.85f);
        break;
    }
    case Icon::close:
        draw_line(6.8f, 6.8f, 17.2f, 17.2f, color, 1.75f);
        draw_line(17.2f, 6.8f, 6.8f, 17.2f, color, 1.75f);
        break;
    case Icon::chev_l: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(14.4f, 6.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(9.2f, 12.0f));
            k->AddLine(D2D1::Point2F(14.4f, 17.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.75f);
        break;
    }
    case Icon::chev_r: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(9.6f, 6.6f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(14.8f, 12.0f));
            k->AddLine(D2D1::Point2F(9.6f, 17.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.75f);
        break;
    }
    case Icon::chev_u: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(6.6f, 14.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(12.0f, 9.2f));
            k->AddLine(D2D1::Point2F(17.4f, 14.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 1.75f);
        break;
    }
    case Icon::lyrics: {
        // Clean editorial Lyrics glyph: sleek rounded lyric bubble with two harmonious lyric lines inside (zero chunky quotes)
        auto* bubble = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(7.4f, 4.6f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddLine(D2D1::Point2F(16.6f, 4.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.0f, 4.6f), D2D1::Point2F(20.0f, 8.0f)));
            k->AddLine(D2D1::Point2F(20.0f, 13.2f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.0f, 16.6f), D2D1::Point2F(16.6f, 16.6f)));
            k->AddLine(D2D1::Point2F(10.6f, 16.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(8.4f, 18.6f), D2D1::Point2F(6.2f, 19.4f)));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(6.9f, 17.6f), D2D1::Point2F(7.0f, 16.6f)));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.0f, 16.2f), D2D1::Point2F(4.0f, 13.2f)));
            k->AddLine(D2D1::Point2F(4.0f, 8.0f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(4.0f, 4.6f), D2D1::Point2F(7.4f, 4.6f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(bubble, fill.a > 0.001f ? fill : Color{color.r, color.g, color.b, color.a * .09f});
        stroke_geo(bubble, 1.5f);
        draw_line(7.8f, 9.4f, 16.2f, 9.4f, color, 1.6f);
        draw_line(7.8f, 12.8f, 13.4f, 12.8f, Color{color.r, color.g, color.b, color.a * .76f}, 1.55f);
        break;
    }
    case Icon::plus:
        draw_line(12.f, 5.5f, 12.f, 18.5f, color, 1.55f);
        draw_line(5.5f, 12.f, 18.5f, 12.f, color, 1.55f);
        break;
    case Icon::check: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(5.5f, 12.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(9.7f, 16.6f));
            k->AddLine(D2D1::Point2F(18.5f, 7.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(p, 2.0f);
        break;
    }
    case Icon::search: {
        stroke_circle(10.8f, 10.8f, 5.8f, color, 1.75f);
        draw_line(15.2f, 15.2f, 19.6f, 19.6f, color, 1.85f);
        break;
    }
    case Icon::sort: {
        // Refined Swiss opposing sort arrows with light 1.5f stroke aligned to pixel centers at 18px
        draw_line(7.333f, 5.667f, 7.333f, 16.333f, color, 1.5f);
        draw_line(16.667f, 7.667f, 16.667f, 18.333f, color, 1.5f);
        auto* arrows = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(4.667f, 8.333f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(7.333f, 5.667f));
            k->AddLine(D2D1::Point2F(10.0f, 8.333f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->BeginFigure(D2D1::Point2F(14.0f, 15.667f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(16.667f, 18.333f));
            k->AddLine(D2D1::Point2F(19.333f, 15.667f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(arrows, 1.5f);
        break;
    }
    case Icon::locate: {
        // Airy Apple/SF-Symbol style precision locator reticle: open outer ring, solid focal dot, crisp outward cardinal rays
        stroke_circle(12.f, 12.f, 5.6f, color, 1.65f);
        fill_circle(12.f, 12.f, 2.0f, color);
        draw_line(12.f, 2.6f, 12.f, 5.4f, color, 1.65f);
        draw_line(12.f, 18.6f, 12.f, 21.4f, color, 1.65f);
        draw_line(2.6f, 12.f, 5.4f, 12.f, color, 1.65f);
        draw_line(18.6f, 12.f, 21.4f, 12.f, color, 1.65f);
        break;
    }
    case Icon::sun: {
        stroke_circle(12.f, 12.f, 3.7f, color, 1.55f);
        draw_line(12.f, 2.8f, 12.f, 4.7f, color, 1.55f);
        draw_line(12.f, 19.3f, 12.f, 21.2f, color, 1.55f);
        draw_line(2.8f, 12.f, 4.7f, 12.f, color, 1.55f);
        draw_line(19.3f, 12.f, 21.2f, 12.f, color, 1.55f);
        draw_line(5.5f, 5.5f, 6.85f, 6.85f, color, 1.55f);
        draw_line(17.15f, 17.15f, 18.5f, 18.5f, color, 1.55f);
        draw_line(5.5f, 18.5f, 6.85f, 17.15f, color, 1.55f);
        draw_line(17.15f, 6.85f, 18.5f, 5.5f, color, 1.55f);
        break;
    }
    case Icon::moon: {
        auto* p = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(19.8f, 13.4f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(10.6f, 4.2f), D2D1::SizeF(7.4f, 7.4f), 0.f,
                                       D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(19.8f, 13.4f), D2D1::SizeF(8.0f, 8.0f), 0.f,
                                       D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        stroke_geo(p, 1.55f);
        break;
    }
    case Icon::trash: {
        draw_line(4.2f, 6.4f, 19.8f, 6.4f, color, stroke_w);
        auto* handle = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(9.0f, 6.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(9.0f, 4.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(9.0f, 4.1f), D2D1::Point2F(9.9f, 4.1f)));
            k->AddLine(D2D1::Point2F(14.1f, 4.1f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(15.0f, 4.1f), D2D1::Point2F(15.0f, 4.9f)));
            k->AddLine(D2D1::Point2F(15.0f, 6.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(handle, stroke_w);
        auto* body = cached_path(1u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(6.4f, 6.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddLine(D2D1::Point2F(7.3f, 18.5f));
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(9.0f, 20.1f), D2D1::SizeF(1.7f, 1.7f), 0.f,
                                       D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            k->AddLine(D2D1::Point2F(15.0f, 20.1f));
            k->AddArc(D2D1::ArcSegment(D2D1::Point2F(16.7f, 18.5f), D2D1::SizeF(1.7f, 1.7f), 0.f,
                                       D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            k->AddLine(D2D1::Point2F(17.6f, 6.4f));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
        });
        stroke_geo(body, stroke_w);
        draw_line(10.2f, 10.0f, 10.5f, 16.5f, color, stroke_w * 0.9f);
        draw_line(13.8f, 10.0f, 13.5f, 16.5f, color, stroke_w * 0.9f);
        break;
    }
    case Icon::list: {
        // Minimalist editorial track-list glyph: delicate round bullets + clean equal-weight horizontal bars
        const bool active = fill.a > 0.001f;
        const float lw = active ? 1.62f : 1.48f;
        const float br = active ? 1.05f : 0.95f;
        fill_circle(4.667f, 6.667f, br, color);
        fill_circle(4.667f, 12.0f, br, color);
        fill_circle(4.667f, 17.333f, br, color);
        draw_line(8.667f, 6.667f, 20.0f, 6.667f, color, lw);
        draw_line(8.667f, 12.0f, 20.0f, 12.0f, color, lw);
        draw_line(8.667f, 17.333f, 20.0f, 17.333f, color, lw);
        break;
    }
    case Icon::folder: {
        // Clean rounded folder glyph for importing music directories
        auto* body = cached_path(0u, [](ID2D1GeometrySink* k) {
            k->BeginFigure(D2D1::Point2F(3.4f, 7.2f), D2D1_FIGURE_BEGIN_FILLED);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(3.4f, 5.4f), D2D1::Point2F(5.2f, 5.4f)));
            k->AddLine(D2D1::Point2F(9.1f, 5.4f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(10.1f, 5.4f), D2D1::Point2F(10.7f, 6.2f)));
            k->AddLine(D2D1::Point2F(11.6f, 7.4f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(12.0f, 7.9f), D2D1::Point2F(12.8f, 7.9f)));
            k->AddLine(D2D1::Point2F(18.8f, 7.9f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.6f, 7.9f), D2D1::Point2F(20.6f, 9.7f)));
            k->AddLine(D2D1::Point2F(20.6f, 16.8f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(20.6f, 18.6f), D2D1::Point2F(18.8f, 18.6f)));
            k->AddLine(D2D1::Point2F(5.2f, 18.6f));
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(3.4f, 18.6f), D2D1::Point2F(3.4f, 16.8f)));
            k->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        fill_geo(body, Color{color.r, color.g, color.b, color.a * .12f});
        stroke_geo(body, 1.65f);
        break;
    }
    default:
        break;
    }

    ctx_->SetTransform(prev);
}

void Renderer::draw_eq_bars(Rect box, float phase, bool active, Color color) {
    const float bw = 2.2f;
    const float gap = 2.2f;
    const float total_w = bw * 3.f + gap * 2.f;
    const float x0 = box.cx() - total_w * 0.5f;
    const float base_h[3] = {5.5f, 11.f, 7.5f};
    const float paused_h[3] = {4.5f, 9.0f, 6.0f};
    const float offsets[3] = {0.f, 1.4f, 2.8f};

    for (int i = 0; i < 3; ++i) {
        float h = active
                      ? base_h[i] * (0.36f + 0.64f * (0.5f + 0.5f * std::sin(phase * 5.2f + offsets[i])))
                      : (paused_h[i] * std::min(1.f, box.h / 10.f));
        h = std::min(box.h, h);
        fill_rect({x0 + i * (bw + gap), box.bottom() - h, bw, h}, color, 1.1f);
    }
}

void Renderer::draw_detail_track_background(Rect row, float radius, bool current, bool selected, float hover) {
    if (current) {
        // Luminous frosted glass mist sweep with delicate top highlight & glowing accent filament
        const Color base_c = pal_.light
            ? rgba(0xff, 0xff, 0xff, .72f)
            : rgba(0xff, 0xff, 0xff, .078f);
        fill_rect(row, base_c, radius);
        if (dashboard_surface_.active_sweep) {
            dashboard_surface_.active_sweep->SetStartPoint({row.x, row.cy()});
            dashboard_surface_.active_sweep->SetEndPoint({row.x + row.w * .84f, row.cy()});
            dashboard_surface_.active_sweep->SetOpacity(pal_.light ? .82f : 1.f);
            ctx_->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(row.x, row.y, row.right(), row.bottom()), radius, radius),
                dashboard_surface_.active_sweep.Get());
            dashboard_surface_.active_sweep->SetOpacity(1.f);
        }
        if (selected) {
            const Color sel_tint = pal_.light ? pal_.accent : pal_.accent_bright;
            fill_rect(row, Color{sel_tint.r, sel_tint.g, sel_tint.b, pal_.light ? .045f : .060f}, radius);
        }
        if (pal_.light) {
            stroke_rect(row.inset(1.f, 1.f), rgba(0xff, 0xff, 0xff, .92f), std::max(0.f, radius - 1.f), .9f);
            stroke_rect(row.inset(.5f, .5f), rgba(0x16, 0x1e, 0x30, .075f), radius, .85f);
        } else {
            stroke_rect(row.inset(.5f, .5f), rgba(0xff, 0xff, 0xff, .12f), radius, .95f);
        }
        // Subtle glowing 2.5px vertical accent light-filament anchoring the playing row
        if (row.h >= 24.f) {
            const Color filament = pal_.light ? pal_.accent : pal_.accent_bright;
            fill_rect({row.x + .5f, row.y + 8.f, 5.5f, row.h - 16.f},
                Color{filament.r, filament.g, filament.b, pal_.light ? .18f : .26f}, 2.75f);
            fill_rect({row.x + 2.f, row.y + 10.f, 2.5f, row.h - 20.f}, filament, 1.25f);
        }
        return;
    }

    if (selected) {
        // Calm uniform whisper wash for multi-selection
        const Color sel_base = pal_.light
            ? lerp_color(pal_.ink_primary, pal_.accent, .22f)
            : rgba(0xff, 0xff, 0xff);
        fill_rect(row, Color{sel_base.r, sel_base.g, sel_base.b, pal_.light ? .044f : .062f}, radius);
    } else if (hover > .01f) {
        // Effortless borderless hover wash
        const Color tint = pal_.light
            ? rgba(0xff, 0xff, 0xff, .30f * hover)
            : rgba(0xff, 0xff, 0xff, .048f * hover);
        fill_rect(row, tint, radius);
    }
}

void Renderer::draw_scrollbar(
    Rect track,
    float scroll,
    float max_scroll,
    float viewport_h,
    Command hit_cmd,
    ScrollTarget target,
    const State& state,
    std::vector<Hit>& hits,
    int z) {
    if (track.empty() || max_scroll <= 1.f || viewport_h <= 1.f) return;
    Rect thumb = compute_scrollbar_thumb(track, scroll, max_scroll, viewport_h);
    if (thumb.empty()) return;

    bool dragging = (state.active_scrollbar == target);
    bool hovered = (state.hover_command == hit_cmd);
    bool active = dragging || hovered;

    const bool track_list = state.amber_dashboard && target == ScrollTarget::detail;
    const bool playlist_sb = state.amber_dashboard && target == ScrollTarget::playlist;
    const bool playlist_vis_want = playlist_sb && (active ||
        state.hover_command == Command::select_playlist ||
        state.hover_command == Command::play_playlist ||
        state.hover_command == Command::scroll_playlist);
    const float playlist_vis = playlist_sb ? hover_progress(Command::scroll_playlist, 99999u, playlist_vis_want) : 1.f;
    if (playlist_sb && playlist_vis <= .01f) {
        add_hit(hits, track.inset(-5.f, 0.f), hit_cmd, 0, z);
        return;
    }

    const float bar_w = playlist_sb
        ? (active ? 3.5f : 2.2f)
        : (active ? 6.f : track_list ? 4.f : state.amber_dashboard ? 3.5f : 4.f);
    const float cx = track.cx();
    Rect track_vis{cx - bar_w * 0.5f, track.y, bar_w, track.h};
    Rect thumb_vis{cx - bar_w * 0.5f, thumb.y, bar_w, thumb.h};

    Color track_col = pal_.light
                          ? rgba(0x14, 0x1b, 0x2b, active ? 0.10f : 0.035f)
                          : rgba(255, 255, 255, active ? 0.09f : 0.035f);
    Color thumb_col = dragging
                          ? Color{pal_.accent.r, pal_.accent.g, pal_.accent.b, 0.92f}
                          : (hovered
                                 ? Color{pal_.accent.r, pal_.accent.g, pal_.accent.b, 0.72f}
                                 : (pal_.light
                                        ? rgba(0x14, 0x1b, 0x2b, track_list ? 0.32f : 0.26f)
                                        : rgba(255, 255, 255, track_list ? 0.30f : 0.24f)));

    if (state.amber_dashboard && !active) {
        track_col.a = 0.f;
        if (!track_list) thumb_col.a = pal_.light ? .22f : .24f;
    }
    if (playlist_sb) {
        track_col.a *= playlist_vis;
        thumb_col.a *= playlist_vis;
    }
    fill_rect(track_vis, track_col, bar_w * 0.5f);
    fill_rect(thumb_vis, thumb_col, bar_w * 0.5f);
    add_hit(hits, track_list ? track : track.inset(-5.f, 0.f), hit_cmd, 0, z);
}

} // namespace amber
