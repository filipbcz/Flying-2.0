"""Parametric Czech rural scenery for the flight, in metres. Blender in background mode."""

import math
import random
from pathlib import Path

import bpy
from mathutils import Vector

dest = Path(__file__).resolve().parents[2] / ".forgemind-tmp/flight-kit"
dest.mkdir(exist_ok=True)
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
rng = random.Random(92031)
vertices = []
faces = []
colors = []


def face(points, c):
    i = len(vertices)
    vertices.extend(points)
    faces.append(list(range(i, i + len(points))))
    colors.extend([tuple(bytes.fromhex(c))] * len(points))


def box(x, y, z, l, w, h, c):
    a, b, d = l / 2, w / 2, h / 2
    v = [
        (x + i * a, y + j * b, z + k * d)
        for k in (-1, 1)
        for i, j in [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    ]
    for q in [
        (3, 2, 1, 0),
        (4, 5, 6, 7),
        (0, 1, 5, 4),
        (1, 2, 6, 5),
        (2, 3, 7, 6),
        (3, 0, 4, 7),
    ]:
        face([v[i] for i in q], c)


def rod(start, end, r, c, n=6, top=1):
    p, q = Vector(start), Vector(end)
    axis = (q - p).normalized()
    x = axis.orthogonal().normalized()
    y = axis.cross(x)
    ring = [
        (x * math.cos(i * math.tau / n) + y * math.sin(i * math.tau / n)) * r
        for i in range(n)
    ]
    for i, b in enumerate(ring):
        a = ring[i - 1]
        face([p + a, p + b, q + b * top, q + a * top], c)
    face([p - a for a in reversed(ring)], c)
    face([q + a * top for a in ring], c)


def export(name):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    if cards:
        uv = mesh.uv_layers.new(name="Atlas")
        for item, pt in zip(uv.data, cards):
            item.uv = pt
        cards.clear()
    col = mesh.color_attributes.new(name="Color", type="BYTE_COLOR", domain="POINT")
    for item, c in zip(col.data, colors):
        item.color_srgb = (*(n / 255 for n in c), 1.0)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.ops.export_scene.fbx(
        filepath=str(dest / (name + ".fbx")),
        use_selection=True,
        object_types={"MESH"},
        axis_forward="Y",
        axis_up="Z",
        use_space_transform=False,
        apply_unit_scale=False,
        colors_type="SRGB",
        use_mesh_modifiers=False,
        add_leaf_bones=False,
    )
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(mesh)
    vertices.clear()
    faces.clear()
    colors.clear()


bark = "66523e"
cards = []


def card(a, b, c, d, slot, top=False):
    left = slot * 0.25 + 0.001
    right = left + 0.248
    bottom = 0.001 if top else 0.251
    upper = 0.249 if top else 0.999
    face([a, b, c, d], "ffffff")
    cards.extend([(left, bottom), (right, bottom), (right, upper), (left, upper)])


for i, name in enumerate(("WoodSpruce", "WoodPine", "WoodBirch")):
    for lod in range(3):
        planes = [4, 3, 2][lod]
        radius = [2.5, 3.15, 2.77][i]
        for j in range(planes):
            angle = math.pi * j / planes
            x, y = radius * math.cos(angle), radius * math.sin(angle)
            card((-x, -y, -0.18), (x, y, -0.18), (x, y, 12), (-x, -y, 12), i)
        # Horizontal crown slices preserve the silhouette directly overhead.
        for j in range([3, 2, 1][lod]):
            z = [4.9, 8.2, 6.8][i] + (j - 0.4) * 1.46
            r = radius * (1 - j * 0.16)
            card(
                (-r, -r, z),
                (r, -r, z + 0.21),
                (r, r, z + 0.29),
                (-r, r, z - 0.18),
                i,
                True,
            )
        if lod == 0:
            # Needled branch clusters extend away from the crown planes.
            for j in range(38):
                f = j / 38
                a = j * 2.399
                z = [1.55, 6.55, 3.66][i] + f * [9.78, 4.49, 7.23][i]
                x, y = math.cos(a), math.sin(a)
                w = radius * 0.29 * (1 - f * 0.52)
                d = (
                    radius
                    * (1.0 - f * (0.81 if i == 0 else 0.52))
                    * rng.uniform(0.72, 1.04)
                )
                dz = rng.uniform(-0.51, 0.22) if i == 0 else rng.uniform(0.25, 0.79)
                card(
                    (0.08 * x - y * w, 0.08 * y + x * w, z + 0.31),
                    (0.08 * x + y * w, 0.08 * y - x * w, z - 0.31),
                    (x * d + y * 0.42, y * d - x * 0.42, z + dz - 0.16),
                    (x * d - y * 0.42, y * d + x * 0.42, z + dz + 0.16),
                    3,
                )
        export(name + (f"_L{lod}" if lod else ""))

rubber = "1c2026"
metal = "a3adb2"
glass = "334955"
for i, color in enumerate(["85322e", "d6d5ca", "385779", "5c6564"]):
    van = i == 3
    box(0, 0, 0.60, 4.35, 1.81, 0.68, color)
    box(-0.25, 0, 1.155, 3.55 if van else 2.58, 1.67, 0.59, glass)
    box(-0.25, 0, 1.47, 3.6 if van else 2.57, 1.69, 0.105, color)
    box(-0.44, 0, 1.15, 0.12, 1.71, 0.56, color)
    if van:
        box(-1.06, 0, 1.19, 2.07, 1.72, 0.69, color)
    for s in (-1, 1):
        for x in (-1.36, 1.36):
            rod((x, s * 0.72, 0.325), (x, s * 0.95, 0.325), 0.335, rubber, 10)
            rod((x, s * 0.95, 0.325), (x, s * 0.96, 0.325), 0.18, metal, 8)
        box(2.18, s * 0.63, 0.71, 0.05, 0.38, 0.16, "fff3bd")
        box(-2.18, s * 0.65, 0.75, 0.05, 0.32, 0.22, "e62210")
        box(0.74, s * 0.97, 1.01, 0.26, 0.23, 0.14, color)
    export("Car" + str(i))
box(0.2, 0, 0.87, 3.55, 1.41, 0.84, "47662d")
box(-0.59, 0, 1.92, 1.58, 1.64, 1.35, glass)
box(-0.59, 0, 2.65, 1.82, 1.83, 0.14, "7fa448")
rod((0.85, 0.54, 1.2), (0.85, 0.54, 2.51), 0.064, rubber)
for s in (-1, 1):
    for x, r in [(-1.05, 0.83), (1.36, 0.51)]:
        rod((x, s * 0.65, r), (x, s * 1.14, r), r, rubber, 12)
        rod((x, s * 1.14, r), (x, s * 1.15, r), r * 0.57, "d0a039", 9)
    box(-2.51, 0, 0.52, 0.45, 4.24, 0.34, "aa3727")
export("Tractor")
for farm in [False, True]:
    body = "ede3c6" if farm else "93613b"
    box(0, 0, 1.14, 1.64, 0.64, 0.73, body)
    box(0.89, 0, 1.45, 0.39, 0.39, 0.69, body)
    box(1.09, 0, 1.71, 0.54, 0.42, 0.41, body)
    for y in [-0.23, 0.23]:
        for x in [-0.59, 0.61]:
            rod((x, y, 0), (x, y, 0.98), 0.081, "443329", 5)
        box(1.04, y, 1.91, 0.2, 0.08, 0.23, body)
        if farm:
            box(-0.26, y, 1.26, 0.66, 0.23, 0.51, "403b36")
        else:
            rod((0.96, y, 1.86), (0.76, y * 1.46, 2.23), 0.042, bark, 4)
    export("Cow" if farm else "Deer")
for i in [-1, 1]:
    face(
        [
            (0, 0, 0),
            (0.09, 0.49 * i, 0.17),
            (-0.19, 0.74 * i, 0.09),
            (-0.12, 0.28 * i, 0.11),
        ],
        "323840",
    )
box(0, 0, 0, 0.33, 0.09, 0.09, "494a4d")
export("Bird")

for i in range(2):
    if i:
        box(0, 0, 0.72, 1, 0.68, 1.52, "446830")
    else:
        for x in [-0.48, 0, 0.48]:
            box(x, 0, 0.6, 0.032, 0.11, 1.41, bark)
        for z in [0.38, 0.91]:
            box(0, 0, z, 1, 0.066, 0.12, "938068")
    export("Hedge" if i else "Fence")
for x in [-1, 1]:
    box(x * 1.04, 0.42, 1.06, 0.08, 0.09, 2.38, metal)
    box(x * 1.04, 0, 1.06, 0.07, 1.04, 2.21, "5b7779")
box(0, 0.5, 1.06, 2.15, 0.095, 2.23, "7c9190")
box(0, 0, 2.25, 2.5, 1.53, 0.2, "853731")
box(0, 0.2, 0.53, 1.96, 0.42, 0.14, bark)
export("Shelter")
rod((0, 0, -0.3), (0, 0, 2.56), 0.052, metal)
rod((-0.045, 0, 2.25), (0.045, 0, 2.25), 0.38, "ab3025", 12)
rod((0.05, 0, 2.25), (0.06, 0, 2.25), 0.29, "ede8d5", 12)
export("Sign")
box(0, 0, 1.12, 3, 2.4, 2.6, "89705b")
box(0, 0, 2.51, 3.3, 2.75, 0.24, "584d46")
export("Shed")
box(0, 0, 1.25, 1.03, 0.82, 2.5, "985b41")
box(0, 0, 2.45, 1.15, 0.95, 0.18, "56423b")
export("Chimney")
rod((0, 0, -0.4), (0, 0, 26), 1.25, "a94a35", 12, 0.59)
for z in [19, 22, 25]:
    rod((0, 0, z), (0, 0, z + 1), 0.85, "e8e4d7", 12, 0.97)
export("Stack")
box(0, 0, 7.8, 5.3, 5.3, 16.3, "e1d2b1")
for i in [-1, 1]:
    for j in [-1, 1]:
        box(j * 0.68, i * 2.67, 13.2, 0.87, 0.1, 2.41, "44352b")
        box(i * 2.67, j * 0.68, 13.2, 0.1, 0.87, 2.41, "44352b")
box(0, 0, 16, 5.8, 5.8, 0.33, "ac9471")
rod((0, 0, 16.15), (0, 0, 18.48), 4.21, "635148", 8, 0.37)
rod((0, 0, 18.48), (0, 0, 25.9), 1.56, "384d4d", 8, 0.025)
box(0, 0, 26.64, 0.11, 0.11, 1.73, "b99442")
box(0, 0, 26.93, 0.11, 1.12, 0.11, "b99442")
export("Steeple")
for s in [-1, 1]:
    for j in [-1, 1]:
        rod((s * 2, j * 2, 0), (s * 0.9, j * 0.9, 17), 0.16, "71675a", 6)
    for z in range(0, 16, 4):
        for j in [-1, 1]:
            a, b = 2 - z * 0.065, 2 - (z + 4) * 0.065
            rod((s * a, j * a, z), (-s * b, j * b, z + 4), 0.088, bark, 4)
            rod((s * a, j * a, z), (s * b, -j * b, z + 4), 0.088, bark, 4)
rod((0, 0, 17), (0, 0, 20), 0.37, metal, 4, 0.4)
for z in [13, 17]:
    box(0, 0, z, 0.35, 8.48, 0.35, "555154")
export("Pylon")
rod((0, 0, -0.55), (0, 0, 8.3), 0.15, "837869", 7, 0.68)
box(0, 0, 8, 0.18, 2.48, 0.18, "474b46")
export("Pole")
# Unit span has a parabolic sag. Runtime transforms fit the end points.
for i in range(6):
    a, b = i / 6, (i + 1) / 6
    # Keep wire width independent from the span length.
    za, zb = -4 * a * (1 - a), -4 * b * (1 - b)
    face([(a, -0.022, za), (a, 0.022, za), (b, 0.022, zb), (b, -0.022, zb)], "343837")
    face(
        [
            (a, 0, za - 0.013),
            (a, 0, za + 0.013),
            (b, 0, zb + 0.013),
            (b, 0, zb - 0.013),
        ],
        "343837",
    )
export("Cable")
box(0, 0, 0, 1, 0.15, 0.018, "ded5ab")
export("Stripe")
for i in [-1, 0, 1]:
    box(i * 1.1, 0, 0.03, 0.91, 4.35, 0.24, "684632")
    for j in [-1, 1]:
        box(
            i * 1.1 + j * 0.21,
            0,
            0.23,
            0.29,
            4.04,
            0.25,
            ["4d6b2b", "7f8637", "45602a"][i + 1],
        )
export("Garden")
for i in [-1, 1]:
    for j in [-1, 1]:
        rod((i * 3, j * 3, -0.6), (i * 1.9, j * 1.9, 22), 0.25, bark)
        for z in range(0, 20, 4):
            a = 3.0 - z * 0.05
            b = a - 0.2
            rod((i * a, j * a, z), (-i * b, j * b, z + 4), 0.12, "755843", 4)
            rod((i * a, j * a, z), (i * b, -j * b, z + 4), 0.12, "755843", 4)
    for z in [19.25, 20.0]:
        box(i * 3.1, 0, z, 0.11, 6.2, 0.12, metal)
        box(0, i * 3.1, z, 6.2, 0.11, 0.12, metal)
for z in [4, 8, 12, 16, 19]:
    box(0, 0, z, 6.39, 6.39, 0.24, bark)
rod((0, 0, 22), (0, 0, 24), 4.6, "533f37", 8, 0.02)
export("Lookout")
print("COUNTRY_EXPORT_OK")
