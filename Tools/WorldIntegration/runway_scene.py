"""Runway paint, lighting stations and JSBSim contact use the same local track."""

import numpy as np
from scipy.ndimage import map_coordinates
from shapely import LineString, box


def paint(images, strips, x, y):
    rgb, turf, canopy, _ = images
    for strip in strips:
        a, b = np.array(strip["axis"])
        width = strip["width"]
        d = b - a
        length = np.linalg.norm(d)
        axis = d / length
        g = (
            LineString([a, b])
            .buffer(width / 2, cap_style="flat")
            .intersection(box(x, y - 2000, x + 2000, y))
        )
        if g.is_empty:
            continue
        left, bottom, right, top = g.bounds
        i, j = np.ogrid[
            int(2 * (y - top)) : min(4000, int(2 * (y - bottom)) + 1),
            int(2 * (left - x)) : min(4000, int(2 * (right - x)) + 1),
        ]
        u, v = x + j * 0.5 + 0.25 - a[0], y - i * 0.5 - 0.25 - a[1]
        s = u * axis[0] + v * axis[1]
        t = np.abs(u * axis[1] - v * axis[0])
        inside = (s >= 0) & (s <= length) & (t <= width * 0.5)
        rows, cols = np.nonzero(inside)
        pix = rows + i[0, 0], cols + j[0, 0]
        along, across = s[inside], t[inside]
        edge = width / 2 - across
        threshold = np.minimum(along, length - along)
        if strip["paved"]:
            white = (
                ((across < 0.4) & (along % 50 < 28) & (threshold > 45))
                | (edge < 0.55)
                | ((threshold > 6) & (threshold < 32) & (across % 3 < 1.6) & (edge > 2))
            )
        else:
            rgb[pix] = np.clip(
                rgb[pix] * np.where((across % 8 < 4)[:, None], 1.09, 0.98) + [9, 11, 2],
                0,
                255,
            )
            white = ((edge < 1.4) & ((threshold % 50 < 5) | (threshold < 12))) | (
                (threshold < 1.6) & (edge < min(12, width * 0.28))
            )
        rgb[pix[0][white], pix[1][white]] = [225, 224, 205]
        turf[pix] = 0
        canopy[pix] = 0


def mesh(scene, dem, project):
    vertices, faces = [], []
    offset = 0
    for strip in scene["strips"]:
        a, b = np.array(strip["axis"])
        axis = (b - a) / np.linalg.norm(b - a)
        right = np.array([axis[1], -axis[0]])
        n = strip["stations"]
        xy = (
            np.linspace(a, b, n)[:, None, :]
            + right * strip["width"] * np.array([-0.5, 0, 0.5])[None, :, None]
        ).reshape(-1, 2)
        rc = [(scene["north"] - xy[:, 1] - 1) / 2, (xy[:, 0] - scene["west"] - 1) / 2]
        z = map_coordinates(dem, rc, order=1, mode="nearest")
        v = project(np.column_stack((xy, z)))
        if not vertices:
            centre = v[1::3, :2]
            d = centre[-1] - centre[0]
            start = centre[0] + 14 * d / np.linalg.norm(d)
            spawn = [*start, np.degrees(np.arctan2(d[0], -d[1])) % 360]
        vertices.append(v)
        quads = np.arange(n - 1)[:, None] * 3 + np.array([0, 1])
        faces.append(
            (quads.reshape(-1, 1) + offset + np.array([0, 3, 1, 1, 3, 4])).reshape(
                -1, 3
            )
        )
        offset += len(v)
    return {
        "vertices_cm": np.vstack(vertices) * 100,
        "triangles": np.vstack(faces),
        "spawn": spawn,
    }
