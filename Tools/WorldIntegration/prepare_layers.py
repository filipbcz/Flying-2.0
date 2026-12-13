"""Offline thematic conversion from installed masks and the exact saved terrain vertices.

Masks are classification authority, DMP-minus-DMR is canopy height authority.
No unclassified object heights are converted into invented buildings or landmarks.
"""
import argparse
import hashlib
import json
from pathlib import Path
import wave
import numpy as np
import rasterio


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(root):
    root = Path(root)
    package = root / 'installed-package'
    record = json.loads((root / 'sources.json').read_text(encoding='utf-8'))
    manifest = json.loads((package / 'install-manifest.json').read_text(encoding='utf-8'))
    for relative, expected in manifest['files'].items():
        member = (package / relative).resolve()
        if not member.is_relative_to(package.resolve()) or digest(member) != expected:
            raise ValueError('Untrusted installed member: ' + relative)
    if 'detail' in record:
        vegetation = json.loads((root / 'vegetation.json').read_text(encoding='utf-8'))
        if len(vegetation['instances']) != record['detail']['trees'] or len(vegetation['grass']) != record['detail']['grassClumps']:
            raise ValueError('The vegetation payload does not match the LKCTRE detail record')
        record['foliageTextureSha256'] = digest(root / 'T_LKCTRE_Foliage.png')
        record['thematicLayers'] = dict(
            water='visible in orthophoto; installed mask excludes vegetation',
            roads='visible in orthophoto; installed mask excludes vegetation',
            vegetation='DSM-supported forest plus digitized tree row with illustrative heights; instanced grass and runway shoulders',
            crops='single digitized field with procedural rows following the visible alignment')
        if record['detail'].get('sceneCoverage'):
            record['thematicLayers'].update(
                water='ZABAGED surface class and vegetation exclusion across the detail patch',
                roads='ZABAGED roads and paths with asphalt, gravel and dirt terrain materials',
                vegetation='surveyed forest, image-checked canopy and digitized tree belts; grass in all quadrants',
                crops='four digitized fields, with procedural rows following the reference bearings')
            if record['detail']['sceneCoverage'].get('cropSpecies'):
                record['thematicLayers']['crops'] = (
                    'four digitized parcels with illustrative maize, rapeseed and wheat canopy cover and plant clumps')
            crop_counts = record['detail']['sceneCoverage'].get('cropInstances')
            if crop_counts:
                if {name: len(items) for name, items in vegetation.get('crops', {}).items()} != crop_counts:
                    raise ValueError('The crop placements do not match the LKCTRE field record')
                record['thematicLayers']['crops'] = (
                    'four parcels with three instanced 3D crops, variable density and irregular planting')
            if record['detail'].get('distantCanopy'):
                record['thematicLayers']['distantVegetation'] = (
                    'density and relief on terrain under the fade of instanced crops and grass')
        if record['detail'].get('buildings'):
            record['thematicLayers']['buildings'] = (
                'ČÚZK INSPIRE BU and verified ZABAGED footprints, DMP OK roof surface, DMR 5G ground; '
                'inferred roof forms and type-specific facades using INSPIRE current-use records')
        write_outputs(root, record, len(vegetation['instances']))
        return
    record['entries'] = [e for e in record['entries'] if e['name'].startswith(('SM_Terrain_', 'SM_Runway_'))]
    grid = np.full((2048, 2048, 3), np.nan, dtype='float32')
    grid_uv = np.full((2048, 2048, 2), np.nan, dtype='float32')
    for entry in record['entries']:
        if not entry['name'].startswith('SM_Terrain_'):
            continue
        with np.load(package / entry['source']) as original, np.load(root / (entry['name'] + '.npz')) as converted:
            rows, columns = original['source_rows'], original['source_columns']
            grid[np.ix_(rows, columns)] = converted['vertices_cm'].reshape(len(rows), len(columns), 3)
            grid_uv[np.ix_(rows, columns)] = converted['uv'].reshape(len(rows), len(columns), 2)
    if not (np.isfinite(grid).all() and np.isfinite(grid_uv).all()):
        raise ValueError('Installed terrain does not cover thematic grid')
    def emit(name, source, vertices, triangles, uv, material):
        vertices = np.asarray(vertices, dtype='float32')
        triangles = np.asarray(triangles, dtype='int32').reshape(-1, 3)
        np.savez_compressed(root / (name + '.npz'), vertices_cm=vertices, triangles=triangles, uv=np.asarray(uv, dtype='float32'))
        record['entries'].append(dict(name=name, source=source, sourceSha256=digest(package / source),
            vertices=len(vertices), triangles=len(triangles), boundsMinCm=vertices.min(axis=0).tolist(),
            boundsMaxCm=vertices.max(axis=0).tolist(), material=material))
    masks = {}
    for layer, offset in [('water', 3.0), ('roads', 2.0)]:
        source = 'generated/masks/' + layer + '.tif'
        with rasterio.open(package / source) as raster:
            mask = raster.read(1)
        masks[layer] = mask
        rows, columns = np.nonzero(mask[:-1, :-1] > 0)
        # Each cell reuses the installed terrain's exact two triangles and edges.
        rr = np.stack([rows, rows, rows+1, rows+1], axis=1).ravel()
        cc = np.stack([columns, columns+1, columns+1, columns], axis=1).ravel()
        vertices = grid[rr, cc].copy()
        vertices[:, 2] += offset
        base = np.arange(len(rows), dtype='int32')[:, None] * 4
        triangles = np.concatenate([base + [0, 3, 1], base + [1, 3, 2]])
        uv = grid_uv[rr, cc]
        emit('SM_Regional_' + layer.title(), source, vertices, triangles, uv, layer)
    with rasterio.open(package / 'generated/masks/forest.tif') as raster:
        forest = raster.read(1)
    with rasterio.open(package / 'generated/objects/dmp-minus-dmr.tif') as raster:
        canopy = raster.read(1)
    # Stable lattice thinning, never within roads or water; no random placement outside forest.
    rows, columns = np.meshgrid(np.arange(8, 2040, 16), np.arange(8, 2040, 16), indexing='ij')
    rows, columns = rows.ravel(), columns.ravel()
    valid = (forest[rows, columns] > 0) & (masks['water'][rows, columns] == 0) & (masks['roads'][rows, columns] == 0) & (canopy[rows, columns] >= 3)
    rows, columns = rows[valid], columns[valid]
    instances = []
    for r, c in zip(rows, columns):
        height = float(np.clip(canopy[r, c], 3, 40))
        instances.append(dict(positionCm=grid[r, c].tolist(), yawDegrees=int((int(r)*97+int(c)*31) % 360),
            scale=[height/12, height/12, height/12]))
    # Reproducible branched crown mesh, 12 m nominal; not an Engine primitive.
    vertices, triangles, uv = [], [], []
    def crown(cx, cy, z, radius, height, phase):
        start = len(vertices)
        for tier, (fraction, width) in enumerate([(0, .35), (.22, 1), (.6, .8), (1, .02)]):
            for i in range(12):
                a = 2*np.pi*i/12 + phase
                irregular = 1 + .12*np.sin(i*2.7 + phase)
                vertices.append([cx + radius*width*np.cos(a)*irregular, cy + radius*width*np.sin(a)*irregular, z + fraction*height])
                uv.append([i/12, fraction])
        for tier in range(3):
            for i in range(12):
                a, b = start+tier*12+i, start+tier*12+(i+1)%12
                triangles.extend([[a, b, a+12], [b, b+12, a+12]])
    crown(0, 0, 0, 22, 850, 0)
    crown(-100, 40, 350, 230, 650, .1)
    crown(100, -80, 450, 250, 650, .7)
    crown(0, 50, 650, 200, 550, 1.1)
    emit('SM_Regional_Canopy', 'generated/masks/forest.tif', vertices, triangles, uv, 'forest')
    vegetation = dict(schemaVersion='flying.regional-vegetation.v1', mesh='SM_Regional_Canopy',
        source='generated/masks/forest.tif', heightSource='generated/objects/dmp-minus-dmr.tif',
        instances=instances)
    (root / 'vegetation.json').write_text(json.dumps(vegetation, indent=2)+'\n', encoding='utf-8')
    record['thematicLayers'] = dict(water='installed mask draped +0.03 m', roads='installed mask draped +0.02 m',
        vegetation='forest mask instancing, measured DMP-DMR canopy height',
        buildings='missing authoritative footprints', landmarks='missing audited models',
        criticalObstacles='power-mast positions exist but heights are null; no invented geometry')
    write_outputs(root, record, len(instances))


def write_outputs(root, record, vegetation_count):
    record['vegetationSha256'] = digest(root / 'vegetation.json')
    # Deterministic periodic filtered noise with matching value/slope at the loop seam.
    sample_rate, seconds = 22050, 4
    count = sample_rate * seconds
    rng = np.random.default_rng(20261202)
    spectrum = np.fft.rfft(rng.normal(size=count))
    frequency = np.fft.rfftfreq(count, 1/sample_rate)
    spectrum *= (frequency > 60) / np.maximum(frequency, 60)**.65
    signal = np.fft.irfft(spectrum, n=count)
    pcm = (signal / np.max(np.abs(signal)) * 10000).astype('<i2')
    with wave.open(str(root / 'A_RegionalWind.wav'), 'wb') as sound:
        sound.setnchannels(1); sound.setsampwidth(2); sound.setframerate(sample_rate); sound.writeframes(pcm.tobytes())
    record['windSha256'] = digest(root / 'A_RegionalWind.wav')
    (root / 'sources.json').write_text(json.dumps(record, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(meshes=len(record['entries']), vegetationInstances=vegetation_count)))

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('sources', type=Path)
    prepare(parser.parse_args().sources)
