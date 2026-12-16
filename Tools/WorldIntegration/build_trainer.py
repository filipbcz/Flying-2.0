"""Blender conversion of jamesaarestad's CC BY 4.0 Skyhawk for the local trainer.
See SKYHAWK.md for attribution, modifications and the pinned public source.
"""

import hashlib
import itertools
import json
import xml.etree.ElementTree as ET
from pathlib import Path

import bpy
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
src = ROOT / ".forgemind-tmp/airframe/71b2f71ddeec483aaace932fa227d58a.glb"
if (
    hashlib.sha256(src.read_bytes()).hexdigest()
    != "ca9a530d7b38c1ccf8434dacbf7cb952b1fe727beda39fd5eafbe3773acb49e6"
):
    raise ValueError("Unexpected Skyhawk source")
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=str(src))
objects = [o for o in bpy.context.scene.objects if o.type == "MESH"]
if len(objects) != 85 or not objects[48].name.startswith("cockpit_tex"):
    raise ValueError("Unexpected GLB node order")
aircraft = json.loads(
    (ROOT / "core_sim/aircraft/flying_trainer_one/aircraft-config.json").read_text()
)
geometry = next(
    v for v in aircraft.values() if isinstance(v, dict) and "wingspanM" in v
)
xml = ET.parse(
    ROOT / "core_sim/jsbsim/aircraft/flying_trainer_one/flying_trainer_one.xml"
)
contacts = np.array(
    [
        [float(c.findtext("location/" + a)) for a in "xyz"]
        for c in xml.findall("ground_reactions/contact")
    ]
) * [-2.54, 2.54, 2.54]
scale = np.array(
    [
        geometry["fuselageLengthM"]["value"] * 100 / 819.3205,
        geometry["wingspanM"]["value"] * 100 / 1116.6272,
        1.0,
    ]
)
offset = np.array([-68.0, 0.0, -99.85])


def body(p):
    return np.asarray(p) * scale + offset


parts = [[] for _ in range(90)]
pivots = np.zeros((len(parts), 3))
axes = np.tile([0.0, 1.0, 0.0], (len(parts), 1))


def hinge(k, a, b):
    pivots[k] = body(a)
    direction = body(b) - body(a)
    if direction[1] < 0:
        direction = -direction
    axes[k] = direction / np.linalg.norm(direction)


for i, s in enumerate((-1, 1)):
    hinge(10 + i, (19, 56 * s, 184), (20, 257 * s, 190))
    hinge(12 + i, (-18, 257 * s, 190), (19, 539 * s, 203))
    hinge(14 + i, (-399, 0, 111), (-399, 175 * s, 111))
    pivots[19 + i] = body((125, (-24 if s < 0 else 26), 127))
hinge(16, (-394, 0, 121), (-465, 0, 236))
pivots[2] = body((283, 0, 134.98))
palette = {
    "interior": "72665a",
    "plasticblack": "242625",
    "chrome": "919698",
    "chrome_0": "adb0af",
    "glass_clear": "d3e2e8",
    "metal_def": "838789",
    "glassred": "e31b10",
    "paintwhite": "e8e7de",
    "black": "16181b",
    "tire": "191c21",
    "material": "d93617",
}


def color(hexcode):
    # Linear base colour plus a per-surface finish carried in vertex alpha.
    rgb = (np.array(list(bytes.fromhex(hexcode))) / 255.0) ** 2.2
    if hexcode in (
        "919698",
        "adb0af",
        "838789",
        "979995",
        "858b8e",
        "9fa7a7",
        "51565c",
        "858987",
    ):
        finish = 0.98
    elif hexcode in ("242625", "16181b", "191c21", "72665a", "1c2023", "171a1d"):
        finish = 0.84
    elif hexcode in ("b2231c", "32629e", "b32120", "ca6031", "0d1218"):
        finish = 0.39
    else:
        finish = 0.68
    return np.r_[rgb, finish]


def append(part, p, n, uv, rgb, faces):
    # Project grain and raindrops in local centimetres, preserving the enamel and screen UVs.
    if part not in range(10, 19):
        uv = np.column_stack((p[:, 1] + 0.62 * p[:, 0], p[:, 2] - 0.26 * p[:, 0]))
    parts[part].append(
        (
            np.column_stack(
                (p - pivots[part], n, np.broadcast_to(rgb, (len(p), 4)), uv)
            ),
            faces,
        )
    )


def source_mesh(i):
    o = objects[i]
    m = o.data
    m.calc_loop_triangles()
    indices = np.empty(len(m.loop_triangles) * 3, "i4")
    m.loop_triangles.foreach_get("loops", indices)
    faces = indices.reshape(-1, 3)
    v = np.empty(len(m.vertices) * 3, "f4")
    m.vertices.foreach_get("co", v)
    corners = np.empty(len(m.loops), "i4")
    m.loops.foreach_get("vertex_index", corners)
    world = np.asarray(o.matrix_world)
    raw = (
        v.reshape(-1, 3)[corners] @ world[:3, :3].T + world[:3, 3] - [0, 6.154, 0]
    ) * [-0.1, 0.1, 0.1]
    p = body(raw)
    n = np.empty(len(m.loops) * 3, "f4")
    m.corner_normals.foreach_get("vector", n)
    normal = n.reshape(-1, 3) @ np.linalg.inv(world[:3, :3]) * [-1, 1, 1] / scale
    normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-8)
    if np.linalg.det(world[:3, :3]) < 0:
        faces = faces[:, ::-1]
    uv = np.zeros((len(p), 2), "f4")
    if m.uv_layers.active:
        m.uv_layers.active.data.foreach_get("uv", uv.ravel())
        uv[:, 1] = 1 - uv[:, 1]
    name = m.materials[0].name
    part = {
        25: 2,
        26: 16,
        28: 16,
        29: 16,
        31: 11,
        32: 10,
        33: 13,
        34: 12,
        51: 1,
        60: 16,
    }.get(i, 17 if name == "tex_body" else 0)
    # Anchor the actual tyre contact patches, retaining the fairings and strut roots.
    if i in (38, 39, 59, 62, 65, 66, 67, 73, 74, 75):
        gear = 0 if i in (38, 59, 62, 65, 73) else np.where(raw[:, 1] < 0, 1, 2)
        original = body(
            [[211.216, 0, 5.1927], [46.269, -119.48, 8.4066], [46.269, 119.48, 8.4066]]
        )
        weight = np.clip((raw[:, 2] - 46.0) / 25.0, 0, 1)
        p += (contacts - original)[gear] * (1 - weight[:, None])
        part = 3 if i in (38, 59, 62, 65, 73) else 4
    rgb = color(palette.get(name, "e5e5e1"))
    if i == 53:
        rgb = color("503831")
    if i in (30, 39, 70):
        # Split the two yokes, main legs and elevator halves along their symmetry plane.
        left = {30: 14, 39: 4, 70: 19}[i]
        sign = p[faces, 1].mean(axis=1) > 0
        for side in range(2):
            subset = faces[sign == side]
            if not len(subset):
                continue
            ids, inv = np.unique(subset.flatten(), return_inverse=True)
            append(left + side, p[ids], normal[ids], uv[ids], rgb, inv.reshape(-1, 3))
        return
    if i in (67, 75):
        part = 5
    append(part, p, normal, uv, rgb, faces)


# Exclude the survey camera, its mount and the photo of a static instrument panel.
for index in range(24, 76):
    if index not in (42, 48):
        source_mesh(index)


# Flight deck. Local face coordinates are horizontal, vertical and distance toward pilot.
def panel(y, z, d):
    return body((126.0 + (z - 134.0) * 0.23 - d, y, z))


def quad(corners, shade, part=0, tex=None):
    p = np.array([panel(*point) for point in corners])
    n = np.cross(p[2] - p[0], p[1] - p[0])
    n /= np.linalg.norm(n)
    append(
        part,
        p,
        np.tile(n, (4, 1)),
        np.asarray(tex if tex is not None else [[0.0, 0.0]] * 4),
        color(shade),
        np.array([[0, 1, 2], [0, 2, 3]]),
    )


def face(edge, d, shade, part):
    p = np.asarray([panel(*point, d) for point in edge])
    append(
        part,
        p,
        np.tile([-0.975, 0, 0.224], (len(p), 1)),
        np.zeros((len(p), 2)),
        color(shade),
        np.array([[0, k, k + 1] for k in range(1, len(p) - 1)]),
    )


def loft(outer, inner, back, front, shade, part):
    for i, a in enumerate(outer):
        j = (i + 1) % len(outer)
        quad(
            [(*a, back), (*outer[j], back), (*inner[j], front), (*inner[i], front)],
            shade,
            part,
        )


def block(y, z, w, h, d, shade, part=0):
    # Gently rounded corners and a small bright chamfer on forward edges.
    radius = min(w * 0.2, h * 0.2, 0.36)
    bevel = min(0.09, radius * 0.48)

    def perimeter(inset):
        edge = []
        for i, (dx, dy) in enumerate([(1, 1), (-1, 1), (-1, -1), (1, -1)]):
            for a in np.linspace(i * np.pi / 2, (i + 1) * np.pi / 2, 4):
                edge.append(
                    (
                        y + dx * (w * 0.5 - radius) + (radius - inset) * np.cos(a),
                        z + dy * (h * 0.5 - radius) + (radius - inset) * np.sin(a),
                    )
                )
        return edge

    outer, inner = perimeter(0), perimeter(bevel)
    loft(outer, outer, max(-0.7, d - 1.2) if w < 30 else -0.7, d - bevel, shade, part)
    loft(outer, inner, d - bevel, d, shade, part)
    face(inner, d, shade, part)


def knob(y, z, d, r, shade, part=0, sides=32):
    grip = shade in ("171a1d", "1c2023", "262c32", "b2231c", "32629e")
    if grip:
        sides = 56
    angle = np.arange(sides) * np.pi * 2 / sides
    bevel = min(0.09, r * 0.19)

    def rim(radius):
        return list(zip(y + radius * np.cos(angle), z + radius * np.sin(angle)))

    base = rim(r - np.arange(sides) % 2 * 0.07 if grip else r)
    top = rim(r - bevel)
    loft(
        base,
        base,
        max(0.0, d - 1.54) if part in (19, 20) or grip else 0.0,
        d - bevel,
        shade,
        part,
    )
    loft(base, top, d - bevel, d, shade, part)
    face(top, d, shade, part)


# Interactive parts use the pivot as both the animation centre and the mouse
# target. The index ranges match TrainerPanel.h. All distances are in cm.
def control(index, y, z, d):
    pivots[index] = panel(y, z, d)
    axes[index] = [0.975, 0.0, -0.224]
    return index


block(0, 134.5, 85, 32, 0, "484b4b")
block(0, 115.5, 78, 6, 2.0, "282b30")
for s in (-1, 1):
    y = 17 * s
    block(y, 142.1, 32.2, 20.2, 0.72, "232727")
    block(y, 142.1, 25.9, 17.4, 0.85, "505452")
    u = 0.5 if s > 0 else 0
    quad(
        [
            (y - 12.65, 133.7, 0.98),
            (y + 12.65, 133.7, 0.98),
            (y + 12.65, 150.5, 0.98),
            (y - 12.65, 150.5, 0.98),
        ],
        "ffffff",
        18,
        [(u, 1), (u + 0.5, 1), (u + 0.5, 0), (u, 0)],
    )
    bezel = 48 if s < 0 else 68
    for side, col in enumerate([-14.45, 14.45]):
        for row, z in enumerate([134.5, 149.5]):
            part = control(bezel + side * 2 + row, y + col, z, 2.13)
            knob(y + col, z, 1.3, 1.19, "51565c")
            knob(y + col, z, 2.1, 0.91, "171a1d", part)
            block(y + col, z + 0.52, 0.16, 0.46, 2.15, "eae2d4", part)
        for row, z in enumerate([137.4, 139.6, 141.8, 144.0, 146.2]):
            block(
                y + col,
                z,
                1.65,
                1.37,
                1.1,
                "33383a",
                control(bezel + 4 + 5 * side + row, y + col, z, 1.1),
            )

    for k in range(6):
        x = y - 10.5 + 4.2 * k
        block(
            x,
            132.82,
            3.8,
            1.16,
            1.15,
            "34393a",
            control(bezel + 14 + k, x, 132.82, 1.15),
        )
    for yy in [34.5, 41]:
        for zz in [123, 133, 145]:
            knob(yy * s, zz, 0.42, 0.33, "979995", sides=10)
            block(yy * s, zz, 0.46, 0.085, 0.44, "1c2022")

    # Separate instrument mounting rails, vent bezels and louvred outlets.
    x = 37.75 * s
    block(x, 137.4, 8.35, 24.3, 0.14, "45494a")
    for d, r, c in [
        (0.46, 2.77, "22282b"),
        (0.56, 2.48, "9fa7a7"),
        (0.62, 2.27, "101417"),
    ]:
        knob(x, 128.85, d, r, c)
    for k in range(-2, 3):
        block(
            x,
            128.85 + k * 0.75,
            2 * np.sqrt(2.07**2 - (k * 0.75) ** 2),
            0.24,
            0.98,
            "434746",
        )
    block(x, 128.85, 0.29, 3.98, 1.08, "434746")
    for yy in (y - 15.56, y + 15.56):
        for zz in (133.05, 151.26):
            knob(yy, zz, 0.82, 0.22, "858b8e", sides=12)
            block(yy, zz, 0.30, 0.055, 0.86, "17191e")
            block(yy, zz, 0.055, 0.30, 0.86, "17191e")
    for yy in (y - 9, y + 9):
        block(yy, 151.35, 5.3, 0.43, 0.76, "090c11")
        for kk in range(10):
            block(yy - 2.25 + 0.5 * kk, 151.35, 0.09, 0.43, 0.78, "3a3f40")

# Placard, warning stripe, lower-panel circuit breaker rail and yoke sockets.
block(37.75, 141.0, 6.72, 5.2, 0.23, "181d20")
block(37.75, 139.04, 5.7, 0.1, 0.255, "d4ab59")
block(37.75, 135.37, 5.7, 1.16, 0.22, "b97c22")
block(27.5, 116.95, 16.9, 3.36, 2.13, "23292b")
for y in (-24, 26):
    for d, r, c in [
        (0.67, 3.3, "14191c"),
        (0.8, 2.95, "838789"),
        (1.0, 2.78, "232528"),
    ]:
        knob(y, 127, d, r, c)

# Standby instrument bezels, actual animated needles and fasteners.
for i, y in enumerate((-13.5, -4.5, 4.5, 13.5)):
    z = 126.45
    for d, r, c in [
        (0.6, 4.37, "16191c"),
        (0.83, 4.08, "858b8e"),
        (0.98, 3.83, "0d1218"),
    ]:
        knob(y, z, d, r, c, sides=36)
    # The scale matches the actual needle rotation at each minor division.
    for j in range(-10, 11) if i == 2 else range((29, 36, 0, 31)[i]):
        phi = np.radians(j * (11.75, 10, 14, 10.5)[i])
        major = j % (4, 3, 5, 5)[i] == 0

        def mark(t, r, y=y, z=z, phi=phi):
            return (
                y + r * np.sin(phi) + t * np.cos(phi),
                z + r * np.cos(phi) - t * np.sin(phi),
                1.04,
            )

        m = 0.093 if major else 0.046
        low = 2.83 if major else 3.2
        quad([mark(-m, low), mark(m, low), mark(m, 3.52), mark(-m, 3.52)], "d6e5ec")
    if i in (0, 3):
        for a, b, shade in (
            [(94, 259, "3abc86"), (259, 317, "e0ac49"), (317, 321, "dc3924")]
            if i == 0
            else [(189, 268, "3abc86"), (281, 285, "e94b39")]
        ):

            def arc(deg, r, y=y, z=z):
                return (
                    y + r * np.sin(np.radians(deg)),
                    z + r * np.cos(np.radians(deg)),
                    1.035,
                )

            for angle in range(a, b, 2):
                quad(
                    [
                        arc(angle, 3.54),
                        arc(angle + 2, 3.54),
                        arc(angle + 2, 3.74),
                        arc(angle, 3.74),
                    ],
                    shade,
                )
    pivots[6 + i] = panel(y, z, 1.13)
    axes[6 + i] = np.array([0.975, 0, -0.224])
    quad(
        [
            (y - 0.13, z - 0.78, 1.15),
            (y + 0.13, z - 0.78, 1.15),
            (y + 0.055, z + 3.33, 1.15),
            (y - 0.055, z + 3.33, 1.15),
        ],
        "f6ecda",
        6 + i,
    )
    knob(y, z, 1.25, 0.31, "ca6031", 6 + i)
# Battery-fed exterior switches fill the space between trim and the breaker row.
for i, y in enumerate((13.5, 16.75)):
    block(y, 116.8, 2.7, 2.72, 2.26, "0c1016")
    part = control(88 + i, y, 116.75, 2.63)
    block(y, 116.75, 2.23, 1.98, 2.84, "314550", part)
    block(y, 117.33, 1.32, 0.32, 2.90, "e5eeea", part)
for i in range(12):
    y = -37 + i * 1.94
    block(y, 116.8, 1.61, 2.55, 2.31, "101519")
    part = control(24 + i, y, 116.75, 2.63)
    block(y, 116.75, 1.32, 1.94, 2.84, "b32120" if i < 2 else "363c42", part)
    block(y, 117.33, 0.79, 0.32, 2.90, "eeeeee", part)
for j in range(2):
    for k in range(3):
        y, z = -39.5 + j * 3.1, 134 + 4 * k
        knob(y, z, 0.48, 1.32, "585b60")
        part = control(36 + 2 * (2 - k) + j, y, z, 1.70)
        knob(y, z, 1.68, 0.94, "1c2023", part)
        block(y, z + 0.48, 0.19, 0.59, 1.75, "d9d8c9", part)
for i in range(6):
    knob(21 + 2.6 * i, 117.0, 2.53, 0.84, "161c1f")
    knob(
        21 + 2.6 * i,
        117.0,
        2.77,
        0.49,
        "858987",
        control(42 + i, 21 + 2.6 * i, 117.0, 2.77),
    )
for y, c, k in [(-6, "262c32", 21), (2, "b2231c", 22), (9, "32629e", 23)]:
    control(k, y, 116.6, 7.78)
    knob(y, 116.6, 2.26, 2.11, "858b8e")
    knob(y, 116.6, 6.7, 0.78, "838789", k)
    knob(y, 116.6, 7.6, 1.9, c, k)
    knob(y, 116.6, 7.7, 1.36, c, k)
    block(y, 116.6, 1.4, 0.21, 7.78, "eeeeee", k)


# The centre pad, brushed trim and emblem rotate and translate with each yoke.
for part, y in [(19, -24.3), (20, 26.3)]:
    knob(y, 127.6, 12.99, 2.77, "191c21", part)
    knob(y, 127.6, 13.07, 2.39, "858b8e", part)
    knob(y, 127.6, 13.19, 2.24, "22282b", part)
    for sign in (-1, 1):
        quad(
            [
                (y + sign * 0.09, 126.85, 13.24),
                (y + sign * 1.77, 128.36, 13.24),
                (y + sign * 1.62, 128.59, 13.24),
                (y + sign * 0.09, 127.68, 13.24),
            ],
            "c2c8ca",
            part,
        )
        for k in range(2):
            block(
                y + sign * (1.1 - 0.21 * k),
                127.58 - 0.37 * k,
                1.14 - 0.2 * k,
                0.14,
                13.26,
                "838789",
                part,
            )
    block(y, 127.42, 0.23, 1.95, 13.29, "cb7331", part)


# A rolled leather edge follows the upper skin of the existing front seat pans.
# Dimensions below are already in the trainer's local cm frame.
def cushion(y):
    theta = np.arange(128) * 2 * np.pi / 128.0
    dx = np.sign(np.cos(theta)) * np.abs(np.cos(theta)) ** 0.45
    dy = np.sign(np.sin(theta)) * np.abs(np.sin(theta)) ** 0.45
    profile = [
        (1.0, 1.4, "392b26"),
        (1.0, 5.8, "49342b"),
        (0.99, 7.3, "513a31"),
        (0.974, 7.88, "453028"),
        (0.98, 8.05, "755448"),
        (0.977, 8.24, "76594c"),
        (0.964, 8.32, "50382c"),
        (0.942, 8.72, "584033"),
        (0.88, 9.34, "5f473a"),
        (0.78, 9.25, "503c31"),
        (0.75, 8.97, "382921"),
        (0.735, 8.99, "453529"),
        (0.69, 9.22, "5c4539"),
        (0.49, 9.36, "604a3d"),
        (0.23, 9.43, "604a3d"),
        (0.0, 9.45, "604a3d"),
    ]
    rings = [
        np.column_stack((16 + 23.65 * r * dx, y + 21.64 * r * dy, np.full_like(dx, h)))
        for r, h, _ in profile
    ]
    n = len(theta)
    i = np.arange(n)
    j = (i + 1) % n
    for k, (a, b) in enumerate(itertools.pairwise(rings)):
        # Duplicate the edge for the separate piping and upholstery finishes.
        vertices = np.vstack((a, b))
        tangent = np.roll(a, -1, axis=0) - np.roll(a, 1, axis=0)
        normal = np.cross(tangent, b - a)
        normal /= np.maximum(1e-8, np.linalg.norm(normal, axis=1, keepdims=True))
        triangles = np.column_stack((i, i + n, j))
        if k + 2 < len(rings):
            triangles = np.vstack((triangles, np.column_stack((j, i + n, j + n))))
        append(
            0,
            vertices,
            np.tile(normal, (2, 1)),
            np.zeros((2 * n, 2)),
            color(profile[k][2]),
            triangles,
        )
    # Short stitches are interpolated on the same pair of rings as the leather.
    for k in range(n):
        j = (k + 1) % n
        center = 0.5 * (rings[8][k] + rings[9][k])
        end = 0.5 * (rings[8][j] + rings[9][j])
        count = max(1, int(np.linalg.norm(end - center) / 0.7))
        for t in range(count):
            start = center + (end - center) * (t + 0.13) / count
            stop = center + (end - center) * (t + 0.77) / count
            width = 0.024 * (rings[8][k] - rings[9][k])
            p = np.array([start - width, stop - width, stop + width, start + width])
            p[:, 2] += 0.034
            append(
                0,
                p,
                np.tile([0.0, 0.0, 1.0], (4, 1)),
                np.zeros((4, 2)),
                color("a78a6d"),
                np.array([[0, 1, 2], [0, 2, 3]]),
            )


for seat_y in (-25.45, 25.45):
    cushion(seat_y)

# Pivot arms and a heel rail at the base of each footwell.
for station in (-22, 22):
    block(station, 77.0, 30.0, 7.6, 2.4, "242625")
    block(station, 79.0, 29.9, 1.3, 2.84, "838789")
    for x in (-7.9, 7.9):
        block(station + x, 85.0, 3.1, 14.4, 1.6, "41474b")
        knob(station + x, 80.0, 3.0, 1.62, "181d20")
        knob(station + x, 80.0, 3.28, 0.92, "858b8e")
        block(station + x, 80.0, 1.1, 0.18, 3.31, "191c21")

# Recessed footwell and ribbed pedal faces below the instrument stack.
for station in (-22, 22):
    for sign in (-1, 1):
        y = station + sign * 7.9
        block(y, 94.4, 3.8, 19.7, 1.65, "383b3c")
        block(y, 97, 11.3, 14, 2.1, "171a1d")
        block(y, 97, 10.6, 13.3, 2.42, "575b5c")
        for j in range(7):
            block(y, 91.8 + j * 1.74, 9.72, 0.92, 2.73, "191c21")

out = ROOT / "unreal/Saved/LKCTREFlight"
out.mkdir(parents=True, exist_ok=True)
with (out / "trainer.tmp").open("wb") as f:
    f.write(b"SKYHAWK5")
    for index, pieces in enumerate(parts):
        total = 0
        faces = []
        for vertices, indices in pieces:
            faces.append(indices + total)
            total += len(vertices)
        v = np.vstack([q[0] for q in pieces])
        t = np.vstack(faces)
        if (
            not np.isfinite(v).all()
            or v.shape[1] != 12
            or len(v) > 300000
            or len(t) > 400000
            or t.min() < 0
            or t.max() >= len(v)
        ):
            raise ValueError(f"Bad part {index}")
        np.r_[pivots[index], axes[index]].astype("<f4").tofile(f)
        np.array([len(v), len(t)], "<i4").tofile(f)
        v.astype("<f4").tofile(f)
        t.astype("<i4").tofile(f)
        print(
            index,
            len(v),
            len(t),
            np.round(v[:, :3].min(0), 1),
            np.round(v[:, :3].max(0), 1),
        )
(out / "trainer.tmp").replace(out / "trainer.bin")
