#pragma once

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

    inline bool isSafeRelativeZipEntryPath (const juce::String& entryPath)
    {
        if (entryPath.isEmpty())
            return false;

        const auto normalized = entryPath.replaceCharacter ('\\', '/');
        if (normalized.startsWithChar ('/') || normalized.containsChar (':'))
            return false;

        const auto segments = juce::StringArray::fromTokens (normalized, "/", {});
        for (const auto& segment : segments)
            if (segment == "..")
                return false;

        return true;
    }

    // The Windows portable ZIP in-place update PowerShell helper script.
    // All paths are passed via CreateProcessW named parameters so arbitrary
    // Unicode paths (including spaces, brackets, and non-ASCII characters)
    // are never interpolated into script text. Pure ASCII, LF line endings.
    inline const char* windowsPortableUpdateHelperScript()
    {
        return "param(\n"
               "    [Parameter(Mandatory = $true)][int]$OldPid,\n"
               "    [Parameter(Mandatory = $true)][string]$TargetExe,\n"
               "    [Parameter(Mandatory = $true)][string]$ExtractDir,\n"
               "    [Parameter(Mandatory = $true)][string]$StageDir\n"
               ")\n"
               "\n"
               "$ErrorActionPreference = 'Stop'\n"
               "\n"
               "function Cleanup {\n"
               "    try {\n"
               "        if (Test-Path -LiteralPath $StageDir) {\n"
               "            Remove-Item -LiteralPath $StageDir -Recurse -Force -ErrorAction SilentlyContinue\n"
               "        }\n"
               "    } catch {}\n"
               "}\n"
               "\n"
               "function Reopen-Old {\n"
               "    try {\n"
               "        if (Test-Path -LiteralPath $TargetExe) {\n"
               "            $dir = Split-Path -LiteralPath $TargetExe -Parent\n"
               "            Start-Process -FilePath $TargetExe -WorkingDirectory $dir | Out-Null\n"
               "        }\n"
               "    } catch {}\n"
               "}\n"
               "\n"
               "$deadline = (Get-Date).AddSeconds(30)\n"
               "while ((Get-Date) -lt $deadline) {\n"
               "    if (-not (Get-Process -Id $OldPid -ErrorAction SilentlyContinue)) {\n"
               "        break\n"
               "    }\n"
               "    Start-Sleep -Milliseconds 150\n"
               "}\n"
               "\n"
               "if (Get-Process -Id $OldPid -ErrorAction SilentlyContinue) {\n"
               "    Cleanup\n"
               "    Reopen-Old\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "Start-Sleep -Milliseconds 250\n"
               "\n"
               "$newExe = Join-Path $ExtractDir 'SonoRoom.exe'\n"
               "if (-not (Test-Path -LiteralPath $newExe -PathType Leaf)) {\n"
               "    Cleanup\n"
               "    Reopen-Old\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$targetDir = Split-Path -LiteralPath $TargetExe -Parent\n"
               "$backupExe = \"$TargetExe.old.$PID\"\n"
               "$stagedExe = \"$TargetExe.new.$PID\"\n"
               "\n"
               "try {\n"
               "    Copy-Item -LiteralPath $newExe -Destination $stagedExe -Force\n"
               "} catch {\n"
               "    Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "    Cleanup\n"
               "    Reopen-Old\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$movedOld = $false\n"
               "for ($i = 0; $i -lt 20; $i++) {\n"
               "    try {\n"
               "        Move-Item -LiteralPath $TargetExe -Destination $backupExe -Force\n"
               "        $movedOld = $true\n"
               "        break\n"
               "    } catch {\n"
               "        Start-Sleep -Milliseconds 250\n"
               "    }\n"
               "}\n"
               "\n"
               "if (-not $movedOld) {\n"
               "    Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "    Cleanup\n"
               "    Reopen-Old\n"
               "    exit 1\n"
               "}\n"
               "\n"
               "$installed = $false\n"
               "try {\n"
               "    Move-Item -LiteralPath $stagedExe -Destination $TargetExe -Force\n"
               "    $installed = $true\n"
               "} catch {\n"
               "    $installed = $false\n"
               "}\n"
               "\n"
               "if ($installed) {\n"
               "    try {\n"
               "        Get-ChildItem -LiteralPath $ExtractDir -Force | Where-Object {\n"
               "            $_.Name -ine 'SonoRoom.exe'\n"
               "        } | ForEach-Object {\n"
               "            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $targetDir $_.Name) -Recurse -Force -ErrorAction SilentlyContinue\n"
               "        }\n"
               "    } catch {}\n"
               "\n"
               "    Remove-Item -LiteralPath $backupExe -Force -ErrorAction SilentlyContinue\n"
               "    Cleanup\n"
               "    try {\n"
               "        Start-Process -FilePath $TargetExe -WorkingDirectory $targetDir | Out-Null\n"
               "    } catch {}\n"
               "    exit 0\n"
               "}\n"
               "\n"
               "Remove-Item -LiteralPath $stagedExe -Force -ErrorAction SilentlyContinue\n"
               "Remove-Item -LiteralPath $TargetExe -Force -ErrorAction SilentlyContinue\n"
               "if ((-not (Test-Path -LiteralPath $TargetExe)) -and (Test-Path -LiteralPath $backupExe)) {\n"
               "    try {\n"
               "        Move-Item -LiteralPath $backupExe -Destination $TargetExe -Force\n"
               "        Cleanup\n"
               "        Reopen-Old\n"
               "        exit 1\n"
               "    } catch {}\n"
               "}\n"
               "\n"
               "Cleanup\n"
               "exit 1\n";
    }
}
