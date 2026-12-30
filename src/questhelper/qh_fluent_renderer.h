#pragma once

#include "qh_config.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>

#include <cstdint>
#include <string>

namespace nax::qh {

enum class FluentFont : uint8_t {
    Title = 0,
    Section = 1,
    Bold = 2,
    Body = 3,
    Small = 4,
};

enum class FluentSurface : uint8_t {
    Panel = 0,
    Card = 1,
    CardSelected = 2,
    Button = 3,
    ButtonAccent = 4,
    ButtonDanger = 5,
    Input = 6,
    Pill = 7,
};

enum class NavIconKind : uint8_t {
    Quests = 0,
    Memories = 1,
    Bounties = 2,
    Teleporters = 3,
    Nearby = 4,
    Completion = 5,
    Puzzles = 6,
    Vendors = 7,
    Settings = 8,
    Mounts = 9,
};

class FluentRenderer {
public:
    FluentRenderer() = default;
    ~FluentRenderer();

    FluentRenderer(const FluentRenderer&) = delete;
    FluentRenderer& operator=(const FluentRenderer&) = delete;

    bool initialize() noexcept;
    void shutdown() noexcept;

    void set_language(UiLanguage lang) noexcept;
    bool apply_dwm_backdrop(HWND hwnd, bool enable_acrylic, uint8_t opacity) noexcept;
    void refresh_hdr_state(HWND hwnd) noexcept;
    bool is_acrylic_active() const noexcept { return acrylic_active_; }
    bool is_hdr_display() const noexcept { return hdr_active_; }

    bool begin_frame(HWND hwnd, HDC paint_dc, int logical_w, int logical_h, uint8_t opacity) noexcept;
    void end_frame() noexcept;
    void discard_render_target() noexcept;

    void push_clip(const RECT& rc) noexcept;
    void pop_clip() noexcept;
    void set_offset(float ox, float oy) noexcept;

    void fill_rect(const RECT& rc, COLORREF col, float alpha = 1.0f) noexcept;
    void draw_line(float x1, float y1, float x2, float y2, COLORREF col, float alpha = 1.0f, float stroke = 1.0f) noexcept;
    void draw_round_box(const RECT& rc, COLORREF fill, COLORREF border, float radius = 8.0f,
                        bool hovered = false, float fill_alpha = 1.0f) noexcept;
    void draw_nav_rail_bg(int rail_w, int logical_h) noexcept;
    void draw_nav_icon(NavIconKind kind, float cx, float cy, COLORREF col, bool active) noexcept;
    void draw_brand_emblem(float cx, float cy) noexcept;
    void draw_accent_pill(float x, float y, float w, float h, COLORREF col, float alpha = 1.0f) noexcept;
    void draw_toggle_switch(const RECT& rc, bool on, bool hovered) noexcept;
    void draw_progress_bar(const RECT& rc, float fraction, COLORREF fill_col) noexcept;
    void draw_floating_scrollbar(const RECT& thumb_rc, bool active_or_hovered) noexcept;
    void draw_window_frame(int logical_w, int logical_h, COLORREF border_col) noexcept;

    void draw_text_line(FluentFont font, const RECT& rc, const std::wstring& text,
                        COLORREF color, UINT align = DT_LEFT) noexcept;
    int draw_text_wrapped(FluentFont font, const RECT& rc, const std::wstring& text,
                          COLORREF color) noexcept;

private:
    bool ensure_render_target(HWND hwnd, HDC paint_dc) noexcept;
    void destroy_backing_dib() noexcept;
    void recreate_text_formats(UiLanguage lang) noexcept;
    IDWriteTextFormat* format_for(FluentFont font) const noexcept;
    void fill_vertical_gradient(const D2D1_ROUNDED_RECT& rr, D2D1_COLOR_F top_col, D2D1_COLOR_F bot_col) noexcept;
    static D2D1_COLOR_F to_d2d_color(COLORREF c, float alpha = 1.0f) noexcept;
    static D2D1_COLOR_F brighten(COLORREF c, float delta, float alpha = 1.0f) noexcept;

    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    ID2D1DCRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    ID2D1LinearGradientBrush* grad_blue_ = nullptr;
    ID2D1LinearGradientBrush* grad_blue_hov_ = nullptr;
    ID2D1LinearGradientBrush* grad_red_ = nullptr;
    ID2D1LinearGradientBrush* grad_red_hov_ = nullptr;
    ID2D1LinearGradientBrush* grad_sel_ = nullptr;
    HDC mem_dc_ = nullptr;
    HBITMAP dib_bmp_ = nullptr;
    HGDIOBJ old_bmp_ = nullptr;
    void* dib_bits_ = nullptr;
    int dib_w_ = 0;
    int dib_h_ = 0;
    HDC active_paint_dc_ = nullptr;
    IDWriteTextFormat* fmt_title_ = nullptr;
    IDWriteTextFormat* fmt_section_ = nullptr;
    IDWriteTextFormat* fmt_bold_ = nullptr;
    IDWriteTextFormat* fmt_body_ = nullptr;
    IDWriteTextFormat* fmt_small_ = nullptr;
    IDWriteInlineObject* ellipsis_title_ = nullptr;
    IDWriteInlineObject* ellipsis_section_ = nullptr;
    IDWriteInlineObject* ellipsis_bold_ = nullptr;
    IDWriteInlineObject* ellipsis_body_ = nullptr;
    IDWriteInlineObject* ellipsis_small_ = nullptr;

    UiLanguage font_lang_ = UiLanguage::English;
    bool acrylic_active_ = false;
    bool hdr_active_ = false;
    float hdr_sdr_white_nits_ = 200.0f;
    bool in_frame_ = false;
    int logical_w_ = 1104;
    int logical_h_ = 640;
    float scale_x_ = 1.0f;
    float scale_y_ = 1.0f;
    float surface_alpha_scale_ = 1.0f;
};

} // namespace nax::qh
