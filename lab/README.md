# wgp-lab（フェーズ0）

日用品を MuJoCo 上で強化学習し、「目標速度ベクトル」に従って動けるか確かめる実験場。
Unreal なし、Python のみ。設計は [../docs/design.md](../docs/design.md)。

## 使い方

```bash
uv sync
```

```bash
uv run python -m wgp.train stapler --iters 600
```

```bash
uv run python -m wgp.course stapler --video
```

```bash
uv run python -m wgp.check
```

- `train`: 学習。`runs/<機体>/policy.npz`（方策の重み）と `log.csv` を出す
- `course`: NPC ドライバーで楕円コースを1周。`runs/<機体>/lap.json`（合否）、`lap.png`（軌跡）、`lap.mp4`（動画）
- `check`: 学習時の並列シミュレーションと、本番想定の逐次ステップで軌跡が一致するか確認
- `bench`: 平地で直線の最高速（全開指令）と加速（90% に達するまでの秒数）を8方向から測り、`runs/<機体>/bench.json` に書く。`--cmd 0.7` で巡航の追従も測れる

### 自分で操作する（handoff ①）

```bash
uv run python -m wgp.play stapler
```

- ゲームパッド（XInput）: 左スティック = 進む方向（カメラ基準）、右トリガー = 速さ（奥まで引くと全開）、右スティック = カメラを回す、A = 全開、Back = スタートに戻る
- キーボード: 矢印 = 方向、Shift = 全開、Enter = スタートに戻る。マウスでカメラも回せる
- 指令は2種類（観測スキーマ 2）。通常は speed_max の 30〜90% で、その速さに合わせて走る。speed_max ちょうどは「全開」で、体が出せる限りの速さで走る。全開の実際の速さは `wgp.bench` で測る
- 黄色の矢印が指令、水色が実際の速度。ラップタイムは画面左上と終了時に表示し、`runs/<機体>/play/*.csv` に記録する
- いまは Windows のみ。`--dry-run 60` で画面なし・台本入力の動作確認ができる

### GPU で学習する（Windows / Linux + NVIDIA）

```bash
uv run python -m wgp.train stapler --backend gpu --iters 300
```

```bash
uv run python -m wgp.check --gpu
```

- 物理は MuJoCo Warp、観測・報酬・指令は `wgp/env_gpu.py` で CPU 版と同じ式を torch で書いたもの。既定 8192 環境並列
- CUDA 13 以上に対応した NVIDIA ドライバが必要（warp-lang 1.20 の要件）。macOS では入らず、CPU 版だけ使える
- GPU 版は float32、CPU 版は float64 なので軌跡は少しずつずれる。`check --gpu` は観測の式が一致するか（`OK`）と、同じ行動で軌跡がどれだけ離れるかを表示する
- 設計（design.md 4.1）どおり、評価（`course`）は常に CPU 版で行う。CPU 版で微調整するときは `--init <run>` で GPU の学習結果から始められる

### ガレージ（メッシュから機体を作る）

```bash
uv run python -m wgp.assets classic_laptop vintage_stapler   # Poly Haven から assets/ へ（git 管理外）
uv run python -m wgp.garage                                  # http://127.0.0.1:8765
```

1. 素材を読み込む（glTF の y 上を MuJoCo の z 上に回し、床に置いて中心を原点へ）
2. ピースを切り分ける。「つながりで分割」は離れたメッシュごとに分ける（最小 % 未満の小片は近い塊に混ぜる）。「平面で切る」は X/Y/Z 平面で、Shift+ドラッグは画面上で囲んだ三角形を切り出す。H で除外（書き出さない）
3. パーツを作ってピースを割り当てる。最初のパーツが本体（自由に動く）。子パーツに関節を付け、支点はクリックか数値で、軸は X/Y/Z。「試す」スライダで動きを確認
4. 当たり判定はパーツごとの箱（1箱 or ピースごと）。質量は密度×箱の体積か直接入力。関節の力は「力を質量から推定」
5. 「物理で動かす」でサーバの MuJoCo が関節を揺らした結果を再生する（破綻すれば警告）
6. 保存すると `machines/<名前>.json`（body.json）、`.glb`（見た目、パーツごとに1ノード、z 上・メートル）、`.garage.json`（編集用の設定）ができる。保存済みの機体は開き直して編集できる

## 構成

| ファイル | 役割 |
|---|---|
| `machines/*.json` | 機体定義（body.json）。パーツ・関節・質量・素材 |
| `wgp/body.py` | body.json の検証と MJCF 生成 |
| `wgp/env.py` | 並列環境。観測・報酬・指令の生成・カリキュラム |
| `wgp/env_gpu.py` | GPU 版の並列環境（MuJoCo Warp + torch）。`env.py` と同じ課題 |
| `wgp/ppo.py` | PPO と、torch なしの推論（ゲーム側実装の見本） |
| `wgp/train.py` | 学習ループ |
| `wgp/course.py` | 楕円コース、NPC ドライバー、完走判定、描画 |
| `wgp/check.py` | 学習経路と本番経路の軌跡一致テスト |
| `wgp/assets.py` | Poly Haven の CC0 モデルを `assets/<id>/` に取得（出典を `source.json` に記録） |
| `wgp/garage.py`, `garage/` | ガレージ（メッシュ → 機体の編集ツール）。サーバは保存・検証・物理プレビュー |

## 合格条件

楕円コース（直線 16 体長、コーナー半径 8 体長、幅 ±3 体長）を、コース外に出ずに1周する。
