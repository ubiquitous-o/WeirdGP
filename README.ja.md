# WeirdGP

[English](README.md) | **日本語**

**日用品で一番速いやつは誰だ！？**

双眼鏡、ペンチ、3Dプリンター、脚立…。脚もタイヤもない日用品が、強化学習（PPO / MuJoCo）で自分の走り方を覚え、夜のサーキットでレースするゲームです。

![WeirdGP](docs/media/weirdgp.gif)

▶ ブラウザで遊ぶ: https://oooubiooo.itch.io/weird-gp

▶ 動画: https://www.youtube.com/watch?v=zEkKrWFAQ9s

## フォルダ構成

| フォルダ | 中身 |
|---|---|
| [`lab/`](lab/README.md) | 機体づくりと学習（Python）。3D モデルから機体を作るガレージ、MuJoCo / MuJoCo Warp での PPO 学習、学習済みの方策（`runs/`） |
| [`game/desktop/`](game/desktop/README.md) | ゲーム本体（Unreal Engine 5.8, C++）。物理と方策の推論は `lab` の環境で動く Python のサイドカーが受け持つ |
| [`game/web/`](game/web/README.md) | ブラウザ版の試作。同じ機体と方策を MuJoCo の WebAssembly 版と three.js で動かす（サーバーも Python も不要） |
| [`docs/`](docs/README.md) | 設計書、引き継ぎ、調査メモ |
| [`CREDITS.md`](CREDITS.md) | 使っている 3D モデルの作者とライセンス |
