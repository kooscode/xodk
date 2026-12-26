# Making a title measurable

Repeatable captures need a title that reports where it is, presents a stable scene and can be driven without hands.
Add these once, before optimising.

1. **A ready line.** Print `NAME: ready` once the title reads its pads and the scene is loaded (the profiler capture
   and `bin/xodk log --until "NAME: ready" --seconds 60` wait for it).
2. **A fixed scene.** Start from a named state (the same level, camera, seed and time of day), especially for
   captures that compare before and after. Keep moving objects frozen or deterministic; a seed makes a simulation
   repeatable. State the scene in `build/profiles/target.md`.
3. **A switch the agent controls.** A runtime fix switch (a `ui::Field` switch or an environment/debug flag) lets one
   build show before and after; log each change as `NAME: <switch> on` or `off`. No rebuild between captures.
   Give each costly effect (shadows, reflections, bloom, multisampling, each blended layer) its own switch too: that
   is how a trade-off is measured and shown to the person before anything is cut.
4. **Pad scripts.** Drive menus and switches with `bin/xodk pad` (on a console `--console HOST`): plug waits for the
   title to find the pad, `wait SECONDS` lines pace presses, and the log's state lines say each press landed. Keep a
   `fix.pad` beside the title for unattended runs.
5. **A note of what changed.** Keep `build/profiles/target.md` with the scene, resolution, budget and what may not
   change visually, and keep captures named by label (`before.xprof`, `after.xprof`).
6. **The screen for later comparison.** Take a screenshot of the settled scene (`bin/xodk screenshot HOST BASE.png`)
   before optimising; the same angle after each kept change must match it.
7. **A budget.** The title's own target, not always 60 fps: `xodk::profile::SetFrameBudget(33.3f)` in the title
   (recorded in each capture), or `--budget 33.3`, `30fps` or `50hz` on a command. Write it in
   `build/profiles/target.md` and `profile_limits.json` (`optimize.md`); the verdict and `profile check` use it.
8. **Frame statistics always on in measured builds.** GPU frame and pass times come only from
   `gl::CreateFrameStatistics` with `gl::BeginPass` around each pass. Do not start them from a setting the title saves
   on the console: a console whose saved setting is off then shows no GPU times, which reads as a console fault.
9. **No debugger stops during a capture.** Screenshots and gdb pause the title; space them out and keep captures
   between them. A capture's last long frame belongs to reading the capture.

A title built this way can be profiled by `docs/profiler.md` and the loop in `optimize.md` with nobody at the
console.
