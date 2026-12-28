// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2026 SonoRoom contributors
//
// Portable-first, on-demand OBS Studio plugin installer/uninstaller helper.
// Header-only, C++17, no JUCE dependency. Platform specific APIs are isolated so
// the same code can run inside SonoRoom and standalone unit tests.

#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace roomstream::obs
{

enum class InstallState
{
    payloadMissing,
    notInstalled,
    installed,
    updateAvailable
};

struct InstallStatus
{
    InstallState state = InstallState::payloadMissing;
    std::filesystem::path payloadPath;
    std::filesystem::path targetPath;
    std::string detail;
};

struct ActionResult
{
    bool ok = false;
    bool cancelled = false;
    std::string message;
};

namespace detail
{

namespace fs = std::filesystem;

inline bool endsWith (const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size()
        && value.compare (value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool isPluginBinaryName (const std::string& name)
{
    if (name.rfind ("sonoroom-obs-source.", 0) != 0)
        return false;
    return endsWith (name, ".dll") || endsWith (name, ".so") || endsWith (name, ".dylib");
}

inline fs::path findPluginBinary (const fs::path& dir)
{
    std::error_code ec;
    if (!fs::is_directory (dir, ec))
        return {};

    fs::directory_iterator it (dir, fs::directory_options::skip_permission_denied, ec);
    fs::directory_iterator end;
    for (; !ec && it != end; it.increment (ec))
    {
        std::error_code entryEc;
        if (!it->is_regular_file (entryEc))
            continue;
        if (isPluginBinaryName (it->path().filename().string()))
            return it->path();
    }
    return {};
}

struct PayloadLayout
{
    bool valid = false;
    bool bundle = false;
    fs::path payloadPath;
    fs::path binarySource; // non-bundle layouts only
    fs::path dataSource;   // payloadPath / "data" when present
};

inline PayloadLayout parsePayload (const fs::path& payloadPath)
{
    PayloadLayout layout;
    layout.payloadPath = payloadPath;

    std::error_code ec;
    if (payloadPath.empty() || !fs::is_directory (payloadPath, ec))
        return layout;

    const std::string fileName = payloadPath.filename().string();
    if (endsWith (fileName, ".plugin"))
    {
        layout.valid = true;
        layout.bundle = true;
        return layout;
    }

    layout.binarySource = findPluginBinary (payloadPath);
    if (layout.binarySource.empty())
        return layout;

    layout.valid = true;
    const fs::path data = payloadPath / "data";
    if (fs::is_directory (data, ec))
        layout.dataSource = data;
    return layout;
}

inline bool readFileEquals (const fs::path& a, const fs::path& b)
{
    std::error_code ec;
    if (!fs::is_regular_file (a, ec) || !fs::is_regular_file (b, ec))
        return false;

    const auto sizeA = fs::file_size (a, ec);
    if (ec)
        return false;
    const auto sizeB = fs::file_size (b, ec);
    if (ec || sizeA != sizeB)
        return false;

    std::ifstream streamA (a, std::ios::binary);
    std::ifstream streamB (b, std::ios::binary);
    if (!streamA.is_open() || !streamB.is_open())
        return false;

    constexpr std::size_t chunkSize = 64 * 1024;
    std::vector<char> bufA (chunkSize);
    std::vector<char> bufB (chunkSize);
    std::uintmax_t remaining = sizeA;

    while (remaining > 0)
    {
        const std::size_t toRead = static_cast<std::size_t> (
            std::min<std::uintmax_t> (remaining, chunkSize));
        streamA.read (bufA.data(), static_cast<std::streamsize> (toRead));
        streamB.read (bufB.data(), static_cast<std::streamsize> (toRead));
        if (streamA.gcount() != static_cast<std::streamsize> (toRead)
            || streamB.gcount() != static_cast<std::streamsize> (toRead))
            return false;
        if (std::memcmp (bufA.data(), bufB.data(), toRead) != 0)
            return false;
        remaining -= toRead;
    }
    return true;
}

struct RelativeEntry
{
    fs::path relative;
    bool directory = false;
};

inline std::vector<RelativeEntry> collectTree (const fs::path& root, bool& ok)
{
    std::vector<RelativeEntry> entries;
    ok = true;
    std::error_code ec;
    if (!fs::is_directory (root, ec))
    {
        ok = false;
        return entries;
    }

    fs::recursive_directory_iterator it (
        root, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    for (; !ec && it != end; it.increment (ec))
    {
        std::error_code entryEc;
        const bool isDir = it->is_directory (entryEc);
        if (entryEc)
        {
            ok = false;
            return entries;
        }
        if (!isDir && !it->is_regular_file (entryEc))
            continue; // ignore symlinks/special entries
        if (entryEc)
        {
            ok = false;
            return entries;
        }
        entries.push_back ({ it->path().lexically_relative (root), isDir });
    }
    if (ec)
        ok = false;

    std::sort (entries.begin(), entries.end(), [] (const RelativeEntry& a, const RelativeEntry& b) {
        return a.relative.generic_string() < b.relative.generic_string();
    });
    return entries;
}

inline bool treesMatch (const fs::path& a, const fs::path& b)
{
    bool okA = false;
    bool okB = false;
    const auto entriesA = collectTree (a, okA);
    const auto entriesB = collectTree (b, okB);
    if (!okA || !okB || entriesA.size() != entriesB.size())
        return false;

    for (std::size_t i = 0; i < entriesA.size(); ++i)
    {
        if (entriesA[i].relative != entriesB[i].relative
            || entriesA[i].directory != entriesB[i].directory)
            return false;
        if (!entriesA[i].directory)
        {
            if (!readFileEquals (a / entriesA[i].relative, b / entriesB[i].relative))
                return false;
        }
    }
    return true;
}

inline bool flatLayoutMatches (const PayloadLayout& layout, const fs::path& targetPath)
{
    if (!layout.valid || layout.binarySource.empty())
        return false;

    const fs::path targetBinary = targetPath / "bin" / "64bit" / layout.binarySource.filename();
    if (!readFileEquals (layout.binarySource, targetBinary))
        return false;

    if (!layout.dataSource.empty())
    {
        if (!treesMatch (layout.dataSource, targetPath / "data"))
            return false;
    }
    return true;
}

inline bool pathExists (const fs::path& p)
{
    std::error_code ec;
    return fs::exists (p, ec);
}

inline bool copyFileOverwrite (const fs::path& from, const fs::path& to, std::error_code& ec)
{
    ec = {};
    const fs::path parent = to.parent_path();
    if (!parent.empty())
        fs::create_directories (parent, ec);
    if (ec)
        return false;
    fs::copy_file (from, to, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

inline bool copyTree (const fs::path& from, const fs::path& to, std::error_code& ec)
{
    ec = {};
    bool ok = true;
    const auto entries = collectTree (from, ok);
    if (!ok)
    {
        if (!ec)
            ec = std::make_error_code (std::errc::not_a_directory);
        return false;
    }

    fs::create_directories (to, ec);
    if (ec)
        return false;

    for (const auto& entry : entries)
    {
        const fs::path dest = to / entry.relative;
        if (entry.directory)
        {
            fs::create_directories (dest, ec);
            if (ec)
                return false;
        }
        else
        {
            if (!copyFileOverwrite (from / entry.relative, dest, ec))
                return false;
        }
    }
    return true;
}

inline void removeAllQuietly (const fs::path& p, std::error_code& ec)
{
    ec = {};
    fs::remove_all (p, ec);
    ec = {};
}

inline bool isPermissionDenied (const std::error_code& ec)
{
    return ec == std::make_error_code (std::errc::permission_denied)
        || ec == std::make_error_code (std::errc::operation_not_permitted);
}

inline ActionResult makePermissionMessage (bool install, const std::string& errorText)
{
    ActionResult result;
    result.ok = false;
    result.message = std::string (install ? "Could not install the OBS plugin. "
                                          : "Could not remove the OBS plugin. ")
        + "If OBS Studio is running, close it first and try again."
        + (errorText.empty() ? std::string() : " (" + errorText + ")");
    return result;
}

inline bool isSameOrNestedPath (const fs::path& a, const fs::path& b)
{
    auto isPrefix = [] (const fs::path& parent, const fs::path& child) {
        auto pit = parent.begin();
        auto cit = child.begin();
        for (; pit != parent.end(); ++pit, ++cit)
        {
            if (cit == child.end() || *pit != *cit)
                return false;
        }
        return true;
    };
    return isPrefix (a, b) || isPrefix (b, a);
}

inline bool replaceDirectoryAtomically (const fs::path& sourceTree,
                                        const fs::path& targetPath,
                                        std::error_code& ec)
{
    const fs::path parent = targetPath.parent_path();
    if (!parent.empty())
    {
        fs::create_directories (parent, ec);
        if (ec)
            return false;
    }

    const fs::path stagingPath = targetPath.string() + ".sonoroom-staging";
    const fs::path backupPath = targetPath.string() + ".sonoroom-backup";

    std::error_code cleanupEc;
    if (pathExists (stagingPath))
        removeAllQuietly (stagingPath, cleanupEc);
    if (pathExists (backupPath))
        removeAllQuietly (backupPath, cleanupEc);

    ec = {};
    if (!copyTree (sourceTree, stagingPath, ec))
    {
        removeAllQuietly (stagingPath, cleanupEc);
        return false;
    }

    if (!treesMatch (sourceTree, stagingPath))
    {
        removeAllQuietly (stagingPath, cleanupEc);
        ec = std::make_error_code (std::errc::io_error);
        return false;
    }

    const bool hadExisting = pathExists (targetPath);
    if (hadExisting)
    {
        ec = {};
        fs::rename (targetPath, backupPath, ec);
        if (ec)
        {
            removeAllQuietly (stagingPath, cleanupEc);
            return false;
        }
    }

    ec = {};
    fs::rename (stagingPath, targetPath, ec);
    if (ec)
    {
        if (hadExisting)
        {
            std::error_code rollbackEc;
            fs::rename (backupPath, targetPath, rollbackEc);
        }
        removeAllQuietly (stagingPath, cleanupEc);
        return false;
    }

    if (hadExisting)
        removeAllQuietly (backupPath, cleanupEc);

    return true;
}

inline ActionResult performDirectInstall (const PayloadLayout& layout,
                                          const fs::path& targetPath,
                                          std::error_code& ec)
{
    ActionResult result;
    ec = {};

    if (layout.bundle)
    {
        if (!replaceDirectoryAtomically (layout.payloadPath, targetPath, ec))
        {
            result.ok = false;
            result.message = ec ? ec.message() : "Copied plugin files do not match the bundled payload";
            return result;
        }
        result.ok = true;
        result.message = "OBS plugin installed";
        return result;
    }

    const fs::path targetBinary = targetPath / "bin" / "64bit" / layout.binarySource.filename();
    if (!copyFileOverwrite (layout.binarySource, targetBinary, ec))
    {
        result.ok = false;
        result.message = ec.message();
        return result;
    }

    if (!layout.dataSource.empty())
    {
        const fs::path targetData = targetPath / "data";
        if (!replaceDirectoryAtomically (layout.dataSource, targetData, ec))
        {
            result.ok = false;
            result.message = ec ? ec.message() : "Copied plugin data files do not match the bundled payload";
            return result;
        }
    }

    if (!flatLayoutMatches (layout, targetPath))
    {
        ec = std::make_error_code (std::errc::io_error);
        result.ok = false;
        result.message = "Copied plugin files do not match the bundled payload";
        return result;
    }
    result.ok = true;
    result.message = "OBS plugin installed";
    return result;
}

inline constexpr std::size_t kMaxWindowsCommandLineLength = 32767;

inline std::string base64Encode (const std::vector<std::uint8_t>& bytes)
{
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string out;
    out.reserve (((bytes.size() + 2) / 3) * 4);

    std::size_t i = 0;
    while (i + 3 <= bytes.size())
    {
        const std::uint32_t triple = (static_cast<std::uint32_t> (bytes[i]) << 16)
            | (static_cast<std::uint32_t> (bytes[i + 1]) << 8)
            | static_cast<std::uint32_t> (bytes[i + 2]);
        out.push_back (kAlphabet[(triple >> 18) & 0x3Fu]);
        out.push_back (kAlphabet[(triple >> 12) & 0x3Fu]);
        out.push_back (kAlphabet[(triple >> 6) & 0x3Fu]);
        out.push_back (kAlphabet[triple & 0x3Fu]);
        i += 3;
    }

    const std::size_t remaining = bytes.size() - i;
    if (remaining == 1)
    {
        const std::uint32_t value = static_cast<std::uint32_t> (bytes[i]) << 16;
        out.push_back (kAlphabet[(value >> 18) & 0x3Fu]);
        out.push_back (kAlphabet[(value >> 12) & 0x3Fu]);
        out.push_back ('=');
        out.push_back ('=');
    }
    else if (remaining == 2)
    {
        const std::uint32_t value = (static_cast<std::uint32_t> (bytes[i]) << 16)
            | (static_cast<std::uint32_t> (bytes[i + 1]) << 8);
        out.push_back (kAlphabet[(value >> 18) & 0x3Fu]);
        out.push_back (kAlphabet[(value >> 12) & 0x3Fu]);
        out.push_back (kAlphabet[(value >> 6) & 0x3Fu]);
        out.push_back ('=');
    }

    return out;
}

inline std::string encodeUtf16LeBase64 (const std::u16string& text)
{
    std::vector<std::uint8_t> bytes;
    bytes.reserve (text.size() * 2);
    for (const char16_t cu : text)
    {
        bytes.push_back (static_cast<std::uint8_t> (cu & 0xFFu));
        bytes.push_back (static_cast<std::uint8_t> ((cu >> 8) & 0xFFu));
    }
    return base64Encode (bytes);
}

inline std::string encodePathUtf16LeBase64 (const fs::path& p)
{
    return encodeUtf16LeBase64 (p.u16string());
}

inline std::string powerShellDecodePathExpr (const fs::path& p)
{
    return "[System.Text.Encoding]::Unicode.GetString([System.Convert]::FromBase64String('"
        + encodePathUtf16LeBase64 (p) + "'))";
}

inline std::string buildElevatedInstallScript (const PayloadLayout& layout,
                                               const fs::path& targetPath)
{
    std::string script = "$ErrorActionPreference = 'Stop'; ";
    if (layout.bundle)
    {
        const fs::path parent = targetPath.parent_path();
        if (!parent.empty())
        {
            script += "$parent = " + powerShellDecodePathExpr (parent) + "; ";
            script += "New-Item -ItemType Directory -Force -Path $parent | Out-Null; ";
        }
        script += "$target = " + powerShellDecodePathExpr (targetPath) + "; ";
        script += "$payload = " + powerShellDecodePathExpr (layout.payloadPath) + "; ";
        script += "if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }; ";
        script += "Copy-Item -LiteralPath $payload -Destination $target -Recurse -Force";
    }
    else
    {
        const fs::path targetBinDir = targetPath / "bin" / "64bit";
        const fs::path targetBinary = targetBinDir / layout.binarySource.filename();
        script += "$targetBinDir = " + powerShellDecodePathExpr (targetBinDir) + "; ";
        script += "$binarySource = " + powerShellDecodePathExpr (layout.binarySource) + "; ";
        script += "$targetBinary = " + powerShellDecodePathExpr (targetBinary) + "; ";
        script += "New-Item -ItemType Directory -Force -Path $targetBinDir | Out-Null; ";
        script += "Copy-Item -LiteralPath $binarySource -Destination $targetBinary -Force";
        if (!layout.dataSource.empty())
        {
            const fs::path targetData = targetPath / "data";
            script += "; $targetData = " + powerShellDecodePathExpr (targetData) + "; ";
            script += "$dataSource = " + powerShellDecodePathExpr (layout.dataSource) + "; ";
            script += "if (Test-Path -LiteralPath $targetData) { Remove-Item -LiteralPath $targetData -Recurse -Force }; ";
            script += "Copy-Item -LiteralPath $dataSource -Destination $targetData -Recurse -Force";
        }
    }
    return script;
}

inline std::string buildElevatedUninstallScript (const fs::path& targetPath)
{
    std::string script = "$ErrorActionPreference = 'Stop'; ";
    script += "$target = " + powerShellDecodePathExpr (targetPath) + "; ";
    script += "if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }";
    return script;
}

inline bool buildEncodedPowerShellParameters (const std::string& asciiScript,
                                              std::string& outParams,
                                              std::size_t maxLength = kMaxWindowsCommandLineLength)
{
    outParams.clear();
    std::u16string utf16;
    utf16.reserve (asciiScript.size());
    for (const char ch : asciiScript)
    {
        const auto byte = static_cast<unsigned char> (ch);
        if (byte >= 0x80u)
            return false;
        utf16.push_back (static_cast<char16_t> (byte));
    }

    const std::string encoded = encodeUtf16LeBase64 (utf16);
    std::string params = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand ";
    params += encoded;

    if (params.size() > maxLength)
        return false;

    outParams = std::move (params);
    return true;
}

inline fs::path buildSystemPowerShellPath (const fs::path& systemDir)
{
    if (systemDir.empty())
        return {};
    return systemDir / "WindowsPowerShell" / "v1.0" / "powershell.exe";
}

inline bool resolvePowerShellInSystemDir (const fs::path& systemDir,
                                          fs::path& outExecutable,
                                          fs::path& outWorkingDir)
{
    outExecutable.clear();
    outWorkingDir.clear();
    if (systemDir.empty())
        return false;

    const fs::path candidate = buildSystemPowerShellPath (systemDir);
    std::error_code ec;
    if (!fs::is_regular_file (candidate, ec) || ec)
        return false;

    outExecutable = candidate;
    outWorkingDir = systemDir;
    return true;
}

#ifdef _WIN32

inline bool resolveSystemPowerShell (fs::path& outExecutable, fs::path& outWorkingDir)
{
    std::wstring buffer (MAX_PATH, L'\0');
    for (;;)
    {
        const UINT length = GetSystemDirectoryW (buffer.data(),
                                                 static_cast<UINT> (buffer.size()));
        if (length == 0)
            return false;
        if (length < buffer.size())
        {
            buffer.resize (length);
            break;
        }
        if (length > 32768)
            return false;
        buffer.resize (static_cast<std::size_t> (length) + 1);
    }

    return resolvePowerShellInSystemDir (fs::path (buffer), outExecutable, outWorkingDir);
}

inline ActionResult runElevatedPowerShell (const std::string& script)
{
    ActionResult result;

    fs::path powerShellExe;
    fs::path systemDir;
    if (!resolveSystemPowerShell (powerShellExe, systemDir))
    {
        result.ok = false;
        result.message = "Could not locate Windows PowerShell in the system directory";
        return result;
    }

    std::string paramsAscii;
    if (!buildEncodedPowerShellParameters (script, paramsAscii))
    {
        result.ok = false;
        result.message = "Elevated PowerShell command line exceeds the Windows length limit";
        return result;
    }

    const std::wstring exeWide = powerShellExe.wstring();
    const std::wstring dirWide = systemDir.wstring();
    const std::wstring paramsWide (paramsAscii.begin(), paramsAscii.end());

    // Guard total command line length (quoted exe + space + params + NUL <= 32,767).
    if (exeWide.size() + 3 + paramsWide.size() >= kMaxWindowsCommandLineLength)
    {
        result.ok = false;
        result.message = "Elevated PowerShell command line exceeds the Windows length limit";
        return result;
    }

    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof (info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = exeWide.c_str();
    info.lpParameters = paramsWide.c_str();
    info.lpDirectory = dirWide.c_str();
    info.nShow = SW_HIDE;

    if (!ShellExecuteExW (&info))
    {
        const DWORD err = GetLastError();
        if (err == ERROR_CANCELLED)
        {
            result.ok = false;
            result.cancelled = true;
            result.message = "Administrator elevation was cancelled";
            return result;
        }
        result.ok = false;
        result.message = "Could not start elevated PowerShell helper (Windows error "
            + std::to_string (err) + ")";
        return result;
    }

    if (info.hProcess != nullptr)
    {
        WaitForSingleObject (info.hProcess, INFINITE);
        DWORD exitCode = 1;
        GetExitCodeProcess (info.hProcess, &exitCode);
        CloseHandle (info.hProcess);
        if (exitCode != 0)
        {
            result.ok = false;
            result.message = "Elevated OBS plugin operation failed (exit code "
                + std::to_string (exitCode) + "). If OBS Studio is running, close it first.";
            return result;
        }
    }

    result.ok = true;
    result.message = "OBS plugin operation completed";
    return result;
}

inline ActionResult elevatedInstall (const PayloadLayout& layout, const fs::path& targetPath)
{
    const std::string script = buildElevatedInstallScript (layout, targetPath);
    ActionResult result = runElevatedPowerShell (script);
    if (result.ok)
        result.message = "OBS plugin installed";
    return result;
}

inline ActionResult elevatedUninstall (const fs::path& targetPath)
{
    const std::string script = buildElevatedUninstallScript (targetPath);
    ActionResult result = runElevatedPowerShell (script);
    if (result.ok)
        result.message = "OBS plugin uninstalled";
    return result;
}

#endif // _WIN32

} // namespace detail

inline std::filesystem::path currentExecutableDir()
{
    namespace fs = std::filesystem;
    std::error_code ec;

#ifdef _WIN32
    std::wstring buffer (1024, L'\0');
    for (;;)
    {
        const DWORD length = GetModuleFileNameW (nullptr, buffer.data(),
                                                 static_cast<DWORD> (buffer.size()));
        if (length == 0)
            return {};
        if (length < buffer.size())
        {
            buffer.resize (length);
            return fs::path (buffer).parent_path();
        }
        buffer.resize (buffer.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath (nullptr, &size);
    std::string buffer (size, '\0');
    if (_NSGetExecutablePath (buffer.data(), &size) != 0)
        return {};
    buffer.resize (std::strlen (buffer.c_str()));
    fs::path exePath = fs::weakly_canonical (fs::path (buffer), ec);
    if (ec)
        exePath = fs::path (buffer);
    return exePath.parent_path();
#else
    std::vector<char> buffer (1024);
    for (;;)
    {
        const ssize_t length = ::readlink ("/proc/self/exe", buffer.data(), buffer.size());
        if (length < 0)
            return {};
        if (static_cast<std::size_t> (length) < buffer.size())
        {
            fs::path exePath (std::string (buffer.data(), static_cast<std::size_t> (length)));
            fs::path canonical = fs::weakly_canonical (exePath, ec);
            if (!ec)
                exePath = canonical;
            return exePath.parent_path();
        }
        buffer.resize (buffer.size() * 2);
    }
#endif
}

inline std::filesystem::path findBundledPayload (const std::filesystem::path& exeDir)
{
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;

    if (exeDir.empty())
        return {};

#ifdef __APPLE__
    const fs::path resourcesPlugin =
        exeDir.parent_path() / "Resources" / "obs-plugin" / "sonoroom-obs-source.plugin";
    candidates.push_back (resourcesPlugin);
    candidates.push_back (exeDir / "obs-plugin" / "sonoroom-obs-source.plugin");
    candidates.push_back (exeDir / "obs-plugin");
#else
    candidates.push_back (exeDir / "obs-plugin");
    candidates.push_back (exeDir / "obs-plugin" / "sonoroom-obs-source");
#endif

    for (const auto& candidate : candidates)
    {
        if (detail::pathExists (candidate))
            return candidate;
    }
    return candidates.empty() ? fs::path() : candidates.front();
}

inline std::filesystem::path defaultObsPluginTarget()
{
    namespace fs = std::filesystem;

#ifdef _WIN32
    std::wstring buffer (1024, L'\0');
    for (;;)
    {
        const DWORD length = GetEnvironmentVariableW (L"ProgramData", buffer.data(),
                                                      static_cast<DWORD> (buffer.size()));
        if (length == 0)
        {
            buffer.clear();
            break;
        }
        if (length < buffer.size())
        {
            buffer.resize (length);
            break;
        }
        buffer.resize (length + 1);
    }
    const fs::path programData = buffer.empty() ? fs::path (L"C:\\ProgramData")
                                               : fs::path (buffer);
    return programData / "obs-studio" / "plugins" / "sonoroom-obs-source";
#elif defined(__APPLE__)
    const char* homeEnv = std::getenv ("HOME");
    if (homeEnv == nullptr || *homeEnv == '\0')
        homeEnv = std::getenv ("USERPROFILE");
    const fs::path home = (homeEnv != nullptr && *homeEnv != '\0') ? fs::path (homeEnv)
                                                                  : fs::path();
    return home / "Library" / "Application Support" / "obs-studio" / "plugins"
        / "sonoroom-obs-source.plugin";
#else
    const char* homeEnv = std::getenv ("HOME");
    if (homeEnv == nullptr || *homeEnv == '\0')
        homeEnv = std::getenv ("USERPROFILE");
    const fs::path home = (homeEnv != nullptr && *homeEnv != '\0') ? fs::path (homeEnv)
                                                                  : fs::path();
    return home / ".config" / "obs-studio" / "plugins" / "sonoroom-obs-source";
#endif
}

inline bool filesMatch (const std::filesystem::path& a, const std::filesystem::path& b)
{
    namespace fs = std::filesystem;
    std::error_code ecA;
    std::error_code ecB;
    if (!fs::exists (a, ecA) || ecA)
        return false;
    if (!fs::exists (b, ecB) || ecB)
        return false;

    std::error_code ecTypeA;
    std::error_code ecTypeB;
    const bool dirA = fs::is_directory (a, ecTypeA);
    const bool dirB = fs::is_directory (b, ecTypeB);
    if (ecTypeA || ecTypeB || dirA != dirB)
        return false;

    if (dirA)
        return detail::treesMatch (a, b);
    return detail::readFileEquals (a, b);
}

inline InstallStatus inspect (const std::filesystem::path& payloadPath,
                              const std::filesystem::path& targetPath)
{
    namespace fs = std::filesystem;

    InstallStatus status;
    status.payloadPath = payloadPath;
    status.targetPath = targetPath;

    const detail::PayloadLayout layout = detail::parsePayload (payloadPath);
    if (!layout.valid)
    {
        status.state = InstallState::payloadMissing;
        status.detail = "Bundled OBS plugin payload is missing";
        return status;
    }

    if (targetPath.empty())
    {
        status.state = InstallState::notInstalled;
        status.detail = "OBS plugin target directory is empty";
        return status;
    }

    if (layout.bundle)
    {
        std::error_code ec;
        if (!fs::is_directory (targetPath, ec))
        {
            status.state = InstallState::notInstalled;
            status.detail = "OBS plugin is not installed";
            return status;
        }
        if (detail::treesMatch (layout.payloadPath, targetPath))
        {
            status.state = InstallState::installed;
            status.detail = "OBS plugin is installed and up to date";
        }
        else
        {
            status.state = InstallState::updateAvailable;
            status.detail = "An updated OBS plugin payload is available";
        }
        return status;
    }

    const fs::path targetBinary = targetPath / "bin" / "64bit" / layout.binarySource.filename();
    std::error_code ec;
    if (!fs::is_directory (targetPath, ec) || !detail::pathExists (targetBinary))
    {
        status.state = InstallState::notInstalled;
        status.detail = "OBS plugin is not installed";
        return status;
    }

    if (detail::flatLayoutMatches (layout, targetPath))
    {
        status.state = InstallState::installed;
        status.detail = "OBS plugin is installed and up to date";
    }
    else
    {
        status.state = InstallState::updateAvailable;
        status.detail = "An updated OBS plugin payload is available";
    }
    return status;
}

inline InstallStatus inspectDefault()
{
    const std::filesystem::path exeDir = currentExecutableDir();
    return inspect (findBundledPayload (exeDir), defaultObsPluginTarget());
}

inline ActionResult installPlugin (const std::filesystem::path& payloadPath,
                                   const std::filesystem::path& targetPath,
                                   bool allowElevation = true)
{
    namespace fs = std::filesystem;

#ifndef _WIN32
    (void) allowElevation;
#endif
    ActionResult result;
    const detail::PayloadLayout layout = detail::parsePayload (payloadPath);
    if (!layout.valid)
    {
        result.ok = false;
        result.message = "Bundled OBS plugin payload was not found: "
            + payloadPath.string();
        return result;
    }
    if (targetPath.empty())
    {
        result.ok = false;
        result.message = "OBS plugin target directory is empty";
        return result;
    }

    // Refuse to copy the payload onto itself (or a parent/child of itself).
    std::error_code ec;
    const fs::path canonicalPayload = fs::weakly_canonical (payloadPath, ec);
    if (ec)
        ec = {};
    const fs::path canonicalTarget = fs::weakly_canonical (targetPath, ec);
    if (!ec && detail::isSameOrNestedPath (canonicalPayload, canonicalTarget))
    {
        result.ok = false;
        result.message = "OBS plugin payload and target overlap";
        return result;
    }

    result = detail::performDirectInstall (layout, targetPath, ec);
    if (result.ok)
        return result;

    if (detail::isPermissionDenied (ec))
    {
#ifdef _WIN32
        if (allowElevation)
        {
            ActionResult elevated = detail::elevatedInstall (layout, targetPath);
            if (elevated.ok || elevated.cancelled)
                return elevated;
            return detail::makePermissionMessage (true, elevated.message);
        }
#endif
        return detail::makePermissionMessage (true, ec.message());
    }

    // Non-permission errors (for example, OBS holding a lock on Windows).
    if (!ec)
        return result;
    if (detail::pathExists (targetPath) || layout.valid)
    {
        ActionResult failure;
        failure.ok = false;
        failure.message = "Failed to install the OBS plugin: " + result.message
            + ". If OBS Studio is running, close it first and try again.";
        return failure;
    }
    return result;
}

inline ActionResult uninstallPlugin (const std::filesystem::path& targetPath,
                                     bool allowElevation = true)
{
    namespace fs = std::filesystem;

#ifndef _WIN32
    (void) allowElevation;
#endif
    ActionResult result;
    if (targetPath.empty())
    {
        result.ok = false;
        result.message = "OBS plugin target directory is empty";
        return result;
    }

    std::error_code ec;
    if (!fs::exists (targetPath, ec))
    {
        result.ok = true;
        result.message = "OBS plugin is already not installed";
        return result;
    }

    ec = {};
    fs::remove_all (targetPath, ec);
    if (!ec)
    {
        result.ok = true;
        result.message = "OBS plugin uninstalled";
        return result;
    }

    if (detail::isPermissionDenied (ec))
    {
#ifdef _WIN32
        if (allowElevation)
        {
            ActionResult elevated = detail::elevatedUninstall (targetPath);
            if (elevated.ok || elevated.cancelled)
                return elevated;
            return detail::makePermissionMessage (false, elevated.message);
        }
#endif
        return detail::makePermissionMessage (false, ec.message());
    }

    ActionResult failure;
    failure.ok = false;
    failure.message = "Failed to remove the OBS plugin: " + ec.message()
        + ". If OBS Studio is running, close it first and try again.";
    return failure;
}

} // namespace roomstream::obs
