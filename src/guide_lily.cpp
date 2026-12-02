#include "guide_lily.hpp"
#include "image_decode.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>

namespace guide
{
    namespace
    {
        constexpr const char *kGuideDir = "/luma/plugins/benri_mgr/guide";
        constexpr const char *kCfgPath = "/luma/plugins/benri_mgr/guide_cfg.txt";
        constexpr int kCharW = 116;
        constexpr int kCharH = 192;

        img::RgbaImage slots_[4];
        bool hasSlot_[4] = {false, false, false, false};
        img::RgbaImage bgTop_{};
        bool hasBg_ = false;

        bool loaded_ = false;
        bool enabled_ = true;
        std::string customCharFile_; // 空なら自動（SD の normal/guide/lily.bin → 内蔵）
        std::string customBgFile_;   // 空なら背景なし（テーマ単色）
        std::string charLabel_ = "標準（リリィ）";
        std::string bgLabel_ = "なし（テーマ背景）";

        std::string Lower(std::string s)
        {
            for (char &c : s)
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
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

        bool FileExists(const std::string &p)
        {
            struct stat st{};
            return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
        }

        void EnsureGuideDir()
        {
            mkdir("/luma", 0777);
            mkdir("/luma/plugins", 0777);
            mkdir("/luma/plugins/benri_mgr", 0777);
            mkdir(kGuideDir, 0777);
        }

        void LoadCfg()
        {
            FILE *f = std::fopen(kCfgPath, "rb");
            if (!f)
                return;
            char line[256];
            while (std::fgets(line, sizeof(line), f))
            {
                std::string s = Trim(line);
                if (s.compare(0, 3, "on=") == 0)
                    enabled_ = (std::atoi(s.c_str() + 3) != 0);
                else if (s.compare(0, 5, "char=") == 0)
                    customCharFile_ = s.substr(5);
                else if (s.compare(0, 3, "bg=") == 0)
                    customBgFile_ = s.substr(3);
            }
            std::fclose(f);
        }

        void SaveCfg()
        {
            EnsureGuideDir();
            FILE *f = std::fopen(kCfgPath, "wb");
            if (!f)
                return;
            std::fprintf(f, "on=%d\nchar=%s\nbg=%s\n", enabled_ ? 1 : 0, customCharFile_.c_str(), customBgFile_.c_str());
            std::fclose(f);
        }

        bool LoadLilyBinFile(const std::string &path)
        {
            FILE *f = std::fopen(path.c_str(), "rb");
            if (!f)
                return false;
            u8 hdr[12] = {0};
            if (std::fread(hdr, 1, 12, f) != 12 || std::memcmp(hdr, "LILY", 4) != 0)
            {
                std::fclose(f);
                return false;
            }
            int w = hdr[4] | (hdr[5] << 8);
            int h = hdr[6] | (hdr[7] << 8);
            int cnt = hdr[8] | (hdr[9] << 8);
            if (w <= 0 || h <= 0 || cnt <= 0 || w > 240 || h > 240 || cnt > 4)
            {
                std::fclose(f);
                return false;
            }
            size_t one = (size_t)w * h * 4;
            for (int i = 0; i < cnt && i < 4; ++i)
            {
                slots_[i].w = w;
                slots_[i].h = h;
                slots_[i].rgba.resize(one);
                if (std::fread(slots_[i].rgba.data(), 1, one, f) != one)
                {
                    std::fclose(f);
                    return false;
                }
                hasSlot_[i] = true;
            }
            std::fclose(f);
            return true;
        }

        bool LoadSingleCharImage(const std::string &path, std::string &errOut)
        {
            std::string low = Lower(path);
            if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".bin") == 0)
            {
                if (!LoadLilyBinFile(path))
                {
                    errOut = "bin 画像の形式が不正です";
                    return false;
                }
                return true;
            }
            img::RgbaImage raw;
            if (!img::LoadImageFile(path, raw, errOut))
                return false;
            img::RgbaImage fitted = img::FitIntoCanvas(raw, kCharW, kCharH, true);
            for (int i = 0; i < 4; ++i)
            {
                slots_[i] = fitted;
                hasSlot_[i] = true;
            }
            return true;
        }

        // SD の guide/ に normal.png 等が置かれていれば表情別に上書き
        bool TryLoadSdExpressionSet()
        {
            static const char *kNames[4] = {"normal", "happy", "worried", "surprised"};
            static const char *kExts[2] = {".png", ".bmp"};
            int hit = 0;
            for (int i = 0; i < 4; ++i)
            {
                for (const char *ext : kExts)
                {
                    std::string p = std::string(kGuideDir) + "/" + kNames[i] + ext;
                    if (FileExists(p))
                    {
                        img::RgbaImage raw;
                        std::string err;
                        if (img::LoadImageFile(p, raw, err))
                        {
                            slots_[i] = img::FitIntoCanvas(raw, kCharW, kCharH, true);
                            hasSlot_[i] = true;
                            ++hit;
                            break;
                        }
                    }
                }
            }
            return hit > 0;
        }
    }

    void ReloadImages()
    {
        EnsureGuideDir();
        for (int i = 0; i < 4; ++i)
        {
            slots_[i] = img::RgbaImage{};
            hasSlot_[i] = false;
        }
        hasBg_ = false;
        bgTop_ = img::RgbaImage{};
        loaded_ = false;

        // 1. まず内蔵標準（リリィ）を土台として読み込み
        bool baseOk = LoadLilyBinFile("romfs:/guide/lily.bin");
        charLabel_ = baseOk ? "標準（リリィ）" : "なし";

        // 2. ユーザーが指定したカスタム画像があれば最優先適用
        if (!customCharFile_.empty())
        {
            std::string p = std::string(kGuideDir) + "/" + customCharFile_;
            std::string err;
            if (FileExists(p) && LoadSingleCharImage(p, err))
            {
                charLabel_ = customCharFile_;
                loaded_ = true;
            }
        }
        else
        {
            // 自動差し替えルール: SD の lily.bin → guide.png/bmp → normal/happy/worried/surprised.png
            std::string err;
            if (FileExists(std::string(kGuideDir) + "/lily.bin") && LoadLilyBinFile(std::string(kGuideDir) + "/lily.bin"))
                charLabel_ = "SD: lily.bin";
            else if (FileExists(std::string(kGuideDir) + "/guide.png") && LoadSingleCharImage(std::string(kGuideDir) + "/guide.png", err))
                charLabel_ = "SD: guide.png";
            else if (FileExists(std::string(kGuideDir) + "/guide.bmp") && LoadSingleCharImage(std::string(kGuideDir) + "/guide.bmp", err))
                charLabel_ = "SD: guide.bmp";
            else if (TryLoadSdExpressionSet())
                charLabel_ = "SD: 表情別カスタム";
        }

        for (int i = 0; i < 4; ++i)
            if (hasSlot_[i])
                loaded_ = true;

        // 3. 上画面カスタム背景の読み込み（指定ファイル または 自動 bg_top.png / bg_top.bmp）
        bgLabel_ = "なし（テーマ背景）";
        std::string bgPath;
        if (!customBgFile_.empty())
            bgPath = std::string(kGuideDir) + "/" + customBgFile_;
        else if (FileExists(std::string(kGuideDir) + "/bg_top.png"))
            bgPath = std::string(kGuideDir) + "/bg_top.png";
        else if (FileExists(std::string(kGuideDir) + "/bg_top.bmp"))
            bgPath = std::string(kGuideDir) + "/bg_top.bmp";

        if (!bgPath.empty() && FileExists(bgPath))
        {
            img::RgbaImage raw;
            std::string err;
            if (img::LoadImageFile(bgPath, raw, err))
            {
                bgTop_ = img::FitIntoCanvas(raw, 400, 215, false);
                hasBg_ = true;
                bgLabel_ = customBgFile_.empty() ? "SD: bg_top" : customBgFile_;
            }
        }
    }

    bool Init()
    {
        LoadCfg();
        ReloadImages();
        return loaded_;
    }

    void Exit()
    {
        for (int i = 0; i < 4; ++i)
        {
            slots_[i].rgba.clear();
            slots_[i].rgba.shrink_to_fit();
            hasSlot_[i] = false;
        }
        bgTop_.rgba.clear();
        bgTop_.rgba.shrink_to_fit();
        hasBg_ = false;
        loaded_ = false;
    }

    bool IsLoaded() { return loaded_; }
    bool IsEnabled() { return enabled_; }
    std::string CurrentCharLabel() { return charLabel_; }
    std::string CurrentBgLabel() { return bgLabel_; }

    void SetEnabled(bool on, bool saveToSd)
    {
        enabled_ = on;
        if (saveToSd)
            SaveCfg();
    }

    void ToggleEnabled() { SetEnabled(!enabled_, true); }

    std::vector<std::string> ListUserImages()
    {
        EnsureGuideDir();
        std::vector<std::string> out;
        DIR *d = opendir(kGuideDir);
        if (!d)
            return out;
        while (struct dirent *ent = readdir(d))
        {
            std::string nm = ent->d_name;
            std::string low = Lower(nm);
            auto hasExt = [&](const char *e) {
                size_t l = std::strlen(e);
                return low.size() > l && low.compare(low.size() - l, l, e) == 0;
            };
            if (hasExt(".png") || hasExt(".bmp") || hasExt(".bin"))
                out.push_back(nm);
        }
        closedir(d);
        std::sort(out.begin(), out.end());
        return out;
    }

    bool SetCustomCharImage(const std::string &fileName, std::string &errOut)
    {
        if (fileName.empty())
        {
            customCharFile_.clear();
            SaveCfg();
            ReloadImages();
            return true;
        }
        std::string p = std::string(kGuideDir) + "/" + fileName;
        if (!FileExists(p))
        {
            errOut = "画像が見つかりません: " + p;
            return false;
        }
        // 読込検証してから保存
        std::string low = Lower(fileName);
        if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".bin") == 0)
        {
            FILE *f = std::fopen(p.c_str(), "rb");
            u8 hdr[12] = {0};
            bool ok = f && std::fread(hdr, 1, 12, f) == 12 && std::memcmp(hdr, "LILY", 4) == 0;
            if (f)
                std::fclose(f);
            if (!ok)
            {
                errOut = "bin 画像の形式が正しくありません。";
                return false;
            }
        }
        else
        {
            img::RgbaImage testRaw;
            if (!img::LoadImageFile(p, testRaw, errOut))
                return false;
        }
        customCharFile_ = fileName;
        enabled_ = true;
        SaveCfg();
        ReloadImages();
        return true;
    }

    bool SetCustomBgImage(const std::string &fileName, std::string &errOut)
    {
        if (fileName.empty())
        {
            customBgFile_.clear();
            SaveCfg();
            ReloadImages();
            return true;
        }
        std::string low = Lower(fileName);
        if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".bin") == 0)
        {
            errOut = ".bin は案内画像専用です。背景には PNG または BMP を選んでください。";
            return false;
        }
        std::string p = std::string(kGuideDir) + "/" + fileName;
        img::RgbaImage testRaw;
        if (!img::LoadImageFile(p, testRaw, errOut))
            return false;
        customBgFile_ = fileName;
        SaveCfg();
        ReloadImages();
        return true;
    }

    void DrawTopBackground(const ui::Screen &top)
    {
        ui::Clear(top, ui::Pal::BgDark());
        if (!hasBg_ || !top.fb || bgTop_.w <= 0 || bgTop_.h <= 0)
            return;
        // テキスト可読性を保つため、背景画像はテーマ色と 45% ブレンドして落ち着かせる
        ui::Color base = ui::Pal::BgDark();
        const int yStart = 25;
        for (int sy = 0; sy < bgTop_.h && (yStart + sy) < top.h; ++sy)
        {
            const u8 *row = bgTop_.rgba.data() + (size_t)sy * bgTop_.w * 4;
            const int py = yStart + sy;
            for (int sx = 0; sx < bgTop_.w && sx < top.w; ++sx)
            {
                u8 *fb = top.fb + ((sx * top.h + (top.h - 1 - py)) * 3);
                fb[0] = (u8)((row[sx * 4 + 2] * 45 + base.b * 55) / 100);
                fb[1] = (u8)((row[sx * 4 + 1] * 45 + base.g * 55) / 100);
                fb[2] = (u8)((row[sx * 4 + 0] * 45 + base.r * 55) / 100);
            }
        }
    }

    void DrawLily(const ui::Screen &top, Expr expr)
    {
        if (!loaded_ || !enabled_ || !top.fb)
            return;
        int idx = static_cast<int>(expr);
        if (idx < 0 || idx >= 4 || !hasSlot_[idx])
            idx = 0;
        if (!hasSlot_[idx])
            return;

        const img::RgbaImage &sp = slots_[idx];
        const int dstX = top.w - sp.w - 4;
        const int dstY = top.h - sp.h;

        for (int sy = 0; sy < sp.h; ++sy)
        {
            const int py = dstY + sy;
            if (py < 25 || py >= top.h)
                continue;
            const u8 *row = sp.rgba.data() + (size_t)sy * sp.w * 4;
            for (int sx = 0; sx < sp.w; ++sx)
            {
                const int px = dstX + sx;
                if (px < 0 || px >= top.w)
                    continue;
                const u8 a = row[sx * 4 + 3];
                if (a == 0)
                    continue;
                u8 *fb = top.fb + ((px * top.h + (top.h - 1 - py)) * 3);
                if (a >= 250)
                {
                    fb[0] = row[sx * 4 + 2];
                    fb[1] = row[sx * 4 + 1];
                    fb[2] = row[sx * 4 + 0];
                }
                else
                {
                    const int inv = 255 - a;
                    fb[0] = (u8)((row[sx * 4 + 2] * a + fb[0] * inv) >> 8);
                    fb[1] = (u8)((row[sx * 4 + 1] * a + fb[1] * inv) >> 8);
                    fb[2] = (u8)((row[sx * 4 + 0] * a + fb[2] * inv) >> 8);
                }
            }
        }
    }

    void DrawLilyDancing(const ui::Screen &top, u64 nowMs)
    {
        if (!loaded_ || !enabled_ || !top.fb)
            return;

        // 136 BPM 相当 (220ms/拍) の 8 拍ダンスループ（バウンス＋横ステップ＋左右反転＋軽い傾き＋表情変化）
        constexpr u64 kBeatMs = 220;
        const int step = (int)((nowMs / kBeatMs) % 8ULL);
        const float phase = (float)(nowMs % kBeatMs) / (float)kBeatMs;
        const float hopWave = std::sin(phase * 3.14159265f);
        const int hopY = (int)std::lround(hopWave * ((step == 3 || step == 7) ? 13.0f : 8.0f));
        const float swayRad = (float)(nowMs % (kBeatMs * 8ULL)) / (float)(kBeatMs * 8ULL) * 6.2831853f;
        const int swayX = (int)std::lround(std::sin(swayRad) * 7.0f);
        const bool flipX = (step == 2 || step == 3 || step == 6 || step == 7);
        const float lean = ((step % 2 == 0) ? 1.0f : -1.0f) * hopWave * 0.075f;

        static const int kStepExpr[8] = {0, 1, 1, 3, 1, 0, 1, 3};
        int idx = kStepExpr[step];
        if (!hasSlot_[idx])
            idx = 0;
        if (!hasSlot_[idx])
            return;

        const img::RgbaImage &sp = slots_[idx];
        const int baseX = top.w - sp.w - 6 + swayX;
        const int dstY = top.h - sp.h - hopY;

        // 足元の控えめな接地影（ジャンプに合わせて少し縮む）
        const int footCx = top.w - sp.w / 2 - 6 + swayX;
        const int footRx = std::max(14, 34 - hopY);
        const ui::Color shCol = ui::Pal::Shadow();
        for (int dy = -2; dy <= 2; ++dy)
        {
            int py = top.h - 4 + dy;
            if (py < 25 || py >= top.h)
                continue;
            int span = footRx - std::abs(dy) * 5;
            if (span > 0)
                ui::FillRect(top, footCx - span, py, span * 2, 1, shCol);
        }

        for (int sy = 0; sy < sp.h; ++sy)
        {
            const int py = dstY + sy;
            if (py < 25 || py >= top.h)
                continue;
            const int shearDx = (int)std::lround((float)(sp.h - 1 - sy) * lean);
            const u8 *row = sp.rgba.data() + (size_t)sy * sp.w * 4;
            for (int sx = 0; sx < sp.w; ++sx)
            {
                const int srcX = flipX ? (sp.w - 1 - sx) : sx;
                const u8 a = row[srcX * 4 + 3];
                if (a == 0)
                    continue;
                const int px = baseX + sx + shearDx;
                if (px < 274 || px >= top.w)
                    continue;
                u8 *fb = top.fb + ((px * top.h + (top.h - 1 - py)) * 3);
                if (a >= 250)
                {
                    fb[0] = row[srcX * 4 + 2];
                    fb[1] = row[srcX * 4 + 1];
                    fb[2] = row[srcX * 4 + 0];
                }
                else
                {
                    const int inv = 255 - a;
                    fb[0] = (u8)((row[srcX * 4 + 2] * a + fb[0] * inv) >> 8);
                    fb[1] = (u8)((row[srcX * 4 + 1] * a + fb[1] * inv) >> 8);
                    fb[2] = (u8)((row[srcX * 4 + 0] * a + fb[2] * inv) >> 8);
                }
            }
        }
    }

    void DrawSpeechBubble(const ui::Screen &top, int x, int y, int w, int h, const std::string &text, Expr expr,
                          const std::string &speakerName, const std::string &rightHint)
    {
        (void)expr;
        // 3DS 標準ガイド風のすっきりしたフラット枠（過剰なネオン・しっぽ・記号なし）
        ui::FillCard(top, x, y, w, h, ui::Pal::BgPanel(), ui::Pal::Border(), false);
        ui::FillRect(top, x + 1, y + 1, w - 2, 18, ui::Pal::BadgeBg());
        ui::DrawHLine(top, x + 1, y + 19, w - 2, ui::Pal::Border());
        std::string title = speakerName.empty() ? std::string("案内") : speakerName;
        int rightLimit = x + w - 8;
        if (!rightHint.empty())
        {
            int hw = ui::MeasureText(rightHint);
            int hx = rightLimit - hw;
            ui::DrawText(top, hx, y + 2, rightHint, ui::Pal::TextSub());
            rightLimit = hx - 8;
        }
        ui::DrawTextClipped(top, x + 8, y + 2, std::max(40, rightLimit - (x + 8)), title, ui::Pal::TextSub());
        ui::DrawTextWrapped(top, x + 8, y + 23, w - 16, std::max(2, (h - 26) / 17), text, ui::Pal::Text(), 17);
    }
}
