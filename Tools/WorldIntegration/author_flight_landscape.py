"""Build the parameterized counterpart to the saved airfield surface."""

import unreal as ue

assets = ue.EditorAssetLibrary
folder = "/Game/Flying/RegionalPreview/LKCTRE/Flight"
name = "M_FlightSeasonGround"
edit = ue.MaterialEditingLibrary
prop = ue.MaterialProperty
types = ue.MaterialSamplerType


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def source(suffix):
    texture = ue.load_asset("/Game/Flying/RegionalPreview/LKCTRE/T_LKCTRE_" + suffix)
    require(texture is not None, "Missing pilot texture " + suffix)
    return texture


def create():
    mat = ue.AssetToolsHelpers.get_asset_tools().create_asset(
        name, folder, ue.Material, ue.MaterialFactoryNew()
    )
    land, turf_mask, canopy_cover, canopy_normal = map(
        source, ("LandCover", "TurfMask", "CanopyCover", "CanopyNormal")
    )
    turf_color, turf_normal, turf_rough = map(
        source, ("TurfColor", "TurfNormal", "TurfRoughness")
    )

    def place(mat, kind, x, y, **properties):
        result = edit.create_material_expression(
            mat, getattr(ue, "MaterialExpression" + kind), x, y
        )
        for key, value in properties.items():
            result.set_editor_property(key, value)
        return result

    def connect(output, name, input_node, input_name):
        require(
            edit.connect_material_expressions(output, name, input_node, input_name),
            f"Failed linking {output.get_class().get_name()}.{name} into {input_node.get_class().get_name()}.{input_name}",
        )

    def bind(node, name, property_name):
        require(
            edit.connect_material_property(node, name, property_name),
            "Missing material output: " + str(property_name),
        )

    def tile(mat, tex, sampler, y, uv=None, clamp=False):
        if clamp:
            result = place(
                mat,
                "TextureSampleParameter2D",
                -850,
                y,
                texture=tex,
                sampler_type=sampler,
                parameter_name=tex.get_name(),
            )
        else:
            result = place(
                mat, "TextureSample", -850, y, texture=tex, sampler_type=sampler
            )
        result.set_editor_property(
            "sampler_source",
            (
                ue.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS
                if clamp
                else ue.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS
            ),
        )
        if uv is not None:
            connect(uv, "", result, "UVs")
        return result

    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("dithered_lod_transition", True)
    repeats = 1000.0
    coordinates = place(
        mat, "TextureCoordinate", -1140, 100, u_tiling=repeats, v_tiling=repeats
    )
    cover = tile(mat, land, types.SAMPLERTYPE_COLOR, -350, clamp=True)
    mask = tile(mat, turf_mask, types.SAMPLERTYPE_MASKS, -100, clamp=True)
    diffuse = tile(mat, turf_color, types.SAMPLERTYPE_COLOR, 150, coordinates)
    normal = tile(mat, turf_normal, types.SAMPLERTYPE_NORMAL, 400, coordinates)
    rough = tile(mat, turf_rough, types.SAMPLERTYPE_MASKS, 650, coordinates)
    depth = place(mat, "PixelDepth", -1140, -690)
    fade = place(mat, "SmoothStep", -850, -690, const_min=1600.0, const_max=8500.0)
    connect(depth, "", fade, "Value")
    near = place(mat, "OneMinus", -620, -690)
    connect(fade, "", near, "")
    coverage = place(mat, "Multiply", -410, -440)
    connect(near, "", coverage, "A")
    connect(mask, "R", coverage, "B")
    gain = place(mat, "Multiply", -600, 150, const_b=2.7)
    connect(diffuse, "RGB", gain, "A")
    gain_bias = place(mat, "Add", -400, 150, const_b=0.65)
    connect(gain, "", gain_bias, "A")
    detail_color = place(mat, "Multiply", -170, 35)
    connect(cover, "RGB", detail_color, "A")
    connect(gain_bias, "", detail_color, "B")

    color = place(mat, "LinearInterpolate", 155, -150)
    connect(cover, "RGB", color, "A")
    connect(detail_color, "", color, "B")
    connect(coverage, "", color, "Alpha")
    tangent = place(
        mat, "Constant3Vector", -310, 390, constant=ue.LinearColor(0, 0, 1, 1)
    )
    normal_blend = place(mat, "LinearInterpolate", 155, 275)
    connect(tangent, "", normal_blend, "A")
    connect(normal, "RGB", normal_blend, "B")
    connect(coverage, "", normal_blend, "Alpha")
    roughness = place(mat, "LinearInterpolate", 155, 525)
    surface_roughness = place(
        mat, "LinearInterpolate", -405, 750, const_a=0.92, const_b=0.15
    )
    connect(mask, "G", surface_roughness, "Alpha")
    connect(surface_roughness, "", roughness, "A")
    connect(rough, "R", roughness, "B")
    connect(coverage, "", roughness, "Alpha")

    camera = place(mat, "CameraPositionWS", -1150, -1170)
    world_position = place(mat, "WorldPosition", -1150, -1010)
    distance = place(mat, "Distance", -910, -1120)
    connect(camera, "", distance, "A")
    connect(world_position, "", distance, "B")
    grass, crop = (28, 82), (55, 120)
    grass_fade = place(
        mat,
        "SmoothStep",
        -680,
        -1230,
        const_min=100.0 * grass[0],
        const_max=100.0 * grass[1],
    )
    crop_fade = place(
        mat,
        "SmoothStep",
        -680,
        -1040,
        const_min=100.0 * crop[0],
        const_max=100.0 * crop[1],
    )
    connect(distance, "", grass_fade, "Value")
    connect(distance, "", crop_fade, "Value")
    distance_blend = place(mat, "LinearInterpolate", -430, -1130)
    connect(grass_fade, "", distance_blend, "A")
    connect(crop_fade, "", distance_blend, "B")
    connect(mask, "B", distance_blend, "Alpha")
    far_color = tile(mat, canopy_cover, types.SAMPLERTYPE_COLOR, -1480, clamp=True)
    far_normal = tile(mat, canopy_normal, types.SAMPLERTYPE_NORMAL, -1730, clamp=True)
    weight = place(mat, "Multiply", -195, -1125)
    connect(distance_blend, "", weight, "A")
    connect(far_color, "A", weight, "B")
    color_far = place(mat, "LinearInterpolate", 380, -145)
    normal_far = place(mat, "LinearInterpolate", 380, 265)
    rough_far = place(mat, "LinearInterpolate", 380, 520, const_b=0.92)
    connect(color, "", color_far, "A")
    connect(far_color, "RGB", color_far, "B")
    connect(normal_blend, "", normal_far, "A")
    connect(far_normal, "RGB", normal_far, "B")
    connect(roughness, "", rough_far, "A")
    for output in (color_far, normal_far, rough_far):
        connect(weight, "", output, "Alpha")
    color, normal_blend, roughness = color_far, normal_far, rough_far

    def climate_shader(code, dimension, **args):
        ports = []
        for key in args:
            port = ue.CustomInput()
            port.set_editor_property("input_name", key)
            ports.append(port)
        result = place(
            mat,
            "Custom",
            660,
            820,
            inputs=ports,
            code=code,
            output_type=getattr(ue.CustomMaterialOutputType, "CMOT_FLOAT" + dimension),
        )
        for key, (expr, pin) in args.items():
            connect(expr, pin, result, key)
        return result

    damp = place(
        mat, "ScalarParameter", -200, 1530, parameter_name="Wet", default_value=0.0
    )
    season = place(
        mat, "ScalarParameter", -200, 1660, parameter_name="Season", default_value=1.0
    )
    wave = place(
        mat, "ScalarParameter", -200, 1780, parameter_name="Wave", default_value=0.0
    )
    # Use the water channel of the existing mask. Grey paved surfaces
    # collect wet patches; micro-relief breaks up their reflections.
    # Per-tile falloff also reaches streets beyond the local light pool.
    # TurfMask is the linear mask placeholder until the flight binds the tile.
    pools = place(
        mat,
        "TextureSampleParameter2D",
        -840,
        970,
        texture=turf_mask,
        sampler_type=types.SAMPLERTYPE_MASKS,
        parameter_name="StreetFootprints",
        sampler_source=ue.SamplerSourceMode.SSM_CLAMP_WORLD_GROUP_SETTINGS,
    )
    # The 1,024 m detailed patch and runway use their own UVs but share
    # the 2 km central tile's lamp and road atlas (no additional texture).
    patch = place(
        mat,
        "ScalarParameter",
        -1410,
        1090,
        parameter_name="ProfileScale",
        default_value=1.0,
    )
    uv = place(mat, "TextureCoordinate", -1410, 960)
    profile_uv = climate_shader(
        "return (UV-.5)*ScaleXY+.5;", "2", UV=(uv, ""), ScaleXY=(patch, "")
    )
    connect(profile_uv, "", pools, "UVs")
    surface = climate_shader(
        """
      float g=abs(Tint.r-Tint.g)+abs(Tint.b-Tint.g);
      float paved=(1-smoothstep(.004,.028,g))*(1-smoothstep(.42,.60,Grass));
      float ripple=sin(UV.x*4.+UV.y*2.+T)*sin(UV.y*7.-T*.61);
      float pools=Wet*paved*smoothstep(-.4,.85,sin(UV.x*1.14)+sin(UV.y*1.7)+sin((UV.x+UV.y)*.71));
      return float3(paved, pools, Water*ripple);
    """,
        "3",
        Tint=(cover, "RGB"),
        Grass=(mask, "R"),
        Wet=(damp, ""),
        UV=(coordinates, ""),
        Water=(mask, "G"),
        T=(wave, ""),
    )
    albedo = climate_shader(
        """
      float3 c=Base;
      float green=smoothstep(.0,.034,c.g-c.r);
      if(S<.5)c*=lerp(float3(1,1,1),float3(1.09,1.22,.84),green);
      if(S>1.5 && S<2.5)c=lerp(c,c*float3(1.85,.89,.53),green);
      float asphalt=max(FX.x, smoothstep(.49,.85,Road));
      float shoulder=saturate(1-abs(Road-.50)*6.)*(1-asphalt);
      float ditch=saturate(1-abs(Road-.24)*6.)*(1-asphalt);
      c=lerp(c,float3(.18,.156,.114),shoulder*.32);
      c*=1.-ditch*.32;
      if(S>2.5)c=lerp(c,float3(.61,.67,.72),saturate(.71-.68*asphalt-.16*ditch));
      c*=1-Wet*.14-FX.y*.4;
      return lerp(c,float3(.017,.061,.084)+.014*FX.z,Water);
    """,
        "3",
        Base=(color, ""),
        Road=(pools, "G"),
        Wet=(damp, ""),
        S=(season, ""),
        FX=(surface, ""),
        Water=(mask, "G"),
    )
    bump = climate_shader(
        "return normalize(N+float3(FX.z*.11,FX.z*.07,0));",
        "3",
        N=(normal_blend, ""),
        FX=(surface, ""),
    )
    rough_wet = climate_shader(
        "return lerp(max(.07,R*(1.-Wet*.38)-FX.y*.5),.115+FX.z*.045,Water);",
        "1",
        R=(roughness, ""),
        FX=(surface, ""),
        Wet=(damp, ""),
        Water=(mask, "G"),
    )
    bind(albedo, "", prop.MP_BASE_COLOR)
    bind(bump, "", prop.MP_NORMAL)
    bind(rough_wet, "", prop.MP_ROUGHNESS)

    night = place(
        mat,
        "ScalarParameter",
        -840,
        1190,
        parameter_name="StreetLevel",
        default_value=0.0,
    )
    light = place(mat, "Multiply", -480, 1000)
    connect(pools, "R", light, "A")
    connect(night, "", light, "B")
    warm = place(
        mat,
        "Constant3Vector",
        -490,
        1210,
        constant=ue.LinearColor(0.115, 0.062, 0.025, 1),
    )
    glow = place(mat, "Multiply", -180, 1010)
    connect(warm, "", glow, "A")
    connect(light, "", glow, "B")
    bind(glow, "", prop.MP_EMISSIVE_COLOR)

    edit.recompile_material(mat)
    require(assets.save_loaded_asset(mat, False), "Failed saving flight terrain")


if not assets.does_asset_exist(folder + "/" + name):
    create()
if not assets.does_asset_exist(folder + "/M_StormBolt"):
    flash = ue.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_StormBolt", folder, ue.Material, ue.MaterialFactoryNew()
    )
    flash.set_editor_property("blend_mode", ue.BlendMode.BLEND_ADDITIVE)
    flash.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
    flash.set_editor_property("two_sided", True)
    # A thin discharge must keep a bright core even in dense rain.
    flash.set_editor_property("use_translucency_vertex_fog", False)
    lightning = edit.create_material_expression(
        flash, ue.MaterialExpressionConstant3Vector, -300, 0
    )
    lightning.set_editor_property("constant", ue.LinearColor(6, 9, 14, 1))
    require(
        edit.connect_material_property(lightning, "", prop.MP_EMISSIVE_COLOR),
        "Lightning output",
    )
    edit.recompile_material(flash)
    require(assets.save_loaded_asset(flash, False), "Lightning material")
ue.log("LKCTRE flight terrain ready")
