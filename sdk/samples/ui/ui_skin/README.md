ui_skin
=======

![screenshot](screenshot.png)

XODK's widgets in a title's own look: riveted steel plates, a selected button with rolling embers, and the title's own
lettering ([`docs/ui.md`](../../../docs/ui.md), "A title's own look"). The widgets keep their layout, labels and input;
only what they are drawn with changes.
- **Surfaces:** the theme names a function (`Theme::drawSurface`) that draws panels as plates with cut corners and
  rivets, box buttons as bevelled plates, and the lit button and the list's selection bar with embers. It returns false
  for tabs and keys, which stay the theme's.
- **Lettering:** a bitmap font (`canvas::LoadBitmapFont`) from `assets/lettering.png`, which the build compresses into
  a DDS file (`XODK_TEXTURES`) that stays compressed on the GPU. It is loaded three times: for text, for the title,
  and with a wider gap between letters for the buttons (`Theme::buttonFont`). `buttonText` and `litButtonText` colour
  the buttons' labels, and `hideMenuChevron` leaves out the menu's chevron.
- **Embers:** a noise picture made and compressed at start (`canvas::CreateCompressedTexture`), set to repeat
  (`canvas::SetTextureWrap`) and scrolled through `canvas::DrawGeometry`'s texture coordinates, added in two layers.

`make_lettering.py` drew the lettering and wrote `lettering.hpp`, the table of where each glyph is; run it again only
to change the lettering.

**Controls:** up and down move, left and right switch between the menu and the list, BACK ends the title.

Written for XODK. Lettering drawn from Orbitron (Copyright 2018 The Orbitron Project Authors,
[OFL-1.1](assets/OFL.txt), github.com/google/fonts at 8b0a1d0).
