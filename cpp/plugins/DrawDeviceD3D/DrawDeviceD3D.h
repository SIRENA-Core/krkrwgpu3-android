#pragma once

#include <cstdint>
#include <list>
#include <map>
#include <vector>

#include "tjsCommHead.h"
#include "PlatformView.h"
#include "DrawDevice.h"
#include "TVPWindow.h"
#include "WindowIntf.h"
#include "TVPCompositor.h"
#include "ncbind/ncbind.hpp"

class iTVPTexture2D;

namespace motion
{
class BackendTexture2D;
}

//---------------------------------------------------------------------------
// DrawDeviceD3D —— 基于渲染后端抽象的 GPU 绘制设备
//
// 角色：
//   1. iTVPDrawDevice 实现（经 Window.drawDevice = xxx 的 interface 属性注入）
//   2. 脚本类 DrawDeviceD3D（new DrawDeviceD3D(w, h)）：
//      primaryLayers / layerManagerIndex / update(diff) / capture(layer, index)
//      / startTransition / stopTransition / transState / setScreenRect
//      / setPrimarySize / setOffset / stretchType / bicubicParam / clearColor
//      / checkEnable / getModule / maskMode
//   3. 独立 D3D 层（D3DLayer + D3DPicture）的 GPU 合成管理：
//      D3D 层走渲染后端的 Layer 合成路径（软件 RenderManager 混合语义）；
//      普通 Layer 树保持完全软渲染（tjsNativeLayer 无 GPU 路径），
//      其 DrawBuffer 每帧作为贴图上传并与 D3D 层合成到合成目标。
//
// 呈现模型：
//   - 每个 LayerManager 的 DrawBuffer 为软件位图（与渲染基准一致）
//   - 每帧：软件 DrawBuffer 上传 → 与独立 D3D 层（drawPlane Both/Front/Back、
//     frontIndex 排序）合成到合成目标；D3DEmotePlayer 先绘制到所属 D3DLayer
//     → 转场交叉淡化
//   - 合成目标作为窗口贴图交给后端上屏（GPU 后端零拷贝；
//     软件后端回读为 SDL 纹理，保底）
//---------------------------------------------------------------------------
namespace drawdevice
{

//---------------------------------------------------------------------------
// D3DEmotePlayer / motionplayer bridge types (mirrors krkr2-web
// DrawDeviceD3DIntf.h).  The global names used by motionplayer
// (::D3DLayer, ::D3DLayerListener, ::D3DLayerObject, ...) are aliases of these
// drawdevice types declared in motionplayer/CompatD3DIntf.h.
//---------------------------------------------------------------------------
struct D3DPoint_guess
{
    float x = 0.0f;
    float y = 0.0f;
};

class D3DModuleBase_guess
{
public:
    virtual ~D3DModuleBase_guess() = default;
};

class D3DLayer;

class D3DLayerListener
{
    friend class D3DLayer;
    D3DLayer* _d3dLayerOwner;
    tjs_int _stretchType = 8;
    float _bicubicParam = -0.5f;

protected:
    explicit D3DLayerListener(D3DLayer* owner);
    D3DLayer* GetD3DLayerOwner() const { return _d3dLayerOwner; }
    tjs_int getStretchType() const { return _stretchType; }
    void setStretchType(tjs_int value) { _stretchType = value; }
    double getBicubicParam() const { return _bicubicParam; }
    void setBicubicParam(double value) { _bicubicParam = static_cast<float>(value); }

public:
    virtual ~D3DLayerListener();
    virtual bool IsVisible() = 0;
    virtual void Draw(iTVPTexture2D* target) = 0;
};

class D3DLayerObject
{
protected:
    std::list<D3DLayerListener*> Listeners;

public:
    D3DLayerObject() = default;
    virtual ~D3DLayerObject();

    virtual bool IsVisible() = 0;
    virtual void Draw(const D3DPoint_guess& offset) = 0;

    virtual void OnParentHasParent() {}
    virtual void OnDetached() {}
    virtual void AddListener(D3DLayerListener* listener);
    virtual void RemoveListener(D3DLayerListener* listener);
    virtual bool OnUpdate(tjs_int updateState, const tTJSVariant& state)
    {
        (void)updateState;
        (void)state;
        return false;
    }
    virtual bool TransformPoint(float& x, float& y) const = 0;

    // The reference module map lives on the device root; D3DLayer forwards
    // these two calls to its DrawDeviceD3D.  Keep the hooks on the layer object
    // so callers see the same interface.
    virtual D3DModuleBase_guess* FindParentModule_guess(tjs_uint32 classId) const;
    virtual void SetParentModule_guess(tjs_uint32 classId, D3DModuleBase_guess* module);

    tjs_int getFrontIndex() const { return FrontIndex; }
    void setFrontIndex(tjs_int value) { FrontIndex = value; }
    tjs_int getBackIndex() const { return BackIndex; }
    void setBackIndex(tjs_int value) { BackIndex = value; }
    tjs_int getDrawPlane() const { return DrawPlane; }
    void setDrawPlane(tjs_int value) { DrawPlane = value & 3; }

private:
    tjs_int FrontIndex = 0;
    tjs_int BackIndex = 0;
    tjs_int DrawPlane = 1; // DrawPlaneFront
};

// 设备实例解析：脚本传入的设备对象可以是 DrawDeviceD3D 或 D3D
//（定义于 DrawDeviceD3D_reg.cpp；两者原生实例均为 DrawDeviceD3D 子类）
class DrawDeviceD3D;
DrawDeviceD3D* GetDrawDeviceInstance(iTJSDispatch2* obj);

class D3DImage;
class D3DPicture;
class D3DEmotePlayer;

class DrawDeviceD3D : public iTVPDrawDevice
{
    // ---- 层管理器（primaryLayers）----
    struct ManagerInfo
    {
        iTVPLayerManager* Manager = nullptr;
        tTJSNI_BaseLayer* Primary = nullptr;
        void* ScratchTexture = nullptr;
        tjs_int ScratchTextureWidth = 0;
        tjs_int ScratchTextureHeight = 0;
    };
    std::vector<ManagerInfo> Managers;

    // ---- 独立 D3D 层（D3DLayer，不在 LayerManager 树内）----
    std::vector<class D3DLayer*> D3DLayers;

    // ---- 窗口/设备 ----
    iTVPWindow* Window = nullptr;
    krkrwgpu3::iTVPRenderBackend* Backend = nullptr;

    tjs_int Width = 0, Height = 0;        // 画面（虚拟）尺寸
    tjs_int ScreenX = 0, ScreenY = 0;     // setScreenRect
    tjs_int ScreenW = 0, ScreenH = 0;
    tjs_real OffsetX = 0, OffsetY = 0;    // setOffset
    tjs_int LayerManagerIndex = 0;        // 事件传递索引
    tjs_uint32 ClearColor = 0xFF000000;
    tjs_int StretchType = 0;
    tjs_real BicubicParam = 0.5;
    bool ForceRenderTexture = false;
    bool RenderTextureDirty = false;
    tTVPRect DestRect{0, 0, 0, 0};
    tjs_real TransState = 1.0;            // 0=完成 1=开始
    bool EmoteModuleEnabled = false;
    tjs_int MaskMode = 0;

    std::map<tjs_uint32, D3DModuleBase_guess*> Modules;

    // ---- 合成目标 ----
    tjs_int LayerDrawIndex = 1;           // back<->fore 切换索引 通过Trans进行 1<->2切换
    void* CompositeTarget = nullptr;      // 后端离屏目标（合成结果）
    tjs_int CompositeTargetWidth = 0, CompositeTargetHeight = 0;
    WindowTextureLoan windowLoan;
    void* WindowTexture = nullptr;        // 窗口贴图（SW 后端用 SDL 纹理；GPU 后端为 CompositeTarget）
    void* PrevCompositeTarget = nullptr;  // 转场快照（crossfade 用）
    void* ScratchTexture = nullptr;       // 软件 DrawBuffer 上传用的一般贴图
    bool TransitionActive = false;
    tjs_real TransitionProgress = 1.0;

    bool WindowReady = false;
    bool Initialized = false;

public:
    DrawDeviceD3D(tjs_int w, tjs_int h);
    ~DrawDeviceD3D();

    // ---- iTVPDrawDevice ----
    void Destruct() override;
    void SetWindowInterface(iTVPWindow* window) override;
    void AddLayerManager(iTVPLayerManager* manager) override;
    void RemoveLayerManager(iTVPLayerManager* manager) override;
    void SetDestRectangle(const tTVPRect& rect) override { DestRect = rect; }
    void SetWindowSize(tjs_int w, tjs_int h) override {}
    void SetClipRectangle(const tTVPRect& rect) override {}
    void GetSrcSize(tjs_int& w, tjs_int& h) override;
    void NotifyLayerResize(iTVPLayerManager* manager) override;
    void NotifyLayerImageChange(iTVPLayerManager* manager) override;
    void OnClick(tjs_int x, tjs_int y) override;
    void OnDoubleClick(tjs_int x, tjs_int y) override;
    void OnMouseDown(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags) override;
    void OnMouseUp(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags) override;
    void OnMouseMove(tjs_int x, tjs_int y, tjs_uint32 flags) override;
    void OnReleaseCapture() override;
    void OnMouseOutOfWindow() override;
    void OnKeyDown(tjs_uint key, tjs_uint32 shift) override;
    void OnKeyUp(tjs_uint key, tjs_uint32 shift) override;
    void OnKeyPress(tjs_uint16 key) override;
    void OnMouseWheel(tjs_uint32 shift, tjs_int delta, tjs_int x, tjs_int y) override;
    void OnTouchDown(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id) override;
    void OnTouchUp(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id) override;
    void OnTouchMove(tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id) override;
    void OnTouchScaling(tjs_real startdist, tjs_real curdist, tjs_real cx, tjs_real cy, tjs_int flag) override;
    void OnTouchRotate(tjs_real startangle, tjs_real curangle, tjs_real dist, tjs_real cx, tjs_real cy, tjs_int flag) override;
    void OnMultiTouch() override;
    void OnDisplayRotate(tjs_int orientation, tjs_int rotate, tjs_int bpp, tjs_int width, tjs_int height) override {}
    void RecheckInputState() override;
    void SetDefaultMouseCursor(iTVPLayerManager* manager) override;
    void SetMouseCursor(iTVPLayerManager* manager, tjs_int cursor) override;
    void GetCursorPos(iTVPLayerManager* manager, tjs_int& x, tjs_int& y) override;
    void SetCursorPos(iTVPLayerManager* manager, tjs_int x, tjs_int y) override;
    void SetHintText(iTVPLayerManager* manager, iTJSDispatch2* sender, const ttstr& text) override;
    void WindowReleaseCapture(iTVPLayerManager* manager) override;
    void SetAttentionPoint(iTVPLayerManager* manager, tTJSNI_BaseLayer* layer, tjs_int l, tjs_int t) override;
    void DisableAttentionPoint(iTVPLayerManager* manager) override;
    void SetImeMode(iTVPLayerManager* manager, tTVPImeMode mode) override;
    void ResetImeMode(iTVPLayerManager* manager) override;
    tTJSNI_BaseLayer* GetPrimaryLayer() override;
    tTJSNI_BaseLayer* GetFocusedLayer() override;
    void SetFocusedLayer(tTJSNI_BaseLayer* layer) override;
    void RequestInvalidation(const tTVPRect& rect) override {}
    void Update() override;
    void Show() override;
    bool WaitForVBlank(tjs_int* in_vblank, tjs_int* delayed) override { return false; }
    void DumpLayerStructure() override;
    void SetShowUpdateRect(bool b) override {}
    bool SwitchToFullScreen(int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color, bool changeresolution) override { return true; }
    void RevertFromFullScreen(int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color) override {}
    void StartBitmapCompletion(iTVPLayerManager* manager) override {}
    void NotifyBitmapCompleted(iTVPLayerManager* manager, tjs_int x, tjs_int y, tTVPBaseTexture* bmp, const tTVPRect& cliprect, tTVPLayerType type, tjs_int opacity) override {}
    void EndBitmapCompletion(iTVPLayerManager* manager) override {}

    // ---- 脚本 API ----
    tjs_int64 getInterface() { return (tjs_int64)(tjs_intptr_t)(iTVPDrawDevice*)this; }
    tjs_int getWidth() { return Width; }
    tjs_int getHeight() { return Height; }
    void setWidth(tjs_int w) { Width = w; }
    void setHeight(tjs_int h) { Height = h; }
    void setSize(tjs_int w, tjs_int h) { Width = w; Height = h; }
    tjs_int getLayerManagerIndex() { return LayerManagerIndex; }
    void setLayerManagerIndex(tjs_int i)
    {
        if (i >= 0 && i < (tjs_int)Managers.size())
            LayerManagerIndex = i;
    }
    tjs_uint32 getClearColor() { return ClearColor; }
    void setClearColor(tjs_uint32 c) { ClearColor = c; }
    tjs_int getStretchType() { return StretchType; }
    void setStretchType(tjs_int v) { StretchType = v; }
    tjs_real getBicubicParam() { return BicubicParam; }
    void setBicubicParam(tjs_real v) { BicubicParam = v; }
    tjs_real getTransState() { return TransState; }
    void setTransState(tjs_real v) { TransState = v; }
    tjs_int getMaskMode() { return MaskMode; }
    void setMaskMode(tjs_int v) { MaskMode = v; }
    bool checkEnable(tTJSString name) { return name == TJS_N("emote"); }
    tTJSVariant getModule(tTJSString name);
    void update(tjs_real diffTime);
    void capture(iTJSDispatch2* layer, tjs_int index);
    void startTransition(iTJSDispatch2* dict);
    void stopTransition();
    void setScreenRect(tjs_int x, tjs_int y, tjs_int w, tjs_int h);
    void setPrimarySize(tjs_int w, tjs_int h);
    void setOffset(tjs_real x, tjs_real y);
    void recreate();
    void finalize();
    tTJSVariant getPrimaryLayers();

    // ---- 参考面补齐（krkr2-web DrawDeviceD3D / D3D）----
    void add(tTJSVariant child);
    void remove(tTJSVariant child);
    tjs_real getOffsetX() const { return OffsetX; }
    void setOffsetX(tjs_real v) { OffsetX = v; }
    tjs_real getOffsetY() const { return OffsetY; }
    void setOffsetY(tjs_real v) { OffsetY = v; }
    bool getForceRenderTexture() const { return ForceRenderTexture; }
    void setForceRenderTexture(bool v)
    {
        ForceRenderTexture = v;
        RenderTextureDirty = true;
    }
    tjs_int getPrimaryWidth() const { return Width; }
    void setPrimaryWidth(tjs_int v) { Width = v; }
    tjs_int getPrimaryHeight() const { return Height; }
    void setPrimaryHeight(tjs_int v) { Height = v; }
    tjs_int getScreenLeft() const { return ScreenX; }
    void setScreenLeft(tjs_int v) { ScreenX = v; }
    tjs_int getScreenTop() const { return ScreenY; }
    void setScreenTop(tjs_int v) { ScreenY = v; }
    tjs_int getScreenWidth() const { return ScreenW; }
    void setScreenWidth(tjs_int v) { ScreenW = v; }
    tjs_int getScreenHeight() const { return ScreenH; }
    void setScreenHeight(tjs_int v) { ScreenH = v; }
    void getPrimaryLayerBitmap(tjs_int index, tTJSVariant targetLayer);
    tjs_int getDestLeft() const { return DestRect.left; }
    tjs_int getDestTop() const { return DestRect.top; }
    tjs_int getDestWidth() const { return DestRect.get_width(); }
    tjs_int getDestHeight() const { return DestRect.get_height(); }

    // ---- 内部 ----
    void RegisterD3DLayer(class D3DLayer* layer) { D3DLayers.push_back(layer); }
    void UnregisterD3DLayer(class D3DLayer* layer);
    // children 属性：返回设备上全部 D3DLayer 的脚本对象数组。
    // 脚本侧按 drawDevice.children* + 元素 absolute 属性做触摸命中判定排序；
    // 缺失该属性时 D3D 层完全不参与触摸判定
    tTJSVariant getChildren();
    krkrwgpu3::iTVPRenderBackend* GetBackend() { return Backend; }
    tjs_int GetWidth() const { return Width; }
    tjs_int GetHeight() const { return Height; }
    tjs_real GetOffsetX() const { return OffsetX; }
    tjs_real GetOffsetY() const { return OffsetY; }
    tjs_int GetScreenWidth() const { return ScreenW; }
    tjs_int GetScreenHeight() const { return ScreenH; }

    D3DModuleBase_guess* FindParentModule_guess(tjs_uint32 classId) const;
    void SetParentModule_guess(tjs_uint32 classId, D3DModuleBase_guess* module);

protected:
    void EnsureBackend();
    void RenderFrame();
    void ComposeLayerManager(int index, void* target);
    void ComposeSingleOpaqueManager();
    void PresentToWindow();
    virtual bool IsBlank() const { return false; }
    iTVPWindow* GetWindowInterface() const { return Window; }

private:
    bool NeedsWindowUpload() const;
    void DrawQuadTo(void* target, void* srcTexture, float x, float y, float w, float h,
                    int blendMode, float opacity, const float matrix[16] = nullptr);
};

//---------------------------------------------------------------------------
// D3D —— KAG 系统脚本（KAGEnvPlayer.tjs 的 EnvObjectWorldSnap）使用的
// 快照环境绘制设备，native 侧实现（与 DrawDeviceD3D 同接口，C++ 继承）。
// 脚本用法：d3dDevice = new D3D(kag.exWidth, kag.exHeight);
// 之后该对象作为设备句柄传给 D3DLayer/D3DImage 的原生构造。
//---------------------------------------------------------------------------
class D3D : public DrawDeviceD3D
{
public:
    D3D(tjs_int w, tjs_int h) : DrawDeviceD3D(w, h) {}
    void finalize() {}
};

//---------------------------------------------------------------------------
// DrawDeviceD2D —— Yuzusoft 旧作使用的 Direct2D 绘制设备兼容入口。
// Windows 插件的构造函数不带参数；这里在没有尺寸时回退到当前窗口逻辑尺寸，
// 其余脚本接口与 DrawDeviceD3D 完全一致，统一走既有 wgpu/软件渲染链。
//---------------------------------------------------------------------------
template<typename DeviceT>
inline tjs_error CreateOptionalSizedDrawDevice(DeviceT** result,
                                              tjs_int numparams,
                                              tTJSVariant** param)
{
    if (!result)
        return TJS_E_BADPARAMCOUNT;
    tjs_int w = 0, h = 0;
    if (numparams >= 2 && param && param[0] && param[1])
    {
        w = (tjs_int)*param[0];
        h = (tjs_int)*param[1];
    }
    // 无参构造时先用窗口尺寸占位；真正渲染时单图层快速路径会按主图层
    // 实际尺寸（如 1920x1080）重建窗口纹理，避免物理屏分辨率放大。
    if (w <= 0 || h <= 0)
        TVPGetWindowSize(&w, &h);
    if (w <= 0 || h <= 0)
    {
        w = 1280;
        h = 960;
    }
    *result = new DeviceT(w, h);
    return TJS_S_OK;
}

class DrawDeviceD2D : public DrawDeviceD3D
{
    bool Blank = false;
    bool Finalized = false;

protected:
    bool IsBlank() const override { return Blank; }

public:
    DrawDeviceD2D(tjs_int w, tjs_int h) : DrawDeviceD3D(w, h) {}

    void recreate()
    {
        Finalized = false;
        DrawDeviceD3D::recreate();
    }

    void finalize() { Finalized = true; }

    bool getBlank() const { return Blank; }
    void setBlank(bool blank)
    {
        const bool wasBlank = Blank;
        Blank = blank;
        if (Finalized)
            return;
        if (Blank || wasBlank)
        {
            RenderFrame();
            PresentToWindow();
            if (wasBlank && !Blank)
            {
                if (iTVPWindow* window = GetWindowInterface())
                    window->RequestUpdate();
            }
        }
    }

    bool getPresent()
    {
        if (Finalized || GetWidth() <= 0 || GetHeight() <= 0)
            return false;
        if (!Blank)
            PresentToWindow();
        return true;
    }

    static tjs_error factory(DrawDeviceD2D** result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis)
    {
        (void)objthis;
        return CreateOptionalSizedDrawDevice(result, numparams, param);
    }
};

//---------------------------------------------------------------------------
// SteamDrawDevice.dll —— DualDrawDevice_2 / DualDrawDevice_Z 兼容入口
//---------------------------------------------------------------------------
class DualDrawDevice_2 : public DrawDeviceD3D
{
public:
    DualDrawDevice_2(tjs_int w, tjs_int h) : DrawDeviceD3D(w, h) {}
    void finalize() {}

    static tjs_error factory(DualDrawDevice_2** result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis)
    {
        (void)objthis;
        return CreateOptionalSizedDrawDevice(result, numparams, param);
    }
};

class DualDrawDevice_Z : public DrawDeviceD3D
{
public:
    DualDrawDevice_Z(tjs_int w, tjs_int h) : DrawDeviceD3D(w, h) {}
    void finalize() {}

    static tjs_error factory(DualDrawDevice_Z** result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis)
    {
        (void)objthis;
        return CreateOptionalSizedDrawDevice(result, numparams, param);
    }
};

//---------------------------------------------------------------------------
// D3DLayer —— 脚本可继承的 GPU 绘制层（DrawPlaneFront=1/Back=2/Both=3）
//---------------------------------------------------------------------------
class D3DLayer : public D3DLayerObject
{
public:
    static const tjs_int DrawPlaneFront = 1;
    static const tjs_int DrawPlaneBack = 2;
    static const tjs_int DrawPlaneBoth = 3;

    DrawDeviceD3D* Device = nullptr;
    iTJSDispatch2* ScriptObject = nullptr; // 脚本对象（onUpdate 驱动用，AddRef）
    bool Visible = true;
    float Clip[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float Matrix[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    std::vector<class D3DPicture*> Pictures;
    void* EmoteTarget = nullptr;
    void* EmoteMaskTarget = nullptr;
    tjs_int EmoteTargetWidth = 0;
    tjs_int EmoteTargetHeight = 0;
    motion::BackendTexture2D* EmoteTargetWrapper = nullptr;

    D3DLayer(iTJSDispatch2* d3dDeviceObj, iTJSDispatch2* scriptObject);
    ~D3DLayer();

    // D3DLayerObject
    bool IsVisible() override { return Visible; }
    void setVisible(bool v) { Visible = v; }
    bool getVisible() const { return Visible; }
    void Draw(const D3DPoint_guess& offset) override;
    bool TransformPoint(float& x, float& y) const override;
    D3DModuleBase_guess* FindParentModule_guess(tjs_uint32 classId) const override;
    void SetParentModule_guess(tjs_uint32 classId, D3DModuleBase_guess* module) override;
    tjs_int getDrawPlane() { return D3DLayerObject::getDrawPlane(); }
    void setDrawPlane(tjs_int v) { D3DLayerObject::setDrawPlane(v); }
    tjs_int getFrontIndex() { return D3DLayerObject::getFrontIndex(); }
    void setFrontIndex(tjs_int v) { D3DLayerObject::setFrontIndex(v); }
    tjs_int getBackIndex() { return D3DLayerObject::getBackIndex(); }
    void setBackIndex(tjs_int v) { D3DLayerObject::setBackIndex(v); }

    float GetScaleXForListener() const { return Matrix[0]; }
    void NotifyMatrixChanged();
    void DriveOnUpdate(tjs_real diffTime); // 调用脚本 onUpdate(diff)（D3DAffineLayer 等）
    void setMatrix(tjs_real m11, tjs_real m12, tjs_real m13, tjs_real m14, tjs_real m21, tjs_real m22,
                   tjs_real m23, tjs_real m24, tjs_real m31, tjs_real m32, tjs_real m33, tjs_real m34,
                   tjs_real m41, tjs_real m42, tjs_real m43, tjs_real m44);
    void setMatrixGL(tjs_real m0, tjs_real m1, tjs_real m2, tjs_real m3,
                     tjs_real m4, tjs_real m5, tjs_real m6, tjs_real m7,
                     tjs_real m8, tjs_real m9, tjs_real m10, tjs_real m11,
                     tjs_real m12, tjs_real m13, tjs_real m14, tjs_real m15);
    void setClip(float left, float top, float right, float bottom);
    void AddPicture(class D3DPicture* pic);
    void RemovePicture(class D3DPicture* pic);
    // Ensure the per-layer emote target exists, clear it to transparent and
    // fan out listener IsVisible()/Draw(target) calls.
    void RenderEmoteListeners();
    void DrawEmoteTarget(void* target);
    void* GetEmoteTarget() const { return EmoteTarget; }
    void finalize();
};

float TVPGetD3DLayerScaleX(const D3DLayer* object);

//---------------------------------------------------------------------------
// D3DImage —— GPU 纹理（从 Layer 加载像素）
//---------------------------------------------------------------------------
class D3DImage
{
public:
    DrawDeviceD3D* Device = nullptr;
    void* Texture = nullptr; // 后端一般贴图（CreateTexture）
    tjs_int Width = 0, Height = 0;

    D3DImage(iTJSDispatch2* drawDeviceObj);
    ~D3DImage();
    void load(iTJSDispatch2* layerObj);
    tjs_int getWidth() { return Width; }
    tjs_int getHeight() { return Height; }
    void* GetTexture() { return Texture; }
    void finalize();
};

//---------------------------------------------------------------------------
// D3DPicture —— D3DLayer 的显示单元（纹理 + 区域 + 混合 + 坐标）
//---------------------------------------------------------------------------
class D3DPicture
{
public:
    class D3DLayer* Layer = nullptr;
    D3DImage* Image = nullptr;
    tjs_int SrcX = 0, SrcY = 0, SrcW = 0, SrcH = 0; // 源区域（旧 6 参接口）
    tjs_int DstX = 0, DstY = 0;                     // 目标偏移
    tjs_int blendMode = 2;                          // Layer.type 常量（ltAlpha=2）
    tjs_int opacity = 255;
    tjs_int stretchType = 8;
    double bicubicParam = -0.5;
    float CoordX = 0, CoordY = 0;
    float Scale = 1.0f;
    std::vector<tTVPRect> ImageRanges; // 4 参 assignImageRange 区域列表

    D3DPicture(iTJSDispatch2* layerObj, iTJSDispatch2* imageObj);
    ~D3DPicture();
    void assignImageRange(tjs_int sx, tjs_int sy, tjs_int sw, tjs_int sh, tjs_int dx, tjs_int dy);
    static tjs_error assignImageRangeRawCallback(tTJSVariant* result, tjs_int numparams,
                                                 tTJSVariant** param, D3DPicture* nativeInstance);
    void clearImageRange() { ImageRanges.clear(); }
    void setCoord(tjs_real x, tjs_real y) { CoordX = (float)x; CoordY = (float)y; }
    void finalize();
    tjs_int getBlendMode() { return blendMode; }
    void setBlendMode(tjs_int v) { blendMode = v; }
    tjs_int getOpacity() { return opacity; }
    void setOpacity(tjs_int v) { opacity = v; }
    tjs_int getStretchType() const { return stretchType; }
    void setStretchType(tjs_int v) { stretchType = v; }
    double getBicubicParam() const { return bicubicParam; }
    void setBicubicParam(double v) { bicubicParam = v; }
    void setScale(float v) { Scale = v; }
    float getScale() const { return Scale; }
};

//---------------------------------------------------------------------------
// Layer 附加属性（drawPlane/frontIndex/backIndex）
//---------------------------------------------------------------------------
class LayerD3DAttach
{
    tjs_int drawPlane = 0;
    tjs_int frontIndex = 0;
    tjs_int backIndex = 0;

public:
    tjs_int getDrawPlane() { return drawPlane; }
    void setDrawPlane(tjs_int v) { drawPlane = v; }
    tjs_int getFrontIndex() { return frontIndex; }
    void setFrontIndex(tjs_int v) { frontIndex = v; }
    tjs_int getBackIndex() { return backIndex; }
    void setBackIndex(tjs_int v) { backIndex = v; }
};

} // namespace drawdevice
