ui_menu
=======

![screenshot](screenshot.png)

A title's start screen made with XODK's widgets (`<xodk/ui/ui.hpp>`, [`docs/ui.md`](../../../docs/ui.md)), drawn on the
canvas and read with gamepad button events: no SDL and no OpenGL.
- The title's name in large glowing text over a column of large box buttons: START, OPTIONS, CREDITS and QUIT. The
  selected one is lit with a sweeping shine.
- A toast names the button chosen; QUIT asks first, in a question dialog.
- The plain theme with an orange accent: a title makes its own look by changing the theme (`ui::SetTheme`), never the
  widgets.

**Controls:** up and down move, A selects. On the question: A quits (the title ends), B stays.

Written for XODK.
