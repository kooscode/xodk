// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The ui area's C API (<xodk/ui/ui.h>): each function is one call into its C++ twin (docs/cpp_style.md section 8). The C
// structures of plain values carry the C++ ones' layouts, checked here; those with strings are copied into C++ ones.

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <optional>
#include <memory>
#include <span>
#include <vector>
#include <xodk/ui/ui.h>
#include <xodk/ui/ui.hpp>

using namespace xodk;

static_assert(sizeof(xodk_ui_theme) == sizeof(ui::Theme));
static_assert(sizeof(xodk_ui_scroll_state) == sizeof(ui::ScrollState));
static_assert(sizeof(xodk_ui_scroll_view) == sizeof(ui::ScrollView));
static_assert(offsetof(xodk_ui_scroll_view, outer_clip) == offsetof(ui::ScrollView, outerClip));
static_assert(offsetof(xodk_ui_scroll_view, scroll) == offsetof(ui::ScrollView, scroll));
static_assert(offsetof(xodk_ui_theme, heading_plate) == offsetof(ui::Theme, headingPlate));
static_assert(offsetof(xodk_ui_theme, glow) == offsetof(ui::Theme, glow));
static_assert(offsetof(xodk_ui_theme, font) == offsetof(ui::Theme, font));
static_assert(offsetof(xodk_ui_theme, background_picture) == offsetof(ui::Theme, backgroundPicture));
static_assert(offsetof(xodk_ui_theme, dark_sides) == offsetof(ui::Theme, darkSides));
static_assert(offsetof(xodk_ui_theme, draw_surface) == offsetof(ui::Theme, drawSurface));
static_assert(offsetof(xodk_ui_theme, heading_font) == offsetof(ui::Theme, headingFont));
static_assert(offsetof(xodk_ui_theme, lit_button_text) == offsetof(ui::Theme, litButtonText));
static_assert(offsetof(xodk_ui_theme, hide_menu_chevron) == offsetof(ui::Theme, hideMenuChevron));
static_assert(offsetof(xodk_ui_theme, still_selection) == offsetof(ui::Theme, stillSelection));
static_assert(offsetof(xodk_ui_theme, hide_selection_chevron) == offsetof(ui::Theme, hideSelectionChevron));
static_assert(offsetof(xodk_ui_theme, button_text_scale) == offsetof(ui::Theme, buttonTextScale));
static_assert(offsetof(xodk_ui_theme, selector_fill) == offsetof(ui::Theme, selectorFill));
static_assert(offsetof(xodk_ui_theme, selector_arrows) == offsetof(ui::Theme, selectorArrows));
static_assert(offsetof(xodk_ui_theme, flat_shading) == offsetof(ui::Theme, flatShading));
static_assert(offsetof(xodk_ui_theme, text_shadows) == offsetof(ui::Theme, textShadows));
static_assert(offsetof(xodk_ui_theme, menu_font) == offsetof(ui::Theme, menuFont));
static_assert(offsetof(xodk_ui_theme, dialog_title_font) == offsetof(ui::Theme, dialogTitleFont));
static_assert(offsetof(xodk_ui_theme, lit_lamp_ring) == offsetof(ui::Theme, litLampRing));
static_assert(offsetof(xodk_ui_theme, on_lamp_fill) == offsetof(ui::Theme, onLampFill));
static_assert(offsetof(xodk_ui_theme, tree_label_font) == offsetof(ui::Theme, treeLabelFont));
static_assert(offsetof(xodk_ui_theme, status_block_gap) == offsetof(ui::Theme, statusBlockGap));
static_assert(offsetof(xodk_ui_theme, tree_row_height) == offsetof(ui::Theme, treeRowHeight));
static_assert(XODK_UI_SURFACE_SELECTOR == static_cast<int>(ui::Surface::SELECTOR));
static_assert(sizeof(xodk_ui_surface) == sizeof(ui::Surface) && sizeof(xodk_ui_surface_state) == sizeof(ui::SurfaceState));
static_assert(XODK_UI_SURFACE_KEY == static_cast<int>(ui::Surface::KEY) && XODK_UI_SURFACE_CHOICE == static_cast<int>(ui::Surface::CHOICE));
static_assert(XODK_UI_SURFACE_STATE_LIT == static_cast<int>(ui::SurfaceState::LIT));
static_assert(XODK_UI_SURFACE_STATE_FOCUSED_NORMAL == static_cast<int>(ui::SurfaceState::FOCUSED_NORMAL));
static_assert(XODK_UI_SURFACE_STATE_FOCUSED_LIT == static_cast<int>(ui::SurfaceState::FOCUSED_LIT));
static_assert(sizeof(xodk_ui_rect) == sizeof(ui::Rect));
static_assert(XODK_UI_BACKGROUND_PICTURE == static_cast<int>(ui::Background::PICTURE));
static_assert(XODK_UI_ANSWER_CANCEL == static_cast<int>(ui::DialogAnswer::CANCEL));
static_assert(XODK_UI_ANSWER_ALTERNATIVE == static_cast<int>(ui::DialogAnswer::ALTERNATIVE));
static_assert(sizeof(xodk_ui_panel) == sizeof(ui::Panel) && offsetof(xodk_ui_panel, bottom) == offsetof(ui::Panel, bottom));
static_assert(sizeof(xodk_ui_tabs_state) == sizeof(ui::TabsState));
static_assert(sizeof(xodk_ui_form_state) == sizeof(ui::FormState) && offsetof(xodk_ui_form_state, list) == offsetof(ui::FormState, list));
static_assert(XODK_UI_FORM_PAST_END == static_cast<int>(ui::FormResult::PAST_END));
static_assert(XODK_UI_FIELD_BUTTON == static_cast<int>(ui::FieldKind::BUTTON));
static_assert(sizeof(xodk_ui_transition) == sizeof(ui::Transition) && offsetof(xodk_ui_transition, ease) == offsetof(ui::Transition, ease));
static_assert(offsetof(xodk_ui_tabs_state, slide) == offsetof(ui::TabsState, slide));
static_assert(sizeof(xodk_ui_list_state) == sizeof(ui::ListState) && offsetof(xodk_ui_list_state, selected_since) == offsetof(ui::ListState, selectedSince));
static_assert(sizeof(xodk_ui_list_view) == sizeof(ui::ListView) && offsetof(xodk_ui_list_view, content_height) == offsetof(ui::ListView, contentHeight));
static_assert(sizeof(xodk_ui_clip) == sizeof(ui::SavedClip) && offsetof(xodk_ui_clip, before) == offsetof(ui::SavedClip, before));
static_assert(sizeof(xodk_ui_menu_state) == sizeof(ui::MenuState));
static_assert(XODK_UI_DIRECTION_RIGHT == static_cast<int>(ui::Direction::RIGHT) && XODK_UI_MENU_CANCELLED == static_cast<int>(ui::MenuResult::CANCELLED));
static_assert(XODK_UI_SHAPE_CROSS == static_cast<int>(ui::ButtonShape::CROSS));
static_assert(XODK_UI_SHAPE_LEFT == static_cast<int>(ui::ButtonShape::LEFT));
static_assert(XODK_UI_SHAPE_UP_DOWN == static_cast<int>(ui::ButtonShape::UP_DOWN));
static_assert(XODK_UI_SHAPE_PLAY == static_cast<int>(ui::ButtonShape::PLAY));
static_assert(XODK_UI_SHAPE_REPEAT == static_cast<int>(ui::ButtonShape::REPEAT));
static_assert(XODK_UI_TREE_ICON_FILE == static_cast<int>(ui::TreeIcon::FILE));
static_assert(XODK_UI_LAMP_FAILED == static_cast<int>(ui::Lamp::FAILED));
static_assert(sizeof(xodk_ui_keyboard_state) == sizeof(ui::KeyboardState) && offsetof(xodk_ui_keyboard_state, shifted) == offsetof(ui::KeyboardState, shifted));
static_assert(offsetof(xodk_ui_keyboard_state, enter_label) == offsetof(ui::KeyboardState, enterLabel));
static_assert(offsetof(xodk_ui_keyboard_state, cancel_with_b) == offsetof(ui::KeyboardState, cancelWithB));
static_assert(XODK_UI_KEYBOARD_ALPHANUMERIC == static_cast<int>(ui::KeyboardLayout::ALPHANUMERIC));
static_assert(XODK_UI_KEYBOARD_IPV4 == static_cast<int>(ui::KeyboardLayout::IPV4) && XODK_UI_KEYBOARD_CANCEL == static_cast<int>(ui::KeyboardResult::CANCEL));
static_assert(XODK_UI_DIALOG_WARNING == static_cast<int>(ui::DialogKind::WARNING));
static_assert(XODK_UI_HEADING_HEIGHT == ui::HEADING_HEIGHT && XODK_UI_TAB_HEIGHT == ui::TAB_HEIGHT && XODK_UI_TREE_ROW_HEIGHT == ui::TREE_ROW_HEIGHT);
static_assert(XODK_UI_SECTION_HEIGHT == ui::SECTION_HEIGHT && XODK_UI_DIVIDER_HEIGHT == ui::DIVIDER_HEIGHT);

namespace {

ui::Colour ToColour(xodk_ui_colour colour)
{
    return ui::Colour{colour.r, colour.g, colour.b, colour.a};
}

xodk_ui_colour FromColour(ui::Colour colour)
{
    return xodk_ui_colour{colour.r, colour.g, colour.b, colour.a};
}

ui::Rect ToRect(xodk_ui_rect rect)
{
    return ui::Rect{rect.x, rect.y, rect.w, rect.h};
}

xodk_ui_rect FromRect(const ui::Rect &rect)
{
    return xodk_ui_rect{rect.x, rect.y, rect.w, rect.h};
}

ui::Blend ToBlend(xodk_canvas_blend blend)
{
    return static_cast<ui::Blend>(blend);
}

// A C string as a C++ one; null is empty.
std::string ToString(const char *text)
{
    return text != nullptr ? std::string(text) : std::string();
}

std::vector<ui::Point> ToPoints(const xodk_ui_point *points, int count)
{
    std::vector<ui::Point> converted;
    for (int index = 0; index < count; index++)
        converted.push_back(ui::Point{points[index].x, points[index].y});
    return converted;
}

std::vector<std::string> ToStrings(const char *const *texts, int count)
{
    std::vector<std::string> converted;
    for (int index = 0; index < count; index++)
        converted.push_back(ToString(texts[index]));
    return converted;
}

ui::ButtonGlyph ToGlyph(const xodk_ui_button_glyph &glyph)
{
    return ui::ButtonGlyph{glyph.round, ToString(glyph.label), static_cast<ui::ButtonShape>(glyph.shape), ToColour(glyph.colour)};
}

// The C glyph of a C++ one; the label points into text, which the caller keeps.
xodk_ui_button_glyph FromGlyph(const ui::ButtonGlyph &glyph, const char *text)
{
    return xodk_ui_button_glyph{glyph.round, text, static_cast<xodk_ui_button_shape>(glyph.shape), FromColour(glyph.colour)};
}

std::vector<ui::Hint> ToHints(const xodk_ui_hint *hints, int count)
{
    std::vector<ui::Hint> converted;
    for (int index = 0; index < count; index++)
        converted.push_back(ui::Hint{ToGlyph(hints[index].glyph), ToString(hints[index].label)});
    return converted;
}

ui::Panel *ToPanel(xodk_ui_panel *panel)
{
    return reinterpret_cast<ui::Panel *>(panel);
}

xodk_ui_panel FromPanel(const ui::Panel &panel)
{
    return *reinterpret_cast<const xodk_ui_panel *>(&panel);
}

}  // namespace

// --- Colours and the theme

extern "C" xodk_ui_colour xodk_ui_make_colour(uint32_t rgb, float alpha)
{
    return FromColour(ui::MakeColour(rgb, alpha));
}

extern "C" xodk_ui_colour xodk_ui_fade_colour(xodk_ui_colour colour, float alpha)
{
    return FromColour(ui::FadeColour(ToColour(colour), alpha));
}

extern "C" xodk_ui_colour xodk_ui_mix_colours(xodk_ui_colour first, xodk_ui_colour second, float amount)
{
    return FromColour(ui::MixColours(ToColour(first), ToColour(second), amount));
}

extern "C" xodk_ui_theme xodk_ui_plain_theme(void)
{
    ui::Theme theme = ui::PlainTheme();
    return *reinterpret_cast<const xodk_ui_theme *>(&theme);
}

extern "C" void xodk_ui_set_theme(const xodk_ui_theme *theme)
{
    ui::SetTheme(*reinterpret_cast<const ui::Theme *>(theme));
}

extern "C" xodk_ui_theme xodk_ui_get_theme(void)
{
    return *reinterpret_cast<const xodk_ui_theme *>(&ui::GetTheme());
}

// --- The screen and its frames

extern "C" bool xodk_ui_open(const xodk_ui_theme *theme)
{
    return ui::Open(theme != nullptr ? *reinterpret_cast<const ui::Theme *>(theme) : ui::PlainTheme());
}

extern "C" bool xodk_ui_open_overlay(const xodk_ui_theme *theme)
{
    return ui::OpenOverlay(theme != nullptr ? *reinterpret_cast<const ui::Theme *>(theme) : ui::PlainTheme());
}

extern "C" bool xodk_ui_open_waiting(const xodk_ui_theme *theme, bool wait_for_pads)
{
    return ui::Open(theme != nullptr ? *reinterpret_cast<const ui::Theme *>(theme) : ui::PlainTheme(), wait_for_pads);
}

extern "C" bool xodk_ui_open_with_settings(const xodk_ui_theme *theme, bool wait_for_pads, const xodk_canvas_open_settings *settings)
{
    return ui::Open(theme != nullptr ? *reinterpret_cast<const ui::Theme *>(theme) : ui::PlainTheme(), wait_for_pads,
                    *reinterpret_cast<const graphics::canvas::OpenSettings *>(settings));
}

extern "C" void xodk_ui_close(void)
{
    ui::Close();
}

extern "C" xodk_ui_rect xodk_ui_get_screen_area(void)
{
    return FromRect(ui::GetScreenArea());
}

extern "C" void xodk_ui_begin_frame(void)
{
    ui::BeginFrame();
}

extern "C" void xodk_ui_end_frame(void)
{
    ui::EndFrame();
}

extern "C" void xodk_ui_set_translator(const char *(*translate)(const char *english, void *data), void *data)
{
    if (translate == nullptr) {
        ui::SetTranslator({});
        return;
    }
    ui::SetTranslator([translate, data](std::string_view english) {
        std::string key(english);
        const char *word = translate(key.c_str(), data);
        return word != nullptr ? std::string(word) : key;
    });
}

extern "C" const char *xodk_ui_translate(const char *english, char *buffer, size_t capacity)
{
    if (buffer == nullptr || capacity == 0)
        return buffer;
    std::string word = ui::Translate(ToString(english));
    size_t length = std::min(word.size(), capacity - 1);
    std::memcpy(buffer, word.data(), length);
    buffer[length] = '\0';
    return buffer;
}

extern "C" xodk_ui_frame_statistics xodk_ui_get_frame_statistics(void)
{
    ui::FrameStatistics statistics = ui::GetFrameStatistics();
    return xodk_ui_frame_statistics{statistics.draws, statistics.vertices, statistics.milliseconds};
}

extern "C" void xodk_ui_draw_debug_overlay(void)
{
    ui::DrawDebugOverlay();
}

extern "C" void xodk_ui_draw_debug_bounds(const xodk_ui_rect *rects, int count)
{
    std::vector<ui::Rect> converted;
    for (int index = 0; rects != nullptr && index < count; index++)
        converted.push_back(ToRect(rects[index]));
    ui::DrawDebugBounds(converted);
}

extern "C" float xodk_ui_get_time(void)
{
    return ui::GetTime();
}

extern "C" float xodk_ui_get_frame_seconds(void)
{
    return ui::GetFrameSeconds();
}

extern "C" float xodk_ui_smooth_step(float t)
{
    return ui::SmoothStep(t);
}

extern "C" float xodk_ui_approach(float value, float target, float step)
{
    return ui::Approach(value, target, step);
}

// --- Shapes

extern "C" void xodk_ui_fill_corners(xodk_ui_rect rect, xodk_ui_colour top_left, xodk_ui_colour top_right, xodk_ui_colour bottom_right,
                                     xodk_ui_colour bottom_left, xodk_canvas_blend blend)
{
    ui::FillCorners(ToRect(rect), ToColour(top_left), ToColour(top_right), ToColour(bottom_right), ToColour(bottom_left), ToBlend(blend));
}

extern "C" void xodk_ui_fill_down(xodk_ui_rect rect, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend)
{
    ui::FillDown(ToRect(rect), ToColour(top), ToColour(bottom), ToBlend(blend));
}

extern "C" void xodk_ui_fill_across(xodk_ui_rect rect, xodk_ui_colour left, xodk_ui_colour right, xodk_canvas_blend blend)
{
    ui::FillAcross(ToRect(rect), ToColour(left), ToColour(right), ToBlend(blend));
}

extern "C" void xodk_ui_fill_polygon(const xodk_ui_point *points, int count, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend)
{
    ui::FillPolygon(ToPoints(points, count), ToColour(top), ToColour(bottom), ToBlend(blend));
}

extern "C" void xodk_ui_fill_band(const xodk_ui_point *outer, const xodk_ui_point *inner, int count, xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::FillBand(ToPoints(outer, count), ToPoints(inner, count), ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_fill_rounded(xodk_ui_rect rect, float radius, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend)
{
    ui::FillRounded(ToRect(rect), radius, ToColour(top), ToColour(bottom), ToBlend(blend));
}

extern "C" void xodk_ui_stroke_rounded(xodk_ui_rect rect, float radius, float width, xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::StrokeRounded(ToRect(rect), radius, width, ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_fill_rounded_top(xodk_ui_rect rect, float radius, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend)
{
    ui::FillRoundedTop(ToRect(rect), radius, ToColour(top), ToColour(bottom), ToBlend(blend));
}

extern "C" void xodk_ui_draw_rounded_texture(const xodk_canvas_texture *texture, xodk_ui_rect rect, float radius, xodk_ui_colour colour,
                                             xodk_canvas_blend blend)
{
    ui::DrawRoundedTexture(reinterpret_cast<const graphics::canvas::Texture *>(texture), ToRect(rect), radius, ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_draw_rounded_texture_region(const xodk_canvas_texture *texture, xodk_ui_rect rect, float radius, xodk_ui_rect source,
                                                    xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::DrawRoundedTexture(reinterpret_cast<const graphics::canvas::Texture *>(texture), ToRect(rect), radius, ToRect(source), ToColour(colour),
                           ToBlend(blend));
}

extern "C" void xodk_ui_draw_glow(xodk_ui_rect rect, float radius, xodk_ui_colour colour, float spread)
{
    ui::DrawGlow(ToRect(rect), radius, ToColour(colour), spread);
}

extern "C" void xodk_ui_fill_circle(float centre_x, float centre_y, float radius, xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::FillCircle(centre_x, centre_y, radius, ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_stroke_circle(float centre_x, float centre_y, float radius, float width, xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::StrokeCircle(centre_x, centre_y, radius, width, ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_draw_star(float centre_x, float centre_y, float outer_radius, float inner_radius, xodk_ui_colour colour, xodk_canvas_blend blend)
{
    ui::DrawStar(centre_x, centre_y, outer_radius, inner_radius, ToColour(colour), ToBlend(blend));
}

extern "C" void xodk_ui_draw_spinner(float centre_x, float centre_y, float radius, xodk_ui_colour colour)
{
    ui::DrawSpinner(centre_x, centre_y, radius, ToColour(colour));
}

// --- Text

extern "C" float xodk_ui_measure_text(const char *text, float scale)
{
    return ui::MeasureText(ToString(text), scale);
}

extern "C" float xodk_ui_get_text_height(float scale)
{
    return ui::GetTextHeight(scale);
}

extern "C" void xodk_ui_draw_text(float x, float y, const char *text, xodk_ui_colour colour, float scale)
{
    ui::DrawText(x, y, ToString(text), ToColour(colour), scale);
}

extern "C" void xodk_ui_draw_text_in_font(float x, float y, const char *text, xodk_ui_colour colour, float scale, xodk_canvas_font font)
{
    ui::DrawTextInFont(x, y, ToString(text), ToColour(colour), scale, static_cast<ui::Font>(font));
}

extern "C" void xodk_ui_draw_shadowed_text(float x, float y, const char *text, xodk_ui_colour colour, float scale)
{
    ui::DrawShadowedText(x, y, ToString(text), ToColour(colour), scale);
}

extern "C" void xodk_ui_draw_glowing_text(float x, float y, const char *text, xodk_ui_colour colour, xodk_ui_colour halo, float scale)
{
    ui::DrawGlowingText(x, y, ToString(text), ToColour(colour), ToColour(halo), scale);
}

extern "C" void xodk_ui_draw_slanted_text(float x, float y, const char *text, xodk_ui_colour colour)
{
    ui::DrawSlantedText(x, y, ToString(text), ToColour(colour));
}

extern "C" void xodk_ui_draw_text_as_written(float x, float y, const char *text, xodk_ui_colour colour, float scale)
{
    ui::DrawTextAsWritten(x, y, ToString(text), ToColour(colour), scale);
}

namespace {

// The scopes xodk_ui_begin_as_written opened, the latest last; xodk_ui_end_as_written closes it.
std::vector<std::unique_ptr<ui::AsWrittenScope>> asWrittenScopes;

}  // namespace

extern "C" void xodk_ui_begin_as_written(void)
{
    asWrittenScopes.push_back(std::make_unique<ui::AsWrittenScope>());
}

extern "C" void xodk_ui_end_as_written(void)
{
    if (!asWrittenScopes.empty())
        asWrittenScopes.pop_back();
}

extern "C" float xodk_ui_find_marquee_offset(float extra, float since)
{
    return ui::FindMarqueeOffset(extra, since);
}

// --- Buttons and hints

extern "C" xodk_ui_button_glyph xodk_ui_pill_glyph(const char *label)
{
    return FromGlyph(ui::PillGlyph(ToString(label)), label);
}

extern "C" xodk_ui_button_glyph xodk_ui_round_glyph(const char *letter, xodk_ui_colour colour)
{
    return FromGlyph(ui::RoundGlyph(ToString(letter), ToColour(colour)), letter);
}

extern "C" xodk_ui_button_glyph xodk_ui_shape_glyph(xodk_ui_button_shape shape, xodk_ui_colour colour)
{
    return FromGlyph(ui::ShapeGlyph(static_cast<ui::ButtonShape>(shape), ToColour(colour)), nullptr);
}

extern "C" xodk_ui_button_glyph xodk_ui_arrow_glyph(xodk_ui_button_shape arrows)
{
    return FromGlyph(ui::ArrowGlyph(static_cast<ui::ButtonShape>(arrows)), nullptr);
}

extern "C" xodk_ui_button_glyph xodk_ui_media_glyph(xodk_ui_button_shape media)
{
    return FromGlyph(ui::MediaGlyph(static_cast<ui::ButtonShape>(media)), nullptr);
}

extern "C" void xodk_ui_draw_button_shape(xodk_ui_button_shape shape, float centre_x, float centre_y, float size, xodk_ui_colour colour)
{
    ui::DrawButtonShape(static_cast<ui::ButtonShape>(shape), centre_x, centre_y, size, ToColour(colour));
}

extern "C" xodk_ui_button_glyph xodk_ui_gamepad_glyph(xodk_gamepad_button button)
{
    auto gamepadButton = static_cast<input::gamepad::Button>(button);
    ui::ButtonGlyph glyph = ui::GamepadGlyph(gamepadButton);
    // The label of a round glyph is its letter, of a pill the button's name: both are DescribeButton's words, or none.
    const char *label = glyph.label.empty() ? nullptr : input::gamepad::DescribeButton(gamepadButton);
    return FromGlyph(glyph, label);
}

extern "C" float xodk_ui_draw_button_glyph(float x, float y, const xodk_ui_button_glyph *glyph, float size)
{
    return ui::DrawButtonGlyph(x, y, ToGlyph(*glyph), size);
}

extern "C" float xodk_ui_draw_hint(float x, float y, const xodk_ui_hint *hint)
{
    return ui::DrawHint(x, y, ui::Hint{ToGlyph(hint->glyph), ToString(hint->label)});
}

extern "C" float xodk_ui_draw_hints(float x, float y, const xodk_ui_hint *hints, int count)
{
    return ui::DrawHints(x, y, ToHints(hints, count));
}

extern "C" float xodk_ui_measure_hints(const xodk_ui_hint *hints, int count)
{
    return ui::MeasureHints(ToHints(hints, count));
}

extern "C" float xodk_ui_get_hints_height(void)
{
    return ui::GetHintsHeight();
}

extern "C" float xodk_ui_get_heading_height(void)
{
    return ui::GetHeadingHeight();
}

extern "C" float xodk_ui_get_section_height(void)
{
    return ui::GetSectionHeight();
}

// --- Panels

// --- Layout

extern "C" xodk_ui_stack xodk_ui_make_stack(xodk_ui_rect area, float gap)
{
    return xodk_ui_stack{area, area.y, gap};
}

extern "C" xodk_ui_rect xodk_ui_stack_row(xodk_ui_stack *stack, float height)
{
    xodk_ui_rect row{stack->area.x, stack->top, stack->area.w, height};
    stack->top += height + stack->gap;
    return row;
}

extern "C" void xodk_ui_stack_space(xodk_ui_stack *stack, float height)
{
    stack->top += height;
}

extern "C" xodk_ui_rect xodk_ui_stack_rest(const xodk_ui_stack *stack)
{
    float bottom = stack->area.y + stack->area.h;
    return xodk_ui_rect{stack->area.x, stack->top, stack->area.w, bottom > stack->top ? bottom - stack->top : 0.0f};
}

extern "C" void xodk_ui_split_columns(xodk_ui_rect area, const float *weights, int count, float gap, xodk_ui_rect *columns)
{
    std::vector<ui::Rect> split = weights != nullptr ? ui::SplitColumns(ToRect(area), std::span<const float>(weights, static_cast<size_t>(count)), gap)
                                                     : ui::SplitColumns(ToRect(area), count, gap);
    for (size_t index = 0; index < split.size(); index++)
        columns[index] = FromRect(split[index]);
}

extern "C" float xodk_ui_centre_in(xodk_ui_rect row, float height)
{
    return ui::CentreIn(ToRect(row), height);
}

extern "C" xodk_ui_rect xodk_ui_inset(xodk_ui_rect rect, float by)
{
    return FromRect(ui::Inset(ToRect(rect), by));
}

extern "C" float xodk_ui_draw_fitted_text(float x, float y, float width, const char *text, xodk_ui_colour colour, float largest, float smallest,
                                          int max_lines)
{
    return ui::DrawFittedText(x, y, ui::FitText(ToString(text), width, largest, smallest, max_lines), ToColour(colour));
}

extern "C" float xodk_ui_draw_fitted_text_in_font(float x, float y, float width, const char *text, xodk_ui_colour colour, float largest, float smallest,
                                                  int max_lines, xodk_canvas_font font)
{
    auto textFont = static_cast<ui::Font>(font);
    return ui::DrawFittedText(x, y, ui::FitText(ToString(text), width, largest, smallest, max_lines, textFont), ToColour(colour), 2, textFont);
}

extern "C" xodk_ui_panel xodk_ui_draw_panel(xodk_ui_rect rect, float padding)
{
    return FromPanel(ui::DrawPanel(ToRect(rect), padding));
}

extern "C" void xodk_ui_draw_panel_heading(xodk_ui_panel *panel, const char *heading)
{
    ui::DrawPanelHeading(*ToPanel(panel), ToString(heading));
}

extern "C" void xodk_ui_draw_panel_section(xodk_ui_panel *panel, const char *heading, const char *note, const char *right)
{
    ui::DrawPanelSection(*ToPanel(panel), ToString(heading), ToString(note), ToString(right));
}

extern "C" void xodk_ui_draw_panel_divider(xodk_ui_panel *panel)
{
    ui::DrawPanelDivider(*ToPanel(panel));
}

extern "C" void xodk_ui_draw_heading(float x, float y, float width, const char *heading)
{
    ui::DrawHeading(x, y, width, ToString(heading));
}

extern "C" void xodk_ui_draw_section_heading(float x, float y, float width, const char *heading, const char *note, const char *right)
{
    ui::DrawSectionHeading(x, y, width, ToString(heading), ToString(note), ToString(right));
}

extern "C" void xodk_ui_draw_divider(float x, float y, float width)
{
    ui::DrawDivider(x, y, width);
}

// --- Tabs

extern "C" xodk_ui_panel xodk_ui_draw_tabs(xodk_ui_rect area, const char *const *labels, int count, int selected, xodk_ui_tabs_state *state)
{
    return FromPanel(ui::DrawTabs(ToRect(area), ToStrings(labels, count), selected, *reinterpret_cast<ui::TabsState *>(state)));
}

namespace {

ui::TabsOptions ToTabsOptions(const xodk_ui_tabs_options *options)
{
    if (options == nullptr)
        return ui::TabsOptions{};
    return ui::TabsOptions{options->detached, options->gap, options->height};
}

}  // namespace

extern "C" xodk_ui_panel xodk_ui_draw_tabs_with_options(xodk_ui_rect area, const char *const *labels, int count, int selected, xodk_ui_tabs_state *state,
                                                        const xodk_ui_tabs_options *options)
{
    return FromPanel(
        ui::DrawTabs(ToRect(area), ToStrings(labels, count), selected, *reinterpret_cast<ui::TabsState *>(state), ToTabsOptions(options)));
}

extern "C" xodk_ui_rect xodk_ui_get_tabs_panel_area_with_options(xodk_ui_rect area, const xodk_ui_tabs_options *options)
{
    return FromRect(ui::GetTabsPanelArea(ToRect(area), ToTabsOptions(options)));
}

// --- Lists and trees

extern "C" void xodk_ui_draw_selection_bar(xodk_ui_rect row)
{
    ui::DrawSelectionBar(ToRect(row));
}

extern "C" void xodk_ui_draw_sliding_selection_bar(xodk_ui_rect row, xodk_ui_list_state *state)
{
    ui::DrawSelectionBar(ToRect(row), *reinterpret_cast<ui::ListState *>(state));
}

extern "C" xodk_ui_list_view xodk_ui_begin_list(xodk_ui_rect area, int row_count, float row_height, int selected, xodk_ui_list_state *state, bool selection_bar)
{
    ui::ListView list = ui::BeginList(ToRect(area), row_count, row_height, selected, *reinterpret_cast<ui::ListState *>(state), selection_bar);
    return *reinterpret_cast<const xodk_ui_list_view *>(&list);
}

extern "C" xodk_ui_rect xodk_ui_list_row(const xodk_ui_list_view *list, int index)
{
    return FromRect(ui::ListRow(*reinterpret_cast<const ui::ListView *>(list), index));
}

extern "C" bool xodk_ui_is_row_visible(const xodk_ui_list_view *list, int index)
{
    return ui::IsRowVisible(*reinterpret_cast<const ui::ListView *>(list), index);
}

extern "C" void xodk_ui_end_list(const xodk_ui_list_view *list)
{
    ui::EndList(*reinterpret_cast<const ui::ListView *>(list));
}

extern "C" void xodk_ui_draw_scrollbar(xodk_ui_rect track, float content_height, float visible, float scroll)
{
    ui::DrawScrollbar(ToRect(track), content_height, visible, scroll);
}

extern "C" xodk_ui_scroll_view xodk_ui_begin_scroll(xodk_ui_rect area, float content_height, xodk_ui_scroll_state *state)
{
    ui::ScrollView view = ui::BeginScroll(ToRect(area), content_height, *reinterpret_cast<ui::ScrollState *>(state));
    xodk_ui_scroll_view result;
    std::memcpy(&result, &view, sizeof(result));
    return result;
}

extern "C" void xodk_ui_end_scroll(const xodk_ui_scroll_view *view)
{
    ui::EndScroll(*reinterpret_cast<const ui::ScrollView *>(view));
}

extern "C" void xodk_ui_scroll_by(xodk_ui_scroll_state *state, float units)
{
    ui::ScrollBy(*reinterpret_cast<ui::ScrollState *>(state), units);
}

extern "C" void xodk_ui_scroll_to_show(xodk_ui_scroll_state *state, float top, float height, float visible)
{
    ui::ScrollToShow(*reinterpret_cast<ui::ScrollState *>(state), top, height, visible);
}

extern "C" bool xodk_ui_press_scroll(xodk_ui_scroll_state *state, xodk_gamepad_button button, float step, float page)
{
    return ui::PressScroll(*reinterpret_cast<ui::ScrollState *>(state), static_cast<xodk::input::gamepad::Button>(button), step, page);
}

extern "C" xodk_canvas_point xodk_ui_begin_offset(float x, float y)
{
    graphics::canvas::Point before = graphics::canvas::GetOffset();
    graphics::canvas::SetOffset(before.x + x, before.y + y);
    return xodk_canvas_point{before.x, before.y};
}

extern "C" void xodk_ui_end_offset(xodk_canvas_point before)
{
    graphics::canvas::SetOffset(before.x, before.y);
}

extern "C" void xodk_ui_start_transition(xodk_ui_transition *transition, float to, float seconds, xodk_ui_ease ease)
{
    ui::StartTransition(*reinterpret_cast<ui::Transition *>(transition), to, seconds, static_cast<ui::Ease>(ease));
}

extern "C" float xodk_ui_get_transition_value(const xodk_ui_transition *transition)
{
    return ui::GetTransitionValue(*reinterpret_cast<const ui::Transition *>(transition));
}

extern "C" bool xodk_ui_is_transition_done(const xodk_ui_transition *transition)
{
    return ui::IsTransitionDone(*reinterpret_cast<const ui::Transition *>(transition));
}

extern "C" float xodk_ui_get_tab_slide(const xodk_ui_tabs_state *state)
{
    return ui::GetTabSlide(*reinterpret_cast<const ui::TabsState *>(state));
}

extern "C" void xodk_ui_draw_tree(xodk_ui_rect area, const xodk_ui_tree_node *nodes, int count, int selected, xodk_ui_list_state *state)
{
    std::vector<ui::TreeNode> converted;
    for (int index = 0; index < count; index++) {
        const xodk_ui_tree_node &node = nodes[index];
        ui::TreeNode tree;
        tree.depth = node.depth;
        tree.label = ToString(node.label);
        tree.labelScale = node.label_scale > 0 ? node.label_scale : 1;
        tree.icon = static_cast<ui::TreeIcon>(node.icon);
        tree.expandable = node.expandable;
        tree.open = node.open;
        tree.highlighted = node.highlighted;
        tree.detail = ToString(node.detail);
        tree.note = ToString(node.note);
        tree.info = ToString(node.info);
        tree.infoInAccent = node.info_in_accent;
        converted.push_back(tree);
    }
    ui::DrawTree(ToRect(area), converted, selected, *reinterpret_cast<ui::ListState *>(state));
}

extern "C" void xodk_ui_draw_tree_arrow(float centre_x, float centre_y, bool open, xodk_ui_colour colour)
{
    ui::DrawTreeArrow(centre_x, centre_y, open, ToColour(colour));
}

extern "C" void xodk_ui_draw_folder_icon(float x, float y, xodk_ui_colour colour)
{
    ui::DrawFolderIcon(x, y, ToColour(colour));
}

extern "C" void xodk_ui_draw_file_icon(float x, float y, xodk_ui_colour colour)
{
    ui::DrawFileIcon(x, y, ToColour(colour));
}

// --- Controls

extern "C" void xodk_ui_draw_lamp(float x, float y, xodk_ui_lamp lamp)
{
    ui::DrawLamp(x, y, static_cast<ui::Lamp>(lamp));
}

extern "C" xodk_ui_colour xodk_ui_get_lamp_text_colour(xodk_ui_lamp lamp)
{
    return FromColour(ui::GetLampTextColour(static_cast<ui::Lamp>(lamp)));
}

extern "C" float xodk_ui_draw_status(float x, float y, float width, const char *name, xodk_ui_lamp lamp, const xodk_ui_status_line *lines, int count)
{
    std::vector<ui::StatusLine> converted;
    for (int index = 0; index < count; index++)
        converted.push_back(ui::StatusLine{ToString(lines[index].text), ToColour(lines[index].colour)});
    return ui::DrawStatus(x, y, width, ToString(name), static_cast<ui::Lamp>(lamp), converted);
}

extern "C" float xodk_ui_draw_radio(float x, float y, const char *label, bool on, bool highlighted, bool usable, bool accent_when_on)
{
    return ui::DrawRadio(x, y, ToString(label), on, highlighted, usable, accent_when_on);
}

extern "C" float xodk_ui_draw_choices(float x, float y, const char *const *labels, int count, int chosen, int highlighted)
{
    return ui::DrawChoices(x, y, ToStrings(labels, count), chosen, highlighted);
}

namespace {

ui::ChoicesOptions ToChoicesOptions(const xodk_ui_choices_options *options)
{
    ui::ChoicesOptions converted;
    if (options == nullptr)
        return converted;
    converted.height = options->height;
    if (options->own_font)
        converted.font = static_cast<ui::Font>(options->font);
    converted.gap = options->gap;
    converted.hideBorder = options->hide_border;
    converted.stillRing = options->still_ring;
    return converted;
}

}  // namespace

extern "C" float xodk_ui_draw_choices_with_options(float x, float y, const char *const *labels, int count, int chosen, int highlighted,
                                                   const xodk_ui_choices_options *options)
{
    return ui::DrawChoices(x, y, ToStrings(labels, count), chosen, highlighted, ToChoicesOptions(options));
}

extern "C" float xodk_ui_get_choices_height(const xodk_ui_choices_options *options)
{
    return ui::GetChoicesHeight(ToChoicesOptions(options));
}

namespace {

ui::BoxButtonOptions ToBoxButtonOptions(const xodk_ui_box_button_options *options)
{
    if (options == nullptr)
        return ui::BoxButtonOptions{};
    return ui::BoxButtonOptions{options->text_scale, options->shine, options->chevron, static_cast<ui::ButtonShape>(options->symbol)};
}

}  // namespace

extern "C" void xodk_ui_draw_box_button(xodk_ui_rect button, const char *label, bool lit, const xodk_ui_box_button_options *options)
{
    ui::DrawBoxButton(ToRect(button), ToString(label), lit, ToBoxButtonOptions(options));
}

extern "C" float xodk_ui_measure_box_button(const char *label, float height, const xodk_ui_box_button_options *options)
{
    return ui::MeasureBoxButton(ToString(label), height, ToBoxButtonOptions(options));
}

extern "C" float xodk_ui_draw_switch(float x, float y, bool on, bool highlighted, bool usable)
{
    return ui::DrawSwitch(x, y, on, highlighted, usable);
}

extern "C" void xodk_ui_draw_slider(xodk_ui_rect track, float fraction, bool highlighted, bool usable)
{
    ui::DrawSlider(ToRect(track), fraction, highlighted, usable);
}

extern "C" float xodk_ui_draw_selector(float x, float y, const char *text, bool previous, bool next, const xodk_ui_colour *colour)
{
    std::optional<ui::Colour> selectorColour;
    if (colour != nullptr)
        selectorColour = ToColour(*colour);
    return ui::DrawSelector(x, y, ToString(text), previous, next, selectorColour);
}

extern "C" float xodk_ui_measure_selector(const char *text)
{
    return ui::MeasureSelector(ToString(text));
}

extern "C" float xodk_ui_get_selector_height(void)
{
    return ui::GetSelectorHeight();
}

namespace {

ui::SelectorOptions ToSelectorOptions(const xodk_ui_selector_options *options)
{
    ui::SelectorOptions converted;
    if (options == nullptr)
        return converted;
    if (options->own_colour)
        converted.colour = ToColour(options->colour);
    converted.height = options->height;
    converted.highlighted = options->highlighted;
    return converted;
}

}  // namespace

extern "C" float xodk_ui_draw_selector_with_options(float x, float y, const char *text, bool previous, bool next,
                                                    const xodk_ui_selector_options *options)
{
    return ui::DrawSelector(x, y, ToString(text), previous, next, ToSelectorOptions(options));
}

extern "C" float xodk_ui_get_selector_height_with_options(const xodk_ui_selector_options *options)
{
    return ui::GetSelectorHeight(ToSelectorOptions(options));
}

extern "C" float xodk_ui_measure_switch(void)
{
    return ui::MeasureSwitch();
}

extern "C" float xodk_ui_get_switch_height(void)
{
    return ui::GetSwitchHeight();
}

extern "C" void xodk_ui_draw_progress_bar(xodk_ui_rect bar, float fraction, bool warning)
{
    ui::DrawProgressBar(ToRect(bar), fraction, warning);
}

extern "C" void xodk_ui_draw_sweep_bar(xodk_ui_rect bar)
{
    ui::DrawSweepBar(ToRect(bar));
}

extern "C" void xodk_ui_draw_warning_sign(float x, float y, float width, xodk_ui_colour colour)
{
    ui::DrawWarningSign(x, y, width, ToColour(colour));
}

// --- Dialogs

namespace {

std::vector<ui::TextRun> ToRuns(const xodk_ui_text_run *runs, int count)
{
    std::vector<ui::TextRun> converted;
    for (int index = 0; runs != nullptr && index < count; index++) {
        const xodk_ui_text_run &run = runs[index];
        std::optional<ui::Font> font;
        if (run.has_font)
            font = static_cast<ui::Font>(run.font);
        converted.push_back(ui::TextRun{ToString(run.text), ToColour(run.colour), run.scale > 0 ? run.scale : 1.0f, font});
    }
    return converted;
}

ui::Dialog ToDialog(const xodk_ui_dialog &dialog)
{
    ui::Dialog converted;
    converted.detailRuns = ToRuns(dialog.detail_runs, dialog.detail_run_count);
    converted.kind = static_cast<ui::DialogKind>(dialog.kind);
    converted.title = ToString(dialog.title);
    converted.detail = ToString(dialog.detail);
    converted.alert = ToString(dialog.alert);
    converted.body = ToString(dialog.body);
    if (dialog.confirm != nullptr)
        converted.confirm = dialog.confirm;
    if (dialog.cancel != nullptr)
        converted.cancel = dialog.cancel;
    if (dialog.ok != nullptr)
        converted.ok = dialog.ok;
    converted.canConfirm = dialog.can_confirm;
    converted.progress = dialog.has_progress ? dialog.progress : -1.0f;
    converted.sweep = dialog.sweep;
    converted.timeout = dialog.timeout;
    converted.timeoutAnswer = static_cast<ui::DialogAnswer>(dialog.timeout_answer);
    converted.timeoutWithController = !dialog.timeout_without_controller_only;
    converted.showCountdown = dialog.show_countdown;
    converted.closeWithB = !dialog.notice_ignores_b;
    converted.cancellable = dialog.cancellable;
    converted.alternative = ToString(dialog.alternative);
    converted.alternativeButton = static_cast<input::gamepad::Button>(dialog.alternative_button);
    if (dialog.has_legend)
        converted.legend = ui::Point{dialog.legend_x, dialog.legend_y};
    for (int index = 0; dialog.close_buttons != nullptr && index < dialog.close_button_count; index++)
        converted.closeButtons.push_back(static_cast<input::gamepad::Button>(dialog.close_buttons[index]));
    return converted;
}

ui::DrawBehind ToDrawBehind(xodk_ui_draw_behind behind, void *context)
{
    if (behind == nullptr)
        return {};
    return [behind, context] {
        behind(context);
    };
}

}  // namespace

extern "C" float xodk_ui_measure_runs(const xodk_ui_text_run *runs, int count)
{
    return ui::MeasureRuns(ToRuns(runs, count));
}

extern "C" float xodk_ui_draw_runs(float x, float y, const xodk_ui_text_run *runs, int count)
{
    return ui::DrawRuns(x, y, ToRuns(runs, count));
}

extern "C" void xodk_ui_draw_dialog(xodk_ui_rect area, const xodk_ui_dialog *dialog)
{
    ui::DrawDialog(ToRect(area), ToDialog(*dialog));
}

extern "C" xodk_ui_dialog_answer xodk_ui_press_dialog(const xodk_ui_dialog *dialog, xodk_gamepad_button button)
{
    return static_cast<xodk_ui_dialog_answer>(ui::PressDialog(ToDialog(*dialog), static_cast<input::gamepad::Button>(button)));
}

extern "C" void xodk_ui_draw_dialog_hints(float x, float y, const xodk_ui_dialog *dialog)
{
    ui::DrawHints(x, y, ui::GetDialogHints(ToDialog(*dialog)));
}

namespace {

std::optional<ui::Rect> ToArea(const xodk_ui_rect *area)
{
    if (area == nullptr)
        return std::nullopt;
    return ToRect(*area);
}

}  // namespace

extern "C" bool xodk_ui_ask(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area)
{
    return ui::Ask(ToDialog(*dialog), ToDrawBehind(behind, context), ToArea(area));
}

extern "C" xodk_ui_dialog_answer xodk_ui_ask_for_answer(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area)
{
    return static_cast<xodk_ui_dialog_answer>(ui::AskForAnswer(ToDialog(*dialog), ToDrawBehind(behind, context), ToArea(area)));
}

extern "C" void xodk_ui_notify(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area)
{
    ui::Notify(ToDialog(*dialog), ToDrawBehind(behind, context), ToArea(area));
}

extern "C" bool xodk_ui_wait(const xodk_ui_dialog *dialog, xodk_ui_wait_step step, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area)
{
    // The step sees the dialog as C: its progress and body (pointing at the title's text) carried back each frame.
    xodk_ui_dialog shown = *dialog;
    return ui::Wait(ToDialog(*dialog), [&shown, step, context](ui::Dialog &waited) {
        bool done = step(&shown, context);
        waited.progress = shown.has_progress ? shown.progress : -1.0f;
        waited.body = ToString(shown.body);
        waited.sweep = shown.sweep;
        return done;
    }, ToDrawBehind(behind, context), ToArea(area));
}

// --- Text boxes, the on-screen keyboard, toasts

namespace {

// The C text box as a C++ one, and the C++ one's text and caret copied back into the C buffer.
ui::TextBoxState ToTextBox(const xodk_ui_text_box &box)
{
    ui::TextBoxState state{box.text != nullptr ? std::string(box.text) : std::string(), box.caret, box.capacity > 0 ? box.capacity - 1 : 0};
    return state;
}

void CopyBack(const ui::TextBoxState &state, xodk_ui_text_box *box)
{
    if (box->text == nullptr || box->capacity == 0)
        return;
    size_t length = std::min(state.text.size(), box->capacity - 1);
    std::memcpy(box->text, state.text.data(), length);
    box->text[length] = '\0';
    box->caret = std::min(state.caret, length);
}

}  // namespace

extern "C" void xodk_ui_draw_text_box(xodk_ui_rect box, const xodk_ui_text_box *state, bool focused, const char *placeholder, bool password)
{
    ui::DrawTextBox(ToRect(box), ToTextBox(*state), focused, ToString(placeholder), password);
}

extern "C" void xodk_ui_open_keyboard(xodk_ui_keyboard_state *keyboard, xodk_ui_keyboard_layout layout, bool capitals)
{
    ui::OpenKeyboard(*reinterpret_cast<ui::KeyboardState *>(keyboard), static_cast<ui::KeyboardLayout>(layout), capitals);
}

extern "C" xodk_ui_keyboard_result xodk_ui_press_keyboard(xodk_ui_keyboard_state *keyboard, xodk_ui_text_box *box, xodk_gamepad_button button)
{
    ui::TextBoxState state = ToTextBox(*box);
    ui::KeyboardResult result = ui::PressKeyboard(*reinterpret_cast<ui::KeyboardState *>(keyboard), state, static_cast<input::gamepad::Button>(button));
    CopyBack(state, box);
    return static_cast<xodk_ui_keyboard_result>(result);
}

extern "C" xodk_ui_rect xodk_ui_place_keyboard(const xodk_ui_keyboard_state *keyboard, xodk_ui_rect within, float y, bool hints)
{
    return FromRect(ui::PlaceKeyboard(*reinterpret_cast<const ui::KeyboardState *>(keyboard), ToRect(within), y, hints));
}

namespace {

// The C fields as C++ ones, pointing at the same values; the text boxes are copied into boxes, which must outlive them.
std::vector<ui::Field> ToFields(const xodk_ui_field *fields, int count, std::vector<ui::TextBoxState> &boxes)
{
    std::vector<ui::Field> converted;
    boxes.clear();
    boxes.reserve(static_cast<size_t>(std::max(count, 0)));
    for (int index = 0; fields != nullptr && index < count; index++) {
        const xodk_ui_field &field = fields[index];
        ui::Field made;
        made.kind = static_cast<ui::FieldKind>(field.kind);
        made.label = ToString(field.label);
        made.on = field.on;
        made.value = field.value;
        for (int choice = 0; field.choices != nullptr && choice < field.choice_count; choice++)
            made.choices.push_back(ToString(field.choices[choice]));
        made.minimum = field.minimum;
        made.maximum = field.maximum;
        made.shownStep = field.shown_step != 0 ? field.shown_step : 1;
        made.suffix = ToString(field.suffix);
        if (field.text != nullptr) {
            boxes.push_back(ToTextBox(*field.text));
            made.text = &boxes.back();
        }
        made.usable = !field.unusable;
        converted.push_back(made);
    }
    return converted;
}

}  // namespace

extern "C" void xodk_ui_draw_form(xodk_ui_rect area, const xodk_ui_field *fields, int count, xodk_ui_form_state *state, float row_height, bool selection)
{
    std::vector<ui::TextBoxState> boxes;
    std::vector<ui::Field> converted = ToFields(fields, count, boxes);
    ui::DrawForm(ToRect(area), converted, *reinterpret_cast<ui::FormState *>(state), row_height > 0 ? row_height : 36, selection);
}

namespace {

ui::FormOptions ToFormOptions(const xodk_ui_form_options *options)
{
    ui::FormOptions converted;
    if (options == nullptr)
        return converted;
    converted.selectorHeight = options->selector_height;
    converted.controlRings = options->control_rings;
    if (options->own_label_indent)
        converted.labelIndent = options->label_indent;
    converted.labelShare = options->label_share;
    return converted;
}

}  // namespace

extern "C" void xodk_ui_draw_form_with_options(xodk_ui_rect area, const xodk_ui_field *fields, int count, xodk_ui_form_state *state, float row_height,
                                               bool selection, const xodk_ui_form_options *options)
{
    std::vector<ui::TextBoxState> boxes;
    std::vector<ui::Field> converted = ToFields(fields, count, boxes);
    ui::DrawForm(ToRect(area), converted, *reinterpret_cast<ui::FormState *>(state), row_height > 0 ? row_height : 36, selection,
                 ToFormOptions(options));
}

extern "C" xodk_ui_form_result xodk_ui_press_form(const xodk_ui_field *fields, int count, xodk_ui_form_state *state, xodk_gamepad_button button, int *field)
{
    std::vector<ui::TextBoxState> boxes;
    std::vector<ui::Field> converted = ToFields(fields, count, boxes);
    ui::FormPress press = ui::PressForm(converted, *reinterpret_cast<ui::FormState *>(state), static_cast<input::gamepad::Button>(button));
    if (field != nullptr)
        *field = press.field;
    return static_cast<xodk_ui_form_result>(press.result);
}

extern "C" void xodk_ui_draw_keyboard(xodk_ui_rect area, const xodk_ui_keyboard_state *keyboard, bool hints)
{
    ui::DrawKeyboard(ToRect(area), *reinterpret_cast<const ui::KeyboardState *>(keyboard), hints);
}

extern "C" void xodk_ui_show_toast(xodk_ui_toast *toast, const char *text, float seconds)
{
    toast->text = text;
    toast->shown_at = ui::GetTime();
    toast->seconds = seconds;
}

extern "C" void xodk_ui_draw_toast(const xodk_ui_toast *toast, float centre_x, float y)
{
    ui::DrawToast(ui::Toast{ToString(toast->text), toast->shown_at, toast->seconds}, centre_x, y);
}

namespace {

ui::ToastOptions ToToastOptions(const xodk_ui_toast_options *options)
{
    ui::ToastOptions converted;
    if (options == nullptr)
        return converted;
    if (options->own_fill) {
        converted.fillTop = ToColour(options->fill_top);
        converted.fillBottom = ToColour(options->fill_bottom);
    }
    if (options->own_edge)
        converted.edge = ToColour(options->edge);
    converted.edgeWidth = options->edge_width;
    if (options->own_text)
        converted.text = ToColour(options->text);
    if (options->own_font)
        converted.font = static_cast<ui::Font>(options->font);
    converted.textScale = options->text_scale > 0 ? options->text_scale : 1;
    converted.height = options->height;
    converted.sidePadding = options->side_padding;
    converted.cornerRadius = options->corner_radius;
    converted.fadeInSeconds = options->fade_in_seconds;
    converted.fadeOutSeconds = options->fade_out_seconds;
    converted.hideGlow = options->hide_glow;
    return converted;
}

}  // namespace

extern "C" void xodk_ui_draw_toast_with_options(const xodk_ui_toast *toast, float centre_x, float y, const xodk_ui_toast_options *options)
{
    ui::DrawToast(ui::Toast{ToString(toast->text), toast->shown_at, toast->seconds}, centre_x, y, ToToastOptions(options));
}

extern "C" float xodk_ui_get_toast_height(const xodk_ui_toast_options *options)
{
    return ui::GetToastHeight(ToToastOptions(options));
}

// --- Tabs, lists, controls, menus and navigation added later

extern "C" xodk_ui_rect xodk_ui_get_tabs_panel_area(xodk_ui_rect area)
{
    return FromRect(ui::GetTabsPanelArea(ToRect(area)));
}

extern "C" int xodk_ui_press_tabs(int selected, int count, xodk_gamepad_button button)
{
    return ui::PressTabs(selected, count, static_cast<input::gamepad::Button>(button));
}

extern "C" xodk_ui_list_view xodk_ui_begin_list_with_heights(xodk_ui_rect area, const float *row_heights, int count, int selected, xodk_ui_list_state *state,
                                                              bool selection_bar)
{
    ui::ListView list = ui::BeginList(ToRect(area), std::span<const float>(row_heights, static_cast<size_t>(count)), selected,
                                      *reinterpret_cast<ui::ListState *>(state), selection_bar);
    return *reinterpret_cast<const xodk_ui_list_view *>(&list);
}

extern "C" int xodk_ui_step_selection(const bool *selectable, int count, int selected, int step, bool wrap)
{
    return ui::StepSelection(std::vector<bool>(selectable, selectable + count), selected, step, wrap);
}

extern "C" float xodk_ui_draw_badge(float x, float y, const char *text, xodk_ui_colour colour)
{
    return ui::DrawBadge(x, y, ToString(text), ToColour(colour));
}

extern "C" float xodk_ui_draw_check_box(float x, float y, const char *label, bool checked, bool highlighted, bool usable, const xodk_ui_colour *label_colour)
{
    std::optional<ui::Colour> colour;
    if (label_colour != nullptr)
        colour = ToColour(*label_colour);
    return ui::DrawCheckBox(x, y, ToString(label), checked, highlighted, usable, colour);
}

extern "C" float xodk_ui_measure_badge(const char *text)
{
    return ui::MeasureBadge(ToString(text));
}

extern "C" float xodk_ui_get_badge_height(void)
{
    return ui::GetBadgeHeight();
}

extern "C" float xodk_ui_get_lamp_size(void)
{
    return ui::GetLampSize();
}

extern "C" float xodk_ui_get_radio_mark_size(void)
{
    return ui::GetRadioMarkSize();
}

extern "C" float xodk_ui_get_check_box_mark_size(void)
{
    return ui::GetCheckBoxMarkSize();
}

extern "C" void xodk_ui_draw_centred_text(float centre_x, float y, const char *text, xodk_ui_colour colour, float scale)
{
    ui::DrawCentredText(centre_x, y, ToString(text), ToColour(colour), scale);
}

extern "C" xodk_ui_direction xodk_ui_get_direction(xodk_gamepad_button button)
{
    return static_cast<xodk_ui_direction>(ui::GetDirection(static_cast<input::gamepad::Button>(button)));
}

namespace {

std::vector<ui::Rect> ToRects(const xodk_ui_rect *rects, int count)
{
    std::vector<ui::Rect> converted;
    for (int index = 0; rects != nullptr && index < count; index++)
        converted.push_back(ToRect(rects[index]));
    return converted;
}

}  // namespace

extern "C" int xodk_ui_find_focus(const xodk_ui_rect *targets, int count, int focused, xodk_ui_direction direction)
{
    return ui::FindFocus(ToRects(targets, count), focused, static_cast<ui::Direction>(direction));
}

extern "C" int xodk_ui_press_focus(const xodk_ui_rect *targets, int count, int focused, xodk_gamepad_button button)
{
    return ui::PressFocus(ToRects(targets, count), focused, static_cast<input::gamepad::Button>(button));
}

extern "C" void xodk_ui_draw_focus_ring(xodk_ui_rect rect, float radius)
{
    ui::DrawFocusRing(ToRect(rect), radius);
}

extern "C" xodk_ui_menu_result xodk_ui_press_menu(xodk_ui_menu_state *menu, int count, xodk_gamepad_button button, bool repeat)
{
    return static_cast<xodk_ui_menu_result>(
        ui::PressMenu(*reinterpret_cast<ui::MenuState *>(menu), count, static_cast<input::gamepad::Button>(button), repeat));
}

extern "C" void xodk_ui_draw_menu(xodk_ui_rect area, const char *const *items, int count, const xodk_ui_menu_state *menu, float button_height)
{
    ui::DrawMenu(ToRect(area), ToStrings(items, count), *reinterpret_cast<const ui::MenuState *>(menu), button_height > 0 ? button_height : 46);
}

extern "C" void xodk_ui_play_launch(const char *text, xodk_ui_draw_behind behind, void *context, float seconds)
{
    ui::PlayLaunch(ToString(text), ToDrawBehind(behind, context), seconds > 0 ? seconds : 0.7f);
}

extern "C" void xodk_ui_play_launch_with_detail(const char *text, const char *detail, xodk_ui_draw_behind behind, void *context, float seconds)
{
    ui::PlayLaunch(ToString(text), ToString(detail), ToDrawBehind(behind, context), seconds > 0 ? seconds : 0.7f);
}

// --- Screens for tools

namespace {

ui::Screen *ToScreen(xodk_ui_screen *screen)
{
    return reinterpret_cast<ui::Screen *>(screen);
}

const ui::Screen *ToScreen(const xodk_ui_screen *screen)
{
    return reinterpret_cast<const ui::Screen *>(screen);
}

}  // namespace

extern "C" xodk_ui_screen *xodk_ui_screen_create(const char *heading)
{
    return reinterpret_cast<xodk_ui_screen *>(new ui::Screen(ToString(heading)));
}

extern "C" void xodk_ui_screen_destroy(xodk_ui_screen *screen)
{
    delete ToScreen(screen);
}

extern "C" void xodk_ui_screen_print(xodk_ui_screen *screen, const char *format, ...)
{
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    ToScreen(screen)->Print("%s", text);
}

extern "C" void xodk_ui_screen_clear(xodk_ui_screen *screen)
{
    ToScreen(screen)->Clear();
}

extern "C" void xodk_ui_screen_set_heading(xodk_ui_screen *screen, const char *heading)
{
    ToScreen(screen)->SetHeading(ToString(heading));
}

extern "C" void xodk_ui_screen_set_picture(xodk_ui_screen *screen, const xodk_canvas_texture *picture)
{
    ToScreen(screen)->SetPicture(reinterpret_cast<const graphics::canvas::Texture *>(picture));
}

extern "C" void xodk_ui_screen_draw(const xodk_ui_screen *screen)
{
    ToScreen(screen)->Draw();
}

extern "C" void xodk_ui_screen_show(const xodk_ui_screen *screen)
{
    ToScreen(screen)->Show();
}

extern "C" bool xodk_ui_screen_ask(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog)
{
    return ToScreen(screen)->Ask(ToDialog(*dialog));
}

extern "C" void xodk_ui_screen_notify(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog)
{
    ToScreen(screen)->Notify(ToDialog(*dialog));
}

extern "C" bool xodk_ui_screen_wait(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog, xodk_ui_wait_step step, void *context)
{
    xodk_ui_dialog shown = *dialog;
    return ToScreen(screen)->Wait(ToDialog(*dialog), [&shown, step, context](ui::Dialog &waited) {
        bool done = step(&shown, context);
        waited.progress = shown.has_progress ? shown.progress : -1.0f;
        waited.body = ToString(shown.body);
        waited.sweep = shown.sweep;
        return done;
    });
}

extern "C" int xodk_ui_screen_choose(const xodk_ui_screen *screen, const char *title, const char *const *items, int count)
{
    return ToScreen(screen)->Choose(ToString(title), ToStrings(items, count));
}

extern "C" xodk_gamepad_button xodk_ui_screen_wait_for_button(const xodk_ui_screen *screen, const xodk_gamepad_button *buttons, int count,
                                                              const xodk_ui_hint *hints, int hint_count)
{
    std::vector<input::gamepad::Button> wanted;
    for (int index = 0; index < count; index++)
        wanted.push_back(static_cast<input::gamepad::Button>(buttons[index]));
    std::vector<ui::Hint> shown = hints != nullptr ? ToHints(hints, hint_count) : std::vector<ui::Hint>{};
    return static_cast<xodk_gamepad_button>(ToScreen(screen)->WaitForButton(wanted, shown));
}

extern "C" void xodk_ui_screen_set_text_as_written(xodk_ui_screen *screen, bool as_written)
{
    ToScreen(screen)->SetTextAsWritten(as_written);
}

// --- Clipping

extern "C" xodk_ui_clip xodk_ui_begin_clip(xodk_ui_rect rect)
{
    ui::SavedClip saved = ui::BeginClip(ToRect(rect));
    return *reinterpret_cast<const xodk_ui_clip *>(&saved);
}

extern "C" void xodk_ui_end_clip(const xodk_ui_clip *clip)
{
    ui::EndClip(*reinterpret_cast<const ui::SavedClip *>(clip));
}
