#pragma once
#include <3ds.h>
#include <string>
#include <vector>
#include "titles.hpp"
#include "updater.hpp"

namespace benri_mgr
{
    enum class ImportFileKind
    {
        Plugin3gx,    // 未仕分けの .3gx ファイル（3GX$ ヘッダ解析対応）
        CheatTxtAr,   // Gateway / ActionReplay 形式の .txt（べんり形式へ自動変換＋3GX自動配置）
        CheatTxtBenri,// べんり3GX 形式の .txt（/luma/plugins/benri/<ID>.txt へ配置＋3GX自動配置）
        GameCia,      // 未インストール等の .cia（TMD から Title ID 抽出→3GXフォルダ事前生成）
        Game3ds,      // .3ds (NCSD)（ヘッダから Title ID 抽出→3GXフォルダ事前生成）
        LegacyPlg,    // 旧 NTR 形式の .plg（Luma3DS 非対応の診断＋汎用3GX代替提案）
    };

    struct ImportCandidate
    {
        std::string fullPath;      // SD 上の実パス
        std::string fileName;      // ファイル名
        ImportFileKind kind = ImportFileKind::CheatTxtAr;
        u64 fileSize = 0;

        // 自動特定結果（複数対応 3GX の場合は複数 TID が入る）
        std::vector<u64> detectedTids;
        std::string detectedReason; // 例: "3GXヘッダ(targets)から特定" / "製品コード照合" / "要手動選択"
        std::string detectedTitleName;
        std::string metaTitle;      // 3GXヘッダの Title や Author 等
        bool isUniversal3gx = false;// targets=0 の汎用 3GX
        int cheatEntryCount = 0;    // txt の場合、有効チート件数
        int filteredHarmCount = 0;  // 安全ルールで除外した害悪系件数
    };

    // SD 内の未仕分け・未対応ファイル（import/ custom/ cheats/ luma/plugins直下 / SDルート / cias/ 等）を自動スキャン＆Title ID特定
    std::vector<ImportCandidate> ScanImportCandidates(const std::vector<TitleEntry> &knownAndInstalled, bool showProgress = false);

    // 指定ファイルを、必要フォルダ(/luma/plugins/<TID>/ 等)を自動生成しつつソフトへ完全適用する
    // overrideTid != 0 の場合はそのタイトルへ適用（未特定ファイルの手動選択時・単体指定時）
    // applyAsDefault3gx == true の場合は汎用 .3gx を /luma/plugins/default.3gx として適用
    bool ApplyImportCandidate(const ImportCandidate &item,
                              u64 overrideTid,
                              bool applyAsDefault3gx,
                              const Manifest &pack,
                              const std::vector<TitleEntry> &titles,
                              std::string &summaryOut,
                              std::string &errOut);

    // Title ID が自動特定済みの全候補を、フォルダ自動生成しながら一括適用する
    bool BatchApplyDetectedImports(const std::vector<ImportCandidate> &items,
                                   const Manifest &pack,
                                   const std::vector<TitleEntry> &titles,
                                   std::string &summaryOut,
                                   std::string &errOut);

    // 本体に入っている全対象タイトル分の /luma/plugins/<TID>/ フォルダと 3GX を自動整備する
    bool EnsureFoldersForInstalledTitles(const SystemStatus &st,
                                         const std::vector<TitleEntry> &titles,
                                         const Manifest &pack,
                                         bool includeUnregistered,
                                         std::string &summaryOut,
                                         std::string &errOut);
}
