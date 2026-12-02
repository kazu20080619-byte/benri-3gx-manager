"""べんり3GX マネージャー専用の完全日本語フォント (font_mgr.bcfnt) を生成する。

共通/フォント/font.bcfnt では 13px ヒンティングの影響で '-' (U+002D), '―' (U+2015),
全角スペース (U+3000) が抜け落ちていたほか、ゲーム名に使われる '™' '®' '©' 'é' '−' '♥' 等も
未収録だったため '?' に文字化けしていた。
本スクリプトは 共通/フォント/BIZUDGothic-Regular.ttf を 2x スーパーサンプル描画し、
欠落ゼロ・にじみなしの 14x16 A4 BCFNT を マネージャー/assets/font_mgr.bcfnt として生成する。
"""
import json
import re
import struct
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
MGR = HERE.parent
ROOT = MGR.parent
COMMON_FONT = ROOT / "共通" / "フォント"
TTF_PATH = COMMON_FONT / "BIZUDGothic-Regular.ttf"
CHAR_LIST = COMMON_FONT / "入れた字の一覧.txt"
OUT_BCFNT = HERE / "font_mgr.bcfnt"

PITCH_W, PITCH_H = 14, 16
CELL_W, CELL_H = PITCH_W - 1, PITCH_H - 1
SHEET_W = SHEET_H = 128
ROWS, LINES = SHEET_W // PITCH_W, SHEET_H // PITCH_H  # 9 x 8 = 72
PER_SHEET = ROWS * LINES
A4 = 0xB


def pos_in_sheet(px: int, py: int) -> int:
    tx, ty = px // 8, py // 8
    x, xx, xxx = (px >> 2) & 1, (px >> 1) & 1, px & 1
    y, yy, yyy = (py >> 2) & 1, (py >> 1) & 1, py & 1
    return (xxx + xx * 4 + x * 16 + tx * 64) + (yyy * 2 + yy * 8 + y * 32 + ty * SHEET_W * 8)


def collect_codepoints() -> list[int]:
    cps = set()
    if CHAR_LIST.exists():
        for tok in CHAR_LIST.read_text(encoding="utf-8").split():
            cps.add(int(tok))

    # ASCII 全文字 (0x20..0x7E: '-' を含む)
    cps.update(range(0x20, 0x7F))
    # Latin-1 Supplement (é, É, à, ®, ©, ×, ÷, ± など 3DS タイトル名対応)
    cps.update(range(0x00A0, 0x0100))
    # ハイフン・ダッシュ・三点リーダー・商標・矢印・記号・全角スペース・波ダッシュ・全角記号
    cps.update([
        0x2010, 0x2011, 0x2012, 0x2013, 0x2014, 0x2015, 0x2025, 0x2026,
        0x2122, 0x2212, 0x2500, 0x2605, 0x2606, 0x2661, 0x2665, 0x266A, 0x266B,
        0x3000, 0x301C, 0x30FC,
    ])
    cps.update(range(0x2190, 0x219A))  # ←↑→↓↔↕↖↗↘↙
    cps.update(range(0x2160, 0x2170))  # Ⅰ..Ⅻ
    cps.update(range(0x3001, 0x30FF))  # 句読点・ひらがな・カタカナ全域
    cps.update(range(0xFF01, 0xFF61))  # 全角英数記号・全角チルダ

    # マネージャー/src と games.json に登場する全文字も念のため回収
    for p in list((MGR / "src").glob("*.cpp")) + list((MGR / "src").glob("*.hpp")):
        for ch in p.read_text(encoding="utf-8"):
            if 0x20 <= ord(ch) < 0x10000:
                cps.add(ord(ch))
    games_json = ROOT / "共通" / "games.json"
    if games_json.exists():
        for ch in games_json.read_text(encoding="utf-8"):
            if 0x20 <= ord(ch) < 0x10000:
                cps.add(ord(ch))

    return sorted(cps)


def render_glyph(font_1x: ImageFont.FreeTypeFont, font_2x: ImageFont.FreeTypeFont, cp: int, ascent_1x: int, ascent_2x: int):
    ch = chr(cp)
    if cp == 0x20 or cp == 0x00A0:
        return Image.new("L", (CELL_W, CELL_H), 0), max(4, 13 // 3)
    if cp == 0x3000:
        return Image.new("L", (CELL_W, CELL_H), 0), CELL_W + 1

    # まず通常 13px で描画し、細い横棒 ('-', '―', '−' 等) が消える場合は 2x スーパーサンプルで鮮明に復元
    adv = font_1x.getlength(ch)
    img = Image.new("L", (CELL_W, CELL_H), 0)
    ImageDraw.Draw(img).text((0, ascent_1x), ch, font=font_1x, fill=255, anchor="ls")

    if img.getbbox() is None:
        # 2x 解像度で描いて縮小（'-' や '―' の細い水平ストロークも確実に残る）
        big = Image.new("L", (CELL_W * 2, CELL_H * 2), 0)
        ImageDraw.Draw(big).text((0, ascent_2x), ch, font=font_2x, fill=255, anchor="ls")
        if big.getbbox() is not None:
            img = big.resize((CELL_W, CELL_H), Image.BILINEAR)
            # 薄い横線を少し強調してくっきりさせる
            px = img.load()
            for y in range(CELL_H):
                for x in range(CELL_W):
                    v = px[x, y]
                    if v > 0:
                        px[x, y] = min(255, int(v * 1.85))
        elif cp in (0x002D, 0x2010, 0x2011, 0x2012, 0x2013, 0x2212):
            # 万一の最終フォールバック: 鮮明なハイフン水平バー
            d = ImageDraw.Draw(img)
            d.rectangle([1, 7, 5, 8], fill=240)
            adv = max(adv, 7)
        elif cp in (0x2014, 0x2015, 0x2500):
            d = ImageDraw.Draw(img)
            d.rectangle([0, 7, CELL_W - 1, 8], fill=240)
            adv = CELL_W + 1
        else:
            return None

    adv_i = max(1, int(round(adv)))
    if adv_i >= CELL_W - 1:
        adv_i = CELL_W + 1
    return img, adv_i


def write_bcfnt(glyphs, ascent: int, out: Path):
    n = len(glyphs)
    nsheets = (n + PER_SHEET - 1) // PER_SHEET
    sheet_size = SHEET_W * SHEET_H // 2
    sheets = bytearray(sheet_size * nsheets)
    widths = []
    for i, (_c, img, adv) in enumerate(glyphs):
        s, k = divmod(i, PER_SHEET)
        ox, oy = (k % ROWS) * PITCH_W + 1, (k // ROWS) * PITCH_H + 1
        px = img.load()
        for y in range(CELL_H):
            for x in range(CELL_W):
                a = px[x, y] >> 4
                if not a:
                    continue
                p = pos_in_sheet(ox + x, oy + y)
                sheets[s * sheet_size + p // 2] |= a << ((p & 1) * 4)
        widths.append((0, CELL_W, min(255, adv)))

    codes = [c for c, _i, _a in glyphs]
    index = {c: i for i, c in enumerate(codes)}

    runs, cur = [], [codes[0]]
    for c in codes[1:]:
        if c - cur[-1] > 32:
            runs.append(cur)
            cur = [c]
        else:
            cur.append(c)
    runs.append(cur)
    cmaps = []
    for r in runs:
        b, e = r[0], r[-1]
        if e - b + 1 == len(r):
            cmaps.append((b, e, 0, struct.pack("<H", index[b]) + b"\0\0"))
        else:
            tab = b"".join(struct.pack("<H", index.get(c, 0xFFFF)) for c in range(b, e + 1))
            if len(tab) % 4:
                tab += b"\0\0"
            cmaps.append((b, e, 1, tab))

    def align(x: int, a: int) -> int:
        return (x + a - 1) // a * a

    HDR, FINF_SZ, TGLP_SZ = 0x14, 0x20, 0x20
    finf_off = HDR
    tglp_off = finf_off + FINF_SZ
    sheet_off = align(tglp_off + TGLP_SZ, 0x80)
    cwdh_off = sheet_off + len(sheets)
    cwdh_body = b"".join(struct.pack("<bBB", *w) for w in widths)
    cwdh_sz = align(8 + 8 + len(cwdh_body), 4)
    cmap_offs, p = [], cwdh_off + cwdh_sz
    for b, e, m, body in cmaps:
        cmap_offs.append(p)
        p += align(8 + 12 + len(body), 4)
    total = p

    buf = bytearray(total)
    alter = index.get(ord("?"), 0)
    lf = PITCH_H
    struct.pack_into("<4sHHIII", buf, 0, b"CFNT", 0xFEFF, HDR, 0x03000000, total, 3 + len(cmaps))
    struct.pack_into("<4sIBBHbBBBIIIBBBB", buf, finf_off, b"FINF", FINF_SZ, 1, lf, alter, 0, CELL_W, CELL_W + 1, 1,
                     tglp_off + 8, cwdh_off + 8, cmap_offs[0] + 8, PITCH_H, PITCH_W, ascent, 0)
    struct.pack_into("<4sIBBBBIHHHHHHI", buf, tglp_off, b"TGLP", sheet_off - tglp_off, CELL_W, CELL_H, ascent, CELL_W,
                     sheet_size, nsheets, A4, ROWS, LINES, SHEET_W, SHEET_H, sheet_off)
    buf[sheet_off : sheet_off + len(sheets)] = sheets
    struct.pack_into("<4sIHHI", buf, cwdh_off, b"CWDH", cwdh_sz, 0, n - 1, 0)
    buf[cwdh_off + 16 : cwdh_off + 16 + len(cwdh_body)] = cwdh_body
    for k, ((b, e, m, body), off) in enumerate(zip(cmaps, cmap_offs)):
        nxt = cmap_offs[k + 1] + 8 if k + 1 < len(cmaps) else 0
        size = align(8 + 12 + len(body), 4)
        struct.pack_into("<4sIHHHHI", buf, off, b"CMAP", size, b, e, m, 0, nxt)
        buf[off + 20 : off + 20 + len(body)] = body
    out.write_bytes(bytes(buf))
    return n, nsheets, len(cmaps), total


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    font_1x = ImageFont.truetype(str(TTF_PATH), 13)
    font_2x = ImageFont.truetype(str(TTF_PATH), 26)
    asc1, desc1 = font_1x.getmetrics()
    ascent_1x = min(CELL_H - 1, max(asc1, round((CELL_H + asc1 - desc1) / 2)))
    asc2, desc2 = font_2x.getmetrics()
    ascent_2x = min(CELL_H * 2 - 1, max(asc2, round((CELL_H * 2 + asc2 - desc2) / 2)))

    codes = collect_codepoints()
    glyphs = []
    for cp in codes:
        res = render_glyph(font_1x, font_2x, cp, ascent_1x, ascent_2x)
        if res is not None:
            glyphs.append((cp, res[0], res[1]))

    n, ns, nc, total = write_bcfnt(glyphs, ascent_1x, OUT_BCFNT)
    print(f"生成完了: {OUT_BCFNT} (文字数 {n}・シート {ns}枚・CMAP {nc}・{total // 1024} KB)")


if __name__ == "__main__":
    main()
