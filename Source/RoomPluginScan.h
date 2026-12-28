#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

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
    Scan(juce::KnownPluginList& list, juce::AudioPluginFormatManager& manager, juce::File guardFile)
        : plugins(list), formats(manager), guard(std::move(guardFile))
    {
        juce::PluginDirectoryScanner::applyBlacklistingsFromDeadMansPedal(plugins, guard);
    }

    template <typename Publish>
    bool step(Publish publish)
    {
        if (formatIndex >= formats.getNumFormats())
            return false;

        if (!scanner) {
            auto& format = *formats.getFormat(formatIndex);
            publish(Progress { formatIndex == 0 ? -1.0 : fraction(0), {} });
            scanner = std::make_unique<juce::PluginDirectoryScanner>(
                plugins, format, format.getDefaultLocationsToSearch(), true, guard);
        }

        auto name = scanner->getNextPluginFileThatWillBeScanned();
        if (juce::File::isAbsolutePath(name))
            name = juce::File(name).getFileName();
        if (name.isNotEmpty())
            publish(Progress { fraction(scanner->getProgress()), name });

        juce::String scannedName;
        if (!scanner->scanNextFile(true, scannedName)) {
            scanner.reset();
            ++formatIndex;
        }
        return formatIndex < formats.getNumFormats();
    }

private:
    double fraction(double currentFormat) const
    {
        return (formatIndex + currentFormat) / formats.getNumFormats();
    }

    juce::KnownPluginList& plugins;
    juce::AudioPluginFormatManager& formats;
    juce::File guard;
    std::unique_ptr<juce::PluginDirectoryScanner> scanner;
    int formatIndex = 0;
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
    Scan scan(plugins, formats, directory.getChildFile("scan.txt"));
    while (scan.step([&](const Progress& progress) {
        juce::XmlElement xml("PROGRESS");
        xml.setAttribute("fraction", progress.fraction);
        xml.setAttribute("name", progress.name);
        xml.writeTo(directory.getChildFile("progress.xml"));
    })) {}

    removeMissingTypes(plugins, formats);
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

private:
    juce::File guard() const { return directory.getChildFile("scan.txt"); }

    juce::File directory;
    juce::ChildProcess child;
    bool started = false;
};
}
