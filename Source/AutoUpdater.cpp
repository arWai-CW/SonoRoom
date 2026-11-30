// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "JuceHeader.h"
#include "AutoUpdater.h"
#include "ReleaseUpdate.h"
#include <array>

class DownloadAndInstallThread final : private ThreadWithProgressWindow
{
public:
    explicit DownloadAndInstallThread (const VersionInfo::Asset& update)
        : ThreadWithProgressWindow (TRANS("Downloading SonoRoom"), true, true, 10000),
          asset (update),
          installer (File::getSpecialLocation (File::tempDirectory)
                         .getChildFile ("SonoRoom-update-" + Uuid().toString() + ".exe"))
    {
        launchThread (Thread::Priority::low);
    }

    ~DownloadAndInstallThread() override
    {
        stopThread (10000);
        if (! launched)
            installer.deleteFile();
    }

private:
    void run() override
    {
        setProgress (-1.0);
        result = download();
    }

    Result download()
    {
        int statusCode = 0;
        auto input = VersionInfo::createInputStreamForAsset (asset, statusCode);
        if (! input || statusCode != 200)
            return Result::fail (TRANS("Could not download the SonoRoom installer."));

        constexpr int64 maxSize = 256 * 1024 * 1024;
        const auto size = input->getTotalLength();
        {
            FileOutputStream output (installer);
            std::array<char, 65536> bytes;
            int64 total = 0;
            while (! threadShouldExit())
            {
                const int count = input->read (bytes.data(), (int) bytes.size());
                if (count <= 0)
                    break;
                total += count;
                if (total > maxSize || ! output.write (bytes.data(), (size_t) count))
                    return Result::fail (TRANS("Could not save the SonoRoom installer."));
                if (size > 0)
                    setProgress ((double) total / size);
            }
            output.flush();
            if (output.getStatus().failed())
                return output.getStatus();
        }

        if (threadShouldExit())
            return Result::fail (TRANS("Download cancelled."));
        if (SHA256 (installer).toHexString() != asset.digest)
            return Result::fail (TRANS("The installer did not match the published SHA-256 checksum."));
        return Result::ok();
    }

    void threadComplete (bool cancelled) override
    {
        if (cancelled)
        {
            installer.deleteFile();
            return;
        }
        if (result.wasOk())
        {
            launched = installer.startAsProcess ("/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS");
            if (launched)
            {
                JUCEApplicationBase::quit();
                return;
            }
            result = Result::fail (TRANS("Could not start the SonoRoom installer."));
        }
        installer.deleteFile();
        AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon, TRANS("SonoRoom update failed"),
                                          result.getErrorMessage() + "\n" + VersionInfo::getReleasePage().toString (false));
    }

    VersionInfo::Asset asset;
    File installer;
    Result result = Result::fail (TRANS("Download did not finish."));
    bool launched = false;
};

LatestVersionCheckerAndUpdater::LatestVersionCheckerAndUpdater() : Thread ("VersionChecker") {}

LatestVersionCheckerAndUpdater::~LatestVersionCheckerAndUpdater()
{
    stopThread (10000);
    clearSingletonInstance();
}

void LatestVersionCheckerAndUpdater::checkForNewVersion (bool showAlerts)
{
    if (! isThreadRunning())
    {
        showAlertWindows = showAlerts;
        startThread (Thread::Priority::low);
    }
}

void LatestVersionCheckerAndUpdater::run()
{
    ReleaseUpdate::Failure failure = ReleaseUpdate::Failure::none;
    auto info = VersionInfo::fetchLatestFromUpdateServer (failure);
    if (info == nullptr || ! info->isNewerVersionThanCurrent())
    {
        if (showAlertWindows)
        {
            auto message = TRANS("Your SonoRoom version is up to date.");
            if (info == nullptr)
            {
                if (failure == ReleaseUpdate::Failure::rateLimited)
                    message = TRANS("GitHub is rate limiting update checks. Try again later or open the release page.");
                else if (failure == ReleaseUpdate::Failure::offline)
                    message = TRANS("Could not reach GitHub. Check your internet connection and try again.");
                else
                    message = TRANS("Could not read the latest release information from GitHub.");
                message += "\n" + VersionInfo::getReleasePage().toString (false);
            }

            AlertWindow::showMessageBoxAsync (AlertWindow::InfoIcon, TRANS("SonoRoom Updates"), message);
        }
        return;
    }

    const auto release = *info;
    MessageManager::callAsync ([release] {
        if (auto* updater = getInstanceWithoutCreating())
            updater->askUserAboutNewVersion (release);
    });
}

void LatestVersionCheckerAndUpdater::askUserAboutNewVersion (const VersionInfo& release)
{
    const auto title = TRANS("SonoRoom update available");
    const auto message = TRANS("SonoRoom %s is available.").replace ("%s", release.versionString);

   #if JUCE_WINDOWS
    const auto installedApp = File::getSpecialLocation (File::windowsLocalAppData)
                                  .getChildFile ("Programs").getChildFile ("SonoRoom").getChildFile ("SonoRoom.exe");
    if (File::getSpecialLocation (File::currentExecutableFile) == installedApp && ! release.assets.empty())
    {
        const auto asset = release.assets.front();
        AlertWindow::showOkCancelBox (AlertWindow::InfoIcon, title,
            message + "\n" + TRANS("Download and install it now? SonoRoom will leave any room you are in and close before the update finishes. Reopen it from the Start menu afterward."),
            TRANS("Download and quit to install"), TRANS("Later"), nullptr,
            ModalCallbackFunction::create ([asset] (int accepted) {
                if (accepted != 0)
                    if (auto* updater = getInstanceWithoutCreating())
                        updater->installer = std::make_unique<DownloadAndInstallThread> (asset);
            }));
        return;
    }
   #endif

    const auto page = VersionInfo::getReleasePage (release.versionString);
    AlertWindow::showOkCancelBox (AlertWindow::InfoIcon, title, message,
        TRANS("Open release page"), TRANS("Later"), nullptr,
        ModalCallbackFunction::create ([page] (int accepted) {
            if (accepted != 0)
                page.launchInDefaultBrowser();
        }));
}

JUCE_IMPLEMENT_SINGLETON (LatestVersionCheckerAndUpdater)
