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

    //==============================================================================
    // macOS installer asset: API digest for SonoRoom-mac.zip
    {
        const String macDownload = "https://github.com/arWai-CW/SonoRoom/releases/download/v1.2.3/SonoRoom-mac.zip";
        Response macApi;
        macApi.status = 200;
        macApi.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-mac.zip","digest":"sha256:)"
            + digest + R"("},{"name":"SonoRoom-windows-x64-setup.exe","digest":"sha256:)" + digest + "\"}]}";

        requests = 0;
        auto macResult = latest ([&] (const String& url, bool, int) {
            ++requests;
            return url == String (api) + "latest" ? macApi : Response {};
        }, true, macInstallerName);
        ok &= check (macResult.release.version == "1.2.3" && macResult.release.digest == digest
                     && assetUrl (macResult.release.version, macInstallerName) == macDownload,
                     "mac zip digest parsed from API assets");
    }

    // macOS sidecar fallback when the API carries no digest
    {
        const String macDownload = "https://github.com/arWai-CW/SonoRoom/releases/download/v1.2.3/SonoRoom-mac.zip";
        Response noDigestApi;
        noDigestApi.status = 200;
        noDigestApi.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-mac.zip"}]})";
        Response macChecksum;
        macChecksum.status = 200;
        macChecksum.body = digest + "\n";

        int macRequests = 0;
        auto macResult = latest ([&] (const String& url, bool, int) {
            ++macRequests;
            if (url == String (api) + "latest")
                return noDigestApi;
            ok &= check (url == macDownload + ".sha256", "mac sidecar checksum url");
            return macChecksum;
        }, true, macInstallerName);
        ok &= check (macResult.release.digest == digest && macRequests == 2,
                     "mac sidecar sha256 used when API digest missing");

        // a windows asset must never be picked when asking for the mac asset
        Response mixedApi;
        mixedApi.status = 200;
        mixedApi.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-windows-x64-setup.exe","digest":"sha256:)"
            + digest + "\"}]}";
        Response notFound;
        notFound.status = 404;
        macRequests = 0;
        macResult = latest ([&] (const String& url, bool, int) {
            ++macRequests;
            return url == String (api) + "latest" ? mixedApi : notFound;
        }, true, macInstallerName);
        ok &= check (macResult.release.digest.isEmpty() && macRequests == 2,
                     "windows asset is not accepted as a mac installer candidate");
    }

    // asset names are not confused across platforms
    ok &= check (String (windowsInstallerName) != String (macInstallerName), "platform installer names differ");

    //==============================================================================
    // macOS in-place update preflight (pure logic)
    {
        using ME = MacUpdateEligibility;
        const String normalPath = "/Applications/SonoRoom.app";

        ok &= check (! isAppTranslocatedPath (normalPath), "regular path is not translocated");
        ok &= check (isAppTranslocatedPath ("/private/var/folders/ab/cd/AppTranslocation/DEADBEEF/d/SonoRoom.app"),
                     "translocated path detected");
        ok &= check (hasAppBundleExtension ("SonoRoom.app") && hasAppBundleExtension ("sonoroom.APP")
                     && ! hasAppBundleExtension ("SonoRoom") && ! hasAppBundleExtension ("SonoRoom.appx"),
                     "app bundle extension check");

        const auto eligible = macInPlaceUpdateEligibility (true, true, true, true, normalPath, true, true);
        ok &= check (eligible == ME::eligible, "ideal preflight is eligible");
        ok &= check (macInPlaceUpdateEligibility (false, true, true, true, normalPath, true, true) == ME::notStandalone,
                     "plugin mode never updates in place");
        ok &= check (macInPlaceUpdateEligibility (true, false, true, true, normalPath, true, true) == ME::noAsset,
                     "missing asset blocks in-place update");
        ok &= check (macInPlaceUpdateEligibility (true, true, false, true, normalPath, true, true) == ME::invalidBundle,
                     "missing bundle blocks in-place update");
        ok &= check (macInPlaceUpdateEligibility (true, true, true, false, normalPath, true, true) == ME::invalidBundle,
                     "non-app bundle blocks in-place update");
        ok &= check (macInPlaceUpdateEligibility (true, true, true, true,
                                                  "/private/var/folders/x/y/AppTranslocation/Z/d/SonoRoom.app", true, true)
                         == ME::translocated,
                     "translocated app blocks in-place update");
        ok &= check (macInPlaceUpdateEligibility (true, true, true, true, normalPath, false, true) == ME::notWritable,
                     "unwritable parent blocks in-place update");
        ok &= check (macInPlaceUpdateEligibility (true, true, true, true, normalPath, true, false) == ME::notWritable,
                     "unwritable bundle blocks in-place update");
    }

    //==============================================================================
    // macOS in-place update helper script encoding (regression guard: the
    // script must be written to disk as raw UTF-8/ASCII bytes — never UTF-16 —
    // or /bin/sh cannot execute it and the update silently fails)
    {
        const char* script = macUpdateHelperScript();
        const size_t length = strlen (script);
        const String scriptText = String::fromUTF8 (script, (int) length);

        ok &= check (scriptText.isNotEmpty() && (size_t) scriptText.getNumBytesAsUTF8() == length,
                     "helper script is valid UTF-8 with no truncation");
        ok &= check (scriptText.startsWith ("#!/bin/sh\n"), "helper script starts with the sh shebang");
        ok &= check (! scriptText.containsChar ('\0'), "helper script contains no NUL bytes");
        ok &= check (! scriptText.containsChar ('\r'), "helper script uses LF line endings only");
        ok &= check (scriptText.endsWith ("\n"), "helper script ends with a newline");

        bool asciiOnly = true;
        for (size_t i = 0; i < length; ++i)
            if ((unsigned char) script[i] > 0x7f)
                asciiOnly = false;
        ok &= check (asciiOnly, "helper script is pure ASCII (no locale-dependent bytes)");

        ok &= check (scriptText.contains ("rm -rf \"$old_app\""), "helper removes partial copies before rollback");
        ok &= check (scriptText.contains ("reopen_old"), "helper reopens the old app after failure");
    }

    //==============================================================================
    // Windows portable ZIP asset: API digest, sidecar fallback, mode & helper script
    {
        const String winZipDownload = "https://github.com/arWai-CW/SonoRoom/releases/download/v1.2.3/SonoRoom-windows-x64.zip";
        Response winZipApi;
        winZipApi.status = 200;
        winZipApi.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-windows-x64-setup.exe","digest":"sha256:)"
            + String::repeatedString ("cd", 32)
            + R"("},{"name":"SonoRoom-windows-x64.zip","digest":"sha256:)" + digest + "\"}]}";

        auto winZipResult = latest ([&] (const String& url, bool, int) {
            return url == String (api) + "latest" ? winZipApi : Response {};
        }, true, windowsPortableName);
        ok &= check (winZipResult.release.version == "1.2.3" && winZipResult.release.digest == digest
                     && assetUrl (winZipResult.release.version, windowsPortableName) == winZipDownload,
                     "windows portable zip digest parsed from API assets");

        Response noDigestApi;
        noDigestApi.status = 200;
        noDigestApi.body = R"({"tag_name":"v1.2.3","body":"notes","assets":[{"name":"SonoRoom-windows-x64.zip"}]})";
        Response zipChecksum;
        zipChecksum.status = 200;
        zipChecksum.body = digest + "\n";

        int zipRequests = 0;
        winZipResult = latest ([&] (const String& url, bool, int) {
            ++zipRequests;
            if (url == String (api) + "latest")
                return noDigestApi;
            ok &= check (url == winZipDownload + ".sha256", "windows portable zip sidecar checksum url");
            return zipChecksum;
        }, true, windowsPortableName);
        ok &= check (winZipResult.release.digest == digest && zipRequests == 2,
                     "windows portable zip sidecar sha256 used when API digest missing");

        ok &= check (String (windowsPortableName) != String (windowsInstallerName)
                     && String (windowsPortableName) != String (macInstallerName),
                     "windows portable zip name is distinct from installer and mac zip");

        using WM = WindowsUpdateMode;
        ok &= check (windowsUpdateMode (true, true, false, true) == WM::installer,
                     "installed path chooses installer mode");
        ok &= check (windowsUpdateMode (true, false, true, true) == WM::portableZip,
                     "writable non-installed path chooses portableZip mode");
        ok &= check (windowsUpdateMode (true, false, false, true) == WM::none,
                     "unwritable non-installed path disables in-place update");
        ok &= check (windowsUpdateMode (false, true, true, true) == WM::none,
                     "non-standalone never updates in place on Windows");
        ok &= check (windowsUpdateMode (true, false, true, false) == WM::none,
                     "missing executable disables in-place update");

        ok &= check (isSafeRelativeZipEntryPath ("SonoRoom.exe")
                     && isSafeRelativeZipEntryPath ("LICENSE.txt")
                     && isSafeRelativeZipEntryPath ("sub/file.dll"),
                     "safe relative zip paths accepted");
        ok &= check (! isSafeRelativeZipEntryPath ("")
                     && ! isSafeRelativeZipEntryPath ("../SonoRoom.exe")
                     && ! isSafeRelativeZipEntryPath ("sub/../../evil.exe")
                     && ! isSafeRelativeZipEntryPath ("/abs/path.exe")
                     && ! isSafeRelativeZipEntryPath ("\\abs\\path.exe")
                     && ! isSafeRelativeZipEntryPath ("C:\\Windows\\evil.exe")
                     && ! isSafeRelativeZipEntryPath (".")
                     && ! isSafeRelativeZipEntryPath ("..")
                     && ! isSafeRelativeZipEntryPath ("obs-plugin/..")
                     && ! isSafeRelativeZipEntryPath ("obs-plugin/. ")
                     && ! isSafeRelativeZipEntryPath ("foo./bar"),
                     "unsafe zip entry paths rejected");
        ok &= check (isSafeRelativeZipEntryPath ("obs-plugin/")
                     && isSafeRelativeZipEntryPath ("obs-plugin\\data\\locale\\zh_TW.ini"),
                     "directories and slash variants are accepted");

        const char* psScript = windowsUpdateHelperScript();
        const size_t psLen = strlen (psScript);
        const String psText = String::fromUTF8 (psScript, (int) psLen);

        ok &= check (psText.isNotEmpty() && (size_t) psText.getNumBytesAsUTF8() == psLen,
                     "windows helper script is valid UTF-8 with no truncation");
        ok &= check (! psText.containsChar ('\0') && ! psText.containsChar ('\r') && psText.endsWith ("\n"),
                     "windows helper script has clean LF line endings");

        bool psAsciiOnly = true;
        for (size_t i = 0; i < psLen; ++i)
            if ((unsigned char) psScript[i] > 0x7f)
                psAsciiOnly = false;
        ok &= check (psAsciiOnly, "windows helper script is pure ASCII");

        ok &= check (psText.contains ("-LiteralPath"), "windows helper uses -LiteralPath for bracket/unicode safety");
        ok &= check (psText.contains ("SonoRoom.exe"), "windows helper validates SonoRoom.exe");
        ok &= check (psText.contains ("function Launch-Target")
                     && ! psText.contains ("Reopen-Old"),
                     "windows helper uses Launch-Target to relaunch the target app");
        const int launchPos = psText.indexOf ("function Launch-Target");
        const int waitPos = psText.indexOf ("function Wait-ForOldProcess");
        ok &= check (launchPos >= 0 && waitPos > launchPos
                     && ! psText.substring (launchPos, waitPos).contains ("Get-Process"),
                     "relaunch does not re-check a potentially recycled old PID");
        ok &= check (psText.contains ("Move-WithRetry -Source $backupExe -Destination $TargetExe")
                     && psText.contains ("Move-Item -LiteralPath $Source -Destination $Destination -Force"),
                     "windows helper restores backup on rollback");

        // Unified helper: installer mode waits for the old process, runs Inno
        // Setup with a log file, checks the exit code, and relaunches safely.
        ok &= check (psText.contains ("ValidateSet('installer', 'portable')"),
                     "windows helper supports installer and portable modes");
        ok &= check (psText.contains ("Wait-ForOldProcess") && psText.contains ("Start-Sleep -Milliseconds 750"),
                     "windows helper waits for old process exit plus settle window");
        const int timeoutPos = psText.indexOf ("if (-not $oldExited)");
        const int settlePos = psText.indexOf ("Start-Sleep -Milliseconds 750");
        ok &= check (timeoutPos >= 0 && settlePos > timeoutPos
                     && ! psText.substring (timeoutPos, settlePos).contains ("Launch-Target")
                     && psText.substring (timeoutPos, settlePos).contains ("Remove-StageDir"),
                     "old process timeout exits without attempting relaunch");
        ok &= check (psText.contains ("Remove-StageDir") && psText.contains ("Write-Log")
                     && psText.contains ("update.log"),
                     "windows helper cleans staging and writes persistent logs");
        ok &= check (psText.contains ("/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /LOG="),
                     "installer mode passes the required Inno Setup silent flags and log path");
        ok &= check (psText.contains ("WaitForExit(300000)") && psText.contains ("ExitCode")
                     && psText.contains ("installer-"),
                     "installer mode waits with timeout and checks installer exit code");
        ok &= check (psText.contains ("if ([string]::IsNullOrEmpty($logDir))")
                     && psText.contains ("$logDir = $env:TEMP")
                     && psText.contains ("(Get-Date).ToString('yyyyMMdd-HHmmss')"),
                     "installer helper guards empty log directory and uses compact timestamp");
        ok &= check (psText.contains ("$workingDir = $env:TEMP")
                     && psText.contains ("$psi.WorkingDirectory = $workingDir")
                     && ! psText.contains ("Split-Path -LiteralPath $SetupExe -Parent"),
                     "installer working directory does not live inside staging folder");
        ok &= check (psText.contains ("Copy-TreeMerge") && psText.contains ("Copy-WithRetry")
                     && psText.contains ("Move-WithRetry"),
                     "windows helper retries file operations and merges directories");
        ok &= check (psText.contains ("if ($item.Name -ieq 'SonoRoom.exe')"),
                     "portable helper skips the main executable during payload merge");
        ok &= check (! psText.contains ("-Destination (Join-Path $targetDir $_.Name) -Recurse"),
                     "portable helper no longer nests existing directories");
        ok &= check (psText.contains ("Copy-Item -LiteralPath $Source -Destination $Destination -Force")
                     && psText.contains ("Get-ChildItem -LiteralPath") ,
                     "directory merge uses literal paths and file-level copy");
        ok &= check (psText.contains ("if ($setupExit -eq 0)")
                     && psText.contains ("Launch-Target\n                exit 0"),
                     "installer success relaunches the app exactly once");
        ok &= check (psText.contains ("Installer timed out; terminating it") && psText.contains ("Kill()"),
                     "installer timeout is killed and diagnosed");
        ok &= check (psText.contains ("Rolling back") && psText.contains ("Restored original executable")
                     && psText.contains ("Rollback failed"),
                     "portable helper rolls back and diagnoses restore failures");
        ok &= check (psText.contains ("'SonoRoom\\update.log'") && psText.contains ("'SonoRoom-update.log'")
                     && psText.contains ("$env:LOCALAPPDATA"),
                     "windows helper defaults logs to LOCALAPPDATA or TEMP");
        ok &= check (psText.contains ("$reopenInfo.UseShellExecute = $false"),
                     "windows helper relaunches target executable by literal path");
    }

    //==============================================================================
    // Windows helper command line quoting (pure logic)
    {
        ok &= check (quoteWindowsArg ("C:\\Program Files\\SonoRoom\\")
                         == "\"C:\\Program Files\\SonoRoom\\\\\"",
                     "windows arg quoting doubles trailing backslashes");
        ok &= check (quoteWindowsArg ("a\"b") == "\"a\\\"b\"",
                     "windows arg quoting escapes embedded quotes");
        const auto unicodePath = String::fromUTF8 ("C:\\Users\\\xE6\xB8\xAC\xE8\xA9\xA6 [x]\\SonoRoom\\");
        const auto quotedUnicode = quoteWindowsArg (unicodePath);
        ok &= check (quotedUnicode.startsWithChar ('"') && quotedUnicode.endsWithChar ('"')
                     && quotedUnicode.contains ("[x]") && quotedUnicode.endsWith ("\\\\\""),
                     "windows arg quoting preserves brackets, unicode and trailing backslashes");

        const auto installerCmd = windowsUpdateHelperCommandLine (
            "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe",
            "C:\\Temp\\Stage [1]\\helper.ps1", windowsHelperModeInstaller, 4321,
            "C:\\Users\\A B\\AppData\\Local\\Programs\\SonoRoom\\SonoRoom.exe",
            "C:\\Temp\\Stage [1]", {}, "C:\\Temp\\Stage [1]\\SonoRoom-windows-x64-setup.exe",
            "C:\\Users\\A B\\AppData\\Local\\SonoRoom\\update.log");
        ok &= check (installerCmd.contains ("-Mode \"installer\"") && installerCmd.contains ("-OldPid 4321")
                     && installerCmd.contains ("-SetupExe \"C:\\Temp\\Stage [1]\\SonoRoom-windows-x64-setup.exe\"")
                     && ! installerCmd.contains ("-ExtractDir")
                     && installerCmd.contains ("-LogPath \"C:\\Users\\A B\\AppData\\Local\\SonoRoom\\update.log\""),
                     "installer helper command line passes setup exe and log path");

        const auto portableCmd = windowsUpdateHelperCommandLine (
            "powershell.exe", "C:\\Temp\\helper.ps1", windowsHelperModePortable, 99,
            "D:\\Apps [v2]\\SonoRoom\\SonoRoom.exe", "C:\\Temp\\stage",
            "C:\\Temp\\stage\\extracted", {}, "C:\\Temp\\update.log");
        ok &= check (portableCmd.contains ("-Mode \"portable\"")
                     && portableCmd.contains ("-ExtractDir \"C:\\Temp\\stage\\extracted\"")
                     && ! portableCmd.contains ("-SetupExe"),
                     "portable helper command line passes extract dir only");
        ok &= check (installerCmd.contains ("-NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File "),
                     "helper command line uses non-interactive hidden PowerShell");
    }

    //==============================================================================
    // Version comparison (regression guard for stale re-prompt bugs)
    {
        ok &= check (! isNewerVersionThan ("1.17.0", "1.17.0"), "equal versions are not newer");
        ok &= check (! isNewerVersionThan ("1.16.1", "1.17.0"), "older patch is not newer");
        ok &= check (! isNewerVersionThan ("1.17", "1.17.0"), "missing trailing component equals zero");
        ok &= check (isNewerVersionThan ("1.17.1", "1.17.0"), "newer patch is newer");
        ok &= check (isNewerVersionThan ("1.18.0", "1.17.9"), "newer minor is newer");
        ok &= check (isNewerVersionThan ("2.0.0", "1.99.99"), "newer major is newer");
        ok &= check (isNewerVersionThan ("1.17.0.1", "1.17.0"), "extra non-zero component is newer");
        ok &= check (! isNewerVersionThan ("1.17.0.0", "1.17.0"), "extra zero component is not newer");
        ok &= check (! isNewerVersionThan ("", "1.17.0"), "empty candidate version is not newer");
        ok &= check (! isNewerVersionThan ("1.0.0", ""), "empty current version is not newer");
        ok &= check (! isNewerVersionThan ("", ""), "two empty versions are not newer");
    }

    return ok ? 0 : 1;
}
