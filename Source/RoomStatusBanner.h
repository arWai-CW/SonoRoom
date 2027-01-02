// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <JuceHeader.h>

#include "RoomStatusAction.h"
#include "RoomStatusPolicy.h"
#include "RoomStyle.h"

#include <cmath>
#include <utility>

namespace roomstatus
{

struct StatusMessage {
    juce::String text;
    Severity severity = Severity::Info;
    Action action{};
};

inline juce::AccessibilityHandler::AnnouncementPriority announcementPriorityFor(Severity severity) noexcept
{
    return isHighPriorityAnnouncement(severity) ? juce::AccessibilityHandler::AnnouncementPriority::high
                                                : juce::AccessibilityHandler::AnnouncementPriority::medium;
}

// ---------------------------------------------------------------------------
// Severity-aware interactive status banner/pill for RoomSurface.
// - Info: compact neutral pill, auto-dismisses after 2600 ms.
// - Progress: persistent amber banner with optional Cancel action.
// - Warning: persistent amber banner with Dismiss and optional recovery action.
// - Error: persistent red banner with Dismiss and optional Retry/Rebuild action.
// Wraps long messages up to 3 lines within the active content width.
// ---------------------------------------------------------------------------
class RoomStatusBanner : public juce::Component
{
public:
    RoomStatusBanner()
    {
        setInterceptsMouseClicks(true, true);
        setWantsKeyboardFocus(false);
        setVisible(false);

        actionButton.onClick = [this] {
            if (auto cb = currentAction.callback)
                cb();
        };
        dismissButton.onClick = [this] { dismissIfAllowed(); };

        addChildComponent(actionButton);
        addChildComponent(dismissButton);
        refreshLocalizedText();
    }

    std::function<void()> onDismissed;

    void show(const StatusMessage& message, double nowMs, bool hiddenForPiP = false,
              bool preserveInfoOnRoomExit = false)
    {
        if (message.text.isEmpty()) {
            clear();
            return;
        }

        active = true;
        preserveInfoOnRoomExit_ = preserveInfoOnRoomExit;
        currentText = message.text;
        currentSeverity = message.severity;
        currentAction = message.action;
        shownAtMs = nowMs;
        pipHidden = hiddenForPiP;

        configureButtons();
        setVisible(!pipHidden);
        resized();
        repaint();

        juce::AccessibilityHandler::postAnnouncement(currentText, announcementPriorityFor(currentSeverity));
    }

    void clear()
    {
        if (!active && !isVisible())
            return;
        active = false;
        preserveInfoOnRoomExit_ = false;
        currentText.clear();
        currentSeverity = Severity::Info;
        currentAction = {};
        actionButton.setVisible(false);
        dismissButton.setVisible(false);
        setVisible(false);
        repaint();
    }

    void clearIfInfo()
    {
        if (active && !shouldPreserveOnRoomExit())
            clear();
    }

    bool shouldPreserveOnRoomExit() const noexcept
    {
        return active && (preserveInfoOnRoomExit_ || roomstatus::shouldPreserveOnRoomExit(currentSeverity));
    }

    void clearIfCleanDisconnect()
    {
        if (active && shouldClearOnCleanDisconnect(currentSeverity))
            clear();
    }

    bool dismissIfAllowed()
    {
        if (!active || !isDismissibleByUser(currentSeverity))
            return false;
        clear();
        if (onDismissed)
            onDismissed();
        return true;
    }

    bool tick(double nowMs)
    {
        if (!active)
            return false;
        if (shouldExpire(currentSeverity, nowMs - shownAtMs)) {
            clear();
            return true;
        }
        return false;
    }

    void setHiddenForPiP(bool hidden)
    {
        pipHidden = hidden;
        setVisible(active && !pipHidden);
    }

    void refreshLocalizedText()
    {
        dismissButton.setButtonText(TRANS("Dismiss"));
        dismissButton.setTitle(TRANS("Dismiss"));
        dismissButton.setTooltip(TRANS("Dismiss"));
        if (active) {
            resized();
            repaint();
        }
    }

    bool hasActiveStatus() const noexcept { return active; }
    Severity severity() const noexcept { return currentSeverity; }
    const juce::String& text() const noexcept { return currentText; }
    bool hasActionButton() const noexcept { return actionButton.isVisible(); }
    bool hasDismissButton() const noexcept { return dismissButton.isVisible(); }
    roomstyle::RoomButton& getActionButton() noexcept { return actionButton; }
    roomstyle::RoomButton& getDismissButton() noexcept { return dismissButton; }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.isKeyCode(juce::KeyPress::escapeKey) && dismissIfAllowed())
            return true;
        return false;
    }

    juce::Point<int> computePreferredSize(int maxWidth) const
    {
        const int clampedMaxW = juce::jmax(160, maxWidth);
        const auto font = messageFont();
        const float lineH = std::ceil(font.getHeight() * 1.25f);
        const int maxTextHeight = static_cast<int>(std::ceil(lineH * kMaxMessageLines));

        if (currentSeverity == Severity::Info && !hasActionButton() && !hasDismissButton()) {
            const int hPad = 16;
            const int vPad = 7;
            const int maxTextW = juce::jmax(80, clampedMaxW - hPad * 2);
            auto layout =
                buildTextLayout(currentText, font, static_cast<float>(maxTextW), juce::Justification::centred);
            const int numLines = juce::jlimit(1, kMaxMessageLines, layout.getNumLines());
            const int textW = juce::jmin(maxTextW, static_cast<int>(std::ceil(layout.getWidth())) + 4);
            const int textH = juce::jmin(maxTextHeight, juce::jmax(18, static_cast<int>(std::ceil(numLines * lineH))));
            const int w = juce::jmin(clampedMaxW, textW + hPad * 2);
            const int h = juce::jmax(30, textH + vPad * 2);
            return {w, h};
        }

        const int padLeft = 14;
        const int padRight = 10;
        const int padV = 9;
        const int dotZone = 18;
        const int buttonsW = computeButtonsRowWidth();
        const int textButtonsGap = buttonsW > 0 ? 12 : 0;

        const int sideBySideTextW = clampedMaxW - padLeft - padRight - dotZone - buttonsW - textButtonsGap;
        const bool stackButtons =
            buttonsW > 0 &&
            (sideBySideTextW < 150 ||
             (sideBySideTextW < 240 &&
              buildTextLayout(currentText, font, static_cast<float>(sideBySideTextW), juce::Justification::centredLeft)
                      .getNumLines() > kMaxMessageLines));

        if (!stackButtons) {
            const int availTextW = juce::jmax(80, sideBySideTextW);
            auto layout =
                buildTextLayout(currentText, font, static_cast<float>(availTextW), juce::Justification::centredLeft);
            const int numLines = juce::jlimit(1, kMaxMessageLines, layout.getNumLines());
            const int measuredW = juce::jmin(availTextW, static_cast<int>(std::ceil(layout.getWidth())) + 4);
            const int textH = juce::jmin(maxTextHeight, juce::jmax(20, static_cast<int>(std::ceil(numLines * lineH))));
            const int w = juce::jmin(clampedMaxW, padLeft + dotZone + measuredW + textButtonsGap + buttonsW + padRight);
            const int contentH = juce::jmax(kButtonHeight, textH);
            const int h = juce::jmax(38, contentH + padV * 2);
            return {w, h};
        }

        // Stacked layout for very narrow viewports / open drawer.
        const int availTextW = juce::jmax(80, clampedMaxW - padLeft - padRight - dotZone);
        auto layout =
            buildTextLayout(currentText, font, static_cast<float>(availTextW), juce::Justification::centredLeft);
        const int numLines = juce::jlimit(1, kMaxMessageLines, layout.getNumLines());
        const int measuredW = juce::jmin(availTextW, static_cast<int>(std::ceil(layout.getWidth())) + 4);
        const int textH = juce::jmin(maxTextHeight, juce::jmax(20, static_cast<int>(std::ceil(numLines * lineH))));
        const int innerW = juce::jmax(dotZone + measuredW, buttonsW);
        const int w = juce::jmin(clampedMaxW, padLeft + innerW + padRight);
        const int h = padV + textH + 8 + kButtonHeight + padV;
        return {w, h};
    }

    void resized() override
    {
        if (!active || getWidth() <= 0 || getHeight() <= 0)
            return;

        if (currentSeverity == Severity::Info && !hasActionButton() && !hasDismissButton()) {
            textBounds = getLocalBounds().reduced(14, 5);
            indicatorBounds = {};
            return;
        }

        const int padLeft = 14;
        const int padRight = 10;
        const int padV = 8;
        const int dotZone = 18;
        const int buttonsW = computeButtonsRowWidth();
        const int textButtonsGap = buttonsW > 0 ? 12 : 0;
        const int sideBySideTextW = getWidth() - padLeft - padRight - dotZone - buttonsW - textButtonsGap;
        const bool stackButtons =
            buttonsW > 0 &&
            (sideBySideTextW < 150 ||
             (sideBySideTextW < 240 && buildTextLayout(currentText, messageFont(), static_cast<float>(sideBySideTextW),
                                                       juce::Justification::centredLeft)
                                               .getNumLines() > kMaxMessageLines));

        auto area = getLocalBounds().reduced(0, padV);
        area.removeFromLeft(padLeft);
        area.removeFromRight(padRight);

        if (!stackButtons) {
            auto dotArea = area.removeFromLeft(dotZone);
            indicatorBounds =
                juce::Rectangle<float>(static_cast<float>(dotArea.getX()), dotArea.getCentreY() - 4.0f, 8.0f, 8.0f);

            if (buttonsW > 0) {
                auto btnArea = area.removeFromRight(buttonsW);
                area.removeFromRight(textButtonsGap);
                layoutButtonsInRow(btnArea);
            }
            textBounds = area;
        } else {
            auto btnRow = area.removeFromBottom(kButtonHeight);
            area.removeFromBottom(8);
            auto dotArea = area.removeFromLeft(dotZone);
            indicatorBounds = juce::Rectangle<float>(static_cast<float>(dotArea.getX()),
                                                     static_cast<float>(dotArea.getY()) + 5.0f, 8.0f, 8.0f);
            textBounds = area;
            layoutButtonsInRow(btnRow);
        }
    }

    void paint(juce::Graphics& g) override
    {
        if (!active || getWidth() <= 0 || getHeight() <= 0)
            return;

        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const bool isCompactPill = (currentSeverity == Severity::Info && !hasActionButton() && !hasDismissButton());
        const float radius = isCompactPill ? bounds.getHeight() * 0.5f : juce::jmin(14.0f, bounds.getHeight() * 0.5f);

        juce::Colour fill = roomstyle::surfaceHigh.withAlpha(0.95f);
        juce::Colour border = roomstyle::edge;
        juce::Colour accent = roomstyle::textSecondary;

        switch (currentSeverity) {
        case Severity::Info:
            fill = roomstyle::surfaceHigh.withAlpha(0.95f);
            border = roomstyle::edge;
            accent = roomstyle::textSecondary;
            break;
        case Severity::Progress:
        case Severity::Warning:
            fill = roomstyle::surfaceHigh.interpolatedWith(roomstyle::latencyWarn, 0.14f).withAlpha(0.97f);
            border = roomstyle::latencyWarn.withAlpha(0.72f);
            accent = roomstyle::latencyWarn;
            break;
        case Severity::Error:
            fill = roomstyle::surfaceHigh.interpolatedWith(roomstyle::redDestruct, 0.18f).withAlpha(0.97f);
            border = roomstyle::redDestruct.withAlpha(0.82f);
            accent = roomstyle::redDestruct;
            break;
        }

        roomstyle::drawSoftShadow(g, bounds, radius, 5.0f, {0.0f, 3.0f}, juce::Colour(0x66000000));
        g.setColour(fill);
        g.fillRoundedRectangle(bounds, radius);
        g.setColour(border);
        g.drawRoundedRectangle(bounds, radius, 1.0f);

        if (!indicatorBounds.isEmpty()) {
            g.setColour(accent);
            g.fillEllipse(indicatorBounds);
        }

        g.setColour(roomstyle::textPrimary);
        g.setFont(messageFont());
        const auto justification = isCompactPill ? juce::Justification::centred : juce::Justification::centredLeft;
        g.drawFittedText(currentText, textBounds, justification, kMaxMessageLines, 0.90f);
    }

private:
    static constexpr int kButtonHeight = 26;
    static constexpr int kButtonGap = 6;

    static juce::Font messageFont() { return roomstyle::roomFont(13.5f); }
    static juce::Font buttonFont() { return roomstyle::roomFont(14.0f, juce::Font::bold); }

    static juce::TextLayout buildTextLayout(const juce::String& text, const juce::Font& font, float maxWidth,
                                            juce::Justification justification)
    {
        juce::AttributedString attr;
        attr.append(text, font, roomstyle::textPrimary);
        attr.setJustification(justification);
        attr.setWordWrap(juce::AttributedString::WordWrap::byWord);
        juce::TextLayout layout;
        layout.createLayout(attr, juce::jmax(1.0f, maxWidth));
        return layout;
    }

    int buttonWidthFor(const juce::String& label, int minW) const
    {
        return juce::jmax(minW, juce::GlyphArrangement::getStringWidthInt(buttonFont(), label) + 22);
    }

    int computeButtonsRowWidth() const
    {
        int w = 0;
        if (actionButton.isVisible())
            w += buttonWidthFor(actionButton.getButtonText(), 62);
        if (dismissButton.isVisible()) {
            if (w > 0)
                w += kButtonGap;
            w += buttonWidthFor(dismissButton.getButtonText(), 68);
        }
        return w;
    }

    void layoutButtonsInRow(juce::Rectangle<int> row)
    {
        auto centredRow = row.withSizeKeepingCentre(row.getWidth(), juce::jmin(kButtonHeight, row.getHeight()));
        if (dismissButton.isVisible()) {
            const int dw = juce::jmin(centredRow.getWidth(), buttonWidthFor(dismissButton.getButtonText(), 68));
            dismissButton.setBounds(centredRow.removeFromRight(dw));
            if (actionButton.isVisible())
                centredRow.removeFromRight(kButtonGap);
        }
        if (actionButton.isVisible()) {
            const int aw = juce::jmin(centredRow.getWidth(), buttonWidthFor(actionButton.getButtonText(), 62));
            actionButton.setBounds(centredRow.removeFromRight(aw));
        }
    }

    void configureButtons()
    {
        const bool showAction = currentAction.isValid();
        const bool showDismiss = showsDismissButton(currentSeverity, showAction);

        actionButton.setVisible(showAction);
        if (showAction) {
            actionButton.setButtonText(currentAction.label);
            actionButton.setTitle(currentAction.label);
            actionButton.setTooltip(currentAction.label);
            actionButton.setActiveDanger(currentSeverity == Severity::Error);
            actionButton.setActiveWarning(currentSeverity == Severity::Warning ||
                                          currentSeverity == Severity::Progress);
        } else {
            actionButton.setActiveDanger(false);
            actionButton.setActiveWarning(false);
        }

        dismissButton.setVisible(showDismiss);
        dismissButton.setButtonText(TRANS("Dismiss"));
        dismissButton.setTitle(TRANS("Dismiss"));
        dismissButton.setTooltip(TRANS("Dismiss"));
        dismissButton.setActiveDanger(false);
        dismissButton.setActiveWarning(false);
    }

    roomstyle::RoomButton actionButton{roomstyle::RoomButton::Style::pill};
    roomstyle::RoomButton dismissButton{roomstyle::RoomButton::Style::ghost};

    bool active = false;
    bool preserveInfoOnRoomExit_ = false;
    bool pipHidden = false;
    juce::String currentText;
    Severity currentSeverity = Severity::Info;
    Action currentAction{};
    double shownAtMs = 0.0;
    juce::Rectangle<int> textBounds;
    juce::Rectangle<float> indicatorBounds;
};

} // namespace roomstatus
