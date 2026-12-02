#pragma once
#include <3ds.h>
#include <string>
#include "guide_lily.hpp"
#include "titles.hpp"

namespace dialogue
{
    struct Speech
    {
        guide::Expr expr = guide::Expr::Normal;
        std::string text;
    };

    enum class EventKind
    {
        Startup,
        Success,
        UpdateSuccess,
        RestoreSuccess,
        Error,
        Cancel,
        ThemeDark,
        ThemeLight,
        Reappear,
        ImageCharChanged,
        ImageBgChanged,
        ImageReset,
        CallChanged,
        NameChanged,
        LaunchConfirm,
        SerifReloaded,
    };

    struct EnvSnapshot
    {
        bool isNew3ds = true;
        bool wifiConnected = false;
        bool lumaOn = true;
        bool default3gx = false;
        u64 sdFreeBytes = 0;
        u8 batteryLevel = 5;
        bool charging = false;
        int importCount = 0;
        bool hasBackup = false;
    };

    void Init();
    void ReloadSerifFile();

    // キャラ名・呼び方の取得と変更（どちらもアプリ内・serif.txt の両方から変更可能）
    std::string GetCharName();
    std::string GetCallName();
    bool IsReplaceMode();
    int UserLineCount();
    int TotalBuiltInCount();

    bool SetCharName(const std::string &name);
    bool SetCallName(const std::string &call);
    void CyclePresetCallName(); // ご主人様 -> マスター -> ご主人様

    // ユーザー編集用 /luma/plugins/benri_mgr/guide/serif.txt ひな型を作成（既存は上書きしない）
    bool CreateSerifTemplate(std::string &summaryOut, std::string &errOut);

    // ユーザー操作があったフレームで呼ぶ（放置タイマーをリセット）
    void NotifyUserInput();

    // イベント反応を発火（数秒間優先表示される）
    void TriggerEvent(EventKind kind, const std::string &target = "", int count = 0);

    // 「話しかける」操作（R ボタン等）で状況・時間・気まぐれに応じた一言を返す
    void TriggerTalk(const EnvSnapshot &env);

    // 各画面・カーソルに応じた現在のセリフを取得（イベント優先 → 放置雑談 → カーソル/ソフト/環境）
    Speech GetForKey(const std::string &contextKey, const EnvSnapshot &env, const std::string &target = "", int count = 0);

    // 選択中ソフト専用のキーを返す（妖怪ウォッチ各作・とび森・内蔵AR・未登録・版数警告）
    std::string KeyForTitle(const benri_mgr::TitleEntry &t, bool patchMismatch);

    // 処理中・確認ダイアログ用の一言
    Speech PickProgressLine();
    Speech PickConfirmLine(const std::string &contextHint = "");
}
