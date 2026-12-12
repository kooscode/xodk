ui_saves
========

![screenshot](screenshot.png)

A save manager for the sample's own saves (`xodk::console::saves`), built with XODK's widgets (`<xodk/ui/ui.hpp>`,
[`docs/ui.md`](../../../docs/ui.md)): no SDL and no OpenGL. The first run makes three example saves, each with a small file.
- **Left:** a panel with E:'s free and total space, the number of saves and their size, and a meter of how much of E: is used.
- **Right:** the saves as a scrolling list, each with its size.
- **Rename:** the new name is typed on the on-screen keyboard. A save is a folder named from its `SaveMeta.xbx`, so a
  rename opens a save under the new name, copies the files across and deletes the old save, under a wait dialog.
- **Copy** makes "NAME COPY" the same way; **delete** asks first in a warning dialog. Toasts say what was done, and a
  notice names any failure.

**Controls:** up and down move, A renames, X copies, Y deletes, BACK ends the title. On the keyboard: A types, B
deletes, X space, Y shift, START enter, BACK cancel, LT and RT move the caret.

Written for XODK.
