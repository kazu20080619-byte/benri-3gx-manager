#pragma once
#include <3ds.h>
#include <string>
#include <vector>
#include "config_luma.hpp"

namespace benri_mgr
{
    enum class PluginFlavor
    {
        Unknown,
        Dedicated, // タイトル専用軽量版
        Analyzer,  // 解析特化 3GX (軽量)
        Universal, // 統合・汎用 AR 3GX
        Custom,    // 他作・カスタム
    };

    enum class PluginState
    {
        DedicatedBenri, // /luma/plugins/<TID>/benri.3gx が配置されている（専用版 / 解析特化 / 個別汎用版）
        OtherPlugin,    // /luma/plugins/<TID>/ に他作/カスタム .3gx がある
        UsingDefault,   // 個別なし・default.3gx が有効
        Disabled,       // 個別なし・default.3gx も無効（完全オフ）
    };

    struct TitleEntry
    {
        u64 tid = 0;
        std::string tidStr;
        std::string name;
        std::string productCode;          // 例: CTR-P-EK2A
        std::string folderKey;            // games.json のキー（未登録なら空）
        std::string dedicatedRelPath;     // パック内専用3GXパス（未登録なら空）
        u8 accent[3] = {120, 160, 220};
        u16 expectedPatchVer = 0;

        bool knownSupported = false;      // 専用3GX登録済みタイトルか
        bool hasEmbeddedAr = false;       // 汎用3GX の内蔵AR表(約635本)に対応しているか
        bool hasMenuFile = false;         // /luma/plugins/benri/<TID>.txt があるか
        bool installed = false;
        bool onGameCard = false;
        bool hasPatch = false;
        u16 patchVer = 0;

        PluginState state = PluginState::Disabled;
        PluginFlavor dedicatedFlavor = PluginFlavor::Unknown;
        std::string otherPluginName;      // 現在配置中の他作/カスタム .3gx ファイル名
        std::string stashedOtherName;     // 退避中の他作 .3gx ファイル名
        bool hasDedicatedInPack = false;  // パックに専用軽量版があるか
        u64 dedicatedBytes = 0;           // 現在配置中の個別 .3gx サイズ

        // start_<TID>.txt の設定 (-1 = 全体設定のまま, 0 = CTRPF, 1 = 便利パッド)
        int startUiMode = -1;
        int startUiAsk = -1;
    };

    struct SystemStatus
    {
        bool isNew3ds = false;
        bool wifiConnected = false;
        u64 sdFreeBytes = 0;
        bool default3gxExists = false;
        u64 default3gxBytes = 0;
        PluginFlavor default3gxFlavor = PluginFlavor::Unknown;
        bool default3gxDisabledCopy = false; // 個別管理モードで退避中
        bool fontInstalled = false;
        std::string installedPackVer;
        LumaConfigStatus luma{};
        int detectedKnownCount = 0;
        int detectedUnregisteredCount = 0;
        int detectedEmbeddedArCount = 0;
        int totalSdAppCount = 0;
    };

    std::string FormatTid(u64 tid);
    bool IsEmbeddedArTitle(u64 tid);
    void ScanSystemAndTitles(SystemStatus &outStatus, std::vector<TitleEntry> &outTitles, bool showProgress = false);
}
