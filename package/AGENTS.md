# XODK SDK zip

This folder is the XODK SDK for the original Xbox: `xodk/` holds the headers, libraries, tools, docs and samples,
`vscode_extension/` the VS Code extension, `hello_world/` the smallest title.

**Read `xodk/AGENTS.md` first.** It says how to work (build the best-looking title first, measure it on a console,
fix what costs no picture, and let the person decide every visual trade-off), routes a task to the right page, and
gives the build, run, debug and profile loop, the rules and the code style.

Its pages in `xodk/agents/` go deeper:

- `build_a_title.md`: the look, the NV2A's features, textures, draws, memory, samples to start from;
- `ui.md`: menus and HUDs;
- `live.md`: an Xbox Live title: sign-in, sessions between consoles, friends, leaderboards, testing;
- `drive_a_console.md`: set-up, gdb, logs, playing and checking a title with nobody at the console, recovering a
  console;
- `optimize.md`: the optimisation loop, and how to put a visual trade-off to the person;
- `measurable_title.md`: making a title repeatable to profile;
- `findings.md`: every profiler finding with how to confirm it and its fixes.
 Claude Code loads `xodk/CLAUDE.md`, which imports the same guide.
