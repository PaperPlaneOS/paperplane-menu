#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the menu's button sounds, src/features/uisound_data.h. Nothing is read: every sample is computed here.

Usage: python3 -I scripts/make_sounds.py              write src/features/uisound_data.h
       python3 -I scripts/make_sounds.py --check      exit 1 if the file differs from what this script makes
       python3 -I scripts/make_sounds.py --wav DIR    also write each sound as DIR/<name>.wav, to listen to

The sounds are PaperPlane's own (GPL-3.0-or-later, as the menu): short damped tones, mono, 44100 Hz, signed 16 bit.
Each starts with a raised-cosine attack and ends at exactly zero, so a stream that starts or stops around one has
no step. Peaks are soft (-13 to -17 dBFS); the codec's volume applies on top."""
import math
import os
import struct
import sys

RATE = 44100
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "src", "features", "uisound_data.h")


def tone(ms, freq, partials, decay_ms, peak_db, attack_ms, glide_ms=0.0, freq_end=None):
    """A damped tone: partials [(multiple, level)], frequency gliding from freq to freq_end over glide_ms
    (exponentially), an exponential decay, a raised-cosine attack and a raised-cosine end over the last 2 ms.
    Scaled so that its largest sample is peak_db below full scale."""
    n = int(RATE * ms / 1000)
    attack = max(1, int(RATE * attack_ms / 1000))
    tail = int(RATE * 0.002)
    phase = 0.0
    raw = []
    for i in range(n):
        t = i / RATE
        f = freq
        if freq_end is not None and glide_ms > 0:
            k = min(1.0, t * 1000 / glide_ms)
            f = freq * (freq_end / freq) ** k
        phase += 2 * math.pi * f / RATE
        v = sum(level * math.sin(mult * phase) for mult, level in partials)
        env = math.exp(-t * 1000 / decay_ms)
        if i < attack:
            env *= 0.5 - 0.5 * math.cos(math.pi * i / attack)
        if i >= n - tail:
            env *= 0.5 - 0.5 * math.cos(math.pi * (n - 1 - i) / tail)
        raw.append(v * env)
    top = max(abs(v) for v in raw)
    scale = 32767 * 10 ** (peak_db / 20) / top
    out = [int(round(v * scale)) for v in raw]
    out[-1] = 0
    return out


# name, what it is for, samples
SOUNDS = [
    ("move", "a move of the selection (D-pad, stick, shoulder buttons): a light tick",
     tone(16, 1900, [(1, 1.0), (2, 0.3)], decay_ms=4.0, peak_db=-17, attack_ms=1.5)),
    ("confirm", "A: a soft rising tock",
     tone(32, 1150, [(1, 1.0), (2, 0.25)], decay_ms=9.0, peak_db=-13, attack_ms=2.0, glide_ms=10, freq_end=1500)),
    ("back", "B: the same tock, falling",
     tone(32, 1250, [(1, 1.0), (2, 0.25)], decay_ms=9.0, peak_db=-14, attack_ms=2.0, glide_ms=10, freq_end=900)),
    ("bump", "a move that cannot go further (the end of a list while the key is held): a low, quiet knock",
     tone(30, 420, [(1, 1.0), (2, 0.5), (3, 0.25)], decay_ms=7.0, peak_db=-16, attack_ms=1.0)),
]


def header():
    lines = [
        "/* SPDX-License-Identifier: GPL-3.0-or-later */",
        "/* PaperPlane menu: the button sounds' samples.",
        " * Made by scripts/make_sounds.py (do not edit; run it again): mono, 44100 Hz, signed 16 bit, each ending at 0. */",
        "#ifndef PP_UISOUND_DATA_H",
        "#define PP_UISOUND_DATA_H",
        "",
        "#include <stdint.h>",
        "",
    ]
    for name, why, s in SOUNDS:
        lines.append(f"/* {why}: {len(s)} samples, {len(s) * 1000 / RATE:.1f} ms. */")
        lines.append(f"static const int16_t pp_snd_{name}[{len(s)}] = {{")
        for i in range(0, len(s), 12):
            lines.append("\t" + ", ".join(str(v) for v in s[i:i + 12]) + ",")
        lines.append("};")
        lines.append("")
    lines.append("#endif")
    return "\n".join(lines) + "\n"


def wav(path, samples):
    data = b"".join(struct.pack("<h", v) for v in samples)
    with open(path, "wb") as fh:
        fh.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE")
        fh.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, RATE, RATE * 2, 2, 16))
        fh.write(b"data" + struct.pack("<I", len(data)) + data)


def main(argv):
    text = header()
    if "--check" in argv:
        try:
            with open(OUT) as fh:
                same = fh.read() == text
        except OSError:
            same = False
        if not same:
            print(f"{OUT} differs from scripts/make_sounds.py's output", file=sys.stderr)
            return 1
        return 0
    if "--wav" in argv:
        d = argv[argv.index("--wav") + 1]
        os.makedirs(d, exist_ok=True)
        for name, _, s in SOUNDS:
            wav(os.path.join(d, name + ".wav"), s)
    with open(OUT, "w") as fh:
        fh.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
