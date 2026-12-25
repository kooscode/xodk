ui_gallery
==========

![screenshot](screenshot.png)

Every one of XODK's widgets (`<xodk/ui/ui.hpp>`, [`docs/ui.md`](../../../docs/ui.md)) on one screen, in the plain theme,
drawn on the canvas and read with gamepad button events: no SDL and no OpenGL.
- **Left:** a panel with a heading, four status lamps (on, waiting, failed, off), a divider, a section and two meters.
- **WIDGETS tab:** round buttons with letters (the controller's A, B, X, Y, BLACK, WHITE) and with shapes, a player's
  transport controls as pills, a larger one,
  pills, arrow pills, switches, a selector, radio buttons, choices, box buttons, a progress bar, a sweeping bar and a
  busy spinner for work of unknown length, and a slider, in a scroll view (`ui::BeginScroll`) that keeps the focused control in view. The D-pad moves the focus to the nearest control
  that way (`ui::PressFocus`); the selector shows it with `ui::DrawFocusRing`.
- **TREE tab:** a tree of folders and files that open and close, with notes and sizes.
- **DIALOGS tab:** the four dialog kinds: a question, a notice, a wait and a destructive question.
- **TEXT tab:** a text box typed on the on-screen keyboard (the same layouts as SDL's), and a toast when enter keeps
  the name.

**Controls:** LT and RT switch tabs, the D-pad moves, left and right set the slider and the selector, A selects (opens a folder, shows the next dialog, opens the
keyboard), X switches the theme between shaded and flat widgets (`flatShading`, with `glow` 0), Y switches the
shadows under the widgets' prominent text (`textShadows`), BACK ends the title. On the keyboard: A types, B deletes, X space, Y shift, START enter, BACK cancel, LT and RT
move the caret.

Written for XODK.
