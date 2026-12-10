"""Make /Game/WeirdGP/M_WgpHeatHaze: a post-process material that shimmers the picture like
heat haze, more the farther away (scene depth) and nearer the bottom of the frame.

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/make_heat_haze.py"

Parameters: Strength (UV offset, 0 = off), Near / Far (scene depth in cm where it fades in).
WgpRace uses it on the summer circuit.
"""
import unreal

PATH = "/Game/WeirdGP"
NAME = "M_WgpHeatHaze"
FULL = f"{PATH}/{NAME}"
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

if eal.does_asset_exist(FULL):
    m = eal.load_asset(FULL)
    mel.delete_all_material_expressions(m)
else:
    m = unreal.AssetToolsHelpers.get_asset_tools().create_asset(NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())
m.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)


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


def fn(cls, a, x, y, ao=""):
    n = node(cls, x, y)
    mel.connect_material_expressions(a, ao, n, "")
    return n


uv = node(unreal.MaterialExpressionScreenPosition, -2200, 0)
t = node(unreal.MaterialExpressionTime, -2200, 300)
u = node(unreal.MaterialExpressionComponentMask, -2000, -100, r=True, g=False, b=False, a=False)
mel.connect_material_expressions(uv, "ViewportUV", u, "")
v = node(unreal.MaterialExpressionComponentMask, -2000, 100, r=False, g=True, b=False, a=False)
mel.connect_material_expressions(uv, "ViewportUV", v, "")

# Wobble: two crossed sine waves rising with time (hot air goes up).
w1 = fn(unreal.MaterialExpressionSine, op(unreal.MaterialExpressionAdd, op(unreal.MaterialExpressionMultiply, v, const(180.0, -1800, 200), -1600, 100), op(unreal.MaterialExpressionMultiply, t, const(1.6, -1800, 400), -1600, 300), -1400, 200), -1200, 200)
w2 = fn(unreal.MaterialExpressionSine, op(unreal.MaterialExpressionAdd, op(unreal.MaterialExpressionMultiply, u, const(41.0, -1800, -300), -1600, -200), op(unreal.MaterialExpressionMultiply, t, const(0.9, -1800, -500), -1600, -400), -1400, -300), -1200, -300)
w3 = fn(unreal.MaterialExpressionSine, op(unreal.MaterialExpressionAdd, op(unreal.MaterialExpressionMultiply, v, const(97.0, -1800, 600), -1600, 600), op(unreal.MaterialExpressionMultiply, t, const(2.3, -1800, 800), -1600, 800), -1400, 700), -1200, 700)
wob = op(unreal.MaterialExpressionAdd, op(unreal.MaterialExpressionMultiply, w1, w2, -1000, 0), op(unreal.MaterialExpressionMultiply, w3, const(0.5, -1200, 900), -1000, 800), -800, 300)

# Mask: depth between Near and Far, and more towards the bottom of the frame.
depth_tex = node(unreal.MaterialExpressionSceneTexture, -2200, 1200, scene_texture_id=unreal.SceneTextureId.PPI_SCENE_DEPTH)
depth = node(unreal.MaterialExpressionComponentMask, -2000, 1200, r=True, g=False, b=False, a=False)
mel.connect_material_expressions(depth_tex, "Color", depth, "")
near = scalar("Near", 300.0, -2000, 1400)
far = scalar("Far", 2000.0, -2000, 1550)
dmask = fn(unreal.MaterialExpressionSaturate, op(unreal.MaterialExpressionDivide, op(unreal.MaterialExpressionSubtract, depth, near, -1800, 1300), op(unreal.MaterialExpressionSubtract, far, near, -1800, 1500), -1600, 1400), -1400, 1400)
vmask = fn(unreal.MaterialExpressionSaturate, op(unreal.MaterialExpressionMultiply, v, const(1.6, -1800, 1700), -1600, 1700), -1400, 1700)
mask = op(unreal.MaterialExpressionMultiply, dmask, vmask, -1200, 1500)

strength = scalar("Strength", 0.0025, -1000, 1100)
amp = op(unreal.MaterialExpressionMultiply, op(unreal.MaterialExpressionMultiply, wob, mask, -700, 700), strength, -500, 800)
# Mostly sideways, a little up and down.
offset = node(unreal.MaterialExpressionAppendVector, -300, 800)
mel.connect_material_expressions(amp, "", offset, "A")
mel.connect_material_expressions(op(unreal.MaterialExpressionMultiply, amp, const(0.4, -500, 1000), -400, 950), "", offset, "B")
suv = op(unreal.MaterialExpressionAdd, uv, offset, -100, 500, ao="ViewportUV")

scene = node(unreal.MaterialExpressionSceneTexture, 150, 500, scene_texture_id=unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
mel.connect_material_expressions(suv, "", scene, "UV")
rgb = node(unreal.MaterialExpressionComponentMask, 400, 500, r=True, g=True, b=True, a=False)
mel.connect_material_expressions(scene, "Color", rgb, "")
mel.connect_material_property(rgb, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
mel.recompile_material(m)
eal.save_asset(FULL, only_if_is_dirty=False)
unreal.log("make_heat_haze: done")
