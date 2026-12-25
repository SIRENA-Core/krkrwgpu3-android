// Test-side replacement for the reference core's TVPGetListAt helper.
//
// Reference tests declare and call:
//   extern void TVPGetListAt(const ttstr&, iTVPStorageLister*);
// This repository keeps the same gateway as the out-of-line member
// tTVPStorageMediaManager::GetListAt defined in
// cpp/core/archive/TVPStorage.cpp. Only that entry point is referenced here;
// the storage manager class body is never laid out or duplicated in test code.
#include "TVPStorage.h"

class tTVPStorageMediaManager
{
public:
    void GetListAt(const ttstr& name, iTVPStorageLister* lister);
};

extern tTVPStorageMediaManager TVPStorageMediaManager;

void TVPGetListAt(const ttstr& name, iTVPStorageLister* lister)
{
    TVPStorageMediaManager.GetListAt(name, lister);
}

#include "TVPScript.h"
#include "tjsNativeBasicDrawDevice.h"
#include "tjsNativeBitmap.h"
#include "tjsNativeClipboard.h"
#include "tjsNativeFont.h"
#include "tjsNativeLayer.h"
#include "tjsNativeNullDrawDevice.h"
#include "tjsNativeRect.h"
#include "tjsNativeScript.h"
#include "tjsNativeStorages.h"
#include "tjsNativeSystem.h"
#include "tjsNativeWaveSoundBuffer.h"
#include "tjsNativeWindow.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

extern tTJS* TVPScriptEngine;

void krPluginTestAllRegistOnce()
{
    static bool indexed = false;
    if (!indexed) {
        ncbAutoRegister::AllRegist();
        indexed = true;
    }
}

namespace
{

void EnsureGlobalClass(iTJSDispatch2* global, const tjs_char* name, iTJSDispatch2* (*factory)())
{
    tTJSVariant existing;
    if (TJS_SUCCEEDED(global->PropGet(TJS_MEMBERMUSTEXIST, name, nullptr, &existing, global)) &&
        existing.Type() == tvtObject)
    {
        return;
    }
    iTJSDispatch2* dsp = factory();
    tTJSVariant val(dsp);
    dsp->Release();
    global->PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP, name, nullptr, &val, global);
}

void EnsureStaticSubclass(iTJSDispatch2* owner, const tjs_char* name, iTJSDispatch2* (*factory)())
{
    tTJSVariant existing;
    if (TJS_SUCCEEDED(owner->PropGet(TJS_MEMBERMUSTEXIST, name, nullptr, &existing, owner)) &&
        existing.Type() == tvtObject)
    {
        return;
    }
    iTJSDispatch2* dsp = factory();
    tTJSVariant val(dsp);
    dsp->Release();
    owner->PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP | TJS_STATICMEMBER, name, nullptr, &val,
                   owner);
}

} // namespace

void krPluginTestEnsureFullEngine()
{
    if (!TVPScriptEngine)
    {
        TVPInitScriptEngine();
    }
    else
    {
        iTJSDispatch2* global = TVPScriptEngine->GetGlobalNoAddRef();
        EnsureGlobalClass(global, TJS_N("Font"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Font();
        });
        {
            // Earlier suites (e.g. motionplayer-dll.cpp) may leave a mock Layer
            // object on global without native Layer methods. Replace it with the
            // real tTJSNC_Layer when setImageSize is missing.
            bool hasRealLayer = false;
            tTJSVariant existingLayer;
            if (TJS_SUCCEEDED(global->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("Layer"), nullptr,
                                              &existingLayer, global)) &&
                existingLayer.Type() == tvtObject && existingLayer.AsObjectNoAddRef())
            {
                tTJSVariant probe;
                if (TJS_SUCCEEDED(existingLayer.AsObjectNoAddRef()->PropGet(
                        TJS_MEMBERMUSTEXIST, TJS_N("setImageSize"), nullptr, &probe,
                        existingLayer.AsObjectNoAddRef())))
                {
                    hasRealLayer = true;
                }
            }
            if (!hasRealLayer)
            {
                iTJSDispatch2* dsp = TVPCreateNativeClass_Layer();
                tTJSVariant val(dsp);
                dsp->Release();
                global->PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP, TJS_N("Layer"), nullptr, &val,
                                global);
            }
        }
        EnsureGlobalClass(global, TJS_N("System"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_System();
        });
        EnsureGlobalClass(global, TJS_N("Storages"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Storages();
        });
        EnsureGlobalClass(global, TJS_N("Clipboard"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Clipboard();
        });
        EnsureGlobalClass(global, TJS_N("Scripts"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Scripts();
        });
        EnsureGlobalClass(global, TJS_N("Rect"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Rect();
        });
        EnsureGlobalClass(global, TJS_N("Bitmap"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Bitmap();
        });
        EnsureGlobalClass(global, TJS_N("WaveSoundBuffer"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_WaveSoundBuffer();
        });
        EnsureGlobalClass(global, TJS_N("Window"), []() -> iTJSDispatch2* {
            return TVPCreateNativeClass_Window();
        });

        tTJSVariant winVar;
        if (TJS_SUCCEEDED(global->PropGet(0, TJS_N("Window"), nullptr, &winVar, global)) &&
            winVar.Type() == tvtObject && winVar.AsObjectNoAddRef())
        {
            iTJSDispatch2* windowClass = winVar.AsObjectNoAddRef();
            EnsureStaticSubclass(windowClass, TJS_N("BasicDrawDevice"), []() -> iTJSDispatch2* {
                return new tTJSNC_BasicDrawDevice();
            });
            EnsureStaticSubclass(windowClass, TJS_N("NullDrawDevice"), []() -> iTJSDispatch2* {
                return new tTJSNC_NullDrawDevice();
            });
        }
    }
    krPluginTestAllRegistOnce();
}
