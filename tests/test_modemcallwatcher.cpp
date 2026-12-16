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

// ModemCallWatcher against a stand-in for oFono's Manager and its modems'
// VoiceCallManager on a private bus (a dbus-daemon of the test's own).

#include <gtest/gtest.h>

#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <gio/gio.h>

#include "modemCallWatcher.h"

namespace {

const char OFONO_XML[] =
    "<node>"
    "  <interface name='org.ofono.Manager'>"
    "    <method name='GetModems'><arg type='a(oa{sv})' direction='out'/></method>"
    "  </interface>"
    "  <interface name='org.ofono.VoiceCallManager'>"
    "    <method name='GetCalls'><arg type='a(oa{sv})' direction='out'/></method>"
    "    <signal name='CallAdded'><arg type='o'/><arg type='a{sv}'/></signal>"
    "    <signal name='CallRemoved'><arg type='o'/></signal>"
    "  </interface>"
    "</node>";

// The same daemon as test_hfpagent.cpp's, for the same reason: not
// GTestDBus. HFP_TEST_DBUS_DAEMON names another daemon binary.
class PrivateBus
{
public:
    PrivateBus()
    {
        const char *daemon = getenv("HFP_TEST_DBUS_DAEMON");
        gchar *argv[] = { const_cast<gchar*>(daemon ? daemon : "/usr/bin/dbus-daemon"),
                          const_cast<gchar*>("--session"), const_cast<gchar*>("--nofork"),
                          const_cast<gchar*>("--print-address=1"), nullptr };
        gchar *envp[] = { const_cast<gchar*>("PATH=/usr/bin:/bin"), nullptr };
        gint out = -1;
        GError *error = nullptr;
        if (!g_spawn_async_with_pipes(nullptr, argv, envp, G_SPAWN_DO_NOT_REAP_CHILD, nullptr, nullptr,
                                      &mPid, nullptr, &out, nullptr, &error))
        {
            ADD_FAILURE() << "dbus-daemon: " << (error ? error->message : "?");
            g_clear_error(&error);
            return;
        }
        char buf[512];
        size_t got = 0;
        while (got < sizeof(buf) - 1)
        {
            const ssize_t n = read(out, buf + got, 1);
            if (n <= 0 || buf[got] == '\n')
                break;
            got++;
        }
        buf[got] = '\0';
        close(out);
        mAddress = buf;
    }

    ~PrivateBus()
    {
        if (mPid > 0)
        {
            kill(mPid, SIGTERM);
            waitpid(mPid, nullptr, 0);
            g_spawn_close_pid(mPid);
        }
    }

    const std::string &address() const { return mAddress; }

private:
    GPid mPid = 0;
    std::string mAddress;
};

bool spinUntil(const std::function<bool()> &done, int ms = 2000)
{
    const gint64 end = g_get_monotonic_time() + ms * 1000;
    while (!done())
    {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(nullptr, FALSE);
        g_usleep(1000);
    }
    return true;
}

void spinFor(int ms)
{
    spinUntil([] { return false; }, ms);
}

GDBusConnection *connectTo(const std::string &address)
{
    GError *error = nullptr;
    GDBusConnection *c = g_dbus_connection_new_for_address_sync(
        address.c_str(),
        static_cast<GDBusConnectionFlags>(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                          G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, &error);
    if (error)
    {
        ADD_FAILURE() << error->message;
        g_error_free(error);
    }
    return c;
}

GVariant *noProperties()
{
    return g_variant_new_array(G_VARIANT_TYPE("{sv}"), nullptr, 0);
}

// What oFono does on the bus, as much of it as ModemCallWatcher uses.
class FakeOfono
{
public:
    explicit FakeOfono(const std::string &address) : mBus(connectTo(address))
    {
        mInfo = g_dbus_node_info_new_for_xml(OFONO_XML, nullptr);
        mManagerId = g_dbus_connection_register_object(mBus, "/", mInfo->interfaces[0], &vtable(),
                                                       this, nullptr, nullptr);
    }

    ~FakeOfono()
    {
        for (auto &m : mModemIds)
            g_dbus_connection_unregister_object(mBus, m.second);
        g_dbus_connection_unregister_object(mBus, mManagerId);
        g_dbus_node_info_unref(mInfo);
        g_object_unref(mBus);
    }

    void own() { nameCall("RequestName", g_variant_new("(su)", "org.ofono", 0u)); }
    void disown() { nameCall("ReleaseName", g_variant_new("(s)", "org.ofono")); }

    // A modem; withVoice: it has a VoiceCallManager (else GetCalls fails,
    // as oFono's does for a modem without the interface).
    void addModem(const std::string &modem, bool withVoice = true)
    {
        mModems[modem];
        if (withVoice)
            mModemIds[modem] = g_dbus_connection_register_object(mBus, modem.c_str(),
                                                                 mInfo->interfaces[1], &vtable(),
                                                                 this, nullptr, nullptr);
    }

    // A call on modem; signal: oFono's CallAdded, or only there for GetCalls.
    void addCall(const std::string &modem, const std::string &call, bool signal = true)
    {
        mModems[modem].push_back(call);
        if (signal)
            g_dbus_connection_emit_signal(mBus, nullptr, modem.c_str(), "org.ofono.VoiceCallManager",
                                          "CallAdded",
                                          g_variant_new("(o@a{sv})", call.c_str(), noProperties()),
                                          nullptr);
    }

    void removeCall(const std::string &modem, const std::string &call)
    {
        auto &calls = mModems[modem];
        for (auto it = calls.begin(); it != calls.end(); ++it)
            if (*it == call)
            {
                calls.erase(it);
                break;
            }
        g_dbus_connection_emit_signal(mBus, nullptr, modem.c_str(), "org.ofono.VoiceCallManager",
                                      "CallRemoved", g_variant_new("(o)", call.c_str()), nullptr);
    }

    // Sent with a signature other than oFono's.
    void badSignal(const std::string &modem)
    {
        g_dbus_connection_emit_signal(mBus, nullptr, modem.c_str(), "org.ofono.VoiceCallManager",
                                      "CallAdded", g_variant_new("(s)", "x"), nullptr);
    }

    // Holds the GetCalls answers back until release().
    bool mHoldGetCalls = false;
    void release()
    {
        for (auto &h : mHeld)
            answerGetCalls(h.first, h.second);
        mHeld.clear();
    }

    GDBusConnection *mBus;
    int mGetModems = 0;

private:
    static const GDBusInterfaceVTable &vtable()
    {
        static const GDBusInterfaceVTable v = { &FakeOfono::methodCall, nullptr, nullptr, { nullptr } };
        return v;
    }

    void nameCall(const char *method, GVariant *args)
    {
        GVariant *r = g_dbus_connection_call_sync(mBus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", method, args, nullptr,
                                                  G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr);
        ASSERT_NE(r, nullptr);
        g_variant_unref(r);
    }

    void answerGetCalls(const std::string &modem, GDBusMethodInvocation *inv)
    {
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE("a(oa{sv})"));
        for (const std::string &call : mModems[modem])
            g_variant_builder_add(&b, "(o@a{sv})", call.c_str(), noProperties());
        g_dbus_method_invocation_return_value(inv, g_variant_new("(a(oa{sv}))", &b));
    }

    static void methodCall(GDBusConnection *, const gchar *, const gchar *path, const gchar *,
                           const gchar *method, GVariant *, GDBusMethodInvocation *inv, gpointer data)
    {
        FakeOfono *self = static_cast<FakeOfono*>(data);
        if (g_strcmp0(method, "GetModems") == 0)
        {
            self->mGetModems++;
            GVariantBuilder b;
            g_variant_builder_init(&b, G_VARIANT_TYPE("a(oa{sv})"));
            for (auto &m : self->mModems)
                g_variant_builder_add(&b, "(o@a{sv})", m.first.c_str(), noProperties());
            g_dbus_method_invocation_return_value(inv, g_variant_new("(a(oa{sv}))", &b));
        }
        else if (g_strcmp0(method, "GetCalls") == 0)
        {
            if (self->mHoldGetCalls)
                self->mHeld.emplace_back(path, inv);
            else
                self->answerGetCalls(path, inv);
        }
    }

    GDBusNodeInfo *mInfo = nullptr;
    guint mManagerId = 0;
    std::map<std::string, guint> mModemIds;
    std::map<std::string, std::vector<std::string>> mModems;
    std::vector<std::pair<std::string, GDBusMethodInvocation*>> mHeld;
};

class ModemCallWatcherTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_FALSE(mBus.address().empty());
        mOfono.reset(new FakeOfono(mBus.address()));
        mClient = connectTo(mBus.address());
        ASSERT_NE(mClient, nullptr);
        mWatcher.reset(new ModemCallWatcher([this] { mChanges.push_back(mWatcher->slot()); },
                                            [this](bool error, const std::string &message) {
                                                if (error)
                                                    mErrors.push_back(message);
                                            }));
    }

    void TearDown() override
    {
        mWatcher.reset();
        mOfono.reset();
        if (mClient)
            g_object_unref(mClient);
        spinFor(20);
    }

    bool startAndSettle()
    {
        const bool ok = mWatcher->start(mClient);
        spinFor(100);
        return ok;
    }

    PrivateBus mBus;
    std::unique_ptr<FakeOfono> mOfono;
    GDBusConnection *mClient = nullptr;
    std::unique_ptr<ModemCallWatcher> mWatcher;
    std::vector<int> mChanges;
    std::vector<std::string> mErrors;
};

} // namespace

TEST_F(ModemCallWatcherTest, NoOfonoNoSlot)
{
    ASSERT_TRUE(startAndSettle());
    EXPECT_EQ(mWatcher->slot(), -1);
    EXPECT_TRUE(mChanges.empty());
}

TEST_F(ModemCallWatcherTest, FollowsCallsOnEitherSim)
{
    mOfono->addModem("/ril_0");
    mOfono->addModem("/ril_1");
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    EXPECT_EQ(mWatcher->slot(), -1);

    mOfono->addCall("/ril_1", "/ril_1/voicecall01");
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));
    mOfono->removeCall("/ril_1", "/ril_1/voicecall01");
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == -1; }));

    mOfono->addCall("/ril_0", "/ril_0/voicecall01");
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 0; }));

    EXPECT_EQ(mChanges, (std::vector<int>{ 1, -1, 0 }));
    EXPECT_TRUE(mErrors.empty());
}

TEST_F(ModemCallWatcherTest, CallInProgressAtStart)
{
    // audiod restarted during a call on the second SIM.
    mOfono->addModem("/ril_0");
    mOfono->addModem("/ril_1");
    mOfono->addCall("/ril_1", "/ril_1/voicecall03", false);
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));
    EXPECT_EQ(mChanges, (std::vector<int>{ 1 }));
}

TEST_F(ModemCallWatcherTest, ModemWithoutVoiceIsSkipped)
{
    mOfono->addModem("/ril_0", false);
    mOfono->addModem("/ril_1");
    mOfono->addCall("/ril_1", "/ril_1/voicecall01", false);
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));
    EXPECT_TRUE(mErrors.empty());
}

TEST_F(ModemCallWatcherTest, OfonoGoingAwayEndsTheCall)
{
    mOfono->addModem("/ril_1");
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    mOfono->addCall("/ril_1", "/ril_1/voicecall01");
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));

    mOfono->disown();
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == -1; }));
    EXPECT_EQ(mChanges, (std::vector<int>{ 1, -1 }));

    // And coming back with the call still there finds it again.
    mOfono->own();
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));
}

TEST_F(ModemCallWatcherTest, StaleAnswerFromAnOfonoThatWent)
{
    mOfono->addModem("/ril_1");
    mOfono->addCall("/ril_1", "/ril_1/voicecall01", false);
    mOfono->mHoldGetCalls = true;
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    ASSERT_TRUE(spinUntil([&] { return mOfono->mGetModems == 1; }));

    mOfono->disown();
    spinFor(100);
    mOfono->release();      // answers for the oFono that is gone
    spinFor(100);
    EXPECT_EQ(mWatcher->slot(), -1);
    EXPECT_TRUE(mChanges.empty());
}

TEST_F(ModemCallWatcherTest, BadSignalIsIgnored)
{
    mOfono->addModem("/ril_1");
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    mOfono->badSignal("/ril_1");
    spinFor(100);
    EXPECT_EQ(mWatcher->slot(), -1);
    EXPECT_TRUE(mChanges.empty());
}

TEST_F(ModemCallWatcherTest, StopForgetsAndStaysQuiet)
{
    mOfono->addModem("/ril_1");
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    mOfono->addCall("/ril_1", "/ril_1/voicecall01");
    ASSERT_TRUE(spinUntil([&] { return mWatcher->slot() == 1; }));

    mWatcher->stop();
    EXPECT_EQ(mWatcher->slot(), -1);
    mOfono->addCall("/ril_1", "/ril_1/voicecall02");
    spinFor(100);
    EXPECT_EQ(mChanges, (std::vector<int>{ 1 }));
}

TEST_F(ModemCallWatcherTest, StopWithAnswersPending)
{
    // Destroyed while GetCalls is unanswered: the answer must not reach it.
    mOfono->addModem("/ril_1");
    mOfono->addCall("/ril_1", "/ril_1/voicecall01", false);
    mOfono->mHoldGetCalls = true;
    mOfono->own();
    ASSERT_TRUE(startAndSettle());
    mWatcher.reset();
    mOfono->release();
    spinFor(100);
    SUCCEED();
}

TEST_F(ModemCallWatcherTest, StartTwiceIsOnce)
{
    mOfono->addModem("/ril_1");
    mOfono->own();
    ASSERT_TRUE(mWatcher->start(mClient));
    ASSERT_TRUE(mWatcher->start(mClient));
    spinFor(100);
    EXPECT_EQ(mOfono->mGetModems, 1);
}
