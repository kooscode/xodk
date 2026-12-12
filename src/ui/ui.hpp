// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK's widgets: menus, tools and dashboards on the canvas (<xodk/graphics/canvas.hpp>), read with gamepad button
// events (<xodk/input/gamepad.hpp>). Panels with headings and sections, tabs joined to their panel, pill buttons (LT,
// START) and round buttons (a letter or a shape in any colour), button hints, lists and tree views that scroll to their
// selection, lamps, radio buttons, choices, box buttons, progress bars, dialogs, text boxes, an on-screen keyboard and
// toasts, all in one theme. XODK Dash is
// built with them. sdk/docs/ui.md is the guide; the C API is <xodk/ui/ui.h>.
//
// The widgets are immediate: each frame the title draws what it shows, from its own state, and the widgets keep only
// their animation (a sliding selection, a scroll) in small state structures the title owns.
//
//     canvas::Open();
//     canvas::SetLogicalSize(854, 480);
//     ui::SetTheme(ui::PlainTheme());
//     ui::TabsState tabsState;
//     int tab = 0;
//     for (;;) {
//         ...read gamepad::NextButtonEvent, change tab ...
//         ui::BeginFrame();
//         canvas::FillRects(&screen, 1, ui::MakeColour(0x000000), canvas::Blend::NONE);
//         ui::Panel panel = ui::DrawTabs(ui::Rect{20, 20, 814, 400}, {"GAME", "VIDEO", "AUDIO"}, tab, tabsState);
//         ui::DrawPanelSection(panel, "VOLUME");
//         ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 8}, 0.6f);
//         ui::DrawHints(20, 448, {{ui::GamepadGlyph(gamepad::Button::A), "SELECT"}, {ui::PillGlyph("LT RT"), "TABS"}});
//         canvas::Present();
//     }
//
// Coordinates are the canvas's logical units. Every text is drawn as given: write labels in capitals where the look
// wants capitals (UpperCase does it).

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <xodk/graphics/canvas.hpp>
#include <xodk/input/gamepad.hpp>

namespace xodk::ui {

using Colour = graphics::canvas::Colour;
using Rect = graphics::canvas::Rect;
using Point = graphics::canvas::Point;
using Blend = graphics::canvas::Blend;
using Font = graphics::canvas::Font;

// --- Colours and the theme

// A colour from 0xRRGGBB and an alpha from 0 to 1.
[[nodiscard]] Colour MakeColour(uint32_t rgb, float alpha = 1.0f);

// colour with its alpha times alpha.
[[nodiscard]] Colour FadeColour(Colour colour, float alpha);

// The colour amount of the way from first to second (0: first, 1: second).
[[nodiscard]] Colour MixColours(Colour first, Colour second, float amount);

// What BeginFrame draws behind everything.
enum class Background : uint8_t {
    NONE,      // nothing: the title draws its own (or clears with a fill)
    GRADIENT,  // backgroundTop shaded down to backgroundBottom
    GRID,      // the gradient, a perspective grid in the accent sliding towards the viewer, and rising sparks
    PICTURE,   // backgroundPicture stretched over the screen
};

// Every colour the widgets draw with. One accent in five shades does most of the look; a title changes the look by
// changing the theme (SetTheme), never the widgets.
struct Theme {
    Colour accent;         // edges, rules, the selection, lit lamps
    Colour accentLight;    // headings, lit buttons' tops, labels in the accent
    Colour accentPale;     // selected text, the brightest highlights
    Colour accentDark;     // lit buttons' bottoms, progress fills' bottoms
    Colour accentDeep;     // marks drawn on lit buttons
    Colour textOnAccent;   // text on lit buttons and the selected tab's light
    Colour text;           // ordinary text
    Colour dimText;        // less important text, unselected labels
    Colour warning;        // waits and questions (amber)
    Colour error;          // errors and destructive questions (red)
    Colour metal;          // edges of unchosen controls
    Colour panelTop;       // a panel's glass at its top
    Colour panelBottom;    // and at its bottom
    Colour plateTop;       // unlit buttons, unselected tabs and empty bars, at their top
    Colour plateBottom;    // and at their bottom
    Colour track;          // the empty part of a scrollbar
    Colour headingPlate;   // the plate behind a centred heading
    float panelRadius;     // the corners of panels and dialogs
    float buttonRadius;    // the corners of box buttons and tabs
    float glow;            // how strong glows are, 0 (none) to 1
    Font font;             // the font of every widget's text
    bool capitals;         // widget text drawn in capitals (labels, names, dialogs); typed text stays as typed
    Background background;                          // drawn by BeginFrame
    Colour backgroundTop;                           // GRADIENT and GRID: the screen's top
    Colour backgroundBottom;                        // and its bottom
    const graphics::canvas::Texture *backgroundPicture;  // PICTURE (made with canvas::CreateTexture); null draws the gradient
    bool scanlines;        // EndFrame: a dark line every third row over everything, as a CRT
    bool darkSides;        // EndFrame: the screen's left and right edges shaded darker
    float dialogTitleScale;  // a dialog's title and wait body at most this large; 0: 2 at 720p, 1.5 at 480p
    float menuTextScale;     // DrawMenu's labels at most this large; 0: 3 at 720p, 2 at 480p
    Colour tabText;          // the labels of the tabs not selected
    Colour selectedTabText;  // the selected tab's label
};

// A plain theme: grey-blue glass with a blue accent. The default until SetTheme is called.
[[nodiscard]] Theme PlainTheme();

// The theme every widget draws with from now on.
void SetTheme(const Theme &theme);

[[nodiscard]] const Theme &GetTheme();

// --- The screen and its frames

// Opens the screen for the widgets: the canvas (1280 x 720 when the console offers it, else 640 x 480), a logical size
// of 854 x 480 units at 720p and 640 x 480 at 480p (both 480 tall), theme, and the gamepad button events. False when the
// screen cannot be shown (the debug output says why); the gamepad events run even then, so BACK can still restart. A
// held D-pad or stick direction repeats (gamepad::SetRepeat 400, 60). Launching a title or rebooting stops the gamepads
// by itself (xodk::title::AddExitStep); the last frame stays on screen for the next title.
[[nodiscard]] bool Open(const Theme &theme = PlainTheme());

// Stops the gamepad events and closes the canvas (for a title that goes on without the widgets).
void Close();

// The whole screen in logical units: {0, 0, 854, 480} or {0, 0, 640, 480}.
[[nodiscard]] Rect GetScreenArea();

// Starts a frame: takes the time the widgets animate with (a pulsing selection, a sliding tab light) and draws the
// theme's background. Call it once a frame, before the first widget.
void BeginFrame();

// Ends a frame: draws the theme's overlay (scanlines, dark sides) over everything and shows the frame at the next
// vertical blank (canvas::Present).
void EndFrame();

// Seconds since the first BeginFrame, and the seconds the last frame took (at most 0.1).
[[nodiscard]] float GetTime();
[[nodiscard]] float GetFrameSeconds();

// t clamped to 0 to 1 and eased in and out.
[[nodiscard]] float SmoothStep(float t);

// A value moved a step of the way to its target each frame (for sliding things); a value below 0 jumps.
[[nodiscard]] float Approach(float value, float target, float step = 0.3f);

// --- Shapes

// A rectangle with a colour at each corner (top left, top right, bottom right, bottom left).
void FillCorners(const Rect &rect, Colour topLeft, Colour topRight, Colour bottomRight, Colour bottomLeft, Blend blend = Blend::BLEND);

// A rectangle shaded from its top to its bottom, or from its left to its right.
void FillDown(const Rect &rect, Colour top, Colour bottom, Blend blend = Blend::BLEND);
void FillAcross(const Rect &rect, Colour left, Colour right, Blend blend = Blend::BLEND);

// A convex polygon (its points in order around it), shaded from its top to its bottom.
void FillPolygon(const std::vector<Point> &points, Colour top, Colour bottom, Blend blend = Blend::BLEND);

// The band between two closed outlines with as many points (inner inside outer): an outline of any shape.
void FillBand(const std::vector<Point> &outer, const std::vector<Point> &inner, Colour colour, Blend blend = Blend::BLEND);

// A rectangle with rounded corners, filled (shaded from top to bottom) or outlined width thick.
void FillRounded(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend = Blend::BLEND);
void StrokeRounded(const Rect &rect, float radius, float width, Colour colour, Blend blend = Blend::BLEND);

// The same with only the top corners rounded, as a tab's.
void FillRoundedTop(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend = Blend::BLEND);

// A soft light around a rounded rectangle, spread units wide, added to what is there.
void DrawGlow(const Rect &rect, float radius, Colour colour, float spread);

void FillCircle(float centreX, float centreY, float radius, Colour colour, Blend blend = Blend::BLEND);

// A ring radius across its middle, width thick.
void StrokeCircle(float centreX, float centreY, float radius, float width, Colour colour, Blend blend = Blend::BLEND);

// --- Clipping

// Keeps drawing inside rect (and inside any clip set before it) while it lives, and puts the clip before it back when it
// ends: a panel's contents that slide or scroll never draw past its edges.
//
//     {
//         ui::ClipScope clip(panel.rect);
//         ...draw the panel's contents...
//     }
// The clip before BeginClip narrowed it, which EndClip puts back (ClipScope does both).
struct SavedClip {
    bool hadClip;
    graphics::canvas::ClipRect before;
};

// Narrows the clip to rect, inside the clip set before; returns that one for EndClip.
SavedClip BeginClip(const Rect &rect);
void EndClip(const SavedClip &saved);

class ClipScope {
public:
    explicit ClipScope(const Rect &rect);
    ~ClipScope();
    ClipScope(const ClipScope &) = delete;
    ClipScope &operator=(const ClipScope &) = delete;

private:
    SavedClip saved;
};

// --- Text

// How wide and tall text is at scale in font (the theme's when not given): 8 units a character, 8 or 16 tall.
[[nodiscard]] float MeasureText(const std::string &text, float scale = 1);
[[nodiscard]] float MeasureText(const std::string &text, float scale, Font font);
[[nodiscard]] float GetTextHeight(float scale = 1);

// Text from x, y (its top left) at scale (whole scales stay sharp; 1.5 is fine for titles), in the theme's font.
void DrawText(float x, float y, const std::string &text, Colour colour, float scale = 1);

// The same in a given font.
void DrawTextInFont(float x, float y, const std::string &text, Colour colour, float scale, Font font);

// Text over a dark shadow, readable over anything.
void DrawShadowedText(float x, float y, const std::string &text, Colour colour, float scale = 1);

// Text with a faint halo of halo around it.
void DrawGlowingText(float x, float y, const std::string &text, Colour colour, Colour halo, float scale = 1);

// Text drawn exactly as written, never in the theme's capitals (units, typed text, descriptions).
void DrawTextAsWritten(float x, float y, const std::string &text, Colour colour, float scale = 1);

// Text slanted as italics, at scale 1.
void DrawSlantedText(float x, float y, const std::string &text, Colour colour);

// At most characters of text; longer text ends in "..".
[[nodiscard]] std::string ShortenText(const std::string &text, size_t characters);

// Text broken into lines of at most characters, at spaces or backslashes where it can be; "\n" always ends a line.
[[nodiscard]] std::vector<std::string> WrapText(const std::string &text, size_t characters);

// At most width units of text at scale; longer text ends in "..".
[[nodiscard]] std::string ShortenToWidth(const std::string &text, float width, float scale = 1);

// Text broken into lines at most width units wide at scale, as WrapText breaks it.
[[nodiscard]] std::vector<std::string> WrapToWidth(const std::string &text, float width, float scale = 1);

// text with a to z made capitals.
[[nodiscard]] std::string UpperCase(std::string text);

// How far text extra units too wide for its room is scrolled, since seconds after it was selected: it waits, scrolls to
// its end, waits and scrolls back (a marquee for a long selected name).
[[nodiscard]] float FindMarqueeOffset(float extra, float since);

// --- Buttons and hints

// What is drawn on a round button: a letter (or a short word) or a shape.
enum class ButtonShape : uint8_t {
    LETTER,
    TRIANGLE,
    CIRCLE,
    SQUARE,
    CROSS,
};

// A button as a legend shows it: a grey pill with its name (LT, START, BACK), or a round button in a colour with a
// letter or a shape on it (A, B, or a triangle).
struct ButtonGlyph {
    bool round = false;
    std::string label;                      // the pill's name, or the round button's letter
    ButtonShape shape = ButtonShape::LETTER;
    Colour colour{1, 1, 1, 1};              // the round button's colour
};

[[nodiscard]] ButtonGlyph PillGlyph(const std::string &label);
[[nodiscard]] ButtonGlyph RoundGlyph(const std::string &letter, Colour colour);
[[nodiscard]] ButtonGlyph ShapeGlyph(ButtonShape shape, Colour colour);

// The glyph of a controller's button: A, B, X, Y, BLACK and WHITE round in their colours on the controller, the rest
// pills with their names (START, BACK, LT, RT).
[[nodiscard]] ButtonGlyph GamepadGlyph(input::gamepad::Button button);

// Draws glyph with its top left at x, y, size units tall (18 is the legend's size). Returns its width.
float DrawButtonGlyph(float x, float y, const ButtonGlyph &glyph, float size = 18);

// One hint: a button and what it does.
struct Hint {
    ButtonGlyph glyph;
    std::string label;
};

// Draws a hint at x, y; returns the x for the next one.
float DrawHint(float x, float y, const Hint &hint);

// Draws hints in a row from x, y; returns the x after the last.
float DrawHints(float x, float y, const std::vector<Hint> &hints);

// How wide DrawHints draws hints.
[[nodiscard]] float MeasureHints(const std::vector<Hint> &hints);

// --- Panels

// A panel being filled: its rectangle, and the room inside it with a cursor that the panel's headings, sections and
// dividers move down. Draw a panel's own content at panel.x, panel.y and move panel.y past it.
struct Panel {
    Rect rect;    // the whole panel
    float x;      // the inside's left
    float y;      // where the next thing goes
    float width;  // the inside's width
    float bottom; // the inside's bottom
};

// Draws a panel: glass shaded from the theme's panelTop to panelBottom, with an edge in the accent. Its inside is
// padding units in from its edges.
Panel DrawPanel(const Rect &rect, float padding = 12);

// A heading centred on a rule that fades to both sides ("--- CONSOLE ---"), at the cursor; moves it down.
void DrawPanelHeading(Panel &panel, const std::string &heading);

// A section's heading at the left with a rule fading out to its right ("FTP SERVER -----"), a note after the heading in
// the warning colour when given, and text at the right end when given ("CONSOLE FLASH ---- 1 KERNEL"); moves the cursor
// down.
void DrawPanelSection(Panel &panel, const std::string &heading, const std::string &note = {}, const std::string &right = {});

// A rule across the panel fading out to the right, between two parts of it; moves the cursor down.
void DrawPanelDivider(Panel &panel);

// The same three anywhere: at x, y across width.
void DrawHeading(float x, float y, float width, const std::string &heading);
void DrawSectionHeading(float x, float y, float width, const std::string &heading, const std::string &note = {}, const std::string &right = {});
void DrawDivider(float x, float y, float width);

// The rows a heading, a section heading and a divider take.
inline constexpr float HEADING_HEIGHT = 22;
inline constexpr float SECTION_HEIGHT = 14;
inline constexpr float DIVIDER_HEIGHT = 8;

// --- Tabs

// What a row of tabs keeps between frames.
struct TabsState {
    float scroll = -1;  // the first tab shown when the tabs need more than their room
};

// The height of the tabs' row.
inline constexpr float TAB_HEIGHT = 22;

// Tabs along the top of area as folder tabs, the panel under them filling the rest of area and joined to the selected
// tab (no edge between them), the selected tab's label in the theme's selectedTabText. The tabs start and end clear of
// the panel's rounded corners. Labels are never cut: when the tabs need more than the room, the row shows whole tabs
// only, moving a tab at a time to keep the selected one in view, with a pulsing arrow at each end that has tabs out of
// view. Returns the panel, to fill as DrawPanel's.
Panel DrawTabs(const Rect &area, const std::vector<std::string> &labels, int selected, TabsState &state);

// The panel's rectangle under tabs drawn in area, without drawing anything (for a dialog over it).
[[nodiscard]] Rect GetTabsPanelArea(const Rect &area);

// The selected tab after button: LT the one to the left, RT the one to the right (wrapping), else selected.
[[nodiscard]] int PressTabs(int selected, int count, input::gamepad::Button button);

// The hint for the tabs' buttons: LT RT TABS.
[[nodiscard]] Hint GetTabsHint();

// --- Lists and trees

// What a list keeps between frames: its scroll and its selection bar, both sliding.
struct ListState {
    float scroll = 0;
    float barY = -1;
    int selected = -1;
    float selectedSince = 0;  // GetTime when the selection last changed (for marquees)
};

// A list being drawn: BeginList lays it out, ListRow gives each row's rectangle, EndList finishes it.
struct ListView {
    Rect area;
    float rowHeight;            // every row's height, when rowHeights is null
    int rowCount;
    float top;                  // the first row's y, scrolled
    float contentHeight;
    const float *rowHeights;    // each row's own height (the title's array, kept while the list is drawn), or null
    bool hadClip;               // the clip set before BeginList, which EndList puts back
    graphics::canvas::ClipRect outerClip;
};

// The selection bar across row: a band fading to the right, a bright edge and a bobbing chevron left of it.
void DrawSelectionBar(const Rect &row);

// Lays out rowCount rows of rowHeight in area, scrolled to keep selected (-1: none) in view, draws the selection bar
// (unless selectionBar is false: a row that draws its own highlight, as a lit button), and clips drawing to area (inside
// any clip set before) until EndList puts the clip before back.
ListView BeginList(const Rect &area, int rowCount, float rowHeight, int selected, ListState &state, bool selectionBar = true);

// The same with rows of their own heights (a heading row shorter, a row with two lines taller); rowHeights is kept by
// the title until EndList.
ListView BeginList(const Rect &area, std::span<const float> rowHeights, int selected, ListState &state, bool selectionBar = true);

// The row a press moves the selection to: step rows on (-1 up, 1 down), past the rows selectable says are not (a
// heading, a greyed row); at the ends it stays, or wraps round when wrap is true. -1 when no row can be selected.
[[nodiscard]] int StepSelection(const std::vector<bool> &selectable, int selected, int step, bool wrap = false);

// Row index's rectangle (it may lie outside the area: skip rows IsRowVisible says are not).
[[nodiscard]] Rect ListRow(const ListView &list, int index);
[[nodiscard]] bool IsRowVisible(const ListView &list, int index);

// Ends the clip and draws a scrollbar at the area's right when the rows do not all fit.
void EndList(const ListView &list);

// A scrollbar in track for content contentHeight tall, visible of it shown, scrolled by scroll.
void DrawScrollbar(const Rect &track, float contentHeight, float visible, float scroll);

// The icon at the start of a tree row.
enum class TreeIcon : uint8_t {
    NONE,
    FOLDER,
    FILE,
};

// One row of a tree: a node at depth (0 at the left), an arrow when it opens, an icon, its label and what else it tells.
struct TreeNode {
    int depth = 0;
    std::string label;
    float labelScale = 1;       // larger (1.5) for the rows that matter most, drawn in the text colour with a shadow
    TreeIcon icon = TreeIcon::NONE;
    bool expandable = false;    // an arrow: open (pointing down) or closed (pointing right)
    bool open = false;
    bool highlighted = false;   // its icon in the accent (a folder that is special, as a deploy target)
    std::string detail;         // after the label (a space between them), dim
    std::string note;           // after the label, in the warning colour
    std::string info;           // at the right, dim (or in the accent when infoInAccent)
    bool infoInAccent = false;
};

// The height of a tree's rows.
inline constexpr float TREE_ROW_HEIGHT = 20;

// A tree's nodes as rows in area, the selected one under the selection bar, scrolled to stay in view; a selected label
// too long for its room scrolls as a marquee.
void DrawTree(const Rect &area, const std::vector<TreeNode> &nodes, int selected, ListState &state);

// The small pictures a tree draws, for rows a title draws itself.
void DrawTreeArrow(float centreX, float centreY, bool open, Colour colour);
void DrawFolderIcon(float x, float y, Colour colour);
void DrawFileIcon(float x, float y, Colour colour);

// --- Controls

// How a status lamp is lit.
enum class Lamp : uint8_t {
    OFF,      // dark
    ON,       // the accent, with a soft glow
    WAITING,  // slowly pulsing in the warning colour
    FAILED,   // the error colour
};

// A round lamp centred at x, y.
void DrawLamp(float x, float y, Lamp lamp);

// The colour of text under a lamp: the lamp's.
[[nodiscard]] Colour GetLampTextColour(Lamp lamp);

// A lamp, a name and lines under them (a service's state); returns the y after them.
struct StatusLine {
    std::string text;
    Colour colour;
};
float DrawStatus(float x, float y, float width, const std::string &name, Lamp lamp, const std::vector<StatusLine> &lines);

// A radio button with its label at x, y (its text's top): filled when on, ringed when highlighted (A chooses it),
// greyed when not usable; on in the accent, or in grey when accentWhenOn is false (an OFF choice). Returns the x after.
float DrawRadio(float x, float y, const std::string &label, bool on, bool highlighted, bool usable = true, bool accentWhenOn = true);

// Choices as pills in a row at x, y (the row's top): the chosen one lit, the highlighted one ringed (-1: none). Returns
// the x after them.
float DrawChoices(float x, float y, const std::vector<std::string> &labels, int chosen, int highlighted);

// How a box button looks.
struct BoxButtonOptions {
    float textScale = 0;  // 0: 2 when the label fits, else 1
    bool shine = false;   // when lit: a sweeping shine and a chevron before the label (a large menu button)
};

// A button in a box: lit and pulsing while highlighted, else an edge in the accent. The label always fits: drawn
// smaller than its scale when the button is too narrow for it, down to scale 1, then shortened.
void DrawBoxButton(const Rect &button, const std::string &label, bool lit, const BoxButtonOptions &options = {});

// A progress bar or a meter: fraction (0 to 1) of it filled in the accent, or in the warning colour.
void DrawProgressBar(const Rect &bar, float fraction, bool warning = false);

// A badge: text on a small rounded plate in colour (DEFAULT, ACTIVE, NEW), its top left at x, y; returns its width.
float DrawBadge(float x, float y, const std::string &text, Colour colour);

// How wide DrawBadge draws text (to place a badge by its right end).
[[nodiscard]] float MeasureBadge(const std::string &text);

// A check box with its label at x, y (its text's top): ticked when checked, ringed when highlighted, greyed when not
// usable; the label in labelColour when given (a warning in amber). Returns the x after it.
float DrawCheckBox(float x, float y, const std::string &label, bool checked, bool highlighted, bool usable = true,
                   std::optional<Colour> labelColour = std::nullopt);

// Text centred on centreX, its top at y (a list's "NO FILES", a title).
void DrawCentredText(float centreX, float y, const std::string &text, Colour colour, float scale = 1);

// A warning sign: a triangle in colour with a "!", width wide, its top at x, y.
void DrawWarningSign(float x, float y, float width, Colour colour);

// --- Menus and navigation

// Draws what stands behind a dialog or an animation that owns the frames (Ask, Notify, Wait, PlayLaunch): the title's
// own screen; empty: the theme's background alone.
using DrawBehind = std::function<void()>;

// A direction a button gives, from the D-pad or the left stick alike.
enum class Direction : uint8_t {
    NONE,
    UP,
    DOWN,
    LEFT,
    RIGHT,
};

[[nodiscard]] Direction GetDirection(input::gamepad::Button button);

// A menu of large buttons, one above the other (a start screen, an exit screen).
struct MenuState {
    int selected = 0;
};

enum class MenuResult : uint8_t {
    NONE,       // the press did nothing in the menu
    MOVED,      // up or down moved the selection (wrapping)
    CHOSEN,     // A chose the selected item
    CANCELLED,  // B
};

// Feeds a button press to a menu of count items. A repeated press (a held direction, ButtonEvent::repeat) stops at the
// first and last items; a fresh press wraps round.
MenuResult PressMenu(MenuState &menu, int count, input::gamepad::Button button, bool repeat = false);

// Draws the menu's items as large box buttons centred in area, buttonHeight tall with a gap of half that, the selected
// one lit with a shine; labels at the theme's menuTextScale, smaller where a button is too narrow for one.
void DrawMenu(const Rect &area, const std::vector<std::string> &items, const MenuState &menu, float buttonHeight = 46);

// Plays the launch animation before another title starts: the screen flashes, text ("STARTING ...") shows and fades to
// black over about seconds, leaving it on black as the last frame the next title starts from. behind draws the screen
// it starts from (empty: the background). Call xodk::title::LaunchTitle after it.
void PlayLaunch(const std::string &text, const DrawBehind &behind = {}, float seconds = 0.7f);

// --- Dialogs

enum class DialogKind : uint8_t {
    QUESTION,  // the confirm and cancel hints (A and B), in the warning colour
    NOTICE,    // the ok hint (A) only
    WAIT,      // no hints: body in large dim text until the title ends it
    WARNING,   // a destructive question: the error colour and a warning sign
};

// A dialog's answer.
enum class DialogAnswer : uint8_t {
    NONE,     // not answered (yet)
    CONFIRM,  // A: yes, or ok
    CANCEL,   // B: no, or closed
};

// A dialog. The box grows to what it holds: a title too wide for the box is drawn smaller, down to scale 1, then over
// several lines; the detail and the alert wrap; nothing is cut. "\n" in them starts a new line. A WAIT shows its
// title, detail, alert and body like the others, with a progress bar or a sweep under them instead of hints.
struct Dialog {
    DialogKind kind = DialogKind::QUESTION;
    std::string title;     // large
    std::string detail;    // small and dim, wrapped
    std::string alert;     // small, in the dialog's colour, wrapped
    std::string body;      // WAIT: large and dim under the title
    std::string confirm = "YES";
    std::string cancel = "NO";
    std::string ok = "OK";
    bool canConfirm = true;  // QUESTION and WARNING: false shows the cancel hint only
    float progress = -1;     // WAIT: a progress bar this full (0 to 1) under the body; below 0 none
    bool sweep = false;      // WAIT without progress: a band sweeping across the bar (work of unknown length)
    float timeout = 0;       // Ask and Notify: seconds after which timeoutAnswer is taken by itself; 0 for none
    DialogAnswer timeoutAnswer = DialogAnswer::CANCEL;
    bool timeoutWithController = true;  // false: the time runs only while no controller is plugged in
    bool showCountdown = false;  // the seconds left drawn beside the hint of timeoutAnswer, as "NO 9"
    float secondsLeft = -1;  // what the countdown shows; Ask and Notify set it
    bool closeWithB = true;  // NOTICE: B closes it as A does; false: only A
    bool cancellable = false;  // WAIT: B cancels it (Wait returns false), with a hint for it
    std::optional<Point> legend;  // Ask, Notify, Wait: the dialog's hints drawn here too, as a screen's legend shows them
};

// A dialog box centred in area, which is dimmed under it.
void DrawDialog(const Rect &area, const Dialog &dialog);

// The answer a button press gives dialog: A confirms (a QUESTION or WARNING only while canConfirm), B cancels; on a
// NOTICE A closes it, and B too while closeWithB; a WAIT takes B only while cancellable.
[[nodiscard]] DialogAnswer PressDialog(const Dialog &dialog, input::gamepad::Button button);


// Shows dialog until it is answered (or its time runs out) and returns whether it was confirmed. It stands over area
// (a tab's panel, say; the whole screen when not given). Owns the frames meanwhile: BeginFrame, behind, the dialog,
// EndFrame. Needs Open.
[[nodiscard]] bool Ask(const Dialog &dialog, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// The same for a NOTICE: returns once it is closed (or its time runs out).
void Notify(const Dialog &dialog, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// Shows a WAIT dialog until step returns true (Wait returns true), or until B cancels it when it is cancellable (Wait
// returns false). step runs once a frame on this thread and may change the dialog (its progress, its body); long work
// runs on a thread of the title's, with step asking whether it is done.
bool Wait(Dialog dialog, const std::function<bool(Dialog &)> &step, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// --- Text boxes

// What a text box holds: its text (UTF-8), the caret (a byte offset into it), and the most bytes it takes (0: no limit).
struct TextBoxState {
    std::string text;
    size_t caret = 0;
    size_t maximumLength = 0;
};

// A text box: its text (stars for a password), the caret blinking while focused, placeholder in dim text while empty.
// The text scrolls to keep the caret in view.
void DrawTextBox(const Rect &box, const TextBoxState &state, bool focused, const std::string &placeholder = {}, bool password = false);

// --- The on-screen keyboard

// The keyboard's layouts, the same as SDL's on-screen keyboard's (sdk/docs/sdl3.md).
enum class KeyboardLayout : uint8_t {
    TEXT,    // letters and digits, punctuation with shift
    EMAIL,   // @ . _ - beside the letters, ".com" (e-mail addresses and user names)
    URL,     // : / . - beside the letters, "https://" and ".com"
    NUMBER,  // a keypad of digits
    IPV4,    // a keypad of digits with a dot
};

// The keyboard's layout, its selected key and its shift.
struct KeyboardState {
    KeyboardLayout layout = KeyboardLayout::TEXT;
    int row = 0;
    int column = 0;
    bool shifted = false;
};

// Opens the keyboard on layout: the layout's first key selected, shifted when capitals is true (on the layouts with
// shift).
void OpenKeyboard(KeyboardState &keyboard, KeyboardLayout layout, bool capitals = false);

// What a press did on the keyboard.
enum class KeyboardResult : uint8_t {
    NONE,    // a move, a key typed, a delete or a shift
    ENTER,   // the enter key or START: the text is done
    CANCEL,  // BACK: the title puts the text back as it was
};

// Feeds a button press to the keyboard, typing into box: the D-pad or the left stick moves over the keys, A presses the
// selected key, B deletes before the caret, X types a space (a dot on the address and IPv4 layouts), Y shifts, START
// enters, BACK cancels, the triggers move the caret.
KeyboardResult PressKeyboard(KeyboardState &keyboard, TextBoxState &box, input::gamepad::Button button);

// Where the keyboard goes: centred in within with its top at y, as wide as its layout needs (620 units for letters, 280
// for a keypad) but never wider than within, and as tall as its keys (and hints, with hints) are.
[[nodiscard]] Rect PlaceKeyboard(const KeyboardState &keyboard, const Rect &within, float y, bool hints = true);

// Draws the keyboard in area (as PlaceKeyboard gives it): its keys, the selected one lit, and with hints its hints under
// them. A title whose legend shows the keyboard's hints (GetKeyboardHints) passes false to both.
void DrawKeyboard(const Rect &area, const KeyboardState &keyboard, bool hints = true);

// The hints the keyboard draws under its keys, for a legend elsewhere.
[[nodiscard]] std::vector<Hint> GetKeyboardHints(const KeyboardState &keyboard);

// --- Toasts

// A one-line message that shows for a few seconds and fades.
struct Toast {
    std::string text;
    float shownAt = -1;
    float seconds = 3;
};

// Shows text for seconds from now (replacing what the toast showed).
void ShowToast(Toast &toast, const std::string &text, float seconds = 3);

// Draws the toast centred on centreX with its top at y, while it shows; nothing once it is over.
void DrawToast(const Toast &toast, float centreX, float y);

// --- Screens for tools

// A whole screen for a small program whose interface is text and a few questions (a disk check, an installer, a
// loader): a heading at the top, lines printed under it that scroll up when the screen is full, a picture behind them
// when given, and dialogs over it all. Each call that shows something draws a frame; the dialogs own the frames until
// answered. Needs Open.
//
//     ui::Screen screen("DISK CHECK");
//     screen.Print("CHECKING DRIVE %c", 'E');
//     if (screen.Ask(ui::Dialog{.title = "FIX THE ERRORS FOUND?"}))
//         screen.Wait(ui::Dialog{.title = "FIXING", .sweep = true}, [](ui::Dialog &) { return FixingDone(); });
class Screen {
public:
    explicit Screen(std::string heading);

    // Adds text (printf's format) as lines ("\n" starts a new one, a long line wraps) and shows the screen.
    void Print(const char *format, ...) __attribute__((format(printf, 2, 3)));

    // Removes every line.
    void Clear();

    // The heading at the top.
    void SetHeading(std::string heading);

    // A picture under the lines, stretched over the screen (null for none); the caller keeps it alive.
    void SetPicture(const graphics::canvas::Texture *picture);

    // Draws the screen without starting or ending a frame (for a DrawBehind).
    void Draw() const;

    // Shows the screen for one frame.
    void Show() const;

    // Ask, Notify and Wait over this screen.
    [[nodiscard]] bool Ask(const Dialog &dialog) const;
    void Notify(const Dialog &dialog) const;
    bool Wait(const Dialog &dialog, const std::function<bool(Dialog &)> &step) const;

    // A choice from items in a menu over the screen; the index chosen, or -1 when B cancels it.
    [[nodiscard]] int Choose(const std::string &title, const std::vector<std::string> &items) const;

    // Shows the screen until one of buttons is pressed (with hints naming each, when given) and returns it.
    input::gamepad::Button WaitForButton(const std::vector<input::gamepad::Button> &buttons, const std::vector<Hint> &hints = {}) const;

    // The lines drawn exactly as printed, never in the theme's capitals (true), or as the theme draws text (false, the
    // default).
    void SetTextAsWritten(bool asWritten);

private:
    std::string heading;
    std::vector<std::string> lines;
    const graphics::canvas::Texture *picture = nullptr;
    bool asWritten = false;
};

}  // namespace xodk::ui
