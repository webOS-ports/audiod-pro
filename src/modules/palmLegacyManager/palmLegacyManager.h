/* @@@LICENSE
*
* Copyright (c) 2026 LuneOS / webOS Ports
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
*
* LICENSE@@@ */

#ifndef _PALM_LEGACY_MANAGER_H_
#define _PALM_LEGACY_MANAGER_H_

#include <array>
#include <memory>
#include <list>
#include <set>
#include <string>
#include <vector>

#include <pulse/pulseaudio.h>
#include <pulse/glib-mainloop.h>

#include "audioMixer.h"
#include "moduleFactory.h"
#include "moduleManager.h"
#include "callState.h"
#include "ringState.h"
#include "usbRing.h"
#include "btRing.h"
#include "voipRoute.h"
#include "storedSetting.h"
#include "settingsRequest.h"
#include "paReconnect.h"
#include "videoSpeaker.h"
#include "btCall.h"
#include "hfpAgent.h"
#include "modemCallWatcher.h"
#include "callVolume.h"
#include "callGain.h"
#include "alsaControl.h"
#include "voiceVolumeStream.h"
#include "suspendVoter.h"
#include "paStreamQuery.h"
#include "ucmRoute.h"

/*
 * palmLegacyManager -- serves the Palm-era com.palm.audio API on top of audiod.
 *
 * LuneOS' UI layer is Enyo 1.0: com.palm.app.phone drives calls through TIL and
 * talks audio over com.palm.audio/phone, /ringtone, /dtmf and /telephony, the
 * enyo framework plays UI feedback through com.palm.audio/systemsounds, and
 * luna-next's device menu drives com.palm.audio/{ringtone,system}/setVolume.
 * None of that surface exists in this generation of audiod -- the scenario
 * modules that used to provide it were dropped when audiod-pro was restructured
 * around audioPolicyManager. Rather than resurrect the whole scenario engine,
 * this module reimplements the calls LuneOS actually makes and maps them onto
 * the current audiod internals.
 *
 * It also serves org.webosports.service.audio, so luna-sysmgr's DisplayManager
 * and the Settings app keep working unchanged when audio-service is retired.
 *
 * Where the numbers actually live
 * -------------------------------
 * Nothing here caches a volume of its own. That was the original sin of this
 * module: a single mVolume integer shared by every category, never pushed to
 * the mixer, which made /ringtone/setVolume and /system/setVolume the same
 * inaudible knob and forced callers to double-write the modern API to keep the
 * two views in step. Instead:
 *
 *   - per-category volume and mute (/media, /ringtone, /system, /alert, /phone,
 *     /vvm) are held by AudioPolicyManager, addressed by stream type, through
 *     its setStreamVolume()/setStreamMute() entry points;
 *   - the root category's volume is an alias of
 *     com.webos.service.audio/master, proxied over LS2 and mirrored back by a
 *     standing master/getVolume subscription.
 *
 * So a legacy caller and a modern caller are always looking at the same number.
 *
 * audiod's own handle (com.webos.service.audio) is registered once in main.cpp
 * and reached through GetPalmService(); LS2 gives a handle exactly one name, so
 * the two legacy names need their own handles, registered here.
 */

class PalmLegacyManager : public ModuleInterface, private HfpAgent::Listener,
                          private SuspendVoter::Host
{
    public:
        /* Where audio should come out for a routable category. Named after the
         * Palm scenarios the phone app selects (phone_front_speaker & co). */
        enum EPhoneRoute
        {
            ePhoneRoute_Earpiece = 0,
            ePhoneRoute_Speaker,
            ePhoneRoute_Headset,
            ePhoneRoute_HeadsetMic,
            ePhoneRoute_BluetoothSCO,
            ePhoneRoute_A2DP,
            ePhoneRoute_Wireless
        };

        /* What is in the 3.5mm jack, as droid-card reports it through port
         * availability -- see paJackSinkCb() for how the four are told apart.
         * Unknown covers both "not looked yet" and "this device has no jack
         * detection", and in either case the jack is never routed to on its
         * own: that is the failure 499cc71 fixed, an earpiece call sent out an
         * empty jack because every port claimed to be available. */
        enum EJackState
        {
            eJack_Unknown = 0,
            eJack_Unplugged,
            eJack_Headphones,   /* no microphone on the plug */
            eJack_Headset       /* headphones with a microphone */
        };

        /* One Palm category and what it maps onto in this generation.
         *
         * streamType is the audiod stream that carries the category's audio, or
         * nullptr where this generation has no equivalent sink. scenarioPrefix
         * is the leading token of the category's scenario names, or nullptr for
         * categories the Palm API never made routable. */
        struct LegacyCategory
        {
            const char *category;
            const char *streamType;
            const char *scenarioPrefix;
            EPhoneRoute route;
        };

    private:
        PalmLegacyManager(const PalmLegacyManager&) = delete;
        PalmLegacyManager& operator=(const PalmLegacyManager&) = delete;
        PalmLegacyManager(ModuleConfig* const pConfObj);

        AudioMixer *mObjAudioMixer;
        ModuleManager *mObjModuleManager;

        /* One LS2 handle per legacy bus name. Both carry the same categories,
         * so callers may use either name interchangeably. */
        LSHandle *mPalmHandle;      /* com.palm.audio */
        LSHandle *mPortsHandle;     /* org.webosports.service.audio */

        /* Call state. mCallMode is what the reported calls need; mAppliedCallMode
         * and mAppliedRoute are what was last pushed to the hardware. Keeping
         * them separate is what makes the disconnect path safe to re-apply, and
         * what makes a mid-call speakerphone toggle actually take effect --
         * see updateCallMode(). */
        ECallMode mCallMode;
        ECallMode mAppliedCallMode;
        EPhoneRoute mAppliedRoute;
        bool mAppliedRing;      //!< speakerWanted() as last applied
        int mAppliedSlot;       //!< callSlot() as last applied
        /* Who has reported which calls; mCallMode follows from it. */
        CallState mCallState;
        /* Whether a ringtone, an alarm or an alert is playing, and music:
         * with headphones in, they ring on the loudspeaker as well. */
        RingState mRingState;
        /* Whether a video call has put itself on the loudspeaker. */
        VideoSpeaker mVideoSpeaker;

        bool mPhoneMuted;
        bool mMicMuted;
        bool mHac;              /* hearing aid compatibility */

        /* Scenarios a caller (or HAC) has taken out of service, by full Palm
         * scenario name. listScenarios hides them and setCurrentScenario
         * refuses them, which is what disableScenario meant. */
        std::set<std::string> mDisabledScenarios;
        bool mVolumeLocked;
        bool mRingerOn;

        /* Master volume mirror -- see the class comment. Populated by a
         * standing subscription so the legacy view never drifts from the
         * modern one, including when something else moves the volume. */
        std::string mActiveSoundOutput;
        int mMasterVolume;
        bool mMasterMuted;
        //! a reply to the master/getVolume subscription has arrived
        bool mMasterStatusSeen;

        /* Headphones and Bluetooth audio. The jack is followed through
         * PulseAudio port availability; Bluetooth through audioRouter's active
         * output, which names the bluez sink while A2DP carries the audio.
         * mJackSeenUnplugged only matters on a card that has just one of the
         * two wired ports: there "available" means something only once the
         * port has been seen unavailable, i.e. once detection proved to work. */
        EJackState mJackState;
        bool mJackSeenUnplugged;
        std::string mBtAudioSink;
        std::string mBtAudioName;
        /* The USB headset's sink (usb_speaker0, ...) while it carries the
         * audio, "" otherwise; followed through the active output as well. */
        std::string mUsbAudioSink;
        /* While a USB headset carries the audio, the ringtones and alerts go
         * to a sink combining it with the loudspeaker: see usbRing.h. */
        UsbRing mUsbRing;
        /* While a Bluetooth headset carries the audio, the ringtones stay on
         * the loudspeaker: see btRing.h. */
        BtRing mBtRing;
        /* Taking the combined sink down: what plays on it is moved to
         * fallback, then its module is unloaded. A chain of callbacks on
         * mPaContext; dropPaContext() frees what a dead context left. */
        struct UsbRingDrop
        {
            PalmLegacyManager *self;
            uint32_t module;
            uint32_t sink;
            std::string fallback;
        };
        std::list<UsbRingDrop> mUsbRingDrops;

        /* Call audio on a hands-free headset: oFono is the gateway, mHfpAgent
         * its audio agent holding the SCO link, mBtCall what is connected and
         * whether the call belongs on the headset. */
        BtCall mBtCall;
        HfpAgent *mHfpAgent;
        /* Which SIM a cellular call is on, from oFono: a dual-SIM phone's
         * card has a call profile per SIM (voice session), see callModems.h. */
        ModemCallWatcher *mModemCalls;
        /* Whether a headset connecting during a call takes it: Bluetooth
         * Settings' "Headset takes calls", kept in settingsservice as
         * sound/bluetoothHeadsetTakesCall, the way the master volume keeps
         * sound/soundOutputList (OSEMasterVolumeManager). */
        StoredSetting<bool> mHeadsetTakesCall;
        /* Whether the alerts and notifications stay on the loudspeaker
         * with a Bluetooth headset, as the ringtones do: Bluetooth
         * Settings' "Alerts on phone speaker", sound/bluetoothAlertsOnSpeaker,
         * off by default (see btRing.h). */
        StoredSetting<bool> mAlertsOnSpeaker;
        /* com.palm.audio/ringtone's volume and mute, the volume of the
         * pringtones stream, which the Phone app rings in: kept as
         * sound/ringtoneVolume and sound/ringtoneMuted, so a restart does
         * not ring at the policy's 100 again. */
        StoredSetting<int> mRingtoneVolume;
        StoredSetting<bool> mRingtoneMuted;
        void applyRingtoneVolume();
        /* The slider sends a volume for every step it moves: what it ends
         * on is stored, RINGTONE_STORE_DELAY_MS after the last one. */
        void storeRingtoneVolume(bool volume, bool muted);
        void writeRingtoneVolume();
        static gboolean storeRingtoneVolumeCb(gpointer data);
        guint mStoreRingtoneTimer = 0;
        bool mStoreRingtoneVolume = false;
        bool mStoreRingtoneMuted = false;
        /* The in-call volume, one for each route a call is heard on
         * (callVolume.h), kept as sound/callVolumeEarpiece and the others;
         * the volume keys move it during a call, through /phone. */
        CallVolume mCallVolume;
        /* The carrier call's handle on the HAL voice volume, while one is
         * up, on mVoiceSink: the droid card's primary sink. */
        VoiceVolumeStream mVoiceStream;
        std::string mVoiceSink;
        static CallVolume::Route callVolumeRouteOf(EPhoneRoute route);
        CallVolume::Route callVolumeRoute() const;
        void applyCallVolume();
        void callVolumeChanged(CallVolume::Route route);
        void storeCallVolume(CallVolume::Route route);
        void writeCallVolume();
        static gboolean storeCallVolumeCb(gpointer data);
        guint mStoreCallVolumeTimer = 0;
        std::array<bool, CallVolume::kRoutes> mStoreCallVolume{};
        void readStoredSettings();
        void storeSettings(const SettingsRequest::Change &change);
        void applySettings();
        pbnjson::JValue settingsReply() const;
        static bool _storedSettingsCb(LSHandle *sh, LSMessage *reply, void *ctx);

        /* Media this module paused for a call, to be resumed when it ends.
         * mMediaGeneration invalidates the replies of a pause still in flight
         * when the call it was for has already ended. */
        bool mResumeMediaAfterCall;
        unsigned int mMediaGeneration;
        /* The resume after a call on a Bluetooth headset's link, put off
         * until the link is down (CallState::resumeAfterCall). */
        guint mResumeMediaTimer;
        static gboolean resumeMediaCb(gpointer userdata);
        void cancelResumeMedia();

        static LegacyCategory sCategories[];

        static bool mIsObjRegistered;
        static bool RegisterObject()
        {
            return (ModuleFactory::getInstance()->Register("load_palm_legacy_manager",
                                                           &PalmLegacyManager::CreateObject));
        }

        /* Call routing is done directly against PulseAudio rather than through
         * module-palm-policy: the policy module routes streams between virtual
         * sinks, but putting a phone call through the modem needs the ALSA card
         * moved onto its voicecall profile, which only libpulse can do.
         * PulseAudioLink keeps its context private, so this module opens its
         * own -- the same thing audio-service does today. */
        pa_glib_mainloop *mPaMainloop;
        pa_context *mPaContext;
        bool mPaReady;
        /* A failed or terminated context stays dead, so a PulseAudio restart
         * is followed by opening a new one once mPaReconnectTimer fires. */
        PaReconnect mPaReconnect;
        guint mPaReconnectTimer;

        /* Answering sleepd's suspendRequest and prepareSuspend: see
         * suspendVoter.h. */
        SuspendVoter mSuspendVoter;
        PaStreamQuery mVoteQuery;

        /* A mainline phone's call routing through its card's UCM profile
         * (see ucmRoute.h); null where no card has one with a "Voice Call"
         * verb, which is every Halium phone. */
        std::unique_ptr<UcmRouter> mUcm;

        //! A Halium phone whose layer names the earpiece's gain control:
        //! the call volume on the earpiece is written to it (CallGain).
        std::optional<CallGain> mCallGain;
        std::unique_ptr<AlsaControl> mCallGainControl;
        void *mSleepdWatch;
        LSMessageToken mSleepdIdentify;
        struct VoteTimer
        {
            PalmLegacyManager *self;
            SuspendVoter::Timer timer;
            guint source;
        };
        std::array<VoteTimer, static_cast<size_t>(SuspendVoter::Timer::Count)> mVoteTimers;
        void startSuspendVote();
        void stopSuspendVote();
        void cancelIdentify();
        static bool _sleepdStatusCb(LSHandle *sh, const char *service, bool connected, void *ctx);
        static bool _sleepdIdentifyCb(LSHandle *sh, LSMessage *reply, void *ctx);
        static bool _sleepdSignalCb(LSHandle *sh, LSMessage *message, void *ctx);
        static gboolean voteTimerCb(gpointer data);
        static void paHoldCb(pa_context *c, int success, void *userdata);
        /* SuspendVoter::Host; not marked override, as with HfpAgent::Listener. */
        void identify();
        void call(const char *method, const std::string &payload);
        bool queryStreams();
        void cancelQuery();
        void holdAudio(bool hold);
        bool inCall() const;
        uint64_t nowMs() const;
        void startTimer(SuspendVoter::Timer timer, unsigned ms);
        void stopTimer(SuspendVoter::Timer timer);
        void log(bool warning, const std::string &message);

        /* One in-flight routing request. Heap-allocated because the PulseAudio
         * card/sink/source walk is a chain of async callbacks. mPendingCards
         * keeps the request alive across a profile switch that overlaps the
         * still-running card enumeration -- without it both the profile
         * callback and the enumeration's end-of-list would start their own sink
         * walk on the same request and both would free it. */
        struct RoutingRequest
        {
            PalmLegacyManager *self;
            ECallMode mode;
            EPhoneRoute route;
            bool ring;      //!< RingState::speakerWanted(): the jack gets the loudspeaker too
            int slot;       //!< callSlot(): the SIM the carrier call is on, -1 unknown
            int refs;
        };

        static RoutingRequest *routingRef(RoutingRequest *req);
        static void routingUnref(RoutingRequest *req);

        bool registerLegacyService(const char *serviceName, LSHandle **handle);
        bool registerLegacyCategories(LSHandle *handle);

        bool connectToPulse();
        bool openPaContext();
        void dropPaContext();
        void schedulePaReconnect();
        static gboolean paReconnectCb(gpointer userdata);

        static void paContextStateCb(pa_context *c, void *userdata);
        static void paCardInfoCb(pa_context *c, const pa_card_info *info, int eol, void *userdata);
        static void paCardProfileSetCb(pa_context *c, int success, void *userdata);
        static void paSinkInfoCb(pa_context *c, const pa_sink_info *info, int eol, void *userdata);
        static void paSinkPortSetCb(pa_context *c, int success, void *userdata);
        static void paSourceInfoCb(pa_context *c, const pa_source_info *info, int eol, void *userdata);
        static void paSourcePortSetCb(pa_context *c, int success, void *userdata);

        /* Jack and Bluetooth tracking. */
        static void paSubscribeCb(pa_context *c, pa_subscription_event_type_t t,
                                  uint32_t idx, void *userdata);
        static void paJackSinkCb(pa_context *c, const pa_sink_info *info, int eol, void *userdata);
        static void paRingInputCb(pa_context *c, const pa_sink_input_info *info, int eol, void *userdata);
        static void paBtSinkCb(pa_context *c, const pa_sink_info *info, int eol, void *userdata);
        void setJackState(EJackState state);
        /* Tells audioRouter whether headphones are in (pcm_headphone). */
        void tellRouterJack();
        void setActiveOutput(const std::string &sinkName);
        void followUsbOutput(const std::string &sinkName);
        /* The combined loudspeaker-and-USB sink and the router's override
         * for it, or the Bluetooth headset's, in line with the output, the
         * call mode and the ringer switch. */
        void syncUsbRing();
        void dropUsbRingSink(uint32_t module);
        void finishUsbRingDrop(UsbRingDrop *drop);
        static void paUsbRingLoadedCb(pa_context *c, uint32_t idx, void *userdata);
        static void paUsbRingStaleCb(pa_context *c, const pa_sink_info *info, int eol, void *userdata);
        static void paUsbRingDropSinkCb(pa_context *c, const pa_sink_info *info, int eol, void *userdata);
        static void paUsbRingDropInputCb(pa_context *c, const pa_sink_input_info *info, int eol,
                                         void *userdata);
        /* The sink under pcm_output (its device.master_device), "" until
         * PulseAudio has named it: a VoIP call plays there, at the call
         * volume alone (see voipRoute.h). */
        std::string mSpeakerMaster;
        /* The router's call redirect in line with the call mode and
         * mSpeakerMaster. */
        void syncCallRoute();
        bool jackPlugged() const
        {
            return mJackState == eJack_Headphones || mJackState == eJack_Headset;
        }

        /* The route actually applied: the one the phone app chose, with a
         * plugged-in jack taking over from the earpiece, and outside a call
         * the jack or else the loudspeaker. */
        EPhoneRoute effectiveRoute() const;

        /* Hands-free headset: what the call situation is in BtCall's terms,
         * and opening or closing the SCO link to match it. */
        BtCall::Situation btSituation() const;
        void syncBtCall();
        /* HfpAgent::Listener. Not marked override: the ModuleInterface
         * overrides in this class are not either (-Winconsistent-missing-override). */
        void hfpCardAdded(const std::string &card, const std::string &remote);
        void hfpCardRemoved(const std::string &card);
        void hfpScoConnected(const std::string &card, unsigned codec);
        void hfpScoConnectFailed(const std::string &card, const std::string &error);
        void hfpScoClosed(const std::string &card);
        void hfpServiceGone();
        /* The headset is gone or gave the audio back: a call the user had put
         * on it goes back to the default route. */
        static void dropBluetoothChoice();

        /* Pause whatever is playing through com.webos.service.mediacontroller,
         * and, for a call, play it again once the call is over. */
        void pauseMedia(bool resumeAfterCall);
        void resumeMedia(bool onHeadsetLink);
        void sendMediaKey(const char *keyEvent);
        static bool _mediaSessionsCb(LSHandle *sh, LSMessage *reply, void *ctx);
        static bool _mediaPlayStatusCb(LSHandle *sh, LSMessage *reply, void *ctx);

        /* Push mCallMode/route to the hardware. Idempotent: returns early only
         * when neither the mode nor the route has changed since the last
         * successful application. */
        void updateCallMode();
        //! The SIM slot of the cellular call, -1 when not known.
        int callSlot() const;
        bool applyCallRouting(ECallMode mode, EPhoneRoute route);
        void applyUcmRouting(ECallMode mode, EPhoneRoute route);
        //! A carrier call's volume on the UCM output's own control.
        bool applyUcmCallVolume(UcmRoute::Output output, int volume);
        void openCallGain();
        //! Whether the earpiece's gain control carries this call's volume;
        //! written to it if so.
        bool applyCallGain(CallVolume::Route route, int volume);
        void callGainChanged(long value);

        /* A video call goes on the loudspeaker unless a headset is there,
         * and back to the earpiece when the video stops: see VideoSpeaker.
         * Moves the /phone route; updateCallMode() applies it. */
        void followVideo();

        /* Reduce the per-line states CallStatusUpdate reports to one call mode
         * and push it to the hardware. */
        void applyCallStatus();

        /* Category helpers. The Palm API is category-addressed and LS2 gives us
         * the category the message arrived on, so one handler can serve
         * /media, /ringtone, /system, /alert, /phone and /vvm alike. */
        static LegacyCategory *categoryFor(LSMessage *message);
        static LegacyCategory *categoryByName(const char *name);
        std::vector<std::string> scenariosFor(const LegacyCategory *cat) const;
        static std::string scenarioName(const LegacyCategory *cat, EPhoneRoute route);
        static bool routeFromScenario(const LegacyCategory *cat, const std::string &scenario,
                                      EPhoneRoute *route);

        /* Hearing-aid compatibility. On Palm hardware this was never a codec
         * register: AudioDevice::hacSet stored a byte and nothing read it. The
         * whole observable behaviour is routing policy -- take the back speaker
         * out of service and force the call to the earpiece, which is the
         * transducer a hearing aid couples to. Verified against the decompiled
         * webOS 3.0.5 State::hacSet and audiod-pro Gen 2's state.cpp:604. */
        void applyHac();

        int categoryVolume(const LegacyCategory *cat) const;
        bool categoryMuted(const LegacyCategory *cat) const;

        /* Root category is an alias of com.webos.service.audio/master. */
        bool masterVolumeCall(const char *method, pbnjson::JValue payload);
        void subscribeMasterVolume();
        static bool _masterVolumeStatusCb(LSHandle *sh, LSMessage *reply, void *ctx);

        pbnjson::JValue rootStatus() const;
        pbnjson::JValue categoryStatus(const LegacyCategory *cat, const char *action,
                                       bool volumeChanged = false) const;

        void notifyStatusSubscribers();
        void notifyCategory(const LegacyCategory *cat, const char *action);
        void postCategoryStatus(const std::string &key, pbnjson::JValue reply);

        LSHandle *legacyHandle() const;

        static void replyJson(LSHandle *sh, LSMessage *message, pbnjson::JValue reply);
        static void replySuccess(LSHandle *sh, LSMessage *message);

    public:
        ~PalmLegacyManager();

        static PalmLegacyManager* getPalmLegacyManagerInstance();
        static PalmLegacyManager* mPalmLegacyManager;

        /* The A2DP sink carrying the audio, "" when no Bluetooth headset
         * does. The master volume follows it there. */
        const std::string &bluetoothAudioSink() const { return mBtAudioSink; }

        static ModuleInterface* CreateObject(ModuleConfig* const pConfObj)
        {
            if (mIsObjRegistered)
            {
                PM_LOG_DEBUG("CreateObject - Creating the PalmLegacyManager handler");
                mPalmLegacyManager = new(std::nothrow) PalmLegacyManager(pConfObj);
                if (mPalmLegacyManager)
                    return mPalmLegacyManager;
            }
            return nullptr;
        }

        void initialize();
        void deInitialize();
        void handleEvent(events::EVENTS_T* ev);

        /* Category method tables. */
        static LSMethod rootMethods[];
        static LSMethod phoneMethods[];
        static LSMethod ringtoneMethods[];
        static LSMethod telephonyMethods[];
        static LSMethod dtmfMethods[];
        static LSMethod mediaMethods[];
        static LSMethod systemMethods[];
        static LSMethod alertMethods[];
        static LSMethod vvmMethods[];
        static LSMethod stateMethods[];
        static LSMethod systemsoundsMethods[];

        /* Root category -- the org.webosports.service.audio surface that
         * luna-sysmgr's DisplayManager and the Settings app already speak. */
        static bool _getStatus(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _getSettings(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setSettings(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _rootSetVolume(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _rootGetVolume(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setMute(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setMicMute(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setCallMode(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _volumeUp(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _volumeDown(LSHandle *sh, LSMessage *message, void *ctx);

        /* /phone */
        static bool _phoneSetMuted(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _callStatusUpdate(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _hacSet(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _hacGet(LSHandle *sh, LSMessage *message, void *ctx);

        /* /telephony */
        static bool _telephonyAnswered(LSHandle *sh, LSMessage *message, void *ctx);

        /* /dtmf */
        static bool _playDTMF(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _stopDTMF(LSHandle *sh, LSMessage *message, void *ctx);

        /* Category-addressed: served identically for every category in
         * sCategories, dispatched on LSMessageGetCategory(). */
        static bool _status(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setVolume(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _getVolume(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _offsetVolume(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setMuted(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _listScenarios(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _setCurrentScenario(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _getCurrentScenario(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _enableScenario(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _disableScenario(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _lockVolumeKeys(LSHandle *sh, LSMessage *message, void *ctx);
        static bool _vvmControl(LSHandle *sh, LSMessage *message, void *ctx);

        /* /state */
        static bool _setRingerSwitch(LSHandle *sh, LSMessage *message, void *ctx);

        /* /systemsounds -- enyo's UI feedback path. */
        static bool _playFeedback(LSHandle *sh, LSMessage *message, void *ctx);
};

#endif //_PALM_LEGACY_MANAGER_H_
