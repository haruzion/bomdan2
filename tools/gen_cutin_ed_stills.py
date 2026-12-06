#!/usr/bin/env python3
"""Convert the adopted boss cut-in / ED art (Gemini app, 2026-12-04
ruling) into Mode 4 still data for the GBA build ->
source/cutin_ed_stills.h (extern declarations) +
source/cutin_ed_stills.c (array definitions).

Same method as tools/gen_op_stills.py (P10 OP stills), which this
script follows:

For each still:
  * 960x640 PNG -> 240x160 (Lanczos), colours snapped to the GBA
    5-bit-per-channel grid.
  * Readability grading baked into the pixels (the framebuffer has
    no alpha, so bands are graded into the art itself):
      - cut-ins: no grading (full-screen display, no subtitle);
      - ED cuts: bottom rows darkened for the subtitle strip,
        grade_cut() identical to gen_op_stills.py (rows 122..159
        ease 1.0 -> 0.34).
  * Palette: indices 0..34 keep the standard UI colours (the exact
    RGB values setPalette() loads, so text/badge overlays drawn with
    C_* indices look identical). The art is median-cut quantised
    into the remaining free slots. No badge palette (title only).
  * Pixel data is GBA-BIOS LZ77 compressed (0x10 header); the ROM
    side expands it with LZ77UnCompWram into the framebuffer.
  * Previews: per still, a 240x160 graded PNG and a 240x160
    256-colour PNG (the exact palette/indices the header carries)
    are written next to the sources, mirroring the existing
    preview240/ layout.

Adopted stills (2026-12-04, DECISIONS.md "P10 中ボス1リテイクの
本採用とカットイン／ED統合の開始"):
  cutin_midboss1 -- RETAKE version (retake_midboss1/extracted);
    the rejected original in assets_cutin_gemini/extracted is NOT
    used.
  cutin_midboss2 / cutin_rival / cutin_lastboss -- as adopted.
  ed_mv01 / ed_mv03 / ed_mv04 -- ED, provisional set.
  ed_mv02_dragon -- retake NOT yet arrived; NOT included here.
    When it arrives and is adopted, add one line to `stills`
    below (see the commented line) and re-run; no header
    placeholder is emitted for it in the meantime.

Deterministic: same inputs -> same outputs (median-cut, no dither
randomness; Floyd-Steinberg is deterministic).
"""
from PIL import Image
import os, struct, sys

BASE = os.path.join(os.path.dirname(__file__), "..", "..")
OUT = os.path.join(os.path.dirname(__file__), "..", "source",
                   "cutin_ed_stills.h")
OUT_C = os.path.splitext(OUT)[0] + ".c"
CUTIN_PREVIEW_DIR = os.path.join(
    BASE, "assets_cutin_gemini", "preview240_cutin_ed")
ED_PREVIEW_DIR = os.path.join(
    BASE, "assets_ed_gemini", "preview240_cutin_ed")

W, H = 240, 160

# standard UI colours at C_* indices 0..34 (5-bit RGB, mirrors
# setPalette() in main.c -- keep in sync if those ever change).
# Copied verbatim from tools/gen_op_stills.py.
UI_RGB5 = [
    (0, 0, 0),    # 0 TRANSP
    (10, 10, 14), (12, 12, 17),           # FLOOR, FLOOR2
    (8, 24, 28), (6, 19, 23),             # PAINT, PAINT2
    (14, 14, 18), (21, 21, 27),           # WALL, WALL2
    (15, 11, 9), (24, 19, 14),            # HARD, HARD2
    (21, 13, 5), (28, 19, 9),             # SOFT, SOFT2
    (4, 4, 6), (25, 25, 29),              # BOMB, BOMB_HI
    (31, 20, 4), (31, 10, 2),             # BLAST1, BLAST2
    (30, 30, 30), (31, 22, 16),           # WHITE, SKIN
    (28, 6, 6), (6, 12, 28),              # RED, BLUE
    (26, 14, 6), (6, 22, 20),             # HAIR, DRESS
    (10, 26, 10), (6, 18, 6),             # SLIME, SLIME2
    (2, 2, 3), (31, 24, 8),               # BLACK, GOLD
    (8, 8, 14), (29, 29, 29),             # HUD, TEXT
    (20, 30, 31), (16, 16, 18),           # BULLET, GRAY
    (5, 5, 9), (30, 8, 12),               # DARK, HEART
    (18, 28, 28),                         # SKID
    (6, 11, 25), (12, 21, 30),            # WATER, WATER2
    (3, 9, 11),                           # DARKPNT
]
assert len(UI_RGB5) == 35


def to8(v5):
    return (v5 << 3) | (v5 >> 2)


def grade_none(px):
    """Cut-ins: no grading (full-screen display, no subtitle)."""
    return px


def grade_cut(px):
    """Subtitle strip: rows 122..159 ease 1.0 -> 0.34 (full from
    row 134 down). Identical to gen_op_stills.py grade_cut."""
    out = []
    for y in range(H):
        if y < 122:
            f = 1.0
        elif y < 134:
            f = 1.0 - 0.66 * ((y - 122) / 11.0)
        else:
            f = 0.34
        for x in range(W):
            r, g, b = px[y * W + x]
            out.append((int(r * f), int(g * f), int(b * f)))
    return out


def lz77(data):
    """GBA BIOS LZ77 (0x10) compressor."""
    n = len(data)
    out = bytearray()
    out.append(0x10)
    out += bytes((n & 0xFF, (n >> 8) & 0xFF, (n >> 16) & 0xFF))
    # index of 3-byte sequences -> recent positions
    table = {}
    pos = 0
    while pos < n:
        flag_at = len(out)
        out.append(0)
        flags = 0
        for bit in range(8):
            if pos >= n:
                break
            best_len, best_disp = 0, 0
            if pos + 2 < n:
                key = bytes(data[pos:pos + 3])
                for cand in reversed(table.get(key, [])[-8:]):
                    disp = pos - cand
                    if disp > 4096:
                        break
                    ln = 0
                    while (pos + ln < n and ln < 18
                           and data[pos + ln] == data[cand + ln]):
                        ln += 1
                    if ln > best_len:
                        best_len, best_disp = ln, disp
                        if ln >= 18:
                            break
            if best_len >= 3:
                flags |= 0x80 >> bit
                d = best_disp - 1
                out.append(((best_len - 3) << 4) | (d >> 8))
                out.append(d & 0xFF)
                for k in range(pos, pos + best_len):
                    if k + 2 < n:
                        table.setdefault(bytes(data[k:k + 3]),
                                         []).append(k)
                pos += best_len
            else:
                out.append(data[pos])
                if pos + 2 < n:
                    table.setdefault(bytes(data[pos:pos + 3]),
                                     []).append(pos)
                pos += 1
        out[flag_at] = flags
    while len(out) % 4:
        out.append(0)
    return bytes(out)


def convert(name, path, grade, preview_dir):
    img = Image.open(path).convert("RGB")
    img = img.resize((W, H), Image.LANCZOS)
    px = list(img.getdata())
    # snap to the 5-bit grid (in 8-bit representation)
    px = [tuple(to8(c >> 3) for c in p) for p in px]
    px = grade(px)
    graded = Image.new("RGB", (W, H))
    graded.putdata(px)

    reserved = {}
    for i, (r, g, b) in enumerate(UI_RGB5):
        reserved[i] = (to8(r), to8(g), to8(b))
    free = [i for i in range(256) if i not in reserved]

    q = graded.quantize(colors=len(free), method=Image.MEDIANCUT,
                        dither=Image.FLOYDSTEINBERG)
    qpal = q.getpalette()
    used = max(q.getdata()) + 1
    pal = [(0, 0, 0)] * 256
    for i, rgb in reserved.items():
        pal[i] = rgb
    for j in range(used):
        pal[free[j]] = tuple(qpal[j * 3:j * 3 + 3])
    indices = bytes(free[v] for v in q.getdata())
    comp = lz77(indices)
    pal15 = []
    for (r, g, b) in pal:
        pal15.append((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10))

    # Previews: graded 240x160, and the exact 256-colour image the
    # header carries (palette + indices as emitted).
    os.makedirs(preview_dir, exist_ok=True)
    graded.save(os.path.join(preview_dir, f"{name}_240x160.png"))
    prev256 = Image.new("RGB", (W, H))
    prev256.putdata([pal[i] for i in indices])
    prev256.save(os.path.join(preview_dir, f"{name}_240x160_256.png"))

    print(f"{name}: colours used {used}/{len(free)}, "
          f"raw {len(indices)} -> lz77 {len(comp)}")
    return pal15, comp


def emit_decl(name):
    return (f"extern const u16 {name}_pal[256];\n"
            f"extern const u8 {name}_img[];")


def emit(name, pal15, comp):
    lines = []
    lines.append(f"const u16 {name}_pal[256] = {{")
    for i in range(0, 256, 8):
        lines.append("  " + ",".join(f"0x{v:04X}" for v in pal15[i:i + 8]) + ",")
    lines.append("};")
    lines.append(f"const u8 {name}_img[] = {{")
    for i in range(0, len(comp), 16):
        lines.append("  " + ",".join(str(b) for b in comp[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    # (symbol, source path relative to BASE, grade, preview dir)
    # NOTE: ed_mv02 is deliberately absent -- its retake has not
    # arrived yet. When it is adopted, add one line here:
    #   ("ed_mv02", os.path.join("assets_ed_gemini", "extracted",
    #                            "ed_mv02_dragon.png"), grade_cut,
    #    ED_PREVIEW_DIR),
    # (after the ed_mv01 line, to keep ED order) and re-run.
    stills = [
        ("cutin_midboss1",
         os.path.join("assets_cutin_gemini", "retake_midboss1",
                      "extracted", "cutin_midboss1.png"),
         grade_none, CUTIN_PREVIEW_DIR),
        ("cutin_midboss2",
         os.path.join("assets_cutin_gemini", "extracted",
                      "cutin_midboss2.png"),
         grade_none, CUTIN_PREVIEW_DIR),
        ("cutin_rival",
         os.path.join("assets_cutin_gemini", "extracted",
                      "cutin_rival.png"),
         grade_none, CUTIN_PREVIEW_DIR),
        ("cutin_lastboss",
         os.path.join("assets_cutin_gemini", "extracted",
                      "cutin_lastboss.png"),
         grade_none, CUTIN_PREVIEW_DIR),
        ("ed_mv01",
         os.path.join("assets_ed_gemini", "extracted",
                      "ed_mv01_spread.png"),
         grade_cut, ED_PREVIEW_DIR),
        ("ed_mv03",
         os.path.join("assets_ed_gemini", "extracted",
                      "ed_mv03_floors.png"),
         grade_cut, ED_PREVIEW_DIR),
        ("ed_mv04",
         os.path.join("assets_ed_gemini", "extracted",
                      "ed_mv04_last.png"),
         grade_cut, ED_PREVIEW_DIR),
    ]
    head = ["// Generated by tools/gen_cutin_ed_stills.py -- do not edit.",
            "// Boss cut-in + ED stills (P10, adopted 2026-12-04):",
            "// Mode 4 240x160, per-still 256-colour palette (UI",
            "// colours reserved at their C_* indices) +",
            "// LZ77-compressed index data for LZ77UnCompWram into",
            "// the framebuffer. Cut-ins: no grading. ED cuts:",
            "// bottom rows darkened for the subtitle strip.",
            "// ed_mv02 is NOT included yet (retake not arrived);",
            "// add one line to `stills` in the generator and",
            "// re-run when its retake is adopted.",
            "// Declarations only -- the array definitions live in",
            "// cutin_ed_stills.c (same generator), so several",
            "// translation units can include this header safely.",
            "#ifndef CUTIN_ED_STILLS_H", "#define CUTIN_ED_STILLS_H",
            "#include <gba_types.h>", ""]
    body = ["// Generated by tools/gen_cutin_ed_stills.py -- do not edit.",
            "// Boss cut-in + ED stills: array definitions (the",
            "// declarations are in cutin_ed_stills.h).",
            "#include \"cutin_ed_stills.h\"", ""]
    total = 0
    for name, rel, grade, preview_dir in stills:
        pal15, comp = convert(name, os.path.join(BASE, rel),
                              grade, preview_dir)
        total += len(comp)
        head.append(emit_decl(name))
        head.append("")
        body.append(emit(name, pal15, comp))
        body.append("")
    head.append("#endif")
    with open(OUT, "w") as f:
        f.write("\n".join(head) + "\n")
    with open(OUT_C, "w") as f:
        f.write("\n".join(body) + "\n")
    print(f"wrote {OUT} + {OUT_C}; total compressed image bytes: {total}")


if __name__ == "__main__":
    main()
