#include "net_http.hpp"
#include "sha256.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <malloc.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

namespace benri_mgr::net
{
    namespace
    {
        u32 *socBuf_ = nullptr;
        bool ready_ = false;
        bool psaInited_ = false;

        constexpr u32 kSocAlign = 0x1000;
        constexpr u32 kSocBufSize = 0x100000; // 1 MiB
        constexpr int kTimeoutSec = 15;
        bool gUserCancelled_ = false;

        struct ParsedUrl
        {
            bool https = false;
            std::string host;
            int port = 80;
            std::string path;
        };

        bool ParseUrl(const std::string &url, ParsedUrl &out)
        {
            out = ParsedUrl{};
            size_t pos = 0;
            if (url.compare(0, 8, "https://") == 0)
            {
                out.https = true;
                out.port = 443;
                pos = 8;
            }
            else if (url.compare(0, 7, "http://") == 0)
            {
                out.https = false;
                out.port = 80;
                pos = 7;
            }
            else
            {
                return false;
            }
            size_t slash = url.find('/', pos);
            std::string hostPort = (slash == std::string::npos) ? url.substr(pos) : url.substr(pos, slash - pos);
            out.path = (slash == std::string::npos) ? "/" : url.substr(slash);
            size_t colon = hostPort.rfind(':');
            if (colon != std::string::npos)
            {
                out.host = hostPort.substr(0, colon);
                out.port = std::atoi(hostPort.substr(colon + 1).c_str());
                if (out.port <= 0 || out.port > 65535)
                    return false;
            }
            else
            {
                out.host = hostPort;
            }
            return !out.host.empty();
        }

        std::string ResolveRedirect(const ParsedUrl &base, const std::string &loc)
        {
            if (loc.compare(0, 7, "http://") == 0 || loc.compare(0, 8, "https://") == 0)
                return loc;
            std::string prefix = (base.https ? "https://" : "http://") + base.host;
            if ((base.https && base.port != 443) || (!base.https && base.port != 80))
                prefix += ":" + std::to_string(base.port);
            if (!loc.empty() && loc[0] == '/')
                return prefix + loc;
            return prefix + "/" + loc;
        }

        bool WaitSocket(int fd, bool forWrite, int sec)
        {
            u64 startMs = osGetTime();
            u64 limitMs = (u64)sec * 1000ULL;
            while (osGetTime() - startMs < limitMs)
            {
                if (!aptMainLoop())
                {
                    gUserCancelled_ = true;
                    return false;
                }
                hidScanInput();
                if ((hidKeysDown() & KEY_B) || (hidKeysHeld() & KEY_B))
                {
                    gUserCancelled_ = true;
                    return false;
                }
                fd_set fds;
                FD_ZERO(&fds);
                FD_SET(fd, &fds);
                struct timeval tv{};
                tv.tv_sec = 0;
                tv.tv_usec = 200000; // 200ms 刻みで応答・B 中止を維持
                int r = select(fd + 1, forWrite ? nullptr : &fds, forWrite ? &fds : nullptr, nullptr, &tv);
                if (r > 0)
                    return true;
                if (r < 0 && errno != EINTR)
                    return false;
            }
            return false;
        }

        int ConnectTcp(const std::string &host, int port, std::string &errOut)
        {
            struct hostent *he = gethostbyname(host.c_str());
            if (!he || !he->h_addr_list || !he->h_addr_list[0])
            {
                errOut = "名前解決に失敗しました: " + host;
                return -1;
            }
            int fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0)
            {
                errOut = "ソケット作成に失敗しました";
                return -1;
            }
            int flags = fcntl(fd, F_GETFL, 0);
            if (flags >= 0)
                fcntl(fd, F_SETFL, flags | O_NONBLOCK);

            struct sockaddr_in sa{};
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)port);
            std::memcpy(&sa.sin_addr, he->h_addr_list[0], sizeof(sa.sin_addr));

            int rc = connect(fd, reinterpret_cast<struct sockaddr *>(&sa), sizeof(sa));
            if (rc < 0 && errno != EINPROGRESS)
            {
                close(fd);
                errOut = "サーバーへ接続できませんでした: " + host;
                return -1;
            }
            if (rc < 0)
            {
                if (!WaitSocket(fd, true, kTimeoutSec))
                {
                    close(fd);
                    errOut = "接続がタイムアウトしました: " + host;
                    return -1;
                }
                int soErr = 0;
                socklen_t len = sizeof(soErr);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len) < 0 || soErr != 0)
                {
                    close(fd);
                    errOut = "接続が拒否されました: " + host;
                    return -1;
                }
            }
            return fd;
        }

        struct BioCtx
        {
            int fd = -1;
        };

        int BioSend(void *ctx, const unsigned char *buf, size_t len)
        {
            int fd = static_cast<BioCtx *>(ctx)->fd;
            if (!WaitSocket(fd, true, kTimeoutSec))
                return MBEDTLS_ERR_SSL_TIMEOUT;
            ssize_t r = send(fd, buf, len, 0);
            if (r < 0)
            {
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    return MBEDTLS_ERR_SSL_WANT_WRITE;
                return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
            }
            return (int)r;
        }

        int BioRecv(void *ctx, unsigned char *buf, size_t len)
        {
            int fd = static_cast<BioCtx *>(ctx)->fd;
            if (!WaitSocket(fd, false, kTimeoutSec))
                return MBEDTLS_ERR_SSL_TIMEOUT;
            ssize_t r = recv(fd, buf, len, 0);
            if (r < 0)
            {
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    return MBEDTLS_ERR_SSL_WANT_READ;
                return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
            }
            return (int)r;
        }

        struct Conn
        {
            int fd = -1;
            bool useTls = false;
            BioCtx bio{};
            mbedtls_ssl_context ssl{};
            mbedtls_ssl_config conf{};
            mbedtls_ctr_drbg_context drbg{};
            mbedtls_entropy_context entropy{};
            mbedtls_x509_crt cacert{};
            bool tlsInit = false;

            ~Conn() { Close(); }

            void Close()
            {
                if (tlsInit)
                {
                    mbedtls_ssl_close_notify(&ssl);
                    mbedtls_x509_crt_free(&cacert);
                    mbedtls_ssl_free(&ssl);
                    mbedtls_ssl_config_free(&conf);
                    mbedtls_ctr_drbg_free(&drbg);
                    mbedtls_entropy_free(&entropy);
                    tlsInit = false;
                }
                if (fd >= 0)
                {
                    close(fd);
                    fd = -1;
                }
            }

            bool Open(const ParsedUrl &u, std::string &errOut)
            {
                fd = ConnectTcp(u.host, u.port, errOut);
                if (fd < 0)
                    return false;
                useTls = u.https;
                if (!useTls)
                    return true;

                if (!psaInited_)
                {
                    if (psa_crypto_init() == PSA_SUCCESS)
                        psaInited_ = true;
                }
                mbedtls_ssl_init(&ssl);
                mbedtls_ssl_config_init(&conf);
                mbedtls_ctr_drbg_init(&drbg);
                mbedtls_entropy_init(&entropy);
                mbedtls_x509_crt_init(&cacert);
                tlsInit = true;

                const char *pers = "benri3gx_mgr";
                int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                               reinterpret_cast<const unsigned char *>(pers), std::strlen(pers));
                if (rc != 0)
                {
                    errOut = "TLS 乱数初期化に失敗しました (" + std::to_string(rc) + ")";
                    return false;
                }
                rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
                if (rc != 0)
                {
                    errOut = "TLS 設定の初期化に失敗しました";
                    return false;
                }
                // 任意で SD に CA バンドルを置いた場合は証明書検証を有効化。通常は SHA-256 検証と組み合わせて動作
                struct stat cst{};
                if (stat("/luma/plugins/benri_mgr/cacert.pem", &cst) == 0 &&
                    mbedtls_x509_crt_parse_file(&cacert, "/luma/plugins/benri_mgr/cacert.pem") == 0)
                {
                    mbedtls_ssl_conf_ca_chain(&conf, &cacert, nullptr);
                    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
                }
                else
                {
                    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
                }
                mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);

                rc = mbedtls_ssl_setup(&ssl, &conf);
                if (rc != 0)
                {
                    errOut = "TLS セットアップに失敗しました";
                    return false;
                }
                // SNI（GitHub 等に必須）
                mbedtls_ssl_set_hostname(&ssl, u.host.c_str());
                bio.fd = fd;
                mbedtls_ssl_set_bio(&ssl, &bio, BioSend, BioRecv, nullptr);

                u64 hsStart = osGetTime();
                while ((rc = mbedtls_ssl_handshake(&ssl)) != 0)
                {
                    if (gUserCancelled_)
                    {
                        errOut = "ユーザーにより中止されました";
                        return false;
                    }
                    if (osGetTime() - hsStart > (u64)kTimeoutSec * 1000ULL)
                    {
                        errOut = "TLS 接続がタイムアウトしました";
                        return false;
                    }
                    if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE)
                    {
                        char eb[64];
                        std::snprintf(eb, sizeof(eb), "TLS 接続に失敗しました (-0x%04X)", (unsigned)(-rc));
                        errOut = eb;
                        return false;
                    }
                }
                return true;
            }

            bool WriteAll(const void *data, size_t len)
            {
                const u8 *p = static_cast<const u8 *>(data);
                size_t sent = 0;
                u64 startMs = osGetTime();
                while (sent < len)
                {
                    if (gUserCancelled_ || (osGetTime() - startMs > (u64)kTimeoutSec * 1000ULL))
                        return false;
                    int r = 0;
                    if (useTls)
                    {
                        r = mbedtls_ssl_write(&ssl, p + sent, len - sent);
                        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
                            continue;
                    }
                    else
                    {
                        if (!WaitSocket(fd, true, kTimeoutSec))
                            return false;
                        r = (int)send(fd, p + sent, len - sent, 0);
                        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                            continue;
                    }
                    if (r <= 0)
                        return false;
                    sent += (size_t)r;
                }
                return true;
            }

            // >0: 受信バイト数, 0: EOF, <0: エラー
            int ReadSome(u8 *buf, size_t cap)
            {
                u64 startMs = osGetTime();
                for (;;)
                {
                    if (gUserCancelled_ || (osGetTime() - startMs > (u64)kTimeoutSec * 1000ULL))
                        return -1;
                    if (useTls)
                    {
                        int r = mbedtls_ssl_read(&ssl, buf, cap);
                        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
                            continue;
                        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
                            return 0;
                        return r;
                    }
                    else
                    {
                        if (!WaitSocket(fd, false, kTimeoutSec))
                            return -1;
                        ssize_t r = recv(fd, buf, cap, 0);
                        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                            continue;
                        return (int)r;
                    }
                }
            }
        };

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

        // /luma/plugins/benri_mgr/token.txt（GitHub 非公開リポジトリ用 PAT）
        std::string LoadGitHubToken()
        {
            FILE *f = std::fopen("/luma/plugins/benri_mgr/token.txt", "rb");
            if (!f)
                return "";
            char buf[256] = {0};
            size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
            std::fclose(f);
            std::string s(buf, n);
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

        bool IsGitHubTokenHost(const std::string &host)
        {
            std::string h = Lower(host);
            return h == "github.com" || h == "raw.githubusercontent.com" || h == "api.github.com";
        }

        bool ExtractGoogleDriveId(const std::string &url, std::string &idOut)
        {
            // パターン1: drive.google.com/file/d/<ID>/...
            size_t p = url.find("/file/d/");
            if (p != std::string::npos)
            {
                p += 8;
                size_t e = url.find_first_of("/?&#", p);
                idOut = (e == std::string::npos) ? url.substr(p) : url.substr(p, e - p);
                return idOut.size() >= 10;
            }
            // パターン2: ?id=<ID> または &id=<ID>
            size_t q = url.find("?id=");
            if (q == std::string::npos)
                q = url.find("&id=");
            if (q != std::string::npos)
            {
                q += 4;
                size_t e = url.find_first_of("&#", q);
                idOut = (e == std::string::npos) ? url.substr(q) : url.substr(q, e - q);
                return idOut.size() >= 10;
            }
            return false;
        }

        bool FetchInternal(const std::string &url0,
                           const std::function<bool(const u8 *, size_t)> &sink,
                           const ProgressCb &cb,
                           std::string &errOut)
        {
            if (!ready_ && !Init())
            {
                errOut = "ネットワーク初期化（soc:U）に失敗しました";
                return false;
            }
            gUserCancelled_ = false;

            const std::string ghToken = LoadGitHubToken();
            std::string url = NormalizeUrl(url0);
            for (int hop = 0; hop < 8; ++hop)
            {
                ParsedUrl pu;
                if (!ParseUrl(url, pu))
                {
                    errOut = "URL の形式が正しくありません: " + url;
                    return false;
                }

                Conn conn;
                if (!conn.Open(pu, errOut))
                    return false;

                std::string req = "GET " + pu.path + " HTTP/1.1\r\n"
                                  "Host: " + pu.host + "\r\n"
                                  "User-Agent: Benri3GX-Manager/1.2\r\n"
                                  "Accept: */*\r\n";
                // GitHub 非公開リポジトリ用トークンは HTTPS の GitHub ドメインにのみ送信（安全配慮）
                if (pu.https && !ghToken.empty() && IsGitHubTokenHost(pu.host))
                    req += "Authorization: Bearer " + ghToken + "\r\n";
                req += "Connection: close\r\n\r\n";
                if (!conn.WriteAll(req.data(), req.size()))
                {
                    errOut = "HTTP リクエスト送信に失敗しました";
                    return false;
                }

                // レスポンスヘッダ読み取り
                std::string hdrBuf;
                std::vector<u8> rbuf(4096);
                size_t hdrEnd = std::string::npos;
                while (hdrEnd == std::string::npos)
                {
                    int n = conn.ReadSome(rbuf.data(), rbuf.size());
                    if (n <= 0)
                    {
                        errOut = "応答ヘッダを読み取れませんでした";
                        return false;
                    }
                    hdrBuf.append(reinterpret_cast<const char *>(rbuf.data()), (size_t)n);
                    hdrEnd = hdrBuf.find("\r\n\r\n");
                    if (hdrBuf.size() > 32768 && hdrEnd == std::string::npos)
                    {
                        errOut = "応答ヘッダが大きすぎます";
                        return false;
                    }
                }

                std::string headerPart = hdrBuf.substr(0, hdrEnd);
                std::string leftover = hdrBuf.substr(hdrEnd + 4);

                int status = 0;
                bool chunked = false;
                u64 contentLen = 0;
                bool hasContentLen = false;
                std::string location;

                size_t lineStart = 0;
                bool firstLine = true;
                while (lineStart < headerPart.size())
                {
                    size_t nl = headerPart.find("\r\n", lineStart);
                    std::string line = (nl == std::string::npos) ? headerPart.substr(lineStart) : headerPart.substr(lineStart, nl - lineStart);
                    lineStart = (nl == std::string::npos) ? headerPart.size() : nl + 2;
                    if (firstLine)
                    {
                        firstLine = false;
                        size_t sp = line.find(' ');
                        if (sp != std::string::npos)
                            status = std::atoi(line.c_str() + sp + 1);
                        continue;
                    }
                    size_t col = line.find(':');
                    if (col == std::string::npos)
                        continue;
                    std::string k = Lower(Trim(line.substr(0, col)));
                    std::string v = Trim(line.substr(col + 1));
                    if (k == "location")
                        location = v;
                    else if (k == "content-length")
                    {
                        contentLen = std::strtoull(v.c_str(), nullptr, 10);
                        hasContentLen = true;
                    }
                    else if (k == "transfer-encoding" && Lower(v).find("chunked") != std::string::npos)
                    {
                        chunked = true;
                    }
                }

                if (status >= 300 && status < 400 && !location.empty())
                {
                    url = ResolveRedirect(pu, location);
                    continue;
                }
                if (status < 200 || status >= 300)
                {
                    errOut = "サーバーがエラーを返しました (HTTP " + std::to_string(status) + ")";
                    return false;
                }

                u64 received = 0;
                u64 lastCb = 0;
                auto reportProgress = [&]() -> bool {
                    if (cb && (received - lastCb >= 16384 || received == contentLen))
                    {
                        lastCb = received;
                        if (cb(received, hasContentLen ? contentLen : 0))
                        {
                            errOut = "ユーザーにより中止されました";
                            return false;
                        }
                    }
                    return true;
                };

                if (!chunked)
                {
                    if (!leftover.empty())
                    {
                        if (!sink(reinterpret_cast<const u8 *>(leftover.data()), leftover.size()))
                            return false;
                        received += leftover.size();
                        if (!reportProgress())
                            return false;
                    }
                    while (!hasContentLen || received < contentLen)
                    {
                        int n = conn.ReadSome(rbuf.data(), rbuf.size());
                        if (n == 0)
                            break;
                        if (n < 0)
                        {
                            errOut = "ダウンロード中に通信が切れました";
                            return false;
                        }
                        if (!sink(rbuf.data(), (size_t)n))
                            return false;
                        received += (u64)n;
                        if (!reportProgress())
                            return false;
                    }
                    if (hasContentLen && received < contentLen)
                    {
                        errOut = "ファイルが途中で途切れました";
                        return false;
                    }
                }
                else
                {
                    // Transfer-Encoding: chunked のデコード
                    std::string buf = std::move(leftover);
                    auto fill = [&]() -> bool {
                        int n = conn.ReadSome(rbuf.data(), rbuf.size());
                        if (n <= 0)
                            return false;
                        buf.append(reinterpret_cast<const char *>(rbuf.data()), (size_t)n);
                        return true;
                    };
                    for (;;)
                    {
                        size_t crlf = buf.find("\r\n");
                        while (crlf == std::string::npos)
                        {
                            if (!fill())
                            {
                                errOut = "チャンク長を読み取れませんでした";
                                return false;
                            }
                            crlf = buf.find("\r\n");
                        }
                        std::string szStr = buf.substr(0, crlf);
                        size_t semi = szStr.find(';');
                        if (semi != std::string::npos)
                            szStr = szStr.substr(0, semi);
                        size_t chunkSz = (size_t)std::strtoull(szStr.c_str(), nullptr, 16);
                        buf.erase(0, crlf + 2);
                        if (chunkSz == 0)
                            break;
                        size_t rem = chunkSz;
                        while (rem > 0)
                        {
                            if (buf.empty() && !fill())
                            {
                                errOut = "チャンク受信中に通信が切れました";
                                return false;
                            }
                            size_t take = std::min(rem, buf.size());
                            if (!sink(reinterpret_cast<const u8 *>(buf.data()), take))
                                return false;
                            buf.erase(0, take);
                            rem -= take;
                            received += take;
                            if (!reportProgress())
                                return false;
                        }
                        // チャンク末尾の \r\n を消費
                        while (buf.size() < 2)
                        {
                            if (!fill())
                                break;
                        }
                        if (buf.size() >= 2 && buf[0] == '\r' && buf[1] == '\n')
                            buf.erase(0, 2);
                    }
                }
                if (cb)
                    cb(received, hasContentLen ? contentLen : received);
                return true;
            }
            errOut = "リダイレクト回数が上限を超えました";
            return false;
        }
    }

    bool Init()
    {
        if (ready_)
            return true;
        socBuf_ = static_cast<u32 *>(memalign(kSocAlign, kSocBufSize));
        if (!socBuf_)
            return false;
        if (R_FAILED(socInit(socBuf_, kSocBufSize)))
        {
            free(socBuf_);
            socBuf_ = nullptr;
            return false;
        }
        ready_ = true;
        return true;
    }

    void Exit()
    {
        if (ready_)
        {
            socExit();
            ready_ = false;
        }
        if (socBuf_)
        {
            free(socBuf_);
            socBuf_ = nullptr;
        }
    }

    bool IsReady() { return ready_; }

    std::string NormalizeUrl(const std::string &url0)
    {
        std::string u = Trim(url0);
        // Google Drive 共有URL → 直接ダウンロードURL (confirm=t 付き) へ自動変換
        if (u.find("drive.google.com/") != std::string::npos)
        {
            std::string id;
            if (ExtractGoogleDriveId(u, id))
                return "https://drive.usercontent.google.com/download?id=" + id + "&export=download&confirm=t";
        }
        // GitHub のブラウザ表示 URL (github.com/user/repo/blob/branch/path) → raw 直リンクへ自動変換
        const std::string gh = "https://github.com/";
        if (u.compare(0, gh.size(), gh) == 0)
        {
            size_t blob = u.find("/blob/", gh.size());
            if (blob != std::string::npos)
                return "https://raw.githubusercontent.com/" + u.substr(gh.size(), blob - gh.size()) + "/" + u.substr(blob + 6);
        }
        return u;
    }

    bool GetText(const std::string &url, std::string &outBody, std::string &errOut, size_t maxBytes)
    {
        outBody.clear();
        auto sink = [&](const u8 *d, size_t n) -> bool {
            if (outBody.size() + n > maxBytes)
            {
                errOut = "受信データが大きすぎます";
                return false;
            }
            outBody.append(reinterpret_cast<const char *>(d), n);
            return true;
        };
        return FetchInternal(url, sink, nullptr, errOut);
    }

    bool DownloadToFile(const std::string &url,
                        const std::string &dstPath,
                        std::string &outSha256,
                        u64 &outBytes,
                        const ProgressCb &cb,
                        std::string &errOut)
    {
        FILE *f = std::fopen(dstPath.c_str(), "wb");
        if (!f)
        {
            errOut = "保存先ファイルを開けませんでした: " + dstPath;
            return false;
        }
        Sha256Stream sha;
        u64 total = 0;
        bool writeErr = false;
        auto sink = [&](const u8 *d, size_t n) -> bool {
            if (std::fwrite(d, 1, n, f) != n)
            {
                writeErr = true;
                errOut = "SDカードへの書き込みに失敗しました（容量不足など）";
                return false;
            }
            sha.Update(d, n);
            total += n;
            return true;
        };
        bool ok = FetchInternal(url, sink, cb, errOut);
        if (std::fflush(f) != 0)
            writeErr = true;
        if (std::fclose(f) != 0)
            writeErr = true;
        if (!ok || writeErr)
        {
            std::remove(dstPath.c_str());
            return false;
        }
        outSha256 = sha.FinalHex();
        outBytes = total;
        return true;
    }
}
