"""べんり3GX マネージャー（3DS 用 CIA / 3DSX）をビルドする。

使い方:
  python マネージャー/build_cia.py             # 全部入り CIA + 3DSX をビルド（既定・約21MB）
  python マネージャー/build_cia.py --lite      # 軽量版 CIA + 3DSX（統合版＋共通データのみ・約6MB）
  python マネージャー/build_cia.py --clean     # 中間ファイルを掃除してからビルド
  python マネージャー/build_cia.py --no-pack   # 既存の RomFS パックを再利用して高速ビルド
"""
import argparse
import concurrent.futures
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
COMMON = ROOT / "共通"
DIST = ROOT / "出来上がり"
SRC_DIR = HERE / "src"
ASSETS = HERE / "assets"
BUILD = HERE / "build"

DKP = Path(os.environ.get("BENRI_DEVKITPRO", Path(os.environ.get("USERPROFILE", str(Path.home()))) / "devkitPro" / "opt" / "devkitpro"))
BIN = DKP / "devkitARM" / "bin"
TOOLS = DKP / "tools" / "bin"
PORTLIBS = DKP / "portlibs" / "3ds"

ARCH = ["-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft"]
CXXFLAGS = ARCH + [
    "-Os", "-ffunction-sections", "-fdata-sections", "-fno-strict-aliasing",
    "-D__3DS__", "-std=gnu++20", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-I", str(DKP / "libctru" / "include"),
    "-I", str(PORTLIBS / "include"),
    "-I", str(SRC_DIR),
    "-I", str(BUILD),
]
LDFLAGS = ARCH + ["-specs=3dsx.specs", "-g", "-Wl,--gc-sections"]
LIBS = [
    "-L", str(PORTLIBS / "lib"),
    "-L", str(DKP / "libctru" / "lib"),
    "-lmbedtls", "-lmbedx509", "-lmbedcrypto", "-lctru", "-lm",
]

# 実物の更新データ code.bin で確認済みの期待更新版数（0 = 未固定・版数表示のみ）
KNOWN_PATCH_VERSIONS = {
    "0004000000155100": 3136,  # 真打 Ver.3.4.0
    "000400000012F900": 8272,  # 元祖 更新 v8272
    "000400000012F800": 8272,  # 本家 更新 v8272
}

APP_VERSION = "1.6.2"
APP_UNIQUE_ID = "0xF8B30"
APP_PRODUCT_CODE = "CTR-P-BN3M"


def run(cmd, cwd=None):
    r = subprocess.run([str(c) for c in cmd], cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        sys.stdout.write(r.stdout + r.stderr)
        raise SystemExit(f"失敗しました: {Path(str(cmd[0])).name}")
    return r


def cstr(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def generate_games_header(out_hpp: Path, pack_version: str, is_full: bool):
    games = json.loads((COMMON / "games.json").read_text(encoding="utf-8"))
    members = games["汎用全部"]["members"]
    rows = []
    for m in members:
        mi = games[m]
        acc = mi.get("accent", [90, 170, 255])
        first_tid = mi["titles"][0]
        rel_3gx = f"files/titles/{first_tid}.3gx"
        for tid in mi["titles"]:
            exp_ver = KNOWN_PATCH_VERSIONS.get(tid, 0)
            rows.append(
                f"    {{0x{tid}ULL, {cstr(tid)}, {cstr(mi['name'])}, {cstr(m)}, {cstr(rel_3gx)}, "
                f"{{{acc[0]}, {acc[1]}, {acc[2]}}}, {exp_ver}u}},"
            )
    # amiibo+ は とび森の別ID として認識枠だけ保持（専用3GXは未作成）
    rows.append(
        '    {0x0004000000198D00ULL, "0004000000198D00", "とびだせ どうぶつの森 amiibo+", "GARDEN", "", {90, 170, 80}, 0u},'
    )

    # 汎用\src\embedded_db.hpp から内蔵 AR 対応タイトル ID 一覧（ソート済み）を抽出
    ar_tids = []
    emb_path = ROOT / "汎用" / "src" / "embedded_db.hpp"
    if emb_path.exists():
        emb_txt = emb_path.read_text(encoding="utf-8", errors="replace")
        ar_tids = sorted({int(m, 16) for m in re.findall(r"\{0x([0-9A-Fa-f]{16})ULL,", emb_txt)})
    ar_rows = []
    for i in range(0, len(ar_tids), 4):
        chunk = ", ".join(f"0x{t:016X}ULL" for t in ar_tids[i : i + 4])
        ar_rows.append(f"    {chunk},")

    text = "\n".join([
        "#pragma once",
        "#include <3ds/types.h>",
        "// build_cia.py が 共通/games.json と 汎用/src/embedded_db.hpp から自動生成（手編集しない）",
        f'#define BENRI_MGR_VERSION "{APP_VERSION}"',
        f'#define BENRI_MGR_PACK_VERSION "{pack_version}"',
        f"#define BENRI_MGR_IS_FULL_PACK {1 if is_full else 0}",
        f"#define BENRI_MGR_SELF_TID 0x000400000F8B3000ULL",
        "struct KnownGame {",
        "    u64 tid;",
        "    const char *tidStr;",
        "    const char *name;",
        "    const char *folderKey;",
        "    const char *dedicatedRelPath;",
        "    u8 accent[3];",
        "    u16 expectedPatchVer;",
        "};",
        "static const KnownGame kKnownGames[] = {",
        *rows,
        "};",
        f"static constexpr int kKnownGameCount = {len(rows)};",
        "static const u64 kEmbeddedArTids[] = {",
        *(ar_rows if ar_rows else ["    0ULL,"]),
        "};",
        f"static constexpr int kEmbeddedArTidCount = {len(ar_tids)};",
        "",
    ])
    if not out_hpp.exists() or out_hpp.read_text(encoding="utf-8") != text:
        out_hpp.write_text(text, encoding="utf-8")


def patch_smdh_titles(smdh_path: Path, short_title: str, long_title: str, publisher: str):
    """SMDH の全 16 言語スロットへ UTF-16LE で日本語タイトルを確実に書き込む（Windows コマンドラインの文字化け防止）"""
    data = bytearray(smdh_path.read_bytes())
    if len(data) < 0x2040 or data[0:4] != b"SMDH":
        raise SystemExit(f"SMDH の形式が不正です: {smdh_path}")

    def enc(s: str, max_bytes: int) -> bytes:
        b = s.encode("utf-16-le")[: max_bytes - 2]
        return b + b"\x00" * (max_bytes - len(b))

    entry = enc(short_title, 0x80) + enc(long_title, 0x100) + enc(publisher, 0x80)
    for lang in range(16):
        off = 0x08 + lang * 0x200
        data[off : off + 0x200] = entry
    smdh_path.write_bytes(bytes(data))


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    ap = argparse.ArgumentParser(description="べんり3GX マネージャー（CIA / 3DSX）ビルドツール")
    ap.add_argument("--lite", action="store_true", help="専用12本を RomFS に入れず軽量版（約6MB）にする")
    ap.add_argument("--clean", action="store_true", help="中間ビルド成果物を消去して作り直す")
    ap.add_argument("--no-pack", action="store_true", help="既存の build/romfs/pack を再利用して高速リビルド")
    ap.add_argument("--version", help="内蔵パックの版番号文字列")
    args = ap.parse_args()

    if args.clean and BUILD.exists():
        shutil.rmtree(BUILD)
    BUILD.mkdir(parents=True, exist_ok=True)
    obj_dir = BUILD / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    # 1. アセット・専用完全フォント生成（'-', '―', 全角スペース, ™®©é 欠落なし）
    if not (ASSETS / "icon.png").exists() or not (ASSETS / "banner.png").exists() or not (ASSETS / "audio.wav").exists():
        run([sys.executable, ASSETS / "make_assets.py"])
    mgr_font = ASSETS / "font_mgr.bcfnt"
    if not mgr_font.exists():
        run([sys.executable, ASSETS / "make_mgr_font.py"])

    # 2. RomFS の構築（完全日本語フォント＋案内役＋内蔵 3GX パック）
    romfs = BUILD / "romfs"
    romfs.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(mgr_font, romfs / "font.bcfnt")
    lily_bin = ASSETS / "guide" / "lily.bin"
    if lily_bin.exists():
        (romfs / "guide").mkdir(parents=True, exist_ok=True)
        shutil.copyfile(lily_bin, romfs / "guide" / "lily.bin")

    pack_dir = romfs / "pack"
    pack_ver = args.version or datetime.datetime.now().strftime("%Y.%m.%d.%H%M")
    if not args.no_pack or not (pack_dir / "manifest.txt").exists():
        sys.path.insert(0, str(HERE))
        import make_release_pack
        meta = make_release_pack.generate_pack(
            pack_dir,
            include_titles=not args.lite,
            include_cia=False,
            version=pack_ver,
        )
        pack_ver = meta["version"]
    else:
        for line in (pack_dir / "manifest.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith("version="):
                pack_ver = line.split("=", 1)[1].strip()
                break

    # 3. games.json からタイトル表ヘッダを自動生成
    hdr = BUILD / "generated_games.hpp"
    generate_games_header(hdr, pack_ver, is_full=not args.lite)

    # 4. C++ ソースの並列コンパイル
    cpps = sorted(SRC_DIR.glob("*.cpp"))
    if not cpps:
        raise SystemExit(f"ソースファイルが見つかりません: {SRC_DIR}")
    hpps = list(SRC_DIR.glob("*.hpp")) + [hdr]
    latest_hpp = max(h.stat().st_mtime for h in hpps)

    def compile_one(cpp: Path) -> Path:
        obj = obj_dir / (cpp.stem + ".o")
        if obj.exists() and obj.stat().st_mtime >= max(cpp.stat().st_mtime, latest_hpp):
            return obj
        print("コンパイル:", cpp.name)
        tmp = obj.with_suffix(".tmp.o")
        run([BIN / "arm-none-eabi-g++.exe", *CXXFLAGS, "-c", cpp, "-o", tmp])
        tmp.replace(obj)
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        objs = list(ex.map(compile_one, cpps))

    # 5. ELF リンク
    elf = BUILD / "benri_manager.elf"
    print("リンク:", elf.name)
    run([BIN / "arm-none-eabi-g++.exe", *LDFLAGS, *objs, *LIBS, "-o", elf])

    # 6. SMDH / Banner 生成（bannertool）
    # bannertool は ASCII パスで扱うのが安全なので一時コピー経由
    icon_icn = BUILD / "icon.icn"
    banner_bnr = BUILD / "banner.bnr"
    tmp_icon = BUILD / "icon.png"
    tmp_banner = BUILD / "banner.png"
    tmp_audio = BUILD / "audio.wav"
    shutil.copyfile(ASSETS / "icon.png", tmp_icon)
    shutil.copyfile(ASSETS / "banner.png", tmp_banner)
    shutil.copyfile(ASSETS / "audio.wav", tmp_audio)

    print("SMDH / バナー生成中...")
    run([
        TOOLS / "bannertool.exe", "makesmdh",
        "-s", "Benri3GX Manager",
        "-l", "Benri3GX Installer and Optimizer",
        "-p", "Benri3GX",
        "-i", "icon.png",
        "-o", "icon.icn",
    ], cwd=BUILD)
    patch_smdh_titles(icon_icn, "べんり3GX 管理", "べんり3GX 導入・更新・タイトル最適化", "べんり3GX")
    run([
        TOOLS / "bannertool.exe", "makebanner",
        "-i", "banner.png",
        "-a", "audio.wav",
        "-o", "banner.bnr",
    ], cwd=BUILD)

    # 7. 3DSX 生成
    out_3dsx_ascii = BUILD / "benri_manager.3dsx"
    print("3DSX 生成中...")
    run([
        TOOLS / "3dsxtool.exe", "benri_manager.elf", "benri_manager.3dsx",
        "--smdh=icon.icn",
        "--romfs=romfs",
    ], cwd=BUILD)

    # 8. CXI → CIA & CCI 生成（makerom: .cia=実機FBI/Azahar導入用, .cci=Azahar直接読み込み用）
    out_cxi_ascii = BUILD / "benri_manager.cxi"
    out_cia_ascii = BUILD / "benri_manager.cia"
    out_cci_ascii = BUILD / "benri_manager.cci"
    rsf_copy = BUILD / "benri_manager.rsf"
    shutil.copyfile(ASSETS / "benri_manager.rsf", rsf_copy)
    print("CXI 生成中...")
    run([
        TOOLS / "makerom.exe", "-f", "ncch",
        "-o", "benri_manager.cxi",
        "-elf", "benri_manager.elf",
        "-rsf", "benri_manager.rsf",
        "-icon", "icon.icn",
        "-banner", "banner.bnr",
        "-target", "t",
        "-exefslogo",
        "-DAPP_TITLE=Benri3GX",
        f"-DAPP_PRODUCT_CODE={APP_PRODUCT_CODE}",
        f"-DAPP_UNIQUE_ID={APP_UNIQUE_ID}",
        "-DAPP_ROMFS=romfs",
    ], cwd=BUILD)
    print("CIA 生成中...")
    run([
        TOOLS / "makerom.exe", "-f", "cia",
        "-o", "benri_manager.cia",
        "-content", "benri_manager.cxi:0:0",
        "-target", "t",
    ], cwd=BUILD)
    print("CCI (Azahar直接読込用) 生成中...")
    run([
        TOOLS / "makerom.exe", "-f", "cci",
        "-o", "benri_manager.cci",
        "-content", "benri_manager.cxi:0:0",
        "-target", "t",
    ], cwd=BUILD)

    # 9. 出来上がりフォルダへ日本語ファイル名で配置（3形式すべて）
    DIST.mkdir(parents=True, exist_ok=True)
    suffix = "_軽量版" if args.lite else ""
    final_cia = DIST / f"べんり3GXマネージャー{suffix}.cia"
    final_cci = DIST / f"べんり3GXマネージャー{suffix}.cci"
    final_3dsx = DIST / f"べんり3GXマネージャー{suffix}.3dsx"
    shutil.copyfile(out_cia_ascii, final_cia)
    shutil.copyfile(out_cci_ascii, final_cci)
    shutil.copyfile(out_3dsx_ascii, final_3dsx)
    print(f"できた (CIA):  {final_cia} ({final_cia.stat().st_size / (1024 * 1024):.2f} MB)")
    print(f"できた (CCI):  {final_cci} ({final_cci.stat().st_size / (1024 * 1024):.2f} MB)")
    print(f"できた (3DSX): {final_3dsx} ({final_3dsx.stat().st_size / (1024 * 1024):.2f} MB)")


if __name__ == "__main__":
    main()
