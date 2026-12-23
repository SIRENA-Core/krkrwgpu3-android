// krkrgles.cpp
// krkrgles.dll 兼容层 + Live2D 图层桥。
//
// 游戏（yanyun6krkr）脚本侧的调用链（由 TJS 字节码还原，见
// docs/Live2D动态CG修复计划.md §4.11）：
//
//   AffineSourceLive2D.drawAffine / drawAffineGLES
//     → _window.glesCapture(closure, layer)        （mainwindow.tjs KAGWindow）
//       → _glesAdaptor.capture(motionWorkLayer, closure, ...)   （本文件 GLESAdaptor）
//         → 回调 closure(layer, 0, 0)
//             → _window.glesCopyLayer(layer, 0, 0) → _glesAdaptor.copyLayer(...)
//             → _model.device.beginScene(...)  /  _model.render()
//
// 关键点：**渲染驱动在游戏传进来的 TJS 回调里**（capture 的 arg0 是函数对象），
// 插件的 capture 必须真正调用它，否则 model.render() 永不执行、图层永远为空。
// 之前的实现把 capture 做成 no-op，日志里因此只有 makeCurrent、其余桥方法零调用。
#include "ncbind/ncbind.hpp"
#include "tjsCommHead.h"
#include "TVPScript.h"       // TVPExecuteExpression
#include "TVPDebug.h"        // TVPAddLog
#include "Platform.h"        // TVPGetRoughTickCount
#include "tjsNativeLayer.h"  // tTJSNI_BaseLayer / tTJSNC_Layer
#include "tjsNativeBitmap.h" // tTJSNI_Bitmap（drawLayer 的位图源）

#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define GLES_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-gles", fmt, ##__VA_ARGS__)
#else
#define GLES_LOG(fmt, ...) TVPConsoleLog(fmt, ##__VA_ARGS__)
#endif

// krkrlive2d.dll 提供：把当前 Live2D 合成帧回填到 KAG 图层（定义于 krkrlive2d.cpp）
namespace krkrwgpu3
{
bool Live2DCompositeToScreen();
bool Live2DBlitToLayer(iTJSDispatch2* layerObj);
bool Live2DBridgeRecentlyActive();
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
                case tvtObject:
                    GLES_LOG("  %s p[%d]=object", who, (int)i);
                    break;
                default:
                    GLES_LOG("  %s p[%d]=type %d", who, (int)i, p[i]->Type());
                    break;
            }
        }
    }

    // ---- 图层解析 -----------------------------------------------------------
    // 桥方法收到的参数形态随调用点而异（layer 直接传入 / 对象带 targetLayer 等
    // 属性 / 回调对象持有 owner），逐个候选探测，取第一个真正的 Layer 原生实例。
    bool IsLayerDispatch(iTJSDispatch2* obj)
    {
        if (!obj)
            return false;
        tTJSNI_BaseLayer* layer = nullptr;
        return TJS_SUCCEEDED(obj->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                        (iTJSNativeInstance**)&layer)) &&
               layer != nullptr;
    }

    bool GetDispatchProperty(iTJSDispatch2* obj, const tjs_char* name, tTJSVariant& result)
    {
        result.Clear();
        if (!obj)
            return false;
        return TJS_SUCCEEDED(obj->PropGet(TJS_IGNOREPROP, name, nullptr, &result, obj));
    }

    tTJSNI_BaseLayer* AsLayer(iTJSDispatch2* obj)
    {
        if (!obj)
            return nullptr;
        tTJSNI_BaseLayer* layer = nullptr;
        if (TJS_SUCCEEDED(obj->NativeInstanceSupport(TJS_NIS_GETINSTANCE,
                                                     tTJSNC_Layer::ClassID,
                                                     (iTJSNativeInstance**)&layer)))
            return layer;
        return nullptr;
    }

    // 对象的「可绘制位图」：Layer → 主图像；Bitmap → 位图本体。
    // drawLayer 的源实参就是这个（游戏把 CG 装进 Layer 后传下来画）。
    iTVPBaseBitmap* AsBitmap(iTJSDispatch2* obj)
    {
        if (!obj)
            return nullptr;
        if (tTJSNI_BaseLayer* layer = AsLayer(obj))
            return layer->GetMainImage();
        tTJSNI_Bitmap* bmp = nullptr;
        if (TJS_SUCCEEDED(obj->NativeInstanceSupport(TJS_NIS_GETINSTANCE,
                                                     tTJSNC_Bitmap::ClassID,
                                                     (iTJSNativeInstance**)&bmp)) &&
            bmp)
            return bmp->GetBitmap();
        return nullptr;
    }

    bool IsNumeric(const tTJSVariant& v)
    {
        return v.Type() == tvtInteger || v.Type() == tvtReal;
    }

    // drawLayer / glesDrawLayer 的实参形态（AetherKiri 语义，见
    // GlesCaptureUtils.h 与 DrawLayerNative）：
    //   drawLayer(源, 目标, dx, dy, dw, dh, sx, sy, sw, sh)
    // 源 = Layer/Bitmap（要画的 CG），目标 = 要写入的 Layer。
    // 旧实现把它当成 Live2D 回填调用（把模型帧写进目标层），对静态 CG 是错的：
    // 游戏正是用这条路把「静态 CG 变体」画进 GLES 图层，模型帧会顶掉 CG，
    // 或者（模型未驱动时）什么都不画 → 该层空 → CG 区域全黑。
    bool DrawLayerFromArgs(tjs_int n, tTJSVariant** p)
    {
        if (!p)
            return false;
        tTJSNI_BaseLayer* dst = nullptr;
        iTVPBaseBitmap* src = nullptr;
        int dstIndex = -1, srcIndex = -1;
        for (tjs_int i = 0; i < n; ++i)
        {
            if (!p[i] || p[i]->Type() != tvtObject)
                continue;
            iTJSDispatch2* obj = p[i]->AsObjectNoAddRef();
            if (!obj)
                continue;
            if (!dst)
            {
                if (tTJSNI_BaseLayer* layer = AsLayer(obj))
                {
                    dst = layer;
                    dstIndex = (int)i;
                    continue;
                }
            }
            if (!src)
            {
                if (iTVPBaseBitmap* bitmap = AsBitmap(obj))
                {
                    src = bitmap;
                    srcIndex = (int)i;
                }
            }
        }
        if (!dst || !src)
            return false;

        // 目标层图像：优先主图像（游戏通常先把图装进 Layer 再画）。
        iTVPBaseBitmap* dstBitmap = dst->GetMainImage();
        if (!dstBitmap)
            return false;

        // 数值实参：跳过两个对象下标之后的数字按顺序解释为
        // dx, dy, dw, dh, sx, sy, sw, sh。
        std::vector<tjs_real> nums;
        const int firstNumeric = (srcIndex > dstIndex ? dstIndex : srcIndex) + 1;
        for (tjs_int i = firstNumeric; i < n; ++i)
            if (p[i] && IsNumeric(*p[i]))
                nums.push_back((tjs_real)*p[i]);

        const tjs_int dw = nums.size() > 2 ? (tjs_int)nums[2] : dstBitmap->GetWidth();
        const tjs_int dh = nums.size() > 3 ? (tjs_int)nums[3] : dstBitmap->GetHeight();
        const tjs_int dx = nums.size() > 0 ? (tjs_int)nums[0] : 0;
        const tjs_int dy = nums.size() > 1 ? (tjs_int)nums[1] : 0;
        const tjs_int sx = nums.size() > 4 ? (tjs_int)nums[4] : 0;
        const tjs_int sy = nums.size() > 5 ? (tjs_int)nums[5] : 0;
        const tjs_int sw = nums.size() > 6 ? (tjs_int)nums[6] : src->GetWidth();
        const tjs_int sh = nums.size() > 7 ? (tjs_int)nums[7] : src->GetHeight();
        if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
            return false;

        const tTVPRect dest(dx, dy, dx + dw, dy + dh);
        const tTVPRect srcrect(sx, sy, sx + sw, sy + sh);
        try
        {
            dst->StretchCopy(dest, src, srcrect, stNearest, 0.0);
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    iTJSDispatch2* ResolveLayerDispatchFromVariant(const tTJSVariant& value, int depth = 0)
    {
        if (depth > 4 || value.Type() != tvtObject || !value.AsObjectNoAddRef())
            return nullptr;

        iTJSDispatch2* base = value.AsObjectNoAddRef();
        const tTJSVariantClosure closure = value.AsObjectClosureNoAddRef();
        iTJSDispatch2* candidates[] = {base, closure.ObjThis, closure.Object, nullptr};

        for (auto* candidate : candidates)
            if (IsLayerDispatch(candidate))
                return candidate;

        static const tjs_char* kExplicitLayerProps[] = {
            TJS_N("targetLayer"), TJS_N("_targetLayer"), TJS_N("renderTarget"),
            TJS_N("_renderTarget"), TJS_N("layer"), TJS_N("_layer"),
            TJS_N("baseLayer"), TJS_N("_base"), TJS_N("base"), TJS_N("fore"),
            TJS_N("back"), TJS_N("primaryLayer"), nullptr,
        };
        static const tjs_char* kOwnerLayerProps[] = {
            TJS_N("owner"), TJS_N("_owner"), TJS_N("parent"), nullptr,
        };

        auto tryProps = [&](const tjs_char* const* props) -> iTJSDispatch2* {
            for (auto* candidate : candidates)
            {
                if (!candidate)
                    continue;
                for (int i = 0; props[i]; ++i)
                {
                    tTJSVariant prop;
                    if (!GetDispatchProperty(candidate, props[i], prop) ||
                        prop.Type() != tvtObject || !prop.AsObjectNoAddRef() ||
                        prop.AsObjectNoAddRef() == candidate || prop.AsObjectNoAddRef() == base)
                        continue;
                    if (iTJSDispatch2* resolved = ResolveLayerDispatchFromVariant(prop, depth + 1))
                        return resolved;
                }
            }
            return nullptr;
        };

        if (iTJSDispatch2* resolved = tryProps(kExplicitLayerProps))
            return resolved;
        return tryProps(kOwnerLayerProps);
    }

    iTJSDispatch2* FindLayerInParams(tjs_int n, tTJSVariant** p)
    {
        if (!p)
            return nullptr;
        for (tjs_int i = 0; i < n; ++i)
        {
            if (!p[i])
                continue;
            if (iTJSDispatch2* layer = ResolveLayerDispatchFromVariant(*p[i]))
                return layer;
        }
        return nullptr;
    }

    // ---- capture 回调 --------------------------------------------------------
    // 游戏传入的第一个函数对象就是绘制驱动（见文件头调用链）；选出它的索引，
    // 并把「目标图层」作为唯一实参回调。AetherKiri 语义：native
    // capture(target, callback, context, flags) 里 target 是渲染目标、不是回调实参。
    bool IsCallable(const tTJSVariant* value)
    {
        if (!value || value->Type() != tvtObject)
            return false;
        const tTJSVariantClosure closure = value->AsObjectClosureNoAddRef();
        if (!closure.Object)
            return false;
        try
        {
            return closure.IsInstanceOf(0, nullptr, nullptr, TJS_N("Function"), nullptr) ==
                   TJS_S_TRUE;
        }
        catch (...)
        {
            return false;
        }
    }

    int CaptureCallbackIndex(tjs_int n, tTJSVariant** p)
    {
        if (!p)
            return -1;
        for (tjs_int i = 0; i < n && i < 4; ++i)
            if (IsCallable(p[i]))
                return (int)i;
        return -1;
    }

    // 回调参数形态 = AetherKiri 语义：callback(width, height, context)。
    // 游戏侧闭包（AffineSourceLive2D.drawAffine 的匿名函数，obj#48）形参 3 个：
    //   function(w, h, ctx) { if (ctx) glesCopyLayer(ctx,0,0); beginScene(w,h); render(); }
    // 其中 ctx = capture 的第 3 个实参（mosaic 时是 temporaryLayer，否则 void），
    // 不能拿 target 顶替：闭包以此判断是否走 mosaic 分支。
    void InvokeCaptureCallback(tjs_int n, tTJSVariant** p, tjs_int width, tjs_int height)
    {
        const int index = CaptureCallbackIndex(n, p);
        if (index < 0)
            return;
        const tTJSVariantClosure callback = p[index]->AsObjectClosureNoAddRef();
        tTJSVariant wVar(width > 0 ? width : 1920);
        tTJSVariant hVar(height > 0 ? height : 1080);
        tTJSVariant ctxVar;
        if (n > index + 1 && p[index + 1] && p[index + 1]->Type() != tvtVoid)
            ctxVar = *p[index + 1];
        tTJSVariant* args[] = {&wVar, &hVar, &ctxVar};
        try
        {
            callback.FuncCall(0, nullptr, nullptr, nullptr, 3, args, nullptr);
        }
        catch (...)
        {
            GLES_LOG("capture callback threw");
        }
    }
} // namespace

// ---- 方法实现：每个类各一套静态方法（类内实现过于庞大，统一放这里，
//      用 Cls 模板参数区分日志标签）----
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
        /* Phase 5：每帧合成当前 Live2D 到窗口画面（register 钩子，幂等） */        \
        krkrwgpu3::Live2DCompositeToScreen();                                       \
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
    /* capture(target, callback, ...)：调用游戏传入的回调，渲染驱动在其内部。   */ \
    static tjs_error captureCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls* s) \
    {                                                                              \
        static int c = 0;                                                          \
        const bool on = TraceCall(#Cls "::capture", c);                            \
        if (on)                                                                    \
            DumpParams(#Cls "::capture", n, p);                                    \
        iTJSDispatch2* layer = FindLayerInParams(n, p);                            \
        if (layer)                                                                 \
            g_registeredLayer = layer;                                             \
        InvokeCaptureCallback(n, p, s ? s->screenWidth_ : 0,                       \
                              s ? s->screenHeight_ : 0);                           \
        /* 回调里已经渲染好模型（未调用 copyLayer 时由这里回填），保证 target      \
           图层有内容——游戏随后把它当作本源的图像参与合成与触摸判定。 */         \
        if (layer)                                                                 \
            krkrwgpu3::Live2DBlitToLayer(layer);                                    \
        if (r)                                                                     \
        {                                                                          \
            if (layer)                                                             \
                *r = tTJSVariant(layer, layer);                                    \
            else                                                                   \
                *r = true;                                                         \
        }                                                                          \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error captureScreenCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,   \
                                     Cls* s)                                       \
    {                                                                              \
        return captureCb(r, n, p, s);                                              \
    }                                                                              \
    /* copyLayer(layer, x, y[, w, h])：把当前模型合成帧回填到目标图层（Live2D 路径）。 */ \
    static tjs_error copyLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        const bool on = TraceCall(#Cls "::copyLayer", c);                          \
        if (on)                                                                    \
            DumpParams(#Cls "::copyLayer", n, p);                                  \
        iTJSDispatch2* layer = FindLayerInParams(n, p);                            \
        if (layer)                                                                 \
        {                                                                          \
            g_registeredLayer = layer;                                             \
            krkrwgpu3::Live2DBlitToLayer(layer);                                    \
        }                                                                          \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    /* drawLayer(源, 目标, dx,dy,dw,dh, sx,sy,sw,sh)：把源 Layer/Bitmap 的图    \
       拷进目标 Layer。这是游戏画「GLES 图层内容」（含静态 CG 变体）的通道，    \
       必须真拷：旧实现把它当 Live2D 回填，静态 CG 会被模型帧顶掉或整个不画。 */ \
    static tjs_error drawLayerCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        const bool on = TraceCall(#Cls "::drawLayer", c);                          \
        if (on)                                                                    \
            DumpParams(#Cls "::drawLayer", n, p);                                  \
        const bool drawn = DrawLayerFromArgs(n, p);                                \
        if (on)                                                                    \
            GLES_LOG("%s::drawLayer -> %s", #Cls, drawn ? "copied" : "unresolved");\
        if (r)                                                                     \
            *r = drawn;                                                            \
        return TJS_S_OK;                                                           \
    }                                                                              \
    /* drawAffine(source, matrix, layer, ...)：源对象自带 drawAffineGLES 时由  \
       游戏在 GLESAffineLayer 里转调（见 glesaffinelayer.tjs obj#178）。本层    \
       无法替游戏做仿射变换，只能保证「源 → 目标」原样落位；能解析出位图源时    \
       退化为整体拷贝（比整块不画更接近正确，且不会用模型帧污染目标层）。 */     \
    static tjs_error drawAffineCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        const bool on = TraceCall(#Cls "::drawAffine", c);                         \
        if (on)                                                                    \
            DumpParams(#Cls "::drawAffine", n, p);                                 \
        const bool drawn = DrawLayerFromArgs(n, p);                                \
        if (on)                                                                    \
            GLES_LOG("%s::drawAffine -> %s", #Cls, drawn ? "copied" : "unresolved");\
        if (r)                                                                     \
            *r = drawn;                                                            \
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
        /* 游戏在此登记逐帧更新对象（Live2D 的 updateTime 驱动）。                  \
           参数里的 Layer（若有）记下来，供后续桥方法兜底。 */                     \
        iTJSDispatch2* layer = FindLayerInParams(n, p);                            \
        if (layer)                                                                 \
            g_registeredLayer = layer;                                             \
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
        /* getModule("live2d")：返回模块字典（createModel/createDevice/...）。      \
           游戏优先走 DrawDevice.getModule 分支；本类保留同构方法面。 */           \
        return CreateByExpr(r, TJS_N("new GLESModule()"));                         \
    }                                                                              \
    static tjs_error glesEntryCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Cls*) \
    {                                                                              \
        static int c = 0;                                                          \
        if (TraceCall(#Cls "::glesEntry", c))                                      \
            DumpParams(#Cls "::glesEntry", n, p);                                  \
        /* glesEntry(name, handler)：游戏用 (name → handler) 字典登记绘制对象，    \
           本工程在 capture 回调里直接驱动，无需登记表。 */                        \
        if (r)                                                                     \
            *r = true;                                                             \
        return TJS_S_OK;                                                           \
    }                                                                              \
    static tjs_error glesRemoveCb(tTJSVariant* r, tjs_int, tTJSVariant**, Cls*)    \
    {                                                                              \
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

// 当前登记的图层（entryUpdateObject / capture / copyLayer 记录，供跨类兜底）。
// 注：脚本侧并不直接使用，保留是给后续按名索引的扩展与诊断。
static iTJSDispatch2* g_registeredLayer = nullptr;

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

// 通用方法面（create*/setScreenSize 走类内实现）
#define GLES_COMMON_METHODS(cls)                                                        \
    NCB_PROPERTY(screenWidth, cls::getScreenWidth, cls::setScreenWidth);               \
    NCB_PROPERTY(screenHeight, cls::getScreenHeight, cls::setScreenHeight);            \
    NCB_METHOD_RAW_CALLBACK(setScreenSize, &cls::setScreenSizeCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(makeCurrent, &cls::makeCurrentCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(beginScene, &cls::beginSceneCb, 0);                        \
    NCB_METHOD_RAW_CALLBACK(endScene, &cls::endSceneCb, 0);                            \
    NCB_METHOD_RAW_CALLBACK(capture, &cls::captureCb, 0);                              \
    NCB_METHOD_RAW_CALLBACK(glesCapture, &cls::captureCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(captureScreen, &cls::captureScreenCb, 0);                  \
    NCB_METHOD_RAW_CALLBACK(glesCaptureScreen, &cls::captureScreenCb, 0);              \
    NCB_METHOD_RAW_CALLBACK(copyLayer, &cls::copyLayerCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(glesCopyLayer, &cls::copyLayerCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(drawLayer, &cls::drawLayerCb, 0);                          \
    NCB_METHOD_RAW_CALLBACK(glesDrawLayer, &cls::drawLayerCb, 0);                      \
    NCB_METHOD_RAW_CALLBACK(drawAffine, &cls::drawAffineCb, 0);                        \
    NCB_METHOD_RAW_CALLBACK(drawAffineGLES, &cls::drawAffineCb, 0);                    \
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
    NCB_METHOD_RAW_CALLBACK(getModule, &GLESModule::getModuleCb, 0);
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
