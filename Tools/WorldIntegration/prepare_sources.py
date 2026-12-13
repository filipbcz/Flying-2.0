"""Convert only installed, hash-verified regional authorities; never acquire data."""
import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path

import numpy as np
import pyproj
import rasterio

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'Tools/data_pipeline'))
from build_regional import official_transform
from region_profile import DEFAULT_PROFILE_PATH, RegionProfile


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def imagery_uv(position_wgs84, raster_crs, affine, width, height, projected5514=None):
    if raster_crs is None:
        raise ValueError('Orthophoto has no coordinate reference system')
    if projected5514 is not None and pyproj.CRS.from_user_input(raster_crs).to_epsg() == 5514:
        east, north = projected5514[:, :2].T
    else:
        lon, lat = position_wgs84[:, :2].T
        east, north = pyproj.Transformer.from_crs(4326, raster_crs, always_xy=True).transform(lon, lat, errcheck=True)
    column, row = (~affine) * (east, north)
    uv = np.column_stack((column / width, 1.0 - row / height))
    if not np.isfinite(uv).all() or np.max(np.abs(uv)) > 2:
        raise ValueError('Orthophoto UV is incompatible with imagery coverage')
    return uv


def prepare(package, output, detail=None, profile=None):
    package = package.resolve()
    manifest = json.loads((package / 'install-manifest.json').read_text())
    for relative, expected in manifest['files'].items():
        member = (package / relative).resolve()
        assert member.is_relative_to(package) and digest(member) == expected, relative
    output.mkdir(parents=True, exist_ok=True)
    airports = json.loads((package / 'airports.json').read_text(encoding='utf-8-sig'))['aerodromes']
    origin = airports[0]['referencePointWgs84']
    if detail is not None and profile is None:
        profile = RegionProfile(DEFAULT_PROFILE_PATH)
    selected_id = profile.airport_id if profile is not None else airports[0]['id']
    matching = [airport for airport in airports if airport['id'] == selected_id]
    if len(matching) != 1:
        raise ValueError(f'Expected exactly one installed airport with id {selected_id}')
    airport = matching[0]['referencePointWgs84']
    longitude, latitude, height = origin['lonDeg'], origin['latDeg'], origin['elevationM']
    transform = official_transform(package / 'grids')
    ecef = pyproj.Transformer.from_crs('EPSG:4979', 'EPSG:4978', always_xy=True)
    origin_ecef = np.array(ecef.transform(longitude, latitude, height))
    latitude_rad, longitude_rad = np.radians([latitude, longitude])
    east_axis = [-np.sin(longitude_rad), np.cos(longitude_rad), 0]
    north_axis = [-np.sin(latitude_rad) * np.cos(longitude_rad),
                  -np.sin(latitude_rad) * np.sin(longitude_rad), np.cos(latitude_rad)]
    up_axis = [np.cos(latitude_rad) * np.cos(longitude_rad),
               np.cos(latitude_rad) * np.sin(longitude_rad), np.sin(latitude_rad)]
    rotation = np.array([east_axis, -np.array(north_axis), up_axis])

    def local_coordinates(positions):
        cartesian = np.column_stack(ecef.transform(*positions.T))
        return (cartesian - origin_ecef) @ rotation.T * 100.0

    imagery = package / 'generated/imagery/ortofoto-mips.tif'
    if profile is not None:
        from lkctre_detail import load_detail
        inputs = profile.source_directory(detail)
        detail = load_detail(inputs, output, airport['lonDeg'], airport['latDeg'], profile)
        if (inputs / 'buildings/buildings.json').is_file():
            from lkctre_buildings import load_buildings
            detail['buildings'] = load_buildings(inputs, output, profile, detail['transform'], detail['dem'].shape)
        imagery = detail['imagery']
    with rasterio.open(imagery) as image:
        affine = image.transform
        raster_crs = image.crs
        image_width, image_height = image.width, image.height
        with rasterio.open(output / 'T_RegionalOrtofoto.png', 'w', driver='PNG', width=image.width, height=image.height, count=3, dtype='uint8') as destination:
            destination.write(image.read([1, 2, 3]))
    entries = []
    largest_error = 0.0
    for source in sorted((package / 'generated/terrain').glob('*/lod0.npz')) if detail is None else []:
        with np.load(source, allow_pickle=False) as tile:
            projected = tile['mesh_vertices_east_north_baltic_m']
            geodetic = np.column_stack(transform.transform(*projected.T))
            vertices = local_coordinates(geodetic)
            quantized = vertices.astype('float32')
            error = float(np.max(np.linalg.norm(vertices - quantized, axis=1))) / 100.0
            largest_error = max(largest_error, error)
            uv = imagery_uv(geodetic, raster_crs, affine, image_width, image_height, projected)
            name = 'SM_Terrain_' + source.parent.name.replace('-', '_')
            target = output / (name + '.npz')
            np.savez_compressed(target, vertices_cm=quantized, triangles=tile['mesh_triangles'], uv=uv)
            entries.append(dict(name=name, source=str(source.relative_to(package)).replace('\\', '/'),
                                sourceSha256=digest(source), vertices=len(vertices),
                                triangles=len(tile['mesh_triangles']), quantizationMaxM=error,
                                boundsMinCm=quantized.min(axis=0).tolist(),
                                boundsMaxCm=quantized.max(axis=0).tolist()))
    if detail is not None:
        from lkctre_detail import terrain_mesh, pilot_vegetation, terrain_points
        projected, triangles = terrain_mesh(detail)
        positions_wgs84 = np.column_stack(transform.transform(*projected.T, errcheck=True))
        vertices = local_coordinates(positions_wgs84)
        quantized = vertices.astype('float32')
        largest_error = float(np.max(np.linalg.norm(vertices - quantized, axis=1))) / 100.0
        uv = imagery_uv(positions_wgs84, raster_crs, affine, image_width, image_height, projected)
        if np.any((uv < 0) | (uv > 1)):
            raise ValueError('Detailed terrain falls outside its orthophoto')
        name = 'SM_Terrain_LKCTRE_Detail'
        np.savez_compressed(output / (name + '.npz'), vertices_cm=quantized, triangles=triangles, uv=uv)
        entries.append(dict(name=name, source='detail/dmr.tif', sourceRoot='bundle',
                            sourceSha256=digest(output / 'detail/dmr.tif'), vertices=len(vertices),
                            triangles=len(triangles), quantizationMaxM=largest_error,
                            boundsMinCm=quantized.min(axis=0).tolist(), boundsMaxCm=quantized.max(axis=0).tolist()))
    if profile is not None:
        runway_source = profile.runway_source(manifest)
    else:
        runway_source = 'surfaces/LKCTRE-RWY-15-33.json'
    surface_path = package / runway_source
    surface = json.loads(surface_path.read_text())
    positions = np.array([[vertex['positionWgs84'][key] for key in ['lonDeg', 'latDeg', 'elevationM']]
                          for vertex in surface['visualMesh']['vertices']])
    vertices = local_coordinates(positions).astype('float32')
    mesh = surface['visualMesh']
    indices = mesh.get('indices', mesh.get('triangles'))
    assert indices is not None, list(mesh)
    name = 'SM_Runway_LKCTRE'
    runway = np.column_stack(transform.transform(*positions.T, direction=pyproj.enums.TransformDirection.INVERSE,
                                                  errcheck=True))
    runway_uv = imagery_uv(positions, raster_crs, affine, image_width, image_height, runway)
    np.savez_compressed(output / (name + '.npz'), vertices_cm=vertices,
                        triangles=np.array(indices).reshape(-1, 3), uv=runway_uv)
    entries.append(dict(name=name, source=runway_source, sourceSha256=digest(surface_path),
                        vertices=len(vertices), triangles=len(indices) // 3,
                        boundsMinCm=vertices.min(axis=0).tolist(), boundsMaxCm=vertices.max(axis=0).tolist()))
    if detail is not None:
        if np.any((runway_uv < 0) | (runway_uv > 1)):
            raise ValueError('The detailed area must contain the entire runway')
        pilot_vegetation(detail, output, projected, quantized, uv, runway, entries)
        if detail.get('buildings'):
            from lkctre_buildings import author_buildings

            def ground_heights(points):
                return terrain_points(points, detail['transform'], projected.reshape(*detail['dem'].shape, 3))[:, 2]

            def building_local(positions5514):
                geodetic = np.column_stack(transform.transform(*positions5514.T, errcheck=True))
                return local_coordinates(geodetic)

            detail['report']['buildings'] = author_buildings(detail['buildings'], output, entries,
                                                             ground_heights, building_local, detail['roadLines'])
    shutil.copyfile(imagery, output / 'ortofoto.tif')
    shutil.copyfile(package / 'terrain-source-lineage.json', output / 'terrain-source-lineage.json')
    shutil.copyfile(package / 'install-manifest.json', output / 'install-manifest.json')
    record = dict(schemaVersion='flying.world-sources.v1', packageId=manifest['regionId'],
                  manifestSha256=digest(package / 'install-manifest.json'),
                  originLongitudeLatitudeHeight=[longitude, latitude, height],
                  coordinateFrame='package-local East South Up centimeters',
                  transform=transform.definition, networkRequired=False,
                  imagerySha256=digest(output / 'ortofoto.tif'), entries=entries,
                  terrainVertexQuantizationMaxM=largest_error,
                  scope='Private source-derived terrain checkpoint; not distribution clearance or runtime surface acceptance')
    if detail is not None:
        record['detail'] = detail['report']
        profile_file = output / 'region-profile.json'
        if profile.path != profile_file.resolve():
            shutil.copyfile(profile.path, profile_file)
        record['location'] = dict(airportId=selected_id, runwaySource=runway_source,
                                  profileSha256=digest(profile_file))
    assert largest_error <= 0.001
    (output / 'sources.json').write_text(json.dumps(record, indent=2) + '\n')
    print(json.dumps(dict(meshes=len(entries), terrainVertexQuantizationMaxM=largest_error)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('package', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--profile', type=Path, help='Regional preview profile JSON with projected bounds')
    source = parser.add_mutually_exclusive_group()
    source.add_argument('--detail-inputs', type=Path, help='Override the source directory in the profile')
    source.add_argument('--lkctre-detail', type=Path, help='Compatibility option for existing LKCTRE inputs')
    arguments = parser.parse_args()
    if arguments.detail_inputs and not arguments.profile:
        parser.error('--detail-inputs requires --profile')
    if arguments.profile and arguments.lkctre_detail:
        parser.error('--profile cannot be combined with --lkctre-detail')
    profile = RegionProfile(arguments.profile) if arguments.profile else None
    prepare(arguments.package, arguments.output, arguments.detail_inputs or arguments.lkctre_detail, profile)
