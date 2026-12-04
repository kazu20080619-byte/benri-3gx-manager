#include "titles.hpp"
#include "generated_games.hpp"
#include "ui_gfx.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <set>
#include <sys/stat.h>

namespace benri_mgr
{
    namespace
    {
        bool FileInfo(const std::string &path, u64 &sizeOut)
        {
            struct stat st{};
            if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode))
            {
                sizeOut = (u64)st.st_size;
                return true;
            }
            sizeOut = 0;
            return false;
        }

        std::string FindFirst3gxInDir(const std::string &dirPath, const std::string &excludeLower = "")
        {
            DIR *d = opendir(dirPath.c_str());
            if (!d)
                return "";
            std::string found;
            while (struct dirent *ent = readdir(d))
            {
                std::string nm = ent->d_name;
                if (nm.size() < 4)
                    continue;
                std::string low = nm;
                for (char &c : low)
                    if (c >= 'A' && c <= 'Z')
                        c = (char)(c - 'A' + 'a');
                if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".3gx") == 0)
                {
                    if (!excludeLower.empty() && low == excludeLower)
                        continue;
                    found = nm;
                    break;
                }
            }
            closedir(d);
            return found;
        }

        void ReadStartChoice(const std::string &tidStr, int &uiMode, int &uiAsk)
        {
            uiMode = -1;
            uiAsk = -1;
            std::string p = "/luma/plugins/benri/start_" + tidStr + ".txt";
            FILE *f = std::fopen(p.c_str(), "rb");
            if (!f)
                return;
            char line[128];
            while (std::fgets(line, sizeof(line), f))
            {
                if (std::strncmp(line, "ui=", 3) == 0)
                    uiMode = std::atoi(line + 3) != 0 ? 1 : 0;
                else if (std::strncmp(line, "ui.ask=", 7) == 0)
                    uiAsk = std::atoi(line + 7) != 0 ? 1 : 0;
            }
            std::fclose(f);
        }

        std::string ReadSmallText(const char *path)
        {
            FILE *f = std::fopen(path, "rb");
            if (!f)
                return "";
            char buf[128] = {0};
            size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
            std::fclose(f);
            std::string s(buf, n);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' '))
                s.pop_back();
            return s;
        }

        std::string Utf16ToUtf8Clean(const u16 *src, size_t maxChars)
        {
            std::string out;
            for (size_t i = 0; i < maxChars; ++i)
            {
                u32 cp = src[i];
                if (cp == 0)
                    break;
                if (cp == '\n' || cp == '\r' || cp == '\t')
                {
                    if (!out.empty() && out.back() != ' ')
                        out.push_back(' ');
                    continue;
                }
                // 3DS 固有ボタン記号 (PUA U+E000..U+F8FF) や制御文字が ? に化けるのを防止
                if (cp < 0x20 || (cp >= 0xE000 && cp <= 0xF8FF) || cp == 0xFEFF)
                    continue;
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < maxChars)
                {
                    u32 lo = src[i + 1];
                    if (lo >= 0xDC00 && lo <= 0xDFFF)
                    {
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                        ++i;
                    }
                }
                if (cp < 0x80)
                {
                    out.push_back((char)cp);
                }
                else if (cp < 0x800)
                {
                    out.push_back((char)(0xC0 | (cp >> 6)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
                else if (cp < 0x10000)
                {
                    out.push_back((char)(0xE0 | (cp >> 12)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
                else
                {
                    out.push_back((char)(0xF0 | (cp >> 18)));
                    out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
            }
            while (!out.empty() && out.back() == ' ')
                out.pop_back();
            return out;
        }

        // ExeFS の icon (SMDH) から日本語タイトル名を直接取得する（なければ英語スロット）
        std::string ReadSmdhTitleName(u64 tid, FS_MediaType media)
        {
            const u32 archiveData[4] = {(u32)(tid & 0xFFFFFFFFULL), (u32)(tid >> 32), (u32)media, 0};
            static const u32 fileData[5] = {0x00000000, 0x00000000, 0x00000002, 0x6E6F6369, 0x00000000};
            FS_Path archPath = {PATH_BINARY, sizeof(archiveData), archiveData};
            FS_Path filePath = {PATH_BINARY, sizeof(fileData), fileData};

            Handle h = 0;
            if (R_FAILED(FSUSER_OpenFileDirectly(&h, ARCHIVE_SAVEDATA_AND_CONTENT, archPath, filePath, FS_OPEN_READ, 0)))
                return "";

            // SMDH 先頭 0x08 + 2言語分 (0x400) を読む（lang 0=日本語, lang 1=英語）
            std::vector<u8> buf(0x08 + 0x200 * 2, 0);
            u32 readBytes = 0;
            Result rc = FSFILE_Read(h, &readBytes, 0, buf.data(), (u32)buf.size());
            FSFILE_Close(h);
            if (R_FAILED(rc) || readBytes < 0x08 + 0x200 || std::memcmp(buf.data(), "SMDH", 4) != 0)
                return "";

            // 日本語スロット (0) の短縮タイトル → 長いタイトル → 英語スロット (1) の順で採用
            const u16 *jpShort = reinterpret_cast<const u16 *>(buf.data() + 0x08);
            std::string name = Utf16ToUtf8Clean(jpShort, 64);
            if (!name.empty())
                return name;
            const u16 *jpLong = reinterpret_cast<const u16 *>(buf.data() + 0x08 + 0x80);
            name = Utf16ToUtf8Clean(jpLong, 128);
            if (!name.empty())
                return name;
            if (readBytes >= 0x08 + 0x400)
            {
                const u16 *enShort = reinterpret_cast<const u16 *>(buf.data() + 0x08 + 0x200);
                name = Utf16ToUtf8Clean(enShort, 64);
                if (!name.empty())
                    return name;
            }
            return "";
        }

        std::string ReadProductCode(u64 tid, FS_MediaType media)
        {
            char code[20] = {0};
            if (R_SUCCEEDED(AM_GetTitleProductCode(media, tid, code)))
            {
                std::string s(code);
                while (!s.empty() && (s.back() == ' ' || s.back() == '\0'))
                    s.pop_back();
                return s;
            }
            return "";
        }

        void ScanMedia(FS_MediaType media, std::set<u64> &apps, std::map<u32, u16> &patches)
        {
            u32 count = 0;
            if (R_FAILED(AM_GetTitleCount(media, &count)) || count == 0)
                return;
            if (count > 1024)
                count = 1024;
            std::vector<u64> tids(count, 0);
            u32 got = 0;
            if (R_FAILED(AM_GetTitleList(&got, media, count, tids.data())) || got == 0)
                return;
            tids.resize(got);

            std::vector<AM_TitleEntry> infos(got);
            bool hasInfo = R_SUCCEEDED(AM_GetTitleInfo(media, got, tids.data(), infos.data()));

            for (u32 i = 0; i < got; ++i)
            {
                const u64 tid = tids[i];
                const u32 hi = (u32)(tid >> 32);
                const u32 lo = (u32)(tid & 0xFFFFFFFFULL);
                if (hi == 0x00040000u)
                {
                    if (tid != BENRI_MGR_SELF_TID)
                        apps.insert(tid);
                }
                else if (hi == 0x0004000Eu)
                {
                    u16 ver = hasInfo ? infos[i].version : 0;
                    auto it = patches.find(lo);
                    if (it == patches.end() || ver > it->second)
                        patches[lo] = ver;
                }
            }
        }

        bool ParseHexTid16(const std::string &s, u64 &out)
        {
            if (s.size() != 16)
                return false;
            u64 v = 0;
            for (char c : s)
            {
                v <<= 4;
                if (c >= '0' && c <= '9')
                    v |= (u64)(c - '0');
                else if (c >= 'A' && c <= 'F')
                    v |= (u64)(c - 'A' + 10);
                else if (c >= 'a' && c <= 'f')
                    v |= (u64)(c - 'a' + 10);
                else
                    return false;
            }
            out = v;
            return true;
        }

        // /luma/plugins/<16桁ID>/ に既にフォルダがあるタイトルも拾う
        void ScanExistingPluginFolders(std::set<u64> &extraTids)
        {
            DIR *d = opendir("/luma/plugins");
            if (!d)
                return;
            while (struct dirent *ent = readdir(d))
            {
                u64 tid = 0;
                if (ParseHexTid16(ent->d_name, tid) && (tid >> 32) == 0x00040000ULL && tid != BENRI_MGR_SELF_TID)
                {
                    std::string p = std::string("/luma/plugins/") + ent->d_name;
                    if (!FindFirst3gxInDir(p).empty())
                        extraTids.insert(tid);
                }
            }
            closedir(d);
        }

        PluginFlavor Detect3gxFlavor(const std::string &path)
        {
            FILE *f = std::fopen(path.c_str(), "rb");
            if (!f)
                return PluginFlavor::Unknown;
            std::string buf(2048, '\0');
            size_t n = std::fread(buf.data(), 1, buf.size(), f);
            std::fclose(f);
            buf.resize(n);
            if (buf.find("benri analyzer plugin") != std::string::npos)
                return PluginFlavor::Analyzer;
            if (buf.find("benri default plugin") != std::string::npos)
                return PluginFlavor::Universal;
            if (buf.find("benri") != std::string::npos)
                return PluginFlavor::Dedicated;
            return PluginFlavor::Custom;
        }

        void PopulatePluginAndMenuState(TitleEntry &e, bool default3gxExists)
        {
            u64 sz = 0;
            e.hasMenuFile = FileInfo("/luma/plugins/benri/" + e.tidStr + ".txt", sz);

            const std::string dir = "/luma/plugins/" + e.tidStr;
            const std::string benriPath = dir + "/benri.3gx";
            u64 bSz = 0;
            if (FileInfo(benriPath, bSz))
            {
                e.state = PluginState::DedicatedBenri;
                e.dedicatedBytes = bSz;
                e.dedicatedFlavor = Detect3gxFlavor(benriPath);
            }
            else
            {
                std::string other = FindFirst3gxInDir(dir, "benri.3gx");
                if (!other.empty())
                {
                    e.state = PluginState::OtherPlugin;
                    e.otherPluginName = other;
                }
                else if (default3gxExists)
                {
                    e.state = PluginState::UsingDefault;
                }
                else
                {
                    e.state = PluginState::Disabled;
                }
            }
            e.stashedOtherName = FindFirst3gxInDir("/luma/plugins/benri_mgr/other_3gx/" + e.tidStr);
            ReadStartChoice(e.tidStr, e.startUiMode, e.startUiAsk);
        }
        struct CachedTitleMeta
        {
            std::string productCode;
            std::string smdhName;
            bool hasSmdh = false;
        };
        std::map<u64, CachedTitleMeta> gTitleMetaCache_;

        std::string ReadProductCodeCached(u64 tid, FS_MediaType media)
        {
            auto it = gTitleMetaCache_.find(tid);
            if (it != gTitleMetaCache_.end() && !it->second.productCode.empty())
                return it->second.productCode;
            std::string pc = ReadProductCode(tid, media);
            if (!pc.empty())
                gTitleMetaCache_[tid].productCode = pc;
            return pc;
        }

        std::string ReadSmdhTitleNameCached(u64 tid, FS_MediaType media)
        {
            auto it = gTitleMetaCache_.find(tid);
            if (it != gTitleMetaCache_.end() && it->second.hasSmdh)
                return it->second.smdhName;
            std::string nm = ReadSmdhTitleName(tid, media);
            auto &ent = gTitleMetaCache_[tid];
            ent.smdhName = nm;
            ent.hasSmdh = true;
            return nm;
        }
    }

    std::string FormatTid(u64 tid)
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)tid);
        return buf;
    }

    bool IsEmbeddedArTitle(u64 tid)
    {
        if (kEmbeddedArTidCount <= 0)
            return false;
        return std::binary_search(kEmbeddedArTids, kEmbeddedArTids + kEmbeddedArTidCount, tid);
    }

    void ScanSystemAndTitles(SystemStatus &outStatus, std::vector<TitleEntry> &outTitles, bool showProgress)
    {
        outStatus = SystemStatus{};
        outTitles.clear();

        if (showProgress)
            ui::RenderProgressCount("ソフト一覧を読み込み中", "本体・SD情報を確認中...", "Luma設定・空き容量を確認しています", 1, 100, "%", false);

        bool n3ds = false;
        if (R_SUCCEEDED(APT_CheckNew3DS(&n3ds)))
            outStatus.isNew3ds = n3ds;

        u32 wifi = 0;
        if (R_SUCCEEDED(ACU_GetWifiStatus(&wifi)))
            outStatus.wifiConnected = (wifi != 0);

        FS_ArchiveResource res{};
        if (R_SUCCEEDED(FSUSER_GetArchiveResource(&res, SYSTEM_MEDIATYPE_SD)))
            outStatus.sdFreeBytes = (u64)res.freeClusters * (u64)res.clusterSize;

        outStatus.default3gxExists = FileInfo("/luma/plugins/default.3gx", outStatus.default3gxBytes);
        if (outStatus.default3gxExists)
            outStatus.default3gxFlavor = Detect3gxFlavor("/luma/plugins/default.3gx");
        u64 dummySz = 0;
        outStatus.default3gxDisabledCopy = FileInfo("/luma/plugins/benri_mgr/disabled_default.3gx", dummySz);
        outStatus.fontInstalled = FileInfo("/luma/plugins/benri/font.bcfnt", dummySz);
        outStatus.installedPackVer = ReadSmallText("/luma/plugins/benri_mgr/installed_version.txt");
        outStatus.luma = ReadLumaConfig();

        if (showProgress)
            ui::RenderProgressCount("ソフト一覧を読み込み中", "導入済みタイトルを取得中...", "SD・カートリッジのタイトル一覧を取得しています", 5, 100, "%", false);

        std::set<u64> sdApps, cardApps, pluginFolderTids;
        std::map<u32, u16> patches;
        ScanMedia(MEDIATYPE_SD, sdApps, patches);
        ScanMedia(MEDIATYPE_GAME_CARD, cardApps, patches);
        ScanExistingPluginFolders(pluginFolderTids);
        outStatus.totalSdAppCount = (int)sdApps.size();

        std::set<u64> seenKnown;
        std::set<u64> extraTids;
        extraTids.insert(cardApps.begin(), cardApps.end());
        extraTids.insert(sdApps.begin(), sdApps.end());
        extraTids.insert(pluginFolderTids.begin(), pluginFolderTids.end());

        const size_t totalWork = (size_t)kKnownGameCount + extraTids.size();
        size_t doneWork = 0;

        // 1. 専用対応タイトル（games.json 登録済み）
        for (int i = 0; i < kKnownGameCount; ++i)
        {
            const KnownGame &kg = kKnownGames[i];
            seenKnown.insert(kg.tid);
            ++doneWork;
            if (showProgress)
            {
                if (ui::RenderProgressCount("ソフト一覧を読み込み中", kg.name, kg.tidStr, doneWork, totalWork ? totalWork : 1, "件", false))
                    break;
            }
            TitleEntry e{};
            e.tid = kg.tid;
            e.tidStr = kg.tidStr;
            e.name = kg.name;
            e.folderKey = kg.folderKey;
            e.dedicatedRelPath = kg.dedicatedRelPath;
            e.accent[0] = kg.accent[0];
            e.accent[1] = kg.accent[1];
            e.accent[2] = kg.accent[2];
            e.expectedPatchVer = kg.expectedPatchVer;
            e.knownSupported = true;
            e.hasEmbeddedAr = IsEmbeddedArTitle(kg.tid);
            e.onGameCard = cardApps.count(kg.tid) > 0;
            e.installed = e.onGameCard || (sdApps.count(kg.tid) > 0);
            if (e.installed)
            {
                ++outStatus.detectedKnownCount;
                if (e.hasEmbeddedAr)
                    ++outStatus.detectedEmbeddedArCount;
                e.productCode = ReadProductCodeCached(kg.tid, e.onGameCard ? MEDIATYPE_GAME_CARD : MEDIATYPE_SD);
            }
            auto pit = patches.find((u32)(kg.tid & 0xFFFFFFFFULL));
            if (pit != patches.end())
            {
                e.hasPatch = true;
                e.patchVer = pit->second;
            }
            PopulatePluginAndMenuState(e, outStatus.default3gxExists);
            outTitles.push_back(std::move(e));
        }

        // 2. 3GX 未登録タイトル（本体SD・カートリッジ・既存プラグインフォルダから全件検出）
        for (u64 tid : extraTids)
        {
            ++doneWork;
            if (seenKnown.count(tid))
                continue;
            TitleEntry e{};
            e.tid = tid;
            e.tidStr = FormatTid(tid);
            e.knownSupported = false;
            e.hasEmbeddedAr = IsEmbeddedArTitle(tid);
            e.onGameCard = cardApps.count(tid) > 0;
            e.installed = e.onGameCard || (sdApps.count(tid) > 0);

            if (showProgress)
            {
                if (ui::RenderProgressCount("ソフト一覧を読み込み中", "未登録ソフトを確認中...", e.tidStr, doneWork, totalWork ? totalWork : 1, "件", false))
                    break;
            }

            if (e.installed)
            {
                ++outStatus.detectedUnregisteredCount;
                if (e.hasEmbeddedAr)
                    ++outStatus.detectedEmbeddedArCount;
                FS_MediaType media = e.onGameCard ? MEDIATYPE_GAME_CARD : MEDIATYPE_SD;
                e.productCode = ReadProductCodeCached(tid, media);
                e.name = ReadSmdhTitleNameCached(tid, media);
            }
            if (e.name.empty())
            {
                if (!e.productCode.empty())
                    e.name = e.productCode + " (" + e.tidStr.substr(8) + ")";
                else
                    e.name = "未登録ソフト " + e.tidStr.substr(8);
            }

            // 未登録でも内蔵AR対応なら青緑アクセント、通常は落ち着いたブルーグレー
            if (e.hasEmbeddedAr)
            {
                e.accent[0] = 64;
                e.accent[1] = 196;
                e.accent[2] = 176;
            }
            else
            {
                e.accent[0] = 136;
                e.accent[1] = 152;
                e.accent[2] = 186;
            }

            auto pit = patches.find((u32)(tid & 0xFFFFFFFFULL));
            if (pit != patches.end())
            {
                e.hasPatch = true;
                e.patchVer = pit->second;
            }
            PopulatePluginAndMenuState(e, outStatus.default3gxExists);
            outTitles.push_back(std::move(e));
        }

        // 並び順:
        // 1) 本体導入済みの専用対応タイトル
        // 2) 本体導入済みの未登録タイトル（内蔵AR対応・個別配置ありを優先）
        // 3) 既存プラグインフォルダのみ検出した未登録タイトル
        // 4) 本体未検出の専用対応タイトル
        auto rank = [](const TitleEntry &e) -> int {
            if (e.installed && e.knownSupported)
                return 0;
            if (e.installed && !e.knownSupported && (e.hasEmbeddedAr || e.state == PluginState::DedicatedBenri || e.state == PluginState::OtherPlugin))
                return 1;
            if (e.installed && !e.knownSupported)
                return 2;
            if (!e.installed && !e.knownSupported)
                return 3;
            return 4;
        };
        std::stable_sort(outTitles.begin(), outTitles.end(), [&](const TitleEntry &a, const TitleEntry &b) {
            return rank(a) < rank(b);
        });
    }
}
