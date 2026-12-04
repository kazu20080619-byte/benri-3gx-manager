"""べんり3GX マネージャー（CIA / 3DSX / リリースパック）の実物バイナリ構造・整合性自動検証ツール"""
import hashlib
import json
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
COMMON = ROOT / "共通"
DIST = ROOT / "出来上がり"
BUILD = HERE / "build"


def align64(x: int) -> int:
    return (x + 63) & ~63


def sha256_file(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        while True:
            b = f.read(65536)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def verify_cia(cia_path: Path):
    assert cia_path.exists(), f"CIA が見つかりません: {cia_path}"
    data = cia_path.read_bytes()
    assert len(data) > 0x4000, f"CIA サイズが小さすぎます: {len(data)}"

    # CIA ヘッダ (0x20 バイト)
    hdr_sz, typ, ver, cert_sz, tik_sz, tmd_sz, meta_sz, content_sz = struct.unpack_from("<IHHIIIIQ", data, 0)
    assert hdr_sz == 0x2020, f"CIA ヘッダ長が想定外: 0x{hdr_sz:X}"
    assert cert_sz > 0 and tik_sz > 0 and tmd_sz > 0 and content_sz > 0, "CIA セクション長が 0 です"

    off_cert = align64(hdr_sz)
    off_tik = off_cert + align64(cert_sz)
    off_tmd = off_tik + align64(tik_sz)
    off_content = off_tmd + align64(tmd_sz)
    assert off_content + content_sz <= len(data), "CIA コンテンツがファイル長を超えています"

    # TMD の Title ID を検証 (TMD sig_type=0x010004 -> RSA2048 sig 0x100 + pad 0x3C = 0x140, title_id は +0x4C)
    sig_type = struct.unpack_from(">I", data, off_tmd)[0]
    sig_hdr_len = {0x010003: 0x240, 0x010004: 0x140, 0x010005: 0x80}.get(sig_type)
    assert sig_hdr_len is not None, f"不明な TMD 署名形式: 0x{sig_type:X}"
    tmd_tid = struct.unpack_from(">Q", data, off_tmd + sig_hdr_len + 0x4C)[0]
    assert tmd_tid == 0x000400000F8B3000, f"TMD Title ID 不一致: {tmd_tid:016X}"

    # NCCH ヘッダ検証
    ncch = off_content
    magic = data[ncch + 0x100 : ncch + 0x104]
    assert magic == b"NCCH", f"NCCH マジック不一致: {magic!r}"
    prog_id = struct.unpack_from("<Q", data, ncch + 0x118)[0]
    assert prog_id == 0x000400000F8B3000, f"NCCH ProgramID 不一致: {prog_id:016X}"
    prod_code = data[ncch + 0x150 : ncch + 0x160].split(b"\x00", 1)[0].decode("ascii", "replace")
    assert prod_code == "CTR-P-BN3M", f"ProductCode 不一致: {prod_code}"

    exhdr_sz = struct.unpack_from("<I", data, ncch + 0x180)[0]
    exefs_off_u, exefs_sz_u = struct.unpack_from("<II", data, ncch + 0x1A0)
    romfs_off_u, romfs_sz_u = struct.unpack_from("<II", data, ncch + 0x1B0)
    assert exhdr_sz == 0x400, f"ExHeader サイズ不正: 0x{exhdr_sz:X}"
    assert exefs_sz_u > 0 and romfs_sz_u > 0, "ExeFS または RomFS が空です"

    # ExHeader 内の ServiceAccessControl (ExHeader 先頭 + 0x250..0x350 付近) に必須サービスが入っているか検証
    exhdr = data[ncch + 0x200 : ncch + 0x200 + 0x800]
    for svc in (b"am:net", b"soc:U", b"ps:ps", b"fs:USER", b"APT:U", b"gsp::Gpu", b"hid:USER", b"ac:u"):
        assert svc in exhdr, f"ExHeader に必須サービス権限がありません: {svc.decode()}"

    # ExeFS ヘッダ検証 (.code / banner / icon)
    exefs_off = ncch + exefs_off_u * 0x200
    names = {}
    for i in range(10):
        ent = data[exefs_off + i * 16 : exefs_off + (i + 1) * 16]
        nm = ent[0:8].split(b"\x00", 1)[0].decode("ascii", "replace")
        f_off, f_sz = struct.unpack_from("<II", ent, 8)
        if nm:
            names[nm] = (exefs_off + 0x200 + f_off, f_sz)
    for req in (".code", "banner", "icon"):
        assert req in names and names[req][1] > 0, f"ExeFS に {req} がありません"

    # icon (SMDH) に日本語タイトルが UTF-16LE で正しく入っているか検証
    icon_off, icon_sz = names["icon"]
    icon_data = data[icon_off : icon_off + icon_sz]
    assert icon_data[0:4] == b"SMDH", "ExeFS icon が SMDH ではありません"
    short_title = icon_data[0x08 : 0x88].decode("utf-16-le").rstrip("\x00")
    long_title = icon_data[0x88 : 0x188].decode("utf-16-le").rstrip("\x00")
    assert short_title == "べんり3GX 管理", f"SMDH 短縮名不一致: {short_title!r}"
    assert "タイトル最適化" in long_title, f"SMDH 詳細名不一致: {long_title!r}"

    # banner (CBMD) 検証
    bnr_off, bnr_sz = names["banner"]
    assert data[bnr_off : bnr_off + 4] == b"CBMD", "ExeFS banner が CBMD ではありません"

    # RomFS (IVFC) 検証
    romfs_off = ncch + romfs_off_u * 0x200
    assert data[romfs_off : romfs_off + 4] == b"IVFC", "RomFS 先頭が IVFC ではありません"

    print(f"[OK] CIA 構造検証合格: {cia_path.name} ({len(data)/(1024*1024):.2f} MB, TID={tmd_tid:016X}, Code={prod_code}, Title={short_title})")


def verify_3dsx(path_3dsx: Path):
    assert path_3dsx.exists(), f"3DSX が見つかりません: {path_3dsx}"
    data = path_3dsx.read_bytes()
    assert data[0:4] == b"3DSX", "3DSX マジック不一致"
    hdr_sz = struct.unpack_from("<H", data, 4)[0]
    assert hdr_sz >= 44, f"3DSX 拡張ヘッダ（SMDH/RomFS）がありません: hdr_sz={hdr_sz}"
    smdh_off, smdh_sz, romfs_off = struct.unpack_from("<III", data, 32)
    assert smdh_sz > 0 and data[smdh_off : smdh_off + 4] == b"SMDH", "3DSX に有効な SMDH がありません"
    assert romfs_off > 0 and romfs_off < len(data), "3DSX に RomFS がありません"
    print(f"[OK] 3DSX 構造検証合格: {path_3dsx.name} ({len(data)/(1024*1024):.2f} MB)")


def verify_pack(pack_dir: Path, expect_full: bool):
    mf = pack_dir / "manifest.txt"
    assert mf.exists(), f"manifest.txt が見つかりません: {mf}"
    games = json.loads((COMMON / "games.json").read_text(encoding="utf-8"))
    valid_tids = set()
    for m in games["汎用全部"]["members"]:
        valid_tids.update(games[m]["titles"])
    valid_tids.add("000400000F8B3000")

    protected_prefixes = (
        "savebackup", "asobi_", "found_", "memo_", "log.txt", "search", "kaiseki",
        "clear_backup_", "dev_", "shinuchi_dev.", "shinuchi_crash.", "chaos_", "theme.txt", "start_", "ban.txt", "waku_",
    )

    count = 0
    ded_count = 0
    has_default = False
    has_analyzer = False
    for line in mf.read_text(encoding="utf-8").splitlines():
        if not line.startswith("file\t"):
            continue
        _, kind, target, sd_path, rel_path, sz_s, sha_s, label = line.split("\t")
        count += 1
        if target != "*":
            assert target in valid_tids, f"games.json 外の不正タイトルID: {target}"
        if sd_path.startswith("/luma/plugins/benri/"):
            rel_benri = sd_path[len("/luma/plugins/benri/"):]
            for pp in protected_prefixes:
                assert not rel_benri.startswith(pp), f"ユーザー保護パスがパックに混入: {sd_path}"
        fp = pack_dir / rel_path
        assert fp.exists(), f"実体ファイル欠損: {fp}"
        assert fp.stat().st_size == int(sz_s), f"サイズ不一致: {rel_path}"
        assert sha256_file(fp) == sha_s, f"SHA-256 不一致: {rel_path}"
        if kind == "default":
            has_default = True
        elif kind == "analyzer":
            has_analyzer = True
        elif kind == "title3gx":
            ded_count += 1

    assert has_default, "default.3gx がパックにありません"
    assert has_analyzer, "解析特化.3gx (analyzer) がパックにありません"
    if expect_full:
        assert ded_count >= 12, f"全部入りなのに専用版が不足: {ded_count}"
    print(f"[OK] パック検証合格: {pack_dir} ({count} 項目・専用3GX {ded_count} 項目・解析特化同梱・全件 SHA-256 一致)")


def verify_3gx_header_detection():
    """file_import.cpp と同一オフセット (0x80/0x84) で実物 3GX から Title ID を正確に特定できるか検証"""
    cases = [
        ("真打.3gx", [0x0004000000155100]),
        ("月兎組.3gx", [0x000400000016C600, 0x000400000016C700, 0x00040000001CEB00, 0x00040000001CEF00]),
        ("汎用全部.3gx", []),
        ("解析特化.3gx", []),
    ]
    for fn, expected in cases:
        p = DIST / fn
        assert p.exists(), f"検証用3GX欠損: {p}"
        hdr = p.read_bytes()[:4096]
        assert hdr[:4] == b"3GX$", f"3GXマジック不一致: {fn}"
        if fn == "解析特化.3gx":
            assert b"benri analyzer plugin" in hdr, "解析特化.3gx 識別子欠落"
            assert p.stat().st_size < 1500 * 1024, f"解析特化.3gx が重すぎます: {p.stat().st_size}"
        t_count, t_off = struct.unpack_from("<II", hdr, 0x80)
        got = []
        if t_count > 0:
            for i in range(t_count):
                low = struct.unpack_from("<I", hdr, t_off + i * 4)[0]
                got.append(0x0004000000000000 | low)
        assert got == expected, f"3GXターゲット特定不一致 ({fn}): got={got} expected={expected}"
    print("[OK] 3GX バイナリヘッダ Title ID 自動特定検証合格 (真打・月兎組・汎用全部・解析特化)")


def verify_cci(cci_path: Path):
    assert cci_path.exists(), f"CCI が見つかりません: {cci_path}"
    data = cci_path.read_bytes()
    assert len(data) > 0x4000, f"CCI サイズが小さすぎます: {len(data)}"
    assert data[0x100 : 0x104] == b"NCSD", f"NCSD マジック不一致: {data[0x100:0x104]!r}"
    media_id = struct.unpack_from("<Q", data, 0x108)[0]
    assert media_id == 0x000400000F8B3000, f"NCSD Media ID 不一致: {media_id:016X}"
    assert data[0x4100 : 0x4104] == b"NCCH", "CCI 先頭パーティションが NCCH ではありません"
    print(f"[OK] CCI (Azahar直接読込用) 構造検証合格: {cci_path.name} ({len(data)/(1024*1024):.2f} MB, ID={media_id:016X})")


def verify_lily_bin(path: Path):
    assert path.exists(), f"lily.bin が見つかりません: {path}"
    b = path.read_bytes()
    magic, w, h, cnt, _ = struct.unpack_from("<4sHHHH", b, 0)
    assert magic == b"LILY" and w == 116 and h == 192 and cnt == 4, f"lily.bin ヘッダ不正: {magic} {w}x{h} x{cnt}"
    assert len(b) == 12 + w * h * 4 * cnt, "lily.bin サイズ不一致"
    print(f"[OK] 案内役リリィスプライト検証合格: {path.name} ({len(b)//1024} KB, {cnt}表情 {w}x{h})")


def verify_font_bcfnt(path: Path):
    assert path.exists(), f"font.bcfnt が見つかりません: {path}"
    b = path.read_bytes()
    assert b[:4] == b"CFNT", "font.bcfnt マジック不一致"
    hdr = struct.unpack_from("<H", b, 6)[0]
    cmap = struct.unpack_from("<I", b, hdr + 24)[0]
    cps = set()
    cur = cmap
    while cur:
        c0, c1, m, _, nxt = struct.unpack_from("<HHHHI", b, cur)
        body = cur + 12
        if m == 0:
            cps.update(range(c0, c1 + 1))
        elif m == 1:
            for i in range(c1 - c0 + 1):
                if struct.unpack_from("<H", b, body + i * 2)[0] != 0xFFFF:
                    cps.add(c0 + i)
        elif m == 2:
            for i in range(struct.unpack_from("<H", b, body)[0]):
                cp, idx = struct.unpack_from("<HH", b, body + 2 + i * 4)
                if idx != 0xFFFF:
                    cps.add(cp)
        cur = nxt
    must = list(range(0x20, 0x7F)) + [0x2015, 0x2122, 0x00AE, 0x00E9, 0x2212, 0x3000, 0x301C, 0xFF5E]
    missing = [hex(c) for c in must if c not in cps]
    assert not missing, f"font.bcfnt に必須文字が欠落しています: {missing}"
    print(f"[OK] 日本語フォント文字化け検証合格: {path.name} ({len(cps)}文字収録・ASCII/ハイフン/全角空白/記号欠落なし)")


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    verify_cia(DIST / "べんり3GXマネージャー.cia")
    verify_cci(DIST / "べんり3GXマネージャー.cci")
    verify_3dsx(DIST / "べんり3GXマネージャー.3dsx")
    verify_lily_bin(BUILD / "romfs" / "guide" / "lily.bin")
    verify_font_bcfnt(BUILD / "romfs" / "font.bcfnt")
    verify_3gx_header_detection()
    verify_pack(BUILD / "romfs" / "pack", expect_full=True)
    rp = DIST / "release_pack"
    if (rp / "manifest.txt").exists():
        verify_pack(rp, expect_full=True)
    print("=== 全項目検証合格 ===")


if __name__ == "__main__":
    main()
