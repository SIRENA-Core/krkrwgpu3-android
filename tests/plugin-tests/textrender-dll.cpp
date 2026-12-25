#include <catch2/catch_test_macros.hpp>

#include "LayerBitmap.h"
#include "TVPFont.h"
#include "TVPScript.h"
#include "TVPStorage.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <initializer_list>
#include <memory>
#include <vector>

extern tTJS *TVPScriptEngine;

namespace {

struct ReleaseDispatch {
    void operator()(iTJSDispatch2 *object) const { object->Release(); }
};
using DispatchOwner = std::unique_ptr<iTJSDispatch2, ReleaseDispatch>;

DispatchOwner CreateTextRender() {
    static bool loaded = false;
    if (!TVPScriptEngine)
        TVPScriptEngine = new tTJS();
    if (!loaded) {
        TVPNativeProjectDir = ttstr(KR_SOURCE_DIR) + TJS_N("/Res/");
        TVPProjectDir = ttstr(TJS_N("file://")) + TVPNativeProjectDir;
        TVPInitFontNames();
        krPluginTestAllRegistOnce();
        REQUIRE(ncbAutoRegister::LoadModule(TJS_N("textrender.dll")));
        loaded = true;
    }
    auto *global = TVPScriptEngine->GetGlobalNoAddRef();
    tTJSVariant cls;
    REQUIRE(global->PropGet(0, TJS_N("TextRenderBase"), nullptr, &cls, global) ==
            TJS_S_OK);
    iTJSDispatch2 *render = nullptr;
    REQUIRE(cls.AsObjectNoAddRef()->CreateNew(0, nullptr, nullptr, &render, 0, nullptr,
                                              global) == TJS_S_OK);
    REQUIRE(render != nullptr);
    return DispatchOwner(render);
}

double GetNumber(iTJSDispatch2 *obj, const tjs_char *name) {
    tTJSVariant value;
    REQUIRE(obj->PropGet(0, name, nullptr, &value, obj) == TJS_S_OK);
    return value.AsReal();
}

void SetNumber(iTJSDispatch2 *obj, const tjs_char *name, double value) {
    tTJSVariant input(value);
    REQUIRE(obj->PropSet(0, name, nullptr, &input, obj) == TJS_S_OK);
}

void CallMethod(iTJSDispatch2 *obj, const tjs_char *name,
                std::initializer_list<tTJSVariant> args = {},
                tTJSVariant *result = nullptr) {
    std::vector<tTJSVariant> storage(args);
    std::vector<tTJSVariant *> params;
    params.reserve(storage.size());
    for (auto &arg : storage)
        params.push_back(&arg);
    tTJSVariant local;
    REQUIRE(obj->FuncCall(0, name, nullptr, result ? result : &local,
                          static_cast<tjs_int>(params.size()),
                          params.empty() ? nullptr : params.data(), obj) == TJS_S_OK);
}

void RenderText(iTJSDispatch2 *obj, const tjs_char *text, int baseDelay) {
    CallMethod(obj, TJS_N("clear"));
    tTJSVariant textArg(text);
    tTJSVariant pairMode(0);
    tTJSVariant delay(baseDelay);
    tTJSVariant size(0.0);
    tTJSVariant continueRender(false);
    tTJSVariant *params[] = {&textArg, &pairMode, &delay, &size, &continueRender};
    REQUIRE(obj->FuncCall(0, TJS_N("render"), nullptr, nullptr, 5, params, obj) ==
            TJS_S_OK);
    CallMethod(obj, TJS_N("done"));
}

int ShowCount(iTJSDispatch2 *obj, double elapsed) {
    tTJSVariant arg(elapsed);
    tTJSVariant *params[] = {&arg};
    tTJSVariant result;
    REQUIRE(obj->FuncCall(0, TJS_N("calcShowCount"), nullptr, &result, 1, params,
                          obj) == TJS_S_OK);
    return static_cast<int>(result.AsInteger());
}

} // namespace

TEST_CASE("TextRender advances characters by base delay and key waits",
          "[textrender]") {
    auto owner = CreateTextRender();
    auto *render = owner.get();

    RenderText(render, TJS_N("ABCDE"), 20);
    REQUIRE(GetNumber(render, TJS_N("renderCount")) == 5);
    REQUIRE(GetNumber(render, TJS_N("renderDelay")) == 80);
    REQUIRE(ShowCount(render, 20) == 2);
    REQUIRE(ShowCount(render, 40) == 3);
    REQUIRE(ShowCount(render, 80) == 5);

    // getCharacters(start, count); count==0 returns the remainder.
    tTJSVariant chars;
    {
        tTJSVariant start(0), count(0);
        tTJSVariant *params[] = {&start, &count};
        REQUIRE(render->FuncCall(0, TJS_N("getCharacters"), nullptr, &chars, 2, params,
                                 render) == TJS_S_OK);
    }
    REQUIRE(chars.Type() == tvtObject);
    auto *array = chars.AsObjectNoAddRef();
    tTJSVariant lengthValue;
    REQUIRE(array->PropGet(0, TJS_N("length"), nullptr, &lengthValue, array) == TJS_S_OK);
    REQUIRE(static_cast<int>(lengthValue.AsInteger()) == 5);
    {
        tTJSVariant item;
        array->PropGetByNum(0, 1, &item, array);
        REQUIRE(item.Type() == tvtObject);
        auto *dict = item.AsObjectNoAddRef();
        tTJSVariant textValue;
        REQUIRE(dict->PropGet(0, TJS_N("text"), nullptr, &textValue, dict) == TJS_S_OK);
        REQUIRE(ttstr(textValue) == TJS_N("B"));
        REQUIRE(dict->PropGet(0, TJS_N("delay"), nullptr, &textValue, dict) == TJS_S_OK);
        REQUIRE(static_cast<int>(textValue.AsInteger()) == 20);
    }
    {
        tTJSVariant start(2), count(2), slice;
        tTJSVariant *params[] = {&start, &count};
        REQUIRE(render->FuncCall(0, TJS_N("getCharacters"), nullptr, &slice, 2, params,
                                 render) == TJS_S_OK);
        auto *sliceArray = slice.AsObjectNoAddRef();
        tTJSVariant lengthValue;
        sliceArray->PropGet(0, TJS_N("length"), nullptr, &lengthValue, sliceArray);
        REQUIRE(static_cast<int>(lengthValue.AsInteger()) == 2);
    }

    // timeScale scales both total delay and reveal time.
    SetNumber(render, TJS_N("timeScale"), 2.0);
    REQUIRE(GetNumber(render, TJS_N("renderDelay")) == 160);
    REQUIRE(ShowCount(render, 40) == 2);
    SetNumber(render, TJS_N("timeScale"), 1.0);

    // \k records the character position before the following character.
    RenderText(render, TJS_N("A\\kB"), 10);
    tTJSVariant waits;
    REQUIRE(render->FuncCall(0, TJS_N("getKeyWait"), nullptr, &waits, 0, nullptr,
                             render) == TJS_S_OK);
    auto *waitArray = waits.AsObjectNoAddRef();
    tTJSVariant waitLength;
    waitArray->PropGet(0, TJS_N("length"), nullptr, &waitLength, waitArray);
    REQUIRE(static_cast<int>(waitLength.AsInteger()) == 1);
    tTJSVariant waitItem;
    waitArray->PropGetByNum(0, 0, &waitItem, waitArray);
    auto *waitDict = waitItem.AsObjectNoAddRef();
    tTJSVariant pos;
    REQUIRE(waitDict->PropGet(0, TJS_N("pos"), nullptr, &pos, waitDict) == TJS_S_OK);
    REQUIRE(static_cast<int>(pos.AsInteger()) == 1);

    // %d is relative to base delay; %a is an absolute delay.
    RenderText(render, TJS_N("%d50;AB"), 20);
    REQUIRE(GetNumber(render, TJS_N("renderDelay")) == 10);
    REQUIRE(ShowCount(render, 10) == 2);

    RenderText(render, TJS_N("%a35;AB"), 20);
    REQUIRE(GetNumber(render, TJS_N("renderDelay")) == 35);
    REQUIRE(ShowCount(render, 35) == 2);

    // Inline $...; evaluation appends the script onEval result.
    RenderText(render, TJS_N("$\"X\";AB"), 20);
    REQUIRE(GetNumber(render, TJS_N("renderCount")) == 3);
    REQUIRE(ShowCount(render, 40) == 3);

    // ignore_delay makes every character visible immediately (backlog/history).
    {
        auto *dict = TJSCreateDictionaryObject();
        tTJSVariant flag(true);
        REQUIRE(dict->PropSet(TJS_MEMBERENSURE, TJS_N("ignore_delay"), nullptr, &flag,
                              dict) == TJS_S_OK);
        tTJSVariant options(dict, dict);
        dict->Release();
        CallMethod(render, TJS_N("setOption"), {options});
    }
    RenderText(render, TJS_N("ABCDE"), 20);
    REQUIRE(GetNumber(render, TJS_N("renderDelay")) == 0);
    REQUIRE(ShowCount(render, 0) == 5);
}

TEST_CASE("TextRender supports links, alignment tags, and ruby annotations",
          "[textrender]")
{
    auto owner = CreateTextRender();
    auto* render = owner.get();
    CallMethod(render, TJS_N("setRenderSize"), {tTJSVariant(400), tTJSVariant(200)});

    // Links: %l<name>;...%l;
    RenderText(render, TJS_N("A%lchoice1;BC%l;D"), 0);
    REQUIRE(GetNumber(render, TJS_N("renderCount")) == 4);

    tTJSVariant linkNames;
    CallMethod(render, TJS_N("getLinkNames"), {}, &linkNames);
    REQUIRE(linkNames.Type() == tvtObject);
    tTJSVariant nameCount, firstName;
    REQUIRE(linkNames.AsObjectNoAddRef()->PropGet(0, TJS_N("length"), nullptr, &nameCount,
                                                  linkNames.AsObjectNoAddRef()) == TJS_S_OK);
    REQUIRE(nameCount.AsInteger() == 1);
    REQUIRE(linkNames.AsObjectNoAddRef()->PropGetByNum(0, 0, &firstName,
                                                       linkNames.AsObjectNoAddRef()) == TJS_S_OK);
    REQUIRE(ttstr(firstName) == TJS_N("choice1"));

    tTJSVariant linkRects;
    CallMethod(render, TJS_N("getLinkRects"), {tTJSVariant(0)}, &linkRects);
    REQUIRE(linkRects.Type() == tvtObject);
    tTJSVariant rectCount, rect0;
    REQUIRE(linkRects.AsObjectNoAddRef()->PropGet(0, TJS_N("length"), nullptr, &rectCount,
                                                  linkRects.AsObjectNoAddRef()) == TJS_S_OK);
    REQUIRE(rectCount.AsInteger() == 1);
    REQUIRE(linkRects.AsObjectNoAddRef()->PropGetByNum(0, 0, &rect0,
                                                       linkRects.AsObjectNoAddRef()) == TJS_S_OK);
    const double lx = GetNumber(rect0.AsObjectNoAddRef(), TJS_N("left"));
    const double ly = GetNumber(rect0.AsObjectNoAddRef(), TJS_N("top"));
    const double lw = GetNumber(rect0.AsObjectNoAddRef(), TJS_N("width"));
    const double lh = GetNumber(rect0.AsObjectNoAddRef(), TJS_N("height"));
    REQUIRE(lw > 0);
    REQUIRE(lh > 0);

    tTJSVariant hit, linkHit, linkAt, linkChars;
    CallMethod(render, TJS_N("contains"), {tTJSVariant(lx + 1.0), tTJSVariant(ly + 1.0)}, &hit);
    REQUIRE(hit.operator bool());
    CallMethod(render, TJS_N("isLinkContains"),
               {tTJSVariant(0), tTJSVariant(lx + 1.0), tTJSVariant(ly + 1.0)}, &linkHit);
    REQUIRE(linkHit.operator bool());
    CallMethod(render, TJS_N("getLinkOfPosition"), {tTJSVariant(lx + 1.0), tTJSVariant(ly + 1.0)},
               &linkAt);
    REQUIRE(linkAt.AsInteger() == 0);
    CallMethod(render, TJS_N("getLinkCharacters"), {tTJSVariant(0)}, &linkChars);
    tTJSVariant linkCharCount;
    REQUIRE(linkChars.AsObjectNoAddRef()->PropGet(0, TJS_N("length"), nullptr, &linkCharCount,
                                                  linkChars.AsObjectNoAddRef()) == TJS_S_OK);
    REQUIRE(linkCharCount.AsInteger() == 2);

    // Ruby annotations [ruby] should attach to preceding char and not leak ']' as body text
    RenderText(render, TJS_N("漢[かん]字"), 0);
    REQUIRE(GetNumber(render, TJS_N("renderCount")) == 2);
    tTJSVariant rubyChars;
    CallMethod(render, TJS_N("getCharacters"), {tTJSVariant(0), tTJSVariant(0)}, &rubyChars);
    tTJSVariant ch0;
    REQUIRE(rubyChars.AsObjectNoAddRef()->PropGetByNum(0, 0, &ch0,
                                                       rubyChars.AsObjectNoAddRef()) == TJS_S_OK);
    tTJSVariant rubyVal;
    REQUIRE(ch0.AsObjectNoAddRef()->PropGet(0, TJS_N("ruby"), nullptr, &rubyVal,
                                            ch0.AsObjectNoAddRef()) == TJS_S_OK);
    REQUIRE(ttstr(rubyVal) == TJS_N("かん"));

    // Alignment tags %C / %R / %L
    RenderText(render, TJS_N("%CAB"), 0);
    tTJSVariant centerChars, c0;
    CallMethod(render, TJS_N("getCharacters"), {tTJSVariant(0), tTJSVariant(0)}, &centerChars);
    REQUIRE(centerChars.AsObjectNoAddRef()->PropGetByNum(0, 0, &c0,
                                                         centerChars.AsObjectNoAddRef()) ==
            TJS_S_OK);
    const double centerX = GetNumber(c0.AsObjectNoAddRef(), TJS_N("x"));
    REQUIRE(centerX > 100.0);

    RenderText(render, TJS_N("%RAB"), 0);
    tTJSVariant rightChars, r0, r1;
    CallMethod(render, TJS_N("getCharacters"), {tTJSVariant(0), tTJSVariant(0)}, &rightChars);
    REQUIRE(rightChars.AsObjectNoAddRef()->PropGetByNum(0, 0, &r0, rightChars.AsObjectNoAddRef()) ==
            TJS_S_OK);
    REQUIRE(rightChars.AsObjectNoAddRef()->PropGetByNum(0, 1, &r1, rightChars.AsObjectNoAddRef()) ==
            TJS_S_OK);
    const double rx0 = GetNumber(r0.AsObjectNoAddRef(), TJS_N("x"));
    const double rx1 = GetNumber(r1.AsObjectNoAddRef(), TJS_N("x"));
    REQUIRE(rx0 > centerX);
    REQUIRE(rx1 > rx0); // left-to-right reading order preserved
}
