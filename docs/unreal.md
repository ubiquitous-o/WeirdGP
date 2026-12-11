# Unreal 側の構成（フェーズ1の最初の一歩、2026-12-08）

ゲームは `game/desktop/`（UE 5.8 の C++ プロジェクト）。使い方は [../game/desktop/README.md](../game/desktop/README.md)。

## 暫定構成: 物理と推論は Python のサイドカー

design.md 1章・5章の本来の形は「Unreal に MuJoCo を埋め込む薄い自前プラグイン（WgpMuJoCo / WgpSim / WgpPolicy）」。**最初の一歩はそうせず、物理と方策の推論を Python のサイドカー（`game/Sim/wgp_server.py`）に任せ、Unreal は描画・入力・レース進行だけをする**ことにした。

```
Unreal (game/desktop/)                             Python (game/desktop/Sim/wgp_server.py, lab の uv 環境)
  入力 → 指令（play.py の式）                        wgp.arcade.Runner をそのまま使う
  NPC（course.py の pure pursuit）  ── step: 指令 ─▶   numpy 方策 → PD 目標 → mj_step ×10
  ラップ・チェックポイント・リスポーン ◀─ 各 body の xpos/xquat ─  ガード（巻き戻し）、補助推進力
  描画（glb のパーツを body の姿勢で動かす）              （TCP 127.0.0.1:8790、1 行 1 JSON、50 Hz）
```

理由:

1. **学習側と式が絶対にずれない**。観測の組み立て、PD 制御、アーケードの補助推進力、ガードは `lab/wgp/arcade.py` の `Runner` をそのまま呼んでいる。C++ に写すと「観測の並びがずれて方策が壊れる」（design.md 11章のリスク）を最初から抱えることになる。いまは lab 側（観測、補助推進力、らしさ）が毎日変わっているので、写すのは仕様が落ち着いてからの方が安い
2. **body.json → MJCF の生成が Python にしかない**（`wgp/body.py`）。埋め込むにはこれも C++ に写すか、MJCF を書き出す仕組みが要る
3. **メニュー・入力・コース・表示を先に固められる**。物理の置き場所が変わっても、Unreal 側の「指令を出して姿勢を受け取る」境界は同じ

代わりに受け入れていること:

- ゲームの起動に uv と lab の Python 環境（torch を含む数 GB）が要る。配布できる形ではない
- 50 Hz ごとにゲームスレッドで TCP の往復を待つ（ローカルなので 1 機体あたり 1〜2 ms 程度）
- 機体どうしは別々の MuJoCo ワールドで動くので、ぶつからない（handoff.md 6-④「複数機体を同じ世界で」が lab 側でまだ）

## 埋め込みに移るとき

置き換えるのはサイドカーの中身だけで、Unreal 側の境界（`start` / `step` / `place`）はそのまま使える。

1. MuJoCo の C ライブラリを `game/desktop/Plugins/WgpMuJoCo` に同梱（Win / Mac）
2. MJCF の生成: Python で body.json → MJCF を書き出して `.wgp` に入れるか、`body.py` を C++ に写す
3. `Runner.step` を C++ に写す（観測 `env.MachineSpec.observe`、MLP の順伝播 `ppo.NumpyPolicy`、補助推進力 `arcade.assist_acc`、ガード `arcade.Guard`）
4. 「同じ入力で同じ軌跡」のテスト: サイドカーと埋め込み版に同じ指令列を与えて、軌跡の差を `wgp.check` と同じ基準で比べる

## コースと周回

- コースは `lab/wgp/course.py` と同じ形の楕円（直線 = コーナー半径 × 2）。大きさの決め方は course.py と変えた: 体長だけで決めると、どの機体もゲーム速度 0.8 m/s なのに大きい机（2 m）では 1 周 2 分を超えた。いまは **長さを速さから**（いちばん遅い機体の想定速度で 1 周 30 秒）、**幅をいちばん大きい機体から**（片側 2 体長）決め、コーナー半径は幅の 1.5 倍以上にする
- NPC は、プレイヤーの機体と体長の近いものから選ぶ（大きい機体が混ざるとコースが広く長くなるため。design.md 3.4 の階級制の代わり）
- 実測（2026-12-09、学習途中の ph_stapler + NPC の ph_toolbox, ph_lighter）: 3 周 79 秒、1 周 24〜26 秒
- チェックポイントは 8 個。順に通って 1 周。進み具合は play.py と同じ「中心線上の最寄り点の弧長の差」を足していく。インフィールドを横切って跳ばないよう、1 ステップの進みに上限を付けた
- 周回数は 1 レースが 80 秒前後になるよう 1〜3 周に決める（いまのコースの決め方ならほぼ 3 周）
- リスポーン（直前のチェックポイントへ）: 手動（Back / Enter）、コース外 3 秒、転倒 3 秒、NPC が 6 秒進めない

## 決めていないこと・後でやること

- 機体どうしの接触（lab 側で同じ世界に入れてから）
- ストイック用の方策（`mode` が `stoic`）がまだ公式機体に無い。箱の機体のものは非表示にしているので、ストイックモードはいまは空
- `.wgp` パッケージ、`policy.bin` の形式（design.md 3.2）は未確定。いまは `lab/machines/` と `lab/runs/` を直接読む
- Mac ビルド、パッケージ（Shipping）ビルド
