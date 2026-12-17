"""Static 10 km flight scenery, in S-JTSK metres until the final ESU transform."""

import hashlib
import io
import json
import os
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
import pyproj
import rasterio
from flight_land_cover import appearance, canopy_layers
from lkctre_buildings import (
    author_buildings,
    inspire_footprints,
    polygons,
    recover_footprints,
)
from lkctre_land_cover import (
    FIELD,
    MEADOW,
    PAVED,
    TRACK,
    WATER,
    WOOD,
)
from lkctre_roads import LAYERS, load_network, road_masks
from PIL import Image
from prepare_sources import digest, official_transform
from pydelatin import Delatin
from rasterio.features import rasterize
from rasterio.transform import from_origin
from rasterio.windows import Window
from scipy.interpolate import LinearNDInterpolator
from scipy.ndimage import maximum_filter
from scipy.spatial import Delaunay
from shapely import LineString, box, union_all
from shapely.geometry import shape

TILES = [f"{r}{c}" for r in range(5) for c in range(5)]
SPECIES = ("maize", "rapeseed", "wheat")


# Workers spawned by Windows inherit a read-only job description. The original
# survey remains available to the direct, checkpoint-based preview.
JOB = (
    Path(os.environ["FLYING_SCENE_JOB"]) if os.environ.get("FLYING_SCENE_JOB") else None
)
SCENE = json.loads(JOB.read_bytes()) if JOB else None
SIZE = 2000
if SCENE:
    DATA = JOB.parent
    WORLD = DATA / "world"
    WEST, NORTH = SCENE["west"], SCENE["north"]
    CACHE, WORK = JOB.parent / "tiles", JOB.parent / "work"
    GRIDS = JOB.parent.parent / "grids"
    AIRFIELD = union_all(
        [
            LineString(r["axis"]).buffer(r["width"] / 2 + 4, cap_style="square")
            for r in SCENE["strips"]
        ]
    )
else:
    # Only the historical authoring and replay workflow uses the pilot survey.
    from fetch_lkctre_region import CACHE, NORTH, WEST

    DATA = CACHE.parent
    WORLD = DATA / "world"
    WORK = DATA / "flight-bake"
    GRIDS = DATA / "regional-airport-navigation/grids"
    AIRFIELD = box(WEST + 4489, NORTH - 5511, WEST + 5511, NORTH - 4489)


def tile_origin(key):
    return WEST + int(key[1]) * SIZE, NORTH - int(key[0]) * SIZE


def project_esu():
    meta = SCENE or json.loads((WORLD / "sources.json").read_bytes())
    lon, lat, alt = meta["originLongitudeLatitudeHeight"]
    ecef = pyproj.Transformer.from_crs(4979, 4978, always_xy=True)
    origin = np.array(ecef.transform(lon, lat, alt))
    a, b = np.radians([lon, lat])
    rotation = np.array(
        [
            [-np.sin(a), np.cos(a), 0],
            [np.sin(b) * np.cos(a), np.sin(b) * np.sin(a), -np.cos(b)],
            [np.cos(b) * np.cos(a), np.cos(b) * np.sin(a), np.sin(b)],
        ]
    )
    transform = official_transform(GRIDS)

    def convert(points):
        llh = transform.transform(*points.T, errcheck=True)
        return (np.column_stack(ecef.transform(*llh)) - origin) @ rotation.T

    return convert, np.vstack((origin, rotation))


def inputs():
    """Check all checksums before using tiles and join height rasters across seams."""
    records = {}
    dem = np.empty((5000, 5000), dtype="f4")
    with rasterio.open(
        WORK / "roofs.tif",
        "w",
        driver="GTiff",
        width=10000,
        height=10000,
        tiled=True,
        count=1,
        dtype="float32",
        crs="EPSG:5514",
        transform=from_origin(WEST, NORTH, 1, 1),
    ) as roofs:
        for key in TILES:
            p = CACHE / key
            x, y = tile_origin(key)
            r, c = map(int, key)
            for name in [
                "dmr.tif",
                "dmp.tif",
                "dmp-ok.tif",
                "ortofoto.jpg",
                "inspire-bu.gml",
                "zabaged-buildings.geojson",
                "forest.geojson",
                "fields.geojson",
                "water.geojson",
                "rail.geojson",
                "parking.geojson",
                *LAYERS,
                *(["power-lines.geojson", "power-masts.geojson"] if SCENE else []),
            ]:
                record = json.loads((p / (name + ".source")).read_bytes())
                bounds = "%2C".join(map(str, (x, y - SIZE, x + SIZE, y)))
                if bounds not in record["url"] or digest(p / name) != record["sha256"]:
                    raise ValueError(f"Invalid source {key}/{name}")
                records[key + "/" + name] = record["sha256"]
            for name in ("dmr.tif", "dmp.tif", "dmp-ok.tif"):
                with rasterio.open(p / name) as f:
                    n = 2000 if name == "dmp-ok.tif" else 1000
                    z = f.read(1)
                    if (
                        z.shape != (n, n)
                        or not np.allclose(
                            f.bounds, (x, y - SIZE, x + SIZE, y), atol=0.01, rtol=0
                        )
                        or not np.all(
                            (z > (-500 if name == "dmp-ok.tif" else 0)) & (z < 3000)
                        )
                    ):
                        raise ValueError(
                            f"Invalid raster {key}/{name}: {z.min()} {z.max()}"
                        )
                    if name == "dmr.tif":
                        dem[r * n : (r + 1) * n, c * n : (c + 1) * n] = z
                    if name == "dmp-ok.tif":
                        roofs.write(z, 1, window=Window(c * n, r * n, n, n))
    np.save(WORK / "dem.npy", dem)
    return records


def ground_mesh(key, dem, project):
    # All common edges use the same 2 m samples. Inside, retain additional
    # measured vertices where relief deviates from a plane by more than 22 cm.
    r, c = map(int, key)
    x, y = tile_origin(key)
    a = dem[r * 1000 : (r + 1) * 1000, c * 1000 : (c + 1) * 1000]
    v = Delatin(a, max_error=0.22).vertices
    use = np.zeros((1000, 1000), bool)
    use[999 - v[:, 1].astype(int), v[:, 0].astype(int)] = True
    j, i = np.nonzero(use)
    points = np.column_stack((2 * i + 1, 2 * j + 1))
    edge = np.r_[0, np.arange(1, 2000, 2), 2000]
    for k in (0, 2000):
        line = np.column_stack((edge, np.full_like(edge, k)))
        points = np.vstack((points, line, line[:, ::-1]))
    if not SCENE and key == "22":
        radius = np.max(abs(points - 1000), axis=1)
        points = points[radius >= 511]
        t = np.arange(489, 1512, 2)
        for k in (489, 1511):
            line = np.column_stack((t, np.full_like(t, k)))
            points = np.vstack((points, line, line[:, ::-1]))
    points = np.unique(points, axis=0)
    # S-JTSK has north positive, unlike the ESU mesh.
    xy = points * [1, -1] + [x, y]
    from scipy.ndimage import map_coordinates

    z = map_coordinates(
        dem,
        [(NORTH - xy[:, 1] - 1) / 2, (xy[:, 0] - WEST - 1) / 2],
        order=1,
        mode="nearest",
    )
    dt = Delaunay(xy)
    tri = dt.simplices
    vertices = project(np.column_stack((xy, z)))
    if not SCENE and key == "22":
        tri = tri[np.max(abs(points[tri].mean(axis=1) - 1000), axis=1) > 511]
        central = (
            np.load(WORLD / "SM_Terrain_LKCTRE_Detail.npz")["vertices_cm"].reshape(
                512, 512, 3
            )
            / 100.0
        )
        rim = np.max(abs(points - 1000), axis=1) == 511
        i, j = ((points[rim] - 489) // 2).T
        if rim.sum() != 2044:
            raise ValueError("Missing airport rim")
        vertices[rim] = central[j, i]
    uv = points / 2000.0
    return vertices, tri, uv, LinearNDInterpolator(dt, np.column_stack((vertices, z)))


def network(key, p, temp):
    src = temp / "network"
    src.mkdir(exist_ok=True)
    evidence = {}
    for name, layer in LAYERS.items():
        evidence[name] = dict(
            json.loads((p / (name + ".source")).read_bytes()), layer=layer
        )
        (src / name).write_bytes((p / name).read_bytes())
    (src / "network.json").write_text(json.dumps(evidence))
    return load_network(temp, temp)[0]


def houses(key, p, temp, lines, ground, project):
    x, y = tile_origin(key)
    # INSPIRE sometimes assigns one register ID to several distinct polygons.
    import xml.etree.ElementTree as ET

    from lkctre_buildings import BU, GML

    doc = ET.parse(p / "inspire-bu.gml")
    for feature in doc.iter(BU + "Building"):
        coords = feature.findtext(".//" + GML + "posList")
        if coords:
            suffix = hashlib.sha256(coords.encode()).hexdigest()[:16]
            feature.set(GML + "id", feature.attrib[GML + "id"] + "-" + suffix)
    doc.write(temp / "parts.gml", encoding="utf-8")
    outlines, points, attrs = inspire_footprints(temp / "parts.gml")
    recovered, _ = recover_footprints(
        json.loads((p / "zabaged-buildings.geojson").read_bytes()), outlines, points
    )
    items = []
    masks = []
    for ident, poly in [*outlines.items(), *((k, v[1]) for k, v in recovered.items())]:
        masks.append(poly.buffer(0.65))
        centre = poly.representative_point()
        if not (x <= centre.x < x + 2000 and y - 2000 < centre.y <= y):
            continue
        parts = [
            s
            for s in polygons(
                poly.difference(AIRFIELD).intersection(
                    box(WEST, NORTH - 10000, WEST + 10000, NORTH)
                )
            )
            if s.area >= 1.5
        ]
        if parts:
            items.append(
                (ident, "INSPIRE BU" if ident in outlines else "ZABAGED", parts)
            )
    report = {
        "inputs": {"buildings/inspire-bu.gml": {"sha256": digest(p / "inspire-bu.gml")}}
    }
    batches = []
    if items:
        (temp / "buildings").mkdir(exist_ok=True)
        layer = {
            "outlines": items,
            "attributes": attrs,
            "dsm": WORK / "roofs.tif",
            "report": report,
        }

        # Shared DSM spans tile boundaries. Continue the nearest edge under overhanging walls.
        def heights(xy):
            return ground(xy.clip([x, y - 2000], [x + 2000, y]))[:, 3]

        author_buildings(layer, temp, [], heights, lambda q: project(q) * 100, lines)
        if report["renderedBuildings"]:
            b = np.load(temp / "SM_LKCTRE_Buildings.npz")
            xyz = b["vertices_cm"].astype(float) / 100
            uv = b["uv"].copy()
            uv[:, 1] = 1 - uv[:, 1]
            cells = np.floor(xyz.reshape(-1, 3, 3).mean(axis=1)[:, :2] / 350).astype(
                int
            )
            ids = cells[:, 0] * 100 + cells[:, 1]
            for label in np.unique(ids):
                ix = np.flatnonzero(ids == label)[:, None] * 3 + np.arange(3)
                # Reuse vertices within a face, preserving sharp edges between walls.
                data = np.column_stack((xyz, uv))[ix.ravel()].astype("f4")
                values, inv = np.unique(data, axis=0, return_inverse=True)
                batches.append((values[:, :3], inv.reshape(-1, 3), values[:, 3:]))
    return masks, batches, report


def write_mesh(f, vertices, tri, uv):
    if not np.isfinite(vertices).all():
        raise ValueError("Invalid geometry")
    np.array([len(vertices), len(tri)], "<u4").tofile(f)
    vertices.astype("<f4").tofile(f)
    tri.astype("<u4").tofile(f)
    uv.astype("<f4").tofile(f)


def geometry(key):
    p = CACHE / key
    temp = WORK / key
    temp.mkdir(exist_ok=True)
    lines = network(key, p, temp)
    project, _ = project_esu()
    dem = np.load(WORK / "dem.npy", mmap_mode="r")
    v, t, uv, ground = ground_mesh(key, dem, project)
    print(key, "terrain", len(v), len(t), flush=True)
    masks, batches, report = houses(key, p, temp, lines, ground, project)
    with (temp / "geometry.bin").open("wb") as f:
        write_mesh(f, v, t, uv)
        np.array([len(batches)], "<u4").tofile(f)
        for batch in batches:
            write_mesh(f, *batch)
    from shapely import to_wkb

    (temp / "masks.json").write_text(json.dumps(to_wkb(masks, hex=True).tolist()))
    stats = {
        "vertices": len(v),
        "triangles": len(t),
        "buildings": report.get("renderedBuildings", 0),
        "skipped": report.get("insufficientHeight", 0),
        "buildingFaces": sum(len(b[1]) for b in batches),
    }
    (temp / "geometry.json").write_text(json.dumps(stats))
    print(key, stats, flush=True)


def texture(stream, pixels, codec):
    image = Image.fromarray(pixels).resize((4096, 4096), Image.Resampling.BILINEAR)
    for level in range(11):
        buf = io.BytesIO()
        image.save(buf, "DDS", pixel_format=codec)
        data = buf.getbuffer()[148 if codec == "BC5" else 128 :]
        if len(data) != image.width**2 // (2 if codec == "DXT1" else 1):
            raise ValueError("Bad block compression")
        stream.write(data)
        image = image.reduce(2)


def cover(key, p, temp, roads):
    from shapely import from_wkb

    x, y = tile_origin(key)
    transform = from_origin(x, y, 0.5, 0.5)

    def burn(shapes):
        return (
            rasterize(
                shapes, out_shape=(4000, 4000), transform=transform, dtype="uint8"
            )
            if len(shapes)
            else np.zeros((4000, 4000), "u1")
        )

    def features(name):
        return json.loads((p / (name + ".geojson")).read_bytes())["features"]

    def mask(name):
        return burn([f["geometry"] for f in features(name)]).astype(bool)

    field = []
    parcels = []
    for f in features("fields"):
        geom = shape(f["geometry"])
        if geom.area < 5000:
            continue
        label = int(f["properties"]["fid_zbg"])
        rectangle = np.asarray(geom.minimum_rotated_rectangle.exterior.coords)
        edges = np.diff(rectangle, axis=0)
        axis = edges[np.argmax(np.linalg.norm(edges, axis=1))]
        parcels.append((label, axis, None, SPECIES[label % 3]))
        field.append((geom, len(field) + 1))
    ids = (
        rasterize(field, out_shape=(4000, 4000), transform=transform, dtype="uint16")
        if field
        else np.zeros((4000, 4000), "u2")
    )
    if not SCENE:
        # Continue the pilot's two boundary crops through the source polygons.
        # The northern wheat and eastern maize share a single ZABAGED feature.
        from lkctre_detail import DEFAULT_PROFILE

        local = {
            name: (direction, outline, species)
            for name, direction, outline, species in DEFAULT_PROFILE.crop_parcels
        }
        for idx, (label, _, _, _) in enumerate(list(parcels), 1):
            if label == 441351507:
                direction, _, species = local["southeast"]
                parcels[idx - 1] = (label, direction, None, species)
            if label == 474880833:
                d, _, s = local["east"]
                parcels[idx - 1] = (label, d, None, s)
                d, outline, s = local["north"]
                parcels.append((label, d, None, s))
                a, b = np.array(outline[1:3])
                rows, cols = np.nonzero(ids == idx)
                limit = a[0] + (y - 0.5 * (rows + 0.5) - a[1]) * (a[0] - b[0]) / (
                    a[1] - b[1]
                )
                wheat = x + 0.5 * (cols + 0.5) < limit
                ids[rows[wheat], cols[wheat]] = len(parcels)
    houses = burn(from_wkb(json.loads((temp / "masks.json").read_bytes()))).astype(bool)
    forest = mask("forest")
    classes = np.full(ids.shape, MEADOW, dtype="uint8")
    classes[ids > 0] = FIELD
    classes[forest] = WOOD
    classes[mask("rail") | mask("parking") | houses] = PAVED
    classes[roads["gravel"] | roads["dirt"]] = TRACK
    classes[roads["asphalt"]] = PAVED
    classes[mask("water")] = WATER
    if SCENE:
        for strip in SCENE["strips"]:
            lane = LineString(strip["axis"]).buffer(
                strip["width"] / 2, cap_style="flat"
            )
            if lane.intersects(box(x, y - 2000, x + 2000, y)):
                mask_lane = burn([lane]).astype(bool)
                for layer in roads.values():
                    layer[mask_lane] = False
                classes[mask_lane] = PAVED if strip["paved"] else MEADOW
                roads["asphalt"][mask_lane] = strip["paved"]
                roads["shoulder"][burn([lane.buffer(4)]).astype(bool)] = True
    ids[classes != FIELD] = 0
    return classes, ids, parcels, houses


def plants(key, p, temp, classes, ids, parcels, houses, roads, ground, f):
    x, y = tile_origin(key)
    rng = np.random.default_rng(814 + int(key))

    def cells(a):
        return a.reshape(1000, 4, 1000, 4)

    def middle(a):
        return a[2::4, 2::4]

    with rasterio.open(p / "dmr.tif") as dem, rasterio.open(p / "dmp.tif") as dmp:
        height = dmp.read(1) - dem.read(1)
    photo = Image.open(p / "ortofoto.jpg")
    if photo.size != (4000, 4000):
        raise ValueError("Invalid orthophoto dimensions")
    r, g, b = np.asarray(photo).transpose(2, 0, 1)
    green = cells((g > 1.035 * r) & (g > 1.12 * b) & (g > 27)).mean(axis=(1, 3))
    blocked = cells(
        houses | roads["shoulder"] | (classes == PAVED) | (classes == WATER)
    ).any(axis=(1, 3))
    if not SCENE and key == "22":
        blocked[244:756, 244:756] = True
    forest = middle(classes) == WOOD
    canopy = (
        (height >= 3)
        & (height <= 40)
        & ~blocked
        & (forest | ((green >= 0.49) & (height <= 24)))
    )
    # Height-ranked local maxima, with a second pass in the canopy gaps.
    score = np.where(canopy, height + rng.random(height.shape), -100.0)
    trees = canopy & (score == maximum_filter(score, size=5))
    remaining = canopy & ~maximum_filter(trees, size=5)
    score[~remaining] = -100.0
    trees |= remaining & (score == maximum_filter(score, size=5))
    rr, cc = np.nonzero(trees)
    centres = ground(np.column_stack((x + cc * 2 + 1, y - rr * 2 - 1)))[:, :3]
    data = np.column_stack((centres, rng.uniform(0, 360, len(rr)), height[rr, cc] / 12))
    if not np.isfinite(data).all():
        raise ValueError("Invalid trees")
    np.array([len(data)], "<u4").tofile(f)
    data.astype("<f4").tofile(f)
    grass = (middle(classes) == MEADOW) & (green >= 0.31) & (height < 1.6) & ~blocked
    types = np.array([0, *[1 + SPECIES.index(k[-1]) for k in parcels]], "u1")
    crops = types[middle(ids)]
    crops[blocked | maximum_filter(trees, size=3)] = 0
    grass[crops > 0] = False
    # Compact resident plant groups. One centimetre local coordinates in 50 m cells.
    counts = np.zeros(4, dtype=int)
    sites = np.zeros_like(classes)
    blocks = []
    for row in range(0, 1000, 25):
        for col in range(0, 1000, 25):
            sl = np.s_[row : row + 25, col : col + 25]
            labels = crops[sl]
            keep = grass[sl] | (labels > 0)
            if not keep.any():
                continue
            nr = np.where(labels > 0, 5, 2 + (rng.random(labels.shape) < 0.79))
            i, j = np.nonzero(keep)
            i, j = np.repeat(i, nr[i, j]) + row, np.repeat(j, nr[i, j]) + col
            k = crops[i, j]
            # Jittered strata preserve bunches without a square lattice of clumps.
            a = rng.random(len(k))
            b = rng.random(len(k))
            uv = np.column_stack((2 * (j + a), 2 * (i + b)))
            rr, cc = (uv[:, ::-1] * 2).astype(int).T
            valid = (types[ids[rr, cc]] == k) & ((k > 0) | (classes[rr, cc] == MEADOW))
            uv, k, rr, cc = uv[valid], k[valid], rr[valid], cc[valid]
            if not len(k):
                continue
            sites[rr[k > 0], cc[k > 0]] = 1
            counts += np.bincount(k, minlength=4)
            pos = ground(uv * [1, -1] + [x, y])[:, :3]
            anchor = pos.mean(axis=0).astype("f4")
            offsets = np.rint((pos - anchor) * 100)
            if not np.all(abs(offsets) < 32768):
                raise ValueError("Plant offset overflow")
            record = np.empty((len(k), 8), "u1")
            record[:, :6] = offsets.astype("<i2").view("u1")
            record[:, 6] = k
            record[:, 7] = rng.integers(0, 256, len(k))
            blocks.append((anchor, record))
    np.array([len(blocks)], "<u4").tofile(f)
    for anchor, record in blocks:
        anchor.tofile(f)
        np.array([len(record)], "<u4").tofile(f)
        record.tofile(f)
    return (
        grass,
        sites,
        dict(trees=len(data), **dict(zip(("grass", *SPECIES), map(int, counts)))),
    )


def landscape(key):
    temp = WORK / key
    p = CACHE / key
    x, y = tile_origin(key)
    lines = network(key, p, temp)
    roads = road_masks(lines, (x, y - 2000, x + 2000, y), (4000, 4000))
    classes, ids, parcels, houses = cover(key, p, temp, roads)
    project, _ = project_esu()
    ground = ground_mesh(key, np.load(WORK / "dem.npy", mmap_mode="r"), project)[-1]
    with (temp / "plants.bin").open("wb") as f:
        grass, sites, stats = plants(
            key, p, temp, classes, ids, parcels, houses, roads, ground, f
        )
    print(key, stats, flush=True)
    del ground, houses
    images = [np.empty((4000, 4000, k), "u1") for k in (3, 3, 4, 3)]
    for i in (0, 2000):
        for j in (0, 2000):
            sl = np.s_[i : i + 2000, j : j + 2000]
            offset = (2 * (NORTH - y) + i, 2 * (x - WEST) + j)
            ls = classes[sl]
            base, mask = appearance(
                ls,
                {name: a[sl] for name, a in roads.items()},
                ids[sl],
                parcels,
                pixel_origin=offset,
            )
            mask[2] = (ls == FIELD) * 255
            density = np.repeat(
                np.repeat(grass[i // 4 : i // 4 + 500, j // 4 : j // 4 + 500], 4, 0),
                4,
                1,
            )
            canopy, normal, _ = canopy_layers(
                ls, base, ids[sl], density, sites[sl], parcels, pixel_origin=offset
            )
            for target, layer in zip(images, [base, mask, canopy, normal]):
                target[sl] = layer.transpose(1, 2, 0)
    if SCENE:
        from runway_scene import paint

        paint(images, SCENE["strips"], x, y)
    if not SCENE and key == "22":
        # Match the airfield's original noise and colour at its four borders.
        # Leave roads, roofs and water on their measured alignments.
        row, col = np.ogrid[:4000, :4000]
        distance = np.maximum(abs(row - 1999.5), abs(col - 1999.5)) - 1022
        a, b = np.nonzero(
            (abs(distance) < 56) & ((classes == FIELD) | (classes == MEADOW))
        )
        feather = np.clip(1.0 - abs(distance[a, b]) / 56, 0, 1).astype("f4")[:, None]
        feather = feather**2 * (3.0 - 2.0 * feather)
        for image, name in zip(
            images, ["land-cover", "turf-mask", "canopy-cover", "canopy-normal"]
        ):
            source = np.array(Image.open(WORLD / "appearance" / (name + ".png")))
            ref = source[np.clip(a - 976, 0, 2047), np.clip(b - 976, 0, 2047)]
            image[a, b] = np.rint(image[a, b] * (1 - feather) + ref * feather)
    with (temp / "cover.bin").open("wb") as f:
        for image, codec in zip(images, ["DXT1", "DXT1", "DXT5", "BC5"]):
            texture(f, image, codec)
    (temp / "landscape.json").write_text(json.dumps(stats))
    print(key, "cover ready", flush=True)


def prepare_tiles():
    WORK.mkdir(exist_ok=True)
    records = inputs()
    with ProcessPoolExecutor(3) as pool:
        for step, label in [
            (geometry, "Terén a budovy"),
            (landscape, "Pole, stromy a materiály"),
        ]:
            for i, _ in enumerate(pool.map(step, TILES), 1):
                if os.environ.get("FLYING_PROGRESS"):
                    from prepare_location import notify

                    notify(f"{label} · {i} / {len(TILES)} dlaždic")
    (WORK / "hashes.json").write_text(json.dumps(records))


def assemble(out, sha, terrain, strip):
    import shutil

    records = json.loads((WORK / "hashes.json").read_bytes())
    stats = {}
    vertices, faces, coords = [], [], []
    offset = 0
    for key in TILES:
        temp = WORK / key
        stats[key] = {
            **json.loads((temp / "geometry.json").read_bytes()),
            **json.loads((temp / "landscape.json").read_bytes()),
        }
        with (temp / "geometry.bin").open("rb") as f:
            n, t = map(int, np.fromfile(f, "<u4", 2))
            v = np.fromfile(f, "<f4", n * 3).reshape(n, 3)
            tri = np.fromfile(f, "<u4", t * 3).reshape(t, 3)
            uv = np.fromfile(f, "<f4", n * 2).reshape(n, 2)
            vertices.append(v)
            faces.append(tri + offset)
            coords.append(uv)
            offset += n
    validate_seams(vertices, coords, terrain)
    surface = out / "surface.tmp"
    with surface.open("wb") as f:
        f.write(sha.encode("ascii"))
        project_esu()[1].astype("<f8").tofile(f)
        write_mesh(
            f, np.concatenate(vertices), np.concatenate(faces), np.concatenate(coords)
        )
        for mesh in (terrain, strip):
            if mesh is None:
                np.array([0, 0], "<u4").tofile(f)
                continue
            v = mesh["vertices_cm"] / 100
            t = mesh["triangles"]
            np.array([len(v), len(t)], "<u4").tofile(f)
            v.astype("<f4").tofile(f)
            t.astype("<u4").tofile(f)
        if SCENE:
            np.asarray(strip["spawn"], "<f8").tofile(f)
    scene = out / "landscape.tmp"
    with scene.open("wb") as f:
        f.write(b"FLYLAND2" if SCENE else b"LKCTRE10")
        f.write(hashlib.sha1(surface.read_bytes()).digest())
        for key, v, t in zip(TILES, vertices, faces):
            temp = WORK / key
            np.array([len(v), len(t)], "<u4").tofile(f)
            with (temp / "geometry.bin").open("rb") as source:
                source.seek(8 + 20 * len(v) + 12 * len(t))
                shutil.copyfileobj(source, f)
            for name in ("plants.bin", "cover.bin"):
                with (temp / name).open("rb") as source:
                    shutil.copyfileobj(source, f)
    totals = {k: sum(item[k] for item in stats.values()) for k in stats["00"]}
    report = {
        "bounds5514": [WEST, NORTH - 10000, WEST + 10000, NORTH],
        "tiles": stats,
        "outer": totals,
        "sourceHashes": records,
        "surfaceSha256": digest(surface),
        "landscapeSha256": digest(scene),
    }
    scene.replace(out / "landscape.bin")
    surface.replace(out / "surface.bin")
    (out / "landscape.json").write_text(json.dumps(report, indent=2))
    print(totals, flush=True)


def validate_seams(vertices, coords, terrain):
    for i, (v, uv) in enumerate(zip(vertices, coords)):
        for axis, stride in ((0, 1), (1, 5)):
            if (i // stride) % 5 == 4:
                continue
            other = coords[i + stride]
            a = v[uv[:, axis] == 1]
            b = vertices[i + stride][other[:, axis] == 0]
            if len(a) != 1002 or not np.array_equal(a, b):
                raise ValueError(f"Terrain seam mismatch at {i} axis {axis}")
    if terrain is None:
        return
    rim = vertices[12][np.isclose(np.max(abs(coords[12] - 0.5), axis=1), 0.2555)]
    grid = terrain["vertices_cm"].reshape(512, 512, 3) / 100
    expected = np.vstack([grid[0], grid[-1], grid[1:-1, 0], grid[1:-1, -1]])
    if len(rim) != 2044 or set(map(tuple, rim)) != set(map(tuple, expected)):
        raise ValueError("Airfield seam mismatch")
