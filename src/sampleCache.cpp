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

#include "sampleCache.h"

bool SampleCache::known(const std::string &name) const
{
    const std::lock_guard<std::mutex> guard(mLock);
    return mLoaded.count(name) || mLoading.count(name);
}

bool SampleCache::loaded(const std::string &name) const
{
    const std::lock_guard<std::mutex> guard(mLock);
    return mLoaded.count(name) != 0;
}

bool SampleCache::startUpload(const std::string &name)
{
    const std::lock_guard<std::mutex> guard(mLock);
    if (mLoaded.count(name))
        return false;
    return mLoading.insert(name).second;
}

std::vector<std::string> SampleCache::finished(const std::string &name, bool success)
{
    std::vector<std::string> sinks;
    const std::lock_guard<std::mutex> guard(mLock);

    if (!mLoading.erase(name))
        return sinks;
    if (success)
        mLoaded.insert(name);

    const auto range = mPending.equal_range(name);
    for (auto it = range.first; it != range.second; ++it)
        sinks.push_back(it->second);
    mPending.erase(range.first, range.second);
    return sinks;
}

SampleCache::Play SampleCache::play(const std::string &name, const std::string &sink)
{
    const std::lock_guard<std::mutex> guard(mLock);
    if (mLoaded.count(name))
        return ePlayNow;
    if (!mLoading.count(name))
        return eNotThere;
    mPending.insert(std::make_pair(name, sink));
    return eQueued;
}

size_t SampleCache::reset()
{
    const std::lock_guard<std::mutex> guard(mLock);
    const size_t lost = mPending.size();
    mLoaded.clear();
    mLoading.clear();
    mPending.clear();
    return lost;
}
