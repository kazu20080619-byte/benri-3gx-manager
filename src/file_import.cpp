#include "file_import.hpp"
#include "config_luma.hpp"
#include "plugin_ops.hpp"
#include "sha256.hpp"
#include "ui_gfx.hpp"
#include <algorithm>
#include <cctype>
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
        constexpr const char *kImportDir = "/luma/plugins/benri_mgr/import";
        constexpr const char *kCustomDir = "/luma/plugins/benri_mgr/custom";

        bool FileExists(const std::string &p)
        {
            struct stat st{};
            return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
        }

        u64 FileSizeOf(const std::string &p)
        {
            struct stat st{};
            if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode))
                return (u64)st.st_size;
            return 0;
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

        std::string Lower(std::string s)
        {
            for (char &c : s)
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
            return s;
        }

        std::string Upper(std::string s)
        {
            for (char &c : s)
                if (c >= 'a' && c <= 'z')
                    c = (char)(c - 'a' + 'A');
            return s;
        }

        std::string Trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return "";
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        u32 ReadLE32(const u8 *p)
        {
            return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
        }

        u64 ReadLE64(const u8 *p)
        {
            return (u64)ReadLE32(p) | ((u64)ReadLE32(p + 4) << 32);
        }

        u32 ReadBE32(const u8 *p)
        {
            return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
        }

        u64 ReadBE64(const u8 *p)
        {
            return ((u64)ReadBE32(p) << 32) | (u64)ReadBE32(p + 4);
        }

        bool IsHexChar(char c)
        {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
        }

        u64 ParseHex64(const std::string &s)
        {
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
            }
            return v;
        }

        // 文字列中から 16桁タイトルID (00040000XXXXXXXX / 0004000EXXXXXXXX) を抽出
        bool ExtractTid16FromString(const std::string &s, u64 &outTid)
        {
            if (s.size() < 16)
                return false;
            std::string u = Upper(s);
            for (size_t i = 0; i + 16 <= u.size(); ++i)
            {
                if (u.compare(i, 8, "00040000") == 0 || u.compare(i, 8, "0004000E") == 0)
                {
                    bool allHex = true;
                    for (size_t k = 8; k < 16; ++k)
                    {
                        if (!IsHexChar(u[i + k]))
                        {
                            allHex = false;
                            break;
                        }
                    }
                    if (!allHex)
                        continue;
                    if (i > 0 && IsHexChar(u[i - 1]))
                        continue;
                    if (i + 16 < u.size() && IsHexChar(u[i + 16]))
                        continue;
                    u64 raw = ParseHex64(u.substr(i, 16));
                    // 更新データ ID (0004000E) が書かれていた場合は本体 ID (00040000) へ正規化
                    outTid = 0x0004000000000000ULL | (raw & 0xFFFFFFFFULL);
                    return true;
                }
            }
            return false;
        }

        // 文字列中から 8桁下位ID (00XXXXXX) を抽出（既知 or 本体導入済みタイトルに一致するときのみ採用）
        bool ExtractLowTid8Match(const std::string &s, const std::vector<TitleEntry> &titles, u64 &outTid)
        {
            if (s.size() < 8)
                return false;
            std::string u = Upper(s);
            for (size_t i = 0; i + 8 <= u.size(); ++i)
            {
                if (u[i] != '0' || u[i + 1] != '0')
                    continue;
                bool allHex = true;
                for (size_t k = 0; k < 8; ++k)
                {
                    if (!IsHexChar(u[i + k]))
                    {
                        allHex = false;
                        break;
                    }
                }
                if (!allHex)
                    continue;
                if (i > 0 && IsHexChar(u[i - 1]))
                    continue;
                if (i + 8 < u.size() && IsHexChar(u[i + 8]))
                    continue;
                u64 cand = 0x0004000000000000ULL | ParseHex64(u.substr(i, 8));
                for (const auto &t : titles)
                {
                    if (t.tid == cand)
                    {
                        outTid = cand;
                        return true;
                    }
                }
            }
            return false;
        }

        // 製品コード (CTR-P-XXXX / 4文字コード) またはゲーム名キーワードと本体ソフトを照合
        bool MatchByCodeOrName(const std::string &haystack, const std::vector<TitleEntry> &titles, u64 &outTid, std::string &reasonOut)
        {
            std::string up = Upper(haystack);

            // 1. 製品コード (例: CTR-P-BYWJ, CTR-P-EK2A) の完全一致
            for (const auto &t : titles)
            {
                if (t.productCode.size() >= 10 && up.find(Upper(t.productCode)) != std::string::npos)
                {
                    outTid = t.tid;
                    reasonOut = "製品コード(" + t.productCode + ")から自動特定";
                    return true;
                }
            }

            // 2. 本体に入っている全ゲームの日本語 SMDH 名・既知ゲーム名での一致（長い名前優先）
            size_t bestLen = 0;
            u64 bestTid = 0;
            for (const auto &t : titles)
            {
                if (t.name.size() < 4)
                    continue;
                if (haystack.find(t.name) != std::string::npos && t.name.size() > bestLen)
                {
                    bestLen = t.name.size();
                    bestTid = t.tid;
                }
            }
            if (bestTid != 0)
            {
                outTid = bestTid;
                reasonOut = "ソフト名照合から自動特定";
                return true;
            }

            // 3. よく使われる日本語略称・シリーズキーワード照合（正しい正本IDのみ）
            struct Alias
            {
                const char *kw;
                u64 tid;
            };
            static const Alias kAliases[] = {
                {"真打", 0x0004000000155100ULL},
                {"shinuchi", 0x0004000000155100ULL},
                {"元祖", 0x000400000012F900ULL},
                {"ganso", 0x000400000012F900ULL},
                {"本家", 0x000400000012F800ULL},
                {"honke", 0x000400000012F800ULL},
                {"赤猫", 0x000400000016C600ULL},
                {"白犬", 0x000400000016C700ULL},
                {"月兎組", 0x000400000016C600ULL},
                {"三国志", 0x000400000018B000ULL},
                {"sangokushi", 0x000400000018B000ULL},
                {"スキヤキ", 0x00040000001AF400ULL},
                {"sukiyaki", 0x00040000001AF400ULL},
                {"テンプラ", 0x0004000000191100ULL},
                {"tempura", 0x0004000000191100ULL},
                {"スシ", 0x0004000000191000ULL},
                {"sushi", 0x0004000000191000ULL},
                {"ソード", 0x00040000001C9400ULL},
                {"マグナム", 0x00040000001C9C00ULL},
                {"とび森", 0x0004000000086200ULL},
                {"とびだせ", 0x0004000000086200ULL},
                {"tobimori", 0x0004000000086200ULL},
                {"初代", 0x00040000000CF400ULL},
            };
            std::string low = Lower(haystack);
            for (const auto &a : kAliases)
            {
                if (haystack.find(a.kw) != std::string::npos || low.find(a.kw) != std::string::npos)
                {
                    outTid = a.tid;
                    reasonOut = std::string("キーワード(") + a.kw + ")から自動特定";
                    return true;
                }
            }
            return false;
        }

        std::string FindTitleName(u64 tid, const std::vector<TitleEntry> &titles)
        {
            for (const auto &t : titles)
                if (t.tid == tid)
                    return t.name;
            return "未登録ソフト (" + FormatTid(tid).substr(8) + ")";
        }

        // ---- 実物照合済み 3GX$0002 / 3GX$0001 バイナリヘッダ解析 ----
        void Inspect3gxFile(ImportCandidate &c, const std::vector<TitleEntry> &titles)
        {
            FILE *f = std::fopen(c.fullPath.c_str(), "rb");
            if (!f)
                return;
            u8 hdr[1024] = {0};
            size_t rd = std::fread(hdr, 1, sizeof(hdr), f);
            std::fclose(f);

            if (rd >= 0x90 && std::memcmp(hdr, "3GX$", 4) == 0)
            {
                u32 titleLen = ReadLE32(hdr + 0x18);
                u32 titleOff = ReadLE32(hdr + 0x1C);
                u32 authorLen = ReadLE32(hdr + 0x10);
                u32 authorOff = ReadLE32(hdr + 0x14);
                if (titleLen > 0 && titleLen < 120 && titleOff + titleLen <= rd)
                    c.metaTitle = std::string(reinterpret_cast<const char *>(hdr + titleOff), strnlen(reinterpret_cast<const char *>(hdr + titleOff), titleLen));
                if (authorLen > 0 && authorLen < 60 && authorOff + authorLen <= rd)
                {
                    std::string auth(reinterpret_cast<const char *>(hdr + authorOff), strnlen(reinterpret_cast<const char *>(hdr + authorOff), authorLen));
                    if (!auth.empty())
                        c.metaTitle += (c.metaTitle.empty() ? "" : " / ") + auth;
                }

                // 0x80: targets.count, 0x84: targets.titlesOffset (3GX$0002 実測確認済み)
                u32 tCount = ReadLE32(hdr + 0x80);
                u32 tOff = ReadLE32(hdr + 0x84);
                if (tCount > 0 && tCount <= 32 && tOff >= 0x88 && tOff + tCount * 4 <= rd)
                {
                    for (u32 i = 0; i < tCount; ++i)
                    {
                        u32 low = ReadLE32(hdr + tOff + i * 4);
                        if (low != 0)
                            c.detectedTids.push_back(0x0004000000000000ULL | (u64)low);
                    }
                    if (!c.detectedTids.empty())
                    {
                        c.detectedReason = "3GXヘッダ(Targets)から自動特定";
                        c.detectedTitleName = FindTitleName(c.detectedTids[0], titles);
                        return;
                    }
                }
                else if (tCount == 0)
                {
                    c.isUniversal3gx = true;
                }
            }

            // ヘッダに Targets がない場合はファイル名・ヘッダ文字列から特定を試みる
            u64 tid = 0;
            std::string reason;
            std::string probe = c.fileName + " " + c.metaTitle;
            if (ExtractTid16FromString(c.fullPath, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "パス/ファイル名の16桁IDから自動特定";
            }
            else if (ExtractLowTid8Match(probe, titles, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "ファイル名の下位8桁IDから自動特定";
            }
            else if (MatchByCodeOrName(probe, titles, tid, reason))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = reason;
            }
            else if (c.isUniversal3gx)
            {
                c.detectedReason = "汎用3GX（適用先を選ぶか default.3gx に配置可）";
            }
            else
            {
                c.detectedReason = "Title ID 未特定（適用時にソフト一覧から選択）";
            }
            if (!c.detectedTids.empty())
                c.detectedTitleName = FindTitleName(c.detectedTids[0], titles);
        }

        // ---- CIA バイナリから TMD Title ID を直接抽出 ----
        void InspectCiaFile(ImportCandidate &c, const std::vector<TitleEntry> &titles)
        {
            FILE *f = std::fopen(c.fullPath.c_str(), "rb");
            if (!f)
                return;
            u8 hdr[0x20] = {0};
            if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr))
            {
                std::fclose(f);
                return;
            }
            u32 hdrSz = ReadLE32(hdr + 0x00);
            u32 certSz = ReadLE32(hdr + 0x08);
            u32 tikSz = ReadLE32(hdr + 0x0C);
            u32 tmdSz = ReadLE32(hdr + 0x10);
            auto align64 = [](u32 x) { return (x + 63u) & ~63u; };
            if (hdrSz == 0x2020 && tmdSz >= 0x1A0)
            {
                u64 offTmd = (u64)align64(hdrSz) + align64(certSz) + align64(tikSz);
                if (std::fseek(f, (long)offTmd, SEEK_SET) == 0)
                {
                    u8 tmd[0x300] = {0};
                    size_t n = std::fread(tmd, 1, sizeof(tmd), f);
                    if (n >= 0x194)
                    {
                        u32 sigType = ReadBE32(tmd);
                        u32 sigLen = 0;
                        if (sigType == 0x010003)
                            sigLen = 0x240;
                        else if (sigType == 0x010004)
                            sigLen = 0x140;
                        else if (sigType == 0x010005)
                            sigLen = 0x80;
                        if (sigLen > 0 && sigLen + 0x54 <= n)
                        {
                            u64 tid = ReadBE64(tmd + sigLen + 0x4C);
                            if ((tid >> 32) == 0x00040000ULL || (tid >> 32) == 0x0004000EULL)
                            {
                                u64 appTid = 0x0004000000000000ULL | (tid & 0xFFFFFFFFULL);
                                c.detectedTids.push_back(appTid);
                                c.detectedReason = "CIAバイナリ(TMD)から自動特定";
                                c.detectedTitleName = FindTitleName(appTid, titles);
                            }
                        }
                    }
                }
            }
            std::fclose(f);
            if (c.detectedTids.empty())
                c.detectedReason = "CIAからTitle IDを読み取れませんでした";
        }

        // ---- .3ds (NCSD/CCI) バイナリから Media ID (Title ID) と製品コードを直接抽出 ----
        void Inspect3dsFile(ImportCandidate &c, const std::vector<TitleEntry> &titles)
        {
            FILE *f = std::fopen(c.fullPath.c_str(), "rb");
            if (!f)
                return;
            std::vector<u8> buf(0x1200, 0);
            size_t n = std::fread(buf.data(), 1, buf.size(), f);
            std::fclose(f);
            if (n >= 0x200 && std::memcmp(buf.data() + 0x100, "NCSD", 4) == 0)
            {
                u64 tid = ReadLE64(buf.data() + 0x108);
                if (tid != 0)
                {
                    u64 appTid = 0x0004000000000000ULL | (tid & 0xFFFFFFFFULL);
                    c.detectedTids.push_back(appTid);
                    c.detectedReason = ".3dsバイナリ(NCSD)から自動特定";
                    c.detectedTitleName = FindTitleName(appTid, titles);
                }
                if (n >= 0x1160 && std::memcmp(buf.data() + 0x1100, "NCCH", 4) == 0)
                {
                    char pcode[17] = {0};
                    std::memcpy(pcode, buf.data() + 0x1150, 16);
                    c.metaTitle = Trim(pcode);
                }
            }
            if (c.detectedTids.empty())
                c.detectedReason = ".3dsからTitle IDを読み取れませんでした";
        }

        // 通信妨害・他者攻撃系チートの見出し除外（プロジェクト安全ルール厳守）
        bool IsHarmfulCheatHeading(const std::string &text)
        {
            static const char *kHarm[] = {
                "害悪", "荒らし", "乗っ取", "キック", "追放", "追い出", "監禁",
                "奴ら削除", "チャット連打", "チャット連続", "全員ワープ", "全員脱出不可能",
                "NGワード", "ブロック貫通", "ブロック回避", "規制回避", "なりすまし",
                "強制気絶", "爆殺", "妖怪コピー", "強制的にコピー", "名前パクる", "名前コピー",
                "ツアー強制終了", "ストーカー",
            };
            if (text.find("対策") != std::string::npos)
                return false;
            for (const char *w : kHarm)
                if (text.find(w) != std::string::npos)
                    return true;
            return false;
        }

        bool IsHexCodeLine(const std::string &line, std::string &normOut)
        {
            std::string s = Trim(line);
            if (s.size() < 17)
                return false;
            for (int i = 0; i < 8; ++i)
                if (!IsHexChar(s[i]))
                    return false;
            size_t p = 8;
            if (s[p] != ' ' && s[p] != '\t')
                return false;
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t'))
                ++p;
            if (p + 8 > s.size())
                return false;
            for (size_t i = 0; i < 8; ++i)
                if (!IsHexChar(s[p + i]))
                    return false;
            // 後ろにゴミがなければOK（コメント # // 以降は無視）
            size_t tail = p + 8;
            while (tail < s.size() && (s[tail] == ' ' || s[tail] == '\t'))
                ++tail;
            if (tail < s.size() && s[tail] != '#' && !(s[tail] == '/' && tail + 1 < s.size() && s[tail + 1] == '/'))
                return false;
            normOut = Upper(s.substr(0, 8)) + " " + Upper(s.substr(p, 8));
            return true;
        }

        struct ArEntry
        {
            std::string folder;
            std::string name;
            std::string note;
            std::vector<std::string> codes;
        };

        // Gateway / ActionReplay 形式の .txt を解析
        void ParseArCheatText(const std::string &text, std::vector<ArEntry> &entriesOut, int &harmSkipped)
        {
            entriesOut.clear();
            harmSkipped = 0;
            std::string curFolder;
            ArEntry cur{};
            bool hasCur = false;

            auto flush = [&]() {
                if (hasCur && !cur.name.empty() && !cur.codes.empty())
                {
                    if (IsHarmfulCheatHeading(cur.folder + " " + cur.name + " " + cur.note))
                        ++harmSkipped;
                    else
                        entriesOut.push_back(cur);
                }
                cur = ArEntry{};
                hasCur = false;
            };

            size_t pos = 0;
            while (pos < text.size())
            {
                size_t nl = text.find('\n', pos);
                std::string raw = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? text.size() : nl + 1;
                if (pos == nl + 1 && raw.size() >= 3 && (u8)raw[0] == 0xEF && (u8)raw[1] == 0xBB && (u8)raw[2] == 0xBF)
                    raw = raw.substr(3);
                std::string s = Trim(raw);
                if (s.empty())
                {
                    flush();
                    continue;
                }
                if (s[0] == '#')
                    continue;
                if (s.size() >= 3 && s[0] == '[' && s[1] == '+' && s.back() == ']')
                {
                    flush();
                    curFolder = Trim(s.substr(2, s.size() - 3));
                    continue;
                }
                if (s == "[--]" || s == "[--SectionEnd--]")
                {
                    flush();
                    curFolder.clear();
                    continue;
                }
                if (s.size() >= 3 && s.front() == '[' && s.back() == ']')
                {
                    flush();
                    cur.folder = curFolder;
                    cur.name = Trim(s.substr(1, s.size() - 2));
                    // 制御文字・パイプ除去
                    for (char &ch : cur.name)
                        if (ch == '|' || ch == '\t')
                            ch = ' ';
                    hasCur = true;
                    continue;
                }
                if (hasCur && s.size() >= 2 && s.front() == '{' && s.back() == '}')
                {
                    cur.note = Trim(s.substr(1, s.size() - 2));
                    for (char &ch : cur.note)
                        if (ch == '|' || ch == '\t')
                            ch = ' ';
                    continue;
                }
                std::string codeNorm;
                if (hasCur && IsHexCodeLine(s, codeNorm))
                {
                    cur.codes.push_back(codeNorm);
                }
            }
            flush();
        }

        // ---- チート .txt の種別判定＆Title ID 5段階自動特定 ----
        void InspectTxtFile(ImportCandidate &c, const std::vector<TitleEntry> &titles)
        {
            FILE *f = std::fopen(c.fullPath.c_str(), "rb");
            if (!f)
                return;
            // 最大 512KB まで読み込み
            std::string body;
            std::vector<char> buf(4096);
            while (body.size() < 512 * 1024)
            {
                size_t n = std::fread(buf.data(), 1, buf.size(), f);
                if (n == 0)
                    break;
                body.append(buf.data(), n);
            }
            std::fclose(f);

            // べんり形式か AR 形式か判定
            bool isBenri = (body.find("@ptr ") != std::string::npos ||
                            body.find("@find ") != std::string::npos ||
                            body.find("@version ") != std::string::npos ||
                            body.find("\n* ") != std::string::npos ||
                            body.find("\n! ") != std::string::npos ||
                            body.find("\n= ") != std::string::npos ||
                            body.compare(0, 2, "* ") == 0 ||
                            body.compare(0, 2, "! ") == 0);
            if (isBenri)
            {
                c.kind = ImportFileKind::CheatTxtBenri;
                // 項目数をざっくり数える
                size_t p = 0;
                while (p < body.size())
                {
                    size_t nl = body.find('\n', p);
                    std::string l = Trim(nl == std::string::npos ? body.substr(p) : body.substr(p, nl - p));
                    p = (nl == std::string::npos) ? body.size() : nl + 1;
                    if (!l.empty() && (l[0] == '*' || l[0] == '!' || l[0] == '='))
                        ++c.cheatEntryCount;
                }
            }
            else
            {
                c.kind = ImportFileKind::CheatTxtAr;
                std::vector<ArEntry> ents;
                ParseArCheatText(body, ents, c.filteredHarmCount);
                c.cheatEntryCount = (int)ents.size();
            }

            // 5段階 Title ID 自動特定
            u64 tid = 0;
            std::string reason;
            std::string head = body.substr(0, std::min<size_t>(body.size(), 4096));

            if (ExtractTid16FromString(c.fullPath, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "パス/ファイル名の16桁IDから自動特定";
            }
            else if (ExtractTid16FromString(head, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "ファイル本文の16桁IDから自動特定";
            }
            else if (ExtractLowTid8Match(c.fileName + " " + head, titles, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "下位8桁IDから自動特定";
            }
            else if (MatchByCodeOrName(c.fileName + " " + head, titles, tid, reason))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = reason;
            }
            else
            {
                c.detectedReason = "Title ID 未特定（適用時にソフト一覧から選択）";
            }

            if (!c.detectedTids.empty())
                c.detectedTitleName = FindTitleName(c.detectedTids[0], titles);
        }

        void InspectPlgFile(ImportCandidate &c, const std::vector<TitleEntry> &titles)
        {
            u64 tid = 0;
            std::string reason;
            if (ExtractTid16FromString(c.fullPath, tid))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = "パス/ファイル名から特定（旧NTR形式・汎用3GXで代替可）";
            }
            else if (MatchByCodeOrName(c.fileName, titles, tid, reason))
            {
                c.detectedTids.push_back(tid);
                c.detectedReason = reason + "（旧NTR形式・汎用3GXで代替可）";
            }
            else
            {
                c.detectedReason = "旧NTR形式(.plg)はLuma3DSで直接読めません";
            }
            if (!c.detectedTids.empty())
                c.detectedTitleName = FindTitleName(c.detectedTids[0], titles);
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
                    if (ui::RenderProgress("ファイルをコピー中", dst, src, done, totalSz, false))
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

        bool WriteAtomic(const std::string &dst, const std::string &content)
        {
            EnsureDirsForFile(dst);
            std::string tmp = dst + ".tmp";
            FILE *f = std::fopen(tmp.c_str(), "wb");
            if (!f)
                return false;
            bool ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
            if (std::fflush(f) != 0)
                ok = false;
            if (std::fclose(f) != 0)
                ok = false;
            if (!ok)
            {
                std::remove(tmp.c_str());
                return false;
            }
            std::remove(dst.c_str());
            return std::rename(tmp.c_str(), dst.c_str()) == 0;
        }

        // 指定タイトル ID 用の /luma/plugins/<TID>/ フォルダを作り、3GX が未配置なら最適な 3GX を自動適用
        bool EnsureTitleFolderAnd3gx(u64 tid,
                                     const Manifest &pack,
                                     const std::vector<TitleEntry> &titles,
                                     bool forceDedicatedIfNone,
                                     std::string &noteOut,
                                     std::string &errOut)
        {
            std::string tidStr = FormatTid(tid);
            std::string titleDir = "/luma/plugins/" + tidStr;
            EnsureDir(titleDir);
            EnsureDir("/luma/plugins/benri");
            EnsureDir("/cheats");

            // すでに専用 / 個別 3GX があるか確認
            DIR *d = opendir(titleDir.c_str());
            bool hasAny3gx = false;
            if (d)
            {
                while (struct dirent *e = readdir(d))
                {
                    std::string low = Lower(e->d_name);
                    if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".3gx") == 0)
                    {
                        hasAny3gx = true;
                        break;
                    }
                }
                closedir(d);
            }

            if (hasAny3gx || !forceDedicatedIfNone)
            {
                noteOut = "フォルダ確認済み: " + titleDir;
                return true;
            }

            // 対象タイトルの情報を探す（未インストールソフトでも仮エントリを作って適用できる！）
            TitleEntry target{};
            target.tid = tid;
            target.tidStr = tidStr;
            target.name = FindTitleName(tid, titles);
            target.knownSupported = (pack.FindDedicated3gx(tidStr) != nullptr);
            target.hasDedicatedInPack = target.knownSupported;
            for (const auto &t : titles)
            {
                if (t.tid == tid)
                {
                    target = t;
                    break;
                }
            }

            std::string sum;
            TitleOptMode mode = target.hasDedicatedInPack ? TitleOptMode::Dedicated : TitleOptMode::InstallUniversalDedicated;
            if (!ApplyTitleOptimization(target, mode, pack, sum, errOut))
                return false;

            noteOut = target.hasDedicatedInPack
                          ? ("フォルダ生成＋専用軽量3GXを適用: " + titleDir + "/benri.3gx")
                          : ("フォルダ生成＋汎用3GXを個別適用: " + titleDir + "/benri.3gx");
            return true;
        }

        // Luma プラグインローダーが OFF なら自動で ON にする
        bool EnsureLumaLoaderEnabled()
        {
            LumaConfigStatus st = ReadLumaConfig();
            if (st.pluginLoaderEnabled)
                return false;
            std::string err;
            return SetLumaPluginLoader(true, err);
        }

        constexpr size_t kMaxImportCandidates = 256;

        bool ScanDirForImports(const std::string &dir,
                               bool allow3gx,
                               bool allowTxt,
                               bool allowCia3ds,
                               bool allowPlg,
                               std::set<std::string> &seenPaths,
                               const std::vector<TitleEntry> &titles,
                               std::vector<ImportCandidate> &out,
                               bool showProgress,
                               int stepIdx,
                               int totalSteps)
        {
            DIR *d = opendir(dir.c_str());
            if (!d)
                return true;
            std::vector<std::string> names;
            while (struct dirent *ent = readdir(d))
            {
                std::string nm = ent->d_name;
                if (nm == "." || nm == "..")
                    continue;
                std::string low = Lower(nm);
                if (low == "default.3gx" || low == "boot.3dsx")
                    continue;
                auto endsWith = [&](const char *ext) {
                    size_t el = std::strlen(ext);
                    return low.size() > el && low.compare(low.size() - el, el, ext) == 0;
                };
                if ((allow3gx && endsWith(".3gx")) || (allowTxt && endsWith(".txt")) ||
                    (allowCia3ds && (endsWith(".cia") || endsWith(".3ds"))) || (allowPlg && endsWith(".plg")))
                {
                    names.push_back(std::move(nm));
                }
            }
            closedir(d);

            for (size_t ni = 0; ni < names.size(); ++ni)
            {
                if (out.size() >= kMaxImportCandidates)
                    break;
                const std::string &nm = names[ni];
                std::string full = (dir == "/") ? ("/" + nm) : (dir + "/" + nm);
                if (seenPaths.count(full))
                    continue;
                struct stat st{};
                if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
                    continue;

                std::string low = Lower(nm);
                auto endsWith = [&](const char *ext) {
                    size_t el = std::strlen(ext);
                    return low.size() > el && low.compare(low.size() - el, el, ext) == 0;
                };

                if (showProgress)
                {
                    char stepLbl[96];
                    std::snprintf(stepLbl, sizeof(stepLbl), "[%d/%d] %s", stepIdx, totalSteps, dir.c_str());
                    if (ui::RenderProgressCount("取り込みファイルを検索中", stepLbl, nm, (u64)(ni + 1), (u64)names.size(), "件", true))
                        return false;
                }

                ImportCandidate c{};
                c.fullPath = full;
                c.fileName = nm;
                c.fileSize = (u64)st.st_size;

                if (allow3gx && endsWith(".3gx"))
                {
                    c.kind = ImportFileKind::Plugin3gx;
                    Inspect3gxFile(c, titles);
                }
                else if (allowTxt && endsWith(".txt"))
                {
                    InspectTxtFile(c, titles);
                    // チートでもべんり表でもない普通のメモ txt（0件）はルート直下では無視
                    if (c.cheatEntryCount == 0 && dir == "/")
                        continue;
                }
                else if (allowCia3ds && endsWith(".cia"))
                {
                    c.kind = ImportFileKind::GameCia;
                    InspectCiaFile(c, titles);
                }
                else if (allowCia3ds && endsWith(".3ds"))
                {
                    c.kind = ImportFileKind::Game3ds;
                    Inspect3dsFile(c, titles);
                }
                else if (allowPlg && endsWith(".plg"))
                {
                    c.kind = ImportFileKind::LegacyPlg;
                    InspectPlgFile(c, titles);
                }
                else
                {
                    continue;
                }

                seenPaths.insert(full);
                out.push_back(std::move(c));
            }
            return true;
        }
    }

    std::vector<ImportCandidate> ScanImportCandidates(const std::vector<TitleEntry> &knownAndInstalled, bool showProgress)
    {
        // ユーザーがファイルを置きやすい専用フォルダを初回自動作成
        EnsureDir(kImportDir);
        EnsureDir(kCustomDir);

        std::vector<ImportCandidate> out;
        std::set<std::string> seen;
        constexpr int kTotalSteps = 8;

        auto stepProgress = [&](int step, const char *dir) -> bool {
            if (!showProgress)
                return true;
            return !ui::RenderProgressCount("取り込みファイルを検索中", dir, "SDカードを調べています...", (u64)step, (u64)kTotalSteps, "か所", true);
        };

        // 1. 専用取り込みフォルダ（全形式対象）
        if (stepProgress(1, kImportDir) &&
            ScanDirForImports(kImportDir, true, true, true, true, seen, knownAndInstalled, out, showProgress, 1, kTotalSteps) &&
            // 2. カスタム 3GX フォルダ
            stepProgress(2, kCustomDir) &&
            ScanDirForImports(kCustomDir, true, true, false, true, seen, knownAndInstalled, out, showProgress, 2, kTotalSteps) &&
            // 3. /luma/plugins/ 直下の未仕分け .3gx / .txt
            stepProgress(3, "/luma/plugins") &&
            ScanDirForImports("/luma/plugins", true, true, false, false, seen, knownAndInstalled, out, showProgress, 3, kTotalSteps) &&
            // 4. /cheats/ と /luma/plugins/ActionReplay/ のチート .txt
            stepProgress(4, "/cheats") &&
            ScanDirForImports("/cheats", false, true, false, false, seen, knownAndInstalled, out, showProgress, 4, kTotalSteps) &&
            stepProgress(5, "/luma/plugins/ActionReplay") &&
            ScanDirForImports("/luma/plugins/ActionReplay", false, true, false, false, seen, knownAndInstalled, out, showProgress, 5, kTotalSteps))
        {
            // 5. /luma/titles/<16桁ID>/cheats.txt
            bool cont = stepProgress(6, "/luma/titles");
            if (cont)
            {
                if (DIR *td = opendir("/luma/titles"))
                {
                    while (struct dirent *e = readdir(td))
                    {
                        if (out.size() >= kMaxImportCandidates)
                            break;
                        if (std::strlen(e->d_name) == 16)
                        {
                            std::string p = std::string("/luma/titles/") + e->d_name + "/cheats.txt";
                            if (FileExists(p) && !seen.count(p))
                            {
                                if (showProgress && ui::RenderProgressCount("取り込みファイルを検索中", "/luma/titles", e->d_name, 6, kTotalSteps, "か所", true))
                                {
                                    cont = false;
                                    break;
                                }
                                ImportCandidate c{};
                                c.fullPath = p;
                                c.fileName = std::string(e->d_name) + "/cheats.txt";
                                c.fileSize = FileSizeOf(p);
                                InspectTxtFile(c, knownAndInstalled);
                                if (c.cheatEntryCount > 0)
                                {
                                    seen.insert(p);
                                    out.push_back(std::move(c));
                                }
                            }
                        }
                    }
                    closedir(td);
                }
            }
            // 6. /cias/ のゲーム CIA・SD ルート直下のポン置き .3gx / チート .txt
            if (cont && stepProgress(7, "/cias") &&
                ScanDirForImports("/cias", false, false, true, false, seen, knownAndInstalled, out, showProgress, 7, kTotalSteps) &&
                stepProgress(8, "/"))
            {
                ScanDirForImports("/", true, true, false, true, seen, knownAndInstalled, out, showProgress, 8, kTotalSteps);
            }
        }

        // Title ID 自動特定済みを先に並べる
        std::stable_sort(out.begin(), out.end(), [](const ImportCandidate &a, const ImportCandidate &b) {
            bool ha = !a.detectedTids.empty();
            bool hb = !b.detectedTids.empty();
            if (ha != hb)
                return ha > hb;
            return a.fileName < b.fileName;
        });
        return out;
    }

    bool ApplyImportCandidate(const ImportCandidate &item,
                              u64 overrideTid,
                              bool applyAsDefault3gx,
                              const Manifest &pack,
                              const std::vector<TitleEntry> &titles,
                              std::string &summaryOut,
                              std::string &errOut)
    {
        if (applyAsDefault3gx && item.kind == ImportFileKind::Plugin3gx)
        {
            EnsureDir("/luma/plugins");
            std::string bak = "/luma/plugins/benri_mgr/backup/default_before_import.3gx";
            if (FileExists("/luma/plugins/default.3gx"))
                CopyFileRaw("/luma/plugins/default.3gx", bak);
            if (!CopyFileRaw(item.fullPath, "/luma/plugins/default.3gx"))
            {
                errOut = "default.3gx へのコピーに失敗しました";
                return false;
            }
            bool lumaOn = EnsureLumaLoaderEnabled();
            summaryOut = item.fileName + " を /luma/plugins/default.3gx として導入しました。" +
                         (lumaOn ? "\nLuma プラグイン読込も自動で ON にしました。" : "");
            AppendLog("default.3gx導入: " + item.fullPath);
            return true;
        }

        std::vector<u64> targetTids;
        if (overrideTid != 0)
            targetTids.push_back(overrideTid);
        else
            targetTids = item.detectedTids;

        if (targetTids.empty())
        {
            errOut = "Title ID が特定できていません。適用先のソフトを選んでください。";
            return false;
        }

        if (item.kind == ImportFileKind::Plugin3gx)
        {
            int done = 0;
            std::string firstDir;
            for (u64 tid : targetTids)
            {
                std::string tidStr = FormatTid(tid);
                std::string dir = "/luma/plugins/" + tidStr;
                EnsureDir(dir);
                if (firstDir.empty())
                    firstDir = dir;

                // 既存の .3gx があれば安全退避
                if (DIR *d = opendir(dir.c_str()))
                {
                    std::vector<std::string> oldFiles;
                    while (struct dirent *e = readdir(d))
                    {
                        std::string low = Lower(e->d_name);
                        if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".3gx") == 0)
                            oldFiles.push_back(e->d_name);
                    }
                    closedir(d);
                    for (const auto &of : oldFiles)
                    {
                        std::string srcOld = dir + "/" + of;
                        std::string dstBak = "/luma/plugins/benri_mgr/other_3gx/" + tidStr + "/" + of;
                        if (CopyFileRaw(srcOld, dstBak))
                            std::remove(srcOld.c_str());
                    }
                }

                std::string dst = dir + "/" + item.fileName;
                if (!CopyFileRaw(item.fullPath, dst))
                {
                    errOut = "3GX のコピーに失敗しました: " + dst;
                    return false;
                }
                ++done;
            }
            bool lumaOn = EnsureLumaLoaderEnabled();
            char sb[280];
            std::snprintf(sb, sizeof(sb),
                          "フォルダを自動生成し、%s を %d タイトルへ適用しました！\n配置先: %s/%s%s",
                          item.fileName.c_str(), done, firstDir.c_str(), item.fileName.c_str(),
                          lumaOn ? "\n※Luma プラグイン読込を自動で ON にしました。" : "");
            summaryOut = sb;
            AppendLog("3GX自動フォルダ生成・適用: " + item.fileName + " -> " + firstDir);
            return true;
        }

        if (item.kind == ImportFileKind::CheatTxtAr || item.kind == ImportFileKind::CheatTxtBenri)
        {
            u64 tid = targetTids[0];
            std::string tidStr = FormatTid(tid);

            // 元ファイル読み込み
            FILE *f = std::fopen(item.fullPath.c_str(), "rb");
            if (!f)
            {
                errOut = "チートファイルを開けません: " + item.fullPath;
                return false;
            }
            std::string body;
            std::vector<char> buf(4096);
            while (size_t n = std::fread(buf.data(), 1, buf.size(), f))
                body.append(buf.data(), n);
            std::fclose(f);

            // 1. 必要フォルダを自動生成し、3GX が無ければ専用/汎用3GXを自動配置
            std::string folderNote;
            if (!EnsureTitleFolderAnd3gx(tid, pack, titles, true, folderNote, errOut))
                return false;

            // 2. べんり3GX メニュー表 (/luma/plugins/benri/<TID>.txt) へ変換・配置
            std::string dstBenri = "/luma/plugins/benri/" + tidStr + ".txt";
            if (FileExists(dstBenri))
                CopyFileRaw(dstBenri, "/luma/plugins/benri_mgr/backup/" + tidStr + "_before_import.txt");

            int convertedCount = 0;
            int skippedHarm = 0;
            if (item.kind == ImportFileKind::CheatTxtBenri)
            {
                if (!WriteAtomic(dstBenri, body))
                {
                    errOut = "メニュー表の書き込みに失敗しました: " + dstBenri;
                    return false;
                }
                convertedCount = item.cheatEntryCount;
            }
            else
            {
                std::vector<ArEntry> ents;
                ParseArCheatText(body, ents, skippedHarm);
                if (ents.empty())
                {
                    errOut = "有効な AR チート項目が見つかりませんでした（害悪系除外後 0 件）";
                    return false;
                }
                // 既存のべんり表があれば末尾へ追記する形で安全に取り込む（既存項目を壊さない！）
                std::string existing;
                if (FILE *ef = std::fopen(dstBenri.c_str(), "rb"))
                {
                    while (size_t n = std::fread(buf.data(), 1, buf.size(), ef))
                        existing.append(buf.data(), n);
                    std::fclose(ef);
                }
                std::string out = existing;
                if (!out.empty() && out.back() != '\n')
                    out += "\n";
                out += "\n# ---- 自動取り込み (" + item.fileName + ") ----\n";
                std::string lastFolder = "__INIT__";
                for (const auto &e : ents)
                {
                    std::string fName = e.folder.empty() ? "取り込みチート" : ("取り込み/" + e.folder);
                    if (fName != lastFolder)
                    {
                        out += "[" + fName + "]\n";
                        lastFolder = fName;
                    }
                    out += "* " + e.name + " | " + (e.note.empty() ? "自動取り込みARコード" : e.note) + "\n";
                    for (const auto &cl : e.codes)
                        out += cl + "\n";
                }
                if (!WriteAtomic(dstBenri, out))
                {
                    errOut = "変換後メニュー表の書き込みに失敗しました";
                    return false;
                }
                // CTRPF 標準 AR 置き場 (/cheats/<TID>.txt) にも未配置ならコピーしておく
                std::string dstCheats = "/cheats/" + tidStr + ".txt";
                if (item.fullPath != dstCheats && !FileExists(dstCheats))
                    CopyFileRaw(item.fullPath, dstCheats);
                convertedCount = (int)ents.size();
            }

            bool lumaOn = EnsureLumaLoaderEnabled();
            char sb[360];
            std::snprintf(sb, sizeof(sb),
                          "自動取り込み完了！ (%s / %s)\n"
                          "・%s\n"
                          "・チート登録: %d 件%s\n"
                          "・メニュー表: %s%s",
                          FindTitleName(tid, titles).c_str(), tidStr.c_str(),
                          folderNote.c_str(),
                          convertedCount,
                          skippedHarm ? (" (安全ルール除外 " + std::to_string(skippedHarm) + " 件)").c_str() : "",
                          dstBenri.c_str(),
                          lumaOn ? "\n・Luma プラグイン読込を自動で ON にしました。" : "");
            summaryOut = sb;
            AppendLog("チート自動取り込み: " + item.fileName + " -> " + tidStr + " (" + std::to_string(convertedCount) + "件)");
            return true;
        }

        // .cia / .3ds / 旧 .plg の場合：Title ID のフォルダ自動生成＋最適 3GX 配置＋メニュー表ひな型準備
        {
            u64 tid = targetTids[0];
            std::string tidStr = FormatTid(tid);
            std::string folderNote;
            if (!EnsureTitleFolderAnd3gx(tid, pack, titles, true, folderNote, errOut))
                return false;

            TitleEntry dummy{};
            dummy.tid = tid;
            dummy.tidStr = tidStr;
            dummy.name = FindTitleName(tid, titles);
            dummy.productCode = item.metaTitle;
            std::string mSum, mErr;
            CreateMenuTemplateForTitle(dummy, mSum, mErr);
            bool lumaOn = EnsureLumaLoaderEnabled();

            summaryOut = "ソフトへ 3GX フォルダとプラグインを自動適用しました！\n"
                         "対象: " + dummy.name + " (" + tidStr + ")\n"
                         "・" + folderNote + "\n"
                         "・メニュー表ひな型も準備済み (/luma/plugins/benri/" + tidStr + ".txt)" +
                         (item.kind == ImportFileKind::LegacyPlg ? "\n※旧 .plg は非対応のため、代わりにべんり3GXを配置しました。" : "") +
                         (lumaOn ? "\n・Luma プラグイン読込を自動で ON にしました。" : "");
            AppendLog("ファイルからフォルダ＆3GX自動生成: " + item.fileName + " -> " + tidStr);
            return true;
        }
    }

    bool BatchApplyDetectedImports(const std::vector<ImportCandidate> &items,
                                   const Manifest &pack,
                                   const std::vector<TitleEntry> &titles,
                                   std::string &summaryOut,
                                   std::string &errOut)
    {
        int okCount = 0;
        int skipCount = 0;
        int failCount = 0;
        std::string lastErr;
        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto &it = items[i];
            if (it.detectedTids.empty())
            {
                ++skipCount;
                continue;
            }
            if (ui::RenderProgressCount("一括自動取り込み・フォルダ生成", it.fileName, FormatTid(it.detectedTids[0]), i + 1, items.size(), "件", true))
            {
                errOut = "ユーザーにより中止されました";
                break;
            }
            std::string s, e;
            if (ApplyImportCandidate(it, 0, false, pack, titles, s, e))
                ++okCount;
            else
            {
                ++failCount;
                lastErr = e;
            }
        }
        char sb[240];
        std::snprintf(sb, sizeof(sb),
                      "一括適用が完了しました！\n成功: %d 件 / ID未特定のため保留: %d 件 / 失敗: %d 件",
                      okCount, skipCount, failCount);
        summaryOut = sb;
        if (failCount > 0)
            errOut = lastErr;
        return failCount == 0;
    }

    bool EnsureFoldersForInstalledTitles(const SystemStatus &st,
                                         const std::vector<TitleEntry> &titles,
                                         const Manifest &pack,
                                         bool includeUnregistered,
                                         std::string &summaryOut,
                                         std::string &errOut)
    {
        (void)st;
        int prepared = 0;
        int failed = 0;
        std::string lastErr;
        std::vector<const TitleEntry *> targets;
        for (const auto &t : titles)
        {
            if (!t.installed)
                continue;
            if (!includeUnregistered && !t.knownSupported)
                continue;
            targets.push_back(&t);
        }
        for (size_t i = 0; i < targets.size(); ++i)
        {
            const TitleEntry &t = *targets[i];
            if (ui::RenderProgressCount("3GX フォルダ一括生成・適用", t.name, "/luma/plugins/" + t.tidStr + "/", i + 1, targets.size(), "本", true))
            {
                errOut = "ユーザーにより中止されました";
                break;
            }
            std::string note, e;
            if (EnsureTitleFolderAnd3gx(t.tid, pack, titles, true, note, e))
                ++prepared;
            else
            {
                ++failed;
                lastErr = e;
            }
        }
        bool lumaOn = EnsureLumaLoaderEnabled();
        char sb[260];
        std::snprintf(sb, sizeof(sb),
                      "本体ソフト分の 3GX フォルダ生成＆適用が完了しました！\n対象: %d タイトル (失敗 %d)%s",
                      prepared, failed,
                      lumaOn ? "\n※Luma プラグイン読込も自動で ON にしました。" : "");
        summaryOut = sb;
        if (failed > 0)
            errOut = lastErr;
        AppendLog("一括フォルダ生成: " + std::to_string(prepared) + "件");
        return failed == 0;
    }
}
