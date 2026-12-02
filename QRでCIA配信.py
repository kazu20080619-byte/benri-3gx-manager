"""3DS FBI の QR コード読み取りで『べんり3GXマネージャー.cia』を直接インストールする配信ツール。

外部ライブラリ（qrcode 等）を追加インストールせず、Python 標準機能＋Pillow だけで
ISO/IEC 18004 準拠の QR コード画像を生成し、自宅 Wi-Fi（LAN）経由で CIA を配信します。

使い方:
  python マネージャー\\QRでCIA配信.py
      -> 出来上がり\\CIAダウンロードQR.png を作り、ポート 8333 で配信サーバーを起動します。
  python マネージャー\\QRでCIA配信.py --no-server
      -> QR コード画像（PNG）だけ作って終了します。
  python マネージャー\\QRでCIA配信.py --url https://example.com/benri_manager.cia --no-server
      -> GitHub Releases など外部 URL 用の QR コード画像を作ります。
  python マネージャー\\QRでCIA配信.py --ip 192.168.1.10 --port 8333
      -> PC の IP アドレスやポート番号を手動指定します。
"""
import argparse
import http.server
import os
import socket
import sys
import time
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
DEFAULT_CIA = ROOT / "出来上がり" / "べんり3GXマネージャー.cia"
DEFAULT_OUT = ROOT / "出来上がり" / "CIAダウンロードQR.png"
FONT_CANDIDATES = [
    ROOT / "共通" / "フォント" / "BIZUDGothic-Regular.ttf",
    Path(r"C:\Windows\Fonts\BIZ-UDGothicR.ttc"),
    Path(r"C:\Windows\Fonts\meiryo.ttc"),
    Path(r"C:\Windows\Fonts\msgothic.ttc"),
]
APP_VERSION = "1.5.2"


# ============================================================
# 純 Python ISO/IEC 18004 QR コード生成エンジン (Version 1..15, EC M / L)
# ============================================================

# Annex E Table E.1: アライメントパターン中心座標
_ALIGN_POS = {
    1: [],
    2: [6, 18],
    3: [6, 22],
    4: [6, 26],
    5: [6, 30],
    6: [6, 34],
    7: [6, 22, 38],
    8: [6, 24, 42],
    9: [6, 26, 46],
    10: [6, 28, 50],
    11: [6, 30, 54],
    12: [6, 32, 58],
    13: [6, 34, 62],
    14: [6, 26, 46, 66],
    15: [6, 26, 48, 70],
}

# ISO/IEC 18004 Table 9:
# ec_level -> version -> (ec_cw_per_block, g1_blocks, g1_data_cw, g2_blocks, g2_data_cw)
_RS_BLOCKS = {
    "M": {
        1:  (10, 1, 16, 0, 0),
        2:  (16, 1, 28, 0, 0),
        3:  (26, 1, 44, 0, 0),
        4:  (18, 2, 32, 0, 0),
        5:  (24, 2, 43, 0, 0),
        6:  (16, 4, 27, 0, 0),
        7:  (18, 4, 31, 0, 0),
        8:  (22, 2, 38, 2, 39),
        9:  (22, 3, 36, 2, 37),
        10: (26, 4, 43, 1, 44),
        11: (30, 1, 50, 4, 51),
        12: (22, 6, 36, 2, 37),
        13: (22, 8, 37, 1, 38),
        14: (24, 4, 40, 5, 41),
        15: (24, 5, 41, 5, 42),
    },
    "L": {
        1:  (7,  1, 19, 0, 0),
        2:  (10, 1, 34, 0, 0),
        3:  (15, 1, 55, 0, 0),
        4:  (20, 1, 80, 0, 0),
        5:  (26, 1, 108, 0, 0),
        6:  (18, 2, 68, 0, 0),
        7:  (20, 2, 78, 0, 0),
        8:  (24, 2, 97, 0, 0),
        9:  (30, 2, 116, 0, 0),
        10: (18, 2, 68, 2, 69),
        11: (20, 4, 81, 0, 0),
        12: (24, 2, 92, 2, 93),
        13: (26, 4, 107, 0, 0),
        14: (30, 3, 115, 1, 116),
        15: (22, 5, 87, 1, 88),
    },
}

_EC_FORMAT_BITS = {"L": 0b01, "M": 0b00, "Q": 0b11, "H": 0b10}

# GF(256) 演算テーブル (原始多項式 0x11D)
_GF_EXP = [0] * 512
_GF_LOG = [0] * 256
_x = 1
for _i in range(255):
    _GF_EXP[_i] = _x
    _GF_LOG[_x] = _i
    _x <<= 1
    if _x & 0x100:
        _x ^= 0x11D
for _i in range(255, 512):
    _GF_EXP[_i] = _GF_EXP[_i - 255]


def _gf_mul(a: int, b: int) -> int:
    if a == 0 or b == 0:
        return 0
    return _GF_EXP[_GF_LOG[a] + _GF_LOG[b]]


def _rs_generator(degree: int) -> list[int]:
    poly = [1]
    for i in range(degree):
        a = _GF_EXP[i]
        nxt = [0] * (len(poly) + 1)
        for j, c in enumerate(poly):
            nxt[j] ^= c
            nxt[j + 1] ^= _gf_mul(c, a)
        poly = nxt
    return poly


def _rs_remainder(data: list[int], ec_len: int) -> list[int]:
    gen = _rs_generator(ec_len)
    rem = list(data) + [0] * ec_len
    for i in range(len(data)):
        coef = rem[i]
        if coef != 0:
            for j in range(1, len(gen)):
                rem[i + j] ^= _gf_mul(gen[j], coef)
    return rem[len(data):]


def _bch_rem(val: int, poly: int, poly_deg: int) -> int:
    v = val << poly_deg
    top = 1 << poly_deg
    for shift in range(val.bit_length() - 1, -1, -1):
        if v & (top << shift):
            v ^= poly << shift
    return v


def _format_bits(ec_level: str, mask: int) -> int:
    data = (_EC_FORMAT_BITS[ec_level] << 3) | mask
    rem = _bch_rem(data, 0x537, 10)
    return ((data << 10) | rem) ^ 0x5412


def _version_bits(version: int) -> int:
    rem = _bch_rem(version, 0x1F25, 12)
    return (version << 12) | rem


def _mask_cond(mask: int, r: int, c: int) -> bool:
    if mask == 0:
        return (r + c) % 2 == 0
    if mask == 1:
        return r % 2 == 0
    if mask == 2:
        return c % 3 == 0
    if mask == 3:
        return (r + c) % 3 == 0
    if mask == 4:
        return ((r // 2) + (c // 3)) % 2 == 0
    if mask == 5:
        return ((r * c) % 2) + ((r * c) % 3) == 0
    if mask == 6:
        return (((r * c) % 2) + ((r * c) % 3)) % 2 == 0
    return (((r + c) % 2) + ((r * c) % 3)) % 2 == 0


def _choose_version(payload_len: int, ec_level: str = "M") -> tuple[int, str]:
    for lv in (ec_level, "L") if ec_level != "L" else ("L",):
        for ver in range(1, 16):
            _, g1b, g1d, g2b, g2d = _RS_BLOCKS[lv][ver]
            total_data_cw = g1b * g1d + g2b * g2d
            count_bits = 8 if ver <= 9 else 16
            # モード4bit + 文字数count_bits + データpayload_len*8
            need_bits = 4 + count_bits + payload_len * 8
            if need_bits <= total_data_cw * 8:
                return ver, lv
    raise ValueError(f"URL が長すぎて QR (Version 1..15) に収まりません ({payload_len} バイト)")


def _encode_codewords(payload: bytes, ver: int, ec_level: str) -> list[int]:
    ec_len, g1b, g1d, g2b, g2d = _RS_BLOCKS[ec_level][ver]
    total_data_cw = g1b * g1d + g2b * g2d
    total_data_bits = total_data_cw * 8
    count_bits = 8 if ver <= 9 else 16

    bits: list[int] = []
    def push_bits(val: int, width: int):
        for s in range(width - 1, -1, -1):
            bits.append((val >> s) & 1)

    push_bits(0b0100, 4)  # Byte mode
    push_bits(len(payload), count_bits)
    for b in payload:
        push_bits(b, 8)

    # 終端子 (最大 4 bit)
    term = min(4, total_data_bits - len(bits))
    bits.extend([0] * term)
    # バイト境界合わせ
    while len(bits) % 8 != 0:
        bits.append(0)

    data_cw = []
    for i in range(0, len(bits), 8):
        v = 0
        for j in range(8):
            v = (v << 1) | bits[i + j]
        data_cw.append(v)

    pad_cycle = (0xEC, 0x11)
    pi = 0
    while len(data_cw) < total_data_cw:
        data_cw.append(pad_cycle[pi & 1])
        pi += 1

    # ブロック分割とリードソロモン誤り訂正符号の付与
    data_blocks: list[list[int]] = []
    ec_blocks: list[list[int]] = []
    pos = 0
    for _ in range(g1b):
        blk = data_cw[pos:pos + g1d]
        pos += g1d
        data_blocks.append(blk)
        ec_blocks.append(_rs_remainder(blk, ec_len))
    for _ in range(g2b):
        blk = data_cw[pos:pos + g2d]
        pos += g2d
        data_blocks.append(blk)
        ec_blocks.append(_rs_remainder(blk, ec_len))

    # インターリーブ
    out: list[int] = []
    max_d = max(len(b) for b in data_blocks)
    for col in range(max_d):
        for blk in data_blocks:
            if col < len(blk):
                out.append(blk[col])
    for col in range(ec_len):
        for blk in ec_blocks:
            out.append(blk[col])
    return out


def _build_base_matrix(ver: int) -> tuple[list[list[int]], list[list[bool]]]:
    n = 17 + 4 * ver
    mat = [[0] * n for _ in range(n)]
    func = [[False] * n for _ in range(n)]

    def set_fn(r: int, c: int, val: int):
        if 0 <= r < n and 0 <= c < n:
            mat[r][c] = val
            func[r][c] = True

    # ファインダパターン + セパレータ
    for tr, tc in ((0, 0), (0, n - 7), (n - 7, 0)):
        for dr in range(-1, 8):
            for dc in range(-1, 8):
                r, c = tr + dr, tc + dc
                if not (0 <= r < n and 0 <= c < n):
                    continue
                if 0 <= dr <= 6 and 0 <= dc <= 6:
                    ring = max(abs(dr - 3), abs(dc - 3))
                    val = 1 if ring in (0, 1, 3) else 0
                else:
                    val = 0
                set_fn(r, c, val)

    # タイミングパターン
    for i in range(8, n - 8):
        v = 1 if (i % 2 == 0) else 0
        set_fn(6, i, v)
        set_fn(i, 6, v)

    # アライメントパターン（3隅のファインダ領域と重なるものだけ除外）
    centers = _ALIGN_POS[ver]
    for ri, cr in enumerate(centers):
        for ci, cc in enumerate(centers):
            if (ri == 0 and ci == 0) or (ri == 0 and ci == len(centers) - 1) or (ri == len(centers) - 1 and ci == 0):
                continue
            for dr in range(-2, 3):
                for dc in range(-2, 3):
                    ring = max(abs(dr), abs(dc))
                    set_fn(cr + dr, cc + dc, 1 if ring in (0, 2) else 0)

    # フォーマット情報領域を予約 + ダークモジュール
    for i in range(9):
        if i != 6:
            set_fn(8, i, 0)
            set_fn(i, 8, 0)
    for i in range(8):
        set_fn(8, n - 1 - i, 0)
        set_fn(n - 1 - i, 8, 0)
    set_fn(n - 8, 8, 1)  # Dark module (4*ver + 9, 8)

    # バージョン情報領域 (ver >= 7)
    if ver >= 7:
        vbits = _version_bits(ver)
        for i in range(18):
            bit = (vbits >> i) & 1
            a = n - 11 + (i % 3)
            b = i // 3
            set_fn(a, b, bit)
            set_fn(b, a, bit)

    return mat, func


def _place_format(mat: list[list[int]], ec_level: str, mask: int):
    n = len(mat)
    fb = _format_bits(ec_level, mask)
    # MSB=bit14 .. LSB=bit0
    bits = [(fb >> (14 - i)) & 1 for i in range(15)]

    # Copy 1: 左上ファインダ周囲
    coords1 = [
        (8, 0), (8, 1), (8, 2), (8, 3), (8, 4), (8, 5), (8, 7), (8, 8),
        (7, 8), (5, 8), (4, 8), (3, 8), (2, 8), (1, 8), (0, 8),
    ]
    for (r, c), b in zip(coords1, bits):
        mat[r][c] = b

    # Copy 2: 左下縦 (bit14..8) + 右上横 (bit7..0)
    for i in range(7):
        mat[n - 1 - i][8] = bits[i]
    for i in range(8):
        mat[8][n - 8 + i] = bits[7 + i]


def _penalty(mat: list[list[int]]) -> int:
    n = len(mat)
    score = 0

    # N1: 同色 5 連続以上
    for r in range(n):
        run = 1
        for c in range(1, n):
            if mat[r][c] == mat[r][c - 1]:
                run += 1
            else:
                if run >= 5:
                    score += 3 + (run - 5)
                run = 1
        if run >= 5:
            score += 3 + (run - 5)
    for c in range(n):
        run = 1
        for r in range(1, n):
            if mat[r][c] == mat[r - 1][c]:
                run += 1
            else:
                if run >= 5:
                    score += 3 + (run - 5)
                run = 1
        if run >= 5:
            score += 3 + (run - 5)

    # N2: 2x2 同色ブロック
    for r in range(n - 1):
        for c in range(n - 1):
            v = mat[r][c]
            if v == mat[r][c + 1] == mat[r + 1][c] == mat[r + 1][c + 1]:
                score += 3

    # N3: ファインダ類似パターン 1:1:3:1:1 + 4白
    pat1 = [1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0]
    pat2 = [0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1]
    for r in range(n):
        row = mat[r]
        for c in range(n - 10):
            seg = row[c:c + 11]
            if seg == pat1 or seg == pat2:
                score += 40
    for c in range(n):
        col = [mat[r][c] for r in range(n)]
        for r in range(n - 10):
            seg = col[r:r + 11]
            if seg == pat1 or seg == pat2:
                score += 40

    # N4: 黒比率の偏り
    dark = sum(sum(row) for row in mat)
    pct = (dark * 100) // (n * n)
    diff = abs(pct - 50)
    score += (diff // 5) * 10
    return score


def make_qr_matrix(text: str, ec_level: str = "M") -> tuple[list[list[int]], int, str, int]:
    """テキストを QR コード行列 (0/1) に変換する。戻り値: (matrix, version, ec_level, mask)"""
    payload = text.encode("utf-8")
    ver, lv = _choose_version(len(payload), ec_level)
    codewords = _encode_codewords(payload, ver, lv)

    base_mat, func = _build_base_matrix(ver)
    n = len(base_mat)

    # ビット列へ展開して右下からジグザグ配置
    bits = [(cw >> s) & 1 for cw in codewords for s in range(7, -1, -1)]
    bi = 0
    col = n - 1
    up = True
    while col > 0:
        if col == 6:
            col -= 1
        rows = range(n - 1, -1, -1) if up else range(n)
        for r in rows:
            for dc in (0, -1):
                c = col + dc
                if not func[r][c]:
                    base_mat[r][c] = bits[bi] if bi < len(bits) else 0
                    bi += 1
        col -= 2
        up = not up

    best_mat = None
    best_mask = 0
    best_score = 10**9
    for mask in range(8):
        cand = [row[:] for row in base_mat]
        for r in range(n):
            for c in range(n):
                if not func[r][c] and _mask_cond(mask, r, c):
                    cand[r][c] ^= 1
        _place_format(cand, lv, mask)
        sc = _penalty(cand)
        if sc < best_score:
            best_score = sc
            best_mask = mask
            best_mat = cand

    return best_mat, ver, lv, best_mask


# ============================================================
# 画像出力・コンソール表示・IP検出・HTTP配信サーバー
# ============================================================

def _load_font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for fp in FONT_CANDIDATES:
        if fp.exists():
            try:
                return ImageFont.truetype(str(fp), size)
            except Exception:
                pass
    return ImageFont.load_default()


def save_qr_png(url: str, out_path: Path, title: str, subtitle: str,
                ec_level: str = "M") -> tuple[int, str, int]:
    mat, ver, lv, mask = make_qr_matrix(url, ec_level)
    n = len(mat)
    quiet = 4
    # 3DS カメラで読みやすいように QR 本体幅が ~360-440px になるよう整数倍率を選ぶ
    scale = max(6, min(12, 420 // (n + quiet * 2)))
    qr_px = (n + quiet * 2) * scale

    pad_x = 28
    pad_top = 24
    caption_h = 112
    img_w = max(qr_px + pad_x * 2, 480)
    img_h = pad_top + qr_px + caption_h

    img = Image.new("RGB", (img_w, img_h), (255, 255, 255))
    draw = ImageDraw.Draw(img)

    # QR 本体（白クワイエットゾーン確保）
    ox = (img_w - qr_px) // 2
    oy = pad_top
    for r in range(n):
        for c in range(n):
            if mat[r][c]:
                x0 = ox + (c + quiet) * scale
                y0 = oy + (r + quiet) * scale
                draw.rectangle([x0, y0, x0 + scale - 1, y0 + scale - 1], fill=(0, 0, 0))

    # 薄い仕切り線
    sep_y = oy + qr_px + 8
    draw.line([(pad_x, sep_y), (img_w - pad_x, sep_y)], fill=(220, 224, 232), width=1)

    # 日本語キャプション
    f_title = _load_font(18)
    f_url = _load_font(14)
    f_sub = _load_font(14)

    def draw_centered(y: int, text: str, font, color):
        bbox = draw.textbbox((0, 0), text, font=font)
        tw = bbox[2] - bbox[0]
        draw.text(((img_w - tw) // 2, y), text, font=font, fill=color)

    draw_centered(sep_y + 12, title, f_title, (24, 30, 42))
    url_disp = url if len(url) <= 58 else (url[:55] + "...")
    draw_centered(sep_y + 42, url_disp, f_url, (45, 92, 168))
    draw_centered(sep_y + 68, subtitle, f_sub, (82, 90, 106))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(str(out_path), "PNG")
    return ver, lv, mask


def render_qr_terminal(mat: list[list[int]]) -> str:
    """端末画面に Unicode 半ブロックで QR コードを表示する（白背景＋黒ドット）。"""
    n = len(mat)
    q = 2
    grid = [[0] * (n + q * 2) for _ in range(n + q * 2)]
    for r in range(n):
        for c in range(n):
            grid[r + q][c + q] = mat[r][c]
    lines = []
    h = len(grid)
    w = len(grid[0])
    # 端末は黒背景が多いため、白=█ / 黒=空白 になるよう反転せず「白地を光らせる」描画
    for r in range(0, h, 2):
        row_chars = []
        for c in range(w):
            top = grid[r][c]
            bot = grid[r + 1][c] if r + 1 < h else 0
            # top/bot は 1=黒モジュール, 0=白余白。端末は黒背景想定で白を塗りつぶす
            if top == 0 and bot == 0:
                row_chars.append("█")
            elif top == 0 and bot == 1:
                row_chars.append("▀")
            elif top == 1 and bot == 0:
                row_chars.append("▄")
            else:
                row_chars.append(" ")
        lines.append("".join(row_chars))
    return "\n".join(lines)


def detect_lan_ips() -> list[str]:
    ips: list[str] = []
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        if ip and not ip.startswith("127.") and not ip.startswith("169.254."):
            ips.append(ip)
    except Exception:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if (ip and not ip.startswith("127.")
                    and not ip.startswith("169.254.") and ip not in ips):
                ips.append(ip)
    except Exception:
        pass
    # 192.168.x.x / 10.x.x.x を先頭に寄せる
    def rank(ip: str) -> int:
        if ip.startswith("192.168."):
            return 0
        if ip.startswith("10."):
            return 1
        if ip.startswith("172."):
            return 2
        return 3
    if len(ips) > 1:
        primary = ips[0]
        rest = sorted(ips[1:], key=rank)
        ips = [primary] + rest
    return ips


def make_cia_handler(cia_path: Path):
    cia_size = cia_path.stat().st_size

    class CiaRequestHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):
            ts = time.strftime("%H:%M:%S")
            print(f"[{ts}] {self.client_address[0]} - {fmt % args}", flush=True)

        def _is_cia_route(self) -> bool:
            path = self.path.split("?", 1)[0]
            return path in ("/benri_manager.cia", "/app.cia", "/")

        def do_HEAD(self):
            if not self._is_cia_route():
                self.send_error(404, "Not Found")
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", 'attachment; filename="benri_manager.cia"')
            self.send_header("Content-Length", str(cia_size))
            self.send_header("Connection", "close")
            self.end_headers()

        def do_GET(self):
            if not self._is_cia_route():
                self.send_error(404, "Not Found")
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", 'attachment; filename="benri_manager.cia"')
            self.send_header("Content-Length", str(cia_size))
            self.send_header("Connection", "close")
            self.end_headers()

            sent = 0
            last_pct = -10
            t0 = time.monotonic()
            print(f"  -> 3DS へ送信開始: {cia_path.name} ({cia_size / 1048576:.2f} MB)", flush=True)
            try:
                with open(cia_path, "rb") as f:
                    while True:
                        chunk = f.read(65536)
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        sent += len(chunk)
                        pct = int(sent * 100 // cia_size)
                        if pct >= last_pct + 20 or sent == cia_size:
                            last_pct = pct
                            dt = max(0.01, time.monotonic() - t0)
                            kb_s = (sent / 1024.0) / dt
                            print(f"     送信中... {pct:3d}% ({sent / 1048576:.2f} MB, {kb_s:.0f} KB/s)", flush=True)
                print("  -> 送信完了！3DS 側のインストール完了を待ってください。", flush=True)
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                print(f"  -> 接続が途中で終了しました ({sent / 1048576:.2f} MB 送信済み)", flush=True)

    return CiaRequestHandler


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

    ap = argparse.ArgumentParser(description="3DS FBI 用 CIA ダウンロード QR コード生成＆自宅Wi-Fi配信")
    ap.add_argument("--cia", default=str(DEFAULT_CIA), help="配信する CIA ファイルのパス")
    ap.add_argument("--out", default=str(DEFAULT_OUT), help="QR コード PNG の保存先")
    ap.add_argument("--port", type=int, default=8333, help="待ち受けポート（既定: 8333）")
    ap.add_argument("--ip", default="", help="PC の LAN IP アドレスを手動指定（例: 192.168.1.10）")
    ap.add_argument("--url", default="", help="任意の直リンク URL を QR 化（外部サーバー用）")
    ap.add_argument("--no-server", action="store_true", help="QR 画像だけ生成してサーバーは起動しない")
    ap.add_argument("--no-ascii", action="store_true", help="端末への QR プレビュー表示を省略")
    args = ap.parse_args()

    cia_path = Path(args.cia)
    out_path = Path(args.out)

    if args.url:
        url = args.url.strip()
        subtitle = "3DS の FBI → Remote Install → Scan QR Code で読取"
        other_ips = []
    else:
        if not cia_path.exists():
            print(f"[エラー] CIA ファイルが見つかりません: {cia_path}", file=sys.stderr)
            print("先に python マネージャー\\build_cia.py で CIA を作成してください。", file=sys.stderr)
            sys.exit(1)
        if args.ip.strip():
            ip = args.ip.strip()
            other_ips = []
        else:
            ips = detect_lan_ips()
            if not ips:
                print("[警告] LAN の IP アドレスを自動検出できませんでした。--ip で指定してください。", file=sys.stderr)
                ip = "192.168.1.10"
                other_ips = []
            else:
                ip = ips[0]
                other_ips = ips[1:]
        url = f"http://{ip}:{args.port}/benri_manager.cia"
        subtitle = "PC で『QRでCIA配信.py』を起動中 → FBI の QR 読取で導入"

    size_mb = (cia_path.stat().st_size / 1048576.0) if cia_path.exists() else 0.0
    title = f"べんり3GXマネージャー v{APP_VERSION} ({size_mb:.1f} MB)" if size_mb > 0 else f"べんり3GXマネージャー v{APP_VERSION}"

    ver, lv, mask = save_qr_png(url, out_path, title, subtitle, ec_level="M")
    mat, _, _, _ = make_qr_matrix(url, ec_level="M")

    print("=== CIA ダウンロード用 QR コード生成完了 ===")
    print(f"QR 画像 : {out_path}")
    print(f"配信 URL: {url}")
    print(f"QR 仕様 : Version {ver} ({17 + 4 * ver}x{17 + 4 * ver}), 誤り訂正 {lv}, マスク {mask}")
    if not args.url and not args.ip and other_ips:
        print("他のネットワーク候補 IP: " + ", ".join(other_ips))
        print("※ 3DS と同じ Wi-Fi の IP が違う場合は --ip <IP> を指定してください。")

    if not args.no_ascii:
        print()
        print(render_qr_terminal(mat))
        print()

    if args.no_server or args.url:
        if args.url and not args.no_server:
            print("※ --url 指定時は外部 URL のためローカルサーバーを起動しません。")
        return

    handler_cls = make_cia_handler(cia_path)
    httpd = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), handler_cls)
    print("=== 自宅 Wi-Fi CIA 配信サーバー起動中 ===")
    print("1. 3DS とこの PC を同じ Wi-Fi につないでください。")
    print(f"2. PC で {out_path.name} を開くか、上の QR コードを表示したままにします。")
    print("3. 3DS で FBI -> Remote Install -> Scan QR Code を開き、QR を読み取ってください。")
    print("※ Windows ファイアウォールの確認が出たら『プライベートネットワーク』を許可してください。")
    print("終了するには Ctrl+C を押してください。", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\n配信サーバーを停止しました。")
    finally:
        httpd.server_close()


if __name__ == "__main__":
    main()
