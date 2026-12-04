#include "plugin_ops.hpp"
#include "config_luma.hpp"
#include "sha256.hpp"
#include "ui_gfx.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <set>
#include <sys/stat.h>

namespace benri_mgr
{
    namespace
    {
        constexpr const char *kMgrRoot = "/luma/plugins/benri_mgr";
        constexpr const char *kLogPath = "/luma/plugins/benri_mgr/manager.log";
        constexpr const char *kVerPath = "/luma/plugins/benri_mgr/installed_version.txt";
        constexpr const char *kDisabledDef = "/luma/plugins/benri_mgr/disabled_default.3gx";
        constexpr const char *kDefault3gx = "/luma/plugins/default.3gx";
        constexpr const char *kBackupDir = "/luma/plugins/benri_mgr/backup/last";
        constexpr const char *kRestoreList = "/luma/plugins/benri_mgr/backup/last/restore_list.txt";
        constexpr const char *kBackupMeta = "/luma/plugins/benri_mgr/backup/last/meta.txt";
        constexpr const char *kLiveUiPath = "/luma/plugins/benri/live_ui.txt";
        constexpr const char *kCustomDir = "/luma/plugins/benri_mgr/custom";

        bool FileExists(const std::string &p)
        {
            struct stat st{};
            return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
        }

        void EnsureDirsForFile(const std::string &path)
        {
            for (size_t i = 1; i < path.size(); ++i)
            {
                if (path[i] == '/')
                {
                    std::string sub = path.substr(0, i);
                    mkdir(sub.c_str(), 0777);
                }
            }
        }

        void EnsureDir(const std::string &dir)
        {
            EnsureDirsForFile(dir + "/x");
        }

        bool CopyFileRaw(const std::string &src, const std::string &dst, bool showProgress = true)
        {
            struct stat st{};
            u64 totalSz = (stat(src.c_str(), &st) == 0 && S_ISREG(st.st_mode)) ? (u64)st.st_size : 0;
            FILE *in = std::fopen(src.c_str(), "rb");
            if (!in)
                return false;
            EnsureDirsForFile(dst);
            FILE *out = std::fopen(dst.c_str(), "wb");
            if (!out)
            {
                std::fclose(in);
                return false;
            }
            std::vector<u8> buf(32768);
            u64 done = 0;
            bool ok = true;
            while (size_t n = std::fread(buf.data(), 1, buf.size(), in))
            {
                if (std::fwrite(buf.data(), 1, n, out) != n)
                {
                    ok = false;
                    break;
                }
                done += n;
                if (showProgress && totalSz >= 256 * 1024)
                {
                    if (ui::RenderProgress("ファイルをコピー・退避中", dst, src, done, totalSz, false))
                    {
                        ok = false;
                        break;
                    }
                }
            }
            std::fclose(in);
            if (std::fflush(out) != 0)
                ok = false;
            if (std::fclose(out) != 0)
                ok = false;
            if (!ok)
                std::remove(dst.c_str());
            return ok;
        }

        void ClearDirFiles(const std::string &dir)
        {
            DIR *d = opendir(dir.c_str());
            if (!d)
                return;
            while (struct dirent *e = readdir(d))
            {
                if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0)
                    continue;
                std::string p = dir + "/" + e->d_name;
                std::remove(p.c_str());
            }
            closedir(d);
        }

        bool WriteSmallText(const std::string &path, const std::string &txt)
        {
            EnsureDirsForFile(path);
            std::string tmp = path + ".tmp";
            FILE *f = std::fopen(tmp.c_str(), "wb");
            if (!f)
                return false;
            bool ok = std::fwrite(txt.data(), 1, txt.size(), f) == txt.size();
            if (std::fflush(f) != 0)
                ok = false;
            if (std::fclose(f) != 0)
                ok = false;
            if (!ok)
            {
                std::remove(tmp.c_str());
                return false;
            }
            std::remove(path.c_str());
            return std::rename(tmp.c_str(), path.c_str()) == 0;
        }

        // 1回の操作単位で元の状態を記録し、失敗時やユーザー指示で完全復元できるようにする
        class BackupTx
        {
        public:
            bool Begin(const std::string &label)
            {
                EnsureDir(kBackupDir);
                ClearDirFiles(kBackupDir);
                label_ = label;
                idx_ = 0;
                recorded_.clear();
                entries_.clear();
                WriteSmallText(kBackupMeta, label + "\n");
                return true;
            }

            void RecordBeforeTouch(const std::string &sdPath)
            {
                if (recorded_.count(sdPath))
                    return;
                recorded_.insert(sdPath);
                if (FileExists(sdPath))
                {
                    char name[32];
                    std::snprintf(name, sizeof(name), "f_%04d.bak", ++idx_);
                    std::string bakPath = std::string(kBackupDir) + "/" + name;
                    if (CopyFileRaw(sdPath, bakPath))
                        entries_.push_back("RESTORE\t" + sdPath + "\t" + name);
                }
                else
                {
                    entries_.push_back("DELETE\t" + sdPath + "\t-");
                }
            }

            void CommitManifest()
            {
                std::string body;
                for (const std::string &e : entries_)
                    body += e + "\n";
                WriteSmallText(kRestoreList, body);
            }

            int Count() const { return (int)entries_.size(); }

        private:
            std::string label_;
            int idx_ = 0;
            std::set<std::string> recorded_;
            std::vector<std::string> entries_;
        };

        // タイトルフォルダにある他作 .3gx をすべて other_3gx/<TID>/ へ安全退避する
        int StashOther3gxInTitle(const std::string &tidStr, BackupTx &tx)
        {
            std::string dir = "/luma/plugins/" + tidStr;
            DIR *d = opendir(dir.c_str());
            if (!d)
                return 0;
            std::vector<std::string> others;
            while (struct dirent *ent = readdir(d))
            {
                std::string nm = ent->d_name;
                std::string low = nm;
                for (char &c : low)
                    if (c >= 'A' && c <= 'Z')
                        c = (char)(c - 'A' + 'a');
                if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".3gx") == 0 && low != "benri.3gx")
                    others.push_back(nm);
            }
            closedir(d);

            int moved = 0;
            for (const std::string &nm : others)
            {
                std::string src = dir + "/" + nm;
                std::string dst = "/luma/plugins/benri_mgr/other_3gx/" + tidStr + "/" + nm;
                tx.RecordBeforeTouch(src);
                tx.RecordBeforeTouch(dst);
                if (CopyFileRaw(src, dst))
                {
                    std::remove(src.c_str());
                    ++moved;
                    AppendLog("他作3GX退避: " + src + " -> " + dst);
                }
            }
            return moved;
        }

        bool AtomicInstallEntry(const Manifest &pack,
                                const ManifestFile &mf,
                                BackupTx &tx,
                                const std::string &uiTitle,
                                int curIdx,
                                int totalCount,
                                std::string &errOut)
        {
            if (IsProtectedUserPath(mf.sdPath))
            {
                // 安全二重ガード：ユーザー記録パスは絶対に上書きしない
                return true;
            }
            EnsureDirsForFile(mf.sdPath);
            std::string tmpPath = mf.sdPath + ".tmp";
            char stepBuf[160];
            int overallPct = (totalCount > 0) ? ((curIdx * 100) / totalCount) : 100;
            std::snprintf(stepBuf, sizeof(stepBuf), "全体 %d%% (%d/%d件) %s", overallPct, curIdx, totalCount, mf.label.c_str());
            std::string stepStr(stepBuf);
            auto cb = [&](u64 done, u64 total) -> bool {
                return ui::RenderProgress(uiTitle, stepStr, mf.sdPath, done, total ? total : mf.size, true);
            };
            if (!FetchManifestFile(pack, mf, tmpPath, cb, errOut))
            {
                std::remove(tmpPath.c_str());
                return false;
            }
            tx.RecordBeforeTouch(mf.sdPath);
            std::remove(mf.sdPath.c_str());
            if (std::rename(tmpPath.c_str(), mf.sdPath.c_str()) != 0)
            {
                std::remove(tmpPath.c_str());
                errOut = "ファイルの置き換えに失敗しました: " + mf.sdPath;
                return false;
            }
            return true;
        }
    }

    void AppendLog(const std::string &msg)
    {
        EnsureDirsForFile(kLogPath);
        FILE *f = std::fopen(kLogPath, "ab");
        if (!f)
            return;
        std::string line = msg + "\n";
        std::fwrite(line.data(), 1, line.size(), f);
        std::fclose(f);
    }

    std::vector<std::string> ReadRecentLog(size_t maxLines)
    {
        std::vector<std::string> all;
        FILE *f = std::fopen(kLogPath, "rb");
        if (!f)
            return all;
        char buf[256];
        while (std::fgets(buf, sizeof(buf), f))
        {
            std::string s(buf);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
                s.pop_back();
            if (!s.empty())
                all.push_back(std::move(s));
        }
        std::fclose(f);
        if (all.size() > maxLines)
            all.erase(all.begin(), all.end() - maxLines);
        return all;
    }

    bool IsProtectedUserPath(const std::string &sdPath)
    {
        const std::string prefix = "/luma/plugins/benri/";
        if (sdPath.compare(0, prefix.size(), prefix) != 0)
            return false;
        std::string rel = sdPath.substr(prefix.size());
        static const char *kProtected[] = {
            "savebackup", "asobi_", "found_", "memo_", "log.txt", "search", "kaiseki",
            "clear_backup_", "dev_", "shinuchi_dev.", "shinuchi_crash.", "chaos_", "theme.txt",
            "start_", "ban.txt", "waku_",
        };
        for (const char *p : kProtected)
        {
            size_t len = std::strlen(p);
            if (rel.compare(0, len, p) == 0)
                return true;
        }
        return false;
    }

    bool HasLastBackup(std::string &labelOut)
    {
        if (!FileExists(kRestoreList))
            return false;
        FILE *f = std::fopen(kBackupMeta, "rb");
        if (!f)
        {
            labelOut = "直前の操作";
            return true;
        }
        char buf[128] = {0};
        if (std::fgets(buf, sizeof(buf), f))
        {
            labelOut = buf;
            while (!labelOut.empty() && (labelOut.back() == '\r' || labelOut.back() == '\n'))
                labelOut.pop_back();
        }
        std::fclose(f);
        if (labelOut.empty())
            labelOut = "直前の操作";
        return true;
    }

    bool RestoreLastBackup(std::string &summaryOut, std::string &errOut)
    {
        FILE *f = std::fopen(kRestoreList, "rb");
        if (!f)
        {
            errOut = "復元できるバックアップが見つかりません";
            return false;
        }
        std::vector<std::string> lines;
        char buf[512];
        while (std::fgets(buf, sizeof(buf), f))
        {
            std::string s(buf);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
                s.pop_back();
            if (!s.empty())
                lines.push_back(std::move(s));
        }
        std::fclose(f);

        int restored = 0;
        int removed = 0;
        int failed = 0;
        for (size_t i = 0; i < lines.size(); ++i)
        {
            const std::string &l = lines[i];
            size_t t1 = l.find('\t');
            size_t t2 = (t1 == std::string::npos) ? std::string::npos : l.find('\t', t1 + 1);
            if (t1 == std::string::npos || t2 == std::string::npos)
                continue;
            std::string act = l.substr(0, t1);
            std::string dst = l.substr(t1 + 1, t2 - t1 - 1);
            std::string bak = l.substr(t2 + 1);
            ui::RenderProgressCount("バックアップから復元", "元に戻しています...", dst, i + 1, lines.size(), "件", false);
            if (act == "RESTORE")
            {
                std::string bakPath = std::string(kBackupDir) + "/" + bak;
                if (CopyFileRaw(bakPath, dst))
                    ++restored;
                else
                    ++failed;
            }
            else if (act == "DELETE")
            {
                if (FileExists(dst))
                {
                    if (std::remove(dst.c_str()) == 0)
                        ++removed;
                    else
                        ++failed;
                }
            }
        }
        char sb[160];
        std::snprintf(sb, sizeof(sb), "復元完了: %d 件を戻し、新規 %d 件を取り消しました（失敗 %d）", restored, removed, failed);
        summaryOut = sb;
        AppendLog(summaryOut);
        return failed == 0;
    }

    bool SetGlobalDefault3gxMode(Default3gxMode mode, const Manifest &pack, std::string &summaryOut, std::string &errOut)
    {
        BackupTx tx;
        if (mode == Default3gxMode::Off)
        {
            tx.Begin("個別管理モードへ切替（default.3gx 退避）");
            if (!FileExists(kDefault3gx))
            {
                summaryOut = "すでに個別管理モード（default.3gx なし）です。";
                return true;
            }
            tx.RecordBeforeTouch(kDefault3gx);
            tx.RecordBeforeTouch(kDisabledDef);
            if (!CopyFileRaw(kDefault3gx, kDisabledDef))
            {
                errOut = "default.3gx の退避に失敗しました";
                return false;
            }
            std::remove(kDefault3gx);
            tx.CommitManifest();
            summaryOut = "個別管理モードに切り替えました。\ndefault.3gx は安全に退避され、個別配置したソフトだけで動きます。";
            AppendLog("個別管理モードへ切替（default.3gx 退避）");
            return true;
        }

        const bool wantAnalyzer = (mode == Default3gxMode::Analyzer);
        const ManifestFile *srcMf = wantAnalyzer ? pack.FindAnalyzer3gx() : pack.FindDefault3gx();
        if (!srcMf && wantAnalyzer)
            srcMf = pack.FindDefault3gx();
        if (!srcMf)
        {
            errOut = wantAnalyzer ? "パック内に解析特化 3GX がありません" : "パック内に汎用 AR 統合版 3GX がありません";
            return false;
        }

        tx.Begin(wantAnalyzer ? "共通 default.3gx を解析特化へ切替" : "共通 default.3gx を汎用AR統合版へ切替");
        std::vector<const ManifestFile *> queue;
        queue.push_back(srcMf);
        for (const auto &f : pack.files)
        {
            if (f.kind == "common" && !IsUpToDateOnSd(f))
                queue.push_back(&f);
        }
        for (size_t i = 0; i < queue.size(); ++i)
        {
            if (!AtomicInstallEntry(pack, *queue[i], tx,
                                    wantAnalyzer ? "解析特化 default.3gx 導入" : "汎用AR default.3gx 導入",
                                    (int)i + 1, (int)queue.size(), errOut))
            {
                tx.CommitManifest();
                std::string rs, re;
                RestoreLastBackup(rs, re);
                return false;
            }
        }
        if (FileExists(kDisabledDef))
        {
            tx.RecordBeforeTouch(kDisabledDef);
            std::remove(kDisabledDef);
        }
        tx.CommitManifest();
        if (wantAnalyzer)
        {
            summaryOut = "共通 default.3gx を『解析特化 3GX（軽量 約0.8MB）』に切り替えました。\n妖怪ウォッチ以外のソフトで高速サーチ・ポインタ追跡・HUD監視が軽快に動きます。";
            AppendLog("default.3gx -> 解析特化3GX 切替完了");
        }
        else
        {
            summaryOut = "共通 default.3gx を『汎用AR統合版（635本内蔵チート）』に切り替えました。\n未登録ソフトでも既成 AR チート・便利パッドが使えます。";
            AppendLog("default.3gx -> 汎用AR統合版 切替完了");
        }
        return true;
    }

    bool ToggleGlobalDefault3gx(bool enable, const Manifest &pack, std::string &summaryOut, std::string &errOut)
    {
        return SetGlobalDefault3gxMode(enable ? Default3gxMode::Analyzer : Default3gxMode::Off, pack, summaryOut, errOut);
    }

    bool ApplyTitleOptimization(const TitleEntry &t, TitleOptMode mode, const Manifest &pack, std::string &summaryOut, std::string &errOut)
    {
        BackupTx tx;
        tx.Begin(t.name + " の最適化変更");
        const std::string titleDir = "/luma/plugins/" + t.tidStr;
        const std::string benriPath = titleDir + "/benri.3gx";

        if (mode == TitleOptMode::Dedicated)
        {
            const ManifestFile *ded = pack.FindDedicated3gx(t.tidStr);
            if (!ded)
            {
                errOut = "このタイトルの専用軽量版は現在のパックに含まれていません。\n（全部入りCIAまたはオンライン更新パックを使用してください）";
                return false;
            }
            int stashed = StashOther3gxInTitle(t.tidStr, tx);
            std::vector<const ManifestFile *> queue;
            queue.push_back(ded);
            for (const auto &f : pack.files)
            {
                if (f.kind == "titledata" && f.target == t.tidStr && !IsUpToDateOnSd(f))
                    queue.push_back(&f);
                else if (f.kind == "common" && !IsUpToDateOnSd(f))
                    queue.push_back(&f);
            }
            for (size_t i = 0; i < queue.size(); ++i)
            {
                if (!AtomicInstallEntry(pack, *queue[i], tx, t.name + " 専用最適化", (int)i + 1, (int)queue.size(), errOut))
                {
                    tx.CommitManifest();
                    std::string dummyS, dummyE;
                    RestoreLastBackup(dummyS, dummyE);
                    return false;
                }
            }
            tx.CommitManifest();
            char sb[220];
            std::snprintf(sb, sizeof(sb), "%s を専用軽量版に最適化しました（%u KB）。%s",
                          t.name.c_str(), (unsigned)(ded->size / 1024),
                          stashed ? "\n元の他作3GXは安全に退避しました。" : "");
            summaryOut = sb;
            AppendLog("専用最適化: " + t.tidStr + " (" + t.name + ")");
            return true;
        }
        else if (mode == TitleOptMode::InstallAnalyzerDedicated)
        {
            const ManifestFile *an = pack.FindAnalyzer3gx();
            if (!an)
            {
                errOut = "パック内に解析特化 3GX が含まれていません";
                return false;
            }
            int stashed = StashOther3gxInTitle(t.tidStr, tx);
            ManifestFile targetCopy = *an;
            targetCopy.sdPath = benriPath;
            targetCopy.label = "解析特化3GX個別配置（" + t.name + "）";

            std::vector<ManifestFile> queue;
            queue.push_back(targetCopy);
            for (const auto &f : pack.files)
            {
                if (f.kind == "common" && !IsUpToDateOnSd(f))
                    queue.push_back(f);
            }
            for (size_t i = 0; i < queue.size(); ++i)
            {
                if (!AtomicInstallEntry(pack, queue[i], tx, t.name + " 解析特化3GX配置", (int)i + 1, (int)queue.size(), errOut))
                {
                    tx.CommitManifest();
                    std::string dummyS, dummyE;
                    RestoreLastBackup(dummyS, dummyE);
                    return false;
                }
            }
            tx.CommitManifest();
            char sb[260];
            std::snprintf(sb, sizeof(sb),
                          "%s に解析特化 3GX を個別配置しました（%u KB）。\nメモリ探索・ポインタ追跡・HUD監視・逆アセンブルが軽快に動きます。%s",
                          t.name.c_str(), (unsigned)(an->size / 1024),
                          stashed ? "\n元の他作3GXは安全に退避しました。" : "");
            summaryOut = sb;
            AppendLog("解析特化個別配置: " + t.tidStr + " (" + t.name + ")");
            return true;
        }
        else if (mode == TitleOptMode::InstallUniversalDedicated)
        {
            const ManifestFile *df = pack.FindDefault3gx();
            if (!df)
            {
                errOut = "パック内に汎用 3GX（default.3gx）がありません";
                return false;
            }
            int stashed = StashOther3gxInTitle(t.tidStr, tx);
            ManifestFile targetCopy = *df;
            targetCopy.sdPath = benriPath;
            targetCopy.label = "汎用3GX個別配置（" + t.name + "）";

            std::vector<ManifestFile> queue;
            queue.push_back(targetCopy);
            for (const auto &f : pack.files)
            {
                if (f.kind == "common" && !IsUpToDateOnSd(f))
                    queue.push_back(f);
            }
            for (size_t i = 0; i < queue.size(); ++i)
            {
                if (!AtomicInstallEntry(pack, queue[i], tx, t.name + " 汎用3GX個別配置", (int)i + 1, (int)queue.size(), errOut))
                {
                    tx.CommitManifest();
                    std::string dummyS, dummyE;
                    RestoreLastBackup(dummyS, dummyE);
                    return false;
                }
            }
            tx.CommitManifest();
            char sb[260];
            std::snprintf(sb, sizeof(sb),
                          "%s に汎用3GXを個別配置しました（%u KB）。\n個別管理モード中でも、このタイトルでべんり3GX（汎用AR・サーチ・便利パッド）が使えます。%s",
                          t.name.c_str(), (unsigned)(df->size / 1024),
                          stashed ? "\n元の他作3GXは安全に退避しました。" : "");
            summaryOut = sb;
            AppendLog("汎用個別配置: " + t.tidStr + " (" + t.name + ")");
            return true;
        }
        else if (mode == TitleOptMode::UseDefault)
        {
            int stashed = StashOther3gxInTitle(t.tidStr, tx);
            if (FileExists(benriPath))
            {
                tx.RecordBeforeTouch(benriPath);
                std::remove(benriPath.c_str());
            }
            // default.3gx が無ければパックまたは退避から配置
            if (!FileExists(kDefault3gx))
            {
                if (FileExists(kDisabledDef))
                {
                    tx.RecordBeforeTouch(kDefault3gx);
                    tx.RecordBeforeTouch(kDisabledDef);
                    CopyFileRaw(kDisabledDef, kDefault3gx);
                    std::remove(kDisabledDef);
                }
                else if (const ManifestFile *df = pack.FindDefault3gx())
                {
                    if (!AtomicInstallEntry(pack, *df, tx, "統合版 default.3gx 配置", 1, 1, errOut))
                    {
                        tx.CommitManifest();
                        return false;
                    }
                }
            }
            // 必須データ・タイトル表も未導入なら同期
            std::vector<const ManifestFile *> need;
            for (const auto &f : pack.files)
                if ((f.kind == "common" || (f.kind == "titledata" && f.target == t.tidStr)) && !IsUpToDateOnSd(f))
                    need.push_back(&f);
            for (size_t i = 0; i < need.size(); ++i)
                AtomicInstallEntry(pack, *need[i], tx, "データ同期", (int)i + 1, (int)need.size(), errOut);

            tx.CommitManifest();
            summaryOut = t.name + " を統合版（default.3gx）で使うように設定しました。" +
                         (stashed ? "\n元の他作3GXは安全に退避しました。" : "");
            AppendLog("統合版切替: " + t.tidStr);
            return true;
        }
        else if (mode == TitleOptMode::Disable)
        {
            if (FileExists(benriPath))
            {
                tx.RecordBeforeTouch(benriPath);
                std::remove(benriPath.c_str());
            }
            tx.CommitManifest();
            if (FileExists(kDefault3gx))
            {
                summaryOut = t.name + " の専用3GXを外しました。\n注意: 現在 default.3gx が有効なため、完全オフにするにはホームで「個別管理モード」へ切り替えてください。";
            }
            else
            {
                summaryOut = t.name + " の 3GX を無効にしました（完全オフ）。";
            }
            AppendLog("タイトル無効化: " + t.tidStr);
            return true;
        }
        else // RestoreOther
        {
            std::string stashDir = "/luma/plugins/benri_mgr/other_3gx/" + t.tidStr;
            if (t.stashedOtherName.empty())
            {
                errOut = "退避されている他作 3GX がありません";
                return false;
            }
            std::string src = stashDir + "/" + t.stashedOtherName;
            std::string dst = titleDir + "/" + t.stashedOtherName;
            if (FileExists(benriPath))
            {
                tx.RecordBeforeTouch(benriPath);
                std::remove(benriPath.c_str());
            }
            tx.RecordBeforeTouch(dst);
            tx.RecordBeforeTouch(src);
            if (!CopyFileRaw(src, dst))
            {
                errOut = "退避していた他作 3GX の復元に失敗しました";
                return false;
            }
            std::remove(src.c_str());
            tx.CommitManifest();
            summaryOut = t.name + " に元の他作 3GX（" + t.stashedOtherName + "）を復元しました。";
            AppendLog("他作3GX復元: " + t.tidStr + "/" + t.stashedOtherName);
            return true;
        }
    }

    bool AutoOptimizeAll(const SystemStatus &st,
                         const std::vector<TitleEntry> &titles,
                         const Manifest &pack,
                         bool preferDedicated,
                         Default3gxMode defaultMode,
                         std::string &summaryOut,
                         std::string &errOut)
    {
        BackupTx tx;
        tx.Begin("おまかせ一括導入・最適化 (" + pack.version + ")");

        std::vector<const ManifestFile *> queue;
        int dedicatedPlanned = 0;
        int stashedOthers = 0;

        // 1. 共通必須データ（フォント・辞書・共通表）
        const size_t totalCheck = pack.files.size() + 1;
        size_t checkedIdx = 0;
        for (const auto &f : pack.files)
        {
            if (f.kind != "common")
                continue;
            if (ui::RenderProgressCount("導入ファイルを照合中", f.label, f.sdPath, ++checkedIdx, totalCheck, "件", true))
            {
                errOut = "ユーザーにより中止されました";
                return false;
            }
            if (!IsUpToDateOnSd(f))
                queue.push_back(&f);
        }

        // 2. 共通 default.3gx（妖怪ウォッチ以外のソフト向け: 既定は軽量な解析特化3GX）
        const bool keepDefault3gx = (defaultMode != Default3gxMode::Off);
        if (keepDefault3gx)
        {
            const ManifestFile *df = (defaultMode == Default3gxMode::Analyzer && pack.FindAnalyzer3gx())
                                         ? pack.FindAnalyzer3gx()
                                         : pack.FindDefault3gx();
            if (df)
            {
                if (ui::RenderProgressCount("導入ファイルを照合中", df->label, df->sdPath, ++checkedIdx, totalCheck, "件", true))
                {
                    errOut = "ユーザーにより中止されました";
                    return false;
                }
                if (!IsUpToDateOnSd(*df))
                    queue.push_back(df);
            }
        }
        else if (FileExists(kDefault3gx))
        {
            tx.RecordBeforeTouch(kDefault3gx);
            tx.RecordBeforeTouch(kDisabledDef);
            CopyFileRaw(kDefault3gx, kDisabledDef);
            std::remove(kDefault3gx);
        }

        // 3. 本体から検出した対応タイトルごとに最適化
        std::set<std::string> installedTids;
        for (const auto &t : titles)
        {
            if (!t.installed)
                continue;
            installedTids.insert(t.tidStr);
            if (preferDedicated)
            {
                if (const ManifestFile *ded = pack.FindDedicated3gx(t.tidStr))
                {
                    if (ui::RenderProgressCount("導入ファイルを照合中", ded->label, ded->sdPath, ++checkedIdx, totalCheck, "件", true))
                    {
                        errOut = "ユーザーにより中止されました";
                        return false;
                    }
                    stashedOthers += StashOther3gxInTitle(t.tidStr, tx);
                    if (!IsUpToDateOnSd(*ded))
                        queue.push_back(ded);
                    ++dedicatedPlanned;
                }
            }
        }

        // 4. タイトル別データ表（検出タイトル優先、なければ全対応分）
        for (const auto &f : pack.files)
        {
            if (f.kind != "titledata")
                continue;
            if (!installedTids.empty() && !installedTids.count(f.target) && !keepDefault3gx)
                continue;
            if (ui::RenderProgressCount("導入ファイルを照合中", f.label, f.sdPath, ++checkedIdx, totalCheck, "件", true))
            {
                errOut = "ユーザーにより中止されました";
                return false;
            }
            if (!IsUpToDateOnSd(f))
                queue.push_back(&f);
        }

        int applied = 0;
        for (size_t i = 0; i < queue.size(); ++i)
        {
            if (!AtomicInstallEntry(pack, *queue[i], tx, "おまかせ導入・最適化", (int)i + 1, (int)queue.size(), errOut))
            {
                tx.CommitManifest();
                std::string rs, re;
                RestoreLastBackup(rs, re);
                return false;
            }
            ++applied;
        }

        // 5. Luma3DS のプラグインローダー設定を有効化
        bool lumaChanged = false;
        if (!st.luma.pluginLoaderEnabled)
        {
            std::string lerr;
            if (SetLumaPluginLoader(true, lerr))
                lumaChanged = true;
        }

        // 6. Old 3DS なら軽量描画 (draw.cached=1) を初期設定として最適化
        bool old3dsTuned = false;
        if (!st.isNew3ds && !FileExists(kLiveUiPath))
        {
            LiveUiSettings lcfg = LoadLiveUiSettings();
            lcfg.cachedDraw = true;
            if (SaveLiveUiSettings(lcfg))
                old3dsTuned = true;
        }

        WriteSmallText(kVerPath, pack.version + "\n");
        tx.CommitManifest();

        char sb[380];
        std::snprintf(sb, sizeof(sb),
                      "最適化完了！ (版: %s)\n"
                      "更新・導入: %d ファイル / 専用軽量化: %d タイトル\n"
                      "%s%s%s",
                      pack.version.c_str(), applied, dedicatedPlanned,
                      stashedOthers ? "※他作3GXを安全退避しました。\n" : "",
                      lumaChanged ? "※Lumaのプラグインローダーを有効化（再起動で反映）。\n" : "",
                      old3dsTuned ? "※Old 3DS 向けに軽量描画をオンにしました。" : "すべて SHA-256 検証済みです。");
        summaryOut = sb;
        AppendLog("おまかせ最適化完了: " + pack.version + " applied=" + std::to_string(applied));
        return true;
    }

    bool ApplyDifferentialUpdate(const SystemStatus &st,
                                 const std::vector<TitleEntry> &titles,
                                 const Manifest &pack,
                                 bool includeDedicatedForInstalled,
                                 std::string &summaryOut,
                                 std::string &errOut)
    {
        BackupTx tx;
        tx.Begin("差分更新 (" + pack.version + ")");

        std::vector<const ManifestFile *> queue;
        int skipped = 0;
        size_t checkDone = 0;
        const size_t checkTotal = pack.files.size() + 1;
        bool checkCancelled = false;

        auto consider = [&](const ManifestFile &mf) {
            if (checkCancelled)
                return;
            if (ui::RenderProgressCount("差分ファイルを照合中", mf.label, mf.sdPath, ++checkDone, checkTotal, "件", true))
            {
                checkCancelled = true;
                return;
            }
            if (IsUpToDateOnSd(mf))
                ++skipped;
            else
                queue.push_back(&mf);
        };

        // 1. 共通データ
        for (const auto &f : pack.files)
            if (f.kind == "common")
                consider(f);

        // 2. default.3gx（現在使っている種別＝解析特化 / 汎用AR を維持したまま新版へ追従）
        if (st.default3gxExists || !st.default3gxDisabledCopy)
        {
            const bool useAnalyzer = (st.default3gxFlavor == PluginFlavor::Analyzer) ||
                                     (!st.default3gxExists && pack.FindAnalyzer3gx() != nullptr);
            const ManifestFile *df = (useAnalyzer && pack.FindAnalyzer3gx()) ? pack.FindAnalyzer3gx() : pack.FindDefault3gx();
            if (df)
                consider(*df);
        }

        // 3. 専用版・個別配置の解析特化/汎用AR版（既に個別配置中 or 導入済み専用タイトル）
        std::set<std::string> installedTids;
        std::vector<ManifestFile> extraCopies;
        const ManifestFile *defMf = pack.FindDefault3gx();
        const ManifestFile *anMf = pack.FindAnalyzer3gx();
        for (const auto &t : titles)
        {
            if (t.installed)
                installedTids.insert(t.tidStr);
            bool needDed = (t.state == PluginState::DedicatedBenri) || (includeDedicatedForInstalled && t.installed && t.knownSupported);
            if (needDed)
            {
                if (t.state == PluginState::DedicatedBenri && t.dedicatedFlavor == PluginFlavor::Analyzer && anMf)
                {
                    ManifestFile mf = *anMf;
                    mf.sdPath = "/luma/plugins/" + t.tidStr + "/benri.3gx";
                    mf.label = "解析特化3GX個別更新（" + t.name + "）";
                    extraCopies.push_back(std::move(mf));
                }
                else if (const ManifestFile *ded = pack.FindDedicated3gx(t.tidStr))
                {
                    consider(*ded);
                }
                else if (!t.knownSupported && t.state == PluginState::DedicatedBenri && defMf)
                {
                    // 未登録タイトルに個別配置されている汎用 benri.3gx も新版へ追従
                    ManifestFile mf = *defMf;
                    mf.sdPath = "/luma/plugins/" + t.tidStr + "/benri.3gx";
                    mf.label = "汎用AR3GX個別更新（" + t.name + "）";
                    extraCopies.push_back(std::move(mf));
                }
            }
        }
        for (const auto &ec : extraCopies)
            consider(ec);

        // 4. タイトルデータ
        for (const auto &f : pack.files)
        {
            if (f.kind == "titledata")
            {
                if (st.default3gxExists || installedTids.count(f.target) || FileExists(f.sdPath))
                    consider(f);
            }
        }

        if (checkCancelled)
        {
            errOut = "ユーザーにより中止されました";
            return false;
        }
        if (queue.empty())
        {
            WriteSmallText(kVerPath, pack.version + "\n");
            summaryOut = "すでに最新の状態です！（" + std::to_string(skipped) + " ファイルすべて SHA-256 一致）";
            return true;
        }

        for (size_t i = 0; i < queue.size(); ++i)
        {
            if (!AtomicInstallEntry(pack, *queue[i], tx, "差分更新を適用中", (int)i + 1, (int)queue.size(), errOut))
            {
                tx.CommitManifest();
                std::string rs, re;
                RestoreLastBackup(rs, re);
                return false;
            }
        }

        WriteSmallText(kVerPath, pack.version + "\n");
        tx.CommitManifest();

        char sb[240];
        std::snprintf(sb, sizeof(sb), "差分更新が完了しました！ (版: %s)\n更新: %u ファイル / 最新のため省略: %d ファイル\n前の状態はバックアップ済みです。",
                      pack.version.c_str(), (unsigned)queue.size(), skipped);
        summaryOut = sb;
        AppendLog("差分更新完了: " + pack.version + " updated=" + std::to_string(queue.size()));
        return true;
    }

    bool CleanupUnusedDedicated(const std::vector<TitleEntry> &titles, std::string &summaryOut)
    {
        BackupTx tx;
        tx.Begin("未導入タイトルの専用3GX整理");
        int freedCount = 0;
        u64 freedBytes = 0;
        for (const auto &t : titles)
        {
            if (!t.installed && t.state == PluginState::DedicatedBenri)
            {
                std::string p = "/luma/plugins/" + t.tidStr + "/benri.3gx";
                tx.RecordBeforeTouch(p);
                if (std::remove(p.c_str()) == 0)
                {
                    ++freedCount;
                    freedBytes += t.dedicatedBytes;
                }
            }
        }
        tx.CommitManifest();
        if (freedCount == 0)
        {
            summaryOut = "整理対象の不要な専用3GXはありませんでした。";
        }
        else
        {
            char sb[180];
            std::snprintf(sb, sizeof(sb), "本体にないタイトルの専用3GXを %d 件整理しました（約 %llu KB 節約）。\nバックアップから戻すこともできます。",
                          freedCount, (unsigned long long)(freedBytes / 1024));
            summaryOut = sb;
            AppendLog(summaryOut);
        }
        return true;
    }

    bool SaveTitleStartConfig(const std::string &tidStr, int uiMode, int uiAsk)
    {
        std::string p = "/luma/plugins/benri/start_" + tidStr + ".txt";
        if (uiMode < 0 && uiAsk < 0)
        {
            std::remove(p.c_str());
            return true;
        }
        int m = (uiMode < 0) ? 0 : (uiMode ? 1 : 0);
        int a = (uiAsk < 0) ? 1 : (uiAsk ? 1 : 0);
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "# べんり3GX マネージャーで設定（ui=0 CTRPF / 1 便利パッド, ui.ask=1 毎回聞く / 0 固定）\n"
                      "ui=%d\nui.ask=%d\n",
                      m, a);
        return WriteSmallText(p, buf);
    }

    LiveUiSettings LoadLiveUiSettings()
    {
        LiveUiSettings cfg{};
        FILE *f = std::fopen(kLiveUiPath, "rb");
        if (!f)
            return cfg;
        char line[256];
        while (std::fgets(line, sizeof(line), f))
        {
            std::string s(line);
            while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' '))
                s.pop_back();
            if (s.compare(0, 12, "draw.cached=") == 0)
                cfg.cachedDraw = std::atoi(s.c_str() + 12) != 0;
            else if (s.compare(0, 5, "font=") == 0)
                cfg.gameFont = std::atoi(s.c_str() + 5) != 0;
            else if (s.compare(0, std::strlen("型="), "型=") == 0)
                cfg.kata = s.substr(std::strlen("型="));
            else if (s.compare(0, 5, "kata=") == 0)
                cfg.kata = s.substr(5);
        }
        std::fclose(f);
        return cfg;
    }

    bool SaveLiveUiSettings(const LiveUiSettings &cfg)
    {
        std::vector<std::string> keep;
        if (FILE *f = std::fopen(kLiveUiPath, "rb"))
        {
            char line[256];
            while (std::fgets(line, sizeof(line), f))
            {
                std::string s(line);
                while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
                    s.pop_back();
                if (s.compare(0, 12, "draw.cached=") == 0 ||
                    s.compare(0, 5, "font=") == 0 ||
                    s.compare(0, std::strlen("型="), "型=") == 0 ||
                    s.compare(0, 5, "kata=") == 0)
                    continue;
                keep.push_back(std::move(s));
            }
            std::fclose(f);
        }
        std::string out;
        for (const auto &l : keep)
            out += l + "\n";
        out += std::string("draw.cached=") + (cfg.cachedDraw ? "1" : "0") + "\n";
        out += std::string("font=") + (cfg.gameFont ? "1" : "0") + "\n";
        if (!cfg.kata.empty())
            out += "型=" + cfg.kata + "\n";
        return WriteSmallText(kLiveUiPath, out);
    }

    VerifyReport VerifyInstalledAgainstPack(const Manifest &pack, const std::vector<TitleEntry> &titles)
    {
        VerifyReport rep{};
        std::set<std::string> dedicatedTids;
        for (const auto &t : titles)
            if (t.state == PluginState::DedicatedBenri)
                dedicatedTids.insert(t.tidStr);

        // 現在の default.3gx が解析特化か汎用ARかを判定して対応側のみ照合
        bool defIsAnalyzer = false;
        if (FileExists(kDefault3gx))
        {
            if (FILE *fp = std::fopen(kDefault3gx, "rb"))
            {
                std::string hdr(2048, '\0');
                size_t nr = std::fread(hdr.data(), 1, hdr.size(), fp);
                std::fclose(fp);
                hdr.resize(nr);
                defIsAnalyzer = (hdr.find("benri analyzer plugin") != std::string::npos);
            }
        }

        std::vector<std::string> issues;
        for (size_t i = 0; i < pack.files.size(); ++i)
        {
            const auto &mf = pack.files[i];
            if (mf.kind == "selfcia")
                continue;
            if (mf.kind == "title3gx" && !dedicatedTids.count(mf.target))
                continue;
            if (mf.kind == "default")
            {
                if (!FileExists(kDefault3gx) && FileExists(kDisabledDef))
                    continue;
                if (defIsAnalyzer)
                    continue;
            }
            if (mf.kind == "analyzer")
            {
                if (!FileExists(kDefault3gx) || !defIsAnalyzer)
                    continue;
            }
            if (ui::RenderProgressCount("整合性診断（SHA-256）", mf.label, mf.sdPath, i + 1, pack.files.size(), "件", true))
            {
                issues.push_back("途中で中止しました");
                break;
            }
            if (!FileExists(mf.sdPath))
            {
                ++rep.missing;
                if (issues.size() < 6)
                    issues.push_back("欠損: " + mf.label);
            }
            else if (IsUpToDateOnSd(mf))
            {
                ++rep.matched;
            }
            else
            {
                ++rep.outdated;
                if (issues.size() < 6)
                    issues.push_back("差分: " + mf.label);
            }
        }
        char hd[160];
        std::snprintf(hd, sizeof(hd), "一致: %d / 旧版・差分: %d / 欠損: %d", rep.matched, rep.outdated, rep.missing);
        rep.detail = hd;
        for (const auto &is : issues)
            rep.detail += "\n・" + is;
        return rep;
    }

    std::vector<std::string> ListCustom3gxFiles()
    {
        EnsureDir(kCustomDir);
        std::vector<std::string> out;
        DIR *d = opendir(kCustomDir);
        if (!d)
            return out;
        while (struct dirent *ent = readdir(d))
        {
            std::string nm = ent->d_name;
            std::string low = nm;
            for (char &c : low)
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
            if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".3gx") == 0)
                out.push_back(nm);
        }
        closedir(d);
        std::sort(out.begin(), out.end());
        return out;
    }

    bool InstallCustom3gxForTitle(const TitleEntry &t, const std::string &customFileName, std::string &summaryOut, std::string &errOut)
    {
        std::string src = std::string(kCustomDir) + "/" + customFileName;
        if (!FileExists(src))
        {
            errOut = "カスタム 3GX が見つかりません: " + src;
            return false;
        }
        BackupTx tx;
        tx.Begin(t.name + " へカスタム3GX導入 (" + customFileName + ")");
        const std::string titleDir = "/luma/plugins/" + t.tidStr;
        const std::string benriPath = titleDir + "/benri.3gx";
        int stashed = StashOther3gxInTitle(t.tidStr, tx);
        if (FileExists(benriPath))
        {
            tx.RecordBeforeTouch(benriPath);
            std::remove(benriPath.c_str());
        }
        std::string dst = titleDir + "/" + customFileName;
        tx.RecordBeforeTouch(dst);
        if (!CopyFileRaw(src, dst))
        {
            tx.CommitManifest();
            errOut = "カスタム 3GX のコピーに失敗しました（SD 容量を確認してください）";
            return false;
        }
        tx.CommitManifest();
        summaryOut = t.name + " に " + customFileName + " を導入しました。\n配置先: " + dst +
                     (stashed ? "\n元の他作3GXは安全に退避しました。" : "");
        AppendLog("カスタム3GX導入: " + dst);
        return true;
    }

    bool CreateMenuTemplateForTitle(const TitleEntry &t, std::string &summaryOut, std::string &errOut)
    {
        std::string path = "/luma/plugins/benri/" + t.tidStr + ".txt";
        if (FileExists(path))
        {
            struct stat st{};
            stat(path.c_str(), &st);
            char sb[240];
            std::snprintf(sb, sizeof(sb),
                          "すでにこのタイトル用のメニュー表があります（上書きしません）。\n%s\nサイズ: %llu バイト",
                          path.c_str(), (unsigned long long)st.st_size);
            summaryOut = sb;
            return true;
        }
        char verLine[96];
        if (t.hasPatch)
            std::snprintf(verLine, sizeof(verLine), "# 検出した更新データ版数: v%u （必要なら下の行の # を外す）\n# @version %u\n", (unsigned)t.patchVer, (unsigned)t.patchVer);
        else
            std::snprintf(verLine, sizeof(verLine), "# 更新データ版数: 未検出（版で分けるときは @version <番号>）\n");

        std::string body =
            "# べんり3GX タイトル別メニュー表（自動生成ひな型）\n"
            "# タイトル: " + t.name + "\n"
            "# タイトルID: " + t.tidStr + (t.productCode.empty() ? "" : (" (" + t.productCode + ")")) + "\n" +
            std::string(verLine) +
            "# 書き方: [フォルダ] / * 常時チート | 説明 / ! 1回だけ | 説明 / = 数値入力 | 説明 | 32 | 番地 | 最小 | 最大\n"
            "\n"
            "[カスタム項目]\n"
            "# 例（# を外して番地と値を書き換えて使います）:\n"
            "# ! お金を最大にする | 1回だけ書き込む例\n"
            "# 08000000 000F423F\n"
            "# = 数値エディタ例 | 好きな数を入れる | 32 | 08000000 | 0 | 999999\n";

        if (!WriteSmallText(path, body))
        {
            errOut = "メニュー表ひな型の作成に失敗しました: " + path;
            return false;
        }
        summaryOut = "メニュー表のひな型を作成しました！\n" + path + "\n\nPC でこのファイルにチートや数値エディタを書き足すと、3GX を作り直さず即反映されます。";
        AppendLog("メニュー表ひな型作成: " + path);
        return true;
    }
}
