"""Save package-bound assets in the canonical Editor; no package selection defaults."""
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import sys

import unreal

PROJECT = Path(unreal.Paths.project_dir()).resolve()
ROOT = PROJECT.parent
SOURCES = Path(os.environ.get('FLYING_WORLD_SOURCE_BUNDLE', ROOT / '.forgemind-tmp/managed/world')).resolve()
OUTPUT = Path(os.environ.get('FLYING_WORLD_REPORT_DIR', ROOT / '.forgemind-tmp/world-integration')).resolve()
sys.path.insert(0, str(ROOT / 'Tools/WorldIntegration'))
from audit_sources import audit_sources
from author_lkctre_appearance import create_appearance_materials

assets = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
record = json.loads((SOURCES / 'sources.json').read_text())
is_preview = 'detail' in record
airport_id = record.get('location', {}).get('airportId', 'LKCTRE')
if not airport_id.isascii() or not airport_id.isalnum():
    raise ValueError('Invalid airport ID for an Unreal package path')
DESTINATION = '/Game/Flying/RegionalPreview/' + airport_id if is_preview else '/Game/Flying/Regional'


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def save(asset):
    require(assets.save_loaded_asset(asset, only_if_is_dirty=False), 'Asset save failed: ' + asset.get_path_name())
    require(unreal.load_asset(asset.get_path_name()) is not None, 'Saved asset cannot load')


def import_file(filename, name, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property('filename', str(SOURCES / filename))
    task.set_editor_property('destination_path', DESTINATION)
    task.set_editor_property('destination_name', name)
    task.set_editor_property('automated', True)
    task.set_editor_property('replace_existing', True)
    task.set_editor_property('save', True)
    if options:
        task.set_editor_property('factory', unreal.FbxFactory())
        task.set_editor_property('options', options)
    tools.import_asset_tasks([task])
    target = DESTINATION + '/' + name + '.' + name
    result = next((asset for asset in task.get_objects() if asset.get_path_name() == target), None)
    require(result is not None, 'Importer did not produce ' + target + ' from ' + filename)
    return result


def current_import(filename, name, checksum, options=None):
    path = DESTINATION + '/' + name
    result = unreal.load_asset(path) if assets.does_asset_exist(path) else None
    if result is None or assets.get_metadata_tag(result, 'Flying.ImportSha256') != checksum:
        result = import_file(filename, name, options)
    return result


def verify_imagery_uv(mesh, detailed):
    description = mesh.get_static_mesh_description(0)
    require(description is not None and mesh.get_num_tex_coords(0) >= 1, 'Mesh has no UV0: ' + mesh.get_name())
    points = []
    count = description.get_vertex_instance_count()
    for i in range(0, count, max(1, count // 256)):
        element = unreal.VertexInstanceID(i)
        if description.is_vertex_instance_valid(element):
            value = description.get_vertex_instance_uv(element, 0)
            points.append((value.x, value.y))
    require(points and all(math.isfinite(value) for point in points for value in point), 'Invalid UV0: ' + mesh.get_name())
    low = [min(values) for values in zip(*points)]
    high = [max(values) for values in zip(*points)]
    margin = .001 if detailed else 1
    require(all(-margin <= x <= 1 + margin for x in low + high)
            and all(b - a > .00001 for a, b in zip(low, high)), 'Invalid UV0 extent: ' + mesh.get_name())
    return dict(minimum=low, maximum=high, samples=len(points))


require(PROJECT.name == 'unreal' and (PROJECT / 'Flying.uproject').is_file(), 'Wrong project')
require(SOURCES.is_relative_to(ROOT) and OUTPUT.is_relative_to(ROOT), 'World authoring paths must be local to the checkout')
require(assets.does_directory_exist(DESTINATION) or assets.make_directory(DESTINATION), 'Cannot create asset directory')
audit = audit_sources(SOURCES, ROOT / 'Tools/WorldIntegration')
version = unreal.SystemLibrary.get_engine_version().split('-')[0]
major, minor, patch = map(int, version.split('.')[:3])
require(major == 5 and minor == 8 and patch >= 2, 'Requires UE 5.8.x patch >=2')
preflight = json.loads((OUTPUT / 'preflight.json').read_text())
require(Path(preflight['checkout']) == ROOT and preflight['status'] == 'pass', 'Current checkout preflight missing')
age = datetime.datetime.now(datetime.timezone.utc) - datetime.datetime.fromisoformat(preflight['recordedAtUtc'].replace('Z', '+00:00'))
require(0 <= age.total_seconds() <= 1800, 'Preflight is stale; run it in this authoring session')
require(preflight['installedPackage']['manifestSha256'] == audit['manifestSha256'], 'Preflight package differs from audited sources')
levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
require(levels.load_level('/Game/Flying/Maps/FlyingStartup'), 'Canonical startup cannot open')
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.SystemLibrary.execute_console_command(world, 'Interchange.FeatureFlags.Import.FBX 0')
texture = current_import('T_RegionalOrtofoto.png', 'T_RegionalOrtofoto', audit['textureSha256'])
assets.set_metadata_tag(texture, 'Flying.SourceSha256', audit['imagerySha256'])
assets.set_metadata_tag(texture, 'Flying.ImportSha256', audit['textureSha256'])
save(texture)
material_path = DESTINATION + '/M_RegionalOrtofoto'
material_existed = assets.does_asset_exist(material_path)
material = unreal.load_asset(material_path) if material_existed else tools.create_asset(
    'M_RegionalOrtofoto', DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
if not material_existed:
    unreal.MaterialEditingLibrary.delete_all_material_expressions(material)
    sample = unreal.MaterialEditingLibrary.create_material_expression(material, unreal.MaterialExpressionTextureSample)
    sample.set_editor_property('texture', texture)
    sample.set_editor_property('sampler_source', unreal.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS)
    require(unreal.MaterialEditingLibrary.connect_material_property(sample, 'RGB', unreal.MaterialProperty.MP_BASE_COLOR), 'Texture material binding failed')
    roughness = unreal.MaterialEditingLibrary.create_material_expression(material, unreal.MaterialExpressionConstant)
    roughness.set_editor_property('r', 0.92)
    unreal.MaterialEditingLibrary.connect_material_property(roughness, '', unreal.MaterialProperty.MP_ROUGHNESS)
    material.set_editor_property('two_sided', True)
    unreal.MaterialEditingLibrary.recompile_material(material)
    save(material)
# New thematic materials are authored once; reentry never destroys rooted expressions.
def solid_material(name, color, roughness_value):
    path = DESTINATION + '/' + name
    if assets.does_asset_exist(path):
        return unreal.load_asset(path)
    result = tools.create_asset(name, DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
    color_node = unreal.MaterialEditingLibrary.create_material_expression(result, unreal.MaterialExpressionConstant3Vector)
    color_node.set_editor_property('constant', unreal.LinearColor(*color))
    unreal.MaterialEditingLibrary.connect_material_property(color_node, '', unreal.MaterialProperty.MP_BASE_COLOR)
    rough = unreal.MaterialEditingLibrary.create_material_expression(result, unreal.MaterialExpressionConstant)
    rough.set_editor_property('r', roughness_value)
    unreal.MaterialEditingLibrary.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
    unreal.MaterialEditingLibrary.recompile_material(result)
    save(result)
    return result

thematic_materials = dict(water=solid_material('M_RegionalWater', (0.035, 0.095, 0.12, 1), 0.18),
                          roads=material,
                          forest=solid_material('M_RegionalCanopy', (0.085, 0.17, 0.045, 1), 0.88))
edit = unreal.MaterialEditingLibrary
instanced_mesh = unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES
extra_artifacts = []
terrain_material = material
coverage = record.get('detail', {}).get('sceneCoverage', {})
crop_counts = coverage.get('cropInstances', {})
crop_roles = {f'pilot-{species}': species for species in crop_counts}
buildings = record.get('detail', {}).get('buildings')
if buildings and buildings['renderedBuildings']:
    atlas_file = 'buildings/T_LKCTRE_Buildings.png'
    checksum = buildings['artifacts'][atlas_file]
    atlas = current_import(atlas_file, 'T_LKCTRE_Buildings', checksum)
    assets.set_metadata_tag(atlas, 'Flying.ImportSha256', checksum)
    save(atlas)
    building_name = 'M_LKCTRE_Buildings_' + checksum[:12]
    building_path = DESTINATION + '/' + building_name
    building_material = unreal.load_asset(building_path) if assets.does_asset_exist(building_path) else None
    if building_material is None:
        building_material = tools.create_asset(building_name, DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
    if assets.get_metadata_tag(building_material, 'Flying.BuildingAtlasSha256') != checksum:
        edit.delete_all_material_expressions(building_material)
        sample = edit.create_material_expression(building_material, unreal.MaterialExpressionTextureSample)
        sample.set_editor_property('texture', atlas)
        require(edit.connect_material_property(sample, 'RGB', unreal.MaterialProperty.MP_BASE_COLOR),
                'Building atlas binding failed')
        rough = edit.create_material_expression(building_material, unreal.MaterialExpressionConstant)
        rough.set_editor_property('r', .86)
        edit.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
        edit.recompile_material(building_material)
        assets.set_metadata_tag(building_material, 'Flying.BuildingAtlasSha256', checksum)
        save(building_material)
    thematic_materials['pilot-buildings'] = building_material
    extra_artifacts.extend([atlas, building_material])
if 'detail' in record:
    foliage = current_import('T_LKCTRE_Foliage.png', 'T_LKCTRE_Foliage', record['foliageTextureSha256'])
    assets.set_metadata_tag(foliage, 'Flying.ImportSha256', record['foliageTextureSha256'])
    save(foliage)
    appearance = record['detail'].get('appearance')
    if appearance:
        terrain_material, foliage_materials, look_artifacts = create_appearance_materials(
            appearance, foliage, current_import, require, save, assets, tools, DESTINATION,
            plant_crops=bool(coverage.get('cropSpecies')), spatial_crops=bool(crop_roles),
            distant_canopy=record['detail'].get('distantCanopy'))
        extra_artifacts.extend([foliage, *look_artifacts])
        thematic_materials.update(foliage_materials)
    else:
        foliage_path = DESTINATION + '/M_LKCTRE_Foliage'
        if assets.does_asset_exist(foliage_path):
            foliage_material = unreal.load_asset(foliage_path)
        else:
            foliage_material = tools.create_asset('M_LKCTRE_Foliage', DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
            sample = edit.create_material_expression(foliage_material, unreal.MaterialExpressionTextureSample)
            sample.set_editor_property('texture', foliage)
            require(edit.connect_material_property(sample, 'RGB', unreal.MaterialProperty.MP_BASE_COLOR),
                    'Foliage texture connected incorrectly')
            rough = edit.create_material_expression(foliage_material, unreal.MaterialExpressionConstant)
            rough.set_editor_property('r', .92)
            edit.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
            foliage_material.set_editor_property('two_sided', True)
        edit.set_base_material_usage(foliage_material, instanced_mesh, True)
        edit.recompile_material(foliage_material)
        save(foliage_material)
        thematic_materials.update({'pilot-tree': foliage_material, 'pilot-grass': foliage_material,
                                   'pilot-crop': foliage_material})
        extra_artifacts.extend([foliage, foliage_material])
else:
    forest_material = thematic_materials['forest']
    edit.set_base_material_usage(forest_material, instanced_mesh, True)
    edit.recompile_material(forest_material)
    save(forest_material)
meshes = []
canopy_mesh = None
grass_mesh = None
crop_meshes = {}
measurements = []
mesh_subsystem = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
for entry in record['entries']:
    options = unreal.FbxImportUI()
    options.set_editor_property('import_mesh', True)
    options.set_editor_property('import_materials', False)
    options.set_editor_property('import_textures', False)
    options.set_editor_property('import_as_skeletal', False)
    options.set_editor_property('automated_import_should_detect_type', False)
    options.set_editor_property('mesh_type_to_import', unreal.FBXImportType.FBXIT_STATIC_MESH)
    data = options.get_editor_property('static_mesh_import_data')
    data.set_editor_property('convert_scene', False)
    data.set_editor_property('convert_scene_unit', False)
    data.set_editor_property('combine_meshes', True)
    data.set_editor_property('generate_lightmap_u_vs', False)
    data.set_editor_property('auto_generate_collision', False)
    mesh = current_import(entry['name'] + '.fbx', entry['name'], entry['fbxSha256'], options)
    mount = terrain_material if entry['name'] in ('SM_Terrain_LKCTRE_Detail', 'SM_Runway_LKCTRE') else material
    material_kind = entry.get('material')
    crop_species = crop_roles.get(material_kind)
    mesh.set_material(0, thematic_materials.get('pilot-crop' if crop_species else material_kind, mount))
    assets.set_metadata_tag(mesh, 'Flying.ManifestSha256', audit['manifestSha256'])
    assets.set_metadata_tag(mesh, 'Flying.SourceSha256', entry['sourceSha256'])
    assets.set_metadata_tag(mesh, 'Flying.ImportSha256', entry['fbxSha256'])
    assets.set_metadata_tag(mesh, 'Flying.RecipeSha256', audit['recipeSha256'])
    lod_settings = None
    if entry['name'] == 'SM_Terrain_LKCTRE_Detail':
        lod_settings = [(1.0, 1.0), (0.25, 0.72), (0.0625, 0.33)]
    elif material_kind in ('forest', 'pilot-tree'):
        lod_settings = [(1.0, 1.0), (0.6, 0.3), (0.3, 0.08)]
    elif crop_species:
        lod_settings = [(1.0, 1.0), (0.58, 0.09), (0.26, 0.028)]
    elif record.get('detail', {}).get('appearance') and material_kind == 'pilot-crop':
        lod_settings = [(1.0, 1.0), (0.43, 0.30)]
    if lod_settings:
        options = unreal.StaticMeshReductionOptions()
        options.set_editor_property('auto_compute_lod_screen_size', False)
        settings = []
        for percent, screen in lod_settings:
            setting = unreal.StaticMeshReductionSettings()
            setting.set_editor_property('percent_triangles', percent)
            setting.set_editor_property('screen_size', screen)
            settings.append(setting)
        options.set_editor_property('reduction_settings', settings)
        require(mesh_subsystem.set_lods(mesh, options) == len(lod_settings), 'LOD generation failed: ' + entry['name'])
    if material_kind == 'pilot-grass' and record.get('grassLods'):
        for index in (1, 2):
            target = SOURCES / f'{entry["name"]}_LOD{index}.fbx'
            require(mesh_subsystem.import_lod(mesh, index, str(target)) == index,
                    'Dedicated grass LOD import failed: ' + str(target))
        mesh_subsystem.set_lod_screen_sizes(mesh, [1.0, .045, .018])
        require(mesh_subsystem.get_lod_count(mesh) == 3, 'Expected three distinct grass LODs')
    body = mesh.get_editor_property('body_setup')
    if body:
        body.set_editor_property('collision_trace_flag', unreal.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    bounds = mesh.get_bounds()
    actual_min = bounds.origin - bounds.box_extent
    actual_max = bounds.origin + bounds.box_extent
    expected_min = entry['boundsMinCm']
    expected_max = entry['boundsMaxCm']
    actual = [actual_min.x, actual_min.y, actual_min.z, actual_max.x, actual_max.y, actual_max.z]
    expected = expected_min + expected_max
    error = max(abs(value - expected_value) for value, expected_value in zip(actual, expected)) / 100.0
    require(error <= 0.01, 'Imported mesh axes/units/bounds mismatch: ' + entry['name'] + ' ' + str(actual) + ' != ' + str(expected))
    imagery_uv = verify_imagery_uv(mesh, 'detail' in record) if material_kind in (None, 'roads') else None
    save(mesh)
    require(assets.get_metadata_tag(mesh, 'Flying.RecipeSha256') == audit['recipeSha256'], 'Saved source audit metadata missing')
    if material_kind in ('forest', 'pilot-tree'):
        canopy_mesh = mesh
    elif material_kind == 'pilot-grass':
        grass_mesh = mesh
    elif crop_species:
        require(crop_species not in crop_meshes, 'Duplicate crop geometry: ' + crop_species)
        crop_meshes[crop_species] = mesh
    else:
        meshes.append(mesh)
    lod_count = mesh_subsystem.get_lod_count(mesh)
    measurement = dict(mesh=mesh.get_path_name(), boundsMaxErrorM=error, lodCount=lod_count, imageryUv=imagery_uv,
                           material=mesh.get_material(0).get_name())
    if (entry['name'] == 'SM_Terrain_LKCTRE_Detail' or crop_species
            or (record.get('detail', {}).get('appearance') and material_kind in ('pilot-tree', 'pilot-grass', 'pilot-crop'))):
        measurement['lodTriangles'] = [mesh.get_num_triangles(lod) for lod in range(lod_count)]
    measurements.append(measurement)
factory = unreal.DataAssetFactory()
factory.set_editor_property('data_asset_class', unreal.FlyingRegionalWorldAssets)
asset_path = DESTINATION + '/DA_RegionalWorld'
bundle = unreal.load_asset(asset_path) if assets.does_asset_exist(asset_path) else tools.create_asset(
    'DA_RegionalWorld', DESTINATION, unreal.FlyingRegionalWorldAssets, factory)
bundle.set_editor_property('package_id', record['packageId'])
bundle.set_editor_property('manifest_sha256', record['manifestSha256'])
bundle.set_editor_property('origin_longitude_latitude_height', unreal.Vector(*record['originLongitudeLatitudeHeight']))
bundle.set_editor_property('meshes', meshes)
vegetation = json.loads((SOURCES / 'vegetation.json').read_text(encoding='utf-8'))
def instance_transforms(instances):
    return [unreal.Transform(location=unreal.Vector(*entry['positionCm']),
                             rotation=unreal.Rotator(yaw=entry['yawDegrees']),
                             scale=unreal.Vector(*entry['scale'])) for entry in instances]


transforms = instance_transforms(vegetation['instances'])
grass_transforms = instance_transforms(vegetation.get('grass', []))
bundle.set_editor_property('vegetation_mesh', canopy_mesh)
bundle.set_editor_property('vegetation_instances', transforms)
bundle.set_editor_property('grass_mesh', grass_mesh)
bundle.set_editor_property('grass_instances', grass_transforms)
crop_batches = []
crop_payload = vegetation.get('crops', {})
require(set(crop_payload) == set(crop_meshes) == set(crop_counts), 'Incomplete crop geometry or placements')
for species, placements in crop_payload.items():
    require(len(placements) == crop_counts[species], 'Unexpected crop placement count for ' + species)
    batch = unreal.FlyingRegionalCropBatch()
    batch.set_editor_property('species', unreal.Name(species))
    batch.set_editor_property('mesh', crop_meshes[species])
    batch.set_editor_property('instances', [
        unreal.Transform(location=unreal.Vector(x, y, z), rotation=unreal.Rotator(yaw=yaw),
                         scale=unreal.Vector(sx, sy, sz))
        for x, y, z, yaw, sx, sy, sz in placements
    ])
    crop_batches.append(batch)
bundle.set_editor_property('crop_batches', crop_batches)
wind = import_file('A_RegionalWind.wav', 'A_RegionalWind')
wind.set_editor_property('looping', True)
save(wind)
bundle.set_editor_property('wind_sound', wind)
assets.set_metadata_tag(bundle, 'Flying.ManifestSha256', audit['manifestSha256'])
assets.set_metadata_tag(bundle, 'Flying.RecipeSha256', audit['recipeSha256'])
save(bundle)
actor_subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actor = actor_subsystem.spawn_actor_from_class(unreal.FlyingRegionalWorld, unreal.Vector())
actor.set_editor_property('assets', bundle)
require(not actor.synchronize_selected_package(), 'Must not render with no shared selection')
package = preflight['installedPackage']
api = unreal.FlyingInstalledPackageLibrary

def selected(result):
    # Unreal exposes the bool return and out-diagnostic as a Python tuple.
    return bool(result[0] if isinstance(result, tuple) else result)

require(selected(api.select_installed_package(package['dataRoot'], package['relativePackage'], package['manifestSha256'])),
        'Shared package selection failed')
require(actor.synchronize_selected_package(), str(actor.get_editor_property('diagnostic')))
require(actor.get_loaded_mesh_count() == len(meshes), 'Incomplete package rendering')
require(actor.get_vegetation_instance_count() == len(transforms), 'Incomplete authored instancing')
require(actor.get_grass_instance_count() == len(grass_transforms), 'Incomplete grass instancing')
for name, count in crop_counts.items():
    require(actor.get_crop_instance_count(unreal.Name(name)) == count, 'Incomplete crop instancing: ' + name)
if is_preview:
    # Detail bundles are explicitly chosen in PIE and live outside the runtime registry search.
    chosen = unreal.load_asset(asset_path)
    require(chosen and chosen.get_path_name() == bundle.get_path_name(), 'Saved preview bundle cannot be resolved')
    actor.set_editor_property('assets', chosen)
else:
    actor.set_editor_property('assets', None)
require(actor.synchronize_selected_package(), 'Saved bundle lookup failed')
require(actor.get_vegetation_instance_count() == len(transforms), 'Registry lookup dropped instancing')
require(actor.get_grass_instance_count() == len(grass_transforms), 'Registry lookup dropped grass instancing')
for name, count in crop_counts.items():
    require(actor.get_crop_instance_count(unreal.Name(name)) == count, 'Registry lookup dropped crop instancing: ' + name)
actor.set_dusk(True)
actor.set_dusk(False)
require(selected(api.select_installed_package(str(Path(package['dataRoot']).parent),
        Path(package['dataRoot']).name + '/' + package['relativePackage'], package['manifestSha256'])), 'Relocated selection failed')
require(actor.synchronize_selected_package(), 'Rendering did not follow relocated data root')
loaded_crops = {name: actor.get_crop_instance_count(unreal.Name(name)) for name in crop_counts}
require(loaded_crops == crop_counts, 'Relocated data root dropped crop instancing')
actor_subsystem.destroy_actor(actor)
authored = [bundle, texture, material, wind, *meshes, *crop_meshes.values(), canopy_mesh, *extra_artifacts]
if grass_mesh:
    authored.append(grass_mesh)
else:
    authored.extend([thematic_materials['forest'], thematic_materials['water']])
files = sorted(PROJECT / 'Content' / DESTINATION.removeprefix('/Game/') / (asset.get_name() + '.uasset') for asset in authored)
report = dict(schemaVersion='flying.world-authoring.v1', status='checkpoint',
              recordedAtUtc=datetime.datetime.now(datetime.timezone.utc).isoformat(), engine=version,
              packageId=record['packageId'], manifestSha256=record['manifestSha256'],
              savedMeshCount=len(record['entries']), loadedMeshCount=len(meshes), importedBounds=measurements,
              vegetationInstanceCount=len(transforms), grassInstanceCount=len(grass_transforms),
              registrySelectionBound=not is_preview, previewSelectionBound=is_preview, assetRoot=DESTINATION,
              thematicLayers=record['thematicLayers'],
              sourceAuditSha256=hashlib.sha256((json.dumps(audit, indent=2) + '\n').encode()).hexdigest(),
              recipeSha256=audit['recipeSha256'],
              unselectedRejected=True, sharedSelectionBound=True, relocatedRootBound=True,
              artifacts=[dict(path=str(path.relative_to(ROOT)).replace('\\', '/'),
                              sha256=hashlib.sha256(path.read_bytes()).hexdigest(), sizeBytes=path.stat().st_size)
                         for path in files],
              limitations=['Editor asset/save/load and package binding only; no Shipping visual acceptance',
                           'Runtime terrain/contact sampling, origin-shift trace and performance gates remain mandatory',
                           ('Building roofs are inferred from DMP OK; facade finishes are illustrative; '
                            'landmarks and verified-height critical obstacles lack installed authoritative sources'
                            if buildings else
                            'Buildings, landmarks and verified-height critical obstacles lack installed authoritative sources'),
                           'Only vegetation has reduced distance LOD; contact surfaces retain full resolution',
                           'Fog/wind/dusk are integrated; precipitation particles and Shipping inspection remain required'])
if 'detail' in record:
    report['detail'] = record['detail']
if 'location' in record:
    report['location'] = record['location']
if loaded_crops:
    report['cropInstanceCount'] = loaded_crops
(OUTPUT / 'source-audit.json').write_text(json.dumps(audit, indent=2) + '\n', encoding='utf-8')
(OUTPUT / 'authoring.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
unreal.log('WORLD_AUTHORING_CHECKPOINT_SAVED')
