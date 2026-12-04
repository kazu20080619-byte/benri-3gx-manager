"""べんり3GX の配布・更新パック（manifest.txt / manifest.json + 実ファイル群）を生成する。

使い方:
  python マネージャー/make_release_pack.py                     # 全部入りパックを 出来上がり/release_pack/ に生成
  python マネージャー/make_release_pack.py --lite              # 統合版＋共通データのみの軽量パック
  python マネージャー/make_release_pack.py --out <出力先>      # 出力先ディレクトリを指定
  python マネージャー/make_release_pack.py --include-cia       # マネージャー本体 CIA も自己更新用として含める
"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import stat
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
COMMON = ROOT / "共通"
DIST = ROOT / "出来上がり"
APP_VERSION = "1.6.2"


def safe_rmtree(path: Path):
    def _on_err(func, p, _exc):
        try:
            os.chmod(p, stat.S_IWRITE)
            func(p)
        except Exception:
            pass

    for attempt in range(5):
        if not path.exists():
            return
        shutil.rmtree(path, onerror=_on_err)
        if not path.exists():
            return
        time.sleep(0.2 * (attempt + 1))
    if path.exists():
        shutil.rmtree(path, onerror=_on_err)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            b = f.read(65536)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def build_yomi_text() -> str:
    parts = [COMMON / "読みのなおし.txt"] + sorted(
        p for p in ROOT.glob("*/読みのなおし.txt") if p.parent != COMMON
    )
    chunks = []
    for p in parts:
        if p.exists():
            chunks.append(f"# ---- {p.parent.name}\\{p.name} ----\n" + p.read_text(encoding="utf-8-sig") + "\n")
    return "".join(chunks)


def generate_pack(out_dir: Path, include_titles: bool = True, include_cia: bool = False,
                  version: str | None = None, repo_url: str = "", url_map: dict | None = None) -> dict:
    games = json.loads((COMMON / "games.json").read_text(encoding="utf-8"))
    members = games["汎用全部"]["members"]

    if out_dir.exists():
        safe_rmtree(out_dir)
    files_root = out_dir / "files"
    files_root.mkdir(parents=True, exist_ok=True)

    now = datetime.datetime.now()
    if not version:
        version = now.strftime("%Y.%m.%d.%H%M")
    built = now.strftime("%Y-%m-%d %H:%M:%S")

    entries = []
    copied_rel = {}  # rel_path -> (size, sha256)

    def register_copy(src: Path, kind: str, target: str, sd_path: str, rel_path: str, label: str):
        dst = out_dir / rel_path
        if rel_path not in copied_rel:
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dst)
            copied_rel[rel_path] = (dst.stat().st_size, sha256_file(dst))
        size, digest = copied_rel[rel_path]
        entries.append({
            "kind": kind,
            "target": target,
            "sd_path": sd_path,
            "rel_path": rel_path.replace("\\", "/"),
            "size": size,
            "sha256": digest,
            "label": label,
        })

    def register_bytes(data: bytes, kind: str, target: str, sd_path: str, rel_path: str, label: str):
        dst = out_dir / rel_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        size = len(data)
        digest = hashlib.sha256(data).hexdigest()
        copied_rel[rel_path] = (size, digest)
        entries.append({
            "kind": kind,
            "target": target,
            "sd_path": sd_path,
            "rel_path": rel_path.replace("\\", "/"),
            "size": size,
            "sha256": digest,
            "label": label,
        })

    # 1. 統合版 3GX (default.3gx / 汎用AR 635本入り)
    default_3gx = DIST / "汎用全部.3gx"
    if not default_3gx.exists():
        raise SystemExit(f"統合版 3GX が見つかりません: {default_3gx}")
    register_copy(
        default_3gx, "default", "*",
        "/luma/plugins/default.3gx",
        "files/default.3gx",
        "統合版3GX（全12本＋汎用AR 635本）",
    )

    # 1b. 解析特化 3GX（妖怪ウォッチ以外のゲーム向け軽量版・約 0.8 MB）
    analyzer_3gx = DIST / "解析特化.3gx"
    if analyzer_3gx.exists():
        register_copy(
            analyzer_3gx, "analyzer", "*",
            "/luma/plugins/default.3gx",
            "files/kaiseki.3gx",
            "解析特化3GX（軽量・探索/ポインタ/HUD/コード解析）",
        )

    # 2. タイトル専用軽量 3GX（全部入り時）
    if include_titles:
        for idx, m in enumerate(members, 1):
            mi = games[m]
            src_3gx = DIST / f"{m}.3gx"
            if not src_3gx.exists():
                print(f"注意: 専用版が見つからないためスキップ: {src_3gx}")
                continue
            # ファイル名はASCIIにして3DS RomFS / HTTP URLの互換性を100%にする
            first_tid = mi["titles"][0]
            rel = f"files/titles/{first_tid}.3gx"
            for tid in mi["titles"]:
                register_copy(
                    src_3gx, "title3gx", tid,
                    f"/luma/plugins/{tid}/benri.3gx",
                    rel,
                    f"専用軽量版（{mi['name']}）",
                )

    # 3. 共通の必須データ (フォント・辞書・読み)
    # 共通\フォント\font.bcfnt (7419字) は変更せず、完全上位互換の font_mgr.bcfnt (7587字: -/―/　/↔/−収録) を優先配布
    mgr_font_p = HERE / "assets" / "font_mgr.bcfnt"
    font_p = mgr_font_p if mgr_font_p.exists() else (COMMON / "フォント" / "font.bcfnt")
    if font_p.exists():
        register_copy(
            font_p, "common", "*",
            "/luma/plugins/benri/font.bcfnt",
            "files/benri/font.bcfnt",
            "日本語フォント（BIZ UDゴシック・完全版）",
        )
    ofl_p = COMMON / "フォント" / "BIZ UDゴシック OFL.txt"
    if ofl_p.exists():
        register_copy(
            ofl_p, "common", "*",
            "/luma/plugins/benri/font_OFL.txt",
            "files/benri/font_OFL.txt",
            "フォントライセンス",
        )
    kanji_p = COMMON / "辞書" / "kanji.txt"
    if kanji_p.exists():
        register_copy(
            kanji_p, "common", "*",
            "/luma/plugins/benri/kanji.txt",
            "files/benri/kanji.txt",
            "漢字変換辞書",
        )
    yomi_txt = build_yomi_text()
    if yomi_txt:
        register_bytes(
            yomi_txt.encode("utf-8"), "common", "*",
            "/luma/plugins/benri/yomi.txt",
            "files/benri/yomi.txt",
            "検索読み辞書",
        )

    # 4. 共通 sd/ データ
    if (COMMON / "sd").exists():
        for f in sorted((COMMON / "sd").glob("*")):
            if f.is_file() and f.suffix.lower() != ".gdoc":
                register_copy(
                    f, "common", "*",
                    f"/luma/plugins/benri/{f.name}",
                    f"files/benri/{f.name}",
                    f"共通データ（{f.name}）",
                )

    # 5. ゲーム別メニュー表・UI上書き・sd/データ
    seen_sd_names = set()
    for m in members:
        mi = games[m]
        menu = ROOT / m / "menu.txt"
        if menu.exists():
            for tid in mi["titles"]:
                register_copy(
                    menu, "titledata", tid,
                    f"/luma/plugins/benri/{tid}.txt",
                    f"files/benri/{tid}.txt",
                    f"メニュー表（{mi['name']}）",
                )
        ui = ROOT / m / "ui.txt"
        if ui.exists():
            for tid in mi["titles"]:
                register_copy(
                    ui, "titledata", tid,
                    f"/luma/plugins/benri/ui_{tid}.txt",
                    f"files/benri/ui_{tid}.txt",
                    f"UI設定（{mi['name']}）",
                )
        msd = ROOT / m / "sd"
        if msd.exists():
            for f in sorted(msd.glob("*")):
                if not f.is_file() or f.suffix.lower() == ".gdoc":
                    continue
                if f.name in seen_sd_names:
                    continue
                seen_sd_names.add(f.name)
                # sd/ のデータ表はシリーズ間で共用されるため共通データとして配置
                register_copy(
                    f, "common", "*",
                    f"/luma/plugins/benri/{f.name}",
                    f"files/benri/{f.name}",
                    f"データ表（{mi['name']}: {f.name}）",
                )

    # 6. マネージャー本体 CIA（自己更新用・任意）
    if include_cia:
        cia_p = DIST / "べんり3GXマネージャー.cia"
        if cia_p.exists():
            register_copy(
                cia_p, "selfcia", "000400000F8B3000",
                "/luma/plugins/benri_mgr/self_update.cia",
                "files/benri_manager.cia",
                "マネージャー本体更新（CIA）",
            )

    # manifest.txt（3DS C++ からそのまま読む）
    lines = [
        "# benri3gx-manifest v1",
        f"version={version}",
        f"built={built}",
        f"mode={'full' if include_titles else 'lite'}",
        f"app_version={APP_VERSION}",
    ]
    if repo_url:
        lines.append(f"repo={repo_url}")
    lines.append("# kind\ttarget\tsd_path\trel_path\tsize\tsha256\tlabel")
    for e in entries:
        loc = e["rel_path"]
        if url_map:
            mapped = url_map.get(loc) or url_map.get(Path(loc).name)
            if mapped:
                loc = mapped if mapped.startswith(("http://", "https://")) else f"https://drive.usercontent.google.com/download?id={mapped}&export=download&confirm=t"
        lines.append(
            f"file\t{e['kind']}\t{e['target']}\t{e['sd_path']}\t{loc}\t{e['size']}\t{e['sha256']}\t{e['label']}"
        )
    (out_dir / "manifest.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # manifest.json（PC・Web・外部確認用）
    meta = {
        "schema": 1,
        "version": version,
        "built": built,
        "mode": "full" if include_titles else "lite",
        "app_version": APP_VERSION,
        "files": entries,
    }
    (out_dir / "manifest.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    unique_bytes = sum(sz for sz, _ in copied_rel.values())
    print(f"パック生成完了: {out_dir} ({len(entries)} 項目・実体 {len(copied_rel)} ファイル・{unique_bytes / (1024 * 1024):.2f} MB)")
    return meta


def generate_github_release_manifest(out_path: Path, version: str | None = None) -> Path:
    """GitHub Releases 直下（フラット配置）の manifest.txt を生成する。

    導入済み v1.5.2 CIA / v1.6.x CIA の自己更新、および 解析特化.3gx v1.1.0 のオンライン更新の両方に互換。
    """
    now = datetime.datetime.now()
    ver = version or now.strftime("%Y.%m.%d.%H%M")
    built = now.strftime("%Y-%m-%d %H:%M:%S")
    rows = [
        "# benri3gx-manifest v1",
        f"version={ver}",
        f"built={built}",
        "mode=lite",
        f"app_version={APP_VERSION}",
        "# kind\ttarget\tsd_path\trel_path\tsize\tsha256\tlabel",
    ]
    assets = [
        (DIST / "解析特化.3gx", "analyzer", "*", "/luma/plugins/default.3gx", "kaiseki.3gx", "解析特化3GX（軽量・探索/ポインタ/HUD/更新確認）"),
        (HERE / "assets" / "font_mgr.bcfnt", "common", "*", "/luma/plugins/benri/font.bcfnt", "font.bcfnt", "日本語フォント（BIZ UDゴシック・完全版7587文字）"),
        (DIST / "べんり3GXマネージャー.cia", "selfcia", "000400000F8B3000", "/luma/plugins/benri_mgr/self_update.cia", "benri_manager.cia", f"マネージャー本体更新（CIA v{APP_VERSION}）"),
    ]
    for fp, kind, target, sd_path, rel_name, label in assets:
        if not fp.exists():
            continue
        rows.append(f"file\t{kind}\t{target}\t{sd_path}\t{rel_name}\t{fp.stat().st_size}\t{sha256_file(fp)}\t{label}")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
    print(f"GitHub Release 用 manifest 生成完了: {out_path} ({len(rows) - 6} 項目)")
    return out_path


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    ap = argparse.ArgumentParser(description="べんり3GX 配布・更新パック生成ツール")
    ap.add_argument("--lite", action="store_true", help="専用12本を含めず統合版＋共通データのみにする")
    ap.add_argument("--include-cia", action="store_true", help="マネージャー本体 CIA も自己更新用に含める")
    ap.add_argument("--out", default=str(DIST / "release_pack"), help="出力先フォルダ")
    ap.add_argument("--version", help="版番号文字列（省略時は日時）")
    ap.add_argument("--repo", default="", help="公開先ベースURL（任意）")
    ap.add_argument("--url-map", help="Google Drive 等のファイル別URL/ID対応JSON（任意）")
    ap.add_argument("--github-manifest", help="GitHub Releases 直下用のフラット manifest.txt を指定パスへ出力")
    a = ap.parse_args()
    if a.github_manifest:
        generate_github_release_manifest(Path(a.github_manifest), version=a.version)
        return
    umap = json.loads(Path(a.url_map).read_text(encoding="utf-8")) if a.url_map else None
    generate_pack(Path(a.out), include_titles=not a.lite, include_cia=a.include_cia,
                  version=a.version, repo_url=a.repo, url_map=umap)


if __name__ == "__main__":
    main()
