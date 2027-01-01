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

#include "connectRetry.h"

unsigned ConnectRetry::waitMs(int64_t nowMs) const
{
    if (due(nowMs))
        return 0;
    // Never more than kMaxDelayMs ahead, unless the clock went back.
    const int64_t wait = mNotBeforeMs - nowMs;
    return wait > kMaxDelayMs ? kMaxDelayMs : static_cast<unsigned>(wait);
}

unsigned ConnectRetry::failed(int64_t nowMs)
{
    unsigned delay = kFirstDelayMs;

    for (unsigned i = 0; i < mFailures && delay < kMaxDelayMs; ++i)
        delay *= 2;
    if (delay > kMaxDelayMs)
        delay = kMaxDelayMs;

    ++mFailures;
    mNotBeforeMs = nowMs + delay;
    return delay;
}

void ConnectRetry::connected()
{
    mFailures = 0;
    mNotBeforeMs = INT64_MIN;
}
