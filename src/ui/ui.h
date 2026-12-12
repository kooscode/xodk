// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/ui/ui.hpp>: XODK's widgets on the canvas (<xodk/graphics/canvas.h>). Each function calls its C++
// twin; strings are UTF-8 and copied as they are drawn. The text helpers that return strings (ShortenText, WrapText,
// UpperCase) are C++ only. A text box's text is the title's buffer: the keyboard types into it in place.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xodk/graphics/canvas.h>
#include <xodk/input/gamepad.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef xodk_canvas_colour xodk_ui_colour;
typedef xodk_canvas_rect xodk_ui_rect;
typedef xodk_canvas_point xodk_ui_point;

// --- Colours and the theme

typedef struct xodk_ui_theme {
    xodk_ui_colour accent;
    xodk_ui_colour accent_light;
    xodk_ui_colour accent_pale;
    xodk_ui_colour accent_dark;
    xodk_ui_colour accent_deep;
    xodk_ui_colour text_on_accent;
    xodk_ui_colour text;
    xodk_ui_colour dim_text;
    xodk_ui_colour warning;
    xodk_ui_colour error;
    xodk_ui_colour metal;
    xodk_ui_colour panel_top;
    xodk_ui_colour panel_bottom;
    xodk_ui_colour plate_top;
    xodk_ui_colour plate_bottom;
    xodk_ui_colour track;
    xodk_ui_colour heading_plate;
    float panel_radius;
    float button_radius;
    float glow;
    uint8_t font;  // an xodk_canvas_font
    bool capitals;
    uint8_t background;  // an xodk_ui_background
    xodk_ui_colour background_top;
    xodk_ui_colour background_bottom;
    const xodk_canvas_texture *background_picture;
    bool scanlines;
    bool dark_sides;
    float dialog_title_scale;  // 0: 2 at 720p, 1.5 at 480p
    float menu_text_scale;     // 0: 3 at 720p, 2 at 480p
    xodk_ui_colour tab_text;
    xodk_ui_colour selected_tab_text;
} xodk_ui_theme;

typedef enum xodk_ui_background {
    XODK_UI_BACKGROUND_NONE = 0,
    XODK_UI_BACKGROUND_GRADIENT = 1,
    XODK_UI_BACKGROUND_GRID = 2,
    XODK_UI_BACKGROUND_PICTURE = 3,
} xodk_ui_background;

xodk_ui_colour xodk_ui_make_colour(uint32_t rgb, float alpha);
xodk_ui_colour xodk_ui_fade_colour(xodk_ui_colour colour, float alpha);
xodk_ui_colour xodk_ui_mix_colours(xodk_ui_colour first, xodk_ui_colour second, float amount);
xodk_ui_theme xodk_ui_plain_theme(void);
void xodk_ui_set_theme(const xodk_ui_theme *theme);
xodk_ui_theme xodk_ui_get_theme(void);

// --- The screen and its frames

// theme: null for the plain theme.
bool xodk_ui_open(const xodk_ui_theme *theme);
void xodk_ui_close(void);
xodk_ui_rect xodk_ui_get_screen_area(void);
void xodk_ui_begin_frame(void);
void xodk_ui_end_frame(void);
float xodk_ui_get_time(void);
float xodk_ui_get_frame_seconds(void);
float xodk_ui_smooth_step(float t);
float xodk_ui_approach(float value, float target, float step);

// --- Shapes

void xodk_ui_fill_corners(xodk_ui_rect rect, xodk_ui_colour top_left, xodk_ui_colour top_right, xodk_ui_colour bottom_right, xodk_ui_colour bottom_left,
                          xodk_canvas_blend blend);
void xodk_ui_fill_down(xodk_ui_rect rect, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend);
void xodk_ui_fill_across(xodk_ui_rect rect, xodk_ui_colour left, xodk_ui_colour right, xodk_canvas_blend blend);
void xodk_ui_fill_polygon(const xodk_ui_point *points, int count, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend);
void xodk_ui_fill_band(const xodk_ui_point *outer, const xodk_ui_point *inner, int count, xodk_ui_colour colour, xodk_canvas_blend blend);
void xodk_ui_fill_rounded(xodk_ui_rect rect, float radius, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend);
void xodk_ui_stroke_rounded(xodk_ui_rect rect, float radius, float width, xodk_ui_colour colour, xodk_canvas_blend blend);
void xodk_ui_fill_rounded_top(xodk_ui_rect rect, float radius, xodk_ui_colour top, xodk_ui_colour bottom, xodk_canvas_blend blend);
void xodk_ui_draw_glow(xodk_ui_rect rect, float radius, xodk_ui_colour colour, float spread);
void xodk_ui_fill_circle(float centre_x, float centre_y, float radius, xodk_ui_colour colour, xodk_canvas_blend blend);
void xodk_ui_stroke_circle(float centre_x, float centre_y, float radius, float width, xodk_ui_colour colour, xodk_canvas_blend blend);

// --- Text

float xodk_ui_measure_text(const char *text, float scale);
float xodk_ui_get_text_height(float scale);
void xodk_ui_draw_text(float x, float y, const char *text, xodk_ui_colour colour, float scale);
void xodk_ui_draw_text_in_font(float x, float y, const char *text, xodk_ui_colour colour, float scale, xodk_canvas_font font);
void xodk_ui_draw_shadowed_text(float x, float y, const char *text, xodk_ui_colour colour, float scale);
void xodk_ui_draw_glowing_text(float x, float y, const char *text, xodk_ui_colour colour, xodk_ui_colour halo, float scale);
void xodk_ui_draw_slanted_text(float x, float y, const char *text, xodk_ui_colour colour);
void xodk_ui_draw_text_as_written(float x, float y, const char *text, xodk_ui_colour colour, float scale);
float xodk_ui_find_marquee_offset(float extra, float since);

// --- Buttons and hints

typedef enum xodk_ui_button_shape {
    XODK_UI_SHAPE_LETTER = 0,
    XODK_UI_SHAPE_TRIANGLE = 1,
    XODK_UI_SHAPE_CIRCLE = 2,
    XODK_UI_SHAPE_SQUARE = 3,
    XODK_UI_SHAPE_CROSS = 4,
} xodk_ui_button_shape;

// label: the pill's name or the round button's letter (null for none).
typedef struct xodk_ui_button_glyph {
    bool round;
    const char *label;
    xodk_ui_button_shape shape;
    xodk_ui_colour colour;
} xodk_ui_button_glyph;

typedef struct xodk_ui_hint {
    xodk_ui_button_glyph glyph;
    const char *label;
} xodk_ui_hint;

xodk_ui_button_glyph xodk_ui_pill_glyph(const char *label);
xodk_ui_button_glyph xodk_ui_round_glyph(const char *letter, xodk_ui_colour colour);
xodk_ui_button_glyph xodk_ui_shape_glyph(xodk_ui_button_shape shape, xodk_ui_colour colour);
xodk_ui_button_glyph xodk_ui_gamepad_glyph(xodk_gamepad_button button);
float xodk_ui_draw_button_glyph(float x, float y, const xodk_ui_button_glyph *glyph, float size);
float xodk_ui_draw_hint(float x, float y, const xodk_ui_hint *hint);
float xodk_ui_draw_hints(float x, float y, const xodk_ui_hint *hints, int count);
float xodk_ui_measure_hints(const xodk_ui_hint *hints, int count);

// --- Panels

typedef struct xodk_ui_panel {
    xodk_ui_rect rect;
    float x;
    float y;
    float width;
    float bottom;
} xodk_ui_panel;

#define XODK_UI_HEADING_HEIGHT 22.0f
#define XODK_UI_SECTION_HEIGHT 14.0f
#define XODK_UI_DIVIDER_HEIGHT 8.0f

xodk_ui_panel xodk_ui_draw_panel(xodk_ui_rect rect, float padding);
void xodk_ui_draw_panel_heading(xodk_ui_panel *panel, const char *heading);
// note: null for none.
void xodk_ui_draw_panel_section(xodk_ui_panel *panel, const char *heading, const char *note, const char *right);
void xodk_ui_draw_panel_divider(xodk_ui_panel *panel);
void xodk_ui_draw_heading(float x, float y, float width, const char *heading);
void xodk_ui_draw_section_heading(float x, float y, float width, const char *heading, const char *note, const char *right);
void xodk_ui_draw_divider(float x, float y, float width);

// --- Tabs

typedef struct xodk_ui_tabs_state {
    float scroll;       // start at -1
} xodk_ui_tabs_state;

#define XODK_UI_TAB_HEIGHT 22.0f

xodk_ui_panel xodk_ui_draw_tabs(xodk_ui_rect area, const char *const *labels, int count, int selected, xodk_ui_tabs_state *state);
xodk_ui_rect xodk_ui_get_tabs_panel_area(xodk_ui_rect area);
int xodk_ui_press_tabs(int selected, int count, xodk_gamepad_button button);

// --- Lists and trees

typedef struct xodk_ui_list_state {
    float scroll;  // start at 0
    float bar_y;   // start at -1
    int selected;  // start at -1
    float selected_since;
} xodk_ui_list_state;

typedef struct xodk_ui_list_view {
    xodk_ui_rect area;
    float row_height;
    int row_count;
    float top;
    float content_height;
    const float *row_heights;  // each row's height, or null for row_height
    bool had_clip;             // the clip before xodk_ui_begin_list, put back by xodk_ui_end_list
    xodk_canvas_clip_rect outer_clip;
} xodk_ui_list_view;

// A clip narrowed to rect inside the clip set before (xodk_ui_begin_clip), and the clip before it, which xodk_ui_end_clip
// puts back.
typedef struct xodk_ui_clip {
    bool had_clip;
    xodk_canvas_clip_rect before;
} xodk_ui_clip;

xodk_ui_clip xodk_ui_begin_clip(xodk_ui_rect rect);
void xodk_ui_end_clip(const xodk_ui_clip *clip);

typedef enum xodk_ui_tree_icon {
    XODK_UI_TREE_ICON_NONE = 0,
    XODK_UI_TREE_ICON_FOLDER = 1,
    XODK_UI_TREE_ICON_FILE = 2,
} xodk_ui_tree_icon;

// The strings may be null for none; label_scale 0 is 1.
typedef struct xodk_ui_tree_node {
    int depth;
    const char *label;
    float label_scale;
    xodk_ui_tree_icon icon;
    bool expandable;
    bool open;
    bool highlighted;
    const char *detail;
    const char *note;
    const char *info;
    bool info_in_accent;
} xodk_ui_tree_node;

#define XODK_UI_TREE_ROW_HEIGHT 20.0f

void xodk_ui_draw_selection_bar(xodk_ui_rect row);
xodk_ui_list_view xodk_ui_begin_list(xodk_ui_rect area, int row_count, float row_height, int selected, xodk_ui_list_state *state, bool selection_bar);
// row_heights: count heights, kept by the title until xodk_ui_end_list.
xodk_ui_list_view xodk_ui_begin_list_with_heights(xodk_ui_rect area, const float *row_heights, int count, int selected, xodk_ui_list_state *state,
                                                   bool selection_bar);
int xodk_ui_step_selection(const bool *selectable, int count, int selected, int step, bool wrap);
xodk_ui_rect xodk_ui_list_row(const xodk_ui_list_view *list, int index);
bool xodk_ui_is_row_visible(const xodk_ui_list_view *list, int index);
void xodk_ui_end_list(const xodk_ui_list_view *list);
void xodk_ui_draw_scrollbar(xodk_ui_rect track, float content_height, float visible, float scroll);
void xodk_ui_draw_tree(xodk_ui_rect area, const xodk_ui_tree_node *nodes, int count, int selected, xodk_ui_list_state *state);
void xodk_ui_draw_tree_arrow(float centre_x, float centre_y, bool open, xodk_ui_colour colour);
void xodk_ui_draw_folder_icon(float x, float y, xodk_ui_colour colour);
void xodk_ui_draw_file_icon(float x, float y, xodk_ui_colour colour);

// --- Controls

typedef enum xodk_ui_lamp {
    XODK_UI_LAMP_OFF = 0,
    XODK_UI_LAMP_ON = 1,
    XODK_UI_LAMP_WAITING = 2,
    XODK_UI_LAMP_FAILED = 3,
} xodk_ui_lamp;

typedef struct xodk_ui_status_line {
    const char *text;
    xodk_ui_colour colour;
} xodk_ui_status_line;

typedef struct xodk_ui_box_button_options {
    float text_scale;  // 0: 2 when the label fits, else 1
    bool shine;
} xodk_ui_box_button_options;

void xodk_ui_draw_lamp(float x, float y, xodk_ui_lamp lamp);
xodk_ui_colour xodk_ui_get_lamp_text_colour(xodk_ui_lamp lamp);
float xodk_ui_draw_status(float x, float y, float width, const char *name, xodk_ui_lamp lamp, const xodk_ui_status_line *lines, int count);
float xodk_ui_draw_radio(float x, float y, const char *label, bool on, bool highlighted, bool usable, bool accent_when_on);
float xodk_ui_draw_choices(float x, float y, const char *const *labels, int count, int chosen, int highlighted);
// options: null for the defaults.
void xodk_ui_draw_box_button(xodk_ui_rect button, const char *label, bool lit, const xodk_ui_box_button_options *options);
void xodk_ui_draw_progress_bar(xodk_ui_rect bar, float fraction, bool warning);
void xodk_ui_draw_warning_sign(float x, float y, float width, xodk_ui_colour colour);
float xodk_ui_draw_badge(float x, float y, const char *text, xodk_ui_colour colour);
// label_colour: null for the usual colour.
float xodk_ui_draw_check_box(float x, float y, const char *label, bool checked, bool highlighted, bool usable, const xodk_ui_colour *label_colour);
float xodk_ui_measure_badge(const char *text);
void xodk_ui_draw_centred_text(float centre_x, float y, const char *text, xodk_ui_colour colour, float scale);

// --- Menus and navigation

typedef enum xodk_ui_direction {
    XODK_UI_DIRECTION_NONE = 0,
    XODK_UI_DIRECTION_UP = 1,
    XODK_UI_DIRECTION_DOWN = 2,
    XODK_UI_DIRECTION_LEFT = 3,
    XODK_UI_DIRECTION_RIGHT = 4,
} xodk_ui_direction;

typedef enum xodk_ui_menu_result {
    XODK_UI_MENU_NONE = 0,
    XODK_UI_MENU_MOVED = 1,
    XODK_UI_MENU_CHOSEN = 2,
    XODK_UI_MENU_CANCELLED = 3,
} xodk_ui_menu_result;

typedef struct xodk_ui_menu_state {
    int selected;
} xodk_ui_menu_state;

xodk_ui_direction xodk_ui_get_direction(xodk_gamepad_button button);
xodk_ui_menu_result xodk_ui_press_menu(xodk_ui_menu_state *menu, int count, xodk_gamepad_button button, bool repeat);
void xodk_ui_draw_menu(xodk_ui_rect area, const char *const *items, int count, const xodk_ui_menu_state *menu, float button_height);

// --- Dialogs

typedef enum xodk_ui_dialog_kind {
    XODK_UI_DIALOG_QUESTION = 0,
    XODK_UI_DIALOG_NOTICE = 1,
    XODK_UI_DIALOG_WAIT = 2,
    XODK_UI_DIALOG_WARNING = 3,
} xodk_ui_dialog_kind;

// The strings may be null: confirm, cancel and ok are then "YES", "NO" and "OK", the others empty.
typedef struct xodk_ui_dialog {
    xodk_ui_dialog_kind kind;
    const char *title;
    const char *detail;
    const char *alert;
    const char *body;
    const char *confirm;
    const char *cancel;
    const char *ok;
    bool can_confirm;
    bool has_progress;  // WAIT: a progress bar progress full (0 to 1)
    float progress;
    bool sweep;         // WAIT without progress: a sweeping band
    float timeout;      // xodk_ui_ask and xodk_ui_notify: seconds until timeout_answer is taken; 0 for none
    uint8_t timeout_answer;  // an xodk_ui_dialog_answer
    bool timeout_without_controller_only;
    bool show_countdown;     // the seconds left beside timeout_answer's hint
    bool notice_ignores_b;   // NOTICE: only A closes it
    bool cancellable;        // WAIT: B cancels it
    bool has_legend;         // xodk_ui_ask, _notify, _wait: the hints drawn at legend_x, legend_y too
    float legend_x;
    float legend_y;
} xodk_ui_dialog;

typedef enum xodk_ui_dialog_answer {
    XODK_UI_ANSWER_NONE = 0,
    XODK_UI_ANSWER_CONFIRM = 1,
    XODK_UI_ANSWER_CANCEL = 2,
} xodk_ui_dialog_answer;

// Draws what stands behind a dialog that xodk_ui_ask, xodk_ui_notify or xodk_ui_wait show; null: the background alone.
typedef void (*xodk_ui_draw_behind)(void *context);
// Returns true when the waited-for work is done; may change the dialog's progress and body.
typedef bool (*xodk_ui_wait_step)(xodk_ui_dialog *dialog, void *context);

void xodk_ui_draw_dialog(xodk_ui_rect area, const xodk_ui_dialog *dialog);
// The launch animation (behind: null for the background), then returns: call xodk_title_launch_title after it.
void xodk_ui_play_launch(const char *text, xodk_ui_draw_behind behind, void *context, float seconds);
xodk_ui_dialog_answer xodk_ui_press_dialog(const xodk_ui_dialog *dialog, xodk_gamepad_button button);
// area: null for the whole screen. xodk_ui_wait returns false when B cancelled it.
bool xodk_ui_ask(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area);
void xodk_ui_notify(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area);
bool xodk_ui_wait(const xodk_ui_dialog *dialog, xodk_ui_wait_step step, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area);

// --- Text boxes, the on-screen keyboard, toasts

// A text box's text: a NUL-terminated buffer of capacity bytes (the text at most capacity - 1), the caret a byte offset.
typedef struct xodk_ui_text_box {
    char *text;
    size_t capacity;
    size_t caret;
} xodk_ui_text_box;

typedef enum xodk_ui_keyboard_layout {
    XODK_UI_KEYBOARD_TEXT = 0,
    XODK_UI_KEYBOARD_EMAIL = 1,
    XODK_UI_KEYBOARD_URL = 2,
    XODK_UI_KEYBOARD_NUMBER = 3,
    XODK_UI_KEYBOARD_IPV4 = 4,
} xodk_ui_keyboard_layout;

typedef struct xodk_ui_keyboard_state {
    uint8_t layout;  // an xodk_ui_keyboard_layout
    int row;
    int column;
    bool shifted;
} xodk_ui_keyboard_state;

typedef enum xodk_ui_keyboard_result {
    XODK_UI_KEYBOARD_NONE = 0,
    XODK_UI_KEYBOARD_ENTER = 1,
    XODK_UI_KEYBOARD_CANCEL = 2,
} xodk_ui_keyboard_result;

// placeholder: null for none.
void xodk_ui_draw_text_box(xodk_ui_rect box, const xodk_ui_text_box *state, bool focused, const char *placeholder, bool password);
void xodk_ui_open_keyboard(xodk_ui_keyboard_state *keyboard, xodk_ui_keyboard_layout layout, bool capitals);
xodk_ui_keyboard_result xodk_ui_press_keyboard(xodk_ui_keyboard_state *keyboard, xodk_ui_text_box *box, xodk_gamepad_button button);
xodk_ui_rect xodk_ui_place_keyboard(const xodk_ui_keyboard_state *keyboard, xodk_ui_rect within, float y, bool hints);
void xodk_ui_draw_keyboard(xodk_ui_rect area, const xodk_ui_keyboard_state *keyboard, bool hints);
// The toast's text is the title's and must stay while it shows.
typedef struct xodk_ui_toast {
    const char *text;
    float shown_at;  // start at -1
    float seconds;
} xodk_ui_toast;
void xodk_ui_show_toast(xodk_ui_toast *toast, const char *text, float seconds);
void xodk_ui_draw_toast(const xodk_ui_toast *toast, float centre_x, float y);

// --- Screens for tools

typedef struct xodk_ui_screen xodk_ui_screen;

xodk_ui_screen *xodk_ui_screen_create(const char *heading);
void xodk_ui_screen_destroy(xodk_ui_screen *screen);
void xodk_ui_screen_print(xodk_ui_screen *screen, const char *format, ...) __attribute__((format(printf, 2, 3)));
void xodk_ui_screen_clear(xodk_ui_screen *screen);
void xodk_ui_screen_set_heading(xodk_ui_screen *screen, const char *heading);
void xodk_ui_screen_set_picture(xodk_ui_screen *screen, const xodk_canvas_texture *picture);
void xodk_ui_screen_draw(const xodk_ui_screen *screen);
void xodk_ui_screen_show(const xodk_ui_screen *screen);
bool xodk_ui_screen_ask(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog);
void xodk_ui_screen_notify(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog);
bool xodk_ui_screen_wait(const xodk_ui_screen *screen, const xodk_ui_dialog *dialog, xodk_ui_wait_step step, void *context);
// The index chosen, or -1.
int xodk_ui_screen_choose(const xodk_ui_screen *screen, const char *title, const char *const *items, int count);
// The button of buttons (count of them) pressed first; hints may be null.
xodk_gamepad_button xodk_ui_screen_wait_for_button(const xodk_ui_screen *screen, const xodk_gamepad_button *buttons, int count, const xodk_ui_hint *hints,
                                                   int hint_count);
void xodk_ui_screen_set_text_as_written(xodk_ui_screen *screen, bool as_written);

#ifdef __cplusplus
}
#endif
