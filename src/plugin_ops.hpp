#pragma once
#include <string>
#include <vector>
#include "titles.hpp"
#include "updater.hpp"

namespace benri_mgr
{
    enum class TitleOptMode
    {
        Dedicated,                 // 専用軽量版を配置（他作があれば安全退避）
        InstallAnalyzerDedicated,  // 解析特化 3GX（軽量約0.8MB）を個別配置
        InstallUniversalDedicated, // 未登録タイトル向け: 汎用AR 3GX（635本DB）を個別配置
        UseDefault,                // 共通 (default.3gx) を使う
        Disable,                   // 専用/個別を外す（個別管理モードなら完全無効）
        RestoreOther,              // 退避した元の他作 .3gx を戻す
    };

    enum class Default3gxMode
    {
        Off,       // 個別管理モード（default.3gx を安全退避）
        Analyzer,  // 解析特化 3GX（軽量約0.8MB・妖怪ウォッチ以外におすすめ）
        Universal, // 統合・汎用 AR 3GX（全12本＋635本内蔵チート）
    };

    struct LiveUiSettings
    {
        bool cachedDraw = false; // draw.cached=1（描画軽量化・Old3DSおすすめ）
        bool gameFont = false;   // font=1（ゲームフォント優先）
        std::string kata;        // 型=（空ならゲームおすすめ）
    };

    struct VerifyReport
    {
        int matched = 0;
        int outdated = 0;
        int missing = 0;
        std::string detail;
    };

    // ログの追記・閲覧
    void AppendLog(const std::string &msg);
    std::vector<std::string> ReadRecentLog(size_t maxLines = 14);

    // ユーザー記録の保護チェック（true なら上書き・削除を禁止）
    bool IsProtectedUserPath(const std::string &sdPath);

    // 直前のバックアップがあるか・復元
    bool HasLastBackup(std::string &labelOut);
    bool RestoreLastBackup(std::string &summaryOut, std::string &errOut);

    // 共通 default.3gx のモード切替（解析特化 / 汎用AR統合 / 個別管理OFF）
    bool SetGlobalDefault3gxMode(Default3gxMode mode, const Manifest &pack, std::string &summaryOut, std::string &errOut);
    bool ToggleGlobalDefault3gx(bool enable, const Manifest &pack, std::string &summaryOut, std::string &errOut);

    // タイトル単体の最適化適用
    bool ApplyTitleOptimization(const TitleEntry &t, TitleOptMode mode, const Manifest &pack, std::string &summaryOut, std::string &errOut);

    // 本体構成に合わせた「おまかせ自動最適化」一括適用
    bool AutoOptimizeAll(const SystemStatus &st,
                         const std::vector<TitleEntry> &titles,
                         const Manifest &pack,
                         bool preferDedicated,
                         Default3gxMode defaultMode,
                         std::string &summaryOut,
                         std::string &errOut);

    // 任意の更新ソース（RomFS / SDパック / オンライン）から差分更新を適用
    bool ApplyDifferentialUpdate(const SystemStatus &st,
                                 const std::vector<TitleEntry> &titles,
                                 const Manifest &pack,
                                 bool includeDedicatedForInstalled,
                                 std::string &summaryOut,
                                 std::string &errOut);

    // 本体に入っていないタイトルの専用 benri.3gx を退避して SD 空き確保
    bool CleanupUnusedDedicated(const std::vector<TitleEntry> &titles, std::string &summaryOut);

    // タイトル別起動 UI 設定 (/luma/plugins/benri/start_<TID>.txt)
    bool SaveTitleStartConfig(const std::string &tidStr, int uiMode, int uiAsk);

    // 全体の描画・見た目設定 (/luma/plugins/benri/live_ui.txt)
    LiveUiSettings LoadLiveUiSettings();
    bool SaveLiveUiSettings(const LiveUiSettings &cfg);

    // 導入済みファイルの SHA-256 整合性診断
    VerifyReport VerifyInstalledAgainstPack(const Manifest &pack, const std::vector<TitleEntry> &titles);

    // 未登録・任意タイトル向け: カスタム .3gx (/luma/plugins/benri_mgr/custom/) の一覧と導入
    std::vector<std::string> ListCustom3gxFiles();
    bool InstallCustom3gxForTitle(const TitleEntry &t, const std::string &customFileName, std::string &summaryOut, std::string &errOut);

    // 未登録・任意タイトル向け: メニュー表ひな型 (/luma/plugins/benri/<TID>.txt) の作成（既存は上書きしない）
    bool CreateMenuTemplateForTitle(const TitleEntry &t, std::string &summaryOut, std::string &errOut);
}
