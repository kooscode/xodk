# Menus, tools and dashboards: XODK's widgets

XODK has its own widgets for screens that are not the scene: title menus, options, pause screens, save slots, tools, and
dashboards. XODK Dash is built with them. They draw on the **canvas**, a 2D layer straight on the GPU, and read the
controllers as **gamepad button events**, so a title that uses them needs neither SDL nor OpenGL.

| Layer | Header | What it is |
|---|---|---|
| canvas | `<xodk/graphics/canvas.hpp>`, namespace `xodk::graphics::canvas` | triangles, rectangles, lines, textures, text in the Modern DOS 8 x 8 and 8 x 16 fonts, a clip rectangle, a logical size stretched over 480i, 480p or 720p |
| gamepad events | `<xodk/input/gamepad.hpp>`, namespace `xodk::input::gamepad` | each press and release of any controller's buttons, oldest first |
| widgets | `<xodk/ui/ui.hpp>`, namespace `xodk::ui` | a theme, shapes and text, buttons and hints, panels, tabs, lists, trees, controls, dialogs, text boxes, the on-screen keyboard and toasts |

All three are in `<xodk.hpp>`; the C API is `<xodk/graphics/canvas.h>`, `<xodk/input/gamepad.h>` and `<xodk/ui/ui.h>`
(all in `<xodk.h>`). The sample [`samples/ui/ui_gallery`](../samples/ui/ui_gallery/) shows every widget;
`tools/xodk_dash/screen.cpp` is a whole dashboard built with them.

**Which to use:** a tool, a dashboard, a launcher or a 2D title made of menus opens the widgets on their own
(`ui::Open`). A title drawn with OpenGL or SDL's renderer opens them over its frame (`ui::OpenOverlay`, "Over an OpenGL
or SDL frame" below) for its menus, options, pause screen and HUD. Either way it uses the widgets rather than drawing
its own: they are made a title's own by the theme ("The theme" below), and the samples give a start screen, an options
screen, a save manager, a file browser and more to start from.

**Building a screen that holds up:** pick `ui::Open` or `ui::OpenOverlay`, start from the closest sample, make the
look with the theme only, lay out from areas (`ui::Stack`, `ui::SplitColumns`, `ui::CentreIn`), fit every label with
`ui::FitText`, use the widget made for the job (forms for settings, lists, focus for grids, scroll views for long
pages), name every button in a hints row, and screenshot each screen at 480p and 720p with `samples/ui/ui_stress`'s
hard cases in mind. The agents' page [`agents/ui.md`](../agents/ui.md) has the whole list.

## A tool in ten lines

```cpp
#include <xodk.hpp>

namespace ui = xodk::ui;

int main()
{
    if (!ui::Open())                     // the screen, the theme and the controllers
        return 1;
    ui::Dialog question;
    question.title = "REPAIR DAMAGED FILES?";
    question.detail = "3 FILES";
    question.timeout = 10;                // no answer in 10 s: NO, the safe answer
    if (ui::Ask(question))
        ui::Notify(ui::Dialog{.title = "DONE"});
    xodk::title::LaunchDashboard(xodk::title::DashboardPage::MAIN);  // stops the controllers by itself
}
```

`ui::Ask`, `ui::Notify` and `ui::Wait` own the frames while their dialog is up: a tool that is only questions, notices
and waits needs no loop of its own.

A tool that also prints what it does uses a `ui::Screen`: a heading, printed lines that scroll, and the same dialogs
over it:

```cpp
ui::Screen screen("DISK CHECK");
screen.Print("CHECKING DRIVE %c", 'E');
if (screen.Ask(ui::Dialog{.title = "FIX 3 DAMAGED FILES?"}))
    screen.Wait(ui::Dialog{.title = "FIXING", .sweep = true}, [](ui::Dialog &) { return fixer.IsDone(); });
int choice = screen.Choose("WHAT NEXT?", {"CHECK AGAIN", "RESTART"});   // -1 when B cancels
```

`screen.WaitForButton({gamepad::Button::A, gamepad::Button::BACK})` shows the screen until one of those buttons is
pressed and returns it; `screen.SetTextAsWritten(true)` draws its lines as printed under a capitals theme.

## A screen with its own loop

```cpp
#include <xodk.hpp>

namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;

int main()
{
    if (!ui::Open())                         // 1280 x 720 when offered, else 640 x 480; 854 or 640 x 480 units
        return 1;
    ui::TabsState tabs;
    int tab = 0;
    for (bool running = true; running;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed && event.button == gamepad::Button::RIGHT_TRIGGER)
                tab = (tab + 1) % 3;
            if (event.pressed && event.button == gamepad::Button::BACK)
                running = false;
        }
        ui::BeginFrame();                        // the frame's time and the theme's background
        ui::Rect screen = ui::GetScreenArea();
        ui::Panel panel = ui::DrawTabs(ui::Rect{20, 20, screen.w - 40, 400}, {"GAME", "VIDEO", "AUDIO"}, tab, tabs);
        ui::DrawPanelSection(panel, "VOLUME");
        ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 8}, 0.6f);
        ui::DrawHints(20, screen.h - 32, {{ui::PillGlyph("LT RT"), "TABS"}, {ui::GamepadGlyph(gamepad::Button::BACK), "QUIT"}});
        ui::EndFrame();                          // the theme's overlay; shown at the next vertical blank
    }
    ui::Close();
    return 0;
}
```

The order every frame: take the events, `ui::BeginFrame()`, draw back to front, `ui::EndFrame()`. EndFrame waits for the
vertical blank, so the loop runs at the TV's rate (60 Hz) without a timer. `ui::GetScreenArea()` is the whole screen in
logical units (854 or 640 wide, 480 tall): lay out from it, never from the output's size.

## The video mode

`ui::Open()` and `canvas::Open()` take 1280 x 720 when the console offers it, else 640 x 480. A title that wants
another choice (a dashboard with a video settings page) names the modes it prefers, in order; the first one the console
offers is set, and when none is, the default choice applies:

```cpp
namespace canvas = xodk::graphics::canvas;

ui::Open(theme, true, {.preferredModes = {canvas::OutputMode::MODE_480P, canvas::OutputMode::MODE_720P}});
// the canvas alone: canvas::Open(canvas::OpenSettings{.preferredModes = {canvas::OutputMode::MODE_480P}});
```

| Mode | Output | The console offers it | `ui::GetScreenArea()` | The canvas's logical size until `SetLogicalSize` |
|---|---|---|---|---|
| `MODE_720P` | 1280 x 720, progressive | high definition AV pack, 720p on in the console's settings | 854 x 480 | 1280 x 720 |
| `MODE_480P` | 640 x 480, progressive | high definition AV pack on an NTSC console with 480p on; the VGA pack | 640 x 480; 854 x 480 with widescreen on | 640 x 480 |
| `MODE_480I` | 640 x 480, interlaced | every other AV pack, and the high definition one with 480p off | 640 x 480; 854 x 480 with widescreen on | 640 x 480 |

- A console offers its 640 x 480 mode either progressive or interlaced, never both: the AV pack and the console's
  settings decide, so a list names both to mean "480 lines". `video::NextMode` lists what the console offers, and
  after opening `video::GetMode()` and `video::IsProgressive(video::GetMode())` tell what was set.
- The console's widescreen setting changes no mode. With it on, the TV stretches the 640 x 480 picture to 16:9, so the
  widgets lay out 854 x 480 units squeezed into the 640 pixels and come out with the right shapes. The canvas alone
  keeps the mode's size as its logical size; a title drawing with it does the same with `canvas::SetLogicalSize(854, 480)`
  when `video::GetEncoderSettings()` has `video::ENCODER_WIDESCREEN`.
- To change the mode while the title runs: `ui::Close()` (or `canvas::Close()`), then open again with the new list.
  Fonts and textures made on the canvas are freed by the close; load them again.

## Overscan

A TV may cut off the picture's edges. `canvas::SetOutputInsets(left, top, right, bottom)` keeps everything the canvas
and the widgets draw inside the output minus those pixels at each edge; the rest of the output is black:

```cpp
ui::Open(theme);
if (!canvas::SetOutputInsets(40, 30, 40, 30))    // output pixels: of 1280 x 720 at 720p, of 640 x 480 at 480 lines
    ...                                          // refused: negative, or no area left
```

- The logical size does not change (`ui::GetScreenArea()` is still 854 or 640 x 480 units), so a layout needs no
  change: a unit is just fewer pixels. Clip rectangles, the offset and scroll views follow.
- It can change from frame to frame, so a settings page adjusts it while it shows: call it before the frame's first
  draw (before `ui::BeginFrame`). `canvas::GetOutputInsets()` reads it back; `ui::Open` starts with none.
- The built-in fonts are drawn again at the new size of a unit. A loaded font keeps the pixels it was loaded at and
  is scaled, slightly softer: set the insets before loading fonts, or load them again once the user has chosen.
- The insets are in the pixels of the mode that is set: scale them when the mode changes (40 pixels at 720p are 20 at
  640 x 480).
- The black outside costs one draw of 16 vertices a frame. In an overlay (`ui::OpenOverlay`) the widgets keep inside
  the insets and the outside is the title's own frame.

## Over an OpenGL or SDL frame

A title drawn with OpenGL or SDL's renderer opens the widgets over its own frames, once its window is up:

```cpp
ui::OpenOverlay(theme);                      // after SDL_GL_CreateContext or SDL_CreateRenderer
for (;;) {
    // the title's input (SDL's gamepads) and its scene, as before
    SDL_FlushRenderer(renderer);             // SDL's renderer only: its queued draws go first
    ui::BeginFrame();                        // no background over the scene
    ui::DrawHints(24, 448, {{ui::GamepadGlyph(Button::A), "PLAY"}});
    ui::EndFrame();                          // ends the widgets' drawing, without waiting
    SDL_GL_SwapWindow(window);               // or SDL_RenderPresent: the title's swap shows both
}
```

- SDL's renderer keeps its draws until `SDL_RenderPresent`, so a title drawing with it calls `SDL_FlushRenderer` before
  `ui::BeginFrame`; without it the scene (its clear first) is drawn over the widgets. OpenGL needs nothing.
- Over a multisampled OpenGL window, the first widget drawn in a frame has OpenGL put its samples into the back buffer
  (its swap does not do it again), so draw the widgets after the whole scene.
- The widgets draw into the same back buffer after the scene, with their own GPU state: the title's OpenGL or SDL
  state is sent again by itself at its next draw. A widget drawn inside a framebuffer object pass is not in it: the
  widgets always go on the screen (`gl_transitions` keeps its list on screen while the scenes change under it).
- The title keeps its input: the gamepad events (`input::gamepad`) are not started, so it reads SDL's gamepads and
  passes what changed to the widgets' state (`ListState`, `MenuState`), as it would for its own drawing.
- `ui::Ask`, `ui::Notify`, `ui::Wait` and `ui::Screen` run frames of their own, so they are not for an overlay: draw a
  `ui::Dialog` with `ui::DrawDialog` in the title's frame instead.
- The same logical size as `ui::Open`: 854 x 480 over a 720p window or a 480-line one with the console set to
  widescreen, else 640 x 480.
- `samples/graphics_opengl/gl_transitions` draws its list, its length and its buttons this way.

## How the widgets work

- **Immediate:** each frame the title draws what it shows from its own state (which tab, which row, what is on). The
  widgets keep no list of what is on screen. What they animate (a scrolling row of tabs, a scrolling list) they keep in small
  state structures the title owns and passes in: `ui::TabsState`, `ui::ListState`. Keep one per widget, alive between
  frames (a member, not a local of the frame's function).
- **Input is the title's:** the widgets draw; the title reads `gamepad::NextButtonEvent` and changes its state. Draw the
  selection a widget is told about (`selected`, `highlighted`, `lit`).
- **Coordinates** are the logical size's units (854 x 480 above). 854 x 480 is 16:9 at 720p and is squeezed into 640 x 480
  at 480p for a TV set to widescreen; on a 4:3 one the widgets lay out 640 x 480. Text is 8 units a character; keep text at whole scales (1, 2, 3) where it
  must be sharp, 1.5 is fine for titles.
- **Capitals:** with the theme's `capitals` on, every widget draws its text in capitals; text that must stay as written
  (units such as "MB/s", typed text, descriptions) goes through `ui::DrawTextAsWritten`, and every widget drawn while a
  `ui::AsWrittenScope` lives (a badge or a list row with a name from a file) draws its text as written. With it off,
  text is drawn as given.
- **Time:** `ui::BeginFrame()` takes the time the widgets pulse and slide with; `ui::GetTime()` and
  `ui::GetFrameSeconds()` give it to the title's own animations.

## The theme

Every widget draws with the current `ui::Theme`: one accent in five shades (`accent`, `accentLight`, `accentPale`,
`accentDark`, `accentDeep`), text colours, a warning (amber) and an error (red) colour, the glass of panels and the plates
of unlit buttons, corner radii, how strong glows are, and the font. `ui::PlainTheme()` is blue-grey glass with a blue
accent and the default. A title makes its look by changing the theme, never the widgets:

```cpp
ui::Theme theme = ui::PlainTheme();
theme.accent = ui::MakeColour(0xE0702F);        // orange
theme.accentLight = ui::MakeColour(0xF5B27A);
theme.accentPale = ui::MakeColour(0xFFF0E4);
theme.accentDark = ui::MakeColour(0x7A3510);
theme.accentDeep = ui::MakeColour(0x2A1005);
theme.font = ui::Font::MODERN_DOS_8X16;         // taller letters
ui::SetTheme(theme);
```

The theme also holds the screen around the widgets:

| Field | Does |
|---|---|
| `background` | what `BeginFrame` draws first: `NONE` (the title draws its own), `GRADIENT` (`backgroundTop` to `backgroundBottom`), `GRID` (the gradient, a perspective grid in the accent and rising sparks), `PICTURE` (`backgroundPicture`, a canvas texture, over the whole screen) |
| `scanlines`, `darkSides` | what `EndFrame` draws over everything: a dark line every third row, the screen's edges shaded |
| `capitals` | every widget's text in capitals (labels, names, dialogs); typed text stays as typed |
| `dialogTitleScale`, `menuTextScale` | the largest size of a dialog's title and wait body, and of a menu's labels; 0 (the default) picks 2 and 3 at 720p, 1.5 and 2 at 480p, so a screen needs no per-mode sizes |
| `tabText`, `selectedTabText` | the tabs' labels: grey for the tabs not selected, white for the selected one, unless set |
| `drawSurface`, `drawSurfaceContext` | a function of the title's that draws the widgets' surfaces in place of the theme's glass, plates, edges and glows: panels, dialogs, box buttons (a menu's items), tabs, lists' selection bars, the keyboard's keys and choices' pills, each `NORMAL` or `LIT` (a pill also with the focus). It gets the rectangle, the corner radius, the kind and the state, draws with the canvas and `ui`'s drawing functions (animated from `ui::GetTime`), and returns true; false leaves that surface to the theme. The widget draws its label over it |
| `ownButtonFont`, `buttonFont`, `ownHeadingFont`, `headingFont` | another font for box buttons' labels and for headings than `font`; a wider letter spacing is a bitmap font loaded with a larger gap |
| `ownMenuFont`, `menuFont` | `DrawMenu`'s labels in a font of their own in place of `buttonFont` (or `font`): a font loaded at the menu's size, drawn with `menuTextScale = 1` |
| `ownDialogTitleFont`, `dialogTitleFont` | a dialog's title and a wait's body in a font of their own: loaded at the title's size, drawn with `dialogTitleScale = 1`; the dialog is laid out by its height |
| `ownTreeLabelFont`, `treeLabelFont` | a tree's large labels (`labelScale` above 1) in a font of their own: loaded at their size and drawn at scale 1, whatever the `labelScale`; the tree's rows are sized by its height |
| `buttonText`, `litButtonText` | the labels of box buttons, unlit and lit, when their alpha is above 0 |
| `buttonTextScale` | the largest scale of a box button's label where its options give no `textScale`; 0 (the default) is 2. A label is drawn smaller where its button is too narrow or too low for it |
| `selectorFill`, `selectorText`, `selectorArrows` | a selector's look (`DrawSelector`, a form's `CHOICE`): the plate behind the value, the value, and the arrows that have a value their way. Alpha 0 (the default) keeps the accent's: a faint accent plate with an accent edge, the value in `accent`, the arrows in `accentLight`. A `selectorFill` is drawn without an edge, for a selector that does not outweigh its row |
| `stillSelection`, `hideSelectionChevron`, `hideMenuChevron` | the marks of the selected item. A list's selection bar (lists, trees, `DrawSelectionBar`) pulses and the chevron left of it bobs: `stillSelection` stops both and keeps the chevron in place, `hideSelectionChevron` leaves the chevron out (the bar stays, pulsing unless `stillSelection` is set too); the bar still slides from row to row. `hideMenuChevron` is the other chevron, the one before the label of `DrawMenu`'s lit item (a box button's), for a theme whose surface marks it, and gives its room to the label. The three are independent: a theme with no chevron anywhere sets both `hide` flags |
| `font` | every widget's text: a built-in font or one loaded from a file ("Fonts" below) |
| `flatShading` | flat widgets ("Flat widgets" below): every part a widget draws by itself in one colour, with no gradient, highlight, rim or fading rule. Off by default |
| `onLampFill`, `litLampRing` | a lamp's colours (`DrawLamp`, `DrawStatus`). `onLampFill` is the lamp that is on, shaded or flat; alpha 0 (the default) is `accent`. Shaded, its rim and highlight are shaded from it (the rim is `accentDark` while it is unset). `litLampRing` is, with `flatShading`, the ring of a lamp that is on, waiting or failed, for a ring quieter than the text colour; alpha 0 (the default) is `text`. A waiting lamp is `warning`, a failed one `error`, and a lamp that is off keeps its ring in `metal` |
| `treeRowHeight` | the height of a tree's rows (`DrawTree`), for a denser tree: the rows are that tall, or as tall as the tallest label where that is more. 0 (the default) keeps `TREE_ROW_HEIGHT` (20), or the tallest label + 4 |
| `statusLineGap`, `statusBlockGap` | a status block's spacing (`DrawStatus`): the space under its name and under each of its lines, and the space under its last line. 0 (the default) keeps 6 under the name, 4 under a line and 6 under the block; a card of several blocks and lines of its own sets both (1 and 5) for one line step |
| `textShadows` | the dark shadow of `DrawShadowedText` under the widgets' prominent text: a status block's name, the selected tab's label, a dialog's title, a tree's large labels, a `ui::Screen`'s lines and `PlayLaunch`'s text. Off by default: that text is plain. `ui::DrawShadowedText` itself always draws its shadow |

XODK Dash's theme is `DashTheme()` in `tools/xodk_dash/screen.cpp`: flat, in one green on a plain background, with a
`drawSurface` for its panels' edges, its tabs' plates and its lists' selected row.

### Flat widgets

The widgets are shaded by default: fills run from a lighter top to a darker bottom, lamps and round buttons have
highlights, rules fade out. `flatShading` draws each of those parts in one colour, and `glow = 0` removes the halos:

```cpp
ui::Theme theme = ui::PlainTheme();
theme.flatShading = true;
theme.glow = 0;
ui::SetTheme(theme);
```

| Part | Shaded | With `flatShading` |
|---|---|---|
| lit fills: a lit box button, a chosen pill, a switch that is on, the filled part of a progress bar, a sweep bar's band and a slider, the keyboard's selected key | `accentLight` down to `accentDark` | `accent` |
| panels, a tab view's body, the keyboard's panel, dialog boxes | `panelTop` down to `panelBottom` (a dialog: two mixes of its colour) | the top colour |
| plates: unlit box buttons, tabs not selected, empty bars and grooves, check boxes, a switch that is off, keys, text boxes, toasts | `plateTop` down to `plateBottom` | `plateTop` (a toast keeps the colours its options give) |
| the selected tab | lit at its top | joined: `panelTop`, one shape with the panel; detached: the lit colour |
| lamps (`DrawLamp`, `DrawStatus`) | a rim, a lighter centre and a white highlight | a ring: in `metal` when `OFF`; lit, the same ring in `litLampRing` (`text`, an off-white, unless set) round a disc in the lamp's colour (`onLampFill` when on; `WAITING` still pulses) |
| round button glyphs | a highlight on the face and a faint halo | the face; a dark face (BLACK's, or a title's own colour under a quarter of full brightness) inside a one-unit ring in `metal`, so it shows on a dark panel |
| pill glyphs | light grey down to dark grey | one grey |
| a lit box button | a shine on its upper half, and a sweep across it with `shine` | neither |
| radio buttons | the dot in `accentLight`, the hole darker than the plate | the dot in `accent`, the hole in `plateTop` |
| a check box's tick | `accentLight` | `accent` |
| a slider's knob | a face inside a rim in `metal` | the face, as large |
| badges and a selector's plate | a faint colour, fainter at the bottom | the faint colour |
| heading, section and divider rules | fade out towards their ends | solid, one unit thick |
| a list's selection bar | fades to the right, its edge shaded down | one strength across the row, the edge in `accentPale` |
| a scrollbar's thumb | `accentLight` down to `accent` | `accent` |
| folder and file icons, the warning sign, a text box's caret | shaded down | one colour |
| `DrawSpinner` | an arc that fades along its tail | an arc at one strength |
| `PlayLaunch`'s flash | `accentPale` down to `accent` | `accentPale` |

A flat part takes no more draws or vertices than the shaded one (a lamp a ring and a disc for four discs, a round
glyph one disc for three): `ui_gallery`'s WIDGETS tab is 171 draws and 12 296 vertices shaded, 123 and 8 326 flat with the glow off. A surface the theme's `drawSurface` draws stays the title's: `flatShading` changes only what the widgets draw
by themselves. The glows (`glow`), the screen's background and overlay (`background`, `scanlines`, `darkSides`) and
`DrawGlowingText`'s halo keep their own fields, and the shapes a title draws itself (`FillRounded`, `FillDown`) take
the colours it gives them. `ui_gallery` switches both fields with X and Y.

## A title's own look

The theme's colours go a long way; past them, a title draws the widgets' surfaces itself. `Theme::drawSurface` names a
function that gets each panel, dialog, box button, tab, selection bar, key, choice pill and selector plate before the
widget draws it:

```cpp
bool DrawSurface(const ui::Rect *rect, float radius, ui::Surface surface, ui::SurfaceState state, void *context)
{
    if (surface != ui::Surface::BUTTON)
        return false;  // the theme's own
    bool lit = state == ui::SurfaceState::LIT;
    ui::FillRounded(*rect, radius, ui::MakeColour(lit ? 0x7A2A08 : 0x3A3632), ui::MakeColour(0x1D1A18));
    return true;       // the widget draws its label over it
}

ui::Theme theme = ui::PlainTheme();
theme.drawSurface = DrawSurface;
ui::SetTheme(theme);
```

- A choice's pill (`ui::DrawChoices`) comes as `Surface::CHOICE`, once a pill, in one of four states: `NORMAL` (not
  chosen), `LIT` (chosen), and `FOCUSED_NORMAL` or `FOCUSED_LIT` for the highlighted one. A function that draws it
  draws the focus ring too: the widget then draws neither its edge nor its pulsing ring, only the label. The two
  `FOCUSED` states come with `CHOICE` alone, so a function written before them needs no change, and one that returns
  false for `CHOICE` gets the theme's pills.
- A selector's plate (`ui::DrawSelector`, a form's `CHOICE`) comes as `Surface::SELECTOR`: the pill between the
  arrows, `LIT` while it is highlighted (a form's selected row). The widget draws the value and the arrows over it, in
  the theme's `selectorText` and `selectorArrows` where set.
- Draw with the canvas and the drawing functions, animate from `ui::GetTime`, and leave the clip, the scale and the
  offset as they were. It runs once for each surface in each frame: keep it to a few draws.
- `ownButtonFont` with `buttonFont` and `ownHeadingFont` with `headingFont` give box buttons and headings another font
  than the rest; `buttonText` and `litButtonText` colour the buttons' labels; `hideMenuChevron` leaves the chevron out
  of a menu whose surface marks the lit item.
- Pictures for the surfaces stay compressed (`canvas::CreateCompressedTexture`); a compressed texture set to repeat
  (`canvas::SetTextureWrap`) scrolls as smoke or fire.
- `samples/ui/ui_skin` does all of it: steel plates, embers in the lit button, a bitmap font.

## Fonts

The canvas has two fonts built in, Modern DOS 8x8 and 8x16 (`ui::Font::MODERN_DOS_8X8`, `MODERN_DOS_8X16`). Any
TrueType or OpenType font loads with `canvas::LoadFontFile(path, height)` (or `canvas::LoadFont(bytes, size, height)`)
after `ui::Open`: its glyphs are drawn at the screen's own resolution, so text at that height is sharp at 480p and 720p.
Put the font in the theme and every widget draws with it, laid out by its real letter widths:

```cpp
std::optional<ui::Font> font = xodk::graphics::canvas::LoadFontFile("D:\\assets\\title_font.ttf", 12);
if (font) {
    ui::Theme theme = ui::GetTheme();
    theme.font = *font;
    ui::SetTheme(theme);
}
```

**A loaded font is rasterised at the height it was loaded at and is meant to be drawn at scale 1.** A scale above 1
stretches those glyphs and they turn soft (the built-in fonts are drawn again for each scale and stay sharp). The
widgets draw some text larger than the rest, so each of those roles has a font of its own in the theme: load the
font once for each size and set the role's scale to 1.

| Role | Font | Scale to set to 1 |
|---|---|---|
| every widget's text | `font` | none: it is drawn at scale 1 |
| headings and sections | `headingFont` (`ownHeadingFont`) | none |
| box buttons' labels | `buttonFont` (`ownButtonFont`) | `buttonTextScale`, or a button's `textScale` |
| `DrawMenu`'s labels | `menuFont` (`ownMenuFont`); else `buttonFont`, else `font` | `menuTextScale` |
| a dialog's title and a wait's body | `dialogTitleFont` (`ownDialogTitleFont`) | `dialogTitleScale` |
| a tree's large labels (`labelScale` above 1) | `treeLabelFont` (`ownTreeLabelFont`) | none: it is drawn at scale 1 |

```cpp
std::optional<ui::Font> body = canvas::LoadFontFile("D:\\assets\\title_font.ttf", 11);
std::optional<ui::Font> large = canvas::LoadFontFile("D:\\assets\\title_font.ttf", 18);
if (body && large) {
    ui::Theme theme = ui::GetTheme();
    theme.font = *body;
    theme.ownMenuFont = true;
    theme.menuFont = *large;
    theme.menuTextScale = 1;
    theme.ownDialogTitleFont = true;
    theme.dialogTitleFont = *large;
    theme.dialogTitleScale = 1;
    ui::SetTheme(theme);
}
```

Two places still scale the theme's font and have no font of their own: `ui::PlayLaunch`'s line (scale 2 where it
fits) and the title of `ui::Screen::Choose` (scale 2). Text a title draws itself takes any font with
`ui::DrawTextInFont`.

The widgets take their sizes from the theme's font, so a font of any height lines up as the built-in ones do. With
the built-in fonts every size is the constant below; a taller font grows the part:

| Part | Size |
|---|---|
| a status block (`DrawStatus`) | the lamp centred on the name's line, the lines a text height + 6 under the name's top, a line every text height + 4 (the theme's `statusLineGap` in place of the 6 and the 4) |
| hints (`DrawHint`, `DrawHints`, a dialog's and the keyboard's) | glyphs `ui::GetHintsHeight()` tall: 18, or the text height + 2 where that is more; the labels centred on them |
| headings and sections | `ui::GetHeadingHeight()` and `ui::GetSectionHeight()`: `HEADING_HEIGHT` (22) and `SECTION_HEIGHT` (14), or the text height + 6 where that is more, in the theme's `headingFont` when set |
| the tabs' row | `TAB_HEIGHT` (22), or the text height + 6 where that is more, unless `TabsOptions::height` is set; `ui::GetTabsPanelArea` gives the panel under it |
| a tree's rows | `TREE_ROW_HEIGHT` (20), or the tallest label (the text height times its `labelScale`, or the height of `treeLabelFont`) + 4 where that is more |
| the keyboard's keys | 24, or the text height + 4 where that is more; `ui::PlaceKeyboard` gives the keyboard's size |
| a form's text box | 22, or the text height + 6 where that is more |
| a warning sign's "!" | 8 units tall in a sign 14 wide, whatever the font's height; a dialog's sign on its title's middle |

Rows a title sizes itself (a list's or a form's row height, a menu's button height, a box button's rectangle) stay the
title's: give them the room the font needs (`ui::GetTextHeight()`). Each part a title places in such a row has a size
query, and the widgets draw by the same values:

| Part | Size | Centred in a row with |
|---|---|---|
| a badge | `ui::GetBadgeHeight()`: the text height + 6; `ui::MeasureBadge(text)` wide | `ui::CentreIn(row, ui::GetBadgeHeight())` as its y |
| a selector | `ui::GetSelectorHeight()`, `ui::MeasureSelector(text)` | the same with its height |
| a switch | `ui::GetSwitchHeight()` (12), `ui::MeasureSwitch()` (26) | the same with its height |
| a lamp | `ui::GetLampSize()` across (14) | `row.y + row.h / 2` as its centre |
| a radio button, a check box | marks `ui::GetRadioMarkSize()` and `ui::GetCheckBoxMarkSize()` (12), centred on the label's line | `ui::CentreIn(row, ui::GetTextHeight())` as its y: mark and label share one middle |
| a slider | its knob is as tall as the track the title gives | `ui::CentreIn(row, track.h)` as the track's y |
| hints | `ui::GetHintsHeight()` | `ui::CentreIn(row, ui::GetHintsHeight())` as their y |

A title's own lettering drawn as a picture loads with `canvas::LoadBitmapFont`: the picture (white glyphs, their shape
in alpha), a table of each glyph's corner and width, the glyphs' height, the gap between glyphs and the width of a
space. It links no FreeType, and is scaled with linear filtering to the height asked
for, so it is sharpest loaded at the height its texels cover one pixel each. A picture kept as a DDS file goes in as
`compressedPicture` (from `image::LoadDDS`) in place of the pixels and stays compressed on the GPU.

```cpp
canvas::BitmapFont lettering{.pixels = pixels, .width = 256, .height = 256, .glyphs = glyphs, .glyphCount = 96,
                             .firstCharacter = 32, .glyphHeight = 27, .gap = 3, .spaceWidth = 8};
std::optional<ui::Font> font = canvas::LoadBitmapFont(lettering, 18);
```

- Load each size you draw at (12 for text, 24 for headings, 40 for a title) and draw large text in its own size with
  `ui::DrawTextInFont`: a font drawn at render scale 2 is a scaled picture, softer than a font loaded at twice the size.
- Text is UTF-8. A loaded font has glyphs for ASCII and Latin-1, Latin Extended-A (Polish, Czech, Hungarian and the
  other Central European letters), the Romanian comma letters, Greek, Cyrillic, dashes, curly quotes, the ellipsis and
  the euro sign, where the font itself has them; any other character draws as "?". The built-in fonts have ASCII and
  Latin-1 only. Shortening, wrapping, capitals (Latin, Greek, Cyrillic) and text boxes work a whole character at a time.
- **Japanese, Korean, Chinese and other scripts:** name a second font file for the characters a loaded font lacks,
  `canvas::SetFallbackFontFile(font, "D:\\fonts\\cjk.ttf", 256)`. The file is opened at the first such character and
  each glyph is made when it is first drawn, into an atlas with room for that many, where the one unused the longest
  makes way. `canvas::PrepareGlyphs(font, text)` makes a text's glyphs ahead of time, behind a loading screen. A frame
  that needs more new characters than there is room draws the rest as `?`. The atlas takes about the room times the
  square of 1.3 glyph heights in pixels, times 4 bytes, of GPU memory: 256 glyphs at 24 pixels is about 1 MB, at 64
  pixels about 7 MB, so size the room to the screen's text.
- The first font loaded links FreeType into the title: about 510 KB of XBE. A title on the built-in fonts pays nothing.
- A font's glyphs take GPU memory (an atlas 512 texels wide, as tall as the size needs) until `canvas::UnloadFont` or
  `ui::Close`.
- The canvas applies no kerning: each glyph stands where the font's advance widths put it. A font whose capitals
  stand close (in Vegur F and T have no pixel between them at any size) reads better in capitals a pixel apart:
  `canvas::SetLetterSpacing(font, 0.7f)` adds that after each letter of a loaded font, as whole output pixels (0.7
  units is one at 480 and at 720 lines), in everything measured and drawn in it. XODK Dash sets it on its three sizes.
- Check the font's licence: the sample `samples/ui/ui_fonts` ships Orbitron under the SIL Open Font License.
- The SDK ships one font family free for any title: Vegur (CC0-1.0) in three cuts, `share/fonts/vegur_regular.otf`,
  `vegur_bold.otf` and `vegur_light.otf` (ASCII and most Western European letters; it has no italic). Copy a cut to
  the title's disc and load it with `canvas::LoadFontFile`, or build it into the XBE with `#embed`
  (`XODK_CXXFLAGS_EXTRA := --embed-dir=/path/to/xodk/share/fonts -Wno-c23-extensions`) and load it with
  `canvas::LoadFont`, as XODK Dash does with the regular cut at 11, 14 and 18 units.

## Widgets

### Laying a screen out

Lay a screen out from its area, not from coordinates, so it fits 854 and 640 units alike:

| Call | What it gives |
|---|---|
| `ui::Stack rows(area, gap)`, `rows.Row(height)`, `rows.Space(height)`, `rows.Rest()` | rows down the area, each at its full width with `gap` below; what is left below them |
| `ui::SplitColumns(area, count, gap)`, `ui::SplitColumns(area, weights, gap)` | columns across the area, equal or as wide as their weights' shares (`{1, 2}`: a label's third and a control's two thirds) |
| `ui::CentreIn(row, height)` | the top that centres something `height` tall in the row: `ui::GetTextHeight()`, `ui::GetSwitchHeight()`, `ui::GetSelectorHeight()` |
| `ui::Inset(rect, by)` | the rectangle with `by` off each side |
| `ui::FitText(text, width, largest, smallest, maxLines)`, `ui::DrawFittedText`, `ui::DrawFittedTextCentred`, `ui::MeasureFittedHeight` | text fitted to a width the way every widget fits its labels: on one line at the largest whole scale that fits, else wrapped at `smallest` into `maxLines`, the last line shortened with ".." |
| `ui::FitText(text, width, largest, smallest, maxLines, font)`, `ui::FitScale`, `ui::DrawFittedText`, `ui::DrawFittedTextCentred`, `ui::MeasureFittedHeight`, `ui::ShortenToWidth`, `ui::WrapToWidth` and `ui::GetTextHeight` with a `font` last | the same in a font other than the theme's (a caption or a heading in another loaded size): measured, wrapped and shortened by that font's widths; draw a fitted text in the font it was fitted in |

```cpp
ui::Stack rows(ui::Inset(panel.rect, 16), 0);
for (const Setting &setting : settings) {
    ui::Rect row = rows.Row(36);
    const float weights[] = {1, 2};
    ui::Rect control = ui::SplitColumns(row, weights)[1];
    ui::DrawText(row.x + 28, ui::CentreIn(row, ui::GetTextHeight()), setting.label, theme.text);
    ui::DrawSwitch(control.x, ui::CentreIn(row, ui::GetSwitchHeight()), setting.on);
}
```

`samples/ui/ui_settings` lays its rows out this way.

### Panels, headings, sections, dividers

`ui::DrawPanel(rect)` draws glass with an edge and returns a `ui::Panel`: its inside (`x`, `width`, `bottom`) and a cursor
`y`. The panel's helpers draw at the cursor and move it down, so a panel fills from the top like a page:

```cpp
ui::Panel panel = ui::DrawPanel(ui::Rect{20, 136, 262, 304});
ui::DrawPanelHeading(panel, "CONSOLE");                   // --- CONSOLE --- centred on a rule
panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "FTP SERVER", ui::Lamp::ON, {{"IP: 192.0.2.10", theme.text}});
ui::DrawPanelDivider(panel);                              // a rule fading to the right
ui::DrawPanelSection(panel, "DRIVES");                    // DRIVES ------ at the left
ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 7}, 0.4f);
panel.y += 14;                                            // move past what the title drew itself
```

`ui::DrawHeading`, `ui::DrawSectionHeading` and `ui::DrawDivider` draw the same anywhere, at x, y across a width. A
section heading takes a note after it (amber) and text at its right end: `ui::DrawPanelSection(panel, "CONSOLE FLASH",
"", "1 KERNEL")`.

A panel's contents that slide or scroll stay inside it with a `ui::ClipScope`: drawing in its scope is clipped to a
rectangle, inside any clip set before, and the clip before comes back when the scope ends. Lists and trees clip inside
it too.

```cpp
ui::Panel panel = ui::DrawTabs(area, labels, tab, tabs);
{
    ui::ClipScope clip(panel.rect);
    DrawTabContents(panel);              // a slide-in can't draw past the panel's edge
}
```

Content that slides in is drawn at its own coordinates inside a `ui::OffsetScope(x, y)`: everything drawn in its scope
moves by x, y (`canvas::SetOffset` underneath), and a clip set inside it moves along. XODK Dash slides its console card
and its title tree in this way.

### Scroll views

A page taller than its area (a form, a page of text, a grid) goes in a scroll view, drawn at its own coordinates:

```cpp
ui::ScrollView view = ui::BeginScroll(area, pageHeight, pageScroll);   // clips to area, moves drawing up by the scroll
DrawPage(view.content);                  // from view.content.y down; content.w leaves room for the scrollbar
ui::EndScroll(view);                     // the offset and clip back, the scrollbar
```

`ui::ScrollState` (kept between frames) slides towards its target. `ui::PressScroll(state, button)` scrolls a step for
up and down and a page for LT and RT; `ui::ScrollBy` moves it by units; `ui::ScrollToShow(state, top, height, visible)`
brings a part of the page into view (the highlighted control of a long form). Lists, trees and text boxes work inside a
scroll view. The WIDGETS tab of `samples/ui/ui_gallery` scrolls this way.

### Tabs

`ui::DrawTabs(area, labels, selected, state)` draws folder tabs along the top of `area` and the panel under them, joined
to the selected tab (no edge between them), its label in the theme's `selectedTabText` (white unless set) and the others' in `tabText` (grey unless set). It returns the panel to fill, as
`ui::DrawPanel` does. Labels are never cut: when the tabs need more room than there is, the row shows whole tabs only,
moving a tab at a time to keep the selected one in view, with a pulsing arrow at each end that has tabs out of view. `ui::GetTabsPanelArea(area)` gives the panel's rectangle without drawing (for a dialog over it).
The triggers switch tabs; the tabs give the press its meaning and name their own hint:

```cpp
tab = ui::PressTabs(tab, count, event.button);   // LT left, RT right, wrapping
hints.push_back(ui::GetTabsHint());               // LT RT TABS
```

`ui::TabsOptions` as a last argument changes the row. With `detached` the tabs stand apart from the panel: each tab is
a whole rounded rectangle of the row's `height` (0: 22 units), all at one height, the panel starts `gap` units under
the row and has its whole rounded edge. A theme whose `buttonRadius` is half the row's height or more makes them pills.
The row scrolls and the contents slide as before, and `ui::GetTabsPanelArea(area, options)` follows:

```cpp
const ui::TabsOptions pills{.detached = true, .gap = 8, .height = 26};
ui::Panel panel = ui::DrawTabs(area, labels, tab, tabs, pills);
```

A theme's `drawSurface` gets each tab as `Surface::TAB` (`LIT` for the selected one). Joined, that is the tab above the
panel, with the clip ending at the row's foot; detached, the tab's whole rectangle, with the clip open down to the
panel, so a glow or a mark under a pill shows in the gap.

A new tab's contents slide in from the side of the tab before it when drawn inside the slide the tabs keep:

```cpp
ui::Panel panel = ui::DrawTabs(area, labels, tab, tabs);
ui::ClipScope clip(panel.rect);
ui::OffsetScope slide(ui::GetTabSlide(tabs), 0);
DrawTabContents(panel);
```

### Transitions

A `ui::Transition` moves a value to a target over a time, for anything a screen animates (a panel coming in, a fade):
`ui::StartTransition(transition, to, seconds, ease)` starts it from where it is, `ui::GetTransitionValue` says where it
is this frame, `ui::IsTransitionDone` whether it has arrived. `Ease::SMOOTH` eases in and out, `Ease::OUT` starts fast
and slows down, `Ease::LINEAR` moves steadily. A screen that does not animate pays nothing. The tabs' slide is one;
a dialog's `appear` (0 to 1) darkens its veil and raises its box into place, and `ui::Ask`, `ui::Notify` and `ui::Wait`
bring their dialogs in that way over 0.15 s.

### Buttons and hints

A `ui::ButtonGlyph` is a button as a legend shows it:

| Make it with | Looks like |
|---|---|
| `ui::GamepadGlyph(gamepad::Button::A)` | the controller's button: A, B, X, Y, BLACK and WHITE round in their colours, the rest grey pills with their names (START, BACK, LT, RT) |
| `ui::PillGlyph("LT RT")` | a grey pill with any name |
| `ui::RoundGlyph("1", colour)` | a round button in any colour with a letter or digit |
| `ui::ShapeGlyph(ui::ButtonShape::TRIANGLE, colour)` | a round button with a shape: `TRIANGLE`, `CIRCLE`, `SQUARE`, `CROSS`, or an arrow |
| `ui::MediaGlyph(ui::ButtonShape::PLAY)` | a grey pill with a player's transport control: `PLAY`, `PAUSE`, `STOP`, `PREVIOUS`, `NEXT`, `REWIND`, `FAST_FORWARD`, `REPEAT`; `ui::ShapeGlyph` draws them on a round button, `ui::DrawButtonShape(shape, centreX, centreY, size, colour)` alone, and a box button takes one before its label (`ui::DrawBoxButton(rect, "PLAY", lit, {.symbol = ui::ButtonShape::PLAY})`) |
| `ui::ArrowGlyph(ui::ButtonShape::LEFT_RIGHT)` | a grey pill with the D-pad's arrows: `LEFT`, `RIGHT`, `UP`, `DOWN`, `LEFT_RIGHT`, `UP_DOWN` (a "<> TRAINER" hint) |

`ui::DrawButtonGlyph(x, y, glyph, size)` draws one (18 units tall unless `size` says otherwise) and returns its width. A
hint is a glyph and what it does; `ui::DrawHints(x, y, hints)` draws a legend, `ui::GetHintsHeight()` tall (18 units, more
in a font taller than 16 units):

```cpp
ui::DrawHints(30, 448, {{ui::GamepadGlyph(gamepad::Button::A), "SELECT"},
                        {ui::GamepadGlyph(gamepad::Button::B), "BACK"},
                        {ui::PillGlyph("LT RT"), "TABS"}});
```

`ui::MeasureHints` gives the legend's width, to centre it.

### Lists

A list of any rows scrolls to keep its selection in view and draws the selection bar under it:

```cpp
ui::ListView list = ui::BeginList(area, count, 24, selected, listState);   // clips to area
for (int index = 0; index < count; index++) {
    if (!ui::IsRowVisible(list, index))
        continue;
    ui::Rect row = ui::ListRow(list, index);
    ui::DrawText(row.x + 12, row.y + 8, names[index], index == selected ? theme.accentPale : theme.text);
}
ui::EndList(list);                                                          // unclips, draws a scrollbar if needed
```

Lay each row out from `ui::ListRow`'s rectangle, not from the area: while the rows do not all fit, it stops left of the
scrollbar, so a size or a count at a row's right end stays clear of it.

`ui::DrawSelectionBar(row)` draws the bar alone, for rows laid out by hand; `BeginList`'s last argument `false` leaves
the bar out for every row. When only some rows light themselves (a START button at a list's end), pass `selected = -1`
to `BeginList` while one of them is selected and light it yourself. Rows fixed above a scrolling list (a START row
and a switch row over a list of options) draw their bar with `ui::DrawSelectionBar(row, listState)`, passing the list's
own state, so the bar slides between them and the list instead of jumping.

Rows of their own heights (a heading row shorter, a two-line row taller): pass the heights instead,
`ui::BeginList(area, rowHeights, selected, state)`, and keep the vector alive until `ui::EndList`. Rows the cursor skips
(headings, greyed rows): keep which are selectable and move with `ui::StepSelection(selectable, selected, step)` (-1 up,
+1 down; `wrap` to go round). A fixed group of different rows (five choices, a check box, a button) is the same: one list,
each row its height, each drawn as it is.

### Menus and directions

A menu of large buttons (a start screen, an exit screen) is one call to draw and one for the input:

```cpp
ui::MenuState menu;
...
ui::MenuResult result = ui::PressMenu(menu, 3, event.button);     // up and down move, A chooses, B cancels
if (result == ui::MenuResult::CHOSEN && menu.selected == 2)
    running = false;
...
ui::DrawMenu(ui::Rect{0, 180, screen.w, 240}, {"START", "OPTIONS", "QUIT"}, menu);
```

Pass `event.repeat` as `PressMenu`'s last argument: a held direction then stops at the first and last items, and only a
fresh press wraps round. A menu's labels share one size, the largest that fits the widest in its button.

`gamepad::IsHeld(button)` and `gamepad::GetHeldButtons()` (a bit a button, `gamepad::MakeButtonMask`; both also
take a controller port) say what is held now, from the pads' newest reports: for chords, and for a button held while
the title starts, before any event was read. `gamepad::GetButtonKind(button)` tells a digital button from a trigger
or a stick direction (a resting stick that drifts should not skip a video). `gamepad::Start(false)` returns at once and the pads arrive as they are found; `ui::Open`
waits for them (1.8 s to the first frame on a 1.6 with a pad), and `ui::Open(theme, false)` does not: the first frame
comes after 0.1 s, and the frames that set up the pads stall about 0.4 s each, so a launcher opens that way behind a
splash that can take it.

`ui::GetDirection(button)` turns the D-pad and the left stick alike into `UP`, `DOWN`, `LEFT` or `RIGHT`, so a screen
reads one direction from either. With `ui::Open`, a held direction repeats (`gamepad::SetRepeat`).

**Controls laid out in two dimensions** (a grid, a form with buttons side by side) move the focus by where they lie: the
title keeps each focusable control's rectangle as it was last drawn and the focused one's index, and
`ui::PressFocus(targets, focused, button)` moves it in the direction pressed
(`ui::FindFocus(targets, focused, direction)` for a direction of its own): up and down to the nearest row that way,
never past it, and there to the control most in line; left and right to the next control in the same row. A control with no highlight of its own (a
selector) shows the focus with `ui::DrawFocusRing(rect)`. Lists and menus keep their own selection. The WIDGETS tab of
`samples/ui/ui_gallery` moves its focus this way.

### Trees

`ui::DrawTree(area, nodes, selected, listState)` draws `ui::TreeNode`s as rows 20 units tall (`ui::TREE_ROW_HEIGHT`; taller where the font or a large label needs it, or as tall as the theme's `treeRowHeight`),
scrolled to the selection; a selected label too long for its row scrolls as a marquee. A node has a `depth`, a `label`,
an `icon` (`FOLDER`, `FILE` or `NONE`), an arrow when `expandable` (pointing down when `open`), and optional `detail`
(dim, after the label), `note` (amber, after the label) and `info` (at the right). `labelScale = 1.5f` makes the rows that
matter most larger (in the theme's `treeLabelFont` at scale 1 where it is set, so a loaded font stays sharp);
`highlighted` draws a folder's icon in the accent.

The tree draws what it is given: the title keeps which folders are open, lists the visible nodes each frame (a closed
folder's children left out), and opens or closes a folder on A or right and left.

### Forms

A screen of settings is described once as fields, each pointing at the title's own value, and the widgets draw and
answer it: one row a field, its label in the left third and its control in the rest, in a list that scrolls.

```cpp
std::vector<ui::Field> fields{
    ui::Field{.kind = ui::FieldKind::CHOICE, .label = "RESOLUTION", .value = &settings.resolution, .choices = {"480P", "720P"}},
    ui::Field{.kind = ui::FieldKind::SWITCH, .label = "WIDESCREEN", .on = &settings.widescreen},
    ui::Field{.kind = ui::FieldKind::SLIDER, .label = "MUSIC", .value = &settings.music, .maximum = 10, .shownStep = 10, .suffix = "%"},
};
ui::DrawForm(area, fields, form);                          // form: a ui::FormState kept between frames
ui::FormPress press = ui::PressForm(fields, form, event.button);
```

| Kind | Control | Buttons |
|---|---|---|
| `SWITCH` | a switch on `on` | left off, right on, A turns it over |
| `CHOICE` | a selector over `choices`, `value` the index | left and right step, A takes the next |
| `SLIDER` | a slider from `minimum` to `maximum`, the value times `shownStep` and `suffix` beside it | left and right step |
| `TEXT` | a text box showing `text` | A: `ACTIVATED`, the title opens the keyboard |
| `BUTTON` | a box button with the label, as wide as the label needs (the control's column at most) | A: `ACTIVATED` |

The selection bar is the selected row's one highlight: its switch or slider is drawn without the pulsing ring it has
on its own. `ui::FormOptions` as `DrawForm`'s last argument changes the rows: `controlRings` rings the selected row's
switch or slider as well, `selectorHeight` makes a `CHOICE`'s selector that tall (0: the text height + 6),
`labelIndent` is how far in from a row's left the labels start (unset: 28 units, clear of the selection bar's chevron,
or 12 with the theme's `hideSelectionChevron`), and `labelShare` is the label column's share of a row's width, the
controls starting where it ends (0: a third; 0.5 for halves). The
selector's colours are the theme's (`selectorFill`, `selectorText`, `selectorArrows`), or a title's own plate
(`Surface::SELECTOR`).

`PressForm` answers `CHANGED` when a value changed, and `PAST_START` or `PAST_END` when up or down would leave the form,
so the title moves the focus to what is above or below it (APPLY and RESET, say). A field with `usable` false is greyed
and passed by. `samples/ui/ui_settings` is four forms under tabs.

### Controls

| Call | Draws |
|---|---|
| `ui::DrawLamp(x, y, lamp)` | a status lamp: `OFF`, `ON` (the accent, glowing), `WAITING` (amber, pulsing), `FAILED` (red); a ring, filled while lit, with the theme's `flatShading` |
| `ui::DrawStatus(x, y, width, name, lamp, lines)` | a lamp centred on its name's line and coloured lines under it, spaced by the font's height; returns the y after it |
| `ui::DrawRadio(x, y, label, on, highlighted, usable, accentWhenOn)` | a radio button and its label; returns the x after it |
| `ui::DrawChoices(x, y, labels, chosen, highlighted, options)` | pills in a row from x, y (a pill starts 3 units below y, the room of the highlighted one's ring), the chosen one lit, the highlighted one ringed; returns the x after them. `options` (`ui::ChoicesOptions`) sets a pill's `height` (0: the text height + 10), the labels' `font` (none: the theme's) and the `gap` between pills (0: 12), `hideBorder` (the pills not chosen without their edge) and `stillRing` (the highlighted pill's ring without its pulse); a theme's `drawSurface` draws the pills itself as `Surface::CHOICE`; `ui::GetChoicesHeight(options)` gives the row's height (a pill and the ring's room above and below it) to reserve it in a layout |
| `ui::DrawBoxButton(rect, label, lit, options)` | a button in a box, lit and pulsing while highlighted; `options.shine` for a large menu button with a sweeping shine, `options.chevron` for a chevron before the label lit or not (a play button). The label is drawn at `options.textScale`, else the theme's `buttonTextScale`, else 2, and smaller where the button is too narrow or too low for it (it keeps 3 units clear above and below); `ui::MeasureBoxButton(label, height, options)` gives the width a button needs for its label |
| `ui::DrawSwitch(x, y, on, highlighted, usable)` | an on and off switch: a pill with its knob at the right in the accent when on; returns its width; `ui::MeasureSwitch()` and `ui::GetSwitchHeight()` give its size first |
| `ui::DrawSlider(track, fraction, highlighted, usable)` | a slider: a groove filled in the accent up to fraction (0 to 1) and a knob there, ringed when highlighted |
| `ui::DrawSelector(x, y, text, previous, next, colour)` | a value between arrows ("< 2 OF 8 >"), each arrow lit while there is a value that way; in `colour` when given (a warning in amber), else the accent; returns its width; `ui::MeasureSelector(text)` and `ui::GetSelectorHeight()` give its size first. With `ui::SelectorOptions` in place of the colour: `colour`, the plate's `height` (0: the text height + 6; `ui::GetSelectorHeight(options)`) and `highlighted`, which a theme's `drawSurface` gets as `LIT` |
| `ui::DrawProgressBar(rect, fraction, warning)` | a progress bar or a meter, amber when `warning` |
| `ui::DrawRoundedTexture(texture, rect, radius, colour, blend)`, `ui::DrawRoundedTexture(texture, rect, radius, source, colour, blend)` | a picture with its corners cut as a rounded panel's: cover art, avatars; one draw. With `source` (texels), only that part of the picture, so a cover is cropped to fill a box of another shape |
| `ui::DrawStar(centreX, centreY, outerRadius, innerRadius, colour)` | a star of five points, one up, for ratings and favourites; an inner radius of 0.4 of the outer is the usual star; one draw |
| `ui::DrawSweepBar(rect)` | a progress bar for work of unknown length: the band a WAIT dialog's `sweep` shows, sweeping across the bar; no state |
| `ui::DrawSpinner(centreX, centreY, radius, colour)` | a busy spinner for work of unknown length: an arc turning once a second on the frame's time, one draw, no state |
| `ui::DrawWarningSign(x, y, width, colour)` | a triangle with a "!" |
| `ui::DrawBadge(x, y, text, colour)` | a tag on a small plate (DEFAULT, ACTIVE, NEW); returns its width; `ui::MeasureBadge(text)` gives it first, to place a badge by its right end |
| `ui::DrawCheckBox(x, y, label, checked, highlighted, usable, labelColour)` | a check box and its label (in labelColour when given); returns the x after it |
| `ui::DrawCentredText(centreX, y, text, colour, scale)` | text centred on a line: a list's "NO FILES", a heading |

### Dialogs

`ui::DrawDialog(area, dialog)` dims `area` and draws a box centred in it. The title, detail, alert and (in a WAIT) body
show in every kind; what differs:

| `dialog.kind` | Shows |
|---|---|
| `QUESTION` | `title`, `detail`, the hints A `confirm` ("YES") and B `cancel` ("NO"), amber |
| `NOTICE` | `title`, `detail`, the hint A `ok` ("OK"), in the accent |
| `WAIT` | `title` and `body` in large dim text, no hints, until the title stops drawing it; `progress` (0 to 1) adds a progress bar, `sweep` a sweeping band for work of unknown length; in the accent |
| `WARNING` | a destructive question: red, a warning sign before the title, `alert` in red; `canConfirm = false` leaves only B |

A title shown is never cut: a long one is drawn smaller, down to scale 1 (with a `dialogTitleFont`, in the theme's
font where that is the smaller one), then over more lines, and the box grows to what it holds. "\n" in the detail starts a new line. `detailRuns` (text runs, below) takes the detail's place where words need styles of their own (a save's
name in the accent).

**A third answer:** a QUESTION or WARNING with `dialog.alternative = "DON'T SAVE"` shows a third hint between the
other two and answers `DialogAnswer::ALTERNATIVE` on X (`dialog.alternativeButton = Button::Y` for Y); B still
cancels. Its label is translated as the other dialog words are.

**Answering:** in a title's own loop, `ui::PressDialog(dialog, button)` gives the answer a press makes (`CONFIRM`,
`CANCEL`, `ALTERNATIVE` or `NONE`), so every dialog takes the same buttons. Or let the dialog own the frames until it is answered:

| Call | Shows | Returns |
|---|---|---|
| `ui::Ask(dialog, behind)` | a QUESTION or WARNING | true when confirmed |
| `ui::AskForAnswer(dialog, behind)` | the same | the answer: `CONFIRM`, `CANCEL` or `ALTERNATIVE` |
| `ui::Notify(dialog, behind)` | a NOTICE | when it is closed |
| `ui::Wait(dialog, step, behind)` | a WAIT, until `step(dialog)` returns true; `step` runs once a frame and may set `dialog.progress` or `dialog.body` | when the work is done |

`behind` draws the title's screen under the dialog (empty: the theme's background alone); a last argument puts the box
over an area of the screen (a tab's panel) instead of the whole screen. Long work runs on a thread of the title's;
`step` asks it whether it is done. `dialog.legend = ui::Point{x, y}` draws the dialog's answers there too, in the
screen's legend row, while the dialog is up. With `dialog.cancellable` a WAIT shows a B hint (`dialog.cancel`, so set it to the
word wanted) and `ui::Wait` returns false when B cancels it. A NOTICE closes on A or B; with `closeWithB = false` only
on A; `dialog.closeButtons = {gamepad::Button::START}` adds buttons that close it as A does. A title with its own dialog
loop draws the dialog's answers in its legend with `ui::GetDialogHints(dialog)`.

**A time limit:** `dialog.timeout = 10` makes Ask and Notify take `dialog.timeoutAnswer` (CANCEL unless set) after 10
seconds. `showCountdown = true` shows the seconds left beside that answer's hint ("NO 9"); it is off unless asked for.
With `timeoutWithController = false` the time runs only while no controller is plugged in, for a question at power-on
that must go on by itself on a console with no pad.

### Text boxes and the on-screen keyboard

A `ui::TextBoxState` holds a text, its caret and its longest length; `ui::DrawTextBox(rect, state, focused, placeholder,
password)` draws it (a blinking caret while focused, stars for a password, the placeholder in dim text while empty).
The on-screen keyboard types into it. Its layouts are SDL's on-screen keyboard's, from the same code, so a title gets
the same keys with SDL or with the widgets:

| `ui::KeyboardLayout` | Keys |
|---|---|
| `TEXT` | letters and digits, punctuation with shift; its ÀÉ key opens a page of accented letters (ABC goes back) |
| `ACCENTS` | TEXT's page of accented letters: Western European (à é ñ ö ß ...) and Central European (ą ł ś ż č ř š ž ő ű ...), capitals with shift; shown with a loaded font |
| `LATIN1_ACCENTS` | the same page with the Western European letters only, shown with the built-in fonts (they draw no others) and on SDL's keyboard |
| `EMAIL` | @ . _ - beside the letters, ".com" (e-mail addresses and user names) |
| `URL` | : / . - beside the letters, "https://" and ".com" |
| `NUMBER` | a keypad of digits |
| `IPV4` | a keypad of digits with a dot |
| `ALPHANUMERIC` | letters and digits only, capitals with shift: no punctuation and no space, on the keys or on X (codes, account names) |

While the keyboard is open, give it every button press: the D-pad or the left stick moves over the keys, A presses the
selected key, B deletes, X types a space (a dot on the address layouts), Y shifts, START enters, BACK cancels, the
triggers move the caret. `keyboard.cancelWithB = true` makes B cancel as BACK does (the DEL key then deletes, and
the hints show B CANCEL), for a short entry on a keypad. `keyboard.enterLabel = "SIGN IN"` puts the title's own word on the enter key and in START's
hint in place of ENTER (translated as the keyboard's other words are; the key keeps its width, so keep it short).

```cpp
ui::TextBoxState name{"", 0, 24};          // at most 24 bytes
ui::KeyboardState keyboard;
bool typing = false;
...
if (event.pressed && typing) {
    ui::KeyboardResult result = ui::PressKeyboard(keyboard, name, event.button);
    if (result == ui::KeyboardResult::ENTER)
        typing = false;                     // name.text is the name
    if (result == ui::KeyboardResult::CANCEL) {
        name.text = before;                 // put back what it was
        typing = false;
    }
} else if (event.pressed && event.button == gamepad::Button::A) {
    before = name.text;
    ui::OpenKeyboard(keyboard, ui::KeyboardLayout::TEXT, name.text.empty());   // capitals for the first letter
    typing = true;
}
...
ui::DrawTextBox(ui::Rect{x, y, 260, 22}, name, typing, "PRESS A TO TYPE");
if (typing)
    ui::DrawKeyboard(ui::PlaceKeyboard(keyboard, panel.rect, y + 30), keyboard);
```

`ui::PlaceKeyboard(keyboard, within, y)` sizes the keyboard (620 units wide for letters, 280 for a keypad, never wider
than `within`) and centres it. The keyboard draws its hints under its keys; a title whose legend shows them instead
(`ui::GetKeyboardHints`) passes `false` as the last argument of both calls. XODK Dash types
addresses this way on the IPv4 layout (`tools/xodk_dash/main.cpp`, `StartEditing`).

**SDL titles** keep SDL's own keyboard (`SDL_StartTextInput`, [`sdl3.md`](sdl3.md)): it comes with SDL's video driver
and needs none of the widgets.

### Toasts

A `ui::Toast` is a one-line message that fades in, shows for a few seconds and fades out: `ui::ShowToast(toast, "SAVED")`
when something happens, `ui::DrawToast(toast, centreX, y)` every frame (it draws nothing once it is over).
`ui::ToastOptions` gives a toast its own look: the plate's colours, edge, height, side padding and corner radius, the
text's colour, font and scale, and the fade times; `ui::GetToastHeight(options)` is the plate's height, to place it.

### Shapes and text

For a title's own pieces in the same style: `FillDown`, `FillAcross`, `FillCorners`, `FillPolygon` (convex), `FillBand`
(an outline of any shape), `FillRounded`, `FillRoundedTop`, `StrokeRounded`, `FillCircle`, `StrokeCircle`, `DrawStar`, `DrawGlow`;
`DrawText`, `DrawTextInFont`, `DrawShadowedText`, `DrawGlowingText`, `DrawSlantedText`, `MeasureText`, `GetTextHeight`,
`ShortenText`, `WrapText`, `UpperCase`; `MakeColour`, `FadeColour`, `MixColours`, `SmoothStep`, `Approach`. Textures
(a logo) are the canvas's: `canvas::CreateTexture` from 0xAARRGGBB pixels, `canvas::DrawTexture`, or
`canvas::DrawTextureRegion` for a part of one (a source rectangle in texels; `canvas::GetTextureWidth` and
`GetTextureHeight` give its size). A grid of small squares that must stay sharp and even (a QR code) is filled with
`canvas::FillRectsSnapped`, which puts each rectangle on whole output pixels, at a pitch of whole pixels taken from
`canvas::GetPixelsPerLogicalUnit()`: at 854 units over 640 pixels a unit is 0.75 pixel, and plain fills of equal
squares come out 3 and 4 pixels wide in turn. `canvas::ReadFrame(pixels, width, height)` copies the frame on screen
(the one the last `Present` or `ui::EndFrame` showed) as 0xAARRGGBB for a screenshot; the read is slow, so not every
frame. Pictures kept as DDS
files stay compressed on the GPU with `canvas::CreateCompressedTexture` (from `image::LoadDDS`; sides that are powers of
two): a 256 x 256 DXT1 picture takes 32 KB against 256 KB as pixels, and draws like any other canvas texture. A compressed
texture repeats past its edges after `canvas::SetTextureWrap(texture, canvas::Wrap::REPEAT)`, so a noise picture rolls
by moving `DrawGeometry`'s texture coordinates.

Rounded rectangles (`FillRounded`, `FillRoundedTop`, `StrokeRounded`, `DrawRoundedTexture`, `DrawGlow`, and the panels,
buttons, pills and rings built on them) are put on the output's pixels, since a unit is rarely a whole number of them
(1.5 at 720p, 0.75 across at 854 units over 640 pixels, anything with insets):

- Each side goes to the pixel boundary where a plain fill of the same rectangle ends (`FillDown`), so a rounded shape
  and a plain one given the same edge meet there.
- A stroke is a whole number of pixels wide, one at least and the lower number from halfway: a width of 1 is 1 pixel at
  720p and at 480 lines, a width of 2 is 3 and 2. It is as wide round the corners as along the sides, and its arcs end
  on the rows and columns of the straight runs.
- A fill and a stroke of one rectangle cover the same pixels: the stroke is the fill's edge.
- A corner is drawn in chords that keep within a quarter of a pixel of its arc: 5 for a radius of 12 units at 720p, 4
  at 480 lines, 16 at most (from about 200 pixels). Edges are not anti-aliased.
- This holds at render scale 1 (`canvas::SetScale`), which the widgets draw their shapes at.

A line that mixes styles is a list of `ui::TextRun`s (text, colour, scale, font): `ui::DrawRuns(x, y, runs)` draws them
one after another with their bottoms on one line, `ui::MeasureRuns` and `ui::MeasureRunsHeight` size them, and
`ui::WrapRuns(runs, width)` breaks them into lines at spaces, splitting a run where a line ends:

```cpp
ui::DrawRuns(x, y, {{"SLOT 1", theme.accentPale}, {", 49 BYTES", theme.dimText}});
```

## Leaving for another title

`ui::PlayLaunch("STARTING " + name)` plays a launch animation (a flash, the line, a fade to black) and
returns; then `xodk::title::LaunchTitle` starts the title from the black frame it left. `ui::PlayLaunch(text, detail)`
adds smaller lines under the text that stand with it to the end ("THE SETTINGS COULD NOT BE SAVED"). A dashboard
that sets the launch type and the launching title's ID itself passes a `title::LaunchPage` in place of the data
([`system.md`](system.md), "Starting a title with a way back").

A title started in place of another (a menu shown before a title starts) hands that title's launch on unchanged:
`xodk::title::CopyLaunchPage()` at its start, `xodk::title::RelaunchWithPage(page)` when it is done
([`system.md`](system.md)).

`xodk::title::LaunchTitle`, `LaunchDisc`, `LaunchDashboard`, `Reboot`, `QuickReboot` (the dashboard again at once, no
boot animation), `ResetConsole` (a reset through the system management controller) and `PowerOff` run the exit steps first
(`xodk::title::AddExitStep`): the gamepad events register theirs, so the USB host is stopped for the next title without
a call of the title's. The canvas stays open, so the last frame stays on screen for the next title's transition
(`video::TakePreviousTitleFrame`). `ui::Close()` stops both, for a title that goes on without the widgets.

## Words in other languages

The words the widgets draw by themselves are English: a dialog's YES, NO and OK, the keyboard's SHIFT, SPACE, DEL and
ENTER and its hints (TYPE, DELETE, SPACE, DOT, SHIFT, ENTER, CANCEL), the tabs' TABS, and a screen's SELECT and BACK. A
title in another language gives a translator, called with each English word; a word it does not know stays English.
The words of an INI file's section make one:

```cpp
namespace ini = xodk::runtime::files::ini;
ini::Document words;                                   // [de] YES = JA, NO = NEIN, SHIFT = UMSCHALT, ...
if (ini::Document::LoadFile("D:\\words.ini", &words) == ini::Result::SUCCESS)
    ui::SetTranslator(ui::MakeIniTranslator(words, "de"));
```

A dialog's own `confirm`, `cancel` and `ok` labels go through the translator too, and `ui::Translate(english)` puts a
title's own words through it. Text is UTF-8 ("Fonts" above says which letters the fonts have).

## Working on a screen

`ui::GetFrameStatistics()` gives the last frame's canvas draws, vertices and CPU time (from `BeginFrame` to `EndFrame`,
before the wait for the vertical blank): log it once a second while a screen is built. `ui::DrawDebugOverlay()` shows
it in the screen's top right corner, and `ui::DrawDebugBounds(rects)` outlines the rectangles a layout gave out (rows,
columns, focus targets). `samples/ui/ui_stress` puts the widgets through what breaks layouts (long labels, 0 and 999,
narrow panels, 30 tabs) at both screen widths, so a fitting bug shows in a screenshot.

## Samples

| Sample | Shows |
|---|---|
| `samples/ui/ui_gallery` | every widget on one screen |
| `samples/ui/ui_menu` | a title's start screen: large menu buttons, a question, toasts, its own accent |
| `samples/ui/ui_settings` | an options screen: tabs, choices, radio buttons, volume bars, a name typed on the keyboard, APPLY and RESET |
| `samples/ui/ui_saves` | a save manager on the title's saves: a list, a storage panel, rename, copy, delete |
| `samples/ui/ui_text_editor` | a text editor on example files kept in memory |
| `samples/ui/ui_file_browser` | the drives as a tree, title names from XBEs, launching a title |
| `samples/ui/ui_network` | network and server settings typed on the IPv4, URL, number and e-mail keyboards, a simulated connect |
| `samples/ui/ui_fonts` | a TrueType font loaded and used by every widget |
| `samples/ui/ui_skin` | the widgets in a title's own look: its own surfaces, a bitmap font, repeating compressed textures |
| `samples/ui/ui_stress` | long labels, 0 and 999, narrow panels, 30 tabs and 200 rows, with the debug overlay and outlines, at 854 and 640 units |

## Costs

The canvas batches: draws in the same state whose vertices follow one another become one, and a string's glyphs go in
one draw, so a menu screen is about two dozen draws (`ui::GetFrameStatistics`, `ui::DrawDebugOverlay`). On a 1.6 a menu
costs about 1.3 ms of CPU and 0.9 ms of GPU, 1 400 glyphs of text about 1.6 ms of CPU, a near full-screen panel about
1.5 ms of GPU fill ([`PERFORMANCE.md`](../PERFORMANCE.md) section 8 has the table). A screen that does not animate pays
nothing for motion.

The widgets allocate nothing on the heap in a steady frame: text is passed as `std::string_view`, braced lists of hints,
status lines, tabs, choices and menu items build no vector, `ui::FitText` keeps its last 32 results (it returns a
reference), and the widgets shorten, wrap and put text in capitals in buffers they keep between frames. What a title
builds for them is the title's: `ui::Hint`, `ui::StatusLine`, `ui::TreeNode` and `ui::Dialog` hold their words as
`std::string`, so one with a text longer than 10 characters allocates each time it is made (libc++ keeps shorter ones
inside the string). Make those that do not change once (a `static const` list, rows made again when a folder opens),
write numbers into a `char` buffer with `snprintf` rather than joining strings, and shorten or capitalise text that
changes into a string kept between frames (`ui::ShortenToWidth(text, width, scale, storage)`, `ui::UpperCase(text,
storage)`: the versions that return a `std::string` allocate each time); a legend made from the widgets' own
hints fills a kept list (`ui::GetKeyboardHints(keyboard, hints)`, `ui::GetDialogHints(dialog, hints)`). Text in the
theme's capitals, translated words and a dialog's own answer labels of any length allocate nothing once seen.
`ui_stress`, `ui_gallery`, `ui_file_browser` and `ui_saves` allocate nothing in a steady frame, and neither does XODK
Dash on any of its tabs: it makes its console card and its addresses again four times a second from the network's
live state, into strings and lists it keeps, reads the console's status on a thread of its own, and keeps its
dialogs, its log lines and its extension rows until what they show changes (`tools/xodk_dash/screen.cpp`).

Besides the state structures the title owns, the widgets keep those buffers, the fitted texts, the dialogs' layouts and
the words translated. The two font atlases take about 220 KB of GPU memory while the canvas is open. A title links only
what it calls: the canvas alone pulls in no widgets.
