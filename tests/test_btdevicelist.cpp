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

#include <cstdio>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <pbnjson.hpp>

#include "btDeviceList.h"
#include "btState.h"

namespace {

using Devices = std::vector<std::pair<std::string, std::string>>;

const std::string kAdapter = "00:00:46:01:2a:a1";
const std::string kOther = "00:00:46:01:2a:b2";
const std::string kHeadset = "74:1a:e0:20:8f:18";
const std::string kSpeaker = "aa:bb:cc:dd:ee:02";
const std::string kPhone = "aa:bb:cc:dd:ee:03";

// One device of a device/getStatus report, as bluetooth2 writes it (the
// fields audiod does not read are there too, a few of them).
std::string device(const std::string &address, const std::string &profiles = "",
                   const std::string &roles = "", const std::string &adapter = kAdapter)
{
    return "{\"name\":\"\",\"address\":\"" + address + "\",\"typeOfDevice\":\"ble\","
           "\"classOfDevice\":0,\"paired\":false,\"rssi\":-90,"
           "\"manufacturerData\":{\"companyId\":[76,0],\"data\":[18,2,0,3]},"
           "\"serviceClasses\":[],\"scanRecord\":[2,1,6],"
           "\"connectedProfiles\":[" + profiles + "],\"connectedRoles\":[" + roles + "]" +
           (adapter.empty() ? "" : ",\"adapterAddress\":\"" + adapter + "\"") + "}";
}

std::string report(const std::vector<std::string> &devices, const std::string &adapter = kAdapter)
{
    std::string list;
    for (const std::string &one : devices)
        list += (list.empty() ? "" : ",") + one;
    return "{\"returnValue\":true,\"subscribed\":true," +
           (adapter.empty() ? "" : "\"adapterAddress\":\"" + adapter + "\",") +
           "\"devices\":[" + list + "]}";
}

BtDeviceList::Report parse(const std::string &json)
{
    return BtDeviceList::parse(pbnjson::JDomParser::fromString(json));
}

// A device a scan found by its address only, as there are dozens of where
// many people are.
std::string found(int n)
{
    char address[18];
    snprintf(address, sizeof(address), "5a:00:00:00:%02x:%02x", (n >> 8) & 0xff, n & 0xff);
    return device(address);
}

TEST(BtDeviceList, AScanReportWithoutAHeadsetHasNone)
{
    std::vector<std::string> devices;
    for (int n = 0; n < 60; n++)
        devices.push_back(found(n));
    const BtDeviceList::Report r = parse(report(devices));
    EXPECT_EQ(r.adapter, kAdapter);
    EXPECT_TRUE(r.headsets.empty());
    EXPECT_EQ(r.notHeadsets, 0u);
}

TEST(BtDeviceList, AHeadsetWithA2dpIsOneAmongTheDevicesOfAScan)
{
    std::vector<std::string> devices;
    for (int n = 0; n < 30; n++)
        devices.push_back(found(n));
    devices.push_back(device(kHeadset, "\"hfp\",\"a2dp\",\"avrcp\"", "\"HFP_HF\",\"A2DP_SINK\""));
    for (int n = 30; n < 60; n++)
        devices.push_back(found(n));
    const BtDeviceList::Report r = parse(report(devices));
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kAdapter}}));
    EXPECT_EQ(r.notHeadsets, 0u);
}

// Connected, but not with A2DP: a keyboard, a watch, a headset whose
// A2DP has not come yet.
TEST(BtDeviceList, ADeviceConnectedWithoutA2dpIsNotAHeadset)
{
    const BtDeviceList::Report r = parse(report({device(kHeadset, "\"hfp\"", "\"HFP_HF\""),
                                                 device(kSpeaker, "\"hid\",\"gatt\"")}));
    EXPECT_TRUE(r.headsets.empty());
    EXPECT_EQ(r.notHeadsets, 0u);
}

// A phone playing to us, or one we are the hands-free unit of, has A2DP
// connected and is nothing to play to.
TEST(BtDeviceList, AnA2dpSourceOrAHandsFreeGatewayIsNotAHeadset)
{
    const BtDeviceList::Report r = parse(report({
        device(kPhone, "\"a2dp\"", "\"A2DP_SRC\""),
        device(kSpeaker, "\"a2dp\",\"hfp\"", "\"A2DP_SINK\",\"HFP_AG\""),
        device(kHeadset, "\"a2dp\"", "\"A2DP_SINK\"")}));
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kAdapter}}));
    EXPECT_EQ(r.notHeadsets, 2u);
}

TEST(BtDeviceList, ADeviceWithoutAnAddressIsNotAHeadset)
{
    const BtDeviceList::Report r = parse(report({
        "{\"connectedProfiles\":[\"a2dp\"],\"connectedRoles\":[]}",
        "{\"address\":7,\"connectedProfiles\":[\"a2dp\"]}",
        device("", "\"a2dp\"")}));
    EXPECT_TRUE(r.headsets.empty());
    EXPECT_EQ(r.notHeadsets, 3u);
}

// Older bluetooth2 wrote no roles: a device with A2DP is a headset then.
TEST(BtDeviceList, WithoutRolesADeviceWithA2dpIsAHeadset)
{
    const BtDeviceList::Report r = parse(report({
        "{\"address\":\"" + kHeadset + "\",\"connectedProfiles\":[\"a2dp\"]}"}));
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kAdapter}}));
}

TEST(BtDeviceList, TheAdapterIsTheDevicesOwnOrElseTheReports)
{
    BtDeviceList::Report r = parse(report({device(kHeadset, "\"a2dp\"", "", kOther),
                                           device(kSpeaker, "\"a2dp\"", "", "")}));
    EXPECT_EQ(r.adapter, kAdapter);
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kOther}, {kSpeaker, kAdapter}}));

    // a report that does not name its adapter is of its first headset's
    r = parse(report({found(1), device(kHeadset, "\"a2dp\"", "", kOther),
                      device(kSpeaker, "\"a2dp\"", "", "")}, ""));
    EXPECT_EQ(r.adapter, kOther);
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kOther}, {kSpeaker, kOther}}));

    r = parse(report({device(kHeadset, "\"a2dp\"", "", "")}, ""));
    EXPECT_EQ(r.adapter, "");
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, ""}}));
}

TEST(BtDeviceList, AHeadsetListedTwiceIsThereOnce)
{
    const BtDeviceList::Report r = parse(report({device(kHeadset, "\"a2dp\""),
                                                 device(kHeadset, "\"a2dp\"", "", kOther)}));
    EXPECT_EQ(r.headsets, (Devices{{kHeadset, kAdapter}}));
}

// Whatever comes instead of a report is read as one without headsets.
TEST(BtDeviceList, WhatIsNotAReportHasNoHeadsets)
{
    for (const char *json : {"", "[]", "7", "null", "{}", "{\"devices\":7}",
                             "{\"devices\":{\"address\":\"x\"}}",
                             "{\"adapterAddress\":7,\"devices\":[7,\"x\",null,[],{}]}",
                             "{\"devices\":[{\"address\":\"x\",\"connectedProfiles\":\"a2dp\"}]}",
                             "{\"devices\":[{\"address\":\"x\",\"connectedProfiles\":[7,null,{}]}]}"})
    {
        const BtDeviceList::Report r = parse(json);
        EXPECT_TRUE(r.headsets.empty()) << json;
        EXPECT_EQ(r.adapter, "") << json;
        EXPECT_EQ(r.notHeadsets, 0u) << json;
    }
    // roles of another type than a list of names are no roles
    const BtDeviceList::Report r = parse(
        "{\"devices\":[{\"address\":\"x\",\"connectedProfiles\":[\"a2dp\"],\"connectedRoles\":[7,\"A2DP_SINK\"]},"
        "{\"address\":\"y\",\"connectedProfiles\":[\"a2dp\"],\"connectedRoles\":\"A2DP_SRC\"}]}");
    EXPECT_EQ(r.headsets, (Devices{{"x", ""}, {"y", ""}}));
}

// What fills the log and keeps PulseAudio busy when each report is acted
// on: a scan sends the whole list again for every device it finds, and the
// headset that is connected is in each of them.
TEST(BtDeviceList, AScanWithAHeadsetConnectedIsNewsOnce)
{
    BtState state;
    std::vector<std::string> devices{device(kHeadset, "\"a2dp\"", "\"A2DP_SINK\"")};
    int news = 0;
    for (int n = 0; n < 60; n++)
    {
        devices.push_back(found(n));
        const BtDeviceList::Report r = parse(report(devices));
        for (const auto &headset : state.came(r.headsets))
        {
            news++;
            EXPECT_TRUE(state.connect(headset.first, headset.second));
        }
        std::set<std::string> reported;
        for (const auto &headset : r.headsets)
            reported.insert(headset.first);
        EXPECT_TRUE(state.gone(r.adapter, reported).empty());
    }
    EXPECT_EQ(news, 1);

    // the headset went, in the middle of the scan
    devices[0] = device(kHeadset);
    const BtDeviceList::Report r = parse(report(devices));
    EXPECT_TRUE(state.came(r.headsets).empty());
    EXPECT_EQ(state.gone(r.adapter, {}), std::vector<std::string>{kHeadset});
}

TEST(BtState, OnlyWhatIsNotConnectedYetCame)
{
    BtState state;
    EXPECT_TRUE(state.came({}).empty());
    EXPECT_EQ(state.came({{kHeadset, kAdapter}, {kSpeaker, kOther}}),
              (Devices{{kHeadset, kAdapter}, {kSpeaker, kOther}}));
    state.connect(kHeadset, kAdapter);
    EXPECT_EQ(state.came({{kHeadset, kAdapter}, {kSpeaker, kOther}}), (Devices{{kSpeaker, kOther}}));
    state.connect(kSpeaker, kOther);
    EXPECT_TRUE(state.came({{kHeadset, kAdapter}, {kSpeaker, kOther}}).empty());
    // gone and back is news again
    state.disconnect(kHeadset);
    EXPECT_EQ(state.came({{kHeadset, kAdapter}, {kSpeaker, kOther}}), (Devices{{kHeadset, kAdapter}}));
}

TEST(BtState, WhatCameIsThereOnceAndHasAnAddress)
{
    BtState state;
    EXPECT_EQ(state.came({{kHeadset, kAdapter}, {"", kAdapter}, {kHeadset, kOther}}),
              (Devices{{kHeadset, kAdapter}}));
}

} // namespace
