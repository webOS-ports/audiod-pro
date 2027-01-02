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

#ifndef _BT_DEVICE_LIST_H
#define _BT_DEVICE_LIST_H

#include <string>
#include <utility>
#include <vector>

#include <pbnjson.hpp>

/*
 * What BluetoothManager takes from a device/getStatus report of
 * bluetooth2. A report is an adapter's whole device list - the paired
 * devices and, while a scan runs, every device in range, dozens of them in
 * a busy place, and it comes again for each that is found or changes.
 * Audiod only wants to know which of them it can play to.
 */
namespace BtDeviceList
{
    struct Report
    {
        //! The adapter the report is of: the reply's adapterAddress, or
        //! else that of the first headset in it; "" when neither says.
        std::string adapter;
        //! The devices with A2DP connected that are headsets to play to,
        //! as (address, adapter), each once, in the report's order.
        std::vector<std::pair<std::string, std::string>> headsets;
        //! How many devices have A2DP connected and are not: those we are
        //! the A2DP sink of (a phone playing to us) or the hands-free
        //! gateway of, and those without an address.
        unsigned int notHeadsets = 0;
    };

    //! Reads {"returnValue":true,"adapterAddress":..,"devices":[{"address":..,
    //! "adapterAddress":..,"connectedProfiles":[..],"connectedRoles":[..]},..]},
    //! leniently: a field of another type than expected counts as absent.
    Report parse(const pbnjson::JValue &reply);
}

#endif // _BT_DEVICE_LIST_H
