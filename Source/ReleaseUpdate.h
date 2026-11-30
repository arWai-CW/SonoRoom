#pragma once

#include <juce_core/juce_core.h>

namespace ReleaseUpdate
{
    inline constexpr auto api = "https://api.github.com/repos/arWai-CW/SonoRoom/releases/";
    inline constexpr auto page = "https://github.com/arWai-CW/SonoRoom/releases";
    inline constexpr auto tagPath = "/arWai-CW/SonoRoom/releases/tag/";
    inline constexpr auto installerName = "SonoRoom-windows-x64-setup.exe";

    enum class Failure { none, rateLimited, offline, other };

    struct Response
    {
        int status = 0;
        juce::StringPairArray headers;
        juce::String body;
    };

    struct Release
    {
        juce::String version, notes, digest;
    };

    struct Check
    {
        Release release;
        Failure failure = Failure::none;
    };

    inline juce::String versionFromTag (const juce::String& tag)
    {
        if (! tag.startsWithChar ('v'))
            return {};

        const auto version = tag.substring (1);
        const auto parts = juce::StringArray::fromTokens (version, ".", {});
        if (parts.size() != 3)
            return {};

        for (const auto& part : parts)
            if (part.isEmpty() || ! part.containsOnly ("0123456789"))
                return {};

        return version;
    }

    inline juce::String versionFromRedirect (const Response& response)
    {
        if (response.status != 301 && response.status != 302 && response.status != 303
            && response.status != 307 && response.status != 308)
            return {};

        const auto location = response.headers["Location"].trim();
        const auto absolutePrefix = juce::String (page) + "/tag/";
        if (location.startsWithIgnoreCase (absolutePrefix))
            return versionFromTag (location.substring (absolutePrefix.length()));
        if (location.startsWithIgnoreCase (tagPath))
            return versionFromTag (location.substring (juce::String (tagPath).length()));
        return {};
    }

    inline juce::String checkedDigest (const juce::String& hash)
    {
        return hash.length() == 64 && hash.containsOnly ("0123456789abcdefABCDEF") ? hash.toLowerCase() : juce::String();
    }

    inline Release parseApi (const Response& response)
    {
        if (response.status != 200)
            return {};

        const auto release = juce::JSON::parse (response.body);
        const auto* details = release.getDynamicObject();
        if (details == nullptr)
            return {};

        Release result { versionFromTag (details->getProperty ("tag_name").toString()),
                         details->getProperty ("body").toString(), {} };
        const auto assets = details->getProperty ("assets");
        if (const auto* entries = assets.getArray())
            for (const auto& entry : *entries)
                if (const auto* asset = entry.getDynamicObject())
                {
                    const auto digest = asset->getProperty ("digest").toString();
                    if (asset->getProperty ("name").toString() == installerName && digest.startsWith ("sha256:"))
                        result.digest = checkedDigest (digest.substring (7));
                    if (result.digest.isNotEmpty())
                        break;
                }
        return result;
    }

    inline juce::String assetUrl (const juce::String& version, const juce::String& name)
    {
        return juce::String (page) + "/download/v" + version + "/" + name;
    }

    inline bool isRateLimited (const Response& response)
    {
        return response.status == 429
            || (response.status == 403 && (response.headers["X-RateLimit-Remaining"].trim() == "0"
                                           || response.body.containsIgnoreCase ("rate limit")));
    }

    template <typename Fetch>
    Check latest (Fetch fetch, bool needsInstaller)
    {
        const auto primary = fetch (juce::String (api) + "latest", true, 5);
        auto release = parseApi (primary);
        if (release.version.isEmpty())
        {
            const auto fallback = fetch (juce::String (page) + "/latest", false, 0);
            release = { versionFromRedirect (fallback), {}, {} };
            if (release.version.isEmpty())
            {
                return { {}, isRateLimited (primary) || isRateLimited (fallback) ? Failure::rateLimited
                                       : (primary.status == 0 && fallback.status == 0 ? Failure::offline : Failure::other) };
            }
        }

        if (needsInstaller && release.digest.isEmpty())
        {
            const auto checksum = fetch (assetUrl (release.version, juce::String (installerName) + ".sha256"), false, 5);
            if (checksum.status == 200)
                release.digest = checkedDigest (checksum.body.trim());
        }
        return { std::move (release), Failure::none };
    }
}
