// Android software presentation backend shared by the SDL (A/B) and native (C/D) hosts.
//
// Layer composition stays on the CPU in TVPCompositor.cpp; this file only presents an
// RGBA frame by locking an exclusive ANativeWindow, scaling/letterboxing it into the
// surface buffer and posting it back. The SDL host attaches its window's ANativeWindow
// directly, while the native host receives SurfaceView surfaces from Java SoftwareOutput.

#include "PlatformSoftware.h"

#include "common/PlatformPump.h"
#include "common/PlatformServices.h"

#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace krkrwgpu3::software
{
namespace
{
struct Window
{
    ANativeWindow* window = nullptr;
    uint64_t id = 0;
    int width = 0;
    int height = 0;
    std::atomic<bool> logged{false};

    ~Window()
    {
        if (window)
            ANativeWindow_release(window);
    }
};

std::mutex mutex;
std::condition_variable ready;
std::shared_ptr<Window> pending;
std::shared_ptr<Window> current;
std::shared_ptr<Window> direct;
uint64_t lastAcceptedId = 0;
uint64_t nextDirectId = 0;
uint64_t submitted = 0;
bool startupWake = false;
const char* lastError = nullptr;
std::atomic<bool> lastPresentOK{false};

bool ActiveLocked()
{
    return pending && current && current == pending;
}

void ReportLockFailure(int result)
{
    static int count = 0;
    if (++count <= 3 || count % 300 == 0)
        native::LogWarn("Software output lock failed rc=%d (count=%d)", result, count);
}

void ReportUnlockFailure(int result)
{
    static int count = 0;
    if (++count <= 3 || count % 300 == 0)
        native::LogWarn("Software output unlock failed rc=%d (count=%d)", result, count);
}

void ReportInvalidBuffer(const ANativeWindow_Buffer& buffer)
{
    static int count = 0;
    if (++count <= 3 || count % 300 == 0)
        native::LogWarn("Software output invalid buffer %dx%d stride=%d format=%d (count=%d)",
                        buffer.width, buffer.height, buffer.stride, buffer.format, count);
}

// A successful ANativeWindow_lock is always paired with exactly one unlockAndPost,
// including error paths. A failed lock leaves `locked` false so nothing is posted.
struct SurfaceLock
{
    ANativeWindow* window = nullptr;
    ANativeWindow_Buffer buffer = {};
    bool locked = false;

    ~SurfaceLock()
    {
        if (locked)
            ANativeWindow_unlockAndPost(window);
    }

    int Lock(ANativeWindow* target)
    {
        window = target;
        buffer = {};
        const int result = ANativeWindow_lock(window, &buffer, nullptr);
        locked = (result == 0);
        return result;
    }

    int UnlockAndPost()
    {
        if (!locked)
            return 0;
        locked = false;
        return ANativeWindow_unlockAndPost(window);
    }
};

bool PresentToWindow(Window& win, const uint8_t* rgba, int srcW, int srcH, int srcPitch)
{
    if (!win.window)
        return false;

    SurfaceLock surface;
    const int lockResult = surface.Lock(win.window);
    if (lockResult != 0)
    {
        ReportLockFailure(lockResult);
        return false;
    }

    const ANativeWindow_Buffer& buf = surface.buffer;
    const int format = buf.format;
    const bool format8888 =
        format == WINDOW_FORMAT_RGBA_8888 || format == WINDOW_FORMAT_RGBX_8888;
    const bool format565 = format == WINDOW_FORMAT_RGB_565;
    if (buf.width <= 0 || buf.height <= 0 || !buf.bits || buf.stride <= 0 ||
        buf.stride < buf.width || (!format8888 && !format565))
    {
        const int unlockResult = surface.UnlockAndPost();
        if (unlockResult != 0)
            ReportUnlockFailure(unlockResult);
        ReportInvalidBuffer(buf);
        return false;
    }

    const int bufW = buf.width;
    const int bufH = buf.height;
    const int stride = buf.stride;
    const int bpp = format8888 ? 4 : 2;
    uint8_t* const base = static_cast<uint8_t*>(buf.bits);

    const double scale = std::min((double)bufW / (double)srcW, (double)bufH / (double)srcH);
    int dstW = (int)std::floor((double)srcW * scale);
    int dstH = (int)std::floor((double)srcH * scale);
    if (dstW < 1)
        dstW = 1;
    if (dstH < 1)
        dstH = 1;
    if (dstW > bufW)
        dstW = bufW;
    if (dstH > bufH)
        dstH = bufH;
    const int left = (bufW - dstW) / 2;
    const int top = (bufH - dstH) / 2;
    const int imageBottom = top + dstH;

    // Clear letterbox bars and row padding only; the scaled image overwrites
    // the interior on every frame.
    if (format8888)
    {
        for (int y = 0; y < top; ++y)
        {
            uint32_t* row = reinterpret_cast<uint32_t*>(base + (size_t)y * stride * 4);
            std::fill_n(row, (size_t)stride, 0xFF000000u);
        }
        for (int y = imageBottom; y < bufH; ++y)
        {
            uint32_t* row = reinterpret_cast<uint32_t*>(base + (size_t)y * stride * 4);
            std::fill_n(row, (size_t)stride, 0xFF000000u);
        }
        if (left > 0 || left + dstW < stride)
        {
            for (int y = top; y < imageBottom; ++y)
            {
                uint32_t* row = reinterpret_cast<uint32_t*>(base + (size_t)y * stride * 4);
                if (left > 0)
                    std::fill_n(row, (size_t)left, 0xFF000000u);
                if (left + dstW < stride)
                    std::fill_n(row + left + dstW, (size_t)(stride - left - dstW), 0xFF000000u);
            }
        }
    }
    else
    {
        for (int y = 0; y < top; ++y)
        {
            uint16_t* row = reinterpret_cast<uint16_t*>(base + (size_t)y * stride * 2);
            std::fill_n(row, (size_t)stride, (uint16_t)0);
        }
        for (int y = imageBottom; y < bufH; ++y)
        {
            uint16_t* row = reinterpret_cast<uint16_t*>(base + (size_t)y * stride * 2);
            std::fill_n(row, (size_t)stride, (uint16_t)0);
        }
        if (left > 0 || left + dstW < stride)
        {
            for (int y = top; y < imageBottom; ++y)
            {
                uint16_t* row = reinterpret_cast<uint16_t*>(base + (size_t)y * stride * 2);
                if (left > 0)
                    std::fill_n(row, (size_t)left, (uint16_t)0);
                if (left + dstW < stride)
                    std::fill_n(row + left + dstW, (size_t)(stride - left - dstW), (uint16_t)0);
            }
        }
    }

    static std::vector<int> columns;
    static int columnsSrcW = 0;
    static int columnsDstW = 0;
    if (columnsSrcW != srcW || columnsDstW != dstW)
    {
        columns.resize((size_t)dstW);
        for (int x = 0; x < dstW; ++x)
            columns[(size_t)x] = std::min(srcW - 1, (int)((int64_t)x * srcW / dstW));
        columnsSrcW = srcW;
        columnsDstW = dstW;
    }
    static std::vector<int> rows;
    static int rowsSrcH = 0;
    static int rowsDstH = 0;
    if (rowsSrcH != srcH || rowsDstH != dstH)
    {
        rows.resize((size_t)dstH);
        for (int y = 0; y < dstH; ++y)
            rows[(size_t)y] = std::min(srcH - 1, (int)((int64_t)y * srcH / dstH));
        rowsSrcH = srcH;
        rowsDstH = dstH;
    }

    if (format8888 && srcW == dstW && srcH == dstH)
    {
        for (int y = 0; y < srcH; ++y)
        {
            uint8_t* dst = base + (size_t)(top + y) * stride * 4 + (size_t)left * 4;
            const uint8_t* src = rgba + (size_t)y * srcPitch;
            std::memcpy(dst, src, (size_t)srcW * 4);
            for (int x = 0; x < srcW; ++x)
                dst[x * 4 + 3] = 255;
        }
    }
    else if (format8888)
    {
        static std::vector<uint32_t> scaledRow;
        if ((int)scaledRow.size() < dstW)
            scaledRow.resize((size_t)dstW);
        int lastSy = -1;
        for (int y = 0; y < dstH; ++y)
        {
            const int sy = rows[(size_t)y];
            if (sy != lastSy)
            {
                const uint32_t* srcRow = reinterpret_cast<const uint32_t*>(
                    rgba + (size_t)sy * srcPitch);
                for (int x = 0; x < dstW; ++x)
                    scaledRow[(size_t)x] = srcRow[columns[(size_t)x]] | 0xFF000000u;
                lastSy = sy;
            }
            uint8_t* dstRow = base + (size_t)(top + y) * stride * 4 + (size_t)left * 4;
            std::memcpy(dstRow, scaledRow.data(), (size_t)dstW * 4);
        }
    }
    else
    {
        for (int y = 0; y < dstH; ++y)
        {
            const uint8_t* srcRow = rgba + (size_t)rows[(size_t)y] * srcPitch;
            uint8_t* dstRow = base + (size_t)(top + y) * stride * bpp + (size_t)left * bpp;
            for (int x = 0; x < dstW; ++x)
            {
                const uint8_t* srcPixel = srcRow + (size_t)columns[(size_t)x] * 4;
                const unsigned r5 = (srcPixel[0] * 31u + 127u) / 255u;
                const unsigned g6 = (srcPixel[1] * 63u + 127u) / 255u;
                const unsigned b5 = (srcPixel[2] * 31u + 127u) / 255u;
                const uint16_t packed =
                    (uint16_t)((r5 << 11) | (g6 << 5) | b5);
                uint8_t* dstPixel = dstRow + (size_t)x * 2;
                dstPixel[0] = (uint8_t)(packed & 0xFF);
                dstPixel[1] = (uint8_t)(packed >> 8);
            }
        }
    }

    const int unlockResult = surface.UnlockAndPost();
    if (unlockResult != 0)
    {
        ReportUnlockFailure(unlockResult);
        return false;
    }
    if (!win.logged.exchange(true, std::memory_order_relaxed))
    {
        native::LogInfo("Software output window=%dx%d buffer=%dx%d stride=%d format=%d",
                        win.width, win.height, bufW, bufH, stride, format);
    }
    return true;
}
} // namespace

bool AttachNativeWindow(void* nativeWindow, int width, int height)
{
    if (!nativeWindow)
        return false;
    ANativeWindow* window = static_cast<ANativeWindow*>(nativeWindow);
    auto next = std::make_shared<Window>();
    next->window = window;
    next->width = width;
    next->height = height;
    ANativeWindow_acquire(window);
    std::shared_ptr<Window> previous;
    uint64_t id = 0;
    {
        std::lock_guard<std::mutex> guard(mutex);
        next->id = ++nextDirectId;
        id = next->id;
        previous.swap(direct);
        direct = next;
        submitted = 0;
    }
    previous.reset();
    native::LogInfo("Software output attached window=%dx%d id=%llu", width, height,
                    (unsigned long long)id);
    return true;
}

void DetachNativeWindow()
{
    std::shared_ptr<Window> previous;
    {
        std::lock_guard<std::mutex> guard(mutex);
        previous.swap(direct);
        submitted = 0;
    }
    previous.reset();
}

uint64_t Prepare(bool startup)
{
    std::shared_ptr<Window> stale;
    uint64_t id = 0;
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (direct)
        {
            id = direct->id;
        }
        else if (ActiveLocked())
        {
            id = current->id;
        }
        else
        {
            if (startup)
            {
                if (!startupWake)
                    ready.wait_for(lock, std::chrono::seconds(2),
                                   [] { return pending != nullptr || startupWake; });
                startupWake = false;
            }
            if (ActiveLocked())
            {
                id = current->id;
            }
            else
            {
                stale.swap(current);
                if (pending)
                {
                    current = pending;
                    id = current->id;
                }
            }
        }
        lastError = id ? nullptr : (startup ? "no output surface" : nullptr);
    }
    stale.reset();
    return id;
}

void WakeStartupWait()
{
    {
        std::lock_guard<std::mutex> guard(mutex);
        startupWake = true;
    }
    ready.notify_all();
}

const char* LastError()
{
    std::lock_guard<std::mutex> guard(mutex);
    return lastError;
}

uint64_t Generation()
{
    std::lock_guard<std::mutex> guard(mutex);
    if (direct)
        return direct->id;
    return ActiveLocked() ? current->id : 0;
}

bool HasDisplayedSurface()
{
    std::lock_guard<std::mutex> guard(mutex);
    if (direct)
        return submitted == direct->id;
    return ActiveLocked() && submitted == current->id;
}

bool PresentFrame(const uint8_t* rgba, int width, int height, int pitch)
{
    lastPresentOK.store(false, std::memory_order_relaxed);
    if (!rgba || width <= 0 || height <= 0 || pitch <= 0 ||
        static_cast<int64_t>(pitch) < static_cast<int64_t>(width) * 4)
        return false;

    std::shared_ptr<Window> win;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (direct)
            win = direct;
        else if (ActiveLocked())
            win = current;
    }
    if (!win || !win->window)
        return false;
    if (!PresentToWindow(*win, rgba, width, height, pitch))
        return false;

    {
        std::lock_guard<std::mutex> guard(mutex);
        const bool stillActive =
            direct ? (win == direct) : (ActiveLocked() && win == current);
        if (stillActive)
            submitted = win->id;
    }
    lastPresentOK.store(true, std::memory_order_relaxed);
    return true;
}

bool LastPresentOK()
{
    return lastPresentOK.load(std::memory_order_relaxed);
}

void Close()
{
    std::shared_ptr<Window> oldPending;
    std::shared_ptr<Window> oldCurrent;
    std::shared_ptr<Window> oldDirect;
    {
        std::lock_guard<std::mutex> guard(mutex);
        oldPending.swap(pending);
        oldCurrent.swap(current);
        oldDirect.swap(direct);
        submitted = 0;
        startupWake = false;
        lastError = nullptr;
    }
    lastPresentOK.store(false, std::memory_order_relaxed);
    oldPending.reset();
    oldCurrent.reset();
    oldDirect.reset();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_tvp_wgpu_SoftwareOutput_offer(JNIEnv* env, jclass, jlong id, jobject surface, jint w,
                                       jint h)
{
    if (!env || !surface || id <= 0 || w <= 0 || h <= 0)
        return JNI_FALSE;
    auto next = std::make_shared<Window>();
    next->window = ANativeWindow_fromSurface(env, surface);
    if (!next->window)
        return JNI_FALSE;
    next->id = static_cast<uint64_t>(id);
    next->width = w;
    next->height = h;
    bool accepted = false;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (next->id > lastAcceptedId)
        {
            lastAcceptedId = next->id;
            pending.swap(next);
            accepted = true;
        }
    }
    if (!accepted)
    {
        static int staleLogs = 0;
        if (++staleLogs <= 3 || staleLogs % 300 == 0)
            native::LogWarn("Software output rejected generation=%lld (stale)",
                            static_cast<long long>(id));
        return JNI_FALSE;
    }
    ready.notify_all();
    krkrwgpu3::platform::Wake();
    native::LogInfo("Software output offered generation=%llu %dx%d",
                    static_cast<unsigned long long>(id), (int)w, (int)h);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgpu_SoftwareOutput_withdraw(JNIEnv*, jclass,
                                                                            jlong id)
{
    std::shared_ptr<Window> old;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (id > 0 && pending && pending->id == static_cast<uint64_t>(id))
            old.swap(pending);
    }
    ready.notify_all();
    krkrwgpu3::platform::Wake();
    old.reset();
}
} // namespace krkrwgpu3::software
