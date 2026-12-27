#!/usr/bin/env python3
"""A review table per language for a native speaker: English | translation | where it shows | max columns, one row per
text of lang/menu.pot, as lang/<code>.po has it. Run with python3 -I:

  python3 -I scripts/lang_review.py OUT_DIR [HOST_BINARY ...]

Max columns: the narrowest room the layout rules give the text at Normal text size over every screen size they check
(src/core/ui.c pp_ui_layout_check with PP_LAYOUT_ROOMS: "layout_room <cols>\\t<text>"), from each host binary given
(default out/host and out/host-h700); "-" where no rule checks the text whole (a name-length line, a text with a number
filled in). Writes OUT_DIR/<code>.tsv."""
import os
import pty
import re
import subprocess
import sys
import termios

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import lang_mo  # noqa: E402

# Where a source file's texts show.
WHERE = {
    "src/core/ui.c": "Home, Settings, About, dialogs, first start", "src/core/settings.c": "Settings values",
    "src/core/main.c": "Messages (footer), volume/light", "src/core/hints.c": "Footer button words",
    "src/core/tz.c": "Settings > Time zone", "src/features/files_screen.c": "Files", "src/features/fileops.c": "Files messages",
    "src/features/xfer_screen.c": "File transfer", "src/features/keyboard.c": "Keyboard", "src/features/wifi_screen.c": "Wi-Fi",
    "src/features/bt.c": "Settings > Network (Bluetooth row)", "src/features/bt_screen.c": "Bluetooth", "src/features/netapps_screen.c": "Tailscale / Syncthing",
    "src/features/update_screen.c": "Update", "src/features/hotkeys.c": "Settings > Hotkeys",
    "src/features/ports.c": "Settings > Install PortMaster", "src/features/pico8.c": "Settings > Install PICO-8",
    "src/features/pico8_screen.c": "Settings > Install PICO-8", "src/features/input_test.c": "Input test",
    "src/features/switcher.c": "Recent games", "src/features/switcher.h": "Recent games", "src/features/grid.c": "Home (grid)",
    "src/features/carousel.c": "Home (Art Book Next)", "src/features/theme.c": "Settings > Accent colour, Background",
}


def run_lines(argv, env, timeout):
    """argv's stdout, on a terminal of its own: stdio then writes each printf'd line whole, so the menu's log lines
    (src/core/log.c: written to stdout at once) fall between the rooms' lines, never inside one as with a pipe."""
    master, slave = pty.openpty()
    attrs = termios.tcgetattr(slave)
    attrs[1] &= ~termios.OPOST  # "\n" as it is, not "\r\n"
    termios.tcsetattr(slave, termios.TCSANOW, attrs)
    p = subprocess.Popen(argv, env=env, stdin=subprocess.DEVNULL, stdout=slave, stderr=subprocess.DEVNULL)
    os.close(slave)
    chunks = []
    try:
        while True:
            try:
                data = os.read(master, 1 << 16)
            except OSError:  # EIO: the terminal's last writer is gone (Linux)
                break
            if not data:
                break
            chunks.append(data)
        p.wait(timeout=timeout)
    finally:
        os.close(master)
        if p.poll() is None:
            p.kill()
    return b"".join(chunks).decode("utf-8", errors="replace").splitlines()


def rooms(binaries):
    """{text: narrowest room at Normal} over the binaries, every language."""
    out = {}
    for b in binaries:
        env = dict(os.environ, PP_LAYOUT_CHECK="1", PP_LAYOUT_ROOMS="1", PP_LANG_DIR=os.path.join(ROOT, "out", "lang"),
                   PP_THEMES_DIR=os.path.join(ROOT, "out", "theme"))
        pending = []
        for line in run_lines([b], env, 300):
            if line.startswith("layout_room "):
                cols, _, text = line[len("layout_room "):].partition("\t")
                pending.append((text, int(cols)))
            elif line.startswith("layout_check "):
                if "(Normal)" in line:
                    for text, cols in pending:
                        out[text] = min(out.get(text, cols), cols)
                pending = []
    return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out_dir = sys.argv[1]
    binaries = sys.argv[2:] or [os.path.join(ROOT, "out", "host", "pp-menu-host"),
                                os.path.join(ROOT, "out", "host-h700", "pp-menu-host")]
    room = rooms(binaries)
    os.makedirs(out_dir, exist_ok=True)
    for code in lang_mo.LANGS:
        po = lang_mo.parse(os.path.join(ROOT, "lang", code + ".po"))
        lines = ["English\ttranslation\twhere it shows\tmax columns\tcontext"]
        for e in po:
            if e["msgid"] == "" and e["msgctxt"] is None:
                continue
            where = "; ".join(dict.fromkeys(WHERE.get(r, r) for r in e["refs"]))
            forms = [(e["msgid"], e["msgstr"][0])]
            if e["msgid_plural"] and len(e["msgstr"]) > 1:  # a language with one form (Chinese): one row
                forms.append((e["msgid_plural"], e["msgstr"][1]))
            for en, tr in forms:
                cols = room.get(tr, room.get(en))
                cell = lambda s: s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n")
                lines.append("\t".join([cell(en), cell(tr), where, str(cols) if cols is not None else "-",
                                        e["msgctxt"] or ""]))
        with open(os.path.join(out_dir, code + ".tsv"), "w", encoding="utf-8") as fh:
            fh.write("\n".join(lines) + "\n")
        print(f"lang_review: {os.path.join(out_dir, code + '.tsv')} ({len(lines) - 1} rows)")


if __name__ == "__main__":
    main()
