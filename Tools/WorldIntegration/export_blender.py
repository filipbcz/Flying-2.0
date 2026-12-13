"""Offline deterministic geometry export using the probed Blender Python runtime."""
import hashlib
import json
import sys
from pathlib import Path

import bpy
import numpy as np

root = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
record = json.loads((root / 'sources.json').read_text())
bpy.ops.object.select_all(action='SELECT')
bpy.ops.object.delete(use_global=False)
def export_mesh(name, vertices_cm, triangles, uv):
    vertices = vertices_cm * np.array([0.01, -0.01, 0.01], dtype='float32')
    triangles = triangles.astype('int32')
    cross = np.cross(vertices[triangles[:, 1]] - vertices[triangles[:, 0]],
                     vertices[triangles[:, 2]] - vertices[triangles[:, 0]])
    # Building walls and roofs already use a consistent outward winding.
    if name != 'SM_LKCTRE_Buildings' and np.median(cross[:, 2]) < 0:
        triangles = triangles[:, [0, 2, 1]]
    mesh = bpy.data.meshes.new(name)
    mesh.vertices.add(len(vertices))
    mesh.vertices.foreach_set('co', vertices.ravel())
    mesh.loops.add(triangles.size)
    mesh.loops.foreach_set('vertex_index', triangles.ravel())
    mesh.polygons.add(len(triangles))
    mesh.polygons.foreach_set('loop_start', np.arange(0, triangles.size, 3, dtype='int32'))
    mesh.polygons.foreach_set('loop_total', np.full(len(triangles), 3, dtype='int32'))
    corner_uv = uv[triangles.ravel()].astype('float32')
    if not np.isfinite(corner_uv).all() or np.max(np.abs(corner_uv)) > 2:
        raise ValueError('Invalid source UVs: ' + name)
    uv_layer = mesh.uv_layers.new(name='Ortofoto')
    uv_layer.uv.foreach_set('vector', corner_uv.ravel())
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    destination = root / (name + '.fbx')
    bpy.ops.export_scene.fbx(filepath=str(destination), use_selection=True, object_types={'MESH'},
                             axis_forward='Y', axis_up='Z', use_space_transform=False,
                             bake_space_transform=False, apply_unit_scale=False,
                             global_scale=1.0, use_mesh_modifiers=False, add_leaf_bones=False)
    bpy.data.objects.remove(obj, do_unlink=True)
    bpy.data.meshes.remove(mesh)
    print('EXPORTED', name, flush=True)
    return hashlib.sha256(destination.read_bytes()).hexdigest()


def export_grass_lods():
    path = root / 'SM_LKCTRE_Grass.npz'
    with np.load(path, allow_pickle=False) as data:
        vertices, uv = data['vertices_cm'], data['uv']
        if vertices.shape != (21 * 7, 3) or data['triangles'].shape != (105, 3):
            raise ValueError('Unexpected LKCTRE blade topology for explicit LODs')
    results = {}
    variants = [
        (1, np.arange(0, 21, 2), [0, 1, 4, 5, 6], [[0, 1, 2], [1, 3, 2], [2, 3, 4]]),
        (2, np.arange(1, 21, 4), [0, 1, 6], [[0, 1, 2]]),
    ]
    for level, blades, points, faces in variants:
        indices = blades[:, None] * 7 + np.array(points)[None, :]
        triangles = (np.arange(len(blades))[:, None, None] * len(points) + faces).reshape(-1, 3)
        name = f'SM_LKCTRE_Grass_LOD{level}'
        results[name + '.fbx'] = export_mesh(name, vertices[indices.ravel()], triangles, uv[indices.ravel()])
    record['grassLods'] = results


if '--grass-lods' in sys.argv:
    if 'appearance' not in record.get('detail', {}):
        raise ValueError('Explicit grass LODs require the current LKCTRE pilot')
    export_grass_lods()
else:
    for entry in record['entries']:
        name = entry['name']
        if '--thematic' in sys.argv and name.startswith(('SM_Terrain_', 'SM_Runway_')):
            continue
        if '--only' in sys.argv and name != sys.argv[sys.argv.index('--only') + 1]:
            continue
        with np.load(root / (name + '.npz'), allow_pickle=False) as payload:
            entry['fbxSha256'] = export_mesh(name, payload['vertices_cm'], payload['triangles'], payload['uv'])
    if 'appearance' in record.get('detail', {}) and ('--only' not in sys.argv or 'SM_LKCTRE_Grass' in sys.argv):
        export_grass_lods()
record['blenderVersion'] = bpy.app.version_string
record['textureSha256'] = hashlib.sha256((root / 'T_RegionalOrtofoto.png').read_bytes()).hexdigest()
(root / 'sources.json').write_text(json.dumps(record, indent=2) + '\n')
print('WORLD_EXPORT_PASS', flush=True)
