"""Place simulated village lighting on this checkout's checked street and terrain data."""

import hashlib
import json
from itertools import pairwise
from pathlib import Path

import numpy as np
from lkctre_region import NORTH, SCENE, TILES, WEST, WORK, project_esu, tile_origin
from lkctre_roads import load_network
from rasterio.features import rasterize
from rasterio.transform import from_origin
from scipy.ndimage import distance_transform_edt, map_coordinates
from scipy.spatial import cKDTree
from shapely import LineString, STRtree, from_wkb, points

OUT = Path(__file__).resolve().parents[2] / "unreal/Saved/LKCTREFlight"


def candidates():
    # A transport feature may span multiple tiles. Keep the lamp on its owning
    # tile and test the road shoulder on both sides before placing a pole.
    roads, houses = [], []
    for key in TILES:
        root = WORK / key
        houses.extend(from_wkb(json.loads((root / "masks.json").read_bytes())))
        x, y = tile_origin(key)
        for surface, width, line in load_network(root, root)[0]:
            if surface != "asphalt" or width < 4:
                continue
            delta = np.diff(line, axis=0)
            length = np.linalg.norm(delta, axis=1)
            ends = np.cumsum(length)
            if ends[-1] < 9:
                continue
            count = max(1, round(ends[-1] / 36))
            for s in (np.arange(count) + 0.5) * (ends[-1] / count):
                k = ends.searchsorted(s, side="right")
                unit = delta[k] / length[k]
                centre = line[k + 1] - (ends[k] - s) * unit
                if x <= centre[0] < x + 2000 and y - 2000 < centre[1] <= y:
                    normal = np.array([-unit[1], unit[0]])
                    # load_network maps the main road layer to 5.5 m and local streets to 4.1 m.
                    roads.append((centre, normal, width / 2 + 0.75, width < 5))
    centres, normals, widths, minor = map(np.array, zip(*roads))
    tree = STRtree(houses)
    # Restrict the light network to groups of buildings, excluding isolated
    # farm tracks, open country and the airport strip.
    nearby = tree.query(points(centres), predicate="dwithin", distance=72)
    used = np.bincount(nearby[0], minlength=len(centres)) >= 3
    poles, secondary = [], []
    for sign in [1, -1]:
        side = centres + normals * (widths * sign)[:, None]
        clear = np.ones(len(side), dtype=bool)
        clear[tree.query(points(side), predicate="dwithin", distance=0.7)[0]] = False
        for i in np.flatnonzero(clear & used):
            secondary.append(minor[i])
            poles.append((side[i], side[i] - normals[i] * sign * 1.7))
        used[clear] = False
    poles = np.asarray(poles)
    # Shared intersections and split segments must not create lamp clusters.
    neighbours = cKDTree(poles[:, 0]).query_ball_tree(cKDTree(poles[:, 0]), 20)
    keep = np.ones(len(poles), dtype=bool)
    for i, group in enumerate(neighbours):
        if keep[i]:
            for j in group:
                if j > i:
                    keep[j] = False
    return poles[keep], np.asarray(secondary)[keep]


def thin_side_streets(base, safe, minor):
    # Work on final positions, preserving every main-road lamp. Prefer short gaps
    # at intersections. Spread removals apart to avoid long stretches of darkness.
    eligible = np.flatnonzero(safe & minor)
    remove = round(len(eligible) / 4)
    if remove:
        xy = base[eligible, :2]
        distances, _ = cKDTree(base[safe, :2]).query(xy, k=3)
        order = np.argsort(distances[:, 1] + distances[:, 2], kind="stable")
        tree = cKDTree(xy)
        blocked = np.zeros(len(xy), bool)
        for radius in (85, 55, 32, 0):
            if radius != 85:
                blocked[:] = False
                for i in np.flatnonzero(~safe[eligible]):
                    blocked[tree.query_ball_point(xy[i], radius)] = True
            for i in order:
                if not blocked[i]:
                    safe[eligible[i]] = False
                    remove -= 1
                    if not remove:
                        return
                    blocked[tree.query_ball_point(xy[i], radius)] = True


def road_contact(stream, project):
    """Same asphalt centrelines as the rendered roads, in flight ESU metres."""
    links = []
    for key in TILES:
        root = WORK / key
        for kind, width, path in load_network(root, root)[0]:
            if kind == "asphalt":
                links.extend((*a, *b, width / 2) for a, b in pairwise(path))
    segments = np.unique(np.asarray(links), axis=0)
    for i in (0, 2):
        p = np.column_stack((segments[:, i : i + 2], np.full(len(segments), 410.0)))
        segments[:, i : i + 2] = project(p)[:, :2]
    near = (np.abs(segments[:, :4]) < 8000).all(axis=1)
    segments = segments[near]
    if not len(segments) or not np.isfinite(segments).all():
        raise ValueError("Missing or invalid paved surfaces")
    np.array([len(segments)], "<u4").tofile(stream)
    segments.astype("<f4").tofile(stream)
    return len(segments)


def verge_profile(key, size):
    """Road interior, shoulder and shallow ditch in one signed distance band."""
    west, north = tile_origin(key)
    root = WORK / key
    pad = 10
    resolution = size * 2
    step = 2000 / resolution
    roads = [
        LineString(line).buffer(width / 2)
        for surface, width, line in load_network(root, root)[0]
        if surface == "asphalt" and width >= 4
    ]
    if not roads:
        return np.zeros((size, size), dtype=np.float32)
    shape = (resolution + pad * 2,) * 2
    transform = from_origin(west - pad * step, north + pad * step, step, step)
    paved = rasterize(roads, out_shape=shape, transform=transform, dtype="uint8")
    distance = distance_transform_edt(1 - paved) - distance_transform_edt(paved)
    profile = np.clip(0.64 - distance[pad:-pad, pad:-pad] * step * 0.15, 0, 1)
    return profile.reshape(size, 2, size, 2).mean(axis=(1, 3)).astype(np.float32)


def street_footprints(stream, heads):
    """Sample all lamps reaching each tile, including those across its border."""
    size = 1024
    step = 2000 / size
    radius = 21.0
    reach = int(np.ceil(radius / step))
    for key in TILES:
        x, y = tile_origin(key)
        coords = (heads - [x, y]) * [1, -1]
        local = coords[((coords >= -radius) & (coords <= 2000 + radius)).all(axis=1)]
        mask = np.zeros((size, size), dtype=np.float32)
        for u, v in local:
            col, row = int(u / step), int(v / step)
            top, left = max(0, row - reach), max(0, col - reach)
            patch = mask[top : row + reach + 1, left : col + reach + 1]
            dy, dx = np.ogrid[top : top + patch.shape[0], left : left + patch.shape[1]]
            r2 = ((dx + 0.5) * step - u) ** 2 + ((dy + 0.5) * step - v) ** 2
            # Smooth ground projection of a downward light at 6.6 m.
            patch += 0.63 * np.maximum(0, 1 - r2 / radius**2) ** 2 / (1 + r2 / 8.6**2)
        mask = np.stack((mask, verge_profile(key, size)), axis=-1)
        while mask.shape[0] >= 4:
            np.rint(np.minimum(mask, 1) * 255).astype("u1").tofile(stream)
            n = len(mask) // 2
            mask = mask.reshape(n, 2, n, 2, 2).mean(axis=(1, 3))


def bake():
    xy, minor = candidates()
    dem = np.load(WORK / "dem.npy", mmap_mode="r")
    heights = map_coordinates(
        dem,
        [(NORTH - xy[:, 0, 1] - 1) / 2, (xy[:, 0, 0] - WEST - 1) / 2],
        order=1,
        mode="nearest",
    )
    project, _ = project_esu()
    base = project(np.column_stack((xy[:, 0], heights)))
    lamp = project(np.column_stack((xy[:, 1], heights + 6.6)))
    surface = OUT / "surface.bin"
    from prepare_sources import digest

    if (
        digest(surface)
        != json.loads((OUT / "landscape.json").read_bytes())["surfaceSha256"]
    ):
        raise ValueError("Surface does not match the flight region")
    with surface.open("rb") as f:
        f.seek(160)
        for layer in range(3):
            n, t = map(int, np.fromfile(f, "<u4", 2))
            if layer == 2:
                strip = np.fromfile(f, "<f4", 3 * n).reshape(-1, 3, 3)
            else:
                f.seek(n * (20 if layer == 0 else 12) + t * 12, 1)
    if SCENE:
        import shapely
        from lkctre_region import AIRFIELD

        strip = strip[: SCENE["strips"][0]["stations"]]
        away = ~shapely.intersects_xy(AIRFIELD.buffer(12), xy[:, 0, 0], xy[:, 0, 1])
    # Keep road lights away from the simulated flight surface and its thresholds.
    along = strip[-1, 1, :2] - strip[0, 1, :2]
    length = np.linalg.norm(along)
    along /= length
    delta = base[:, :2] - strip[0, 1, :2]
    safe = (
        (abs(delta @ [-along[1], along[0]]) > 38)
        | (delta @ along < -85)
        | (delta @ along > length + 85)
    )
    if SCENE:
        safe &= away
    original = safe.copy()
    thin_side_streets(base, safe, minor)
    lights = np.column_stack((base[safe], lamp[safe]))
    if not (len(lights) > 0 and np.isfinite(lights).all() and len(strip) >= 2):
        raise ValueError("Incomplete light placement")
    with (OUT / "night.tmp").open("wb") as f:
        f.write(b"LKNIGHT4")
        with surface.open("rb") as source:
            f.write(hashlib.file_digest(source, "sha1").digest())
        np.array([len(lights), len(strip)], "<u4").tofile(f)
        lights.astype("<f4").tofile(f)
        strip.astype("<f4").tofile(f)
        street_footprints(f, xy[safe, 1])
        roads = road_contact(f, project)
    (OUT / "night.tmp").replace(OUT / "night.bin")
    report = {
        "primaryBefore": int(sum(original & ~minor)),
        "primaryAfter": int(sum(safe & ~minor)),
        "secondaryBefore": int(sum(original & minor)),
        "secondaryAfter": int(sum(safe & minor)),
        "pavedSegments": roads,
        "sha256": digest(OUT / "night.bin"),
    }
    (OUT / "streetlights.json").write_text(json.dumps(report, indent=2))
    print(
        f"{len(lights)} street lamps, {len(strip)} runway stations, {length:.1f} m strip"
    )


if __name__ == "__main__":
    bake()
