#pragma once
#include <3ds.h>
#include <string>
#include <vector>
#include "ui_gfx.hpp"

namespace guide
{
    enum class Expr
    {
        Normal = 0,
        Happy = 1,
        Worried = 2,
        Surprised = 3,
    };

    bool Init();
    void Exit();
    bool IsLoaded();
    bool IsEnabled();
    void SetEnabled(bool on, bool saveToSd = true);
    void ToggleEnabled();

    // 現在のキャラ画像名・背景画像名（"" なら内蔵標準）
    std::string CurrentCharLabel();
    std::string CurrentBgLabel();

    // SD の /luma/plugins/benri_mgr/guide/ にある自分の画像 (.png / .bmp / .bin) 一覧
    std::vector<std::string> ListUserImages();

    // 自分の画像を案内キャラまたは上画面背景に設定する（空文字 "" で標準へ戻す）
    bool SetCustomCharImage(const std::string &fileName, std::string &errOut);
    bool SetCustomBgImage(const std::string &fileName, std::string &errOut);
    void ReloadImages();

    // 上画面背景（カスタム背景が設定されている場合のみ描画、未設定ならテーマ背景色）
    void DrawTopBackground(const ui::Screen &top);

    // 上画面右側に案内キャラを描画（SDの自分の画像があればそちら、なければ内蔵リリィ）
    void DrawLily(const ui::Screen &top, Expr expr);

    // ロード中・処理中のダンス演出（内蔵リリィ・自分の画像どちらでも軽快に踊る）
    void DrawLilyDancing(const ui::Screen &top, u64 nowMs);

    // 落ち着いた 3DS 標準風の案内メッセージ欄（キャラ名と右端ガイドを任意表示）
    void DrawSpeechBubble(const ui::Screen &top, int x, int y, int w, int h, const std::string &text, Expr expr,
                          const std::string &speakerName = "", const std::string &rightHint = "");

    inline int ContentCardW() { return (IsEnabled() && IsLoaded()) ? 266 : 380; }
}
