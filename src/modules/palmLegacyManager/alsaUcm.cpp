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

        std::unique_ptr<AlsaUcm> ucm(new AlsaUcm(mgr, name));
        if (UcmRoute::managed(ucm->verbs()))
        {
            card = name;
            return ucm;
        }
    }

    return nullptr;
}

AlsaUcm::AlsaUcm(snd_use_case_mgr_t *mgr, const std::string &card) :
    mMgr(mgr),
    mCard(card)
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

std::string AlsaUcm::playbackVolume(const std::string &device)
{
    std::string control;
    const char *value = nullptr;
    const std::string identifier = "PlaybackVolume/" + device;
    if (snd_use_case_get(mMgr, identifier.c_str(), &value) >= 0 && value)
        control = value;
    free(const_cast<char *>(value));
    return control;
}

bool AlsaUcm::setVolumeDb(const std::string &control, double gain)
{
    snd_ctl_t *ctl = nullptr;
    int err = snd_ctl_open(&ctl, mCard.c_str(), 0);
    if (err < 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Could not open %s for its volume: %s", mCard.c_str(), snd_strerror(err));
        return false;
    }

    snd_ctl_elem_id_t *id = nullptr;
    snd_ctl_elem_info_t *info = nullptr;
    snd_ctl_elem_value_t *value = nullptr;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&value);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, control.c_str());
    snd_ctl_elem_info_set_id(info, id);

    /* Rounded towards the louder step, so the top level reaches 0 dB on a
     * control whose steps do not land on it exactly. */
    long step = 0;
    err = snd_ctl_elem_info(ctl, info);
    if (err >= 0)
        err = snd_ctl_convert_from_dB(ctl, id, static_cast<long>(gain * 100.0), &step, 1);
    if (err >= 0)
    {
        snd_ctl_elem_value_set_id(value, id);
        const unsigned int channels = snd_ctl_elem_info_get_count(info);
        for (unsigned int i = 0; i < channels; i++)
            snd_ctl_elem_value_set_integer(value, i, step);
        err = snd_ctl_elem_write(ctl, value);
    }
    snd_ctl_close(ctl);

    if (err < 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Could not set %s on %s to %.1f dB: %s", control.c_str(), mCard.c_str(),
            gain, snd_strerror(err));
        return false;
    }
    return true;
}
