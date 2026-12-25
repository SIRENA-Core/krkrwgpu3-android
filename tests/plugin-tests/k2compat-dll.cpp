#include <catch2/catch_test_macros.hpp>

#include "DrawDeviceD3D/DrawDeviceD3D.h"
#include "SystemControl.h"
#include "TVPScript.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <memory>
#include <string>

extern tTJS* TVPScriptEngine;

namespace
{

void EnsureEngine()
{
    krPluginTestEnsureFullEngine();
}

tTJSVariant EvalTjs(const char* expr)
{
    tTJSVariant res;
    TVPExecuteExpression(ttstr(expr), &res);
    return res;
}

} // namespace

TEST_CASE("NullDrawDevice, getLangName, k2compat, DrawDeviceD2D, SteamDrawDevice, motionplayer_nod3d",
          "[k2compat][compat-devices]")
{
    EnsureEngine();

    // 1. Window.NullDrawDevice
    {
        tTJSVariant iface = EvalTjs("(function(){ var d = new Window.NullDrawDevice(); d.recreate(); var p = d.interface; invalidate d; return p; })()");
        REQUIRE(iface.AsInteger() != 0);
    }

    // 2. getLangName.dll
    (void)ncbAutoRegister::LoadModule(TJS_N("getLangName.dll"));
    {
        tTJSVariant uiLang = EvalTjs("System.getCurrentUILangName()");
        tTJSVariant locName = EvalTjs("System.getCurrentLocaleName()");
        REQUIRE(uiLang.Type() == tvtString);
        REQUIRE(locName.Type() == tvtString);
        REQUIRE_FALSE(ttstr(uiLang).IsEmpty());
        REQUIRE_FALSE(ttstr(locName).IsEmpty());
    }

    // 3. k2compat.dll
    (void)ncbAutoRegister::LoadModule(TJS_N("k2compat.dll"));
    {
        std::unique_ptr<tTVPSystemControl> ownSystemControl;
        tTVPSystemControl* savedSystemControl = TVPSystemControl;
        bool savedSystemControlAlive = TVPSystemControlAlive;
        if (!TVPSystemControl)
        {
            ownSystemControl = std::make_unique<tTVPSystemControl>();
            TVPSystemControl = ownSystemControl.get();
        }
        tTJSVariant ok = EvalTjs(R"tjs(
            (function() {
                var owner = new System.ModelessOwnerWindow();
                owner.stayOnTop = true;
                var top = owner.stayOnTop;
                owner.show(true);
                owner.show(false);
                owner.show();
                var fakeWin = %[
                    clicked : false,
                    onClick : function(x, y) { this.clicked = (x == 12 && y == 34); }
                ];
                var tm = new Window.TouchMouse(fakeWin);
                tm.enabled = true;
                tm.onTouchMouseClick(12, 34);
                var en = tm.enabled;
                tm.finalize();
                owner.finalize();
                return top && en && fakeWin.clicked;
            })()
        )tjs");
        TVPSystemControl = savedSystemControl;
        TVPSystemControlAlive = savedSystemControlAlive;
        REQUIRE(ok.operator bool());
    }

    // 4. DrawDeviceD2D blank & present
    (void)ncbAutoRegister::LoadModule(TJS_N("DrawDeviceD2D.dll"));
    {
        tTJSVariant ok = EvalTjs(R"tjs(
            (function() {
                var d = new DrawDeviceD2D(640, 480);
                d.blank = true;
                var b = d.blank;
                var p = d.present;
                d.finalize();
                return b && (p !== void);
            })()
        )tjs");
        REQUIRE(ok.operator bool());
    }

    // 5. SteamDrawDevice.dll (DualDrawDevice_2 / DualDrawDevice_Z)
    (void)ncbAutoRegister::LoadModule(TJS_N("SteamDrawDevice.dll"));
    {
        tTJSVariant ok = EvalTjs(R"tjs(
            (function() {
                var d2 = new DualDrawDevice_2();
                var dz = new DualDrawDevice_Z();
                var i2 = d2.interface;
                var iz = dz.interface;
                d2.recreate();
                dz.recreate();
                d2.finalize();
                dz.finalize();
                return i2 != 0 && iz != 0;
            })()
        )tjs");
        REQUIRE(ok.operator bool());
    }

    // 6. motionplayer_nod3d.dll alias
    (void)ncbAutoRegister::LoadModule(TJS_N("motionplayer_nod3d.dll"));
    {
        tTJSVariant hasMotion = EvalTjs("typeof global.Motion != 'undefined'");
        REQUIRE(hasMotion.operator bool());
    }
}
