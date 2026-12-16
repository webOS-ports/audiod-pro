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

#ifndef _CALL_MODEMS_H
#define _CALL_MODEMS_H

#include <map>
#include <string>
#include <vector>

/*
 * Which modem (SIM slot) the cellular call is on, and the droid card's call
 * profile that goes with it.
 *
 * A dual-SIM Qualcomm phone has one voice session on the DSP per
 * subscription: VoiceMMode1 for the first SIM, VoiceMMode2 for the second.
 * PulseAudio's droid card offers a call profile per session
 * ("voicecall-voicemmode1", "voicecall-voicemmode2"), each of which tells the
 * audio HAL that session's vsid is in a call. Choosing the first SIM's for a
 * call on the second starts a second session on the same microphone: the
 * call was heard, but the other end heard nothing (Mi A1, 16 Dec 2026).
 *
 * oFono names the modems of the binder and ril plugins /ril_0, /ril_1, ...,
 * in slot order; the slot is the number after the last '_' of the path.
 */
class CallModems
{
public:
    //! The slot of an oFono modem path: the decimal number ending its last
    //! component after a '_' (/ril_1 -> 1), or -1 if it has none.
    static int slotOfModem(const std::string &modemPath);

    //! A call appeared on modem (oFono's CallAdded, or GetCalls).
    void added(const std::string &call, const std::string &modem);
    //! A call is gone (oFono's CallRemoved).
    void removed(const std::string &call);
    //! oFono went away: no calls.
    void clear();

    //! The slot of the call reported last that is still there, or -1 with
    //! no call or a modem with no slot. A dual-SIM phone in dual standby has
    //! calls on one SIM at a time; should two be reported, the newer wins.
    int slot() const;

private:
    struct Entry
    {
        std::string modem;
        unsigned long order;
    };
    std::map<std::string, Entry> mCalls;
    unsigned long mNext = 0;
};

//! Whether profile is one of the droid card's call profiles: "voicecall",
//! "voice call" or a "voicecall-..." variant (any case).
bool isVoiceCallProfile(const std::string &profile);

//! The call profile to switch the card to, out of the profiles it has, for a
//! call on slot (-1: not known). The session's own profile
//! "voicecall-voicemmode<slot+1>" when the card has it; otherwise the first
//! SIM's ("voicecall-voicemmode1") as before, and with neither the first plain
//! "voicecall" / "voice call". Empty: the card has no call profile.
std::string chooseVoiceCallProfile(const std::vector<std::string> &available, int slot);

#endif // _CALL_MODEMS_H
