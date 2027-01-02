#include "../Source/RoomAvatarStore.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace roomavatar;

namespace
{
int failures = 0;

#define CHECK(cond)                                                                              \
    do                                                                                           \
    {                                                                                            \
        if (!(cond))                                                                             \
        {                                                                                        \
            std::cerr << "FAIL: " << __FILE__ << ":" << __LINE__ << ": " #cond << std::endl;     \
            ++failures;                                                                          \
        }                                                                                        \
    } while (false)

std::string makeTempSupportDir(const std::string& name)
{
    const auto base = std::filesystem::temp_directory_path()
        / ("sonoroom_avatar_test_" + name + "_" + std::to_string((long long) std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    return std::string(base.u8string());
}

void cleanupDir(const std::string& dir)
{
    std::error_code ec;
    std::filesystem::remove_all(pathFromUtf8(dir), ec);
}

bool containsBytes(const std::vector<uint8_t>& bytes, const char* needle)
{
    const size_t n = std::strlen(needle);
    if (n == 0 || bytes.size() < n)
        return false;
    for (size_t i = 0; i + n <= bytes.size(); ++i)
        if (std::memcmp(bytes.data() + i, needle, n) == 0)
            return true;
    return false;
}

int approx(int a, int b, int tol = 14)
{
    return std::abs(a - b) <= tol;
}

void testCoverCropAndNormalize()
{
    ImageBuffer wide = makeSolidImage(300, 100, 255, 0, 0);
    for (int y = 0; y < 100; ++y)
        for (int x = 100; x < 200; ++x)
            wide.setPixel(x, y, 20, 210, 40);

    const ImageBuffer cropped = centerCoverCropSquare(wide);
    CHECK(cropped.width == 100);
    CHECK(cropped.height == 100);
    const auto center = cropped.pixel(50, 50);
    CHECK(center[1] > 180 && center[0] < 60);

    const ImageBuffer normalized = normalizeAvatarImage(wide);
    CHECK(normalized.width == 128);
    CHECK(normalized.height == 128);
    const auto ncenter = normalized.pixel(64, 64);
    CHECK(ncenter[1] > 180 && ncenter[0] < 80);

    const ImageBuffer tall = centerCoverCropSquare(makeSolidImage(50, 200, 9, 8, 7));
    CHECK(tall.width == 50 && tall.height == 50);
}

void testDownsampleBeforeCrop()
{
    const ImageBuffer huge = downsampleIfTooLarge(makeSolidImage(5000, 10, 10, 20, 30), 4096);
    CHECK(huge.width == 4096);
    CHECK(huge.height == 8);
    CHECK(huge.isValid());

    const ImageBuffer normalized = normalizeAvatarImage(makeSolidImage(5000, 10, 200, 100, 50));
    CHECK(normalized.width == 128 && normalized.height == 128);
}

void testSaveReloadRoundTripAndStrippedBaselineJpeg()
{
    const std::string dir = makeTempSupportDir("roundtrip");
    const std::string path = selfAvatarPath(dir);
    CHECK(!std::filesystem::exists(pathFromUtf8(path)));
    ImageBuffer loaded;
    CHECK(!loadAvatarImage(dir, loaded));
    CHECK(!loaded.isValid());

    // 300x100 with only the center 100x100 green: crop must discard red/blue sides.
    ImageBuffer src = makeSolidImage(300, 100, 255, 0, 0);
    for (int y = 0; y < 100; ++y)
    {
        for (int x = 100; x < 200; ++x)
            src.setPixel(x, y, 30, 200, 60);
        for (int x = 200; x < 300; ++x)
            src.setPixel(x, y, 0, 0, 255);
    }
    ImageBuffer normalizedOut;
    CHECK(saveAvatarImage(dir, src, &normalizedOut));
    CHECK(normalizedOut.width == 128 && normalizedOut.height == 128);
    CHECK(hasAvatarImage(dir));
    CHECK(std::filesystem::exists(pathFromUtf8(path)));

    std::vector<uint8_t> bytes;
    CHECK(readWholeFile(pathFromUtf8(path), bytes));
    CHECK(bytes.size() > 500);
    CHECK(bytes[0] == 0xFF && bytes[1] == 0xD8);
    // SOF0 baseline marker, and no EXIF/GPS metadata or progressive SOF2.
    CHECK(containsBytes(bytes, "\xFF\xC0"));
    CHECK(!containsBytes(bytes, "\xFF\xC2"));
    CHECK(!containsBytes(bytes, "Exif"));
    CHECK(!containsBytes(bytes, "GPS"));

    CHECK(loadAvatarImage(dir, loaded));
    CHECK(loaded.width == 128 && loaded.height == 128);
    const auto c = loaded.pixel(64, 64);
    CHECK(approx(c[0], 30, 40));
    CHECK(approx(c[1], 200, 20));
    CHECK(approx(c[2], 60, 40));
    const auto edge = loaded.pixel(4, 4);
    CHECK(approx(edge[1], 200, 30));
    CHECK(edge[0] < 140);

    // Overwrite is atomic: no temp files are left behind and the new image wins.
    ImageBuffer second = makeSolidImage(64, 64, 30, 60, 220);
    CHECK(saveAvatarImage(dir, second));
    CHECK(loadAvatarImage(dir, loaded));
    const auto c2 = loaded.pixel(64, 64);
    CHECK(c2[2] > 170 && c2[0] < 100);
    int leftoverTemps = 0;
    const auto dirPath = pathFromUtf8(dir);
    for (const auto& entry : std::filesystem::directory_iterator(dirPath / "avatars"))
        if (entry.path().filename().string().find(".tmp.") != std::string::npos)
            ++leftoverTemps;
    CHECK(leftoverTemps == 0);

    // Failed save due to invalid input must not clobber the existing good avatar.
    ImageBuffer invalid;
    CHECK(!saveAvatarImage(dir, invalid));
    CHECK(loadAvatarImage(dir, loaded));
    cleanupDir(dir);
}

void testCorruptFallbackAndRemove()
{
    const std::string dir = makeTempSupportDir("corrupt");
    const std::string path = selfAvatarPath(dir);
    std::error_code ec;
    std::filesystem::create_directories(pathFromUtf8(path).parent_path(), ec);
    {
        std::ofstream out(pathFromUtf8(path), std::ios::binary);
        out << "not a jpeg at all";
    }
    ImageBuffer loaded;
    CHECK(!loadAvatarImage(dir, loaded)); // corrupt silently falls back
    CHECK(!loaded.isValid());

    CHECK(saveAvatarImage(dir, makeSolidImage(32, 32, 100, 120, 140)));
    CHECK(loadAvatarImage(dir, loaded));
    CHECK(removeAvatarImage(dir));
    CHECK(!hasAvatarImage(dir));
    CHECK(!loadAvatarImage(dir, loaded));
    CHECK(removeAvatarImage(dir)); // removing missing is idempotent
    cleanupDir(dir);
}

void testExifOrientation()
{
    // Minimal JPEG prefix with an APP1 Exif IFD0 Orientation=6 entry (little endian).
    std::vector<uint8_t> bytes = { 0xFF, 0xD8, 0xFF, 0xE1, 0x00, 0x22 };
    const char exif[] = "Exif\0\0";
    bytes.insert(bytes.end(), exif, exif + 6);
    // TIFF: II, 0x2A00, offset 8, 1 IFD entry, tag 0x0112, type SHORT, count 1, value 6, next 0.
    const uint8_t tiff[] = {
        'I', 'I', 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00,
        0x01, 0x00,
        0x12, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00
    };
    bytes.insert(bytes.end(), tiff, tiff + sizeof(tiff));
    bytes.push_back(0xFF);
    bytes.push_back(0xD9);
    CHECK(readExifOrientation(bytes) == 6);
    CHECK(readExifOrientation(std::vector<uint8_t> { 0xFF, 0xD8, 0xFF, 0xD9 }) == 1);

    ImageBuffer src = makeSolidImage(4, 2, 0, 0, 0);
    src.setPixel(0, 0, 255, 0, 0);
    const ImageBuffer rotated = applyExifOrientation(src, 6);
    CHECK(rotated.width == 2 && rotated.height == 4);
    // Orientation 6 rotates 90 CW: top-left maps to top-right.
    const auto tr = rotated.pixel(1, 0);
    CHECK(tr[0] == 255 && tr[1] == 0);
}

void testCoachMarkPersistence()
{
    std::map<std::string, bool> prefs;
    AvatarCoachFlag flag(
        [&] {
            const auto it = prefs.find(kAvatarCoachSeenKey);
            return it != prefs.end() && it->second;
        },
        [&](bool seen) { prefs[kAvatarCoachSeenKey] = seen; });
    CHECK(!flag.isSeen());
    flag.markSeen();
    CHECK(prefs[kAvatarCoachSeenKey]);
    CHECK(flag.isSeen());

    // Simulate reload from persisted ExtraState.
    AvatarCoachFlag reloaded(
        [&] {
            const auto it = prefs.find(kAvatarCoachSeenKey);
            return it != prefs.end() && it->second;
        },
        [&](bool seen) { prefs[kAvatarCoachSeenKey] = seen; });
    CHECK(reloaded.isSeen());
}

} // namespace

int main()
{
    testCoverCropAndNormalize();
    testDownsampleBeforeCrop();
    testSaveReloadRoundTripAndStrippedBaselineJpeg();
    testCorruptFallbackAndRemove();
    testExifOrientation();
    testCoachMarkPersistence();
    if (failures != 0)
    {
        std::cerr << failures << " check(s) failed" << std::endl;
        return 1;
    }
    std::cout << "room_avatar_store: all checks passed" << std::endl;
    return 0;
}
