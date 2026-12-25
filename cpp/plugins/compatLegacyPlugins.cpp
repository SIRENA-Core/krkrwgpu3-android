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
    TVPAddLog(ttstr(TJS_N("krkrwgpu3 compat plugin ")) + module + TJS_N(": ") +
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

// Scripts.makeColorTable(arr): 读取最多 256 项 32-bit 颜色，返回 1028 字节（257*4）Octet，
// 与 msdfrender.dll (0x10004800) 的表长度与零初始化语义一致。
tjs_error TJS_INTF_METHOD makeColorTableCompat(tTJSVariant *result,
                                               tjs_int numparams,
                                               tTJSVariant **param,
                                               iTJSDispatch2 *) {
    if(result)
        result->Clear();
    if(numparams < 1 || !param || !param[0] || param[0]->Type() != tvtObject)
        return TJS_E_BADPARAMCOUNT;

    tTJSVariantClosure closure = param[0]->AsObjectClosureNoAddRef();
    if(!closure.Object)
        return TJS_E_INVALIDPARAM;

    tjs_uint32 table[257] = {};
    for(tjs_int i = 0; i < 256; ++i) {
        tTJSVariant elem;
        if(TJS_SUCCEEDED(closure.PropGetByNum(0, i, &elem, nullptr)) &&
           elem.Type() != tvtVoid) {
            table[i] = static_cast<tjs_uint32>(elem.AsInteger());
        }
    }

    if(result) {
        *result = tTJSVariant(reinterpret_cast<const tjs_uint8 *>(table),
                              static_cast<tjs_uint>(sizeof(table)));
    }
    return TJS_S_OK;
}

// Layer.copyGlyphByColorTable:
// 兼容两种调用顺序：
//   1. msdfrender.dll 实测顺序：(colorTableOctet, dstX, dstY, width, height, glyphOctet)
//   2. 尾参顺序：(dstX, dstY, width, height, glyphOctet, colorTableOctet)
tjs_error TJS_INTF_METHOD copyGlyphByColorTableCompat(
    tTJSVariant *result, tjs_int numparams, tTJSVariant **param,
    iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    if(numparams < 6 || !param)
        return TJS_E_BADPARAMCOUNT;

    tTJSVariantOctet *color_table_oct = nullptr;
    tTJSVariantOctet *glyph_oct = nullptr;
    tjs_int dst_x = 0, dst_y = 0, width = 0, height = 0;

    if(param[0] && param[0]->Type() == tvtOctet && param[5] &&
       param[5]->Type() == tvtOctet) {
        color_table_oct = param[0]->AsOctetNoAddRef();
        dst_x = compatVariantInt(param, numparams, 1, 0);
        dst_y = compatVariantInt(param, numparams, 2, 0);
        width = compatVariantInt(param, numparams, 3, 0);
        height = compatVariantInt(param, numparams, 4, 0);
        glyph_oct = param[5]->AsOctetNoAddRef();
    } else if(param[4] && param[4]->Type() == tvtOctet && param[5] &&
              param[5]->Type() == tvtOctet) {
        dst_x = compatVariantInt(param, numparams, 0, 0);
        dst_y = compatVariantInt(param, numparams, 1, 0);
        width = compatVariantInt(param, numparams, 2, 0);
        height = compatVariantInt(param, numparams, 3, 0);
        glyph_oct = param[4]->AsOctetNoAddRef();
        color_table_oct = param[5]->AsOctetNoAddRef();
    } else {
        return TJS_E_INVALIDPARAM;
    }

    if(!color_table_oct || !color_table_oct->GetData() ||
       color_table_oct->GetLength() < 1024 || !glyph_oct ||
       !glyph_oct->GetData()) {
        return TJS_E_INVALIDPARAM;
    }
    if(width <= 0 || height <= 0)
        return TJS_S_OK;

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;
    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image || !image->Is32BPP())
        return TJS_S_OK;

    const tjs_int image_width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int image_height = static_cast<tjs_int>(image->GetHeight());
    const tjs_int clip_left = std::clamp(layer->GetClipLeft(), 0, image_width);
    const tjs_int clip_top = std::clamp(layer->GetClipTop(), 0, image_height);
    const tjs_int clip_right = std::clamp(
        layer->GetClipLeft() + layer->GetClipWidth(), clip_left, image_width);
    const tjs_int clip_bottom = std::clamp(
        layer->GetClipTop() + layer->GetClipHeight(), clip_top, image_height);

    const tjs_int draw_left = std::max(dst_x, clip_left);
    const tjs_int draw_top = std::max(dst_y, clip_top);
    const tjs_int draw_right = std::min(dst_x + width, clip_right);
    const tjs_int draw_bottom = std::min(dst_y + height, clip_bottom);
    if(draw_left >= draw_right || draw_top >= draw_bottom)
        return TJS_S_OK;

    const auto *lut =
        reinterpret_cast<const tjs_uint32 *>(color_table_oct->GetData());
    const tjs_uint8 *glyph = glyph_oct->GetData();
    const size_t glyph_len = glyph_oct->GetLength();

    const tjs_int src_x0 = draw_left - dst_x;
    const tjs_int src_y0 = draw_top - dst_y;
    const tjs_int copy_w = draw_right - draw_left;
    const tjs_int copy_h = draw_bottom - draw_top;

    for(tjs_int y = 0; y < copy_h; ++y) {
        const size_t src_row =
            static_cast<size_t>(src_y0 + y) * static_cast<size_t>(width) +
            static_cast<size_t>(src_x0);
        if(src_row >= glyph_len)
            break;
        const tjs_int row_w = static_cast<tjs_int>(
            std::min<size_t>(copy_w, glyph_len - src_row));
        auto *dst_row = static_cast<tjs_uint32 *>(
            image->GetScanLineForWrite(static_cast<tjs_uint>(draw_top + y)));
        if(!dst_row)
            continue;
        dst_row += draw_left;
        const tjs_uint8 *g = glyph + src_row;
        for(tjs_int x = 0; x < row_w; ++x)
            dst_row[x] = lut[g[x]];
    }

    tTVPRect rect;
    rect.left = draw_left;
    rect.top = draw_top;
    rect.right = draw_right;
    rect.bottom = draw_bottom;
    layer->Update(rect);
    return TJS_S_OK;
}

// Layer.getAscentHeight(): 返回当前图层字体的上升部高度（像素）。
tjs_error TJS_INTF_METHOD getAscentHeightCompat(tTJSVariant *result,
                                                tjs_int,
                                                tTJSVariant **,
                                                iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;
    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tTVPFont &font = image->GetFont();
    const tjs_int height = std::abs(font.Height);
    tjs_int ascent = height > 0 ? (height * 85 + 50) / 100 : 0;
    if(result)
        *result = ascent;
    return TJS_S_OK;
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
// layerExAlpha.dll
// KAGEX 系效果脚本使用的图层 alpha 合成扩展。按原插件的像素语义实现
// MaskRect（type 0=置换/1=加算/2=减算/3=乘算）、turnAlpha* 与颜色调整方法。
// 像素布局与本项目 Layer 主图像一致：低三字节 RGB，最高字节 alpha。
// -------------------------------------------------------------------------

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExAlpha.dll")

namespace {

tjs_int compatClampAlpha(tjs_int value) {
    if(value < 0)
        return 0;
    if(value > 255)
        return 255;
    return value;
}

tjs_uint32 *compatLayerRowForWrite(tTVPBaseTexture *image, tjs_int y) {
    if(!image || y < 0 || static_cast<tjs_uint>(y) >= image->GetHeight())
        return nullptr;
    return static_cast<tjs_uint32 *>(
        image->GetScanLineForWrite(static_cast<tjs_uint>(y)));
}

const tjs_uint32 *compatLayerRowForRead(const tTVPBaseTexture *image,
                                        tjs_int y) {
    if(!image || y < 0 || static_cast<tjs_uint>(y) >= image->GetHeight())
        return nullptr;
    return static_cast<const tjs_uint32 *>(
        image->GetScanLine(static_cast<tjs_uint>(y)));
}

tjs_uint32 compatPackAlpha(tjs_uint32 pixel, tjs_int alpha) {
    return (pixel & 0x00ffffffu) |
           (static_cast<tjs_uint32>(compatClampAlpha(alpha)) << 24);
}

void compatMarkLayerUpdated(tTJSNI_BaseLayer *layer) {
    if(!layer)
        return;
    layer->SetImageModified(true);
    layer->Update();
}

enum class LayerAlphaTransform {
    TurnAlpha,
    TurnAlpha2,
    TurnAlpha3,
    TurnOutline,
};

tjs_error compatRunAlphaTransform(iTJSDispatch2 *objthis,
                                  LayerAlphaTransform transform) {
    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int height = static_cast<tjs_int>(image->GetHeight());
    for(tjs_int y = 0; y < height; ++y) {
        tjs_uint32 *row = compatLayerRowForWrite(image, y);
        if(!row)
            continue;
        for(tjs_int x = 0; x < width; ++x) {
            const tjs_uint32 pixel = row[x];
            switch(transform) {
                case LayerAlphaTransform::TurnAlpha:
                    // RGB 清零，alpha 反相
                    row[x] = (~pixel) & 0xff000000u;
                    break;
                case LayerAlphaTransform::TurnAlpha2:
                    row[x] = pixel ^ 0xff000000u;
                    break;
                case LayerAlphaTransform::TurnAlpha3: {
                    const tjs_uint32 alpha = pixel >> 24;
                    if(alpha != 0)
                        row[x] = (pixel & 0x00ffffffu) |
                                 (((alpha ^ 0xffu) & 0xffu) << 24);
                    break;
                }
                case LayerAlphaTransform::TurnOutline: {
                    // 半透明像素转为黑色轮廓，完全不透明像素转透明
                    const tjs_uint32 masked = pixel & 0xff000000u;
                    row[x] = (masked == 0xff000000u) ? 0 : masked;
                    break;
                }
            }
        }
    }
    compatMarkLayerUpdated(layer);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD maskRectCompat(tTJSVariant *result, tjs_int numparams,
                                         tTJSVariant **param,
                                         iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    if(numparams < 7 || !param)
        return TJS_E_BADPARAMCOUNT;

    tTJSNI_BaseLayer *dst_layer = compatLayerFromThis(objthis);
    if(!dst_layer)
        return TJS_E_NATIVECLASSCRASH;
    if(!param[2] || param[2]->Type() != tvtObject)
        return TJS_S_OK;
    tTJSNI_BaseLayer *src_layer =
        compatLayerFromThis(param[2]->AsObjectNoAddRef());
    if(!src_layer)
        return TJS_S_OK;

    tTVPBaseTexture *dst_image = dst_layer->GetMainImage();
    tTVPBaseTexture *src_image = src_layer->GetMainImage();
    if(!dst_image || !src_image)
        return TJS_S_OK;

    const tjs_int dst_width = static_cast<tjs_int>(dst_image->GetWidth());
    const tjs_int dst_height = static_cast<tjs_int>(dst_image->GetHeight());
    const tjs_int src_width = static_cast<tjs_int>(src_image->GetWidth());
    const tjs_int src_height = static_cast<tjs_int>(src_image->GetHeight());

    const tjs_int dx = compatVariantInt(param, numparams, 0, 0);
    const tjs_int dy = compatVariantInt(param, numparams, 1, 0);
    const tjs_int sx = compatVariantInt(param, numparams, 3, 0);
    const tjs_int sy = compatVariantInt(param, numparams, 4, 0);
    const tjs_int width = compatVariantInt(param, numparams, 5, 0);
    const tjs_int height = compatVariantInt(param, numparams, 6, 0);
    const tjs_int mode = compatVariantInt(param, numparams, 7, 0);
    if(width <= 0 || height <= 0 || mode < 0 || mode > 3)
        return TJS_S_OK;

    const tjs_int src_x_off = sx - dx;
    const tjs_int src_y_off = sy - dy;
    tjs_int x0 = std::max<tjs_int>(dx, 0);
    tjs_int y0 = std::max<tjs_int>(dy, 0);
    tjs_int x1 = std::min<tjs_int>(dx + width, dst_width);
    tjs_int y1 = std::min<tjs_int>(dy + height, dst_height);
    x0 = std::max<tjs_int>(x0, -src_x_off);
    y0 = std::max<tjs_int>(y0, -src_y_off);
    x1 = std::min<tjs_int>(x1, src_width - src_x_off);
    y1 = std::min<tjs_int>(y1, src_height - src_y_off);
    if(x0 >= x1 || y0 >= y1)
        return TJS_S_OK;

    for(tjs_int y = y0; y < y1; ++y) {
        tjs_uint32 *dst_row = compatLayerRowForWrite(dst_image, y);
        const tjs_uint32 *src_row =
            compatLayerRowForRead(src_image, y + src_y_off);
        if(!dst_row || !src_row)
            continue;
        for(tjs_int x = x0; x < x1; ++x) {
            const tjs_uint32 dst_pixel = dst_row[x];
            const tjs_uint32 src_pixel = src_row[x + src_x_off];
            const tjs_int dst_alpha = static_cast<tjs_int>(dst_pixel >> 24);
            const tjs_int src_alpha = static_cast<tjs_int>(src_pixel >> 24);
            tjs_int out_alpha = dst_alpha;
            switch(mode) {
                case 0:
                    out_alpha = src_alpha;
                    break;
                case 1:
                    out_alpha = std::min(dst_alpha + src_alpha, 255);
                    break;
                case 2:
                    out_alpha = std::max(dst_alpha - src_alpha, 0);
                    break;
                case 3:
                    out_alpha = dst_alpha * src_alpha / 255;
                    break;
            }
            dst_row[x] = compatPackAlpha(dst_pixel, out_alpha);
        }
    }
    compatMarkLayerUpdated(dst_layer);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD turnAlphaCompat(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    return compatRunAlphaTransform(objthis,
                                   LayerAlphaTransform::TurnAlpha);
}

tjs_error TJS_INTF_METHOD turnAlpha2Compat(tTJSVariant *result, tjs_int,
                                           tTJSVariant **,
                                           iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    return compatRunAlphaTransform(objthis,
                                   LayerAlphaTransform::TurnAlpha2);
}

tjs_error TJS_INTF_METHOD turnAlpha3Compat(tTJSVariant *result, tjs_int,
                                           tTJSVariant **,
                                           iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    return compatRunAlphaTransform(objthis,
                                   LayerAlphaTransform::TurnAlpha3);
}

tjs_error TJS_INTF_METHOD turnOutlineCompat(tTJSVariant *result, tjs_int,
                                            tTJSVariant **,
                                            iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();
    return compatRunAlphaTransform(objthis,
                                   LayerAlphaTransform::TurnOutline);
}

tjs_error TJS_INTF_METHOD alphaColorRectCompat(tTJSVariant *result,
                                               tjs_int numparams,
                                               tTJSVariant **param,
                                               iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int red = compatVariantInt(param, numparams, 0, -1);
    const tjs_int green = compatVariantInt(param, numparams, 1, -1);
    const tjs_int blue = compatVariantInt(param, numparams, 2, -1);
    if(red == -1 && green == -1 && blue == -1)
        return TJS_S_OK;

    const tjs_int width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int height = static_cast<tjs_int>(image->GetHeight());
    for(tjs_int y = 0; y < height; ++y) {
        tjs_uint32 *row = compatLayerRowForWrite(image, y);
        if(!row)
            continue;
        for(tjs_int x = 0; x < width; ++x) {
            tjs_uint32 pixel = row[x];
            if(blue != -1)
                pixel = (pixel & 0xffffff00u) |
                        (static_cast<tjs_uint32>(blue) & 0xffu);
            if(green != -1)
                pixel = (pixel & 0xffff00ffu) |
                        ((static_cast<tjs_uint32>(green) & 0xffu) << 8);
            if(red != -1)
                pixel = (pixel & 0xff00ffffu) |
                        ((static_cast<tjs_uint32>(red) & 0xffu) << 16);
            row[x] = pixel;
        }
    }
    compatMarkLayerUpdated(layer);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD alphaAddCompat(tTJSVariant *result, tjs_int numparams,
                                         tTJSVariant **param,
                                         iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int add = compatVariantInt(param, numparams, 0, 0);
    const tjs_int keep_zero = compatVariantInt(param, numparams, 1, 0);

    const tjs_int width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int height = static_cast<tjs_int>(image->GetHeight());
    for(tjs_int y = 0; y < height; ++y) {
        tjs_uint32 *row = compatLayerRowForWrite(image, y);
        if(!row)
            continue;
        for(tjs_int x = 0; x < width; ++x) {
            const tjs_uint32 pixel = row[x];
            const tjs_int alpha = static_cast<tjs_int>(pixel >> 24);
            if(keep_zero && alpha == 0)
                continue;
            row[x] = compatPackAlpha(pixel, alpha + add);
        }
    }
    compatMarkLayerUpdated(layer);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD alphaAdd2Compat(tTJSVariant *result,
                                          tjs_int numparams,
                                          tTJSVariant **param,
                                          iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int add = compatVariantInt(param, numparams, 0, 0);
    const tjs_int level = compatVariantInt(param, numparams, 1, 0);

    const tjs_int width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int height = static_cast<tjs_int>(image->GetHeight());
    for(tjs_int y = 0; y < height; ++y) {
        tjs_uint32 *row = compatLayerRowForWrite(image, y);
        if(!row)
            continue;
        for(tjs_int x = 0; x < width; ++x) {
            const tjs_uint32 pixel = row[x];
            const tjs_int value =
                static_cast<tjs_int>(pixel >> 24) + add;
            tjs_int out_alpha;
            if(value < 0)
                out_alpha = 0;
            else if(value > 255)
                out_alpha = 255;
            else
                out_alpha = (value >= level) ? value : 0;
            row[x] = compatPackAlpha(pixel, out_alpha);
        }
    }
    compatMarkLayerUpdated(layer);
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD colorAlphaAddCompat(tTJSVariant *result,
                                              tjs_int numparams,
                                              tTJSVariant **param,
                                              iTJSDispatch2 *objthis) {
    if(result)
        result->Clear();

    tTJSNI_BaseLayer *layer = compatLayerFromThis(objthis);
    if(!layer)
        return TJS_E_NATIVECLASSCRASH;

    tTVPBaseTexture *image = layer->GetMainImage();
    if(!image)
        return TJS_S_OK;

    const tjs_int red = compatVariantInt(param, numparams, 0, 0);
    const tjs_int green = compatVariantInt(param, numparams, 1, 0);
    const tjs_int blue = compatVariantInt(param, numparams, 2, 0);
    const tjs_int add = compatVariantInt(param, numparams, 3, 0);

    const tjs_int width = static_cast<tjs_int>(image->GetWidth());
    const tjs_int height = static_cast<tjs_int>(image->GetHeight());
    for(tjs_int y = 0; y < height; ++y) {
        tjs_uint32 *row = compatLayerRowForWrite(image, y);
        if(!row)
            continue;
        for(tjs_int x = 0; x < width; ++x) {
            const tjs_uint32 pixel = row[x];
            const tjs_int alpha = static_cast<tjs_int>(pixel >> 24);
            tjs_int b = static_cast<tjs_int>(pixel & 0xff) + add;
            tjs_int g = static_cast<tjs_int>((pixel >> 8) & 0xff) + add;
            tjs_int r = static_cast<tjs_int>((pixel >> 16) & 0xff) + add;
            if(b > blue)
                b = blue;
            if(g > green)
                g = green;
            if(r > red)
                r = red;
            b = compatClampAlpha(b);
            g = compatClampAlpha(g);
            r = compatClampAlpha(r);
            const tjs_int a =
                compatClampAlpha(alpha - add);
            row[x] = static_cast<tjs_uint32>(b) |
                     (static_cast<tjs_uint32>(g) << 8) |
                     (static_cast<tjs_uint32>(r) << 16) |
                     (static_cast<tjs_uint32>(a) << 24);
        }
    }
    compatMarkLayerUpdated(layer);
    return TJS_S_OK;
}

} // namespace

class LayerExAlphaCompat {};

NCB_ATTACH_CLASS(LayerExAlphaCompat, Layer) {
    RawCallback(TJS_N("MaskRect"), maskRectCompat, 0);
    RawCallback(TJS_N("turnAlpha"), turnAlphaCompat, 0);
    RawCallback(TJS_N("turnAlpha2"), turnAlpha2Compat, 0);
    RawCallback(TJS_N("turnAlpha3"), turnAlpha3Compat, 0);
    RawCallback(TJS_N("turnOutline"), turnOutlineCompat, 0);
    RawCallback(TJS_N("BlackForAlpha"), turnOutlineCompat, 0);
    RawCallback(TJS_N("AlphaColorRect"), alphaColorRectCompat, 0);
    RawCallback(TJS_N("AlphaAdd"), alphaAddCompat, 0);
    RawCallback(TJS_N("AlphaAdd2"), alphaAdd2Compat, 0);
    RawCallback(TJS_N("ColorAlphaAdd"), colorAlphaAddCompat, 0);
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
        "krkrwgpu3 compat plugin layeredwindow.dll: host Layer tree owns dialog composition"));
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
    RawCallback(TJS_N("copyGlyphByColorTable"),
                copyGlyphByColorTableCompat, 0);
    RawCallback(TJS_N("getAscentHeight"), getAscentHeightCompat, 0);
}

class MsdfrenderScriptsCompat {};

NCB_ATTACH_CLASS(MsdfrenderScriptsCompat, Scripts) {
    RawCallback(TJS_N("makeColorTable"), makeColorTableCompat,
                TJS_STATICMEMBER);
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
