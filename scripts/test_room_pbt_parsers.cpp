// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Property-Based Tests for P2 Parser / Security / Serialization headers.
// Zero JUCE dependencies.
//
// NOTE: Source/RoomServerAddress.h includes <juce_core/juce_core.h>, so it is skipped
// cleanly in this standalone zero-JUCE binary.

#include "room_pbt.h"

#include "../Source/RoomCodecPolicy.h"
#include "../Source/RoomFxChainPreset.h"
#include "../Source/RoomObsPluginInstaller.h"
#include "../Source/RoomTitle.h"

#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace
{

bool isPureBase64(const std::string& s)
{
    if (s.size() % 4 != 0)
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char ch = s[i];
        const bool ok =
            (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '/';
        if (ok)
            continue;
        if (ch == '=' && i + 2 >= s.size())
            continue;
        return false;
    }
    return true;
}

bool decodeUtf16LeBase64(const std::string& encoded, std::u16string& out)
{
    out.clear();
    if (!isPureBase64(encoded))
        return false;

    auto decodeChar = [](char c) -> int {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return 26 + (c - 'a');
        if (c >= '0' && c <= '9')
            return 52 + (c - '0');
        if (c == '+')
            return 62;
        if (c == '/')
            return 63;
        return -1;
    };

    std::vector<uint8_t> bytes;
    bytes.reserve((encoded.size() / 4) * 3);
    for (size_t i = 0; i < encoded.size(); i += 4) {
        const int v0 = decodeChar(encoded[i]);
        const int v1 = decodeChar(encoded[i + 1]);
        const bool pad2 = (encoded[i + 2] == '=');
        const bool pad3 = (encoded[i + 3] == '=');
        const int v2 = pad2 ? 0 : decodeChar(encoded[i + 2]);
        const int v3 = pad3 ? 0 : decodeChar(encoded[i + 3]);
        if (v0 < 0 || v1 < 0 || (!pad2 && v2 < 0) || (!pad3 && v3 < 0))
            return false;

        bytes.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
        if (!pad2)
            bytes.push_back(static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        if (!pad3)
            bytes.push_back(static_cast<uint8_t>(((v2 & 0x03) << 6) | v3));
    }

    if (bytes.size() % 2 != 0)
        return false;

    out.reserve(bytes.size() / 2);
    for (size_t i = 0; i < bytes.size(); i += 2) {
        const char16_t cu = static_cast<char16_t>(static_cast<uint16_t>(bytes[i]) |
                                                  (static_cast<uint16_t>(bytes[i + 1]) << 8));
        out.push_back(cu);
    }
    return true;
}

int countUtf8Codepoints(const std::string& s)
{
    int count = 0;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if (c < 0x80)
            len = 1;
        else if ((c & 0xE0) == 0xC0)
            len = 2;
        else if ((c & 0xF0) == 0xE0)
            len = 3;
        else if ((c & 0xF8) == 0xF0)
            len = 4;
        if (i + len > s.size())
            len = s.size() - i;
        ++count;
        i += len;
    }
    return count;
}

std::string genAdversarialPathSegment(roompbt::Rng& rng)
{
    static const char* const kParts[] = {
        "OBS Plugin", "'", "\"", "$env:PATH", "`calc`", ";rm -rf", "|cmd", "&whoami", "\r", "\n",
        "\xE2\x80\x98", "\xE2\x80\x99", "\xE2\x80\x9A", "\xE2\x80\x9B", // U+2018..U+201B
        "\xE6\xB8\xAC\xE8\xA9\xA6", // 測試
        "\xE9\x9F\xB3\xE6\xA8\x82", // 音樂
        "$(Start-Process)", "a'b\"c", "dir$(1)",
    };
    constexpr size_t kCount = sizeof(kParts) / sizeof(kParts[0]);
    const size_t n = rng.genInt<size_t>(1, 6);
    std::string seg = "SR_";
    for (size_t i = 0; i < n; ++i)
        seg += kParts[rng.nextU64() % kCount];
    return seg;
}

} // namespace

int main(int argc, char* argv[])
{
    const auto cfg = roompbt::parseConfig(argc, argv, 350);
    roompbt::Runner runner(cfg);

    // 1. RoomObsPluginInstaller — encodePathUtf16LeBase64 pure Base64 & exact UTF-16LE round-trip
    runner.forAll("RoomObsPluginInstaller.base64_utf16le_roundtrip",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      const std::string rawSeg = genAdversarialPathSegment(rng);
                      const std::filesystem::path p = std::filesystem::u8path("/tmp/" + rawSeg + "/sonoroom.plugin");
                      const std::string encoded = roomstream::obs::detail::encodePathUtf16LeBase64(p);
                      if (!isPureBase64(encoded)) {
                          detail = "output is not pure Base64: " + encoded;
                          return false;
                      }
                      std::u16string decoded;
                      if (!decodeUtf16LeBase64(encoded, decoded)) {
                          detail = "failed to decode UTF-16LE Base64";
                          return false;
                      }
                      if (decoded != p.u16string()) {
                          detail = "UTF-16LE round-trip mismatch";
                          return false;
                      }
                      return true;
                  });

    // 2. RoomObsPluginInstaller — elevated install/uninstall scripts never interpolate raw path text
    runner.forAll("RoomObsPluginInstaller.no_raw_path_interpolation",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      const std::string sentinel = "SENTINEL_" + rng.genAlnumString(10, 14) + "_'\"$;|`&";
                      const std::filesystem::path payloadPath =
                          std::filesystem::u8path("/opt/" + sentinel + "_pay.plugin");
                      const std::filesystem::path targetPath =
                          std::filesystem::u8path("/usr/" + sentinel + "_tgt.plugin");
                      const std::filesystem::path dataPath =
                          std::filesystem::u8path("/opt/" + sentinel + "_data");

                      roomstream::obs::detail::PayloadLayout bundleLayout;
                      bundleLayout.valid = true;
                      bundleLayout.bundle = true;
                      bundleLayout.payloadPath = payloadPath;

                      const std::string bundleInstall =
                          roomstream::obs::detail::buildElevatedInstallScript(bundleLayout, targetPath);
                      const std::string uninstall = roomstream::obs::detail::buildElevatedUninstallScript(targetPath);

                      roomstream::obs::detail::PayloadLayout flatLayout;
                      flatLayout.valid = true;
                      flatLayout.bundle = false;
                      flatLayout.payloadPath = dataPath;
                      flatLayout.binarySource = dataPath / "sonoroom-obs-source.dll";
                      flatLayout.dataSource = dataPath;
                      const std::string flatInstall =
                          roomstream::obs::detail::buildElevatedInstallScript(flatLayout, targetPath);

                      if (bundleInstall.find(sentinel) != std::string::npos ||
                          flatInstall.find(sentinel) != std::string::npos ||
                          uninstall.find(sentinel) != std::string::npos) {
                          detail = "raw sentinel leaked into elevated PowerShell script";
                          return false;
                      }
                      return true;
                  });

    // 3. RoomObsPluginInstaller — buildEncodedPowerShellParameters rejects >32767 and non-ASCII
    runner.forAll("RoomObsPluginInstaller.encoded_params_bounds",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      std::string out;
                      // Non-ASCII must always be rejected.
                      std::string nonAscii = rng.genAsciiString(0, 32);
                      nonAscii.push_back(static_cast<char>(rng.genInt<int>(0x80, 0xFF)));
                      if (roomstream::obs::detail::buildEncodedPowerShellParameters(nonAscii, out)) {
                          detail = "accepted non-ASCII script";
                          return false;
                      }

                      // Oversized ASCII script producing >32767 encoded command line must be rejected.
                      const size_t hugeLen = rng.genInt<size_t>(12300, 14000);
                      const std::string huge(hugeLen, 'A');
                      if (roomstream::obs::detail::buildEncodedPowerShellParameters(huge, out)) {
                          detail = "accepted oversized script of length " + std::to_string(hugeLen);
                          return false;
                      }

                      // Small valid ASCII script must succeed and stay within limit.
                      const std::string small = rng.genAsciiString(1, 128);
                      if (!roomstream::obs::detail::buildEncodedPowerShellParameters(small, out) ||
                          out.size() > roomstream::obs::detail::kMaxWindowsCommandLineLength) {
                          detail = "rejected valid small ASCII script";
                          return false;
                      }
                      return true;
                  });

    // 4. RoomFxChainPreset — valid preset round-trip decode(encode(p)) == p
    runner.forAll("RoomFxChainPreset.xml_roundtrip", [](roompbt::Rng& rng, size_t, std::string& detail) {
        roomfxchain::FxChainPresetData preset;
        preset.version = rng.genInt(1, 20);
        // Trim-stable name with XML metacharacters.
        preset.name = "P_" + rng.genAlnumString(1, 12) + "_&<>\"'";
        const size_t numSlots = rng.genInt<size_t>(0, roomfxchain::kMaxSlots);
        for (size_t i = 0; i < numSlots; ++i) {
            roomfxchain::FxSlotData slot;
            slot.bypassed = rng.genBool();
            slot.stateBase64 = rng.genAlnumString(0, 32);
            slot.pluginXml = "<PLUGIN name=\"EQ_" + std::to_string(i) + "\" attr=\"&<>'\"/>";
            preset.slots.push_back(std::move(slot));
        }

        const std::string xml = roomfxchain::serializeXml(preset);
        roomfxchain::FxChainPresetData decoded;
        if (!roomfxchain::deserializeXml(xml, decoded)) {
            detail = "deserializeXml failed on valid preset";
            return false;
        }
        if (decoded != preset) {
            detail = "round-trip mismatch for preset name=" + roompbt::escapeForLog(preset.name);
            return false;
        }
        return true;
    });

    // 5. RoomFxChainPreset — malformed/truncated/garbage bytes never throw, crash, or UB
    runner.forAll("RoomFxChainPreset.malformed_no_crash",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      std::string input;
                      const int kind = rng.genInt(0, 3);
                      if (kind == 0) {
                          input = rng.genAdversarialString(48);
                      } else if (kind == 1) {
                          input = "<FxChainPreset version=\"" + rng.genAdversarialString(12) + "\" name=\"" +
                                  rng.genAdversarialString(12) + "\"><Slot " + rng.genAdversarialString(16);
                      } else if (kind == 2) {
                          roomfxchain::FxChainPresetData p;
                          p.name = "Valid";
                          p.slots.push_back({"<P/>", "QUJD", false});
                          input = roomfxchain::serializeXml(p);
                          const size_t cut = rng.genInt<size_t>(0, input.size());
                          input.resize(cut);
                      } else {
                          const size_t len = rng.genInt<size_t>(0, 128);
                          input.reserve(len);
                          for (size_t i = 0; i < len; ++i)
                              input.push_back(static_cast<char>(rng.genInt<int>(0, 255)));
                      }

                      roomfxchain::FxChainPresetData out;
                      try {
                          (void)roomfxchain::deserializeXml(input, out);
                      } catch (const std::exception& e) {
                          detail = std::string("deserializeXml threw exception: ") + e.what() +
                                   " on input=" + roompbt::escapeForLog(input);
                          return false;
                      }
                      return true;
                  });

    // 6. RoomTitle — max length, no control chars, no leading/trailing ASCII space, idempotent, displayTitle non-empty
    runner.forAll("RoomTitle.sanitize_and_display_invariants",
                  [](roompbt::Rng& rng, size_t, std::string& detail) {
                      const std::string raw = rng.genAdversarialString(96);
                      const std::string cleaned = RoomTitle::sanitizeUtf8(raw);
                      const int cpLen = countUtf8Codepoints(cleaned);

                      if (cpLen > RoomTitle::maxCharacters) {
                          detail = "cleaned title exceeds maxCharacters: " + std::to_string(cpLen);
                          return false;
                      }
                      if (!cleaned.empty() && cleaned.front() == ' ') {
                          detail = "cleaned title has leading space: " + roompbt::escapeForLog(cleaned);
                          return false;
                      }
                      if (!cleaned.empty() && cleaned.back() == ' ') {
                          detail = "cleaned title has trailing space: " + roompbt::escapeForLog(cleaned);
                          return false;
                      }
                      for (unsigned char ch : cleaned) {
                          if (ch < 0x20u || ch == 0x7Fu) {
                              detail = "cleaned title contains ASCII control char";
                              return false;
                          }
                      }
                      const std::string twice = RoomTitle::sanitizeUtf8(cleaned);
                      if (twice != cleaned) {
                          detail = "sanitizeUtf8 is not idempotent: once=" + roompbt::escapeForLog(cleaned) +
                                   " twice=" + roompbt::escapeForLog(twice);
                          return false;
                      }

                      const std::string code = rng.genAlnumString(0, 12);
                      const std::string prefix = rng.genAlnumString(0, 8);
                      const std::string disp = RoomTitle::displayTitle(raw, code, prefix);
                      if ((!cleaned.empty() || !code.empty() || !prefix.empty()) && disp.empty()) {
                          detail = "displayTitle unexpectedly empty";
                          return false;
                      }
                      return true;
                  });

    // 7. RoomCodecPolicy — policy invariants across random and adversarial metrics
    runner.forAll("RoomCodecPolicy.policy_invariants", [](roompbt::Rng& rng, size_t, std::string& detail) {
        RoomCodecPolicy::Metrics m;
        static constexpr int kFormats[] = {0, 2, RoomCodecPolicy::kOpus96Index, RoomCodecPolicy::kOpus128Index,
                                           RoomCodecPolicy::kPcm16Index};
        m.currentFormatIndex = kFormats[rng.nextU64() % 5];
        m.activePeerCount = rng.genInt(0, 16);
        m.secondsSinceLastDrop = rng.genDouble(0.0, 60.0);
        m.secondsSinceFormatChange = rng.genDouble(0.0, 60.0);
        m.dropRatePerSec = rng.genAdversarialFloat();
        m.rttMs = rng.genAdversarialFloat();
        m.rttStdDevMs = rng.genAdversarialFloat();
        m.automaticEnabled = rng.genBool();
        m.allowPcmUpgrade = rng.genBool();

        const int rec = RoomCodecPolicy::recommendedFormat(m);
        if (!m.automaticEnabled) {
            if (rec != m.currentFormatIndex) {
                detail = "manual mode modified format index";
                return false;
            }
            return true;
        }

        const bool finite = std::isfinite(m.rttMs) && std::isfinite(m.rttStdDevMs) && std::isfinite(m.dropRatePerSec);
        if (!finite && rec != RoomCodecPolicy::kOpus128Index) {
            detail = "non-finite metrics did not fall back to Opus128";
            return false;
        }
        if (finite && !m.allowPcmUpgrade && rec >= RoomCodecPolicy::kPcm16Index) {
            detail = "recommended PCM while allowPcmUpgrade is false";
            return false;
        }
        if (finite && m.activePeerCount > 4 && m.currentFormatIndex >= RoomCodecPolicy::kPcm16Index &&
            rec >= RoomCodecPolicy::kPcm16Index) {
            detail = "stayed on PCM with >4 peers";
            return false;
        }
        const bool validOutput = (rec == m.currentFormatIndex) || (rec == RoomCodecPolicy::kOpus96Index) ||
                                 (rec == RoomCodecPolicy::kOpus128Index) || (rec == RoomCodecPolicy::kPcm16Index);
        if (!validOutput) {
            detail = "unexpected recommended format index: " + std::to_string(rec);
            return false;
        }
        return true;
    });

    std::cout << "SKIP [PBT] RoomServerAddress (Source/RoomServerAddress.h requires <juce_core/juce_core.h>)\n";

    return runner.finish("test_room_pbt_parsers");
}
