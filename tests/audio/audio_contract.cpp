// Self-contained contract test for cpp/environ/android/audio_aaudio.cpp.
//
// The test links audio_aaudio.cpp compiled with KR_TEST_AAUDIO_FAKE=1 and
// tests/audio/aaudio_fake.cpp. It does not link krkrwgpu3 or SDL; the log and
// PCM conversion stubs below provide only the symbols audio_aaudio.cpp uses.
#include "tjsCommHead.h"
#include "PlatformAudio.h"
#include "common/PlatformServices.h"
#include "aaudio_fake.h"

#include <aaudio/AAudio.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
std::mutex g_logMutex;
std::vector<std::string> g_logs;

void CaptureLog(const char* message)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logs.emplace_back(message ? message : "");
}

void CaptureFormat(const char* format, va_list args)
{
    char buffer[2048];
    std::vsnprintf(buffer, sizeof(buffer), format ? format : "", args);
    CaptureLog(buffer);
}

int LogCount(const std::string& needle)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    int count = 0;
    for (const std::string& line : g_logs)
    {
        if (line.find(needle) != std::string::npos)
            ++count;
    }
    return count;
}

bool HasLog(const std::string& needle)
{
    return LogCount(needle) > 0;
}

void ClearLogs()
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logs.clear();
}
} // namespace

namespace krkrwgpu3
{
namespace native
{
void LogRaw(int priority, const char* message)
{
    (void)priority;
    CaptureLog(message);
}

void LogV(int priority, const char* format, va_list args)
{
    (void)priority;
    CaptureFormat(format, args);
}

void LogInfo(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    CaptureFormat(format, args);
    va_end(args);
}

void LogWarn(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    CaptureFormat(format, args);
    va_end(args);
}

void LogError(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    CaptureFormat(format, args);
    va_end(args);
}
} // namespace native
} // namespace krkrwgpu3

void TVPConvertPCMTo16bits(tjs_int16* output, const void* input, const tTVPWaveFormat& format,
                           tjs_int count, bool downmix)
{
    (void)downmix;
    if (!output || !input || count <= 0)
        return;
    const size_t samples = static_cast<size_t>(count) * format.Channels;
    if (!format.IsFloat && format.BitsPerSample == 16 &&
        (format.BytesPerSample == 0 || format.BytesPerSample == 2))
    {
        std::memcpy(output, input, samples * sizeof(tjs_int16));
        return;
    }
    std::memset(output, 0, samples * sizeof(tjs_int16));
}

namespace
{
using Clock = std::chrono::steady_clock;

constexpr uint32_t kChannels = 2;

tTVPWaveFormat MakeS16Format(uint32_t rate = 48000, uint32_t channels = 2)
{
    tTVPWaveFormat fmt{};
    fmt.SamplesPerSec = rate;
    fmt.Channels = channels;
    fmt.BitsPerSample = 16;
    fmt.BytesPerSample = 2;
    fmt.IsFloat = false;
    return fmt;
}

std::vector<int16_t> MakeBlock(int16_t leftBase, int16_t rightBase, uint32_t frames)
{
    std::vector<int16_t> block;
    block.reserve(static_cast<size_t>(frames) * 2);
    for (uint32_t i = 0; i < frames; ++i)
    {
        block.push_back(static_cast<int16_t>(leftBase + static_cast<int16_t>(i)));
        block.push_back(static_cast<int16_t>(rightBase + static_cast<int16_t>(i)));
    }
    return block;
}

void AppendBlock(iTVPSoundBuffer* buffer, const std::vector<int16_t>& block)
{
    buffer->AppendBuffer(block.data(), static_cast<unsigned int>(block.size() * sizeof(int16_t)));
}

int32_t CallData(AAudioStream* stream, std::vector<int16_t>& out, int32_t frames)
{
    out.assign(static_cast<size_t>(frames) * kChannels, static_cast<int16_t>(0x7777));
    return kr_test_aaudio_call_data(stream, out.data(), frames);
}

bool MatchesBlock(const std::vector<int16_t>& out, const std::vector<int16_t>& block,
                  size_t startFrame, size_t frames)
{
    if (out.size() != frames * kChannels)
        return false;
    for (size_t i = 0; i < frames * kChannels; ++i)
    {
        if (out[i] != block[startFrame * kChannels + i])
            return false;
    }
    return true;
}

bool AllZero(const std::vector<int16_t>& samples)
{
    for (int16_t sample : samples)
    {
        if (sample != 0)
            return false;
    }
    return true;
}

long long ElapsedMs(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

#define REQUIRE(cond)                                                                              \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            std::fprintf(stderr, "audio_contract: FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return false;                                                                          \
        }                                                                                          \
    } while (0)

bool TestNormalLifecycle()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 1);

    AAudioStream* stream = kr_test_aaudio_last_stream();
    REQUIRE(stream != nullptr);
    REQUIRE(kr_test_aaudio_stream_data_callback(stream) != nullptr);
    REQUIRE(kr_test_aaudio_stream_error_callback(stream) != nullptr);
    REQUIRE(kr_test_aaudio_stream_user_data(stream) != nullptr);
    REQUIRE(kr_test_aaudio_stream_error_user_data(stream) != nullptr);
    REQUIRE(HasLog("AAudio open rate=48000 channels=2 bursts=192 bufferFrames=192 "
                   "mode=low_latency"));
    REQUIRE(!HasLog("AAudio open failed"));
    REQUIRE(!HasLog("AAudio error="));

    REQUIRE(buffer->GetLatencySamples() == 384u);
    REQUIRE(std::fabs(buffer->GetLatencySeconds() - (384.0f / 48000.0f)) < 1e-6f);

    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    const std::vector<int16_t> block2 = MakeBlock(300, 400, 8);
    AppendBlock(buffer, block1);
    AppendBlock(buffer, block2);
    REQUIRE(buffer->GetRemainBuffers() == 2);
    REQUIRE(buffer->IsBufferValid());
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);

    buffer->Play();
    REQUIRE(kr_test_aaudio_request_start_calls() == 1);
    REQUIRE(kr_test_aaudio_stream_state(stream) == AAUDIO_STREAM_STATE_STARTED);
    REQUIRE(buffer->IsPlaying());

    std::vector<int16_t> out;
    REQUIRE(CallData(stream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);
    REQUIRE(buffer->GetRemainBuffers() == 2);

    REQUIRE(CallData(stream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 4, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 8u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Pause();
    REQUIRE(!buffer->IsPlaying());
    REQUIRE(CallData(stream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(AllZero(out));
    REQUIRE(buffer->GetCurrentPlaySamples() == 8u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Play();
    REQUIRE(buffer->IsPlaying());
    REQUIRE(kr_test_aaudio_request_start_calls() == 1);
    REQUIRE(CallData(stream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block2, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 12u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Stop();
    REQUIRE(!buffer->IsPlaying());
    REQUIRE(buffer->GetRemainBuffers() == 0);
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(LogCount("AAudio reset gen=") == 1);
    REQUIRE(HasLog("AAudio reset gen=1"));

    const std::vector<int16_t> block3 = MakeBlock(500, 600, 8);
    AppendBlock(buffer, block3);
    buffer->Reset();
    REQUIRE(buffer->GetRemainBuffers() == 0);
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(LogCount("AAudio reset gen=") == 2);
    REQUIRE(HasLog("AAudio reset gen=2"));

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    REQUIRE(HasLog("AAudio close submitted=24 played=12 underruns=0 underrunFrames=0 "
                   "latencyMs=8.00"));
    REQUIRE(LogCount("AAudio error=") == 0);
    REQUIRE(LogCount("AAudio reopen failed") == 0);
    return true;
}

bool TestErrorCallbackAndReopenContinuation()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 1);
    AAudioStream* oldStream = kr_test_aaudio_last_stream();
    REQUIRE(oldStream != nullptr);

    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    const std::vector<int16_t> block2 = MakeBlock(300, 400, 8);
    AppendBlock(buffer, block1);
    AppendBlock(buffer, block2);
    buffer->Play();
    REQUIRE(kr_test_aaudio_request_start_calls() == 1);

    std::vector<int16_t> out;
    REQUIRE(CallData(oldStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);
    REQUIRE(buffer->GetRemainBuffers() == 2);

    const int32_t openBefore = kr_test_aaudio_open_calls();
    const int32_t closeBefore = kr_test_aaudio_close_calls();
    const int32_t startBefore = kr_test_aaudio_request_start_calls();

    // Error callback runs on another thread: it must only report state and
    // must not call open/close or log from the callback thread.
    kr_test_aaudio_set_block_error(1);
    std::thread errorThread([&] {
        kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    });
    REQUIRE(kr_test_aaudio_wait_entered(1, 2000));
    REQUIRE(kr_test_aaudio_open_calls() == openBefore);
    REQUIRE(kr_test_aaudio_close_calls() == closeBefore);
    REQUIRE(kr_test_aaudio_request_start_calls() == startBefore);
    REQUIRE(LogCount("AAudio error=") == 0);
    kr_test_aaudio_release_blocked();
    errorThread.join();

    REQUIRE(LogCount("AAudio error=") == 0);
    REQUIRE(!buffer->IsPlaying());

    // The next control call performs the safe close and bounded reopen.
    REQUIRE(buffer->GetRemainBuffers() == 2);
    REQUIRE(kr_test_aaudio_open_calls() == 2);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_request_start_calls() == 2);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    REQUIRE(buffer->IsPlaying());
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);

    char expectedError[64];
    std::snprintf(expectedError, sizeof(expectedError), "AAudio error=%d",
                  static_cast<int>(AAUDIO_ERROR_DISCONNECTED));
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(HasLog(expectedError));
    REQUIRE(LogCount("AAudio open rate=") == 2);

    AAudioStream* newStream = kr_test_aaudio_last_stream();
    REQUIRE(newStream != nullptr);
    REQUIRE(newStream != oldStream);
    REQUIRE(kr_test_aaudio_stream_closed(oldStream));
    REQUIRE(kr_test_aaudio_stream_requested_rate(newStream) == 48000);
    REQUIRE(kr_test_aaudio_stream_requested_channels(newStream) == 2);
    REQUIRE(kr_test_aaudio_stream_requested_format(newStream) == AAUDIO_FORMAT_PCM_I16);
    REQUIRE(kr_test_aaudio_stream_requested_direction(newStream) == AAUDIO_DIRECTION_OUTPUT);
    REQUIRE(kr_test_aaudio_stream_requested_sharing(newStream) == AAUDIO_SHARING_MODE_SHARED);
    REQUIRE(kr_test_aaudio_stream_state(newStream) == AAUDIO_STREAM_STATE_STARTED);

    // A late callback delivered with the old stream must be ignored.
    REQUIRE(CallData(oldStream, out, 4) == AAUDIO_CALLBACK_RESULT_STOP);
    REQUIRE(AllZero(out));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);
    REQUIRE(buffer->GetRemainBuffers() == 2);
    kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    REQUIRE(buffer->IsPlaying());
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(buffer->GetRemainBuffers() == 2);

    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 4, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 8u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block2, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 12u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 2);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(LogCount("AAudio reopen failed") == 0);
    return true;
}

bool TestReopenFailureBoundedAndClearsQueue()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* oldStream = kr_test_aaudio_last_stream();
    REQUIRE(oldStream != nullptr);

    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    const std::vector<int16_t> block2 = MakeBlock(300, 400, 8);
    AppendBlock(buffer, block1);
    AppendBlock(buffer, block2);
    buffer->Play();

    std::vector<int16_t> out;
    REQUIRE(CallData(oldStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);
    REQUIRE(buffer->GetRemainBuffers() == 2);

    kr_test_aaudio_set_open_fail(3, AAUDIO_ERROR_DISCONNECTED);
    kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    REQUIRE(!buffer->IsPlaying());

    const Clock::time_point start = Clock::now();
    REQUIRE(buffer->GetRemainBuffers() == 0);
    const long long elapsedMs = ElapsedMs(start);
    REQUIRE(elapsedMs >= 60);
    REQUIRE(elapsedMs < 2000);

    REQUIRE(kr_test_aaudio_open_calls() == 4);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_request_start_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(LogCount("AAudio reopen attempt=") == 3);
    REQUIRE(HasLog("AAudio reopen attempt=1 failed result="));
    REQUIRE(HasLog("AAudio reopen attempt=2 failed result="));
    REQUIRE(HasLog("AAudio reopen attempt=3 failed result="));
    REQUIRE(HasLog("AAudio reopen failed attempts=3 result="));
    REQUIRE(HasLog("AAudio reopen cleared pending queue"));
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(!buffer->IsPlaying());
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);

    // Other control queries do not spam retries or logs after the failure.
    REQUIRE(buffer->GetRemainBuffers() == 0);
    REQUIRE(buffer->GetLatencySamples() == 0u);
    REQUIRE(kr_test_aaudio_open_calls() == 4);
    REQUIRE(LogCount("AAudio reopen attempt=") == 3);

    // Play allows a fresh bounded attempt now that openStream succeeds again.
    buffer->Play();
    REQUIRE(kr_test_aaudio_open_calls() == 5);
    REQUIRE(kr_test_aaudio_request_start_calls() == 2);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    REQUIRE(buffer->IsPlaying());
    AAudioStream* newStream = kr_test_aaudio_last_stream();
    REQUIRE(newStream != nullptr);
    REQUIRE(kr_test_aaudio_stream_requested_rate(newStream) == 48000);

    REQUIRE(buffer->GetRemainBuffers() == 0);
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(AllZero(out));
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(LogCount("AAudio error=") == 1);

    const std::vector<int16_t> block3 = MakeBlock(500, 600, 8);
    AppendBlock(buffer, block3);
    REQUIRE(buffer->GetRemainBuffers() == 1);
    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block3, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 2);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(LogCount("AAudio reopen failed attempts=3") == 1);
    return true;
}

bool TestReopenRateChangeClearsQueue()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* oldStream = kr_test_aaudio_last_stream();
    REQUIRE(oldStream != nullptr);

    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();
    std::vector<int16_t> out;
    REQUIRE(CallData(oldStream, out, 2) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 2));
    REQUIRE(buffer->GetCurrentPlaySamples() == 2u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    kr_test_aaudio_set_actual_rate(44100);
    kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    REQUIRE(buffer->GetRemainBuffers() == 0);

    AAudioStream* newStream = kr_test_aaudio_last_stream();
    REQUIRE(newStream != nullptr);
    REQUIRE(newStream != oldStream);
    REQUIRE(kr_test_aaudio_stream_requested_rate(newStream) == 48000);
    REQUIRE(kr_test_aaudio_stream_actual_rate(newStream) == 44100);
    REQUIRE(kr_test_aaudio_request_start_calls() == 2);
    REQUIRE(buffer->IsPlaying());
    REQUIRE(HasLog("AAudio reopen rate change old=48000 new=44100 queue cleared"));
    REQUIRE(LogCount("AAudio reopen rate change old=48000 new=44100 queue cleared") == 1);
    REQUIRE(buffer->GetRemainBuffers() == 0);
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(LogCount("AAudio error=") == 1);

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 2);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    return true;
}

bool TestReopenPreservesPauseState()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* oldStream = kr_test_aaudio_last_stream();
    REQUIRE(oldStream != nullptr);

    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();
    std::vector<int16_t> out;
    REQUIRE(CallData(oldStream, out, 2) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 2));
    buffer->Pause();
    REQUIRE(!buffer->IsPlaying());
    REQUIRE(buffer->GetCurrentPlaySamples() == 2u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    AAudioStream* newStream = kr_test_aaudio_last_stream();
    REQUIRE(newStream != nullptr);
    REQUIRE(newStream != oldStream);
    REQUIRE(kr_test_aaudio_open_calls() == 2);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_request_start_calls() == 1);
    REQUIRE(kr_test_aaudio_stream_state(newStream) == AAUDIO_STREAM_STATE_OPEN);
    REQUIRE(!buffer->IsPlaying());
    REQUIRE(buffer->GetCurrentPlaySamples() == 2u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    // Paused after recovery: callback stays silent and consumes nothing.
    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(AllZero(out));
    REQUIRE(buffer->GetCurrentPlaySamples() == 2u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Play();
    REQUIRE(kr_test_aaudio_request_start_calls() == 2);
    REQUIRE(kr_test_aaudio_stream_state(newStream) == AAUDIO_STREAM_STATE_STARTED);
    REQUIRE(buffer->IsPlaying());
    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 2, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 6u);
    REQUIRE(buffer->GetRemainBuffers() == 1);

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 2);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    return true;
}

bool TestReopenDeferredByBlockedErrorCallback()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* oldStream = kr_test_aaudio_last_stream();
    REQUIRE(oldStream != nullptr);
    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();

    kr_test_aaudio_set_block_error(1);
    std::thread errorThread([&] {
        kr_test_aaudio_call_error(oldStream, AAUDIO_ERROR_DISCONNECTED);
    });
    REQUIRE(kr_test_aaudio_wait_entered(1, 2000));

    // The in-flight error callback blocks the safe close, so the control call
    // defers reopening without closing or opening while keeping the queue.
    REQUIRE(buffer->GetRemainBuffers() == 1);
    REQUIRE(LogCount("AAudio error=") == 1);
    REQUIRE(LogCount("AAudio reopen deferred callbackActive=1") == 1);
    REQUIRE(kr_test_aaudio_open_calls() == 1);
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    REQUIRE(!buffer->IsPlaying());

    kr_test_aaudio_release_blocked();
    errorThread.join();

    // The next control call retries the close/reopen and preserves the queue.
    REQUIRE(buffer->GetRemainBuffers() == 1);
    REQUIRE(kr_test_aaudio_open_calls() == 2);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_request_start_calls() == 2);
    REQUIRE(buffer->IsPlaying());
    REQUIRE(buffer->GetCurrentPlaySamples() == 0u);
    REQUIRE(LogCount("AAudio error=") == 1);
    AAudioStream* newStream = kr_test_aaudio_last_stream();
    REQUIRE(newStream != nullptr && newStream != oldStream);
    std::vector<int16_t> out;
    REQUIRE(CallData(newStream, out, 4) == AAUDIO_CALLBACK_RESULT_CONTINUE);
    REQUIRE(MatchesBlock(out, block1, 0, 4));
    REQUIRE(buffer->GetCurrentPlaySamples() == 4u);

    buffer->Release();
    REQUIRE(kr_test_aaudio_close_calls() == 2);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    return true;
}

bool TestReleaseWithBlockedDataCallback()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* stream = kr_test_aaudio_last_stream();
    REQUIRE(stream != nullptr);
    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();

    kr_test_aaudio_set_block_data(1);
    std::vector<int16_t> out(4 * kChannels, static_cast<int16_t>(0x7777));
    std::atomic<int32_t> callbackResult{-123};
    std::thread callbackThread([&] {
        callbackResult.store(kr_test_aaudio_call_data(stream, out.data(), 4));
    });
    REQUIRE(kr_test_aaudio_wait_entered(1, 2000));

    const Clock::time_point start = Clock::now();
    buffer->Release();
    const long long elapsedMs = ElapsedMs(start);
    REQUIRE(elapsedMs >= 300);
    REQUIRE(elapsedMs < 2000);
    REQUIRE(HasLog("AAudio release timeout"));
    REQUIRE(HasLog("deferred"));
    REQUIRE(LogCount("AAudio release timeout state=") == 1);
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 0);
    REQUIRE(LogCount("AAudio close submitted=") == 0);

    kr_test_aaudio_release_blocked();
    callbackThread.join();
    REQUIRE(callbackResult.load() == AAUDIO_CALLBACK_RESULT_STOP);
    REQUIRE(AllZero(out));
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 0);
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    return true;
}

bool TestReleaseWithBlockedErrorCallback()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* stream = kr_test_aaudio_last_stream();
    REQUIRE(stream != nullptr);
    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();

    kr_test_aaudio_set_block_error(1);
    std::thread callbackThread([&] {
        kr_test_aaudio_call_error(stream, AAUDIO_ERROR_DISCONNECTED);
    });
    REQUIRE(kr_test_aaudio_wait_entered(1, 2000));

    buffer->Release();
    REQUIRE(HasLog("AAudio release timeout"));
    REQUIRE(HasLog("deferred"));
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 0);

    kr_test_aaudio_release_blocked();
    callbackThread.join();
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 0);
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 1);
    return true;
}

bool TestReleaseWaitsForFiniteCallback()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();
    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer != nullptr);
    AAudioStream* stream = kr_test_aaudio_last_stream();
    REQUIRE(stream != nullptr);
    const std::vector<int16_t> block1 = MakeBlock(100, 200, 8);
    AppendBlock(buffer, block1);
    buffer->Play();

    kr_test_aaudio_set_block_data(1);
    std::vector<int16_t> out(4 * kChannels, static_cast<int16_t>(0x7777));
    std::atomic<int32_t> callbackResult{-123};
    std::thread callbackThread([&] {
        callbackResult.store(kr_test_aaudio_call_data(stream, out.data(), 4));
    });
    REQUIRE(kr_test_aaudio_wait_entered(1, 2000));

    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        kr_test_aaudio_release_blocked();
    });
    buffer->Release();
    releaser.join();
    callbackThread.join();

    REQUIRE(callbackResult.load() == AAUDIO_CALLBACK_RESULT_STOP);
    REQUIRE(AllZero(out));
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(LogCount("AAudio close submitted=") == 1);
    REQUIRE(LogCount("AAudio release timeout") == 0);
    return true;
}

bool TestOpenFailuresAndMismatches()
{
    kr_test_aaudio_reset();
    ClearLogs();
    tTVPWaveFormat fmt = MakeS16Format();

    iTVPSoundBuffer* buffer = TVPCreateSoundBuffer(fmt, 0);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 0);
    REQUIRE(HasLog("AAudio open failed: invalid buffer count 0"));

    ClearLogs();
    buffer = TVPCreateSoundBuffer(fmt, 257);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 0);
    REQUIRE(HasLog("AAudio open failed: invalid buffer count 257"));

    ClearLogs();
    tTVPWaveFormat badChannels = MakeS16Format(48000, 3);
    buffer = TVPCreateSoundBuffer(badChannels, 4);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 0);
    REQUIRE(HasLog("AAudio open failed: invalid format"));

    kr_test_aaudio_reset();
    ClearLogs();
    fmt = MakeS16Format();
    kr_test_aaudio_set_actual_channels(1);
    buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 1);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_request_start_calls() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(HasLog("AAudio open failed: channel mismatch requested=2 actual=1"));

    kr_test_aaudio_reset();
    ClearLogs();
    fmt = MakeS16Format();
    kr_test_aaudio_set_actual_format(AAUDIO_FORMAT_PCM_FLOAT);
    buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 1);
    REQUIRE(kr_test_aaudio_close_calls() == 1);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_request_start_calls() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(HasLog("AAudio open failed: format mismatch"));

    kr_test_aaudio_reset();
    ClearLogs();
    fmt = MakeS16Format();
    kr_test_aaudio_set_open_fail(-1, AAUDIO_ERROR_DISCONNECTED);
    buffer = TVPCreateSoundBuffer(fmt, 4);
    REQUIRE(buffer == nullptr);
    REQUIRE(kr_test_aaudio_open_calls() == 2);
    REQUIRE(kr_test_aaudio_close_calls() == 0);
    REQUIRE(kr_test_aaudio_live_streams() == 0);
    REQUIRE(kr_test_aaudio_request_start_calls() == 0);
    REQUIRE(kr_test_aaudio_buffer_destroyed() == 1);
    REQUIRE(HasLog("AAudio open retry: rate=48000 mode=none"));
    REQUIRE(HasLog("AAudio open failed: rate=48000 channels=2 bits=16 float=0 result="));
    return true;
}
} // namespace

int main()
{
    struct TestEntry
    {
        const char* name;
        bool (*run)();
    };
    const TestEntry tests[] = {
        {"normal_lifecycle", TestNormalLifecycle},
        {"error_callback_reopen_continue", TestErrorCallbackAndReopenContinuation},
        {"reopen_failure_bounded_clears_queue", TestReopenFailureBoundedAndClearsQueue},
        {"reopen_rate_change_clears_queue", TestReopenRateChangeClearsQueue},
        {"reopen_preserves_pause_state", TestReopenPreservesPauseState},
        {"reopen_deferred_blocked_error", TestReopenDeferredByBlockedErrorCallback},
        {"release_blocked_data_callback", TestReleaseWithBlockedDataCallback},
        {"release_blocked_error_callback", TestReleaseWithBlockedErrorCallback},
        {"release_waits_finite_callback", TestReleaseWaitsForFiniteCallback},
        {"open_failures_and_mismatches", TestOpenFailuresAndMismatches},
    };

    int failures = 0;
    for (const TestEntry& test : tests)
    {
        const bool ok = test.run();
        if (ok)
        {
            std::printf("audio_contract: PASS %s\n", test.name);
        }
        else
        {
            std::fprintf(stderr, "audio_contract: FAIL %s\n", test.name);
            ++failures;
        }
    }
    if (failures != 0)
    {
        std::fprintf(stderr, "audio_contract: %d test(s) failed\n", failures);
        return 1;
    }
    std::printf("audio_contract: all passed\n");
    return 0;
}
