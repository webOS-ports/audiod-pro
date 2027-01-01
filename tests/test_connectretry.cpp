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

#include "connectRetry.h"

namespace {

// Nothing failed yet: the first sound that needs the connection tries at
// once, whatever the clock says.
TEST(ConnectRetry, TheFirstAttemptIsDueAtOnce)
{
    ConnectRetry retry;

    EXPECT_TRUE(retry.due(0));
    EXPECT_TRUE(retry.due(INT64_MIN));
    EXPECT_EQ(retry.waitMs(0), 0u);
}

// After a failed attempt, a sound played right after it does not cost
// another one.
TEST(ConnectRetry, AFailurePutsTheNextAttemptOff)
{
    ConnectRetry retry;

    EXPECT_EQ(retry.failed(1000), ConnectRetry::kFirstDelayMs);
    EXPECT_FALSE(retry.due(1000));
    EXPECT_FALSE(retry.due(1499));
    EXPECT_TRUE(retry.due(1500));
    EXPECT_TRUE(retry.due(9999));
}

// The timer that retries in the background is set from this.
TEST(ConnectRetry, TheWaitCountsDownToTheNextAttempt)
{
    ConnectRetry retry;

    retry.failed(1000);
    EXPECT_EQ(retry.waitMs(1000), 500u);
    EXPECT_EQ(retry.waitMs(1200), 300u);
    EXPECT_EQ(retry.waitMs(1499), 1u);
    EXPECT_EQ(retry.waitMs(1500), 0u);
    EXPECT_EQ(retry.waitMs(5000), 0u);
}

// PulseAudio that stays out of reach is asked less and less often, and never
// less often than the cap.
TEST(ConnectRetry, FailuresInARowBackOffToTheCap)
{
    ConnectRetry retry;
    int64_t now = 0;

    EXPECT_EQ(retry.failed(now), 500u);
    EXPECT_EQ(retry.failed(now += 500), 1000u);
    EXPECT_EQ(retry.failed(now += 1000), 2000u);
    EXPECT_EQ(retry.failed(now += 2000), 4000u);
    EXPECT_EQ(retry.failed(now += 4000), ConnectRetry::kMaxDelayMs);
    EXPECT_EQ(retry.failed(now += 5000), ConnectRetry::kMaxDelayMs);
    EXPECT_FALSE(retry.due(now + 4999));
    EXPECT_TRUE(retry.due(now + 5000));
}

// Days of it do not bring a short wait back.
TEST(ConnectRetry, ALongOutageStaysAtTheCap)
{
    ConnectRetry retry;
    int64_t now = 0;

    for (int i = 0; i < 100000; ++i)
    {
        const unsigned wait = retry.failed(now);
        ASSERT_LE(wait, ConnectRetry::kMaxDelayMs);
        now += wait;
    }
    EXPECT_EQ(retry.failed(now), ConnectRetry::kMaxDelayMs);
}

// Once the connection has come up, the next loss is picked up as quickly as
// the first.
TEST(ConnectRetry, AConnectionStartsOver)
{
    ConnectRetry retry;

    retry.failed(0);
    retry.failed(500);
    retry.failed(1500);
    EXPECT_FALSE(retry.due(1600));

    retry.connected();
    EXPECT_TRUE(retry.due(1600));
    EXPECT_EQ(retry.waitMs(1600), 0u);
    EXPECT_EQ(retry.failed(1600), ConnectRetry::kFirstDelayMs);
}

// A clock that went back does not put the attempt off for longer than the
// cap.
TEST(ConnectRetry, TheWaitIsNeverLongerThanTheCap)
{
    ConnectRetry retry;

    retry.failed(1000000);
    EXPECT_EQ(retry.waitMs(0), ConnectRetry::kMaxDelayMs);
}

} // namespace
