// Test-only fake AAudio function table and fault injection controls.
//
// audio_aaudio.cpp includes this header only when KR_TEST_AAUDIO_FAKE is
// defined; production builds keep the runtime dlopen("libaaudio.so") path and
// never reference these symbols.
#ifndef KR_TESTS_AUDIO_AAUDIO_FAKE_H
#define KR_TESTS_AUDIO_AAUDIO_FAKE_H

#include <aaudio/AAudio.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef aaudio_data_callback_result_t (*KrTestAAudioDataCallback)(
    AAudioStream*, void*, void*, int32_t);
typedef void (*KrTestAAudioErrorCallback)(AAudioStream*, void*, aaudio_result_t);

// Mirrors the function table declared in audio_aaudio.cpp field for field.
typedef struct KrTestAAudioApi
{
    aaudio_result_t (*createStreamBuilder)(AAudioStreamBuilder**);
    aaudio_result_t (*builderDelete)(AAudioStreamBuilder*);
    void (*setDirection)(AAudioStreamBuilder*, aaudio_direction_t);
    void (*setSharingMode)(AAudioStreamBuilder*, aaudio_sharing_mode_t);
    void (*setFormat)(AAudioStreamBuilder*, aaudio_format_t);
    void (*setSampleRate)(AAudioStreamBuilder*, int32_t);
    void (*setChannelCount)(AAudioStreamBuilder*, int32_t);
    void (*setPerformanceMode)(AAudioStreamBuilder*, aaudio_performance_mode_t);
    void (*setDataCallback)(AAudioStreamBuilder*, KrTestAAudioDataCallback, void*);
    void (*setErrorCallback)(AAudioStreamBuilder*, KrTestAAudioErrorCallback, void*);
    aaudio_result_t (*openStream)(AAudioStreamBuilder*, AAudioStream**);
    aaudio_result_t (*closeStream)(AAudioStream*);
    aaudio_result_t (*requestStart)(AAudioStream*);
    aaudio_stream_state_t (*getState)(AAudioStream*);
    aaudio_result_t (*waitForStateChange)(AAudioStream*, aaudio_stream_state_t,
                                          aaudio_stream_state_t*, int64_t);
    int32_t (*getSampleRate)(AAudioStream*);
    int32_t (*getChannelCount)(AAudioStream*);
    int32_t (*getFramesPerBurst)(AAudioStream*);
    int32_t (*getBufferSizeInFrames)(AAudioStream*);
    int32_t (*getBufferCapacityInFrames)(AAudioStream*);
    int32_t (*getXRunCount)(AAudioStream*);
    int64_t (*getFramesWritten)(AAudioStream*);
    int64_t (*getFramesRead)(AAudioStream*);
    aaudio_result_t (*getTimestamp)(AAudioStream*, clockid_t, int64_t*, int64_t*);
    aaudio_format_t (*getFormat)(AAudioStream*);
    aaudio_performance_mode_t (*getPerformanceMode)(AAudioStream*);
    const char* (*convertResultToText)(aaudio_result_t);
    const char* (*convertStreamStateToText)(aaudio_stream_state_t);
} KrTestAAudioApi;

const KrTestAAudioApi* kr_test_aaudio_api();

// Reset all fake state, streams and counters (except the test's log capture).
void kr_test_aaudio_reset();

// Fail the next `count` openStream calls (count < 0: fail all until reset).
// error == AAUDIO_OK selects AAUDIO_ERROR_DISCONNECTED.
void kr_test_aaudio_set_open_fail(int count, aaudio_result_t error);

// Same for requestStart calls.
void kr_test_aaudio_set_start_fail(int count, aaudio_result_t error);

// Actual stream properties returned by opened streams; 0 / UNSPECIFIED resets
// to the builder request.
void kr_test_aaudio_set_actual_rate(int32_t rate);
void kr_test_aaudio_set_actual_channels(int32_t channels);
void kr_test_aaudio_set_actual_format(aaudio_format_t format);

// Per-stream state and geometry overrides (handy for disconnect-by-state).
void kr_test_aaudio_set_stream_state(AAudioStream* stream, aaudio_stream_state_t state);
void kr_test_aaudio_set_stream_geometry(int32_t frames_per_burst, int32_t buffer_size,
                                        int32_t capacity);

int32_t kr_test_aaudio_open_calls();
int32_t kr_test_aaudio_close_calls();
int32_t kr_test_aaudio_request_start_calls();
int32_t kr_test_aaudio_live_streams();
int32_t kr_test_aaudio_total_streams();
int32_t kr_test_aaudio_buffer_destroyed();

AAudioStream* kr_test_aaudio_last_stream();
AAudioStream* kr_test_aaudio_stream_at(int32_t index);
bool kr_test_aaudio_stream_closed(AAudioStream* stream);

int32_t kr_test_aaudio_stream_requested_rate(AAudioStream* stream);
int32_t kr_test_aaudio_stream_requested_channels(AAudioStream* stream);
int32_t kr_test_aaudio_stream_requested_mode(AAudioStream* stream);
int32_t kr_test_aaudio_stream_requested_format(AAudioStream* stream);
int32_t kr_test_aaudio_stream_requested_direction(AAudioStream* stream);
int32_t kr_test_aaudio_stream_requested_sharing(AAudioStream* stream);
int32_t kr_test_aaudio_stream_state(AAudioStream* stream);
int32_t kr_test_aaudio_stream_actual_rate(AAudioStream* stream);
int32_t kr_test_aaudio_stream_actual_channels(AAudioStream* stream);

KrTestAAudioDataCallback kr_test_aaudio_stream_data_callback(AAudioStream* stream);
void* kr_test_aaudio_stream_user_data(AAudioStream* stream);
KrTestAAudioErrorCallback kr_test_aaudio_stream_error_callback(AAudioStream* stream);
void* kr_test_aaudio_stream_error_user_data(AAudioStream* stream);

// Invoke the stored callbacks synchronously on the calling thread (tests may
// call this from any thread). Returns -1 when no data callback is installed.
int32_t kr_test_aaudio_call_data(AAudioStream* stream, void* audio_data, int32_t num_frames);
void kr_test_aaudio_call_error(AAudioStream* stream, aaudio_result_t error);

// In-flight callback gate used by DataCallbackThunk/ErrorCallbackThunk:
// arm a gate, spawn callback thread(s), wait until they enter, run control
// calls such as Release(), then release all blocked callbacks.
void kr_test_aaudio_set_block_data(int32_t enabled);
void kr_test_aaudio_set_block_error(int32_t enabled);
bool kr_test_aaudio_wait_entered(int32_t count, int32_t timeout_ms);
int32_t kr_test_aaudio_entered_count();
void kr_test_aaudio_release_blocked();

// Implemented in aaudio_fake.cpp; called from the guarded thunk hook.
void kr_test_aaudio_callback_gate(int32_t is_error);

// Called from the real destructor under KR_TEST_AAUDIO_FAKE.
void kr_test_aaudio_note_buffer_destroyed();

#ifdef __cplusplus
}
#endif

#endif
