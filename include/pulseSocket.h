// Copyright (c) 2027 Herman van Hazendonk <github.com@herrie.org>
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

#ifndef _PULSE_SOCKET_H
#define _PULSE_SOCKET_H

#include <glib.h>

/*
 * audiod's one socket to module-palm-policy, and the watch on it.
 *
 * The module takes one connection and drops the older one when a second
 * comes, so there is never a reason to hold two: a second one only makes the
 * module hang up on the first. This holds at most one, and says so when asked
 * to take another or to take down a channel that is not the connection.
 *
 * Kept apart from PulseAudioMixer so it can be tested.
 */
class PulseSocket
{
public:
    PulseSocket() = default;
    ~PulseSocket() { close(); }
    PulseSocket(const PulseSocket &) = delete;
    PulseSocket &operator=(const PulseSocket &) = delete;

    //! Connects to the abstract socket of that name. Returns the descriptor,
    //! or -1 with errno set.
    static int open(const char *name);

    //! Takes the connected descriptor as the connection and calls func for
    //! what happens on it. With a connection already, closes fd and returns
    //! false: the connection stays as it was.
    bool watch(int fd, GIOFunc func, gpointer data);

    //! ch was hung up on: closes it. Returns true when ch was the connection,
    //! and there is none from here on. Returns false when it was not: the
    //! connection stays, and whoever watches ch has to drop that watch, by
    //! returning FALSE from it.
    bool gone(GIOChannel *ch);

    //! Closes the connection, if there is one.
    void close();

    bool connected() const { return mChannel != nullptr; }
    GIOChannel *channel() const { return mChannel; }
    //! The connection's descriptor, or -1.
    int fd() const;

private:
    GIOChannel *mChannel = nullptr;
    guint mSourceID = 0;
};

#endif // _PULSE_SOCKET_H
