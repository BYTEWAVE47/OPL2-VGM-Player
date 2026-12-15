#!/usr/bin/env python3
"""Automated tests for the VGM core and the offline renderer."""
import math
import shutil
import struct
import subprocess
import sys
import wave
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
RENDER = TESTS / "vgm_render.exe"
DEMO = ROOT / "demo"
DATA = TESTS / "data"
OUT = TESTS / "out"

failures = []
checks = 0


def check(name, condition, detail=""):
    global checks
    checks += 1
    if condition:
        print(f"  ok  {name}")
    else:
        print(f"FAIL  {name}  {detail}")
        failures.append(name)


def run_render(args, timeout=120):
    return subprocess.run([str(RENDER)] + [str(a) for a in args],
                          capture_output=True, text=True,
                          encoding="utf-8", errors="replace",
                          timeout=timeout)


def read_wav(path):
    with wave.open(str(path), "rb") as w:
        channels = w.getnchannels()
        width = w.getsampwidth()
        rate = w.getframerate()
        frames = w.getnframes()
        raw = w.readframes(frames)
    if width != 2:
        raise RuntimeError("expected 16-bit WAV")
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw)
    left = samples[0::channels]
    right = samples[1::channels] if channels > 1 else left
    return {
        "channels": channels,
        "rate": rate,
        "frames": frames,
        "seconds": frames / rate if rate else 0.0,
        "left": left,
        "right": right,
    }


def rms(values):
    if not values:
        return 0.0
    return math.sqrt(sum(float(v) * v for v in values) / len(values))


def positive_peak(values):
    return max((abs(v) for v in values), default=0)


def test_demo():
    print("demo VGM")
    out = OUT / "demo.wav"
    result = run_render([DEMO / "opl2_demo.vgm", out])
    check("demo render exits 0", result.returncode == 0, result.stderr)
    check("demo title from GD3", "Neon Corridor" in result.stdout)
    check("demo is one YM3812", "1 x YM3812" in result.stdout)
    check("demo duration 34 s", "34.000 s" in result.stdout)
    check("demo loop 18 s", "loop 18.000 s" in result.stdout)
    audio = read_wav(out)
    check("demo stereo output", audio["channels"] == 2)
    check("demo native rate", audio["rate"] == 49716)
    check("demo length", 33.8 < audio["seconds"] < 34.3,
          f"{audio['seconds']:.3f}")
    peak = positive_peak(audio["left"])
    level = rms(audio["left"]) / 32768.0
    check("demo audible", peak > 2000 and level > 0.01,
          f"peak={peak} rms={level:.4f}")
    difference = sum(1 for a, b in zip(audio["left"], audio["right"])
                     if a != b)
    check("single-chip mono mix", difference == 0)

    print("compressed VGZ")
    out = OUT / "demo_vgz.wav"
    result = run_render([DEMO / "opl2_demo.vgz", out, "--seconds", "2"])
    check("vgz render exits 0", result.returncode == 0, result.stderr)
    check("vgz metadata", "Neon Corridor" in result.stdout)
    audio = read_wav(out)
    check("vgz length", 1.8 < audio["seconds"] < 2.2,
          f"{audio['seconds']:.3f}")
    check("vgz audible", positive_peak(audio["left"]) > 2000)


def test_dual_pan():
    print("dual YM3812 hard panning")
    out = OUT / "dual_pan.wav"
    result = run_render([DATA / "dual_pan.vgm", out])
    check("dual render exits 0", result.returncode == 0, result.stderr)
    check("dual chip count", "2 x YM3812" in result.stdout)
    audio = read_wav(out)
    left = audio["left"]
    right = audio["right"]
    rl = rms(left)
    rr = rms(right)
    diff = rms([a - b for a, b in zip(left, right)])
    same = sum(1 for a, b in zip(left, right) if a == b)
    check("left audible", rl > 1000, f"rms={rl:.0f}")
    check("right audible", rr > 1000, f"rms={rr:.0f}")
    check("channels independent", diff > 0.7 * max(rl, rr),
          f"rms diff={diff:.0f}")
    check("channels not identical", same < len(left) // 4,
          f"same={same}")


def test_unsupported_and_errors():
    print("unsupported chips and bad files")
    out = OUT / "unsupported.wav"
    result = run_render([DATA / "unsupported_chip.vgm", out,
                         "--seconds", "1"])
    check("unsupported render exits 0", result.returncode == 0,
          result.stderr)
    check("unsupported warning", "другие чипы" in result.stdout)
    check("supported chip still audible",
          positive_peak(read_wav(out)["left"]) > 2000)

    out = OUT / "no_opl2.wav"
    result = run_render([DATA / "no_opl2.vgm", out])
    check("no OPL2 rejected", result.returncode != 0)
    check("no OPL2 message", "YM3812" in result.stderr, result.stderr)

    out = OUT / "bad.wav"
    result = run_render([DATA / "bad.vgm", out])
    check("bad file rejected", result.returncode != 0)
    check("bad file message", "VGM" in result.stderr, result.stderr)


def test_loop():
    print("loop playback")
    out = OUT / "short_loop.wav"
    result = run_render([DATA / "short_loop.vgm", out,
                         "--loop", "--seconds", "3.4"])
    check("loop render exits 0", result.returncode == 0, result.stderr)
    audio = read_wav(out)
    check("loop output continues past file end", audio["seconds"] > 3.0,
          f"{audio['seconds']:.3f}")
    window = audio["left"][int(2.2 * 49716):int(3.2 * 49716)]
    check("loop produces audio after wrap", rms(window) > 700,
          f"rms={rms(window):.0f}")


def test_retrigger():
    print("envelope retrigger")
    out = OUT / "retrigger.wav"
    result = run_render([DATA / "retrigger.vgm", out])
    check("retrigger render exits 0", result.returncode == 0, result.stderr)
    audio = read_wav(out)
    rate = audio["rate"]
    early = rms(audio["left"][:rate * 2])
    late = rms(audio["left"][-rate * 2:])
    check("note survives same-sample key-off/key-on",
          late > 700 and late > early * 0.5,
          f"early={early:.0f} late={late:.0f}")


def test_headroom():
    print("output headroom")
    out = OUT / "loud_mix.wav"
    result = run_render([DATA / "loud_mix.vgm", out, "--seconds", "1"])
    check("loud mix render exits 0", result.returncode == 0, result.stderr)
    audio = read_wav(out)
    left = audio["left"]
    peak = positive_peak(left)
    level = rms(left) / 32768.0
    clipped = sum(1 for v in left if v >= 32767 or v <= -32768)
    check("dense mix does not hard clip", clipped == 0,
          f"clipped={clipped}/{len(left)}")
    check("dense mix peak keeps headroom", peak < 32000, f"peak={peak}")
    check("dense mix level keeps headroom", level < 0.7,
          f"rms={level:.3f}")


def build_renderer():
    gcc = shutil.which("gcc")
    if gcc is None:
        if RENDER.exists():
            print(f"gcc not found; using existing {RENDER.name}")
            return True
        print(f"missing {RENDER} and gcc is not in PATH", file=sys.stderr)
        return False
    cmd = [
        gcc, "-std=c99", "-O2", "-Wall", "-Wextra",
        "-I", str(ROOT / "src"), "-I", str(ROOT / "third_party"),
        str(TESTS / "vgm_render.c"),
        str(ROOT / "src" / "vgm.c"),
        str(ROOT / "src" / "util.c"),
        str(ROOT / "src" / "ym3812.c"),
        str(ROOT / "third_party" / "miniz_tinfl.c"),
        "-o", str(RENDER),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        print(result.stdout, file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        return False
    return True


def main():
    if not build_renderer():
        return 2
    OUT.mkdir(exist_ok=True)
    for child in OUT.iterdir():
        if child.is_file():
            child.unlink()

    subprocess.run([sys.executable, str(TESTS / "make_test_vgm.py")],
                   check=True, capture_output=True, text=True)
    subprocess.run([sys.executable, str(TESTS / "make_edge_vgms.py")],
                   check=True, capture_output=True, text=True)

    test_demo()
    test_dual_pan()
    test_unsupported_and_errors()
    test_loop()
    test_retrigger()
    test_headroom()

    print()
    if failures:
        print(f"{len(failures)} of {checks} checks failed:")
        for name in failures:
            print(f"  - {name}")
        return 1
    print(f"all {checks} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
