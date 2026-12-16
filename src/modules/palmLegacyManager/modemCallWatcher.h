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

#ifndef _MODEM_CALL_WATCHER_H
#define _MODEM_CALL_WATCHER_H

#include <functional>
#include <string>

#include <gio/gio.h>

#include "callModems.h"

/*
 * Follows oFono's voice calls on the system bus, to know which modem (SIM
 * slot) the cellular call is on; see CallModems.
 *
 * The phone app tells audiod that a cellular call is in progress, not on
 * which SIM. This listens to every modem's org.ofono.VoiceCallManager
 * (CallAdded, CallRemoved) and, whenever oFono (re)appears, asks each modem
 * of org.ofono.Manager for its calls, so a call already in progress when
 * audiod starts is known too.
 *
 * Everything runs on the GLib main context that was the thread default when
 * start() was called (audiod's main loop); changed() is called from there,
 * whenever slot() has changed.
 */
class ModemCallWatcher
{
public:
    typedef std::function<void(bool error, const std::string &message)> Log;

    ModemCallWatcher(std::function<void()> changed, Log log);
    ~ModemCallWatcher();

    ModemCallWatcher(const ModemCallWatcher &) = delete;
    ModemCallWatcher &operator=(const ModemCallWatcher &) = delete;

    //! Follow oFono on bus, or on the system bus when bus is null (connected
    //! asynchronously then). False if that could not even be started.
    bool start(GDBusConnection *bus = nullptr);
    //! Stop following oFono; slot() is -1 afterwards.
    void stop();

    //! See CallModems::slot().
    int slot() const { return mCalls.slot(); }

private:
    struct Pending;

    void attach(GDBusConnection *bus);
    void ofonoAppeared();
    void ofonoVanished();
    void update(const std::function<void()> &change);
    void addCalls(const std::string &modem, GVariant *calls);
    void log(bool error, const std::string &message) const;

    static void busReady(GObject *source, GAsyncResult *res, gpointer data);
    static void nameAppeared(GDBusConnection *c, const gchar *name, const gchar *owner, gpointer data);
    static void nameVanished(GDBusConnection *c, const gchar *name, gpointer data);
    static void callSignal(GDBusConnection *c, const gchar *sender, const gchar *path,
                           const gchar *iface, const gchar *signal, GVariant *params, gpointer data);
    static void getModemsDone(GObject *source, GAsyncResult *res, gpointer data);
    static void getCallsDone(GObject *source, GAsyncResult *res, gpointer data);

    std::function<void()> mChanged;
    Log mLog;

    CallModems mCalls;

    GMainContext *mContext = nullptr;
    GCancellable *mCancel = nullptr;
    GDBusConnection *mBus = nullptr;
    guint mWatch = 0;
    guint mAddedSub = 0;
    guint mRemovedSub = 0;
    //! Which appearance of oFono a GetModems/GetCalls answer belongs to: one
    //! for an oFono that has gone since is dropped.
    unsigned mGeneration = 0;
    bool mOfonoPresent = false;
};

#endif // _MODEM_CALL_WATCHER_H
