"""べんり3GX マネージャー用アイコン(48x48)・バナー(256x128)・起動音(WAV)を生成する。

使い方:
  python マネージャー/assets/make_assets.py
  python マネージャー/assets/make_assets.py --image <自分の画像パス>   # バナー右側の画像を差し替え
  python マネージャー/assets/make_assets.py --no-guide                # バナー右側に画像を載せない
"""
import argparse
import math
import struct
import wave
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
FONT_TTF = ROOT / "共通" / "フォント" / "BIZUDGothic-Regular.ttf"


def load_font(size: int):
    if FONT_TTF.exists():
        return ImageFont.truetype(str(FONT_TTF), size)
    return ImageFont.load_default()


def fit_rgba(src: Image.Image, box_w: int, box_h: int) -> Image.Image:
    im = src.convert("RGBA")
    sw, sh = im.size
    if sw <= 0 or sh <= 0:
        return Image.new("RGBA", (box_w, box_h), (0, 0, 0, 0))
    scale = min(box_w / sw, box_h / sh)
    nw = max(1, int(round(sw * scale)))
    nh = max(1, int(round(sh * scale)))
    resized = im.resize((nw, nh), Image.LANCZOS)
    canvas = Image.new("RGBA", (box_w, box_h), (0, 0, 0, 0))
    ox = (box_w - nw) // 2
    oy = box_h - nh  # 下端揃え
    canvas.paste(resized, (ox, oy), resized)
    return canvas


def make_icon(out: Path):
    """HOME メニュー用 48x48 アイコン（3DS 本体設定・標準ユーティリティ風の落ち着いたデザイン）"""
    img = Image.new("RGB", (48, 48), (246, 248, 250))
    draw = ImageDraw.Draw(img)
    # 外枠 (1px スレートグレー)
    draw.rectangle([0, 0, 47, 47], outline=(172, 182, 196), width=1)
    # 上部の落ち着いたブルーバー
    draw.rectangle([1, 1, 46, 11], fill=(44, 108, 176))
    draw.line([(1, 12), (46, 12)], fill=(198, 206, 216))
    # 中央に "3GX"
    f_big = load_font(15)
    draw.text((24, 24), "3GX", font=f_big, fill=(28, 34, 42), anchor="mm")
    # 下部に "管理"
    f_sub = load_font(10)
    draw.text((24, 39), "管理", font=f_sub, fill=(84, 96, 110), anchor="mm")
    img.save(out)


def make_banner(out: Path, custom_image: Path | None = None, no_guide: bool = False):
    """HOME メニュー上画面用 256x128 バナー（フラットな 3DS 標準風）"""
    img = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    # クリーンなライトカード本体（ネオン枠や多色グラデなし）
    draw.rounded_rectangle(
        [4, 6, 251, 121],
        radius=10,
        fill=(248, 249, 251, 252),
        outline=(168, 178, 192, 255),
        width=2,
    )

    guide_path = None if no_guide else (custom_image if custom_image else (HERE / "guide" / "lily_happy.png"))
    has_guide = bool(guide_path and guide_path.exists())
    text_right = 178 if has_guide else 242

    # タイトルバー（単色スレートブルー）
    draw.rounded_rectangle([12, 14, text_right, 40], radius=5, fill=(44, 108, 176, 255))
    f_title = load_font(12)
    draw.text(((12 + text_right) // 2, 27), "べんり3GX マネージャー", font=f_title, fill=(255, 255, 255, 255), anchor="mm")

    # 落ち着いた箇条書き（3DS 標準ツール調）
    f_body = load_font(10)
    lines = [
        "・一括導入 / タイトル最適化",
        "・ID自動特定 / フォルダ生成",
        "・GitHub / Drive / Wi-Fi 更新",
    ]
    y = 51
    for ln in lines:
        draw.text((16, y), ln, font=f_body, fill=(40, 48, 58, 255))
        y += 17

    draw.line([(14, 103), (text_right, 103)], fill=(210, 216, 224, 255), width=1)
    f_sub = load_font(9)
    draw.text((16, 108), "Luma3DS 3GX 導入・管理ツール", font=f_sub, fill=(104, 114, 128, 255))

    # 右端に案内画像（標準または自分の画像）を自然に合成
    if has_guide:
        draw.line([(183, 14), (183, 114)], fill=(216, 222, 230, 255), width=1)
        g_img = fit_rgba(Image.open(guide_path), 64, 106)
        img.paste(g_img, (186, 14), g_img)

    img.save(out)


def make_audio(out: Path):
    """HOME メニューでカーソルを合わせたときの控えめなチャイム (22050Hz 16bit mono)"""
    sr = 22050
    dur = 0.45
    n = int(sr * dur)
    notes = [(523.25, 0.0, 0.16), (659.25, 0.09, 0.18), (783.99, 0.18, 0.25)]
    samples = []
    for i in range(n):
        t = i / sr
        v = 0.0
        for freq, start, length in notes:
            dt = t - start
            if 0.0 <= dt < length:
                env = math.sin(math.pi * min(1.0, dt / 0.012)) * math.exp(-dt * 8.0)
                v += env * (0.65 * math.sin(2.0 * math.pi * freq * dt) + 0.2 * math.sin(4.0 * math.pi * freq * dt))
        s = max(-32767, min(32767, int(v * 9000)))
        samples.append(s)
    with wave.open(str(out), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(struct.pack(f"<{len(samples)}h", *samples))


def main():
    ap = argparse.ArgumentParser(description="アイコン・バナー・起動音生成")
    ap.add_argument("--image", type=Path, help="バナー右側に載せる自分の画像パス（省略時は既定）")
    ap.add_argument("--no-guide", action="store_true", help="バナー右側の画像を載せない")
    args = ap.parse_args()

    make_icon(HERE / "icon.png")
    make_banner(HERE / "banner.png", custom_image=args.image, no_guide=args.no_guide)
    make_audio(HERE / "audio.wav")
    print("アセット生成完了:", HERE / "icon.png", HERE / "banner.png", HERE / "audio.wav")


if __name__ == "__main__":
    main()
