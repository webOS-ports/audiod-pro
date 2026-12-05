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


#ifndef _MASTER_STATUS_H
#define _MASTER_STATUS_H

#include <cstdint>
#include <optional>
#include <string>

#include <pbnjson.hpp>

/* What the legacy com.palm.audio view takes from the replies of its
 * master/getVolume subscription. */
namespace MasterStatus
{
    //! One reply's volumeStatus.
    struct Reading
    {
        std::string output;             //!< soundOutput, never empty
        std::optional<int32_t> volume;
        std::optional<bool> muted;
    };

    //! The volumeStatus of a master/getVolume reply,
    //! {"returnValue":true,"volumeStatus":{"muted":..,"volume":..,
    //!  "soundOutput":..,"sessionId":..},"callerId":..};
    //! nothing when it has none, or it names no output.
    std::optional<Reading> parse(const pbnjson::JValue &reply);

    //! Whether the legacy view takes a reading for @p output. The master
    //! tells its subscribers about every output whose volume is set, the
    //! microphone (pcm_input) and the second display's output too, but the
    //! Palm API has one volume: the active output's. Until the active output
    //! is known, the answer to the subscribe call (@p firstReply) names it,
    //! since a getVolume without soundOutput reports the active output.
    bool applies(const std::string &activeOutput, bool firstReply, const std::string &output);
}

#endif // _MASTER_STATUS_H
