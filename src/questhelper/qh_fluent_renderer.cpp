#include "qh_fluent_renderer.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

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

bool is_accent_blue_color(COLORREF c) noexcept {
    return (GetBValue(c) >= 145 && GetBValue(c) > GetRValue(c) + 60 && GetGValue(c) >= 75);
}

bool is_danger_red_color(COLORREF c) noexcept {
    return (GetRValue(c) >= 145 && GetRValue(c) > GetGValue(c) + 70 && GetRValue(c) > GetBValue(c) + 70);
}

bool is_selected_card_color(COLORREF c) noexcept {
    return c == RGB(34, 44, 60) || c == RGB(28, 54, 42);
}

bool is_panel_color(COLORREF c) noexcept {
    return c == RGB(24, 27, 35) || c == RGB(18, 20, 26);
}

bool is_card_color(COLORREF c) noexcept {
    return c == RGB(31, 35, 45);
}

bool query_monitor_hdr_info(HWND hwnd, bool& out_hdr_enabled, float& out_sdr_white_nits) noexcept {
    out_hdr_enabled = false;
    out_sdr_white_nits = 200.0f;
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (!mon) {
        return false;
    }
    MONITORINFOEXW miex{};
    miex.cbSize = sizeof(miex);
    if (!GetMonitorInfoW(mon, &miex)) {
        return false;
    }

    UINT32 path_cnt = 0;
    UINT32 mode_cnt = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_cnt, &mode_cnt) != ERROR_SUCCESS || path_cnt == 0) {
        return false;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_cnt);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_cnt);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_cnt, paths.data(), &mode_cnt, modes.data(), nullptr) != ERROR_SUCCESS) {
        return false;
    }

    for (UINT32 i = 0; i < path_cnt; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
        src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src_name.header.size = sizeof(src_name);
        src_name.header.adapterId = paths[i].sourceInfo.adapterId;
        src_name.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
            continue;
        }
        if (std::wcscmp(src_name.viewGdiDeviceName, miex.szDevice) != 0) {
            continue;
        }

        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color_info{};
        color_info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        color_info.header.size = sizeof(color_info);
        color_info.header.adapterId = paths[i].targetInfo.adapterId;
        color_info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&color_info.header) == ERROR_SUCCESS) {
            out_hdr_enabled = (color_info.advancedColorEnabled != 0);
        }

        DISPLAYCONFIG_SDR_WHITE_LEVEL white_info{};
        white_info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white_info.header.size = sizeof(white_info);
        white_info.header.adapterId = paths[i].targetInfo.adapterId;
        white_info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white_info.header) == ERROR_SUCCESS && white_info.SDRWhiteLevel > 0) {
            out_sdr_white_nits = static_cast<float>(white_info.SDRWhiteLevel) * 80.0f / 1000.0f;
        }
        return true;
    }
    return false;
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

void FluentRenderer::destroy_backing_dib() noexcept {
    if (mem_dc_) {
        if (old_bmp_) {
            SelectObject(mem_dc_, old_bmp_);
            old_bmp_ = nullptr;
        }
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    if (dib_bmp_) {
        DeleteObject(dib_bmp_);
        dib_bmp_ = nullptr;
    }
    dib_bits_ = nullptr;
    dib_w_ = 0;
    dib_h_ = 0;
}

void FluentRenderer::discard_render_target() noexcept {
    safe_release(grad_sel_);
    safe_release(grad_red_hov_);
    safe_release(grad_red_);
    safe_release(grad_blue_hov_);
    safe_release(grad_blue_);
    safe_release(brush_);
    safe_release(rt_);
    destroy_backing_dib();
    active_paint_dc_ = nullptr;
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

    const wchar_t* face_display = (lang == UiLanguage::Chinese) ? L"Microsoft YaHei UI" : L"Segoe UI Variable Display";
    const wchar_t* face_text = (lang == UiLanguage::Chinese) ? L"Microsoft YaHei UI" : L"Segoe UI Variable Text";
    const wchar_t* locale = (lang == UiLanguage::Chinese) ? L"zh-CN" : (lang == UiLanguage::German ? L"de-DE" : L"en-US");

    auto make_fmt = [&](const wchar_t* face, float size_px, DWRITE_FONT_WEIGHT weight,
                        IDWriteTextFormat*& out_fmt, IDWriteInlineObject*& out_ellipsis) {
        if (FAILED(dwrite_factory_->CreateTextFormat(
                face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                size_px, locale, &out_fmt)) || !out_fmt) {
            dwrite_factory_->CreateTextFormat(
                L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                size_px, locale, &out_fmt);
        }
        if (out_fmt) {
            out_fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            out_fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(out_fmt, &out_ellipsis)) && out_ellipsis) {
                DWRITE_TRIMMING trim{};
                trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                out_fmt->SetTrimming(&trim, out_ellipsis);
            }
        }
    };

    make_fmt(face_display, 18.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_title_, ellipsis_title_);
    make_fmt(face_text, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_section_, ellipsis_section_);
    make_fmt(face_text, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_bold_, ellipsis_bold_);
    make_fmt(face_text, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, fmt_body_, ellipsis_body_);
    make_fmt(face_text, 11.2f, DWRITE_FONT_WEIGHT_NORMAL, fmt_small_, ellipsis_small_);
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

void FluentRenderer::fill_vertical_gradient(const D2D1_ROUNDED_RECT& rr, D2D1_COLOR_F top_col, D2D1_COLOR_F bot_col) noexcept {
    if (!rt_) return;
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, top_col},
        {1.0f, bot_col},
    };
    ID2D1GradientStopCollection* stop_coll = nullptr;
    if (FAILED(rt_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &stop_coll)) || !stop_coll) {
        return;
    }
    ID2D1LinearGradientBrush* grad = nullptr;
    const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props = D2D1::LinearGradientBrushProperties(
        D2D1::Point2F(rr.rect.left, rr.rect.top),
        D2D1::Point2F(rr.rect.left, rr.rect.bottom));
    if (SUCCEEDED(rt_->CreateLinearGradientBrush(props, stop_coll, &grad)) && grad) {
        rt_->FillRoundedRectangle(rr, grad);
        grad->Release();
    }
    stop_coll->Release();
}

void FluentRenderer::refresh_hdr_state(HWND hwnd) noexcept {
    bool hdr = false;
    float white_nits = 200.0f;
    if (query_monitor_hdr_info(hwnd, hdr, white_nits)) {
        hdr_active_ = hdr;
        hdr_sdr_white_nits_ = std::clamp(white_nits, 80.0f, 600.0f);
    }
}

bool FluentRenderer::apply_dwm_backdrop(HWND hwnd, bool enable_acrylic, uint8_t opacity) noexcept {
    if (!hwnd) {
        return false;
    }
    refresh_hdr_state(hwnd);

    const BOOL dark_mode = TRUE;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark_mode, sizeof(dark_mode));

    const DWORD corner_pref = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner_pref, sizeof(corner_pref));

    bool got_acrylic = false;
    if (enable_acrylic) {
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

bool FluentRenderer::ensure_render_target(HWND hwnd, HDC paint_dc) noexcept {
    if (!d2d_factory_ || !hwnd || !paint_dc) {
        return false;
    }
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) {
        return false;
    }
    const int w = std::max<int>(1, static_cast<int>(rc.right - rc.left));
    const int h = std::max<int>(1, static_cast<int>(rc.bottom - rc.top));

    if (!mem_dc_ || !dib_bmp_ || dib_w_ != w || dib_h_ != h) {
        destroy_backing_dib();
        mem_dc_ = CreateCompatibleDC(paint_dc);
        if (!mem_dc_) {
            return false;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // Top-down 32-bit premultiplied BGRA DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib_bmp_ = CreateDIBSection(mem_dc_, &bmi, DIB_RGB_COLORS, &dib_bits_, nullptr, 0);
        if (!dib_bmp_ || !dib_bits_) {
            destroy_backing_dib();
            return false;
        }
        old_bmp_ = SelectObject(mem_dc_, dib_bmp_);
        dib_w_ = w;
        dib_h_ = h;
    }

    if (!rt_) {
        // Use software ID2D1DCRenderTarget so zero D3D/DXGI swap chains are created on the overlay HWND.
        // This guarantees ReShade (dxgi.dll), DLSS Frame Generation, and RenoDX never hook or draw inside our overlay.
        D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              acrylic_active_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE);

        if (FAILED(d2d_factory_->CreateDCRenderTarget(&rt_props, &rt_)) || !rt_) {
            return false;
        }
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->SetTextAntialiasMode(acrylic_active_ ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_)) || !brush_) {
            discard_render_target();
            return false;
        }
        auto make_grad = [&](D2D1_COLOR_F top_c, D2D1_COLOR_F bot_c, ID2D1LinearGradientBrush*& out_g) {
            D2D1_GRADIENT_STOP stops[2] = {{0.0f, top_c}, {1.0f, bot_c}};
            ID2D1GradientStopCollection* sc = nullptr;
            if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &sc)) && sc) {
                rt_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 32)), sc, &out_g);
                sc->Release();
            }
        };
        make_grad(D2D1::ColorF(0.20f, 0.49f, 0.95f, 0.94f), D2D1::ColorF(0.12f, 0.36f, 0.78f, 0.94f), grad_blue_);
        make_grad(D2D1::ColorF(0.28f, 0.58f, 1.00f, 0.98f), D2D1::ColorF(0.17f, 0.44f, 0.88f, 0.98f), grad_blue_hov_);
        make_grad(D2D1::ColorF(0.82f, 0.23f, 0.28f, 0.92f), D2D1::ColorF(0.64f, 0.14f, 0.19f, 0.92f), grad_red_);
        make_grad(D2D1::ColorF(0.92f, 0.30f, 0.35f, 0.98f), D2D1::ColorF(0.74f, 0.18f, 0.23f, 0.98f), grad_red_hov_);
        make_grad(D2D1::ColorF(0.16f, 0.25f, 0.39f, 0.78f), D2D1::ColorF(0.11f, 0.17f, 0.27f, 0.78f), grad_sel_);
    }

    const RECT bind_rc{0, 0, w, h};
    if (FAILED(rt_->BindDC(mem_dc_, &bind_rc))) {
        discard_render_target();
        return false;
    }
    return true;
}

bool FluentRenderer::begin_frame(HWND hwnd, HDC paint_dc, int logical_w, int logical_h, uint8_t opacity) noexcept {
    if (!ensure_render_target(hwnd, paint_dc)) {
        return false;
    }
    active_paint_dc_ = paint_dc;
    logical_w_ = std::max(1, logical_w);
    logical_h_ = std::max(1, logical_h);

    rt_->BeginDraw();
    in_frame_ = true;

    scale_x_ = static_cast<float>(dib_w_) / static_cast<float>(logical_w_);
    scale_y_ = static_cast<float>(dib_h_) / static_cast<float>(logical_h_);
    rt_->SetTransform(D2D1::Matrix3x2F::Scale(scale_x_, scale_y_));

    const float t = static_cast<float>(std::clamp<int>(opacity, kMinOverlayOpacity, kMaxOverlayOpacity) - kMinOverlayOpacity) /
                    static_cast<float>(kMaxOverlayOpacity - kMinOverlayOpacity);
    // On HDR displays, raise the dark glass floor slightly so bright 800-1000 nit HDR highlights behind the overlay
    // never wash out text readability while preserving frosted Acrylic depth.
    const float hdr_alpha_boost = hdr_active_ ? 0.14f : 0.0f;
    surface_alpha_scale_ = acrylic_active_ ? std::min(0.96f, 0.68f + t * 0.24f + hdr_alpha_boost) : 1.0f;

    if (acrylic_active_) {
        const float bg_tint = std::min(0.68f, 0.22f + t * 0.24f + hdr_alpha_boost);
        rt_->Clear(D2D1::ColorF(0.055f, 0.065f, 0.095f, bg_tint));
    } else {
        rt_->Clear(D2D1::ColorF(16.0f / 255.0f, 19.0f / 255.0f, 26.0f / 255.0f, 1.0f));
    }
    return true;
}

void FluentRenderer::end_frame() noexcept {
    if (!in_frame_ || !rt_) {
        return;
    }
    in_frame_ = false;
    const HRESULT hr = rt_->EndDraw();
    if (SUCCEEDED(hr) && active_paint_dc_ && mem_dc_ && dib_w_ > 0 && dib_h_ > 0) {
        BitBlt(active_paint_dc_, 0, 0, dib_w_, dib_h_, mem_dc_, 0, 0, SRCCOPY);
    }
    active_paint_dc_ = nullptr;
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

void FluentRenderer::set_offset(float ox, float oy) noexcept {
    if (!in_frame_ || !rt_) return;
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(ox, oy) * D2D1::Matrix3x2F::Scale(scale_x_, scale_y_));
}

void FluentRenderer::fill_rect(const RECT& rc, COLORREF col, float alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float a = acrylic_active_ ? std::clamp(alpha * 0.45f * surface_alpha_scale_, 0.12f, 0.95f) : alpha;
    brush_->SetColor(to_d2d_color(col, a));
    rt_->FillRectangle(to_rect_f(rc), brush_);
}

void FluentRenderer::draw_line(float x1, float y1, float x2, float y2, COLORREF col, float alpha, float stroke) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    brush_->SetColor(to_d2d_color(col, alpha));
    rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush_, stroke);
}

void FluentRenderer::draw_nav_rail_bg(int rail_w, int logical_h) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const D2D1_RECT_F rail_rc = D2D1::RectF(0.0f, 0.0f, static_cast<float>(rail_w), static_cast<float>(logical_h));
    brush_->SetColor(D2D1::ColorF(0.045f, 0.052f, 0.075f, acrylic_active_ ? 0.50f : 0.96f));
    rt_->FillRectangle(rail_rc, brush_);
    // Crisp glass vertical divider separating navigation rail from content pane
    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f));
    rt_->DrawLine(D2D1::Point2F(static_cast<float>(rail_w) - 0.5f, 0.0f),
                  D2D1::Point2F(static_cast<float>(rail_w) - 0.5f, static_cast<float>(logical_h)),
                  brush_, 1.0f);
}

void FluentRenderer::draw_brand_emblem(float cx, float cy) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    // Subtle crimson-gold diamond emblem
    brush_->SetColor(D2D1::ColorF(0.86f, 0.25f, 0.30f, 0.96f));
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.5f, 8.5f), brush_);
    brush_->SetColor(D2D1::ColorF(0.95f, 0.78f, 0.42f, 1.0f));
    rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.5f, 8.5f), brush_, 1.2f);
    // Inner compass star
    brush_->SetColor(D2D1::ColorF(1.0f, 0.96f, 0.90f, 0.98f));
    rt_->DrawLine(D2D1::Point2F(cx, cy - 4.5f), D2D1::Point2F(cx, cy + 4.5f), brush_, 1.4f);
    rt_->DrawLine(D2D1::Point2F(cx - 4.5f, cy), D2D1::Point2F(cx + 4.5f, cy), brush_, 1.4f);
}

void FluentRenderer::draw_nav_icon(NavIconKind kind, float cx, float cy, COLORREF col, bool active) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    brush_->SetColor(to_d2d_color(col, active ? 1.0f : 0.80f));
    const float sw = active ? 1.6f : 1.35f;

    switch (kind) {
        case NavIconKind::Quests: {
            // Scroll / exclamation emblem
            rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f, cy - 6.0f, cx + 5.5f, cy + 6.0f), 2.0f, 2.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy - 3.0f), D2D1::Point2F(cx, cy + 1.0f), brush_, sw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 3.5f), 1.0f, 1.0f), brush_);
            break;
        }
        case NavIconKind::Memories: {
            // Diamond shard
            rt_->DrawLine(D2D1::Point2F(cx, cy - 6.5f), D2D1::Point2F(cx + 5.5f, cy), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx + 5.5f, cy), D2D1::Point2F(cx, cy + 6.5f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy + 6.5f), D2D1::Point2F(cx - 5.5f, cy), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy), D2D1::Point2F(cx, cy - 6.5f), brush_, sw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.6f, 1.6f), brush_);
            break;
        }
        case NavIconKind::Bounties: {
            // Target reticle
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 5.2f, 5.2f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy - 7.0f), D2D1::Point2F(cx, cy - 3.2f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy + 3.2f), D2D1::Point2F(cx, cy + 7.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 7.0f, cy), D2D1::Point2F(cx - 3.2f, cy), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx + 3.2f, cy), D2D1::Point2F(cx + 7.0f, cy), brush_, sw);
            break;
        }
        case NavIconKind::Teleporters: {
            // Concentric portal rings
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.0f, 6.0f), brush_, sw);
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.5f, 2.5f), brush_, sw);
            break;
        }
        case NavIconKind::Nearby: {
            // Radar pin / compass needle
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 5.8f, 5.8f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 2.5f, cy + 2.5f), D2D1::Point2F(cx + 3.0f, cy - 3.0f), brush_, sw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.8f, cy - 2.8f), 1.3f, 1.3f), brush_);
            break;
        }
        case NavIconKind::Completion: {
            // Checkmark inside circle
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.0f, 6.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 2.8f, cy + 0.2f), D2D1::Point2F(cx - 0.6f, cy + 2.6f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 0.6f, cy + 2.6f), D2D1::Point2F(cx + 3.2f, cy - 2.4f), brush_, sw);
            break;
        }
        case NavIconKind::Puzzles: {
            // Spark / key star
            rt_->DrawLine(D2D1::Point2F(cx, cy - 6.5f), D2D1::Point2F(cx, cy + 6.5f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 6.5f, cy), D2D1::Point2F(cx + 6.5f, cy), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 4.0f, cy - 4.0f), D2D1::Point2F(cx + 4.0f, cy + 4.0f), brush_, 1.1f);
            rt_->DrawLine(D2D1::Point2F(cx + 4.0f, cy - 4.0f), D2D1::Point2F(cx - 4.0f, cy + 4.0f), brush_, 1.1f);
            break;
        }
        case NavIconKind::Vendors: {
            // Coin / pouch
            rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 5.5f, cy - 3.0f, cx + 5.5f, cy + 5.8f), 2.5f, 2.5f), brush_, sw);
            rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 2.8f, cy - 6.2f, cx + 2.8f, cy - 2.8f), 1.5f, 1.5f), brush_, sw);
            break;
        }
        case NavIconKind::Settings: {
            // Sliders icon
            rt_->DrawLine(D2D1::Point2F(cx - 6.0f, cy - 3.5f), D2D1::Point2F(cx + 6.0f, cy - 3.5f), brush_, sw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.0f, cy - 3.5f), 2.0f, 2.0f), brush_);
            rt_->DrawLine(D2D1::Point2F(cx - 6.0f, cy + 3.5f), D2D1::Point2F(cx + 6.0f, cy + 3.5f), brush_, sw);
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.0f, cy + 3.5f), 2.0f, 2.0f), brush_);
            break;
        }
        case NavIconKind::Mounts: {
            // Stylized saddle/wings emblem
            rt_->DrawLine(D2D1::Point2F(cx - 6.5f, cy - 3.0f), D2D1::Point2F(cx, cy - 6.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy - 6.0f), D2D1::Point2F(cx + 6.5f, cy - 3.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy + 1.0f), D2D1::Point2F(cx, cy - 2.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy - 2.0f), D2D1::Point2F(cx + 5.5f, cy + 1.0f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx - 3.5f, cy + 5.0f), D2D1::Point2F(cx, cy + 2.5f), brush_, sw);
            rt_->DrawLine(D2D1::Point2F(cx, cy + 2.5f), D2D1::Point2F(cx + 3.5f, cy + 5.0f), brush_, sw);
            break;
        }
    }
}

void FluentRenderer::draw_round_box(const RECT& rc, COLORREF fill, COLORREF border, float radius,
                                    bool hovered, float fill_alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float w = static_cast<float>(rc.right - rc.left);
    const float h = static_cast<float>(rc.bottom - rc.top);
    const float r = std::clamp(radius + 2.0f, 4.0f, std::min(w, h) * 0.5f);
    const D2D1_RECT_F rf = D2D1::RectF(
        static_cast<float>(rc.left) + 0.5f,
        static_cast<float>(rc.top) + 0.5f,
        static_cast<float>(rc.right) - 0.5f,
        static_cast<float>(rc.bottom) - 0.5f);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, r, r);

    auto fill_cached_grad = [&](ID2D1LinearGradientBrush* g, COLORREF fallback_c) {
        if (g) {
            g->SetStartPoint(D2D1::Point2F(rf.left, rf.top));
            g->SetEndPoint(D2D1::Point2F(rf.left, rf.bottom));
            rt_->FillRoundedRectangle(rr, g);
        } else {
            brush_->SetColor(to_d2d_color(fallback_c, 0.94f));
            rt_->FillRoundedRectangle(rr, brush_);
        }
    };

    if (is_accent_blue_color(fill)) {
        // Luminous Fluent Blue Gradient Button (cached brush, zero per-frame allocations)
        fill_cached_grad(hovered ? grad_blue_hov_ : grad_blue_, fill);
        brush_->SetColor(D2D1::ColorF(0.55f, 0.78f, 1.0f, hovered ? 0.65f : 0.38f));
        rt_->DrawRoundedRectangle(rr, brush_, 1.0f);
    } else if (is_danger_red_color(fill)) {
        // Warm Fluent Crimson Gradient Button (cached brush, zero per-frame allocations)
        fill_cached_grad(hovered ? grad_red_hov_ : grad_red_, fill);
        brush_->SetColor(D2D1::ColorF(1.0f, 0.55f, 0.58f, hovered ? 0.60f : 0.35f));
        rt_->DrawRoundedRectangle(rr, brush_, 1.0f);
    } else if (is_selected_card_color(fill)) {
        // Selected Fluent Glass Surface with cached gradient and left accent bar
        fill_cached_grad(grad_sel_, fill);
        brush_->SetColor(D2D1::ColorF(0.38f, 0.68f, 1.0f, 0.55f));
        rt_->DrawRoundedRectangle(rr, brush_, 1.0f);
        if (h >= 28.0f && w >= 120.0f) {
            draw_accent_pill(rf.left + 2.0f, rf.top + 6.0f, 3.0f, h - 13.0f, RGB(96, 176, 255), 0.98f);
        }
    } else {
        // Layered translucent Fluent glass card / panel / secondary button
        float base_alpha = fill_alpha;
        if (acrylic_active_) {
            if (is_panel_color(fill)) {
                base_alpha = 0.42f * surface_alpha_scale_;
            } else if (is_card_color(fill)) {
                base_alpha = 0.56f * surface_alpha_scale_;
            } else {
                base_alpha = 0.68f * surface_alpha_scale_;
            }
        }
        brush_->SetColor(hovered ? brighten(fill, 0.075f, std::min(0.98f, base_alpha + 0.14f))
                                 : to_d2d_color(fill, base_alpha));
        rt_->FillRoundedRectangle(rr, brush_);

        // Subtle glass rim instead of harsh opaque borders
        const bool special_border = (border != RGB(52, 58, 74));
        if (special_border) {
            brush_->SetColor(to_d2d_color(border, hovered ? 0.92f : 0.72f));
        } else {
            brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.20f : 0.09f));
        }
        rt_->DrawRoundedRectangle(rr, brush_, 1.0f);
    }

    // Subtle Fluent top specular edge highlight
    if (h >= 22.0f && w >= 32.0f) {
        brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.13f : 0.06f));
        const float inset = std::min(r, w * 0.22f);
        rt_->DrawLine(
            D2D1::Point2F(rf.left + inset, rf.top + 0.8f),
            D2D1::Point2F(rf.right - inset, rf.top + 0.8f),
            brush_, 1.0f);
    }
}

void FluentRenderer::draw_accent_pill(float x, float y, float w, float h, COLORREF col, float alpha) noexcept {
    if (!in_frame_ || !rt_ || !brush_ || w <= 0.5f || h <= 0.5f) return;
    const float r = std::min(w, h) * 0.5f;
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r);
    brush_->SetColor(to_d2d_color(col, alpha));
    rt_->FillRoundedRectangle(rr, brush_);
}

void FluentRenderer::draw_toggle_switch(const RECT& rc, bool on, bool hovered) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float h = 18.0f;
    const float w = 36.0f;
    const float cy = (static_cast<float>(rc.top) + static_cast<float>(rc.bottom)) * 0.5f;
    const float x = static_cast<float>(rc.right) - w - 2.0f;
    const float y = cy - h * 0.5f;
    const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), h * 0.5f, h * 0.5f);

    if (on) {
        fill_vertical_gradient(track,
            hovered ? D2D1::ColorF(0.28f, 0.80f, 0.50f, 1.0f) : D2D1::ColorF(0.22f, 0.72f, 0.44f, 0.96f),
            hovered ? D2D1::ColorF(0.18f, 0.65f, 0.38f, 1.0f) : D2D1::ColorF(0.15f, 0.56f, 0.33f, 0.96f));
        brush_->SetColor(D2D1::ColorF(0.45f, 0.92f, 0.64f, 0.75f));
        rt_->DrawRoundedRectangle(track, brush_, 1.0f);
    } else {
        brush_->SetColor(hovered ? D2D1::ColorF(0.24f, 0.28f, 0.36f, 0.85f)
                                 : D2D1::ColorF(0.14f, 0.17f, 0.23f, 0.78f));
        rt_->FillRoundedRectangle(track, brush_);
        brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, hovered ? 0.28f : 0.16f));
        rt_->DrawRoundedRectangle(track, brush_, 1.0f);
    }

    const float thumb_r = hovered ? 6.6f : 6.0f;
    const float thumb_cx = on ? (x + w - h * 0.5f) : (x + h * 0.5f);
    brush_->SetColor(on ? D2D1::ColorF(0.98f, 0.99f, 1.0f, 1.0f)
                        : D2D1::ColorF(0.78f, 0.82f, 0.90f, 0.96f));
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumb_cx, cy), thumb_r, thumb_r), brush_);
}

void FluentRenderer::draw_progress_bar(const RECT& rc, float fraction, COLORREF fill_col) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const float clamped = std::clamp(fraction, 0.0f, 1.0f);
    const D2D1_RECT_F rf = to_rect_f(rc);
    const float h = std::max(3.0f, rf.bottom - rf.top);
    const float r = h * 0.5f;
    const D2D1_ROUNDED_RECT track = D2D1::RoundedRect(rf, r, r);

    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f));
    rt_->FillRoundedRectangle(track, brush_);

    const float fill_w = (rf.right - rf.left) * clamped;
    if (fill_w >= 2.0f) {
        const D2D1_ROUNDED_RECT fill_rr = D2D1::RoundedRect(
            D2D1::RectF(rf.left, rf.top, rf.left + fill_w, rf.bottom), r, r);
        brush_->SetColor(to_d2d_color(fill_col, 0.96f));
        rt_->FillRoundedRectangle(fill_rr, brush_);
    }
}

void FluentRenderer::draw_floating_scrollbar(const RECT& thumb_rc, bool active_or_hovered) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const D2D1_RECT_F rf = to_rect_f(thumb_rc);
    const float r = std::max(2.0f, (rf.right - rf.left) * 0.5f);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rf, r, r);
    brush_->SetColor(active_or_hovered ? D2D1::ColorF(0.45f, 0.72f, 1.0f, 0.88f)
                                       : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f));
    rt_->FillRoundedRectangle(rr, brush_);
}

void FluentRenderer::draw_window_frame(int logical_w, int logical_h, COLORREF /*border_col*/) noexcept {
    if (!in_frame_ || !rt_ || !brush_) return;
    const D2D1_RECT_F outer = D2D1::RectF(0.5f, 0.5f, static_cast<float>(logical_w) - 0.5f,
                                          static_cast<float>(logical_h) - 0.5f);
    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f));
    rt_->DrawRectangle(outer, brush_, 1.0f);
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
    // On HDR displays, gently cap peak white text luminance (~92% sRGB) to avoid harsh bloom on QD-OLED panels.
    D2D1_COLOR_F col = to_d2d_color(color, 1.0f);
    if (hdr_active_) {
        col.r *= 0.92f;
        col.g *= 0.92f;
        col.b *= 0.92f;
    }
    brush_->SetColor(col);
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

    D2D1_COLOR_F col = to_d2d_color(color, 1.0f);
    if (hdr_active_) {
        col.r *= 0.92f;
        col.g *= 0.92f;
        col.b *= 0.92f;
    }
    brush_->SetColor(col);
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

bool query_monitor_hdr_info(HWND hwnd, bool& out_hdr_enabled, float& out_sdr_white_nits) noexcept {
    out_hdr_enabled = false;
    out_sdr_white_nits = 200.0f;
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                        : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (!mon) {
        return false;
    }
    MONITORINFOEXW miex{};
    miex.cbSize = sizeof(miex);
    if (!GetMonitorInfoW(mon, &miex)) {
        return false;
    }

    UINT32 path_cnt = 0;
    UINT32 mode_cnt = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_cnt, &mode_cnt) != ERROR_SUCCESS || path_cnt == 0) {
        return false;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_cnt);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_cnt);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_cnt, paths.data(), &mode_cnt, modes.data(), nullptr) != ERROR_SUCCESS) {
        return false;
    }

    for (UINT32 i = 0; i < path_cnt; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
        src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src_name.header.size = sizeof(src_name);
        src_name.header.adapterId = paths[i].sourceInfo.adapterId;
        src_name.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
            continue;
        }
        if (std::wcscmp(src_name.viewGdiDeviceName, miex.szDevice) != 0) {
            continue;
        }

        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color_info{};
        color_info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        color_info.header.size = sizeof(color_info);
        color_info.header.adapterId = paths[i].targetInfo.adapterId;
        color_info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&color_info.header) == ERROR_SUCCESS) {
            out_hdr_enabled = (color_info.advancedColorEnabled != 0);
        }

        DISPLAYCONFIG_SDR_WHITE_LEVEL white_info{};
        white_info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white_info.header.size = sizeof(white_info);
        white_info.header.adapterId = paths[i].targetInfo.adapterId;
        white_info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white_info.header) == ERROR_SUCCESS && white_info.SDRWhiteLevel > 0) {
            out_sdr_white_nits = static_cast<float>(white_info.SDRWhiteLevel) * 80.0f / 1000.0f;
        }
        return true;
    }
    return false;
}

} // namespace nax::qh
