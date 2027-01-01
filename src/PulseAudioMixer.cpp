// Copyright (c) 2012-2025 LG Electronics, Inc.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// SPDX-License-Identifier: Apache-2.0

#include "PulseAudioMixer.h"
#include "pulseMessage.h"

#define SHORT_DTMF_LENGTH  200
#define phone_MaxVolume 70
#define phone_MinVolume 0
#define FILENAME "/dev/snd/pcmC"
#define DISPLAY_ONE 1
#define DISPLAY_TWO 2
#define DEFAULT_SAMPLE_RATE 44100
#define DEFAULT_CHANNELS 1
#define DEFAULT_SAMPLE_FORMAT "PA_SAMPLE_S16LE"
#define DYNAMIC_ROUTING    0

const int cMinTimeout = 50;
const int cMaxTimeout = 5000;

PulseAudioMixer::PulseAudioMixer(MixerInterface* mixerCallBack) :
                                     mObjMixerCallBack(mixerCallBack),
                                     mTimeout(cMinTimeout),
                                     mTimerID(0),
                                     mApiRetryID(0),
                                     mConnectAttempt(0),
                                     mCurrentDtmf(NULL),
                                     mPulseFilterEnabled(true),
                                     mPulseStateFilter(0),
                                     mPulseStateLatency(0),
                                     mInputStreamsCurrentlyOpenedCount(0),
                                     mOutputStreamsCurrentlyOpenedCount(0),
                                     voLTE(false),
                                     BTDeviceType(eBTDevice_NarrowBand),
                                     mPreviousVolume(0),
                                     NRECvalue(1),
                                     BTvolumeSupport(false),
                                     mEffectSpeechEnhancementEnabled(false),
                                     mEffectGainControlEnabled(false),
                                     mEffectBeamformingEnabled(false),
                                     mEffectDynamicRangeCompressorEnabled(false)
{
    // initialize table for the pulse state lookup table
    PM_LOG_DEBUG("PulseAudioMixer constructor");
    for (int i = eVirtualSink_First; i <= eVirtualSink_Last; i++)
    {
        mPulseStateVolume[i] = -1;
        mPulseStateVolumeHeadset[i] = -1;
        mPulseStateRoute[i] = -1;
        mPulseStateActiveStreamCount[i] = 0;
    }
    for (int i = eVirtualSource_First; i <= eVirtualSource_Last; i++)
    {
        mPulseStateSourceRoute[i] = -1;
        mPulseStateActiveSourceCount[i] = 0;
    }
    createPulseSocketCommunication();
    mPulseLink.registerCallback(mixerCallBack);
}

PulseAudioMixer::~PulseAudioMixer()
{
    PM_LOG_DEBUG("PulseAudioMixer destructor");
    // Both timers hold this object.
    if (mTimerID)
        g_source_remove(mTimerID);
    if (mApiRetryID)
        g_source_remove(mApiRetryID);
}

paudiodMsgHdr PulseAudioMixer::addAudioMsgHeader(uint32_t msgType, uint32_t msgID)
{
    struct paudiodMsgHdr audioMsgHdr;
    audioMsgHdr.msgType = msgType;
    audioMsgHdr.msgTmp = 0x01;
    audioMsgHdr.msgVer = 1;
    audioMsgHdr.msgLen = sizeof(paudiodMsgHdr);
    audioMsgHdr.msgID = msgID;
    return audioMsgHdr;
}

template<typename T>
bool PulseAudioMixer::sendDataToPulse (uint32_t msgType, uint32_t msgID, T subObj)
{
    paudiodMsgHdr audioMsgHdr = addAudioMsgHeader(msgType, msgID);

    if (!mSocket.connected())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "pulse connection is not available");
        return false;
    }
    /* The module reads SIZE_MESG_TO_PULSE bytes per message: see
     * packPulseMessage(). */
    const std::vector<char> data = packPulseMessage(audioMsgHdr, subObj);

    const int sockfd = mSocket.fd();
    ssize_t bytes = send(sockfd, data.data(), data.size(), MSG_DONTWAIT);

    if (bytes != static_cast<ssize_t>(data.size()))
    {
        if (bytes >= 0)
            PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "sendDataToPulse: only %zd bytes sent to Pulse out of %zu (%s).", \
                                   bytes, data.size(), strerror(errno));
        else
            PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "sendHeaderToPA: send to Pulse failed: %s", strerror(errno));
    }
    return true;
}

bool
PulseAudioMixer::setMute(const char* deviceName, const int& mutestatus, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "setMute:deviceName:%s, mutestatus:%d", deviceName, mutestatus);

    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(esink_set_master_mute_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SINK_MUTE;
    volumeSet.id = 0;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = mutestatus;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    strncpy(volumeSet.device, deviceName, DEVICE_NAME_LENGTH);
    volumeSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, esink_set_master_mute_reply, volumeSet);

    return status;
}

bool PulseAudioMixer::setPhysicalSourceMute(const char* source, const int& mutestatus, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(esource_set_master_mute_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SOURCE_MUTE;
    volumeSet.id = 0;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = mutestatus;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    strncpy(volumeSet.device, source, DEVICE_NAME_LENGTH);
    volumeSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, esource_set_master_mute_reply, volumeSet);

    return status;
}

bool
PulseAudioMixer::setVirtualSourceMute(int sink, int mutestatus, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(evirtual_source_set_mute_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SOURCEOUTPUT_MUTE;
    volumeSet.id = sink;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = mutestatus;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    volumeSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, evirtual_source_set_mute_reply, volumeSet);

    return status;
}

bool
PulseAudioMixer::muteSink(const int& sink, const int& mutestatus, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(evirtual_sink_input_set_mute_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SINKINPUT_MUTE;
    volumeSet.id = sink;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = mutestatus;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    volumeSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, evirtual_sink_input_set_mute_reply, volumeSet);

    return status;
}

bool
PulseAudioMixer::setVolume(const char* deviceName, const int& volume, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "setVolume:deviceName:%s, volume:%d", deviceName, volume);

    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(esink_set_master_volume_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SINK_VOLUME;
    volumeSet.id = 0;
    volumeSet.volume = volume;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = 0;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    strncpy(volumeSet.device, deviceName, DEVICE_NAME_LENGTH);
    volumeSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, esink_set_master_volume_reply, volumeSet);

    return status;
}

bool PulseAudioMixer::sendHeaderToPA(char *data, paudiodMsgHdr audioMsgHdr)
{
    const int sockfd = mSocket.fd();
    ssize_t bytes = send(sockfd, data, SIZE_MESG_TO_PULSE, MSG_DONTWAIT);

    if (bytes != SIZE_MESG_TO_PULSE)
    {
        if (bytes >= 0)
            PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "sendHeaderToPA: only %zd bytes sent to Pulse out of %d (%s).", \
                                   bytes, SIZE_MESG_TO_PULSE, strerror(errno));
        else
            PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "sendHeaderToPA: send to Pulse failed: %s", strerror(errno));
    }
    return true;
}

bool
PulseAudioMixer::setMicVolume(const char* deviceName, const int& volume, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb)
{
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "setMicVolume:deviceName:%s, volume:%d", deviceName, volume);

    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(esource_set_master_volume_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SOURCE_MIC_VOLUME;
    volumeSet.id = 0;
    volumeSet.volume = volume;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = 0;
    volumeSet.param1 = 0;
    volumeSet.param2 = 0;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    strncpy(volumeSet.device, deviceName, DEVICE_NAME_LENGTH);
    volumeSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, esource_set_master_volume_reply, volumeSet);

    return status;
}

bool PulseAudioMixer::programTrackVolume(EVirtualAudioSink sink, int sinkIndex, int volume, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb, bool ramp)
{
    PM_LOG_DEBUG(\
        "programTrackVolume: sink:%d, sinkIndex:%d volume:%d, ramp%d", (int)sink, sinkIndex, volume, ramp);

    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(evirtual_sink_input_index_set_volume_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SINKINPUT_INDEX;
    volumeSet.id = sink;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = 0;
    volumeSet.param1 = volume;
    volumeSet.param2 = ramp;
    volumeSet.param3 = 0;
    volumeSet.index = sinkIndex;
    volumeSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, evirtual_sink_input_index_set_volume_reply, volumeSet);

    return status;
}

bool PulseAudioMixer::programVolume (EVirtualSource source, int volume, LSHandle *lshandle, LSMessage *message, void *ctx, PulseCallBackFunc cb, bool ramp)
{
    pulseCallBackInfo pci;
    pci.lshandle = lshandle;
    pci.message=message;
    pci.ctx=ctx;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(evirtual_source_input_set_volume_reply, pci));

    struct paVolumeSet volumeSet{};
    volumeSet.Type = PAUDIOD_VOLUME_SOURCEOUTPUT_VOLUME;
    volumeSet.id = source;
    volumeSet.volume = 0;
    volumeSet.table = 0;
    volumeSet.ramp = 0;
    volumeSet.mute = 0;
    volumeSet.param1 = volume;
    volumeSet.param2 = ramp;
    volumeSet.param3 = 0;
    volumeSet.index = 0;
    volumeSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    int status = sendDataToPulse<paVolumeSet>(PAUDIOD_MSGTYPE_VOLUME, evirtual_source_input_set_volume_reply, volumeSet);

    return status;
}

bool PulseAudioMixer::setSoundOutputOnRange(EVirtualAudioSink startSink,\
    EVirtualAudioSink endSink, const char* deviceName)
{
    struct paRoutingSet routingSet{};
    routingSet.Type = PAUDIOD_ROUTING_SINKINPUT_RANGE;
    routingSet.startID = startSink;
    routingSet.endID = endSink;
    routingSet.id = 0;
    strncpy(routingSet.device, deviceName, DEVICE_NAME_LENGTH);
    routingSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    bool status = sendDataToPulse<paRoutingSet>(PAUDIOD_MSGTYPE_ROUTING, eset_sink_outputdevice_on_range_reply, routingSet);

    return status;
}

bool PulseAudioMixer::setSoundInputOnRange(EVirtualSource startSource,\
            EVirtualSource endSource, const char* deviceName)
{
    struct paRoutingSet routingSet{};
    routingSet.Type = PAUDIOD_ROUTING_SOURCEOUTPUT_RANGE;
    routingSet.startID = startSource;
    routingSet.endID = endSource;
    routingSet.id = 0;
    strncpy(routingSet.device, deviceName, DEVICE_NAME_LENGTH);
    routingSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    bool status = sendDataToPulse<paRoutingSet>(PAUDIOD_MSGTYPE_ROUTING, eset_source_inputdevice_on_range_reply, routingSet);

    return status;
}

bool PulseAudioMixer::setDefaultSinkRouting(EVirtualAudioSink startSink, EVirtualAudioSink endSink)
{
    struct paRoutingSet routingSet{};
    routingSet.Type = PAUDIOD_ROUTING_SINKINPUT_DEFAULT;
    routingSet.startID = startSink;
    routingSet.endID = endSink;
    routingSet.id = 0;
    routingSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    bool status = sendDataToPulse<paRoutingSet>(PAUDIOD_MSGTYPE_ROUTING, eset_default_sink_routing_reply, routingSet);

    return status;
}

bool PulseAudioMixer::setDefaultSourceRouting(EVirtualSource startSource, EVirtualSource endSource)
{
    struct paRoutingSet routingSet{};
    routingSet.Type = PAUDIOD_ROUTING_SOURCEOUTPUT_DEFAULT;
    routingSet.startID = startSource;
    routingSet.endID = endSource;
    routingSet.id = 0;
    routingSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    bool status = sendDataToPulse<paRoutingSet>(PAUDIOD_MSGTYPE_ROUTING, eset_default_source_routing_reply, routingSet);

    return status;
}

bool PulseAudioMixer::setAudioEffect(std::string effectName, bool enabled) {
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "setAudioEffect: effectName: %s, enabled:%d", effectName.c_str(), enabled);
    struct paEffectSet effectSet{};
    int status = false;

    if (effectName.compare("speech enhancement") == 0)
    {
        mEffectSpeechEnhancementEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_SPEECH_ENHANCEMENT_LOAD;
    }
    else if (effectName.compare("gain control") == 0)
    {
        mEffectGainControlEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_GAIN_CONTROL_LOAD;
    }
    else if (effectName.compare("beamforming") == 0)
    {
        mEffectBeamformingEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_BEAMFORMING_LOAD;
    }
    else if (effectName.compare("dynamic compressor") == 0)
    {
        mEffectDynamicRangeCompressorEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_DYNAMIC_COMPRESSOR_LOAD;
    }
    else if (effectName.compare("equalizer") == 0)
    {
        mEffectEqualizerEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_EQUALIZER_LOAD;
    }
    else if (effectName.compare("bass boost") == 0)
    {
        mEffectBassBoostEnabled = enabled;
        effectSet.Type = PAUDIOD_EFFECT_BASS_BOOST_LOAD;
    }
    else
    {
        return false;
    }

    effectSet.id = 0; //Not used
    effectSet.param[0] = enabled;
    effectSet.param[1] = 0;
    effectSet.param[2] = 0;
    status = sendDataToPulse<paEffectSet>(PAUDIOD_MSGTYPE_EFFECT, eparse_effect_message_reply, effectSet);

    return status;
}

//  socket to module-palm-policy
bool PulseAudioMixer::setAudioEqualizerParam(int preset, int band, int level) {
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "setAudioEqualizerParam: preset[%d] band[%d] level[%d]", preset, band, level);
    struct paEffectSet effectSet{};
    int status = false;

    effectSet.Type = PAUDIOD_EFFECT_EQUALIZER_SETPARAM;
    effectSet.id = 0;
    effectSet.param[0] = preset;
    effectSet.param[1] = band;
    effectSet.param[2] = level;
    status = sendDataToPulse<paEffectSet>(PAUDIOD_MSGTYPE_EFFECT, eparse_effect_message_reply, effectSet);

    return status;
}

bool PulseAudioMixer::checkAudioEffectStatus(std::string effectName) {
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "checkAudioEffectStatus: effectId: %s", effectName.c_str());

    //  return value
    if (effectName.compare("speech enhancement") == 0)
        return mEffectSpeechEnhancementEnabled;
    else if (effectName.compare("gain control") == 0)
        return mEffectGainControlEnabled;
    else if (effectName.compare("beamforming") == 0)
        return mEffectBeamformingEnabled;
    else if (effectName.compare("dynamic compressor") == 0)
        return mEffectDynamicRangeCompressorEnabled;
    else if (effectName.compare("equalizer") == 0)
        return mEffectEqualizerEnabled;
    else if (effectName.compare("bass boost") == 0)
        return mEffectBassBoostEnabled;
    else
        return false;
}

bool PulseAudioMixer::programLoadBluetooth (const char *address, const char *profile, const int displayID)
{
    bool ret  = false;

    if (!mPulseLink.checkConnection())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "Pulseaudio is not running");
        return ret;
    }
    if (!mSocket.connected())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "There is no socket connection to pulseaudio");
        return ret;
    }

    PM_LOG_DEBUG("programLoadBluetooth sending message");

    struct paModuleSet moduleSet{};
    moduleSet.Type = PAUDIOD_MODULE_BLUETOOTH_LOAD;
    moduleSet.id = 0;
    moduleSet.a2dpSource = 0;
    moduleSet.info=0;
    moduleSet.port=0;
    moduleSet.ip[27] = {'\0'};
    moduleSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};
    strncpy(moduleSet.address, address, BLUETOOTH_MAC_ADDRESS_SIZE);
    moduleSet.address[BLUETOOTH_MAC_ADDRESS_SIZE-1] = '\0';
    strncpy(moduleSet.profile, profile, BLUETOOTH_PROFILE_SIZE);
    moduleSet.profile[BLUETOOTH_PROFILE_SIZE-1]='\0';

    int status = sendDataToPulse<paModuleSet>(PAUDIOD_MSGTYPE_MODULE, eload_Bluetooth_module_reply, moduleSet);

    return status;
}

bool PulseAudioMixer::programUnloadBluetooth (const char *profile, const int displayID)
{
    int status = false;
    if (!mPulseLink.checkConnection())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "Pulseaudio is not running");
        return status;
    }
    if (!mSocket.connected())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "There is no socket connection to pulseaudio");
        return status;
    }

    PM_LOG_DEBUG("%s: sending message", __FUNCTION__);

    struct paModuleSet moduleSet{};
    moduleSet.Type = PAUDIOD_MODULE_BLUETOOTH_UNLOAD;
    moduleSet.id = 0;
    moduleSet.a2dpSource = 0;
    moduleSet.info=0;
    moduleSet.port=0;
    moduleSet.ip[27] = {'\0'};
    moduleSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};
    moduleSet.address[BLUETOOTH_MAC_ADDRESS_SIZE-1] = {'\0'};
    moduleSet.profile[BLUETOOTH_PROFILE_SIZE-1] = {'\0'};

    status = sendDataToPulse<paModuleSet>(PAUDIOD_MSGTYPE_MODULE, eunload_BlueTooth_module_reply, moduleSet);

    return status;
}

bool PulseAudioMixer::programA2dpSource (const bool & a2dpSource)
{
    bool ret = false;

    if (!mPulseLink.checkConnection())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "Pulseaudio is not running");
        return ret;
    }
    if (!mSocket.connected())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "There is no socket connection to pulseaudio");
        return ret;
    }

    struct paModuleSet moduleSet{};
    moduleSet.Type = PAUDIOD_MODULE_BLUETOOTH_A2DPSOURCE;
    moduleSet.id = 0;
    moduleSet.a2dpSource = a2dpSource;
    moduleSet.info=0;
    moduleSet.port=0;
    moduleSet.ip[27] = {'\0'};
    moduleSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};
    moduleSet.address[BLUETOOTH_MAC_ADDRESS_SIZE-1] = {'\0'};
    moduleSet.profile[BLUETOOTH_PROFILE_SIZE-1] = {'\0'};

    int status = sendDataToPulse<paModuleSet>(PAUDIOD_MSGTYPE_MODULE, ea2dpSource_reply, moduleSet);

    return status;
}

bool PulseAudioMixer::externalSoundcardPathCheck (std::string filename, int status) {
    struct stat buff = {0};

    if (1 == status) {
        if (!(0 == stat (filename.c_str(), &buff)))
            return false;
    }
    else {
        if (0 == stat (filename.c_str(), &buff))
            return false;
    }
    return true;
}

bool PulseAudioMixer::loadInternalSoundCard(char cmd, int cardNumber, int deviceNumber, int status, bool isOutput, const char* deviceName, PulseCallBackFunc cb)
{
    bool returnValue  = false;
    std::string card_no;
    std::string device_no;
    std::string filename;
    card_no = std::to_string(cardNumber);

    if (card_no.empty())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "Failed to convert card number to string");
        return returnValue;
    }

    device_no = std::to_string(deviceNumber);
    if (device_no.empty())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "Failed to convert device number to string");
        return returnValue;
    }
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,"check for pulseaudio connection");
    if (!mSocket.connected()) {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "There is no socket connection to pulseaudio");
        return returnValue;
    }

    if (isOutput)
        filename = FILENAME+card_no+"D"+device_no+"p";
    else
        filename = FILENAME+card_no+"D"+device_no+"c";
    returnValue = externalSoundcardPathCheck(filename, status);
    if (false == returnValue){
        PM_LOG_INFO (MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "externalSoundcardPathCheck file %s",filename.c_str());
        return returnValue;
    }

    PM_LOG_INFO (MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "loadInternalSoundCard: card %d device %d, %s, status %d", cardNumber, deviceNumber,
        deviceName ? deviceName : "", status);


    pulseCallBackInfo pci;
    pci.lshandle = nullptr;
    pci.message = nullptr;
    pci.ctx = nullptr;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(eload_lineout_alsa_sink_reply, pci));

    struct paDeviceSet deviceSet{};
    deviceSet.Type = PAUDIOD_DEVICE_LOAD_LINEOUT_ALSA_SINK;
    deviceSet.cardNo = cardNumber;
    deviceSet.deviceNo = deviceNumber;
    deviceSet.isLoad = 0;
    deviceSet.isMmap = 0;
    deviceSet.isTsched = 0;
    deviceSet.bufSize = 0;
    deviceSet.status = status;
    deviceSet.isOutput = isOutput;
    deviceSet.maxDeviceCnt = 0;
    strncpy(deviceSet.device, deviceName, DEVICE_NAME_LENGTH);
    deviceSet.device[DEVICE_NAME_LENGTH-1] = '\0';

    returnValue = sendDataToPulse<paDeviceSet>(PAUDIOD_MSGTYPE_DEVICE, eload_lineout_alsa_sink_reply, deviceSet);

    return returnValue;
}

bool PulseAudioMixer::sendUsbMultipleDeviceInfo(int isOutput, int maxDeviceCount, const std::string &deviceBaseName)
{
    bool returnValue  = false;

    if (!mSocket.connected()) {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "There is no socket connection to pulseaudio");
        return returnValue;
    }

    PM_LOG_INFO (MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "sendUsbMultipleDeviceInfo: %s, %d devices, output %d", deviceBaseName.c_str(),
        maxDeviceCount, isOutput);

    struct paDeviceSet deviceSet{};
    deviceSet.Type = PAUDIOD_DEVICE_LOAD_USB_MULTIPLE_DEVICE;
    deviceSet.cardNo = 0;
    deviceSet.deviceNo = 0;
    deviceSet.isLoad = 0;
    deviceSet.isMmap = 0;
    deviceSet.isTsched = 0;
    deviceSet.bufSize = 0;
    deviceSet.status = 0;
    deviceSet.isOutput = isOutput;
    deviceSet.maxDeviceCnt = maxDeviceCount;
    strncpy(deviceSet.device, deviceBaseName.c_str(), DEVICE_NAME_LENGTH);
    deviceSet.device[DEVICE_NAME_LENGTH-1]='\0';

    int status = sendDataToPulse<paDeviceSet>(PAUDIOD_MSGTYPE_DEVICE, einit_multiple_usb_device_info_reply, deviceSet);

    return status;
}

bool PulseAudioMixer::sendInternalDeviceInfo(int isOutput, int maxDeviceCount)
{
    bool returnValue  = false;

    if (!mSocket.connected()) {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "There is no socket connection to pulseaudio");
        return returnValue;
    }

    PM_LOG_INFO (MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "sendInternalDeviceInfo: %d devices, output %d", maxDeviceCount, isOutput);

    struct paDeviceSet deviceSet{};
    deviceSet.Type = PAUDIOD_DEVICE_LOAD_INTERNAL_CARD;
    deviceSet.cardNo = 0;
    deviceSet.deviceNo = 0;
    deviceSet.isLoad = 0;
    deviceSet.isMmap = 0;
    deviceSet.isTsched = 0;
    deviceSet.bufSize = 0;
    deviceSet.status = 0;
    deviceSet.isOutput = isOutput;
    deviceSet.maxDeviceCnt = maxDeviceCount;
    deviceSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    int status = sendDataToPulse<paDeviceSet>(PAUDIOD_MSGTYPE_DEVICE, einitialise_internal_card_reply, deviceSet);

    return status;
}

bool PulseAudioMixer::loadUSBSinkSource(char cmd,int cardno, int deviceno, int status, PulseCallBackFunc cb)
{
    PM_LOG_DEBUG("PulseAudioMixer::loadUSBSinkSource");
    bool ret  = false;
    std::string card_no = std::to_string(cardno);
    std::string device_no = std::to_string(deviceno);
    std::string filename;
    struct paDeviceSet deviceSet{};

    if (!mSocket.connected()) {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "There is no socket connection to pulseaudio");
        return ret;
    }

    switch (cmd) {
        case 'j':
                {
                filename = FILENAME+card_no+"D"+device_no+"c";
                deviceSet.Type = PAUDIOD_DEVICE_LOAD_CAPTURE_SOURCE;
                break;
                }
        case 'z':
                {
                filename = FILENAME+card_no+"D"+device_no+"p";
                deviceSet.Type = PAUDIOD_DEVICE_LOAD_PLAYBACK_SINK;
                break;
                }
        default:
                return false;
    }

    ret = externalSoundcardPathCheck(filename, status);
    if (false == ret)
        return ret;

    PM_LOG_DEBUG("loadUSBSinkSource sending message");

    if (mObjMixerCallBack)
        mObjMixerCallBack->callBackMasterVolumeStatus();
    else
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                     "programLoadBluetooth: mObjMixerCallBack is null");

    pulseCallBackInfo pci;
    pci.lshandle = nullptr;
    pci.message = nullptr;
    pci.ctx = nullptr;
    pci.cb=cb;
    mPulseCallBackInfo.insert(std::make_pair(edetect_usb_device_reply, pci));

    deviceSet.cardNo = cardno;
    deviceSet.deviceNo = deviceno;
    deviceSet.isLoad = 0;
    deviceSet.isMmap = 0;
    deviceSet.isTsched = 0;
    deviceSet.bufSize = 0;
    deviceSet.status = status;
    deviceSet.isOutput = 0;
    deviceSet.maxDeviceCnt = 0;
    deviceSet.device[DEVICE_NAME_LENGTH-1] = {'\0'};

    ret = sendDataToPulse<paDeviceSet>(PAUDIOD_MSGTYPE_DEVICE, edetect_usb_device_reply, deviceSet);

    return ret;
}

static gboolean
_pulseStatus(GIOChannel *ch, GIOCondition condition, gpointer user_data)
{
    PulseAudioMixer *pulseMixerObj = (PulseAudioMixer*)user_data;
    if (pulseMixerObj)
        return pulseMixerObj->_pulseStatus(ch, condition, user_data);
    PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "_pulseStatus: pulseMixerObj is null");
    return TRUE;
}

bool
PulseAudioMixer::_connectSocket()
{
    // One connection at a time: the module drops the older one when a second
    // comes, see PulseSocket.
    if (mSocket.connected())
        return true;

    int length = strlen(PALMAUDIO_SOCK_NAME) + 1;

    if (length > _MAX_NAME_LEN)
    {
        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: socket name '%s' is too long (%i > %i)",__FUNCTION__,\
                                  PALMAUDIO_SOCK_NAME, length, _MAX_NAME_LEN);
        return false;
    }

    mConnectAttempt++;

    // Not there while PulseAudio is starting: _timer() tries again, so this
    // is not worth an error in the log every time.
    const int sockfd = PulseSocket::open(PALMAUDIO_SOCK_NAME);
    if (sockfd == -1)
    {
        PM_LOG_DEBUG("%s: no connection to Pulse on attempt #%i: %s", __FUNCTION__,
                     mConnectAttempt, strerror(errno));
        return false;
    }

    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: successfully connected to Pulse on attempt #%i",\
                                                              __FUNCTION__,
                                                               mConnectAttempt);
    mConnectAttempt = 0;

    // initialize table for the pulse state lookup table
    for (EVirtualAudioSink sink = eVirtualSink_First;
         sink <= eVirtualSink_Last;
         sink = EVirtualAudioSink(sink + 1))
    {
        mPulseStateVolume[sink] = -1;
        mPulseStateVolumeHeadset[sink] = -1;
        mPulseStateRoute[sink] = -1;
        while (mPulseStateActiveStreamCount[sink] > 0)
            outputStreamClosed(sink, 0,  "");
        mPulseStateActiveStreamCount[sink] = 0;    // shouldn't be necessary
    }

    EVirtualSource source;
    for (source = eVirtualSource_First;
           source <= eVirtualSource_Last;
           source = EVirtualSource(source + 1))
    {
        mPulseStateSourceRoute[source] = -1;
        mPulseStateActiveSourceCount[source] = 0;
    }
    mActiveStreams.clear();
    mActiveSources.clear();
    mPulseStateFilter = 0;
    mPulseStateLatency = 65536;

    // Reuse the counting logic above rather than just reset the counters,
    // to preserve closing behavior without re-implementing it
    while (mInputStreamsCurrentlyOpenedCount > 0)
        inputStreamClosed(source);
    mInputStreamsCurrentlyOpenedCount = 0;    // shouldn't be necessary
    mOutputStreamsCurrentlyOpenedCount = 0;    // shouldn't be necessary

    // To do? since we are connected setup a watch for data on the file descriptor.
    mSocket.watch(sockfd, ::_pulseStatus, this);

    // Let audiod know that we now have a connection, so that the mixer can be programmed
    if (mObjMixerCallBack)
        mObjMixerCallBack->callBackMixerStatus(true, utils::ePulseMixer);
    else
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "_connectSocket: mObjMixerCallBack is null");

    // We've just established our direct socket link to Pulse.
    // It's a good time to see if we can connect using the Pulse APIs.
    // If not, this socket is still good: returning false here would make
    // _timer() open another one over it. Whoever needs the API link calls
    // checkConnection() first, which tries again, but not more often than
    // ConnectRetry lets it; _apiRetry() keeps trying in the meantime, so
    // that the link is there before the next sound needs it.
    if (!mPulseLink.checkConnection())
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "_connectSocket: no connection through the Pulse API yet");
        _scheduleApiRetry();
    }

    return true;
}

static gboolean
_apiRetry (gpointer data)
{
    PulseAudioMixer *pulseMixerObj = (PulseAudioMixer*)data;
    if (pulseMixerObj)
        pulseMixerObj->_apiRetry();
    return G_SOURCE_REMOVE;
}

void PulseAudioMixer::_scheduleApiRetry()
{
    // One timer at a time. At least a millisecond, so that a retry that is
    // due but was not made cannot come back without a pause.
    if (mApiRetryID)
        return;
    const unsigned wait = mPulseLink.retryWaitMs();
    mApiRetryID = g_timeout_add (wait ? wait : 1, ::_apiRetry, this);
}

void PulseAudioMixer::_apiRetry()
{
    mApiRetryID = 0;

    // Without the socket PulseAudio is gone: _connectSocket() looks at the
    // API link again once it is back.
    if (!mSocket.connected())
        return;

    if (mPulseLink.checkConnection())
        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "_apiRetry: connected through the Pulse API");
    else
        _scheduleApiRetry();
}

static gboolean
_timer (gpointer data)
{
    PulseAudioMixer *pulseMixerObj = (PulseAudioMixer*)data;
    if (pulseMixerObj)
        pulseMixerObj->_timer();
    else
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "_timer: pulseMixerObj is null");
    return FALSE;
}

// One timer at a time, known by its id so that the destructor can take it
// away: it holds this object.
void PulseAudioMixer::_scheduleTimer(guint delayMs)
{
    if (mTimerID)
        g_source_remove(mTimerID);
    mTimerID = g_timeout_add (delayMs, ::_timer, this);
}

void PulseAudioMixer::_timer()
{
    // Whether this is the timer or a call in between: no timer is left.
    if (mTimerID)
    {
        g_source_remove(mTimerID);
        mTimerID = 0;
    }

    if (!_connectSocket())
    {
        _scheduleTimer(mTimeout);
        mTimeout *= 2;
        if (mTimeout > cMaxTimeout)
            mTimeout = cMinTimeout;
    }
}

void PulseAudioMixer::openCloseSource(EVirtualSource source, bool openNotClose)
{
    if(!IsValidVirtualSource(source))
        return;

    int& sourceCount = mPulseStateActiveSourceCount[source];

    if (openNotClose)
        ++sourceCount;
    else
        --sourceCount;

    if (sourceCount < 0)
    {
        PM_LOG_WARNING(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "openCloseSource: adjusting the stream %i-%s count to 0", \
            (int)source, virtualSourceName(source));
        sourceCount = 0;
    }

    VirtualSourceSet oldstreamflags = mActiveSources;

    if (0 == sourceCount)
        mActiveSources.remove(source);
    else
        mActiveSources.add(source);
    if (oldstreamflags != mActiveSources)
    {
        utils::ESINK_STATUS eSourceStatus = openNotClose ? utils::eSinkOpened :
                                           utils::eSinkClosed;
        if (mObjMixerCallBack)
        {
            std::string sourceId = "source";
            std::string sinkId = "sink";
            mObjMixerCallBack->callBackSourceStatus(sourceId, sinkId, source, eSourceStatus, utils::ePulseMixer);
        }
        else
             PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                 "mObjMixerCallBack is null");
    }
}

void
PulseAudioMixer::openCloseSink (EVirtualAudioSink sink, bool openNotClose, int sinkIndex, std::string trackId)
{
    if (!VERIFY(IsValidVirtualSink(sink)))
        return;

    int & streamCount = mPulseStateActiveStreamCount[sink];

    if (openNotClose)
        ++streamCount;
    else
        --streamCount;

    if (streamCount < 0)
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "openCloseSink: adjusting the stream %i-%s count to 0", \
                                                  (int)sink, virtualSinkName(sink));
        streamCount = 0;
    }

    if (0 == streamCount)
        mActiveStreams.remove(sink);
    else
        mActiveStreams.add(sink);

    //check for oldstreamflags != mActiveStreams removed,
    //to get event for allsink open/close events
    utils::ESINK_STATUS eSinkStatus = openNotClose ? utils::eSinkOpened :
                                        utils::eSinkClosed;
    if (mObjMixerCallBack)
    {
        std::string sourceId = "source";
        std::string sinkId = "sink";
        mObjMixerCallBack->callBackSinkStatus(sourceId, sinkId, sink, eSinkStatus, utils::ePulseMixer, sinkIndex, trackId);
    }
    else
        PM_LOG_ERROR(MSGID_AUDIO_MIXER, INIT_KVCOUNT,\
                "mObjMixerCallBack is null");

}

void PulseAudioMixer::deviceConnectionStatus (const std::string &deviceName, const std::string &deviceNameDetail, const std::string &deviceIcon, const bool &connectionStatus, const bool &isOutput)
{
    PM_LOG_DEBUG("deviceName:%s %s status:%d", deviceName.c_str(),deviceNameDetail.c_str(), (int)connectionStatus);
    if (mObjMixerCallBack)
    {
        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "notifiying status to audio mixer");
        if (connectionStatus)   //TODO
            mObjMixerCallBack->callBackDeviceConnectionStatus(deviceName, deviceNameDetail, deviceIcon, utils::eDeviceConnected, utils::ePulseMixer, isOutput);
        else
            mObjMixerCallBack->callBackDeviceConnectionStatus(deviceName, deviceNameDetail, deviceIcon, utils::eDeviceDisconnected, utils::ePulseMixer,isOutput);
    }
    else
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "mObjMixerCallBack is null");
}

#define LOG_LEVEL_SINK(sink) \
  ((sink == eDTMF || sink == efeedback || sink == eeffects) ? \
   G_LOG_LEVEL_INFO : G_LOG_LEVEL_MESSAGE)

// A stream opened or closed on a sink, said once. Key clicks and keypad tones
// (both on feedback) and effects open and close a stream for every key or tap,
// so theirs are at debug.
static void logSinkStream(const char *what, EVirtualAudioSink sink, int volume,
                          int volumeHeadset, int route, int streams)
{
    if (static_cast<int>(sink) == efeedback || static_cast<int>(sink) == eeffects)
        PM_LOG_DEBUG("_pulseStatus sink %i-%s %s. Volume: %d, Headset: %d, Route: %d, Streams: %d.",
            (int)sink, virtualSinkName(sink), what, volume, volumeHeadset, route, streams);
    else
        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,
            "_pulseStatus sink %i-%s %s. Volume: %d, Headset: %d, Route: %d, Streams: %d.",
            (int)sink, virtualSinkName(sink), what, volume, volumeHeadset, route, streams);
}

gboolean
PulseAudioMixer::_pulseStatus(GIOChannel *ch,
                              GIOCondition condition,
                              gpointer user_data)
{
    if (condition & G_IO_IN)
    {
        char buffer[SIZE_MESG_TO_AUDIOD];

        int sockfd = g_io_channel_unix_get_fd (ch);
        ssize_t bytes = recv(sockfd, buffer, SIZE_MESG_TO_AUDIOD, 0);

        int HdrLen = sizeof(struct paudiodMsgHdr);
        if (bytes == 0 || (bytes < 0 && errno != EAGAIN && errno != EINTR))
        {
            // Pulse closed the socket. The hang-up comes with readable data
            // when it does, and returning here left the watch on: it fired
            // again at once, for as long as Pulse was gone, and audiod never
            // connected to it again.
            _pulseGone(ch);
            return FALSE;
        }
        if (bytes < (ssize_t)HdrLen)
        {
            PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                "_pulseStatus: read %zd bytes from Pulse, expected at least %d", bytes, HdrLen);
            return TRUE;
        }
        struct paudiodMsgHdr *msgHdr = (struct paudiodMsgHdr*) buffer;
        PM_LOG_DEBUG("len = %d message type=%x, message ID=%x",msgHdr->msgLen,msgHdr->msgType, msgHdr->msgID);

        switch(msgHdr->msgType)
        {
            case PAUDIOD_REPLY_MSGTYPE_POLICY:
            {
                PM_LOG_DEBUG(\
                    "PulseAudioMixer::_pulseStatus: received command PAUDIOD_REPLY_MSGTYPE_POLICY");
                struct paReplyToPolicySet *sndHdr  = (paReplyToPolicySet*)(buffer+HdrLen);
                PM_LOG_DEBUG(\
                    "recieved subcommand %d",sndHdr->Type);
                switch(sndHdr->Type)
                {
                    case PAUDIOD_REPLY_POLICY_SINK_CATEGORY:           //case 'O'
                    {

                        int sinkNumber = sndHdr->stream;
                        int info = sndHdr->count;
                        EVirtualAudioSink sink = EVirtualAudioSink(sinkNumber);
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,"PAUDIOD_REPLY_MSGTYPE_SINK_CATEGORY:%d,%d",(int)sink,info);
                        if (IsValidVirtualSink(sink) && VERIFY(info >= 0))
                        {
                            PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: pulse says %i sink%s of type %i-%s %s already opened", \
                                    __FUNCTION__, info, \
                                    ((info > 1) ? "s" : ""), \
                                    (int)sink, virtualSinkName(sink), \
                                    ((info > 1) ? "are" : "is"));
                            while (mPulseStateActiveStreamCount[sink] < info)
                                outputStreamOpened (sink , -1 , "");
                            while (mPulseStateActiveStreamCount[sink] > info)
                                outputStreamClosed (sink , -1, "");
                        }
                    }
                    break;
                    case PAUDIOD_REPLY_POLICY_SOURCE_CATEGORY:         //case 'I'
                    {
                        int sourceNumber = sndHdr->stream;
                        int info = sndHdr->count;
                        EVirtualSource source = EVirtualSource(sourceNumber);
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,"PAUDIOD_REPLY_POLICY_SOURCE_CATEGORY:%d,%d",source,info);
                        if (VERIFY(IsValidVirtualSource(source)) && VERIFY(info >= 0))
                        {
                            PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: pulse says %i input source%s already opened",\
                                     __FUNCTION__, info, \
                                     ((info > 1) ? "s are" : " is"));
                            while (mInputStreamsCurrentlyOpenedCount < info)
                                inputStreamOpened (source);
                            while (mInputStreamsCurrentlyOpenedCount > info)
                                inputStreamClosed (source);
                        }
                    }
                    break;
                    case PAUDIOD_REPLY_MSGTYPE_SINK_OPEN:         //case 'o'
                    {
                        int sinkNumber = sndHdr->id;
                        int sinkIndex = sndHdr->index;
                        char appname[APP_NAME_LENGTH];
                        strncpy(appname, sndHdr->appName, APP_NAME_LENGTH);
                        appname[APP_NAME_LENGTH-1]='\0';
                        EVirtualAudioSink sink = EVirtualAudioSink(sinkNumber);
                        PM_LOG_DEBUG("PAUDIOD_REPLY_MSGTYPE_STREAM_OPEN:%d,%d,%s",(int)sink,sinkIndex,appname);
                        if (VERIFY(IsValidVirtualSink(sink)))
                        {
                            outputStreamOpened (sink , sinkIndex, appname);
                            logSinkStream("opened", sink, mPulseStateVolume[sink],
                                          mPulseStateVolumeHeadset[sink], mPulseStateRoute[sink],
                                          mPulseStateActiveStreamCount[sink]);
                        }
                    }
                    break;
                    case PAUDIOD_REPLY_MSGTYPE_SOURCE_OPEN:         //case 'd'
                    {
                        int sourceNumber = sndHdr->id;
                        EVirtualSource source = EVirtualSource(sourceNumber);
                        PM_LOG_DEBUG("PAUDIOD_REPLY_MSGTYPE_STREAM_OPEN:%d",source);

                        PM_LOG_DEBUG("InputStream opened recieved");
                        inputStreamOpened (source);
                    }
                    break;
                    case PAUDIOD_REPLY_MSGTYPE_SINK_CLOSE:          //case 'c'
                    {
                        int sinkNumber = sndHdr->id;
                        int sinkIndex = sndHdr->index;
                        char appname[APP_NAME_LENGTH];
                        strncpy(appname, sndHdr->appName, APP_NAME_LENGTH);
                        appname[APP_NAME_LENGTH-1]='\0';
                        EVirtualAudioSink sink = EVirtualAudioSink(sinkNumber);
                        PM_LOG_DEBUG("PAUDIOD_REPLY_MSGTYPE_SINK_CLOSE:%d,%d,%s",(int)sink,sinkIndex,appname);
                        if (VERIFY(IsValidVirtualSink(sink)))
                        {
                            outputStreamClosed (sink,sinkIndex,appname);

                            logSinkStream("closed stream", sink, mPulseStateVolume[sink],
                                          mPulseStateVolumeHeadset[sink], mPulseStateRoute[sink],
                                          mPulseStateActiveStreamCount[sink]);
                        }
                    }
                    break;
                    case PAUDIOD_REPLY_MSGTYPE_SOURCE_CLOSE:            //case 'k'
                    {
                        int sourceNum = sndHdr->id;
                        EVirtualSource source = EVirtualSource(sourceNum);
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,"PAUDIOD_REPLY_MSGTYPE_SOURCE_CLOSE:%d",source);
                        inputStreamClosed (source);
                    }
                    break;
                    default:
                    {
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,"Unknown command");
                    }
                    break;
                }
            }
            break;
            case PAUDIOD_REPLY_MSGTYPE_ROUTING:
            {
                PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                    "PulseAudioMixer::_pulseStatus: received command PAUDIOD_REPLY_MSGTYPE_ROUTING");
                struct paReplyToRoutingSet *sndHdr  = (paReplyToRoutingSet*)(buffer+HdrLen);
                PM_LOG_DEBUG(\
                    "recieved subcommand %d",sndHdr->Type);
                switch (sndHdr->Type)
                {
                    case PAUDIOD_REPLY_MSGTYPE_DEVICE_CONNECTION:       //case '3'
                    {
                        char deviceName[DEVICE_NAME_LENGTH];
                        char deviceIcon[DEVICE_NAME_LENGTH];
                        char deviceNameDetail[DEVICE_NAME_DETAILS_LENGTH];

                        /* the source fields need not be nul terminated: copy
                         * them whole and terminate the copies ourselves */
                        memcpy(deviceName, sndHdr->device, DEVICE_NAME_LENGTH);
                        memcpy(deviceNameDetail, sndHdr->deviceNameDetail, DEVICE_NAME_DETAILS_LENGTH);
                        memcpy(deviceIcon, sndHdr->deviceIcon, DEVICE_NAME_LENGTH);
                        deviceName[DEVICE_NAME_LENGTH-1]='\0';
                        deviceNameDetail[DEVICE_NAME_DETAILS_LENGTH-1]='\0';
                        deviceIcon[DEVICE_NAME_LENGTH-1]='\0';

                        char isOutput = sndHdr->isOutput;
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                            "PAUDIOD_REPLY_MSGTYPE_DEVICE_CONNECTION : %s:%s",deviceName,deviceNameDetail);
                        deviceConnectionStatus(deviceName, deviceNameDetail, deviceIcon, true, (isOutput==0)?false:true);
                    }
                    break;
                    case PAUDIOD_REPLY_MSGTYPE_DEVICE_REMOVED:
                    {
                        char deviceName[DEVICE_NAME_LENGTH];
                        strncpy(deviceName, sndHdr->device, DEVICE_NAME_LENGTH);
                        deviceName[DEVICE_NAME_LENGTH-1]='\0';
                        char deviceNameDetail[DEVICE_NAME_DETAILS_LENGTH];
                        strncpy(deviceNameDetail, sndHdr->deviceNameDetail, DEVICE_NAME_DETAILS_LENGTH);
                        deviceNameDetail[DEVICE_NAME_DETAILS_LENGTH-1]='\0';
                        char isOutput = sndHdr->isOutput;
                        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                            "PAUDIOD_REPLY_MSGTYPE_DEVICE_REMOVED : %s:%s, %d",deviceName,deviceNameDetail, isOutput);
                        deviceConnectionStatus(deviceName, deviceNameDetail, "", false, (isOutput==0)?false:true);
                    }
                    break;
                    default:
                        break;
                }
            }
            break;
            case PAUDIOD_REPLY_MSGTYPE_CALLBACK:
            {

                paReplyToAudiod *replyHdr = (paReplyToAudiod*)(buffer+HdrLen);
                PM_LOG_DEBUG(\
                    "callback from pulseaudio id :%d", replyHdr->id);
                auto it = mPulseCallBackInfo.find(replyHdr->id);
                if (it != mPulseCallBackInfo.end())
                {
                    pulseCallBackInfo cbk = it->second;
                    PulseCallBackFunc fun = cbk.cb;
                    if (fun)
                        fun(cbk.lshandle, cbk.message, cbk.ctx, true);
                    else
                        PM_LOG_DEBUG("CallBack function is null");
                    mPulseCallBackInfo.erase(replyHdr->id);
                }
                else
                {
                    PM_LOG_DEBUG("CallBack map cannot find the entry");
                }

            }
            break;
            default:
            {
                PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
                    "invalid command given");
            }
        }
    }

    if (condition & G_IO_ERR)
    {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: error condition on the socket to pulse", __FUNCTION__);
    }

    if (condition & G_IO_HUP)
    {
        _pulseGone(ch);
        return FALSE;
    }
    return TRUE;
}

// Whoever calls this returns FALSE from the watch on ch: for the connection
// that watch is gone already, for any other channel that is what drops it.
void PulseAudioMixer::_pulseGone(GIOChannel *ch)
{
    if (!mSocket.gone(ch))
    {
        // Not the connection, so nothing audiod told PulseAudio went with
        // it: taking the connection down for it would leave its socket open
        // and its watch on, and start another connection over it.
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
            "%s: a socket that is not the connection was hung up on, closed it", __FUNCTION__);
        return;
    }

    PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: pulse server gone away", __FUNCTION__);

    mTimeout = cMinTimeout;

    /* Everything audiod told PulseAudio went with it: where the virtual
     * sinks route, the cards and the Bluetooth module it loaded, the
     * volumes and mutes. Say so, so that the modules forget what they sent
     * and send it again once the next connection is up, as at startup.
     * Without this they went on believing it was all still there, sent
     * nothing to the new daemon, and every new stream stayed on the virtual
     * sink it was opened on - a null sink: silence. */
    if (mObjMixerCallBack)
        mObjMixerCallBack->callBackMixerStatus(false, utils::ePulseMixer);

    _scheduleTimer(0);
}

void PulseAudioMixer::outputStreamOpened (EVirtualAudioSink sink, int sinkIndex, std::string trackId)
{
    if (IsValidVirtualSink(sink))
        openCloseSink (sink, true, sinkIndex, trackId);
    if (mOutputStreamsCurrentlyOpenedCount == 0)
    {
        //Will be removed or updated once DAP design is updated
        //gAudioDevice.setActiveOutput (true);
    }
    mOutputStreamsCurrentlyOpenedCount++;
}

void PulseAudioMixer::outputStreamClosed (EVirtualAudioSink sink, int sinkIndex, std::string trackId)
{
    mOutputStreamsCurrentlyOpenedCount--;
    if (mOutputStreamsCurrentlyOpenedCount <= 0)
    {
        //Will be removed or updated once DAP design is updated
        //gAudioDevice.setActiveOutput (false);
    }

    if (mOutputStreamsCurrentlyOpenedCount < 0)
    {
        PM_LOG_DEBUG("%s: stream opened count was less than 0", __FUNCTION__);
        mOutputStreamsCurrentlyOpenedCount = 0;
    }
    if (IsValidVirtualSink(sink))
        openCloseSink (sink, false, sinkIndex,  trackId);
}

void PulseAudioMixer::inputStreamOpened (EVirtualSource source)
{
    mInputStreamsCurrentlyOpenedCount++;
    openCloseSource(source, true);
}

void PulseAudioMixer::inputStreamClosed (EVirtualSource source)
{
    mInputStreamsCurrentlyOpenedCount--;
    if (mInputStreamsCurrentlyOpenedCount < 0)
        mInputStreamsCurrentlyOpenedCount = 0;
    openCloseSource(source, false);
}

static int IdToDtmf(const char* snd) {
    if ('0'<=snd[0] && snd[0]<='9') {
        return (snd[0]-(int)'0');
    } else if (snd[0]=='*') {
        return Dtmf_Asterisk;
    } else if (snd[0]=='#') {
        return Dtmf_Pound;
    } else {
        PM_LOG_ERROR(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "unknown dtmf tone");
        return-1;
    }
}

bool PulseAudioMixer::playSystemSound(const char *snd, EVirtualAudioSink sink)
{
    PMTRACE_FUNCTION;
    if (strncmp(snd, "dtmf_", 5) == 0) {
        // support dtmf_x
        // see http://developer.palm.com/index.php?option=
        //com_content&view=article&id=1618&Itemid=20#SystemSounds-playFeedback
        playOneshotDtmf(snd+5, sink);
        return true;
    }
    return mPulseLink.play(snd, sink);
}

std::string PulseAudioMixer::playSound(const char *snd, EVirtualAudioSink sink, const char *format, int rate, int channels,
                                       unsigned leadInMs)
{
    return mPulseLink.play(snd, sink, format, rate, channels, leadInMs);
}

bool PulseAudioMixer::controlPlayback(std::string playbackId, std::string requestType)
{
    return mPulseLink.controlPlayback(playbackId, requestType);
}

std::string PulseAudioMixer::getPlaybackStatus(std::string playbackId)
{
    return mPulseLink.getPlaybackStatus(playbackId);
}

void PulseAudioMixer::preloadSystemSound(const char * snd)
{
    std::string path = SYSTEMSOUNDS_PATH;
    if (nullptr == snd)
        return;
    path += snd;
    path += "-ondemand.pcm";

    mPulseLink.preload(snd, DEFAULT_SAMPLE_FORMAT, DEFAULT_SAMPLE_RATE, DEFAULT_CHANNELS, path.c_str());
}

void PulseAudioMixer::playOneshotDtmf(const char *snd, EVirtualAudioSink sink)
{
    PMTRACE_FUNCTION;
    playOneshotDtmf(snd, virtualSinkName(sink, false));
}

void PulseAudioMixer::playOneshotDtmf(const char *snd, const char* sink)
{
    PM_LOG_DEBUG("PulseAudioMixer::playOneshotDtmf");
    int tone;
    if ((tone=IdToDtmf(snd))<0) return;
    /* Fixed-duration tone that fades out and stops on its own, so a single
     * playOneshotDtmf() call is one dialpad beep -- no paired stop needed, and
     * a missed release can never leave a tone stuck on. Re-triggering the same
     * tone is allowed (pressing a key twice beeps twice). */
    stopDtmf();
    mCurrentDtmf = new PulseDtmfGenerator((Dtmf)tone, 200 /* ms */);
    mPulseLink.play(mCurrentDtmf, sink);
}

void PulseAudioMixer::playDtmf(const char *snd, EVirtualAudioSink sink)
{
    //Will be updated once DAP design is updated
    playDtmf(snd, virtualSinkName(sink, false));
}

void PulseAudioMixer::playDtmf(const char *snd, const char* sink)
{
    PM_LOG_DEBUG("PulseAudioMixer::playDtmf");
    int tone;
    if ((tone=IdToDtmf(snd))<0) return;
    if (mCurrentDtmf && tone==mCurrentDtmf->getTone()) return;
    stopDtmf();
    mCurrentDtmf = new PulseDtmfGenerator((Dtmf)tone, 0);
    //Will be updated once DAP design is updated
    mPulseLink.play(mCurrentDtmf, sink);
}

void PulseAudioMixer::stopDtmf() {
    if (mCurrentDtmf) {
        PM_LOG_DEBUG("PulseAudioMixer::stopDtmf");
        mCurrentDtmf->stopping();
        mCurrentDtmf->unref();
        mCurrentDtmf = NULL;
    }
}

bool PulseAudioMixer::closeClient(int sinkIndex)
{
    PM_LOG_DEBUG("PulseAudioMixer::closeClient");
    bool ret = false;

    struct paParamSet paramSet{};
    paramSet.Type = PAUDIOD_SETPARAM_CLOSE_PLAYBACK;
    paramSet.ID = sinkIndex;
    paramSet.param1 = 0;
    paramSet.param2 = 0;
    paramSet.param3 = 0;

    ret = sendDataToPulse<paParamSet>(PAUDIOD_MSGTYPE_SETPARAM, eclose_playback_by_sink_input_reply, paramSet);

    return ret;
}

void PulseAudioMixer::createPulseSocketCommunication()
{
    PM_LOG_DEBUG("PulseAudioMixer::createPulseSocketCommunication");
    _scheduleTimer(0);
}

#if defined(AUDIOD_TEST_API)
static LSMethod pulseMethods[] = {
    { },
};
#endif

void PulseAudioMixer::init(GMainLoop * loop, LSHandle * handle)
{
#if defined(AUDIOD_TEST_API)
    bool result;
    CLSError lserror;

    result = ServiceRegisterCategory ("/state/pulse", pulseMethods, NULL, loop);
    if (!result)
    {
        lserror.Print(__FUNCTION__, __LINE__);
        PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT, "%s: Registering Service for '%s' category failed", __FUNCTION__, "/state/pulse");
    }
#endif
}
