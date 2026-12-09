"""Make the few assets the game needs, from the command line (no editor clicking):

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/make_assets.py"

/Game/WeirdGP/M_WgpPart: the base material every runtime mesh uses. Parameters:
  BaseColorTex (texture, default white), BaseColor (vector), Roughness (scalar).
Two-sided, so garage meshes look right whatever their winding.
/Game/WeirdGP/M_WgpGhost: translucent orange for hidden parts (ballast). BaseColor, Opacity.
/Game/WeirdGP/M_WgpGlow: unlit glow (showroom, course lights). Color, Strength.
"""
import unreal

PATH = "/Game/WeirdGP"
NAME = "M_WgpPart"
FULL = f"{PATH}/{NAME}"

eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

if eal.does_asset_exist(FULL):
    mat = eal.load_asset(FULL)
    mel.delete_all_material_expressions(mat)
    unreal.log(f"make_assets: rebuilding {FULL}")
else:
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(NAME, PATH, unreal.Material, unreal.MaterialFactoryNew())
    unreal.log(f"make_assets: created {FULL}")

mat.set_editor_property("two_sided", True)

tex = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -700, -100)
tex.set_editor_property("parameter_name", "BaseColorTex")
tex.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))

col = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -700, 200)
col.set_editor_property("parameter_name", "BaseColor")
col.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))

mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -350, 50)
mel.connect_material_expressions(tex, "RGB", mul, "A")
mel.connect_material_expressions(col, "", mul, "B")
mel.connect_material_property(mul, "", unreal.MaterialProperty.MP_BASE_COLOR)

rough = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -350, 300)
rough.set_editor_property("parameter_name", "Roughness")
rough.set_editor_property("default_value", 0.6)
mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

mel.recompile_material(mat)
eal.save_asset(FULL, only_if_is_dirty=False)


# /Game/WeirdGP/M_WgpGhost: translucent, for parts that are not in the glb and do not
# collide (e.g. the ballast weight): BaseColor (vector), Opacity (scalar).
GHOST = f"{PATH}/M_WgpGhost"
if eal.does_asset_exist(GHOST):
    ghost = eal.load_asset(GHOST)
    mel.delete_all_material_expressions(ghost)
else:
    ghost = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_WgpGhost", PATH, unreal.Material, unreal.MaterialFactoryNew())
ghost.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
ghost.set_editor_property("two_sided", True)
# The ballast sits inside the machine's body: draw it through the surfaces around it.
ghost.set_editor_property("disable_depth_test", True)
gcol = mel.create_material_expression(ghost, unreal.MaterialExpressionVectorParameter, -600, 0)
gcol.set_editor_property("parameter_name", "BaseColor")
gcol.set_editor_property("default_value", unreal.LinearColor(1.0, 0.45, 0.05, 1.0))
mel.connect_material_property(gcol, "", unreal.MaterialProperty.MP_BASE_COLOR)
glow = mel.create_material_expression(ghost, unreal.MaterialExpressionMultiply, -300, 150)
glow.set_editor_property("const_b", 0.35)
mel.connect_material_expressions(gcol, "", glow, "A")
mel.connect_material_property(glow, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
gop = mel.create_material_expression(ghost, unreal.MaterialExpressionScalarParameter, -600, 300)
gop.set_editor_property("parameter_name", "Opacity")
gop.set_editor_property("default_value", 0.45)
mel.connect_material_property(gop, "", unreal.MaterialProperty.MP_OPACITY)
mel.recompile_material(ghost)
eal.save_asset(GHOST, only_if_is_dirty=False)


# /Game/WeirdGP/M_WgpGlow: unlit glowing colour for the showroom and course lights:
# Color (vector) x Strength (scalar) into emissive.
GLOW = f"{PATH}/M_WgpGlow"
if eal.does_asset_exist(GLOW):
    glow_m = eal.load_asset(GLOW)
    mel.delete_all_material_expressions(glow_m)
else:
    glow_m = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_WgpGlow", PATH, unreal.Material, unreal.MaterialFactoryNew())
glow_m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
glow_m.set_editor_property("two_sided", True)
lcol = mel.create_material_expression(glow_m, unreal.MaterialExpressionVectorParameter, -600, 0)
lcol.set_editor_property("parameter_name", "Color")
lcol.set_editor_property("default_value", unreal.LinearColor(1.0, 0.1, 0.1, 1.0))
lstr = mel.create_material_expression(glow_m, unreal.MaterialExpressionScalarParameter, -600, 250)
lstr.set_editor_property("parameter_name", "Strength")
lstr.set_editor_property("default_value", 4.0)
lmul = mel.create_material_expression(glow_m, unreal.MaterialExpressionMultiply, -300, 100)
mel.connect_material_expressions(lcol, "", lmul, "A")
mel.connect_material_expressions(lstr, "", lmul, "B")
mel.connect_material_property(lmul, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
mel.recompile_material(glow_m)
eal.save_asset(GLOW, only_if_is_dirty=False)
unreal.log("make_assets: done")
