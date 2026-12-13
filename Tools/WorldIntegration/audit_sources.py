import hashlib
import json
from pathlib import Path


def digest(filename):
    checksum = hashlib.sha256()
    with filename.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            checksum.update(block)
    return checksum.hexdigest()


def checked_file(root, relative):
    root = Path(root).resolve()
    relative_path = Path(relative)
    if relative_path.is_absolute() or '..' in relative_path.parts:
        raise ValueError('Unsafe source path: ' + str(relative))
    filename = (root / relative_path).resolve()
    if not filename.is_relative_to(root) or not filename.is_file():
        raise ValueError('Missing or escaped source: ' + str(relative))
    return filename


def verify(root, relative, expected):
    actual = digest(checked_file(root, relative))
    if actual != expected:
        raise ValueError('Source checksum mismatch: ' + str(relative))
    return actual


def audit_sources(root, recipes):
    root = Path(root).resolve()
    record = json.loads(checked_file(root, 'sources.json').read_text())
    if record['schemaVersion'] != 'flying.world-sources.v1' or record['networkRequired'] is not False:
        raise ValueError('Unsupported or network-dependent source bundle')
    package = root / 'installed-package'
    verify(package, 'install-manifest.json', record['manifestSha256'])
    manifest = json.loads(checked_file(package, 'install-manifest.json').read_text())
    if manifest['regionId'] != record['packageId'] or manifest['runtimeNetworkRequired'] is not False:
        raise ValueError('Installed package identity or offline contract mismatch')
    if not manifest['files']:
        raise ValueError('Installed package has no audited members')
    for relative, expected in manifest['files'].items():
        verify(package, relative, expected)
    if 'location' in record:
        location = record['location']
        verify(root, 'region-profile.json', location['profileSha256'])
        profile = json.loads(checked_file(root, 'region-profile.json').read_text(encoding='utf-8-sig'))
        if (profile['airportId'] != location['airportId']
                or profile['bounds5514'] != record['detail']['bounds5514']
                or location['runwaySource'] not in manifest['files']
                or not any(e['name'].startswith('SM_Runway_') and e['source'] == location['runwaySource']
                           for e in record['entries'])):
            raise ValueError('Regional preview profile and saved sources disagree')
    verify(root, 'ortofoto.tif', record['imagerySha256'])
    verify(root, 'T_RegionalOrtofoto.png', record['textureSha256'])
    if 'vegetationSha256' in record:
        verify(root, 'vegetation.json', record['vegetationSha256'])
        verify(root, 'A_RegionalWind.wav', record['windSha256'])
    detail = record.get('detail')
    if detail is not None:
        required_inputs = {'detail/dmr.tif', 'detail/dmp.tif', 'detail/ortofoto-export.json', 'detail/ortofoto.jpg',
                           'detail/forest.geojson', 'detail/roads.geojson', 'detail/water.geojson'}
        if set(detail['inputs']) != required_inputs:
            raise ValueError('Incomplete LKCTRE detail source provenance')
        for path, entry in detail['inputs'].items():
            verify(root, path, entry['sha256'])
        verify(root, 'T_LKCTRE_Foliage.png', record['foliageTextureSha256'])
        if 'appearance' in detail:
            required = {'appearance/turf-color.jpg', 'appearance/turf-normal.jpg', 'appearance/turf-roughness.jpg',
                        'appearance/bark.jpg', 'appearance/turf-mask.png', 'appearance/land-cover.png'}
            if detail.get('distantCanopy'):
                required.update(('appearance/canopy-cover.png', 'appearance/canopy-normal.png'))
            if set(detail['appearance']) != required:
                raise ValueError('Incomplete close-range appearance sources')
            for path, entry in detail['appearance'].items():
                verify(root, path, entry['sha256'])
    if detail and 'transport' in detail:
        inputs = detail['transport']['inputs']
        if set(inputs) != {'network/silnice.geojson', 'network/polni-cesty.geojson', 'network/ulice.geojson'}:
            raise ValueError('Incomplete LKCTRE transport provenance')
        for path, entry in inputs.items():
            verify(root, path, entry['sha256'])
    if detail and 'buildings' in detail:
        buildings = detail['buildings']
        building_inputs = {'buildings/inspire-bu.gml', 'buildings/zabaged-buildings.geojson', 'buildings/dmp-ok.tif'}
        building_outputs = {'buildings/T_LKCTRE_Buildings.png', 'buildings/building-evidence.json'}
        if set(buildings['inputs']) != building_inputs or set(buildings['artifacts']) != building_outputs:
            raise ValueError('Incomplete LKCTRE building provenance')
        for path, entry in buildings['inputs'].items():
            verify(root, path, entry['sha256'])
        for path, checksum in buildings['artifacts'].items():
            verify(root, path, checksum)
        required_inputs.update(building_inputs)
    if detail and 'appearance' in detail:
        grass_lods = record['grassLods']
        if set(grass_lods) != {f'SM_LKCTRE_Grass_LOD{i}.fbx' for i in (1, 2)}:
            raise ValueError('Missing dedicated grass LOD exports')
        for path, checksum in grass_lods.items():
            verify(root, path, checksum)
    names = set()
    entries = []
    for entry in record['entries']:
        name = entry['name']
        if name in names or not name.startswith('SM_') or not name.replace('_', '').isalnum():
            raise ValueError('Invalid or duplicate mesh name: ' + name)
        names.add(name)
        bundled = entry.get('sourceRoot') == 'bundle'
        if bundled and (detail is None or entry['source'] not in required_inputs):
            raise ValueError('Unexpected bundled mesh source: ' + entry['source'])
        verify(root if bundled else package, entry['source'], entry['sourceSha256'])
        verify(root, name + '.fbx', entry['fbxSha256'])
        entries.append(dict(name=name, sourceSha256=entry['sourceSha256'],
                            fbxSha256=entry['fbxSha256'],
                            convertedArraySha256=digest(checked_file(root, name + '.npz'))))
    if not entries:
        raise ValueError('No source meshes')
    recipes = Path(recipes).resolve()
    recipe_names = ['prepare_sources.py', 'export_blender.py', 'audit_sources.py', 'author_world.py']
    if 'location' in record:
        recipe_names.append('region_profile.py')
    if 'vegetationSha256' in record:
        recipe_names.append('prepare_layers.py')
    if detail is not None:
        recipe_names.append('lkctre_detail.py')
        if 'appearance' in detail:
            recipe_names.extend(['lkctre_appearance.py', 'lkctre_land_cover.py', 'author_lkctre_appearance.py'])
        if 'transport' in detail:
            recipe_names.append('lkctre_roads.py')
        if 'buildings' in detail:
            recipe_names.append('lkctre_buildings.py')
            if detail['buildings'].get('appearanceRevision') == 2:
                recipe_names.append('lkctre_building_appearance.py')
        if detail.get('sceneCoverage', {}).get('cropRepresentation') == 'instanced-volumetric':
            recipe_names.append('lkctre_crop_meshes.py')
    recipe_hashes = {name: digest(checked_file(recipes, name)) for name in recipe_names}
    recipe_identity = hashlib.sha256(json.dumps(recipe_hashes, sort_keys=True).encode()).hexdigest()
    result = dict(schemaVersion='flying.world-source-audit.v1', status='pass',
                packageId=record['packageId'], manifestSha256=record['manifestSha256'],
                checkedInstalledMembers=len(manifest['files']), networkRequired=False,
                textureSha256=record['textureSha256'], imagerySha256=record['imagerySha256'],
                recipeSha256=recipe_identity, recipes=recipe_hashes, entries=entries)
    if 'location' in record:
        result['location'] = record['location']
    return result
