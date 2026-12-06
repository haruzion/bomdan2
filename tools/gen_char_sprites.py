#!/usr/bin/env python3
"""主人公／カレンの 16x32 スプライト（向き＋歩行アニメーション）を
GBA 用 C ヘッダへ変換する。

入力は animation_assets/unified_frames/ の indexed PNG（Pモード、
index0=透過、15色、キャラごとに全ポーズ共通パレット）。
統一フレームの用意は tools/prep_char_frames.py（主人公は高さ優先で
再変換＋共通パレット再量子化、カレンは Gemini 到着素材の変換済み
フレームをそのまま使用）。

フレーム順（[dir][walk] の行優先で 6 フレーム）:
  dir: 0=正面(front) 1=背面(back) 2=横(side、右向き。左は H-Flip)
  walk: 0=立 1=歩行

出力 source/char_sprites.h:
  - heroTiles / karenTiles: [6][512]。16x32・256色OBJ・1Dマッピング順の
    タイルバイト列（8x8タイル = 64バイト、タイルは左→右・上→下）。
    ピクセル値は OBJ パレットの絶対インデックスにリマップ済み
    （主人公 = 32+idx、カレン = 48+idx、0 は透過のまま）。
  - heroPal / karenPal: PNG パレットを GBA BGR15 に変換した u16 配列
    （添字は PNG のパレットインデックス。VRAM 側では base+idx に置く）。

再実行: python3 tools/prep_char_frames.py && python3 tools/gen_char_sprites.py
"""
import os

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN_DIR = os.path.dirname(HERE)
SRC_DIR = os.path.join(MAIN_DIR, "..", "animation_assets", "unified_frames")
OUT_PATH = os.path.join(MAIN_DIR, "source", "char_sprites.h")

FRAMES = ["front_stand", "front_walk", "back_stand", "back_walk",
          "side_stand", "side_walk"]
CHARS = [
    # (name, OBJ palette base)
    ("hero", 32),
    ("karen", 48),
]
W, H = 16, 32


def bgr15(r, g, b):
    return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def convert_frame(name, frame, base):
    fname = f"{name}_{frame}_16x32_indexed.png"
    path = os.path.join(SRC_DIR, fname)
    img = Image.open(path)
    if img.mode != "P":
        raise SystemExit(f"{fname}: Pモードでない ({img.mode})")
    if img.size != (W, H):
        raise SystemExit(f"{fname}: サイズが {img.size} で 16x32 でない")
    pal = img.getpalette()
    idx = list(img.getdata())
    used = sorted(set(idx))
    if used[0] != 0 or used[-1] > 15:
        raise SystemExit(f"{fname}: インデックス範囲が不正 {used}")
    # タイル化（1Dマッピング順）＋パレットインデックスのリマップ
    tiles = []
    for ty in range(H // 8):
        for tx in range(W // 8):
            for r in range(8):
                for c in range(8):
                    v = idx[(ty * 8 + r) * W + tx * 8 + c]
                    tiles.append(0 if v == 0 else v + base)
    return tiles, pal, used


def convert(name, base):
    all_tiles = []
    pal0 = None
    for frame in FRAMES:
        tiles, pal, used = convert_frame(name, frame, base)
        if pal0 is None:
            pal0 = pal
        elif pal != pal0:
            raise SystemExit(f"{name}: {frame} のパレットが他フレームと不一致")
        all_tiles.append(tiles)
        print(f"{name}_{frame}: {len(tiles)} bytes, 使用色 {len(used) - 1} 色")
    pal15 = []
    for i in range(16):
        r, g, b = pal0[i * 3], pal0[i * 3 + 1], pal0[i * 3 + 2]
        pal15.append(bgr15(r, g, b))
    return all_tiles, pal15


def fmt_bytes(data, per=16):
    lines = []
    for i in range(0, len(data), per):
        lines.append("  " + ", ".join(f"0x{v:02X}" for v in data[i:i + per]) + ",")
    return "\n".join(lines)


def fmt_u16(data, per=8):
    lines = []
    for i in range(0, len(data), per):
        lines.append("  " + ", ".join(f"0x{v:04X}" for v in data[i:i + per]) + ",")
    return "\n".join(lines)


def main():
    parts = []
    parts.append("// 生成ファイル：tools/gen_char_sprites.py が animation_assets/")
    parts.append("// unified_frames の 16x32 変換済み indexed PNG から生成する。")
    parts.append("// 手で編集しないこと（フレーム素材の用意は tools/prep_char_frames.py）。")
    parts.append("#ifndef CHAR_SPRITES_H")
    parts.append("#define CHAR_SPRITES_H")
    parts.append("")
    parts.append("// フレーム添字：dir（0=正面 1=背面 2=横）*2 + walk（0=立 1=歩行）")
    parts.append("#define CHAR_DIR_FRONT 0")
    parts.append("#define CHAR_DIR_BACK  1")
    parts.append("#define CHAR_DIR_SIDE  2")
    parts.append("")
    for name, base in CHARS:
        all_tiles, pal15 = convert(name, base)
        up = name.upper()
        parts.append(f"#define {up}_PAL_BASE {base}   // OBJパレット内の配置先（+idx）")
        parts.append(f"static const u16 {name}Pal[16] = {{")
        parts.append(fmt_u16(pal15))
        parts.append("};")
        parts.append(f"static const u8 {name}Tiles[6][512] = {{")
        for fi, tiles in enumerate(all_tiles):
            parts.append(f"  {{  // {FRAMES[fi]}")
            parts.append(fmt_bytes(tiles))
            parts.append("  },")
        parts.append("};")
        parts.append("")
        print(f"{name}: 6 frames x 512 bytes, base {base}")
    parts.append("#endif")
    with open(OUT_PATH, "w") as f:
        f.write("\n".join(parts) + "\n")
    print("wrote", OUT_PATH)


if __name__ == "__main__":
    main()
