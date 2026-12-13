"""Procedural facade and roof details for the LKCTRE building inventory."""

import numpy as np

ATLAS_EDGE = 2048
SLOT = 256
PALETTES = {
    'clay': ('tile', ((135, 64, 44), (116, 55, 39), (145, 78, 60), (104, 57, 48))),
    'slate': ('tile', ((70, 72, 72), (90, 85, 79), (82, 77, 78))),
    'membrane': ('felt', ((69, 72, 72), (104, 102, 94), (97, 91, 87))),
    'metal_roof': ('metal', ((101, 105, 107), (69, 78, 83), (118, 127, 127), (107, 67, 55))),
    'plaster': ('stucco', ((196, 191, 176), (211, 183, 133), (179, 150, 133), (159, 170, 147),
                          (188, 184, 164), (208, 204, 191), (170, 160, 146), (176, 184, 185))),
    'brick': ('brick', ((132, 71, 56), (156, 100, 74), (155, 133, 113))),
    'timber': ('wood', ((98, 76, 58), (117, 98, 77), (76, 66, 57), (138, 113, 90))),
    'panels': ('metal', ((151, 156, 151), (117, 130, 134), (161, 150, 134), (104, 121, 112))),
    'stone': ('stone', ((106, 101, 92), (131, 124, 107), (123, 122, 114))),
    'frame': ('frame', ((211, 206, 191), (119, 89, 67), (81, 87, 87), (178, 170, 152))),
    'glass': ('glass', ((102, 119, 127), (84, 100, 107), (127, 139, 138))),
    'door': ('door', ((104, 76, 52), (94, 103, 95), (126, 67, 48), (108, 108, 99))),
    'gate': ('gate', ((104, 80, 57), (130, 103, 77), (85, 74, 62))),
    'shutter': ('shutter', ((111, 121, 122), (141, 147, 145), (88, 104, 106))),
}
SWATCHES = tuple((group, pattern, color) for group, (pattern, colors) in PALETTES.items() for color in colors)
SLOTS = {group: tuple(i for i, swatch in enumerate(SWATCHES) if swatch[0] == group) for group in PALETTES}
QUAD_UV = [(0, 1), (1, 1), (1, 0), (0, 0)]


def atlas_uv(slot, xy):
    coordinates = (np.asarray(xy) * 224 + [16+(slot % 8)*SLOT, 16+(slot // 8)*SLOT]) / ATLAS_EDGE
    coordinates[:, 1] = 1 - coordinates[:, 1]
    return coordinates


def write_atlas(path):
    from lkctre_appearance import write_texture

    atlas = np.full((3, ATLAS_EDGE, ATLAS_EDGE), 120, dtype='uint8')
    rng = np.random.default_rng(945)
    y, x = np.indices((SLOT, SLOT), dtype='float32')
    for slot, (_, pattern, color) in enumerate(SWATCHES):
        grain = rng.normal(0, 1.65, x.shape)
        mottling = 2.4*np.sin(.052*x+.074*y) + 1.9*np.sin(.023*x-.047*y)
        noise = grain + mottling
        if pattern == 'tile':
            shift = 7*(y//10 % 2)
            noise += 4*np.cos((x+shift)*np.pi/8) - 13*(y % 10 < 1.3) - 6*((x+shift) % 16 < 1.3)
            noise += rng.uniform(-12, 12, (26, 18))[np.int32(y//10), np.int32((x+shift)//16)]
        if pattern in ('metal', 'shutter', 'wood', 'gate', 'door'):
            groove = x % 20 if pattern in ('wood', 'gate', 'metal') else y % 19
            noise += 5*np.sin(groove*.34) - (groove < 2)*12
        if pattern in ('brick', 'stone'):
            scale = 23 if pattern == 'brick' else 45
            seam = (y % 17 < 2) | ((x+scale*.5*(y//17 % 2)) % scale < 2)
            noise += seam*(28 if pattern == 'brick' else -16) + 6*np.cos(.27*x+.41*y)
        if pattern in ('stucco', 'wood', 'brick', 'metal'):
            noise -= np.maximum(y-172, 0)*(.07+.022*np.sin(x*.13))
        if pattern == 'felt':
            noise += 4*np.cos(x*.17) - 7*(x % 41 < 2)
        if pattern == 'glass':
            noise += .11*(131-y) + 6*np.sin((x+y)*.018)
        if pattern in ('gate', 'door'):
            noise -= ((x < 27) | (x > 229) | (y > 229) | (y < 27))*20
        surface = np.asarray(color)[:, None, None] + noise
        row, col = (slot // 8)*SLOT, (slot % 8)*SLOT
        atlas[:, row:row+SLOT, col:col+SLOT] = np.clip(surface, 0, 255).astype('uint8')
    write_texture(path, atlas)


def building_style(use, area, span, form, height):
    if use == 'individualResidence':
        return 'house', 'registered-use'
    if use in ('residential', 'collectiveResidence', 'publicServices', 'trade'):
        return 'civic', 'registered-use'
    if use == 'industrial':
        return 'hall', 'registered-use'
    if use == 'agriculture':
        return ('hall' if area >= 350 and span >= 13 else 'barn'), 'registered-use-and-shape'
    if area >= 420 and span >= 12:
        return 'hall', 'footprint-and-height'
    if area >= 52 and span >= 4 and form != 'flat' and height >= 3.6:
        return 'barn', 'footprint-and-height'
    return 'outbuilding', 'footprint-and-height'


def swatches(style, form, year, rng):
    def pick(group):
        return int(rng.choice(SLOTS[group]))

    pitched = form != 'flat'
    if style == 'hall':
        wall, roofing = rng.choice(['panels', 'panels', 'brick', 'plaster']), 'metal_roof'
    elif style == 'barn':
        wall = rng.choice(['timber', 'timber', 'brick', 'plaster'])
        roofing = rng.choice(['metal_roof', 'clay', 'slate']) if pitched else 'metal_roof'
    elif style == 'outbuilding':
        wall = rng.choice(['timber', 'plaster', 'panels'])
        roofing = rng.choice(['slate', 'metal_roof']) if pitched else 'membrane'
    else:
        wall = rng.choice(['plaster', 'plaster', 'plaster', 'brick']) if year and year <= 1970 else 'plaster'
        roofing = rng.choice(['clay', 'clay', 'slate', 'metal_roof']) if pitched else 'membrane'
    base = int(rng.choice(SLOTS['stone'])) if style not in ('barn', 'outbuilding') or wall != 'timber' else pick('timber')
    return dict(wall=pick(wall), plinth=base, roof=pick(roofing), frame=pick('frame'),
                glass=pick('glass'), door=pick('door'), gate=pick('shutter' if style == 'hall' else 'gate'),
                sill=pick('stone'), trim=pick('metal_roof' if style in ('hall', 'outbuilding') else 'slate'))


def facade_openings(style, length, eaves, front, rng):
    """Return meter-based opening rectangles and window divisions for one facade."""
    openings = []
    if length < 2.25 or eaves < 2.2:
        return openings
    if style in ('house', 'civic'):
        floors = max(1, int((eaves+.35) / 2.85))
        step = min(3.2, eaves/floors)
        bays = max(1, int(length / (3.4 if style == 'house' else 3.05)))
        door_bay = int(rng.integers(bays)) if front else -1
        for bay in range(bays):
            center = length*(bay+.5)/bays
            for floor in range(floors):
                if floor == 0 and bay == door_bay:
                    openings.append(('door', center, .91, .16, 2.03, 0))
                elif front or rng.random() > .31:
                    width = float(rng.choice([.83, .98, 1.22, 1.52, 1.72]))
                    height = float(rng.choice([1., 1.18, 1.33]))
                    openings.append(('glass', center, width, .88+floor*step, height, 2 if width > 1.1 else 1))
    elif style == 'hall':
        if front and length >= 5:
            for center in np.linspace(length*.21, length*.73, max(1, int(length/15))):
                openings.append(('gate', float(center), min(length*.28, 4.1), .16, min(3.9, eaves*.73), 0))
        if length >= 7 and eaves >= 4:
            for center in np.linspace(length*.12, length*.88, max(2, int(length/6))):
                openings.append(('glass', float(center), min(3.0, length*.18), eaves*.77, .70, 3))
    elif style == 'barn':
        if front:
            openings.append(('gate', length*.48, min(3.3, length*.56), .14, min(2.95, eaves*.76), 0))
        elif length > 4 and eaves > 2.7 and rng.random() > .38:
            openings.append(('glass', length*.56, .57, eaves*.58, .54, 1))
    elif front:
        use_gate = length >= 3.45 and eaves >= 2.35
        openings.append(('gate' if use_gate else 'door', length*.50, min(2.55, length*.68) if use_gate else .84,
                         .14, min(2.24, eaves*.8), 0))
    return openings
