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

#ifndef _ALSA_UCM_H
#define _ALSA_UCM_H

#include <memory>
#include <string>

#include "ucmRoute.h"

typedef struct snd_use_case_mgr snd_use_case_mgr_t;

/*
 * UcmBackend on alsa-lib's use case manager, for one card.
 */
class AlsaUcm : public UcmBackend
{
public:
    /*
     * The first ALSA card whose UCM profile UcmRoute::managed() accepts,
     * or nullptr: no card, no profile, or one without a "Voice Call" verb,
     * which covers every Halium phone (its codec is the HAL's, not ALSA's)
     * and a tablet. card is set to the card's "hw:N" name.
     */
    static std::unique_ptr<AlsaUcm> openManaged(std::string &card);

    ~AlsaUcm() override;

    AlsaUcm(const AlsaUcm &) = delete;
    AlsaUcm &operator=(const AlsaUcm &) = delete;

    std::vector<std::string> verbs() override;
    std::vector<std::string> devices(const std::string &verb) override;
    std::string verb() override;
    std::vector<std::string> enabledDevices() override;
    bool setVerb(const std::string &verb) override;
    bool enableDevice(const std::string &device) override;
    bool disableDevice(const std::string &device) override;
    std::string playbackVolume(const std::string &device) override;
    bool setVolumeDb(const std::string &control, double gain) override;

private:
    AlsaUcm(snd_use_case_mgr_t *mgr, const std::string &card);

    //! An identifier's list, every step-th entry (verbs and devices come
    //! as name/comment pairs, enabled devices as names alone).
    std::vector<std::string> list(const std::string &identifier, int step);
    bool set(const char *identifier, const std::string &value);

    snd_use_case_mgr_t *mMgr;
    //! "hw:N": the profile names the card's own controls, not the
    //! default device's remapped ones (rt5640's "HP Playback Volume" is
    //! "Headphone Playback Volume" there).
    std::string mCard;
};

#endif // _ALSA_UCM_H
