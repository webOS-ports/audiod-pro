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

#include "alsaUcm.h"

#include <cstdlib>
#include <alsa/asoundlib.h>
#include <alsa/use-case.h>

#include "log.h"

std::unique_ptr<AlsaUcm> AlsaUcm::openManaged(std::string &card)
{
    int index = -1;

    while (snd_card_next(&index) == 0 && index >= 0)
    {
        const std::string name = "hw:" + std::to_string(index);
        snd_use_case_mgr_t *mgr = nullptr;

        /* A card without a profile is the usual case (HDMI, USB, a Halium
         * phone's dummy card), not an error worth more than a debug line. */
        if (snd_use_case_mgr_open(&mgr, name.c_str()) < 0 || !mgr)
        {
            PM_LOG_DEBUG("No UCM profile for %s", name.c_str());
            continue;
        }

        std::unique_ptr<AlsaUcm> ucm(new AlsaUcm(mgr));
        if (UcmRoute::managed(ucm->verbs()))
        {
            card = name;
            return ucm;
        }
    }

    return nullptr;
}

AlsaUcm::AlsaUcm(snd_use_case_mgr_t *mgr) :
    mMgr(mgr)
{
}

AlsaUcm::~AlsaUcm()
{
    if (mMgr)
        snd_use_case_mgr_close(mMgr);
}

std::vector<std::string> AlsaUcm::list(const std::string &identifier, int step)
{
    std::vector<std::string> out;
    const char **entries = nullptr;
    const int n = snd_use_case_get_list(mMgr, identifier.c_str(), &entries);

    if (n < 0 || !entries)
        return out;

    for (int i = 0; i < n; i += step)
        if (entries[i])
            out.emplace_back(entries[i]);

    snd_use_case_free_list(entries, n);
    return out;
}

std::vector<std::string> AlsaUcm::verbs()
{
    return list("_verbs", 2);
}

std::vector<std::string> AlsaUcm::devices(const std::string &verb)
{
    return list("_devices/" + verb, 2);
}

std::string AlsaUcm::verb()
{
    const char *value = nullptr;
    std::string out;

    if (snd_use_case_get(mMgr, "_verb", &value) >= 0 && value)
        out = value;
    free(const_cast<char *>(value));
    return out;
}

std::vector<std::string> AlsaUcm::enabledDevices()
{
    return list("_enadevs", 1);
}

bool AlsaUcm::set(const char *identifier, const std::string &value)
{
    const int err = snd_use_case_set(mMgr, identifier, value.c_str());

    if (err < 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "UCM %s '%s' failed: %s", identifier, value.c_str(), snd_strerror(err));
        return false;
    }
    return true;
}

bool AlsaUcm::setVerb(const std::string &verb)
{
    return set("_verb", verb);
}

bool AlsaUcm::enableDevice(const std::string &device)
{
    return set("_enadev", device);
}

bool AlsaUcm::disableDevice(const std::string &device)
{
    return set("_disdev", device);
}
