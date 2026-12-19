memory_units
============

![screenshot](screenshot.png)

Memory units, through `console::memory_units` (`<xodk/console/memory_units.hpp>`):
- `ListMemoryUnits` lists the units plugged in, every frame: it sends the units nothing and never waits, so a unit whose
  size has not been read yet shows "size not read yet";
- A on a unit reads its size (`ReadCapacity`) and lists the top of its FATX volume (`ListDirectory`);
- A on a folder lists it, A on a file reads it (`ReadFile`, at most 64 KiB) and shows its first 64 bytes; above the
  limit, `ReadFile` gives TOO_LARGE with the file's size;
- a failed listing shows the driver's account of it (`LastFailure`) and anything unusual it found on the unit
  (`LastNote`).

The memory unit driver is registered (`memory_units::Start`) after `input::usb::Start` and before `gamepad::Start`, whose
hub walk finds the units already plugged in. The calls that talk to a unit wait for its answers, so they run only when a
button asks for them, never every frame.

Controls: D-pad up and down choose, A opens a unit, a folder or a file, B goes back up. The screenshot is from xemu, with
the test unit of `tests/memory_units` in front port 2 (xemu has no controller slot to report).
