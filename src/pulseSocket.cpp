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

#include "pulseSocket.h"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int PulseSocket::open(const char *name)
{
    struct sockaddr_un addr;
    const size_t length = name ? strlen(name) : 0;

    // An abstract name: a zero byte, then the name, with no terminator.
    if (length == 0 || length > sizeof(addr.sun_path) - 1)
    {
        errno = ENAMETOOLONG;
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(&addr.sun_path[1], name, length);

    const int sockfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sockfd == -1)
        return -1;

    const socklen_t addrLength =
        static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + length);
    if (connect(sockfd, reinterpret_cast<struct sockaddr *>(&addr), addrLength) == -1)
    {
        const int error = errno;
        ::close(sockfd);
        errno = error;
        return -1;
    }
    return sockfd;
}

bool PulseSocket::watch(int fd, GIOFunc func, gpointer data)
{
    if (fd < 0)
        return false;
    if (mChannel)
    {
        ::close(fd);
        return false;
    }

    mChannel = g_io_channel_unix_new(fd);
    mSourceID = g_io_add_watch(mChannel,
        GIOCondition(G_IO_ERR | G_IO_HUP | G_IO_IN), func, data);
    return true;
}

bool PulseSocket::gone(GIOChannel *ch)
{
    if (!ch)
        return false;
    if (ch != mChannel)
    {
        // Not the connection. Its descriptor is closed here; the channel
        // itself goes with the watch that still holds it.
        g_io_channel_shutdown(ch, FALSE, NULL);
        return false;
    }
    close();
    return true;
}

void PulseSocket::close()
{
    if (!mChannel)
        return;

    g_io_channel_shutdown(mChannel, FALSE, NULL);
    g_source_remove(mSourceID);
    g_io_channel_unref(mChannel);
    mChannel = nullptr;
    mSourceID = 0;
}

int PulseSocket::fd() const
{
    return mChannel ? g_io_channel_unix_get_fd(mChannel) : -1;
}
