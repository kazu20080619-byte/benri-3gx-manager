#pragma once
#include <string>

namespace benri_mgr
{
    struct LumaConfigStatus
    {
        bool iniExists = false;
        bool legacyBinExists = false;
        bool hasPluginLoaderKey = false;
        bool pluginLoaderEnabled = false;
        bool hasGamePatchingKey = false;
        bool gamePatchingEnabled = false;
    };

    LumaConfigStatus ReadLumaConfig();

    // [rosalina] の plugin_loader_enabled を安全に書き換える（変更前に自動バックアップ）
    bool SetLumaPluginLoader(bool enabled, std::string &errOut);
}
