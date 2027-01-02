#include "../Source/SonobusPluginEditor.h"
#include "../Source/SonobusTypes.h"

#include <iostream>
#include <vector>

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    SonobusAudioProcessor processor;
    {
        SonobusAudioProcessorEditor editor(processor);

        juce::ApplicationCommandManager commandManager;
        commandManager.registerAllCommandsForTarget(&editor);
        commandManager.getKeyMappings()->resetToDefaultMappings();

        juce::Array<juce::CommandID> commands;
        editor.getAllCommands(commands);
        ok &= check(!commands.isEmpty(), "editor registers at least one command");

        struct Binding {
            juce::CommandID commandID;
            juce::KeyPress key;
        };
        std::vector<Binding> seenBindings;

        for (auto cmdID : commands) {
            juce::ApplicationCommandInfo info(cmdID);
            editor.getCommandInfo(cmdID, info);

            for (const auto& kp : info.defaultKeypresses) {
                bool duplicate = false;
                for (const auto& prev : seenBindings) {
                    if (prev.key == kp) {
                        std::cerr << "FAIL: duplicate default keypress '" << kp.getTextDescription()
                                  << "' shared by commands 0x" << std::hex << prev.commandID << " and 0x" << cmdID
                                  << std::dec << '\n';
                        duplicate = true;
                        break;
                    }
                }
                ok &= !duplicate;
                seenBindings.push_back({cmdID, kp});

                const auto mappedCmd = commandManager.getKeyMappings()->findCommandForKeyPress(kp);
                ok &= check(mappedCmd == cmdID, "KeyPressMappingSet maps default keypress to owning command");
            }
        }

        // Verify Redo and ChatToggle bindings explicitly.
        const juce::KeyPress redoShiftZ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier,
                                        0);
        const juce::KeyPress ctrlY('y', juce::ModifierKeys::commandModifier, 0);
        const juce::KeyPress chatShiftC('c', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier,
                                        0);

        ok &= check(commandManager.getKeyMappings()->findCommandForKeyPress(redoShiftZ) == SonoRoomCommandIDs::Redo,
                    "Cmd/Ctrl+Shift+Z maps to Redo");
#if !JUCE_MAC
        ok &= check(commandManager.getKeyMappings()->findCommandForKeyPress(ctrlY) == SonoRoomCommandIDs::Redo,
                    "Ctrl+Y maps to Redo on non-macOS");
#else
        ok &= check(commandManager.getKeyMappings()->findCommandForKeyPress(ctrlY) == 0, "Cmd+Y is not bound on macOS");
#endif
        ok &= check(commandManager.getKeyMappings()->findCommandForKeyPress(chatShiftC) == SonobusCommands::ChatToggle,
                    "Cmd/Ctrl+Shift+C maps to ChatToggle");

        // Verify legacy state XML containing DisableKeyShortcuts and useUnivFont loads cleanly
        // without disabling keyboard shortcuts.
        juce::MemoryBlock stateBlock;
        processor.getStateInformationWithOptions(stateBlock, true, true, true);
        const auto xmlText = juce::String::fromUTF8(static_cast<const char*>(stateBlock.getData()),
                                                    static_cast<int>(stateBlock.getSize()));
        auto xml = juce::XmlDocument::parse(xmlText);
        ok &= check(xml != nullptr, "processor state serializes to XML");
        if (xml != nullptr) {
            if (auto* extraState = xml->getChildByName("ExtraState")) {
                ok &= check(!extraState->hasAttribute("DisableKeyShortcuts"),
                            "newly saved state does not emit DisableKeyShortcuts");
                ok &= check(!extraState->hasAttribute("useUnivFont"), "newly saved state does not emit useUnivFont");
                extraState->setAttribute("DisableKeyShortcuts", true);
                extraState->setAttribute("useUnivFont", true);
            } else {
                ok &= check(false, "serialized state contains ExtraState element");
            }

            const auto legacyXml = xml->toString();
            processor.setStateInformationWithOptions(
                legacyXml.toRawUTF8(), static_cast<int>(legacyXml.getNumBytesAsUTF8()), true, true, true, false);

            juce::ApplicationCommandInfo chatInfo(SonobusCommands::ChatToggle);
            editor.getCommandInfo(SonobusCommands::ChatToggle, chatInfo);
            ok &= check(chatInfo.defaultKeypresses.contains(chatShiftC),
                        "loading legacy DisableKeyShortcuts=true still keeps shortcuts active");
        }

        // PR3: Esc collapses an expanded Advanced Mixer back to the Stage.
        ok &= check(!editor.isRoomMixerExpandedForTest(), "room mixer starts collapsed to Stage");
        ok &= check(editor.setRoomMixerExpandedForTest(true), "room mixer expands via Mixer toggle");
        ok &= check(editor.isRoomMixerExpandedForTest(), "room mixer reports expanded");
        ok &= check(editor.handleRoomEscapeForTest(), "Esc is consumed while mixer is expanded");
        ok &= check(!editor.isRoomMixerExpandedForTest(), "Esc collapses mixer back to Stage");
        ok &= check(editor.setRoomMixerExpandedForTest(true), "room mixer can re-expand after Esc collapse");
        ok &= check(editor.setRoomMixerExpandedForTest(false), "room mixer can be collapsed explicitly");
    }

    if (!ok)
        return 1;

    std::cout << "test_editor_shortcuts: ok\n";
    return 0;
}
