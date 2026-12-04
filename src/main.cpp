#include <3ds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "config_luma.hpp"
#include "file_import.hpp"
#include "generated_games.hpp"
#include "guide_dialogue.hpp"
#include "guide_lily.hpp"
#include "net_http.hpp"
#include "plugin_ops.hpp"
#include "titles.hpp"
#include "ui_gfx.hpp"
#include "updater.hpp"

using namespace benri_mgr;

// libctru crt0 のメインスレッドスタック既定値 (32KB) を 256KB へ拡張（CIA / CCI / 3DSX 全形式でスタック溢れ防止）
u32 __stacksize__ = 256 * 1024;

namespace
{
    enum class Page
    {
        Home,
        Titles,
        TitleDetail,
        Import,
        Update,
        Tools,
        GuideImages,
    };

    enum class TitleFilter
    {
        All = 0,
        DedicatedOnly = 1,
        EmbeddedAr = 2,
        Unregistered = 3,
    };

    struct AppState
    {
        Page page = Page::Home;
        SystemStatus sys{};
        std::vector<TitleEntry> titles;
        std::vector<ImportCandidate> imports;
        std::vector<std::string> guideImages;
        Manifest romfsPack{};
        bool romfsLoaded = false;
        Manifest sdPack{};
        bool sdPackLoaded = false;
        std::string repoUrl;
        bool hasToken = false;
        LiveUiSettings liveUi{};

        int homeCursor = 0;
        TitleFilter titleFilter = TitleFilter::All;
        int titleCursor = 0;
        int titleScroll = 0;
        u64 selectedTid = 0;
        int detailCursor = 0;
        int importCursor = 0;
        int importScroll = 0;
        int updateCursor = 0;
        int toolsCursor = 0;
        int guideCursor = 0;
        int guideScroll = 0;
        std::string guideNotice;
    };

    std::string FormatSize(u64 bytes)
    {
        char b[48];
        if (bytes >= 1024ULL * 1024ULL * 1024ULL)
            std::snprintf(b, sizeof(b), "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
        else if (bytes >= 1024ULL * 1024ULL)
            std::snprintf(b, sizeof(b), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else
            std::snprintf(b, sizeof(b), "%llu KB", (unsigned long long)((bytes + 1023) / 1024));
        return b;
    }

    const char *DefaultModeLabel(const SystemStatus &st)
    {
        if (!st.default3gxExists)
            return st.default3gxDisabledCopy ? "個別管理" : "未導入";
        if (st.default3gxFlavor == PluginFlavor::Analyzer)
            return "解析特化";
        if (st.default3gxFlavor == PluginFlavor::Universal)
            return "汎用AR";
        return "共通3GX";
    }

    const char *StateLabel(const TitleEntry &e)
    {
        switch (e.state)
        {
        case PluginState::DedicatedBenri:
            if (e.dedicatedFlavor == PluginFlavor::Analyzer)
                return "解析特化";
            return e.knownSupported ? "専用版" : "汎用AR";
        case PluginState::OtherPlugin:
            return "他作/自前";
        case PluginState::UsingDefault:
            return "共通3GX";
        case PluginState::Disabled:
            return "無効";
        }
        return "不明";
    }

    ui::Color StateColor(const TitleEntry &e)
    {
        switch (e.state)
        {
        case PluginState::DedicatedBenri:
            if (e.dedicatedFlavor == PluginFlavor::Analyzer)
                return ui::Pal::Accent();
            return e.knownSupported ? ui::Pal::Green() : ui::Pal::Gold();
        case PluginState::OtherPlugin:
            return ui::Pal::Orange();
        case PluginState::UsingDefault:
            return ui::Pal::Accent();
        case PluginState::Disabled:
            return ui::Pal::Gray();
        }
        return ui::Pal::Gray();
    }

    const char *ImportKindLabel(ImportFileKind k)
    {
        switch (k)
        {
        case ImportFileKind::Plugin3gx:
            return ".3gx";
        case ImportFileKind::CheatTxtAr:
            return "ARチート";
        case ImportFileKind::CheatTxtBenri:
            return "べんり表";
        case ImportFileKind::GameCia:
            return ".cia";
        case ImportFileKind::Game3ds:
            return ".3ds";
        case ImportFileKind::LegacyPlg:
            return "旧.plg";
        }
        return "不明";
    }

    ui::Color ImportKindColor(ImportFileKind k)
    {
        switch (k)
        {
        case ImportFileKind::Plugin3gx:
            return ui::Pal::Accent();
        case ImportFileKind::CheatTxtAr:
            return ui::Pal::Green();
        case ImportFileKind::CheatTxtBenri:
            return ui::Pal::Gold();
        case ImportFileKind::GameCia:
        case ImportFileKind::Game3ds:
            return ui::Pal::Orange();
        case ImportFileKind::LegacyPlg:
            return ui::Pal::Gray();
        }
        return ui::Pal::Gray();
    }

    const char *RepoSourceBadge(const std::string &url)
    {
        if (url.empty())
            return "未設定";
        if (url.find("drive.google.com") != std::string::npos || url.find("drive.usercontent.google.com") != std::string::npos)
            return "Google Drive";
        if (url.find("github.com") != std::string::npos || url.find("githubusercontent.com") != std::string::npos || url.find("github.io") != std::string::npos)
            return "GitHub";
        if (url.compare(0, 7, "http://") == 0)
            return "自宅Wi-Fi/HTTP";
        return "HTTPSサーバー";
    }

    std::string StartUiLabel(int mode, int ask)
    {
        if (mode < 0 && ask < 0)
            return "全体設定のまま";
        std::string m = (mode == 1) ? "便利パッド" : "CTRPF";
        std::string a = (ask == 0) ? "固定" : "毎回聞く";
        return m + " (" + a + ")";
    }

    std::vector<int> FilteredIndices(const AppState &app)
    {
        std::vector<int> out;
        for (int i = 0; i < (int)app.titles.size(); ++i)
        {
            const TitleEntry &e = app.titles[i];
            if (app.titleFilter == TitleFilter::All)
                out.push_back(i);
            else if (app.titleFilter == TitleFilter::DedicatedOnly && e.knownSupported)
                out.push_back(i);
            else if (app.titleFilter == TitleFilter::EmbeddedAr && e.hasEmbeddedAr && e.installed)
                out.push_back(i);
            else if (app.titleFilter == TitleFilter::Unregistered && !e.knownSupported)
                out.push_back(i);
        }
        return out;
    }

    const TitleEntry *FindByTid(const AppState &app, u64 tid)
    {
        for (const auto &t : app.titles)
            if (t.tid == tid)
                return &t;
        return nullptr;
    }

    void RefreshImports(AppState &app, bool showProgress = true)
    {
        app.imports = ScanImportCandidates(app.titles, showProgress);
        if (app.importCursor >= (int)app.imports.size())
            app.importCursor = std::max(0, (int)app.imports.size() - 1);
        app.importScroll = std::min(app.importScroll, app.importCursor);
    }

    dialogue::EnvSnapshot BuildEnv(const AppState &app)
    {
        dialogue::EnvSnapshot env{};
        env.isNew3ds = app.sys.isNew3ds;
        env.wifiConnected = app.sys.wifiConnected;
        env.lumaOn = app.sys.luma.pluginLoaderEnabled;
        env.default3gx = app.sys.default3gxExists;
        env.sdFreeBytes = app.sys.sdFreeBytes;
        env.batteryLevel = ui::GetBatteryLevel();
        env.charging = ui::IsCharging();
        env.importCount = (int)app.imports.size();
        std::string bakLbl;
        env.hasBackup = HasLastBackup(bakLbl);
        return env;
    }

    void RefreshGuideImages(AppState &app)
    {
        app.guideImages = guide::ListUserImages();
        int totalRows = 7 + (int)app.guideImages.size();
        if (app.guideCursor >= totalRows)
            app.guideCursor = std::max(0, totalRows - 1);
        app.guideScroll = std::min(app.guideScroll, app.guideCursor);
    }

    void RefreshAll(AppState &app, bool showProgress = false)
    {
        ScanSystemAndTitles(app.sys, app.titles, showProgress);
        app.sdPackLoaded = LoadSdPackManifest(app.sdPack);
        app.repoUrl = LoadRepoUrl();
        app.hasToken = HasAuthToken();
        app.liveUi = LoadLiveUiSettings();

        const Manifest *refPack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);
        for (auto &t : app.titles)
            t.hasDedicatedInPack = refPack && (refPack->FindDedicated3gx(t.tidStr) != nullptr);

        auto idxs = FilteredIndices(app);
        if (app.titleCursor >= (int)idxs.size())
            app.titleCursor = std::max(0, (int)idxs.size() - 1);
    }

    bool LaunchTitleNow(const TitleEntry &t, std::string &errOut)
    {
        if (!t.installed)
        {
            errOut = "このソフトは本体（SD / カートリッジ）に見つかりません。";
            return false;
        }
        u8 param[0x300] = {0};
        u8 hmac[0x20] = {0};
        u8 media = t.onGameCard ? (u8)MEDIATYPE_GAME_CARD : (u8)MEDIATYPE_SD;
        Result rc = APT_PrepareToDoApplicationJump(0, t.tid, media);
        if (R_FAILED(rc))
        {
            char b[96];
            std::snprintf(b, sizeof(b), "起動準備に失敗しました (%08lX)", (unsigned long)rc);
            errOut = b;
            return false;
        }
        gfxFlushBuffers();
        rc = APT_DoApplicationJump(param, sizeof(param), hmac);
        if (R_FAILED(rc))
        {
            char b[96];
            std::snprintf(b, sizeof(b), "ソフト起動に失敗しました (%08lX)", (unsigned long)rc);
            errOut = b;
            return false;
        }
        return true;
    }

    void ShowBootHealthCheck(const AppState &app)
    {
        struct stat st{};
        bool hasKanji = (stat("/luma/plugins/benri/kanji.txt", &st) == 0);
        bool hasYomi = (stat("/luma/plugins/benri/yomi.txt", &st) == 0);
        int dedicatedCnt = 0;
        for (const auto &t : app.titles)
            if (t.state == PluginState::DedicatedBenri)
                ++dedicatedCnt;

        bool lumaOk = app.sys.luma.pluginLoaderEnabled;
        bool plgOk = app.sys.default3gxExists || dedicatedCnt > 0;
        bool fontOk = app.sys.fontInstalled;
        bool dictOk = hasKanji && hasYomi;
        bool freeOk = app.sys.sdFreeBytes >= 50ULL * 1024ULL * 1024ULL;

        char body[512];
        std::snprintf(body, sizeof(body),
                      "[%s] Luma 読込 (%s)\n"
                      "[%s] 3GX (統合:%s / 個別:%d本)\n"
                      "[%s] 日本語フォント\n"
                      "[%s] 漢字・読み辞書\n"
                      "[%s] SD 空き (%s)\n"
                      "[更新元] %s%s",
                      lumaOk ? "OK" : "要ON", lumaOk ? "有効" : "OFF",
                      plgOk ? "OK" : "未導入", app.sys.default3gxExists ? "あり" : "なし", dedicatedCnt,
                      fontOk ? "OK" : "不足",
                      dictOk ? "OK" : "不足",
                      freeOk ? "OK" : "残少", FormatSize(app.sys.sdFreeBytes).c_str(),
                      RepoSourceBadge(app.repoUrl),
                      app.hasToken ? " (非公開)" : "");
        bool allOk = lumaOk && plgOk && fontOk && dictOk && freeOk;
        ui::ShowMessage(allOk ? "起動チェック：問題ありません" : "起動チェック：要確認の項目があります",
                        body, allOk ? ui::Pal::Green() : ui::Pal::Orange());
    }

    bool PickTargetSoftware(const AppState &app, const ImportCandidate &item, u64 &outTid, bool &outAsDefault)
    {
        outTid = 0;
        outAsDefault = false;

        struct Choice
        {
            std::string label;
            u64 tid = 0;
            bool isDefault = false;
            bool installed = false;
        };
        std::vector<Choice> choices;
        if (item.kind == ImportFileKind::Plugin3gx)
            choices.push_back({"[全ゲーム統合 default.3gx として配置]", 0, true, true});

        for (const auto &t : app.titles)
        {
            std::string lbl = (t.installed ? "" : "[未導入] ") + t.name + " (" + t.tidStr.substr(8) + ")";
            choices.push_back({lbl, t.tid, false, t.installed});
        }
        if (choices.empty())
            return false;

        int cur = 0;
        int scroll = 0;
        constexpr int kVis = 5;
        while (aptMainLoop())
        {
            hidScanInput();
            u32 down = hidKeysDown();
            u32 rep = hidKeysDownRepeat();
            touchPosition tp{};
            hidTouchRead(&tp);
            if (down & KEY_B)
                return false;
            if (rep & KEY_UP)
                cur = (cur + (int)choices.size() - 1) % (int)choices.size();
            if (rep & KEY_DOWN)
                cur = (cur + 1) % (int)choices.size();
            if (rep & KEY_L)
                cur = std::max(0, cur - kVis);
            if (rep & KEY_R)
                cur = std::min((int)choices.size() - 1, cur + kVis);
            if (cur < scroll)
                scroll = cur;
            if (cur >= scroll + kVis)
                scroll = cur - kVis + 1;

            bool pick = (down & KEY_A) != 0;
            if (down & KEY_TOUCH)
            {
                for (int i = 0; i < kVis && scroll + i < (int)choices.size(); ++i)
                {
                    ui::Rect r{10, 32 + i * 36, 294, 32};
                    if (r.Hit(tp))
                    {
                        if (cur == scroll + i)
                            pick = true;
                        else
                            cur = scroll + i;
                        break;
                    }
                }
            }
            if (pick)
            {
                outTid = choices[cur].tid;
                outAsDefault = choices[cur].isDefault;
                return true;
            }

            ui::BeginFrame();
            ui::Screen top = ui::Top();
            guide::DrawTopBackground(top);
            ui::DrawHeader(top, "適用先ソフトを選択", ImportKindLabel(item.kind));
            const int cw = guide::ContentCardW();
            ui::FillCard(top, 10, 34, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextClipped(top, 18, 44, cw - 16, "ファイル: " + item.fileName, ui::Pal::Text());
            if (!choices[cur].isDefault)
                ui::DrawTextClipped(top, 18, 66, cw - 16, "生成先: /luma/plugins/" + FormatTid(choices[cur].tid) + "/", ui::Pal::Accent());
            else
                ui::DrawTextClipped(top, 18, 66, cw - 16, "配置先: /luma/plugins/default.3gx", ui::Pal::Accent());
            ui::DrawTextWrapped(top, 18, 90, cw - 16, 3, "選択したソフト用の起動フォルダを自動で作成し、ファイルを配置します。", ui::Pal::TextSub(), 17);
            guide::DrawSpeechBubble(top, 10, 154, cw, 76, "適用先のソフトを下画面から選んでください。起動フォルダは自動で作成します。", guide::Expr::Normal);
            guide::DrawLily(top, guide::Expr::Normal);

            ui::Screen b = ui::Bottom();
            ui::Clear(b, ui::Pal::BgDark());
            ui::DrawHeader(b, "ソフト一覧 (" + std::to_string(choices.size()) + "件)", "", false);
            for (int i = 0; i < kVis && scroll + i < (int)choices.size(); ++i)
            {
                int idx = scroll + i;
                ui::Rect r{10, 32 + i * 36, 294, 32};
                ui::DrawButton(b, r, choices[idx].label, "", idx == cur, choices[idx].installed ? ui::Pal::Accent() : ui::Pal::Gray());
            }
            ui::DrawFooter(b, "上下/L・R: 移動  A: ここへ適用  B: やめる");
            ui::EndFrame();
        }
        return false;
    }

    void RunCustomOrOtherPicker(AppState &app, const TitleEntry &t)
    {
        std::vector<std::string> items;
        std::vector<bool> isRestore;
        if (!t.stashedOtherName.empty())
        {
            items.push_back("[退避から復元] " + t.stashedOtherName);
            isRestore.push_back(true);
        }
        std::vector<std::string> customs = ListCustom3gxFiles();
        for (const auto &c : customs)
        {
            items.push_back(c);
            isRestore.push_back(false);
        }

        if (items.empty())
        {
            ui::ShowMessage("カスタム / 他作 3GX が見つかりません",
                            "SD の下のフォルダに .3gx を配置すると、ここから導入できます。\n\n"
                            "/luma/plugins/benri_mgr/custom/\n\n"
                            "※退避済みの他作 3GX もここに表示されます。",
                            ui::Pal::Accent());
            return;
        }

        int cur = 0;
        int scroll = 0;
        constexpr int kVis = 5;
        while (aptMainLoop())
        {
            hidScanInput();
            u32 down = hidKeysDown();
            u32 rep = hidKeysDownRepeat();
            touchPosition tp{};
            hidTouchRead(&tp);
            if (down & KEY_B)
                return;
            if (rep & KEY_UP)
                cur = (cur + (int)items.size() - 1) % (int)items.size();
            if (rep & KEY_DOWN)
                cur = (cur + 1) % (int)items.size();
            if (cur < scroll)
                scroll = cur;
            if (cur >= scroll + kVis)
                scroll = cur - kVis + 1;

            bool pick = (down & KEY_A) != 0;
            if (down & KEY_TOUCH)
            {
                for (int i = 0; i < kVis && scroll + i < (int)items.size(); ++i)
                {
                    ui::Rect r{12, 34 + i * 36, 296, 32};
                    if (r.Hit(tp))
                    {
                        if (cur == scroll + i)
                            pick = true;
                        else
                            cur = scroll + i;
                        break;
                    }
                }
            }

            if (pick)
            {
                std::string sum, err;
                bool ok = false;
                if (isRestore[cur])
                {
                    const Manifest *pack = app.sdPackLoaded ? &app.sdPack : &app.romfsPack;
                    ok = ApplyTitleOptimization(t, TitleOptMode::RestoreOther, *pack, sum, err);
                }
                else
                {
                    ok = InstallCustom3gxForTitle(t, items[cur], sum, err);
                }
                ui::ShowMessage(ok ? "導入・復元が完了しました" : "処理に失敗しました", ok ? sum : err, ok ? ui::Pal::Green() : ui::Pal::Red());
                RefreshAll(app);
                return;
            }

            ui::BeginFrame();
            ui::Screen top = ui::Top();
            guide::DrawTopBackground(top);
            ui::DrawHeader(top, "カスタム / 他作 3GX の選択", "");
            const int cw = guide::ContentCardW();
            ui::FillCard(top, 10, 34, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextClipped(top, 18, 44, cw - 16, "対象: " + t.name, ui::Pal::Text());
            ui::DrawTextClipped(top, 18, 66, cw - 16, "ID: " + t.tidStr, ui::Pal::TextSub());
            ui::DrawTextWrapped(top, 18, 88, cw - 16, 3, "既存の .3gx は自動で退避されるため、あとから元に戻せます。", ui::Pal::TextSub(), 17);
            guide::DrawSpeechBubble(top, 10, 154, cw, 76, "導入または復元する .3gx を選んで A を押してください。", guide::Expr::Normal);
            guide::DrawLily(top, guide::Expr::Normal);

            ui::Screen b = ui::Bottom();
            ui::Clear(b, ui::Pal::BgDark());
            ui::DrawHeader(b, "3GX ファイル一覧 (" + std::to_string(items.size()) + "件)", "", false);
            for (int i = 0; i < kVis && scroll + i < (int)items.size(); ++i)
            {
                int idx = scroll + i;
                ui::Rect r{12, 34 + i * 36, 296, 32};
                ui::DrawButton(b, r, items[idx], "", idx == cur, ui::Pal::Accent());
            }
            ui::DrawFooter(b, "上下/タッチ: 選択  A: 導入  B: 戻る");
            ui::EndFrame();
        }
    }

    bool RelaunchSelfNow(std::string &errOut)
    {
        u8 param[0x300] = {0};
        u8 hmac[0x20] = {0};
        Result rc = APT_PrepareToDoApplicationJump(0, kSelfTitleId, MEDIATYPE_SD);
        if (R_FAILED(rc))
        {
            char b[96];
            std::snprintf(b, sizeof(b), "再起動準備に失敗しました (%08lX)\nHOME から開き直してください。", (unsigned long)rc);
            errOut = b;
            return false;
        }
        gfxFlushBuffers();
        rc = APT_DoApplicationJump(param, sizeof(param), hmac);
        if (R_FAILED(rc))
        {
            char b[96];
            std::snprintf(b, sizeof(b), "再起動に失敗しました (%08lX)\nHOME から開き直してください。", (unsigned long)rc);
            errOut = b;
            return false;
        }
        return true;
    }

    bool RunInstallCiaFlow(const std::string &ciaPath, const std::string &label, bool isSelf, bool askDeleteSource)
    {
        std::string err;
        auto instCb = [&](u64 d, u64 tot) -> bool {
            return ui::RenderProgress(isSelf ? "本体 CIA を更新中" : "CIA をインストール中",
                                      label + " (AM 書き込み)", ciaPath, d, tot, false);
        };
        bool ok = InstallSelfCia(ciaPath, instCb, err);
        if (!ok)
        {
            dialogue::TriggerEvent(dialogue::EventKind::Error);
            ui::ShowMessage("CIA の更新に失敗しました", err, ui::Pal::Red());
            return false;
        }
        dialogue::TriggerEvent(dialogue::EventKind::UpdateSuccess);
        if (askDeleteSource)
        {
            if (ui::AskConfirm("元の CIA を削除しますか？",
                               "インストールが完了しました。\nSD の空き容量を増やすため元の .cia を削除しますか？\n\n" + ciaPath,
                               "削除する", "残す"))
            {
                std::remove(ciaPath.c_str());
            }
        }
        if (isSelf)
        {
            if (ui::AskConfirm("本体を更新しました！",
                               "最新版のべんり3GX マネージャーをインストールしました。\n※古い RomFS との不整合を防ぐため、いま再起動をおすすめします。",
                               "今すぐ再起動", "あとで(HOMEへ)"))
            {
                std::string rerr;
                if (!RelaunchSelfNow(rerr))
                    ui::ShowMessage("手動で再起動してください", rerr, ui::Pal::Orange());
            }
        }
        else
        {
            ui::ShowMessage("CIA を更新・導入しました", label + "\nのインストールが完了しました。", ui::Pal::Green());
        }
        return true;
    }

    void RunOfficialSelfCiaUpdate(AppState &app)
    {
        ui::RenderProgress("GitHub 最新版を確認中", "manifest.txt を取得しています", kOfficialGithubReleaseUrl, 0, 0, false);
        Manifest online{};
        std::string err;
        if (!LoadOnlineManifest(kOfficialGithubReleaseUrl, online, err))
        {
            dialogue::TriggerEvent(dialogue::EventKind::Error);
            ui::ShowMessage("GitHub の確認に失敗しました",
                            err + "\n\nWi-Fi 接続を確認するか、SD にダウンロードした .cia から更新してください。",
                            ui::Pal::Red());
            return;
        }
        const ManifestFile *selfCia = online.FindSelfCia();
        if (!selfCia)
        {
            ui::ShowMessage("CIA 情報が見つかりません", "GitHub の manifest.txt に本体 CIA の項目がありませんでした。", ui::Pal::Orange());
            return;
        }
        const bool isSame = (!online.appVersion.empty() && online.appVersion == BENRI_MGR_VERSION);
        std::string msg = isSame
                              ? ("すでに最新版 (v" BENRI_MGR_VERSION ") です！\nサイズ: " + FormatSize(selfCia->size) +
                                 "\n\n念のため再ダウンロード＆上書きインストールしますか？")
                              : ("新しいバージョンが見つかりました！\n現在: v" BENRI_MGR_VERSION " -> 最新: v" +
                                 (online.appVersion.empty() ? online.version : online.appVersion) +
                                 " (" + FormatSize(selfCia->size) + ")\n\n"
                                 "SHA-256 検証付きでダウンロードし、このまま上書き更新しますか？");
        if (!ui::AskConfirm(isSame ? "最新版です" : "本体 CIA のアップデート", msg,
                            isSame ? "再導入する" : "今すぐ更新", "やめる"))
        {
            dialogue::TriggerEvent(dialogue::EventKind::Cancel);
            return;
        }

        const std::string tmpCia = "/luma/plugins/benri_mgr/self_update.cia.tmp";
        auto dlCb = [&](u64 d, u64 tot) -> bool {
            return ui::RenderProgress("本体 CIA をダウンロード中", "GitHub 公式 / SHA-256 検証", selfCia->relPath, d, tot ? tot : selfCia->size, true);
        };
        if (!FetchManifestFile(online, *selfCia, tmpCia, dlCb, err))
        {
            std::remove(tmpCia.c_str());
            dialogue::TriggerEvent(dialogue::EventKind::Error);
            ui::ShowMessage("本体 CIA の取得に失敗しました", err, ui::Pal::Red());
            return;
        }
        bool updated = RunInstallCiaFlow(tmpCia, "べんり3GXマネージャー v" + online.appVersion, true, false);
        std::remove(tmpCia.c_str());
        if (!updated)
            RefreshAll(app);
    }

    void RunLocalCiaUpdater(AppState &app)
    {
        ui::RenderProgressCount("SD の CIA を検索中", "ダウンロード済み .cia を探しています...", "/cias・/downloads・/benri_mgr 等", 1, 2, "段階", false);
        std::vector<CiaFileInfo> cias = ScanLocalCiaFiles();
        if (cias.empty())
        {
            ui::ShowMessage("SD に CIA が見つかりません",
                            "次のいずれかのフォルダへ .cia を置いてください:\n"
                            "・/cias/\n"
                            "・/downloads/\n"
                            "・/luma/plugins/benri_mgr/\n"
                            "・/（SD ルート）",
                            ui::Pal::Orange());
            return;
        }

        int cur = 0;
        int scroll = 0;
        constexpr int kVis = 5;
        while (aptMainLoop())
        {
            hidScanInput();
            u32 down = hidKeysDown();
            u32 rep = hidKeysDownRepeat();
            touchPosition tp{};
            hidTouchRead(&tp);

            if (down & KEY_B)
                return;
            if (down & KEY_Y)
            {
                cias = ScanLocalCiaFiles();
                if (cias.empty())
                    return;
                cur = std::min(cur, (int)cias.size() - 1);
                scroll = std::min(scroll, cur);
            }
            if (rep & KEY_UP)
                cur = (cur - 1 + (int)cias.size()) % (int)cias.size();
            if (rep & KEY_DOWN)
                cur = (cur + 1) % (int)cias.size();
            if (cur < scroll)
                scroll = cur;
            if (cur >= scroll + kVis)
                scroll = cur - kVis + 1;

            bool pick = (down & KEY_A) != 0;
            if (down & KEY_TOUCH)
            {
                for (int i = 0; i < kVis && scroll + i < (int)cias.size(); ++i)
                {
                    ui::Rect r{10, 34 + i * 36, 294, 32};
                    if (r.Hit(tp))
                    {
                        if (cur == scroll + i)
                            pick = true;
                        else
                            cur = scroll + i;
                        break;
                    }
                }
            }
            if (pick)
            {
                const CiaFileInfo &ci = cias[cur];
                const TitleEntry *existing = FindByTid(app, ci.titleId);
                std::string kind = ci.isSelf ? "マネージャー本体の上書き更新"
                                             : ((existing && existing->installed) ? "導入済みソフトの上書き更新" : "新規 CIA インストール");
                char msg[380];
                std::snprintf(msg, sizeof(msg),
                              "ファイル: %s\n場所: %s\nTitle ID: %s (v%u)\n大きさ: %s\n種別: %s\n\nインストール（更新）しますか？",
                              ci.fileName.c_str(), ci.path.c_str(), ci.tidStr.c_str(),
                              (unsigned)ci.titleVer, FormatSize(ci.size).c_str(), kind.c_str());
                if (ui::AskConfirm("ダウンロード済み CIA を更新導入", msg, "更新・導入", "やめる"))
                {
                    bool ok = RunInstallCiaFlow(ci.path, ci.fileName, ci.isSelf, true);
                    if (ok && ci.isSelf)
                        return;
                    RefreshAll(app);
                    cias = ScanLocalCiaFiles();
                    if (cias.empty())
                        return;
                    cur = std::min(cur, (int)cias.size() - 1);
                    scroll = std::min(scroll, cur);
                }
                continue;
            }

            ui::BeginFrame();
            ui::Screen t = ui::Top();
            guide::DrawTopBackground(t);
            ui::DrawHeader(t, "SD の CIA から更新・導入", std::to_string(cias.size()) + "件");
            const int cw = guide::ContentCardW();
            ui::FillCard(t, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
            const CiaFileInfo &sel = cias[cur];
            const TitleEntry *ex = FindByTid(app, sel.titleId);
            ui::DrawTextClipped(t, 18, 40, cw - 16, sel.fileName, ui::Pal::Text());
            ui::DrawTextClipped(t, 18, 60, cw - 16, "ID: " + sel.tidStr + "  v" + std::to_string(sel.titleVer), ui::Pal::TextSub());
            ui::DrawTextClipped(t, 18, 80, cw - 16, "大きさ: " + FormatSize(sel.size), ui::Pal::Text());
            ui::DrawTextClipped(t, 18, 100, cw - 16, "場所: " + sel.path, ui::Pal::TextSub());
            const char *badge = sel.isSelf ? "★ マネージャー本体 (上書き更新可)"
                                           : ((ex && ex->installed) ? "導入済み (上書き更新)" : "未導入 (新規インストール)");
            ui::DrawTextClipped(t, 18, 121, cw - 16, badge, sel.isSelf ? ui::Pal::Green() : ui::Pal::Accent());
            guide::DrawSpeechBubble(t, 10, 152, cw, 80,
                                    sel.isSelf ? "本体の更新用 CIA ね。ヘッダも確認済みだから、そのまま上書き更新できるわ。"
                                               : "ダウンロード済みの CIA を選んだわ。ID と容量を確認してから入れてね。",
                                    sel.isSelf ? guide::Expr::Happy : guide::Expr::Normal, dialogue::GetCharName());
            guide::DrawLily(t, sel.isSelf ? guide::Expr::Happy : guide::Expr::Normal);

            ui::Screen b = ui::Bottom();
            ui::Clear(b, ui::Pal::BgDark());
            ui::DrawHeader(b, "更新する .cia を選択", "Y:再検索", false);
            for (int i = 0; i < kVis && scroll + i < (int)cias.size(); ++i)
            {
                const CiaFileInfo &ci = cias[scroll + i];
                const TitleEntry *te = FindByTid(app, ci.titleId);
                std::string tag = ci.isSelf ? "[本体] " : ((te && te->installed) ? "[更新] " : "[新規] ");
                ui::Rect r{10, 34 + i * 36, 294, 32};
                ui::DrawButton(b, r, tag + ci.fileName, FormatSize(ci.size), cur == scroll + i,
                               ci.isSelf ? ui::Pal::Green() : ui::Pal::Accent());
            }
            ui::DrawFooter(b, "A: 更新導入  Y: 再検索  B: 戻る");
            ui::EndFrame();
        }
    }

    void RunPackApplyFlow(AppState &app, const Manifest &pack, const std::string &sourceName)
    {
        std::string body = "取得元: " + sourceName + "\n"
                           "版: " + pack.version + " (" + (pack.mode == "full" ? "全部入り" : "軽量版") + ")\n"
                           "項目数: " + std::to_string(pack.files.size()) + " 件\n\n"
                           "変更のあるファイルのみ SHA-256 を検証して差分更新します。";
        if (!ui::AskConfirm("更新を適用しますか？", body, "差分更新する", "やめる"))
        {
            dialogue::TriggerEvent(dialogue::EventKind::Cancel);
            return;
        }

        std::string summary, err;
        bool ok = ApplyDifferentialUpdate(app.sys, app.titles, pack, false, summary, err);
        if (!ok)
        {
            dialogue::TriggerEvent(dialogue::EventKind::Error);
            ui::ShowMessage("更新に失敗しました（元に戻しました）", err, ui::Pal::Red());
            RefreshAll(app);
            return;
        }
        dialogue::TriggerEvent(dialogue::EventKind::UpdateSuccess);
        ui::ShowMessage("更新が完了しました", summary, ui::Pal::Green());

        if (const ManifestFile *selfCia = pack.FindSelfCia())
        {
            if (!pack.appVersion.empty() && pack.appVersion != BENRI_MGR_VERSION)
            {
                std::string cmsg = "マネージャー本体の新版 (" + pack.appVersion + ") が含まれています。\n"
                                   "現在: " BENRI_MGR_VERSION " -> 新版: " + pack.appVersion + " (" + FormatSize(selfCia->size) + ")\n\n"
                                   "アプリ本体も更新しますか？";
                if (ui::AskConfirm("マネージャー本体の更新", cmsg, "本体も更新", "あとで"))
                {
                    std::string tmpCia = "/luma/plugins/benri_mgr/self_update.cia.tmp";
                    auto dlCb = [&](u64 d, u64 tot) -> bool {
                        return ui::RenderProgress("本体 CIA を取得中", "ダウンロード・SHA-256検証", selfCia->relPath, d, tot ? tot : selfCia->size, true);
                    };
                    if (!FetchManifestFile(pack, *selfCia, tmpCia, dlCb, err))
                    {
                        ui::ShowMessage("本体 CIA の取得に失敗しました", err, ui::Pal::Red());
                    }
                    else
                    {
                        bool instOk = RunInstallCiaFlow(tmpCia, "べんり3GXマネージャー v" + pack.appVersion, true, false);
                        std::remove(tmpCia.c_str());
                        if (instOk)
                            return; // 本体上書き後は古い RomFS を触らない
                    }
                }
            }
        }
        RefreshAll(app);
    }

    // ---- 各画面 ----

    void HandleHome(AppState &app, u32 down, u32 rep, const touchPosition &tp, bool &wantExit)
    {
        static const ui::Rect kBtns[5] = {
            {12, 31, 296, 34},
            {12, 68, 296, 34},
            {12, 105, 296, 34},
            {12, 142, 296, 34},
            {12, 179, 296, 34},
        };
        if (rep & KEY_UP)
            app.homeCursor = (app.homeCursor + 4) % 5;
        if (rep & KEY_DOWN)
            app.homeCursor = (app.homeCursor + 1) % 5;
        if (down & KEY_START)
        {
            wantExit = true;
            return;
        }
        if (down & KEY_X)
        {
            ShowBootHealthCheck(app);
            return;
        }
        if ((down & KEY_R) && !(hidKeysHeld() & KEY_L))
        {
            dialogue::TriggerTalk(BuildEnv(app));
            return;
        }

        int activate = -1;
        if (down & KEY_A)
            activate = app.homeCursor;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < 5; ++i)
            {
                if (kBtns[i].Hit(tp))
                {
                    app.homeCursor = i;
                    activate = i;
                    break;
                }
            }
        }

        if (activate == 0)
        {
            const Manifest *pack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);
            if (!pack)
            {
                ui::ShowMessage("パックが見つかりません", "内蔵パックの読み込みに失敗しました。", ui::Pal::Red());
            }
            else
            {
                bool hasDed = (pack->mode == "full");
                char msg[460];
                std::snprintf(msg, sizeof(msg),
                              "本体: %s / 検出: 専用 %d本・未登録 %d本\n"
                              "パック: %s (%s)\n\n"
                              "・妖怪ウォッチ/とび森 → フォルダ生成＋専用軽量版\n"
                              "・それ以外のソフト → 解析特化3GX (軽量0.8MB・汎用ARへ切替可)\n"
                              "・日本語フォント・辞書・Luma設定を一括適用",
                              app.sys.isNew3ds ? "New 3DS" : "Old 3DS",
                              app.sys.detectedKnownCount,
                              app.sys.detectedUnregisteredCount,
                              pack->version.c_str(),
                              hasDed ? "全部入り" : "軽量版");
                if (ui::AskConfirm("おまかせ一括導入を実行しますか？", msg, "導入する", "やめる"))
                {
                    std::string sum, err;
                    if (AutoOptimizeAll(app.sys, app.titles, *pack, hasDed, Default3gxMode::Analyzer, sum, err))
                    {
                        dialogue::TriggerEvent(dialogue::EventKind::Success);
                        ui::ShowMessage("導入・最適化が完了しました", sum, ui::Pal::Green());
                    }
                    else
                    {
                        dialogue::TriggerEvent(dialogue::EventKind::Error);
                        ui::ShowMessage("失敗しました（元に戻しました）", err, ui::Pal::Red());
                    }
                    RefreshAll(app);
                }
                else
                {
                    dialogue::TriggerEvent(dialogue::EventKind::Cancel);
                }
            }
        }
        else if (activate == 1)
        {
            app.page = Page::Titles;
        }
        else if (activate == 2)
        {
            RefreshImports(app);
            app.page = Page::Import;
        }
        else if (activate == 3)
        {
            app.page = Page::Update;
        }
        else if (activate == 4)
        {
            app.page = Page::Tools;
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "べんり3GX マネージャー", "v" BENRI_MGR_VERSION);

        const int cw = guide::ContentCardW();
        ui::FillCard(t, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());

        char line1[128];
        std::snprintf(line1, sizeof(line1), "本体: %s   空き: %s   表示: %s",
                      app.sys.isNew3ds ? "New3DS" : "Old3DS",
                      FormatSize(app.sys.sdFreeBytes).c_str(),
                      ui::Theme().name);
        ui::DrawTextClipped(t, 18, 39, cw - 16, line1, ui::Pal::Text());

        const char *modeStr = DefaultModeLabel(app.sys);
        ui::Color modeCol = app.sys.default3gxExists ? ui::Pal::Accent() : (app.sys.default3gxDisabledCopy ? ui::Pal::Green() : ui::Pal::Red());
        char lineState[128];
        std::snprintf(lineState, sizeof(lineState), "方式: %s   Luma: %s   フォント: %s",
                      modeStr,
                      app.sys.luma.pluginLoaderEnabled ? "有効" : "OFF",
                      app.sys.fontInstalled ? "済" : "未");
        ui::DrawTextClipped(t, 18, 59, cw - 16, lineState, app.sys.luma.pluginLoaderEnabled ? modeCol : ui::Pal::Orange());
        ui::DrawHLine(t, 18, 79, cw - 16, ui::Pal::Border());

        char line2[128];
        std::snprintf(line2, sizeof(line2), "導入版: %s",
                      app.sys.installedPackVer.empty() ? "未導入（内蔵 " BENRI_MGR_PACK_VERSION "）" : app.sys.installedPackVer.c_str());
        ui::DrawTextClipped(t, 18, 86, cw - 16, line2, ui::Pal::TextSub());

        char line3[160];
        std::snprintf(line3, sizeof(line3), "検出ソフト: 専用 %d本 / 未登録 %d本 (内蔵AR %d)",
                      app.sys.detectedKnownCount, app.sys.detectedUnregisteredCount, app.sys.detectedEmbeddedArCount);
        ui::DrawTextClipped(t, 18, 105, cw - 16, line3, ui::Pal::Text());

        char line4[128];
        std::snprintf(line4, sizeof(line4), "更新元: %s%s", RepoSourceBadge(app.repoUrl), app.hasToken ? " (非公開)" : "");
        ui::DrawTextClipped(t, 18, 124, cw - 16, line4, ui::Pal::TextSub());

        std::string homeKey = "home_" + std::to_string(app.homeCursor);
        dialogue::Speech sp = dialogue::GetForKey(homeKey, BuildEnv(app), "", (int)app.imports.size());
        guide::DrawSpeechBubble(t, 10, 152, cw, 80, sp.text, sp.expr, dialogue::GetCharName(), "R:話す");
        guide::DrawLily(t, sp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        ui::DrawHeader(b, "メインメニュー", "SELECT:明暗  L+R:画像", false);
        ui::DrawButton(b, kBtns[0], "かんたん導入・おまかせ最適化", "", app.homeCursor == 0, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[1], "タイトルごとの最適化・直接起動", "", app.homeCursor == 1, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[2], "ファイル自動取り込み・フォルダ生成", "", app.homeCursor == 2, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[3], "更新（GitHub / Drive / Wi-Fi / SD）", "", app.homeCursor == 3, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[4], "管理ツール・復元・キャラ/画像設定", "", app.homeCursor == 4, ui::Pal::Accent());
        ui::DrawFooter(b, "A: 開く  X: 診断  R: 話す  SELECT: 明暗");
        ui::EndFrame();
    }

    void HandleImport(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        constexpr int kVisible = 4;
        const int total = (int)app.imports.size();
        const Manifest *pack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);

        if (down & KEY_B)
        {
            app.page = Page::Home;
            return;
        }
        if (down & KEY_Y)
        {
            RefreshImports(app);
            return;
        }
        if ((rep & KEY_UP) && total > 0)
            app.importCursor = (app.importCursor + total - 1) % total;
        if ((rep & KEY_DOWN) && total > 0)
            app.importCursor = (app.importCursor + 1) % total;
        if ((rep & KEY_L) && total > 0)
            app.importCursor = std::max(0, app.importCursor - kVisible);
        if ((rep & KEY_R) && total > 0)
            app.importCursor = std::min(total - 1, app.importCursor + kVisible);
        if (app.importCursor < app.importScroll)
            app.importScroll = app.importCursor;
        if (app.importCursor >= app.importScroll + kVisible)
            app.importScroll = app.importCursor - kVisible + 1;

        if (down & KEY_X && pack)
        {
            if (total == 0)
            {
                if (ui::AskConfirm("全ソフトの3GXフォルダを一括生成",
                                   "本体に入っている全ソフト（未登録含む）の\n/luma/plugins/<ID>/ を自動生成し、\n専用軽量版または汎用3GXを適用しますか？",
                                   "一括生成する", "やめる"))
                {
                    std::string sum, err;
                    bool ok = EnsureFoldersForInstalledTitles(app.sys, app.titles, *pack, true, sum, err);
                    ui::ShowMessage(ok ? "一括生成が完了しました" : "一部失敗しました", ok ? sum : (sum + "\n" + err), ok ? ui::Pal::Green() : ui::Pal::Orange());
                    RefreshAll(app);
                }
            }
            else
            {
                int detectedCnt = 0;
                for (const auto &it : app.imports)
                    if (!it.detectedTids.empty())
                        ++detectedCnt;
                if (detectedCnt == 0)
                {
                    ui::ShowMessage("自動特定済みのファイルがありません", "各ファイルを A で選ぶと、適用先ソフトを手動選択してフォルダを自動生成できます。", ui::Pal::Orange());
                }
                else if (ui::AskConfirm("特定済みファイルを一括適用",
                                        "Title ID を特定できた " + std::to_string(detectedCnt) + " 件について、\n"
                                        "/luma/plugins/<ID>/ フォルダ生成と適用をまとめて実行しますか？",
                                        "一括適用する", "やめる"))
                {
                    std::string sum, err;
                    bool ok = BatchApplyDetectedImports(app.imports, *pack, app.titles, sum, err);
                    ui::ShowMessage(ok ? "一括適用が完了しました" : "一部失敗しました", ok ? sum : (sum + "\n" + err), ok ? ui::Pal::Green() : ui::Pal::Orange());
                    RefreshAll(app);
                    RefreshImports(app);
                }
            }
            return;
        }

        bool runOne = (down & KEY_A) != 0;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < kVisible && app.importScroll + i < total; ++i)
            {
                ui::Rect r{10, 34 + i * 44, 294, 40};
                if (r.Hit(tp))
                {
                    if (app.importCursor == app.importScroll + i)
                        runOne = true;
                    else
                        app.importCursor = app.importScroll + i;
                    break;
                }
            }
        }

        if (runOne && total > 0 && pack)
        {
            const ImportCandidate item = app.imports[app.importCursor];
            u64 chosenTid = 0;
            bool asDefault = false;

            if (item.detectedTids.empty())
            {
                if (!PickTargetSoftware(app, item, chosenTid, asDefault))
                    return;
            }
            else
            {
                std::string targetDesc = item.detectedTitleName + " (" + FormatTid(item.detectedTids[0]) + ")";
                if (item.detectedTids.size() > 1)
                    targetDesc += " ほか計 " + std::to_string(item.detectedTids.size()) + " 本";
                std::string body = "ファイル: " + item.fileName + "\n"
                                   "特定先: " + targetDesc + "\n"
                                   "根拠: " + item.detectedReason + "\n\n"
                                   "起動用フォルダを自動生成して適用しますか？";
                if (!ui::AskConfirm("フォルダ生成・ソフト適用", body, "適用する", "やめる"))
                    return;
            }

            std::string sum, err;
            bool ok = ApplyImportCandidate(item, chosenTid, asDefault, *pack, app.titles, sum, err);
            dialogue::TriggerEvent(ok ? dialogue::EventKind::Success : dialogue::EventKind::Error);
            ui::ShowMessage(ok ? "適用が完了しました" : "適用に失敗しました", ok ? sum : err, ok ? ui::Pal::Green() : ui::Pal::Red());
            RefreshAll(app);
            RefreshImports(app);
            return;
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "ファイル自動取り込み", std::to_string(total) + "件");

        const int cw = guide::ContentCardW();
        std::string impKey = "import_empty";

        if (total > 0)
        {
            const ImportCandidate &sel = app.imports[app.importCursor];
            ui::Color kc = ImportKindColor(sel.kind);
            ui::FillCard(t, 10, 32, cw, 118, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextClipped(t, 18, 39, cw - 16, sel.fileName, ui::Pal::Text());
            ui::DrawTextClipped(t, 18, 57, cw - 16, sel.fullPath + " (" + FormatSize(sel.fileSize) + ")", ui::Pal::TextSub());

            std::string statusLine = std::string("種別: ") + ImportKindLabel(sel.kind);
            if (!sel.detectedTids.empty())
                statusLine += "  /  判定: ID特定済";
            else if (sel.isUniversal3gx)
                statusLine += "  /  判定: 汎用3GX";
            else
                statusLine += "  /  判定: 手動選択";
            if (sel.cheatEntryCount > 0)
                statusLine += " (" + std::to_string(sel.cheatEntryCount) + "件)";
            ui::DrawTextClipped(t, 18, 76, cw - 16, statusLine, kc);

            if (!sel.detectedTids.empty())
            {
                ui::DrawTextClipped(t, 18, 96, cw - 16, "対象: " + sel.detectedTitleName, ui::Pal::Text());
                ui::DrawTextClipped(t, 18, 114, cw - 16, "生成先: /luma/plugins/" + FormatTid(sel.detectedTids[0]) + "/", ui::Pal::Green());
                ui::DrawTextClipped(t, 18, 132, cw - 16, "根拠: " + sel.detectedReason, ui::Pal::TextSub());
                impKey = (sel.kind == ImportFileKind::CheatTxtAr) ? "import_ar" : "import_detected";
            }
            else
            {
                ui::DrawTextClipped(t, 18, 98, cw - 16, "対象: 未特定（A でソフト一覧から選択）", ui::Pal::Orange());
                ui::DrawTextClipped(t, 18, 120, cw - 16, sel.detectedReason, ui::Pal::TextSub());
                impKey = "import_manual";
            }
        }
        else
        {
            ui::FillCard(t, 10, 32, cw, 118, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextClipped(t, 18, 40, cw - 16, "取り込み候補が見つかりません", ui::Pal::Text());
            ui::DrawTextWrapped(t, 18, 60, cw - 16, 5,
                                "以下の場所へ .3gx / チート .txt / .cia / .3ds を置くと自動検出します:\n"
                                "・/luma/plugins/benri_mgr/import/\n"
                                "・/cheats/  /luma/plugins/  SD直下",
                                ui::Pal::TextSub(), 17);
            impKey = "import_empty";
        }
        dialogue::Speech impSp = dialogue::GetForKey(impKey, BuildEnv(app));
        guide::DrawSpeechBubble(t, 10, 156, cw, 76, impSp.text, impSp.expr, dialogue::GetCharName());
        guide::DrawLily(t, impSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        char hdr[48];
        std::snprintf(hdr, sizeof(hdr), "%d / %d", total ? app.importCursor + 1 : 0, total);
        ui::DrawHeader(b, "検出ファイル一覧", hdr, false);

        for (int i = 0; i < kVisible && app.importScroll + i < total; ++i)
        {
            const int idx = app.importScroll + i;
            const ImportCandidate &c = app.imports[idx];
            bool sel = (idx == app.importCursor);
            int y = 34 + i * 44;
            ui::FillCard(b, 10, y, 294, 40, sel ? ui::Pal::BgCardHi() : ui::Pal::BgCard(), sel ? ui::Pal::BorderHi() : ui::Pal::Border());
            if (sel)
                ui::FillRect(b, 11, y + 1, 3, 38, ui::Pal::Accent());
            const char *tag = !c.detectedTids.empty() ? "特定済" : (c.isUniversal3gx ? "汎用" : "要選択");
            ui::Color tagCol = !c.detectedTids.empty() ? ui::Pal::Green() : (c.isUniversal3gx ? ui::Pal::Accent() : ui::Pal::Orange());
            int bw = ui::MeasureText(tag) + 10;
            ui::DrawTextClipped(b, 18, y + 4, 274 - bw, c.fileName, ui::Pal::Text());
            std::string sub = !c.detectedTids.empty() ? (c.detectedTitleName + " (" + FormatTid(c.detectedTids[0]).substr(8) + ")") : c.detectedReason;
            ui::DrawTextClipped(b, 18, y + 22, 278, sub, ui::Pal::TextSub());
            ui::DrawTag(b, 298 - bw, y + 4, tag, tagCol);
        }
        if (total > kVisible)
        {
            int barH = std::max(18, 172 * kVisible / total);
            int barY = 34 + (172 - barH) * app.importScroll / std::max(1, total - kVisible);
            ui::FillRect(b, 308, 34, 5, 172, ui::Pal::BadgeBg());
            ui::FillRect(b, 308, barY, 5, barH, ui::Pal::Accent());
        }
        ui::DrawFooter(b, total ? "A: 適用  X: 特定済み一括  Y: 再検索  B: 戻る" : "X: 全ソフトフォルダ生成  Y: 再検索  B: 戻る");
        ui::EndFrame();
    }

    void HandleTitles(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        static const ui::Rect kTabs[4] = {
            {6, 29, 74, 20},
            {84, 29, 74, 20},
            {162, 29, 74, 20},
            {240, 29, 74, 20},
        };
        static const char *kTabNames[4] = {"すべて", "専用12本", "内蔵AR", "未登録"};

        constexpr int kVisible = 4;
        if (down & KEY_B)
        {
            app.page = Page::Home;
            return;
        }
        if (down & KEY_Y)
        {
            app.titleFilter = static_cast<TitleFilter>(((int)app.titleFilter + 1) % 4);
            app.titleCursor = 0;
            app.titleScroll = 0;
        }
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < 4; ++i)
            {
                if (kTabs[i].Hit(tp))
                {
                    app.titleFilter = static_cast<TitleFilter>(i);
                    app.titleCursor = 0;
                    app.titleScroll = 0;
                    break;
                }
            }
        }

        std::vector<int> idxs = FilteredIndices(app);
        const int total = (int)idxs.size();
        if (app.titleCursor >= total)
            app.titleCursor = std::max(0, total - 1);

        if ((rep & KEY_UP) && total > 0)
            app.titleCursor = (app.titleCursor + total - 1) % total;
        if ((rep & KEY_DOWN) && total > 0)
            app.titleCursor = (app.titleCursor + 1) % total;
        if ((rep & KEY_L) && total > 0)
            app.titleCursor = std::max(0, app.titleCursor - kVisible);
        if ((rep & KEY_R) && total > 0)
            app.titleCursor = std::min(total - 1, app.titleCursor + kVisible);

        if (app.titleCursor < app.titleScroll)
            app.titleScroll = app.titleCursor;
        if (app.titleCursor >= app.titleScroll + kVisible)
            app.titleScroll = app.titleCursor - kVisible + 1;

        if (down & KEY_START && total > 0)
        {
            const TitleEntry &sel = app.titles[idxs[app.titleCursor]];
            if (sel.installed && ui::AskConfirm("このゲームを起動しますか？",
                                                sel.name + " (" + sel.tidStr + ")\n現在の方式: " + StateLabel(sel) + "\n\nHOME に戻らず直接ゲームを起動します。",
                                                "起動する", "やめる"))
            {
                std::string err;
                if (!LaunchTitleNow(sel, err))
                    ui::ShowMessage("起動に失敗しました", err, ui::Pal::Red());
            }
            return;
        }

        if (down & KEY_X)
        {
            const Manifest *pack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);
            Default3gxMode nextMode = Default3gxMode::Analyzer;
            std::string q;
            if (!app.sys.default3gxExists)
            {
                nextMode = Default3gxMode::Analyzer;
                q = "共通 default.3gx を『解析特化 3GX（軽量 約0.8MB）』にしますか？\n妖怪ウォッチ以外のソフトで探索・ポインタ追跡・HUD監視が軽快に動きます。";
            }
            else if (app.sys.default3gxFlavor == PluginFlavor::Analyzer)
            {
                nextMode = Default3gxMode::Universal;
                q = "共通 default.3gx を『汎用AR統合版（3.5MB・635本内蔵チート）』に切り替えますか？\n他ゲームで既成 Action Replay チートを使いたいときに便利です。";
            }
            else
            {
                nextMode = Default3gxMode::Off;
                q = "個別管理モード（default.3gx 無効）に切り替えますか？\n専用・個別配置したソフトのみで 3GX が動作します。";
            }
            if (pack && ui::AskConfirm("共通 default.3gx 方式の切替", q))
            {
                std::string sum, err;
                if (SetGlobalDefault3gxMode(nextMode, *pack, sum, err))
                    ui::ShowMessage("方式を切り替えました", sum, ui::Pal::Green());
                else
                    ui::ShowMessage("切り替えに失敗しました", err, ui::Pal::Red());
                RefreshAll(app);
            }
            return;
        }

        bool openDetail = (down & KEY_A) != 0;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < kVisible && app.titleScroll + i < total; ++i)
            {
                ui::Rect r{10, 54 + i * 39, 294, 35};
                if (r.Hit(tp))
                {
                    if (app.titleCursor == app.titleScroll + i)
                        openDetail = true;
                    else
                        app.titleCursor = app.titleScroll + i;
                    break;
                }
            }
        }
        if (openDetail && total > 0)
        {
            app.selectedTid = app.titles[idxs[app.titleCursor]].tid;
            app.detailCursor = 0;
            app.page = Page::TitleDetail;
            return;
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "タイトルごとの最適化", DefaultModeLabel(app.sys));

        const int cw = guide::ContentCardW();
        dialogue::Speech titleSp{};

        if (total > 0)
        {
            const TitleEntry &sel = app.titles[idxs[app.titleCursor]];
            ui::FillCard(t, 10, 32, cw, 118, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextClipped(t, 18, 39, cw - 16, sel.name, ui::Pal::Text());

            std::string meta = sel.tidStr + (sel.installed ? (sel.onGameCard ? " [カード]" : " [SD]") : " [未検出]");
            ui::DrawTextClipped(t, 18, 57, cw - 16, meta, sel.installed ? ui::Pal::TextSub() : ui::Pal::Gray());

            std::string stLine = std::string("方式: ") + StateLabel(sel) + (sel.knownSupported ? " / 専用対応" : " / 未登録");
            if (sel.hasEmbeddedAr)
                stLine += " / 内蔵AR";
            if (sel.hasMenuFile)
                stLine += " / 表あり";
            ui::DrawTextClipped(t, 18, 76, cw - 16, stLine, StateColor(sel));

            bool patchMismatch = false;
            std::string patchLine = "更新版: ";
            ui::Color patchCol = ui::Pal::TextSub();
            if (sel.hasPatch)
            {
                patchLine += "v" + std::to_string(sel.patchVer);
                if (sel.expectedPatchVer > 0)
                {
                    if (sel.patchVer == sel.expectedPatchVer)
                    {
                        patchLine += " (一致)";
                        patchCol = ui::Pal::Green();
                    }
                    else
                    {
                        patchLine += " (想定 v" + std::to_string(sel.expectedPatchVer) + ")";
                        patchCol = ui::Pal::Orange();
                        patchMismatch = true;
                    }
                }
            }
            else
            {
                patchLine += "未検出";
                if (sel.expectedPatchVer > 0 && sel.installed)
                {
                    patchLine += " (想定 v" + std::to_string(sel.expectedPatchVer) + ")";
                    patchCol = ui::Pal::Orange();
                    patchMismatch = true;
                }
            }
            ui::DrawTextClipped(t, 18, 95, cw - 16, patchLine, patchCol);
            ui::DrawTextClipped(t, 18, 113, cw - 16, "起動UI: " + StartUiLabel(sel.startUiMode, sel.startUiAsk), ui::Pal::Text());
            if (sel.state == PluginState::DedicatedBenri)
                ui::DrawTextClipped(t, 18, 131, cw - 16, "配置: benri.3gx (" + FormatSize(sel.dedicatedBytes) + ")", ui::Pal::Green());
            else if (sel.state == PluginState::OtherPlugin)
                ui::DrawTextClipped(t, 18, 131, cw - 16, "他作: " + sel.otherPluginName, ui::Pal::Orange());
            else
                ui::DrawTextClipped(t, 18, 131, cw - 16, sel.installed ? "START でそのまま起動できます" : "A で事前セットアップできます", ui::Pal::TextSub());

            std::string tKey = dialogue::KeyForTitle(sel, patchMismatch);
            titleSp = dialogue::GetForKey(tKey, BuildEnv(app), sel.name);
        }
        else
        {
            ui::FillCard(t, 10, 36, cw, 110, ui::Pal::BgPanel(), ui::Pal::Border());
            ui::DrawTextWrapped(t, 18, 62, cw - 16, 3, "この絞り込みに該当するタイトルがありません。", ui::Pal::TextSub(), 18);
            titleSp = {guide::Expr::Worried, "この絞り込みには見当たらないわね。Y か上のタブで切り替えてみて。"};
        }
        guide::DrawSpeechBubble(t, 10, 156, cw, 76, titleSp.text, titleSp.expr, dialogue::GetCharName());
        guide::DrawLily(t, titleSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        char hdr[48];
        std::snprintf(hdr, sizeof(hdr), "%d / %d", total ? app.titleCursor + 1 : 0, total);
        ui::DrawHeader(b, "ソフト一覧（全タイトル対応）", hdr, false);

        for (int i = 0; i < 4; ++i)
        {
            bool active = ((int)app.titleFilter == i);
            ui::FillCard(b, kTabs[i].x, kTabs[i].y, kTabs[i].w, kTabs[i].h, active ? ui::Pal::Accent() : ui::Pal::BgPanel(), active ? ui::Pal::Accent() : ui::Pal::Border(), false);
            ui::DrawTextCentered(b, kTabs[i], kTabNames[i], active ? ui::Pal::OnBright() : ui::Pal::TextSub());
        }

        for (int i = 0; i < kVisible && app.titleScroll + i < total; ++i)
        {
            const int idx = idxs[app.titleScroll + i];
            const TitleEntry &e = app.titles[idx];
            bool sel = (app.titleScroll + i == app.titleCursor);
            int y = 54 + i * 39;
            ui::FillCard(b, 10, y, 294, 35, sel ? ui::Pal::BgCardHi() : ui::Pal::BgCard(), sel ? ui::Pal::BorderHi() : ui::Pal::Border());
            if (sel)
                ui::FillRect(b, 11, y + 1, 3, 33, ui::Pal::Accent());
            int bw = ui::MeasureText(StateLabel(e)) + 10;
            int arW = (!e.knownSupported && e.hasEmbeddedAr) ? (ui::MeasureText("AR") + 10) : 0;
            int maxNameW = 286 - bw - arW - (arW ? 6 : 0) - 16;
            ui::DrawTextClipped(b, 18, y + 9, maxNameW, e.name, e.installed ? ui::Pal::Text() : ui::Pal::Gray());
            if (arW > 0)
                ui::DrawTag(b, 298 - bw - arW - 4, y + 9, "AR", ui::Pal::Green());
            ui::DrawTag(b, 298 - bw, y + 9, StateLabel(e), StateColor(e));
        }
        if (total > kVisible)
        {
            int barH = std::max(18, 152 * kVisible / total);
            int barY = 54 + (152 - barH) * app.titleScroll / std::max(1, total - kVisible);
            ui::FillRect(b, 308, 54, 5, 152, ui::Pal::BadgeBg());
            ui::FillRect(b, 308, barY, 5, barH, ui::Pal::Accent());
        }
        ui::DrawFooter(b, "A: 設定  START: 起動  Y: 絞込  X: 方式");
        ui::EndFrame();
    }

    void HandleTitleDetail(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        const TitleEntry *tpEntry = FindByTid(app, app.selectedTid);
        if (!tpEntry)
        {
            app.page = Page::Titles;
            return;
        }
        const TitleEntry t = *tpEntry;

        static const ui::Rect kBtns[6] = {
            {12, 32, 296, 28},
            {12, 63, 296, 28},
            {12, 94, 296, 28},
            {12, 125, 296, 28},
            {12, 156, 296, 28},
            {12, 187, 296, 26},
        };

        if (down & KEY_B)
        {
            app.page = Page::Titles;
            return;
        }
        if ((down & KEY_R) && !(hidKeysHeld() & KEY_L))
        {
            dialogue::TriggerTalk(BuildEnv(app));
            return;
        }
        if (down & KEY_START && t.installed)
        {
            dialogue::TriggerEvent(dialogue::EventKind::LaunchConfirm, t.name);
            if (ui::AskConfirm("このゲームを起動しますか？",
                               t.name + " (" + t.tidStr + ")\n現在の方式: " + StateLabel(t),
                               "起動する", "やめる"))
            {
                std::string err;
                if (!LaunchTitleNow(t, err))
                {
                    dialogue::TriggerEvent(dialogue::EventKind::Error);
                    ui::ShowMessage("起動に失敗しました", err, ui::Pal::Red());
                }
            }
            else
            {
                dialogue::TriggerEvent(dialogue::EventKind::Cancel);
            }
            return;
        }
        if (rep & KEY_UP)
            app.detailCursor = (app.detailCursor + 5) % 6;
        if (rep & KEY_DOWN)
            app.detailCursor = (app.detailCursor + 1) % 6;

        int act = -1;
        if (down & KEY_A)
            act = app.detailCursor;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < 6; ++i)
            {
                if (kBtns[i].Hit(tp))
                {
                    app.detailCursor = i;
                    act = i;
                    break;
                }
            }
        }

        const Manifest *pack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);
        if (act >= 0 && act <= 2 && pack)
        {
            std::string sum, err;
            bool ok = false;
            const bool useDedicated = (t.knownSupported && t.hasDedicatedInPack);
            if (act == 0)
            {
                if (useDedicated)
                    ok = ApplyTitleOptimization(t, TitleOptMode::Dedicated, *pack, sum, err);
                else
                    ok = ApplyTitleOptimization(t, TitleOptMode::InstallAnalyzerDedicated, *pack, sum, err);
            }
            else if (act == 1)
            {
                if (useDedicated)
                    ok = ApplyTitleOptimization(t, TitleOptMode::InstallAnalyzerDedicated, *pack, sum, err);
                else
                    ok = ApplyTitleOptimization(t, TitleOptMode::InstallUniversalDedicated, *pack, sum, err);
            }
            else if (act == 2)
                ok = ApplyTitleOptimization(t, TitleOptMode::Disable, *pack, sum, err);
            dialogue::TriggerEvent(ok ? dialogue::EventKind::Success : dialogue::EventKind::Error);
            ui::ShowMessage(ok ? "適用が完了しました" : "適用に失敗しました", ok ? sum : err, ok ? ui::Pal::Green() : ui::Pal::Red());
            RefreshAll(app);
            return;
        }
        else if (act == 3)
        {
            RunCustomOrOtherPicker(app, t);
            return;
        }
        else if (act == 4)
        {
            int nextMode = -1, nextAsk = -1;
            if (t.startUiMode < 0)
            {
                nextMode = 0;
                nextAsk = 0;
            }
            else if (t.startUiMode == 0 && t.startUiAsk == 0)
            {
                nextMode = 1;
                nextAsk = 0;
            }
            else if (t.startUiMode == 1 && t.startUiAsk == 0)
            {
                nextMode = 0;
                nextAsk = 1;
            }
            else
            {
                nextMode = -1;
                nextAsk = -1;
            }
            SaveTitleStartConfig(t.tidStr, nextMode, nextAsk);
            RefreshAll(app);
            return;
        }
        else if (act == 5)
        {
            std::string sum, err;
            bool ok = CreateMenuTemplateForTitle(t, sum, err);
            ui::ShowMessage(ok ? "メニュー表の準備が完了しました" : "作成に失敗しました", ok ? sum : err, ok ? ui::Pal::Green() : ui::Pal::Red());
            RefreshAll(app);
            return;
        }

        ui::BeginFrame();
        ui::Screen top = ui::Top();
        guide::DrawTopBackground(top);
        ui::DrawHeader(top, "個別設定: " + t.name, "");

        const int cw = guide::ContentCardW();
        ui::FillCard(top, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
        ui::DrawTextClipped(top, 18, 40, cw - 16, "状態: " + std::string(StateLabel(t)) + (t.knownSupported ? " (専用)" : " (未登録)"), StateColor(t));
        ui::DrawTextClipped(top, 18, 60, cw - 16, "ID: " + t.tidStr, ui::Pal::TextSub());
        ui::DrawTextClipped(top, 18, 80, cw - 16, "起動UI: " + StartUiLabel(t.startUiMode, t.startUiAsk), ui::Pal::Text());
        std::string info3 = "更新版: " + (t.hasPatch ? ("v" + std::to_string(t.patchVer)) : std::string("未検出"));
        if (t.hasEmbeddedAr)
            info3 += " / 内蔵ARあり";
        ui::DrawTextClipped(top, 18, 100, cw - 16, info3, t.hasEmbeddedAr ? ui::Pal::Green() : ui::Pal::TextSub());
        if (t.installed)
            ui::DrawTextClipped(top, 18, 122, cw - 16, "START でこのままゲームを起動できます", ui::Pal::Accent());

        const bool useDedicated = (t.knownSupported && t.hasDedicatedInPack);
        const char *btn0Title = useDedicated ? "フォルダ生成＋専用軽量版を適用" : "解析特化3GXを個別適用（軽量・おすすめ）";
        const char *btn1Title = useDedicated ? "解析特化3GXを個別適用（軽量・解析用）" : "汎用AR版を個別適用（635本内蔵チート）";
        const char *btn2Title = useDedicated ? "このタイトルの個別3GXを外す" : "個別3GXを外す（共通 default.3gx へ）";
        bool pm = (t.expectedPatchVer > 0 && t.installed && (!t.hasPatch || t.patchVer != t.expectedPatchVer));
        dialogue::Speech detSp = dialogue::GetForKey(dialogue::KeyForTitle(t, pm), BuildEnv(app), t.name);
        guide::DrawSpeechBubble(top, 10, 152, cw, 80, detSp.text, detSp.expr, dialogue::GetCharName(), "R:話す");
        guide::DrawLily(top, detSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        ui::DrawHeader(b, "操作を選択", t.installed ? "START:起動" : "", false);
        ui::DrawButton(b, kBtns[0], btn0Title, "", app.detailCursor == 0, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[1], btn1Title, "", app.detailCursor == 1, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[2], btn2Title, "", app.detailCursor == 2, ui::Pal::Accent());
        std::string customLbl = t.stashedOtherName.empty() ? "カスタム .3gx 導入 / 他作復元" : ("カスタム導入 / 復元: " + t.stashedOtherName);
        ui::DrawButton(b, kBtns[3], customLbl, "", app.detailCursor == 3, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[4], "起動時UI: " + StartUiLabel(t.startUiMode, t.startUiAsk), "", app.detailCursor == 4, ui::Pal::Accent());
        std::string menuLbl = t.hasMenuFile ? "メニュー表を確認 (/benri/<ID>.txt済)" : "メニュー表ひな型を作成 (/benri/<ID>.txt)";
        ui::DrawButton(b, kBtns[5], menuLbl, "", app.detailCursor == 5, ui::Pal::Accent());
        ui::DrawFooter(b, t.installed ? "A: 実行  START: ゲーム起動  B: 戻る" : "A: 実行  B: 一覧へ戻る");
        ui::EndFrame();
    }

    void HandleUpdate(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        static const ui::Rect kBtns[6] = {
            {12, 30, 296, 28},
            {12, 61, 296, 28},
            {12, 92, 296, 28},
            {12, 123, 296, 28},
            {12, 154, 296, 28},
            {12, 185, 296, 27},
        };
        if (down & KEY_B)
        {
            app.page = Page::Home;
            return;
        }
        if ((down & KEY_R) && !(hidKeysHeld() & KEY_L))
        {
            dialogue::TriggerTalk(BuildEnv(app));
            return;
        }
        if (rep & KEY_UP)
            app.updateCursor = (app.updateCursor + 5) % 6;
        if (rep & KEY_DOWN)
            app.updateCursor = (app.updateCursor + 1) % 6;

        int act = -1;
        if (down & KEY_A)
            act = app.updateCursor;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < 6; ++i)
            {
                if (kBtns[i].Hit(tp))
                {
                    app.updateCursor = i;
                    act = i;
                    break;
                }
            }
        }

        if (act == 0)
        {
            RunOfficialSelfCiaUpdate(app);
            return;
        }
        else if (act == 1)
        {
            RunLocalCiaUpdater(app);
            return;
        }
        else if (act == 2)
        {
            std::string targetUrl = app.repoUrl;
            if (targetUrl.empty())
            {
                if (ui::AskConfirm("GitHub 公式から確認しますか？",
                                   "更新元 URL が未設定です。\nGitHub 公式リリースから更新を確認しますか？\n（自宅 Wi-Fi や Drive を使う場合は下の『URL設定』で変更できます）",
                                   "GitHub 公式で確認", "やめる"))
                {
                    targetUrl = kOfficialGithubReleaseUrl;
                }
                else
                {
                    return;
                }
            }
            ui::RenderProgress("オンライン更新を確認中", "接続先: " + std::string(RepoSourceBadge(targetUrl)), targetUrl, 0, 0, false);
            Manifest online{};
            std::string err;
            if (!LoadOnlineManifest(targetUrl, online, err))
                ui::ShowMessage("更新確認に失敗しました", err + "\n\nWi-Fi・URL・共有設定を確認してください。", ui::Pal::Red());
            else
                RunPackApplyFlow(app, online, std::string(RepoSourceBadge(targetUrl)) + " (" + targetUrl + ")");
            return;
        }
        else if (act == 3)
        {
            app.sdPackLoaded = LoadSdPackManifest(app.sdPack);
            if (!app.sdPackLoaded)
                ui::ShowMessage("SD 更新パックが見つかりません",
                                "PC で make_release_pack.py を実行し、\nSD の /luma/plugins/benri_mgr/update/\nへコピーするとオフライン更新できます。",
                                ui::Pal::Orange());
            else
                RunPackApplyFlow(app, app.sdPack, "SD パック (/luma/plugins/benri_mgr/update)");
            return;
        }
        else if (act == 4)
        {
            if (!app.romfsLoaded)
                ui::ShowMessage("内蔵パック読込失敗", "RomFS の manifest.txt が見つかりません。", ui::Pal::Red());
            else
                RunPackApplyFlow(app, app.romfsPack, "CIA 内蔵パック（オフライン）");
            return;
        }
        else if (act == 5)
        {
            if (ui::AskConfirm("設定項目を選択",
                               "更新元 URL（repo.txt）と GitHub 非公開トークンのどちらを変更しますか？\n現在 URL: " +
                                   (app.repoUrl.empty() ? std::string("未設定（既定: GitHub公式）") : app.repoUrl),
                               "URL を変更", "トークン設定"))
            {
                std::string url = app.repoUrl.empty() ? std::string(kOfficialGithubReleaseUrl) : app.repoUrl;
                if (ui::InputText("GitHub / Google Drive / 自宅Wi-Fi URL", url, 220))
                {
                    if (SaveRepoUrl(url))
                    {
                        app.repoUrl = LoadRepoUrl();
                        ui::ShowMessage("URL を保存しました",
                                        "種別: " + std::string(RepoSourceBadge(app.repoUrl)) + "\n保存先: /luma/plugins/benri_mgr/repo.txt\n\n" + app.repoUrl,
                                        ui::Pal::Green());
                    }
                    else
                    {
                        ui::ShowMessage("保存に失敗しました", "SD カードの空き容量を確認してください。", ui::Pal::Red());
                    }
                }
            }
            else
            {
                std::string tok = "";
                if (ui::InputText("GitHub 非公開用トークン（空で解除）", tok, 160))
                {
                    if (SaveAuthToken(tok))
                    {
                        app.hasToken = HasAuthToken();
                        ui::ShowMessage(app.hasToken ? "非公開トークンを保存しました" : "トークンを解除しました",
                                        app.hasToken ? "非公開 GitHub リポジトリへの HTTPS 接続時のみ送信されます。"
                                                     : "token.txt を削除しました。",
                                        ui::Pal::Green());
                    }
                    else
                    {
                        ui::ShowMessage("保存に失敗しました", "SD カードの空き容量を確認してください。", ui::Pal::Red());
                    }
                }
            }
            return;
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "更新（本体 CIA / 3GX パック）", "v" BENRI_MGR_VERSION);

        const int cw = guide::ContentCardW();
        ui::FillCard(t, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
        ui::DrawTextClipped(t, 18, 40, cw - 16, "本体: v" BENRI_MGR_VERSION "  /  導入版: " + (app.sys.installedPackVer.empty() ? std::string("未導入") : app.sys.installedPackVer), ui::Pal::Text());
        ui::DrawTextClipped(t, 18, 59, cw - 16, "内蔵パック: " + (app.romfsLoaded ? app.romfsPack.version : std::string("なし")), ui::Pal::TextSub());
        ui::DrawTextClipped(t, 18, 78, cw - 16, "SDパック: " + (app.sdPackLoaded ? app.sdPack.version : std::string("なし")), app.sdPackLoaded ? ui::Pal::Green() : ui::Pal::Gray());
        std::string repoMeta = std::string("接続先: ") + (app.repoUrl.empty() ? "GitHub公式 (既定)" : RepoSourceBadge(app.repoUrl)) + (app.hasToken ? " / トークン済" : "");
        ui::DrawTextClipped(t, 18, 98, cw - 16, repoMeta, ui::Pal::Accent());
        ui::DrawTextClipped(t, 18, 118, cw - 16, app.repoUrl.empty() ? "URL: GitHub releases/latest (自動)" : app.repoUrl, ui::Pal::TextSub());

        dialogue::Speech upSp = dialogue::GetForKey("update_" + std::to_string(std::min(app.updateCursor, 4)), BuildEnv(app));
        guide::DrawSpeechBubble(t, 10, 152, cw, 80, upSp.text, upSp.expr, dialogue::GetCharName(), "R:話す");
        guide::DrawLily(t, upSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        ui::DrawHeader(b, "更新方法を選択", "", false);
        ui::DrawButton(b, kBtns[0], "本体 CIA を最新へ更新（GitHub 公式）", "", app.updateCursor == 0, ui::Pal::Green());
        ui::DrawButton(b, kBtns[1], "SD のダウンロード済み CIA を更新導入", "", app.updateCursor == 1, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[2], "オンライン差分更新（GitHub/Drive/Wi-Fi）", "", app.updateCursor == 2, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[3], "SD 更新パックから適用", "", app.updateCursor == 3, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[4], "CIA 内蔵パックから再導入・修復", "", app.updateCursor == 4, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[5], std::string("URL / トークン設定") + (app.hasToken ? " (トークン済)" : ""), "", app.updateCursor == 5, ui::Pal::Accent());
        ui::DrawFooter(b, "上下/タッチ: 選択  A: 実行  B: 戻る");
        ui::EndFrame();
    }

    void HandleGuideImages(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        constexpr int kFixedRows = 7;
        constexpr int kVisible = 5;
        const int total = kFixedRows + (int)app.guideImages.size();

        if (down & KEY_B)
        {
            app.page = Page::Tools;
            return;
        }
        if (down & KEY_Y)
        {
            guide::ReloadImages();
            dialogue::ReloadSerifFile();
            RefreshGuideImages(app);
            dialogue::TriggerEvent(dialogue::EventKind::SerifReloaded);
            return;
        }
        if (rep & KEY_UP)
            app.guideCursor = (app.guideCursor + total - 1) % total;
        if (rep & KEY_DOWN)
            app.guideCursor = (app.guideCursor + 1) % total;
        if (rep & KEY_L)
            app.guideCursor = std::max(0, app.guideCursor - kVisible);
        if (rep & KEY_R)
            app.guideCursor = std::min(total - 1, app.guideCursor + kVisible);
        if (app.guideCursor < app.guideScroll)
            app.guideScroll = app.guideCursor;
        if (app.guideCursor >= app.guideScroll + kVisible)
            app.guideScroll = app.guideCursor - kVisible + 1;

        bool actA = (down & KEY_A) != 0;
        bool actX = (down & KEY_X) != 0;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < kVisible && app.guideScroll + i < total; ++i)
            {
                ui::Rect r{10, 32 + i * 36, 294, 32};
                if (r.Hit(tp))
                {
                    if (app.guideCursor == app.guideScroll + i)
                        actA = true;
                    else
                        app.guideCursor = app.guideScroll + i;
                    break;
                }
            }
        }

        if (actA)
        {
            std::string err;
            if (app.guideCursor == 0)
            {
                bool wasOff = !guide::IsEnabled();
                guide::ToggleEnabled();
                if (wasOff && guide::IsEnabled())
                    dialogue::TriggerEvent(dialogue::EventKind::Reappear);
            }
            else if (app.guideCursor == 1)
            {
                dialogue::CyclePresetCallName();
            }
            else if (app.guideCursor == 2)
            {
                std::string nm = dialogue::GetCharName();
                if (ui::InputText("キャラ名を入力してください", nm, 24))
                    dialogue::SetCharName(nm);
            }
            else if (app.guideCursor == 3)
            {
                std::string sum;
                if (dialogue::CreateSerifTemplate(sum, err))
                {
                    dialogue::TriggerEvent(dialogue::EventKind::SerifReloaded);
                    ui::ShowMessage("自作セリフ帳 (serif.txt)", sum, ui::Pal::Green());
                }
                else
                {
                    dialogue::TriggerEvent(dialogue::EventKind::Error);
                    ui::ShowMessage("作成に失敗しました", err, ui::Pal::Red());
                }
            }
            else if (app.guideCursor == 4)
            {
                dialogue::TriggerTalk(BuildEnv(app));
            }
            else if (app.guideCursor == 5)
            {
                guide::SetCustomCharImage("", err);
                dialogue::TriggerEvent(dialogue::EventKind::ImageReset);
            }
            else if (app.guideCursor == 6)
            {
                guide::SetCustomBgImage("", err);
                dialogue::TriggerEvent(dialogue::EventKind::ImageBgChanged);
            }
            else
            {
                const std::string &fn = app.guideImages[app.guideCursor - kFixedRows];
                ui::RenderProgressCount("画像を読み込み中", fn, "案内画像へ変換しています...", 1, 2, "段階", false);
                if (guide::SetCustomCharImage(fn, err))
                    dialogue::TriggerEvent(dialogue::EventKind::ImageCharChanged, fn);
                else
                {
                    dialogue::TriggerEvent(dialogue::EventKind::Error);
                    ui::ShowMessage("画像の読み込みに失敗しました", err, ui::Pal::Red());
                }
            }
            return;
        }
        if (actX)
        {
            if (app.guideCursor == 1)
            {
                std::string cl = dialogue::GetCallName();
                if (ui::InputText("呼び方を入力（例: ご主人様 / マスター）", cl, 24))
                    dialogue::SetCallName(cl);
                return;
            }
            if (app.guideCursor >= kFixedRows)
            {
                std::string err;
                const std::string &fn = app.guideImages[app.guideCursor - kFixedRows];
                ui::RenderProgressCount("背景画像を読み込み中", fn, "上画面サイズへ変換しています...", 1, 2, "段階", false);
                if (guide::SetCustomBgImage(fn, err))
                    dialogue::TriggerEvent(dialogue::EventKind::ImageBgChanged, fn);
                else
                {
                    dialogue::TriggerEvent(dialogue::EventKind::Error);
                    ui::ShowMessage("背景の設定に失敗しました", err, ui::Pal::Red());
                }
                return;
            }
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "キャラ・画像・セリフ設定", std::to_string(app.guideImages.size()) + "枚");

        const int cw = guide::ContentCardW();
        ui::FillCard(t, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
        ui::DrawTextClipped(t, 18, 40, cw - 16, "名前: " + dialogue::GetCharName() + "   呼び方: " + dialogue::GetCallName(), ui::Pal::Text());
        char sLine[128];
        std::snprintf(sLine, sizeof(sLine), "セリフ: 内蔵 %d種 + 自作 %d種 (%s)",
                      dialogue::TotalBuiltInCount(), dialogue::UserLineCount(),
                      dialogue::IsReplaceMode() ? "置換" : "追加");
        ui::DrawTextClipped(t, 18, 59, cw - 16, sLine, ui::Pal::Accent());
        ui::DrawTextClipped(t, 18, 78, cw - 16, "案内画像: " + guide::CurrentCharLabel() + (guide::IsEnabled() ? "" : " (非表示)"), ui::Pal::Text());
        ui::DrawHLine(t, 18, 98, cw - 16, ui::Pal::Border());
        ui::DrawTextClipped(t, 18, 104, cw - 16, "背景: " + guide::CurrentBgLabel(), ui::Pal::TextSub());
        ui::DrawTextClipped(t, 18, 123, cw - 16, "場所: /luma/plugins/benri_mgr/guide/", ui::Pal::TextSub());

        dialogue::Speech gSp = dialogue::GetForKey("tools_0", BuildEnv(app));
        guide::DrawSpeechBubble(t, 10, 152, cw, 80, gSp.text, gSp.expr, dialogue::GetCharName());
        guide::DrawLily(t, gSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        ui::DrawHeader(b, "項目を選択", "Y:再読込", false);

        for (int i = 0; i < kVisible && app.guideScroll + i < total; ++i)
        {
            int idx = app.guideScroll + i;
            ui::Rect r{10, 32 + i * 36, 294, 32};
            std::string lbl;
            if (idx == 0)
                lbl = std::string("[表示] 案内表示: ") + (guide::IsEnabled() ? "ON -> OFF" : "OFF -> ON");
            else if (idx == 1)
                lbl = "[呼び方] " + dialogue::GetCallName() + " (A:切替 / X:自由入力)";
            else if (idx == 2)
                lbl = "[キャラ名] " + dialogue::GetCharName() + " (A:変更)";
            else if (idx == 3)
                lbl = "[自作セリフ] serif.txt 作成 / 再読込";
            else if (idx == 4)
                lbl = "[話しかける] ランダム会話を見る";
            else if (idx == 5)
                lbl = "[画像戻す] 案内画像を標準へ戻す";
            else if (idx == 6)
                lbl = "[背景戻す] 上画面の背景を外す";
            else
                lbl = "[画像] " + app.guideImages[idx - kFixedRows];
            ui::DrawButton(b, r, lbl, "", idx == app.guideCursor, ui::Pal::Accent());
        }
        if (total > kVisible)
        {
            int barH = std::max(18, 176 * kVisible / total);
            int barY = 32 + (176 - barH) * app.guideScroll / std::max(1, total - kVisible);
            ui::FillRect(b, 308, 32, 5, 176, ui::Pal::BadgeBg());
            ui::FillRect(b, 308, barY, 5, barH, ui::Pal::Accent());
        }
        const char *foot = "A: 実行  Y: 画像・セリフ再読込  B: 戻る";
        if (app.guideCursor == 1)
            foot = "A: ご主人様/マスター切替  X: 自由入力  B: 戻る";
        else if (app.guideCursor >= kFixedRows)
            foot = "A: 案内画像に適用  X: 背景に適用  Y: 再読込  B: 戻る";
        ui::DrawFooter(b, foot);
        ui::EndFrame();
    }

    void HandleTools(AppState &app, u32 down, u32 rep, const touchPosition &tp)
    {
        static const ui::Rect kBtns[6] = {
            {12, 32, 296, 28},
            {12, 63, 296, 28},
            {12, 94, 296, 28},
            {12, 125, 296, 28},
            {12, 156, 296, 28},
            {12, 187, 296, 26},
        };
        if (down & KEY_B)
        {
            app.page = Page::Home;
            return;
        }
        if ((down & KEY_R) && !(hidKeysHeld() & KEY_L))
        {
            dialogue::TriggerTalk(BuildEnv(app));
            return;
        }
        if (rep & KEY_UP)
            app.toolsCursor = (app.toolsCursor + 5) % 6;
        if (rep & KEY_DOWN)
            app.toolsCursor = (app.toolsCursor + 1) % 6;

        int act = -1;
        if (down & KEY_A)
            act = app.toolsCursor;
        if (down & KEY_TOUCH)
        {
            for (int i = 0; i < 6; ++i)
            {
                if (kBtns[i].Hit(tp))
                {
                    app.toolsCursor = i;
                    act = i;
                    break;
                }
            }
        }

        std::string bakLabel;
        bool hasBak = HasLastBackup(bakLabel);
        const Manifest *pack = app.sdPackLoaded ? &app.sdPack : (app.romfsLoaded ? &app.romfsPack : nullptr);

        if (act == 0)
        {
            app.guideNotice.clear();
            RefreshGuideImages(app);
            app.page = Page::GuideImages;
            return;
        }
        else if (act == 1)
        {
            if (!hasBak)
            {
                ui::ShowMessage("バックアップがありません", "まだ復元対象の操作履歴がありません。", ui::Pal::Gray());
            }
            else if (ui::AskConfirm("直前の状態へ戻しますか？", "対象: " + bakLabel + "\n\n直前の操作をすべて元に戻します。", "復元する", "やめる"))
            {
                std::string sum, err;
                bool ok = RestoreLastBackup(sum, err);
                dialogue::TriggerEvent(ok ? dialogue::EventKind::RestoreSuccess : dialogue::EventKind::Error);
                ui::ShowMessage(ok ? "復元が完了しました" : "一部復元できませんでした", ok ? sum : (sum + "\n" + err), ok ? ui::Pal::Green() : ui::Pal::Orange());
                RefreshAll(app);
            }
            else
            {
                dialogue::TriggerEvent(dialogue::EventKind::Cancel);
            }
            return;
        }
        else if (act == 2 && pack)
        {
            int totalInstalled = app.sys.detectedKnownCount + app.sys.detectedUnregisteredCount;
            if (ui::AskConfirm("全ソフトの3GXフォルダを一括生成",
                               "本体に入っている " + std::to_string(totalInstalled) + " 本すべての\n"
                               "/luma/plugins/<ID>/ フォルダを自動生成し、\n専用軽量版（未登録は汎用3GX）と Luma ON を適用しますか？",
                               "一括生成する", "やめる"))
            {
                std::string sum, err;
                bool ok = EnsureFoldersForInstalledTitles(app.sys, app.titles, *pack, true, sum, err);
                ui::ShowMessage(ok ? "一括生成が完了しました" : "一部失敗しました", ok ? sum : (sum + "\n" + err), ok ? ui::Pal::Green() : ui::Pal::Orange());
                RefreshAll(app);
            }
            return;
        }
        else if (act == 3)
        {
            ShowBootHealthCheck(app);
            return;
        }
        else if (act == 4)
        {
            bool next = !app.sys.luma.pluginLoaderEnabled;
            std::string err;
            if (SetLumaPluginLoader(next, err))
                ui::ShowMessage("Luma 設定を保存しました",
                                std::string("/luma/config.ini の plugin_loader_enabled を ") + (next ? "1 (ON)" : "0 (OFF)") + " に変更しました。\n"
                                "反映には本体再起動または Rosalina 設定が必要です。",
                                ui::Pal::Green());
            else
                ui::ShowMessage("Luma 設定の保存に失敗しました", err, ui::Pal::Red());
            RefreshAll(app);
            return;
        }
        else if (act == 5 && pack)
        {
            VerifyReport repVer = VerifyInstalledAgainstPack(*pack, app.titles);
            ui::ShowMessage("SHA-256 整合性チェック結果", repVer.detail, (repVer.missing == 0 && repVer.outdated == 0) ? ui::Pal::Green() : ui::Pal::Orange());
            return;
        }

        ui::BeginFrame();
        ui::Screen t = ui::Top();
        guide::DrawTopBackground(t);
        ui::DrawHeader(t, "管理ツール・復元・画像変更", "");

        const int cw = guide::ContentCardW();
        ui::FillCard(t, 10, 32, cw, 114, ui::Pal::BgPanel(), ui::Pal::Border());
        ui::DrawTextClipped(t, 18, 40, cw - 16, "案内画像: " + guide::CurrentCharLabel() + (guide::IsEnabled() ? "" : " (非表示)"), ui::Pal::Text());
        ui::DrawTextClipped(t, 18, 59, cw - 16, "退避: " + (hasBak ? bakLabel : std::string("なし")), hasBak ? ui::Pal::Green() : ui::Pal::Gray());
        ui::DrawTextClipped(t, 18, 78, cw - 16, std::string("Luma読込: ") + (app.sys.luma.pluginLoaderEnabled ? "有効" : "OFF") + "  /  表示: " + ui::Theme().name,
                            app.sys.luma.pluginLoaderEnabled ? ui::Pal::Accent() : ui::Pal::Orange());
        auto logs = ReadRecentLog(2);
        if (logs.empty())
            ui::DrawTextClipped(t, 18, 100, cw - 16, "直近ログ: なし", ui::Pal::Gray());
        else
            for (size_t i = 0; i < logs.size(); ++i)
                ui::DrawTextClipped(t, 18, 100 + (int)i * 17, cw - 16, logs[i], ui::Pal::TextSub());

        dialogue::Speech toolSp = dialogue::GetForKey("tools_" + std::to_string(app.toolsCursor), BuildEnv(app));
        guide::DrawSpeechBubble(t, 10, 152, cw, 80, toolSp.text, toolSp.expr, dialogue::GetCharName(), "R:話す");
        guide::DrawLily(t, toolSp.expr);

        ui::Screen b = ui::Bottom();
        ui::Clear(b, ui::Pal::BgDark());
        ui::DrawHeader(b, "管理ツール", "SELECT:明暗", false);
        ui::DrawButton(b, kBtns[0], "キャラ・呼び方・画像・セリフ設定", "", app.toolsCursor == 0, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[1], "直前の操作を元に戻す（復元）", "", app.toolsCursor == 1, hasBak ? ui::Pal::Accent() : ui::Pal::Gray());
        ui::DrawButton(b, kBtns[2], "本体全ソフトの3GXフォルダ一括生成", "", app.toolsCursor == 2, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[3], "3GX 起動チェック（環境診断）", "", app.toolsCursor == 3, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[4], std::string("Luma プラグイン読込: ") + (app.sys.luma.pluginLoaderEnabled ? "ON -> OFF" : "OFF -> ON"), "", app.toolsCursor == 4, ui::Pal::Accent());
        ui::DrawButton(b, kBtns[5], "SHA-256 整合性チェックを実行", "", app.toolsCursor == 5, ui::Pal::Accent());
        ui::DrawFooter(b, "A: 実行  R: 話す  B: 戻る");
        ui::EndFrame();
    }
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    romfsInit();
    amInit();
    acInit();
    psInit();
    ptmuInit();
    ui::Init();
    dialogue::Init();
    ui::RenderProgressCount("べんり3GX マネージャー 起動中", "案内キャラと内蔵パックを読み込み中...", "初回のみソフト一覧をスキャンします", 1, 3, "段階", false);
    guide::Init();

    AppState app{};
    app.romfsLoaded = LoadRomFsManifest(app.romfsPack);
    ui::RenderProgressCount("べんり3GX マネージャー 起動中", "本体ソフト一覧を読み込み中...", "SD・カートリッジを確認しています", 2, 3, "段階", false);
    RefreshAll(app, true);
    // 取り込みスキャンは起動時フリーズを防ぐため「ファイル自動取り込み」を開いたときに % 表示付きで実行

    bool wantExit = false;
    while (aptMainLoop() && !wantExit)
    {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        u32 rep = hidKeysDownRepeat();
        touchPosition tp{};
        hidTouchRead(&tp);

        if (down != 0)
            dialogue::NotifyUserInput();

        // SELECT で ライト / ダーク切替、L+R 同時押しで案内画像 ON/OFF
        if (down & KEY_SELECT)
        {
            ui::CycleTheme();
            dialogue::TriggerEvent(ui::GetThemeIndex() == 1 ? dialogue::EventKind::ThemeDark : dialogue::EventKind::ThemeLight);
        }
        if (((held & KEY_L) && (down & KEY_R)) || ((held & KEY_R) && (down & KEY_L)))
        {
            bool wasOff = !guide::IsEnabled();
            guide::ToggleEnabled();
            if (wasOff && guide::IsEnabled())
                dialogue::TriggerEvent(dialogue::EventKind::Reappear);
        }

        switch (app.page)
        {
        case Page::Home:
            HandleHome(app, down, rep, tp, wantExit);
            break;
        case Page::Titles:
            HandleTitles(app, down, rep, tp);
            break;
        case Page::TitleDetail:
            HandleTitleDetail(app, down, rep, tp);
            break;
        case Page::Import:
            HandleImport(app, down, rep, tp);
            break;
        case Page::Update:
            HandleUpdate(app, down, rep, tp);
            break;
        case Page::Tools:
            HandleTools(app, down, rep, tp);
            break;
        case Page::GuideImages:
            HandleGuideImages(app, down, rep, tp);
            break;
        }
    }

    net::Exit();
    guide::Exit();
    ui::Exit();
    ptmuExit();
    psExit();
    acExit();
    amExit();
    romfsExit();
    return 0;
}
