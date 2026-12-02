#pragma once
#include <3ds.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ui
{
    struct Color
    {
        u8 r, g, b;
        constexpr Color(u8 r_ = 0, u8 g_ = 0, u8 b_ = 0) : r(r_), g(g_), b(b_) {}
    };

    // テーマカラー一括定義（1か所で全画面の見た目を制御：3DS標準の落ち着いたライト / ダーク）
    struct ThemePalette
    {
        const char *name;
        Color bgDark;      // 画面ベース背景
        Color bgPanel;     // 上画面パネル背景
        Color bgCard;      // 一覧行・ボタン通常背景
        Color bgCardHi;    // 選択中背景
        Color shadow;      // 控えめな区切り補助色
        Color border;      // 標準枠線 (1px)
        Color borderHi;    // 選択枠線 (1px)
        Color headerBg;    // 上部バー背景（単色フラット）
        Color headerText;  // 上部バー文字色
        Color footer;      // 下部ガイドバー背景
        Color accent;      // 基調アクセント（落ち着いたスレートブルー）
        Color gold;        // 注意・補足ラベル色
        Color green;       // 正常・有効色
        Color orange;      // 警告・確認色
        Color red;         // エラー色
        Color gray;        // 無効・補助色
        Color text;        // 本文文字色
        Color textSub;     // 補足文字色
        Color badgeBg;     // 控えめなタグ背景色
        Color onBright;    // アクセント塗り上の文字色
    };

    constexpr int kThemeCount = 2;
    const ThemePalette &Theme();
    int GetThemeIndex();
    void SetThemeIndex(int idx, bool saveToSd = true);
    void CycleTheme();

    // 既存呼び出し互換のアクセサ（現在のテーマ色を返す）
    namespace Pal
    {
        inline Color BgDark() { return Theme().bgDark; }
        inline Color BgPanel() { return Theme().bgPanel; }
        inline Color BgCard() { return Theme().bgCard; }
        inline Color BgCardHi() { return Theme().bgCardHi; }
        inline Color Shadow() { return Theme().shadow; }
        inline Color Border() { return Theme().border; }
        inline Color BorderHi() { return Theme().borderHi; }
        inline Color Header() { return Theme().headerBg; }
        inline Color HeaderText() { return Theme().headerText; }
        inline Color Footer() { return Theme().footer; }
        inline Color Accent() { return Theme().accent; }
        inline Color Gold() { return Theme().gold; }
        inline Color Green() { return Theme().green; }
        inline Color Orange() { return Theme().orange; }
        inline Color Red() { return Theme().red; }
        inline Color Gray() { return Theme().gray; }
        inline Color Text() { return Theme().text; }
        inline Color TextSub() { return Theme().textSub; }
        inline Color BadgeBg() { return Theme().badgeBg; }
        inline Color OnBright() { return Theme().onBright; }
    }

    struct Rect
    {
        int x, y, w, h;
        bool Hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
        bool Hit(const touchPosition &tp) const { return Hit(tp.px, tp.py); }
    };

    struct Screen
    {
        u8 *fb = nullptr;
        int w = 0;
        int h = 0;
    };

    bool Init();
    void Exit();
    bool FontLoaded();
    u8 GetBatteryLevel();
    bool IsCharging();

    void BeginFrame();
    void EndFrame();
    Screen Top();
    Screen Bottom();

    // 基本図形描画
    void Clear(const Screen &s, Color c);
    void FillRect(const Screen &s, int x, int y, int w, int h, Color c);
    void DrawRect(const Screen &s, int x, int y, int w, int h, Color c);
    void FillCard(const Screen &s, int x, int y, int w, int h, Color bg, Color border, bool shadow = false);
    void DrawHLine(const Screen &s, int x, int y, int w, Color c);

    // 日本語テキスト描画（BIZ UDゴシック font.bcfnt）
    int MeasureText(const std::string &utf8);
    void DrawText(const Screen &s, int x, int y, const std::string &utf8, Color c);
    void DrawTextClipped(const Screen &s, int x, int y, int maxW, const std::string &utf8, Color c);
    void DrawTextCentered(const Screen &s, const Rect &r, const std::string &utf8, Color c);
    int DrawTextWrapped(const Screen &s, int x, int y, int maxW, int maxLines, const std::string &utf8, Color c, int lineH = 17);

    // 共通UIパーツ（フラット・3DS標準風）
    void DrawHeader(const Screen &s, const std::string &title, const std::string &rightTag = "", bool showSysStatus = true);
    void DrawFooter(const Screen &s, const std::string &guide);
    int DrawTag(const Screen &s, int x, int y, const std::string &label, Color textCol);
    int DrawBadge(const Screen &s, int x, int y, const std::string &label, Color bg, Color fg);
    int DrawBadge(const Screen &s, int x, int y, const std::string &label, Color bg);
    void DrawButton(const Screen &s, const Rect &r, const std::string &label, const std::string &sub, bool selected, Color accent);
    void DrawProgressBar(const Screen &s, int x, int y, int w, int h, float ratio, Color fill);

    // モーダル画面
    void ShowMessage(const std::string &title, const std::string &body, Color accent);
    bool AskConfirm(const std::string &title, const std::string &body, const std::string &yesLabel = "実行する", const std::string &noLabel = "やめる");
    bool RenderProgress(const std::string &title, const std::string &step, const std::string &detail, u64 done, u64 total, bool allowCancel = true);
    bool RenderProgressCount(const std::string &title, const std::string &step, const std::string &detail, u64 done, u64 total, const char *unit = "件", bool allowCancel = false);
    bool InputText(const std::string &hint, std::string &inOut, size_t maxLen = 220);
}
