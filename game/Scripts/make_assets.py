"""Make the few assets the game needs, from the command line (no editor clicking):

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/make_assets.py"

/Game/WeirdGP/M_WgpPart: the base material every runtime mesh uses. Parameters:
  BaseColorTex (texture, default white), BaseColor (vector), Roughness (scalar).
Two-sided, so garage meshes look right whatever their winding.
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
unreal.log("make_assets: done")
