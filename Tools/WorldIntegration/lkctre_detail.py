"""Bounded Czech visual inputs and deterministic offline detail geometry."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import sys
from urllib.parse import urlencode, urlparse
from urllib.request import urlopen

import numpy as np
import pyproj
import rasterio
from rasterio.transform import from_bounds
from rasterio.features import rasterize

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'data_pipeline'))
from regional_acceptance import cuzk_height_crs

from lkctre_appearance import CROP_CARD_SLOTS, grass_geometry, prepare_appearance, tree_geometry
from lkctre_crop_meshes import CROP_MESH_NAMES, CROP_MODELS
from lkctre_land_cover import (FIELD, NAMES, MEADOW, PAVED, TRACK, VERGE,
                             appearance, canopy_layers, coverage, crop_plot_ids)
from lkctre_roads import LAYERS, SURFACES, load_network, road_masks
from region_profile import CRS, DEFAULT_PROFILE_PATH, RegionProfile

HOST = 'ags.cuzk.gov.cz'
VECTOR_LAYERS = {'water': 132, 'roads': 79, 'forest': 142}
INPUT_NAMES = {'dmr.tif', 'dmp.tif', 'ortofoto-export.json', 'ortofoto.jpg'} | {f'{name}.geojson' for name in VECTOR_LAYERS}
DEFAULT_PROFILE = RegionProfile(DEFAULT_PROFILE_PATH)
# Compatibility for the LKCTRE-only inspection scripts.
BOUNDS = DEFAULT_PROFILE.bounds
HEIGHT_SIZE = DEFAULT_PROFILE.terrain_shape[0]
IMAGE_SIZE = DEFAULT_PROFILE.image_shape[0]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def download(url, target):
    with urlopen(url, timeout=60) as response:
        if urlparse(response.url).hostname != HOST or urlparse(response.url).scheme != 'https':
            raise ValueError(f'Unexpected ČÚZK download location: {response.url}')
        data = response.read(32 * 1024 * 1024 + 1)
    if len(data) > 32 * 1024 * 1024:
        raise ValueError(f'Unexpected download size for {target.name}')
    target.write_bytes(data)


def acquire(output, profile):
    output.mkdir(parents=True, exist_ok=True)
    base = f'https://{HOST}'
    common = dict(bbox=','.join(map(str, profile.bounds)), bboxSR=5514, imageSR=5514)
    urls = {}
    for key, service in [('dmr', 'dmr5g'), ('dmp', 'dmp1g')]:
        rows, columns = profile.terrain_shape
        parameters = dict(common, size=f'{columns},{rows}', format='tiff', pixelType='F32',
                          renderingRule='{"rasterFunction":"None"}', noData=-9999, f='image')
        name = f'{key}.tif'
        urls[name] = f'{base}/arcgis2/rest/services/{service}/ImageServer/exportImage?{urlencode(parameters)}'
        download(urls[name], output / name)
    rows, columns = profile.image_shape
    parameters = dict(common, size=f'{columns},{rows}', format='jpg', f='json')
    urls['ortofoto-export.json'] = f'{base}/arcgis1/rest/services/ORTOFOTO/MapServer/export?{urlencode(parameters)}'
    download(urls['ortofoto-export.json'], output / 'ortofoto-export.json')
    evidence = json.loads((output / 'ortofoto-export.json').read_text(encoding='utf-8'))
    urls['ortofoto.jpg'] = evidence['href']
    parsed = urlparse(urls['ortofoto.jpg'])
    if parsed.scheme != 'https' or parsed.hostname != HOST:
        raise ValueError('Unexpected orthophoto export host')
    download(urls['ortofoto.jpg'], output / 'ortofoto.jpg')
    for name, layer_id in VECTOR_LAYERS.items():
        parameters = dict(where='1=1', geometry=common['bbox'], geometryType='esriGeometryEnvelope', inSR=5514,
                          outSR=5514, returnGeometry='true', outFields='', f='geojson')
        filename = f'{name}.geojson'
        urls[filename] = f'{base}/arcgis/rest/services/ZABAGED_POLOHOPIS/MapServer/{layer_id}/query?{urlencode(parameters)}'
        download(urls[filename], output / filename)
    files = {name: dict(url=url, sha256=digest(output / name)) for name, url in urls.items()}
    read_heights(output / 'dmr.tif', profile)
    read_heights(output / 'dmp.tif', profile)
    (output / 'detail-inputs.json').write_text(json.dumps(files, indent=2) + '\n', encoding='utf-8')


def read_heights(path, profile):
    with rasterio.open(path) as source:
        if not cuzk_height_crs(source.crs) or source.shape != profile.terrain_shape:
            raise ValueError(f'Unexpected height CRS or size: {path.name}')
        if source.count != 1 or source.dtypes[0] != 'float32':
            raise ValueError(f'Expected a float32 height raster: {path.name}')
        if not np.allclose(source.bounds, profile.bounds, atol=.02, rtol=0):
            raise ValueError(f'Unexpected height coverage: {path.name}')
        z = source.read(1, masked=True).filled(np.nan)
        if not np.isfinite(z).all() or np.min(z) < 0 or np.max(z) > 1500:
            raise ValueError(f'Invalid height data: {path.name}')
        return z, source.transform


def load_detail(inputs, output, lon, lat, profile):
    east, north = pyproj.Transformer.from_crs(4326, CRS, always_xy=True).transform(lon, lat, errcheck=True)
    west, south, east_edge, north_edge = profile.bounds
    if not (west < east < east_edge and south < north < north_edge):
        raise ValueError(f'Installed {profile.airport_id} reference point is outside the configured bounds')
    files = json.loads((inputs / 'detail-inputs.json').read_text(encoding='utf-8'))
    if set(files) != INPUT_NAMES:
        raise ValueError('Incomplete LKCTRE source records')
    detail = output / 'detail'
    detail.mkdir(exist_ok=True)
    for name, entry in files.items():
        source = inputs / name
        if digest(source) != entry['sha256']:
            raise ValueError(f'Detail source checksum mismatch: {name}')
        if source.resolve() != (detail / name).resolve():
            shutil.copyfile(source, detail / name)
    dem, transform = read_heights(detail / 'dmr.tif', profile)
    surface, surface_transform = read_heights(detail / 'dmp.tif', profile)
    if surface_transform != transform:
        raise ValueError('Surface and terrain height grids are different')
    evidence = json.loads((detail / 'ortofoto-export.json').read_text(encoding='utf-8'))
    extent = evidence['extent']
    image_bounds = [extent[key] for key in ('xmin', 'ymin', 'xmax', 'ymax')]
    reference = extent['spatialReference']
    if (reference.get('latestWkid', reference.get('wkid')) != 5514
            or not np.allclose(image_bounds, profile.bounds, atol=.02, rtol=0)
            or evidence['href'] != files['ortofoto.jpg']['url']):
        raise ValueError('Orthophoto metadata does not match the configured bounds')
    imagery = detail / 'ortofoto.tif'
    with rasterio.open(detail / 'ortofoto.jpg') as source:
        if (source.count != 3 or source.shape != profile.image_shape
                or (source.width, source.height) != (evidence['width'], evidence['height'])):
            raise ValueError(f'Expected an RGB orthophoto on grid {profile.image_shape}')
        rgb = source.read()
        with rasterio.open(imagery, 'w', driver='GTiff', width=source.width, height=source.height,
                           count=3, dtype='uint8', crs=CRS, compress='deflate',
                           transform=from_bounds(*image_bounds, source.width, source.height)) as target:
            target.write(rgb)
    masks = {name: vector_mask(detail / f'{name}.geojson', dem.shape, transform) for name in VECTOR_LAYERS}
    appearance_inputs = inputs if (inputs / 'appearance' / 'appearance.json').is_file() else None
    network = None
    road_lines = ()
    if (inputs / 'network' / 'network.json').is_file():
        road_lines, evidence = load_network(inputs, output)
        network = (road_masks(road_lines, profile.bounds, profile.image_shape), evidence)
    return dict(imagery=imagery, rgb=rgb, dem=dem, surface=surface, transform=transform, masks=masks,
                appearanceInputs=appearance_inputs, network=network, roadLines=road_lines,
                profile=profile,
                report=dict(bounds5514=profile.bounds, terrainSpacingM=abs(transform.a),
                            orthophotoSpacingM=(image_bounds[2] - image_bounds[0]) / profile.image_shape[1],
                            inputs={f'detail/{name}': entry for name, entry in files.items()}))


def terrain_mesh(detail):
    dem, transform = detail['dem'], detail['transform']
    rr, cc = np.indices(dem.shape)
    east, north = transform * (cc.ravel() + .5, rr.ravel() + .5)
    vertices = np.column_stack((east, north, dem.ravel()))
    width = dem.shape[1]
    corner = (rr[:-1, :-1] * width + cc[:-1, :-1]).ravel()
    triangles = np.stack((corner, corner + width, corner + 1,
                          corner + 1, corner + width, corner + width + 1), axis=1).reshape(-1, 3)
    return vertices, triangles.astype('int32')


def vector_mask(path, shape, transform):
    collection = json.loads(path.read_text(encoding='utf-8'))
    crs_name = collection.get('crs', {}).get('properties', {}).get('name', '')
    if collection.get('type') != 'FeatureCollection' or '5514' not in crs_name or collection.get('exceededTransferLimit'):
        raise ValueError(f'Incomplete or unprojected ZABAGED response: {path.name}')
    features = [entry['geometry'] for entry in collection['features'] if entry['geometry']]
    if not features:
        return np.zeros(shape, dtype=bool)
    return rasterize(features, out_shape=shape, transform=transform, all_touched=True).astype(bool)


def ortho_points(pixels):
    offsets = np.asarray(pixels, dtype='float64') * ((BOUNDS[2] - BOUNDS[0]) / IMAGE_SIZE)
    return np.array([BOUNDS[0], BOUNDS[3]]) + offsets * [1, -1]


def line_distance(points, line):
    distance = np.full(len(points), np.inf)
    for start, end in zip(line[:-1], line[1:]):
        segment = end - start
        t = np.clip((points - start) @ segment / (segment @ segment), 0, 1)
        distance = np.minimum(distance, np.linalg.norm(points - start - t[:, None] * segment, axis=1))
    return distance


def terrain_points(east_north, transform, grid):
    """Match the two triangles used by terrain_mesh, including on steep cells."""
    east, north = np.atleast_2d(east_north).T
    column, row = (~transform) * (east, north)
    column, row = column - .5, row - .5
    c, r = np.floor(column).astype(int), np.floor(row).astype(int)
    if np.any((r < 0) | (c < 0) | (r >= grid.shape[0] - 1) | (c >= grid.shape[1] - 1)):
        raise ValueError('Pilot decoration falls outside the terrain samples')
    x, y = (column - c)[:, None], (row - r)[:, None]
    return np.where(x + y <= 1,
                    (1 - x - y) * grid[r, c] + x * grid[r, c + 1] + y * grid[r + 1, c],
                    (x + y - 1) * grid[r + 1, c + 1] + (1 - y) * grid[r, c + 1] + (1 - x) * grid[r + 1, c])


def runway_basis(runway):
    survey = runway[:, :2]
    origin = survey.mean(axis=0)
    _, _, axes = np.linalg.svd(survey - origin, full_matrices=False)
    axis = axes[0] if axes[0, 1] > 0 else -axes[0]
    west = np.array([-axis[1], axis[0]])
    longitudinal, lateral = (survey - origin) @ axis, (survey - origin) @ west
    return origin, axis, west, (longitudinal.min(), longitudinal.max()), (lateral.min(), lateral.max())


def runway_shoulders(runway, transform, grid, allowed, detailed=False, varied=False):
    origin, axis, west, (start, end), (left, right) = runway_basis(runway)
    spacing = .58 if varied else .8
    along = np.arange(start + 14, end - 14, spacing)
    sides = np.concatenate((np.arange(left - 8, left - 2, spacing), np.arange(right + 2, right + 8, spacing)))
    t, s = np.meshgrid(along, sides)
    if detailed:
        # Keep the close inspection area dense while retaining the existing density elsewhere.
        outside = (s < right) | (np.abs(t) >= 25)
        close_spacing = .19 if varied else .24
        close_t, close_s = np.meshgrid(np.arange(-25, 25, close_spacing),
                                      np.arange(right + 2.25, right + 7.75, close_spacing))
        t = np.concatenate((t[outside], close_t.ravel()))
        s = np.concatenate((s[outside], close_s.ravel()))
    rng = np.random.default_rng(128)
    jitter = .10 if detailed else .24
    if varied:
        t = t.ravel()
        s = s.ravel()
        offset = np.where(s > right, s-right, left-s)
        # Sparse fringes and irregular clusters replace the straight edge of the dense strip.
        pattern = (.64 + .14*np.sin(t*.59 + s*.69) + .17*np.sin(.18*t - s*1.41))
        fringe = np.clip(np.minimum((offset-1.6)/1.8, (8.3-offset)/2.0), 0, 1)
        keep = rng.random(len(t)) < pattern * fringe
        t, s = t[keep], s[keep]
    points = origin + (t.ravel() + rng.uniform(-jitter, jitter, t.size))[:, None] * axis
    points += (s.ravel() + rng.uniform(-jitter, jitter, s.size))[:, None] * west
    c, r = (~transform) * tuple(points.T)
    c, r = np.floor(c).astype(int), np.floor(r).astype(int)
    keep = (r > 0) & (c > 0) & (r < grid.shape[0] - 1) & (c < grid.shape[1] - 1)
    points = points[keep][allowed[r[keep], c[keep]]]
    return terrain_points(points, transform, grid)


def crop_rows(transform, grid, plots, detailed=False, varied=False):
    vertices, uv, faces = [], [], []
    counts = {}
    for name, direction, outline, _ in plots:
        geometry, counts[name] = crop_plot(np.asarray(outline), direction, transform, grid, detailed, varied, None)
        plot_vertices, plot_uv, plot_faces = geometry
        start = len(vertices)
        vertices.extend(plot_vertices)
        uv.extend(plot_uv)
        faces.extend(tuple(start + index for index in face) for face in plot_faces)
    return (vertices, uv, faces), counts


def crop_plot(boundary, direction, transform, grid, detailed, varied, land_cover, bounds=BOUNDS):
    origin = boundary.mean(axis=0)
    along = np.array(direction, dtype='float64')
    along /= np.linalg.norm(along)
    across = np.array([-along[1], along[0]])
    boundary_local = (boundary - origin) @ np.array([along, across]).T
    vertices, uv, faces = [], [], []
    row_count = 0
    rng = np.random.default_rng(193)
    spacing = 2.4 if land_cover is not None else 1.8
    step = 2.5 if land_cover is not None else 1.5
    for offset in np.arange(boundary_local[:, 1].min() + 2, boundary_local[:, 1].max() - 2, spacing):
        crossings = []
        for a, b in zip(boundary_local, np.roll(boundary_local, -1, axis=0)):
            if (a[1] <= offset < b[1]) or (b[1] <= offset < a[1]):
                crossings.append(a[0] + (b[0] - a[0]) * (offset - a[1]) / (b[1] - a[1]))
        crossings.sort()
        for start, end in zip(crossings[::2], crossings[1::2]):
            margins = rng.uniform(4.5, 6.5, 2) if varied else (3., 3.)
            stations = np.arange(start + margins[0], end - margins[1], step)
            if len(stations) < 2:
                continue
            positions = origin + stations[:, None] * along + offset * across
            width = .31
            if detailed:
                positions += (.16 * np.sin(.102 * stations + offset*.08))[:, None] * across
                width = rng.uniform(.26, .40)
            ribbon = positions[:, None, :] + np.array([-width, 0, width])[None, :, None] * across
            indices = np.arange(len(stations))
            if land_cover is not None:
                # Sample the full ribbon and the interval to the next station so
                # no strip bridges a road, watercourse or protected runway.
                atlas = ~from_bounds(*bounds, land_cover.shape[1], land_cover.shape[0])
                ribbon_uv = np.column_stack(atlas * tuple(ribbon.reshape(-1, 2).T))
                c, r = np.floor(ribbon_uv).astype(int).reshape(-1, 3, 2).transpose(2, 0, 1)
                clear = (land_cover[r, c] == FIELD).all(axis=1)
                segments = np.flatnonzero(clear[:-1] & clear[1:])
                if len(segments):
                    between = ribbon[segments, None] + np.linspace(0, 1, 11)[None, :, None, None] * (
                        ribbon[segments + 1, None] - ribbon[segments, None])
                    cc, rr = np.floor(np.column_stack(atlas * tuple(between.reshape(-1, 2).T))).astype(int).T
                    segments = segments[(land_cover[rr, cc] == FIELD).reshape(-1, 33).all(axis=1)]
                runs = np.split(segments, np.flatnonzero(np.diff(segments) != 1) + 1)
                row_runs = [np.arange(run[0], run[-1] + 2) for run in runs if len(run)]
            else:
                row_runs = [indices]
            for run in row_runs:
                stations_run = stations[run]
                surface = terrain_points(ribbon[run].reshape(-1, 2), transform, grid).reshape(-1, 3, 3)
                if detailed:
                    edge_distance = np.minimum(stations_run - stations_run[0], stations_run[-1] - stations_run)
                    taper = np.clip(edge_distance / 10, .03, 1)
                    variation = .64 + .14*np.sin(.39*stations_run + offset) + .11*np.sin(.17*stations_run + offset*.13)
                    surface[:, :, 2] += [2, 1, 2]
                    if varied:
                        variation *= .83 + .17*np.sin(.20*stations_run + .13*offset)
                        variation *= np.where(np.sin(.132*stations_run + .031*offset) > .94, .43, 1)
                    surface[:, 1, 2] += taper * variation * rng.uniform(11, 23)
                else:
                    surface[:, :, 2] += [4, 28, 4]
                base = len(vertices)
                vertices.extend(surface.reshape(-1, 3))
                if detailed:
                    uv.extend((.60 + .24 * (.5+.5*np.sin(stripe*.25)), .07 + .33*(.5+.5*np.sin(station*.12 + stripe)))
                              for station in stations_run for stripe in (offset-.12, offset, offset+.12))
                else:
                    tone = .64 + .028 * (row_count % 3)
                    uv.extend([(tone, .25), (tone, .15), (tone, .30)] * len(run))
                for index in range(len(run) - 1):
                    a = base + index * 3
                    faces.extend(((a, a + 1, a + 3), (a + 1, a + 4, a + 3),
                                  (a + 1, a + 2, a + 4), (a + 2, a + 5, a + 4)))
                row_count += 1
    return (vertices, uv, faces), row_count


def inspection_views(runway, transform, grid):
    origin, axis, west, _, (_, shoulder) = runway_basis(runway)

    def pose(point, height):
        end = transform * (grid.shape[1]-.5, grid.shape[0]-.5)
        start = transform * (.5, .5)
        point = np.clip(point, np.minimum(start, end)+.01, np.maximum(start, end)-.01)
        return (terrain_points(point, transform, grid)[0] + [0, 0, height * 100]).tolist()

    ground = origin + west * (shoulder + 4)
    flight = origin + west * 46 - axis * 105
    return {
        'ground': dict(startCm=pose(ground, 1.7), targetCm=pose(ground + west * 9 + axis * 18, .8)),
        'flyover': dict(startCm=pose(flight, 46), endCm=pose(flight + axis * 200, 46),
                        targetCm=pose(origin + west * 106, 0), speedMps=28),
    }


def planted_crops(transform, grid, land_cover, plot_ids, profile=DEFAULT_PROFILE):
    """Place staggered, terrain-anchored crop clusters within the protected field mask."""
    spacing = dict(maize=(1.75, 2.20), rapeseed=(1.90, 2.10), wheat=(1.90, 2.05))
    stature = dict(maize=(.57, .81), rapeseed=(.51, .77), wheat=(.35, .59))
    spread = dict(maize=(54, 80), rapeseed=(78, 105), wheat=(80, 110))
    vertices, uv, faces = [], [], []
    counts = {}
    rng = np.random.default_rng(591)
    image_rows, image_columns = land_cover.shape
    edge = max(3, (profile.image_scale+2)//2)
    atlas = ~from_bounds(*profile.bounds, image_columns, image_rows)
    for label, (name, direction, outline, species) in enumerate(profile.crop_parcels, 1):
        boundary = np.asarray(outline)
        center = boundary.mean(axis=0)
        along = np.asarray(direction) / np.linalg.norm(direction)
        basis = np.array([along, [-along[1], along[0]]])
        extent = (boundary - center) @ basis.T
        step = np.asarray(spacing[species])
        s, t = np.meshgrid(*(np.arange(lo, hi, increment)
                             for lo, hi, increment in zip(extent.min(axis=0), extent.max(axis=0), step)))
        lattice = np.column_stack((s.ravel(), t.ravel()))
        jitter = step * (.24 if species == 'maize' else .42)
        lattice += rng.uniform(-jitter, jitter, lattice.shape)
        xy = center + lattice @ basis
        angles = np.arange(8) * (np.pi / 4)
        probe_offsets = np.vstack(([0, 0], 1.20 * np.column_stack((np.cos(angles), np.sin(angles)))))
        probes = xy[:, None] + probe_offsets
        c, r = np.floor(np.column_stack(atlas @ tuple(probes.reshape(-1, 2).T))).astype(int).reshape(
            -1, len(probe_offsets), 2).transpose(2, 0, 1)
        inside = ((r >= edge) & (r < image_rows-edge) & (c >= edge) & (c < image_columns-edge)).all(axis=1)
        valid = np.flatnonzero(inside)
        eligible = ((land_cover[r[valid], c[valid]] == FIELD) & (plot_ids[r[valid], c[valid]] == label)).all(axis=1)
        roots = xy[valid[eligible & (rng.random(len(valid)) > .10)]]
        origins = terrain_points(roots, transform, grid)
        count = len(origins)
        counts[name] = count
        azimuth = rng.uniform(0, np.pi, (count, 1)) + [0, np.pi/2]
        half_width = rng.uniform(*spread[species], size=(count, 1, 1))
        right = np.stack((np.cos(azimuth), np.sin(azimuth), np.zeros_like(azimuth)), axis=2) * half_width
        lift = rng.uniform(*stature[species], size=(count, 1, 1)) * [0, 0, 100]
        base = origins[:, None]
        cards = np.stack((base-right, base+right, base+right+lift, base-right+lift), axis=2).reshape(-1, 3)
        x, y = CROP_CARD_SLOTS[species]
        left, right_u = (x + 1) / 512, (x + 127) / 512
        top, bottom = 1 - (y + 1) / 512, 1 - (y + 127) / 512
        card_uv = np.array([(left, bottom), (right_u, bottom), (right_u, top), (left, top)])
        first = sum(len(part) for part in vertices)
        corners = first + np.arange(2*count) * 4
        vertices.append(cards)
        uv.append(np.tile(card_uv, (2*count, 1)))
        faces.append((corners[:, None, None] + [[0, 1, 2], [0, 2, 3]]).reshape(-1, 3))
    return tuple(np.concatenate(parts) for parts in (vertices, uv, faces)), counts


def crop_stands(transform, grid, land_cover, plot_ids, profile=DEFAULT_PROFILE):
    """Distribute grounded 3D plants, preserving skips and protected surfaces."""
    spacing = dict(maize=(.96, .81), rapeseed=(.90, .91), wheat=(.86, .93))
    by_species = {name: [] for name in CROP_MESH_NAMES}
    counts = {}
    raster_counts = np.zeros(land_cover.shape, dtype='uint8')
    rng = np.random.default_rng(2029)
    image_rows, image_columns = land_cover.shape
    edge = max(3, (profile.image_scale+2)//2)
    raster = ~from_bounds(*profile.bounds, image_columns, image_rows)
    ring = np.arange(8) * (np.pi / 4)
    probes = np.vstack(([0, 0], .76*np.column_stack((np.cos(ring), np.sin(ring)))))
    for label, (field, direction, outline, species) in enumerate(profile.crop_parcels, 1):
        boundary = np.asarray(outline)
        center = boundary.mean(axis=0)
        along = np.asarray(direction) / np.linalg.norm(direction)
        frame = np.array([along, [-along[1], along[0]]])
        extent = (boundary - center) @ frame.T
        step = np.asarray(spacing[species])
        s, t = np.meshgrid(*(np.arange(lo, hi, increment)
                             for lo, hi, increment in zip(extent.min(axis=0), extent.max(axis=0), step)))
        row, col = np.indices(s.shape)
        if species == 'maize':
            s += rng.uniform(-.31, .31, s.shape) + .21*np.sin(t*.19)
            t += .38*np.sin(s*.023 + t*.035) + .26*np.sin(s*.072 - t*.021)
            t += rng.uniform(-.12, .12, t.shape)
        else:
            s += step[0] * (.39 * (row % 2) + rng.uniform(-.47, .47, s.shape))
            t += step[1] * (.29 * (col % 2) + rng.uniform(-.44, .44, t.shape))
            s += .94*np.sin(t*.087) * np.sin(s*.013)
            t += .66*np.sin(s*.073+t*.04)
        xy = center + np.column_stack((s.ravel(), t.ravel())) @ frame
        sample = xy[:, None] + probes
        uv = np.column_stack(raster @ tuple(sample.reshape(-1, 2).T))
        c, r = np.floor(uv).astype(int).reshape(-1, len(probes), 2).transpose(2, 0, 1)
        interior = ((r >= edge) & (r < image_rows-edge) & (c >= edge) & (c < image_columns-edge)).all(axis=1)
        candidates = np.flatnonzero(interior)
        allowed = ((land_cover[r[candidates], c[candidates]] == FIELD)
                   & (plot_ids[r[candidates], c[candidates]] == label)).all(axis=1)
        patch = .52 + .28*np.sin(s.ravel()*.11 + t.ravel()*.15) + .17*np.sin(s.ravel()*.39 - t.ravel()*.32)
        gaps = .011 + .12 * np.clip(.33-patch[candidates], 0, .45)
        keep = candidates[allowed & (rng.random(len(candidates)) >= gaps)]
        np.add.at(raster_counts, (r[keep, 0], c[keep, 0]), 1)
        roots = terrain_points(xy[keep], transform, grid)
        n = len(roots)
        counts[field] = n
        yaw = rng.uniform(-180., 180., size=n)
        width = rng.uniform(.86, 1.24, size=(n, 2))
        height = rng.uniform(.80, 1.22, size=n) + .14 * (patch[keep] - .5)
        rows = np.column_stack((roots, yaw, width, height))
        by_species[species].extend(np.round(rows, 3).tolist())
    return by_species, counts, raster_counts


def belt_points(trail, transform, grid, excluded, occupied, rng, detailed, varied):
    segments = np.diff(trail, axis=0)
    lengths = np.linalg.norm(segments, axis=1)
    stations = np.concatenate(([0.], np.cumsum(lengths)))
    distances = np.arange(5, stations[-1] - 5, 3.9 if varied else 8.)
    if varied:
        distances += .95 * np.sin(.17 * distances)
    distances += rng.uniform(-1.5, 1.5, len(distances))
    indices = np.searchsorted(stations, distances, side='right') - 1
    proportion = (distances - stations[indices]) / lengths[indices]
    points = trail[indices] + segments[indices] * proportion[:, None]
    if detailed:
        tangent = segments[indices] / lengths[indices, None]
        points += np.column_stack((-tangent[:, 1], tangent[:, 0])) * rng.uniform(-2., 2., (len(points), 1))
    c, r = np.floor(np.column_stack((~transform) * tuple(points.T))).astype(int).T
    accepted = []
    for point, row, column in zip(points, r, c):
        if (0 < row < grid.shape[0] - 1 and 0 < column < grid.shape[1] - 1
                and not (excluded[row, column] or occupied[row, column])):
            accepted.append(point)
            occupied[row - 1:row + 2, column - 1:column + 2] = True
    return terrain_points(accepted, transform, grid) if accepted else np.empty((0, 3))


def pilot_vegetation(detail, output, projected, positions, uv, runway, entries):
    profile = detail['profile']
    scale = profile.image_scale
    image_shape = profile.image_shape
    spacing = profile.ortho_spacing
    sample_cells = np.s_[scale//2::scale, scale//2::scale]

    def expand(mask):
        return np.repeat(np.repeat(mask, scale, axis=0), scale, axis=1)

    dem, surface = detail['dem'], detail['surface']
    height = surface - dem
    forest = detail['masks']['forest']
    roads, network_inputs = detail.get('network') or (None, None)
    if roads is not None:
        intersections = (roads['asphalt'] | roads['gravel'] | roads['dirt'])
        network_blocked = intersections.reshape(dem.shape[0], scale, dem.shape[1], scale).any(axis=(1, 3))
    else:
        network_blocked = detail['masks']['roads']
    obstacle_mask = detail['masks']['water'] | network_blocked
    building_layer = detail.get('buildings')
    if building_layer:
        obstacle_mask |= building_layer['excluded']
    blocked = obstacle_mask.copy()
    # Exclude an apron-sized margin around the independently installed runway geometry.
    start, stop = runway[:, :2].min(axis=0) - 18, runway[:, :2].max(axis=0) + 18
    coordinates = projected[:, :2]
    blocked |= np.all((coordinates >= start) & (coordinates <= stop), axis=1).reshape(dem.shape)
    rng = np.random.default_rng(42)
    belts = (profile.legacy_tree_belts or profile.tree_belts) if roads is None else profile.tree_belts
    row_distances = np.full(len(coordinates), np.inf)
    for outline in belts.values():
        np.minimum(row_distances, line_distance(coordinates, np.asarray(outline)), out=row_distances)
    row_distances = row_distances.reshape(dem.shape)
    tree_cover = forest | (row_distances <= 6.5)
    runway_center, axis, west, (runway_start, runway_end), (left, right) = runway_basis(runway)
    offsets = coordinates - runway_center
    along = offsets @ axis
    across = offsets @ west
    runway_exclusion = ((along >= runway_start - 18) & (along <= runway_end + 18)
                        & (across >= left - 18) & (across <= right + 18)).reshape(dem.shape)
    canopy = (height >= 3) & (height <= 40)
    realistic = bool(detail.get('appearanceInputs'))
    legacy = roads is None and bool(profile.legacy_crop_parcels)
    parcels = () if legacy else profile.crop_parcels
    if parcels and not realistic:
        raise ValueError('Configured 3D crops require the appearance sources')
    land_cover = None
    plot_ids = None
    photographed_canopy = np.zeros_like(forest)
    green_ground = np.zeros_like(forest)
    if realistic:
        fields = profile.legacy_field_outlines if legacy else profile.field_outlines
        fields = (*fields, *(outline for _, _, outline, _ in (profile.legacy_crop_parcels if legacy else parcels)))
        land_cover = coverage(detail['masks'], profile.bounds, runway, runway_basis, image_shape, fields, roads)
        if not legacy:
            plot_ids = crop_plot_ids(profile.bounds, image_shape, parcels)
            if building_layer:
                plot_ids[expand(building_layer['excluded'])] = 0
    if realistic and not legacy:
        red, green, blue = detail['rgb'].astype('float32')
        green_pixels = (green > red * 1.035) & (green > blue * 1.12) & (green > 27)
        green_fraction = green_pixels.reshape(dem.shape[0], scale, dem.shape[1], scale).mean(axis=(1, 3))
        green_ground = green_fraction >= .31
        open_land = ~np.isin(land_cover[sample_cells], (FIELD, PAVED, TRACK))
        photographed_canopy = (green_fraction >= .49) & open_land & (height <= 24) & ~runway_exclusion
    tree_indices = []
    occupied = np.zeros(dem.shape, dtype=bool)
    height_flat = height.ravel()
    candidates = np.flatnonzero((forest | photographed_canopy) & ~blocked & canopy)
    for index in candidates[np.argsort(-(height_flat[candidates] + rng.random(len(candidates))))]:
        row, column = np.unravel_index(index, dem.shape)
        if not occupied[row, column]:
            tree_indices.append(index)
            occupied[max(row - 2, 0):row + 3, max(column - 2, 0):column + 3] = True
    trees = [dict(positionCm=positions[i].tolist(), yawDegrees=float(rng.uniform(0, 360)),
                  scale=[float(height_flat[i] / 12)] * 3) for i in tree_indices]
    # Digitized belts fill gaps where visible trees lack a reliable measured height.
    grid = positions.reshape(*dem.shape, 3)
    row_rng = np.random.default_rng(59)
    belts_added = {}
    belt_exclusion = forest | obstacle_mask | runway_exclusion
    if realistic and not legacy:
        belt_exclusion |= ~green_ground | ~open_land
    for name, outline in belts.items():
        points = belt_points(np.asarray(outline), detail['transform'], grid, belt_exclusion,
                             occupied, row_rng, realistic, not legacy)
        belts_added[name] = len(points)
        for point in points:
            height_scale = row_rng.uniform(3.8, 6.7) / 12
            width = row_rng.uniform(.75, 1.5, 2) if realistic else (1., 1.)
            trees.append(dict(positionCm=point.tolist(), yawDegrees=float(row_rng.uniform(0, 360)),
                              scale=[*(height_scale * np.asarray(width)).tolist(), height_scale]))
    slope = np.hypot(*np.gradient(dem, detail['report']['terrainSpacingM']))
    grass_mask = ~tree_cover & ~blocked & (height < 1) & (slope < .28)
    rough_margin = None
    if realistic:
        names = NAMES if roads is not None else NAMES[:-1]
        counts = np.bincount(land_cover.ravel(), minlength=len(names))
        if counts.sum() != np.prod(image_shape):
            raise ValueError('Incomplete non-photographic land coverage')
        color, mask = appearance(land_cover, roads, plot_ids, parcels, spacing)
        detail['report']['landCover'] = dict(imageIndependent=True, buildings=bool(building_layer),
                                             areaPixels={label: int(count) for label, count in zip(names, counts)})
        if roads is not None:
            detail['report']['transport'] = dict(inputs=network_inputs,
                surfacePixels={name: int((roads[name] & (land_cover == (PAVED if name == 'asphalt' else TRACK))).sum())
                               for name in SURFACES})
        ground_cover = land_cover[sample_cells]
        grass_mask &= (ground_cover == MEADOW) | (ground_cover == VERGE)
        rough_margin = (row_distances >= 6.5) & (row_distances < 18) & ~runway_exclusion
    else:
        # Legacy pilot sources use orthophoto color where no classified cover is available.
        image = detail['rgb']
        row = np.clip(((1 - uv[:, 1]) * image.shape[1]).astype(int), 0, image.shape[1] - 1)
        column = np.clip((uv[:, 0] * image.shape[2]).astype(int), 0, image.shape[2] - 1)
        red, green, blue = image[:, row, column].astype('float32').reshape(3, *dem.shape)
        grass_mask &= (green > red * .94) & (green > blue * 1.09) & (green > 38)
    grass_cells = grass_mask[:-1, :-1] & grass_mask[1:, :-1] & grass_mask[:-1, 1:] & grass_mask[1:, 1:]
    grass_indices = np.flatnonzero(grass_cells)
    if realistic and not legacy:
        r, c = np.unravel_index(grass_indices, grass_cells.shape)
        # Two anchors per eligible cell keep the meadow connected, with
        # independent extra samples in thicker patches and rough margins.
        clumping = .63 + .18*np.sin(r*.16 + c*.11) + .15*np.sin(c*.34 - r*.25)
        extra_grass = grass_indices[rng.random(len(grass_indices)) < clumping]
        rough_grass = grass_indices[rng.random(len(grass_indices)) < .16 + .34*rough_margin[r, c]]
        grass_indices = np.concatenate((grass_indices, grass_indices, extra_grass, rough_grass))
    elif len(grass_indices) > 45000:
        grass_indices = rng.choice(grass_indices, 45000, replace=False)
    # Interpolate within the actual terrain triangles so roots stay on the authored surface.
    grass = []
    for i in grass_indices:
        r, c = np.unravel_index(i, grass_cells.shape)
        x, y = rng.random(2)
        if x + y <= 1:
            point = (1 - x - y) * grid[r, c] + x * grid[r, c + 1] + y * grid[r + 1, c]
        else:
            point = (x + y - 1) * grid[r + 1, c + 1] + (1 - y) * grid[r, c + 1] + (1 - x) * grid[r + 1, c]
        if realistic:
            lower, upper = (.88, 1.63) if rough_margin[r, c] else (.48, .98)
        else:
            lower, upper = .65, 1.35
        grass.append(dict(positionCm=point.tolist(), yawDegrees=float(rng.uniform(0, 360)),
                          scale=[float(rng.uniform(lower, upper))] * 3))
    shoulder_points = runway_shoulders(runway, detail['transform'], grid,
                                      ~tree_cover & ~obstacle_mask
                                      & (height < 1) & (slope < .28), detailed=realistic, varied=realistic and not legacy)
    short_grass = (.24, .67) if realistic and not legacy else ((.31, .62) if realistic else (.48, .82))
    grass.extend(dict(positionCm=point.tolist(), yawDegrees=float(rng.uniform(0, 360)),
                      scale=[float(rng.uniform(*short_grass))] * 3) for point in shoulder_points)
    if plot_ids is not None:
        crop_batches, plants_by_field, crop_sites = crop_stands(detail['transform'], grid, land_cover, plot_ids, profile)
        crop_batches = {species: items for species, items in crop_batches.items() if items}
        crop_count = sum(plants_by_field.values())
        crop_geometry = [(name, f'pilot-{species}', CROP_MODELS[species]())
                         for species, name in CROP_MESH_NAMES.items() if species in crop_batches]
    else:
        crops, rows_by_field = crop_rows(detail['transform'], grid, profile.legacy_crop_parcels, realistic)
        crop_count = sum(rows_by_field.values())
        crop_geometry = [('SM_LKCTRE_CropRows', 'pilot-crop', crops)] if crop_count else []
    if realistic:
        distant_textures = None
        if plot_ids is not None:
            grass_counts = np.bincount(grass_indices, minlength=grass_cells.size).reshape(grass_cells.shape)
            grass_counts = np.pad(grass_counts.astype('float32') * .5, ((0, 1), (0, 1)), mode='edge')
            grass_sites = expand(grass_counts)
            verge_allowed = ~tree_cover & ~obstacle_mask & (height < 1) & (slope < .28)
            verge_pixels = expand(verge_allowed) & (land_cover == VERGE)
            grass_sites[verge_pixels] = np.maximum(grass_sites[verge_pixels], .64)
            canopy_color, canopy_normal, canopy_pixels = canopy_layers(
                land_cover, color, plot_ids, grass_sites, crop_sites, parcels, spacing)
            mask[2] = ((land_cover == FIELD) & (plot_ids > 0)).astype('uint8') * 255
            distant_textures = (canopy_color, canopy_normal)
            detail['report']['distantCanopy'] = dict(
                representation='density-and-relief-on-terrain', vegetationPixels=canopy_pixels,
                transitionM={'grass': [28, 82], 'crop': [55, 120]}, sceneSpacingM=spacing)
        detail['report']['appearance'] = prepare_appearance(detail['appearanceInputs'], output, color, mask,
                                                            spatial_crops=plot_ids is not None, canopy=distant_textures)
    extra_trees = sum(belts_added.values())
    for name, material, geometry in [('SM_LKCTRE_Tree', 'pilot-tree', (tree_geometry(add_geometry, ([], [], [])) if realistic else tree_mesh())),
                                     ('SM_LKCTRE_Grass', 'pilot-grass', grass_geometry() if realistic else grass_mesh()),
                                     *crop_geometry]:
        vertices, uv_coordinates, faces = geometry
        vertices = np.asarray(vertices, dtype='float32')
        faces = np.asarray(faces, dtype='int32')
        np.savez_compressed(output / (name + '.npz'), vertices_cm=vertices, triangles=faces,
                            uv=np.asarray(uv_coordinates, dtype='float32'))
        source = 'detail/forest.geojson' if material == 'pilot-tree' else 'detail/ortofoto.jpg'
        entries.append(dict(name=name, material=material, source=source, sourceRoot='bundle',
                            sourceSha256=digest(output / source),
                            vertices=len(vertices), triangles=len(faces), boundsMinCm=vertices.min(axis=0).tolist(),
                            boundsMaxCm=vertices.max(axis=0).tolist()))
    if not realistic:
        foliage_atlas(output / 'T_LKCTRE_Foliage.png')
    vegetation = dict(instances=trees, grass=grass)
    if plot_ids is not None:
        vegetation['crops'] = crop_batches
    (output / 'vegetation.json').write_text(json.dumps(vegetation, separators=(',', ':')) + '\n', encoding='utf-8')
    revision = 9 if building_layer else 8 if plot_ids is not None else 2 if realistic else 1
    detail['report']['vegetationTrial'] = dict(appearanceRevision=revision, rowTrees=extra_trees, shoulderGrassClumps=len(shoulder_points),
                                              rowTreeHeightSource='illustrative 3.8–6.7 m; positions from orthophoto',
                                              views=inspection_views(runway, detail['transform'], grid))
    detail['report']['vegetationTrial']['cropClumps' if plot_ids is not None else 'cropRows'] = crop_count
    detail['report']['trees'] = len(trees)
    detail['report']['grassClumps'] = len(grass)
    if realistic:
        detail['report']['vegetationTrial']['placement'] = dict(
            woodland='ZABAGED forest polygons with DMP minus DMR heights',
            treeRow='visible vegetation belts digitized from the source; gap heights are illustrative',
            shortGrass='runway shoulders; kept outside the separate runway surface',
            tallerGrass='rough margins outside the tree belts and protected runway',
            otherGrass='meadow or verge class with terrain, road, water and field exclusions',
            crop=('maize, rapeseed and wheat 3D instances on four digitized parcels; species not verified'
                  if len(parcels) == 4 and len(crop_batches) == 3 else 'configured crop parcels; species illustrative'))
        detail['report']['vegetationTrial']['distanceM'] = dict(
            terrainMicrodetail=[16, 85], grassFade=[60, 120], cropFade=[85, 155] if plot_ids is not None else [490, 780])
    if plot_ids is not None:
        grass_rows, grass_columns = np.unravel_index(grass_indices, grass_cells.shape)
        quadrants = (grass_rows >= dem.shape[0] // 2) * 2 + (grass_columns >= dem.shape[1] // 2)
        detail['report']['sceneCoverage'] = dict(
            fieldPlants=plants_by_field, cropSpecies={name: species for name, _, _, species in parcels},
            cropSpeciesVerified=False, treeBelts=belts_added,
            cropRepresentation='instanced-volumetric', cropInstances={name: len(items) for name, items in crop_batches.items()},
            terrainHeightTrees=len(tree_indices),
            nonForestHeightTrees=int(np.count_nonzero(~forest.ravel()[tree_indices])),
            grassByQuadrant=dict(zip(('NW', 'NE', 'SW', 'SE'), np.bincount(quadrants, minlength=4).tolist())))


def foliage_atlas(path):
    image = np.zeros((3, 64, 64), dtype='uint8')
    colors = [(93, 65, 38), (62, 100, 26), (82, 130, 32), (83, 117, 34)]
    for index, rgb in enumerate(colors):
        row, col = divmod(index, 2)
        tone = np.linspace(.59, 1.16, 32)[None, :, None]
        image[:, row * 32:(row + 1) * 32, col * 32:(col + 1) * 32] = np.asarray(rgb)[:, None, None] * tone
    with rasterio.open(path, 'w', driver='PNG', width=64, height=64, count=3, dtype='uint8') as target:
        target.write(image)


def add_geometry(parts, vertices, faces, atlas_col, atlas_row):
    all_vertices, uv, all_faces = parts
    start = len(all_vertices)
    all_vertices.extend(vertices)
    offsets = [(0.08, .08), (.42, .08), (.42, .42), (.08, .42)]
    uv.extend([(atlas_col * .5 + offsets[i % 4][0], 1 - atlas_row * .5 - offsets[i % 4][1])
               for i in range(len(vertices))])
    all_faces.extend(tuple(start + i for i in face) for face in faces)


def tree_mesh():
    parts = ([], [], [])
    rng = np.random.default_rng(149)
    for height, previous_radius, radius in [(0, 23, 18), (330, 18, 12), (650, 12, 4)]:
        length = 330
        for segment in range(8):
            a, b = np.arange(segment, segment + 2) * np.pi / 4
            vertices = [(np.cos(theta) * r, np.sin(theta) * r, z)
                        for theta, r, z in [(a, previous_radius, height), (b, previous_radius, height),
                                             (b, radius, height + length), (a, radius, height + length)]]
            add_geometry(parts, vertices, [(0, 1, 2), (0, 2, 3)], 0, 0)
    for _ in range(13):
        azimuth = rng.uniform(0, 2 * np.pi)
        radius = rng.uniform(20, 200)
        center = np.array([radius * np.cos(azimuth), radius * np.sin(azimuth), rng.uniform(370, 1020)])
        branch_start = np.array([0, 0, min(850, center[2] - 95)])
        branch_side = np.array([-np.sin(azimuth), np.cos(azimuth), 0]) * 8
        for side in (branch_side, np.array([0, 0, 7])):
            add_geometry(parts, [branch_start - side, branch_start + side, center + side * .25, center - side * .25],
                         [(0, 1, 2), (0, 2, 3)], 0, 0)
        # Closed crown volumes retain the broad silhouette in the reduced distance LODs.
        axes = np.array([110, 106, 145])
        points = [center + axes * axis for axis in np.vstack((np.eye(3), -np.eye(3)))]
        faces = [(4, 0, 2), (0, 1, 2), (1, 3, 2), (3, 4, 2),
                 (0, 4, 5), (1, 0, 5), (3, 1, 5), (4, 3, 5)]
        add_geometry(parts, points, faces, 1, 0)
        for _ in range(27):
            direction = rng.normal(size=3)
            direction /= np.linalg.norm(direction)
            leaf = center + axes * direction * rng.uniform(.8, 1.30)
            lateral = np.cross(direction, [0, 0, 1])
            lateral /= max(np.linalg.norm(lateral), 1e-12)
            length = rng.uniform(8, 20)
            add_geometry(parts, [leaf - direction * length, leaf + lateral * length * .35,
                                 leaf + direction * length, leaf - lateral * length * .35],
                         [(0, 1, 2), (0, 2, 3)], 0, 1)
    return parts


def grass_mesh():
    parts = ([], [], [])
    rng = np.random.default_rng(91)
    for _ in range(15):
        x, y = rng.uniform(-42, 42, 2)
        side = np.array([np.cos(x), np.sin(x), 0.0]) * rng.uniform(1, 2.4)
        foot = np.array([x, y, 0.0])
        middle = foot + np.array([y * .13, -x * .13, rng.uniform(8, 14)])
        tip = middle + np.array([y * .14, -x * .14, rng.uniform(5, 15)])
        add_geometry(parts, [foot - side, foot + side, middle + side * .65, middle - side * .65, tip],
                     [(0, 1, 2), (0, 2, 3), (3, 2, 4)], 1, 1)
    return parts


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Acquire the bounded base Czech inputs for a preview profile')
    parser.add_argument('destination', type=Path, nargs='?')
    parser.add_argument('--profile', type=Path, default=DEFAULT_PROFILE_PATH)
    args = parser.parse_args()
    profile = RegionProfile(args.profile)
    acquire(profile.source_directory(args.destination), profile)
