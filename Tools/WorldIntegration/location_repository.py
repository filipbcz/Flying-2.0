"""Publish complete flight scenes incrementally into the offline menu repository."""

import os
import shutil
import sys
import tempfile
from pathlib import Path

import numpy as np
import rasterio
from PIL import Image
from rasterio.transform import from_origin

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "data_pipeline"))
from build_location_catalog import (
    CELLS,
    COLUMNS,
    ROWS,
    add_region,
    encoded,
    file_hash,
    official_transform,
    read,
)

SEED = Path(__file__).with_name("location_catalog.json")
FLIGHT_FILES = (
    "surface.bin",
    "landscape.bin",
    "night.bin",
    "country.bin",
    "airspace.bin",
)


def save(path, data):
    payload = encoded(data)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        stream.write(payload)
    Path(stream.name).replace(path)


def seed(records):
    items = []
    for record in records.values():
        items.append(
            {
                **{k: record[k] for k in ("id", "name", "lat", "lon")},
                "package": "",
                "runways": ", ".join(s["designator"] for s in record["strips"]),
            }
        )
    items.sort(key=lambda i: i["name"])
    return {
        "schema": "flying.locations.v2",
        "baseUrl": "",
        "packages": {},
        "tiles": [],
        "locations": items,
        "attribution": "ČÚZK, ZABAGED – osa letištní dráhy, CC BY 4.0. Derived for simulation only.",
    }


def validate_layers(flight, surface_hash):
    """Reject mixed packages before replacing a live catalog."""
    import hashlib

    with (flight / "surface.bin").open("rb") as surface:
        if surface.read(64).decode("ascii") != file_hash(flight / "scene.json"):
            raise ValueError("Surface belongs to a different airport")
        surface.seek(0)
        geometry = hashlib.file_digest(surface, "sha1").digest()
    for name, magic in (
        ("landscape", "FLYLAND2"),
        ("night", "LKNIGHT4"),
        ("country", "LKFIELD2"),
        ("airspace", "LKAIR001"),
    ):
        expected = magic.encode() + (
            bytes.fromhex(surface_hash) if name == "airspace" else geometry
        )
        with (flight / (name + ".bin")).open("rb") as stream:
            if stream.read(len(expected)) != expected:
                raise ValueError(f"{name} belongs to a different surface")


def source_package(job, root):
    scene = read(job)
    code = scene["id"]
    origin = scene["originLongitudeLatitudeHeight"]
    lon, lat, h = origin
    reference = {"latDeg": lat, "lonDeg": lon, "elevationM": h}
    west, north = scene["west"], scene["north"]
    grid = job.parent.parent / "grids"
    shutil.copytree(grid, root / "grids")
    transform = official_transform(grid)
    coords = np.array(
        [
            transform.transform(west + x, north - y, 0)[:2]
            for x in [0, 10000]
            for y in [0, 10000]
        ]
    )
    bounds = {
        "crs": "EPSG:4326",
        "minLonDeg": coords[:, 0].min(),
        "maxLonDeg": coords[:, 0].max(),
        "minLatDeg": coords[:, 1].min(),
        "maxLatDeg": coords[:, 1].max(),
    }
    identity = "cz-" + code.lower() + "-flight"
    save(
        root / "region.json",
        {
            "regionId": identity,
            "schemaVersion": "flying.region-manifest.v1",
            "bounds": bounds,
            "packageMode": "private",
            "runtimeCompatibility": {
                "minAppVersion": "1.0.0-rc",
                "runtimeNetworkRequired": False,
            },
        },
    )
    flight = root / "flight"
    flight.mkdir()
    src = job.parent / "flight"
    shutil.copyfile(job, flight / "scene.json")
    for name in FLIGHT_FILES:
        os.link(src / name, flight / name)
    report = read(src / "landscape.json")
    if any(
        file_hash(src / (s + ".bin")) != report[s + "Sha256"]
        for s in ("surface", "landscape")
    ):
        raise ValueError("Invalid compiled scene")
    validate_layers(flight, report["surfaceSha256"])
    save(
        flight / "sources.json",
        {
            "attribution": "© ČÚZK, DMR 5G, DMP, Ortofoto, ZABAGED, INSPIRE BU, CC BY 4.0. Derived simulation scenery.",
            "sources": {
                member: read(job.parent / "tiles" / (member + ".source"))
                for member in report["sourceHashes"]
            },
            "summary": report["outer"],
        },
    )
    with (flight / "surface.bin").open("rb") as stream:
        stream.seek(-24, 2)
        heading = np.fromfile(stream, "<f8", 3)[2]
    runways = []
    surfaces = []
    for i, strip in enumerate(scene["strips"]):
        rid = "RWY-" + strip["designator"].replace("/", "-")
        path = f"surfaces/strip-{i}.json"
        (root / "surfaces").mkdir(exist_ok=True)
        save(root / path, strip)
        runways.append(
            {
                "id": rid,
                "designator": strip["designator"],
                "validation": {
                    "status": "unverified",
                    "manualVerification": {"status": "unverified"},
                },
                "provenance": [
                    {
                        "sourceDocument": "flight/scene.json",
                        "checksum": {"algorithm": "sha256", "value": file_hash(job)},
                    }
                ],
            }
        )
        surfaces.append(
            {
                "airportId": code,
                "runwayId": rid,
                "file": path,
                "surfaceType": "asphalt" if strip["paved"] else "grass",
            }
        )
    airport = {
        "id": code,
        "name": scene["name"],
        "referencePointWgs84": reference,
        "operationalStatus": "active",
        "verificationStatus": "unverified",
        "runways": runways,
    }
    save(
        root / "airports.json",
        {"schemaVersion": "flying.aerodrome-database.v1", "aerodromes": [airport]},
    )
    save(
        root / "safe-starts.json",
        {
            "starts": [
                {
                    "id": code + "-training",
                    "airportId": code,
                    "runwayId": runways[0]["id"],
                    "positionWgs84": reference,
                    "trueHeadingDeg": heading,
                    "defaultEligible": False,
                    "requiresUnverifiedFieldOptIn": True,
                }
            ]
        },
    )
    save(root / "runway-surfaces.json", {"surfaces": surfaces})
    terrain = root / "generated/terrain/region"
    terrain.mkdir(parents=True)
    heights = np.load(job.parent / "work/dem.npy", mmap_mode="r")
    axis = np.arange(1, 10000, 2)
    np.savez(
        terrain / "lod0.npz",
        east_m=west + axis,
        north_m=north - axis,
        baltic1957_height_m=heights,
    )
    image = root / "generated/imagery/ortofoto-mips.tif"
    image.parent.mkdir()
    with rasterio.open(
        image,
        "w",
        driver="GTiff",
        width=5000,
        height=5000,
        count=3,
        dtype="uint8",
        crs="EPSG:5514",
        transform=from_origin(west, north, 2, 2),
    ) as output:
        for i in range(5):
            for j in range(5):
                with Image.open(job.parent / f"tiles/{i}{j}/ortofoto.jpg") as photo:
                    output.write(
                        np.asarray(photo.reduce(4)).transpose(2, 0, 1),
                        window=rasterio.windows.Window(j * 1000, i * 1000, 1000, 1000),
                    )
    save(
        root / "install-manifest.json",
        {
            "regionId": identity,
            "version": "scene-2",
            "runtimeNetworkRequired": False,
            "files": {
                p.relative_to(root).as_posix(): file_hash(p)
                for p in root.rglob("*")
                if p.is_file()
            },
        },
    )


def publish_scene(job, index):
    index.parent.mkdir(parents=True, exist_ok=True)
    catalog = read(index if index.exists() else SEED)
    if catalog["schema"] != "flying.locations.v2" or catalog["baseUrl"]:
        raise ValueError("Expected a writable local flight repository")
    code = read(job)["id"]
    slot = next(i for i, item in enumerate(catalog["locations"]) if item["id"] == code)
    old = catalog["locations"][slot]["package"]
    objects = index.parent / "objects"
    objects.mkdir(exist_ok=True)
    tiles = {(t["x"], t["y"]): t for t in catalog["tiles"]}
    borders = {}
    point = catalog["locations"][slot]
    for (x, y), tile in tiles.items():
        # Only an adjacent package can share a border with this 10 km square.
        if abs(x - point["lon"] * COLUMNS) > 12 or abs(y - point["lat"] * ROWS) > 12:
            continue
        path = objects / tile["sha256"]
        if file_hash(path) != tile["sha256"]:
            raise ValueError("Invalid cached tile")
        pixels = np.fromfile(
            path, dtype=[("height", "<f4"), ("rgba", "u1", 4)]
        ).reshape(CELLS + 1, CELLS + 1)
        for k in range(CELLS + 1):
            for i, j in ((k, 0), (k, CELLS), (0, k), (CELLS, k)):
                borders[
                    (x * CELLS + i) / (COLUMNS * CELLS),
                    (y * CELLS + j) / (ROWS * CELLS),
                ] = pixels[j, i].copy()
    with tempfile.TemporaryDirectory(dir=job.parent) as temp:
        source_package(job, Path(temp))
        add_region(Path(temp).resolve(), objects, catalog, tiles, borders, False)
    item = catalog["locations"].pop()
    if item["id"] != code:
        raise ValueError("Airport mismatch")
    catalog["locations"][slot] = item
    if old and old != item["package"]:
        catalog["packages"].pop(old)
    catalog["tiles"] = list(tiles.values())
    save(index, catalog)
    print("Published", code, item["package"], len(tiles), flush=True)
