"""Exercise the same 240 Hz implementation as FlyingFlight using isolated airborne initial conditions."""

import ctypes as ct
import json
import math

import trainer_driver as d
from trainer_driver import Flight

rig = ct.CDLL(str(d.root / ".forgemind-tmp/jsb/flight/Release/TrainerRig.dll"))
for name in ["StepTrainer", "OpenFlight", "CloseFlight"]:
    getattr(rig, name).argtypes = getattr(d.dll, name).argtypes
rig.OpenFlight.restype = ct.c_void_p
rig.TestStart.argtypes = [ct.c_void_p] * 2 + [ct.c_double] * 4 + [ct.c_int, ct.c_double]
rig.TestCharge.argtypes = [ct.c_void_p, ct.c_double]
rig.TestCharge.restype = None
d.dll = rig
ctrl = ct.c_double * 9


def start(m, h=800, v=68, alpha=6, path=0, run=0, flap=0, heavy=True):
    if heavy:
        c = m.command
        c.passenger = 80
        c.rear = 140
        c.bags = 2
        c.left = c.right = 75
    m.ticks = 0
    require(
        rig.TestStart(m.ctx, ct.byref(m.command), h, v, alpha, path, run, flap),
        "Bad test setup",
    )


def clip(v, m=1):
    return min(max(v, -m), m)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def measure(flap, v, run, h, kind, n, mixture=1.0):
    with Flight() as m:
        start(m, h, v, 6 if kind == "climb" else (1 if run else 8), 0, run, flap)
        m.mixture = mixture
        integrator = 0
        s = m.sys
        f = m.state
        for i in range(240 * n):
            el = clip(0.23 * f[7] + 0.015 * (f[4] - 4))
            if kind == "climb":
                el = clip((v - f[6] * 1.944) * 0.079 + 0.05 * (f[4] - 10))
            if kind == "level":
                integrator = clip(integrator + f[7] * 0.00015, 0.25)
                el = clip(0.15 * f[7] + integrator)
            m.step(ctrl(run, el, clip(-0.06 * f[3]), 0, 0, 0, flap, 0, run))
            if kind == "stall" and s.alpha >= 16:
                break
        if kind == "stall":
            require(s.alpha >= 16 and s.stall > 0.95, "Did not reach the lift break")
        require(all(map(math.isfinite, f)) and not f[9], "Invalid airborne state")
        return {
            "casKt": round(f[6] * 1.94384, 2),
            # This profile is flown at night with zero wind. Include vertical velocity.
            "tasKt": round(math.hypot(f[12], f[7]) * 1.94384, 2),
            "verticalFpm": round(f[7] * 196.85, 2),
            "rpm": round(f[8]),
            "alphaDeg": round(s.alpha, 2),
            "hp": round(s.power, 2),
            "mslM": round(s.msl, 2),
            "massKg": round(s.mass, 2),
            "fuelLh": round(s.flow, 2),
            "mixture": mixture,
            "aglStartM": h,
        }


def performance():
    clean = measure(0, 62, 0, 450, "stall", 52)
    full = measure(1, 55, 0, 450, "stall", 52)
    climb = measure(0, 72, 1, 104, "climb", 22)
    level = measure(0, 120, 1, 130, "level", 62)
    cruise = measure(0, 106, 1, 1980, "level", 58, 0.77)
    require(
        abs(clean["casKt"] - 50) < 2 and abs(full["casKt"] - 44) < 2,
        "Power-off stall outside reference band",
    )
    require(
        600 < climb["verticalFpm"] < 755 and 570 < climb["mslM"] < 680,
        "Climb check failed",
    )
    require(
        116 < level["casKt"] < 130 and abs(level["verticalFpm"]) < 10,
        "Level flight unstable",
    )
    require(
        113 < cruise["hp"] < 127
        and abs(cruise["mslM"] - 2438) < 12
        and abs(cruise["tasKt"] - 122) < 7,
        "Cruise check failed",
    )
    return {
        "clean": clean,
        "full": full,
        "climb": climb,
        "level": level,
        "cruise": cruise,
    }


def spin(rud):
    with Flight() as m:
        start(m, 1600, 55, 14)
        extreme = turn = 0
        for i in range(240 * 24):
            f = m.state
            if i < 1440:
                a = ctrl(0, -1, 0, rud)
            elif i < 1920:
                a = ctrl(0, 0.15, 0, -0.55 * rud)
            else:
                a = ctrl(0, clip((f[4] + 2) * 0.026, 0.66), clip(-f[3] * 0.04, 0.74), 0)
            hdg = f[5]
            m.step(a)
            if 0 < i < 1440:
                turn += math.remainder(f[5] - hdg, 360)
                extreme = max(extreme, -rud * m.sys.spin)
            require(all(map(math.isfinite, f)), "Nonfinite recovery")
        require(
            extreme > 0.8
            and abs(turn) > 180
            and abs(m.sys.spin) < 0.02
            and abs(f[3]) < 6
            and abs(f[7]) < 3
            and abs(m.sys.alpha) < 8
            and not f[9],
            "Spin entry or recovery failed",
        )
        return {
            "headingChangeDeg": round(turn, 2),
            "recoveredRoll": round(f[3], 2),
            "recoveredAlpha": round(m.sys.alpha, 2),
            "recoveredVs": round(f[7], 2),
        }


def touchdown(path):
    with Flight() as m:
        start(m, 2, 56, 4, -path, 0, 1, False)
        low = 1.0
        for _ in range(720):
            m.step(ctrl(0, 0, 0, 0, 0, 0, 1))
            low = min(m.sys.induced, low)
        require(m.state[9] and low < 0.95, "No ground contact or ground effect")
        return {
            "impact": round(m.sys.impact, 2),
            "bounces": int(m.sys.bounces),
            "inducedFactor": round(low, 3),
        }


def wind(direction):
    with Flight() as m:
        m.climate[9] = 1
        m.climate[0] = 4
        m.climate[1] = direction
        for i in range(240 * 22):
            f = m.step(
                ctrl(
                    0.12 if i < 1300 else 1,
                    0,
                    0,
                    0,
                    int(i < 1300),
                    int(i < 1300),
                    0.4,
                    0,
                    1,
                )
            )
        return {"cross": round(m.sys.crosswind, 2), "heading": round(f[5], 2)}


def weather(day):
    with Flight() as m:
        start(m, 88, 74, 6, 0, 1, 0, False)
        m.climate[9] = 1
        m.climate[0] = 9
        m.climate[1] = 6
        m.ticks = 12 * 3600 * 240 * day
        peak = hot = 0
        for _ in range(240 * 26):
            f = m.state
            m.step(
                ctrl(
                    0.87,
                    clip(0.15 * f[7] + 0.015 * (f[4] - 4)),
                    clip(-0.06 * f[3]),
                    0,
                    0,
                    0,
                    0,
                    0,
                    1,
                )
            )
            peak = max(peak, m.sys.wake)
            hot = max(hot, m.sys.thermal)
        return {"wake": round(peak, 3), "thermal": round(hot, 3)}


def guidance(mode, fault=0):
    with Flight() as m:
        start(m, 800, 77, 5, 0, 1, 0, False)
        c = m.command
        c.heading = 170
        c.altitude = 1240
        # Prime the actual running / weight-on-wheels interlocks before engaging the servos.
        for _ in range(240):
            m.step(ctrl(0.69, 0, 0, 0, 0, 0, 0, 0, 1))
        c.ap = mode
        c.waypoint = 3
        c.faults = fault
        z = m.sys
        for _ in range(240 * 48):
            f = m.step(ctrl(1 if fault == 64 else 0.69, 0, 0, 0, 0, 0, 0, 0, 1))
        if not fault:
            require(z.ap == mode and abs(z.msl - 1240) < 4, "Altitude hold failed")
            require(
                (mode == 1 and abs(f[5] - 170) < 3)
                or (mode == 2 and z.distance < 2100 and abs(f[5] - z.bearing) < 4),
                "Heading or GPS steering failed",
            )
            c.faults = 1024 if mode == 1 else 256
            m.step(ctrl(0.69, 0, 0, 0, 0, 0, 0, 0, 1))
            require(not z.ap, "AP remained on after servo or GPS failure")
        elif fault == 32:
            require(
                not f[13] and z.psi < 1 and z.derate > 0.95,
                "Oil failure did not stop engine",
            )
        else:
            require(z.cht > 240 and z.derate > 0.1, "No overheat power reduction")
        return {
            "heading": round(f[5], 2),
            "bearing": round(z.bearing, 2),
            "msl": round(z.msl, 2),
            "distance": round(z.distance, 1),
            "rpm": round(f[8]),
            "cht": round(z.cht, 1),
            "psi": round(z.psi, 1),
            "powerLost": round(z.derate, 2),
        }


def systems():
    with Flight() as m:
        c = m.command
        z = m.sys
        c.manual = 1
        c.alternator = c.avionics = c.magnetos = 0
        m.switches = 8
        m.mixture = 0
        c.selector = 3

        def seconds(n, power=0.2, key=1):
            for _ in range(n * 240):
                f = m.step(ctrl(power, 0, 0, 0, 1, 1, 0, 0, key))
            return f[13]

        require(
            not seconds(2, 0, 0) and z.ah == 14 and z.volts == 0, "Cold and dark failed"
        )
        m.switches = 845
        c.selector = 0
        c.magnetos = 3
        c.alternator = 1
        m.mixture = 1.0
        require(not seconds(1) and not z.starter, "Uncommanded start")
        initial = z.ah
        base = z.load
        m.switches |= (1 << 18) | (1 << 19)
        seconds(2)
        require(z.load > base + 10 and z.ah < initial, "Lighting load missing")
        m.switches = 845
        c.crank = 1
        c.faults = 1
        require(
            not seconds(1) and not z.starter and not z.volts,
            "Dead battery drove starter",
        )
        c.faults = 0
        require(seconds(5) and z.ah < 13.96, "Starter failed or missing battery drain")
        c.crank = 0
        c.avionics = 1
        charge = z.ah
        mass = z.mass
        arm = z.lateral
        seconds(5, 0.6)
        require(
            z.amps > 0 and z.ah > charge and z.volts > 27 and z.avionics,
            "Alternator or avionics failed",
        )
        require(
            z.mass < mass
            and z.left < 56
            and abs(z.right - 56) < 0.00001
            and z.lateral > arm,
            "Left tank burn failed",
        )
        left = z.left
        c.selector = 1
        seconds(5, 0.6)
        require(
            z.right < 56 and z.left == left and z.flow > 1,
            "Right tank selection failed",
        )
        right = z.right
        c.selector = 2
        seconds(5, 0.6)
        require(z.right < right and z.left < left, "Dual feed failed")
        c.faults = 2
        before = z.ah
        seconds(5, 0.6)
        require(
            z.amps < 0 and z.ah < before and z.alternator == 0,
            "Discharge not simulated",
        )
        c.faults = 4
        seconds(1, 0.6)
        require(
            not z.gps and not z.com and z.volts > 0, "Avionics bus isolation failed"
        )
        c.faults = 512
        seconds(1, 0.6)
        require(z.gps and not z.com, "COM failure not isolated")
        c.faults = 0
        result = {
            "starterAh": round(initial - charge, 4),
            "runningOilPsi": round(z.psi, 2),
            "chtC": round(z.cht, 1),
            "fuelLitres": round(112 - z.left - z.right, 4),
            "massLossKg": round(mass - z.mass, 4),
            "lateralChangeIn": round(z.lateral - arm, 5),
        }
        m.mixture = 0
        require(not seconds(6) and z.starved and z.flow == 0, "Idle cutoff failed")
        c.magnetos = c.alternator = c.avionics = 0
        c.selector = 3
        m.switches = 8
        seconds(2, 0, 0)
        require(not z.volts and m.state[8] < 1 and z.psi < 1, "Shutdown failed")
        cg = z.cg
        c.rear = 75
        c.bags = 20
        seconds(1, 0, 0)
        require(z.cg > cg + 2 and z.mass > mass + 90, "Payload did not shift CG")
        result["cgShiftIn"] = round(z.cg - cg, 3)
        return result


def depletion():
    with Flight() as m:
        rig.TestCharge(m.ctx, 0.06)
        m.switches |= (1 << 18) | (1 << 19)
        m.command.manual = m.command.crank = 1
        z = m.sys
        for i in range(240 * 4):
            m.step(ctrl(0, 0, 0, 0, 1, 1, 0, 0, 1))
            require(not z.starter, "Nearly depleted battery cranked engine")
            if i == 0:
                require(z.gps and z.com and z.load > 15, "Initial load not connected")
            if not z.volts:
                break
        require(
            z.ah <= 0.05 and not z.volts and not z.gps and not z.com and not z.load,
            "Battery exhaustion failed",
        )
        return {
            "initialAh": 0.06,
            "disconnectedAh": round(z.ah, 5),
            "disconnectedS": round((i + 1) / 240, 3),
        }


def faults():
    with Flight() as m:
        c = m.command
        c.manual = c.crank = 1
        z = m.sys

        def seconds(n):
            for _ in range(n * 240):
                f = m.step(ctrl(0.15, 0, 0, 0, 1, 1, 0, 0, 1))
            return bool(f[13])

        for failure, selector in ((8, 0), (16, 1), (24, 2), (128, 2)):
            c.selector = selector
            c.faults = failure
            require(
                not seconds(5) and z.starter, f"Engine started under fault {failure}"
            )
            require(bool(z.starved) == (failure != 128), "Wrong feed state")
        left, right = z.left, z.right
        c.faults = 8
        c.selector = 2
        require(
            seconds(6) and z.left == left and z.right < right, "Remaining feed failed"
        )
        c.crank = 0
        c.faults = 128
        require(not seconds(5), "Failed ignition did not stop engine")
        return {"startInterlocks": True, "singleFeed": True, "ignitionCut": True}


def approach(direction):
    with Flight() as m:
        start(m, 9, 57, 6, -5, 0, 1, False)
        m.climate[9] = 1
        m.climate[0] = 4
        m.climate[1] = direction
        for i in range(240 * 9):
            f = m.step(ctrl(0, 0, clip(-m.state[3] * 0.06), 0, 0, 0, 1))
            if f[9]:
                break
        return {
            "contact": bool(f[9]),
            "time": round(i / 240, 2),
            "cross": round(m.sys.crosswind, 2),
            "heading": round(f[5], 2),
            "beta": round(m.sys.beta, 2),
            "e": round(f[0], 2),
            "s": round(f[1], 2),
            "agl": round(f[11], 2),
        }


def verify():
    results = {
        "performance": performance(),
        "systems": systems(),
        "depletion": depletion(),
        "engineFaults": faults(),
        "approach": [approach(i) for i in (6, 24)],
        "spin": [spin(i) for i in (-1, 1)],
        "landing": [touchdown(i) for i in (2, 8)],
        "wind": [wind(i) for i in (6, 24)],
        "air": [weather(i) for i in (0, 1)],
        "heading": guidance(1),
        "gps": guidance(2),
        "oil": guidance(1, 32),
        "cooling": guidance(1, 64),
    }
    a, b = results["landing"]
    require(
        not a["bounces"] and b["bounces"] and b["impact"] > a["impact"],
        "Hard landing did not bounce",
    )
    a, b = results["wind"]
    require(
        a["cross"] > 3 and b["cross"] < -3 and abs(a["heading"] - b["heading"]) > 3,
        "No crosswind response",
    )
    a, b = results["approach"]
    require(
        a["contact"]
        and b["contact"]
        and a["cross"] > 3
        and b["cross"] < -3
        and abs(a["heading"] - b["heading"]) > 3,
        "Approach unaffected by wind",
    )
    a, b = results["air"]
    require(
        a["thermal"] == 0 and b["thermal"] > 0.2 and a["wake"] > 0.1,
        "Local air model inactive",
    )
    (d.out / "trainer-validation.json").write_text(json.dumps(results, indent=2))
    print("Trainer tests passed", results["performance"])


if __name__ == "__main__":
    verify()
