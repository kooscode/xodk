# XODK isonator

XODK's ISO launcher: a `default.xbe` that sits next to the ISO file and will mount the ISO and launch the title on ISO
compatible kernels like OXOS.

```
My Title/
    My Title.iso     the disc image (XISO; My Title.1.iso + My Title.2.iso with --split)
    default.xbe      the launcher, carrying the title's ID, name, regions, version and title image
```

Starting `default.xbe` mounts the image beside it as the console's disc (`\Device\CdRom0`) and starts the title on it, as a
disc in the drive starts. The title sees D: as the disc and keeps its own saves (its own title ID).

## Making them

- A title of your own: `make iso` makes `build/<XODK_TITLE>/` (spaces as underscores). Copy the folder to the console's
  disk, or send it with `bin/xodk deploy build/My_Title --name NAME --no-wait`, which starts it.
- Other images or extracted titles: `bin/xodk isonator SOURCES` (`--help` lists the options):

| Command | Does |
|---|---|
| `xodk isonator "extracted/My Title" -o titles` | an XISO of an extracted title and its launcher in `titles/My Title/` |
| `xodk isonator "titles/My Title/My Title.iso"` | the launcher beside an image you have |
| `xodk isonator titles/` | every title folder or image in `titles/` |
| `xodk isonator images/ --own-folder` | each loose image into a folder of its own (each needs one) |
| `xodk isonator --info images/` | what each image holds |

- `--split` cuts an image over 4 GB in two for a FATX disk; exFAT takes one file. `--verify` reads a built image back.
- Running it again replaces its own launchers (and those of OXOS's ISO launcher before it), never a title's own
  `default.xbe` without `--force`.
- Use images of discs you own.

## The launcher

This folder is its source, built inside the SDK by XODK's `make isonator` into `isonator_launcher.xbe`, the template the
tool stamps. Which image it starts: the first line of `D:\iso.txt` beside it, if there is one (an image, a folder holding
one, or `none` to unmount and start the dashboard), else the best image in its own folder (a whole or first-part .iso,
then a .cci). It touches the screen only to say what went wrong. Titles do the same with `xodk::title::MountDiscImage` and
`LaunchDisc` ([`docs/system.md`](../../docs/system.md)).
