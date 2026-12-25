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

#ifdef _WIN32

inline std::wstring powerShellQuote (const fs::path& p)
{
    const std::wstring raw = p.wstring();
    std::wstring out;
    out.reserve (raw.size() + 2);
    out.push_back (L'\'');
    for (const wchar_t ch : raw)
    {
        if (ch == L'\'')
            out += L"''";
        else
            out.push_back (ch);
    }
    out.push_back (L'\'');
    return out;
}

inline ActionResult runElevatedPowerShell (const std::wstring& script)
{
    ActionResult result;
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -Command \"";
    for (const wchar_t ch : script)
    {
        // Script uses single-quoted paths only; double quotes inside it must be escaped
        // for the outer -Command argument.
        if (ch == L'"')
            params += L"\\\"";
        else
            params.push_back (ch);
    }
    params.push_back (L'"');

    SHELLEXECUTEINFOW info {};
    info.cbSize = sizeof (info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = L"powershell.exe";
    info.lpParameters = params.c_str();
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
    std::wstring script = L"$ErrorActionPreference = 'Stop'; ";
    if (layout.bundle)
    {
        const fs::path parent = targetPath.parent_path();
        script += L"New-Item -ItemType Directory -Force -Path " + powerShellQuote (parent)
            + L" | Out-Null; ";
        script += L"if (Test-Path -LiteralPath " + powerShellQuote (targetPath)
            + L") { Remove-Item -LiteralPath " + powerShellQuote (targetPath)
            + L" -Recurse -Force }; ";
        script += L"Copy-Item -LiteralPath " + powerShellQuote (layout.payloadPath)
            + L" -Destination " + powerShellQuote (targetPath) + L" -Recurse -Force";
    }
    else
    {
        const fs::path targetBinDir = targetPath / "bin" / "64bit";
        const fs::path targetBinary = targetBinDir / layout.binarySource.filename();
        script += L"New-Item -ItemType Directory -Force -Path " + powerShellQuote (targetBinDir)
            + L" | Out-Null; ";
        script += L"Copy-Item -LiteralPath " + powerShellQuote (layout.binarySource)
            + L" -Destination " + powerShellQuote (targetBinary) + L" -Force; ";
        if (!layout.dataSource.empty())
        {
            const fs::path targetData = targetPath / "data";
            script += L"if (Test-Path -LiteralPath " + powerShellQuote (targetData)
                + L") { Remove-Item -LiteralPath " + powerShellQuote (targetData)
                + L" -Recurse -Force }; ";
            script += L"Copy-Item -LiteralPath " + powerShellQuote (layout.dataSource)
                + L" -Destination " + powerShellQuote (targetData) + L" -Recurse -Force";
        }
    }

    ActionResult result = runElevatedPowerShell (script);
    if (result.ok)
        result.message = "OBS plugin installed";
    return result;
}

inline ActionResult elevatedUninstall (const fs::path& targetPath)
{
    std::wstring script = L"$ErrorActionPreference = 'Stop'; ";
    script += L"if (Test-Path -LiteralPath " + powerShellQuote (targetPath)
        + L") { Remove-Item -LiteralPath " + powerShellQuote (targetPath)
        + L" -Recurse -Force }";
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
