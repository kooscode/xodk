ui_fonts
========

![screenshot](screenshot.png)

A TrueType font loaded and used by every widget: Orbitron (`assets/orbitron.ttf`) loaded with `canvas::LoadFontFile` at
12, 24 and 40 units, shown beside the canvas's two built-in fonts, Modern DOS 8x8 and 8x16. The tabs, box buttons, list,
status block, hints and dialog draw in the theme's font, sized and lined up by its height; A switches it between
Orbitron and Modern DOS and nothing else changes ([`docs/ui.md`](../../../docs/ui.md), "Fonts").

**Controls:** A switches the widgets' font, Y shows a dialog, LT and RT switch tabs, up and down move in LEVELS, BACK
ends the title.

Written for XODK. Font: Orbitron (Copyright 2018 The Orbitron Project Authors, [OFL-1.1](assets/OFL.txt),
github.com/google/fonts at 8b0a1d0), in the disc's `assets` folder.
