"""Direct fixed-step DLL driver for the regional flight tests."""

import ctypes as ct
import hashlib
import os
from pathlib import Path

os.environ["JSBSIM_DEBUG"] = "0"
root = Path(__file__).resolve().parents[2]
out = root / "unreal/Saved/LKCTREFlight"
sha = hashlib.sha256(
    (
        root
        / ".forgemind-tmp/managed/regional-airport-navigation/install-manifest.json"
    ).read_bytes()
).hexdigest()
dll = ct.CDLL(str(root / ".forgemind-tmp/jsb/flight/Release/FlyingFlight.dll"))
dll.OpenFlight.restype = ct.c_void_p
dll.StepTrainer.argtypes = (
    [ct.c_void_p] * 3
    + [ct.c_int, ct.c_void_p, ct.c_double, ct.c_uint]
    + [ct.c_void_p] * 3
    + [ct.c_int]
)
dll.CloseFlight.argtypes = [ct.c_void_p]


class Command(ct.Structure):
    _fields_ = [
        (k, ct.c_int)
        for k in [
            "pilot",
            "passenger",
            "rear",
            "bags",
            "left",
            "right",
            "selector",
            "alternator",
            "avionics",
            "magnetos",
            "manual",
            "crank",
            "ap",
            "heading",
            "altitude",
            "waypoint",
            "com",
            "standby",
            "volume",
            "faults",
            "gps",
            "radio",
            "transmission",
        ]
    ]


class Systems(ct.Structure):
    _fields_ = [
        (k, ct.c_double)
        for k in [
            "left",
            "right",
            "flow",
            "mass",
            "cg",
            "lateral",
            "ah",
            "volts",
            "amps",
            "load",
            "alternator",
            "cht",
            "oil",
            "psi",
            "heat",
            "derate",
            "alpha",
            "beta",
            "stall",
            "spin",
            "induced",
            "thermal",
            "wake",
            "crosswind",
            "impact",
            "bounces",
            "ap",
            "bearing",
            "distance",
            "msl",
            "avionics",
            "gps",
            "com",
            "starter",
            "starved",
            "power",
            "aileron",
            "elevator",
            "rudder",
            "flaps",
            "bank",
            "waypointEast",
            "waypointSouth",
        ]
    ]


class Flight:
    def __init__(self):
        error = ct.create_string_buffer(512)
        self.ctx = dll.OpenFlight(
            str(root / "core_sim/jsbsim").encode(),
            str(out / "surface.bin").encode(),
            sha.encode(),
            error,
        )
        if not self.ctx:
            raise ValueError(error.value)
        self.sys = Systems()
        self.command = Command(
            80,
            0,
            0,
            0,
            56,
            56,
            2,
            1,
            1,
            3,
            0,
            0,
            0,
            147,
            600,
            0,
            123450,
            118000,
            6,
            0,
            1,
            1,
        )
        self.state = (ct.c_double * 29)()
        self.climate = (ct.c_ubyte * 10)(0, 0, 0, 30, 0, 120, 1, 0, 0, 0)
        self.weather = (ct.c_double * 17)()
        self.ticks = 12 * 3600 * 240
        self.switches = 845
        self.mixture = 1.0
        self.stepno = 0

    def close(self):
        if self.ctx:
            dll.CloseFlight(self.ctx)
            self.ctx = None

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def step(self, control, clock=1):
        self.ticks = (self.ticks + clock) % (86400 * 240)
        if not dll.StepTrainer(
            self.ctx,
            control,
            self.state,
            0,
            self.weather,
            self.mixture,
            self.switches,
            self.climate,
            ct.byref(self.command),
            ct.byref(self.sys),
            self.ticks,
        ):
            raise ValueError("Trainer step failed", self.stepno, list(self.state[:14]))
        self.stepno += 1
        return self.state
