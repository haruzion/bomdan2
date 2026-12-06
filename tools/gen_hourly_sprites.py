#!/usr/bin/env python3
"""判定43で採用された Gemini 定期収集素材（gemini_hourly_2026-11-30）を
GBA 用 C ヘッダへ変換する。

出力:
  source/hourly_sprites.h -- OBJ タイル（8bpp、絶対パレット添字へ変換済み）
    爆風ストリーム / リスポーンリング / 警告 / スタン星 / テレグラフ /
    剥がし渦 / 塗布スパークル / エモート / アイテム / 新敵種3種 /
    ボス charge（通常パレットへ再量子化）
  source/hourly_bg.h -- BG タイル（8bpp、単一256色パレットの絶対添字）
    水路 / コンベア / 床 / ハードブロック / 階段 / 罠 / 橋 / deco
    （燭台・発光キノコ・玉座・カーペット）/ HUDゲージ / 崩しアイコン /
    難易度バッジ（fb 直描き用ピクセル）+ 各パレット

パレット配置:
  BG (0x05000000):  64..79 SET01 / 80..95 SET02 / 96..111 SET04 /
                    112..127 SET03 / 128..143 SET05 /
                    144..159 階段open用 SET01金ティント /
                    160..175 階段glow用 SET01金ティント強 /
                    176..191 SET03 赤版（ゲージ予兆状態）
  OBJ (0x05000200): 208..223 アイテム（SET02 OBJ パレット）
                    240..255 新敵種3種（SET01 OBJ パレット共有）
    ボス charge パレット (旧208..223) と flash パレット (旧240..255)
    は解放する: charge は通常パレットへ再量子化、flash はパレット
    白化で代替する（main.c 側の対応も本ツールとセット）。

VFX・マーカー・エモートは新規パレット枠を使わず、main.c の共通色
（0..34）への近似色リマップで載せる。

再実行: python3 tools/gen_hourly_sprites.py
"""
import os
import re

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN_DIR = os.path.dirname(HERE)
ASSETS = os.path.join(MAIN_DIR, "..", "animation_assets")
HOURLY = os.path.join(ASSETS, "gemini_hourly_2026-11-30")
V2 = os.path.join(ASSETS, "gemini_incoming_2026-11-30_v2", "frames")
OUT_OBJ = os.path.join(MAIN_DIR, "source", "hourly_sprites.h")
OUT_BG = os.path.join(MAIN_DIR, "source", "hourly_bg.h")

# main.c setPalette() の共通色 (RGB 各5bit)
COMMON = [
    (0, 0, 0), (10, 10, 14), (12, 12, 17), (8, 24, 28), (6, 19, 23),
    (14, 14, 18), (21, 21, 27), (15, 11, 9), (24, 19, 14), (21, 13, 5),
    (28, 19, 9), (4, 4, 6), (25, 25, 29), (31, 20, 4), (31, 10, 2),
    (30, 30, 30), (31, 22, 16), (28, 6, 6), (6, 12, 28), (26, 14, 6),
    (6, 22, 20), (10, 26, 10), (6, 18, 6), (2, 2, 3), (31, 24, 8),
    (8, 8, 14), (29, 29, 29), (20, 30, 31), (16, 16, 18), (5, 5, 9),
    (30, 8, 12), (18, 28, 28), (6, 11, 25), (12, 21, 30), (3, 9, 11),
]
C_HUD = 25


def bgr15(r, g, b):
    return ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3)


def rgb555_of_pal_entry(pal, i):
    r, g, b = pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]
    return (r >> 3, g >> 3, b >> 3)


def nearest_common(pal, i):
    r, g, b = rgb555_of_pal_entry(pal, i)
    best, bd = 1, 1 << 30
    for ci, (cr, cg, cb) in enumerate(COMMON):
        if ci == 0:
            continue
        d = (r - cr) ** 2 + (g - cg) ** 2 + (b - cb) ** 2
        if d < bd:
            bd, best = d, ci
    return best


def load_idx(path):
    img = Image.open(path)
    if img.mode != "P":
        raise SystemExit(f"{path}: Pモードでない ({img.mode})")
    return list(img.getdata()), img.getpalette(), img.size


def tileify(idx, w, h, conv):
    """ピクセル列 -> 1Dマッピング順タイルバイト列。conv(v, x, y) で変換。"""
    out = []
    for ty in range(h // 8):
        for tx in range(w // 8):
            for r in range(8):
                for c in range(8):
                    x, y = tx * 8 + c, ty * 8 + r
                    out.append(conv(idx[y * w + x], x, y))
    return out


def fmt_bytes(data, per=16):
    return "\n".join(
        "  " + ", ".join(f"0x{v:02X}" for v in data[i:i + per]) + ","
        for i in range(0, len(data), per))


def fmt_u16(data, per=8):
    return "\n".join(
        "  " + ", ".join(f"0x{v:04X}" for v in data[i:i + per]) + ","
        for i in range(0, len(data), per))


def pal16_from_png_pal(pal):
    return [bgr15(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]) for i in range(16)]


def set_dir(name):
    return os.path.join(HOURLY, name, "01_gba_4bpp_indexed")


def remap_common_tiles(path, w=16, h=16):
    idx, pal, _ = load_idx(path)
    lut = {i: nearest_common(pal, i) for i in set(idx) if i != 0}
    return tileify(idx, w, h, lambda v, x, y: 0 if v == 0 else lut[v])


def base_tiles(path, base, w=16, h=16):
    idx, pal, _ = load_idx(path)
    return tileify(idx, w, h, lambda v, x, y: 0 if v == 0 else base + v), pal


def remap_pal_tiles(path, target_pal, base, w=16, h=16):
    """別セットの絵を target_pal（16色 RGB パレット）の近似色へ
    リマップして base_tiles 相当のバイト列を返す（P2: SET13 の
    キックグローブを SET02 アイテムパレットへ載せるため）。"""
    idx, pal, _ = load_idx(path)
    lut = {}
    for i in set(idx):
        if i == 0:
            continue
        r, g, b = rgb555_of_pal_entry(pal, i)
        best, bd = 1, 1 << 30
        for t in range(1, 16):
            tr, tg, tb = rgb555_of_pal_entry(target_pal, t)
            d = (r - tr) ** 2 + (g - tg) ** 2 + (b - tb) ** 2
            if d < bd:
                bd, best = d, t
        lut[i] = best
    return tileify(idx, w, h, lambda v, x, y: 0 if v == 0 else base + lut[v])


# ---------------------------------------------------------------- OBJ side
def gen_obj():
    p = []
    p.append("// 生成ファイル：tools/gen_hourly_sprites.py（判定43素材）")
    p.append("// 手で編集しないこと。")
    p.append("#ifndef HOURLY_SPRITES_H")
    p.append("#define HOURLY_SPRITES_H")
    p.append("")
    p.append("#define ITEM_PAL_BASE 208   // OBJ 208..223 (旧ボス charge 枠)")
    p.append("#define NEWEN_PAL_BASE 240  // OBJ 240..255 (旧ボス flash 枠)")
    p.append("")

    s06 = set_dir("set06_14h_bombs_vfx")
    bs = os.path.join(s06, "blast_stream_16x16")
    for name, src in (("sprStreamHorzTiles", "blast_horz"),
                      ("sprStreamVertTiles", "blast_vert"),
                      ("sprStreamCenterTiles", "blast_center")):
        p.append(f"static const u8 {name}[2][256] = {{")
        for f in (1, 2):
            data = remap_common_tiles(os.path.join(bs, f"{src}_f{f}.png"))
            p.append("  {")
            p.append(fmt_bytes(data))
            p.append("  },")
        p.append("};")
    # end caps: dir 0=right 1=left 2=down 3=up (main.c DX/DY 順), f2 を使用
    p.append("static const u8 sprStreamEndTiles[4][256] = {")
    for d in ("right", "left", "down", "up"):
        data = remap_common_tiles(os.path.join(bs, f"blast_end_{d}_f2.png"))
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    p.append("};")
    for name, src in (("sprVortexTiles", "vfx_color_strip_dark"),
                      ("sprSparkleTiles", "vfx_paint_claim_spark")):
        p.append(f"static const u8 {name}[2][256] = {{")
        for f in (1, 2):
            data = remap_common_tiles(os.path.join(
                s06, "paint_splash_vfx_16x16", f"{src}_f{f}.png"))
            p.append("  {")
            p.append(fmt_bytes(data))
            p.append("  },")
        p.append("};")

    s05 = set_dir("set05_13h_title_result")
    p.append("static const u8 sprRingTiles[2][256] = {")
    for f in (1, 2):
        data = remap_common_tiles(os.path.join(
            s05, "respawn_and_banners_16x16", f"fx_respawn_portal_f{f}.png"))
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    p.append("};")

    s03 = set_dir("set03_11h_hud_bossui")
    fx = os.path.join(s03, "boss_karen_fx_16x16")
    data = remap_common_tiles(os.path.join(fx, "fx_overhead_warn_f1.png"))
    p.append("static const u8 sprAlertTiles[256] = {")
    p.append(fmt_bytes(data))
    p.append("};")
    p.append("static const u8 sprStunStarTiles[2][256] = {")
    for f in (1, 2):
        data = remap_common_tiles(os.path.join(fx, f"fx_boss_stun_stars_f{f}.png"))
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    p.append("};")
    p.append("static const u8 sprTeleTiles[2][256] = {")
    for v in ("a", "b"):
        data = remap_common_tiles(os.path.join(fx, f"tile_boss_telegraph_{v}.png"))
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    p.append("};")

    s08 = set_dir("set08_16h_faces_emotes")
    emotes = ["anger", "dots_talk", "heart", "idea_bulb", "music_note",
              "question", "sleep_zzz", "sweat"]
    p.append("// emote: 0 anger / 1 dots / 2 heart / 3 idea / 4 music /"
             " 5 question / 6 zzz / 7 sweat")
    p.append("static const u8 sprEmoteTiles[8][256] = {")
    for e in emotes:
        data = remap_common_tiles(os.path.join(
            s08, "emote_bubbles_16x16", f"emote_{e}.png"))
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    p.append("};")

    s02 = set_dir("set02_10h_gimmick_items")
    items = ["bomb_up", "fire_up", "speed_boots", "heart_heal",
             "karen_prism", "shield"]
    p.append("// item: 0 増弾 / 1 火力 / 2 速度 / 3 回復 / 4 カレン強化 / 5 防御 / 6 キック")
    p.append("static const u8 sprItemTiles[7][256] = {")
    item_pal = None
    for it in items:
        data, pal = base_tiles(os.path.join(
            s02, "items", f"item_{it}_f1.png"), ITEM_BASE)
        if item_pal is not None and pal != item_pal:
            raise SystemExit("item パレットがファイル間で不一致")
        item_pal = pal
        p.append("  {")
        p.append(fmt_bytes(data))
        p.append("  },")
    # 6 キックグローブ (P2): SET13 のレリック画を SET02 アイテム
    # パレットへの近似色リマップで 7 種目に載せる
    s13 = set_dir("set13_21h_shop_relics")
    data = remap_pal_tiles(os.path.join(
        s13, "relics_and_action_vfx_16x16", "relic_bomb_kick_gloves.png"),
        item_pal, ITEM_BASE)
    p.append("  {")
    p.append(fmt_bytes(data))
    p.append("  },")
    p.append("};")
    p.append("static const u16 itemPal[16] = {")
    p.append(fmt_u16(pal16_from_png_pal(item_pal)))
    p.append("};")

    # new enemies (stage 3): SET01 OBJ palette shared, f1/f2 walk frames
    s01 = set_dir("set01_first")
    news = ["monoslime", "cavebat", "rockwalker"]
    p.append("// new enemy: 0 slime(type5) / 1 bat(type6) / 2 rock(type7)")
    p.append("static const u8 newEnemyTiles[3][2][256] = {")
    ne_pal = None
    for ne in news:
        p.append("  {")
        for f in (1, 2):
            data, pal = base_tiles(os.path.join(
                s01, "enemies", f"enemy_{ne}_f{f}.png"), NEWEN_BASE)
            if ne_pal is not None and pal != ne_pal:
                raise SystemExit("new enemy パレットがファイル間で不一致")
            ne_pal = pal
            p.append("    {")
            p.append(fmt_bytes(data))
            p.append("    },")
        p.append("  },")
    p.append("};")
    p.append("static const u16 newEnemyPal[16] = {")
    p.append(fmt_u16(pal16_from_png_pal(ne_pal)))
    p.append("};")

    # boss charge re-quantized onto the normal palette (bossPal[0])
    hdr = open(os.path.join(MAIN_DIR, "source", "enemy_boss_sprites.h")).read()
    m = re.search(r"bossPal\[4\]\[16\] = \{(.*?)\n\};", hdr, re.S)
    boss_pals = [[int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+", g)]
                 for g in re.findall(r"\{([^{}]*)\}", m.group(1))]
    normal = boss_pals[0]
    normal_rgb = [((v & 31), (v >> 5) & 31, (v >> 10) & 31) for v in normal]
    idx, pal, _ = load_idx(os.path.join(V2, "boss_charge_32x32_indexed.png"))
    lut = {}
    for i in set(idx):
        if i == 0:
            continue
        r, g, b = rgb555_of_pal_entry(pal, i)
        best, bd = 1, 1 << 30
        for ci in range(1, 16):
            cr, cg, cb = normal_rgb[ci]
            d = (r - cr) ** 2 + (g - cg) ** 2 + (b - cb) ** 2
            if d < bd:
                bd, best = d, ci
        lut[i] = best
    data = tileify(idx, 32, 32, lambda v, x, y: 0 if v == 0 else 192 + lut[v])
    p.append("// boss charge: 通常パレット (192..) へ再量子化した charge 絵")
    p.append("static const u8 bossChargeTiles[1024] = {")
    p.append(fmt_bytes(data))
    p.append("};")
    p.append("")
    p.append("#endif // HOURLY_SPRITES_H")
    return "\n".join(p) + "\n"


ITEM_BASE = 208
NEWEN_BASE = 240

# ------------------------------------------------------------------ BG side
S01B, S02B, S04B, S03B, S05B = 64, 80, 96, 112, 128
S01O, S01G, S03R = 144, 160, 176


def tint_pal(pal16vals, gold_mix, bright):
    """RGB555 パレットへ金色 (31,24,8) を混ぜて明るくする。"""
    out = []
    for v in pal16vals:
        r, g, b = v & 31, (v >> 5) & 31, (v >> 10) & 31
        r = min(31, int(r * (1 - gold_mix) + 31 * gold_mix) + bright)
        g = min(31, int(g * (1 - gold_mix) + 24 * gold_mix) + bright)
        b = min(31, int(b * (1 - gold_mix) + 8 * gold_mix) + bright)
        out.append((b << 10) | (g << 5) | r)
    return out


def red_pal(pal16vals):
    """青系の色だけ赤系へ寄せたパレット（ゲージ予兆状態用）。"""
    out = []
    for v in pal16vals:
        r, g, b = v & 31, (v >> 5) & 31, (v >> 10) & 31
        if b > r + 4:   # blue-dominant -> red-dominant
            r, b = b, r
        out.append((b << 10) | (g << 5) | r)
    return out


def gen_bg():
    p = []
    p.append("// 生成ファイル：tools/gen_hourly_sprites.py（判定43素材）")
    p.append("// 手で編集しないこと。BG は単一 256 色パレット（絶対添字）。")
    p.append("#ifndef HOURLY_BG_H")
    p.append("#define HOURLY_BG_H")
    p.append("")
    p.append("#define HPAL_S01 64")
    p.append("#define HPAL_S02 80")
    p.append("#define HPAL_S04 96")
    p.append("#define HPAL_S03 112")
    p.append("#define HPAL_S05 128")
    p.append("#define HPAL_S01_OPEN 144")
    p.append("#define HPAL_S01_GLOW 160")
    p.append("#define HPAL_S03_RED 176")
    p.append("")

    s01 = set_dir("set01_first")
    s02 = set_dir("set02_10h_gimmick_items")
    s03 = set_dir("set03_11h_hud_bossui")
    s04 = set_dir("set04_12h_dark_throne")
    s05 = set_dir("set05_13h_title_result")
    gt = os.path.join(s02, "gimmick_tiles")
    hud = os.path.join(s03, "hud_icons_16x16")
    dark = os.path.join(s04, "f5_darkness_16x16")
    throne_dir = os.path.join(s04, "f7_f8_throne_tiles_16x16")

    _, pal_s01, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_mono_a.png"))
    _, pal_s02, _ = load_idx(os.path.join(gt, "tile_water_f1.png"))
    _, pal_s04, _ = load_idx(os.path.join(dark, "obj_brazier_lit_f1.png"))
    _, pal_s03, _ = load_idx(os.path.join(hud, "hud_pl_hp_full.png"))
    _, pal_s05, _ = load_idx(os.path.join(
        s05, "badges_and_chests_16x16", "badge_diff_easy.png"))
    pals = {
        "hourlyPalS01": pal16_from_png_pal(pal_s01),
        "hourlyPalS02": pal16_from_png_pal(pal_s02),
        "hourlyPalS04": pal16_from_png_pal(pal_s04),
        "hourlyPalS03": pal16_from_png_pal(pal_s03),
        "hourlyPalS05": pal16_from_png_pal(pal_s05),
    }
    pals["hourlyPalS01Open"] = tint_pal(pals["hourlyPalS01"], 0.35, 2)
    pals["hourlyPalS01Glow"] = tint_pal(pals["hourlyPalS01"], 0.6, 5)
    pals["hourlyPalS03Red"] = red_pal(pals["hourlyPalS03"])
    for name, vals in pals.items():
        p.append(f"static const u16 {name}[16] = {{")
        p.append(fmt_u16(vals))
        p.append("};")
    p.append("")

    def emit(name, data):
        p.append(f"static const u8 {name}[{len(data)}] = {{")
        p.append(fmt_bytes(data))
        p.append("};")

    # floors: [painted][parity]
    for painted, fn in ((0, "tile_floor_mono"), (1, "tile_floor_blue")):
        for par, suf in ((0, "a"), (1, "b")):
            data, _ = base_tiles(os.path.join(s01, "tiles", f"{fn}_{suf}.png"), S01B)
            emit(f"hourlyFloorTiles_{painted}_{par}", data)
    # hard block: rock_breakable composited over mono floor a
    base_idx, _, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_mono_a.png"))
    over_idx, _, _ = load_idx(os.path.join(s01, "tiles", "tile_rock_breakable.png"))
    comp = [S01B + o if o != 0 else S01B + b for b, o in zip(base_idx, over_idx)]
    emit("hourlyHardTiles", tileify(comp, 16, 16, lambda v, x, y: v))
    # stairs: closed (S01) / open (金ティント) / glow (金ティント強)
    for nm, base in (("hourlyStairsTiles", S01B), ("hourlyStairsOpenTiles", S01O),
                     ("hourlyStairsGlowTiles", S01G)):
        data, _ = base_tiles(os.path.join(s01, "tiles", "tile_stairs_down.png"), base)
        emit(nm, data)
    # water frames
    for f in (1, 2):
        data, _ = base_tiles(os.path.join(gt, f"tile_water_f{f}.png"), S02B)
        emit(f"hourlyWaterTiles_{f - 1}", data)
    # bridge (mono art; water variation)
    data, _ = base_tiles(os.path.join(gt, "tile_bridge_mono.png"), S02B)
    emit("hourlyBridgeTiles", data)
    # conveyor: painted mapping learned from the left pair, applied to up/down
    lu, _, _ = load_idx(os.path.join(gt, "tile_conveyor_left_f1.png"))
    lp, _, _ = load_idx(os.path.join(gt, "tile_conveyor_left_painted.png"))
    pmap = {}
    for a, b in zip(lu, lp):
        if a in pmap and pmap[a] != b:
            raise SystemExit(f"conveyor painted mapping が一貫しない: {a}")
        pmap[a] = b
    for di, d in enumerate(["right", "left", "up", "down"]):
        for f in (1, 2):
            data, _ = base_tiles(os.path.join(gt, f"tile_conveyor_{d}_f{f}.png"), S02B)
            emit(f"hourlyConvTiles_{di}_0_{f - 1}", data)
            if d in ("left", "right"):
                data, _ = base_tiles(os.path.join(
                    gt, f"tile_conveyor_{d}_painted.png"), S02B)
            else:
                idx, _, _ = load_idx(os.path.join(gt, f"tile_conveyor_{d}_f{f}.png"))
                data = tileify(idx, 16, 16,
                               lambda v, x, y: 0 if v == 0 else S02B + pmap.get(v, v))
            emit(f"hourlyConvTiles_{di}_1_{f - 1}", data)
    # soft block: wooden crate art
    data, _ = base_tiles(os.path.join(gt, "tile_crate_wood.png"), S02B)
    emit("hourlyCrateTiles", data)
    # traps revealed: 0 spike(blast) / 1 sticky(sleep) / 2 strip-mine(warp)
    for i, fn in enumerate(("trap_spike_revealed", "trap_sticky_revealed",
                            "trap_strip_mine_revealed")):
        data, _ = base_tiles(os.path.join(s02, "traps", f"{fn}.png"), S02B)
        emit(f"hourlyTrapTiles_{i}", data)
    # deco composites: [painted][frame] brazier / shroom over floor a
    floor_mono, _, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_mono_a.png"))
    floor_blue, _, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_blue_a.png"))
    for nm, src in (("Brazier", "obj_brazier_lit"), ("Shroom", "obj_glow_shroom")):
        for painted, fbase in ((0, floor_mono), (1, floor_blue)):
            for f in (1, 2):
                over, _, _ = load_idx(os.path.join(dark, f"{src}_f{f}.png"))
                comp = [S04B + o if o != 0 else S01B + b
                        for b, o in zip(fbase, over)]
                emit(f"hourly{nm}Tiles_{painted}_{f - 1}",
                     tileify(comp, 16, 16, lambda v, x, y: v))
    # throne 32x32 over 2x2 floors (cells (15,7),(16,7),(15,8),(16,8):
    # parity (x+y)&1 = 0,1,1,0 -> base arts a,b,b,a)
    throne, _, _ = load_idx(os.path.join(
        s04, "f8_throne_32x32", "obj_throne_monopolized_32x32.png"))
    mono_b, _, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_mono_b.png"))
    blue_b, _, _ = load_idx(os.path.join(s01, "tiles", "tile_floor_blue_b.png"))
    for painted in (0, 1):
        fa = floor_blue if painted else floor_mono
        fb = blue_b if painted else mono_b
        big = [0] * (32 * 32)
        for y in range(32):
            for x in range(32):
                cell = (x // 16) + (y // 16) * 2
                bart = (fa, fb, fb, fa)[cell]
                bv = bart[(y % 16) * 16 + (x % 16)]
                ov = throne[y * 32 + x]
                big[y * 32 + x] = S04B + ov if ov != 0 else S01B + bv
        # quadrant q (0=TL 1=TR 2=BL 3=BR) as its own 16x16 cell art
        for q in range(4):
            qx, qy = (q & 1) * 16, (q >> 1) * 16
            quad = [big[(qy + ly) * 32 + qx + lx]
                    for ly in range(16) for lx in range(16)]
            emit(f"hourlyThroneTiles_{painted}_{q}",
                 tileify(quad, 16, 16, lambda v, x, y: v))
    # carpet (opaque art; painted state keeps the rug art)
    data, _ = base_tiles(os.path.join(throne_dir, "tile_carpet_boss_crimson.png"), S04B)
    emit("hourlyCarpetTiles", data)

    # HUD gauge slices: 8x8; top rows C_HUD, bar rows from the gauge
    # segment art (rows 6..8, cols 4..11 of the 16px art)
    def gauge_tile(src_idx, src_pal_base):
        t = [C_HUD] * 64
        for r in range(3):
            for c in range(8):
                v = src_idx[(6 + r) * 16 + 4 + c]
                if v != 0:
                    t[(5 + r) * 8 + c] = src_pal_base + v
        return t

    g_empty, _, _ = load_idx(os.path.join(hud, "hud_gauge_left_empty.png"))
    g_blue, _, _ = load_idx(os.path.join(hud, "hud_gauge_mid_blue.png"))
    g_goal, _, _ = load_idx(os.path.join(hud, "hud_gauge_mid_goal_clear.png"))
    emit("hourlyGaugeTiles_0", gauge_tile(g_empty, S03B))
    emit("hourlyGaugeTiles_1", gauge_tile(g_blue, S03B))
    emit("hourlyGaugeTiles_2", gauge_tile(g_blue, S03R))
    emit("hourlyGaugeTiles_3", gauge_tile(g_goal, S03B))
    # boss break gauge icons for BG1 (16x16)
    for i, fn in enumerate(("hud_boss_break_0", "hud_boss_break_1",
                            "hud_boss_break_2_full")):
        data, _ = base_tiles(os.path.join(hud, f"{fn}.png"), S03B)
        emit(f"hourlyBreakTiles_{i}", data)
    # difficulty badges for the Mode 4 title (raw indices, 0=transparent)
    for i, nm in enumerate(("easy", "normal", "hard")):
        idx, _, _ = load_idx(os.path.join(
            s05, "badges_and_chests_16x16", f"badge_diff_{nm}.png"))
        emit(f"hourlyBadgePix_{i}", idx)

    p.append("")
    p.append("#endif // HOURLY_BG_H")
    return "\n".join(p) + "\n"


def main():
    with open(OUT_OBJ, "w") as f:
        f.write(gen_obj())
    with open(OUT_BG, "w") as f:
        f.write(gen_bg())
    print("wrote", OUT_OBJ, os.path.getsize(OUT_OBJ))
    print("wrote", OUT_BG, os.path.getsize(OUT_BG))


if __name__ == "__main__":
    main()
