// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomStatusBanner.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{

int g_failures = 0;

bool check(bool condition, const char* label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        ++g_failures;
        return false;
    }
    return true;
}

void saveBannerPreview(const juce::File& outFile, roomstatus::RoomStatusBanner& banner, int canvasW, int canvasH,
                       int carveW, const juce::String& caption)
{
    juce::Image img(juce::Image::ARGB, canvasW, canvasH, true);
    juce::Graphics g(img);

    g.fillAll(roomstyle::inkBg);
    if (carveW > 0) {
        g.setColour(roomstyle::surface);
        g.fillRect(canvasW - carveW, 0, carveW, canvasH);
        g.setColour(roomstyle::edge);
        g.fillRect(canvasW - carveW, 0, 1, canvasH);
        g.setColour(roomstyle::textMuted);
        g.setFont(roomstyle::roomFont(12.0f, juce::Font::bold));
        g.drawText("Side Drawer", canvasW - carveW + 12, 14, carveW - 24, 20, juce::Justification::centredLeft);
    }

    const int contentW = juce::jmax(1, canvasW - carveW);
    g.setColour(roomstyle::textSecondary);
    g.setFont(roomstyle::roomFont(12.0f));
    g.drawText(caption, 16, 12, contentW - 32, 20, juce::Justification::centredLeft);

    const int maxAllowedW = juce::jmax(160, contentW - 32);
    const int maxW =
        banner.severity() == roomstatus::Severity::Info ? juce::jmin(maxAllowedW, 460) : juce::jmin(maxAllowedW, 560);
    const auto pref = banner.computePreferredSize(maxW);
    const int bw = juce::jmin(juce::jmax(1, contentW - 24), pref.x);
    const int bh = pref.y;
    const int bx = juce::jmax(12, (contentW - bw) / 2);
    const int by = juce::jmax(44, (canvasH - bh) / 2 + 8);
    banner.setBounds(bx, by, bw, bh);

    auto snapshot = banner.createComponentSnapshot(banner.getLocalBounds());
    g.drawImageAt(snapshot, bx, by);

    juce::PNGImageFormat png;
    if (auto stream = outFile.createOutputStream()) {
        stream->setPosition(0);
        stream->truncate();
        png.writeImageToStream(img, *stream);
    }
}

} // namespace

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    juce::File screenshotDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--screenshot-dir")
            screenshotDir = juce::File(argv[i + 1]);
    }
    if (screenshotDir.getFullPathName().isNotEmpty())
        screenshotDir.createDirectory();

    roomstyle::RoomLookAndFeel look;
    roomstatus::RoomStatusBanner banner;
    banner.setLookAndFeel(&look);

    // 1. Info pill: compact neutral pill, auto-dismisses after 2600 ms, no dismiss button.
    banner.show({TRANS("Link copied."), roomstatus::Severity::Info, {}}, 1000.0, false);
    check(banner.hasActiveStatus(), "Info status becomes active");
    check(banner.isVisible(), "Info status is visible when not in PiP");
    check(!banner.hasActionButton(), "Info pill has no action button");
    check(!banner.hasDismissButton(), "Info pill has no dismiss button");
    check(roomstatus::announcementPriorityFor(banner.severity()) ==
              juce::AccessibilityHandler::AnnouncementPriority::medium,
          "Info uses medium announcement priority");
    if (screenshotDir.isDirectory())
        saveBannerPreview(screenshotDir.getChildFile("banner_info.png"), banner, 720, 140, 0,
                          "Info pill (auto-dismisses after 2.6s)");
    check(!banner.tick(3599.0), "Info does not auto-dismiss before 2600 ms");
    check(banner.isVisible(), "Info stays visible before 2600 ms");
    check(banner.tick(3601.0), "Info auto-dismisses after 2600 ms");
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Info cleared after auto-dismiss");

    // 2. Progress banner with Cancel action: persistent, Cancel invokes callback.
    int cancelCount = 0;
    banner.show({TRANS("Disconnected from server. Reconnecting..."),
                 roomstatus::Severity::Progress,
                 {TRANS("Cancel"),
                  [&] {
                      ++cancelCount;
                      banner.clear();
                  }}},
                1000.0, false);
    check(banner.isVisible(), "Progress banner is visible");
    check(banner.hasActionButton(), "Progress banner shows Cancel button");
    check(!banner.hasDismissButton(), "Progress banner with Cancel omits redundant Dismiss");
    check(banner.getActionButton().getWantsKeyboardFocus(), "Cancel button is keyboard focusable");
    check(!banner.tick(20000.0), "Progress banner does not auto-dismiss after 19 s");
    check(banner.isVisible(), "Progress banner remains visible after 19 s");
    if (screenshotDir.isDirectory())
        saveBannerPreview(screenshotDir.getChildFile("banner_progress.png"), banner, 720, 140, 0,
                          "Progress banner (reconnecting with Cancel)");
    check(banner.getActionButton().isEnabled() && banner.getActionButton().onClick != nullptr,
          "Cancel button is enabled with click handler");
    banner.getActionButton().onClick();
    check(cancelCount == 1, "Clicking Cancel invokes callback");
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Cancel clears progress banner");

    // 3. Error banner with Retry and Dismiss: persistent, high-priority, survives room exit and PiP toggle.
    int retryCount = 0;
    int dismissEvents = 0;
    banner.onDismissed = [&] { ++dismissEvents; };
    const juce::String longError =
        "Failed to rebuild room: Unable to reach aoo.sonobus.net:10999 after 3 attempts. Check your network "
        "connection and firewall settings, then try again.";
    banner.show({longError, roomstatus::Severity::Error, {TRANS("Retry"), [&] { ++retryCount; }}}, 1000.0, false);
    check(banner.isVisible(), "Error banner is visible");
    check(banner.hasActionButton(), "Error banner shows Retry button");
    check(banner.hasDismissButton(), "Error banner shows Dismiss button");
    check(banner.getActionButton().getWantsKeyboardFocus(), "Retry button is keyboard focusable");
    check(banner.getDismissButton().getWantsKeyboardFocus(), "Dismiss button is keyboard focusable");
    check(roomstatus::announcementPriorityFor(banner.severity()) ==
              juce::AccessibilityHandler::AnnouncementPriority::high,
          "Error uses high announcement priority");
    check(!banner.tick(15000.0), "Error banner does not auto-dismiss after 14 s");
    check(banner.isVisible(), "Error banner stays visible past 5 s");

    // Verify room-exit preservation (clearIfInfo does not clear Error).
    banner.clearIfInfo();
    check(banner.hasActiveStatus() && banner.isVisible(), "Error banner survives setRoom(false) clearIfInfo()");

    // Verify clean-disconnect does not clear Error.
    banner.clearIfCleanDisconnect();
    check(banner.hasActiveStatus() && banner.isVisible(), "Error banner survives clean disconnect");

    // Verify PiP hide and restore.
    banner.setHiddenForPiP(true);
    check(banner.hasActiveStatus() && !banner.isVisible(), "Error banner hides in PiP mode");
    banner.setHiddenForPiP(false);
    check(banner.hasActiveStatus() && banner.isVisible(), "Error banner restores on PiP exit");

    // Verify width clamping and multi-line wrapping across wide and narrow (carved drawer) widths.
    const auto wideSize = banner.computePreferredSize(560);
    const auto narrowSize = banner.computePreferredSize(320);
    check(wideSize.x <= 560, "Wide error banner clamps to maxWidth 560");
    check(narrowSize.x <= 320, "Narrow error banner clamps to maxWidth 320");
    check(narrowSize.y >= wideSize.y, "Narrow wrapped banner grows vertically to avoid clipping");
    if (screenshotDir.isDirectory()) {
        saveBannerPreview(screenshotDir.getChildFile("banner_error_wide.png"), banner, 760, 160, 0,
                          "Error banner (wide, wrapped with Retry + Dismiss)");
        saveBannerPreview(screenshotDir.getChildFile("banner_error_drawer.png"), banner, 760, 180, 340,
                          "Error banner (with open right-hand side drawer)");
    }

    // Verify Retry callback invocation.
    check(banner.getActionButton().isEnabled() && banner.getActionButton().onClick != nullptr,
          "Retry button is enabled with click handler");
    banner.getActionButton().onClick();
    check(retryCount == 1, "Clicking Retry invokes recovery callback");

    // Verify Escape key dismissal.
    check(banner.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)), "Escape key dismisses Error banner");
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Error banner cleared after Escape");
    check(dismissEvents == 1, "onDismissed invoked on Escape");

    // 4. Warning banner dismissed via Dismiss button.
    banner.show({TRANS("Enter a valid room code or invitation link."), roomstatus::Severity::Warning, {}}, 1000.0,
                false);
    check(banner.isVisible() && banner.hasDismissButton() && !banner.hasActionButton(),
          "Warning banner shows Dismiss button");
    if (screenshotDir.isDirectory())
        saveBannerPreview(screenshotDir.getChildFile("banner_warning.png"), banner, 720, 140, 0,
                          "Warning banner (persistent with Dismiss)");
    check(banner.getDismissButton().isEnabled() && banner.getDismissButton().onClick != nullptr,
          "Dismiss button is enabled with click handler");
    banner.getDismissButton().onClick();
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Clicking Dismiss clears Warning banner");
    check(dismissEvents == 2, "onDismissed invoked on Dismiss click");

    // 5. Room-exit preservation: locked-room Warning and preserved Info survive clearIfInfo(), default Info clears.
    check(!banner.hasActiveStatus() && !banner.shouldPreserveOnRoomExit(),
          "Inactive banner does not report room-exit preservation");
    banner.show({TRANS("Room is locked by Host"), roomstatus::Severity::Warning, {}}, 1000.0, false);
    check(banner.shouldPreserveOnRoomExit(), "Warning banner reports room-exit preservation");
    banner.clearIfInfo();
    check(banner.hasActiveStatus() && banner.isVisible(), "Warning banner survives clearIfInfo() on room exit");

    banner.show({TRANS("Recording stopped and saved."), roomstatus::Severity::Info, {}}, 1000.0, false, true);
    check(banner.shouldPreserveOnRoomExit(), "Info banner with preserveInfoOnRoomExit reports preservation");
    banner.clearIfInfo();
    check(banner.hasActiveStatus() && banner.isVisible(), "Preserved Info banner survives clearIfInfo() on room exit");
    check(banner.tick(1000.0 + roomstatus::kInfoAutoDismissMs + 1.0),
          "Preserved Info banner still auto-dismisses after 2600 ms");
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Preserved Info banner cleared after auto-dismiss");

    banner.show({TRANS("Link copied."), roomstatus::Severity::Info, {}}, 1000.0, false);
    check(!banner.shouldPreserveOnRoomExit(), "Default Info banner does not report preservation");
    banner.clearIfInfo();
    check(!banner.hasActiveStatus() && !banner.isVisible(), "Default Info banner clears on clearIfInfo()");

    banner.show({TRANS("Disconnected from server. Reconnecting..."), roomstatus::Severity::Progress, {}}, 1000.0,
                false);
    check(banner.shouldPreserveOnRoomExit(), "Progress banner reports room-exit preservation");
    banner.clearIfInfo();
    check(banner.hasActiveStatus() && banner.isVisible(), "Progress banner survives clearIfInfo() on room exit");
    banner.clear();

    banner.setLookAndFeel(nullptr);

    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All RoomStatusBanner tests passed.\n";
    return 0;
}
