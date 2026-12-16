"""One local ESU grid shared by airborne weather and the cockpit navigation display."""

import hashlib
import json
from pathlib import Path

import numpy as np
from lkctre_region import CACHE, NORTH, TILES, WEST, WORK, project_esu, tile_origin
from lkctre_roads import load_network
from rasterio.features import rasterize
from rasterio.transform import from_origin
from scipy.ndimage import gaussian_filter, map_coordinates
from shapely import LineString, from_wkb

OUT = Path(__file__).resolve().parents[2] / "unreal/Saved/LKCTREFlight"


def bake():
    atlas = np.zeros((2000, 2000), "u1")
    for key in TILES:
        left, top = tile_origin(key)
        local = WORK / key
        shapes = []
        for label, item in enumerate(("fields", "forest", "water"), 1):
            geo = json.loads((CACHE / key / (item + ".geojson")).read_bytes())
            shapes.extend((f["geometry"], label) for f in geo["features"])
        buildings = from_wkb(json.loads((local / "masks.json").read_bytes()))
        shapes.extend((shape, 4) for shape in buildings)
        shapes.extend(
            (LineString(line).buffer(width / 2), 5)
            for kind, width, line in load_network(local, local)[0]
            if kind == "asphalt"
        )
        x, y = round((left - WEST) / 5), round((NORTH - top) / 5)
        atlas[y : y + 400, x : x + 400] = rasterize(
            shapes,
            out_shape=(400, 400),
            transform=from_origin(left, top, 5, 5),
            dtype="uint8",
            all_touched=True,
        )
    # ESU is almost affine on the 10 km grid. Fit it to control points in the official transform.
    axis = np.linspace(0, 10000, 11)
    u, v = (s.ravel() for s in np.meshgrid(axis, axis))
    project, _ = project_esu()
    pos = project(np.column_stack((WEST + u, NORTH - v, u * 0 + 410)))
    matrix = np.column_stack((pos[:, :2], np.ones_like(u)))
    inverse = np.linalg.lstsq(matrix, np.column_stack((u, v)), rcond=None)[0]
    error = np.max(np.abs(matrix @ inverse - np.column_stack((u, v))))
    if error > 2:
        raise ValueError(f"Local grid error {error:.2f} m")
    y, x = np.indices((1024, 1024)) * 12 - 6138
    coords = np.stack((x, y, np.ones_like(x)), axis=2) @ inverse
    rc = coords[:, :, ::-1].transpose(2, 0, 1)
    cover = map_coordinates(atlas, rc / 5 - 0.5, order=0, cval=6)
    heights = map_coordinates(
        np.load(WORK / "dem.npy", mmap_mode="r"), rc / 2 - 0.5, order=1, mode="nearest"
    )
    # Keep narrow roads legible at map scale without adding them to the heat flux.
    structures = np.choose(cover, [0.0, 0.0, 0.85, 0.0, 1.0, 0.0, 0.0])
    uptake = np.choose(cover, [0.12, 0.76, 0.03, 0.0, 1.0, 0.51, 0.0])
    hot = gaussian_filter(uptake, 5) - 0.68 * gaussian_filter(uptake, 16)
    rough = gaussian_filter(structures, 1.6)
    with (OUT / "airspace.tmp").open("wb") as stream:
        stream.write(b"LKAIR001")
        with (OUT / "surface.bin").open("rb") as source:
            stream.write(hashlib.file_digest(source, "sha256").digest())
        grid = np.empty(
            cover.shape,
            dtype=[("height", "<i2"), ("land", "u1"), ("warm", "i1"), ("rough", "u1")],
        )
        grid["height"] = np.rint(heights * 4)
        grid["land"] = cover
        grid["warm"] = np.rint(np.clip(hot * 175, -127, 127))
        grid["rough"] = np.rint(rough * 255)
        grid.tofile(stream)
    (OUT / "airspace.tmp").replace(OUT / "airspace.bin")
    print("Air grid", np.bincount(cover.ravel()), "fit error", error)


if __name__ == "__main__":
    bake()
