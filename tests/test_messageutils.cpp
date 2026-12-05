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

#include "messageUtils.h"

// JsonMessageParser::get() and LSMessageJsonParser::get(): a parameter left
// out gives the results asBool() and asNumber() gave, without their log line.

namespace {

pbnjson::JValue dom(const char *payload)
{
    return pbnjson::JDomParser::fromString(payload);
}

TEST(MessageUtils, AMissingBooleanReadsFalse)
{
    bool b = true;
    EXPECT_FALSE(getBool(dom("{}")["muted"], b));
    EXPECT_FALSE(b);
}

TEST(MessageUtils, ABooleanReadsAsItIs)
{
    bool b = false;
    EXPECT_TRUE(getBool(dom("{\"muted\":true}")["muted"], b));
    EXPECT_TRUE(b);
    EXPECT_TRUE(getBool(dom("{\"muted\":false}")["muted"], b));
    EXPECT_FALSE(b);
}

TEST(MessageUtils, AMissingNumberLeavesTheTargetAlone)
{
    int i = 7;
    EXPECT_FALSE(getNumber(dom("{}")["sessionId"], i));
    EXPECT_EQ(7, i);
    int64_t l = 7;
    EXPECT_FALSE(getNumber(dom("{\"sessionId\":null}")["sessionId"], l));
    EXPECT_EQ(7, l);
    double d = 0.5;
    EXPECT_FALSE(getNumber(dom("{\"sessionId\":\"1\"}")["sessionId"], d));
    EXPECT_EQ(0.5, d);
}

TEST(MessageUtils, ANumberReadsAsItIs)
{
    int i = 0;
    EXPECT_TRUE(getNumber(dom("{\"volume\":60}")["volume"], i));
    EXPECT_EQ(60, i);
    double d = 0;
    EXPECT_TRUE(getNumber(dom("{\"db\":-3.5}")["db"], d));
    EXPECT_EQ(-3.5, d);
    // not a whole number: asNumber<int> refuses it, as it did
    EXPECT_FALSE(getNumber(dom("{\"volume\":4.5}")["volume"], i));
}

} // namespace
