ui_text_editor
==============

![screenshot](screenshot.png)

A text editor's screens, built with XODK's widgets (`<xodk/ui/ui.hpp>`, [`docs/ui.md`](../../../docs/ui.md)): no SDL and
no OpenGL. Its files are examples kept in memory: it reads and writes no file on the console.

- **Files:** four example files (`settings.ini`, `controls.ini`, `server.ini`, `notes.txt`) with their sizes.
- **Editor:** the file's lines with their numbers, sections in the accent colour and comments dim, long lines shortened.
  A line is edited in a text box on the on-screen keyboard. An asterisk after the file's name marks unsaved changes.
- **Saving** asks first, then keeps the changes in memory until the sample ends.

**Controls:** on the file list, up and down move, A opens, BACK ends the title. In the editor, up and down move, A edits
the line, X adds a line below it, Y deletes it (after asking), START saves, B goes back to the file list (asking first
when there are unsaved changes). On the keyboard: A types, B deletes, X space, Y shift, START enter (keeps the line),
BACK cancel (puts it back), LT and RT move the caret.

Written for XODK.
