#pragma once
#include <3ds.h>
#include <cstdint>
#include <functional>
#include <string>

namespace benri_mgr
{
    // true を返すとダウンロードを安全に中止する
    using ProgressCb = std::function<bool(u64 done, u64 total)>;

    namespace net
    {
        bool Init();
        void Exit();
        bool IsReady();

        // Google Drive 共有リンク / GitHub blob リンクを直接ダウンロード用 URL へ自動変換
        std::string NormalizeUrl(const std::string &url);

        // HTTP / HTTPS (TLS 1.2 & 1.3 via Mbed-TLS 3.6.8) でテキストを取得（最大 maxBytes）
        bool GetText(const std::string &url, std::string &outBody, std::string &errOut, size_t maxBytes = 512 * 1024);

        // HTTP / HTTPS でファイルへストリーミング保存し、同時に SHA-256 を計算する
        bool DownloadToFile(const std::string &url,
                            const std::string &dstPath,
                            std::string &outSha256,
                            u64 &outBytes,
                            const ProgressCb &cb,
                            std::string &errOut);
    }
}
