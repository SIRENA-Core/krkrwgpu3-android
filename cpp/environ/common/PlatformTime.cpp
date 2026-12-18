#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformView.h"

#include "RenderManager.h"
#include "TVPDebug.h"
#include "TVPEvent.h"

#include <unistd.h>

#include <chrono>

//---------------------------------------------------------------------------
void TVPExitApplication(int code)
{
    // clear some static data for memory leak detect
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    if (!TVPIsSoftwareRenderManager())
        iTVPTexture2D::RecycleProcess();
    // Android 上不要用 exit()：它会在 Activity 仍在销毁（surface 拆除、HWUI RenderThread
    // 仍在线）时运行全局/静态析构，销毁某个仍被 RenderThread 加锁的共享 mutex，触发
    // "FORTIFY: pthread_mutex_lock called on a destroyed mutex" -> SIGABRT（hwuiTask1）。
    // 用 _exit() 立即终止、跳过全局析构，避免与渲染线程的销毁竞态。
    _exit(code);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Screen size: host adapter reports the current logical window size
//---------------------------------------------------------------------------
namespace
{
int TVPWindowWidth()
{
    int w = 0;
    int h = 0;
    TVPGetWindowSize(&w, &h);
    return w > 0 ? w : 1280;
}

int TVPWindowHeight()
{
    int w = 0;
    int h = 0;
    TVPGetWindowSize(&w, &h);
    return h > 0 ? h : 720;
}
} // namespace

int tTVPScreen::GetWidth()
{
    return TVPWindowWidth();
}

int tTVPScreen::GetHeight()
{
    return TVPWindowHeight();
}

int tTVPScreen::GetDesktopLeft()
{
    return 0;
}

int tTVPScreen::GetDesktopTop()
{
    return 0;
}

int tTVPScreen::GetDesktopWidth()
{
    return tTVPScreen::GetWidth();
}

int tTVPScreen::GetDesktopHeight()
{
    return tTVPScreen::GetHeight();
}

//---------------------------------------------------------------------------
// Monotonic millisecond clock (TVPGetTickCount macro in Platform.h)
//---------------------------------------------------------------------------
tjs_uint64 TVPGetRoughTickCount()
{
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    const auto elapsed = clock::now() - start;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    return ms > 0 ? static_cast<tjs_uint64>(ms) : 0;
}
