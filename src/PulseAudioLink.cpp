// Copyright (c) 2012-2024 LG Electronics, Inc.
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


#include <unistd.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "PulseAudioLink.h"
#include "wavHeader.h"
#include "duckPolicy.h"

// pa_simple_cork() is an LG addition to libpulse-simple; it exists only in
// webosose/pulseaudio-webos, and LuneOS builds against upstream PulseAudio.
// Declaring it weak keeps audiod buildable either way: where the runtime
// libpulse-simple exports the symbol, pause()/resume() below use it, and where
// it does not the pointer is null and they report the request as unsupported.
extern "C" int pa_simple_cork(pa_simple *s, int cork, int *error) __attribute__((weak));

#define DEFAULT_SAMPLE_RATE 44100
#define DEFAULT_CHANNELS 1
#define DEFAULT_SAMPLE_FORMAT "PA_SAMPLE_S16LE"

static const size_t kSampleNameMaxSize = 64;

struct ssound_t {
    FILE *          file;
    char            samplename[kSampleNameMaxSize];
    size_t          length;
    size_t          tot_written;
    pa_sample_spec  spec;
    bool            loading;
    bool            isSuccess;
};


static void initializeDtmf();

PulseAudioLink::PulseAudioLink() : mContext(0), mMainLoop(0), mPulseAudioReady(false)
{
    initializeDtmf();
}

PulseAudioLink::~PulseAudioLink()
{
    for (const auto& it : mMapAudioList)
        delete it.second;
    mMapAudioList.clear();
}

void PulseAudioLink::pulseAudioStateChanged(pa_context_state_t state)
{
    switch (state)
    {
    case PA_CONTEXT_FAILED:
        mPulseAudioReady = false;
        pa_mainloop_get_api(mMainLoop)->quit(pa_mainloop_get_api(mMainLoop), -1);
        break;
    case PA_CONTEXT_READY:
        mPulseAudioReady = true;
        break;
    case PA_CONTEXT_TERMINATED:
        mPulseAudioReady = false;
    default:
        break;
    }
}

void PulseAudioLink::killPulseConnection()
{
    if (mContext)
        pa_context_unref(mContext);
    if (mMainLoop)
        pa_mainloop_free(mMainLoop);
    mMainLoop = 0;
    mContext = 0;
    mPulseAudioReady = false;

    /* The server's sample cache went with the connection, and so did every
     * upload on its way. Only the loaded samples were forgotten here: one
     * that had been uploaded stayed "loading", so after PulseAudio restarted
     * each play of it was kept for an upload that was not there, and
     * answered as played. */
    const size_t lost = mSamples.reset();
    if (lost)
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
            "The connection to Pulse is gone: %zu play(s) waiting for an upload are lost", lost);
}

bool PulseAudioLink::iteratePulse(int block)
{
    int processed, ret;

    while ((processed = pa_mainloop_iterate(mMainLoop, block, &ret)) > 0)
        ;
    if (processed < 0 && ret < 0)
    {
        killPulseConnection();
        return false;
    }
    return true;
}

static void pulseAudioCallback(pa_context * c, void * user)
{
    if (user)
        reinterpret_cast<PulseAudioLink *>(user)->pulseAudioStateChanged(pa_context_get_state(c));
}

bool PulseAudioLink::play(const char *snd, EVirtualAudioSink sink)
{
    PMTRACE_FUNCTION;
    if (!IsValidVirtualSink(sink))
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "'%d' is not a valid sink id", (int)sink);
        return false;
    }
    //will be implemented as per DAP design
    else
    {
        return play(snd, virtualSinkName(sink, false));
    }
}

struct PlaySampleDeferData {
    char samplename[kSampleNameMaxSize];
    const char* sink;
    pa_context* pacontext;
};

static void PlaySampleResultCB(pa_context *c, int success, void *userdata)
{
    char *samplename = (char *)userdata;
    if (!success)
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
            "PulseAudioLink::play: sample '%s' did not play: %s",
            samplename ? samplename : "(null)",
            pa_strerror(pa_context_errno(c)));
    }
    else
    {
        PM_LOG_DEBUG("PulseAudioLink::play: sample '%s' played",
            samplename ? samplename : "(null)");
    }
    free(samplename);
}

static void PlaySampleDeferCB(pa_mainloop_api *a, pa_defer_event *e, void *userdata)
{
    PlaySampleDeferData* data  = (PlaySampleDeferData*)userdata;

    // prepare HW for playing audio. Will unmute Pixie in particular...
    //gAudioDevice.prepareForPlayback();  //Will be removed or updated once DAP design is updated

    // confidentiality: don't log dtmf tone names to hide phone numbers & pass codes!
    const char * name = data->samplename;
    if (strncmp(name, "dtmf_", 5) == 0)
        name = "dtmf_X";
    PM_LOG_DEBUG("PulseAudioLink::play: '%s' in '%s'", name, data->sink);

    // prepare HW for playing audio. will unmute speaker in=f in music+headset case
    if(strstr (name, "alert_"))
    {
        //Will be removed or updated once DAP design is updated
        //gAudioDevice.prepareHWForPlayback();
    }

    /*
     * Report failures. pa_context_play_sample() was called with no callback, so
     * a sample that is not in the server cache - or a sink that does not exist -
     * failed silently while play() still returned true to its caller. That is
     * indistinguishable from working, and it is how "the volume keys are silent
     * but audiod reports success" presents.
     *
     * Note the sample is uploaded asynchronously by the preload() just above, so
     * "no such entry" here means the upload had not finished yet rather than the
     * file being missing - playFeedback already fopen()s it before getting here.
     */
    pa_operation * op = pa_context_play_sample(data->pacontext,
                                               data->samplename,
                                               data->sink,
                                               PA_VOLUME_NORM,
                                               PlaySampleResultCB,
                                               strdup(data->samplename));
    if (op)
    {
        pa_operation_unref(op);
    }
    else
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
            "PulseAudioLink::play: play_sample('%s' -> '%s') could not be issued: %s",
            name, data->sink, pa_strerror(pa_context_errno(data->pacontext)));
    }
    free(data);
    a->defer_free(e);
}

bool PulseAudioLink::play(const char * samplename, const char * sink)
{
    PMTRACE_FUNCTION;
    std::string path = SYSTEMSOUNDS_PATH;
    if (nullptr == samplename)
        return false;
    path += samplename;
    path += "-ondemand.pcm";

    /*
     * Not every sample ships with the -ondemand suffix. The LuneOS sound set has
     * 88 files that carry it and 22 that do not - AdjustVolume.pcm, the one the
     * volume keys ask for, among them. Fall back to the plain name rather than
     * silently playing nothing.
     */
    if (access(path.c_str(), R_OK) != 0)
    {
        std::string plain = SYSTEMSOUNDS_PATH;
        plain += samplename;
        plain += ".pcm";
        if (access(plain.c_str(), R_OK) == 0)
            path = plain;
    }

    preload(samplename, DEFAULT_SAMPLE_FORMAT, DEFAULT_SAMPLE_RATE, DEFAULT_CHANNELS, path.c_str());

    // This will affect latency severely, but then again, how often will
    //we lose connection (ie, pulseaudio crashed)
    if (!checkConnection())
        return false;

    /* If the sample is not in the server's cache yet, queue the play instead of
     * issuing it now. pa_context_play_sample() on a sample that has not
     * finished uploading fails with "no such entry", and since the upload is
     * asynchronous that is what happened to the first play of every sample.
     * onSamplePreloaded() issues whatever is queued here as soon as the server
     * acknowledges the upload. */
    switch (mSamples.play(samplename, sink ? sink : ""))
    {
        case SampleCache::ePlayNow:
            break;
        case SampleCache::eQueued:
            PM_LOG_DEBUG("PulseAudioLink::play: '%s' still uploading, queued for '%s'",
                         samplename, sink ? sink : "");
            return true;
        case SampleCache::eNotThere:
        default:
            /* Neither loaded nor loading: the preload above could not start
             * (missing file, or no connection). Nothing to play. */
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
                "PulseAudioLink::play: '%s' is not in the sample cache and no upload "
                "is in flight; is %s readable?", samplename, path.c_str());
            return false;
    }

    PlaySampleDeferData* data = (PlaySampleDeferData*)malloc(sizeof(PlaySampleDeferData));
    if (data)
    {
        strncpy(data->samplename, samplename, sizeof(data->samplename)-1);
        data->sink = sink;
        data->pacontext = mContext;
        pa_mainloop_get_api(mMainLoop)->defer_new(pa_mainloop_get_api(mMainLoop),
                                                  &PlaySampleDeferCB, data);
    }
    else
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: data handle is NULL");
        return false;
    }
    return true;
}

std::string PulseAudioLink::playSound(const char * samplename, const char * sink, const char * format, int rate, int channels,
                                      unsigned leadInMs)
{
    // Sounds that have played to their end have let go of their stream;
    // drop them here, as nobody asks for a notification to be stopped.
    for (auto it = mMapAudioList.begin(); it != mMapAudioList.end(); )
    {
        if (it->second->isFinished())
        {
            delete it->second;
            it = mMapAudioList.erase(it);
        }
        else
            ++it;
    }

    std::string playbackID = GenerateUniqueID()();
    PlaybackThread *thread = new PlaybackThread(mCallback, playbackID);
    bool ret = thread->play(samplename, sink, format, rate, channels, leadInMs);
    if (ret)
    {
        mMapAudioList[playbackID] = thread;
        return playbackID;
    }
    delete thread;
    return std::string();
}

bool PulseAudioLink::controlPlayback(std::string playbackId, std::string requestType)
{
    std::map<std::string, PlaybackThread *>::iterator it = mMapAudioList.find (playbackId);
    if (it == mMapAudioList.end())
        return false;

    if (requestType == "pause")
        return it->second->pause();
    if (requestType == "resume")
        return it->second->resume();
    if(requestType == "stop")
    {
        if (it->second->stop())
        {
            delete it->second;
            mMapAudioList.erase(it);
            return true;
        }
    }
    return false;
}

std::string PulseAudioLink::getPlaybackStatus(std::string playbackId)
{
    std::map<std::string, PlaybackThread *>::iterator it = mMapAudioList.find (playbackId);
    if(it == mMapAudioList.end())
        return std::string();
    return it->second->getPlaybackStatus();
}

bool PulseAudioLink::play(const char * samplename, const char * sink, const char * format, int rate, int channels)
{
    PMTRACE_FUNCTION;
    std::string sample = samplename;
    std::size_t found = sample.find_last_of("/");
    std::string filename = sample.substr(found+1);
    found = filename.find_last_of(".");
    std::string preloadName = filename.substr(0, found);

    preload(preloadName.c_str(), format, rate, DEFAULT_CHANNELS, samplename);

    // This will affect latency severely, but then again, how often will
    //we lose connection (ie, pulseaudio crashed)
    if (!checkConnection())
        return false;

    PlaySampleDeferData* data = (PlaySampleDeferData*)malloc(sizeof(PlaySampleDeferData));
    if (data)
    {
        strncpy(data->samplename, preloadName.c_str(), sizeof(data->samplename)-1);
        data->sink = sink;
        data->pacontext = mContext;
        pa_mainloop_get_api(mMainLoop)->defer_new(pa_mainloop_get_api(mMainLoop),
                                              &PlaySampleDeferCB, data);
    }
    else
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: data handle is NULL");
        return false;
    }

    return true;
}

PulseAudioDataProvider::PulseAudioDataProvider()
:mStatus(AUDIO_STATUS_NORMAL)
,mVolume(PA_VOLUME_NORM)
,mStreamName("AudiodStream")
,mAudioEffect(0)
{
    mSampleSpec.format = PA_SAMPLE_S16LE;
    mSampleSpec.rate = 44100;
    mSampleSpec.channels = 1;
}

PulseAudioDataProvider::~PulseAudioDataProvider()
{
}

void PulseAudioLink::stream_drain_complete(pa_stream*stream,
                                             int success,
                                             void *userdata)
{
    PulseAudioDataProvider* data = (PulseAudioDataProvider*)userdata;

    if (!success) {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "drain failed");
        // close connection??
    }

    pa_stream_disconnect(stream);
    pa_stream_unref(stream);

    data->disconnected();

}

void PulseAudioLink::data_stream_write_callback(pa_stream *s,
                                                  size_t length,
                                                  void *userdata)
{
    PMTRACE_FUNCTION;
    PulseAudioDataProvider* data = (PulseAudioDataProvider*) userdata;
    int status = data->getStatus();
    if (status<=AUDIO_STATUS_STOPPING) {
        if (!data->stream_write_callback(s, length)) {
            data->setStatus(AUDIO_STATUS_STOPPED);
            pa_operation_unref(pa_stream_drain(s, stream_drain_complete, data));
        }
    }
}


struct PlayAudioDataProviderDeferData {
    PulseAudioDataProvider* dataProvider;
    const char* sinkname;
    pa_context* pacontext;
};

void PulseAudioLink::PlayAudioDataProviderDeferCB(pa_mainloop_api *a,
                                                  pa_defer_event *e,
                                                   void *userdata)
{
    PMTRACE_FUNCTION;
    struct PlayAudioDataProviderDeferData* datacb =
                              (struct PlayAudioDataProviderDeferData*)userdata;
    pa_stream* stream = pa_stream_new(datacb->pacontext,
                                      datacb->dataProvider->getStreamName(),
                                      datacb->dataProvider->getSampleSpec(),
                                      NULL);
    if (stream==NULL) goto exit;

    int r;
    pa_cvolume cv;
    //pa_stream_set_state_callback(stream, data_stream_state_callback, NULL);
    pa_stream_set_write_callback(stream,
                                 PulseAudioLink::data_stream_write_callback,
                                 datacb->dataProvider);
    r = pa_stream_connect_playback(stream,
                                   datacb->sinkname,
                                   NULL,
                                  (pa_stream_flags)0,
                                  pa_cvolume_set(&cv,
                                                  datacb->dataProvider->getSampleSpec()->channels,
                                                  datacb->dataProvider->getVolume()
                                                  ),
                                  NULL);
    if (r < 0)
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "PlayAudioDataProviderDeferCB: pa_stream_connect_playback failed");
exit:
    free(datacb);
    a->defer_free(e);

}

bool PulseAudioLink::play(PulseAudioDataProvider* data, const char* sinkname)
{
    PMTRACE_FUNCTION;
    if (!checkConnection())
        return false;

    data->ref();
    struct PlayAudioDataProviderDeferData* dataCB =
                           (struct PlayAudioDataProviderDeferData*)malloc
                               (sizeof(struct PlayAudioDataProviderDeferData));
    if (dataCB)
    {
        dataCB->dataProvider = data;
        dataCB->sinkname = sinkname;
        dataCB->pacontext = mContext;
        pa_mainloop_get_api(mMainLoop)->defer_new(pa_mainloop_get_api(mMainLoop),
                            &PlayAudioDataProviderDeferCB,
                            dataCB);

    }
    else
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: data handle is NULL");
        return false;
    }
    return true;
}

std::string PulseAudioLink::play(const char *snd, EVirtualAudioSink sink, const char *format, int rate, int channels,
                                 unsigned leadInMs)
{
    PMTRACE_FUNCTION;
    PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,\
        "Inside play function with filename %s, sink %d, format %s, rate %d and channels %d", \
                 snd, (int)sink, format, rate, channels);
    if (!IsValidVirtualSink(sink))
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "'%d' is not a valid sink id", (int)sink);
        return std::string();
    }
    return playSound(snd, virtualSinkName(sink, false), format, rate, channels, leadInMs);
}

bool PulseAudioLink::checkConnection()
{
    if (isConnected())
        return true;

    const int64_t now = g_get_monotonic_time() / 1000;
    if (!mConnectRetry.due(now))
        return false;

    if (connectToPulse())
    {
        mConnectRetry.connected();
        return true;
    }

    const unsigned wait = mConnectRetry.failed(g_get_monotonic_time() / 1000);
    PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
        "No connection to Pulse for system sounds, not trying again for %u ms", wait);
    return false;
}

unsigned PulseAudioLink::retryWaitMs() const
{
    return mConnectRetry.waitMs(g_get_monotonic_time() / 1000);
}

bool PulseAudioLink::connectToPulse()
{
    PMTRACE_FUNCTION;
    killPulseConnection();
    mMainLoop = pa_mainloop_new();
    mContext = pa_context_new(pa_mainloop_get_api(mMainLoop), "AudioD");
    pa_context_set_state_callback(mContext, pulseAudioCallback, (void*) this);
    if (pa_context_connect(mContext, NULL, (pa_context_flags_t) 0, NULL) < 0)
    {
        killPulseConnection();
        return false;
    }
    /* Iterate until the context is ready, or failed, or took too long. This
     * is audiod's main thread: a PulseAudio that takes the connection and
     * then says nothing kept it here for the 30 s libpulse waits by itself,
     * at full load, with every request to audiod unanswered. */
    const gint64 deadline = g_get_monotonic_time() + kConnectTimeoutMs * G_GINT64_CONSTANT(1000);
    while (iteratePulse(0))
    {
        if (mPulseAudioReady)
        {
            PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "Connected to Pulse for system sounds");
            if (pthread_create(&mThread, NULL, &pathread_func, this)==0) {
                pthread_detach(mThread);
                return true;
            } else {
                mPulseAudioReady = false;
            }
        }
        if (g_get_monotonic_time() > deadline)
        {
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "Pulse did not answer within %d ms, giving this attempt up", kConnectTimeoutMs);
            killPulseConnection();
            return false;
        }
        // Nothing to do until PulseAudio answers: not at full load.
        usleep(500);
    }
    return false;
}

void PulseAudioLink::registerCallback(MixerInterface *mixerCallBack)
{
    mCallback = mixerCallBack;
}

class PreloadDeferCBData : public RefObj
{
public:
    PreloadDeferCBData()
    {
        memset(&snd, 0, sizeof(snd));
        mainloop = NULL;
        context = NULL;
        s = NULL;
        link = NULL;
    }

    ~PreloadDeferCBData()
    {
        if (s)
        {
        pa_stream_set_write_callback(s, NULL, NULL);
        pa_stream_unref(s);
        }

        if (snd.file)
        {
        if (fclose(snd.file) != 0)
        {
            PM_LOG_ERROR(MSGID_SYSTEMSOUND_MANAGER, INIT_KVCOUNT,"Error closing audio file:");
        }
        }
    }

    ssound_t snd;
    pa_mainloop* mainloop;
    pa_context* context;
    pa_stream *s;
    PulseAudioLink* link;
};

static void preload_stream_state_cb(pa_stream * s, void *userdata)
{
    PreloadDeferCBData* data = (PreloadDeferCBData*)userdata;
    bool unref=false;
    data->lock();
    ssound_t * snd = &(data->snd);

    switch (pa_stream_get_state(s)) {
        case PA_STREAM_CREATING:
        case PA_STREAM_READY:
            break;

        case PA_STREAM_FAILED:
        default:
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "stream_state_cb: Failed to upload sample '%s': %s (%d)", \
                snd->samplename,
                pa_strerror(pa_context_errno(pa_stream_get_context(s))),
                pa_stream_get_state(s));
            //Fall through and clean up, and then try the next sample.

            snd->loading = false;
            snd->isSuccess = false;
            if (data->link)
                data->link->onSamplePreloaded(snd->samplename, false);
            unref = true;
            break;

        case PA_STREAM_TERMINATED:
            PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "stream_state_cb: Successfully pre-loaded '%s'", snd->samplename);
            snd->loading = false;
            snd->isSuccess = true;
            if (data->link)
                data->link->onSamplePreloaded(snd->samplename, true);
            unref = true;
            break;
   }
    data->unlock();
    if (unref)
        data->unref();
}

static void preload_stream_write_cb(pa_stream * s, size_t length, void * userdata)
{
    PMTRACE_FUNCTION;
    PreloadDeferCBData* cbdata = (PreloadDeferCBData*)userdata;
    cbdata->lock();
    ssound_t * snd = &(cbdata->snd);

    void * data = pa_xmalloc(length);

    size_t len = fread(data, 1, length, snd->file);
    if(len < length){
    PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
              "PulseAudioLink::preload_stream_write_cb: Error reading from file");
    }
    snd->tot_written += len;

    pa_stream_write(s, data, len, pa_xfree, 0, PA_SEEK_RELATIVE);

    if (snd->tot_written == snd->length)
    {
        pa_stream_set_write_callback(s, NULL, NULL);
        pa_stream_finish_upload(s);
    }
    cbdata->unlock();
}

static void preloadDeferCB(pa_mainloop_api *a, pa_defer_event *e, void *userdata) {
    PMTRACE_FUNCTION;
    a->defer_free(e);
    struct PreloadDeferCBData* cbdata = (struct PreloadDeferCBData*)userdata;
    bool unref= false;
    cbdata->lock();
    PM_LOG_DEBUG("PulseAudioLink::preload: Pre-loading '%s', %zu bytes.",\
        cbdata->snd.samplename,\
        cbdata->snd.length);
    cbdata->s = pa_stream_new(cbdata->context,
                              cbdata->snd.samplename,
                              &cbdata->snd.spec,
                              NULL);
    if (VERIFY(cbdata->s))
    {
        pa_stream_set_state_callback(cbdata->s, preload_stream_state_cb, userdata);
        pa_stream_set_write_callback(cbdata->s, preload_stream_write_cb, userdata);
        pa_stream_connect_upload(cbdata->s, cbdata->snd.length);
    } else {
        /* No stream, so no state callback to say how the upload ended. */
        cbdata->snd.loading = false;
        cbdata->snd.isSuccess = false;
        if (cbdata->link)
            cbdata->link->onSamplePreloaded(cbdata->snd.samplename, false);
        unref = true;
    }
    cbdata->unlock();
    if (unref)
        cbdata->unref();
}

void PulseAudioLink::preload(const char * samplename, const char * format, int rate, int channels, const char * path)
{
    // is the sound file loaded?
    PMTRACE_FUNCTION;
    if (strlen(samplename) >= kSampleNameMaxSize)
        return;

    /* Already in the server's cache, or an upload for it is already in
     * flight -- either way there is nothing to start here. */
    if (mSamples.known(samplename))
        return;

    struct stat fileStat;
    FILE* f = fopen(path, "r");
    if (!f)
    {
        PM_LOG_DEBUG("PulseAudioLink::preload:File Open Failed for %s. Returning from Here", path);
        return;
    }
    if (stat(path, &fileStat) == 0)
    {
        // can we talk to Pulse to load it? Not an assertion: it says so
        // itself when it cannot, and no more often than it tries.
        if (!checkConnection())
        {
            if (fclose(f))
            {
                PM_LOG_DEBUG("PulseAudioLink::preload: Failed to close the file");
            }
            else
            {
                PM_LOG_DEBUG("PulseAudioLink::preload: Successfully closed the file");
            }
            return;
        }
        /* Loading from here on, before the upload is handed to the mainloop
         * thread: its end is reported from there, and may come at once. */
        if (!mSamples.startUpload(samplename))
        {
            if (fclose(f))
                PM_LOG_DEBUG("PulseAudioLink::preload: Failed to close the file");
            return;
        }
        PreloadDeferCBData* data = new PreloadDeferCBData();
        data->link = this;
        data->snd.file = f;
        strncpy(data->snd.samplename, samplename, sizeof(data->snd.samplename)-1);
        data->snd.length = fileStat.st_size;
        data->snd.tot_written = 0;
        if (std::strncmp(format, "PA_SAMPLE_S16LE", 15) == 0)
            data->snd.spec.format = PA_SAMPLE_S16LE;
        else if (std::strncmp(format,"PA_SAMPLE_S24LE", 15) == 0)
            data->snd.spec.format = PA_SAMPLE_S24LE;
        else
            data->snd.spec.format = PA_SAMPLE_S32LE;
        data->snd.spec.rate = rate;
        data->snd.spec.channels = channels;
        data->snd.loading = true;
        data->snd.isSuccess = false;
        data->context = mContext;
        data->mainloop = mMainLoop;
        data->ref();
        pa_mainloop_get_api(mMainLoop)->defer_new(pa_mainloop_get_api(mMainLoop),
                                                      &preloadDeferCB,
                                                      data);

        // make sure we never loop for ever trying to load...
        guint64 maxTime = getCurrentTimeInMs() + 5000;
        while (data->snd.loading && getCurrentTimeInMs() < maxTime)
        {
            usleep(1000);
        }
        data->lock();
        if (data->snd.loading)
        {
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                    "PulseAudioLink::preload: failed to load sample");
            /* Not waited for any longer, so not loading either: the next
             * play starts over. Should this upload still end well, the
             * sample is uploaded once more then. */
            onSamplePreloaded(samplename, false);
        }
        else
        {
            if (!data->snd.isSuccess && data->s) pa_stream_disconnect(data->s);
        }
        data->unlock();
        data->unref();
    }
    else
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT, \
                "fstat Operation failed returning from here");
        if (fclose(f))
        {
            PM_LOG_DEBUG("PulseAudioLink::preload: Failed to close the file");
        }
        else
        {
            PM_LOG_DEBUG("PulseAudioLink::preload: Successfully closed the file");
        }
        return;
    }
}

/* Called from preload_stream_state_cb on the PulseAudio mainloop thread when an
 * upload finishes, one way or the other. */
void PulseAudioLink::onSamplePreloaded(const char *samplename, bool success)
{
    if (!samplename)
        return;

    /* On failure the sample is neither loaded nor loading afterwards, so
     * the next play of it starts a fresh upload rather than being silent
     * forever. */
    const std::vector<std::string> toPlay = mSamples.finished(samplename, success);

    if (!success)
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,
            "onSamplePreloaded: upload of '%s' failed; dropping %zu queued play(s), "
            "will retry the upload on the next play", samplename, toPlay.size());
        return;
    }

    PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,
        "onSamplePreloaded: '%s' is in the cache; issuing %zu queued play(s)",
        samplename, toPlay.size());

    /* Issue the plays that arrived while the upload was in flight. */
    for (const auto &sink : toPlay)
        play(samplename, sink.c_str());
}

void* PulseAudioLink::pathread_func(void* p) {
    PulseAudioLink* link = (PulseAudioLink*)p;
    int ret;
    if (pa_mainloop_run(link->mMainLoop, &ret) < 0) {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "pa_mainloop_run() failed");
    }
    PM_LOG_DEBUG("pathread_func() exit %d", ret);
    return (void*)(intptr_t)ret;
}

#define DTMF_SAMPLE_RATE 44100
#ifdef MACHINE_NO_LONGDTMF
#define DTMF_SAMPLE (DTMF_SAMPLE_RATE/5)  // 0.2s for short dtmf
#else
#define DTMF_SAMPLE DTMF_SAMPLE_RATE
#endif
#define DTMF_SAMPLE_BYTES_PER_FRAME 2
#define DTMF_FADE_SAMPLES (DTMF_SAMPLE_RATE/50)   // 0.02s

enum DtmfSine {
    Sine_697,
    Sine_770,
    Sine_852,
    Sine_941,
    Sine_1209,
    Sine_1336,
    Sine_1477,
    Sine_1633,
    Sine_ArrayCount
};
static int sine_frequency[] = {
    697, 770, 852, 941, 1209, 1336, 1477, 1633
};

static int dtmf_mapping[Dtmf_ArrayCount][2] = {
    {Sine_941, Sine_1336},
    {Sine_697, Sine_1209},
    {Sine_697, Sine_1336},
    {Sine_697, Sine_1477},
    {Sine_770, Sine_1209},
    {Sine_770, Sine_1336},
    {Sine_770, Sine_1477},
    {Sine_852, Sine_1209},
    {Sine_852, Sine_1336},
    {Sine_852, Sine_1477},
    {Sine_941, Sine_1209},
    {Sine_941, Sine_1477},
};

static bool dtmf_buffer_intiailized = false;
static gint16 dtmf_buffer[Dtmf_ArrayCount][DTMF_SAMPLE];

static void initializeDtmf() {
    if (dtmf_buffer_intiailized) return;
    dtmf_buffer_intiailized = true;

    struct timeval tv1, tv2;
    gettimeofday(&tv1, NULL);
#define FLOAT_TYPE double
    FLOAT_TYPE* sine_buffer= new FLOAT_TYPE[Sine_ArrayCount*DTMF_SAMPLE];
    for (DtmfSine i=(DtmfSine)0; i<Sine_ArrayCount; i=(DtmfSine)(i+1) ) {
        FLOAT_TYPE temp = M_PI*2*sine_frequency[i]/DTMF_SAMPLE_RATE;
        FLOAT_TYPE* b = sine_buffer + i * DTMF_SAMPLE;
        for (int j = 0; j < DTMF_SAMPLE; ++j)
            b[j] = sin((FLOAT_TYPE) j * temp)/2;
    }
    for (Dtmf i=(Dtmf)0; i<Dtmf_ArrayCount; i=(Dtmf)(i+1)) {
        gint16* dtmf_buffer_i = dtmf_buffer[i];
        FLOAT_TYPE* sine1 = sine_buffer + dtmf_mapping[i][0] * DTMF_SAMPLE;
        FLOAT_TYPE* sine2 = sine_buffer + dtmf_mapping[i][1] * DTMF_SAMPLE;
        for (int j=0; j<DTMF_SAMPLE; ++j) {
            dtmf_buffer_i[j] = (gint16)((sine1[j] + sine2[j]) *16384);
        }
    }
    delete[] sine_buffer;
#undef FLOAT_TYPE
    gettimeofday(&tv2, NULL);
    PM_LOG_INFO(MSGID_PULSEAUDIO_MIXER, INIT_KVCOUNT,\
        "initializeDtmf in %d ms\n",(int)((tv2.tv_sec - tv1.tv_sec)*1000) + \
        (int)((tv2.tv_usec - tv1.tv_usec)/1000));

}

PulseDtmfGenerator::PulseDtmfGenerator(Dtmf tone, int milliseconds)
:PulseAudioDataProvider(),mDtmf(tone),mWritePos(0)
,mAccumulatedSamples(0),mPlaySamples(0)
{
    if (milliseconds>0) mPlaySamples = DTMF_SAMPLE_RATE / 1000 * milliseconds;
    setAudioEffect(AUDIO_EFFECT_FADE_OUT | AUDIO_EFFECT_FADE_IN);
}

PulseDtmfGenerator::~PulseDtmfGenerator(){}

// stream_write_callback() is invoked from single thread, safe to make it global
static gint16 fadebuffer[DTMF_FADE_SAMPLES];

bool PulseDtmfGenerator::stream_write_callback(pa_stream *stream, size_t length)
{
    PMTRACE_FUNCTION;
    bool isStopping;
    pthread_mutex_lock(&mutex);
    if (mStatus==AUDIO_STATUS_STOPPING) {
        isStopping = true;
    } else if (mStatus==AUDIO_STATUS_NORMAL) {
        isStopping = false;
    } else {
        PM_LOG_WARNING(MSGID_PULSE_LINK, INIT_KVCOUNT,\
            "stream_write_callback IllegalStatus %d", mStatus);
        pthread_mutex_unlock(&mutex);
        return false;
    }
    gint16* b = dtmf_buffer[mDtmf];
    int samples = length/DTMF_SAMPLE_BYTES_PER_FRAME;
    while (samples>0) {
        int samplesToPlay;
        if (mWritePos+samples>=DTMF_SAMPLE) samplesToPlay = DTMF_SAMPLE-mWritePos;
        else samplesToPlay = samples;
        if (mPlaySamples>0 && mAccumulatedSamples+samplesToPlay>=mPlaySamples) {
            samplesToPlay = mPlaySamples-mAccumulatedSamples;
        }

        if (samplesToPlay>0) {
            int fadeInSamples = 0;
            int normalSamples = samplesToPlay;
            int fadeOutSamples = 0;
            if ((mAudioEffect | AUDIO_EFFECT_FADE_IN)) {
                if (mAccumulatedSamples < DTMF_FADE_SAMPLES) {
                    fadeInSamples = DTMF_FADE_SAMPLES - mAccumulatedSamples;
                    if (fadeInSamples>samplesToPlay) fadeInSamples = samplesToPlay;
                    normalSamples = samplesToPlay - fadeInSamples;
                    gint16 * originalbuffer = b+mWritePos;
                    for (int i=0; i<fadeInSamples; i++) {
                        fadebuffer[i] = originalbuffer[i] *
                                        (mAccumulatedSamples+i) /
                                         DTMF_FADE_SAMPLES;
                    }
                }
            }
            if (fadeInSamples>0) pa_stream_write(stream,
                                                 fadebuffer,
                                                 fadeInSamples*DTMF_SAMPLE_BYTES_PER_FRAME,
                                                 NULL,
                                                 0,
                                                 PA_SEEK_RELATIVE );


            if (normalSamples>0 && (mAudioEffect | AUDIO_EFFECT_FADE_OUT)) {
                if ((mPlaySamples>0 && mAccumulatedSamples + samplesToPlay >
                                       mPlaySamples - DTMF_FADE_SAMPLES) ) {
                    normalSamples = mPlaySamples -
                                    DTMF_FADE_SAMPLES -
                                    mAccumulatedSamples -
                                    fadeInSamples; // could be <0
                    fadeOutSamples = normalSamples>=0?
                                     (samplesToPlay - normalSamples - fadeInSamples) :
                                     (samplesToPlay-fadeInSamples);
                    gint16 * originalbuffer = b+mWritePos+fadeInSamples + normalSamples;
                    if (normalSamples>0) {
                        for (int i=0; i<fadeOutSamples; i++) {
                            fadebuffer[i] = originalbuffer[i] *
                                            (DTMF_FADE_SAMPLES-i) /
                                             DTMF_FADE_SAMPLES;
                        }
                    } else {
                        for (int i=0; i<fadeOutSamples; i++) {
                            fadebuffer[i] = originalbuffer[i] *
                                            (DTMF_FADE_SAMPLES-i-normalSamples) /
                                            DTMF_FADE_SAMPLES;
                        }
                        normalSamples = 0;
                    }
                } else if (isStopping && samples - samplesToPlay < DTMF_FADE_SAMPLES) {
                    fadeOutSamples = samplesToPlay - (samples-DTMF_FADE_SAMPLES); // >0
                    if (fadeOutSamples > normalSamples) fadeOutSamples = normalSamples;
                    normalSamples = normalSamples - fadeOutSamples;
                    gint16 * originalbuffer = b+mWritePos+fadeInSamples + normalSamples;
                    for (int i=0; i<fadeOutSamples; i++) {
                        fadebuffer[i] = originalbuffer[i] *
                                        (samples - samplesToPlay + fadeOutSamples - i) /
                                         DTMF_FADE_SAMPLES;
                    }
                }
            }
            if (normalSamples>0) {
                pa_stream_write(stream,
                                b+mWritePos+fadeInSamples,
                                normalSamples*DTMF_SAMPLE_BYTES_PER_FRAME,
                                NULL,
                                0,
                                PA_SEEK_RELATIVE );
            }
            if (fadeOutSamples>0) {
                pa_stream_write(stream,
                                fadebuffer,
                                fadeOutSamples*DTMF_SAMPLE_BYTES_PER_FRAME,
                                NULL,
                                0,
                                PA_SEEK_RELATIVE );
            }

            mWritePos += samplesToPlay;
            if (mWritePos==DTMF_SAMPLE) mWritePos=0;
            mAccumulatedSamples+=samplesToPlay;
            samples -= samplesToPlay;
        } else {
            isStopping = true;
            break;
        }
    }
    pthread_mutex_unlock(&mutex);
    if (isStopping) {
        return false;
    } else return true;

}

PlaybackThread::PlaybackThread(MixerInterface* mixerCallBack, std::string playbackID)
    : mDataAvailable(false), mFinished(false), mRemaining(0), mLeadIn(0), mSilence(0)
{
    mCallback = mixerCallBack;
    mPlaybackId = playbackID;
    fptr = NULL;
    mStream = NULL;
    mPlayData = NULL;
}

PlaybackThread::~PlaybackThread()
{
    // A playback still running is stopped first: a joinable thread must not
    // be destroyed.
    if (playbackThread.joinable())
        stop();
    releaseStream();
    closeFile();
}

void PlaybackThread::setState(const char *state)
{
    {
        const std::lock_guard<std::mutex> lock(mStateLock);
        playbackState = state;
    }
    PM_LOG_DEBUG(" PlaybackThread playbackState = %s", state);
    playbackStatusChanged(mPlaybackId, state);
}

void PlaybackThread::releaseStream()
{
    const std::lock_guard<std::mutex> lock(mStreamLock);
    if (mStream)
    {
        pa_simple_free(mStream);
        mStream = NULL;
    }
}

void PlaybackThread::closeFile()
{
    if (fptr != nullptr)
    {
        if (fclose(fptr))
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,"PulseAudioLink::playThread: Error closing file");
        fptr = nullptr;
    }
}

bool PlaybackThread::playThread()
{
    // Read and write data in chunks of 1024 bytes
    const size_t dataSize = 1024;
    mPlayData = (uint8_t*)malloc(dataSize);
    if (!mPlayData)
    {
        releaseStream();
        closeFile();
        mDataAvailable = false;
        mFinished = true;
        setState("error");
        return false;
    }
    setState("playing");
    // Silence first, if asked: the stream is open, so an alert has already
    // started lowering the music, and the sound starts once it is down.
    memset(mPlayData, mSilence, dataSize);
    while (mDataAvailable && mLeadIn > 0) {
        const size_t n = std::min(dataSize, mLeadIn);
        mLeadIn -= n;
        if (pa_simple_write(mStream, mPlayData, n, NULL) < 0) {
            mDataAvailable = false;
        }
    }
    bool played = false;
    while (mDataAvailable) {
        // Read data from the file, no further than the samples go: a WAV
        // file can carry other chunks after them.
        size_t n = fread(mPlayData, 1, std::min(dataSize, mRemaining), fptr);
        if (n == 0) {
            played = true;
            break;
        }
        mRemaining -= n;
        // Write data to the stream
        if (pa_simple_write(mStream, mPlayData, n, NULL) < 0) {
            break;
        }
    }
    // The sound has played: let the stream play out and close it now rather
    // than when someone asks for the playback to stop - nobody does for a
    // notification, and the open stream kept its sink busy (and the music
    // lowered under an alert) for as long as audiod ran.
    if (played)
        pa_simple_drain(mStream, NULL);
    releaseStream();
    closeFile();
    free(mPlayData);
    mPlayData = NULL;
    mDataAvailable = false;
    mFinished = true;
    if (played)
        setState("stopped");
    return played;
}

bool PlaybackThread::isFinished() const
{
    return mFinished;
}

bool PlaybackThread::play(const char * samplename, const char * sink, const char * format, int rate, int channels,
                          unsigned leadInMs)
{
    PMTRACE_FUNCTION;
    PM_LOG_DEBUG(" PlaybackThread::play");

    if (nullptr == samplename)
        return false;

    fptr = fopen(samplename, "r");
    if (!fptr)
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: File Open Failed");
        return false;
    }
    pa_sample_spec ss;
    if (std::strncmp(format, "PA_SAMPLE_S16LE", 15) == 0)
        ss.format = PA_SAMPLE_S16LE;
    else if (std::strncmp(format,"PA_SAMPLE_S24LE", 15) == 0)
        ss.format = PA_SAMPLE_S24LE;
    else
        ss.format = PA_SAMPLE_S32LE;
    ss.channels = channels;
    ss.rate = rate;
    mRemaining = SIZE_MAX;

    // A WAV file says its own format and where its samples are; play those,
    // not the header.
    uint8_t header[4096];
    const size_t headerSize = fread(header, 1, sizeof(header), fptr);
    WavHeader::Format wav;
    if (WavHeader::parse(header, headerSize, wav) &&
        fseek(fptr, static_cast<long>(wav.dataOffset), SEEK_SET) == 0)
    {
        ss.format = wav.bitsPerSample == 8 ? PA_SAMPLE_U8 :
                    wav.bitsPerSample == 16 ? PA_SAMPLE_S16LE :
                    wav.bitsPerSample == 24 ? PA_SAMPLE_S24LE : PA_SAMPLE_S32LE;
        ss.channels = static_cast<uint8_t>(wav.channels);
        ss.rate = wav.rate;
        mRemaining = wav.dataSize;
        PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,
                "PulseAudioLink::play: %s is a WAV file: %u-bit, %u channels, %u Hz",
                samplename, wav.bitsPerSample, wav.channels, wav.rate);
    }
    else if (fseek(fptr, 0, SEEK_SET) != 0)
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: could not go back to the start of %s", samplename);
        closeFile();
        return false;
    }

    mSilence = ss.format == PA_SAMPLE_U8 ? 0x80 : 0;
    mLeadIn = DuckPolicy::silenceBytes(leadInMs, ss.rate, static_cast<unsigned>(pa_frame_size(&ss)));
    if (mLeadIn)
        PM_LOG_INFO(MSGID_PULSE_LINK, INIT_KVCOUNT,
                "PulseAudioLink::play: %u ms of silence before %s, while the music goes down",
                leadInMs, samplename);

    mStream = pa_simple_new(NULL, NULL, PA_STREAM_PLAYBACK, sink,
            "playback", &ss, NULL, NULL, NULL);
    if (!mStream)
    {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::play: failed to create stream");
        closeFile();
        const std::lock_guard<std::mutex> lock(mStateLock);
        playbackState = "error";
        return false;
    }
    mDataAvailable = true;
    playbackThread = std::thread(&PlaybackThread::playThread, this);
    return true;
}

bool PlaybackThread::pause()
{
    PM_LOG_DEBUG(" PlaybackThread::pause");
    if (getPlaybackStatus() != "playing")
        return false;
    if (!pa_simple_cork) {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::pause: libpulse-simple has no pa_simple_cork, cannot pause playback");
        return false;
    }
    {
        const std::lock_guard<std::mutex> lock(mStreamLock);
        if (!mStream || pa_simple_cork(mStream, 1, NULL) < 0) {
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                    "PulseAudioLink::pause: Failed to pause stream");
            return false;
        }
    }
    setState("paused");
    return true;
}

bool PlaybackThread::resume()
{
    PM_LOG_DEBUG(" PlaybackThread::resume");
    if (getPlaybackStatus() != "paused")
        return false;
    if (!pa_simple_cork) {
        PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                "PulseAudioLink::resume: libpulse-simple has no pa_simple_cork, cannot resume playback");
        return false;
    }
    {
        const std::lock_guard<std::mutex> lock(mStreamLock);
        if (!mStream || pa_simple_cork(mStream, 0, NULL) < 0) {
            PM_LOG_ERROR(MSGID_PULSE_LINK, INIT_KVCOUNT,\
                    "PulseAudioLink::resume: Failed to resume stream");
            return false;
        }
    }
    setState("playing");
    return true;
}

bool PlaybackThread::stop()
{
    PM_LOG_DEBUG(" PlaybackThread::stop");
    mDataAvailable = false;
    {
        // Drop what is queued so a write waiting for room returns.
        const std::lock_guard<std::mutex> lock(mStreamLock);
        if (mStream)
            pa_simple_flush(mStream, NULL);
    }
    if (playbackThread.joinable())
        playbackThread.join();
    releaseStream();
    closeFile();
    if (getPlaybackStatus() != "stopped")
        setState("stopped");
    return true;
}

std::string PlaybackThread::getPlaybackStatus()
{
    const std::lock_guard<std::mutex> lock(mStateLock);
    return playbackState;
}

void PlaybackThread::playbackStatusChanged(std::string playbackID, std::string state)
{
   mCallback->callBackPlaybackStatusChanged(playbackID, state);
}
