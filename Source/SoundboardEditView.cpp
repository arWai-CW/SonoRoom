// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell



#include "SoundboardEditView.h"

#include <utility>

using namespace roomstyle;

SoundboardEditView::SoundboardEditView(std::function<void (String)> callback, const Soundboard* soundboard)
        : editModeEnabled(soundboard != nullptr),
          initialName(soundboard == nullptr ? "" : soundboard->getName()),
          submitCallback(std::move(callback))
{
    setOpaque(true);
    setLookAndFeel(&roomLookAndFeel);

    mMessageLabel = std::make_unique<Label>("messageLabel", TRANS("Name of the soundboard:"));
    mMessageLabel->setJustificationType(Justification::left);
    mMessageLabel->setFont(roomFont(12.5f, Font::bold).withExtraKerningFactor(0.05f));
    mMessageLabel->setColour(Label::textColourId, textSecondary);
    addAndMakeVisible(mMessageLabel.get());

    mInputField = std::make_unique<TextEditor>("nameInput");
    mInputField->setText(initialName);
    mInputField->setTitle(TRANS("Name"));
    mInputField->setColour(TextEditor::backgroundColourId, fieldBg);
    mInputField->setColour(TextEditor::textColourId, textPrimary);
    mInputField->setColour(TextEditor::outlineColourId, edgeControl);
    mInputField->setColour(TextEditor::focusedOutlineColourId, focusRing);
    mInputField->setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
    mInputField->setColour(TextEditor::highlightedTextColourId, textPrimary);
    mInputField->setColour(CaretComponent::caretColourId, violetAccent);
    mInputField->setFont(roomFont(15.0f));
    mInputField->setIndents(10, 8);
    mInputField->applyFontToAllText(roomFont(15.0f), true);
    mInputField->onReturnKey = [this]() {
        submitDialog();
    };
    mInputField->onEscapeKey = [this]() {
        dismissDialog();
    };
    mInputField->onTextChange = [this]() {
        if (mInputField->getText().trim().isNotEmpty()) {
            mMessageLabel->setText(TRANS("Name of the soundboard:"), dontSendNotification);
            mMessageLabel->setColour(Label::textColourId, textSecondary);
            mInputField->setColour(TextEditor::backgroundColourId, fieldBg);
        }
    };
    addAndMakeVisible(mInputField.get());

    mSubmitButton = std::make_unique<SonoTextButton>(isEditMode() ? TRANS("Rename Soundboard") : TRANS("Create Soundboard"));
    mSubmitButton->setColour(SonoTextButton::buttonColourId, violetDeep);
    mSubmitButton->setColour(SonoTextButton::outlineColourId, Colours::transparentBlack);
    mSubmitButton->setColour(TextButton::textColourOffId, textPrimary);
    mSubmitButton->setColour(TextButton::textColourOnId, textPrimary);
    mSubmitButton->onClick = [this]() {
        submitDialog();
    };
    addAndMakeVisible(mSubmitButton.get());

    mCancelButton = std::make_unique<SonoTextButton>(TRANS("Cancel"));
    mCancelButton->setColour(SonoTextButton::buttonColourId, surfaceHigh);
    mCancelButton->setColour(SonoTextButton::outlineColourId, edgeControl);
    mCancelButton->setColour(TextButton::textColourOffId, textPrimary);
    mCancelButton->setColour(TextButton::textColourOnId, textPrimary);
    mCancelButton->onClick = [this]() {
        dismissDialog();
    };
    addAndMakeVisible(mCancelButton.get());

    buttonBox.flexDirection = FlexBox::Direction::row;
    buttonBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));
    buttonBox.items.add(FlexItem(DEFAULT_VIEW_WIDTH / 4 * 2.2, CONTROL_HEIGHT, *mSubmitButton).withMargin(0).withFlex(3));
    buttonBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));
    buttonBox.items.add(FlexItem(DEFAULT_VIEW_WIDTH / 4, CONTROL_HEIGHT, *mCancelButton).withMargin(0).withFlex(1));
    buttonBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));

    contentBox.flexDirection = FlexBox::Direction::column;
    contentBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));
    contentBox.items.add(FlexItem(DEFAULT_VIEW_WIDTH, CONTROL_HEIGHT, *mMessageLabel).withMargin(0).withFlex(0));
    contentBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));
    contentBox.items.add(FlexItem(DEFAULT_VIEW_WIDTH - 24, CONTROL_HEIGHT, *mInputField).withMargin(4).withFlex(0));
    contentBox.items.add(FlexItem(ELEMENT_MARGIN, ELEMENT_MARGIN).withMargin(0));
    contentBox.items.add(FlexItem(ELEMENT_MARGIN, CONTROL_HEIGHT, buttonBox).withMargin(4).withFlex(0));

    mainBox.items.clear();
    mainBox.flexDirection = FlexBox::Direction::row;
    mainBox.items.add(FlexItem(DEFAULT_VIEW_WIDTH, ELEMENT_MARGIN, contentBox).withMargin(0).withFlex(1));
}

void SoundboardEditView::setInputName(const String & name)
{
    initialName = name;
    mInputField->setText(name, dontSendNotification);
}


String SoundboardEditView::getInputName() const
{
    return mInputField->getText();
}

SoundboardEditView::~SoundboardEditView()
{
    setLookAndFeel(nullptr);
}

void SoundboardEditView::submitDialog()
{
    auto inputtedName = mInputField->getText().trim();
    if (inputtedName.isEmpty()) {
        mInputField->setColour(TextEditor::backgroundColourId, redDestruct.withAlpha(0.35f));
        mMessageLabel->setText(TRANS("Please enter a name."), dontSendNotification);
        mMessageLabel->setColour(Label::textColourId, redMutedText);
        juce::AccessibilityHandler::postAnnouncement(
            TRANS("Please enter a name."),
            juce::AccessibilityHandler::AnnouncementPriority::medium);
        mInputField->grabKeyboardFocus();
        return;
    }

    this->initialName = inputtedName;
    mInputField->setColour(TextEditor::backgroundColourId, fieldBg);
    mMessageLabel->setText(TRANS("Name of the soundboard:"), dontSendNotification);
    mMessageLabel->setColour(Label::textColourId, textSecondary);

    submitCallback(inputtedName);
    dismissDialog();
}

void SoundboardEditView::dismissDialog()
{
    auto callOutBox = findParentComponentOfClass<CallOutBox>();
    if (callOutBox) {
        callOutBox->dismiss();
    }
}

void SoundboardEditView::paint(Graphics& g)
{
    g.fillAll(surface);
}

void SoundboardEditView::resized()
{
    mainBox.performLayout(getLocalBounds().reduced(2));
}
