#!/usr/bin/env python3
"""Writes tiny test programs that a core will accept: each does nothing, in a loop. Written
from scratch here and not kept: no game data of any kind. Only the header fields a core
checks before it will load a file are filled in, as read from the pinned core sources.
Usage: make_test_roms.py OUTDIR"""
import os
import struct
import sys

out = sys.argv[1]
os.makedirs(out, exist_ok=True)


def write(name, data):
    with open(os.path.join(out, name), "wb") as fh:
        fh.write(bytes(data))


# GBA: an ARM branch-to-self at the entry point, then the rest of a header's worth of zeros.
gba = bytearray(1024)
gba[0:4] = struct.pack("<I", 0xEAFFFFFE)  # b .
gba[0xA0:0xAC] = b"PP TEST ROM\0"
gba[0xAC:0xB0] = b"PPTE"
gba[0xB2] = 0x96  # the fixed value mGBA checks, with the 0xEA at byte 3
write("test.gba", gba)

# Game Boy: 32 KiB, jr -2 at the entry point.
gb = bytearray(32768)
gb[0x100:0x104] = bytes((0x00, 0xC3, 0x50, 0x01))
gb[0x134:0x13F] = b"PPTESTROM\0\0"
gb[0x146] = 0x03  # SGB functions, so that the Super Game Boy path is taken
gb[0x14B] = 0x33
gb[0x150:0x152] = bytes((0x18, 0xFE))
gb[0x14D] = (-sum(gb[0x134:0x14D]) - (0x14D - 0x134)) & 0xFF
write("test.gb", gb)

# NES: iNES header, 16 KiB PRG with jmp-to-self, 8 KiB CHR.
prg = bytearray(16384)
prg[0:3] = bytes((0x4C, 0x00, 0xC0))  # jmp $C000
prg[0x3FFA:0x4000] = struct.pack("<HHH", 0xC000, 0xC000, 0xC000)
write("test.nes", b"NES\x1a\x01\x01\x00\x00" + bytes(8) + bytes(prg) + bytes(8192))

# SNES: 32 KiB LoROM. Display on (sep #$20; lda #$0f; sta $2100), then bra -2. The header
# at $7FC0 and the vectors.
snes = bytearray(32768)
snes[0:9] = bytes((0xE2, 0x20, 0xA9, 0x0F, 0x8D, 0x00, 0x21, 0x80, 0xFE))
snes[0x7FC0:0x7FD5] = b"PP TEST ROM".ljust(21, b" ")
snes[0x7FD5] = 0x20  # LoROM
snes[0x7FD7] = 0x05  # 32 KiB
snes[0x7FD9] = 0x01
for vec in range(0x7FE4, 0x8000, 2):
    snes[vec:vec + 2] = struct.pack("<H", 0x8000)
snes[0x7FDC:0x7FE0] = struct.pack("<HH", 0xFFFF, 0x0000)
total = sum(snes) & 0xFFFF
snes[0x7FDC:0x7FE0] = struct.pack("<HH", total ^ 0xFFFF, total)
write("test.sfc", snes)

# Mega Drive: stack and entry vectors, the "SEGA" name, bra.s -2 at the entry.
md = bytearray(65536)
md[0:8] = struct.pack(">II", 0x00FF0000, 0x00000200)
md[0x100:0x110] = b"SEGA MEGA DRIVE "
md[0x150:0x160] = b"PP TEST ROM     "
md[0x1A0:0x1A8] = struct.pack(">II", 0, len(md) - 1)
md[0x200:0x202] = bytes((0x60, 0xFE))
write("test.md", md)
write("test.32x", md)  # PicoDrive starts the 32X when a program touches it, not by name

# Master System, Game Gear, SG-1000: di, then jr -2.
z80 = bytearray(32768)
z80[0:3] = bytes((0xF3, 0x18, 0xFE))
write("test.sg", z80)
sms = bytearray(z80)
sms[0x7FF0:0x7FF8] = b"TMR SEGA"
sms[0x7FFF] = 0x4C
write("test.sms", sms)
gg = bytearray(sms)
gg[0x7FFF] = 0x6C
write("test.gg", gg)

# PC Engine: 8 KiB bank 0, mapped at $E000 at reset. jmp $E000, and the vectors.
pce = bytearray(8192)
pce[0:3] = bytes((0x4C, 0x00, 0xE0))
for vec in range(0x1FF6, 0x2000, 2):
    pce[vec:vec + 2] = struct.pack("<H", 0xE000)
write("test.pce", pce)

# Neo Geo Pocket (Color): RACE checks " BY SNK CORPORATION" at 9 and the mode byte at 0x23.
ngp = bytearray(512 * 1024)
ngp[0:28] = b"COPYRIGHT BY SNK CORPORATION"
ngp[0x1C:0x20] = struct.pack("<I", 0x200040)
ngp[0x24:0x30] = b"PPTESTROM   "
ngp[0x40:0x42] = bytes((0x68, 0xFE))  # jr t, -2
write("test.ngp", ngp)
ngpc = bytearray(ngp)
ngpc[0x23] = 0x10
write("test.ngc", ngpc)

# WonderSwan Color: 64 KiB. The reset jump far in the last 16 bytes, jmp $ at F000:0000.
ws = bytearray(65536)
ws[0:2] = bytes((0xEB, 0xFE))
ws[0xFFF0:0xFFF5] = bytes((0xEA, 0x00, 0x00, 0x00, 0xF0))
ws[0xFFF7] = 0x01  # colour
ws[0xFFFA] = 0x00
ws[0xFFFC] = 0x04
ws[0xFFFE:0x10000] = struct.pack("<H", sum(ws[:0xFFFE]) & 0xFFFF)
write("test.wsc", ws)
# WonderSwan (mono): the same with the colour flag clear.
ws[0xFFF7] = 0x00
ws[0xFFFE:0x10000] = struct.pack("<H", sum(ws[:0xFFFE]) & 0xFFFF)
write("test.ws", ws)

# Watara Supervision: 32 KiB, its last 16 KiB at C000-FFFF; jmp $C000 there, every vector pointing at it (65C02).
sv = bytearray(32768)
sv[0x4000:0x4003] = bytes((0x4C, 0x00, 0xC0))
for v in (0x7FFA, 0x7FFC, 0x7FFE):
    sv[v:v + 2] = struct.pack("<H", 0xC000)
write("test.sv", sv)

# Atari 2600: 4 KiB at F000; jmp $F000, every vector pointing at it.
vcs = bytearray(4096)
vcs[0:3] = bytes((0x4C, 0x00, 0xF0))
for v in (0xFFA, 0xFFC, 0xFFE):
    vcs[v:v + 2] = struct.pack("<H", 0xF000)
write("test.a26", vcs)

# Atari Lynx: a header (pages of 512 bytes, 256 of them) and a cartridge of zeros.
write("test.lnx", struct.pack("<4sHHH32s16sB5x", b"LYNX", 512, 0, 1, b"PP TEST ROM", b"PAPERPLANE", 0) + bytes(131072))

# Arcade: an empty zip with a name that is no set of FinalBurn Neo's, for its own error screen.
write("pptest.zip", b"PK\x05\x06" + bytes(18))

# Pokemon Mini: 64 KiB of zeros. The core's own free BIOS starts it.
write("test.min", bytearray(65536))

# PlayStation: a PS-X EXE that jumps to itself.
exe = bytearray(0x1000)
exe[0:8] = b"PS-X EXE"
struct.pack_into("<IIIIII", exe, 0x10, 0x80010000, 0, 0x80010000, 0x800, 0, 0)
struct.pack_into("<II", exe, 0x30, 0x801FFF00, 0)
struct.pack_into("<II", exe, 0x800, 0x08004000, 0)  # j 0x80010000; nop
write("test.exe", exe)

# PICO-8 for fake-08: a text cart with two empty functions.
write("test.p8", b"pico-8 cartridge // http://www.pico-8.com\nversion 41\n__lua__\n"
                 b"function _update() end\nfunction _draw() cls() end\n")

# Mega-CD: a cue sheet. With no BIOS the core must refuse it cleanly.
write("test.cue", b'FILE "test-track.bin" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n')
write("test-track.bin", bytearray(2352 * 16))

# PSP: an ELF executable (PPSSPP's Core/ELF/ElfReader.cpp checks: ELF32, little-endian, MIPS) whose code branches to
# itself, with its module information (Core/HLE/sceKernelModule.cpp reads .rodata.sceModuleInfo) and no imports.
# Sections at 0x230: none, .rodata.sceModuleInfo, .shstrtab.
BASE = 0x08804000  # the start of user memory, where a PSP executable loads
SH = 0x230
psp = bytearray(SH + 3 * 40)
shstr = b"\0.rodata.sceModuleInfo\0.shstrtab\0"
struct.pack_into("<4sBBBB8xHHIIIIIHHHHHH", psp, 0, b"\x7fELF", 1, 1, 1, 0, 2, 8, 1, BASE, 52, SH, 0x10a23001, 52, 32,
                 1, 40, 3, 2)
struct.pack_into("<IIIIIIII", psp, 52, 1, 0x100, BASE, BASE, 0x100, 0x100, 7, 0x10)  # one PT_LOAD
struct.pack_into("<II", psp, 0x100, 0x1000FFFF, 0)  # b .; nop
end = BASE + 0x100
struct.pack_into("<HH28sIIIII", psp, 0x180, 0, 0x0101, b"PPTEST", 0, end, end, end, end)
psp[0x200:0x200 + len(shstr)] = shstr
struct.pack_into("<IIIIIIIIII", psp, SH + 40, 1, 1, 2, BASE + 0x80, 0x180, 52, 0, 0, 4, 0)
struct.pack_into("<IIIIIIIIII", psp, SH + 80, 23, 3, 0, 0, 0x200, len(shstr), 0, 0, 1, 0)
write("test.elf", psp)
