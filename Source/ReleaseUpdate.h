#pragma once

#include <filesystem>
#include <juce_core/juce_core.h>

namespace ReleaseUpdate
{
    inline constexpr auto api = "https://api.github.com/repos/arWai-CW/SonoRoom/releases/";
    inline constexpr auto page = "https://github.com/arWai-CW/SonoRoom/releases";
    inline constexpr auto tagPath = "/arWai-CW/SonoRoom/releases/tag/";
    inline constexpr auto windowsInstallerName = "SonoRoom-windows-x64-setup.exe";
    inline constexpr auto windowsPortableName = "SonoRoom-windows-x64.zip";
    inline constexpr auto macInstallerName = "SonoRoom-mac.zip";
    inline constexpr auto installerName = windowsInstallerName; // backwards-compatible alias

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

    inline Release parseApi (const Response& response, const juce::String& assetName = windowsInstallerName)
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
                    if (asset->getProperty ("name").toString() == assetName && digest.startsWith ("sha256:"))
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
    Check latest (Fetch fetch, bool needsInstaller, const juce::String& assetName = windowsInstallerName)
    {
        const auto primary = fetch (juce::String (api) + "latest", true, 5);
        auto release = parseApi (primary, assetName);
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
            const auto checksum = fetch (assetUrl (release.version, assetName + ".sha256"), false, 5);
            if (checksum.status == 200)
                release.digest = checkedDigest (checksum.body.trim());
        }
        return { std::move (release), Failure::none };
    }

    //==============================================================================
    // macOS in-place update preflight: pure, testable path/fact evaluation.
    // File-system facts (existence, write access) are collected by the caller.

    enum class MacUpdateEligibility
    {
        eligible,
        notStandalone,
        noAsset,
        invalidBundle,
        translocated,
        notWritable
    };

    inline bool isAppTranslocatedPath (const juce::String& path)
    {
        return path.containsIgnoreCase ("/AppTranslocation/");
    }

    inline bool hasAppBundleExtension (const juce::String& path)
    {
        return path.endsWithIgnoreCase (".app");
    }

    // The in-place update helper script. Everything is passed through
    // positional parameters ($1..$4) so no paths are ever interpolated into
    // shell text. Pure ASCII, LF line endings, safe to write as raw UTF-8.
    //
    //   $1 = pid of the quitting app
    //   $2 = path of the installed .app being replaced
    //   $3 = path of the new .app inside the staging directory
    //   $4 = staging directory the script must clean up
    //
    // Rollback rules: if installing the new app fails, any partial copy at the
    // destination is removed first, then the backup is moved back. The backup
    // is only deleted once the replacement or the restore has actually
    // completed; if rollback itself fails the backup is left in place for
    // manual recovery. Whenever the app is left unchanged (timeout, failure),
    // the old app is reopened so the user is not silently left with nothing.
    inline const char* macUpdateHelperScript()
    {
        return "#!/bin/sh\n"
               "pid=\"$1\" old_app=\"$2\" new_app=\"$3\" stage_dir=\"$4\"\n"
               "\n"
               "cleanup() {\n"
               "  chmod -R u+w \"$stage_dir\" 2>/dev/null\n"
               "  rm -rf \"$stage_dir\"\n"
               "}\n"
               "\n"
               "reopen_old() {\n"
               "  /usr/bin/open \"$old_app\" >/dev/null 2>&1 || true\n"
               "}\n"
               "\n"
               "n=0\n"
               "while kill -0 \"$pid\" 2>/dev/null; do\n"
               "  n=$((n+1))\n"
               "  if [ \"$n\" -gt 150 ]; then\n"
               "    cleanup\n"
               "    reopen_old\n"
               "    exit 1\n"
               "  fi\n"
               "  sleep 0.1 2>/dev/null || sleep 1\n"
               "done\n"
               "\n"
               "backup=\"$old_app.old.$$\"\n"
               "rm -rf \"$backup\"\n"
               "\n"
               "if ! mv \"$old_app\" \"$backup\" 2>/dev/null; then\n"
               "  cleanup\n"
               "  reopen_old\n"
               "  exit 1\n"
               "fi\n"
               "\n"
               "installed=0\n"
               "if mv \"$new_app\" \"$old_app\" 2>/dev/null; then\n"
               "  installed=1\n"
               "elif /usr/bin/ditto \"$new_app\" \"$old_app\" 2>/dev/null; then\n"
               "  installed=1\n"
               "fi\n"
               "\n"
               "if [ \"$installed\" -eq 1 ]; then\n"
               "  rm -rf \"$backup\"\n"
               "  cleanup\n"
               "  /usr/bin/open -n \"$old_app\" >/dev/null 2>&1 || true\n"
               "  exit 0\n"
               "fi\n"
               "\n"
               "# install failed: remove any partial copy, then restore the backup\n"
               "rm -rf \"$old_app\" 2>/dev/null\n"
               "if [ ! -e \"$old_app\" ] && mv \"$backup\" \"$old_app\" 2>/dev/null; then\n"
               "  cleanup\n"
               "  reopen_old\n"
               "else\n"
               "  # rollback failed: keep the backup for manual recovery\n"
               "  cleanup\n"
               "fi\n"
               "exit 1\n";
    }

    inline MacUpdateEligibility macInPlaceUpdateEligibility (bool isStandalone,
                                                             bool hasAsset,
                                                             bool bundleExistsAndIsDirectory,
                                                             bool bundleHasAppExtension,
                                                             const juce::String& bundlePath,
                                                             bool parentWritable,
                                                             bool bundleWritable)
    {
        if (! isStandalone)
            return MacUpdateEligibility::notStandalone;
        if (! hasAsset)
            return MacUpdateEligibility::noAsset;
        if (! bundleExistsAndIsDirectory || ! bundleHasAppExtension)
            return MacUpdateEligibility::invalidBundle;
        if (isAppTranslocatedPath (bundlePath))
            return MacUpdateEligibility::translocated;
        if (! parentWritable || ! bundleWritable)
            return MacUpdateEligibility::notWritable;
        return MacUpdateEligibility::eligible;
    }

    //==============================================================================
    // Windows update mode & portable ZIP in-place update helpers.

    enum class WindowsUpdateMode
    {
        none,
        installer,
        portableZip
    };

    inline WindowsUpdateMode windowsUpdateMode (bool isStandalone,
                                                bool matchesInstalledApp,
                                                bool targetDirWritable,
                                                bool executableExists)
    {
        if (! isStandalone || ! executableExists)
            return WindowsUpdateMode::none;
        if (matchesInstalledApp)
            return WindowsUpdateMode::installer;
        if (targetDirWritable)
            return WindowsUpdateMode::portableZip;
        return WindowsUpdateMode::none;
    }

    inline juce::String quoteWindowsArg (const juce::String& arg)
    {
        juce::String out;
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

    inline constexpr auto windowsHelperModeInstaller = "installer";
    inline constexpr auto windowsHelperModePortable = "portable";

    inline juce::String windowsUpdateHelperCommandLine (const juce::String& powershellExe,
                                                        const juce::String& scriptPath,
                                                        const juce::String& mode,
                                                        juce::uint64 oldPid,
                                                        const juce::String& targetExe,
                                                        const juce::String& stageDir,
                                                        const juce::String& extractDir,
                                                        const juce::String& setupExe,
                                                        const juce::String& logPath)
    {
        juce::String cmd;
        cmd << quoteWindowsArg (powershellExe)
            << " -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass"
            << " -File " << quoteWindowsArg (scriptPath)
            << " -Mode " << quoteWindowsArg (mode)
            << " -OldPid " << juce::String (oldPid)
            << " -TargetExe " << quoteWindowsArg (targetExe)
            << " -StageDir " << quoteWindowsArg (stageDir);
        if (mode == windowsHelperModePortable)
            cmd << " -ExtractDir " << quoteWindowsArg (extractDir);
        else
            cmd << " -SetupExe " << quoteWindowsArg (setupExe);
        cmd << " -LogPath " << quoteWindowsArg (logPath);
        return cmd;
    }

    inline bool isNewerVersionThan (const juce::String& candidate, const juce::String& current)
    {
        const auto candidateTokens = juce::StringArray::fromTokens (candidate, ".", {});
        const auto currentTokens = juce::StringArray::fromTokens (current, ".", {});
        if (candidateTokens.isEmpty() || currentTokens.isEmpty())
            return false;

        const auto count = juce::jmax (candidateTokens.size(), currentTokens.size());
        if (count == 0)
            return false;

        for (int i = 0; i < count; ++i)
        {
            const auto candidateValue = i < candidateTokens.size() ? candidateTokens[i].getIntValue() : 0;
            const auto currentValue = i < currentTokens.size() ? currentTokens[i].getIntValue() : 0;
            if (candidateValue != currentValue)
                return candidateValue > currentValue;
        }
        return false;
    }

    inline bool isSafeRelativeZipEntryPath (const juce::String& entryPath)
    {
        if (entryPath.isEmpty())
            return false;

        const auto normalized = entryPath.replaceCharacter ('\\', '/');
        if (normalized.startsWithChar ('/') || normalized.containsChar (':'))
            return false;

        auto trimmed = normalized;
        while (trimmed.endsWithChar ('/'))
            trimmed = trimmed.dropLastCharacters (1);
        if (trimmed.isEmpty())
            return false;

        const auto segments = juce::StringArray::fromTokens (trimmed, "/", {});
        if (segments.isEmpty())
            return false;

        for (const auto& segment : segments)
        {
            if (segment.isEmpty())
                continue;

            // Windows strips trailing dots and spaces from path components,
            // so reject any component ending in them to block "..", "...",
            // ".. " and canonicalization bypasses.
            if (segment.endsWithChar ('.') || segment.endsWithChar (' '))
                return false;
        }

        return true;
    }

    inline bool isSafeZipEntry (const juce::String& filename,
                                bool isSymbolicLink,
                                juce::uint32 externalFileAttributes)
    {
        if (isSymbolicLink || ! isSafeRelativeZipEntryPath (filename))
            return false;

        // Upper 4 bits of externalFileAttributes hold the Unix S_IFMT file type
        // (bits 15..12 of st_mode shifted left by 16). Allow only unset/DOS (0x0),
        // directories (S_IFDIR = 0x4), and regular files (S_IFREG = 0x8); reject
        // symlinks (0xA) and special files (FIFOs, devices, sockets).
        const auto unixFileType = (externalFileAttributes >> 28) & 0xfu;
        return unixFileType == 0u || unixFileType == 0x4u || unixFileType == 0x8u;
    }

    inline bool isSafeZipEntry (const juce::ZipFile::ZipEntry* entry)
    {
        return entry != nullptr
            && isSafeZipEntry (entry->filename, entry->isSymbolicLink, entry->externalFileAttributes);
    }

    inline bool isPathStrictlyWithinDirectory (const std::filesystem::path& candidate,
                                               const std::filesystem::path& canonicalRoot)
    {
        auto rootIt = canonicalRoot.begin();
        auto candIt = candidate.begin();
        for (; rootIt != canonicalRoot.end(); ++rootIt, ++candIt)
        {
            if (candIt == candidate.end() || *candIt != *rootIt)
                return false;
        }
        return candIt != candidate.end();
    }

    inline bool auditExtractedDirectory (const std::filesystem::path& extractDir)
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        const auto rootStatus = fs::symlink_status (extractDir, ec);
        if (ec || ! fs::is_directory (rootStatus) || fs::is_symlink (rootStatus))
            return false;

        const auto canonicalRoot = fs::canonical (extractDir, ec);
        if (ec)
            return false;

        // Walk extractDir without following directory symlinks.
        fs::recursive_directory_iterator it (canonicalRoot, fs::directory_options::none, ec);
        if (ec)
            return false;

        const fs::recursive_directory_iterator end;
        while (it != end)
        {
            const auto& entryPath = it->path();
            const auto status = fs::symlink_status (entryPath, ec);
            if (ec)
                return false;

            if (fs::is_symlink (status)
                || (! fs::is_regular_file (status) && ! fs::is_directory (status)))
                return false;

            const auto canonicalEntry = fs::canonical (entryPath, ec);
            if (ec || ! isPathStrictlyWithinDirectory (canonicalEntry, canonicalRoot))
                return false;

            it.increment (ec);
            if (ec)
                return false;
        }

        return true;
    }

    inline bool auditExtractedDirectory (const juce::File& extractDir)
    {
       #if JUCE_WINDOWS
        return auditExtractedDirectory (std::filesystem::path (extractDir.getFullPathName().toWideCharPointer()));
       #else
        return auditExtractedDirectory (std::filesystem::path (extractDir.getFullPathName().toRawUTF8()));
       #endif
    }

    // The Windows in-place update PowerShell helper script. It handles both
    // the installed (Inno Setup) path and the portable ZIP path. All paths are
    // passed via CreateProcessW named parameters so arbitrary Unicode paths
    // (including spaces, brackets, and non-ASCII characters) are never
    // interpolated into script text. Pure ASCII, LF line endings.
    inline const char* windowsUpdateHelperScript()
    {
        return "param(\n"
               "    [Parameter(Mandatory = $true)][ValidateSet('installer', 'portable')][string]$Mode,\n"
               "    [Parameter(Mandatory = $true)][int]$OldPid,\n"
               "    [Parameter(Mandatory = $true)][string]$TargetExe,\n"
               "    [Parameter(Mandatory = $true)][string]$StageDir,\n"
               "    [string]$ExtractDir = '',\n"
               "    [string]$SetupExe = '',\n"
               "    [string]$LogPath = ''\n"
               ")\n"
               "\n"
               "$ErrorActionPreference = 'Stop'\n"
               "\n"
               "if ([string]::IsNullOrEmpty($LogPath)) {\n"
               "    if ($env:LOCALAPPDATA) {\n"
               "        $LogPath = Join-Path $env:LOCALAPPDATA 'SonoRoom\\update.log'\n"
               "    } else {\n"
               "        $LogPath = Join-Path $env:TEMP 'SonoRoom-update.log'\n"
               "    }\n"
               "}\n"
               "\n"
               "function Write-Log {\n"
               "    param([string]$Message)\n"
               "    try {\n"
               "        $logDir = Split-Path -LiteralPath $LogPath -Parent\n"
               "        if ($logDir -and -not (Test-Path -LiteralPath $logDir -PathType Container)) {\n"
               "            [System.IO.Directory]::CreateDirectory($logDir) | Out-Null\n"
               "        }\n"
               "        $stamp = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')\n"
               "        $line = $stamp + ' [' + $PID + '] ' + $Message\n"
               "        Add-Content -LiteralPath $LogPath -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue\n"
               "    } catch {}\n"
               "}\n"
               "\n"
               "function Remove-StageDir {\n"
               "    try {\n"
               "        if (Test-Path -LiteralPath $StageDir) {\n"
               "            for ($i = 0; $i -lt 10; $i++) {\n"
               "                try {\n"
               "                    Remove-Item -LiteralPath $StageDir -Recurse -Force -ErrorAction Stop\n"
               "                    break\n"
               "                } catch {\n"
               "                    Start-Sleep -Milliseconds 250\n"
               "                }\n"
               "            }\n"
               "        }\n"
               "        if (Test-Path -LiteralPath $StageDir) {\n"
               "            Write-Log ('Could not remove staging folder: ' + $StageDir)\n"
               "        } else {\n"
               "            Write-Log ('Removed staging folder: ' + $StageDir)\n"
               "        }\n"
               "    } catch {\n"
               "        Write-Log ('Cleanup failed: ' + $_.Exception.Message)\n"
               "    }\n"
               "}\n"
               "\n"
               "function Launch-Target {\n"
               "    try {\n"
               "        if (Test-Path -LiteralPath $TargetExe -PathType Leaf) {\n"
               "            $dir = Split-Path -LiteralPath $TargetExe -Parent\n"
               "            $reopenInfo = New-Object System.Diagnostics.ProcessStartInfo\n"
               "            $reopenInfo.FileName = $TargetExe\n"
               "            $reopenInfo.WorkingDirectory = $dir\n"
               "            $reopenInfo.UseShellExecute = $false\n"
               "            [System.Diagnostics.Process]::Start($reopenInfo) | Out-Null\n"
               "            Write-Log ('Relaunched: ' + $TargetExe)\n"
               "        } else {\n"
               "            Write-Log ('Cannot relaunch; missing executable: ' + $TargetExe)\n"
               "        }\n"
               "    } catch {\n"
               "        Write-Log ('Relaunch failed: ' + $_.Exception.Message)\n"
               "    }\n"
               "}\n"
               "\n"
               "function Wait-ForOldProcess {\n"
               "    $deadline = (Get-Date).AddSeconds(30)\n"
               "    while ((Get-Date) -lt $deadline) {\n"
               "        if (-not (Get-Process -Id $OldPid -ErrorAction SilentlyContinue)) {\n"
               "            return $true\n"
               "        }\n"
               "        Start-Sleep -Milliseconds 150\n"
               "    }\n"
               "    return -not (Get-Process -Id $OldPid -ErrorAction SilentlyContinue)\n"
               "}\n"
               "\n"
               "function Copy-WithRetry {\n"
               "    param([string]$Source, [string]$Destination)\n"
               "    for ($i = 0; $i -lt 10; $i++) {\n"
               "        try {\n"
               "            Copy-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop\n"
               "            return\n"
               "        } catch {\n"
               "            if ($i -eq 9) {\n"
               "                throw\n"
               "            }\n"
               "            Start-Sleep -Milliseconds 250\n"
               "        }\n"
               "    }\n"
               "}\n"
               "\n"
               "function Move-WithRetry {\n"
               "    param([string]$Source, [string]$Destination)\n"
               "    for ($i = 0; $i -lt 20; $i++) {\n"
               "        try {\n"
               "            Move-Item -LiteralPath $Source -Destination $Destination -Force -ErrorAction Stop\n"
               "            return\n"
               "        } catch {\n"
               "            if ($i -eq 19) {\n"
               "                throw\n"
               "            }\n"
               "            Start-Sleep -Milliseconds 250\n"
               "        }\n"
               "    }\n"
               "}\n"
               "\n"
               "function Copy-TreeMerge {\n"
               "    param([string]$SourceDir, [string]$DestinationDir)\n"
               "    if (-not (Test-Path -LiteralPath $DestinationDir -PathType Container)) {\n"
               "        [System.IO.Directory]::CreateDirectory($DestinationDir) | Out-Null\n"
               "    }\n"
               "    foreach ($child in @(Get-ChildItem -LiteralPath $SourceDir -Force)) {\n"
               "        $dest = Join-Path $DestinationDir $child.Name\n"
               "        if ($child.PSIsContainer) {\n"
               "            Copy-TreeMerge -SourceDir $child.FullName -DestinationDir $dest\n"
               "        } else {\n"
               "            try {\n"
               "                Copy-WithRetry -Source $child.FullName -Destination $dest\n"
               "            } catch {\n"
               "                Write-Log ('Could not copy ' + $child.FullName + ': ' + $_.Exception.Message)\n"
               "            }\n"
               "        }\n"
               "    }\n"
               "}\n"
               "\n"
               "Write-Log ('Starting update helper. Mode=' + $Mode + ' OldPid=' + $OldPid + ' TargetExe=' + $TargetExe)\n"
               "\n"
               "$oldExited = Wait-ForOldProcess\n"
               "if (-not $oldExited) {\n"
               "    Write-Log 'Timed out waiting for old SonoRoom process to exit'\n"
               "    Remove-StageDir\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "# Allow file handles and the single-instance mutex to be released.\n"
               "Start-Sleep -Milliseconds 750\n"
               "\n"
               "if ($Mode -eq 'installer') {\n"
               "    try {\n"
               "        if (-not (Test-Path -LiteralPath $SetupExe -PathType Leaf)) {\n"
               "            Write-Log ('Missing installer: ' + $SetupExe)\n"
               "            Remove-StageDir\n"
               "            Launch-Target\n"
               "            exit 1\n"
               "        }\n"
               "        $logDir = Split-Path -LiteralPath $LogPath -Parent\n"
               "        if ([string]::IsNullOrEmpty($logDir)) {\n"
               "            $logDir = $env:TEMP\n"
               "        }\n"
               "        if (-not (Test-Path -LiteralPath $logDir -PathType Container)) {\n"
               "            [System.IO.Directory]::CreateDirectory($logDir) | Out-Null\n"
               "        }\n"
               "        $setupLog = Join-Path $logDir ('installer-' + (Get-Date).ToString('yyyyMMdd-HHmmss') + '.log')\n"
               "        $arguments = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /LOG=\"' + $setupLog + '\"'\n"
               "        Write-Log ('Running installer: ' + $SetupExe)\n"
               "        Write-Log ('Installer arguments: ' + $arguments)\n"
               "        $psi = New-Object System.Diagnostics.ProcessStartInfo\n"
               "        $psi.FileName = $SetupExe\n"
               "        $psi.Arguments = $arguments\n"
               "        $psi.UseShellExecute = $false\n"
               "        $psi.CreateNoWindow = $true\n"
               "        $workingDir = $env:TEMP\n"
               "        if ([string]::IsNullOrEmpty($workingDir) -or -not (Test-Path -LiteralPath $workingDir -PathType Container)) {\n"
               "            $workingDir = Split-Path -LiteralPath $TargetExe -Parent\n"
               "        }\n"
               "        $psi.WorkingDirectory = $workingDir\n"
               "        $setupProcess = [System.Diagnostics.Process]::Start($psi)\n"
               "        if ($null -eq $setupProcess) {\n"
               "            Write-Log 'Installer process did not start'\n"
               "            Remove-StageDir\n"
               "            Launch-Target\n"
               "            exit 1\n"
               "        }\n"
               "        if (-not $setupProcess.WaitForExit(300000)) {\n"
               "            Write-Log 'Installer timed out; terminating it'\n"
               "            try {\n"
               "                $setupProcess.Kill()\n"
               "            } catch {}\n"
               "            Start-Sleep -Milliseconds 1000\n"
               "            Remove-StageDir\n"
               "            Launch-Target\n"
               "            exit 1\n"
               "        }\n"
               "        $setupExit = $setupProcess.ExitCode\n"
               "        Write-Log ('Installer exited with code ' + $setupExit)\n"
               "        if ($setupExit -eq 0) {\n"
               "            if (Test-Path -LiteralPath $TargetExe -PathType Leaf) {\n"
               "                Remove-StageDir\n"
               "                Launch-Target\n"
               "                exit 0\n"
               "            }\n"
               "            Write-Log ('Installer reported success but executable is missing: ' + $TargetExe)\n"
               "        }\n"
               "    } catch {\n"
               "        Write-Log ('Installer failed: ' + $_.Exception.Message)\n"
               "    }\n"
               "    Remove-StageDir\n"
               "    Launch-Target\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$newExe = Join-Path $ExtractDir 'SonoRoom.exe'\n"
               "if (-not (Test-Path -LiteralPath $newExe -PathType Leaf)) {\n"
               "    Write-Log ('Missing extracted executable: ' + $newExe)\n"
               "    Remove-StageDir\n"
               "    Launch-Target\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$targetDir = Split-Path -LiteralPath $TargetExe -Parent\n"
               "$backupExe = \"$TargetExe.old.$PID\"\n"
               "$stagedExe = \"$TargetExe.new.$PID\"\n"
               "\n"
               "try {\n"
               "    Copy-WithRetry -Source $newExe -Destination $stagedExe\n"
               "} catch {\n"
               "    Write-Log ('Could not stage new executable: ' + $_.Exception.Message)\n"
               "    Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "    Remove-StageDir\n"
               "    Launch-Target\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "try {\n"
               "    Move-WithRetry -Source $TargetExe -Destination $backupExe\n"
               "} catch {\n"
               "    Write-Log ('Could not move old executable aside: ' + $_.Exception.Message)\n"
               "    Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "    Remove-StageDir\n"
               "    Launch-Target\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$installed = $false\n"
               "try {\n"
               "    Move-WithRetry -Source $stagedExe -Destination $TargetExe\n"
               "    $installed = $true\n"
               "} catch {\n"
               "    Write-Log ('Could not install new executable: ' + $_.Exception.Message)\n"
               "}\n"
               "\n"
               "if ($installed) {\n"
               "    try {\n"
               "        foreach ($item in @(Get-ChildItem -LiteralPath $ExtractDir -Force)) {\n"
               "            if ($item.Name -ieq 'SonoRoom.exe') {\n"
               "                continue\n"
               "            }\n"
               "            $dest = Join-Path $targetDir $item.Name\n"
               "            if ($item.PSIsContainer) {\n"
               "                Copy-TreeMerge -SourceDir $item.FullName -DestinationDir $dest\n"
               "            } else {\n"
               "                try {\n"
               "                    Copy-WithRetry -Source $item.FullName -Destination $dest\n"
               "                } catch {\n"
               "                    Write-Log ('Could not copy ' + $item.FullName + ': ' + $_.Exception.Message)\n"
               "                }\n"
               "            }\n"
               "        }\n"
               "    } catch {\n"
               "        Write-Log ('Payload copy failed: ' + $_.Exception.Message)\n"
               "    }\n"
               "    Remove-Item -LiteralPath $backupExe -Force -ErrorAction SilentlyContinue\n"
               "    Remove-StageDir\n"
               "    Start-Sleep -Milliseconds 250\n"
               "    Launch-Target\n"
               "    exit 0\n"
               "}\n"
               "\n"
               "Write-Log 'Rolling back'\n"
               "Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "Remove-Item -LiteralPath $TargetExe -Force -ErrorAction SilentlyContinue\n"
               "if ((-not (Test-Path -LiteralPath $TargetExe)) -and (Test-Path -LiteralPath $backupExe)) {\n"
               "    try {\n"
               "        Move-WithRetry -Source $backupExe -Destination $TargetExe\n"
               "        Write-Log 'Restored original executable'\n"
               "    } catch {\n"
               "        Write-Log ('Rollback failed; backup kept at ' + $backupExe + ': ' + $_.Exception.Message)\n"
               "    }\n"
               "}\n"
               "Remove-StageDir\n"
               "Launch-Target\n"
               "exit 1\n";
    }
}
