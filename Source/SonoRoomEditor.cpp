// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "SonobusPluginProcessor.h"
#include "SonobusPluginEditor.h"
#include "CrossPlatformUtils.h"
#include "RoomLobbyView.h"
#include "RoomLiveMode.h"
#include "RoomMicTest.h"
#include "RoomMixerView.h"
#include "SharedReverbView.h"

#include "RoomDrawerLayout.h"
#include "RoomInvite.h"
#include "RoomPendingPeers.h"
#include "RoomAvatarStore.h"
#include "RoomLocalization.h"
#include "RoomPeerNetworkStats.h"
#include "RoomRenderCache.h"
#include "RoomStyle.h"
#include "RoomStatusBanner.h"
#include "RoomTileLayout.h"
#include "RoomTitle.h"

#include <cmath>
#include <memory>
#include <thread>

using namespace SonoAudio;
using namespace roomstyle;

// Shared room-surface design tokens and controls live in RoomStyle.h.
namespace
{
constexpr const char* languageCodes[] = {
    "en", "ja", "zh-hant", "", "de", "es", "fr", "it", "ko", "nl", "pt-br", "pt-pt", "ru", "zh-hans"
};

// ---------------------------------------------------------------------------
// Self-animating horizontal level bar with peak-hold. Used for peer input on
// tiles and for the user's own input in the control bar.
// ---------------------------------------------------------------------------
class SmoothLevelBar : public Component
{
public:
    SmoothLevelBar() = default;
    ~SmoothLevelBar() override = default;

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.0f, (getHeight() - 5.0f) * 0.5f).withHeight(5.0f);
        g.setColour(Colour(0x22ffffff));
        g.fillRoundedRectangle(bounds, 2.5f);

        const float w = bounds.getWidth();
        const float fill = w * level;
        if (fill > 1.0f) {
            auto fillRect = bounds.withWidth(fill);
            ColourGradient grad(greenSpeak, Point<float>(fillRect.getX(), 0.0f),
                                violetAccent, Point<float>(fillRect.getRight(), 0.0f), false);
            grad.addColour(0.85, violetAccent);
            grad.addColour(1.0, redDestruct);
            g.setGradientFill(grad);
            Path p;
            p.addRoundedRectangle(fillRect, 2.5f);
            g.fillPath(p);
        }
        if (peak > 0.01f && peak < 0.995f) {
            g.setColour(Colour(0xccffffff));
            g.fillRect(bounds.getX() + w * peak - 0.5f, bounds.getY(), 1.0f, bounds.getHeight());
        }
    }

    void pushLevel(float measured, double nowMs)
    {
        measured = jlimit(0.0f, 1.0f, measured);
        const double dtMs = jmax(1.0, nowMs - lastMs);
        lastMs = nowMs;
        const float release = (float)std::exp(-dtMs / 280.0);
        float nextLevel = jmax(measured, level * release);
        if (nextLevel < 0.003f)
            nextLevel = 0.0f;
        const float peakRelease = (float)std::exp(-dtMs / 1400.0);
        float nextPeak = jmax(measured, peak * peakRelease);
        if (nextPeak < 0.003f)
            nextPeak = 0.0f;

        const bool changed = (std::abs(nextLevel - level) > 0.0005f) || (std::abs(nextPeak - peak) > 0.0005f) ||
                             (nextLevel == 0.0f && level != 0.0f) || (nextPeak == 0.0f && peak != 0.0f);
        level = nextLevel;
        peak = nextPeak;
        if (changed)
            repaint();
    }

    float level = 0.0f;
    float peak = 0.0f;

private:
    double lastMs = Time::getMillisecondCounterHiRes();
};

// ---------------------------------------------------------------------------
// Meter polling one remote peer.
// ---------------------------------------------------------------------------
class SimplePeerMeter : public Component
{
public:
    SimplePeerMeter(SonobusAudioProcessor& owner, int peerIndex)
        : processor(owner), index(peerIndex)
    {
        setAccessible(false);
        bar.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(bar);
    }

    ~SimplePeerMeter() override = default;

    void resized() override { bar.setBounds(getLocalBounds()); }
    void paint(Graphics&) override {}

    float smoothedLevel() const { return bar.level; }

    void tick(double nowMs)
    {
        if (!isShowing())
            return;
        const auto peak = processor.consumeRemotePeerRecvPeak(index);
        const float measured = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(peak, -60.0f) + 60.0f) / 60.0f);
        bar.pushLevel(measured, nowMs);
    }

private:
    SonobusAudioProcessor& processor;
    const int index;
    SmoothLevelBar bar;
};

// ---------------------------------------------------------------------------
// The user's own send level, polled from the shared meter source.
// ---------------------------------------------------------------------------
class SendLevelMeter : public Component, public SettableTooltipClient
{
public:
    explicit SendLevelMeter(foleys::LevelMeterSource& source) : meterSource(source)
    {
        setAccessible(false);
        setTooltip(TRANS("Your input"));
        bar.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(bar);
    }

    ~SendLevelMeter() override = default;

    void resized() override { bar.setBounds(getLocalBounds()); }
    void paint(Graphics&) override {}

    void tick(double nowMs)
    {
        if (!isShowing())
            return;
        float maxLevel = 0.0f;
        for (int ch = 0; ch < meterSource.getNumChannels(); ++ch)
            maxLevel = jmax(maxLevel, meterSource.getRecentPeak(ch));
        const float measured = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(maxLevel, -60.0f) + 60.0f) / 60.0f);
        bar.pushLevel(measured, nowMs);
    }

private:
    foleys::LevelMeterSource& meterSource;
    SmoothLevelBar bar;
};

// ---------------------------------------------------------------------------
// Shared local-only avatar rendering and controls (PR5 #127).
// ---------------------------------------------------------------------------
inline const Colour avatarDarkBorder{0xff0b0814};

inline void paintAvatarPencilBadge(Graphics& g, Rectangle<float> badge)
{
    g.setColour(avatarDarkBorder);
    g.fillEllipse(badge.expanded(1.0f));
    g.setColour(surfaceHigh);
    g.fillEllipse(badge);
    g.setColour(violetAccent.withAlpha(0.85f));
    g.drawEllipse(badge, 1.0f);
    g.setColour(textPrimary);
    const float cx = badge.getCentreX();
    const float cy = badge.getCentreY();
    const float r = badge.getWidth() * 0.28f;
    g.drawLine(cx - r, cy + r, cx + r, cy - r, jmax(1.4f, badge.getWidth() * 0.10f));
    g.fillEllipse(cx - r - 1.0f, cy + r - 1.0f, 2.6f, 2.6f);
}

inline void paintCircularAvatar(Graphics& g, Rectangle<float> bounds, const Image* photo, const String& displayName,
                                bool muted, bool plusBadge, bool showEdit, bool hovered, bool pressed)
{
    if (bounds.getWidth() <= 0.0f || bounds.getHeight() <= 0.0f)
        return;
    const float side = jmin(bounds.getWidth(), bounds.getHeight());
    bounds = bounds.withSizeKeepingCentre(side, side);
    const bool hasPhoto = photo != nullptr && photo->isValid();
    const auto trimmedName = displayName.trim();

    {
        Graphics::ScopedSaveState save(g);
        Path clip;
        clip.addEllipse(bounds.reduced(1.0f));
        g.reduceClipRegion(clip);
        if (hasPhoto) {
            g.setImageResamplingQuality(Graphics::highResamplingQuality);
            g.drawImageWithin(*photo, (int)std::floor(bounds.getX()), (int)std::floor(bounds.getY()),
                              (int)std::ceil(bounds.getWidth()), (int)std::ceil(bounds.getHeight()),
                              RectanglePlacement::fillDestination, false);
        } else {
            uint32 h = 5381;
            for (const auto c : displayName)
                h = h * 33 + (uint32)c;
            static const float hues[] = {0.74f, 0.55f, 0.94f, 0.45f, 0.63f, 0.85f, 0.36f, 0.70f, 0.50f, 0.90f};
            const Colour fill = Colour::fromHSV(hues[h % 10], 0.48f, 0.38f, 1.0f);
            const String initial = trimmedName.isNotEmpty() ? trimmedName.substring(0, 1).toUpperCase() : String("?");
            g.setColour(fill.withMultipliedAlpha(muted ? 0.55f : 1.0f));
            g.fillEllipse(bounds);
            g.setColour(Colour(0xf2ffffff).withMultipliedAlpha(muted ? 0.6f : 1.0f));
            g.setFont(roomFont(bounds.getWidth() * 0.42f, Font::bold));
            g.drawText(initial, bounds.toNearestInt(), Justification::centred, false);
        }
    }

    if (hasPhoto) {
        g.setColour(avatarDarkBorder);
        g.drawEllipse(bounds.reduced(0.5f), 1.0f);
    } else {
        g.setColour(Colour(0x30ffffff));
        g.drawEllipse(bounds.reduced(0.5f), 1.0f);
        g.setColour(avatarDarkBorder.withAlpha(0.45f));
        g.drawEllipse(bounds.reduced(1.5f), 1.0f);
    }

    if (muted) {
        const float r = bounds.getWidth() * 0.5f;
        const float cx = bounds.getCentreX();
        const float cy = bounds.getCentreY();
        g.setColour(avatarDarkBorder.withAlpha(0.92f));
        g.drawLine(cx - r * 0.68f, cy + r * 0.68f, cx + r * 0.68f, cy - r * 0.68f, jmax(3.2f, side * 0.085f));
        g.setColour(Colour(0xffff7a86));
        g.drawLine(cx - r * 0.68f, cy + r * 0.68f, cx + r * 0.68f, cy - r * 0.68f, jmax(1.7f, side * 0.055f));
    }

    if (hovered || pressed) {
        g.setColour(violetAccent.withAlpha(pressed ? 0.9f : (showEdit ? 0.80f : 0.50f)));
        g.drawEllipse(bounds.reduced(1.0f), showEdit ? 1.8f : 1.3f);
    }

    if (plusBadge) {
        const float badgeSide = jlimit(12.0f, 16.0f, side * 0.45f);
        Rectangle<float> badge(bounds.getRight() - badgeSide + 1.5f, bounds.getBottom() - badgeSide + 1.5f, badgeSide,
                               badgeSide);
        g.setColour(avatarDarkBorder);
        g.fillEllipse(badge.expanded(1.0f));
        g.setColour(violetAccent);
        g.fillEllipse(badge);
        g.setColour(Colour(0xffffffff));
        g.setFont(roomFont(badgeSide * 0.78f, Font::bold));
        g.drawText("+", badge.toNearestInt(), Justification::centred, false);
    }

    if (showEdit) {
        const float badgeSide = jlimit(15.0f, 22.0f, side * 0.30f);
        Rectangle<float> badge(bounds.getRight() - badgeSide + 1.0f, bounds.getBottom() - badgeSide + 1.0f, badgeSide,
                               badgeSide);
        paintAvatarPencilBadge(g, badge);
    }
}

class AvatarEntryButton : public Button
{
public:
    AvatarEntryButton() : Button("avatarEntry")
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    std::function<const Image*()> getImage;
    std::function<String()> getName;
    std::function<bool()> getMuted;
    bool plusBadge = false;
    bool hoverEdit = false;

    void setForceHover(bool shouldForce)
    {
        if (forceHover == shouldForce)
            return;
        forceHover = shouldForce;
        repaint();
    }

    void refresh() { repaint(); }

    void paintButton(Graphics& g, bool hovered, bool pressed) override
    {
        const Image* photo = getImage ? getImage() : nullptr;
        const String displayName = getName ? getName() : String();
        const bool muted = getMuted ? getMuted() : false;
        const bool showEdit = hoverEdit && (hovered || pressed || forceHover || hasKeyboardFocus(false));
        paintCircularAvatar(g, getLocalBounds().toFloat(), photo, displayName, muted, plusBadge, showEdit, hovered,
                            pressed);
    }

private:
    bool forceHover = false;
};
class AvatarCoachMark : public Component
{
public:
    AvatarCoachMark()
    {
        coachLabel.setFont(roomFont(12.5f, Font::bold));
        coachLabel.setColour(Label::textColourId, textPrimary);
        coachLabel.setJustificationType(Justification::centredLeft);
        coachLabel.setMinimumHorizontalScale(0.85f);
        coachLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(coachLabel);

        gotItButton.setButtonText(TRANS("Got it"));
        gotItButton.setTitle(TRANS("Got it"));
        gotItButton.onClick = [this] {
            if (onDismiss)
                onDismiss();
        };
        addAndMakeVisible(gotItButton);
        refreshLocalizedText();
    }

    void refreshLocalizedText()
    {
        coachLabel.setText(TRANS("Tap here to change your icon."), dontSendNotification);
        gotItButton.setButtonText(TRANS("Got it"));
        gotItButton.setTitle(TRANS("Got it"));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(12, 6);
        gotItButton.setBounds(r.removeFromRight(64));
        r.removeFromRight(8);
        coachLabel.setBounds(r);
    }

    void paint(Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(surfaceHigh);
        g.fillRoundedRectangle(b, 11.0f);
        g.setColour(violetAccent.withAlpha(0.45f));
        g.drawRoundedRectangle(b, 11.0f, 1.0f);
    }

    std::function<void()> onDismiss;

private:
    Label coachLabel;
    RoomButton gotItButton{RoomButton::Style::ghost};
};

class OwnPeerTile : public Component
{
public:
    OwnPeerTile()
    {
        avatarButton.plusBadge = false;
        avatarButton.hoverEdit = true;
        avatarButton.setTitle(TRANS("Change icon"));
        avatarButton.setTooltip(TRANS("Change your icon"));
        avatarButton.onClick = [this] {
            if (onOpen)
                onOpen();
        };
        addAndMakeVisible(avatarButton);
    }

    std::function<void()> onOpen;
    std::function<String()> getName;
    AvatarEntryButton avatarButton;

    void refresh()
    {
        avatarButton.refresh();
        repaint();
    }

    void mouseEnter(const MouseEvent&) override { setHovered(true); }
    void mouseExit(const MouseEvent&) override { setHovered(false); }
    void mouseMove(const MouseEvent& e) override { setHovered(getLocalBounds().contains(e.getPosition())); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14, 12);
        area.removeFromBottom(48);
        const int size = jlimit(56, 96, jmin(area.getWidth(), area.getHeight()));
        avatarButton.setBounds(area.getCentreX() - size / 2, area.getCentreY() - size / 2, size, size);
    }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(1.5f);
        roomstyle::drawSoftShadow(g, bounds, 14.0f, 5.0f, {0.0f, 4.0f}, Colour(0x59000000));
        g.setColour(surface);
        g.fillRoundedRectangle(bounds, 14.0f);
        g.setColour(hovered ? violetAccent.withAlpha(0.75f) : edge);
        g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, hovered ? 1.5f : 1.0f);

        // Presence dot with a dark 1px ring for contrast.
        Rectangle<float> dot((float)getWidth() - 23.0f, 18.0f, 8.0f, 8.0f);
        g.setColour(avatarDarkBorder);
        g.fillEllipse(dot.expanded(1.5f));
        g.setColour(greenSpeak);
        g.fillEllipse(dot);

        auto footer = getLocalBounds().removeFromBottom(56).reduced(12, 4);
        g.setFont(roomFont(10.5f, Font::bold).withExtraKerningFactor(0.08f));
        g.setColour(textMuted);
        g.drawText(TRANS("You"), footer.removeFromTop(16), Justification::centred, false);
        const String displayName = getName ? getName().trim() : String();
        g.setFont(roomFont(16.0f, Font::bold));
        g.setColour(textPrimary);
        g.drawText(displayName.isNotEmpty() ? displayName : TRANS("You"), footer, Justification::centred, true);
    }

private:
    void setHovered(bool shouldHover)
    {
        if (hovered == shouldHover)
            return;
        hovered = shouldHover;
        avatarButton.setForceHover(shouldHover && !avatarButton.isMouseOver());
        repaint();
    }

    bool hovered = false;
};

inline bool decodeAvatarSourceFileToBuffer(const String& path, roomavatar::ImageBuffer& out)
{
    File file(path);
    if (!file.existsAsFile())
        return false;
    MemoryBlock data;
    if (!file.loadFileAsData(data) || data.getSize() == 0)
        return false;
    const auto* bytes = static_cast<const uint8_t*>(data.getData());
    if (data.getSize() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xD8) {
        if (roomavatar::decodeImageFile(path.toStdString(), out))
            return true;
    }

    // PNG/GIF/BMP (and JPEG variants the local decoder does not handle) fall through
    // JUCE's image codecs; our JPEG path above keeps EXIF orientation handling.
    const Image decoded = ImageFileFormat::loadFrom(data.getData(), data.getSize());
    if (!decoded.isValid())
        return false;
    roomavatar::ImageBuffer buffer;
    buffer.width = decoded.getWidth();
    buffer.height = decoded.getHeight();
    buffer.rgba.resize((size_t)buffer.width * (size_t)buffer.height * 4u);
    for (int y = 0; y < buffer.height; ++y)
        for (int x = 0; x < buffer.width; ++x) {
            const auto c = decoded.getPixelAt(x, y);
            buffer.setPixel(x, y, c.getRed(), c.getGreen(), c.getBlue(), c.getAlpha());
        }
    out = std::move(buffer);
    return out.isValid();
}

inline Image juceImageFromAvatarBuffer(const roomavatar::ImageBuffer& buffer)
{
    if (!buffer.isValid())
        return {};
    Image img(Image::RGB, buffer.width, buffer.height, false);
    for (int y = 0; y < buffer.height; ++y)
        for (int x = 0; x < buffer.width; ++x) {
            const auto p = buffer.pixel(x, y);
            img.setPixelAt(x, y, Colour::fromRGB(p[0], p[1], p[2]));
        }
    return img;
}

// ---------------------------------------------------------------------------
// Large participant tile: name, live meter and speaking glow are the visual
// focus. Volume and mute live inside the tile.
// ---------------------------------------------------------------------------
class ParticipantTile : public Component, public SettableTooltipClient
{
public:
    static constexpr int minimumHeight = roomtile::stackedTileRequiredHeight(RoomPeerNetworkStats::height);
    static_assert(minimumHeight >= 282,
                  "ParticipantTile minimumHeight must fit the stacked stats row, volume row, and level meter");

    ParticipantTile(SonobusAudioProcessor& processor, int index,
                    roomrendercache::TileShadowCache* shadowCacheIn = nullptr)
        : meter(processor, index), volume(Slider::LinearHorizontal, Slider::NoTextBox), shadowCache(shadowCacheIn)
    {
        name.setFont(roomFont(16.5f, Font::bold));
        name.setColour(Label::textColourId, textPrimary);
        name.setMinimumHorizontalScale(1.0f);
        name.setInterceptsMouseClicks(false, false);

        volume.setTitle(TRANS("Participant volume"));
        volume.setWantsKeyboardFocus(true);
        volume.setMouseClickGrabsKeyboardFocus(false);
        volume.setRange(0.0, 2.0);
        volume.setSkewFactor(0.5);
        volume.setDoubleClickReturnValue(true, 1.0);
        volume.setScrollWheelEnabled(false);
        volume.onValueChange = [this, &processor, index] {
            if (representsPeer(processor, index))
                processor.setRemotePeerLevelGain(index, (float)volume.getValue());
        };

        peerMute.setClickingTogglesState(true);
        peerMute.setWantsKeyboardFocus(true);
        peerMute.setMouseClickGrabsKeyboardFocus(false);
        peerMute.onClick = [this, &processor, index] {
            if (representsPeer(processor, index)) {
                if (peerMute.getToggleState())
                    processor.setRemotePeerRecvAllow(index, false);
                else
                    processor.setRemotePeerRecvActive(index, true);
            }
        };
        peerReconnect.setWantsKeyboardFocus(true);
        peerReconnect.setMouseClickGrabsKeyboardFocus(false);
        peerReconnect.onClick = [this, &processor, index] {
            if (representsPeer(processor, index) && processor.reconnectRemotePeer(index)) {
                networkStats.reset();
                if (onReconnect)
                    onReconnect();
            }
        };
        connectionBadge.onClick = [this, &processor, index] {
            if (!representsPeer(processor, index))
                return;
            const int current = processor.getRemotePeerTransportMode(index);
            const bool relayAvailable = processor.isRemotePeerRelayAvailable(index);
            PopupMenu menu;
            menu.addItem(1, TRANS("Auto"), true, current == aoo::net::PEER_TRANSPORT_AUTO);
            menu.addItem(2, TRANS("Direct"), true, current == aoo::net::PEER_TRANSPORT_DIRECT);
            menu.addItem(3, TRANS("Relay") + (relayAvailable ? String() : " " + TRANS("(unavailable)")),
                         relayAvailable, current == aoo::net::PEER_TRANSPORT_RELAY);
            Component::SafePointer<ParticipantTile> safe(this);
            menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&connectionBadge)
                                   .withMinimumWidth(jmax(150, connectionBadge.getWidth())),
                [safe, &processor, index](int result) {
                    if (!safe || result <= 0 || !safe->representsPeer(processor, index))
                        return;
                    const int32_t mode = result == 2 ? aoo::net::PEER_TRANSPORT_DIRECT
                        : result == 3 ? aoo::net::PEER_TRANSPORT_RELAY
                                      : aoo::net::PEER_TRANSPORT_AUTO;
                    processor.setRemotePeerTransportMode(index, mode);
                });
        };
        networkStats.onJitterModeChanged = [this, &processor, index](SonobusAudioProcessor::AutoNetBufferMode mode) {
            if (!representsPeer(processor, index))
                return;
            processor.setRemotePeerAutoresizeBufferMode(index, mode);
            SonobusAudioProcessor::LatencyInfo latency;
            processor.getRemotePeerLatencyInfo(index, latency);
            networkStats.update(processor, index, latency, processor.getRemotePeerBufferTime(index));
        };
        networkStats.onJitterBufferMsChanged = [this, &processor, index](float bufferMs) {
            if (!representsPeer(processor, index))
                return;
            processor.setRemotePeerBufferTime(index, bufferMs);
            SonobusAudioProcessor::LatencyInfo latency;
            processor.getRemotePeerLatencyInfo(index, latency);
            networkStats.update(processor, index, latency, processor.getRemotePeerBufferTime(index));
        };
        meter.setInterceptsMouseClicks(false, false);
        for (auto* child : std::initializer_list<Component*> { &name, &connectionBadge, &networkStats, &meter, &volume, &peerReconnect, &peerMute })
            addAndMakeVisible(child);

        revealMs = Time::getMillisecondCounterHiRes();
    }

    ~ParticipantTile() override = default;

    void tick(double nowMs)
    {
        meter.tick(nowMs);
        const bool entranceRunning = nowMs - revealMs < 380.0;
        if (activityTracker.tick(meter.smoothedLevel(), nowMs, peerMute.getToggleState(), entranceRunning))
            repaint();
    }

    void staggerReveal(double offsetMs) { revealMs += offsetMs; }

    std::function<void()> onReconnect;

    void refreshLocalizedText()
    {
        const bool muted = peerMute.getToggleState();
        const auto action = muted ? TRANS("Unmute participant") : TRANS("Mute participant");
        peerMute.setTitle(action);
        peerMute.setTooltip(action);
        peerReconnect.setTitle(TRANS("Reconnect peer"));
        peerReconnect.setTooltip(TRANS("Reconnect peer"));
        networkStats.refreshLocalizedText();
    }

    void update(SonobusAudioProcessor& processor, int index)
    {
        const auto currentUserName = processor.getRemotePeerUserName(index);
        if (userName != currentUserName)
            networkStats.reset();
        userName = currentUserName;
        const auto displayName = processor.getRemotePeerDisplayName(index);
        const bool nameChanged = name.getText() != displayName;
        name.setText(displayName, dontSendNotification);
        initial = displayName.isNotEmpty() ? displayName.substring(0, 1).toUpperCase() : "?";
        uint32 h = 5381;
        for (const auto c : userName)
            h = h * 33 + (uint32)c;
        // palette of distinct, deep jewel tones; pick by hash so peers rarely collide
        static const float hues[] = { 0.74f, 0.55f, 0.94f, 0.45f, 0.63f, 0.85f, 0.36f, 0.70f, 0.50f, 0.90f };
        avatarHue = hues[h % 10];

        String badgeText, badgeTip;
        bool badgeFailed = false;
        const bool transportFailed = processor.isRemotePeerTransportModeFailed(index);
        const int transportMode = processor.getRemotePeerTransportMode(index);
        if (processor.isRemotePeerAwaitingRoomRoster(index) || processor.isRemotePeerRetrying(index)) {
            networkStats.setStatus(TRANS("Reconnecting..."));
            quality = 2;
        } else if (transportFailed && !processor.getRemotePeerConnected(index)) {
            badgeFailed = true;
            badgeText = transportMode == aoo::net::PEER_TRANSPORT_RELAY ? TRANS("Relay (Failed)") : TRANS("Direct (Failed)");
            badgeTip = TRANS("Connection failed. Click to choose Auto, Direct, or Relay.");
            networkStats.setStatus(TRANS("Connection failed"));
            quality = 2;
        } else if (processor.getRemotePeerConnected(index)) {
            const bool relayed = processor.getRemotePeerRelayed(index);
            const bool pendingSwitch = (transportMode == aoo::net::PEER_TRANSPORT_DIRECT && relayed)
                || (transportMode == aoo::net::PEER_TRANSPORT_RELAY && !relayed);
            if (pendingSwitch) {
                badgeText = TRANS("Switching...");
            } else {
                badgeText = relayed ? TRANS("Relayed") : TRANS("Direct");
                if (transportMode != aoo::net::PEER_TRANSPORT_AUTO)
                    badgeText += "*";
            }
            const String path = relayed ? TRANS("Relayed") : TRANS("Direct");
            badgeTip = transportMode == aoo::net::PEER_TRANSPORT_AUTO
                ? TRANS("Auto transport") + ": " + path
                : (transportMode == aoo::net::PEER_TRANSPORT_DIRECT ? TRANS("Manual transport: Direct")
                                                                    : TRANS("Manual transport: Relay")) + " (" + path + ")";
            badgeTip += "\n" + TRANS("Click to choose transport mode");
            SonobusAudioProcessor::LatencyInfo latency;
            processor.getRemotePeerLatencyInfo(index, latency);
            const bool haveLatency = RoomPeerNetworkStats::available(latency.pingMs)
                && RoomPeerNetworkStats::available(latency.incomingMs);
            const float bufferMs = processor.getRemotePeerBufferTime(index);
            quality = haveLatency && latency.incomingMs + bufferMs > 130.0f ? 1 : 0;
            networkStats.update(processor, index, latency, bufferMs);
        } else {
            networkStats.setStatus(TRANS("Connecting..."));
            quality = 2;
        }
        if (connectionBadge.getText() != badgeText)
            connectionBadge.setText(badgeText, dontSendNotification);
        connectionBadge.setTooltip(badgeTip);
        connectionBadge.setFailedState(badgeFailed);
        setTooltip(quality == 1 ? TRANS("High latency") : String());
        const bool showBadge = badgeText.isNotEmpty();
        if (nameChanged || showBadge != connectionBadge.isVisible()) {
            connectionBadge.setVisible(showBadge);
            resized();
        }

        const bool muted = !processor.getRemotePeerRecvAllow(index);
        peerMute.setToggleState(muted, dontSendNotification);
        const auto action = muted ? TRANS("Unmute participant") : TRANS("Mute participant");
        peerMute.setTitle(action);
        peerMute.setTooltip(action);
        peerReconnect.setTitle(TRANS("Reconnect peer"));
        peerReconnect.setTooltip(TRANS("Reconnect peer"));
        if (!volume.isMouseButtonDown())
            volume.setValue(processor.getRemotePeerLevelGain(index), dontSendNotification);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(roomtile::kTilePaddingH, roomtile::kTilePaddingV);
        auto top = area.removeFromTop(roomtile::kTitleRowHeight);
        dotBounds = Rectangle<float>((float)top.getX() + 1.0f, (float)top.getCentreY() - 3.5f, 7.0f, 7.0f);
        top.removeFromLeft(24);
        peerMute.setBounds(top.removeFromRight(28).withSizeKeepingCentre(28, 24).translated(0, -2));
        top.removeFromRight(4);
        peerReconnect.setBounds(top.removeFromRight(28).translated(0, -2));
        top.removeFromRight(4);
        if (connectionBadge.isVisible()) {
            const int badgeWidth = connectionBadge.preferredWidth();
            auto nameArea =
                top.removeFromLeft(jlimit(0, jmax(0, top.getWidth() - badgeWidth - 4),
                                          GlyphArrangement::getStringWidthInt(name.getFont(), name.getText()) + 10));
            name.setBounds(nameArea);
            top.removeFromLeft(4);
            connectionBadge.setBounds(top.removeFromLeft(badgeWidth).reduced(0, 2));
        } else {
            name.setBounds(top);
        }
        area.removeFromTop(roomtile::kTitleSpacing);
        if (area.getWidth() >= roomtile::kHorizontalStackThreshold) {
            auto statsArea = area.removeFromRight(jlimit(240, 290, area.getWidth() / 2));
            networkStats.setBounds(statsArea.withSizeKeepingCentre(statsArea.getWidth(), RoomPeerNetworkStats::height));
            area.removeFromRight(12);
        } else {
            networkStats.setBounds(area.removeFromTop(RoomPeerNetworkStats::height));
        }

        // bottom row: speaker glyph + volume slider
        auto bottom = area.removeFromBottom(roomtile::kVolumeRowHeight);
        volGlyphBounds = Rectangle<float>((float)bottom.getX() + 15.0f, (float)bottom.getCentreY() - 5.0f, 11.0f, 10.0f);
        volume.setBounds(bottom.withTrimmedLeft(32).withTrimmedRight(30).translated(0, 1));
        // thin level strip directly above the volume row
        area.removeFromBottom(roomtile::kMeterSpacing);
        meter.setBounds(area.removeFromBottom(roomtile::kMeterHeight).withTrimmedLeft(15).withTrimmedRight(30));

        // centre composition: monogram avatar is the protagonist
        auto centre = area.reduced(0, 4);
        const int avatarSize = jmin(96, jmin(jmax(64, getWidth() / 4), centre.getHeight() - 2));
        if (avatarSize >= 30) {
            avatarBounds = Rectangle<float>((float)centre.getCentreX() - avatarSize * 0.5f,
                                            (float)centre.getCentreY() - avatarSize * 0.5f,
                                            (float)avatarSize, (float)avatarSize);
        } else {
            avatarBounds = {};
        }
    }

    void paint(Graphics& g) override
    {
        const double nowMs = Time::getMillisecondCounterHiRes();
        // Entrance: staggered fade + rise.
        const double ageMs = nowMs - revealMs;
        float entrance = jlimit(0.0f, 1.0f, (float)(ageMs / 340.0));
        entrance = 1.0f - (1.0f - entrance) * (1.0f - entrance); // ease-out
        const float rise = (1.0f - entrance) * 10.0f;

        auto bounds = getLocalBounds().toFloat().reduced(1.5f).translated(0.0f, rise);

        const float glow = activityTracker.currentGlow();
        const float pulse = 0.72f + 0.28f * (float)std::sin(nowMs / 300.0);

        Graphics::ScopedSaveState save(g);
        g.setOpacity(entrance);

        // Floating shadow deepens slightly while the speaker is active.
        Path tilePath;
        tilePath.addRoundedRectangle(bounds, 14.0f);
        const int shadowRadius = roomrendercache::TileShadowCache::radiusForGlow(glow);
        if (shadowCache != nullptr)
            shadowCache->drawShadow(g, getWidth(), getHeight(), shadowRadius, rise, Colour(0x59000000));
        else
            roomstyle::drawSoftShadow(g, bounds, 14.0f, (float)shadowRadius * 0.5f, {0.0f, 4.0f}, Colour(0x59000000));

        g.setColour(surface.interpolatedWith(Colour(0xff223327), glow * 0.22f));
        g.fillPath(tilePath);

        if (glow > 0.02f) {
            Colour speakGlow = greenSpeak.withAlpha(0.09f * glow * pulse);
            g.setColour(speakGlow);
            g.fillPath(tilePath);
            g.setColour(greenSpeak.withAlpha((0.15f + 0.45f * glow) * glow * pulse));
            g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.3f);
        } else {
            g.setColour(edge);
            g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.0f);
        }

        // Connection quality: green dot good / red dot reconnecting / amber dot + warning triangle for high latency.
        const Colour dotColour = quality == 2 ? redDestruct : quality == 1 ? latencyWarn : greenSpeak;
        g.setColour(dotColour.withAlpha(peerMute.getToggleState() || quality == 2 ? 0.95f : 0.85f));
        g.fillEllipse(dotBounds);
        if (quality == 1) {
            const float tx = dotBounds.getRight() + 4.0f;
            const float ty = dotBounds.getCentreY();
            Path warning;
            warning.addTriangle(tx, ty - 4.5f, tx - 4.5f, ty + 3.5f, tx + 4.5f, ty + 3.5f);
            g.setColour(latencyWarn);
            g.strokePath(warning, PathStrokeType(1.3f, PathStrokeType::curved, PathStrokeType::rounded));
            g.drawLine(tx, ty - 2.0f, tx, ty + 0.8f, 1.2f);
            g.fillEllipse(tx - 0.7f, ty + 1.6f, 1.4f, 1.4f);
        }

        // volume glyph: small speaker shape marking the slider row
        if (volGlyphBounds.getWidth() > 0.0f) {
            g.setColour(textMuted);
            const float vx = volGlyphBounds.getX(), vy = volGlyphBounds.getY(), vw = volGlyphBounds.getWidth(), vh = volGlyphBounds.getHeight();
            Path sp;
            sp.startNewSubPath(vx, vy + vh * 0.34f);
            sp.lineTo(vx + vw * 0.28f, vy + vh * 0.34f);
            sp.lineTo(vx + vw * 0.62f, vy + vh * 0.08f);
            sp.lineTo(vx + vw * 0.62f, vy + vh * 0.92f);
            sp.lineTo(vx + vw * 0.28f, vy + vh * 0.66f);
            sp.lineTo(vx, vy + vh * 0.66f);
            sp.closeSubPath();
            g.fillPath(sp);
            Path wave;
            wave.startNewSubPath(vx + vw * 0.72f, vy + vh * 0.28f);
            wave.quadraticTo(vx + vw * 1.05f, vy + vh * 0.5f, vx + vw * 0.72f, vy + vh * 0.72f);
            g.strokePath(wave, PathStrokeType(1.1f, PathStrokeType::curved, PathStrokeType::rounded));
        }

        // Monogram avatar with deterministic hue, speaking ring.
        if (avatarBounds.getWidth() > 0.0f) {
            if (glow > 0.02f) {
                g.setColour(greenSpeak.withAlpha((0.25f + 0.55f * glow) * glow * pulse));
                g.drawEllipse(avatarBounds.expanded(2.5f), 2.0f);
            }
            const auto hue = std::fmod((float)avatarHue, 1.0f);
            const Colour fill = Colour::fromHSV(hue, 0.48f, 0.38f, 1.0f);
            g.setColour(fill.brighter(0.08f));
            g.fillEllipse(avatarBounds.translated(0.0f, 1.0f));
            g.setColour(fill);
            g.fillEllipse(avatarBounds);
            g.setColour(Colour(0x30ffffff));
            g.drawEllipse(avatarBounds.reduced(0.5f), 1.0f);
            g.setColour(Colour(0xf2ffffff));
            g.setFont(roomFont(avatarBounds.getWidth() * 0.42f, Font::bold));
            g.drawText(initial, avatarBounds.toNearestInt(), Justification::centred);
        }

        // Muted peers recede.
        if (peerMute.getToggleState()) {
            g.setColour(inkBg.withAlpha(0.38f));
            g.fillPath(tilePath);
        }
    }

private:
    bool representsPeer(SonobusAudioProcessor& processor, int index) const
    {
        return index < processor.getNumberRemotePeers() && processor.getRemotePeerUserName(index) == userName;
    }

    // Icon-only mute toggle drawn on the tile.
    class PeerMuteButton : public TextButton
    {
        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            ignoreUnused(pressed);
            auto bounds = getLocalBounds().toFloat();
            if (hovered) {
                g.setColour(Colour(0x1affffff));
                g.fillRoundedRectangle(bounds.reduced(1.0f), 7.0f);
            }
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(bounds.reduced(1.0f), 7.0f, 2.0f);
            }
            const bool muted = getToggleState();
            g.setColour(muted ? redMutedText : textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f));
            auto icon = bounds.reduced((bounds.getWidth() - 14.0f) * 0.5f, (bounds.getHeight() - 14.0f) * 0.5f);
            const float x = icon.getX(), y = icon.getY(), w = icon.getWidth(), h = icon.getHeight();
            Path speaker;
            speaker.startNewSubPath(x, y + h * 0.36f);
            speaker.lineTo(x + w * 0.22f, y + h * 0.36f);
            speaker.lineTo(x + w * 0.52f, y + h * 0.12f);
            speaker.lineTo(x + w * 0.52f, y + h * 0.88f);
            speaker.lineTo(x + w * 0.22f, y + h * 0.64f);
            speaker.lineTo(x, y + h * 0.64f);
            speaker.closeSubPath();
            g.fillPath(speaker);
            if (muted) {
                g.drawLine(x + w * 0.62f, y + h * 0.30f, x + w * 0.95f, y + h * 0.70f, 1.6f);
                g.drawLine(x + w * 0.95f, y + h * 0.30f, x + w * 0.62f, y + h * 0.70f, 1.6f);
            } else {
                Path wave;
                wave.startNewSubPath(x + w * 0.66f, y + h * 0.30f);
                wave.quadraticTo(x + w * 1.02f, y + h * 0.5f, x + w * 0.66f, y + h * 0.70f);
                g.strokePath(wave, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            }
        }
    };

    // Icon-only reconnect trigger drawn on the tile.
    class PeerReconnectButton : public TextButton
    {
        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            ignoreUnused(pressed);
            auto bounds = getLocalBounds().toFloat();
            if (hovered) {
                g.setColour(Colour(0x1affffff));
                g.fillRoundedRectangle(bounds.reduced(1.0f), 7.0f);
            }
            const auto colour = textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f);
            auto icon = bounds.reduced((bounds.getWidth() - 14.0f) * 0.5f, (bounds.getHeight() - 14.0f) * 0.5f);
            RoomButton::drawIcon(g, RoomButton::Icon::refresh, icon, colour);
        }
    };

    String userName;
    String initial;
    float avatarHue = 0.7f;
    Label name;
    RoomPeerConnectionBadge connectionBadge;
    RoomPeerNetworkStats networkStats;
    SimplePeerMeter meter;
    Slider volume;
    PeerMuteButton peerMute;
    PeerReconnectButton peerReconnect;
    Rectangle<float> dotBounds;
    Rectangle<float> avatarBounds;
    Rectangle<float> volGlyphBounds;
    roomrendercache::TileShadowCache* shadowCache = nullptr;
    roomrendercache::SpeakingActivityTracker activityTracker;
    int quality = 0;
    double revealMs = 0.0;
};

// ---------------------------------------------------------------------------
// Tile for a peer that has not connected yet.
// ---------------------------------------------------------------------------
class PendingTile : public Component
{
public:
    PendingTile()
    {
        name.setFont(roomFont(16.5f, Font::bold));
        name.setColour(Label::textColourId, textPrimary);
        status.setFont(roomFont(13.0f));
        status.setColour(Label::textColourId, textSecondary);
        addAndMakeVisible(name);
        addAndMakeVisible(status);
    }

    void update(const RoomPendingPeers::PendingPeerStatus& peer)
    {
        using State = RoomPendingPeers::PendingPeerStatus;
        name.setText(peer.name, dontSendNotification);
        status.setText(peer.state == State::blocked  ? TRANS("Blocked")
                       : peer.state == State::failed ? TRANS("Couldn't connect")
                                                     : TRANS("Connecting..."),
                       dontSendNotification);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14, 12);
        name.setBounds(area.removeFromTop(18).withTrimmedLeft(16));
        status.setBounds(area.removeFromTop(15).withTrimmedLeft(16));
    }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(1.5f);
        Path tilePath;
        tilePath.addRoundedRectangle(bounds, 14.0f);
        roomstyle::drawSoftShadow(g, bounds, 14.0f, 5.0f, {0.0f, 4.0f}, Colour(0x44000000));
        g.setColour(surface.withAlpha(0.72f));
        g.fillPath(tilePath);
        g.setColour(edge);
        g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.0f);
        // hollow dot: not yet a real presence in the room
        g.setColour(textMuted);
        g.drawEllipse(15.5f, 17.0f, 7.0f, 7.0f, 1.4f);
    }

private:
    Label name, status;
};

// Two-state room-wide session mode selector for the top bar.
class SessionModeToggle : public Component, public SettableTooltipClient
{
public:
    SessionModeToggle()
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setMouseCursor(MouseCursor::PointingHandCursor);
        refreshLocalizedText();
    }

    std::function<void(bool chatMode)> onToggle;

    bool isChatMode() const { return chatMode; }
    void setChatMode(bool shouldBeChat)
    {
        if (chatMode != shouldBeChat) {
            chatMode = shouldBeChat;
            repaint();
        }
    }
    void setCompact(bool shouldBeCompact)
    {
        if (compact != shouldBeCompact) {
            compact = shouldBeCompact;
            repaint();
        }
    }

    void refreshLocalizedText()
    {
        setTitle(TRANS("Session mode"));
        setTooltip(TRANS("Low Latency is best for music practice. Chat keeps conversation stable over unstable networks (up to 300 ms). The room shares one mode."));
        repaint();
    }

    int preferredWidth() const
    {
        const auto font = roomFont(12.5f, Font::bold);
        const int lowW = GlyphArrangement::getStringWidthInt(font, TRANS("Low Latency"));
        const int chatW = GlyphArrangement::getStringWidthInt(font, TRANS("Chat"));
        return compact ? jmax(lowW, chatW) + 28 : lowW + chatW + 38;
    }

    void mouseEnter(const MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit(const MouseEvent&) override { hovered = false; repaint(); }

    void mouseDown(const MouseEvent& e) override
    {
        if (!isEnabled())
            return;
        if (compact) {
            setChatModeAndNotify(!chatMode);
            return;
        }
        const bool targetChat = e.x >= getWidth() / 2;
        if (targetChat != chatMode)
            setChatModeAndNotify(targetChat);
    }

    bool keyPressed(const KeyPress& key) override
    {
        if (key == KeyPress::spaceKey || key == KeyPress::returnKey) {
            setChatModeAndNotify(!chatMode);
            return true;
        }
        return false;
    }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.0f, 2.0f);
        const float radius = bounds.getHeight() * 0.5f;
        g.setColour(surfaceHigh);
        g.fillRoundedRectangle(bounds, radius);
        g.setColour(hovered ? edgeControl : edge);
        g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);

        const auto font = roomFont(12.5f, Font::bold);
        g.setFont(font);
        if (compact) {
            g.setColour(chatMode ? violetDeepHover : violetDeep);
            g.fillRoundedRectangle(bounds.reduced(2.0f), radius - 2.0f);
            g.setColour(textPrimary);
            g.drawFittedText(chatMode ? TRANS("Chat") : TRANS("Low Latency"),
                             bounds.toNearestInt().reduced(10, 0), Justification::centred, 1, 0.75f);
        } else {
            const int split = getWidth() / 2;
            auto low = bounds.withWidth((float)split).reduced(2.0f);
            auto chat = bounds.withTrimmedLeft((float)split).reduced(2.0f);
            if (!chatMode) {
                g.setColour(violetDeep);
                g.fillRoundedRectangle(low, radius - 2.0f);
            } else {
                g.setColour(violetDeep);
                g.fillRoundedRectangle(chat, radius - 2.0f);
            }
            g.setColour(chatMode ? textSecondary : textPrimary);
            g.drawFittedText(TRANS("Low Latency"), low.toNearestInt().reduced(6, 0), Justification::centred, 1, 0.7f);
            g.setColour(chatMode ? textPrimary : textSecondary);
            g.drawFittedText(TRANS("Chat"), chat.toNearestInt().reduced(6, 0), Justification::centred, 1, 0.7f);
        }

        auto* focus = FocusVisibleTracker::getOrCreate();
        if (hasKeyboardFocus(true) && focus != nullptr && focus->isKeyboardFocusVisible()) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(bounds.reduced(1.0f), radius - 1.0f, 2.0f);
        }
    }

    std::unique_ptr<AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<AccessibilityHandler>(*this, AccessibilityRole::button);
    }

private:
    void setChatModeAndNotify(bool shouldBeChat)
    {
        setChatMode(shouldBeChat);
        if (onToggle)
            onToggle(chatMode);
    }

    bool chatMode = false;
    bool compact = false;
    bool hovered = false;
};

// ---------------------------------------------------------------------------
// Clickable recent room card displayed on Home for one-click reconnect.
// ---------------------------------------------------------------------------
class RecentRoomRow final : public Button
{
public:
    RecentRoomRow() : Button("recentRoomRow")
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void setLiveModeEnabled(bool enabled)
    {
        if (liveModeEnabled == enabled)
            return;
        liveModeEnabled = enabled;
        refreshLocalizedText();
        repaint();
    }

    void setConnectionInfo(const AooServerConnectionInfo& infoIn)
    {
        info = infoIn;
        roomDisplayName = info.groupName.trim();
        roomTitleText = info.roomTitle.trim();
        refreshLocalizedText();
        repaint();
    }

    const AooServerConnectionInfo& getConnectionInfo() const noexcept { return info; }

    String relativeTimeText() const
    {
        const int64 nowMs = Time::currentTimeMillis();
        const int64 timestamp = info.timestamp > 0 ? info.timestamp : nowMs;
        const int64 ageMs = std::max<int64>(0, nowMs - timestamp);
        const int64 minutes = ageMs / 60000;
        if (minutes < 1)
            return TRANS("Just now");
        if (minutes < 60)
            return TRANS("%1 min ago").replace("%1", String((int)minutes));
        const int64 hours = minutes / 60;
        if (hours < 24)
            return TRANS("%1 h ago").replace("%1", String((int)hours));
        const int64 days = hours / 24;
        if (days <= 1)
            return TRANS("Yesterday");
        return TRANS("%1 days ago").replace("%1", String((int)std::min<int64>(days, 999)));
    }

    String displayNameText() const
    {
        if (liveModeEnabled && roomDisplayName.isNotEmpty())
            return String::fromUTF8(roomlivemode::maskedRoomCode().c_str());
        return roomDisplayName;
    }

    String secondaryText() const
    {
        const String relative = relativeTimeText();
        const String title = liveModeEnabled
                                 ? String::fromUTF8(roomlivemode::sanitizeText(roomTitleText.toStdString()).c_str())
                                 : roomTitleText;
        if (title.isNotEmpty() && relative.isNotEmpty())
            return title + " \xC2\xB7 " + relative;
        return title.isNotEmpty() ? title : relative;
    }

    void refreshLocalizedText()
    {
        const String secondary = secondaryText();
        const String displayName = displayNameText();
        String titleText = TRANS("Rejoin");
        if (displayName.isNotEmpty())
            titleText += " " + displayName;
        if (secondary.isNotEmpty())
            titleText += " \xC2\xB7 " + secondary;
        setTitle(titleText);
        setTooltip(titleText);
    }

    void paintButton(Graphics& g, bool hovered, bool pressed) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        Colour fill = surface;
        if (!isEnabled())
            fill = surface.withAlpha(0.55f);
        else if (pressed)
            fill = surfaceHigh.brighter(0.06f);
        else if (hovered)
            fill = surfaceHigh;

        g.setColour(fill);
        g.fillRoundedRectangle(b, 10.0f);
        g.setColour(hovered && isEnabled() ? edgeControl : edge);
        g.drawRoundedRectangle(b, 10.0f, 1.0f);

        auto content = getLocalBounds().reduced(12, 6);
        const String actionText = TRANS("Rejoin");
        const auto actionFont = roomFont(12.0f, Font::bold);
        const int actionW = jmin(86, GlyphArrangement::getStringWidthInt(actionFont, actionText) + 12);
        auto actionArea = content.removeFromRight(actionW);
        content.removeFromRight(8);

        g.setColour(isEnabled() ? violetAccent : textMuted);
        g.setFont(actionFont);
        g.drawFittedText(actionText, actionArea, Justification::centredRight, 1, 0.85f);

        auto topLine = content.removeFromTop(22);
        g.setColour(isEnabled() ? textPrimary : textMuted);
        g.setFont(Font(FontOptions(Font::getDefaultMonospacedFontName(), 14.5f, Font::bold)));
        g.drawFittedText(displayNameText(), topLine, Justification::centredLeft, 1, 0.85f);

        g.setColour(textSecondary);
        g.setFont(roomFont(12.0f));
        g.drawFittedText(secondaryText(), content, Justification::centredLeft, 1, 0.9f);

        if (shouldDrawFocusRing(*this)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(b.reduced(1.0f), 9.0f, 2.0f);
        }
    }

private:
    AooServerConnectionInfo info{};
    String roomDisplayName;
    String roomTitleText;
    bool liveModeEnabled = false;
};

// ---------------------------------------------------------------------------
// Side-drawer content explaining SonoRoom's server model (no default public
// server, default port 10998) and providing a one-click built-in local server
// toggle on desktop standalone builds.
// ---------------------------------------------------------------------------
class ServerHelpView final : public Component
{
public:
    explicit ServerHelpView(SonobusAudioProcessor& processorIn, std::function<void()> onToggleLocalServerIn = {})
        : processor(processorIn), onToggleLocalServer(std::move(onToggleLocalServerIn))
    {
        for (auto* label : {&introLabel, &opt1Body, &opt2Body, &opt3Body, &localStatusLabel}) {
            label->setFont(roomFont(13.0f));
            label->setColour(Label::textColourId, textSecondary);
            label->setJustificationType(Justification::topLeft);
            label->setInterceptsMouseClicks(false, false);
            addAndMakeVisible(label);
        }
        for (auto* heading : {&opt1Title, &opt2Title, &opt3Title, &localSectionTitle}) {
            heading->setFont(roomFont(13.5f, Font::bold));
            heading->setColour(Label::textColourId, textPrimary);
            heading->setJustificationType(Justification::topLeft);
            heading->setInterceptsMouseClicks(false, false);
            addAndMakeVisible(heading);
        }

        localErrorLabel.setFont(roomFont(12.5f));
        localErrorLabel.setColour(Label::textColourId, redMutedText);
        localErrorLabel.setJustificationType(Justification::topLeft);
        localErrorLabel.setInterceptsMouseClicks(false, false);
        addChildComponent(localErrorLabel);

        localToggleButton.setWantsKeyboardFocus(true);
        localToggleButton.setMouseClickGrabsKeyboardFocus(false);
        localToggleButton.onClick = [this] {
            if (onToggleLocalServer)
                onToggleLocalServer();
        };
        addChildComponent(localToggleButton);

        refreshLocalizedText();
        syncServerState(processor.isAooServerRunning(), {});
    }

    static bool supportsBuiltInServerControl() noexcept
    {
#if !(JUCE_IOS || JUCE_ANDROID)
        return JUCEApplicationBase::isStandaloneApp();
#else
        return false;
#endif
    }

    String displayText(const String& text) const
    {
        if (!processor.isLiveModeEnabled() || text.isEmpty())
            return text;
        return String::fromUTF8(roomlivemode::sanitizeText(text.toStdString()).c_str());
    }

    void syncServerState(bool running, const String& errorText)
    {
        serverRunning = running;
        serverErrorText = errorText;
        const bool showLocalControls = supportsBuiltInServerControl();
        localSectionTitle.setVisible(showLocalControls);
        localStatusLabel.setVisible(showLocalControls);
        localToggleButton.setVisible(showLocalControls);
        localErrorLabel.setVisible(showLocalControls && errorText.isNotEmpty());
        localErrorLabel.setText(displayText(errorText), dontSendNotification);

        if (showLocalControls) {
            localStatusLabel.setText(
                displayText(running ? TRANS("Local server running (127.0.0.1:10999)")
                                    : TRANS("Local server is off. Start it to test locally or host on your LAN.")),
                dontSendNotification);
            localStatusLabel.setColour(Label::textColourId, running ? greenSpeak : textSecondary);
            const String btnText =
                displayText(running ? TRANS("Stop local server") : TRANS("Enable local server (127.0.0.1:10999)"));
            localToggleButton.setButtonText(btnText);
            localToggleButton.setTitle(btnText);
            localToggleButton.setTooltip(btnText);
        }
        relayoutAndNotify();
    }

    void refreshLocalizedText()
    {
        introLabel.setText(
            displayText(TRANS(
                "SonoRoom does not ship with a default public cloud server. The default connection port is 10998.")),
            dontSendNotification);
        opt1Title.setText(TRANS("1. Join with an invite code or link"), dontSendNotification);
        opt1Body.setText(
            displayText(TRANS("Paste room:CODE@host[:port] or a sonoroom://join/... link at the top of Home. Invite "
                              "codes already include the server address.")),
            dontSendNotification);
        opt2Title.setText(displayText(TRANS("2. Built-in local server (port 10999)")), dontSendNotification);
        opt2Body.setText(
            displayText(TRANS("On desktop standalone, enable the built-in AOO server on demand and connect to "
                              "127.0.0.1:10999 (or your LAN IP:10999).")),
            dontSendNotification);
        opt3Title.setText(TRANS("3. Self-host aooserver for remote rehearsal"), dontSendNotification);
        opt3Body.setText(
            displayText(TRANS("Run aooserver on a reachable machine or VPS (default port 10998), then enter "
                              "host[:port] in Server address.")),
            dontSendNotification);
        localSectionTitle.setText(TRANS("Built-in local server"), dontSendNotification);
        syncServerState(serverRunning, serverErrorText);
    }

    int getPreferredHeight(int width = 340) const
    {
        const int innerW = jmax(180, width - 32);
        const int cardTextW = jmax(150, innerW - 24);
        int y = 16;
        y += estimateLabelHeight(introLabel, innerW) + 14;
        y += 12 + estimateLabelHeight(opt1Title, cardTextW) + 4 + estimateLabelHeight(opt1Body, cardTextW) + 12 + 10;
        y += 12 + estimateLabelHeight(opt2Title, cardTextW) + 4 + estimateLabelHeight(opt2Body, cardTextW) + 12 + 10;
        y += 12 + estimateLabelHeight(opt3Title, cardTextW) + 4 + estimateLabelHeight(opt3Body, cardTextW) + 12 + 14;
        if (supportsBuiltInServerControl()) {
            y += 12 + estimateLabelHeight(localSectionTitle, cardTextW) + 6 +
                 estimateLabelHeight(localStatusLabel, cardTextW) + 10;
            if (serverErrorText.isNotEmpty())
                y += estimateLabelHeight(localErrorLabel, cardTextW) + 8;
            y += 38 + 12 + 16;
        } else {
            y += 12;
        }
        return y;
    }

    void paint(Graphics& g) override
    {
        for (const auto& card : cardRects) {
            g.setColour(surface);
            g.fillRoundedRectangle(card.toFloat(), 10.0f);
            g.setColour(edge);
            g.drawRoundedRectangle(card.toFloat().reduced(0.5f), 10.0f, 1.0f);
        }
    }

    void resized() override
    {
        cardRects.clear();
        const int pad = 16;
        const int innerW = jmax(160, getWidth() - pad * 2);
        const int cardTextW = jmax(140, innerW - 24);
        int y = 16;

        const int introH = estimateLabelHeight(introLabel, innerW);
        introLabel.setBounds(pad, y, innerW, introH);
        y += introH + 14;

        auto layoutCard = [&](Label& heading, Label& body, int gapAfter) {
            const int h1 = estimateLabelHeight(heading, cardTextW);
            const int h2 = estimateLabelHeight(body, cardTextW);
            const int cardH = 12 + h1 + 4 + h2 + 12;
            cardRects.add({pad, y, innerW, cardH});
            heading.setBounds(pad + 12, y + 12, cardTextW, h1);
            body.setBounds(pad + 12, y + 12 + h1 + 4, cardTextW, h2);
            y += cardH + gapAfter;
        };

        layoutCard(opt1Title, opt1Body, 10);
        layoutCard(opt2Title, opt2Body, 10);
        layoutCard(opt3Title, opt3Body, 14);

        if (supportsBuiltInServerControl()) {
            const int hTitle = estimateLabelHeight(localSectionTitle, cardTextW);
            const int hStatus = estimateLabelHeight(localStatusLabel, cardTextW);
            const int hErr = serverErrorText.isNotEmpty() ? estimateLabelHeight(localErrorLabel, cardTextW) : 0;
            const int cardH = 12 + hTitle + 6 + hStatus + (hErr > 0 ? (6 + hErr) : 0) + 10 + 38 + 12;
            cardRects.add({pad, y, innerW, cardH});
            int cy = y + 12;
            localSectionTitle.setBounds(pad + 12, cy, cardTextW, hTitle);
            cy += hTitle + 6;
            localStatusLabel.setBounds(pad + 12, cy, cardTextW, hStatus);
            cy += hStatus;
            if (hErr > 0) {
                cy += 6;
                localErrorLabel.setBounds(pad + 12, cy, cardTextW, hErr);
                cy += hErr;
            }
            cy += 10;
            localToggleButton.setBounds(pad + 12, cy, cardTextW, 38);
            y += cardH + 16;
        }
        lastPreferredHeight = y;
    }

    std::function<void(int)> onPreferredHeightChanged;

private:
    static int estimateLabelHeight(const Label& label, int width)
    {
        const auto text = label.getText();
        if (text.isEmpty() || width <= 0)
            return 0;
        AttributedString as;
        as.setFont(label.getFont());
        as.append(text);
        as.setWordWrap(AttributedString::byWord);
        TextLayout tl;
        tl.createLayout(as, (float)width);
        return jmax(18, (int)std::ceil(tl.getHeight()) + 4);
    }

    void relayoutAndNotify()
    {
        const int w = getWidth() > 0 ? getWidth() : 340;
        const int pref = getPreferredHeight(w);
        if (pref != lastPreferredHeight) {
            lastPreferredHeight = pref;
            if (onPreferredHeightChanged)
                onPreferredHeightChanged(pref);
        }
        resized();
        repaint();
    }

    SonobusAudioProcessor& processor;
    std::function<void()> onToggleLocalServer;
    Label introLabel;
    Label opt1Title, opt1Body;
    Label opt2Title, opt2Body;
    Label opt3Title, opt3Body;
    Label localSectionTitle, localStatusLabel, localErrorLabel;
    RoomButton localToggleButton{RoomButton::Style::primary};
    Array<Rectangle<int>> cardRects;
    bool serverRunning = false;
    String serverErrorText;
    int lastPreferredHeight = 0;
};

// Active Live mode indicator shown in the in-room Stage top bar.
class LiveModePill final : public Component, public SettableTooltipClient
{
public:
    LiveModePill() { setInterceptsMouseClicks(false, false); }

    void refreshLocalizedText()
    {
        text = TRANS("Live mode");
        setTitle(text);
        setTooltip(text);
        repaint();
    }

    int preferredWidth() const
    {
        const int textW = GlyphArrangement::getStringWidthInt(roomFont(12.5f, Font::bold), text);
        return 16 + 16 + 2 + textW + 14;
    }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        g.setColour(latencyWarn.withAlpha(0.20f));
        g.fillRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
        g.setColour(latencyWarn.withAlpha(0.78f));
        g.drawRoundedRectangle(bounds, bounds.getHeight() * 0.5f, 1.0f);
        const auto iconArea = juce::Rectangle<float>(bounds.getX() + 8.0f, bounds.getCentreY() - 5.0f, 12.0f, 10.0f);
        RoomButton::drawIcon(g, RoomButton::Icon::eyeSlash, iconArea, latencyWarn.brighter(0.25f));
        g.setColour(latencyWarn.brighter(0.25f));
        g.setFont(roomFont(12.5f, Font::bold));
        g.drawText(text, getLocalBounds().withTrimmedLeft(38), Justification::centredLeft, false);
    }

private:
    String text = TRANS("Live mode");
};

// ---------------------------------------------------------------------------
// PR4: Local Backing Playlist drawer view (outside-mixer)
// ---------------------------------------------------------------------------
class BackingPlaylistView final : public Component,
                                  private Timer,
                                  public FileDragAndDropTarget,
                                  public roomdrawer::ResponsiveDrawerContent
{
public:
    explicit BackingPlaylistView(SonobusAudioProcessor& p) : processor(p)
    {
        setOpaque(false);

        addButton.setButtonText(TRANS("Add tracks..."));
        addButton.setTitle(TRANS("Add tracks..."));
        addButton.setTooltip(TRANS("Add audio files to the backing playlist"));
        addButton.onClick = [this] { openAddChooser(); };
        addAndMakeVisible(addButton);

        hintLabel.setJustificationType(Justification::centredLeft);
        hintLabel.setFont(roomFont(11.5f));
        hintLabel.setColour(Label::textColourId, textMuted);
        hintLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(hintLabel);

        modeCaption.setJustificationType(Justification::centredLeft);
        modeCaption.setFont(roomFont(12.0f));
        modeCaption.setColour(Label::textColourId, textSecondary);
        addAndMakeVisible(modeCaption);

        modeBox.setColour(ComboBox::backgroundColourId, Colour(0xff211d2d));
        modeBox.setColour(ComboBox::textColourId, textPrimary);
        modeBox.setColour(ComboBox::outlineColourId, Colour(0x2affffff));
        modeBox.setColour(ComboBox::arrowColourId, textSecondary);
        modeBox.setTooltip(TRANS("Playback mode"));
        modeBox.addItem(TRANS("Stop at end"), 1);
        modeBox.addItem(TRANS("Continue"), 2);
        modeBox.addItem(TRANS("Repeat one"), 3);
        modeBox.addItem(TRANS("Repeat playlist"), 4);
        modeBox.onChange = [this] {
            const int id = modeBox.getSelectedId();
            if (id >= 1 && id <= 4)
                processor.setBackingPlaylistMode(static_cast<roombacking::BackingPlaybackMode>(id - 1));
        };
        addAndMakeVisible(modeBox);

        emptyLabel.setJustificationType(Justification::centred);
        emptyLabel.setFont(roomFont(12.5f));
        emptyLabel.setColour(Label::textColourId, textMuted);
        emptyLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(emptyLabel);

        countLabel.setJustificationType(Justification::centredLeft);
        countLabel.setFont(roomFont(12.0f, Font::bold));
        countLabel.setColour(Label::textColourId, textSecondary);
        addAndMakeVisible(countLabel);

        clearButton.setButtonText(TRANS("Clear playlist"));
        clearButton.setTitle(TRANS("Clear playlist"));
        clearButton.setTooltip(TRANS("Clear playlist"));
        clearButton.onClick = [this] { handleClearClicked(); };
        addAndMakeVisible(clearButton);

        noteLabel.setFont(roomFont(11.5f));
        noteLabel.setColour(textMuted);
        addAndMakeVisible(noteLabel);

        installStaticText();
        refreshModelNow();
        startTimerHz(10);
    }

    std::function<void()> onPlaylistChanged;

    void setPreferredDrawerHeightCallback(std::function<void(int)> callback) override
    {
        onPreferredHeightChanged = std::move(callback);
    }

    int preferredDrawerHeightForWidth(int width) const override
    {
        const int w = width > 0 ? width : 360;
        const auto& tracks = processor.getBackingPlaylist().tracks();
        const int n = static_cast<int>(tracks.size());
        const int noteH = noteLabel.textHeightForWidth(std::max(120, w - 32));
        int h = 12 + 34 + 10 + 30 + 12 + n * rowHeight + 12 + 32 + 8 + noteH + 12;
        if (n == 0)
            h += 52;
        return std::max(220, h);
    }

    void refreshLocalizedText()
    {
        installStaticText();
        clearButton.setButtonText(clearArmed ? TRANS("Click again to clear") : TRANS("Clear playlist"));
        clearButton.setTitle(clearButton.getButtonText());
        for (auto& row : rows)
            if (row)
                row->refreshLocalizedText();
        updateCountLabel();
        notifyPreferredHeight();
        resized();
        repaint();
    }

    void paint(Graphics& g) override
    {
        if (dragHighlight) {
            auto b = getLocalBounds().toFloat().reduced(4.0f);
            g.setColour(Colour(0xff34b3c8).withAlpha(0.12f));
            g.fillRoundedRectangle(b, 10.0f);
            g.setColour(Colour(0xff34b3c8));
            g.drawRoundedRectangle(b, 10.0f, 1.5f);
        }
    }

    void paintOverChildren(Graphics& g) override
    {
        if (dragFromIndex >= 0 && dragTargetIndex >= 0 && dragTargetIndex != dragFromIndex) {
            const int n = static_cast<int>(rows.size());
            if (dragTargetIndex >= 0 && dragTargetIndex < n) {
                const int y = rowsArea.getY() + dragTargetIndex * rowHeight +
                              (dragTargetIndex > dragFromIndex ? rowHeight - 2 : 0);
                g.setColour(Colour(0xff34b3c8));
                g.fillRoundedRectangle(static_cast<float>(rowsArea.getX()), static_cast<float>(y) - 1.0f,
                                       static_cast<float>(rowsArea.getWidth()), 2.0f, 1.0f);
            }
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 12);
        auto addRow = area.removeFromTop(34);
        addButton.setBounds(addRow.removeFromLeft(132));
        addRow.removeFromLeft(10);
        hintLabel.setBounds(addRow);
        area.removeFromTop(10);

        auto modeRow = area.removeFromTop(30);
        modeCaption.setBounds(modeRow.removeFromLeft(96));
        modeBox.setBounds(modeRow);

        area.removeFromTop(12);

        const int noteW = std::max(120, area.getWidth());
        const int noteH = noteLabel.textHeightForWidth(noteW);
        noteLabel.setBounds(area.removeFromBottom(noteH));
        area.removeFromBottom(8);
        auto footerRow = area.removeFromBottom(32);
        clearButton.setBounds(footerRow.removeFromRight(168));
        footerRow.removeFromRight(8);
        countLabel.setBounds(footerRow);
        area.removeFromBottom(12);

        rowsArea = area;
        if (rows.empty()) {
            emptyLabel.setBounds(rowsArea.withHeight(std::min(rowsArea.getHeight(), 44)).translated(0, 14));
            emptyLabel.setVisible(true);
        } else {
            emptyLabel.setVisible(false);
            emptyLabel.setBounds({});
        }
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            rows[static_cast<std::size_t>(i)]->setBounds(rowsArea.getX(), rowsArea.getY() + i * rowHeight,
                                                         rowsArea.getWidth(), rowHeight - 2);
        }
    }

    // FileDragAndDropTarget (whole drawer accepts drops)
    bool isInterestedInFileDrag(const StringArray& files) override
    {
        for (const auto& f : files)
            if (roombacking::RoomBackingTrackPlayer::isSupportedAudioFileExtension(f))
                return true;
        return false;
    }

    void fileDragEnter(const StringArray&, int, int) override
    {
        dragHighlight = true;
        repaint();
    }

    void fileDragExit(const StringArray&) override
    {
        dragHighlight = false;
        repaint();
    }

    void filesDropped(const StringArray& files, int, int) override
    {
        dragHighlight = false;
        repaint();
        if (!files.isEmpty())
            addPaths(files);
    }

private:
    static constexpr int rowHeight = 46;

    class WrappedNote final : public Component
    {
    public:
        void setFont(const Font& f) { font = f; }
        void setColour(Colour c) { colour = c; }
        void setText(const String& t) { text = t; }
        int textHeightForWidth(int width) const
        {
            if (text.isEmpty() || width <= 0)
                return 0;
            AttributedString as;
            as.append(text, font, colour);
            as.setWordWrap(AttributedString::byWord);
            TextLayout tl;
            tl.createLayout(as, static_cast<float>(width));
            return std::max(14, static_cast<int>(std::ceil(tl.getHeight())) + 2);
        }
        void paint(Graphics& g) override
        {
            if (text.isEmpty() || getWidth() <= 0)
                return;
            AttributedString as;
            as.append(text, font, colour);
            as.setWordWrap(AttributedString::byWord);
            TextLayout tl;
            tl.createLayout(as, static_cast<float>(getWidth()));
            tl.draw(g, Rectangle<float>(0.0f, 0.0f, static_cast<float>(getWidth()), static_cast<float>(getHeight())));
        }

    private:
        Font font = roomFont(11.5f);
        Colour colour = textMuted;
        String text;
    };

    class TrackRow final : public Component
    {
    public:
        TrackRow(BackingPlaylistView& ownerIn, int indexIn, const std::string& pathIn)
            : owner(ownerIn), processor(ownerIn.processor), index(indexIn), path(pathIn)
        {
            const String fileText = String::fromUTF8(path.c_str());
            title = File(fileText).getFileName();
            if (title.isEmpty())
                title = fileText.isEmpty() ? TRANS("No Track") : fileText;
            missing = !roombacking::BackingPlaylistModel::fileExists(path);
            setMouseCursor(MouseCursor::PointingHandCursor);

            menuButton.setButtonText(String::charToString(0x22EE));
            menuButton.setTooltip(TRANS("Track options"));
            menuButton.setTitle(TRANS("Track options"));
            menuButton.onClick = [this] { showMenu(); };
            addAndMakeVisible(menuButton);
        }

        void refreshLocalizedText()
        {
            menuButton.setTooltip(TRANS("Track options"));
            menuButton.setTitle(TRANS("Track options"));
        }

        void refreshMissing()
        {
            const bool nowMissing = !roombacking::BackingPlaylistModel::fileExists(path);
            if (nowMissing != missing) {
                missing = nowMissing;
                repaint();
            }
        }

        void resized() override { menuButton.setBounds(getWidth() - 30, (getHeight() - 24) / 2, 26, 24); }

        void mouseEnter(const MouseEvent& e) override
        {
            Component::mouseEnter(e);
            repaint();
        }
        void mouseExit(const MouseEvent& e) override
        {
            Component::mouseExit(e);
            repaint();
        }

        void mouseDown(const MouseEvent& e) override
        {
            if (e.x < dragHandleWidth) {
                dragging = true;
                dragDeltaY = 0;
                setMouseCursor(MouseCursor::DraggingHandCursor);
                owner.beginRowDrag(index);
            } else {
                Component::mouseDown(e);
            }
        }

        void mouseDrag(const MouseEvent& e) override
        {
            if (!dragging)
                return;
            dragDeltaY = e.getDistanceFromDragStartY();
            owner.updateRowDrag(index, dragDeltaY);
        }

        void mouseUp(const MouseEvent& e) override
        {
            if (dragging) {
                dragging = false;
                setMouseCursor(MouseCursor::PointingHandCursor);
                const int delta = dragDeltaY;
                dragDeltaY = 0;
                owner.finishRowDrag(index, delta);
                return;
            }
            if (e.mouseWasClicked() && !menuButton.getBounds().contains(e.getPosition()))
                owner.playTrack(index);
        }

        void paint(Graphics& g) override
        {
            auto b = getLocalBounds().reduced(0, 1).toFloat();
            const bool selected = processor.getBackingPlaylist().selectedIndex() == index;
            const bool playing = selected && processor.isBackingTrackPlaying();
            if (selected) {
                g.setColour(Colour(0x24ffffff));
                g.fillRoundedRectangle(b, 6.0f);
            } else if (isMouseOver()) {
                g.setColour(Colour(0x12ffffff));
                g.fillRoundedRectangle(b, 6.0f);
            }
            if (playing) {
                g.setColour(Colour(0xff34b3c8));
                g.fillRoundedRectangle(b.getX() + 1.0f, b.getY() + 6.0f, 2.5f, b.getHeight() - 12.0f, 1.25f);
            }

            g.setColour(selected ? textSecondary : textMuted.withAlpha(0.75f));
            const float hx = 11.0f;
            const float cy = b.getCentreY();
            for (int k = -1; k <= 1; ++k)
                g.fillRoundedRectangle(hx, cy + static_cast<float>(k) * 4.0f - 0.75f, 9.0f, 1.5f, 0.75f);

            auto textArea = getLocalBounds().reduced(0, 1);
            textArea.removeFromLeft(28);
            textArea.removeFromRight(34);
            if (missing) {
                auto topLine = textArea.removeFromTop(textArea.getHeight() / 2 + 2);
                g.setColour(textMuted);
                g.setFont(roomFont(12.0f));
                g.drawFittedText(title, topLine, Justification::centredLeft, 1);
                g.setColour(redDestruct.withAlpha(0.9f));
                g.setFont(roomFont(10.5f));
                g.drawFittedText(TRANS("File not found"), textArea, Justification::centredLeft, 1);
            } else {
                g.setColour(selected ? textPrimary : textPrimary.withMultipliedAlpha(0.92f));
                g.setFont(roomFont(12.5f, selected ? Font::bold : Font::plain));
                g.drawFittedText(title, textArea, Justification::centredLeft, 1);
            }
        }

    private:
        static constexpr int dragHandleWidth = 24;

        void showMenu()
        {
            auto& pl = processor.getBackingPlaylist();
            if (index < 0 || index >= pl.trackCount())
                return;
            PopupMenu menu;
            menu.addItem(1, TRANS("Move up"), index > 0);
            menu.addItem(2, TRANS("Move down"), index < pl.trackCount() - 1);
            menu.addSeparator();
            menu.addItem(3, TRANS("Remove"));
            Component::SafePointer<BackingPlaylistView> safeOwner(&owner);
            const int idx = index;
            menu.showMenuAsync(PopupMenu::Options().withTargetComponent(&menuButton), [safeOwner, idx](int result) {
                if (safeOwner && result > 0)
                    safeOwner->handleRowMenu(idx, result);
            });
        }

        BackingPlaylistView& owner;
        SonobusAudioProcessor& processor;
        int index = 0;
        std::string path;
        String title;
        bool missing = false;
        bool dragging = false;
        int dragDeltaY = 0;
        RoomButton menuButton{RoomButton::Style::ghost};
    };

    void installStaticText()
    {
        addButton.setButtonText(TRANS("Add tracks..."));
        addButton.setTitle(TRANS("Add tracks..."));
        addButton.setTooltip(TRANS("Add audio files to the backing playlist"));
        hintLabel.setText(TRANS("or drop audio files here"), dontSendNotification);
        modeCaption.setText(TRANS("Playback mode"), dontSendNotification);
        modeBox.setTooltip(TRANS("Playback mode"));
        if (modeBox.getNumItems() >= 4) {
            modeBox.changeItemText(1, TRANS("Stop at end"));
            modeBox.changeItemText(2, TRANS("Continue"));
            modeBox.changeItemText(3, TRANS("Repeat one"));
            modeBox.changeItemText(4, TRANS("Repeat playlist"));
        }
        emptyLabel.setText(TRANS("No tracks yet"), dontSendNotification);
        noteLabel.setText(TRANS("Backing audio is mixed into what you send; playlists stay on this device."));
        clearButton.setButtonText(clearArmed ? TRANS("Click again to clear") : TRANS("Clear playlist"));
        clearButton.setTitle(clearButton.getButtonText());
        clearButton.setTooltip(TRANS("Clear playlist"));
    }

    void updateCountLabel()
    {
        const int count = processor.getBackingPlaylist().trackCount();
        countLabel.setText(TRANS("%1 tracks").replace("%1", String(count)), dontSendNotification);
    }

    void notifyPreferredHeight()
    {
        if (onPreferredHeightChanged)
            onPreferredHeightChanged(preferredDrawerHeightForWidth(getWidth() > 0 ? getWidth() : 360));
    }

    std::string computeSignature() const
    {
        const auto& pl = processor.getBackingPlaylist();
        std::string sig = std::to_string(pl.selectedIndex()) + ":" +
                          std::to_string(static_cast<int>(pl.playbackMode())) + ":" + std::to_string(pl.trackCount());
        for (int i = 0; i < pl.trackCount(); ++i)
            sig += "|" + pl.trackPath(i) + (pl.isMissing(i) ? ":1" : ":0");
        return sig;
    }

    void rebuildRows()
    {
        if (dragFromIndex >= 0) {
            dragFromIndex = -1;
            dragTargetIndex = -1;
        }
        rows.clear();
        const auto& pl = processor.getBackingPlaylist();
        for (int i = 0; i < pl.trackCount(); ++i) {
            auto row = std::make_unique<TrackRow>(*this, i, pl.trackPath(i));
            addAndMakeVisible(*row);
            rows.push_back(std::move(row));
        }
        lastSignature = computeSignature();
        emptyLabel.setVisible(rows.empty());
        updateCountLabel();
        resized();
        repaint();
    }

    void refreshModelNow()
    {
        rebuildRows();
        const int modeId = static_cast<int>(processor.getBackingPlaylist().playbackMode()) + 1;
        if (modeBox.getSelectedId() != modeId)
            modeBox.setSelectedId(modeId, dontSendNotification);
        notifyPreferredHeight();
    }

    void scheduleRefresh()
    {
        if (refreshScheduled)
            return;
        refreshScheduled = true;
        Component::SafePointer<BackingPlaylistView> safe(this);
        MessageManager::callAsync([safe] {
            if (!safe)
                return;
            safe->refreshScheduled = false;
            safe->refreshModelNow();
        });
    }

    void notifyChanged(bool scheduleRowRefresh)
    {
        if (onPlaylistChanged)
            onPlaylistChanged();
        if (scheduleRowRefresh)
            scheduleRefresh();
        else
            refreshModelNow();
    }

    void playTrack(int index)
    {
        processor.playBackingPlaylistTrack(index);
        notifyChanged(true);
    }

    void handleRowMenu(int index, int result)
    {
        if (index < 0 || index >= processor.getBackingPlaylist().trackCount())
            return;
        if (result == 1)
            processor.moveBackingPlaylistTrackUp(index);
        else if (result == 2)
            processor.moveBackingPlaylistTrackDown(index);
        else if (result == 3)
            processor.removeBackingPlaylistTrack(index);
        else
            return;
        notifyChanged(true);
    }

    void beginRowDrag(int index)
    {
        dragFromIndex = index;
        dragTargetIndex = index;
        repaint();
    }

    void updateRowDrag(int index, int deltaY)
    {
        const int n = static_cast<int>(rows.size());
        if (n <= 0) {
            dragTargetIndex = index;
            return;
        }
        const int target = std::clamp(
            index + static_cast<int>(std::lround(static_cast<double>(deltaY) / static_cast<double>(rowHeight))), 0,
            n - 1);
        if (target != dragTargetIndex) {
            dragTargetIndex = target;
            repaint();
        }
    }

    void finishRowDrag(int index, int deltaY)
    {
        const int n = static_cast<int>(rows.size());
        const int from = dragFromIndex >= 0 ? dragFromIndex : index;
        int target = from;
        if (n > 0) {
            target = std::clamp(
                from + static_cast<int>(std::lround(static_cast<double>(deltaY) / static_cast<double>(rowHeight))), 0,
                n - 1);
        }
        dragFromIndex = -1;
        dragTargetIndex = -1;
        repaint();
        if (target != from && from >= 0 && target >= 0 && target < n) {
            processor.moveBackingPlaylistTrack(from, target);
            notifyChanged(true);
        }
    }

    void addPaths(const StringArray& paths)
    {
        processor.addBackingPlaylistFiles(paths);
        notifyChanged(false);
    }

    void openAddChooser()
    {
        auto wildcards = processor.getBackingTrackWildcardFilters();
        if (wildcards.isEmpty())
            wildcards = "*.wav;*.flac;*.ogg;*.aiff;*.aif;*.mp3;*.m4a;*.aac";
        chooser = std::make_unique<FileChooser>(TRANS("Select Backing Tracks"),
                                                File::getSpecialLocation(File::userMusicDirectory), wildcards);
        Component::SafePointer<BackingPlaylistView> safe(this);
        chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles |
                                 FileBrowserComponent::canSelectMultipleItems,
                             [safe](const FileChooser& fc) {
                                 if (!safe)
                                     return;
                                 const auto results = fc.getResults();
                                 if (results.isEmpty())
                                     return;
                                 StringArray paths;
                                 for (const auto& f : results)
                                     paths.add(f.getFullPathName());
                                 safe->addPaths(paths);
                             });
    }

    void handleClearClicked()
    {
        if (!clearArmed) {
            clearArmed = true;
            clearDeadlineMs = Time::getMillisecondCounterHiRes() + 3000.0;
            clearButton.setButtonText(TRANS("Click again to clear"));
            clearButton.setTitle(clearButton.getButtonText());
            return;
        }
        clearArmed = false;
        clearDeadlineMs = 0.0;
        processor.clearBackingPlaylist();
        clearButton.setButtonText(TRANS("Clear playlist"));
        clearButton.setTitle(clearButton.getButtonText());
        notifyChanged(false);
    }

    void timerCallback() override
    {
        if (clearArmed && Time::getMillisecondCounterHiRes() >= clearDeadlineMs) {
            clearArmed = false;
            clearDeadlineMs = 0.0;
            clearButton.setButtonText(TRANS("Clear playlist"));
            clearButton.setTitle(clearButton.getButtonText());
        }
        for (auto& row : rows)
            if (row)
                row->refreshMissing();
        if (computeSignature() != lastSignature)
            refreshModelNow();
        const bool playing = processor.isBackingTrackPlaying();
        if (playing != lastPlaying) {
            lastPlaying = playing;
            for (auto& row : rows)
                if (row)
                    row->repaint();
        }
    }

    SonobusAudioProcessor& processor;
    RoomButton addButton{RoomButton::Style::primary};
    Label hintLabel;
    Label modeCaption;
    ComboBox modeBox;
    Label emptyLabel;
    Label countLabel;
    RoomButton clearButton{RoomButton::Style::danger};
    WrappedNote noteLabel;
    std::vector<std::unique_ptr<TrackRow>> rows;
    Rectangle<int> rowsArea;
    std::string lastSignature;
    std::unique_ptr<FileChooser> chooser;
    std::function<void(int)> onPreferredHeightChanged;
    bool clearArmed = false;
    double clearDeadlineMs = 0.0;
    bool dragHighlight = false;
    int dragFromIndex = -1;
    int dragTargetIndex = -1;
    bool refreshScheduled = false;
    bool lastPlaying = false;
};

// ---------------------------------------------------------------------------
// PR4: Stage floating Mini Player bar (outside the mixer)
// ---------------------------------------------------------------------------
class MiniTitleButton final : public Button
{
public:
    MiniTitleButton() : Button("miniTitle")
    {
        setMouseCursor(MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void setText(const String& t)
    {
        text = t;
        setTitle(t);
        repaint();
    }
    const String& getText() const noexcept { return text; }

    void paintButton(Graphics& g, bool hovered, bool pressed) override
    {
        auto b = getLocalBounds().toFloat();
        if (hovered || pressed) {
            g.setColour(Colour(pressed ? 0x1affffff : 0x12ffffff));
            g.fillRoundedRectangle(b, 6.0f);
        }
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(b.reduced(1.0f), 6.0f, 1.6f);
        }
        const auto font = roomFont(13.0f, Font::bold);
        g.setFont(font);
        g.setColour(textPrimary);
        const int maxW = std::max(0, getWidth() - 12);
        g.drawFittedText(elide(text, font, maxW), getLocalBounds().reduced(6, 0), Justification::centredLeft, 1);
    }

private:
    static String elide(const String& t, const Font& font, int maxWidth)
    {
        const String ellipsis = String::charToString(0x2026);
        if (t.isEmpty() || maxWidth <= 0)
            return {};
        if (GlyphArrangement::getStringWidthInt(font, t) <= maxWidth)
            return t;
        String truncated = t;
        while (truncated.isNotEmpty()) {
            truncated = truncated.dropLastCharacters(1);
            if (GlyphArrangement::getStringWidthInt(font, truncated + ellipsis) <= maxWidth)
                return truncated + ellipsis;
        }
        return ellipsis;
    }

    String text;
};

class BackingMiniPlayerBar final : public Component, private Timer
{
public:
    static constexpr int barHeight = 56;

    explicit BackingMiniPlayerBar(SonobusAudioProcessor& p) : processor(p)
    {
        setOpaque(false);

        playButton.setButtonText(TRANS("Play"));
        playButton.setTitle(TRANS("Play"));
        playButton.setTooltip(TRANS("Play / Pause Backing Track"));
        playButton.onClick = [this] {
            if (onPlayPause)
                onPlayPause();
            refresh();
        };
        addAndMakeVisible(playButton);

        titleButton.setTooltip(TRANS("Open backing playlist"));
        titleButton.onClick = [this] {
            if (onOpenDrawer)
                onOpenDrawer();
        };
        addAndMakeVisible(titleButton);

        timeLabel.setJustificationType(Justification::centredRight);
        timeLabel.setFont(roomFont(11.5f));
        timeLabel.setColour(Label::textColourId, textSecondary);
        timeLabel.setText("00:00 / 00:00", dontSendNotification);
        timeLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(timeLabel);

        seekSlider.setSliderStyle(Slider::LinearHorizontal);
        seekSlider.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
        seekSlider.setRange(0.0, 1.0, 0.001);
        seekSlider.setColour(Slider::trackColourId, Colour(0xff34b3c8));
        seekSlider.setColour(Slider::backgroundColourId, Colour(0x33ffffff));
        seekSlider.setColour(Slider::thumbColourId, textPrimary);
        seekSlider.setTooltip(TRANS("Seek Backing Track Position"));
        seekSlider.onDragStart = [this] { userSeeking = true; };
        seekSlider.onDragEnd = [this] {
            userSeeking = false;
            processor.seekBackingTrackNormalized(seekSlider.getValue());
            refresh();
        };
        seekSlider.onValueChange = [this] {
            if (userSeeking) {
                const double dur = processor.getBackingTrackDurationSeconds();
                timeLabel.setText(formatTime(seekSlider.getValue() * dur) + " / " + formatTime(dur),
                                  dontSendNotification);
            }
        };
        addAndMakeVisible(seekSlider);

        volumeSlider.setSliderStyle(Slider::LinearHorizontal);
        volumeSlider.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
        volumeSlider.setRange(0.0, 1.0, 0.01);
        volumeSlider.setColour(Slider::trackColourId, Colour(0xff34b3c8));
        volumeSlider.setColour(Slider::backgroundColourId, Colour(0x33ffffff));
        volumeSlider.setColour(Slider::thumbColourId, textPrimary);
        volumeSlider.setTooltip(TRANS("Backing Track Gain"));
        volumeSlider.onDragStart = [this] { volumeDragging = true; };
        volumeSlider.onDragEnd = [this] {
            volumeDragging = false;
            processor.setBackingPlaylistVolume(volumeSlider.getValue());
        };
        volumeSlider.onValueChange = [this] {
            const double v = volumeSlider.getValue();
            processor.getBackingPlaylist().setVolume(v);
            processor.setBackingTrackGain(static_cast<float>(v));
            if (!volumeDragging)
                processor.setBackingPlaylistVolume(v);
        };
        addChildComponent(volumeSlider);

        volumeButton.setButtonText(TRANS("Volume"));
        volumeButton.setTitle(TRANS("Volume"));
        volumeButton.setTooltip(TRANS("Backing Track Gain"));
        volumeButton.onClick = [this] { showVolumePopover(); };
        addChildComponent(volumeButton);

        sendButton.setClickingTogglesState(true);
        sendButton.setButtonText(TRANS("Send to Room"));
        sendButton.setTitle(TRANS("Send to Room"));
        sendButton.setTooltip(TRANS("Broadcast backing track to all room members"));
        sendButton.onClick = [this] {
            processor.getUndoManager().beginNewTransaction(TRANS("Send Backing Track to Room"));
        };
        sendToRoomAttach = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            processor.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackSendToRoom, sendButton);
        addAndMakeVisible(sendButton);

        playlistButton.setButtonText(TRANS("Playlist"));
        playlistButton.setTitle(TRANS("Open backing playlist"));
        playlistButton.setTooltip(TRANS("Open backing playlist"));
        playlistButton.onClick = [this] {
            if (onOpenDrawer)
                onOpenDrawer();
        };
        addAndMakeVisible(playlistButton);

        refreshLocalizedText();
    }

    ~BackingMiniPlayerBar() override { stopTimer(); }

    std::function<void()> onPlayPause;
    std::function<void()> onOpenDrawer;

    void refreshLocalizedText()
    {
        const bool playing = processor.isBackingTrackPlaying();
        lastPlaying = playing;
        playButton.setButtonText(playing ? TRANS("Pause") : TRANS("Play"));
        playButton.setTitle(playButton.getButtonText());
        playButton.setTooltip(TRANS("Play / Pause Backing Track"));
        volumeButton.setButtonText(TRANS("Volume"));
        volumeButton.setTitle(TRANS("Volume"));
        volumeButton.setTooltip(TRANS("Backing Track Gain"));
        volumeSlider.setTooltip(TRANS("Backing Track Gain"));
        sendButton.setButtonText(TRANS("Send to Room"));
        sendButton.setTitle(TRANS("Send to Room"));
        sendButton.setTooltip(TRANS("Broadcast backing track to all room members"));
        playlistButton.setButtonText(TRANS("Playlist"));
        playlistButton.setTitle(TRANS("Open backing playlist"));
        playlistButton.setTooltip(TRANS("Open backing playlist"));
        titleButton.setTooltip(TRANS("Open backing playlist"));
        seekSlider.setTooltip(TRANS("Seek Backing Track Position"));
        refresh();
        repaint();
    }

    void refresh()
    {
        if (!isVisible())
            return;
        auto& pl = processor.getBackingPlaylist();
        const bool playing = processor.isBackingTrackPlaying();
        if (playing != lastPlaying) {
            lastPlaying = playing;
            playButton.setButtonText(playing ? TRANS("Pause") : TRANS("Play"));
            playButton.setTitle(playButton.getButtonText());
        }

        const int sel = pl.selectedIndex();
        String newTitle;
        if (sel >= 0) {
            const String fileText = String::fromUTF8(pl.trackPath(sel).c_str());
            newTitle = File(fileText).getFileName();
            if (newTitle.isEmpty())
                newTitle = fileText;
        }
        if (newTitle.isEmpty())
            newTitle = TRANS("No Track");
        if (newTitle != titleButton.getText())
            titleButton.setText(newTitle);

        const double dur = processor.getBackingTrackDurationSeconds();
        const double cur = processor.getBackingTrackCurrentSeconds();
        if (!userSeeking) {
            const double prog = processor.getBackingTrackProgressNormalized();
            if (std::abs(seekSlider.getValue() - prog) > 0.001)
                seekSlider.setValue(prog, dontSendNotification);
            const String timeText = formatTime(cur) + " / " + formatTime(dur);
            if (timeLabel.getText() != timeText)
                timeLabel.setText(timeText, dontSendNotification);
        }

        if (!volumeDragging) {
            const double v = pl.volume();
            if (std::abs(volumeSlider.getValue() - v) > 0.005)
                volumeSlider.setValue(v, dontSendNotification);
        }
    }

    void paint(Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(Colour(0xdd1c1827));
        g.fillRoundedRectangle(b, 14.0f);
        g.setColour(Colour(0x2affffff));
        g.drawRoundedRectangle(b.reduced(0.5f), 14.0f, 1.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10, 10);
        playButton.setBounds(r.removeFromLeft(54));
        r.removeFromLeft(8);

        playlistButton.setBounds(r.removeFromRight(78));
        r.removeFromRight(6);
        sendButton.setBounds(r.removeFromRight(110));
        r.removeFromRight(6);

        const bool inlineVolume = getWidth() >= 640;
        volumeSlider.setVisible(inlineVolume);
        volumeButton.setVisible(!inlineVolume);
        if (inlineVolume) {
            volumeSlider.setBounds(r.removeFromRight(84).reduced(0, 9));
            r.removeFromRight(6);
            volumeButton.setBounds({});
        } else {
            volumeButton.setBounds(r.removeFromRight(62).reduced(0, 4));
            volumeSlider.setBounds({});
            r.removeFromRight(6);
        }

        timeLabel.setBounds(r.removeFromRight(96));
        r.removeFromRight(6);

        const int avail = r.getWidth();
        if (avail > 0) {
            int titleW = std::clamp(static_cast<int>(std::lround(static_cast<double>(avail) * 0.42)), 48, 240);
            if (avail - titleW < 80)
                titleW = std::max(0, avail - 80);
            titleW = std::min(titleW, avail);
            titleButton.setBounds(r.removeFromLeft(titleW).reduced(0, 4));
            if (r.getWidth() > 0) {
                r.removeFromLeft(6);
                seekSlider.setBounds(r.reduced(0, 7));
            } else {
                seekSlider.setBounds({});
            }
        } else {
            titleButton.setBounds({});
            seekSlider.setBounds({});
        }
    }

    void visibilityChanged() override
    {
        if (isVisible()) {
            refresh();
            startTimerHz(10);
        } else {
            stopTimer();
        }
    }

private:
    class VolumePopover final : public Component
    {
    public:
        explicit VolumePopover(SonobusAudioProcessor& p) : processor(p)
        {
            setOpaque(true);
            slider.setSliderStyle(Slider::LinearHorizontal);
            slider.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
            slider.setRange(0.0, 1.0, 0.01);
            slider.setColour(Slider::trackColourId, Colour(0xff34b3c8));
            slider.setColour(Slider::backgroundColourId, Colour(0x33ffffff));
            slider.setColour(Slider::thumbColourId, textPrimary);
            slider.setValue(processor.getBackingPlaylist().volume(), dontSendNotification);
            slider.onValueChange = [this] { processor.setBackingPlaylistVolume(slider.getValue()); };
            addAndMakeVisible(slider);
            setSize(208, 48);
        }
        void paint(Graphics& g) override
        {
            g.fillAll(Colour(0xf21c1827));
            g.setColour(textSecondary);
            g.setFont(roomFont(11.5f));
            g.drawText(TRANS("Volume"), 12, 0, 58, getHeight(), Justification::centredLeft, false);
        }
        void resized() override { slider.setBounds(72, 10, getWidth() - 84, getHeight() - 20); }

    private:
        SonobusAudioProcessor& processor;
        Slider slider;
    };

    static String formatTime(double seconds)
    {
        const int totalSec = std::max(0, static_cast<int>(std::floor(seconds)));
        const int mins = totalSec / 60;
        const int secs = totalSec % 60;
        return String::formatted("%02d:%02d", mins, secs);
    }

    void showVolumePopover()
    {
        auto popup = std::make_unique<VolumePopover>(processor);
        CallOutBox::launchAsynchronously(std::move(popup), volumeButton.getScreenBounds(), nullptr);
    }

    void timerCallback() override { refresh(); }

    SonobusAudioProcessor& processor;
    RoomButton playButton{RoomButton::Style::primary};
    MiniTitleButton titleButton;
    Label timeLabel;
    Slider seekSlider;
    Slider volumeSlider;
    RoomButton volumeButton{RoomButton::Style::ghost};
    RoomButton sendButton{RoomButton::Style::pill};
    RoomButton playlistButton{RoomButton::Style::ghost};
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> sendToRoomAttach;
    bool userSeeking = false;
    bool volumeDragging = false;
    bool lastPlaying = false;
};

} // namespace

class SonobusAudioProcessorEditor::RoomSurface : public Component, private Timer
{
    struct AvatarImportResult {
        enum class Error { none, readFailed, saveFailed };
        Error error = Error::none;
        roomavatar::ImageBuffer image;
        bool succeeded() const noexcept { return error == Error::none && image.isValid(); }
    };

public:
    explicit RoomSurface(SonobusAudioProcessor& processorIn,
                         std::function<AudioDeviceManager*()> getAudioDeviceManagerFnIn = {})
        : processor(processorIn),
          getAudioDeviceManagerFn(std::move(getAudioDeviceManagerFnIn)),
          meter(processorIn.getSendMeterSource())
    {
        setLookAndFeel(&look);
        setOpaque(true);

        title.setFont(roomFont(30.0f, Font::bold));
        title.setColour(Label::textColourId, textPrimary);
        title.setInterceptsMouseClicks(false, false);
        for (auto* label : {&subtitle, &nameLabel, &serverLabel, &codeLabel, &roomNameLabel, &recentsHeaderLabel,
                            &joinHintLabel, &localServerStatusLabel, &waiting, &inputLabel})
            label->setColour(Label::textColourId, textSecondary);
        for (auto* label : {&subtitle, &nameLabel, &serverLabel, &codeLabel, &roomNameLabel, &recentsHeaderLabel,
                            &waiting, &inputLabel})
            label->setFont(roomFont(14.0f));
        for (auto* label : {&nameLabel, &serverLabel, &codeLabel, &roomNameLabel, &recentsHeaderLabel})
            label->setFont(roomFont(12.0f, Font::bold).withExtraKerningFactor(0.05f));
        joinHintLabel.setFont(roomFont(12.0f));
        joinHintLabel.setColour(Label::textColourId, textMuted);
        joinHintLabel.setJustificationType(Justification::centredLeft);
        joinHintLabel.setInterceptsMouseClicks(false, false);
        identityChipLabel.setFont(roomFont(14.0f, Font::bold));
        identityChipLabel.setColour(Label::textColourId, textPrimary);
        identityChipLabel.setJustificationType(Justification::centredLeft);
        identityChipLabel.setBorderSize(BorderSize<int>(0, 13, 0, 13));
        identityChipLabel.setInterceptsMouseClicks(false, false);
        serverSummaryLabel.setFont(roomFont(16.0f));
        serverSummaryLabel.setColour(Label::textColourId, textPrimary);
        serverSummaryLabel.setJustificationType(Justification::centredLeft);
        serverSummaryLabel.setBorderSize(BorderSize<int>(0, 13, 0, 13));
        serverSummaryLabel.setInterceptsMouseClicks(false, false);
        clearAllConfirmLabel.setFont(roomFont(12.5f, Font::bold));
        clearAllConfirmLabel.setColour(Label::textColourId, textPrimary);
        clearAllConfirmLabel.setJustificationType(Justification::centredLeft);
        clearAllConfirmLabel.setInterceptsMouseClicks(false, false);
        recentsAutoPruneNote.setFont(roomFont(11.0f));
        recentsAutoPruneNote.setColour(Label::textColourId, textMuted);
        recentsAutoPruneNote.setJustificationType(Justification::centredRight);
        recentsAutoPruneNote.setInterceptsMouseClicks(false, false);
        serverInlineNotice.setFont(roomFont(12.5f));
        serverInlineNotice.setColour(Label::textColourId, redMutedText);
        serverInlineNotice.setJustificationType(Justification::topLeft);
        serverInlineNotice.setInterceptsMouseClicks(false, false);
        serverInlineNotice.setVisible(false);
        localServerStatusLabel.setFont(roomFont(12.5f));
        localServerStatusLabel.setJustificationType(Justification::centredLeft);
        localServerStatusLabel.setInterceptsMouseClicks(false, false);
        intro.setColour(Label::textColourId, textMuted);
        intro.setFont(roomFont(12.0f, Font::bold).withExtraKerningFactor(0.24f));
        intro.setInterceptsMouseClicks(false, false);
        inputLabel.setFont(roomFont(11.5f));
        inputLabel.setColour(Label::textColourId, textMuted);
        inputLabel.setInterceptsMouseClicks(false, false);
        roomLink.setFont(roomFont(14.0f));
        roomLink.setColour(Label::textColourId, violetAccent);
        roomLink.setInterceptsMouseClicks(false, false);

        for (auto* field : { &name, &server, &code, &roomNameInput }) {
            field->setColour(TextEditor::backgroundColourId, fieldBg);
            field->setColour(TextEditor::outlineColourId, edgeControl);
            field->setColour(TextEditor::focusedOutlineColourId, focusRing);
            field->setColour(TextEditor::textColourId, textPrimary);
            field->setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
            field->setColour(TextEditor::highlightedTextColourId, textPrimary);
            field->setColour(CaretComponent::caretColourId, violetAccent);
            field->setFont(roomFont(17.0f));
            field->setIndents(13, 14);
        }
        name.setTitle(TRANS("Your name"));
        name.setInputRestrictions(AooServerConnectionInfo::maxNicknameLength);
        server.setTitle(TRANS("Server address"));
        server.setTextToShowWhenEmpty("host[:port]", textMuted);
        code.setTitle(TRANS("Room code or invite link"));
        code.setTextToShowWhenEmpty("room:CODE@host[:port]", textMuted);
        roomNameInput.setTitle(TRANS("Room name"));
        roomNameInput.setInputRestrictions(RoomTitle::maxCharacters);
        roomNameInput.setTextToShowWhenEmpty(TRANS("Optional room name"), textMuted);
        name.onReturnKey = [this] { commitNameEdit(); };
        name.onEscapeKey = [this] { cancelNameEdit(); };
        name.onFocusLost = [this] { commitNameEdit(); };
        server.onTextChange = [this] {
            if (homeUpdatingLiveFields)
                return;
            if (!liveModeActive() || serverPeek.isRevealing())
                homeServerRaw = server.getText();
        };
        code.onTextChange = [this] {
            if (homeUpdatingLiveFields)
                return;
            if (!liveModeActive() || codePeek.isRevealing())
                homeCodeRaw = code.getText();
        };
        serverPeek.setTitle(TRANS("Hold to reveal"));
        serverPeek.setTooltip(TRANS("Hold to reveal"));
        codePeek.setTitle(TRANS("Hold to reveal"));
        codePeek.setTooltip(TRANS("Hold to reveal"));
        roomLinkPeek.setTitle(TRANS("Hold to reveal"));
        roomLinkPeek.setTooltip(TRANS("Hold to reveal"));
        serverPeek.onRevealChanged = [this](bool) { refreshHomeLiveFields(false); };
        codePeek.onRevealChanged = [this](bool) { refreshHomeLiveFields(false); };
        roomLinkPeek.onRevealChanged = [this](bool) { refreshRoomLinkDisplay(); };
        liveModeButton.setIcon(RoomButton::Icon::eye);
        liveModeButton.setTitle(TRANS("Live mode"));
        liveModeButton.setTooltip(TRANS("Hide server addresses, IPs, ports and room codes"));
        liveModeButton.onClick = [this] {
            processor.setLiveModeEnabled(!processor.isLiveModeEnabled());
            updateLiveModeState();
        };
        changeNameButton.onClick = [this] { beginNameEdit(); };
        createRoomToggle.onClick = [this] { setCreateRoomExpanded(!createRoomExpanded); };
        useCustomServerToggle.onClick = [this] { setUseCustomServerExpanded(!useCustomServer); };
        clearAllRecentsButton.onClick = [this] { beginHomeClearAllConfirmation(); };
        clearAllConfirmButton.onClick = [this] { confirmHomeClearAllRecentRooms(); };
        clearAllConfirmCancelButton.onClick = [this] { cancelHomeClearAllConfirmation(); };

        roomTitleButton.onClick = [this] { beginRenameRoom(); };
        roomTitleEditor.setColour(TextEditor::backgroundColourId, fieldBg);
        roomTitleEditor.setColour(TextEditor::outlineColourId, violetAccent);
        roomTitleEditor.setColour(TextEditor::focusedOutlineColourId, focusRing);
        roomTitleEditor.setColour(TextEditor::textColourId, textPrimary);
        roomTitleEditor.setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
        roomTitleEditor.setColour(TextEditor::highlightedTextColourId, textPrimary);
        roomTitleEditor.setColour(CaretComponent::caretColourId, violetAccent);
        roomTitleEditor.setFont(roomFont(19.0f, Font::bold));
        roomTitleEditor.setIndents(8, 4);
        roomTitleEditor.setInputRestrictions(RoomTitle::maxCharacters);
        roomTitleEditor.setSelectAllWhenFocused(true);
        roomTitleEditor.onReturnKey = [this] { commitRenameRoom(); };
        roomTitleEditor.onEscapeKey = [this] { cancelRenameRoom(); };
        roomTitleEditor.onFocusLost = [this] { commitRenameRoom(); };
        addChildComponent(roomTitleButton);
        addChildComponent(roomTitleEditor);

        mute.setClickingTogglesState(true);
        mute.setIcon(RoomButton::Icon::mic);
        mute.setIconOnly(true);
        leave.setIcon(RoomButton::Icon::leave);
        leave.setIconOnly(true);
        audioSettings.setIcon(RoomButton::Icon::gear);
        audioSettings.setIconOnly(true);
        rebuildRoom.setIcon(RoomButton::Icon::refresh);
        rebuildRoom.setIconOnly(true);
        lockRoomButton.setIcon(RoomButton::Icon::unlock);
        lockRoomButton.setIconOnly(true);
        lockRoomButton.setVisible(false);
        lockRoomButton.onClick = [this] {
            if (!inRoom)
                return;
            if (!processor.isRoomLocked()) {
                if (!processor.canToggleRoomLock())
                    return;
                if (processor.setRoomLocked(true)) {
                    syncRoomLockButton(true);
                    showChip(TRANS("Room locked — new members blocked"));
                } else {
                    syncRoomLockButton(true);
                    const auto host = processor.getRoomLockHost();
                    showChip(host.isNotEmpty() ? TRANS("Room locked by ") + host : TRANS("Unable to change room lock"),
                             roomstatus::Severity::Warning);
                }
                return;
            }
            if (processor.canToggleRoomLock()) {
                openRoomLockPopover();
                return;
            }
            const auto host = processor.getRoomLockHost();
            showChip(host.isNotEmpty() ? TRANS("Room locked by ") + host : TRANS("Room locked"));
        };
        metTopBarButton.setVisible(false);
        metTopBarButton.onClick = [this] {
            processor.getUndoManager().beginNewTransaction(TRANS("Metronome Enabled"));
            const bool nextOn = !processor.isMetronomeEnabled();
            if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMetEnabled))
                p->setValueNotifyingHost(nextOn ? 1.0f : 0.0f);
            if (nextOn)
                setMixerModuleVisibleLocal(roommixer::View::MixerModule::metronome, true);
            syncMetTopBarButton(true);
            lastMetStripActive = processor.isMetronomeActiveForUser();
            resized();
        };
        copy.setIcon(RoomButton::Icon::link);
        copy.setIconOnly(true);
        copyCode.setIcon(RoomButton::Icon::copy);
        copyCode.setIconOnly(true);
        pipButton.setIcon(RoomButton::Icon::pip);
        pipButton.setIconOnly(true);
        pipButton.setTitle(TRANS("Picture-in-Picture"));
        pipButton.setTooltip(TRANS("Picture-in-Picture"));
        muteAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            processor.getValueTreeState(), SonobusAudioProcessor::paramMainSendMute, mute);

        statusBanner.onDismissed = [this] { repaint(); };

        peers.setViewedComponent(&participantList, false);
        peers.setScrollBarsShown(true, false);
        peers.setScrollBarThickness(8);
        peers.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));

        // Unified bottom dock owns the in-room call controls plus the
        // shared-reverb strip tier. The Mixer (bottom-left) and Chat
        // (bottom-right) toggles sit outside the dock so they never overlap.
        for (auto* item : std::initializer_list<Component*>{&inputLabel, &meter, &mute, &leave, &audioSettings,
                                                            &toolsButton, &mixer})
            controls.addAndMakeVisible(item);
        toolsButton.setWantsKeyboardFocus(true);
        toolsButton.setMouseClickGrabsKeyboardFocus(false);
        controls.attachControls(meter, inputLabel);
        sessionModeToggle.onToggle = [this](bool chatMode) {
            processor.setSessionMode(chatMode ? RoomSessionMode::Mode::Chat : RoomSessionMode::Mode::LowLatency, true);
        };
        sessionModeToggle.setVisible(false);
        rebuildRoom.setVisible(false);
        pipButton.setVisible(false);

        recIndicatorButton.setTitle(TRANS("Recording active — click to stop"));
        recIndicatorButton.setTooltip(TRANS("Recording active — click to stop"));
        recIndicatorButton.onClick = [this] {
            if (!processor.isRecordingToFile()) {
                recIndicatorButton.setVisible(false);
                resized();
                return;
            }
            const int stems = processor.getActiveRecordingStemCount();
            processor.stopRecordingToFile();
            const auto dir = processor.getLastRecordingDirectory();
            const String msg = SonobusAudioProcessorEditor::formatRecordingSavedMessage(stems, dir);
            if (dir.exists() && processor.getRecordFinishOpens())
                dir.revealToUser();
            showChip(msg);
            recIndicatorButton.setVisible(false);
            resized();
        };
        addChildComponent(recIndicatorButton);

        language.setTitle(TRANS("Language"));
        language.setTooltip(TRANS("Language"));

        homeViewport.setViewedComponent(&homeContent, false);
        homeViewport.setScrollBarsShown(true, false);
        homeViewport.setScrollBarThickness(8);
        homeViewport.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));
        addAndMakeVisible(homeViewport);

        for (auto* item : std::initializer_list<Component*>{&intro,
                                                            &title,
                                                            &subtitle,
                                                            &nameLabel,
                                                            &name,
                                                            &codeLabel,
                                                            &code,
                                                            &join,
                                                            &joinHintLabel,
                                                            &recentsHeaderLabel,
                                                            &recentsViewAllButton,
                                                            &identityChipLabel,
                                                            &changeNameButton,
                                                            &homeContent.avatarEntryButton,
                                                            &homeContent.avatarCoachMark,
                                                            &clearAllConfirmLabel,
                                                            &clearAllRecentsButton,
                                                            &clearAllConfirmButton,
                                                            &clearAllConfirmCancelButton,
                                                            &recentsAutoPruneNote,
                                                            &serverLabel,
                                                            &serverSummaryLabel,
                                                            &useCustomServerToggle,
                                                            &createRoomToggle,
                                                            &serverHelpButton,
                                                            &server,
                                                            &serverInlineNotice,
                                                            &localServerStatusLabel,
                                                            &localServerButton,
                                                            &useLocalServerButton,
                                                            &roomNameLabel,
                                                            &roomNameInput,
                                                            &create,
                                                            &lobby,
                                                            &micTest,
                                                            &serverPeek,
                                                            &codePeek})
            homeContent.addAndMakeVisible(item);
        homeContent.addMouseListener(this, true);

        homeContent.avatarEntryButton.plusBadge = true;
        homeContent.avatarEntryButton.setTitle(TRANS("Change icon"));
        homeContent.avatarEntryButton.setTooltip(TRANS("Change your icon"));
        homeContent.avatarEntryButton.getImage = [this] { return getAvatarImagePtr(); };
        homeContent.avatarEntryButton.getName = [this] { return currentSelfDisplayName(); };
        homeContent.avatarEntryButton.getMuted = [] { return false; };
        Component::SafePointer<RoomSurface> safeThis(this);
        homeContent.avatarEntryButton.onClick = [safeThis] {
            if (safeThis)
                safeThis->openAvatarPopover(&safeThis->homeContent.avatarEntryButton);
        };
        homeContent.avatarCoachMark.onDismiss = [safeThis] {
            if (safeThis)
                safeThis->dismissAvatarCoachMark();
        };

        ownPeerTile.avatarButton.getImage = [this] { return getAvatarImagePtr(); };
        ownPeerTile.avatarButton.getName = [this] { return currentSelfDisplayName(); };
        ownPeerTile.avatarButton.getMuted = [] { return false; };
        ownPeerTile.getName = [this] { return currentSelfDisplayName(); };
        ownPeerTile.onOpen = [safeThis] {
            if (safeThis)
                safeThis->openAvatarPopover(&safeThis->ownPeerTile);
        };
        participantList.addChildComponent(ownPeerTile);
        ownPeerTile.setVisible(false);
        startupLoadSelfAvatar();

        for (int i = 0; i < maxHomeRecents; ++i) {
            recentRows[i].onClick = [this, i] {
                if (onReconnectRecent)
                    onReconnectRecent(recentRows[i].getConnectionInfo());
            };
            homeContent.addChildComponent(recentRows[i]);
        }

        recentsViewAllButton.setWantsKeyboardFocus(true);
        recentsViewAllButton.setMouseClickGrabsKeyboardFocus(false);
        recentsViewAllButton.onClick = [this] {
            if (onOpenRecents)
                onOpenRecents();
        };

        serverHelpButton.setWantsKeyboardFocus(true);
        serverHelpButton.setMouseClickGrabsKeyboardFocus(false);
        serverHelpButton.onClick = [this] { openServerHelpDrawer(); };

        localServerButton.setWantsKeyboardFocus(true);
        localServerButton.setMouseClickGrabsKeyboardFocus(false);
        localServerButton.onClick = [this] {
            if (onToggleLocalServer)
                onToggleLocalServer();
        };

        useLocalServerButton.setWantsKeyboardFocus(true);
        useLocalServerButton.setMouseClickGrabsKeyboardFocus(false);
        useLocalServerButton.onClick = [this] {
            if (onUseLocalServerAddress)
                onUseLocalServerAddress();
        };

        for (auto* item : std::initializer_list<Component*>{&roomLink, &roomLinkPeek, &waiting, &copy, &copyCode,
                                                            &sessionModeToggle, &metTopBarButton, &lockRoomButton,
                                                            &rebuildRoom, &pipButton, &liveModeButton, &peers,
                                                            &controls, &language, &uiScale, &mixer, &chatButton})
            addAndMakeVisible(item);
        addChildComponent(liveModePill);

        chatButton.setVisible(false);
        addChildComponent(chatBubble);
        chatBubble.onClose = [this] { setChatBubbleOpen(false); };
        chatBubble.onSendMessage = [this](const String& text) {
            if (onSendChatMessage)
                onSendChatMessage(text);
        };

        pipOverlay.onExitPiP = [this] {
            if (onTogglePiP)
                onTogglePiP(false);
        };
        pipOverlay.onOpenChat = [this] {
            if (onTogglePiP)
                onTogglePiP(false);
            setChatBubbleOpen(true);
        };
        pipOverlay.onToggleMute = [this] {
            if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMainSendMute)) {
                const bool currentlyMuted = p->getValue() > 0.5f;
                p->setValueNotifyingHost(currentlyMuted ? 0.0f : 1.0f);
            }
        };

        addChildComponent(statusBanner);
        drawer.onClose = [this] { closeDrawer(); };
        knockBanner.onAllow = [this](const String& user) { admitPendingUser(user); };
        knockBanner.onDismiss = [this](const String& user) { dismissPendingUser(user); };
        addChildComponent(knockBanner);
        addChildComponent(drawerScrim);
        addChildComponent(drawer);

        // Embedded console mixer: lives inside the room surface below the
        // participants area. Its insert / shared-reverb actions route into
        // the side drawer instead of floating windows.
        embeddedMixer = std::make_unique<roommixer::View>(processor,
            [this] { openSharedReverbDrawer(); },
            [this](std::weak_ptr<roompeerreceive::Insert> target, const String& peerName) {
                openPeerInsertsDrawer(std::move(target), peerName);
            },
            [this]() -> StringArray {
                if (JUCEApplicationBase::isStandaloneApp() && getAudioDeviceManagerFn) {
                    if (auto* adm = getAudioDeviceManagerFn()) {
                        if (auto* cad = adm->getCurrentAudioDevice()) {
                            StringArray names;
                            auto activeIns = cad->getActiveInputChannels();
                            auto allNames = cad->getInputChannelNames();
                            for (int ni = 0; ni < allNames.size(); ++ni)
                                if (activeIns[ni])
                                    names.add(allNames[ni]);
                            return names;
                        }
                    }
                }
                return {};
            });
        embeddedMixer->onRecordingMessage = [this](const String& msg) { showChip(msg); };
        toolsButton.setButtonText(TRANS("Tools") + " " + String::fromUTF8("\xE2\x96\xBE"));
        toolsButton.setTitle(TRANS("Tools"));
        toolsButton.setTooltip(TRANS("Tools"));
        toolsButton.onClick = [this] { toggleToolsPopover(); };
        toolsButton.setVisible(true);
        mixer.setVisible(false);
        mixerViewport.setViewedComponent(embeddedMixer.get(), false);
        mixerViewport.setScrollBarsShown(true, true);
        mixerViewport.setScrollBarThickness(10);
        addChildComponent(mixerViewport);
        addAndMakeVisible(mixerHeader);
        mixerHeader.setVisible(false);

        miniPlayer.onPlayPause = [this] {
            auto& pl = processor.getBackingPlaylist();
            if (processor.hasBackingTrack()) {
                processor.toggleBackingTrackPlayPause();
            } else {
                const int sel = pl.selectedIndex();
                const int index = (sel >= 0 && !pl.isMissing(sel)) ? sel : pl.firstPlayableIndex();
                if (index >= 0)
                    processor.playBackingPlaylistTrack(index);
            }
            if (processor.isBackingTrackPlaying())
                setMixerModuleVisibleLocal(roommixer::View::MixerModule::backing, true);
        };
        miniPlayer.onOpenDrawer = [this] { openBackingDrawer(); };
        addChildComponent(miniPlayer);
        miniPlayer.setVisible(false);

        lastBackingPlaying = processor.isBackingTrackPlaying();
        lastSharedReverbHosting = processor.isSharedReverbHosting();
        startTimerHz(10);
        meterTimer.start([this](double) {
            if (!isShowing() || !inRoom)
                return;
            const double nowMs = Time::getMillisecondCounterHiRes();
            if (waiting.isVisible()) {
                const auto dirty = waitingFigureBounds();
                if (!dirty.isEmpty())
                    repaint(dirty);
            }
            meter.tick(nowMs);
            for (auto* tile : participantTiles)
                tile->tick(nowMs);
            const auto metBeat = processor.getMetronomeBeatVisualState();
            metTopBarButton.updateBeatState(metBeat, processor.hasRemoteMetronome());
            controls.updateMetBeatState(metBeat);
        });

        refreshLocalizedText();
    }

    bool handleEscapeKey()
    {
        if (dismissOpenPopovers())
            return true;
        if (dismissStatusOnEscape())
            return true;
        if (mixerExpanded) {
            collapseMixerToStage();
            return true;
        }
        return false;
    }

    bool isMixerExpanded() const { return mixerExpanded; }

    void setMixerExpandedForTest(bool expanded)
    {
        if (mixerExpanded == expanded)
            return;
        if (expanded)
            toggleMixerExpanded();
        else
            collapseMixerToStage();
    }

    bool keyPressed(const KeyPress& key) override
    {
        if (key.isKeyCode(KeyPress::escapeKey) && homeRecentClearConfirmPending) {
            cancelHomeClearAllConfirmation();
            return true;
        }
        if (key.isKeyCode(KeyPress::escapeKey) && handleEscapeKey())
            return true;
        if (inRoom && !editingRoomTitle && !key.getModifiers().isCommandDown() && !key.getModifiers().isCtrlDown() &&
            !key.getModifiers().isAltDown() && (key.getTextCharacter() == 't' || key.getTextCharacter() == 'T') &&
            dynamic_cast<TextEditor*>(Component::getCurrentlyFocusedComponent()) == nullptr) {
            if (!processor.isMetronomeEnabled() && processor.hasRemoteMetronome())
                return false;
            if (processor.tapMetronomeTempo().has_value()) {
                controls.syncFromProcessor();
            }
            return true;
        }
        return false;
    }

    ~RoomSurface() override
    {
        if (avatarShuttingDown)
            avatarShuttingDown->store(true, std::memory_order_release);
        if (avatarLoadThread.joinable())
            avatarLoadThread.join();
        if (avatarImportThread.joinable())
            avatarImportThread.join();
        meterTimer.stop();
        stopTimer();
        dismissRoomLockPopover();
        dismissToolsPopover();
        dismissModulesPopover();
        dismissModulesCoachMark();
        pipOverlay.dismiss();
        setLookAndFeel(nullptr);
    }

    // ------------------------------------------------------------------
    // Right-side drawer: hosts mic test, shared reverb setup or the audio
    // settings selector embedded in the room surface, instead of separate
    // floating windows. Closing (or replacing the content) destroys the
    // hosted component, which e.g. stops the mic-test loopback.
    // ------------------------------------------------------------------
    enum class DrawerKind { none, audioSettings, sharedReverb, micTest, peerInserts, lobby, serverHelp, backingTrack };
    enum class ServerNoticeKind {
        none,
        missingAddress,
        invalidAddress,
        createFailed,
        connectionFailed,
        localServerFailed
    };

    class DrawerScrim final : public Component
    {
    public:
        void paint(Graphics& g) override { g.fillAll(Colour(0xb312101a)); }
    };

    class SideDrawer : public Component, public FileDragAndDropTarget
    {
    public:
        SideDrawer()
        {
            setWantsKeyboardFocus(true);
            setFocusContainerType(Component::FocusContainerType::keyboardFocusContainer);
            titleLabel.setFont(roomFont(15.0f, Font::bold));
            titleLabel.setColour(Label::textColourId, textPrimary);
            titleLabel.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(titleLabel);

            closeButton.setButtonText(juce::String::charToString(0x00d7)); // multiplication x
            closeButton.setTitle(TRANS("Close"));
            closeButton.setTooltip(TRANS("Close"));
            closeButton.setWantsKeyboardFocus(true);
            closeButton.setMouseClickGrabsKeyboardFocus(false);
            closeButton.onClick = [this] { if (onClose) onClose(); };
            addAndMakeVisible(closeButton);

            viewport.setScrollBarsShown(true, false);
            viewport.setScrollBarThickness(8);
            viewport.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));
            addAndMakeVisible(viewport);
        }

        // Takes ownership; the previous content (if any) is destroyed.
        void setContent(std::unique_ptr<Component> newContent, int preferredHeightIn)
        {
            viewport.setViewedComponent(nullptr, false);
            content = std::move(newContent);
            preferredHeight = preferredHeightIn;
            viewport.setViewedComponent(content.get(), false);
            layoutContent();
        }

        void clearContent()
        {
            viewport.setViewedComponent(nullptr, false);
            content.reset();
        }

        Component* contentComponent() const { return content.get(); }

        int contentWidth() const { return viewport.getMaximumVisibleWidth(); }

        void setDrawerTitle(const String& text)
        {
            titleLabel.setText(text, dontSendNotification);
        }

        void refreshLocalizedChrome()
        {
            closeButton.setTitle(TRANS("Close"));
            closeButton.setTooltip(TRANS("Close"));
        }

        void setPreferredHeight(int newHeight)
        {
            preferredHeight = newHeight;
            layoutContent();
        }

        void layoutContent()
        {
            if (!content)
                return;
            const int w = jmax(120, viewport.getMaximumVisibleWidth());
            const int h = jmax(preferredHeight, viewport.getHeight());
            if (content->getWidth() != w || content->getHeight() != h)
                content->setSize(w, h);
        }

        void paint(Graphics& g) override
        {
            g.fillAll(Colour(0xff17141f));
            // subtle left border separating the drawer from the room surface
            g.setColour(Colour(0x2affffff));
            g.fillRect(0, 0, 1, getHeight());
            // header separator
            g.setColour(Colour(0x14ffffff));
            g.fillRect(0, 39, getWidth(), 1);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            auto header = area.removeFromTop(40);
            closeButton.setBounds(header.removeFromRight(40).reduced(5));
            titleLabel.setBounds(header.reduced(14, 0));
            viewport.setBounds(area);
            layoutContent();
        }

        bool keyPressed(const KeyPress& key) override
        {
            if (key == KeyPress::escapeKey) {
                if (onClose) onClose();
                return true;
            }
            return false;
        }

        bool isInterestedInFileDrag(const StringArray& files) override
        {
            if (auto* target = dynamic_cast<FileDragAndDropTarget*>(content.get()))
                return target->isInterestedInFileDrag(files);
            return false;
        }
        void fileDragEnter(const StringArray& files, int x, int y) override
        {
            if (auto* target = dynamic_cast<FileDragAndDropTarget*>(content.get()))
                target->fileDragEnter(files, x, y);
        }
        void fileDragMove(const StringArray& files, int x, int y) override
        {
            if (auto* target = dynamic_cast<FileDragAndDropTarget*>(content.get()))
                target->fileDragMove(files, x, y);
        }
        void fileDragExit(const StringArray& files) override
        {
            if (auto* target = dynamic_cast<FileDragAndDropTarget*>(content.get()))
                target->fileDragExit(files);
        }
        void filesDropped(const StringArray& files, int x, int y) override
        {
            if (auto* target = dynamic_cast<FileDragAndDropTarget*>(content.get()))
                target->filesDropped(files, x, y);
        }

        void grabInitialFocus() { closeButton.grabKeyboardFocus(); }

        std::function<void()> onClose;

    private:
        Label titleLabel;
        TextButton closeButton;
        Viewport viewport;
        std::unique_ptr<Component> content;
        int preferredHeight = 400;
    };

    void rememberDrawerTrigger()
    {
        if (drawerKind == DrawerKind::none) {
            if (auto* focused = Component::getCurrentlyFocusedComponent())
                if (!drawer.isParentOf(focused))
                    drawerReturnFocus = focused;
        }
    }

    void finishDrawerOpen()
    {
        setChatBubbleOpen(false);
        resized();
        drawer.grabInitialFocus();
        repaint();
    }

    void openMicTestDrawer()
    {
        if (drawerKind == DrawerKind::micTest) {
            closeDrawer();
            return;
        }
        rememberDrawerTrigger();
        auto* adm = getAudioDeviceManagerFn ? getAudioDeviceManagerFn() : nullptr;
        std::function<void()> openSettings;
        if (adm != nullptr && audioSettings.onClick) {
            Component::SafePointer<RoomSurface> safeSurface(this);
            openSettings = [safeSurface] {
                if (safeSurface && safeSurface->audioSettings.onClick)
                    safeSurface->audioSettings.onClick();
            };
        }
        auto micTestView = std::make_unique<RoomMicTest>(processor, adm, std::move(openSettings));
        const int prefHeight = micTestView->getPreferredHeight();
        drawer.setContent(std::move(micTestView), prefHeight);
        drawerKind = DrawerKind::micTest;
        drawer.setDrawerTitle(TRANS("Mic Test"));
        finishDrawerOpen();
    }

#if (JUCE_WINDOWS || JUCE_MAC)
    static constexpr int audioSettingsDrawerHeight = 576;
#else
    static constexpr int audioSettingsDrawerHeight = 548;
#endif

    void openAudioSettingsDrawer(std::unique_ptr<Component> selector)
    {
        if (drawerKind == DrawerKind::audioSettings) {
            closeDrawer();
            return;
        }
        if (!selector)
            return;
        rememberDrawerTrigger();
        int prefHeight = audioSettingsDrawerHeight;
        if (auto* responsive = dynamic_cast<roomdrawer::ResponsiveDrawerContent*>(selector.get())) {
            responsive->setPreferredDrawerHeightCallback([this](int newHeight) {
                if (drawerKind == DrawerKind::audioSettings)
                    drawer.setPreferredHeight(newHeight);
            });
            prefHeight = responsive->preferredDrawerHeightForWidth(drawer.contentWidth());
        }
        drawer.setContent(std::move(selector), prefHeight);
        drawerKind = DrawerKind::audioSettings;
        drawer.setDrawerTitle(TRANS("Audio Settings"));
        finishDrawerOpen();
    }

    void openSharedReverbDrawer()
    {
        if (drawerKind == DrawerKind::sharedReverb) {
            closeDrawer();
            return;
        }
        rememberDrawerTrigger();
        auto view = std::make_unique<SharedReverbView>(processor);
        view->setEmbedded(true);
        view->onPreferredHeightChanged = [this](int newHeight) {
            if (drawerKind == DrawerKind::sharedReverb)
                drawer.setPreferredHeight(newHeight);
        };
        const int prefHeight = view->getPreferredHeight();
        drawer.setContent(std::move(view), prefHeight);
        drawerKind = DrawerKind::sharedReverb;
        drawer.setDrawerTitle(TRANS("Shared reverb"));
        finishDrawerOpen();
    }

    void openBackingDrawer()
    {
        if (drawerKind == DrawerKind::backingTrack) {
            closeDrawer();
            return;
        }
        rememberDrawerTrigger();
        auto view = std::make_unique<BackingPlaylistView>(processor);
        view->onPlaylistChanged = [this] { miniPlayer.refresh(); };
        view->setPreferredDrawerHeightCallback([this](int newHeight) {
            if (drawerKind == DrawerKind::backingTrack)
                drawer.setPreferredHeight(newHeight);
        });
        const int prefHeight = view->preferredDrawerHeightForWidth(drawer.contentWidth());
        drawer.setContent(std::move(view), prefHeight);
        drawerKind = DrawerKind::backingTrack;
        drawer.setDrawerTitle(TRANS("Backing Playlist"));
        finishDrawerOpen();
    }

    void openServerHelpDrawer()
    {
        if (drawerKind == DrawerKind::serverHelp) {
            closeDrawer();
            return;
        }
        rememberDrawerTrigger();
        auto view = std::make_unique<ServerHelpView>(processor, [this] {
            if (onToggleLocalServer)
                onToggleLocalServer();
        });
        view->syncServerState(processor.isAooServerRunning(), currentServerHelpErrorText());
        view->onPreferredHeightChanged = [this](int newHeight) {
            if (drawerKind == DrawerKind::serverHelp)
                drawer.setPreferredHeight(newHeight);
        };
        const int prefHeight = view->getPreferredHeight();
        drawer.setContent(std::move(view), prefHeight);
        drawerKind = DrawerKind::serverHelp;
        drawer.setDrawerTitle(TRANS("Server setup help"));
        finishDrawerOpen();
    }

    void openLobbyDrawer(std::unique_ptr<RoomLobbyView> view, bool toggleIfOpen)
    {
        if (drawerKind == DrawerKind::lobby) {
            if (toggleIfOpen)
                closeDrawer();
            else
                drawer.grabInitialFocus();
            return;
        }
        if (!view)
            return;
        rememberDrawerTrigger();
        view->onPreferredHeightChanged = [this](int newHeight) {
            if (drawerKind == DrawerKind::lobby)
                drawer.setPreferredHeight(newHeight);
        };
        const int prefHeight = view->getPreferredHeight();
        drawer.setContent(std::move(view), prefHeight);
        drawerKind = DrawerKind::lobby;
        drawer.setDrawerTitle(TRANS("Lobby"));
        finishDrawerOpen();
        if (auto* lobbyView = dynamic_cast<RoomLobbyView*>(drawer.contentComponent()))
            lobbyView->grabInitialFocus();
    }

    RoomLobbyView* getOpenLobbyView() const
    {
        if (drawerKind != DrawerKind::lobby)
            return nullptr;
        return dynamic_cast<RoomLobbyView*>(drawer.contentComponent());
    }

    static bool supportsBuiltInServerOnHome() noexcept
    {
#if !(JUCE_IOS || JUCE_ANDROID)
        return JUCEApplicationBase::isStandaloneApp();
#else
        return false;
#endif
    }

    String serverNoticeTextForKind(ServerNoticeKind kind) const
    {
        switch (kind) {
        case ServerNoticeKind::missingAddress:
            return TRANS("Enter a server address");
        case ServerNoticeKind::invalidAddress:
            return TRANS("That server address isn't valid");
        case ServerNoticeKind::createFailed:
            return TRANS("Couldn't create the room — check the server address.");
        case ServerNoticeKind::connectionFailed:
            return TRANS("Couldn't connect — check the server address.");
        case ServerNoticeKind::localServerFailed:
            return TRANS("Could not start the built-in server on port 10999. Another app may be using that port.");
        case ServerNoticeKind::none:
        default:
            return {};
        }
    }

    String currentServerHelpErrorText() const
    {
        if (serverNoticeKind == ServerNoticeKind::localServerFailed ||
            serverNoticeKind == ServerNoticeKind::invalidAddress)
            return serverNoticeTextForKind(serverNoticeKind);
        return String();
    }

    void setServerInlineNotice(ServerNoticeKind kind, bool announce = true)
    {
        const auto text = liveSanitized(serverNoticeTextForKind(kind));
        const bool changed = (serverNoticeKind != kind) || (serverInlineNotice.getText() != text);
        serverNoticeKind = kind;
        serverInlineNotice.setText(text, dontSendNotification);
        if (auto* helpView = dynamic_cast<ServerHelpView*>(drawer.contentComponent()))
            helpView->syncServerState(processor.isAooServerRunning(), currentServerHelpErrorText());
        if (announce && text.isNotEmpty())
            juce::AccessibilityHandler::postAnnouncement(text, juce::AccessibilityHandler::AnnouncementPriority::high);
        if (changed) {
            if (!inRoom) {
                applyHomeVisibility();
                layoutHomeContent();
            }
            repaint();
        }
    }

    bool liveModeActive() const { return processor.isLiveModeEnabled(); }

    String liveSanitized(const String& text) const
    {
        if (!liveModeActive() || text.isEmpty())
            return text;
        return String::fromUTF8(roomlivemode::sanitizeText(text.toStdString()).c_str());
    }

    String maskedServerForShow(const String& raw, bool reveal) const
    {
        if (!liveModeActive() || reveal || raw.isEmpty())
            return raw;
        return String::fromUTF8(roomlivemode::maskedServerAddress().c_str());
    }

    String maskedCodeForShow(const String& raw, bool reveal) const
    {
        if (!liveModeActive() || reveal || raw.isEmpty())
            return raw;
        return String::fromUTF8(roomlivemode::maskedRoomCode().c_str());
    }

    String getHomeServerInputValue() const { return homeServerRaw; }
    String getHomeCodeInputValue() const { return homeCodeRaw; }

    void setHomeServerInputValue(const String& raw)
    {
        homeServerRaw = raw;
        refreshHomeLiveFields(false);
    }

    void setHomeCodeInputValue(const String& raw)
    {
        homeCodeRaw = raw;
        refreshHomeLiveFields(false);
    }

    void clearHomeCodeInput()
    {
        homeCodeRaw.clear();
        refreshHomeLiveFields(false);
    }

    void refreshHomeLiveFields(bool syncRawFromEditors = true)
    {
        if (homeUpdatingLiveFields)
            return;
        const bool live = liveModeActive();
        if (syncRawFromEditors && (!live || serverPeek.isRevealing()))
            homeServerRaw = server.getText();
        if (syncRawFromEditors && (!live || codePeek.isRevealing()))
            homeCodeRaw = code.getText();
        serverPeek.setLiveModeEnabled(live);
        codePeek.setLiveModeEnabled(live);
        const bool serverReveal = serverPeek.isRevealing();
        const bool codeReveal = codePeek.isRevealing();
        homeUpdatingLiveFields = true;
        const String serverDisplay = maskedServerForShow(homeServerRaw, serverReveal);
        if (server.getText() != serverDisplay)
            server.setText(serverDisplay, false);
        server.setReadOnly(live && !serverReveal);
        const String codeDisplay = maskedCodeForShow(homeCodeRaw, codeReveal);
        if (code.getText() != codeDisplay)
            code.setText(codeDisplay, false);
        code.setReadOnly(live && !codeReveal);
        homeUpdatingLiveFields = false;
        updateServerSummaryLabel();
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
        }
        repaint();
    }

    void updateServerSummaryLabel()
    {
        const auto raw = homeServerRaw.trim();
        const bool hasValue = raw.isNotEmpty();
        String shown = hasValue ? maskedServerForShow(raw, serverPeek.isRevealing()) : TRANS("host[:port]");
        if (hasValue && liveModeActive() && !serverPeek.isRevealing())
            shown += " " + String::fromUTF8("\xC2\xB7") + " " + TRANS("Hidden");
        serverSummaryLabel.setText(shown, dontSendNotification);
        serverSummaryLabel.setColour(Label::textColourId, hasValue ? textPrimary : textMuted);
    }

    void refreshBuiltInServerState()
    {
        const bool showLocal = supportsBuiltInServerOnHome();
        const bool running = showLocal && processor.isAooServerRunning();
        homeContent.localServerRunning = running;
        updateServerSummaryLabel();

        if (showLocal) {
            localServerStatusLabel.setText(
                liveSanitized(running ? TRANS("Local server running (127.0.0.1:10999)")
                                      : TRANS("No default public server. Start the local server for testing or LAN.")),
                dontSendNotification);
            localServerStatusLabel.setColour(Label::textColourId, running ? greenSpeak : textSecondary);
            const String btnText =
                liveSanitized(running ? TRANS("Stop local server") : TRANS("Enable local server (127.0.0.1:10999)"));
            localServerButton.setButtonText(btnText);
            localServerButton.setTitle(btnText);
            localServerButton.setTooltip(btnText);
            const String useText = liveSanitized(TRANS("Use local server (127.0.0.1:10999)"));
            useLocalServerButton.setButtonText(useText);
            useLocalServerButton.setTitle(useText);
            useLocalServerButton.setTooltip(liveSanitized(TRANS("Use local server")));
        }

        if (auto* helpView = dynamic_cast<ServerHelpView*>(drawer.contentComponent()))
            helpView->syncServerState(running, currentServerHelpErrorText());

        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void refreshRecentRooms()
    {
        Array<AooServerConnectionInfo> recents;
        processor.getRecentServerConnectionInfos(recents);
        const int count = jmin(maxHomeRecents, recents.size());
        activeRecentCount = count;
        if (count <= 0 && homeRecentClearConfirmPending) {
            homeRecentClearConfirmPending = false;
            homeRecentClearConfirmUntilMs = 0.0;
        }
        for (int i = 0; i < maxHomeRecents; ++i) {
            recentRows[i].setLiveModeEnabled(liveModeActive());
            if (i < count) {
                recentRows[i].setConnectionInfo(recents.getReference(i));
                recentRows[i].setVisible(true);
            } else {
                recentRows[i].setVisible(false);
            }
        }
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void applyHomeVisibility()
    {
        const bool home = !inRoom;
        const bool hasSavedName = name.getText().trim().isNotEmpty();
        const bool showIdentityChip = hasSavedName && !identityEditing;
        const bool hasRecents = activeRecentCount > 0;
        const bool showConfirm = homeRecentClearConfirmPending;
        const bool expanded = createRoomExpanded;

        title.setVisible(home);
        for (auto* item : std::initializer_list<Component*>{&intro, &subtitle, &joinHintLabel, &codeLabel, &code, &join,
                                                            &lobby, &micTest, &audioSettings})
            item->setVisible(home);

        nameLabel.setVisible(home && !showIdentityChip);
        name.setVisible(home && !showIdentityChip);
        identityChipLabel.setVisible(home && showIdentityChip);
        changeNameButton.setVisible(home && showIdentityChip);
        homeContent.avatarEntryButton.setVisible(home);
        const bool showAvatarCoach = home && hasSavedName && !identityEditing && !processor.isAvatarCoachSeen();
        homeContent.avatarCoachMark.setVisible(showAvatarCoach);

        recentsHeaderLabel.setVisible(home && hasRecents);
        recentsViewAllButton.setVisible(home && hasRecents);
        for (int i = 0; i < maxHomeRecents; ++i) {
            const bool showRow = home && i < activeRecentCount;
            recentRows[i].setVisible(showRow);
            recentRows[i].setEnabled(showRow && !homeRecentClearConfirmPending && homeRecentButtonsEnabled);
        }
        clearAllRecentsButton.setVisible(home && hasRecents && !showConfirm);
        clearAllConfirmLabel.setVisible(home && hasRecents && showConfirm);
        clearAllConfirmButton.setVisible(home && hasRecents && showConfirm);
        clearAllConfirmCancelButton.setVisible(home && hasRecents && showConfirm);
        recentsAutoPruneNote.setVisible(home && hasRecents && !showConfirm);

        createRoomToggle.setVisible(home);
        roomNameLabel.setVisible(home && expanded);
        roomNameInput.setVisible(home && expanded);
        serverLabel.setVisible(home && expanded);
        server.setVisible(home && expanded && useCustomServer);
        serverPeek.setVisible(home && expanded && liveModeActive());
        serverSummaryLabel.setVisible(home && expanded && !useCustomServer);
        codePeek.setVisible(home && liveModeActive());
        useCustomServerToggle.setVisible(home && expanded);
        create.setVisible(home && expanded);

        const bool showServerNotice = home && expanded && serverNoticeKind != ServerNoticeKind::none;
        serverInlineNotice.setVisible(showServerNotice);
        const bool showLocalServer = home && expanded && useCustomServer && supportsBuiltInServerOnHome();
        localServerStatusLabel.setVisible(showLocalServer);
        localServerButton.setVisible(showLocalServer);
        const bool running = showLocalServer && processor.isAooServerRunning();
        useLocalServerButton.setVisible(showLocalServer && running && homeServerRaw.trim() != "127.0.0.1:10999");
        serverHelpButton.setVisible(home && expanded && useCustomServer);
    }

    void beginNameEdit()
    {
        if (inRoom)
            return;
        const auto current = name.getText().trim();
        identityPriorName = current.isNotEmpty() ? current : processor.getCurrentUsername().trim();
        identityEditing = true;
        refreshIdentityState();
        if (name.isShowing()) {
            name.grabKeyboardFocus();
            name.selectAll();
        }
    }

    void commitNameEdit()
    {
        if (committingIdentityEdit || inRoom)
            return;
        committingIdentityEdit = true;
        const bool wasEditing = identityEditing;
        const auto trimmed = name.getText().trim();
        name.setText(trimmed, false);
        if (trimmed.isNotEmpty())
            processor.setCurrentUsername(trimmed);
        else
            processor.setCurrentUsername({});
        identityEditing = false;
        committingIdentityEdit = false;
        if (wasEditing || name.getText().trim().isNotEmpty())
            refreshIdentityState();
    }

    void cancelNameEdit()
    {
        if (!identityEditing || committingIdentityEdit)
            return;
        committingIdentityEdit = true;
        const auto prior = identityPriorName;
        identityEditing = false;
        name.setText(prior, false);
        if (prior.isNotEmpty())
            processor.setCurrentUsername(prior);
        else
            processor.setCurrentUsername({});
        committingIdentityEdit = false;
        refreshIdentityState();
    }

    bool isIdentityEditing() const noexcept { return identityEditing; }

    void refreshIdentityState()
    {
        const auto current = name.getText().trim();
        const bool hasSavedName = current.isNotEmpty();
        if (hasSavedName)
            identityChipLabel.setText(TRANS("Joining as %1").replace("%1", current), dontSendNotification);
        else
            identityChipLabel.setText({}, dontSendNotification);
        homeContent.avatarEntryButton.refresh();
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void setCreateRoomExpanded(bool expanded)
    {
        if (createRoomExpanded == expanded)
            return;
        createRoomExpanded = expanded;
        createRoomToggle.setButtonText(expanded ? TRANS("- Create a room") : TRANS("+ Create a room"));
        createRoomToggle.setTitle(createRoomToggle.getButtonText());
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    bool isCreateRoomExpanded() const noexcept { return createRoomExpanded; }
    bool isUsingCustomServer() const noexcept { return useCustomServer; }

    void setUseCustomServerExpanded(bool expanded)
    {
        if (useCustomServer == expanded)
            return;
        useCustomServer = expanded;
        useCustomServerToggle.setButtonText(TRANS("Use another server"));
        useCustomServerToggle.setTitle(useCustomServerToggle.getButtonText());
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
            if (expanded && server.isShowing())
                server.grabKeyboardFocus();
        }
    }

    void beginHomeClearAllConfirmation()
    {
        if (activeRecentCount <= 0 || homeRecentClearConfirmPending)
            return;
        homeRecentClearConfirmPending = true;
        homeRecentClearConfirmUntilMs = Time::getMillisecondCounterHiRes() + 3000.0;
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void cancelHomeClearAllConfirmation()
    {
        if (!homeRecentClearConfirmPending)
            return;
        homeRecentClearConfirmPending = false;
        homeRecentClearConfirmUntilMs = 0.0;
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void confirmHomeClearAllRecentRooms()
    {
        const bool wasPending = homeRecentClearConfirmPending;
        homeRecentClearConfirmPending = false;
        homeRecentClearConfirmUntilMs = 0.0;
        processor.clearRecentServerConnectionInfos();
        refreshRecentRooms();
        if (wasPending)
            homeContent.repaint();
    }

    void focusInitialHomeField()
    {
        if (inRoom || !isShowing() || !isVisible())
            return;
        if (identityEditing) {
            if (name.isShowing())
                name.grabKeyboardFocus();
            return;
        }
        const bool hasSavedName =
            name.getText().trim().isNotEmpty() || processor.getCurrentUsername().trim().isNotEmpty();
        if (!hasSavedName) {
            if (name.isShowing())
                name.grabKeyboardFocus();
            return;
        }
        if (code.isShowing())
            code.grabKeyboardFocus();
    }

    void visibilityChanged() override
    {
        if (inRoom || !isVisible())
            return;
        Component::SafePointer<RoomSurface> safe(this);
        MessageManager::callAsync([safe] {
            if (safe && safe->isShowing() && !safe->inRoom)
                safe->focusInitialHomeField();
        });
    }

    void mouseDown(const MouseEvent& e) override
    {
        if (!homeRecentClearConfirmPending)
            return;
        auto* original = e.originalComponent;
        if (original == &clearAllConfirmButton || original == &clearAllConfirmCancelButton)
            return;
        cancelHomeClearAllConfirmation();
    }

    void setHomeRecentButtonsEnabled(bool enabled)
    {
        homeRecentButtonsEnabled = enabled;
        recentsViewAllButton.setEnabled(enabled);
        clearAllRecentsButton.setEnabled(enabled);
        clearAllConfirmButton.setEnabled(enabled);
        clearAllConfirmCancelButton.setEnabled(enabled);
        for (int i = 0; i < maxHomeRecents; ++i)
            recentRows[i].setEnabled(enabled);
    }

    void refreshAudioSettingsDrawer(std::unique_ptr<Component> selector)
    {
        if (drawerKind == DrawerKind::audioSettings && selector) {
            int prefHeight = audioSettingsDrawerHeight;
            if (auto* responsive = dynamic_cast<roomdrawer::ResponsiveDrawerContent*>(selector.get())) {
                responsive->setPreferredDrawerHeightCallback([this](int newHeight) {
                    if (drawerKind == DrawerKind::audioSettings)
                        drawer.setPreferredHeight(newHeight);
                });
                prefHeight = responsive->preferredDrawerHeightForWidth(drawer.contentWidth());
            }
            drawer.setContent(std::move(selector), prefHeight);
        }
    }

    void refreshLanguageSelector(const String& overrideCode)
    {
        const String labels[] = {
            "English", String::fromUTF8("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"),
            String::fromUTF8("\xe7\xb9\x81\xe9\xab\x94\xe4\xb8\xad\xe6\x96\x87"), TRANS("System Default"),
            TRANS("German"), TRANS("Spanish"), TRANS("French"), TRANS("Italian"),
            TRANS("Korean"), TRANS("Dutch"), TRANS("Portuguese (Brazil)"),
            TRANS("Portuguese (Portugal)"), TRANS("Russian"), TRANS("Chinese (Simplified)")
        };
        constexpr int count = (int) numElementsInArray(languageCodes);
        static_assert(numElementsInArray(labels) == count);
        const auto locale = RoomLocalization::resourceLocale(overrideCode).toLowerCase().replaceCharacter('_', '-');
        const auto languageOnly = locale.upToFirstOccurrenceOf("-", false, false);
        language.clear(dontSendNotification);
        int selected = 0;
        for (int i = 0; i < count; ++i) {
            language.addItem(labels[i], i + 1);
            if (locale == languageCodes[i] || (selected == 0 && languageOnly == languageCodes[i]))
                selected = i + 1;
        }
        if (selected == 0) {
            selected = count + 1;
            language.addItem(overrideCode, selected);
        }
        language.setSelectedId(selected, dontSendNotification);
    }

    // Hosts a participant's receive-insert chain inside the side drawer.
    // Clicking the same peer's inserts again toggles the drawer closed.
    void openPeerInsertsDrawer(std::weak_ptr<roompeerreceive::Insert> target, const String& peerName)
    {
        if (drawerKind == DrawerKind::peerInserts) {
            if (auto* existing = dynamic_cast<roompeerreceive::View*>(drawer.contentComponent());
                existing && existing->matches(target)) {
                closeDrawer();
                return;
            }
        }
        rememberDrawerTrigger();
        drawerPeerName = peerName;
        const auto master = processor.getMasterInsert();
        const bool isMaster = !target.owner_before(master) && !master.owner_before(target);
        auto view = std::make_unique<roompeerreceive::View>(std::move(target), peerName,
                                                            isMaster ? roompeerreceive::View::masterScopeKey()
                                                                     : roompeerreceive::View::defaultReceiveScopeKey());
        view->onPreferredHeightChanged = [this](int newHeight) {
            if (drawerKind == DrawerKind::peerInserts)
                drawer.setPreferredHeight(newHeight);
        };
        const int prefHeight = roompeerreceive::View::preferredHeightForWidth(drawer.contentWidth());
        drawer.setContent(std::move(view), prefHeight);
        drawerKind = DrawerKind::peerInserts;
        drawer.setDrawerTitle(TRANS("Inserts") + " " + String::fromUTF8("\xC2\xB7") + " " + peerName);
        finishDrawerOpen();
    }

    static void dismissCallOutContent(Component* content)
    {
        if (content != nullptr) {
            if (auto* box = content->findParentComponentOfClass<CallOutBox>())
                box->dismiss();
        }
    }

    void dismissToolsPopover()
    {
        dismissCallOutContent(toolsPopover.getComponent());
        toolsPopover = nullptr;
    }

    void dismissModulesPopover()
    {
        dismissCallOutContent(modulesPopover.getComponent());
        modulesPopover = nullptr;
    }

    void dismissModulesCoachMark()
    {
        dismissCallOutContent(modulesCoachMark.getComponent());
        modulesCoachMark = nullptr;
    }

    bool dismissOpenPopovers()
    {
        const bool hadOpen = toolsPopover.getComponent() != nullptr || modulesPopover.getComponent() != nullptr ||
                             modulesCoachMark.getComponent() != nullptr;
        dismissToolsPopover();
        dismissModulesPopover();
        dismissModulesCoachMark();
        return hadOpen;
    }

    void toggleToolsPopover()
    {
        if (toolsPopover.getComponent() != nullptr) {
            dismissToolsPopover();
            return;
        }
        dismissModulesPopover();
        dismissModulesCoachMark();
        dismissRoomLockPopover();
        auto popup = std::make_unique<ToolsPopover>(*this);
        toolsPopover = popup.get();
        auto anchor = toolsButton.getScreenBounds();
        if (anchor.isEmpty())
            anchor = Rectangle<int>(0, 0, 240, 40);
        CallOutBox::launchAsynchronously(std::move(popup), anchor, nullptr);
    }

    void toggleModulesPopover()
    {
        if (modulesPopover.getComponent() != nullptr) {
            dismissModulesPopover();
            return;
        }
        dismissToolsPopover();
        dismissModulesCoachMark();
        auto popup = std::make_unique<ModulesPopover>(*this);
        modulesPopover = popup.get();
        auto anchor = mixerHeader.getModulesButtonScreenBounds();
        if (anchor.isEmpty())
            anchor = Rectangle<int>(0, 0, 160, 30);
        CallOutBox::launchAsynchronously(std::move(popup), anchor, nullptr);
    }

    void maybeShowModulesCoachMark()
    {
        if (processor.isMixerModulesCoachSeen())
            return;
        if (modulesCoachMark.getComponent() != nullptr)
            return;
        if (!mixerHeader.isShowing() || mixerHeader.getWidth() <= 0)
            return;
        auto mark = std::make_unique<ModulesCoachMark>(*this);
        modulesCoachMark = mark.get();
        processor.setMixerModulesCoachSeen(true);
        CallOutBox::launchAsynchronously(std::move(mark), mixerHeader.getModulesButtonScreenBounds(), nullptr);
    }

    void collapseMixerToStage()
    {
        dismissToolsPopover();
        dismissModulesPopover();
        dismissModulesCoachMark();
        if (!mixerExpanded)
            return;
        mixerExpanded = false;
        resized();
        repaint();
    }

    void toggleMixerExpanded()
    {
        if (mixerExpanded) {
            collapseMixerToStage();
            return;
        }
        dismissToolsPopover();
        dismissModulesPopover();
        mixerExpanded = true;
        resized();
        repaint();
        maybeShowModulesCoachMark();
    }

    bool isMetronomeActiveFromStage() const
    {
        return processor.isMetronomeActiveForUser() || processor.hasRemoteMetronome();
    }

    bool isBackingActiveFromStage() const { return processor.hasBackingTrack() || processor.isBackingTrackPlaying(); }

    void toggleMetronomeFromStage()
    {
        processor.getUndoManager().beginNewTransaction(TRANS("Metronome Enabled"));
        const bool nextOn = !processor.isMetronomeEnabled();
        if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMetEnabled))
            p->setValueNotifyingHost(nextOn ? 1.0f : 0.0f);
        if (nextOn)
            setMixerModuleVisibleLocal(roommixer::View::MixerModule::metronome, true);
        syncMetTopBarButton(true);
        lastMetStripActive = processor.isMetronomeActiveForUser();
        resized();
        repaint();
    }

    void openBackingDrawerOrRevealStrip()
    {
        dismissToolsPopover();
        if (onOpenBackingDrawer) {
            onOpenBackingDrawer();
            return;
        }
        setMixerModuleVisibleLocal(roommixer::View::MixerModule::backing, true);
        if (!mixerExpanded) {
            mixerExpanded = true;
            resized();
            repaint();
            maybeShowModulesCoachMark();
        }
    }

    void openAudioSettingsFromStage()
    {
        dismissToolsPopover();
        if (audioSettings.onClick)
            audioSettings.onClick();
    }

    void leaveRoomFromStage()
    {
        dismissToolsPopover();
        if (leave.onClick)
            leave.onClick();
    }

    bool isMixerModuleVisibleLocal(roommixer::View::MixerModule module) const
    {
        if (embeddedMixer)
            return embeddedMixer->isModuleVisible(module);
        switch (module) {
        case roommixer::View::MixerModule::metronome:
            return processor.isMixerMetronomeModuleVisible();
        case roommixer::View::MixerModule::backing:
            return processor.isMixerBackingModuleVisible();
        case roommixer::View::MixerModule::sharedReverb:
            return processor.isMixerSharedReverbModuleVisible();
        case roommixer::View::MixerModule::aux2:
            return processor.isMixerAux2ModuleVisible();
        }
        return false;
    }

    bool isMixerModuleActiveLocal(roommixer::View::MixerModule module) const
    {
        return embeddedMixer ? embeddedMixer->isModuleActive(module) : false;
    }

    void setMixerModuleVisibleLocal(roommixer::View::MixerModule module, bool visible)
    {
        if (embeddedMixer) {
            embeddedMixer->setModuleVisible(module, visible);
        } else {
            switch (module) {
            case roommixer::View::MixerModule::metronome:
                processor.setMixerMetronomeModuleVisible(visible);
                break;
            case roommixer::View::MixerModule::backing:
                processor.setMixerBackingModuleVisible(visible);
                break;
            case roommixer::View::MixerModule::sharedReverb:
                processor.setMixerSharedReverbModuleVisible(visible);
                break;
            case roommixer::View::MixerModule::aux2:
                processor.setMixerAux2ModuleVisible(visible);
                break;
            }
        }
        mixerHeader.syncFromProcessor();
    }

    void setCustomMixerHeight(int newHeight)
    {
        customMixerHeight = newHeight;
        resized();
        repaint();
    }

    void resetCustomMixerHeight()
    {
        customMixerHeight = -1;
        resized();
        repaint();
    }

    int getCurrentMixerHeight() const
    {
        return mixerViewport.getHeight();
    }

    // One-click 'hear shared reverb' toggle for any participant (works in
    // solo rooms and multi-peer rooms alike without zeroing the wet level).
    void toggleSharedReverbHear()
    {
        processor.setSharedReverbHearEnabled(!processor.isSharedReverbHearEnabled());
        controls.syncFromProcessor();
    }

    void closeDrawer()
    {
        if (drawerKind == DrawerKind::none)
            return;
        const bool wasLobby = (drawerKind == DrawerKind::lobby);
        drawerKind = DrawerKind::none;
        drawerPeerName.clear();
        drawer.clearContent(); // destroys hosted component (stops mic-test loopback, etc.)
        drawer.setVisible(false);
        drawerScrim.setVisible(false);
        if (wasLobby && !inRoom)
            refreshRecentRooms();
        resized();
        if (drawerReturnFocus != nullptr && drawerReturnFocus->isShowing())
            drawerReturnFocus->grabKeyboardFocus();
        drawerReturnFocus = nullptr;
        repaint();
    }

    void paint(Graphics& g) override { backgroundCache.paint(g, getWidth(), getHeight(), inkBg, inkGlow); }

    void paintOverChildren(Graphics& g) override
    {
        if (pipMode)
            return;
        if (inRoom && waiting.isVisible())
            paintWaitingFigure(g);
    }

    void beginRenameRoom()
    {
        if (!inRoom || pipMode)
            return;
        editingRoomTitle = true;
        const auto currentCustom = processor.getRoomTitle();
        roomTitleEditor.setText(currentCustom, false);
        roomTitleEditor.setTextToShowWhenEmpty(defaultRoomTitleText, textMuted);
        roomTitleButton.setVisible(false);
        roomTitleEditor.setVisible(true);
        resized();
        roomTitleEditor.toFront(false);
        roomTitleEditor.grabKeyboardFocus();
        roomTitleEditor.selectAll();
    }

    void commitRenameRoom()
    {
        if (!editingRoomTitle)
            return;
        editingRoomTitle = false;
        const auto nextTitle = roomTitleEditor.getText();
        roomTitleEditor.setVisible(false);
        roomTitleButton.setVisible(inRoom && !pipMode);
        processor.setRoomTitle(nextTitle, true);
        lastRoomTitleRevision = processor.getRoomTitleRevision();
        updateDisplayedRoomTitle();
        resized();
        repaint();
    }

    void cancelRenameRoom()
    {
        if (!editingRoomTitle)
            return;
        editingRoomTitle = false;
        roomTitleEditor.setVisible(false);
        roomTitleButton.setVisible(inRoom && !pipMode);
        resized();
        repaint();
    }

    void updateDisplayedRoomTitle()
    {
        const auto custom = processor.getRoomTitle();
        const auto shown = custom.isNotEmpty() ? custom : defaultRoomTitleText;
        roomTitleButton.setTitleText(shown);
        pipOverlay.setRoomTitle(inRoom ? shown : TRANS("SonoRoom"));
        if (!inRoom)
            title.setText(TRANS("SonoRoom"), dontSendNotification);
    }

    void setPiPMode(bool enabled)
    {
        if (pipMode == enabled)
            return;
        pipMode = enabled;
        if (pipMode) {
            cancelRenameRoom();
            closeDrawer();
            setChatBubbleOpen(false);
            knockBanner.setVisible(false);
            dismissRoomLockPopover();
            pipOverlay.setRoomTitle(inRoom ? roomTitleButton.getTitleText() : TRANS("SonoRoom"));
            pipOverlay.setInRoom(inRoom);
            pipOverlay.setUnreadCount(chatUnreadCount);
            pipOverlay.present(getTopLevelComponent() ? getTopLevelComponent()->getScreenBounds() : Rectangle<int>());
        } else {
            pipOverlay.dismiss();
        }
        statusBanner.setHiddenForPiP(pipMode);
        applyVisibilityForCurrentState();
        resized();
        repaint();
    }

    void setChatBubbleOpen(bool open)
    {
        if (!inRoom || pipMode)
            open = false;
        if (chatBubbleOpen == open)
            return;
        chatBubbleOpen = open;
        chatBubble.setVisible(chatBubbleOpen);
        chatButton.setActiveState(chatBubbleOpen);
        if (chatBubbleOpen) {
            chatUnreadCount = 0;
            chatButton.setUnreadCount(0);
            chatBubble.refreshFromProcessor(true);
            layoutChatBubble();
            chatBubble.toFront(false);
            chatBubble.focusInput();
        }
        repaint();
    }

    void toggleChatBubble()
    {
        setChatBubbleOpen(!chatBubbleOpen);
    }

    void onChatEventsUpdated()
    {
        const auto& events = processor.getAllChatEvents();
        const int total = events.size();
        if (total < lastSeenChatEventCount)
            lastSeenChatEventCount = 0;

        int addedUserMessages = 0;
        for (int i = lastSeenChatEventCount; i < total; ++i) {
            const auto& ev = events.getReference(i);
            if (ev.type == SBChatEvent::UserType)
                ++addedUserMessages;
        }
        lastSeenChatEventCount = total;

        if (chatBubbleOpen) {
            chatBubble.refreshFromProcessor(false);
            chatUnreadCount = 0;
            chatButton.setUnreadCount(0);
            pipOverlay.setUnreadCount(0);
        } else if (addedUserMessages > 0 && inRoom) {
            chatUnreadCount += addedUserMessages;
            chatButton.setUnreadCount(chatUnreadCount);
            pipOverlay.setUnreadCount(chatUnreadCount);
        }
    }

    void applyVisibilityForCurrentState()
    {
        if (pipMode)
            return;

        // Normal (non-PiP) visibility
        if (inRoom) {
            controls.addAndMakeVisible(&audioSettings);
            audioSettings.setIconOnly(true);
        } else {
            homeContent.addAndMakeVisible(&audioSettings);
            audioSettings.setIconOnly(false);
        }
        homeViewport.setVisible(!inRoom);
        roomTitleButton.setVisible(inRoom && !editingRoomTitle);
        roomTitleEditor.setVisible(inRoom && editingRoomTitle);
        language.setVisible(true);
        uiScale.setVisible(true);
        pipButton.setVisible(true);
        liveModeButton.setVisible(true);
        for (auto* item : std::initializer_list<Component*>{&roomLink, &controls, &sessionModeToggle, &metTopBarButton,
                                                            &lockRoomButton, &rebuildRoom})
            item->setVisible(inRoom);
        applyHomeVisibility();
        refreshRoomLinkDisplay();
        updateLiveModeButton();
        syncRoomLockButton(true);
        syncMetTopBarButton(true);
        recIndicatorButton.setVisible(inRoom && !pipMode && processor.isRecordingToFile());
        mixer.setVisible(inRoom);
        chatButton.setVisible(inRoom);
        chatBubble.setVisible(inRoom && chatBubbleOpen);
        if (!inRoom) {
            refreshRecentRooms();
            refreshBuiltInServerState();
            refreshIdentityState();
        }
        statusBanner.setHiddenForPiP(pipMode);
    }

    void refreshRoomLinkDisplay()
    {
        const bool live = liveModeActive();
        roomLinkPeek.setLiveModeEnabled(live);
        const String shown = (live && !roomLinkPeek.isRevealing()) ? roomLinkMaskedText : roomLinkRawText;
        if (roomLink.getText() != shown)
            roomLink.setText(shown, dontSendNotification);
        roomLinkPeek.setVisible(inRoom && live && roomLinkRawText.isNotEmpty() && !pipMode);
    }

    void updateLiveModeButton()
    {
        const bool live = liveModeActive();
        liveModeButton.setIcon(live ? RoomButton::Icon::eyeSlash : RoomButton::Icon::eye);
        liveModeButton.setActiveWarning(live);
        liveModeButton.setButtonText(TRANS("Live mode"));
        liveModeButton.setTitle(TRANS("Live mode"));
        liveModeButton.setTooltip(live ? TRANS("Live mode")
                                       : TRANS("Hide server addresses, IPs, ports and room codes"));
        liveModePill.refreshLocalizedText();
        liveModePill.setVisible(inRoom && live && !pipMode);
    }

    void toggleLiveMode()
    {
        processor.setLiveModeEnabled(!processor.isLiveModeEnabled());
        updateLiveModeState();
    }

    void updateLiveModeState()
    {
        lastLiveModeState = liveModeActive();
        refreshHomeLiveFields(false);
        refreshRecentRooms();
        refreshBuiltInServerState();
        refreshRoomLinkDisplay();
        updateLiveModeButton();
        mixerHeader.refreshLocalizedText();
        if (liveModeActive() && statusBanner.text().isNotEmpty())
            statusBanner.clear();
        resized();
        repaint();
    }

    void setRoom(bool joined)
    {
        const bool wasInRoom = inRoom;
        inRoom = joined;
        if (roomlivemode::shouldClearHomeCodeOnRoomTransition(joined, wasInRoom))
            clearHomeCodeInput();
        if (!joined) {
            cancelRenameRoom();
            mixerExpanded = false;
            chatBubbleOpen = false;
            chatUnreadCount = 0;
            chatButton.setUnreadCount(0);
            chatButton.setActiveState(false);
            pipOverlay.setUnreadCount(0);
            clearStatusOnRoomExit();
            recIndicatorButton.setVisible(false);
            clearPendingAdmissions();
        } else if (!wasInRoom) {
            lastSeenChatEventCount = processor.getAllChatEvents().size();
            chatUnreadCount = 0;
            chatButton.setUnreadCount(0);
            pipOverlay.setUnreadCount(0);
        }
        pipOverlay.setInRoom(joined);
        applyVisibilityForCurrentState();
        resized();
        repaint();
    }

    void showChip(const String& text, roomstatus::Severity severity = roomstatus::Severity::Info,
                  roomstatus::Action action = {}, bool preserveAcrossRoomExit = false)
    {
        const String shownText = liveSanitized(text);
        if (shownText.isEmpty()) {
            statusBanner.clear();
            repaint();
            return;
        }
        statusBanner.show({shownText, severity, std::move(action)}, Time::getMillisecondCounterHiRes(), pipMode,
                          preserveAcrossRoomExit);
        layoutStatusBanner();
        repaint();
    }

    bool isPreservingChipOnRoomExit() const noexcept { return statusBanner.shouldPreserveOnRoomExit(); }

    void clearStatusOnRoomExit()
    {
        statusBanner.clearIfInfo();
        repaint();
    }

    void clearProgressStatus()
    {
        statusBanner.clearIfCleanDisconnect();
        repaint();
    }

    bool dismissStatusOnEscape()
    {
        if (statusBanner.dismissIfAllowed()) {
            repaint();
            return true;
        }
        return false;
    }

    void timerCallback() override
    {
        if (liveModeActive() != lastLiveModeState)
            updateLiveModeState();
        const double nowMs = Time::getMillisecondCounterHiRes();
        if (homeRecentClearConfirmPending && nowMs >= homeRecentClearConfirmUntilMs) {
            homeRecentClearConfirmPending = false;
            homeRecentClearConfirmUntilMs = 0.0;
            if (!inRoom) {
                applyHomeVisibility();
                layoutHomeContent();
                homeContent.repaint();
            }
        }
        if (statusBanner.tick(nowMs))
            repaint();
        if (knockBanner.isVisible() && nowMs - knockBannerSinceMs > 10000.0) {
            knockBanner.setVisible(false);
            repaint();
        }
        if (inRoom) {
            const bool metActive = processor.isMetronomeActiveForUser();
            if (metActive != lastMetStripActive) {
                lastMetStripActive = metActive;
                resized();
            }
            const bool backingPlaying = processor.isBackingTrackPlaying();
            if (backingPlaying && !lastBackingPlaying && mixerExpanded)
                setMixerModuleVisibleLocal(roommixer::View::MixerModule::backing, true);
            lastBackingPlaying = backingPlaying;
            const bool wantMini = !mixerExpanded && processor.getBackingPlaylist().trackCount() > 0;
            if (wantMini != miniPlayer.isVisible())
                resized();
            const bool hostingReverb = processor.isSharedReverbHosting();
            if (hostingReverb && !lastSharedReverbHosting && mixerExpanded)
                setMixerModuleVisibleLocal(roommixer::View::MixerModule::sharedReverb, true);
            lastSharedReverbHosting = hostingReverb;
            if (mixerHeader.isVisible())
                mixerHeader.syncFromProcessor();
            controls.syncFromProcessor();
            const bool chatMode = processor.getSessionMode() == RoomSessionMode::Mode::Chat;
            if (chatMode != sessionModeToggle.isChatMode())
                sessionModeToggle.setChatMode(chatMode);
            syncRoomLockButton(false);
            syncMetTopBarButton(false);
            const bool recActive = !pipMode && processor.isRecordingToFile();
            const int prevRecW = recIndicatorButton.preferredWidth();
            if (recActive != recIndicatorButton.isVisible()) {
                recIndicatorButton.setVisible(recActive);
                if (recActive)
                    recIndicatorButton.setElapsed(processor.getElapsedRecordTime(),
                                                  processor.getRecordingDroppedSamples());
                resized();
            } else if (recActive) {
                recIndicatorButton.setElapsed(processor.getElapsedRecordTime(), processor.getRecordingDroppedSamples());
                if (recIndicatorButton.preferredWidth() != prevRecW)
                    resized();
            }
            const uint32_t titleRev = processor.getRoomTitleRevision();
            if (titleRev != lastRoomTitleRevision) {
                lastRoomTitleRevision = titleRev;
                updateDisplayedRoomTitle();
                resized();
            }
            if (processor.getAllChatEvents().size() != lastSeenChatEventCount)
                onChatEventsUpdated();
        }
        if (pipMode)
            pipOverlay.tick(nowMs, inRoom, processor);
    }

    void updateParticipants(SonobusAudioProcessor& processor, int count,
                            const Array<RoomPendingPeers::PendingPeerStatus>& pending)
    {
        while (participantTiles.size() > count)
            participantTiles.removeLast();
        const bool added = participantTiles.size() < count;
        while (participantTiles.size() < count) {
            auto* tile =
                participantTiles.add(new ParticipantTile(processor, participantTiles.size(), &tileShadowCache));
            tile->staggerReveal(participantTiles.size() * 70.0);
            tile->onReconnect = [this] { showChip(TRANS("Reconnecting peer...")); };
            participantList.addAndMakeVisible(tile);
        }
        for (int i = 0; i < count; ++i)
            participantTiles[i]->update(processor, i);

        while (pendingTiles.size() > pending.size())
            pendingTiles.removeLast();
        while (pendingTiles.size() < pending.size()) {
            auto* tile = pendingTiles.add(new PendingTile());
            participantList.addAndMakeVisible(tile);
        }
        for (int i = 0; i < pending.size(); ++i)
            pendingTiles[i]->update(pending.getReference(i));

        const int total = count + pending.size();
        const bool ownWasVisible = ownPeerTile.isVisible();
        const bool ownVisible = !pipMode && inRoom && total > 0;
        peers.setVisible(!pipMode && inRoom && total > 0);
        waiting.setVisible(!pipMode && inRoom && total == 0);
        ownPeerTile.setVisible(ownVisible);
        ownPeerTile.refresh();
        if (added || ownWasVisible != ownVisible || participantTiles.size() + pendingTiles.size() != lastTileCount) {
            lastTileCount = participantTiles.size() + pendingTiles.size();
            layoutTiles();
        }
    }

    void layoutTiles()
    {
        const bool ownVisible = ownPeerTile.isVisible();
        const int total = participantTiles.size() + pendingTiles.size() + (ownVisible ? 1 : 0);
        if (total == 0)
            return;

        const int availW = peers.getMaximumVisibleWidth();
        const int availH = jmax(200, peers.getHeight() - 8);
        const int gap = 14;

        int cols = 1;
        const bool hasConnectedTiles = !participantTiles.isEmpty() || ownVisible;
        if (total >= 5)
            cols = hasConnectedTiles ? (availW >= 760 ? 3 : availW >= 520 ? 2 : 1)
                                     : (availW >= 620 ? 3 : 2);
        else if (total >= 3)
            cols = availW >= 560 ? 2 : 1;
        else if (total == 2)
            cols = availW >= 520 ? 2 : 1;

        const int rows = (total + cols - 1) / cols;
        const auto heightLimits = roomtile::tileHeightLimits(total, hasConnectedTiles);
        int tileH =
            roomtile::clampTileHeight((availH - gap * (rows - 1)) / rows, heightLimits.minTileH, heightLimits.maxTileH);
        int tileW = (availW - gap * (cols - 1) - 24) / cols;
        tileW = jmin(tileW, jmin(total == 1 ? 640 : 400, (int)(tileH * 2.3f)));

        int gridW = cols * tileW + (cols - 1) * gap;
        int gridH = rows * tileH + (rows - 1) * gap;
        const bool fits = gridH <= availH + 4;
        const int x0 = jmax(0, (availW - gridW) / 2);
        const int y0 = fits ? jmax(0, (availH - gridH) / 2) : 4;

        participantList.setSize(availW, jmax(gridH + 12, availH));
        auto place = [&](Component* c, int i) {
            const int r = i / cols, col = i % cols;
            c->setBounds(x0 + col * (tileW + gap), y0 + r * (tileH + gap), tileW, tileH);
        };
        int tileIndex = 0;
        if (ownVisible)
            place(&ownPeerTile, tileIndex++);
        for (int i = 0; i < participantTiles.size(); ++i)
            place(participantTiles[i], tileIndex + i);
        tileIndex += participantTiles.size();
        for (int i = 0; i < pendingTiles.size(); ++i)
            place(pendingTiles[i], tileIndex + i);
    }

    void resized() override
    {
        backgroundCache.invalidateIfSizeChanged(getWidth(), getHeight());
        if (pipMode)
            return;

        const bool drawerOpen = drawerKind != DrawerKind::none;
        // Below ~760 px wide the drawer overlays the content instead of
        // shrinking it to an unusable width.
        const bool drawerOverlay = getWidth() < 760;
        const int drawerWidth = drawerOpen
            ? jmin(getWidth(), jmin(400, jmax(200, getWidth() - (drawerOverlay ? 0 : 300))))
            : 0;
        const int carve = (drawerOpen && !drawerOverlay) ? drawerWidth : 0;
        currentDrawerCarve = carve;
        currentDrawerOverlay = drawerOpen && drawerOverlay;

        auto area = getLocalBounds().withTrimmedRight(carve);

        if (drawerOpen) {
            if (drawerOverlay) {
                drawerScrim.setBounds(getLocalBounds());
                drawerScrim.setVisible(true);
                drawerScrim.toFront(false);
            } else {
                drawerScrim.setVisible(false);
            }
            drawer.setVisible(true);
            drawer.setBounds(getWidth() - drawerWidth, 0, drawerWidth, getHeight());
            drawer.toFront(false);
        } else {
            drawerScrim.setVisible(false);
        }

        // Single unified top header row: 40px tall, 16px top margin, 24px
        // side padding. Right side hosts [Live mode] [PiP] [uiScale] [language].
        area.removeFromTop(16);
        auto topBar = area.removeFromTop(40).reduced(24, 0);
        const bool compactLiveButton = topBar.getWidth() < 900;
        updateLiveModeButton();
        language.setBounds(topBar.removeFromRight(112).reduced(0, 6));
        topBar.removeFromRight(6);
        uiScale.setBounds(topBar.removeFromRight(76).reduced(0, 6));
        topBar.removeFromRight(6);
        pipButton.setBounds(topBar.removeFromRight(34).reduced(0, 6));
        topBar.removeFromRight(6);
        liveModeButton.setIconOnly(compactLiveButton);
        const int liveModeW = compactLiveButton ? 34 : 118;
        liveModeButton.setBounds(topBar.removeFromRight(liveModeW).reduced(0, 6));
        if (liveModePill.isVisible()) {
            topBar.removeFromRight(6);
            const int pillW = jmin(topBar.getWidth(), liveModePill.preferredWidth());
            liveModePill.setBounds(topBar.removeFromRight(pillW).reduced(0, 7));
        } else {
            liveModePill.setBounds({});
        }

        rebuildRoom.setVisible(inRoom);
        lockRoomButton.setVisible(inRoom && !pipMode);
        metTopBarButton.setVisible(inRoom && !pipMode);
        sessionModeToggle.setVisible(inRoom);
        if (inRoom) {
            // Header row in-room: left group [editable title] [copy link icon]
            // [copy code icon]; right group [Session mode] [Metronome] [Lock]
            // [Rebuild icon] beside [PiP] [uiScale] [language].
            const bool compactHeader = topBar.getWidth() < 760;
            sessionModeToggle.setCompact(compactHeader);
            sessionModeToggle.setChatMode(processor.getSessionMode() == RoomSessionMode::Mode::Chat);
            rebuildRoom.setIconOnly(true);
            lockRoomButton.setIconOnly(true);
            const int toggleW = sessionModeToggle.preferredWidth();
            topBar.removeFromRight(6);
            rebuildRoom.setBounds(topBar.removeFromRight(34).reduced(0, 6));
            topBar.removeFromRight(6);
            lockRoomButton.setBounds(topBar.removeFromRight(34).reduced(0, 6));
            topBar.removeFromRight(6);
            metTopBarButton.setBounds(topBar.removeFromRight(34).reduced(0, 6));
            topBar.removeFromRight(6);
            sessionModeToggle.setBounds(topBar.removeFromRight(toggleW).reduced(0, 6));
            if (recIndicatorButton.isVisible()) {
                const int recW = recIndicatorButton.preferredWidth();
                topBar.removeFromRight(6);
                recIndicatorButton.setBounds(topBar.removeFromRight(recW).reduced(0, 6));
            }
            topBar.removeFromRight(8);
            auto leftZone = topBar;
            const bool showCopy = copy.isVisible();
            const bool showCopyCode = copyCode.isVisible();
            constexpr int copyBtnW = 32;
            const int copyTotalW = (showCopy ? copyBtnW : 0) + (showCopyCode ? copyBtnW : 0)
                + ((showCopy && showCopyCode) ? 6 : 0) + ((showCopy || showCopyCode) ? 8 : 0);
            const int maxTitleW = jmax(80, leftZone.getWidth() - copyTotalW);
            const int desiredTitleW = editingRoomTitle
                ? jmin(300, maxTitleW)
                : jmin(roomTitleButton.preferredWidth(), maxTitleW);
            auto titleSlot = leftZone.removeFromLeft(desiredTitleW);
            roomTitleButton.setBounds(titleSlot.reduced(0, 2));
            if (editingRoomTitle)
                roomTitleEditor.setBounds(titleSlot.reduced(0, 3));
            if (showCopy) {
                leftZone.removeFromLeft(8);
                copy.setBounds(leftZone.removeFromLeft(jmin(copyBtnW, leftZone.getWidth())).reduced(0, 6));
            } else {
                copy.setBounds({});
            }
            if (showCopyCode) {
                leftZone.removeFromLeft(showCopy ? 6 : 8);
                copyCode.setBounds(leftZone.removeFromLeft(jmin(copyBtnW, leftZone.getWidth())).reduced(0, 6));
            } else {
                copyCode.setBounds({});
            }
            // roomLink sits neatly directly below the title, left-aligned.
            auto linkRow = area.removeFromTop(20).reduced(24, 0);
            if (liveModeActive() && roomLinkPeek.isVisible()) {
                auto linkSlot = linkRow.removeFromTop(18);
                roomLinkPeek.setBounds(linkSlot.removeFromRight(30).reduced(0, 1));
                linkSlot.removeFromRight(6);
                roomLink.setBounds(linkSlot);
            } else {
                roomLinkPeek.setBounds({});
                roomLink.setBounds(linkRow.removeFromTop(18));
            }
            area.removeFromTop(12);

            // Unified floating bottom dock: one continuous rounded surface
            // hosting the shared-reverb strip tier (top, hidden while the
            // mixer is expanded) and the main-controls tier (bottom).
            constexpr int cornerBtnSize = 56;
            constexpr int lowerTierH = 56;
            constexpr int upperTierH = 38;
            constexpr int dockBottomMargin = 16;
            constexpr int headerH = 52;
            constexpr int minMixerH = 180;
            constexpr int minPeersH = 120;
            const int maxMixerH = area.getHeight() - lowerTierH - dockBottomMargin - 6 - headerH - 4 - minPeersH;
            const bool mixerFits = mixerExpanded && maxMixerH >= minMixerH;
            const bool stripVisible = !mixerFits;
            const bool metStripVisible = !mixerFits && processor.isMetronomeActiveForUser();
            lastMetStripActive = processor.isMetronomeActiveForUser();
            const int dockH = lowerTierH + (stripVisible ? upperTierH : 0) + (metStripVisible ? BottomDock::metTierH : 0);
            controlBarHeight = dockH;
            auto bottomBand = area.removeFromBottom(dockH + dockBottomMargin);
            // The stage controls live inside the BottomDock: self avatar + level,
            // Mic/Monitor, Mixer, Tools, Settings and Leave left-to-right.
            // Chat remains a separate circle at bottom-right.
            const int leftEdge = bottomBand.getX() + 16;
            const int rightEdge = bottomBand.getRight() - 16 - cornerBtnSize - 12;
            const int availDockW = jmax(180, rightEdge - leftEdge);
            const int dockW = jmin(availDockW, 700);
            const int dockX = leftEdge + jmax(0, (availDockW - dockW) / 2);
            controls.setBounds(dockX, bottomBand.getY(), dockW, dockH);
            controls.setStripVisible(stripVisible, metStripVisible);
            controls.syncFromProcessor();
            chatButton.setBounds(bottomBand.getRight() - 16 - cornerBtnSize,
                                 bottomBand.getY() + dockH - cornerBtnSize, cornerBtnSize, cornerBtnSize);

            const bool showMiniPlayer = !mixerExpanded && processor.getBackingPlaylist().trackCount() > 0;
            miniPlayer.setVisible(showMiniPlayer);
            if (showMiniPlayer) {
                const int miniMargin = 16;
                const int miniH = BackingMiniPlayerBar::barHeight;
                const int miniW = std::max(0, area.getWidth() - miniMargin * 2);
                const int miniY = bottomBand.getY() - 8 - miniH;
                miniPlayer.setBounds(area.getX() + miniMargin, miniY, miniW, miniH);
                miniPlayer.refresh();
            } else {
                miniPlayer.setBounds({});
            }

            area.removeFromBottom(6);

            // Embedded mixer between the participants area and the control
            // bar: a resizable header strip (drag handle + title + collapse)
            // sits directly above the console. Participants keep >= 120px.
            if (mixerFits) {
                const int defaultMixerH = jlimit(260, 380, area.getHeight() * 46 / 100);
                const int mixerH = customMixerHeight > 0
                    ? jlimit(minMixerH, maxMixerH, customMixerHeight)
                    : jlimit(minMixerH, maxMixerH, defaultMixerH);
                mixerViewport.setBounds(area.removeFromBottom(mixerH));
                const auto bar = mixerViewport.getScrollBarThickness();
                const int minWidth = roommixer::View::embeddedMinWidth;
                const int minHeight = roommixer::bands::embeddedMinHeight + bar;
                const bool scrollY = minHeight > mixerHeightWithoutScrollBar(minWidth, bar);
                const int contentWidth = jmax(minWidth, mixerViewport.getWidth() - (scrollY ? bar : 0));
                const int contentHeight = jmax(minHeight, mixerHeightWithoutScrollBar(contentWidth, bar));
                embeddedMixer->setSize(contentWidth, contentHeight);
                mixerHeader.setBounds(area.removeFromBottom(headerH));
                area.removeFromBottom(4);
                mixerViewport.setVisible(true);
                mixerHeader.setVisible(true);
                mixerHeader.syncFromProcessor();
                maybeShowModulesCoachMark();
            } else {
                mixerViewport.setVisible(false);
                mixerHeader.setVisible(false);
            }

            waiting.setJustificationType(Justification::centred);
            waiting.setFont(roomFont(15.5f));
            auto wa = area.reduced(30, 0);
            waiting.setBounds(wa.withY((int)(wa.getCentreY() + 40)).withHeight(22));
            peers.setBounds(area);
            layoutTiles();
            layoutChatBubble();
            layoutKnockBanner();
        } else {
            // Home: scrollable centred progressive layout
            miniPlayer.setVisible(false);
            miniPlayer.setBounds({});
            controlBarHeight = 0;
            controls.setBounds({});
            mixerViewport.setVisible(false);
            mixerHeader.setVisible(false);
            chatBubble.setVisible(false);
            peers.setBounds({});
            waiting.setBounds({});
            roomLink.setBounds({});
            roomLinkPeek.setBounds({});
            copy.setBounds({});
            copyCode.setBounds({});
            sessionModeToggle.setBounds({});
            rebuildRoom.setBounds({});
            roomTitleButton.setBounds({});
            roomTitleEditor.setBounds({});

            homeViewport.setVisible(true);
            homeViewport.setBounds(area);
            layoutHomeContent();
        }
        layoutStatusBanner();
        repaint();
    }

    static int estimateWrappedLabelHeight(const Label& label, int width, int minH = 18)
    {
        const auto text = label.getText();
        if (text.isEmpty() || width <= 0)
            return minH;
        AttributedString as;
        as.setFont(label.getFont());
        as.append(text);
        as.setWordWrap(AttributedString::byWord);
        TextLayout tl;
        tl.createLayout(as, (float)width);
        return jmax(minH, (int)std::ceil(tl.getHeight()) + 4);
    }

    void layoutHomeContent()
    {
        if (inRoom || pipMode)
            return;

        const int vpW = homeViewport.getWidth();
        const int vpH = homeViewport.getHeight();
        if (vpW <= 0 || vpH <= 0)
            return;

        const int scrollBarW = homeViewport.getScrollBarThickness();
        const int availW = jmax(240, vpW - scrollBarW);
        const int sidePad = availW < 360 ? 14 : 24;
        const int w = jmin(availW - sidePad * 2, 460);
        formWidth = w;
        const int x = (availW - w) / 2;

        // First pass: compute exact content height so we can vertically centre
        // when the window is taller than the form, and scroll cleanly when smaller.
        const auto measure = [&](int yStart, bool applyBounds) -> int {
            int y = yStart;
            const int subH = estimateWrappedLabelHeight(subtitle, w, 20);
            if (applyBounds) {
                intro.setJustificationType(Justification::centred);
                title.setFont(roomFont(w < 340 ? 28.0f : 34.0f, Font::bold));
                title.setJustificationType(Justification::centred);
                subtitle.setJustificationType(Justification::centred);
                intro.setBounds(x, y, w, 16);
                title.setBounds(x, y + 20, w, w < 340 ? 34 : 42);
                subtitle.setBounds(x, y + (w < 340 ? 58 : 66), w, subH);
                homeContent.identityChipBounds = {};
                homeContent.serverSummaryBounds = {};
                homeContent.separatorGapBounds = {};
            }
            y += (w < 340 ? 58 : 66) + subH + 20;

            // Identity: compact chip when a name is saved, inline editor otherwise.
            const bool hasSavedName = name.getText().trim().isNotEmpty();
            const bool showIdentityChip = hasSavedName && !identityEditing;
            if (showIdentityChip) {
                const int changeTextW =
                    GlyphArrangement::getStringWidthInt(roomFont(13.5f), changeNameButton.getButtonText()) + 20;
                const int changeW = jlimit(64, jmax(64, w / 3), changeTextW);
                const int coachH = homeContent.avatarCoachMark.isVisible() ? 38 : 0;
                if (applyBounds) {
                    homeContent.avatarCoachMark.setBounds(coachH > 0 ? Rectangle<int>(x, y, jmin(w, 286), coachH)
                                                                     : Rectangle<int>());
                }
                if (coachH > 0)
                    y += coachH + 8;
                if (applyBounds) {
                    auto row = Rectangle<int>(x, y, w, 40);
                    homeContent.avatarEntryButton.setBounds(row.removeFromLeft(32).withSizeKeepingCentre(32, 32));
                    row.removeFromLeft(10);
                    auto changeCell = row.removeFromRight(changeW);
                    changeNameButton.setBounds(changeCell);
                    row.removeFromRight(8);
                    identityChipLabel.setBounds(row);
                    homeContent.identityChipBounds = row;
                }
                y += 40 + 14;
            } else {
                if (applyBounds) {
                    homeContent.avatarEntryButton.setBounds(x, y + 21, 32, 32);
                    homeContent.avatarCoachMark.setBounds({});
                    nameLabel.setBounds(x + 42, y, w - 42, 16);
                    name.setBounds(x + 42, y + 21, w - 42, 44);
                }
                y += 21 + 44 + 14;
            }

            const bool showCodePeek = liveModeActive();
            const int peekW = showCodePeek ? 38 : 0;
            const int peekGap = showCodePeek ? 6 : 0;
            const int joinW = jmin(92, jmax(76, w / 3));
            const int codeW = w - joinW - 8 - peekW - peekGap;
            if (applyBounds) {
                codeLabel.setBounds(x, y, w, 16);
                code.setBounds(x, y + 21, codeW, 44);
                if (showCodePeek)
                    codePeek.setBounds(x + codeW + peekGap, y + 25, 36, 36);
                else
                    codePeek.setBounds({});
                join.setBounds(x + codeW + peekGap + peekW + 8, y + 21, joinW, 44);
            }
            y += 21 + 44 + 6;

            const int joinHintH = estimateWrappedLabelHeight(joinHintLabel, w, 16);
            if (applyBounds)
                joinHintLabel.setBounds(x, y, w, joinHintH);
            y += joinHintH + 18;

            // Recent Rooms: hidden entirely when empty, including the header.
            if (activeRecentCount > 0) {
                const int viewAllTextW =
                    GlyphArrangement::getStringWidthInt(roomFont(13.5f), recentsViewAllButton.getButtonText()) + 16;
                const int viewAllW = jlimit(64, jmax(64, w / 2), viewAllTextW);
                if (applyBounds) {
                    recentsHeaderLabel.setBounds(x, y + 4, w - viewAllW - 8, 18);
                    recentsViewAllButton.setBounds(x + w - viewAllW, y, viewAllW, 26);
                }
                y += 26 + 8;

                constexpr int rowH = 56;
                for (int i = 0; i < activeRecentCount; ++i) {
                    if (applyBounds)
                        recentRows[i].setBounds(x, y, w, rowH);
                    y += rowH + (i + 1 < activeRecentCount ? 8 : 0);
                }
                y += 8;

                constexpr int bottomH = 28;
                if (applyBounds) {
                    if (homeRecentClearConfirmPending) {
                        auto row = Rectangle<int>(x, y, w, bottomH);
                        clearAllConfirmCancelButton.setBounds(row.removeFromRight(72));
                        row.removeFromRight(6);
                        clearAllConfirmButton.setBounds(row.removeFromRight(66));
                        row.removeFromRight(8);
                        clearAllConfirmLabel.setBounds(row);
                        clearAllRecentsButton.setBounds({});
                        recentsAutoPruneNote.setBounds({});
                    } else {
                        const int clearTextW = GlyphArrangement::getStringWidthInt(
                                                   roomFont(13.5f), clearAllRecentsButton.getButtonText()) +
                                               20;
                        const int clearW = jlimit(80, 120, clearTextW);
                        clearAllRecentsButton.setBounds(x, y, clearW, bottomH);
                        recentsAutoPruneNote.setBounds(x + clearW + 8, y, w - clearW - 8, bottomH);
                        clearAllConfirmLabel.setBounds({});
                        clearAllConfirmButton.setBounds({});
                        clearAllConfirmCancelButton.setBounds({});
                    }
                }
                y += bottomH + 14;
            } else if (applyBounds) {
                clearAllRecentsButton.setBounds({});
                clearAllConfirmLabel.setBounds({});
                clearAllConfirmButton.setBounds({});
                clearAllConfirmCancelButton.setBounds({});
                recentsAutoPruneNote.setBounds({});
            }

            // Create a Room: collapsed by default behind a ghost toggle.
            const int toggleH = 30;
            const auto toggleText = createRoomToggle.getButtonText().isNotEmpty() ? createRoomToggle.getButtonText()
                                                                                  : TRANS("+ Create a room");
            const int toggleTextW = GlyphArrangement::getStringWidthInt(roomFont(13.5f, Font::bold), toggleText) + 28;
            const int toggleW = jlimit(150, w, toggleTextW);
            if (applyBounds) {
                homeContent.separatorX = x;
                homeContent.separatorW = w;
                homeContent.separatorY = y + toggleH / 2;
                createRoomToggle.setBounds(x + (w - toggleW) / 2, y, toggleW, toggleH);
                homeContent.separatorGapBounds = createRoomToggle.getBounds().expanded(8, 0);
            }
            y += toggleH + 12;

            const bool expanded = createRoomExpanded;
            if (expanded) {
                if (applyBounds) {
                    roomNameLabel.setBounds(x, y, w, 16);
                    roomNameInput.setBounds(x, y + 21, w, 40);
                }
                y += 21 + 40 + 10;

                if (applyBounds)
                    serverLabel.setBounds(x, y, w, 16);
                y += 20;

                const bool showServerPeek = liveModeActive();
                if (useCustomServer) {
                    if (applyBounds) {
                        if (showServerPeek) {
                            server.setBounds(x, y, w - 44, 40);
                            serverPeek.setBounds(x + w - 38, y + 2, 36, 36);
                        } else {
                            server.setBounds(x, y, w, 40);
                            serverPeek.setBounds({});
                        }
                        serverSummaryLabel.setBounds({});
                        homeContent.serverSummaryBounds = {};
                    }
                    y += 40 + 6;
                } else {
                    if (applyBounds) {
                        if (showServerPeek) {
                            serverSummaryLabel.setBounds(x, y, w - 44, 40);
                            serverPeek.setBounds(x + w - 38, y + 2, 36, 36);
                        } else {
                            serverSummaryLabel.setBounds(x, y, w, 40);
                            serverPeek.setBounds({});
                        }
                        homeContent.serverSummaryBounds = {x, y, w - (showServerPeek ? 44 : 0), 40};
                        server.setBounds({});
                    }
                    y += 40 + 6;
                }

                if (applyBounds)
                    useCustomServerToggle.setBounds(x, y, w, 30);
                y += 30 + 10;

                if (serverNoticeKind != ServerNoticeKind::none) {
                    const int noticeTextW = jmax(140, w - 20);
                    const int noticeH = estimateWrappedLabelHeight(serverInlineNotice, noticeTextW, 18);
                    const int boxH = noticeH + 12;
                    if (applyBounds) {
                        homeContent.serverNoticeBounds = {x, y, w, boxH};
                        serverInlineNotice.setBounds(x + 10, y + 6, noticeTextW, noticeH);
                    }
                    y += boxH + 10;
                } else if (applyBounds) {
                    homeContent.serverNoticeBounds = {};
                }

                if (useCustomServer) {
                    if (supportsBuiltInServerOnHome()) {
                        const int chipTextW =
                            GlyphArrangement::getStringWidthInt(roomFont(13.5f), useLocalServerButton.getButtonText()) +
                            24;
                        const int chipW = jmin(w, jmax(140, chipTextW));
                        if (applyBounds)
                            useLocalServerButton.setBounds(x, y, chipW, 30);
                        y += 30 + 8;

                        const int cardTextW = jmax(140, w - 34);
                        const int statusH = estimateWrappedLabelHeight(localServerStatusLabel, cardTextW, 18);
                        const int cardH = 10 + statusH + 8 + 34 + 10;
                        if (applyBounds) {
                            homeContent.localServerCardBounds = {x, y, w, cardH};
                            homeContent.localServerDotPos = {x + 13.0f, y + 10.0f + jmin(statusH, 18) * 0.5f};
                            localServerStatusLabel.setBounds(x + 24, y + 10, cardTextW, statusH);
                            localServerButton.setBounds(x + 10, y + 10 + statusH + 8, w - 20, 34);
                        }
                        y += cardH + 10;
                    } else if (applyBounds) {
                        homeContent.localServerCardBounds = {};
                        useLocalServerButton.setBounds({});
                    }

                    const int helpTextW =
                        GlyphArrangement::getStringWidthInt(roomFont(13.5f), serverHelpButton.getButtonText()) + 16;
                    const int helpW = jlimit(96, w, helpTextW);
                    if (applyBounds)
                        serverHelpButton.setBounds(x, y, helpW, 26);
                    y += 26 + 8;
                } else if (applyBounds) {
                    homeContent.localServerCardBounds = {};
                    useLocalServerButton.setBounds({});
                    serverHelpButton.setBounds({});
                }

                if (applyBounds)
                    create.setBounds(x, y, w, 46);
                y += 46 + 14;
            } else if (applyBounds) {
                roomNameLabel.setBounds({});
                roomNameInput.setBounds({});
                serverLabel.setBounds({});
                server.setBounds({});
                serverSummaryLabel.setBounds({});
                useCustomServerToggle.setBounds({});
                serverHelpButton.setBounds({});
                localServerStatusLabel.setBounds({});
                localServerButton.setBounds({});
                useLocalServerButton.setBounds({});
                create.setBounds({});
                homeContent.serverNoticeBounds = {};
                homeContent.localServerCardBounds = {};
                homeContent.serverSummaryBounds = {};
            }

            // Footer links (Mic test, Audio settings, Lobby) centred as a trio.
            const int gap = 10;
            const int fw = jmin(112, jmax(60, (w - gap * 2) / 3));
            const int totalFooterW = fw * 3 + gap * 2;
            const int fx = x + (w - totalFooterW) / 2;
            if (applyBounds) {
                micTest.setBounds(fx, y, fw, 26);
                audioSettings.setBounds(fx + fw + gap, y, fw, 26);
                lobby.setBounds(fx + (fw + gap) * 2, y, fw, 26);
            }
            y += 26 + 20;
            return y;
        };

        const int contentH = measure(12, false);
        const int topOffset = contentH < vpH ? jmax(12, (vpH - contentH) / 2) : 12;
        const int totalH = measure(topOffset, true);
        homeContent.setSize(availW, jmax(vpH, totalH));
        homeContent.repaint();
    }

    void layoutChatBubble()
    {
        if (!chatBubbleOpen || !inRoom || pipMode)
            return;
        const int w = jlimit(240, 350, getWidth() - 32);
        const int maxH = jmax(200, chatButton.getY() - 72);
        const int h = jmin(380, maxH);
        const int x = jmax(16, chatButton.getRight() - w);
        const int y = jmax(60, chatButton.getY() - h - 10);
        chatBubble.setBounds(x, y, w, h);
        chatBubble.toFront(false);
    }

    void layoutStatusBanner()
    {
        if (!statusBanner.hasActiveStatus() || pipMode || getWidth() <= 0 || getHeight() <= 0)
            return;

        const int contentWidth = jmax(0, getWidth() - currentDrawerCarve);
        const int maxAllowedW = jmax(160, contentWidth - 32);
        const int maxW =
            statusBanner.severity() == roomstatus::Severity::Info ? jmin(maxAllowedW, 460) : jmin(maxAllowedW, 560);
        const auto pref = statusBanner.computePreferredSize(maxW);
        const int bannerW = jmin(jmax(1, contentWidth - 24), pref.x);
        const int bannerH = pref.y;
        const int desiredY = inRoom ? (controls.getY() - bannerH - 10) : (getHeight() - bannerH - 16);
        const int bannerY = jlimit(64, jmax(64, getHeight() - bannerH - 12), desiredY);
        const int bannerX = jmax(12, (contentWidth - bannerW) / 2);
        statusBanner.setBounds(bannerX, bannerY, bannerW, bannerH);
        statusBanner.toFront(false);
        if (currentDrawerOverlay && drawerKind != DrawerKind::none) {
            drawerScrim.toFront(false);
            drawer.toFront(false);
        }
    }

    void layoutKnockBanner()
    {
        if (!knockBanner.isVisible() || !inRoom || pipMode)
            return;
        const int maxW = jmax(260, getWidth() - 48);
        const int w = jmin(maxW, jlimit(280, 480, knockBanner.preferredWidth()));
        const int h = KnockBanner::bannerHeight;
        const int x = jmax(24, (getWidth() - w) / 2);
        const int y = jmax(64, roomLink.getBottom() + 8);
        knockBanner.setBounds(x, y, w, h);
        if (drawerKind == DrawerKind::none)
            knockBanner.toFront(false);
    }

    int mixerHeightWithoutScrollBar(int contentWidth, int bar) const
    {
        return mixerViewport.getHeight() - (contentWidth > mixerViewport.getWidth() ? bar : 0);
    }

    Rectangle<int> waitingFigureBounds() const noexcept
    {
        return roomrendercache::waitingFigureBounds(peers.getBounds(), getLocalBounds());
    }

    void paintWaitingFigure(Graphics& g)
    {
        // centred on the tile area (peers' region), not on the text label
        auto wb = peers.getBounds().toFloat();
        const float cx = wb.getCentreX();
        const float cy = wb.getCentreY() - 14.0f;
        const double nowMs = Time::getMillisecondCounterHiRes();
        const float breath = 0.5f + 0.5f * (float)std::sin(nowMs / 900.0);
        // two expanding ripple rings: the room is listening for someone
        for (int i = 0; i < 2; ++i) {
            const float phase = (float)std::fmod(nowMs / 2400.0 + i * 0.5, 1.0);
            const float r = 26.0f + phase * 30.0f;
            g.setColour(violetAccent.withAlpha(0.22f * (1.0f - phase)));
            g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.5f);
        }
        // ghost avatar disc
        const float r = 24.0f;
        g.setColour(surface.interpolatedWith(surfaceHigh, breath * 0.5f));
        g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour(edge);
        g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.0f);
        // person silhouette
        g.setColour(textMuted.interpolatedWith(textPrimary, breath * 0.7f));
        g.fillEllipse(cx - 5.0f, cy - 11.0f, 10.0f, 10.0f);          // head
        Path body;
        body.addEllipse(cx - 9.0f, cy + 2.0f, 18.0f, 16.0f);
        g.fillPath(body, AffineTransform());
        g.setColour(surface);
        g.fillRect(Rectangle<float>(cx - 12.0f, cy + 10.5f, 24.0f, 10.0f)); // crop bottom of the shoulders oval
    }

    void paintSelfAvatar(Graphics& g)
    {
        if (selfAvatarBounds.getWidth() <= 0.0f)
            return;
        paintCircularAvatar(g, selfAvatarBounds, getAvatarImagePtr(), currentSelfDisplayName(), mute.getToggleState(),
                            false, false, false, false);
    }

    void updateSelfIdentity(const String& userName)
    {
        selfName = userName;
        selfInitial = userName.isNotEmpty() ? userName.substring(0, 1).toUpperCase() : "?";
        homeContent.avatarEntryButton.refresh();
        controls.refreshSelfAvatar();
        ownPeerTile.refresh();
    }

    // ------------------------------------------------------------------
    // Resizable header strip above the embedded mixer: drag anywhere on
    // the bar (outside Hide Mixer) to resize the console height; double-
    // click resets to the default proportion.
    // ------------------------------------------------------------------
    class MixerHeader : public Component
    {
    public:
        explicit MixerHeader(RoomSurface& ownerIn) : owner(ownerIn)
        {
            setOpaque(false);
            setMouseCursor(MouseCursor::UpDownResizeCursor);
            title.setFont(roomFont(15.0f, Font::bold));
            title.setColour(Label::textColourId, textPrimary);
            title.setJustificationType(Justification::centredLeft);
            title.setInterceptsMouseClicks(false, false);
            title.setText(TRANS("Mixer"), dontSendNotification);
            addAndMakeVisible(title);
            badge.setFont(roomFont(10.0f, Font::bold));
            badge.setColour(Label::textColourId, violetAccent.interpolatedWith(Colours::white, 0.3f));
            badge.setJustificationType(Justification::centred);
            badge.setInterceptsMouseClicks(false, false);
            badge.setText(TRANS("Advanced"), dontSendNotification);
            addAndMakeVisible(badge);

            modulesButton.setButtonText(TRANS("Modules") + " (0/4)");
            modulesButton.setTitle(TRANS("Modules"));
            modulesButton.setTooltip(TRANS("Choose which mixer modules are shown"));
            modulesButton.setWantsKeyboardFocus(true);
            modulesButton.setMouseClickGrabsKeyboardFocus(false);
            modulesButton.setMouseCursor(MouseCursor::NormalCursor);
            modulesButton.onClick = [this] { owner.toggleModulesPopover(); };
            addAndMakeVisible(modulesButton);

            liveModeButton.setIconOnly(true);
            liveModeButton.setIcon(RoomButton::Icon::eye);
            liveModeButton.setTitle(TRANS("Live mode"));
            liveModeButton.setTooltip(TRANS("Live mode"));
            liveModeButton.setMouseCursor(MouseCursor::NormalCursor);
            liveModeButton.onClick = [this] { owner.toggleLiveMode(); };
            addAndMakeVisible(liveModeButton);

            backButton.setButtonText(TRANS("Back to stage"));
            backButton.setIcon(RoomButton::Icon::chevronDown);
            backButton.setTitle(TRANS("Back to stage"));
            backButton.setTooltip(TRANS("Back to stage (Esc)"));
            backButton.setWantsKeyboardFocus(true);
            backButton.setMouseClickGrabsKeyboardFocus(false);
            backButton.setMouseCursor(MouseCursor::NormalCursor);
            backButton.onClick = [this] { owner.collapseMixerToStage(); };
            addAndMakeVisible(backButton);

            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            setTitle(TRANS("Mixer"));
            stepDown.setColour(TextButton::buttonColourId, Colour(0x00000000));
            stepDown.setColour(TextButton::textColourOffId, textPrimary);
            stepDown.setButtonText(juce::String::fromUTF8("\xE2\x88\x92"));
            stepDown.setTitle(TRANS("Decrease mixer height"));
            stepDown.setTooltip(TRANS("Decrease mixer height"));
            stepDown.setWantsKeyboardFocus(true);
            stepDown.setMouseClickGrabsKeyboardFocus(false);
            stepDown.onClick = [this] { stepHeight(-24); };
            stepDown.setVisible(false);
            addAndMakeVisible(stepDown);
            stepUp.setColour(TextButton::buttonColourId, Colour(0x00000000));
            stepUp.setColour(TextButton::textColourOffId, textPrimary);
            stepUp.setButtonText("+");
            stepUp.setTitle(TRANS("Increase mixer height"));
            stepUp.setTooltip(TRANS("Increase mixer height"));
            stepUp.setWantsKeyboardFocus(true);
            stepUp.setMouseClickGrabsKeyboardFocus(false);
            stepUp.onClick = [this] { stepHeight(24); };
            stepUp.setVisible(false);
            addAndMakeVisible(stepUp);
        }

        void updateLiveModeButton()
        {
            const bool live = owner.liveModeActive();
            liveModeButton.setIcon(live ? RoomButton::Icon::eyeSlash : RoomButton::Icon::eye);
            liveModeButton.setActiveWarning(live);
            liveModeButton.setTitle(TRANS("Live mode"));
            liveModeButton.setTooltip(live ? TRANS("Live mode")
                                           : TRANS("Hide server addresses, IPs, ports and room codes"));
        }

        void syncFromProcessor()
        {
            int visibleCount = 0;
            for (auto module : {roommixer::View::MixerModule::metronome, roommixer::View::MixerModule::backing,
                                roommixer::View::MixerModule::sharedReverb, roommixer::View::MixerModule::aux2}) {
                if (owner.isMixerModuleVisibleLocal(module))
                    ++visibleCount;
            }
            const auto text = TRANS("Modules") + " (" + String(visibleCount) + "/4)";
            if (modulesButton.getButtonText() != text) {
                modulesButton.setButtonText(text);
                modulesButton.setTitle(text);
            }
            repaint();
        }

        Rectangle<int> getModulesButtonScreenBounds() const { return modulesButton.getScreenBounds(); }

        void refreshLocalizedText()
        {
            title.setText(TRANS("Mixer"), dontSendNotification);
            badge.setText(TRANS("Advanced"), dontSendNotification);
            modulesButton.setTooltip(TRANS("Choose which mixer modules are shown"));
            backButton.setButtonText(TRANS("Back to stage"));
            backButton.setTitle(TRANS("Back to stage"));
            backButton.setTooltip(TRANS("Back to stage (Esc)"));
            setTitle(TRANS("Mixer"));
            stepDown.setTitle(TRANS("Decrease mixer height"));
            stepDown.setTooltip(TRANS("Decrease mixer height"));
            stepUp.setTitle(TRANS("Increase mixer height"));
            stepUp.setTooltip(TRANS("Increase mixer height"));
            updateLiveModeButton();
            syncFromProcessor();
        }

        void stepHeight(int delta)
        {
            const int current = owner.getCurrentMixerHeight();
            if (current > 0)
                owner.setCustomMixerHeight(current + delta);
        }

        bool keyPressed(const KeyPress& key) override
        {
            if (key == KeyPress::upKey) { stepHeight(24); return true; }
            if (key == KeyPress::downKey) { stepHeight(-24); return true; }
            if (key.isKeyCode(KeyPress::escapeKey))
                return owner.handleEscapeKey();
            return false;
        }

        void paint(Graphics& g) override
        {
            // Distinct dark console bar with a bottom divider separating it
            // from the mixer strips below.
            g.setColour(Colour(0xff15111d));
            g.fillRect(getLocalBounds());
            g.setColour(Colour(0x33ffffff));
            g.fillRect(0, getHeight() - 1, getWidth(), 1);
            if (dragging) {
                g.setColour(violetAccent.withAlpha(0.75f));
                g.fillRect(0, 0, getWidth(), 2);
            }
            if (badge.getWidth() > 0) {
                auto badgeRect = badge.getBounds().toFloat();
                g.setColour(violetAccent.withAlpha(0.20f));
                g.fillRoundedRectangle(badgeRect, badgeRect.getHeight() * 0.5f);
                g.setColour(violetAccent.withAlpha(0.55f));
                g.drawRoundedRectangle(badgeRect, badgeRect.getHeight() * 0.5f, 1.0f);
            }
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.5f), 4.0f, 2.0f);
            }
            // Small centred grab handle hints at vertical resize without
            // competing with the title/actions.
            const float handleW = 28.0f;
            const float handleH = 2.0f;
            const float hx = (getWidth() - handleW) * 0.5f;
            g.setColour(dragging ? violetAccent : hovered ? textSecondary.withAlpha(0.8f) : Colour(0x3affffff));
            g.fillRoundedRectangle(hx, 4.0f, handleW, handleH, handleH * 0.5f);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(14, 0);
            const int rightW = jmin(124, jmax(72, area.getWidth() / 3));
            backButton.setBounds(area.removeFromRight(rightW).reduced(0, 10));
            area.removeFromRight(8);
            liveModeButton.setBounds(area.removeFromRight(30).withSizeKeepingCentre(26, 26));
            area.removeFromRight(8);
            modulesButton.setBounds(area.removeFromRight(rightW).reduced(0, 10));
            area.removeFromRight(10);
            title.setBounds(
                area.removeFromLeft(jmin(54, area.getWidth())).withSizeKeepingCentre(jmin(54, area.getWidth()), 24));
            area.removeFromLeft(8);
            badge.setBounds(
                area.removeFromLeft(jmin(64, area.getWidth())).withSizeKeepingCentre(jmin(64, area.getWidth()), 20));
        }

        void mouseEnter(const MouseEvent&) override { hovered = true; repaint(); }
        void mouseExit(const MouseEvent&) override { hovered = false; repaint(); }

        void mouseDown(const MouseEvent& e) override
        {
            dragging = true;
            dragStartScreenY = e.getScreenY();
            dragStartHeight = owner.getCurrentMixerHeight();
            repaint();
        }

        void mouseDrag(const MouseEvent& e) override
        {
            if (!dragging)
                return;
            const int deltaY = dragStartScreenY - e.getScreenY();
            owner.setCustomMixerHeight(dragStartHeight + deltaY);
        }

        void mouseUp(const MouseEvent&) override
        {
            dragging = false;
            repaint();
        }

        void mouseDoubleClick(const MouseEvent&) override
        {
            owner.resetCustomMixerHeight();
        }

    private:
        RoomSurface& owner;
        Label title;
        Label badge;
        RoomButton modulesButton{RoomButton::Style::ghost};
        RoomButton backButton{RoomButton::Style::ghost};
        TextButton stepDown;
        TextButton stepUp;
        RoomButton liveModeButton{RoomButton::Style::ghost};
        bool hovered = false;
        bool dragging = false;
        int dragStartScreenY = 0;
        int dragStartHeight = 0;
    };

    // ------------------------------------------------------------------
    // Clickable in-room title with hover affordance and subtle edit pencil.
    // ------------------------------------------------------------------
    class RoomTitleButton : public Button
    {
    public:
        RoomTitleButton() : Button("roomTitle")
        {
            setMouseCursor(MouseCursor::PointingHandCursor);
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            setTitle(TRANS("Rename room"));
            setTooltip(TRANS("Click to rename room"));
        }

        void setTitleText(const String& text)
        {
            if (titleText != text) {
                titleText = text;
                setButtonText(text);
                repaint();
            }
        }

        const String& getTitleText() const { return titleText; }

        int preferredWidth() const
        {
            const int textW = GlyphArrangement::getStringWidthInt(roomFont(21.0f, Font::bold), titleText);
            return jlimit(72, 320, textW + 36);
        }

        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            auto b = getLocalBounds().toFloat();
            if (hovered || pressed) {
                g.setColour(Colour(pressed ? 0x22ffffff : 0x12ffffff));
                g.fillRoundedRectangle(b, 8.0f);
            }
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(b.reduced(1.0f), 7.0f, 2.0f);
            }
            auto content = b.reduced(6.0f, 0.0f);
            const float pencilSize = 13.0f;
            auto pencilArea = content.removeFromRight(pencilSize + 4.0f)
                                  .withSizeKeepingCentre(pencilSize, pencilSize);
            content.removeFromRight(4.0f);
            g.setColour(textPrimary);
            g.setFont(roomFont(21.0f, Font::bold));
            g.drawFittedText(titleText, content.toNearestInt(), Justification::centredLeft, 1, 0.72f);

            const Colour pencilCol = hovered ? violetAccent : textMuted.withAlpha(0.55f);
            RoomButton::drawIcon(g, RoomButton::Icon::pencil, pencilArea, pencilCol);
        }

    private:
        String titleText;
    };

    // ------------------------------------------------------------------
    // Independent circular Chat button anchored bottom-right of the
    // connected view, mirroring the bottom-left Mixer toggle. Displays an
    // unread badge dot/count when new chat messages arrive while closed.
    // ------------------------------------------------------------------
    class ChatToggleButton : public TextButton
    {
    public:
        explicit ChatToggleButton(RoomSurface& ownerIn) : owner(ownerIn)
        {
            setTitle(TRANS("Chat"));
            setTooltip(TRANS("Chat"));
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void setActiveState(bool isActive)
        {
            if (active != isActive) {
                active = isActive;
                repaint();
            }
        }

        void setUnreadCount(int count)
        {
            if (unreadCount != count) {
                unreadCount = count;
                repaint();
            }
        }

        void clicked(const ModifierKeys&) override
        {
            owner.toggleChatBubble();
        }

        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            ignoreUnused(pressed);
            auto b = getLocalBounds().toFloat().reduced(1.5f);
            setToggleState(active, dontSendNotification);
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawEllipse(b.reduced(1.0f), 2.0f);
            }
            roomstyle::drawSoftShadow(g, b, b.getHeight() * 0.5f, 6.0f, {0.0f, 3.0f}, Colour(0x66000000));
            g.setColour(active ? violetAccent.withAlpha(hovered ? 0.42f : 0.30f)
                               : Colour(0xf21c1827).interpolatedWith(surfaceHigh, hovered ? 0.4f : 0.0f));
            g.fillEllipse(b);
            if (active) {
                g.setColour(violetAccent.withAlpha(0.85f));
                g.drawEllipse(b.reduced(0.5f), 1.6f);
            } else {
                g.setColour(Colour(0x1effffff));
                g.drawEllipse(b.reduced(0.5f), 1.0f);
            }
            const Colour iconColour = active ? textPrimary
                : textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f);
            const auto iconBox = b.withSizeKeepingCentre(20.0f, 20.0f);
            RoomButton::drawIcon(g, RoomButton::Icon::chat, iconBox, iconColour);

            if (unreadCount > 0 && !active) {
                const String badgeText = unreadCount > 9 ? "9+" : String(unreadCount);
                const float badgeH = 18.0f;
                const float badgeW =
                    jmax(badgeH, GlyphArrangement::getStringWidth(roomFont(10.5f, Font::bold), badgeText) + 9.0f);
                const auto badgeRect = Rectangle<float>(b.getRight() - badgeW + 1.0f, b.getY() - 1.0f, badgeW, badgeH);
                g.setColour(redDestruct);
                g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);
                g.setColour(inkBg);
                g.drawRoundedRectangle(badgeRect, badgeH * 0.5f, 1.5f);
                g.setColour(Colours::white);
                g.setFont(roomFont(10.5f, Font::bold));
                g.drawText(badgeText, badgeRect.toNearestInt(), Justification::centred, false);
            }
        }

    private:
        RoomSurface& owner;
        bool active = false;
        int unreadCount = 0;
    };

    // ------------------------------------------------------------------
    // Floating speech-bubble chat popover anchored above the bottom-right
    // Chat button so it never takes up main visual space when collapsed.
    // ------------------------------------------------------------------
    class ChatBubblePopover : public Component
    {
    public:
        explicit ChatBubblePopover(SonobusAudioProcessor& proc) : processor(proc)
        {
            setWantsKeyboardFocus(true);
            setFocusContainerType(Component::FocusContainerType::keyboardFocusContainer);

            headerTitle.setText(TRANS("Chat"), dontSendNotification);
            headerTitle.setFont(roomFont(14.0f, Font::bold));
            headerTitle.setColour(Label::textColourId, textPrimary);
            headerTitle.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(headerTitle);

            closeButton.setIcon(RoomButton::Icon::close);
            closeButton.setIconOnly(true);
            closeButton.setTitle(TRANS("Close"));
            closeButton.setTooltip(TRANS("Close"));
            closeButton.onClick = [this] { if (onClose) onClose(); };
            addAndMakeVisible(closeButton);

            viewport.setViewedComponent(&messageList, false);
            viewport.setScrollBarsShown(true, false);
            viewport.setScrollBarThickness(6);
            viewport.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));
            addAndMakeVisible(viewport);

            input.setColour(TextEditor::backgroundColourId, fieldBg);
            input.setColour(TextEditor::outlineColourId, edgeControl);
            input.setColour(TextEditor::focusedOutlineColourId, focusRing);
            input.setColour(TextEditor::textColourId, textPrimary);
            input.setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
            input.setColour(TextEditor::highlightedTextColourId, textPrimary);
            input.setColour(CaretComponent::caretColourId, violetAccent);
            input.setFont(roomFont(13.5f));
            input.setIndents(10, 7);
            input.setTextToShowWhenEmpty(TRANS("Type a message..."), textMuted);
            input.setTitle(TRANS("Chat message"));
            input.onReturnKey = [this] { submitMessage(); };
            input.onEscapeKey = [this] { if (onClose) onClose(); };
            addAndMakeVisible(input);

            sendButton.setIcon(RoomButton::Icon::send);
            sendButton.setIconOnly(true);
            sendButton.setTitle(TRANS("Send"));
            sendButton.setTooltip(TRANS("Send"));
            sendButton.onClick = [this] { submitMessage(); };
            addAndMakeVisible(sendButton);
        }

        void refreshLocalizedText()
        {
            headerTitle.setText(TRANS("Chat"), dontSendNotification);
            closeButton.setTitle(TRANS("Close"));
            closeButton.setTooltip(TRANS("Close"));
            input.setTextToShowWhenEmpty(TRANS("Type a message..."), textMuted);
            input.setTitle(TRANS("Chat message"));
            sendButton.setTitle(TRANS("Send"));
            sendButton.setTooltip(TRANS("Send"));
            messageList.emptyText = TRANS("No messages yet");
            messageList.repaint();
        }

        void focusInput()
        {
            if (input.isShowing())
                input.grabKeyboardFocus();
        }

        void refreshFromProcessor(bool scrollToBottom)
        {
            const int prevBottomGap = jmax(0, messageList.getHeight() - (viewport.getViewPositionY() + viewport.getHeight()));
            const bool stickToBottom = scrollToBottom || prevBottomGap <= 28;
            messageList.syncEvents(processor.getAllChatEvents());
            layoutMessages();
            if (stickToBottom)
                viewport.setViewPosition(0, jmax(0, messageList.getHeight() - viewport.getHeight()));
        }

        bool keyPressed(const KeyPress& key) override
        {
            if (key == KeyPress::escapeKey) {
                if (onClose) onClose();
                return true;
            }
            return false;
        }

        void paint(Graphics& g) override
        {
            const auto card = getLocalBounds().toFloat().withTrimmedBottom(8.0f).reduced(1.0f);
            Path bubble;
            bubble.addRoundedRectangle(card, 16.0f);
            // small downward speech-bubble tail pointing toward bottom-right chat button
            const float tipX = card.getRight() - 28.0f;
            Path tail;
            tail.startNewSubPath(tipX - 8.0f, card.getBottom() - 1.0f);
            tail.lineTo(tipX, card.getBottom() + 7.5f);
            tail.lineTo(tipX + 8.0f, card.getBottom() - 1.0f);
            tail.closeSubPath();

            roomstyle::drawSoftShadow(g, card, 16.0f, 9.0f, {0.0f, 6.0f}, Colour(0x80000000));
            g.setColour(Colour(0xf71b1726));
            g.fillPath(bubble);
            g.fillPath(tail);
            g.setColour(Colour(0x28ffffff));
            g.strokePath(bubble, PathStrokeType(1.0f));
            // header divider
            g.setColour(Colour(0x16ffffff));
            g.fillRect((int)card.getX() + 12, (int)card.getY() + 38, (int)card.getWidth() - 24, 1);
            // footer divider
            g.fillRect((int)card.getX() + 12, (int)card.getBottom() - 48, (int)card.getWidth() - 24, 1);
        }

        void resized() override
        {
            auto card = getLocalBounds().withTrimmedBottom(8).reduced(2);
            auto header = card.removeFromTop(38).reduced(10, 0);
            closeButton.setBounds(header.removeFromRight(28).withSizeKeepingCentre(26, 26));
            headerTitle.setBounds(header);

            auto footer = card.removeFromBottom(48).reduced(10, 8);
            sendButton.setBounds(footer.removeFromRight(34).withSizeKeepingCentre(32, 32));
            footer.removeFromRight(6);
            input.setBounds(footer);

            viewport.setBounds(card.reduced(6, 4));
            layoutMessages();
        }

        std::function<void()> onClose;
        std::function<void(const String&)> onSendMessage;

    private:
        class MessageList : public Component
        {
        public:
            String emptyText { TRANS("No messages yet") };

            void syncEvents(const SBChatEventList& source)
            {
                const ScopedLock sl(source.getLock());
                items.clearQuick();
                const int start = jmax(0, source.size() - 200);
                for (int i = start; i < source.size(); ++i)
                    items.add(source.getReference(i));
                repaint();
            }

            int computeHeightForWidth(int width) const
            {
                if (items.isEmpty())
                    return 64;
                const int maxBubbleW = jmax(80, (int)(width * 0.78f));
                const Font msgFont = roomFont(13.0f);
                const Font nameFont = roomFont(11.0f, Font::bold);
                int y = 6;
                for (const auto& ev : items) {
                    if (ev.type == SBChatEvent::SystemType) {
                        AttributedString as;
                        as.append(ev.message, roomFont(11.5f), textMuted);
                        TextLayout tl;
                        tl.createLayout(as, (float)jmax(60, width - 24));
                        y += (int)std::ceil(tl.getHeight()) + 10;
                        continue;
                    }
                    const bool isSelf = (ev.type == SBChatEvent::SelfType);
                    if (!isSelf && ev.from.isNotEmpty())
                        y += (int)std::ceil(nameFont.getHeight()) + 2;
                    AttributedString as;
                    as.append(ev.message, msgFont, textPrimary);
                    TextLayout tl;
                    tl.createLayout(as, (float)(maxBubbleW - 18));
                    y += (int)std::ceil(tl.getHeight()) + 14 + 8;
                }
                return y + 6;
            }

            void paint(Graphics& g) override
            {
                if (items.isEmpty()) {
                    g.setColour(textMuted);
                    g.setFont(roomFont(13.0f));
                    g.drawText(emptyText, getLocalBounds(), Justification::centred, false);
                    return;
                }

                const int width = getWidth();
                const int maxBubbleW = jmax(80, (int)(width * 0.78f));
                const Font msgFont = roomFont(13.0f);
                const Font nameFont = roomFont(11.0f, Font::bold);
                int y = 6;

                for (const auto& ev : items) {
                    if (ev.type == SBChatEvent::SystemType) {
                        AttributedString as;
                        as.setJustification(Justification::centred);
                        as.append(ev.message, roomFont(11.5f), textMuted);
                        TextLayout tl;
                        tl.createLayout(as, (float)jmax(60, width - 24));
                        const int h = (int)std::ceil(tl.getHeight());
                        tl.draw(g, Rectangle<float>(12.0f, (float)y, (float)jmax(60, width - 24), (float)h + 2.0f));
                        y += h + 10;
                        continue;
                    }

                    const bool isSelf = (ev.type == SBChatEvent::SelfType);
                    if (!isSelf && ev.from.isNotEmpty()) {
                        uint32 h = 5381;
                        for (const auto c : ev.from)
                            h = h * 33 + (uint32)c;
                        static const float hues[] = { 0.74f, 0.55f, 0.94f, 0.45f, 0.63f, 0.85f, 0.36f, 0.70f, 0.50f, 0.90f };
                        g.setColour(Colour::fromHSV(hues[h % 10], 0.48f, 0.88f, 1.0f));
                        g.setFont(nameFont);
                        const int nameH = (int)std::ceil(nameFont.getHeight());
                        g.drawText(ev.from, 10, y, width - 20, nameH, Justification::centredLeft, true);
                        y += nameH + 2;
                    }

                    AttributedString as;
                    as.append(ev.message, msgFont, textPrimary);
                    TextLayout tl;
                    tl.createLayout(as, (float)(maxBubbleW - 18));
                    const float textW = jmin((float)(maxBubbleW - 18), tl.getWidth());
                    const float bubbleW = jmax(36.0f, textW + 18.0f);
                    const float bubbleH = std::ceil(tl.getHeight()) + 12.0f;
                    const float bx = isSelf ? ((float)width - bubbleW - 8.0f) : 8.0f;
                    const Rectangle<float> bubbleRect(bx, (float)y, bubbleW, bubbleH);

                    g.setColour(isSelf ? violetDeep.withAlpha(0.75f) : surfaceHigh);
                    g.fillRoundedRectangle(bubbleRect, 11.0f);
                    g.setColour(isSelf ? violetAccent.withAlpha(0.35f) : edge);
                    g.drawRoundedRectangle(bubbleRect, 11.0f, 0.9f);
                    tl.draw(g, bubbleRect.reduced(9.0f, 6.0f));
                    y += (int)bubbleH + 8;
                }
            }

        private:
            Array<SBChatEvent> items;
        };

        void layoutMessages()
        {
            const int w = jmax(120, viewport.getMaximumVisibleWidth());
            const int h = jmax(viewport.getHeight(), messageList.computeHeightForWidth(w));
            messageList.setSize(w, h);
        }

        void submitMessage()
        {
            const auto text = input.getText().trim();
            if (text.isEmpty())
                return;
            input.clear();
            if (onSendMessage)
                onSendMessage(text);
            refreshFromProcessor(true);
        }

        SonobusAudioProcessor& processor;
        Label headerTitle;
        RoomButton closeButton { RoomButton::Style::ghost };
        Viewport viewport;
        MessageList messageList;
        TextEditor input;
        RoomButton sendButton { RoomButton::Style::primary };
    };

    // ------------------------------------------------------------------
    // ------------------------------------------------------------------
    // Frameless, translucent always-on-top Picture-in-Picture HUD overlay.
    // Top: drag header (status + room title + unread badge + expand icon).
    // Middle: remote participants with individual speaking dots & meters.
    // Bottom: separated self microphone strip (mute toggle + self label +
    //         self input meter) so own mic and peers are never conflated.
    // ------------------------------------------------------------------
    class PiPOverlayWindow : public Component
    {
    public:
        static constexpr int overlayWidth = 264;
        static constexpr int headerH = 30;
        static constexpr int peerRowH = 24;
        static constexpr int selfRowH = 40;
        static constexpr int maxVisiblePeers = 5;

        explicit PiPOverlayWindow(RoomLookAndFeel& lnf)
        {
            setLookAndFeel(&lnf);
            setOpaque(false);
            setAlwaysOnTop(true);
            setWantsKeyboardFocus(true);

            exitButton.setIcon(RoomButton::Icon::pipExit);
            exitButton.setIconOnly(true);
            exitButton.setTitle(TRANS("Exit Picture-in-Picture"));
            exitButton.setTooltip(TRANS("Exit Picture-in-Picture"));
            exitButton.onClick = [this] { if (onExitPiP) onExitPiP(); };
            addAndMakeVisible(exitButton);

            chatBadgeButton.setTitle(TRANS("Chat"));
            chatBadgeButton.setTooltip(TRANS("Chat"));
            chatBadgeButton.onClick = [this] { if (onOpenChat) onOpenChat(); };
            addChildComponent(chatBadgeButton);

            muteButton.setIcon(RoomButton::Icon::mic);
            muteButton.setIconOnly(true);
            muteButton.setTitle(TRANS("Mute"));
            muteButton.setTooltip(TRANS("Mute"));
            muteButton.onClick = [this] { if (onToggleMute) onToggleMute(); };
            addAndMakeVisible(muteButton);
        }

        ~PiPOverlayWindow() override
        {
            dismiss();
            setLookAndFeel(nullptr);
        }

        void present(Rectangle<int> anchorWindowBounds)
        {
            const int h = preferredHeight();
            if (!isOnDesktop()) {
                addToDesktop(ComponentPeer::windowIsSemiTransparent | ComponentPeer::windowHasDropShadow);
                setAlwaysOnTop(true);
               #if JUCE_MAC
                if (auto* peer = getPeer())
                    configureMacFloatingOverlayWindow(peer->getNativeHandle());
               #endif
            }

            Rectangle<int> target;
            if (hasSavedPosition) {
                target = { savedPosition.x, savedPosition.y, overlayWidth, h };
            } else {
                Rectangle<int> workArea;
                if (!anchorWindowBounds.isEmpty()) {
                    if (const auto* d = Desktop::getInstance().getDisplays().getDisplayForRect(anchorWindowBounds))
                        workArea = d->userBounds.toNearestInt().reduced(20);
                }
                if (workArea.isEmpty()) {
                    if (const auto* d = Desktop::getInstance().getDisplays().getPrimaryDisplay())
                        workArea = d->userBounds.toNearestInt().reduced(20);
                }
                target = { workArea.getRight() - overlayWidth, workArea.getBottom() - h, overlayWidth, h };
            }
            if (const auto* d = Desktop::getInstance().getDisplays().getDisplayForRect(target))
                target = target.constrainedWithin(d->userBounds.toNearestInt().reduced(8));

            setBounds(target);
            setVisible(true);
            toFront(false);
        }

        void dismiss()
        {
            if (isOnDesktop()) {
                savedPosition = getScreenPosition();
                hasSavedPosition = true;
                setVisible(false);
                removeFromDesktop();
            }
        }

        void setRoomTitle(const String& text)
        {
            if (roomTitle != text) {
                roomTitle = text;
                repaint();
            }
        }

        void setInRoom(bool joined)
        {
            if (inRoom != joined) {
                inRoom = joined;
                updateOverlayHeight();
                repaint();
            }
        }

        void setUnreadCount(int count)
        {
            if (unreadCount != count) {
                unreadCount = count;
                chatBadgeButton.unreadCount = count;
                chatBadgeButton.setVisible(count > 0 && inRoom);
                resized();
                repaint();
            }
        }

        void refreshLocalizedText()
        {
            exitButton.setTitle(TRANS("Exit Picture-in-Picture"));
            exitButton.setTooltip(TRANS("Exit Picture-in-Picture"));
            chatBadgeButton.setTitle(TRANS("Chat"));
            chatBadgeButton.setTooltip(TRANS("Chat"));
            const auto muteTip = selfMuted ? TRANS("Unmute") : TRANS("Mute");
            muteButton.setTitle(muteTip);
            muteButton.setTooltip(muteTip);
            repaint();
        }

        void tick(double nowMs, bool joined, SonobusAudioProcessor& processor)
        {
            if (!isOnDesktop())
                return;

            setInRoom(joined);
            const double dtMs = jmax(1.0, nowMs - lastTickMs);
            lastTickMs = nowMs;
            const float release = (float)std::exp(-dtMs / 240.0);

            // Smooth hover opacity transition so idle HUD stays mostly transparent
            const bool over = isMouseOver(true);
            const float targetHover = over ? 1.0f : 0.0f;
            hoverAlpha += (targetHover - hoverAlpha) * 0.22f;

            // Self mic state & input meter (strictly separated from peers)
            const bool isMuted = processor.getValueTreeState()
                .getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0.0f;
            if (isMuted != selfMuted) {
                selfMuted = isMuted;
                muteButton.setIcon(selfMuted ? RoomButton::Icon::micMuted : RoomButton::Icon::mic);
                muteButton.setActiveDanger(selfMuted);
                const auto tip = selfMuted ? TRANS("Unmute") : TRANS("Mute");
                muteButton.setTitle(tip);
                muteButton.setTooltip(tip);
            }
            selfName = processor.getCurrentUsername();
            if (selfMuted) {
                selfLevel *= release;
                if (selfLevel < 0.005f) selfLevel = 0.0f;
            } else {
                float maxLvl = 0.0f;
                auto& meterSource = processor.getSendMeterSource();
                for (int ch = 0; ch < meterSource.getNumChannels(); ++ch)
                    maxLvl = jmax(maxLvl, meterSource.getRecentPeak(ch));
                const float measured = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(maxLvl, -60.0f) + 60.0f) / 60.0f);
                selfLevel = jmax(measured, selfLevel * release);
                if (selfLevel < 0.004f) selfLevel = 0.0f;
            }

            // Per-peer live voice activity (each peer gets its own real incoming peak)
            const int numPeers = joined ? processor.getNumberRemotePeers() : 0;
            const bool countChanged = (numPeers != totalPeers);
            totalPeers = numPeers;
            const int shownCount = jmin(numPeers, maxVisiblePeers);
            if ((int)peerRows.size() != shownCount)
                peerRows.resize((size_t)shownCount);

            for (int i = 0; i < shownCount; ++i) {
                auto& row = peerRows[(size_t)i];
                const auto uname = processor.getRemotePeerUserName(i);
                if (row.userName != uname) {
                    row.userName = uname;
                    row.level = 0.0f;
                }
                row.displayName = processor.getRemotePeerDisplayName(i);
                row.muted = !processor.getRemotePeerRecvAllow(i);
                const float peak = processor.consumeRemotePeerRecvPeak(i);
                const float measured = row.muted
                    ? 0.0f
                    : jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(peak, -60.0f) + 60.0f) / 60.0f);
                row.level = jmax(measured, row.level * release);
                if (row.level < 0.004f) row.level = 0.0f;
            }
            // Drain peaks for any overflow peers beyond maxVisiblePeers
            for (int i = shownCount; i < numPeers; ++i)
                processor.consumeRemotePeerRecvPeak(i);

            if (countChanged)
                updateOverlayHeight();
            repaint();
        }

        bool keyPressed(const KeyPress& key) override
        {
            if (key == KeyPress::escapeKey) {
                if (onExitPiP) onExitPiP();
                return true;
            }
            return false;
        }

        void mouseDown(const MouseEvent& e) override
        {
            if (e.mods.isLeftButtonDown())
                dragger.startDraggingComponent(this, e);
        }

        void mouseDrag(const MouseEvent& e) override
        {
            if (e.mods.isLeftButtonDown()) {
                dragger.dragComponent(this, e, nullptr);
                savedPosition = getScreenPosition();
                hasSavedPosition = true;
            }
        }

        void mouseDoubleClick(const MouseEvent& e) override
        {
            if (e.position.y <= (float)headerH + 6.0f && onExitPiP)
                onExitPiP();
        }

        void paint(Graphics& g) override
        {
            const auto card = getLocalBounds().toFloat().reduced(1.0f);
            // Translucent dark glass: ~44% opaque at rest (unobtrusive), ~80% on hover
            const float bgAlpha = jmap(hoverAlpha, 0.44f, 0.80f);
            const float borderAlpha = jmap(hoverAlpha, 0.16f, 0.30f);

            g.setColour(Colour(0xff13101c).withAlpha(bgAlpha));
            g.fillRoundedRectangle(card, 13.0f);

            // Subtle translucent top header band
            {
                Graphics::ScopedSaveState clipState(g);
                Path cardClip;
                cardClip.addRoundedRectangle(card, 13.0f);
                g.reduceClipRegion(cardClip);
                g.setColour(Colour(0xffffffff).withAlpha(jmap(hoverAlpha, 0.05f, 0.09f)));
                g.fillRect(card.getX(), card.getY(), card.getWidth(), (float)headerH);
                g.setColour(Colour(0xffffffff).withAlpha(0.10f));
                g.fillRect(card.getX(), card.getY() + (float)headerH, card.getWidth(), 1.0f);
            }

            g.setColour(Colour(0xffffffff).withAlpha(borderAlpha));
            g.drawRoundedRectangle(card, 13.0f, 1.0f);

            // Header: status dot + room title with soft shadow for legibility over any wallpaper
            const Colour statusDot = inRoom ? (totalPeers > 0 ? greenSpeak : violetAccent) : textMuted;
            const float dotY = card.getY() + ((float)headerH - 7.0f) * 0.5f;
            g.setColour(statusDot);
            g.fillEllipse(card.getX() + 11.0f, dotY, 7.0f, 7.0f);

            const int titleRight = chatBadgeButton.isVisible() ? (chatBadgeButton.getX() - 4) : (exitButton.getX() - 4);
            const Rectangle<int> titleRect((int)card.getX() + 24, (int)card.getY(),
                                           jmax(20, titleRight - ((int)card.getX() + 24)), headerH);
            g.setFont(roomFont(12.5f, Font::bold));
            g.setColour(Colour(0x99000000));
            g.drawFittedText(roomTitle, titleRect.translated(0, 1), Justification::centredLeft, 1, 0.8f);
            g.setColour(textPrimary.withAlpha(jmap(hoverAlpha, 0.90f, 1.0f)));
            g.drawFittedText(roomTitle, titleRect, Justification::centredLeft, 1, 0.8f);

            // Middle: Remote participants voice rows
            int y = (int)card.getY() + headerH + 6;
            const int leftX = (int)card.getX() + 11;
            const int innerW = (int)card.getWidth() - 22;

            if (!inRoom || totalPeers == 0) {
                g.setFont(roomFont(11.5f));
                g.setColour(textSecondary.withAlpha(jmap(hoverAlpha, 0.78f, 0.95f)));
                const auto msg = !inRoom ? TRANS("Not connected") : TRANS("Waiting...");
                g.drawFittedText(msg, Rectangle<int>(leftX, y, innerW, peerRowH), Justification::centredLeft, 1);
                y += peerRowH;
            } else {
                constexpr int barW = 64;
                for (const auto& peer : peerRows) {
                    const bool speaking = !peer.muted && peer.level > 0.08f;
                    const float cy = (float)y + (float)peerRowH * 0.5f;

                    // Speaking / muted indicator dot
                    if (speaking) {
                        g.setColour(greenSpeak.withAlpha(0.28f));
                        g.fillEllipse((float)leftX - 2.0f, cy - 5.5f, 11.0f, 11.0f);
                    }
                    g.setColour(peer.muted ? redDestruct.withAlpha(0.85f)
                                           : speaking ? greenSpeak : textMuted.withAlpha(0.50f));
                    g.fillEllipse((float)leftX, cy - 3.5f, 7.0f, 7.0f);

                    // Peer name
                    const Rectangle<int> nameRect(leftX + 14, y, jmax(20, innerW - 14 - barW - 8), peerRowH);
                    g.setFont(roomFont(12.0f, speaking ? Font::bold : Font::plain));
                    g.setColour(Colour(0x88000000));
                    g.drawFittedText(peer.displayName, nameRect.translated(0, 1), Justification::centredLeft, 1, 0.85f);
                    g.setColour(peer.muted ? textMuted.withAlpha(0.65f)
                                           : speaking ? textPrimary : textSecondary.withAlpha(0.92f));
                    g.drawFittedText(peer.displayName, nameRect, Justification::centredLeft, 1, 0.85f);

                    // Peer's own voice level bar
                    const Rectangle<float> barRect((float)(leftX + innerW - barW), cy - 2.0f, (float)barW, 4.0f);
                    paintMiniBar(g, barRect, peer.level, peer.muted);
                    y += peerRowH;
                }
                if (totalPeers > maxVisiblePeers) {
                    g.setFont(roomFont(10.5f));
                    g.setColour(textMuted);
                    g.drawText("+" + String(totalPeers - maxVisiblePeers),
                               Rectangle<int>(leftX + 14, y, innerW - 14, 16), Justification::centredLeft, false);
                    y += 16;
                }
            }

            // Hairline divider separating peers (above) from self mic control (below)
            y += 4;
            g.setColour(Colour(0xffffffff).withAlpha(0.14f));
            g.fillRect(leftX, y, innerW, 1);
            y += 5;

            // Bottom: Self microphone section (unmistakably YOUR mic)
            const int selfTextX = muteButton.getRight() + 9;
            const int selfTextW = jmax(20, (int)card.getRight() - 11 - selfTextX);
            const auto selfLabel = selfName.isNotEmpty() ? selfName : TRANS("You");
            const auto statusText = selfMuted ? TRANS("Muted") : TRANS("Mic");
            const int statusW = GlyphArrangement::getStringWidthInt(roomFont(10.5f, Font::bold), statusText) + 4;

            g.setFont(roomFont(11.5f, Font::bold));
            g.setColour(Colour(0x88000000));
            g.drawFittedText(selfLabel, Rectangle<int>(selfTextX, y + 3, jmax(20, selfTextW - statusW - 4), 15).translated(0, 1),
                             Justification::centredLeft, 1, 0.85f);
            g.setColour(selfMuted ? textMuted : textPrimary.withAlpha(0.95f));
            g.drawFittedText(selfLabel, Rectangle<int>(selfTextX, y + 3, jmax(20, selfTextW - statusW - 4), 15),
                             Justification::centredLeft, 1, 0.85f);

            g.setFont(roomFont(10.5f, Font::bold));
            g.setColour(selfMuted ? redMutedText : greenSpeak.withAlpha(0.90f));
            g.drawText(statusText, Rectangle<int>(selfTextX + selfTextW - statusW, y + 3, statusW, 15),
                       Justification::centredRight, false);

            // Self input level bar directly below own name
            const Rectangle<float> selfBarRect((float)selfTextX, (float)(y + 23), (float)selfTextW, 4.5f);
            paintMiniBar(g, selfBarRect, selfLevel, selfMuted);
        }

        void resized() override
        {
            const auto card = getLocalBounds().reduced(1);
            const int btnSize = 24;
            const int btnY = card.getY() + (headerH - btnSize) / 2;
            exitButton.setBounds(card.getRight() - 6 - btnSize, btnY, btnSize, btnSize);
            if (chatBadgeButton.isVisible())
                chatBadgeButton.setBounds(exitButton.getX() - 4 - 30, btnY + 2, 30, 20);
            else
                chatBadgeButton.setBounds({});

            const int selfY = card.getBottom() - 6 - selfRowH;
            muteButton.setBounds(card.getX() + 10, selfY + (selfRowH - 30) / 2, 30, 30);
        }

        std::function<void()> onExitPiP;
        std::function<void()> onOpenChat;
        std::function<void()> onToggleMute;

    private:
        struct PeerVoiceRow
        {
            String userName;
            String displayName;
            float level = 0.0f;
            bool muted = false;
        };

        class ChatUnreadPill : public Button
        {
        public:
            ChatUnreadPill() : Button("pipChatUnread")
            {
                setMouseCursor(MouseCursor::PointingHandCursor);
                setWantsKeyboardFocus(false);
            }
            int unreadCount = 0;
            void paintButton(Graphics& g, bool hovered, bool) override
            {
                auto b = getLocalBounds().toFloat().reduced(0.5f);
                g.setColour(redDestruct.withAlpha(hovered ? 1.0f : 0.88f));
                g.fillRoundedRectangle(b, b.getHeight() * 0.5f);
                g.setColour(Colours::white);
                g.setFont(roomFont(10.0f, Font::bold));
                const String txt = unreadCount > 9 ? "9+" : String(unreadCount);
                g.drawText(txt, b.toNearestInt(), Justification::centred, false);
            }
        };

        static void paintMiniBar(Graphics& g, Rectangle<float> r, float level, bool muted)
        {
            g.setColour(Colour(0x28ffffff));
            g.fillRoundedRectangle(r, r.getHeight() * 0.5f);
            if (muted || level <= 0.005f)
                return;
            const float fw = jmax(r.getHeight(), r.getWidth() * jlimit(0.0f, 1.0f, level));
            auto fillRect = r.withWidth(fw);
            ColourGradient grad(greenSpeak, fillRect.getX(), 0.0f,
                                violetAccent, r.getRight(), 0.0f, false);
            grad.addColour(0.85, violetAccent);
            grad.addColour(1.0, redDestruct);
            g.setGradientFill(grad);
            g.fillRoundedRectangle(fillRect, r.getHeight() * 0.5f);
        }

        int preferredHeight() const
        {
            const int rows = (inRoom && totalPeers > 0) ? jmin(totalPeers, maxVisiblePeers) : 1;
            const int overflowH = (inRoom && totalPeers > maxVisiblePeers) ? 16 : 0;
            return 2 + headerH + 6 + rows * peerRowH + overflowH + 10 + selfRowH + 6;
        }

        void updateOverlayHeight()
        {
            if (!isOnDesktop())
                return;
            const int targetH = preferredHeight();
            if (getHeight() == targetH)
                return;
            const int oldBottom = getBottom();
            Rectangle<int> next(getX(), oldBottom - targetH, overlayWidth, targetH);
            if (const auto* d = Desktop::getInstance().getDisplays().getDisplayForRect(getBounds()))
                next = next.constrainedWithin(d->userBounds.toNearestInt().reduced(8));
            setBounds(next);
            savedPosition = getScreenPosition();
            hasSavedPosition = true;
        }

        String roomTitle { TRANS("SonoRoom") };
        String selfName;
        RoomButton exitButton { RoomButton::Style::ghost };
        ChatUnreadPill chatBadgeButton;
        RoomButton muteButton { RoomButton::Style::pill };
        ComponentDragger dragger;
        std::vector<PeerVoiceRow> peerRows;
        Point<int> savedPosition;
        bool hasSavedPosition = false;
        bool inRoom = false;
        bool selfMuted = false;
        int totalPeers = 0;
        int unreadCount = 0;
        float selfLevel = 0.0f;
        float hoverAlpha = 0.0f;
        double lastTickMs = Time::getMillisecondCounterHiRes();
    };

    // ------------------------------------------------------------------
    // Independent circular Mixer button anchored bottom-left of the
    // connected view, outside the control bar pill. Toggles the embedded
    // mixer console open or closed.
    // ------------------------------------------------------------------
    class MixerToggleButton : public TextButton
    {
    public:
        explicit MixerToggleButton(RoomSurface& ownerIn) : owner(ownerIn)
        {
            setButtonText(TRANS("Mixer"));
            setTitle(TRANS("Mixer"));
            setTooltip(TRANS("Mixer"));
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void clicked(const ModifierKeys&) override { owner.toggleMixerExpanded(); }

        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            auto b = getLocalBounds().toFloat().reduced(1.0f);
            const bool active = owner.mixerViewport.isVisible();
            const float radius = b.getHeight() * 0.5f;
            setToggleState(active, dontSendNotification);
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(b.reduced(1.0f), jmax(2.0f, radius - 1.0f), 1.8f);
            }
            roomstyle::drawSoftShadow(g, b, radius, 5.0f, {0.0f, 2.0f}, Colour(0x44000000));
            g.setColour(active ? violetAccent.withAlpha(pressed   ? 0.45f
                                                        : hovered ? 0.40f
                                                                  : 0.30f)
                               : Colour(0xf21c1827).interpolatedWith(surfaceHigh, hovered || pressed ? 0.5f : 0.0f));
            g.fillRoundedRectangle(b, radius);
            g.setColour(active ? violetAccent.withAlpha(0.85f) : Colour(0x22ffffff));
            g.drawRoundedRectangle(b, radius, active ? 1.5f : 1.0f);

            const Colour contentColour =
                active ? textPrimary : textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f);
            const auto label = getButtonText().isNotEmpty() ? getButtonText() : TRANS("Mixer");
            const auto font = roomFont(12.0f, Font::bold);
            const float textW = GlyphArrangement::getStringWidth(font, label);
            constexpr float iconW = 17.0f;
            constexpr float gap = 6.0f;
            const float groupW = iconW + gap + textW;
            const float startX = b.getCentreX() - groupW * 0.5f;
            const float cy = b.getCentreY();

            g.setColour(contentColour);
            const float cx = startX + iconW * 0.5f;
            constexpr float half = 7.0f;
            constexpr float spacing = 5.4f;
            static const float knobOffsets[] = {-2.8f, 2.6f, -0.8f};
            for (int i = 0; i < 3; ++i) {
                const float x = cx + (float)(i - 1) * spacing;
                Path track;
                track.startNewSubPath(x, cy - half);
                track.lineTo(x, cy + half);
                g.strokePath(track, PathStrokeType(1.4f, PathStrokeType::curved, PathStrokeType::rounded));
                const float ky = cy + knobOffsets[i];
                g.fillEllipse(x - 1.8f, ky - 1.8f, 3.6f, 3.6f);
            }
            g.setFont(font);
            g.drawText(label, Rectangle<int>((int)(startX + iconW + gap), 0, (int)textW + 2, getHeight()),
                       Justification::centredLeft, false);
        }

    private:
        RoomSurface& owner;
    };

    // ------------------------------------------------------------------
    // Unified floating bottom dock: ONE continuous rounded surface hosting
    //   upper tier (38px, hidden while the mixer is expanded):
    //     clickable shared-reverb status dot + label (opens the drawer) |
    //     horizontal wet slider + live % readout + compact Hear pill toggle
    //     (always visible/interactive while hosting, even in a solo room)
    //   lower tier (56px): main controls
    //     left: mute + self avatar + input meter | right: audio settings + leave
    // A single shadow + single 1px border per dock (no stacked pills).
    // ------------------------------------------------------------------
    class BottomDock : public Component
    {
    public:
        static constexpr int metTierH = 36;
        static constexpr int upperTierH = 38;
        static constexpr int lowerTierH = 56;

        explicit BottomDock(RoomSurface& ownerIn)
            : owner(ownerIn), processor(ownerIn.processor),
              level(Slider::LinearHorizontal, Slider::NoTextBox),
              metLevel(Slider::LinearHorizontal, Slider::NoTextBox)
        {
            selfAvatarButton.plusBadge = false;
            selfAvatarButton.hoverEdit = false;
            selfAvatarButton.setTitle(TRANS("Change icon"));
            selfAvatarButton.setTooltip(TRANS("Change your icon"));
            selfAvatarButton.getImage = [this] { return owner.getAvatarImagePtr(); };
            selfAvatarButton.getName = [this] { return owner.currentSelfDisplayName(); };
            selfAvatarButton.getMuted = [this] { return owner.mute.getToggleState(); };
            selfAvatarButton.onClick = [this] { owner.openAvatarPopover(&selfAvatarButton); };
            addAndMakeVisible(selfAvatarButton);

            statusButton.onClick = [this] { owner.openSharedReverbDrawer(); };
            statusButton.setTitle(TRANS("Shared reverb"));
            statusButton.setTooltip(TRANS("Shared reverb"));
            statusButton.setWantsKeyboardFocus(true);
            statusButton.setMouseClickGrabsKeyboardFocus(false);
            addAndMakeVisible(statusButton);

            level.setRange(0.0, 1.0, 0.01);
            level.setScrollWheelEnabled(false);
            level.setWantsKeyboardFocus(true);
            level.setMouseClickGrabsKeyboardFocus(false);
            level.setTitle(TRANS("Shared reverb wet level"));
            level.setTooltip(TRANS("Shared reverb wet level"));
            level.onValueChange = [this] {
                processor.sharedReverbLevel = (float)level.getValue();
                updateReadout();
            };
            addAndMakeVisible(level);

            readout.setFont(roomFont(11.5f, Font::bold));
            readout.setColour(Label::textColourId, textMuted);
            readout.setJustificationType(Justification::centredRight);
            readout.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(readout);

            hearButton.isOn = [this] { return hearOn; };
            hearButton.setWantsKeyboardFocus(true);
            hearButton.setMouseClickGrabsKeyboardFocus(false);
            hearButton.setButtonText(TRANS("Hear"));
            hearButton.setTitle(TRANS("Hear"));
            hearButton.setTooltip(TRANS("Hear shared reverb"));
            hearButton.onClick = [this] { owner.toggleSharedReverbHear(); };
            addAndMakeVisible(hearButton);

            // Compact metronome tier (shown only while local or remote metronome is active)
            metStatusButton.text = TRANS("Metronome");
            metStatusButton.active = true;
            metStatusButton.customDot = Colour(0xffe08b3e);
            metStatusButton.setTitle(TRANS("Metronome"));
            metStatusButton.setButtonText(TRANS("Metronome"));
            metStatusButton.setTooltip(TRANS("Metronome"));
            metStatusButton.setWantsKeyboardFocus(true);
            metStatusButton.setMouseClickGrabsKeyboardFocus(false);
            metStatusButton.onClick = [this] { owner.toggleMixerExpanded(); };
            addChildComponent(metStatusButton);

            metBeatDot.setInterceptsMouseClicks(false, false);
            addChildComponent(metBeatDot);

            metBpmLabel.setFont(roomFont(11.5f, Font::bold));
            metBpmLabel.setColour(Label::textColourId, textPrimary);
            metBpmLabel.setJustificationType(Justification::centred);
            metBpmLabel.setInterceptsMouseClicks(false, false);
            addChildComponent(metBpmLabel);

            metTapButton.isOn = [] { return false; };
            metTapButton.activeColour = Colour(0xffe08b3e);
            metTapButton.setWantsKeyboardFocus(true);
            metTapButton.setMouseClickGrabsKeyboardFocus(false);
            metTapButton.setButtonText(TRANS("Tap"));
            metTapButton.setTitle(TRANS("Tap Tempo"));
            metTapButton.setTooltip(TRANS("Tap Tempo (T)"));
            metTapButton.onClick = [this] {
                if (processor.tapMetronomeTempo().has_value())
                    syncFromProcessor();
            };
            addChildComponent(metTapButton);

            metLevel.setRange(0.0, 1.0, 0.01);
            metLevel.setScrollWheelEnabled(false);
            metLevel.setWantsKeyboardFocus(true);
            metLevel.setMouseClickGrabsKeyboardFocus(false);
            metLevel.setTitle(TRANS("Metronome Gain"));
            metLevel.setTooltip(TRANS("Metronome Gain"));
            metLevel.onValueChange = [this] {
                if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMetGain))
                    p->setValueNotifyingHost(p->convertTo0to1((float)metLevel.getValue()));
                updateMetReadout();
            };
            addChildComponent(metLevel);

            metReadout.setFont(roomFont(11.5f, Font::bold));
            metReadout.setColour(Label::textColourId, textMuted);
            metReadout.setJustificationType(Justification::centredRight);
            metReadout.setInterceptsMouseClicks(false, false);
            addChildComponent(metReadout);

            metMuteButton.isOn = [this] { return metMuted; };
            metMuteButton.activeColour = redDestruct;
            metMuteButton.iconMode = true;
            metMuteButton.setWantsKeyboardFocus(true);
            metMuteButton.setMouseClickGrabsKeyboardFocus(false);
            metMuteButton.setButtonText(TRANS("Mute"));
            metMuteButton.setTitle(TRANS("Mute"));
            metMuteButton.setTooltip(TRANS("Mute Metronome"));
            metMuteButton.onClick = [this] {
                if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMetMuted))
                    p->setValueNotifyingHost(processor.getMetronomeMuted() ? 0.0f : 1.0f);
                syncFromProcessor();
            };
            addChildComponent(metMuteButton);

            metStreamButton.isOn = [this] { return metStreamOn; };
            metStreamButton.activeColour = greenSpeak;
            metStreamButton.setWantsKeyboardFocus(true);
            metStreamButton.setMouseClickGrabsKeyboardFocus(false);
            metStreamButton.setButtonText(TRANS("Stream"));
            metStreamButton.setTitle(TRANS("Stream"));
            metStreamButton.setTooltip(TRANS("Send Metronome to Stream"));
            metStreamButton.onClick = [this] {
                if (auto* p = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMetSendToStream))
                    p->setValueNotifyingHost(processor.getMetronomeSendToStream() ? 0.0f : 1.0f);
                syncFromProcessor();
            };
            addChildComponent(metStreamButton);

            syncFromProcessor();
        }

        void setStripVisible(bool shouldBeVisible, bool shouldShowMet)
        {
            if (stripVisible == shouldBeVisible && metStripVisible == shouldShowMet)
                return;
            stripVisible = shouldBeVisible;
            metStripVisible = shouldShowMet;
            for (auto* c : std::initializer_list<Component*> { &statusButton, &level, &readout, &hearButton })
                c->setVisible(shouldBeVisible);
            for (auto* c : std::initializer_list<Component*>{&metStatusButton, &metBeatDot, &metBpmLabel, &metTapButton,
                                                             &metLevel, &metReadout, &metMuteButton, &metStreamButton})
                c->setVisible(shouldShowMet);
            resized();
            repaint();
        }

        void updateMetBeatState(const SonoAudio::MetronomeBeatState& state)
        {
            if (metStripVisible)
                metBeatDot.updateState(state);
        }

        // Bidirectional sync with processor state so edits from SharedReverbView
        // or the embedded Mixer stay live without fighting an active drag.
        void syncFromProcessor()
        {
            const auto host = processor.getSharedReverbHost();
            const bool isHosting = host.isNotEmpty() && host == processor.getCurrentUsername();
            const bool isActive = host.isNotEmpty();
            const bool isHearOn = processor.isSharedReverbHearEnabled();
            const float v = processor.sharedReverbLevel.get();

            bool layoutChanged = false;
            if (host != lastHost || isHosting != hosting || isActive != active) {
                lastHost = host;
                hosting = isHosting;
                active = isActive;
                statusButton.hosting = hosting;
                statusButton.active = active;
                statusButton.text = hosting ? TRANS("Hosting")
                                  : active ? TRANS("Host:") + " " + host
                                           : TRANS("Shared reverb");
                statusButton.setTitle(statusButton.text);
                statusButton.setButtonText(statusButton.text);
                statusButton.repaint();
                layoutChanged = true;
            }
            if (isHearOn != hearOn) {
                hearOn = isHearOn;
                hearButton.setToggleState(hearOn, dontSendNotification);
                hearButton.repaint();
                level.setAlpha(1.0f);
                readout.setAlpha(1.0f);
            }
            if (!level.isMouseButtonDown() && std::abs((float)level.getValue() - v) > 0.004f)
                level.setValue(v, dontSendNotification);
            updateReadout();

            const bool isMetLocalOn = processor.isMetronomeEnabled();
            const bool isMetRemoteOnly = !isMetLocalOn && processor.hasRemoteMetronome();
            const bool isMetMuted = processor.getMetronomeMuted();
            const bool isMetStream = processor.getMetronomeSendToStream();
            const float mv = processor.getMetronomeGain();
            const int bpmInt = roundToInt(processor.getMetronomeTempo());
            if (isMetRemoteOnly != metRemoteOnly) {
                metRemoteOnly = isMetRemoteOnly;
                metStatusButton.text = metRemoteOnly ? TRANS("Remote") : TRANS("Metronome");
                metStatusButton.customDot = metRemoteOnly ? Colour(0xff6ee7ff) : Colour(0xffe08b3e);
                metStatusButton.setTooltip(metRemoteOnly ? TRANS("Remote Metronome") : TRANS("Metronome"));
                metStatusButton.repaint();
                metTapButton.setEnabled(!metRemoteOnly);
                metTapButton.setAlpha(metRemoteOnly ? 0.4f : 1.0f);
                metBpmLabel.setAlpha(metRemoteOnly ? 0.45f : 1.0f);
                layoutChanged = true;
            }
            const auto bpmText = metRemoteOnly ? String("--") : (String(bpmInt) + " BPM");
            if (metBpmLabel.getText() != bpmText)
                metBpmLabel.setText(bpmText, dontSendNotification);
            if (isMetMuted != metMuted) {
                metMuted = isMetMuted;
                metMuteButton.setToggleState(metMuted, dontSendNotification);
                metMuteButton.repaint();
                metLevel.setAlpha(1.0f);
                metReadout.setAlpha(1.0f);
            }
            if (isMetStream != metStreamOn) {
                metStreamOn = isMetStream;
                metStreamButton.repaint();
            }
            if (!metLevel.isMouseButtonDown() && std::abs((float)metLevel.getValue() - mv) > 0.004f)
                metLevel.setValue(mv, dontSendNotification);
            updateMetReadout();

            if (layoutChanged) {
                resized();
                repaint();
            }
        }

        void updateReadout()
        {
            const float v = processor.sharedReverbLevel.get();
            const auto text = String(roundToInt(v * 100.0f)) + "%";
            if (readout.getText() != text)
                readout.setText(text, dontSendNotification);
        }

        void updateMetReadout()
        {
            const float v = processor.getMetronomeGain();
            const auto text = String(roundToInt(v * 100.0f)) + "%";
            if (metReadout.getText() != text)
                metReadout.setText(text, dontSendNotification);
        }

        void refreshLocalizedText()
        {
            statusButton.setTitle(TRANS("Shared reverb"));
            statusButton.setTooltip(TRANS("Shared reverb"));
            level.setTitle(TRANS("Shared reverb wet level"));
            level.setTooltip(TRANS("Shared reverb wet level"));
            hearButton.setButtonText(TRANS("Hear"));
            hearButton.setTitle(TRANS("Hear"));
            hearButton.setTooltip(TRANS("Hear shared reverb"));
            metStatusButton.text = metRemoteOnly ? TRANS("Remote") : TRANS("Metronome");
            metStatusButton.setTitle(TRANS("Metronome"));
            metStatusButton.setButtonText(metStatusButton.text);
            metStatusButton.setTooltip(metRemoteOnly ? TRANS("Remote Metronome") : TRANS("Metronome"));
            metTapButton.setButtonText(TRANS("Tap"));
            metTapButton.setTitle(TRANS("Tap Tempo"));
            metTapButton.setTooltip(TRANS("Tap Tempo (T)"));
            metLevel.setTitle(TRANS("Metronome Gain"));
            metLevel.setTooltip(TRANS("Metronome Gain"));
            metMuteButton.setButtonText(TRANS("Mute"));
            metMuteButton.setTitle(TRANS("Mute"));
            metMuteButton.setTooltip(TRANS("Mute Metronome"));
            metStreamButton.setButtonText(TRANS("Stream"));
            metStreamButton.setTitle(TRANS("Stream"));
            metStreamButton.setTooltip(TRANS("Send Metronome to Stream"));
            selfAvatarButton.setTitle(TRANS("Change icon"));
            selfAvatarButton.setTooltip(TRANS("Change your icon"));
            lastHost = "\1";
            syncFromProcessor();
            resized();
        }

        void paint(Graphics& g) override
        {
            // one continuous rounded dock surface, radius 18, one shadow, one border
            auto b = getLocalBounds().toFloat().reduced(0.5f);
            roomstyle::drawSoftShadow(g, b, 18.0f, 8.0f, {0.0f, 5.0f}, Colour(0x66000000));
            g.setColour(Colour(0xf21c1827));
            g.fillRoundedRectangle(b, 18.0f);
            g.setColour(Colour(0x1effffff));
            g.drawRoundedRectangle(b, 18.0f, 1.0f);

            const int lowerY = getHeight() - lowerTierH;
            const int upperY = stripVisible ? (lowerY - upperTierH) : lowerY;
            if (metStripVisible) {
                g.setColour(Colour(0x16ffffff));
                g.fillRect(14, upperY - 1, getWidth() - 28, 1);
                if (metDividerX > 0) {
                    g.setColour(Colour(0x14ffffff));
                    g.fillRect(metDividerX, 9, 1, upperY - 18);
                }
            }
            if (stripVisible) {
                // crisp 1px hairline separating the two tiers
                g.setColour(Colour(0x16ffffff));
                g.fillRect(14, lowerY - 1, getWidth() - 28, 1);
                if (stripDividerX > 0) {
                    g.setColour(Colour(0x14ffffff));
                    g.fillRect(stripDividerX, upperY + 10, 1, upperTierH - 20);
                }
            }
            // subtle vertical dividers separating the lower-tier control zones
            g.setColour(Colour(0x14ffffff));
            for (const int x : { divider1X, divider2X })
                if (x > 0)
                    g.fillRect(x, lowerY + 14, 1, lowerTierH - 28);
        }

        void refreshSelfAvatar() { selfAvatarButton.refresh(); }

        void paintOverChildren(Graphics&) override {}

        void resized() override
        {
            const int lowerY = getHeight() - lowerTierH;
            const int upperY = stripVisible ? (lowerY - upperTierH) : lowerY;

            if (metStripVisible) {
                auto area = Rectangle<int>(0, 0, getWidth(), upperY).reduced(10, 0);
                const int textW =
                    GlyphArrangement::getStringWidthInt(roomFont(12.0f, Font::bold), metStatusButton.text);
                const int statusW = jlimit(64, jmin(104, area.getWidth() / 4), 24 + textW + 8);
                metStatusButton.setBounds(area.removeFromLeft(statusW).reduced(0, 4));
                area.removeFromLeft(4);
                metDividerX = area.getX();
                area.removeFromLeft(8);

                const bool compactRow = getWidth() < 430;
                metBeatDot.setBounds(area.removeFromLeft(12).withSizeKeepingCentre(12, 12));
                area.removeFromLeft(4);

                const int bpmW = compactRow ? 42 : 54;
                metBpmLabel.setBounds(area.removeFromLeft(bpmW));
                area.removeFromLeft(4);

                constexpr int tapW = 38;
                metTapButton.setBounds(area.removeFromLeft(tapW).withSizeKeepingCentre(tapW, 22));
                area.removeFromLeft(8);

                constexpr int streamW = 54;
                metStreamButton.setBounds(area.removeFromRight(streamW).withSizeKeepingCentre(streamW, 24));
                area.removeFromRight(5);

                constexpr int muteW = 28;
                metMuteButton.setBounds(area.removeFromRight(muteW).withSizeKeepingCentre(muteW, 24));
                area.removeFromRight(6);

                if (area.getWidth() >= 76) {
                    metReadout.setVisible(true);
                    metReadout.setBounds(area.removeFromRight(32));
                    area.removeFromRight(4);
                } else {
                    metReadout.setVisible(false);
                    metReadout.setBounds({});
                }

                metLevel.setBounds(area.withSizeKeepingCentre(jmax(28, area.getWidth()), jmin(26, upperY - 8))
                                       .withY((upperY - jmin(26, upperY - 8)) / 2));
            } else {
                metDividerX = 0;
            }

            if (stripVisible) {
                // ---- upper tier: shared-reverb strip -----------------------
                auto area = Rectangle<int>(0, upperY, getWidth(), upperTierH).reduced(10, 0);
                const int textW = GlyphArrangement::getStringWidthInt(roomFont(12.0f, Font::bold), statusButton.text);
                const int statusW = jlimit(84, jmin(140, area.getWidth() / 3), 26 + textW + 10);
                statusButton.setBounds(area.removeFromLeft(statusW).reduced(0, 4));
                area.removeFromLeft(4);
                stripDividerX = area.getX();
                area.removeFromLeft(10);

                constexpr int hearW = 54;
                hearButton.setBounds(area.removeFromRight(hearW).withSizeKeepingCentre(hearW, 24));
                area.removeFromRight(8);

                readout.setBounds(area.removeFromRight(36));
                area.removeFromRight(6);

                // slider always keeps a positive, usable width
                level.setBounds(area.withSizeKeepingCentre(jmax(40, area.getWidth()), jmin(26, upperTierH - 8))
                                   .withY(upperY + (upperTierH - jmin(26, upperTierH - 8)) / 2));
            } else {
                stripDividerX = 0;
            }

            // ---- lower tier: main controls --------------------------------
            auto bounds = Rectangle<int>(0, lowerY, getWidth(), lowerTierH).reduced(12, 0);

            // right zone first: [Tools pill] [gear icon] [leave icon]
            constexpr int iconBtnW = 40;
            const int toolsW = jlimit(
                78, 128,
                GlyphArrangement::getStringWidthInt(roomFont(12.0f, Font::bold), owner.toolsButton.getButtonText()) +
                    28);
            constexpr int gap = 8;
            const int desiredRightW = toolsW + iconBtnW * 2 + gap * 2;
            const int rightW = jmin(desiredRightW, bounds.getWidth());
            auto rightZone = bounds.removeFromRight(rightW);
            divider2X = 0;
            owner.leave.setBounds(rightZone.removeFromRight(jmin(iconBtnW, rightZone.getWidth())).reduced(0, 11));
            if (!rightZone.isEmpty())
                rightZone.removeFromRight(gap);
            owner.audioSettings.setBounds(rightZone.removeFromRight(jmin(iconBtnW, rightZone.getWidth())).reduced(0, 11));
            if (!rightZone.isEmpty())
                rightZone.removeFromRight(gap);
            owner.toolsButton.setBounds(rightZone.removeFromRight(jmin(toolsW, rightZone.getWidth())).reduced(0, 11));

            bounds.removeFromRight(12); // divider gap
            // Mixer button sits right before the right zone.
            const auto mixerLabel =
                owner.mixer.getButtonText().isNotEmpty() ? owner.mixer.getButtonText() : TRANS("Mixer");
            const int mixerBtnW =
                jlimit(78, 136, GlyphArrangement::getStringWidthInt(roomFont(12.0f, Font::bold), mixerLabel) + 42);
            owner.mixer.setBounds(bounds.removeFromRight(jmin(mixerBtnW, bounds.getWidth())).reduced(0, 9));
            bounds.removeFromRight(8);
            divider1X = bounds.getRight() + 1;

            // left zone fills the remainder: [avatar] [meter] | [Mute/Mic icon]
            auto leftZone = bounds;
            // own local avatar entry: the user's presence in the room
            selfAvatarButton.setBounds(leftZone.removeFromLeft(32).withSizeKeepingCentre(32, 32));
            owner.selfAvatarBounds = selfAvatarButton.getBounds().toFloat();
            leftZone.removeFromLeft(8);
            owner.mute.setBounds(leftZone.removeFromRight(jmin(44, leftZone.getWidth() / 2)).reduced(0, 11));
            leftZone.removeFromRight(8);
            // input level strip sits vertically centred next to the avatar;
            // the device-buffer detail moved into the meter's tooltip
            // meterHost/inputLabelHost are attached after construction
            // (attachControls), so resized() can run with them still null.
            if (meterHost != nullptr)
                meterHost->setBounds(leftZone.reduced(2, 0).withSizeKeepingCentre(jmax(24, leftZone.getWidth() - 4), 5));
            if (inputLabelHost != nullptr)
                inputLabelHost->setBounds({});
        }

        // Components owned by the room surface but hosted inside this dock.
        void attachControls(SendLevelMeter& meterComp, Label& inputLabelComp)
        {
            meterHost = &meterComp;
            inputLabelHost = &inputLabelComp;
            resized();
        }

    private:
        class StatusButton : public Button
        {
        public:
            StatusButton() : Button("reverbStatus") { setMouseCursor(MouseCursor::PointingHandCursor); }
            String text;
            bool hosting = false;
            bool active = false;
            Colour customDot;

            void paintButton(Graphics& g, bool hovered, bool pressed) override
            {
                auto b = getLocalBounds().toFloat();
                if (shouldDrawFocusRing(*this)) {
                    g.setColour(focusRing);
                    g.drawRoundedRectangle(b.reduced(1.0f), jmax(2.0f, b.getHeight() * 0.5f - 1.0f), 2.0f);
                }
                if (hovered || pressed) {
                    g.setColour(Colour(pressed ? 0x1effffff : 0x12ffffff));
                    g.fillRoundedRectangle(b, b.getHeight() * 0.5f);
                }
                const Colour dot = !customDot.isTransparent() ? customDot : (hosting ? greenSpeak : active ? violetAccent : textMuted);
                const float cy = b.getCentreY();
                g.setColour(active ? textPrimary : textSecondary);
                g.setFont(roomFont(12.0f, Font::bold));
                // centre the combined [dot (7px) + gap (6px) + text] group both
                // horizontally and vertically inside the pill
                constexpr float dotSize = 7.0f;
                constexpr float gap = 6.0f;
                const float textW = GlyphArrangement::getStringWidth(g.getCurrentFont(), text);
                const float availW = jmax(0.0f, b.getWidth() - dotSize - gap - 14.0f);
                const float groupW = jmin(textW, availW) + dotSize + gap;
                const float groupX = b.getCentreX() - groupW * 0.5f;
                g.setColour(dot);
                g.fillEllipse(groupX, cy - dotSize * 0.5f, dotSize, dotSize);
                g.setColour(active ? textPrimary : textSecondary);
                Rectangle<int> textArea((int)(groupX + dotSize + gap), 0,
                                        (int)jmin(textW, availW) + 2, (int)b.getHeight());
                g.drawFittedText(text, textArea, Justification::centredLeft, 1);
            }
        };

        class HearPill : public TextButton
        {
        public:
            std::function<bool()> isOn;
            Colour activeColour { greenSpeak };
            bool iconMode = false;
            void paintButton(Graphics& g, bool hovered, bool pressed) override
            {
                ignoreUnused(pressed);
                const bool on = isOn && isOn();
                setToggleState(on, dontSendNotification);
                auto b = getLocalBounds().toFloat().reduced(0.5f);
                if (shouldDrawFocusRing(*this)) {
                    g.setColour(focusRing);
                    g.drawRoundedRectangle(b.reduced(1.0f), jmax(2.0f, b.getHeight() * 0.5f - 1.0f), 2.0f);
                }
                g.setColour(on ? activeColour.withAlpha(hovered ? 0.36f : 0.24f)
                               : surfaceHigh.withAlpha(hovered ? 1.0f : 0.78f));
                g.fillRoundedRectangle(b, b.getHeight() * 0.5f);
                g.setColour(on ? activeColour : Colour(0x24ffffff));
                g.drawRoundedRectangle(b, b.getHeight() * 0.5f, 1.0f);
                if (iconMode) {
                    const Colour iconCol = on ? redMutedText
                                              : textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f);
                    RoomButton::drawIcon(g, on ? RoomButton::Icon::speakerMuted : RoomButton::Icon::speaker,
                                         b.withSizeKeepingCentre(13.0f, 13.0f), iconCol);
                    return;
                }
                g.setColour(on ? textPrimary : textSecondary);
                g.setFont(roomFont(11.0f, Font::bold));
                g.drawFittedText(getButtonText(), b.toNearestInt(), Justification::centred, 1);
            }
        };

        class MetBeatDot final : public Component
        {
        public:
            void updateState(const SonoAudio::MetronomeBeatState& next)
            {
                const float nextIntensity =
                    next.active ? std::pow(jlimit(0.0f, 1.0f, next.beatRemainRatio), 2.4f) : 0.0f;
                const bool changed = (state.active != next.active) || (state.beatIndex != next.beatIndex) ||
                                     (state.beatsPerBar != next.beatsPerBar) ||
                                     (std::abs(intensity - nextIntensity) > 0.03f);
                state = next;
                intensity = nextIntensity;
                if (changed)
                    repaint();
            }

            void paint(Graphics& g) override
            {
                auto b = getLocalBounds().toFloat();
                const float cx = b.getCentreX();
                const float cy = b.getCentreY();
                const float r = 3.6f;
                if (!state.active) {
                    g.setColour(Colour(0x28ffffff));
                    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
                    return;
                }
                const bool isAccent = (state.beatIndex == 0 && state.beatsPerBar > 1);
                const Colour lit = isAccent ? Colour(0xffffb347) : Colour(0xff4fc3ff);
                if (intensity > 0.12f) {
                    const float glowR = r + 2.4f * intensity;
                    g.setColour(lit.withAlpha(0.32f * intensity));
                    g.fillEllipse(cx - glowR, cy - glowR, glowR * 2.0f, glowR * 2.0f);
                }
                g.setColour(Colour(0xff2c2638).interpolatedWith(lit, 0.30f + 0.70f * intensity));
                g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
            }

        private:
            SonoAudio::MetronomeBeatState state{};
            float intensity = 0.0f;
        };

        RoomSurface& owner;
        SonobusAudioProcessor& processor;
        AvatarEntryButton selfAvatarButton;
        StatusButton statusButton;
        Slider level;
        Label readout;
        HearPill hearButton;
        StatusButton metStatusButton;
        MetBeatDot metBeatDot;
        Label metBpmLabel;
        HearPill metTapButton;
        Slider metLevel;
        Label metReadout;
        HearPill metMuteButton;
        HearPill metStreamButton;
        SendLevelMeter* meterHost = nullptr;
        Label* inputLabelHost = nullptr;
        String lastHost { "\1" };
        bool hosting = false, active = false, hearOn = true;
        bool metMuted = false, metStreamOn = false, metRemoteOnly = false;
        bool stripVisible = true;
        bool metStripVisible = false;
        int metDividerX = 0;
        int stripDividerX = 0;
        int divider1X = 0, divider2X = 0;
    };

    class ToolsPopover final : public Component, private Timer
    {
    public:
        explicit ToolsPopover(RoomSurface& ownerIn) : owner(&ownerIn)
        {
            setOpaque(true);
            setSize(240, 8 + rowHeight * 4 + 8);
            Component::SafePointer<RoomSurface> safeOwner = &ownerIn;

            auto setupRow = [this](ToolRow& row, const String& label, bool showDot) {
                row.setText(label);
                row.showDot = showDot;
                row.setWantsKeyboardFocus(true);
                row.setMouseClickGrabsKeyboardFocus(false);
                addAndMakeVisible(row);
            };
            setupRow(metronomeRow, TRANS("Metronome"), true);
            setupRow(backingRow, TRANS("Backing"), true);
            setupRow(settingsRow, TRANS("Settings"), false);
            setupRow(leaveRow, TRANS("Leave"), false);

            metronomeRow.onClick = [safeOwner] {
                if (safeOwner)
                    safeOwner->toggleMetronomeFromStage();
            };
            backingRow.onClick = [safeOwner] {
                if (safeOwner)
                    safeOwner->openBackingDrawerOrRevealStrip();
            };
            settingsRow.onClick = [safeOwner] {
                if (safeOwner)
                    safeOwner->openAudioSettingsFromStage();
            };
            leaveRow.onClick = [safeOwner] {
                if (safeOwner)
                    safeOwner->leaveRoomFromStage();
            };

            updateStates();
            startTimerHz(10);
        }

        ~ToolsPopover() override { stopTimer(); }

        void refreshLocalizedText()
        {
            metronomeRow.setText(TRANS("Metronome"));
            backingRow.setText(TRANS("Backing"));
            settingsRow.setText(TRANS("Settings"));
            leaveRow.setText(TRANS("Leave"));
            repaint();
        }

        void paint(Graphics& g) override { g.fillAll(Colour(0xf21c1827)); }

        void resized() override
        {
            auto area = getLocalBounds().reduced(8, 8);
            metronomeRow.setBounds(area.removeFromTop(rowHeight));
            backingRow.setBounds(area.removeFromTop(rowHeight));
            settingsRow.setBounds(area.removeFromTop(rowHeight));
            leaveRow.setBounds(area.removeFromTop(rowHeight));
        }

    private:
        static constexpr int rowHeight = 40;

        class ToolRow final : public Button
        {
        public:
            ToolRow() : Button("toolRow") { setMouseCursor(MouseCursor::PointingHandCursor); }

            void setText(const String& newText)
            {
                text = newText;
                setTitle(text);
                setTooltip(text);
                repaint();
            }

            void setActiveState(bool newActive)
            {
                if (active != newActive) {
                    active = newActive;
                    repaint();
                }
            }

            void paintButton(Graphics& g, bool hovered, bool pressed) override
            {
                auto b = getLocalBounds().toFloat();
                if (shouldDrawFocusRing(*this)) {
                    g.setColour(focusRing);
                    g.drawRoundedRectangle(b.reduced(1.0f), 8.0f, 1.6f);
                }
                if (hovered || pressed) {
                    g.setColour(Colour(pressed ? 0x22ffffff : 0x14ffffff));
                    g.fillRoundedRectangle(b.reduced(1.0f), 8.0f);
                }
                auto r = getLocalBounds().reduced(12, 0);
                if (showDot) {
                    auto dotSlot = r.removeFromLeft(18);
                    const float dotSize = active ? 8.0f : 7.0f;
                    const float cx = (float)dotSlot.getX() + dotSize * 0.5f + 2.0f;
                    const float cy = (float)dotSlot.getCentreY();
                    g.setColour(active ? activeColour : Colour(0x33ffffff));
                    if (active)
                        g.fillEllipse(cx - dotSize * 0.5f, cy - dotSize * 0.5f, dotSize, dotSize);
                    else
                        g.drawEllipse(cx - dotSize * 0.5f, cy - dotSize * 0.5f, dotSize, dotSize, 1.2f);
                } else {
                    r.removeFromLeft(18);
                }
                g.setColour(active || hovered ? textPrimary : textSecondary);
                g.setFont(roomFont(12.5f, Font::bold));
                g.drawFittedText(text, r, Justification::centredLeft, 1);
            }

            String text;
            Colour activeColour{Colour(0xffe08b3e)};
            bool showDot = false;
            bool active = false;
        };

        void updateStates()
        {
            if (!owner) {
                stopTimer();
                return;
            }
            metronomeRow.setActiveState(owner->isMetronomeActiveFromStage());
            backingRow.activeColour = Colour(0xff34b3c8);
            backingRow.setActiveState(owner->isBackingActiveFromStage());
        }

        void timerCallback() override { updateStates(); }

        Component::SafePointer<RoomSurface> owner;
        ToolRow metronomeRow;
        ToolRow backingRow;
        ToolRow settingsRow;
        ToolRow leaveRow;
    };

    class ModulesPopover final : public Component, private Timer
    {
    public:
        explicit ModulesPopover(RoomSurface& ownerIn) : owner(&ownerIn)
        {
            setOpaque(true);
            setSize(300, padTop + titleH + 4 + subtitleH + 8 + rowH * 4 + padBottom);
            rows[0].module = roommixer::View::MixerModule::metronome;
            rows[0].dotColour = Colour(0xffe08b3e);
            rows[1].module = roommixer::View::MixerModule::backing;
            rows[1].dotColour = Colour(0xff34b3c8);
            rows[2].module = roommixer::View::MixerModule::sharedReverb;
            rows[2].dotColour = Colour(0xff39b5b0);
            rows[3].module = roommixer::View::MixerModule::aux2;
            rows[3].dotColour = Colour(0xff9b6bff);

            Component::SafePointer<RoomSurface> safeOwner = &ownerIn;
            for (auto& row : rows) {
                row.setWantsKeyboardFocus(true);
                row.setMouseClickGrabsKeyboardFocus(false);
                const auto module = row.module;
                row.onClick = [safeOwner, module] {
                    if (safeOwner)
                        safeOwner->setMixerModuleVisibleLocal(module, !safeOwner->isMixerModuleVisibleLocal(module));
                };
                addAndMakeVisible(row);
            }
            refreshLocalizedText();
            startTimerHz(10);
        }

        ~ModulesPopover() override { stopTimer(); }

        void refreshLocalizedText()
        {
            refreshRows();
            repaint();
        }

        void paint(Graphics& g) override
        {
            g.fillAll(Colour(0xf21c1827));
            g.setColour(textPrimary);
            g.setFont(roomFont(14.0f, Font::bold));
            g.drawFittedText(TRANS("Mixer modules"), titleRect, Justification::centredLeft, 1);
            g.setColour(textSecondary);
            g.setFont(roomFont(11.0f));
            g.drawFittedText(TRANS("Changes what's shown only — playback and routing stay as they are"), subtitleRect,
                             Justification::topLeft, 2);
            g.setColour(Colour(0x14ffffff));
            for (int i = 1; i < 4; ++i)
                g.fillRect(10, rows[i].getY(), getWidth() - 20, 1);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(10, 0);
            int y = padTop;
            titleRect = {area.getX(), y, area.getWidth(), titleH};
            y += titleH + 4;
            subtitleRect = {area.getX(), y, area.getWidth(), subtitleH};
            y += subtitleH + 8;
            for (auto& row : rows) {
                row.setBounds(area.getX(), y, area.getWidth(), rowH);
                y += rowH;
            }
        }

    private:
        static constexpr int padTop = 10;
        static constexpr int padBottom = 10;
        static constexpr int titleH = 20;
        static constexpr int subtitleH = 34;
        static constexpr int rowH = 44;

        class ModuleRow final : public Button
        {
        public:
            ModuleRow() : Button("moduleRow") { setMouseCursor(MouseCursor::PointingHandCursor); }

            roommixer::View::MixerModule module = roommixer::View::MixerModule::metronome;
            Colour dotColour{Colour(0xffe08b3e)};

            void setState(bool visibleIn, bool activeIn, const String& nameIn, const String& inUseIn)
            {
                if (visible == visibleIn && active == activeIn && name == nameIn && inUseText == inUseIn)
                    return;
                visible = visibleIn;
                active = activeIn;
                name = nameIn;
                inUseText = inUseIn;
                setTitle(name);
                setTooltip(name);
                repaint();
            }

            void paintButton(Graphics& g, bool hovered, bool pressed) override
            {
                auto b = getLocalBounds().toFloat();
                if (shouldDrawFocusRing(*this)) {
                    g.setColour(focusRing);
                    g.drawRoundedRectangle(b.reduced(1.0f), 8.0f, 1.6f);
                }
                if (hovered || pressed) {
                    g.setColour(Colour(pressed ? 0x22ffffff : 0x14ffffff));
                    g.fillRoundedRectangle(b.reduced(1.0f), 8.0f);
                }
                auto r = getLocalBounds().reduced(10, 0);

                auto toggleArea = r.removeFromRight(42);
                auto track = toggleArea.withSizeKeepingCentre(36, 20).toFloat();
                g.setColour(visible ? dotColour.withAlpha(0.92f) : Colour(0x33ffffff));
                g.fillRoundedRectangle(track, 10.0f);
                g.setColour(visible ? dotColour : Colour(0x44ffffff));
                g.drawRoundedRectangle(track, 10.0f, 1.0f);
                const float knobX = visible ? track.getRight() - 18.0f : track.getX() + 2.0f;
                g.setColour(visible ? Colours::white : Colour(0xffb6adc8));
                g.fillEllipse(knobX, track.getCentreY() - 8.0f, 16.0f, 16.0f);

                auto dotSlot = r.removeFromLeft(18);
                const float cx = (float)dotSlot.getCentreX();
                const float cy = (float)dotSlot.getCentreY();
                g.setColour(dotColour.withAlpha(visible ? 1.0f : 0.62f));
                g.fillEllipse(cx - 4.0f, cy - 4.0f, 8.0f, 8.0f);

                auto badge = active ? r.removeFromRight(56) : Rectangle<int>();
                const auto nameFont = roomFont(12.5f, Font::bold);
                g.setFont(nameFont);
                g.setColour(visible ? textPrimary : textSecondary);
                g.drawFittedText(name, r, Justification::centredLeft, 1);

                if (active && !badge.isEmpty()) {
                    const auto badgeFont = roomFont(9.5f, Font::bold);
                    const int badgeW = GlyphArrangement::getStringWidthInt(badgeFont, inUseText) + 14;
                    auto badgeRect = badge.withSizeKeepingCentre(jmin(badgeW, badge.getWidth()), 18);
                    g.setColour(dotColour.withAlpha(0.22f));
                    g.fillRoundedRectangle(badgeRect.toFloat(), 9.0f);
                    g.setColour(dotColour.withAlpha(0.65f));
                    g.drawRoundedRectangle(badgeRect.toFloat(), 9.0f, 1.0f);
                    g.setColour(dotColour.interpolatedWith(Colours::white, 0.35f));
                    g.setFont(badgeFont);
                    g.drawFittedText(inUseText, badgeRect, Justification::centred, 1);
                }
            }

            bool visible = false;
            bool active = false;
            String name;
            String inUseText;
        };

        String moduleLabel(roommixer::View::MixerModule module) const
        {
            switch (module) {
            case roommixer::View::MixerModule::metronome:
                return TRANS("Metronome");
            case roommixer::View::MixerModule::backing:
                return TRANS("Backing");
            case roommixer::View::MixerModule::sharedReverb:
                return TRANS("Shared reverb");
            case roommixer::View::MixerModule::aux2:
                return TRANS("AUX 2");
            }
            return {};
        }

        void refreshRows()
        {
            if (!owner)
                return;
            const auto inUse = TRANS("In use");
            for (auto& row : rows)
                row.setState(owner->isMixerModuleVisibleLocal(row.module), owner->isMixerModuleActiveLocal(row.module),
                             moduleLabel(row.module), inUse);
        }

        void timerCallback() override
        {
            if (!owner) {
                stopTimer();
                return;
            }
            refreshRows();
        }

        Component::SafePointer<RoomSurface> owner;
        ModuleRow rows[4];
        Rectangle<int> titleRect;
        Rectangle<int> subtitleRect;
    };

    class ModulesCoachMark final : public Component
    {
    public:
        explicit ModulesCoachMark(RoomSurface&)
        {
            setOpaque(true);
            setSize(296, 122);
            gotIt.setButtonText(TRANS("Got it"));
            gotIt.setTitle(TRANS("Got it"));
            gotIt.setTooltip(TRANS("Got it"));
            gotIt.setWantsKeyboardFocus(true);
            gotIt.setMouseClickGrabsKeyboardFocus(false);
            gotIt.onClick = [this] {
                if (auto* box = findParentComponentOfClass<CallOutBox>())
                    box->dismiss();
            };
            addAndMakeVisible(gotIt);
        }

        void refreshLocalizedText()
        {
            gotIt.setButtonText(TRANS("Got it"));
            gotIt.setTitle(TRANS("Got it"));
            gotIt.setTooltip(TRANS("Got it"));
            repaint();
        }

        void paint(Graphics& g) override
        {
            g.fillAll(Colour(0xf21c1827));
            auto area = getLocalBounds().reduced(14, 10);
            area.removeFromBottom(34);
            g.setColour(textPrimary);
            g.setFont(roomFont(12.0f));
            g.drawFittedText(TRANS("Use Modules to choose what shows here. Hiding a strip never stops playback."), area,
                             Justification::topLeft, 4);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(14, 10);
            gotIt.setBounds(area.removeFromBottom(28).removeFromRight(88));
        }

    private:
        RoomButton gotIt{RoomButton::Style::primary};
    };

    // Re-applies every static localized string on the surface. Dynamic,
    // state-dependent strings (room title, mute label, copy buttons,
    // reconnect label) are refreshed by the editor's updateSimpleRoom().
    void refreshLocalizedText()
    {
        intro.setText(TRANS("MUSIC TOGETHER, LIVE"), dontSendNotification);
        subtitle.setText(TRANS("Enter a room code or invite link to join."), dontSendNotification);
        nameLabel.setText(TRANS("Your name"), dontSendNotification);
        serverLabel.setText(TRANS("Server address"), dontSendNotification);
        codeLabel.setText(TRANS("Room code or invite link"), dontSendNotification);
        joinHintLabel.setText(TRANS("Invite links include the server address — no need to fill it in."),
                              dontSendNotification);
        recentsHeaderLabel.setText(TRANS("Recent rooms"), dontSendNotification);
        recentsViewAllButton.setButtonText(TRANS("View all"));
        recentsViewAllButton.setTitle(TRANS("View all recent rooms"));
        recentsViewAllButton.setTooltip(TRANS("Open recent rooms list"));
        changeNameButton.setButtonText(TRANS("Change"));
        changeNameButton.setTitle(TRANS("Change your name"));
        homeContent.avatarEntryButton.setTitle(TRANS("Change icon"));
        homeContent.avatarEntryButton.setTooltip(TRANS("Change your icon"));
        homeContent.avatarCoachMark.refreshLocalizedText();
        ownPeerTile.avatarButton.setTitle(TRANS("Change icon"));
        ownPeerTile.avatarButton.setTooltip(TRANS("Change your icon"));
        ownPeerTile.avatarButton.refresh();
        if (avatarPopover)
            avatarPopover->refresh();
        clearAllRecentsButton.setButtonText(TRANS("Clear all"));
        clearAllRecentsButton.setTitle(TRANS("Clear all recent rooms"));
        clearAllConfirmLabel.setText(TRANS("Clear all rooms?"), dontSendNotification);
        clearAllConfirmButton.setButtonText(TRANS("Clear"));
        clearAllConfirmButton.setTitle(TRANS("Clear all recent rooms"));
        clearAllConfirmCancelButton.setButtonText(TRANS("Cancel"));
        clearAllConfirmCancelButton.setTitle(TRANS("Cancel clearing recent rooms"));
        recentsAutoPruneNote.setText(TRANS("Rooms unused for 7 days are removed automatically."), dontSendNotification);
        createRoomToggle.setButtonText(createRoomExpanded ? TRANS("- Create a room") : TRANS("+ Create a room"));
        createRoomToggle.setTitle(TRANS("Toggle create room"));
        useCustomServerToggle.setButtonText(TRANS("Use another server"));
        useCustomServerToggle.setTitle(useCustomServerToggle.getButtonText());
        serverHelpButton.setButtonText(TRANS("Server setup help"));
        serverHelpButton.setTitle(TRANS("Server setup help"));
        serverHelpButton.setTooltip(TRANS("Learn how SonoRoom servers work and how to enable the local server"));
        roomNameLabel.setText(TRANS("Room name (optional)"), dontSendNotification);
        waiting.setText(TRANS("Waiting for someone to join. Send them your link."), dontSendNotification);
        inputLabel.setText(TRANS("Your input"), dontSendNotification);

        name.setTitle(TRANS("Your name"));
        name.setTextToShowWhenEmpty(TRANS("Enter your name"), textMuted);
        server.setTitle(TRANS("Server address"));
        server.setTextToShowWhenEmpty(TRANS("host[:port]"), textMuted);
        code.setTitle(TRANS("Room code or invite link"));
        code.setTextToShowWhenEmpty(TRANS("room:CODE@host[:port]"), textMuted);
        roomNameInput.setTitle(TRANS("Room name"));
        roomNameInput.setTextToShowWhenEmpty(TRANS("Optional room name"), textMuted);
        roomTitleButton.setTitle(TRANS("Rename room"));
        roomTitleButton.setTooltip(TRANS("Click to rename room"));

        audioSettings.setButtonText(TRANS("Audio settings"));
        audioSettings.setTitle(TRANS("Audio settings"));
        audioSettings.setTooltip(TRANS("Audio settings"));
        micTest.setButtonText(TRANS("Mic test"));
        join.setButtonText(TRANS("Join"));
        create.setButtonText(TRANS("Create room"));
        lobby.setButtonText(TRANS("Lobby"));
        copy.setButtonText(TRANS("Copy invite link"));
        copy.setTitle(TRANS("Copy invite link"));
        copy.setTooltip(TRANS("Copy invite link"));
        copyCode.setButtonText(TRANS("Copy code"));
        copyCode.setTitle(TRANS("Copy code"));
        copyCode.setTooltip(TRANS("Copy code"));
        leave.setButtonText(TRANS("Leave"));
        leave.setTitle(TRANS("Leave"));
        leave.setTooltip(TRANS("Leave"));
        mute.setButtonText(TRANS("Mute"));
        mute.setTitle(TRANS("Mute"));
        mute.setTooltip(TRANS("Mute"));
        rebuildRoom.setButtonText(TRANS("Rebuild room"));
        rebuildRoom.setTitle(TRANS("Rebuild room"));
        rebuildRoom.setTooltip(TRANS("Rebuild room connection in place"));
        syncRoomLockButton(true);
        syncMetTopBarButton(true);
        pipButton.setTitle(TRANS("Picture-in-Picture"));
        pipButton.setTooltip(TRANS("Picture-in-Picture"));
        recIndicatorButton.setTitle(TRANS("Recording active — click to stop"));
        recIndicatorButton.setTooltip(TRANS("Recording active — click to stop"));
        sessionModeToggle.refreshLocalizedText();
        for (auto* tile : participantTiles)
            if (tile)
                tile->refreshLocalizedText();
        mixer.setButtonText(TRANS("Mixer"));
        mixer.setTooltip(TRANS("Mixer"));
        chatButton.setTitle(TRANS("Chat"));
        chatButton.setTooltip(TRANS("Chat"));
        chatBubble.refreshLocalizedText();
        pipOverlay.refreshLocalizedText();
        meter.setTooltip(TRANS("Your input"));
        mixerHeader.refreshLocalizedText();
        controls.refreshLocalizedText();
        miniPlayer.refreshLocalizedText();
        toolsButton.setButtonText(TRANS("Tools") + " " + String::fromUTF8("\xE2\x96\xBE"));
        toolsButton.setTitle(TRANS("Tools"));
        toolsButton.setTooltip(TRANS("Tools"));
        if (auto* popup = toolsPopover.getComponent())
            popup->refreshLocalizedText();
        if (auto* popup = modulesPopover.getComponent())
            popup->refreshLocalizedText();
        if (auto* mark = modulesCoachMark.getComponent())
            mark->refreshLocalizedText();
        if (embeddedMixer)
            embeddedMixer->refreshLocalizedText();

        language.setTitle(TRANS("Language"));
        language.setTooltip(TRANS("Language"));

        uiScale.setTitle(TRANS("UI Scale"));
        uiScale.setTooltip(TRANS("UI Scale"));
        refreshLanguageSelector(processor.getLanguageOverrideCode());

        homeContent.separatorLabel.clear();
        refreshRecentRooms();
        setServerInlineNotice(serverNoticeKind, false);
        refreshBuiltInServerState();
        refreshIdentityState();

        // refresh the open drawer title and any localizable hosted content
        drawer.refreshLocalizedChrome();
        switch (drawerKind) {
            case DrawerKind::micTest:       drawer.setDrawerTitle(TRANS("Mic Test")); break;
            case DrawerKind::audioSettings: drawer.setDrawerTitle(TRANS("Audio Settings")); break;
            case DrawerKind::sharedReverb:  drawer.setDrawerTitle(TRANS("Shared reverb")); break;
            case DrawerKind::backingTrack:
                drawer.setDrawerTitle(TRANS("Backing Playlist"));
                break;
            case DrawerKind::serverHelp:
                drawer.setDrawerTitle(TRANS("Server setup help"));
                break;
            case DrawerKind::lobby:
                drawer.setDrawerTitle(TRANS("Lobby"));
                break;
            case DrawerKind::peerInserts: {
                if (auto* insertsView = dynamic_cast<roompeerreceive::View*>(drawer.contentComponent())) {
                    if (insertsView->matches(processor.getMasterInsert()))
                        drawerPeerName = TRANS("Master");
                    else if (insertsView->matches(processor.getSelfStreamInsert()))
                        drawerPeerName = TRANS("You (Stream)");
                }
                drawer.setDrawerTitle(TRANS("Inserts") + " " + String::fromUTF8("\xC2\xB7") + " " + drawerPeerName);
                break;
            }
            default: break;
        }
        if (auto* reverbView = dynamic_cast<SharedReverbView*>(drawer.contentComponent()))
            reverbView->refreshLocalizedText();
        else if (auto* micTestView = dynamic_cast<RoomMicTest*>(drawer.contentComponent()))
            micTestView->refreshLocalizedText();
        else if (auto* insertsView = dynamic_cast<roompeerreceive::View*>(drawer.contentComponent()))
            insertsView->refreshLocalizedText();
        else if (auto* helpView = dynamic_cast<ServerHelpView*>(drawer.contentComponent()))
            helpView->refreshLocalizedText();
        else if (auto* lobbyView = dynamic_cast<RoomLobbyView*>(drawer.contentComponent()))
            lobbyView->refreshLocalizedText();
        else if (auto* backingView = dynamic_cast<BackingPlaylistView*>(drawer.contentComponent()))
            backingView->refreshLocalizedText();

        statusBanner.refreshLocalizedText();
        if (statusBanner.hasActiveStatus() && getWidth() > 0)
            layoutStatusBanner();
        if (!inRoom)
            layoutHomeContent();
        if (recIndicatorButton.isVisible() && getWidth() > 0)
            resized();
        repaint();
    }

    // ---- child components -------------------------------------------------
    SonobusAudioProcessor& processor;
    std::function<AudioDeviceManager*()> getAudioDeviceManagerFn;
    RoomLookAndFeel look;
    SideDrawer drawer;
    DrawerKind drawerKind = DrawerKind::none;
    String drawerPeerName;
    static constexpr int maxHomeRecents = 3;

    class AvatarPopover final : public Component
    {
    public:
        explicit AvatarPopover(Component::SafePointer<RoomSurface> ownerIn) : owner(ownerIn)
        {
            setOpaque(true);

            titleLabel.setFont(roomFont(20.0f, Font::bold));
            titleLabel.setColour(Label::textColourId, textPrimary);
            titleLabel.setJustificationType(Justification::centred);
            titleLabel.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(titleLabel);

            chooseButton.onClick = [safeOwner = owner] {
                if (safeOwner)
                    safeOwner->chooseAvatarImage();
            };
            addAndMakeVisible(chooseButton);

            removeButton.onClick = [safeOwner = owner] {
                if (safeOwner)
                    safeOwner->removeAvatarImage();
            };
            addAndMakeVisible(removeButton);

            errorLabel.setFont(roomFont(12.0f, Font::bold));
            errorLabel.setColour(Label::textColourId, redMutedText);
            errorLabel.setJustificationType(Justification::centred);
            errorLabel.setMinimumHorizontalScale(0.85f);
            errorLabel.setInterceptsMouseClicks(false, false);
            errorLabel.setVisible(false);
            addAndMakeVisible(errorLabel);

            noteLabel.setFont(roomFont(11.5f));
            noteLabel.setColour(Label::textColourId, textMuted);
            noteLabel.setJustificationType(Justification::centred);
            noteLabel.setMinimumHorizontalScale(0.80f);
            noteLabel.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(noteLabel);

            refresh();
        }

        void refresh()
        {
            titleLabel.setText(TRANS("Icon"), dontSendNotification);
            const auto chooseText = TRANS("Choose image…");
            chooseButton.setButtonText(chooseText);
            chooseButton.setTitle(chooseText);
            chooseButton.setTooltip(chooseText);
            const auto removeText = TRANS("Remove icon");
            removeButton.setButtonText(removeText);
            removeButton.setTitle(removeText);
            removeButton.setTooltip(removeText);
            noteLabel.setText(TRANS("Stored on this device only — nothing is sent."), dontSendNotification);
            removeButton.setVisible(owner && owner->hasCustomAvatar());
            setSize(320, 378);
            resized();
            repaint();
        }

        void setError(const String& message)
        {
            errorLabel.setText(message, dontSendNotification);
            errorLabel.setVisible(message.isNotEmpty());
            resized();
            repaint();
        }

        void clearError() { setError({}); }

        void resized() override
        {
            auto r = getLocalBounds().reduced(20, 18);
            titleLabel.setBounds(r.removeFromTop(26));
            r.removeFromTop(10);

            constexpr int previewSide = 128;
            previewBounds = Rectangle<float>((float)(getWidth() - previewSide) * 0.5f, (float)r.getY(),
                                             (float)previewSide, (float)previewSide);
            r.removeFromTop(previewSide + 14);

            chooseButton.setBounds(r.removeFromTop(38));
            r.removeFromTop(8);

            errorLabel.setBounds(r.removeFromTop(errorLabel.isVisible() ? 32 : 0));
            if (errorLabel.isVisible())
                r.removeFromTop(6);

            if (removeButton.isVisible()) {
                removeButton.setBounds(r.removeFromTop(34));
                r.removeFromTop(10);
            } else {
                r.removeFromTop(44);
            }
            noteLabel.setBounds(r.removeFromTop(36));
        }

        void paint(Graphics& g) override
        {
            g.fillAll(surface);
            const Image* photo = owner ? owner->getAvatarImagePtr() : nullptr;
            const String displayName = owner ? owner->currentSelfDisplayName() : String();
            paintCircularAvatar(g, previewBounds, photo, displayName, false, false, false, false, false);
        }

    private:
        Component::SafePointer<RoomSurface> owner;
        Label titleLabel, errorLabel, noteLabel;
        RoomButton chooseButton{RoomButton::Style::primary};
        RoomButton removeButton{RoomButton::Style::ghost};
        Rectangle<float> previewBounds;
    };

    class HomeContent final : public Component
    {
    public:
        void paint(Graphics& g) override
        {
            if (separatorW > 0 && separatorY > 0) {
                const float edgeL = (float)separatorX;
                const float edgeR = (float)(separatorX + separatorW);
                const float lineY = (float)separatorY - 0.5f;
                const float gapL = separatorGapBounds.isEmpty() ? edgeR : (float)separatorGapBounds.getX();
                const float gapR = separatorGapBounds.isEmpty() ? edgeR : (float)separatorGapBounds.getRight();
                g.setColour(Colour(0x14ffffff));
                if (gapL > edgeL)
                    g.fillRect(edgeL, lineY, gapL - edgeL, 1.0f);
                if (edgeR > gapR)
                    g.fillRect(gapR, lineY, edgeR - gapR, 1.0f);
            }

            if (!identityChipBounds.isEmpty()) {
                const auto b = identityChipBounds.toFloat();
                g.setColour(Colour(0xff24283a));
                g.fillRoundedRectangle(b, 10.0f);
                g.setColour(edge);
                g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.0f);
            }

            if (!serverSummaryBounds.isEmpty()) {
                const auto b = serverSummaryBounds.toFloat();
                g.setColour(surface);
                g.fillRoundedRectangle(b, 10.0f);
                g.setColour(edge);
                g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.0f);
            }

            if (!serverNoticeBounds.isEmpty()) {
                auto b = serverNoticeBounds.toFloat();
                g.setColour(redDestruct.withAlpha(0.14f));
                g.fillRoundedRectangle(b, 8.0f);
                g.setColour(redDestruct.withAlpha(0.55f));
                g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.0f);
            }

            if (!localServerCardBounds.isEmpty()) {
                auto b = localServerCardBounds.toFloat();
                g.setColour(surface);
                g.fillRoundedRectangle(b, 10.0f);
                g.setColour(localServerRunning ? greenSpeak.withAlpha(0.45f) : edge);
                g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.0f);
                g.setColour(localServerRunning ? greenSpeak : textMuted);
                g.fillEllipse(localServerDotPos.x - 3.5f, localServerDotPos.y - 3.5f, 7.0f, 7.0f);
            }
        }

        int separatorX = 0;
        int separatorW = 0;
        int separatorY = 0;
        String separatorLabel;
        Rectangle<int> separatorGapBounds;
        Rectangle<int> identityChipBounds;
        Rectangle<int> serverSummaryBounds;
        Rectangle<int> serverNoticeBounds;
        Rectangle<int> localServerCardBounds;
        Point<float> localServerDotPos;
        bool localServerRunning = false;
        AvatarEntryButton avatarEntryButton;
        AvatarCoachMark avatarCoachMark;
    };

    HomeContent homeContent;
    Viewport homeViewport;
    Label intro { {}, TRANS("MUSIC TOGETHER, LIVE") };
    Label title { {}, TRANS("SonoRoom") };
    Label subtitle { {}, TRANS("Create a room or join a friend to start playing.") };
    Label nameLabel { {}, TRANS("YOUR NAME") };
    Label serverLabel { {}, TRANS("SERVER ADDRESS") };
    Label codeLabel { {}, TRANS("ROOM CODE OR INVITE LINK") };
    Label joinHintLabel{{}, TRANS("Invite codes and links already include the server address.")};
    Label recentsHeaderLabel{{}, TRANS("Recent rooms")};
    Label identityChipLabel;
    Label clearAllConfirmLabel;
    Label recentsAutoPruneNote{{}, TRANS("Rooms unused for 7 days are removed automatically.")};
    Label serverInlineNotice;
    Label localServerStatusLabel;
    Label serverSummaryLabel{{}, TRANS("host[:port]")};
    Label roomNameLabel { {}, TRANS("ROOM NAME (OPTIONAL)") };
    Label roomLink;
    String shareableRoomCode, shareableRoomLink, shareableRoomLinkWithoutPassword;
    bool shareableRoomHasPassword = false;
    String defaultRoomTitleText;
    Label inputLabel { {}, TRANS("Your input") };
    Label waiting { {}, TRANS("Waiting for someone to join. Send them your link.") };
    roomstatus::RoomStatusBanner statusBanner;
    TextEditor name, server, code, roomNameInput, roomTitleEditor;
    RoomTitleButton roomTitleButton;

    RoomButton audioSettings { RoomButton::Style::ghost };
    RoomButton micTest { RoomButton::Style::ghost };
    RoomButton join { RoomButton::Style::primary };
    RoomButton create { RoomButton::Style::primary };
    RoomButton lobby { RoomButton::Style::ghost };
    RoomButton recentsViewAllButton{RoomButton::Style::ghost};
    RoomButton changeNameButton{RoomButton::Style::ghost};
    RoomButton clearAllRecentsButton{RoomButton::Style::ghost};
    RoomButton clearAllConfirmButton{RoomButton::Style::danger};
    RoomButton clearAllConfirmCancelButton{RoomButton::Style::ghost};
    RoomButton createRoomToggle{RoomButton::Style::ghost};
    RoomButton useCustomServerToggle{RoomButton::Style::ghost};
    RoomButton serverHelpButton{RoomButton::Style::ghost};
    RoomButton localServerButton{RoomButton::Style::pill};
    RoomButton useLocalServerButton{RoomButton::Style::ghost};
    RoomPeekButton serverPeek;
    RoomPeekButton codePeek;
    String homeServerRaw;
    String homeCodeRaw;
    bool homeUpdatingLiveFields = false;
    RecentRoomRow recentRows[maxHomeRecents];
    int activeRecentCount = 0;
    bool identityEditing = false;
    bool committingIdentityEdit = false;
    String identityPriorName;
    bool createRoomExpanded = false;
    bool useCustomServer = false;
    bool homeRecentClearConfirmPending = false;
    bool homeRecentButtonsEnabled = true;
    double homeRecentClearConfirmUntilMs = 0.0;
    ServerNoticeKind serverNoticeKind = ServerNoticeKind::none;
    RoomButton copy { RoomButton::Style::pill };
    RoomButton copyCode { RoomButton::Style::pill };
    RoomButton liveModeButton{RoomButton::Style::pill};
    RoomPeekButton roomLinkPeek;
    LiveModePill liveModePill;
    String roomLinkRawText;
    String roomLinkMaskedText;
    bool liveModeUpdating = false;
    RoomButton leave { RoomButton::Style::danger };
    RoomButton mute { RoomButton::Style::pill };
    RoomButton toolsButton{RoomButton::Style::ghost};
    class KnockBanner final : public Component
    {
    public:
        static constexpr int bannerHeight = 42;

        KnockBanner()
        {
            messageLabel.setFont(roomFont(13.0f, Font::bold));
            messageLabel.setColour(Label::textColourId, textPrimary);
            messageLabel.setJustificationType(Justification::centredLeft);
            messageLabel.setMinimumHorizontalScale(0.85f);
            messageLabel.setInterceptsMouseClicks(false, false);

            allowButton.setButtonText(TRANS("Allow"));
            allowButton.setTitle(TRANS("Allow"));
            allowButton.onClick = [this] {
                if (onAllow && currentUserName.isNotEmpty())
                    onAllow(currentUserName);
            };

            dismissButton.setButtonText(TRANS("Dismiss"));
            dismissButton.setTitle(TRANS("Dismiss"));
            dismissButton.onClick = [this] {
                if (onDismiss && currentUserName.isNotEmpty())
                    onDismiss(currentUserName);
            };

            addAndMakeVisible(messageLabel);
            addAndMakeVisible(allowButton);
            addAndMakeVisible(dismissButton);
        }

        void setRequest(const String& userName, int totalPending)
        {
            currentUserName = userName;
            String text = TRANS("%1 tried to join").replace("%1", userName);
            if (totalPending > 1)
                text += " (+" + String(totalPending - 1) + ")";
            messageLabel.setText(text, dontSendNotification);
            resized();
            repaint();
        }

        const String& getUserName() const noexcept { return currentUserName; }

        int preferredWidth() const
        {
            const int textW = GlyphArrangement::getStringWidthInt(messageLabel.getFont(), messageLabel.getText());
            const int allowW = jmax(
                68, GlyphArrangement::getStringWidthInt(roomFont(13.5f, Font::bold), allowButton.getButtonText()) + 24);
            const int dismissW = jmax(
                68,
                GlyphArrangement::getStringWidthInt(roomFont(13.5f, Font::bold), dismissButton.getButtonText()) + 20);
            return 38 + textW + 14 + allowW + 6 + dismissW + 14;
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(10, 6);
            r.removeFromLeft(24);
            const int dismissW = jmax(
                64,
                GlyphArrangement::getStringWidthInt(roomFont(13.5f, Font::bold), dismissButton.getButtonText()) + 18);
            const int allowW = jmax(
                68, GlyphArrangement::getStringWidthInt(roomFont(13.5f, Font::bold), allowButton.getButtonText()) + 22);
            dismissButton.setBounds(r.removeFromRight(dismissW));
            r.removeFromRight(6);
            allowButton.setBounds(r.removeFromRight(allowW));
            r.removeFromRight(10);
            messageLabel.setBounds(r);
        }

        void paint(Graphics& g) override
        {
            auto b = getLocalBounds().toFloat().reduced(1.0f);
            roomstyle::drawSoftShadow(g, b, 12.0f, 8.0f, {0.0f, 4.0f}, Colour(0x88000000));
            g.setColour(Colour(0xf5262038));
            g.fillRoundedRectangle(b, 12.0f);
            g.setColour(latencyWarn.withAlpha(0.65f));
            g.drawRoundedRectangle(b, 12.0f, 1.2f);
            const auto iconBox = Rectangle<float>(b.getX() + 10.0f, b.getCentreY() - 8.0f, 16.0f, 16.0f);
            RoomButton::drawIcon(g, RoomButton::Icon::lock, iconBox, latencyWarn.brighter(0.2f));
        }

        std::function<void(const String&)> onAllow;
        std::function<void(const String&)> onDismiss;

    private:
        String currentUserName;
        Label messageLabel;
        RoomButton allowButton{RoomButton::Style::primary};
        RoomButton dismissButton{RoomButton::Style::ghost};
    };

    class RoomLockPopover final : public Component
    {
    public:
        explicit RoomLockPopover(Component::SafePointer<RoomSurface> ownerIn) : owner(ownerIn)
        {
            titleLabel.setFont(roomFont(14.5f, Font::bold));
            titleLabel.setColour(Label::textColourId, textPrimary);
            titleLabel.setText(TRANS("Room Locked"), dontSendNotification);
            addAndMakeVisible(titleLabel);

            viewport.setViewedComponent(&content, false);
            viewport.setScrollBarsShown(true, false);
            viewport.setScrollBarThickness(6);
            viewport.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));
            addAndMakeVisible(viewport);

            unlockButton.setButtonText(TRANS("Unlock room"));
            unlockButton.setTitle(TRANS("Unlock room"));
            unlockButton.onClick = [safeOwner = owner, safeThis = Component::SafePointer<RoomLockPopover>(this)] {
                if (safeOwner)
                    safeOwner->unlockRoomFromPopover();
                if (safeThis) {
                    if (auto* box = safeThis->findParentComponentOfClass<CallOutBox>())
                        box->dismiss();
                }
            };
            addAndMakeVisible(unlockButton);

            refresh();
        }

        void refresh()
        {
            rows.clear();
            content.removeAllChildren();
            if (!owner)
                return;

            const auto& pending = owner->pendingAdmissions.items();
            const auto allowed = owner->processor.getRoomLockAllowedUsers();
            const auto host = owner->processor.getRoomLockHost();

            auto addSectionHeader = [&](const String& text) {
                auto* lbl = new Label({}, text);
                lbl->setFont(roomFont(11.5f, Font::bold));
                lbl->setColour(Label::textColourId, textSecondary);
                lbl->setJustificationType(Justification::centredLeft);
                rows.add(lbl);
                content.addAndMakeVisible(lbl);
            };

            addSectionHeader(pending.empty() ? TRANS("Waiting to join")
                                             : TRANS("Waiting to join") + " (" + String((int)pending.size()) + ")");

            if (pending.empty()) {
                auto* emptyLbl = new Label({}, TRANS("No pending requests"));
                emptyLbl->setFont(roomFont(12.5f));
                emptyLbl->setColour(Label::textColourId, textMuted);
                emptyLbl->setJustificationType(Justification::centredLeft);
                rows.add(emptyLbl);
                content.addAndMakeVisible(emptyLbl);
            } else {
                for (const auto& req : pending) {
                    const String userName = String::fromUTF8(req.userName.c_str());
                    auto* row = new PendingRow(userName, owner);
                    rows.add(row);
                    content.addAndMakeVisible(row);
                }
            }

            addSectionHeader(TRANS("Allowed members") + " (" + String(allowed.size()) + ")");
            if (allowed.isEmpty()) {
                auto* noneLbl = new Label({}, TRANS("None"));
                noneLbl->setFont(roomFont(12.5f));
                noneLbl->setColour(Label::textColourId, textMuted);
                noneLbl->setJustificationType(Justification::centredLeft);
                rows.add(noneLbl);
                content.addAndMakeVisible(noneLbl);
            } else {
                for (const auto& user : allowed) {
                    String display = user;
                    if (host.isNotEmpty() && user == host)
                        display += " (" + TRANS("Host") + ")";
                    auto* lbl = new Label({}, display);
                    lbl->setFont(roomFont(13.0f));
                    lbl->setColour(Label::textColourId, textPrimary);
                    lbl->setJustificationType(Justification::centredLeft);
                    rows.add(lbl);
                    content.addAndMakeVisible(lbl);
                }
            }

            int contentH = 4;
            for (auto* item : rows) {
                const bool isRow = dynamic_cast<PendingRow*>(item) != nullptr;
                contentH += isRow ? 34 : 22;
            }
            contentH += 4;
            const int desiredH = jlimit(180, 380, 44 + contentH + 46);
            setSize(308, desiredH);
            resized();
            repaint();
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(12, 10);
            titleLabel.setBounds(r.removeFromTop(24));
            r.removeFromTop(6);
            unlockButton.setBounds(r.removeFromBottom(32));
            r.removeFromBottom(10);
            viewport.setBounds(r);

            const int innerW = jmax(120, viewport.getMaximumVisibleWidth());
            int y = 4;
            for (auto* item : rows) {
                const int h = dynamic_cast<PendingRow*>(item) != nullptr ? 32 : 20;
                item->setBounds(0, y, innerW, h);
                y += h + 2;
            }
            content.setSize(innerW, jmax(y + 4, viewport.getHeight()));
        }

        void paint(Graphics& g) override { g.fillAll(surface); }

    private:
        class PendingRow final : public Component
        {
        public:
            PendingRow(const String& userNameIn, Component::SafePointer<RoomSurface> ownerIn)
                : userName(userNameIn), owner(ownerIn)
            {
                nameLabel.setFont(roomFont(13.0f, Font::bold));
                nameLabel.setColour(Label::textColourId, textPrimary);
                nameLabel.setText(userName, dontSendNotification);
                nameLabel.setJustificationType(Justification::centredLeft);
                nameLabel.setMinimumHorizontalScale(0.85f);
                addAndMakeVisible(nameLabel);

                allowBtn.setButtonText(TRANS("Allow"));
                allowBtn.setTitle(TRANS("Allow") + " " + userName);
                allowBtn.onClick = [safeOwner = owner, user = userName] {
                    if (safeOwner)
                        safeOwner->admitPendingUser(user);
                };
                addAndMakeVisible(allowBtn);

                removeBtn.setButtonText(TRANS("Remove"));
                removeBtn.setTitle(TRANS("Remove") + " " + userName);
                removeBtn.onClick = [safeOwner = owner, user = userName] {
                    if (safeOwner)
                        safeOwner->dismissPendingUser(user);
                };
                addAndMakeVisible(removeBtn);
            }

            void resized() override
            {
                auto r = getLocalBounds().reduced(4, 2);
                removeBtn.setBounds(r.removeFromRight(62));
                r.removeFromRight(4);
                allowBtn.setBounds(r.removeFromRight(58));
                r.removeFromRight(6);
                nameLabel.setBounds(r);
            }

            void paint(Graphics& g) override
            {
                g.setColour(surfaceHigh);
                g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 8.0f);
            }

        private:
            String userName;
            Component::SafePointer<RoomSurface> owner;
            Label nameLabel;
            RoomButton allowBtn{RoomButton::Style::primary};
            RoomButton removeBtn{RoomButton::Style::ghost};
        };

        Component::SafePointer<RoomSurface> owner;
        Label titleLabel;
        Viewport viewport;
        Component content;
        OwnedArray<Component> rows;
        RoomButton unlockButton{RoomButton::Style::danger};
    };

    const Image* getAvatarImagePtr() const noexcept
    {
        return selfAvatarCustom && selfAvatarImage.isValid() ? &selfAvatarImage : nullptr;
    }

    bool hasCustomAvatar() const noexcept { return selfAvatarCustom && selfAvatarImage.isValid(); }

    String currentSelfDisplayName() const
    {
        auto current = name.getText().trim();
        if (current.isEmpty())
            current = processor.getCurrentUsername().trim();
        if (current.isEmpty())
            current = selfName;
        return current;
    }

    String selfAvatarSupportDir() const { return processor.getSupportDir().getFullPathName(); }

    void refreshAvatarViews()
    {
        homeContent.avatarEntryButton.refresh();
        controls.refreshSelfAvatar();
        ownPeerTile.refresh();
        if (avatarPopover)
            avatarPopover->refresh();
        repaint();
    }

    void dismissAvatarCoachMark()
    {
        processor.setAvatarCoachSeen(true);
        if (!inRoom) {
            applyHomeVisibility();
            layoutHomeContent();
            homeContent.repaint();
        }
    }

    void startupLoadSelfAvatar()
    {
        const String supportDir = selfAvatarSupportDir();
        if (supportDir.isEmpty())
            return;
        if (!File(supportDir).getChildFile("avatars").getChildFile("self.jpg").existsAsFile())
            return;
        if (avatarLoadThread.joinable())
            avatarLoadThread.join();
        Component::SafePointer<RoomSurface> safeThis(this);
        auto shuttingDown = avatarShuttingDown;
        avatarLoadThread = std::thread([safeThis, shuttingDown, supportDir] {
            roomavatar::ImageBuffer loaded;
            if (!roomavatar::loadAvatarImage(supportDir.toStdString(), loaded))
                return;
            if (shuttingDown && shuttingDown->load(std::memory_order_acquire))
                return;
            MessageManager::callAsync([safeThis, loaded]() mutable {
                if (!safeThis)
                    return;
                Image img = juceImageFromAvatarBuffer(loaded);
                if (!img.isValid())
                    return;
                safeThis->selfAvatarImage = img;
                safeThis->selfAvatarCustom = true;
                safeThis->refreshAvatarViews();
            });
        });
    }

    void openAvatarPopover(Component* anchor)
    {
        if (anchor == nullptr)
            return;
        if (avatarPopover) {
            if (auto* box = avatarPopover->findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            avatarPopover = nullptr;
        }
        auto panel = std::make_unique<AvatarPopover>(Component::SafePointer<RoomSurface>(this));
        avatarPopover = panel.get();
        CallOutBox::launchAsynchronously(std::move(panel), anchor->getScreenBounds(), nullptr);
    }

    void chooseAvatarImage()
    {
        if (avatarPopover)
            avatarPopover->clearError();
        avatarFileChooser =
            std::make_unique<FileChooser>(TRANS("Choose image"), File{}, "*.jpg;*.jpeg;*.png;*.gif;*.bmp");
        Component::SafePointer<RoomSurface> safeThis(this);
        avatarFileChooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                       [safeThis](const FileChooser& chooser) {
                                           if (!safeThis)
                                               return;
                                           const auto file = chooser.getResult();
                                           if (!file.existsAsFile())
                                               return;
                                           safeThis->importAvatarFile(file);
                                       });
    }

    void importAvatarFile(const File& file)
    {
        if (selfAvatarImporting)
            return;
        const String supportDir = selfAvatarSupportDir();
        if (supportDir.isEmpty()) {
            if (avatarPopover)
                avatarPopover->setError(TRANS("Couldn't save your icon."));
            return;
        }
        if (avatarPopover)
            avatarPopover->clearError();
        if (avatarImportThread.joinable())
            avatarImportThread.join();
        selfAvatarImporting = true;
        const String path = file.getFullPathName();
        Component::SafePointer<RoomSurface> safeThis(this);
        auto shuttingDown = avatarShuttingDown;
        avatarImportThread = std::thread([safeThis, shuttingDown, path, supportDir] {
            auto result = std::make_shared<AvatarImportResult>();
            roomavatar::ImageBuffer source;
            if (!decodeAvatarSourceFileToBuffer(path, source)) {
                result->error = AvatarImportResult::Error::readFailed;
            } else {
                roomavatar::ImageBuffer normalized;
                if (roomavatar::saveAvatarImage(supportDir.toStdString(), source, &normalized))
                    result->image = std::move(normalized);
                else
                    result->error = AvatarImportResult::Error::saveFailed;
            }
            if (shuttingDown && shuttingDown->load(std::memory_order_acquire))
                return;
            MessageManager::callAsync([safeThis, result] {
                if (safeThis)
                    safeThis->finishAvatarImport(result);
            });
        });
    }

    void finishAvatarImport(const std::shared_ptr<AvatarImportResult>& result)
    {
        selfAvatarImporting = false;
        if (!result)
            return;
        if (result->succeeded()) {
            const Image img = juceImageFromAvatarBuffer(result->image);
            if (!img.isValid()) {
                if (avatarPopover)
                    avatarPopover->setError(TRANS("Couldn't read that image — try another file."));
                return;
            }
            selfAvatarImage = img;
            selfAvatarCustom = true;
            refreshAvatarViews();
            if (avatarPopover)
                avatarPopover->clearError();
            return;
        }
        const String message = result->error == AvatarImportResult::Error::readFailed
                                   ? TRANS("Couldn't read that image — try another file.")
                                   : TRANS("Couldn't save your icon.");
        if (avatarPopover)
            avatarPopover->setError(message);
    }

    void removeAvatarImage()
    {
        const String supportDir = selfAvatarSupportDir();
        const bool removed = supportDir.isEmpty() || roomavatar::removeAvatarImage(supportDir.toStdString());
        if (!removed)
            return;
        selfAvatarCustom = false;
        selfAvatarImage = {};
        refreshAvatarViews();
        if (avatarPopover)
            avatarPopover->clearError();
    }

    void dismissRoomLockPopover()
    {
        if (lockPopover) {
            if (auto* box = lockPopover->findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            lockPopover = nullptr;
        }
    }

    void openRoomLockPopover()
    {
        if (!inRoom || !processor.isRoomLocked() || !processor.canToggleRoomLock())
            return;
        if (lockPopover) {
            dismissRoomLockPopover();
            return;
        }
        auto panel = std::make_unique<RoomLockPopover>(Component::SafePointer<RoomSurface>(this));
        lockPopover = panel.get();
        CallOutBox::launchAsynchronously(std::move(panel), lockRoomButton.getScreenBounds(), nullptr);
    }

    void clearPendingAdmissions()
    {
        pendingAdmissions.clear();
        knockBanner.setVisible(false);
        dismissRoomLockPopover();
        lockRoomButton.setBadgeCount(0);
    }

    void handleBlockedJoin(const String& userName)
    {
        const String trimmed = userName.trim();
        const String display = trimmed.isNotEmpty() ? trimmed : TRANS("Unknown");
        if (!inRoom || !processor.isRoomLocked() || !processor.canToggleRoomLock() || trimmed.isEmpty()) {
            showChip(TRANS("Room locked — blocked ") + display);
            return;
        }

        const double nowMs = Time::getMillisecondCounterHiRes();
        if (!pendingAdmissions.recordBlockedJoin(trimmed.toStdString(), nowMs)) {
            showChip(TRANS("Room locked — blocked ") + display);
            return;
        }

        syncRoomLockButton(true);
        if (!pipMode) {
            knockBanner.setRequest(trimmed, static_cast<int>(pendingAdmissions.size()));
            knockBanner.setVisible(true);
            knockBannerSinceMs = nowMs;
            layoutKnockBanner();
            juce::AccessibilityHandler::postAnnouncement(
                TRANS("%1 tried to join the locked room").replace("%1", trimmed),
                juce::AccessibilityHandler::AnnouncementPriority::high);
            repaint();
        }
        if (lockPopover)
            lockPopover->refresh();
    }

    void admitPendingUser(const String& userName)
    {
        const String trimmed = userName.trim();
        if (trimmed.isEmpty())
            return;

        const bool added = processor.allowUserIntoLockedRoom(trimmed);
        pendingAdmissions.remove(trimmed.toStdString());
        if (knockBanner.isVisible() && knockBanner.getUserName() == trimmed)
            knockBanner.setVisible(false);
        syncRoomLockButton(true);
        if (lockPopover)
            lockPopover->refresh();
        if (added) {
            showChip(TRANS("Allowed %1 — ask them to rejoin").replace("%1", trimmed));
        } else if (processor.isRoomLocked() && processor.getRoomLockAllowedUsers().contains(trimmed)) {
            showChip(TRANS("%1 is already allowed").replace("%1", trimmed));
        } else {
            showChip(TRANS("Unable to allow %1").replace("%1", trimmed));
        }
        repaint();
    }

    void dismissPendingUser(const String& userName)
    {
        const String trimmed = userName.trim();
        if (trimmed.isEmpty())
            return;

        pendingAdmissions.remove(trimmed.toStdString());
        if (knockBanner.isVisible() && knockBanner.getUserName() == trimmed)
            knockBanner.setVisible(false);
        syncRoomLockButton(true);
        if (lockPopover)
            lockPopover->refresh();
        repaint();
    }

    void unlockRoomFromPopover()
    {
        if (!inRoom || !processor.canToggleRoomLock())
            return;
        if (processor.setRoomLocked(false)) {
            clearPendingAdmissions();
            syncRoomLockButton(true);
            showChip(TRANS("Room unlocked"));
        } else {
            syncRoomLockButton(true);
            const auto host = processor.getRoomLockHost();
            showChip(host.isNotEmpty() ? TRANS("Room locked by ") + host : TRANS("Unable to change room lock"));
        }
    }

    void syncRoomLockButton(bool force = false)
    {
        const bool locked = processor.isRoomLocked();
        const bool canToggle = processor.canToggleRoomLock();
        const String host = processor.getRoomLockHost();
        if (!inRoom || !locked || !canToggle) {
            if (!pendingAdmissions.empty() || knockBanner.isVisible() || lockPopover != nullptr)
                clearPendingAdmissions();
        } else if (!pendingAdmissions.empty()) {
            const auto allowed = processor.getRoomLockAllowedUsers();
            std::set<std::string> allowedSet;
            for (const auto& u : allowed)
                allowedSet.insert(u.toStdString());
            pendingAdmissions.pruneAdmitted(allowedSet);
            if (knockBanner.isVisible()) {
                bool stillPending = false;
                const std::string bannerUser = knockBanner.getUserName().toStdString();
                for (const auto& item : pendingAdmissions.items()) {
                    if (item.userName == bannerUser) {
                        stillPending = true;
                        break;
                    }
                }
                if (!stillPending)
                    knockBanner.setVisible(false);
            }
        }
        const int pendingCount = (inRoom && locked && canToggle) ? static_cast<int>(pendingAdmissions.size()) : 0;
        if (!force && locked == lastRoomLockState && canToggle == lastRoomLockCanToggle && host == lastRoomLockHost &&
            pendingCount == lastRoomLockPendingCount) {
            return;
        }
        lastRoomLockState = locked;
        lastRoomLockCanToggle = canToggle;
        lastRoomLockHost = host;
        lastRoomLockPendingCount = pendingCount;
        lockRoomButton.setIcon(locked ? RoomButton::Icon::lock : RoomButton::Icon::unlock);
        lockRoomButton.setActiveWarning(locked);
        lockRoomButton.setEnabled(inRoom);
        lockRoomButton.setBadgeCount(pendingCount);
        String tip;
        if (!locked)
            tip = TRANS("Lock room (prevent new members from joining)");
        else if (canToggle && pendingCount > 0)
            tip = TRANS("Room locked — %1 pending").replace("%1", String(pendingCount));
        else if (canToggle)
            tip = TRANS("Room locked — manage access");
        else
            tip = host.isNotEmpty() ? (TRANS("Room locked by ") + host) : TRANS("Room locked");
        lockRoomButton.setTitle(tip);
        lockRoomButton.setTooltip(tip);
        if (lockPopover)
            lockPopover->refresh();
    }

    struct MetronomeTopBarButton final : public juce::Button {
        MetronomeTopBarButton() : juce::Button("metronomeToggle")
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            setMouseCursor(MouseCursor::PointingHandCursor);
        }

        void setStates(bool localOnIn, bool remoteOnIn)
        {
            if (localOn == localOnIn && remoteOn == remoteOnIn)
                return;
            localOn = localOnIn;
            remoteOn = remoteOnIn;
            setToggleState(localOn, dontSendNotification);
            if (!localOn) {
                beatState.active = false;
                beatIntensity = 0.0f;
            }
            repaint();
        }

        void updateBeatState(const SonoAudio::MetronomeBeatState& next, bool remoteOnIn)
        {
            const float nextIntensity =
                (localOn && next.active) ? std::pow(jlimit(0.0f, 1.0f, next.beatRemainRatio), 2.4f) : 0.0f;
            const bool changed = (remoteOn != remoteOnIn) || (beatState.active != next.active) ||
                                 (beatState.beatIndex != next.beatIndex) ||
                                 (beatState.beatsPerBar != next.beatsPerBar) ||
                                 (std::abs(beatIntensity - nextIntensity) > 0.03f);
            remoteOn = remoteOnIn;
            beatState = next;
            beatIntensity = nextIntensity;
            if (changed)
                repaint();
        }

        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            auto b = getLocalBounds().toFloat().reduced(0.5f);
            const float radius = b.getHeight() * 0.5f;
            if (shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(b.reduced(1.0f), jmax(2.0f, radius - 1.0f), 2.0f);
            }
            const Colour amber(0xffe08b3e);
            const Colour accentPulse =
                (beatState.beatIndex == 0 && beatState.beatsPerBar > 1) ? Colour(0xffffc46b) : Colour(0xff4fc3ff);
            if (localOn) {
                const float fillAlpha = pressed ? 0.38f : (hovered ? 0.32f : 0.22f) + 0.14f * beatIntensity;
                g.setColour(amber.withAlpha(fillAlpha));
                g.fillRoundedRectangle(b, radius);
                g.setColour(amber.interpolatedWith(accentPulse, 0.55f * beatIntensity).withAlpha(0.92f));
                g.drawRoundedRectangle(b, radius, 1.15f);
            } else {
                g.setColour(surfaceHigh.withAlpha(pressed ? 1.0f : hovered ? 0.96f : 0.80f));
                g.fillRoundedRectangle(b, radius);
                g.setColour(hovered ? edgeControl : edge);
                g.drawRoundedRectangle(b, radius, 1.0f);
            }

            // Crisp vector metronome pyramid + pendulum icon
            const float cx = b.getCentreX();
            const float cy = b.getCentreY();
            const Colour iconCol = localOn ? textPrimary : (hovered ? textPrimary : textSecondary);
            g.setColour(iconCol);
            Path pyramid;
            pyramid.startNewSubPath(cx - 5.2f, cy + 5.8f);
            pyramid.lineTo(cx - 2.0f, cy - 5.6f);
            pyramid.lineTo(cx + 2.0f, cy - 5.6f);
            pyramid.lineTo(cx + 5.2f, cy + 5.8f);
            pyramid.closeSubPath();
            g.strokePath(pyramid, PathStrokeType(1.4f, PathStrokeType::curved, PathStrokeType::rounded));

            const float tilt = localOn && beatState.active ? ((beatState.beatIndex % 2 == 0) ? -3.4f : 3.4f) : 2.6f;
            Path arm;
            arm.startNewSubPath(cx, cy + 4.4f);
            arm.lineTo(cx + tilt, cy - 4.0f);
            g.strokePath(arm, PathStrokeType(1.4f, PathStrokeType::curved, PathStrokeType::rounded));

            // Compact beat pulse dot (amber on beat 1, cyan on other beats) or dim remote dot
            if (localOn) {
                const float dotR = 2.1f + 0.7f * beatIntensity;
                const float dx = b.getRight() - 6.5f;
                const float dy = b.getY() + 6.5f;
                if (beatIntensity > 0.12f) {
                    g.setColour(accentPulse.withAlpha(0.35f * beatIntensity));
                    g.fillEllipse(dx - dotR - 1.5f, dy - dotR - 1.5f, (dotR + 1.5f) * 2.0f, (dotR + 1.5f) * 2.0f);
                }
                g.setColour(amber.interpolatedWith(accentPulse, 0.35f + 0.65f * beatIntensity));
                g.fillEllipse(dx - dotR, dy - dotR, dotR * 2.0f, dotR * 2.0f);
            } else if (remoteOn) {
                const float dx = b.getRight() - 6.5f;
                const float dy = b.getY() + 6.5f;
                g.setColour(Colour(0xff6ee7ff).withAlpha(0.75f));
                g.fillEllipse(dx - 2.0f, dy - 2.0f, 4.0f, 4.0f);
            }
        }

    private:
        bool localOn = false;
        bool remoteOn = false;
        SonoAudio::MetronomeBeatState beatState{};
        float beatIntensity = 0.0f;
    };

    void syncMetTopBarButton(bool force)
    {
        const bool localOn = processor.isMetronomeEnabled();
        const bool remoteOn = processor.hasRemoteMetronome();
        if (!force && localOn == lastMetLocalOn && remoteOn == lastMetRemoteOn)
            return;
        lastMetLocalOn = localOn;
        lastMetRemoteOn = remoteOn;
        metTopBarButton.setStates(localOn, remoteOn);
        const String tip =
            localOn ? TRANS("Metronome Enabled") : (remoteOn ? TRANS("Remote Metronome") : TRANS("Metronome"));
        metTopBarButton.setTitle(tip);
        metTopBarButton.setTooltip(tip);
    }

    RoomButton rebuildRoom { RoomButton::Style::pill };
    RoomButton lockRoomButton{RoomButton::Style::pill};
    MetronomeTopBarButton metTopBarButton;
    bool lastMetLocalOn = false;
    bool lastMetRemoteOn = false;
    KnockBanner knockBanner;
    double knockBannerSinceMs = 0.0;
    roomlock::PendingAdmissionQueue pendingAdmissions;
    Component::SafePointer<RoomLockPopover> lockPopover;
    Component::SafePointer<AvatarPopover> avatarPopover;
    bool lastRoomLockState = false;
    bool lastRoomLockCanToggle = true;
    String lastRoomLockHost;
    int lastRoomLockPendingCount = 0;
    RoomButton pipButton { RoomButton::Style::pill };
    struct RecIndicatorButton final : public juce::Button {
        RecIndicatorButton() : juce::Button("recIndicator")
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            setMouseCursor(MouseCursor::PointingHandCursor);
        }

        void setElapsed(double elapsedSec, uint64_t droppedSamples)
        {
            const int64_t nextSecs = (int64_t)std::floor(std::max(0.0, elapsedSec));
            const bool nextDropped = droppedSamples > 0;
            if (displayedSecs == nextSecs && hasDropped == nextDropped)
                return;
            displayedSecs = nextSecs;
            hasDropped = nextDropped;
            repaint();
        }

        juce::String labelText() const
        {
            String t = TRANS("REC") + " " + roommixer::RecordToolbarButton::formatElapsedTime((double)displayedSecs);
            if (hasDropped)
                t << "!";
            return t;
        }

        int preferredWidth() const
        {
            const auto font = roomFont(12.0f, Font::bold);
            const String sample = displayedSecs >= 3600 ? TRANS("REC") + " 0:00:00" + (hasDropped ? "!" : "")
                                                        : TRANS("REC") + " 00:00" + (hasDropped ? "!" : "");
            return jmax(88, GlyphArrangement::getStringWidthInt(font, sample) + 28);
        }

        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            auto b = getLocalBounds().toFloat().reduced(0.5f);
            Colour fill(0xffb43238);
            if (pressed)
                fill = fill.darker(0.16f);
            else if (hovered)
                fill = fill.brighter(0.10f);
            const float radius = b.getHeight() * 0.5f;
            g.setColour(fill);
            g.fillRoundedRectangle(b, radius);
            g.setColour(Colour(0xffde686e).withAlpha(0.75f));
            g.drawRoundedRectangle(b, radius, 1.0f);

            const auto font = roomFont(12.0f, Font::bold);
            g.setFont(font);
            const String text = labelText();
            const float dot = 7.0f;
            const float gap = 6.0f;
            const float textW = (float)GlyphArrangement::getStringWidthInt(font, text);
            const float totalW = dot + gap + textW;
            const float startX = b.getCentreX() - totalW * 0.5f;
            g.setColour(Colour(0xfff1eef8));
            g.fillEllipse(startX, b.getCentreY() - dot * 0.5f, dot, dot);
            g.drawText(text, Rectangle<float>(startX + dot + gap, b.getY(), textW + 4.0f, b.getHeight()).toNearestInt(),
                       Justification::centredLeft, false);

            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(focusRing);
                g.drawRoundedRectangle(b.reduced(1.0f), radius, 2.0f);
            }
        }

        int64_t displayedSecs = 0;
        bool hasDropped = false;
    };
    RecIndicatorButton recIndicatorButton;
    SessionModeToggle sessionModeToggle;
    MixerToggleButton mixer { *this };
    ChatToggleButton chatButton { *this };
    ChatBubblePopover chatBubble { processor };
    PiPOverlayWindow pipOverlay { look };
    DrawerScrim drawerScrim;
    BackingMiniPlayerBar miniPlayer{processor};
    Component::SafePointer<Component> drawerReturnFocus;
    std::function<void(bool)> onTogglePiP;
    std::function<void(const String&)> onSendChatMessage;
    std::function<void()> onOpenRecents;
    std::function<void()> onOpenBackingDrawer;
    std::function<void(const AooServerConnectionInfo&)> onReconnectRecent;
    std::function<void()> onToggleLocalServer;
    std::function<void()> onUseLocalServerAddress;

    ComboBox language;
    ComboBox uiScale;

    SendLevelMeter meter;
    Component participantList;
    OwnedArray<ParticipantTile> participantTiles;
    OwnedArray<PendingTile> pendingTiles;
    Viewport peers;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> muteAttachment;

    // Embedded console mixer must be constructed before `controls` and
    // `mixerHeader`: both take `*this` and query it during construction.
    std::unique_ptr<roommixer::View> embeddedMixer;
    Viewport mixerViewport;

    // Unified floating bottom dock (shared-reverb strip tier + main controls).
    BottomDock controls { *this };
    MixerHeader mixerHeader { *this };
    bool mixerExpanded = false;
    bool chatBubbleOpen = false;
    bool pipMode = false;
    bool lastLiveModeState = false;
    bool editingRoomTitle = false;
    uint32_t lastRoomTitleRevision = 0;
    int lastSeenChatEventCount = 0;
    int chatUnreadCount = 0;
    bool lastMetStripActive = false;
    bool lastBackingPlaying = false;
    bool lastSharedReverbHosting = false;
    Component::SafePointer<ToolsPopover> toolsPopover;
    Component::SafePointer<ModulesPopover> modulesPopover;
    Component::SafePointer<ModulesCoachMark> modulesCoachMark;
    int customMixerHeight = -1;
    String selfName, selfInitial;
    Rectangle<float> selfAvatarBounds;
    Image selfAvatarImage;
    bool selfAvatarCustom = false;
    bool selfAvatarImporting = false;
    OwnPeerTile ownPeerTile;
    std::unique_ptr<FileChooser> avatarFileChooser;
    std::shared_ptr<std::atomic<bool>> avatarShuttingDown = std::make_shared<std::atomic<bool>>(false);
    std::thread avatarLoadThread;
    std::thread avatarImportThread;
    bool inRoom = false;
    int formWidth = 0;
    int controlBarHeight = 0;
    int lastTileCount = -1;
    int currentDrawerCarve = 0;
    bool currentDrawerOverlay = false;
    Array<int> separators;
    String separatorLabel;
    roomrendercache::TileShadowCache tileShadowCache;
    roomrendercache::RoomBackgroundCache backgroundCache;
    roommixer::MeterFrameTimer meterTimer;

    friend class ParticipantTile;
};

void SonobusAudioProcessorEditor::RoomSurfaceDeleter::operator()(RoomSurface* surface) const
{
    delete surface;
}

bool SonobusAudioProcessorEditor::isRoomMixerExpandedForTest() const
{
    return roomHome && roomHome->isMixerExpanded();
}

bool SonobusAudioProcessorEditor::setRoomMixerExpandedForTest(bool expanded)
{
    if (!roomHome)
        return false;
    roomHome->setMixerExpandedForTest(expanded);
    return roomHome->isMixerExpanded() == expanded;
}

bool SonobusAudioProcessorEditor::handleRoomEscapeForTest()
{
    return roomHome && roomHome->handleEscapeKey();
}

void SonobusAudioProcessorEditor::applyLanguageLive(const String & langCode)
{
    if (processor.getLanguageOverrideCode() == langCode)
        return;
    // persist the override; empty means follow the system default
    processor.setLanguageOverrideCode(langCode);

    // swap the active translations right away
    setupLocalisation(langCode);

    // update fonts / CJK typeface selection everywhere
    sonoLookAndFeel.setLanguageCode(mActiveLanguageCode);

    if (roomHome) {
        roomHome->look.setLanguageCode(mActiveLanguageCode);
        roomHome->refreshLocalizedText();
        if (roomHome->drawerKind == RoomSurface::DrawerKind::audioSettings && createStandaloneAudioSettingsComponent)
            roomHome->refreshAudioSettingsDrawer(createStandaloneAudioSettingsComponent());
    }

    updateSimpleRoom();
    resized();
    repaint();
}

void SonobusAudioProcessorEditor::applyUiScaleLive(float scale)
{
    scale = jlimit(0.75f, 2.0f, scale);
    processor.setUiScaleFactor(scale);

    if (juce::JUCEApplicationBase::isStandaloneApp()) {
        juce::Desktop::getInstance().setGlobalScaleFactor(scale);

        // keep the top-level window fully visible on screen
        if (auto* window = dynamic_cast<TopLevelWindow*>(getTopLevelComponent())) {
            if (auto* display = Desktop::getInstance().getDisplays().getDisplayForPoint(
                    window->getScreenBounds().getCentre().toFloat()))
                if (!display->userBounds.toNearestInt().contains(window->getScreenBounds()))
                    window->centreWithSize(window->getWidth(), window->getHeight());
        }
    } else {
        AudioProcessorEditor::setScaleFactor(scale);
    }

    resized();
    repaint();
}

void SonobusAudioProcessorEditor::setupSimpleRoom()
{
    roomHome.reset(new RoomSurface(processor, [this]() -> AudioDeviceManager* {
        return getAudioDeviceManager ? getAudioDeviceManager() : nullptr;
    }));
    roomHome->audioSettings.setButtonText(TRANS("Audio settings"));
    roomHome->micTest.setButtonText(TRANS("Mic test"));
    roomHome->join.setButtonText(TRANS("Join"));
    roomHome->create.setButtonText(TRANS("Create room"));
    roomHome->lobby.setButtonText(TRANS("Lobby"));
    roomHome->copy.setButtonText(TRANS("Copy invite link"));
    roomHome->copy.setTitle(TRANS("Copy invite link"));
    roomHome->copy.setTooltip(TRANS("Copy invite link"));
    roomHome->copyCode.setButtonText(TRANS("Copy code"));
    roomHome->copyCode.setTitle(TRANS("Copy code"));
    roomHome->copyCode.setTooltip(TRANS("Copy code"));
    roomHome->leave.setButtonText(TRANS("Leave"));
    roomHome->leave.setTitle(TRANS("Leave"));
    roomHome->leave.setTooltip(TRANS("Leave"));
    roomHome->mute.setButtonText(TRANS("Mute"));
    roomHome->mute.setTitle(TRANS("Mute"));
    roomHome->mute.setTooltip(TRANS("Mute"));
    roomHome->audioSettings.setTitle(TRANS("Audio settings"));
    roomHome->audioSettings.setTooltip(TRANS("Audio settings"));
    roomHome->rebuildRoom.setButtonText(TRANS("Rebuild room"));
    roomHome->rebuildRoom.setTitle(TRANS("Rebuild room"));
    roomHome->rebuildRoom.setTooltip(TRANS("Rebuild room connection in place"));
    roomHome->mixer.setButtonText(TRANS("Mixer"));
    roomHome->pipButton.onClick = [this] { setPiPMode(!pipActive); };
    roomHome->onTogglePiP = [this](bool enabled) { setPiPMode(enabled); };
    roomHome->onSendChatMessage = [this](const String& text) {
        SBChatEvent event;
        event.from = processor.getCurrentUsername();
        event.group = currGroup.isNotEmpty() ? currGroup : currConnectionInfo.groupName;
        event.message = text;
        processor.sendChatEvent(event);
        event.type = SBChatEvent::SelfType;
        processor.getAllChatEvents().add(event);
        notifySimpleRoomChatEvents();
    };

    // Compact top-right language selector: switches the whole UI immediately.
    roomHome->refreshLanguageSelector(processor.getLanguageOverrideCode());
    roomHome->language.onChange = [this] {
        if (!roomHome)
            return;
        const int index = roomHome->language.getSelectedId() - 1;
        if (isPositiveAndBelow(index, (int) numElementsInArray(languageCodes)))
            applyLanguageLive(languageCodes[index]);
    };

    // UI scale selector next to the language combo
    {
        static constexpr float kUiScaleValues[] = { 0.80f, 0.90f, 1.00f, 1.10f, 1.25f, 1.50f, 1.75f, 2.00f };
        static constexpr const char* kUiScaleNames[] = { "80%", "90%", "100%", "110%", "125%", "150%", "175%", "200%" };
        for (int i = 0; i < (int) numElementsInArray(kUiScaleValues); ++i)
            roomHome->uiScale.addItem(kUiScaleNames[i], i + 1);

        const float initialScale = processor.getUiScaleFactor();
        int initialId = 3; // 100%
        float bestDiff = std::numeric_limits<float>::max();
        for (int i = 0; i < (int) numElementsInArray(kUiScaleValues); ++i) {
            const float diff = std::abs(kUiScaleValues[i] - initialScale);
            if (diff < bestDiff) { bestDiff = diff; initialId = i + 1; }
        }
        roomHome->uiScale.setSelectedId(initialId, dontSendNotification);

        roomHome->uiScale.onChange = [this] {
            if (!roomHome)
                return;
            const int idx = roomHome->uiScale.getSelectedId() - 1;
            if (isPositiveAndBelow(idx, (int) numElementsInArray(kUiScaleValues)))
                applyUiScaleLive(kUiScaleValues[idx]);
        };

        // apply persisted scale on startup
        if (std::abs(initialScale - 1.0f) > 0.001f)
            applyUiScaleLive(initialScale);
    }

    roomHome->name.setText(processor.getCurrentUsername(), false);
    roomHome->refreshIdentityState();
    roomHome->name.onTextChange = [this] {
        if (roomHome->isIdentityEditing())
            return;
        const auto name = roomHome->name.getText().trim();
        if (name.isNotEmpty())
            processor.setCurrentUsername(name);
    };
    roomHome->code.onReturnKey = [this] { joinFromInvite(roomHome->getHomeCodeInputValue()); };
    roomHome->setHomeServerInputValue(processor.getRoomServerAddress());
    roomHome->server.onTextChange = [this] {
        roomHome->refreshHomeLiveFields(true);
        const auto text = roomHome->getHomeServerInputValue().trim();
        processor.setRoomServerAddress(text);
        if (RoomServerAddress::parse(text))
            roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
        else if (text.isNotEmpty())
            roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::invalidAddress, false);
        else if (roomHome->serverNoticeKind == RoomSurface::ServerNoticeKind::invalidAddress)
            roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
        roomHome->refreshBuiltInServerState();
    };
    roomHome->onOpenBackingDrawer = [this] {
        if (roomHome)
            roomHome->openBackingDrawer();
    };
    roomHome->onOpenRecents = [this] { openRecentsFromHome(); };
    roomHome->onReconnectRecent = [this](const AooServerConnectionInfo& info) { connectRecentRoomFromHome(info); };
#if !(JUCE_IOS || JUCE_ANDROID)
    roomHome->onToggleLocalServer = [this] { toggleBuiltInServerFromUI(true); };
    roomHome->onUseLocalServerAddress = [this] {
        if (processor.isAooServerRunning())
            fillBuiltInServerAddressFromHome();
        else
            toggleBuiltInServerFromUI(true);
    };
#endif
    roomHome->server.onReturnKey = [this] {
        if (roomHome->getHomeCodeInputValue().isNotEmpty())
            joinFromInvite(roomHome->getHomeCodeInputValue());
    };
    roomHome->roomNameInput.onReturnKey = [this] {
        if (roomHome->create.isEnabled() && roomHome->create.onClick)
            roomHome->create.onClick();
    };
    roomHome->join.onClick = roomHome->code.onReturnKey;
    roomHome->create.onClick = [this] {
        if (processor.isRetryingServerConnection()) {
            const bool hadActiveRecording = processor.isRecordingToFile();
            processor.disconnectFromServer();
            if (!hadActiveRecording)
                roomHome->showChip({});
            updateState(true);
        } else {
            pendingCreatedRoomTitle = roomHome->roomNameInput.getText().trim();
            joinFromInvite(RoomInvite::createCode(), {}, true);
        }
    };
    roomHome->lobby.onClick = [this] { openLobbyDrawer(true); };
    roomHome->copy.onClick = [this] {
        if (!roomHome || roomHome->shareableRoomLink.isEmpty())
            return;
        if (!roomHome->shareableRoomHasPassword) {
            SystemClipboard::copyTextToClipboard(roomHome->shareableRoomLink);
            roomHome->showChip(TRANS("Invite link copied"));
            return;
        }
        PopupMenu menu;
        menu.addItem(1, TRANS("Copy link (with password)"));
        menu.addItem(2, TRANS("Copy link (without password)"));
        Component::SafePointer<SonobusAudioProcessorEditor> safe(this);
        menu.showMenuAsync(
            PopupMenu::Options().withTargetComponent(&roomHome->copy).withMinimumWidth(200), [safe](int result) {
                if (!safe || !safe->roomHome || result <= 0)
                    return;
                if (result == 1 && safe->roomHome->shareableRoomLink.isNotEmpty()) {
                    SystemClipboard::copyTextToClipboard(safe->roomHome->shareableRoomLink);
                    safe->roomHome->showChip(TRANS("Invite link copied"));
                } else if (result == 2 && safe->roomHome->shareableRoomLinkWithoutPassword.isNotEmpty()) {
                    SystemClipboard::copyTextToClipboard(safe->roomHome->shareableRoomLinkWithoutPassword);
                    safe->roomHome->showChip(TRANS("Invite link copied"));
                }
            });
    };
    roomHome->copyCode.onClick = [this] {
        SystemClipboard::copyTextToClipboard(roomHome->shareableRoomCode);
        roomHome->showChip(TRANS("Code copied."));
    };
    roomHome->leave.onClick = [this] {
        cancelPendingRoomRebuild();
        const bool hadActiveRecording = processor.isRecordingToFile();
        processor.disconnectFromServer();
        if (!hadActiveRecording)
            roomHome->showChip({});
        updateState(true);
    };
    roomHome->rebuildRoom.onClick = [this] { rebuildCurrentRoomInPlace(); };
    roomHome->audioSettings.onClick = [this] { showAudioSettings(); };
    roomHome->micTest.onClick = [this] { roomHome->openMicTestDrawer(); };
    addAndMakeVisible(roomHome.get());
    showSimpleRoom(true);
    Component::SafePointer<SonobusAudioProcessorEditor> safeEditor(this);
    MessageManager::callAsync([safeEditor] {
        if (safeEditor != nullptr && safeEditor->roomHome != nullptr)
            safeEditor->roomHome->focusInitialHomeField();
    });
}

bool SonobusAudioProcessorEditor::isSimpleRoomVisible() const
{
    return roomHome && roomHome->isVisible();
}

bool SonobusAudioProcessorEditor::layoutSimpleRoom(juce::Rectangle<int> bounds)
{
    if (!isSimpleRoomVisible())
        return false;

    roomHome->setBounds(bounds);
    roomHome->resized();
    return true;
}

void SonobusAudioProcessorEditor::setSimpleRoomStatus(const String& status, roomstatus::Severity severity,
                                                      roomstatus::Action action)
{
    if (roomHome)
        roomHome->showChip(status, severity, std::move(action));
}

void SonobusAudioProcessorEditor::clearSimpleRoomStatusOnExit()
{
    if (roomHome)
        roomHome->clearStatusOnRoomExit();
}

void SonobusAudioProcessorEditor::clearSimpleRoomProgressStatus()
{
    if (roomHome)
        roomHome->clearProgressStatus();
}

bool SonobusAudioProcessorEditor::dismissSimpleRoomStatusOnEscape()
{
    return roomHome && roomHome->isVisible() && roomHome->dismissStatusOnEscape();
}

void SonobusAudioProcessorEditor::refreshSimpleRoomParticipants()
{
    if (!isSimpleRoomVisible() || !currConnected || currGroup.isEmpty())
        return;

    const auto rate = processor.getSampleRate();
    const auto block = processor.getBlockSize();
    roomHome->inputLabel.setText({}, dontSendNotification);
    roomHome->meter.setTooltip(rate > 0 && block > 0
        ? TRANS("Your input") + " - " + TRANS("Device buffer") + ": " + String(1000.0 * block / rate, 1) + " ms"
        : TRANS("Your input"));
    roomHome->updateSelfIdentity(processor.getCurrentUsername());
    roomHome->updateParticipants(processor, processor.getNumberRemotePeers(), pendingPeers.getPendingPeers(currGroup));
    roomHome->layoutTiles();
}

void SonobusAudioProcessorEditor::handleURL(const String & urlstr, const String & usernameOverride)
{
    const auto text = urlstr.trim().unquoted();
    if (text.startsWithIgnoreCase("sonoroom://") || RoomInvite::isParameterLink(URL(text))) {
        if (currConnected && currGroup.isNotEmpty()) {
            if (roomHome && roomHome->isVisible())
                roomHome->showChip(TRANS("Leave your current room before opening another invitation."),
                                   roomstatus::Severity::Warning);
            return;
        }
        joinFromInvite(text, usernameOverride);
    }
}

void SonobusAudioProcessorEditor::joinFromInvite(const String& text, const String& usernameOverride, bool creating)
{
    if (roomJoinPending || processor.isRetryingServerConnection())
        return;

    if (roomHome && usernameOverride.isNotEmpty()) {
        if (!isSimpleRoomVisible())
            showSimpleRoom(true);
        roomHome->name.setText(usernameOverride.substring(0, AooServerConnectionInfo::maxNicknameLength), false);
        roomHome->refreshIdentityState();
    }

    const auto name = roomHome && roomHome->isVisible()
        ? roomHome->name.getText().trim() : processor.getCurrentUsername();
    if (name.isEmpty()) {
        if (roomHome) {
            roomHome->setHomeCodeInputValue(text);
            roomHome->showChip(TRANS("Please enter your name"), roomstatus::Severity::Warning);
            if (roomHome->name.isShowing())
                roomHome->name.grabKeyboardFocus();
        }
        return;
    }

    if (text.trim().isEmpty()) {
        if (roomHome)
            roomHome->showChip(TRANS("Enter a room code or invite link"), roomstatus::Severity::Warning);
        return;
    }

    AooServerConnectionInfo info {};
    info.userName = name;
    const auto link = RoomInvite::extractLink(text);
    const auto& invite = link.isNotEmpty() ? link : text;
    const auto shortInvite = RoomInvite::parseShortInvite(invite);
    info.groupName = shortInvite.code;
    info.serverHost = shortInvite.server.host;
    info.serverPort = shortInvite.server.port;
    const URL url(invite);
    if (info.groupName.isEmpty()) {
        RoomInvite::ParameterInvite paramInvite;
        if (!RoomInvite::parseParameterLink(url, paramInvite) ||
            paramInvite.groupName.length() > AooServerConnectionInfo::maxRoomNameLength) {
            if (roomHome)
                roomHome->showChip(TRANS("That room code isn't valid"), roomstatus::Severity::Warning);
            return;
        }
        info.groupName = paramInvite.groupName;
        info.groupPassword = paramInvite.groupPassword;
        info.groupIsPublic = paramInvite.groupIsPublic;
        info.serverHost = paramInvite.server.host;
        info.serverPort = paramInvite.server.port;
    }

    if (roomHome)
        roomHome->setHomeCodeInputValue(invite);
    if (info.serverHost.isNotEmpty()) {
        processor.setRoomServerAddress(RoomServerAddress::Address { info.serverHost, info.serverPort }.toString());
        updateSimpleRoomServerField();
    } else if (!readSimpleRoomServer(info)) {
        return;
    }

    if (roomHome) {
        roomJoinPending = true;
        lastJoinRequest = {invite, name, creating, true};
        if (creating) {
            roomCodeToCopy = RoomInvite::shareableCode(info.groupName, { info.serverHost, info.serverPort });
            processor.setRoomTitle(pendingCreatedRoomTitle, false);
        } else {
            pendingCreatedRoomTitle.clear();
            processor.setRoomTitle({}, false);
        }
        roomHome->showChip(creating ? TRANS("Creating...") : TRANS("Joining..."), roomstatus::Severity::Progress,
                           {TRANS("Cancel"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                if (safe)
                                    safe->cancelPendingInviteJoin();
                            }});
        roomHome->join.setEnabled(false);
        roomHome->create.setEnabled(false);
        roomHome->lobby.setEnabled(false);
        roomHome->setHomeRecentButtonsEnabled(false);
    }
    performConnectWithInfo(info, false, false, false);
}

void SonobusAudioProcessorEditor::retryLastJoin()
{
    if (roomJoinPending || processor.isRetryingServerConnection())
        return;
    if (lastJoinRequest.valid && lastJoinRequest.inviteText.isNotEmpty()) {
        joinFromInvite(lastJoinRequest.inviteText, lastJoinRequest.usernameOverride, lastJoinRequest.creating);
        return;
    }
    if (currConnectionInfo.serverHost.isNotEmpty() && currConnectionInfo.groupName.isNotEmpty()) {
        setSimpleRoomStatus(TRANS("Joining..."), roomstatus::Severity::Progress,
                            {TRANS("Cancel"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                 if (safe)
                                     safe->cancelPendingInviteJoin();
                             }});
        connectWithInfo(currConnectionInfo, true);
    }
}

void SonobusAudioProcessorEditor::cancelPendingInviteJoin()
{
    roomJoinPending = false;
    roomCodeToCopy.clear();
    pendingCreatedRoomTitle.clear();
    lastJoinRequest = {};
    processor.disconnectFromServer();
    if (roomHome) {
        roomHome->join.setEnabled(true);
        roomHome->create.setEnabled(true);
        roomHome->lobby.setEnabled(true);
        roomHome->showChip({});
    }
    updateState(true);
}

bool SonobusAudioProcessorEditor::readSimpleRoomServer(AooServerConnectionInfo& info)
{
    const auto rawAddress =
        (isSimpleRoomVisible() ? roomHome->getHomeServerInputValue() : processor.getRoomServerAddress()).trim();
    const auto address = RoomServerAddress::parse(rawAddress);
    if (!address) {
        const auto message = TRANS("Enter a server address (host[:port]).");
        if (roomHome) {
            showSimpleRoom(true);
            roomHome->setCreateRoomExpanded(true);
            roomHome->setUseCustomServerExpanded(true);
            roomHome->setServerInlineNotice(rawAddress.isEmpty() ? RoomSurface::ServerNoticeKind::missingAddress
                                                                 : RoomSurface::ServerNoticeKind::invalidAddress,
                                            true);
            if (roomHome->server.isShowing())
                roomHome->server.grabKeyboardFocus();
        } else {
            AlertWindow::showMessageBoxAsync(AlertWindow::InfoIcon, TRANS("Server address required"), message);
        }
        return false;
    }
    processor.setRoomServerAddress(address.toString());
    if (roomHome)
        roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
    info.serverHost = address.host;
    info.serverPort = address.port;
    return true;
}

void SonobusAudioProcessorEditor::updateSimpleRoomServerField()
{
    if (roomHome) {
        roomHome->setHomeServerInputValue(processor.getRoomServerAddress());
        roomHome->refreshBuiltInServerState();
    }
}

void SonobusAudioProcessorEditor::updateSimpleRoomUsernameField()
{
    if (roomHome) {
        roomHome->name.setText(processor.getCurrentUsername(), false);
        roomHome->refreshIdentityState();
    }
}

void SonobusAudioProcessorEditor::openRecentsFromHome()
{
    processor.pruneExpiredRecentServerConnectionInfos();
    openLobbyDrawer(false);
    if (auto* lobby = getOpenLobbyView()) {
        lobby->updateRecents();
        lobby->showTab(RoomLobbyView::Tab::recents);
    }
}

void SonobusAudioProcessorEditor::connectRecentRoomFromHome(AooServerConnectionInfo info)
{
    if (roomJoinPending || processor.isRetryingServerConnection())
        return;
    if (info.userName.trim().isEmpty()) {
        const auto fallbackName =
            roomHome && roomHome->isVisible() ? roomHome->name.getText().trim() : processor.getCurrentUsername().trim();
        if (fallbackName.isEmpty()) {
            if (roomHome) {
                roomHome->showChip(TRANS("Please enter your name"));
                if (roomHome->name.isShowing())
                    roomHome->name.grabKeyboardFocus();
            }
            return;
        }
        info.userName = fallbackName;
    }
    if (info.serverHost.isEmpty() && !readSimpleRoomServer(info))
        return;
    if (roomHome) {
        roomJoinPending = true;
        pendingCreatedRoomTitle.clear();
        processor.setRoomTitle({}, false);
        roomHome->showChip(TRANS("Joining..."));
        roomHome->join.setEnabled(false);
        roomHome->create.setEnabled(false);
        roomHome->lobby.setEnabled(false);
        roomHome->setHomeRecentButtonsEnabled(false);
    }
    connectWithInfo(info);
}

void SonobusAudioProcessorEditor::refreshSimpleRoomHomeData()
{
    if (!roomHome)
        return;
    roomHome->refreshRecentRooms();
    roomHome->refreshBuiltInServerState();
}

#if !(JUCE_IOS || JUCE_ANDROID)
void SonobusAudioProcessorEditor::toggleBuiltInServerFromUI(bool fillAddressOnStart)
{
    if (!JUCEApplicationBase::isStandaloneApp())
        return;

    const bool enable = !processor.isAooServerRunning();
    if (enable) {
        processor.setAooServerEnabled(true);
        if (processor.isAooServerRunning()) {
            if (fillAddressOnStart) {
                processor.setRoomServerAddress("127.0.0.1:10999");
                updateSimpleRoomServerField();
            }
            if (roomHome)
                roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
            showRoomChip(TRANS("Built-in server started (port 10999)."));
        } else {
            processor.setAooServerEnabled(false);
            if (roomHome)
                roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::localServerFailed, true);
            showRoomChip(TRANS("Failed to start built-in server (port 10999)."));
        }
    } else {
        processor.setAooServerEnabled(false);
        if (roomHome && roomHome->serverNoticeKind == RoomSurface::ServerNoticeKind::localServerFailed)
            roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
        showRoomChip(TRANS("Built-in server stopped."));
    }

    if (roomHome)
        roomHome->refreshBuiltInServerState();
    if (menuBarModel)
        menuBarModel->menuItemsChanged();
    commandManager.commandStatusChanged();
}

void SonobusAudioProcessorEditor::fillBuiltInServerAddressFromHome()
{
    if (!JUCEApplicationBase::isStandaloneApp() || !processor.isAooServerRunning())
        return;
    processor.setRoomServerAddress("127.0.0.1:10999");
    updateSimpleRoomServerField();
    if (roomHome)
        roomHome->setServerInlineNotice(RoomSurface::ServerNoticeKind::none, false);
}
#endif
void SonobusAudioProcessorEditor::finishInviteJoin(const String& status, roomstatus::Severity severity,
                                                   roomstatus::Action action)
{
    if (!roomJoinPending)
        return;
    roomJoinPending = false;
    auto copyStatus = status;
    auto effectiveSeverity = severity;
    auto effectiveAction = std::move(action);
    if (copyStatus.isEmpty() && roomCodeToCopy.isNotEmpty()) {
        if (roomlivemode::shouldAutoCopyInviteOnRoomCreated(processor.isLiveModeEnabled())) {
            SystemClipboard::copyTextToClipboard(roomCodeToCopy);
            copyStatus = TRANS("Room created. Code copied.");
        } else {
            copyStatus = TRANS("Room created. Invite hidden in Live mode.");
        }
        effectiveSeverity = roomstatus::Severity::Info;
        effectiveAction = {};
    }
    if (roomHome && copyStatus.isEmpty())
        roomHome->clearHomeCodeInput();
    roomCodeToCopy.clear();
    pendingCreatedRoomTitle.clear();
    lastJoinRequest = {};
    roomHome->join.setEnabled(true);
    roomHome->create.setEnabled(true);
    roomHome->lobby.setEnabled(true);
    roomHome->setHomeRecentButtonsEnabled(true);
    roomHome->showChip(copyStatus, effectiveSeverity, std::move(effectiveAction));
}

void SonobusAudioProcessorEditor::setPiPMode(bool enabled)
{
    if (!roomHome)
        return;
    if (enabled && !isSimpleRoomVisible())
        showSimpleRoom(true);
    if (pipActive == enabled)
        return;

    pipActive = enabled;
    if (enabled) {
        roomHome->setPiPMode(true);
        if (setStandalonePiPMode)
            setStandalonePiPMode(true, 264, 120);
    } else {
        if (setStandalonePiPMode)
            setStandalonePiPMode(false, 264, 120);
        roomHome->setPiPMode(false);
        updateSimpleRoom();
    }
    if (menuBarModel)
        menuBarModel->menuItemsChanged();
    commandManager.commandStatusChanged();
    resized();
    repaint();
}

void SonobusAudioProcessorEditor::toggleSimpleRoomChat()
{
    if (!roomHome || !isSimpleRoomVisible())
        return;
    if (pipActive)
        setPiPMode(false);
    roomHome->toggleChatBubble();
}

void SonobusAudioProcessorEditor::notifySimpleRoomChatEvents()
{
    if (roomHome)
        roomHome->onChatEventsUpdated();
}

void SonobusAudioProcessorEditor::notifyRoomLockStateChanged()
{
    if (roomHome)
        roomHome->syncRoomLockButton(true);
}

void SonobusAudioProcessorEditor::notifyRoomLockBlockedJoin(const String& userName, bool isLocalBlocked)
{
    const String display = userName.isNotEmpty() ? userName : TRANS("Unknown");
    if (isLocalBlocked) {
        showRoomChip(TRANS("Room is locked by ") + display, roomstatus::Severity::Warning, {}, true);
        return;
    }
    if (roomHome && processor.isRoomLocked() && processor.canToggleRoomLock()) {
        roomHome->handleBlockedJoin(userName);
        return;
    }
    showRoomChip(TRANS("Room locked — blocked ") + display);
}

void SonobusAudioProcessorEditor::showSimpleRoom(bool show)
{
    if (!show && pipActive)
        setPiPMode(false);
    if (show != roomHome->isVisible()) {
        const auto name = processor.getCurrentUsername();
        if (show) {
            roomHome->name.setText(name, false);
            roomHome->refreshIdentityState();
            updateSimpleRoomServerField();
        }
    }
    if (show)
        closeLobbyDrawer();
    roomHome->setVisible(show);
    updateSimpleRoom();
    if (menuBarModel)
        menuBarModel->menuItemsChanged();
    commandManager.commandStatusChanged();
    resized();
}

void SonobusAudioProcessorEditor::rebuildCurrentRoomInPlace()
{
    if (!roomHome || roomRebuildState.active || roomJoinPending)
        return;

    AooServerConnectionInfo info;
    if (!processor.getActiveRoomConnectionInfo(info)) {
        info = currConnectionInfo;
        if (info.userName.trim().isEmpty())
            info.userName = processor.getCurrentUsername();
        if (info.groupName.isEmpty())
            info.groupName = currGroup;
        if (info.serverHost.isEmpty()) {
            AooServerConnectionInfo parsed = info;
            if (readSimpleRoomServer(parsed)) {
                info.serverHost = parsed.serverHost;
                info.serverPort = parsed.serverPort;
            }
        }
    }

    if (info.serverHost.isEmpty() || info.serverPort <= 0
        || info.userName.trim().isEmpty() || info.groupName.isEmpty()) {
        updateSimpleRoom();
        setSimpleRoomStatus(TRANS("Failed to rebuild room: ") + TRANS("Not connected to a room"),
                            roomstatus::Severity::Error);
        return;
    }

    const auto gen = roomRebuildState.begin();
    rebuildingConnectionInfo = info;
    currConnectionInfo = info;
    updateSimpleRoom();
    setSimpleRoomStatus(TRANS("Rebuilding room connection..."), roomstatus::Severity::Progress,
                        {TRANS("Cancel"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                             if (!safe)
                                 return;
                             safe->cancelPendingRoomRebuild();
                             safe->processor.disconnectFromServer();
                             safe->setSimpleRoomStatus({});
                             safe->updateState(true);
                         }});

    if (!processor.beginInPlaceRoomRebuild(info)) {
        cancelPendingRoomRebuild();
        updateSimpleRoom();
        setSimpleRoomStatus(TRANS("Failed to rebuild room: ") + TRANS("Could not reset the local connection"),
                            roomstatus::Severity::Error,
                            {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                 if (safe)
                                     safe->rebuildCurrentRoomInPlace();
                             }});
        return;
    }

    Timer::callAfterDelay(150, [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this), gen, info] {
        if (!safe || !safe->roomRebuildState.isCurrent(gen))
            return;
        safe->processor.connectAndJoinRoom(info);
    });
}

void SonobusAudioProcessorEditor::cancelPendingRoomRebuild()
{
    roomRebuildState.cancel();
    processor.cancelInPlaceRoomRebuild();
}

void SonobusAudioProcessorEditor::updateSimpleRoom()
{
    if (!roomHome)
        return;

    const bool joined = (currConnected && currGroup.isNotEmpty()) || roomRebuildState.active;
    const bool reconnecting = processor.isRetryingServerConnection();
    const auto activeGroup = currGroup.isNotEmpty() ? currGroup : rebuildingConnectionInfo.groupName;
    const auto& activeInfo = currGroup.isNotEmpty() ? currConnectionInfo : rebuildingConnectionInfo;
    roomHome->setRoom(joined);
    roomHome->create.setButtonText(reconnecting ? TRANS("Cancel reconnect") : TRANS("Create room"));
    roomHome->join.setEnabled(!roomJoinPending && !reconnecting);
    roomHome->create.setEnabled(!roomJoinPending || reconnecting);
    roomHome->lobby.setEnabled(!roomJoinPending && !reconnecting);
    roomHome->setHomeRecentButtonsEnabled(!roomJoinPending && !reconnecting);
    roomHome->rebuildRoom.setEnabled(!roomRebuildState.active && !roomJoinPending);
    if (joined && isSimpleRoomVisible()) {
        if (currConnected && currGroup.isNotEmpty())
            refreshSimpleRoomParticipants();
        else
            roomHome->updateParticipants(processor, 0, {});
    } else {
        roomHome->updateParticipants(processor, 0, {});
    }
    roomHome->defaultRoomTitleText = joined ? TRANS("Room") + " " + activeGroup : TRANS("SonoRoom");
    roomHome->lastRoomTitleRevision = processor.getRoomTitleRevision();
    roomHome->updateDisplayedRoomTitle();
    const auto server = RoomServerAddress::Address{activeInfo.serverHost, activeInfo.serverPort};
    const auto shareState = RoomInvite::buildRoomShareState(joined ? activeGroup : String(), activeInfo.groupPassword,
                                                            activeInfo.groupIsPublic, server);
    const bool showCopyLink = joined && shareState.linkWithPassword.isNotEmpty() && !pipActive;
    const bool showCopyCode = joined && shareState.shortInvite && !pipActive;
    const bool inviteVisibilityChanged =
        roomHome->copy.isVisible() != showCopyLink || roomHome->copyCode.isVisible() != showCopyCode;
    roomHome->copy.setVisible(showCopyLink);
    roomHome->copyCode.setVisible(showCopyCode);
    if (inviteVisibilityChanged)
        roomHome->resized();
    roomHome->shareableRoomCode = shareState.shareableCode;
    roomHome->shareableRoomLink = shareState.linkWithPassword;
    roomHome->shareableRoomLinkWithoutPassword = shareState.linkWithoutPassword;
    roomHome->shareableRoomHasPassword = shareState.hasPassword;
    String subtitleText;
    String maskedSubtitleText;
    if (joined && activeGroup.isNotEmpty()) {
        if (shareState.shortInvite) {
            subtitleText = roomHome->shareableRoomCode;
            maskedSubtitleText = String::fromUTF8(roomlivemode::maskedRoomCode().c_str());
        } else {
            subtitleText = activeGroup;
            const String sep = " " + String::fromUTF8("\xC2\xB7") + " ";
            String privacySuffix;
            if (shareState.isPublic)
                privacySuffix += sep + TRANS("Public");
            if (shareState.hasPassword)
                privacySuffix += sep + TRANS("Password protected");
            else if (!shareState.isPublic)
                privacySuffix += sep + TRANS("Private");
            subtitleText += privacySuffix;
            maskedSubtitleText = String::fromUTF8(roomlivemode::maskedRoomCode().c_str()) + privacySuffix;
        }
    }
    roomHome->roomLinkRawText = subtitleText;
    roomHome->roomLinkMaskedText = maskedSubtitleText;
    roomHome->refreshRoomLinkDisplay();
    const bool muted = processor.getValueTreeState().getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0;
    const auto muteText = muted ? TRANS("Unmute") : TRANS("Mute");
    roomHome->mute.setButtonText(muteText);
    roomHome->mute.setTitle(muteText);
    roomHome->mute.setTooltip(muteText);
    roomHome->mute.setIcon(muted ? RoomButton::Icon::micMuted : RoomButton::Icon::mic);
    roomHome->mute.setActiveDanger(muted);
    roomHome->controls.repaint();

    if (roomHome->isVisible())
        resized();
}

void SonobusAudioProcessorEditor::openLobbyDrawer(bool toggleIfOpen)
{
    if (!roomHome)
        return;

    if (roomHome->drawerKind == RoomSurface::DrawerKind::lobby) {
        if (toggleIfOpen) {
            roomHome->closeDrawer();
            return;
        }
        if (auto* existing = roomHome->getOpenLobbyView()) {
            existing->updateState();
            existing->grabInitialFocus();
        }
        return;
    }

    if (isSimpleRoomVisible()) {
        const auto homeServer = roomHome->getHomeServerInputValue().trim();
        if (homeServer.isNotEmpty())
            processor.setRoomServerAddress(homeServer);
        const auto homeName = roomHome->name.getText().trim();
        if (homeName.isNotEmpty())
            processor.setCurrentUsername(homeName);
    }
    currConnectionInfo.userName = processor.getCurrentUsername();

    auto view = std::make_unique<RoomLobbyView>(processor, currConnectionInfo);
    view->onConnectWithInfo = [this](const AooServerConnectionInfo& info, bool allowEmptyGroup,
                                     bool isLobbyRoomRequest) {
        cancelPendingRoomRebuild();
        performConnectWithInfo(info, allowEmptyGroup, false, isLobbyRoomRequest);
    };
    view->onLobbyRoomRequestChanged = [this](bool isLobby) { lobbyRoomRequest = isLobby; };
    view->onServerAddressChanged = [this](const String&) { updateSimpleRoomServerField(); };
    view->onUsernameChanged = [this](const String&) { updateSimpleRoomUsernameField(); };
    view->onRequestClose = [this] { closeLobbyDrawer(); };
    view->setUsernameFields(processor.getCurrentUsername());
    view->showTab(RoomLobbyView::Tab::publicLobby);
    roomHome->openLobbyDrawer(std::move(view), false);
}

void SonobusAudioProcessorEditor::closeLobbyDrawer()
{
    if (roomHome && roomHome->drawerKind == RoomSurface::DrawerKind::lobby)
        roomHome->closeDrawer();
}

RoomLobbyView* SonobusAudioProcessorEditor::getOpenLobbyView() const
{
    return roomHome ? roomHome->getOpenLobbyView() : nullptr;
}

void SonobusAudioProcessorEditor::openRoomAudioSettingsDrawer(std::unique_ptr<Component> selector)
{
    if (roomHome)
        roomHome->openAudioSettingsDrawer(std::move(selector));
}

void SonobusAudioProcessorEditor::setRoomHomeBounds(juce::Rectangle<int> bounds)
{
    if (roomHome)
        roomHome->setBounds(bounds);
}

void SonobusAudioProcessorEditor::showRoomChip(const String& text, roomstatus::Severity severity,
                                               roomstatus::Action action, bool preserveAcrossRoomExit)
{
    if (roomHome)
        roomHome->showChip(text, severity, std::move(action), preserveAcrossRoomExit);
}

bool SonobusAudioProcessorEditor::isPreservingRoomChipOnExit() const
{
    return roomHome && roomHome->isPreservingChipOnRoomExit();
}

String SonobusAudioProcessorEditor::roomShareText() const
{
    if (!roomHome)
        return {};
    return roomHome->shareableRoomLink.isNotEmpty() ? roomHome->shareableRoomLink : roomHome->shareableRoomCode;
}
