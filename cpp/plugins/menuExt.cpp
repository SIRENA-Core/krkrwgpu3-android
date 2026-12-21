/**
 * 移植自 AetherKiri 项目 cpp/plugins/menuExt.cpp
 * 移植日期: 2026-09-02
 *
 * 与原版差异:
 *   - include 适配 krkrwgpu3: "ncbind.hpp" -> "ncbind/ncbind.hpp";
 *     "tp_stub.h" 依赖已由 ncbind 传递引入
 *   - TJS_W(...) 全部替换为 TJS_N(...)（本项目窄字符构建, tjs_char=char, 内部 UTF-8）
 */

#include "ncbind/ncbind.hpp"

// ----------------------------------------------------------------------------
// menu.dll Dummy Registration
// Prevents Plugins.link("menu.dll") from invoking standard fallback/mock behavior
// ----------------------------------------------------------------------------
static void menu_dll_stub() {}

#define NCB_MODULE_NAME TJS_N("menu.dll")
NCB_PRE_REGIST_CALLBACK(menu_dll_stub);

// ----------------------------------------------------------------------------
// MenuItem Additions
// Provides static shortcut parsers and a dummy HMENU for legacy scripts
// ----------------------------------------------------------------------------
class MenuItemExt {
public:
    static tjs_error textToKeycode(tTJSVariant *result, tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *objthis) {
        if (result) *result = 0;
        return TJS_S_OK;
    }

    static tjs_error keycodeToText(tTJSVariant *result, tjs_int numparams, tTJSVariant **param, iTJSDispatch2 *objthis) {
        if (result) *result = ttstr();
        return TJS_S_OK;
    }

    tTJSVariant getHMENU() const {
        return tTJSVariant(0);
    }

    void setHMENU(tTJSVariant v) {}
};

NCB_GET_INSTANCE_HOOK(MenuItemExt) {
    NCB_GET_INSTANCE_HOOK_CLASS(){}
    ~NCB_GET_INSTANCE_HOOK_CLASS(){}
    NCB_INSTANCE_GETTER(objthis) {
        ClassT *obj = GetNativeInstance(objthis);
        if(!obj) {
            SetNativeInstance(objthis, (obj = new ClassT()));
        }
        return obj;
    }
};

NCB_ATTACH_CLASS_WITH_HOOK(MenuItemExt, MenuItem) {
    NCB_METHOD_RAW_CALLBACK(textToKeycode, MenuItemExt::textToKeycode, 0);
    NCB_METHOD_RAW_CALLBACK(keycodeToText, MenuItemExt::keycodeToText, 0);
    NCB_PROPERTY(HMENU, getHMENU, setHMENU);
}

// ----------------------------------------------------------------------------
// Window Additions
// Adds the 'menu' property to Window to persist references to root MenuItems.
// ----------------------------------------------------------------------------
class WindowMenuExt {
    iTJSDispatch2 *self;
    tTJSVariant menuVar;

public:
    WindowMenuExt(iTJSDispatch2 *obj) : self(obj) {}

    tTJSVariant getMenu() const {
        return menuVar;
    }

    void setMenu(tTJSVariant v) {
        menuVar = v;
    }
};

NCB_GET_INSTANCE_HOOK(WindowMenuExt) {
    NCB_GET_INSTANCE_HOOK_CLASS(){}
    ~NCB_GET_INSTANCE_HOOK_CLASS(){}
    NCB_INSTANCE_GETTER(objthis) {
        ClassT *obj = GetNativeInstance(objthis);
        if(!obj) {
            SetNativeInstance(objthis, (obj = new ClassT(objthis)));
        }
        return obj;
    }
};

NCB_ATTACH_CLASS_WITH_HOOK(WindowMenuExt, Window) {
    NCB_PROPERTY(menu, getMenu, setMenu);
}
