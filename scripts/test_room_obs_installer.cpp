// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2026 SonoRoom contributors
//
// Unit tests for Source/RoomObsPluginInstaller.h

#include "../Source/RoomObsPluginInstaller.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using namespace roomstream::obs;

namespace
{

int g_failures = 0;

void check (bool condition, const std::string& label)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << label << "\n";
        ++g_failures;
    }
    else
    {
        std::cout << "PASS: " << label << "\n";
    }
}

bool writeText (const fs::path& path, const std::string& content)
{
    std::error_code ec;
    fs::create_directories (path.parent_path(), ec);
    std::ofstream out (path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
        return false;
    out.write (content.data(), static_cast<std::streamsize> (content.size()));
    out.close();
    return out.good();
}

std::string readText (const fs::path& path)
{
    std::ifstream in (path, std::ios::binary);
    if (!in.is_open())
        return {};
    std::string content ((std::istreambuf_iterator<char> (in)),
                         std::istreambuf_iterator<char>());
    return content;
}

struct TempDir
{
    fs::path path;

    TempDir()
    {
        std::error_code ec;
        const auto unique = std::to_string (
            static_cast<long long> (
                std::chrono::steady_clock::now().time_since_epoch().count()))
            + "-" + std::to_string (static_cast<long long> (std::hash<std::string> {}(
                std::to_string (std::chrono::system_clock::now()
                                    .time_since_epoch().count()))));
        path = fs::temp_directory_path (ec) / ("sonoroom-obs-installer-test-" + unique);
        if (!ec)
            fs::create_directories (path, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all (path, ec);
    }
};

} // namespace

int main()
{
    TempDir temp;
    if (temp.path.empty() || !fs::is_directory (temp.path))
    {
        std::cerr << "FAIL: could not create temp directory\n";
        return 1;
    }

    const fs::path payloadDir = temp.path / "bundle" / "obs-plugin";
    const fs::path targetDir = temp.path / "obs" / "plugins" / "sonoroom-obs-source";

    const fs::path payloadBinary = payloadDir / "sonoroom-obs-source.so";
    const fs::path payloadLocaleEn = payloadDir / "data" / "locale" / "en-US.ini";
    const fs::path payloadLocaleZh = payloadDir / "data" / "locale" / "zh-TW.ini";

    // 1. Missing payload.
    {
        const InstallStatus status = inspect (temp.path / "does-not-exist", targetDir);
        check (status.state == InstallState::payloadMissing,
               "inspect() returns payloadMissing when payload does not exist");
    }

    // Create the payload.
    check (writeText (payloadBinary, "binary-v1"), "create payload binary");
    check (writeText (payloadLocaleEn, "name=Sonoroom OBS Source\n"), "create en-US locale");
    check (writeText (payloadLocaleZh, "name=SonoRoom OBS 音源\n"), "create zh-TW locale");

    // 2. Payload exists, target missing.
    {
        const InstallStatus status = inspect (payloadDir, targetDir);
        check (status.state == InstallState::notInstalled,
               "inspect() returns notInstalled when target does not exist");
    }

    // 3. Install copies files correctly.
    {
        const ActionResult result = installPlugin (payloadDir, targetDir);
        check (result.ok, "installPlugin() succeeds on direct copy");

        const fs::path targetBinary = targetDir / "bin" / "64bit" / "sonoroom-obs-source.so";
        const fs::path targetLocaleEn = targetDir / "data" / "locale" / "en-US.ini";
        const fs::path targetLocaleZh = targetDir / "data" / "locale" / "zh-TW.ini";

        check (fs::exists (targetBinary), "installed binary exists at bin/64bit");
        check (readText (targetBinary) == "binary-v1", "installed binary content matches payload");
        check (fs::exists (targetLocaleEn) && readText (targetLocaleEn) == readText (payloadLocaleEn),
               "installed en-US locale matches payload");
        check (fs::exists (targetLocaleZh) && readText (targetLocaleZh) == readText (payloadLocaleZh),
               "installed zh-TW locale matches payload");

        const InstallStatus status = inspect (payloadDir, targetDir);
        check (status.state == InstallState::installed,
               "inspect() returns installed after installPlugin()");
        check (status.payloadPath == payloadDir, "inspect() reports payloadPath");
        check (status.targetPath == targetDir, "inspect() reports targetPath");
    }

    // 4. Payload change triggers updateAvailable and reinstall updates it.
    {
        check (writeText (payloadBinary, "binary-v2-updated"), "modify payload binary");
        check (writeText (payloadLocaleEn, "name=Sonoroom OBS Source v2\n"),
               "modify payload en-US locale");

        const InstallStatus before = inspect (payloadDir, targetDir);
        check (before.state == InstallState::updateAvailable,
               "inspect() returns updateAvailable after payload changes");

        const ActionResult result = installPlugin (payloadDir, targetDir);
        check (result.ok, "re-running installPlugin() succeeds");

        const fs::path targetBinary = targetDir / "bin" / "64bit" / "sonoroom-obs-source.so";
        check (readText (targetBinary) == "binary-v2-updated",
               "reinstall updates the installed binary");

        const InstallStatus after = inspect (payloadDir, targetDir);
        check (after.state == InstallState::installed,
               "inspect() returns installed after update reinstalled");
    }

    // 5. Uninstall removes target cleanly.
    {
        const ActionResult result = uninstallPlugin (targetDir);
        check (result.ok, "uninstallPlugin() succeeds");
        check (!fs::exists (targetDir), "uninstallPlugin() removes the target directory");

        const InstallStatus status = inspect (payloadDir, targetDir);
        check (status.state == InstallState::notInstalled,
               "inspect() returns notInstalled after uninstallPlugin()");

        const ActionResult second = uninstallPlugin (targetDir);
        check (second.ok, "uninstallPlugin() on missing target succeeds");
    }

    // filesMatch basics.
    {
        const fs::path a = temp.path / "cmp-a.txt";
        const fs::path b = temp.path / "cmp-b.txt";
        check (writeText (a, "hello"), "create filesMatch sample a");
        check (writeText (b, "hello"), "create filesMatch sample b");
        check (filesMatch (a, b), "filesMatch() returns true for identical files");
        check (writeText (b, "hello!"), "differing filesMatch sample b");
        check (!filesMatch (a, b), "filesMatch() returns false for differing files");
    }

    if (g_failures == 0)
        std::cout << "ALL TESTS PASSED\n";
    else
        std::cerr << g_failures << " TEST(S) FAILED\n";

    return g_failures == 0 ? 0 : 1;
}
