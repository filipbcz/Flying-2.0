"""Import flight scenery as reusable instanced mesh assets with explicit tree LODs."""

from pathlib import Path

import unreal as ue

root = Path(__file__).resolve().parents[2] / ".forgemind-tmp/flight-kit"
dest = "/Game/Flying/RegionalPreview/LKCTRE/Flight/Country"
lib = ue.EditorAssetLibrary
tools = ue.AssetToolsHelpers.get_asset_tools()
edit = ue.MaterialEditingLibrary
prop = ue.MaterialProperty


def node(kind, x, y, **attrs):
    result = edit.create_material_expression(
        mat, getattr(ue, "MaterialExpression" + kind), x, y
    )
    for k, v in attrs.items():
        result.set_editor_property(k, v)
    return result


def bind(expression, output, target):
    if not edit.connect_material_property(expression, output, target):
        raise RuntimeError("Invalid scenery material connection")


def custom(x, y, code, output, **inputs):
    arguments = []
    for key in inputs:
        arg = ue.CustomInput()
        arg.set_editor_property("input_name", key)
        arguments.append(arg)
    shader = node(
        "Custom",
        x,
        y,
        code=code,
        output_type=getattr(ue.CustomMaterialOutputType, "CMOT_FLOAT" + output),
        inputs=arguments,
    )
    for key, (expr, pin) in inputs.items():
        if not edit.connect_material_expressions(expr, pin, shader, key):
            raise RuntimeError("Missing scenery shader input " + key)
    return shader


texture_name = dest + "/T_Woodland"
if not lib.does_asset_exist(texture_name):
    task = ue.AssetImportTask()
    for key, value in {
        "filename": str(root / "T_Woodland.png"),
        "destination_path": dest,
        "automated": True,
        "save": True,
    }.items():
        task.set_editor_property(key, value)
    tools.import_asset_tasks([task])


def material(name, trees):
    global mat
    if lib.does_asset_exist(dest + "/" + name):
        return ue.load_asset(dest + "/" + name)
    mat = tools.create_asset(name, dest, ue.Material, ue.MaterialFactoryNew())
    mat.set_editor_property("two_sided", True)
    edit.set_base_material_usage(
        mat, ue.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES, True
    )
    if trees:
        mat.set_editor_property("blend_mode", ue.BlendMode.BLEND_MASKED)
        mat.set_editor_property("opacity_mask_clip_value", 0.32)
        atlas = node("TextureSample", -860, -200, texture=ue.load_asset(texture_name))
        season = node(
            "ScalarParameter", -820, 180, parameter_name="Season", default_value=1.0
        )
        species = node(
            "ScalarParameter", -820, 330, parameter_name="Species", default_value=0.0
        )
        variation = node("PerInstanceRandom", -820, 520)
        shade = custom(
            -420,
            0,
            """
        float3 c=Tint;
        float green=smoothstep(.002,.021,Tint.g-Tint.r);
        float3 leaf=c;
        if(S<.5) leaf*=float3(1.3,1.35,.96);
        else if(S>1.5 && S<2.5 && Kind<1.5)
            leaf=lerp(float3(.29,.046,.006),float3(.65,.37,.036),Rand)*(.08+Tint.g*2.7);
        else if(S>2.5)
            leaf=lerp(c,float3(.72,.79,.85),saturate((Tint.g-.019)*6)*(.38+.55*Rand));
        c=lerp(c,leaf,green)*(.71+.53*Rand);
        return c*.73;
        """,
            "3",
            Tint=(atlas, "RGB"),
            S=(season, ""),
            Kind=(species, ""),
            Rand=(variation, ""),
        )
        # A continuous upward-biased canopy normal avoids bright horizontal
        # slices when the sun strikes a crown from above.
        mat.set_editor_property("tangent_space_normal", False)
        normal = node("Constant3Vector", -290, 620, constant=ue.LinearColor(0, 0, 1, 1))
        bind(normal, "", prop.MP_NORMAL)
        bind(shade, "", prop.MP_BASE_COLOR)
        bind(atlas, "A", prop.MP_OPACITY_MASK)
    else:
        bind(node("VertexColor", -580, 0), "", prop.MP_BASE_COLOR)
    bind(node("Constant", -200, 200, r=0.93), "", prop.MP_ROUGHNESS)
    bind(node("Constant", -200, 300, r=0.04), "", prop.MP_SPECULAR)
    edit.recompile_material(mat)
    if not lib.save_loaded_asset(mat, False):
        raise ValueError(name)
    return mat


props = material("M_CountryProps", False)
trees = material("M_WoodlandCanopy", True)
editor = ue.get_editor_subsystem(ue.StaticMeshEditorSubsystem)
world = ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world()
ue.SystemLibrary.execute_console_command(world, "Interchange.FeatureFlags.Import.FBX 0")
for path in sorted(root.glob("*.fbx")):
    kind = path.stem
    if "_L" in kind or kind in ("Birch", "Pine", "Spruce"):
        continue
    name = "SM_" + kind
    if lib.does_asset_exist(dest + "/" + name):
        if kind.startswith("Wood"):
            mesh = ue.load_asset(dest + "/" + name)
            mesh.set_material(0, trees)
            lib.save_loaded_asset(mesh, False)
        continue
    opts = ue.FbxImportUI()
    for k, v in {
        "import_mesh": True,
        "import_materials": False,
        "import_textures": False,
        "import_as_skeletal": False,
        "automated_import_should_detect_type": False,
        "mesh_type_to_import": ue.FBXImportType.FBXIT_STATIC_MESH,
    }.items():
        opts.set_editor_property(k, v)
    data = opts.get_editor_property("static_mesh_import_data")
    for k, v in {
        "convert_scene": False,
        "convert_scene_unit": False,
        "combine_meshes": True,
        "generate_lightmap_u_vs": False,
        "auto_generate_collision": False,
        "vertex_color_import_option": ue.VertexColorImportOption.REPLACE,
    }.items():
        data.set_editor_property(k, v)
    task = ue.AssetImportTask()
    for k, v in {
        "filename": str(path),
        "destination_name": name,
        "destination_path": dest,
        "automated": True,
        "save": False,
        "factory": ue.FbxFactory(),
        "options": opts,
    }.items():
        task.set_editor_property(k, v)
    tools.import_asset_tasks([task])
    mesh = next(x for x in task.get_objects() if isinstance(x, ue.StaticMesh))
    mesh.set_material(0, trees if kind.startswith("Wood") else props)
    if (root / (kind + "_L1.fbx")).exists():
        for level in (1, 2):
            if (
                editor.import_lod(mesh, level, str(root / (kind + f"_L{level}.fbx")))
                != level
            ):
                raise ValueError(name)
        editor.set_lod_screen_sizes(mesh, [1.0, 0.102, 0.021])
        if editor.get_lod_count(mesh) != 3:
            raise ValueError(name)
    if not lib.save_loaded_asset(mesh, False):
        raise ValueError(name)
    ue.log("Country " + name + " " + str(mesh.get_bounds().box_extent))
ue.log("COUNTRY_IMPORT_OK")
