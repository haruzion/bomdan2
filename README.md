# ボムダン2 (Bomdan 2)

ゲームボーイアドバンス (GBA) 向けの自作アクションゲームです。
爆弾の爆風で床を自陣の色に塗り替えていく「陣取り塗り替え型」で、陣地率50%以上になると階段が開きます（中ボスのいるフロアは、ボスを倒すことで階段が開きます）。全8フロア構成です。

相棒のカレンは、塗った床の上だけで移動・攻撃ができます。爆弾1つが「壁を壊す／敵を倒す／床を塗る／敵の攻撃を防ぐ」という複数の役割を兼ねるのが、本作の設計の核です。

## ビルド方法

devkitPro（devkitARM と libgba）が必要です。

```sh
export DEVKITPRO=/opt/devkitpro   # 導入先に合わせて変更
./build.sh
```

`DEVKITARM` / `LIBGBA` を個別に指定することもできます。生成物は `bomdan2_main.gba` です（`make` だけでもビルドできます）。

## ソース構成

- `source/` — ゲーム本体（C言語）
  - `main.c` — メインループと画面遷移
  - `bomb.c` / `field.c` / `gen_floor.c` — 爆弾と爆風、フィールド、フロア自動生成
  - `enemy.c` / `boss.c` — 敵とボス
  - `karen.c` / `louie.c` — 相棒キャラのAI
  - `herogun.c` / `weapon_gun.c` — 主人公とカレンの銃
  - `item.c` / `route.c` / `rank.c` / `timer.c` / `hitstop.c` / `bumper.c` — アイテム、分岐とランク、制限時間などの仕組み
  - `gd_audio.c` / `gd_bsp.c` / `gd_input.c` / `gd_rng.c` — 自作エンジン層（PSGサウンド、BSPフロア生成、入力、乱数）
  - `*_sprites.h` / `*_stills.h` / `music_data.h` / `text_data.h` — 生成済みデータヘッダ
- `tools/` — 上記データヘッダの生成スクリプト（Python）。元になる画像アセット類はこのリポジトリには含みません
- `docs/SPEC_V1.md` — 設計仕様書

## ライセンス

### MIT ライセンス

本リポジトリの内容は、プログラムコード、生成スクリプト、ビルド関連ファイルに加え、絵（グラフィック）と曲（楽曲）を含む生成済みデータヘッダ類（`source/*_stills.h`、`source/*_sprites.h`、`source/hourly_bg.h`、`source/music_data.h` など）のすべてを、MIT ライセンスのもとで提供します。全文は `LICENSE` を参照してください。

なお、これらのデータは本作のために制作したオリジナルです（AIによる生成を含みます）。

### 例外：フォント字形データ

UI文字列の字形ビットマップ（`source/text_data.h`）は、Noto Sans CJK JP（SIL Open Font License 1.1）をレンダリングして生成したものです（生成スクリプトは `tools/gen_text.py`）。このファイルは第三者の権利物であるため MIT ライセンスの対象ではなく、SIL Open Font License 1.1 に従います。フォントファイル自体は含みません。

### 外部依存

ビルドに使う devkitPro / libgba は外部依存であり、このリポジトリには含みません。
