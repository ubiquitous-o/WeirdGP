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

## 合格条件

楕円コース（直線 16 体長、コーナー半径 8 体長、幅 ±3 体長）を、コース外に出ずに1周する。
