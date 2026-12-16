"""Check the UE render callback and the standalone flight mixer at two sample rates."""

import json
import re
import wave
from pathlib import Path

import numpy as np

OUT = Path(__file__).resolve().parents[2] / "unreal/Saved/LKCTREFlight"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def pcm(path):
    data = np.fromfile(path, dtype="<f4").reshape(-1, 2)
    require(
        len(data) and np.isfinite(data).all() and np.abs(data).max() < 0.85,
        f"Missing, invalid or overloaded audio in {path}",
    )
    return data


def write_wav(name, data, rate):
    with wave.open(str(OUT / name), "wb") as target:
        target.setparams((2, 2, rate, 0, "NONE", "NONE"))
        target.writeframes(np.rint(data * 32767).astype("<i2").tobytes())


def rms(data):
    return float(np.mean(data**2) ** 0.5)


def verify_mixer(rate):
    data = pcm(OUT / f"sound-{rate}.f32")
    require(len(data) == 40 * rate, "Incomplete sound fixture")
    demo = data[: 24 * rate]
    if rate == 48000:
        write_wav("flight-sound-preview.wav", demo, rate)
    tests = data[24 * rate :].reshape(-1, rate, 2)
    names = (
        "idle",
        "lightLoad",
        "power",
        "outside",
        "reducedThrottle",
        "grass",
        "asphalt",
        "rain",
        "snow",
        "air",
        "click",
        "touchdown",
        "starter",
        "flex",
        "nature",
        "silence",
    )
    levels = dict(zip(names, map(rms, tests), strict=True))
    require(
        levels["silence"] == 0 and min(list(levels.values())[:-1]) > 0.0005,
        "Layer missing or leaking",
    )
    require(
        levels["power"] > levels["lightLoad"] * 1.15
        and levels["power"] > levels["reducedThrottle"] * 1.05,
        "Power or throttle has no effect",
    )
    require(
        levels["grass"] > levels["asphalt"] * 1.4
        and levels["rain"] > levels["snow"] * 3,
        "Surface or precipitation mix lost",
    )
    require(
        rms(np.diff(tests[3], axis=0)) > 2 * rms(np.diff(tests[2], axis=0)),
        "Cabin filtering lost",
    )
    require(rms(demo[:, 0] - demo[:, 1]) > 0.002, "Stereo channels identical")
    spectrum = np.abs(np.fft.rfft(tests[2].mean(axis=1)))
    require(abs(np.argmax(spectrum) - 2400 / 30) <= 2, "Propeller cadence wrong")
    for k in (10, 11):
        require(
            rms(tests[k, : rate // 10]) > 50 * rms(tests[k, rate // 2 :]),
            "Transient failed to decay",
        )
    return {"rms": levels, "peak": float(np.abs(demo).max())}


def verify_game(circuit=False):
    log = (OUT / ("check.log" if circuit else "input.log")).read_text(
        encoding="utf-8-sig", errors="replace"
    )
    check = re.search(
        r"LKCTRE audio check (\d+) stereo frames at (\d+) Hz, ([\d.]+) hp, "
        r"(\d+) clicks, (\d+) contacts, (\d+) cutoffs",
        log,
    )
    require(
        check and "LKCTRE audio capture failed" not in log,
        "Missing current Unreal audio check",
    )
    frames, rate, hp, clicks, contacts, cutoffs = check.groups()
    rate = int(rate)
    path = OUT / ("circuit-audio.f32" if circuit else "flight-audio.f32")
    require(
        path.stat().st_mtime >= (OUT / "circuit.bin").stat().st_mtime,
        "Stale game capture",
    )
    data = pcm(path)
    if circuit:
        require(
            int(contacts) >= 1 and int(cutoffs) >= 1,
            "Missing touchdown or engine shutdown",
        )
    else:
        require(int(clicks) >= 24, "Panel event coverage incomplete")
    require(
        len(data) == int(frames)
        and len(data) >= rate
        and float(hp) > 0
        and int(clicks) > 0,
        "Missing gameplay audio or JSBSim data",
    )
    require(
        rms(data) > 0.001 and rms(data[:, 0] - data[:, 1]) > 0.0001,
        "Silent or mono output",
    )
    if not circuit:
        write_wav("flight-sound-unreal.wav", data, rate)
    return {
        "sampleRate": rate,
        "seconds": len(data) / rate,
        "peak": float(np.abs(data).max()),
        "rms": rms(data),
        "powerHP": float(hp),
        "clicks": int(clicks),
        "contacts": int(contacts),
        "cutoffs": int(cutoffs),
    }


if __name__ == "__main__":
    report = {str(rate): verify_mixer(rate) for rate in (44100, 48000)}
    report["unreal"] = verify_game()
    report["circuit"] = verify_game(circuit=True)
    (OUT / "audio-verification.json").write_text(json.dumps(report, indent=2))
    print(report["unreal"])
