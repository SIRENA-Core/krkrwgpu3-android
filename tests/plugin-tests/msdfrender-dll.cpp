#include <catch2/catch_test_macros.hpp>

#include "LayerTreeOwner.h"
#include "SystemControl.h"
#include "TVPScript.h"
#include "TVPSettings.h"
#include "gl/tvpgl.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <memory>

extern tTJS* TVPScriptEngine;

namespace
{

class HeadlessLayerTreeOwner final : public iTVPLayerTreeOwner
{
public:
    void RegisterLayerManager(iTVPLayerManager*) override {}
    void UnregisterLayerManager(iTVPLayerManager*) override {}
    void StartBitmapCompletion(iTVPLayerManager*) override {}
    void NotifyBitmapCompleted(iTVPLayerManager*, tjs_int, tjs_int, tTVPBaseTexture*,
                               const tTVPRect&, tTVPLayerType, tjs_int) override {}
    void EndBitmapCompletion(iTVPLayerManager*) override {}
    void SetMouseCursor(iTVPLayerManager*, tjs_int) override {}
    void GetCursorPos(iTVPLayerManager*, tjs_int& x, tjs_int& y) override
    {
        x = 0;
        y = 0;
    }
    void SetCursorPos(iTVPLayerManager*, tjs_int, tjs_int) override {}
    void ReleaseMouseCapture(iTVPLayerManager*) override {}
    void SetHint(iTVPLayerManager*, iTJSDispatch2*, const ttstr&) override {}
    void NotifyLayerResize(iTVPLayerManager*) override {}
    void NotifyLayerImageChange(iTVPLayerManager*) override {}
    void SetAttentionPoint(iTVPLayerManager*, tTJSNI_BaseLayer*, tjs_int, tjs_int) override {}
    void DisableAttentionPoint(iTVPLayerManager*) override {}
    void SetImeMode(iTVPLayerManager*, tjs_int) override {}
    void ResetImeMode(iTVPLayerManager*) override {}
    iTJSDispatch2* GetOwnerNoAddRef() const override { return nullptr; }
};

struct ScopedHeadlessLayerHost
{
    HeadlessLayerTreeOwner owner;
    std::unique_ptr<tTVPSystemControl> ownSystemControl;
    tTVPSystemControl* savedSystemControl = nullptr;
    bool savedSystemControlAlive = false;

    ScopedHeadlessLayerHost()
    {
        TVPInitTVPGL();
        TVPSetCommandLine(TJS_N("renderer"), ttstr(TJS_N("software")));
        savedSystemControl = TVPSystemControl;
        savedSystemControlAlive = TVPSystemControlAlive;
        if (!TVPSystemControl)
        {
            ownSystemControl = std::make_unique<tTVPSystemControl>();
            TVPSystemControl = ownSystemControl.get();
        }

        iTJSDispatch2* global = TVPScriptEngine->GetGlobalNoAddRef();
        iTJSDispatch2* host = TJSCreateDictionaryObject();
        tTJSVariant iface(static_cast<tjs_int64>(reinterpret_cast<intptr_t>(&owner)));
        REQUIRE(TJS_SUCCEEDED(host->PropSet(TJS_MEMBERENSURE, TJS_N("layerTreeOwnerInterface"),
                                            nullptr, &iface, host)));
        tTJSVariant hostVal(host, host);
        host->Release();
        REQUIRE(TJS_SUCCEEDED(
            global->PropSet(TJS_MEMBERENSURE, TJS_N("__msdfFakeWin"), nullptr, &hostVal, global)));
    }

    ~ScopedHeadlessLayerHost()
    {
        if (TVPScriptEngine)
        {
            iTJSDispatch2* global = TVPScriptEngine->GetGlobalNoAddRef();
            if (global)
                (void)global->DeleteMember(0, TJS_N("__msdfFakeWin"), nullptr, global);
        }
        TVPSystemControl = savedSystemControl;
        TVPSystemControlAlive = savedSystemControlAlive;
    }
};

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

TEST_CASE("msdfrender.dll provides makeColorTable, copyGlyphByColorTable, and getAscentHeight",
          "[msdfrender]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("msdfrender.dll"));
    ScopedHeadlessLayerHost host;

    tTJSVariant ok = EvalTjs(R"tjs(
        (function() {
            var arr = [];
            for (var i = 0; i < 256; i++)
                arr[i] = (0xff << 24) | (i << 16) | ((255 - i) << 8) | 0x42;
            var table = Scripts.makeColorTable(arr);
            if (table.length != 1028)
                return false;

            var lay = new Layer(__msdfFakeWin, null);
            lay.setImageSize(8, 8);
            lay.setSize(8, 8);
            lay.font.height = 24;
            var ascent = lay.getAscentHeight();
            if (ascent <= 0)
            {
                invalidate lay;
                return false;
            }

            // 2x2 glyph alpha map: [0, 128, 255, 64]
            var glyph = <% 00 80 ff 40 %>;
            lay.copyGlyphByColorTable(table, 2, 3, 2, 2, glyph);
            var p0 = lay.getMainPixel(2, 3);
            var p1 = lay.getMainPixel(3, 3);
            var p2 = lay.getMainPixel(2, 4);
            var p3 = lay.getMainPixel(3, 4);

            invalidate lay;
            return (p0 & 0xffffff) == 0x00ff42 &&
                   (p1 & 0xffffff) == 0x807f42 &&
                   (p2 & 0xffffff) == 0xff0042 &&
                   (p3 & 0xffffff) == 0x40bf42;
        })()
    )tjs");
    REQUIRE(ok.operator bool());
}
