#pragma once

#include "RoomDrawerLayout.h"
#include "RoomEffectPresets.h"
#include "RoomInsertHelpers.h"

namespace roompeerreceive
{
class Window final : public juce::DocumentWindow
{
public:
    explicit Window(const juce::String& title)
        : DocumentWindow(title, roomstyle::inkBg, closeButton)
    {
        setUsingNativeTitleBar(true);
        setAlwaysOnTop(true);
    }

    void closeButtonPressed() override { setVisible(false); }
};

class View final : public juce::Component, private juce::Timer
{
public:
    struct LayoutMetrics
    {
        static constexpr int pad = 12;
        static constexpr int scopeH = 22, gapAfterScope = 4;
        static constexpr int presetH = 28, gapAfterPreset = 6;
        static constexpr int slotH = 32, slotGap = 3;
        static constexpr int gapAfterSlots = 6;
        static constexpr int statusH = 20, gapAfterStatus = 4;
        static constexpr int pickerH = 136, gapAfterPicker = 4;
        static constexpr int scanH = 26, gapAfterScan = 4;
        static constexpr int buttonsH = 30, buttonRowGap = 4, gapAfterButtons = 4;
        static constexpr int detailH = 38;
    };

    static constexpr int baseHeightWithoutButtons =
        LayoutMetrics::pad * 2 + LayoutMetrics::scopeH + LayoutMetrics::gapAfterScope + LayoutMetrics::presetH +
        LayoutMetrics::gapAfterPreset + Insert::capacity * LayoutMetrics::slotH +
        (Insert::capacity - 1) * LayoutMetrics::slotGap + LayoutMetrics::gapAfterSlots + LayoutMetrics::statusH +
        LayoutMetrics::gapAfterStatus + LayoutMetrics::pickerH + LayoutMetrics::gapAfterPicker + LayoutMetrics::scanH +
        LayoutMetrics::gapAfterScan + LayoutMetrics::gapAfterButtons + LayoutMetrics::detailH;

    static constexpr int preferredHeight = baseHeightWithoutButtons + LayoutMetrics::buttonsH;

    static int preferredHeightForWidth(int viewWidth) noexcept
    {
        const int effectiveWidth = viewWidth > 0 ? viewWidth : 368;
        return roomdrawer::peerReceivePreferredHeight(
            roomdrawer::PeerReceiveHeightSpec{effectiveWidth, LayoutMetrics::pad, baseHeightWithoutButtons,
                                              LayoutMetrics::buttonsH, LayoutMetrics::buttonRowGap});
    }

    std::function<void(int)> onPreferredHeightChanged;

    static juce::String defaultReceiveScopeKey()
    {
        return juce::String::fromUTF8("Receive inserts \xC2\xB7 Local mix and stream only");
    }
    static juce::String masterScopeKey()
    {
        return juce::String::fromUTF8("Master inserts \xC2\xB7 Main output only (pre-fader)");
    }

    explicit View(std::weak_ptr<Insert> target, juce::String channelNameIn = {}, juce::String scopeKeyIn = {})
        : insert(std::move(target)),
          channelName(std::move(channelNameIn)),
          scopeKey(std::move(scopeKeyIn))
    {
        juce::addDefaultFormatsToManager(*formats);
        if (auto xml = juce::parseXML(roomplugins::cacheFile()))
            known.recreateFromXml(*xml);

        if (scopeKey.isEmpty())
            scopeKey = defaultReceiveScopeKey();
        scope.setText(TRANS(scopeKey),
                      juce::dontSendNotification);
        scope.setFont(roomstyle::roomFont(12.5f, juce::Font::bold));
        scope.setColour(juce::Label::textColourId, roomstyle::textSecondary);

        status.setFont(roomstyle::roomFont(12.0f));
        status.setColour(juce::Label::textColourId, roomstyle::textSecondary);

        detail.setFont(roomstyle::roomFont(11.5f));
        detail.setColour(juce::Label::textColourId, roomstyle::textMuted);

        presetBox.setTextWhenNothingSelected(TRANS("Channel effect presets..."));
        presetBox.setTextWhenNoChoicesAvailable(TRANS("No saved presets"));
        presetBox.onChange = [this] { refresh(); };
        loadPresetButton.setButtonText(TRANS("Load"));
        savePresetButton.setButtonText(TRANS("Save"));
        deletePresetButton.setButtonText(TRANS("Delete"));
        loadPresetButton.onClick = [this] { loadSelectedPreset(); };
        savePresetButton.onClick = [this] { saveCurrentPreset(); };
        deletePresetButton.onClick = [this] { deleteSelectedPreset(); };

        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Edit"));
        edit.setTooltip(TRANS("Open Plugin UI"));
        remove.setButtonText(TRANS("Remove"));
        remove.setTooltip(TRANS("Remove Plugin"));
        up.setButtonText(TRANS("Move up"));
        down.setButtonText(TRANS("Move down"));
        bypass.setButtonText(TRANS("Bypass"));
        bypass.setColour(juce::ToggleButton::textColourId, roomstyle::textSecondary);

        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Insert"));
        picker.setPickerEnabled(false);

        scan.onClick = [this] { startScan(); };
        picker.onActivate = [this](const juce::PluginDescription& desc) { loadPlugin(desc); };
        edit.onClick = [this] { openEditor(); };
        remove.onClick = [this] { removePluginAt(selectedSlot()); };
        bypass.onClick = [this] {
            if (auto slot = insert.lock())
                slot->setBypassed(selectedSlot(), bypass.getToggleState());
            refresh();
        };
        up.onClick = [this] { moveSlot(-1); };
        down.onClick = [this] { moveSlot(1); };

        for (int i = 0; i < Insert::capacity; ++i) {
            rows[i].slotIndex = i;
            rows[i].onOpen = [this, i] {
                selectedIndex = i;
                openEditorFor(i);
                refresh();
            };
            rows[i].onSelectEmpty = [this, i] {
                selectedIndex = i;
                refresh();
                picker.focusSearch();
            };
            rows[i].onToggleBypass = [this, i] {
                if (auto slot = insert.lock()) {
                    const auto chain = slot->getSlots();
                    if (chain[i].plugin)
                        slot->setBypassed(i, !chain[i].bypassed);
                }
                refresh();
            };
            rows[i].onRemove = [this, i] { removePluginAt(i); };
            rows[i].onReorder = [this, i](int direction) {
                selectedIndex = i;
                moveSlot(direction);
            };
            rows[i].onContextMenu = [this, i](juce::Point<int> screenPos) {
                selectedIndex = i;
                refresh();
                showSlotContextMenu(i, screenPos);
            };
            addAndMakeVisible(rows[i]);
        }

        setLookAndFeel(&lookAndFeel);
        for (auto* control : std::initializer_list<juce::Component*>{
                &scope, &presetBox, &loadPresetButton, &savePresetButton, &deletePresetButton,
                &status, &detail, &scan, &picker, &bypass, &edit, &remove, &up, &down })
            addAndMakeVisible(control);
        addChildComponent(scanProgressBar);
        scanProgressBar.setPercentageDisplay(false);

        refreshPresets();
        refreshChoices();
        refresh();
        // Only provide a default size when the view is not yet embedded in a
        // parent layout (e.g. a floating window). When hosted inside the room
        // surface's SideDrawer the parent assigns the bounds, so the view
        // must not fight that layout by resizing itself.
        if (getWidth() == 0 || getHeight() == 0)
            setSize(368, preferredHeight);
        startTimerHz(5);
    }

    ~View() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    // Re-applies every static localized string after a live language change.
    // Dynamic, state-dependent strings (row labels, status, detail) are
    // refreshed continuously by refresh().
    void refreshLocalizedText()
    {
        scope.setText(TRANS(scopeKey),
                      juce::dontSendNotification);
        presetBox.setTextWhenNothingSelected(TRANS("Channel effect presets..."));
        presetBox.setTextWhenNoChoicesAvailable(TRANS("No saved presets"));
        loadPresetButton.setButtonText(TRANS("Load"));
        savePresetButton.setButtonText(TRANS("Save"));
        deletePresetButton.setButtonText(TRANS("Delete"));
        scan.setButtonText(TRANS("Scan installed plugins"));
        edit.setButtonText(TRANS("Edit"));
        edit.setTooltip(TRANS("Open Plugin UI"));
        remove.setButtonText(TRANS("Remove"));
        remove.setTooltip(TRANS("Remove Plugin"));
        up.setButtonText(TRANS("Move up"));
        down.setButtonText(TRANS("Move down"));
        bypass.setButtonText(TRANS("Bypass"));
        picker.setPlaceholder(TRANS("Filter plugins..."));
        picker.setEmptyText(TRANS("No compatible plugins found."));
        picker.setActionButtonText(TRANS("Insert"));
        refresh();
    }

    bool matches(const std::weak_ptr<Insert>& target) const
    {
        return !insert.owner_before(target) && !target.owner_before(insert);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::inkBg);
    }

    void resized() override
    {
        using M = LayoutMetrics;
        auto area = getLocalBounds().reduced(M::pad);

        scope.setBounds(area.removeFromTop(M::scopeH));
        area.removeFromTop(M::gapAfterScope);

        auto presetRow = area.removeFromTop(M::presetH);
        const int presetBtnW = area.getWidth() < 280 ? 44 : 52;
        deletePresetButton.setBounds(presetRow.removeFromRight(presetBtnW + 4).reduced(2, 1));
        savePresetButton.setBounds(presetRow.removeFromRight(presetBtnW).reduced(2, 1));
        loadPresetButton.setBounds(presetRow.removeFromRight(presetBtnW).reduced(2, 1));
        presetBox.setBounds(presetRow.reduced(0, 1));
        area.removeFromTop(M::gapAfterPreset);

        for (int i = 0; i < Insert::capacity; ++i) {
            rows[i].setBounds(area.removeFromTop(M::slotH));
            if (i + 1 < Insert::capacity)
                area.removeFromTop(M::slotGap);
        }
        area.removeFromTop(M::gapAfterSlots);

        status.setBounds(area.removeFromTop(M::statusH));
        area.removeFromTop(M::gapAfterStatus);

        picker.setBounds(area.removeFromTop(M::pickerH));
        area.removeFromTop(M::gapAfterPicker);

        scan.setBounds(area.removeFromTop(M::scanH));
        area.removeFromTop(M::gapAfterScan);

        const auto buttonLayout = roomdrawer::computePeerActionButtonWidths(area.getWidth());
        if (buttonLayout.wrapped) {
            auto row1 = area.removeFromTop(M::buttonsH);
            bypass.setBounds(row1.removeFromLeft(buttonLayout.widths[0]));
            edit.setBounds(row1.removeFromLeft(buttonLayout.widths[1]).reduced(2, 2));
            remove.setBounds(row1.reduced(2, 2));
            area.removeFromTop(M::buttonRowGap);

            auto row2 = area.removeFromTop(M::buttonsH);
            up.setBounds(row2.removeFromLeft(buttonLayout.widths[3]).reduced(2, 2));
            down.setBounds(row2.reduced(2, 2));
        } else {
            auto buttons = area.removeFromTop(M::buttonsH);
            bypass.setBounds(buttons.removeFromLeft(buttonLayout.widths[0]));
            edit.setBounds(buttons.removeFromLeft(buttonLayout.widths[1]).reduced(2, 2));
            remove.setBounds(buttons.removeFromLeft(buttonLayout.widths[2]).reduced(2, 2));
            up.setBounds(buttons.removeFromLeft(buttonLayout.widths[3]).reduced(2, 2));
            down.setBounds(buttons.reduced(2, 2));
        }
        area.removeFromTop(M::gapAfterButtons);

        auto detailRow = area.removeFromTop(M::detailH);
        if (scanProgressBar.isVisible()) {
            detail.setBounds(detailRow.removeFromTop(20));
            scanProgressBar.setBounds(detailRow.removeFromTop(12).reduced(2, 0));
        } else {
            detail.setBounds(detailRow);
        }

        if (getWidth() > 0 && onPreferredHeightChanged) {
            const int prefH = preferredHeightForWidth(getWidth());
            if (prefH != lastReportedPreferredHeight) {
                lastReportedPreferredHeight = prefH;
                onPreferredHeightChanged(prefH);
            }
        }
    }

private:
    class PowerButton final : public juce::Button
    {
    public:
        PowerButton() : juce::Button("power")
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void setBypassedState(bool isBypassed)
        {
            if (bypassed != isBypassed) {
                bypassed = isBypassed;
                repaint();
            }
        }

        void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(2.0f);
            const float alpha = isEnabled() ? 1.0f : 0.4f;
            if (shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown) {
                g.setColour((bypassed ? roomstyle::textMuted : roomstyle::greenSpeak)
                                .withAlpha(shouldDrawButtonAsDown ? 0.28f : 0.16f));
                g.fillRoundedRectangle(bounds, 4.0f);
            }

            const auto colour = (bypassed ? roomstyle::textMuted : roomstyle::greenSpeak)
                                    .withMultipliedAlpha(alpha);
            g.setColour(colour);

            const auto cx = bounds.getCentreX();
            const auto cy = bounds.getCentreY();
            const float r = juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.30f;

            juce::Path arc;
            arc.addCentredArc(cx, cy + 0.5f, r, r, 0.0f, 0.55f, juce::MathConstants<float>::twoPi - 0.55f, true);
            g.strokePath(arc, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.drawLine(cx, cy - r - 1.0f, cx, cy - 0.3f, 1.6f);
            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(roomstyle::focusRing.withMultipliedAlpha(alpha));
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 4.0f, 2.0f);
            }
        }

    private:
        bool bypassed = false;
    };

    class RemoveButton final : public juce::Button
    {
    public:
        RemoveButton() : juce::Button("remove")
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(2.0f);
            const float alpha = isEnabled() ? 1.0f : 0.4f;
            if (shouldDrawButtonAsHighlighted || shouldDrawButtonAsDown) {
                g.setColour(roomstyle::redDestruct.withAlpha(shouldDrawButtonAsDown ? 0.30f : 0.18f));
                g.fillRoundedRectangle(bounds, 4.0f);
            }

            g.setColour((shouldDrawButtonAsHighlighted ? roomstyle::redMutedText : roomstyle::textMuted)
                            .withMultipliedAlpha(alpha));
            const auto c = bounds.getCentre();
            const float d = 3.5f;
            g.drawLine(c.x - d, c.y - d, c.x + d, c.y + d, 1.5f);
            g.drawLine(c.x + d, c.y - d, c.x - d, c.y + d, 1.5f);
            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(roomstyle::focusRing.withMultipliedAlpha(alpha));
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 4.0f, 2.0f);
            }
        }
    };

    class SlotRow final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        int slotIndex = 0;
        std::function<void()> onOpen;
        std::function<void()> onSelectEmpty;
        std::function<void()> onToggleBypass;
        std::function<void()> onRemove;
        std::function<void(int)> onReorder;
        std::function<void(juce::Point<int>)> onContextMenu;

        SlotRow()
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            powerButton.onClick = [this] {
                if (onToggleBypass)
                    onToggleBypass();
            };
            removeButton.onClick = [this] {
                if (onRemove)
                    onRemove();
            };
            addChildComponent(powerButton);
            addChildComponent(removeButton);
            setRepaintsOnMouseActivity(true);
        }

        void update(bool isOccupied,
                    bool isBypassed,
                    bool isInactive,
                    bool isSelected,
                    bool isEditorOpen,
                    bool isEnabledState,
                    const juce::String& nameText,
                    const juce::String& latencyStr,
                    int latencyTierIn,
                    const juce::String& suffixStr,
                    const juce::String& tooltipStr)
        {
            const bool changed = occupied != isOccupied
                || bypassed != isBypassed
                || inactive != isInactive
                || selected != isSelected
                || editorOpen != isEditorOpen
                || pluginName != nameText
                || latencyText != latencyStr
                || latencyTier != latencyTierIn
                || statusSuffix != suffixStr;

            occupied = isOccupied;
            bypassed = isBypassed;
            inactive = isInactive;
            selected = isSelected;
            editorOpen = isEditorOpen;
            pluginName = nameText;
            latencyText = latencyStr;
            latencyTier = latencyTierIn;
            statusSuffix = suffixStr;

            setEnabled(isEnabledState);
            const auto slotLabel = juce::String(slotIndex + 1) + ". " + (isOccupied ? nameText : TRANS("Empty"));
            setTitle(slotLabel);
            setDescription(tooltipStr);
            powerButton.setVisible(occupied);
            powerButton.setBypassedState(bypassed);
            powerButton.setTooltip(bypassed ? TRANS("Enable plugin") : TRANS("Bypass plugin"));
            powerButton.setTitle(bypassed ? TRANS("Enable plugin") : TRANS("Bypass plugin"));
            powerButton.setDescription(slotLabel);
            removeButton.setVisible(occupied);
            removeButton.setTooltip(TRANS("Remove Plugin"));
            removeButton.setTitle(TRANS("Remove Plugin"));
            removeButton.setDescription(slotLabel);

            setMouseCursor(isEnabledState ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

            if (lastTooltip != tooltipStr) {
                lastTooltip = tooltipStr;
                setTooltip(tooltipStr);
            }

            if (changed) {
                resized();
                repaint();
            }
        }

        void resized() override
        {
            auto bounds = getLocalBounds();
            if (occupied) {
                powerButton.setBounds(bounds.removeFromLeft(30).withSizeKeepingCentre(24, 24));
                removeButton.setBounds(bounds.removeFromRight(30).withSizeKeepingCentre(24, 24));
            } else {
                powerButton.setBounds({});
                removeButton.setBounds({});
            }
        }

        bool keyPressed(const juce::KeyPress& key) override
        {
            if (!isEnabled())
                return false;
            const int code = key.getKeyCode();
            const bool alt = key.getModifiers().isAltDown();
            if (code == juce::KeyPress::returnKey || code == juce::KeyPress::spaceKey) {
                if (occupied) {
                    if (onOpen)
                        onOpen();
                } else if (onSelectEmpty) {
                    onSelectEmpty();
                }
                return true;
            }
            if (code == 'B' || code == 'b') {
                if (occupied && onToggleBypass) {
                    onToggleBypass();
                    return true;
                }
            }
            if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) {
                if (occupied && onRemove) {
                    onRemove();
                    return true;
                }
            }
            if (alt && (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey)) {
                if (occupied && onReorder) {
                    onReorder(code == juce::KeyPress::upKey ? -1 : 1);
                    return true;
                }
            }
            return false;
        }

        void mouseEnter(const juce::MouseEvent&) override
        {
            hovered = true;
            repaint();
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            hovered = false;
            repaint();
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (!isEnabled())
                return;
            if (e.mods.isPopupMenu()) {
                if (occupied && onContextMenu)
                    onContextMenu(e.getScreenPosition());
                return;
            }
            if (occupied) {
                if (e.mods.isAltDown()) {
                    if (onToggleBypass)
                        onToggleBypass();
                } else if (onOpen) {
                    onOpen();
                }
            } else if (onSelectEmpty) {
                onSelectEmpty();
            }
        }

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            const float alpha = isEnabled() ? 1.0f : 0.45f;

            if (selected)
                g.setColour(roomstyle::violetDeep.withAlpha(0.28f));
            else if (hovered && isEnabled())
                g.setColour(roomstyle::surfaceHigh);
            else
                g.setColour(occupied ? roomstyle::surface : roomstyle::surface.withAlpha(0.55f));
            g.fillRoundedRectangle(bounds, 4.0f);

            g.setColour(selected ? roomstyle::violetAccent : roomstyle::edgeControl);
            g.drawRoundedRectangle(bounds, 4.0f, selected ? 1.25f : 1.0f);

            const bool latencyActive = latencyTier > 0 && !bypassed;
            const auto latencyAccent = latencyTier >= 2 ? roomstyle::latencyHigh : roomstyle::latencyWarn;
            if (latencyActive) {
                g.setColour(latencyAccent.withMultipliedAlpha(alpha));
                g.fillRoundedRectangle(bounds.getX() + 1.0f, bounds.getY() + 3.0f, 3.0f, bounds.getHeight() - 6.0f, 1.5f);
            }
            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(roomstyle::focusRing.withMultipliedAlpha(alpha));
                g.drawRoundedRectangle(bounds.reduced(1.0f), 4.0f, 2.0f);
            }

            auto textArea = getLocalBounds().reduced(0, 1);
            if (occupied) {
                textArea.removeFromLeft(30);
                textArea.removeFromRight(30);
            } else {
                textArea.removeFromLeft(8);
                textArea.removeFromRight(8);
            }

            const auto indexStr = juce::String(slotIndex + 1) + ". ";
            const auto indexFont = roomstyle::roomFont(11.5f, juce::Font::plain);
            const int indexW = juce::GlyphArrangement::getStringWidthInt(indexFont, indexStr) + 2;
            g.setFont(indexFont);
            g.setColour((selected ? roomstyle::violetAccent : roomstyle::textMuted).withMultipliedAlpha(alpha));
            g.drawText(indexStr, textArea.removeFromLeft(indexW), juce::Justification::centredLeft, false);

            if (!occupied) {
                g.setFont(roomstyle::roomFont(12.0f));
                g.setColour(roomstyle::textMuted.withMultipliedAlpha(alpha));
                g.drawText(TRANS("Empty"), textArea, juce::Justification::centredLeft, true);
                return;
            }

            juce::String rightText = latencyText;
            if (statusSuffix.isNotEmpty())
                rightText += statusSuffix;
            const auto rightFont = roomstyle::roomFont(10.5f, latencyActive ? juce::Font::bold : juce::Font::plain);
            const int rightW = rightText.isNotEmpty()
                                   ? juce::jmin(juce::GlyphArrangement::getStringWidthInt(rightFont, rightText) +
                                                    (latencyActive ? 26 : 6),
                                                textArea.getWidth() / 2)
                                   : 0;
            auto rightArea = textArea.removeFromRight(rightW);

            if (editorOpen && textArea.getWidth() > 14) {
                auto dotArea = textArea.removeFromRight(10);
                g.setColour(roomstyle::violetAccent.withMultipliedAlpha(alpha));
                g.fillEllipse(dotArea.withSizeKeepingCentre(5, 5).toFloat());
            }

            const auto nameFont = roomstyle::roomFont(12.0f, selected ? juce::Font::bold : juce::Font::plain);
            g.setFont(nameFont);
            const auto nameColour = (bypassed ? roomstyle::textMuted
                                              : inactive ? roomstyle::textSecondary
                                              : roomstyle::textPrimary).withMultipliedAlpha(alpha);
            g.setColour(nameColour);
            g.drawText(pluginName, textArea, juce::Justification::centredLeft, true);

            if (bypassed && pluginName.isNotEmpty() && textArea.getWidth() > 0) {
                const int drawnW =
                    juce::jmin(juce::GlyphArrangement::getStringWidthInt(nameFont, pluginName), textArea.getWidth());
                const float midY = textArea.toFloat().getCentreY() + 0.5f;
                g.setColour(roomstyle::textMuted.withMultipliedAlpha(alpha * 0.9f));
                g.drawHorizontalLine(juce::roundToInt(midY),
                                     textArea.toFloat().getX(),
                                     textArea.toFloat().getX() + (float)drawnW);
            }

            if (rightW > 0) {
                if (latencyActive) {
                    const float pillH = 18.0f;
                    auto pill = rightArea.toFloat().withSizeKeepingCentre((float)rightW, pillH);
                    g.setColour(latencyAccent.withMultipliedAlpha(alpha));
                    g.fillRoundedRectangle(pill, pillH * 0.5f);
                    // Non-colour tier cue: clock for tier 1, warning triangle for tier 2.
                    const float ix = pill.getX() + 9.0f;
                    const float iy = pill.getCentreY();
                    g.setColour(roomstyle::latencyBadgeText.withMultipliedAlpha(alpha));
                    if (latencyTier >= 2) {
                        juce::Path tri;
                        tri.addTriangle(ix, iy - 4.5f, ix - 4.5f, iy + 3.5f, ix + 4.5f, iy + 3.5f);
                        g.strokePath(tri, juce::PathStrokeType(1.2f));
                        g.drawLine(ix, iy - 2.0f, ix, iy + 0.8f, 1.2f);
                        g.fillEllipse(ix - 0.7f, iy + 1.6f, 1.4f, 1.4f);
                    } else {
                        g.drawEllipse(ix - 4.0f, iy - 4.0f, 8.0f, 8.0f, 1.2f);
                        g.drawLine(ix, iy, ix, iy - 2.4f, 1.2f);
                        g.drawLine(ix, iy, ix + 2.0f, iy + 0.6f, 1.2f);
                    }
                    g.setFont(rightFont);
                    auto pillText = pill.withTrimmedLeft(17.0f).withTrimmedRight(4.0f);
                    g.drawText(latencyText, pillText.toNearestInt(), juce::Justification::centredLeft, false);
                } else {
                    g.setFont(rightFont);
                    g.setColour((inactive && !bypassed ? roomstyle::redMutedText.withAlpha(0.8f)
                                                       : roomstyle::textMuted).withMultipliedAlpha(alpha));
                    g.drawText(rightText, rightArea, juce::Justification::centredRight, true);
                }
            }
        }

    private:
        PowerButton powerButton;
        RemoveButton removeButton;
        bool occupied = false;
        bool bypassed = false;
        bool inactive = false;
        bool selected = false;
        bool editorOpen = false;
        bool hovered = false;
        juce::String pluginName;
        juce::String latencyText;
        int latencyTier = 0;
        juce::String statusSuffix;
        juce::String lastTooltip;
    };

    struct PresetLoadBatch
    {
        struct LoadedSlot
        {
            std::unique_ptr<juce::AudioPluginInstance> plugin;
            juce::MemoryBlock state;
            bool bypassed = false;
        };
        roomeffectpresets::ChainPreset preset;
        Insert::Playback playback;
        std::vector<LoadedSlot> loaded;
        juce::StringArray failedNames;
    };

    const roomeffectpresets::PresetEntry* selectedPresetEntry() const
    {
        const int id = presetBox.getSelectedId();
        if (id > 0 && id <= (int)presets.size())
            return &presets[(size_t)(id - 1)];
        return nullptr;
    }

    void refreshPresets(const juce::String& selectName = {})
    {
        juce::String wanted = selectName;
        if (wanted.isEmpty())
            if (const auto* current = selectedPresetEntry())
                wanted = current->name;

        presets = roomeffectpresets::listPresets();
        presetBox.clear(juce::dontSendNotification);
        int selectedId = 0;
        for (int i = 0; i < (int)presets.size(); ++i) {
            presetBox.addItem(presets[(size_t)i].name, i + 1);
            if (wanted.isNotEmpty() && presets[(size_t)i].name.equalsIgnoreCase(wanted))
                selectedId = i + 1;
        }
        presetBox.setSelectedId(selectedId, juce::dontSendNotification);
    }

    void saveCurrentPreset()
    {
        auto slot = insert.lock();
        if (!slot)
            return;
        juce::String initialName;
        if (const auto* current = selectedPresetEntry())
            initialName = current->name;

        auto* alert = new juce::AlertWindow(TRANS("Save Channel Effect Preset"),
                                            TRANS("Enter a name for this effect chain:"),
                                            juce::MessageBoxIconType::NoIcon);
        alert->addTextEditor("presetName", initialName, TRANS("Preset name:"));
        alert->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        juce::Component::SafePointer<View> safe(this);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safe, alert](int result) {
            if (result != 1 || !safe)
                return;
            const auto name = alert->getTextEditorContents("presetName").trim();
            if (name.isEmpty())
                return;
            auto target = safe->insert.lock();
            if (!target)
                return;
            auto preset = roomeffectpresets::captureInsert(*target, name);
            if (preset.slots.empty())
                return;
            if (roomeffectpresets::savePreset(preset)) {
                safe->refreshPresets(name);
                safe->detail.setText(TRANS("Saved preset:") + " " + name, juce::dontSendNotification);
            } else {
                safe->detail.setText(TRANS("Could not save preset."), juce::dontSendNotification);
            }
            safe->refresh();
        }), true);
    }

    void loadSelectedPreset()
    {
        auto slot = insert.lock();
        const auto* entry = selectedPresetEntry();
        if (!slot || !entry)
            return;
        const auto playback = slot->getPlayback();
        if (playback.rate <= 0 || playback.blockSize <= 0)
            return;
        auto loadedPreset = roomeffectpresets::loadPreset(entry->file);
        if (!loadedPreset || loadedPreset->slots.empty()) {
            detail.setText(TRANS("Could not load preset."), juce::dontSendNotification);
            refresh();
            return;
        }
        loading = true;
        detail.setText(TRANS(juce::String::fromUTF8("Loading preset\xE2\x80\xA6")), juce::dontSendNotification);
        refresh();

        auto batch = std::make_shared<PresetLoadBatch>();
        batch->preset = std::move(*loadedPreset);
        batch->playback = playback;
        loadNextPresetSlot(std::move(batch), 0);
    }

    void loadNextPresetSlot(std::shared_ptr<PresetLoadBatch> batch, size_t index)
    {
        if (index >= batch->preset.slots.size()) {
            loading = false;
            auto target = insert.lock();
            if (!target) {
                refresh();
                return;
            }
            if (batch->loaded.empty()) {
                detail.setText(TRANS("Could not load any plugins from preset."), juce::dontSendNotification);
                refresh();
                return;
            }
            editorManager->closeForInsert(insert);
            target->clear();
            int outIndex = 0;
            int installed = 0;
            for (auto& item : batch->loaded) {
                if (outIndex >= Insert::capacity)
                    break;
                if (target->install(outIndex, std::move(item.plugin), item.bypassed, &item.state)) {
                    ++outIndex;
                    ++installed;
                }
            }
            if (!batch->failedNames.isEmpty()) {
                detail.setText(TRANS("Preset loaded with missing plugins:") + " " + batch->failedNames.joinIntoString(", "),
                               juce::dontSendNotification);
            } else if (installed > 0) {
                detail.setText(TRANS("Loaded preset:") + " " + batch->preset.name, juce::dontSendNotification);
            } else {
                detail.setText(TRANS(juce::String::fromUTF8("The effect must support this participant\xE2\x80\x99s mono or stereo layout.")),
                               juce::dontSendNotification);
            }
            refresh();
            return;
        }

        const auto& snap = batch->preset.slots[index];
        juce::Component::SafePointer<View> safe(this);
        formats->createPluginInstanceAsync(snap.description, batch->playback.rate, batch->playback.blockSize,
            [safe, manager = formats, batch, index](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String&) {
                juce::ignoreUnused(manager);
                if (!safe)
                    return;
                const auto& item = batch->preset.slots[index];
                if (plugin) {
                    batch->loaded.push_back({ std::move(plugin), item.state, item.bypassed });
                } else {
                    batch->failedNames.add(item.description.name.isNotEmpty()
                                               ? item.description.name
                                               : item.description.fileOrIdentifier);
                }
                safe->loadNextPresetSlot(batch, index + 1);
            });
    }

    void deleteSelectedPreset()
    {
        const auto* entry = selectedPresetEntry();
        if (!entry)
            return;
        const auto name = entry->name;
        if (roomeffectpresets::deletePreset(entry->file)) {
            refreshPresets();
            detail.setText(TRANS("Deleted preset:") + " " + name, juce::dontSendNotification);
        } else {
            detail.setText(TRANS("Could not delete preset."), juce::dontSendNotification);
        }
        refresh();
    }

    int selectedSlot() const { return selectedIndex; }

    void moveSlot(int direction)
    {
        const int from = selectedSlot(), to = from + direction;
        moveSlotFromTo(from, to);
    }

    void moveSlotFromTo(int from, int to)
    {
        if (auto slot = insert.lock(); slot && juce::isPositiveAndBelow(to, Insert::capacity)) {
            slot->move(from, to);
            selectedIndex = to;
        }
        refresh();
    }

    void removePluginAt(int index)
    {
        if (auto slot = insert.lock()) {
            if (auto plugin = slot->getPlugin(index))
                editorManager->closeFor(plugin.get());
            slot->remove(index);
        }
        detail.setText({}, juce::dontSendNotification);
        refresh();
    }

    void showSlotContextMenu(int index, juce::Point<int> screenPos)
    {
        auto slot = insert.lock();
        if (!slot)
            return;
        const auto chain = slot->getSlots();
        if (!juce::isPositiveAndBelow(index, Insert::capacity) || !chain[index].plugin)
            return;

        int count = 0;
        for (const auto& item : chain)
            if (item.plugin)
                ++count;

        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Open Plugin UI"), !loading);
        menu.addItem(2, TRANS("Bypass"), !loading, chain[index].bypassed);
        menu.addSeparator();
        menu.addItem(3, TRANS("Move Up"), !loading && index > 0);
        menu.addItem(4, TRANS("Move Down"), !loading && index + 1 < count);
        menu.addSeparator();
        menu.addItem(5, TRANS("Remove Plugin"), !loading);

        juce::Component::SafePointer<View> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, index](int result) {
                if (!safe)
                    return;
                auto locked = safe->insert.lock();
                if (!locked)
                    return;
                switch (result) {
                    case 1:
                        safe->openEditorFor(index);
                        break;
                    case 2: {
                        const auto slots = locked->getSlots();
                        if (juce::isPositiveAndBelow(index, Insert::capacity) && slots[index].plugin)
                            locked->setBypassed(index, !slots[index].bypassed);
                        break;
                    }
                    case 3:
                        safe->moveSlotFromTo(index, index - 1);
                        return;
                    case 4:
                        safe->moveSlotFromTo(index, index + 1);
                        return;
                    case 5:
                        safe->removePluginAt(index);
                        return;
                    default:
                        return;
                }
                safe->refresh();
            });
    }

    void refreshChoices()
    {
        roomplugins::removeMissingTypes(known, *formats);
        known.sort(juce::KnownPluginList::sortAlphabetically, true);
        descriptions.clear();
        for (const auto& desc : known.getTypes()) {
            if (!desc.isInstrument && (desc.pluginFormatName == "VST3" || desc.pluginFormatName == "AudioUnit"))
                descriptions.add(desc);
        }
        picker.setPlugins(descriptions);
    }

    void showScanProgress(const roomplugins::Progress& progress)
    {
        scanProgress = progress.fraction;
        detail.setText(progress.name.isEmpty() ? TRANS("Finding installed plugins...")
                                               : TRANS("Scanning: ") + progress.name,
                       juce::dontSendNotification);
    }

    void finishScan(const juce::String& message)
    {
        scanController.stop();
        scanProgress = -1.0;
        scanProgressBar.setVisible(false);
        detail.setText(message, juce::dontSendNotification);
        resized();
    }

    void startScan()
    {
        if (!scanController.start(known, *formats)) {
            finishScan(TRANS("Could not start the plugin scan."));
            refresh();
            return;
        }
        showScanProgress({});
        scanProgressBar.setVisible(true);
        resized();
        refresh();
    }

    void timerCallback() override
    {
        if (scanController.isScanning()) {
            if (insert.expired()) {
                finishScan({});
            } else {
                const auto state =
                    scanController.step(known, *formats, [this](const auto& progress) { showScanProgress(progress); });
                if (state == roomplugins::ScanController::StepState::succeeded) {
                    refreshChoices();
                    if (auto cache = known.createXml()) {
                        cache->deleteAllChildElementsWithTagName("BLACKLISTED");
                        cache->writeTo(roomplugins::cacheFile());
                    }
                    finishScan(descriptions.isEmpty() ? TRANS("No compatible plugins found.") : juce::String());
                } else if (state == roomplugins::ScanController::StepState::failed) {
                    finishScan(TRANS("Plugin scan did not finish. Scan again to skip the failing plugin."));
                }
            }
        }
        refresh();
    }

    void loadPlugin(const juce::PluginDescription& description)
    {
        auto slot = insert.lock();
        if (!slot)
            return;
        const auto playback = slot->getPlayback();
        if (playback.rate <= 0 || playback.blockSize <= 0)
            return;
        loading = true;
        const int index = selectedSlot();
        const auto expected = slot->getPlugin(index);
        detail.setText(TRANS(juce::String::fromUTF8("Loading plugin\xE2\x80\xA6")), juce::dontSendNotification);
        refresh();
        juce::Component::SafePointer<View> safe(this);
        formats->createPluginInstanceAsync(description, playback.rate, playback.blockSize,
            [safe, manager = formats, index, expected](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String& error) {
                juce::ignoreUnused(manager);
                if (!safe)
                    return;
                safe->loading = false;
                auto target = safe->insert.lock();
                if (target && plugin) {
                    if (target->getPlugin(index) != expected) {
                        safe->detail.setText(TRANS("The chain changed. Choose the plugin again."), juce::dontSendNotification);
                    } else {
                        if (expected)
                            safe->editorManager->closeFor(expected.get());
                        safe->detail.setText(target->install(index, std::move(plugin)) ? juce::String()
                            : TRANS(juce::String::fromUTF8("The effect must support this participant\xE2\x80\x99s mono or stereo layout.")),
                            juce::dontSendNotification);
                    }
                } else {
                    safe->detail.setText(error, juce::dontSendNotification);
                }
                safe->refresh();
            });
    }

    void openEditor()
    {
        openEditorFor(selectedSlot());
    }

    void openEditorFor(int index)
    {
        auto slot = insert.lock();
        auto plugin = slot ? slot->getPlugin(index) : Insert::Plugin();
        if (!plugin)
            return;
        editorManager->openOrFocus(std::move(plugin), insert, channelName, getTopLevelComponent());
    }

    void refresh()
    {
        const auto slot = insert.lock();
        const auto chain = slot ? slot->getSlots() : std::array<Insert::SlotStatus, Insert::capacity> {};
        const auto channels = slot ? slot->getReceiveChannels() : 0;
        const auto playback = slot ? slot->getPlayback() : Insert::Playback {};
        const bool supported = channels == 1 || channels == 2;
        const bool busy = loading || scanController.isScanning();
        scan.setEnabled(slot && !busy);
        const bool hasSelectedPreset = selectedPresetEntry() != nullptr;
        presetBox.setEnabled(slot && !busy);
        loadPresetButton.setEnabled(slot && hasSelectedPreset && playback.rate > 0 && playback.blockSize > 0 && !busy);
        deletePresetButton.setEnabled(hasSelectedPreset && !busy);

        int count = 0;
        int totalLatency = 0;
        const auto latency = [playback](int samples) {
            return juce::String(playback.rate > 0 ? 1000.0 * samples / playback.rate : 0.0, 2) + " ms";
        };
        for (const auto& item : chain)
            if (item.plugin)
                ++count;

        const auto index = juce::jmin(selectedSlot(), juce::jmin(count, Insert::capacity - 1));
        selectedIndex = index;

        for (int i = 0; i < Insert::capacity; ++i) {
            const auto& item = chain[i];
            const bool occupied = item.plugin != nullptr;
            const bool inactive = occupied && !item.bypassed && item.channels != channels;
            const bool isSelected = (i == index);
            const bool isEditorOpen = occupied && editorManager->isOpen(item.plugin.get());
            const bool rowEnabled = slot && !loading && (occupied || i == count);

            juce::String nameText;
            juce::String latencyStr;
            int latencyTier = 0;
            juce::String suffixStr;
            juce::String tooltipStr = juce::String(i + 1) + ". ";

            if (occupied) {
                nameText = item.plugin->getName();
                latencyStr = latency(item.latencySamples);
                const double latencyMs = playback.rate > 0 ? 1000.0 * item.latencySamples / playback.rate : 0.0;
                if (!item.bypassed && !inactive && item.latencySamples > 0 && playback.rate > 0)
                    latencyTier = latencyMs >= 10.0 ? 2 : 1;
                const auto latencyDetail = TRANS("Plugin latency:") + " " + latencyStr
                    + " (" + juce::String(item.latencySamples) + " " + TRANS("samples") + ")";
                tooltipStr += nameText + "  |  " + latencyDetail;
                if (item.bypassed) {
                    suffixStr = juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed");
                    tooltipStr += juce::String::fromUTF8("  \xC2\xB7  ") + TRANS("Bypassed");
                } else if (inactive) {
                    suffixStr = juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Inactive");
                    tooltipStr += juce::String::fromUTF8("  \xC2\xB7  ") + TRANS("Inactive");
                } else if (playback.rate > 0) {
                    totalLatency += item.latencySamples;
                }
                tooltipStr += "\n" + TRANS(juce::String::fromUTF8("Click to open UI \xC2\xB7 Alt+Click to bypass"));
            } else {
                tooltipStr += TRANS("Empty") + "\n" + TRANS("Click to insert plugin");
            }

            rows[i].update(occupied, item.bypassed, inactive, isSelected, isEditorOpen,
                           rowEnabled, nameText, latencyStr, latencyTier, suffixStr, tooltipStr);
        }

        const auto& selected = chain[index];
        picker.setPickerEnabled(slot && playback.rate > 0 && playback.blockSize > 0 && !busy);
        if (selected.plugin)
            picker.setSelectedIdentifier(selected.plugin->getPluginDescription().createIdentifierString());
        else
            picker.setSelectedIdentifier({});

        savePresetButton.setEnabled(slot && count > 0 && !busy);
        bypass.setEnabled(selected.plugin != nullptr && !loading);
        edit.setEnabled(selected.plugin != nullptr && !loading);
        remove.setEnabled(selected.plugin != nullptr && !loading);
        up.setEnabled(index > 0 && selected.plugin && !loading);
        down.setEnabled(index + 1 < count && !loading);
        bypass.setToggleState(selected.bypassed, juce::dontSendNotification);

        juce::String message;
        if (!slot) {
            if (scanController.isScanning() || scanProgressBar.isVisible())
                finishScan({});
            editorManager->closeForInsert(insert);
            message = TRANS("Participant disconnected.");
        } else if (channels == 0) {
            message = TRANS(juce::String::fromUTF8("Waiting for the participant\xE2\x80\x99s audio format."));
        } else if (!supported) {
            message = TRANS("Receive plugins require mono or stereo audio.");
        } else if (playback.rate <= 0) {
            message = TRANS("Audio device stopped.");
        } else {
            message = TRANS("Total latency:") + " " + latency(totalLatency);
        }
        status.setText(message, juce::dontSendNotification);
    }

    roomstyle::RoomLookAndFeel lookAndFeel;
    std::weak_ptr<Insert> insert;
    juce::String channelName;
    juce::String scopeKey;
    std::shared_ptr<juce::AudioPluginFormatManager> formats = std::make_shared<juce::AudioPluginFormatManager>();
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> descriptions;
    double scanProgress = -1.0;
    juce::ProgressBar scanProgressBar{scanProgress};
    roomplugins::ScanController scanController;
    juce::SharedResourcePointer<roomplugins::EditorManager> editorManager;
    juce::Label scope, status, detail;
    juce::ComboBox presetBox;
    juce::TextButton loadPresetButton, savePresetButton, deletePresetButton;
    std::vector<roomeffectpresets::PresetEntry> presets;
    juce::TextButton scan, edit, remove, up, down;
    juce::ToggleButton bypass;
    roomplugins::PluginPicker picker;
    std::array<SlotRow, Insert::capacity> rows;
    int selectedIndex = 0;
    int lastReportedPreferredHeight = 0;
    bool loading = false;
};
} // namespace roompeerreceive
