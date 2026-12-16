"""Continuous world-coordinate density and shading for the 10 km bake.

The original airfield recipes are byte-pinned by the installed checkpoint.
This variant samples one global noise lattice across tile edges and shares
the airfield's crop pigmentation and land classes.
"""

import numpy as np
from lkctre_land_cover import (
    FIELD,
    MEADOW,
    PAVED,
    RUNWAY,
    TRACK,
    VERGE,
    WATER,
    crop_pigments,
)


def appearance(classes, roads, plot_ids, parcels, *, pixel_origin):
    rows, columns = np.indices(classes.shape, dtype="float32")
    rgb, turf = terrain_surface(
        classes, roads, rows, columns, plot_ids, parcels, 0.5, pixel_origin
    )
    area = np.pad(turf, 2, mode="edge")
    turf = (
        sum(
            area[y : y + turf.shape[0], x : x + turf.shape[1]]
            for y in range(5)
            for x in range(5)
        )
        / 25
    )
    packed = np.stack(
        (
            np.round(turf * 255).astype("uint8"),
            (classes == WATER).astype("uint8") * 255,
            np.zeros_like(classes),
        )
    )
    return np.moveaxis(np.clip(rgb, 0, 255).astype("uint8"), 2, 0), packed


def fractal_grid(shape, cell, pixel_origin):
    height, width = shape
    y, x = pixel_origin
    row, col = (
        (np.arange(height) + y) // cell - y // cell,
        (np.arange(width) + x) // cell - x // cell,
    )
    fy = ((np.arange(height, dtype="float32") + y) % cell) / cell
    fx = ((np.arange(width, dtype="float32") + x) % cell) / cell
    ex, ey = fx**2 * (3 - 2 * fx), fy**2 * (3 - 2 * fy)
    yy, xx = np.ogrid[
        y // cell : y // cell + row[-1] + 2, x // cell : x // cell + col[-1] + 2
    ]
    bits = ((yy * 73856093) ^ (xx * 19349663) ^ (cell * 83492791)).astype("uint32")
    bits = (bits ^ (bits >> 16)) * np.uint32(0x7FEB352D)
    bits = (bits ^ (bits >> 15)) * np.uint32(0x846CA68B)
    lattice = bits.astype("float32") / 2147483648.0 - 1.0
    horizontal = (1 - ex) * lattice[:, col] + ex * lattice[:, col + 1]
    return (1 - ey[:, None]) * horizontal[row] + ey[:, None] * horizontal[row + 1]


def canopy_layers(
    classes,
    base,
    plots,
    grass_sites,
    crop_sites,
    parcels=(),
    spacing=0.5,
    pixel_origin=None,
):
    """Bake vegetation coverage and canopy-scale relief from the live planting masks."""
    coarse, medium, fine = (
        fractal_grid(classes.shape, cell, pixel_origin) for cell in (43, 9, 2)
    )
    grass = ((classes == MEADOW) | (classes == VERGE)) & (grass_sites > 0.03)
    crop = (classes == FIELD) & (plots > 0)
    grass_density = np.where(
        grass, np.clip(0.50 + 0.245 * grass_sites + 0.135 * medium, 0.28, 0.98), 0
    )
    # Each planted site is the center of a canopy, so smooth the point samples
    # before shading the continuous surface between plant centers.
    crop_sample = crop_sites.astype("float32")
    for axis in (0, 1):
        size = classes.shape[axis]
        pads = [(0, 0), (0, 0)]
        pads[axis] = (2, 2)
        padded = np.pad(crop_sample, pads, mode="edge")
        windows = [
            padded[i : i + size] if axis == 0 else padded[:, i : i + size]
            for i in range(5)
        ]
        crop_sample = sum(windows) / 5
    crop_density = np.where(
        crop, np.clip(0.65 + 0.57 * crop_sample + 0.11 * medium, 0.52, 0.98), 0
    )
    weights = grass_density + crop_density
    tones = np.moveaxis(base, 0, -1).astype("float32")
    target = np.empty_like(tones)
    target[:] = (80, 110, 50)
    palette = {
        "maize": (74, 105, 49),
        "rapeseed": (143, 138, 64),
        "wheat": (126, 133, 71),
    }
    for index, (_, _, _, species) in enumerate(parcels, 1):
        target[crop & (plots == index)] = palette[species]
    clumps = np.clip(0.55 + 0.52 * medium + 0.41 * fine, 0, 1)
    hollow_shade = 0.75 + 0.31 * clumps + 0.12 * coarse
    tint = (6 * coarse + 7 * medium + 5 * fine)[:, :, None] * [0.85, 1.0, 0.64]
    tones = 0.44 * tones + (0.56 * target + tint) * hollow_shade[:, :, None]
    rgba = np.concatenate(
        (
            np.moveaxis(np.clip(tones, 0, 255).astype("uint8"), -1, 0),
            np.round(weights[None] * 255).astype("uint8"),
        )
    )

    relief = (0.20 * grass_density + 0.33 * crop_density) * (
        0.28 + 0.56 * clumps + 0.16 * coarse
    )
    south, east = np.gradient(relief, spacing)
    normal = np.stack((-east, south, np.ones_like(east)))
    normal /= np.linalg.norm(normal, axis=0)
    normal[:, weights == 0] = np.array([0.0, 0.0, 1.0])[:, None]
    encoded = np.round((normal * 0.5 + 0.5) * 255).astype("uint8")
    return (
        rgba,
        encoded,
        {"grass": int(np.count_nonzero(grass)), "crop": int(np.count_nonzero(crop))},
    )


def terrain_surface(
    classes, roads, rows, columns, plot_ids, parcels, spacing, pixel_origin=None
):
    coarse = fractal_grid(classes.shape, 114, pixel_origin)
    medium = fractal_grid(classes.shape, 24, pixel_origin)
    fine = fractal_grid(classes.shape, 5, pixel_origin)
    surface_palette = np.array(
        [
            (89, 107, 62),
            (122, 114, 75),
            (46, 71, 41),
            (67, 93, 89),
            (117, 102, 79),
            (111, 121, 71),
            (92, 113, 62),
            (78, 78, 76),
        ],
        dtype="float32",
    )
    rgb = surface_palette[classes]
    grass = (classes == MEADOW) | (classes == VERGE) | (classes == RUNWAY)
    field = classes == FIELD
    mottling = 14 * coarse + 7 * medium + 5 * fine
    rgb += mottling[:, :, None] * np.array([1.0, 1.05, 0.70], dtype="float32")
    dry = np.clip(0.40 * coarse + 0.75 * medium + 0.30 * fine - 0.08, 0, 0.65)
    rgb += (dry * grass)[:, :, None] * np.array([31.0, 18.0, 5.0], dtype="float32")
    rows += pixel_origin[0]
    columns += pixel_origin[1]
    crop_pigments(
        rgb, field, plot_ids, rows, columns, coarse, medium, fine, parcels, spacing
    )
    natural = (
        (classes != PAVED)
        & (classes != TRACK)
        & (classes != WATER)
        & (classes != RUNWAY)
    )
    for axis in (0, 1):
        rgb = np.where(
            natural[:, :, None],
            (2 * rgb + np.roll(rgb, 2, axis) + np.roll(rgb, -2, axis)) / 4,
            rgb,
        )
    travel_noise = 3.2 * medium + 4.0 * fine
    shoulder = roads["shoulder"] & natural
    rgb[shoulder] = 0.66 * rgb[shoulder] + 0.34 * np.array([115.0, 105.0, 82.0])
    paved = classes == PAVED
    gravel = (classes == TRACK) & roads["gravel"]
    dirt = (classes == TRACK) & roads["dirt"] & ~gravel
    for select, pigment, amplitude in [
        (paved, [77, 78, 77], 1.0),
        (gravel, [132, 124, 109], 1.2),
        (dirt, [104, 113, 72], 0.9),
        (roads["rut"] & dirt, [126, 106, 79], 1.4),
        (roads["rut"] & gravel, [118, 110, 97], 0.7),
    ]:
        rgb[select] = np.asarray(pigment) + amplitude * travel_noise[select, None]
    turf = np.choose(classes, [0.83, 0.67, 0.30, 0.0, 0.87, 0.82, 0.96, 0.37]).astype(
        "float32"
    )
    turf[field] = 0.58
    turf[grass] *= 1 - 0.39 * dry[grass]
    return rgb, turf
