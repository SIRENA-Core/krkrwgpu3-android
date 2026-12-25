#include "ncbind/ncbind.hpp"
#include "DrawDevice.h"
#include "TVPEvent.h"

#include <cstdint>
#include <mutex>
#include <unordered_map>

#define NCB_MODULE_NAME TJS_N("k2compat.dll")

namespace
{

std::mutex g_touchMouseStateMutex;
std::unordered_map<iTJSDispatch2*, bool> g_windowTouchMouseEnabled;

bool GetWindowTouchMouseEnabledState(iTJSDispatch2* window)
{
    if (!window)
        return false;
    std::lock_guard<std::mutex> lock(g_touchMouseStateMutex);
    auto it = g_windowTouchMouseEnabled.find(window);
    return it != g_windowTouchMouseEnabled.end() ? it->second : false;
}

void SetWindowTouchMouseEnabledState(iTJSDispatch2* window, bool enabled)
{
    if (!window)
        return;
    std::lock_guard<std::mutex> lock(g_touchMouseStateMutex);
    g_windowTouchMouseEnabled[window] = enabled;
}

iTVPDrawDevice* ResolveWindowDrawDevice(iTJSDispatch2* window)
{
    if (!window)
        return nullptr;
    tTJSVariant drawDeviceVar;
    if (TJS_FAILED(window->PropGet(0, TJS_N("drawDevice"), nullptr, &drawDeviceVar, window)))
        return nullptr;
    if (drawDeviceVar.Type() != tvtObject)
        return nullptr;
    iTJSDispatch2* drawDeviceObj = drawDeviceVar.AsObjectNoAddRef();
    if (!drawDeviceObj)
        return nullptr;
    tTJSVariant ifaceVar;
    if (TJS_FAILED(
            drawDeviceObj->PropGet(0, TJS_N("interface"), nullptr, &ifaceVar, drawDeviceObj)))
        return nullptr;
    const tjs_int64 ptrVal = ifaceVar.AsInteger();
    if (!ptrVal)
        return nullptr;
    return reinterpret_cast<iTVPDrawDevice*>(static_cast<intptr_t>(ptrVal));
}

//---------------------------------------------------------------------------
// System.ModelessOwnerWindow
//---------------------------------------------------------------------------
class ModelessOwnerWindow
{
public:
    ModelessOwnerWindow() = default;

    void finalize() {}

    tTVInteger getHWND() const { return 0; }

    void show(bool visible) { Visible = visible; }

    static tjs_error showCallback(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis)
    {
        (void)result;
        ModelessOwnerWindow* self =
            ncbInstanceAdaptor<ModelessOwnerWindow>::GetNativeInstance(objthis);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        bool visible = true;
        if (numparams >= 1 && param && param[0])
            visible = param[0]->operator bool();
        self->show(visible);
        return TJS_S_OK;
    }

    bool getStayOnTop() const { return StayOnTop; }
    void setStayOnTop(bool stayOnTop) { StayOnTop = stayOnTop; }

private:
    bool Visible = false;
    bool StayOnTop = false;
};

//---------------------------------------------------------------------------
// Window.TouchMouse
//---------------------------------------------------------------------------
class WindowTouchMouse
{
public:
    WindowTouchMouse(tTJSVariant windowVar)
    {
        if (windowVar.Type() != tvtObject)
            TVPThrowExceptionMessage(TJS_N("Window.TouchMouse requires a Window object."));
        Window = windowVar.AsObject();
        if (!Window)
            TVPThrowExceptionMessage(TJS_N("Window.TouchMouse requires a non-null Window."));

        SetWindowTouchMouseEnabledState(Window, Enabled);
        tTJSVariant enabledVar(Enabled ? 1 : 0);
        (void)Window->PropSet(TJS_MEMBERENSURE, TJS_N("touchMouseEnabled"), nullptr, &enabledVar,
                              Window);
    }

    ~WindowTouchMouse() { ReleaseWindow(); }

    void finalize() { ReleaseWindow(); }

    bool getEnabled() const { return Enabled; }
    void setEnabled(bool enabled)
    {
        Enabled = enabled;
        if (Window)
        {
            SetWindowTouchMouseEnabledState(Window, Enabled);
            tTJSVariant enabledVar(Enabled ? 1 : 0);
            (void)Window->PropSet(TJS_MEMBERENSURE, TJS_N("touchMouseEnabled"), nullptr,
                                  &enabledVar, Window);
        }
    }

    static tjs_error onTouchMouseMove(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 3)
            return TJS_E_BADPARAMCOUNT;
        WindowTouchMouse* self = ncbInstanceAdaptor<WindowTouchMouse>::GetNativeInstance(objthis);
        if (!self || !self->Window)
            return TJS_S_OK;

        const tjs_int x = static_cast<tjs_int>(*param[0]);
        const tjs_int y = static_cast<tjs_int>(*param[1]);
        const tjs_int shift = static_cast<tjs_int>(*param[2]);

        tTJSVariant args[3] = { tTJSVariant(x), tTJSVariant(y), tTJSVariant(shift) };
        ttstr eventName(TJS_N("onMouseMove"));
        TVPPostEvent(self->Window, self->Window, eventName, 0, TVP_EPT_IMMEDIATE, 3, args);
        if (iTVPDrawDevice* dev = ResolveWindowDrawDevice(self->Window))
            dev->OnMouseMove(x, y, static_cast<tjs_uint32>(shift));
        return TJS_S_OK;
    }

    static tjs_error onTouchMouseDown(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 4)
            return TJS_E_BADPARAMCOUNT;
        WindowTouchMouse* self = ncbInstanceAdaptor<WindowTouchMouse>::GetNativeInstance(objthis);
        if (!self || !self->Window)
            return TJS_S_OK;

        const tjs_int x = static_cast<tjs_int>(*param[0]);
        const tjs_int y = static_cast<tjs_int>(*param[1]);
        const tjs_int button = static_cast<tjs_int>(*param[2]);
        const tjs_int shift = static_cast<tjs_int>(*param[3]);

        tTJSVariant args[4] = { tTJSVariant(x), tTJSVariant(y), tTJSVariant(button),
                                tTJSVariant(shift) };
        ttstr eventName(TJS_N("onMouseDown"));
        TVPPostEvent(self->Window, self->Window, eventName, 0, TVP_EPT_IMMEDIATE, 4, args);
        if (iTVPDrawDevice* dev = ResolveWindowDrawDevice(self->Window))
        {
            dev->OnMouseDown(x, y, static_cast<tTVPMouseButton>(button),
                             static_cast<tjs_uint32>(shift));
        }
        return TJS_S_OK;
    }

    static tjs_error onTouchMouseUp(tTJSVariant* result,
                                    tjs_int numparams,
                                    tTJSVariant** param,
                                    iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 4)
            return TJS_E_BADPARAMCOUNT;
        WindowTouchMouse* self = ncbInstanceAdaptor<WindowTouchMouse>::GetNativeInstance(objthis);
        if (!self || !self->Window)
            return TJS_S_OK;

        const tjs_int x = static_cast<tjs_int>(*param[0]);
        const tjs_int y = static_cast<tjs_int>(*param[1]);
        const tjs_int button = static_cast<tjs_int>(*param[2]);
        const tjs_int shift = static_cast<tjs_int>(*param[3]);

        tTJSVariant args[4] = { tTJSVariant(x), tTJSVariant(y), tTJSVariant(button),
                                tTJSVariant(shift) };
        ttstr eventName(TJS_N("onMouseUp"));
        TVPPostEvent(self->Window, self->Window, eventName, 0, TVP_EPT_IMMEDIATE, 4, args);
        if (iTVPDrawDevice* dev = ResolveWindowDrawDevice(self->Window))
        {
            dev->OnMouseUp(x, y, static_cast<tTVPMouseButton>(button),
                           static_cast<tjs_uint32>(shift));
        }
        return TJS_S_OK;
    }

    static tjs_error onTouchMouseClick(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        WindowTouchMouse* self = ncbInstanceAdaptor<WindowTouchMouse>::GetNativeInstance(objthis);
        if (!self || !self->Window)
            return TJS_S_OK;

        const tjs_int x = static_cast<tjs_int>(*param[0]);
        const tjs_int y = static_cast<tjs_int>(*param[1]);

        tTJSVariant args[2] = { tTJSVariant(x), tTJSVariant(y) };
        ttstr eventName(TJS_N("onClick"));
        TVPPostEvent(self->Window, self->Window, eventName, 0, TVP_EPT_IMMEDIATE, 2, args);
        if (iTVPDrawDevice* dev = ResolveWindowDrawDevice(self->Window))
            dev->OnClick(x, y);
        return TJS_S_OK;
    }

    static tjs_error onTouchMouseDblClick(tTJSVariant* result,
                                          tjs_int numparams,
                                          tTJSVariant** param,
                                          iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        WindowTouchMouse* self = ncbInstanceAdaptor<WindowTouchMouse>::GetNativeInstance(objthis);
        if (!self || !self->Window)
            return TJS_S_OK;

        const tjs_int x = static_cast<tjs_int>(*param[0]);
        const tjs_int y = static_cast<tjs_int>(*param[1]);

        tTJSVariant args[2] = { tTJSVariant(x), tTJSVariant(y) };
        ttstr eventName(TJS_N("onDoubleClick"));
        TVPPostEvent(self->Window, self->Window, eventName, 0, TVP_EPT_IMMEDIATE, 2, args);
        if (iTVPDrawDevice* dev = ResolveWindowDrawDevice(self->Window))
            dev->OnDoubleClick(x, y);
        return TJS_S_OK;
    }

private:
    void ReleaseWindow()
    {
        if (Window)
        {
            Window->Release();
            Window = nullptr;
        }
    }

    iTJSDispatch2* Window = nullptr;
    bool Enabled = true;
};

class SystemK2Compat
{
};

class WindowK2Compat
{
public:
    static tjs_error getTouchMouseEnabled(tTJSVariant* result,
                                          tjs_int numparams,
                                          tTJSVariant** param,
                                          iTJSDispatch2* objthis)
    {
        (void)numparams;
        (void)param;
        if (result)
            *result = GetWindowTouchMouseEnabledState(objthis) ? 1 : 0;
        return TJS_S_OK;
    }

    static tjs_error setTouchMouseEnabled(tTJSVariant* result,
                                          tjs_int numparams,
                                          tTJSVariant** param,
                                          iTJSDispatch2* objthis)
    {
        (void)result;
        if (numparams < 1 || !param || !param[0])
            return TJS_E_BADPARAMCOUNT;
        SetWindowTouchMouseEnabledState(objthis, param[0]->operator bool());
        return TJS_S_OK;
    }
};

} // namespace

NCB_REGISTER_SUBCLASS(ModelessOwnerWindow)
{
    NCB_CONSTRUCTOR(());
    NCB_METHOD(finalize);
    NCB_PROPERTY_RO(HWND, getHWND);
    NCB_METHOD_RAW_CALLBACK(show, ModelessOwnerWindow::showCallback, 0);
    NCB_PROPERTY(stayOnTop, getStayOnTop, setStayOnTop);
}

NCB_REGISTER_SUBCLASS(WindowTouchMouse)
{
    NCB_CONSTRUCTOR((tTJSVariant));
    NCB_METHOD(finalize);
    NCB_PROPERTY(enabled, getEnabled, setEnabled);
    NCB_METHOD_RAW_CALLBACK(onTouchMouseMove, WindowTouchMouse::onTouchMouseMove, 0);
    NCB_METHOD_RAW_CALLBACK(onTouchMouseDown, WindowTouchMouse::onTouchMouseDown, 0);
    NCB_METHOD_RAW_CALLBACK(onTouchMouseUp, WindowTouchMouse::onTouchMouseUp, 0);
    NCB_METHOD_RAW_CALLBACK(onTouchMouseClick, WindowTouchMouse::onTouchMouseClick, 0);
    NCB_METHOD_RAW_CALLBACK(onTouchMouseDblClick, WindowTouchMouse::onTouchMouseDblClick, 0);
}

NCB_ATTACH_CLASS(SystemK2Compat, System)
{
    NCB_SUBCLASS(ModelessOwnerWindow, ModelessOwnerWindow);
}

NCB_ATTACH_CLASS(WindowK2Compat, Window)
{
    NCB_SUBCLASS(TouchMouse, WindowTouchMouse);
    NCB_PROPERTY_RAW_CALLBACK(touchMouseEnabled,
                              WindowK2Compat::getTouchMouseEnabled,
                              WindowK2Compat::setTouchMouseEnabled,
                              0);
}
