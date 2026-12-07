// Copyright (c) 2026 Herman van Hazendonk <github.com@herrie.org>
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

#ifndef _UCM_ROUTE_H
#define _UCM_ROUTE_H

#include <memory>
#include <string>
#include <vector>

#include "callState.h"

/*
 * Call routing on a mainline phone, through the card's ALSA UCM profile,
 * kept apart from alsa-lib so it can be tested.
 *
 * A Halium phone switches a call through PulseAudio: the droid card's
 * voicecall profile and its earpiece and speaker ports. A mainline phone's
 * card is loaded as bare ALSA sinks and sources, which have neither, and its
 * mixer stays wherever the stored state left it. On the PinePhone Pro that
 * is the loudspeaker, with the modem's PCM not routed at all: a carrier call
 * was silent both ways, and a VoWiFi call played on the loudspeaker into the
 * microphone, an echo the canceller could not take out (5 Dec 2026).
 *
 * Its UCM profile knows how to do both: the "Voice Call" verb routes the
 * modem through the codec, and the HiFi verb's Earpiece, Speaker and
 * Headphones devices pick the output. This drives that profile from
 * audiod's call mode and route:
 *
 *   carrier call    "Voice Call", the route's output and microphone
 *   VoIP call       HiFi, the route's output and microphone
 *   no call         HiFi, the loudspeaker (the jack if it is the route)
 *
 * Only a card whose profile has both verbs is driven, i.e. a phone whose
 * modem audio the UCM profile routes. Anything else is left alone.
 */
namespace UcmRoute
{
    extern const char *const VERB_HIFI;
    extern const char *const VERB_VOICE_CALL;

    //! Where the call is heard. The rest of audiod's routes (Bluetooth,
    //! wireless) do not involve the codec's outputs; they map to Earpiece,
    //! as audiod's own fallback for them does.
    enum class Output
    {
        Earpiece,
        Speaker,
        Headphones
    };

    struct Plan
    {
        std::string verb;
        //! Outputs first, then inputs: the order they are enabled in.
        std::vector<std::string> devices;

        bool operator==(const Plan &other) const
        {
            return verb == other.verb && devices == other.devices;
        }
    };

    //! Whether a card with these verbs is one to drive.
    bool managed(const std::vector<std::string> &verbs);

    //! The verb for mode, given the verbs the card has.
    std::string verbFor(ECallMode mode, const std::vector<std::string> &verbs);

    //! The devices to have enabled in a verb that offers devices, for mode
    //! and output; headsetMic is whether the jack has a microphone, and
    //! micMuted whether the call is muted: then no microphone at all during
    //! a call, as a carrier call's microphone goes to the modem without
    //! passing PulseAudio, where audiod's mute acts.
    std::vector<std::string> devicesFor(ECallMode mode, Output output, bool headsetMic,
                                        bool micMuted, const std::vector<std::string> &devices);

    //! The gain, in dB, for a call volume (audiod's 0-100 in CallVolume's
    //! levels): 0 dB at the top, where the profiles leave their outputs,
    //! and 6 dB less a level down to -30 dB, which is quiet but never
    //! silent. A level between is taken as its own share of the range.
    double callVolumeDb(int volume);
}

/*
 * The UCM operations UcmRouter needs, as alsa-lib's snd_use_case_* calls
 * offer them for one card.
 */
class UcmBackend
{
public:
    virtual ~UcmBackend() = default;

    virtual std::vector<std::string> verbs() = 0;
    virtual std::vector<std::string> devices(const std::string &verb) = 0;
    //! The current verb, empty before one is set.
    virtual std::string verb() = 0;
    virtual std::vector<std::string> enabledDevices() = 0;
    virtual bool setVerb(const std::string &verb) = 0;
    virtual bool enableDevice(const std::string &device) = 0;
    virtual bool disableDevice(const std::string &device) = 0;
    //! The mixer control a device names as its PlaybackVolume in the
    //! current verb, empty when it names none.
    virtual std::string playbackVolume(const std::string &device) = 0;
    //! Sets every channel of a mixer control to the step nearest gain dB.
    virtual bool setVolumeDb(const std::string &control, double gain) = 0;
};

/*
 * Brings the card to the plan for a call mode and output, changing only what
 * differs. A verb change goes first (alsa-lib disables the old verb's
 * devices with it), then devices no longer wanted are disabled before the
 * new ones are enabled: the profile marks the outputs as conflicting with
 * each other, and alsa-lib refuses to enable one while another is on.
 */
class UcmRouter
{
public:
    explicit UcmRouter(std::unique_ptr<UcmBackend> backend);

    //! False when any step failed; the steps after it are still tried.
    bool apply(ECallMode mode, UcmRoute::Output output, bool headsetMic, bool micMuted);

    /*
     * A carrier call's volume, on the output device's PlaybackVolume
     * control: the modem's audio reaches the codec without passing
     * PulseAudio, so no stream volume can change it. Nothing outside a
     * carrier call (a VoIP call is heard through PulseAudio). Call it after
     * apply(): enabling the verb resets the controls. control is set to the
     * control used; false when there is none or it could not be set.
     */
    bool applyCallVolume(ECallMode mode, UcmRoute::Output output, int volume,
                         std::string &control);

    //! What apply() aims for, for logging and tests.
    UcmRoute::Plan plan(ECallMode mode, UcmRoute::Output output, bool headsetMic, bool micMuted);

private:
    std::unique_ptr<UcmBackend> mBackend;
    std::vector<std::string> mVerbs;
};

#endif // _UCM_ROUTE_H
