// krkrgles.cpp
// Phase 0 兼容层（no-op）：注册 krkrgles.dll 的 GLESModule / GLESAdaptor / OGLDrawDevice
// 类，使依赖该插件的游戏（如 yanyun6krkr 的 Live2D 动态CG）脚本流程不再抛异常。
// 方法面对齐 AetherKiri krkrgles.cpp 的 ncbind 注册表；真实渲染在后续 Phase 填充。
#include "ncbind/ncbind.hpp"
#include "tjsCommHead.h"
#include "TVPScript.h" // TVPExecuteExpression

#ifdef __ANDROID__
#include <android/log.h>
#define GLES_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "krkrsdl3-gles", fmt, ##__VA_ARGS__)
#else
#define GLES_LOG(fmt, ...) TVPConsoleLog(fmt, ##__VA_ARGS__)
#endif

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
} // namespace

class GLESModule
{
public:
    GLESModule() = default;

    tjs_int getScreenWidth() const { return screenWidth_; }
    void setScreenWidth(tjs_int v) { screenWidth_ = v; }
    tjs_int getScreenHeight() const { return screenHeight_; }
    void setScreenHeight(tjs_int v) { screenHeight_ = v; }

    static tjs_error OkCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESModule*)
    {
        if (r)
            *r = true;
        return TJS_S_OK;
    }

    static tjs_error setScreenSizeCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, GLESModule* s)
    {
        if (s && p)
        {
            if (n > 0 && p[0])
                s->screenWidth_ = (tjs_int)p[0]->AsInteger();
            if (n > 1 && p[1])
                s->screenHeight_ = (tjs_int)p[1]->AsInteger();
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }

    static tjs_error entryUpdateObjectCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, GLESModule* s)
    {
        GLES_LOG("GLESModule.entryUpdateObject n=%d", (int)n);
        return OkCb(r, n, p, s);
    }

    static tjs_error createModelCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESModule*)
    {
        return CreateByExpr(r, TJS_N("new Live2DModel()"));
    }
    static tjs_error createMatrixCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESModule*)
    {
        return CreateByExpr(r, TJS_N("new Live2DMatrix()"));
    }
    static tjs_error createDeviceCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESModule*)
    {
        return CreateByExpr(r, TJS_N("new Live2DDevice()"));
    }

private:
    tjs_int screenWidth_ = 0;
    tjs_int screenHeight_ = 0;
};

#define GLES_COMMON_METHODS(cls)                                                        \
    NCB_PROPERTY(screenWidth, getScreenWidth, setScreenWidth);                          \
    NCB_PROPERTY(screenHeight, getScreenHeight, setScreenHeight);                       \
    NCB_METHOD_RAW_CALLBACK(setScreenSize, &cls::setScreenSizeCb, 0);                   \
    NCB_METHOD_RAW_CALLBACK(makeCurrent, &cls::OkCb, 0);                                \
    NCB_METHOD_RAW_CALLBACK(beginScene, &cls::OkCb, 0);                                 \
    NCB_METHOD_RAW_CALLBACK(endScene, &cls::OkCb, 0);                                   \
    NCB_METHOD_RAW_CALLBACK(capture, &cls::OkCb, 0);                                    \
    NCB_METHOD_RAW_CALLBACK(glesCapture, &cls::OkCb, 0);                                \
    NCB_METHOD_RAW_CALLBACK(captureScreen, &cls::OkCb, 0);                              \
    NCB_METHOD_RAW_CALLBACK(glesCaptureScreen, &cls::OkCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(copyLayer, &cls::OkCb, 0);                                  \
    NCB_METHOD_RAW_CALLBACK(glesCopyLayer, &cls::OkCb, 0);                              \
    NCB_METHOD_RAW_CALLBACK(drawLayer, &cls::OkCb, 0);                                  \
    NCB_METHOD_RAW_CALLBACK(glesDrawLayer, &cls::OkCb, 0);                              \
    NCB_METHOD_RAW_CALLBACK(drawAffine, &cls::OkCb, 0);                                 \
    NCB_METHOD_RAW_CALLBACK(drawAffineGLES, &cls::OkCb, 0);                             \
    NCB_METHOD_RAW_CALLBACK(render, &cls::OkCb, 0);                                     \
    NCB_METHOD_RAW_CALLBACK(setMatrix, &cls::OkCb, 0);                                  \
    NCB_METHOD_RAW_CALLBACK(createModel, &cls::createModelCb, 0);                       \
    NCB_METHOD_RAW_CALLBACK(createMatrix, &cls::createMatrixCb, 0);                     \
    NCB_METHOD_RAW_CALLBACK(createDevice, &cls::createDeviceCb, 0)

NCB_REGISTER_CLASS(GLESModule)
{
    Constructor();
    GLES_COMMON_METHODS(GLESModule);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &GLESModule::entryUpdateObjectCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &GLESModule::OkCb, 0);
}

class GLESAdaptor
{
public:
    GLESAdaptor() = default;

    tjs_int getScreenWidth() const { return screenWidth_; }
    void setScreenWidth(tjs_int v) { screenWidth_ = v; }
    tjs_int getScreenHeight() const { return screenHeight_; }
    void setScreenHeight(tjs_int v) { screenHeight_ = v; }

    static tjs_error OkCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESAdaptor*)
    {
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error setScreenSizeCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, GLESAdaptor* s)
    {
        if (s && p)
        {
            if (n > 0 && p[0])
                s->screenWidth_ = (tjs_int)p[0]->AsInteger();
            if (n > 1 && p[1])
                s->screenHeight_ = (tjs_int)p[1]->AsInteger();
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error getModuleCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESAdaptor*)
    {
        return CreateByExpr(r, TJS_N("new GLESModule()"));
    }
    static tjs_error createModelCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESAdaptor*)
    {
        return CreateByExpr(r, TJS_N("new Live2DModel()"));
    }
    static tjs_error createMatrixCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESAdaptor*)
    {
        return CreateByExpr(r, TJS_N("new Live2DMatrix()"));
    }
    static tjs_error createDeviceCb(tTJSVariant* r, tjs_int, tTJSVariant**, GLESAdaptor*)
    {
        return CreateByExpr(r, TJS_N("new Live2DDevice()"));
    }

private:
    tjs_int screenWidth_ = 0;
    tjs_int screenHeight_ = 0;
};

NCB_REGISTER_CLASS(GLESAdaptor)
{
    Constructor();
    GLES_COMMON_METHODS(GLESAdaptor);
    NCB_METHOD_RAW_CALLBACK(getModule, &GLESAdaptor::getModuleCb, 0);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &GLESAdaptor::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesEntry, &GLESAdaptor::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesRemove, &GLESAdaptor::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &GLESAdaptor::OkCb, 0);
}

class OGLDrawDevice : public GLESAdaptor
{
public:
    OGLDrawDevice() = default;
    static tjs_error OkCb(tTJSVariant* r, tjs_int, tTJSVariant**, OGLDrawDevice*)
    {
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error setScreenSizeCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, OGLDrawDevice* s)
    {
        return GLESAdaptor::setScreenSizeCb(r, n, p, s);
    }
    static tjs_error getModuleCb(tTJSVariant* r, tjs_int, tTJSVariant**, OGLDrawDevice*)
    {
        return CreateByExpr(r, TJS_N("new GLESModule()"));
    }
    static tjs_error createModelCb(tTJSVariant* r, tjs_int, tTJSVariant**, OGLDrawDevice*)
    {
        return CreateByExpr(r, TJS_N("new Live2DModel()"));
    }
    static tjs_error createMatrixCb(tTJSVariant* r, tjs_int, tTJSVariant**, OGLDrawDevice*)
    {
        return CreateByExpr(r, TJS_N("new Live2DMatrix()"));
    }
    static tjs_error createDeviceCb(tTJSVariant* r, tjs_int, tTJSVariant**, OGLDrawDevice*)
    {
        return CreateByExpr(r, TJS_N("new Live2DDevice()"));
    }
};

NCB_REGISTER_CLASS(OGLDrawDevice)
{
    Constructor();
    GLES_COMMON_METHODS(OGLDrawDevice);
    NCB_METHOD_RAW_CALLBACK(getModule, &OGLDrawDevice::getModuleCb, 0);
    NCB_METHOD_RAW_CALLBACK(entryUpdateObject, &OGLDrawDevice::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesEntry, &OGLDrawDevice::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(glesRemove, &OGLDrawDevice::OkCb, 0);
    NCB_METHOD_RAW_CALLBACK(finalize, &OGLDrawDevice::OkCb, 0);
}

#undef GLES_COMMON_METHODS