#!/usr/bin/env python3
"""A chip's frontend files from the templates: frontend/templates/*.in with the chip's values
(frontend/chips/<chip>.json, a device's own values over them under "devices"). Run with:
python3 -I scripts/render_frontend.py [--platform rk3326|h700|a133p] [--device NAME] [--out DIR]

Files (TEMPLATES): retroarch.cfg, retroarch-protected.cfg, etc/asound.conf and GAMES's README.txt (games-readme.txt).
The packer (scripts/make_frontend.py) renders them into the chip's folder; make_ra_defaults.sh and the tests take them
from out/frontend-files/<chip>[-<device>]/, the default --out.

A template's @NAME@ is the value NAME: a string in a line or, alone on a line, a list of lines (an empty list: no line).
Made here: <name>_btn for each of the chip's "buttons" ([name, joydev number]), "@buttons@" (their
input_player1_<name>_btn lines) and "@axes@" from its "axes". A NAME with no value, or a value not used, is refused."""
import argparse
import json
import os
import re
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEMPLATES = {"retroarch.cfg.in": "overlay/frontend/paperplane/retroarch.cfg",
             "retroarch-protected.cfg.in": "overlay/frontend/paperplane/retroarch-protected.cfg",
             "asound.conf.in": "overlay/etc/asound.conf",
             "games-readme.txt.in": "games-readme.txt"}
CHIPS = ("rk3326", "h700", "a133p")
NAME = re.compile(r"@([a-z0-9_]+)@")


class RenderError(Exception):
    pass


def values(chip, device=None):
    """The chip's values with the device's over them, and the ones made from them. A device with "like" takes that
    device's values first (one level: the device it names has no "like" of its own), then its own."""
    with open(os.path.join(ROOT, "frontend", "chips", chip + ".json")) as fh:
        doc = json.load(fh)
    v = dict(doc["values"])
    if device:
        devices = doc.get("devices", {})
        if device not in devices:
            raise RenderError(f"frontend/chips/{chip}.json has no device {device}")
        like = devices[device].get("like")
        if like is not None:
            if like not in devices or "like" in devices[like]:
                raise RenderError(f"frontend/chips/{chip}.json: {device}: like names {like!r}, which must be a device "
                                  "with no like of its own")
            v.update(devices[like]["values"])
        v.update(devices[device]["values"])
    for name, number in v.get("buttons", []):
        v[f"{name}_btn"] = number
    v["hotkeys"] = hotkey_lines(v)
    v["buttons"] = [f'input_player1_{name}_btn = "{number}"' for name, number in v.get("buttons", [])]
    v["axes"] = [f'input_player1_{name}_axis = "{value}"' for name, value in v.get("axes", [])]
    return v


def hotkey_lines(v):
    """RetroArch's hotkeys after the hotkey button, as Settings > Hotkeys shows them (the menu's src/features/hotkeys.h):
    the buttons by name (RetroArch's l and r are L1 and R1). A device without L2 and R2: save and load state on R1 and L1
    and no fast forward; any button a device does not have: "nul". Switch game and D-pad as stick are the menu's own:
    RetroArch does nothing with their lines."""
    have = {name for name, _ in v.get("buttons", [])}
    shoulders2 = {"l2", "r2"} <= have
    want = [("exit_emulator", "start"), ("hold_fast_forward", "r" if shoulders2 else None),
            ("toggle_fast_forward", "l" if shoulders2 else None), ("save_state", "l2" if shoulders2 else "r"),
            ("load_state", "r2" if shoulders2 else "l"), ("state_slot_decrease", "left"), ("state_slot_increase", "right"),
            ("fps_toggle", "y"), ("screenshot", None), ("menu_toggle", "x"),
            ("switch_game", "select"), ("dpad_stick", "a")]
    return [f'input_{key}_btn = "{v[name + "_btn"] if name in have else "nul"}"' for key, name in want]


def render_text(text, v, used, where):
    out = []
    for line in text.split("\n"):
        whole = NAME.fullmatch(line)
        if whole:
            name = whole.group(1)
            if name not in v:
                raise RenderError(f"{where}: no value {name}")
            used.add(name)
            value = v[name]
            out += value if isinstance(value, list) else [value]
            continue

        def one(m):
            name = m.group(1)
            if name not in v or not isinstance(v[name], str):
                raise RenderError(f"{where}: no text value {name}")
            used.add(name)
            return v[name]
        out.append(NAME.sub(one, line))
    return "\n".join(out)


def render(chip, device=None):
    """{path in the frontend folder: text} of every template, for the chip (and device)."""
    if chip not in CHIPS:
        raise RenderError(f"no chip {chip}")
    v = values(chip, device)
    used = set()
    out = {}
    for name, rel in TEMPLATES.items():
        with open(os.path.join(ROOT, "frontend", "templates", name)) as fh:
            out[rel] = render_text(fh.read(), v, used, name)
    made = {k for k in v if k.endswith("_btn")}
    unused = sorted(set(v) - used - made - {"axes"})
    if unused:
        raise RenderError(f"frontend/chips/{chip}.json: values no template uses: {', '.join(unused)}")
    return out


def files_dir(chip, device=None):
    return os.path.join(ROOT, "out", "frontend-files", chip + (f"-{device}" if device else ""))


def write(chip, device=None, out=None):
    """Writes the rendered files under out (default files_dir); returns out."""
    out = out or files_dir(chip, device)
    for rel, text in render(chip, device).items():
        path = os.path.join(out, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        # The same text already there: left as it is. Test jobs running at once render the same files, and a container
        # reading one through Docker's file sharing can find no file while it is being replaced.
        try:
            with open(path, encoding="utf-8") as fh:
                if fh.read() == text and os.stat(path).st_mode & 0o777 == 0o644:
                    continue
        except OSError:
            pass
        # A temporary name of its own: test jobs running at once render the same files.
        fd, tmp = tempfile.mkstemp(prefix=os.path.basename(path) + ".", suffix=".pp-new", dir=os.path.dirname(path))
        with os.fdopen(fd, "w", encoding="utf-8") as fh:
            fh.write(text)
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--platform", choices=CHIPS, default="rk3326")
    ap.add_argument("--device")
    ap.add_argument("--out")
    args = ap.parse_args()
    try:
        print(write(args.platform, args.device, args.out))
    except (RenderError, OSError, ValueError, KeyError) as exc:
        sys.exit(f"render_frontend: {exc}")


if __name__ == "__main__":
    main()
