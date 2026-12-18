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

#include "alsaControl.h"

#include <alsa/asoundlib.h>
#include <glib-unix.h>
#include <poll.h>

#include "log.h"

namespace {

void setId(snd_ctl_elem_id_t *id, const std::string &control)
{
    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, control.c_str());
}

}

std::unique_ptr<AlsaControl> AlsaControl::open(const std::string &card, const std::string &control)
{
    snd_ctl_t *ctl = nullptr;
    int err = snd_ctl_open(&ctl, card.c_str(), SND_CTL_NONBLOCK);
    if (err < 0 || !ctl)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Could not open %s for '%s': %s", card.c_str(), control.c_str(), snd_strerror(err));
        return nullptr;
    }

    snd_ctl_elem_id_t *id = nullptr;
    snd_ctl_elem_info_t *info = nullptr;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    setId(id, control);
    snd_ctl_elem_info_set_id(info, id);

    err = snd_ctl_elem_info(ctl, info);
    if (err < 0 || snd_ctl_elem_info_get_type(info) != SND_CTL_ELEM_TYPE_INTEGER ||
        snd_ctl_elem_info_get_count(info) == 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "%s has no integer control '%s'%s%s", card.c_str(), control.c_str(),
            err < 0 ? ": " : "", err < 0 ? snd_strerror(err) : "");
        snd_ctl_close(ctl);
        return nullptr;
    }

    return std::unique_ptr<AlsaControl>(new(std::nothrow) AlsaControl(ctl, card, control,
        snd_ctl_elem_info_get_count(info), snd_ctl_elem_info_get_min(info),
        snd_ctl_elem_info_get_max(info)));
}

AlsaControl::AlsaControl(snd_ctl_t *ctl, const std::string &card, const std::string &control,
                         unsigned int channels, long min, long max) :
    mCtl(ctl), mCard(card), mControl(control), mChannels(channels), mMin(min), mMax(max)
{
}

AlsaControl::~AlsaControl()
{
    for (guint source : mWatches)
        g_source_remove(source);
    snd_ctl_close(mCtl);
}

bool AlsaControl::write(long value)
{
    snd_ctl_elem_id_t *id = nullptr;
    snd_ctl_elem_value_t *elem = nullptr;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_value_alloca(&elem);
    setId(id, mControl);
    snd_ctl_elem_value_set_id(elem, id);
    for (unsigned int i = 0; i < mChannels; i++)
        snd_ctl_elem_value_set_integer(elem, i, value);

    const int err = snd_ctl_elem_write(mCtl, elem);
    if (err < 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Could not set '%s' on %s to %ld: %s", mControl.c_str(), mCard.c_str(), value,
            snd_strerror(err));
        return false;
    }
    return true;
}

bool AlsaControl::read(long &value)
{
    snd_ctl_elem_id_t *id = nullptr;
    snd_ctl_elem_value_t *elem = nullptr;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_value_alloca(&elem);
    setId(id, mControl);
    snd_ctl_elem_value_set_id(elem, id);

    if (snd_ctl_elem_read(mCtl, elem) < 0)
        return false;
    value = snd_ctl_elem_value_get_integer(elem, 0);
    return true;
}

bool AlsaControl::watch(std::function<void(long)> changed)
{
    if (!mWatches.empty())
    {
        mChanged = std::move(changed);
        return true;
    }

    int err = snd_ctl_subscribe_events(mCtl, 1);
    if (err < 0)
    {
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Could not watch '%s' on %s: %s", mControl.c_str(), mCard.c_str(), snd_strerror(err));
        return false;
    }

    const int count = snd_ctl_poll_descriptors_count(mCtl);
    if (count <= 0)
        return false;
    std::vector<struct pollfd> fds(static_cast<size_t>(count));
    const int filled = snd_ctl_poll_descriptors(mCtl, fds.data(), static_cast<unsigned int>(count));
    for (int i = 0; i < filled; i++)
        mWatches.push_back(g_unix_fd_add(fds[static_cast<size_t>(i)].fd,
            static_cast<GIOCondition>(G_IO_IN | G_IO_ERR | G_IO_HUP), eventCb, this));
    if (mWatches.empty())
        return false;
    mChanged = std::move(changed);
    return true;
}

gboolean AlsaControl::eventCb(gint, GIOCondition condition, gpointer userdata)
{
    AlsaControl *self = static_cast<AlsaControl *>(userdata);

    if (condition & (G_IO_ERR | G_IO_HUP))
    {
        /* The card went (never on a phone's own codec): nothing more to
         * watch, and a source left on a dead descriptor would spin. */
        PM_LOG_ERROR(MSGID_PALM_LEGACY_MANAGER, INIT_KVCOUNT,
            "Lost %s: '%s' is not watched any more", self->mCard.c_str(), self->mControl.c_str());
        self->mWatches.clear();
        return G_SOURCE_REMOVE;
    }

    snd_ctl_event_t *event = nullptr;
    snd_ctl_event_alloca(&event);
    bool ours = false;
    /* Every event waiting, then one look at the value: the HAL writes a
     * few in a row. */
    while (snd_ctl_read(self->mCtl, event) > 0)
    {
        if (snd_ctl_event_get_type(event) != SND_CTL_EVENT_ELEM)
            continue;
        const unsigned int mask = snd_ctl_event_elem_get_mask(event);
        if (mask == SND_CTL_EVENT_MASK_REMOVE || !(mask & SND_CTL_EVENT_MASK_VALUE))
            continue;
        if (snd_ctl_event_elem_get_interface(event) == SND_CTL_ELEM_IFACE_MIXER &&
            self->mControl == snd_ctl_event_elem_get_name(event))
            ours = true;
    }

    long value = 0;
    if (ours && self->mChanged && self->read(value))
        self->mChanged(value);
    return G_SOURCE_CONTINUE;
}
