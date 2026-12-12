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
#include <span>
#include <xodk/ui/ui.h>
#include <xodk/ui/ui.hpp>

using namespace xodk;

static_assert(sizeof(xodk_ui_theme) == sizeof(ui::Theme));
static_assert(offsetof(xodk_ui_theme, heading_plate) == offsetof(ui::Theme, headingPlate));
static_assert(offsetof(xodk_ui_theme, glow) == offsetof(ui::Theme, glow));
static_assert(offsetof(xodk_ui_theme, font) == offsetof(ui::Theme, font));
static_assert(offsetof(xodk_ui_theme, background_picture) == offsetof(ui::Theme, backgroundPicture));
static_assert(offsetof(xodk_ui_theme, dark_sides) == offsetof(ui::Theme, darkSides));
static_assert(XODK_UI_BACKGROUND_PICTURE == static_cast<int>(ui::Background::PICTURE));
static_assert(XODK_UI_ANSWER_CANCEL == static_cast<int>(ui::DialogAnswer::CANCEL));
static_assert(sizeof(xodk_ui_panel) == sizeof(ui::Panel) && offsetof(xodk_ui_panel, bottom) == offsetof(ui::Panel, bottom));
static_assert(sizeof(xodk_ui_tabs_state) == sizeof(ui::TabsState));
static_assert(sizeof(xodk_ui_list_state) == sizeof(ui::ListState) && offsetof(xodk_ui_list_state, selected_since) == offsetof(ui::ListState, selectedSince));
static_assert(sizeof(xodk_ui_list_view) == sizeof(ui::ListView) && offsetof(xodk_ui_list_view, content_height) == offsetof(ui::ListView, contentHeight));
static_assert(sizeof(xodk_ui_clip) == sizeof(ui::SavedClip) && offsetof(xodk_ui_clip, before) == offsetof(ui::SavedClip, before));
static_assert(sizeof(xodk_ui_menu_state) == sizeof(ui::MenuState));
static_assert(XODK_UI_DIRECTION_RIGHT == static_cast<int>(ui::Direction::RIGHT) && XODK_UI_MENU_CANCELLED == static_cast<int>(ui::MenuResult::CANCELLED));
static_assert(XODK_UI_SHAPE_CROSS == static_cast<int>(ui::ButtonShape::CROSS));
static_assert(XODK_UI_TREE_ICON_FILE == static_cast<int>(ui::TreeIcon::FILE));
static_assert(XODK_UI_LAMP_FAILED == static_cast<int>(ui::Lamp::FAILED));
static_assert(sizeof(xodk_ui_keyboard_state) == sizeof(ui::KeyboardState) && offsetof(xodk_ui_keyboard_state, shifted) == offsetof(ui::KeyboardState, shifted));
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

// --- Panels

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

// --- Lists and trees

extern "C" void xodk_ui_draw_selection_bar(xodk_ui_rect row)
{
    ui::DrawSelectionBar(ToRect(row));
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

extern "C" void xodk_ui_draw_box_button(xodk_ui_rect button, const char *label, bool lit, const xodk_ui_box_button_options *options)
{
    ui::BoxButtonOptions converted;
    if (options != nullptr)
        converted = ui::BoxButtonOptions{options->text_scale, options->shine};
    ui::DrawBoxButton(ToRect(button), ToString(label), lit, converted);
}

extern "C" void xodk_ui_draw_progress_bar(xodk_ui_rect bar, float fraction, bool warning)
{
    ui::DrawProgressBar(ToRect(bar), fraction, warning);
}

extern "C" void xodk_ui_draw_warning_sign(float x, float y, float width, xodk_ui_colour colour)
{
    ui::DrawWarningSign(x, y, width, ToColour(colour));
}

// --- Dialogs

namespace {

ui::Dialog ToDialog(const xodk_ui_dialog &dialog)
{
    ui::Dialog converted;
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
    if (dialog.has_legend)
        converted.legend = ui::Point{dialog.legend_x, dialog.legend_y};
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

extern "C" void xodk_ui_draw_dialog(xodk_ui_rect area, const xodk_ui_dialog *dialog)
{
    ui::DrawDialog(ToRect(area), ToDialog(*dialog));
}

extern "C" xodk_ui_dialog_answer xodk_ui_press_dialog(const xodk_ui_dialog *dialog, xodk_gamepad_button button)
{
    return static_cast<xodk_ui_dialog_answer>(ui::PressDialog(ToDialog(*dialog), static_cast<input::gamepad::Button>(button)));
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

extern "C" void xodk_ui_draw_centred_text(float centre_x, float y, const char *text, xodk_ui_colour colour, float scale)
{
    ui::DrawCentredText(centre_x, y, ToString(text), ToColour(colour), scale);
}

extern "C" xodk_ui_direction xodk_ui_get_direction(xodk_gamepad_button button)
{
    return static_cast<xodk_ui_direction>(ui::GetDirection(static_cast<input::gamepad::Button>(button)));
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
