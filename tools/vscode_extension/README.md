# XODK for VS Code

Debug XODK titles on original Xbox consoles and in xemu through OXOS's debugger (`oxos_gdb`), from one place.

- **XODK Consoles** (in Run and Debug): the consoles on the network (XODK Dash and OXOS's debugger answer on UDP 2161),
  the xemus `xodk xemu setup` made, and consoles added by hand (a debug IP, `NAME.local`, a serial bridge's
  `localhost:2159`). Each shows what runs, its video mode (480p, 720p, 1080i...), its debugger, its kernel and, while XODK Dash runs, its Titles: each title
  folder (the deploy folder marked (Deploy Target)), its titles by path, and their XBEs. Click one to make it the active
  console (the status bar shows it). It works with no folder open.
- **On a console:** Attach, Attach (no symbols) (any title, a retail one too: registers, threads, the call stack,
  disassembly, memory, gdb commands in the Debug Console), Deploy & Launch, Launch XBE..., Start XODK Debug Dash,
  Show activity, Screenshot, Reboot, Power Off (an xemu: Start Xemu, Power Off); on a title or an XBE: Launch; on a dev build in the deploy folder: Delete too;
  on another title folder: Set as Deploy Folder. One action at a time per console: another one
  waits until the first ends.
- **Virtual Controller** (on a console or a running xemu, its game-pad button, or the command palette): one panel with an
  Xbox pad that drives the active console and follows it when another is made active (an xemu's port 1, or a real
  console's port 1 to 4 through OXOS's remote pad, as for an xemu started without the virtual pad): click and hold the buttons, drag the sticks, slide the triggers, or use keys while the panel has
  focus (Enter START, Space A, WASD the left stick, arrows the right stick, TFGH or the numpad the d-pad). Buttons at the
  top take a screenshot, restart the console or switch it off (an xemu is stopped). It uses the virtual pad `xodk xemu start` makes
  (Linux, with write access to `/dev/uinput`; setting `xodk.xemuVirtualPad`, on by default, which leaves port 1 to it).
  Real consoles follow once OXOS's debugger takes pad input.
- **Debugger off:** a console whose XODK Dash answers with OXOS's debugger turned off (OXOS ships it off) shows "debugger
  off" and an Enable Debugger button: it turns `oxos_gdb` on through the dash and restarts the console.
- **+ Add a console:** on the network, or on a serial port of this PC (the extension runs the bridge and shows the serial
  log). Serial has so far been tried only on a Modxo modchip's serial port.
- **Debug over a serial port…:** per console, for titles that hold the network card for themselves; gdb goes through the
  serial port you pick, files still over the network.
- **Stop or detach:** while a session runs, the debug toolbar has **Stop the title** (gdb detaches and XODK Debug Dash
  replaces the title) and **Detach** (the title keeps running). The red Stop button stops a title F5 launched and only
  detaches from one you attached to.
- **F5:** a launch configuration of type `xodk` builds the open title's debug version (`make XODK_DEBUG=yes`), sends it
  to the active console, which starts it waiting for gdb, and attaches gdb with the title's symbols. `make vscode` in a
  title writes it.

Needs the C/C++ extension (`ms-vscode.cpptools`), `gdb-multiarch`, Python 3, and for titles the XODK SDK. Install:
`code --install-extension vscode_extension/xodk.vsix` (in the SDK zip). The SDK's `docs/debugging.md` has the rest.

MIT licence.
