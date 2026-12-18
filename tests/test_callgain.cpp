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

#include <optional>
#include <string>

#include "callGain.h"

// The call volume on the earpiece through the codec's own gain: which value
// a level is, when it is written, and putting it back after the audio HAL
// wrote its own.

namespace {

// A Zinwa Q25: mt6358's "Handset Volume", 0 the loudest, 18 where the HAL's
// quietest level is, 31 off.
CallGain::Config q25() { return {"hw:0", "Handset Volume", 0, 18}; }

}

TEST(CallGain, TheLevelsAreSpreadFromQuietestToLoudest)
{
    EXPECT_EQ(CallGain::value(q25(), 100), 0);
    EXPECT_EQ(CallGain::value(q25(), 80), 4);
    EXPECT_EQ(CallGain::value(q25(), 60), 7);   // the HAL's loudest
    EXPECT_EQ(CallGain::value(q25(), 40), 11);
    EXPECT_EQ(CallGain::value(q25(), 20), 14);
    EXPECT_EQ(CallGain::value(q25(), 0), 18);
}

TEST(CallGain, AControlThatCountsUpIsSpreadTheOtherWay)
{
    const CallGain::Config up{"hw:0", "Earpiece Volume", 10, 2};
    EXPECT_EQ(CallGain::value(up, 100), 10);
    EXPECT_EQ(CallGain::value(up, 60), 7);      // 6.8
    EXPECT_EQ(CallGain::value(up, 40), 5);      // 5.2
    EXPECT_EQ(CallGain::value(up, 0), 2);
}

TEST(CallGain, AVolumeBetweenLevelsIsItsLevels)
{
    EXPECT_EQ(CallGain::value(q25(), 95), CallGain::value(q25(), 100));
    EXPECT_EQ(CallGain::value(q25(), 250), 0);
    EXPECT_EQ(CallGain::value(q25(), -3), 18);
}

TEST(CallGain, EveryLevelIsLouderThanTheOneBelow)
{
    for (int volume = 20; volume <= 100; volume += 20)
        EXPECT_LT(CallGain::value(q25(), volume), CallGain::value(q25(), volume - 20)) << volume;
}

TEST(CallGain, AConfigIsCheckedAgainstTheControl)
{
    std::string why;
    EXPECT_TRUE(CallGain::usable(q25(), 0, 31, why));
    EXPECT_TRUE(CallGain::usable({"hw:0", "x", 31, 0}, 0, 31, why));

    EXPECT_FALSE(CallGain::usable({"", "Handset Volume", 0, 18}, 0, 31, why));
    EXPECT_FALSE(CallGain::usable({"hw:0", "", 0, 18}, 0, 31, why));
    EXPECT_FALSE(CallGain::usable({"hw:0", "x", 5, 5}, 0, 31, why));
    EXPECT_NE(why.find("same"), std::string::npos);
    EXPECT_FALSE(CallGain::usable({"hw:0", "x", 0, 32}, 0, 31, why));
    EXPECT_NE(why.find("0..31"), std::string::npos);
    EXPECT_FALSE(CallGain::usable({"hw:0", "x", -1, 18}, 0, 31, why));
    EXPECT_FALSE(CallGain::usable({"hw:0", "x", 40, 18}, 0, 31, why));
    EXPECT_FALSE(CallGain::usable({"hw:0", "x", 2, 18}, 3, 31, why));
}

TEST(CallGain, ACallOnTheEarpieceIsWrittenAtItsLevel)
{
    CallGain gain(q25());
    EXPECT_FALSE(gain.active());
    EXPECT_EQ(gain.call(true, 100), 0);
    EXPECT_TRUE(gain.active());
    EXPECT_EQ(gain.call(true, 40), 11);
}

TEST(CallGain, NoCallOrAnotherRouteWritesNothing)
{
    CallGain gain(q25());
    EXPECT_EQ(gain.call(false, 100), std::nullopt);
    EXPECT_FALSE(gain.active());

    gain.call(true, 100);
    EXPECT_EQ(gain.call(false, 100), std::nullopt);     // to the loudspeaker, or over
    EXPECT_FALSE(gain.active());
}

// Seen on the Q25: the HAL sets 18 and then 7 when the voice volume is set.
TEST(CallGain, WhatTheHalWritesDuringTheCallIsPutBack)
{
    CallGain gain(q25());
    gain.call(true, 100);
    EXPECT_EQ(gain.changed(0, 1000), std::nullopt);     // audiod's own write
    EXPECT_EQ(gain.changed(18, 1100), 0);
    EXPECT_EQ(gain.changed(0, 1101), std::nullopt);
    EXPECT_EQ(gain.changed(7, 1105), 0);
    EXPECT_FALSE(gain.heldBack());
}

TEST(CallGain, WhatIsWrittenWithNoCallOnTheEarpieceIsLeft)
{
    CallGain gain(q25());
    EXPECT_EQ(gain.changed(7, 1000), std::nullopt);     // music on the earpiece
    gain.call(true, 100);
    gain.call(false, 100);
    EXPECT_EQ(gain.changed(31, 2000), std::nullopt);    // the HAL closing the output
}

TEST(CallGain, AWriterThatKeepsAtItIsLeftAloneForAWhile)
{
    CallGain gain(q25());
    gain.call(true, 100);
    for (unsigned i = 0; i < CallGain::kPutBacks; i++)
        EXPECT_EQ(gain.changed(7, 1000 + i * 10), 0) << i;
    EXPECT_EQ(gain.changed(7, 1100), std::nullopt);
    EXPECT_TRUE(gain.heldBack());

    /* the first of them is kPutBackWindowMs old: one more goes */
    EXPECT_EQ(gain.changed(7, 1000 + CallGain::kPutBackWindowMs - 1), std::nullopt);
    EXPECT_EQ(gain.changed(7, 1000 + CallGain::kPutBackWindowMs), 0);
    EXPECT_FALSE(gain.heldBack());
}

TEST(CallGain, ANewVolumeStartsTheCountAgain)
{
    CallGain gain(q25());
    gain.call(true, 100);
    for (unsigned i = 0; i <= CallGain::kPutBacks; i++)
        gain.changed(7, 1000 + i);
    ASSERT_TRUE(gain.heldBack());

    EXPECT_EQ(gain.call(true, 80), 4);
    EXPECT_FALSE(gain.heldBack());
    EXPECT_EQ(gain.changed(7, 1020), 4);
}
