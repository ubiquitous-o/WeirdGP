# web — ブラウザ版

デスクトップ版（`../desktop/`）の観戦モード（STOIC）を、Python もサーバーもなしでブラウザの中で動かす。
流れ（タイトル → エントリー選択 → 機体紹介 → カウントダウン → レース → リザルト）、コース、カメラ、画面、音はデスクトップ版に合わせてある。

公開ページ: https://oooubiooo.itch.io/weird-gp

物理は MuJoCo の公式 WebAssembly 版（`@mujoco/mujoco` 4.1.0、lab の Python 版と同じバージョン）、
方策は JavaScript の行列計算、描画は three.js。

```
npm install                                           # @mujoco/mujoco と three
uv run --project ../../lab python tools/export.py        # 機体・方策・モデルと、デスクトップ版の音・フォント・画像を public/ に書き出す
node tools/compare.mjs                                # Python 版と走った距離を比べる
node tools/race_test.mjs circuit                      # 画面なしでレースを最後まで回す
node tools/serve.mjs                                  # http://127.0.0.1:5173/
uv run --project ../../lab python tools/make_dist.py     # itch.io 用: dist/weirdgp-web.zip（必要なファイルだけ）
```

itch.io では Kind of project を HTML にして zip を上げ、「This file will be played in the browser」に印を付ける。
埋め込みの大きさは自分で決める（画面は 16:9 で作ってあるので 960×540 か 1280×720）。Fullscreen button も付けておく。

- `src/sim.js`: lab のランタイム（`wgp/arcade.py` の Runner、`wgp/env.py` の観測と drive コマンド、
  `wgp/policy_np.py`）と、物理サーバの静止・ダンス（`wgp_server.py` の `scripted_step`）の移植。
- `src/course.js` / `src/race.js`: コースの形（`WgpOval`）とレースの進行（`WgpRace.cpp` のコースの大きさ、グリッド、
  NPC の運転、周回とチェックポイント、復帰、ゴール、順位）。
- `src/camera.js`: 紹介・グリッド・フォーカス・フリーの各カメラ。
- `src/track.js` / `src/scenery.js`: 路面、縁石、バリア、ゲート、観客席、看板、タイヤ、照明塔と夜の照明。
- `src/audio.js`: BGM と効果音。ブラウザは最初のキーかクリックのあとでないと音を出せない。
- `src/main.js` / `index.html`: 画面（1600×900 を基準に拡大縮小）と全体の進行。
- `tools/export.py`: `lab/runs/<run>/policy.npz` と機体の定義から、MJCF・重み・Python 版の参照軌跡を JSON にし、
  glb のテクスチャを縮める。`public/` の下は全部これで作り直せる（git には入れない）。

## デスクトップ版との違い

- 遊べるのは観戦（STOIC）だけ。タイトルは START（機体を選ぶ）のボタンひとつで、音が出ることを知らせる。操作はキーボード（とマウス）。ゲームパッドは使わない。
- 表示はブラウザの言語設定が日本語なら日本語、それ以外は英語（`?lang=ja` / `?lang=en` で指定もできる）。
- 照明: デスクトップ版は照明塔ごとのスポットライトとボリュームフォグ。ブラウザ版は全体を照らす光 2 本と、
  地面に描いた光の輪、うっすらした光の筋で近づけている。レンズフレアやモーションブラーはない。
- エントリー選択: 機体ごとの学習データは最新の 1 本だけ（学習版を選ぶ機能はない）。機体のダンスもない。
- 路面のテクスチャは軽いもの（512 px）に作り直してある。

確認用の URL オプション: `?fps`（フレームレートと処理時間を画面上に出す）、`?mute`（音を出さない）、`?lang=ja` / `?lang=en`。
描画解像度は最大 2560×1440 相当で、45 fps を下回る状態が続くと自動で下げる。
