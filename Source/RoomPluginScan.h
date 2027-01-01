#pragma once

#include "RoomPluginScanManifest.h"
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <string>
#include <unordered_set>

namespace roomplugins
{
inline constexpr auto workerArgument = "--shared-reverb-scan-worker";

inline juce::String workerDirectory(const juce::StringArray& args)
{
    return args.size() == 2 && args[0] == workerArgument ? args[1] : juce::String();
}

inline juce::File dataDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("SonoRoom");
}

inline juce::File scanGuardFile()
{
    return dataDirectory().getChildFile("shared-reverb-scan.txt");
}

inline juce::File cacheFile()
{
    return dataDirectory().getChildFile("shared-reverb-plugins.xml");
}

inline juce::File manifestFile()
{
    return dataDirectory().getChildFile("shared-reverb-plugins.manifest.tsv");
}

inline bool knownContainsIdentifier(const juce::KnownPluginList& plugins, const juce::String& identifier,
                                    const juce::String& formatName)
{
    for (const auto& desc : plugins.getTypes()) {
        if (desc.fileOrIdentifier == identifier && desc.pluginFormatName == formatName)
            return true;
    }
    return false;
}

inline void pruneManifestToKnown(roompluginmanifest::Manifest& manifest, const juce::KnownPluginList& plugins)
{
    std::unordered_set<std::string> existingPaths;
    for (const auto& desc : plugins.getTypes()) {
        if (juce::File::isAbsolutePath(desc.fileOrIdentifier))
            existingPaths.insert(desc.fileOrIdentifier.toStdString());
    }
    manifest.pruneMissing(existingPaths);
}

inline void removeMissingTypes(juce::KnownPluginList& plugins, juce::AudioPluginFormatManager& formats)
{
    for (const auto& desc : plugins.getTypes()) {
        for (auto* format : formats.getFormats()) {
            if (format->getName() == desc.pluginFormatName) {
                if (!format->doesPluginStillExist(desc))
                    plugins.removeType(desc);
                break;
            }
        }
    }
}

struct Progress
{
    double fraction = -1.0;
    juce::String name;
};

class Scan
{
public:
    Scan(juce::KnownPluginList& list, juce::AudioPluginFormatManager& manager, juce::File guardFile,
         roompluginmanifest::Manifest* manifestPtr = nullptr)
        : plugins(list), formats(manager), guard(std::move(guardFile)), manifest(manifestPtr)
    {
        juce::PluginDirectoryScanner::applyBlacklistingsFromDeadMansPedal(plugins, guard);
        buildIndexes();
    }

    template <typename Publish>
    bool step(Publish publish)
    {
        while (formatIndex < formats.getNumFormats()) {
            auto& format = *formats.getFormat(formatIndex);
            const auto formatNameStd = format.getName().toStdString();

            if (!formatInitialized) {
                publish(Progress{formatIndex == 0 ? -1.0 : fraction(0.0), {}});
                candidates = format.searchPathsForPlugins(format.getDefaultLocationsToSearch(), true, false);
                reorderForDeadMansPedal(candidates);
                candidateIndex = 0;
                formatInitialized = true;
                scanner = std::make_unique<juce::PluginDirectoryScanner>(plugins, format, juce::FileSearchPath(), false,
                                                                         guard);
                syncBlacklistFromPlugins();
            }

            while (candidateIndex < candidates.size()) {
                const auto identifier = candidates[candidateIndex];
                if (identifier.isEmpty()) {
                    ++candidateIndex;
                    continue;
                }

                const auto identifierStd = identifier.toStdString();
                if (isBlacklisted(identifierStd)) {
                    ++candidateIndex;
                    continue;
                }

                const bool isPath = juce::File::isAbsolutePath(identifier);
                const bool knownHasEntry = hasKnownEntry(formatNameStd, identifierStd);
                const bool manifestMatches = isPath && manifest != nullptr && manifest->isUnchanged(identifierStd);

                // Warm skip: plugin is already indexed and its on-disk fingerprint is unchanged.
                if (isPath && knownHasEntry && manifestMatches) {
                    ++candidateIndex;
                    continue;
                }

                auto name = format.getNameOfPluginFromIdentifier(identifier);
                if (juce::File::isAbsolutePath(name))
                    name = juce::File(name).getFileName();
                const double localProgress =
                    candidates.isEmpty() ? 0.0 : static_cast<double>(candidateIndex) / candidates.size();
                if (name.isNotEmpty())
                    publish(Progress{fraction(localProgress), name});

                const bool forceRescan = isPath && manifest != nullptr && !manifestMatches;
                const int prevFailedCount = scanner->getFailedFiles().size();
                juce::String scannedName;
                scanner->setFilesOrIdentifiersToScan(juce::StringArray{identifier});
                scanner->scanNextFile(!forceRescan, scannedName);

                syncBlacklistFromPlugins();
                const bool blacklistedAfterScan = isBlacklisted(identifierStd);
                if (!knownHasEntry && !blacklistedAfterScan && scanner->getFailedFiles().size() == prevFailedCount) {
                    if (auto desc = plugins.getTypeForFile(identifier)) {
                        knownIndex.insert(
                            KnownKey{desc->pluginFormatName.toStdString(), desc->fileOrIdentifier.toStdString()});
                    }
                }

                if (isPath && manifest != nullptr && !blacklistedAfterScan &&
                    hasKnownEntry(formatNameStd, identifierStd)) {
                    manifest->recordPath(identifierStd);
                }

                ++candidateIndex;
                return formatIndex < formats.getNumFormats();
            }

            scanner.reset();
            candidates.clear();
            candidateIndex = 0;
            formatInitialized = false;
            ++formatIndex;
        }
        return false;
    }

private:
    struct KnownKey {
        std::string formatName;
        std::string identifier;

        bool operator==(const KnownKey& other) const noexcept
        {
            return formatName == other.formatName && identifier == other.identifier;
        }
    };

    struct KnownKeyHash {
        size_t operator()(const KnownKey& key) const noexcept
        {
            const size_t h1 = std::hash<std::string>{}(key.formatName);
            const size_t h2 = std::hash<std::string>{}(key.identifier);
            return h1 ^ (h2 + 0x9e3779b9u + (h1 << 6) + (h1 >> 2));
        }
    };

    void buildIndexes()
    {
        const auto types = plugins.getTypes();
        knownIndex.reserve(static_cast<size_t>(types.size()));
        for (const auto& desc : types)
            knownIndex.insert(KnownKey{desc.pluginFormatName.toStdString(), desc.fileOrIdentifier.toStdString()});

        const auto& blacklisted = plugins.getBlacklistedFiles();
        blacklistedIndex.reserve(static_cast<size_t>(blacklisted.size()));
        syncedBlacklistCount = 0;
        syncBlacklistFromPlugins();
    }

    void syncBlacklistFromPlugins()
    {
        const auto& blacklisted = plugins.getBlacklistedFiles();
        if (blacklisted.size() < syncedBlacklistCount) {
            blacklistedIndex.clear();
            syncedBlacklistCount = 0;
        }
        for (int i = syncedBlacklistCount; i < blacklisted.size(); ++i)
            blacklistedIndex.insert(blacklisted[i].toStdString());
        syncedBlacklistCount = blacklisted.size();
    }

    bool isBlacklisted(const std::string& identifier) const
    {
        return blacklistedIndex.find(identifier) != blacklistedIndex.end();
    }

    bool hasKnownEntry(const std::string& formatName, const std::string& identifier) const
    {
        return knownIndex.find(KnownKey{formatName, identifier}) != knownIndex.end();
    }

    void reorderForDeadMansPedal(juce::StringArray& list) const
    {
        if (!guard.existsAsFile())
            return;
        juce::StringArray crashed;
        crashed.addLines(guard.loadFileAsString());
        crashed.removeEmptyStrings();
        for (const auto& file : crashed) {
            for (int j = list.size(); --j >= 0;) {
                if (file == list[j])
                    list.move(j, list.size() - 1);
            }
        }
    }

    double fraction(double currentFormat) const
    {
        return (formatIndex + currentFormat) / formats.getNumFormats();
    }

    juce::KnownPluginList& plugins;
    juce::AudioPluginFormatManager& formats;
    juce::File guard;
    roompluginmanifest::Manifest* manifest = nullptr;
    std::unique_ptr<juce::PluginDirectoryScanner> scanner;
    juce::StringArray candidates;
    std::unordered_set<KnownKey, KnownKeyHash> knownIndex;
    std::unordered_set<std::string> blacklistedIndex;
    int syncedBlacklistCount = 0;
    int candidateIndex = 0;
    int formatIndex = 0;
    bool formatInitialized = false;
};

inline int runWorker(const juce::File& directory)
{
    auto input = juce::parseXML(directory.getChildFile("input.xml"));
    if (!input || !input->hasTagName("KNOWNPLUGINS"))
        return 1;

    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager(formats);
    juce::KnownPluginList plugins;
    plugins.recreateFromXml(*input);

    const auto workerManifestPath = directory.getChildFile("manifest.tsv").getFullPathName().toStdString();
    auto manifest = roompluginmanifest::loadFromFile(workerManifestPath);

    Scan scan(plugins, formats, directory.getChildFile("scan.txt"), &manifest);
    while (scan.step([&](const Progress& progress) {
        juce::XmlElement xml("PROGRESS");
        xml.setAttribute("fraction", progress.fraction);
        xml.setAttribute("name", progress.name);
        xml.writeTo(directory.getChildFile("progress.xml"));
    })) {}

    removeMissingTypes(plugins, formats);
    pruneManifestToKnown(manifest, plugins);
    roompluginmanifest::saveToFileAtomic(workerManifestPath, manifest);

    plugins.sort(juce::KnownPluginList::sortAlphabetically, true);
    return plugins.createXml()->writeTo(directory.getChildFile("result.xml")) ? 0 : 1;
}

class ScanProcess
{
public:
    ~ScanProcess()
    {
        if (running()) {
            child.kill();
            child.waitForProcessToFinish(100);
        }
        if (directory.isDirectory())
            directory.deleteRecursively();
    }

    bool start(const juce::KnownPluginList& plugins)
    {
        directory = juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("sonoroom-scan-" + juce::Uuid().toString());
        if (directory.createDirectory().failed()
            || !plugins.createXml()->writeTo(directory.getChildFile("input.xml")))
            return false;

        if (scanGuardFile().existsAsFile() && !scanGuardFile().copyFileTo(guard()))
            return false;

        if (manifestFile().existsAsFile())
            manifestFile().copyFileTo(workerManifest());

        const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        started = child.start({ executable.getFullPathName(), workerArgument, directory.getFullPathName() }, 0);
        return started;
    }

    bool running() const { return started && child.isRunning(); }

    Progress progress() const
    {
        if (auto xml = juce::parseXML(directory.getChildFile("progress.xml")))
            return { xml->getDoubleAttribute("fraction", -1.0), xml->getStringAttribute("name") };
        return {};
    }

    std::unique_ptr<juce::XmlElement> result() const
    {
        return juce::parseXML(directory.getChildFile("result.xml"));
    }

    void saveGuard() const
    {
        if (guard().existsAsFile())
            guard().copyFileTo(scanGuardFile());
    }

    void saveManifest() const
    {
        if (workerManifest().existsAsFile()) {
            const auto loaded = roompluginmanifest::loadFromFile(workerManifest().getFullPathName().toStdString());
            roompluginmanifest::saveToFileAtomic(manifestFile().getFullPathName().toStdString(), loaded);
        }
    }

private:
    juce::File guard() const { return directory.getChildFile("scan.txt"); }
    juce::File workerManifest() const { return directory.getChildFile("manifest.tsv"); }

    juce::File directory;
    juce::ChildProcess child;
    bool started = false;
};
}
