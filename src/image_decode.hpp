#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace img
{
    struct RgbaImage
    {
        int w = 0;
        int h = 0;
        std::vector<uint8_t> rgba; // w * h * 4 (R, G, B, A)
    };

    // PNG (Gray / RGB / Indexed / Gray+A / RGBA, bit depth 1/2/4/8) および BMP (24/32bit) を直接読み込む
    bool LoadImageFile(const std::string &path, RgbaImage &out, std::string &errOut);

    // アスペクト比維持で maxW x maxH のキャンバスへ収める（alignBottom=true なら下揃え中央、false なら全面カバー中央切り抜き）
    RgbaImage FitIntoCanvas(const RgbaImage &src, int dstW, int dstH, bool alignBottom);
}
