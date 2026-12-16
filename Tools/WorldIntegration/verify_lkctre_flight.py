"""Compare Unreal's command replay with the native JSBSim trace."""

import csv
import hashlib
import json
import math
import re
from pathlib import Path

import numpy as np
from PIL import Image, ImageStat

out = Path(__file__).resolve().parents[2] / "unreal/Saved/LKCTREFlight"
with (out / "reference.csv").open() as stream:
    reference = list(csv.DictReader(stream))
with (out / "check.csv").open() as stream:
    actual = list(csv.DictReader(stream))
events = json.loads((out / "circuit.json").read_text())
if (
    not actual
    or int(actual[-1]["step"]) != events["steps"]
    or len(actual) < len(reference)
):
    raise ValueError("Missing end of Unreal flight")
if (
    actual[-1]["wow"] != "1"
    or actual[-1]["runway"] != "1"
    or float(actual[-1]["rpm"]) > 5
    or abs(float(actual[-1]["groundSpeed"])) > 0.1
):
    raise ValueError("Unreal did not stop on the runway with the engine off")
peak = 0.0
for expected, measured in zip(reference, actual):
    if int(measured["step"]) != round(float(expected["time"]) * 240) + 1:
        raise ValueError("Unreal/JSBSim step mismatch")
    for key in (
        "east",
        "south",
        "up",
        "roll",
        "pitch",
        "heading",
        "ias",
        "rpm",
        "wow",
        "runway",
        "agl",
        "groundSpeed",
        "running",
    ):
        diff = abs(float(measured[key]) - float(expected[key]))
        if not math.isfinite(diff) or diff > 0.001:
            raise ValueError(f"{key} mismatch at {measured['step']}")
        if key in ["east", "south", "up"]:
            peak = max(peak, diff)


def check_capture(name, exterior=False):
    path = out / name
    if (
        not path.is_file()
        or path.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
    ):
        raise ValueError(f"Missing fresh screenshot {path}")
    # Sample inside the three numeric windows, excluding pointers, ticks and
    # outlines. A frame with only the shapes (e.g. a missing font) must fail.
    with Image.open(path) as frame:
        scale = min(frame.width / 1280, frame.height / 720)
        for label, x, y, w, h in (
            ("IAS", 69 * scale, frame.height * 0.46, 80, 32),
            ("AGL", frame.width - 69 * scale, frame.height * 0.46, 80, 32),
            ("HDG", frame.width / 2, 46 * scale, 64, 23),
        ):
            dx, dy = w * scale / 2, h * scale / 2
            box = tuple(round(v) for v in (x - dx, y - dy, x + dx, y + dy))
            hist = frame.crop(box).convert("L").histogram()
            pixels = sum(hist)
            visible = sum(hist[:85]) > pixels * 0.5 and sum(hist[215:]) > pixels * 0.02
            if visible != exterior:
                raise ValueError(
                    f"Unexpected {label} readout in {name}, expected visible={exterior}"
                )


exterior_seconds = (15, 30, 46, 60, 94, 110, 112, 115, 132, 161, 164, 173, 204, 256)
for t in exterior_seconds:
    check_capture(f"flight-{t}.png", True)
for t in (5, 26, 143, 250):
    check_capture(f"flight-{t}.png")
check_capture("exterior-rain.png", True)
check_capture("exterior-hidden.png")
check_capture("exterior-restored.png", True)
events.update(exteriorHudSeconds=exterior_seconds, exteriorHudToggleVerified=True)
# The circuit starts at local noon and accelerates only the sky from second
# 60 to 204. Check every fixed-step sample, including both rate changes.
wraps = 0
previous_time = 0
for row in actual:
    step = int(row["step"])
    fast_ticks = min(max(0, step - 60 * 240), 144 * 240)
    expected_time = (43200 + (step + fast_ticks * 599) / 240) % 86400
    rate = 600 if 60 * 240 < step <= 204 * 240 else 1
    seconds = float(row["localSeconds"])
    if (
        not math.isclose(seconds, expected_time, abs_tol=0.000001)
        or int(row["dayRate"]) != rate
    ):
        raise ValueError(f"Incorrect local clock at flight step {step}")
    wraps += seconds < previous_time
    previous_time = seconds
if wraps != 1:
    raise ValueError("The circuit must pass through midnight once")


def sky_mean(name):
    with Image.open(out / name) as frame:
        # Keep HUD, airplane and instruments outside the sky sample.
        w, h = frame.size
        sky = frame.crop(
            (w // 3, round(0.14 * h), 2 * w // 3, round(0.23 * h))
        ).convert("RGB")
        return [round(v, 1) for v in ImageStat.Stat(sky).mean]


noon, dusk, midnight, dawn, next_noon = [
    sky_mean(f"flight-{t}.png") for t in (46, 110, 132, 164, 204)
]
if not (
    sum(midnight) < 0.45 * min(sum(noon), sum(next_noon))
    and midnight[2] > midnight[0]
    and dusk[0] > dusk[2]
    and dawn[0] > dawn[2]
):
    raise ValueError(
        f"Invalid visual day cycle: {noon} {dusk} {midnight} {dawn} {next_noon}"
    )
events.update(clockWraps=wraps, dayCycleSkyRgb=[noon, dusk, midnight, dawn, next_noon])

report = json.loads((out / "landscape.json").read_text())
if len(report["tiles"]) != 25 or not all(
    tile["trees"] and tile["triangles"] for tile in report["tiles"].values()
):
    raise ValueError("Incomplete flight region")
for index in range(5):
    path = out / f"region-{index}.png"
    if (
        not path.is_file()
        or path.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
    ):
        raise ValueError(f"Missing landscape capture {index}")
events["outerRegion"] = report["outer"]
input_csv = out / "input.csv"
replay = out / "input-replay.csv"
if (
    input_csv.read_bytes() != replay.read_bytes()
    or min(input_csv.stat().st_mtime, replay.stat().st_mtime)
    < (out / "circuit.bin").stat().st_mtime
):
    raise ValueError("Missing or different input replay")
with input_csv.open() as stream:
    samples = list(csv.DictReader(stream))
panel = samples[180:]
samples = samples[:180]
if not (
    len(samples) == 180
    and any(float(row["rpm"]) > 1300 for row in samples)
    and max(float(row["groundSpeed"]) for row in samples) > 3
    and abs(float(samples[0]["heading"]) - float(samples[-1]["heading"])) > 1
    and float(samples[-1]["groundSpeed"]) < 0.1
    and float(samples[-1]["rpm"]) < 5
):
    raise ValueError("Controller or brakes did not respond")
# These observations follow injected key and mouse events on the player controller.
# Inspect the actual camera rotation and the settled physics samples separately.
input_log = (out / "input.log").read_text(encoding="utf-8-sig", errors="replace")
views = {}
for name, yaw, pitch in re.findall(
    r"LKCTRE view (\w+) yaw ([-\d.]+) pitch ([-\d.]+)", input_log
):
    capture = out / f"wx-{name}.png"
    if (
        not capture.is_file()
        or capture.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
    ):
        raise ValueError(f"Missing fresh camera capture {name}")
    views[name] = (float(yaw), float(pitch))
if not (
    set(views) == {"scattered", "rain", "fog", "clear", "panel"}
    and views["scattered"][0] > 10
    and views["scattered"][1] > -8
    and views["rain"] == views["fog"] == views["clear"] == (0.0, -13.0)
    and views["panel"][1] < -20
):
    raise ValueError(f"Cockpit look or recenter failed {views}")
if "LKCTRE weather ready" not in input_log or "Failed to compile Material" in input_log:
    raise ValueError("Check weather setup and shader compilation in input.log")
for index, sky, visibility, rain in [
    (0, 0, 30000, 0),
    (38, 1, 22000, 0),
    (82, 2, 4200, 9),
    (125, 3, 650, 0),
    (179, 0, 30000, 0),
]:
    sample = samples[index]
    if (int(sample["sky"]), float(sample["visibility"]), float(sample["rain"])) != (
        sky,
        visibility,
        rain,
    ):
        raise ValueError(f"Unexpected weather at step {sample['step']}")
if not (
    float(samples[82]["friction"])
    < float(samples[38]["friction"])
    == float(samples[-1]["friction"])
    == 1.0
    and float(samples[82]["windNorth"]) > 3
    and float(samples[38]["ias"]) > 2
    and float(samples[38]["groundSpeed"]) < 0.1
    and float(samples[-1]["windNorth"]) == float(samples[-1]["windEast"]) == 0.0
):
    raise ValueError("Unexpected wind, airspeed or wet runway response")
events.update(
    cockpitViews=views, weatherCycle=["clear", "scattered", "rain", "fog", "clear"]
)
# Exercise T, Shift+T, N in the rain, Y and the held clock. Replay above
# compares all local times and speed settings together with flight inputs.
rates = [int(row["dayRate"]) for row in samples]
rates = [rate for i, rate in enumerate(rates) if not i or rate != rates[i - 1]]
held = {row["localSeconds"] for row in samples if row["dayRate"] == "0"}
if not (
    rates == [1, 60, 600, 3600, 0, 1]
    and len(held) == 1
    and 46800 < float(samples[3]["localSeconds"]) < 46801
    and 43200 < float(samples[6]["localSeconds"]) < 43201
    and float(samples[71]["localSeconds"]) < 2
    and int(samples[71]["sky"]) == 2
    and 43200 <= float(samples[82]["localSeconds"]) < 43202
):
    raise ValueError(f"Clock controls or rain/night combination failed, rates {rates}")
night_rain = out / "clock-rain-night.png"
if (
    not night_rain.exists()
    or night_rain.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
):
    raise ValueError("Missing new night rain capture")
events.update(dayRates=rates, clockControlsVerified=True)

# The second part of the controller check uses only player-controller mouse events.
# Keep the original keyboard and weather checks on their original 18-second span.
targets = re.findall(r"LKCTRE mouse target (\d+) picked (-?\d+)", input_log)
if (
    len(targets) != 104
    or {int(n) for n, _ in targets} != set(range(21, 90))
    or any(wanted != actual_part for wanted, actual_part in targets)
    or "LKCTRE panel reachable 69" not in input_log
    or "LKCTRE panel returned 1" not in input_log
):
    raise ValueError(f"Panel picking or return to pilot view failed {targets}")
for name in (
    "panel-controls",
    "panel-power",
    "panel-reference",
    "lights-panel",
    "lights-pilot",
    "lights-on",
    "lights-off",
):
    image = out / f"{name}.png"
    if (
        not image.exists()
        or image.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
    ):
        raise ValueError(f"Missing fresh panel capture {name}")
if len(panel) != 1970:
    raise ValueError("Incomplete panel telemetry")


def reading(frame, field):
    row = panel[frame // 2]
    if int(row["step"]) != 4321 + frame * 12:
        raise ValueError(f"Wrong panel sample {frame}")
    return float(row[field])


if not (
    reading(6, "brake") == 0
    and reading(14, "brake") == 1
    and reading(40, "master") == 0
    and reading(40, "ignition") == 1
    and reading(40, "rpm") == 0
    and reading(40, "flaps") == 0.4
    and reading(40, "pfdLevel") == reading(40, "mfdLevel") == 0
    and reading(50, "master") == 1
    and reading(68, "flaps") == 1
    and reading(76, "trim") > 0
    and reading(86, "hdgRef") == 148
    and reading(96, "mfd") == 2
    and int(reading(102, "options")) & (1 << 5)
    and 0 < reading(116, "pfdLevel") < 1
    and reading(130, "rpm") > 1000
    and reading(130, "running") == 1
    and reading(146, "flaps") == 0.4
    and 0.6 < reading(160, "mixture") < 1
    and 0 < reading(130, "throttle") < reading(160, "throttle")
    and reading(174, "mfd") == 1
    and reading(186, "mixture") == 0
    and reading(186, "fuel") == 1
    and reading(186, "running") == 0
    and reading(198, "fuel") == 0
    and reading(240, "pfdLevel") == 0
    and reading(240, "mfdLevel") == 1
    and reading(256, "pfdLevel") == reading(160, "pfdLevel")
    and reading(318, "ignition") == 0
    and reading(318, "fuel") == 1
    and reading(318, "throttle") == 0
    and reading(318, "mixture") == 1
    and reading(318, "rpm") < 5
    and reading(318, "groundSpeed") < 0.1
):
    raise ValueError("Unexpected panel response. Inspect input.csv from step 4321.")
# The rockers latch independently of battery power. Check both the recorded
# position and the effective state feeding the live aircraft lights.
for frame, nav, landing, battery in (
    (294, 0, 0, 1),
    (304, 1, 0, 1),
    (314, 1, 1, 1),
    (614, 1, 1, 0),
    (624, 1, 1, 1),
    (736, 1, 0, 1),
    (746, 0, 0, 1),
):
    switches = int(reading(frame, "switches"))
    if not (
        reading(frame, "master") == battery
        and (switches >> 18) & 3 == nav + 2 * landing
        and reading(frame, "navLight") == nav * battery
        and reading(frame, "landingLight") == landing * battery
    ):
        raise ValueError(f"Incorrect switched exterior lights at frame {frame}")
events.update(exteriorPowerVerified=True)


# Verify the rendered result as well as the replayed electrical state. Both
# exterior frames have the aircraft parked in the same pose without the HUD.
def lighting_frame(name):
    path = out / (name + ".png")
    if (
        not path.is_file()
        or path.stat().st_mtime < (out / "circuit.bin").stat().st_mtime
    ):
        raise ValueError(f"Missing fresh flight capture {name}")
    with Image.open(path) as frame:
        return np.asarray(frame.convert("RGB"), dtype=np.int16)


# Verify both the rendered page selection and what the simulated aircraft actually received.
for index, frame in enumerate((900, 918, 928, 948)):
    view = lighting_frame(f"systems-{frame}")
    if view.shape != (1080, 1920, 3):
        raise ValueError(f"Wrong systems capture size at frame {frame}")
    markers = [view[182:185, x - 40 : x + 40, 1].mean() for x in (320, 740, 1160, 1580)]
    if markers[index] < 180 or sum(v > 150 for v in markers) != 1:
        raise ValueError(f"Wrong systems page at frame {frame}")
    if frame == 918 and view[290:790, 1110:1610].std() < 25:
        raise ValueError("GPS chart missing from F7")
map_view = lighting_frame("gps-airborne")
if (
    map_view.shape != (720, 1280, 3)
    or map_view[130:366, 895:1130].std() < 23
    or map_view[108:125, 1050:1125].mean() > 70
):
    raise ValueError("Missing inflight moving map")
if not (
    reading(50, "starter")
    and reading(50, "amps") < -100
    and reading(130, "busV") > 27
    and reading(130, "oilPsi") > 10
    and abs(reading(928, "kg") - reading(918, "kg") - 5) < 0.01
    and reading(948, "failures") == 1
    and reading(948, "busV") == reading(948, "gps") == reading(948, "radio") == 0
    and reading(958, "gps") == reading(958, "radio") == 1
    and reading(998, "comKhz") == 118000
    and reading(1018, "comKhz") == 123450
    and "Trainer COM 123450  LOCAL" in input_log
    and "Trainer COM 118000  WX" in input_log
):
    raise ValueError("Unexpected power, load, fault or radio response in input.csv")
if (
    "-flightsoundcheck" in input_log.lower()
    and len(re.findall(r"Trainer COM audio \d+ samples", input_log)) != 2
):
    raise ValueError("Missing audio for one or both radio channels")
if not (
    reading(1356, "manual") == 1
    and reading(1356, "selector") == 3
    and reading(1356, "mixture") == reading(1356, "busV") == 0
    and reading(1428, "magnetos") == 3
    and reading(1428, "selector") == 2
    and reading(1428, "mixture") > 0.99
    and reading(1428, "starter") == reading(1428, "running") == 0
    and reading(1440, "starter")
    and reading(1536, "running")
    and not reading(1536, "gps")
    and reading(1554, "gps")
    and reading(1752, "busV") == reading(1752, "running") == 0
    and reading(1752, "rpm") < 5
):
    raise ValueError("Manual start or shutdown failed on F7")
events.update(
    systemsPanelVerified=True,
    manualStartStopVerified=True,
    gpsMapVerified=True,
    radioChannelsKhz=[123450, 118000],
)


on, off = (lighting_frame("lights-" + name) for name in ("on", "off"))
if on.shape != off.shape or on.shape[:2] != (1080, 1920):
    raise ValueError("Unexpected exterior lighting camera")
change = on - off
left = change[530:585, 400:475]
right = change[530:585, 1445:1520]
tail = change[682:755, 935:985]
beam = float(change[360:470, 800:910].mean())
if not (
    np.count_nonzero(left[:, :, 0] - left[:, :, 1] > 90) > 40
    and np.count_nonzero(right[:, :, 1] - right[:, :, 0] > 90) > 40
    and np.count_nonzero(tail.min(axis=2) > 90) > 30
    and beam > 55
):
    raise ValueError("Missing position light or landing beam in exterior captures")
events.update(renderedAircraftLightsVerified=True, landingBeamGain=round(beam, 1))

# F6, arrows and Enter on the same player controller as the manual flight.
if not (
    reading(962, "sky") == 4
    and reading(962, "rain") == 20
    and reading(962, "visibility") == 2500
    and reading(962, "cover") == 1
    and reading(962, "cloudBase") == 800
    and reading(962, "windEast") > 5
    and reading(962, "friction") < reading(816, "friction")
    and reading(1090, "sky") == 6
    and reading(1090, "season") == 3
    and reading(1090, "rain") == 6
    and reading(1164, "season") == 2
    and reading(1164, "customWeather") == 1
    and reading(1164, "autoWeather") == 1
    and reading(1164, "effectQuality") == 1
    and reading(1290, "season") == 1
    and reading(1290, "rain") == 0
    and reading(1290, "effectQuality") == 0
    and reading(1290, "autoWeather") == 0
    and reading(1340, "autoWeather") == 1
    and reading(3134, "sky") == 0
    and reading(3138, "sky") == 1
    and 0.16 < reading(3486, "cover") < 0.30
    and reading(3900, "cover") == 0.48
    and reading(3900, "visibility") == 22000
):
    raise ValueError("Unexpected F6 weather, effects or season response")
strike = re.search(r"LKCTRE storm strike (\d+) m, thunder delay ([\d.]+) s", input_log)
if not (
    strike
    and abs(float(strike[2]) - int(strike[1]) / 343) < 0.01
    and "LKCTRE thunder playback requested" in input_log
):
    raise ValueError("Missing or mistimed storm effect")
for name in (
    "climate-settings",
    "climate-flash",
    "climate-autumn",
    "climate-storm",
    "climate-clear",
    "climate-winter",
    "country-summer",
    "country-autumn",
    "country-winter",
    "country-woods",
    "country-shower",
    "country-storm",
    "country-clouds",
    "country-road",
    "inside-clouds",
    "above-clouds",
):
    if lighting_frame(name).std() < 3:
        raise ValueError(f"Empty environment capture {name}")
# A long bright streak must be visible against the dark cloud at a known
# observer heading. Test the airport surface separately from village roofs.
storm_sky = lighting_frame("country-storm")[175:315, 680:940]
stroke = np.count_nonzero((storm_sky.min(axis=2) > 227).any(axis=1))
if stroke < 60:
    raise ValueError(f"No rendered lightning in storm sky ({stroke} rows)")
events["lightningRows"] = int(stroke)
turf = lighting_frame("climate-clear")[400:515, 730:1280]
snow = lighting_frame("climate-winter")[400:515, 730:1280]
if (turf[:, :, 1] - turf[:, :, 2]).mean() < 15 or (
    snow[:, :, 2] - snow[:, :, 0]
).mean() < 6:
    raise ValueError("Snow did not reach the airport surface")
events["winterAirfieldVerified"] = True
warm, cold = (lighting_frame("country-" + name) for name in ("summer", "winter"))
delta = float(np.abs(cold - warm).mean())
if delta < 12 or cold[:, :, 2].mean() <= cold[:, :, 0].mean():
    raise ValueError("Season did not change the rendered ground")
events.update(
    weatherSettingsVerified=True,
    thunderDelaySeconds=float(strike[2]),
    seasonMeanPixelChange=round(delta, 1),
)

# Use a band above the foreground street pools to count bright, warm
# window pixels at a fixed viewpoint. Measure retained lamps on three
# streets independently of the windows, including after residents go to bed.
windows = []
street_pools = []
for time in ("evening", "late", "night"):
    scene = lighting_frame("village-" + time)
    r, g, b = scene[120:390].transpose(2, 0, 1)
    windows.append(int(np.count_nonzero((r > 215) & (g > 190) & (b > 135))))
    pool_samples = [
        scene[655:703, 460:506, 0],
        scene[445:468, 725:763, 0],
        scene[564:594, 894:934, 0],
    ]
    street_pools.append([round(float(region.mean()), 1) for region in pool_samples])
    if min(street_pools[-1]) < 80:
        raise ValueError(f"Street lights faded with the houses at {time}")
if not (windows[0] > windows[1] > windows[2] and windows[2] < windows[0] * 0.2):
    raise ValueError(f"Unexpected overnight window lighting {windows}")
if np.ptp(street_pools, axis=0).max() > 25:
    raise ValueError(f"Street lights changed with occupancy: {street_pools}")
overflight = lighting_frame("village-overflight")
r, g, b = overflight[245:500].transpose(2, 0, 1)
warm_area = int(np.count_nonzero((r > 65) & (r > 1.3 * g) & (g > 1.25 * b)))
hot_points = int(np.count_nonzero(r > 220))
if warm_area < 1000 or hot_points > 100:
    raise ValueError(
        f"Village lighting missing or too bright from 335 m: {warm_area}, {hot_points}"
    )
events.update(
    streetPoolRed=street_pools, villageWarmPixels=warm_area, villageHotPixels=hot_points
)
approach = lighting_frame("strip-approach")
h, w, _ = approach.shape
r, g, b = approach[
    round(0.44 * h) : round(0.51 * h), round(0.47 * w) : round(0.53 * w)
].transpose(2, 0, 1)
if not (
    np.count_nonzero((g > 175) & (g > r + 75)) > 10
    and np.count_nonzero((r > 160) & (r > g + 75)) > 10
    and np.count_nonzero((r > 215) & (g > 190) & (b > 135)) > 15
):
    raise ValueError("Missing threshold, end or edge lights on approach")
events.update(villageBrightPixels=windows, runwayLightingVerified=True)


# Power switches and breakers are operated in pairs. A state change
# must be observable until the second click restores the original mask.
for index in range(12):
    frame = 320 + 8 * index
    changed = 1 << (index + 6)
    if (
        int(reading(frame, "switches")) ^ int(reading(frame + 2, "switches"))
    ) != changed or reading(frame + 6, "switches") != reading(frame, "switches"):
        raise ValueError(f"Switch or breaker {index} did not respond")
for side, field in enumerate(("pfd", "mfd")):
    for page in range(6):
        frame = 320 + 4 * (30 + 20 * side + 14 + page) + 2
        if reading(frame, field) != page:
            raise ValueError(f"Page {page} missing on {field}")
events.update(
    panelTargets=69,
    panelMouseActions=len(targets),
    panelReplaySamples=len(panel),
    panelVerified=True,
)

events.update(inputReplaySamples=len(samples) + len(panel), inputReplayIdentical=True)
log = (out / "check.log").read_text(encoding="utf-8-sig", errors="replace")
for expected_log in (
    "Flying Trainer One geometry loaded, 90 components",
    f"LKCTRE static region ready, 25 tiles, {report['outer']['triangles']} outer faces, {report['outer']['trees']} trees",
    f"LKCTRE circuit finished {events['steps']} steps",
):
    if expected_log not in log:
        raise ValueError(f"Missing editor confirmation: {expected_log}")
country = json.loads((out / "country.json").read_text())
static = sum(v for k, v in country.items() if k[0].isupper())
if not (
    f"LKCTRE country ready: {static} props, {country['routes']} paths, {country['mist']} valleys"
    in log
    and country["traffic"] + country["tractors"] + country["birds"] == country["routes"]
    and min(
        country[k]
        for k in (
            "traffic",
            "tractors",
            "birds",
            "mist",
            "Steeple",
            "Pylon",
            "Pole",
            "Cable",
            "Hedge",
            "Garden",
            "Cow",
            "Deer",
        )
    )
    > 0
):
    raise ValueError("Missing or incomplete country layers")
stands = re.findall(
    r"LKCTRE forest spruce (\d+) pine (\d+) birch (\d+) broadleaf (\d+)", log
)
airport = re.search(
    r"LKCTRE seasonal airport: 2 surfaces, 4 plant groups, (\d+) trees", log
)
species = np.asarray(stands, dtype=int).sum(axis=0)
if (
    not airport
    or len(stands) != 26
    or not np.all(species > 0)
    or species.sum() != report["outer"]["trees"] + int(airport[1])
    or sum(map(int, stands[-1])) != int(airport[1])
):
    raise ValueError("Forest replacement changed the regional tree count")
events.update(
    autoWeatherTransitionVerified=True,
    airfieldTrees=int(airport[1]),
    treesByType=dict(zip(("spruce", "pine", "birch", "broadleaf"), species.tolist())),
    countryProps=static,
    movingPaths=country["routes"],
    valleyMistSites=country["mist"],
)
lights = re.search(
    r"LKCTRE lights ready, (\d+) street lamps, (\d+) edge and (\d+) threshold lights",
    log,
)
lamps = json.loads((out / "streetlights.json").read_text())
with (out / "night.bin").open("rb") as stream:
    if hashlib.file_digest(stream, "sha256").hexdigest() != lamps["sha256"]:
        raise ValueError("Light placement changed after baking")
if (
    lamps["primaryBefore"] + lamps["secondaryBefore"] != 3621
    or lamps["primaryAfter"] != lamps["primaryBefore"]
    or lamps["secondaryAfter"] != round(lamps["secondaryBefore"] * 0.75)
    or not lights
    or tuple(map(int, lights.groups()))
    != (lamps["primaryAfter"] + lamps["secondaryAfter"], 14, 14)
):
    raise ValueError("Incomplete LKCTRE street or runway lights")
events.update(
    streetLightPlacement=lamps,
    streetLights=int(lights[1]),
    runwayEdgeLights=int(lights[2]),
    runwayThresholdLights=int(lights[3]),
)
match = re.search(r"LKCTRE visual maximum error ([0-9.]+) cm", log)
if not match or float(match[1]) > 1:
    raise ValueError("Missing or inaccurate aircraft-to-terrain alignment")
events["visualPositionErrorCm"] = float(match[1])
events.update(unrealSamples=len(actual), maxAxisDifferenceM=peak, verified=True)
(out / "verified.json").write_text(json.dumps(events, indent=2))
print(events)
