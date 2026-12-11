// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell


#include "JuceHeader.h"
#include "VersionInfo.h"
#include "ReleaseUpdate.h"

namespace
{
   #if JUCE_WINDOWS
    constexpr const char* platformInstallerName = ReleaseUpdate::windowsInstallerName;
    constexpr bool platformNeedsInstaller = true;
   #elif JUCE_MAC
    constexpr const char* platformInstallerName = ReleaseUpdate::macInstallerName;
    constexpr bool platformNeedsInstaller = true;
   #else
    constexpr const char* platformInstallerName = ReleaseUpdate::windowsInstallerName;
    constexpr bool platformNeedsInstaller = false;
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
    const auto release = ReleaseUpdate::parseApi (requestRelease (String (ReleaseUpdate::api) + "tags/v" + versionString, true, 5),
                                                  platformInstallerName);
    return fromRelease (release.version, release.notes, release.digest);
}

std::unique_ptr<VersionInfo> VersionInfo::fetchLatestFromUpdateServer (ReleaseUpdate::Failure& failure)
{
    const auto result = ReleaseUpdate::latest (requestRelease, platformNeedsInstaller, platformInstallerName);
    failure = result.failure;
    return fromRelease (result.release.version, result.release.notes, result.release.digest);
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

std::unique_ptr<VersionInfo> VersionInfo::fromRelease (const String& version, const String& notes, const String& digest)
{
    if (version.isEmpty())
        return nullptr;

    std::vector<Asset> assets;
    if (platformNeedsInstaller && digest.isNotEmpty())
        assets.push_back ({ platformInstallerName, ReleaseUpdate::assetUrl (version, platformInstallerName), digest });
    return std::unique_ptr<VersionInfo> (new VersionInfo ({ version, notes, std::move (assets) }));
}
