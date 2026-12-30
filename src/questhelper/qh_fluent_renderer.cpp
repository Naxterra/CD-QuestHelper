#include "qh_fluent_renderer.h"

#include <algorithm>
#include <cmath>

namespace nax::qh {

namespace {

template <typename T>
void safe_release(T*& p) noexcept {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
#else
constexpr DWORD kDwmwaUseImmersiveDarkMode = DWMWA_USE_IMMERSIVE_DARK_MODE;
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmwaWindowCornerPreference = 33;
#else
constexpr DWORD kDwmwaWindowCornerPreference = DWMWA_WINDOW_CORNER_PREFERENCE;
#endif

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
constexpr DWORD kDwmwaSystemBackdropType = 38;
#else
constexpr DWORD kDwmwaSystemBackdropType = DWMWA_SYSTEMBACKDROP_TYPE;
#endif

constexpr DWORD kDwmwcpRound = 2;
constexpr DWORD kDwmsbtNone = 1;
constexpr DWORD kDwmsbtTransientWindow = 3; // Windows 11 Acrylic

D2D1_RECT_F to_rect_f(const RECT& rc) noexcept {
    return D2D1::RectF(
        static_cast<float>(rc.left),
        static_cast<float>(rc.top),
        static_cast<float>(rc.right),
        static_cast<float>(rc.bottom));
}

} // namespace

FluentRenderer::~FluentRenderer() {
    shutdown();
}

bool FluentRenderer::initialize() noexcept {
    if (d2d_factory_ && dwrite_factory_) {
        return true;
    }
    const D2D1_FACTORY_OPTIONS opts{D2D1_DEBUG_LEVEL_NONE};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                                 reinterpret_cast<void**>(&d2d_factory_)))) {
        shutdown();
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&dwrite_factory_)))) {
        shutdown();
        return false;
    }
    recreate_text_formats(font_lang_);
    return true;
}

void FluentRenderer::shutdown() noexcept {
    discard_render_target();
    safe_release(ellipsis_title_);
    safe_release(ellipsis_section_);
    safe_release(ellipsis_bold_);
    safe_release(ellipsis_body_);
    safe_release(ellipsis_small_);
    safe_release(fmt_title_);
    safe_release(fmt_section_);
    safe_release(fmt_bold_);
    safe_release(fmt_body_);
    safe_release(fmt_small_);
    safe_release(dwrite_factory_);
    safe_release(d2d_factory_);
}

void FluentRenderer::discard_render_target() noexcept {
    safe_release(brush_);
    safe_release(rt_);
    in_frame_ = false;
}

void FluentRenderer::set_language(UiLanguage lang) noexcept {
    if (lang == font_lang_ && fmt_body_ != nullptr) {
        return;
    }
    font_lang_ = lang;
    if (dwrite_factory_) {
        recreate_text_formats(lang);
    }
}

void FluentRenderer::recreate_text_formats(UiLanguage lang) noexcept {
    safe_release(ellipsis_title_);
    safe_release(ellipsis_section_);
    safe_release(ellipsis_bold_);
    safe_release(ellipsis_body_);
    safe_release(ellipsis_small_);
    safe_release(fmt_title_);
    safe_release(fmt_section_);
    safe_release(fmt_bold_);
    safe_release(fmt_body_);
    safe_release(fmt_small_);

    if (!dwrite_factory_) {
        return;
    }

    const wchar_t* face = (lang == UiLanguage::Chinese) ? L"Microsoft YaHei UI" : L"Segoe UI";
    const wchar_t* locale = (lang == UiLanguage::Chinese) ? L"zh-CN" : (lang == UiLanguage::German ? L"de-DE" : L"en-US");

    auto make_fmt = [&](float size_px, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat*& out_fmt,
                        IDWriteInlineObject*& out_ellipsis) {
        if (SUCCEEDED(dwrite_factory_->CreateTextFormat(
                face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                size_px, locale, &out_fmt)) && out_fmt) {
            out_fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            out_fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(out_fmt, &out_ellipsis)) && out_ellipsis) {
                DWRITE_TRIMMING trim{};
                trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                out_fmt->SetTrimming(&trim, out_ellipsis);
            }
        }
    };

    make_fmt(17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_title_, ellipsis_title_);
    make_fmt(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_section_, ellipsis_section_);
    make_fmt(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_bold_, ellipsis_bold_);
    make_fmt(12.5f, DWRITE_FONT_WEIGHT_NORMAL, fmt_body_, ellipsis_body_);
    make_fmt(11.0f, DWRITE_FONT_WEIGHT_NORMAL, fmt_small_, ellipsis_small_);
}

IDWriteTextFormat* FluentRenderer::format_for(FluentFont font) const noexcept {
    switch (font) {
        case FluentFont::Title:   return fmt_title_;
        case FluentFont::Section: return fmt_section_;
        case FluentFont::Bold:    return fmt_bold_;
        case FluentFont::Body:    return fmt_body_;
        case FluentFont::Small:   return fmt_small_;
        default:                  return fmt_body_;
    }
}

D2D1_COLOR_F FluentRenderer::to_d2d_color(COLORREF c, float alpha) noexcept {
    return D2D1::ColorF(
        static_cast<float>(GetRValue(c)) / 255.0f,
        static_cast<float>(GetGValue(c)) / 255.0f,
        static_cast<float>(GetBValue(c)) / 255.0f,
        alpha);
}

D2D1_COLOR_F FluentRenderer::brighten(COLORREF c, float delta, float alpha) noexcept {
    const float r = std::clamp(static_cast<float>(GetRValue(c)) / 255.0f + delta, 0.0f, 1.0f);
    const float g = std::clamp(static_cast<float>(GetGValue(c)) / 255.0f + delta, 0.0f, 1.0f);
    const float b = std::clamp(static_cast<float>(GetBValue(c)) / 255.0f + delta, 0.0f, 1.0f);
    return D2D1::ColorF(r, g, b, alpha);
}

bool FluentRenderer::apply_dwm_backdrop(HWND hwnd, bool enable_acrylic, uint8_t opacity) noexcept {
    if (!hwnd) {
        return false;
    }

    const BOOL dark_mode = TRUE;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark_mode, sizeof(dark_mode));

    const DWORD corner_pref = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner_pref, sizeof(corner_pref));

    bool got_acrylic = false;
    if (enable_acrylic) {
        // Remove WS_EX_LAYERED before requesting Windows 11 DWM Acrylic backdrop so DWM composites glass blur.
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_LAYERED) != 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
        }
        const MARGINS margins{-1, -1, -1, -1};
        DwmExtendFrameIntoClientArea(hwnd, &margins);

        const DWORD backdrop = kDwmsbtTransientWindow;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop)))) {
            got_acrylic = true;
        }
    }

    if (!got_acrylic) {
        const DWORD backdrop_none = kDwmsbtNone;
        DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &backdrop_none, sizeof(backdrop_none));
        const MARGINS margins{0, 0, 0, 0};
        DwmExtendFrameIntoClientArea(hwnd, &margins);

        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_LAYERED) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        }
        SetLayeredWindowAttributes(hwnd, 0, opacity, LWA_ALPHA);
    }

    if (got_acrylic != acrylic_active_) {
        acrylic_active_ = got_acrylic;
        discard_render_target();
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return acrylic_active_;
}

bool FluentRenderer::ensure_render_target(HWND hwnd) noexcept {
    if (!d2d_factory_ || !hwnd) {
        return false;
    }
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) {
        return false;
    }
    const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
    const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));

    if (rt_) {
        const D2D1_SIZE_U cur = rt_->GetPixelSize();
        if (cur.width != w || cur.height != h) {
            if (FAILED(rt_->Resize(D2D1::SizeU(w, h)))) {
                discard_render_target();
            }
        }
    }

    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              acrylic_active_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_props = D2D1::HwndRenderTargetProperties(
            hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_NONE);

        if (FAILED(d2d_factory_->CreateHwndRenderTarget(rt_props, hwnd_props, &rt_)) || !rt_) {
            return false;
        }
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->SetTextAntialiasMode(acrylic_active_ ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_)) || !brush_) {
            discard_render_target();
            return false;
        }
    }
    return true;
}

bool FluentRenderer::begin_frame(HWND hwnd, int logical_w, int logical_h, uint8_t opacity) noexcept {
    if (!ensure_render_target(hwnd)) {
        return false;
    }
    logical_w_ = std::max(1, logical_w);
    logical_h_ = std::max(1, logical_h);

    rt_->BeginDraw();
    in_frame_ = true;

    const D2D1_SIZE_U px = rt_->GetPixelSize();
    const float sx = static_cast<float>(px.width) / static_cast<float>(logical_w_);
    const float sy = static_cast<float>(px.height) / static_cast<float>(logical_h_);
    rt_->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy));

    if (acrylic_active_) {
        // Map OverlayOpacity (160..255) to a rich dark Acrylic tint alpha (0.58..0.90) so DWM blur shines through cleanly.
        const float t = static_cast<float>(std::clamp<int>(opacity, kMinOverlayOpacity, kMaxOverlayOpacity) - kMinOverlayOpacity) /
                        static_cast<float>(kMaxOverlayOpacity - kMinOverlayOpacity);
        const float tint_alpha = 0.58f + t * 0.32f;
        rt_->Clear(D2D1::ColorF(0.055f, 0.063f, 0.086f, tint_alpha));
    } else {
        rt_->Clear(D2D1::ColorF(18.0f / 255.0f, 20.0f / 255.0f, 26.0f / 255.0f, 1.0f));
    }
    return true;
}

void FluentRenderer::end_frame() noexcept {
    if (!in_frame_ || !rt_) {
        return;
    }
    in_frame_ = false;
    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_render_target();
    }
}

void FluentRenderer::push_clip(const RECT& rc) noexcept {
    if (!in_frame_ || !rt_) return;
    rt_->PushAxisAlignedClip(to_rect_f(rc), D2D1_ANTIALIAS_MODE_ALIASED);
}

void FluentRenderer::pop_clip() noexcept {
    if (!in_frame_ || !rt_) return;
    rt_->PopAxisAlignedClip();
}

void FluentRenderer::fill_rect(const RECT& rc, COLORREF col, float alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float effective_alpha = acrylic_active_ ? (alpha * 0.84f) : alpha;
    brush_->SetColor(to_d2d_color(col, effective_alpha));
    rt_->FillRectangle(to_rect_f(rc), brush_);
}

void FluentRenderer::draw_round_box(const RECT& rc, COLORREF fill, COLORREF border, float radius,
                                    bool hovered, float fill_alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const D2D1_RECT_F rf = D2D1::RectF(
        static_cast<float>(rc.left) + 0.5f,
        static_cast<float>(rc.top) + 0.5f,
        static_cast<float>(rc.right) - 0.5f,
        static_cast<float>(rc.bottom) - 0.5f);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, radius, radius);

    const float effective_alpha = acrylic_active_ ? (fill_alpha * 0.86f) : fill_alpha;
    brush_->SetColor(hovered ? brighten(fill, 0.055f, std::min(1.0f, effective_alpha + 0.08f))
                             : to_d2d_color(fill, effective_alpha));
    rt_->FillRoundedRectangle(rr, brush_);

    brush_->SetColor(hovered ? brighten(border, 0.14f, 0.96f) : to_d2d_color(border, 0.92f));
    rt_->DrawRoundedRectangle(rr, brush_, 1.0f);

    // Subtle Fluent top specular edge highlight on elevated surfaces
    if ((rc.bottom - rc.top) >= 20 && (rc.right - rc.left) >= 24) {
        brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.11f : 0.045f));
        const float inset = std::min(radius, (rf.right - rf.left) * 0.25f);
        rt_->DrawLine(
            D2D1::Point2F(rf.left + inset, rf.top + 0.75f),
            D2D1::Point2F(rf.right - inset, rf.top + 0.75f),
            brush_, 1.0f);
    }
}

void FluentRenderer::draw_accent_pill(float x, float y, float w, float h, COLORREF col, float alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_ || w <= 0.5f || h <= 0.5f) return;
    const float r = h * 0.5f;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r);
    brush_->SetColor(to_d2d_color(col, alpha));
    rt_->FillRoundedRectangle(rr, brush_);
}

void FluentRenderer::draw_toggle_switch(const RECT& rc, bool on, bool hovered) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float h = 18.0f;
    const float w = 34.0f;
    const float cy = (static_cast<float>(rc.top) + static_cast<float>(rc.bottom)) * 0.5f;
    const float x = static_cast<float>(rc.right) - w - 2.0f;
    const float y = cy - h * 0.5f;
    const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), h * 0.5f, h * 0.5f);

    if (on) {
        brush_->SetColor(hovered ? D2D1::ColorF(0.28f, 0.76f, 0.48f, 1.0f)
                                 : D2D1::ColorF(0.22f, 0.68f, 0.42f, 0.96f));
        rt_->FillRoundedRectangle(track, brush_);
        brush_->SetColor(D2D1::ColorF(0.42f, 0.88f, 0.60f, 0.95f));
        rt_->DrawRoundedRectangle(track, brush_, 1.0f);
    } else {
        brush_->SetColor(hovered ? D2D1::ColorF(0.22f, 0.25f, 0.32f, 0.96f)
                                 : D2D1::ColorF(0.16f, 0.18f, 0.24f, 0.94f));
        rt_->FillRoundedRectangle(track, brush_);
        brush_->SetColor(hovered ? D2D1::ColorF(0.44f, 0.49f, 0.60f, 0.95f)
                                 : D2D1::ColorF(0.32f, 0.36f, 0.45f, 0.90f));
        rt_->DrawRoundedRectangle(track, brush_, 1.0f);
    }

    const float thumb_r = 6.2f;
    const float thumb_cx = on ? (x + w - h * 0.5f) : (x + h * 0.5f);
    brush_->SetColor(on ? D2D1::ColorF(0.96f, 0.98f, 1.0f, 1.0f)
                        : D2D1::ColorF(0.76f, 0.80f, 0.88f, 1.0f));
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumb_cx, cy), thumb_r, thumb_r), brush_);
}

void FluentRenderer::draw_progress_bar(const RECT& rc, float fraction, COLORREF fill_col) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float clamped = std::clamp(fraction, 0.0f, 1.0f);
    const D2D1_RECT_F rf = to_rect_f(rc);
    const float h = std::max(2.0f, rf.bottom - rf.top);
    const float r = h * 0.5f;
    const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(rf, r, r);

    brush_->SetColor(D2D1::ColorF(0.10f, 0.12f, 0.16f, 0.92f));
    rt_->FillRoundedRectangle(track, brush_);

    const float fill_w = (rf.right - rf.left) * clamped;
    if (fill_w >= 2.0f) {
        const D2D1_ROUNDED_RECT fill_rr = D2D1::RoundedRect(
            D2D1::RectF(rf.left, rf.top, rf.left + fill_w, rf.bottom), r, r);
        brush_->SetColor(to_d2d_color(fill_col, 0.96f));
        rt_->FillRoundedRectangle(fill_rr, brush_);
    }

    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f));
    rt_->DrawRoundedRectangle(track, brush_, 0.8f);
}

void FluentRenderer::draw_window_frame(int logical_w, int logical_h, COLORREF border_col) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const D2D1_RECT_F outer = D2D1::RectF(0.5f, 0.5f, static_cast<float>(logical_w) - 0.5f,
                                          static_cast<float>(logical_h) - 0.5f);
    brush_->SetColor(to_d2d_color(border_col, 0.85f));
    rt_->DrawRectangle(outer, brush_, 1.0f);

    // Subtle top Fluent glass rim highlight
    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f));
    rt_->DrawLine(D2D1::Point2F(1.0f, 1.0f), D2D1::Point2F(static_cast<float>(logical_w) - 1.0f, 1.0f), brush_, 1.0f);
}

void FluentRenderer::draw_text_line(FluentFont font, const RECT& rc, const std::wstring& text,
                                    COLORREF color, UINT align) noexcept {
    if (!in_frame_ || !rt_ || !brush_ || text.empty()) return;
    IDWriteTextFormat* fmt = format_for(font);
    if (!fmt) return;

    DWRITE_TEXT_ALIGNMENT dalign = DWRITE_TEXT_ALIGNMENT_LEADING;
    if ((align & DT_CENTER) != 0) {
        dalign = DWRITE_TEXT_ALIGNMENT_CENTER;
    } else if ((align & DT_RIGHT) != 0) {
        dalign = DWRITE_TEXT_ALIGNMENT_TRAILING;
    }
    fmt->SetTextAlignment(dalign);
    brush_->SetColor(to_d2d_color(color, 1.0f));
    rt_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, to_rect_f(rc), brush_,
                   D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

int FluentRenderer::draw_text_wrapped(FluentFont font, const RECT& rc, const std::wstring& text,
                                      COLORREF color) noexcept {
    if (!in_frame_ || !rt_ || !brush_ || !dwrite_factory_ || text.empty()) return 0;
    IDWriteTextFormat* fmt = format_for(font);
    if (!fmt) return 0;

    const float max_w = std::max(1.0f, static_cast<float>(rc.right - rc.left));
    const float max_h = std::max(16.0f, static_cast<float>(rc.bottom - rc.top));

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite_factory_->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), fmt, max_w, max_h, &layout)) || !layout) {
        return 0;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    DWRITE_TRIMMING no_trim{};
    no_trim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;
    layout->SetTrimming(&no_trim, nullptr);

    brush_->SetColor(to_d2d_color(color, 1.0f));
    rt_->DrawTextLayout(D2D1::Point2F(static_cast<float>(rc.left), static_cast<float>(rc.top)),
                        layout, brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);

    DWRITE_TEXT_METRICS metrics{};
    int out_h = 16;
    if (SUCCEEDED(layout->GetMetrics(&metrics))) {
        out_h = static_cast<int>(std::ceil(metrics.height));
    }
    layout->Release();
    return out_h;
}

} // namespace nax::qh
