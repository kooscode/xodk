#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Makes the pictures of the profile view that the profiler guide and the perf_profiler samples show.

For each sample's shipped captures (captures/before.xprof and after.xprof) this runs render.js, which draws the
view's own canvases outside VS Code, then stacks crops of them into view_before.png and view_after.png in the
sample's folder, and makes sdk/docs/images/profiler_view.png for the guide. The crops are the view's drawing,
unchanged; this script adds only the dark background the view has in VS Code, the grey caption strips and the
orange numbers the READMEs explain. Run it again after a change to the view or to a capture, look at each picture,
and move a number that no longer sits on what its README line describes (the tables below).

    make_pictures.py [SAMPLE ... | guide]      every sample and the guide when none is named

Needs node, tsc, Pillow, and jsdom and @napi-rs/canvas in this folder: see README.md."""
import concurrent.futures
import json
import pathlib
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SAMPLES = ROOT / "sdk" / "samples" / "perf_profiler"
WORK = ROOT / "build" / "profile_view_pictures"
WIDTH = 1040
BACK = (31, 31, 31)
STRIP = (48, 48, 48)
MARK = (255, 170, 0)
# The stretch of the timeline each sample's zoomed crop shows, in milliseconds (a sample not listed has none). A crop
# that needs another stretch names it itself with R().
ZOOMS = {"cpu_hot_function": (1000, 1110), "draw_calls": (1000, 1110), "gpu_overdraw": (1000, 1110),
         "audio_thread": (1000, 1200), "cache_misses": (1000, 1110),
         "nv2a_pipeline": (1000, 1110)}


def font(names, size):
    for name in names:
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            continue
    return ImageFont.load_default()


BOLD = font(["Inter-Bold.otf", "DejaVuSans-Bold.ttf"], 12)
CAPTION = font(["Inter-SemiBoldItalic.otf", "DejaVuSans-Oblique.ttf"], 12)


JOBS = set()


def R(sample, state, zoom=None, hover=None):
    """The render folder of a capture drawn at a zoom (milliseconds, or "zoom" for the sample's ZOOMS entry), with the
    mouse over the first thing whose hover text starts with hover ("flame:" first for the flame graph, and "^" first
    to draw the hover box above the mouse, where it hides less); the render runs once however many crops use it."""
    if zoom == "zoom":
        zoom = ZOOMS[sample]
    JOBS.add((sample, state, tuple(zoom) if zoom else None, hover))
    return folder_name(sample, state, zoom, hover)


def folder_name(sample, state, zoom, hover):
    name = f"{sample}_{state}"
    if zoom:
        name += "_zoom" if tuple(zoom) == ZOOMS.get(sample) else f"_{zoom[0]:g}_{zoom[1]:g}"
    return name + ("_hover" if hover else "")


def render(sample, state, zoom, hover):
    """One run of render.js; its canvases are transparent, so each is put on the view's dark background."""
    folder = WORK / folder_name(sample, state, zoom, hover)
    command = ["node", str(HERE / "render.js"), str(SAMPLES / sample / "captures" / f"{state}.xprof"), str(folder),
               "--width", str(WIDTH)]
    if zoom:
        command += ["--zoom", str(zoom[0]), str(zoom[1])]
    if hover:
        command += ["--hover", hover.lstrip("^")]
    subprocess.run(command, check=True, capture_output=True)
    if hover and hover.startswith("^"):
        view = json.loads((folder / "view.json").read_text())
        view["hover"]["above"] = True
        (folder / "view.json").write_text(json.dumps(view, indent=1))
    for path in folder.glob("*.png"):
        if path.stem.endswith("_d"):
            continue
        image = Image.open(path).convert("RGBA")
        back = Image.new("RGBA", image.size, BACK + (255,))
        back.alpha_composite(image)
        back.convert("RGB").save(folder / f"{path.stem}_d.png")


TIP_FONT = font(["Inter-Regular.otf", "DejaVuSans.ttf"], 12)


def hover_box(draw, left, top, hover):
    """The view's hover box where the mouse was (12 px right of it and 14 px below, as the view puts it), wrapped to the
    picture's width; the text is the view's own."""
    words, lines, line = hover["text"].split(" "), [], ""
    for word in words:
        if line and draw.textlength(line + " " + word, font=TIP_FONT) > WIDTH - 260:
            lines.append(line)
            line = word
        else:
            line = (line + " " + word).strip()
    lines.append(line)
    width = max(draw.textlength(text, font=TIP_FONT) for text in lines) + 16
    x = min(left + hover["x"] + 12, WIDTH - width - 4)
    y = top + hover["y"] + 14 if not hover.get("above") else top + hover["y"] - 14 - (8 + 16 * len(lines))
    draw.rectangle((x, y, x + width, y + 8 + 16 * len(lines)), fill=(37, 37, 38), outline=(110, 110, 110))
    for index, text in enumerate(lines):
        draw.text((x + 8, y + 4 + 16 * index), text, font=TIP_FONT, fill=(220, 220, 220))
    draw.polygon([(left + hover["x"], top + hover["y"]), (left + hover["x"], top + hover["y"] + 14),
                  (left + hover["x"] + 4, top + hover["y"] + 10), (left + hover["x"] + 9, top + hover["y"] + 10)],
                 fill=(255, 255, 255), outline=(0, 0, 0))


def figure(out, parts, callouts):
    import json
    crops = []
    for path, box, caption in parts:
        image = Image.open(WORK / path).convert("RGB")
        if box:
            box = (box[0], box[1], min(box[2], image.size[0]), min(box[3], image.size[1]))
            image = image.crop(box)
        crops.append((image, box or (0, 0), caption))
    height = sum(image.size[1] + 24 + 6 for image, _, _ in crops)
    sheet = Image.new("RGB", (WIDTH, height), BACK)
    draw = ImageDraw.Draw(sheet)
    tops = []
    y = 0
    hovers = []
    for (path, _, _), (image, box, caption) in zip(parts, crops):
        draw.rectangle((0, y, WIDTH, y + 23), fill=STRIP)
        draw.text((10, y + 5), caption, font=CAPTION, fill=(210, 210, 210))
        y += 24
        left = (WIDTH - image.size[0]) // 2 if image.size[0] < WIDTH else 0
        sheet.paste(image, (left, y))
        tops.append((left - box[0], y - box[1]))
        view = WORK / pathlib.Path(path).parent / "view.json"
        hover = json.loads(view.read_text()).get("hover") if view.exists() else None
        if hover and pathlib.Path(path).name.startswith(hover.get("canvas", "canvas") + "_"):
            hovers.append((left - box[0], y - box[1], hover))
        y += image.size[1] + 6
    for left, top, hover in hovers:
        hover_box(draw, left, top, hover)
    for part, x, y, number in callouts:
        cx, cy = tops[part][0] + x, tops[part][1] + y
        draw.ellipse((cx - 11, cy - 11, cx + 11, cy + 11), fill=BACK)
        draw.ellipse((cx - 9, cy - 9, cx + 9, cy + 9), fill=MARK)
        label = str(number)
        width = draw.textlength(label, font=BOLD)
        draw.text((cx - width / 2, cy - 7), label, font=BOLD, fill=(0, 0, 0))
    sheet.save(out, optimize=True)
    print(out.relative_to(ROOT), sheet.size)


# Each picture: its file, the crops it stacks (render folder and canvas, the box cut from it, the caption), and the
# numbers on it (which crop, x and y in that canvas, the number).
T = "canvas_d.png"
F = "flameCanvas_d.png"
N = "nv2aCanvas_d.png"

FIGURES = {
    # The samples below repeat the same frame over and over, so the same window of time (ZOOMS) is the same place in
    # both captures: each after picture puts the before window over the after one, at the same zoom.
    "cpu_hot_function": [
        ("view_before.png", [
            (R("cpu_hot_function", "before", "zoom", "^waves") + "/" + T, (0, 0, 1040, 172),
             "Before: 110 ms (three frames), the mouse on a waves span"),
            (R("cpu_hot_function", "before", None, "^flame:(anonymous namespace)::UpdateWaves") + "/" + F, (0, 0, 1016, 128),
             "Before: flame graph of the whole capture's CPU samples (width is time), the mouse on UpdateWaves")],
         [(0, 432, 32, 1), (0, 720, 126, 2), (1, 232, 71, 3), (1, 112, 87, 4)]),
        ("view_after.png", [
            (R("cpu_hot_function", "before", "zoom") + "/" + T, (0, 0, 1040, 140), "Before: 110 ms from 1000 ms"),
            (R("cpu_hot_function", "after", "zoom", "^waves") + "/" + T, (0, 0, 1040, 140),
             "After: the same 110 ms at the same zoom, the mouse on a waves span"),
            (R("cpu_hot_function", "after", None, "^flame:(anonymous namespace)::UpdateWaves") + "/" + F, (0, 0, 1016, 128),
             "After: flame graph of the whole capture, the mouse on UpdateWaves")],
         [(0, 432, 32, 1), (0, 720, 126, 2), (1, 312, 32, 3), (1, 745, 100, 4), (2, 820, 71, 5)]),
    ],
    "draw_calls": [
        ("view_before.png", [
            (R("draw_calls", "before", "zoom", "^crates") + "/" + T, (0, 0, 1040, 156),
             "Before: 110 ms (three frames), the mouse on a crates span"),
            (R("draw_calls", "before", (1019.5, 1025.5), "^draw:") + "/" + T, (0, 0, 1040, 156),
             "Before: the first 6 ms of a crates span, the mouse on one draw's tick"),
            (R("draw_calls", "before") + "/" + N, (0, 0, 1016, 150), "Before: NV2A pipeline panel, the costliest call site")],
         [(0, 366, 18, 1), (0, 760, 126, 2), (0, 226, 146, 3), (1, 226, 146, 4), (2, 500, 14, 5)]),
        ("view_after.png", [
            (R("draw_calls", "before", "zoom") + "/" + T, (0, 0, 1040, 155), "Before: 110 ms from 1000 ms"),
            (R("draw_calls", "after", "zoom", "^crates") + "/" + T, (0, 0, 1040, 155),
             "After: the same 110 ms at the same zoom, the mouse on a crates span"),
            (R("draw_calls", "after") + "/" + N, (0, 0, 1016, 150), "After: NV2A pipeline panel")],
         [(0, 366, 18, 1), (0, 226, 146, 2), (1, 372, 18, 3), (1, 665, 100, 4), (1, 226, 146, 5), (2, 500, 14, 6)]),
    ],
    "gpu_overdraw": [
        ("view_before.png", [
            (R("gpu_overdraw", "before", "zoom") + "/" + T, (0, 0, 1040, 168), "Before: 110 ms (three frames)"),
            (R("gpu_overdraw", "before", "zoom", "GPU for frame") + "/" + T, (0, 0, 1040, 111),
             "Before: the same 110 ms, the mouse on a frame's GPU bar"),
            (R("gpu_overdraw", "before") + "/" + N, (0, 0, 1016, 150), "Before: NV2A pipeline panel, the costliest call site")],
         [(0, 470, 18, 1), (0, 760, 52, 2), (0, 610, 82, 3), (0, 610, 160, 4), (1, 330, 52, 5), (2, 720, 14, 6),
          (2, 440, 112, 7)]),
        ("view_after.png", [
            (R("gpu_overdraw", "before", "zoom") + "/" + T, (0, 0, 1040, 110), "Before: 110 ms from 1000 ms"),
            (R("gpu_overdraw", "after", "zoom", "GPU for frame") + "/" + T, (0, 0, 1040, 111),
             "After: the same 110 ms at the same zoom, the mouse on a frame's GPU bar"),
            (R("gpu_overdraw", "after") + "/" + N, (0, 0, 1016, 150), "After: NV2A pipeline panel")],
         [(0, 470, 18, 1), (0, 760, 52, 2), (1, 372, 18, 3), (1, 226, 52, 4), (2, 720, 14, 5)]),
    ],
    "audio_thread": [
        ("view_before.png", [
            (R("audio_thread", "before", "zoom", "^audio: SDL mix") + "/" + T, (0, 0, 1040, 250),
             "Before: 200 ms, the mouse on an audio: SDL mix span")],
         [(0, 300, 18, 1), (0, 700, 152, 2), (0, 560, 217, 3), (0, 475, 238, 4)]),
        ("view_after.png", [
            (R("audio_thread", "before", "zoom") + "/" + T, (0, 0, 1040, 250), "Before: 200 ms from 1000 ms"),
            (R("audio_thread", "after", "zoom", "^audio: SDL mix") + "/" + T, (0, 0, 1040, 262),
             "After: the same 200 ms at the same zoom, the mouse on an audio: SDL mix span")],
         [(0, 700, 152, 1), (0, 560, 217, 2), (1, 470, 152, 3), (1, 560, 217, 4), (1, 500, 232, 5), (1, 475, 254, 6)]),
    ],
    # The same place in both captures is the second load of a level part (at 2122.46 ms before, 2880.66 ms after):
    # each window starts the same time before it and is the same length.
    "file_stalls": [
        ("view_before.png", [
            (R("file_stalls", "before") + "/" + T, (0, 0, 1040, 108), "Before: the whole capture, 342 frames"),
            (R("file_stalls", "before", (2090.46, 2200.46)) + "/" + T, (0, 0, 1040, 178),
             "Before: 110 ms around the second long frame")],
         [(0, 556, 30, 1), (1, 410, 30, 2), (1, 444, 81, 3), (1, 420, 165, 4), (1, 560, 30, 5), (1, 588, 81, 6),
          (1, 650, 99, 7), (1, 600, 136, 8), (1, 650, 165, 9)]),
        ("view_before_reads.png", [
            (R("file_stalls", "before", (2121.46, 2156.46), "level data") + "/" + T, (0, 0, 1040, 178),
             "Before: 35 ms from the start of the load, the mouse on the level data span"),
            (R("file_stalls", "before", (2121.96, 2127.96), "^file call: read") + "/" + T, (0, 0, 1040, 178),
             "Before: the first 6 ms of the load, the mouse on a blue file call")],
         [(0, 285, 112, 1), (1, 470, 150, 2), (1, 860, 150, 3), (1, 250, 66, 4)]),
        ("view_after.png", [
            (R("file_stalls", "after") + "/" + T, (0, 0, 1040, 98), "After: the whole capture, 342 frames"),
            (R("file_stalls", "before", (2090.46, 2200.46)) + "/" + T, (0, 0, 1040, 178),
             "Before: 110 ms around a level data load"),
            (R("file_stalls", "after", (2848.66, 2958.66)) + "/" + T, (0, 0, 1040, 164),
             "After: 110 ms around the same load, at the same zoom")],
         [(0, 656, 77, 1), (1, 560, 30, 2), (2, 545, 30, 3), (2, 455, 81, 4)]),
        ("view_after_load.png", [
            (R("file_stalls", "before", (2121.46, 2156.46), "level data") + "/" + T, (0, 0, 1040, 178),
             "Before: 35 ms from the start of the load, the mouse on the level data span"),
            (R("file_stalls", "after", (2879.66, 2914.66), "level data") + "/" + T, (0, 0, 1040, 164),
             "After: the same 35 ms, the mouse on the level data span")],
         [(0, 285, 112, 1), (1, 690, 107, 2), (1, 320, 30, 3)]),
    ],
    "memory": [
        ("view_before.png", [
            (R("memory", "before") + "/" + T, (0, 0, 1040, 545), "Before: the whole capture")],
         [(0, 226, 30, 1), (0, 560, 190, 2), (0, 560, 372, 3), (0, 560, 418, 4), (0, 800, 494, 5)]),
        ("view_after.png", [
            (R("memory", "before") + "/" + T, (0, 165, 1040, 440), "Before: the memory rows of the whole capture"),
            (R("memory", "after") + "/" + T, (0, 165, 1040, 440), "After: the same rows of the whole capture")],
         [(0, 560, 190, 1), (0, 560, 418, 2), (1, 560, 205, 3), (1, 560, 372, 4), (1, 560, 418, 5)]),
    ],
    "cache_misses": [
        ("view_before.png", [
            (R("cache_misses", "before", "zoom", "^layout") + "/" + T, (0, 0, 1040, 180),
             "Before: 110 ms (three frames), the mouse on a layout span"),
            (R("cache_misses", "before", None, "^flame:(anonymous namespace)::ComputeLayout") + "/" + F, (0, 0, 1016, 128),
             "Before: flame graph of the whole capture's CPU samples, the mouse on ComputeLayout")],
         [(0, 372, 18, 1), (0, 760, 164, 2), (0, 226, 118, 3), (1, 330, 71, 4)]),
        ("view_after.png", [
            (R("cache_misses", "before", "zoom") + "/" + T, (0, 0, 1040, 180), "Before: 110 ms from 1000 ms"),
            (R("cache_misses", "after", "zoom", "^layout") + "/" + T, (0, 0, 1040, 180),
             "After: the same 110 ms at the same zoom, the mouse on a layout span"),
            (R("cache_misses", "after", None, "^flame:(anonymous namespace)::ComputeLayout") + "/" + F, (0, 0, 1016, 100),
             "After: flame graph of the whole capture, the mouse on ComputeLayout")],
         [(0, 372, 18, 1), (0, 760, 164, 2), (1, 312, 18, 3), (1, 470, 164, 4), (2, 330, 71, 5)]),
    ],
    "nv2a_pipeline": [
        ("view_before.png", [
            (R("nv2a_pipeline", "before", "zoom") + "/" + T, (0, 0, 1040, 184), "Before: 110 ms (three frames)"),
            (R("nv2a_pipeline", "before", "zoom", "GPU for frame") + "/" + T, (0, 0, 1040, 111),
             "Before: the same 110 ms, the mouse on a frame's GPU bar"),
            (R("nv2a_pipeline", "before") + "/" + N, (0, 0, 1016, 300), "Before: NV2A pipeline panel, one card per call site")],
         [(0, 540, 30, 1), (0, 480, 82, 2), (0, 480, 99, 3), (0, 700, 146, 4), (1, 420, 52, 5), (2, 760, 29, 6),
          (2, 590, 47, 7), (2, 440, 67, 8), (2, 700, 90, 9), (2, 470, 164, 10)]),
        ("view_after.png", [
            (R("nv2a_pipeline", "before", "zoom") + "/" + T, (0, 0, 1040, 111), "Before: 110 ms from 1000 ms"),
            (R("nv2a_pipeline", "after", "zoom", "GPU for frame") + "/" + T, (0, 0, 1040, 111),
             "After: the same 110 ms at the same zoom, the mouse on a frame's GPU bar"),
            (R("nv2a_pipeline", "after") + "/" + N, (0, 0, 1016, 300), "After: NV2A pipeline panel")],
         [(0, 540, 30, 1), (0, 700, 52, 2), (1, 372, 30, 3), (1, 226, 52, 4), (2, 590, 47, 5), (2, 440, 67, 6),
          (2, 620, 90, 7)]),
    ],
}

GUIDE = ([(R("cpu_hot_function", "before") + "/" + T, (0, 0, 1040, 448),
           "The profile view: a capture of the CPU hot function sample, six seconds on the timeline")],
         [(0, 215, 30, 1), (0, 215, 52, 2), (0, 215, 126, 3), (0, 215, 156, 4), (0, 215, 196, 5), (0, 215, 250, 6),
          (0, 215, 418, 7)])

if __name__ == "__main__":
    wanted = sys.argv[1:] or list(FIGURES) + ["guide"]
    samples = [name for name in wanted if name != "guide"]
    unknown = [name for name in samples if name not in FIGURES]
    if unknown:
        sys.exit(f"no such sample: {', '.join(unknown)}")
    subprocess.run(["tsc", "-p", str(HERE)], check=True)
    jobs = {job for job in JOBS if job[0] in samples}
    if "guide" in wanted:
        jobs.add(("cpu_hot_function", "before", None, None))
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for job in [pool.submit(render, *job) for job in sorted(jobs, key=str)]:
            job.result()
    for sample in samples:
        for name, parts, callouts in FIGURES[sample]:
            figure(SAMPLES / sample / name, parts, callouts)
    if "guide" in wanted:
        figure(ROOT / "sdk" / "docs" / "images" / "profiler_view.png", *GUIDE)
