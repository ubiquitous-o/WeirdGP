"""Make /Game/WeirdGP/M_WgpSurface: an opaque lit material for ground surfaces (the track's
asphalt) with bumps and varying shine from a generated detail texture.

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/make_surface_material.py"

Parameters:
  BaseColorTex  colour (sRGB)            x BaseColor (vector)
  DetailTex     sRGB-encoded linear data: R, G = normal X, Y (0.5 = flat), B = roughness 0..1
  NormalStrength  scales the normal's tilt (0 = flat)
  RoughLo / RoughHi  roughness range B maps onto
WgpMat::MakeSurface() fills them; WgpRace uses it for the asphalt.
"""
import unreal

PATH = "/Game/WeirdGP"
NAME = "M_WgpSurface"
FULL = f"{PATH}/{NAME}"
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

if eal.does_asset_exist(FULL):
    m = eal.load_asset(FULL)
    mel.delete_all_material_expressions(m)
else:
    m = unreal.AssetToolsHelpers.get_asset_tools().create_asset(NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())


def node(cls, x, y, **props):
    n = mel.create_material_expression(m, cls, x, y)
    for k, v in props.items():
        n.set_editor_property(k, v)
    return n


def op(cls, a, b, x, y, ao="", bo=""):
    n = node(cls, x, y)
    mel.connect_material_expressions(a, ao, n, "A")
    mel.connect_material_expressions(b, bo, n, "B")
    return n


def const(v, x, y):
    return node(unreal.MaterialExpressionConstant, x, y, r=v)


default_tex = unreal.load_asset("/Engine/EngineResources/DefaultTexture")

# Anti-tiling: every texture is sampled twice, at the mesh UVs and at UVs rotated 37 degrees,
# scaled and shifted, and the two are mixed by a slow world-space noise. A small tile repeated
# many times otherwise lines up into visible straight rows on a long road.
uv = node(unreal.MaterialExpressionTextureCoordinate, -2000, 0)
uv2 = node(unreal.MaterialExpressionCustom, -1800, 100, code="float c = 0.7986, s = 0.6018; return float2(c * UV.x - s * UV.y, s * UV.x + c * UV.y) * 0.731 + float2(0.37, 0.11);",
           output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT2, description="RotatedUV")
ci = unreal.CustomInput()
ci.set_editor_property("input_name", "UV")
uv2.set_editor_property("inputs", [ci])
mel.connect_material_expressions(uv, "", uv2, "UV")
wp = node(unreal.MaterialExpressionWorldPosition, -2000, 400)
noise = node(unreal.MaterialExpressionNoise, -1800, 400, scale=0.006, levels=2, output_min=-1.5, output_max=2.5)
mel.connect_material_expressions(wp, "", noise, "Position")
mix = node(unreal.MaterialExpressionSaturate, -1600, 400)
mel.connect_material_expressions(noise, "", mix, "")


def pair(name, y):
    a = node(unreal.MaterialExpressionTextureSampleParameter2D, -1400, y, parameter_name=name, texture=default_tex)
    b2 = node(unreal.MaterialExpressionTextureSampleParameter2D, -1400, y + 250, parameter_name=name, texture=default_tex)
    mel.connect_material_expressions(uv, "", a, "UVs")
    mel.connect_material_expressions(uv2, "", b2, "UVs")
    l = node(unreal.MaterialExpressionLinearInterpolate, -1150, y + 100)
    mel.connect_material_expressions(a, "RGB", l, "A")
    mel.connect_material_expressions(b2, "RGB", l, "B")
    mel.connect_material_expressions(mix, "", l, "Alpha")
    return l


# Colour.
base_tex = pair("BaseColorTex", -700)
base_col = node(unreal.MaterialExpressionVectorParameter, -900, -100, parameter_name="BaseColor", default_value=unreal.LinearColor(1, 1, 1, 1))
color = op(unreal.MaterialExpressionMultiply, base_tex, base_col, -600, -250)
mel.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR)

# Detail: normal X, Y in R, G; roughness in B.
detail = pair("DetailTex", 200)
rg = node(unreal.MaterialExpressionComponentMask, -1000, 150, r=True, g=True, b=False, a=False)
mel.connect_material_expressions(detail, "", rg, "")
xy = op(unreal.MaterialExpressionSubtract, op(unreal.MaterialExpressionMultiply, rg, const(2.0, -1150, 300), -1000, 150), const(1.0, -1000, 300), -850, 150)
strength = node(unreal.MaterialExpressionScalarParameter, -850, 300, parameter_name="NormalStrength", default_value=1.0)
xy_s = op(unreal.MaterialExpressionMultiply, xy, strength, -700, 200)
nrm = node(unreal.MaterialExpressionAppendVector, -550, 200)
mel.connect_material_expressions(xy_s, "", nrm, "A")
mel.connect_material_expressions(const(1.0, -700, 350), "", nrm, "B")
nrm_n = node(unreal.MaterialExpressionNormalize, -400, 200)
mel.connect_material_expressions(nrm, "", nrm_n, "")
mel.connect_material_property(nrm_n, "", unreal.MaterialProperty.MP_NORMAL)

b = node(unreal.MaterialExpressionComponentMask, -1150, 500, r=False, g=False, b=True, a=False)
mel.connect_material_expressions(detail, "", b, "")
lo = node(unreal.MaterialExpressionScalarParameter, -1000, 600, parameter_name="RoughLo", default_value=0.6)
hi = node(unreal.MaterialExpressionScalarParameter, -1000, 700, parameter_name="RoughHi", default_value=0.95)
rough = node(unreal.MaterialExpressionLinearInterpolate, -700, 550)
mel.connect_material_expressions(lo, "", rough, "A")
mel.connect_material_expressions(hi, "", rough, "B")
mel.connect_material_expressions(b, "", rough, "Alpha")
mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

mel.recompile_material(m)
eal.save_asset(FULL, only_if_is_dirty=False)
unreal.log("make_surface_material: done")
