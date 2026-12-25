#include <catch2/catch_test_macros.hpp>

#include "DrawDeviceD3D/DrawDeviceD3D.h"
#include "TVPScript.h"
#include "common/HostUi.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <memory>
#include <string>
#include <vector>

extern tTJS* TVPScriptEngine;

namespace
{

struct ReleaseDispatch
{
    void operator()(iTJSDispatch2* object) const
    {
        if (object)
            object->Release();
    }
};
using DispatchOwner = std::unique_ptr<iTJSDispatch2, ReleaseDispatch>;

void EnsureScriptEngineReady()
{
    if (!TVPScriptEngine)
        TVPScriptEngine = new tTJS();
    krPluginTestAllRegistOnce();
}

void EnsureModuleLoaded(const tjs_char* name)
{
    EnsureScriptEngineReady();
    // LoadModule returns false if already loaded in an earlier test case;
    // the assertions below verify that the registered classes actually work.
    (void)ncbAutoRegister::LoadModule(name);
}

DispatchOwner CreateGlobalClassInstance(const tjs_char* className,
                                        std::vector<tTJSVariant> args = {})
{
    auto* global = TVPScriptEngine->GetGlobalNoAddRef();
    tTJSVariant cls;
    REQUIRE(global->PropGet(0, className, nullptr, &cls, global) == TJS_S_OK);
    REQUIRE(cls.Type() == tvtObject);
    std::vector<tTJSVariant*> params;
    params.reserve(args.size());
    for (auto& arg : args)
        params.push_back(&arg);
    iTJSDispatch2* inst = nullptr;
    REQUIRE(cls.AsObjectNoAddRef()->CreateNew(0, nullptr, nullptr, &inst,
                                              static_cast<tjs_int>(params.size()),
                                              params.empty() ? nullptr : params.data(),
                                              global) == TJS_S_OK);
    REQUIRE(inst != nullptr);
    return DispatchOwner(inst);
}

class MockMessageBoxBackend final : public krkrwgpu3::hostui::Backend
{
public:
    int nextCode = 0;
    std::string lastTitle;
    std::string lastText;
    std::vector<std::string> lastButtons;

    bool ShowInput(uint64_t,
                   const std::string&,
                   const std::string&,
                   const std::string&,
                   const std::vector<std::string>&) override
    {
        return false;
    }

    bool ShowMessage(uint64_t request,
                     const std::string& title,
                     const std::string& text,
                     const std::vector<std::string>& buttons) override
    {
        lastTitle = title;
        lastText = text;
        lastButtons = buttons;
        krkrwgpu3::hostui::CompleteRequest(static_cast<int>(krkrwgpu3::hostui::Kind::Message),
                                           request, nextCode, "");
        return true;
    }

    bool ShowMenu(uint64_t,
                  int,
                  int,
                  const std::vector<std::string>&,
                  const std::vector<int>&,
                  const std::vector<bool>&) override
    {
        return false;
    }

    bool ShowFile(uint64_t, int, const std::string&, const std::string&) override
    {
        return false;
    }

    void CancelAll() override {}
    void Dismiss(uint64_t) override {}
};

struct ScopedHostUiBackend
{
    krkrwgpu3::hostui::Backend* previous = nullptr;

    explicit ScopedHostUiBackend(krkrwgpu3::hostui::Backend* backend)
        : previous(krkrwgpu3::hostui::CurrentBackend())
    {
        krkrwgpu3::hostui::SetBackend(backend);
    }

    ~ScopedHostUiBackend() { krkrwgpu3::hostui::SetBackend(previous); }
};

tjs_int CallWin32MessageBox(std::vector<tTJSVariant> args)
{
    auto* global = TVPScriptEngine->GetGlobalNoAddRef();
    tTJSVariant cls;
    REQUIRE(global->PropGet(0, TJS_N("WIN32Dialog"), nullptr, &cls, global) == TJS_S_OK);
    REQUIRE(cls.Type() == tvtObject);
    std::vector<tTJSVariant*> params;
    params.reserve(args.size());
    for (auto& arg : args)
        params.push_back(&arg);
    tTJSVariant result;
    REQUIRE(cls.AsObjectNoAddRef()->FuncCall(0, TJS_N("messageBox"), nullptr, &result,
                                             static_cast<tjs_int>(params.size()),
                                             params.empty() ? nullptr : params.data(),
                                             cls.AsObjectNoAddRef()) == TJS_S_OK);
    return result.AsInteger();
}

} // namespace

TEST_CASE("gamepad.dll compat stub registers GamepadPort and Gamepad", "[gamepad][cxdec-compat]")
{
    EnsureModuleLoaded(TJS_N("gamepad.dll"));

    auto port = CreateGlobalClassInstance(TJS_N("GamepadPort"));
    tTJSVariant count;
    REQUIRE(port->PropGet(0, TJS_N("count"), nullptr, &count, port.get()) == TJS_S_OK);
    REQUIRE(count.AsInteger() == 0);

    tTJSVariant res;
    REQUIRE(port->FuncCall(0, TJS_N("initialize"), nullptr, &res, 0, nullptr, port.get()) ==
            TJS_S_OK);
    tTJSVariant idx(0);
    tTJSVariant* idxParams[] = {&idx};
    REQUIRE(port->FuncCall(0, TJS_N("getController"), nullptr, &res, 1, idxParams, port.get()) ==
            TJS_S_OK);
    REQUIRE(res.Type() == tvtVoid);
    REQUIRE(port->FuncCall(0, TJS_N("finalize"), nullptr, &res, 0, nullptr, port.get()) ==
            TJS_S_OK);

    auto pad = CreateGlobalClassInstance(TJS_N("Gamepad"));
    REQUIRE(pad->FuncCall(0, TJS_N("update"), nullptr, &res, 0, nullptr, pad.get()) == TJS_S_OK);

    tTJSVariant name, type, keyState, trigger, degitalUp, btnA, vib;
    REQUIRE(pad->PropGet(0, TJS_N("name"), nullptr, &name, pad.get()) == TJS_S_OK);
    REQUIRE(ttstr(name) == TJS_N(""));
    REQUIRE(pad->PropGet(0, TJS_N("type"), nullptr, &type, pad.get()) == TJS_S_OK);
    REQUIRE(type.AsInteger() == 0);
    REQUIRE(pad->PropGet(0, TJS_N("keyState"), nullptr, &keyState, pad.get()) == TJS_S_OK);
    REQUIRE(keyState.AsInteger() == 0);
    REQUIRE(pad->PropGet(0, TJS_N("leftTrigger"), nullptr, &trigger, pad.get()) == TJS_S_OK);
    REQUIRE(trigger.AsReal() == 0.0);
    REQUIRE(pad->PropGet(0, TJS_N("degitalUpCount"), nullptr, &degitalUp, pad.get()) == TJS_S_OK);
    REQUIRE(degitalUp.AsInteger() == 0);
    REQUIRE(pad->PropGet(0, TJS_N("buttonACount"), nullptr, &btnA, pad.get()) == TJS_S_OK);
    REQUIRE(btnA.AsInteger() == 0);

    tTJSVariant half(0.5);
    REQUIRE(pad->PropSet(0, TJS_N("leftVibration"), nullptr, &half, pad.get()) == TJS_S_OK);
    REQUIRE(pad->PropGet(0, TJS_N("leftVibration"), nullptr, &vib, pad.get()) == TJS_S_OK);
    REQUIRE(vib.AsReal() == 0.0);
}

TEST_CASE("DrawDeviceD2D.dll alias instantiates and exposes DrawDeviceD3D interface",
          "[drawdeviced2d][cxdec-compat]")
{
    EnsureModuleLoaded(TJS_N("DrawDeviceD2D.dll"));

    auto defaultDev = CreateGlobalClassInstance(TJS_N("DrawDeviceD2D"));
    tTJSVariant w, h, iface;
    REQUIRE(defaultDev->PropGet(0, TJS_N("width"), nullptr, &w, defaultDev.get()) == TJS_S_OK);
    REQUIRE(defaultDev->PropGet(0, TJS_N("height"), nullptr, &h, defaultDev.get()) == TJS_S_OK);
    REQUIRE(w.AsInteger() > 0);
    REQUIRE(h.AsInteger() > 0);
    REQUIRE(defaultDev->PropGet(0, TJS_N("interface"), nullptr, &iface, defaultDev.get()) ==
            TJS_S_OK);
    REQUIRE(iface.AsInteger() != 0);
    REQUIRE(drawdevice::GetDrawDeviceInstance(defaultDev.get()) != nullptr);

    auto sizedDev = CreateGlobalClassInstance(
        TJS_N("DrawDeviceD2D"), {tTJSVariant(static_cast<tjs_int>(800)),
                                 tTJSVariant(static_cast<tjs_int>(600))});
    REQUIRE(sizedDev->PropGet(0, TJS_N("width"), nullptr, &w, sizedDev.get()) == TJS_S_OK);
    REQUIRE(sizedDev->PropGet(0, TJS_N("height"), nullptr, &h, sizedDev.get()) == TJS_S_OK);
    REQUIRE(w.AsInteger() == 800);
    REQUIRE(h.AsInteger() == 600);

    tTJSVariant nw(1280), nh(720);
    tTJSVariant* sizeParams[] = {&nw, &nh};
    REQUIRE(sizedDev->FuncCall(0, TJS_N("setSize"), nullptr, nullptr, 2, sizeParams,
                               sizedDev.get()) == TJS_S_OK);
    REQUIRE(sizedDev->PropGet(0, TJS_N("width"), nullptr, &w, sizedDev.get()) == TJS_S_OK);
    REQUIRE(sizedDev->PropGet(0, TJS_N("height"), nullptr, &h, sizedDev.get()) == TJS_S_OK);
    REQUIRE(w.AsInteger() == 1280);
    REQUIRE(h.AsInteger() == 720);
    REQUIRE(sizedDev->FuncCall(0, TJS_N("finalize"), nullptr, nullptr, 0, nullptr,
                               sizedDev.get()) == TJS_S_OK);
}

TEST_CASE("WIN32Dialog.messageBox supports Win32 hwnd and legacy signatures",
          "[win32dialog][cxdec-compat]")
{
    EnsureModuleLoaded(TJS_N("win32dialog.dll"));

    MockMessageBoxBackend mock;
    ScopedHostUiBackend scoped(&mock);

    // 1. Win32 / Yuzusoft style with null object hwnd + MB_YESNO (4)
    mock.nextCode = 0;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<iTJSDispatch2*>(nullptr)),
                                 tTJSVariant(TJS_N("保存しますか？")),
                                 tTJSVariant(TJS_N("確認")),
                                 tTJSVariant(static_cast<tjs_int>(4))}) == 6); // IDYES
    REQUIRE(mock.lastTitle == "確認");
    REQUIRE(mock.lastText == "保存しますか？");
    REQUIRE(mock.lastButtons == std::vector<std::string>{"是", "否"});

    mock.nextCode = 1;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<iTJSDispatch2*>(nullptr)),
                                 tTJSVariant(TJS_N("保存しますか？")),
                                 tTJSVariant(TJS_N("確認")),
                                 tTJSVariant(static_cast<tjs_int>(4))}) == 7); // IDNO

    // 2. Win32 style with integer hwnd + MB_RETRYCANCEL (5)
    mock.nextCode = 0;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<tjs_int>(0)),
                                 tTJSVariant(TJS_N("retry?")),
                                 tTJSVariant(TJS_N("cap")),
                                 tTJSVariant(static_cast<tjs_int>(5))}) == 4); // IDRETRY
    REQUIRE(mock.lastButtons == std::vector<std::string>{"重试", "取消"});

    mock.nextCode = 1;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<tjs_int>(0)),
                                 tTJSVariant(TJS_N("retry?")),
                                 tTJSVariant(TJS_N("cap")),
                                 tTJSVariant(static_cast<tjs_int>(5))}) == 2); // IDCANCEL

    // 3. Win32 style with void hwnd + MB_OKCANCEL (1)
    mock.nextCode = 0;
    REQUIRE(CallWin32MessageBox({tTJSVariant(),
                                 tTJSVariant(TJS_N("ok?")),
                                 tTJSVariant(TJS_N("tip")),
                                 tTJSVariant(static_cast<tjs_int>(1))}) == 1); // IDOK
    REQUIRE(mock.lastTitle == "tip");
    REQUIRE(mock.lastText == "ok?");
    REQUIRE(mock.lastButtons == std::vector<std::string>{"确定", "取消"});

    // 4. Legacy style (text, flags, caption) + MB_YESNOCANCEL (3)
    mock.nextCode = 2;
    REQUIRE(CallWin32MessageBox({tTJSVariant(TJS_N("legacy")),
                                 tTJSVariant(static_cast<tjs_int>(3)),
                                 tTJSVariant(TJS_N("oldcap"))}) == 2); // IDCANCEL
    REQUIRE(mock.lastTitle == "oldcap");
    REQUIRE(mock.lastText == "legacy");
    REQUIRE(mock.lastButtons == std::vector<std::string>{"是", "否", "取消"});

    // 5. MB_ABORTRETRYIGNORE (2) + host cancel (-1 -> 0)
    mock.nextCode = 2;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<tjs_int>(0)),
                                 tTJSVariant(TJS_N("err")),
                                 tTJSVariant(TJS_N("cap")),
                                 tTJSVariant(static_cast<tjs_int>(2))}) == 5); // IDIGNORE

    mock.nextCode = -1;
    REQUIRE(CallWin32MessageBox({tTJSVariant(static_cast<tjs_int>(0)),
                                 tTJSVariant(TJS_N("err")),
                                 tTJSVariant(TJS_N("cap")),
                                 tTJSVariant(static_cast<tjs_int>(4))}) == 0);
}
