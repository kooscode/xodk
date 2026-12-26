// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK's widgets: menus, tools and dashboards on the canvas (<xodk/graphics/canvas.hpp>), on a screen of their own or
// over a title's OpenGL or SDL frame (OpenOverlay), read with gamepad button events (<xodk/input/gamepad.hpp>). Panels
// with headings and sections, tabs joined to their panel, pill buttons (LT, START) and round buttons (a letter or a
// shape in any colour), button hints, lists and tree views that scroll to their selection, menus, forms of settings,
// switches, sliders and selectors, lamps, radio buttons, choices, box buttons, progress bars, dialogs, text boxes, an
// on-screen keyboard and toasts, all in one theme. Around them: layout (Stack, SplitColumns, FitText), scroll views,
// focus over controls side by side, transitions, the widgets' words through a translator, and a debug overlay of the
// frame's cost. XODK Dash is built with them. sdk/docs/ui.md is the guide; the C API is <xodk/ui/ui.h>.
//
// The widgets are immediate: each frame the title draws what it shows, from its own state, and the widgets keep their
// animation (a sliding selection, a scroll) in small state structures the title owns. They allocate nothing in a steady
// frame (sdk/docs/ui.md, "Costs").
//
//     if (!ui::Open(ui::PlainTheme()))
//         return 1;
//     ui::TabsState tabsState;
//     int tab = 0;
//     for (;;) {
//         gamepad::ButtonEvent event;
//         while (gamepad::NextButtonEvent(&event)) {
//             if (event.pressed)
//                 tab = ui::PressTabs(tab, 3, event.button);
//         }
//         ui::BeginFrame();
//         ui::Rect screen = ui::GetScreenArea();
//         ui::Panel panel = ui::DrawTabs(ui::Rect{20, 20, screen.w - 40, 400}, {"GAME", "VIDEO", "AUDIO"}, tab, tabsState);
//         ui::DrawPanelSection(panel, "VOLUME");
//         ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 8}, 0.6f);
//         ui::DrawHints(20, 448, {{ui::GamepadGlyph(gamepad::Button::A), "SELECT"}, {ui::PillGlyph("LT RT"), "TABS"}});
//         ui::EndFrame();
//     }
//
// Coordinates are the canvas's logical units. Text is drawn as given, or in capitals where the theme's capitals says
// so; DrawTextAsWritten and an AsWrittenScope keep text as written under such a theme.

#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <string_view>
#include <xodk/graphics/canvas.hpp>
#include <xodk/input/gamepad.hpp>
#include <xodk/runtime/files/ini.hpp>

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

// The surfaces a title may draw itself (Theme::drawSurface).
enum class Surface : uint32_t {
    PANEL,          // DrawPanel's glass and a tab view's body
    DIALOG,         // a dialog's box
    BUTTON,         // a box button; a menu's items are box buttons
    TAB,            // a tab of a tab view; LIT for the selected one
    SELECTION_BAR,  // a list's selection bar (always LIT)
    KEY,            // a key of the on-screen keyboard
    CHOICE,         // a pill of DrawChoices; LIT for the chosen one, FOCUSED_NORMAL or FOCUSED_LIT for the highlighted one
    SELECTOR,       // the plate behind DrawSelector's value, between its arrows; LIT while highlighted (a form's selected row)
};

enum class SurfaceState : uint32_t {
    NORMAL,
    LIT,             // it has the focus or is the selected one
    FOCUSED_NORMAL,  // a CHOICE not chosen that has the focus: the drawer draws its ring
    FOCUSED_LIT,     // the chosen CHOICE with the focus
};

// Draws surface in rect, whose corners have radius, in place of the theme's own glass, plates, edges and glows: with the
// canvas and the drawing functions below, animated from GetTime, leaving the clip, the scale and the offset as they
// were. True when it drew the surface; false has the widget draw its own, so a title draws only the kinds it wants.
// The widget draws its label and marks over it. A choice's pill comes once, in one of four states: the focus is a state
// of its own there, since the chosen pill and the highlighted one differ, and the drawer that draws a pill draws its
// focus ring too (the widget then draws no edge and no ring). The two FOCUSED states come with CHOICE alone, so a
// drawer written for the other surfaces sees the states it knows.
using SurfaceDrawer = bool (*)(const Rect *rect, float radius, Surface surface, SurfaceState state, void *context);

// Every colour the widgets draw with. One accent in five shades does most of the look; a title changes the look by
// changing the theme (SetTheme), never the widgets.
//
// flatShading draws the widgets flat. Each fill is one colour: the accent where a lit part shades from accentLight to
// accentDark, the top colour of a pair elsewhere (panelTop, plateTop). Lamps are rings (in the metal when OFF; lit, in
// litLampRing round a disc in the lamp's colour), round button glyphs plain discs (a dark one in a thin ring in the
// metal), pill glyphs one grey, a slider's knob one disc; the shines on lit buttons and their sweep are left out;
// heading, section and divider rules are solid; the selection bar is one strength across its row; a spinner's arc is
// one strength along its length. A surface the theme's drawSurface draws is the title's, as before. Glows are the
// theme's glow (0 for none), and the screen's background its own fields.
//
// A loaded font's glyphs are made at the height it was loaded at, and text drawn at a scale above 1 stretches them. The
// parts drawn larger have a font of their own, to be loaded at the size wanted and drawn at scale 1: headingFont,
// buttonFont (with buttonTextScale 1), menuFont (with menuTextScale 1), dialogTitleFont (with dialogTitleScale 1) and
// treeLabelFont (a tree's large labels, whatever their labelScale).
//
// textShadows puts the dark shadow of DrawShadowedText under the widgets' prominent text: a status block's name, the
// selected tab's label, a dialog's title, a tree's large labels, a Screen's lines and PlayLaunch's text. Off, that text
// is plain.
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
    float dialogTitleScale;  // a dialog's title and wait body at most this large; 0: 2 at 720p, 1.5 at 480p (1 with dialogTitleFont)
    float menuTextScale;     // DrawMenu's labels at most this large; 0: 3 at 720p, 2 at 480p (1 with menuFont)
    Colour tabText;          // the labels of the tabs not selected
    Colour selectedTabText;  // the selected tab's label
    SurfaceDrawer drawSurface;  // the title's own panels, buttons, tabs, bars and keys; null: the theme's
    void *drawSurfaceContext;   // passed to drawSurface
    bool ownButtonFont;         // box buttons' labels (menus' items) in buttonFont in place of font
    Font buttonFont;
    bool ownHeadingFont;        // panels' and sections' headings in headingFont in place of font
    Font headingFont;
    Colour buttonText;          // a box button's label; alpha 0: accentLight
    Colour litButtonText;       // a lit box button's label; alpha 0: textOnAccent
    bool hideMenuChevron;       // DrawMenu's lit item without the chevron before its label (the surface marks it)
    bool stillSelection;        // a list's selection bar without its pulse and its chevron without its bob
    bool hideSelectionChevron;  // a list's selection bar without the chevron left of it (hideMenuChevron is the menu's)
    float buttonTextScale;      // a box button's label at most this large where its options give no textScale; 0: 2
    Colour selectorFill;        // the plate behind a selector's value, with no edge; alpha 0: a faint accent with an accent edge
    Colour selectorText;        // a selector's value; alpha 0: accent
    Colour selectorArrows;      // a selector's arrows where there is a value that way; alpha 0: accentLight
    bool flatShading;           // every part a widget draws by itself in one colour: no gradient, highlight, rim or fading rule
    bool textShadows;           // the widgets' prominent text (a dialog's title, the selected tab) over a dark shadow
    bool ownMenuFont;           // DrawMenu's labels in menuFont in place of buttonFont (or font)
    Font menuFont;
    bool ownDialogTitleFont;    // a dialog's title and wait body in dialogTitleFont in place of font (a title too long for a line: in font)
    Font dialogTitleFont;
    Colour litLampRing;         // flatShading: the ring of a lamp that is on, waiting or failed; alpha 0: text
    Colour onLampFill;          // a lamp that is on, shaded or flat (its rim and highlight shaded from it); alpha 0: accent
    bool ownTreeLabelFont;      // a tree's large labels (labelScale above 1) in treeLabelFont at scale 1 in place of font stretched
    Font treeLabelFont;
    float statusLineGap;        // DrawStatus: the space under the name and under each line; 0: 6 under the name, 4 under a line
    float statusBlockGap;       // DrawStatus: the space under its last line, before what follows; 0: 6
    float treeRowHeight;        // DrawTree: its rows this tall (the tallest label where that is more); 0: TREE_ROW_HEIGHT, or that label + 4
};

// A plain theme: grey-blue glass with a blue accent. The default until SetTheme is called.
[[nodiscard]] Theme PlainTheme();

// The theme every widget draws with from now on.
void SetTheme(const Theme &theme);

[[nodiscard]] const Theme &GetTheme();

// --- The screen and its frames

// Opens the screen for the widgets: the canvas (1280 x 720 when the console offers it, else 640 x 480), a logical size
// of 854 x 480 units on a wide screen (720p, or 480 lines with the console set to widescreen) and 640 x 480 on a 4:3
// one, theme, and the gamepad button events. False when the screen cannot be shown (the debug output says why); the
// gamepad events run even then, so BACK can still restart. A held D-pad or stick direction repeats (gamepad::SetRepeat
// 400, 60). Launching a title or rebooting stops the gamepads by itself (xodk::title::AddExitStep); the last frame
// stays on screen for the next title. It waits 0.7 to 2 s for the pads plugged in to be set up (gamepad::Start), so no
// frame stalls for them later; with waitForPads false it returns at once and the title can draw its first frame (a
// splash) straight away, but the pads are then set up during the next frames' gamepad events, stalling about 0.3 to
// 0.5 s for each pad and hub (PERFORMANCE.md section 3).
[[nodiscard]] bool Open(const Theme &theme = PlainTheme(), bool waitForPads = true);

// As Open, with the canvas opened in the first of screen's modes the console offers (canvas::OpenSettings):
//     ui::Open(theme, true, {.preferredModes = {graphics::canvas::OutputMode::MODE_480P}});
// The logical size follows the mode set and the console's widescreen setting: 854 x 480 units at 720p; at 480p and
// 480i 640 x 480, or 854 x 480 (squeezed into the 640 pixels, which the TV stretches to 16:9) with widescreen on.
[[nodiscard]] bool Open(const Theme &theme, bool waitForPads, const graphics::canvas::OpenSettings &screen);

// Opens the widgets over an OpenGL or SDL frame (canvas::OpenOverlay), for a 3D title's menus and HUD: after the
// window, with the same logical size and theme as Open. The title keeps its screen, its frames and its input (SDL's
// gamepads; the gamepad events are not started), and draws the widgets after its scene: BeginFrame (no background),
// the widgets, EndFrame (no wait), then its own swap. SDL's renderer holds its draws until it presents, so a title
// drawing with it calls SDL_FlushRenderer before BeginFrame. Ask, Notify, Wait and Screen run their own frames, so they are
// not for an overlay. False when the canvas cannot open (the debug output says why).
[[nodiscard]] bool OpenOverlay(const Theme &theme = PlainTheme());

// Stops the gamepad events and closes the canvas (for a title that goes on without the widgets).
void Close();

// The whole screen in logical units: {0, 0, 854, 480} or {0, 0, 640, 480}.
[[nodiscard]] Rect GetScreenArea();

// Starts a frame: takes the time the widgets animate with (a pulsing selection, the tabs' slide) and draws the
// theme's background (none in an overlay). Call it once a frame, before the first widget.
void BeginFrame();

// What the last frame cost (EndFrame takes it): the canvas's draws and vertices, and the CPU time from BeginFrame to
// EndFrame, before the wait for the vertical blank. Log it once a second while working on a screen; PERFORMANCE.md
// section 8 has the costs of whole screens on a console.
struct FrameStatistics {
    int draws;
    int vertices;
    float milliseconds;
};
[[nodiscard]] FrameStatistics GetFrameStatistics();

// The last frame's statistics in a small box at the screen's top right, in the 8 x 8 font, while working on a screen.
void DrawDebugOverlay();

// An outline in the warning colour around each of rects (the title's layout: rows, columns, focus targets), to see
// where things are laid out while working on a screen.
void DrawDebugBounds(std::span<const Rect> rects);

// Ends a frame: draws the theme's overlay (scanlines, dark sides) over everything and shows the frame at the next
// vertical blank (canvas::Present). In an overlay (OpenOverlay) it ends the widgets' drawing at once; the title's swap
// shows the frame.
void EndFrame();

// Seconds since the first BeginFrame, and the seconds the last frame took (at most 0.1).
[[nodiscard]] float GetTime();
[[nodiscard]] float GetFrameSeconds();

// t clamped to 0 to 1 and eased in and out.
[[nodiscard]] float SmoothStep(float t);

// A value moved towards its target (for sliding things): step is the share of the way taken in a 60th of a second, so
// the movement lasts the same at any frame rate (GetFrameSeconds); a value below 0 jumps.
[[nodiscard]] float Approach(float value, float target, float step = 0.3f);

// --- Shapes

// A rectangle with a colour at each corner (top left, top right, bottom right, bottom left).
void FillCorners(const Rect &rect, Colour topLeft, Colour topRight, Colour bottomRight, Colour bottomLeft, Blend blend = Blend::BLEND);

// A rectangle shaded from its top to its bottom, or from its left to its right.
void FillDown(const Rect &rect, Colour top, Colour bottom, Blend blend = Blend::BLEND);
void FillAcross(const Rect &rect, Colour left, Colour right, Blend blend = Blend::BLEND);

// A convex polygon (its points in order around it), shaded from its top to its bottom.
void FillPolygon(std::span<const Point> points, Colour top, Colour bottom, Blend blend = Blend::BLEND);
void FillPolygon(std::initializer_list<Point> points, Colour top, Colour bottom, Blend blend = Blend::BLEND);

// The band between two closed outlines with as many points (inner inside outer): an outline of any shape.
void FillBand(std::span<const Point> outer, std::span<const Point> inner, Colour colour, Blend blend = Blend::BLEND);

// A rectangle with rounded corners, filled (shaded from top to bottom) or outlined width thick. Rounded rectangles are
// put on the output's pixels at render scale 1: each side on the pixel boundary a plain fill of rect ends at, an
// outline a whole number of pixels wide (one at least, the lower number from halfway: 1 unit is 1 pixel at 720p) and as
// wide round the corners, and each arc ending on the two sides it joins, so a fill and an outline of one rect cover the
// same pixels. A corner is drawn in chords within a quarter of a pixel of its arc, as many as its radius in pixels
// needs (5 for 12 units at 720p, 16 at most), with no anti-aliasing.
void FillRounded(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend = Blend::BLEND);
void StrokeRounded(const Rect &rect, float radius, float width, Colour colour, Blend blend = Blend::BLEND);

// The same with only the top corners rounded, as a tab's.
void FillRoundedTop(const Rect &rect, float radius, Colour top, Colour bottom, Blend blend = Blend::BLEND);

// A texture (canvas::CreateTexture, CreateCompressedTexture) drawn over rect with its corners cut as FillRounded cuts
// them, its colour times colour: cover art and avatars on rounded panels. The picture is stretched over rect as
// canvas::DrawTexture stretches it, so it keeps its shape when rect has the texture's proportions. One draw.
void DrawRoundedTexture(const graphics::canvas::Texture *texture, const Rect &rect, float radius, Colour colour = Colour{1, 1, 1, 1},
                        Blend blend = Blend::BLEND);

// The same with only the part source of the texture, in texels from its top left (cut to the part inside the texture,
// as canvas::DrawTextureRegion cuts it), stretched over rect: a cover cropped to fill a box of another shape.
void DrawRoundedTexture(const graphics::canvas::Texture *texture, const Rect &rect, float radius, const Rect &source,
                        Colour colour = Colour{1, 1, 1, 1}, Blend blend = Blend::BLEND);

// A soft light around a rounded rectangle, spread units wide, added to what is there.
void DrawGlow(const Rect &rect, float radius, Colour colour, float spread);

void FillCircle(float centreX, float centreY, float radius, Colour colour, Blend blend = Blend::BLEND);

// A ring radius across its middle, width thick.
void StrokeCircle(float centreX, float centreY, float radius, float width, Colour colour, Blend blend = Blend::BLEND);

// A star of five points centred at centreX, centreY, one point up: its points outerRadius from the centre, the
// corners between them innerRadius (0.4 of outerRadius is the usual star). For ratings and favourites. One draw.
void DrawStar(float centreX, float centreY, float outerRadius, float innerRadius, Colour colour, Blend blend = Blend::BLEND);

// A busy spinner for work of unknown length: a faint ring radius across its middle with an arc of colour that fades
// along its tail and turns once a second on the frame's time (GetTime), so it needs no state. Its ring is a quarter of
// the radius thick (at least 2 units). One draw.
void DrawSpinner(float centreX, float centreY, float radius, Colour colour);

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

// Moves everything drawn while it lives by x, y units (on top of any OffsetScope around it), and puts the offset back
// when it ends: content that slides in or scrolls is drawn at its own coordinates. A clip set inside it (ClipScope, a
// list) moves with it; one set before it stays.
//
//     {
//         ui::OffsetScope slideIn(-(1 - slide) * 300, 0);
//         ui::DrawPanel(card);
//     }
class OffsetScope {
public:
    OffsetScope(float x, float y);
    ~OffsetScope();
    OffsetScope(const OffsetScope &) = delete;
    OffsetScope &operator=(const OffsetScope &) = delete;

private:
    graphics::canvas::Point before;
};

// --- Text

// How wide and tall text is at scale in font (the theme's when not given): 8 units a character, 8 or 16 tall.
[[nodiscard]] float MeasureText(std::string_view text, float scale = 1);
[[nodiscard]] float MeasureText(std::string_view text, float scale, Font font);
[[nodiscard]] float GetTextHeight(float scale = 1);
[[nodiscard]] float GetTextHeight(float scale, Font font);

// Text from x, y (its top left) at scale (whole scales stay sharp; 1.5 is fine for titles), in the theme's font.
void DrawText(float x, float y, std::string_view text, Colour colour, float scale = 1);

// The same in a given font.
void DrawTextInFont(float x, float y, std::string_view text, Colour colour, float scale, Font font);

// Text over a dark shadow, readable over anything. It draws the shadow whatever the theme's textShadows, which is
// for the widgets' own text.
void DrawShadowedText(float x, float y, std::string_view text, Colour colour, float scale = 1);

// Text with a faint halo of halo around it.
void DrawGlowingText(float x, float y, std::string_view text, Colour colour, Colour halo, float scale = 1);

// Text drawn exactly as written, never in the theme's capitals (units, typed text, descriptions).
void DrawTextAsWritten(float x, float y, std::string_view text, Colour colour, float scale = 1);

// While one lives, every widget draws and measures its text as written, whatever the theme's capitals: names from
// files in a list, a badge or a dialog under a theme of capital labels.
//
//     {
//         ui::AsWrittenScope asWritten;
//         ui::DrawBadge(x, y, gameName, theme.accent);
//     }
class AsWrittenScope {
public:
    AsWrittenScope();
    ~AsWrittenScope();
    AsWrittenScope(const AsWrittenScope &) = delete;
    AsWrittenScope &operator=(const AsWrittenScope &) = delete;
};

// Text slanted as italics, at scale 1.
void DrawSlantedText(float x, float y, std::string_view text, Colour colour);

// At most characters of text; longer text ends in "..".
[[nodiscard]] std::string ShortenText(const std::string &text, size_t characters);

// Text broken into lines of at most characters, at spaces or backslashes where it can be; "\n" always ends a line.
[[nodiscard]] std::vector<std::string> WrapText(const std::string &text, size_t characters);

// At most width units of text at scale; longer text ends in "..".
[[nodiscard]] std::string ShortenToWidth(std::string_view text, float width, float scale = 1);

// Text broken into lines at most width units wide at scale, as WrapText breaks it.
[[nodiscard]] std::vector<std::string> WrapToWidth(std::string_view text, float width, float scale = 1);

// The same two measured in font in place of the theme's, for text in another of the title's loaded fonts or sizes.
[[nodiscard]] std::string ShortenToWidth(std::string_view text, float width, float scale, Font font);
[[nodiscard]] std::vector<std::string> WrapToWidth(std::string_view text, float width, float scale, Font font);

// The same in the theme's font, or in font, without a heap allocation in a steady frame, for rows shortened every frame: text itself
// when it fits, else the shortened text written into storage, which keeps its room from call to call. The result is
// valid until storage changes.
[[nodiscard]] std::string_view ShortenToWidth(std::string_view text, float width, float scale, std::string &storage);
[[nodiscard]] std::string_view ShortenToWidth(std::string_view text, float width, float scale, Font font, std::string &storage);

// text with its small letters made capitals (ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic).
[[nodiscard]] std::string UpperCase(std::string text);

// The same written into storage, which keeps its room from call to call, so text put in capitals every frame allocates
// nothing once storage has grown. The result is storage's text.
[[nodiscard]] std::string_view UpperCase(std::string_view text, std::string &storage);

// A piece of text in a style of its own, for a line that mixes styles (a name in the accent inside dim text, a warning
// word in amber). It takes the theme's capitals as DrawText does.
struct TextRun {
    std::string text;
    Colour colour;
    float scale = 1;
    std::optional<Font> font;  // the theme's font when empty
};

// How wide runs draw one after another on one line.
[[nodiscard]] float MeasureRuns(std::span<const TextRun> runs);

// How tall a line of runs is: its tallest run's.
[[nodiscard]] float MeasureRunsHeight(std::span<const TextRun> runs);

// Draws runs one after another from x, y on one line, their bottoms on the line's bottom; returns the width drawn.
float DrawRuns(float x, float y, std::span<const TextRun> runs);

// Runs broken into lines at most width wide, at spaces where they can be (a word wider than the line gets one of its
// own); each line is runs again, split where the line breaks them.
[[nodiscard]] std::vector<std::vector<TextRun>> WrapRuns(std::span<const TextRun> runs, float width);

// --- Words

// The words the widgets draw by themselves (a dialog's YES, NO and OK, the keyboard's keys and hints, the tabs' and a
// screen's hints) are English unless the title gives a translator: called with each English word, it returns the word
// to draw, or the English one for words it does not know. A dialog's own confirm, cancel and ok labels and the title's
// own words (Translate) go through it too. Empty: English.
using Translator = std::function<std::string(std::string_view english)>;
void SetTranslator(Translator translator);

// english through the translator (english itself without one). The first 512 different words are asked once and kept
// until the translator changes, so their references stay good until then and drawing them allocates nothing; words
// past those (text that keeps changing) are asked each time and their reference holds for 64 more such words, so use
// it at once. Translate the widgets' and the screen's fixed words, not numbers or names.
[[nodiscard]] const std::string &Translate(std::string_view english);

// A translator from a section of an INI document, one "ENGLISH = word" line a word (UTF-8; keys compared without regard
// to case), copied out of the document:
//
//     xodk::runtime::files::ini::Document words;
//     if (xodk::runtime::files::ini::Document::LoadFile("D:\\words.ini", &words) == xodk::runtime::files::ini::Result::SUCCESS)
//         ui::SetTranslator(ui::MakeIniTranslator(words, "de"));
[[nodiscard]] Translator MakeIniTranslator(const runtime::files::ini::Document &document, std::string_view section);

// --- Transitions

// How a transition moves from its start to its end: steadily, easing in and out, or fast first and slowing down.
enum class Ease : uint8_t {
    LINEAR,
    SMOOTH,
    OUT,
};

// A value moving to a target over a time (a panel sliding in, a fade), for screens that animate a change; it costs
// nothing while it is not asked for. Kept by the title between frames.
struct Transition {
    float from = 0;
    float to = 0;
    float start = -1;  // GetTime when it started; below 0: at to
    float seconds = 0.25f;
    Ease ease = Ease::SMOOTH;
};

// Starts transition moving from where it is now to to, over seconds.
void StartTransition(Transition &transition, float to, float seconds = 0.25f, Ease ease = Ease::SMOOTH);

// Where transition is now (GetTime), and whether it has reached its target.
[[nodiscard]] float GetTransitionValue(const Transition &transition);
[[nodiscard]] bool IsTransitionDone(const Transition &transition);

// Text fitted to a width, the one way the widgets fit their labels: on one line at the largest scale from largest down
// to smallest (in whole steps) at which it fits; else at smallest, wrapped into at most maxLines lines, the last
// shortened with "..". The last 32 different fits are kept, so fitting the same text each frame costs nothing; the
// reference holds until 32 other texts have been fitted (copy it to keep it longer).
struct FittedText {
    float scale = 1;
    std::vector<std::string> lines;
};
[[nodiscard]] const FittedText &FitText(std::string_view text, float width, float largest = 1, float smallest = 1, int maxLines = 1);

// The largest whole scale from largest down to smallest at which text fits width on one line; 0 when it fits at none
// (FitText then wraps or shortens it). It allocates nothing: the widgets' labels check it first.
[[nodiscard]] float FitScale(std::string_view text, float width, float largest = 1, float smallest = 1);

// FitScale for a label in a box: the largest whole scale at which text fits width on one line and is at most height
// tall. A box too low for the text at smallest takes smallest, when the text fits width at it: a label is made no
// smaller for its box's height than smallest. 0 when the text fits width at none of them.
[[nodiscard]] float FitScaleInBox(std::string_view text, float width, float height, float largest = 1, float smallest = 1);

// Draws fitted text's lines from x, y (centred on centreX when given), a line every GetTextHeight(scale) + lineGap;
// returns the height drawn. MeasureFittedHeight gives it first.
float DrawFittedText(float x, float y, const FittedText &text, Colour colour, float lineGap = 2);
float DrawFittedTextCentred(float centreX, float y, const FittedText &text, Colour colour, float lineGap = 2);
[[nodiscard]] float MeasureFittedHeight(const FittedText &text, float lineGap = 2);

// The same in font in place of the theme's: text in another of the title's loaded fonts or sizes (a caption, a
// heading) is measured, wrapped and shortened by that font's widths, and drawn in it. Draw and measure a fitted text
// with the font it was fitted in.
//     const ui::FittedText &caption = ui::FitText(name, box.w, 1, 1, 2, captionFont);
//     ui::DrawFittedText(box.x, box.y, caption, theme.text, 2, captionFont);
[[nodiscard]] const FittedText &FitText(std::string_view text, float width, float largest, float smallest, int maxLines, Font font);
[[nodiscard]] float FitScale(std::string_view text, float width, float largest, float smallest, Font font);
float DrawFittedText(float x, float y, const FittedText &text, Colour colour, float lineGap, Font font);
float DrawFittedTextCentred(float centreX, float y, const FittedText &text, Colour colour, float lineGap, Font font);
[[nodiscard]] float MeasureFittedHeight(const FittedText &text, float lineGap, Font font);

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
    LEFT,        // the D-pad's directions as arrows
    RIGHT,
    UP,
    DOWN,
    LEFT_RIGHT,  // a pair of arrows (left and right move a value)
    UP_DOWN,
    PLAY,        // a player's transport controls, from here on
    PAUSE,
    STOP,
    PREVIOUS,    // to the track before: a bar and an arrow
    NEXT,
    REWIND,      // a pair of arrows
    FAST_FORWARD,
    REPEAT,      // a ring with an arrow head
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

// A grey pill with the D-pad's arrows on it (LEFT, RIGHT, UP, DOWN, LEFT_RIGHT, UP_DOWN), for a hint such as
// "<> TRAINER".
[[nodiscard]] ButtonGlyph ArrowGlyph(ButtonShape arrows);

// A grey pill with a transport control on it (PLAY to REPEAT), for a hint such as "[play] RESUME"; ShapeGlyph draws the
// same shapes on a round button.
[[nodiscard]] ButtonGlyph MediaGlyph(ButtonShape media);

// The glyph of a controller's button: A, B, X, Y, BLACK and WHITE round in their colours on the controller, the rest
// pills with their names (START, BACK, LT, RT).
[[nodiscard]] ButtonGlyph GamepadGlyph(input::gamepad::Button button);

// Draws glyph with its top left at x, y, size units tall (18 is the legend's size). Returns its width.
float DrawButtonGlyph(float x, float y, const ButtonGlyph &glyph, float size = 18);

// The shape alone (any but LETTER), centred at centreX, centreY and size across, in colour: for a title's own controls
// (a player's transport bar).
void DrawButtonShape(ButtonShape shape, float centreX, float centreY, float size, Colour colour);

// One hint: a button and what it does.
struct Hint {
    ButtonGlyph glyph;
    std::string label;
};

// Draws a hint at x, y; returns the x for the next one.
float DrawHint(float x, float y, const Hint &hint);

// Draws hints in a row from x, y; returns the x after the last.
float DrawHints(float x, float y, std::span<const Hint> hints);
float DrawHints(float x, float y, std::initializer_list<Hint> hints);

// How tall DrawHint and DrawHints draw: their glyphs' size, 18 units, or the text's height + 2 where that is more, so a
// pill holds its name in a font taller than the built-in ones. The labels are centred in it.
[[nodiscard]] float GetHintsHeight();

// How wide DrawHints draws hints.
[[nodiscard]] float MeasureHints(std::span<const Hint> hints);
[[nodiscard]] float MeasureHints(std::initializer_list<Hint> hints);

// --- Layout

// Rows down a rectangle, for a screen laid out from its area instead of coordinates: each Row is the next height units at
// the area's width, with gap below it. A row too tall for what is left is still given (past the area's bottom): check
// Rest() when the rows may not fit.
//
//     ui::Stack rows(panel.rect, 4);
//     ui::Rect title = rows.Row(ui::GetTextHeight(2));
//     rows.Space(8);
//     for (const Setting &setting : settings)
//         DrawSettingRow(rows.Row(36), setting);
class Stack {
public:
    explicit Stack(const Rect &area, float gap = 0);
    [[nodiscard]] Rect Row(float height);
    void Space(float height);
    // What is left below the rows given so far.
    [[nodiscard]] Rect Rest() const;

private:
    Rect area;
    float top;
    float gap;
};

// The area split into count columns of the same width, gap apart.
[[nodiscard]] std::vector<Rect> SplitColumns(const Rect &area, int count, float gap = 0);

// The same into columns (as many as it holds, all as wide), allocating nothing: for a split made every frame.
void SplitColumns(const Rect &area, std::span<Rect> columns, float gap = 0);

// The area split into columns as wide as their weights' shares of it ({1, 2}: a third and two thirds), gap apart.
[[nodiscard]] std::vector<Rect> SplitColumns(const Rect &area, std::span<const float> weights, float gap = 0);

// The same into columns (as many as weights), allocating nothing: for a split made every frame.
void SplitColumns(const Rect &area, std::span<const float> weights, float gap, std::span<Rect> columns);

// The top that centres something height tall in row (a switch, a selector or a line of text beside a label).
[[nodiscard]] float CentreIn(const Rect &row, float height);

// The rectangle with by units taken off each side.
[[nodiscard]] Rect Inset(const Rect &rect, float by);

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
void DrawPanelHeading(Panel &panel, std::string_view heading);

// A section's heading at the left with a rule fading out to its right ("FTP SERVER -----"), a note after the heading in
// the warning colour when given, and text at the right end when given ("CONSOLE FLASH ---- 1 KERNEL"); moves the cursor
// down.
void DrawPanelSection(Panel &panel, std::string_view heading, std::string_view note = {}, std::string_view right = {});

// A rule across the panel fading out to the right, between two parts of it; moves the cursor down.
void DrawPanelDivider(Panel &panel);

// The same three anywhere: at x, y across width.
void DrawHeading(float x, float y, float width, std::string_view heading);
void DrawSectionHeading(float x, float y, float width, std::string_view heading, std::string_view note = {}, std::string_view right = {});
void DrawDivider(float x, float y, float width);

// The rows a heading, a section heading and a divider take in the built-in fonts.
inline constexpr float HEADING_HEIGHT = 22;
inline constexpr float SECTION_HEIGHT = 14;
inline constexpr float DIVIDER_HEIGHT = 8;

// The rows a heading and a section heading take in the theme's font (its headingFont when set): HEADING_HEIGHT and
// SECTION_HEIGHT, or the text's height + 6 where that is more. DrawPanelHeading moves the cursor by the heading's row
// and 6 units, DrawPanelSection by the section's row.
[[nodiscard]] float GetHeadingHeight();
[[nodiscard]] float GetSectionHeight();

// --- Tabs

// What a row of tabs keeps between frames.
struct TabsState {
    float scroll = -1;  // the first tab shown when the tabs need more than their room
    int shown = -1;     // the tab selected when last drawn
    Transition slide;   // the new tab's contents sliding in (GetTabSlide), from the side of the tab before
};

// How far a tab's contents are moved while they slide in after the tab changed: draw them inside
// ui::OffsetScope(ui::GetTabSlide(tabs), 0) (and a ui::ClipScope of the panel); 0 once they are in place.
[[nodiscard]] float GetTabSlide(const TabsState &state);

// The height of the tabs' row, unless TabsOptions gives another or the theme's font is taller than 16 units, which
// makes the row the text's height + 6 (GetTabsPanelArea gives the panel under either).
inline constexpr float TAB_HEIGHT = 22;

// How DrawTabs draws its row; the defaults are folder tabs joined to the panel.
struct TabsOptions {
    bool detached = false;  // the row apart from the panel: every tab a whole rounded shape, the panel's edge closed all round
    float gap = 0;          // detached: the space between the row and the panel
    float height = 0;       // the row's height; 0: TAB_HEIGHT, or the text's height + 6 where that is more
};

// Tabs along the top of area as folder tabs, the panel under them filling the rest of area and joined to the selected
// tab (no edge between them), the selected tab's label in the theme's selectedTabText. The tabs start and end clear of
// the panel's rounded corners. Labels are never cut: when the tabs need more than the room, the row shows whole tabs
// only, moving a tab at a time to keep the selected one in view, with a pulsing arrow at each end that has tabs out of
// view. Returns the panel, to fill as DrawPanel's.
//
// With options.detached the tabs are separate shapes above a closed panel (pills, with a theme whose buttonRadius is
// half the row's height or more): each tab is a whole rounded rectangle of the row's height, the selected one in the
// lit glass and all at one height, the panel starts options.gap under the row and has its whole rounded edge. The row
// scrolls and the contents slide as they do joined. A theme's drawSurface gets each tab's whole rectangle
// (Surface::TAB) with the clip open down to the panel, so what it draws round a tab shows in the gap.
Panel DrawTabs(const Rect &area, const std::vector<std::string> &labels, int selected, TabsState &state, const TabsOptions &options = {});
// The same for a braced list of words ({"VIDEO", "AUDIO"}), which builds no vector each frame.
Panel DrawTabs(const Rect &area, std::initializer_list<std::string_view> labels, int selected, TabsState &state, const TabsOptions &options = {});

// The panel's rectangle under tabs drawn in area, without drawing anything (for a dialog over it).
[[nodiscard]] Rect GetTabsPanelArea(const Rect &area, const TabsOptions &options = {});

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

// The selection bar across row: a pulsing band fading to the right, a bright edge and a bobbing chevron left of it;
// neither moves with the theme's stillSelection, and the chevron is left out with its hideSelectionChevron.
void DrawSelectionBar(const Rect &row);

// The same, sliding to row from where state's bar last was: for rows outside a list (a fixed row above its scrolling
// rows) that share the list's state, so the bar slides between them and the list (pass the list -1 for selected
// meanwhile).
void DrawSelectionBar(const Rect &row, ListState &state);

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

// Row index's rectangle (it may lie outside the area: skip rows IsRowVisible says are not). While the rows do not all
// fit, it stops left of the scrollbar, as the selection bar does: draw a row across its width, not the area's.
[[nodiscard]] Rect ListRow(const ListView &list, int index);
[[nodiscard]] bool IsRowVisible(const ListView &list, int index);

// Ends the clip and draws a scrollbar at the area's right when the rows do not all fit.
void EndList(const ListView &list);

// A scrollbar in track for content contentHeight tall, visible of it shown, scrolled by scroll.
void DrawScrollbar(const Rect &track, float contentHeight, float visible, float scroll);

// A scroll view: any content (a page of text, a form, a grid) taller than its area, scrolled with the D-pad or the stick.
// What it keeps between frames: how far it is scrolled, and where it is going (it slides there).
struct ScrollState {
    float scroll = 0;
    float target = 0;
};

// The view while it is drawn: draw the content at content (the area's top left, its width less the scrollbar's while
// the content does not fit, contentHeight tall); BeginScroll has moved drawing (OffsetScope) and clipped it to the area.
struct ScrollView {
    Rect area;
    Rect content;
    graphics::canvas::Point offsetBefore;
    bool hadClip;
    graphics::canvas::ClipRect outerClip;
    float scroll;
};

//     ui::ScrollView view = ui::BeginScroll(panelArea, pageHeight, pageScroll);
//     DrawPage(view.content);                  // at its own coordinates, from view.content.y down
//     ui::EndScroll(view);
//     ...and on a press: ui::PressScroll(pageScroll, event.button);
ScrollView BeginScroll(const Rect &area, float contentHeight, ScrollState &state);

// Puts the offset and the clip back, and draws the scrollbar at the area's right while the content does not fit.
void EndScroll(const ScrollView &view);

// Moves where the view is going by units (down when positive); BeginScroll keeps it inside the content.
void ScrollBy(ScrollState &state, float units);

// Moves where the view is going just far enough that the content from top, height tall, is in view (visible: the
// area's height): a selected control in a long form.
void ScrollToShow(ScrollState &state, float top, float height, float visible);

// Scrolls by step for up and down (the D-pad and the left stick) and by a page for LT and RT; false for other buttons.
[[nodiscard]] bool PressScroll(ScrollState &state, input::gamepad::Button button, float step = 32, float page = 240);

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
    float labelScale = 1;       // larger (1.5) for the rows that matter most, drawn in the text colour (shadowed with textShadows);
                                // with the theme's treeLabelFont, any scale above 1 draws the label in that font at scale 1
    TreeIcon icon = TreeIcon::NONE;
    bool expandable = false;    // an arrow: open (pointing down) or closed (pointing right)
    bool open = false;
    bool highlighted = false;   // its icon in the accent (a folder that is special, as a deploy target)
    std::string detail;         // after the label (a space between them), dim
    std::string note;           // after the label, in the warning colour
    std::string info;           // at the right, dim (or in the accent when infoInAccent)
    bool infoInAccent = false;
};

// The height of a tree's rows, at the least: a tree whose tallest label (the font's height times its labelScale, or
// the height of the theme's treeLabelFont for a large label) and 4 units need more has rows that tall. The theme's
// treeRowHeight sets the rows' height in its place, for a denser tree: the rows are then that tall, or as tall as the
// tallest label where that is more.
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

// A lamp's size across, its rim included (14 units; its halo reaches further): to centre one in a row of the title's.
[[nodiscard]] float GetLampSize();

// The colour of text under a lamp: the lamp's.
[[nodiscard]] Colour GetLampTextColour(Lamp lamp);

// A lamp, a name and lines under them (a service's state); returns the y after them. The name starts 4 units under y
// with the lamp centred on its line, and the lines follow 6 units under it, a line every text height + 4, with 6 units
// under the last; the theme's statusLineGap and statusBlockGap set those spaces for a denser card.
struct StatusLine {
    std::string text;
    Colour colour;
};
float DrawStatus(float x, float y, float width, std::string_view name, Lamp lamp, std::span<const StatusLine> lines);
float DrawStatus(float x, float y, float width, std::string_view name, Lamp lamp, std::initializer_list<StatusLine> lines);

// A radio button with its label at x, y (its text's top): filled when on, ringed when highlighted (A chooses it),
// greyed when not usable; on in the accent, or in grey when accentWhenOn is false (an OFF choice). Returns the x after.
float DrawRadio(float x, float y, std::string_view label, bool on, bool highlighted, bool usable = true, bool accentWhenOn = true);

// The radio button's mark's size across (12 units), which is centred on its label's line: a radio button is as tall as
// the larger of the mark and the text, so in a row of the title's give DrawRadio the top that centres the text
// (CentreIn(row, GetTextHeight())). The highlighted one's ring reaches 3 units further.
[[nodiscard]] float GetRadioMarkSize();

// How DrawChoices draws its pills; a field left at 0 keeps the size it names.
struct ChoicesOptions {
    float height = 0;          // a pill's height; 0: the labels' text height + 10
    std::optional<Font> font;  // the labels' font; none: the theme's
    float gap = 0;             // the space between two pills; 0: 12
    bool hideBorder = false;   // the pills not chosen without their edge
    bool stillRing = false;    // the highlighted pill's ring and glow at full strength, without their pulse
};

// Choices as pills in a row at x, y (the row's top): the chosen one lit, the highlighted one ringed (-1: none). Returns
// the x after them. A pill starts 3 units below y, which is the room the highlighted one's ring takes around it; its
// label is centred in its height. A theme's drawSurface draws the pills in its place (Surface::CHOICE).
float DrawChoices(float x, float y, const std::vector<std::string> &labels, int chosen, int highlighted, const ChoicesOptions &options = {});
float DrawChoices(float x, float y, std::initializer_list<std::string_view> labels, int chosen, int highlighted, const ChoicesOptions &options = {});

// The height a row of choices takes from the y DrawChoices is given: a pill and the ring's room above and below it
// (the text height + 16 by default), to reserve the row in a layout.
[[nodiscard]] float GetChoicesHeight(const ChoicesOptions &options = {});

// How a box button looks.
struct BoxButtonOptions {
    float textScale = 0;   // the label's largest scale; 0: the theme's buttonTextScale (2 unless set)
    bool shine = false;    // when lit: a sweeping shine and a chevron before the label (a large menu button)
    bool chevron = false;  // the chevron before the label lit or not (a play button), not only with shine
    ButtonShape symbol = ButtonShape::LETTER;  // a shape before the label in its colour (PLAY, PAUSE, an arrow); LETTER: none
};

// A button in a box: lit and pulsing while highlighted, else an edge in the accent. The label always fits: drawn
// smaller than its scale when the button is too narrow or too low for it (it keeps 3 units clear above and below),
// down to scale 1, then shortened.
void DrawBoxButton(const Rect &button, std::string_view label, bool lit, const BoxButtonOptions &options = {});

// The width a box button height tall takes for label at the largest scale its height allows: the label, the room each
// side of it and the room of its chevron or symbol. For a button as wide as its label rather than its column.
[[nodiscard]] float MeasureBoxButton(std::string_view label, float height, const BoxButtonOptions &options = {});

// A progress bar or a meter: fraction (0 to 1) of it filled in the accent, or in the warning colour.
void DrawProgressBar(const Rect &bar, float fraction, bool warning = false);

// A progress bar for work of unknown length: a band sweeping across the empty bar on the frame's time (GetTime), as a
// WAIT dialog's sweep draws it. It needs no state.
void DrawSweepBar(const Rect &bar);

// A badge: text on a small rounded plate in colour (DEFAULT, ACTIVE, NEW), its top left at x, y; returns its width.
float DrawBadge(float x, float y, std::string_view text, Colour colour);

// How wide DrawBadge draws text (to place a badge by its right end), and how tall it draws (the text's height + 6: to
// centre it in a row).
[[nodiscard]] float MeasureBadge(std::string_view text);
[[nodiscard]] float GetBadgeHeight();

// A check box with its label at x, y (its text's top): ticked when checked, ringed when highlighted, greyed when not
// usable; the label in labelColour when given (a warning in amber). Returns the x after it.
float DrawCheckBox(float x, float y, std::string_view label, bool checked, bool highlighted, bool usable = true,
                   std::optional<Colour> labelColour = std::nullopt);

// The side of the check box's mark (12 units), which is centred on its label's line as a radio button's is
// (GetRadioMarkSize). The highlighted one's ring reaches 3 units further.
[[nodiscard]] float GetCheckBoxMarkSize();

// An on and off switch at x, y (its top): a pill with a knob, at the right in the accent when on, at the left in grey
// when off; ringed when highlighted, greyed when not usable. Returns its width.
float DrawSwitch(float x, float y, bool on, bool highlighted = false, bool usable = true);

// How wide and tall DrawSwitch draws (to centre it on a row or place it by its right end).
[[nodiscard]] float MeasureSwitch();
[[nodiscard]] float GetSwitchHeight();

// A slider across track (its rectangle; about 12 units tall reads well): a groove filled in the accent up to fraction
// (0 to 1) and a knob there, as tall as the track; the knob ringed when highlighted, all greyed when not usable.
void DrawSlider(const Rect &track, float fraction, bool highlighted = false, bool usable = true);

// A value between arrows, as "< 2 OF 8 >": text on a badge at x, y (its top), each arrow lit while there is a value that
// way (previous, next) and dim at the end. The badge in colour when given (a warning in amber), its lit arrows a lighter
// shade of it; in the accent otherwise. Returns its width.
float DrawSelector(float x, float y, std::string_view text, bool previous, bool next, std::optional<Colour> colour = std::nullopt);

// How wide DrawSelector draws text (to place it by its right end), and how tall it draws (to centre it on a row).
[[nodiscard]] float MeasureSelector(std::string_view text);
[[nodiscard]] float GetSelectorHeight();

// How DrawSelector draws.
struct SelectorOptions {
    std::optional<Colour> colour;  // the plate, the value and the lit arrows in this colour (a warning in amber); none: the theme's
    float height = 0;              // the plate's height; 0: the text's height + 6
    bool highlighted = false;      // it has the focus: a theme's drawSurface gets its plate as LIT (the theme's own look is the same)
};

// DrawSelector with options. The value's plate is the theme's: a faint accent with an accent edge, or selectorFill
// without an edge, the value in selectorText and the arrows in selectorArrows where those are set; a theme's
// drawSurface draws the plate in its place (Surface::SELECTOR), and the value and the arrows are drawn over it.
float DrawSelector(float x, float y, std::string_view text, bool previous, bool next, const SelectorOptions &options);
[[nodiscard]] float GetSelectorHeight(const SelectorOptions &options);

// Text centred on centreX, its top at y (a list's "NO FILES", a title).
void DrawCentredText(float centreX, float y, std::string_view text, Colour colour, float scale = 1);

// A warning sign: a triangle in colour with a "!" sized to it in any font, width wide, its top at x, y.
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

// Directional focus for a screen of controls that are not in one list (a grid, a form with buttons side by side): the
// title keeps each focusable control's rectangle (as last drawn) and the focused one's index.

// The target focused moves to in direction, by where they lie on screen; focused when none lies that way. Up and down
// go to the nearest row that way, never past it, and there to the control most in line (spans overlapping, then the
// nearest centre); left and right go to the nearest control in the same row, and only when the row has none to the
// nearest that way.
[[nodiscard]] int FindFocus(std::span<const Rect> targets, int focused, Direction direction);

// The focus after button: the D-pad and the left stick move it (FindFocus); other buttons leave it.
[[nodiscard]] int PressFocus(std::span<const Rect> targets, int focused, input::gamepad::Button button);

// A ring around the focused control, pulsing in the accent (as a highlighted switch's).
void DrawFocusRing(const Rect &rect, float radius = 6);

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
// one lit with a shine; labels at the theme's menuTextScale, smaller where a button is too narrow for one, in the
// theme's menuFont where set (else its buttonFont, else its font).
void DrawMenu(const Rect &area, const std::vector<std::string> &items, const MenuState &menu, float buttonHeight = 46);
void DrawMenu(const Rect &area, std::initializer_list<std::string_view> items, const MenuState &menu, float buttonHeight = 46);

// Plays the launch animation before another title starts: the screen flashes, text ("STARTING ...") shows and fades to
// black over about seconds, leaving it on black as the last frame the next title starts from. behind draws the screen
// it starts from (empty: the background). Call xodk::title::LaunchTitle after it.
void PlayLaunch(const std::string &text, const DrawBehind &behind = {}, float seconds = 0.7f);

// The same with detail under the text, smaller and dim, standing with it to the end ("THE SETTINGS COULD NOT BE SAVED";
// "\n" starts a new line).
void PlayLaunch(const std::string &text, const std::string &detail, const DrawBehind &behind = {}, float seconds = 0.7f);

// --- Dialogs

enum class DialogKind : uint8_t {
    QUESTION,  // the confirm and cancel hints (A and B), in the warning colour
    NOTICE,    // the ok hint (A) only, in the accent
    WAIT,      // no hints: body in large dim text until the title ends it, in the accent
    WARNING,   // a destructive question: the error colour and a warning sign
};

// A dialog's answer.
enum class DialogAnswer : uint8_t {
    NONE,     // not answered (yet)
    CONFIRM,  // A: yes, or ok
    CANCEL,   // B: no, or closed
    ALTERNATIVE,  // X or Y: the third answer of a QUESTION or WARNING that has one (Dialog::alternative)
};

// A dialog. The box grows to what it holds: a title too wide for the box is drawn smaller, down to scale 1, then over
// several lines; the detail and the alert wrap; nothing is cut. "\n" in them starts a new line. The title and a wait's
// body are in the theme's dialogTitleFont where set. A WAIT shows its
// title, detail, alert and body like the others, with a progress bar or a sweep under them instead of hints.
struct Dialog {
    DialogKind kind = DialogKind::QUESTION;
    std::string title;     // large
    std::string detail;    // small and dim, wrapped
    std::vector<TextRun> detailRuns;  // drawn instead of detail when given: words in styles of their own, wrapped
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
    std::vector<input::gamepad::Button> closeButtons;  // NOTICE: more buttons that close it as A does (START, say)
    float appear = 1;        // how far it has come in (0 to 1): the veil darkens and the box rises into place; Ask,
                             // Notify and Wait bring it in by themselves
    std::string alternative;  // QUESTION and WARNING: the label of a third answer ("DON'T SAVE"), ALTERNATIVE; empty: none
    input::gamepad::Button alternativeButton = input::gamepad::Button::X;  // the button that gives it: X or Y
};

// A dialog box centred in area, which is dimmed under it.
void DrawDialog(const Rect &area, const Dialog &dialog);

// The answer a button press gives dialog: A confirms (a QUESTION or WARNING only while canConfirm), B cancels, and
// alternativeButton gives ALTERNATIVE on a QUESTION or WARNING with an alternative; on a
// NOTICE A and its closeButtons close it, and B too while closeWithB; a WAIT takes B only while cancellable.
[[nodiscard]] DialogAnswer PressDialog(const Dialog &dialog, input::gamepad::Button button);

// The hints dialog shows for its answers, for a title with its own dialog loop that draws them in its legend (as Ask,
// Notify and Wait do at dialog.legend).
[[nodiscard]] std::vector<Hint> GetDialogHints(const Dialog &dialog);
// The same into hints, reusing the hints there and their strings: for a legend drawn every frame.
void GetDialogHints(const Dialog &dialog, std::vector<Hint> &hints);


// Shows dialog until it is answered (or its time runs out) and returns whether it was confirmed. It stands over area
// (a tab's panel, say; the whole screen when not given). Owns the frames meanwhile: BeginFrame, behind, the dialog,
// EndFrame. Needs Open.
[[nodiscard]] bool Ask(const Dialog &dialog, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// The same, returning the answer itself, for a dialog with a third answer (Dialog::alternative): CONFIRM, CANCEL or
// ALTERNATIVE. Ask returns false for ALTERNATIVE as for CANCEL.
[[nodiscard]] DialogAnswer AskForAnswer(const Dialog &dialog, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// The same for a NOTICE: returns once it is closed (or its time runs out).
void Notify(const Dialog &dialog, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// Shows a WAIT dialog until step returns true (Wait returns true), or until B cancels it when it is cancellable (Wait
// returns false). step runs once a frame on this thread and may change the dialog (its progress, its body); long work
// runs on a thread of the title's, with step asking whether it is done.
bool Wait(Dialog dialog, const std::function<bool(Dialog &)> &step, const DrawBehind &behind = {}, std::optional<Rect> area = std::nullopt);

// --- Text boxes

// What a text box holds: its text (UTF-8), the caret (a byte offset into it, always at a character's start), and the most
// characters it takes (0: no limit).
struct TextBoxState {
    std::string text;
    size_t caret = 0;
    size_t maximumLength = 0;
};

// A text box: its text (stars for a password), the caret blinking while focused, placeholder in dim text while empty.
// The text scrolls to keep the caret in view.
void DrawTextBox(const Rect &box, const TextBoxState &state, bool focused, std::string_view placeholder = {}, bool password = false);

// --- Forms

// A form: a screen of settings described once as fields, drawn and answered by the widgets, with the values kept by the
// title (each field points at its own). One row a field: its label in the left third, its control in the rest; a
// BUTTON is as wide as its label needs (MeasureBoxButton), the control's column at most.
enum class FieldKind : uint8_t {
    SWITCH,  // on and off: left off, right on, A turns it over
    CHOICE,  // one of choices between arrows: left and right step, A takes the next (round)
    SLIDER,  // minimum to maximum on a slider, its value beside it: left and right step
    TEXT,    // text in a box: A asks the title to type into it (ACTIVATED)
    BUTTON,  // a box button with the label: A presses it (ACTIVATED)
};

struct Field {
    FieldKind kind = FieldKind::SWITCH;
    std::string label;
    bool *on = nullptr;                  // SWITCH: the title's value
    int *value = nullptr;                // CHOICE: the index of the one chosen; SLIDER: from minimum to maximum
    std::vector<std::string> choices;    // CHOICE
    int minimum = 0;                     // SLIDER
    int maximum = 10;
    int shownStep = 1;                   // SLIDER: the value shown is value times this, then suffix (8: "80%")
    std::string suffix;
    const TextBoxState *text = nullptr;  // TEXT: what the box shows
    bool usable = true;                  // false: greyed, and the selection passes it by
};

// What a form keeps between frames: the selected field and its list's scroll.
struct FormState {
    int selected = 0;
    ListState list;
};

enum class FormResult : uint8_t {
    NONE,        // the press did nothing in the form
    CHANGED,     // a switch, choice or slider changed the title's value
    ACTIVATED,   // A on a TEXT or BUTTON field
    PAST_START,  // up on the first field: the title moves on to what is above the form
    PAST_END,    // down on the last field: to what is below it (buttons, say)
};

struct FormPress {
    FormResult result = FormResult::NONE;
    int field = -1;  // the field the press was on
};

// How DrawForm draws its rows.
struct FormOptions {
    float selectorHeight = 0;   // a CHOICE's selector this tall; 0: the text's height + 6
    bool controlRings = false;  // the selected row's switch or slider ringed as well as its row lit
    std::optional<float> labelIndent;  // how far in from a row's left its label starts; none: 28, clear of the selection
                                       // bar's chevron, or 12 where the theme's hideSelectionChevron leaves it out
    float labelShare = 0;       // the label column's share of a row's width, the control's column taking the rest
                                // (0.5: halves); 0: a third
};

// Draws fields as rows in area, scrolling when they do not fit; the selected one under the selection bar unless
// selection is false (the focus is elsewhere on the screen). The selection bar is the selected row's one highlight:
// its switch or slider is drawn without the pulsing ring of its own unless options.controlRings is set.
void DrawForm(const Rect &area, std::span<const Field> fields, FormState &state, float rowHeight = 36, bool selection = true,
              const FormOptions &options = {});

// What button does in the form: up and down move between the usable fields, left, right and A change the selected one.
[[nodiscard]] FormPress PressForm(std::span<const Field> fields, FormState &state, input::gamepad::Button button);

// --- The on-screen keyboard

// The keyboard's layouts, the same as SDL's on-screen keyboard's (sdk/docs/sdl3.md).
enum class KeyboardLayout : uint8_t {
    TEXT,    // letters and digits, punctuation with shift
    EMAIL,   // @ . _ - beside the letters, ".com" (e-mail addresses and user names)
    URL,     // : / . - beside the letters, "https://" and ".com"
    NUMBER,  // a keypad of digits
    IPV4,    // a keypad of digits with a dot
    ACCENTS, // TEXT's page of accented letters, Latin-1 and Central European (its page key shows it with a loaded font)
    LATIN1_ACCENTS,  // the same with Latin-1's only (its page key shows it with the built-in fonts, which have no others)
    ALPHANUMERIC,    // letters and digits only: no punctuation and no space, on the keys or on X
};

// The keyboard's layout, its selected key and its shift.
struct KeyboardState {
    KeyboardLayout layout = KeyboardLayout::TEXT;
    int row = 0;
    int column = 0;
    bool shifted = false;
    // The word on the enter key and in START's hint in place of ENTER ("SEND", "SIGN IN"), through the translator;
    // null for ENTER. It must stay valid while the keyboard is used. The key keeps its width: the word is drawn at
    // twice the size where it fits the key, else at the font's own size, and shortened past that.
    const char *enterLabel = nullptr;
    // B cancels, as BACK does, in place of deleting: for a short entry on a keypad, where a player expects B to leave.
    // Deleting is then the DEL key's, and the hints show B CANCEL in place of B DELETE and BACK CANCEL.
    bool cancelWithB = false;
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
// enters, BACK cancels, the triggers move the caret. With the keyboard's cancelWithB, B cancels and deletes nothing.
KeyboardResult PressKeyboard(KeyboardState &keyboard, TextBoxState &box, input::gamepad::Button button);

// Where the keyboard goes: centred in within with its top at y, as wide as its layout needs (620 units for letters, 280
// for a keypad) but never wider than within, and as tall as its keys (and hints, with hints) are.
[[nodiscard]] Rect PlaceKeyboard(const KeyboardState &keyboard, const Rect &within, float y, bool hints = true);

// Draws the keyboard in area (as PlaceKeyboard gives it): its keys, the selected one lit, and with hints its hints under
// them. A title whose legend shows the keyboard's hints (GetKeyboardHints) passes false to both.
void DrawKeyboard(const Rect &area, const KeyboardState &keyboard, bool hints = true);

// The hints the keyboard draws under its keys, for a legend elsewhere.
[[nodiscard]] std::vector<Hint> GetKeyboardHints(const KeyboardState &keyboard);
// The same into hints, reusing the hints there and their strings: for a legend drawn every frame.
void GetKeyboardHints(const KeyboardState &keyboard, std::vector<Hint> &hints);

// --- Toasts

// A one-line message that shows for a few seconds and fades.
struct Toast {
    std::string text;
    float shownAt = -1;
    float seconds = 3;
};

// Shows text for seconds from now (replacing what the toast showed).
void ShowToast(Toast &toast, const std::string &text, float seconds = 3);

// How DrawToast draws its plate and its text; every field at its default keeps the plain toast.
struct ToastOptions {
    std::optional<Colour> fillTop;     // the plate's colour at its top; none: the theme's plateTop
    std::optional<Colour> fillBottom;  // at its bottom; none: fillTop when that is set, else the theme's plateBottom (plateTop when flat)
    std::optional<Colour> edge;        // the plate's edge; none: the theme's accentLight at 0.8
    float edgeWidth = 0;               // the edge's width; 0: 1
    std::optional<Colour> text;        // the text's colour; none: the theme's
    std::optional<Font> font;          // the text's font; none: the theme's
    float textScale = 1;               // the text's scale
    float height = 0;                  // the plate's height; 0: the text's height + 16
    float sidePadding = 0;             // the room each side of the text; 0: 16
    float cornerRadius = -1;           // the plate's corner radius; negative: half its height (a pill)
    float fadeInSeconds = -1;          // the time the toast takes to appear; negative: 0.25
    float fadeOutSeconds = -1;         // the time it takes to go, at the end of its seconds; negative: 0.25
    bool hideGlow = false;             // without the glow round the plate
};

// Draws the toast centred on centreX with its top at y, while it shows; nothing once it is over. The text is centred
// in the plate's height.
void DrawToast(const Toast &toast, float centreX, float y, const ToastOptions &options = {});

// The plate's height, to place a toast in a layout.
[[nodiscard]] float GetToastHeight(const ToastOptions &options = {});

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
