#include "updater.hpp"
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
        constexpr const char *kRepoPath = "/luma/plugins/benri_mgr/repo.txt";
        constexpr const char *kTokenPath = "/luma/plugins/benri_mgr/token.txt";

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

        std::string Trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return "";
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        std::string JoinPath(const std::string &base, const std::string &rel)
        {
            if (base.empty())
                return rel;
            if (base.back() == '/')
                return base + rel;
            return base + "/" + rel;
        }

        bool ReadWholeFile(const std::string &path, std::string &out)
        {
            FILE *f = std::fopen(path.c_str(), "rb");
            if (!f)
                return false;
            out.clear();
            std::vector<char> buf(4096);
            while (size_t n = std::fread(buf.data(), 1, buf.size(), f))
                out.append(buf.data(), n);
            std::fclose(f);
            return true;
        }

        bool CopyFileVerified(const std::string &srcPath,
                              const std::string &dstPath,
                              const std::string &expectedSha,
                              u64 expectedSize,
                              const ProgressCb &cb,
                              std::string &errOut)
        {
            FILE *in = std::fopen(srcPath.c_str(), "rb");
            if (!in)
            {
                errOut = "元ファイルを開けません: " + srcPath;
                return false;
            }
            EnsureDirsForFile(dstPath);
            FILE *out = std::fopen(dstPath.c_str(), "wb");
            if (!out)
            {
                std::fclose(in);
                errOut = "書き込み先を開けません: " + dstPath;
                return false;
            }
            Sha256Stream sha;
            std::vector<u8> buf(32768);
            u64 done = 0;
            u64 lastCb = 0;
            bool ok = true;
            for (;;)
            {
                size_t n = std::fread(buf.data(), 1, buf.size(), in);
                if (n > 0)
                {
                    if (std::fwrite(buf.data(), 1, n, out) != n)
                    {
                        errOut = "SDカードへの書き込みに失敗しました";
                        ok = false;
                        break;
                    }
                    sha.Update(buf.data(), n);
                    done += n;
                    if (cb && (done - lastCb >= 65536 || done == expectedSize))
                    {
                        lastCb = done;
                        if (cb(done, expectedSize))
                        {
                            errOut = "ユーザーにより中止されました";
                            ok = false;
                            break;
                        }
                    }
                }
                if (n < buf.size())
                {
                    if (std::ferror(in))
                    {
                        errOut = "元ファイルの読み込みに失敗しました";
                        ok = false;
                    }
                    break;
                }
            }
            std::fclose(in);
            if (std::fflush(out) != 0)
                ok = false;
            if (std::fclose(out) != 0)
                ok = false;

            if (!ok)
            {
                std::remove(dstPath.c_str());
                return false;
            }
            if (expectedSize > 0 && done != expectedSize)
            {
                std::remove(dstPath.c_str());
                errOut = "ファイルサイズが一致しません";
                return false;
            }
            if (!expectedSha.empty())
            {
                std::string got = sha.FinalHex();
                if (got != expectedSha)
                {
                    std::remove(dstPath.c_str());
                    errOut = "SHA-256 検証に失敗しました（破損の恐れ）";
                    return false;
                }
            }
            return true;
        }
    }

    const ManifestFile *Manifest::FindDefault3gx() const
    {
        for (const auto &f : files)
            if (f.kind == "default")
                return &f;
        return nullptr;
    }

    const ManifestFile *Manifest::FindAnalyzer3gx() const
    {
        for (const auto &f : files)
            if (f.kind == "analyzer")
                return &f;
        return nullptr;
    }

    const ManifestFile *Manifest::FindDedicated3gx(const std::string &tidStr) const
    {
        for (const auto &f : files)
            if (f.kind == "title3gx" && f.target == tidStr)
                return &f;
        return nullptr;
    }

    const ManifestFile *Manifest::FindSelfCia() const
    {
        for (const auto &f : files)
            if (f.kind == "selfcia")
                return &f;
        return nullptr;
    }

    bool ParseManifestText(const std::string &text, PackSourceKind src, const std::string &baseLoc, Manifest &out)
    {
        out = Manifest{};
        out.source = src;
        out.baseLoc = baseLoc;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t nl = text.find('\n', pos);
            std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? text.size() : nl + 1;
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            if (line.compare(0, 5, "file\t") == 0)
            {
                std::vector<std::string> cols;
                size_t p = 5;
                while (true)
                {
                    size_t t = line.find('\t', p);
                    cols.push_back(t == std::string::npos ? line.substr(p) : line.substr(p, t - p));
                    if (t == std::string::npos)
                        break;
                    p = t + 1;
                }
                if (cols.size() >= 7)
                {
                    ManifestFile mf{};
                    mf.kind = cols[0];
                    mf.target = cols[1];
                    mf.sdPath = cols[2];
                    mf.relPath = cols[3];
                    mf.size = std::strtoull(cols[4].c_str(), nullptr, 10);
                    mf.sha256 = cols[5];
                    mf.label = cols[6];
                    out.files.push_back(std::move(mf));
                }
                continue;
            }
            size_t eq = line.find('=');
            if (eq != std::string::npos)
            {
                std::string k = Trim(line.substr(0, eq));
                std::string v = Trim(line.substr(eq + 1));
                if (k == "version")
                    out.version = v;
                else if (k == "built")
                    out.built = v;
                else if (k == "mode")
                    out.mode = v;
                else if (k == "app_version")
                    out.appVersion = v;
            }
        }
        return !out.files.empty();
    }

    bool LoadRomFsManifest(Manifest &out)
    {
        std::string txt;
        if (!ReadWholeFile("romfs:/pack/manifest.txt", txt))
            return false;
        return ParseManifestText(txt, PackSourceKind::RomFs, "romfs:/pack", out);
    }

    bool LoadSdPackManifest(Manifest &out)
    {
        std::string txt;
        if (!ReadWholeFile("/luma/plugins/benri_mgr/update/manifest.txt", txt))
            return false;
        return ParseManifestText(txt, PackSourceKind::SdPack, "/luma/plugins/benri_mgr/update", out);
    }

    bool LoadOnlineManifest(const std::string &baseUrl, Manifest &out, std::string &errOut)
    {
        std::string clean = Trim(baseUrl);
        while (!clean.empty() && clean.back() == '/')
            clean.pop_back();
        if (clean.compare(0, 7, "http://") != 0 && clean.compare(0, 8, "https://") != 0)
        {
            errOut = "更新元 URL が未設定か、http:// / https:// で始まっていません";
            return false;
        }
        // Google Drive 共有URL や manifest.txt 直リンクならそのまま取得、それ以外は /manifest.txt を付加
        bool isDirect = (clean.find("drive.google.com/") != std::string::npos ||
                         clean.find("drive.usercontent.google.com/") != std::string::npos ||
                         (clean.size() >= 12 && clean.compare(clean.size() - 12, 12, "manifest.txt") == 0));
        std::string manifestUrl = isDirect ? clean : (clean + "/manifest.txt");
        std::string txt;
        if (!net::GetText(manifestUrl, txt, errOut))
            return false;
        std::string baseForRel = clean;
        if (isDirect && clean.size() >= 13 && clean.compare(clean.size() - 13, 13, "/manifest.txt") == 0)
            baseForRel = clean.substr(0, clean.size() - 13);
        if (!ParseManifestText(txt, PackSourceKind::Online, baseForRel, out))
        {
            errOut = "manifest.txt の形式が正しくありません（Google Drive の場合はリンク共有設定を確認してください）";
            return false;
        }
        return true;
    }

    std::string LoadRepoUrl()
    {
        std::string s;
        if (!ReadWholeFile(kRepoPath, s))
            return "";
        size_t p = 0;
        while (p < s.size())
        {
            size_t nl = s.find('\n', p);
            std::string l = Trim(nl == std::string::npos ? s.substr(p) : s.substr(p, nl - p));
            p = (nl == std::string::npos) ? s.size() : nl + 1;
            if (!l.empty() && l[0] != '#')
                return l;
        }
        return "";
    }

    bool SaveRepoUrl(const std::string &url)
    {
        EnsureDirsForFile(kRepoPath);
        FILE *f = std::fopen(kRepoPath, "wb");
        if (!f)
            return false;
        std::string content = "# べんり3GX マネージャー 更新元URL（GitHub / Google Drive 共有URL / ローカルWi-Fi URL）\n" + Trim(url) + "\n";
        bool ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
        if (std::fclose(f) != 0)
            ok = false;
        return ok;
    }

    bool HasAuthToken()
    {
        std::string s;
        if (!ReadWholeFile(kTokenPath, s))
            return false;
        size_t p = 0;
        while (p < s.size())
        {
            size_t nl = s.find('\n', p);
            std::string l = Trim(nl == std::string::npos ? s.substr(p) : s.substr(p, nl - p));
            p = (nl == std::string::npos) ? s.size() : nl + 1;
            if (!l.empty() && l[0] != '#')
                return true;
        }
        return false;
    }

    bool SaveAuthToken(const std::string &token)
    {
        std::string t = Trim(token);
        if (t.empty())
        {
            std::remove(kTokenPath);
            return true;
        }
        EnsureDirsForFile(kTokenPath);
        FILE *f = std::fopen(kTokenPath, "wb");
        if (!f)
            return false;
        std::string content = "# GitHub 非公開リポジトリ用 Read-Only トークン\n" + t + "\n";
        bool ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
        if (std::fclose(f) != 0)
            ok = false;
        return ok;
    }

    bool FetchManifestFile(const Manifest &m,
                           const ManifestFile &mf,
                           const std::string &dstTmpPath,
                           const ProgressCb &cb,
                           std::string &errOut)
    {
        EnsureDirsForFile(dstTmpPath);
        if (m.source == PackSourceKind::RomFs || m.source == PackSourceKind::SdPack)
        {
            return CopyFileVerified(JoinPath(m.baseLoc, mf.relPath), dstTmpPath, mf.sha256, mf.size, cb, errOut);
        }
        // Online HTTP / HTTPS（relPath が http:// / https:// なら Google Drive 等の個別URLとして直接取得）
        std::string url = (mf.relPath.compare(0, 7, "http://") == 0 || mf.relPath.compare(0, 8, "https://") == 0)
                              ? mf.relPath
                              : JoinPath(m.baseLoc, mf.relPath);
        std::string gotSha;
        u64 gotSize = 0;
        if (!net::DownloadToFile(url, dstTmpPath, gotSha, gotSize, cb, errOut))
            return false;
        if (mf.size > 0 && gotSize != mf.size)
        {
            std::remove(dstTmpPath.c_str());
            errOut = "ダウンロードサイズが一致しません";
            return false;
        }
        if (!mf.sha256.empty() && gotSha != mf.sha256)
        {
            std::remove(dstTmpPath.c_str());
            errOut = "ダウンロード後の SHA-256 検証に失敗しました";
            return false;
        }
        return true;
    }

    bool IsUpToDateOnSd(const ManifestFile &mf)
    {
        struct stat st{};
        if (stat(mf.sdPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
            return false;
        if (mf.size > 0 && (u64)st.st_size != mf.size)
            return false;
        if (mf.sha256.empty())
            return true;
        std::string curSha;
        std::function<bool(u64, u64)> cb = nullptr;
        if ((u64)st.st_size >= 512 * 1024)
        {
            cb = [&](u64 done, u64 tot) -> bool {
                return ui::RenderProgress("SHA-256 照合中", mf.label, mf.sdPath, done, tot ? tot : (u64)st.st_size, true);
            };
        }
        if (!Sha256File(mf.sdPath, curSha, nullptr, cb))
            return false;
        return curSha == mf.sha256;
    }

    static u32 ReadLe32(const u8 *p)
    {
        return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
    }

    static u64 ReadLe64(const u8 *p)
    {
        return (u64)ReadLe32(p) | ((u64)ReadLe32(p + 4) << 32);
    }

    static u32 ReadBe32(const u8 *p)
    {
        return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
    }

    static u16 ReadBe16(const u8 *p)
    {
        return (u16)(((u16)p[0] << 8) | (u16)p[1]);
    }

    static u64 ReadBe64(const u8 *p)
    {
        return ((u64)ReadBe32(p) << 32) | (u64)ReadBe32(p + 4);
    }

    static u64 Align64(u64 v) { return (v + 63ULL) & ~63ULL; }

    bool InspectCiaFile(const std::string &ciaPath, CiaFileInfo &out, std::string &errOut)
    {
        out = CiaFileInfo{};
        out.path = ciaPath;
        size_t sl = ciaPath.rfind('/');
        out.fileName = (sl == std::string::npos) ? ciaPath : ciaPath.substr(sl + 1);

        struct stat st{};
        if (stat(ciaPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0x2100)
        {
            errOut = "CIA ファイルが見つからないか、サイズが小さすぎます";
            return false;
        }
        out.size = (u64)st.st_size;

        FILE *f = std::fopen(ciaPath.c_str(), "rb");
        if (!f)
        {
            errOut = "CIA ファイルを開けません";
            return false;
        }
        u8 hdr[0x20] = {0};
        if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr))
        {
            std::fclose(f);
            errOut = "CIA ヘッダの読み取りに失敗しました";
            return false;
        }
        u32 hdrSz = ReadLe32(hdr + 0x00);
        u32 certSz = ReadLe32(hdr + 0x08);
        u32 tikSz = ReadLe32(hdr + 0x0C);
        u32 tmdSz = ReadLe32(hdr + 0x10);
        u64 contentSz = ReadLe64(hdr + 0x18);
        if (hdrSz != 0x2020 || certSz == 0 || tikSz == 0 || tmdSz < 0x100 || contentSz == 0)
        {
            std::fclose(f);
            errOut = "有効な 3DS CIA ヘッダではありません";
            return false;
        }
        u64 offTmd = Align64(hdrSz) + Align64(certSz) + Align64(tikSz);
        u64 offContent = offTmd + Align64(tmdSz);
        if (offContent > out.size || contentSz > out.size - offContent)
        {
            std::fclose(f);
            errOut = "CIA ファイルが途中で切れています（再ダウンロードが必要）";
            return false;
        }

        u8 sigBuf[4] = {0};
        if (std::fseek(f, (long)offTmd, SEEK_SET) != 0 || std::fread(sigBuf, 1, 4, f) != 4)
        {
            std::fclose(f);
            errOut = "CIA の TMD 読み取りに失敗しました";
            return false;
        }
        u32 sigType = ReadBe32(sigBuf);
        u32 sigHdrLen = 0;
        if (sigType == 0x010003)
            sigHdrLen = 0x240;
        else if (sigType == 0x010004)
            sigHdrLen = 0x140;
        else if (sigType == 0x010005)
            sigHdrLen = 0x80;
        else
        {
            std::fclose(f);
            errOut = "不明な TMD 署名形式です";
            return false;
        }
        if (sigHdrLen + 0x60 > tmdSz)
        {
            std::fclose(f);
            errOut = "TMD サイズが不正です";
            return false;
        }
        u8 tmdHead[0x60] = {0};
        if (std::fseek(f, (long)(offTmd + sigHdrLen), SEEK_SET) != 0 ||
            std::fread(tmdHead, 1, sizeof(tmdHead), f) != sizeof(tmdHead))
        {
            std::fclose(f);
            errOut = "TMD ヘッダの読み取りに失敗しました";
            return false;
        }
        std::fclose(f);

        out.titleId = ReadBe64(tmdHead + 0x4C);
        out.titleVer = ReadBe16(tmdHead + 0x5C);
        char tidBuf[24];
        std::snprintf(tidBuf, sizeof(tidBuf), "%016llX", (unsigned long long)out.titleId);
        out.tidStr = tidBuf;
        out.isSelf = (out.titleId == kSelfTitleId);
        out.valid = true;
        return true;
    }

    std::vector<CiaFileInfo> ScanLocalCiaFiles()
    {
        static const char *kDirs[] = {
            "/luma/plugins/benri_mgr",
            "/luma/plugins/benri_mgr/update",
            "/luma/plugins/benri_mgr/update/files",
            "/cias",
            "/downloads",
            "/3ds",
            "/",
        };
        std::vector<CiaFileInfo> out;
        std::set<std::string> seen;
        constexpr size_t kMaxFound = 64;

        for (const char *dirPath : kDirs)
        {
            if (out.size() >= kMaxFound)
                break;
            DIR *d = opendir(dirPath);
            if (!d)
                continue;
            while (struct dirent *ent = readdir(d))
            {
                if (out.size() >= kMaxFound)
                    break;
                std::string nm = ent->d_name;
                if (nm == "." || nm == ".." || nm.size() < 5)
                    continue;
                std::string low = nm;
                for (char &c : low)
                    if (c >= 'A' && c <= 'Z')
                        c = (char)(c - 'A' + 'a');
                if (low.compare(low.size() - 4, 4, ".cia") != 0)
                    continue;
                std::string full = (std::strcmp(dirPath, "/") == 0) ? ("/" + nm) : (std::string(dirPath) + "/" + nm);
                if (seen.count(full))
                    continue;
                seen.insert(full);

                CiaFileInfo info{};
                std::string dummyErr;
                if (InspectCiaFile(full, info, dummyErr))
                    out.push_back(std::move(info));
            }
            closedir(d);
        }

        std::sort(out.begin(), out.end(), [](const CiaFileInfo &a, const CiaFileInfo &b) {
            if (a.isSelf != b.isSelf)
                return a.isSelf > b.isSelf;
            return a.path < b.path;
        });
        return out;
    }

    bool InstallSelfCia(const std::string &ciaPath, const ProgressCb &cb, std::string &errOut)
    {
        CiaFileInfo info{};
        if (!InspectCiaFile(ciaPath, info, errOut))
            return false;
        const u64 totalSize = info.size;

        // インストール前に SD 空き容量を確認（途中失敗防止）
        FS_ArchiveResource res{};
        if (R_SUCCEEDED(FSUSER_GetArchiveResource(&res, SYSTEM_MEDIATYPE_SD)))
        {
            u64 freeBytes = (u64)res.freeClusters * (u64)res.clusterSize;
            if (freeBytes < totalSize + 2ULL * 1024ULL * 1024ULL)
            {
                char eb[128];
                std::snprintf(eb, sizeof(eb), "SD カードの空き容量が不足しています（必要: 約 %.1f MB / 空き: %.1f MB）",
                              (double)(totalSize + 2ULL * 1024ULL * 1024ULL) / 1048576.0,
                              (double)freeBytes / 1048576.0);
                errOut = eb;
                return false;
            }
        }

        FILE *f = std::fopen(ciaPath.c_str(), "rb");
        if (!f)
        {
            errOut = "CIA ファイルを開けません";
            return false;
        }

        Handle ciaHandle = 0;
        Result rc = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
        if (R_FAILED(rc))
        {
            std::fclose(f);
            char eb[64];
            std::snprintf(eb, sizeof(eb), "CIA インストール開始に失敗しました (%08lX)", (unsigned long)rc);
            errOut = eb;
            return false;
        }

        std::vector<u8> buf(65536);
        u64 offset = 0;
        bool ok = true;
        while (offset < totalSize)
        {
            size_t rd = std::fread(buf.data(), 1, buf.size(), f);
            if (rd == 0)
            {
                ok = false;
                errOut = "CIA 読み込みが途中で終わりました";
                break;
            }
            u32 written = 0;
            rc = FSFILE_Write(ciaHandle, &written, offset, buf.data(), (u32)rd, 0);
            if (R_FAILED(rc) || written != rd)
            {
                ok = false;
                char eb[64];
                std::snprintf(eb, sizeof(eb), "CIA 書き込みエラー (%08lX)", (unsigned long)rc);
                errOut = eb;
                break;
            }
            offset += written;
            if (cb && cb(offset, totalSize))
            {
                ok = false;
                errOut = "ユーザーにより中止されました";
                break;
            }
        }
        std::fclose(f);

        if (!ok)
        {
            AM_CancelCIAInstall(ciaHandle);
            return false;
        }
        rc = AM_FinishCiaInstall(ciaHandle);
        if (R_FAILED(rc))
        {
            AM_CancelCIAInstall(ciaHandle);
            char eb[64];
            std::snprintf(eb, sizeof(eb), "CIA 完了処理に失敗しました (%08lX)", (unsigned long)rc);
            errOut = eb;
            return false;
        }
        return true;
    }
}
