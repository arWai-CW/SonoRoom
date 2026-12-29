// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include "RoomPluginScan.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <memory>

namespace roomplugins
{

// Ensures LV2 format rescans its default search paths if a cached plugin
// description is no longer visible to the format manager.
inline void ensureLv2FormatRefreshed(juce::AudioPluginFormatManager& formats,
                                     const juce::PluginDescription& description)
{
#if JUCE_PLUGINHOST_LV2
    for (auto* format : formats.getFormats()) {
        if (auto* lv2 = dynamic_cast<juce::LV2PluginFormat*>(format)) {
            if (lv2->getName() == description.pluginFormatName && !lv2->doesPluginStillExist(description))
                lv2->searchPathsForPlugins(lv2->getDefaultLocationsToSearch(), true, false);
            break;
        }
    }
#else
    juce::ignoreUnused(formats, description);
#endif
}

// Unified plugin-scan state machine shared by RoomInsertHelpers,
// SharedReverbView, and RoomPeerReceiveView.
class ScanController
{
public:
    enum class StepState
    {
        idle,
        running,
        succeeded,
        failed
    };

    bool isScanning() const noexcept { return scanning; }

    bool start(juce::KnownPluginList& known, juce::AudioPluginFormatManager& formats)
    {
        if (scanning)
            return true;

        dataDirectory().createDirectory();
#if JUCE_WINDOWS || JUCE_MAC || JUCE_LINUX
        if (juce::JUCEApplicationBase::isStandaloneApp()) {
            scanProcess = std::make_unique<ScanProcess>();
            if (!scanProcess->start(known)) {
                scanProcess.reset();
                return false;
            }
        } else
#endif
        {
            localManifest = roompluginmanifest::loadFromFile(manifestFile().getFullPathName().toStdString());
            localScan = std::make_unique<Scan>(known, formats, scanGuardFile(), &localManifest);
        }
        scanning = true;
        return true;
    }

    StepState step(juce::KnownPluginList& known,
                   juce::AudioPluginFormatManager& formats,
                   const std::function<void(const Progress&)>& onProgress)
    {
        if (!scanning)
            return StepState::idle;

        if (scanProcess) {
            if (scanProcess->running()) {
                if (onProgress)
                    onProgress(scanProcess->progress());
                return StepState::running;
            }
            auto xml = scanProcess->result();
            scanProcess->saveGuard();
            const bool ok = xml && xml->hasTagName("KNOWNPLUGINS");
            if (ok)
                scanProcess->saveManifest();
            stop();
            if (!ok)
                return StepState::failed;
            known.recreateFromXml(*xml);
            return StepState::succeeded;
        }

        if (localScan) {
            if (localScan->step([&](const Progress& progress) {
                    if (onProgress)
                        onProgress(progress);
                })) {
                return StepState::running;
            }
            removeMissingTypes(known, formats);
            pruneManifestToKnown(localManifest, known);
            roompluginmanifest::saveToFileAtomic(manifestFile().getFullPathName().toStdString(), localManifest);
            stop();
            return StepState::succeeded;
        }

        stop();
        return StepState::idle;
    }

    void stop()
    {
        scanProcess.reset();
        localScan.reset();
        scanning = false;
    }

private:
    std::unique_ptr<ScanProcess> scanProcess;
    std::unique_ptr<Scan> localScan;
    roompluginmanifest::Manifest localManifest;
    bool scanning = false;
};

} // namespace roomplugins
