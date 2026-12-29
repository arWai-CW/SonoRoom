#include "RoomMixerInsertRack.h"

namespace roommixer
{
namespace
{
struct FxChainPresetEntry
{
    juce::String name;
    juce::File file;
    int slotCount = 0;
};

juce::File fxChainPresetDir()
{
    return roomplugins::dataDirectory().getChildFile(roomfxchain::kDirectoryName);
}

bool saveFxChainPresetFile(const std::vector<roomeffectpresets::SlotSnapshot>& slots,
                           const juce::String& name)
{
    const auto trimmed = name.trim();
    if (trimmed.isEmpty())
        return false;
    auto dir = fxChainPresetDir();
    if (!dir.isDirectory() && !dir.createDirectory())
        return false;

    roomfxchain::FxChainPresetData data;
    data.version = roomfxchain::kFormatVersion;
    data.name = trimmed.toStdString();
    for (const auto& s : slots) {
        if ((int)data.slots.size() >= roomfxchain::kMaxSlots)
            break;
        auto descXml = s.description.createXml();
        if (!descXml)
            continue;
        roomfxchain::FxSlotData sd;
        sd.pluginXml = descXml->toString(juce::XmlElement::TextFormat().singleLine()).toStdString();
        if (s.state.getSize() > 0)
            sd.stateBase64 = s.state.toBase64Encoding().toStdString();
        sd.bypassed = s.bypassed;
        data.slots.push_back(std::move(sd));
    }

    const auto xmlStr = roomfxchain::serializeXml(data);
    const auto base = juce::String(roomfxchain::sanitizeFileName(trimmed.toStdString()));
    auto target = dir.getChildFile(base + ".xml");
    return target.replaceWithText(juce::String::fromUTF8(xmlStr.c_str()), false, false, "\n");
}

std::vector<FxChainPresetEntry> listFxChainPresetFiles()
{
    std::vector<FxChainPresetEntry> entries;
    auto dir = fxChainPresetDir();
    if (!dir.isDirectory())
        return entries;
    for (const auto& file : dir.findChildFiles(juce::File::findFiles, false, "*.xml")) {
        roomfxchain::FxChainPresetData data;
        if (!roomfxchain::deserializeXml(file.loadFileAsString().toStdString(), data))
            continue;
        entries.push_back({ juce::String::fromUTF8(data.name.c_str()), file, (int)data.slots.size() });
    }
    std::sort(entries.begin(), entries.end(), [](const FxChainPresetEntry& a, const FxChainPresetEntry& b) {
        return a.name.compareIgnoreCase(b.name) < 0;
    });
    return entries;
}

std::optional<std::vector<roomeffectpresets::SlotSnapshot>> loadFxChainPresetFile(const juce::File& file)
{
    if (!file.existsAsFile())
        return std::nullopt;
    roomfxchain::FxChainPresetData data;
    if (!roomfxchain::deserializeXml(file.loadFileAsString().toStdString(), data))
        return std::nullopt;
    std::vector<roomeffectpresets::SlotSnapshot> out;
    for (const auto& sd : data.slots) {
        auto descXml = juce::parseXML(juce::String::fromUTF8(sd.pluginXml.c_str()));
        if (!descXml)
            continue;
        roomeffectpresets::SlotSnapshot snap;
        if (!snap.description.loadFromXml(*descXml))
            continue;
        snap.bypassed = sd.bypassed;
        if (!sd.stateBase64.empty())
            snap.state.fromBase64Encoding(juce::String::fromUTF8(sd.stateBase64.c_str()));
        out.push_back(std::move(snap));
    }
    return out;
}
} // namespace
    StripBase::StripBase(juce::Colour accentIn, int widthIn): accent(accentIn), stripWidth(widthIn)
        {
        panBar.setTitle(TRANS("Pan"));
        panBar.setTooltip(TRANS("Panorama"));
        addAndMakeVisible(panBar);
        addAndMakeVisible(dbPlate);
        addAndMakeVisible(panPlate);
        addAndMakeVisible(fader);
        addAndMakeVisible(meter);
        addAndMakeVisible(lufsPlate);
        addAndMakeVisible(routingLabel);
        addChildComponent(channelBadge);
        routingLabel.setFont(console::stripFont(11.0f, juce::Font::bold));
        routingLabel.setMinimumHorizontalScale(0.75f);
        routingLabel.setColour(juce::Label::textColourId, console::textDim.brighter(0.15f));
        routingLabel.setJustificationType(juce::Justification::centred);
        insertHeaderLabel.setFont(console::stripFont(11.5f, juce::Font::bold));
        insertHeaderLabel.setMinimumHorizontalScale(0.7f);
        insertHeaderLabel.setColour(juce::Label::textColourId, console::textDim);
        insertHeaderLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(insertHeaderLabel);
        sendsHeaderLabel.setFont(console::stripFont(11.5f, juce::Font::bold));
        sendsHeaderLabel.setMinimumHorizontalScale(0.7f);
        sendsHeaderLabel.setColour(juce::Label::textColourId, console::textDim);
        sendsHeaderLabel.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(sendsHeaderLabel);

        // inline numeric entry for the dB plate (all strips share this)
        dbPlate.onDoubleClick = [this] { openDbEditor(); };
        dbPlate.setTooltip(TRANS("Double-click to type an exact dB value"));
        dbEditor.setJustification(juce::Justification::centred);
        dbEditor.setFont(console::stripFont(10.0f));
        dbEditor.setColour(juce::TextEditor::backgroundColourId, console::well.brighter(0.05f));
        dbEditor.setColour(juce::TextEditor::textColourId, console::textBright);
        dbEditor.setColour(juce::TextEditor::outlineColourId, console::blue);
        dbEditor.setColour(juce::TextEditor::focusedOutlineColourId, console::blue);
        dbEditor.setColour(juce::TextEditor::highlightColourId, console::blue.withAlpha(0.5f));
        dbEditor.setSelectAllWhenFocused(true);
        dbEditor.onReturnKey = [this] { commitDbEditor(); };
        dbEditor.onEscapeKey = [this] { closeDbEditor(); };
        dbEditor.onFocusLost = [this] { commitDbEditor(); };
        addChildComponent(dbEditor);
    }

    void StripBase::openDbEditor()
    {
        const float db = juce::Decibels::gainToDecibels((float)fader.getValue(), -60.0f);
        dbEditor.setText(db <= -59.9f ? "-inf" : juce::String(db, 1), false);
        dbEditor.setBounds(dbPlate.getBounds().expanded(1, 1));
        dbEditor.setVisible(true);
        dbEditor.toFront(false);
        dbEditor.grabKeyboardFocus();
        dbEditor.selectAll();
    }

    void StripBase::closeDbEditor()
    {
        dbEditor.setVisible(false);
    }

    void StripBase::commitDbEditor()
    {
        if (!dbEditor.isVisible())
            return;
        auto text = dbEditor.getText().trim().toLowerCase();
        closeDbEditor();
        if (text.isEmpty())
            return;
        if (text.endsWith("db"))
            text = text.dropLastCharacters(2).trim();
        float db;
        if (text == "-inf" || text == "-infinity" || text == "inf" || text == "infinity")
            db = -std::numeric_limits<float>::infinity();
        else {
            if (!text.containsAnyOf("0123456789"))
                return; // unparsable input: cancel cleanly
            db = text.getFloatValue();
        }
        applyDbValue(db);
    }

    void StripBase::applyDbValue(float db)
    {
        const double gain = !std::isfinite(db) || db <= -60.0f ? 0.0
                          : (double)juce::Decibels::decibelsToGain(db, -60.0f);
        fader.setValue(juce::jlimit(fader.getMinimum(), fader.getMaximum(), gain), juce::sendNotificationSync);
    }

    int StripBase::getStripWidth() const
    { return stripWidth; }

    void StripBase::setCustomInsertWellHeight(int h)
    {
        const int clamped = juce::jmax(bands::insertWellMin, h);
        if (customInsertWellHeight == clamped)
            return;
        customInsertWellHeight = clamped;
        resized();
        repaint();
    }

    int StripBase::getInsertWellHeight() const
    { return currentInsertWellHeight; }

    int StripBase::getInsertDividerY() const
    { return insertWellRect.getBottom(); }

    void StripBase::setChannelMode(int numChannels)
    {
        if (channelMode == numChannels)
            return;
        channelMode = numChannels;
        channelBadge.setNumChannels(numChannels);
        if (!panRect.isEmpty())
            layoutPanHeader();
        repaint();
    }

    void StripBase::paint(juce::Graphics& g)
    {
        g.fillAll(console::stripSurface);
        // rack headers and recessed wells
        g.setColour(console::sectionHeader);
        g.fillRect(insertHeaderRect);
        g.fillRect(sendsHeaderRect);
        g.setColour(console::well);
        g.fillRect(insertWellRect);
        g.fillRect(sendsWellRect);
        // recessed inner shadow at the top of the wells
        g.setColour(juce::Colour(0x30000000));
        g.fillRect(insertWellRect.getX(), insertWellRect.getY(), insertWellRect.getWidth(), 2);
        g.fillRect(sendsWellRect.getX(), sendsWellRect.getY(), sendsWellRect.getWidth(), 2);
        // 3px channel colour accent bar
        g.setColour(accent);
        g.fillRect(colorBarRect);
        // footer: tag strip + high-contrast coloured name plate
        const auto footer = footerRect;
        const auto tagRect = footer.withTrimmedBottom(27);
        const auto plateRect = footer.withTrimmedTop(bands::footer - 27);
        g.setColour(console::sectionHeader.darker(0.08f));
        g.fillRect(tagRect);
        g.setColour(console::textBright.withAlpha(0.90f));
        g.setFont(console::stripFont(9.5f, juce::Font::bold));
        g.drawFittedText(footerTag, tagRect.reduced(2, 0), juce::Justification::centred, 1);

        // coloured name plate: subtle vertical studio gradient
        g.setGradientFill(juce::ColourGradient(accent.brighter(0.08f), (float) plateRect.getX(), (float) plateRect.getY(),
                                               accent.darker(0.08f), (float) plateRect.getX(), (float) plateRect.getBottom(), false));
        g.fillRect(plateRect);

        const auto linearize = [](float c) {
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        };
        const float lum = 0.2126f * linearize(accent.getFloatRed())
                        + 0.7152f * linearize(accent.getFloatGreen())
                        + 0.0722f * linearize(accent.getFloatBlue());
        const bool useLightText = lum < 0.24f;
        g.setFont(console::stripFont(12.0f, juce::Font::bold));
        if (useLightText) {
            g.setColour(juce::Colour(0x66000000));
            g.drawFittedText(footerName, plateRect.reduced(3, 1).translated(0, 1),
                             juce::Justification::centred, 1, 0.78f);
            g.setColour(juce::Colours::white);
            g.drawFittedText(footerName, plateRect.reduced(3, 1), juce::Justification::centred, 1, 0.78f);
        } else {
            g.setColour(juce::Colour(0xff0e1014));
            g.drawFittedText(footerName, plateRect.reduced(3, 1), juce::Justification::centred, 1, 0.78f);
        }
        // crisp 1px footer borders and plate top highlight, drawn after fills
        g.setColour(console::border);
        g.fillRect(footer.getX(), footer.getY(), footer.getWidth(), 1);
        g.fillRect(footer.getX(), plateRect.getY(), footer.getWidth(), 1);
        g.setColour(juce::Colour(0x28ffffff));
        g.fillRect(plateRect.getX(), plateRect.getY() + 1, plateRect.getWidth(), 1);
        // crisp 1px borders and right edge divider
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
        g.drawLine((float)insertHeaderRect.getX(), (float)insertHeaderRect.getBottom() + 0.5f,
                   (float)insertHeaderRect.getRight(), (float)insertHeaderRect.getBottom() + 0.5f, 1.0f);
    }

    void StripBase::resized()
    {
        auto area = getLocalBounds().reduced(1, 0);
        // At compact embedded heights the fixed chrome cannot all fit, so the
        // inserts well shrinks first (down to a small minimum) and the fader
        // lane takes whatever remains; at full size nothing changes.
        const int fixedWithoutWell = bands::fixedHeight - bands::insertWell;
        const int faderReserve = area.getHeight() >= bands::stripMinHeight ? bands::faderMin : 90;
        const int maxAvailable = juce::jmax(bands::insertWellMin,
                                            area.getHeight() - fixedWithoutWell - faderReserve);
        const int insertWellHeight = juce::jlimit(bands::insertWellMin, maxAvailable,
                                                  customInsertWellHeight);
        currentInsertWellHeight = insertWellHeight;
        insertHeaderRect = area.removeFromTop(bands::insertHeader).reduced(0, 0);
        insertWellRect = area.removeFromTop(insertWellHeight);
        area.removeFromTop(bands::insertDividerGap);
        sendsHeaderRect = area.removeFromTop(bands::sendsHeader);
        sendsWellRect = area.removeFromTop(bands::sendsWell);
        colorBarRect = area.removeFromTop(bands::colorBar);
        panRect = area.removeFromTop(bands::panSection);
        buttonsRect = area.removeFromTop(bands::buttonsSection);
        footerRect = area.removeFromBottom(bands::footer);
        faderRect = area;

        // shared chrome children
        auto panArea = panRect.reduced(4, 0);
        layoutPanHeader();
        panArea.removeFromTop(15);
        panArea.removeFromTop(2);
        panBar.setBounds(panArea.removeFromTop(17).reduced(0, 3));
        panArea.removeFromTop(2);
        auto plates = panArea.removeFromTop(20);
        dbPlate.setBounds(plates.removeFromLeft(plates.getWidth() / 2).reduced(1, 0));
        panPlate.setBounds(plates.reduced(1, 0));

        auto faderArea = faderRect.reduced(4, 4);
        const int lufsH = meter.isVisible()
            ? (faderArea.getHeight() >= 120 ? 34 : (faderArea.getHeight() >= 80 ? 24 : 0))
            : 0;
        if (lufsH > 0) {
            lufsPlate.setVisible(true);
            lufsPlate.setBounds(faderArea.removeFromBottom(lufsH));
            faderArea.removeFromBottom(4);
        } else {
            lufsPlate.setVisible(false);
        }
        auto meterArea = faderArea.removeFromRight(56);
        meter.setBounds(meterArea.reduced(0, 2));
        faderArea.removeFromRight(2);
        fader.setBounds(faderArea);

        layoutContent();
    }

    void StripBase::layoutPanHeader()
    {
        auto topRow = panRect.reduced(4, 0).removeFromTop(19);
        if (channelBadge.isVisible()) {
            const int badgeW = juce::jmin(channelBadge.getPreferredWidth(), (topRow.getWidth() * 55) / 100);
            channelBadge.setBounds(topRow.removeFromRight(badgeW).reduced(0, 1));
            topRow.removeFromRight(3);
            routingLabel.setJustificationType(juce::Justification::centredLeft);
            routingLabel.setBounds(topRow);
        } else {
            routingLabel.setJustificationType(juce::Justification::centred);
            routingLabel.setBounds(topRow);
        }
    }

    void StripBase::layoutContent()
    {}

    void StripBase::refreshLocalizedText()
    {
        panBar.setTitle(TRANS("Pan"));
        panBar.setTooltip(TRANS("Panorama"));
        meter.refreshLocalizedText();
        lufsPlate.refreshLocalizedText();
        channelBadge.refreshTooltip();
    }

    juce::Rectangle<int> StripBase::rowOf(juce::Rectangle<int> area, int index, int rowHeight, int gap)
    {
        return area.withY(area.getY() + index * (rowHeight + gap)).withHeight(rowHeight);
    }

    InsertSlotRow::InsertSlotRow()
    {
        setInterceptsMouseClicks(true, false);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        updateTooltip();
    }

    void InsertSlotRow::updateTooltip()
    {
        juce::String next;
        if (!occupied) {
            next = emptyHint.isNotEmpty() ? emptyHint : TRANS("Click to insert plugin");
        } else if (hoverZone == HoverZone::power) {
            next = bypassed ? TRANS("Enable plugin (Alt+Click)") : TRANS("Bypass plugin (Alt+Click)");
        } else if (hoverZone == HoverZone::menu) {
            next = TRANS("Plugin options (Right-click)");
        } else {
            next = pluginName + juce::String::fromUTF8(" \xE2\x80\x94 ")
                 + (dragEnabled
                        ? TRANS(juce::String::fromUTF8("Click to open UI \xC2\xB7 Drag to reorder \xC2\xB7 Alt+Click to bypass"))
                        : TRANS(juce::String::fromUTF8("Click to open UI \xC2\xB7 Alt+Click to bypass")));
        }
        if (occupied && latencySamples > 0) {
            const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
            const double ms = static_cast<double>(latencySamples) * 1000.0 / rate;
            next += "\n" + TRANS("Latency:") + " " + juce::String(ms, 2) + " ms ("
                 + juce::String(latencySamples) + " " + TRANS("samples") + ")";
        }
        if (next != getTooltip())
            setTooltip(next);
    }

    juce::String InsertSlotRow::buildAccessibilityTitle() const
    {
        juce::String title = "Slot " + juce::String(slot + 1) + ": ";
        if (!occupied)
            return title + TRANS("Empty");
        title += pluginName;
        if (bypassed)
            title += " (" + TRANS("Bypassed") + ")";
        if (latencySamples > 0) {
            const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
            const double ms = static_cast<double>(latencySamples) * 1000.0 / rate;
            title += " (" + juce::String(ms, 1) + " ms " + TRANS("latency") + ")";
        }
        return title;
    }

    void InsertSlotRow::triggerDefaultAction()
    {
        if (occupied) {
            if (onOpenEditor)
                onOpenEditor(slot);
        } else if (onAdd) {
            onAdd(slot, *this);
        }
    }

    void InsertSlotRow::paint(juce::Graphics& g)
    {
        const auto row = getLocalBounds().toFloat();
        if (row.getWidth() < 4.0f || row.getHeight() < 4.0f)
            return;

        const bool hovered = hoverZone != HoverZone::none;
        const auto latencyTier = (occupied && !bypassed)
                                     ? roomundo::classifyLatency(latencySamples, sampleRate)
                                     : roomundo::LatencyTier::None;
        const juce::Colour tierColour = latencyTier == roomundo::LatencyTier::High
                                            ? console::latencyHigh
                                        : latencyTier == roomundo::LatencyTier::Warn
                                            ? console::latencyWarn
                                            : juce::Colours::transparentBlack;

        // Full-width DAW rack row: flush edge-to-edge with the insert header.
        if (!occupied) {
            if (emptyHint.isNotEmpty()) {
                g.setColour(hovered ? juce::Colour(0x14ffffff) : console::well.darker(0.08f));
                g.fillRect(row);
                g.setColour(hovered ? console::blue.withAlpha(0.55f) : console::border.brighter(0.14f));
                g.fillRect(row.getX(), row.getBottom() - 1.0f, row.getWidth(), 1.0f);
                g.setColour(hovered ? console::textBright : console::textDim);
                g.setFont(console::stripFont(9.5f));
                g.drawText(emptyHint, row.toNearestInt().reduced(6, 0),
                           juce::Justification::centredLeft, true);
            } else if (hovered) {
                g.setColour(juce::Colour(0x14ffffff));
                g.fillRect(row);
                if (isNextEmptySlot) {
                    g.setColour(console::textDim);
                    g.setFont(console::stripFont(9.5f));
                    g.drawText(TRANS("+ Add..."), row.toNearestInt().reduced(6, 0),
                               juce::Justification::centredLeft, true);
                }
            }
            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(console::blue);
                g.drawRect(row.reduced(1.0f), 2.0f);
            }
            return;
        }

        // Occupied row fill (subtle tint for latency tier)
        if (bypassed) {
            g.setColour(console::well.darker(0.18f));
            g.fillRect(row);
        } else {
            juce::Colour fill = console::well.brighter(hoverZone == HoverZone::body ? 0.14f : 0.10f);
            if (latencyTier == roomundo::LatencyTier::Warn)
                fill = fill.interpolatedWith(console::latencyWarn, 0.14f);
            else if (latencyTier == roomundo::LatencyTier::High)
                fill = fill.interpolatedWith(console::latencyHigh, 0.20f);
            g.setColour(fill);
            g.fillRect(row);
        }
        // Clean 1px horizontal divider between adjacent slots / editor open cue
        g.setColour(editorOpen ? console::blue.withAlpha(0.65f) : console::border);
        g.fillRect(row.getX(), row.getBottom() - 1.0f, row.getWidth(), 1.0f);

        // 3px left latency accent strip: amber > 0 samples, orange-red >= 10 ms
        if (latencyTier != roomundo::LatencyTier::None) {
            g.setColour(tierColour);
            g.fillRect(0.0f, 0.0f, 3.0f, row.getHeight());
        }

        // Left power pill, flush left, 20 x 24
        const auto powerPill = juce::Rectangle<float>(0.0f, 0.0f,
                                                      20.0f, juce::jmax(4.0f, row.getHeight()));
        if (bypassed) {
            g.setColour(console::well.darker(0.30f));
            g.fillRect(powerPill);
        } else {
            g.setColour(console::blue.withAlpha(0.24f));
            g.fillRect(powerPill);
        }
        if (hoverZone == HoverZone::power) {
            g.setColour(juce::Colour(0x28ffffff));
            g.fillRect(powerPill);
        }
        g.setColour(bypassed ? console::border.brighter(0.06f) : console::blue.withAlpha(0.45f));
        g.drawLine(powerPill.getRight() - 0.5f, powerPill.getY(),
                   powerPill.getRight() - 0.5f, powerPill.getBottom(), 1.0f);

        // Power glyph inside the pill (plain gray when bypassed — no slash)
        const float cx = powerPill.getCentreX();
        const float cy = powerPill.getCentreY() + 0.4f;
        const float radius = juce::jlimit(2.0f, 3.8f, powerPill.getHeight() * 0.28f);
        const float stroke = 1.25f;
        juce::Colour glyph = bypassed ? console::textDim : console::blue;
        if (hoverZone == HoverZone::power)
            glyph = glyph.brighter(0.28f);
        juce::Path arc;
        arc.addCentredArc(cx, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.28f,
                          juce::MathConstants<float>::pi * 1.72f, true);
        g.setColour(glyph);
        g.strokePath(arc, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine(cx, cy - radius - 1.2f, cx, cy + 0.5f, stroke);

        // Right menu chevron, 16 x 24, subtly visible on occupied rows
        const float menuLeft = (float)getWidth() - 16.0f;
        const auto menuArea = juce::Rectangle<float>(menuLeft, 0.0f,
                                                     16.0f, juce::jmax(4.0f, row.getHeight()));
        if (hoverZone == HoverZone::menu) {
            g.setColour(juce::Colour(0x22ffffff));
            g.fillRect(menuArea);
        }
        {
            const float mx = menuArea.getCentreX();
            const float my = menuArea.getCentreY() + 0.5f;
            juce::Path chev;
            chev.addTriangle(mx - 3.0f, my - 1.5f, mx + 3.0f, my - 1.5f, mx, my + 2.2f);
            g.setColour(hoverZone == HoverZone::menu ? console::textBright
                                                     : (hovered ? console::textDim : console::textFaint));
            g.fillPath(chev);
        }

        // Compact latency pill to the left of the menu chevron
        float nameRightTrim = 16.0f;
        if (latencyTier != roomundo::LatencyTier::None) {
            const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
            const double ms = static_cast<double>(latencySamples) * 1000.0 / rate;
            const juce::String glyph = latencyTier == roomundo::LatencyTier::High
                                           ? juce::String("!")
                                           : juce::String::fromUTF8("\xCE\x94");
            const juce::String badgeText = glyph + juce::String(ms, 1) + "ms";
            const auto badgeFont = console::stripFont(8.0f, juce::Font::bold);
            const float textW = juce::GlyphArrangement::getStringWidth(badgeFont, badgeText);
            const float pillW = juce::jmin(44.0f, juce::jmax(18.0f, textW + 6.0f));
            auto pill = juce::Rectangle<float>(menuLeft - 2.0f - pillW, 3.0f,
                                               pillW, juce::jmax(4.0f, row.getHeight() - 6.0f));
            g.setColour(tierColour);
            g.fillRoundedRectangle(pill, 2.0f);
            g.setColour(console::plateText);
            g.setFont(badgeFont);
            g.drawFittedText(badgeText, pill.toNearestInt(), juce::Justification::centred, 1);
            nameRightTrim = 16.0f + pillW + 4.0f;
        }

        // Plugin name
        const auto nameRect = getLocalBounds().withLeft(24)
                                                  .withTrimmedRight((int)std::ceil(nameRightTrim));
        if (nameRect.getWidth() > 2) {
            const auto font = console::stripFont(9.5f);
            g.setFont(font);
            g.setColour(bypassed ? console::textDim : console::textBright);
            g.drawText(pluginName, nameRect, juce::Justification::centredLeft, true);
        }

        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(row.reduced(1.0f), 2.0f);
        }
    }

    bool InsertSlotRow::keyPressed(const juce::KeyPress& key)
    {
        const auto mods = key.getModifiers();
        if (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
            triggerDefaultAction();
            return true;
        }
        if ((key.getKeyCode() == 'B' || key.getKeyCode() == 'b') && !mods.isAnyModifierKeyDown()) {
            if (!occupied)
                return false;
            if (onToggleBypass)
                onToggleBypass(slot, !bypassed);
            return true;
        }
        if ((key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
            && !mods.isAnyModifierKeyDown()) {
            if (!occupied)
                return false;
            if (onRemove)
                onRemove(slot);
            return true;
        }
        if (occupied && mods.isAltDown()
            && (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey)) {
            const int dest = slot + (key == juce::KeyPress::upKey ? -1 : 1);
            if (onReorder)
                onReorder(slot, dest);
            return true;
        }
        if ((key.getKeyCode() == 'M' || key.getKeyCode() == 'm' || key.getKeyCode() == 0x5d)
            && !mods.isAnyModifierKeyDown()) {
            const auto screenPos = localPointToGlobal(juce::Point<int>(getWidth() / 2, getHeight() / 2));
            if (occupied) {
                if (onContextMenu)
                    onContextMenu(slot, screenPos);
            } else if (onEmptyContextMenu) {
                onEmptyContextMenu(screenPos, *this);
            } else if (onAdd) {
                onAdd(slot, *this);
            }
            return true;
        }
        return false;
    }

    void InsertSlotRow::mouseEnter(const juce::MouseEvent& e)
    {
        setHoverZone(hitZone(e.x));
    }

    void InsertSlotRow::mouseMove(const juce::MouseEvent& e)
    {
        setHoverZone(hitZone(e.x));
    }

    void InsertSlotRow::mouseExit(const juce::MouseEvent&)
    {
        setHoverZone(HoverZone::none);
    }

    void InsertSlotRow::mouseDown(const juce::MouseEvent& e)
    {
        dragStarted = false;
        handledOnDown = false;

        if (e.mods.isPopupMenu()) {
            if (occupied && onContextMenu)
                onContextMenu(slot, e.getScreenPosition());
            else if (!occupied && onEmptyContextMenu)
                onEmptyContextMenu(e.getScreenPosition(), *this);
            else if (!occupied && onAdd)
                onAdd(slot, *this);
            handledOnDown = true;
            return;
        }

        if (occupied) {
            const auto zone = hitZone(e.x);
            if (zone == HoverZone::power || e.mods.isMiddleButtonDown()) {
                if (onToggleBypass)
                    onToggleBypass(slot, !bypassed);
                handledOnDown = true;
                return;
            }
            if (zone == HoverZone::menu) {
                if (onContextMenu)
                    onContextMenu(slot, e.getScreenPosition());
                handledOnDown = true;
                return;
            }
        }
    }

    void InsertSlotRow::mouseDrag(const juce::MouseEvent& e)
    {
        if (occupied && dragEnabled && !handledOnDown && !dragStarted
            && e.getDistanceFromDragStart() >= 5) {
            dragStarted = true;
            if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this)) {
                auto snapshot = createComponentSnapshot(getLocalBounds(), true, 1.0f);
                juce::Image translucent(juce::Image::ARGB,
                                        juce::jmax(1, snapshot.getWidth()),
                                        juce::jmax(1, snapshot.getHeight()),
                                        true);
                {
                    juce::Graphics sg(translucent);
                    sg.setOpacity(0.82f);
                    sg.drawImageAt(snapshot, 0, 0);
                }
                const auto desc = onCreateDragDescription
                                ? onCreateDragDescription(slot, e.mods.isAltDown())
                                : juce::var(dragSourceKey + ":" + juce::String(slot));
                container->startDragging(desc, this, juce::ScaledImage(translucent), true);
            }
        }
    }

    void InsertSlotRow::mouseUp(const juce::MouseEvent& e)
    {
        if (handledOnDown || dragStarted || !getLocalBounds().contains(e.getPosition()))
            return;
        if (!occupied) {
            if (onAdd)
                onAdd(slot, *this);
        } else if (e.mods.isAltDown()) {
            if (onToggleBypass)
                onToggleBypass(slot, !bypassed);
        } else {
            if (onOpenEditor)
                onOpenEditor(slot);
        }
    }

    InsertSlotRow::HoverZone InsertSlotRow::hitZone(int x) const
    {
        if (!occupied)
            return HoverZone::body;
        if (x <= 20)
            return HoverZone::power;
        if (x >= getWidth() - 16)
            return HoverZone::menu;
        return HoverZone::body;
    }

    void InsertSlotRow::setHoverZone(InsertSlotRow::HoverZone z)
    {
        if (hoverZone == z)
            return;
        hoverZone = z;
        setMouseCursor((!occupied || z == HoverZone::power || z == HoverZone::menu)
                           ? juce::MouseCursor::PointingHandCursor
                           : juce::MouseCursor::NormalCursor);
        updateTooltip();
        repaint();
    }

    InsertSlotRowAccessibilityHandler::InsertSlotRowAccessibilityHandler(InsertSlotRow& rowIn): juce::AccessibilityHandler(
                  rowIn,
                  juce::AccessibilityRole::button,
                  juce::AccessibilityActions().addAction(
                      juce::AccessibilityActionType::press,
                      [&rowIn] { rowIn.triggerDefaultAction(); })),
              row(rowIn)
        {
    }

    juce::String InsertSlotRowAccessibilityHandler::getTitle() const
    { return row.buildAccessibilityTitle(); }

    juce::String InsertSlotRowAccessibilityHandler::getDescription() const
    { return row.getTooltip(); }

    juce::AccessibleState InsertSlotRowAccessibilityHandler::getCurrentState() const
    {
        auto state = juce::AccessibilityHandler::getCurrentState().withFocusable();
        if (row.hasKeyboardFocus(true))
            state = state.withFocused();
        return state;
    }

    std::unique_ptr<juce::AccessibilityHandler> InsertSlotRow::createAccessibilityHandler()
    {
        return std::make_unique<InsertSlotRowAccessibilityHandler>(*this);
    }

    InsertRack::InsertRack(std::weak_ptr<roompeerreceive::Insert> targetIn, juce::String channelNameIn): target(std::move(targetIn)),
              channelName(std::move(channelNameIn)),
              dragKey(juce::String::toHexString(reinterpret_cast<std::uintptr_t>(this))),
              slotList(*this)
        {
        for (int i = 0; i < capacity; ++i) {
            auto& row = slotList.rows[(size_t)i];
            row.slot = i;
            row.dragEnabled = true;
            row.dragSourceKey = dragKey;
            row.onToggleBypass = [this](int slot, bool state) {
                auto before = captureChainSnapshot();
                if (auto insert = target.lock())
                    insert->setBypassed(slot, state);
                refresh();
                recordChainChange(TRANS("Bypass Insert"), std::move(before), captureChainSnapshot());
            };
            row.onOpenEditor = [this](int slot) { openEditor(slot); };
            row.onAdd = [this](int slot, juce::Component& anchor) {
                openPickerForSlot(anchor, slot, false);
            };
            row.onRemove = [this](int slot) {
                auto insert = target.lock();
                if (!insert)
                    return;
                auto before = captureChainSnapshot();
                if (auto plugin = insert->getPlugin(slot))
                    editorManager->closeFor(plugin.get());
                insert->remove(slot);
                refresh();
                recordChainChange(TRANS("Remove Insert"), std::move(before), captureChainSnapshot());
            };
            row.onReorder = [this](int from, int to) {
                auto insert = target.lock();
                if (!insert || from == to || to < 0 || to >= capacity)
                    return;
                auto before = captureChainSnapshot();
                insert->move(from, to);
                refresh();
                recordChainChange(TRANS("Move Insert"), std::move(before), captureChainSnapshot());
            };
            row.onContextMenu = [this](int slot, juce::Point<int> screenPos) {
                showContextMenu(slot, screenPos);
            };
            row.onEmptyContextMenu = [this](juce::Point<int> screenPos, juce::Component& anchor) {
                showEmptyContextMenu(screenPos, anchor);
            };
            row.onCreateDragDescription = [this](int slot, bool altHeld) -> juce::var {
                auto insert = target.lock();
                if (!insert)
                    return juce::var(dragKey + ":" + juce::String(slot));
                auto plugin = insert->getPlugin(slot);
                if (!plugin)
                    return juce::var(dragKey + ":" + juce::String(slot));
                const auto slots = insert->getSlots();
                InsertDragPayload::Ptr payload(new InsertDragPayload());
                payload->sourceKey = dragKey;
                payload->sourceSlot = slot;
                payload->sourceInsert = target;
                payload->duplicate = altHeld;
                payload->snapshot.description = plugin->getPluginDescription();
                plugin->getStateInformation(payload->snapshot.state);
                payload->snapshot.bypassed = slots[(size_t)slot].bypassed;
                return juce::var(payload.get());
            };
            slotList.addChildComponent(row);
        }

        viewport.setViewedComponent(&slotList, false);
        viewport.setScrollBarsShown(true, false, true, false);
        viewport.setScrollBarThickness(5);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        addAndMakeVisible(viewport);
        updateSlotListLayout();
    }

    void InsertRack::setChannelName(const juce::String& name)
    {
        channelName = name;
    }

    void InsertRack::setUndoManager(juce::UndoManager* um)
    { undoManager = um; }

    juce::UndoManager* InsertRack::getUndoManager() const
    { return undoManager; }

    void InsertRack::setRestoreChainCallback(
            std::function<void(const std::vector<roomeffectpresets::SlotSnapshot>&)> fn)
    {
        restoreChainCallback = std::move(fn);
    }

    int InsertRack::getTotalActiveLatencySamples() const
    {
        int total = 0;
        for (const auto& row : slotList.rows)
            if (row.occupied && !row.bypassed)
                total += juce::jmax(0, row.latencySamples);
        return total;
    }

    int InsertRack::getMaxActiveLatencySamples() const
    {
        int maximum = 0;
        for (const auto& row : slotList.rows)
            if (row.occupied && !row.bypassed)
                maximum = juce::jmax(maximum, row.latencySamples);
        return maximum;
    }

    double InsertRack::getLastSampleRate() const
    { return lastSampleRate; }

    void InsertRack::openAddPicker(juce::Component& anchor)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        if (occupied >= capacity)
            return;
        openPickerForSlot(anchor, occupied, false);
    }

    void InsertRack::refresh()
    { refresh(lastSampleRate); }

    void InsertRack::refresh(double sr)
    {
        lastSampleRate = sr > 0.0 ? sr : 48000.0;
        const auto insert = target.lock();
        const auto slots = insert ? insert->getSlots()
                                  : std::array<roompeerreceive::Insert::SlotStatus, capacity> {};
        int occupied = 0;
        bool anyActive = false;
        for (int i = 0; i < capacity; ++i) {
            if (slots[(size_t)i].plugin) {
                ++occupied;
                if (!slots[(size_t)i].bypassed)
                    anyActive = true;
            }
        }

        for (int i = 0; i < capacity; ++i) {
            const auto& slot = slots[(size_t)i];
            auto& row = slotList.rows[(size_t)i];
            const bool nextOccupied = slot.plugin != nullptr;
            const bool nextBypassed = slot.bypassed;
            const bool nextEditorOpen = slot.plugin && editorManager->isOpen(slot.plugin.get());
            const bool nextIsEmptyCue = !nextOccupied && (i == occupied);
            const juce::String nextName = slot.plugin ? slot.plugin->getName() : juce::String();
            const juce::String nextEmptyHint = (occupied == 0 && i == 0) ? TRANS("+ Add...") : juce::String();
            const int nextLatency = juce::jmax(0, slot.latencySamples);

            const bool changed = (row.occupied != nextOccupied)
                              || (row.bypassed != nextBypassed)
                              || (row.editorOpen != nextEditorOpen)
                              || (row.isNextEmptySlot != nextIsEmptyCue)
                              || (row.pluginName != nextName)
                              || (row.emptyHint != nextEmptyHint)
                              || (row.latencySamples != nextLatency)
                              || (row.sampleRate != lastSampleRate);
            if (changed) {
                row.occupied = nextOccupied;
                row.bypassed = nextBypassed;
                row.editorOpen = nextEditorOpen;
                row.isNextEmptySlot = nextIsEmptyCue;
                row.pluginName = nextName;
                row.emptyHint = nextEmptyHint;
                row.latencySamples = nextLatency;
                row.sampleRate = lastSampleRate;
                row.updateTooltip();
                row.repaint();
            }
        }

        const bool stateChanged = !stateInitialized
                               || (occupied != lastOccupied)
                               || (anyActive != lastAnyActive);
        const bool countChanged = !stateInitialized || (occupied != lastOccupied);
        stateInitialized = true;
        lastOccupied = occupied;
        lastAnyActive = anyActive;

        if (countChanged)
            updateSlotListLayout();

        if (onStateChanged && stateChanged)
            onStateChanged(occupied, anyActive);
    }

    void InsertRack::refreshLocalizedText()
    {
        refresh();
        for (auto& row : slotList.rows) {
            row.updateTooltip();
            row.repaint();
        }
    }

    void InsertRack::resized()
    {
        viewport.setBounds(getLocalBounds());
        updateSlotListLayout();
    }

    void InsertRack::applyChainSnapshots(std::vector<roomeffectpresets::SlotSnapshot> slots,
                                         const juce::String& undoLabel)
    {
        auto before = captureChainSnapshot();
        if (restoreChainCallback) {
            restoreChainCallback(slots);
            recordChainChange(undoLabel, std::move(before), std::move(slots));
        }
        refresh();
    }

    void InsertRack::toggleAB()
    {
        auto live = captureChainSnapshot();
        if (!abIsB) {
            abSlotA = live;
            abHasA = true;
            abIsB = true;
            if (!abHasB) {
                abSlotB = live;
                abHasB = true;
            } else if (!snapshotsEqual(live, abSlotB)) {
                applyChainSnapshots(abSlotB, TRANS("Insert A/B Switch"));
            }
        } else {
            abSlotB = live;
            abHasB = true;
            abIsB = false;
            if (!abHasA) {
                abSlotA = live;
                abHasA = true;
            } else if (!snapshotsEqual(live, abSlotA)) {
                applyChainSnapshots(abSlotA, TRANS("Insert A/B Switch"));
            }
        }
        if (onABStateChanged)
            onABStateChanged();
    }

    void InsertRack::copyAToB()
    {
        auto source = !abIsB ? captureChainSnapshot() : abSlotA;
        if (source.empty() && !abHasA)
            source = captureChainSnapshot();
        abSlotA = source;
        abHasA = true;
        abSlotB = source;
        abHasB = true;
        if (abIsB)
            applyChainSnapshots(abSlotB, TRANS("Copy A -> B"));
        if (onABStateChanged)
            onABStateChanged();
    }

    void InsertRack::copyBToA()
    {
        auto source = abIsB ? captureChainSnapshot() : abSlotB;
        if (source.empty() && !abHasB)
            source = captureChainSnapshot();
        abSlotB = source;
        abHasB = true;
        abSlotA = source;
        abHasA = true;
        if (!abIsB)
            applyChainSnapshots(abSlotA, TRANS("Copy B -> A"));
        if (onABStateChanged)
            onABStateChanged();
    }

    void InsertRack::promptSaveFxChainPreset()
    {
        auto slots = captureChainSnapshot();
        auto* aw = new juce::AlertWindow(TRANS("Save FX Chain Preset"),
                                         TRANS("Enter a name for this FX chain preset:"),
                                         juce::MessageBoxIconType::NoIcon, this);
        aw->addTextEditor("name", channelName + " Chain");
        aw->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        aw->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        aw->enterModalState(true, juce::ModalCallbackFunction::create([aw, slots = std::move(slots)](int result) {
            if (result == 1) {
                const auto name = aw->getTextEditorContents("name").trim();
                if (name.isNotEmpty())
                    saveFxChainPresetFile(slots, name);
            }
        }), true);
    }

    void InsertRack::populateFxChainPresetMenu(juce::PopupMenu& menu)
    {
        juce::Component::SafePointer<InsertRack> safe(this);
        const int occupied = target.lock() ? target.lock()->occupiedCount() : 0;
        menu.addItem(TRANS("Save FX Chain Preset..."), occupied > 0, false, [safe] {
            if (safe)
                safe->promptSaveFxChainPreset();
        });

        juce::PopupMenu loadSub;
        const auto presets = listFxChainPresetFiles();
        if (presets.empty()) {
            loadSub.addItem(TRANS("(No saved presets)"), false, false, nullptr);
        } else {
            for (const auto& entry : presets) {
                const auto label = entry.name + " (" + juce::String(entry.slotCount) + ")";
                loadSub.addItem(label, true, false, [safe, file = entry.file] {
                    if (!safe)
                        return;
                    if (auto loaded = loadFxChainPresetFile(file))
                        safe->applyChainSnapshots(std::move(*loaded), TRANS("Load FX Chain Preset"));
                });
            }
        }
        menu.addSubMenu(TRANS("Load FX Chain Preset"), loadSub);
    }

    std::vector<roomeffectpresets::SlotSnapshot> InsertRack::captureChainSnapshot() const
    {
        auto insert = target.lock();
        if (!insert)
            return {};
        return roomeffectpresets::captureInsert(*insert, {}).slots;
    }

    bool InsertRack::snapshotsEqual(const std::vector<roomeffectpresets::SlotSnapshot>& a,
                                   const std::vector<roomeffectpresets::SlotSnapshot>& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i].bypassed != b[i].bypassed
                || a[i].state != b[i].state
                || a[i].description.createIdentifierString()
                       != b[i].description.createIdentifierString())
                return false;
        }
        return true;
    }

    void InsertRack::recordChainChange(const juce::String& name,
                               std::vector<roomeffectpresets::SlotSnapshot> before,
                               std::vector<roomeffectpresets::SlotSnapshot> after)
    {
        if (snapshotsEqual(before, after))
            return;
        if (onUndoableChainChange) {
            onUndoableChainChange(name, std::move(before), std::move(after));
            return;
        }
        if (undoManager) {
            undoManager->beginNewTransaction(name);
            undoManager->perform(new roomundo::InsertChainUndoAction(
                target, std::move(before), std::move(after), restoreChainCallback, true));
        }
    }

    std::function<void()> InsertRack::makeChainChangeCallback(
            const juce::String& name,
            std::vector<roomeffectpresets::SlotSnapshot> before)
    {
        juce::Component::SafePointer<InsertRack> safe(this);
        return [safe, name, before = std::move(before)]() mutable {
            if (!safe)
                return;
            safe->refresh();
            safe->recordChainChange(name, std::move(before), safe->captureChainSnapshot());
        };
    }

    InsertRack::SlotList::SlotList(InsertRack& ownerIn): owner(ownerIn) {}

    void InsertRack::SlotList::mouseDown(const juce::MouseEvent& e)
    {
        handledPopupOnDown = false;
        if (e.mods.isPopupMenu()) {
            owner.showEmptyContextMenu(e.getScreenPosition(), *this);
            handledPopupOnDown = true;
        }
    }

    void InsertRack::SlotList::mouseUp(const juce::MouseEvent& e)
    {
        if (handledPopupOnDown || !getLocalBounds().contains(e.getPosition()))
            return;
        auto insert = owner.target.lock();
        if (insert && insert->occupiedCount() < capacity)
            owner.openAddPicker(*this);
    }

    void InsertRack::SlotList::paintOverChildren(juce::Graphics& g)
    {
        if (dropInsertBefore < 0 || dropInsertBefore > capacity)
            return;

        const auto accent = dropIsCopy ? juce::Colour(0xff35c085) : console::blue;
        if (dropIsCopy) {
            g.setColour(accent.withAlpha(0.14f));
            g.fillRect(getLocalBounds());
            g.setColour(accent.withAlpha(0.85f));
            g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 1.5f);
        }

        float lineY = 1.0f;
        if (dropInsertBefore == 0)
            lineY = (float)rows[0].getY() + 1.0f;
        else if (dropInsertBefore < capacity && rows[(size_t)dropInsertBefore].isVisible())
            lineY = (float)rows[(size_t)dropInsertBefore].getY();
        else
            lineY = (float)rows[(size_t)juce::jmax(0, dropInsertBefore - 1)].getBottom() - 1.0f;

        const float left = 2.0f;
        const float right = juce::jmax(left + 4.0f, (float)getWidth() - 2.0f);
        g.setColour(accent);
        g.fillRect(left, lineY - 1.0f, right - left, 2.5f);
        g.fillRect(left, lineY - 2.5f, 5.0f, 5.0f);
        g.fillRect(right - 5.0f, lineY - 2.5f, 5.0f, 5.0f);
    }

    bool InsertRack::SlotList::isInterestedInDragSource(const SourceDetails& details)
    {
        if (owner.parseDragPayload(details) != nullptr)
            return true;
        return owner.parseDragSlot(details) >= 0;
    }

    void InsertRack::SlotList::itemDragEnter(const SourceDetails& details)
    {
        updateDropTarget(details);
    }

    void InsertRack::SlotList::itemDragMove(const SourceDetails& details)
    {
        updateDropTarget(details);
    }

    void InsertRack::SlotList::itemDragExit(const SourceDetails&)
    {
        if (dropInsertBefore != -1 || dragFromSlot != -1 || dropIsCopy) {
            dropInsertBefore = -1;
            dragFromSlot = -1;
            dropIsCopy = false;
            repaint();
        }
    }

    void InsertRack::SlotList::itemDropped(const SourceDetails& details)
    {
        const auto payload = owner.parseDragPayload(details);
        const int from = owner.parseDragSlot(details);
        const int insertBefore = dropInsertBefore;
        const bool isCopy = dropIsCopy;
        dropInsertBefore = -1;
        dragFromSlot = -1;
        dropIsCopy = false;
        repaint();

        if (insertBefore < 0)
            return;

        if (payload != nullptr && isCopy) {
            auto insert = owner.target.lock();
            if (!insert)
                return;
            auto chain = owner.captureChainSnapshot();
            if ((int)chain.size() >= capacity)
                return;
            const int idx = juce::jlimit(0, (int)chain.size(), insertBefore);
            chain.insert(chain.begin() + idx, payload->snapshot);
            owner.applyChainSnapshots(std::move(chain),
                                      payload->sourceKey == owner.dragKey
                                          ? TRANS("Duplicate Insert")
                                          : TRANS("Copy Insert"));
            return;
        }

        if (from < 0)
            return;
        const int dest = (insertBefore > from) ? (insertBefore - 1) : insertBefore;
        if (auto insert = owner.target.lock()) {
            auto before = owner.captureChainSnapshot();
            insert->move(from, dest);
            owner.refresh();
            owner.recordChainChange(TRANS("Move Insert"), std::move(before),
                                    owner.captureChainSnapshot());
        } else {
            owner.refresh();
        }
    }

    int InsertRack::SlotList::computeInsertBefore(int localY, int occupied) const
    {
        if (occupied <= 0)
            return 0;
        const int clampedOccupied = juce::jmin(occupied, capacity);
        for (int r = 0; r < clampedOccupied; ++r) {
            if (localY < rows[(size_t)r].getBounds().getCentreY())
                return r;
        }
        return clampedOccupied;
    }

    void InsertRack::SlotList::updateDropTarget(const SourceDetails& details)
    {
        const auto payload = owner.parseDragPayload(details);
        const bool sameStrip = (payload != nullptr)
                             ? (payload->sourceKey == owner.dragKey)
                             : (owner.parseDragSlot(details) >= 0);
        const int from = (payload != nullptr && sameStrip)
                       ? payload->sourceSlot
                       : owner.parseDragSlot(details);
        const bool isCopy = (payload != nullptr) && (!sameStrip || payload->duplicate);

        if (payload == nullptr && from < 0)
            return;
        auto insert = owner.target.lock();
        const int occupied = insert ? insert->occupiedCount() : 0;
        if (isCopy && occupied >= capacity) {
            if (dropInsertBefore != -1 || dropIsCopy) {
                dropInsertBefore = -1;
                dropIsCopy = false;
                repaint();
            }
            return;
        }
        int candidate = computeInsertBefore(details.localPosition.y, occupied);
        if (!isCopy && sameStrip && (candidate == from || candidate == from + 1))
            candidate = -1;
        if (candidate != dropInsertBefore || from != dragFromSlot || isCopy != dropIsCopy) {
            dragFromSlot = from;
            dropInsertBefore = candidate;
            dropIsCopy = isCopy;
            repaint();
        }
    }

    void InsertRack::updateSlotListLayout()
    {
        const int vw = viewport.getWidth();
        const int vh = viewport.getHeight();
        const int visibleRows = juce::jmin(capacity, juce::jmax(0, lastOccupied) + 1);
        const int neededHeight = visibleRows * rowHeight;
        const bool needsVBar = (vh > 0) && (neededHeight > vh);
        const int contentW = juce::jmax(0, vw - (needsVBar ? viewport.getScrollBarThickness() : 0));
        const int contentH = juce::jmax(vh, neededHeight);
        slotList.setSize(contentW, contentH);
        for (int i = 0; i < capacity; ++i) {
            const bool show = (i < visibleRows);
            slotList.rows[(size_t)i].setVisible(show);
            if (show)
                slotList.rows[(size_t)i].setBounds(0, i * rowHeight, contentW, rowHeight);
        }
    }

    InsertDragPayload::Ptr InsertRack::parseDragPayload(const juce::DragAndDropTarget::SourceDetails& details) const
    {
        if (auto* obj = details.description.getObject())
            return dynamic_cast<InsertDragPayload*>(obj);
        return nullptr;
    }

    int InsertRack::parseDragSlot(const juce::DragAndDropTarget::SourceDetails& details) const
    {
        const auto desc = details.description.toString();
        const auto prefix = dragKey + ":";
        if (!desc.startsWith(prefix))
            return -1;
        const int slot = desc.substring(prefix.length()).getIntValue();
        return (slot >= 0 && slot < capacity) ? slot : -1;
    }

    void InsertRack::openEditor(int slot)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        auto plugin = insert->getPlugin(slot);
        if (!plugin)
            return;
        editorManager->openOrFocus(std::move(plugin), target, channelName, getTopLevelComponent());
        refresh();
    }

    void InsertRack::openPickerForSlot(juce::Component& anchor, int slotIndex, bool isReplace)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        juce::Component::SafePointer<InsertRack> safe(this);
        const auto beforeSnapshot = captureChainSnapshot();
        if (!isReplace) {
            const int targetSlot = std::min(slotIndex, occupied);
            if (targetSlot >= capacity)
                return;
            roomplugins::showChannelInsertPicker(
                anchor, target, targetSlot,
                channelName + " - " + TRANS("Add Insert"), {},
                makeChainChangeCallback(TRANS("Add Insert"), beforeSnapshot));
            return;
        }

        const auto current = insert->getPlugin(slotIndex);
        const auto currentId = current ? current->getPluginDescription().createIdentifierString() : juce::String();
        const auto onChanged = makeChainChangeCallback(TRANS("Replace Insert"), beforeSnapshot);
        roomplugins::InlinePickerPopover::show(
            anchor,
            channelName + " - " + TRANS("Replace Plugin"),
            false,
            currentId,
            [targetWeak = target, slotIndex, onChanged](const juce::PluginDescription& desc,
                                                        std::shared_ptr<juce::AudioPluginFormatManager> formats,
                                                        roomplugins::InlinePickerPopover::DoneCallback done) {
                roomplugins::loadIntoInsert(
                    desc, std::move(formats), targetWeak, slotIndex,
                    onChanged,
                    std::move(done));
            },
            TRANS("Replace"));
    }

    void InsertRack::showEmptyContextMenu(juce::Point<int> screenPos, juce::Component& anchor)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        juce::PopupMenu menu;
        juce::Component::SafePointer<InsertRack> safe(this);
        juce::Component::SafePointer<juce::Component> safeAnchor(&anchor);
        menu.addItem(TRANS("Add Insert..."), occupied < capacity, false, [safe, safeAnchor] {
            if (safe && safeAnchor)
                safe->openAddPicker(*safeAnchor);
        });
        menu.addSeparator();
        const auto beforePresets = captureChainSnapshot();
        roomplugins::populatePresetMenu(
            menu, target, channelName, this,
            makeChainChangeCallback(TRANS("Load Channel Preset"), beforePresets),
            onOpenPanel);
        menu.addSeparator();
        populateFxChainPresetMenu(menu);
        if (hasAnyInsertOrAB()) {
            menu.addSeparator();
            menu.addItem(TRANS("Copy A -> B"), true, false, [safe] { if (safe) safe->copyAToB(); });
            menu.addItem(TRANS("Copy B -> A"), true, false, [safe] { if (safe) safe->copyBToA(); });
        }
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }));
    }

    void InsertRack::showContextMenu(int slot, juce::Point<int> screenPos)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const auto slots = insert->getSlots();
        const auto& info = slots[(size_t)slot];
        if (!info.plugin)
            return;

        const int occupied = insert->occupiedCount();
        const bool wasBypassed = info.bypassed;
        const auto expected = info.plugin;

        juce::Component::SafePointer<InsertRack> safe(this);
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Open Plugin UI"));
        menu.addItem(2, TRANS("Bypass"), true, wasBypassed);
        menu.addSeparator();
        menu.addItem(3, TRANS("Replace Plugin..."));
        menu.addItem(4, TRANS("Move Up"), slot > 0);
        menu.addItem(5, TRANS("Move Down"), slot + 1 < occupied);
        menu.addSeparator();
        menu.addItem(6, TRANS("Remove"));
        menu.addSeparator();

        const auto beforePresets = captureChainSnapshot();
        juce::PopupMenu presetMenu;
        roomplugins::populatePresetMenu(
            presetMenu, target, channelName, this,
            makeChainChangeCallback(TRANS("Load Channel Preset"), beforePresets),
            onOpenPanel);
        menu.addSubMenu(TRANS("Channel Presets"), presetMenu);

        juce::PopupMenu fxChainMenu;
        populateFxChainPresetMenu(fxChainMenu);
        menu.addSubMenu(TRANS("FX Chain"), fxChainMenu);

        juce::PopupMenu abMenu;
        abMenu.addItem(abIsB ? TRANS("Switch to A") : TRANS("Switch to B"), true, false, [safe] {
            if (safe)
                safe->toggleAB();
        });
        abMenu.addItem(TRANS("Copy A -> B"), true, false, [safe] {
            if (safe)
                safe->copyAToB();
        });
        abMenu.addItem(TRANS("Copy B -> A"), true, false, [safe] {
            if (safe)
                safe->copyBToA();
        });
        menu.addSubMenu(abIsB ? TRANS("A/B (B active)") : TRANS("A/B (A active)"), abMenu);

        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, slot, wasBypassed, expected](int result) {
                if (!safe || result == 0)
                    return;
                auto locked = safe->target.lock();
                if (!locked || locked->getPlugin(slot) != expected)
                    return;

                switch (result) {
                    case 1:
                        safe->openEditor(slot);
                        break;
                    case 2: {
                        auto before = safe->captureChainSnapshot();
                        locked->setBypassed(slot, !wasBypassed);
                        safe->refresh();
                        safe->recordChainChange(TRANS("Bypass Insert"), std::move(before),
                                                safe->captureChainSnapshot());
                        break;
                    }
                    case 3:
                        safe->openPickerForSlot(safe->slotList.rows[(size_t)slot], slot, true);
                        break;
                    case 4: {
                        auto before = safe->captureChainSnapshot();
                        locked->move(slot, slot - 1);
                        safe->refresh();
                        safe->recordChainChange(TRANS("Move Insert"), std::move(before),
                                                safe->captureChainSnapshot());
                        break;
                    }
                    case 5: {
                        auto before = safe->captureChainSnapshot();
                        locked->move(slot, slot + 1);
                        safe->refresh();
                        safe->recordChainChange(TRANS("Move Insert"), std::move(before),
                                                safe->captureChainSnapshot());
                        break;
                    }
                    case 6: {
                        auto before = safe->captureChainSnapshot();
                        safe->editorManager->closeFor(expected.get());
                        locked->remove(slot);
                        safe->refresh();
                        safe->recordChainChange(TRANS("Remove Insert"), std::move(before),
                                                safe->captureChainSnapshot());
                        break;
                    }
                    default:
                        break;
                }
            });
    }

    juce::String panText(double pan)
    {
        if (std::abs(pan) < 0.005)
            return "C";
        const int amount = juce::roundToInt(std::abs(pan) * 100.0);
        return (pan < 0.0 ? "L" : "R") + juce::String(amount);
    }
}
