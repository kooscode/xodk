# Contributing to XODK

Pull requests are welcome. This page is the short version of the project's rules; [`CLAUDE.md`](CLAUDE.md) has all of them and
[`docs/cpp_style.md`](docs/cpp_style.md) the code style.

## Where a change goes
- Fork the repository, branch from `dev-main`, and open the pull request into `dev-main`.
- `main` holds releases only. It changes only when the maintainer merges `dev-main` into it for a release, so no pull request
  targets `main`.
- CI builds the SDK, Hello World and every sample and runs the host tests on Linux, macOS and Windows for each pull request. The
  run on a pull request from a fork may wait for the maintainer's approval.

## What a change needs
- **It builds from source and passes the host tests:** `make`, `make samples` and `make host_tests`
  ([`README.md`](README.md), "Building the SDK from source").
- **Tests that cover it:** a host test in `tests/*_host`, or a test title in `tests/` that runs in xemu or on a console.
- **The style guide:** C++23 for everything XODK owns, and plain GNU make for the build.
- **A commit message of one short sentence** that says what changed and why, with no body.
- **How it was tested, in the pull request:** xemu does not enforce every rule of the real NV2A, so say whether GPU work ran on a
  console or only in xemu.

## Clean room and licences
- **Original work only.** XODK is written from open-source code, public documentation and observation of the hardware. Never
  contribute anything read, copied or adapted from leaked Microsoft Xbox or XDK source, from binaries built from it, or from
  disassembly or decompiler output.
- **Third-party code** that goes into the SDK's libraries needs a permissive licence compatible with GPLv2 (MIT, BSD, zlib, ISC and
  the like), and an entry in [`THIRD_PARTY.md`](THIRD_PARTY.md). GPL and LGPL code never goes into the libraries.
- **Names in text:** only the stock retail Xbox BIOSes are named, and no commercial title or film is named without the
  maintainer's approval.
