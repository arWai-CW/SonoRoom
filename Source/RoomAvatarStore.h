#pragma once

// Local-only self avatar pipeline for SonoRoom (Issue #127 / PR5).
//
// This header intentionally has no networking, OSC, UDP/TCP or server
// dependencies. It stores a single normalized 128x128 stripped Baseline JPEG
// under <supportDir>/avatars/self.jpg using an atomic temp-file + rename
// write. All image processing here is pure C++17 so it can run off the
// JUCE Message Thread and is also testable as a standalone header test.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace roomavatar
{
inline constexpr int kAvatarSize = 128;
inline constexpr int kMaxSourceDimension = 4096;
inline constexpr int kJpegQuality = 85;
inline constexpr const char* kAvatarCoachSeenKey = "avatarCoachSeen";

struct ImageBuffer
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;

    bool isValid() const noexcept
    {
        return width > 0 && height > 0
            && rgba.size() == (size_t) width * (size_t) height * 4u;
    }

    void clear()
    {
        width = 0;
        height = 0;
        rgba.clear();
    }

    std::array<uint8_t, 4> pixel(int x, int y) const noexcept
    {
        const size_t i = ((size_t) y * (size_t) width + (size_t) x) * 4u;
        return { rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3] };
    }

    void setPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept
    {
        const size_t i = ((size_t) y * (size_t) width + (size_t) x) * 4u;
        rgba[i] = r;
        rgba[i + 1] = g;
        rgba[i + 2] = b;
        rgba[i + 3] = a;
    }
};

inline ImageBuffer makeSolidImage(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255)
{
    ImageBuffer out;
    if (width <= 0 || height <= 0)
        return out;
    out.width = width;
    out.height = height;
    out.rgba.resize((size_t) width * (size_t) height * 4u);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            out.setPixel(x, y, r, g, b, a);
    return out;
}

inline int clampInt(int v, int lo, int hi) noexcept
{
    return std::max(lo, std::min(hi, v));
}

inline uint8_t clampByte(float v) noexcept
{
    const int n = (int) std::lround(v);
    return (uint8_t) std::max(0, std::min(255, n));
}

inline ImageBuffer resizeBilinear(const ImageBuffer& src, int dstW, int dstH)
{
    if (!src.isValid() || dstW <= 0 || dstH <= 0)
        return {};
    if (src.width == dstW && src.height == dstH)
        return src;

    ImageBuffer dst;
    dst.width = dstW;
    dst.height = dstH;
    dst.rgba.resize((size_t) dstW * (size_t) dstH * 4u);

    const float sx = (float) src.width / (float) dstW;
    const float sy = (float) src.height / (float) dstH;
    for (int y = 0; y < dstH; ++y)
    {
        const float fy = ((float) y + 0.5f) * sy - 0.5f;
        const int y0 = clampInt((int) std::floor(fy), 0, src.height - 1);
        const int y1 = clampInt(y0 + 1, 0, src.height - 1);
        const float ty = std::max(0.0f, std::min(1.0f, fy - (float) y0));
        for (int x = 0; x < dstW; ++x)
        {
            const float fx = ((float) x + 0.5f) * sx - 0.5f;
            const int x0 = clampInt((int) std::floor(fx), 0, src.width - 1);
            const int x1 = clampInt(x0 + 1, 0, src.width - 1);
            const float tx = std::max(0.0f, std::min(1.0f, fx - (float) x0));
            const auto p00 = src.pixel(x0, y0);
            const auto p10 = src.pixel(x1, y0);
            const auto p01 = src.pixel(x0, y1);
            const auto p11 = src.pixel(x1, y1);
            uint8_t c[4];
            for (int k = 0; k < 4; ++k)
            {
                const float top = (float) p00[(size_t) k] * (1.0f - tx) + (float) p10[(size_t) k] * tx;
                const float bottom = (float) p01[(size_t) k] * (1.0f - tx) + (float) p11[(size_t) k] * tx;
                const float value = top * (1.0f - ty) + bottom * ty;
                c[k] = (uint8_t) std::max(0.0f, std::min(255.0f, std::round(value)));
            }
            const size_t idx = ((size_t) y * (size_t) dstW + (size_t) x) * 4u;
            dst.rgba[idx] = c[0];
            dst.rgba[idx + 1] = c[1];
            dst.rgba[idx + 2] = c[2];
            dst.rgba[idx + 3] = c[3];
        }
    }
    return dst;
}

inline ImageBuffer downsampleIfTooLarge(const ImageBuffer& src, int maxDim = kMaxSourceDimension)
{
    if (!src.isValid())
        return {};
    const int longest = std::max(src.width, src.height);
    if (longest <= maxDim)
        return src;
    const float scale = (float) maxDim / (float) longest;
    const int w = std::max(1, (int) std::lround((float) src.width * scale));
    const int h = std::max(1, (int) std::lround((float) src.height * scale));
    return resizeBilinear(src, w, h);
}

inline ImageBuffer centerCoverCropSquare(const ImageBuffer& src)
{
    if (!src.isValid())
        return {};
    const int side = std::min(src.width, src.height);
    if (side <= 0)
        return {};
    if (src.width == side && src.height == side)
        return src;

    const int x0 = (src.width - side) / 2;
    const int y0 = (src.height - side) / 2;
    ImageBuffer out;
    out.width = side;
    out.height = side;
    out.rgba.resize((size_t) side * (size_t) side * 4u);
    for (int y = 0; y < side; ++y)
    {
        const size_t srcRow = ((size_t) (y + y0) * (size_t) src.width + (size_t) x0) * 4u;
        const size_t dstRow = (size_t) y * (size_t) side * 4u;
        std::memcpy(out.rgba.data() + dstRow, src.rgba.data() + srcRow, (size_t) side * 4u);
    }
    return out;
}

inline ImageBuffer applyExifOrientation(const ImageBuffer& src, int orientation)
{
    if (!src.isValid() || orientation <= 1 || orientation > 8)
        return src;
    // 1 = normal, 2 = mirror horizontal, 3 = rotate 180, 4 = mirror vertical,
    // 5 = transpose, 6 = rotate 90 CW, 7 = transverse, 8 = rotate 270 CW.
    const bool swapDims = orientation >= 5 && orientation <= 8;
    const int w = src.width;
    const int h = src.height;
    const int dstW = swapDims ? h : w;
    const int dstH = swapDims ? w : h;
    ImageBuffer dst;
    dst.width = dstW;
    dst.height = dstH;
    dst.rgba.resize((size_t) dstW * (size_t) dstH * 4u);
    for (int y = 0; y < dstH; ++y)
    {
        for (int x = 0; x < dstW; ++x)
        {
            int sx = x;
            int sy = y;
            switch (orientation)
            {
                case 2: sx = w - 1 - x; sy = y; break;
                case 3: sx = w - 1 - x; sy = h - 1 - y; break;
                case 4: sx = x; sy = h - 1 - y; break;
                case 5: sx = y; sy = x; break;
                case 6: sx = y; sy = h - 1 - x; break;
                case 7: sx = w - 1 - y; sy = h - 1 - x; break;
                case 8: sx = w - 1 - y; sy = x; break;
                default: break;
            }
            const auto p = src.pixel(sx, sy);
            dst.setPixel(x, y, p[0], p[1], p[2], p[3]);
        }
    }
    return dst;
}

// Reads the EXIF orientation tag from a JPEG byte stream. Returns 1 when
// missing/malformed so callers can safely apply the result unconditionally.
inline int readExifOrientation(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8)
        return 1;
    size_t pos = 2;
    while (pos + 4 <= bytes.size())
    {
        if (bytes[pos] != 0xFF)
            return 1;
        while (pos < bytes.size() && bytes[pos] == 0xFF)
            ++pos;
        if (pos >= bytes.size())
            return 1;
        const uint8_t marker = bytes[pos++];
        if (marker == 0xD9 || marker == 0xDA)
            return 1;
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01)
            continue;
        if (pos + 2 > bytes.size())
            return 1;
        const size_t len = ((size_t) bytes[pos] << 8) | (size_t) bytes[pos + 1];
        if (len < 2 || pos + len > bytes.size())
            return 1;
        const size_t dataStart = pos + 2;
        const size_t dataEnd = pos + len;
        if (marker == 0xE1 && len >= 16
            && std::memcmp(bytes.data() + dataStart, "Exif\0\0", 6) == 0)
        {
            const size_t tiff = dataStart + 6;
            if (tiff + 8 <= dataEnd)
            {
                const bool little = bytes[tiff] == 'I' && bytes[tiff + 1] == 'I';
                const bool big = bytes[tiff] == 'M' && bytes[tiff + 1] == 'M';
                if (little || big)
                {
                    auto read16 = [&](size_t at) -> uint32_t {
                        if (at + 2 > dataEnd)
                            return 0;
                        if (little)
                            return (uint32_t) bytes[at] | ((uint32_t) bytes[at + 1] << 8);
                        return ((uint32_t) bytes[at] << 8) | (uint32_t) bytes[at + 1];
                    };
                    auto read32 = [&](size_t at) -> uint32_t {
                        if (at + 4 > dataEnd)
                            return 0;
                        if (little)
                            return (uint32_t) bytes[at] | ((uint32_t) bytes[at + 1] << 8)
                                | ((uint32_t) bytes[at + 2] << 16) | ((uint32_t) bytes[at + 3] << 24);
                        return ((uint32_t) bytes[at] << 24) | ((uint32_t) bytes[at + 1] << 16)
                            | ((uint32_t) bytes[at + 2] << 8) | (uint32_t) bytes[at + 3];
                    };
                    const uint16_t magic = (uint16_t) read16(tiff + 2);
                    if (magic == 0x002A)
                    {
                        const uint32_t ifdOffset = read32(tiff + 4);
                        const size_t ifd = tiff + ifdOffset;
                        if (ifd + 2 <= dataEnd)
                        {
                            const uint16_t count = (uint16_t) read16(ifd);
                            for (uint16_t i = 0; i < count; ++i)
                            {
                                const size_t entry = ifd + 2 + (size_t) i * 12;
                                if (entry + 12 > dataEnd)
                                    break;
                                const uint16_t tag = (uint16_t) read16(entry);
                                if (tag == 0x0112)
                                {
                                    const uint16_t value = (uint16_t) read16(entry + 8);
                                    if (value >= 1 && value <= 8)
                                        return (int) value;
                                    return 1;
                                }
                            }
                        }
                    }
                }
            }
        }
        pos = dataEnd;
    }
    return 1;
}

inline ImageBuffer normalizeAvatarImage(const ImageBuffer& source)
{
    if (!source.isValid())
        return {};
    ImageBuffer img = downsampleIfTooLarge(source, kMaxSourceDimension);
    img = centerCoverCropSquare(img);
    return resizeBilinear(img, kAvatarSize, kAvatarSize);
}

// JPEG byte helpers ---------------------------------------------------------

inline void appendU16(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back((uint8_t) (v >> 8));
    out.push_back((uint8_t) (v & 0xFF));
}

inline const std::array<int, 64>& zigzagOrder()
{
    static const std::array<int, 64> order = {
        0, 1, 8, 16, 9, 2, 3, 10,
        17, 24, 32, 25, 18, 11, 4, 5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13, 6, 7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };
    return order;
}

inline const std::array<uint8_t, 64>& baseLuminanceQuant()
{
    static const std::array<uint8_t, 64> q = {
        16, 11, 10, 16, 24, 40, 51, 61,
        12, 12, 14, 19, 26, 58, 60, 55,
        14, 13, 16, 24, 40, 57, 69, 56,
        14, 17, 22, 29, 51, 87, 80, 62,
        18, 22, 37, 56, 68, 109, 103, 77,
        24, 35, 55, 64, 81, 104, 113, 92,
        49, 64, 78, 87, 103, 121, 120, 101,
        72, 92, 95, 98, 112, 100, 103, 99
    };
    return q;
}

inline const std::array<uint8_t, 64>& baseChrominanceQuant()
{
    static const std::array<uint8_t, 64> q = {
        17, 18, 24, 47, 99, 99, 99, 99,
        18, 21, 26, 66, 99, 99, 99, 99,
        24, 26, 56, 99, 99, 99, 99, 99,
        47, 66, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99
    };
    return q;
}

inline std::array<uint8_t, 64> scaledQuantTable(const std::array<uint8_t, 64>& base, int quality)
{
    quality = clampInt(quality, 1, 100);
    const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    std::array<uint8_t, 64> out {};
    for (int i = 0; i < 64; ++i)
    {
        const int v = ((int) base[(size_t) i] * scale + 50) / 100;
        out[(size_t) i] = (uint8_t) clampInt(v, 1, 255);
    }
    return out;
}

struct HuffmanTable
{
    std::array<int, 17> bits {};
    std::vector<uint8_t> values;
    std::array<uint16_t, 256> code {};
    std::array<uint8_t, 256> size {};
    std::array<std::unordered_map<uint16_t, uint8_t>, 17> decode;
};

inline void buildHuffmanCodes(HuffmanTable& table)
{
    table.code.fill(0);
    table.size.fill(0);
    for (auto& map : table.decode)
        map.clear();
    uint16_t nextCode = 0;
    size_t valueIndex = 0;
    for (int len = 1; len <= 16; ++len)
    {
        for (int i = 0; i < table.bits[(size_t) len]; ++i)
        {
            if (valueIndex < table.values.size())
            {
                const uint8_t sym = table.values[valueIndex++];
                table.code[sym] = nextCode;
                table.size[sym] = (uint8_t) len;
                table.decode[(size_t) len][nextCode] = sym;
            }
            ++nextCode;
        }
        nextCode = (uint16_t) (nextCode << 1);
    }
}

inline const HuffmanTable& dcLuminanceTable()
{
    static const HuffmanTable table = [] {
        HuffmanTable t;
        t.bits = { 0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
        t.values = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
        buildHuffmanCodes(t);
        return t;
    }();
    return table;
}

inline const HuffmanTable& dcChrominanceTable()
{
    static const HuffmanTable table = [] {
        HuffmanTable t;
        t.bits = { 0, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
        t.values = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
        buildHuffmanCodes(t);
        return t;
    }();
    return table;
}

inline const HuffmanTable& acLuminanceTable()
{
    static const HuffmanTable table = [] {
        HuffmanTable t;
        t.bits = { 0, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
        t.values = {
            0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
            0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
            0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
            0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
            0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
            0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
            0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
            0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
            0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
            0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
            0xf9, 0xfa
        };
        buildHuffmanCodes(t);
        return t;
    }();
    return table;
}

inline const HuffmanTable& acChrominanceTable()
{
    static const HuffmanTable table = [] {
        HuffmanTable t;
        t.bits = { 0, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
        t.values = {
            0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
            0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
            0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
            0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
            0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
            0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
            0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
            0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
            0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
            0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
            0xf9, 0xfa
        };
        buildHuffmanCodes(t);
        return t;
    }();
    return table;
}

class JpegBitWriter
{
public:
    explicit JpegBitWriter(std::vector<uint8_t>& outIn) : out(outIn) {}

    void writeBits(uint32_t value, int count)
    {
        for (int i = count - 1; i >= 0; --i)
        {
            bitBuffer = (uint16_t) ((bitBuffer << 1) | ((value >> i) & 1u));
            ++bitCount;
            if (bitCount == 8)
                flushByte();
        }
    }

    void flush()
    {
        if (bitCount > 0)
        {
            const int pad = 8 - bitCount;
            bitBuffer = (uint16_t) ((bitBuffer << pad) | ((1u << pad) - 1u));
            bitCount = 8;
            flushByte();
        }
    }

private:
    void flushByte()
    {
        const uint8_t b = (uint8_t) (bitBuffer & 0xFF);
        out.push_back(b);
        if (b == 0xFF)
            out.push_back(0x00);
        bitBuffer = 0;
        bitCount = 0;
    }

    std::vector<uint8_t>& out;
    uint16_t bitBuffer = 0;
    int bitCount = 0;
};

inline const std::array<std::array<float, 8>, 8>& dctCosTable()
{
    static const std::array<std::array<float, 8>, 8> table = [] {
        std::array<std::array<float, 8>, 8> t {};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                t[(size_t) u][(size_t) x] = std::cos((2.0f * (float) x + 1.0f) * (float) u * 3.14159265358979323846f / 16.0f);
        return t;
    }();
    return table;
}

inline void forwardDctBlock(const float in[64], float out[64])
{
    const auto& c = dctCosTable();
    float tmp[64];
    for (int y = 0; y < 8; ++y)
    {
        for (int u = 0; u < 8; ++u)
        {
            float sum = 0.0f;
            for (int x = 0; x < 8; ++x)
                sum += in[y * 8 + x] * c[(size_t) u][(size_t) x];
            tmp[y * 8 + u] = sum;
        }
    }
    for (int u = 0; u < 8; ++u)
    {
        for (int v = 0; v < 8; ++v)
        {
            float sum = 0.0f;
            for (int y = 0; y < 8; ++y)
                sum += tmp[y * 8 + u] * c[(size_t) v][(size_t) y];
            const float cu = (u == 0) ? 0.70710678118f : 1.0f;
            const float cv = (v == 0) ? 0.70710678118f : 1.0f;
            out[v * 8 + u] = 0.25f * cu * cv * sum;
        }
    }
}

inline void inverseDctBlock(const float in[64], float out[64])
{
    const auto& c = dctCosTable();
    float tmp[64];
    for (int y = 0; y < 8; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            float sum = 0.0f;
            for (int u = 0; u < 8; ++u)
            {
                const float cu = (u == 0) ? 0.70710678118f : 1.0f;
                sum += cu * in[y * 8 + u] * c[(size_t) u][(size_t) x];
            }
            tmp[y * 8 + x] = sum;
        }
    }
    for (int y = 0; y < 8; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            float sum = 0.0f;
            for (int v = 0; v < 8; ++v)
            {
                const float cv = (v == 0) ? 0.70710678118f : 1.0f;
                sum += cv * tmp[v * 8 + x] * c[(size_t) v][(size_t) y];
            }
            out[y * 8 + x] = 0.25f * sum + 128.0f;
        }
    }
}

inline int magnitudeCategory(int value) noexcept
{
    int a = std::abs(value);
    int cat = 0;
    while (a > 0)
    {
        ++cat;
        a >>= 1;
    }
    return cat;
}

inline uint32_t magnitudeBits(int value, int category) noexcept
{
    if (value >= 0)
        return (uint32_t) value;
    return (uint32_t) (value + ((1 << category) - 1));
}

inline void writeHuffmanSymbol(JpegBitWriter& writer, const HuffmanTable& table, uint8_t symbol)
{
    writer.writeBits(table.code[symbol], table.size[symbol]);
}

inline void encodeDctBlock(JpegBitWriter& writer, const float block[64],
                           const std::array<uint8_t, 64>& quant,
                           const HuffmanTable& dc, const HuffmanTable& ac,
                           int& prevDc)
{
    const auto& order = zigzagOrder();
    float dct[64];
    forwardDctBlock(block, dct);
    int quantized[64];
    for (int i = 0; i < 64; ++i)
    {
        const int natural = order[(size_t) i];
        const float q = (float) quant[(size_t) natural];
        quantized[i] = (int) std::lround(dct[natural] / q);
        quantized[i] = clampInt(quantized[i], -1023, 1023);
    }
    const int diff = quantized[0] - prevDc;
    prevDc = quantized[0];
    const int dcCat = magnitudeCategory(diff);
    writeHuffmanSymbol(writer, dc, (uint8_t) dcCat);
    if (dcCat > 0)
        writer.writeBits(magnitudeBits(diff, dcCat), dcCat);

    int lastNonZero = 63;
    while (lastNonZero > 0 && quantized[lastNonZero] == 0)
        --lastNonZero;
    int run = 0;
    for (int i = 1; i <= lastNonZero; ++i)
    {
        if (quantized[i] == 0)
        {
            ++run;
            if (run == 16)
            {
                writeHuffmanSymbol(writer, ac, 0xF0);
                run = 0;
            }
            continue;
        }
        const int cat = magnitudeCategory(quantized[i]);
        const uint8_t sym = (uint8_t) ((run << 4) | cat);
        writeHuffmanSymbol(writer, ac, sym);
        writer.writeBits(magnitudeBits(quantized[i], cat), cat);
        run = 0;
    }
    if (lastNonZero < 63)
        writeHuffmanSymbol(writer, ac, 0x00);
}

inline void appendDhtSegment(std::vector<uint8_t>& out, uint8_t tableInfo, const HuffmanTable& table)
{
    out.push_back(0xFF);
    out.push_back(0xC4);
    const uint16_t length = (uint16_t) (2 + 1 + 16 + table.values.size());
    appendU16(out, length);
    out.push_back(tableInfo);
    for (int i = 1; i <= 16; ++i)
        out.push_back((uint8_t) table.bits[(size_t) i]);
    out.insert(out.end(), table.values.begin(), table.values.end());
}

inline bool encodeJpeg(const ImageBuffer& image, std::vector<uint8_t>& jpegOut, int quality = kJpegQuality)
{
    jpegOut.clear();
    if (!image.isValid())
        return false;
    const int width = image.width;
    const int height = image.height;
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535)
        return false;

    const auto lumQ = scaledQuantTable(baseLuminanceQuant(), quality);
    const auto chromQ = scaledQuantTable(baseChrominanceQuant(), quality);
    const auto& order = zigzagOrder();

    const HuffmanTable& dcL = dcLuminanceTable();
    const HuffmanTable& acL = acLuminanceTable();
    const HuffmanTable& dcC = dcChrominanceTable();
    const HuffmanTable& acC = acChrominanceTable();

    jpegOut.reserve((size_t) width * (size_t) height * 2u + 1024u);
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xD8);

    // APP0 JFIF (no EXIF, no GPS, no thumbnail).
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xE0);
    appendU16(jpegOut, 16);
    const uint8_t jfif[5] = { 'J', 'F', 'I', 'F', 0 };
    jpegOut.insert(jpegOut.end(), jfif, jfif + 5);
    jpegOut.push_back(1);
    jpegOut.push_back(1);
    jpegOut.push_back(0);
    appendU16(jpegOut, 1);
    appendU16(jpegOut, 1);
    jpegOut.push_back(0);
    jpegOut.push_back(0);

    // DQT: luminance table 0 and chrominance table 1.
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xDB);
    appendU16(jpegOut, (uint16_t) (2 + 2 * 65));
    jpegOut.push_back(0x00);
    for (int i = 0; i < 64; ++i)
        jpegOut.push_back(lumQ[(size_t) order[(size_t) i]]);
    jpegOut.push_back(0x01);
    for (int i = 0; i < 64; ++i)
        jpegOut.push_back(chromQ[(size_t) order[(size_t) i]]);

    // SOF0 baseline, 3 components, 4:4:4 (no chroma subsampling for quality).
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xC0);
    appendU16(jpegOut, 17);
    jpegOut.push_back(8);
    appendU16(jpegOut, (uint16_t) height);
    appendU16(jpegOut, (uint16_t) width);
    jpegOut.push_back(3);
    jpegOut.push_back(1);
    jpegOut.push_back(0x11);
    jpegOut.push_back(0);
    jpegOut.push_back(2);
    jpegOut.push_back(0x11);
    jpegOut.push_back(1);
    jpegOut.push_back(3);
    jpegOut.push_back(0x11);
    jpegOut.push_back(1);

    appendDhtSegment(jpegOut, 0x00, dcL);
    appendDhtSegment(jpegOut, 0x10, acL);
    appendDhtSegment(jpegOut, 0x01, dcC);
    appendDhtSegment(jpegOut, 0x11, acC);

    // SOS
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xDA);
    appendU16(jpegOut, 12);
    jpegOut.push_back(3);
    jpegOut.push_back(1);
    jpegOut.push_back(0x00);
    jpegOut.push_back(2);
    jpegOut.push_back(0x11);
    jpegOut.push_back(3);
    jpegOut.push_back(0x11);
    jpegOut.push_back(0);
    jpegOut.push_back(63);
    jpegOut.push_back(0);

    std::vector<float> yPlane((size_t) width * (size_t) height);
    std::vector<float> cbPlane((size_t) width * (size_t) height);
    std::vector<float> crPlane((size_t) width * (size_t) height);
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const auto p = image.pixel(x, y);
            const float r = (float) p[0];
            const float g = (float) p[1];
            const float b = (float) p[2];
            const size_t i = (size_t) y * (size_t) width + (size_t) x;
            yPlane[i] = 0.299f * r + 0.587f * g + 0.114f * b;
            cbPlane[i] = 128.0f - 0.168736f * r - 0.331264f * g + 0.5f * b;
            crPlane[i] = 128.0f + 0.5f * r - 0.418688f * g - 0.081312f * b;
        }
    }

    JpegBitWriter writer(jpegOut);
    int prevDc[3] = { 0, 0, 0 };
    const int blocksX = (width + 7) / 8;
    const int blocksY = (height + 7) / 8;
    for (int by = 0; by < blocksY; ++by)
    {
        for (int bx = 0; bx < blocksX; ++bx)
        {
            for (int comp = 0; comp < 3; ++comp)
            {
                const std::vector<float>& plane = comp == 0 ? yPlane : (comp == 1 ? cbPlane : crPlane);
                float block[64];
                for (int yy = 0; yy < 8; ++yy)
                {
                    const int sy = std::min(by * 8 + yy, height - 1);
                    for (int xx = 0; xx < 8; ++xx)
                    {
                        const int sx = std::min(bx * 8 + xx, width - 1);
                        block[yy * 8 + xx] = plane[(size_t) sy * (size_t) width + (size_t) sx] - 128.0f;
                    }
                }
                if (comp == 0)
                    encodeDctBlock(writer, block, lumQ, dcL, acL, prevDc[0]);
                else
                    encodeDctBlock(writer, block, chromQ, dcC, acC, prevDc[comp]);
            }
        }
    }
    writer.flush();
    jpegOut.push_back(0xFF);
    jpegOut.push_back(0xD9);
    return true;
}

struct JpegDecodeTables
{
    std::array<std::array<uint8_t, 64>, 4> quant {};
    std::array<bool, 4> quantValid {};
    std::array<HuffmanTable, 4> huffman {};
    std::array<bool, 4> huffmanValid {};
};

class JpegBitReader
{
public:
    JpegBitReader(const std::vector<uint8_t>& dataIn, size_t start)
        : data(dataIn), pos(start)
    {
    }

    bool readBits(int count, uint32_t& valueOut)
    {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i)
        {
            if (bitCount == 0)
            {
                if (!nextByte())
                    return false;
                bitBuffer = currentByte;
                bitCount = 8;
            }
            --bitCount;
            v = (v << 1) | ((uint32_t) (bitBuffer >> bitCount) & 1u);
        }
        valueOut = v;
        return true;
    }

    bool decodeSymbol(const HuffmanTable& table, uint8_t& symbolOut)
    {
        uint32_t code = 0;
        for (int len = 1; len <= 16; ++len)
        {
            uint32_t bit = 0;
            if (!readBits(1, bit))
                return false;
            code = (code << 1) | bit;
            const auto& lookup = table.decode[(size_t) len];
            const auto it = lookup.find((uint16_t) code);
            if (it != lookup.end())
            {
                symbolOut = it->second;
                return true;
            }
        }
        return false;
    }

private:
    bool nextByte()
    {
        if (pos >= data.size())
            return false;
        uint8_t b = data[pos++];
        if (b == 0xFF)
        {
            while (pos < data.size() && data[pos] == 0xFF)
                ++pos;
            if (pos >= data.size())
                return false;
            const uint8_t next = data[pos++];
            if (next == 0x00)
            {
                currentByte = 0xFF;
                return true;
            }
            return false;
        }
        currentByte = b;
        return true;
    }

    const std::vector<uint8_t>& data;
    size_t pos = 0;
    uint8_t currentByte = 0;
    uint8_t bitBuffer = 0;
    int bitCount = 0;
};

inline int readTwo(const std::vector<uint8_t>& b, size_t& pos, size_t end)
{
    if (pos + 2 > end)
        return -1;
    const int v = ((int) b[pos] << 8) | (int) b[pos + 1];
    pos += 2;
    return v;
}

inline bool decodeJpeg(const std::vector<uint8_t>& bytes, ImageBuffer& imageOut)
{
    imageOut.clear();
    if (bytes.size() < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8)
        return false;

    JpegDecodeTables tables;
    int width = 0;
    int height = 0;
    int numComponents = 0;
    bool baseline = false;
    struct ComponentInfo
    {
        int id = 0;
        int h = 1;
        int v = 1;
        int quantTable = 0;
        int dcTable = 0;
        int acTable = 0;
    };
    std::array<ComponentInfo, 4> comps {};
    size_t scanStart = 0;

    size_t pos = 2;
    while (pos + 2 <= bytes.size())
    {
        if (bytes[pos] != 0xFF)
            return false;
        while (pos < bytes.size() && bytes[pos] == 0xFF)
            ++pos;
        if (pos >= bytes.size())
            return false;
        const uint8_t marker = bytes[pos++];
        if (marker == 0xD8 || marker == 0xD9 || (marker >= 0xD0 && marker <= 0xD7))
            continue;
        const int segLen = readTwo(bytes, pos, bytes.size());
        if (segLen < 2 || pos + (size_t) (segLen - 2) > bytes.size())
            return false;
        const size_t segEnd = pos + (size_t) (segLen - 2);

        if (marker == 0xDB) // DQT
        {
            size_t p = pos;
            while (p < segEnd)
            {
                const uint8_t pq_tq = bytes[p++];
                const int precision = pq_tq >> 4;
                const int tableId = pq_tq & 0x0F;
                if (precision != 0 || tableId < 0 || tableId >= 4)
                    return false;
                if (p + 64 > segEnd)
                    return false;
                tables.quant[(size_t) tableId] = {};
                const auto& order = zigzagOrder();
                for (int i = 0; i < 64; ++i)
                    tables.quant[(size_t) tableId][(size_t) order[(size_t) i]] = bytes[p++];
                tables.quantValid[(size_t) tableId] = true;
            }
        }
        else if (marker == 0xC4) // DHT
        {
            size_t p = pos;
            while (p < segEnd)
            {
                if (p + 17 > segEnd)
                    return false;
                const uint8_t tc_th = bytes[p++];
                const int tableClass = tc_th >> 4;
                const int tableId = tc_th & 0x0F;
                if (tableId < 0 || tableId >= 4 || tableClass < 0 || tableClass > 1)
                    return false;
                HuffmanTable table;
                int total = 0;
                for (int i = 1; i <= 16; ++i)
                {
                    table.bits[(size_t) i] = bytes[p++];
                    total += table.bits[(size_t) i];
                }
                if (total <= 0 || total > 256 || p + (size_t) total > segEnd)
                    return false;
                table.values.assign(bytes.begin() + (long) p, bytes.begin() + (long) (p + (size_t) total));
                p += (size_t) total;
                buildHuffmanCodes(table);
                const int slot = (tableClass == 0 ? 0 : 2) + tableId;
                tables.huffman[(size_t) slot] = table;
                tables.huffmanValid[(size_t) slot] = true;
            }
        }
        else if (marker == 0xC0) // SOF0 baseline
        {
            if (segEnd - pos < 6)
                return false;
            const int precision = bytes[pos++];
            height = readTwo(bytes, pos, segEnd);
            width = readTwo(bytes, pos, segEnd);
            numComponents = bytes[pos++];
            if (precision != 8 || width <= 0 || height <= 0 || numComponents <= 0 || numComponents > 4
                || pos + (size_t) numComponents * 3 > segEnd)
                return false;
            for (int i = 0; i < numComponents; ++i)
            {
                comps[(size_t) i].id = bytes[pos++];
                const uint8_t hv = bytes[pos++];
                comps[(size_t) i].h = (hv >> 4) & 0x0F;
                comps[(size_t) i].v = hv & 0x0F;
                comps[(size_t) i].quantTable = bytes[pos++];
            }
            baseline = true;
        }
        else if (marker == 0xC2 || marker == 0xC6 || marker == 0xCA || marker == 0xCE)
        {
            return false; // progressive / non-baseline not supported by local fallback
        }
        else if (marker == 0xDA) // SOS
        {
            if (!baseline || segEnd <= pos)
                return false;
            const int ns = bytes[pos++];
            if (ns != numComponents || pos + (size_t) ns * 2 > segEnd)
                return false;
            for (int i = 0; i < ns; ++i)
            {
                const int cid = bytes[pos++];
                const int td_ta = bytes[pos++];
                int found = -1;
                for (int c = 0; c < numComponents; ++c)
                    if (comps[(size_t) c].id == cid)
                        found = c;
                if (found < 0)
                    return false;
                comps[(size_t) found].dcTable = td_ta >> 4;
                comps[(size_t) found].acTable = td_ta & 0x0F;
            }
            scanStart = segEnd;
            break;
        }
        pos = segEnd;
    }
    if (!baseline || scanStart == 0 || width <= 0 || height <= 0 || numComponents != 3)
        return false;
    for (int i = 0; i < numComponents; ++i)
    {
        const auto& c = comps[(size_t) i];
        if (c.h != 1 || c.v != 1 || c.quantTable < 0 || c.quantTable >= 4
            || !tables.quantValid[(size_t) c.quantTable])
            return false;
        if (c.dcTable < 0 || c.dcTable >= 4 || !tables.huffmanValid[(size_t) (0 + c.dcTable)])
            return false;
        if (c.acTable < 0 || c.acTable >= 4 || !tables.huffmanValid[(size_t) (2 + c.acTable)])
            return false;
    }

    const auto& order = zigzagOrder();
    std::vector<float> planes[3];
    for (int c = 0; c < 3; ++c)
        planes[c].assign((size_t) width * (size_t) height, 0.0f);

    JpegBitReader reader(bytes, scanStart);
    int prevDc[3] = { 0, 0, 0 };
    const int mcuW = (width + 7) / 8;
    const int mcuH = (height + 7) / 8;
    for (int by = 0; by < mcuH; ++by)
    {
        for (int bx = 0; bx < mcuW; ++bx)
        {
            for (int c = 0; c < 3; ++c)
            {
                const ComponentInfo& ci = comps[(size_t) c];
                const HuffmanTable& dc = tables.huffman[(size_t) (0 + ci.dcTable)];
                const HuffmanTable& ac = tables.huffman[(size_t) (2 + ci.acTable)];
                int coeffs[64] = {};
                uint8_t sym = 0;
                if (!reader.decodeSymbol(dc, sym))
                    return false;
                const int dcCat = sym;
                if (dcCat > 11)
                    return false;
                uint32_t bits = 0;
                if (dcCat > 0 && !reader.readBits(dcCat, bits))
                    return false;
                int diff = (int) bits;
                if (dcCat > 0 && bits < (1u << (dcCat - 1)))
                    diff -= (1 << dcCat) - 1;
                prevDc[c] += diff;
                coeffs[0] = prevDc[c];
                int k = 1;
                while (k < 64)
                {
                    if (!reader.decodeSymbol(ac, sym))
                        return false;
                    if (sym == 0x00)
                        break;
                    if (sym == 0xF0)
                    {
                        k += 16;
                        if (k > 64)
                            return false;
                        continue;
                    }
                    const int run = sym >> 4;
                    const int cat = sym & 0x0F;
                    k += run;
                    if (k >= 64 || cat > 10)
                        return false;
                    uint32_t acBits = 0;
                    if (cat > 0 && !reader.readBits(cat, acBits))
                        return false;
                    int val = (int) acBits;
                    if (cat > 0 && acBits < (1u << (cat - 1)))
                        val -= (1 << cat) - 1;
                    coeffs[k] = val;
                    ++k;
                }
                float dequant[64];
                const auto& q = tables.quant[(size_t) ci.quantTable];
                for (int i = 0; i < 64; ++i)
                    dequant[(size_t) order[(size_t) i]] = (float) (coeffs[i] * (int) q[(size_t) order[(size_t) i]]);
                float block[64];
                inverseDctBlock(dequant, block);
                for (int yy = 0; yy < 8; ++yy)
                {
                    const int sy = by * 8 + yy;
                    if (sy >= height)
                        break;
                    for (int xx = 0; xx < 8; ++xx)
                    {
                        const int sx = bx * 8 + xx;
                        if (sx >= width)
                            break;
                        planes[c][(size_t) sy * (size_t) width + (size_t) sx] = block[yy * 8 + xx];
                    }
                }
            }
        }
    }

    imageOut = ImageBuffer();
    imageOut.width = width;
    imageOut.height = height;
    imageOut.rgba.resize((size_t) width * (size_t) height * 4u);
    for (size_t i = 0; i < (size_t) width * (size_t) height; ++i)
    {
        const float y = planes[0][i];
        const float cb = planes[1][i] - 128.0f;
        const float cr = planes[2][i] - 128.0f;
        const float r = y + 1.402f * cr;
        const float g = y - 0.344136f * cb - 0.714136f * cr;
        const float b = y + 1.772f * cb;
        imageOut.rgba[i * 4u] = clampByte(r);
        imageOut.rgba[i * 4u + 1u] = clampByte(g);
        imageOut.rgba[i * 4u + 2u] = clampByte(b);
        imageOut.rgba[i * 4u + 3u] = 255;
    }
    return true;
}

// File helpers --------------------------------------------------------------

inline std::filesystem::path pathFromUtf8(const std::string& utf8)
{
    return std::filesystem::u8path(utf8);
}

inline std::string selfAvatarPath(const std::string& supportDir)
{
    return std::string((pathFromUtf8(supportDir) / "avatars" / "self.jpg").u8string());
}

inline bool readWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& out)
{
    out.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    if (length <= 0 || length > 64 * 1024 * 1024)
        return false;
    in.seekg(0, std::ios::beg);
    out.resize((size_t) length);
    if (!in.read(reinterpret_cast<char*>(out.data()), length))
        return false;
    return in.good() || in.eof();
}

inline bool atomicWriteFile(const std::filesystem::path& target, const std::vector<uint8_t>& bytes)
{
    std::error_code ec;
    const auto parent = target.parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent, ec);
    if (ec)
        return false;

    static std::atomic<uint64_t> counter { 0 };
    const uint64_t stamp = (uint64_t) std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temp =
        parent / (target.filename().string() + ".tmp." + std::to_string(stamp) + "." + std::to_string(++counter));

    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (!bytes.empty())
            out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize) bytes.size());
        out.flush();
        if (!out.good())
        {
            out.close();
            std::filesystem::remove(temp, ec);
            return false;
        }
    }

    std::filesystem::rename(temp, target, ec);
#ifdef _WIN32
    if (ec)
    {
        // Windows std::filesystem::rename does not replace an existing file.
        std::error_code rmEc;
        std::filesystem::remove(target, rmEc);
        ec.clear();
        std::filesystem::rename(temp, target, ec);
    }
#endif
    if (ec)
    {
        std::error_code rmEc;
        std::filesystem::remove(temp, rmEc);
        return false;
    }
    return true;
}

inline bool decodeImageFileBytes(const std::vector<uint8_t>& bytes, ImageBuffer& out)
{
    if (!decodeJpeg(bytes, out))
        return false;
    const int orientation = readExifOrientation(bytes);
    if (orientation != 1)
        out = applyExifOrientation(out, orientation);
    return out.isValid();
}

inline bool decodeImageFile(const std::string& pathUtf8, ImageBuffer& out)
{
    std::vector<uint8_t> bytes;
    if (!readWholeFile(pathFromUtf8(pathUtf8), bytes))
        return false;
    return decodeImageFileBytes(bytes, out);
}

inline bool loadAvatarImage(const std::string& supportDir, ImageBuffer& out)
{
    return decodeImageFile(selfAvatarPath(supportDir), out);
}

inline bool saveAvatarImage(const std::string& supportDir, const ImageBuffer& source, ImageBuffer* normalizedOut = nullptr)
{
    if (!source.isValid())
        return false;
    const ImageBuffer normalized = normalizeAvatarImage(source);
    if (!normalized.isValid())
        return false;
    std::vector<uint8_t> jpeg;
    if (!encodeJpeg(normalized, jpeg, kJpegQuality))
        return false;
    if (!atomicWriteFile(pathFromUtf8(selfAvatarPath(supportDir)), jpeg))
        return false;
    if (normalizedOut != nullptr)
        *normalizedOut = normalized;
    return true;
}

inline bool removeAvatarImage(const std::string& supportDir)
{
    std::error_code ec;
    const auto target = pathFromUtf8(selfAvatarPath(supportDir));
    if (!std::filesystem::exists(target, ec))
        return true;
    return std::filesystem::remove(target, ec);
}

inline bool hasAvatarImage(const std::string& supportDir)
{
    std::error_code ec;
    const auto target = pathFromUtf8(selfAvatarPath(supportDir));
    return std::filesystem::is_regular_file(target, ec);
}

// The UI stores this one-time coach mark flag in ExtraState. This tiny helper
// keeps the persistence contract testable without JUCE.
class AvatarCoachFlag
{
public:
    using Getter = std::function<bool()>;
    using Setter = std::function<void(bool)>;

    AvatarCoachFlag(Getter getterIn, Setter setterIn)
        : getter(std::move(getterIn)), setter(std::move(setterIn))
    {
    }

    bool isSeen() const
    {
        return getter && getter();
    }

    void markSeen()
    {
        if (setter)
            setter(true);
    }

private:
    Getter getter;
    Setter setter;
};

} // namespace roomavatar
