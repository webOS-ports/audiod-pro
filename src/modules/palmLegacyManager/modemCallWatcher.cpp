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

#include "modemCallWatcher.h"

#include <new>

namespace {

const char OFONO_SERVICE[] = "org.ofono";
const char MANAGER_IFACE[] = "org.ofono.Manager";
const char VOICECALL_MANAGER_IFACE[] = "org.ofono.VoiceCallManager";

bool cancelled(const GError *error)
{
    return error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
}

} // namespace

/* What a GetModems or GetCalls call carries to its answer: which watcher,
 * for which appearance of oFono, and for GetCalls the modem asked. */
struct ModemCallWatcher::Pending
{
    ModemCallWatcher *self;
    unsigned generation;
    std::string modem;
};

ModemCallWatcher::ModemCallWatcher(std::function<void()> changed, Log log)
    : mChanged(std::move(changed)), mLog(std::move(log))
{
}

ModemCallWatcher::~ModemCallWatcher()
{
    stop();
}

void ModemCallWatcher::log(bool error, const std::string &message) const
{
    if (mLog)
        mLog(error, message);
}

bool ModemCallWatcher::start(GDBusConnection *bus)
{
    if (mCancel)
        return true;    /* already started */

    mContext = g_main_context_ref_thread_default();
    mCancel = g_cancellable_new();

    if (bus)
    {
        attach(bus);
        return true;
    }

    g_bus_get(G_BUS_TYPE_SYSTEM, mCancel, &ModemCallWatcher::busReady, this);
    return true;
}

void ModemCallWatcher::busReady(GObject *, GAsyncResult *res, gpointer data)
{
    GError *error = nullptr;
    GDBusConnection *bus = g_bus_get_finish(res, &error);

    if (cancelled(error))
    {
        g_error_free(error);
        return;     /* stopped; data may be gone */
    }

    ModemCallWatcher *self = static_cast<ModemCallWatcher*>(data);
    if (!bus)
    {
        self->log(true, std::string("Modem call watcher: no system bus: ") +
                        (error ? error->message : "unknown error"));
        g_clear_error(&error);
        return;
    }

    self->attach(bus);
    g_object_unref(bus);
}

void ModemCallWatcher::attach(GDBusConnection *bus)
{
    mBus = G_DBUS_CONNECTION(g_object_ref(bus));

    /* Before asking for the calls, so one that comes in between is not
     * missed; one reported twice is harmless. Any object path: the signals
     * come from each modem. */
    mAddedSub = g_dbus_connection_signal_subscribe(mBus, OFONO_SERVICE, VOICECALL_MANAGER_IFACE,
                                                   "CallAdded", nullptr, nullptr,
                                                   G_DBUS_SIGNAL_FLAGS_NONE,
                                                   &ModemCallWatcher::callSignal, this, nullptr);
    mRemovedSub = g_dbus_connection_signal_subscribe(mBus, OFONO_SERVICE, VOICECALL_MANAGER_IFACE,
                                                     "CallRemoved", nullptr, nullptr,
                                                     G_DBUS_SIGNAL_FLAGS_NONE,
                                                     &ModemCallWatcher::callSignal, this, nullptr);

    mWatch = g_bus_watch_name_on_connection(mBus, OFONO_SERVICE, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                            &ModemCallWatcher::nameAppeared,
                                            &ModemCallWatcher::nameVanished, this, nullptr);
}

void ModemCallWatcher::stop()
{
    if (mCancel)
    {
        g_cancellable_cancel(mCancel);
        g_clear_object(&mCancel);
    }

    if (mBus)
    {
        if (mWatch)
            g_bus_unwatch_name(mWatch);
        if (mAddedSub)
            g_dbus_connection_signal_unsubscribe(mBus, mAddedSub);
        if (mRemovedSub)
            g_dbus_connection_signal_unsubscribe(mBus, mRemovedSub);
        g_clear_object(&mBus);
    }
    mWatch = mAddedSub = mRemovedSub = 0;
    mOfonoPresent = false;
    mGeneration++;
    mCalls.clear();     /* no listener call: the owner is stopping it */

    if (mContext)
    {
        g_main_context_unref(mContext);
        mContext = nullptr;
    }
}

void ModemCallWatcher::update(const std::function<void()> &change)
{
    const int before = mCalls.slot();
    change();
    if (mCalls.slot() != before && mChanged)
        mChanged();
}

void ModemCallWatcher::nameAppeared(GDBusConnection *, const gchar *, const gchar *, gpointer data)
{
    static_cast<ModemCallWatcher*>(data)->ofonoAppeared();
}

void ModemCallWatcher::nameVanished(GDBusConnection *, const gchar *, gpointer data)
{
    static_cast<ModemCallWatcher*>(data)->ofonoVanished();
}

void ModemCallWatcher::ofonoAppeared()
{
    if (mOfonoPresent)
        ofonoVanished();    /* a new oFono: the old one's calls are gone */

    mOfonoPresent = true;
    mGeneration++;

    Pending *p = new(std::nothrow) Pending{this, mGeneration, std::string()};
    if (!p)
        return;
    g_dbus_connection_call(mBus, OFONO_SERVICE, "/", MANAGER_IFACE, "GetModems", nullptr,
                           G_VARIANT_TYPE("(a(oa{sv}))"), G_DBUS_CALL_FLAGS_NONE, -1, mCancel,
                           &ModemCallWatcher::getModemsDone, p);
}

void ModemCallWatcher::ofonoVanished()
{
    if (!mOfonoPresent)
        return;

    mOfonoPresent = false;
    mGeneration++;
    update([this] { mCalls.clear(); });
}

void ModemCallWatcher::getModemsDone(GObject *source, GAsyncResult *res, gpointer data)
{
    Pending *p = static_cast<Pending*>(data);
    GError *error = nullptr;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &error);

    if (cancelled(error) || (!error && p->generation != p->self->mGeneration))
    {
        /* Stopped (p->self may be gone), or an oFono that has gone since. */
        g_clear_error(&error);
        if (reply)
            g_variant_unref(reply);
        delete p;
        return;
    }

    ModemCallWatcher *self = p->self;
    if (!reply)
    {
        if (p->generation == self->mGeneration)
            self->log(true, std::string("Modem call watcher: GetModems failed: ") +
                            (error ? error->message : "unknown error"));
        g_clear_error(&error);
        delete p;
        return;
    }

    GVariantIter *modems = nullptr;
    g_variant_get(reply, "(a(oa{sv}))", &modems);
    const gchar *modem = nullptr;
    GVariant *props = nullptr;
    while (g_variant_iter_next(modems, "(&o@a{sv})", &modem, &props))
    {
        Pending *q = new(std::nothrow) Pending{self, p->generation, modem};
        if (q)
            /* A modem without voice calls answers with an error: ignored. */
            g_dbus_connection_call(self->mBus, OFONO_SERVICE, modem, VOICECALL_MANAGER_IFACE,
                                   "GetCalls", nullptr, G_VARIANT_TYPE("(a(oa{sv}))"),
                                   G_DBUS_CALL_FLAGS_NONE, -1, self->mCancel,
                                   &ModemCallWatcher::getCallsDone, q);
        g_variant_unref(props);
    }
    g_variant_iter_free(modems);
    g_variant_unref(reply);
    delete p;
}

void ModemCallWatcher::getCallsDone(GObject *source, GAsyncResult *res, gpointer data)
{
    Pending *p = static_cast<Pending*>(data);
    GError *error = nullptr;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &error);

    if (!cancelled(error) && reply && p->generation == p->self->mGeneration)
    {
        GVariant *calls = g_variant_get_child_value(reply, 0);
        p->self->addCalls(p->modem, calls);
        g_variant_unref(calls);
    }

    g_clear_error(&error);
    if (reply)
        g_variant_unref(reply);
    delete p;
}

void ModemCallWatcher::addCalls(const std::string &modem, GVariant *calls)
{
    update([&] {
        GVariantIter iter;
        g_variant_iter_init(&iter, calls);
        const gchar *call = nullptr;
        GVariant *props = nullptr;
        while (g_variant_iter_next(&iter, "(&o@a{sv})", &call, &props))
        {
            mCalls.added(call, modem);
            g_variant_unref(props);
        }
    });
}

void ModemCallWatcher::callSignal(GDBusConnection *, const gchar *, const gchar *path,
                                  const gchar *, const gchar *signal, GVariant *params,
                                  gpointer data)
{
    ModemCallWatcher *self = static_cast<ModemCallWatcher*>(data);
    const std::string modem = path ? path : "";
    const gchar *call = nullptr;

    if (g_strcmp0(signal, "CallAdded") == 0 &&
        g_variant_is_of_type(params, G_VARIANT_TYPE("(oa{sv})")))
    {
        g_variant_get(params, "(&o@a{sv})", &call, nullptr);
        const std::string c = call;
        self->update([&] { self->mCalls.added(c, modem); });
    }
    else if (g_strcmp0(signal, "CallRemoved") == 0 &&
             g_variant_is_of_type(params, G_VARIANT_TYPE("(o)")))
    {
        g_variant_get(params, "(&o)", &call);
        const std::string c = call;
        self->update([&] { self->mCalls.removed(c); });
    }
}
