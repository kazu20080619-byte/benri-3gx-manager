#pragma once
#include <3ds.h>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <sys/stat.h>
#include <vector>
#include "mbedtls/sha256.h"

namespace benri_mgr
{
    inline std::string BytesToHex(const u8 *data, size_t len)
    {
        static const char kHex[] = "0123456789abcdef";
        std::string out;
        out.resize(len * 2);
        for (size_t i = 0; i < len; ++i)
        {
            out[i * 2] = kHex[data[i] >> 4];
            out[i * 2 + 1] = kHex[data[i] & 0xF];
        }
        return out;
    }

    class Sha256Stream
    {
    public:
        Sha256Stream()
        {
            mbedtls_sha256_init(&ctx_);
            mbedtls_sha256_starts(&ctx_, 0);
        }
        ~Sha256Stream() { mbedtls_sha256_free(&ctx_); }

        void Update(const void *data, size_t len)
        {
            if (len > 0)
                mbedtls_sha256_update(&ctx_, static_cast<const unsigned char *>(data), len);
        }

        std::string FinalHex()
        {
            u8 digest[32] = {0};
            mbedtls_sha256_finish(&ctx_, digest);
            return BytesToHex(digest, 32);
        }

    private:
        mbedtls_sha256_context ctx_;
    };

    inline bool Sha256File(const std::string &path,
                           std::string &outHex,
                           u64 *outSize = nullptr,
                           const std::function<bool(u64, u64)> &cb = nullptr)
    {
        struct stat st{};
        u64 fileSz = (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) ? (u64)st.st_size : 0;
        FILE *f = std::fopen(path.c_str(), "rb");
        if (!f)
            return false;
        Sha256Stream sh;
        std::vector<u8> buf(32768);
        u64 total = 0;
        u64 lastCb = 0;
        for (;;)
        {
            size_t n = std::fread(buf.data(), 1, buf.size(), f);
            if (n > 0)
            {
                sh.Update(buf.data(), n);
                total += n;
                if (cb && (total - lastCb >= 131072 || (fileSz > 0 && total >= fileSz)))
                {
                    lastCb = total;
                    if (cb(total, fileSz))
                    {
                        std::fclose(f);
                        return false;
                    }
                }
            }
            if (n < buf.size())
            {
                bool err = std::ferror(f) != 0;
                std::fclose(f);
                if (err)
                    return false;
                break;
            }
        }
        outHex = sh.FinalHex();
        if (outSize)
            *outSize = total;
        return true;
    }
}
