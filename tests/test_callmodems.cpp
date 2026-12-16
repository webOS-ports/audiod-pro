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

#include <gtest/gtest.h>

#include "callModems.h"

namespace {

// The profiles PulseAudio's droid card offers on the Mi A1 (pactl list cards,
// 16 Dec 2026), in its order.
const std::vector<std::string> TISSOT = {
    "default", "voicecall", "voicecall-record", "communication", "ringtone",
    "voicecall-voice1", "voicecall-voice2", "voicecall-volte", "voicecall-qchat",
    "voicecall-vowlan", "voicecall-voicemmode1", "voicecall-voicemmode2", "off"
};

} // namespace

TEST(CallModems, SlotOfModem)
{
    EXPECT_EQ(CallModems::slotOfModem("/ril_0"), 0);
    EXPECT_EQ(CallModems::slotOfModem("/ril_1"), 1);
    EXPECT_EQ(CallModems::slotOfModem("/ril_12"), 12);
    EXPECT_EQ(CallModems::slotOfModem("/quectelqmi_0"), 0);
    EXPECT_EQ(CallModems::slotOfModem("ril_1"), 1);
    // The last component only.
    EXPECT_EQ(CallModems::slotOfModem("/a_1/b"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/hfp/org/bluez/hci0/dev_00_11_22_33_44_FF"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/ril_"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/ril"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/ril_1a"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/ril_-1"), -1);
    EXPECT_EQ(CallModems::slotOfModem("/ril_1234"), -1);
    EXPECT_EQ(CallModems::slotOfModem(""), -1);
    EXPECT_EQ(CallModems::slotOfModem("/"), -1);
}

TEST(CallModems, NoCallNoSlot)
{
    CallModems c;
    EXPECT_EQ(c.slot(), -1);
}

TEST(CallModems, FollowsTheCall)
{
    CallModems c;
    c.added("/ril_1/voicecall01", "/ril_1");
    EXPECT_EQ(c.slot(), 1);
    c.removed("/ril_1/voicecall01");
    EXPECT_EQ(c.slot(), -1);

    c.added("/ril_0/voicecall01", "/ril_0");
    EXPECT_EQ(c.slot(), 0);
}

TEST(CallModems, NewestCallWins)
{
    CallModems c;
    c.added("/ril_0/voicecall01", "/ril_0");
    c.added("/ril_1/voicecall01", "/ril_1");
    EXPECT_EQ(c.slot(), 1);
    c.removed("/ril_1/voicecall01");
    EXPECT_EQ(c.slot(), 0);
}

TEST(CallModems, SeenAgainKeepsItsPlace)
{
    // GetCalls answering after CallAdded for the same call.
    CallModems c;
    c.added("/ril_0/voicecall01", "/ril_0");
    c.added("/ril_1/voicecall01", "/ril_1");
    c.added("/ril_0/voicecall01", "/ril_0");
    EXPECT_EQ(c.slot(), 1);
}

TEST(CallModems, SecondCallOnTheSameModem)
{
    // A waiting call on the same SIM; the first one ending leaves the slot.
    CallModems c;
    c.added("/ril_1/voicecall01", "/ril_1");
    c.added("/ril_1/voicecall02", "/ril_1");
    c.removed("/ril_1/voicecall01");
    EXPECT_EQ(c.slot(), 1);
}

TEST(CallModems, UnknownRemovalIsHarmless)
{
    CallModems c;
    c.added("/ril_1/voicecall01", "/ril_1");
    c.removed("/ril_0/voicecall07");
    EXPECT_EQ(c.slot(), 1);
}

TEST(CallModems, Clear)
{
    CallModems c;
    c.added("/ril_1/voicecall01", "/ril_1");
    c.clear();
    EXPECT_EQ(c.slot(), -1);
}

TEST(CallModems, ModemWithoutSlot)
{
    CallModems c;
    c.added("/hfp/dev_x/voicecall01", "/hfp/dev_x");
    EXPECT_EQ(c.slot(), -1);
}

TEST(VoiceCallProfile, IsVoiceCallProfile)
{
    EXPECT_TRUE(isVoiceCallProfile("voicecall"));
    EXPECT_TRUE(isVoiceCallProfile("Voice Call"));
    EXPECT_TRUE(isVoiceCallProfile("voice call"));
    EXPECT_TRUE(isVoiceCallProfile("voicecall-voicemmode1"));
    EXPECT_TRUE(isVoiceCallProfile("voicecall-voicemmode2"));
    EXPECT_TRUE(isVoiceCallProfile("voicecall-record"));
    EXPECT_TRUE(isVoiceCallProfile("VOICECALL-VOLTE"));
    EXPECT_FALSE(isVoiceCallProfile("default"));
    EXPECT_FALSE(isVoiceCallProfile("communication"));
    EXPECT_FALSE(isVoiceCallProfile("voicecallx"));
    EXPECT_FALSE(isVoiceCallProfile("voicecall-"));
    EXPECT_FALSE(isVoiceCallProfile(""));
}

TEST(VoiceCallProfile, TheCallsOwnSim)
{
    EXPECT_EQ(chooseVoiceCallProfile(TISSOT, 0), "voicecall-voicemmode1");
    EXPECT_EQ(chooseVoiceCallProfile(TISSOT, 1), "voicecall-voicemmode2");
}

TEST(VoiceCallProfile, UnknownSimIsTheFirst)
{
    EXPECT_EQ(chooseVoiceCallProfile(TISSOT, -1), "voicecall-voicemmode1");
}

TEST(VoiceCallProfile, SlotWithoutItsOwnProfile)
{
    EXPECT_EQ(chooseVoiceCallProfile(TISSOT, 2), "voicecall-voicemmode1");
}

TEST(VoiceCallProfile, SingleSimCard)
{
    const std::vector<std::string> card = { "default", "voicecall", "ringtone", "off" };
    EXPECT_EQ(chooseVoiceCallProfile(card, -1), "voicecall");
    EXPECT_EQ(chooseVoiceCallProfile(card, 0), "voicecall");
    EXPECT_EQ(chooseVoiceCallProfile(card, 1), "voicecall");
}

TEST(VoiceCallProfile, CardsOwnSpelling)
{
    const std::vector<std::string> card = { "default", "Voice Call" };
    EXPECT_EQ(chooseVoiceCallProfile(card, 0), "Voice Call");
    const std::vector<std::string> modes = { "Voicecall-VoiceMMode1", "Voicecall-VoiceMMode2" };
    EXPECT_EQ(chooseVoiceCallProfile(modes, 1), "Voicecall-VoiceMMode2");
}

TEST(VoiceCallProfile, NotTheModemCard)
{
    const std::vector<std::string> usb = { "output:analog-stereo", "off" };
    EXPECT_EQ(chooseVoiceCallProfile(usb, 0), "");
    EXPECT_EQ(chooseVoiceCallProfile({}, -1), "");
}

TEST(VoiceCallProfile, NoOtherVariantIsTaken)
{
    // Only the per-SIM and the plain profiles: never VoLTE's or recording's.
    const std::vector<std::string> card = { "voicecall-record", "voicecall-volte", "voicecall" };
    EXPECT_EQ(chooseVoiceCallProfile(card, 0), "voicecall");
}
