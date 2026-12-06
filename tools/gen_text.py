#!/usr/bin/env python3
"""Pre-render Japanese UI strings into 1bpp bitmaps -> source/text_data.h.

Font: Noto Sans CJK JP (system font, SIL OFL). Strings are original UI copy
for this prototype. Each entry: packed rows, MSB first, width x height.
"""
from PIL import Image, ImageDraw, ImageFont
import os

FONT_PATH = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
OUT = os.path.join(os.path.dirname(__file__), "..", "source", "text_data.h")

# (symbol, string, pixel size)
STRINGS = [
    ("TITLE",     "ボムダン2", 30),
    ("SUBTITLE",  "ぬりかえフロア", 14),
    ("OBJ1",      "ばくだんで ゆかを ぬろう！", 12),
    ("OBJ2",      "50%いじょう ぬると かいだんが ひらく", 12),
    ("OBJ3",      "カレンは ぬった ゆかだけ あるける", 12),
    ("OBJ4",      "ぬった ゆかから ひかりだまで こうげき", 12),
    ("CTRLS",     "じゅうじ：いどう　A：ばくだん　B：じゅう", 11),
    ("PRESS",     "START：スタート", 12),
    ("PROMPT1",   "Aで ばくだんを おいて みよう", 11),
    ("HINTKAREN", "カレンは ぬった ゆかの うえで こうげきできる", 10),
    ("ATO",       "あと", 11),
    ("DEHIRAKU",  "%で かいだんが ひらく", 11),
    ("HIRAKU",    "かいだんが ひらいた！", 12),
    ("CLEAR",     "クリア！", 26),
    ("TIMEJ",     "タイム", 12),
    ("NURIJ",     "ぬり", 12),
    ("TOTITLE",   "START：タイトルへ", 11),
    ("GAMEOVER",  "ゲームオーバー", 24),
    ("RETRY",     "START：リトライ", 12),
    ("JIN",       "ぬり", 10),
    ("HPJ",       "たいりょく", 10),
    ("WAITKAREN", "カレンを まっている！", 11),
    ("KDOWN",     "カレンが ダウンした！", 11),
    ("LBLTOT",    "ぜんたい", 10),
    ("LBLUPD",    "こうしん", 10),
    ("LBLREN",    "びょうが", 10),
    ("LBLKAR",    "カレン", 10),
    ("KHPJ",      "カレン", 10),
    ("OBJ5",      "カレンと いっしょに かいだんを あがろう", 12),
    ("WAITNO",    "カレンが ついて こられない！", 11),
    ("IKERU",     "かいだん いける！", 11),
    ("STOPJ",     "ぞういん ストップ", 11),
    ("FLOORJ",    "フロア", 8),
    ("FLOORB",    "フロア", 12),
    # stage 2: floor-card names (provisional, normal-terrain floors)
    ("FN1",       "はじまりの へや", 14),
    ("FN2",       "ひらけた だいち", 14),
    ("FN3",       "わなの へや", 14),
    ("FN4",       "みずの わたり", 14),
    ("FN5",       "くらやみの へや", 14),
    ("FN6",       "ベルトの ろうか", 14),
    ("FN7",       "ライバルの ひろば", 14),
    ("FN8",       "ボスの あいだ", 14),
    ("CARDHINT",  "A：すすむ", 11),
    # stage 2: blessing selection (all card text is provisional)
    ("BLESSJ",    "しゅくふくを えらぼう", 14),
    ("BLESSHINT", "じゅうじキー：えらぶ　A：きめる", 11),
    ("B1N",       "ひろがる ばくふう", 12),
    ("B1E",       "こうか：ばくふう +1ます", 10),
    ("B1C",       "だいしょう：ぞうえん が はやい", 10),
    ("B2N",       "れんぞく ボム", 12),
    ("B2E",       "こうか：ボム 3こ おける", 10),
    ("B2C",       "だいしょう：ばくはつ が おそい", 10),
    ("B3N",       "さきぬりの ゆか", 12),
    ("B3E",       "こうか：はじめの ぬり +1", 10),
    ("B3C",       "だいしょう：かいだん 55%", 10),
    ("B4N",       "カレンの きずな", 12),
    ("B4E",       "こうか：あえる はんい 2ます", 10),
    ("B4C",       "だいしょう：ひかりだま が おそい", 10),
    ("B5N",       "まもりの ぬり", 12),
    ("B5E",       "こうか：むてき じかん が ながい", 10),
    ("B5C",       "だいしょう：はじめの ぬり -1", 10),
    ("B6N",       "はやあし", 12),
    ("B6E",       "こうか：いどう そくど +", 10),
    ("B6C",       "だいしょう：カレンの ダウン が ながい", 10),
    # phase C2: traps
    ("TRAPHINT",  "ゆかを ぬると わなが みえる！", 11),
    ("SLEEPJ",    "ねむって しまった！", 11),
    # phase C3: difficulty
    ("DIFFJ",     "むずかしさ", 11),
    ("DEASY",     "EASY", 12),
    ("DNORM",     "NORMAL", 12),
    ("DHARD",     "HARD", 12),
    # phase C5: boss
    ("BOSSANGER", "ボスが おこった！", 11),
    # phase C4/C-27: medals + death info (medal names approved as
    # official by ruling 40, 2026-11-29)
    ("MEDALGET",  "メダル かくとく！", 11),
    ("MEDALJ",    "メダル", 10),
    ("DCAUSEJ",   "しにん", 10),
    ("DCBLAST",   "ばくだんの ばくふう", 11),
    ("DCENEMY",   "てきの こうげき", 11),
    ("DCTRAPP",   "わな", 11),
    ("DCBOSS",    "ボス", 11),
    ("DKARENOK",  "カレンは けんざい", 11),
    ("DKARENDN",  "カレンは ダウン中だった", 11),
    ("M1N",       "ぬりはじめ", 10),
    ("M2N",       "みちしるべ", 10),
    ("M3N",       "いろどり しょくにん", 10),
    ("M4N",       "ぜんめんの いろ", 10),
    ("M5N",       "あいのて ごうりゅう", 10),
    ("M6N",       "まもりぬき", 10),
    ("M7N",       "カレン むきずの みち", 10),
    ("M8N",       "ひかりだまの きずな", 10),
    ("M9N",       "いろぐい たいじ", 10),
    ("M10N",      "はがし かえし", 10),
    ("M11N",     "たいりつの さき", 10),
    ("M12N",      "いろの かいほうしゃ", 10),
    # M1-follow: death by enemy type (all provisional copy)
    ("ET0",       "きほんがた", 11),
    ("ET1",       "まわりこみ", 11),
    ("ET2",       "ぬりまもり", 11),
    ("ET3",       "キッカー", 11),
    ("ET4",       "すべらない", 11),
    ("DCMID",     "ちゅうボス", 11),
    # M1-follow: Karen revive banner (provisional copy)
    ("KAREVIVE",  "カレンが もどってきた！", 11),
    # M1-follow: floor-card story beats (PROVISIONAL, from DRAFT_PENDING
    # sec. 2 -- final copy is the user's call)
    ("ST1",       "いろを なくした ちてい。カレンと であった", 10),
    ("ST2",       "いろの いずみが ある、ひらけた だいち", 10),
    ("ST3",       "いろを くらう ものが、あらわれた", 10),
    ("ST4",       "みずが、ゆくてを さえぎる", 10),
    ("ST5",       "くらやみ。ぬった いろだけが ほのかに ひかる", 10),
    ("ST6",       "カレン「ここからは、わたしが えらびます」", 10),
    ("ST7",       "ライバル「いろは つよいやつが もつもんだ」", 10),
    ("ST8",       "いろを どくせんする ものとの けっせん", 10),
    # M1-follow: floor-card how-to hints (provisional copy)
    ("FH1",       "ばくふう 1はつで てきは たおれる", 10),
    ("FH2",       "おおきな へや。いちどに ひろく ぬれる", 10),
    ("FH3",       "ちゅうボスは あるいた ゆかの いろを たべる", 10),
    ("FH4",       "みずの うえは ぬれない。はしで わたろう", 10),
    ("FH5",       "はがし こうげきは ひかりだま 2はつで とまる", 10),
    ("FH6",       "キッカーは ばくだんを けってくる", 10),
    ("FH7",       "ライバルは ばくだんを けって じゃまする", 10),
    ("FH8",       "よちょうちゅうの ボスに ひかりだま 2はつ", 10),
    # ruling 40: medal condition hints, shown for UNOWNED medals on
    # the medal screen (DRAFT_PENDING sec. 3 display policy: hints,
    # never "???"). Derived from each medal's approved condition.
    # Appended last so every earlier TXT_* index stays stable.
    ("M1H",       "じんち 50%に たっせい", 8),
    ("M2H",       "カレンと かいだんを あがる", 8),
    ("M3H",       "ゆか 10000マス ぬる", 8),
    ("M4H",       "1フロア 100% ぬる", 8),
    ("M5H",       "30秒で カレンと あがる", 8),
    ("M6H",       "カレン無ダウンで 全クリア", 8),
    ("M7H",       "カレン無ダウンで 3フロア", 8),
    ("M8H",       "ひかりだま 100回 ひるませ", 8),
    ("M9H",       "3Fの 中ボスを たおす", 8),
    ("M10H",      "5Fの 中ボスを たおす", 8),
    ("M11H",      "7F ライバルに かつ", 8),
    ("M12H",      "ラスボスを たおす", 8),
    # Ruling 43: death by new enemy types (appended LAST so the
    # existing TXT_* indices never shift; provisional copy)
    ("ET5",       "スライム", 11),
    ("ET6",       "コウモリ", 11),
    ("ET7",       "いわあるき", 11),
    # Phase E P4: route choice + run rank (appended LAST again so the
    # existing TXT_* indices never shift; all copy provisional)
    ("ROUTEJ",    "ゆくさきを えらぼう", 14),
    ("SAFEN",     "あんぜんな みち", 12),
    ("SAFEE",     "こうか：いつもどおりの フロア", 10),
    ("DANN",      "きけんな みち", 12),
    ("DANE1",     "てきが ふえて つよい", 10),
    ("DANE2",     "アイテム・つよい しゅくふく", 10),
    ("RANKJ",     "ランク", 12),
    ("RKS",       "S", 20),
    ("RKA",       "A", 20),
    ("RKB",       "B", 20),
    ("RKC",       "C", 20),
    ("RKD",       "D", 20),
    # Phase E P6: Pico's gun choice (appended LAST again so the
    # existing TXT_* indices never shift; all copy provisional)
    ("PICOJ",     "ピコの じゅうを てにいれた", 14),
    ("PIERN",     "かんつうだん", 12),
    ("PIERE",     "たまが てきを つらぬく", 10),
    ("RAPN",      "れんしゃだん", 12),
    ("RAPE",      "たまを つぎつぎ うてる", 10),
    # Phase E P8: death by route-only species (appended LAST again
    # so the existing TXT_* indices never shift; provisional copy,
    # same name-only style as ET5-ET7)
    ("ET8",       "すみタコ", 11),
    ("ET9",       "ウィスプ", 11),
    ("ET10",      "ギアローラー", 11),
    ("ET11",      "ミミック", 11),
    # Item-pickup banner (2026-12-03 ruling, appended LAST again):
    # shown with the item's icon for ~1.25 s when the player picks
    # a field item up, so what was gained is readable at a glance.
    # Named after the item ids: there is no ITM5 -- kind 5 was the
    # barrier shield, retired the same day.
    ("ITM0",      "ばくだんが ふえた！", 11),
    ("ITM1",      "ばくふうが のびた！", 11),
    ("ITM2",      "スピードアップ！", 11),
    ("ITM3",      "ハート かいふく！", 11),
    ("ITM4",      "にじしずく ゲット！", 11),
    ("ITM6",      "キックグローブ ゲット！", 11),
    ("ITM7",      "パンチグローブ ゲット！", 11),
    # Pause screen (2026-12-04 ruling, appended LAST again): title,
    # resume hint, the two section headers, and compact held-item
    # names for the status rows (the ITM* strings above are
    # acquisition messages, wrong register for a status list).
    # PN* numbering follows the item kinds, like ITM*.
    ("PAUSEJ",    "ポーズ", 26),
    ("PAUSEHINT", "START：さいかい", 11),
    ("ITEMJ",     "アイテム", 12),
    ("BLESSOWNJ", "しゅくふく", 12),
    ("PN0",       "ばくだん", 11),
    ("PN1",       "ばくふう", 11),
    ("PN2",       "スピード", 11),
    ("PN4",       "にじしずく", 11),
    ("PN6",       "キックグローブ", 11),
    ("PN7",       "パンチグローブ", 11),
    # Mid-boss name banners (2026-12-04 boss-fight package,
    # appended LAST): shown when the arena seals. Names follow the
    # medal stems (M9N / M10N); provisional wording.
    ("MB1NAME",   "いろぐい あらわる", 11),
    ("MB2NAME",   "はがし あらわる", 11),
    # Title difficulty visibility (2026-12-04, appended LAST):
    # blinking change markers around the difficulty value, and
    # the one-line "how to switch" hint under the controls line.
    ("DIFFL",     "＜", 11),
    ("DIFFR",     "＞", 11),
    ("DIFFHINT",  "ひだりみぎで むずかしさが かわる", 9),
    # P10 opening movie subtitles (2026-12-04, appended LAST):
    # one entry per line, two lines per cut (cut 1 has one line).
    # Provisional copy drafted from the approved story outline
    # (STORY_OUTLINE_DRAFT.md); full text recorded in MAIN_NOTES.md.
    ("OPSUB1",    "かつて、ちていは いろに あふれていた", 11),
    ("OPSUB2A",   "ドラゴンが いろを あつめはじめ", 11),
    ("OPSUB2B",   "せかいは はいいろに しずんでいった", 11),
    ("OPSUB3A",   "いろを はこぶ いちぞくの まつえい、カレン", 11),
    ("OPSUB3B",   "いろのない ばしょでは あるけない", 11),
    ("OPSUB4A",   "いろの みちを ひらく れんきんじゅつしは", 11),
    ("OPSUB4B",   "カレンと であった", 11),
    ("OPSUB5A",   "ドラゴンは おそれていた", 11),
    ("OPSUB5B",   "じぶんの いろが きえていく ことを", 11),
    ("OPSUB6A",   "いろを とりもどす たびの はじまり", 11),
    ("OPSUB6B",   "いろは わけあうほどに ふえていく", 11),
    # P10 ending movie subtitles (2026-12-04, appended LAST):
    # provisional copy from the approved story outline's ending
    # (the dragon regains its colour from the colour that came
    # back; Karen can walk anywhere now; the two travel on). Cut 2
    # pairs with the PROVISIONAL pre-retake dragon art -- if the
    # retake changes the scene, revisit line 2A/2B then.
    ("EDSUB1",    "いろの なみが せかいへ ひろがっていく", 11),
    ("EDSUB2A",   "ドラゴンは めぐってきた いろで", 11),
    ("EDSUB2B",   "じぶんの いろを とりもどした", 11),
    ("EDSUB3A",   "ちていに いろと わらいごえが もどった", 11),
    ("EDSUB3B",   "カレンは どこでも あるけるように なった", 11),
    ("EDSUB4A",   "それでも ふたりの たびは つづく", 11),
    ("EDSUB4B",   "いろの うすい ばしょへ、いろを はこぶ", 11),
]


def render(text, size):
    font = ImageFont.truetype(FONT_PATH, size, index=0)
    img = Image.new("L", (4, 4))
    d = ImageDraw.Draw(img)
    bbox = d.textbbox((0, 0), text, font=font)
    w = bbox[2] - bbox[0]
    h = bbox[3] - bbox[1]
    img = Image.new("L", (w, h))
    d = ImageDraw.Draw(img)
    d.text((-bbox[0], -bbox[1]), text, font=font, fill=255)
    return img


def main():
    entries = []
    for sym, text, size in STRINGS:
        img = render(text, size)
        w, h = img.size
        px = img.load()
        data = []
        stride = (w + 7) // 8
        for y in range(h):
            for bx in range(stride):
                byte = 0
                for bit in range(8):
                    x = bx * 8 + bit
                    if x < w and px[x, y] > 100:
                        byte |= 0x80 >> bit
                data.append(byte)
        entries.append((sym, w, h, data))

    with open(OUT, "w") as f:
        f.write("// Generated by tools/gen_text.py -- do not edit.\n")
        f.write("#ifndef TEXT_DATA_H\n#define TEXT_DATA_H\n#include <gba_types.h>\n\n")
        for sym, w, h, data in entries:
            f.write(f"static const u8 TEXT_{sym}_DATA[] = {{")
            f.write(",".join(str(b) for b in data))
            f.write("};\n")
        f.write("\ntypedef struct { const u8 *data; u16 w; u16 h; } TextImg;\n")
        for i, (sym, w, h, data) in enumerate(entries):
            f.write(f"#define TXT_{sym} {i}\n")
        f.write("static const TextImg TEXT_IMGS[] = {\n")
        for sym, w, h, data in entries:
            f.write(f"  {{ TEXT_{sym}_DATA, {w}, {h} }},\n")
        f.write("};\n#endif\n")
    print("wrote", OUT, "entries:", len(entries))


if __name__ == "__main__":
    main()
