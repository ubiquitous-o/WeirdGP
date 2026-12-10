"""Make /Game/WeirdGP/M_WgpGroundMist: a soft, unlit translucent sheet of low mist that
WgpRace lays in a few layers over the grass at night (not over the road).

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/make_ground_mist.py"

Opacity = Density x vertex alpha (the mesh fades it out towards the barriers)
          x depth fade (no hard line where it meets the ground, a stand or a pole)
          x camera fade (clear within Near cm of the camera, full over the next Ramp cm)
          x slow drifting noise (patchy, not a flat plane).
Parameters: Density, Color (its glow), FadeDistance, Near, Ramp (cm), NoiseScale (1/cm),
Drift (cm/s). Without the asset the race runs without the ground mist.
"""
import unreal

PATH = "/Game/WeirdGP"
NAME = "M_WgpGroundMist"
FULL = f"{PATH}/{NAME}"
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

if eal.does_asset_exist(FULL):
    m = eal.load_asset(FULL)
    mel.delete_all_material_expressions(m)
else:
    m = unreal.AssetToolsHelpers.get_asset_tools().create_asset(NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())
m.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
m.set_editor_property("two_sided", True)
# Sheets are flat and stacked: no motion vectors / velocity from them, so TSR does not smear
# the picture behind them.
m.set_editor_property("output_translucent_velocity", False)


def node(cls, x, y, **props):
    n = mel.create_material_expression(m, cls, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def scalar(name, value, x, y):
    return node(unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=value)


def const(v, x, y):
    return node(unreal.MaterialExpressionConstant, x, y, r=v)


def op(cls, a, b, x, y, ao="", bo=""):
    n = node(cls, x, y)
    mel.connect_material_expressions(a, ao, n, "A")
    mel.connect_material_expressions(b, bo, n, "B")
    return n


def sat(a, x, y, ao=""):
    n = node(unreal.MaterialExpressionSaturate, x, y)
    mel.connect_material_expressions(a, ao, n, "")
    return n


Mul, Add, Sub, Div = (unreal.MaterialExpressionMultiply, unreal.MaterialExpressionAdd,
                      unreal.MaterialExpressionSubtract, unreal.MaterialExpressionDivide)

# Vertex alpha: the mesh's own fade towards the barriers and the outer edge.
vc = node(unreal.MaterialExpressionVertexColor, -1800, -400)

# Soft where the sheet cuts through the ground and anything standing in it.
fade_dist = scalar("FadeDistance", 120.0, -1800, -200)
dfade = node(unreal.MaterialExpressionDepthFade, -1500, -200)
mel.connect_material_expressions(fade_dist, "", dfade, "FadeDistance")

# Clear near the camera (the machines and the road in front stay sharp).
pdepth = node(unreal.MaterialExpressionPixelDepth, -1800, 0)
near = scalar("Near", 600.0, -1800, 120)
ramp = scalar("Ramp", 1500.0, -1800, 240)
cfade = sat(op(Div, op(Sub, pdepth, near, -1600, 40), ramp, -1400, 100), -1200, 100)

# Patchy: low-frequency noise in world space, drifting slowly sideways.
wpos = node(unreal.MaterialExpressionWorldPosition, -2000, 400)
t = node(unreal.MaterialExpressionTime, -2000, 560)
drift = node(unreal.MaterialExpressionConstant3Vector, -2000, 680, constant=unreal.LinearColor(1.0, 0.45, 0.0, 0.0))
drift_speed = scalar("Drift", 15.0, -2000, 800)
moving = op(Add, wpos, op(Mul, op(Mul, t, drift_speed, -1800, 600), drift, -1650, 650), -1500, 450)
nscale = scalar("NoiseScale", 0.0018, -1500, 600)
npos = op(Mul, moving, nscale, -1350, 500)
noise = node(unreal.MaterialExpressionNoise, -1150, 500, scale=1.0, quality=1, levels=3, output_min=0.0, output_max=1.0,
             noise_function=unreal.NoiseFunction.NOISEFUNCTION_GRADIENT_ALU, turbulence=False, tiling=False)
mel.connect_material_expressions(npos, "", noise, "Position")
patch = op(Add, op(Mul, noise, const(0.8, -1000, 650), -900, 550), const(0.35, -1000, 750), -750, 600)

density = scalar("Density", 0.3, -800, -400)
opacity = op(Mul, op(Mul, op(Mul, density, vc, -600, -400, bo="A"), dfade, -400, -300), op(Mul, cfade, patch, -600, 300), -200, 0)
mel.connect_material_property(sat(opacity, 0, 0), "", unreal.MaterialProperty.MP_OPACITY)

color = node(unreal.MaterialExpressionVectorParameter, -400, -700, parameter_name="Color",
             default_value=unreal.LinearColor(0.25, 0.27, 0.33, 1.0))
mel.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

mel.recompile_material(m)
eal.save_asset(FULL, only_if_is_dirty=False)
unreal.log("make_ground_mist: done")
