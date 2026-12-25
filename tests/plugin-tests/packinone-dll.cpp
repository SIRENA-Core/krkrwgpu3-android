#include <catch2/catch_test_macros.hpp>

#include "TVPScript.h"
#include "TVPStorage.h"
#include "TransIntf.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <unistd.h>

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

TEST_CASE("PackinOne loads bundled modules and supports TBPS, loadOctet, Clipboard, extNagano spin",
          "[packinone][packinone-compat]")
{
    EnsureEngine();

    (void)ncbAutoRegister::LoadModule(TJS_N("PackinOne.dll"));
    (void)ncbAutoRegister::LoadModule(TJS_N("extnagano.dll"));

    // Verify key bundled PackinOne submodules are registered
    REQUIRE(EvalTjs("typeof Storages.fstat != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof Storages.loadOctet != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof Storages.saveOctet != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof Scripts.encodeTBPS != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof Scripts.decodeTBPS != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof Clipboard.setAsEncodeImage != 'undefined'").operator bool());
    REQUIRE(EvalTjs("typeof global.ProxyStorageMap != 'undefined'").operator bool());

    // TBPS round-trips across void, empty/UTF-8 strings, octets, int64, and real
    {
        tTJSVariant ok = EvalTjs(R"tjs(
            (function() {
                var s0 = Scripts.encodeTBPS("");
                var s1 = Scripts.encodeTBPS("Hello 橘光柠水!");
                var o0 = Scripts.encodeTBPS(<% %>);
                var o1 = Scripts.encodeTBPS(<% 01 02 03 ff a5 %>);
                var i1 = Scripts.encodeTBPS(-123456789012);
                var r1 = Scripts.encodeTBPS(3.1415926535);
                var v1 = Scripts.encodeTBPS(void, true);

                var d_s0 = Scripts.decodeTBPS(s0);
                var d_s1 = Scripts.decodeTBPS(s1);
                var d_o0 = Scripts.decodeTBPS(o0);
                var d_o1 = Scripts.decodeTBPS(o1);
                var d_i1 = Scripts.decodeTBPS(i1);
                var d_r1 = Scripts.decodeTBPS(r1);
                var d_v1 = Scripts.decodeTBPS(v1);

                return d_s0 === "" &&
                       d_s1 === "Hello 橘光柠水!" &&
                       d_o0.length == 0 &&
                       d_o1.length == 5 &&
                       d_o1[0] == 1 && d_o1[3] == 255 && d_o1[4] == 0xa5 &&
                       d_i1 === -123456789012 &&
                       Math.abs(d_r1 - 3.1415926535) < 1e-9 &&
                       d_v1 === void;
            })()
        )tjs");
        REQUIRE(ok.operator bool());
    }

    // Storages.saveOctet & Storages.loadOctet round-trip
    {
        const std::string tmpPath = "/tmp/krkrwgpu3_test_octet_" +
                                    std::to_string(static_cast<long long>(::getpid())) + ".bin";
        const std::string script =
            "(function() {"
            "  var p = 'file://" + tmpPath + "';"
            "  var src = <% 4b 52 00 ff 7f 80 %>;"
            "  var written = Storages.saveOctet(p, src);"
            "  var loaded = Storages.loadOctet(p);"
            "  return written == 6 && loaded.length == 6 && loaded[0] == 0x4b && loaded[3] == 0xff && loaded[5] == 0x80;"
            "})()";
        tTJSVariant ok = EvalTjs(script.c_str());
        std::remove(tmpPath.c_str());
        REQUIRE(ok.operator bool());
    }

    // Clipboard.setAsEncodeImage
    REQUIRE(EvalTjs("Clipboard.setAsEncodeImage(null, 'png')").operator bool());

    // extNagano spin transition provider
    iTVPTransHandlerProvider* spinProv = TVPFindTransHandlerProvider(TJS_N("spin"));
    REQUIRE(spinProv != nullptr);
    spinProv->Release();
}
