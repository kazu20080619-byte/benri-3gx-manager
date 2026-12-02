"""べんり3GX マネージャー (.cci / .3dsx) を Azahar で短時間起動し、クラッシュ・エラー有無を安全に確認する。
- すでに Azahar が動いている場合は絶対に起動・終了せず中止する。
- SD カードの 3GX・セーブには一切書き込まない（読み取り起動のみ）。
- 終了時は自分が起動した PID だけを停止する。
"""
import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DIST = ROOT / "出来上がり"
AZAHAR = Path(r"C:\Program Files\Azahar\azahar.exe")
AZ_LOG = Path(os.environ.get("APPDATA", "")) / "Azahar" / "log" / "azahar_log.txt"


def azahar_running() -> bool:
    r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq azahar.exe"], capture_output=True, text=True, errors="replace")
    return "azahar.exe" in r.stdout.lower()


def test_one(target: Path, seconds: int):
    if not target.is_file():
        raise SystemExit(f"対象ファイルが見つかりません: {target}")
    if azahar_running():
        raise SystemExit("Azahar がすでに動いているため、安全のため起動テストを中止しました。")

    print(f"Azahar 起動テスト開始: {target.name} ({seconds}秒間)")
    proc = subprocess.Popen([str(AZAHAR), str(target)])
    crashed = False
    for _ in range(seconds * 2):
        time.sleep(0.5)
        if proc.poll() is not None:
            crashed = True
            break

    if not crashed:
        subprocess.run(["taskkill", "/PID", str(proc.pid), "/F"], capture_output=True)
        proc.wait(timeout=5)
        print(f"結果 ({target.name}): {seconds}秒間クラッシュせず動作 (PID停止完了)")
    else:
        print(f"結果 ({target.name}): 途中で終了しました (exit={proc.returncode})")

    if AZ_LOG.is_file():
        lines = AZ_LOG.read_text(encoding="utf-8", errors="replace").splitlines()
        fatal_kw = ("unmapped", "<critical>", "data abort", "prefetch abort")
        hits = [l for l in lines if any(k in l.lower() for k in fatal_kw)]
        prog = [l for l in lines if "Program ID:" in l]
        print(f"azahar_log.txt: 全 {len(lines)} 行 / 致命エラー {len(hits)} 件")
        for p in prog[-3:]:
            print("  [LOAD]", p)
        for h in hits[-10:]:
            print("  [FATAL]", h)
        if crashed or hits:
            raise SystemExit(1)


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    if not AZAHAR.is_file():
        raise SystemExit(f"Azahar が見つかりません: {AZAHAR}")

    ap = argparse.ArgumentParser()
    ap.add_argument("--target", choices=["cci", "3dsx", "both"], default="both")
    ap.add_argument("--sec", type=int, default=10)
    a = ap.parse_args()

    if a.target in ("cci", "both"):
        test_one(DIST / "べんり3GXマネージャー.cci", a.sec)
        time.sleep(1.5)
    if a.target in ("3dsx", "both"):
        test_one(DIST / "べんり3GXマネージャー.3dsx", a.sec)


if __name__ == "__main__":
    main()
