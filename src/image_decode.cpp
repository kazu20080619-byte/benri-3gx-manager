#include "image_decode.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace img
{
    namespace
    {
        constexpr int kMaxDim = 1024;
        constexpr uint64_t kMaxPixels = 1024ULL * 1024ULL;
        constexpr size_t kMaxFileBytes = 4 * 1024 * 1024;

        inline uint16_t RdLE16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
        inline uint32_t RdLE32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
        inline uint32_t RdBE32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }

        // ---- RFC 1951 DEFLATE (zlib) Inflate ----
        struct BitReader
        {
            const uint8_t *data = nullptr;
            size_t size = 0;
            size_t pos = 0;
            uint32_t bitBuf = 0;
            int bitCnt = 0;

            bool Ensure(int n)
            {
                while (bitCnt < n)
                {
                    if (pos >= size)
                        return false;
                    bitBuf |= (uint32_t)data[pos++] << bitCnt;
                    bitCnt += 8;
                }
                return true;
            }

            bool ReadBits(int n, uint32_t &out)
            {
                if (n == 0)
                {
                    out = 0;
                    return true;
                }
                if (!Ensure(n))
                    return false;
                out = bitBuf & ((1u << n) - 1u);
                bitBuf >>= n;
                bitCnt -= n;
                return true;
            }

            void AlignByte()
            {
                int drop = bitCnt & 7;
                bitBuf >>= drop;
                bitCnt -= drop;
            }

            bool ReadByteAligned(uint8_t &out)
            {
                AlignByte();
                uint32_t v = 0;
                if (!ReadBits(8, v))
                    return false;
                out = (uint8_t)v;
                return true;
            }
        };

        struct HuffTable
        {
            static constexpr int kMaxBits = 15;
            int count[kMaxBits + 1] = {0};
            std::vector<int> symbols;

            bool Build(const uint8_t *lengths, int numSyms)
            {
                std::memset(count, 0, sizeof(count));
                for (int i = 0; i < numSyms; ++i)
                {
                    if (lengths[i] > kMaxBits)
                        return false;
                    count[lengths[i]]++;
                }
                count[0] = 0;
                int offs[kMaxBits + 1] = {0};
                int total = 0;
                for (int b = 1; b <= kMaxBits; ++b)
                {
                    offs[b] = total;
                    total += count[b];
                }
                symbols.assign(total, 0);
                for (int i = 0; i < numSyms; ++i)
                {
                    if (lengths[i] != 0)
                        symbols[offs[lengths[i]]++] = i;
                }
                return true;
            }

            bool Decode(BitReader &br, int &symOut) const
            {
                int code = 0;
                int first = 0;
                int index = 0;
                for (int len = 1; len <= kMaxBits; ++len)
                {
                    uint32_t bit = 0;
                    if (!br.ReadBits(1, bit))
                        return false;
                    code |= (int)bit;
                    int cnt = count[len];
                    if (code - cnt < first)
                    {
                        int idx = index + (code - first);
                        if (idx < 0 || idx >= (int)symbols.size())
                            return false;
                        symOut = symbols[idx];
                        return true;
                    }
                    index += cnt;
                    first = (first + cnt) << 1;
                    code <<= 1;
                }
                return false;
            }
        };

        bool ZlibInflate(const uint8_t *in, size_t inSize, std::vector<uint8_t> &out, size_t maxOut)
        {
            if (inSize < 6)
                return false;
            uint8_t cmf = in[0], flg = in[1];
            if ((cmf & 0x0F) != 8)
                return false;
            if (((cmf << 8) + flg) % 31 != 0)
                return false;
            size_t start = (flg & 0x20) ? 6 : 2;
            if (start >= inSize)
                return false;

            BitReader br{in + start, inSize - start, 0, 0, 0};
            out.clear();
            out.reserve(std::min(maxOut, (size_t)(4 * 1024 * 1024)));

            static const uint16_t kLenBase[29] = {
                3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
            static const uint8_t kLenExtra[29] = {
                0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
            static const uint16_t kDistBase[30] = {
                1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
            static const uint8_t kDistExtra[30] = {
                0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
                7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
            static const uint8_t kClOrder[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

            uint32_t bfinal = 0;
            do
            {
                uint32_t btype = 0;
                if (!br.ReadBits(1, bfinal) || !br.ReadBits(2, btype))
                    return false;

                if (btype == 0)
                {
                    uint8_t b0, b1, b2, b3;
                    if (!br.ReadByteAligned(b0) || !br.ReadByteAligned(b1) || !br.ReadByteAligned(b2) || !br.ReadByteAligned(b3))
                        return false;
                    uint16_t len = (uint16_t)(b0 | (b1 << 8));
                    uint16_t nlen = (uint16_t)(b2 | (b3 << 8));
                    if ((uint16_t)(len ^ 0xFFFFu) != nlen)
                        return false;
                    if (out.size() + len > maxOut)
                        return false;
                    for (uint16_t i = 0; i < len; ++i)
                    {
                        uint8_t b = 0;
                        if (!br.ReadByteAligned(b))
                            return false;
                        out.push_back(b);
                    }
                }
                else if (btype == 1 || btype == 2)
                {
                    HuffTable litLen, distTab;
                    if (btype == 1)
                    {
                        uint8_t ll[288];
                        for (int i = 0; i <= 143; ++i) ll[i] = 8;
                        for (int i = 144; i <= 255; ++i) ll[i] = 9;
                        for (int i = 256; i <= 279; ++i) ll[i] = 7;
                        for (int i = 280; i <= 287; ++i) ll[i] = 8;
                        uint8_t dl[32];
                        std::memset(dl, 5, sizeof(dl));
                        if (!litLen.Build(ll, 288) || !distTab.Build(dl, 32))
                            return false;
                    }
                    else
                    {
                        uint32_t hlit = 0, hdist = 0, hclen = 0;
                        if (!br.ReadBits(5, hlit) || !br.ReadBits(5, hdist) || !br.ReadBits(4, hclen))
                            return false;
                        int nLit = (int)hlit + 257;
                        int nDist = (int)hdist + 1;
                        int nCl = (int)hclen + 4;
                        if (nLit > 286 || nDist > 30)
                            return false;
                        uint8_t clLens[19] = {0};
                        for (int i = 0; i < nCl; ++i)
                        {
                            uint32_t v = 0;
                            if (!br.ReadBits(3, v))
                                return false;
                            clLens[kClOrder[i]] = (uint8_t)v;
                        }
                        HuffTable clTab;
                        if (!clTab.Build(clLens, 19))
                            return false;
                        std::vector<uint8_t> allLens(nLit + nDist, 0);
                        int idx = 0;
                        while (idx < nLit + nDist)
                        {
                            int sym = 0;
                            if (!clTab.Decode(br, sym))
                                return false;
                            if (sym < 16)
                            {
                                allLens[idx++] = (uint8_t)sym;
                            }
                            else if (sym == 16)
                            {
                                uint32_t rep = 0;
                                if (idx == 0 || !br.ReadBits(2, rep))
                                    return false;
                                int cnt = (int)rep + 3;
                                uint8_t prev = allLens[idx - 1];
                                if (idx + cnt > nLit + nDist)
                                    return false;
                                while (cnt--)
                                    allLens[idx++] = prev;
                            }
                            else if (sym == 17)
                            {
                                uint32_t rep = 0;
                                if (!br.ReadBits(3, rep))
                                    return false;
                                int cnt = (int)rep + 3;
                                if (idx + cnt > nLit + nDist)
                                    return false;
                                while (cnt--)
                                    allLens[idx++] = 0;
                            }
                            else if (sym == 18)
                            {
                                uint32_t rep = 0;
                                if (!br.ReadBits(7, rep))
                                    return false;
                                int cnt = (int)rep + 11;
                                if (idx + cnt > nLit + nDist)
                                    return false;
                                while (cnt--)
                                    allLens[idx++] = 0;
                            }
                            else
                            {
                                return false;
                            }
                        }
                        if (!litLen.Build(allLens.data(), nLit) || !distTab.Build(allLens.data() + nLit, nDist))
                            return false;
                    }

                    for (;;)
                    {
                        int sym = 0;
                        if (!litLen.Decode(br, sym))
                            return false;
                        if (sym < 256)
                        {
                            if (out.size() >= maxOut)
                                return false;
                            out.push_back((uint8_t)sym);
                        }
                        else if (sym == 256)
                        {
                            break;
                        }
                        else
                        {
                            int li = sym - 257;
                            if (li < 0 || li >= 29)
                                return false;
                            uint32_t extra = 0;
                            if (!br.ReadBits(kLenExtra[li], extra))
                                return false;
                            size_t length = kLenBase[li] + extra;
                            int dsym = 0;
                            if (!distTab.Decode(br, dsym) || dsym < 0 || dsym >= 30)
                                return false;
                            uint32_t dextra = 0;
                            if (!br.ReadBits(kDistExtra[dsym], dextra))
                                return false;
                            size_t dist = kDistBase[dsym] + dextra;
                            if (dist == 0 || dist > out.size() || out.size() + length > maxOut)
                                return false;
                            for (size_t i = 0; i < length; ++i)
                            {
                                uint8_t b = out[out.size() - dist];
                                out.push_back(b);
                            }
                        }
                    }
                }
                else
                {
                    return false;
                }
            } while (!bfinal);
            return true;
        }

        inline uint8_t Paeth(uint8_t a, uint8_t b, uint8_t c)
        {
            int p = (int)a + (int)b - (int)c;
            int pa = std::abs(p - (int)a);
            int pb = std::abs(p - (int)b);
            int pc = std::abs(p - (int)c);
            if (pa <= pb && pa <= pc)
                return a;
            if (pb <= pc)
                return b;
            return c;
        }

        bool DecodePng(const std::vector<uint8_t> &raw, RgbaImage &out, std::string &errOut)
        {
            static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
            if (raw.size() < 33 || std::memcmp(raw.data(), kSig, 8) != 0)
                return false;

            int w = 0, h = 0;
            uint8_t bitDepth = 0, colorType = 0, interlace = 0;
            bool gotIhdr = false;
            std::vector<uint8_t> idat, plte, trns;

            size_t pos = 8;
            while (pos + 12 <= raw.size())
            {
                uint32_t len = RdBE32(raw.data() + pos);
                const char *type = reinterpret_cast<const char *>(raw.data() + pos + 4);
                pos += 8;
                if (pos + len + 4 > raw.size())
                    break;
                const uint8_t *chunk = raw.data() + pos;
                if (std::memcmp(type, "IHDR", 4) == 0 && len >= 13)
                {
                    w = (int)RdBE32(chunk + 0);
                    h = (int)RdBE32(chunk + 4);
                    bitDepth = chunk[8];
                    colorType = chunk[9];
                    interlace = chunk[12];
                    gotIhdr = true;
                }
                else if (std::memcmp(type, "PLTE", 4) == 0)
                {
                    plte.assign(chunk, chunk + len);
                }
                else if (std::memcmp(type, "tRNS", 4) == 0)
                {
                    trns.assign(chunk, chunk + len);
                }
                else if (std::memcmp(type, "IDAT", 4) == 0)
                {
                    idat.insert(idat.end(), chunk, chunk + len);
                }
                else if (std::memcmp(type, "IEND", 4) == 0)
                {
                    break;
                }
                pos += len + 4;
            }

            if (!gotIhdr || w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim || (uint64_t)w * (uint64_t)h > kMaxPixels)
            {
                errOut = "PNG の解像度が大きすぎます（1024x1024 以下、または PC の「画像を変更する.py」で変換してください）";
                return false;
            }
            if (interlace != 0)
            {
                errOut = "インターレース PNG は非対応です（通常の PNG で保存してください）";
                return false;
            }
            if (!(bitDepth == 8 || (bitDepth == 16 && colorType != 3) || (colorType == 3 && (bitDepth == 1 || bitDepth == 2 || bitDepth == 4))))
            {
                errOut = "この PNG の色深度には非対応です（8bit / 16bit PNG にしてください）";
                return false;
            }

            int channels = 0;
            if (colorType == 0) channels = 1;
            else if (colorType == 2) channels = 3;
            else if (colorType == 3) channels = 1;
            else if (colorType == 4) channels = 2;
            else if (colorType == 6) channels = 4;
            else
            {
                errOut = "非対応の PNG カラー形式です";
                return false;
            }

            size_t bytesPerChan = (bitDepth == 16) ? 2 : 1;
            size_t rowBytes = (bitDepth < 8) ? (((size_t)w * bitDepth + 7) / 8) : ((size_t)w * channels * bytesPerChan);
            size_t bpp = (bitDepth < 8) ? 1 : ((size_t)channels * bytesPerChan);
            size_t expectedRaw = (size_t)h * (1 + rowBytes);

            std::vector<uint8_t> zout;
            bool okInf = ZlibInflate(idat.data(), idat.size(), zout, expectedRaw + 64) && zout.size() >= expectedRaw;
            std::vector<uint8_t>().swap(idat); // ピークメモリ節約（Old 3DS OOM 防止）
            if (!okInf)
            {
                errOut = "PNG データの展開に失敗しました";
                return false;
            }

            // スキャンライン逆フィルタ
            std::vector<uint8_t> recon((size_t)h * rowBytes, 0);
            for (int y = 0; y < h; ++y)
            {
                const uint8_t *srcRow = zout.data() + (size_t)y * (1 + rowBytes);
                uint8_t ftype = srcRow[0];
                const uint8_t *inRow = srcRow + 1;
                uint8_t *cur = recon.data() + (size_t)y * rowBytes;
                const uint8_t *prev = (y > 0) ? (recon.data() + (size_t)(y - 1) * rowBytes) : nullptr;

                for (size_t x = 0; x < rowBytes; ++x)
                {
                    uint8_t a = (x >= bpp) ? cur[x - bpp] : 0;
                    uint8_t b = prev ? prev[x] : 0;
                    uint8_t c = (prev && x >= bpp) ? prev[x - bpp] : 0;
                    uint8_t v = inRow[x];
                    if (ftype == 0) cur[x] = v;
                    else if (ftype == 1) cur[x] = (uint8_t)(v + a);
                    else if (ftype == 2) cur[x] = (uint8_t)(v + b);
                    else if (ftype == 3) cur[x] = (uint8_t)(v + ((a + b) >> 1));
                    else if (ftype == 4) cur[x] = (uint8_t)(v + Paeth(a, b, c));
                    else
                    {
                        errOut = "不正な PNG フィルタ種別です";
                        return false;
                    }
                }
            }
            std::vector<uint8_t>().swap(zout); // 逆フィルタ完了後に即時解放

            out.w = w;
            out.h = h;
            out.rgba.resize((size_t)w * h * 4);
            for (int y = 0; y < h; ++y)
            {
                const uint8_t *row = recon.data() + (size_t)y * rowBytes;
                uint8_t *dst = out.rgba.data() + (size_t)y * w * 4;
                if (colorType == 6)
                {
                    if (bitDepth == 8)
                    {
                        std::memcpy(dst, row, (size_t)w * 4);
                    }
                    else
                    {
                        for (int x = 0; x < w; ++x)
                        {
                            dst[x * 4 + 0] = row[x * 8 + 0];
                            dst[x * 4 + 1] = row[x * 8 + 2];
                            dst[x * 4 + 2] = row[x * 8 + 4];
                            dst[x * 4 + 3] = row[x * 8 + 6];
                        }
                    }
                }
                else if (colorType == 2)
                {
                    bool hasKey = (trns.size() >= 6);
                    uint8_t kr = hasKey ? trns[bitDepth == 16 ? 0 : 1] : 0;
                    uint8_t kg = hasKey ? trns[bitDepth == 16 ? 2 : 3] : 0;
                    uint8_t kb = hasKey ? trns[bitDepth == 16 ? 4 : 5] : 0;
                    for (int x = 0; x < w; ++x)
                    {
                        uint8_t r = row[x * 3 * bytesPerChan + 0];
                        uint8_t g = row[x * 3 * bytesPerChan + bytesPerChan];
                        uint8_t b = row[x * 3 * bytesPerChan + 2 * bytesPerChan];
                        dst[x * 4 + 0] = r;
                        dst[x * 4 + 1] = g;
                        dst[x * 4 + 2] = b;
                        dst[x * 4 + 3] = (hasKey && r == kr && g == kg && b == kb) ? 0 : 255;
                    }
                }
                else if (colorType == 0)
                {
                    for (int x = 0; x < w; ++x)
                    {
                        uint8_t v = row[x * bytesPerChan];
                        dst[x * 4 + 0] = v;
                        dst[x * 4 + 1] = v;
                        dst[x * 4 + 2] = v;
                        dst[x * 4 + 3] = 255;
                    }
                }
                else if (colorType == 4)
                {
                    for (int x = 0; x < w; ++x)
                    {
                        uint8_t v = row[x * 2 * bytesPerChan];
                        dst[x * 4 + 0] = v;
                        dst[x * 4 + 1] = v;
                        dst[x * 4 + 2] = v;
                        dst[x * 4 + 3] = row[x * 2 * bytesPerChan + bytesPerChan];
                    }
                }
                else if (colorType == 3)
                {
                    int mask = (1 << bitDepth) - 1;
                    int perByte = 8 / bitDepth;
                    for (int x = 0; x < w; ++x)
                    {
                        int idx = (bitDepth == 8)
                                      ? row[x]
                                      : ((row[x / perByte] >> (8 - bitDepth * ((x % perByte) + 1))) & mask);
                        uint8_t r = 0, g = 0, b = 0, a = 255;
                        if ((size_t)(idx * 3 + 2) < plte.size())
                        {
                            r = plte[idx * 3 + 0];
                            g = plte[idx * 3 + 1];
                            b = plte[idx * 3 + 2];
                        }
                        if ((size_t)idx < trns.size())
                            a = trns[idx];
                        dst[x * 4 + 0] = r;
                        dst[x * 4 + 1] = g;
                        dst[x * 4 + 2] = b;
                        dst[x * 4 + 3] = a;
                    }
                }
            }
            return true;
        }

        bool DecodeBmp(const std::vector<uint8_t> &raw, RgbaImage &out, std::string &errOut)
        {
            if (raw.size() < 54 || raw[0] != 'B' || raw[1] != 'M')
                return false;
            uint32_t pixOff = RdLE32(raw.data() + 10);
            int w = (int)(int32_t)RdLE32(raw.data() + 18);
            int hRaw = (int)(int32_t)RdLE32(raw.data() + 22);
            bool topDown = hRaw < 0;
            int h = topDown ? -hRaw : hRaw;
            uint16_t bpp = RdLE16(raw.data() + 28);
            uint32_t comp = RdLE32(raw.data() + 30);
            if (w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim || (bpp != 24 && bpp != 32) || (comp != 0 && comp != 3))
            {
                errOut = "非対応の BMP 形式です（24bit / 32bit 非圧縮 BMP にしてください）";
                return false;
            }
            size_t rowStride = ((size_t)w * (bpp / 8) + 3) & ~size_t(3);
            if (pixOff + rowStride * (size_t)h > raw.size())
            {
                errOut = "BMP ファイルが途中で切れています";
                return false;
            }
            out.w = w;
            out.h = h;
            out.rgba.resize((size_t)w * h * 4);
            for (int y = 0; y < h; ++y)
            {
                int sy = topDown ? y : (h - 1 - y);
                const uint8_t *src = raw.data() + pixOff + (size_t)sy * rowStride;
                uint8_t *dst = out.rgba.data() + (size_t)y * w * 4;
                if (bpp == 24)
                {
                    for (int x = 0; x < w; ++x)
                    {
                        dst[x * 4 + 0] = src[x * 3 + 2];
                        dst[x * 4 + 1] = src[x * 3 + 1];
                        dst[x * 4 + 2] = src[x * 3 + 0];
                        dst[x * 4 + 3] = 255;
                    }
                }
                else
                {
                    for (int x = 0; x < w; ++x)
                    {
                        dst[x * 4 + 0] = src[x * 4 + 2];
                        dst[x * 4 + 1] = src[x * 4 + 1];
                        dst[x * 4 + 2] = src[x * 4 + 0];
                        dst[x * 4 + 3] = src[x * 4 + 3];
                    }
                }
            }
            // 32bit BMP でアルファ未使用（全画素 0）の場合は不透明扱いに補正
            if (bpp == 32)
            {
                bool anyAlpha = false;
                for (size_t i = 3; i < out.rgba.size(); i += 4)
                {
                    if (out.rgba[i] != 0)
                    {
                        anyAlpha = true;
                        break;
                    }
                }
                if (!anyAlpha)
                    for (size_t i = 3; i < out.rgba.size(); i += 4)
                        out.rgba[i] = 255;
            }
            return true;
        }
    }

    bool LoadImageFile(const std::string &path, RgbaImage &out, std::string &errOut)
    {
        FILE *f = std::fopen(path.c_str(), "rb");
        if (!f)
        {
            errOut = "画像ファイルを開けませんでした";
            return false;
        }
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (sz <= 8 || (size_t)sz > kMaxFileBytes)
        {
            std::fclose(f);
            errOut = "画像ファイルが大きすぎます（4MB 以下にしてください）";
            return false;
        }
        std::vector<uint8_t> raw((size_t)sz);
        size_t rd = std::fread(raw.data(), 1, raw.size(), f);
        std::fclose(f);
        if (rd != raw.size())
        {
            errOut = "画像ファイルの読み込みに失敗しました";
            return false;
        }
        if (raw.size() >= 8 && raw[0] == 0x89 && raw[1] == 'P' && raw[2] == 'N' && raw[3] == 'G')
            return DecodePng(raw, out, errOut);
        if (raw.size() >= 2 && raw[0] == 'B' && raw[1] == 'M')
            return DecodeBmp(raw, out, errOut);
        errOut = "対応していない画像形式です（.png または .bmp を置いてください。JPG は PC の「画像を変更する.py」で変換できます）";
        return false;
    }

    RgbaImage FitIntoCanvas(const RgbaImage &src, int dstW, int dstH, bool alignBottom)
    {
        RgbaImage out{};
        out.w = dstW;
        out.h = dstH;
        out.rgba.assign((size_t)dstW * dstH * 4, 0);
        if (src.w <= 0 || src.h <= 0 || dstW <= 0 || dstH <= 0)
            return out;

        double sx = (double)dstW / (double)src.w;
        double sy = (double)dstH / (double)src.h;
        double scale = alignBottom ? std::min(sx, sy) : std::max(sx, sy);

        int drawW = std::max(1, (int)std::lround(src.w * scale));
        int drawH = std::max(1, (int)std::lround(src.h * scale));
        int ox = (dstW - drawW) / 2;
        int oy = alignBottom ? (dstH - drawH) : ((dstH - drawH) / 2);

        // 縮小時のジャギーを防ぐ 2x2 スーパーサンプル＋バイリニア補間
        for (int dy = 0; dy < dstH; ++dy)
        {
            int py = dy - oy;
            if (py < 0 || py >= drawH)
                continue;
            double srcY = ((double)py + 0.5) / scale - 0.5;
            for (int dx = 0; dx < dstW; ++dx)
            {
                int px = dx - ox;
                if (px < 0 || px >= drawW)
                    continue;
                double srcX = ((double)px + 0.5) / scale - 0.5;

                int x0 = std::max(0, std::min(src.w - 1, (int)std::floor(srcX)));
                int y0 = std::max(0, std::min(src.h - 1, (int)std::floor(srcY)));
                int x1 = std::min(src.w - 1, x0 + 1);
                int y1 = std::min(src.h - 1, y0 + 1);
                double fx = std::max(0.0, std::min(1.0, srcX - x0));
                double fy = std::max(0.0, std::min(1.0, srcY - y0));

                const uint8_t *p00 = src.rgba.data() + ((size_t)y0 * src.w + x0) * 4;
                const uint8_t *p10 = src.rgba.data() + ((size_t)y0 * src.w + x1) * 4;
                const uint8_t *p01 = src.rgba.data() + ((size_t)y1 * src.w + x0) * 4;
                const uint8_t *p11 = src.rgba.data() + ((size_t)y1 * src.w + x1) * 4;

                double w00 = (1.0 - fx) * (1.0 - fy);
                double w10 = fx * (1.0 - fy);
                double w01 = (1.0 - fx) * fy;
                double w11 = fx * fy;

                // 透明ピクセルの色滲みを防ぐアルファ重み付き補間
                double a = p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11;
                uint8_t *dst = out.rgba.data() + ((size_t)dy * dstW + dx) * 4;
                if (a < 0.5)
                {
                    dst[0] = dst[1] = dst[2] = dst[3] = 0;
                    continue;
                }
                double wa00 = w00 * p00[3], wa10 = w10 * p10[3], wa01 = w01 * p01[3], wa11 = w11 * p11[3];
                double waSum = wa00 + wa10 + wa01 + wa11;
                if (waSum < 1e-6)
                    waSum = 1.0;
                dst[0] = (uint8_t)std::min(255.0, (p00[0] * wa00 + p10[0] * wa10 + p01[0] * wa01 + p11[0] * wa11) / waSum);
                dst[1] = (uint8_t)std::min(255.0, (p00[1] * wa00 + p10[1] * wa10 + p01[1] * wa01 + p11[1] * wa11) / waSum);
                dst[2] = (uint8_t)std::min(255.0, (p00[2] * wa00 + p10[2] * wa10 + p01[2] * wa01 + p11[2] * wa11) / waSum);
                dst[3] = (uint8_t)std::min(255.0, a);
            }
        }
        return out;
    }
}
