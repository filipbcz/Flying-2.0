"""Bake positions, traffic paths and low-lying mist from the offline region."""

import hashlib
import itertools
import json
import struct
from pathlib import Path

import numpy as np
from flight_region import (
    AIRFIELD,
    CACHE,
    DATA,
    NORTH,
    SCENE,
    TILES,
    WEST,
    WORK,
    project_esu,
)
from lkctre_roads import load_network
from pyproj import Transformer
from scipy.ndimage import map_coordinates, minimum_filter
from shapely import (
    LineString,
    Point,
    STRtree,
    box,
    from_wkb,
    get_coordinates,
    line_interpolate_point,
)
from shapely.geometry import shape
from shapely.ops import transform

OUT = Path(__file__).resolve().parents[2] / "unreal/Saved/LKCTREFlight"
AREA = box(WEST + 6, NORTH - 9994, WEST + 9994, NORTH - 6)
# Keep objects outside the runway corridor and its two approach paths.
STRIP = LineString([(WEST + 4800, NORTH - 4660), (WEST + 5200, NORTH - 5340)]).buffer(
    80
)
if SCENE:
    STRIP = AIRFIELD.buffer(15)
KINDS = [
    "Car0",
    "Car1",
    "Car2",
    "Car3",
    "Tractor",
    "Cow",
    "Deer",
    "Bird",
    "Hedge",
    "Fence",
    "Shelter",
    "Sign",
    "Shed",
    "Chimney",
    "Stack",
    "Steeple",
    "Pylon",
    "Pole",
    "Cable",
    "Stripe",
    "Garden",
    "Lookout",
]
rng = np.random.default_rng(20261215)
dem = np.load(WORK / "dem.npy", mmap_mode="r")
project, _ = project_esu()


def surface(xy):
    xy = np.asarray(xy).reshape(-1, 2)
    return map_coordinates(
        dem,
        [(NORTH - xy[:, 1] - 1) / 2, (xy[:, 0] - WEST - 1) / 2],
        order=1,
        mode="nearest",
    )


def world(xy, alt=0):
    return project(np.column_stack((xy, surface(xy) + alt)))


def points(g, step):
    return get_coordinates(
        line_interpolate_point(
            g, np.linspace(0, g.length, max(2, int(np.ceil(g.length / step)) + 1))
        )
    )


def features(name):
    seen = set()
    for key in TILES:
        for f in json.loads((CACHE / key / (name + ".geojson")).read_bytes())[
            "features"
        ]:
            id = f["properties"]["fid_zbg"]
            if id in seen:
                continue
            seen.add(id)
            poly = shape(f["geometry"]).buffer(0).intersection(AREA)
            if not poly.is_empty:
                yield f["properties"], poly


items = []
routes = []


def put(name, xy, heading=0, scale=(1, 1, 1), height=0):
    p = Point(xy)
    if AREA.contains(p) and not STRIP.intersects(p):
        items.append((KINDS.index(name), *xy, height, heading, *scale))


def angle(d):
    return np.degrees(np.arctan2(d[1], d[0]))


def segment(name, a, b, height=0, sy=1, sz=1):
    d = np.array(b) - a
    if np.linalg.norm(d) > 0.25:
        put(name, (np.array(a) + b) / 2, angle(d), (np.linalg.norm(d), sy, sz), height)


def route(name, path, speed, offset=0):
    if len(path) < 3 or STRIP.intersects(LineString(path)):
        return
    xyz = world(path, offset)
    length = np.linalg.norm(np.diff(xyz, axis=0), axis=1).sum()
    if length > 45:
        routes.append((KINDS.index(name), speed, xyz))


def roads():
    seen = set()
    for k in TILES:
        for kind, width, path in load_network(WORK / k, WORK / k)[0]:
            key = tuple(np.round([*path[0], *path[-1], len(path)], 2))
            if key in seen:
                continue
            seen.add(key)
            line = LineString(path).intersection(AREA)
            for part in getattr(line, "geoms", [line]):
                if part.length > 3:
                    yield kind, width, part


roads = list(roads())
houses = [
    g
    for k in TILES
    for g in from_wkb(json.loads((WORK / k / "masks.json").read_bytes()))
]
water = [g for _, g in features("water")]
occupied = STRtree(houses + water + [g for _, _, g in roads])
roadtree = STRtree([g for _, _, g in roads])


def free(g, d):
    return not len(occupied.query(g, predicate="dwithin", distance=d))


def traffic():
    for kind, width, line in roads:
        if kind != "asphalt" or width < 4 or line.length < 30:
            continue
        if width > 5:
            for a in np.arange(4, line.length - 4, 10):
                segment(
                    "Stripe",
                    line.interpolate(a).coords[0],
                    line.interpolate(a + 3.4).coords[0],
                    0.065,
                )
        count = min(
            4, int(line.length / (430 if width > 5 else 720) + rng.random() * 0.62)
        )
        if line.length >= 142 and not count and rng.random() < 0.19:
            count = 1
        if count:
            pts = points(line, 3.8)
            tangent = np.gradient(pts, axis=0)
            side = (
                tangent[:, ::-1]
                * [1, -1]
                / np.maximum(0.01, np.linalg.norm(tangent, axis=1))[:, None]
            )
            for i in range(count):
                sign = 1 if i % 2 == 0 else -1
                path = pts + sign * width * 0.215 * side
                route(
                    f"Car{rng.integers(4)}",
                    path[::sign],
                    rng.uniform(10.2, 15.2) if width > 5 else rng.uniform(5.3, 9.3),
                    0.08,
                )
        if line.length < 80:
            continue
        for u in np.arange(12, line.length - 8, 195):
            foot = np.array(line.interpolate(u).coords[0])
            d = np.array(line.interpolate(u + 1).coords[0]) - foot
            side = d[::-1] * [1, -1]
            point = foot + side * (width / 2 + 0.92)
            if free(Point(point), 1.2):
                put("Sign", point, angle(-d))
            if width < 5 and rng.random() < 0.055:
                q = foot - side * (width / 2 + 1.55)
                if free(Point(q), 1.8):
                    put("Shelter", q, angle(d))
    for _, poly in features("parking"):
        if poly.area < 90:
            continue
        q = np.array(poly.representative_point().coords[0])
        for i in range(-4, 5):
            spot = q + np.array([2.85 * i, 0])
            if (
                rng.random() < 0.67
                and poly.contains(Point(spot).buffer(2))
                and free(Point(spot), 2)
            ):
                put(
                    f"Car{rng.integers(4)}",
                    spot,
                    90 + int(rng.integers(2)) * 180 + rng.uniform(-4, 4),
                )
    for _, poly in features("fields"):
        if poly.area < 20000 or not poly.is_valid:
            continue
        q = np.array(poly.representative_point().coords[0])
        if rng.random() < 0.48:
            for flip in [False, True]:
                xy = np.linspace(q - [53, 0], q + [53, 0], 31)
                if flip:
                    xy = xy[:, ::-1] - q[::-1] + q
                if poly.contains(LineString(xy).buffer(4)):
                    route("Tractor", xy, rng.uniform(1.7, 3), 0.06)
                    break


def villages():
    for attr, poly in features("zabaged-buildings"):
        q = np.array(poly.representative_point().coords[0])
        role = attr["druhbud"] or ""
        if role in ("kostel", "kaple"):
            s = 1 if role == "kostel" else 0.48
            put("Steeple", q, 0, (s, s, s))
        if poly.area > 1100 and ("průmysl" in role or rng.random() < 0.045):
            put("Stack", q)
        if not 54 < poly.area < 290 or rng.random() > 0.43:
            continue
        j = roadtree.nearest(Point(q))
        road = roads[j][2]
        t = road.project(Point(q))
        access = np.array(road.interpolate(t).coords[0])
        diff = q - access
        length = np.linalg.norm(diff)
        if length < 9 or length > 38:
            continue
        d = diff / length
        side = d[::-1] * [1, -1]
        for sign in (-1, 1):
            a = access + 4.4 * d + sign * side * 2.7
            b = a + sign * side * 5.2
            c = b + d * 8
            for u, v in [(a, b), (b, c)]:
                if free(LineString([u, v]), 0.64):
                    segment("Hedge" if rng.random() < 0.56 else "Fence", u, v)
            g = c + d * 5
            if free(Point(g), 2.6) and rng.random() < 0.19:
                put("Shed", g, angle(d))
            elif free(Point(g), 2.95):
                put("Garden", g, angle(d))
        park = access + d * 6
        if rng.random() < 0.45 and free(Point(park), 2.35):
            put(f"Car{rng.integers(4)}", park, angle(d))
    # Sample actual ridge vertices. Many of the source buildings share one mesh.
    for k in TILES:
        if not (WORK / k / "SM_LKCTRE_Buildings.npz").exists():
            continue
        with np.load(WORK / k / "SM_LKCTRE_Buildings.npz") as mesh:
            xyz = mesh["vertices_cm"] / 100
            # One possible outlet per populated grid cell; prefer high roof vertices.
            cell = np.floor(xyz[:, :2] / 60).astype(int)
            codes = cell[:, 0] * 1000 + cell[:, 1]
            ix = np.lexsort((-xyz[:, 2], codes))
            first = ix[np.r_[True, np.diff(codes[ix]) != 0]]
            chimneys.extend(xyz[first][rng.random(len(first)) < 0.32])


chimneys = []


def grid():
    crs = Transformer.from_crs(4326, 5514, always_xy=True)

    def nav(name):
        if SCENE:
            seen = set()
            for key in TILES:
                for f in json.loads((CACHE / key / (name + ".geojson")).read_bytes())[
                    "features"
                ]:
                    ident = f["properties"]["fid_zbg"]
                    if ident not in seen:
                        seen.add(ident)
                        g = shape(f["geometry"]).intersection(AREA)
                        if not g.is_empty:
                            yield g, f["properties"]
            return
        src = DATA / "regional-airport-navigation/navigation" / (name + ".geojson")
        for f in json.loads(src.read_bytes())["features"]:
            g = transform(crs.transform, shape(f["geometry"])).intersection(AREA)
            if not g.is_empty:
                yield g, f["properties"]

    supports = STRtree([g for g, _ in nav("power-masts")])
    posts = set()
    for line, attr in nav("power-lines"):
        tall = int(attr.get("napeti") or 0) >= 110
        for seg in getattr(line, "geoms", [line]):
            if seg.length < 18 or STRIP.intersects(seg):
                continue
            anchors = [
                seg.project(supports.geometries[i])
                for i in supports.query(seg, predicate="dwithin", distance=6)
            ]
            coords = np.array(seg.coords)
            bends = [seg.project(Point(q)) for q in coords[1:-1]]
            fixed = sorted({0, *anchors, *bends, seg.length})
            t = [0.0]
            for a in fixed[1:]:
                if a - t[-1] < 8:
                    continue
                t.extend(
                    np.linspace(
                        t[-1], a, 1 + int(np.ceil((a - t[-1]) / (225 if tall else 70)))
                    )[1:]
                )
            pts = get_coordinates(line_interpolate_point(seg, t))
            tall = tall or (len(anchors) >= 2 and seg.length / len(anchors) > 145)
            h = 17 if tall else 8
            for i, pt in enumerate(pts):
                d = pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]
                key = tuple(np.round(pt / 4))
                if key not in posts:
                    put("Pylon" if tall else "Pole", pt, angle(d))
                    posts.add(key)
            for a, b in itertools.pairwise(pts):
                tangent = b - a
                length = np.linalg.norm(tangent)
                if length < 4:
                    continue
                normal = tangent[::-1] * [1, -1] / length
                for sign in (-1, 1):
                    offset = sign * (3.3 if tall else 1.01) * normal
                    put(
                        "Cable",
                        a + offset,
                        angle(tangent),
                        (length, 0.88, min(2.4, length * 0.025)),
                        h,
                    )


def wildlife():
    for _, patch in features("forest"):
        if patch.area < 50000:
            continue
        origin = patch.representative_point()
        for d in [0, 90, 180, 270]:
            a = np.radians(d + rng.uniform(-22, 22))
            walk = np.array(origin.coords[0]) + np.arange(0, 421, 10)[:, None] * [
                np.sin(a),
                np.cos(a),
            ]
            for q in walk:
                if patch.distance(Point(q)) < 14 or not free(Point(q), 16):
                    continue
                name = "Cow" if rng.random() < 0.54 else "Deer"
                for i in range(6 if name == "Cow" else 3):
                    put(name, q + rng.uniform(-8, 8, 2), rng.uniform(0, 360))
                break
    for _ in range(48):
        cx, cy = WEST + rng.uniform(350, 9650), NORTH - rng.uniform(350, 9650)
        t = np.linspace(0, 2 * np.pi, 44)
        path = np.column_stack((cx + 160 * np.cos(t), cy + 106 * np.sin(t)))
        for j in range(4):
            route("Bird", path + [j * 2, j * 3], 12, 60 + j * 0.7)


def lookout():
    # Scenic approximation beside an existing upland track, outside the airport.
    choices = []
    for kind, _, g in roads:
        if kind == "asphalt" or g.length < 60:
            continue
        point = g.interpolate(0.5, normalized=True)
        for dx in [-14, 14]:
            q = np.array(point.coords[0]) + [dx, 0]
            if AREA.contains(Point(q)) and free(Point(q), 9):
                choices.append(q)
    if choices:
        heights = surface(choices)
        put("Lookout", choices[np.argmax(heights)])


def bake():
    traffic()
    villages()
    grid()
    lookout()
    wildlife()
    values = np.asarray(items)
    kind = values[:, 0].astype(int)
    xy = values[:, 1:3]
    scale = values[:, 5:8]
    yaw = np.radians(values[:, 4])
    delta = np.column_stack((np.cos(yaw), np.sin(yaw)))
    # Fit the long axis of signs, fence panels, cables and markings to the ground.
    start = xy.copy()
    span = np.where(np.isin(kind, [8, 9, 18, 19]), scale[:, 0], 1.5)
    start[kind != 18] -= 0.5 * delta[kind != 18] * span[kind != 18, None]
    a = world(start, values[:, 3])
    b = world(start + delta * span[:, None], values[:, 3])
    v = b - a
    pitch = np.degrees(np.arctan2(v[:, 2], np.linalg.norm(v[:, :2], axis=1)))
    pitch[np.isin(kind, [10, 11, 12, 14, 15, 16, 17])] = 0
    pos = world(xy, values[:, 3])
    pos[kind == 18] = a[kind == 18]
    scale[kind == 18, 0] = np.linalg.norm(v[kind == 18], axis=1)
    result = np.column_stack(
        (kind, pos, np.degrees(np.arctan2(v[:, 1], v[:, 0])), pitch, scale)
    )
    if chimneys:
        tips = np.array(chimneys) - [0, 0, 0.49]
        result = np.vstack(
            (
                result,
                np.column_stack(
                    (
                        np.full(len(tips), 13),
                        tips,
                        np.zeros((len(tips), 2)),
                        np.full((len(tips), 3), 0.67),
                    )
                ),
            )
        )
    # Local minima in the measured DMR are candidates for valley mist.
    low = dem[::40, ::40]
    r, c = np.nonzero(low == minimum_filter(low, size=13))
    pick = np.argsort(low[r, c])[:18]
    mist = world(
        np.column_stack((WEST + 80 * c[pick] + 1, NORTH - 80 * r[pick] - 1)), 4
    )
    if not np.isfinite(result).all() or not all(
        np.isfinite(path).all() for _, _, path in routes
    ):
        raise ValueError("Non-finite country geometry")
    counts = {name: int((result[:, 0] == i).sum()) for i, name in enumerate(KINDS)}
    counts.update(
        routes=len(routes),
        mist=len(mist),
        traffic=sum(k < 4 for k, _, _ in routes),
        tractors=sum(k == 4 for k, _, _ in routes),
        birds=sum(k == 7 for k, _, _ in routes),
    )
    if (
        not np.all(np.isfinite(result))
        or not counts["traffic"]
        or (not SCENE and not counts["tractors"])
    ):
        raise ValueError("Incomplete rural scene")
    with (OUT / "country.tmp").open("wb") as stream:
        stream.write(b"LKFIELD2")
        with (OUT / "surface.bin").open("rb") as f:
            stream.write(hashlib.file_digest(f, "sha1").digest())
        stream.write(struct.pack("<iii", len(result), len(routes), len(mist)))
        result.astype("<f4").tofile(stream)
        mist.astype("<f4").tofile(stream)
        for k, s, xyz in routes:
            stream.write(struct.pack("<iif", k, len(xyz), s))
            xyz.astype("<f4").tofile(stream)
    (OUT / "country.tmp").replace(OUT / "country.bin")
    (OUT / "country.json").write_text(json.dumps(counts, indent=2))
    print(counts)


if __name__ == "__main__":
    bake()
