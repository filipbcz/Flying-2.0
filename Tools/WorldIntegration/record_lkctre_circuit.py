"""Drive JSBSim using feedback from the previous step. No poses are prescribed."""

import csv
import ctypes as ct
import json
import math

from trainer_driver import Flight, out, sha

model = Flight()
state = model.state
e = s = z = roll = pitch = ias = vs = rpm = runway = agl = gs = running = 0
heading = 147
wow = 1


def clip(v, m=1):
    return min(max(v, -m), m)


def wrap(x):
    return (x + 180) % 360 - 180


trace = []
controls = bytearray()
events = {}
# 0 departure, 1 first turn, 2 downwind, 3 base, 4 final, 5 rollout
stage = 0
stop = None
previous = 0
for k in range(240 * 315):
    t = k / 240
    a = math.radians(146.979216)
    x = e * math.sin(a) - s * math.cos(a)
    y = e * math.cos(a) + s * math.sin(a)
    hd = wrap(heading - 146.979216)
    if stage == 0 and x > 850:
        stage = 1
    if stage == 1 and hd < -160:
        stage = 2
    if stage == 2 and x < -1650:
        stage = 3
    if stage == 3 and -40 < hd < 15:
        stage = 4
    if stage == 4 and wow:
        stage = 5
    brake = float(t < 6 or 11 < t < 13 or stage == 5)
    flaps = 0.4 if not stage else (0.2 if stage < 3 else 1)
    throttle = 0.12 if brake else (0.42 if t < 11 else 1)
    target = 0
    if stage == 1:
        target = -175
    if stage == 2:
        target = 180 + clip((y + 750) * 0.15, 32)
    if stage == 3:
        target = -5
    if stage == 4:
        target = clip(-y * 0.35, 36)
    bank = clip(wrap(target - hd) * 1.6, 26)
    if stage == 3 and hd < -100:
        bank = -26
    if stage == 0:
        bank = clip((-y * 0.23 - hd) * 1.8, 20)
    if stage == 5:
        bank = 0
    desiredVS = clip((120 - z) * 0.16, 4.2)
    if stage >= 1:
        throttle = clip(0.52 + (35 - ias) * 0.10, 1)
    if stage == 2:
        desiredVS = clip((85 - z) * 0.14, 3)
    if stage == 3:
        desiredVS = clip((78 - z) * 0.14, 3)
    if stage == 4:
        desiredVS = clip((2.3 + max(0, -x - 120) * 0.044 - z) * 0.22 - 1.25, 4)
        throttle = clip(0.41 + (27 - ias) * 0.12)
        if x > -185:
            desiredVS = max(-0.7, desiredVS)
            throttle = 0
    if stage == 5:
        throttle = 0.09
    if stage == 5 and gs < 0.1 and stop is None:
        stop = t
    elevator = clip((vs - desiredVS) * 0.24 + (pitch - 6) * 0.025)
    rudder = clip(0.12 * hd + 0.1 * y) if wow else 0
    if stage == 0 and ias < 20:
        elevator = 0
    if stage == 5:
        elevator = 0.12
    ctrl = (ct.c_double * 9)(
        max(throttle, 0),
        elevator,
        clip((bank - roll) * 0.08),
        rudder,
        brake,
        brake,
        flaps,
        0,
        int(t > 1 and stop is None),
    )
    model.step(ctrl, 600 if 60 * 240 <= k < 204 * 240 else 1)
    e, s, z, roll, pitch, heading, ias, vs, rpm, wow, runway, agl, gs, running = state[
        :14
    ]
    controls.extend(bytes(ctrl))
    if not all(map(math.isfinite, state)):
        raise ValueError("Non-finite flight state")
    if not k % 24:
        trace.append([t, *state[:14]])
    if running and "engine" not in events:
        events["engine"] = t
    if 10 < t < 11 and gs > 1:
        events["taxi"] = t
    if previous and not wow and t > 13:
        events["takeoff"] = [t, x, y, runway]
    if not previous and wow and t > 20:
        events["touchdown"] = [t, x, y, runway, vs]

    previous = wow
    if stop and t > stop + 5:
        break
model.close()
if not (
    stop
    and stage == 5
    and gs < 0.1
    and rpm < 5
    and "engine" in events
    and "taxi" in events
    and events["takeoff"][3]
    and events["touchdown"][3]
    and abs(events["touchdown"][4]) < 2
    and max(row[3] for row in trace) > 100
    and max(row[12] for row in trace) > 80
):
    raise RuntimeError(f"Circuit incomplete: {events}")
events.update(
    stopped=stop, duration=t, steps=k + 1, finalRpm=rpm, finalSpeed=gs, manifest=sha
)
(out / "circuit.bin").write_bytes(sha.encode() + controls)
(out / "circuit.json").write_text(json.dumps(events, indent=2))
with (out / "reference.csv").open("w", newline="") as f:
    writer = csv.writer(f)
    writer.writerow(
        [
            "time",
            "east",
            "south",
            "up",
            "roll",
            "pitch",
            "heading",
            "ias",
            "climb",
            "rpm",
            "wow",
            "runway",
            "agl",
            "groundSpeed",
            "running",
        ]
    )
    writer.writerows(trace)
print(events)
