// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomPluginScan.h"
#include "RoomStyle.h"

namespace roomplugins
{
// Whitespace-tokenised, case-insensitive matcher. Every token must appear in
// the combined searchable text (name, manufacturer, format, category).
inline bool matchesPluginQuery(const juce::PluginDescription& desc, const juce::String& query)
{
    const auto trimmed = query.trim();
    if (trimmed.isEmpty())
        return true;

    const auto haystack = (desc.name + " " + desc.manufacturerName + " "
                           + desc.pluginFormatName + " " + desc.category).toLowerCase();
    const auto tokens = juce::StringArray::fromTokens(trimmed.toLowerCase(), " \t", "");
    for (const auto& token : tokens)
        if (!haystack.contains(token))
            return false;
    return true;
}

// Searchable plugin list: filter bar on top, scrollable rows below. Typing
// filters instantly, arrows in the search field move the selection without
// losing focus, Enter/double-click/action button activate the selection.
class PluginPicker final : public juce::Component, private juce::ListBoxModel
{
public:
    PluginPicker()
    {
        searchBox.setTextToShowWhenEmpty(TRANS("Filter plugins..."), roomstyle::textMuted);
        searchBox.onTextChange = [this] { applyFilter(true); };
        searchBox.onKeyIntercept = [this](const juce::KeyPress& key) { return handleSearchKey(key); };

        clearButton.setButtonText(juce::String::fromUTF8("\xC3\x97")); // multiplication x
        clearButton.setTooltip(TRANS("Clear filter"));
        clearButton.onClick = [this] {
            searchBox.clear();
            applyFilter(true);
            searchBox.grabKeyboardFocus();
        };

        actionButton.onClick = [this] { activateSelection(); };

        countLabel.setFont(roomstyle::roomFont(11.5f));
        countLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
        countLabel.setJustificationType(juce::Justification::centredRight);

        list.setModel(this);
        list.setRowHeight(24);
        list.setColour(juce::ListBox::backgroundColourId, roomstyle::surface);
        list.setColour(juce::ListBox::outlineColourId, roomstyle::edge);

        list.messageForEmptyArea = [this] {
            return all.isEmpty() ? emptyText
                   : filtered.isEmpty() ? TRANS("No matching plugins") : juce::String();
        };

        for (auto* control : std::initializer_list<juce::Component*>{
                &searchBox, &countLabel, &clearButton, &actionButton, &list})
            addAndMakeVisible(control);
        clearButton.setVisible(false);
        updateCountLabel();
        updateActionButton();
    }

    // ------------------------------------------------------------------
    void setPlugins(const juce::Array<juce::PluginDescription>& allPlugins)
    {
        all = allPlugins;
        applyFilter(false);
    }

    void setPlaceholder(const juce::String& text)
    {
        searchBox.setTextToShowWhenEmpty(text, roomstyle::textMuted);
    }

    void setEmptyText(const juce::String& text)
    {
        emptyText = text;
        list.repaint();
    }

    void setActionButtonText(const juce::String& text)
    {
        actionButton.setButtonText(text);
    }

    void setSelectedIdentifier(const juce::String& identifier)
    {
        if (highlightedIdentifier == identifier)
            return;
        highlightedIdentifier = identifier;
        list.repaint();
    }

    void setPickerEnabled(bool shouldBeEnabled)
    {
        enabled = shouldBeEnabled;
        searchBox.setEnabled(enabled);
        clearButton.setEnabled(enabled);
        list.setEnabled(enabled);
        updateActionButton();
    }

    int getFilteredCount() const { return filtered.size(); }

    void focusSearch() { searchBox.grabKeyboardFocus(); }

    std::function<void(const juce::PluginDescription&)> onActivate;

    // ------------------------------------------------------------------
    void resized() override
    {
        auto area = getLocalBounds();
        auto bar = area.removeFromTop(26);
        actionButton.setBounds(bar.removeFromRight(64).reduced(2, 1));
        countLabel.setBounds(bar.removeFromRight(46).reduced(2, 1));
        clearButton.setBounds(bar.removeFromRight(22).reduced(0, 1));
        searchBox.setBounds(bar.reduced(0, 1));
        area.removeFromTop(4);
        list.setBounds(area);
    }

private:
    // Intercepted before the editor consumes keys, so arrows never move the
    // caret or leave the field: they steer the list selection instead.
    bool handleSearchKey(const juce::KeyPress& key)
    {
        if (key.isKeyCode(juce::KeyPress::upKey)) {
            moveSelection(-1);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::downKey)) {
            moveSelection(1);
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::returnKey)) {
            activateSelection();
            return true;
        }
        if (key.isKeyCode(juce::KeyPress::escapeKey)) {
            if (searchBox.getText().isNotEmpty()) {
                searchBox.clear();
                applyFilter(true);
                return true;
            }
            return false;
        }
        return false;
    }

    void applyFilter(bool resetSelectionToFirst)
    {
        const auto query = searchBox.getText();
        const auto previouslySelected = selectedRow >= 0 && selectedRow < filtered.size()
            ? filtered.getReference(selectedRow).createIdentifierString() : juce::String();

        filtered.clearQuick();
        for (const auto& desc : all)
            if (matchesPluginQuery(desc, query))
                filtered.add(desc);

        list.updateContent();

        int newSelection = -1;
        if (!filtered.isEmpty()) {
            if (resetSelectionToFirst) {
                newSelection = 0;
            } else if (previouslySelected.isNotEmpty()) {
                for (int i = 0; i < filtered.size(); ++i) {
                    if (filtered.getReference(i).createIdentifierString() == previouslySelected) {
                        newSelection = i;
                        break;
                    }
                }
            }
        }

        selectedRow = newSelection;
        list.selectRow(newSelection);
        if (newSelection >= 0)
            list.scrollToEnsureRowIsOnscreen(newSelection);

        clearButton.setVisible(query.isNotEmpty());
        updateCountLabel();
        updateActionButton();
        list.repaint();
    }

    void moveSelection(int delta)
    {
        if (filtered.isEmpty())
            return;
        const int current = selectedRow >= 0 ? selectedRow : (delta > 0 ? -1 : filtered.size());
        const int next = juce::jlimit(0, filtered.size() - 1, current + delta);
        selectedRow = next;
        list.selectRow(next);
        list.scrollToEnsureRowIsOnscreen(next);
    }

    void activateSelection()
    {
        if (enabled && selectedRow >= 0 && selectedRow < filtered.size() && onActivate)
            onActivate(filtered.getReference(selectedRow));
    }

    void updateCountLabel()
    {
        const int total = all.size();
        const int shown = filtered.size();
        countLabel.setText(searchBox.getText().trim().isEmpty() ? juce::String(total)
                           : juce::String(shown) + " / " + juce::String(total),
                           juce::dontSendNotification);
    }

    void updateActionButton()
    {
        actionButton.setEnabled(enabled && selectedRow >= 0 && selectedRow < filtered.size());
    }

    // -- ListBoxModel ----------------------------------------------------
    int getNumRows() override { return filtered.size(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, filtered.size()))
            return;

        const auto& desc = filtered.getReference(row);
        if (selected) {
            g.setColour(roomstyle::violetDeep.withAlpha(0.55f));
            g.fillRect(0, 0, width, height);
        }

        const bool highlighted = highlightedIdentifier.isNotEmpty()
            && desc.createIdentifierString() == highlightedIdentifier;
        const float alpha = enabled ? 1.0f : 0.45f;

        auto area = juce::Rectangle<int>(8, 0, width - 16, height);
        g.setFont(roomstyle::roomFont(13.0f, highlighted ? juce::Font::bold : juce::Font::plain));
        g.setColour((highlighted ? roomstyle::violetAccent
                    : selected ? roomstyle::textPrimary : roomstyle::textPrimary).withMultipliedAlpha(alpha));

        juce::String badge = desc.manufacturerName;
        if (badge.isNotEmpty() && desc.pluginFormatName.isNotEmpty())
            badge += juce::String::fromUTF8(" \xC2\xB7 ");
        badge += desc.pluginFormatName;

        const int badgeWidth = juce::jmin(roomstyle::roomFont(11.0f).getStringWidth(badge) + 12,
                                          area.getWidth() / 2);
        const int nameWidth = juce::jmax(0, area.getWidth() - badgeWidth);
        g.setFont(roomstyle::roomFont(13.0f, highlighted ? juce::Font::bold : juce::Font::plain));
        g.drawText(desc.name, area.withWidth(nameWidth),
                   juce::Justification::centredLeft, true);

        g.setFont(roomstyle::roomFont(11.0f));
        g.setColour((highlighted ? roomstyle::violetAccent : roomstyle::textMuted).withMultipliedAlpha(alpha));
        g.drawText(badge, area.withTrimmedLeft(nameWidth), juce::Justification::centredRight, true);

        if (highlighted) {
            g.setColour(roomstyle::violetAccent.withMultipliedAlpha(alpha));
            g.fillRect(0, 0, 3, height);
        }
    }

    void listBoxItemClicked(int row, const juce::MouseEvent&) override
    {
        selectedRow = row;
        updateActionButton();
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override
    {
        selectedRow = row;
        updateActionButton();
        activateSelection();
    }

    void returnKeyPressed(int row) override
    {
        selectedRow = row;
        updateActionButton();
        activateSelection();
    }

    void selectedRowsChanged(int lastRow) override
    {
        selectedRow = lastRow;
        updateActionButton();
    }

    // List box that paints the empty/no-match message centred in its body.
    class PickerList final : public juce::ListBox
    {
    public:
        std::function<juce::String()> messageForEmptyArea;

        void paintOverChildren(juce::Graphics& g) override
        {
            juce::ListBox::paintOverChildren(g);
            auto* model = getListBoxModel();
            if (!messageForEmptyArea || (model != nullptr && model->getNumRows() > 0))
                return;
            const auto message = messageForEmptyArea();
            if (message.isEmpty())
                return;
            g.setColour(roomstyle::textMuted);
            g.setFont(roomstyle::roomFont(12.5f));
            g.drawText(message, getLocalBounds().reduced(10), juce::Justification::centred, true);
        }
    };

    // Text editor that forwards keys to an interceptor before consuming them.
    class SearchEditor final : public juce::TextEditor
    {
    public:
        std::function<bool(const juce::KeyPress&)> onKeyIntercept;

        bool keyPressed(const juce::KeyPress& key) override
        {
            if (onKeyIntercept && onKeyIntercept(key))
                return true;
            return juce::TextEditor::keyPressed(key);
        }
    };

    juce::Array<juce::PluginDescription> all, filtered;
    juce::String emptyText = TRANS("No plugins found");
    juce::String highlightedIdentifier;
    SearchEditor searchBox;
    juce::Label countLabel;
    juce::TextButton clearButton, actionButton;
    PickerList list;
    int selectedRow = -1;
    bool enabled = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginPicker)
};

} // namespace roomplugins
