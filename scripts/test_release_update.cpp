#include "../Source/ReleaseUpdate.h"
#include <iostream>

int main()
{
    using namespace ReleaseUpdate;
    using juce::String;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << label << '\n';
        return condition;
    };

    const String apiUrl = "https://api.github.com/repos/arWai-CW/SonoRoom/releases/latest";
    const String latestUrl = "https://github.com/arWai-CW/SonoRoom/releases/latest";
    const String download = "https://github.com/arWai-CW/SonoRoom/releases/download/v1.2.3/SonoRoom-windows-x64-setup.exe";
    const String digest = String::repeatedString ("ab", 32);

    Response apiSuccess;
    apiSuccess.status = 200;
    apiSuccess.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-windows-x64-setup.exe","digest":"sha256:)"
        + digest.toUpperCase() + "\"}]}";

    int requests = 0;
    bool ok = true;
    auto result = latest ([&] (const String& url, bool useApiHeaders, int redirects) {
        ++requests;
        ok &= check (url == apiUrl && useApiHeaders && redirects > 0, "API request");
        return apiSuccess;
    }, true);
    ok &= check (requests == 1 && result.failure == Failure::none && result.release.version == "1.2.3"
                 && result.release.notes == "notes" && result.release.digest == digest, "API digest needs no extra request");

    Response fallback;
    fallback.status = 302;
    fallback.headers.set ("location", "https://github.com/arWai-CW/SonoRoom/releases/tag/v1.2.3");
    Response checksum;
    checksum.status = 200;
    checksum.body = digest.toUpperCase() + "\n";
    Response primary;
    const auto fetch = [&] (const String& url, bool useApiHeaders, int redirects) {
        ++requests;
        if (url == apiUrl)
            return primary;
        if (url == latestUrl)
        {
            ok &= check (! useApiHeaders && redirects == 0, "read public redirect without following it");
            return fallback;
        }
        ok &= check (url == download + ".sha256" && ! useApiHeaders && redirects > 0, "stable public checksum URL");
        return checksum;
    };

    primary.headers.set ("X-RateLimit-Remaining", "0");
    for (int status : { 403, 429, 500, 0, 200 })
    {
        requests = 0;
        primary.status = status;
        result = latest (fetch, true);
        ok &= check (requests == 3 && result.failure == Failure::none && result.release.version == "1.2.3"
                     && result.release.digest == digest && assetUrl (result.release.version, installerName) == download,
                     "API failure still returns a verified installer candidate");
    }

    checksum.body = "not a checksum";
    result = latest (fetch, true);
    ok &= check (result.release.version == "1.2.3" && result.release.digest.isEmpty(), "invalid checksum permits detection, not installation");
    checksum.status = 404;
    checksum.body = digest;
    result = latest (fetch, true);
    ok &= check (result.release.version == "1.2.3" && result.release.digest.isEmpty(), "missing sidecar permits detection, not installation");

    fallback.headers.set ("Location", "/arWai-CW/SonoRoom/releases/tag/v1.2.3");
    requests = 0;
    result = latest (fetch, false);
    ok &= check (requests == 2 && result.release.version == "1.2.3", "relative redirect and no installer lookup");
    fallback.headers.set ("Location", "https://example.org/arWai-CW/SonoRoom/releases/tag/v1.2.3");
    primary.status = 403;
    ok &= check (latest (fetch, false).failure == Failure::rateLimited, "foreign redirect rejected, rate limit reported");
    primary.headers.clear();
    primary.body = R"({"message":"API rate limit exceeded"})";
    ok &= check (latest (fetch, false).failure == Failure::rateLimited, "rate-limit body recognized");
    primary.body = {};
    ok &= check (latest (fetch, false).failure == Failure::other, "plain forbidden is not a rate limit");
    fallback.status = primary.status = 0;
    ok &= check (latest (fetch, false).failure == Failure::offline, "neither source reachable");

    return ok ? 0 : 1;
}
