// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "RoomDrawerLayout.h"
#include "RoomObsPluginInstaller.h"
#include "RoomObsTransport.h"
#include "RoomStreamBridge.h"
#include "RoomStyle.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

#if JUCE_MAC
namespace juce
{
bool coreAudioDevicesOverlap (const AudioIODevice* output, const AudioIODevice* primary);
}
#elif JUCE_LINUX && JUCE_ALSA
namespace juce
{
StringArray scanAlsaOutputIDs (AudioIODeviceType&);
AudioIODevice* createAlsaOutputForID (AudioIODeviceType&, const String&);
}
#endif

namespace roomstream
{
class Output final : private juce::AudioIODeviceCallback
{
public:
    struct Destination
    {
        juce::String type, name, id;
        bool operator== (const Destination& other) const
        {
            return type == other.type && (id.isEmpty() && other.id.isEmpty() ? name == other.name : id == other.id);
        }
    };

    using ObsInspectFn = std::function<obs::InstallStatus()>;

    struct ObsPluginStatusSnapshot {
        obs::InstallStatus status{obs::InstallState::notInstalled, {}, {}, {}};
        bool initialized = false;
        std::uint64_t generation = 0;
    };

    explicit Output(ObsInspectFn inspector = {}) : obsStatusInspector(std::move(inspector)) {}

    static constexpr const char* kObsDirectType = "OBS";

    static Destination obsDirectDestination()
    {
        return {kObsDirectType, "OBS Direct", "obs-direct"};
    }

    static bool isObsDirectDestination (const Destination& d)
    {
        return d.type == kObsDirectType;
    }

    bool isObsDirectSelected() const { return isObsDirectDestination (selected); }

    ObsPluginStatusSnapshot obsPluginStatusSnapshot() const
    {
        std::lock_guard<std::mutex> lock(obsStatusMutex);
        return obsStatusCache;
    }

    obs::InstallStatus obsPluginStatus() const { return obsPluginStatusSnapshot().status; }

    void requestObsPluginStatusRefresh()
    {
        std::lock_guard<std::mutex> lock(obsStatusMutex);
        if (obsStatusStopRequested)
            return;
        obsStatusRefreshPending = true;
        if (!obsStatusWorker.joinable())
            obsStatusWorker = std::thread([this] { runObsStatusWorker(); });
        obsStatusCv.notify_one();
    }

    bool waitForObsPluginStatusIdle(std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) const
    {
        std::unique_lock<std::mutex> lock(obsStatusMutex);
        return obsStatusDoneCv.wait_for(lock, timeout, [this] {
            return obsStatusStopRequested || (!obsStatusRefreshPending && !obsStatusInFlight);
        });
    }

    obs::ActionResult installObsPlugin()
    {
        const auto status = inspectObsPluginNow();
        const auto result = obs::installPlugin(status.payloadPath, status.targetPath, true);
        requestObsPluginStatusRefresh();
        return result;
    }

    obs::ActionResult installObsPluginTo (const std::filesystem::path& targetPath)
    {
        const auto status = inspectObsPluginNow();
        const auto result = obs::installPlugin(status.payloadPath, targetPath, true);
        requestObsPluginStatusRefresh();
        return result;
    }

    obs::ActionResult uninstallObsPlugin()
    {
        const auto result = obs::uninstallPlugin(obs::defaultObsPluginTarget(), true);
        requestObsPluginStatusRefresh();
        return result;
    }

    ~Output() override
    {
        close();
        stopObsStatusWorker();
    }

    void restore (const juce::PropertySet& settings)
    {
        selected = {settings.getValue ("streamOutputType"), settings.getValue ("streamOutputDevice"),
                    settings.getValue ("streamOutputDeviceId")};
        if (isObsDirectSelected())
            requestObsPluginStatusRefresh();
    }

    void select (Destination destination, juce::PropertySet* settings)
    {
        close();
        selected = std::move (destination);
        attempted = false;
        if (settings != nullptr)
        {
            settings->setValue ("streamOutputType", selected.type);
            settings->setValue ("streamOutputDevice", selected.name);
            settings->setValue ("streamOutputDeviceId", selected.id);
        }
        if (isObsDirectSelected())
            requestObsPluginStatusRefresh();
    }

    const Destination& selection() const { return selected; }
    const juce::String& status() const { return message; }
    bool canRetry() const { return attempted && device == nullptr && ! obsActive; }

    void retry()
    {
        if (canRetry())
            attempted = false;
        if (isObsDirectSelected())
            requestObsPluginStatusRefresh();
    }

    std::vector<Destination> destinations()
    {
        std::vector<Destination> result;
        result.push_back (obsDirectDestination());
        for (auto* type : deviceTypes())
        {
           #if JUCE_LINUX && JUCE_ALSA
            if (type->getTypeName() == "ALSA")
            {
                const auto ids = juce::scanAlsaOutputIDs (*type);
                const auto names = type->getDeviceNames (false);
                for (int i = 0; i < ids.size(); ++i)
                    result.push_back ({type->getTypeName(), names[i], ids[i]});
                continue;
            }
           #endif
            type->scanForDevices();
            for (const auto& name : type->getDeviceNames (false))
                result.push_back ({type->getTypeName(), name, {}});
        }
        return result;
    }

    void service (const juce::AudioDeviceManager& primary)
    {
        if (selected.name.isEmpty())
        {
            message.clear();
            return;
        }

        const auto source = sourceFormat.get();
        if (isObsDirectSelected())
        {
            if (source.rate == 0)
            {
                message = TRANS ("Waiting for the main audio device.");
                return;
            }

            if (! obsActive && ! attempted)
            {
                attempted = true;
                message = startObsDirect (source);
            }

            if (! obsActive)
                return;

            if (source != preparedSource)
            {
                close();
                attempted = true;
                message = startObsDirect (source);
                if (! obsActive)
                    return;
            }

            message = obsDirectStatusMessage();
            return;
        }

        if (conflictsWithMainDevice (primary))
        {
            message = rejectMainDevice();
            return;
        }

        if (source.rate == 0)
        {
            message = TRANS ("Waiting for the main audio device.");
            return;
        }

        if (device == nullptr && ! attempted)
        {
            attempted = true;
            message = open (source, primary);
        }

        if (device == nullptr)
            return;

        const auto sink = sinkFormat.get();
        if (sink.rate == 0 || ! device->isPlaying())
        {
            close();
            message = TRANS ("Stream output stopped.");
        }
        else if (source != preparedSource || sink != preparedSink)
        {
            stop();
            message = start (source);
        }
    }

    void sourceStarted (juce::AudioIODevice* source) noexcept { sourceFormat.set (formatOf (source)); }
    void sourceStopped() noexcept                             { sourceFormat.set ({}); }

    bool isProducing() const noexcept { return producing.load(std::memory_order_acquire) != 0; }

    void push (float* const* channels, int numChannels, int frames) noexcept
    {
        if (producing.load (std::memory_order_acquire) && numChannels > 0 && channels[0] != nullptr)
            bridge->push (channels[0], numChannels > 1 && channels[1] != nullptr ? channels[1] : channels[0], frames);
    }

private:
    bool conflictsWithMainDevice (const juce::AudioDeviceManager& primary) const
    {
        if (isObsDirectSelected())
            return false;
       #if JUCE_MAC
        return juce::coreAudioDevicesOverlap (device.get(), primary.getCurrentAudioDevice());
       #else
        const auto mainType = primary.getCurrentAudioDeviceType();
        const auto sameType = mainType == selected.type
                           || (mainType.startsWith ("Windows Audio") && selected.type.startsWith ("Windows Audio"));
        const auto setup = primary.getAudioDeviceSetup();
        return sameType && (setup.outputDeviceName == selected.name || setup.inputDeviceName == selected.name);
       #endif
    }

    juce::String rejectMainDevice()
    {
        close();
        attempted = false;
        return TRANS ("Choose a device not used for main audio input or output.");
    }

    struct Format
    {
        int rate = 0, block = 0;
        bool operator!= (Format other) const noexcept { return rate != other.rate || block != other.block; }
    };

    // Formats published from device lifecycle callbacks, without locks.
    struct DeviceFormat
    {
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
        std::atomic<std::uint64_t> packed{0};
        std::atomic<unsigned> epoch{0};

        Format get() const noexcept
        {
            const auto value = packed.load (std::memory_order_acquire);
            return {static_cast<int>(value >> 32), static_cast<int>(value & 0xFFFFFFFFu)};
        }

        void set (Format format) noexcept
        {
            const auto rate = static_cast<std::uint64_t>(static_cast<std::uint32_t>(juce::jmax(0, format.rate)));
            const auto block = static_cast<std::uint64_t>(static_cast<std::uint32_t>(juce::jmax(0, format.block)));
            packed.store((rate << 32) | block, std::memory_order_release);
            epoch.fetch_add (1, std::memory_order_release);
        }
    };

    static Format formatOf (juce::AudioIODevice* audioDevice) noexcept
    {
        if (audioDevice == nullptr)
            return {};
        return {juce::jlimit(0, 524287, juce::roundToInt(audioDevice->getCurrentSampleRate())),
                juce::jlimit(0, 1048575, audioDevice->getCurrentBufferSizeSamples())};
    }

    juce::OwnedArray<juce::AudioIODeviceType>& deviceTypes()
    {
        if (! typesCreated)
        {
            typesCreated = true;
            const auto add = [this] (juce::AudioIODeviceType* type) { if (type != nullptr) types.add (type); };
          #if JUCE_WINDOWS
            add (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared));
          #elif JUCE_MAC
            add (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
          #elif JUCE_LINUX
            add (juce::AudioIODeviceType::createAudioIODeviceType_ALSA());
            add (juce::AudioIODeviceType::createAudioIODeviceType_JACK());
          #endif
        }
        return types;
    }

    juce::String open (Format source, const juce::AudioDeviceManager& primary)
    {
        for (auto* type : deviceTypes())
        {
            if (type->getTypeName() != selected.type)
                continue;
           #if JUCE_LINUX && JUCE_ALSA
            if (selected.type == "ALSA")
            {
                if (selected.id.isEmpty())
                    return TRANS ("Choose the ALSA stream device again.");
                device.reset (juce::createAlsaOutputForID (*type, selected.id));
                break;
            }
           #endif
            type->scanForDevices();
            device.reset (type->createDevice (selected.name, {}));
            break;
        }
        if (device == nullptr)
            return TRANS ("Stream device not found.");
        if (conflictsWithMainDevice (primary))
            return rejectMainDevice();

       #if JUCE_WINDOWS
        // Use the WASAPI endpoint's mix rate; only the bridge then resamples.
        const double rate = 0.0;
       #else
        const auto rates = device->getAvailableSampleRates();
        double rate = 48000.0;
        if (rates.contains (static_cast<double> (source.rate)))
            rate = source.rate;
        else if (! rates.isEmpty())
            rate = *std::min_element (rates.begin(), rates.end(), [] (double a, double b)
            {
                return std::abs (a - 48000.0) < std::abs (b - 48000.0);
            });
       #endif

        juce::BigInteger stereo;
        stereo.setRange (0, 2, true);
        const auto error = device->open ({}, stereo, rate, device->getDefaultBufferSize());
        if (error.isNotEmpty())
        {
            close();
            return error;
        }
        return start (source);
    }

    juce::String start (Format source)
    {
        const auto sink = formatOf (device.get());
        if (device->getActiveOutputChannels().countNumberOfSetBits() != 2
            || source.rate < 8000 || source.rate > 384000 || sink.rate < 8000 || sink.rate > 384000)
        {
            close();
            return TRANS ("Stream output needs a stereo device and supported sample rates.");
        }

        if (bridge == nullptr)
            bridge = std::make_unique<Bridge>();
        preparedSource = source;
        preparedSink = sink;
        bridge->prepare (source.rate, sink.rate, source.block, sink.block);
        device->start (this);
        if (! device->isPlaying())
        {
            auto error = device->getLastError();
            close();
            return error.isNotEmpty() ? error : TRANS ("Could not start stream output.");
        }

        producing.store (1, std::memory_order_release);
        return TRANS ("Streaming your main mix.") + "  " + juce::String (sink.rate) + " Hz";
    }

    void stop()
    {
        producing.store(0, std::memory_order_release);
        stopObsDirect();
        if (device != nullptr)
            device->stop();
    }

    void close()
    {
        stop();
        if (device != nullptr)
        {
            device->close();
            device.reset();
        }
    }

    juce::String startObsDirect (Format source)
    {
        producing.store(0, std::memory_order_release);
        stopObsDirect();

        if (source.rate < 8000 || source.rate > 384000)
            return TRANS("Stream output needs a stereo device and supported sample rates.");

        const auto bytes = obs::requiredSharedMemoryBytes (obs::kCapacityFrames, obs::kChannels);
        const auto shmName = obs::defaultSharedMemoryName();
        auto shm = obs::SharedMemory::openOrCreate(shmName.c_str(), bytes);

        if (! shm.isOpen())
            return TRANS ("Could not open OBS Direct shared memory.");

        if (! obs::RingBuffer::ensureInitialized (shm.data(), shm.size(),
                                                  obs::kCapacityFrames, obs::kChannels, obs::kSampleRate))
            return TRANS ("Could not initialize OBS Direct audio buffer.");

        auto ring = std::make_unique<obs::RingBuffer> (shm.data(), shm.size());
        if (! ring->isCompatible())
            return TRANS ("Could not initialize OBS Direct audio buffer.");

        if (bridge == nullptr)
            bridge = std::make_unique<Bridge>();

        constexpr int kObsBlockFrames = 480;
        preparedSource = source;
        preparedSink = {static_cast<int> (obs::kSampleRate), kObsBlockFrames};
        observedSource = sourceFormat.epoch.load (std::memory_order_acquire);
        bridge->prepare (source.rate, static_cast<double> (obs::kSampleRate), source.block, kObsBlockFrames);

        obsShm = std::move (shm);
        obsRing = std::move (ring);
        obsStopRequested.store (false, std::memory_order_release);
        obsActive = true;
        producing.store (1, std::memory_order_release);
        obsWorker = std::thread ([this] { runObsDirectWorker(); });
        return obsDirectStatusMessage();
    }

    void stopObsDirect()
    {
        if (obsActive || obsWorker.joinable())
        {
            obsStopRequested.store (true, std::memory_order_release);
            obsCv.notify_all();
            if (obsWorker.joinable())
                obsWorker.join();
            obsActive = false;
        }
        obsRing.reset();
        obsShm.close();
    }

    void runObsDirectWorker()
    {
        constexpr uint32_t kBlockFrames = 480u;
        constexpr auto kTick = std::chrono::milliseconds (10);
        float left[kBlockFrames] = {};
        float right[kBlockFrames] = {};
        float interleaved[kBlockFrames * 2] = {};

        auto nextTick = std::chrono::steady_clock::now();
        while (! obsStopRequested.load (std::memory_order_acquire))
        {
            nextTick += kTick;
            {
                std::unique_lock<std::mutex> lock (obsMutex);
                if (obsCv.wait_until (lock, nextTick, [this] {
                        return obsStopRequested.load (std::memory_order_acquire);
                    }))
                    break;
            }

            const auto now = std::chrono::steady_clock::now();
            if (nextTick + std::chrono::milliseconds (100) < now)
                nextTick = now;

            const auto sourceEpoch = sourceFormat.epoch.load (std::memory_order_acquire);
            if (sourceEpoch != observedSource)
            {
                bridge->discard();
                observedSource = sourceEpoch;
            }

            if (sourceFormat.get() != preparedSource)
                bridge->silence (left, right, static_cast<int> (kBlockFrames));
            else
                bridge->render (left, right, static_cast<int> (kBlockFrames));

            if (obsRing != nullptr)
            {
                for (uint32_t i = 0; i < kBlockFrames; ++i)
                {
                    interleaved[i * 2] = left[i];
                    interleaved[i * 2 + 1] = right[i];
                }
                if (obsRing->availableToWrite() >= kBlockFrames)
                    obsRing->write (interleaved, kBlockFrames);
                obsRing->touchProducer();
            }
        }
    }

    obs::InstallStatus inspectObsPluginNow() const
    {
        return obsStatusInspector ? obsStatusInspector() : obs::inspectDefault();
    }

    void stopObsStatusWorker()
    {
        std::thread workerToJoin;
        {
            std::lock_guard<std::mutex> lock(obsStatusMutex);
            obsStatusStopRequested = true;
            workerToJoin = std::move(obsStatusWorker);
        }
        obsStatusCv.notify_all();
        obsStatusDoneCv.notify_all();
        if (workerToJoin.joinable())
            workerToJoin.join();
    }

    void runObsStatusWorker()
    {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(obsStatusMutex);
                obsStatusCv.wait(lock, [this] { return obsStatusStopRequested || obsStatusRefreshPending; });
                if (obsStatusStopRequested)
                    return;
                obsStatusRefreshPending = false;
                obsStatusInFlight = true;
            }

            const auto inspected = inspectObsPluginNow();

            bool notifyIdle = false;
            {
                std::lock_guard<std::mutex> lock(obsStatusMutex);
                obsStatusInFlight = false;
                if (obsStatusStopRequested) {
                    obsStatusDoneCv.notify_all();
                    return;
                }
                obsStatusCache.status = inspected;
                obsStatusCache.initialized = true;
                ++obsStatusCache.generation;
                notifyIdle = !obsStatusRefreshPending;
            }
            if (notifyIdle)
                obsStatusDoneCv.notify_all();
        }
    }

    juce::String obsDirectStatusMessage() const
    {
        if (obsRing != nullptr && obsRing->isConsumerActive())
            return TRANS ("Connected to OBS Direct (48 kHz)");

        const auto snapshot = obsPluginStatusSnapshot();
        if (!snapshot.initialized)
            return TRANS("Ready: add SonoRoom Audio in OBS.");

        const auto& status = snapshot.status;
        if (status.state == obs::InstallState::payloadMissing)
            return TRANS ("OBS plugin not bundled.");
        if (status.state == obs::InstallState::notInstalled)
            return TRANS ("Plugin not installed. Click Install.");
        if (status.state == obs::InstallState::updateAvailable)
            return TRANS ("Plugin update available.");
        return TRANS ("Ready: add SonoRoom Audio in OBS.");
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* sink) override { sinkFormat.set (formatOf (sink)); }
    void audioDeviceStopped() override                              { sinkFormat.set ({}); }

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* output, int numChannels,
                                           int frames, const juce::AudioIODeviceCallbackContext&) override
    {
        if (numChannels != 2 || output[0] == nullptr || output[1] == nullptr)
        {
            for (int ch = 0; ch < numChannels; ++ch)
                if (output[ch] != nullptr)
                    std::fill_n (output[ch], frames, 0.0f);
            return;
        }

        const auto sourceEpoch = sourceFormat.epoch.load (std::memory_order_acquire);
        const auto sinkEpoch = sinkFormat.epoch.load (std::memory_order_acquire);
        if (sourceEpoch != observedSource || sinkEpoch != observedSink)
        {
            bridge->discard();
            observedSource = sourceEpoch;
            observedSink = sinkEpoch;
        }
        if (sourceFormat.get() != preparedSource || sinkFormat.get() != preparedSink)
            bridge->silence (output[0], output[1], frames);
        else
            bridge->render (output[0], output[1], frames);
    }

    Destination selected;
    juce::String message;
    juce::OwnedArray<juce::AudioIODeviceType> types;
    std::unique_ptr<juce::AudioIODevice> device;
    std::unique_ptr<Bridge> bridge;
    DeviceFormat sourceFormat, sinkFormat;
    Format preparedSource, preparedSink;
    unsigned observedSource = 0, observedSink = 0;
    std::atomic<unsigned> producing {0};
    bool attempted = false, typesCreated = false;

    obs::SharedMemory obsShm;
    std::unique_ptr<obs::RingBuffer> obsRing;
    std::thread obsWorker;
    std::mutex obsMutex;
    std::condition_variable obsCv;
    std::atomic<bool> obsStopRequested {false};
    bool obsActive = false;

    const ObsInspectFn obsStatusInspector;
    mutable std::mutex obsStatusMutex;
    std::condition_variable obsStatusCv;
    mutable std::condition_variable obsStatusDoneCv;
    std::thread obsStatusWorker;
    ObsPluginStatusSnapshot obsStatusCache;
    bool obsStatusRefreshPending = false;
    bool obsStatusInFlight = false;
    bool obsStatusStopRequested = false;
};

#pragma push_macro("Component")
#undef Component
class Controls final : public juce::Component, private juce::Timer
{
public:
    Controls (Output& output, juce::AudioDeviceManager& primary, juce::PropertySet* settings)
        : stream (output), list (stream.destinations())
    {
        using namespace juce;
        label.setText(TRANS("Stream output"), dontSendNotification);
        chooser.setTitle (label.getText());
        chooser.setTooltip (TRANS ("Sends the first two main output channels to OBS Direct or a separate audio device."));
        chooser.addItem (TRANS ("Off"), 1);

        obsPluginBtn = std::make_unique<roomstyle::RoomButton>();
        obsPluginBtn->onClick = [this] { handleObsPluginAction(); };
        addChildComponent (*obsPluginBtn);

        obsPortableBtn = std::make_unique<roomstyle::RoomButton>();
        obsPortableBtn->setButtonText (TRANS ("Portable"));
        obsPortableBtn->setTooltip (TRANS ("Install the SonoRoom OBS plugin into a Portable OBS plugins folder."));
        obsPortableBtn->onClick = [this] { handlePortableObsInstall(); };
        addChildComponent (*obsPortableBtn);

        if ((SystemStats::getOperatingSystemType() & SystemStats::Windows) != 0
            && std::none_of (list.begin(), list.end(), [] (const auto& destination)
            {
                return destination.name.equalsIgnoreCase ("CABLE Input")
                    || destination.name.startsWithIgnoreCase ("CABLE Input (");
            }))
        {
            getVbCable = std::make_unique<roomstyle::RoomButton>();
            getVbCable->setButtonText (TRANS ("Get VB-CABLE"));
            getVbCable->onClick = [] { URL ("https://vb-audio.com/Cable/").launchInDefaultBrowser(); };
            cableHint.setText (TRANS ("After installing, reopen Audio Settings or restart SonoRoom. Select CABLE Input here and CABLE Output as Audio Input Capture in OBS."), dontSendNotification);
            cableHint.setFont (roomstyle::roomFont (12.5f));
            cableHint.setColour (Label::textColourId, roomstyle::textMuted);
            addChildComponent (*getVbCable);
            addChildComponent (cableHint);
        }
        const auto& selected = stream.selection();
        const auto needsUnavailableItem = selected.name.isNotEmpty()
                                       && std::find (list.begin(), list.end(), selected) == list.end();
        if (needsUnavailableItem)
            list.push_back (selected);

        int selectedId = 1;
        for (size_t i = 0; i < list.size(); ++i)
        {
            const auto id = static_cast<int> (i) + 2;
            const auto& destination = list[i];
            auto text = Output::isObsDirectDestination (destination)
                ? TRANS ("OBS Direct")
                : (destination.name + " (" + destination.type + ")");
            if (needsUnavailableItem && i + 1 == list.size() && selected.type == "ALSA")
                text += " — " + TRANS ("Unavailable");
            chooser.addItem (text, id);
            if (list[i] == selected)
                selectedId = id;
        }
        chooser.setSelectedId (selectedId, dontSendNotification);
        chooser.onChange = [this, &primary, settings]
        {
            const auto id = chooser.getSelectedId();
            if (id == 0)
                return;
            actionFeedback.clear();
            stream.select (id == 1 ? Output::Destination{} : list[static_cast<size_t> (id - 2)], settings);
            stream.service (primary);
            refreshObsUiState();
            timerCallback();
        };

        reconnect.setButtonText (TRANS ("Reconnect"));
        reconnect.onClick = [this, &primary]
        {
            stream.retry();
            stream.service (primary);
            timerCallback();
        };
        addAndMakeVisible (label);
        addAndMakeVisible (chooser);
        addAndMakeVisible (detail);
        addChildComponent (reconnect);
        detail.setFont (roomstyle::roomFont (12.5f));
        detail.setMinimumHorizontalScale (1.0f);
        detail.setColour (Label::textColourId, roomstyle::textMuted);
        detail.setTooltip (TRANS ("In OBS, add SonoRoom Audio (OBS Direct) or the matching Audio Input Capture device."));
        stream.requestObsPluginStatusRefresh();
        refreshObsUiState();
        timerCallback();
        startTimer (500);
    }

    std::function<void()> onPreferredHeightChanged;

    int getNumRows() const { return getVbCable != nullptr ? 4 : 2; }

    void setItemHeight(int height)
    {
        if (height > 0)
            rowItemHeight = height;
    }

    bool hasVisibleActionRow() const
    {
        const bool obsMode = stream.isObsDirectSelected();
        if (obsMode) {
            if ((obsPluginBtn != nullptr && obsPluginBtn->isVisible()) ||
                (obsPortableBtn != nullptr && obsPortableBtn->isVisible()))
                return true;
        } else if (getVbCable != nullptr && getVbCable->isVisible()) {
            return true;
        }
        return reconnect.isVisible();
    }

    bool hasVisibleCableHint() const
    {
        return !stream.isObsDirectSelected() && getVbCable != nullptr && cableHint.isVisible();
    }

    int getPreferredHeight(int width, int itemHeight = 24) const
    {
        const int effectiveWidth = width > 0 ? width : 400;
        const int effectiveItemH = itemHeight > 0 ? itemHeight : rowItemHeight;
        return roomdrawer::streamControlsPreferredHeight(roomdrawer::StreamControlsHeightSpec{
            effectiveWidth, effectiveItemH, hasVisibleActionRow(), hasVisibleCableHint()});
    }

    void resized() override
    {
        const int width = getWidth();
        const int itemH = rowItemHeight > 0 ? rowItemHeight : 24;
        const bool stacked = roomdrawer::shouldStackSettingsRows(width);
        const bool obsMode = stream.isObsDirectSelected();

        if (stacked) {
            label.setJustificationType(juce::Justification::centredLeft);
            auto bounds = getLocalBounds().reduced(8, 0);
            label.setBounds(bounds.removeFromTop(roomdrawer::settingsStackedLabelHeight(itemH)));
            chooser.setBounds(bounds.removeFromTop(itemH));

            std::array<juce::Component*, 3> actions{};
            int actionCount = 0;
            if (obsMode) {
                if (obsPluginBtn != nullptr && obsPluginBtn->isVisible())
                    actions[static_cast<size_t>(actionCount++)] = obsPluginBtn.get();
                if (obsPortableBtn != nullptr && obsPortableBtn->isVisible())
                    actions[static_cast<size_t>(actionCount++)] = obsPortableBtn.get();
            } else if (getVbCable != nullptr && getVbCable->isVisible()) {
                actions[static_cast<size_t>(actionCount++)] = getVbCable.get();
            }
            if (reconnect.isVisible() && actionCount < static_cast<int>(actions.size()))
                actions[static_cast<size_t>(actionCount++)] = &reconnect;

            if (actionCount > 0) {
                auto actionRow = bounds.removeFromTop(itemH);
                constexpr int gap = 4;
                const int usableW = juce::jmax(0, actionRow.getWidth() - gap * (actionCount - 1));
                for (int i = 0; i < actionCount; ++i) {
                    const int slotW = (i + 1 == actionCount) ? actionRow.getWidth() : (usableW / actionCount);
                    actions[static_cast<size_t>(i)]->setBounds(actionRow.removeFromLeft(slotW).reduced(0, 2));
                    if (i + 1 < actionCount)
                        actionRow.removeFromLeft(gap);
                }
            }

            detail.setBounds(bounds.removeFromTop(itemH));
            if (hasVisibleCableHint())
                cableHint.setBounds(bounds.removeFromTop(3 * itemH));
            return;
        }

        label.setJustificationType(juce::Justification::centredRight);
        const int leftIndent = roomdrawer::settingsLeftIndent(width);
        auto full = getLocalBounds();
        auto chooserRow = full.removeFromTop(itemH);
        label.setBounds(chooserRow.removeFromLeft(leftIndent).reduced(8, 0));
        chooserRow = chooserRow.reduced(8, 0);

        if (obsMode)
        {
            if (obsPluginBtn != nullptr && obsPluginBtn->isVisible())
            {
                obsPluginBtn->setBounds (chooserRow.removeFromRight (96).reduced (2));
                chooserRow.removeFromRight (4);
            }
        }
        else if (getVbCable != nullptr && getVbCable->isVisible())
        {
            getVbCable->setBounds (chooserRow.removeFromRight (112).reduced (2));
            chooserRow.removeFromRight (4);
        }

        chooser.setBounds (chooserRow);

        auto statusRow = full.removeFromTop(itemH).withTrimmedLeft(leftIndent).reduced(8, 0);
        if (obsMode && obsPortableBtn != nullptr && obsPortableBtn->isVisible())
        {
            obsPortableBtn->setBounds (statusRow.removeFromRight (88).reduced (2));
            statusRow.removeFromRight (4);
        }
        reconnect.setBounds (statusRow.withTrimmedLeft (juce::jmax (0, statusRow.getWidth() - 96)).reduced (2));
        if (reconnect.isVisible())
            statusRow.removeFromRight (96);
        detail.setBounds (statusRow);

        if (hasVisibleCableHint())
            cableHint.setBounds(full.withTrimmedLeft(leftIndent).reduced(8, 0));
    }

private:
    void refreshObsUiState()
    {
        const auto snapshot = stream.obsPluginStatusSnapshot();
        lastObsGeneration = snapshot.generation;
        refreshObsUiState(snapshot.status);
    }

    void refreshObsUiState(const obs::InstallStatus& st)
    {
        const bool hadActionRow = hasVisibleActionRow();
        const bool hadCableHint = hasVisibleCableHint();
        const bool obsMode = stream.isObsDirectSelected();
        lastObsState = st.state;

        const bool hasPayload = (st.state != obs::InstallState::payloadMissing);
        if (obsPluginBtn != nullptr)
        {
            obsPluginBtn->setVisible (obsMode && (hasPayload || st.state == obs::InstallState::installed));
            if (st.state == obs::InstallState::installed)
                obsPluginBtn->setButtonText (TRANS ("Uninstall"));
            else if (st.state == obs::InstallState::updateAvailable)
                obsPluginBtn->setButtonText (TRANS ("Update"));
            else
                obsPluginBtn->setButtonText (TRANS ("Install"));
        }

        if (obsPortableBtn != nullptr)
        {
           #if JUCE_WINDOWS
            obsPortableBtn->setVisible (obsMode && hasPayload);
           #else
            obsPortableBtn->setVisible (false);
           #endif
        }

        if (getVbCable != nullptr)
        {
            getVbCable->setVisible (! obsMode);
            cableHint.setVisible (! obsMode);
        }
        if ((hadActionRow != hasVisibleActionRow() || hadCableHint != hasVisibleCableHint()) &&
            onPreferredHeightChanged)
            onPreferredHeightChanged();
        resized();
    }

    void handleObsPluginAction()
    {
        const auto st = stream.obsPluginStatus();
        obs::ActionResult res;
        if (st.state == obs::InstallState::installed)
            res = stream.uninstallObsPlugin();
        else
            res = stream.installObsPlugin();

        if (res.cancelled)
            actionFeedback = TRANS ("Installation cancelled.");
        else if (res.ok)
            actionFeedback = st.state == obs::InstallState::installed
                ? TRANS ("Removed. Restart OBS to apply.")
                : TRANS ("Installed. Restart OBS and add SonoRoom Audio.");
        else
            actionFeedback = juce::String::fromUTF8 (res.message.c_str());

        refreshObsUiState();
        timerCallback();
    }

    void handlePortableObsInstall()
    {
        portableChooser = std::make_unique<juce::FileChooser> (
            TRANS ("Choose Portable OBS folder (or its plugins folder)"));
        portableChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [this] (const juce::FileChooser& fc)
            {
                const auto chosen = fc.getResult();
                if (! chosen.isDirectory())
                    return;

                std::filesystem::path root (chosen.getFullPathName().toWideCharPointer());
                std::filesystem::path target = root;
                if (root.filename() != "sonoroom-obs-source")
                {
                    if (root.filename() == "plugins")
                        target = root / "sonoroom-obs-source";
                    else
                        target = root / "plugins" / "sonoroom-obs-source";
                }

                const auto res = stream.installObsPluginTo (target);
                if (res.cancelled)
                    actionFeedback = TRANS ("Installation cancelled.");
                else if (res.ok)
                    actionFeedback = TRANS ("Installed. Restart OBS and add SonoRoom Audio.");
                else
                    actionFeedback = juce::String::fromUTF8 (res.message.c_str());

                refreshObsUiState();
                timerCallback();
            });
    }

    void timerCallback() override
    {
        if (reconnect.isVisible() != stream.canRetry())
        {
            const bool hadActionRow = hasVisibleActionRow();
            reconnect.setVisible (stream.canRetry());
            if (hadActionRow != hasVisibleActionRow() && onPreferredHeightChanged)
                onPreferredHeightChanged();
            resized();
        }

        if (stream.isObsDirectSelected())
        {
            const auto snapshot = stream.obsPluginStatusSnapshot();
            if (snapshot.generation != lastObsGeneration || snapshot.status.state != lastObsState) {
                lastObsGeneration = snapshot.generation;
                refreshObsUiState(snapshot.status);
            }
        }

        const auto statusText = actionFeedback.isNotEmpty()
            ? actionFeedback
            : (stream.status().isNotEmpty() ? stream.status()
                                            : TRANS ("Choose OBS Direct or a virtual audio device to send your mix to OBS."));
        detail.setText (statusText, juce::dontSendNotification);
    }

    Output& stream;
    std::vector<Output::Destination> list;
    juce::Label label, detail, cableHint;
    juce::ComboBox chooser;
    juce::TextButton reconnect;
    std::unique_ptr<roomstyle::RoomButton> getVbCable;
    std::unique_ptr<roomstyle::RoomButton> obsPluginBtn;
    std::unique_ptr<roomstyle::RoomButton> obsPortableBtn;
    std::unique_ptr<juce::FileChooser> portableChooser;
    juce::String actionFeedback;
    obs::InstallState lastObsState = obs::InstallState::notInstalled;
    std::uint64_t lastObsGeneration = 0;
    int rowItemHeight = 24;
};
#pragma pop_macro("Component")
}
