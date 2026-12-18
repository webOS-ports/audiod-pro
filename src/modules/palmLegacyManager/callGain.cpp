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

#include "callGain.h"

#include "callVolume.h"

bool CallGain::usable(const Config &config, long min, long max, std::string &why)
{
    if (config.card.empty() || config.control.empty())
        why = "no card or control named";
    else if (config.loudest == config.quietest)
        why = "loudest and quietest are the same";
    else if (config.loudest < min || config.loudest > max ||
             config.quietest < min || config.quietest > max)
        why = "outside the control's range " + std::to_string(min) + ".." + std::to_string(max);
    else
        return true;
    return false;
}

int CallGain::value(const Config &config, int volume)
{
    const int level = CallVolume::snap(volume);
    const int span = config.loudest - config.quietest;
    /* Rounded to the nearest step, a half towards the louder one. */
    const int scaled = span * level;
    const int half = (span > 0) ? 50 : -50;
    return config.quietest + (scaled + half) / 100;
}

std::optional<int> CallGain::call(bool onEarpiece, int volume)
{
    mPutBacks.clear();
    mHeldBack = false;
    if (!onEarpiece)
    {
        mTarget.reset();
        return std::nullopt;
    }
    mTarget = value(mConfig, volume);
    return mTarget;
}

std::optional<int> CallGain::changed(int value, int64_t nowMs)
{
    if (!mTarget || value == *mTarget)
        return std::nullopt;

    while (!mPutBacks.empty() && nowMs - mPutBacks.front() >= kPutBackWindowMs)
        mPutBacks.pop_front();
    if (mPutBacks.size() >= kPutBacks)
    {
        mHeldBack = true;
        return std::nullopt;
    }
    mHeldBack = false;
    mPutBacks.push_back(nowMs);
    return mTarget;
}
