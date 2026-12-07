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

#include "ucmRoute.h"

#include <algorithm>
#include <utility>

namespace
{
    bool has(const std::vector<std::string> &list, const std::string &item)
    {
        return std::find(list.begin(), list.end(), item) != list.end();
    }
}

namespace
{
    const char *deviceName(UcmRoute::Output output)
    {
        switch (output)
        {
            case UcmRoute::Output::Earpiece:   return "Earpiece";
            case UcmRoute::Output::Headphones: return "Headphones";
            case UcmRoute::Output::Speaker:    break;
        }
        return "Speaker";
    }
}

namespace UcmRoute
{
    const char *const VERB_HIFI = "HiFi";
    const char *const VERB_VOICE_CALL = "Voice Call";

    bool managed(const std::vector<std::string> &verbs)
    {
        return has(verbs, VERB_HIFI) && has(verbs, VERB_VOICE_CALL);
    }

    std::string verbFor(ECallMode mode, const std::vector<std::string> &verbs)
    {
        if (mode == eCallMode_Carrier && has(verbs, VERB_VOICE_CALL))
            return VERB_VOICE_CALL;
        return VERB_HIFI;
    }

    std::vector<std::string> devicesFor(ECallMode mode, Output output, bool headsetMic,
                                        bool micMuted, const std::vector<std::string> &devices)
    {
        std::vector<std::string> wanted;

        /* Outside a call nothing plays on the earpiece: ringtones, alerts
         * and media are the loudspeaker's. */
        if (mode == eCallMode_None && output == Output::Earpiece)
            output = Output::Speaker;

        const char *out = deviceName(output);
        /* A profile without the device asked for: the loudspeaker, which
         * every phone profile has, rather than no output. */
        if (!has(devices, out))
            out = "Speaker";
        if (has(devices, out))
            wanted.push_back(out);

        /* The phone's own microphone is "Mic" in most profiles; the Nexus
         * 4's (apq8064-tabla-snd-card) names it "Handset", the older UCM
         * name for it. */
        const bool jack = (output == Output::Headphones);
        const char *in = has(devices, "Mic") ? "Mic" : "Handset";
        if (jack && headsetMic && has(devices, "Headset"))
            in = "Headset";
        /* Muting a call is the microphone's: the far end stops hearing the
         * phone, the phone still hears the far end. Outside a call the mute
         * is no call's, and recording keeps its microphone. */
        if (micMuted && mode != eCallMode_None)
            return wanted;
        if (has(devices, in))
            wanted.push_back(in);

        return wanted;
    }
}

namespace UcmRoute
{
    double callVolumeDb(int volume)
    {
        if (volume < 0)
            volume = 0;
        if (volume > 100)
            volume = 100;
        /* 100 -> 0 dB, 80 -> -6, ... 0 -> -30. */
        return (volume - 100) * 0.3;
    }
}

UcmRouter::UcmRouter(std::unique_ptr<UcmBackend> backend) :
    mBackend(std::move(backend))
{
    if (mBackend)
        mVerbs = mBackend->verbs();
}

UcmRoute::Plan UcmRouter::plan(ECallMode mode, UcmRoute::Output output, bool headsetMic,
                               bool micMuted)
{
    UcmRoute::Plan p;
    if (!mBackend)
        return p;

    p.verb = UcmRoute::verbFor(mode, mVerbs);
    p.devices = UcmRoute::devicesFor(mode, output, headsetMic, micMuted,
                                     mBackend->devices(p.verb));
    return p;
}

bool UcmRouter::applyCallVolume(ECallMode mode, UcmRoute::Output output, int volume,
                                std::string &control)
{
    control.clear();
    if (!mBackend || mode != eCallMode_Carrier)
        return false;

    /* The output the plan enables comes first in its devices; with the mute
     * or the headset's microphone it is still the first. */
    const UcmRoute::Plan p = plan(mode, output, false, false);
    if (p.devices.empty())
        return false;

    control = mBackend->playbackVolume(p.devices.front());
    if (control.empty())
        return false;
    return mBackend->setVolumeDb(control, UcmRoute::callVolumeDb(volume));
}

bool UcmRouter::apply(ECallMode mode, UcmRoute::Output output, bool headsetMic, bool micMuted)
{
    if (!mBackend)
        return false;

    const UcmRoute::Plan p = plan(mode, output, headsetMic, micMuted);
    bool ok = true;

    if (mBackend->verb() != p.verb && !mBackend->setVerb(p.verb))
        return false;   /* The devices belong to the verb: nothing to do without it. */

    const std::vector<std::string> enabled = mBackend->enabledDevices();

    for (const std::string &device : enabled)
        if (!has(p.devices, device) && !mBackend->disableDevice(device))
            ok = false;

    for (const std::string &device : p.devices)
        if (!has(enabled, device) && !mBackend->enableDevice(device))
            ok = false;

    return ok;
}
