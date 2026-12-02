"""自分の好きな画像を「べんり3GX マネージャー」の案内画像・上画面背景に変換して適用するツール。

対応入力形式: PNG / JPG / JPEG / WebP / BMP / GIF など Pillow が読める画像全般

主な使い方:
  1) SD カード用に変換する（CIA を作り直さず差し替え・おすすめ）:
     python マネージャー/画像を変更する.py 自分の画像.png
     python マネージャー/画像を変更する.py 自分の画像.jpg --sd E:/
     python マネージャー/画像を変更する.py 自分の画像.jpg --azahar
     python マネージャー/画像を変更する.py 壁紙.jpg --bg --azahar

  2) CIA / CCI / 3DSX の中に自分の画像を直接焼き込む:
     python マネージャー/画像を変更する.py 自分の画像.png --target bake
     python マネージャー/画像を変更する.py 通常.png --happy 笑顔.png --worried 困り.png --surprised 驚き.png --target bake

  3) 背景透過（グリーンバック / 白背景を切り抜きたいとき）:
     python マネージャー/画像を変更する.py 自分の画像.jpg --chroma-green
     python マネージャー/画像を変更する.py 自分の画像.jpg --chroma-white

  4) 標準画像（リリィ）へ戻す:
     python マネージャー/画像を変更する.py --restore-default
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
from collections import deque
from pathlib import Path
from PIL import Image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
DIST = ROOT / "出来上がり"
ASSETS = HERE / "assets"
GUIDE_DIR = ASSETS / "guide"

CHAR_W, CHAR_H = 116, 192
BG_W, BG_H = 400, 215


def remove_bg_floodfill(im: Image.Image, mode: str) -> Image.Image:
    """外周から連結するグリーンバックまたは白背景だけを自然に透過する"""
    rgba = im.convert("RGBA")
    w, h = rgba.size
    px = rgba.load()
    visited = [[False] * w for _ in range(h)]
    q = deque()

    def is_bg(r, g, b, a):
        if a < 16:
            return True
        if mode == "green":
            return g > 130 and (g - max(r, b)) > 36
        if mode == "white":
            return r > 232 and g > 232 and b > 232 and (max(r, g, b) - min(r, g, b)) < 22
        return False

    for x in range(w):
        for y in (0, h - 1):
            if is_bg(*px[x, y]):
                visited[y][x] = True
                q.append((x, y))
    for y in range(h):
        for x in (0, w - 1):
            if not visited[y][x] and is_bg(*px[x, y]):
                visited[y][x] = True
                q.append((x, y))

    while q:
        cx, cy = q.popleft()
        px[cx, cy] = (0, 0, 0, 0)
        for nx, ny in ((cx - 1, cy), (cx + 1, cy), (cx, cy - 1), (cx, cy + 1)):
            if 0 <= nx < w and 0 <= ny < h and not visited[ny][nx]:
                if is_bg(*px[nx, ny]):
                    visited[ny][nx] = True
                    q.append((nx, ny))

    # 境界のフリンジ軽減
    if mode == "green":
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[x, y]
                if a > 0 and g > max(r, b) + 18:
                    px[x, y] = (r, max(r, b), b, a)
    return rgba


def fit_canvas(im: Image.Image, dst_w: int, dst_h: int, align_bottom: bool) -> Image.Image:
    rgba = im.convert("RGBA")
    if align_bottom:
        bbox = rgba.getbbox()
        if bbox:
            rgba = rgba.crop(bbox)
    sw, sh = rgba.size
    if sw <= 0 or sh <= 0:
        return Image.new("RGBA", (dst_w, dst_h), (0, 0, 0, 0))
    scale = min(dst_w / sw, dst_h / sh)
    nw = max(1, int(round(sw * scale)))
    nh = max(1, int(round(sh * scale)))
    resized = rgba.resize((nw, nh), Image.LANCZOS)
    out = Image.new("RGBA", (dst_w, dst_h), (0, 0, 0, 0))
    ox = (dst_w - nw) // 2
    oy = (dst_h - nh) if align_bottom else (dst_h - nh) // 2
    out.paste(resized, (ox, oy), resized)
    return out


def prepare_image(path: Path, is_bg: bool, chroma: str | None) -> Image.Image:
    if not path.exists():
        raise SystemExit(f"画像ファイルが見つかりません: {path}")
    im = Image.open(path).convert("RGBA")
    if chroma:
        im = remove_bg_floodfill(im, chroma)
    if is_bg:
        return fit_canvas(im, BG_W, BG_H, align_bottom=False)
    return fit_canvas(im, CHAR_W, CHAR_H, align_bottom=True)


def write_lily_bin(out_bin: Path, slots: list[Image.Image]):
    hdr = struct.pack("<4sHHHH", b"LILY", CHAR_W, CHAR_H, len(slots), 0)
    chunks = [hdr]
    for im in slots:
        assert im.size == (CHAR_W, CHAR_H)
        chunks.append(im.convert("RGBA").tobytes())
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_bin.write_bytes(b"".join(chunks))


def resolve_azahar_sd() -> Path:
    appdata = os.environ.get("APPDATA")
    if not appdata:
        raise SystemExit("環境変数 APPDATA が見つかりません。--sd で SD フォルダを直接指定してください。")
    return Path(appdata) / "Azahar" / "sdmc"


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

    ap = argparse.ArgumentParser(description="べんり3GX マネージャーの案内画像・背景を自分の画像に変更する")
    ap.add_argument("image", nargs="?", type=Path, help="使う画像ファイル (PNG/JPG/WebP/BMP 等)")
    ap.add_argument("--bg", action="store_true", help="案内キャラではなく上画面の背景画像として設定する")
    ap.add_argument("--name", help="SD に保存するファイル名（例: my_chara.png。省略時は guide.png / bg_top.png）")
    ap.add_argument("--target", choices=["sd", "bake"], default="sd", help="sd=SDフォルダ出力(既定) / bake=CIA・CCI・3DSXへ直接焼き込み")
    ap.add_argument("--sd", type=Path, help="SD カードのルートパス（例: E:/）を指定すると直接コピー")
    ap.add_argument("--azahar", action="store_true", help="Azahar の仮想 SD フォルダへ直接コピー")
    ap.add_argument("--chroma-green", action="store_true", help="外周の緑背景を透過切り抜きする")
    ap.add_argument("--chroma-white", action="store_true", help="外周の白背景を透過切り抜きする")
    ap.add_argument("--happy", type=Path, help="(bake用) 笑顔スロットに使う画像")
    ap.add_argument("--worried", type=Path, help="(bake用) 困りスロットに使う画像")
    ap.add_argument("--surprised", type=Path, help="(bake用) 驚きスロットに使う画像")
    ap.add_argument("--no-banner", action="store_true", help="(bake用) バナー右側の画像は変更しない")
    ap.add_argument("--no-build", action="store_true", help="(bake用) 画像変換だけ行い build_cia.py は実行しない")
    ap.add_argument("--restore-default", action="store_true", help="内蔵の案内画像・バナーを標準（リリィ）へ戻す")
    args = ap.parse_args()

    chroma = "green" if args.chroma_green else ("white" if args.chroma_white else None)

    if args.restore_default:
        bak = GUIDE_DIR / "lily.bin.orig"
        if bak.exists():
            shutil.copyfile(bak, GUIDE_DIR / "lily.bin")
        elif (ASSETS / "make_guide.py").exists():
            subprocess.run([sys.executable, str(ASSETS / "make_guide.py")], check=True)
        subprocess.run([sys.executable, str(ASSETS / "make_assets.py")], check=True)
        print("標準画像（リリィ）とバナーを復元しました。")
        if not args.no_build:
            subprocess.run([sys.executable, str(HERE / "build_cia.py"), "--no-pack"], check=True)
        return

    if not args.image:
        ap.error("画像ファイルを指定してください（例: python マネージャー/画像を変更する.py my.png）")

    if args.target == "sd":
        out_img = prepare_image(args.image, is_bg=args.bg, chroma=chroma)
        out_name = args.name or ("bg_top.png" if args.bg else "guide.png")
        if not out_name.lower().endswith(".png"):
            out_name += ".png"

        if args.sd:
            dst_dir = args.sd / "luma" / "plugins" / "benri_mgr" / "guide"
        elif args.azahar:
            dst_dir = resolve_azahar_sd() / "luma" / "plugins" / "benri_mgr" / "guide"
        else:
            dst_dir = DIST / "SDコピー用" / "luma" / "plugins" / "benri_mgr" / "guide"

        dst_dir.mkdir(parents=True, exist_ok=True)
        dst_file = dst_dir / out_name
        out_img.save(dst_file, format="PNG")
        print(f"変換・保存完了: {dst_file} ({out_img.size[0]}x{out_img.size[1]} RGBA PNG)")
        if not args.sd and not args.azahar:
            print("このフォルダの中身を 3DS SD カードのルートへコピーすると反映されます。")
            print("アプリ内の「管理ツール → 案内画像・上画面背景を変更」から切り替えることもできます。")
        return

    # bake モード: CIA / CCI / 3DSX 内蔵の lily.bin（とバナー）を差し替えてリビルド
    if args.bg:
        raise SystemExit("--bg は --target sd で使用してください（背景画像は SD の /luma/plugins/benri_mgr/guide/bg_top.png で適用されます）。")

    orig_bin = GUIDE_DIR / "lily.bin"
    orig_bak = GUIDE_DIR / "lily.bin.orig"
    if orig_bin.exists() and not orig_bak.exists():
        shutil.copyfile(orig_bin, orig_bak)

    base = prepare_image(args.image, is_bg=False, chroma=chroma)
    slots = [
        base,
        prepare_image(args.happy, is_bg=False, chroma=chroma) if args.happy else base,
        prepare_image(args.worried, is_bg=False, chroma=chroma) if args.worried else base,
        prepare_image(args.surprised, is_bg=False, chroma=chroma) if args.surprised else base,
    ]
    write_lily_bin(orig_bin, slots)
    custom_png = GUIDE_DIR / "custom_baked.png"
    slots[1].save(custom_png, format="PNG")
    print(f"内蔵スプライト更新完了: {orig_bin} ({orig_bin.stat().st_size // 1024} KB)")

    if not args.no_banner:
        subprocess.run([sys.executable, str(ASSETS / "make_assets.py"), "--image", str(custom_png)], check=True)
    if not args.no_build:
        subprocess.run([sys.executable, str(HERE / "build_cia.py"), "--no-pack"], check=True)


if __name__ == "__main__":
    main()
