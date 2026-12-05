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

#include "masterStatus.h"

// The legacy view's reading of master/getVolume replies, as audiod sends
// them (the payloads are copied from a PinePhone Pro's journal).

namespace {

using namespace MasterStatus;

std::optional<Reading> parsed(const char *payload)
{
    return parse(pbnjson::JDomParser::fromString(payload));
}

TEST(MasterStatus, ReadsTheVolumeStatus)
{
    auto r = parsed("{\"returnValue\":true,\"volumeStatus\":{\"muted\":false,\"sessionId\":0,"
                  "\"volume\":100,\"soundOutput\":\"pcm_output\"},\"callerId\":\"internal\"}");
    ASSERT_TRUE(r);
    EXPECT_EQ("pcm_output", r->output);
    ASSERT_TRUE(r->volume);
    EXPECT_EQ(100, *r->volume);
    ASSERT_TRUE(r->muted);
    EXPECT_FALSE(*r->muted);

    r = parsed("{\"returnValue\":true,\"volumeStatus\":{\"muted\":true,\"volume\":35,"
             "\"soundOutput\":\"headphone\"}}");
    ASSERT_TRUE(r);
    EXPECT_EQ(35, *r->volume);
    EXPECT_TRUE(*r->muted);
}

TEST(MasterStatus, TheTopLevelHoldsNoneOfIt)
{
    // what the callback used to read: getVolume never puts these at the top
    EXPECT_FALSE(parsed("{\"returnValue\":true,\"volume\":50,\"muted\":false,"
                      "\"soundOutput\":\"pcm_output\"}"));
}

TEST(MasterStatus, NeedsAnOutput)
{
    EXPECT_FALSE(parsed("{\"returnValue\":false,\"errorCode\":1,\"errorText\":\"x\"}"));
    EXPECT_FALSE(parsed("{\"returnValue\":true,\"volumeStatus\":{\"volume\":50}}"));
    EXPECT_FALSE(parsed("{\"returnValue\":true,\"volumeStatus\":{\"volume\":50,\"soundOutput\":\"\"}}"));
    EXPECT_FALSE(parsed("{\"returnValue\":true,\"volumeStatus\":{\"volume\":50,\"soundOutput\":3}}"));
    EXPECT_FALSE(parsed("{\"returnValue\":true,\"volumeStatus\":\"pcm_output\"}"));
    EXPECT_FALSE(parsed("[]"));
}

TEST(MasterStatus, TakesOnlyWhatIsThere)
{
    auto r = parsed("{\"volumeStatus\":{\"soundOutput\":\"pcm_output\"}}");
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->volume);
    EXPECT_FALSE(r->muted);

    r = parsed("{\"volumeStatus\":{\"soundOutput\":\"pcm_output\",\"volume\":\"50\",\"muted\":0}}");
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->volume);
    EXPECT_FALSE(r->muted);
}

TEST(MasterStatus, OnlyTheActiveOutput)
{
    EXPECT_TRUE(applies("pcm_output", false, "pcm_output"));
    EXPECT_TRUE(applies("pcm_output", true, "pcm_output"));
    // the microphone and the second display's output have volumes too
    EXPECT_FALSE(applies("pcm_output", false, "pcm_input"));
    EXPECT_FALSE(applies("pcm_output", false, "pcm_output1"));
    EXPECT_FALSE(applies("headphone", true, "pcm_output"));
}

TEST(MasterStatus, TheSubscribeAnswerNamesTheActiveOutput)
{
    EXPECT_TRUE(applies("", true, "pcm_output"));
    // a notification may be for any output
    EXPECT_FALSE(applies("", false, "pcm_input"));
    EXPECT_FALSE(applies("", false, "pcm_output"));
}

} // namespace
