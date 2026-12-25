#include "tjsCommHead.h"
#include "tjsNativeNullDrawDevice.h"
#include "LayerManager.h"
#include "WindowIntf.h"

#include <algorithm>

//---------------------------------------------------------------------------
// tTVPNullDrawDevice
//---------------------------------------------------------------------------
tTVPNullDrawDevice::tTVPNullDrawDevice()
{
    DestRect.clear();
    ClipRect.clear();
}
//---------------------------------------------------------------------------
tTVPNullDrawDevice::~tTVPNullDrawDevice()
{
    std::vector<iTVPLayerManager*> copy = Managers;
    Managers.clear();
    for (iTVPLayerManager* manager : copy)
    {
        if (manager)
            manager->Release();
    }
}
//---------------------------------------------------------------------------
iTVPLayerManager* tTVPNullDrawDevice::GetPrimaryLayerManager() const
{
    if (PrimaryLayerManagerIndex < Managers.size())
        return Managers[PrimaryLayerManagerIndex];
    return nullptr;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::Destruct()
{
    delete this;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetWindowInterface(iTVPWindow* window)
{
    Window = window;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::AddLayerManager(iTVPLayerManager* manager)
{
    if (!manager)
        return;
    Managers.push_back(manager);
    manager->AddRef();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::RemoveLayerManager(iTVPLayerManager* manager)
{
    auto it = std::find(Managers.begin(), Managers.end(), manager);
    if (it != Managers.end())
    {
        Managers.erase(it);
        if (manager)
            manager->Release();
    }
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetDestRectangle(const tTVPRect& rect)
{
    DestRect = rect;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetWindowSize(tjs_int w, tjs_int h)
{
    (void)w;
    (void)h;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetClipRectangle(const tTVPRect& rect)
{
    ClipRect = rect;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::GetSrcSize(tjs_int& w, tjs_int& h)
{
    iTVPLayerManager* manager = GetPrimaryLayerManager();
    if (manager)
        manager->GetPrimaryLayerSize(w, h);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::NotifyLayerResize(iTVPLayerManager* manager)
{
    if (manager && manager == GetPrimaryLayerManager() && Window)
        Window->NotifySrcResize();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::NotifyLayerImageChange(iTVPLayerManager* manager)
{
    if (manager && manager == GetPrimaryLayerManager() && Window)
        Window->RequestUpdate();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnClick(tjs_int x, tjs_int y)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyClick(x, y);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnDoubleClick(tjs_int x, tjs_int y)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyDoubleClick(x, y);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMouseDown(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMouseDown(x, y, mb, flags);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMouseUp(tjs_int x, tjs_int y, tTVPMouseButton mb, tjs_uint32 flags)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMouseUp(x, y, mb, flags);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMouseMove(tjs_int x, tjs_int y, tjs_uint32 flags)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMouseMove(x, y, flags);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnReleaseCapture()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->ReleaseCapture();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMouseOutOfWindow()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMouseOutOfWindow();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnKeyDown(tjs_uint key, tjs_uint32 shift)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyKeyDown(key, shift);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnKeyUp(tjs_uint key, tjs_uint32 shift)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyKeyUp(key, shift);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnKeyPress(tjs_uint16 key)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyKeyPress(key);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMouseWheel(tjs_uint32 shift, tjs_int delta, tjs_int x, tjs_int y)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMouseWheel(shift, delta, x, y);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnTouchDown(
    tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyTouchDown(x, y, cx, cy, id);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnTouchUp(
    tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyTouchUp(x, y, cx, cy, id);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnTouchMove(
    tjs_real x, tjs_real y, tjs_real cx, tjs_real cy, tjs_uint32 id)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyTouchMove(x, y, cx, cy, id);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnTouchScaling(
    tjs_real startdist, tjs_real curdist, tjs_real cx, tjs_real cy, tjs_int flag)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyTouchScaling(startdist, curdist, cx, cy, flag);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnTouchRotate(tjs_real startangle,
                                       tjs_real curangle,
                                       tjs_real dist,
                                       tjs_real cx,
                                       tjs_real cy,
                                       tjs_int flag)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyTouchRotate(startangle, curangle, dist, cx, cy, flag);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnMultiTouch()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->NotifyMultiTouch();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::OnDisplayRotate(
    tjs_int orientation, tjs_int rotate, tjs_int bpp, tjs_int width, tjs_int height)
{
    (void)orientation;
    (void)rotate;
    (void)bpp;
    (void)width;
    (void)height;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::RecheckInputState()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->RecheckInputState();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetDefaultMouseCursor(iTVPLayerManager* manager)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetDefaultMouseCursor();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetMouseCursor(iTVPLayerManager* manager, tjs_int cursor)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetMouseCursor(cursor);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::GetCursorPos(iTVPLayerManager* manager, tjs_int& x, tjs_int& y)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->GetCursorPos(x, y);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetCursorPos(iTVPLayerManager* manager, tjs_int x, tjs_int y)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetCursorPos(x, y);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetHintText(iTVPLayerManager* manager,
                                     iTJSDispatch2* sender,
                                     const ttstr& text)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetHintText(sender, text);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::WindowReleaseCapture(iTVPLayerManager* manager)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->WindowReleaseCapture();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetAttentionPoint(iTVPLayerManager* manager,
                                           tTJSNI_BaseLayer* layer,
                                           tjs_int l,
                                           tjs_int t)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetAttentionPoint(layer, l, t);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::DisableAttentionPoint(iTVPLayerManager* manager)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->DisableAttentionPoint();
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetImeMode(iTVPLayerManager* manager, tTVPImeMode mode)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->SetImeMode(mode);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::ResetImeMode(iTVPLayerManager* manager)
{
    if (manager == GetPrimaryLayerManager() && Window)
        Window->ResetImeMode();
}
//---------------------------------------------------------------------------
tTJSNI_BaseLayer* tTVPNullDrawDevice::GetPrimaryLayer()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        return manager->GetPrimaryLayer();
    return nullptr;
}
//---------------------------------------------------------------------------
tTJSNI_BaseLayer* tTVPNullDrawDevice::GetFocusedLayer()
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        return manager->GetFocusedLayer();
    return nullptr;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetFocusedLayer(tTJSNI_BaseLayer* layer)
{
    if (iTVPLayerManager* manager = GetPrimaryLayerManager())
        manager->SetFocusedLayer(layer);
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::RequestInvalidation(const tTVPRect& rect)
{
    (void)rect;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::Update()
{
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::Show()
{
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::StartBitmapCompletion(iTVPLayerManager* manager)
{
    (void)manager;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::NotifyBitmapCompleted(iTVPLayerManager* manager,
                                               tjs_int x,
                                               tjs_int y,
                                               tTVPBaseTexture* bmp,
                                               const tTVPRect& cliprect,
                                               tTVPLayerType type,
                                               tjs_int opacity)
{
    (void)manager;
    (void)x;
    (void)y;
    (void)bmp;
    (void)cliprect;
    (void)type;
    (void)opacity;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::EndBitmapCompletion(iTVPLayerManager* manager)
{
    (void)manager;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::DumpLayerStructure()
{
    for (iTVPLayerManager* manager : Managers)
    {
        if (manager)
            manager->DumpLayerStructure();
    }
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::SetShowUpdateRect(bool b)
{
    (void)b;
}
//---------------------------------------------------------------------------
bool tTVPNullDrawDevice::SwitchToFullScreen(
    int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color, bool changeresolution)
{
    (void)window;
    (void)w;
    (void)h;
    (void)bpp;
    (void)color;
    (void)changeresolution;
    return false;
}
//---------------------------------------------------------------------------
void tTVPNullDrawDevice::RevertFromFullScreen(
    int window, tjs_uint w, tjs_uint h, tjs_uint bpp, tjs_uint color)
{
    (void)window;
    (void)w;
    (void)h;
    (void)bpp;
    (void)color;
}
//---------------------------------------------------------------------------
bool tTVPNullDrawDevice::WaitForVBlank(tjs_int* in_vblank, tjs_int* delayed)
{
    (void)in_vblank;
    (void)delayed;
    return false;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTJSNI_NullDrawDevice / tTJSNC_NullDrawDevice
//---------------------------------------------------------------------------
tjs_uint32 tTJSNC_NullDrawDevice::ClassID = (tjs_uint32)-1;
tTJSNC_NullDrawDevice::tTJSNC_NullDrawDevice() : tTJSNativeClass(TJS_N("NullDrawDevice"))
{
    TJS_BEGIN_NATIVE_MEMBERS(NullDrawDevice)
    TJS_DECL_EMPTY_FINALIZE_METHOD
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL(_this, tTJSNI_NullDrawDevice, NullDrawDevice)
    {
        return TJS_S_OK;
    }
    TJS_END_NATIVE_CONSTRUCTOR_DECL(NullDrawDevice)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(recreate)
    {
        TJS_GET_NATIVE_INSTANCE(_this, tTJSNI_NullDrawDevice);
        (void)_this;
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(recreate)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_PROP_DECL(interface)
    {
        TJS_BEGIN_NATIVE_PROP_GETTER
        {
            TJS_GET_NATIVE_INSTANCE(_this, tTJSNI_NullDrawDevice);
            *result = reinterpret_cast<tjs_int64>(_this->GetDevice());
            return TJS_S_OK;
        }
        TJS_END_NATIVE_PROP_GETTER

        TJS_DENY_NATIVE_PROP_SETTER
    }
    TJS_END_NATIVE_PROP_DECL(interface)
    //----------------------------------------------------------------------
    TJS_END_NATIVE_MEMBERS
}
//---------------------------------------------------------------------------
iTJSNativeInstance* tTJSNC_NullDrawDevice::CreateNativeInstance()
{
    return new tTJSNI_NullDrawDevice();
}
//---------------------------------------------------------------------------
tTJSNI_NullDrawDevice::tTJSNI_NullDrawDevice()
{
    Device = new tTVPNullDrawDevice();
}
//---------------------------------------------------------------------------
tTJSNI_NullDrawDevice::~tTJSNI_NullDrawDevice()
{
    if (Device)
    {
        Device->Destruct();
        Device = nullptr;
    }
}
//---------------------------------------------------------------------------
tjs_error tTJSNI_NullDrawDevice::Construct(tjs_int numparams,
                                           tTJSVariant** param,
                                           iTJSDispatch2* tjs_obj)
{
    (void)numparams;
    (void)param;
    (void)tjs_obj;
    return TJS_S_OK;
}
//---------------------------------------------------------------------------
void tTJSNI_NullDrawDevice::Invalidate()
{
    if (Device)
    {
        Device->Destruct();
        Device = nullptr;
    }
}
//---------------------------------------------------------------------------
iTJSDispatch2* TVPCreateNativeClass_NullDrawDevice()
{
    return new tTJSNC_NullDrawDevice();
}
//---------------------------------------------------------------------------
