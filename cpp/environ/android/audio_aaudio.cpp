// SDL-free Android audio backend (S6) shared by groups A/B and C.
//
// The AAudio entry points are resolved at runtime with dlopen("libaaudio.so")
// + dlsym so the library never gains a DT_NEEDED dependency on libaaudio.so
// and still loads on devices older than Android 8.0 (API 26). When libaaudio
// is missing TVPCreateSoundBuffer logs an explicit error and returns nullptr.
//
// Each iTVPSoundBuffer owns one AAudio output stream; the system mixes
// concurrent streams. PCM is converted to interleaved S16 into a preallocated
// ring buffer on the producer thread, and the real-time data callback only
// copies from that ring, applies volume/pan, fills silence on underrun and
// updates counters. It never allocates, takes the control lock or calls AAudio
// while holding the ring lock.
//
// Lifecycle and recovery rules:
// - Route switch / disconnect: the control thread (the caller of
//   iTVPSoundBuffer methods) safely closes the old stream and performs a
//   bounded reopen. Unconsumed queue, play position, volume, pan and pause
//   state are preserved; consumed frames are never replayed. If the new actual
//   sample rate differs and the queue is non-empty, the queue and position are
//   cleared and resampling state is reset.
// - Audio focus / background: the engine does not manage platform audio focus
//   directly; the host/TJS controls playback through Pause/Play. Pause keeps
//   the stream software-muted without advancing the queue or position, and
//   focus restoration preserves the same queue/position semantics.
// - Seek / replay: Stop/Reset clear the queue and position and bump the
//   generation; old queued data is never replayed.
// - Reopen failure: bounded retries with explicit logs, pending queue cleared
//   and IsPlaying() false; Play() may start a fresh bounded recovery attempt.
// - Shutdown: Release waits for in-flight callbacks (bounded), closes once and
//   logs the close summary; if a callback does not exit, the object and stream
//   are intentionally retained (deferred) instead of closing/deleting them.

#include "tjsCommHead.h"
#include "PlatformAudio.h"
#include "common/PlatformServices.h"
#include "WaveFormatConverter.h"

#include <aaudio/AAudio.h>
#include <dlfcn.h>

#if defined(KR_TEST_AAUDIO_FAKE)
#include "aaudio_fake.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
using DataCallbackFn =
    aaudio_data_callback_result_t (*)(AAudioStream*, void*, void*, int32_t);
using ErrorCallbackFn = void (*)(AAudioStream*, void*, aaudio_result_t);

struct AAudioApi
{
    void* handle = nullptr;
    bool loaded = false;
    std::string reason;

    aaudio_result_t (*createStreamBuilder)(AAudioStreamBuilder**) = nullptr;
    aaudio_result_t (*builderDelete)(AAudioStreamBuilder*) = nullptr;
    void (*setDirection)(AAudioStreamBuilder*, aaudio_direction_t) = nullptr;
    void (*setSharingMode)(AAudioStreamBuilder*, aaudio_sharing_mode_t) = nullptr;
    void (*setFormat)(AAudioStreamBuilder*, aaudio_format_t) = nullptr;
    void (*setSampleRate)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setChannelCount)(AAudioStreamBuilder*, int32_t) = nullptr;
    void (*setPerformanceMode)(AAudioStreamBuilder*, aaudio_performance_mode_t) = nullptr;
    void (*setDataCallback)(AAudioStreamBuilder*, DataCallbackFn, void*) = nullptr;
    void (*setErrorCallback)(AAudioStreamBuilder*, ErrorCallbackFn, void*) = nullptr;
    aaudio_result_t (*openStream)(AAudioStreamBuilder*, AAudioStream**) = nullptr;
    aaudio_result_t (*closeStream)(AAudioStream*) = nullptr;
    aaudio_result_t (*requestStart)(AAudioStream*) = nullptr;
    aaudio_stream_state_t (*getState)(AAudioStream*) = nullptr;
    aaudio_result_t (*waitForStateChange)(AAudioStream*, aaudio_stream_state_t,
                                          aaudio_stream_state_t*, int64_t) = nullptr;
    int32_t (*getSampleRate)(AAudioStream*) = nullptr;
    int32_t (*getChannelCount)(AAudioStream*) = nullptr;
    int32_t (*getFramesPerBurst)(AAudioStream*) = nullptr;
    int32_t (*getBufferSizeInFrames)(AAudioStream*) = nullptr;
    int32_t (*getBufferCapacityInFrames)(AAudioStream*) = nullptr;
    int32_t (*getXRunCount)(AAudioStream*) = nullptr;
    int64_t (*getFramesWritten)(AAudioStream*) = nullptr;
    int64_t (*getFramesRead)(AAudioStream*) = nullptr;
    aaudio_result_t (*getTimestamp)(AAudioStream*, clockid_t, int64_t*, int64_t*) = nullptr;
    aaudio_format_t (*getFormat)(AAudioStream*) = nullptr;
    aaudio_performance_mode_t (*getPerformanceMode)(AAudioStream*) = nullptr;
    const char* (*convertResultToText)(aaudio_result_t) = nullptr;
    const char* (*convertStreamStateToText)(aaudio_stream_state_t) = nullptr;
};

template <typename Fn>
bool LoadRequired(void* handle, const char* name, Fn& out, std::string& missing)
{
    void* sym = dlsym(handle, name);
    if (!sym)
    {
        missing = name;
        return false;
    }
    out = reinterpret_cast<Fn>(sym);
    return true;
}

template <typename Fn>
void LoadOptional(void* handle, const char* name, Fn& out)
{
    void* sym = dlsym(handle, name);
    out = sym ? reinterpret_cast<Fn>(sym) : nullptr;
}

AAudioApi& GetApi()
{
    static AAudioApi api;
    return api;
}

std::once_flag& ApiOnce()
{
    static std::once_flag once;
    return once;
}

void LoadAAudioOnce()
{
    AAudioApi& api = GetApi();
    api.reason.clear();

#if defined(KR_TEST_AAUDIO_FAKE)
    const KrTestAAudioApi* fake = kr_test_aaudio_api();
    api.createStreamBuilder = fake->createStreamBuilder;
    api.builderDelete = fake->builderDelete;
    api.setDirection = fake->setDirection;
    api.setSharingMode = fake->setSharingMode;
    api.setFormat = fake->setFormat;
    api.setSampleRate = fake->setSampleRate;
    api.setChannelCount = fake->setChannelCount;
    api.setPerformanceMode = fake->setPerformanceMode;
    api.setDataCallback = fake->setDataCallback;
    api.setErrorCallback = fake->setErrorCallback;
    api.openStream = fake->openStream;
    api.closeStream = fake->closeStream;
    api.requestStart = fake->requestStart;
    api.getState = fake->getState;
    api.waitForStateChange = fake->waitForStateChange;
    api.getSampleRate = fake->getSampleRate;
    api.getChannelCount = fake->getChannelCount;
    api.getFramesPerBurst = fake->getFramesPerBurst;
    api.getBufferSizeInFrames = fake->getBufferSizeInFrames;
    api.getBufferCapacityInFrames = fake->getBufferCapacityInFrames;
    api.getXRunCount = fake->getXRunCount;
    api.getFramesWritten = fake->getFramesWritten;
    api.getFramesRead = fake->getFramesRead;
    api.getTimestamp = fake->getTimestamp;
    api.getFormat = fake->getFormat;
    api.getPerformanceMode = fake->getPerformanceMode;
    api.convertResultToText = fake->convertResultToText;
    api.convertStreamStateToText = fake->convertStreamStateToText;
    api.handle = reinterpret_cast<void*>(1);
    api.loaded = true;
#else
    void* handle = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
    if (!handle)
    {
        const char* err = dlerror();
        api.reason = err && *err ? err : "dlopen(libaaudio.so) failed";
        api.loaded = false;
        krkrwgpu3::native::LogError(
            "AAudio unavailable: %s (requires Android 8.0 / API 26)", api.reason.c_str());
        return;
    }
    api.handle = handle;

    std::string missing;
    bool ok = true;
    ok &= LoadRequired(handle, "AAudio_createStreamBuilder", api.createStreamBuilder, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_delete", api.builderDelete, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setDirection", api.setDirection, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setSharingMode", api.setSharingMode, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setFormat", api.setFormat, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setSampleRate", api.setSampleRate, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setChannelCount", api.setChannelCount, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setPerformanceMode", api.setPerformanceMode,
                       missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setDataCallback", api.setDataCallback, missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_setErrorCallback", api.setErrorCallback,
                       missing);
    ok &= LoadRequired(handle, "AAudioStreamBuilder_openStream", api.openStream, missing);
    ok &= LoadRequired(handle, "AAudioStream_close", api.closeStream, missing);
    ok &= LoadRequired(handle, "AAudioStream_requestStart", api.requestStart, missing);
    ok &= LoadRequired(handle, "AAudioStream_getState", api.getState, missing);
    ok &= LoadRequired(handle, "AAudioStream_getSampleRate", api.getSampleRate, missing);
    ok &= LoadRequired(handle, "AAudioStream_getChannelCount", api.getChannelCount, missing);
    ok &= LoadRequired(handle, "AAudioStream_getFramesPerBurst", api.getFramesPerBurst, missing);
    ok &= LoadRequired(handle, "AAudioStream_getBufferSizeInFrames", api.getBufferSizeInFrames,
                       missing);
    ok &= LoadRequired(handle, "AAudioStream_getFramesWritten", api.getFramesWritten, missing);
    ok &= LoadRequired(handle, "AAudioStream_getFramesRead", api.getFramesRead, missing);

    LoadOptional(handle, "AAudioStream_waitForStateChange", api.waitForStateChange);
    LoadOptional(handle, "AAudioStream_getBufferCapacityInFrames", api.getBufferCapacityInFrames);
    LoadOptional(handle, "AAudioStream_getXRunCount", api.getXRunCount);
    LoadOptional(handle, "AAudioStream_getTimestamp", api.getTimestamp);
    LoadOptional(handle, "AAudioStream_getFormat", api.getFormat);
    LoadOptional(handle, "AAudioStream_getPerformanceMode", api.getPerformanceMode);
    LoadOptional(handle, "AAudio_convertResultToText", api.convertResultToText);
    LoadOptional(handle, "AAudio_convertStreamStateToText", api.convertStreamStateToText);

    if (!ok)
    {
        api.reason = "missing symbol " + missing;
        api.loaded = false;
        krkrwgpu3::native::LogError(
            "AAudio unavailable: %s (requires Android 8.0 / API 26)", api.reason.c_str());
        return;
    }

    api.loaded = true;
#endif
}

bool EnsureAAudioLoaded()
{
    std::call_once(ApiOnce(), LoadAAudioOnce);
    return GetApi().loaded;
}

const char* ResultText(aaudio_result_t result)
{
    const AAudioApi& api = GetApi();
    if (api.convertResultToText)
        return api.convertResultToText(result);
    return "unknown";
}

const char* ModeName(aaudio_performance_mode_t mode)
{
    switch (mode)
    {
        case AAUDIO_PERFORMANCE_MODE_LOW_LATENCY:
            return "low_latency";
        case AAUDIO_PERFORMANCE_MODE_POWER_SAVING:
            return "power_saving";
        case AAUDIO_PERFORMANCE_MODE_NONE:
            return "none";
        default:
            return "unknown";
    }
}

constexpr int kCallbackDrainMs = 400;
constexpr int kPostCloseDrainMs = 50;
constexpr int kReopenAttempts = 3;
constexpr int kReopenBackoffMs[kReopenAttempts - 1] = {20, 60};
constexpr uint32_t kMaxSampleRate = 192000;

bool ValidateWaveFormat(const tTVPWaveFormat& fmt, std::string& reason,
                        uint32_t& bytesPerSample)
{
    if (fmt.Channels != 1 && fmt.Channels != 2)
    {
        reason = "unsupported channels (only mono/stereo)";
        return false;
    }
    if (fmt.SamplesPerSec == 0 || fmt.SamplesPerSec > 192000)
    {
        reason = "unsupported sample rate";
        return false;
    }
    if (fmt.BitsPerSample != 8 && fmt.BitsPerSample != 16 && fmt.BitsPerSample != 32)
    {
        reason = "unsupported bits per sample (8/16/32 only)";
        return false;
    }
    if (fmt.IsFloat && fmt.BitsPerSample != 32)
    {
        reason = "float PCM must be 32-bit";
        return false;
    }
    uint32_t expectedBytes = fmt.BitsPerSample / 8;
    if (fmt.BytesPerSample != 0 && fmt.BytesPerSample != expectedBytes)
    {
        reason = "bytes/sample does not match bits per sample";
        return false;
    }
    bytesPerSample = expectedBytes;
    return true;
}

inline int16_t ScaleClamp16(float value)
{
    if (value >= 32767.0f)
        return 32767;
    if (value <= -32768.0f)
        return -32768;
    return static_cast<int16_t>(value);
}

void ApplyGainFromRing(int16_t* dst, const int16_t* src, uint32_t frames, uint32_t channels,
                       float volume, float pan)
{
    const size_t samples = static_cast<size_t>(frames) * channels;
    if (volume == 1.0f && (channels == 1 || pan == 0.0f))
    {
        std::memcpy(dst, src, samples * sizeof(int16_t));
        return;
    }
    if (channels == 1)
    {
        for (size_t i = 0; i < samples; ++i)
            dst[i] = ScaleClamp16(static_cast<float>(src[i]) * volume);
        return;
    }
    float leftGain = volume;
    float rightGain = volume;
    if (pan > 0.0f)
        leftGain *= (1.0f - pan);
    else if (pan < 0.0f)
        rightGain *= (1.0f + pan);
    for (uint32_t frame = 0; frame < frames; ++frame)
    {
        const size_t index = static_cast<size_t>(frame) * 2;
        const int16_t left = src[index];
        const int16_t right = src[index + 1];
        dst[index] = ScaleClamp16(static_cast<float>(left) * leftGain);
        dst[index + 1] = ScaleClamp16(static_cast<float>(right) * rightGain);
    }
}

class tTVPSoundBufferAAudio : public iTVPSoundBuffer
{
public:
    tTVPSoundBufferAAudio(const tTVPWaveFormat& fmt, int bufcount)
      : _format(fmt),
        _bufCount(bufcount),
        _sourceRate(fmt.SamplesPerSec),
        _channels(fmt.Channels),
        _isFloat(fmt.IsFloat),
        _bytesPerSample(fmt.BytesPerSample ? fmt.BytesPerSample : fmt.BitsPerSample / 8),
        _sourceFrameBytes(_bytesPerSample * _channels),
        _sourceIsS16(!fmt.IsFloat && fmt.BitsPerSample == 16 &&
                     (fmt.BytesPerSample ? fmt.BytesPerSample : 2) == 2)
    {
    }

    ~tTVPSoundBufferAAudio() override
    {
        // Release() closes the stream before deleting, and Init() closes a
        // mismatched stream before TVPCreateSoundBuffer deletes the object.
        // If ShutdownStream() deferred, the object is intentionally leaked and
        // this destructor does not run.
        _closing.store(true, std::memory_order_release);
        _playing.store(false, std::memory_order_release);
        _activeStream.store(nullptr, std::memory_order_release);
#if defined(KR_TEST_AAUDIO_FAKE)
        kr_test_aaudio_note_buffer_destroyed();
#endif
    }

    bool Init() override
    {
        std::string reason;
        uint32_t bytesPerSample = 0;
        if (_bufCount <= 0 || _bufCount > 256)
        {
            krkrwgpu3::native::LogError("AAudio open failed: invalid buffer count %d", _bufCount);
            return false;
        }
        if (!ValidateWaveFormat(_format, reason, bytesPerSample))
        {
            krkrwgpu3::native::LogError(
                "AAudio open failed: invalid format rate=%u channels=%u bits=%u bytes=%u "
                "float=%d (%s)",
                static_cast<unsigned>(_format.SamplesPerSec),
                static_cast<unsigned>(_format.Channels),
                static_cast<unsigned>(_format.BitsPerSample),
                static_cast<unsigned>(_format.BytesPerSample), _format.IsFloat ? 1 : 0,
                reason.c_str());
            return false;
        }
        _bytesPerSample = bytesPerSample;
        _format.BytesPerSample = bytesPerSample;
        _sourceFrameBytes = _bytesPerSample * _channels;

        if (!EnsureAAudioLoaded())
        {
            krkrwgpu3::native::LogError("AAudio open failed: AAudio unavailable: %s",
                                       GetApi().reason.c_str());
            return false;
        }

        const AAudioApi& api = GetApi();
        AAudioStream* stream = nullptr;
        aaudio_result_t result = AAUDIO_OK;
        const uint32_t sourceRate = _sourceRate;

        if (TryOpenStream(sourceRate, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, &stream, &result))
            goto opened;

        krkrwgpu3::native::LogWarn(
            "AAudio open retry: rate=%u mode=none reason=%d (%s)",
            static_cast<unsigned>(sourceRate), static_cast<int>(result), ResultText(result));
        if (TryOpenStream(sourceRate, AAUDIO_PERFORMANCE_MODE_NONE, &stream, &result))
            goto opened;

        if (sourceRate != 48000)
        {
            krkrwgpu3::native::LogWarn(
                "AAudio rate fallback: source=%u retry=48000 reason=%d (%s)",
                static_cast<unsigned>(sourceRate), static_cast<int>(result),
                ResultText(result));
            if (TryOpenStream(48000, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, &stream, &result))
                goto opened;
            krkrwgpu3::native::LogWarn(
                "AAudio open retry: rate=48000 mode=none reason=%d (%s)",
                static_cast<int>(result), ResultText(result));
            if (TryOpenStream(48000, AAUDIO_PERFORMANCE_MODE_NONE, &stream, &result))
                goto opened;
        }

        krkrwgpu3::native::LogError(
            "AAudio open failed: rate=%u channels=%u bits=%u float=%d result=%d (%s)",
            static_cast<unsigned>(sourceRate), static_cast<unsigned>(_channels),
            static_cast<unsigned>(_format.BitsPerSample), _isFloat ? 1 : 0,
            static_cast<int>(result), ResultText(result));
        return false;

    opened:
        _stream = stream;
        int32_t actualRate = 0;
        int32_t actualChannels = 0;
        aaudio_result_t mismatchResult = AAUDIO_OK;
        if (!ValidateOpenedStream(_stream, sourceRate, actualRate, actualChannels,
                                  mismatchResult))
        {
            (void)mismatchResult;
            api.closeStream(_stream);
            _stream = nullptr;
            return false;
        }

        _streamRate = static_cast<uint32_t>(actualRate);
        if (_streamRate != _sourceRate)
        {
            krkrwgpu3::native::LogWarn("AAudio rate fallback: source=%u stream=%u",
                                      static_cast<unsigned>(_sourceRate),
                                      static_cast<unsigned>(_streamRate));
            _resampling = true;
            _resamplePos = 0.0;
        }

        _framesPerBurst = api.getFramesPerBurst(_stream);
        _bufferSizeFrames = api.getBufferSizeInFrames(_stream);
        _bufferCapacityFrames = api.getBufferCapacityInFrames
                                    ? api.getBufferCapacityInFrames(_stream)
                                    : _bufferSizeFrames;
        if (_framesPerBurst <= 0)
            _framesPerBurst = 0;
        if (_bufferSizeFrames <= 0)
            _bufferSizeFrames = _framesPerBurst;

        aaudio_performance_mode_t actualMode = AAUDIO_PERFORMANCE_MODE_NONE;
        if (api.getPerformanceMode)
            actualMode = api.getPerformanceMode(_stream);

        // Fixed preallocated ring: at least 256 KiB, or 8 KiB per queued
        // block when bufcount is large. TJS WaveSoundBuffer uses 4 blocks of
        // rate/8 frames (<= 96 KiB for 48 kHz stereo) and the video audio
        // buffer uses 8; 256 KiB leaves ample headroom without allocation in
        // the callback.
        const uint64_t ringBytes =
            std::max<uint64_t>(256ull * 1024ull,
                               static_cast<uint64_t>(_bufCount) * 8ull * 1024ull);
        const uint32_t ringFrames = static_cast<uint32_t>(
            std::max<uint64_t>(4096ull, ringBytes / (static_cast<uint64_t>(_channels) * 2ull)));
        _ring.assign(static_cast<size_t>(ringFrames) * _channels, 0);
        _ringCapacityFrames = ringFrames;
        _ringHead = _ringTail = 0;
        _ringUsedFrames = 0;
        _blockFrames.assign(static_cast<size_t>(_bufCount), 0);
        _blockHead = _blockTail = 0;
        _blockCount = 0;
        _blockOffset = 0;
        _processedBlocks = 0;

        // Producer scratch (only touched by AppendBuffer).
        const uint32_t reserveFrames =
            std::max<uint32_t>(8192u, _sourceRate / 4u);
        _convertScratch.assign(static_cast<size_t>(reserveFrames) * _channels, 0);

        // Callback scratch for the defensive null-audioData case; allocated
        // once here and kept until destruction.
        uint32_t scratchFrames = 4096;
        if (_bufferCapacityFrames > 0 &&
            static_cast<uint32_t>(_bufferCapacityFrames) > scratchFrames)
            scratchFrames = static_cast<uint32_t>(_bufferCapacityFrames);
        _callbackScratchFrames = scratchFrames;
        _callbackScratch.assign(static_cast<size_t>(scratchFrames) * _channels, 0);

        _opened = true;
        const aaudio_performance_mode_t loggedMode =
            api.getPerformanceMode ? actualMode
                                   : (_perfModeUsed >= 0
                                          ? static_cast<aaudio_performance_mode_t>(_perfModeUsed)
                                          : AAUDIO_PERFORMANCE_MODE_NONE);
        krkrwgpu3::native::LogInfo(
            "AAudio open rate=%d channels=%d bursts=%d bufferFrames=%d mode=%s", actualRate,
            actualChannels, _framesPerBurst, _bufferSizeFrames, ModeName(loggedMode));
        if (_framesPerBurst <= 0 && _bufferSizeFrames <= 0)
        {
            krkrwgpu3::native::LogWarn("AAudio latency unavailable: bursts=0 bufferFrames=0");
        }
        _activeStream.store(_stream, std::memory_order_release);
        return true;
    }

    void Release() override
    {
        bool safe = false;
        {
            std::lock_guard<std::mutex> ctl(_controlMtx);
            safe = ShutdownStream();
        }
        if (safe)
            delete this;
    }

    void Play() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        if (_closing.load(std::memory_order_acquire))
            return;
        if (_reopenFailed.load(std::memory_order_acquire))
        {
            // Allow a fresh bounded reopen attempt after a previous failure;
            // the pending queue was already cleared, so old data cannot replay.
            _reopenFailed.store(false, std::memory_order_release);
            _needsReopen.store(true, std::memory_order_release);
        }
        MaybeRecoverLocked();
        if (_closing.load(std::memory_order_acquire) || !_stream ||
            _streamError.load(std::memory_order_acquire) ||
            _needsReopen.load(std::memory_order_acquire))
            return;
        if (_playing.load(std::memory_order_acquire))
            return;
        const AAudioApi& api = GetApi();
        const aaudio_stream_state_t state = api.getState(_stream);
        if (state == AAUDIO_STREAM_STATE_STARTED ||
            state == AAUDIO_STREAM_STATE_STARTING)
        {
            _playing.store(true, std::memory_order_release);
            return;
        }
        // The stream only needs an AAudio start on the first Play (or if the
        // device stopped it); pause/resume thereafter is a callback flag so
        // the stream never enters an asynchronous PAUSING transition.
        _playing.store(true, std::memory_order_release);
        aaudio_result_t result = api.requestStart(_stream);
        if (result != AAUDIO_OK)
        {
            _playing.store(false, std::memory_order_release);
            if (result != AAUDIO_ERROR_INVALID_STATE)
            {
                krkrwgpu3::native::LogWarn("AAudio start failed result=%d (%s)",
                                          static_cast<int>(result), ResultText(result));
            }
        }
    }

    void Pause() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        // Software pause: the callback outputs silence without consuming the
        // queue or advancing the play position. AAudio requestPause is not
        // used because some devices stall in PAUSING and time out on restart.
        _playing.store(false, std::memory_order_release);
    }

    void Stop() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        _playing.store(false, std::memory_order_release);
        uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lk(_mtx);
            generation = ClearQueueLocked();
        }
        if (generation != 0)
        {
            krkrwgpu3::native::LogInfo("AAudio reset gen=%llu",
                                      static_cast<unsigned long long>(generation));
        }
    }

    void Reset() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lk(_mtx);
            generation = ClearQueueLocked();
        }
        if (generation != 0)
        {
            krkrwgpu3::native::LogInfo("AAudio reset gen=%llu",
                                      static_cast<unsigned long long>(generation));
        }
    }

    bool IsPlaying() override
    {
        return _playing.load(std::memory_order_acquire) &&
               !_streamError.load(std::memory_order_acquire) &&
               !_needsReopen.load(std::memory_order_acquire) &&
               !_closing.load(std::memory_order_acquire) &&
               _activeStream.load(std::memory_order_acquire) != nullptr;
    }

    void SetVolume(float v) override
    {
        if (v < 0.0f)
            v = 0.0f;
        _volume.store(v, std::memory_order_relaxed);
    }

    float GetVolume() override { return _volume.load(std::memory_order_relaxed); }

    void SetPan(float v) override
    {
        if (v < -1.0f)
            v = -1.0f;
        if (v > 1.0f)
            v = 1.0f;
        _pan.store(v, std::memory_order_relaxed);
    }

    float GetPan() override { return _pan.load(std::memory_order_relaxed); }

    void AppendBuffer(const void* buf, unsigned int len) override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        MaybeRecoverLocked();
        if (!buf || len == 0 || _sourceFrameBytes == 0)
            return;
        const uint32_t sourceFrames = len / _sourceFrameBytes;
        if (sourceFrames == 0)
            return;
        if (_closing.load(std::memory_order_acquire) || !_stream ||
            _streamError.load(std::memory_order_acquire) ||
            _needsReopen.load(std::memory_order_acquire) ||
            _reopenFailed.load(std::memory_order_acquire))
            return;

        std::lock_guard<std::mutex> lk(_mtx);
        if (_closing.load(std::memory_order_relaxed))
            return;
        if (_blockCount >= static_cast<uint32_t>(_bufCount))
            return;

        const int16_t* sourceS16 = nullptr;
        if (_sourceIsS16)
        {
            sourceS16 = static_cast<const int16_t*>(buf);
        }
        else
        {
            const size_t need = static_cast<size_t>(sourceFrames) * _channels;
            if (_convertScratch.size() < need)
                _convertScratch.resize(need);
            TVPConvertPCMTo16bits(_convertScratch.data(), buf, _format,
                                  static_cast<tjs_int>(sourceFrames), false);
            sourceS16 = _convertScratch.data();
        }

        uint32_t outFrames = sourceFrames;
        const int16_t* outData = sourceS16;
        double savedResamplePos = _resamplePos;
        if (_resampling)
        {
            const double ratio =
                static_cast<double>(_sourceRate) / static_cast<double>(_streamRate);
            const uint32_t maxOut =
                static_cast<uint32_t>(std::ceil(static_cast<double>(sourceFrames) / ratio)) + 2u;
            const size_t need = static_cast<size_t>(maxOut) * _channels;
            if (_resampleScratch.size() < need)
                _resampleScratch.resize(need);
            double pos = _resamplePos;
            uint32_t out = 0;
            while (out < maxOut)
            {
                const int i = static_cast<int>(std::floor(pos));
                if (i >= static_cast<int>(sourceFrames))
                    break;
                const int i2 = (i + 1 < static_cast<int>(sourceFrames)) ? i + 1 : i;
                const float frac = static_cast<float>(pos - static_cast<double>(i));
                if (_channels == 1)
                {
                    const float a = static_cast<float>(sourceS16[i]);
                    const float b = static_cast<float>(sourceS16[i2]);
                    _resampleScratch[out] =
                        ScaleClamp16(a + (b - a) * frac);
                }
                else
                {
                    const size_t baseIn = static_cast<size_t>(i) * 2;
                    const size_t baseIn2 = static_cast<size_t>(i2) * 2;
                    const size_t baseOut = static_cast<size_t>(out) * 2;
                    for (uint32_t ch = 0; ch < 2; ++ch)
                    {
                        const float a = static_cast<float>(sourceS16[baseIn + ch]);
                        const float b = static_cast<float>(sourceS16[baseIn2 + ch]);
                        _resampleScratch[baseOut + ch] =
                            ScaleClamp16(a + (b - a) * frac);
                    }
                }
                ++out;
                pos += ratio;
            }
            _resamplePos = pos - static_cast<double>(sourceFrames);
            if (_resamplePos < 0.0)
                _resamplePos = 0.0;
            outFrames = out;
            outData = _resampleScratch.data();
        }

        const uint32_t freeFrames = _ringCapacityFrames - _ringUsedFrames;
        if (outFrames > freeFrames)
        {
            // Ring full: reject the whole append and keep queue counts intact.
            _resamplePos = savedResamplePos;
            return;
        }
        if (outFrames > 0)
        {
            const uint32_t first = std::min(outFrames, _ringCapacityFrames - _ringTail);
            std::memcpy(_ring.data() + static_cast<size_t>(_ringTail) * _channels, outData,
                        static_cast<size_t>(first) * _channels * sizeof(int16_t));
            if (outFrames > first)
            {
                std::memcpy(_ring.data(),
                            outData + static_cast<size_t>(first) * _channels,
                            static_cast<size_t>(outFrames - first) * _channels *
                                sizeof(int16_t));
            }
            _ringTail = (_ringTail + outFrames) % _ringCapacityFrames;
            _ringUsedFrames += outFrames;
        }
        _blockFrames[_blockTail] = outFrames;
        _blockTail = (_blockTail + 1u) % static_cast<uint32_t>(_bufCount);
        ++_blockCount;
        _submittedFrames.fetch_add(sourceFrames, std::memory_order_relaxed);
    }

    bool IsBufferValid() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        MaybeRecoverLocked();
        std::lock_guard<std::mutex> lk(_mtx);
        if (_processedBlocks > 0)
            return true;
        return (_processedBlocks + _blockCount) < static_cast<uint32_t>(_bufCount);
    }

    bool IsValidFormat(tTVPWaveFormat& fmt) override
    {
        return _format.SamplesPerSec == fmt.SamplesPerSec &&
               _format.BitsPerSample == fmt.BitsPerSample &&
               _format.Channels == fmt.Channels;
    }

    tjs_uint GetCurrentPlaySamples() override
    {
        uint64_t frames = _positionStreamFrames.load(std::memory_order_relaxed);
        if (_streamRate != 0 && _streamRate != _sourceRate)
        {
            frames = static_cast<uint64_t>(
                static_cast<unsigned long long>(frames) * _sourceRate / _streamRate);
        }
        return static_cast<tjs_uint>(frames);
    }

    tjs_uint GetLatencySamples() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        MaybeRecoverLocked();
        return static_cast<tjs_uint>(LatencyFramesLocked());
    }

    float GetLatencySeconds() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        MaybeRecoverLocked();
        const uint32_t frames = LatencyFramesLocked();
        if (_streamRate == 0 || frames == 0)
            return 0.0f;
        return static_cast<float>(frames) / static_cast<float>(_streamRate);
    }

    int GetRemainBuffers() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        MaybeRecoverLocked();
        std::lock_guard<std::mutex> lk(_mtx);
        return static_cast<int>(_blockCount);
    }

    void SetPosition(float x, float y, float z) override
    {
        // Not implemented (matches the previous SDL backend; TJS routes pan
        // through this 3D position setter but has no 3D panning here).
        (void)x;
        (void)y;
        (void)z;
    }

private:
    bool TryOpenStream(uint32_t rate, aaudio_performance_mode_t mode, AAudioStream** streamOut,
                       aaudio_result_t* resultOut)
    {
        const AAudioApi& api = GetApi();
        *streamOut = nullptr;
        *resultOut = AAUDIO_OK;
        AAudioStreamBuilder* builder = nullptr;
        aaudio_result_t result = api.createStreamBuilder(&builder);
        if (result != AAUDIO_OK || !builder)
        {
            *resultOut = result != AAUDIO_OK ? result : AAUDIO_ERROR_NULL;
            return false;
        }
        api.setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        api.setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        api.setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        api.setSampleRate(builder, static_cast<int32_t>(rate));
        api.setChannelCount(builder, static_cast<int32_t>(_channels));
        api.setPerformanceMode(builder, mode);
        api.setDataCallback(builder, &tTVPSoundBufferAAudio::DataCallbackThunk, this);
        api.setErrorCallback(builder, &tTVPSoundBufferAAudio::ErrorCallbackThunk, this);
        AAudioStream* stream = nullptr;
        result = api.openStream(builder, &stream);
        api.builderDelete(builder);
        if (result != AAUDIO_OK || !stream)
        {
            *resultOut = result != AAUDIO_OK ? result : AAUDIO_ERROR_NULL;
            return false;
        }
        _perfModeUsed = static_cast<int>(mode);
        *streamOut = stream;
        return true;
    }

    bool ValidateOpenedStream(AAudioStream* stream, uint32_t defaultRate, int32_t& actualRateOut,
                              int32_t& actualChannelsOut, aaudio_result_t& errorResult)
    {
        const AAudioApi& api = GetApi();
        int32_t actualRate = api.getSampleRate(stream);
        int32_t actualChannels = api.getChannelCount(stream);
        if (actualRate <= 0)
            actualRate = static_cast<int32_t>(defaultRate);
        if (actualChannels <= 0)
            actualChannels = static_cast<int32_t>(_channels);
        if (actualChannels != static_cast<int32_t>(_channels))
        {
            krkrwgpu3::native::LogError(
                "AAudio open failed: channel mismatch requested=%u actual=%d",
                static_cast<unsigned>(_channels), actualChannels);
            errorResult = AAUDIO_ERROR_ILLEGAL_ARGUMENT;
            return false;
        }
        if (api.getFormat)
        {
            aaudio_format_t actualFormat = api.getFormat(stream);
            if (actualFormat != AAUDIO_FORMAT_PCM_I16)
            {
                krkrwgpu3::native::LogError(
                    "AAudio open failed: format mismatch requested=I16 actual=%d",
                    static_cast<int>(actualFormat));
                errorResult = AAUDIO_ERROR_INVALID_FORMAT;
                return false;
            }
        }
        actualRateOut = actualRate;
        actualChannelsOut = actualChannels;
        errorResult = AAUDIO_OK;
        return true;
    }

    bool WaitCallbacksIdle(int timeoutMs)
    {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;)
        {
            if (_callbackActive.load(std::memory_order_acquire) == 0)
            {
                // Re-check after yielding so a callback that just entered
                // cannot race the close.
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (_callbackActive.load(std::memory_order_acquire) == 0)
                    return true;
            }
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void LogCloseSummary()
    {
        if (_closeSummaryLogged || !_opened)
            return;
        _closeSummaryLogged = true;
        const uint64_t submitted = _submittedFrames.load(std::memory_order_relaxed);
        const uint64_t streamPlayed = _consumedStreamFrames.load(std::memory_order_relaxed);
        uint64_t played = streamPlayed;
        if (_streamRate != 0 && _streamRate != _sourceRate)
        {
            played = static_cast<uint64_t>(
                static_cast<unsigned long long>(streamPlayed) * _sourceRate / _streamRate);
        }
        const uint64_t underruns = _underruns.load(std::memory_order_relaxed);
        const uint64_t underrunFrames = _underrunFrames.load(std::memory_order_relaxed);
        krkrwgpu3::native::LogInfo(
            "AAudio close submitted=%llu played=%llu underruns=%llu "
            "underrunFrames=%llu latencyMs=%.2f",
            static_cast<unsigned long long>(submitted),
            static_cast<unsigned long long>(played),
            static_cast<unsigned long long>(underruns),
            static_cast<unsigned long long>(underrunFrames), CachedLatencyMsLocked());
    }

    // Caller holds _controlMtx. Idempotent: repeats after success return true
    // without closing again; a deferred wait returns false and keeps the
    // object (and stream) alive for late callbacks.
    bool ShutdownStream()
    {
        _closing.store(true, std::memory_order_release);
        _playing.store(false, std::memory_order_release);
        _activeStream.store(nullptr, std::memory_order_release);
        if (_stream)
        {
            const AAudioApi& api = GetApi();
            if (!WaitCallbacksIdle(kCallbackDrainMs))
            {
                const int active = _callbackActive.load(std::memory_order_acquire);
                const int state = static_cast<int>(api.getState(_stream));
                krkrwgpu3::native::LogWarn(
                    "AAudio release timeout state=%d callbackActive=%d deferred", state, active);
                return false;
            }
            AAudioStream* stream = _stream;
            const aaudio_result_t closeResult = api.closeStream(stream);
            if (closeResult != AAUDIO_OK)
            {
                krkrwgpu3::native::LogWarn("AAudio close failed result=%d (%s)",
                                          static_cast<int>(closeResult),
                                          ResultText(closeResult));
            }
            _stream = nullptr;
            if (!WaitCallbacksIdle(kPostCloseDrainMs))
            {
                const int active = _callbackActive.load(std::memory_order_acquire);
                krkrwgpu3::native::LogWarn(
                    "AAudio release timeout state=%d callbackActive=%d deferred",
                    static_cast<int>(AAUDIO_STREAM_STATE_CLOSED), active);
                return false;
            }
            LogCloseSummary();
            return true;
        }
        if (_callbackActive.load(std::memory_order_acquire) != 0)
        {
            const int active = _callbackActive.load(std::memory_order_acquire);
            krkrwgpu3::native::LogWarn(
                "AAudio release timeout state=%d callbackActive=%d deferred",
                static_cast<int>(AAUDIO_STREAM_STATE_CLOSED), active);
            return false;
        }
        LogCloseSummary();
        return true;
    }

    // Caller holds _controlMtx. Real-time callbacks only set flags; all
    // AAudio control calls, logs and bounded reopen retries happen here.
    bool MaybeRecoverLocked()
    {
        if (_closing.load(std::memory_order_acquire))
            return false;
        if (_reopenFailed.load(std::memory_order_acquire))
            return false;

        bool stateDisconnected = false;
        if (!_needsReopen.load(std::memory_order_acquire) &&
            !_streamError.load(std::memory_order_acquire) && _stream)
        {
            const AAudioApi& api = GetApi();
            const aaudio_stream_state_t state = api.getState(_stream);
            if (state == AAUDIO_STREAM_STATE_DISCONNECTED)
            {
                _streamError.store(true, std::memory_order_release);
                _needsReopen.store(true, std::memory_order_release);
                stateDisconnected = true;
            }
            else
            {
                return true;
            }
        }
        if (!_needsReopen.load(std::memory_order_acquire) &&
            !_streamError.load(std::memory_order_acquire) && _stream)
            return true;

        const int errorCode = _errorCode.exchange(0, std::memory_order_acq_rel);
        if (errorCode != 0)
            krkrwgpu3::native::LogError("AAudio error=%d", errorCode);
        else if (stateDisconnected)
            krkrwgpu3::native::LogWarn("AAudio disconnected");

        _needsReopen.store(true, std::memory_order_release);

        const AAudioApi& api = GetApi();
        if (_stream)
        {
            _activeStream.store(nullptr, std::memory_order_release);
            if (!WaitCallbacksIdle(kCallbackDrainMs))
            {
                const int active = _callbackActive.load(std::memory_order_acquire);
                krkrwgpu3::native::LogWarn("AAudio reopen deferred callbackActive=%d", active);
                return false;
            }
            AAudioStream* oldStream = _stream;
            const aaudio_result_t closeResult = api.closeStream(oldStream);
            if (closeResult != AAUDIO_OK)
            {
                krkrwgpu3::native::LogWarn("AAudio close failed result=%d (%s)",
                                          static_cast<int>(closeResult),
                                          ResultText(closeResult));
            }
            _stream = nullptr;
            if (!WaitCallbacksIdle(kPostCloseDrainMs))
            {
                const int active = _callbackActive.load(std::memory_order_acquire);
                krkrwgpu3::native::LogWarn("AAudio reopen deferred callbackActive=%d", active);
                return false;
            }
        }
        else
        {
            _activeStream.store(nullptr, std::memory_order_release);
            if (!WaitCallbacksIdle(kCallbackDrainMs))
            {
                const int active = _callbackActive.load(std::memory_order_acquire);
                krkrwgpu3::native::LogWarn("AAudio reopen deferred callbackActive=%d", active);
                return false;
            }
        }

        const bool wasPlaying = _playing.load(std::memory_order_acquire);
        const uint32_t previousRate = _streamRate;
        const uint32_t requestedRate =
            (previousRate > 0 && previousRate <= kMaxSampleRate) ? previousRate : _sourceRate;
        aaudio_result_t lastResult = AAUDIO_OK;

        for (int attempt = 1; attempt <= kReopenAttempts; ++attempt)
        {
            if (attempt > 1)
            {
                const int backoffMs = kReopenBackoffMs[attempt - 2];
                std::this_thread::sleep_for(std::chrono::milliseconds(backoffMs));
            }
            uint32_t attemptRate = requestedRate;
            aaudio_performance_mode_t attemptMode = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
            if (attempt == 2)
            {
                attemptMode = AAUDIO_PERFORMANCE_MODE_NONE;
            }
            else if (attempt == 3)
            {
                if (requestedRate != 48000)
                {
                    attemptRate = 48000;
                    attemptMode = AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
                }
                else
                {
                    attemptMode = AAUDIO_PERFORMANCE_MODE_NONE;
                }
            }

            AAudioStream* candidate = nullptr;
            aaudio_result_t result = AAUDIO_OK;
            bool opened = TryOpenStream(attemptRate, attemptMode, &candidate, &result);
            int32_t actualRate = 0;
            int32_t actualChannels = 0;
            if (opened)
            {
                aaudio_result_t mismatchResult = AAUDIO_OK;
                if (!ValidateOpenedStream(candidate, attemptRate, actualRate, actualChannels,
                                          mismatchResult))
                {
                    api.closeStream(candidate);
                    candidate = nullptr;
                    opened = false;
                    result = mismatchResult;
                }
            }
            if (!opened)
            {
                if (result == AAUDIO_OK)
                    result = AAUDIO_ERROR_INTERNAL;
                lastResult = result;
                krkrwgpu3::native::LogWarn(
                    "AAudio reopen attempt=%d failed result=%d (%s)", attempt,
                    static_cast<int>(result), ResultText(result));
                continue;
            }

            // Install before requestStart so a real AAudio data callback that
            // fires immediately after start sees the new active stream.
            const uint32_t newRate = static_cast<uint32_t>(actualRate);
            _stream = candidate;
            _activeStream.store(candidate, std::memory_order_release);
            _streamRate = newRate;
            _framesPerBurst = api.getFramesPerBurst(candidate);
            _bufferSizeFrames = api.getBufferSizeInFrames(candidate);
            _bufferCapacityFrames = api.getBufferCapacityInFrames
                                        ? api.getBufferCapacityInFrames(candidate)
                                        : _bufferSizeFrames;
            if (_framesPerBurst <= 0)
                _framesPerBurst = 0;
            if (_bufferSizeFrames <= 0)
                _bufferSizeFrames = _framesPerBurst;

            const bool rateChanged = (previousRate != newRate);
            bool queueCleared = false;
            {
                std::lock_guard<std::mutex> lk(_mtx);
                if (rateChanged)
                {
                    const bool hadQueue = (_blockCount > 0 || _ringUsedFrames > 0);
                    if (hadQueue)
                    {
                        ClearQueueLocked();
                        queueCleared = true;
                    }
                    _resampling = (newRate != _sourceRate);
                    _resamplePos = 0.0;
                }
            }
            if (queueCleared)
            {
                krkrwgpu3::native::LogWarn(
                    "AAudio reopen rate change old=%u new=%u queue cleared",
                    static_cast<unsigned>(previousRate), static_cast<unsigned>(newRate));
            }

            _streamError.store(false, std::memory_order_release);
            _errorCode.store(0, std::memory_order_release);
            _needsReopen.store(false, std::memory_order_release);
            _reopenFailed.store(false, std::memory_order_release);
            _closingObserved.store(false, std::memory_order_release);
            _latencyWarned = false;

            if (wasPlaying)
            {
                aaudio_result_t startResult = api.requestStart(candidate);
                if (startResult != AAUDIO_OK)
                {
                    _activeStream.store(nullptr, std::memory_order_release);
                    api.closeStream(candidate);
                    _stream = nullptr;
                    _streamRate = previousRate;
                    {
                        std::lock_guard<std::mutex> lk(_mtx);
                        if (rateChanged)
                        {
                            _resampling = (previousRate != 0 && previousRate != _sourceRate);
                            _resamplePos = 0.0;
                        }
                    }
                    _streamError.store(true, std::memory_order_release);
                    _needsReopen.store(true, std::memory_order_release);
                    lastResult = startResult;
                    krkrwgpu3::native::LogWarn(
                        "AAudio reopen attempt=%d failed result=%d (%s)", attempt,
                        static_cast<int>(startResult), ResultText(startResult));
                    continue;
                }
            }

            aaudio_performance_mode_t actualMode = AAUDIO_PERFORMANCE_MODE_NONE;
            if (api.getPerformanceMode)
                actualMode = api.getPerformanceMode(candidate);
            const aaudio_performance_mode_t loggedMode =
                api.getPerformanceMode ? actualMode
                                       : (_perfModeUsed >= 0
                                              ? static_cast<aaudio_performance_mode_t>(
                                                    _perfModeUsed)
                                              : AAUDIO_PERFORMANCE_MODE_NONE);
            krkrwgpu3::native::LogInfo(
                "AAudio open rate=%d channels=%d bursts=%d bufferFrames=%d mode=%s",
                actualRate, actualChannels, _framesPerBurst, _bufferSizeFrames,
                ModeName(loggedMode));
            if (_framesPerBurst <= 0 && _bufferSizeFrames <= 0)
            {
                krkrwgpu3::native::LogWarn(
                    "AAudio latency unavailable: bursts=0 bufferFrames=0");
            }
            return true;
        }

        krkrwgpu3::native::LogError("AAudio reopen failed attempts=%d result=%d (%s)",
                                   kReopenAttempts, static_cast<int>(lastResult),
                                   ResultText(lastResult));
        _streamError.store(true, std::memory_order_release);
        _needsReopen.store(false, std::memory_order_release);
        _reopenFailed.store(true, std::memory_order_release);
        _playing.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(_mtx);
            ClearQueueLocked();
        }
        krkrwgpu3::native::LogWarn("AAudio reopen cleared pending queue");
        return false;
    }

    uint64_t ClearQueueLocked()
    {
        _ringHead = _ringTail = 0;
        _ringUsedFrames = 0;
        _blockHead = _blockTail = 0;
        _blockCount = 0;
        _blockOffset = 0;
        _processedBlocks = 0;
        _positionStreamFrames.store(0, std::memory_order_relaxed);
        _resamplePos = 0.0;
        return ++_generation;
    }

    uint32_t LatencyFramesLocked()
    {
        if (!_stream || _closing.load(std::memory_order_acquire) ||
            _streamError.load(std::memory_order_acquire) ||
            _needsReopen.load(std::memory_order_acquire) ||
            _activeStream.load(std::memory_order_acquire) == nullptr)
        {
            if (!_latencyWarned)
            {
                _latencyWarned = true;
                krkrwgpu3::native::LogWarn("AAudio latency unavailable: stream not open");
            }
            return 0;
        }
        const AAudioApi& api = GetApi();
        int32_t bufferFrames = _bufferSizeFrames;
        if (api.getBufferSizeInFrames)
        {
            const int32_t live = api.getBufferSizeInFrames(_stream);
            if (live > 0)
                bufferFrames = live;
        }
        int32_t bursts = _framesPerBurst;
        if (api.getFramesPerBurst)
        {
            const int32_t liveBursts = api.getFramesPerBurst(_stream);
            if (liveBursts > 0)
                bursts = liveBursts;
        }
        if (bufferFrames <= 0 && bursts <= 0)
            return 0;
        return static_cast<uint32_t>(std::max(0, bufferFrames) + std::max(0, bursts));
    }

    double CachedLatencyMsLocked() const
    {
        if (_streamRate == 0)
            return 0.0;
        const int64_t frames =
            static_cast<int64_t>(std::max(0, _bufferSizeFrames)) +
            static_cast<int64_t>(std::max(0, _framesPerBurst));
        return static_cast<double>(frames) * 1000.0 / static_cast<double>(_streamRate);
    }

    // Real-time error callback context: only report atomic state. Closing,
    // reopening and logging happen on the control thread.
    void OnStreamError(aaudio_result_t error)
    {
        _errorCode.exchange(static_cast<int>(error), std::memory_order_acq_rel);
        _streamError.store(true, std::memory_order_release);
        _needsReopen.store(true, std::memory_order_release);
    }

    aaudio_data_callback_result_t OnData(void* audioData, int32_t numFrames)
    {
        const bool closing = _closing.load(std::memory_order_acquire);
        const bool failed = _streamError.load(std::memory_order_acquire) ||
                            _needsReopen.load(std::memory_order_acquire);
        if (numFrames <= 0)
        {
            if (closing || failed)
            {
                if (closing)
                    _closingObserved.store(true, std::memory_order_release);
                return AAUDIO_CALLBACK_RESULT_STOP;
            }
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }

        const uint32_t channels = _channels;
        const size_t bytes = static_cast<size_t>(numFrames) * channels * sizeof(int16_t);
        if (closing || failed)
        {
            if (audioData)
                std::memset(audioData, 0, bytes);
            else if (_callbackScratchFrames >= static_cast<uint32_t>(numFrames))
                std::memset(_callbackScratch.data(), 0, bytes);
            else
            {
                _underruns.fetch_add(1, std::memory_order_relaxed);
                _underrunFrames.fetch_add(static_cast<uint64_t>(numFrames),
                                          std::memory_order_relaxed);
            }
            if (closing)
                _closingObserved.store(true, std::memory_order_release);
            return AAUDIO_CALLBACK_RESULT_STOP;
        }

        int16_t* dst = static_cast<int16_t*>(audioData);
        if (!dst)
        {
            if (_callbackScratchFrames < static_cast<uint32_t>(numFrames))
            {
                _underruns.fetch_add(1, std::memory_order_relaxed);
                _underrunFrames.fetch_add(static_cast<uint64_t>(numFrames),
                                          std::memory_order_relaxed);
                return AAUDIO_CALLBACK_RESULT_CONTINUE;
            }
            dst = _callbackScratch.data();
        }

        const bool playing = _playing.load(std::memory_order_acquire);
        if (!playing)
        {
            std::memset(dst, 0, bytes);
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }

        const float volume = _volume.load(std::memory_order_relaxed);
        const float pan = _pan.load(std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lk(_mtx);
            uint32_t remaining = static_cast<uint32_t>(numFrames);
            uint32_t takenFrames = 0;
            int16_t* out = dst;

            while (remaining > 0)
            {
                while (_blockCount > 0 && _blockOffset >= _blockFrames[_blockHead])
                {
                    // Consume empty (zero-frame) or fully drained blocks.
                    _blockHead = (_blockHead + 1u) % static_cast<uint32_t>(_bufCount);
                    --_blockCount;
                    ++_processedBlocks;
                    _blockOffset = 0;
                }
                if (_blockCount == 0 || _ringUsedFrames == 0)
                    break;
                uint32_t want = std::min(remaining, _blockFrames[_blockHead] - _blockOffset);
                want = std::min(want, _ringUsedFrames);
                if (want == 0)
                    break;
                const uint32_t first = std::min(want, _ringCapacityFrames - _ringHead);
                ApplyGainFromRing(out, _ring.data() + static_cast<size_t>(_ringHead) * channels,
                                  first, channels, volume, pan);
                if (want > first)
                {
                    ApplyGainFromRing(out + static_cast<size_t>(first) * channels, _ring.data(),
                                      want - first, channels, volume, pan);
                }
                out += static_cast<size_t>(want) * channels;
                _ringHead = (_ringHead + want) % _ringCapacityFrames;
                _ringUsedFrames -= want;
                _blockOffset += want;
                remaining -= want;
                takenFrames += want;
                if (_blockOffset >= _blockFrames[_blockHead])
                {
                    _blockHead = (_blockHead + 1u) % static_cast<uint32_t>(_bufCount);
                    --_blockCount;
                    ++_processedBlocks;
                    _blockOffset = 0;
                }
            }
            if (remaining > 0)
            {
                std::memset(out, 0, static_cast<size_t>(remaining) * channels * sizeof(int16_t));
                _underruns.fetch_add(1, std::memory_order_relaxed);
                _underrunFrames.fetch_add(static_cast<uint64_t>(remaining),
                                          std::memory_order_relaxed);
            }
            if (takenFrames > 0)
            {
                _consumedStreamFrames.fetch_add(takenFrames, std::memory_order_relaxed);
                _positionStreamFrames.fetch_add(takenFrames, std::memory_order_relaxed);
            }
        }
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static aaudio_data_callback_result_t DataCallbackThunk(AAudioStream* stream, void* userData,
                                                          void* audioData, int32_t numFrames)
    {
        auto* self = static_cast<tTVPSoundBufferAAudio*>(userData);
        if (!self)
            return AAUDIO_CALLBACK_RESULT_STOP;
        self->_callbackActive.fetch_add(1, std::memory_order_acq_rel);
        struct ActiveGuard
        {
            std::atomic<int>& active;
            ~ActiveGuard() { active.fetch_sub(1, std::memory_order_release); }
        } guard{self->_callbackActive};
        if (stream != self->_activeStream.load(std::memory_order_acquire))
        {
            if (audioData && numFrames > 0)
            {
                const size_t bytes = static_cast<size_t>(numFrames) * self->_channels *
                                     sizeof(int16_t);
                std::memset(audioData, 0, bytes);
            }
            return AAUDIO_CALLBACK_RESULT_STOP;
        }
#if defined(KR_TEST_AAUDIO_FAKE)
        kr_test_aaudio_callback_gate(0);
#endif
        return self->OnData(audioData, numFrames);
    }

    static void ErrorCallbackThunk(AAudioStream* stream, void* userData, aaudio_result_t error)
    {
        auto* self = static_cast<tTVPSoundBufferAAudio*>(userData);
        if (!self)
            return;
        self->_callbackActive.fetch_add(1, std::memory_order_acq_rel);
        struct ActiveGuard
        {
            std::atomic<int>& active;
            ~ActiveGuard() { active.fetch_sub(1, std::memory_order_release); }
        } guard{self->_callbackActive};
        if (stream != self->_activeStream.load(std::memory_order_acquire))
            return;
        self->OnStreamError(error);
#if defined(KR_TEST_AAUDIO_FAKE)
        kr_test_aaudio_callback_gate(1);
#endif
    }

    tTVPWaveFormat _format{};
    int _bufCount = 0;
    uint32_t _sourceRate = 0;
    uint32_t _channels = 0;
    bool _isFloat = false;
    uint32_t _bytesPerSample = 0;
    uint32_t _sourceFrameBytes = 0;
    bool _sourceIsS16 = false;

    std::mutex _controlMtx;
    std::mutex _mtx;

    AAudioStream* _stream = nullptr;
    bool _opened = false;
    bool _latencyWarned = false;
    bool _closeSummaryLogged = false;
    int _perfModeUsed = -1;
    uint32_t _streamRate = 0;
    int32_t _framesPerBurst = 0;
    int32_t _bufferSizeFrames = 0;
    int32_t _bufferCapacityFrames = 0;

    std::atomic<AAudioStream*> _activeStream{nullptr};
    std::atomic<bool> _closing{false};
    std::atomic<bool> _closingObserved{false};
    std::atomic<bool> _playing{false};
    std::atomic<bool> _streamError{false};
    std::atomic<bool> _needsReopen{false};
    std::atomic<bool> _reopenFailed{false};
    std::atomic<int> _errorCode{0};
    std::atomic<int> _callbackActive{0};
    std::atomic<float> _volume{1.0f};
    std::atomic<float> _pan{0.0f};

    uint32_t _ringCapacityFrames = 0;
    std::vector<int16_t> _ring;
    uint32_t _ringHead = 0;
    uint32_t _ringTail = 0;
    uint32_t _ringUsedFrames = 0;
    std::vector<uint32_t> _blockFrames;
    uint32_t _blockHead = 0;
    uint32_t _blockTail = 0;
    uint32_t _blockCount = 0;
    uint32_t _blockOffset = 0;
    uint32_t _processedBlocks = 0;

    uint64_t _generation = 0;
    std::atomic<uint64_t> _positionStreamFrames{0};
    std::atomic<uint64_t> _submittedFrames{0};
    std::atomic<uint64_t> _consumedStreamFrames{0};
    std::atomic<uint64_t> _underruns{0};
    std::atomic<uint64_t> _underrunFrames{0};

    std::vector<int16_t> _convertScratch;
    std::vector<int16_t> _resampleScratch;
    std::vector<int16_t> _callbackScratch;
    uint32_t _callbackScratchFrames = 0;
    bool _resampling = false;
    double _resamplePos = 0.0;
};
} // namespace

void TVPInitDirectSound(int freq)
{
    (void)freq;
    static std::once_flag initOnce;
    std::call_once(initOnce, [] {
        if (EnsureAAudioLoaded())
            krkrwgpu3::native::LogInfo("AAudio init: libaaudio.so loaded");
    });
}

void TVPUninitDirectSound()
{
    // The dlopen handle and resolved function table stay alive for the
    // process lifetime; individual sound buffers own and close their streams
    // in Release/destructors, so this is safe to call repeatedly.
}

iTVPSoundBuffer* TVPCreateSoundBuffer(tTVPWaveFormat& fmt, int bufcount)
{
    if (bufcount <= 0 || bufcount > 256)
    {
        krkrwgpu3::native::LogError("AAudio open failed: invalid buffer count %d", bufcount);
        return nullptr;
    }
    std::string reason;
    uint32_t bytesPerSample = 0;
    if (!ValidateWaveFormat(fmt, reason, bytesPerSample))
    {
        krkrwgpu3::native::LogError(
            "AAudio open failed: invalid format rate=%u channels=%u bits=%u bytes=%u "
            "float=%d (%s)",
            static_cast<unsigned>(fmt.SamplesPerSec), static_cast<unsigned>(fmt.Channels),
            static_cast<unsigned>(fmt.BitsPerSample), static_cast<unsigned>(fmt.BytesPerSample),
            fmt.IsFloat ? 1 : 0, reason.c_str());
        return nullptr;
    }
    if (!EnsureAAudioLoaded())
    {
        krkrwgpu3::native::LogError("AAudio open failed: AAudio unavailable: %s",
                                   GetApi().reason.c_str());
        return nullptr;
    }
    auto* buffer = new tTVPSoundBufferAAudio(fmt, bufcount);
    if (buffer->Init())
        return buffer;
    delete buffer;
    return nullptr;
}
