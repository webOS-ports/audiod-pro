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

#ifndef _SAMPLE_CACHE_H
#define _SAMPLE_CACHE_H

#include <cstddef>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

/*
 * What audiod knows of the system sounds in PulseAudio's sample cache.
 *
 * A sound is uploaded once and then played by name. The upload is
 * asynchronous and ends on the PulseAudio mainloop thread, while sounds are
 * asked for on audiod's own thread, so everything here is behind one lock.
 *
 * A name is "loading" from the moment its upload is started until the server
 * answers, and "loaded" only after the server took it. A play that comes
 * while its sample is loading is kept, and handed back when the upload ends.
 * A sample whose upload failed is in neither set, so the next play of it
 * starts an upload again.
 *
 * All of it belongs to one connection: when PulseAudio went, its cache went
 * with it, and so does every upload that was on its way. reset() says so.
 * Without it a sample stayed "loading" after PulseAudio restarted, every play
 * of it was kept for an upload that would never end, and answered as played.
 *
 * Kept apart from PulseAudio so it can be tested.
 */
class SampleCache
{
public:
    enum Play
    {
        ePlayNow,   //!< in the server's cache: play it
        eQueued,    //!< still uploading: kept, finished() hands it back
        eNotThere   //!< neither: there is nothing to play
    };

    //! Whether the sample is in the server's cache or on its way there.
    bool known(const std::string &name) const;
    bool loaded(const std::string &name) const;

    //! Returns true when an upload of the sample is to be started now, and
    //! counts it as loading from here on. False when it is known already.
    bool startUpload(const std::string &name);

    //! The upload of the sample ended. Returns the sinks of the plays that
    //! were kept for it: to be played when it succeeded, lost when it did
    //! not. An upload that was not started, or that reset() has forgotten,
    //! changes nothing.
    std::vector<std::string> finished(const std::string &name, bool success);

    //! A play of the sample on that sink is asked for.
    Play play(const std::string &name, const std::string &sink);

    //! The connection to PulseAudio is gone: nothing is loaded or loading
    //! any more. Returns how many kept plays were lost with it.
    size_t reset();

private:
    mutable std::mutex mLock;
    std::set<std::string> mLoaded;
    std::set<std::string> mLoading;
    std::multimap<std::string, std::string> mPending;
};

#endif // _SAMPLE_CACHE_H
