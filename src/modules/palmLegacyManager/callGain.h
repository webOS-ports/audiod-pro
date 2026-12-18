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

#ifndef _CALL_GAIN_H
#define _CALL_GAIN_H

#include <cstdint>
#include <deque>
#include <optional>
#include <string>

/*
 * The call volume on the earpiece through the codec's own gain.
 *
 * A Halium phone's call volume is the HAL's voice volume
 * (CallVolume::halVoiceVolume()), and the HAL picks the earpiece's analogue
 * gain for it from its tuning tables. On a Zinwa Q25 (MT6789, mt6358 codec)
 * the loudest entry it reaches is "Handset Volume" 7, where the control goes
 * on to 0, which is 7 steps louder: a call at volume 100 was hard to hear, a
 * carrier call and a VoIP call alike, and at 0 it is loud and still clean.
 *
 * Where a device names that control (see Config), audiod writes it itself
 * for a call on the earpiece: the voice volume and the VoIP stream stay at
 * their loudest and the levels are spread over the control, from quietest
 * (volume 0) to loudest (volume 100). The HAL writes its own value again
 * when the voice volume is set and when a stream starts; changed() says
 * what to put back then.
 *
 * Nothing here touches ALSA: the caller writes what call() and changed()
 * return (AlsaControl), so this is tested on its own.
 */
class CallGain
{
public:
    //! /etc/palm/audiod/call_gain.conf, group [earpiece], shipped by the device's
    //! layer; a file without that group is the same as none. The values are the control's own, whichever way it counts:
    //! mt6358's "Handset Volume" is loudest at 0.
    struct Config
    {
        std::string card;       //!< "hw:0"
        std::string control;    //!< "Handset Volume"
        int loudest = 0;        //!< at call volume 100
        int quietest = 0;       //!< at call volume 0
    };

    //! Whether config can be used on a control that takes min..max; if not,
    //! why holds the reason.
    static bool usable(const Config &config, long min, long max, std::string &why);

    //! The control's value for a call volume (snapped to a level).
    static int value(const Config &config, int volume);

    explicit CallGain(const Config &config) : mConfig(config) {}

    const Config &config() const { return mConfig; }

    //! The call volume was applied: a call is on the earpiece at volume
    //! (onEarpiece), or there is no call or it is on another route. The
    //! value to write, if any.
    std::optional<int> call(bool onEarpiece, int volume);

    //! Whether a call's volume is this control's now.
    bool active() const { return mTarget.has_value(); }

    //! The control changed to value at nowMs (CLOCK_MONOTONIC): the value
    //! to put back, if it is a call's and something else wrote over it.
    //! After kPutBacks within kPutBackWindowMs it is left alone until the
    //! window has passed: something keeps writing, and two writers taking
    //! turns would click in the ear.
    std::optional<int> changed(int value, int64_t nowMs);

    //! changed() last held back because of that limit.
    bool heldBack() const { return mHeldBack; }

    static constexpr unsigned kPutBacks = 8;
    static constexpr int64_t kPutBackWindowMs = 2000;

private:
    Config mConfig;
    std::optional<int> mTarget;
    std::deque<int64_t> mPutBacks;
    bool mHeldBack = false;
};

#endif // _CALL_GAIN_H
