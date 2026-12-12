# Menus, tools and dashboards: XODK's widgets

XODK has its own widgets for screens that are not the scene: title menus, options, pause screens, save slots, tools, and
dashboards. XODK Dash is built with them. They draw on the **canvas**, a 2D layer straight on the GPU, and read the
controllers as **gamepad button events**, so a title that uses them needs neither SDL nor OpenGL.

| Layer | Header | What it is |
|---|---|---|
| canvas | `<xodk/graphics/canvas.hpp>`, namespace `xodk::graphics::canvas` | triangles, rectangles, lines, textures, text in the Modern DOS 8 x 8 and 8 x 16 fonts, a clip rectangle, a logical size stretched over 480p or 720p |
| gamepad events | `<xodk/input/gamepad.hpp>`, namespace `xodk::input::gamepad` | each press and release of any controller's buttons, oldest first |
| widgets | `<xodk/ui/ui.hpp>`, namespace `xodk::ui` | a theme, shapes and text, buttons and hints, panels, tabs, lists, trees, controls, dialogs, text boxes, the on-screen keyboard and toasts |

All three are in `<xodk.hpp>`; the C API is `<xodk/graphics/canvas.h>`, `<xodk/input/gamepad.h>` and `<xodk/ui/ui.h>`
(all in `<xodk.h>`). The sample [`samples/ui/ui_gallery`](../samples/ui/ui_gallery/) shows every widget;
`tools/xodk_dash/screen.cpp` is a whole dashboard built with them.

**Which to use:** the canvas owns the GPU while it is open, so a title draws with the canvas, SDL's renderer or OpenGL,
not two at once. A 3D title draws its menus with OpenGL; a tool, a dashboard, a launcher or a 2D title made of menus
uses the widgets rather than drawing its own: they are made a title's own by the theme ("The theme" below), and the
samples give a start screen, an options screen, a save manager, a file browser and more to start from.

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

## How the widgets work

- **Immediate:** each frame the title draws what it shows from its own state (which tab, which row, what is on). The
  widgets keep no list of what is on screen. What they animate (a scrolling row of tabs, a scrolling list) they keep in small
  state structures the title owns and passes in: `ui::TabsState`, `ui::ListState`. Keep one per widget, alive between
  frames (a member, not a local of the frame's function).
- **Input is the title's:** the widgets draw; the title reads `gamepad::NextButtonEvent` and changes its state. Draw the
  selection a widget is told about (`selected`, `highlighted`, `lit`).
- **Coordinates** are the logical size's units (854 x 480 above). 854 x 480 is 16:9 at 720p and is squeezed into 640 x 480
  at 480p; a 4:3-only title uses 640 x 480. Text is 8 units a character; keep text at whole scales (1, 2, 3) where it
  must be sharp, 1.5 is fine for titles.
- **Capitals:** with the theme's `capitals` on, every widget draws its text in capitals; text that must stay as written
  (units such as "MB/s", typed text, descriptions) goes through `ui::DrawTextAsWritten`. With it off, text is drawn as
  given.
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
| `background` | what `BeginFrame` draws first: `NONE` (the title draws its own), `GRADIENT` (`backgroundTop` to `backgroundBottom`), `GRID` (the gradient, a perspective grid in the accent and rising sparks, as XODK Dash), `PICTURE` (`backgroundPicture`, a canvas texture, over the whole screen) |
| `scanlines`, `darkSides` | what `EndFrame` draws over everything: a dark line every third row, the screen's edges shaded |
| `capitals` | every widget's text in capitals (labels, names, dialogs); typed text stays as typed |
| `dialogTitleScale`, `menuTextScale` | the largest size of a dialog's title and wait body, and of a menu's labels; 0 (the default) picks 2 and 3 at 720p, 1.5 and 2 at 480p, so a screen needs no per-mode sizes |
| `tabText`, `selectedTabText` | the tabs' labels: grey for the tabs not selected, white for the selected one, unless set |
| `font` | every widget's text: a built-in font or one loaded from a file ("Fonts" below) |

XODK Dash's green theme, with the grid, the scanlines and dark sides, is `DashTheme()` in `tools/xodk_dash/screen.cpp`.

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

- Load each size you draw at (12 for text, 24 for headings, 40 for a title) and draw large text in its own size with
  `ui::DrawTextInFont`: a font drawn at render scale 2 is a scaled picture, softer than a font loaded at twice the size.
- Characters 32 to 255 (ASCII and Western European letters) have glyphs; others draw as "?".
- The first font loaded links FreeType into the title: about 510 KB of XBE. A title on the built-in fonts pays nothing.
- A font's glyphs take GPU memory (an atlas 512 texels wide, as tall as the size needs) until `canvas::UnloadFont` or
  `ui::Close`.
- Check the font's licence: the sample `samples/ui/ui_fonts` ships Orbitron under the SIL Open Font License.

## Widgets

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

### Buttons and hints

A `ui::ButtonGlyph` is a button as a legend shows it:

| Make it with | Looks like |
|---|---|
| `ui::GamepadGlyph(gamepad::Button::A)` | the controller's button: A, B, X, Y, BLACK and WHITE round in their colours, the rest grey pills with their names (START, BACK, LT, RT) |
| `ui::PillGlyph("LT RT")` | a grey pill with any name |
| `ui::RoundGlyph("1", colour)` | a round button in any colour with a letter or digit |
| `ui::ShapeGlyph(ui::ButtonShape::TRIANGLE, colour)` | a round button with a shape: `TRIANGLE`, `CIRCLE`, `SQUARE`, `CROSS` |

`ui::DrawButtonGlyph(x, y, glyph, size)` draws one (18 units tall unless `size` says otherwise) and returns its width. A
hint is a glyph and what it does; `ui::DrawHints(x, y, hints)` draws a legend:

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

`ui::DrawSelectionBar(row)` draws the bar alone, for rows laid out by hand; `BeginList`'s last argument `false` leaves
the bar out for every row. When only some rows light themselves (a START button at a list's end), pass `selected = -1`
to `BeginList` while one of them is selected and light it yourself.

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

`gamepad::GetButtonKind(button)` tells a digital button from a trigger or a stick direction (a resting stick that drifts
should not skip a video). `gamepad::Start(false)` returns at once and the pads arrive as they are found; `ui::Open`
waits for them.

`ui::GetDirection(button)` turns the D-pad and the left stick alike into `UP`, `DOWN`, `LEFT` or `RIGHT`, so a screen
reads one direction from either. With `ui::Open`, a held direction repeats (`gamepad::SetRepeat`).

### Trees

`ui::DrawTree(area, nodes, selected, listState)` draws `ui::TreeNode`s as rows 20 units tall (`ui::TREE_ROW_HEIGHT`),
scrolled to the selection; a selected label too long for its row scrolls as a marquee. A node has a `depth`, a `label`,
an `icon` (`FOLDER`, `FILE` or `NONE`), an arrow when `expandable` (pointing down when `open`), and optional `detail`
(dim, after the label), `note` (amber, after the label) and `info` (at the right). `labelScale = 1.5f` makes the rows that
matter most larger; `highlighted` draws a folder's icon in the accent.

The tree draws what it is given: the title keeps which folders are open, lists the visible nodes each frame (a closed
folder's children left out), and opens or closes a folder on A or right and left.

### Controls

| Call | Draws |
|---|---|
| `ui::DrawLamp(x, y, lamp)` | a status lamp: `OFF`, `ON` (the accent, glowing), `WAITING` (amber, pulsing), `FAILED` (red) |
| `ui::DrawStatus(x, y, width, name, lamp, lines)` | a lamp, a name and coloured lines under it; returns the y after it |
| `ui::DrawRadio(x, y, label, on, highlighted, usable, accentWhenOn)` | a radio button and its label; returns the x after it |
| `ui::DrawChoices(x, y, labels, chosen, highlighted)` | pills in a row, the chosen one lit, the highlighted one ringed |
| `ui::DrawBoxButton(rect, label, lit, options)` | a button in a box, lit and pulsing while highlighted; `options.shine` for a large menu button with a sweeping shine |
| `ui::DrawProgressBar(rect, fraction, warning)` | a progress bar or a meter, amber when `warning` |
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
| `NOTICE` | `title`, `detail`, the hint A `ok` ("OK") |
| `WAIT` | `title` and `body` in large dim text, no hints, until the title stops drawing it; `progress` (0 to 1) adds a progress bar, `sweep` a sweeping band for work of unknown length |
| `WARNING` | a destructive question: red, a warning sign before the title, `alert` in red; `canConfirm = false` leaves only B |

A title shown is never cut: a long one is drawn smaller, down to scale 1, then over more lines, and the box grows to
what it holds. "\n" in the detail starts a new line.

**Answering:** in a title's own loop, `ui::PressDialog(dialog, button)` gives the answer a press makes (`CONFIRM`,
`CANCEL` or `NONE`), so every dialog takes the same buttons. Or let the dialog own the frames until it is answered:

| Call | Shows | Returns |
|---|---|---|
| `ui::Ask(dialog, behind)` | a QUESTION or WARNING | true when confirmed |
| `ui::Notify(dialog, behind)` | a NOTICE | when it is closed |
| `ui::Wait(dialog, step, behind)` | a WAIT, until `step(dialog)` returns true; `step` runs once a frame and may set `dialog.progress` or `dialog.body` | when the work is done |

`behind` draws the title's screen under the dialog (empty: the theme's background alone); a last argument puts the box
over an area of the screen (a tab's panel) instead of the whole screen. Long work runs on a thread of the title's;
`step` asks it whether it is done. `dialog.legend = ui::Point{x, y}` draws the dialog's answers there too, in the
screen's legend row, while the dialog is up. With `dialog.cancellable` a WAIT shows a B hint (`dialog.cancel`, so set it to the
word wanted) and `ui::Wait` returns false when B cancels it. A NOTICE closes on A or B; with `closeWithB = false` only
on A.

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
| `TEXT` | letters and digits, punctuation with shift |
| `EMAIL` | @ . _ - beside the letters, ".com" (e-mail addresses and user names) |
| `URL` | : / . - beside the letters, "https://" and ".com" |
| `NUMBER` | a keypad of digits |
| `IPV4` | a keypad of digits with a dot |

While the keyboard is open, give it every button press: the D-pad or the left stick moves over the keys, A presses the
selected key, B deletes, X types a space (a dot on the address layouts), Y shifts, START enters, BACK cancels, the
triggers move the caret.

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

### Shapes and text

For a title's own pieces in the same style: `FillDown`, `FillAcross`, `FillCorners`, `FillPolygon` (convex), `FillBand`
(an outline of any shape), `FillRounded`, `FillRoundedTop`, `StrokeRounded`, `FillCircle`, `StrokeCircle`, `DrawGlow`;
`DrawText`, `DrawTextInFont`, `DrawShadowedText`, `DrawGlowingText`, `DrawSlantedText`, `MeasureText`, `GetTextHeight`,
`ShortenText`, `WrapText`, `UpperCase`; `MakeColour`, `FadeColour`, `MixColours`, `SmoothStep`, `Approach`. Textures
(a logo) are the canvas's: `canvas::CreateTexture` from 0xAARRGGBB pixels, `canvas::DrawTexture`.

## Leaving for another title

`ui::PlayLaunch("STARTING " + name)` plays XODK Dash's launch animation (a flash, the line, a fade to black) and
returns; then `xodk::title::LaunchTitle` starts the title from the black frame it left.

`xodk::title::LaunchTitle`, `LaunchDisc`, `LaunchDashboard`, `Reboot`, `QuickReboot` (the dashboard again at once, no
boot animation), `ResetConsole` (a reset through the system management controller) and `PowerOff` run the exit steps first
(`xodk::title::AddExitStep`): the gamepad events register theirs, so the USB host is stopped for the next title without
a call of the title's. The canvas stays open, so the last frame stays on screen for the next title's transition
(`video::TakePreviousTitleFrame`). `ui::Close()` stops both, for a title that goes on without the widgets.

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

## Costs

The canvas draws each call at once on the GPU; a widget is a few dozen triangles. The widgets keep nothing between
frames but the state structures the title owns. The two font atlases take about 220 KB of GPU memory while the canvas is
open. A title links only what it calls: the canvas alone pulls in no widgets.
