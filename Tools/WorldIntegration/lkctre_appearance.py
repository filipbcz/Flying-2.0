"""Offline close-range surface and foliage treatment for the LKCTRE pilot."""
import hashlib
import json
import shutil

import numpy as np
import rasterio
from rasterio.features import rasterize
from lkctre_crop_meshes import CROP_SWATCHES, swatch_origin

SOURCE_TEXTURES = ('turf-color.jpg', 'turf-normal.jpg', 'turf-roughness.jpg', 'bark.jpg')
CROP_CARD_SLOTS = dict(maize=(256, 256), rapeseed=(384, 256), wheat=(256, 384))


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_texture(path, pixels):
    with rasterio.open(path, 'w', driver='PNG', width=pixels.shape[2], height=pixels.shape[1],
                       count=pixels.shape[0], dtype='uint8') as target:
        target.write(pixels)


def prepare_appearance(inputs, output, color, mask, plant_crops=False, spatial_crops=False, canopy=None):
    source_dir = inputs / 'appearance'
    manifest = json.loads((source_dir / 'appearance.json').read_text(encoding='utf-8'))
    if set(manifest) != set(SOURCE_TEXTURES):
        raise ValueError('Incomplete LKCTRE appearance inputs')
    destination = output / 'appearance'
    destination.mkdir(exist_ok=True)
    for name in SOURCE_TEXTURES:
        source = source_dir / name
        if sha256(source) != manifest[name]['sha256']:
            raise ValueError(f'Appearance checksum mismatch: {name}')
        with rasterio.open(source) as image:
            if image.shape != (1024, 1024) or image.count not in (1, 3):
                raise ValueError(f'Unexpected appearance texture size: {name}')
        if source.resolve() != (destination / name).resolve():
            shutil.copyfile(source, destination / name)
    write_texture(destination / 'land-cover.png', color)
    write_texture(destination / 'turf-mask.png', mask)
    generated = ['turf-mask.png', 'land-cover.png']
    if canopy is not None:
        cover, normal = canopy
        write_texture(destination / 'canopy-cover.png', cover)
        write_texture(destination / 'canopy-normal.png', normal)
        generated.extend(('canopy-cover.png', 'canopy-normal.png'))
    with rasterio.open(destination / 'bark.jpg') as image:
        bark = image.read(out_shape=(3, 256, 256), resampling=rasterio.enums.Resampling.average)
    write_texture(output / 'T_LKCTRE_Foliage.png', foliage_atlas(bark, plant_crops, spatial_crops))
    return ({f'appearance/{name}': manifest[name] for name in SOURCE_TEXTURES}
            | {f'appearance/{name}': {'sha256': sha256(destination / name)} for name in generated})


def foliage_atlas(bark, plant_crops=False, spatial_crops=False):
    """Opaque bark and blade gradients plus a cutout atlas of individual leaves."""
    image = np.full((4, 512, 512), 255, dtype='uint8')
    image[:3, :256, :256] = bark
    rng = np.random.default_rng(288)
    y, x = np.indices((256, 256))
    image[:3, :256, 256:] = np.array([63, 83, 37])[:, None, None]
    image[3, :256, 256:] = 0
    for _ in range(135):
        angle = rng.uniform(0, 2 * np.pi)
        radius = rng.uniform(0, 103)
        cx, cy = 128 + radius * np.array([np.cos(angle), .92*np.sin(angle)])
        theta = angle + rng.uniform(-.9, .9)
        u = (x-cx)*np.cos(theta) + (y-cy)*np.sin(theta)
        v = (y-cy)*np.cos(theta) - (x-cx)*np.sin(theta)
        length, width = rng.uniform(6, 18), rng.uniform(3, 7)
        leaf = np.abs(u / length)**1.35 + (v / width)**2 < 1
        color = rng.uniform(.72, 1.4) * np.array([84., 111., 43.])
        shade = 1 + .14 * u[leaf] / length - .085 * (v[leaf] > 0) + .09 * (np.abs(v[leaf]) < .65)
        image[:3, :256, 256:][:, leaf] = np.clip(color[:, None] * shade, 0, 255)
        image[3, :256, 256:][leaf] = 255
    for index, (root, tip) in enumerate([
        ([31, 51, 15], [121, 142, 59]), ([38, 55, 17], [153, 158, 74]),
        ([43, 53, 24], [149, 138, 73]), ([62, 64, 29], [176, 154, 89])
    ]):
        t = 1 - y[:, :64] / 255.
        variation = np.sin(x[:, :64] * 1.87 + y[:, :64] * .10) * .022
        values = np.asarray(root)[:, None, None] + np.subtract(tip, root)[:, None, None] * (t + variation)[None]
        image[:3, 256:, index*64:(index+1)*64] = np.clip(values, 0, 255)
    for channel, base in enumerate((62, 82, 31)):
        image[channel, 256:, 256:] = np.clip(base + 22 * (1-y/255) +
            8 * np.sin(.18*x) * np.cos(.08*y) + 6 * np.sin(.37*y + .06*x), 0, 255)
    if plant_crops:
        for species, (left, top) in CROP_CARD_SLOTS.items():
            image[:, top:top+128, left:left+128] = crop_card(species)
    if spatial_crops:
        for index, value in enumerate(CROP_SWATCHES.values()):
            x, y = swatch_origin(index)
            image[:, y:y+32, x:x+32] = np.asarray((*value, 255), dtype='uint8')[:, None, None]
    return image


def crop_card(species):
    """Draw two or more stems into one padded, transparent canopy card."""
    shapes = []
    palette = [(0, 0, 0, 0)]

    def polygon(points, color):
        palette.append((*color, 255))
        shapes.append((dict(type='Polygon', coordinates=[[tuple(point) for point in points] + [tuple(points[0])]]),
                       len(palette) - 1))

    def stem(root, tip, width, color):
        a, b = np.asarray(root), np.asarray(tip)
        edge = b - a
        normal = np.array([-edge[1], edge[0]]) * (width / np.linalg.norm(edge))
        polygon((a-normal, b-.37*normal, b+.37*normal, a+normal), color)

    def bud(center, rx, ry, color):
        angles = np.arange(8) * (np.pi / 4)
        polygon(np.asarray(center) + np.column_stack((rx*np.cos(angles), ry*np.sin(angles))), color)

    rng = np.random.default_rng(349)
    if species == 'maize':
        for x, top, bend in [(34, 45, -5), (54, 28, 4), (77, 19, 7), (96, 42, -4)]:
            stem((x, 121), (x+bend, top), 2.8, (54, 91, 39))
            for index, direction in enumerate((-1, 1, -1, 1)):
                y = 104-index*17
                span = 23 if index > 1 else 28
                end = x + direction*span
                polygon(((x, y+5), (x+direction*8, y-10), (x+direction*18, y-16), (end, y-8),
                         (end-direction*8, y-10), (x+direction*9, y-1), (x+1, y+7)),
                        (67+index*5, 107+index*5, 47+index*4))
                stem((x, y+3), (x+direction*19, y-11), .75, (112, 137, 64))
    elif species == 'rapeseed':
        for x, top in [(23, 50), (36, 41), (49, 35), (62, 27), (77, 42), (90, 33), (105, 50)]:
            stem((x-3, 121), (x, top), 1.8, (71, 105, 40))
            for direction in (-1, 1):
                branch = (x+direction*11, top+8)
                stem((x, top+37), branch, 1.3, (85, 114, 44))
                stem((x, top+59), (x+direction*14, top+46), 3., (71, 101, 43))
                for step in range(6):
                    offset = rng.uniform(-5, 5, 2)
                    shade = int(rng.integers(-17, 15))
                    bud(np.asarray(branch) + offset - [0, step*.8], 2.9, 2.5,
                        (202+shade, 171+shade, 51+shade))
            bud((x, top), 4, 5, (210, 183, 62))
    else:
        for x, top, lean in [(20, 47, -6), (29, 27, -2), (37, 45, 3), (46, 34, 2), (54, 46, -4),
                              (62, 29, 6), (68, 51, -4), (79, 34, -2), (90, 28, 4), (102, 43, 4)]:
            stem((x, 122), (x+lean, top), 1.35, (103, 125, 64))
            stem((x, 104), (x+14, 81), 1.8, (107, 133, 67))
            stem((x, 90), (x-10, 70), 1.45, (126, 141, 72))
            for tier in range(5):
                y = top + tier*3.1
                bud((x+lean + (1.45 if tier % 2 else -1.45), y), 2.6, 3.8, (163, 165, 90))
            stem((x+lean, top+4), (x+lean+2, top-6), .55, (173, 174, 108))
    index = rasterize(shapes, out_shape=(128, 128), dtype='uint8')
    return np.moveaxis(np.asarray(palette, dtype='uint8')[index], -1, 0)


def tree_geometry(add, parts):
    rng = np.random.default_rng(149)

    def branch(a, b, wide, narrow):
        axis = b-a
        u = np.cross(axis, [0, 1, 0])
        u /= np.linalg.norm(u)
        v = np.cross(axis/np.linalg.norm(axis), u)
        for k in range(7):
            angles = np.arange(k, k+2) * (2*np.pi/7)
            p, q = np.cos(angles)[:, None]*u + np.sin(angles)[:, None]*v
            add(parts, [a+wide*p, a+wide*q, b+narrow*q, b+narrow*p],
                [(0, 1, 2), (0, 2, 3)], 0, 0)

    root = np.array([0., 0., 0.])
    middle = np.array([14., -11., 404.])
    peak = np.array([48., -20., 1000.])
    branch(root, middle, 23, 15)
    branch(middle, peak, 15, 2)
    for index in range(14):
        angle = index * 2.399963 + rng.uniform(-.26, .26)
        outward = np.array([np.cos(angle), np.sin(angle), 0.])
        side = np.array([-np.sin(angle), np.cos(angle), 0.])
        altitude = 450 + index*38
        reach = rng.uniform(140, 310) * (1 - .38*index/14)
        fork = np.array([12., -8., altitude-150]) + outward * reach * .51
        tip = np.array([12., -8., altitude]) + outward * reach
        branch(np.array([12., -8., altitude - 243]), fork, 9.5, 5)
        branch(fork, tip, 5, 1.4)
        for center in (tip, tip + side*rng.uniform(-85, 85) + [0, 0, 72], (tip+fork)*.5 + [0, 0, 80]):
            size = rng.uniform(91, 147)
            for rotation in (angle, angle + np.pi/2, angle + .61):
                u = size * np.array([np.cos(rotation), np.sin(rotation), 0.])
                v = size * np.array([-.27*np.sin(rotation), .27*np.cos(rotation), .93])
                start = len(parts[0])
                parts[0].extend((center-u-v, center+u-v, center+u+v, center-u+v))
                flip = rng.random() < .5
                left, right = (.991, .509) if flip else (.509, .991)
                parts[1].extend(((left, .509), (right, .509), (right, .991), (left, .991)))
                parts[2].extend(((start, start+1, start+2), (start, start+2, start+3)))
    return parts


def grass_geometry():
    vertices, uv, faces = [], [], []
    rng = np.random.default_rng(172)
    for index in range(21):
        angle = rng.uniform(0, 2*np.pi)
        outward = np.array([np.cos(angle), np.sin(angle), 0.])
        side = np.array([-outward[1], outward[0], 0.])
        root = np.array([*rng.uniform(-28, 28, size=2), -.6])
        height = rng.uniform(11, 33) if index < 17 else rng.uniform(31, 45)
        curve = rng.uniform(.22, .74) * height
        wide = rng.uniform(.52, 1.38)
        band = int(rng.choice(4, p=[.32, .36, .23, .09])) if index < 17 else 3
        base = len(vertices)
        for t in (0., .38, .73):
            point = root + outward * (curve * t ** 1.7) + [0, 0, height*t]
            width = wide*(1 - .82*t)
            vertices.extend((point - side*width, point+side*width))
            uv.extend(((band/8+.025, .02+.454*t), (band/8+.096, .02+.454*t)))
        vertices.append(root + outward*curve + [0, 0, height*.91])
        uv.append((band/8+.061, .479))
        faces.extend(tuple(base+i for i in t) for t in
                     ((0, 1, 2), (1, 3, 2), (2, 3, 4), (3, 5, 4), (4, 5, 6)))
    return vertices, uv, faces
