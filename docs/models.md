# 商用利用できる3Dモデル候補（2026-12-08 調査）

条件: Steam で販売するゲームに同梱でき、かつメッシュを切って関節を付ける（改変）ことが許されるもの。
CC0 を第一候補、CC BY をクレジット付きで可、NC / ND / 研究用データセットは除外。

**まだ1つもダウンロードしていない。** メッシュが可動部ごとに分かれているか、ロゴが入っていないかは、落として Blender で見るまでわからない。

## 第一候補

| 機体 | モデル | 作者 | ライセンス | ポリゴン | 可動部 | 注意 |
|---|---|---|---|---|---|---|
| ホッチキス | [Vintage Stapler](https://polyhaven.com/a/vintage_stapler) | Mateusz Sadek | CC0 | 4K tris | 不明 | 筐体に筆記体ラベルあり。実在ブランドなら消す |
| ラップトップ | [Classic Laptop](https://polyhaven.com/a/classic_laptop) | Arrangemonk | CC0 | 14K tris | 不明（太いヒンジあり） | 画面が DOS 風テクスチャ。商標文字列がないか確認 |
| デスクライト | [Desk Lamp Arm 01](https://polyhaven.com/a/desk_lamp_arm_01) | Kuutti Siitonen / Yann Kervran | CC0 | 26K tris | **リグ付き** | 台座ではなくクランプ式。クランプを「足」にするか、丸台座を足す |
| オフィスチェア | [Office Chair](https://poly.pizza/m/UfKvrZBK6C) | Quaternius | CC0 | 記載なし（ローポリ） | 不明 | キャスターの有無が未確認 |
| 引き出し | [Metal Tool Chest](https://polyhaven.com/a/metal_tool_chest) | John Hutcheson / Yann Kervran | CC0 | 15K tris | **リグ付き**（蓋と引き出し） | 工具箱型。オフィス寄りなら下の代替 |
| 3Dプリンタ | **CC0 は見つからなかった** → 自作を推奨 | — | — | — | — | 下記参照 |

デスクライトと引き出しの2点は、CC0 表記とリグ付き表記をぼく自身でもページ上で確認した。それ以外は調査エージェントがページを開いて確認したもの。

## Poly Haven 候補のパーツ構成（2026-12-08 調査）

Poly Haven の API で 1k の glTF の構造（ノードとメッシュ）を読んで確認した。メッシュ本体はまだダウンロードしていない。Poly Haven は全モデル CC0。寸法は Poly Haven の表記（mm）。

| モデル | 寸法 (mm) | ポリゴン | 別パーツになっている可動部 | 判定 |
|---|---|---|---|---|
| [classic_laptop](https://polyhaven.com/a/classic_laptop) | 652×486×543 | 14K | 本体（キーボード）、画面、スタンド | ◎ 画面のヒンジがそのまま使える |
| [vintage_stapler](https://polyhaven.com/a/vintage_stapler) | 208×47×95 | 4K | 上アーム、台座（＋針） | ◎ アームのヒンジ。ラベルの確認は必要 |
| [metal_toolbox](https://polyhaven.com/a/metal_toolbox) | 400×292×347 | 14K | 本体、蓋（取っ手と留め具が子）、中トレイ | ◎ 蓋のヒンジ、取っ手、トレイ |
| [vintage_wooden_drawer_01](https://polyhaven.com/a/vintage_wooden_drawer_01) | 1715×1007×1091 | 5K | 本体、引き出し6個 | ◎ スライド6本。重量級 |
| [metal_office_desk](https://polyhaven.com/a/metal_office_desk) | 2000×947×788 | 7K | 天板と脚、引き出し6個、トレイ2個 | ◎ スライド多数。最重量級 |
| [electric_stove](https://polyhaven.com/a/electric_stove) | 503×648×859 | 14K | 本体、扉、扉のヒンジ部品、つまみ6個、網、天板 | ○ 扉のヒンジ。つまみは回転機構禁止なので可動範囲を絞るか固定 |
| [wooden_ladder](https://polyhaven.com/a/wooden_ladder) | 959×500×1335 | 8K | 支柱側と踏み板側（脚立の2枚） | ○ 開閉ヒンジ1つ。1自由度なので旋回は要検証 |
| [vintage_lighter](https://polyhaven.com/a/vintage_lighter) | 82×14×66 | 3K | 本体、ヒンジ、ハンマー、フリント | ○ 蓋の開閉。蓋が本体と一体かは要確認。最小（8cm） |
| [CashRegister_01](https://polyhaven.com/a/CashRegister_01) | 600×624×621 | 10K | 本体、引き出し | △ スライド1本だけ。重心移動で進めるかは要検証 |
| [desk_lamp_arm_01](https://polyhaven.com/a/desk_lamp_arm_01) | 617×408×879 | 26K | glTF は一体メッシュ（リグなし） | △ ページはリグ付き表記。リグは .blend にだけあると見られる。.blend を見て骨ごとに切り分ける |
| [mid_century_lounge_chair](https://polyhaven.com/a/mid_century_lounge_chair) | 1009×1190×1169 | 6K | 一体メッシュ | × Blender で手で切る必要あり。元々の可動部もない |
| [utility_box_02](https://polyhaven.com/a/utility_box_02) | 920×432×1120 | 6K | 一体メッシュ | × 扉が分かれていない。手で切る |
| [korean_public_payphone_01](https://polyhaven.com/a/korean_public_payphone_01) | 401×301×740 | 48K | 一体メッシュ | × 受話器も一体。実在の事業者ロゴの有無も要確認 |

## 代替候補

| 機体 | モデル | 作者 | ライセンス | メモ |
|---|---|---|---|---|
| ホッチキス | [Stapler](https://poly.pizza/m/mQ9uliJkPK) | CreativeTrio | CC0 | ローポリ |
| ラップトップ | [Laptop](https://poly.pizza/m/GnbwSUiVty) | Kenney | CC0 | ローポリ、汎用形状 |
| デスクライト | [Industrial Pipe Lamp](https://polyhaven.com/a/industrial_pipe_lamp) | Mateusz Sadek | CC0 | 9K tris |
| デスクライト | [Desk Lamp](https://poly.pizza/m/SF3cZuqW3s) | CreativeTrio | CC0 | ローポリ |
| オフィスチェア | [Desk Chair](https://poly.pizza/m/CKSz6PB1vO) | Kenney | CC0 | ローポリ |
| オフィスチェア | [Office Chair](https://sketchfab.com/3d-models/office-chair-b228a29fa84544c2be501c295653ffe7) | Red Fox / nokillnando | CC BY 4.0 | 9.4K faces。クレジット必須 |
| 引き出し | [Vintage Wooden Drawer 01](https://polyhaven.com/a/vintage_wooden_drawer_01) | James Ray Cock | CC0 | 6段の木製キャビネット、5K tris |
| 引き出し | [Drawer Cabinet](https://polyhaven.com/a/drawer_cabinet) | Ulan Cabanilla | CC0 | 26K tris |
| 引き出し | [Drawer](https://poly.pizza/m/N3ERi89OeO) | Quaternius | CC0 | ローポリ |

## 3Dプリンタ

CC0 の候補はゼロ。見つかったのは CC BY 4.0 のみ。

| モデル | 作者 | ライセンス | メモ |
|---|---|---|---|
| [3D printer](https://sketchfab.com/3d-models/3d-printer-da718613cdab4eee82fd41f3402cf688) | Petar_Trichkov | CC BY 4.0 | 2.3K faces、汎用形状、ブランドなし。使うならこれ |
| [3D Printer](https://sketchfab.com/3d-models/3d-printer-0e825a8d48b14bee883a131fe029d4fc) | Gregsterius | CC BY 4.0 | 58K faces。実機の再現かどうか要確認 |

実在機種（Bambu Lab、Prusa、Ultimaker、Anycubic 等）を再現したモデルは、メッシュのライセンスが自由でも商標・意匠のリスクがあるので全部除外した。
3Dプリンタは枠・ベッド・ヘッドの箱型で作りやすい。**自作するのがいちばん安全**。

## 追加機体のネタ（すべて CC0）

- [Pliers](https://polyhaven.com/a/pliers)（ペンチ、Poly Haven）
- [Folding Wooden Stool](https://polyhaven.com/a/folding_wooden_stool)（折りたたみスツール、Poly Haven）
- [Scissors](https://poly.pizza/m/bPoDmWdmdj)（ハサミ、MilkAndBanana）
- [Toaster](https://poly.pizza/m/wALulTo6gm)（トースター、Kenney）

## ライセンスの注意

- **CC0**: クレジット不要、改変・商用・再配布すべて可。Workshop でユーザーに素材として配ることもできる
- **CC BY**: ゲーム内クレジットに作品名・作者・出典URL・ライセンス・「改変あり」を書く。Poly Pizza の CC BY は 3.0、Sketchfab は 4.0
- **Fab Standard License**: ゲームに組み込んで出荷するのは可。ただし素材単体の再配布は不可。フェーズ3で機体パッケージを Workshop 配布する設計と相性が悪いので、公式機体には使わない
- **商標・意匠はメッシュのライセンスと別問題**。ロゴやラベルは出荷前にテクスチャから消す
- **使えないもの**: PartNet-Mobility / ShapeNet（非商用・研究用のみ）。Google Scanned Objects は CC BY 4.0 だが実在商品のスキャンなので避ける

## 未確認

- Sketchfab のライセンスは API 経由で確認。HTML ページ上の表記は目視していない
- OpenGameArt の「stapler」、Printables の3Dプリンタはページが開けず未確認（403）
- BlenderKit の Royalty Free ライセンスの条件は未確認
- ambientCG、Smithsonian、Thingiverse、Objaverse、Fab 無料アセットは個別に調べていない
- 採用時は1点ずつ `assets/LICENSES.md` に出典とライセンスを記録する
