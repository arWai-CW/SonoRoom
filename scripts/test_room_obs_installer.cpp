// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2026 SonoRoom contributors
//
// Unit tests for Source/RoomObsPluginInstaller.h

#include "../Source/RoomObsPluginInstaller.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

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

bool isPureBase64 (const std::string& s)
{
    if (s.size() % 4 != 0)
        return false;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const char ch = s[i];
        const bool isAlphaNum = (ch >= 'A' && ch <= 'Z')
            || (ch >= 'a' && ch <= 'z')
            || (ch >= '0' && ch <= '9')
            || ch == '+' || ch == '/';
        if (isAlphaNum)
            continue;
        if (ch == '=' && i + 2 >= s.size())
            continue;
        return false;
    }
    return true;
}

bool decodeUtf16LeBase64 (const std::string& encoded, std::u16string& out)
{
    out.clear();
    if (!isPureBase64 (encoded))
        return false;

    auto decodeChar = [] (char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
        if (c >= '0' && c <= '9') return 52 + (c - '0');
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    std::vector<std::uint8_t> bytes;
    bytes.reserve ((encoded.size() / 4) * 3);
    for (std::size_t i = 0; i < encoded.size(); i += 4)
    {
        const int v0 = decodeChar (encoded[i]);
        const int v1 = decodeChar (encoded[i + 1]);
        const bool pad2 = (encoded[i + 2] == '=');
        const bool pad3 = (encoded[i + 3] == '=');
        const int v2 = pad2 ? 0 : decodeChar (encoded[i + 2]);
        const int v3 = pad3 ? 0 : decodeChar (encoded[i + 3]);
        if (v0 < 0 || v1 < 0 || (!pad2 && v2 < 0) || (!pad3 && v3 < 0))
            return false;

        bytes.push_back (static_cast<std::uint8_t> ((v0 << 2) | (v1 >> 4)));
        if (!pad2)
            bytes.push_back (static_cast<std::uint8_t> (((v1 & 0x0F) << 4) | (v2 >> 2)));
        if (!pad3)
            bytes.push_back (static_cast<std::uint8_t> (((v2 & 0x03) << 6) | v3));
    }

    if (bytes.size() % 2 != 0)
        return false;

    out.reserve (bytes.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); i += 2)
    {
        const char16_t cu = static_cast<char16_t> (
            static_cast<std::uint16_t> (bytes[i])
            | (static_cast<std::uint16_t> (bytes[i + 1]) << 8));
        out.push_back (cu);
    }
    return true;
}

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

    // 6. PowerShell UTF-16LE Base64 path encoding handles quotes, spaces, and metacharacters.
    {
        struct PathCase
        {
            const char* name;
            std::u16string pathText;
        };

        const std::vector<PathCase> cases = {
            { "ASCII apostrophe", u"C:\\Users\\O'Brien\\obs-plugin" },
            { "Unicode U+2018 left single quote", u"C:\\Users\\test\u2018;calc\\obs" },
            { "Unicode U+2019 right single quote", u"C:\\Users\\test\u2019;calc\\obs" },
            { "Unicode U+201A single low-9 quote", u"C:\\Users\\test\u201a;calc\\obs" },
            { "Unicode U+201B single high-reversed-9 quote", u"C:\\Users\\test\u201b;calc\\obs" },
            { "Spaces and double quotes", u"C:\\Program Files\\My \"OBS\" Dir\\plugin" },
            { "PowerShell metacharacters", u"C:\\tmp\\$(whoami);`id`|[a]\\" },
            { "Non-ASCII CJK characters", u"C:\\Users\\音源\\obs-studio\\plugins" }
        };

        for (const auto& tc : cases)
        {
            const fs::path p (tc.pathText);
            const std::string encoded = detail::encodePathUtf16LeBase64 (p);
            check (isPureBase64 (encoded),
                   std::string ("encodePathUtf16LeBase64() produces pure Base64 for ") + tc.name);

            std::u16string decoded;
            check (decodeUtf16LeBase64 (encoded, decoded) && decoded == p.u16string(),
                   std::string ("encodePathUtf16LeBase64() round-trips UTF-16LE for ") + tc.name);
        }
    }

    // 7. Elevated PowerShell scripts bind decoded paths and encode cleanly with -EncodedCommand.
    {
        const fs::path trickyTarget =
            fs::path (u"C:\\Users\\O'Brien \u2018$(calc)\u2019 \"OBS\"") / "sonoroom-obs-source";
        const fs::path trickyPayload =
            fs::path (u"C:\\Users\\test\u201a\u201b") / "obs-plugin";

        // Uninstall script.
        const std::string uninstallScript = detail::buildElevatedUninstallScript (trickyTarget);
        check (uninstallScript.find ("$target = [System.Text.Encoding]::Unicode.GetString([System.Convert]::FromBase64String('")
                   != std::string::npos,
               "buildElevatedUninstallScript() decodes $target from Base64");
        check (uninstallScript.find ("Test-Path -LiteralPath $target") != std::string::npos
                   && uninstallScript.find ("Remove-Item -LiteralPath $target -Recurse -Force") != std::string::npos,
               "buildElevatedUninstallScript() uses -LiteralPath with bound $target variable");
        check (uninstallScript.find ("$(calc)") == std::string::npos
                   && uninstallScript.find ("O'Brien") == std::string::npos,
               "buildElevatedUninstallScript() never interpolates raw path text");

        // Flat install script (with data directory).
        detail::PayloadLayout flatLayout;
        flatLayout.valid = true;
        flatLayout.bundle = false;
        flatLayout.payloadPath = trickyPayload;
        flatLayout.binarySource = trickyPayload / "sonoroom-obs-source.dll";
        flatLayout.dataSource = trickyPayload / "data";

        const std::string flatScript = detail::buildElevatedInstallScript (flatLayout, trickyTarget);
        check (flatScript.find ("$targetBinDir = ") != std::string::npos
                   && flatScript.find ("$binarySource = ") != std::string::npos
                   && flatScript.find ("$targetBinary = ") != std::string::npos
                   && flatScript.find ("$targetData = ") != std::string::npos
                   && flatScript.find ("$dataSource = ") != std::string::npos,
               "buildElevatedInstallScript() binds all flat layout paths to variables");
        check (flatScript.find ("Copy-Item -LiteralPath $binarySource -Destination $targetBinary -Force") != std::string::npos
                   && flatScript.find ("Test-Path -LiteralPath $targetData") != std::string::npos
                   && flatScript.find ("Remove-Item -LiteralPath $targetData -Recurse -Force") != std::string::npos
                   && flatScript.find ("Copy-Item -LiteralPath $dataSource -Destination $targetData -Recurse -Force") != std::string::npos,
               "buildElevatedInstallScript() uses -LiteralPath with bound variables for flat layout");
        check (flatScript.find ("$(calc)") == std::string::npos,
               "buildElevatedInstallScript() flat layout never interpolates raw path text");

        // Bundle install script.
        detail::PayloadLayout bundleLayout;
        bundleLayout.valid = true;
        bundleLayout.bundle = true;
        bundleLayout.payloadPath = trickyPayload / "sonoroom-obs-source.plugin";

        const std::string bundleScript = detail::buildElevatedInstallScript (bundleLayout, trickyTarget);
        check (bundleScript.find ("$parent = ") != std::string::npos
                   && bundleScript.find ("$target = ") != std::string::npos
                   && bundleScript.find ("$payload = ") != std::string::npos
                   && bundleScript.find ("Copy-Item -LiteralPath $payload -Destination $target -Recurse -Force") != std::string::npos,
               "buildElevatedInstallScript() binds variables and uses -LiteralPath for bundle layout");

        // -EncodedCommand parameter formatting and round-trip decode.
        std::string params;
        check (detail::buildEncodedPowerShellParameters (flatScript, params),
               "buildEncodedPowerShellParameters() succeeds for normal script");

        const std::string expectedPrefix =
            "-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand ";
        check (params.rfind (expectedPrefix, 0) == 0,
               "buildEncodedPowerShellParameters() uses hardened flags and -EncodedCommand");

        const std::string encodedCmd = params.substr (expectedPrefix.size());
        check (isPureBase64 (encodedCmd),
               "buildEncodedPowerShellParameters() produces pure Base64 command payload");

        std::u16string decodedScript;
        check (decodeUtf16LeBase64 (encodedCmd, decodedScript),
               "buildEncodedPowerShellParameters() payload decodes as UTF-16LE Base64");
        const std::u16string expectedScriptU16 (flatScript.begin(), flatScript.end());
        check (decodedScript == expectedScriptU16,
               "buildEncodedPowerShellParameters() round-trips exact script text");

        // Command-line length limit enforcement (32,767 chars).
        std::string oversizedParams;
        const std::string hugeScript (15000, 'a'); // 15000 chars -> 30000 UTF-16LE bytes -> 40000 Base64 chars > 32767
        check (!detail::buildEncodedPowerShellParameters (hugeScript, oversizedParams)
                   && oversizedParams.empty(),
               "buildEncodedPowerShellParameters() rejects scripts exceeding 32,767 char limit");

        // Non-ASCII script rejection.
        std::string nonAsciiParams;
        check (!detail::buildEncodedPowerShellParameters ("echo \xC3\xA9", nonAsciiParams),
               "buildEncodedPowerShellParameters() rejects non-ASCII script input");
    }

    // 8. System32 PowerShell path builder and regular-file verification fail closed.
    {
        check (detail::buildSystemPowerShellPath (fs::path()).empty(),
               "buildSystemPowerShellPath() returns empty path for empty systemDir");

        const fs::path fakeSysDir = temp.path / "System32";
        const fs::path expectedPs = fakeSysDir / "WindowsPowerShell" / "v1.0" / "powershell.exe";
        check (detail::buildSystemPowerShellPath (fakeSysDir) == expectedPs,
               "buildSystemPowerShellPath() appends WindowsPowerShell/v1.0/powershell.exe");

        fs::path resolvedExe;
        fs::path resolvedDir;
        check (!detail::resolvePowerShellInSystemDir (fs::path(), resolvedExe, resolvedDir),
               "resolvePowerShellInSystemDir() fails closed on empty systemDir");
        check (!detail::resolvePowerShellInSystemDir (fakeSysDir, resolvedExe, resolvedDir),
               "resolvePowerShellInSystemDir() fails closed when powershell.exe is missing");

        // Directory at powershell.exe path must be rejected (must be a regular file).
        std::error_code ec;
        fs::create_directories (expectedPs, ec);
        check (!detail::resolvePowerShellInSystemDir (fakeSysDir, resolvedExe, resolvedDir),
               "resolvePowerShellInSystemDir() rejects directory at powershell.exe path");
        fs::remove_all (expectedPs, ec);

        // Regular file at powershell.exe path succeeds and anchors working directory to systemDir.
        check (writeText (expectedPs, "MZ-stub"), "create stub powershell.exe regular file");
        check (detail::resolvePowerShellInSystemDir (fakeSysDir, resolvedExe, resolvedDir)
                   && resolvedExe == expectedPs && resolvedDir == fakeSysDir,
               "resolvePowerShellInSystemDir() resolves regular file and sets working directory");
    }

    if (g_failures == 0)
        std::cout << "ALL TESTS PASSED\n";
    else
        std::cerr << g_failures << " TEST(S) FAILED\n";

    return g_failures == 0 ? 0 : 1;
}
