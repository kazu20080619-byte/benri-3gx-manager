# べんり3GX マネージャー（3DS 用 CIA / CCI / 3DSX）

Nintendo 3DS 用の 3GX プラグイン導入・タイトルごとの最適化・ファイル自動取り込み・更新・起動を一括で行える管理アプリです。  
実機 3DS（CIA / 3DSX）と Azahar エミュレータ（CCI / CIA / 3DSX）の両方に対応しています。

---

## QR コードからすぐ導入（3DS 実機・FBI）

3DS を Wi-Fi につなぎ、**FBI → `Remote Install` → `Scan QR Code`** で下の QR コードを読み取ると、PC なしで最新版 CIA を直接ダウンロード＆インストールできます。

<p align="center">
  <img src="docs/CIAダウンロードQR.png" alt="べんり3GXマネージャー CIA ダウンロード QR コード" width="380">
</p>

- **最新リリース一覧**：https://github.com/kazu20080619-byte/benri-3gx-manager/releases/latest
  - `benri_manager.cia`：3DS 実機（FBI）・Azahar「CIA をインストール」用
  - `benri_manager.cci`：Azahar の「ファイルを開く」／ドラッグ＆ドロップ直接起動用
  - `benri_manager.3dsx`：Homebrew Launcher / Azahar 直接起動用

---

## すでにダウンロード・導入済みの CIA を更新する方法

1. **アプリ内からワンボタン更新（v1.6.2 以降・PC 不要）**
   - **「更新 → 本体 CIA を最新へ更新（GitHub 公式）」** を押すだけで、SHA-256 検証付きで最新版 CIA を取得・上書き更新し、そのまま再起動できます。
2. **SD にダウンロード済みの `.cia` から更新（オフライン）**
   - `/cias/`・`/downloads/`・`/luma/plugins/benri_mgr/`・`/` のいずれかに `.cia` を置き、**「更新 → SD のダウンロード済み CIA を更新導入」** から選ぶだけでヘッダ＆空き容量検証付きで上書き更新できます。
3. **v1.5.2 の CIA をすでに入れている場合**
   - **方法 A（一番かんたん）**：FBI の `Scan QR Code` で上の同じ QR コードを読み取る（Title ID が同じため設定を残したまま上書き更新されます）。
   - **方法 B（アプリ内から更新）**：v1.5.2 の **「更新 → 更新元 URL を設定」** に `https://github.com/kazu20080619-byte/benri-3gx-manager/releases/latest/download` を入力し、**「オンライン更新」** を実行すると自動で最新版 CIA の自己更新が案内されます。

---

## 主な機能（v1.6.2）

- **かんたん導入・おまかせ最適化**
  - 本体機種（New / Old 3DS）・SD 空き容量・導入済みソフトを自動判定し、妖怪ウォッチ全作／とび森には専用軽量版 3GX、**それ以外のゲームには軽量な「解析特化 3GX（約 0.8 MB）」**・完全版日本語フォント（7,587 文字）・辞書・Luma `plugin_loader_enabled` を一括導入します。
- **解析特化 3GX / 汎用 AR 版のワンボタン切替＆3GX 内蔵アップデート確認（v1.6.0〜v1.6.1）**
  - ソフト一覧の `X` ボタンで共通 `default.3gx` を **「解析特化 (0.8 MB) → 汎用 AR 統合版 (635 本内蔵チート) → 個別管理 (OFF)」** へ切替可能。タイトル別詳細画面でもソフトごとに個別選択できます。
  - `解析特化 3GX` には値・SD スナップショット差分サーチ、1 段／2 段ポインタ逆引き、最大 32 件のリアルタイム上画面 HUD、構造体・周辺ビューア、メモリマップ、ARM32 簡易逆アセンブル、`Process::Patch` 安全パッチ、`code.bin` ダンプに加え、**プラグイン単体でのアップデート確認＆SHA-256 検証付き安全更新（`.bak` 退避・復元）** を収録。
- **タイトルごとの最適化＆直接起動**
  - 本体内の全 3DS ソフトを SMDH 日本語タイトル＋更新版数＋内蔵 AR 照合付きで一覧表示し、`START` でそのままゲームを起動できます。
- **バラのファイル自動取り込み**
  - `.3gx` / チート `.txt` / `.cia` / `.3ds` から Title ID を自動特定し、フォルダ生成・AR 変換・配置まで自動化します。
- **複数経路の差分更新（SHA-256 照合・自動ロールバック）**
  - GitHub（公開／非公開トークン対応）・Google Drive・自宅 Wi-Fi・SD カード・内蔵パックからの更新と CIA 自己更新に対応。
- **案内キャラ＆自分の画像への差し替え**
  - 純 C++ PNG / BMP デコーダを内蔵し、SD の `/luma/plugins/benri_mgr/guide/` に画像を置くだけで案内キャラや上画面背景をアプリ内から自由に変更できます（`L + R` で表示 ON/OFF）。
  - 呼び方（既定：`ご主人様`）・キャラ名（既定：`リリィ`）の変更、自作 `serif.txt` によるセリフ追加・差し替え、ロード中のキャラダンス演出に対応。
- **文字化け・フリーズ対策（v1.5.1〜v1.5.2）**
  - 専用生成の 7,587 文字 BIZ UD ゴシックフォント（`assets/font_mgr.bcfnt`）を RomFS 同梱。
  - メインスレッドスタックを 256 KB へ拡張し、SD 入出力バッファをヒープ化して大容量コピー・SHA-256 照合中のクラッシュを防止。

---

## PC 補助ツール

| スクリプト | 用途 |
|---|---|
| `QRでCIA配信.py` | 自宅 Wi-Fi 配信用／外部 URL 用の FBI 読取 QR コード生成＆ローカル HTTP 配信 |
| `serve_local.py` | 自宅 Wi-Fi 経由で更新パックを 3DS へ直接配信 |
| `画像を変更する.py` | PC 上の JPG / PNG / WebP 等を 3DS 案内画像・背景用 PNG へ自動変換 |
| `build_cia.py` | devkitARM / makerom / bannertool を用いた CIA / CCI / 3DSX 一括ビルド |
| `test_verify.py` | CIA / CCI / 3DSX・フォント・3GX ヘッダ・SHA-256 の自動構造検証 |

---

## 基本仕様

- **Title ID**：`000400000F8B3000`（UniqueId `0xF8B30`・製品コード `CTR-P-BN3M`）
- **HOME 表示名**：`べんり3GX 管理`
- **収録フォント**：BIZ UDゴシック（SIL Open Font License 1.1、ライセンス全文は `assets/font_OFL.txt`）
