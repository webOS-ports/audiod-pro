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

#include "callModems.h"

#include <strings.h>

int CallModems::slotOfModem(const std::string &modemPath)
{
    const std::string::size_type slash = modemPath.rfind('/');
    const std::string last = (slash == std::string::npos) ? modemPath : modemPath.substr(slash + 1);
    const std::string::size_type underscore = last.rfind('_');
    if (underscore == std::string::npos || underscore + 1 >= last.size())
        return -1;

    const std::string digits = last.substr(underscore + 1);
    if (digits.size() > 3)
        return -1;      /* no phone has a thousand SIM slots */

    int n = 0;
    for (char c : digits)
    {
        if (c < '0' || c > '9')
            return -1;
        n = n * 10 + (c - '0');
    }
    return n;
}

void CallModems::added(const std::string &call, const std::string &modem)
{
    /* Seen again (GetCalls racing CallAdded): keeps its place. */
    if (mCalls.count(call))
        return;
    mCalls[call] = Entry{modem, mNext++};
}

void CallModems::removed(const std::string &call)
{
    mCalls.erase(call);
}

void CallModems::clear()
{
    mCalls.clear();
}

int CallModems::slot() const
{
    const Entry *newest = nullptr;
    for (const auto &c : mCalls)
        if (!newest || c.second.order > newest->order)
            newest = &c.second;
    return newest ? slotOfModem(newest->modem) : -1;
}

bool isVoiceCallProfile(const std::string &profile)
{
    if (strcasecmp(profile.c_str(), "voicecall") == 0 ||
        strcasecmp(profile.c_str(), "voice call") == 0)
        return true;
    return profile.size() > 10 && strncasecmp(profile.c_str(), "voicecall-", 10) == 0;
}

/* The card's own spelling of name: PulseAudio looks a profile up by its
 * exact name. */
static const std::string *find(const std::vector<std::string> &available, const char *name)
{
    for (const std::string &p : available)
        if (strcasecmp(p.c_str(), name) == 0)
            return &p;
    return nullptr;
}

std::string chooseVoiceCallProfile(const std::vector<std::string> &available, int slot)
{
    const std::string *chosen = nullptr;

    if (slot >= 0)
        chosen = find(available, ("voicecall-voicemmode" + std::to_string(slot + 1)).c_str());
    if (!chosen)
        chosen = find(available, "voicecall-voicemmode1");
    if (!chosen)
        chosen = find(available, "voicecall");
    if (!chosen)
        chosen = find(available, "voice call");

    return chosen ? *chosen : std::string();
}
