"""自宅 Wi-Fi 直結で 3DS 実機へ最新 3GX・データ・CIA 自己更新を配信するローカルサーバー。

クラウド（GitHub / Google Drive）へ一切アップロードせず、自宅 LAN 内だけで安全・爆速に更新できます。

使い方:
  python マネージャー/serve_local.py                # 出来上がり/release_pack をポート 8333 で配信
  python マネージャー/serve_local.py --rebuild      # 配信前に最新パックを再生成
  python マネージャー/serve_local.py --port 8080    # ポート変更
"""
import argparse
import functools
import http.server
import socket
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
PACK_DIR = ROOT / "出来上がり" / "release_pack"


def detect_local_ips() -> list[str]:
    ips = []
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        if ip and not ip.startswith("127."):
            ips.append(ip)
    except Exception:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if ip and not ip.startswith("127.") and ip not in ips:
                ips.append(ip)
    except Exception:
        pass
    return ips or ["127.0.0.1"]


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    ap = argparse.ArgumentParser(description="べんり3GX マネージャー 自宅Wi-Fi直結配信サーバー")
    ap.add_argument("--port", type=int, default=8333, help="待ち受けポート（既定: 8333）")
    ap.add_argument("--rebuild", action="store_true", help="起動前に release_pack を最新化")
    ap.add_argument("--dir", default=str(PACK_DIR), help="配信対象フォルダ")
    args = ap.parse_args()

    target = Path(args.dir)
    if args.rebuild or not (target / "manifest.txt").exists():
        sys.path.insert(0, str(HERE))
        import make_release_pack
        make_release_pack.generate_pack(target, include_titles=True, include_cia=True)

    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(target))
    httpd = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), handler)

    print("=== べんり3GX ローカル Wi-Fi 配信サーバー起動 ===")
    print(f"配信フォルダ: {target}")
    print("3DS の「更新元 URL を設定」に以下の URL を入力してください:")
    for ip in detect_local_ips():
        print(f"  http://{ip}:{args.port}")
    print("終了するには Ctrl+C を押してください。")
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nサーバーを停止しました。")


if __name__ == "__main__":
    main()
