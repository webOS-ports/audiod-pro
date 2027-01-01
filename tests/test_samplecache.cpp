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

#include <atomic>
#include <thread>

#include "sampleCache.h"

namespace {

typedef std::vector<std::string> Sinks;

// A sound that was never uploaded: there is nothing to play, and the first
// play of it starts the upload.
TEST(SampleCache, AnUnknownSampleIsNotThere)
{
    SampleCache cache;

    EXPECT_FALSE(cache.known("click"));
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::eNotThere);
    EXPECT_TRUE(cache.startUpload("click"));
}

// While it uploads it is known, so that a second play does not start a
// second upload, but it is not to be played yet.
TEST(SampleCache, AnUploadIsStartedOnce)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    EXPECT_TRUE(cache.known("click"));
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_FALSE(cache.startUpload("click"));

    EXPECT_TRUE(cache.startUpload("alert"));
}

// The first play of every sample used to be lost: it was issued while the
// upload was still on its way. It is kept, and handed back when that ends.
TEST(SampleCache, PlaysDuringTheUploadComeBackWhenItEnds)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::eQueued);
    EXPECT_EQ(cache.play("click", "palerts"), SampleCache::eQueued);

    EXPECT_EQ(cache.finished("click", true), (Sinks{"pfeedback", "palerts"}));
    EXPECT_TRUE(cache.loaded("click"));
    EXPECT_TRUE(cache.known("click"));

    // Handed back once.
    EXPECT_TRUE(cache.finished("click", true).empty());
}

TEST(SampleCache, ALoadedSamplePlaysAtOnce)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    cache.finished("click", true);

    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::ePlayNow);
    EXPECT_FALSE(cache.startUpload("click"));
    // Nothing was kept for it.
    EXPECT_TRUE(cache.finished("click", true).empty());
    EXPECT_TRUE(cache.loaded("click"));
}

// Plays are kept per sample.
TEST(SampleCache, OnlyTheFinishedSamplesPlaysComeBack)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    ASSERT_TRUE(cache.startUpload("alert"));
    cache.play("click", "pfeedback");
    cache.play("alert", "palerts");

    EXPECT_EQ(cache.finished("alert", true), (Sinks{"palerts"}));
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_EQ(cache.finished("click", true), (Sinks{"pfeedback"}));
}

// An upload that failed used to leave its sample "loaded", silent for the
// life of the process. It is forgotten, so that the next play tries again.
TEST(SampleCache, AFailedUploadIsTriedAgainOnTheNextPlay)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    cache.play("click", "pfeedback");

    EXPECT_EQ(cache.finished("click", false), (Sinks{"pfeedback"}));
    EXPECT_FALSE(cache.known("click"));
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::eNotThere);
    EXPECT_TRUE(cache.startUpload("click"));
    EXPECT_TRUE(cache.finished("click", true).empty());
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::ePlayNow);
}

// The bug this is here for. PulseAudio restarted: its cache is empty, and
// a sample that was played before has to be uploaded again. It stayed
// "loading" instead, and every play of it was kept and answered as played.
TEST(SampleCache, APlayedSampleIsUploadedAgainAfterPulseAudioRestarted)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    cache.finished("click", true);
    ASSERT_EQ(cache.play("click", "pfeedback"), SampleCache::ePlayNow);

    EXPECT_EQ(cache.reset(), 0u);

    EXPECT_FALSE(cache.known("click"));
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::eNotThere);
    EXPECT_TRUE(cache.startUpload("click"));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::eQueued);
    EXPECT_EQ(cache.finished("click", true), (Sinks{"pfeedback"}));
    EXPECT_EQ(cache.play("click", "pfeedback"), SampleCache::ePlayNow);
}

// PulseAudio went in the middle of an upload: the upload is gone, the plays
// kept for it are lost and counted, and none of them comes back later.
TEST(SampleCache, PulseAudioGoingDuringAnUploadLosesItsPlays)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    ASSERT_TRUE(cache.startUpload("alert"));
    cache.play("click", "pfeedback");
    cache.play("click", "palerts");
    cache.play("alert", "palerts");

    EXPECT_EQ(cache.reset(), 3u);
    EXPECT_EQ(cache.reset(), 0u);

    EXPECT_FALSE(cache.known("click"));
    EXPECT_TRUE(cache.startUpload("click"));
    EXPECT_TRUE(cache.finished("click", true).empty());
}

// The end of an upload nobody waits for any more, reported late: it does
// not make the sample loaded, as it is not in the new server's cache.
TEST(SampleCache, TheEndOfAForgottenUploadChangesNothing)
{
    SampleCache cache;

    ASSERT_TRUE(cache.startUpload("click"));
    cache.reset();

    EXPECT_TRUE(cache.finished("click", true).empty());
    EXPECT_FALSE(cache.loaded("click"));
    EXPECT_FALSE(cache.known("click"));

    EXPECT_TRUE(cache.finished("never-started", true).empty());
    EXPECT_FALSE(cache.loaded("never-started"));
}

// Uploads end on PulseAudio's thread while sounds are asked for on
// audiod's: every play that was kept is either handed back with the end of
// its upload or counted as lost with the connection, none twice.
TEST(SampleCache, PlaysKeptFromAnotherThreadAreAllAccountedFor)
{
    SampleCache cache;
    std::atomic<size_t> handedBack(0), lost(0);
    size_t now = 0, queued = 0, notThere = 0;
    const int kRounds = 20000;

    std::thread uploads([&] {
        for (int i = 0; i < kRounds; ++i)
        {
            if (cache.startUpload("click"))
                handedBack += cache.finished("click", i % 3 != 0).size();
            if (i % 7 == 0)
                lost += cache.reset();
        }
    });
    for (int i = 0; i < kRounds; ++i)
    {
        switch (cache.play("click", "pfeedback"))
        {
            case SampleCache::ePlayNow: ++now; break;
            case SampleCache::eQueued: ++queued; break;
            case SampleCache::eNotThere: ++notThere; break;
        }
    }
    uploads.join();
    lost += cache.reset();

    EXPECT_EQ(now + queued + notThere, static_cast<size_t>(kRounds));
    EXPECT_EQ(handedBack + lost, queued);
}

} // namespace
