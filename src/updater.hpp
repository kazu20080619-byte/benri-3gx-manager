#pragma once
#include <3ds.h>
#include <string>
#include <vector>
#include "net_http.hpp"

namespace benri_mgr
{
    enum class PackSourceKind
    {
        RomFs,  // romfs:/pack/ （CIA内蔵パック・完全オフライン対応）
        SdPack, // /luma/plugins/benri_mgr/update/ （SD配置の更新パック）
        Online, // repo.txt に設定された HTTP/HTTPS ベースURL
    };

    struct ManifestFile
    {
        std::string kind;    // default / title3gx / common / titledata / selfcia
        std::string target;  // "*" または 16桁タイトルID
        std::string sdPath;  // 配置先 SD パス (/luma/plugins/...)
        std::string relPath; // パック内相対パス (files/...)
        u64 size = 0;
        std::string sha256;
        std::string label;
    };

    struct Manifest
    {
        PackSourceKind source = PackSourceKind::RomFs;
        std::string baseLoc; // "romfs:/pack" / "/luma/plugins/benri_mgr/update" / "https://..."
        std::string version;
        std::string built;
        std::string mode;       // full / lite
        std::string appVersion; // マネージャー本体の最新バージョン
        std::vector<ManifestFile> files;

        const ManifestFile *FindDefault3gx() const;
        const ManifestFile *FindAnalyzer3gx() const;
        const ManifestFile *FindDedicated3gx(const std::string &tidStr) const;
        const ManifestFile *FindSelfCia() const;
    };

    // マニフェストの読み込み
    bool ParseManifestText(const std::string &text, PackSourceKind src, const std::string &baseLoc, Manifest &out);
    bool LoadRomFsManifest(Manifest &out);
    bool LoadSdPackManifest(Manifest &out);
    bool LoadOnlineManifest(const std::string &baseUrl, Manifest &out, std::string &errOut);

    // 更新元 URL (/luma/plugins/benri_mgr/repo.txt) と GitHub 非公開トークン (/luma/plugins/benri_mgr/token.txt)
    std::string LoadRepoUrl();
    bool SaveRepoUrl(const std::string &url);
    bool HasAuthToken();
    bool SaveAuthToken(const std::string &token);

    // 任意の更新ソースから指定エントリを一時ファイルへ取得し、サイズ＋SHA-256 を厳密検証する
    bool FetchManifestFile(const Manifest &m,
                           const ManifestFile &mf,
                           const std::string &dstTmpPath,
                           const ProgressCb &cb,
                           std::string &errOut);

    // すでに SD にあるファイルと SHA-256 が完全一致しているか
    bool IsUpToDateOnSd(const ManifestFile &mf);

    constexpr u64 kSelfTitleId = 0x000400000F8B3000ULL;
    constexpr const char *kOfficialGithubReleaseUrl =
        "https://github.com/kazu20080619-byte/benri-3gx-manager/releases/latest/download";

    struct CiaFileInfo
    {
        std::string path;
        std::string fileName;
        u64 size = 0;
        u64 titleId = 0;
        std::string tidStr;
        u16 titleVer = 0;
        bool valid = false;
        bool isSelf = false;
    };

    // SD 上の CIA ファイルのヘッダ・TMD Title ID・バージョンを検証読み取り
    bool InspectCiaFile(const std::string &ciaPath, CiaFileInfo &out, std::string &errOut);

    // SD 内の一般的なダウンロード先フォルダから .cia ファイルを列挙（本体更新用を先頭）
    std::vector<CiaFileInfo> ScanLocalCiaFiles();

    // CIA のインストール／上書き更新（ヘッダ検証＋空き容量チェック＋AM_StartCiaInstall -> AM_FinishCiaInstall）
    bool InstallSelfCia(const std::string &ciaPath, const ProgressCb &cb, std::string &errOut);
}
