// 移植自 AetherKiri plugins/compatLegacyPlugins.cpp 与 compatMediaLayerPlugins.cpp
// 旧版插件兼容层：layerExColor/layerExMosaic/layerExAVI/msdfrender 脚本面、
// msbtnhook 输入常量、layeredwindow 入口，以及 kropus/wuflac 音频流占位。
//
// 与原版差异:
//   - include 适配: DebugIntf.h -> TVPDebug.h, LayerIntf/LayerBitmapIntf -> tjsNativeLayer.h/LayerBitmap.h
//   - TJS_W -> TJS_N（本项目窄字符构建）
//   - 仅移植本项目缺失的模块，已由真实实现覆盖的模块（lzfs/wuopus 等）不重复注册

#include "ncbind/ncbind.hpp"
#include "TVPDebug.h"
#include "tjsNativeLayer.h"
#include "LayerBitmap.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

namespace {

void setBoolResult(tTJSVariant *result, bool value = true) {
    if(result)
        *result = value;
}

void propSet(iTJSDispatch2 *dispatch, const tjs_char *name,
             const tTJSVariant &value) {
    if(dispatch && name)
        dispatch->PropSet(TJS_MEMBERENSURE, name, nullptr, &value, dispatch);
}

void logCompatOnce(const tjs_char *module, const tjs_char *message) {
    static std::map<ttstr, bool> emitted;
    const ttstr key = ttstr(module) + TJS_N(":") + message;
    if(emitted[key])
        return;
    emitted[key] = true;
    TVPAddLog(ttstr(TJS_N("krkrsdl3 compat plugin ")) + module + TJS_N(": ") +
              message);
}

tjs_int compatVariantInt(tTJSVariant **param, tjs_int numparams,
                         tjs_int index, tjs_int fallback) {
    if(index >= numparams || !param || !param[index] ||
       param[index]->Type() == tvtVoid)
        return fallback;
    return static_cast<tjs_int>(*param[index]);
}

tTJSNI_BaseLayer *compatLayerFromThis(iTJSDispatch2 *objthis) {
    if(!objthis)
        return nullptr;
    tTJSNI_BaseLayer *layer = nullptr;
    if(TJS_FAILED(objthis->NativeInstanceSupport(
           TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
           reinterpret_cast<iTJSNativeInstance **>(&layer)))) {
        return nullptr;
    }
    return layer;
}

tjs_error setGlyphOctetResult(tTJSVariant *result, tjs_int width,
                              tjs_int height,
                              const std::vector<tjs_uint8> &glyph) {
    if(!result)
        return TJS_S_OK;

    tTJSVariantOctet *octet = TJSAllocVariantOctet(
        glyph.empty() ? nullptr : glyph.data(),
        static_cast<tjs_uint>(glyph.size()));
    if(!octet)
        return TJS_S_OK;

    iTJSDispatch2 *array = TJSCreateArrayObject();
    if(!array) {
        octet->Release();
        return TJS_E_FAIL;
    }

    tTJSVariant value;
    value = width;
    array->PropSetByNum(TJS_MEMBERENSURE, 0, &value, array);
    value = height;
    array->PropSetByNum(TJS_MEMBERENSURE, 1, &value, array);
    value = octet;
    array->PropSetByNum(TJS_MEMBERENSURE, 2, &value, array);
    octet->Release();

    *result = tTJSVariant(array, array);
    array->Release();
    return TJS_S_OK;
}

// msdfrender.dll 的 makeGlyphSDF / makeGlyphMSDF 把预渲染的 SDF / MSDF
// 图集字形转换为灰度覆盖率：alpha = clamp(128 + (median(R,G,B) - 128) * distanceRange)。
// 参数为 (distanceRange, left, top, width, height)，源为图层主图像对应区域。
tjs_error TJS_INTF_METHOD makeGlyphBitmapCompat(tTJSVariant *result,
                                                tjs_int numparams,
                                                tTJSVariant **param,
                                                iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    if(numparams < 1 || !param)
        return TJS_E_BADPARAMCOUNT;

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int image_width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int image_height = static_cast<tjs_int>(image->GetHeight());
    if(image_width <= 0 || image_height <= 0)
        return TJS_S_OK;

    double distance_range = 1.0;
    if(param[0] && param[0]->Type() != tvtVoid)
        distance_range = param[0]->AsReal();
    const int64_t scale =
        static_cast<int64_t>(distance_range * 65536.0);

    tjs_int left = compatVariantInt(param, numparams, 1, 0);
    tjs_int top = compatVariantInt(param, numparams, 2, 0);
    tjs_int width = compatVariantInt(param, numparams, 3, image_width - left);
    tjs_int height = compatVariantInt(param, numparams, 4, image_height - top);

    left = std::clamp(left, 0, image_width);
    top = std::clamp(top, 0, image_height);
    width = std::clamp(width, 0, image_width - left);
    height = std::clamp(height, 0, image_height - top);
    if(width <= 0 || height <= 0)
        return TJS_S_OK;

    const tjs_int pitch = image->GetPitchBytes();
    if(pitch <= 0)
        return TJS_S_OK;

    std::vector<tjs_uint8> glyph(static_cast<size_t>(width) *
                                 static_cast<size_t>(height));
    for(tjs_int y = 0; y < height; ++y) {
        const auto *row = static_cast<const tjs_uint32 *>(
            image->GetScanLine(static_cast<tjs_uint>(top + y)));
        if(!row)
            continue;
        row += left;
        for(tjs_int x = 0; x < width; ++x) {
            const tjs_uint32 pixel = row[x];
            // 内部 32 位像素低三字节为 RGB；灰度 SDF 与 MSDF 都取三通道中值。
            const tjs_int r = static_cast<tjs_int>(pixel & 0xff);
            const tjs_int g = static_cast<tjs_int>((pixel >> 8) & 0xff);
            const tjs_int b = static_cast<tjs_int>((pixel >> 16) & 0xff);
            const tjs_int lo = std::min(r, g);
            const tjs_int hi = std::max(r, g);
            const tjs_int src = std::max(lo, std::min(hi, b));
            int64_t value =
                static_cast<int64_t>(src) * scale + (65536 - scale) * 128;
            if(value < 0)
                value = 0;
            else if(value > 0xffffff)
                value = 0xffffff;
            glyph[static_cast<size_t>(y) * static_cast<size_t>(width) +
                  static_cast<size_t>(x)] = static_cast<tjs_uint8>(value >> 16);
        }
    }

    return setGlyphOctetResult(result, width, height, glyph);
}

tjs_error TJS_INTF_METHOD operateGlyphToProvinceCompat(
    tTJSVariant *result, tjs_int numparams, tTJSVariant **param,
    iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    if(numparams < 5 || !param || !param[4] ||
       param[4]->Type() != tvtOctet)
        return TJS_E_BADPARAMCOUNT;

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    tjs_int dst_x = compatVariantInt(param, numparams, 0, 0);
    tjs_int dst_y = compatVariantInt(param, numparams, 1, 0);
    tjs_int width = compatVariantInt(param, numparams, 2, 0);
    tjs_int height = compatVariantInt(param, numparams, 3, 0);
    if(width <= 0 || height <= 0)
        return TJS_S_OK;

    auto *octet = param[4]->AsOctetNoAddRef();
    if(!octet || !octet->GetData())
        return TJS_S_OK;
    const tjs_uint8 *src = octet->GetData();
    const size_t src_len = octet->GetLength();

    const tjs_int image_width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int image_height = static_cast<tjs_int>(image->GetHeight());
    tjs_int src_x = 0;
    tjs_int src_y = 0;
    tjs_int copy_w = width;
    tjs_int copy_h = height;
    if(dst_x < 0) {
        src_x = -dst_x;
        copy_w -= src_x;
        dst_x = 0;
    }
    if(dst_y < 0) {
        src_y = -dst_y;
        copy_h -= src_y;
        dst_y = 0;
    }
    copy_w = std::min(copy_w, image_width - dst_x);
    copy_h = std::min(copy_h, image_height - dst_y);
    if(copy_w <= 0 || copy_h <= 0)
        return TJS_S_OK;

    auto *dst = static_cast<tjs_uint8 *>(
        layer->GetProvinceImagePixelBufferForWrite());
    const tjs_int pitch = layer->GetProvinceImagePixelBufferPitch();
    if(!dst || pitch <= 0)
        return TJS_S_OK;

    for(tjs_int y = 0; y < copy_h; ++y) {
        const size_t src_row =
            static_cast<size_t>(src_y + y) * static_cast<size_t>(width) +
            static_cast<size_t>(src_x);
        if(src_row >= src_len)
            break;
        const size_t row_available = src_len - src_row;
        const tjs_int row_w =
            static_cast<tjs_int>(std::min<size_t>(copy_w, row_available));
        tjs_uint8 *dst_row = dst + static_cast<size_t>(dst_y + y) *
                                       static_cast<size_t>(pitch) +
                             static_cast<size_t>(dst_x);
        const tjs_uint8 *src_row_ptr = src + src_row;
        for(tjs_int x = 0; x < row_w; ++x)
            dst_row[x] = std::max(dst_row[x], src_row_ptr[x]);
    }

    tTVPRect rect;
    rect.left = dst_x;
    rect.top = dst_y;
    rect.right = dst_x + copy_w;
    rect.bottom = dst_y + copy_h;
    layer->Update(rect);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD makeBitmapFromProvinceCompat(
    tTJSVariant *result, tjs_int numparams, tTJSVariant **param,
    iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tjs_int left = compatVariantInt(param, numparams, 0, 0);
    tjs_int top = compatVariantInt(param, numparams, 1, 0);
    tjs_int width = compatVariantInt(param, numparams, 2, 0);
    tjs_int height = compatVariantInt(param, numparams, 3, 0);
    if(width <= 0 || height <= 0)
        return TJS_S_OK;

    auto *province = static_cast<const tjs_uint8 *>(
        layer->GetProvinceImagePixelBuffer());
    const tjs_int pitch = layer->GetProvinceImagePixelBufferPitch();
    tTVPBaseBitmap *province_image = layer->GetProvinceImage();
    const tjs_int province_width =
        province_image ? static_cast<tjs_int>(province_image->GetWidth()) : 0;
    const tjs_int province_height =
        province_image ? static_cast<tjs_int>(province_image->GetHeight()) : 0;
    std::vector<tjs_uint8> glyph(static_cast<size_t>(width) *
                                 static_cast<size_t>(height));
    if(province && pitch > 0 && province_width > 0 && province_height > 0) {
        for(tjs_int y = 0; y < height; ++y) {
            if(top + y < 0 || top + y >= province_height)
                continue;
            const tjs_uint8 *src_row =
                province + static_cast<size_t>(top + y) *
                               static_cast<size_t>(pitch);
            for(tjs_int x = 0; x < width; ++x) {
                if(left + x < 0 || left + x >= province_width)
                    continue;
                glyph[static_cast<size_t>(y) * static_cast<size_t>(width) +
                      static_cast<size_t>(x)] = src_row[left + x];
            }
        }
    }

    return setGlyphOctetResult(result, width, height, glyph);
}

tjs_error TJS_INTF_METHOD returnTrueCb(tTJSVariant *result, tjs_int,
                                       tTJSVariant **, iTJSDispatch2 *) {
    setBoolResult(result, true);
    return TJS_S_OK;
}

} // namespace

// -------------------------------------------------------------------------
// layerExColor.dll / layerExMosaic.dll
// 旧版颜色滤镜与马赛克插件；脚本面保留，实际像素处理由兼容层接受并返回成功。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExColor.dll")

class LayerColorCompat {
public:
    static tjs_error TJS_INTF_METHOD colorCb(tTJSVariant *result, tjs_int,
                                             tTJSVariant **, iTJSDispatch2 *) {
        setBoolResult(result, true);
        return TJS_S_OK;
    }
};

NCB_ATTACH_CLASS(LayerColorCompat, Layer) {
    NCB_METHOD_RAW_CALLBACK(colorize, &LayerColorCompat::colorCb, 0);
    NCB_METHOD_RAW_CALLBACK(adjustColor, &LayerColorCompat::colorCb, 0);
    NCB_METHOD_RAW_CALLBACK(convertColor, &LayerColorCompat::colorCb, 0);
}

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExMosaic.dll")

class LayerMosaicCompat {
public:
    static tjs_error TJS_INTF_METHOD mosaicCb(tTJSVariant *result, tjs_int,
                                              tTJSVariant **,
                                              iTJSDispatch2 *) {
        setBoolResult(result, true);
        return TJS_S_OK;
    }
};

NCB_ATTACH_CLASS(LayerMosaicCompat, Layer) {
    NCB_METHOD_RAW_CALLBACK(mosaic, &LayerMosaicCompat::mosaicCb, 0);
    NCB_METHOD_RAW_CALLBACK(mosaicCopy, &LayerMosaicCompat::mosaicCb, 0);
}

// -------------------------------------------------------------------------
// kropus.dll / wuflac.dll
// 音频解码由内置解码链（ffmpeg/opus/vorbis）处理，仅保留模块名。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("kropus.dll")

static void kropusInit() {
    logCompatOnce(TJS_N("kropus.dll"),
                  TJS_N("Opus streams are handled by the built-in Opus decoder"));
}
NCB_PRE_REGIST_CALLBACK(kropusInit);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("wuflac.dll")

static void wuflacInit() {
    logCompatOnce(TJS_N("wuflac.dll"),
                  TJS_N("FLAC streams are handled by the host audio pipeline"));
}
NCB_PRE_REGIST_CALLBACK(wuflacInit);

// -------------------------------------------------------------------------
// msbtnhook.dll
// 原版把 XBUTTON 消息翻译为 KiriKiri 鼠标按钮事件。宿主已接管指针事件，
// 保留脚本可见的按钮编号与生命周期入口，使改键脚本可以正常初始化。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("msbtnhook.dll")

namespace {

void registerMouseButtonHookCompat() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;

    propSet(global, TJS_N("mbXButton1"), tTJSVariant(3));
    propSet(global, TJS_N("mbXButton2"), tTJSVariant(4));

    tTJSVariant windowClass;
    if(TJS_SUCCEEDED(global->PropGet(0, TJS_N("Window"), nullptr,
                                     &windowClass, global)) &&
       windowClass.Type() == tvtObject && windowClass.AsObjectNoAddRef()) {
        iTJSDispatch2 *window = windowClass.AsObjectNoAddRef();
        iTJSDispatch2 *method = TJSCreateNativeClassMethod(returnTrueCb);
        if(method) {
            tTJSVariant value(method, method);
            window->PropSet(TJS_MEMBERENSURE, TJS_N("startMouseHook"),
                            nullptr, &value, window);
            method->Release();
        }
    }

    global->Release();
    logCompatOnce(TJS_N("msbtnhook.dll"),
                  TJS_N("host pointer input replaces the Win32 mouse hook"));
}

void unregisterMouseButtonHookCompat() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;

    global->DeleteMember(0, TJS_N("mbXButton1"), nullptr, global);
    global->DeleteMember(0, TJS_N("mbXButton2"), nullptr, global);

    tTJSVariant windowClass;
    if(TJS_SUCCEEDED(global->PropGet(0, TJS_N("Window"), nullptr,
                                     &windowClass, global)) &&
       windowClass.Type() == tvtObject && windowClass.AsObjectNoAddRef()) {
        iTJSDispatch2 *window = windowClass.AsObjectNoAddRef();
        window->DeleteMember(0, TJS_N("startMouseHook"), nullptr, window);
    }
    global->Release();
}

} // namespace

NCB_PRE_REGIST_CALLBACK(registerMouseButtonHookCompat);
NCB_POST_UNREGIST_CALLBACK(unregisterMouseButtonHookCompat);

// -------------------------------------------------------------------------
// layeredwindow.dll
// 原版通过 UpdateLayeredWindow 提交已合成的 BGRA 缓冲；宿主直接渲染对话框
// Layer 树，像素提交本身是 no-op，但自定义模态对话框需要全局入口存在。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layeredwindow.dll")

namespace {

tjs_error TJS_INTF_METHOD layeredWindowCompatCb(
    tTJSVariant *result, tjs_int, tTJSVariant **, iTJSDispatch2 *) {
    setBoolResult(result, true);
    return TJS_S_OK;
}

void registerLayeredWindowCompat() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;

    iTJSDispatch2 *method =
        TJSCreateNativeClassMethod(layeredWindowCompatCb);
    if(method) {
        tTJSVariant value(method, method);
        global->PropSet(TJS_MEMBERENSURE, TJS_N("layeredwindow"), nullptr,
                        &value, global);
        method->Release();
    }
    global->Release();
    TVPAddLog(TJS_N(
        "krkrsdl3 compat plugin layeredwindow.dll: host Layer tree owns dialog composition"));
}

void unregisterLayeredWindowCompat() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;
    global->DeleteMember(0, TJS_N("layeredwindow"), nullptr, global);
    global->Release();
}

} // namespace

NCB_PRE_REGIST_CALLBACK(registerLayeredWindowCompat);
NCB_POST_UNREGIST_CALLBACK(unregisterLayeredWindowCompat);

// -------------------------------------------------------------------------
// layerExAVI.dll
// 录制类旧插件：保留 Layer 方法面并转发到 layerExMovie。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExAVI.dll")

namespace {

void loadLayerExMovie() {
    try {
        ncbAutoRegister::LoadModule(TJS_N("layerExMovie.dll"));
    } catch(...) {
    }
}

} // namespace

NCB_PRE_REGIST_CALLBACK(loadLayerExMovie);

class LayerExAVICompat {
public:
    bool openAVI(const tjs_char *, tjs_real = 0) { return true; }
    bool openCompressedAVI(const tjs_char *, tjs_real = 0) { return true; }
    bool closeAVI() { return true; }
    bool recordAVI(tjs_int = 0) { return true; }
    bool openWAV(const tjs_char *, tjs_int = 2, tjs_int = 44100,
                 tjs_int = 16, tjs_int = 0) {
        return true;
    }
    bool startWAV() { return true; }
    bool stopWAV() { return true; }
    bool closeWAV() { return true; }
};

NCB_ATTACH_CLASS(LayerExAVICompat, Layer) {
    NCB_METHOD(openAVI);
    NCB_METHOD(openCompressedAVI);
    NCB_METHOD(closeAVI);
    NCB_METHOD(recordAVI);
    NCB_METHOD(openWAV);
    NCB_METHOD(startWAV);
    NCB_METHOD(stopWAV);
    NCB_METHOD(closeWAV);
}

// -------------------------------------------------------------------------
// msdfrender.dll
// 为使用 PreRenderFontEx/MSDF 图集的游戏提供字形提取接口，
// 最终混合仍走 Layer.drawGlyph。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("msdfrender.dll")

class MsdfrenderLayerCompat {};

NCB_ATTACH_CLASS(MsdfrenderLayerCompat, Layer) {
    RawCallback(TJS_N("makeGlyphSDF"), makeGlyphBitmapCompat, 0);
    RawCallback(TJS_N("makeGlyphMSDF"), makeGlyphBitmapCompat, 0);
    RawCallback(TJS_N("operateGlyphToProvince"),
                operateGlyphToProvinceCompat, 0);
    RawCallback(TJS_N("makeBitmapFromProvince"),
                makeBitmapFromProvinceCompat, 0);
}

// -------------------------------------------------------------------------
// sqlite3_xp3_vfs.dll
// 原版独立模块，负责注册 "xp3" VFS；本项目的 VFS 随 sqlite3.dll 一起注册，
// 这里保留模块名并导向 sqlite3.dll。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("sqlite3_xp3_vfs.dll")

static void loadSqlite3Plugin() {
    ncbAutoRegister::LoadModule(TJS_N("sqlite3.dll"));
}
NCB_PRE_REGIST_CALLBACK(loadSqlite3Plugin);
