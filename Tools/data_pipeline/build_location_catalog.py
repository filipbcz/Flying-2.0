"""Build the offline menu index and content-addressed runtime files from installed regions."""
import argparse
import hashlib
import json
import math
import shutil

import tempfile
from pathlib import Path
from urllib.parse import urlparse

import numpy as np
import rasterio

from build_regional import official_transform

# Grid v1. A tile has 128 intervals and shares its outer vertices with its neighbours.
COLUMNS, ROWS, CELLS = 80, 125, 128


def encoded(record):
    return json.dumps(record, ensure_ascii=False, sort_keys=True, allow_nan=False).encode("utf-8")


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def publish(directory, payload):
    digest = hashlib.sha256(payload).hexdigest()
    destination = directory / digest
    if not destination.exists():
        destination.write_bytes(payload)
    return dict(sha256=digest, bytes=len(payload))


def file_hash(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def publish_file(directory, source, digest):
    target = directory / digest
    if not target.is_file() or file_hash(target) != digest:
        with tempfile.NamedTemporaryFile(dir=directory, delete=False) as stream:
            with source.open("rb") as reader:
                shutil.copyfileobj(reader, stream, 1024 * 1024)
        temp = Path(stream.name)
        if file_hash(temp) != digest:
            temp.unlink()
            raise ValueError(f"Source changed while publishing {source.name}")
        temp.replace(target)
    return dict(sha256=digest, bytes=target.stat().st_size)


def raster_grid(paths):
    pieces = []
    for path in paths:
        with np.load(path, allow_pickle=False) as data:
            pieces.append(tuple(data[k] for k in ("east_m", "north_m", "baltic1957_height_m")))
    east = np.unique(np.concatenate([part[0] for part in pieces]))
    north = np.unique(np.concatenate([part[1] for part in pieces]))
    heights = np.full((len(north), len(east)), np.nan)
    for x, y, values in pieces:
        indices = np.ix_(np.searchsorted(north, y), np.searchsorted(east, x))
        previous = heights[indices]
        if np.any(np.isfinite(previous) & (previous != values)):
            raise ValueError("Inconsistent source elevation seam")
        heights[indices] = values
    if not np.isfinite(heights).all():
        raise ValueError("Incomplete elevation grid")
    return east, north, heights


def sample_grid(grid, x, y):
    east, north, height = grid
    if x.min() < east[0] or x.max() > east[-1] or y.min() < north[0] or y.max() > north[-1]:
        raise ValueError("Missing height samples inside the region")
    i = np.clip(np.searchsorted(east, x) - 1, 0, len(east)-2)
    j = np.clip(np.searchsorted(north, y) - 1, 0, len(north)-2)
    u = (x - east[i]) / (east[i+1] - east[i])
    v = (y - north[j]) / (north[j+1] - north[j])
    return ((1-v) * ((1-u)*height[j, i] + u*height[j, i+1])
            + v * ((1-u)*height[j+1, i] + u*height[j+1, i+1]))


def make_tiles(root, manifest, directory, tiles, borders, rotated=False):
    grid = raster_grid([root / path for path in manifest["files"]
                        if path.startswith("generated/terrain/") and path.endswith("/lod0.npz")])
    transform = official_transform(root / "grids")
    bounds = read(root / "region.json")["bounds"]
    result = []
    with rasterio.open(root / "generated/imagery/ortofoto-mips.tif") as image:
        crs = image.crs.to_epsg()
        if crs not in (4326, 5514):
            raise ValueError("Expected Ortofoto in EPSG:4326 or EPSG:5514")
        rgb = image.read((1, 2, 3))
        for y in range(math.ceil(bounds["minLatDeg"]*ROWS), math.floor(bounds["maxLatDeg"]*ROWS)):
            for x in range(math.ceil(bounds["minLonDeg"]*COLUMNS), math.floor(bounds["maxLonDeg"]*COLUMNS)):
                key = (x, y)
                result.append(key)
                if key in tiles:
                    continue
                lon, lat = np.meshgrid((x*CELLS + np.arange(CELLS+1))/(COLUMNS*CELLS),
                                       (y*CELLS + np.arange(CELLS+1))/(ROWS*CELLS))
                e, n, _ = transform.transform(lon, lat, np.zeros_like(lat), direction="INVERSE", errcheck=True)
                if rotated and (e.min() < grid[0][0] or n.min() < grid[1][0] or
                                e.max() > grid[0][-1] or n.max() > grid[1][-1]):
                    result.pop()
                    continue
                z = sample_grid(grid, e, n)
                _, _, elevations = transform.transform(e, n, z, errcheck=True)
                if not np.isfinite(elevations).all():
                    raise ValueError("Invalid ellipsoidal elevation")
                col, row = (~image.transform) * ((lon, lat) if crs == 4326 else (e, n))
                if col.min() < 0 or row.min() < 0 or col.max() >= image.width or row.max() >= image.height:
                    raise ValueError("Insufficient Ortofoto coverage")
                vertices = np.empty(lon.shape, dtype=[("height", "<f4"), ("rgba", "u1", 4)])
                vertices["height"] = elevations
                vertices["rgba"][:, :, :3] = rgb[:, row.astype(int), col.astype(int)].transpose(1, 2, 0)
                vertices["rgba"][:, :, 3] = 255
                # Resolve independent exports on shared edges once, including four-way corners.
                for j, i in ((0, slice(None)), (-1, slice(None)), (slice(None), 0), (slice(None), -1)):
                    edge = vertices[j, i]
                    for index, (u, v) in enumerate(zip(lon[j, i], lat[j, i])):
                        edge[index] = borders.setdefault((u, v), edge[index].copy())
                tiles[key] = dict(x=x, y=y, **publish(directory, vertices.tobytes()))
    if not result:
        raise ValueError(f"No complete grid cell in {root}")
    return result


def add_region(root, output, catalog, tiles, borders, terrain_only):
    source = read(root / "install-manifest.json")
    if source["runtimeNetworkRequired"]:
        raise ValueError("Online region")
    for path, digest in source["files"].items():
        member = (root / path).resolve()
        if not member.is_relative_to(root) or file_hash(member) != digest:
            raise ValueError(f"Corrupt source member {path}")
    region = read(root / "region.json")
    if region["regionId"] != source["regionId"] or region["bounds"]["crs"] != "EPSG:4326":
        raise ValueError("Inconsistent region metadata")
    if not {"region.json", "generated/imagery/ortofoto-mips.tif"} <= source["files"].keys():
        raise ValueError("Missing terrain authority")
    detailed = "flight/scene.json" in source["files"]
    cells = make_tiles(root, source, output, tiles, borders, rotated=detailed)
    if terrain_only:
        return
    required = {"region.json", "airports.json", "safe-starts.json", "runway-surfaces.json"}
    if detailed:
        required.update("flight/" + name for name in (
            "scene.json", "sources.json", "surface.bin", "landscape.bin", "night.bin", "country.bin", "airspace.bin"))
        with (root / "flight/surface.bin").open("rb") as surface:
            if surface.read(64).decode("ascii") != source["files"]["flight/scene.json"]:
                raise ValueError("Wrong flight surface identity")
    if not required <= source["files"].keys():
        raise ValueError("Missing airport authority")
    database = read(root / "airports.json")["aerodromes"]
    starts = read(root / "safe-starts.json")["starts"]
    required.update(s["file"] for s in read(root / "runway-surfaces.json")["surfaces"])
    for airport in database:
        for runway in airport["runways"]:
            required.update(p["sourceDocument"] for p in runway["provenance"])
    if detailed:
        required.update("flight/" + name for name in (
            "scene.json", "sources.json", "surface.bin", "landscape.bin", "night.bin", "country.bin", "airspace.bin"))
        with (root / "flight/surface.bin").open("rb") as surface:
            if surface.read(64).decode("ascii") != source["files"]["flight/scene.json"]:
                raise ValueError("Wrong flight surface identity")
    if not required <= source["files"].keys():
        raise ValueError("Missing source or runway")
    files = {path: publish_file(output, root / path, source["files"][path]) for path in sorted(required)}
    # Keep an actual terrain sample grid in the CoreSim package as well as a shared tile index.
    origin = database[0]["referencePointWgs84"]
    center = (math.floor(origin["lonDeg"]*COLUMNS), math.floor(origin["latDeg"]*ROWS))
    if center not in cells:
        raise ValueError("Origin missing terrain")
    files["generated/terrain/origin.bin"] = {k: tiles[center][k] for k in ("sha256", "bytes")}
    index = [tiles[key] for key in cells]
    files["generated/terrain/index.json"] = publish(output, encoded(index))
    manifest = dict(version=source["version"], regionId=source["regionId"], runtimeNetworkRequired=False,
                    sourceManifest=hashlib.sha256((root / "install-manifest.json").read_bytes()).hexdigest(),
                    files={name: member["sha256"] for name, member in files.items()})
    files["install-manifest.json"] = publish(output, encoded(manifest))
    package = files["install-manifest.json"]["sha256"]
    catalog["packages"][package] = dict(files=files, cells=cells)
    # Bundle a small georeferenced chart preview with the local index, even for HTTPS installs.
    west, east = min(x for x, y in cells), max(x for x, y in cells)
    south, north = min(y for x, y in cells), max(y for x, y in cells)
    preview = np.zeros(((north-south+1)*32, (east-west+1)*32, 4), dtype="u1")
    for x, y in cells:
        payload = np.fromfile(output / tiles[x, y]["sha256"], dtype="u1").reshape(CELLS+1, CELLS+1, 8)
        row, col = (north-y)*32, (x-west)*32
        preview[row:row+32, col:col+32] = payload[-3::-4, 2::4, [6, 5, 4, 7]]
    previews = output.parent / "previews"
    previews.mkdir(exist_ok=True)
    (previews / package).write_bytes(preview.tobytes())
    for airport in database:
        positions = [s for s in starts if s["airportId"] == airport["id"]]
        if not positions:
            continue
        for start in positions:
            pos = start["positionWgs84"]
            key = (math.floor(pos["lonDeg"]*COLUMNS), math.floor(pos["latDeg"]*ROWS))
            if key not in cells:
                raise ValueError("Start outside complete terrain tiles")
        point = airport["referencePointWgs84"]
        catalog["locations"].append(dict(id=airport["id"], name=airport["name"], package=package,
                                         lon=point["lonDeg"], lat=point["latDeg"],
                                         runways=", ".join(r["designator"] for r in airport["runways"])))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("regions", nargs="+", type=Path)
    parser.add_argument("--terrain-only", type=Path, action="append", default=[])
    parser.add_argument("--base-url", default="", help="HTTPS directory containing the hash-named files")
    args = parser.parse_args()
    if args.base_url and urlparse(args.base_url).scheme != "https":
        parser.error("Use an HTTPS directory or omit --base-url for a local repository")
    catalog = dict(schema="flying.locations.v1", baseUrl=args.base_url, packages={}, locations=[])
    tiles, borders = {}, {}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    objects = output / "objects"
    objects.mkdir(exist_ok=True)
    for path in args.regions + args.terrain_only:
        add_region(path.resolve(), objects, catalog, tiles, borders, path in args.terrain_only)
    if not catalog["locations"] or len({p["id"] for p in catalog["locations"]}) != len(catalog["locations"]):
        raise ValueError("Empty or ambiguous location catalog")
    catalog["tiles"] = list(tiles.values())
    with tempfile.NamedTemporaryFile(dir=output, delete=False) as file:
        file.write(encoded(catalog))
    Path(file.name).replace(output / "catalog.json")
    print(f'{len(catalog["locations"])} locations, {len(tiles)} tiles in {output}')


if __name__ == "__main__":
    main()
