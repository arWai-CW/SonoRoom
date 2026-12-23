// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell


#include "JuceHeader.h"
#include "VersionInfo.h"
#include "ReleaseUpdate.h"

namespace
{
   #if JUCE_WINDOWS
    bool canWriteToDirectory (const File& dir)
    {
        if (! dir.isDirectory())
            return false;

        const auto probe = dir.getChildFile (".sonoroom-update-probe-" + Uuid().toString());
        if (! probe.create().wasOk())
            return false;

        probe.deleteFile();
        return true;
    }

    ReleaseUpdate::WindowsUpdateMode currentWindowsUpdateMode()
    {
        const auto isStandalone = JUCEApplicationBase::isStandaloneApp();
        const auto currentExe = File::getSpecialLocation (File::currentExecutableFile);
        const auto installedApp = File::getSpecialLocation (File::windowsLocalAppData)
                                      .getChildFile ("Programs").getChildFile ("SonoRoom").getChildFile ("SonoRoom.exe");
        const auto matchesInstalled = (currentExe == installedApp);
        const auto executableExists = currentExe.existsAsFile();
        const auto targetDirWritable = (isStandalone && executableExists && ! matchesInstalled)
                                           ? canWriteToDirectory (currentExe.getParentDirectory())
                                           : false;

        return ReleaseUpdate::windowsUpdateMode (isStandalone, matchesInstalled, targetDirWritable, executableExists);
    }

    struct PlatformUpdateTarget
    {
        const char* assetName = ReleaseUpdate::windowsInstallerName;
        bool needsInstaller = false;
    };

    PlatformUpdateTarget currentPlatformUpdateTarget()
    {
        const auto mode = currentWindowsUpdateMode();
        if (mode == ReleaseUpdate::WindowsUpdateMode::installer)
            return { ReleaseUpdate::windowsInstallerName, true };
        if (mode == ReleaseUpdate::WindowsUpdateMode::portableZip)
            return { ReleaseUpdate::windowsPortableName, true };
        return { ReleaseUpdate::windowsInstallerName, false };
    }
   #elif JUCE_MAC
    struct PlatformUpdateTarget
    {
        const char* assetName = ReleaseUpdate::macInstallerName;
        bool needsInstaller = true;
    };

    PlatformUpdateTarget currentPlatformUpdateTarget() { return {}; }
   #else
    struct PlatformUpdateTarget
    {
        const char* assetName = ReleaseUpdate::windowsInstallerName;
        bool needsInstaller = false;
    };

    PlatformUpdateTarget currentPlatformUpdateTarget() { return {}; }
   #endif

    ReleaseUpdate::Response requestRelease (const String& url, bool api, int redirects)
    {
        ReleaseUpdate::Response response;
        auto stream = URL (url).createInputStream (URL::InputStreamOptions (URL::ParameterHandling::inAddress)
            .withExtraHeaders (api ? "User-Agent: SonoRoom\r\nAccept: application/vnd.github+json\r\n"
                                   : "User-Agent: SonoRoom\r\n")
            .withConnectionTimeoutMs (5000)
            .withNumRedirectsToFollow (redirects)
            .withStatusCode (&response.status)
            .withResponseHeaders (&response.headers));

        if (stream != nullptr)
        {
            if (api && response.status == 200)
                response.body = stream->readEntireStreamAsString();
            else if (response.status == 403 || (response.status == 200 && redirects > 0))
            {
                MemoryBlock bytes;
                const auto limit = response.status == 403 ? 1024 : 129;
                const auto size = stream->readIntoMemoryBlock (bytes, limit);
                if (size > 0 && (response.status == 403 || size < (size_t) limit))
                    response.body = String::fromUTF8 (static_cast<const char*> (bytes.getData()), (int) size);
            }
        }

        return response;
    }
}

std::unique_ptr<VersionInfo> VersionInfo::fetchFromUpdateServer (const String& versionString)
{
    const auto target = currentPlatformUpdateTarget();
    const auto release = ReleaseUpdate::parseApi (requestRelease (String (ReleaseUpdate::api) + "tags/v" + versionString, true, 5),
                                                  target.assetName);
    return fromRelease (release.version, release.notes, release.digest,
                        target.needsInstaller ? String (target.assetName) : String());
}

std::unique_ptr<VersionInfo> VersionInfo::fetchLatestFromUpdateServer (ReleaseUpdate::Failure& failure)
{
    const auto target = currentPlatformUpdateTarget();
    const auto result = ReleaseUpdate::latest (requestRelease, target.needsInstaller, target.assetName);
    failure = result.failure;
    return fromRelease (result.release.version, result.release.notes, result.release.digest,
                        target.needsInstaller ? String (target.assetName) : String());
}

std::unique_ptr<InputStream> VersionInfo::createInputStreamForAsset (const Asset& asset, int& statusCode)
{
    URL downloadUrl (asset.url);
    return downloadUrl.createInputStream (URL::InputStreamOptions (URL::ParameterHandling::inAddress)
                                              .withConnectionTimeoutMs (5000)
                                              .withStatusCode (&statusCode));
}

URL VersionInfo::getReleasePage (const String& version)
{
    return URL (String (ReleaseUpdate::page)
                + (version.isEmpty() ? String() : "/tag/v" + version));
}

bool VersionInfo::isNewerVersionThanCurrent()
{
    jassert (versionString.isNotEmpty());

    auto currentTokens = StringArray::fromTokens (ProjectInfo::versionString, ".", {});
    auto thisTokens    = StringArray::fromTokens (versionString, ".", {});

    jassert (thisTokens.size() >= 2 && thisTokens.size() >= 2);

    if (currentTokens[0].getIntValue() == thisTokens[0].getIntValue())
    {
        // check for 'b' in second token
        if (thisTokens[1].contains("b")) {            
            return currentTokens[1].compareIgnoreCase(thisTokens[1]); 
        }
        else {
            if (currentTokens[1].getIntValue() == thisTokens[1].getIntValue()) {
                if (currentTokens.size() > 2 && thisTokens.size() > 2) {
                    return currentTokens[2].getIntValue() < thisTokens[2].getIntValue();
                } else if (thisTokens.size() > 2) {
                    return true;
                } else {
                    return false;
                }
            }
            
            return currentTokens[1].getIntValue() < thisTokens[1].getIntValue();
        }
    }

    return currentTokens[0].getIntValue() < thisTokens[0].getIntValue();
}

std::unique_ptr<VersionInfo> VersionInfo::fromRelease (const String& version, const String& notes,
                                                        const String& digest, const String& assetName)
{
    if (version.isEmpty())
        return nullptr;

    std::vector<Asset> assets;
    if (assetName.isNotEmpty() && digest.isNotEmpty())
        assets.push_back ({ assetName, ReleaseUpdate::assetUrl (version, assetName), digest });
    return std::unique_ptr<VersionInfo> (new VersionInfo ({ version, notes, std::move (assets) }));
}
