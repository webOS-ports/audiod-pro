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

#include <gtest/gtest.h>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <glib.h>

#include "pulseSocket.h"

namespace {

// What module-palm-policy is to audiod here: an abstract socket that takes
// connections.
class Server
{
public:
    Server()
    {
        static int count = 0;
        mName = "audiod-test-" + std::to_string(getpid()) + "-" + std::to_string(++count);

        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        memcpy(&addr.sun_path[1], mName.data(), mName.size());
        mFd = socket(AF_UNIX, SOCK_STREAM, 0);
        const socklen_t length =
            static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + mName.size());
        mListening = mFd != -1 &&
            bind(mFd, reinterpret_cast<struct sockaddr *>(&addr), length) == 0 &&
            listen(mFd, 4) == 0;
    }
    ~Server()
    {
        if (mFd != -1)
            close(mFd);
    }

    bool listening() const { return mListening; }
    const char *name() const { return mName.c_str(); }
    int accept() { return ::accept(mFd, NULL, NULL); }

private:
    std::string mName;
    int mFd = -1;
    bool mListening = false;
};

bool isOpen(int fd)
{
    return fcntl(fd, F_GETFD) != -1;
}

// What the mixer's watch does: takes the socket down when it was hung up on,
// and says whether the watch stays.
struct Watcher
{
    PulseSocket *socket = nullptr;
    int calls = 0;
    int hangups = 0;
    int wasTheConnection = 0;
    int bytes = 0;

    static gboolean event(GIOChannel *ch, GIOCondition condition, gpointer data)
    {
        Watcher *self = static_cast<Watcher *>(data);
        ++self->calls;

        if (condition & G_IO_IN)
        {
            char buffer[16];
            const ssize_t got = recv(g_io_channel_unix_get_fd(ch), buffer, sizeof(buffer), 0);
            if (got > 0)
            {
                self->bytes += static_cast<int>(got);
                return TRUE;
            }
        }
        ++self->hangups;
        if (self->socket->gone(ch))
            ++self->wasTheConnection;
        return FALSE;
    }
};

// Runs what is pending on the main context, for as long as something comes.
void spin()
{
    for (int quiet = 0; quiet < 20;)
    {
        if (g_main_context_iteration(NULL, FALSE))
            quiet = 0;
        else
        {
            ++quiet;
            g_usleep(1000);
        }
    }
}

// PulseAudio not started yet: no connection, and a reason to log.
TEST(PulseSocket, OpenFailsWithoutAServer)
{
    errno = 0;
    EXPECT_EQ(PulseSocket::open("audiod-test-nobody-listens"), -1);
    EXPECT_EQ(errno, ECONNREFUSED);
}

TEST(PulseSocket, OpenRefusesANameThatDoesNotFit)
{
    errno = 0;
    EXPECT_EQ(PulseSocket::open(nullptr), -1);
    EXPECT_EQ(errno, ENAMETOOLONG);

    errno = 0;
    EXPECT_EQ(PulseSocket::open(""), -1);
    EXPECT_EQ(errno, ENAMETOOLONG);

    const std::string tooLong(sizeof(sockaddr_un::sun_path), 'a');
    errno = 0;
    EXPECT_EQ(PulseSocket::open(tooLong.c_str()), -1);
    EXPECT_EQ(errno, ENAMETOOLONG);
}

// audiod out of descriptors, which is how the bug this is here for ended:
// no connection, the reason kept, and nothing left behind.
TEST(PulseSocket, OpenFailsWithoutADescriptorToSpare)
{
    Server server;
    ASSERT_TRUE(server.listening());
    struct rlimit limit;
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &limit), 0);
    struct rlimit none = limit;
    none.rlim_cur = 0;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &none), 0);

    errno = 0;
    const int fd = PulseSocket::open(server.name());
    const int error = errno;

    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &limit), 0);
    EXPECT_EQ(fd, -1);
    EXPECT_EQ(error, EMFILE);
}

// The longest name there is room for is not cut short.
TEST(PulseSocket, OpenTakesTheLongestName)
{
    const std::string longest(sizeof(sockaddr_un::sun_path) - 1, 'a');

    errno = 0;
    EXPECT_EQ(PulseSocket::open(longest.c_str()), -1);
    EXPECT_EQ(errno, ECONNREFUSED);
}

TEST(PulseSocket, OpenConnectsToTheServer)
{
    Server server;
    ASSERT_TRUE(server.listening());

    const int fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    const int peer = server.accept();
    ASSERT_NE(peer, -1);

    EXPECT_EQ(send(fd, "x", 1, 0), 1);
    char byte = 0;
    EXPECT_EQ(recv(peer, &byte, 1, 0), 1);
    EXPECT_EQ(byte, 'x');

    close(peer);
    close(fd);
}

TEST(PulseSocket, HasNoConnectionAtFirst)
{
    PulseSocket socket;

    EXPECT_FALSE(socket.connected());
    EXPECT_EQ(socket.channel(), nullptr);
    EXPECT_EQ(socket.fd(), -1);
    EXPECT_FALSE(socket.gone(nullptr));
    socket.close();
    EXPECT_FALSE(socket.watch(-1, Watcher::event, nullptr));
    EXPECT_FALSE(socket.connected());
}

// What the module tells audiod arrives at the watch.
TEST(PulseSocket, WatchDeliversWhatTheServerSends)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    const int fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    const int peer = server.accept();
    ASSERT_NE(peer, -1);

    EXPECT_TRUE(socket.connected());
    EXPECT_EQ(socket.fd(), fd);

    ASSERT_EQ(send(peer, "abc", 3, 0), 3);
    spin();
    EXPECT_EQ(watcher.bytes, 3);
    EXPECT_EQ(watcher.hangups, 0);
    EXPECT_TRUE(socket.connected());

    close(peer);
}

// The bug this is here for: a second connection over a working one. The
// module would hang up on the first, so the second is what goes.
TEST(PulseSocket, ASecondConnectionIsNotTaken)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    const int first = PulseSocket::open(server.name());
    ASSERT_NE(first, -1);
    ASSERT_TRUE(socket.watch(first, Watcher::event, &watcher));
    const int firstPeer = server.accept();
    ASSERT_NE(firstPeer, -1);

    const int second = PulseSocket::open(server.name());
    ASSERT_NE(second, -1);
    const int secondPeer = server.accept();
    ASSERT_NE(secondPeer, -1);
    GIOChannel *channel = socket.channel();

    EXPECT_FALSE(socket.watch(second, Watcher::event, &watcher));

    EXPECT_FALSE(isOpen(second));
    EXPECT_TRUE(isOpen(first));
    EXPECT_EQ(socket.fd(), first);
    EXPECT_EQ(socket.channel(), channel);

    // The server sees the second one closed, and the first one still works.
    char byte = 0;
    EXPECT_EQ(recv(secondPeer, &byte, 1, 0), 0);
    ASSERT_EQ(send(firstPeer, "a", 1, 0), 1);
    spin();
    EXPECT_EQ(watcher.bytes, 1);
    EXPECT_EQ(watcher.hangups, 0);

    close(firstPeer);
    close(secondPeer);
}

// PulseAudio went: the connection is taken down, once, and its descriptor
// is closed.
TEST(PulseSocket, AHangUpTakesTheConnectionDown)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    const int fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    const int peer = server.accept();
    ASSERT_NE(peer, -1);

    close(peer);
    spin();

    EXPECT_EQ(watcher.hangups, 1);
    EXPECT_EQ(watcher.wasTheConnection, 1);
    EXPECT_FALSE(socket.connected());
    EXPECT_EQ(socket.fd(), -1);
    EXPECT_FALSE(isOpen(fd));

    // The watch is gone with it: nothing fires for it any more.
    const int calls = watcher.calls;
    spin();
    EXPECT_EQ(watcher.calls, calls);
}

// The other half of the bug: a hang-up on a channel that is not the
// connection took the connection down instead, left that channel's
// descriptor open and its watch on.
TEST(PulseSocket, AHangUpOnAnotherChannelLeavesTheConnection)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    const int fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    const int peer = server.accept();
    ASSERT_NE(peer, -1);

    // Another channel, watched the same way but not the connection.
    const int strayFd = PulseSocket::open(server.name());
    ASSERT_NE(strayFd, -1);
    const int strayPeer = server.accept();
    ASSERT_NE(strayPeer, -1);
    Watcher strayWatcher;
    strayWatcher.socket = &socket;
    GIOChannel *stray = g_io_channel_unix_new(strayFd);
    g_io_add_watch(stray, GIOCondition(G_IO_ERR | G_IO_HUP | G_IO_IN),
                   Watcher::event, &strayWatcher);
    g_io_channel_unref(stray);

    close(strayPeer);
    spin();

    EXPECT_EQ(strayWatcher.hangups, 1);
    EXPECT_EQ(strayWatcher.wasTheConnection, 0);
    EXPECT_FALSE(isOpen(strayFd));

    EXPECT_TRUE(socket.connected());
    EXPECT_EQ(socket.fd(), fd);
    EXPECT_TRUE(isOpen(fd));
    EXPECT_EQ(watcher.calls, 0);

    // The stray watch is gone, and the connection still delivers.
    const int strayCalls = strayWatcher.calls;
    ASSERT_EQ(send(peer, "ab", 2, 0), 2);
    spin();
    EXPECT_EQ(strayWatcher.calls, strayCalls);
    EXPECT_EQ(watcher.bytes, 2);
    EXPECT_EQ(watcher.hangups, 0);

    close(peer);
}

// PulseAudio restarting, several times over in one process: connect, hear
// from it, lose it, connect again. Nothing of the old connection stays.
TEST(PulseSocket, ConnectsAgainAfterEveryHangUp)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    for (int round = 1; round <= 5; ++round)
    {
        const int fd = PulseSocket::open(server.name());
        ASSERT_NE(fd, -1);
        ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
        const int peer = server.accept();
        ASSERT_NE(peer, -1);

        ASSERT_EQ(send(peer, "a", 1, 0), 1);
        spin();
        EXPECT_EQ(watcher.bytes, round);

        close(peer);
        spin();
        EXPECT_EQ(watcher.hangups, round);
        EXPECT_EQ(watcher.wasTheConnection, round);
        EXPECT_FALSE(socket.connected());
        EXPECT_FALSE(isOpen(fd));
    }
}

// Closed from audiod's side with something from the server still unread:
// the watch does not fire for it afterwards, and a new connection works.
TEST(PulseSocket, ClosesInTheMiddleOfAnEvent)
{
    Server server;
    ASSERT_TRUE(server.listening());
    PulseSocket socket;
    Watcher watcher;
    watcher.socket = &socket;

    int fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    int peer = server.accept();
    ASSERT_NE(peer, -1);
    ASSERT_EQ(send(peer, "unread", 6, 0), 6);

    socket.close();
    EXPECT_FALSE(socket.connected());
    EXPECT_FALSE(isOpen(fd));
    socket.close();
    spin();
    EXPECT_EQ(watcher.calls, 0);
    close(peer);

    fd = PulseSocket::open(server.name());
    ASSERT_NE(fd, -1);
    ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    peer = server.accept();
    ASSERT_NE(peer, -1);
    ASSERT_EQ(send(peer, "a", 1, 0), 1);
    spin();
    EXPECT_EQ(watcher.bytes, 1);
    close(peer);
}

// audiod stopping with the connection up: it goes with the object.
TEST(PulseSocket, TheDestructorClosesTheConnection)
{
    Server server;
    ASSERT_TRUE(server.listening());
    Watcher watcher;
    int fd = -1;

    {
        PulseSocket socket;
        watcher.socket = &socket;
        fd = PulseSocket::open(server.name());
        ASSERT_NE(fd, -1);
        ASSERT_TRUE(socket.watch(fd, Watcher::event, &watcher));
    }
    // Before anything else is opened: it would get the same number.
    EXPECT_FALSE(isOpen(fd));

    const int peer = server.accept();
    ASSERT_NE(peer, -1);
    spin();
    EXPECT_EQ(watcher.calls, 0);
    close(peer);
}

} // namespace
