// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "RoomStreamBridge.h"
#include "RoomStyle.h"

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

    ~Output() override { close(); }

    void restore (const juce::PropertySet& settings)
    {
        selected = {settings.getValue ("streamOutputType"), settings.getValue ("streamOutputDevice"),
                    settings.getValue ("streamOutputDeviceId")};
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
    }

    const Destination& selection() const { return selected; }
    const juce::String& status() const { return message; }
    bool canRetry() const { return attempted && device == nullptr; }

    void retry()
    {
        if (canRetry())
            attempted = false;
    }

    std::vector<Destination> destinations()
    {
        std::vector<Destination> result;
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

    void push (float* const* channels, int numChannels, int frames) noexcept
    {
        if (producing.load (std::memory_order_acquire) && numChannels > 0 && channels[0] != nullptr)
            bridge->push (channels[0], numChannels > 1 && channels[1] != nullptr ? channels[1] : channels[0], frames);
    }

private:
    bool conflictsWithMainDevice (const juce::AudioDeviceManager& primary) const
    {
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
        static_assert (std::atomic<unsigned>::is_always_lock_free);
        std::atomic<unsigned> packed {0}, epoch {0};

        Format get() const noexcept
        {
            const auto value = packed.load (std::memory_order_acquire);
            return {static_cast<int> (value >> 13), static_cast<int> (value & 8191)};
        }

        void set (Format format) noexcept
        {
            packed.store ((static_cast<unsigned> (format.rate) << 13) | static_cast<unsigned> (format.block),
                          std::memory_order_release);
            epoch.fetch_add (1, std::memory_order_release);
        }
    };

    static Format formatOf (juce::AudioIODevice* audioDevice) noexcept
    {
        return {juce::jlimit (0, 524287, juce::roundToInt (audioDevice->getCurrentSampleRate())),
                juce::jlimit (0, 8191, audioDevice->getCurrentBufferSizeSamples())};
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
        producing.store (0, std::memory_order_relaxed);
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
        label.setText (TRANS ("Stream output"), dontSendNotification);
        label.attachToComponent (&chooser, true);
        chooser.setTitle (label.getText());
        chooser.setTooltip (TRANS ("Sends the first two main output channels to a separate device for OBS."));
        chooser.addItem (TRANS ("Off"), 1);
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
            addAndMakeVisible (*getVbCable);
            addAndMakeVisible (cableHint);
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
            auto text = destination.name + " (" + destination.type + ")";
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
            stream.select (id == 1 ? Output::Destination{} : list[static_cast<size_t> (id - 2)], settings);
            stream.service (primary);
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
        detail.setColour (Label::textColourId, roomstyle::textMuted);
        detail.setTooltip (TRANS ("In OBS, add the matching Audio Input Capture device."));
        timerCallback();
        startTimer (500);
    }

    int getNumRows() const { return getVbCable != nullptr ? 4 : 2; }

    void resized() override
    {
        auto bounds = getLocalBounds().withTrimmedLeft (138).reduced (8, 0);
        const auto rowHeight = bounds.getHeight() / getNumRows();
        auto chooserRow = bounds.removeFromTop (rowHeight);
        if (getVbCable != nullptr)
        {
            getVbCable->setBounds (chooserRow.removeFromRight (112).reduced (2));
            chooserRow.removeFromRight (4);
            cableHint.setBounds (bounds.removeFromBottom (2 * rowHeight));
        }
        chooser.setBounds (chooserRow);
        reconnect.setBounds (bounds.withTrimmedLeft (juce::jmax (0, bounds.getWidth() - 96)).reduced (2));
        if (reconnect.isVisible())
            bounds.removeFromRight (96);
        detail.setBounds (bounds);
    }

private:
    void timerCallback() override
    {
        if (reconnect.isVisible() != stream.canRetry())
        {
            reconnect.setVisible (stream.canRetry());
            resized();
        }

        detail.setText (stream.status().isNotEmpty() ? stream.status()
                                                    : TRANS ("Choose a virtual audio device to send your mix to OBS."),
                        juce::dontSendNotification);
    }

    Output& stream;
    std::vector<Output::Destination> list;
    juce::Label label, detail, cableHint;
    juce::ComboBox chooser;
    juce::TextButton reconnect;
    std::unique_ptr<roomstyle::RoomButton> getVbCable;
};
#pragma pop_macro("Component")
}
