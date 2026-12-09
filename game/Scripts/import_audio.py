"""Import the background music (looping) and the sound effects (no editor clicking):

    UnrealEditor-Cmd.exe <path>/WeirdGP.uproject -run=pythonscript -script="<path>/Scripts/import_audio.py"

Sources are Audio/bgm_menu.m4a and Audio/bgm_race.m4a. Unreal does not import AAC, so first
make 48 kHz stereo WAVs next to them (Audio/m4a2wav.py drops the encoder's leading silence):

    uv run --with av --with numpy python -I Audio/m4a2wav.py Audio/bgm_menu.m4a Audio/bgm_menu.wav
    uv run --with av --with numpy python -I Audio/m4a2wav.py Audio/bgm_race.m4a Audio/bgm_race.wav

/Game/WeirdGP/Audio/S_BgmMenu: title, machine select, results.  S_BgmRace: during a race.
Both loop (bLooping). S_SeCursor (menu cursor move) and S_SeConfirm (confirm) play once;
their sources are Audio/se_cursor.mp3 and Audio/se_confirm.mp3, made into WAVs the same way.
S_SeIntroA / S_SeIntroB (se_intro_a.mp3 / se_intro_b.mp3): layered under the entry intro.
S_SeCount / S_SeGo: the countdown beeps, synthesized by Audio/make_countdown.py.
S_SeCheerA / S_SeCheerB (se_cheer_a.mp3 / se_cheer_b.mp3): layered when the first machine finishes.
Import some only: -only=S_SeCount,S_SeGo
"""
import os
import unreal

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "Audio")
DEST = "/Game/WeirdGP/Audio"
TRACKS = {"S_BgmMenu": "bgm_menu.wav", "S_BgmRace": "bgm_race.wav", "S_SeCursor": "se_cursor.wav", "S_SeConfirm": "se_confirm.wav",
          "S_SeIntroA": "se_intro_a.wav", "S_SeIntroB": "se_intro_b.wav", "S_SeCount": "se_count.wav", "S_SeGo": "se_go.wav",
          "S_SeCheerA": "se_cheer_a.wav", "S_SeCheerB": "se_cheer_b.wav"}
ONLY = [a for a in unreal.SystemLibrary.get_command_line().split() if a.startswith("-only=")]
ONLY = ONLY[0][6:].split(",") if ONLY else None

tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
for name, file in TRACKS.items():
    if ONLY and name not in ONLY:
        continue
    src = os.path.normpath(os.path.join(ROOT, file))
    if not os.path.exists(src):
        unreal.log_error(f"import_audio: {src} is missing (make it with Audio/m4a2wav.py)")
        continue
    task = unreal.AssetImportTask()
    task.filename = src
    task.destination_path = DEST
    task.destination_name = name
    task.replace_existing = True
    task.automated = True
    task.save = False
    tools.import_asset_tasks([task])
    full = f"{DEST}/{name}"
    wave = eal.load_asset(full)
    if not wave:
        unreal.log_error(f"import_audio: {full} did not import")
        continue
    looping = name.startswith("S_Bgm")
    wave.set_editor_property("looping", looping)
    eal.save_asset(full, only_if_is_dirty=False)
    unreal.log(f"import_audio: {full} <- {src}, {wave.get_editor_property('duration'):.2f} s, looping={looping}")
