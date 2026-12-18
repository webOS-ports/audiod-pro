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

#ifndef _ALSA_CONTROL_H
#define _ALSA_CONTROL_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glib.h>

typedef struct _snd_ctl snd_ctl_t;

/*
 * One integer mixer control of an ALSA card, kept open: written, read, and
 * watched for anybody's writes from the GLib main loop (CallGain puts the
 * earpiece's gain back after the audio HAL wrote over it).
 */
class AlsaControl
{
public:
    //! card's control, or nullptr with the reason logged: no such card or
    //! control, or not an integer one.
    static std::unique_ptr<AlsaControl> open(const std::string &card, const std::string &control);
    ~AlsaControl();

    AlsaControl(const AlsaControl &) = delete;
    AlsaControl &operator=(const AlsaControl &) = delete;

    long min() const { return mMin; }
    long max() const { return mMax; }

    //! value on every channel.
    bool write(long value);
    //! The first channel's value.
    bool read(long &value);

    //! changed(value) from the main loop whenever the control's value
    //! changes, this object's own writes included.
    bool watch(std::function<void(long)> changed);

private:
    AlsaControl(snd_ctl_t *ctl, const std::string &card, const std::string &control,
                unsigned int channels, long min, long max);
    static gboolean eventCb(gint fd, GIOCondition condition, gpointer userdata);

    snd_ctl_t *mCtl;
    std::string mCard;
    std::string mControl;
    unsigned int mChannels;
    long mMin;
    long mMax;
    std::function<void(long)> mChanged;
    std::vector<guint> mWatches;
};

#endif // _ALSA_CONTROL_H
