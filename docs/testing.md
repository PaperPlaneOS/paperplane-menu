# Testing

## Tiers

| Tier | When | Contents |
| --- | --- | --- |
| `fast` | Every change | The host builds and the C unit tests, the built-in themes, the Python behaviour tests, the checks that run on arm64 Linux |
| `full` | Before a commit | The fast tier's jobs, the menu's tests on arm64 Linux with musl, RetroArch and core smoke tests, package checks, the layout references, the untranslated checks and the timing jobs |

```sh
sh tests/run_suites.sh --tier fast
sh tests/run_suites.sh --tier full --fail-fast
```

`tests/run_suites.sh` runs PaperPlane's `tools/run_suites.py` (from `../paperplane` or `PAPERPLANE_BASE`) on this
repository; the jobs are listed in `tests/suites.json`. A tier first runs its prepare steps together, then its jobs in
parallel, longest first. Both tiers need Docker. `--tier full` refuses to start unless the five settings are set
([Preparing the full tier](#preparing-the-full-tier)). Run the full tier by itself, not beside a build or another test
run.

On Linux and Windows, and on a Mac if you like, PaperPlane's `tools/dev test fast` and `tools/dev test full` run both
repositories' tiers in a container, build what they read and make the settings
([development.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/development.md#testing)); `--repo menu`
runs only this one's.

## Runner options

| Option | Effect |
| --- | --- |
| `--tier fast\|full` | The tier; `fast` by default |
| `--only NAME,NAME` | Only the named jobs |
| `--layer unit\|behaviour\|golden` | Only the jobs of one test layer |
| `--list` | Lists the steps and jobs without running them |
| `--fail-fast` | The first failed or timed-out job stops the run and prints the end of its log |
| `-j N` | At most N jobs at once |
| `--out DIR` | Writes the logs to DIR |
| `--no-alone` | Leaves out the timing jobs |
| `--limit-scale F` | Multiplies every job's time limit by F (0 removes the limits) |
| `--repeat N` | Runs the tier N times, stopping at the first failed round |
| `--recheck` | After a failed run, runs each failed job again by itself and reports one that then passes as FLAKY; the run still fails |
| `--preflight`, `--no-preflight` | Only checks the built inputs, or skips that check |

The exit status is 0 only if every step and job passed.

## Preparing the full tier

The full tier reads built files that are not in git: test media, both chips' RetroArch, cores and media helpers, the
frontend folders (`tests/suites.json`, `"inputs"`), and PaperPlane's Mesa and library builds through the five settings
in [building.md](building.md#mesa-and-library-settings), given as absolute paths. Before anything runs, the preflight
checks them. A missing input stops the run with exit status 3, listing each missing path and the command that builds
it. With `PP_TEST_NEED_BUILDS=1` an input whose tests would otherwise skip also stops the run.

PaperPlane's `tools/prepare_tests.py` prepares both checkouts:

```sh
python3 -I ../paperplane/tools/prepare_tests.py
```

It builds PaperPlane's inputs, then this repository's inputs under `out/`, runs both repositories' preflights, and
prints the commands that run both full tiers with the five settings filled in. `--menu DIR` names this checkout when it
is not `../paperplane-menu` beside PaperPlane's; `--check-inputs` and `--dry-run` report without building. See
PaperPlane's [testing.md](https://github.com/PaperPlaneOS/paperplane/blob/main/docs/testing.md).

## Test layers

### Unit tests

The C unit tests are in `tests/unit/`, one file per module (`<module>_test.c`, with `unit.h` and `main.c`). `make unit`
builds and runs them against the pure parts of the menu. The layer also holds the theme converter's tests
(`tests/test_themec.py`), the cover cache's (`tests/test_media_cover.py`), checks of the test setup itself, and C
checks of the H700 device code and the drawing loops that run on arm64 Linux (`sh tests/run_tests_linux.sh checks`).

### Behaviour tests

`tests/test_*.py` run the host programs with a fake display, scripted buttons and stand-ins for RetroArch, PaperPlane's
services and the card, and check the menu's log, the files it writes and the frames it draws. Frames go to
`out/test-frames/` as PNG. Once a fast tier run has built the host programs, the catalogues and the themes (its
prepare steps), one file or one test class runs by itself:

```sh
python3 -I tests/test_menu.py
python3 -I tests/test_menu.py TestMedia
```

A test in `tests/test_menu.py` whose behaviour can differ on Linux carries `@linux(reason)`. The full tier runs those
tests again on arm64 Linux with musl, against a static build, in a container (`tests/run_tests_linux.sh`). The smoke
tests (`tests/run_smoke_*.sh`, `tests/run_core_names.sh`) run the real RetroArch and cores with PaperPlane's Mesa.

### Layout references

`tests/layout_ref/` holds the SHA-256 of every frame the layout tour draws: `rk3326.sha256`, `h700.sha256` and
`r36s.sha256` for the three platforms, `h700-<W>x<H>-<text>.sha256` for the other screen sizes in Normal and Large
text, and `h700-font-<font>.sha256` for the fonts. The full tier checks them.

They are recorded on a Mac. Scenes with a photo, a label or a clip come out differently with another FFmpeg or
processor, so on another computer do not use `--update` or `--record`: `tests/layout_compare.py --write` replaces only
the frames that the change itself altered.

| Command | Effect |
| --- | --- |
| `python3 -I tests/layout_tour.py --check all` | Draws the three platforms and compares with the references |
| `python3 -I tests/layout_tour.py --check sizes` | The same for the other screen sizes |
| `python3 -I tests/layout_tour.py --check all --ref-rev HEAD` | On a difference, pictures of each changed frame against the committed screens |
| `python3 -I tests/layout_tour.py --update rk3326` | Writes one platform's reference |
| `python3 -I tests/layout_tour.py --record` | Writes every reference |
| `python3 -I tests/layout_compare.py --old DIR all` | Draws this checkout and `DIR`, one of the revision before the change with its own `out/` built, on the same computer: a pixel outside the frames and areas of `tests/layout_ref/changes.txt` fails. `sizes`, `fonts` and `cross` for the rest; `--write` replaces the references of the changed frames only |
| `python3 -I tests/layout_compare.py --controls all` | Every screen with Show menu controls Off: without its button hints, and where the footer goes too (Settings, Hangar), as on a screen higher by it; Recent games, the game search, Input test, Update and Files the same whole. No references |

On a difference `--check` writes `<frame>.new.png`, `.ref.png` and `.diff.png` (changed pixels in magenta) to
`out/layout/diff/<platform>/`. A change to what a screen draws updates the references in the same change, after the
pictures have been checked.

The untranslated checks also run through the layout tour ([translations.md](translations.md#checks)).

## Timing jobs

`test_menu_timing` and `test_h700_timing` measure real time. They are marked `"alone"` in `tests/suites.json` and run
with no other job. `--no-alone` leaves them out of a run beside other work; run them later on a quiet host, with the
five settings set:

```sh
sh tests/run_suites.sh --tier full --only test_menu_timing,test_h700_timing
```

## Waiting for events

Tests wait for events, not for time: a log line (the script commands `waitlog` and `waitcount`), a file
(`waitlines`), a screen state (`wait`, `waitart`, `waitshelf` and the others in `src/platform/host/input_fake.c`) or a
count of calls. The menu's idle timers run on the script's clock (`PP_FAKE_IDLE=1` and the `idle` command), and a
stand-in's file changes from the script (`run`), not from a timer. A test does not compare a measured time with a
limit and does not sleep a fixed time before a check. The few exceptions carry a comment saying why: `# hang guard:`,
`# bound:` or `# window:`. Real-time behaviour belongs in a timing job. `tests/test_wallclock.py` enforces this with
PaperPlane's `tools/wallclock_check.py`.

A failing test is investigated to its cause.

## Logs

| File | Contents |
| --- | --- |
| `out/suites/<tier>/<name>.log` | One step's or job's output |
| `out/suites/<tier>/summary.txt` | One line per step and job |
| `out/suites/<tier>/progress.txt` | Each result as it ends; follow it with `tail -f` |
| `out/suites/<tier>/times.json` | Each job's time, used to order the next run |
