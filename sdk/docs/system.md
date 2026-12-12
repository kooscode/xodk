# Drives and saves

## D: is the title's own folder

- Before `main`, XODK links D: to the folder the XBE was loaded from, whatever started it: a dashboard, a launcher, a
  debugger, or the kernel starting it as the dashboard (which maps no D:).
- A title started from the disc keeps D: as the disc.
- Its own files are read as `D:\music\track.ogg`.
- Paths, `<fstream>` and `<filesystem>` on the console: [porting](porting.md).

## Disc images

`make iso` builds a disc image of the title that xemu or an ISO launcher can mount, in `build/<XODK_TITLE>/`:
`<XODK_TITLE>.iso` and, beside it, `default.xbe`, XODK's ISO launcher carrying the title's ID, name and picture. Copy the folder to the console's disk;
starting it mounts the image as the console's disc and starts the title from it, with D: the disc. It needs a kernel with
a virtual disc device, as OXOS's (`\Device\CdRom1`); on a stock kernel the launcher says so.

- `xodk isonator` does the same for other images and extracted titles (`--help`; `tools/isonator/README.md`).
- Titles that start images themselves (menus, launchers) use `xodk/title/title.hpp`:
  `MountDiscImage("F:\titles\Title\Title.iso")`, then `LaunchDisc()`; `UnmountDiscImage()` gives the drive back. Each
  returns a `DiscImageResult` (`DescribeDiscImageResult` names it): `NO_DEVICE` on a kernel without the device.
- A split image (`Title.1.iso`, `Title.2.iso`, for FATX's 4 GB file limit) is mounted by its first part.
- `CheckDisc()` returns what is in the DVD drive: `TITLE`, `DVD_MOVIE`, `UNKNOWN_DISC` (an audio CD or a PC disc),
  `NO_DISC`, `NOT_READY`, `UNREADABLE` or `READ_ERROR`. If it returns `TITLE`, `LaunchDisc()` launches it.

## Starting a title with a way back

A menu that starts tools (a boot manager, a launcher) starts them with `title::LaunchTitleAndReturn(path, data)`
instead of `LaunchTitle`: the menu's own path goes along, in the launch data page's spare room, so `data`'s
`LAUNCH_DATA_BYTES` stay the title's. The title started reads it with `title::GetCallerPath()` (empty when anything else
started it: the kernel at power-on, a dashboard, `LaunchTitle`) and goes back with `title::ReturnToCaller()`, which runs
the exit steps and starts the caller, or the dashboard when there is no caller or its file is gone. Every other launch
clears the caller, so a title never finds an old one.

```cpp
// At the end of a tool: back to the menu that started it, or on to the dashboard.
xodk::title::ReturnToCaller();
```

## The last frame, from one title to the next

When an XODK title that draws with the GPU (OpenGL, SDL's renderer, `xodk::graphics::gpu`) starts another title or
the dashboard, its last frame stays on screen through the reboot, in the block the kernel keeps for the next title, as
the stock dashboard does, as long as the GPU still runs when it calls `title::LaunchTitle` (keep the window, the
OpenGL context or `gpu::Initialize` up until then). Titles that set a video mode free it. SDL windows, OpenGL contexts and the GPU keep the
picture on screen until their first frame, so a title starts without a black screen in between.

To play a transition from it (`gl::SetPreviousTitleScreen`, [OpenGL](opengl.md)) or use it otherwise, take it
before `video::SetMode` or SDL's window:

```cpp
xodk::graphics::video::PreviousTitleFrame previous;
if (xodk::graphics::video::TakePreviousTitleFrame(&previous)) {
    // previous.pixels, .pitch, .width, .height, .bitsPerPixel (32: BGRA bytes; 16: R5G6B5)
}
// ... once the title's own frames show and the texture is made:
xodk::graphics::video::ReleasePreviousTitleFrame();
```

`SetMode(..., StartPicture::KEEP)` copies it into the new framebuffer instead, for a start with no black in between.

## Saves

Saves go where the dashboard looks, so its memory screen lists them under the title's name and can delete them
(`xodk/console/saves.hpp`):

```
E:\UDATA\<title ID>\           eight hexadecimal digits: XODK_TITLE_ID in the Makefile
    TitleMeta.xbx              the title's name (XODK_TITLE)
    <save>\                    one folder per save
        SaveMeta.xbx           the save's name, as the dashboard shows it
        ...                    the title's files
```

- `XODK_TITLE_ID := XO-001`: two letters and a number, or eight hexadecimal digits.
- Titles without one share FFFF0002; the build warns.
- The samples use XO-001 to XO-099, XODK's tests XO-901 and up: pick other IDs.
- `xodk::console::saves::OpenSave("Profile", &folder)` makes or opens a save and gives its folder; `DeleteSave` deletes one.

SDL does the same:

| Call | Is |
|---|---|
| `SDL_GetPrefPath(organisation, application)`, `SDL_OpenUserStorage(organisation, application, 0)` | the save named `application` |
| `SDL_GetStorageSpaceRemaining` | E:'s free space |
| `SDL_GetUserFolder` | the title's folder |
| `SDL_GetBasePath`, `SDL_OpenTitleStorage` | the title's own folder, `D:\` |

Sample: `samples/system/saves`.
