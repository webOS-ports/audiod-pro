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


#include "masterStatus.h"

#include "legacyRequest.h"

std::optional<MasterStatus::Reading> MasterStatus::parse(const pbnjson::JValue &reply)
{
    if (!reply.isObject())
        return std::nullopt;
    const pbnjson::JValue status = reply["volumeStatus"];
    std::optional<std::string> output = LegacyRequest::string(status, "soundOutput");
    if (!output || output->empty())
        return std::nullopt;

    Reading reading;
    reading.output = *output;
    reading.volume = LegacyRequest::integer(status, "volume");
    reading.muted = LegacyRequest::boolean(status, "muted");
    return reading;
}

bool MasterStatus::applies(const std::string &activeOutput, bool firstReply, const std::string &output)
{
    if (activeOutput.empty())
        return firstReply;
    return output == activeOutput;
}
