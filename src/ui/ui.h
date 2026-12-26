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

// The surfaces a title may draw itself, their states, and the function a theme names for them (ui.hpp's SurfaceDrawer):
// true when it drew the surface, false to have the widget draw its own.
typedef enum xodk_ui_surface {
    XODK_UI_SURFACE_PANEL = 0,
    XODK_UI_SURFACE_DIALOG = 1,
    XODK_UI_SURFACE_BUTTON = 2,
    XODK_UI_SURFACE_TAB = 3,
    XODK_UI_SURFACE_SELECTION_BAR = 4,
    XODK_UI_SURFACE_KEY = 5,
    XODK_UI_SURFACE_CHOICE = 6,  // a pill of xodk_ui_draw_choices, in any of the four states
    XODK_UI_SURFACE_SELECTOR = 7,  // the plate behind a selector's value; LIT while highlighted
} xodk_ui_surface;
typedef enum xodk_ui_surface_state {
    XODK_UI_SURFACE_STATE_NORMAL = 0,
    XODK_UI_SURFACE_STATE_LIT = 1,
    XODK_UI_SURFACE_STATE_FOCUSED_NORMAL = 2,  // XODK_UI_SURFACE_CHOICE alone: not chosen, with the focus
    XODK_UI_SURFACE_STATE_FOCUSED_LIT = 3,     // XODK_UI_SURFACE_CHOICE alone: chosen, with the focus
} xodk_ui_surface_state;
typedef bool (*xodk_ui_surface_drawer)(const xodk_ui_rect *rect, float radius, xodk_ui_surface surface, xodk_ui_surface_state state, void *context);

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
    xodk_ui_surface_drawer draw_surface;  // the title's own panels, buttons, tabs, bars and keys; NULL: the theme's
    void *draw_surface_context;
    bool own_button_font;  // box buttons' labels (menus' items) in button_font
    uint8_t button_font;  // an xodk_canvas_font
    bool own_heading_font;  // headings in heading_font
    uint8_t heading_font;  // an xodk_canvas_font
    xodk_ui_colour button_text;      // alpha 0: accent_light
    xodk_ui_colour lit_button_text;  // alpha 0: text_on_accent
    bool hide_menu_chevron;          // DrawMenu's lit item without its chevron
    bool still_selection;            // a list's selection bar and its chevron without their motion
    bool hide_selection_chevron;     // a list's selection bar without its chevron
    float button_text_scale;         // a box button's label at most this large without a text_scale; 0: 2
    xodk_ui_colour selector_fill;    // the plate behind a selector's value, with no edge; alpha 0: the accent's
    xodk_ui_colour selector_text;    // a selector's value; alpha 0: accent
    xodk_ui_colour selector_arrows;  // a selector's lit arrows; alpha 0: accent_light
    bool flat_shading;               // every part a widget draws by itself in one colour (ui.hpp, Theme)
    bool text_shadows;               // the widgets' prominent text over a dark shadow
    bool own_menu_font;              // DrawMenu's labels in menu_font
    uint8_t menu_font;               // an xodk_canvas_font
    bool own_dialog_title_font;      // a dialog's title and wait body in dialog_title_font
    uint8_t dialog_title_font;       // an xodk_canvas_font
    xodk_ui_colour lit_lamp_ring;    // flat_shading: a lit lamp's ring; alpha 0: text
    xodk_ui_colour on_lamp_fill;     // a lamp that is on; alpha 0: accent
    bool own_tree_label_font;        // a tree's large labels in tree_label_font at scale 1
    uint8_t tree_label_font;         // an xodk_canvas_font
    float status_line_gap;           // a status block's space under its name and each line; 0: 6 and 4
    float status_block_gap;          // the space under its last line; 0: 6
    float tree_row_height;           // a tree's rows this tall (the tallest label at the least); 0: XODK_UI_TREE_ROW_HEIGHT, or that label + 4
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
// As xodk_ui_open; wait_for_pads false returns before the pads are set up (ui.hpp, Open).
bool xodk_ui_open_waiting(const xodk_ui_theme *theme, bool wait_for_pads);
// As xodk_ui_open_waiting, with the canvas opened in the first of settings' modes the console offers (ui.hpp, Open).
bool xodk_ui_open_with_settings(const xodk_ui_theme *theme, bool wait_for_pads, const xodk_canvas_open_settings *settings);
// Over an OpenGL or SDL frame (ui.hpp, OpenOverlay); theme: null for the plain theme.
bool xodk_ui_open_overlay(const xodk_ui_theme *theme);
void xodk_ui_close(void);
xodk_ui_rect xodk_ui_get_screen_area(void);
void xodk_ui_begin_frame(void);
void xodk_ui_end_frame(void);
// The widgets' own words through a translator (ui.hpp, SetTranslator): translate returns the word for english (or null
// for the English one); data is passed back to it. Null: English.
void xodk_ui_set_translator(const char *(*translate)(const char *english, void *data), void *data);
// english through the translator, into buffer (capacity bytes, cut to fit); returns buffer.
const char *xodk_ui_translate(const char *english, char *buffer, size_t capacity);
// The last frame's cost (ui.hpp, GetFrameStatistics), and drawing it and a layout's rectangles while working on a screen.
typedef struct xodk_ui_frame_statistics {
    int draws;
    int vertices;
    float milliseconds;
} xodk_ui_frame_statistics;
xodk_ui_frame_statistics xodk_ui_get_frame_statistics(void);
void xodk_ui_draw_debug_overlay(void);
void xodk_ui_draw_debug_bounds(const xodk_ui_rect *rects, int count);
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
// A texture over rect with rounded corners (ui.hpp, DrawRoundedTexture).
void xodk_ui_draw_rounded_texture(const xodk_canvas_texture *texture, xodk_ui_rect rect, float radius, xodk_ui_colour colour, xodk_canvas_blend blend);
// The same with only the part source of the texture, in texels.
void xodk_ui_draw_rounded_texture_region(const xodk_canvas_texture *texture, xodk_ui_rect rect, float radius, xodk_ui_rect source,
                                         xodk_ui_colour colour, xodk_canvas_blend blend);
void xodk_ui_draw_glow(xodk_ui_rect rect, float radius, xodk_ui_colour colour, float spread);
void xodk_ui_fill_circle(float centre_x, float centre_y, float radius, xodk_ui_colour colour, xodk_canvas_blend blend);
void xodk_ui_stroke_circle(float centre_x, float centre_y, float radius, float width, xodk_ui_colour colour, xodk_canvas_blend blend);
// A star of five points, one up (ui.hpp, DrawStar).
void xodk_ui_draw_star(float centre_x, float centre_y, float outer_radius, float inner_radius, xodk_ui_colour colour, xodk_canvas_blend blend);
// A busy spinner turning on the frame's time (ui.hpp, DrawSpinner).
void xodk_ui_draw_spinner(float centre_x, float centre_y, float radius, xodk_ui_colour colour);

// --- Text

float xodk_ui_measure_text(const char *text, float scale);
float xodk_ui_get_text_height(float scale);
void xodk_ui_draw_text(float x, float y, const char *text, xodk_ui_colour colour, float scale);
void xodk_ui_draw_text_in_font(float x, float y, const char *text, xodk_ui_colour colour, float scale, xodk_canvas_font font);

// A piece of text in a style of its own (ui.hpp, TextRun); has_font false: the theme's font.
typedef struct xodk_ui_text_run {
    const char *text;
    xodk_ui_colour colour;
    float scale;
    bool has_font;
    xodk_canvas_font font;
} xodk_ui_text_run;

float xodk_ui_measure_runs(const xodk_ui_text_run *runs, int count);
float xodk_ui_draw_runs(float x, float y, const xodk_ui_text_run *runs, int count);
void xodk_ui_draw_shadowed_text(float x, float y, const char *text, xodk_ui_colour colour, float scale);
void xodk_ui_draw_glowing_text(float x, float y, const char *text, xodk_ui_colour colour, xodk_ui_colour halo, float scale);
void xodk_ui_draw_slanted_text(float x, float y, const char *text, xodk_ui_colour colour);
void xodk_ui_draw_text_as_written(float x, float y, const char *text, xodk_ui_colour colour, float scale);
// AsWrittenScope: between begin and end every widget draws its text as written, whatever the theme's capitals.
void xodk_ui_begin_as_written(void);
void xodk_ui_end_as_written(void);
float xodk_ui_find_marquee_offset(float extra, float since);

// --- Buttons and hints

typedef enum xodk_ui_button_shape {
    XODK_UI_SHAPE_LETTER = 0,
    XODK_UI_SHAPE_TRIANGLE = 1,
    XODK_UI_SHAPE_CIRCLE = 2,
    XODK_UI_SHAPE_SQUARE = 3,
    XODK_UI_SHAPE_CROSS = 4,
    XODK_UI_SHAPE_LEFT = 5,
    XODK_UI_SHAPE_RIGHT = 6,
    XODK_UI_SHAPE_UP = 7,
    XODK_UI_SHAPE_DOWN = 8,
    XODK_UI_SHAPE_LEFT_RIGHT = 9,
    XODK_UI_SHAPE_UP_DOWN = 10,
    XODK_UI_SHAPE_PLAY = 11,  // a player's transport controls
    XODK_UI_SHAPE_PAUSE = 12,
    XODK_UI_SHAPE_STOP = 13,
    XODK_UI_SHAPE_PREVIOUS = 14,
    XODK_UI_SHAPE_NEXT = 15,
    XODK_UI_SHAPE_REWIND = 16,
    XODK_UI_SHAPE_FAST_FORWARD = 17,
    XODK_UI_SHAPE_REPEAT = 18,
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
xodk_ui_button_glyph xodk_ui_arrow_glyph(xodk_ui_button_shape arrows);
// A grey pill with a transport control on it (XODK_UI_SHAPE_PLAY to XODK_UI_SHAPE_REPEAT).
xodk_ui_button_glyph xodk_ui_media_glyph(xodk_ui_button_shape media);
xodk_ui_button_glyph xodk_ui_gamepad_glyph(xodk_gamepad_button button);
// The shape alone, centred and size across (ui.hpp, DrawButtonShape).
void xodk_ui_draw_button_shape(xodk_ui_button_shape shape, float centre_x, float centre_y, float size, xodk_ui_colour colour);
float xodk_ui_draw_button_glyph(float x, float y, const xodk_ui_button_glyph *glyph, float size);
float xodk_ui_draw_hint(float x, float y, const xodk_ui_hint *hint);
float xodk_ui_draw_hints(float x, float y, const xodk_ui_hint *hints, int count);
float xodk_ui_measure_hints(const xodk_ui_hint *hints, int count);
// How tall hints draw: 18, or the text's height + 2 where that is more (ui.hpp, GetHintsHeight).
float xodk_ui_get_hints_height(void);

// --- Layout (ui.hpp: Stack, SplitColumns, CentreIn, Inset, FitText)

typedef struct xodk_ui_stack {
    xodk_ui_rect area;
    float top;
    float gap;
} xodk_ui_stack;

xodk_ui_stack xodk_ui_make_stack(xodk_ui_rect area, float gap);
xodk_ui_rect xodk_ui_stack_row(xodk_ui_stack *stack, float height);
void xodk_ui_stack_space(xodk_ui_stack *stack, float height);
xodk_ui_rect xodk_ui_stack_rest(const xodk_ui_stack *stack);
// columns: count rectangles; weights: count weights, or null for equal columns.
void xodk_ui_split_columns(xodk_ui_rect area, const float *weights, int count, float gap, xodk_ui_rect *columns);
float xodk_ui_centre_in(xodk_ui_rect row, float height);
xodk_ui_rect xodk_ui_inset(xodk_ui_rect rect, float by);
// Fits text (FitText) and draws it from x, y; returns the height drawn.
float xodk_ui_draw_fitted_text(float x, float y, float width, const char *text, xodk_ui_colour colour, float largest, float smallest, int max_lines);
// The same fitted and drawn in font in place of the theme's.
float xodk_ui_draw_fitted_text_in_font(float x, float y, float width, const char *text, xodk_ui_colour colour, float largest, float smallest,
                                       int max_lines, xodk_canvas_font font);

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
// The rows a heading and a section heading take in the theme's font (ui.hpp, GetHeadingHeight and GetSectionHeight).
float xodk_ui_get_heading_height(void);
float xodk_ui_get_section_height(void);

xodk_ui_panel xodk_ui_draw_panel(xodk_ui_rect rect, float padding);
void xodk_ui_draw_panel_heading(xodk_ui_panel *panel, const char *heading);
// note: null for none.
void xodk_ui_draw_panel_section(xodk_ui_panel *panel, const char *heading, const char *note, const char *right);
void xodk_ui_draw_panel_divider(xodk_ui_panel *panel);
void xodk_ui_draw_heading(float x, float y, float width, const char *heading);
void xodk_ui_draw_section_heading(float x, float y, float width, const char *heading, const char *note, const char *right);
void xodk_ui_draw_divider(float x, float y, float width);

// --- Tabs

// A value moving to a target over a time (ui.hpp, Transition); start at {0, 0, -1, 0.25f, XODK_UI_EASE_SMOOTH}.
typedef enum xodk_ui_ease {
    XODK_UI_EASE_LINEAR = 0,
    XODK_UI_EASE_SMOOTH = 1,
    XODK_UI_EASE_OUT = 2,
} xodk_ui_ease;

typedef struct xodk_ui_transition {
    float from;
    float to;
    float start;
    float seconds;
    uint8_t ease;  // an xodk_ui_ease
} xodk_ui_transition;

void xodk_ui_start_transition(xodk_ui_transition *transition, float to, float seconds, xodk_ui_ease ease);
float xodk_ui_get_transition_value(const xodk_ui_transition *transition);
bool xodk_ui_is_transition_done(const xodk_ui_transition *transition);

typedef struct xodk_ui_tabs_state {
    float scroll;       // start at -1
    int shown;          // start at -1
    xodk_ui_transition slide;
} xodk_ui_tabs_state;

// How far a tab's contents are moved while they slide in (ui.hpp, GetTabSlide).
float xodk_ui_get_tab_slide(const xodk_ui_tabs_state *state);

#define XODK_UI_TAB_HEIGHT 22.0f

xodk_ui_panel xodk_ui_draw_tabs(xodk_ui_rect area, const char *const *labels, int count, int selected, xodk_ui_tabs_state *state);
xodk_ui_rect xodk_ui_get_tabs_panel_area(xodk_ui_rect area);

// How xodk_ui_draw_tabs_with_options draws its row (ui.hpp, TabsOptions).
typedef struct xodk_ui_tabs_options {
    bool detached;  // the row apart from the panel: every tab a whole rounded shape, the panel's edge closed
    float gap;      // detached: the space between the row and the panel
    float height;   // the row's height; 0: XODK_UI_TAB_HEIGHT, or the text's height + 6 where that is more
} xodk_ui_tabs_options;

// As xodk_ui_draw_tabs and xodk_ui_get_tabs_panel_area with options; options: null for the defaults.
xodk_ui_panel xodk_ui_draw_tabs_with_options(xodk_ui_rect area, const char *const *labels, int count, int selected, xodk_ui_tabs_state *state,
                                             const xodk_ui_tabs_options *options);
xodk_ui_rect xodk_ui_get_tabs_panel_area_with_options(xodk_ui_rect area, const xodk_ui_tabs_options *options);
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
// The bar sliding to row from where state's bar was (a fixed row above a list that shares the list's state).
void xodk_ui_draw_sliding_selection_bar(xodk_ui_rect row, xodk_ui_list_state *state);
xodk_ui_list_view xodk_ui_begin_list(xodk_ui_rect area, int row_count, float row_height, int selected, xodk_ui_list_state *state, bool selection_bar);
// row_heights: count heights, kept by the title until xodk_ui_end_list.
xodk_ui_list_view xodk_ui_begin_list_with_heights(xodk_ui_rect area, const float *row_heights, int count, int selected, xodk_ui_list_state *state,
                                                   bool selection_bar);
int xodk_ui_step_selection(const bool *selectable, int count, int selected, int step, bool wrap);
xodk_ui_rect xodk_ui_list_row(const xodk_ui_list_view *list, int index);
bool xodk_ui_is_row_visible(const xodk_ui_list_view *list, int index);
void xodk_ui_end_list(const xodk_ui_list_view *list);
void xodk_ui_draw_scrollbar(xodk_ui_rect track, float content_height, float visible, float scroll);

// A scroll view (ui.hpp, BeginScroll): draw the content at view.content between begin and end.
typedef struct xodk_ui_scroll_state {
    float scroll;  // start at 0
    float target;  // start at 0
} xodk_ui_scroll_state;

typedef struct xodk_ui_scroll_view {
    xodk_ui_rect area;
    xodk_ui_rect content;
    xodk_canvas_point offset_before;
    bool had_clip;
    xodk_canvas_clip_rect outer_clip;
    float scroll;
} xodk_ui_scroll_view;

xodk_ui_scroll_view xodk_ui_begin_scroll(xodk_ui_rect area, float content_height, xodk_ui_scroll_state *state);
void xodk_ui_end_scroll(const xodk_ui_scroll_view *view);
void xodk_ui_scroll_by(xodk_ui_scroll_state *state, float units);
void xodk_ui_scroll_to_show(xodk_ui_scroll_state *state, float top, float height, float visible);
bool xodk_ui_press_scroll(xodk_ui_scroll_state *state, xodk_gamepad_button button, float step, float page);
// Moves what is drawn after it by x, y on top of the offset now; returns the offset before, for xodk_ui_end_offset.
xodk_canvas_point xodk_ui_begin_offset(float x, float y);
void xodk_ui_end_offset(xodk_canvas_point before);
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
    float text_scale;  // the label's largest scale; 0: the theme's button_text_scale (2 unless set)
    bool shine;
    bool chevron;      // the chevron before the label lit or not
    xodk_ui_button_shape symbol;  // a shape before the label; XODK_UI_SHAPE_LETTER (0): none
} xodk_ui_box_button_options;

typedef struct xodk_ui_choices_options {
    float height;   // a pill's height; 0: the labels' text height + 10
    bool own_font;  // the labels in font in place of the theme's
    uint8_t font;   // an xodk_canvas_font
    float gap;      // the space between two pills; 0: 12
    bool hide_border;  // the pills not chosen without their edge
    bool still_ring;   // the highlighted pill's ring without its pulse
} xodk_ui_choices_options;

void xodk_ui_draw_lamp(float x, float y, xodk_ui_lamp lamp);
xodk_ui_colour xodk_ui_get_lamp_text_colour(xodk_ui_lamp lamp);
float xodk_ui_draw_status(float x, float y, float width, const char *name, xodk_ui_lamp lamp, const xodk_ui_status_line *lines, int count);
float xodk_ui_draw_radio(float x, float y, const char *label, bool on, bool highlighted, bool usable, bool accent_when_on);
float xodk_ui_draw_choices(float x, float y, const char *const *labels, int count, int chosen, int highlighted);
// As xodk_ui_draw_choices with its pills' sizes (ui.hpp, ChoicesOptions); options: null for the defaults.
float xodk_ui_draw_choices_with_options(float x, float y, const char *const *labels, int count, int chosen, int highlighted,
                                        const xodk_ui_choices_options *options);
// The height a row of choices takes (ui.hpp, GetChoicesHeight); options: null for the defaults.
float xodk_ui_get_choices_height(const xodk_ui_choices_options *options);
// options: null for the defaults.
void xodk_ui_draw_box_button(xodk_ui_rect button, const char *label, bool lit, const xodk_ui_box_button_options *options);
// The width a box button height tall takes for label (ui.hpp, MeasureBoxButton); options: null for the defaults.
float xodk_ui_measure_box_button(const char *label, float height, const xodk_ui_box_button_options *options);
void xodk_ui_draw_progress_bar(xodk_ui_rect bar, float fraction, bool warning);
// A progress bar for work of unknown length: a sweeping band (ui.hpp, DrawSweepBar).
void xodk_ui_draw_sweep_bar(xodk_ui_rect bar);
void xodk_ui_draw_warning_sign(float x, float y, float width, xodk_ui_colour colour);
float xodk_ui_draw_badge(float x, float y, const char *text, xodk_ui_colour colour);
// label_colour: null for the usual colour.
float xodk_ui_draw_check_box(float x, float y, const char *label, bool checked, bool highlighted, bool usable, const xodk_ui_colour *label_colour);
float xodk_ui_measure_badge(const char *text);
// The sizes of the parts a title centres in a row of its own (ui.hpp): a badge's height, a lamp's size across, and the
// sizes of the radio button's and the check box's marks, which are centred on their labels' lines.
float xodk_ui_get_badge_height(void);
float xodk_ui_get_lamp_size(void);
float xodk_ui_get_radio_mark_size(void);
float xodk_ui_get_check_box_mark_size(void);
float xodk_ui_draw_switch(float x, float y, bool on, bool highlighted, bool usable);
void xodk_ui_draw_slider(xodk_ui_rect track, float fraction, bool highlighted, bool usable);
// colour: null for the accent.
float xodk_ui_draw_selector(float x, float y, const char *text, bool previous, bool next, const xodk_ui_colour *colour);
float xodk_ui_measure_selector(const char *text);
float xodk_ui_get_selector_height(void);

// How xodk_ui_draw_selector_with_options draws (ui.hpp, SelectorOptions).
typedef struct xodk_ui_selector_options {
    bool own_colour;        // the whole selector in colour in place of the theme's colours
    xodk_ui_colour colour;
    float height;           // the plate's height; 0: the text's height + 6
    bool highlighted;       // a theme's draw_surface gets the plate as LIT
} xodk_ui_selector_options;

// As xodk_ui_draw_selector and xodk_ui_get_selector_height with options; options: null for the defaults.
float xodk_ui_draw_selector_with_options(float x, float y, const char *text, bool previous, bool next, const xodk_ui_selector_options *options);
float xodk_ui_get_selector_height_with_options(const xodk_ui_selector_options *options);
float xodk_ui_measure_switch(void);
float xodk_ui_get_switch_height(void);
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
// Directional focus (ui.hpp, FindFocus): targets are count rectangles, focused an index into them.
int xodk_ui_find_focus(const xodk_ui_rect *targets, int count, int focused, xodk_ui_direction direction);
int xodk_ui_press_focus(const xodk_ui_rect *targets, int count, int focused, xodk_gamepad_button button);
void xodk_ui_draw_focus_ring(xodk_ui_rect rect, float radius);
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
    const xodk_gamepad_button *close_buttons;  // NOTICE: more buttons that close it as A does; null for none
    int close_button_count;
    const xodk_ui_text_run *detail_runs;  // drawn instead of detail when given; null for none
    int detail_run_count;
    const char *alternative;  // QUESTION and WARNING: a third answer's label, XODK_UI_ANSWER_ALTERNATIVE; null for none
    xodk_gamepad_button alternative_button;  // the button that gives it: X, or Y when asked for
} xodk_ui_dialog;

typedef enum xodk_ui_dialog_answer {
    XODK_UI_ANSWER_NONE = 0,
    XODK_UI_ANSWER_CONFIRM = 1,
    XODK_UI_ANSWER_CANCEL = 2,
    XODK_UI_ANSWER_ALTERNATIVE = 3,  // the third answer of a dialog with an alternative
} xodk_ui_dialog_answer;

// Draws what stands behind a dialog that xodk_ui_ask, xodk_ui_notify or xodk_ui_wait show; null: the background alone.
typedef void (*xodk_ui_draw_behind)(void *context);
// Returns true when the waited-for work is done; may change the dialog's progress and body.
typedef bool (*xodk_ui_wait_step)(xodk_ui_dialog *dialog, void *context);

void xodk_ui_draw_dialog(xodk_ui_rect area, const xodk_ui_dialog *dialog);
// The launch animation (behind: null for the background), then returns: call xodk_title_launch_title after it.
void xodk_ui_play_launch(const char *text, xodk_ui_draw_behind behind, void *context, float seconds);
// detail: smaller lines under text, standing with it; null for none.
void xodk_ui_play_launch_with_detail(const char *text, const char *detail, xodk_ui_draw_behind behind, void *context, float seconds);
xodk_ui_dialog_answer xodk_ui_press_dialog(const xodk_ui_dialog *dialog, xodk_gamepad_button button);
// Draws the hints dialog shows for its answers from x, y (a title's own legend, in its own dialog loop).
void xodk_ui_draw_dialog_hints(float x, float y, const xodk_ui_dialog *dialog);
// area: null for the whole screen. xodk_ui_wait returns false when B cancelled it.
bool xodk_ui_ask(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area);
// As xodk_ui_ask, returning the answer itself (a dialog with an alternative has three).
xodk_ui_dialog_answer xodk_ui_ask_for_answer(const xodk_ui_dialog *dialog, xodk_ui_draw_behind behind, void *context, const xodk_ui_rect *area);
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
    XODK_UI_KEYBOARD_ACCENTS = 5,
    XODK_UI_KEYBOARD_LATIN1_ACCENTS = 6,
    XODK_UI_KEYBOARD_ALPHANUMERIC = 7,  // letters and digits only
} xodk_ui_keyboard_layout;

typedef struct xodk_ui_keyboard_state {
    uint8_t layout;  // an xodk_ui_keyboard_layout
    int row;
    int column;
    bool shifted;
    const char *enter_label;  // the word on the enter key and in START's hint in place of ENTER; null for ENTER
    bool cancel_with_b;       // B cancels, as BACK does, in place of deleting (the DEL key deletes)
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

// --- Forms (ui.hpp: Field, DrawForm, PressForm)

typedef enum xodk_ui_field_kind {
    XODK_UI_FIELD_SWITCH = 0,
    XODK_UI_FIELD_CHOICE = 1,
    XODK_UI_FIELD_SLIDER = 2,
    XODK_UI_FIELD_TEXT = 3,
    XODK_UI_FIELD_BUTTON = 4,
} xodk_ui_field_kind;

typedef struct xodk_ui_field {
    xodk_ui_field_kind kind;
    const char *label;
    bool *on;                     // SWITCH
    int *value;                   // CHOICE, SLIDER
    const char *const *choices;   // CHOICE: choice_count labels
    int choice_count;
    int minimum;                  // SLIDER
    int maximum;
    int shown_step;               // SLIDER: 0 means 1
    const char *suffix;           // SLIDER: null for none
    const xodk_ui_text_box *text; // TEXT
    bool unusable;                // greyed and passed by
} xodk_ui_field;

typedef struct xodk_ui_form_state {
    int selected;  // start at 0
    xodk_ui_list_state list;
} xodk_ui_form_state;

typedef enum xodk_ui_form_result {
    XODK_UI_FORM_NONE = 0,
    XODK_UI_FORM_CHANGED = 1,
    XODK_UI_FORM_ACTIVATED = 2,
    XODK_UI_FORM_PAST_START = 3,
    XODK_UI_FORM_PAST_END = 4,
} xodk_ui_form_result;

void xodk_ui_draw_form(xodk_ui_rect area, const xodk_ui_field *fields, int count, xodk_ui_form_state *state, float row_height, bool selection);

// How xodk_ui_draw_form_with_options draws its rows (ui.hpp, FormOptions).
typedef struct xodk_ui_form_options {
    float selector_height;  // a CHOICE's selector this tall; 0: the text's height + 6
    bool control_rings;     // the selected row's switch or slider ringed as well as its row lit
    bool own_label_indent;  // the labels start label_indent in from a row's left, in place of the theme's 28 or 12
    float label_indent;
    float label_share;      // the label column's share of a row's width; 0: a third
} xodk_ui_form_options;

// As xodk_ui_draw_form with options; options: null for the defaults.
void xodk_ui_draw_form_with_options(xodk_ui_rect area, const xodk_ui_field *fields, int count, xodk_ui_form_state *state, float row_height,
                                    bool selection, const xodk_ui_form_options *options);
// field: the field the press was on (null to ignore).
xodk_ui_form_result xodk_ui_press_form(const xodk_ui_field *fields, int count, xodk_ui_form_state *state, xodk_gamepad_button button, int *field);
void xodk_ui_draw_keyboard(xodk_ui_rect area, const xodk_ui_keyboard_state *keyboard, bool hints);
// The toast's text is the title's and must stay while it shows.
typedef struct xodk_ui_toast {
    const char *text;
    float shown_at;  // start at -1
    float seconds;
} xodk_ui_toast;
void xodk_ui_show_toast(xodk_ui_toast *toast, const char *text, float seconds);
void xodk_ui_draw_toast(const xodk_ui_toast *toast, float centre_x, float y);
// How xodk_ui_draw_toast_with_options draws its plate and text (ui.hpp, ToastOptions); zeroed, the plain toast, but for
// the three times and the radius, which are negative for their defaults.
typedef struct xodk_ui_toast_options {
    bool own_fill;               // the plate in fill_top and fill_bottom in place of the theme's
    xodk_ui_colour fill_top;
    xodk_ui_colour fill_bottom;
    bool own_edge;               // the edge in edge
    xodk_ui_colour edge;
    float edge_width;            // 0: 1
    bool own_text;               // the text in text
    xodk_ui_colour text;
    bool own_font;               // the text in font in place of the theme's
    uint8_t font;                // an xodk_canvas_font
    float text_scale;            // 0: 1
    float height;                // 0: the text's height + 16
    float side_padding;          // 0: 16
    float corner_radius;         // negative: half the height
    float fade_in_seconds;       // negative: 0.25
    float fade_out_seconds;      // negative: 0.25
    bool hide_glow;
} xodk_ui_toast_options;
void xodk_ui_draw_toast_with_options(const xodk_ui_toast *toast, float centre_x, float y, const xodk_ui_toast_options *options);
float xodk_ui_get_toast_height(const xodk_ui_toast_options *options);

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
