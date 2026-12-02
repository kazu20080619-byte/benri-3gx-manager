#include "config_luma.hpp"
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <vector>

namespace benri_mgr
{
    namespace
    {
        constexpr const char *kLumaIni = "/luma/config.ini";
        constexpr const char *kLumaBin = "/luma/config.bin";
        constexpr const char *kBackupIni = "/luma/plugins/benri_mgr/backup/config.ini.bak";

        bool FileExists(const char *path)
        {
            struct stat st{};
            return stat(path, &st) == 0 && S_ISREG(st.st_mode);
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

        std::string Trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return "";
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        bool ReadLines(const char *path, std::vector<std::string> &out)
        {
            FILE *f = std::fopen(path, "rb");
            if (!f)
                return false;
            out.clear();
            std::string cur;
            char buf[512];
            while (size_t n = std::fread(buf, 1, sizeof(buf), f))
            {
                for (size_t i = 0; i < n; ++i)
                {
                    if (buf[i] == '\n')
                    {
                        if (!cur.empty() && cur.back() == '\r')
                            cur.pop_back();
                        out.push_back(cur);
                        cur.clear();
                    }
                    else
                    {
                        cur.push_back(buf[i]);
                    }
                }
            }
            if (!cur.empty())
            {
                if (cur.back() == '\r')
                    cur.pop_back();
                out.push_back(cur);
            }
            std::fclose(f);
            return true;
        }

        bool CopyRaw(const char *src, const char *dst)
        {
            FILE *in = std::fopen(src, "rb");
            if (!in)
                return false;
            EnsureDirsForFile(dst);
            FILE *out = std::fopen(dst, "wb");
            if (!out)
            {
                std::fclose(in);
                return false;
            }
            std::vector<char> buf(4096);
            bool ok = true;
            while (size_t n = std::fread(buf.data(), 1, buf.size(), in))
            {
                if (std::fwrite(buf.data(), 1, n, out) != n)
                {
                    ok = false;
                    break;
                }
            }
            std::fclose(in);
            if (std::fclose(out) != 0)
                ok = false;
            return ok;
        }
    }

    LumaConfigStatus ReadLumaConfig()
    {
        LumaConfigStatus st{};
        st.legacyBinExists = FileExists(kLumaBin);
        std::vector<std::string> lines;
        if (!ReadLines(kLumaIni, lines))
            return st;
        st.iniExists = true;
        std::string section;
        for (const std::string &raw : lines)
        {
            std::string t = Trim(raw);
            if (t.empty() || t[0] == '#' || t[0] == ';')
                continue;
            if (t.front() == '[' && t.back() == ']')
            {
                section = Trim(t.substr(1, t.size() - 2));
                continue;
            }
            size_t eq = t.find('=');
            if (eq == std::string::npos)
                continue;
            std::string k = Trim(t.substr(0, eq));
            std::string v = Trim(t.substr(eq + 1));
            if (section == "rosalina" && k == "plugin_loader_enabled")
            {
                st.hasPluginLoaderKey = true;
                st.pluginLoaderEnabled = (v == "1" || v == "true" || v == "on");
            }
            else if ((section == "boot" || section == "meta" || section.empty()) && k == "enable_game_patching")
            {
                st.hasGamePatchingKey = true;
                st.gamePatchingEnabled = (v == "1" || v == "true" || v == "on");
            }
        }
        return st;
    }

    bool SetLumaPluginLoader(bool enabled, std::string &errOut)
    {
        EnsureDirsForFile(kLumaIni);
        std::vector<std::string> lines;
        bool existed = ReadLines(kLumaIni, lines);
        if (existed)
            CopyRaw(kLumaIni, kBackupIni);

        const std::string newLine = std::string("plugin_loader_enabled = ") + (enabled ? "1" : "0");
        std::vector<std::string> out;
        std::string section;
        bool foundSection = false;
        bool updated = false;

        for (size_t i = 0; i < lines.size(); ++i)
        {
            std::string t = Trim(lines[i]);
            if (!t.empty() && t.front() == '[' && t.back() == ']')
            {
                if (section == "rosalina" && !updated)
                {
                    out.push_back(newLine);
                    updated = true;
                }
                section = Trim(t.substr(1, t.size() - 2));
                if (section == "rosalina")
                    foundSection = true;
                out.push_back(lines[i]);
                continue;
            }
            if (section == "rosalina")
            {
                size_t eq = t.find('=');
                if (eq != std::string::npos && Trim(t.substr(0, eq)) == "plugin_loader_enabled")
                {
                    out.push_back(newLine);
                    updated = true;
                    continue;
                }
            }
            out.push_back(lines[i]);
        }

        if (!updated)
        {
            if (!foundSection)
            {
                if (!out.empty() && !out.back().empty())
                    out.push_back("");
                out.push_back("[rosalina]");
            }
            out.push_back(newLine);
        }

        const std::string tmpPath = std::string(kLumaIni) + ".tmp";
        FILE *f = std::fopen(tmpPath.c_str(), "wb");
        if (!f)
        {
            errOut = "/luma/config.ini.tmp を開けませんでした";
            return false;
        }
        for (const std::string &l : out)
        {
            std::fwrite(l.data(), 1, l.size(), f);
            std::fputc('\n', f);
        }
        if (std::fflush(f) != 0 || std::fclose(f) != 0)
        {
            std::remove(tmpPath.c_str());
            errOut = "/luma/config.ini の書き込みに失敗しました";
            return false;
        }
        std::remove(kLumaIni);
        if (std::rename(tmpPath.c_str(), kLumaIni) != 0)
        {
            errOut = "/luma/config.ini の置き換えに失敗しました";
            return false;
        }
        return true;
    }
}
