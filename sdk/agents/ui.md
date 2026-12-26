# Building solid UIs with `xodk::ui`

For menus, options, pause screens, save slots, HUD widgets and tools. The API, every widget with its code and the
costs are in [`docs/ui.md`](../docs/ui.md); this is how to use them so a screen holds up on a console. Names in
backticks are relative to `xodk/`.

## XODK UI first

Every menu and tool screen (a title's start menu, options, a pause screen,
save slots, button hints, a tool, a launcher, a 2D title made of menus), on its own or over an OpenGL scene, is built
from XODK UI's widgets ([`docs/ui.md`](../docs/ui.md)), not drawn by hand: tabs, panels, box and round buttons, button
hints, lists, trees, menus, forms, switches, sliders, selectors, radio buttons and choices, progress bars, lamps,
dialogs, text boxes with the on-screen keyboard, scroll views and toasts already work with every controller, at 480p
and 720p, in any theme. Writing a menu, a scrolling list or a keyboard again costs time and comes out worse.

## Best practices

Each was learned on a console or in a screenshot.

1. **Pick the mode.** A screen of its own (a tool, a launcher, a start screen): `ui::Open(theme)`, input from the
   gamepad events (`gamepad::NextButtonEvent`); it waits up to 2 s for the pads plugged in, and `ui::Open(theme, false)`
   shows the first frame at once, the pads set up during the next frames (stalls of about 0.4 s a pad, PERFORMANCE.md
   section 3). It opens at 720p when the console offers it, else 640 x 480; a title that must choose passes its
   preferred modes, `ui::Open(theme, true, {.preferredModes = {canvas::OutputMode::MODE_480P}})` (`docs/ui.md`, "The
   video mode"), and `canvas::SetOutputInsets` keeps the whole screen inside a TV's visible area ("Overscan").
   Menus, options, a pause screen or a HUD over a 3D scene:
   `ui::OpenOverlay(theme)` after the window; the title keeps SDL's input, draws its whole scene first, then
   `ui::BeginFrame()`, the widgets, `ui::EndFrame()`, then its own swap (SDL's renderer: `SDL_FlushRenderer` before
   `BeginFrame`). Over a multisampled window it works the same. `ui::Ask`, `Notify`, `Wait` and `Screen` run frames of
   their own, so over a scene draw a `ui::Dialog` with `ui::DrawDialog` and answer it with `ui::PressDialog`.
   `gl_transitions` and `neon_alley`'s options are the samples.
2. **Start from the closest sample** and change it: `ui_menu` (a start screen), `ui_settings` (options in tabs, as
   forms), `ui_saves` (a save manager), `ui_file_browser` (a tree and launching), `ui_text_editor` (editing lines on the
   keyboard), `ui_network` (addresses, URLs and logins), `ui_fonts` (a TrueType font), `ui_gallery` (every widget),
   `ui_stress` (what breaks layouts).
3. **The look comes from the theme, never from redrawing widgets.** Start from `ui::PlainTheme()`, change its fields
   and pass it to `ui::Open(theme)` (or `ui::SetTheme`): the accent's five shades, the text colours, panel glass and
   button plates, corner radii, glow strength, `flatShading` (one colour a part: no gradients, highlights or fading
   rules; with `glow = 0` a flat look), `textShadows` (off by default), `capitals`, the tabs' label colours, the background (`NONE`, `GRADIENT`,
   `GRID` or `PICTURE` with the title's own art), `scanlines` and `darkSides`, and the font (the built-in Modern DOS
   8x8 and 8x16, the title's TrueType font with `canvas::LoadFontFile`, or its own picture of glyphs with
   `canvas::LoadBitmapFont`). Menu pictures from DDS files stay compressed with `canvas::CreateCompressedTexture`
   (a 256 x 256 DXT1 picture: 32 KB against 256 KB as pixels). A title with a look of its own (metal
   frames, flames in the selected button) names a `drawSurface` function in the theme, which draws panels, dialogs,
   buttons, tabs, selection bars and keys while the widgets keep their layout, labels and input; `buttonFont`,
   `headingFont`, `buttonText` and `litButtonText` set the lettering (`ui_skin` shows all of it). A loaded font is
   sharp only at scale 1: give the larger roles a font loaded at their size (`menuFont` with `menuTextScale = 1`,
   `dialogTitleFont` with `dialogTitleScale = 1`, `buttonFont` with `buttonTextScale = 1`, `treeLabelFont` for a tree's
   large labels). A title without a font
   of its own may use the SDK's Vegur (CC0-1.0; `share/fonts/vegur_regular.otf`, `share/fonts/vegur_bold.otf`,
   `share/fonts/vegur_light.otf`): copied to its disc for
   `canvas::LoadFontFile`, or built in with `#embed` for `canvas::LoadFont`. `ui_menu` (an orange accent), `ui_fonts`
   (Orbitron in every widget), XODK Dash (`DashTheme` in `tools/xodk_dash/screen.cpp`) and `neon_alley`'s options
   (`MakeNeonTheme`) are four looks from one set of widgets. Work the look out with the person, like a 3D title's. When
   a widget cannot do what the screen needs, say so and ask for it in XODK; a hand-drawn copy drifts from the theme.
4. **Immediate drawing, state kept by the title.** Each frame: the input, `ui::BeginFrame()`, back to front,
   `ui::EndFrame()`. The small state structures (`TabsState`, `ListState`, `MenuState`, `FormState`, `ScrollState`,
   `TextBoxState`, `KeyboardState`, `Transition`) live between frames, never as locals of the frame. One part of the
   screen has the focus at a time (a form, its buttons, a list); the title says which and passes the others no
   selection.
5. **Lay out from areas, in logical units.** `ui::GetScreenArea()` is 854 x 480 on a wide screen (720p, or 480p set to
   widescreen) and 640 x 480 on a 4:3 one: lay out from it and from the panels' insides, never from pixels or fixed
   positions. Rows with `ui::Stack`, columns with `ui::SplitColumns` (`{1, 2}` for a label and its control), a control
   centred on its row with `ui::CentreIn` and `ui::GetTextHeight`, `GetSwitchHeight`, `GetSelectorHeight`,
   `MeasureSwitch`, `MeasureSelector`. Content that slides or scrolls stays in its panel (`ui::ClipScope`) and is drawn
   at its own coordinates (`ui::OffsetScope`, `ui::BeginScroll`).
6. **Fit every piece of text one way.** `ui::FitText` tries the scale, then wraps, then shortens with "..", as the
   widgets fit their own labels; never cut strings by hand (text is UTF-8: a byte cut breaks a letter). Keep words on
   screen short and plain, in the theme's capitals; names from the drives or the player go in a `ui::AsWrittenScope`.
7. **Use the widget made for the job.** Settings: describe them once as `ui::Field`s pointing at the title's values,
   `ui::DrawForm` and `ui::PressForm` draw and answer them, and `PAST_END` hands the focus to the buttons below. Long
   lists: `ui::BeginList` (it scrolls, slides its bar, shortens). A grid or controls side by side: `ui::PressFocus`
   with the controls' rectangles, `ui::DrawFocusRing` for one with no highlight of its own. A page taller than its
   panel: `ui::BeginScroll` with `ui::ScrollToShow` for the focused part. Tabs: `ui::PressTabs`, contents sliding in
   with `ui::GetTabSlide`. Values: `DrawSwitch` (on and off), `DrawSelector` (named choices, an amber colour for a
   warning), `DrawSlider` (a range, its value beside it). A line of mixed styles: `ui::TextRun`s with `DrawRuns`.
8. **Always say what the buttons do.** A hints row at the bottom names every button the screen takes, with the
   widgets' own hints where they have them (`ui::GetTabsHint`, `GetKeyboardHints`, `GetDialogHints`) and
   `ui::ArrowGlyph` for D-pad directions. Questions are dialogs (`QUESTION`, `WARNING` for what cannot be undone),
   results are toasts or `NOTICE`s, slow work is a `WAIT` with progress, and leaving plays `ui::PlayLaunch`.
9. **Other languages.** Text is UTF-8: loaded fonts draw Central European, Greek and Cyrillic letters (the built-in
   fonts Latin-1 only). The widgets' own words (YES, NO, OK, the keyboard's keys and hints) go through
   `ui::SetTranslator`, from an INI file's section with `ui::MakeIniTranslator`; `ui::Translate` takes the title's
   own words through it too.
10. **Motion that helps, briefly.** `ui::Transition` (0.15 to 0.3 s) for a panel coming in or a value changing; the
    tabs' slide and the dialogs' entry are built in. A screen that does not animate pays nothing.
11. **Measure, and keep it cheap.** `ui::GetFrameStatistics()` gives the last frame's draws, vertices and CPU time and
    `ui::DrawDebugOverlay()` shows it while working (PERFORMANCE.md section 8 has the costs of whole screens on a
    console: a menu about 1.3 ms of CPU and 0.9 ms of GPU, 1 400 glyphs of text 1.6 ms of CPU, a near full-screen
    panel 1.5 ms of GPU fill). Over a 3D scene keep in-game widgets small (hints, a short menu), open full-screen
    panels when the scene can afford them. The widgets allocate nothing in a steady frame, so keep the title's part so
    too: `ui::Hint`, `StatusLine`, `TreeNode` and `Dialog` hold their words as strings, and one with a text over 10
    characters allocates each time it is made, so make the ones that do not change once (`static const`, tree rows
    made again only when a folder opens); a braced list straight into `DrawHints`, `DrawStatus`, `DrawTabs`,
    `DrawChoices` or `DrawMenu` builds no vector; numbers go into a `char` buffer with `snprintf`, not joined
    strings; `ui::FitText` returns a kept result, so bind it to a `const &`; a legend from the keyboard's or a dialog's
    hints fills a kept list (`ui::GetKeyboardHints(keyboard, hints)`, `GetDialogHints(dialog, hints)`). Check with an allocation count over a
    few seconds after the screen settles (docs/ui.md, "Costs").
12. **Test it like a player.** Screenshot every screen at 480p and 720p (`bin/xodk screenshot`), drive it with
    `bin/xodk pad` (space presses about a second apart in xemu, where presses get lost), and check long names, 0 and
    999, narrow panels and many tabs as `ui_stress` does; `ui::DrawDebugBounds(rects)` outlines the layout's
    rectangles. A controller plugged in while a title runs is set up during its frames (about 0.8 s, PERFORMANCE.md
    section 3); pads plugged in before the start cost nothing.
