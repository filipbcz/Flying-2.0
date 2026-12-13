"""Rasterize and shade regional land-cover classes."""
import numpy as np
from rasterio.features import rasterize
from rasterio.transform import from_bounds

MEADOW, FIELD, WOOD, WATER, TRACK, RUNWAY, VERGE, PAVED = range(8)
COLORS = np.asarray([
    (112, 124, 66), (141, 146, 78), (55, 81, 39), (74, 103, 93),
    (137, 124, 99), (125, 134, 75), (110, 125, 62),
    (77, 77, 73),
], dtype='float32')
NAMES = ('meadow', 'field', 'woodland', 'water', 'track', 'runway', 'verge', 'paved')


def crop_plot_ids(bounds, shape, parcels):
    shapes = []
    for index, (_, _, outline, _) in enumerate(parcels, 1):
        ring = list(outline)
        shapes.append((dict(type='Polygon', coordinates=[[*ring, ring[0]]]), index))
    return rasterize(shapes, out_shape=shape, transform=from_bounds(*bounds, shape[1], shape[0]),
                     dtype='uint16' if len(shapes) > 255 else 'uint8') if shapes else np.zeros(shape, dtype='uint8')


def coverage(masks, bounds, runway, basis, shape, field_shapes, roads=None):
    height, width = shape
    scale = height // masks['forest'].shape[0]
    areas = np.full(shape, MEADOW + 1, dtype='uint8')
    target = from_bounds(*bounds, width, height)
    shapes = []
    for outline in field_shapes:
        ring = list(outline)
        shapes.append((dict(type='Polygon', coordinates=[[*ring, ring[0]]]), FIELD + 1))
    if shapes:
        rasterize(shapes, out=areas, transform=target)

    def fitted(mask):
        return np.repeat(np.repeat(mask, scale, axis=0), scale, axis=1)

    for name, value in [('forest', WOOD), ('roads', TRACK), ('water', WATER)]:
        areas[fitted(masks[name])] = value + 1
    center, axis, west, (start, end), (left, right) = basis(runway)
    edge = center + np.asarray([start, end])[:, None] * axis
    for extra, value in [(14, VERGE), (0, RUNWAY)]:
        a, b = edge
        polygon = [a + west*(left-extra), b + west*(left-extra),
                   b + west*(right+extra), a + west*(right+extra)]
        shape = dict(type='Polygon', coordinates=[[point.tolist() for point in [*polygon, polygon[0]]]])
        rasterize([(shape, value + 1)], out=areas, transform=target)
    if roads is not None:
        protected = (areas == RUNWAY + 1) | (areas == WATER + 1)
        areas[(roads['gravel'] | roads['dirt']) & ~protected] = TRACK + 1
        areas[roads['asphalt'] & ~protected] = PAVED + 1
    return areas - 1


def appearance(classes, roads=None, plot_ids=None, parcels=(), spacing=.5):
    rows, columns = np.indices(classes.shape, dtype='float32')
    variation = (3.0 * np.sin(.024 * columns + .012 * rows) * np.sin(.036 * rows - .010 * columns)
                 + 3.4 * np.sin(.011 * rows + .007 * columns) + 1.9 * np.sin(.051 * rows + .037 * columns))
    # Shallow parallel bands provide a distant field cue after the physical test rows fade.
    # Their tones are subtle and never reproduce the colors of the reference photography.
    crop_bands = (classes == FIELD) * (2.4*np.sin((columns-.35*rows)*1.648) + 1.1*np.sin(.162*columns-.048*rows))
    rgb = COLORS[classes] + (variation + crop_bands)[:, :, None]
    turf = np.choose(classes, [.94, .46, .22, 0, 0, .74, 1., 0.]).astype('float32')
    if roads is not None:
        rgb, turf = terrain_surface(classes, roads, rows, columns, plot_ids, parcels, spacing)
    area = np.pad(turf, 2, mode='edge')
    turf = sum(area[y:y+turf.shape[0], x:x+turf.shape[1]] for y in range(5) for x in range(5))/25
    packed = np.stack((np.round(turf*255).astype('uint8'),
                       (classes == WATER).astype('uint8')*255,
                       np.zeros_like(classes)))
    return np.moveaxis(np.clip(rgb, 0, 255).astype('uint8'), 2, 0), packed


def fractal_grid(shape, cell, generator):
    height, width = shape
    lattice = generator.uniform(-1, 1, (height // cell + 2, width // cell + 2)).astype('float32')
    row, col = np.arange(height) // cell, np.arange(width) // cell
    fx = (np.arange(width, dtype='float32') % cell) / cell
    fy = (np.arange(height, dtype='float32') % cell) / cell
    ex, ey = fx**2 * (3 - 2*fx), fy**2 * (3 - 2*fy)
    horizontal = (1-ex) * lattice[:, col] + ex * lattice[:, col + 1]
    return (1-ey[:, None]) * horizontal[row] + ey[:, None] * horizontal[row + 1]


def canopy_layers(classes, base, plots, grass_sites, crop_sites, parcels=(), spacing=.5):
    """Bake vegetation coverage and canopy-scale relief from the live planting masks."""
    rng = np.random.default_rng(814)
    coarse, medium, fine = (fractal_grid(classes.shape, cell, rng) for cell in (43, 9, 2))
    grass = ((classes == MEADOW) | (classes == VERGE)) & (grass_sites > .03)
    crop = (classes == FIELD) & (plots > 0)
    grass_density = np.where(grass, np.clip(.50 + .245*grass_sites + .135*medium, .28, .98), 0)
    # Each planted site is the center of a canopy, so smooth the point samples
    # before shading the continuous surface between plant centers.
    crop_sample = crop_sites.astype('float32')
    for axis in (0, 1):
        size = classes.shape[axis]
        pads = [(0, 0), (0, 0)]
        pads[axis] = (2, 2)
        padded = np.pad(crop_sample, pads, mode='edge')
        windows = [padded[i:i+size] if axis == 0 else padded[:, i:i+size] for i in range(5)]
        crop_sample = sum(windows) / 5
    crop_density = np.where(crop, np.clip(.65 + .57*crop_sample + .11*medium, .52, .98), 0)
    weights = grass_density + crop_density
    tones = np.moveaxis(base, 0, -1).astype('float32')
    target = np.empty_like(tones)
    target[:] = (80, 110, 50)
    palette = dict(maize=(74, 105, 49), rapeseed=(143, 138, 64), wheat=(126, 133, 71))
    for index, (_, _, _, species) in enumerate(parcels, 1):
        target[crop & (plots == index)] = palette[species]
    clumps = np.clip(.55 + .52*medium + .41*fine, 0, 1)
    hollow_shade = .75 + .31*clumps + .12*coarse
    tint = (6*coarse + 7*medium + 5*fine)[:, :, None] * [.85, 1., .64]
    tones = .44*tones + (.56*target + tint) * hollow_shade[:, :, None]
    rgba = np.concatenate((np.moveaxis(np.clip(tones, 0, 255).astype('uint8'), -1, 0),
                           np.round(weights[None] * 255).astype('uint8')))

    relief = (.20*grass_density + .33*crop_density) * (.28 + .56*clumps + .16*coarse)
    south, east = np.gradient(relief, spacing)
    normal = np.stack((-east, south, np.ones_like(east)))
    normal /= np.linalg.norm(normal, axis=0)
    normal[:, weights == 0] = np.array([0., 0., 1.])[:, None]
    encoded = np.round((normal*.5+.5) * 255).astype('uint8')
    return rgba, encoded, dict(grass=int(np.count_nonzero(grass)), crop=int(np.count_nonzero(crop)))


def terrain_surface(classes, roads, rows, columns, plot_ids, parcels, spacing):
    rng = np.random.default_rng(413)
    coarse = fractal_grid(classes.shape, 114, rng)
    medium = fractal_grid(classes.shape, 24, rng)
    fine = fractal_grid(classes.shape, 5, rng)
    surface_palette = np.array([(89, 107, 62), (122, 114, 75), (46, 71, 41), (67, 93, 89),
                                (117, 102, 79), (111, 121, 71), (92, 113, 62), (78, 78, 76)],
                               dtype='float32')
    rgb = surface_palette[classes]
    grass = (classes == MEADOW) | (classes == VERGE) | (classes == RUNWAY)
    field = classes == FIELD
    mottling = 14*coarse + 7*medium + 5*fine
    rgb += mottling[:, :, None] * np.array([1., 1.05, .70], dtype='float32')
    dry = np.clip(.40*coarse + .75*medium + .30*fine - .08, 0, .65)
    rgb += (dry * grass)[:, :, None] * np.array([31., 18., 5.], dtype='float32')
    if plot_ids is None:
        bands = np.sin((columns*.944 - .330*rows) * 1.745)
        headlands = np.sin((columns+.52*rows) * .028)
        rgb += ((4.8*bands + 5*headlands) * field)[:, :, None]
    else:
        crop_pigments(rgb, field, plot_ids, rows, columns, coarse, medium, fine, parcels, spacing)
    natural = (classes != PAVED) & (classes != TRACK) & (classes != WATER) & (classes != RUNWAY)
    for axis in (0, 1):
        rgb = np.where(natural[:, :, None], (2*rgb + np.roll(rgb, 2, axis) + np.roll(rgb, -2, axis))/4, rgb)
    travel_noise = 3.2*medium + 4.*fine
    shoulder = roads['shoulder'] & natural
    rgb[shoulder] = .66*rgb[shoulder] + .34*np.array([115., 105., 82.])
    paved = classes == PAVED
    gravel = (classes == TRACK) & roads['gravel']
    dirt = (classes == TRACK) & roads['dirt'] & ~gravel
    for select, pigment, amplitude in [
        (paved, [77, 78, 77], 1.), (gravel, [132, 124, 109], 1.2),
        (dirt, [104, 113, 72], .9), (roads['rut'] & dirt, [126, 106, 79], 1.4),
        (roads['rut'] & gravel, [118, 110, 97], .7),
    ]:
        rgb[select] = np.asarray(pigment) + amplitude * travel_noise[select, None]
    turf = np.choose(classes, [.83, .67, .30, 0., .87, .82, .96, .37]).astype('float32')
    if plot_ids is not None:
        turf[field] = .58
    turf[grass] *= (1 - .39*dry[grass])
    return rgb, turf


def crop_pigments(rgb, field, plot_ids, rows, columns, coarse, medium, fine, parcels, spacing):
    palettes = dict(maize=(74, 88, 52), rapeseed=(112, 121, 56), wheat=(105, 116, 68))
    for index, (_, direction, _, species) in enumerate(parcels, 1):
        selection = field & (plot_ids == index)
        east, north = np.array(direction, dtype='float32') / np.linalg.norm(direction)
        across = spacing * (-north * columns[selection] - east * rows[selection])
        along = spacing * (east * columns[selection] - north * rows[selection])
        patch = medium[selection]
        drift = .75 * np.sin(.024 * along + index)
        # A few broken wheel tracks read at altitude without drawing every plant row.
        pair = np.abs((across + drift) % 23 - 11.5)
        tracks = np.exp(-((pair - .9) / .32)**2) * np.clip(.64 + patch, 0, 1)
        canopy = 10 * coarse[selection] + 11 * patch + 11 * fine[selection]
        color = np.asarray(palettes[species], dtype='float32') + canopy[:, None] * [1.0, 1.05, .73]
        color += tracks[:, None] * [8, 3, 0] if species == 'maize' else tracks[:, None] * [-7, -9, -4]
        if species == 'rapeseed':
            bloom = np.clip(.47 + .58*patch + .25*fine[selection], 0, 1)
            color += bloom[:, None] * [22, 18, -7]
        rgb[selection] = color
