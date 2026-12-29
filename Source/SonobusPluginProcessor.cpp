// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"
#include "SonobusPluginEditor.h"

using namespace SonoAudio;

String SonobusAudioProcessor::paramInGain     ("ingain");
String SonobusAudioProcessor::paramDry     ("dry");
String SonobusAudioProcessor::paramInMonitorMonoPan     ("inmonmonopan");
String SonobusAudioProcessor::paramInMonitorPan1     ("inmonpan1");
String SonobusAudioProcessor::paramInMonitorPan2     ("inmonpan2");
String SonobusAudioProcessor::paramWet     ("wet");
String SonobusAudioProcessor::paramBufferTime  ("buffertime");
String SonobusAudioProcessor::paramDefaultNetbufMs ("defnetbuf");
String SonobusAudioProcessor::paramDefaultAutoNetbuf ("defnetauto");
String SonobusAudioProcessor::paramDefaultSendQual ("defsendqual");
String SonobusAudioProcessor::paramMainSendMute ("mastsendmute");
String SonobusAudioProcessor::paramMainRecvMute ("mastrecvmute");
String SonobusAudioProcessor::paramMainInMute ("mastinmute");
String SonobusAudioProcessor::paramMainMonitorSolo ("mastmonsolo");
String SonobusAudioProcessor::paramMetEnabled ("metenabled");
String SonobusAudioProcessor::paramMetGain     ("metgain");
String SonobusAudioProcessor::paramMetTempo     ("mettempo");
String SonobusAudioProcessor::paramMetTimeSig   ("mettimesig");
String SonobusAudioProcessor::paramSendChannels    ("sendchannels");
String SonobusAudioProcessor::paramSendMetAudio    ("sendmetaudio");
String SonobusAudioProcessor::paramMetMuted        ("metmuted");
String SonobusAudioProcessor::paramMetSendToStream ("metsendtostream");
String SonobusAudioProcessor::paramSendFileAudio    ("sendfileaudio");
String SonobusAudioProcessor::paramSendSoundboardAudio    ("sendsoundboardaudio");
String SonobusAudioProcessor::paramHearLatencyTest   ("hearlatencytest");
String SonobusAudioProcessor::paramMetIsRecorded   ("metisrecorded");
String SonobusAudioProcessor::paramMainReverbEnabled  ("mainreverbenabled");
String SonobusAudioProcessor::paramMainReverbLevel  ("nmainreverblevel");
String SonobusAudioProcessor::paramMainReverbSize  ("mainreverbsize");
String SonobusAudioProcessor::paramMainReverbDamping  ("mainreverbdamp");
String SonobusAudioProcessor::paramMainReverbPreDelay  ("mainreverbpredelay");
String SonobusAudioProcessor::paramMainReverbModel  ("mainreverbmodel");
String SonobusAudioProcessor::paramDynamicResampling  ("dynamicresampling");
String SonobusAudioProcessor::paramAutoReconnectLast  ("reconnectlast");
String SonobusAudioProcessor::paramDefaultPeerLevel  ("defPeerLevel");
String SonobusAudioProcessor::paramSyncMetToHost  ("syncMetHost");
String SonobusAudioProcessor::paramSyncMetToFilePlayback  ("syncMetFile");
String SonobusAudioProcessor::paramInputReverbLevel  ("inreverblevel");
String SonobusAudioProcessor::paramInputReverbSize  ("inreverbsize");
String SonobusAudioProcessor::paramInputReverbDamping  ("inreverbdamp");
String SonobusAudioProcessor::paramInputReverbPreDelay  ("inreverbpredelay");

SonobusAudioProcessor::BusesProperties SonobusAudioProcessor::getDefaultLayout()
{
    auto props = SonobusAudioProcessor::BusesProperties();
    auto plugtype = PluginHostType::getPluginLoadedAs();

    // common to all
    props = props.withInput  ("Main In",  AudioChannelSet::stereo(), true)
    .withOutput ("Mix Out", AudioChannelSet::stereo(), true);


    // extra inputs
    if (plugtype == AudioProcessor::wrapperType_AAX) {
        // only one sidechain mono allowed, doesn't even work anyway
        props = props.withInput ("Aux 1 In", AudioChannelSet::mono(), ALTBUS_ACTIVE);
    } else if (plugtype == AudioProcessor::wrapperType_VST || plugtype == AudioProcessor::wrapperType_Standalone) {
        // Standalone uses AudioProcessorPlayer with a single main in/out bus
        // layout; extra DAW aux buses break checkBusesLayoutSupported() and
        // force fallback to 2-in/2-out instead of matching active device inputs.
    } else {
        // throw in some input sidechains
        props = props.withInput  ("Aux 1 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 2 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 3 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 4 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 5 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 6 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 7 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 8 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE);
    }

    // outputs
    if (plugtype == AudioProcessor::wrapperType_VST || plugtype == AudioProcessor::wrapperType_Standalone) {
        // no multi-bus outputs for VST2 (OBS) or Standalone (single main bus)
    } else {
        props = props.withOutput ("Aux 1 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 2 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 3 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 4 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 5 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 6 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 7 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 8 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE);
    }

    return props;
}


//==============================================================================
SonobusAudioProcessor::SonobusAudioProcessor()
    : AudioProcessor(getDefaultLayout()), mReconnectTimer(*this),
      soundboardChannelProcessor(std::make_unique<SoundboardChannelProcessor>()), mGlobalState("SonobusGlobalState"),
      mState(
          *this, &mUndoManager, "SonoBusAoO",
          {
              std::make_unique<AudioParameterFloat>(ParameterID(paramInGain, 1), TRANS("In Gain"),
                                                    NormalisableRange<float>(0.0, 4.0, 0.0, 0.33), mInGain.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),

              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInMonitorMonoPan, 1), TRANS("In Pan"), NormalisableRange<float>(-1.0, 1.0, 0.0),
                  mInMonMonoPan.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String {
                          if (fabs(v) < 0.01)
                              return TRANS("C");
                          return String((int)rint(abs(v * 100.0f))) + ((v > 0 ? "% R" : "% L"));
                      })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 1e-2f; })),

              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInMonitorPan1, 1), TRANS("In Pan 1"), NormalisableRange<float>(-1.0, 1.0, 0.0),
                  mInMonPan1.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String {
                          if (fabs(v) < 0.01)
                              return TRANS("C");
                          return String((int)rint(abs(v * 100.0f))) + ((v > 0 ? "% R" : "% L"));
                      })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 1e-2f; })),

              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInMonitorPan2, 1), TRANS("In Pan 2"), NormalisableRange<float>(-1.0, 1.0, 0.0),
                  mInMonPan2.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String {
                          if (fabs(v) < 0.01)
                              return TRANS("C");
                          return String((int)rint(abs(v * 100.0f))) + ((v > 0 ? "% R" : "% L"));
                      })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 1e-2f; })),

              std::make_unique<AudioParameterFloat>(ParameterID(paramDry, 1), TRANS("Dry Level"),
                                                    NormalisableRange<float>(0.0, 1.0, 0.0, 0.5),
                                                    JUCEApplicationBase::isStandaloneApp() ? mDry.get() : 1.0f,
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),

              std::make_unique<AudioParameterFloat>(ParameterID(paramWet, 1), TRANS("Output Level"),
                                                    NormalisableRange<float>(0.0, 2.0, 0.0, 0.5), mWet.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),

              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramDefaultNetbufMs, 1), TRANS("Default Jitter Buffer Time"),
                  NormalisableRange<float>(0.0, mMaxBufferTime.get(), 0.001, 0.5), mBufferTime.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction(
                          [](float v, int maxlen) -> String { return String(v * 1000.0) + " ms"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 1e-3f; })),
              std::make_unique<AudioParameterChoice>(ParameterID(paramSendChannels, 1), TRANS("Send Channels"),
                                                     StringArray({"Match # Inputs", "Send Mono", "Send Stereo"}),
                                                     JUCEApplicationBase::isStandaloneApp() ? mSendChannels.get() : 0),

              std::make_unique<AudioParameterBool>(ParameterID(paramMetEnabled, 1), TRANS("Metronome Enabled"),
                                                   mMetEnabled.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramSendMetAudio, 1), TRANS("Send Metronome Audio"),
                                                   mSendMet.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMetMuted, 1), TRANS("Metronome Mute"),
                                                   mMetMuted.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMetSendToStream, 1),
                                                   TRANS("Send Metronome to Stream"), mMetSendToStream.get()),
              std::make_unique<AudioParameterFloat>(ParameterID(paramMetGain, 1), TRANS("Metronome Gain"),
                                                    NormalisableRange<float>(0.0, 1.0, 0.0, 0.5), mMetGain.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),

              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramMetTempo, 1), TRANS("Metronome Tempo"),
                  NormalisableRange<float>(10.0, 400.0, 1, 0.5), mMetTempo.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String { return String(v) + " bpm"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue(); })),

              std::make_unique<AudioParameterChoice>(ParameterID(paramMetTimeSig, 1), TRANS("Metronome Time Signature"),
                                                     SonoAudio::Metronome::getTimeSignatureChoices(),
                                                     mMetTimeSig.get()),

              std::make_unique<AudioParameterBool>(ParameterID(paramSendFileAudio, 1), TRANS("Send Playback Audio"),
                                                   mSendPlaybackAudio.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramSendSoundboardAudio, 1),
                                                   TRANS("Send Soundboard Audio"), mSendSoundboardAudio.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramHearLatencyTest, 1), TRANS("Hear Latency Test"),
                                                   mHearLatencyTest.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMetIsRecorded, 1),
                                                   TRANS("Record Metronome to File"), mMetIsRecorded.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMainReverbEnabled, 1), TRANS("Main Reverb Enabled"),
                                                   mMainReverbEnabled.get()),
              std::make_unique<AudioParameterFloat>(ParameterID(paramMainReverbLevel, 1), TRANS("Main Reverb Level"),
                                                    NormalisableRange<float>(0.0, 1.0, 0.0, 0.4),
                                                    mMainReverbLevel.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramMainReverbSize, 1), TRANS("Main Reverb Size"),
                  NormalisableRange<float>(0.0, 1.0, 0.0), mMainReverbSize.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction(
                          [](float v, int maxlen) -> String { return String((int)(v * 100)) + " %"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 0.01f; })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramMainReverbDamping, 1), TRANS("Main Reverb Damping"),
                  NormalisableRange<float>(0.0, 1.0, 0.0), mMainReverbDamping.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction(
                          [](float v, int maxlen) -> String { return String((int)(v * 100)) + " %"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 0.01f; })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramMainReverbPreDelay, 1), TRANS("Pre-Delay Time"),
                  NormalisableRange<float>(0.0, 100.0, 1.0, 1.0), mMainReverbPreDelay.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String { return String(v, 0) + " ms"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue(); })),

              std::make_unique<AudioParameterChoice>(ParameterID(paramMainReverbModel, 1), TRANS("Main Reverb Model"),
                                                     StringArray({"Freeverb", "MVerb", "Zita"}),
                                                     mMainReverbModel.get()),

              std::make_unique<AudioParameterBool>(ParameterID(paramMainSendMute, 1), TRANS("Main Send Mute"),
                                                   mMainSendMute.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMainRecvMute, 1), TRANS("Main Receive Mute"),
                                                   mMainRecvMute.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMainInMute, 1), TRANS("Main In Mute"),
                                                   mMainInMute.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramMainMonitorSolo, 1), TRANS("Main Monitor Solo"),
                                                   mMainMonitorSolo.get()),

              std::make_unique<AudioParameterChoice>(
                  ParameterID(paramDefaultAutoNetbuf, 1), TRANS("Def Auto Net Buffer Mode"),
                  StringArray({"Off", "Auto-Increase", "Auto-Full", "Initial-Auto"}), defaultAutoNetbufMode),

              std::make_unique<AudioParameterInt>(ParameterID(paramDefaultSendQual, 1), TRANS("Def Send Format"), 0, 14,
                                                  mDefaultAudioFormatIndex),
              std::make_unique<AudioParameterBool>(ParameterID(paramDynamicResampling, 1), TRANS("Dynamic Resampling"),
                                                   mDynamicResampling.get()),
              std::make_unique<AudioParameterBool>(ParameterID(paramAutoReconnectLast, 1), TRANS("Reconnect Last"),
                                                   mAutoReconnectLast.get()),
              std::make_unique<AudioParameterFloat>(ParameterID(paramDefaultPeerLevel, 1), TRANS("Default User Level"),
                                                    NormalisableRange<float>(0.0, 1.0, 0.0, 0.5), mDefUserLevel.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),
              std::make_unique<AudioParameterBool>(ParameterID(paramSyncMetToHost, 1), TRANS("Sync to Host"),
                                                   JUCEApplicationBase::isStandaloneApp() ? false : true),
              std::make_unique<AudioParameterFloat>(ParameterID(paramInputReverbLevel, 1), TRANS("Input Reverb Level"),
                                                    NormalisableRange<float>(0.0, 1.0, 0.0, 0.4),
                                                    mInputReverbLevel.get(),
                                                    AudioParameterFloatAttributes()
                                                        .withLabel("")
                                                        .withCategory(AudioProcessorParameter::genericParameter)
                                                        .withStringFromValueFunction([](float v, int maxlen) -> String {
                                                            return Decibels::toString(Decibels::gainToDecibels(v), 1);
                                                        })
                                                        .withValueFromStringFunction([](const String& s) -> float {
                                                            return Decibels::decibelsToGain(s.getFloatValue());
                                                        })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInputReverbSize, 1), TRANS("Input Reverb Size"),
                  NormalisableRange<float>(0.0, 1.0, 0.0), mInputReverbSize.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction(
                          [](float v, int maxlen) -> String { return String((int)(v * 100)) + " %"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 0.01f; })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInputReverbDamping, 1), TRANS("Input Reverb Damping"),
                  NormalisableRange<float>(0.0, 1.0, 0.0), mInputReverbDamping.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction(
                          [](float v, int maxlen) -> String { return String((int)(v * 100)) + " %"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue() * 0.01f; })),
              std::make_unique<AudioParameterFloat>(
                  ParameterID(paramInputReverbPreDelay, 1), TRANS("Input Reverb Pre-Delay Time"),
                  NormalisableRange<float>(0.0, 100.0, 1.0, 1.0), mInputReverbPreDelay.get(),
                  AudioParameterFloatAttributes()
                      .withLabel("")
                      .withCategory(AudioProcessorParameter::genericParameter)
                      .withStringFromValueFunction([](float v, int maxlen) -> String { return String(v, 0) + " ms"; })
                      .withValueFromStringFunction([](const String& s) -> float { return s.getFloatValue(); })),
              std::make_unique<AudioParameterBool>(ParameterID(paramSyncMetToFilePlayback, 1),
                                                   TRANS("Sync Met to File Playback"), false),

          })
{
    mState.addParameterListener (paramInGain, this);
    mState.addParameterListener (paramDry, this);
    mState.addParameterListener (paramWet, this);
    mState.addParameterListener (paramInMonitorMonoPan, this);
    mState.addParameterListener (paramInMonitorPan1, this);
    mState.addParameterListener (paramInMonitorPan2, this);
    mState.addParameterListener (paramDefaultAutoNetbuf, this);
    mState.addParameterListener (paramDefaultNetbufMs, this);
    mState.addParameterListener (paramDefaultSendQual, this);
    mState.addParameterListener (paramMainSendMute, this);
    mState.addParameterListener (paramMainRecvMute, this);
    mState.addParameterListener (paramMetEnabled, this);
    mState.addParameterListener (paramMetGain, this);
    mState.addParameterListener (paramMetTempo, this);
    mState.addParameterListener (paramMetTimeSig, this);
    mState.addParameterListener (paramSendMetAudio, this);
    mState.addParameterListener (paramMetMuted, this);
    mState.addParameterListener (paramMetSendToStream, this);
    mState.addParameterListener (paramSendFileAudio, this);
    mState.addParameterListener (paramSendSoundboardAudio, this);
    mState.addParameterListener (paramHearLatencyTest, this);
    mState.addParameterListener (paramMetIsRecorded, this);
    mState.addParameterListener (paramMainReverbEnabled, this);
    mState.addParameterListener (paramMainReverbSize, this);
    mState.addParameterListener (paramMainReverbLevel, this);
    mState.addParameterListener (paramMainReverbDamping, this);
    mState.addParameterListener (paramMainReverbPreDelay, this);
    mState.addParameterListener (paramMainReverbModel, this);
    mState.addParameterListener (paramSendChannels, this);
    mState.addParameterListener (paramDynamicResampling, this);
    mState.addParameterListener (paramAutoReconnectLast, this);
    mState.addParameterListener (paramMainInMute, this);
    mState.addParameterListener (paramMainMonitorSolo, this);
    mState.addParameterListener (paramDefaultPeerLevel, this);
    mState.addParameterListener (paramSyncMetToHost, this);
    mState.addParameterListener (paramSyncMetToFilePlayback, this);
    mState.addParameterListener (paramInputReverbSize, this);
    mState.addParameterListener (paramInputReverbLevel, this);
    mState.addParameterListener (paramInputReverbDamping, this);
    mState.addParameterListener (paramInputReverbPreDelay, this);

    for (int i=0; i < MAX_PEERS; ++i) {
        for (int j=0; j < MAX_PEERS; ++j) {
            mRemoteSendMatrix[i][j] = false;
        }
    }

   
    
    // SonoRoom: the self stream-output insert chain is always stereo
    // (our send mix is folded into 2 channels for the stream device).
    selfStreamInsert->setReceiveChannels(2);
    masterInsert->setReceiveChannels(2);
    masterPostInsert->setReceiveChannels(2);

    // use this to match our main app support dir
    PropertiesFile::Options options;
    options.applicationName     = "SonoBus";
    options.filenameSuffix      = ".xml";
    options.osxLibrarySubFolder = "Application Support/SonoBus";
   #if JUCE_LINUX
    options.folderName          = "~/.config/sonobus";
   #else
    options.folderName          = "";
   #endif

    mSupportDir = options.getDefaultFile().getParentDirectory();

   
    
#if (JUCE_IOS)
    mDefaultRecordDir = URL(File::getSpecialLocation (File::userDocumentsDirectory));
    if (mDefaultRecordDir.isLocalFile()) {
        mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
    }
    DBG("Default record dir: " << mDefaultRecordDir.toString(false));
#elif (JUCE_ANDROID)
    //auto parentDir = File::getSpecialLocation (File::userApplicationDataDirectory);
    //parentDir = parentDir.getChildFile("Recordings");
    //mDefaultRecordDir = URL(parentDir);
    //mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
    // LEAVE EMPTY by default
#else
    auto parentDir = File::getSpecialLocation (File::userMusicDirectory);
    parentDir = parentDir.getChildFile("SonoRoom").getChildFile("Recordings");
    mDefaultRecordDir = URL(parentDir);
    mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
#endif


    initFormats();
    
    mDefaultAutoNetbufModeParam = mState.getParameter(paramDefaultAutoNetbuf);
    mDefaultAudioFormatParam = mState.getParameter(paramDefaultSendQual);

    const bool isplugin = !JUCEApplicationBase::isStandaloneApp();
    if (isplugin) {
        // default dry to 1.0 if plugin
        mDry = 1.0;
        mSendChannels = 0; // match inputs default for plugin
        mSyncMetToHost = true;
    } else {
        mDry = 0.0;
        mSyncMetToHost = false;
    }

    mState.getParameter(paramDry)->setValue(mDry.get());
    mState.getParameter(paramSendChannels)->setValue(mState.getParameter(paramSendChannels)->convertTo0to1(mSendChannels.get()));

    mTempoParameter = mState.getParameter(paramMetTempo);
    
    mMetronome = std::make_unique<SonoAudio::Metronome>();
    
    mMetronome->loadBarSoundFromBinaryData(BinaryData::bar_click_wav, BinaryData::bar_click_wavSize);
    mMetronome->loadBeatSoundFromBinaryData(BinaryData::beat_click_wav, BinaryData::beat_click_wavSize);
    mMetronome->setTempo(100.0);
    {
        const auto& metTs = SonoAudio::Metronome::getTimeSignaturePreset(mMetTimeSig.get());
        mMetronome->setTimeSignature(metTs.beatsPerBar, metTs.beatUnit);
    }
    
    mMainReverb = std::make_unique<Reverb>();
    mMainReverbParams.dryLevel = 0.0f;
    mMainReverbParams.wetLevel = mMainReverbLevel.get() * 0.5f;
    mMainReverbParams.damping = mMainReverbDamping.get();
    mMainReverbParams.roomSize = jmap(mMainReverbSize.get(), 0.55f, 1.0f);
    mMainReverb->setParameters(mMainReverbParams);


    for (int i=0; i < MAX_CHANGROUPS; ++i) {

        // default to all independent
        mInputChannelGroups[i].params.chanStartIndex = i;
        mInputChannelGroups[i].params.numChannels = 1;

        mInputChannelGroups[i].params.setToDefaults(isplugin);
    }

    mMetChannelGroup.params.name = TRANS("Metronome");
    mMetChannelGroup.params.numChannels = 1;
    mMetChannelGroup.params.isMetronome = true;

    mRecMetChannelGroup.params.name = TRANS("Metronome");
    mRecMetChannelGroup.params.numChannels = 1;
    mRecMetChannelGroup.params.isMetronome = true;

    mFilePlaybackChannelGroup.params.name = TRANS("File Playback");
    mFilePlaybackChannelGroup.params.numChannels = 2;

    mRecFilePlaybackChannelGroup.params.name = TRANS("File Playback");
    mRecFilePlaybackChannelGroup.params.numChannels = 2;


    mTransportSource.addChangeListener(this);
    
    // audio setup
    mFormatManager.registerBasicFormats();    
    
    initializeAoo();

    mFreshInit = false; // need to ensure this before loaddefaultpluginstate

    if (isplugin) {
        loadDefaultPluginSettings();
    }
    
    loadGlobalState();
    
    moveOldMisplacedFiles();

    mFreshInit = true;
    startTimerHz(30);
}

SonobusAudioProcessor::~SonobusAudioProcessor()
{
    sharedReverbAlive->store(false);
    pluginRestoreAlive->store(false);
    closeSharedReverbPluginEditor();
    stopTimer();
    mTransportSource.setSource(nullptr);
    mTransportSource.removeChangeListener(this);

    stopRecordingToFile();
    cleanupAoo();
}

void SonobusAudioProcessor::moveOldMisplacedFiles()
{
    // old dummy mistake location
    PropertiesFile::Options dummyoptions;
    dummyoptions.applicationName     = "dummy";
    dummyoptions.filenameSuffix      = ".xml";
    dummyoptions.osxLibrarySubFolder = "Application Support/SonoBus";
   #if JUCE_LINUX
    dummyoptions.folderName          = "~/.config/sonobus";
   #else
    dummyoptions.folderName          = "";
   #endif
    auto dummyloc = dummyoptions.getDefaultFile().getParentDirectory();
    
    if (dummyloc.getFullPathName().contains("dummy") && dummyloc.exists()) {
        // move any files from here into our real one... (and outside the iterator loop in case it gets mad)
        std::vector<File> tomove;
        for (auto entry : RangedDirectoryIterator(dummyloc, false)) {
            tomove.push_back(entry.getFile());
        }
        for (auto & file : tomove) {
            auto targfile = mSupportDir.getNonexistentChildFile(file.getFileNameWithoutExtension(), file.getFileExtension());
            if (file.moveFileTo(targfile)) {
                DBG("Moving old misplaced file: " << file.getFullPathName() << " to: " << targfile.getFullPathName());
            }
        }
    }
    
}


void SonobusAudioProcessor::setUseSpecificUdpPort(int port)
{
    mUseSpecificUdpPort = port;
    
    if (port != 0) {
        if (port != mUdpLocalPort) {
            cleanupAoo();
            initializeAoo(port);
        }
    }
}

void SonobusAudioProcessor::AudioCodecFormatInfo::computeName()
{
    if (codec == SonobusAudioProcessor::CodecOpus) {
        name = String::formatted("Opus %d kbps/ch", bitrate / 1000);
    } else {
        if (bitdepth == 2) {
            name = "PCM 16 bit";
        } else if (bitdepth == 3) {
            name = "PCM 24 bit";
        } else if (bitdepth == 4) {
            name = "PCM 32 bit float";
        } else if (bitdepth == 8) {
            name = "PCM 64 bit float";
        }
    }
}

void SonobusAudioProcessor::initFormats()
{
    mAudioFormats.clear();

    // low bandwidth to high
    // mAudioFormats.add(AudioCodecFormatInfo(8000, 10, OPUS_SIGNAL_MUSIC, 960));
    mAudioFormats.add(AudioCodecFormatInfo(16000, 10, OPUS_SIGNAL_MUSIC, 960));
    mAudioFormats.add(AudioCodecFormatInfo(24000, 10, OPUS_SIGNAL_MUSIC, 480));
    mAudioFormats.add(AudioCodecFormatInfo(48000, 10, OPUS_SIGNAL_MUSIC, 240));
    mAudioFormats.add(AudioCodecFormatInfo(64000, 10, OPUS_SIGNAL_MUSIC, 240));
    mAudioFormats.add(AudioCodecFormatInfo(96000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(128000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(160000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(256000, 10, OPUS_SIGNAL_MUSIC, 120));

    mAudioFormats.add(AudioCodecFormatInfo(2));
    mAudioFormats.add(AudioCodecFormatInfo(3));
    mAudioFormats.add(AudioCodecFormatInfo(4));
    // mAudioFormats.add(AudioCodecFormatInfo(CodecPCM, 8)); // insanity!
}

int SonobusAudioProcessor::findFormatIndex(SonobusAudioProcessor::AudioCodecFormatCodec codec, int bitrate,
                                           int bitdepth) const
{
    for (int i = 0; i < mAudioFormats.size(); ++i) {
        const auto& format = mAudioFormats.getReference(i);
        if (format.codec == codec) {
            if (format.codec == CodecOpus) {
                if (format.bitrate == bitrate) {
                    return i;
                }
            } else if (bitdepth == format.bitdepth) {
                return i;
            }
        }
    }

    return -1;
}

String SonobusAudioProcessor::getAudioCodeFormatName(int formatIndex) const
{
    if (formatIndex >= mAudioFormats.size() || formatIndex < 0)
        return "";

    const AudioCodecFormatInfo& info = mAudioFormats.getReference(formatIndex);
    return info.name;
}

bool SonobusAudioProcessor::getAudioCodeFormatInfo(int formatIndex, AudioCodecFormatInfo& retinfo) const
{
    if (formatIndex >= mAudioFormats.size() || formatIndex < 0)
        return false;
    retinfo = mAudioFormats.getReference(formatIndex);
    return true;
}

void SonobusAudioProcessor::setDefaultAudioCodecFormat(int formatIndex)
{
    if (formatIndex < mAudioFormats.size() && formatIndex >= 0) {
        mDefaultAudioFormatIndex = formatIndex;
        mDefaultAudioFormatParam->setValueNotifyingHost(
            mDefaultAudioFormatParam->convertTo0to1(mDefaultAudioFormatIndex));
    }
}

int SonobusAudioProcessor::getSafeCodecFormat(int formatIndex) const
{
    if (!isPositiveAndBelow(formatIndex, mAudioFormats.size()) ||
        (automaticSafeCodec.get() && mAudioFormats.getReference(formatIndex).hasBassDropoutRisk()))
        return findFormatIndex(CodecOpus, 96000, 0);
    return formatIndex;
}

void SonobusAudioProcessor::applyDefaultSendFormatToPeers()
{
    const ScopedWriteLock lock(mCoreLock);
    for (auto* peer : mRemotePeers) {
        if (peer->lowLatencyFormatSaved)
            peer->savedLowLatencyFormatIndex = mDefaultAudioFormatIndex;
        if (peer->formatIndex == mDefaultAudioFormatIndex)
            continue;
        peer->formatIndex = mDefaultAudioFormatIndex;
        applyPeerSourceFormat(peer);
    }
}

void SonobusAudioProcessor::setAutomaticSafeCodec(bool enabled)
{
    const ScopedReadLock lock(mCoreLock);
    if (automaticSafeCodec.exchange(enabled) == enabled)
        return;
    for (auto* peer : mRemotePeers) {
        peer->oursource->set_respect_codec_change_requests(!enabled);
        peer->latencysource->set_respect_codec_change_requests(!enabled);
        peer->echosource->set_respect_codec_change_requests(!enabled);
        const int preferred = peer->formatIndex < 0 ? mDefaultAudioFormatIndex : peer->formatIndex;
        if (isPositiveAndBelow(preferred, mAudioFormats.size()) &&
            mAudioFormats.getReference(preferred).hasBassDropoutRisk())
            applyPeerSourceFormat(peer);
    }
}

void SonobusAudioProcessor::setDefaultAutoresizeBufferMode(AutoNetBufferMode flag)
{
    defaultAutoNetbufMode = flag;
    mDefaultAutoNetbufModeParam->setValueNotifyingHost(
        mDefaultAutoNetbufModeParam->convertTo0to1(defaultAutoNetbufMode));
}

void SonobusAudioProcessor::parameterChanged(const String& parameterID, float newValue)
{
    if (parameterID == paramDry) {
        mDry = newValue;
    } else if (parameterID == paramInGain) {
        // mInGain = newValue; // NO LONGER USE GLOBAL mInGain

        // for now just apply it to the first input channel group
        // mInputChannelGroups[0].gain = newValue;
    } else if (parameterID == paramMetGain) {
        mMetGain = newValue;
        // mMetChannelGroup.params.gain = newValue;
    } else if (parameterID == paramMetTempo) {
        mMetTempo = newValue;
    } else if (parameterID == paramMetTimeSig) {
        mMetTimeSig = (int)newValue;
    } else if (parameterID == paramMetEnabled) {
        mMetEnabled = newValue > 0;
    } else if (parameterID == paramDynamicResampling) {
        mDynamicResampling = newValue > 0;
        updateDynamicResampling();
    } else if (parameterID == paramAutoReconnectLast) {
        mAutoReconnectLast = newValue > 0;
    } else if (parameterID == paramDefaultPeerLevel) {
        mDefUserLevel = newValue;
    } else if (parameterID == paramSyncMetToHost) {
        mSyncMetToHost = newValue > 0;
    } else if (parameterID == paramSyncMetToFilePlayback) {
        mSyncMetStartToPlayback = newValue > 0;
    } else if (parameterID == paramSendChannels) {
        mSendChannels = (int)newValue;

        setRemotePeerNominalSendChannelCount(-1, mSendChannels.get());
        updateRemotePeerUserFormat();
    } else if (parameterID == paramMainReverbSize) {
        mMainReverbSize = newValue;
        mMainReverbParams.roomSize =
            jmap(mMainReverbSize.get(), 0.55f, 1.0f); //  mMainReverbSize.get() * 0.55f + 0.45f;
        mReverbParamsChanged = true;

        mMReverb.setParameter(MVerbFloat::SIZE, jmap(mMainReverbSize.get(), 0.45f, 0.95f));
        mMReverb.setParameter(MVerbFloat::DECAY, jmap(mMainReverbSize.get(), 0.45f, 0.95f));

        // mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60", jlimit(1.0f, 8.0f,
        // mMainReverbSize.get() * 7.0f + 1.0f));
        // mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60", jlimit(1.0f, 8.0f,
        // mMainReverbSize.get() * 7.0f + 1.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60",
                                   jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60",
                                   jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));

        // mMainReverb->setParameters(mMainReverbParams);
    } else if (parameterID == paramMainReverbLevel) {
        mMainReverbLevel = newValue;
        mMainReverbParams.wetLevel = mMainReverbLevel.get() * 0.35f;
        mReverbParamsChanged = true;
        mMReverb.setParameter(MVerbFloat::GAIN, jmap(mMainReverbLevel.get(), 0.0f, 0.8f));

        // mZitaControl.setParamValue("/Zita_Rev1/Output/Level", jlimit(-70.0f, 40.0f,
        // Decibels::gainToDecibels(mMainReverbLevel.get()) + 0.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Output/Level",
                                   jlimit(-70.0f, 40.0f, Decibels::gainToDecibels(mMainReverbLevel.get()) + 6.0f));
        // mMainReverb->setParameters(mMainReverbParams);
    } else if (parameterID == paramMainReverbDamping) {
        mMainReverbDamping = newValue;
        mMainReverbParams.damping = mMainReverbDamping.get();
        mReverbParamsChanged = true;
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/HF_Damping",
                                   jmap(mMainReverbDamping.get(), 23520.0f, 1500.0f));
        mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mMainReverbDamping.get(), 0.0f, 0.85f));

    } else if (parameterID == paramMainReverbPreDelay) {
        mMainReverbPreDelay = newValue;
        mZitaControl.setParamValue("/Zita_Rev1/Input/In_Delay", jlimit(0.0f, 100.0f, mMainReverbPreDelay.get()));
        mMReverb.setParameter(MVerbFloat::PREDELAY,
                              jmap(mMainReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms

    } else if (parameterID == paramMainReverbEnabled) {
        mMainReverbEnabled = newValue > 0;
    } else if (parameterID == paramMainReverbModel) {
        mMainReverbModel = (int)newValue;

        mReverbParamsChanged = true;
    } else if (parameterID == paramInputReverbSize) {
        mInputReverbSize = newValue;

        mInputReverb.setParameter(MVerbFloat::SIZE, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
        mInputReverb.setParameter(MVerbFloat::DECAY, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    } else if (parameterID == paramInputReverbLevel) {
        mInputReverbLevel = newValue;
        mInputReverb.setParameter(MVerbFloat::GAIN, jmap(mInputReverbLevel.get(), 0.0f, 0.8f));
    } else if (parameterID == paramInputReverbDamping) {
        mInputReverbDamping = newValue;
        mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mInputReverbDamping.get(), 0.0f, 0.85f));

    } else if (parameterID == paramInputReverbPreDelay) {
        mInputReverbPreDelay = newValue;
        mInputReverb.setParameter(MVerbFloat::PREDELAY, jmap(mInputReverbPreDelay.get(), 0.0f, 100.0f, 0.0f,
                                                             0.5f)); // takes 0->1  where = 200ms
    }

    else if (parameterID == paramSendFileAudio) {
        mSendPlaybackAudio = newValue > 0;

#if 0
        if (mTransportSource.isPlaying() && mSendPlaybackAudio.get()) {
            // override sending
            int srcchans = mCurrentAudioFileSource ? mCurrentAudioFileSource->getAudioFormatReader()->numChannels : 2;
            setRemotePeerOverrideSendChannelCount(-1, jmax(getMainBusNumInputChannels(), srcchans)); // should be something different?
        }
        else if (!mSendPlaybackAudio.get()) {
            // remove override
            setRemotePeerOverrideSendChannelCount(-1, -1); 
        }
#endif
    } else if (parameterID == paramSendSoundboardAudio) {
        mSendSoundboardAudio = newValue > 0;
    } else if (parameterID == paramHearLatencyTest) {
        mHearLatencyTest = newValue > 0;
    } else if (parameterID == paramMetIsRecorded) {
        mMetIsRecorded = newValue > 0;
    } else if (parameterID == paramSendMetAudio) {
        mSendMet = newValue > 0;
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    } else if (parameterID == paramMetMuted) {
        mMetMuted = newValue > 0;
    } else if (parameterID == paramMetSendToStream) {
        mMetSendToStream = newValue > 0;
    } else if (parameterID == paramMainInMute) {
        mMainInMute = newValue > 0;
    } else if (parameterID == paramMainMonitorSolo) {
        mMainMonitorSolo = newValue > 0;
        mAnythingSoloed = hasActiveSolo();
    } else if (parameterID == paramMainSendMute) {
        const ScopedWriteLock sl(mCoreLock);
        mMainSendMute = newValue > 0;
        markSharedReverbDestinationsDirty();
        for (auto* remote : mRemotePeers) {
            remote->sendAllow = remote->sendAllowCache && !mMainSendMute.get();
            if (!remote->sendAllow) {
                remote->sendActive = false;
                remote->oursource->stop();
            } else if (remote->connected || remote->groupName.isNotEmpty()) {
                remote->sendActive = true;
                remote->oursource->start();
            }
        }
    } else if (parameterID == paramMainRecvMute) {
        // allow or disallow sending to all peers

        mMainRecvMute = newValue > 0;

        for (int i = 0; i < getNumberRemotePeers(); ++i) {
            bool connected = getRemotePeerConnected(i);
            bool isGroupPeer = getRemotePeerUserName(i).isNotEmpty();

            if (!connected && !isGroupPeer) {
                /*
                 String hostname;
                 int port = 0;
                 processor.getRemotePeerAddressInfo(i, hostname, port);
                 processor.connectRemotePeer(hostname, port);
                 */
            } else {
                if (!mMainRecvMute.get()) {
                    // turns on allow and allows receiving
                    // actually restores from cached values
                    bool cached = getRemotePeerRecvAllow(i, true);
                    setRemotePeerRecvActive(i, cached);
                } else {
                    // turns off sending and allow
                    // set cached value
                    bool curr = getRemotePeerRecvAllow(i);
                    setRemotePeerRecvAllow(i, curr, true); // set cached only

                    setRemotePeerRecvAllow(i, false);
                }
            }
        }
    } else if (parameterID == paramWet) {
        mWet = newValue;
    } else if (parameterID == paramInMonitorMonoPan) {
        // old one
        mInMonMonoPan = newValue;
        mInputChannelGroups[0].params.pan[0] = newValue; // XXX
    } else if (parameterID == paramInMonitorPan1) {
        // old one
        mInMonPan1 = newValue;
        mInputChannelGroups[0].params.panStereo[0] = newValue;
    } else if (parameterID == paramInMonitorPan2) {
        // old one
        mInMonPan2 = newValue;
        mInputChannelGroups[0].params.panStereo[1] = newValue;
    } else if (parameterID == paramDefaultSendQual) {
        mDefaultAudioFormatIndex = (int)newValue;

        if (mChangingDefaultAudioCodecChangesAll) {
            for (int i = 0; i < getNumberRemotePeers(); ++i) {
                setRemotePeerAudioCodecFormat(i, mDefaultAudioFormatIndex);
            }
        }

    } else if (parameterID == paramDefaultNetbufMs) {
        mBufferTime = newValue;
    } else if (parameterID == paramDefaultAutoNetbuf) {
        defaultAutoNetbufMode = (int)newValue;
    }
}

//==============================================================================
const String SonobusAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool SonobusAudioProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool SonobusAudioProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool SonobusAudioProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double SonobusAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int SonobusAudioProcessor::getNumPrograms()
{
    return 1; // NB: some hosts don't cope very well if you tell them there are 0 programs,
              // so this should be at least 1, even if you're not really implementing programs.
}

int SonobusAudioProcessor::getCurrentProgram()
{
    return 0;
}

void SonobusAudioProcessor::setCurrentProgram(int index) {}

const String SonobusAudioProcessor::getProgramName(int index)
{
    return {};
}

void SonobusAudioProcessor::changeProgramName(int index, const String& newName) {}

//==============================================================================
void SonobusAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    const ScopedReadLock sl(mCoreLock);
    const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
    // Use this method as the place to do any pre-playback
    // initialisation that you need..
    bool blocksizechanged = lastSamplesPerBlock != samplesPerBlock;

    int inchannels = getTotalNumInputChannels(); // getMainBusNumInputChannels();
    int outchannels = getMainBusNumOutputChannels();

    lastSamplesPerBlock = currSamplesPerBlock = samplesPerBlock;

    DBG("Prepare to play: SR " << sampleRate << "  prevrate: " << mPrevSampleRate << "  blocksize: " << samplesPerBlock
                               << "  totinch: " << getTotalNumInputChannels() << "  mbinch: "
                               << getMainBusNumInputChannels() << "  outch: " << getMainBusNumOutputChannels());
    DBG("  numinbuses: " << getBusCount(true) << "  numoutbuses: " << getBusCount(false));

    prepareSharedReverbPlugin(sampleRate, samplesPerBlock);
    int peerLoudnessSlot = 5;
    for (auto* peer : mRemotePeers) {
        peer->receiveInsert->prepare(sampleRate, samplesPerBlock);
        peer->mixerLoudnessMeter.prepare(
            sampleRate, roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, peerLoudnessSlot++));
    }
    selfStreamInsert->prepare(sampleRate, samplesPerBlock);
    restoreSelfStreamInsertIfReady();
    masterInsert->setReceiveChannels(2);
    masterPostInsert->setReceiveChannels(2);
    masterInsert->prepare(sampleRate, samplesPerBlock);
    masterPostInsert->prepare(sampleRate, samplesPerBlock);
    restoreSavedMasterInsertsIfReady();
    mSharedAux2Rack->setReceiveChannels(2);
    mSharedAux2Rack->prepare(sampleRate, samplesPerBlock);
    restoreSharedAux2InsertIfReady();
    selfStreamLoudnessMeter.prepare(sampleRate,
                                    roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 0));
    metLoudnessMeter.prepare(sampleRate, roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 1));
    sharedReverbHostLoudnessMeter.prepare(sampleRate,
                                          roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 2));
    sharedReverbReturnLoudnessMeter.prepare(sampleRate,
                                            roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 3));
    outputLoudnessMeter.prepare(sampleRate, roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 4));
    sharedAux2LoudnessMeter.prepare(sampleRate,
                                    roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(sampleRate, 5));
    mLastSelfStreamGain = 1.0f;
    mLastSelfStreamPanL = 1.0f;
    mLastSelfStreamPanR = 1.0f;
    mLastSharedReverbLevel = 0.0f;
    mLastSharedAux2ReturnGain = 0.0f;
    mLastMetGain = 0.0f;

    mMetronome->setSampleRate(sampleRate);
    mMainReverb->setSampleRate(sampleRate);
    mMReverb.setSampleRate(sampleRate);
    mInputReverb.setSampleRate(sampleRate);

    mZitaReverb.init(sampleRate);
    mZitaReverb.buildUserInterface(&mZitaControl);

    // DBG("Zita Reverb Params:");
    // for(int i=0; i < mZitaControl.getParamsCount(); i++){
    //     DBG(mZitaControl.getParamAddress(i));
    // }

    // setting default values for the Faust module parameters
    mZitaControl.setParamValue("/Zita_Rev1/Output/Dry/Wet_Mix", -1.0f);
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60",
                               jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60",
                               jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Output/Level",
                               jlimit(-70.0f, 40.0f, Decibels::gainToDecibels(mMainReverbLevel.get()) + 6.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/HF_Damping",
                               jmap(mMainReverbDamping.get(), 23520.0f, 1500.0f));

    //

    mMReverb.setParameter(MVerbFloat::MIX, 1.0f); // full wet
    mMReverb.setParameter(MVerbFloat::GAIN, jmap(mMainReverbLevel.get(), 0.0f, 0.8f));
    mMReverb.setParameter(MVerbFloat::SIZE, jmap(mMainReverbSize.get(), 0.45f, 0.95f));
    mMReverb.setParameter(MVerbFloat::DECAY, jmap(mMainReverbSize.get(), 0.45f, 0.95f));
    mMReverb.setParameter(MVerbFloat::EARLYMIX, 0.75f);
    mMReverb.setParameter(MVerbFloat::PREDELAY,
                          jmap(mMainReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms
    mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, mMainReverbDamping.get());
    mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mMainReverbDamping.get(), 0.0f, 0.85f));
    mMReverb.setParameter(MVerbFloat::BANDWIDTHFREQ, 1.0f);
    mMReverb.setParameter(MVerbFloat::DENSITY, 0.5f);

    mInputReverb.setParameter(MVerbFloat::MIX, 1.0f); // full wet
    mInputReverb.setParameter(MVerbFloat::GAIN, jmap(mInputReverbLevel.get(), 0.0f, 0.8f));
    mInputReverb.setParameter(MVerbFloat::SIZE, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    mInputReverb.setParameter(MVerbFloat::DECAY, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    mInputReverb.setParameter(MVerbFloat::EARLYMIX, 0.75f);
    mInputReverb.setParameter(MVerbFloat::PREDELAY,
                              jmap(mInputReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms
    mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, mInputReverbDamping.get());
    mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mInputReverbDamping.get(), 0.0f, 0.85f));
    mInputReverb.setParameter(MVerbFloat::BANDWIDTHFREQ, 1.0f);
    mInputReverb.setParameter(MVerbFloat::DENSITY, 0.5f);

    mMainReverbParams.roomSize = jmap(mMainReverbSize.get(), 0.55f, 1.0f);
    mMainReverb->setParameters(mMainReverbParams);

    mTransportBlockSize = jmax(2048, samplesPerBlock);
    mTransportSource.prepareToPlay(mTransportBlockSize, getSampleRate());

    // mAooSource->set_format(fmt->header);
    setupSourceFormat(0, mAooDummySource.get());
    mAooDummySource->setup(sampleRate, samplesPerBlock, jmax(1, getTotalNumInputChannels()));

    if (lastInputChannels == 0 || lastOutputChannels == 0 || mInputChannelGroupCount == 0) {
        // first time these are set, do some initialization

        lastInputChannels = inchannels;
        lastOutputChannels = outchannels;

        if (mInputChannelGroupCount == 0) {
            mInputChannelGroupCount = 1;
            mInputChannelGroups[0].params.chanStartIndex = 0;
            mInputChannelGroups[0].params.numChannels =
                jmax(1, getMainBusNumInputChannels()); // default to only as many channels as the main input bus has
            mInputChannelGroups[0].params.monDestStartIndex = 0;
            mInputChannelGroups[0].params.monDestChannels = jmin(2, outchannels);
            mInputChannelGroups[0].commitMonitorDelayParams(); // need to do this too
        }
    } else if (lastInputChannels != inchannels || lastOutputChannels != outchannels) {

        lastInputChannels = inchannels;
        lastOutputChannels = outchannels;
    }

    // if (mInputChannelGroupCount == 0) {
    //     mInputChannelGroupCount = inchannels;
    // }

    // can't be more than number of inchannels
    // mInputChannelGroupCount = jmin(inchannels, mInputChannelGroupCount);
    mInputChannelGroupCount = jmin(MAX_CHANGROUPS, mInputChannelGroupCount);

    inputChannelMute.clearAbove(inchannels);
    inputChannelMute.resetRamps(inchannels);

    for (int i = 0; /*i < mInputChannelGroupCount && */ i < MAX_CHANGROUPS; ++i) {
        mInputChannelGroups[i].init(sampleRate);
    }

    meterRmsWindow = sampleRate * METER_RMS_SEC / currSamplesPerBlock;

    int totsendchans = 0;
    int fileplaychans = mPlaybackChannels.load();
    int soundboardchans = soundboardChannelProcessor->getFileSourceNumberOfChannels();

    soundboardChannelProcessor->prepareToPlay(sampleRate, meterRmsWindow, currSamplesPerBlock);

    for (int cgi = 0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS; ++cgi) {
        totsendchans += mInputChannelGroups[cgi].params.numChannels;
    }
    // plus a possible metronome send
    if (mSendMet.get()) {
        totsendchans += 1;
    }
    if (mSendPlaybackAudio.get()) {
        // plus a possible file sending
        totsendchans += fileplaychans;
    }
    if (mSendSoundboardAudio.get()) {
        // plus a possible soundboard sending
        totsendchans += soundboardchans;
    }

    int realsendchans = mSendChannels.get() <= 0 ? totsendchans : mSendChannels.get() + (mSendMet.get() ? 1 : 0);
    mActiveSendChannels = totsendchans;

    inputMeterSource.resize(inchannels, meterRmsWindow);
    outputMeterSource.resize(outchannels, meterRmsWindow);
    postinputMeterSource.resize(totsendchans, meterRmsWindow);
    metMeterSource.resize(1, 2 * meterRmsWindow);
    filePlaybackMeterSource.resize(fileplaychans, meterRmsWindow);
    sharedReverbHostMeter.resize(roomsharedreverb::maxAooSendChannels, meterRmsWindow);
    sharedReverbSendMeter.resize(2, meterRmsWindow);
    sharedReverbReturnMeter.resize(2, meterRmsWindow);
    sharedAux2ReturnMeter.resize(2, meterRmsWindow);

    if (sendMeterSource.getNumChannels() < realsendchans) {
        sendMeterSource.resize(realsendchans, meterRmsWindow);
    }

    setupSourceFormatsForAll();

    ensureBuffers(samplesPerBlock);

    mMetChannelGroup.init(sampleRate);
    mFilePlaybackChannelGroup.init(sampleRate);
    mRecMetChannelGroup.init(sampleRate);
    mRecFilePlaybackChannelGroup.init(sampleRate);

    if (lrintf(mPrevSampleRate) != lrintf(sampleRate) || blocksizechanged) {

        {
            const ScopedReadLock peersLock(mCoreLock);
            for (int i = 0; i < mRemotePeers.size(); ++i) {
                auto* peer = mRemotePeers.getUnchecked(i);
                if (peer->buffertimeMs < getMinimumRemotePeerBufferTime() ||
                    peer->autosizeBufferMode == AutoNetBufferModeInitAuto)
                    setRemotePeerBufferTime(i, peer->autosizeBufferMode == AutoNetBufferModeInitAuto
                                                   ? getMinimumRemotePeerBufferTime()
                                                   : peer->buffertimeMs);
            }
        }

        mPrevSampleRate = sampleRate;
    }

    sendRemotePeerInfoUpdate();
}

void SonobusAudioProcessor::setupSourceFormatsForAll()
{
    const ScopedReadLock sl(mCoreLock);
    // const ScopedLock slformat (mSourceFormatLock);

    double sampleRate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    setupSharedReverbSource(sampleRate, blockSize);
    int inchannels = getActiveSendChannelCount(); // getTotalNumInputChannels(); // getMainBusNumInputChannels();
    int outchannels = getMainBusNumOutputChannels();

    int i = 0;
    for (auto s : mRemotePeers) {
        s->sendChannels = isAnythingRoutedToPeer(i)     ? outchannels
                          : s->nominalSendChannels <= 0 ? inchannels
                                                        : s->nominalSendChannels + (mSendMet.get() ? 1 : 0);
        if (s->sendChannelsOverride > 0) {
            s->sendChannels = jmin(outchannels, s->sendChannelsOverride);
        }

        if (s->oursource) {
            setupSourceFormat(s, s->oursource.get());
            // setupSourceUserFormat(s, s->oursource.get());

            s->oursource->setup(sampleRate, blockSize, s->sendChannels); // todo use inchannels maybe?
            float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * blockSize / getSampleRate());
            s->oursource->set_buffersize(sendbufsize);
        }
        const ScopedWriteLock sinkLock(s->sinkLock);
        if (s->oursink) {
            int sinkchan = jmax(outchannels, s->recvChannels);
            s->prepareWorkBuffer(outchannels, blockSize);
            s->oursink->setup(sampleRate, blockSize, sinkchan);
            s->sharedWetSinkBlockSize = blockSize;
            s->sharedWetSink->setup(sampleRate, s->sharedWetSinkBlockSize, 2);
        }

        if (s->latencysource) {
            setupSourceFormat(s, s->latencysource.get(), true);
            s->latencysource->setup(getSampleRate(), blockSize, 1);
            setupSourceFormat(s, s->echosource.get(), true);
            s->echosource->setup(getSampleRate(), blockSize, 1);
            float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * blockSize / getSampleRate());
            s->echosource->set_buffersize(sendbufsize);

            s->netBufAutoBaseline = getMinimumRemotePeerBufferTime();

            s->latencysink->setup(sampleRate, blockSize, 1);
            s->echosink->setup(sampleRate, blockSize, 1);

            // s->latencyProcessor.reset(new MTDM(sampleRate));
            // s->latencyMeasurer.reset(new LatencyMeasurer());
        }

        s->recvMeterSource.resize(s->recvChannels, meterRmsWindow);
        // s->sendMeterSource.resize (s->sendChannels, meterRmsWindow);

        // XXX
        for (auto chgrpi = 0; /*chgrpi < s->numChanGroups && */ chgrpi < MAX_CHANGROUPS; ++chgrpi) {
            s->chanGroups[chgrpi].init(sampleRate);
        };

        // for now the first channel group has them all
        // s->chanGroups[0].init(sampleRate);
        // s->chanGroups[0].numChannels = s->recvChannels;

        ++i;
    }

    updateRemotePeerUserFormat();
}

void SonobusAudioProcessor::releaseResources()
{
    // When playback stops, you can use this as an opportunity to free up any
    // spare memory, etc.
    mTransportSource.releaseResources();
    soundboardChannelProcessor->releaseResources();
    const ScopedReadLock lock(mCoreLock);
    for (auto* peer : mRemotePeers)
        peer->receiveInsert->release();
    selfStreamInsert->release();
    masterInsert->release();
    masterPostInsert->release();
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool SonobusAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
#if JucePlugin_IsMidiEffect
    ignoreUnused(layouts);
    return true;
#else

    auto plugtype = PluginHostType::getPluginLoadedAs();

    if (plugtype == AudioProcessor::wrapperType_VST) {
        // for now only allow mono or stereo usage with VST2
        // It really only exists for compatibility with OBS

        if (layouts.getMainInputChannelSet() != AudioChannelSet::mono() &&
            layouts.getMainInputChannelSet() != AudioChannelSet::stereo() &&
            layouts.getMainInputChannelSet() != AudioChannelSet::disabled()) {
            return false;
        }
        if (layouts.getMainOutputChannelSet() != AudioChannelSet::mono() &&
            layouts.getMainOutputChannelSet() != AudioChannelSet::stereo() &&
            layouts.getMainOutputChannelSet() != AudioChannelSet::disabled()) {
            return false;
        }
    }

    return true;
#endif
}

#endif

void SonobusAudioProcessor::timerCallback()
{
    if (++persistentPollCounter >= 15) {
        persistentPollCounter = 0;
        pollPersistentStateDirty();
    }
    if (!mBuffersResizeNeeded.exchange(false, std::memory_order_acquire))
        return;
    const ScopedReadLock peersLock(mCoreLock);
    const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
    if (getSampleRate() > 0)
        ensureBuffers(mRequestedBufferSamples.load(std::memory_order_relaxed));
}

void SonobusAudioProcessor::ensureBuffersAfterLayoutChange()
{
    if (getSampleRate() <= 0.0)
        return;

    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm != nullptr && mm->isThisTheMessageThread()) {
        // Layout edits happen on the message thread. Grow scratch buffers before the
        // next audio callback so channel count and mono-send gain never depend on the
        // asynchronously resized scratch capacity.
        const ScopedReadLock peersLock(mCoreLock);
        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        ensureBuffers(mRequestedBufferSamples.load(std::memory_order_relaxed));
    } else {
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    }
}

void SonobusAudioProcessor::ensureBuffers(int numSamples)
{
    // SonoRoom: pre-size working buffers so buffer-size probing never allocates on RT thread
    numSamples = jmax(numSamples, 2048, tempBuffer.getNumSamples());
    auto mainBusNumInputChannels = getTotalNumInputChannels(); // getMainBusNumInputChannels();
    auto mainBusNumOutputChannels = getTotalNumOutputChannels();
    auto maxchans = jmax(2, jmax(mainBusNumOutputChannels, mainBusNumInputChannels));

    int totsendchans = 0;
    int selfrecchans = 0;

    for (int cgi = 0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS; ++cgi) {
        totsendchans += mInputChannelGroups[cgi].params.numChannels;
    }
    selfrecchans = totsendchans;
    int sendCapacity = jmax(selfrecchans, mainBusNumInputChannels);

    // plus a possible metronome send
    if (mSendMet.get()) {
        totsendchans += 1;
        sendCapacity += 1;
    }
    int fileplaychans = mPlaybackChannels.load();
    int fileplaymaxchans = jmax(maxchans, fileplaychans);
    if (mSendPlaybackAudio.get()) {
        // plus a possible file sending
        totsendchans += fileplaychans;
        sendCapacity += fileplaymaxchans;
    }

    meterRmsWindow = getSampleRate() * METER_RMS_SEC / currSamplesPerBlock;

    int soundboardplaychans = soundboardChannelProcessor->getFileSourceNumberOfChannels();

    soundboardChannelProcessor->ensureBuffers(numSamples, maxchans, meterRmsWindow);

    if (mSendSoundboardAudio.get()) {
        // plus a possible soundboard sending
        totsendchans += soundboardplaychans;
        sendCapacity += soundboardplaychans;
    }

    bool needpeersendupdate = false;
    if (getActiveSendChannelCount() != totsendchans) {
        mActiveSendChannels = totsendchans;
        needpeersendupdate = true;
    }

    int realsendchans = mSendChannels.get() <= 0 ? totsendchans : mSendChannels.get() + (mSendMet.get() ? 1 : 0);
    const int meterChannels = mSendChannels.get() <= 0 ? sendCapacity : realsendchans;

    mActiveInputChannels = selfrecchans;

    if (sendMeterSource.getNumChannels() < meterChannels) {
        sendMeterSource.resize(meterChannels, meterRmsWindow);
    }
    if (postinputMeterSource.getNumChannels() < selfrecchans)
        postinputMeterSource.resize(selfrecchans, meterRmsWindow);

    if (filePlaybackMeterSource.getNumChannels() < fileplaychans) {
        filePlaybackMeterSource.resize(fileplaychans, meterRmsWindow);
    }

    auto maxworkbufchans = jmax(maxchans, sendCapacity, realsendchans);

    if (tempBuffer.getNumSamples() < numSamples || tempBuffer.getNumChannels() < maxchans) {
        tempBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (mixBuffer.getNumSamples() < numSamples || mixBuffer.getNumChannels() < maxchans) {
        mixBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (workBuffer.getNumSamples() < numSamples || workBuffer.getNumChannels() != maxworkbufchans) {

        // only grow the work buffer channel count
        if (maxworkbufchans > workBuffer.getNumChannels() || workBuffer.getNumSamples() < numSamples) {
            workBuffer.setSize(maxworkbufchans, numSamples, false, false, true);
        }

        needpeersendupdate = true;
    }
    if (inputBuffer.getNumSamples() < numSamples || inputBuffer.getNumChannels() != maxchans) {
        inputBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (monitorBuffer.getNumSamples() < numSamples || monitorBuffer.getNumChannels() != maxchans) {
        monitorBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (sendWorkBuffer.getNumSamples() < numSamples || sendWorkBuffer.getNumChannels() != maxworkbufchans) {
        sendWorkBuffer.setSize(maxworkbufchans, numSamples, false, false, true);
    }
    if (!roomaudio::fits(inputPostBuffer, sendCapacity, numSamples)) {
        const int channels = jmax(sendCapacity, inputPostBuffer.getNumChannels());
        inputPostBuffer.setSize(channels, numSamples, false, false, true);
        inputPreBuffer.setSize(channels, numSamples, false, false, true);
    }
    if (fileBuffer.getNumSamples() < numSamples || fileBuffer.getNumChannels() != fileplaymaxchans) {
        fileBuffer.setSize(fileplaymaxchans, numSamples, false, false, true);
    }
    if (metBuffer.getNumSamples() < numSamples || metBuffer.getNumChannels() != maxchans) {
        metBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (!roomaudio::fits(metMixBuffer, maxchans, numSamples)) {
        metMixBuffer.setSize(maxchans, numSamples, false, false, true);
        metMixBuffer.clear();
    }
    if (!roomaudio::fits(metOutBuffer, maxchans, numSamples)) {
        metOutBuffer.setSize(maxchans, numSamples, false, false, true);
        metOutBuffer.clear();
    }
    // SonoRoom: pre-size the shared reverb work buffer here so the RT callback never
    // has to allocate. Without this, sharedReverbBuffer stays 0x0, every fits() check
    // in processBlock() fails, and the entire shared reverb chain (host send meter,
    // plugin processing, wet send meter, local wet output) is silently skipped.
    if (roomaudio::needsSharedReverbResize(sharedReverbBuffer.getNumChannels(), sharedReverbBuffer.getNumSamples(), 2,
                                           numSamples)) {
        sharedReverbBuffer.setSize(2, numSamples, false, false, true);
    }
    if (!roomaudio::fits(sharedAux2BusBuffer, 2, numSamples)) {
        sharedAux2BusBuffer.setSize(2, numSamples, false, false, true);
        sharedAux2BusBuffer.clear();
    }
    if (mainFxBuffer.getNumSamples() < numSamples || mainFxBuffer.getNumChannels() != maxchans) {
        mainFxBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (inputRevBuffer.getNumSamples() < numSamples || inputRevBuffer.getNumChannels() != maxchans) {
        inputRevBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (silentBuffer.getNumSamples() < numSamples) {
        silentBuffer.setSize(1, numSamples, false, false, true);
        silentBuffer.clear();
    }
    // SonoRoom: pre-size the self stream-output work buffers here so the RT
    // callback never allocates. fits() gates in processBlock() simply skip
    // the chain for oversized blocks instead of allocating.
    if (!roomaudio::fits(selfStreamWorkBuffer, 2, numSamples)) {
        selfStreamWorkBuffer.setSize(2, numSamples, false, false, true);
        selfStreamWorkBuffer.clear();
    }
    if (!roomaudio::fits(masterWorkBuffer, 2, numSamples)) {
        masterWorkBuffer.setSize(2, numSamples, false, false, true);
        masterWorkBuffer.clear();
    }
    if (!roomaudio::fits(streamMixBuffer, 2, numSamples)) {
        beginStreamOutputBlock();
        streamMixBuffer.setSize(2, numSamples, false, false, true);
        streamMixBuffer.clear();
    }
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* remote = mRemotePeers.getUnchecked(i);
        {
            const ScopedWriteLock sinkLock(remote->sinkLock);
            remote->prepareWorkBuffer(getMainBusNumOutputChannels(), numSamples);
        }
        if (needpeersendupdate)
            updateRemotePeerSendChannels(i, remote);
    }
}

//==============================================================================
bool SonobusAudioProcessor::hasEditor() const
{
    return true; // (change this to false if you choose to not supply an editor)
}

AudioProcessorEditor* SonobusAudioProcessor::createEditor()
{
    return new SonobusAudioProcessorEditor(*this);
}

AudioProcessorValueTreeState& SonobusAudioProcessor::getValueTreeState()
{
    return mState;
}

double SonobusAudioProcessor::getMonitoringDelayTimeFromAvgPeerLatency(float scalar)
{
    double deltimems = 0.0f;
    int cnt = 0;

    for (int i = 0; i < mRemotePeers.size(); ++i) {
        LatencyInfo info;
        if (getRemotePeerLatencyInfo(i, info)) {
            if (info.isreal) {
                deltimems += info.outgoingMs;
                ++cnt;
            }
        }
    }

    if (cnt > 0) {
        deltimems = (deltimems / cnt);
    }

    DBG("Set monitoring delay avg: " << deltimems << " * " << scalar << " = " << deltimems*scalar);

    deltimems *= scalar;

    return deltimems;
    //setMonitoringDelayTimeMs(deltimems);
}

//==============================================================================
// This creates new instances of the plugin..
AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SonobusAudioProcessor();
}
