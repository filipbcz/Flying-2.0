"""Build the local-only materials for the licensed Skyhawk visual."""

import hashlib
import struct
from pathlib import Path

import unreal as ue

dest = "/Game/Flying/RegionalPreview/LKCTRE/Flight"
lib = ue.EditorAssetLibrary
tools = ue.AssetToolsHelpers.get_asset_tools()
edit = ue.MaterialEditingLibrary
prop = ue.MaterialProperty
source = (
    Path(__file__).resolve().parents[2]
    / ".forgemind-tmp/airframe/71b2f71ddeec483aaace932fa227d58a.glb"
)
data = source.read_bytes()
if (
    hashlib.sha256(data).hexdigest()
    != "ca9a530d7b38c1ccf8434dacbf7cb952b1fe727beda39fd5eafbe3773acb49e6"
):
    raise ValueError("Wrong aircraft source")
import json

size = struct.unpack_from("<I", data, 12)[0]
model = json.loads(data[20 : 20 + size])
block = model["bufferViews"][model["images"][0]["bufferView"]]
offset = 28 + size + block.get("byteOffset", 0)
png = source.with_name("T_SkyhawkPaint.png")
png.write_bytes(data[offset : offset + block["byteLength"]])
if not lib.does_asset_exist(dest + "/T_SkyhawkPaint"):
    task = ue.AssetImportTask()
    for name, value in {
        "filename": str(png),
        "destination_path": dest,
        "automated": True,
        "save": True,
    }.items():
        task.set_editor_property(name, value)
    tools.import_asset_tasks([task])


def node(kind, x, y, **attrs):
    result = edit.create_material_expression(
        mat, getattr(ue, "MaterialExpression" + kind), x, y
    )
    for k, v in attrs.items():
        result.set_editor_property(k, v)
    return result


def bind(expression, output, target):
    if not edit.connect_material_property(expression, output, target):
        raise RuntimeError("Invalid aircraft material connection")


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
            raise RuntimeError("Missing aircraft shader input " + key)
    return shader


def cabin():
    # Coordinates are in centimetres. Grain attenuates with pixel footprint.
    uv = node("TextureCoordinate", -1200, -100)
    v = node("VertexColor", -1200, 160)
    grain = custom(
        -920,
        -100,
        """
        float2 p=Co*5.2;
        float2 h=floor(p);
        float2 u=frac(p);
        u=u*u*(3-2*u);
        float4 n=dot(h,float2(47.17,93.61))+float4(0,47.17,93.61,140.78);
        n=frac(sin(n)*16217.9);
        float a=lerp(lerp(n.x,n.y,u.x),lerp(n.z,n.w,u.x),u.y)-0.5;
        float fade=1-smoothstep(0.55,2.4,length(fwidth(p)));
        return float3(a, n.x-n.z,n.y-n.w)*fade;
    """,
        "3",
        Co=(uv, ""),
    )
    albedo = custom(
        -500, -290, "return Tint*(1+0.38*G.x);", "3", Tint=(v, ""), G=(grain, "")
    )
    rough = custom(
        -500,
        -110,
        "return saturate(lerp(R,0.28,step(0.94,R))+0.23*G.x);",
        "1",
        R=(v, "A"),
        G=(grain, ""),
    )
    metal = custom(-500, 72, "return 0.80*step(0.94,R);", "1", R=(v, "A"))
    normal = custom(
        -500,
        260,
        "return normalize(float3(G.yz*(R>0.94 ? 0.025 : 0.18*R),1));",
        "3",
        R=(v, "A"),
        G=(grain, ""),
    )
    bind(albedo, "", prop.MP_BASE_COLOR)
    bind(rough, "", prop.MP_ROUGHNESS)
    bind(metal, "", prop.MP_METALLIC)
    bind(normal, "", prop.MP_NORMAL)
    bind(node("Constant", -250, 400, r=0.28), "", prop.MP_SPECULAR)


def wet_windows():
    mat.set_editor_property("blend_mode", ue.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
    uv = node("TextureCoordinate", -960, 0)
    water = node("ScalarParameter", -960, 200, parameter_name="Rain", default_value=0.0)
    clock = node(
        "ScalarParameter", -960, 380, parameter_name="FlightSeconds", default_value=0.0
    )
    flow = node(
        "ScalarParameter", -960, 550, parameter_name="Airflow", default_value=0.0
    )
    # Small beads and a thinner moving layer follow the curved glazing, not the camera.
    drops = custom(
        -550,
        0,
        """
        float light=0, opacity=0;
        for(int i=0;i<2;++i){
            float2 p=UV*(i==0 ? .55 : 1.06);
            if(i==0){p.y+=Seconds; p.x+=.12*sin(Seconds*.42+floor(p.y));}
            float2 cell=floor(p);
            float3 rnd=frac(sin(float3(dot(cell,float2(127.1,311.7)),
                dot(cell,float2(269.5,183.3)),dot(cell,float2(43.7,99.1))))*4157.);
            float2 d=frac(p)-.5-(rnd.xy-.5)*.64;
            if(i==0) d.y*=lerp(.72,.25,Speed);
            float2 norm=d/(.036+.066*rnd.z*rnd.z);
            float dist=length(norm);
            float amount=Rain*smoothstep(.22,.6,rnd.x)*(1-smoothstep(.71,1.,dist));
            opacity+=amount*(.26+.54*smoothstep(.38,.82,dist)+.35*saturate(norm.y));
            light+=amount*(.015+.58*smoothstep(.12,.58,norm.y-.32*norm.x));
        }
        return float3(light,saturate(opacity),0);
    """,
        "3",
        UV=(uv, ""),
        Rain=(water, ""),
        Seconds=(clock, ""),
        Speed=(flow, ""),
    )
    bind(
        custom(
            -200, -100, "return Beads.x*float3(.88,.96,1.);", "3", Beads=(drops, "")
        ),
        "",
        prop.MP_EMISSIVE_COLOR,
    )
    bind(
        custom(-200, 140, "return Beads.y;", "1", Beads=(drops, "")),
        "",
        prop.MP_OPACITY,
    )


def sky_bounce(color, pin=""):
    # Primitive channel 0 tracks ambient brightness on glass, paint and propeller.
    gain = node(
        "ScalarParameter",
        -440,
        300,
        parameter_name="SkyBounce",
        use_custom_primitive_data=True,
        primitive_data_index=0,
        default_value=1.0,
    )
    light = node("Multiply", -100, 200)
    if not edit.connect_material_expressions(
        color, pin, light, "A"
    ) or not edit.connect_material_expressions(gain, "", light, "B"):
        raise RuntimeError("Cannot connect sky brightness")
    bind(light, "", prop.MP_EMISSIVE_COLOR)


for name in [
    "M_TrainerCockpit",
    "M_FlightRunoff",
    "M_FlightDayPaint",
    "M_FlightDayArc",
    "M_FlightSeasonHomes",
    "M_FlightBeacon",
    "M_StreetLamp",
    "M_PropellerArc",
    "M_FlightDayGlass",
    "M_TrainerLiveDisplays",
]:
    if lib.does_asset_exist(dest + "/" + name):
        continue
    mat = tools.create_asset(name, dest, ue.Material, ue.MaterialFactoryNew())
    mat.set_editor_property("two_sided", True)
    if name == "M_TrainerCockpit":
        cabin()
    elif name == "M_FlightRunoff":
        wet_windows()
    elif name == "M_TrainerLiveDisplays":
        # The numerals change without mesh motion. Mark them as pixel animation
        # so temporal upscaling rejects the previous readout.
        mat.set_editor_property("has_pixel_animation", True)
        mat.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
        screen = node(
            "TextureSampleParameter2D",
            -300,
            0,
            parameter_name="Screen",
            texture=ue.load_asset(
                "/Game/Flying/RegionalPreview/LKCTRE/T_LKCTRE_TurfMask"
            ),
            sampler_type=ue.MaterialSamplerType.SAMPLERTYPE_MASKS,
        )
        bind(screen, "RGB", prop.MP_EMISSIVE_COLOR)
    elif name == "M_FlightSeasonHomes":
        mat.set_editor_property("two_sided", False)
        atlas = node(
            "TextureSample",
            -440,
            -300,
            texture=ue.load_asset(
                "/Game/Flying/RegionalPreview/LKCTRE/T_LKCTRE_Buildings"
            ),
        )
        wet = node(
            "ScalarParameter", -800, -320, parameter_name="Wet", default_value=0.0
        )
        season = node(
            "ScalarParameter", -800, -200, parameter_name="Season", default_value=1.0
        )
        up = node("VertexNormalWS", -800, -500)
        facing = node("VertexInterpolator", -400, -500)
        if not edit.connect_material_expressions(up, "", facing, ""):
            raise RuntimeError("Roof normal")
        tone = custom(
            -180,
            -390,
            "float roof=smoothstep(.30,.75,N.z); return lerp(Base*(1-Wet*roof*.23),float3(.75,.79,.84),roof*step(2.5,S)*.94);",
            "3",
            Base=(atlas, "RGB"),
            Wet=(wet, ""),
            N=(facing, ""),
            S=(season, ""),
        )
        bind(tone, "", prop.MP_BASE_COLOR)
        gloss = custom(
            -180,
            -250,
            "return .86-Wet*.64*smoothstep(.25,.68,N.z);",
            "1",
            Wet=(wet, ""),
            N=(facing, ""),
        )
        bind(gloss, "", prop.MP_ROUGHNESS)
        level = node(
            "ScalarParameter",
            -520,
            200,
            parameter_name="WindowLight",
            default_value=0.0,
        )
        glass = node("VertexColor", -520, 100)
        # Alpha is a stable random threshold for this particular pane.
        light = custom(
            -180,
            130,
            "return Tint * 2.45 * smoothstep(Seed * .97, Seed * .97 + .03, Occupancy);",
            "3",
            Tint=(glass, ""),
            Seed=(glass, "A"),
            Occupancy=(level, ""),
        )
        bind(light, "", prop.MP_EMISSIVE_COLOR)
    elif name in ("M_FlightBeacon", "M_StreetLamp"):
        mat.set_editor_property("blend_mode", ue.BlendMode.BLEND_ADDITIVE)
        mat.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
        tint = node("VertexColor", -800, 120)
        uv = node("TextureCoordinate", -800, 0)
        power = node(
            "ScalarParameter", -780, 280, parameter_name="Power", default_value=1.0
        )
        eye = node("CameraPositionWS", -1120, -320)
        world = node("WorldPosition", -1120, -440)
        distance = node("Distance", -830, -330)
        if not edit.connect_material_expressions(
            eye, "", distance, "A"
        ) or not edit.connect_material_expressions(world, "", distance, "B"):
            raise RuntimeError("Lamp range input failed")
        offset = custom(
            -420,
            -300,
            """
        float2 p = UV * 2 - 1;
        float radius = min(1150., LampSize * 78. + RangeCm * .0036);
        return (ResolvedView.ViewRight * p.x + ResolvedView.ViewUp * p.y) * radius;
        """,
            "3",
            UV=(uv, ""),
            LampSize=(tint, "A"),
            RangeCm=(distance, ""),
        )
        bind(offset, "", prop.MP_WORLD_POSITION_OFFSET)
        # A shielded street luminaire has a much less conspicuous core than a beacon.
        street = name == "M_StreetLamp"
        glow = custom(
            -420,
            90,
            """
        float2 p = UV*2 - 1;
        float r2 = dot(p,p);
        float beam = exp2(-28*r2)*.68 + exp2(-7*r2)*.105;
        float falloff = rcp(1.0+RangeCm*RangeCm*0.00000000012);
        return Tint * Level * beam * falloff;
        """ if street else """
        float2 p = UV*2 - 1;
        float r2 = dot(p,p);
        float beam = exp2(-80*r2)*6.0 + exp2(-9*r2)*.24;
        float falloff = rcp(1.0+RangeCm*RangeCm*0.000000000075);
        return Tint * Level * beam * falloff;
        """,
            "3",
            UV=(uv, ""),
            Tint=(tint, ""),
            Level=(power, ""),
            RangeCm=(distance, ""),
        )
        bind(glow, "", prop.MP_EMISSIVE_COLOR)
    elif name in ("M_PropellerArc", "M_FlightDayArc"):
        mat.set_editor_property("blend_mode", ue.BlendMode.BLEND_TRANSLUCENT)
        mat.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
        vertex = node("VertexColor", -300, 0)
        if name == "M_PropellerArc":
            bind(vertex, "", prop.MP_EMISSIVE_COLOR)
        else:
            sky_bounce(vertex)
        bind(vertex, "A", prop.MP_OPACITY)
    elif name == "M_FlightDayGlass":
        mat.set_editor_property("blend_mode", ue.BlendMode.BLEND_TRANSLUCENT)
        mat.set_editor_property("shading_model", ue.MaterialShadingModel.MSM_UNLIT)
        sky_bounce(
            node(
                "Constant3Vector",
                -440,
                0,
                constant=ue.LinearColor(0.043, 0.105, 0.15, 1),
            )
        )
        bind(node("Constant", -300, 200, r=0.36), "", prop.MP_OPACITY)
    else:
        paint = node(
            "TextureSample", -300, 0, texture=ue.load_asset(dest + "/T_SkyhawkPaint")
        )
        bind(paint, "RGB", prop.MP_BASE_COLOR)
        # Approximate diffuse sky bounce on the white enamel in the offline lighting setup.
        bounce = node("Multiply", -100, 200, const_b=0.065)
        if not edit.connect_material_expressions(paint, "RGB", bounce, "A"):
            raise RuntimeError("Paint connection failed")
        sky_bounce(bounce)
        bind(node("Constant", -300, 300, r=0.32), "", prop.MP_ROUGHNESS)
    edit.recompile_material(mat)
    if not lib.save_loaded_asset(mat, False):
        raise RuntimeError("Could not save " + name)
ue.log("Skyhawk materials ready")
