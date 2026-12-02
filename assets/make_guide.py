"""リリィ（案内役サキュバス）の4表情シートから、透過済み3DS用スプライト(lily.bin)とプレビューを生成する。

フォーマット (lily.bin):
  0x00: "LILY" (4B)
  0x04: u16 width, u16 height, u16 count, u16 reserved
  0x0C: count 枚分の RGBA8888 ピクセルデータ (行優先・上から下)
"""
import shutil
import struct
import sys
from pathlib import Path
from PIL import Image

HERE = Path(__file__).resolve().parent
GUIDE_DIR = HERE / "guide"
SRC_SHEET = GUIDE_DIR / "lily_sheet.png"
OUT_BIN = GUIDE_DIR / "lily.bin"
OUT_PREVIEW = GUIDE_DIR / "preview_lily.png"

# 上画面右側に綺麗に収まるバスト〜太ももサイズ (400x240 のうち右側 116x192)
OUT_W = 116
OUT_H = 192


def chroma_key_and_despill(im: Image.Image) -> Image.Image:
    """純緑 (#00FF00) 背景を滑らかな透過に変換し、輪郭の緑かぶり(スピル)を除去する"""
    rgba = im.convert("RGBA")
    px = rgba.load()
    w, h = rgba.size
    for y in range(h):
        for x in range(w):
            r, g, b, _a = px[x, y]
            mx = r if r > b else b
            # 緑の超過度
            excess = g - mx
            if g > 135 and excess > 48:
                # 完全に背景（透明）
                px[x, y] = (0, 0, 0, 0)
            elif g > 90 and excess > 14:
                # 輪郭の半透明領域（ソフトアルファ＋デスピル）
                alpha = int(255 * (1.0 - (excess - 14) / 34.0))
                alpha = max(0, min(255, alpha))
                ng = min(g, mx)
                px[x, y] = (r, ng, b, alpha)
            else:
                # キャラ内部のわずかな緑反射だけ抑える
                ng = min(g, mx + 6) if excess > 6 else g
                px[x, y] = (r, ng, b, 255)
    return rgba


def split_four_sprites(sheet: Image.Image) -> list[Image.Image]:
    """横並び4体を X 方向シルエット投影で正確に分離し、各キャラ上部(顔〜太もも)を統一サイズへ整える"""
    w, h = sheet.size
    rgba = chroma_key_and_despill(sheet)
    px = rgba.load()

    # 各 X 列の不透明ピクセル数から 4 つの山を見つける
    col_counts = [0] * w
    for x in range(w):
        cnt = 0
        for y in range(h):
            if px[x, y][3] > 32:
                cnt += 1
        col_counts[x] = cnt

    spans = []
    in_span = False
    start = 0
    for x, c in enumerate(col_counts):
        if c > 10 and not in_span:
            in_span = True
            start = x
        elif c <= 10 and in_span:
            if x - start > w // 12:
                spans.append((start, x))
            in_span = False
    if in_span and w - start > w // 12:
        spans.append((start, w))

    # 万一4分割できなかった場合は等分フォールバック
    if len(spans) != 4:
        step = w // 4
        spans = [(i * step, (i + 1) * step) for i in range(4)]

    sprites = []
    for x0, x1 in spans:
        sub = rgba.crop((x0, 0, x1, h))
        bbox = sub.getbbox()
        if not bbox:
            sprites.append(Image.new("RGBA", (OUT_W, OUT_H), (0, 0, 0, 0)))
            continue
        bx0, by0, bx1, by1 = bbox
        # 上端(ツノの先)〜約70%（膝上・表情と手のポーズがはっきり見える構図）を切り出し
        char_h = by1 - by0
        crop_y0 = max(0, by0 - 6)
        crop_y1 = min(h, by0 + int(char_h * 0.72))
        crop_x0 = max(0, bx0 - 4)
        crop_x1 = min(sub.width, bx1 + 4)
        part = sub.crop((crop_x0, crop_y0, crop_x1, crop_y1))

        # 縦横比を保って OUT_W x OUT_H に収める（下揃え・中央寄せ）
        scale = min(OUT_W / part.width, OUT_H / part.height)
        nw = max(1, int(round(part.width * scale)))
        nh = max(1, int(round(part.height * scale)))
        resized = part.resize((nw, nh), Image.LANCZOS)

        canvas = Image.new("RGBA", (OUT_W, OUT_H), (0, 0, 0, 0))
        ox = (OUT_W - nw) // 2
        oy = OUT_H - nh
        canvas.paste(resized, (ox, oy), resized)
        sprites.append(canvas)
    return sprites


def write_lily_bin(sprites: list[Image.Image], out_path: Path):
    buf = bytearray()
    buf += struct.pack("<4sHHHH", b"LILY", OUT_W, OUT_H, len(sprites), 0)
    for sp in sprites:
        buf += sp.convert("RGBA").tobytes()
    out_path.write_bytes(bytes(buf))


def write_preview(sprites: list[Image.Image], out_path: Path):
    """ダーク紺とライト白の2背景で切り抜き品質を目視確認するシート"""
    pad = 8
    pw = len(sprites) * (OUT_W + pad) + pad
    ph = OUT_H * 2 + pad * 3
    prev = Image.new("RGB", (pw, ph), (20, 30, 52))
    # 下半分はライト背景で縁の緑残りチェック
    light = Image.new("RGB", (pw, OUT_H + pad), (242, 246, 252))
    prev.paste(light, (0, OUT_H + pad * 2))
    for i, sp in enumerate(sprites):
        x = pad + i * (OUT_W + pad)
        prev.paste(sp, (x, pad), sp)
        prev.paste(sp, (x, OUT_H + pad * 2), sp)
    prev.save(out_path)


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    GUIDE_DIR.mkdir(parents=True, exist_ok=True)
    if len(sys.argv) >= 2:
        src = Path(sys.argv[1])
        if src.exists():
            Image.open(src).convert("RGB").save(SRC_SHEET)
    if not SRC_SHEET.exists():
        raise SystemExit(f"元画像が見つかりません: {SRC_SHEET}")

    sheet = Image.open(SRC_SHEET)
    sprites = split_four_sprites(sheet)
    write_lily_bin(sprites, OUT_BIN)
    write_preview(sprites, OUT_PREVIEW)
    # バナー合成用の笑顔カットも保存
    sprites[1].save(GUIDE_DIR / "lily_happy.png")
    print(f"リリィ変換完了: {OUT_BIN} ({OUT_BIN.stat().st_size // 1024} KB, {len(sprites)}表情 {OUT_W}x{OUT_H})")


if __name__ == "__main__":
    main()
