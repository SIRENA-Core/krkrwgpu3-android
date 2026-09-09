// krkrgles.cpp
// Phase 0 兼容层（no-op）：注册 krkrgles.dll 的 GLESModule / GLESAdaptor / OGLDrawDevice
// 类，使依赖该插件的游戏（如 yanyun6krkr 的 Live2D 动态CG）脚本流程不再抛异常。
// fix8b：全部方法加节流调用日志（首 8 次 + 每 400 次），用于摸清游戏实际调用的
// 图层桥方法（glesEntry/copyLayer/drawAffineGLES/render...）与参数形态，再实施 fix10。
#include "ncbind/ncbind.hpp"
#include "tjsCommHead.h"
#include "TVPScript.h" // TVPExecuteExpression

#ifdef __ANDROID__
#include <android/log.h>
#define GLES_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "krkrsdl3-gles", fmt, ##__VA_ARGS__)
#else
#define GLES_LOG(fmt, ...) TVPConsoleLog(fmt, ##__VA_ARGS__)
#endif

// Phase 5：每帧把当前 Live2D 合成进窗口画面（定义于 krkrlive2d.cpp）
namespace krkrsdl3
{
bool Live2DCompositeToScreen();
}

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("krkrgles.dll")

namespace
{
    // 通过表达式创建 krkrlive2d.dll 的对象（new Live2DModel 等），运行期解析
    tjs_error CreateByExpr(tTJSVariant* r, const tjs_char* expr)
    {
        if (!r)
            return TJS_S_OK;
        try
        {
            TVPExecuteExpression(expr, r);
        }
        catch (...)
        {
            r->Clear();
        }
        return TJS_S_OK;
    }

    // 节流：首 8 次全打，之后每 400 次打一次
    inline bool TraceCall(const char* who, int& counter)
    {
        ++counter;
        const bool on = counter <= 8 || counter % 400 == 0;
        if (on)
            GLES_LOG("%s call#%d", who, counter);
        return on;
    }

    void DumpParams(const char* who, tjs_int n, tTJSVariant** p)
    {
        if (n <= 0 || !p)
            return;
        for (tjs_int i = 0; i < n && i < 4; ++i)
        {
            if (!p[i])
                continue;
            switch (p[i]->Type())
            {
                case tvtInteger:
                    GLES_LOG("  %s p[%d]=int %d", who, (int)i, (int)p[i]->AsInteger());
                    break;
                case tvtReal:
                    GLES_LOG("  %s p[%d]=real %g", who, (int)i, (double)p[i]->AsReal());
                    break;
                case tvtString:
                    GLES_LOG("  %s p[%d]=str \"%s\"", who, (int)i,
                             ttstr(p[i]->AsStringNoAddRef()).AsStdString().c_str());
                    break;
                case tvtVoid:
                    GLES_LOG("  %s p[%d]=void", who, (int)i);
                    break;
                default:
                    GLES_LOG("  %s p[%d]=type %d", who, (int)i, p[i]->Type());
                    break;
            }
        }
    }
} // namespace

// ---- no-op 方法生成：每个类各一套静态方法，带节流日志 ----
#define GLES_DEF_COMMON(Cls)                                                       \
    static tjs_error setScreenSizeCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,   \
                                     Cls* s)                                       \
    {                                                                              \
        if (s && p)                                                                \
        {                                                                          \
            if (n > 0 && p[0])                                                     \
                s->screenWidth_ = (tjs_int)p[0]->AsInteger();                      \
            if (n > 1 && p[1])                                                     \
                s->screenHeight_ = (tjs_int)p[1]->AsInteger();                     \
        }                                                                          \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error makeCurrentCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,     \
                                   Cls*)                                           \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::makeCurrent", c))                                    \
            DumpParams(#Cls "::makeCurrent", n, p);                                \
        /* Phase 5：每帧合成当前 Live2D 到窗口画面 */                              \
        krkrsdl3::Live2DCompositeToScreen();                                       \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error beginSceneCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::beginScene", c))                                     \
            DumpParams(#Cls "::beginScene", n, p);                                 \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error endSceneCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*)   \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::endScene", c))                                       \
            DumpParams(#Cls "::endScene", n, p);                                   \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error captureCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*)   \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::capture", c))                                        \
            DumpParams(#Cls "::capture", n, p);                                    \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesCaptureCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,     \
                                   Cls*)                                           \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesCapture", c))                                    \
            DumpParams(#Cls "::glesCapture", n, p);                                \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error captureScreenCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,   \
                                     Cls*)                                         \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::captureScreen", c))                                  \
            DumpParams(#Cls "::captureScreen", n, p);                              \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesCaptureScreenCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, \
                                         Cls*)                                     \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesCaptureScreen", c))                              \
            DumpParams(#Cls "::glesCaptureScreen", n, p);                          \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error copyLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::copyLayer", c))                                      \
            DumpParams(#Cls "::copyLayer", n, p);                                  \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesCopyLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,   \
                                     Cls*)                                         \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesCopyLayer", c))                                  \
            DumpParams(#Cls "::glesCopyLayer", n, p);                              \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error drawLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::drawLayer", c))                                      \
            DumpParams(#Cls "::drawLayer", n, p);                                  \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesDrawLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,   \
                                     Cls*)                                         \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesDrawLayer", c))                                  \
            DumpParams(#Cls "::glesDrawLayer", n, p);                              \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error drawAffineCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::drawAffine", c))                                     \
            DumpParams(#Cls "::drawAffine", n, p);                                 \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error drawAffineGLESCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,  \
                                      Cls*)                                        \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::drawAffineGLES", c))                                 \
            DumpParams(#Cls "::drawAffineGLES", n, p);                             \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error renderCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*)    \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::render", c))                                         \
            DumpParams(#Cls "::render", n, p);                                     \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error setMatrixCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::setMatrix", c))                                      \
            DumpParams(#Cls "::setMatrix", n, p);                                  \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error createModelCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,     \
                                   Cls*)                                           \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::createModel", c))                                    \
            DumpParams(#Cls "::createModel", n, p);                                \
        return CreateByExpr(r, TJS_N("new Live2DModel()"));                        \
    }                                                                              \
    static tjs_error createMatrixCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,    \
                                    Cls*)                                          \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::createMatrix", c))                                   \
            DumpParams(#Cls "::createMatrix", n, p);                               \
        return CreateByExpr(r, TJS_N("new Live2DMatrix()"));                       \
    }                                                                              \
    static tjs_error createDeviceCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,    \
                                    Cls*)                                          \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::createDevice", c))                                   \
            DumpParams(#Cls "::createDevice", n, p);                               \
        return CreateByExpr(r, TJS_N("new Live2DDevice()"));                       \
    }

#define GLES_DEF_EXTRA(Cls)                                                        \
    static tjs_error entryUpdateObjectCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, \
                                         Cls*)                                     \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::entryUpdateObject", c))                              \
            DumpParams(#Cls "::entryUpdateObject", n, p);                          \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error getModuleCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,       \
                                 Cls*)                                             \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::getModule", c))                                      \
            DumpParams(#Cls "::getModule", n, p);                                  \
        return CreateByExpr(r, TJS_N("new GLESModule()"));                         \
    }                                                                              \
    static tjs_error glesEntryCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesEntry", c))                                      \
            DumpParams(#Cls "::glesEntry", n, p);                                  \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesRemoveCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesRemove", c))                                     \
            DumpParams(#Cls "::glesRemove", n, p);                                 \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error finalizeCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*)  \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::finalize", c))                                       \
            DumpParams(#Cls "::finalize", n, p);                                   \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }

class GLESModule
{
public:
    GLESModule() = default;

    tjs_int getScreenWidth() const { return screenWidth_; }
    void setScreenWidth(tjs_int v) { screenWidth_ = v; }
    tjs_int getScreenHeight() const { return screenHeight_; }
    void setScreenHeight(tjs_int v) { screenHeight_ = v; }

    GLES_DEF_COMMON(GLESModule)
    GLES_DEF_EXTRA(GLESModule)

private:
    tjs_int screenWidth_ = 0;
    tjs_int screenHeight_ = 0;
};

class GLESAdaptor
{
public:
    GLESAdaptor() = default;

    tjs_int getScreenWidth() const { return screenWidth_; }
    void setScreenWidth(tjs_int v) { screenWidth_ = v; }
    tjs_int getScreenHeight() const { return screenHeight_; }
    void setScreenHeight(tjs_int v) { screenHeight_ = v; }

    GLES_DEF_COMMON(GLESAdaptor)
    GLES_DEF_EXTRA(GLESAdaptor)

private:
    tjs_int screenWidth_ = 0;
    tjs_int screenHeight_ = 0;
};

class OGLDrawDevice
{
public:
    OGLDrawDevice() = default;

    tjs_int getScreenWidth() const { return screenWidth_; }
    void setScreenWidth(tjs_int v) { screenWidth_ = v; }
    tjs_int getScreenHeight() const { return screenHeight_; }
    void setScreenHeight(tjs_int v) { screenHeight_ = v; }

    GLES_DEF_COMMON(OGLDrawDevice)
    GLES_DEF_EXTRA(OGLDrawDevice)

private:
    tjs_int screenWidth_ = 0;
    tjs_int screenHeight_ = 0;
};

#undef GLES_DEF_COMMON
#undef GLES_DEF_EXTRA

// 通用方法面（no-op + 日志；create*/setScreenSize 走类内实现）
#define GLES_COMMON_METHODS(cls)                                                        \
    NCB_PROPERTY(screenWidth, cls::getScreenWidth, cls::setScreenWidth);               \
    NCB_PROPERTY(screenHeight, cls::getScreenHeight, cls::setScreenHeight);            \
    NCB_METHOD_RAW_CALLBACK(setScreenSize, &cls::setScreenSizeCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(makeCurrent, &cls::makeCurrentCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(beginScene, &cls::beginSceneCb, 0);                        \
    NCB_METHOD_RAW_CALLBACK(endScene, &cls::endSceneCb, 0);                            \
    NCB_METHOD_RAW_CALLBACK(capture, &cls::captureCb, 0);                              \
    NCB_METHOD_RAW_CALLBACK(glesCapture, &cls::glesCaptureCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(captureScreen, &cls::captureScreenCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(glesCaptureScreen, &cls::glesCaptureScreenCb, 0);          \
    NCB_METHOD_RAW_CALLBACK(copyLayer, &cls::copyLayerCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(glesCopyLayer, &cls::glesCopyLayerCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(drawLayer, &cls::drawLayerCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(glesDrawLayer, &cls::glesDrawLayerCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(drawAffine, &cls::drawAffineCb, 0);                        \
    NCB_METHOD_RAW_CALLBACK(drawAffineGLES, &cls::drawAffineGLESCb, 0);                \
    NCB_METHOD_RAW_CALLBACK(render, &cls::renderCb, 0);                                \
    NCB_METHOD_RAW_CALLBACK(setMatrix, &cls::setMatrixCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(createModel, &cls::createModelCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(createMatrix, &cls::createMatrixCb, 0);                    \
    NCB_METHOD_RAW_CALLBACK(createDevice, &cls::createDeviceCb, 0)

NCB_REGISTER_CLASS(GLESModule)
{
    Constructor();
    GLES_COMMON_METHODS(GLESModule);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &GLESModule::entryUpdateObjectCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &GLESModule::finalizeCb, 0);
}

NCB_REGISTER_CLASS(GLESAdaptor)
{
    Constructor();
    GLES_COMMON_METHODS(GLESAdaptor);
    NCB_METHOD_RAW_CALLBACK(getModule, &GLESAdaptor::getModuleCb, 0);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &GLESAdaptor::entryUpdateObjectCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesEntry, &GLESAdaptor::glesEntryCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesRemove, &GLESAdaptor::glesRemoveCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &GLESAdaptor::finalizeCb, 0);
}

NCB_REGISTER_CLASS(OGLDrawDevice)
{
    Constructor();
    GLES_COMMON_METHODS(OGLDrawDevice);
    NCB_METHOD_RAW_CALLBACK(getModule, &OGLDrawDevice::getModuleCb, 0);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &OGLDrawDevice::entryUpdateObjectCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesEntry, &OGLDrawDevice::glesEntryCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesRemove, &OGLDrawDevice::glesRemoveCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &OGLDrawDevice::finalizeCb, 0);
}

#undef GLES_COMMON_METHODS
