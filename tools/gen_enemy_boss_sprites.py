#!/usr/bin/env python3
"""敵5種／中ボス2種／ライバル／ラスボス（ドラゴン）の変換済み素材を
GBA 用 C ヘッダへ変換する（判定42で本採用された Gemini 素材）。

入力は検品フォルダの indexed PNG（Pモード、index0=透過、15色以内）:
  - v1: animation_assets/gemini_incoming_2026-11-30/frames
        enemy0/2/4、中ボスは使わない、ライバル全ポーズ
  - v2: animation_assets/gemini_incoming_2026-11-30_v2/frames
        enemy1/3（判定41の作り直し）、中ボス2種、ラスボス（ドラゴン）
パレットは「種ごと共通」（敵=stand/walk、中ボス=normal/action、
ライバル=全ポーズ）を検証し、ラスボスのみポーズ別パレット。

出力 source/enemy_boss_sprites.h:
  - enemyTiles[5][2][256] / enemyTilesF（被弾フラッシュ＝不透明部を
    C_WHITE へ置換）/ enemyTilesS（スタン＝通常絵＋金星2個を合成。
    星位置は旧手続き絵の相対位置 (7,1) と (11,0)、色は C_GOLD）
  - midTiles[2][2][1024]（[kind][0=normal, 1=action(eat/charge)]）/
    midTilesF[2][1024]（フラッシュ＝normal の白シルエット）
  - rivalTiles[6][512]（front/back/side × stand/walk、左は H-Flip）
  - bossTiles[4][1024]（0=normal, 1=charge, 2=rage, 3=flash）
  - 各パレット（BGR15）。ピクセル値は char_sprites.h と同じ方式で
    OBJ パレットの絶対インデックスへリマップ済み（base+idx、0=透過）。
    パレット配置: 敵 64+16t / 中ボス 144+16k / ライバル 176 /
    ボス 192+16f（0..34=共通、32..47=主人公、48..63=カレンと非衝突）

再実行: python3 tools/gen_enemy_boss_sprites.py
"""
import os

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN_DIR = os.path.dirname(HERE)
ASSETS = os.path.join(MAIN_DIR, "..", "animation_assets")
V1 = os.path.join(ASSETS, "gemini_incoming_2026-11-30", "frames")
V2 = os.path.join(ASSETS, "gemini_incoming_2026-11-30_v2", "frames")
OUT_PATH = os.path.join(MAIN_DIR, "source", "enemy_boss_sprites.h")

C_WHITE = 15   # main.c のパレット添字（共通パレット側）
C_GOLD = 24

ENEMY_BASE = 64
MID_BASE = 144
RIVAL_BASE = 176
BOSS_BASE = 192


def bgr15(r, g, b):
    return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def load_frame(folder, name, w, h):
    path = os.path.join(folder, name)
    img = Image.open(path)
    if img.mode != "P":
        raise SystemExit(f"{name}: Pモードでない ({img.mode})")
    if img.size != (w, h):
        raise SystemExit(f"{name}: サイズが {img.size} で {w}x{h} でない")
    idx = list(img.getdata())
    used = sorted(set(idx))
    if used[0] != 0 or used[-1] > 15:
        raise SystemExit(f"{name}: インデックス範囲が不正 {used}")
    return idx, img.getpalette()


def tileify(idx, w, h, base, remap=None):
    """ピクセル列 -> 1Dマッピング順タイルバイト列（base リマップ付き）。
    remap は (x, y, v) -> v の任意変換（フラッシュ／スタン合成用）。"""
    out = []
    for ty in range(h // 8):
        for tx in range(w // 8):
            for r in range(8):
                for c in range(8):
                    x, y = tx * 8 + c, ty * 8 + r
                    v = idx[y * w + x]
                    if remap is not None:
                        v = remap(x, y, v)
                    out.append(0 if v == 0 else v + base)
    return out


def pal16(pal):
    return [bgr15(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]) for i in range(16)]


def fmt_bytes(data, per=16):
    return "\n".join(
        "  " + ", ".join(f"0x{v:02X}" for v in data[i:i + per]) + ","
        for i in range(0, len(data), per))


def fmt_u16(data, per=8):
    return "\n".join(
        "  " + ", ".join(f"0x{v:04X}" for v in data[i:i + per]) + ","
        for i in range(0, len(data), per))


def shared_pal(frames, label):
    pal0 = frames[0][1]
    for _, pal in frames[1:]:
        if pal != pal0:
            raise SystemExit(f"{label}: フレーム間でパレットが不一致")
    return pal0


def main():
    parts = []
    parts.append("// 生成ファイル：tools/gen_enemy_boss_sprites.py が検品済み")
    parts.append("// indexed PNG（animation_assets/gemini_incoming_2026-11-30*）")
    parts.append("// から生成する。手で編集しないこと。")
    parts.append("#ifndef ENEMY_BOSS_SPRITES_H")
    parts.append("#define ENEMY_BOSS_SPRITES_H")
    parts.append("")
    parts.append(f"#define ENEMY_PAL_BASE {ENEMY_BASE}   // +16*type")
    parts.append(f"#define MID_PAL_BASE {MID_BASE}   // +16*kind(0=eater, 1=stripper)")
    parts.append(f"#define RIVAL_PAL_BASE {RIVAL_BASE}")
    parts.append(f"#define BOSS_PAL_BASE {BOSS_BASE}   // +16*frame(0 normal, 1 charge, 2 rage, 3 flash)")
    parts.append("")

    # ---- enemies: [type][frame] + flash / stun variants
    enemy_pal = []
    enemy_tiles, enemy_f, enemy_s = [], [], []
    for t in range(5):
        folder = V2 if t in (1, 3) else V1
        frames = [load_frame(folder, f"enemy{t}_{fr}_16x16_indexed.png", 16, 16)
                  for fr in ("stand", "walk")]
        enemy_pal.append(pal16(shared_pal(frames, f"enemy{t}")))
        base = ENEMY_BASE + 16 * t
        tt, ff, ss = [], [], []
        for idx, _ in frames:
            tt.append(tileify(idx, 16, 16, base))
            ff.append(tileify(idx, 16, 16, base,
                              lambda x, y, v: 0 if v == 0 else C_WHITE - base))
            # スタン: 旧手続き絵と同じ相対位置に金星 2x2 を 2 個
            def stun_remap(x, y, v, idx=idx):
                if (7 <= x <= 8 and 1 <= y <= 2) or (11 <= x <= 12 and 0 <= y <= 1):
                    return C_GOLD - base
                return v
            ss.append(tileify(idx, 16, 16, base, stun_remap))
        enemy_tiles.append(tt); enemy_f.append(ff); enemy_s.append(ss)
        print(f"enemy{t}: base {base}, 2 frames x 256 bytes (+F/S variants)")
    parts.append("static const u16 enemyPal[5][16] = {")
    for t in range(5):
        parts.append("  {")
        parts.append(fmt_u16(enemy_pal[t]))
        parts.append("  },")
    parts.append("};")
    for name, data in (("enemyTiles", enemy_tiles), ("enemyTilesF", enemy_f),
                       ("enemyTilesS", enemy_s)):
        parts.append(f"static const u8 {name}[5][2][256] = {{")
        for t in range(5):
            parts.append("  {")
            for f in range(2):
                parts.append("    {")
                parts.append(fmt_bytes(data[t][f]))
                parts.append("    },")
            parts.append("  },")
        parts.append("};")
    parts.append("")

    # ---- mid-bosses: [kind][0 normal, 1 action] + flash silhouette
    mid_pal, mid_tiles, mid_f = [], [], []
    for k, action in ((1, "eat"), (2, "charge")):
        frames = [load_frame(V2, f"midboss{k}_{fr}_32x32_indexed.png", 32, 32)
                  for fr in ("normal", action)]
        mid_pal.append(pal16(shared_pal(frames, f"midboss{k}")))
        base = MID_BASE + 16 * (k - 1)
        mid_tiles.append([tileify(idx, 32, 32, base) for idx, _ in frames])
        mid_f.append(tileify(frames[0][0], 32, 32, base,
                             lambda x, y, v: 0 if v == 0 else C_WHITE - base))
        print(f"midboss{k}: base {base}, normal+{action} x 1024 bytes (+F)")
    parts.append("static const u16 midPal[2][16] = {")
    for k in range(2):
        parts.append("  {")
        parts.append(fmt_u16(mid_pal[k]))
        parts.append("  },")
    parts.append("};")
    parts.append("static const u8 midTiles[2][2][1024] = {")
    for k in range(2):
        parts.append("  {")
        for f in range(2):
            parts.append("    {")
            parts.append(fmt_bytes(mid_tiles[k][f]))
            parts.append("    },")
        parts.append("  },")
    parts.append("};")
    parts.append("static const u8 midTilesF[2][1024] = {")
    for k in range(2):
        parts.append("  {")
        parts.append(fmt_bytes(mid_f[k]))
        parts.append("  },")
    parts.append("};")
    parts.append("")

    # ---- rival: front/back/side x stand/walk, one shared palette
    rframes = []
    for d in ("front", "back", "right"):
        for fr in ("stand", "walk"):
            rframes.append(load_frame(V1, f"rival_{d}_{fr}_16x32_indexed.png", 16, 32))
    rival_pal = pal16(shared_pal(rframes, "rival"))
    parts.append("static const u16 rivalPal[16] = {")
    parts.append(fmt_u16(rival_pal))
    parts.append("};")
    parts.append("static const u8 rivalTiles[6][512] = {")
    for i, (idx, _) in enumerate(rframes):
        parts.append("  {")
        parts.append(fmt_bytes(tileify(idx, 16, 32, RIVAL_BASE)))
        parts.append("  },")
    parts.append("};")
    parts.append("")
    print(f"rival: base {RIVAL_BASE}, 6 frames x 512 bytes")

    # ---- boss (dragon): per-frame palettes
    parts.append("static const u16 bossPal[4][16] = {")
    boss_tiles = []
    for i, fr in enumerate(("normal", "charge", "rage", "flash")):
        idx, pal = load_frame(V2, f"boss_{fr}_32x32_indexed.png", 32, 32)
        base = BOSS_BASE + 16 * i
        boss_tiles.append(tileify(idx, 32, 32, base))
        parts.append("  {")
        parts.append(fmt_u16(pal16(pal)))
        parts.append("  },")
        print(f"boss_{fr}: base {base}, 1024 bytes")
    parts.append("};")
    parts.append("static const u8 bossTiles[4][1024] = {")
    for i in range(4):
        parts.append("  {")
        parts.append(fmt_bytes(boss_tiles[i]))
        parts.append("  },")
    parts.append("};")
    parts.append("")
    parts.append("#endif")

    with open(OUT_PATH, "w") as f:
        f.write("\n".join(parts) + "\n")
    print("wrote", OUT_PATH)


if __name__ == "__main__":
    main()
