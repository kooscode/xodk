ui_network
==========

![screenshot](screenshot.png)

A network set-up and server connect screen made of XODK's widgets (`<xodk/ui/ui.hpp>`, [`docs/ui.md`](../../../docs/ui.md)),
drawn on the canvas and read with gamepad button events: no SDL and no OpenGL. It is a simulation: it changes no
settings and opens no connection.
- **CONSOLE:** DHCP or STATIC as choices; the address, mask and gateway rows, shown for STATIC, are typed on the IPv4
  keypad and kept only when `network::ParseAddress` reads them.
- **SERVER:** the URL on the URL keyboard, the port on the number keypad (1 to 65535).
- **ACCOUNT:** the login on the e-mail keyboard, the password on the text keyboard, shown as stars.
- **CONNECT:** three lamps (network, server, login) wait and light one by one over three seconds with a progress bar,
  then a notice. An empty login or password fails the login lamp, and the notice says what is missing.

**Controls:** up and down move, left and right (or A) change the mode, A types into a row or connects, BACK ends the
title. On the keyboard: A types, B deletes, X space (a dot on the IPv4 keypad), Y shift, START enter, BACK cancel, LT and RT
move the caret.

Written for XODK.
