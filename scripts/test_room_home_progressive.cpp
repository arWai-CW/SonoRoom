#include "../Source/RoomLiveMode.h"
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

juce::Button* findVisibleButtonByText(juce::Component* root, const juce::String& text)
{
    juce::Button* found = nullptr;
    walkComponents(root, [&](juce::Component* c) {
        if (found)
            return;
        if (auto* b = dynamic_cast<juce::Button*>(c)) {
            if (b->isVisible() && b->getButtonText() == text)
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
        processor->setCurrentUsername({});
        processor->setAooServerEnabled(false);

        auto editor = std::make_unique<SonobusAudioProcessorEditor>(*processor);
        TestTopWindow top;
        top.setBounds(0, 0, 860, 740);
        top.addAndMakeVisible(editor.get());
        editor->setBounds(top.getLocalBounds());
        top.addToDesktop(0);
        top.setVisible(true);

        // 1. First-launch Home: collapsed Create Room, hidden recents and identity editor
        check(!processor->isAooServerRunning(), "built-in server is off by default");
        check(countVisibleRecentRows(editor.get()) == 0, "no recent rows shown on first launch");
        auto* recentsHeader = findLabelByText(editor.get(), "Recent rooms");
        check(recentsHeader != nullptr && !recentsHeader->isVisible(), "Recent rooms header hidden when empty");
        auto* createToggle = findButtonByText(editor.get(), "+ Create a room");
        check(createToggle != nullptr && createToggle->isVisible(), "+ Create a room toggle visible on first launch");
        auto* serverHelpBtn = findButtonByText(editor.get(), "Server setup help");
        check(serverHelpBtn != nullptr && !serverHelpBtn->isVisible(), "Server setup help hidden while collapsed");
        auto* localServerBtn = findButtonByText(editor.get(), "Enable local server (127.0.0.1:10999)");
        check(localServerBtn != nullptr && !localServerBtn->isVisible(), "local server button hidden while collapsed");
        auto* serverEditor = findTextEditorByTitle(editor.get(), "Server address");
        check(serverEditor != nullptr && !serverEditor->isVisible(), "Server address editor hidden while collapsed");
        auto* createBtn = findButtonByText(editor.get(), "Create room");
        auto* lobbyBtn = findButtonByText(editor.get(), "Lobby");
        check(createBtn != nullptr && !createBtn->isVisible(), "Create room button hidden while collapsed");
        check(lobbyBtn != nullptr, "Lobby button exists");
        auto* nameEditor = findTextEditorByTitle(editor.get(), "Your name");
        check(nameEditor != nullptr, "name editor exists");
        auto* initialChip = findVisibleButtonByText(editor.get(), "Change");
        if (initialChip != nullptr) {
            // A persisted/system default name shows the compact identity chip; Change clears it back to the field.
            clickButton(initialChip);
            check(nameEditor->isVisible(), "Change swaps identity chip back to inline name editor");
            nameEditor->setText("", true);
            if (nameEditor->onReturnKey)
                nameEditor->onReturnKey();
        }
        check(nameEditor->isVisible(), "name editor visible when no saved name");
        check(findLabelByText(editor.get(), "Your name") != nullptr, "name field label shown when no saved name");

        // Identity row: save name -> compact chip, Change -> inline edit, Esc cancels, Enter saves
        nameEditor->setText("Alex", true);
        if (nameEditor->onFocusLost)
            nameEditor->onFocusLost();
        auto* identityChip = findLabelByText(editor.get(), "Joining as Alex");
        check(identityChip != nullptr && identityChip->isVisible(), "identity chip shown after saving name");
        check(!nameEditor->isVisible(), "name editor hidden when identity chip shown");
        auto* changeBtn = findButtonByText(editor.get(), "Change");
        check(changeBtn != nullptr && changeBtn->isVisible(), "Change button visible with saved name");
        clickButton(changeBtn);
        check(nameEditor->isVisible(), "Change swaps identity chip back to inline name editor");
        nameEditor->setText("Changed", true);
        if (nameEditor->onEscapeKey)
            nameEditor->onEscapeKey();
        identityChip = findLabelByText(editor.get(), "Joining as Alex");
        check(identityChip != nullptr && identityChip->isVisible(), "Esc cancels identity edit");
        check(!nameEditor->isVisible(), "name editor hidden after Esc cancels identity edit");
        clickButton(findButtonByText(editor.get(), "Change"));
        nameEditor->setText("Bob", true);
        if (nameEditor->onReturnKey)
            nameEditor->onReturnKey();
        identityChip = findLabelByText(editor.get(), "Joining as Bob");
        check(identityChip != nullptr && identityChip->isVisible(), "Enter saves edited identity name");
        check(!nameEditor->isVisible(), "name editor hidden after Enter saves identity");

        saveSnapshotIfRequested(*editor, screenshotDir, "home_initial_en.png");

        // 2. Progressive Create Room disclosure
        clickButton(createToggle);
        auto* expandedToggle = findButtonByText(editor.get(), "- Create a room");
        check(expandedToggle != nullptr && expandedToggle->isVisible(), "toggle updates to - Create a room");
        auto* roomNameEditor = findTextEditorByTitle(editor.get(), "Room name");
        check(roomNameEditor != nullptr && roomNameEditor->isVisible(),
              "optional Room name input visible when Create Room expands");
        check(createBtn != nullptr && createBtn->isVisible(), "Create room button visible when expanded");
        check(serverEditor != nullptr && !serverEditor->isVisible(), "server editor hidden until Use another server");
        check(serverHelpBtn != nullptr && !serverHelpBtn->isVisible(),
              "Server setup help hidden until Use another server");
        auto* useAnotherBtn = findButtonByText(editor.get(), "Use another server");
        check(useAnotherBtn != nullptr && useAnotherBtn->isVisible(), "Use another server sub-toggle visible");
        clickButton(useAnotherBtn);
        check(serverEditor != nullptr && serverEditor->isVisible(), "Use another server reveals editable server input");
        check(serverHelpBtn != nullptr && serverHelpBtn->isVisible(), "Server setup help visible with custom server");
        localServerBtn = findButtonByText(editor.get(), "Enable local server (127.0.0.1:10999)");
        check(localServerBtn != nullptr && localServerBtn->isVisible(), "local server chip visible with custom server");
        serverEditor->setText("rehearsal.example.com:10998", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        clickButton(useAnotherBtn);
        check(!serverEditor->isVisible(), "Use another server collapses editable server input");
        clickButton(useAnotherBtn);
        check(serverEditor->isVisible() && serverEditor->getText() == "rehearsal.example.com:10998",
              "custom server edit preserved across collapse/expand");

        // 3. Persistent blank-server inline validation on Create room & Lobby
        const juce::String expectedMissing = "Enter a server address";
        serverEditor->setText("", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        clickButton(createBtn);
        auto* missingLabel = findLabelByText(editor.get(), expectedMissing);
        check(missingLabel != nullptr && missingLabel->isVisible(), "persistent inline notice shown on blank Create");

        serverEditor->setText("not a host", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        auto* invalidLabel = findLabelByText(editor.get(), "That server address isn't valid");
        check(invalidLabel != nullptr && invalidLabel->isVisible(), "inline invalid-address notice shown");

        serverEditor->setText("rehearsal.example.com:10998", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        check(missingLabel != nullptr && !missingLabel->isVisible(), "inline notice clears on valid server address");
        check(invalidLabel != nullptr && !invalidLabel->isVisible(), "invalid notice clears on valid server address");

        serverEditor->setText("", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        clickButton(lobbyBtn);
        check(findLobbyView(editor.get()) != nullptr, "Lobby button opens RoomLobbyView drawer");
        clickButton(lobbyBtn);
        check(findLobbyView(editor.get()) == nullptr, "Lobby button toggles RoomLobbyView drawer closed");

        // Re-trigger blank-server inline notice via Create room before starting local server
        clickButton(createBtn);
        missingLabel = findLabelByText(editor.get(), expectedMissing);
        check(missingLabel != nullptr && missingLabel->isVisible(),
              "persistent inline notice re-shown on blank Create");

        // 4. On-demand built-in local server activation + top menu sync
        localServerBtn = findButtonByText(editor.get(), "Enable local server (127.0.0.1:10999)");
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

        // 5. Simulate port 10999 failure (socket already bound)
        {
            juce::StreamingSocket tcpBlocker;
            juce::DatagramSocket udpBlocker(false);
            const bool tcpBound = tcpBlocker.createListener(10999, "0.0.0.0");
            const bool udpBound = udpBlocker.bindToPort(10999);
            if (tcpBound || udpBound) {
                serverEditor->setText("custom.host:10998", true);
                if (serverEditor->onTextChange)
                    serverEditor->onTextChange();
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

        // 6. Recent rooms: 7-day pruning, 20-entry cap, Home max 3, no server host exposure
        const int64 nowMs = juce::Time::currentTimeMillis();
        {
            AooServerConnectionInfo stale{};
            stale.groupName = "StaleRoom";
            stale.roomTitle = "Stale Room";
            stale.serverHost = "stale.example.com";
            stale.serverPort = 10998;
            stale.userName = "Bob";
            stale.timestamp = nowMs - 8LL * 24LL * 60LL * 60LL * 1000LL;
            processor->addRecentServerConnectionInfo(stale);
            juce::Array<AooServerConnectionInfo> afterStale;
            check(processor->getRecentServerConnectionInfos(afterStale) == 0,
                  "recent rooms older than 7 days are pruned on add/get");
        }
        for (int i = 1; i <= 25; ++i) {
            AooServerConnectionInfo recent{};
            recent.groupName = "Cap Room " + juce::String(i);
            recent.serverHost = "cap" + juce::String(i) + ".example.com";
            recent.serverPort = 10998;
            recent.userName = "Bob";
            recent.timestamp = nowMs - (int64)(i * 1000);
            processor->addRecentServerConnectionInfo(recent);
        }
        {
            juce::Array<AooServerConnectionInfo> capped;
            check(processor->getRecentServerConnectionInfos(capped) == 20, "recent rooms cap at 20 entries");
        }
        processor->clearRecentServerConnectionInfos();
        {
            juce::Array<AooServerConnectionInfo> cleared;
            check(processor->getRecentServerConnectionInfos(cleared) == 0,
                  "clearRecentServerConnectionInfos empties list");
        }
        for (int i = 1; i <= 4; ++i) {
            AooServerConnectionInfo recent{};
            recent.groupName = "room" + juce::String(i) + "code";
            recent.roomTitle = "Band Room " + juce::String(i);
            recent.serverHost = "hidden" + juce::String(i) + ".example.com";
            recent.serverPort = 10998;
            recent.userName = "Bob";
            recent.timestamp = nowMs - (int64)(i * 60000);
            processor->addRecentServerConnectionInfo(recent);
        }
        serverEditor->setText("", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
        editor->refreshSimpleRoomHomeData();
        check(countVisibleRecentRows(editor.get()) == 3, "Home displays at most 3 recent rooms");
        recentsHeader = findLabelByText(editor.get(), "Recent rooms");
        check(recentsHeader != nullptr && recentsHeader->isVisible(), "Recent rooms header visible when populated");
        bool recentLeaksServer = false;
        bool recentShowsTitle = false;
        walkComponents(editor.get(), [&](juce::Component* c) {
            if (auto* b = dynamic_cast<juce::Button*>(c)) {
                if (b->getName() == "recentRoomRow" && b->isVisible()) {
                    const juce::StringArray strings{b->getButtonText(), b->getTitle(), b->getTooltip()};
                    for (const auto& s : strings) {
                        if (s.contains("hidden") || s.contains(".example.com") || s.contains("10998"))
                            recentLeaksServer = true;
                    }
                    if (b->getTitle().contains("Band Room"))
                        recentShowsTitle = true;
                }
            }
        });
        check(!recentLeaksServer, "Home recent rows and tooltips never expose server host or port");
        check(recentShowsTitle, "Home recent row title includes stored room name");
        auto* viewAllBtn = findButtonByText(editor.get(), "View all");
        check(viewAllBtn != nullptr && viewAllBtn->isVisible(), "View all button visible when recents exist");

        // 7. View all opens RoomLobbyView Recents tab with 7-day note + inline clear confirm
        clickButton(viewAllBtn);
        auto* lobbyView = findLobbyView(editor.get());
        check(lobbyView != nullptr && lobbyView->isVisible(),
              "View all opens RoomLobbyView drawer even when Home server field is blank");
        auto* recentsList = findListBoxByName(lobbyView, "recentslist");
        check(recentsList != nullptr && recentsList->isVisible(),
              "View all selects the Recents tab inside RoomLobbyView");
        check(findLabelByText(lobbyView, "Rooms unused for 7 days are removed automatically.") != nullptr,
              "Lobby Recents shows 7-day auto-prune note");
        check(findLabelByText(lobbyView, "You can still rejoin with the room code after clearing.") != nullptr,
              "Lobby Recents shows rejoin note");
        auto* lobbyClearAll = findVisibleButtonByText(lobbyView, "Clear all");
        check(lobbyClearAll != nullptr, "Lobby Recents shows Clear all button");
        if (lobbyClearAll) {
            clickButton(lobbyClearAll);
            auto* lobbyConfirmLabel = findLabelByText(lobbyView, "Clear all rooms?");
            check(lobbyConfirmLabel != nullptr && lobbyConfirmLabel->isVisible(),
                  "Lobby Clear all uses inline confirmation, not modal");
            auto* lobbyConfirmBtn = findVisibleButtonByText(lobbyView, "Clear");
            auto* lobbyCancelBtn = findVisibleButtonByText(lobbyView, "Cancel");
            check(lobbyConfirmBtn != nullptr && lobbyCancelBtn != nullptr,
                  "Lobby inline confirmation exposes Clear and Cancel");
            if (lobbyCancelBtn)
                clickButton(lobbyCancelBtn);
            check(lobbyConfirmLabel != nullptr && !lobbyConfirmLabel->isVisible(),
                  "Lobby Cancel dismisses inline confirmation");
            check(findVisibleButtonByText(lobbyView, "Clear all") != nullptr, "Lobby Clear all restored after cancel");
        }
        if (lobbyView && lobbyView->onRequestClose)
            lobbyView->onRequestClose();
        check(findLobbyView(editor.get()) == nullptr, "RoomLobbyView drawer closes cleanly");

        // 8. Switch to Traditional Chinese (zh-hant), start local server, capture screenshot
        editor->applyLanguageLive("zh-hant");
        auto* zhRecentsHeader = findLabelByText(editor.get(), juce::String::fromUTF8("最近房間"));
        check(zhRecentsHeader != nullptr && zhRecentsHeader->isVisible(), "zh-hant Recent rooms translated");
        auto* zhLocalBtn = findButtonByText(editor.get(), juce::String::fromUTF8("啟用本機伺服器（127.0.0.1:10999）"));
        check(zhLocalBtn != nullptr && zhLocalBtn->isVisible(), "zh-hant local server button translated");
        clickButton(zhLocalBtn);
        check(processor->isAooServerRunning(), "local server starts in zh-hant");
        top.setBounds(0, 0, 860, 860);
        editor->setBounds(top.getLocalBounds());
        saveSnapshotIfRequested(*editor, screenshotDir, "home_recents_local_zh_hant.png");

        // 9. Open Server Setup Help drawer in zh-hant + show blank server notice
        if (auto* zhStopBtn = findButtonByText(editor.get(), juce::String::fromUTF8("停止本機伺服器")))
            clickButton(zhStopBtn);
        serverEditor->setText("", true);
        if (serverEditor->onTextChange)
            serverEditor->onTextChange();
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

        // 10. Minimum window size (320 x 340) layout & scrollability check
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

        // 11. Home Clear all inline confirmation: cancel then confirm removes all rows
        editor->applyLanguageLive("en");
        top.setBounds(0, 0, 860, 740);
        editor->setBounds(top.getLocalBounds());
        check(countVisibleRecentRows(editor.get()) == 3, "Home recent rows still visible before Clear all");
        auto* homeClearAll = findVisibleButtonByText(editor.get(), "Clear all");
        check(homeClearAll != nullptr, "Home shows Clear all when recents exist");
        if (homeClearAll) {
            clickButton(homeClearAll);
            auto* homeConfirmLabel = findLabelByText(editor.get(), "Clear all rooms?");
            check(homeConfirmLabel != nullptr && homeConfirmLabel->isVisible(),
                  "Home Clear all shows inline confirmation");
            auto* homeCancelBtn = findVisibleButtonByText(editor.get(), "Cancel");
            check(homeCancelBtn != nullptr, "Home inline confirmation exposes Cancel");
            if (homeCancelBtn)
                clickButton(homeCancelBtn);
            check(homeConfirmLabel != nullptr && !homeConfirmLabel->isVisible(),
                  "Home Cancel dismisses inline confirmation");
            check(findVisibleButtonByText(editor.get(), "Clear all") != nullptr,
                  "Home Clear all restored after cancel");
            clickButton(findVisibleButtonByText(editor.get(), "Clear all"));
            auto* homeClearBtn = findVisibleButtonByText(editor.get(), "Clear");
            check(homeClearBtn != nullptr, "Home inline confirmation exposes Clear");
            if (homeClearBtn)
                clickButton(homeClearBtn);
            check(countVisibleRecentRows(editor.get()) == 0, "Home Clear removes all recent rows");
            juce::Array<AooServerConnectionInfo> clearedAfterHome;
            check(processor->getRecentServerConnectionInfos(clearedAfterHome) == 0,
                  "Home Clear all clears processor recents");
            auto* hiddenHeader = findLabelByText(editor.get(), "Recent rooms");
            check(hiddenHeader != nullptr && !hiddenHeader->isVisible(),
                  "Recent rooms header hidden after Clear all empties list");
        }

        // 12. Persistent Live mode: top-bar toggle, fixed-width masking,
        //     hold-to-peek, recent-row masking, and no destructive refresh.
        {
            processor->setLiveModeEnabled(false);
            editor->refreshSimpleRoomHomeData();
            auto* liveBtn = findButtonByText(editor.get(), "Live mode");
            check(liveBtn != nullptr && liveBtn->isVisible(), "Live mode button visible in Home top bar");

            const juce::String rawCode = "roomABCD1234";
            const juce::String rawCodeDigits = "ABCD1234";
            const juce::String maskedCode = juce::String::fromUTF8(roomlivemode::maskedRoomCode().c_str());
            const juce::String rawServer = "rehearsal.example.com:10998";
            const juce::String maskedServer = juce::String::fromUTF8(roomlivemode::maskedServerAddress().c_str());

            auto* codeEditorLive = findTextEditorByTitle(editor.get(), "Room code or invite link");
            check(codeEditorLive != nullptr && codeEditorLive->isVisible(), "Home code editor visible");
            if (codeEditorLive) {
                codeEditorLive->setText(rawCode, true);
                if (codeEditorLive->onTextChange)
                    codeEditorLive->onTextChange();
            }

            if (auto* createToggle = findButtonByText(editor.get(), "+ Create a room"))
                clickButton(createToggle);
            auto* serverEditorLive = findTextEditorByTitle(editor.get(), "Server address");
            if (!serverEditorLive || !serverEditorLive->isVisible()) {
                if (auto* useAnother = findVisibleButtonByText(editor.get(), "Use another server"))
                    clickButton(useAnother);
                serverEditorLive = findTextEditorByTitle(editor.get(), "Server address");
            }
            check(serverEditorLive != nullptr && serverEditorLive->isVisible(), "Home server editor visible");
            if (serverEditorLive) {
                serverEditorLive->setText(rawServer, true);
                if (serverEditorLive->onTextChange)
                    serverEditorLive->onTextChange();
            }

            AooServerConnectionInfo liveRecent{};
            liveRecent.groupName = "RECENTX1";
            liveRecent.roomTitle = "Live Band";
            liveRecent.serverHost = "recent.example.com";
            liveRecent.serverPort = 10998;
            liveRecent.userName = "Bob";
            liveRecent.timestamp = juce::Time::currentTimeMillis() - 60000;
            processor->addRecentServerConnectionInfo(liveRecent);
            editor->refreshSimpleRoomHomeData();

            if (liveBtn)
                clickButton(liveBtn);
            check(processor->isLiveModeEnabled(), "Live mode button toggles persistent processor state");
            if (codeEditorLive) {
                check(codeEditorLive->isReadOnly(), "Live mode makes Home code field read-only");
                check(codeEditorLive->getText() == maskedCode, "Live mode masks Home code to fixed-width bullets");
            }
            if (serverEditorLive) {
                check(serverEditorLive->isReadOnly(), "Live mode makes Home server field read-only");
                check(serverEditorLive->getText() == maskedServer, "Live mode masks Home server address");
            }

            bool summaryMasked = false;
            bool recentMasked = false;
            bool homeLeak = false;
            walkComponents(editor.get(), [&](juce::Component* c) {
                if (auto* l = dynamic_cast<juce::Label*>(c)) {
                    if (l->getText().contains(maskedServer) && l->getText().contains("Hidden"))
                        summaryMasked = true;
                    if (!l->isVisible())
                        return;
                    if (l->getText().contains(rawServer) || l->getText().contains(rawCode) ||
                        l->getText().contains(rawCodeDigits) || l->getText().contains("RECENTX1") ||
                        l->getText().contains("recent.example.com"))
                        homeLeak = true;
                    return;
                }
                if (!c->isVisible())
                    return;
                if (auto* b = dynamic_cast<juce::Button*>(c)) {
                    const juce::String combined = b->getButtonText() + " " + b->getTitle() + " " + b->getTooltip();
                    if (b->getName() == "recentRoomRow") {
                        if (b->getTitle().contains(maskedCode) && !combined.contains(rawCode) &&
                            !combined.contains(rawCodeDigits) && !combined.contains("RECENTX1") &&
                            !combined.contains("recent.example.com") && !combined.contains("10998"))
                            recentMasked = true;
                    }
                    if (combined.contains(rawServer) || combined.contains(rawCode) ||
                        combined.contains(rawCodeDigits) || combined.contains("RECENTX1") ||
                        combined.contains("recent.example.com"))
                        homeLeak = true;
                } else if (auto* te = dynamic_cast<juce::TextEditor*>(c)) {
                    const juce::String combined = te->getText() + " " + te->getTitle();
                    if (combined.contains(rawServer) || combined.contains(rawCode) ||
                        combined.contains(rawCodeDigits) || combined.contains("RECENTX1") ||
                        combined.contains("recent.example.com"))
                        homeLeak = true;
                }
            });
            check(summaryMasked, "Home server summary shows mask with Hidden badge");
            check(recentMasked, "Home recent row masks room code and hides server host/port");
            check(!homeLeak, "No visible Home label, button, tooltip, or editor exposes raw values in Live mode");

            juce::Array<roomstyle::RoomPeekButton*> visiblePeeks;
            walkComponents(editor.get(), [&](juce::Component* c) {
                if (auto* p = dynamic_cast<roomstyle::RoomPeekButton*>(c)) {
                    if (p->isVisible())
                        visiblePeeks.add(p);
                }
            });
            check(visiblePeeks.size() >= 2, "Live mode shows hold-to-peek eyes for server and code");
            bool codeHoldReveals = false;
            bool codeHoldRemasks = false;
            bool serverHoldReveals = false;
            bool serverHoldRemasks = false;
            roomstyle::RoomPeekButton* codePeek = nullptr;
            for (auto* peek : visiblePeeks) {
                peek->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
                if (codeEditorLive && codeEditorLive->getText() == rawCode) {
                    codeHoldReveals = peek->isRevealing() && !codeEditorLive->isReadOnly();
                    codePeek = peek;
                }
                if (serverEditorLive && serverEditorLive->getText() == rawServer)
                    serverHoldReveals = peek->isRevealing() && !serverEditorLive->isReadOnly();
                peek->keyStateChanged(false);
                if (codeEditorLive && codeEditorLive->getText() == maskedCode)
                    codeHoldRemasks = true;
                if (serverEditorLive && serverEditorLive->getText() == maskedServer)
                    serverHoldRemasks = true;
                peek->focusLost(juce::Component::focusChangedByMouseClick);
            }
            check(codeHoldReveals, "Holding peek on room code reveals raw code only while held");
            check(serverHoldReveals, "Holding peek on server reveals raw server only while held");
            check(codeHoldRemasks && serverHoldRemasks, "Releasing peek immediately re-masks fields");
            if (codePeek && codeEditorLive) {
                codePeek->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey));
                check(codeEditorLive->getText() == rawCode, "Peek reveals code before focus loss");
                codePeek->focusLost(juce::Component::focusChangedByMouseClick);
                check(codeEditorLive->getText() == maskedCode && !codePeek->isRevealing(),
                      "Focus loss immediately re-masks held peek");
            }

            if (liveBtn)
                clickButton(liveBtn);
            check(!processor->isLiveModeEnabled(), "Live mode button toggles back off");
            if (codeEditorLive) {
                check(!codeEditorLive->isReadOnly() && codeEditorLive->getText() == rawCode,
                      "Turning Live mode off restores raw code for in-progress entry");
            }
            if (serverEditorLive) {
                check(serverEditorLive->getText() == rawServer, "Turning Live mode off restores raw server");
            }

            editor->refreshSimpleRoomHomeData();
            if (codeEditorLive) {
                check(codeEditorLive->getText() == rawCode, "Non-transition Home refresh keeps in-progress room code");
                codeEditorLive->setText("", true);
            }
            if (serverEditorLive)
                serverEditorLive->setText("", true);
            processor->clearRecentServerConnectionInfos();
            editor->refreshSimpleRoomHomeData();
        }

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
