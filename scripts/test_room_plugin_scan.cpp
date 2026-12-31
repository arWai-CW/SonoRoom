// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomPluginScan.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/time.h>
#endif

namespace fs = std::filesystem;

namespace
{

struct TempDir {
    fs::path path;

    explicit TempDir(const std::string& prefix)
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / (prefix + std::to_string(stamp));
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
    const auto targetSys =
        std::chrono::system_clock::time_point(std::chrono::seconds(sec) + std::chrono::milliseconds(500));
    const auto targetFile = std::chrono::time_point_cast<fs::file_time_type::duration>(
        targetSys - std::chrono::system_clock::now() + fs::file_time_type::clock::now());
    std::error_code ec;
    fs::last_write_time(file, targetFile, ec);
    assert(!ec);
#endif
}

class FakeAudioPluginFormat final : public juce::AudioPluginFormat
{
public:
    explicit FakeAudioPluginFormat(juce::String nameIn, int uidBaseIn = 1000)
        : formatName(std::move(nameIn)), uidBase(uidBaseIn)
    {
    }

    void setCandidates(juce::StringArray list) { candidateList = std::move(list); }

    void setValidFiles(std::unordered_set<std::string> files) { validFiles = std::move(files); }

    void resetCounts()
    {
        findCalls = 0;
        scannedIdentifiers.clear();
    }

    juce::String getName() const override { return formatName; }

    void findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>& results,
                             const juce::String& fileOrIdentifier) override
    {
        ++findCalls;
        scannedIdentifiers.push_back(fileOrIdentifier.toStdString());

        if (validFiles.find(fileOrIdentifier.toStdString()) == validFiles.end())
            return;

        auto desc = std::make_unique<juce::PluginDescription>();
        desc->name = juce::File(fileOrIdentifier).getFileNameWithoutExtension();
        desc->descriptiveName = desc->name;
        desc->pluginFormatName = formatName;
        desc->category = "Effect";
        desc->manufacturerName = "SonoRoomTest";
        desc->version = "1.0.0";
        desc->fileOrIdentifier = fileOrIdentifier;
        desc->uniqueId =
            uidBase + static_cast<int>(std::hash<std::string>{}(fileOrIdentifier.toStdString()) & 0x7fffff);
        desc->deprecatedUid = desc->uniqueId;
        desc->lastFileModTime = juce::File(fileOrIdentifier).getLastModificationTime();
        results.add(desc.release());
    }

    bool fileMightContainThisPluginType(const juce::String&) override { return true; }

    juce::String getNameOfPluginFromIdentifier(const juce::String& fileOrIdentifier) override
    {
        return juce::File(fileOrIdentifier).getFileName();
    }

    bool pluginNeedsRescanning(const juce::PluginDescription& desc) override
    {
        return desc.pluginFormatName != formatName;
    }

    juce::StringArray searchPathsForPlugins(const juce::FileSearchPath&, bool, bool) override { return candidateList; }

    bool doesPluginStillExist(const juce::PluginDescription& description) override
    {
        return juce::File(description.fileOrIdentifier).exists();
    }

    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }

    bool canScanForPlugins() const override { return true; }
    bool isTrivialToScan() const override { return false; }

    void createPluginInstance(const juce::PluginDescription&, double, int, PluginCreationCallback callback) override
    {
        callback(nullptr, "Not implemented in FakeAudioPluginFormat");
    }

    bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }

    int findCalls = 0;
    std::vector<std::string> scannedIdentifiers;

private:
    juce::String formatName;
    int uidBase = 1000;
    juce::StringArray candidateList;
    std::unordered_set<std::string> validFiles;
};

class CrashingCustomScanner final : public juce::KnownPluginList::CustomScanner
{
public:
    explicit CrashingCustomScanner(std::unordered_set<std::string> crashingIdsIn)
        : crashingIds(std::move(crashingIdsIn))
    {
    }

    bool findPluginTypesFor(juce::AudioPluginFormat& format, juce::OwnedArray<juce::PluginDescription>& result,
                            const juce::String& fileOrIdentifier) override
    {
        ++calls[fileOrIdentifier.toStdString()];
        if (crashingIds.find(fileOrIdentifier.toStdString()) != crashingIds.end())
            return false;
        format.findAllTypesForFile(result, fileOrIdentifier);
        return true;
    }

    std::unordered_map<std::string, int> calls;

private:
    std::unordered_set<std::string> crashingIds;
};

void testColdWarmAndForceRescan()
{
    TempDir dir("sonoroom-scan-basic-");
    const auto pluginA = dir.path / "PluginA.vst3";
    const auto pluginB = dir.path / "PluginB.vst3";
    const auto broken = dir.path / "Broken.vst3";
    writeBytes(pluginA, "plugin-a-v1");
    writeBytes(pluginB, "plugin-b-v1");
    writeBytes(broken, "broken-plugin");
    setMtimeSeconds(pluginA, 1700000100);
    setMtimeSeconds(pluginB, 1700000200);
    setMtimeSeconds(broken, 1700000300);

    juce::AudioPluginFormatManager formats;
    auto fakeFormatOwned = std::make_unique<FakeAudioPluginFormat>("FakeVST3");
    auto* fakeFormat = fakeFormatOwned.get();
    fakeFormat->setCandidates(
        {juce::String(pluginA.string()), juce::String(pluginB.string()), juce::String(broken.string())});
    fakeFormat->setValidFiles({pluginA.string(), pluginB.string()});
    formats.addFormat(std::move(fakeFormatOwned));

    juce::KnownPluginList known;
    roompluginmanifest::Manifest manifest;
    const juce::File guardFile((dir.path / "scan.txt").string());

    // 1. Cold scan: all 3 candidates scanned; only valid plugins recorded in known + manifest.
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        while (scan.step([](const roomplugins::Progress&) {})) {
        }
    }

    assert(fakeFormat->findCalls == 3);
    assert(roomplugins::knownContainsIdentifier(known, juce::String(pluginA.string()), "FakeVST3"));
    assert(roomplugins::knownContainsIdentifier(known, juce::String(pluginB.string()), "FakeVST3"));
    assert(!roomplugins::knownContainsIdentifier(known, juce::String(broken.string()), "FakeVST3"));
    assert(manifest.isUnchanged(pluginA.string()));
    assert(manifest.isUnchanged(pluginB.string()));
    assert(!manifest.isUnchanged(broken.string()));

    // 2. Warm scan with only valid plugins: 100% cache hit in a single step() call, 0 rescans.
    fakeFormat->setCandidates({juce::String(pluginA.string()), juce::String(pluginB.string())});
    fakeFormat->resetCounts();
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        const bool more = scan.step([](const roomplugins::Progress&) {});
        assert(!more);
    }
    assert(fakeFormat->findCalls == 0);

    // 3. Modify PluginA on disk -> force rescan only PluginA, warm-skip PluginB.
    writeBytes(pluginA, "plugin-a-v2-updated");
    setMtimeSeconds(pluginA, 1700000500);
    assert(!manifest.isUnchanged(pluginA.string()));
    fakeFormat->resetCounts();
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        while (scan.step([](const roomplugins::Progress&) {})) {
        }
    }
    assert(fakeFormat->findCalls == 1);
    assert(fakeFormat->scannedIdentifiers.size() == 1);
    assert(fakeFormat->scannedIdentifiers[0] == pluginA.string());
    assert(manifest.isUnchanged(pluginA.string()));
    assert(manifest.isUnchanged(pluginB.string()));
}

void testDeadMansPedalAndDynamicBlacklistSync()
{
    TempDir dir("sonoroom-scan-blacklist-");
    const auto preCrashed = dir.path / "PreCrashed.vst3";
    const auto crashNow = dir.path / "CrashNow.vst3";
    const auto healthy = dir.path / "Healthy.vst3";
    writeBytes(preCrashed, "pre-crashed");
    writeBytes(crashNow, "crash-now");
    writeBytes(healthy, "healthy");

    const juce::File guardFile((dir.path / "scan.txt").string());
    assert(guardFile.replaceWithText(juce::String(preCrashed.string()) + "\n", true, true));

    juce::AudioPluginFormatManager formats;
    auto fakeFormatOwned = std::make_unique<FakeAudioPluginFormat>("FakeVST3");
    auto* fakeFormat = fakeFormatOwned.get();
    // Include crashNow twice to verify incremental blacklist sync skips the second occurrence in O(1).
    fakeFormat->setCandidates({juce::String(preCrashed.string()), juce::String(crashNow.string()),
                               juce::String(crashNow.string()), juce::String(healthy.string())});
    fakeFormat->setValidFiles({preCrashed.string(), crashNow.string(), healthy.string()});
    formats.addFormat(std::move(fakeFormatOwned));

    juce::KnownPluginList known;
    auto customScannerOwned =
        std::make_unique<CrashingCustomScanner>(std::unordered_set<std::string>{crashNow.string()});
    auto* customScanner = customScannerOwned.get();
    known.setCustomScanner(std::move(customScannerOwned));

    roompluginmanifest::Manifest manifest;
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        while (scan.step([](const roomplugins::Progress&) {})) {
        }
    }

    assert(known.getBlacklistedFiles().contains(juce::String(preCrashed.string())));
    assert(known.getBlacklistedFiles().contains(juce::String(crashNow.string())));
    assert(!known.getBlacklistedFiles().contains(juce::String(healthy.string())));

    assert(customScanner->calls[preCrashed.string()] == 0);
    assert(customScanner->calls[crashNow.string()] == 1);
    assert(customScanner->calls[healthy.string()] == 1);

    assert(!manifest.isUnchanged(preCrashed.string()));
    assert(!manifest.isUnchanged(crashNow.string()));
    assert(manifest.isUnchanged(healthy.string()));
    assert(roomplugins::knownContainsIdentifier(known, juce::String(healthy.string()), "FakeVST3"));
}

void testCrossFormatCompositeKeyIsolation()
{
    TempDir dir("sonoroom-scan-multiformat-");
    const auto sharedPlugin = dir.path / "Shared.plugin";
    writeBytes(sharedPlugin, "dual-format-plugin");

    juce::AudioPluginFormatManager formats;
    auto formatAOwned = std::make_unique<FakeAudioPluginFormat>("FormatA", 1000);
    auto formatBOwned = std::make_unique<FakeAudioPluginFormat>("FormatB", 20000000);
    auto* formatA = formatAOwned.get();
    auto* formatB = formatBOwned.get();
    formatA->setCandidates({juce::String(sharedPlugin.string())});
    formatB->setCandidates({juce::String(sharedPlugin.string())});
    formatA->setValidFiles({sharedPlugin.string()});
    formatB->setValidFiles({sharedPlugin.string()});
    formats.addFormat(std::move(formatAOwned));
    formats.addFormat(std::move(formatBOwned));

    juce::KnownPluginList known;
    juce::PluginDescription descA;
    descA.name = "Shared";
    descA.pluginFormatName = "FormatA";
    descA.fileOrIdentifier = juce::String(sharedPlugin.string());
    descA.uniqueId = 42;
    descA.deprecatedUid = 42;
    known.addType(descA);

    roompluginmanifest::Manifest manifest;
    assert(manifest.recordPath(sharedPlugin.string()));

    const juce::File guardFile((dir.path / "scan.txt").string());
    std::vector<std::string> publishedNames;
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        while (scan.step([&](const roomplugins::Progress& progress) {
            if (progress.name.isNotEmpty())
                publishedNames.push_back(progress.name.toStdString());
        })) {
        }
    }

    // Part 1: FormatA warm-skips because (FormatA, sharedPlugin) is known and manifest matches.
    // FormatB must NOT collide with FormatA's composite key in knownIndex, so Scan publishes
    // progress and invokes scanner for FormatB (1 published name, not 0 and not 2).
    assert(publishedNames.size() == 1);
    assert(publishedNames[0] == "Shared.plugin");
    assert(formatA->findCalls == 0);

    // Part 2: Once (FormatB, sharedPlugin) is also present in KnownPluginList, a new Scan
    // warm-skips both formats in a single step() with zero progress notifications and zero rescans.
    juce::PluginDescription descB;
    descB.name = "Shared";
    descB.pluginFormatName = "FormatB";
    descB.fileOrIdentifier = juce::String(sharedPlugin.string());
    descB.uniqueId = 43;
    descB.deprecatedUid = 43;
    known.addType(descB);

    publishedNames.clear();
    formatA->resetCounts();
    formatB->resetCounts();
    {
        roomplugins::Scan scan(known, formats, guardFile, &manifest);
        const bool more = scan.step([&](const roomplugins::Progress& progress) {
            if (progress.name.isNotEmpty())
                publishedNames.push_back(progress.name.toStdString());
        });
        assert(!more);
    }
    assert(publishedNames.empty());
    assert(formatA->findCalls == 0);
    assert(formatB->findCalls == 0);
}

double benchmarkWarmScanMs(int numPlugins, int numBlacklisted)
{
    TempDir dir("sonoroom-scan-bench-" + std::to_string(numPlugins) + "-");

    juce::StringArray candidates;
    juce::KnownPluginList known;
    roompluginmanifest::Manifest manifest;

    for (int i = 0; i < numPlugins; ++i) {
        const auto file = dir.path / ("Plugin_" + std::to_string(i) + ".vst3");
        writeBytes(file, "p");
        const auto pathStr = file.string();
        candidates.add(juce::String(pathStr));

        juce::PluginDescription desc;
        desc.name = "Plugin_" + juce::String(i);
        desc.descriptiveName = desc.name;
        desc.pluginFormatName = "FakeVST3";
        desc.category = "Effect";
        desc.manufacturerName = "SonoRoomBench";
        desc.version = "1.0.0";
        desc.fileOrIdentifier = juce::String(pathStr);
        desc.uniqueId = 10000 + i;
        desc.deprecatedUid = 10000 + i;
        known.addType(desc);
        assert(manifest.recordPath(pathStr));
    }

    for (int i = 0; i < numBlacklisted; ++i) {
        known.addToBlacklist(juce::String((dir.path / ("Blacklisted_" + std::to_string(i) + ".vst3")).string()));
    }

    juce::AudioPluginFormatManager formats;
    auto fakeFormatOwned = std::make_unique<FakeAudioPluginFormat>("FakeVST3");
    auto* fakeFormat = fakeFormatOwned.get();
    fakeFormat->setCandidates(candidates);
    formats.addFormat(std::move(fakeFormatOwned));

    const juce::File guardFile((dir.path / "scan.txt").string());

    const auto start = std::chrono::steady_clock::now();
    roomplugins::Scan scan(known, formats, guardFile, &manifest);
    const bool more = scan.step([](const roomplugins::Progress&) {});
    const auto elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    assert(!more);
    assert(fakeFormat->findCalls == 0);
    return elapsedMs;
}

void testWarmScanScalability()
{
    const double ms500 = benchmarkWarmScanMs(500, 200);
    const double ms1000 = benchmarkWarmScanMs(1000, 200);

    std::cout << "[bench] warm scan 500 plugins (+200 blacklisted): " << ms500 << " ms\n";
    std::cout << "[bench] warm scan 1000 plugins (+200 blacklisted): " << ms1000 << " ms\n";

    // With O(K + B + N) hash indexes, 1,000 warm plugins should complete quickly
    // (typically < 25 ms) rather than hundreds of ms / seconds under O(N * (K + B)).
    assert(ms1000 < 2000.0);
}

} // namespace

int main()
{
    testColdWarmAndForceRescan();
    testDeadMansPedalAndDynamicBlacklistSync();
    testCrossFormatCompositeKeyIsolation();
    testWarmScanScalability();
    std::cout << "All RoomPluginScan hash-index tests passed.\n";
    return 0;
}
