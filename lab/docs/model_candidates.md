# 機体化モデル候補リスト（2026-12-09 調査）

WeirdGP の新しい機体にできそうな、無料で使える3Dモデルの候補です。**まだ1つもダウンロードしていません。**

## 選び方

- 「採否」欄に ✅ をつけてください。
- Poly Haven のモデルは 既存の `lab/wgp/assets.py` の `fetch(asset_id)`でそのまま取り込めます。
- それ以外のモデルは手動でダウンロードします。CC-BY のモデルは作者のクレジット表記が必要です。

## 表の見方

- **分割**：可動部が別メッシュになっているかどうかです。
  - Poly Haven：1k glTF の nodes/meshes を実際に読んで確認しました。
  - Sketchfab：API ではノード構成が分かりません。そのため「アニメーションがある → 部品が分かれている可能性が高い」と推定しています。採用前に Sketchfab の Model Inspector で確認してください。
- **ポリ**：Poly Haven は polycount の値、Sketchfab は faceCount（≒三角形数）の値です。
- **寸法**：Poly Haven API の値（W×D×H、mm と推定）です。
- **優先度**
  - A：部品が分かれていて、すぐ関節を付けられ、シルエットも分かりやすい
  - B：使えるが、手間かクセがある
  - C：分割作業が大きい、または演出用

> **重要な発見：** Poly Haven で「rigged」カテゴリに入っていても、1k glTF では1メッシュのことがあります（bolt_cutters_01、ratchet_wrench、security_camera_01 など）。車椅子・台車・工具ワゴンのような「車輪付きで一番欲しい形」のモデルも、いずれも**単一メッシュ**でした。
> また、Poly Haven には**オフィスチェアと3Dプリンタがありません**。この2つは Sketchfab の CC-BY モデルから選ぶことになります。

---

## 1. Poly Haven（CC0、glTF 1k、assets.py でそのまま取り込めます）

URL はすべて `https://polyhaven.com/a/<id>` です。

| 採否 | 優先度 | id | 名前 | ポリ | 寸法 mm | 分割（nodes/meshes・主な部品） | リグ | 機体としての動き案 |
|---|---|---|---|---|---|---|---|---|
| | **A** | [cannon_01](https://polyhaven.com/a/cannon_01) | 大砲 | 41k | 1233×2302×787 | 46/10：barrel, frame, wheel_01〜04, ball×3 | あり（skin、35 joints） | 車輪4つが分かれていて素直に走る。砲身を振って重心移動する。※skin のため、剛体として扱うにはノードごとに分ける処理が必要 |
| | **A** | [garden_sprinkler_01](https://polyhaven.com/a/garden_sprinkler_01) | 散水スプリンクラー | 8k | 360×249×216 | 5/5：body_main, wheels, spinner, nozzle L/R | なし | 車輪で転がり、回転スピナーをプロペラ兼バランサーにする |
|✅ | **A** | [bench_vice_01](https://polyhaven.com/a/bench_vice_01) | 万力 | 3k | 200×396×272 | 16/4：frame, clamp, dial, bar | あり（skin） | 可動ジョーの伸縮で尺取り虫のように進む |
| | **A** | [vintage_hand_drill](https://polyhaven.com/a/vintage_hand_drill) | 手回しドリル | 8k | 124×139×486 | 5/5：本体 → cog1, cog2, crank, head（階層あり） | なし | 大歯車を車輪にして、クランクで漕ぐ一輪車にする |
| ✅| **A** | [vintage_microscope](https://polyhaven.com/a/vintage_microscope) | 顕微鏡 | 21k | 107×182×400 | 8/8：base, mirror_arm, revolver, eye_piece ほか | なし | 鏡筒を前に倒し込みながら、ミラーアームで地面を蹴る |
|✅ | **A** | [binoculars](https://polyhaven.com/a/binoculars) | 双眼鏡 | 19k | 167×288×77 | 4/4：left, right, column, strap | なし | 左右の鏡筒をタイヤにして、中央ヒンジで操舵する |
| ✅| **A** | [pliers](https://polyhaven.com/a/pliers) | ペンチ | 5k | 55×18×180 | 3/3：pliers_a, pliers_b, pin | なし | 開閉して地面を掴み、跳ねて進む（小さいのでスケールを上げる） |
| ✅| **A** | [tongue_groove_pliers](https://polyhaven.com/a/tongue_groove_pliers) | ウォーターポンププライヤー | 3k | 63×244×14 | 2/2：L, R | なし | コンパスのように開閉して歩く |
|✅ | **A** | [metal_tool_chest](https://polyhaven.com/a/metal_tool_chest) | 工具チェスト | 15k | 685×407×652 | 7/7：chest, lid, hinges, handle L/R, lock | なし | 蓋の開閉で跳ね、取っ手を腕として使う（既存の工具箱と似ている） |
| | B | [drill_press_01](https://polyhaven.com/a/drill_press_01) | ボール盤 | 59k | 366×599×902 | 13/13：handle, lid, gear_a/b, belt, bit ほか | なし | ハンドルを振り回した反動で跳ねる。背が高く重い |
|✅ | B | [adjustable_wrench](https://polyhaven.com/a/adjustable_wrench) | モンキーレンチ | 5k | 68×31×254 | 3/3：本体, jaw, nut | なし | ナットを車輪にし、ジョーの伸縮で蹴る |
| | B | [treasure_chest](https://polyhaven.com/a/treasure_chest) | 宝箱 | 103k | 959×523×619 | 5/5：bottom, lid, handle L/R, lock | なし | 蓋をパクパクさせて跳ぶ「ミミック走法」。ポリ数が多い |
| | B | [ladder_sectioned_01](https://polyhaven.com/a/ladder_sectioned_01) | 3連はしご | 29k | 662×178×2135 | 4/4：section_01〜03, ribbon | なし | 折り畳みと展開を繰り返す尺取り虫。細長く大きい |
|✅ | B | [outdoor_table_chair_set_01](https://polyhaven.com/a/outdoor_table_chair_set_01) | 屋外テーブル＋折りたたみ椅子2脚 | 10k | 776×1831×859 | 3/3：chair_01, chair_02, table | なし | 3つを連結して3両編成の列車にする（脚の折りたたみは分割されていない） |
| | B | [vintage_crutches_01](https://polyhaven.com/a/vintage_crutches_01) | 松葉杖 | 11k | 399×217×1615 | 2/2：crutch01, crutch02 | なし | 2本を交互に突いて竹馬のように歩く |
| | B | [ceiling_fan](https://polyhaven.com/a/ceiling_fan) | シーリングファン | 16k | 1463×1463×516 | 2/2：本体, blades | なし | 羽根で地面を掻くホバー独楽 |
| | B | [power_box_01](https://polyhaven.com/a/power_box_01) | 分電盤ボックス | 21k | 377×418×503 | 2/2：box, door | なし | 扉をフリッパーにして跳ねる |
| | B | [security_camera_02](https://polyhaven.com/a/security_camera_02) | 監視カメラ | 12k | 141×394×209 | 2/2：mount, camera | なし | 首振りの反動で跳ねる |

### Poly Haven：形はいいが単一メッシュのもの（エディタで分割すれば使える）

| 採否 | 優先度 | id | 名前 | ポリ | 動き案 |
|---|---|---|---|---|---|
| | B | [wheelchair_01](https://polyhaven.com/a/wheelchair_01) | 車椅子 | 40k | 大車輪2つとキャスターがあり、形は理想的。分割できれば A |
| | B | [hand_truck](https://polyhaven.com/a/hand_truck) | 台車（二輪） | 13k | 車輪を切り出せば、立ったまま走る二輪車になる |
| | B | [tool_cart](https://polyhaven.com/a/tool_cart) | 工具ワゴン | 29k | キャスター付きの4輪 |
| | C | [BarberShopChair_01](https://polyhaven.com/a/BarberShopChair_01) | 理容椅子 | 4k | 回転座面（オフィスチェア的な動き） |
| | C | [Rockingchair_01](https://polyhaven.com/a/Rockingchair_01) | ロッキングチェア | 12k | 揺れて進む |
| | C | [folding_wooden_stool](https://polyhaven.com/a/folding_wooden_stool) | 折りたたみスツール | 6k | X脚の開閉 |
| | C | [spinning_wheel_01](https://polyhaven.com/a/spinning_wheel_01) | 糸車 | 52k | 大車輪で走る |

参考：その他の単一メッシュ（wooden_ladder_02、standing_chalkboard_01、portable_welding_cart、industrial_storage_cart、tire_pump、metal_detector など）や、glTF の中身を見ていないもの（WetFloorSign_01、flood_lights、mousetrap、measuring_tape_01、gamepad など）もあります。

---

## 2. Sketchfab ほか（CC-BY / CC0。ダウンロードは手動。CC-BY はクレジット必須）

Sketchfab のダウンロード版は glTF/GLB に自動変換されます。NC/ND/Standard/Editorial のライセンスは除外しました。

| 採否 | 優先度 | 名前 | URL | ライセンス（作者） | 形式 | 分割 | リグ | tris | 動き案 |
|---|---|---|---|---|---|---|---|---|---|
|✅ | **A** | Office chair (rigged) | [link](https://sketchfab.com/3d-models/office-chair-rigged-3d3d3d503ed6439585767919610a5bd1) | CC BY（alsoliman905） | glTF/GLB | 一部（背もたれ・座面にボーン、アニメ2） | あり | 2.6k | 座面の回転と背もたれの反動で、キャスターを滑らせて進む |
| | **A** | Wonder I-02 office chair | [link](https://sketchfab.com/3d-models/wonder-i-02-office-chair-b4870b3abfec4ea88cc37ac0484321ea) | CC BY（rongphuongbacfurniture） | glTF/GLB | 可能性高（キャスター・ガスリフト・チルトの記載あり）※未確認 | 未確認 | 134k | ガスリフトの上下でバウンドし、チルトで重心を移す |
| | B | Office Chair | [link](https://sketchfab.com/3d-models/office-chair-2ad9d08d513640fab1199223c5556139) | CC BY（rishabhtrivedi） | glTF/GLB | 可能性高（animated と記載）※未確認 | 未確認 | 124k | 同上（リアル版） |
| | B | Kenney Furniture Kit：Desk Chair | [link](https://poly.pizza/m/CKSz6PB1vO)（[キット](https://kenney.nl/assets/furniture-kit)） | **CC0**（Kenney） | OBJ/glTF | 未確認 | なし | 数百 | ローポリのテスト用機体 |
|✅ | **A** | MetaFactory Ender3（3Dプリンタ） | [link](https://sketchfab.com/3d-models/metafactory-ender3-7bd2182f5fbd4b8980dcc02990818836) | CC BY（m3org） | glTF/GLB | 可能性高（アニメ2）※未確認 | 未確認 | 4.7k | Y軸ベッドのスライドで尺取り虫のように進む。軽量 |
| ✅| **A** | 3D Printer Form 3 | [link](https://sketchfab.com/3d-models/3d-printer-form-3-39495953caf84622a67a25956c0aab74) | CC BY（ionao） | glTF/GLB | 可能性高（アニメ1）※未確認 | 未確認 | 78k | 蓋の開閉とプレートの昇降で跳ねる |
| | **A** | Legendary 3D Printer | [link](https://sketchfab.com/3d-models/legendary-3d-printer-72844dba2f6c4ae9b37c755f01048745) | CC BY（sudo-self） | glTF/GLB | 可能性高（アニメ3）※未確認 | 未確認 | 92k | ヘッドとベッドの往復で推進する |
| | B | Workhorse 3D Printer | [link](https://sketchfab.com/3d-models/workhorse-3d-printer-74a15c93277c4a8485bdd0fa8da8550b) | CC BY（3D Distributed） | glTF/GLB | CAD 由来で分割の可能性大 ※未確認 | なし | 460k | ガントリーの XY 移動で重心を振る（デシメート必須） |
| | B | 3D Printer（Bambu A1 風） | [link](https://sketchfab.com/3d-models/3d-printer-3150a227e54a419e956daba61610e904) | CC BY（bossdeff） | glTF/GLB | 未確認 | なし | 12k | 片持ちアームをハンマーのように振る |
| ✅| **A** | Folding Chair | [link](https://sketchfab.com/3d-models/folding-chair-2a6f12076a0a4a07bcee2685fd9f41a9) | CC BY（Perian） | glTF/GLB | 可能性高（開閉アニメあり） | 未確認 | 3k | 折り畳みと展開で跳ね進む |
| ✅| **A** | stepladder | [link](https://sketchfab.com/3d-models/stepladder-7ece1ee1b602436dbcfb77e4f58ba8e5) | CC BY（TheDrone） | FBX + glTF/GLB | 可能性高 | あり（説明文に記載） | 19k | A字脚を開閉してコンパスのように歩く |
|✅ | **A** | Scissors | [link](https://sketchfab.com/3d-models/scissors-12e963ec058049af9500311b506dea80) | CC BY（NickBassett） | glTF/GLB | 可能性高（アニメ1）※未確認 | 未確認 | 17k | 刃を開閉して二足で歩く |
| | **A** | Desktop Fan White | [link](https://sketchfab.com/3d-models/desktop-fan-white-e80429655d0f4a328d5ab0ff7a1f6c89) | CC BY（CGCroissantV2） | glTF/GLB | 可能性高（アニメ5）※未確認 | 未確認 | 10k | 首振りとファンの推力で走る |
| | B | Modern fold up table | [link](https://sketchfab.com/3d-models/modern-fold-up-table-a18e99581b9d498eb2c49bb0ef7acb9d) | CC BY（ViktorVissing） | glTF/GLB | 可能性高（アニメ1）※未確認 | 未確認 | 21k | 脚を折り畳んで這い、天板をソリにする |
| | B | Scissors Jack | [link](https://sketchfab.com/3d-models/scissors-jack-75fd81f429c74d6dbcc641228334f391) | CC BY（AttriliumTech） | glTF/GLB | 可能性高（多段リンク） | 未確認 | 0.7k | パンタグラフを伸縮させて、バネのように跳ぶ |
| | B | Elegant Umbrella | [link](https://sketchfab.com/3d-models/elegant-umbrella-191e587f4cdc4858ad231fe3855381e1) | CC BY（markus.blend） | glTF/GLB（.blend 付き） | 可能性高（アニメ1）※未確認 | 未確認 | 11k | 開閉で羽ばたいて跳ぶ |
| ✅| B | Turntable ION Vinyl Transport | [link](https://sketchfab.com/3d-models/turntable-ion-audio-vinyl-transport-c7aa526b201e41ad8ae67bf3806cb2e6) | CC BY（TemmieTim） | glTF/GLB | 可能性高（アニメ9） | 未確認 | 23k | トーンアームを脚にし、プラッタの回転の反動で進む |
| | B | Typewriter | [link](https://sketchfab.com/3d-models/typewriter-cf703108d5bd42f0ad3970ea23306aaf) | CC BY（Sierra24） | glTF/GLB | 可能性高（アニメ1）※未確認 | 未確認 | 151k | キャリッジの往復で横歩きする |
| | B | Excavator PC 200（重機枠） | [link](https://sketchfab.com/3d-models/excavator-pc-200-e8a10127918c4a689acd8d91bac88560) | CC BY（fariidmujwadil） | glTF/GLB | 可能性高（アニメ多数） | 未確認 | 117k | ブームとアームで地面を掻いて進む |
| | C | Camera Tripod Slik 38T4 | [link](https://sketchfab.com/3d-models/camera-tripod-slik-38t4-bd4c17d17c394c688cea2294bafc7594) | CC BY（Cymen05） | glTF/GLB | 未確認（アニメなし） | 未確認 | 25k | 3本脚で歩く（分割されていれば A） |
| | C | Ironing Board | [link](https://sketchfab.com/3d-models/ironing-board-50d0f8652a6042f987df466941461cd9) | CC BY（seseeeeee） | glTF/GLB | 未確認 | 未確認 | 50k | X脚の開閉 |
| | C | Wheelbarrow | [link](https://sketchfab.com/3d-models/wheelbarrow-0fd3dd1da381468c86d3bbe50a4db27b) | CC BY（Dave.Maak） | glTF/GLB | 未確認 | 未確認 | 27k | 一輪車 |

見つからなかったもの：CC0／CC-BY のミシンは見つかりませんでした。Sketchfab では、オフィスチェアと3Dプリンタの CC0 版も見つかっていません（CC0 は Kenney / Quaternius のローポリ版だけです）。

---

## 取り込み状況（2026-12-09）

- **Poly Haven の8件は取り込み済みです**（`lab/assets/<id>/`、source.json 付き）。
  - 対象：bench_vice_01、vintage_microscope、binoculars、pliers、tongue_groove_pliers、metal_tool_chest、adjustable_wrench、outdoor_table_chair_set_01
  - このうち bench_vice_01 だけはスキン（skin）付きです。
- **Sketchfab の7件は未取得です。** ダウンロードには Sketchfab へのログインが必要です。
  - 対象：Office chair (rigged)、MetaFactory Ender3、3D Printer Form 3、Folding Chair、stepladder、Scissors、Turntable
  - 手順：各ページの Download から **glTF** を選んで zip を保存し、`lab/assets/<名前>/` に展開します。
  - そのフォルダに source.json（作者・ライセンス CC BY・URL）を置いてください。CC-BY なので、ゲーム内のクレジットにも記載が必要です。

## おすすめの組み合わせ（初回）

1. **cannon_01**：車輪4つが分割済みで、一番走りやすそう。
2. **garden_sprinkler_01**：小さく、車輪とスピナーがある。
3. **vintage_hand_drill**：クランクで漕ぐ一輪車。
4. **pliers**（または tongue_groove_pliers）：最小構成の2リンク歩行。
5. **binoculars**：2つの筒をタイヤにする。
6. Sketchfab から **Office chair (rigged)** と **MetaFactory Ender3**（ユーザーの希望枠、軽量）。

Sketchfab の候補は、採用が決まってから Model Inspector か glTF の中身でノード構成を確認します。
