// 移植自 OpenEroge/lllj-krkrz modules/layerstwcopy（layerStwCopy.dll 反推）。
// Layer.stitchWrappedCopy(dx, dy, dw, dh, src, sx, sy, sw, sh, arr)
// 源/目标矩形分别裁剪到图片范围；目标行 r 读取源行 (oy+r) mod sh，
// 列起点 (ox+arr[(oy+r) mod arr.count]) mod sw，并在水平方向回绕复制。
#include "ncbind/ncbind.hpp"
#include "TVPMsg.h"
#include "tjsNativeLayer.h"

#include <algorithm>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("layerStwCopy.dll")

namespace {

tjs_int modPositive(tjs_int value, tjs_int mod)
{
    if(mod <= 0)
        return 0;
    value %= mod;
    return value < 0 ? value + mod : value;
}

} // namespace

static tjs_error TJS_INTF_METHOD stitchWrappedCopy(tTJSVariant* result,
                                                   tjs_int numparams,
                                                   tTJSVariant** param,
                                                   iTJSDispatch2* layer)
{
    if(numparams < 10)
        return TJS_E_BADPARAMCOUNT;
    tTJSNI_Layer* dst = nullptr;
    tTJSNI_Layer* src = nullptr;
    if(layer)
    {
        if(TJS_FAILED(layer->NativeInstanceSupport(
               TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
               reinterpret_cast<iTJSNativeInstance**>(&dst))))
            dst = nullptr;
    }
    if(param[5] && param[5]->Type() == tvtObject)
    {
        iTJSDispatch2* srcObj = param[5]->AsObjectNoAddRef();
        if(srcObj &&
           TJS_FAILED(srcObj->NativeInstanceSupport(
               TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
               reinterpret_cast<iTJSNativeInstance**>(&src))))
            src = nullptr;
    }
    tTVPBaseTexture* dstImage = dst ? dst->GetMainImage() : nullptr;
    tTVPBaseTexture* srcImage = src ? src->GetMainImage() : nullptr;
    if(result)
        *result = (tjs_int)1;
    if(!dstImage || !srcImage || !dstImage->Is32BPP() || !srcImage->Is32BPP())
        return TJS_S_OK;

    auto clipped = [](tjs_int x, tjs_int y, tjs_int w, tjs_int h,
                      tTVPBaseTexture* image) {
        const tjs_int iw = static_cast<tjs_int>(image->GetWidth());
        const tjs_int ih = static_cast<tjs_int>(image->GetHeight());
        if(w < 0)
            w = iw;
        if(h < 0)
            h = ih;
        tTVPRect r(x, y, x + w, y + h);
        if(!TVPIntersectRect(&r, r, tTVPRect(0, 0, iw, ih)))
            r = tTVPRect(0, 0, 0, 0);
        return r;
    };
    const tjs_int dx = static_cast<tjs_int>(*param[1]);
    const tjs_int dy = static_cast<tjs_int>(*param[2]);
    const tTVPRect s = clipped(static_cast<tjs_int>(*param[6]),
                               static_cast<tjs_int>(*param[7]),
                               static_cast<tjs_int>(*param[8]),
                               static_cast<tjs_int>(*param[9]), srcImage);
    const tTVPRect d = clipped(dx, dy,
                               static_cast<tjs_int>(*param[3]),
                               static_cast<tjs_int>(*param[4]), dstImage);
    const tjs_int sw = s.get_width();
    const tjs_int sh = s.get_height();
    const tjs_int dw = d.get_width();
    if(sw <= 0 || sh <= 0 || dw <= 0 || d.get_height() <= 0)
        return TJS_S_OK;

    std::vector<tjs_int> shifts;
    if(numparams >= 11 && param[10]->Type() == tvtObject &&
       param[10]->AsObjectNoAddRef())
    {
        tTJSVariantClosure arr = param[10]->AsObjectClosureNoAddRef();
        tTJSVariant count;
        if(TJS_SUCCEEDED(arr.PropGet(0, TJS_N("count"), nullptr, &count,
                                     nullptr)))
        {
            shifts.resize(static_cast<size_t>(std::max<tjs_int>(0, count.AsInteger())));
            for(size_t i = 0; i < shifts.size(); ++i)
            {
                tTJSVariant value;
                arr.PropGetByNum(0, static_cast<tjs_int>(i), &value, nullptr);
                shifts[i] = value.Type() == tvtVoid ? 0
                                                    : static_cast<tjs_int>(value);
            }
        }
    }
    const tjs_int ox = dx - d.left;
    const tjs_int oy = dy - d.top;
    for(tjs_int row = 0; row < d.get_height(); ++row)
    {
        const tjs_int k = oy + row;
        const tjs_int shift = shifts.empty()
            ? 0
            : shifts[static_cast<size_t>(modPositive(
                  k, static_cast<tjs_int>(shifts.size())))];
        const auto* srcRow = static_cast<const tjs_uint32*>(
            srcImage->GetScanLine(s.top + modPositive(k, sh)));
        auto* dstRow = static_cast<tjs_uint32*>(
            dstImage->GetScanLineForWrite(d.top + row));
        if(!srcRow || !dstRow)
            return TJS_E_FAIL;
        srcRow += s.left;
        dstRow += d.left;
        for(tjs_int x = 0, sx = modPositive(ox + shift, sw); x < dw;)
        {
            const tjs_int n = std::min(dw - x, sw - sx);
            std::copy(srcRow + sx, srcRow + sx + n, dstRow + x);
            x += n;
            sx = 0;
        }
    }
    dst->SetImageModified(true);
    tTVPRect ur = d;
    ur.add_offsets(dst->GetImageLeft(), dst->GetImageTop());
    dst->Update(ur);
    return TJS_S_OK;
}

NCB_ATTACH_FUNCTION(stitchWrappedCopy, Layer, stitchWrappedCopy);
