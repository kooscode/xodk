ui_settings
===========

![screenshot](screenshot.png)

A title's options screen made with XODK's widgets (`<xodk/ui/ui.hpp>`, [`docs/ui.md`](../../../docs/ui.md)), drawn on
the canvas and read with gamepad button events: no SDL and no OpenGL. Rows are chosen with the selection bar, under four
tabs:
- **VIDEO:** RESOLUTION as choices (480P, 720P) and WIDESCREEN as radio buttons (ON, OFF).
- **AUDIO:** MUSIC and EFFECTS volumes as bars, in steps of 10%.
- **CONTROLS:** VIBRATION and INVERT Y as radio buttons.
- **PROFILE:** the player's NAME in a text box, typed on the on-screen keyboard.

APPLY and RESET at the bottom of the panel: APPLY keeps the settings and shows a notice, RESET puts back the settings last
applied. Leaving with changes not applied asks first. The sample keeps the settings in memory only; a title would save
them (`xodk::runtime::files::ini` or `json`, [`docs/files.md`](../../../docs/files.md)).

**Controls:** LT and RT switch tabs, up and down move, left and right change a setting (or choose APPLY or RESET), A
selects (opens the keyboard on NAME), BACK ends the title. On the keyboard: A types, B deletes, X space, Y shift, START
enter, BACK cancel, LT and RT move the caret.

Written for XODK.
