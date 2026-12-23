#include <catch2/catch_test_macros.hpp>

#include "tjsCommHead.h"

#include "LayerBitmap.h"
#include "LayerTreeOwner.h"
#include "SystemControl.h"
#include "TVPScript.h"
#include "TVPSettings.h"
#include "TVPStorage.h"
#include "gl/tvpgl.h"
#include "ncbind.hpp"
#include "ncb_test_support.h"
#include "tjsNativeLayer.h"

#include <memory>
#include <vector>

extern tTJS *TVPScriptEngine;

namespace {

class TestLayerTreeOwner final : public iTVPLayerTreeOwner {
public:
    void RegisterLayerManager(iTVPLayerManager *) override {}
    void UnregisterLayerManager(iTVPLayerManager *) override {}
    void StartBitmapCompletion(iTVPLayerManager *) override {}
    void NotifyBitmapCompleted(iTVPLayerManager *, tjs_int, tjs_int,
                               tTVPBaseTexture *, const tTVPRect &,
                               tTVPLayerType, tjs_int) override {}
    void EndBitmapCompletion(iTVPLayerManager *) override {}
    void SetMouseCursor(iTVPLayerManager *, tjs_int) override {}
    void GetCursorPos(iTVPLayerManager *, tjs_int &x, tjs_int &y) override {
        x = 0;
        y = 0;
    }
    void SetCursorPos(iTVPLayerManager *, tjs_int, tjs_int) override {}
    void ReleaseMouseCapture(iTVPLayerManager *) override {}
    void SetHint(iTVPLayerManager *, iTJSDispatch2 *, const ttstr &) override {}
    void NotifyLayerResize(iTVPLayerManager *) override {}
    void NotifyLayerImageChange(iTVPLayerManager *) override {}
    void SetAttentionPoint(iTVPLayerManager *, tTJSNI_BaseLayer *, tjs_int,
                           tjs_int) override {}
    void DisableAttentionPoint(iTVPLayerManager *) override {}
    void SetImeMode(iTVPLayerManager *, tjs_int) override {}
    void ResetImeMode(iTVPLayerManager *) override {}
    iTJSDispatch2 *GetOwnerNoAddRef() const override { return nullptr; }
};

struct LayerExAlphaRuntime {
    TestLayerTreeOwner owner;
    std::unique_ptr<tTVPSystemControl> systemControl;
    tTJS *savedEngine;
    tTVPSystemControl *savedSystemControl;
    bool savedSystemControlAlive;
    ttstr savedProjectDir;
    tTJS *engine = nullptr;

    LayerExAlphaRuntime()
      : savedEngine(TVPScriptEngine),
        savedSystemControl(TVPSystemControl),
        savedSystemControlAlive(TVPSystemControlAlive),
        savedProjectDir(TVPProjectDir) {
        TVPInitTVPGL();
        TVPSetCurrentDirectory(ttstr(TJS_N("file://./")));
        TVPSetCommandLine(TJS_N("renderer"), ttstr(TJS_N("software")));
        TVPProjectDir = ttstr(TJS_N("file://./"));
        systemControl = std::make_unique<tTVPSystemControl>();
        TVPSystemControl = systemControl.get();

        engine = new tTJS();
        TVPScriptEngine = engine;
        iTJSDispatch2 *global = engine->GetGlobalNoAddRef();
        installLayerClass(global);

        iTJSDispatch2 *host = TJSCreateDictionaryObject();
        tTJSVariant iface(
            static_cast<tjs_int64>(reinterpret_cast<intptr_t>(&owner)));
        REQUIRE(TJS_SUCCEEDED(host->PropSet(
            TJS_MEMBERENSURE, TJS_N("layerTreeOwnerInterface"), nullptr,
            &iface, host)));
        tTJSVariant hostValue(host, host);
        host->Release();
        REQUIRE(TJS_SUCCEEDED(global->PropSet(
            TJS_MEMBERENSURE, TJS_N("fakeWindow"), nullptr, &hostValue,
            global)));

        krPluginTestAllRegistOnce();
        REQUIRE(ncbAutoRegister::LoadModule(TJS_N("layerExAlpha.dll")));

        engine->ExecScript(TJS_N(
            "class TestPrimary extends Layer {\n"
            "  function TestPrimary(win) { super.Layer(win, null); }\n"
            "}\n"
            "class TestChild extends Layer {\n"
            "  function TestChild(win, parent) { super.Layer(win, parent); }\n"
            "}\n"
            "var primary = new TestPrimary(fakeWindow);\n"
            "primary.setSize(8, 8);\n"
            "var dst = new TestChild(fakeWindow, primary);\n"
            "var src = new TestChild(fakeWindow, primary);\n"));
        prepareLayer(TJS_N("dst"), 4, 4);
        prepareLayer(TJS_N("src"), 4, 4);
    }

    ~LayerExAlphaRuntime() {
        if(engine) {
            engine->Release();
            engine = nullptr;
        }
        TVPScriptEngine = savedEngine;
        TVPSystemControl = savedSystemControl;
        TVPSystemControlAlive = savedSystemControlAlive;
        TVPProjectDir = savedProjectDir;
    }

    LayerExAlphaRuntime(const LayerExAlphaRuntime &) = delete;
    LayerExAlphaRuntime &operator=(const LayerExAlphaRuntime &) = delete;

    static void installLayerClass(iTJSDispatch2 *global) {
        tTJSNativeClass *klass = TVPCreateNativeClass_Layer();
        tTJSVariant value(klass);
        klass->Release();
        REQUIRE(value.Type() == tvtObject);
        REQUIRE(TJS_SUCCEEDED(global->PropSet(
            TJS_MEMBERENSURE, TJS_N("Layer"), nullptr, &value, global)));
    }

    tTJSNI_Layer *layer(const tjs_char *name) {
        tTJSVariant value;
        engine->EvalExpression(name, &value);
        tTJSNI_Layer *native = tTJSNI_Layer::FromVariant(value);
        REQUIRE(native != nullptr);
        return native;
    }

    void call(const tjs_char *targetExpression, const tjs_char *methodName,
              std::vector<tTJSVariant> args = {}) {
        tTJSVariant target;
        engine->EvalExpression(targetExpression, &target);
        iTJSDispatch2 *object = target.AsObjectNoAddRef();
        REQUIRE(object != nullptr);
        std::vector<tTJSVariant *> params;
        params.reserve(args.size());
        for(auto &arg : args)
            params.push_back(&arg);
        tTJSVariant result;
        const tjs_error hr =
            object->FuncCall(0, methodName, nullptr, &result,
                             static_cast<tjs_int>(params.size()),
                             params.empty() ? nullptr : params.data(),
                             object);
        REQUIRE(hr == TJS_S_OK);
    }

    tTJSVariant layerVariant(const tjs_char *name) {
        tTJSVariant value;
        engine->EvalExpression(name, &value);
        return value;
    }

    void prepareLayer(const tjs_char *name, tjs_uint width, tjs_uint height) {
        tTJSNI_Layer *target = layer(name);
        target->SetSize(width, height);
        target->SetHasImage(true);
        target->SetImageSize(width, height);
    }

    static void writePixels(tTJSNI_Layer *target, tjs_int width,
                            tjs_int height,
                            const std::vector<tjs_uint32> &pixels) {
        tTVPBaseTexture *image = target->GetMainImage();
        REQUIRE(image != nullptr);
        REQUIRE(width <= static_cast<tjs_int>(image->GetWidth()));
        REQUIRE(height <= static_cast<tjs_int>(image->GetHeight()));
        REQUIRE(pixels.size() ==
                static_cast<size_t>(width) * static_cast<size_t>(height));
        for(tjs_int y = 0; y < height; ++y) {
            auto *row = static_cast<tjs_uint32 *>(
                image->GetScanLineForWrite(static_cast<tjs_uint>(y)));
            REQUIRE(row != nullptr);
            for(tjs_int x = 0; x < width; ++x)
                row[x] = pixels[static_cast<size_t>(y) * width + x];
        }
    }

    static std::vector<tjs_uint32> readPixels(tTJSNI_Layer *source,
                                              tjs_int width, tjs_int height) {
        tTVPBaseTexture *image = source->GetMainImage();
        REQUIRE(image != nullptr);
        REQUIRE(width <= static_cast<tjs_int>(image->GetWidth()));
        REQUIRE(height <= static_cast<tjs_int>(image->GetHeight()));
        std::vector<tjs_uint32> pixels(
            static_cast<size_t>(width) * static_cast<size_t>(height));
        for(tjs_int y = 0; y < height; ++y) {
            const auto *row = static_cast<const tjs_uint32 *>(
                image->GetScanLine(static_cast<tjs_uint>(y)));
            REQUIRE(row != nullptr);
            for(tjs_int x = 0; x < width; ++x)
                pixels[static_cast<size_t>(y) * width + x] = row[x];
        }
        return pixels;
    }

    void resetSource(const std::vector<tjs_uint32> &pixels) {
        writePixels(layer(TJS_N("src")), 2, 2, pixels);
    }

    static std::vector<tjs_uint32> fillPixels(tjs_uint32 value) {
        return std::vector<tjs_uint32>(16, value);
    }
};

} // namespace

TEST_CASE("layerExAlpha compat plugin masks and adjusts Layer alpha",
          "[layerExAlpha]") {
    LayerExAlphaRuntime runtime;
    tTJSNI_Layer *dstLayer = runtime.layer(TJS_N("dst"));
    tTJSNI_Layer *srcLayer = runtime.layer(TJS_N("src"));

    // MaskRect mode 3 multiply keeps RGB and respects clipping
    {
        runtime.resetSource({0x80ABCDEFu, 0x40000000u, 0xFF000000u,
                             0x00FFFFFFu});
        LayerExAlphaRuntime::writePixels(dstLayer, 4, 4,
                                         LayerExAlphaRuntime::fillPixels(
                                             0x11223344u));
        tTJSVariant srcVariant = runtime.layerVariant(TJS_N("src"));
        runtime.call(TJS_N("dst"), TJS_N("MaskRect"),
                     {tTJSVariant(1), tTJSVariant(1), srcVariant,
                      tTJSVariant(0), tTJSVariant(0), tTJSVariant(2),
                      tTJSVariant(2), tTJSVariant(3)});
        auto pixels = LayerExAlphaRuntime::readPixels(dstLayer, 4, 4);
        REQUIRE(pixels[0] == 0x11223344u);
        REQUIRE(pixels[1] == 0x11223344u);
        REQUIRE(pixels[4] == 0x11223344u);
        REQUIRE(pixels[5] == 0x08223344u); // 0x11 * 0x80 / 255
        REQUIRE(pixels[6] == 0x04223344u); // 0x11 * 0x40 / 255
        REQUIRE(pixels[9] == 0x11223344u); // 0x11 * 0xFF / 255
        REQUIRE(pixels[10] == 0x00223344u);
        REQUIRE(pixels[15] == 0x11223344u);
    }

    // mode 0..2 semantics
    runtime.resetSource({0x64000000u, 0xC8000000u, 0x1E000000u,
                         0xFF000000u});
    const std::vector<tjs_uint32> baseDst{
        0xC8112233u, 0x32112233u, 0x64112233u, 0xFF112233u};
    const std::vector<tjs_uint32> expectedAlphas[3]{
        {100, 200, 30, 255},
        {255, 250, 130, 255},
        {100, 0, 70, 0},
    };
    for(int mode = 0; mode < 3; ++mode) {
        LayerExAlphaRuntime::writePixels(dstLayer, 2, 2, baseDst);
        tTJSVariant srcVariant = runtime.layerVariant(TJS_N("src"));
        runtime.call(TJS_N("dst"), TJS_N("MaskRect"),
                     {tTJSVariant(0), tTJSVariant(0), srcVariant,
                      tTJSVariant(0), tTJSVariant(0), tTJSVariant(2),
                      tTJSVariant(2), tTJSVariant(mode)});
        auto pixels = LayerExAlphaRuntime::readPixels(dstLayer, 2, 2);
        for(size_t i = 0; i < pixels.size(); ++i) {
            REQUIRE(pixels[i] ==
                    ((static_cast<tjs_uint32>(expectedAlphas[mode][i]) << 24) |
                     0x00112233u));
        }
    }

    // clipping on both destination and source edges
    runtime.resetSource({0x0A000000u, 0x14000000u, 0x1E000000u,
                         0x28000000u});
    LayerExAlphaRuntime::writePixels(dstLayer, 4, 4,
                                     LayerExAlphaRuntime::fillPixels(
                                         0x32112233u));
    {
        tTJSVariant srcVariant = runtime.layerVariant(TJS_N("src"));
        runtime.call(TJS_N("dst"), TJS_N("MaskRect"),
                     {tTJSVariant(-1), tTJSVariant(-1), srcVariant,
                      tTJSVariant(0), tTJSVariant(0), tTJSVariant(2),
                      tTJSVariant(2), tTJSVariant(0)});
        auto pixels = LayerExAlphaRuntime::readPixels(dstLayer, 4, 4);
        REQUIRE(pixels[0] == 0x28112233u);
        REQUIRE(pixels[1] == 0x32112233u);
        REQUIRE(pixels[4] == 0x32112233u);
        REQUIRE(pixels[5] == 0x32112233u);
    }
    {
        LayerExAlphaRuntime::writePixels(dstLayer, 4, 4,
                                         LayerExAlphaRuntime::fillPixels(
                                             0x32112233u));
        LayerExAlphaRuntime::writePixels(
            srcLayer, 4, 4,
            {0x01000000u, 0x02000000u, 0x03000000u, 0x04000000u,
             0x05000000u, 0x28000000u, 0x07000000u, 0x08000000u,
             0x09000000u, 0x0A000000u, 0x0B000000u, 0x0C000000u,
             0x0D000000u, 0x0E000000u, 0x0F000000u, 0x10000000u});
        tTJSVariant srcVariant = runtime.layerVariant(TJS_N("src"));
        runtime.call(TJS_N("dst"), TJS_N("MaskRect"),
                     {tTJSVariant(0), tTJSVariant(0), srcVariant,
                      tTJSVariant(1), tTJSVariant(1), tTJSVariant(3),
                      tTJSVariant(3), tTJSVariant(0)});
        auto pixels = LayerExAlphaRuntime::readPixels(dstLayer, 4, 4);
        const tjs_uint32 expected[16] = {
            0x28112233u, 0x07112233u, 0x08112233u, 0x32112233u,
            0x0A112233u, 0x0B112233u, 0x0C112233u, 0x32112233u,
            0x0E112233u, 0x0F112233u, 0x10112233u, 0x32112233u,
            0x32112233u, 0x32112233u, 0x32112233u, 0x32112233u};
        REQUIRE(pixels ==
                std::vector<tjs_uint32>(expected, expected + 16));
    }

    // turnAlpha / turnAlpha2 / turnAlpha3 / turnOutline semantics
    const std::vector<tjs_uint32> transformInput{
        0x11223344u, 0x00AABBCCu, 0xFFAABBCCu, 0x80FFFFFFu};
    const std::vector<tjs_uint32> expectedTransforms[]{
        {0xEE000000u, 0xFF000000u, 0x00000000u, 0x7F000000u},
        {0xEE223344u, 0xFFAABBCCu, 0x00AABBCCu, 0x7FFFFFFFu},
        {0xEE223344u, 0x00AABBCCu, 0x00AABBCCu, 0x7FFFFFFFu},
        {0x11000000u, 0x00000000u, 0x00000000u, 0x80000000u},
    };
    const tjs_char *transformMethods[] = {TJS_N("turnAlpha"),
                                          TJS_N("turnAlpha2"),
                                          TJS_N("turnAlpha3"),
                                          TJS_N("turnOutline")};
    for(size_t i = 0; i < 4; ++i) {
        LayerExAlphaRuntime::writePixels(dstLayer, 4, 1, transformInput);
        runtime.call(TJS_N("dst"), transformMethods[i]);
        REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 4, 1) ==
                expectedTransforms[i]);
    }

    // AlphaColorRect overwrites listed channels and keeps -1 channels
    LayerExAlphaRuntime::writePixels(
        dstLayer, 2, 1, {0x11223344u, 0xFFAABBCCu});
    runtime.call(TJS_N("dst"), TJS_N("AlphaColorRect"),
                 {tTJSVariant(0x80), tTJSVariant(-1), tTJSVariant(0x40)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 2, 1) ==
            std::vector<tjs_uint32>{0x11803340u, 0xFF80BB40u});

    // AlphaAdd clamp/keep-zero behavior
    LayerExAlphaRuntime::writePixels(
        dstLayer, 4, 1,
        {0x00223344u, 0x64223344u, 0xFA223344u, 0xFF223344u});
    runtime.call(TJS_N("dst"), TJS_N("AlphaAdd"), {tTJSVariant(10)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 4, 1) ==
            std::vector<tjs_uint32>{0x0A223344u, 0x6E223344u,
                                    0xFF223344u, 0xFF223344u});
    LayerExAlphaRuntime::writePixels(
        dstLayer, 4, 1,
        {0x00223344u, 0x64223344u, 0xFA223344u, 0xFF223344u});
    runtime.call(TJS_N("dst"), TJS_N("AlphaAdd"),
                 {tTJSVariant(10), tTJSVariant(1)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 4, 1) ==
            std::vector<tjs_uint32>{0x00223344u, 0x6E223344u,
                                    0xFF223344u, 0xFF223344u});
    LayerExAlphaRuntime::writePixels(
        dstLayer, 4, 1,
        {0x00223344u, 0x64223344u, 0xFA223344u, 0xFF223344u});
    runtime.call(TJS_N("dst"), TJS_N("AlphaAdd"), {tTJSVariant(-20)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 4, 1) ==
            std::vector<tjs_uint32>{0x00223344u, 0x50223344u,
                                    0xE6223344u, 0xEB223344u});

    // AlphaAdd2 applies the post-clamp threshold
    LayerExAlphaRuntime::writePixels(
        dstLayer, 4, 1,
        {0x32223344u, 0x63223344u, 0xFA223344u, 0xFF223344u});
    runtime.call(TJS_N("dst"), TJS_N("AlphaAdd2"),
                 {tTJSVariant(50), tTJSVariant(100)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 4, 1) ==
            std::vector<tjs_uint32>{0x64223344u, 0x95223344u,
                                    0xFF223344u, 0xFF223344u});

    // ColorAlphaAdd raises RGB toward targets while reducing alpha
    LayerExAlphaRuntime::writePixels(
        dstLayer, 2, 1, {0xC8BE8C0Au, 0x0A0A0A0Au});
    runtime.call(TJS_N("dst"), TJS_N("ColorAlphaAdd"),
                 {tTJSVariant(200), tTJSVariant(150), tTJSVariant(100),
                  tTJSVariant(20)});
    REQUIRE(LayerExAlphaRuntime::readPixels(dstLayer, 2, 1) ==
            std::vector<tjs_uint32>{0xB4C8961Eu, 0x001E1E1Eu});
}
