#include "../Source/RoomLobbyView.h"
#include "../Source/SonobusPluginEditor.h"
#include "../Source/SonobusPluginProcessor.h"
#include "../Source/SonobusTypes.h"

#include <iostream>
#include <memory>

namespace
{
class FakeComponentPeer final : public juce::ComponentPeer
{
public:
    FakeComponentPeer(juce::Component& comp, int styleFlags)
        : juce::ComponentPeer(comp, styleFlags), bounds(comp.getBounds())
    {
    }

    void* getNativeHandle() const override { return nullptr; }
    void setVisible(bool shouldBeVisible) override { visible = shouldBeVisible; }
    void setTitle(const juce::String&) override {}
    void setBounds(const juce::Rectangle<int>& newBounds, bool isNowFullScreen) override
    {
        bounds = newBounds;
        fullScreen = isNowFullScreen;
    }
    juce::Rectangle<int> getBounds() const override { return bounds; }
    juce::Point<float> localToGlobal(juce::Point<float> relativePosition) override
    {
        return relativePosition + bounds.getPosition().toFloat();
    }
    juce::Point<float> globalToLocal(juce::Point<float> screenPosition) override
    {
        return screenPosition - bounds.getPosition().toFloat();
    }
    void setMinimised(bool shouldBeMinimised) override { minimised = shouldBeMinimised; }
    bool isMinimised() const override { return minimised; }
    bool isShowing() const override { return visible && !minimised; }
    void setFullScreen(bool shouldBeFullScreen) override { fullScreen = shouldBeFullScreen; }
    bool isFullScreen() const override { return fullScreen; }
    void setIcon(const juce::Image&) override {}
    bool contains(juce::Point<int> localPos, bool) const override { return bounds.withZeroOrigin().contains(localPos); }
    OptionalBorderSize getFrameSizeIfPresent() const override { return {}; }
    juce::BorderSize<int> getFrameSize() const override { return {}; }
    bool setAlwaysOnTop(bool) override { return true; }
    void toFront(bool) override {}
    void toBehind(juce::ComponentPeer*) override {}
    bool isFocused() const override { return true; }
    void grabFocus() override {}
    void repaint(const juce::Rectangle<int>&) override {}
    void performAnyPendingRepaintsNow() override {}
    void setAlpha(float) override {}
    juce::StringArray getAvailableRenderingEngines() override { return {"Software"}; }
    void textInputRequired(juce::Point<int>, juce::TextInputTarget&) override {}

private:
    juce::Rectangle<int> bounds;
    bool visible = true;
    bool minimised = false;
    bool fullScreen = false;
};

class TestTopWindow final : public juce::Component
{
public:
    TestTopWindow() = default;

private:
    juce::ComponentPeer* createNewPeer(int styleFlags, void*) override
    {
        return new FakeComponentPeer(*this, styleFlags);
    }
};

template <typename Fn> void walkComponents(juce::Component* root, Fn&& fn)
{
    if (!root)
        return;
    fn(root);
    for (int i = 0; i < root->getNumChildComponents(); ++i)
        walkComponents(root->getChildComponent(i), fn);
}

juce::Button* findButtonByText(juce::Component* root, const juce::String& text)
{
    juce::Button* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (found)
            return;
        if (auto* b = dynamic_cast<juce::Button*>(c)) {
            if (b->getButtonText() == text)
                found = b;
        }
    });
    return found;
}

juce::Label* findLabelByText(juce::Component* root, const juce::String& text)
{
    juce::Label* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (found)
            return;
        if (auto* l = dynamic_cast<juce::Label*>(c)) {
            if (l->getText() == text)
                found = l;
        }
    });
    return found;
}

juce::TextEditor* findTextEditorByTitle(juce::Component* root, const juce::String& title)
{
    juce::TextEditor* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (found)
            return;
        if (auto* te = dynamic_cast<juce::TextEditor*>(c)) {
            if (te->getTitle() == title)
                found = te;
        }
    });
    return found;
}

int countVisibleRecentRows(juce::Component* root)
{
    int count = 0;
    walkComponents(root, [&](juce::Component* c) {
        if (auto* b = dynamic_cast<juce::Button*>(c)) {
            if (b->getName() == "recentRoomRow" && b->isVisible())
                ++count;
        }
    });
    return count;
}

RoomLobbyView* findLobbyView(juce::Component* root)
{
    RoomLobbyView* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (!found)
            found = dynamic_cast<RoomLobbyView*>(c);
    });
    return found;
}

juce::ListBox* findListBoxByName(juce::Component* root, const juce::String& name)
{
    juce::ListBox* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (found)
            return;
        if (auto* lb = dynamic_cast<juce::ListBox*>(c)) {
            if (lb->getName() == name)
                found = lb;
        }
    });
    return found;
}

void clickButton(juce::Button* button)
{
    if (button && button->onClick)
        button->onClick();
}

void saveSnapshotIfRequested(juce::Component& comp, const juce::File& dir, const juce::String& filename)
{
    if (!dir.isDirectory())
        return;
    const auto img = comp.createComponentSnapshot(comp.getLocalBounds(), true, 2.0f);
    juce::PNGImageFormat png;
    const auto target = dir.getChildFile(filename);
    target.deleteFile();
    if (auto stream = target.createOutputStream())
        png.writeImageToStream(img, *stream);
}

class HomeProgressiveTestApp final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "SonoRoomHomeTest"; }
    const juce::String getApplicationVersion() override { return "1.0.0"; }

    void initialise(const juce::String& commandLine) override
    {
        juce::File screenshotDir;
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        for (int i = 0; i + 1 < args.size(); ++i) {
            if (args[i] == "--screenshots") {
                screenshotDir = juce::File(args[i + 1]);
                screenshotDir.createDirectory();
            }
        }

        const auto check = [this](bool condition, const char* label) {
            if (!condition) {
                std::cerr << "FAIL: " << label << '\n';
                ok = false;
            }
            return condition;
        };

        auto processor = std::make_unique<SonobusAudioProcessor>();
        processor->setLanguageOverrideCode("en");
        processor->setRoomServerAddress({});
        processor->clearRecentServerConnectionInfos();
        processor->setAooServerEnabled(false);

        auto editor = std::make_unique<SonobusAudioProcessorEditor>(*processor);
        TestTopWindow top;
        top.setBounds(0, 0, 860, 740);
        top.addAndMakeVisible(editor.get());
        editor->setBounds(top.getLocalBounds());
        top.addToDesktop(0);
        top.setVisible(true);

        // 1. First-launch Home state (no recents, blank server, built-in server off)
        check(!processor->isAooServerRunning(), "built-in server is off by default");
        check(countVisibleRecentRows(editor.get()) == 0, "no recent rows shown on first launch");
        auto* recentsHeader = findLabelByText(editor.get(), "RECENT ROOMS");
        check(recentsHeader != nullptr && !recentsHeader->isVisible(), "RECENT ROOMS header hidden when empty");
        auto* serverHelpBtn = findButtonByText(editor.get(), "Server setup help");
        check(serverHelpBtn != nullptr && serverHelpBtn->isVisible(), "Server setup help button visible");
        auto* localServerBtn = findButtonByText(editor.get(), "Enable local server (127.0.0.1:10999)");
        check(localServerBtn != nullptr && localServerBtn->isVisible(), "Enable local server button visible");
        auto* serverEditor = findTextEditorByTitle(editor.get(), "Server address");
        check(serverEditor != nullptr && serverEditor->isVisible(), "Server address editor visible");
        auto* createBtn = findButtonByText(editor.get(), "Create room");
        auto* lobbyBtn = findButtonByText(editor.get(), "Lobby");
        check(createBtn != nullptr && lobbyBtn != nullptr, "Create room and Lobby buttons exist");
        auto* nameEditor = findTextEditorByTitle(editor.get(), "Your name");
        if (nameEditor)
            nameEditor->setText("Alex", true);

        saveSnapshotIfRequested(*editor, screenshotDir, "home_initial_en.png");

        // 2. Persistent blank-server inline validation on Create room & Lobby
        const juce::String expectedMissing = "Enter a server address (host[:port]), or enable the local server below.";
        clickButton(createBtn);
        auto* missingLabel = findLabelByText(editor.get(), expectedMissing);
        check(missingLabel != nullptr && missingLabel->isVisible(), "persistent inline notice shown on blank Create");

        if (serverEditor) {
            serverEditor->setText("rehearsal.example.com:10998", true);
            if (serverEditor->onTextChange)
                serverEditor->onTextChange();
        }
        check(missingLabel != nullptr && !missingLabel->isVisible(), "inline notice clears on valid server address");

        if (serverEditor)
            serverEditor->setText("", true);
        clickButton(lobbyBtn);
        check(findLobbyView(editor.get()) != nullptr, "Lobby button opens RoomLobbyView drawer");
        clickButton(lobbyBtn);
        check(findLobbyView(editor.get()) == nullptr, "Lobby button toggles RoomLobbyView drawer closed");

        // Re-trigger blank-server inline notice via Create room before starting local server
        clickButton(createBtn);
        missingLabel = findLabelByText(editor.get(), expectedMissing);
        check(missingLabel != nullptr && missingLabel->isVisible(),
              "persistent inline notice re-shown on blank Create");

        // 3. On-demand built-in local server activation + top menu sync
        clickButton(localServerBtn);
        check(processor->isAooServerRunning(), "clicking local server button starts built-in server");
        check(serverEditor != nullptr && serverEditor->getText() == "127.0.0.1:10999",
              "starting local server fills 127.0.0.1:10999");
        check(missingLabel != nullptr && !missingLabel->isVisible(),
              "starting local server clears blank-server inline notice");
        auto* stopServerBtn = findButtonByText(editor.get(), "Stop local server");
        check(stopServerBtn != nullptr && stopServerBtn->isVisible(), "button updates to Stop local server");

        juce::ApplicationCommandInfo cmdInfo(SonobusCommands::ToggleBuiltInServer);
        editor->getCommandInfo(SonobusCommands::ToggleBuiltInServer, cmdInfo);
        check((cmdInfo.flags & juce::ApplicationCommandInfo::isTicked) != 0,
              "top menu ToggleBuiltInServer is ticked when running");

        // Toggle off from top menu -> Home UI must sync immediately
        juce::ApplicationCommandTarget::InvocationInfo inv(SonobusCommands::ToggleBuiltInServer);
        editor->perform(inv);
        check(!processor->isAooServerRunning(), "top menu toggle stops built-in server");
        localServerBtn = findButtonByText(editor.get(), "Enable local server (127.0.0.1:10999)");
        check(localServerBtn != nullptr && localServerBtn->isVisible(),
              "Home button syncs back to Enable local server after menu toggle");

        // 4. Simulate port 10999 failure (socket already bound)
        {
            juce::StreamingSocket tcpBlocker;
            juce::DatagramSocket udpBlocker(false);
            const bool tcpBound = tcpBlocker.createListener(10999, "0.0.0.0");
            const bool udpBound = udpBlocker.bindToPort(10999);
            if (tcpBound || udpBound) {
                if (serverEditor)
                    serverEditor->setText("custom.host:10998", true);
                clickButton(localServerBtn);
                check(!processor->isAooServerRunning(), "server fails to start when port 10999 is occupied");
                check(!processor->isAooServerEnabled(), "isAooServerEnabled rolled back to false on startup failure");
                check(serverEditor != nullptr && serverEditor->getText() == "custom.host:10998",
                      "server field preserved on port 10999 failure");
                auto* errLabel = findLabelByText(
                    editor.get(),
                    "Could not start the built-in server on port 10999. Another app may be using that port.");
                check(errLabel != nullptr && errLabel->isVisible(), "persistent port-10999 error notice visible");
                juce::ApplicationCommandInfo failedCmdInfo(SonobusCommands::ToggleBuiltInServer);
                editor->getCommandInfo(SonobusCommands::ToggleBuiltInServer, failedCmdInfo);
                check((failedCmdInfo.flags & juce::ApplicationCommandInfo::isTicked) == 0,
                      "menu command not ticked after startup failure");
            }
            tcpBlocker.close();
            udpBlocker.shutdown();
        }

        // 5. Recent rooms shown (max 3) & View all opens RoomLobbyView Recents tab with blank server
        if (serverEditor)
            serverEditor->setText("", true);
        for (int i = 1; i <= 4; ++i) {
            AooServerConnectionInfo recent{};
            recent.groupName = "Band Studio " + juce::String(i);
            recent.serverHost = "studio" + juce::String(i) + ".example.com";
            recent.serverPort = 10998;
            recent.userName = "Alex";
            processor->addRecentServerConnectionInfo(recent);
        }
        editor->refreshSimpleRoomHomeData();
        check(countVisibleRecentRows(editor.get()) == 3, "Home displays at most 3 recent rooms");
        auto* viewAllBtn = findButtonByText(editor.get(), "View all");
        check(viewAllBtn != nullptr && viewAllBtn->isVisible(), "View all button visible when recents exist");

        clickButton(viewAllBtn);
        auto* lobbyView = findLobbyView(editor.get());
        check(lobbyView != nullptr && lobbyView->isVisible(),
              "View all opens RoomLobbyView drawer even when Home server field is blank");
        auto* recentsList = findListBoxByName(lobbyView, "recentslist");
        check(recentsList != nullptr && recentsList->isVisible(),
              "View all selects the Recents tab inside RoomLobbyView");
        if (lobbyView && lobbyView->onRequestClose)
            lobbyView->onRequestClose();
        check(findLobbyView(editor.get()) == nullptr, "RoomLobbyView drawer closes cleanly");

        // 6. Switch to Traditional Chinese (zh-hant), start local server, capture screenshot
        editor->applyLanguageLive("zh-hant");
        check(findLabelByText(editor.get(), juce::String::fromUTF8("最近房間")) != nullptr,
              "zh-hant RECENT ROOMS translated");
        auto* zhLocalBtn = findButtonByText(editor.get(), juce::String::fromUTF8("啟用本機伺服器（127.0.0.1:10999）"));
        check(zhLocalBtn != nullptr && zhLocalBtn->isVisible(), "zh-hant local server button translated");
        clickButton(zhLocalBtn);
        check(processor->isAooServerRunning(), "local server starts in zh-hant");
        top.setBounds(0, 0, 860, 860);
        editor->setBounds(top.getLocalBounds());
        saveSnapshotIfRequested(*editor, screenshotDir, "home_recents_local_zh_hant.png");

        // 7. Open Server Setup Help drawer in zh-hant + show blank server notice
        if (auto* zhStopBtn = findButtonByText(editor.get(), juce::String::fromUTF8("停止本機伺服器")))
            clickButton(zhStopBtn);
        if (serverEditor)
            serverEditor->setText("", true);
        if (auto* zhCreateBtn = findButtonByText(editor.get(), juce::String::fromUTF8("建立房間")))
            clickButton(zhCreateBtn);
        auto* zhHelpBtn = findButtonByText(editor.get(), juce::String::fromUTF8("伺服器設定說明"));
        check(zhHelpBtn != nullptr && zhHelpBtn->isVisible(), "zh-hant Server setup help button visible");
        clickButton(zhHelpBtn);
        check(findLabelByText(editor.get(),
                              juce::String::fromUTF8("SonoRoom 不內建預設公開雲端伺服器，預設連線連接埠為 10998。")) !=
                  nullptr,
              "Server setup help drawer displays localized intro");
        top.setBounds(0, 0, 980, 820);
        editor->setBounds(top.getLocalBounds());
        saveSnapshotIfRequested(*editor, screenshotDir, "home_server_help_drawer_zh_hant.png");
        clickButton(zhHelpBtn); // toggle closed

        // 8. Minimum window size (320 x 340) layout & scrollability check
        top.setBounds(0, 0, 320, 340);
        editor->setBounds(top.getLocalBounds());
        auto* zhMicBtn = findButtonByText(editor.get(), juce::String::fromUTF8("麥克風測試"));
        auto* zhAudioBtn = findButtonByText(editor.get(), juce::String::fromUTF8("音訊設定"));
        check(zhMicBtn != nullptr && zhAudioBtn != nullptr, "footer buttons exist at 320x340");
        if (zhMicBtn && zhAudioBtn) {
            check(!zhMicBtn->getBounds().intersects(zhAudioBtn->getBounds()),
                  "Mic test and Audio settings do not overlap at 320x340");
            check(zhMicBtn->getParentComponent() != nullptr &&
                      zhMicBtn->getBottom() <= zhMicBtn->getParentComponent()->getHeight(),
                  "footer buttons fit within scrollable HomeContent at 320x340");
        }
        saveSnapshotIfRequested(*editor, screenshotDir, "home_min_320x340.png");

        processor->setAooServerEnabled(false);
        top.removeFromDesktop();
        editor.reset();
        processor.reset();

        setApplicationReturnValue(ok ? 0 : 1);
        quit();
    }

    void shutdown() override {}

private:
    bool ok = true;
};
} // namespace

// Define an explicit console main() rather than START_JUCE_APPLICATION:
// CMake builds this CTest executable with /SUBSYSTEM:CONSOLE on Windows, while
// SonoBus compiles juce_events without _CONSOLE (so START_JUCE_APPLICATION would
// emit WinMain instead of main, and JUCEApplicationBase::main(argc, argv) is not
// compiled into SonoBus on Windows).
int main(int argc, char* argv[])
{
    juce::JUCEApplicationBase::createInstance = []() -> juce::JUCEApplicationBase* {
        return new HomeProgressiveTestApp();
    };
#if JUCE_WINDOWS
    (void)argc;
    (void)argv;
    return juce::JUCEApplicationBase::main();
#else
    return juce::JUCEApplicationBase::main(argc, const_cast<const char**>(argv));
#endif
}
