#include "../Source/RoomMixerView.h"

#include <iostream>
#include <type_traits>

static_assert(!std::is_base_of_v<juce::Timer, roommixer::SelfStreamStrip>,
              "SelfStreamStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::MetronomeStrip>,
              "MetronomeStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::BackingTrackStrip>,
              "BackingTrackStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::SharedReverbStrip>,
              "SharedReverbStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::MasterStrip>, "MasterStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::LocalInputsStrip>,
              "LocalInputsStrip must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::PeakMeter>, "PeakMeter must not inherit juce::Timer");
static_assert(!std::is_base_of_v<juce::Timer, roommixer::View>,
              "roommixer::View must use juce::MultiTimer, not juce::Timer");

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
    bool isFocused() const override { return false; }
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
    FakeComponentPeer* getFakePeer() const noexcept { return fakePeer; }

private:
    juce::ComponentPeer* createNewPeer(int styleFlags, void*) override
    {
        auto* peer = new FakeComponentPeer(*this, styleFlags);
        fakePeer = peer;
        return peer;
    }

    FakeComponentPeer* fakePeer = nullptr;
};
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    // 1. Standalone PeakMeter::resetPendingPeaks() clears queued raw peaks before tick()
    {
        roommixer::PeakMeter meter;
        meter.setRawPeakMode(2);
        meter.pushRawPeak(1.5f, 1.5f);
        meter.resetPendingPeaks();
        meter.tick(1.0);
        ok &= check(!meter.isClipLatched(), "resetPendingPeaks clears pending raw peaks before tick");
        ok &= check(meter.getTickCount() == 1, "PeakMeter::tick increments tickCount once");
    }

    // 2. Mount roommixer::View inside a parent Viewport (mirroring SonoRoomEditor::mixerViewport)
    {
        auto processor = std::make_unique<SonobusAudioProcessor>();
        TestTopWindow topWindow;
        topWindow.setName("MixerPollingTest");
        topWindow.setOpaque(true);
        topWindow.setBounds(0, 0, 960, 660);

        juce::Viewport mixerViewport;
        mixerViewport.setBounds(0, 0, 960, 660);
        auto view = std::make_unique<roommixer::View>(*processor);
        // Enable all optional bus modules for the 6-strip polling cadence checks below.
        view->setModuleVisible(roommixer::View::MixerModule::metronome, true);
        view->setModuleVisible(roommixer::View::MixerModule::backing, true);
        view->setModuleVisible(roommixer::View::MixerModule::sharedReverb, true);
        view->setModuleVisible(roommixer::View::MixerModule::aux2, true);
        view->setBounds(0, 0, 960, 660);
        mixerViewport.setViewedComponent(view.get(), false);
        topWindow.addChildComponent(mixerViewport); // starts hidden
        topWindow.setVisible(true);
        topWindow.addToDesktop(0);

        // 2a. Hidden parent container: timers must remain stopped and produce zero callbacks
        ok &= check(!view->isShowing(), "hidden mixerViewport: View::isShowing() is false");
        ok &= check(!view->isPollingActive(), "hidden mixerViewport: pollingActive is false");
        ok &= check(!view->isMeterTimerRunning(), "hidden mixerViewport: meter timer stopped");
        ok &= check(!view->isControlTimerRunning(), "hidden mixerViewport: control timer stopped");

        view->resetPollingStats();
        const uint64_t masterBeforeHidden = view->getMasterStripRefreshCount();
        const uint64_t peakTicksBeforeHidden = view->getTotalPeakMeterTickCount();

        uint64_t masterBeforeRun = 0;
        uint64_t peakTicksBeforeRun = 0;
        uint64_t masterBeforeRehide = 0;
        uint64_t peakTicksBeforeRehide = 0;
        uint64_t masterBeforeMinimise = 0;
        uint64_t peakTicksBeforeMinimise = 0;

        juce::Timer::callAfterDelay(300, [&] {
            const auto hiddenStats = view->getPollingStats();
            ok &= check(hiddenStats.meterTicks == 0, "hidden mixerViewport: 0 meter ticks");
            ok &= check(hiddenStats.controlTicks == 0, "hidden mixerViewport: 0 control ticks");
            ok &= check(hiddenStats.selfStripRefreshes == 0, "hidden mixerViewport: 0 SelfStreamStrip refreshes");
            ok &= check(hiddenStats.metStripRefreshes == 0, "hidden mixerViewport: 0 MetronomeStrip refreshes");
            ok &= check(hiddenStats.reverbStripRefreshes == 0, "hidden mixerViewport: 0 SharedReverbStrip refreshes");
            ok &= check(hiddenStats.masterStripRefreshes == 0, "hidden mixerViewport: 0 MasterStrip refreshes");
            ok &= check(view->getMasterStripRefreshCount() == masterBeforeHidden,
                        "hidden mixerViewport: MasterStrip::refresh() not invoked");
            ok &= check(view->getTotalPeakMeterTickCount() == peakTicksBeforeHidden,
                        "hidden mixerViewport: PeakMeter::tick() not invoked");

            // 2b. Showing parent container triggers immediate sync before timer callbacks fire
            view->resetPollingStats();
            const uint64_t masterBeforeShow = view->getMasterStripRefreshCount();
            const uint64_t peakTicksBeforeShow = view->getTotalPeakMeterTickCount();

            mixerViewport.setVisible(true);

            ok &= check(view->isShowing(), "shown mixerViewport: View::isShowing() is true");
            ok &= check(view->isPollingActive(), "shown mixerViewport: pollingActive is true");
            ok &= check(view->isMeterTimerRunning(), "shown mixerViewport: meter timer running");
            ok &= check(view->isControlTimerRunning(), "shown mixerViewport: control timer running");

            const auto syncStats = view->getPollingStats();
            ok &= check(syncStats.controlTicks == 1, "shown mixerViewport: immediate sync ran 1 control tick");
            ok &= check(syncStats.meterTicks == 1, "shown mixerViewport: immediate sync ran 1 meter tick");
            ok &= check(syncStats.selfStripRefreshes == 1,
                        "shown mixerViewport: immediate sync refreshed SelfStreamStrip");
            ok &=
                check(syncStats.metStripRefreshes == 1, "shown mixerViewport: immediate sync refreshed MetronomeStrip");
            ok &= check(syncStats.reverbStripRefreshes == 1,
                        "shown mixerViewport: immediate sync refreshed SharedReverbStrip");
            ok &=
                check(syncStats.masterStripRefreshes == 1, "shown mixerViewport: immediate sync refreshed MasterStrip");
            ok &= check(view->getMasterStripRefreshCount() - masterBeforeShow == 1,
                        "shown mixerViewport: MasterStrip::refresh() ran exactly once on immediate sync");
            ok &= check(view->getTotalPeakMeterTickCount() - peakTicksBeforeShow == 6,
                        "shown mixerViewport: all 6 baseline PeakMeters ticked on immediate sync");

            // 2c. Visible ticking window: verify 60 Hz meter / 10 Hz control cadences and 1x MasterStrip::refresh()
            view->resetPollingStats();
            masterBeforeRun = view->getMasterStripRefreshCount();
            peakTicksBeforeRun = view->getTotalPeakMeterTickCount();

            juce::Timer::callAfterDelay(600, [&] {
                const auto runStats = view->getPollingStats();
                const uint64_t masterDelta = view->getMasterStripRefreshCount() - masterBeforeRun;
                const uint64_t peakDelta = view->getTotalPeakMeterTickCount() - peakTicksBeforeRun;

                std::cout << "[room_mixer_polling] 600ms visible window: meterTicks=" << runStats.meterTicks
                          << " controlTicks=" << runStats.controlTicks << " masterRefreshes=" << masterDelta
                          << " peakMeterTicks=" << peakDelta << '\n';

                ok &=
                    check(runStats.controlTicks >= 3, "visible window: control timer fired at expected ~10 Hz cadence");
                ok &= check(runStats.meterTicks >= 15, "visible window: meter timer fired at expected ~60 Hz cadence");
                ok &= check(runStats.meterTicks >= runStats.controlTicks * 3,
                            "visible window: meter cadence exceeds control cadence (~6:1 ratio)");
                ok &= check(runStats.selfStripRefreshes == runStats.controlTicks,
                            "visible window: SelfStreamStrip refreshes once per control tick");
                ok &= check(runStats.metStripRefreshes == runStats.controlTicks,
                            "visible window: MetronomeStrip refreshes once per control tick");
                ok &= check(runStats.reverbStripRefreshes == runStats.controlTicks,
                            "visible window: SharedReverbStrip refreshes once per control tick");
                ok &= check(masterDelta == runStats.controlTicks,
                            "visible window: MasterStrip::refresh() runs once per control cycle (not twice)");
                ok &= check(peakDelta == runStats.meterTicks * 6,
                            "visible window: all 6 baseline PeakMeters tick once per meter cycle");

                // 2d. Native window minimization stops timers on next callback guard
                if (auto* peer = topWindow.getFakePeer())
                    peer->setMinimised(true);
                juce::Timer::callAfterDelay(80, [&] {
                    ok &= check(!view->isShowing(), "minimised window: View::isShowing() is false");
                    ok &= check(!view->isPollingActive(), "minimised window: pollingActive is false");
                    ok &= check(!view->isMeterTimerRunning(), "minimised window: meter timer stopped");
                    ok &= check(!view->isControlTimerRunning(), "minimised window: control timer stopped");

                    view->resetPollingStats();
                    masterBeforeMinimise = view->getMasterStripRefreshCount();
                    peakTicksBeforeMinimise = view->getTotalPeakMeterTickCount();

                    juce::Timer::callAfterDelay(200, [&] {
                        const auto minStats = view->getPollingStats();
                        ok &= check(minStats.meterTicks == 0, "minimised window: 0 meter ticks");
                        ok &= check(minStats.controlTicks == 0, "minimised window: 0 control ticks");
                        ok &= check(view->getMasterStripRefreshCount() == masterBeforeMinimise,
                                    "minimised window: 0 MasterStrip::refresh() calls");
                        ok &= check(view->getTotalPeakMeterTickCount() == peakTicksBeforeMinimise,
                                    "minimised window: 0 PeakMeter::tick() calls");

                        // Un-minimise and bring to front: timers resume
                        if (auto* peer = topWindow.getFakePeer()) {
                            peer->setMinimised(false);
                            peer->handleBroughtToFront();
                        }
                        ok &= check(view->isPollingActive(), "restored window: pollingActive resumes");
                        ok &= check(view->isMeterTimerRunning(), "restored window: meter timer resumes");
                        ok &= check(view->isControlTimerRunning(), "restored window: control timer resumes");

                        // 2e. Hiding parent container again stops all timers immediately
                        mixerViewport.setVisible(false);
                        ok &= check(!view->isPollingActive(), "re-hidden mixerViewport: pollingActive is false");
                        ok &= check(!view->isMeterTimerRunning(), "re-hidden mixerViewport: meter timer stopped");
                        ok &= check(!view->isControlTimerRunning(), "re-hidden mixerViewport: control timer stopped");

                        view->resetPollingStats();
                        masterBeforeRehide = view->getMasterStripRefreshCount();
                        peakTicksBeforeRehide = view->getTotalPeakMeterTickCount();

                        juce::Timer::callAfterDelay(250, [&] {
                            const auto rehideStats = view->getPollingStats();
                            ok &= check(rehideStats.meterTicks == 0, "re-hidden mixerViewport: 0 meter ticks");
                            ok &= check(rehideStats.controlTicks == 0, "re-hidden mixerViewport: 0 control ticks");
                            ok &= check(view->getMasterStripRefreshCount() == masterBeforeRehide,
                                        "re-hidden mixerViewport: 0 MasterStrip::refresh() calls");
                            ok &= check(view->getTotalPeakMeterTickCount() == peakTicksBeforeRehide,
                                        "re-hidden mixerViewport: 0 PeakMeter::tick() calls");

                            juce::MessageManager::getInstance()->stopDispatchLoop();
                        });
                    });
                });
            });
        });

        juce::MessageManager::getInstance()->runDispatchLoop();

        // 2f. Destroying View detaches ancestor listeners cleanly
        mixerViewport.setViewedComponent(nullptr, false);
        view.reset();
        mixerViewport.setVisible(true);
        mixerViewport.setVisible(false);
        topWindow.removeFromDesktop();
    }

    // 3. Standalone bus layout must expose a single main in/out bus so
    // AudioProcessorPlayer honours 0/1/2/4 active device input channels instead
    // of falling back to 2-in/2-out and duplicating ch1 onto ch2.
    {
        const auto prevWrapper = juce::PluginHostType::jucePlugInClientCurrentWrapperType;
        juce::PluginHostType::jucePlugInClientCurrentWrapperType = juce::AudioProcessor::wrapperType_Standalone;
        {
            auto standaloneProc = std::make_unique<SonobusAudioProcessor>();
            ok &= check(standaloneProc->getBusCount(true) == 1, "standalone: single input bus");
            ok &= check(standaloneProc->getBusCount(false) == 1, "standalone: single output bus");

            auto layoutFor = [](int ins, int outs) {
                return juce::AudioProcessor::BusesLayout{{juce::AudioChannelSet::canonicalChannelSet(ins)},
                                                         {juce::AudioChannelSet::canonicalChannelSet(outs)}};
            };
            ok &= check(standaloneProc->checkBusesLayoutSupported(layoutFor(0, 2)),
                        "standalone: 0-in/2-out layout supported");
            ok &= check(standaloneProc->checkBusesLayoutSupported(layoutFor(1, 2)),
                        "standalone: 1-in/2-out layout supported");
            ok &= check(standaloneProc->checkBusesLayoutSupported(layoutFor(2, 2)),
                        "standalone: 2-in/2-out layout supported");
            ok &= check(standaloneProc->checkBusesLayoutSupported(layoutFor(4, 2)),
                        "standalone: 4-in/2-out layout supported");

            standaloneProc->setPlayConfigDetails(1, 2, 48000.0, 256);
            standaloneProc->prepareToPlay(48000.0, 256);
            ok &= check(standaloneProc->getMixerInputChannelCount() == 1, "standalone 1-in: mixer input count is 1");
            ok &= check(standaloneProc->getInputMeterSource().getNumChannels() == 1,
                        "standalone 1-in: input meter has 1 channel");

            standaloneProc->setPlayConfigDetails(0, 2, 48000.0, 256);
            standaloneProc->prepareToPlay(48000.0, 256);
            ok &= check(standaloneProc->getMixerInputChannelCount() == 0, "standalone 0-in: mixer input count is 0");
            ok &= check(standaloneProc->getInputMeterSource().getNumChannels() == 0,
                        "standalone 0-in: input meter has 0 channels");
        }
        juce::PluginHostType::jucePlugInClientCurrentWrapperType = prevWrapper;
    }

    // 3b. PR3 advanced mixer modules: defaults, dynamic bus-bay width and
    //     hide-never-stops-playback semantics.
    {
        auto moduleProc = std::make_unique<SonobusAudioProcessor>();
        ok &= check(!moduleProc->isMixerMetronomeModuleVisible(), "module defaults: metronome hidden");
        ok &= check(!moduleProc->isMixerBackingModuleVisible(), "module defaults: backing hidden");
        ok &= check(!moduleProc->isMixerSharedReverbModuleVisible(),
                    "module defaults: shared reverb hidden unless active");
        ok &= check(!moduleProc->isMixerAux2ModuleVisible(), "module defaults: aux2 hidden");
        ok &= check(!moduleProc->isMixerModulesCoachSeen(), "module defaults: coach mark not seen");

        roommixer::View moduleView(*moduleProc);
        ok &= check(moduleView.getVisibleModuleCount() == 0, "module view: starts with 0 visible strips");
        const int baselineWidth = moduleView.getBusBayWidth();

        moduleView.setModuleVisible(roommixer::View::MixerModule::metronome, true);
        ok &= check(moduleView.getVisibleModuleCount() == 1, "module view: metronome visible count 1");
        ok &= check(moduleView.getBusBayWidth() == baselineWidth + roommixer::MetronomeStrip::width + 5,
                    "module view: metronome expands bus bay width");

        moduleView.setModuleVisible(roommixer::View::MixerModule::backing, true);
        ok &= check(moduleView.getBusBayWidth() ==
                        baselineWidth + roommixer::MetronomeStrip::width + 5 + roommixer::BackingTrackStrip::width + 5,
                    "module view: backing expands bus bay width");
        moduleView.setModuleVisible(roommixer::View::MixerModule::sharedReverb, true);
        ok &= check(moduleView.getBusBayWidth() == baselineWidth + roommixer::MetronomeStrip::width + 5 +
                                                       roommixer::BackingTrackStrip::width + 5 +
                                                       roommixer::SharedReverbStrip::width + 5,
                    "module view: shared reverb expands bus bay width");
        moduleView.setModuleVisible(roommixer::View::MixerModule::aux2, true);
        ok &= check(moduleView.getVisibleModuleCount() == 4, "module view: all four modules visible");
        ok &= check(moduleView.getBusBayWidth() ==
                        baselineWidth + roommixer::MetronomeStrip::width + 5 + roommixer::BackingTrackStrip::width + 5 +
                            roommixer::SharedReverbStrip::width + 5 + roommixer::SharedAux2Strip::width + 5,
                    "module view: aux2 expands bus bay width");

        // Hiding a strip only changes layout; playback state stays active.
        auto* metParam = moduleProc->getValueTreeState().getParameter(SonobusAudioProcessor::paramMetEnabled);
        ok &= check(metParam != nullptr, "module view: metronome parameter exists");
        if (metParam != nullptr) {
            metParam->setValueNotifyingHost(1.0f);
            ok &= check(moduleProc->isMetronomeEnabled(), "module view: metronome enabled before hiding");
            ok &= check(moduleView.isModuleActive(roommixer::View::MixerModule::metronome),
                        "module view: metronome reports active while visible");
            moduleView.setModuleVisible(roommixer::View::MixerModule::metronome, false);
            ok &= check(!moduleView.isModuleVisible(roommixer::View::MixerModule::metronome),
                        "module view: metronome hidden after toggle");
            ok &=
                check(moduleProc->isMetronomeEnabled(), "module view: hiding metronome strip does not stop metronome");
            ok &= check(moduleView.isModuleActive(roommixer::View::MixerModule::metronome),
                        "module view: metronome still reports active while hidden");
            ok &= check(moduleView.getVisibleModuleCount() == 3, "module view: visible count drops after hide");
            ok &= check(moduleView.getBusBayWidth() == baselineWidth + roommixer::BackingTrackStrip::width + 5 +
                                                           roommixer::SharedReverbStrip::width + 5 +
                                                           roommixer::SharedAux2Strip::width + 5,
                        "module view: hidden metronome collapses bus bay width cleanly");
            metParam->setValueNotifyingHost(0.0f);
        }

        moduleView.setModuleVisible(roommixer::View::MixerModule::backing, false);
        moduleView.setModuleVisible(roommixer::View::MixerModule::sharedReverb, false);
        moduleView.setModuleVisible(roommixer::View::MixerModule::aux2, false);
        ok &= check(moduleView.getVisibleModuleCount() == 0, "module view: all modules can be hidden again");
        ok &= check(moduleView.getBusBayWidth() == baselineWidth,
                    "module view: hiding all modules restores baseline bus bay width (master stays)");
    }

    // 4. RoomButton animation timer must be strictly demand-driven:
    // idle after construction, starts on hover/press, stops once settled, stops on hide.
    {
        roomstyle::RoomButton button(roomstyle::RoomButton::Style::primary);
        button.setBounds(0, 0, 120, 36);
        button.setVisible(true);

        ok &= check(!button.isTimerRunning(), "RoomButton: timer stopped after construction");

        auto makeMouseEvent = [&](juce::Point<float> pos) {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pos, juce::ModifierKeys(), 0.0f,
                                    0.0f, 0.0f, 0.0f, 0.0f, &button, &button, juce::Time::getCurrentTime(), pos,
                                    juce::Time::getCurrentTime(), 1, false);
        };

        // Hover starts timer
        button.mouseEnter(makeMouseEvent({20.0f, 18.0f}));
        ok &= check(button.isTimerRunning(), "RoomButton: timer starts on mouseEnter");

        juce::Timer::callAfterDelay(450, [&] {
            ok &= check(!button.isTimerRunning(), "RoomButton: timer stops after hover settles");

            // Press starts timer again
            button.mouseDown(makeMouseEvent({20.0f, 18.0f}));
            ok &= check(button.isTimerRunning(), "RoomButton: timer starts on mouseDown");

            // Hiding stops in-flight animation immediately
            button.setVisible(false);
            ok &= check(!button.isTimerRunning(), "RoomButton: timer stops immediately on hide");

            // Showing again stays idle until next interaction
            button.setVisible(true);
            ok &= check(!button.isTimerRunning(), "RoomButton: stays idle after re-show");

            // Second hover -> wait a few ticks so hover > 0 -> mouseExit animates back down and settles
            button.mouseEnter(makeMouseEvent({20.0f, 18.0f}));
            ok &= check(button.isTimerRunning(), "RoomButton: timer restarts on second mouseEnter");

            juce::Timer::callAfterDelay(100, [&] {
                button.mouseExit(makeMouseEvent({-10.0f, -10.0f}));
                ok &= check(button.isTimerRunning(), "RoomButton: timer running on mouseExit");

                juce::Timer::callAfterDelay(450, [&] {
                    ok &= check(!button.isTimerRunning(), "RoomButton: timer stops after mouseExit settles");
                    juce::MessageManager::getInstance()->stopDispatchLoop();
                });
            });
        });

        juce::MessageManager::getInstance()->runDispatchLoop();
    }

    if (!ok)
        return 1;

    std::cout << "room_mixer_polling_test passed.\n";
    return 0;
}
