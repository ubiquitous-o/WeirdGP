# WeirdGP ゲーム（Unreal Engine）

日用品が学習した動きで走るレースゲームの Unreal 側。いまは暫定構成で、**物理（MuJoCo）と方策の推論は Python のサイドカー**（`Sim/wgp_server.py`）が受け持ち、Unreal は描画・入力・レース進行だけをする。なぜそうしたかは [../docs/unreal.md](../docs/unreal.md)。

## 必要なもの

- Unreal Engine 5.8（5.7 以降。`WeirdGP.uproject` の EngineAssociation は `5.8`）
- Visual Studio 2026（MSVC 14.50.35723 以降）か VS 2022 17.14（MSVC 14.44.35211 以降）。「C++ によるゲーム開発」ワークロード。**MSVC 14.40〜14.43 は UE 5.8 が使用禁止にしている**
- [uv](https://docs.astral.sh/uv/) が PATH にあること。`../lab` で `uv sync` 済みであること（サイドカーは lab の環境で動く）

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
& "$env:USERPROFILE\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe" "$PWD\WeirdGP.uproject" -game -windowed -ResX=1600 -ResY=900
```

- 最初の起動はシェーダのコンパイルで数分かかる
- 起動するとゲームが `uv run --project ../lab python -u Sim/wgp_server.py --once` を自動で立ち上げる（10 秒ほどかかる。タイトル画面の下に状態が出る）。ゲームを閉じるとサイドカーも終わる
- エディタで `WeirdGP.uproject` を開いて Play（PIE）でも動く

起動オプション:

| オプション | 意味 |
|---|---|
| `-WgpLab=<dir>` | lab フォルダ（既定 `../lab`） |
| `-WgpPort=<n>` | サイドカーのポート（既定 8790） |
| `-WgpNoLaunch` | サイドカーを自動で起動しない。手で `uv run --project ../lab python Sim/wgp_server.py` を立ててから使う |
| `-WgpUv=<exe>` | uv の場所（PATH にないとき） |
| `-WgpAutoTest=<run\|first>` | 自動テスト。タイトル → その機体で1人プレイ（play.py の `--dry-run` と同じ台本の運転）→ リザルト → 終了。スクショを `Saved/Screenshots/WgpAuto_{menu,race,results}.png`、結果を `Saved/Logs/WeirdGP.log`（`autotest:`）に出す。最長 600 秒。`-WgpAutoTest=menu` はレースをせず、パッド入力でタイトル → 機体選択を開いて一番下まで送り、`WgpAuto_{machines,machines_end}.png` を撮って終わる。`-WgpAutoTest=watch` は NPC だけのストイックレースで観戦カメラを台本どおりに動かし（回り込み・ズーム → 自由カメラで前進・上昇）、`WgpAuto_watch_{follow,orbit,free}.png` を撮る |
| `-WgpAutoNpc=<n>` | 自動テストの NPC 数 |
| `-WgpAutoStraight` | 自動テストを直線コースで走らせる |
| `-WgpAutoWatch=<名前,…>` | `watch` で走らせる run（日付なしの名前なら、その名前のいちばん新しいもの）。例: `"-WgpAutoWatch=drive_ph_laptop,drive_ph_ladder"`（PowerShell ではカンマがあるので引用符で囲む） |

## メニュー

| 項目 | 中身 |
|---|---|
| アーケード 1人プレイ | 機体を選んで楕円コースを走る。NPC 0〜3 台（大きさの近い機体から）。コースは 1 周 30 秒前後になる大きさで、3 周 |
| アーケード マルチプレイ | 2〜4 人のローカル画面分割。P1 から順に機体を選ぶ |
| ガレージ | `lab/wgp/garage.py` を起動してブラウザで http://127.0.0.1:8765 を開く（既に起動していれば開くだけ） |
| ストイックモード | 学習したままの動きと速さ（補助推進なし、操作なし）で NPC が走らせるのを観戦する。最大 4 台 |

コースは機体選択（とストイックの選択画面）の「コース: 楕円 / 直線」で切り替える。直線はスタートからゴールまで一直線（長さは楕円の 1 周と同じ式）、1 本走って終わり。関節が 1 つの機体（ラップトップ・ホッチキス・脚立）は前後にしか進めず自力で曲がれないので、直線向け。スタートとコースに戻すときの向きは、サイドカーが lab の `Runner.spawn_yaw` で「その機体が実際に進める向き」をコースの進行方向に合わせる。

機体の一覧は、メニューを開くたびに `lab/runs/*/policy.npz` から作り直す。学習中の機体も方策が書き出された時点で出る。出す条件:

- 方策の meta の `machine` が `lab/machines/<machine>.json` にある
- 観測スキーマが今のもの（2）で、重みの入力の大きさが機体と合う
- 初期の箱の機体（`stapler`, `laptop`, `desk_lamp`）と、`_` で始まるフォルダ（試運転）は出さない
- meta の `mode` が `arcade` ならアーケード、無いか `stoic` ならストイックに並ぶ（`drive_` / `move_` はアシストなしなのでストイック側）

run のフォルダ名は `YYYYMMDD_HHMM_<名前>`（lab の train.py が付ける）。画面には先頭の日時と、残りの名前から決めた種類を出す: `ph_*` 本番 / `exp_` 実験 / `free_` 試し・姿勢自由 / `swing_` `mass_` `wide_` 試し・浮いた部品だけ押す / `move_` アシストなし・姿勢自由 / `drive_` アシストなし・前進＋旋回 / `ballast_` アシストなし・重り付き。

glb にノードの無い部品のうち、当たり判定の無いもの（lab が機体の中に入れる重り `ballast_y` など）は、半透明のオレンジの形で描く（`/Game/WeirdGP/M_WgpGhost`。2 cm 未満の運び役 `ballast_x` などは描かない）。

見た目は `lab/machines/<machine>.glb`（ガレージで作ったもの。パーツごとのノードを MuJoCo の body の姿勢で動かす）。glb が無い機体は body.json の当たり判定の箱で描く。

## 操作（アーケード）

`lab/wgp/play.py` と同じ。指令は「カメラ基準の方向 × トリガー × ゲーム速度」（ゲーム速度 = body.json の `arcade.speed_max`）。

| | ゲームパッド（XInput） | キーボード（P1 のみ） |
|---|---|---|
| 進む方向（カメラ基準） | 左スティック | 矢印 / WASD |
| 速さ | 右トリガー | 押している間 0.9 |
| 全開 | A | Shift |
| カメラを回す | 右スティック | Q / E |
| コースに戻る | Back | Enter |
| メニューへ | Start | Esc |

- パッドが人数分あればパッド N が PN。足りなければ P1 がキーボード、P2 からパッド 0, 1, … の順
- 機体の上の黄色の矢印が指令、水色が実際の速度（play.py と同じ。Development ビルドのみ）
- コース外に 3 秒、転倒（上向きの軸が 78° 以上傾く）が 3 秒続くと、いる場所の横のコース中央に立て直して戻す（稼いだ進み具合より前には置かない）。NPC は 6 秒進めなくても戻る

ストイックの観戦カメラ（どのパッドでも、キーボードでも動かせる）:

| | ゲームパッド | キーボード |
|---|---|---|
| 追う機体を切り替え | LB / RB | Z / X |
| 追従カメラ ⇔ 自由カメラ | Y | C |
| 視点を戻す | 右スティック押し込み | V |
| 追従: 回り込む / 上下の角度 | 右スティック 左右 / 上下 | A,D または ←→ / R,F |
| 追従: 寄る・引く | 左スティック 上下 | W,S または ↑↓ |
| 自由: 移動 | 左スティック | WASD |
| 自由: 見回す | 右スティック | 矢印、右ドラッグ |
| 自由: 上昇 / 下降 | RT / LT | E / Q |
| 自由: 速く | A | Shift |

メニューはマウス、キーボード（矢印 + Enter、Esc で戻る）、パッド（十字 + A、B で戻る）で操作できる。

## 構成

| ファイル | 役割 |
|---|---|
| `Sim/wgp_server.py` | サイドカー。`lab/wgp` の `Runner`（numpy 方策、逐次 mj_step、ガード、補助推進力）をそのまま使う。TCP 1 行 1 JSON |
| `Source/WeirdGP/WgpSimSubsystem.*` | サイドカーとガレージのプロセス起動、TCP 通信 |
| `Source/WeirdGP/WgpRace.*` | レース: 50 Hz で step を頼み、指令（play.py の式）、NPC（course.py の pure pursuit）、ラップ・チェックポイント、リスポーン、カメラ |
| `Source/WeirdGP/WgpOval.*` | コース。楕円（`lab/wgp/course.py` の `Oval` と同じ式）と直線 |
| `Source/WeirdGP/WgpGlb.*`, `WgpMachineActor.*` | glb の読み込みと機体の表示 |
| `Source/WeirdGP/WgpInput.*` | XInput（パッド N = プレイヤー N）とキーボード |
| `Source/WeirdGP/SWgpMenu.*` | メニュー（Slate、アセットなし） |
| `Source/WeirdGP/WgpGameMode.*`, `WgpHUD.*` | 画面の切り替え、空と光、HUD |
| `Scripts/make_assets.py` | ベースマテリアルを作るエディタ Python |

マップはエンジンの空の `/Engine/Maps/Entry` を使い、空・光・コース・機体・メニューはすべて C++ から実行時に作る。
