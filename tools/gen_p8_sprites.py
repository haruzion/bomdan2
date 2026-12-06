#!/usr/bin/env python3
# Phase E P8 sprite reclamation + route-species generator.
#
# Why this exists: the 256-colour OBJ tile area was completely full
# (512/512 units after the punch icon), leaving no room for the four
# route-only species (SET 11 retake). The reclamation is LOSSLESS:
#
#   * Enemy types 0-4 and the two mid-bosses keep their exact pixels
#     and colours, but their pre-tiled 8bpp data is transcoded to
#     4bpp. That is possible because every non-zero pixel of their
#     art already lives inside the type's own 16-colour OBJ palette
#     bank (verified below: the script refuses to emit if a pixel
#     escapes its bank). 4bpp halves the tile cost:
#       enemies 5 types x (2 walk + 1 flash) x 4u -> x 2u  (60 -> 30)
#       mid-boss 2 kinds x 2 frames x 16u        -> x 8u  (64 -> 32)
#     The enemy flash silhouettes are the one special case: their
#     pixels are the ABSOLUTE index 15 (C_WHITE in the base palette),
#     not a bank colour. In 4bpp they become bank-relative 15, and
#     enemyPal4 sets entry 15 of every enemy bank to the same white
#     (C_WHITE = RGB(30,30,30) = 0x7BDE, as in setPalette), so the
#     rendered flash is unchanged. No normal frame uses index 15
#     (also verified below).
#
#   * The four route species come from the SET 11 retake PNGs
#     (../animation_assets/set11_retake/<species>/indexed/). All
#     four share ONE byte-identical 16-colour palette, so they are
#     emitted as 4bpp on a single shared bank (loaded at runtime
#     over the rival's bank -- rival is 7F-only, the species are
#     4F/6F-danger-only; see genSprites in main.c). 2 frames per
#     species, like every other enemy: ink f1/f2, wisp f1/f2,
#     roller f1/f2, mimic f2/f4 (the revealed, open forms -- the
#     disguise is a real item icon, drawn from sprItem).
#
# Tile order is the GBA 1D OBJ mapping (tile blocks row-major, each
# 8x8 tile row-major), 4bpp packing = low nibble is the left pixel
# -- the same convention as tools/gen_enemy_boss_sprites.py's
# tileify() and tools/gen_louie_sprite.py.
#
# Output: source/sprites_p8.h (generated; do not edit by hand).
# Re-run after regenerating enemy_boss_sprites.h or the retakes.
import os
import re
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "source")
RETAKE = os.path.join(HERE, "..", "..", "animation_assets", "set11_retake")

C_WHITE = 0x7BDE   # RGB(30,30,30) -- setPalette's C_WHITE


def get_array(src, name):
    m = re.search(re.escape(name) + r"\s*(?:\[[^\]]*\]\s*)+=\s*\{", src)
    if not m:
        raise SystemExit(f"array {name} not found")
    i = m.end() - 1
    depth = 0
    j = i
    while True:
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                break
        j += 1
    return [int(x, 0) for x in re.findall(r"0x[0-9A-Fa-f]+|\b\d+\b", src[i:j + 1])]


def get_u16_array(src, name):
    return get_array(src, name)


def split_groups(src, name, count):
    """Split a multi-dim array initializer into `count` flat groups
    by brace depth (top-level groups of the outermost dimension)."""
    m = re.search(re.escape(name) + r"\s*(?:\[[^\]]*\]\s*)+=\s*\{", src)
    i = m.end() - 1
    depth = 0
    j = i
    while True:
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                break
        j += 1
    body = src[i:j + 1]
    groups, d, start = [], 0, None
    for k, ch in enumerate(body):
        if ch == "{":
            if d == 1:
                start = k
            d += 1
        elif ch == "}":
            d -= 1
            if d == 1 and start is not None:
                groups.append(body[start:k + 1])
                start = None
    assert len(groups) == count, f"{name}: {len(groups)} groups != {count}"
    return [[int(x, 0) for x in re.findall(r"0x[0-9A-Fa-f]+|\b\d+\b", g)]
            for g in groups]


def pack4bpp(pixels, base, label):
    """pixels: flat 8bpp values in 1D tile order (64 per 8x8 tile).
    Returns 4bpp bytes with bank-relative indices (v - base)."""
    assert len(pixels) % 64 == 0, f"{label}: bad length {len(pixels)}"
    out = []
    for t in range(0, len(pixels), 64):
        tile = pixels[t:t + 64]
        for v in tile:
            if v != 0 and not (base + 1 <= v <= base + 15):
                raise SystemExit(
                    f"{label}: pixel {v} escapes bank {base}..{base + 15}")
        for r in range(8):
            for c in range(0, 8, 2):
                lo = tile[r * 8 + c]
                hi = tile[r * 8 + c + 1]
                out.append((0 if lo == 0 else lo - base) |
                           ((0 if hi == 0 else hi - base) << 4))
    return out


def pack_flash(pixels, label):
    """Flash silhouettes: non-zero pixels are the absolute C_WHITE
    index 15; in 4bpp they become bank-relative 15 (the bank's entry
    15 is set to C_WHITE in enemyPal4)."""
    out = []
    assert len(pixels) % 64 == 0
    for t in range(0, len(pixels), 64):
        tile = pixels[t:t + 64]
        for v in tile:
            if v not in (0, 15):
                raise SystemExit(f"{label}: flash pixel {v} != 0/15")
        for r in range(8):
            for c in range(0, 8, 2):
                lo = 15 if tile[r * 8 + c] else 0
                hi = 15 if tile[r * 8 + c + 1] else 0
                out.append(lo | (hi << 4))
    return out


def png_frame4bpp(path):
    im = Image.open(path)
    assert im.size == (16, 16) and im.mode == "P", f"{path}: {im.size} {im.mode}"
    idx = list(im.getdata())
    out = []
    for by in (0, 8):
        for bx in (0, 8):
            for r in range(8):
                for c in range(0, 8, 2):
                    lo = idx[(by + r) * 16 + bx + c]
                    hi = idx[(by + r) * 16 + bx + c + 1]
                    out.append(lo | (hi << 4))
    return out, im.getpalette()


def fmt_bytes(data, per=12):
    lines = []
    for i in range(0, len(data), per):
        lines.append("  " + ",".join(str(v) for v in data[i:i + per]) + ",")
    return "\n".join(lines)


def fmt_u16(data, per=8):
    lines = []
    for i in range(0, len(data), per):
        lines.append("  " + ",".join(f"0x{v:04X}" for v in data[i:i + per]) + ",")
    return "\n".join(lines)


def main():
    hdr = open(os.path.join(SRC, "enemy_boss_sprites.h")).read()

    enemy_tiles = split_groups(hdr, "enemyTiles", 5)      # per type: 2*256
    enemy_flash = split_groups(hdr, "enemyTilesF", 5)     # per type: 2*256
    mid_tiles = split_groups(hdr, "midTiles", 2)          # per kind: 2*1024
    enemy_pal = split_groups(hdr, "enemyPal", 5)          # per type: 16 u16

    out = []
    out.append("// sprites_p8.h -- GENERATED by tools/gen_p8_sprites.py.")
    out.append("// Do not edit by hand. 4bpp transcodes of the adopted")
    out.append("// enemy / mid-boss art (lossless; see the generator) plus")
    out.append("// the SET 11 route-only species. Included by main.c only.")
    out.append("#ifndef BOMDAN2_SPRITES_P8_H")
    out.append("#define BOMDAN2_SPRITES_P8_H")
    out.append("")

    # ---- enemies 0-4: walk frames + flash, palettes with white 15
    out.append("// enemy types 0-4, 4bpp (bank = ENEMY_PAL_BASE/16 + type)")
    out.append("static const u8 enemyTiles4[5][2][128] = {")
    for t in range(5):
        flat = enemy_tiles[t]
        assert len(flat) == 512, f"enemyTiles[{t}] len {len(flat)}"
        out.append("  {")
        for f in range(2):
            data = pack4bpp(flat[f * 256:(f + 1) * 256], 64 + 16 * t,
                            f"enemyTiles[{t}][{f}]")
            out.append("    {")
            out.append(fmt_bytes(data))
            out.append("    },")
        out.append("  },")
    out.append("};")
    out.append("static const u8 enemyFlash4[5][128] = {")
    for t in range(5):
        flat = enemy_flash[t]
        data = pack_flash(flat[0:256], f"enemyTilesF[{t}][0]")
        out.append("  {")
        out.append(fmt_bytes(data))
        out.append("  },")
    out.append("};")
    out.append("// enemyPal with entry 15 = C_WHITE (the flash colour);")
    out.append("// normal frames never use index 15 (checked at build).")
    out.append("static const u16 enemyPal4[5][16] = {")
    for t in range(5):
        pal = list(enemy_pal[t])
        assert len(pal) == 16
        # verify no normal frame uses relative index 15
        used = {v - (64 + 16 * t) for v in enemy_tiles[t] if v}
        assert 15 not in used, f"enemyTiles[{t}] uses index 15"
        pal[15] = C_WHITE
        out.append("  {")
        out.append(fmt_u16(pal))
        out.append("  },")
    out.append("};")
    out.append("")

    # ---- mid-bosses: 32x32 4bpp (bank = MID_PAL_BASE/16 + kind)
    out.append("// mid-bosses, 4bpp (bank = MID_PAL_BASE/16 + kind)")
    out.append("static const u8 midTiles4[2][2][512] = {")
    for k in range(2):
        flat = mid_tiles[k]
        assert len(flat) == 2048, f"midTiles[{k}] len {len(flat)}"
        out.append("  {")
        for f in range(2):
            data = pack4bpp(flat[f * 1024:(f + 1) * 1024], 144 + 16 * k,
                            f"midTiles[{k}][{f}]")
            out.append("    {")
            out.append(fmt_bytes(data))
            out.append("    },")
        out.append("  },")
    out.append("};")
    out.append("")

    # ---- route species from the SET 11 retakes
    species = [
        ("ink_octopus", ["f1", "f2"]),
        ("lantern_wisp", ["f1", "f2"]),
        ("gear_roller", ["f1", "f2"]),
        ("prism_mimic", ["f2", "f4"]),   # revealed forms (open / chomping)
    ]
    out.append("// SET 11 route-only species, 4bpp, ONE shared palette")
    out.append("// (runtime bank: RIVAL_PAL_BASE/16 -- see genSprites).")
    out.append("// [0] ink octopus [1] lantern wisp [2] gear roller")
    out.append("// [3] prism mimic (revealed form; disguise = item icon)")
    out.append("static const u8 routeEnemyTiles4[4][2][128] = {")
    pal_ref = None
    for name, frames in species:
        out.append("  {")
        for fr in frames:
            path = os.path.join(RETAKE, name, "indexed",
                                f"enemy_{name}_{fr}.png")
            data, pal = png_frame4bpp(path)
            if pal_ref is None:
                pal_ref = pal
            assert pal == pal_ref, f"{name}: palette differs from shared"
            out.append("    {")
            out.append(fmt_bytes(data))
            out.append("    },")
        out.append("  },")
    out.append("};")
    pal15 = [((pal_ref[i * 3 + 2] >> 3) << 10) |
             ((pal_ref[i * 3 + 1] >> 3) << 5) | (pal_ref[i * 3] >> 3)
             for i in range(16)]
    out.append("static const u16 routeEnemyPal[16] = {")
    out.append(fmt_u16(pal15))
    out.append("};")
    out.append("")
    out.append("#endif  // BOMDAN2_SPRITES_P8_H")

    dst = os.path.join(SRC, "sprites_p8.h")
    with open(dst, "w") as fh:
        fh.write("\n".join(out) + "\n")
    print(f"wrote {dst} ({os.path.getsize(dst)} bytes)")


if __name__ == "__main__":
    main()
