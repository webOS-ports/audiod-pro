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

#ifndef _CONNECT_RETRY_H
#define _CONNECT_RETRY_H

#include <cstdint>

/*
 * When to try the connection through the Pulse API again.
 *
 * Whatever plays a sound asks for that connection first, and an attempt is
 * made on audiod's main thread. While PulseAudio cannot be reached that way
 * (its socket missing, or not readable for audiod) every sound would cost one
 * attempt, so after a failed one the next is put off: shortly at first, twice
 * as long after every failure in a row, and at once again after a connection
 * has come up.
 *
 * Kept apart from PulseAudio so it can be tested. Times are in milliseconds
 * on any clock that does not go back.
 */
class ConnectRetry
{
public:
    static constexpr unsigned kFirstDelayMs = 500;
    static constexpr unsigned kMaxDelayMs = 5000;

    //! Whether an attempt may be made now.
    bool due(int64_t nowMs) const { return nowMs >= mNotBeforeMs; }
    //! How long until one may be made; 0 when it is due.
    unsigned waitMs(int64_t nowMs) const;
    //! An attempt failed just now: returns how long the next one waits.
    unsigned failed(int64_t nowMs);
    //! The connection came up: the next attempt is due at once.
    void connected();

private:
    unsigned mFailures = 0;
    int64_t mNotBeforeMs = INT64_MIN;
};

#endif // _CONNECT_RETRY_H
