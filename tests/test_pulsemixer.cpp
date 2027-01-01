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

// PulseAudioMixer itself, with what it talks to played by the test: the
// socket of module-palm-policy, and a PulseAudio that takes a connection
// through its API and hangs up on it, as one that cannot be reached does.

#include <gtest/gtest.h>

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <atomic>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <glib.h>

#include "PulseAudioMixer.h"

namespace {

int listenOn(const struct sockaddr_un &addr, socklen_t length)
{
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd == -1)
        return -1;
    if (bind(fd, reinterpret_cast<const struct sockaddr *>(&addr), length) != 0 ||
        listen(fd, 16) != 0)
    {
        close(fd);
        return -1;
    }
    return fd;
}

bool isOpen(int fd)
{
    return fcntl(fd, F_GETFD) != -1;
}

// What the modules hear from the mixer.
struct Recorder : public MixerInterface
{
    int up = 0;
    int down = 0;

    void callBackSinkStatus(const std::string &, const std::string &, EVirtualAudioSink,
        utils::ESINK_STATUS, utils::EMIXER_TYPE, const int &, const std::string &) override {}
    void callBackSourceStatus(const std::string &, const std::string &, EVirtualSource,
        utils::ESINK_STATUS, utils::EMIXER_TYPE) override {}
    void callBackMixerStatus(const bool &mixerStatus, utils::EMIXER_TYPE) override
    {
        if (mixerStatus)
            ++up;
        else
            ++down;
    }
    void callBackMasterVolumeStatus() override {}
    void callBackDeviceConnectionStatus(const std::string &, const std::string &,
        const std::string &, utils::E_DEVICE_STATUS, utils::EMIXER_TYPE, const bool &) override {}
    void callBackPlaybackStatusChanged(const std::string &, const std::string &) override {}
};

class PulseMixer : public ::testing::Test
{
protected:
    void SetUp() override
    {
        // The module's socket has one name, in the abstract namespace. With
        // a PulseAudio of LuneOS running here it is taken, and there is
        // nothing to play the module with.
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        const size_t length = strlen(PALMAUDIO_SOCK_NAME);
        memcpy(&addr.sun_path[1], PALMAUDIO_SOCK_NAME, length);
        mModule = listenOn(addr, static_cast<socklen_t>(
            offsetof(struct sockaddr_un, sun_path) + 1 + length));
        if (mModule == -1)
            GTEST_SKIP() << "the socket '" PALMAUDIO_SOCK_NAME "' is taken: " << strerror(errno);

        gchar *dir = g_dir_make_tmp("audiod-mixer-test-XXXXXX", NULL);
        ASSERT_NE(dir, nullptr);
        mDir = dir;
        g_free(dir);
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        const std::string path = mDir + "/native";
        ASSERT_LT(path.size(), sizeof(addr.sun_path));
        memcpy(addr.sun_path, path.c_str(), path.size());
        mPulse = listenOn(addr, sizeof(addr));
        ASSERT_NE(mPulse, -1);
        // On a thread of its own: the mixer waits for PulseAudio's answer on
        // the thread the test runs on.
        mPulseThread = std::thread([this] {
            std::vector<int> held;
            while (!mStop)
            {
                struct pollfd fds = { mPulse, POLLIN, 0 };
                if (poll(&fds, 1, 20) <= 0)
                    continue;
                const int fd = ::accept(mPulse, NULL, NULL);
                if (fd == -1)
                    continue;
                ++mApiAttempts;
                // Hangs up at once, or says nothing for as long as it lives.
                if (mPulseIsSilent)
                    held.push_back(fd);
                else
                    close(fd);
            }
            for (int fd : held)
                close(fd);
        });

        // libpulse goes by these: the test's PulseAudio, and a home and a
        // runtime directory that are the test's own.
        setenv("PULSE_SERVER", ("unix:" + path).c_str(), 1);
        setenv("HOME", mDir.c_str(), 1);
        setenv("XDG_RUNTIME_DIR", mDir.c_str(), 1);
        setenv("XDG_CONFIG_HOME", mDir.c_str(), 1);
    }

    void TearDown() override
    {
        mStop = true;
        if (mPulseThread.joinable())
            mPulseThread.join();
        for (int fd : mModuleConnections)
            if (fd != -1)
                close(fd);
        if (mModule != -1)
            close(mModule);
        if (mPulse != -1)
            close(mPulse);
        if (!mDir.empty())
        {
            const std::string remove = "rm -rf '" + mDir + "'";
            if (system(remove.c_str()) != 0)
                ADD_FAILURE() << "could not remove " << mDir;
        }
    }

    // Takes what connected to the module, which keeps its connections.
    void accept()
    {
        if (mModule == -1)
            return;
        for (int fd; (fd = ::accept(mModule, NULL, NULL)) != -1;)
            mModuleConnections.push_back(fd);
    }

    // Runs the main loop for that long.
    void run(int ms)
    {
        const gint64 until = g_get_monotonic_time() + ms * 1000;
        while (g_get_monotonic_time() < until)
        {
            accept();
            if (!g_main_context_iteration(NULL, FALSE))
                g_usleep(500);
        }
        accept();
    }

    // Runs the main loop until that is true, for no longer than ms.
    template <typename Condition> bool runUntil(Condition condition, int ms)
    {
        const gint64 until = g_get_monotonic_time() + ms * 1000;
        while (!condition() && g_get_monotonic_time() < until)
            run(2);
        return condition();
    }

    size_t moduleConnections() const { return mModuleConnections.size(); }
    void moduleHangsUp(size_t index)
    {
        close(mModuleConnections[index]);
        mModuleConnections[index] = -1;
    }

    int mModule = -1;
    int mPulse = -1;
    std::string mDir;
    std::vector<int> mModuleConnections;
    std::atomic<int> mApiAttempts{0};
    std::atomic<bool> mPulseIsSilent{false};
    std::atomic<bool> mStop{false};
    std::thread mPulseThread;
    Recorder mRecorder;
};

// The bug of this series: PulseAudio's module is there, PulseAudio's API is
// not. That is one connection to the module, reported once, and kept; it
// was a new one every few milliseconds, each making the module drop the one
// before.
TEST_F(PulseMixer, ConnectsToTheModuleOnceWithTheApiOutOfReach)
{
    PulseAudioMixer mixer(&mRecorder);

    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    run(400);

    EXPECT_EQ(moduleConnections(), 1u);
    EXPECT_EQ(mRecorder.up, 1);
    EXPECT_EQ(mRecorder.down, 0);
    EXPECT_TRUE(mixer.mSocket.connected());
    EXPECT_GE(mApiAttempts, 1);
}

// Asked to connect while connected, by the timer or by anyone: nothing
// happens.
TEST_F(PulseMixer, ConnectingAgainKeepsTheConnection)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    const int fd = mixer.mSocket.fd();

    for (int i = 0; i < 5; ++i)
    {
        EXPECT_TRUE(mixer._connectSocket());
        mixer._timer();
    }
    run(200);

    EXPECT_EQ(moduleConnections(), 1u);
    EXPECT_EQ(mixer.mSocket.fd(), fd);
    EXPECT_EQ(mRecorder.up, 1);
    EXPECT_EQ(mRecorder.down, 0);
}

// PulseAudio restarted: the modules hear that it went and that it is back,
// once each, and there is one connection again.
TEST_F(PulseMixer, ConnectsAgainAfterTheModuleHungUp)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    const int fd = mixer.mSocket.fd();

    moduleHangsUp(0);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 2; }, 2000));
    run(300);

    EXPECT_EQ(mRecorder.down, 1);
    EXPECT_EQ(mRecorder.up, 2);
    EXPECT_EQ(moduleConnections(), 2u);
    EXPECT_TRUE(mixer.mSocket.connected());
    (void) fd;
}

// The module is not there for a while, as when PulseAudio takes its time
// to start: the mixer keeps trying, and connects once it is.
TEST_F(PulseMixer, KeepsTryingUntilTheModuleIsThere)
{
    // Nobody listens: take the fixture's socket away for now.
    close(mModule);
    mModule = -1;

    PulseAudioMixer mixer(&mRecorder);
    run(400);
    EXPECT_FALSE(mixer.mSocket.connected());
    EXPECT_EQ(mRecorder.up, 0);
    EXPECT_EQ(mRecorder.down, 0);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    const size_t length = strlen(PALMAUDIO_SOCK_NAME);
    memcpy(&addr.sun_path[1], PALMAUDIO_SOCK_NAME, length);
    mModule = listenOn(addr, static_cast<socklen_t>(
        offsetof(struct sockaddr_un, sun_path) + 1 + length));
    ASSERT_NE(mModule, -1);

    // The wait between two tries is 5 s at most.
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 8000));
    EXPECT_EQ(moduleConnections(), 1u);
    EXPECT_EQ(mRecorder.down, 0);
}

// A hang-up on a channel that is not the connection: that channel is
// closed and its watch told to go, and the connection is as it was. It
// took the connection down and left the channel open.
TEST_F(PulseMixer, AHangUpOnAnotherChannelLeavesTheConnection)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    const int fd = mixer.mSocket.fd();

    int pair[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    GIOChannel *stray = g_io_channel_unix_new(pair[0]);
    close(pair[1]);

    EXPECT_FALSE(mixer._pulseStatus(stray, G_IO_HUP, &mixer));
    EXPECT_FALSE(isOpen(pair[0]));
    g_io_channel_unref(stray);
    run(200);

    EXPECT_TRUE(mixer.mSocket.connected());
    EXPECT_EQ(mixer.mSocket.fd(), fd);
    EXPECT_TRUE(isOpen(fd));
    EXPECT_EQ(mRecorder.down, 0);
    EXPECT_EQ(mRecorder.up, 1);
    EXPECT_EQ(moduleConnections(), 1u);
}

// A hang-up on the connection, with nothing readable: it goes, and the
// watch with it.
TEST_F(PulseMixer, AHangUpOnTheConnectionTakesItDown)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    const int fd = mixer.mSocket.fd();

    EXPECT_FALSE(mixer._pulseStatus(mixer.mSocket.channel(), G_IO_HUP, &mixer));

    EXPECT_FALSE(mixer.mSocket.connected());
    EXPECT_FALSE(isOpen(fd));
    EXPECT_EQ(mRecorder.down, 1);
}

// Something short of a message from the module: ignored, the watch stays.
TEST_F(PulseMixer, AShortMessageLeavesTheConnection)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 2000));
    accept();
    ASSERT_EQ(moduleConnections(), 1u);

    ASSERT_EQ(send(mModuleConnections[0], "ab", 2, 0), 2);
    run(200);

    EXPECT_TRUE(mixer.mSocket.connected());
    EXPECT_EQ(mRecorder.down, 0);
}

// The connection through the API is tried again by a timer, not sooner
// than half a second after the first time and a second after that, and the
// sounds asked for in between do not each make an attempt of their own.
TEST_F(PulseMixer, TheApiConnectionIsRetriedByTheTimerAndNotByEverySound)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mApiAttempts == 1; }, 2000));
    const gint64 first = g_get_monotonic_time();

    for (int i = 0; i < 20; ++i)
        EXPECT_FALSE(mixer.playSystemSound("no-such-sound", efeedback));
    run(100);
    EXPECT_EQ(mApiAttempts, 1);

    ASSERT_TRUE(runUntil([&] { return mApiAttempts == 2; }, 3000));
    EXPECT_GE(g_get_monotonic_time() - first, 400 * 1000);

    for (int i = 0; i < 20; ++i)
        EXPECT_FALSE(mixer.playSystemSound("no-such-sound", efeedback));
    run(100);
    EXPECT_EQ(mApiAttempts, 2);

    // And again, after twice as long.
    ASSERT_TRUE(runUntil([&] { return mApiAttempts == 3; }, 4000));
    EXPECT_GE(g_get_monotonic_time() - first, 1300 * 1000);

    // All the while: one connection to the module.
    EXPECT_EQ(moduleConnections(), 1u);
    EXPECT_EQ(mRecorder.down, 0);
}

// A PulseAudio that takes the connection and then says nothing: the attempt
// is given up after 2 s. audiod's main thread stayed in it for 30 s.
TEST_F(PulseMixer, AnAttemptOnASilentPulseAudioIsGivenUp)
{
    mPulseIsSilent = true;
    const gint64 start = g_get_monotonic_time();
    PulseAudioMixer mixer(&mRecorder);

    // The first attempt is made right after the module's socket is up, and
    // this returns once it is over.
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1; }, 1000));
    const gint64 took = g_get_monotonic_time() - start;

    EXPECT_EQ(mApiAttempts.load(), 1);
    EXPECT_GE(took, (PulseAudioLink::kConnectTimeoutMs - 100) * G_GINT64_CONSTANT(1000));
    EXPECT_LT(took, (PulseAudioLink::kConnectTimeoutMs + 1500) * G_GINT64_CONSTANT(1000));
    EXPECT_TRUE(mixer.mSocket.connected());
    EXPECT_FALSE(mixer.playSystemSound("no-such-sound", efeedback));
}

// With the module gone the timer for the API stops: the two come back
// together, and the socket's timer looks at the API again.
TEST_F(PulseMixer, TheApiIsNotRetriedWhileTheModuleIsGone)
{
    PulseAudioMixer mixer(&mRecorder);
    ASSERT_TRUE(runUntil([&] { return mRecorder.up == 1 && mApiAttempts == 1; }, 2000));

    close(mModule);
    mModule = -1;
    moduleHangsUp(0);
    ASSERT_TRUE(runUntil([&] { return mRecorder.down == 1; }, 2000));
    const int attempts = mApiAttempts.load();

    run(1800);
    EXPECT_EQ(mApiAttempts.load(), attempts);
    EXPECT_FALSE(mixer.mSocket.connected());
}

// Made, used, destroyed and made again in one process, also with its
// timers pending and with the connection up: nothing of the old one fires
// into the new one, and its socket is closed.
TEST_F(PulseMixer, IsDestroyedWithTimersPendingAndMadeAgain)
{
    {
        PulseAudioMixer mixer(&mRecorder);
        // Destroyed before its first timer ran.
    }
    run(100);
    EXPECT_EQ(moduleConnections(), 0u);

    for (int round = 1; round <= 3; ++round)
    {
        {
            PulseAudioMixer mixer(&mRecorder);
            ASSERT_TRUE(runUntil([&] { return mRecorder.up == round; }, 2000));
            accept();
            ASSERT_EQ(moduleConnections(), static_cast<size_t>(round));
            // Destroyed with the connection up and the API's timer pending.
        }
        char byte;
        EXPECT_EQ(recv(mModuleConnections[round - 1], &byte, 1, 0), 0);
        run(700);
        EXPECT_EQ(moduleConnections(), static_cast<size_t>(round));
    }

    {
        // Destroyed while it waits to try the module again.
        close(mModule);
        mModule = -1;
        PulseAudioMixer mixer(&mRecorder);
        run(200);
    }
    run(300);
    EXPECT_EQ(mRecorder.up, 3);
    EXPECT_EQ(mRecorder.down, 0);
}

} // namespace
