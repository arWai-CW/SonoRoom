// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell



#pragma once

namespace ReleaseUpdate { enum class Failure; enum class WindowsUpdateMode; }

//==============================================================================
class VersionInfo
{
public:
    struct Asset
    {
        const String name;
        const String url;
        const String digest;
    };

    static std::unique_ptr<VersionInfo> fetchFromUpdateServer (const String& versionString);
    static std::unique_ptr<VersionInfo> fetchLatestFromUpdateServer (ReleaseUpdate::Failure&);
    static std::unique_ptr<InputStream> createInputStreamForAsset (const Asset& asset, int& statusCode);
    static URL getReleasePage (const String& version = {});
    static ReleaseUpdate::WindowsUpdateMode currentWindowsUpdateMode();

    bool isNewerVersionThanCurrent();

    const String versionString;
    const String releaseNotes;
    const std::vector<Asset> assets;

private:
    VersionInfo() = default;

    static std::unique_ptr<VersionInfo> fromRelease (const String& version, const String& notes,
                                                     const String& digest, const String& assetName);
};
