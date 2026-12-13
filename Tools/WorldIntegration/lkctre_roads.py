"""Checked ČÚZK transport lines and terrain-aligned road surface masks."""
import hashlib
import json
import shutil
from urllib.parse import urlparse

import numpy as np
from rasterio.features import rasterize
from rasterio.transform import from_bounds

LAYERS = {'silnice.geojson': 79, 'polni-cesty.geojson': 83, 'ulice.geojson': 84}
SURFACES = ('asphalt', 'gravel', 'dirt')
STREETS = {'026', '028'}


def load_network(inputs, output):
    source_dir = inputs / 'network'
    manifest = json.loads((source_dir / 'network.json').read_text(encoding='utf-8'))
    if set(manifest) != set(LAYERS):
        raise ValueError('Expected the three LKCTRE transport layers')
    cached = output / 'network'
    cached.mkdir(exist_ok=True)
    lines = []
    for name, layer in LAYERS.items():
        evidence = manifest[name]
        url = urlparse(evidence['url'])
        file = source_dir / name
        raw = file.read_bytes()
        if (evidence['layer'] != layer or url.scheme != 'https' or url.hostname != 'ags.cuzk.gov.cz'
                or not url.path.endswith(f'/MapServer/{layer}/query')
                or hashlib.sha256(raw).hexdigest() != evidence['sha256']):
            raise ValueError(f'Untrusted transport input: {name}')
        data = json.loads(raw)
        if (data.get('type') != 'FeatureCollection' or data.get('exceededTransferLimit')
                or '5514' not in data.get('crs', {}).get('properties', {}).get('name', '')):
            raise ValueError(f'Incomplete transport layer: {name}')
        copy = cached / name
        if file.resolve() != copy.resolve():
            shutil.copyfile(file, copy)
        for feature in data['features']:
            props = feature['properties']
            geometry = feature['geometry']
            if geometry['type'] not in ('LineString', 'MultiLineString'):
                raise ValueError(f'Unexpected transport geometry in {name}')
            if layer == 84 and props['typulice_k'] not in STREETS:
                continue
            if layer == 79:
                surface, width = 'asphalt', 5.5
            elif layer == 84:
                surface, width = 'asphalt', 4.1
            else:
                surface = {'Z': 'asphalt', 'T': 'gravel'}.get(props['povrch_k'], 'dirt')
                width = {'asphalt': 3.1, 'gravel': 2.8, 'dirt': 2.7}[surface]
            components = geometry['coordinates'] if geometry['type'] == 'MultiLineString' else [geometry['coordinates']]
            for component in components:
                coordinates = np.asarray(component, dtype='float64')[:, :2]
                if not np.isfinite(coordinates).all():
                    raise ValueError(f'Invalid transport coordinates in {name}')
                lines.append((surface, width, coordinates))
    return lines, {f'network/{name}': evidence for name, evidence in manifest.items()}


def strips(line, offset, width):
    """Segment quads with round joins for a small terrain-space raster."""
    east_north = np.diff(line, axis=0)
    lengths = np.linalg.norm(east_north, axis=1)
    directions = east_north[lengths > .001] / lengths[lengths > .001, None]
    normal = np.column_stack((-directions[:, 1], directions[:, 0]))
    start = line[:-1][lengths > .001] + normal * offset
    end = line[1:][lengths > .001] + normal * offset
    radius = normal * (width / 2)
    for a, b, step in zip(start, end, radius):
        yield dict(type='Polygon', coordinates=[[p.tolist() for p in (a-step, b-step, b+step, a+step, a-step)]])
    if not offset:
        angles = np.arange(9) * (np.pi / 4)
        ring = (width / 2) * np.column_stack((np.cos(angles), np.sin(angles)))
        for p in line:
            yield dict(type='Polygon', coordinates=[(p + ring).tolist()])


def road_masks(lines, bounds, shape):
    transform = from_bounds(*bounds, shape[1], shape[0])
    shapes = {name: [] for name in ('shoulder', 'rut', *SURFACES)}
    for surface, width, line in lines:
        shapes['shoulder'].extend(strips(line, 0, width + (1.3 if surface == 'asphalt' else 1.0)))
        shapes[surface].extend(strips(line, 0, width))
        if surface != 'asphalt':
            for offset in (-.79, .79):
                shapes['rut'].extend(strips(line, offset, .78))
    return {
        name: rasterize(geometry, out_shape=shape, transform=transform).astype(bool)
        if geometry else np.zeros(shape, dtype=bool)
        for name, geometry in shapes.items()
    }
