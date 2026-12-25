#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "ncb_test_support.h"
#include "ncbind.hpp"

extern tTJS *TVPScriptEngine;

namespace {
struct ReleaseDispatch {
    void operator()(iTJSDispatch2 *object) const { object->Release(); }
};
using DispatchOwner = std::unique_ptr<iTJSDispatch2, ReleaseDispatch>;

DispatchOwner CreateTextRender()
{
    if (!TVPScriptEngine)
        TVPScriptEngine = new tTJS();
    static bool loaded = false;
    if (!loaded)
    {
        krPluginTestAllRegistOnce();
        REQUIRE(ncbAutoRegister::LoadModule(TJS_N("textrender.dll")));
        loaded = true;
    }
    auto *global = TVPScriptEngine->GetGlobalNoAddRef();
    tTJSVariant cls;
    REQUIRE(global->PropGet(0, TJS_N("TextRenderBase"), nullptr, &cls, global) == TJS_S_OK);
    iTJSDispatch2 *instance = nullptr;
    REQUIRE(cls.AsObjectNoAddRef()->CreateNew(0, nullptr, nullptr, &instance, 0, nullptr, global) ==
            TJS_S_OK);
    REQUIRE(instance != nullptr);
    return DispatchOwner(instance);
}

ttstr RenderText(iTJSDispatch2 *render, const ttstr &input)
{
    tTJSVariant text(input);
    tTJSVariant *args[] = {&text};
    tTJSVariant result;
    REQUIRE(render->FuncCall(0, TJS_N("render"), nullptr, &result, 1, args, render) == TJS_S_OK);
    REQUIRE(render->FuncCall(0, TJS_N("done"), nullptr, nullptr, 0, nullptr, render) == TJS_S_OK);
    tTJSVariant rendered;
    REQUIRE(render->PropGet(0, TJS_N("renderText"), nullptr, &rendered, render) == TJS_S_OK);
    return ttstr(rendered);
}
} // namespace

TEST_CASE("TextRender renders multibyte character after backslash literally",
          "[textrender]")
{
    auto render = CreateTextRender();
    REQUIRE(RenderText(render.get(), ttstr(TJS_N("「砾川，\\拼音LiChuan」"))) ==
            ttstr(TJS_N("「砾川，拼音LiChuan」")));
}

TEST_CASE("TextRender skips ruby annotation brackets across UTF-8 text",
          "[textrender]")
{
    auto render = CreateTextRender();
    REQUIRE(RenderText(render.get(), ttstr(TJS_N("二[ふたり]人"))) ==
            ttstr(TJS_N("二人")));
}
