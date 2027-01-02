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

#include "btDeviceList.h"

#include <set>

namespace
{
    //! A string of an object (which the caller has seen that it is).
    std::string text(const pbnjson::JValue &object, const char *name)
    {
        const pbnjson::JValue value = object[name];
        return value.isString() ? value.asString() : std::string();
    }

    bool holds(const pbnjson::JValue &array, const char *one, const char *other = nullptr)
    {
        for (int i = 0; array.isArray() && i < array.arraySize(); i++)
        {
            const pbnjson::JValue item = array[i];
            if (!item.isString())
                continue;
            const std::string value = item.asString();
            if (value == one || (other && value == other))
                return true;
        }
        return false;
    }
}

BtDeviceList::Report BtDeviceList::parse(const pbnjson::JValue &reply)
{
    Report report;
    if (!reply.isObject())
        return report;
    report.adapter = text(reply, "adapterAddress");

    std::set<std::string> seen;
    const pbnjson::JValue devices = reply["devices"];
    for (int i = 0; devices.isArray() && i < devices.arraySize(); i++)
    {
        const pbnjson::JValue device = devices[i];
        if (!device.isObject() || !holds(device["connectedProfiles"], "a2dp"))
            continue;

        /* A device we are the A2DP sink of (a phone playing to us), or
         * the hands-free gateway, is not a headset to play to. */
        const std::string address = text(device, "address");
        if (address.empty() || holds(device["connectedRoles"], "A2DP_SRC", "HFP_AG"))
        {
            report.notHeadsets++;
            continue;
        }
        if (!seen.insert(address).second)
            continue;

        std::string adapter = text(device, "adapterAddress");
        if (adapter.empty())
            adapter = report.adapter;
        if (report.adapter.empty())
            report.adapter = adapter;
        report.headsets.emplace_back(address, adapter);
    }
    return report;
}
