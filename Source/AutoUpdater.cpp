// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "JuceHeader.h"
#include "AutoUpdater.h"
#include "ReleaseUpdate.h"
#include <array>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <cwchar>
 #include <vector>
#endif

#if JUCE_MAC
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>
extern char** environ;
#endif

#if JUCE_WINDOWS
namespace WinPortableInPlaceUpdate
{
    inline bool extractZip (const File& zipFile, const File& extractDir)
    {
        ZipFile zip (zipFile);
        const int numEntries = zip.getNumEntries();
        if (numEntries <= 0)
            return false;

        for (int i = 0; i < numEntries; ++i)
        {
            const auto* entry = zip.getEntry (i);
            if (entry == nullptr || ! ReleaseUpdate::isSafeRelativeZipEntryPath (entry->filename))
                return false;
        }

        return zip.uncompressTo (extractDir, true).wasOk();
    }

    inline bool verifyExecutable (const File& exeFile)
    {
        if (! exeFile.existsAsFile() || exeFile.getSize() < 1024)
            return false;

        FileInputStream input (exeFile);
        if (! input.openedOk())
            return false;

        char magic[2] = {};
        return input.read (magic, 2) == 2 && magic[0] == 'M' && magic[1] == 'Z';
    }

    inline bool writeHelperScript (const File& file)
    {
        file.deleteFile();
        FileOutputStream output (file);
        if (! output.openedOk())
            return false;
        const char* script = ReleaseUpdate::windowsPortableUpdateHelperScript();
        if (! output.write (script, strlen (script)))
            return false;
        output.flush();
        return output.getStatus().wasOk();
    }

    inline String quoteWindowsArg (const String& arg)
    {
        String out;
        out << '"';
        int backslashes = 0;
        for (auto ptr = arg.getCharPointer(); ! ptr.isEmpty(); ++ptr)
        {
            const auto ch = *ptr;
            if (ch == '\\')
            {
                ++backslashes;
            }
            else if (ch == '"')
            {
                for (int i = 0; i < backslashes * 2 + 1; ++i)
                    out << '\\';
                out << '"';
                backslashes = 0;
            }
            else
            {
                for (int i = 0; i < backslashes; ++i)
                    out << '\\';
                out << ch;
                backslashes = 0;
            }
        }
        for (int i = 0; i < backslashes * 2; ++i)
            out << '\\';
        out << '"';
        return out;
    }

    inline String getPowerShellExecutable()
    {
        wchar_t sysDir[MAX_PATH] = {};
        const auto len = GetSystemDirectoryW (sysDir, MAX_PATH);
        if (len > 0 && len < MAX_PATH)
        {
            const File candidate (String (sysDir) + "\\WindowsPowerShell\\v1.0\\powershell.exe");
            if (candidate.existsAsFile())
                return candidate.getFullPathName();
        }
        return "powershell.exe";
    }

    inline bool launchHelperDetached (const File& script, DWORD appPid, const File& targetExe,
                                      const File& extractDir, const File& stageDir)
    {
        String cmdLine;
        cmdLine << quoteWindowsArg (getPowerShellExecutable())
                << " -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass"
                << " -File " << quoteWindowsArg (script.getFullPathName())
                << " -OldPid " << String ((uint64) appPid)
                << " -TargetExe " << quoteWindowsArg (targetExe.getFullPathName())
                << " -ExtractDir " << quoteWindowsArg (extractDir.getFullPathName())
                << " -StageDir " << quoteWindowsArg (stageDir.getFullPathName());

        const auto wide = cmdLine.toWideCharPointer();
        std::vector<wchar_t> mutableCmd (wide, wide + wcslen (wide) + 1);

        STARTUPINFOW si {};
        si.cb = sizeof (si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi {};
        const DWORD flags = CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
        if (! CreateProcessW (nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                              flags, nullptr, nullptr, &si, &pi))
            return false;

        CloseHandle (pi.hThread);
        CloseHandle (pi.hProcess);
        return true;
    }
}
#endif

#if JUCE_MAC
namespace MacInPlaceUpdate
{
    inline int runProcessAndWait (const char* executable, const char* const argv[])
    {
        pid_t pid = -1;
        if (posix_spawn (&pid, executable, nullptr, nullptr, const_cast<char* const*> (argv), environ) != 0)
            return -1;

        int status = 0;
        while (waitpid (pid, &status, 0) < 0)
        {
            if (errno != EINTR)
                return -1;
        }
        return WIFEXITED (status) ? WEXITSTATUS (status) : -1;
    }

    inline File currentAppBundle()
    {
        return File::getSpecialLocation (File::currentExecutableFile)
                   .getParentDirectory().getParentDirectory().getParentDirectory();
    }

    inline bool extractZip (const File& zip, const File& extractDir)
    {
        ZipFile archive (zip);
        const int numEntries = archive.getNumEntries();
        if (numEntries <= 0)
            return false;
        for (int i = 0; i < numEntries; ++i)
        {
            const auto* entry = archive.getEntry (i);
            if (entry == nullptr || ! ReleaseUpdate::isSafeRelativeZipEntryPath (entry->filename))
                return false;
        }

        const char* argv[] = { "/usr/bin/ditto", "-x", "-k",
                               zip.getFullPathName().toRawUTF8(),
                               extractDir.getFullPathName().toRawUTF8(), nullptr };
        return runProcessAndWait (argv[0], argv) == 0;
    }

    inline bool verifySignature (const File& appBundle)
    {
        const char* argv[] = { "/usr/bin/codesign", "--verify", "--deep", "--strict",
                               appBundle.getFullPathName().toRawUTF8(), nullptr };
        return runProcessAndWait (argv[0], argv) == 0;
    }

    inline bool writeHelperScript (const File& file)
    {
        file.deleteFile();
        FileOutputStream output (file);
        if (! output.openedOk())
            return false;
        // Raw ASCII/UTF-8 bytes — never writeText(), whose second parameter is
        // asUTF16 and would produce a script /bin/sh cannot execute.
        const char* script = ReleaseUpdate::macUpdateHelperScript();
        if (! output.write (script, strlen (script)))
            return false;
        output.flush();
        return output.getStatus().wasOk();
    }

    // Detached launch: the child enters its own session so it survives the
    // quitting app and is never reaped or waited on by the parent.
    inline bool launchHelperDetached (const File& script, pid_t appPid, const File& oldApp,
                                      const File& newApp, const File& stageDir)
    {
        auto pidString = String (appPid);
        const char* argv[] = { "/bin/sh",
                               script.getFullPathName().toRawUTF8(),
                               pidString.toRawUTF8(),
                               oldApp.getFullPathName().toRawUTF8(),
                               newApp.getFullPathName().toRawUTF8(),
                               stageDir.getFullPathName().toRawUTF8(), nullptr };

        posix_spawnattr_t attr;
        if (posix_spawnattr_init (&attr) != 0)
            return false;

       #ifdef POSIX_SPAWN_SETSID
        posix_spawnattr_setflags (&attr, POSIX_SPAWN_SETSID);
       #endif

        pid_t pid = -1;
        const auto error = posix_spawn (&pid, "/bin/sh", nullptr, &attr,
                                        const_cast<char* const*> (argv), environ);
        posix_spawnattr_destroy (&attr);

        if (error != 0)
            return false;

        if (pid > 0)
        {
            int status = 0;
            waitpid (pid, &status, WNOHANG); // covers the instant-exit case; harmless otherwise
        }
        return true;
    }
}
#endif

class DownloadAndInstallThread final : private ThreadWithProgressWindow
{
public:
    explicit DownloadAndInstallThread (const VersionInfo::Asset& update)
        : ThreadWithProgressWindow (TRANS("Downloading SonoRoom"), true, true, 10000),
          asset (update)
    {
       #if JUCE_WINDOWS
        isPortableZip = (asset.name == ReleaseUpdate::windowsPortableName);
        if (isPortableZip)
        {
            stageDir = File::getSpecialLocation (File::tempDirectory)
                           .getChildFile ("SonoRoom-update-" + Uuid().toString());
            installer = stageDir.getChildFile (ReleaseUpdate::windowsPortableName);
            stageDir.createDirectory();
        }
        else
        {
            installer = File::getSpecialLocation (File::tempDirectory)
                            .getChildFile ("SonoRoom-update-" + Uuid().toString() + ".exe");
        }
       #elif JUCE_MAC
        stageDir = File::getSpecialLocation (File::tempDirectory)
                       .getChildFile ("SonoRoom-update-" + Uuid().toString());
        installer = stageDir.getChildFile (ReleaseUpdate::macInstallerName);
        stageDir.createDirectory();
       #endif
        launchThread (Thread::Priority::low);
    }

    ~DownloadAndInstallThread() override
    {
        stopThread (10000);
        if (! launched)
        {
            installer.deleteFile();
           #if JUCE_MAC || JUCE_WINDOWS
            if (stageDir.exists())
            {
                stageDir.setReadOnly (false, true);
                stageDir.deleteRecursively();
            }
           #endif
        }
    }

private:
    void run() override
    {
        setProgress (-1.0);
        result = download();

       #if JUCE_WINDOWS
        if (isPortableZip)
        {
            if (result.wasOk() && ! threadShouldExit())
                result = extractAndVerify();
            if (result.wasOk() && ! threadShouldExit())
                result = writeHelper();
        }
       #elif JUCE_MAC
        if (result.wasOk() && ! threadShouldExit())
            result = extractAndVerify();
        if (result.wasOk() && ! threadShouldExit())
            result = writeHelper();
       #endif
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

   #if JUCE_WINDOWS
    Result extractAndVerify()
    {
        extractDir = stageDir.getChildFile ("extracted");
        if (! extractDir.createDirectory())
            return Result::fail (TRANS("Could not prepare the update files."));

        if (! WinPortableInPlaceUpdate::extractZip (installer, extractDir))
            return Result::fail (TRANS("Could not unpack the downloaded update."));

        const auto newExe = extractDir.getChildFile ("SonoRoom.exe");
        if (! WinPortableInPlaceUpdate::verifyExecutable (newExe))
            return Result::fail (TRANS("The downloaded update did not contain a valid SonoRoom.exe."));

        return Result::ok();
    }

    Result writeHelper()
    {
        helperScriptFile = stageDir.getChildFile ("sonoroom-update-helper.ps1");
        if (! WinPortableInPlaceUpdate::writeHelperScript (helperScriptFile))
            return Result::fail (TRANS("Could not prepare the update helper."));
        return Result::ok();
    }
   #elif JUCE_MAC
    Result extractAndVerify()
    {
        extractDir = stageDir.getChildFile ("extracted");
        if (! extractDir.createDirectory())
            return Result::fail (TRANS("Could not prepare the update files."));

        if (! MacInPlaceUpdate::extractZip (installer, extractDir))
            return Result::fail (TRANS("Could not unpack the downloaded update."));

        newApp = extractDir.getChildFile ("SonoRoom.app");
        if (! newApp.isDirectory())
            return Result::fail (TRANS("The downloaded update did not contain SonoRoom.app."));

        if (! MacInPlaceUpdate::verifySignature (newApp))
            return Result::fail (TRANS("The downloaded update failed its code signature check."));

        return Result::ok();
    }

    Result writeHelper()
    {
        helperScriptFile = stageDir.getChildFile ("sonoroom-update-helper.sh");
        if (! MacInPlaceUpdate::writeHelperScript (helperScriptFile))
            return Result::fail (TRANS("Could not prepare the update helper."));
        return Result::ok();
    }
   #endif

    void threadComplete (bool cancelled) override
    {
        // Schedule the reset of the owning unique_ptr after this thread has
        // fully finished running: deleting it right here (or blocking in its
        // destructor's stopThread) would destroy an object whose method is
        // still executing. Once quit() has been called these messages are
        // simply discarded as the process exits.
        auto resetInstaller = [] {
            juce::Timer::callAfterDelay (1000, [] {
                if (auto* updater = LatestVersionCheckerAndUpdater::getInstanceWithoutCreating())
                    updater->releaseDownloadThread();
            });
        };

        if (cancelled)
        {
            installer.deleteFile();
            resetInstaller();
            return;
        }
        if (result.wasOk())
        {
           #if JUCE_WINDOWS
            if (isPortableZip)
            {
                const auto currentExe = File::getSpecialLocation (File::currentExecutableFile);
                launched = WinPortableInPlaceUpdate::launchHelperDetached (helperScriptFile, GetCurrentProcessId(),
                                                                           currentExe, extractDir, stageDir);
            }
            else
            {
                launched = installer.startAsProcess ("/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS");
            }
           #elif JUCE_MAC
            const auto oldApp = File::getSpecialLocation (File::currentExecutableFile)
                                    .getParentDirectory().getParentDirectory().getParentDirectory();
            launched = MacInPlaceUpdate::launchHelperDetached (helperScriptFile, (pid_t) getpid(),
                                                               oldApp, newApp, stageDir);
           #endif
            if (launched)
            {
                resetInstaller();
                JUCEApplicationBase::quit();
                return;
            }
            result = Result::fail (TRANS("Could not start the SonoRoom installer."));
        }
        installer.deleteFile();
        resetInstaller();
        AlertWindow::showMessageBoxAsync (AlertWindow::WarningIcon, TRANS("SonoRoom update failed"),
                                          result.getErrorMessage() + "\n" + VersionInfo::getReleasePage().toString (false));
    }

    VersionInfo::Asset asset;
    File installer;
   #if JUCE_WINDOWS
    bool isPortableZip = false;
    File stageDir, extractDir, helperScriptFile;
   #elif JUCE_MAC
    File stageDir, extractDir, newApp, helperScriptFile;
   #endif
    Result result = Result::fail (TRANS("Download did not finish."));
    bool launched = false;
};

LatestVersionCheckerAndUpdater::LatestVersionCheckerAndUpdater() : Thread ("VersionChecker") {}

LatestVersionCheckerAndUpdater::~LatestVersionCheckerAndUpdater()
{
    stopThread (10000);
    clearSingletonInstance();
}

void LatestVersionCheckerAndUpdater::releaseDownloadThread()
{
    installer.reset();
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
    const auto isStandalone = JUCEApplicationBase::isStandaloneApp();

   #if JUCE_WINDOWS
    if (isStandalone && ! release.assets.empty())
    {
        const auto asset = release.assets.front();
        const auto currentExe = File::getSpecialLocation (File::currentExecutableFile);
        const auto installedApp = File::getSpecialLocation (File::windowsLocalAppData)
                                      .getChildFile ("Programs").getChildFile ("SonoRoom").getChildFile ("SonoRoom.exe");
        const auto mode = ReleaseUpdate::windowsUpdateMode (
            true,
            currentExe == installedApp,
            currentExe.existsAsFile(),
            currentExe.getParentDirectory().hasWriteAccess());
        const bool eligibleInstaller = (mode == ReleaseUpdate::WindowsUpdateMode::installer
                                        && asset.name == ReleaseUpdate::windowsInstallerName);
        const bool eligiblePortable = (mode == ReleaseUpdate::WindowsUpdateMode::portableZip
                                       && asset.name == ReleaseUpdate::windowsPortableName);

        if (eligibleInstaller || eligiblePortable)
        {
            AlertWindow::showOkCancelBox (AlertWindow::InfoIcon, title,
                message + "\n" + TRANS("Download and install it now? SonoRoom will leave any room you are in and close before the update finishes. It will reopen automatically when the update completes."),
                TRANS("Download and quit to install"), TRANS("Later"), nullptr,
                ModalCallbackFunction::create ([asset] (int accepted) {
                    if (accepted != 0)
                        if (auto* updater = getInstanceWithoutCreating())
                            if (updater->installer == nullptr)
                                updater->installer = std::make_unique<DownloadAndInstallThread> (asset);
                }));
            return;
        }
    }
   #endif

   #if JUCE_MAC
    if (! release.assets.empty())
    {
        const auto appBundle = MacInPlaceUpdate::currentAppBundle();
        const auto eligibility = ReleaseUpdate::macInPlaceUpdateEligibility (
            isStandalone,
            true,
            appBundle.isDirectory(),
            ReleaseUpdate::hasAppBundleExtension (appBundle.getFileName()),
            appBundle.getFullPathName(),
            appBundle.getParentDirectory().hasWriteAccess(),
            appBundle.hasWriteAccess());

        if (eligibility == ReleaseUpdate::MacUpdateEligibility::eligible)
        {
            const auto asset = release.assets.front();
            AlertWindow::showOkCancelBox (AlertWindow::InfoIcon, title,
                message + "\n" + TRANS("Download and install it now? SonoRoom will leave any room you are in, close, update itself, and reopen automatically."),
                TRANS("Download and install"), TRANS("Later"), nullptr,
                ModalCallbackFunction::create ([asset] (int accepted) {
                    if (accepted != 0)
                        if (auto* updater = getInstanceWithoutCreating())
                            if (updater->installer == nullptr)
                                updater->installer = std::make_unique<DownloadAndInstallThread> (asset);
                }));
            return;
        }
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
