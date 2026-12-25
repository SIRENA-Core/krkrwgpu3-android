#include "tjsCommHead.h"
#include "ncbind/ncbind.hpp"
#include "DrawDeviceD3D.h"
#include "../motionplayer/D3DEmoteModule.h"
#include "../motionplayer/EmotePlayer.h"

#define NCB_MODULE_NAME TJS_N("drawdeviceD3D.dll")

using namespace drawdevice;

// ncbind's registration macros concatenate the class token into identifiers,
// so qualified namespace types need a local alias token.
using D3DEmoteModuleClass = motion::D3DEmoteModule;
using D3DEmotePlayerClass = motion::D3DEmotePlayer;

//---------------------------------------------------------------------------
// DrawDeviceD3D 脚本类
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS(DrawDeviceD3D)
{
    NCB_CONSTRUCTOR((tjs_int, tjs_int));
    NCB_PROPERTY_RO(interface, getInterface);
    NCB_PROPERTY(width, getWidth, setWidth);
    NCB_PROPERTY(height, getHeight, setHeight);
    NCB_METHOD(setSize);
    NCB_PROPERTY(clearColor, getClearColor, setClearColor);
    NCB_PROPERTY(layerManagerIndex, getLayerManagerIndex, setLayerManagerIndex);
    NCB_PROPERTY(stretchType, getStretchType, setStretchType);
    NCB_PROPERTY(bicubicParam, getBicubicParam, setBicubicParam);
    NCB_PROPERTY(transState, getTransState, setTransState);
    NCB_PROPERTY(maskMode, getMaskMode, setMaskMode);
    NCB_PROPERTY_RO(primaryLayers, getPrimaryLayers);
    NCB_PROPERTY_RO(children, getChildren); // 脚本侧层命中判定依赖该属性枚举 D3D 层
    NCB_PROPERTY(offsetX, getOffsetX, setOffsetX);
    NCB_PROPERTY(offsetY, getOffsetY, setOffsetY);
    NCB_PROPERTY(forceRenderTexture, getForceRenderTexture, setForceRenderTexture);
    NCB_PROPERTY(primaryWidth, getPrimaryWidth, setPrimaryWidth);
    NCB_PROPERTY(primaryHeight, getPrimaryHeight, setPrimaryHeight);
    NCB_PROPERTY(screenLeft, getScreenLeft, setScreenLeft);
    NCB_PROPERTY(screenTop, getScreenTop, setScreenTop);
    NCB_PROPERTY(screenWidth, getScreenWidth, setScreenWidth);
    NCB_PROPERTY(screenHeight, getScreenHeight, setScreenHeight);
    NCB_PROPERTY_RO(destLeft, getDestLeft);
    NCB_PROPERTY_RO(destTop, getDestTop);
    NCB_PROPERTY_RO(destWidth, getDestWidth);
    NCB_PROPERTY_RO(destHeight, getDestHeight);
    NCB_METHOD(add);
    NCB_METHOD(remove);
    NCB_METHOD(checkEnable);
    NCB_METHOD(getModule);
    NCB_METHOD(getPrimaryLayerBitmap);
    NCB_METHOD(update);
    NCB_METHOD(capture);
    NCB_METHOD(startTransition);
    NCB_METHOD(stopTransition);
    NCB_METHOD(setScreenRect);
    NCB_METHOD(setPrimarySize);
    NCB_METHOD(setOffset);
    NCB_METHOD(recreate);
    NCB_METHOD(finalize);
}

//---------------------------------------------------------------------------
// D3D 脚本类（KAGEnvPlayer.tjs：new D3D(exWidth, exHeight)）
// 与 DrawDeviceD3D 同接口；原生实例为 DrawDeviceD3D 子类，
// D3DLayer/D3DImage 构造经 GetDrawDeviceInstance 接受该对象。
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS(D3D)
{
    NCB_CONSTRUCTOR((tjs_int, tjs_int));
    NCB_PROPERTY_RO(interface, getInterface);
    NCB_PROPERTY(width, getWidth, setWidth);
    NCB_PROPERTY(height, getHeight, setHeight);
    NCB_METHOD(setSize);
    NCB_PROPERTY(clearColor, getClearColor, setClearColor);
    NCB_PROPERTY(layerManagerIndex, getLayerManagerIndex, setLayerManagerIndex);
    NCB_PROPERTY(stretchType, getStretchType, setStretchType);
    NCB_PROPERTY(bicubicParam, getBicubicParam, setBicubicParam);
    NCB_PROPERTY(transState, getTransState, setTransState);
    NCB_PROPERTY(maskMode, getMaskMode, setMaskMode);
    NCB_PROPERTY_RO(primaryLayers, getPrimaryLayers);
    NCB_PROPERTY_RO(children, getChildren); // 脚本侧层命中判定依赖该属性枚举 D3D 层
    NCB_PROPERTY(offsetX, getOffsetX, setOffsetX);
    NCB_PROPERTY(offsetY, getOffsetY, setOffsetY);
    NCB_PROPERTY(forceRenderTexture, getForceRenderTexture, setForceRenderTexture);
    NCB_PROPERTY(primaryWidth, getPrimaryWidth, setPrimaryWidth);
    NCB_PROPERTY(primaryHeight, getPrimaryHeight, setPrimaryHeight);
    NCB_PROPERTY(screenLeft, getScreenLeft, setScreenLeft);
    NCB_PROPERTY(screenTop, getScreenTop, setScreenTop);
    NCB_PROPERTY(screenWidth, getScreenWidth, setScreenWidth);
    NCB_PROPERTY(screenHeight, getScreenHeight, setScreenHeight);
    NCB_PROPERTY_RO(destLeft, getDestLeft);
    NCB_PROPERTY_RO(destTop, getDestTop);
    NCB_PROPERTY_RO(destWidth, getDestWidth);
    NCB_PROPERTY_RO(destHeight, getDestHeight);
    NCB_METHOD(add);
    NCB_METHOD(remove);
    NCB_METHOD(checkEnable);
    NCB_METHOD(getModule);
    NCB_METHOD(getPrimaryLayerBitmap);
    NCB_METHOD(update);
    NCB_METHOD(capture);
    NCB_METHOD(startTransition);
    NCB_METHOD(stopTransition);
    NCB_METHOD(setScreenRect);
    NCB_METHOD(setPrimarySize);
    NCB_METHOD(setOffset);
    NCB_METHOD(recreate);
    NCB_METHOD(finalize);
}

//---------------------------------------------------------------------------
// 设备实例解析：脚本传入的设备对象可以是 DrawDeviceD3D 或 D3D
//（两者原生实例均为 DrawDeviceD3D 或其子类）
//---------------------------------------------------------------------------
namespace drawdevice
{
DrawDeviceD3D* GetDrawDeviceInstance(iTJSDispatch2* obj)
{
    if (DrawDeviceD3D* dev = ncbInstanceAdaptor<DrawDeviceD3D>::GetNativeInstance(obj))
        return dev;
    if (D3D* d3d = ncbInstanceAdaptor<D3D>::GetNativeInstance(obj))
        return d3d;
    if (DrawDeviceD2D* d2d = ncbInstanceAdaptor<DrawDeviceD2D>::GetNativeInstance(obj))
        return static_cast<DrawDeviceD3D*>(d2d);
    if (DualDrawDevice_2* dual2 = ncbInstanceAdaptor<DualDrawDevice_2>::GetNativeInstance(obj))
        return static_cast<DrawDeviceD3D*>(dual2);
    if (DualDrawDevice_Z* dualZ = ncbInstanceAdaptor<DualDrawDevice_Z>::GetNativeInstance(obj))
        return static_cast<DrawDeviceD3D*>(dualZ);
    return nullptr;
}
} // namespace drawdevice

//---------------------------------------------------------------------------
// D3DLayer 脚本类
//---------------------------------------------------------------------------
// D3DLayer 工厂：捕获脚本对象（objthis）以便每帧驱动脚本 onUpdate
//（D3DAffineLayer.onUpdate → setMatrix / picture 属性，见 out/data/system/D3D.tjs）
static tjs_error D3DLayerFactory(D3DLayer** result, tjs_int numparams, tTJSVariant** param,
                                 iTJSDispatch2* objthis)
{
    if (numparams < 1 || !param[0] || param[0]->Type() != tvtObject)
        return TJS_E_BADPARAMCOUNT;
    D3DLayer* layer = new D3DLayer(param[0]->AsObjectNoAddRef(), objthis);
    *result = layer;
    return TJS_S_OK;
}
NCB_REGISTER_CLASS(D3DLayer)
{
    RawCallback(D3DLayerFactory);
    NCB_PROPERTY(visible, IsVisible, setVisible);
    NCB_METHOD(setMatrix);
    NCB_METHOD(setMatrixGL);
    NCB_METHOD(setClip);
    NCB_METHOD(finalize);
    NCB_PROPERTY(drawPlane, getDrawPlane, setDrawPlane);
    NCB_PROPERTY(frontIndex, getFrontIndex, setFrontIndex);
    NCB_PROPERTY(backIndex, getBackIndex, setBackIndex);
    Variant("DrawPlaneBoth", (int)D3DLayer::DrawPlaneBoth);
    Variant("DrawPlaneFront", (int)D3DLayer::DrawPlaneFront);
    Variant("DrawPlaneBack", (int)D3DLayer::DrawPlaneBack);
}

//---------------------------------------------------------------------------
// D3DImage 脚本类
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS(D3DImage)
{
    NCB_CONSTRUCTOR((iTJSDispatch2*));
    NCB_METHOD(load);
    NCB_METHOD(finalize);
    NCB_PROPERTY_RO(width, getWidth);
    NCB_PROPERTY_RO(height, getHeight);
}

//---------------------------------------------------------------------------
// D3DPicture 脚本类
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS(D3DPicture)
{
    NCB_CONSTRUCTOR((iTJSDispatch2*, iTJSDispatch2*));
    NCB_METHOD_RAW_CALLBACK(assignImageRange,
                            &drawdevice::D3DPicture::assignImageRangeRawCallback, 0);
    NCB_METHOD(clearImageRange);
    NCB_METHOD(setCoord);
    NCB_METHOD(setScale);
    NCB_METHOD(getScale);
    NCB_METHOD(finalize);
    NCB_PROPERTY(blendMode, getBlendMode, setBlendMode);
    NCB_PROPERTY(opacity, getOpacity, setOpacity);
    NCB_PROPERTY(stretchType, getStretchType, setStretchType);
    NCB_PROPERTY(bicubicParam, getBicubicParam, setBicubicParam);
}

//---------------------------------------------------------------------------
// D3DEmoteModule 脚本类（motionplayer 模块 / 设备 ParentModules 映射）
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS_DIFFER(D3DEmoteModule, D3DEmoteModuleClass)
{
    NCB_CONSTRUCTOR(());
    NCB_PROPERTY(maskMode, getMaskMode, setMaskMode);
    NCB_PROPERTY(maskRegionClipping, getMaskRegionClipping,
                 setMaskRegionClipping);
    NCB_PROPERTY(mipMapEnabled, getMipMapEnabled, setMipMapEnabled);
    NCB_PROPERTY(alphaOp, getAlphaOp, setAlphaOp);
    NCB_PROPERTY(protectTranslucentTextureColor,
                 getProtectTranslucentTextureColor,
                 setProtectTranslucentTextureColor);
    NCB_PROPERTY(pixelateDivision, getPixelateDivision, setPixelateDivision);
    NCB_METHOD(setMaxTextureSize);
}

//---------------------------------------------------------------------------
// D3DEmotePlayer 脚本类（krkr2-web 54 成员参考面 + 当前 hitTest 扩展）
//---------------------------------------------------------------------------
NCB_REGISTER_CLASS_DIFFER(D3DEmotePlayer, D3DEmotePlayerClass)
{
    Factory(&motion::D3DEmotePlayer::factory);

    Variant(TJS_N("MaskModeStencil"),
            static_cast<tjs_int>(motion::MaskModeStencil));
    Variant(TJS_N("MaskModeAlpha"),
            static_cast<tjs_int>(motion::MaskModeAlpha));
    Variant(TJS_N("TimelinePlayFlagParallel"),
            static_cast<tjs_int>(motion::TimelinePlayFlagParallel));
    Variant(TJS_N("TimelinePlayFlagDifference"),
            static_cast<tjs_int>(motion::TimelinePlayFlagDifference));

    NCB_PROPERTY_RO(module, getModule);                                  // 1
    NCB_METHOD(clear);                                                   // 2
    NCB_METHOD_RAW_CALLBACK(load, &motion::D3DEmotePlayer::loadCompat, 0); // 3
    NCB_METHOD(clone);                                                   // 4
    NCB_METHOD(show);                                                    // 5
    NCB_METHOD(hide);                                                    // 6
    NCB_PROPERTY(visible, getVisible, setVisible);                       // 7
    NCB_PROPERTY(smoothing, getSmoothing, setSmoothing);                 // 8
    NCB_PROPERTY(meshDivisionRatio, getMeshDivisionRatio,
                 setMeshDivisionRatio);                                 // 9
    NCB_PROPERTY(queing, getQueuing, setQueuing);                        // 10
    NCB_PROPERTY(hairScale, getHairScale, setHairScale);                 // 11
    NCB_PROPERTY(partsScale, getPartsScale, setPartsScale);              // 12
    NCB_PROPERTY(bustScale, getBustScale, setBustScale);                 // 13
    NCB_METHOD(assignState);                                             // 14
    NCB_METHOD(setCoord);                                                // 15
    NCB_METHOD(setScale);                                                // 16
    NCB_METHOD(getScale);                                                // 17
    NCB_METHOD(setRot);                                                  // 18
    NCB_METHOD(getRot);                                                  // 19
    NCB_METHOD(setColor);                                                // 20
    NCB_METHOD(getColor);                                                // 21
    NCB_METHOD(countVariables);                                          // 22
    NCB_METHOD(getVariableLabelAt);                                      // 23
    NCB_METHOD(countVariableFrameAt);                                    // 24
    NCB_METHOD(getVariableFrameLabelAt);                                 // 25
    NCB_METHOD(getVariableFrameValueAt);                                 // 26
    NCB_METHOD(setVariable);                                             // 27
    NCB_METHOD(getVariable);                                             // 28
    NCB_METHOD(startWind);                                               // 29
    NCB_METHOD(stopWind);                                                // 30
    NCB_METHOD(countMainTimelines);                                      // 31
    NCB_METHOD(getMainTimelineLabelAt);                                  // 32
    NCB_METHOD(countDiffTimelines);                                      // 33
    NCB_METHOD(getDiffTimelineLabelAt);                                  // 34
    NCB_METHOD(countPlayingTimelines);                                   // 35
    NCB_METHOD(getPlayingTimelineLabelAt);                               // 36
    NCB_METHOD(getPlayingTimelineFlagsAt);                               // 37
    NCB_METHOD(isLoopTimeline);                                          // 38
    NCB_METHOD(getTimelineTotalFrameCount);                              // 39
    NCB_METHOD(playTimeline);                                            // 40
    NCB_METHOD(isTimelinePlaying);                                       // 41
    NCB_METHOD(stopTimeline);                                            // 42
    NCB_METHOD_DETAIL(setTimelineBlendRatio, Class, void, Class::setTimeline,
                      (ttstr, float, float, float, bool));                // 43
    NCB_METHOD(getTimelineBlendRatio);                                   // 44
    NCB_METHOD(fadeInTimeline);                                          // 45
    NCB_METHOD(fadeOutTimeline);                                         // 46
    NCB_PROPERTY_RO(animating, getAnimating);                            // 47
    NCB_METHOD(skip);                                                    // 48
    NCB_METHOD_DETAIL(pass, Class, void, Class::passTimelines_guess, ()); // 49
    NCB_METHOD(progress);                                                // 50
    NCB_PROPERTY_RO(modified, getModified);                              // 51
    NCB_METHOD(setOuterForce);                                           // 52
    NCB_METHOD(getOuterForce);                                           // 53
    NCB_METHOD(contains);                                                // 54

    // Current-project extension: hitTest([label,] x, y) target pixel hit test.
    NCB_METHOD_RAW_CALLBACK(hitTest,
                            &motion::D3DEmotePlayer::hitTestRawCallback_guess, 0);
}

//---------------------------------------------------------------------------
// Layer 附加属性：drawPlane / frontIndex / backIndex
//（脚本在 D3D 分支直接给普通 Layer 赋值，见 MainWindow.tjs / BaseLayer.tjs）
//---------------------------------------------------------------------------
NCB_GET_INSTANCE_HOOK(LayerD3DAttach)
{
    NCB_INSTANCE_GETTER(objthis)
    {
        LayerD3DAttach* obj = GetNativeInstance(objthis);
        if (!obj)
        {
            obj = new LayerD3DAttach();
            SetNativeInstance(objthis, obj);
        }
        return obj;
    }
};
NCB_ATTACH_CLASS_WITH_HOOK(LayerD3DAttach, Layer)
{
    NCB_PROPERTY(drawPlane, getDrawPlane, setDrawPlane);
    NCB_PROPERTY(frontIndex, getFrontIndex, setFrontIndex);
    NCB_PROPERTY(backIndex, getBackIndex, setBackIndex);
}

//---------------------------------------------------------------------------
// 插件加载
//---------------------------------------------------------------------------
// 说明：D3D.tjs / D3DAffineSource*.tjs / D3DEmote.tjs 等脚本类由游戏方负责
// 加载（游戏自己的归档内通常自带，或经 KAG 的 KAGLoadScript/Scripts.execStorage
// 回落到系统脚本目录）。这些脚本依赖游戏运行时环境（convertMode、extSourceMap
// 等由游戏的 Initialize.tjs / AffineSourceLayer.tjs 定义），在插件链接时刻
// （patch.tjs 阶段）执行必然失败，因此这里只注册原生类，不自动执行脚本。

static void DrawDeviceD3D_PreRegist()
{
    try
    {
        // 加载 emoteplayer 插件（D3DEmotePlayer / D3DEmoteModule 依赖 motionplayer）
        ncbAutoRegister::LoadModule(TJS_N("emoteplayer.dll"));
    }
    catch (...)
    {
    }
}

void DrawDeviceD3D_done()
{
}

NCB_PRE_REGIST_CALLBACK(DrawDeviceD3D_PreRegist);
NCB_POST_UNREGIST_CALLBACK(DrawDeviceD3D_done);

//---------------------------------------------------------------------------
// DrawDeviceD3DZ.dll 别名：仅预注册加载主模块（参照 krkr2-web 尾部）
//---------------------------------------------------------------------------
#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("DrawDeviceD3DZ.dll")
static void DrawDeviceD3DZ_PreRegist()
{
    try
    {
        (void)ncbAutoRegister::LoadModule(TJS_N("drawdeviceD3D.dll"));
    }
    catch (...)
    {
    }
}
NCB_PRE_REGIST_CALLBACK(DrawDeviceD3DZ_PreRegist);


//---------------------------------------------------------------------------
// DrawDeviceD2D.dll 兼容别名：Yuzusoft 旧作通过 used2d.tjs 调用
//   Plugins.link("DrawDeviceD2D.dll") -> new DrawDeviceD2D()
// Windows 插件的构造函数不带参数，其余接口与 DrawDeviceD3D/D3D 一致。
// 这里复用现有 DrawDeviceD3D 实现（wgpu/软件渲染），不引入 Direct2D 依赖。
//---------------------------------------------------------------------------
#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("drawdeviceD2D.dll")
NCB_REGISTER_CLASS(DrawDeviceD2D)
{
    Factory(&drawdevice::DrawDeviceD2D::factory);
    NCB_PROPERTY_RO(interface, getInterface);
    NCB_PROPERTY(width, getWidth, setWidth);
    NCB_PROPERTY(height, getHeight, setHeight);
    NCB_METHOD(setSize);
    NCB_PROPERTY(clearColor, getClearColor, setClearColor);
    NCB_PROPERTY(layerManagerIndex, getLayerManagerIndex, setLayerManagerIndex);
    NCB_PROPERTY(stretchType, getStretchType, setStretchType);
    NCB_PROPERTY(bicubicParam, getBicubicParam, setBicubicParam);
    NCB_PROPERTY(transState, getTransState, setTransState);
    NCB_PROPERTY(maskMode, getMaskMode, setMaskMode);
    NCB_PROPERTY_RO(primaryLayers, getPrimaryLayers);
    NCB_PROPERTY_RO(children, getChildren);
    NCB_PROPERTY(offsetX, getOffsetX, setOffsetX);
    NCB_PROPERTY(offsetY, getOffsetY, setOffsetY);
    NCB_PROPERTY(forceRenderTexture, getForceRenderTexture, setForceRenderTexture);
    NCB_PROPERTY(primaryWidth, getPrimaryWidth, setPrimaryWidth);
    NCB_PROPERTY(primaryHeight, getPrimaryHeight, setPrimaryHeight);
    NCB_PROPERTY(screenLeft, getScreenLeft, setScreenLeft);
    NCB_PROPERTY(screenTop, getScreenTop, setScreenTop);
    NCB_PROPERTY(screenWidth, getScreenWidth, setScreenWidth);
    NCB_PROPERTY(screenHeight, getScreenHeight, setScreenHeight);
    NCB_PROPERTY_RO(destLeft, getDestLeft);
    NCB_PROPERTY_RO(destTop, getDestTop);
    NCB_PROPERTY_RO(destWidth, getDestWidth);
    NCB_PROPERTY_RO(destHeight, getDestHeight);
    NCB_METHOD(add);
    NCB_METHOD(remove);
    NCB_METHOD(checkEnable);
    NCB_METHOD(getModule);
    NCB_METHOD(getPrimaryLayerBitmap);
    NCB_METHOD(update);
    NCB_METHOD(capture);
    NCB_METHOD(startTransition);
    NCB_METHOD(stopTransition);
    NCB_METHOD(setScreenRect);
    NCB_METHOD(setPrimarySize);
    NCB_METHOD(setOffset);
    NCB_METHOD(recreate);
    NCB_METHOD(finalize);
    NCB_PROPERTY(blank, getBlank, setBlank);
    NCB_PROPERTY_RO(present, getPresent);
}

//---------------------------------------------------------------------------
// SteamDrawDevice.dll —— DualDrawDevice_2 / DualDrawDevice_Z
//---------------------------------------------------------------------------
#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("SteamDrawDevice.dll")
NCB_REGISTER_CLASS(DualDrawDevice_2)
{
    Factory(&drawdevice::DualDrawDevice_2::factory);
    NCB_PROPERTY_RO(interface, getInterface);
    NCB_METHOD(recreate);
    NCB_METHOD(finalize);
}

NCB_REGISTER_CLASS(DualDrawDevice_Z)
{
    Factory(&drawdevice::DualDrawDevice_Z::factory);
    NCB_PROPERTY_RO(interface, getInterface);
    NCB_METHOD(recreate);
    NCB_METHOD(finalize);
}
