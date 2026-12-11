# web — ブラウザ版の試作

学習済みの機体を、Python もサーバーもなしでブラウザの中で走らせる試作。
物理は MuJoCo の公式 WebAssembly 版（`@mujoco/mujoco` 4.1.0、lab の Python 版と同じバージョン）、
方策は JavaScript の行列計算、描画は three.js。

```
npm install                                           # @mujoco/mujoco と three
uv run --project ../../lab python tools/export.py        # 機体と方策を public/data/ に書き出す
node tools/compare.mjs                                # Python 版と走った距離を比べる
node tools/serve.mjs                                  # http://127.0.0.1:5173/
```

- `src/sim.js`: lab のランタイム（`wgp/arcade.py` の Runner、`wgp/env.py` の観測と drive コマンド、
  `wgp/policy_np.py`）の移植。今はストイック（観戦）の方策だけ。
- `src/main.js`: 円形コースを周回させて描画する。見た目は当たり判定の形（箱やカプセル）で、glb のモデルはまだ使っていない。
- `tools/export.py`: `lab/runs/<run>/policy.npz` と機体の定義から、MJCF・重み・Python 版の参照軌跡を JSON にする。
- `public/data/` は書き出したもの（`export.py` で作り直せる）。
