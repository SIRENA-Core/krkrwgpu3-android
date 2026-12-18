// Test-only fake AAudio backend for tests/audio/audio_contract.cpp.
#include "aaudio_fake.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

namespace
{
constexpr int32_t kDefaultFramesPerBurst = 192;
constexpr int32_t kDefaultBufferSizeFrames = 192;
constexpr int32_t kDefaultBufferCapacityFrames = 384;

struct FakeBuilder
{
    aaudio_direction_t direction = AAUDIO_DIRECTION_OUTPUT;
    aaudio_sharing_mode_t sharingMode = AAUDIO_SHARING_MODE_SHARED;
    aaudio_format_t format = AAUDIO_FORMAT_PCM_I16;
    int32_t sampleRate = 0;
    int32_t channelCount = 0;
    aaudio_performance_mode_t performanceMode = AAUDIO_PERFORMANCE_MODE_NONE;
    KrTestAAudioDataCallback dataCallback = nullptr;
    void* dataUserData = nullptr;
    KrTestAAudioErrorCallback errorCallback = nullptr;
    void* errorUserData = nullptr;
};

struct FakeStream
{
    aaudio_direction_t direction = AAUDIO_DIRECTION_OUTPUT;
    aaudio_sharing_mode_t sharingMode = AAUDIO_SHARING_MODE_SHARED;
    aaudio_format_t format = AAUDIO_FORMAT_PCM_I16;
    int32_t sampleRate = 0;
    int32_t channelCount = 0;
    aaudio_performance_mode_t performanceMode = AAUDIO_PERFORMANCE_MODE_NONE;
    KrTestAAudioDataCallback dataCallback = nullptr;
    void* dataUserData = nullptr;
    KrTestAAudioErrorCallback errorCallback = nullptr;
    void* errorUserData = nullptr;

    aaudio_stream_state_t state = AAUDIO_STREAM_STATE_OPEN;
    aaudio_format_t actualFormat = AAUDIO_FORMAT_PCM_I16;
    int32_t actualSampleRate = 0;
    int32_t actualChannelCount = 0;
    int32_t framesPerBurst = kDefaultFramesPerBurst;
    int32_t bufferSizeFrames = kDefaultBufferSizeFrames;
    int32_t bufferCapacityFrames = kDefaultBufferCapacityFrames;
    int32_t xRunCount = 0;
    int64_t framesWritten = 0;
    int64_t framesRead = 0;
    bool closed = false;
};

inline FakeStream* AsStream(AAudioStream* stream)
{
    return reinterpret_cast<FakeStream*>(stream);
}

inline AAudioStream* AsHandle(FakeStream* stream)
{
    return reinterpret_cast<AAudioStream*>(stream);
}

std::mutex g_mu;
std::vector<FakeStream*> g_streams;

int32_t g_openFailRemaining = 0;
bool g_openFailAll = false;
aaudio_result_t g_openFailError = AAUDIO_ERROR_DISCONNECTED;
int32_t g_startFailRemaining = 0;
bool g_startFailAll = false;
aaudio_result_t g_startFailError = AAUDIO_ERROR_DISCONNECTED;
int32_t g_actualRate = 0;
int32_t g_actualChannels = 0;
aaudio_format_t g_actualFormat = AAUDIO_FORMAT_UNSPECIFIED;
int32_t g_framesPerBurst = kDefaultFramesPerBurst;
int32_t g_bufferSizeFrames = kDefaultBufferSizeFrames;
int32_t g_bufferCapacityFrames = kDefaultBufferCapacityFrames;

std::atomic<int32_t> g_openCalls{0};
std::atomic<int32_t> g_closeCalls{0};
std::atomic<int32_t> g_startCalls{0};
std::atomic<int32_t> g_liveStreams{0};
std::atomic<int32_t> g_destroyed{0};

std::mutex g_gateMu;
std::condition_variable g_gateCv;
bool g_blockData = false;
bool g_blockError = false;
int32_t g_entered = 0;

FakeStream* FindStreamLocked(AAudioStream* handle)
{
    if (!handle)
        return nullptr;
    for (FakeStream* stream : g_streams)
    {
        if (AsHandle(stream) == handle)
            return stream;
    }
    return nullptr;
}

aaudio_result_t FakeCreateStreamBuilder(AAudioStreamBuilder** builderOut)
{
    if (!builderOut)
        return AAUDIO_ERROR_NULL;
    *builderOut = reinterpret_cast<AAudioStreamBuilder*>(new FakeBuilder());
    return AAUDIO_OK;
}

aaudio_result_t FakeBuilderDelete(AAudioStreamBuilder* builder)
{
    if (!builder)
        return AAUDIO_ERROR_NULL;
    delete reinterpret_cast<FakeBuilder*>(builder);
    return AAUDIO_OK;
}

void FakeSetDirection(AAudioStreamBuilder* builder, aaudio_direction_t direction)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->direction = direction;
}

void FakeSetSharingMode(AAudioStreamBuilder* builder, aaudio_sharing_mode_t sharingMode)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->sharingMode = sharingMode;
}

void FakeSetFormat(AAudioStreamBuilder* builder, aaudio_format_t format)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->format = format;
}

void FakeSetSampleRate(AAudioStreamBuilder* builder, int32_t sampleRate)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->sampleRate = sampleRate;
}

void FakeSetChannelCount(AAudioStreamBuilder* builder, int32_t channelCount)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->channelCount = channelCount;
}

void FakeSetPerformanceMode(AAudioStreamBuilder* builder, aaudio_performance_mode_t mode)
{
    if (builder)
        reinterpret_cast<FakeBuilder*>(builder)->performanceMode = mode;
}

void FakeSetDataCallback(AAudioStreamBuilder* builder, KrTestAAudioDataCallback callback,
                         void* userData)
{
    if (!builder)
        return;
    FakeBuilder* fake = reinterpret_cast<FakeBuilder*>(builder);
    fake->dataCallback = callback;
    fake->dataUserData = userData;
}

void FakeSetErrorCallback(AAudioStreamBuilder* builder, KrTestAAudioErrorCallback callback,
                          void* userData)
{
    if (!builder)
        return;
    FakeBuilder* fake = reinterpret_cast<FakeBuilder*>(builder);
    fake->errorCallback = callback;
    fake->errorUserData = userData;
}

aaudio_result_t FakeOpenStream(AAudioStreamBuilder* builderHandle, AAudioStream** streamOut)
{
    g_openCalls.fetch_add(1, std::memory_order_relaxed);
    if (!builderHandle || !streamOut)
        return AAUDIO_ERROR_NULL;
    *streamOut = nullptr;
    const FakeBuilder* builder = reinterpret_cast<const FakeBuilder*>(builderHandle);

    std::lock_guard<std::mutex> lock(g_mu);
    if (g_openFailAll || g_openFailRemaining > 0)
    {
        if (g_openFailRemaining > 0)
            --g_openFailRemaining;
        return g_openFailError != AAUDIO_OK ? g_openFailError : AAUDIO_ERROR_DISCONNECTED;
    }

    auto* stream = new FakeStream();
    stream->direction = builder->direction;
    stream->sharingMode = builder->sharingMode;
    stream->format = builder->format;
    stream->sampleRate = builder->sampleRate;
    stream->channelCount = builder->channelCount;
    stream->performanceMode = builder->performanceMode;
    stream->dataCallback = builder->dataCallback;
    stream->dataUserData = builder->dataUserData;
    stream->errorCallback = builder->errorCallback;
    stream->errorUserData = builder->errorUserData;
    stream->state = AAUDIO_STREAM_STATE_OPEN;
    stream->actualSampleRate = g_actualRate > 0 ? g_actualRate : builder->sampleRate;
    stream->actualChannelCount = g_actualChannels > 0 ? g_actualChannels : builder->channelCount;
    stream->actualFormat = g_actualFormat != AAUDIO_FORMAT_UNSPECIFIED ? g_actualFormat
                                                                       : builder->format;
    stream->framesPerBurst = g_framesPerBurst;
    stream->bufferSizeFrames = g_bufferSizeFrames;
    stream->bufferCapacityFrames = g_bufferCapacityFrames;
    g_streams.push_back(stream);
    g_liveStreams.fetch_add(1, std::memory_order_relaxed);
    *streamOut = AsHandle(stream);
    return AAUDIO_OK;
}

aaudio_result_t FakeCloseStream(AAudioStream* handle)
{
    g_closeCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    if (!stream)
        return AAUDIO_ERROR_NULL;
    if (!stream->closed)
    {
        stream->closed = true;
        stream->state = AAUDIO_STREAM_STATE_CLOSED;
        g_liveStreams.fetch_sub(1, std::memory_order_relaxed);
    }
    return AAUDIO_OK;
}

aaudio_result_t FakeRequestStart(AAudioStream* handle)
{
    g_startCalls.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    if (!stream)
        return AAUDIO_ERROR_NULL;
    if (stream->closed)
        return AAUDIO_ERROR_INVALID_STATE;
    if (g_startFailAll || g_startFailRemaining > 0)
    {
        if (g_startFailRemaining > 0)
            --g_startFailRemaining;
        return g_startFailError != AAUDIO_OK ? g_startFailError : AAUDIO_ERROR_DISCONNECTED;
    }
    stream->state = AAUDIO_STREAM_STATE_STARTED;
    return AAUDIO_OK;
}

aaudio_stream_state_t FakeGetState(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->state : AAUDIO_STREAM_STATE_UNKNOWN;
}

aaudio_result_t FakeWaitForStateChange(AAudioStream* handle, aaudio_stream_state_t currentState,
                                       aaudio_stream_state_t* nextState,
                                       int64_t timeoutNanoseconds)
{
    (void)currentState;
    (void)timeoutNanoseconds;
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    if (nextState)
        *nextState = stream ? stream->state : AAUDIO_STREAM_STATE_UNKNOWN;
    return AAUDIO_ERROR_UNIMPLEMENTED;
}

int32_t FakeGetSampleRate(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->actualSampleRate : 0;
}

int32_t FakeGetChannelCount(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->actualChannelCount : 0;
}

int32_t FakeGetFramesPerBurst(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->framesPerBurst : 0;
}

int32_t FakeGetBufferSizeInFrames(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->bufferSizeFrames : 0;
}

int32_t FakeGetBufferCapacityInFrames(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->bufferCapacityFrames : 0;
}

int32_t FakeGetXRunCount(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->xRunCount : 0;
}

int64_t FakeGetFramesWritten(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->framesWritten : 0;
}

int64_t FakeGetFramesRead(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->framesRead : 0;
}

aaudio_result_t FakeGetTimestamp(AAudioStream* handle, clockid_t clockId, int64_t* framePosition,
                                 int64_t* timeNanoseconds)
{
    (void)handle;
    (void)clockId;
    if (framePosition)
        *framePosition = 0;
    if (timeNanoseconds)
        *timeNanoseconds = 0;
    return AAUDIO_ERROR_UNIMPLEMENTED;
}

aaudio_format_t FakeGetFormat(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->actualFormat : AAUDIO_FORMAT_INVALID;
}

aaudio_performance_mode_t FakeGetPerformanceMode(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->performanceMode : AAUDIO_PERFORMANCE_MODE_NONE;
}

const char* FakeConvertResultToText(aaudio_result_t result)
{
    switch (result)
    {
        case AAUDIO_OK:
            return "AAUDIO_OK";
        case AAUDIO_ERROR_DISCONNECTED:
            return "AAUDIO_ERROR_DISCONNECTED";
        case AAUDIO_ERROR_ILLEGAL_ARGUMENT:
            return "AAUDIO_ERROR_ILLEGAL_ARGUMENT";
        case AAUDIO_ERROR_INTERNAL:
            return "AAUDIO_ERROR_INTERNAL";
        case AAUDIO_ERROR_INVALID_STATE:
            return "AAUDIO_ERROR_INVALID_STATE";
        case AAUDIO_ERROR_INVALID_HANDLE:
            return "AAUDIO_ERROR_INVALID_HANDLE";
        case AAUDIO_ERROR_UNIMPLEMENTED:
            return "AAUDIO_ERROR_UNIMPLEMENTED";
        case AAUDIO_ERROR_UNAVAILABLE:
            return "AAUDIO_ERROR_UNAVAILABLE";
        case AAUDIO_ERROR_NO_FREE_HANDLES:
            return "AAUDIO_ERROR_NO_FREE_HANDLES";
        case AAUDIO_ERROR_NO_MEMORY:
            return "AAUDIO_ERROR_NO_MEMORY";
        case AAUDIO_ERROR_NULL:
            return "AAUDIO_ERROR_NULL";
        case AAUDIO_ERROR_TIMEOUT:
            return "AAUDIO_ERROR_TIMEOUT";
        case AAUDIO_ERROR_WOULD_BLOCK:
            return "AAUDIO_ERROR_WOULD_BLOCK";
        case AAUDIO_ERROR_INVALID_FORMAT:
            return "AAUDIO_ERROR_INVALID_FORMAT";
        case AAUDIO_ERROR_OUT_OF_RANGE:
            return "AAUDIO_ERROR_OUT_OF_RANGE";
        case AAUDIO_ERROR_NO_SERVICE:
            return "AAUDIO_ERROR_NO_SERVICE";
        case AAUDIO_ERROR_INVALID_RATE:
            return "AAUDIO_ERROR_INVALID_RATE";
        default:
            return "AAUDIO_ERROR";
    }
}

const char* FakeConvertStreamStateToText(aaudio_stream_state_t state)
{
    switch (state)
    {
        case AAUDIO_STREAM_STATE_UNINITIALIZED:
            return "UNINITIALIZED";
        case AAUDIO_STREAM_STATE_UNKNOWN:
            return "UNKNOWN";
        case AAUDIO_STREAM_STATE_OPEN:
            return "OPEN";
        case AAUDIO_STREAM_STATE_STARTING:
            return "STARTING";
        case AAUDIO_STREAM_STATE_STARTED:
            return "STARTED";
        case AAUDIO_STREAM_STATE_PAUSING:
            return "PAUSING";
        case AAUDIO_STREAM_STATE_PAUSED:
            return "PAUSED";
        case AAUDIO_STREAM_STATE_FLUSHING:
            return "FLUSHING";
        case AAUDIO_STREAM_STATE_FLUSHED:
            return "FLUSHED";
        case AAUDIO_STREAM_STATE_STOPPING:
            return "STOPPING";
        case AAUDIO_STREAM_STATE_STOPPED:
            return "STOPPED";
        case AAUDIO_STREAM_STATE_CLOSING:
            return "CLOSING";
        case AAUDIO_STREAM_STATE_CLOSED:
            return "CLOSED";
        case AAUDIO_STREAM_STATE_DISCONNECTED:
            return "DISCONNECTED";
        default:
            return "UNKNOWN";
    }
}

const KrTestAAudioApi g_api = {
    &FakeCreateStreamBuilder,     &FakeBuilderDelete,
    &FakeSetDirection,            &FakeSetSharingMode,
    &FakeSetFormat,               &FakeSetSampleRate,
    &FakeSetChannelCount,         &FakeSetPerformanceMode,
    &FakeSetDataCallback,         &FakeSetErrorCallback,
    &FakeOpenStream,              &FakeCloseStream,
    &FakeRequestStart,            &FakeGetState,
    &FakeWaitForStateChange,      &FakeGetSampleRate,
    &FakeGetChannelCount,         &FakeGetFramesPerBurst,
    &FakeGetBufferSizeInFrames,   &FakeGetBufferCapacityInFrames,
    &FakeGetXRunCount,            &FakeGetFramesWritten,
    &FakeGetFramesRead,           &FakeGetTimestamp,
    &FakeGetFormat,               &FakeGetPerformanceMode,
    &FakeConvertResultToText,     &FakeConvertStreamStateToText,
};

void SetBlockFlag(bool& flag, int32_t enabled)
{
    std::lock_guard<std::mutex> lock(g_gateMu);
    flag = (enabled != 0);
    if (!flag)
        g_gateCv.notify_all();
}
} // namespace

extern "C"
{
const KrTestAAudioApi* kr_test_aaudio_api()
{
    return &g_api;
}

void kr_test_aaudio_reset()
{
    {
        std::lock_guard<std::mutex> lock(g_gateMu);
        g_blockData = false;
        g_blockError = false;
        g_entered = 0;
        g_gateCv.notify_all();
    }
    std::lock_guard<std::mutex> lock(g_mu);
    for (FakeStream* stream : g_streams)
        delete stream;
    g_streams.clear();
    g_openFailRemaining = 0;
    g_openFailAll = false;
    g_openFailError = AAUDIO_ERROR_DISCONNECTED;
    g_startFailRemaining = 0;
    g_startFailAll = false;
    g_startFailError = AAUDIO_ERROR_DISCONNECTED;
    g_actualRate = 0;
    g_actualChannels = 0;
    g_actualFormat = AAUDIO_FORMAT_UNSPECIFIED;
    g_framesPerBurst = kDefaultFramesPerBurst;
    g_bufferSizeFrames = kDefaultBufferSizeFrames;
    g_bufferCapacityFrames = kDefaultBufferCapacityFrames;
    g_openCalls.store(0, std::memory_order_relaxed);
    g_closeCalls.store(0, std::memory_order_relaxed);
    g_startCalls.store(0, std::memory_order_relaxed);
    g_liveStreams.store(0, std::memory_order_relaxed);
    g_destroyed.store(0, std::memory_order_relaxed);
}

void kr_test_aaudio_set_open_fail(int count, aaudio_result_t error)
{
    std::lock_guard<std::mutex> lock(g_mu);
    if (count < 0)
    {
        g_openFailAll = true;
        g_openFailRemaining = 0;
    }
    else
    {
        g_openFailAll = false;
        g_openFailRemaining = count;
    }
    g_openFailError = error != AAUDIO_OK ? error : AAUDIO_ERROR_DISCONNECTED;
}

void kr_test_aaudio_set_start_fail(int count, aaudio_result_t error)
{
    std::lock_guard<std::mutex> lock(g_mu);
    if (count < 0)
    {
        g_startFailAll = true;
        g_startFailRemaining = 0;
    }
    else
    {
        g_startFailAll = false;
        g_startFailRemaining = count;
    }
    g_startFailError = error != AAUDIO_OK ? error : AAUDIO_ERROR_DISCONNECTED;
}

void kr_test_aaudio_set_actual_rate(int32_t rate)
{
    std::lock_guard<std::mutex> lock(g_mu);
    g_actualRate = rate > 0 ? rate : 0;
}

void kr_test_aaudio_set_actual_channels(int32_t channels)
{
    std::lock_guard<std::mutex> lock(g_mu);
    g_actualChannels = channels > 0 ? channels : 0;
}

void kr_test_aaudio_set_actual_format(aaudio_format_t format)
{
    std::lock_guard<std::mutex> lock(g_mu);
    g_actualFormat = format;
}

void kr_test_aaudio_set_stream_state(AAudioStream* handle, aaudio_stream_state_t state)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    if (stream)
        stream->state = state;
}

void kr_test_aaudio_set_stream_geometry(int32_t frames_per_burst, int32_t buffer_size,
                                        int32_t capacity)
{
    std::lock_guard<std::mutex> lock(g_mu);
    g_framesPerBurst =
        frames_per_burst > 0 ? frames_per_burst : kDefaultFramesPerBurst;
    g_bufferSizeFrames = buffer_size > 0 ? buffer_size : kDefaultBufferSizeFrames;
    g_bufferCapacityFrames = capacity > 0 ? capacity : kDefaultBufferCapacityFrames;
}

int32_t kr_test_aaudio_open_calls()
{
    return g_openCalls.load(std::memory_order_relaxed);
}

int32_t kr_test_aaudio_close_calls()
{
    return g_closeCalls.load(std::memory_order_relaxed);
}

int32_t kr_test_aaudio_request_start_calls()
{
    return g_startCalls.load(std::memory_order_relaxed);
}

int32_t kr_test_aaudio_live_streams()
{
    return g_liveStreams.load(std::memory_order_relaxed);
}

int32_t kr_test_aaudio_total_streams()
{
    std::lock_guard<std::mutex> lock(g_mu);
    return static_cast<int32_t>(g_streams.size());
}

int32_t kr_test_aaudio_buffer_destroyed()
{
    return g_destroyed.load(std::memory_order_relaxed);
}

AAudioStream* kr_test_aaudio_last_stream()
{
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_streams.empty())
        return nullptr;
    return AsHandle(g_streams.back());
}

AAudioStream* kr_test_aaudio_stream_at(int32_t index)
{
    std::lock_guard<std::mutex> lock(g_mu);
    if (index < 0 || static_cast<size_t>(index) >= g_streams.size())
        return nullptr;
    return AsHandle(g_streams[static_cast<size_t>(index)]);
}

bool kr_test_aaudio_stream_closed(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream && stream->closed;
}

int32_t kr_test_aaudio_stream_requested_rate(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->sampleRate : 0;
}

int32_t kr_test_aaudio_stream_requested_channels(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->channelCount : 0;
}

int32_t kr_test_aaudio_stream_requested_mode(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? static_cast<int32_t>(stream->performanceMode) : 0;
}

int32_t kr_test_aaudio_stream_requested_format(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? static_cast<int32_t>(stream->format) : 0;
}

int32_t kr_test_aaudio_stream_requested_direction(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? static_cast<int32_t>(stream->direction) : 0;
}

int32_t kr_test_aaudio_stream_requested_sharing(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? static_cast<int32_t>(stream->sharingMode) : 0;
}

int32_t kr_test_aaudio_stream_state(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? static_cast<int32_t>(stream->state) : 0;
}

int32_t kr_test_aaudio_stream_actual_rate(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->actualSampleRate : 0;
}

int32_t kr_test_aaudio_stream_actual_channels(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->actualChannelCount : 0;
}

KrTestAAudioDataCallback kr_test_aaudio_stream_data_callback(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->dataCallback : nullptr;
}

void* kr_test_aaudio_stream_user_data(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->dataUserData : nullptr;
}

KrTestAAudioErrorCallback kr_test_aaudio_stream_error_callback(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->errorCallback : nullptr;
}

void* kr_test_aaudio_stream_error_user_data(AAudioStream* handle)
{
    std::lock_guard<std::mutex> lock(g_mu);
    FakeStream* stream = FindStreamLocked(handle);
    return stream ? stream->errorUserData : nullptr;
}

int32_t kr_test_aaudio_call_data(AAudioStream* handle, void* audio_data, int32_t num_frames)
{
    KrTestAAudioDataCallback callback = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        FakeStream* stream = FindStreamLocked(handle);
        if (!stream)
            return -1;
        callback = stream->dataCallback;
        userData = stream->dataUserData;
    }
    if (!callback)
        return -1;
    return static_cast<int32_t>(callback(handle, userData, audio_data, num_frames));
}

void kr_test_aaudio_call_error(AAudioStream* handle, aaudio_result_t error)
{
    KrTestAAudioErrorCallback callback = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        FakeStream* stream = FindStreamLocked(handle);
        if (!stream)
            return;
        callback = stream->errorCallback;
        userData = stream->errorUserData;
    }
    if (callback)
        callback(handle, userData, error);
}

void kr_test_aaudio_set_block_data(int32_t enabled)
{
    SetBlockFlag(g_blockData, enabled);
}

void kr_test_aaudio_set_block_error(int32_t enabled)
{
    SetBlockFlag(g_blockError, enabled);
}

bool kr_test_aaudio_wait_entered(int32_t count, int32_t timeout_ms)
{
    std::unique_lock<std::mutex> lock(g_gateMu);
    if (timeout_ms < 0)
        timeout_ms = 0;
    return g_gateCv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                             [count] { return g_entered >= count; });
}

int32_t kr_test_aaudio_entered_count()
{
    std::lock_guard<std::mutex> lock(g_gateMu);
    return g_entered;
}

void kr_test_aaudio_release_blocked()
{
    std::lock_guard<std::mutex> lock(g_gateMu);
    g_blockData = false;
    g_blockError = false;
    g_gateCv.notify_all();
}

void kr_test_aaudio_callback_gate(int32_t is_error)
{
    std::unique_lock<std::mutex> lock(g_gateMu);
    bool& armed = is_error ? g_blockError : g_blockData;
    if (!armed)
        return;
    ++g_entered;
    g_gateCv.notify_all();
    g_gateCv.wait(lock, [&armed] { return !armed; });
}

void kr_test_aaudio_note_buffer_destroyed()
{
    g_destroyed.fetch_add(1, std::memory_order_relaxed);
}
} // extern "C"
