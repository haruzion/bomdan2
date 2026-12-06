#!/usr/bin/env python3
"""フェーズB（向き＋歩行アニメーション）用の統一フレーム素材を用意する。

主人公：正面は現行ROM採用中の正面絵（sprite_pipeline/out/hero_16x32.png、
本人が「左版で実装」と決定したもの）をそのまま正とする。それ以外は
高解像度クロップから作り直す：
  - 正面歩行 … 同一シート由来のクロップ（animation_assets/crops）
  - 背面立／歩行 … Gemini API 作り直し素材のクロップ
    （animation_assets/gemini_api_backfix/crops、2026-11-29 本採用）
  - 右向き立／歩行 … 本採用が決まった Gemini 到着素材のクロップ
    （gemini_incoming_2026-11-28/crops）
幅フィット変換のままだとポーズ間で不透明高さが 19〜32px とばらつき、
向き切替・歩行切替で背丈が跳ねる。そのため主人公は「高さ優先」で
再変換する：立＝26px（正面絵の実高に一致）、歩行＝23px（3px の
ステップ沈み込み）に統一し、横はみ出しは中央で切り取る（最大でも
片側 1px 程度）。全6フレームを特徴色予約＋全ポーズ合算 MedianCut の
共通パレットで量子化し、アニメ時の色チラつきを防ぐ。

カレン：Gemini 到着素材は最初からキャラ共通パレットで変換済みで、
方向ごとの立／歩行の高さも揃っている（23/23・26/24・21/21）ため、
indexed PNG をそのまま統一命名でコピーする（正面も到着素材側に統一）。

出力: ~/workspace/bomdan2/animation_assets/unified_frames/
  hero_{front,back,side}_{stand,walk}_16x32_indexed.png + hero_palette.txt
  karen_{front,back,side}_{stand,walk}_16x32_indexed.png + karen_palette.txt

再実行: python3 tools/prep_char_frames.py
"""
import os
import shutil
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.expanduser("~/workspace/bomdan2/sprite_pipeline"))
sys.path.insert(0, os.path.expanduser("~/workspace/bomdan2/animation_assets"))
from convert_anim import build_shared_palette, quantize_with_palette
from convert_sprite import RESERVED_COLORS

B2 = os.path.expanduser("~/workspace/bomdan2")
OUT = os.path.join(B2, "animation_assets", "unified_frames")
BW, BH = 16, 32

HERO_FRONT_STAND = os.path.join(B2, "sprite_pipeline", "out", "hero_16x32.png")
# pose -> (crop path, target opaque height, horizontal scale)
# 背面は当初、原画自体が細身（立アスペクト 0.52 vs 正面 0.65）で
# 「ヒョロい」見た目になったため横方向の拡幅補正（立 x1.25／歩行
# x1.20）を入れていたが、2026-11-29 に Gemini API（gemini-3-pro-image）
# で背面ポーズ自体を作り直し本人が本採用した（新クロップのアスペクト
# 0.67／0.68、拡幅なしで正面と同等帯：立 254px／行幅 9.8、歩行 195／
# 8.9）。そのため背面の wscale は 1.0 に戻した（二重補正防止）。
# 詳細：animation_assets/gemini_api_backfix/RECEIPT.md
HERO_CROPS = {
    "front_walk": (os.path.join(B2, "animation_assets", "crops", "hero_front_walk_crop.png"), 23, 1.0),
    "back_stand": (os.path.join(B2, "animation_assets", "gemini_api_backfix", "crops", "hero_back_stand_crop_new.png"), 26, 1.0),
    "back_walk": (os.path.join(B2, "animation_assets", "gemini_api_backfix", "crops", "hero_back_walk_crop_new.png"), 23, 1.0),
    "side_stand": (os.path.join(B2, "animation_assets", "gemini_incoming_2026-11-28", "crops", "hero_right_stand_crop.png"), 26, 1.0),
    "side_walk": (os.path.join(B2, "animation_assets", "gemini_incoming_2026-11-28", "crops", "hero_right_walk_crop.png"), 23, 1.0),
}

KAREN_INDEXED = {
    "front_stand": "karen_front_stand_16x32_indexed.png",
    "front_walk": "karen_front_walk_16x32_indexed.png",
    "back_stand": "karen_back_stand_16x32_indexed.png",
    "back_walk": "karen_back_walk_16x32_indexed.png",
    "side_stand": "karen_right_stand_16x32_indexed.png",
    "side_walk": "karen_right_walk_16x32_indexed.png",
}
KAREN_SRC_DIR = os.path.join(B2, "animation_assets", "gemini_incoming_2026-11-28", "frames")


def downscale_to_height(rgba, target_h, wscale=1.0):
    """高さ優先の面積平均縮小（convert_sprite.downscale_pixelart と同じ
    アルファ重み付き BOX 縮小）。幅はアスペクト比なりで、16px を超えたら
    中央で切り取り、足元を 16x32 の下端に揃える。wscale は横方向の
    拡幅補正（背面の体格揃え用、それ以外は 1.0）。"""
    tw = max(1, round(rgba.width * target_h / rgba.height))
    arr = np.asarray(rgba).astype(np.float32)
    alpha = arr[:, :, 3:4] / 255.0
    premul = np.dstack([arr[:, :, :3] * alpha, arr[:, :, 3]])
    small = np.asarray(
        Image.fromarray(premul.astype(np.uint8), "RGBA").resize((tw, target_h), Image.BOX)
    ).astype(np.float32)
    if wscale != 1.0:
        nw = max(1, round(tw * wscale))
        small = np.asarray(
            Image.fromarray(small.astype(np.uint8), "RGBA").resize((nw, target_h), Image.BOX)
        ).astype(np.float32)
        tw = nw
    a2 = small[:, :, 3:4] / 255.0
    rgb = np.where(a2 > 0.01, small[:, :, :3] / np.maximum(a2, 0.01), 0)
    rgb = np.clip(rgb, 0, 255)
    alpha_out = np.where(small[:, :, 3] >= 128, 255, 0).astype(np.uint8)
    rgb = np.where(alpha_out[:, :, None] > 0, rgb, 0)
    sprite = Image.fromarray(np.dstack([rgb.astype(np.uint8), alpha_out]), "RGBA")
    canvas = Image.new("RGBA", (BW, BH), (0, 0, 0, 0))
    x0 = (BW - tw) // 2   # negative when wider than 16: centred clip
    canvas.paste(sprite, (x0, BH - target_h))
    return canvas


def write_palette_txt(path, palette):
    with open(path, "w") as f:
        for j, c in enumerate(palette):
            f.write(f"{j+1:2d}: #{c[0]:02X}{c[1]:02X}{c[2]:02X}  RGB{c}\n")


def main():
    os.makedirs(OUT, exist_ok=True)
    # ---- hero: canonical front + height-normalised crops, one palette
    frames = {}
    front = Image.open(HERO_FRONT_STAND).convert("RGBA")
    assert front.size == (BW, BH), f"{HERO_FRONT_STAND}: {front.size}"
    frames["front_stand"] = front
    for name, (path, th, ws) in HERO_CROPS.items():
        crop = Image.open(path).convert("RGBA")
        frames[name] = downscale_to_height(crop, th, ws)
        print(f"hero_{name}: crop {crop.size} -> height {th}, wscale {ws}")
    palette = build_shared_palette(list(frames.values()), RESERVED_COLORS["hero"])
    print(f"hero unified palette: {len(palette)} colors")
    write_palette_txt(os.path.join(OUT, "hero_palette.txt"), palette)
    for name, img in frames.items():
        p = quantize_with_palette(img, palette)
        out = os.path.join(OUT, f"hero_{name}_16x32_indexed.png")
        p.save(out)
        arr = np.asarray(img)
        rows = np.where(arr[:, :, 3].sum(axis=1) > 0)[0]
        used = len(set(p.getdata())) - 1
        print(f"hero_{name}: {used} colors, opaque y {rows[0]}..{rows[-1]} -> {out}")
    # ---- karen: incoming indexed frames are already on one palette
    src_pal = Image.open(os.path.join(KAREN_SRC_DIR, "karen_front_stand_16x32_indexed.png")).getpalette()
    karen_palette = [tuple(src_pal[i * 3:i * 3 + 3]) for i in range(1, 16)]
    write_palette_txt(os.path.join(OUT, "karen_palette.txt"), karen_palette)
    for name, fname in KAREN_INDEXED.items():
        src = os.path.join(KAREN_SRC_DIR, fname)
        img = Image.open(src)
        assert img.mode == "P" and img.size == (BW, BH), f"{src}: {img.mode} {img.size}"
        assert img.getpalette() == src_pal, f"{src}: palette differs from karen shared palette"
        dst = os.path.join(OUT, f"karen_{name}_16x32_indexed.png")
        shutil.copyfile(src, dst)
        used = len(set(img.getdata())) - 1
        print(f"karen_{name}: {used} colors -> {dst}")
    print("done:", OUT)


if __name__ == "__main__":
    main()
