# Contributing to the PaperPlane menu

The menu is developed here; the system, the boot chain and the image builder are in
[paperplane](https://github.com/PaperPlaneOS/paperplane), whose
[CONTRIBUTING.md](https://github.com/PaperPlaneOS/paperplane/blob/main/CONTRIBUTING.md) applies to this repository
too. This file adds what is particular to the menu. A change that spans both repositories is sent as one pull request
to each.

## Building and testing

[docs/building.md](docs/building.md) describes the builds and [docs/testing.md](docs/testing.md) the tests. With
PaperPlane's checkout beside this one:

```sh
python3 -I ../paperplane/tools/prepare_tests.py   # once, and after a change to a pinned input
sh tests/run_suites.sh --tier fast                # after each change
sh tests/run_suites.sh --tier full                # before a pull request, by itself, with the five settings
```

Those run directly on a Mac. On Linux, Windows or a Mac, `tools/dev test fast` and `tools/dev test full` in PaperPlane's
checkout do the same in a container
([development.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/development.md)).

## Changes

PaperPlane's rules for a good change apply: one subject, tests for what it changes, no regression in start-up time
or in the time to start and leave a game, and H700 behaviour the same on every H700 device. In addition:

- The menu draws its first frame before it reads anything from the card. Nothing new goes in front of it.
- A change to what a screen draws updates the layout references in the same change
  (`python3 -I tests/layout_tour.py --update ...`, [docs/testing.md](docs/testing.md#layout-references)), after the
  new frames have been checked.
- Text on screen is short and conventional: a label, a value or a brief message, with no explanations. A new or
  changed text is translated into every language in `lang/` ([docs/translations.md](docs/translations.md)). Propose
  new wording in an issue before the change.
- RetroArch keeps its upstream defaults unless a device needs otherwise; a change to them states why.
- A test in `tests/test_menu.py` whose behaviour can differ on arm64 Linux with musl carries `@linux(reason)`.

## Code style

Follow the code around the change. The menu is C, built as one static binary; each feature is a module in
`src/features/` with its own unit test in `tests/unit/`. Scripts use only Python's standard library and run with
`python3 -I`. Comments are short and explain why, not what; most code needs none. Update or remove a comment when
its code changes.

## Licences

The menu is licensed under GPL-3.0-or-later. A new source file starts with the line
`SPDX-License-Identifier: GPL-3.0-or-later` in the file's comment syntax. Code, fonts and art from other projects may
be used only where their licence allows; record each in `THIRD_PARTY.md`, and a theme's origin and licence in its
folder's `README.txt`.

## Reporting bugs

Report bugs as GitHub issues, with the diagnostic logs described in PaperPlane's
[CONTRIBUTING.md](https://github.com/PaperPlaneOS/paperplane/blob/main/CONTRIBUTING.md#reporting-bugs): the device,
the version in Settings > General > About, the steps, and the `PaperPlane/logs/` folder from `GAMES` with
Settings > General > Diagnostic logs on. A problem with a theme includes the theme's folder, or its `errors.txt` if
the menu refused it.

## Pull requests

Base the pull request on `main`, keep it to one subject, and say what changed and why, which tests you ran and on
which devices the change was tried. The full tier passes before review.
