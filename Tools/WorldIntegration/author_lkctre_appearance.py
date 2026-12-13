"""Unreal Material graphs for the isolated LKCTRE appearance trial."""
import hashlib
import json
from pathlib import Path

import unreal as ue


def create_appearance_materials(audit, foliage, current_import, require, save, assets, tools, destination,
                                plant_crops=False, spatial_crops=False, distant_canopy=None):
    edit = ue.MaterialEditingLibrary
    prop = ue.MaterialProperty
    types = ue.MaterialSamplerType
    retained = []

    # Materials are saved only after the graph is complete. Reuse an identical graph on retries;
    # never delete the live expression objects of a loaded material.
    identity = hashlib.sha256(Path(__file__).read_bytes())
    identity.update(json.dumps(audit, sort_keys=True).encode())
    identity.update(assets.get_metadata_tag(foliage, 'Flying.ImportSha256').encode())
    identity.update(str(plant_crops).encode())
    identity.update(str(spatial_crops).encode())
    identity.update(json.dumps(distant_canopy, sort_keys=True).encode())
    revision = identity.hexdigest()

    def make_material(name):
        name = f'{name}_{revision[:12]}'
        path = destination + '/' + name
        mat = ue.load_asset(path) if assets.does_asset_exist(path) else None
        if mat is not None:
            require(assets.get_metadata_tag(mat, 'Flying.MaterialRevision') == revision,
                    'Saved pilot material has an unexpected revision: ' + path)
            retained.append(mat)
            return mat, False
        mat = tools.create_asset(name, destination, ue.Material, ue.MaterialFactoryNew())
        require(mat is not None, 'Could not create ' + name)
        retained.append(mat)
        return mat, True

    def save_material(mat):
        edit.recompile_material(mat)
        assets.set_metadata_tag(mat, 'Flying.MaterialRevision', revision)
        save(mat)

    def authored_texture(filename, name, compression, srgb):
        path = 'appearance/' + filename
        digest = audit[path]['sha256']
        result = current_import(path, name, digest)
        result.set_editor_property('compression_settings', compression)
        result.set_editor_property('srgb', srgb)
        if filename == 'turf-normal.jpg':
            result.set_editor_property('flip_green_channel', True)
        assets.set_metadata_tag(result, 'Flying.ImportSha256', digest)
        save(result)
        retained.append(result)
        return result

    def place(mat, kind, x, y, **properties):
        result = edit.create_material_expression(mat, getattr(ue, 'MaterialExpression' + kind), x, y)
        for key, value in properties.items():
            result.set_editor_property(key, value)
        return result

    def connect(output, name, input_node, input_name):
        require(edit.connect_material_expressions(output, name, input_node, input_name),
                f'Failed linking {output.get_class().get_name()}.{name} into {input_node.get_class().get_name()}.{input_name}')

    def bind(node, name, property_name):
        require(edit.connect_material_property(node, name, property_name), 'Missing material output: ' + str(property_name))

    def tile(mat, tex, sampler, y, uv=None, clamp=False):
        result = place(mat, 'TextureSample', -850, y, texture=tex, sampler_type=sampler)
        result.set_editor_property('sampler_source', (ue.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS if clamp
                                                      else ue.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS))
        if uv is not None:
            connect(uv, '', result, 'UVs')
        return result

    texture_types = ue.TextureCompressionSettings
    land = authored_texture('land-cover.png', 'T_LKCTRE_LandCover', texture_types.TC_DEFAULT, True)
    turf_color = authored_texture('turf-color.jpg', 'T_LKCTRE_TurfColor', texture_types.TC_DEFAULT, True)
    turf_normal = authored_texture('turf-normal.jpg', 'T_LKCTRE_TurfNormal', texture_types.TC_NORMALMAP, False)
    turf_rough = authored_texture('turf-roughness.jpg', 'T_LKCTRE_TurfRoughness', texture_types.TC_MASKS, False)
    turf_mask = authored_texture('turf-mask.png', 'T_LKCTRE_TurfMask', texture_types.TC_MASKS, False)
    if distant_canopy:
        canopy_cover = authored_texture('canopy-cover.png', 'T_LKCTRE_CanopyCover', texture_types.TC_DEFAULT, True)
        canopy_normal = authored_texture('canopy-normal.png', 'T_LKCTRE_CanopyNormal', texture_types.TC_NORMALMAP, False)

    mat, create_terrain_graph = make_material('M_LKCTRE_TurfDetail')
    if create_terrain_graph:
        mat.set_editor_property('two_sided', True)
        mat.set_editor_property('dithered_lod_transition', True)
        coordinates = place(mat, 'TextureCoordinate', -1140, 100, u_tiling=512., v_tiling=512.)
        cover = tile(mat, land, types.SAMPLERTYPE_COLOR, -350, clamp=True)
        mask = tile(mat, turf_mask, types.SAMPLERTYPE_MASKS, -100, clamp=True)
        diffuse = tile(mat, turf_color, types.SAMPLERTYPE_COLOR, 150, coordinates)
        normal = tile(mat, turf_normal, types.SAMPLERTYPE_NORMAL, 400, coordinates)
        rough = tile(mat, turf_rough, types.SAMPLERTYPE_MASKS, 650, coordinates)
        depth = place(mat, 'PixelDepth', -1140, -690)
        fade = place(mat, 'SmoothStep', -850, -690, const_min=1600., const_max=8500.)
        connect(depth, '', fade, 'Value')
        near = place(mat, 'OneMinus', -620, -690)
        connect(fade, '', near, '')
        coverage = place(mat, 'Multiply', -410, -440)
        connect(near, '', coverage, 'A')
        connect(mask, 'R', coverage, 'B')
        gain = place(mat, 'Multiply', -600, 150, const_b=2.7)
        connect(diffuse, 'RGB', gain, 'A')
        gain_bias = place(mat, 'Add', -400, 150, const_b=.65)
        connect(gain, '', gain_bias, 'A')
        detail_color = place(mat, 'Multiply', -170, 35)
        connect(cover, 'RGB', detail_color, 'A')
        connect(gain_bias, '', detail_color, 'B')

        color = place(mat, 'LinearInterpolate', 155, -150)
        connect(cover, 'RGB', color, 'A')
        connect(detail_color, '', color, 'B')
        connect(coverage, '', color, 'Alpha')
        tangent = place(mat, 'Constant3Vector', -310, 390, constant=ue.LinearColor(0, 0, 1, 1))
        normal_blend = place(mat, 'LinearInterpolate', 155, 275)
        connect(tangent, '', normal_blend, 'A')
        connect(normal, 'RGB', normal_blend, 'B')
        connect(coverage, '', normal_blend, 'Alpha')
        roughness = place(mat, 'LinearInterpolate', 155, 525)
        surface_roughness = place(mat, 'LinearInterpolate', -405, 750, const_a=.92, const_b=.15)
        connect(mask, 'G', surface_roughness, 'Alpha')
        connect(surface_roughness, '', roughness, 'A')
        connect(rough, 'R', roughness, 'B')
        connect(coverage, '', roughness, 'Alpha')
        if distant_canopy:
            camera = place(mat, 'CameraPositionWS', -1150, -1170)
            world_position = place(mat, 'WorldPosition', -1150, -1010)
            distance = place(mat, 'Distance', -910, -1120)
            connect(camera, '', distance, 'A')
            connect(world_position, '', distance, 'B')
            grass, crop = (distant_canopy['transitionM'][kind] for kind in ('grass', 'crop'))
            grass_fade = place(mat, 'SmoothStep', -680, -1230,
                               const_min=100.*grass[0], const_max=100.*grass[1])
            crop_fade = place(mat, 'SmoothStep', -680, -1040,
                              const_min=100.*crop[0], const_max=100.*crop[1])
            connect(distance, '', grass_fade, 'Value')
            connect(distance, '', crop_fade, 'Value')
            distance_blend = place(mat, 'LinearInterpolate', -430, -1130)
            connect(grass_fade, '', distance_blend, 'A')
            connect(crop_fade, '', distance_blend, 'B')
            connect(mask, 'B', distance_blend, 'Alpha')
            far_color = tile(mat, canopy_cover, types.SAMPLERTYPE_COLOR, -1480, clamp=True)
            far_normal = tile(mat, canopy_normal, types.SAMPLERTYPE_NORMAL, -1730, clamp=True)
            weight = place(mat, 'Multiply', -195, -1125)
            connect(distance_blend, '', weight, 'A')
            connect(far_color, 'A', weight, 'B')
            color_far = place(mat, 'LinearInterpolate', 380, -145)
            normal_far = place(mat, 'LinearInterpolate', 380, 265)
            rough_far = place(mat, 'LinearInterpolate', 380, 520, const_b=.92)
            connect(color, '', color_far, 'A')
            connect(far_color, 'RGB', color_far, 'B')
            connect(normal_blend, '', normal_far, 'A')
            connect(far_normal, 'RGB', normal_far, 'B')
            connect(roughness, '', rough_far, 'A')
            for output in (color_far, normal_far, rough_far):
                connect(weight, '', output, 'Alpha')
            color, normal_blend, roughness = color_far, normal_far, rough_far
        bind(color, '', prop.MP_BASE_COLOR)
        bind(normal_blend, '', prop.MP_NORMAL)
        bind(roughness, '', prop.MP_ROUGHNESS)
        save_material(mat)

    def foliage_material(name, role):
        vegetation, create_graph = make_material(name)
        if not create_graph:
            return vegetation
        vegetation.set_editor_property('two_sided', True)
        vegetation.set_editor_property('blend_mode', ue.BlendMode.BLEND_MASKED)
        vegetation.set_editor_property('dithered_lod_transition', True)
        sample = tile(vegetation, foliage, types.SAMPLERTYPE_COLOR, 10, clamp=True)
        if role in ('tree', 'grass') or spatial_crops:
            vegetation.set_editor_property('shading_model', ue.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
            variant = place(vegetation, 'PerInstanceRandom', -860, 310)
            tone = place(vegetation, 'LinearInterpolate', -640, 310, const_a=.83, const_b=1.16)
            connect(variant, '', tone, 'Alpha')
            tinted = place(vegetation, 'Multiply', -423, 20)
            connect(sample, 'RGB', tinted, 'A')
            connect(tone, '', tinted, 'B')
            bind(tinted, '', prop.MP_BASE_COLOR)
            transmitted = place(vegetation, 'Multiply', -130, 410, const_b=.48 if role == 'grass' else .34)
            connect(tinted, '', transmitted, 'A')
            bind(transmitted, '', prop.MP_SUBSURFACE_COLOR)
        else:
            bind(sample, 'RGB', prop.MP_BASE_COLOR)
            if plant_crops:
                vegetation.set_editor_property('shading_model', ue.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
                transmitted = place(vegetation, 'Multiply', -410, 410, const_b=.34)
                connect(sample, 'RGB', transmitted, 'A')
                bind(transmitted, '', prop.MP_SUBSURFACE_COLOR)
        roughness_node = place(vegetation, 'Constant', 120, 225, r=.85)
        bind(roughness_node, '', prop.MP_ROUGHNESS)
        if role == 'tree':
            bind(sample, 'A', prop.MP_OPACITY_MASK)
        elif role == 'grass' or spatial_crops:
            vegetation.set_editor_property('dither_opacity_mask', True)
            fade_instance = place(vegetation, 'PerInstanceFadeAmount', -420, -180)
            bind(fade_instance, '', prop.MP_OPACITY_MASK)
        else:
            vegetation.set_editor_property('dither_opacity_mask', True)
            pixel_depth = place(vegetation, 'PixelDepth', -1030, -180)
            near, far = (12000., 25000.) if plant_crops else (49000., 78000.)
            fade_at_distance = place(vegetation, 'SmoothStep', -780, -180, const_min=near, const_max=far)
            connect(pixel_depth, '', fade_at_distance, 'Value')
            visible = place(vegetation, 'OneMinus', -540, -180)
            connect(fade_at_distance, '', visible, '')
            if plant_crops:
                alpha = place(vegetation, 'Multiply', -260, -180)
                connect(visible, '', alpha, 'A')
                connect(sample, 'A', alpha, 'B')
                bind(alpha, '', prop.MP_OPACITY_MASK)
            else:
                bind(visible, '', prop.MP_OPACITY_MASK)
        if role != 'crop' or spatial_crops:
            edit.set_base_material_usage(vegetation, ue.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True)
        save_material(vegetation)
        return vegetation

    materials = {f'pilot-{role}': foliage_material(name, role) for role, name in [
        ('tree', 'M_LKCTRE_FoliageDetail'), ('grass', 'M_LKCTRE_GrassDetail'), ('crop', 'M_LKCTRE_CropDetail')
    ]}
    return mat, materials, retained
