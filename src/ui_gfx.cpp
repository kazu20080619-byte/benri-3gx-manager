#include "ui_gfx.hpp"
#include "guide_dialogue.hpp"
#include "guide_lily.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <malloc.h>
#include <sys/stat.h>

namespace ui
{
    namespace
    {
        constexpr const char *kThemePath = "/luma/plugins/benri_mgr/ui_theme.txt";

        const ThemePalette kThemes[kThemeCount] = {
            // 0: ライト（既定・3DS 本体設定 / HOME 調の明るいフラット配色）
            {
                "ライト",
                Color(236, 239, 243), // bgDark
                Color(255, 255, 255), // bgPanel
                Color(250, 251, 253), // bgCard
                Color(224, 236, 248), // bgCardHi
                Color(214, 219, 226), // shadow
                Color(196, 203, 212), // border
                Color(44, 108, 176),  // borderHi
                Color(248, 249, 251), // headerBg
                Color(28, 34, 42),    // headerText
                Color(230, 234, 240), // footer
                Color(44, 108, 176),  // accent
                Color(142, 98, 22),   // gold
                Color(32, 126, 76),   // green
                Color(178, 92, 28),   // orange
                Color(184, 48, 52),   // red
                Color(118, 126, 136), // gray
                Color(28, 34, 42),    // text
                Color(94, 104, 116),  // textSub
                Color(234, 238, 244), // badgeBg
                Color(255, 255, 255), // onBright
            },
            // 1: ダーク（落ち着いたニュートラル暗灰色・ネオンなし）
            {
                "ダーク",
                Color(28, 31, 36),    // bgDark
                Color(38, 42, 48),    // bgPanel
                Color(44, 48, 55),    // bgCard
                Color(56, 68, 84),    // bgCardHi
                Color(20, 22, 26),    // shadow
                Color(68, 74, 84),    // border
                Color(112, 162, 214), // borderHi
                Color(34, 38, 44),    // headerBg
                Color(232, 236, 242), // headerText
                Color(24, 27, 32),    // footer
                Color(112, 166, 220), // accent
                Color(212, 174, 92),  // gold
                Color(98, 184, 132),  // green
                Color(216, 146, 86),  // orange
                Color(216, 102, 102), // red
                Color(142, 148, 158), // gray
                Color(232, 236, 242), // text
                Color(166, 174, 186), // textSub
                Color(54, 60, 70),    // badgeBg
                Color(24, 28, 34),    // onBright
            },
        };

        int themeIdx_ = 0;
        CFNT_s *font_ = nullptr;
        u8 *fontBuf_ = nullptr;
        int perSheet_ = 0;
        Screen top_{};
        Screen bot_{};

        // バッテリー・Wi-Fi は毎フレーム IPC を叩かず 1 秒ごとにキャッシュ更新
        u64 lastSysPollMs_ = 0;
        u8 cachedBatLevel_ = 5;
        bool cachedCharging_ = false;
        bool cachedWifi_ = false;

        void PollSysIcons()
        {
            u64 now = osGetTime();
            if (lastSysPollMs_ != 0 && now - lastSysPollMs_ < 1000)
                return;
            lastSysPollMs_ = now;
            u8 lvl = 5, chg = 0;
            if (R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl)))
                cachedBatLevel_ = lvl;
            if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chg)))
                cachedCharging_ = (chg != 0);
            u32 w = 0;
            if (R_SUCCEEDED(ACU_GetWifiStatus(&w)))
                cachedWifi_ = (w != 0);
        }

        void LoadSavedTheme()
        {
            FILE *f = std::fopen(kThemePath, "rb");
            if (!f)
                return;
            char b[16] = {0};
            if (std::fgets(b, sizeof(b), f))
            {
                int v = std::atoi(b);
                if (v >= 0 && v < kThemeCount)
                    themeIdx_ = v;
            }
            std::fclose(f);
        }

        void SaveTheme()
        {
            mkdir("/luma", 0777);
            mkdir("/luma/plugins", 0777);
            mkdir("/luma/plugins/benri_mgr", 0777);
            FILE *f = std::fopen(kThemePath, "wb");
            if (!f)
                return;
            std::fprintf(f, "%d\n", themeIdx_);
            std::fclose(f);
        }

        inline void BlendPixel(const Screen &s, int x, int y, Color c, u8 alpha4)
        {
            if (x < 0 || y < 0 || x >= s.w || y >= s.h || alpha4 == 0)
                return;
            u8 *p = s.fb + ((x * s.h + (s.h - 1 - y)) * 3);
            if (alpha4 >= 15)
            {
                p[0] = c.b;
                p[1] = c.g;
                p[2] = c.r;
                return;
            }
            const int a = alpha4;
            const int inv = 15 - a;
            p[0] = (u8)((c.b * a + p[0] * inv) / 15);
            p[1] = (u8)((c.g * a + p[1] * inv) / 15);
            p[2] = (u8)((c.r * a + p[2] * inv) / 15);
        }

        size_t DecodeUtf8(const std::string &s, size_t i, u32 &cp)
        {
            const u8 c0 = (u8)s[i];
            if (c0 < 0x80)
            {
                cp = c0;
                return 1;
            }
            if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size() && ((u8)s[i + 1] & 0xC0) == 0x80)
            {
                cp = ((u32)(c0 & 0x1F) << 6) | ((u32)s[i + 1] & 0x3F);
                return 2;
            }
            if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size() && ((u8)s[i + 1] & 0xC0) == 0x80 && ((u8)s[i + 2] & 0xC0) == 0x80)
            {
                cp = ((u32)(c0 & 0x0F) << 12) | (((u32)s[i + 1] & 0x3F) << 6) | ((u32)s[i + 2] & 0x3F);
                return 3;
            }
            if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size() && ((u8)s[i + 1] & 0xC0) == 0x80 && ((u8)s[i + 2] & 0xC0) == 0x80 && ((u8)s[i + 3] & 0xC0) == 0x80)
            {
                cp = ((u32)(c0 & 0x07) << 18) | (((u32)s[i + 1] & 0x3F) << 12) | (((u32)s[i + 2] & 0x3F) << 6) | ((u32)s[i + 3] & 0x3F);
                return 4;
            }
            cp = '?';
            return 1;
        }

        bool LoadFontFile(const char *path)
        {
            FILE *f = std::fopen(path, "rb");
            if (!f)
                return false;
            std::fseek(f, 0, SEEK_END);
            long sz = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (sz <= (long)sizeof(CFNT_s) || sz > 4 * 1024 * 1024)
            {
                std::fclose(f);
                return false;
            }
            u8 *buf = static_cast<u8 *>(memalign(0x80, (size_t)sz));
            if (!buf)
            {
                std::fclose(f);
                return false;
            }
            size_t rd = std::fread(buf, 1, (size_t)sz, f);
            std::fclose(f);
            CFNT_s *cf = reinterpret_cast<CFNT_s *>(buf);
            if (rd != (size_t)sz || cf->signature != 0x544E4643u)
            {
                free(buf);
                return false;
            }
            fontFixPointers(cf);
            if (!cf->finf.tglp || cf->finf.tglp->nRows == 0 || cf->finf.tglp->nLines == 0)
            {
                free(buf);
                return false;
            }
            fontBuf_ = buf;
            font_ = cf;
            perSheet_ = cf->finf.tglp->nRows * cf->finf.tglp->nLines;
            return true;
        }

        inline int GlyphAdvance(int gIdx)
        {
            if (!font_)
                return 8;
            charWidthInfo_s *cw = fontGetCharWidthInfo(font_, gIdx);
            if (cw && cw->charWidth > 0)
                return cw->charWidth;
            return font_->finf.defaultWidth.charWidth ? font_->finf.defaultWidth.charWidth : 8;
        }

        inline u8 SampleA4(const u8 *sheet, int sheetW, int px, int py)
        {
            const int tx = px >> 3;
            const int ty = py >> 3;
            const int x = (px >> 2) & 1, xx = (px >> 1) & 1, xxx = px & 1;
            const int y = (py >> 2) & 1, yy = (py >> 1) & 1, yyy = py & 1;
            const int pos = (xxx + (xx << 2) + (x << 4) + (tx << 6)) +
                            ((yyy << 1) + (yy << 3) + (y << 5) + ty * sheetW * 8);
            const u8 b = sheet[pos >> 1];
            return (pos & 1) ? (b >> 4) : (b & 0xF);
        }

        int DrawGlyph(const Screen &s, int x, int y, u32 cp, Color c)
        {
            if (!font_)
                return 8;
            // BOM・ゼロ幅制御文字は無視（? 化け防止）
            if (cp == 0xFEFF || (cp >= 0x200B && cp <= 0x200D) || cp == 0x2060)
                return 0;
            // 全角スペース・NBSP は確実に空白として扱う
            if (cp == 0x3000)
                return font_->finf.defaultWidth.charWidth ? font_->finf.defaultWidth.charWidth : 14;
            if (cp == ' ' || cp == 0x00A0)
                return GlyphAdvance(fontGlyphIndexFromCodePoint(font_, ' '));
            int gIdx = fontGlyphIndexFromCodePoint(font_, (int)cp);
            if (gIdx < 0)
                gIdx = font_->finf.alterCharIndex;
            const int adv = GlyphAdvance(gIdx);
            if (perSheet_ <= 0)
                return adv;

            TGLP_s *tg = font_->finf.tglp;
            const int sheetIdx = gIdx / perSheet_;
            if (sheetIdx < 0 || sheetIdx >= tg->nSheets)
                return adv;
            const int k = gIdx % perSheet_;
            const int pitchW = tg->cellWidth + 1;
            const int pitchH = tg->cellHeight + 1;
            const int ox = (k % tg->nRows) * pitchW + 1;
            const int oy = (k / tg->nRows) * pitchH + 1;
            const u8 *sheet = tg->sheetData + (size_t)sheetIdx * tg->sheetSize;
            const int sw = tg->sheetWidth;
            const int cw = tg->cellWidth;
            const int ch = tg->cellHeight;

            if (x + cw <= 0 || x >= s.w || y + ch <= 0 || y >= s.h)
                return adv;

            for (int gy = 0; gy < ch; ++gy)
            {
                const int dy = y + gy;
                if (dy < 0 || dy >= s.h)
                    continue;
                for (int gx = 0; gx < cw; ++gx)
                {
                    const int dx = x + gx;
                    if (dx < 0 || dx >= s.w)
                        continue;
                    const u8 a = SampleA4(sheet, sw, ox + gx, oy + gy);
                    if (a)
                        BlendPixel(s, dx, dy, c, a);
                }
            }
            return adv;
        }

        // 上画面右上のミニステータス（時計・Wi-Fi・バッテリー）
        int DrawTopSysIcons(const Screen &s)
        {
            PollSysIcons();
            int rx = s.w - 8;

            // 1. バッテリー (20x10)
            const int bx = rx - 21;
            const int by = 7;
            Color frameCol = Theme().textSub;
            DrawRect(s, bx, by, 19, 10, frameCol);
            FillRect(s, bx + 19, by + 3, 2, 4, frameCol);
            int bars = std::min(4, std::max(0, (int)cachedBatLevel_ - 1));
            if (cachedBatLevel_ >= 5)
                bars = 4;
            Color batCol = cachedCharging_ ? Theme().gold : (bars <= 1 ? Theme().red : Theme().green);
            for (int i = 0; i < bars; ++i)
                FillRect(s, bx + 2 + i * 4, by + 2, 3, 6, batCol);
            rx = bx - 7;

            // 2. Wi-Fi (11x10)
            const int wx = rx - 11;
            Color wifiCol = cachedWifi_ ? Theme().accent : Theme().border;
            FillRect(s, wx + 0, 14, 3, 3, wifiCol);
            FillRect(s, wx + 4, 11, 3, 6, wifiCol);
            FillRect(s, wx + 8, 8, 3, 9, wifiCol);
            rx = wx - 8;

            // 3. 現在時刻 HH:MM
            time_t tt = std::time(nullptr);
            struct tm *lt = std::localtime(&tt);
            char tb[16] = "00:00";
            if (lt)
                std::snprintf(tb, sizeof(tb), "%02d:%02d", lt->tm_hour, lt->tm_min);
            int tw = MeasureText(tb);
            rx -= tw;
            DrawText(s, rx, 5, tb, Theme().textSub);
            return rx - 8;
        }
    }

    const ThemePalette &Theme() { return kThemes[themeIdx_]; }
    int GetThemeIndex() { return themeIdx_; }

    void SetThemeIndex(int idx, bool saveToSd)
    {
        themeIdx_ = ((idx % kThemeCount) + kThemeCount) % kThemeCount;
        if (saveToSd)
            SaveTheme();
    }

    void CycleTheme() { SetThemeIndex(themeIdx_ + 1, true); }

    bool Init()
    {
        gfxInitDefault();
        gfxSetDoubleBuffering(GFX_TOP, true);
        gfxSetDoubleBuffering(GFX_BOTTOM, true);
        hidSetRepeatParameters(20, 5);
        LoadSavedTheme();
        if (!LoadFontFile("romfs:/font.bcfnt"))
            LoadFontFile("/luma/plugins/benri/font.bcfnt");
        return true;
    }

    void Exit()
    {
        if (fontBuf_)
        {
            free(fontBuf_);
            fontBuf_ = nullptr;
            font_ = nullptr;
        }
        gfxExit();
    }

    bool FontLoaded() { return font_ != nullptr; }

    u8 GetBatteryLevel()
    {
        PollSysIcons();
        return cachedBatLevel_;
    }

    bool IsCharging()
    {
        PollSysIcons();
        return cachedCharging_;
    }

    void BeginFrame()
    {
        u16 tw = 0, th = 0, bw = 0, bh = 0;
        top_.fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &th, &tw);
        top_.w = tw ? tw : 400;
        top_.h = th ? th : 240;
        bot_.fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &bh, &bw);
        bot_.w = bw ? bw : 320;
        bot_.h = bh ? bh : 240;
    }

    void EndFrame()
    {
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    Screen Top() { return top_; }
    Screen Bottom() { return bot_; }

    void Clear(const Screen &s, Color c)
    {
        if (!s.fb)
            return;
        const int total = s.w * s.h;
        u8 *p = s.fb;
        for (int i = 0; i < total; ++i)
        {
            p[0] = c.b;
            p[1] = c.g;
            p[2] = c.r;
            p += 3;
        }
    }

    void FillRect(const Screen &s, int x, int y, int w, int h, Color c)
    {
        if (!s.fb || w <= 0 || h <= 0)
            return;
        int x0 = std::max(0, x);
        int y0 = std::max(0, y);
        int x1 = std::min(s.w, x + w);
        int y1 = std::min(s.h, y + h);
        if (x0 >= x1 || y0 >= y1)
            return;
        for (int px = x0; px < x1; ++px)
        {
            u8 *col = s.fb + (px * s.h + (s.h - y1)) * 3;
            for (int py = y1 - 1; py >= y0; --py)
            {
                col[0] = c.b;
                col[1] = c.g;
                col[2] = c.r;
                col += 3;
            }
        }
    }

    void DrawRect(const Screen &s, int x, int y, int w, int h, Color c)
    {
        FillRect(s, x, y, w, 1, c);
        FillRect(s, x, y + h - 1, w, 1, c);
        FillRect(s, x, y, 1, h, c);
        FillRect(s, x + w - 1, y, 1, h, c);
    }

    void FillCard(const Screen &s, int x, int y, int w, int h, Color bg, Color border, bool shadow)
    {
        (void)shadow;
        FillRect(s, x + 1, y + 1, w - 2, h - 2, bg);
        DrawRect(s, x, y, w, h, border);
    }

    void DrawHLine(const Screen &s, int x, int y, int w, Color c)
    {
        FillRect(s, x, y, w, 1, c);
    }

    int MeasureText(const std::string &utf8)
    {
        int total = 0;
        for (size_t i = 0; i < utf8.size();)
        {
            u32 cp = 0;
            i += DecodeUtf8(utf8, i, cp);
            if (cp == '\n' || cp == '\r')
                break;
            int gIdx = font_ ? fontGlyphIndexFromCodePoint(font_, (int)cp) : 0;
            if (gIdx < 0 && font_)
                gIdx = font_->finf.alterCharIndex;
            total += GlyphAdvance(gIdx);
        }
        return total;
    }

    void DrawText(const Screen &s, int x, int y, const std::string &utf8, Color c)
    {
        int cx = x;
        for (size_t i = 0; i < utf8.size();)
        {
            u32 cp = 0;
            i += DecodeUtf8(utf8, i, cp);
            if (cp == '\r')
                continue;
            if (cp == '\n')
                break;
            cx += DrawGlyph(s, cx, y, cp, c);
        }
    }

    void DrawTextClipped(const Screen &s, int x, int y, int maxW, const std::string &utf8, Color c)
    {
        if (MeasureText(utf8) <= maxW)
        {
            DrawText(s, x, y, utf8, c);
            return;
        }
        const int ellW = MeasureText("…");
        int cx = x;
        for (size_t i = 0; i < utf8.size();)
        {
            u32 cp = 0;
            i += DecodeUtf8(utf8, i, cp);
            if (cp == '\r' || cp == '\n')
                break;
            int gIdx = font_ ? fontGlyphIndexFromCodePoint(font_, (int)cp) : 0;
            if (gIdx < 0 && font_)
                gIdx = font_->finf.alterCharIndex;
            int adv = GlyphAdvance(gIdx);
            if (cx - x + adv + ellW > maxW)
            {
                DrawText(s, cx, y, "…", c);
                return;
            }
            cx += DrawGlyph(s, cx, y, cp, c);
        }
    }

    void DrawTextCentered(const Screen &s, const Rect &r, const std::string &utf8, Color c)
    {
        int w = MeasureText(utf8);
        int x = r.x + (r.w - w) / 2;
        int y = r.y + (r.h - 15) / 2;
        DrawTextClipped(s, std::max(r.x + 2, x), y, r.w - 4, utf8, c);
    }

    int DrawTextWrapped(const Screen &s, int x, int y, int maxW, int maxLines, const std::string &utf8, Color c, int lineH)
    {
        int line = 0;
        int cx = x;
        int cy = y;
        for (size_t i = 0; i < utf8.size() && line < maxLines;)
        {
            u32 cp = 0;
            size_t step = DecodeUtf8(utf8, i, cp);
            if (cp == '\r')
            {
                i += step;
                continue;
            }
            if (cp == '\n')
            {
                i += step;
                ++line;
                cx = x;
                cy += lineH;
                continue;
            }
            int gIdx = font_ ? fontGlyphIndexFromCodePoint(font_, (int)cp) : 0;
            if (gIdx < 0 && font_)
                gIdx = font_->finf.alterCharIndex;
            int adv = GlyphAdvance(gIdx);
            if (cx > x && cx - x + adv > maxW)
            {
                ++line;
                if (line >= maxLines)
                    break;
                cx = x;
                cy += lineH;
            }
            cx += DrawGlyph(s, cx, cy, cp, c);
            i += step;
        }
        return line + 1;
    }

    void DrawHeader(const Screen &s, const std::string &title, const std::string &rightTag, bool showSysStatus)
    {
        FillRect(s, 0, 0, s.w, 24, Theme().headerBg);
        DrawHLine(s, 0, 24, s.w, Theme().border);
        int rightLimit = s.w - 10;
        if (showSysStatus && s.w >= 400)
            rightLimit = DrawTopSysIcons(s);
        if (!rightTag.empty())
        {
            int rw = MeasureText(rightTag);
            int tx = rightLimit - rw;
            DrawText(s, tx, 4, rightTag, Theme().textSub);
            rightLimit = tx - 8;
        }
        DrawTextClipped(s, 10, 4, std::max(60, rightLimit - 10), title, Theme().headerText);
    }

    void DrawFooter(const Screen &s, const std::string &guide)
    {
        FillRect(s, 0, s.h - 21, s.w, 21, Theme().footer);
        DrawHLine(s, 0, s.h - 21, s.w, Theme().border);
        DrawTextClipped(s, 8, s.h - 18, s.w - 16, guide, Theme().textSub);
    }

    int DrawTag(const Screen &s, int x, int y, const std::string &label, Color textCol)
    {
        int tw = MeasureText(label);
        int bw = tw + 10;
        FillRect(s, x, y, bw, 17, Theme().badgeBg);
        DrawRect(s, x, y, bw, 17, Theme().border);
        DrawText(s, x + 5, y + 1, label, textCol);
        return bw;
    }

    int DrawBadge(const Screen &s, int x, int y, const std::string &label, Color bg, Color fg)
    {
        int tw = MeasureText(label);
        int bw = tw + 10;
        FillRect(s, x, y, bw, 17, bg);
        DrawText(s, x + 5, y + 1, label, fg);
        return bw;
    }

    int DrawBadge(const Screen &s, int x, int y, const std::string &label, Color bg)
    {
        return DrawBadge(s, x, y, label, bg, Theme().text);
    }

    void DrawButton(const Screen &s, const Rect &r, const std::string &label, const std::string &sub, bool selected, Color accent)
    {
        FillCard(s, r.x, r.y, r.w, r.h, selected ? Theme().bgCardHi : Theme().bgCard, selected ? Theme().borderHi : Theme().border, false);
        if (selected)
            FillRect(s, r.x + 1, r.y + 1, 3, r.h - 2, accent);
        int textMaxW = r.w - 20;
        if (sub.empty())
        {
            DrawTextClipped(s, r.x + 11, r.y + (r.h - 15) / 2, textMaxW, label, Theme().text);
        }
        else
        {
            DrawTextClipped(s, r.x + 11, r.y + 4, textMaxW, label, Theme().text);
            DrawTextClipped(s, r.x + 11, r.y + 21, textMaxW, sub, Theme().textSub);
        }
    }

    void DrawProgressBar(const Screen &s, int x, int y, int w, int h, float ratio, Color fill)
    {
        ratio = std::max(0.0f, std::min(1.0f, ratio));
        FillCard(s, x, y, w, h, Theme().bgDark, Theme().border, false);
        int inner = (int)((w - 4) * ratio);
        if (inner > 0)
            FillRect(s, x + 2, y + 2, inner, h - 4, fill);
    }

    void ShowMessage(const std::string &title, const std::string &body, Color accent)
    {
        const Rect okBtn{70, 174, 180, 34};
        guide::Expr expr = guide::Expr::Normal;
        if (accent.r == Pal::Green().r && accent.g == Pal::Green().g && accent.b == Pal::Green().b)
            expr = guide::Expr::Happy;
        else if ((accent.r == Pal::Red().r && accent.g == Pal::Red().g) ||
                 (accent.r == Pal::Orange().r && accent.g == Pal::Orange().g))
            expr = guide::Expr::Worried;

        while (aptMainLoop())
        {
            hidScanInput();
            u32 down = hidKeysDown();
            touchPosition tp{};
            hidTouchRead(&tp);
            if ((down & (KEY_A | KEY_B | KEY_START)) || ((down & KEY_TOUCH) && okBtn.Hit(tp)))
                break;

            BeginFrame();
            Screen t = Top();
            guide::DrawTopBackground(t);
            DrawHeader(t, "べんり3GX マネージャー", "通知");
            const bool showGuide = guide::IsEnabled() && guide::IsLoaded();
            const int cw = showGuide ? 268 : 368;
            const int cx = showGuide ? 10 : 16;
            FillCard(t, cx, 36, cw, 188, Pal::BgPanel(), Pal::Border());
            FillRect(t, cx + 1, 37, cw - 2, 24, Pal::BadgeBg());
            DrawHLine(t, cx + 1, 61, cw - 2, Pal::Border());
            DrawTextClipped(t, cx + 10, 41, cw - 20, title, accent);
            DrawTextWrapped(t, cx + 10, 70, cw - 20, 8, body, Pal::Text(), 17);
            if (showGuide)
                guide::DrawLily(t, expr);

            Screen b = Bottom();
            Clear(b, Pal::BgDark());
            DrawHeader(b, "確認", "", false);
            DrawButton(b, okBtn, "閉じる (A)", "", true, Pal::Accent());
            DrawFooter(b, "A / B / タッチ で戻ります");
            EndFrame();
        }
    }

    bool AskConfirm(const std::string &title, const std::string &body, const std::string &yesLabel, const std::string &noLabel)
    {
        const Rect yesBtn{20, 152, 132, 40};
        const Rect noBtn{168, 152, 132, 40};
        bool selYes = true;
        while (aptMainLoop())
        {
            hidScanInput();
            u32 down = hidKeysDown();
            touchPosition tp{};
            hidTouchRead(&tp);
            if (down & (KEY_LEFT | KEY_RIGHT))
                selYes = !selYes;
            if (down & KEY_A)
                return selYes;
            if (down & KEY_B)
                return false;
            if (down & KEY_TOUCH)
            {
                if (yesBtn.Hit(tp))
                    return true;
                if (noBtn.Hit(tp))
                    return false;
            }

            BeginFrame();
            Screen t = Top();
            guide::DrawTopBackground(t);
            DrawHeader(t, "べんり3GX マネージャー", "実行確認");
            const bool showGuide = guide::IsEnabled() && guide::IsLoaded();
            const int cw = showGuide ? 268 : 368;
            const int cx = showGuide ? 10 : 16;
            FillCard(t, cx, 36, cw, 188, Pal::BgPanel(), Pal::Border());
            FillRect(t, cx + 1, 37, cw - 2, 24, Pal::BadgeBg());
            DrawHLine(t, cx + 1, 61, cw - 2, Pal::Border());
            DrawTextClipped(t, cx + 10, 41, cw - 20, title, Pal::Text());
            DrawTextWrapped(t, cx + 10, 70, cw - 20, 8, body, Pal::Text(), 17);
            if (showGuide)
                guide::DrawLily(t, selYes ? guide::Expr::Surprised : guide::Expr::Normal);

            Screen b = Bottom();
            Clear(b, Pal::BgDark());
            DrawHeader(b, "操作を選択", "", false);
            FillCard(b, 16, 40, 288, 92, Pal::BgPanel(), Pal::Border());
            DrawTextWrapped(b, 26, 52, 268, 4, "変更前のファイルは自動で退避されます。\n管理ツールから直前の状態へ戻せます。", Pal::TextSub(), 18);
            DrawButton(b, yesBtn, yesLabel, "", selYes, Pal::Accent());
            DrawButton(b, noBtn, noLabel, "", !selYes, Pal::Gray());
            DrawFooter(b, "左右: 選択  A: 決定  B: やめる");
            EndFrame();
        }
        return false;
    }

    namespace
    {
        u64 lastProgressDrawMs_ = 0;
        u64 lastProgressLineMs_ = 0;
        std::string lastProgressStep_;
        std::string cachedProgressRemark_;

        bool RenderProgressImpl(const std::string &title,
                                const std::string &step,
                                const std::string &detail,
                                u64 done,
                                u64 total,
                                bool isBytes,
                                const char *unit,
                                bool allowCancel)
        {
            if (!aptMainLoop())
                return true;
            hidScanInput();
            u32 down = hidKeysDown();
            u32 held = hidKeysHeld();
            bool cancelled = allowCancel && ((down & KEY_B) || (held & KEY_B));

            // 50ms 間隔（約20fps）でダンスと進捗バーを滑らかに描画しつつ I/O 速度を維持
            u64 now = osGetTime();
            bool forceDraw = cancelled || (total == 0) || (done == 0) || (done >= total) ||
                             (step != lastProgressStep_) || (lastProgressDrawMs_ == 0) ||
                             (now - lastProgressDrawMs_ >= 50);
            if (!forceDraw)
                return false;
            lastProgressDrawMs_ = now;
            lastProgressStep_ = step;

            if (cachedProgressRemark_.empty() || now - lastProgressLineMs_ >= 3500)
            {
                cachedProgressRemark_ = dialogue::PickProgressLine().text;
                lastProgressLineMs_ = now;
            }

            BeginFrame();
            Screen t = Top();
            guide::DrawTopBackground(t);
            DrawHeader(t, "べんり3GX マネージャー", "処理中");
            const bool showGuide = guide::IsEnabled() && guide::IsLoaded();
            const int cw = showGuide ? 268 : 364;
            const int cx = showGuide ? 10 : 18;
            FillCard(t, cx, 38, cw, 180, Pal::BgPanel(), Pal::Border());
            FillRect(t, cx + 1, 39, cw - 2, 24, Pal::BadgeBg());
            DrawHLine(t, cx + 1, 63, cw - 2, Pal::Border());
            DrawTextClipped(t, cx + 10, 43, cw - 20, title, Pal::Text());
            DrawTextClipped(t, cx + 10, 74, cw - 20, step, Pal::Text());
            DrawTextWrapped(t, cx + 10, 96, cw - 20, 3, detail, Pal::TextSub(), 17);
            float ratio = (total > 0) ? (float)((double)done / (double)total) : 0.0f;
            if (ratio > 1.0f)
                ratio = 1.0f;
            DrawProgressBar(t, cx + 10, 160, cw - 20, 16, ratio, Pal::Accent());
            char pct[96];
            if (total > 0)
            {
                unsigned p = (unsigned)(ratio * 100.0f + 0.5f);
                if (p > 100)
                    p = 100;
                if (isBytes)
                    std::snprintf(pct, sizeof(pct), "%u%% 完了  (%llu / %llu KB)", p,
                                  (unsigned long long)(done / 1024), (unsigned long long)((total + 1023) / 1024));
                else
                    std::snprintf(pct, sizeof(pct), "%u%% 完了  (%llu / %llu %s)", p,
                                  (unsigned long long)done, (unsigned long long)total, unit ? unit : "件");
            }
            else
            {
                std::snprintf(pct, sizeof(pct), "準備中... (お待ちください)");
            }
            DrawTextClipped(t, cx + 10, 184, cw - 20, pct, Pal::Accent());
            if (showGuide)
            {
                if (total > 0 && done >= total)
                    guide::DrawLily(t, guide::Expr::Happy);
                else
                    guide::DrawLilyDancing(t, now);
            }

            Screen b = Bottom();
            Clear(b, Pal::BgDark());
            DrawHeader(b, "処理中", "", false);
            FillCard(b, 16, 42, 288, 72, Pal::BgPanel(), Pal::Border());
            DrawTextWrapped(b, 26, 54, 268, 3, "処理中は電源を切らないでください。\n進捗バーが動いている間は正常です。", Pal::Text(), 19);
            guide::DrawSpeechBubble(b, 16, 126, 288, 78, cachedProgressRemark_, guide::Expr::Happy, dialogue::GetCharName());
            DrawFooter(b, allowCancel ? "B 長押し: 中止（安全にロールバック）" : "完了までお待ちください");
            EndFrame();
            return cancelled;
        }
    }

    bool RenderProgress(const std::string &title, const std::string &step, const std::string &detail, u64 done, u64 total, bool allowCancel)
    {
        return RenderProgressImpl(title, step, detail, done, total, true, "KB", allowCancel);
    }

    bool RenderProgressCount(const std::string &title, const std::string &step, const std::string &detail, u64 done, u64 total, const char *unit, bool allowCancel)
    {
        return RenderProgressImpl(title, step, detail, done, total, false, unit, allowCancel);
    }

    bool InputText(const std::string &hint, std::string &inOut, size_t maxLen)
    {
        SwkbdState swkbd;
        swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, (int)maxLen);
        swkbdSetHintText(&swkbd, hint.c_str());
        swkbdSetInitialText(&swkbd, inOut.c_str());
        swkbdSetButton(&swkbd, SWKBD_BUTTON_LEFT, "やめる", false);
        swkbdSetButton(&swkbd, SWKBD_BUTTON_RIGHT, "決定", true);
        swkbdSetFeatures(&swkbd, SWKBD_DARKEN_TOP_SCREEN | SWKBD_ALLOW_HOME);
        std::vector<char> buf(maxLen + 4, 0);
        SwkbdButton btn = swkbdInputText(&swkbd, buf.data(), (int)maxLen + 1);
        if (btn == SWKBD_BUTTON_RIGHT)
        {
            inOut = buf.data();
            return true;
        }
        return false;
    }
}
