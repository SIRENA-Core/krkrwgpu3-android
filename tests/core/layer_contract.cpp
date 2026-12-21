#include "tjsCommHead.h"

#include "LayerAccessibility.h"
#include "LayerManager.h"
#include "LayerTreeOwner.h"
#include "SystemControl.h"
#include "TVPScript.h"
#include "TVPSettings.h"
#include "TVPStorage.h"
#include "gl/tvpgl.h"
#include "tjsDictionary.h"
#include "tjsNativeLayer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace
{
class TestLayerTreeOwner final : public iTVPLayerTreeOwner
{
public:
    void RegisterLayerManager(iTVPLayerManager*) override {}
    void UnregisterLayerManager(iTVPLayerManager*) override {}
    void StartBitmapCompletion(iTVPLayerManager*) override {}
    void NotifyBitmapCompleted(iTVPLayerManager*,
                               tjs_int,
                               tjs_int,
                               tTVPBaseTexture*,
                               const tTVPRect&,
                               tTVPLayerType,
                               tjs_int) override
    {
    }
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

void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "LayerContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

class PointerRuntime
{
public:
    PointerRuntime()
    {
        TVPInitTVPGL();
        TVPSetCurrentDirectory(ttstr(TJS_N("file://./")));
        TVPSetCommandLine(TJS_N("renderer"), ttstr(TJS_N("software")));
        TVPProjectDir = ttstr(TJS_N("file://./"));
        systemControl = std::make_unique<tTVPSystemControl>();
        TVPSystemControl = systemControl.get();

        TVPScriptEngine = new tTJS();
        iTJSDispatch2* global = TVPScriptEngine->GetGlobalNoAddRef();
        install(global, TJS_N("Layer"), TVPCreateNativeClass_Layer());

        iTJSDispatch2* host = TJSCreateDictionaryObject();
        tTJSVariant iface(static_cast<tjs_int64>(reinterpret_cast<intptr_t>(&owner)));
        CHECK(TJS_SUCCEEDED(
            host->PropSet(TJS_MEMBERENSURE, TJS_N("layerTreeOwnerInterface"), nullptr, &iface,
                          host)));
        tTJSVariant hostValue(host, host);
        host->Release();
        CHECK(TJS_SUCCEEDED(global->PropSet(TJS_MEMBERENSURE, TJS_N("fakeWindow"), nullptr,
                                            &hostValue, global)));

        run(TJS_N(
            "var clicks = 0, ups = 0, downs = 0, primaryDowns = 0;\n"
            "var revealOnDown = false, releasesCapture = false;\n"
            "class TestPrimary extends Layer {\n"
            "  function TestPrimary(win) { super.Layer(win, null); }\n"
            "  function onMouseDown(x, y, button, flags) {\n"
            "    global.primaryDowns++;\n"
            "    if(global.revealOnDown) {\n"
            "      global.button.visible = true;\n"
            "      releaseCapture();\n"
            "    }\n"
            "  }\n"
            "}\n"
            "var primary = new TestPrimary(fakeWindow);\n"
            "primary.setSize(640, 480); primary.name = 'stage';\n"
            "class TestButton extends Layer {\n"
            "  function TestButton(win, parent) {\n"
            "    super.Layer(win, parent);\n"
            "    setSize(640, 480); hitThreshold = 0; name = 'button';\n"
            "  }\n"
            "  var pressed = false;\n"
            "  function onMouseDown(x, y, button, flags) {\n"
            "    global.downs++; pressed = true;\n"
            "    if(global.releasesCapture) releaseCapture();\n"
            "  }\n"
            "  function onMouseUp(x, y, button, flags) {\n"
            "    global.ups++;\n"
            "    if(pressed) global.clicks++;\n"
            "    pressed = false;\n"
            "  }\n"
            "}\n"
            "var button = new TestButton(fakeWindow, primary);\n"
            "button.visible = false;\n"));

        tTJSVariant value;
        TVPScriptEngine->EvalExpression(TJS_N("primary"), &value);
        tTJSNI_Layer* layer = tTJSNI_Layer::FromVariant(value);
        CHECK(layer != nullptr);
        manager = layer->GetManager();
        CHECK(manager != nullptr);
    }

    ~PointerRuntime()
    {
        if (TVPScriptEngine)
        {
            try
            {
                run(TJS_N("invalidate button; invalidate primary;"));
            }
            catch (...)
            {
            }
            TVPScriptEngine->Release();
            TVPScriptEngine = nullptr;
        }
        TVPSystemControl = nullptr;
        TVPSystemControlAlive = false;
    }

    void run(const tjs_char* script) { TVPScriptEngine->ExecScript(script); }

    tjs_int value(const tjs_char* expression)
    {
        tTJSVariant result;
        TVPScriptEngine->EvalExpression(expression, &result);
        return result.AsInteger();
    }

    void down() { manager->PrimaryMouseDown(300, 200, mbLeft, 0); }
    void clickAndUp()
    {
        manager->PrimaryClick(300, 200);
        manager->PrimaryMouseUp(300, 200, mbLeft, 0);
    }

    tTVPLayerManager* manager = nullptr;

private:
    static void install(iTJSDispatch2* global, const tjs_char* name, tTJSNativeClass* klass)
    {
        tTJSVariant value(klass);
        klass->Release();
        CHECK(TJS_SUCCEEDED(
            global->PropSet(TJS_MEMBERENSURE, name, nullptr, &value, global)));
    }

    TestLayerTreeOwner owner;
    std::unique_ptr<tTVPSystemControl> systemControl;
};
void TestPointerContract()
{
    {
        PointerRuntime runtime;
        std::string json = TVPBuildLayerAccessibilityJson(runtime.manager);
        CHECK(json.find("\"root\":\"n1\"") != std::string::npos);
        CHECK(json.find("\"role\":\"window\"") != std::string::npos);
        CHECK(json.find("\"label\":\"stage\"") != std::string::npos);
        CHECK(json.find("\"label\":\"button\"") != std::string::npos);
        CHECK(json.find("\"parent\":\"n1\"") != std::string::npos);
        CHECK(json.find("\"bounds\":{\"x\":0,\"y\":0,\"width\":640,\"height\":480}") !=
              std::string::npos);
        CHECK(json.find("\"visible\":false") != std::string::npos);
        CHECK(TVPBuildLayerAccessibilityJson(nullptr) == "{\"root\":null,\"nodes\":[]}");

        char small[9];
        std::memset(small, 'x', sizeof(small));
        const size_t needed = krkrwgpu3_layer_accessibility_json(small, sizeof(small));
        CHECK(needed > sizeof(small));
        CHECK(small[sizeof(small) - 1] == '\0');
        CHECK(std::string(small) == "{\"root\":");

        runtime.run(TJS_N("primary.name = 'a\"b\\\\c'; button.name = '';"));
        json = TVPBuildLayerAccessibilityJson(runtime.manager);
        CHECK(json.find("a\\\"b\\\\c") != std::string::npos);
        CHECK(json.find("\"label\":\"\"") != std::string::npos);
    }
    {
        PointerRuntime runtime;
        runtime.run(TJS_N("revealOnDown = true;"));
        runtime.down();
        runtime.clickAndUp();
        CHECK(runtime.value(TJS_N("downs")) == 0);
        CHECK(runtime.value(TJS_N("ups")) == 0);
        CHECK(runtime.value(TJS_N("clicks")) == 0);
        CHECK(runtime.value(TJS_N("primaryDowns")) == 1);

        // The menu must remain interactive on the following complete gesture.
        runtime.down();
        runtime.clickAndUp();
        CHECK(runtime.value(TJS_N("downs")) == 1);
        CHECK(runtime.value(TJS_N("ups")) == 1);
        CHECK(runtime.value(TJS_N("clicks")) == 1);
    }
    {
        PointerRuntime runtime;
        runtime.run(TJS_N("button.visible = true;"));
        runtime.down();
        runtime.clickAndUp();
        CHECK(runtime.value(TJS_N("downs")) == 1);
        CHECK(runtime.value(TJS_N("ups")) == 1);
        CHECK(runtime.value(TJS_N("clicks")) == 1);
    }
    {
        PointerRuntime runtime;
        runtime.run(TJS_N("button.visible = true; releasesCapture = true;"));
        runtime.down();
        runtime.clickAndUp();
        CHECK(runtime.value(TJS_N("downs")) == 1);
        CHECK(runtime.value(TJS_N("ups")) == 1);
        CHECK(runtime.value(TJS_N("clicks")) == 1);
    }
    {
        PointerRuntime runtime;
        runtime.run(TJS_N("button.visible = true;"));
        runtime.down();
        runtime.manager->ReleaseCapture();
        runtime.run(TJS_N("invalidate button; button = void;"));
        runtime.manager->PrimaryClick(300, 200);
        runtime.manager->PrimaryMouseUp(300, 200, mbLeft, 0);
        CHECK(runtime.value(TJS_N("ups")) == 0);
        runtime.run(TJS_N(
            "button = new TestButton(fakeWindow, primary);"
            "button.visible = true;"));
        runtime.down();
        runtime.clickAndUp();
        CHECK(runtime.value(TJS_N("clicks")) == 1);
    }
}
} // namespace

int main()
{
    try
    {
        TestPointerContract();
    }
    catch (const TJS::eTJSScriptError& e)
    {
        std::fprintf(stderr, "LayerContract TJS script error: %s\n",
                     e.GetMessage().AsStdString().c_str());
        if (e.GetTrace().GetLen())
            std::fprintf(stderr, "%s\n", e.GetTrace().AsStdString().c_str());
        return 2;
    }
    catch (const TJS::eTJS& e)
    {
        std::fprintf(stderr, "LayerContract TJS error: %s\n", e.GetMessage().AsStdString().c_str());
        return 2;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "LayerContract error: %s\n", e.what());
        return 2;
    }

    std::printf("LayerContract passed\n");
    return 0;
}
