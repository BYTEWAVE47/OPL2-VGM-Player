#!/usr/bin/env python3
"""Generate small VGM files that exercise player edge cases."""
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent
OUT = ROOT / "data"
OUT.mkdir(exist_ok=True)

DATA_OFFSET = 0x80
CLOCK = 3579545


def u16(value):
    return struct.pack("<H", value)


def u32(value):
    return struct.pack("<I", value)


class Vgm:
    def __init__(self):
        self.data = bytearray()

    def wr(self, reg, value, chip=0):
        self.data += bytes((0x5A if chip == 0 else 0xAA,
                            reg & 0xFF, value & 0xFF))

    def wait(self, samples):
        while samples > 0:
            n = min(samples, 65535)
            self.data += bytes((0x61, n & 0xFF, (n >> 8) & 0xFF))
            samples -= n

    def end(self):
        self.data.append(0x66)


def set_tone(vgm, chip, chip_index, fnum, block=4):
    """A clean single-carrier OPL2 patch for the given channel 0."""
    mod = 0x00
    car = 0x03
    # AM/VIB/EG/KSR/MULT
    vgm.wr(0x20 + mod, 0x21, chip)
    vgm.wr(0x20 + car, 0x21, chip)
    # KSL/TL: modulator silent, carrier full volume
    vgm.wr(0x40 + mod, 0x3F, chip)
    vgm.wr(0x40 + car, 0x00, chip)
    # AR/DR: instant attack, no decay
    vgm.wr(0x60 + mod, 0xF0, chip)
    vgm.wr(0x60 + car, 0xF0, chip)
    # SL/RR: no sustain drop, fast release
    vgm.wr(0x80 + mod, 0x0F, chip)
    vgm.wr(0x80 + car, 0x0F, chip)
    # waveform select
    vgm.wr(0xE0 + mod, 0x00, chip)
    vgm.wr(0xE0 + car, 0x00, chip)
    # FM, feedback 0
    vgm.wr(0xC0 + chip_index, 0x00, chip)
    # frequency
    vgm.wr(0xA0 + chip_index, fnum & 0xFF, chip)
    vgm.wr(0xB0 + chip_index,
           ((fnum >> 8) & 0x03) | ((block & 7) << 2) | 0x20, chip)


def make_header(data, total_samples, loop_samples, loop_offset=None,
                clock=CLOCK, gd3=b"", version=0x150, ym2151_clock=0):
    header = bytearray(DATA_OFFSET)
    header[0:4] = b"Vgm "
    header[0x08:0x0C] = u32(version)
    header[0x18:0x1C] = u32(total_samples)
    header[0x1C:0x20] = u32(0 if loop_offset is None
                           else loop_offset - 0x1C)
    header[0x20:0x24] = u32(loop_samples)
    header[0x24:0x28] = u32(50)
    header[0x30:0x34] = u32(ym2151_clock)
    header[0x34:0x38] = u32(DATA_OFFSET - 0x34)
    header[0x50:0x54] = u32(clock)

    data_abs = DATA_OFFSET
    gd3_abs = data_abs + len(data)
    eof_abs = gd3_abs + len(gd3)
    header[0x04:0x08] = u32(eof_abs - 4)
    if gd3:
        header[0x14:0x18] = u32(gd3_abs - 0x14)
    return bytes(header) + bytes(data) + gd3


def gd3_tag(title):
    strings = [title, "", "OPL2 Test", "", "YM3812", "",
               "OpenCode", "", "2026", "OpenCode", "Generated test file."]
    payload = b"".join(s.encode("utf-16-le") + b"\x00\x00" for s in strings)
    return b"Gd3 " + u32(0x100) + u32(len(payload)) + payload


def write(name, blob):
    path = OUT / name
    path.write_bytes(blob)
    print(f"wrote {path.name}: {len(blob)} bytes")


def short_track(loop):
    vgm = Vgm()
    set_tone(vgm, 0, 0, 0x1AC)          # A4
    vgm.wait(44100)
    vgm.wr(0xB0, 0x00)                  # key off
    vgm.wait(22050)
    vgm.end()
    data = vgm.data
    total = 44100 + 22050
    loop_offset = DATA_OFFSET if loop else None
    loop_samples = total if loop else 0
    blob = make_header(data, total, loop_samples, loop_offset,
                       gd3=gd3_tag("Short Loop" if loop else "Short End"))
    write("short_loop.vgm" if loop else "short_end.vgm", blob)


def dual_pan():
    vgm = Vgm()
    set_tone(vgm, 0, 0, 0x1AC, block=4)  # left chip: A4
    set_tone(vgm, 1, 0, 0x24B, block=4)  # right chip: E5
    vgm.wait(44100 * 2)
    vgm.end()
    data = vgm.data
    clock = CLOCK | 0x40000000 | 0x80000000
    blob = make_header(data, 44100 * 2, 0, None, clock=clock,
                       gd3=gd3_tag("Dual Hard Pan"))
    write("dual_pan.vgm", blob)


def unsupported_chip():
    vgm = Vgm()
    vgm.data += bytes((0x54, 0x08, 0x00))  # YM2151 write, must be skipped
    vgm.data += bytes((0x55, 0x08, 0x00))  # YM2203 write, must be skipped
    set_tone(vgm, 0, 0, 0x1AC)
    vgm.wait(44100)
    vgm.wr(0xB0, 0x00)
    vgm.wait(22050)
    vgm.end()
    blob = make_header(vgm.data, 44100 + 22050, 0, None,
                       ym2151_clock=3579545, gd3=gd3_tag("Unsupported Chip"))
    write("unsupported_chip.vgm", blob)


def loud_mix():
    """Nine carriers at once: the mix must keep headroom instead of clipping."""
    vgm = Vgm()
    op_offset = [0, 1, 2, 8, 9, 10, 16, 17, 18]
    for ch in range(9):
        mod = op_offset[ch]
        car = mod + 3
        vgm.wr(0x20 + mod, 0x21)        # modulator: EG-type, MULT=1
        vgm.wr(0x20 + car, 0x21)
        vgm.wr(0x40 + mod, 0x3F)        # modulator silent
        vgm.wr(0x40 + car, 0x08)        # carrier at -6 dB
        vgm.wr(0x60 + mod, 0xF0)        # instant attack, no decay
        vgm.wr(0x60 + car, 0xF0)
        vgm.wr(0x80 + mod, 0x0F)
        vgm.wr(0x80 + car, 0x0F)
        vgm.wr(0xE0 + mod, 0x00)
        vgm.wr(0xE0 + car, 0x00)
        vgm.wr(0xC0 + ch, 0x00)         # FM, feedback 0
        vgm.wr(0xA0 + ch, 0xAC)
        vgm.wr(0xB0 + ch, 0x01 | (4 << 2) | 0x20)
    vgm.wait(44100)
    vgm.end()
    blob = make_header(vgm.data, 44100, 0, None, gd3=gd3_tag("Loud Mix"))
    write("loud_mix.vgm", blob)


def retrigger():
    """Key-off and key-on inside one wait: the envelope must restart.

    The carrier uses SL=15 and DR=7, so without a retrigger it fades to
    silence in a few seconds even though the VGM keeps keying the note.
    """
    vgm = Vgm()
    set_tone(vgm, 0, 0, 0x1AC)
    vgm.wr(0x63, 0xF7)                  # carrier AR=15, DR=7
    vgm.wr(0x83, 0xF0)                  # carrier SL=15, RR=0
    vgm.wait(11025)
    for _ in range(48):                 # 12 seconds, retrigger every 0.25 s
        vgm.wr(0xB0, ((0x1AC >> 8) & 0x03) | (4 << 2))
        vgm.wr(0xB0, ((0x1AC >> 8) & 0x03) | (4 << 2) | 0x20)
        vgm.wait(11025)
    vgm.end()
    total = 49 * 11025
    blob = make_header(vgm.data, total, 0, None, gd3=gd3_tag("Retrigger"))
    write("retrigger.vgm", blob)


def bad_files():
    (OUT / "bad.vgm").write_bytes(b"this is not a VGM file\n")
    print("wrote bad.vgm")
    blob = make_header(b"\x66", 0, 0, None, clock=0, ym2151_clock=3579545)
    write("no_opl2.vgm", blob)


def main():
    short_track(False)
    short_track(True)
    dual_pan()
    loud_mix()
    retrigger()
    unsupported_chip()
    bad_files()


if __name__ == "__main__":
    main()
