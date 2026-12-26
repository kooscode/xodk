# Pictures of the profile view

The profiler guide (`sdk/docs/profiler.md`) and the eight `sdk/samples/perf_profiler` READMEs show pictures of the
profile view. This folder makes them from the captures shipped with the samples, without VS Code or a console:

- `render.js` draws nothing itself. It runs the view's own page (`profile_view.ts`) in jsdom with
  a canvas, on one `.xprof` capture, and writes each canvas the view draws as a PNG: the timeline, the flame graph,
  the NV2A pipeline panel, the histograms and the memory pie.
- `make_pictures.py` runs it on every sample's `captures/before.xprof` and `captures/after.xprof`, stacks crops of
  those canvases into `view_before.png` and `view_after.png` in the sample's folder, and makes
  `sdk/docs/images/profiler_view.png`. It adds the dark background, the grey caption strips and the orange numbers.

## Setting up

Node, the TypeScript compiler (`tsc`) and Python with Pillow, then in this folder:

```sh
npm install --no-save jsdom @napi-rs/canvas @types/node
```

The packages stay in this folder's `node_modules/`, which git ignores. They are not part of the extension.

## Making the pictures

```sh
python3 tools/profile_view_pictures/make_pictures.py                 # every sample and the guide
python3 tools/profile_view_pictures/make_pictures.py nv2a_pipeline   # one sample
```

The canvases land in `build/profile_view_pictures/`, one folder a capture, with a `view.json` that holds the text
of the summary panel and the tables.

Run it after a change to the view's drawing or to a shipped capture. Then look at each picture: a number sits at a
fixed place on its crop, so when a row moves, move the number in the `FIGURES` table of `make_pictures.py` and check
that the matching line of the sample's README still describes it.

## Hover boxes

A crop can show the view's hover box, the text a person sees with the mouse over something. In `FIGURES`, the last
argument of `R()` is the start of that text: `R("audio_thread", "before", "zoom", "audio: SDL mix")` moves the mouse
over the first `audio: SDL mix` span that starts inside the window, so the box shows that span's whole time. Start it
with `flame:` to hover a bar of the flame graph instead, and with `^` to draw the box above the mouse, where it hides
less of the row. `render.js` takes the same text, without the `^`, as `--hover`, and writes what the box said to
`view.json`. When no row has hover text that starts that way it stops with an error, so a renamed span fails loudly.

## What it cannot do

The summary panel, the tables, the call tree and the extension's Profiler form are HTML, not canvases, so they
are not in the pictures; the docs show the tool's text output, or describe the form, instead. A picture of the whole VS Code window needs VS Code.
