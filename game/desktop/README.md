# WeirdGP ゲーム（Unreal Engine）

日用品が学習した動きで走るレースゲームの Unreal 側。いまは暫定構成で、**物理（MuJoCo）と方策の推論は Python のサイドカー**（`Sim/wgp_server.py`）が受け持ち、Unreal は描画・入力・レース進行だけをする。なぜそうしたかは [../docs/unreal.md](../docs/unreal.md)。

## 必要なもの

- Unreal Engine 5.8（5.7 以降。`WeirdGP.uproject` の EngineAssociation は `5.8`）
- Visual Studio 2026（MSVC 14.50.35723 以降）か VS 2022 17.14（MSVC 14.44.35211 以降）。「C++ によるゲーム開発」ワークロード。**MSVC 14.40〜14.43 は UE 5.8 が使用禁止にしている**
- [uv](https://docs.astral.sh/uv/) が PATH にあること。`../../lab` で `uv sync` 済みであること（サイドカーは lab の環境で動く）

## 初回だけ

1. C++ をビルドする（エディタ用）

```powershell
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat" WeirdGPEditor Win64 Development "-Project=$PWD\WeirdGP.uproject" -WaitMutex
```

2. 部品のマテリアル `/Game/WeirdGP/M_WgpPart` を作る（すでに `Content/WeirdGP/` にあれば不要。無くてもテクスチャなしで動く）

```powershell
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "$PWD\WeirdGP.uproject" -run=pythonscript "-script=$PWD\Scripts\make_assets.py" -unattended
```

どちらも `game` フォルダで実行する。

## 動かす

```powershell
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe" "$PWD\WeirdGP.uproject" -game
```

- 全画面（ボーダーレス）で起動する。F11 でウィンドウ ⇔ 全画面を切り替える（どの画面でも効く）。ウィンドウで起動したいときは `-windowed -ResX=1600 -ResY=900` を付ける（自動テストはこちら）
- 最初の起動はシェーダのコンパイルで数分かかる
- 起動するとゲームが `uv run --project ../../lab python -u Sim/wgp_server.py --once` を自動で立ち上げる（10 秒ほどかかる。タイトル画面の下に状態が出る）。ゲームを閉じるとサイドカーも終わる
- エディタで `WeirdGP.uproject` を開いて Play（PIE）でも動く

起動オプション:

| オプション | 意味 |
|---|---|
| `-WgpLab=<dir>` | lab フォルダ（既定 `../../lab`） |
| `-WgpPort=<n>` | サイドカーのポート（既定 8790） |
| `-WgpNoLaunch` | サイドカーを自動で起動しない。手で `uv run --project ../../lab python Sim/wgp_server.py` を立ててから使う |
| `-WgpUv=<exe>` | uv の場所（PATH にないとき） |
| `-windowed` / `-ResX=<n> -ResY=<n>` | 全画面にせずウィンドウで起動する |
| `-WgpAutoFullscreen=<秒>` | 自動テスト中、指定秒ごとに F11 を押し、1 秒後にウィンドウの状態をログ（`autotest: fullscreen`）に出して `WgpAuto_fs_<n>_{full,window}.png` を撮る |
| `-WgpAutoTest=<run\|first>` | 自動テスト。タイトル → その機体で1人プレイ（play.py の `--dry-run` と同じ台本の運転）→ リザルト → 終了。スクショを `Saved/Screenshots/WgpAuto_{menu,race,results}.png`、結果を `Saved/Logs/WeirdGP.log`（`autotest:`）に出す。最長 600 秒。`-WgpAutoTest=menu` はレースをせず、パッド入力でタイトル → 機体選択を開いて一番下まで送り、`WgpAuto_{machines,machines_end}.png` を撮って終わる。`-WgpAutoTest=select` はストイックの機体選択（読み込み中 → 一番小さい機体 → 一番大きい機体 → 出走に入れる）から観戦までを通し、`WgpAuto_select_{loading,1,big,2,emote,3}.png` と `WgpAuto_race_*.png` を撮る。`-WgpAutoTest=watch` は NPC だけのストイックレースで観戦カメラを台本どおりに動かし（回り込み・ズーム → 自由カメラで前進・上昇）、`WgpAuto_watch_{follow,orbit,free}.png` を撮る（`-WgpNoIntro` なしなら紹介の各ショットも `WgpAuto_watch_intro<n>_{a,b}.png`） |
| `-WgpAutoSelectMany` | `-WgpAutoTest=select` で、選んだ機体を全部外して（`WgpAuto_select_clear.png`）から 10 台続けて選び（`WgpAuto_select_many.png`）、その顔ぶれでレースする |
| `-WgpWatchOnly` | 配布版用。タイトルはストイック（観戦）と終了だけ選べ、アーケード・マルチプレイ・ガレージは灰色で選べない。`Config/DefaultGame.ini` の `[WeirdGP] WatchOnly=True` でも同じ |
| `-WgpAutoNpc=<n>` | 自動テストの NPC 数 |
| `-WgpPad=<nintendo\|xbox>` | パッドのボタン配置（下の「ゲームパッドのボタン」）。既定は `Config/DefaultGame.ini` の `[WeirdGP] PadLayout`（Nintendo） |
| `-WgpAutoStraight` | 自動テストを直線コースで走らせる |
| `-WgpAutoCircuit` | 自動テストをサーキットで走らせる |
| `-WgpAutoAerial` | watch の最後の 2 秒（と watch_end のスクショ）をコース全体の空撮にする |
| `-WgpAutoWatch=<名前,…>` | `watch` で走らせる run（日付なしの名前なら、その名前のいちばん新しいもの）。例: `"-WgpAutoWatch=drive_ph_laptop,drive_ph_ladder"`（PowerShell ではカンマがあるので引用符で囲む） |

## メニュー

| 項目 | 中身 |
|---|---|
| アーケード 1人プレイ | 機体を選んで楕円コースを走る。NPC 0〜3 台（大きさの近い機体から）。コースは 1 周 30 秒前後になる大きさで、3 周 |
| アーケード マルチプレイ | 2〜4 人のローカル画面分割。P1 から順に機体を選ぶ |
| ガレージ | `lab/wgp/garage.py` を起動してブラウザで http://127.0.0.1:8765 を開く（既に起動していれば開くだけ） |
| ストイックモード | 学習したままの動きと速さ（補助推進なし、操作なし）で NPC が走らせるのを観戦する。最大 4 台 |

コースは機体選択（とストイックの選択画面）の「コース: 楕円 / サーキット / 直線」で切り替える（Y / C で順に回る。初期値はサーキット）。サーキットは直線と円弧をつないだうねったコース（S 字・ヘアピン・キンクあり、1 周は楕円の約 1.8 倍、2 周）。形は `WgpOval.cpp` の `CircuitSegs` で、閉じるように 2 本の直線の長さを解いて決める。物理側は平らな床なので形は自由に変えられる（コーナーは半径 7 単位以上、隣り合うコース同士は 12 単位以上離すこと）。サーキットは真夏の晴天（太陽は高く白く、投光器は消灯、強めのブルームとレンズフレア、遠くの路面に陽炎）、楕円と直線は夕暮れ〜ナイター。陽炎はポストプロセスマテリアル `/Game/WeirdGP/M_WgpHeatHaze`（`Scripts/make_heat_haze.py` を `UnrealEditor-Cmd.exe ... -run=pythonscript` で実行して作る。無ければ陽炎なしで走る）。

レース中は全コースで右下にミニマップ（コースの形と各機体の位置。丸の中の数字が順位、プレイヤーは P1 赤・P2 青・P3 黄・P4 緑、NPC は白、観戦中にカメラが追っている機体は赤い縁取り）。直線はスタートからゴールまで一直線（長さは楕円の 1 周の 5 倍。`WgpRace.cpp` の `StraightLaps`）、1 本走って終わり。投光器・LED・壁・キャッツアイは長さに合わせて並ぶ（投光器は 1 周ぶんの長さに 6 本の間隔）。関節が 1 つの機体（ラップトップ・ホッチキス・脚立）は前後にしか進めず自力で曲がれないので、直線向け。スタートとコースに戻すときの向きは、サイドカーが lab の `Runner.spawn_yaw` で「その機体が実際に進める向き」をコースの進行方向に合わせる。

機体の一覧は、メニューを開くたびに `lab/runs/*/policy.npz` から作り直す。学習中の機体も方策が書き出された時点で出る。出す条件:

- 方策の meta の `machine` が `lab/machines/<machine>.json` にある
- 観測スキーマが今のもの（2）で、重みの入力の大きさが機体と合う
- 初期の箱の機体（`stapler`, `laptop`, `desk_lamp`）と、`_` で始まるフォルダ（試運転）は出さない
- meta の `mode` が `arcade` ならアーケード、無いか `stoic` ならストイックに並ぶ（`drive_` / `move_` はアシストなしなのでストイック側）

run のフォルダ名は `YYYYMMDD_HHMM_<名前>`（lab の train.py が付ける）。画面には先頭の日時と、残りの名前から決めた種類を出す: `ph_*` 本番 / `exp_` 実験 / `free_` 試し・姿勢自由 / `swing_` `mass_` `wide_` 試し・浮いた部品だけ押す / `move_` アシストなし・姿勢自由 / `drive_` アシストなし・前進＋旋回 / `ballast_` アシストなし・重り付き。

glb にノードの無い部品のうち、当たり判定の無いもの（lab が機体の中に入れる重り `ballast_y` など）は、半透明のオレンジの形で描く（`/Game/WeirdGP/M_WgpGhost`。2 cm 未満の運び役 `ballast_x` などは描かない）。

見た目は `lab/machines/<machine>.glb`（ガレージで作ったもの。パーツごとのノードを MuJoCo の body の姿勢で動かす）。glb が無い機体は body.json の当たり判定の箱で描く。glb はスレッドプールで読み込み、使うベースカラーの画像だけを最大 1024 px に縮めてデコードし、セッション中はキャッシュする（`WgpGlbCache`。機体選択で読んだものをレースはそのまま使う）。

### 機体選択（ショールーム）

- 機体は実寸で台座に乗る。台座の大きさとリングの間隔は機体の大きさから決める（大きい機体の隣は間を空ける）
- 大きさは、サイドカーが関節を止めたまま 1.5 秒置いて着地させた後の当たり判定の箱（`start` の `"settle"` と返事の `"aabb"`）。選んでいる機体はその箱の中心を通る縦軸でゆっくり回る
- カメラは選んでいる機体の大きさに合わせて寄り引きし（FOV 40°、右の SPEC と左下の名前に掛からない位置）、平たい機体ほど上から見下ろす
- 画面はすぐ開き、各機体は読み込めたものから台座に現れる（左上に `NOW LOADING n / N`、まだ無い機体の位置に `LOADING`）。時間は `Saved/Logs/WeirdGP.log` の `select:` / `showroom:` / `glb ` / `machine ` の行に出る

## 操作（アーケード）

`lab/wgp/play.py` と同じ。指令は「カメラ基準の方向 × トリガー × ゲーム速度」（ゲーム速度 = body.json の `arcade.speed_max`）。

| | ゲームパッド（XInput） | キーボード（P1 のみ） |
|---|---|---|
| 進む方向（カメラ基準） | 左スティック | 矢印 / WASD |
| 速さ | 右トリガー（ZR / RT） | 押している間 0.9 |
| 全開 | A | Shift |
| カメラを回す | 右スティック | Q / E |
| コースに戻る | − / Back | Enter |
| メニューへ | ＋ / Start | Esc |

- パッドが人数分あればパッド N が PN。足りなければ P1 がキーボード、P2 からパッド 0, 1, … の順
- 機体の上の黄色の矢印が指令、水色が実際の速度（play.py と同じ。Development ビルドのみ）
- コース外に 3 秒、転倒（上向きの軸が 78° 以上傾く）が 3 秒続くと、いる場所の横のコース中央に立て直して戻す（稼いだ進み具合より前には置かない）。NPC は 6 秒進めなくても戻る

ストイックの観戦カメラ（どのパッドでも、キーボードでも動かせる）。追従カメラは機体の進む向き（速度を平滑化したもの。遅いときはコースの向き）の前方から機体を写す:

| | ゲームパッド | キーボード |
|---|---|---|
| 追う機体を切り替え | L / R（LB / RB） | Z / X |
| 追従カメラ ⇔ 自由カメラ | Y | Space / C |
| 視点を戻す | 右スティック押し込み | V |
| 追従: 回り込む / 上下の角度 | 右スティック 左右 / 上下 | A,D または ←→ / R,F |
| 追従: 寄る・引く | 左スティック 上下 | W,S または ↑↓ |
| 自由: 移動 | 左スティック | WASD |
| 自由: 見回す | 右スティック | 矢印、右ドラッグ |
| 自由: 上昇 / 下降 | ZR / ZL（RT / LT） | E / Q |
| 自由: 速く | A | Shift |

メニューはマウス、キーボード（矢印 + Enter / Space、Esc で戻る）、パッド（十字 + A、B で戻る）で操作できる。画面の操作説明（凡例）は英語で、パッドとキーボードの両方を書いている。文字キーが日本語入力（IME）に取られないよう、起動 1 秒後にゲームのウィンドウから IME を切り離す（ログに `ime:`。エディタの PIE では何もしない）。

機体選択:

| | ゲームパッド | キーボード |
|---|---|---|
| 機体を選ぶ | 十字 / 左スティック 左右、L / R | ← → / A,D |
| 学習版を切り替え | 十字 / 左スティック 上下 | ↑ ↓ / W,S |
| 決定（ストイック: 出走に入れる・外す） | A | Enter / Space |
| ストイック: 観戦スタート（アーケード: NPC の数、0 〜 12 − 人数） | X | Tab / N |
| ストイック: 出走を全部外す | −（ビュー） | R / Delete |
| コース: 楕円 → サーキット → 直線 | Y | C |
| 戻る | B | Esc / BackSpace |

### ゲームパッドのボタン

ボタンは**本体に印字された文字**で扱う（A = 決定、B = 戻る）。XInput と Unreal はボタンを位置で呼ぶ（Xbox 配置: 下 A・右 B・左 X・上 Y）ので、どのキーがどの文字かを `Config/DefaultGame.ini` の `[WeirdGP]` で決める:

- `PadLayout=Xbox`（下 A・右 B・左 X・上 Y）/ `Nintendo`（右 A・下 B・上 X・左 Y）/ `Custom`。起動引数 `-WgpPad=xbox|nintendo|custom` でも選べる
- `PadA` / `PadB` / `PadX` / `PadY` に Unreal のキー名を書くと、その文字だけ差し替える（どの配置でも効く）。今の設定は開発機のパッドに合わせた `Custom`: A = `Gamepad_FaceButton_Left`、B = `Gamepad_FaceButton_Bottom`、X = `Gamepad_FaceButton_Top`、Y = `Gamepad_LeftShoulder`（ログで実際に来たキー）
- 肩ボタンを文字に使ったときは、その肩ボタンは機体の切り替え（◀ ▶ / L・R）には使わない
- 画面の操作説明は Xbox 以外なら Nintendo の呼び方（L/R・ZR/ZL・＋/−）
- 押したボタンは `Saved/Logs/WeirdGP.log` に出る。メニューでは `key: Gamepad_FaceButton_Left (= A)` のように Unreal のキー名と文字、レース中は `pad 0 (xinput): pressed Left = A` のように XInput の位置と文字。起動時の `pad layout:` 行に今の割り当てが出る。ボタンが違うときは、これを見て `PadA`〜`PadY` を書き換える

## BGM

レース中は `S_BgmRace`（スタート前の紹介で最後の機体のショットが終わり、カメラがグリッドの後ろへ引き始めるところから）、それ以外（タイトル・機体選択・結果）は `S_BgmMenu` が流れる。紹介の間はメニュー曲を止め、紹介用の SE だけにする。どちらも最後まで流れたら頭からループし、切り替えはフェードでつなぐ（曲は頭から）。音量は `Config/DefaultGame.ini` の `[WeirdGP] BgmVolume`（0 で無音）か起動引数 `-WgpBgm=0.5`。

曲の元は `Audio/bgm_menu.m4a`・`Audio/bgm_race.m4a`。Unreal は AAC を読めないので、WAV にしてから取り込む（`m4a2wav.py` は 48 kHz ステレオにして、頭の無音 0.5 秒を削る）:

```powershell
uv run --with av --with numpy python -I Audio/m4a2wav.py Audio/bgm_menu.m4a Audio/bgm_menu.wav
uv run --with av --with numpy python -I Audio/m4a2wav.py Audio/bgm_race.m4a Audio/bgm_race.wav
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "$PWD\WeirdGP.uproject" -run=pythonscript "-script=$PWD\Scripts\import_audio.py" -unattended
```

WAV は取り込みにだけ使う（`Audio/.gitignore` で除外）。ログには `bgm:` の行が出る。

## スタート前の紹介と SE

レースが始まると、まず**出走機の紹介**: グリッドの後ろの機体から順に、1 機 2.6 秒ずつ、カメラが機体の前を斜めから斜めへパンしながら寄る（左右交互）。左下に名前・和名・二つ名（赤い札）のプレートが滑り込む。紹介の間は全機体がその場で関節を揺らして踊る（選択画面と同じ動き。1 台ずつ少し遅れて始まる）。踊りの間、機体の位置と向きは固定され、傾きは 12° までに抑えるので倒れない（サイドカーの `scripted_step`）。カメラは機体の大きさと位置をゆっくり追うので、踊りで揺れない。踊りはグリッドへ移るところで止め、全機体をスタート位置に置き直す。紹介の音（2 つ）は紹介が終わるまで重ねて鳴らし直す。最後の機体のあと 2.2 秒でカメラが上を回って**全機体の後ろ**へ移動し、スタートゲート全体が入る位置で `READY?` → 3・2・1 → GO（カメラは少しずつ前へ寄る）。GO のあと、プレイヤーがいるレースは 1.8 秒この後ろからのショットのまま機体が走り出すのを見せ、そこから 1.6 秒かけて各プレイヤーのカメラへなめらかに移る。観戦（ストイック）は GO と同時に**全機体を前から**映すショットになり、3 秒後に順位表が左の外から上の行から順に滑り込むのと同時に、カメラが**1 位の機体**へ寄る。観戦中の R / L（Z / X、トリガー）はフォーカスを順位の 1 つ下 / 1 つ上の機体へ移す。出走は最大 12 台（`WgpMaxRacers`）。グリッドは 1 列 4 台までで、それより多いと後ろの列に並ぶ。紹介中は A / Enter / Space でグリッドへの移動まで飛ばせる。`-WgpNoIntro` で紹介なし。

| 音 | いつ | 元 |
| --- | --- | --- |
| `S_SeCursor` | メニューのカーソル移動（タイトルの上下、機体選択の ◀▶・走り・コース・NPC 数、ボタン間の移動） | `Audio/se_cursor.mp3`（ロボットを殴る） |
| `S_SeConfirm` | 決定（タイトルの項目、機体選択の A・観戦スタート、ボタン） | `Audio/se_confirm.mp3`（強く殴る） |
| `S_SeIntroA` + `S_SeIntroB` | 紹介の間、重ねて（B は 2.5 秒目から再生して盛り上がりを 2 機目に合わせる）。グリッドへ移るとき 1.8 秒でフェードアウト | `Audio/se_intro_a.mp3`・`se_intro_b.mp3` |
| `S_SeCount` / `S_SeGo` | 3・2・1 と GO | `Audio/make_countdown.py` で合成（低いポン×3、1 オクターブ上のポーン） |
| `S_SeCheerA` + `S_SeCheerB` | 最初の 1 機がゴールしたとき、重ねて | `Audio/se_cheer_a.mp3`・`se_cheer_b.mp3` |

SE の音量は `[WeirdGP] SeVolume`（0 で無音）か `-WgpSe=0.5`。mp3 も m4a と同じく `m4a2wav.py` で WAV にしてから `Scripts/import_audio.py` で取り込む（`"-only=S_SeCount,S_SeGo"` で一部だけ）。ログには `race: intro …`・`race: … wins, cheer`・`bgm:` が出る。

## デバッグ表示とフォント

- 機体の上の矢印（指令＝黄、実速度＝水色）、バラスト（重り）のオレンジの半透明マーカー、画面左下の操作説明、プレイヤー HUD の PROGRESS / COMMAND 行は、ふだんは出さない。レース中に **F3 かパッドの左スティック押し込み**で出す・消す。`-WgpDebug` で最初から出す。ログに `debug drawing on/off`。
- オーバルは常に 3 周、サーキットは 2 周（直線は 1 本）。
- 文字は大きさでフォントを分ける（英数字も日本語も同じ）: 28 以上は `Content/Fonts/DelaGothicOne-Regular.ttf`（Dela Gothic One、極太。タイトル・機体名・数字）、それより小さいのは `MPLUS1p-Bold.ttf`（M PLUS 1p Bold。ラベルや操作説明）。どちらも SIL OFL 1.1 で、ライセンスは同じフォルダの `*-OFL.txt`。`WgpFont::Style` が選ぶ（境目は `WgpFont::BigSize`。Dela は幅が広いので、頼まれた大きさの `BigScale` = 0.8 倍で描く）。エンジン標準のフォントは使わない（予備フォントだと漢字が中国風の字形になるため）。ttf は実行時にディスクから読むので、パッケージには `DirectoriesToAlwaysStageAsNonUFS=(Path="Fonts")` で同梱する。
- スタート / ゴールのゲートの「WEIRD GP」は、Dela Gothic One で描いた画像 `Content/Textures/gate_weirdgp.png`（`uv run --with pillow python -I Scripts/make_gate_texture.py` で作る）を梁の両面に貼っている（実行時にディスクから読むので、パッケージでは `Textures` も非 UFS で同梱する）。カウントダウンの後ろからのショットにゲートの看板が入る。
- トップ画面は、曲がれる機体（`steer_` の run、関節 2 以上）から 1 台を選び、ショールームと同じ黒と赤のステージ（艶のある黒い床、走るラインの両脇に赤い光の破線、黒と赤の板、赤い霧）をサーキットの形で疾走させ、カメラが前方斜めから追い続ける（`AWgpGameMode::StartDemo` / `FWgpRaceSetup::bDemo`。カウントダウンも HUD もなく終わらない）。`-WgpTitleMachine=microscope` のように機体名（`ph_` 等の接頭辞なしでも可）で固定できる。
- コース外の作り込み（`BuildCourse` の最後）：メインストレートの右に観客入りのスタンド（屋根・照明つき）、左にピットガレージとコントロールタワー、ストレート沿いにスポンサー看板（架空の 8 社。`Content/Textures/billboards.png`、`uv run --with pillow python -I Scripts/make_billboard_texture.py` で作る）、全コーナーの外側にタイヤバリア。ほかのコースに近すぎる場所や、ストレートが短すぎる場合（小さいオーバルなど）は置かない。
- 観戦では、順位表（左上）は紹介とカウントダウンの間は出さず、GO から出す。


## 配布ビルド（itch.io）

uv も `../../lab` もない PC で動く Windows 版を作る。

```
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun "-project=$PWD\WeirdGP.uproject" -platform=Win64 -clientconfig=Shipping -build -cook -stage -pak -archive "-archivedirectory=$PWD\Dist" -nop4 -utf8output -nocompileeditor -unattended
uv run --project ../../lab python Scripts/make_dist.py Dist/Windows/WeirdGP --zip Dist/WeirdGP-win64.zip
```

`make_dist.py` が `Dist/Windows/WeirdGP/Runtime/` に Python 本体・numpy・MuJoCo（lab の環境からコピー。ダウンロードはしない）と、機体・`policy.npz` を入れる。ゲームは `Runtime/python/python.exe` があればそれでサイドカーを起動する（なければ今までどおり uv）。`Runtime/dist.txt` が配布版の設定で、観戦専用メニュー（`--all-modes` で外せる）と Xbox 配置のパッドになる。サイドカーは torch を読まない（`wgp/policy_np.py`）。zip には `.pdb` を入れない。`Dist/` は git に入れない。
