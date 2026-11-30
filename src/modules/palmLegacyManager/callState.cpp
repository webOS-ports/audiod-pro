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

#include "callState.h"

#include <algorithm>

const char *const CallState::carrierTransport = "com.palm.telephony";

ECallStatus CallState::statusFromString(const std::string &state)
{
    if (state == "active")       return eCallStatus_Active;
    if (state == "incoming")     return eCallStatus_Incoming;
    if (state == "connecting")   return eCallStatus_Connecting;
    if (state == "dialing")      return eCallStatus_Dialing;
    if (state == "onHold")       return eCallStatus_OnHold;
    if (state == "disconnected") return eCallStatus_Disconnected;
    return eCallStatus_NoCall;
}

bool CallState::inCall(ECallStatus status)
{
    return status == eCallStatus_Active || status == eCallStatus_OnHold;
}

void CallState::setCarrierCall(bool inCall)
{
    mCarrierCall = inCall;
    updateHostMediaCall();
}

bool CallState::hostMediaReported() const
{
    return std::any_of(mReported.begin(), mReported.end(),
                       [](const auto &reported) { return reported.second.hostMedia; });
}

void CallState::updateHostMediaCall()
{
    if (hostMediaReported())
        mHostMediaCall = true;
    else if (!mCarrierCall)
        mHostMediaCall = false;
}

void CallState::report(const std::string &reporter, const std::vector<Line> &lines)
{
    if (lines.empty())
    {
        if (mReported.erase(reporter) == 0)
            mReported.clear();
        updateHostMediaCall();
        return;
    }

    /* Every line counts, not the last one: with one call active and a second
     * one just ended, the active one is still a call. */
    Calls calls;
    for (const Line &line : lines)
    {
        /* A host-media call needs the VoIP mode from the moment it is
         * placed: the phone app says "in call" on dialing, and the carrier
         * mode would put the card on its voicecall profile only for the
         * switch back to happen with the call's streams already open. */
        if (line.hostMedia && (line.status == eCallStatus_Dialing ||
                               line.status == eCallStatus_Connecting))
            calls.hostMedia = true;
        if (!inCall(line.status))
            continue;
        if (line.transport == carrierTransport)
        {
            calls.carrier = true;
        }
        else
        {
            calls.voip = true;
            calls.video = calls.video || line.video;
            calls.hostMedia = calls.hostMedia || line.hostMedia;
        }
    }
    mReported[reporter] = calls;
    updateHostMediaCall();
}

ECallMode CallState::mode() const
{
    bool voip = false;
    /* A host-media IMS call shows as cellular in the phone app, which reports
     * it as a carrier call; the call mode it needs is VoIP's. On the A3 2015
     * the droid card's voicecall profiles give the host a silent microphone. */
    if (hostMediaReported())
        return eCallMode_Voip;
    /* The host-media call has ended but the phone app has not caught up:
     * its cellular call is that same call, going. The carrier mode now
     * would switch the card to its voicecall profile for the moment until
     * it does, and the droid card's HAL crashed PulseAudio on that switch
     * (A3 2015, 2026-11-30, at a VoWiFi call's BYE). */
    if (mCarrierCall && mHostMediaCall)
        return eCallMode_Voip;
    if (mCarrierCall)
        return eCallMode_Carrier;
    for (const auto &reported : mReported)
    {
        if (reported.second.carrier)
            return eCallMode_Carrier;
        voip = voip || reported.second.voip;
    }
    return voip ? eCallMode_Voip : eCallMode_None;
}

bool CallState::video() const
{
    return std::any_of(mReported.begin(), mReported.end(),
                       [](const auto &reported) { return reported.second.video; });
}

CallState::Transition CallState::transition(ECallMode from, ECallMode to)
{
    Transition t{};
    t.pauseMedia = (from == eCallMode_None && to != eCallMode_None);
    t.resumeMedia = (from != eCallMode_None && to == eCallMode_None);
    t.resetSpeaker = t.resumeMedia;
    t.resetMute = t.resumeMedia;
    return t;
}

CallState::Resume CallState::resumeAfterCall(bool pausedForCall, bool onHeadsetLink)
{
    if (!pausedForCall)
        return Resume::Never;
    return onHeadsetLink ? Resume::Later : Resume::Now;
}

bool CallState::resumeStillDue(bool pausedForCall, ECallMode mode)
{
    return pausedForCall && mode == eCallMode_None;
}

CallState::Unplug CallState::unplugged(ECallMode mode, bool bluetoothAudio)
{
    Unplug u{};
    if (bluetoothAudio)
        return u;
    u.pauseMedia = (mode == eCallMode_None);
    u.keepPausedAfterCall = !u.pauseMedia;
    return u;
}

bool CallState::isBluetoothOutput(const std::string &name)
{
    return name.compare(0, 11, "bluez_sink.") == 0 ||
           name.compare(0, 13, "bluez_output.") == 0;
}

bool CallState::isUsbOutput(const std::string &name)
{
    return name.compare(0, 11, "usb_speaker") == 0;
}

bool CallState::privateOutput(const std::string &sink, bool jackPlugged)
{
    return isBluetoothOutput(sink) || isUsbOutput(sink) || jackPlugged;
}

CallState::Unplug CallState::outputMoved(ECallMode mode, const std::string &from,
                                         const std::string &to, bool jackPlugged)
{
    if (from == to || !privateOutput(from, false))
        return Unplug{};
    return unplugged(mode, privateOutput(to, jackPlugged));
}
