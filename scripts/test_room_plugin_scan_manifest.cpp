// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomPluginScanManifest.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_set>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/time.h>
#endif

namespace fs = std::filesystem;

namespace
{

struct TempDir {
    fs::path path;

    TempDir()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("sonoroom-manifest-test-" + std::to_string(stamp));
        fs::create_directories(path);
    }

    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeBytes(const fs::path& file, const std::string& data)
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    assert(out.is_open());
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    assert(out.good());
}

void setMtimeSeconds(const fs::path& file, int64_t sec)
{
#if !defined(_WIN32)
    struct timeval tv[2];
    tv[0].tv_sec = static_cast<time_t>(sec);
    tv[0].tv_usec = 0;
    tv[1].tv_sec = static_cast<time_t>(sec);
    tv[1].tv_usec = 0;
    assert(::utimes(file.c_str(), tv) == 0);
#else
    // Offset by +500 ms so C++17 file_time_type <-> system_clock conversion jitter
    // cannot flip duration_cast<seconds> across a whole-second boundary.
    const auto targetSys = std::chrono::system_clock::time_point(
        std::chrono::seconds(sec) + std::chrono::milliseconds(500));
    const auto targetFile = std::chrono::time_point_cast<fs::file_time_type::duration>(
        targetSys - std::chrono::system_clock::now() + fs::file_time_type::clock::now());
    std::error_code ec;
    fs::last_write_time(file, targetFile, ec);
    assert(!ec);
#endif
}

int64_t getMtimeSeconds(const fs::path& file)
{
#if !defined(_WIN32)
    struct stat st {
    };
    assert(::stat(file.c_str(), &st) == 0);
    return static_cast<int64_t>(st.st_mtime);
#else
    std::error_code ec;
    const auto ft = fs::last_write_time(file, ec);
    assert(!ec);
    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count());
#endif
}

void testFileWarmSkipAndInvalidation(const fs::path& root)
{
    const auto plugin = root / "Example.vst3";
    writeBytes(plugin, "initial-plugin-binary");
    setMtimeSeconds(plugin, 1700000000);

    roompluginmanifest::Manifest manifest;
    assert(!manifest.isUnchanged(plugin.string()));
    assert(manifest.recordPath(plugin.string()));
    assert(manifest.isUnchanged(plugin.string()));

    // Mtime change invalidates warm skip even when size is identical.
    setMtimeSeconds(plugin, 1700000010);
    assert(!manifest.isUnchanged(plugin.string()));
    assert(manifest.recordPath(plugin.string()));
    assert(manifest.isUnchanged(plugin.string()));

    // Size change invalidates warm skip even when mtime is kept identical.
    const int64_t pinnedMtime = getMtimeSeconds(plugin);
    writeBytes(plugin, "updated-plugin-binary-longer");
    setMtimeSeconds(plugin, pinnedMtime);
    assert(!manifest.isUnchanged(plugin.string()));
    assert(manifest.recordPath(plugin.string()));
    assert(manifest.isUnchanged(plugin.string()));
}

void testBundleInnerBinaryDetection(const fs::path& root)
{
    const auto bundle = root / "Bundle.vst3";
    const auto infoPlist = bundle / "Contents" / "Info.plist";
    const auto macBinary = bundle / "Contents" / "MacOS" / "Bundle";

    writeBytes(infoPlist, "<plist><dict><key>CFBundleName</key><string>Bundle</string></dict></plist>");
    writeBytes(macBinary, "mach-o-v1");
    setMtimeSeconds(macBinary, 1700000100);
    setMtimeSeconds(infoPlist, 1700000100);
    setMtimeSeconds(bundle / "Contents" / "MacOS", 1700000100);
    setMtimeSeconds(bundle / "Contents", 1700000100);
    setMtimeSeconds(bundle, 1700000100);

    roompluginmanifest::Manifest manifest;
    assert(manifest.recordPath(bundle.string()));
    assert(manifest.isUnchanged(bundle.string()));

    // Modify Contents/MacOS binary mtime while preserving outer bundle directory mtime.
    writeBytes(macBinary, "mach-o-v2");
    setMtimeSeconds(macBinary, 1700000200);
    setMtimeSeconds(bundle / "Contents" / "MacOS", 1700000100);
    setMtimeSeconds(bundle / "Contents", 1700000100);
    setMtimeSeconds(bundle, 1700000100);
    assert(!manifest.isUnchanged(bundle.string()));

    assert(manifest.recordPath(bundle.string()));
    assert(manifest.isUnchanged(bundle.string()));

    // Size change in Contents/MacOS binary with identical mtime must also invalidate.
    writeBytes(macBinary, "mach-o-v2-with-more-bytes");
    setMtimeSeconds(macBinary, 1700000200);
    setMtimeSeconds(bundle / "Contents" / "MacOS", 1700000100);
    setMtimeSeconds(bundle / "Contents", 1700000100);
    setMtimeSeconds(bundle, 1700000100);
    assert(!manifest.isUnchanged(bundle.string()));

    // Info.plist edit (mtime bump) must also invalidate.
    assert(manifest.recordPath(bundle.string()));
    writeBytes(infoPlist, "<plist><dict><key>CFBundleVersion</key><string>2.0.1</string></dict></plist>");
    setMtimeSeconds(infoPlist, 1700000250);
    setMtimeSeconds(bundle / "Contents", 1700000100);
    setMtimeSeconds(bundle, 1700000100);
    assert(!manifest.isUnchanged(bundle.string()));
}

void testPruneMissing(const fs::path& root)
{
    const auto keep = root / "Keep.vst3";
    const auto gone = root / "Gone.vst3";
    writeBytes(keep, "keep");
    writeBytes(gone, "gone");

    roompluginmanifest::Manifest manifest;
    assert(manifest.recordPath(keep.string()));
    assert(manifest.recordPath(gone.string()));
    assert(manifest.size() == 2u);

    fs::remove(gone);
    assert(!manifest.isUnchanged(gone.string()));
    manifest.pruneMissing();
    assert(manifest.size() == 1u);
    assert(manifest.get(keep.string()).has_value());
    assert(!manifest.get(gone.string()).has_value());

    // Overload accepting explicit existing path set.
    const auto extra = root / "Extra.vst3";
    writeBytes(extra, "extra");
    assert(manifest.recordPath(extra.string()));
    assert(manifest.size() == 2u);
    std::unordered_set<std::string> known{keep.string()};
    manifest.pruneMissing(known);
    assert(manifest.size() == 1u);
    assert(manifest.get(keep.string()).has_value());
    assert(!manifest.get(extra.string()).has_value());
}

void testRoundTripAndAtomicSave(const fs::path& root)
{
    roompluginmanifest::Manifest manifest;
    manifest.record({"/Library/Audio/Plug-Ins/VST3/My Plugin\\v1.vst3", 1700001234, 987654321ULL});
    manifest.record({"/tmp/odd\tname\nplugin.vst3", -5, 42ULL});

    const std::string encoded = roompluginmanifest::serialize(manifest);
    const auto decoded = roompluginmanifest::deserialize(encoded);
    assert(decoded.size() == 2u);
    assert(*decoded.get("/Library/Audio/Plug-Ins/VST3/My Plugin\\v1.vst3") ==
           *manifest.get("/Library/Audio/Plug-Ins/VST3/My Plugin\\v1.vst3"));
    assert(*decoded.get("/tmp/odd\tname\nplugin.vst3") == *manifest.get("/tmp/odd\tname\nplugin.vst3"));

    const auto manifestPath = root / "nested" / "manifest.tsv";
    assert(roompluginmanifest::saveToFileAtomic(manifestPath.string(), manifest));
    const auto loaded = roompluginmanifest::loadFromFile(manifestPath.string());
    assert(loaded.size() == 2u);

    // Ensure no temp files were left behind.
    for (const auto& entry : fs::directory_iterator(manifestPath.parent_path())) {
        assert(entry.path().filename() == "manifest.tsv");
    }
}

void testCorruptManifestFallback(const fs::path& root)
{
    assert(roompluginmanifest::deserialize("").empty());
    assert(roompluginmanifest::deserialize("NOT_A_HEADER\n1\t2\t/a\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\nbadline\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\nnotnum\t2\t/a\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\n1\t-2\t/a\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\n1\t2\t/a\textra\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\n1\t2\t/bad\\escape\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\n1\t2\t\n").empty());
    assert(roompluginmanifest::deserialize("SONOROOM_PLUGIN_MANIFEST_V1\n1\t2\t/dangling\\").empty());

    const auto missingFile = root / "does-not-exist.tsv";
    assert(roompluginmanifest::loadFromFile(missingFile.string()).empty());

    const auto corruptFile = root / "corrupt.tsv";
    writeBytes(corruptFile, "\x01\x02garbage\xff\x00manifest");
    assert(roompluginmanifest::loadFromFile(corruptFile.string()).empty());
}

} // namespace

int main()
{
    TempDir temp;
    testFileWarmSkipAndInvalidation(temp.path);
    testBundleInnerBinaryDetection(temp.path);
    testPruneMissing(temp.path);
    testRoundTripAndAtomicSave(temp.path);
    testCorruptManifestFallback(temp.path);
    std::cout << "test_room_plugin_scan_manifest: PASS\n";
    return 0;
}
