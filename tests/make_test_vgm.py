#!/usr/bin/env python3
"""Generate a small OPL2 test tune (VGM 1.50 + GD3), used by the test suite."""
import gzip
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEMO = ROOT / "demo"
DEMO.mkdir(exist_ok=True)

OP_BASE = [0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
           0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
           0x10, 0x11, 0x12, 0x13, 0x14, 0x15]

FNUM = [172, 182, 193, 204, 216, 229, 243, 258, 273, 290, 307, 325]

class VGM:
    def __init__(self):
        self.data = bytearray()

    def wr(self, reg, value):
        self.data += bytes((0x5A, reg & 0xFF, value & 0xFF))

    def wait(self, samples):
        while samples > 0:
            n = min(samples, 65535)
            self.data += bytes((0x61, n & 0xFF, (n >> 8) & 0xFF))
            samples -= n

    def end(self):
        self.data.append(0x66)

def op(vgm, ch, index, am_vib_egt_ksr_mult, ksl_tl, ar_dr, sl_rr):
    o = OP_BASE[index]
    vgm.wr(0x20 + o, am_vib_egt_ksr_mult)
    vgm.wr(0x40 + o, ksl_tl)
    vgm.wr(0x60 + o, ar_dr)
    vgm.wr(0x80 + o, sl_rr)
    vgm.wr(0xE0 + o, 0x00)

def patch(vgm, ch, kind):
    mod, car = ch, 3 + ch
    if kind == "lead":
        op(vgm, ch, mod, 0x21, 0x10, 0xF4, 0x36)
        op(vgm, ch, car, 0x21, 0x00, 0xF6, 0x27)
        vgm.wr(0xC0 + ch, 0x06)
    elif kind == "bass":
        op(vgm, ch, mod, 0x21, 0x20, 0xF3, 0x27)
        op(vgm, ch, car, 0x21, 0x08, 0xF5, 0x17)
        vgm.wr(0xC0 + ch, 0x00)
    elif kind == "pad":
        op(vgm, ch, mod, 0x21, 0x30, 0xF2, 0x17)
        op(vgm, ch, car, 0x21, 0x14, 0xF4, 0x07)
        vgm.wr(0xC0 + ch, 0x02)
    elif kind == "arp":
        op(vgm, ch, mod, 0x21, 0x18, 0xF4, 0x28)
        op(vgm, ch, car, 0x21, 0x04, 0xF4, 0x18)
        vgm.wr(0xC0 + ch, 0x04)

class Part:
    def __init__(self, vgm, ch):
        self.vgm = vgm
        self.ch = ch
        self.fnum = 0
        self.block = 5

    def note_on(self, midi):
        midi = max(0, min(127, midi))
        octave = midi // 12 - 5
        semi = midi % 12
        self.fnum = FNUM[semi]
        self.block = max(0, min(7, 5 + octave))
        # key off first, then retrigger with the new pitch
        self.vgm.wr(0xA0 + self.ch, self.fnum & 0xFF)
        self.vgm.wr(0xB0 + self.ch, (self.fnum >> 8) | (self.block << 2))
        self.vgm.wr(0xA0 + self.ch, self.fnum & 0xFF)
        self.vgm.wr(0xB0 + self.ch,
                    (self.fnum >> 8) | (self.block << 2) | 0x20)

    def note_off(self):
        self.vgm.wr(0xB0 + self.ch,
                    (self.fnum >> 8) | (self.block << 2))

def utf16_field(text):
    return text.encode("utf-16-le") + b"\x00\x00"

def main():
    vgm = VGM()
    # OPL2 init
    vgm.wr(0x01, 0x20)  # waveform select enable
    vgm.wr(0xBD, 0x00)  # no rhythm, no tremolo/vibrato depth

    patch(vgm, 0, "lead")
    patch(vgm, 1, "bass")
    patch(vgm, 2, "pad")
    patch(vgm, 3, "arp")

    lead = Part(vgm, 0)
    bass = Part(vgm, 1)
    pad = Part(vgm, 2)
    arp = Part(vgm, 3)

    roots = [57, 53, 60, 55]          # Am, F, C, G
    thirds = [3, 4, 4, 4]
    loop_row = 128                    # 8 bars in, 16.0 seconds
    loop_offset = None
    data_abs = 0x80                   # header comfortably covers the YM3812 clock

    for bar in range(16):
        root = roots[bar % 4]
        third = thirds[bar % 4]
        for row in range(16):
            if bar * 16 + row == loop_row:
                loop_offset = data_abs + len(vgm.data)

            if row == 0:
                pad.note_on(root + 7)
            if row in (0, 4, 8, 12):
                bass.note_on(root - 12)
                melody = [0, 3, 7, 5][(bar + row // 4) % 4]
                lead.note_on(root + 24 + melody)
            if row % 2 == 0:
                arp_pattern = [0, third, 7, 12]
                arp.note_on(root + 12 + arp_pattern[(row // 2) % 4])
            if row == 14:
                pad.note_off()

            vgm.wait(5512 if (bar * 16 + row) % 2 == 0 else 5513)

    lead.note_off()
    bass.note_off()
    pad.note_off()
    arp.note_off()
    vgm.wait(88200)                   # 2 second tail
    vgm.end()

    total_samples = 256 * 11025 // 2 + 88200  # 1,411,200 + 88,200
    loop_samples = total_samples - loop_row * 11025 // 2
    assert loop_offset is not None

    gd3_strings = [
        "Neon Corridor", "ネオン・コリドー",
        "OPL2 Test Demo", "OPL2 テスト",
        "AdLib / YM3812", "AdLib / YM3812",
        "OpenCode", "OpenCode",
        "2026", "OpenCode",
        "Тестовый VGM для проверки плеера.\r\nYM3812 @ 3579545 Hz.",
    ]
    gd3_payload = b"".join(utf16_field(s) for s in gd3_strings)
    gd3 = b"Gd3 " + struct.pack("<II", 0x00000100, len(gd3_payload)) + gd3_payload

    header = bytearray(0x80)
    header[0:4] = b"Vgm "
    header[0x08:0x0C] = struct.pack("<I", 0x00000150)
    header[0x14:0x18] = struct.pack("<I", 0)  # patched below
    header[0x18:0x1C] = struct.pack("<I", total_samples)
    header[0x1C:0x20] = struct.pack("<I", 0)  # patched below
    header[0x20:0x24] = struct.pack("<I", loop_samples)
    header[0x24:0x28] = struct.pack("<I", 50)
    header[0x34:0x38] = struct.pack("<I", data_abs - 0x34)
    header[0x50:0x54] = struct.pack("<I", 3579545)

    gd3_abs = data_abs + len(vgm.data)
    eof_abs = gd3_abs + len(gd3)
    header[0x04:0x08] = struct.pack("<I", eof_abs - 4)
    header[0x14:0x18] = struct.pack("<I", gd3_abs - 0x14)
    header[0x1C:0x20] = struct.pack("<I", loop_offset - 0x1C)

    blob = bytes(header) + bytes(vgm.data) + gd3
    out = DEMO / "opl2_demo.vgm"
    out.write_bytes(blob)
    with gzip.open(DEMO / "opl2_demo.vgz", "wb", compresslevel=9) as f:
        f.write(blob)

    print(f"Wrote {out} ({len(blob)} bytes, {total_samples / 44100:.2f} s)")
    print(f"Loop at sample {loop_row * 11025 // 2}, "
          f"length {loop_samples / 44100:.2f} s")

if __name__ == "__main__":
    main()
