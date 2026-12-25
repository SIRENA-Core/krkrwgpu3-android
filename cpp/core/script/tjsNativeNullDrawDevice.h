#pragma once

#include "tjsNative.h"
#include "DrawDevice.h"

#include <vector>

//---------------------------------------------------------------------------
// tTVPNullDrawDevice : 無描画デバイス (KrkrZ Window.NullDrawDevice 互換)
//---------------------------------------------------------------------------
class tTVPNullDrawDevice : public iTVPDrawDevice
{
    iTVPWindow* Window = nullptr;
    std::vector<iTVPLayerManager*> Managers;
    size_t PrimaryLayerManagerIndex = 0;
    tTVPRect DestRect;
    tTVPRect ClipRect;

    iTVPLayerManager* GetPrimaryLayerManager() const;

public:
    tTVPNullDrawDevice();

private:
    ~tTVPNullDrawDevice();

public:
    void Destruct() override;

    void SetWindowInterface(iTVPWindow* window) override;

    void AddLayerManager(iTVPLayerManager* manager) override;
    void RemoveLayerManager(iTVPLayerManager* manager) override;

    void SetDestRectangle(const tTVPRect& rect) override;
    void SetWindowSize(tjs_int w, tjs_int h) override;
    void SetClipRectangle(const tTVPRect& rect) override;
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
    void OnTouchScaling(
        tjs_real startdist, tjs_real curdist, tjs_real cx, tjs_real cy, tjs_int flag) override;
    void OnTouchRotate(tjs_real startangle,
                       tjs_real curangle,
                       tjs_real dist,
                       tjs_real cx,
                       tjs_real cy,
                       tjs_int flag) override;
    void OnMultiTouch() override;
    void OnDisplayRotate(
        tjs_int orientation, tjs_int rotate, tjs_int bpp, tjs_int width, tjs_int height) override;
    void RecheckInputState() override;

    void SetDefaultMouseCursor(iTVPLayerManager* manager) override;
    void SetMouseCursor(iTVPLayerManager* manager, tjs_int cursor) override;
    void GetCursorPos(iTVPLayerManager* manager, tjs_int& x, tjs_int& y) override;
    void SetCursorPos(iTVPLayerManager* manager, tjs_int x, tjs_int y) override;
    void SetHintText(iTVPLayerManager* manager, iTJSDispatch2* sender, const ttstr& text) override;
    void WindowReleaseCapture(iTVPLayerManager* manager) override;

    void SetAttentionPoint(iTVPLayerManager* manager,
                           tTJSNI_BaseLayer* layer,
                           tjs_int l,
                           tjs_int t) override;
    void DisableAttentionPoint(iTVPLayerManager* manager) override;
    void SetImeMode(iTVPLayerManager* manager, tTVPImeMode mode) override;
    void ResetImeMode(iTVPLayerManager* manager) override;

    tTJSNI_BaseLayer* GetPrimaryLayer() override;
    tTJSNI_BaseLayer* GetFocusedLayer() override;
    void SetFocusedLayer(tTJSNI_BaseLayer* layer) override;

    void RequestInvalidation(const tTVPRect& rect) override;
    void Update() override;
    void Show() override;

    void StartBitmapCompletion(iTVPLayerManager* manager) override;
    void NotifyBitmapCompleted(iTVPLayerManager* manager,
                               tjs_int x,
                               tjs_int y,
                               tTVPBaseTexture* bmp,
                               const tTVPRect& cliprect,
                               tTVPLayerType type,
                               tjs_int opacity) override;
    void EndBitmapCompletion(iTVPLayerManager* manager) override;

    void DumpLayerStructure() override;
    void SetShowUpdateRect(bool b) override;
    bool SwitchToFullScreen(
        int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color, bool changeresolution)
        override;
    void RevertFromFullScreen(
        int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color) override;
    bool WaitForVBlank(tjs_int* in_vblank, tjs_int* delayed) override;
};
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTJSNI_NullDrawDevice
//---------------------------------------------------------------------------
class tTJSNI_NullDrawDevice : public tTJSNativeInstance
{
    typedef tTJSNativeInstance inherited;

    tTVPNullDrawDevice* Device;

public:
    tTJSNI_NullDrawDevice();
    ~tTJSNI_NullDrawDevice() override;
    tjs_error Construct(tjs_int numparams, tTJSVariant** param, iTJSDispatch2* tjs_obj) override;
    void Invalidate() override;

    tTVPNullDrawDevice* GetDevice() const { return Device; }
};
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTJSNC_NullDrawDevice
//---------------------------------------------------------------------------
class tTJSNC_NullDrawDevice : public tTJSNativeClass
{
public:
    tTJSNC_NullDrawDevice();

    static tjs_uint32 ClassID;

private:
    iTJSNativeInstance* CreateNativeInstance() override;
};
//---------------------------------------------------------------------------

iTJSDispatch2* TVPCreateNativeClass_NullDrawDevice();
