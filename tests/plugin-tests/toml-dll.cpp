#include <catch2/catch_test_macros.hpp>

#include "TVPScript.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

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

TEST_CASE("toml.dll supports tomlDecodeFromString and tomlEncode round-trip", "[toml]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("toml.dll"));

    tTJSVariant ok = EvalTjs(R"tjs(
        (function() {
            var src = 'title = "Limelight"\n'
                    + 'count = 42\n'
                    + 'ratio = 1.5\n'
                    + 'items = [1, 2, 3]\n'
                    + '[audio]\n'
                    + 'name = "live"\n'
                    + 'tracks = 6\n';
            var decoded = Scripts.tomlDecodeFromString(src);
            if (decoded.title != "Limelight" || decoded.count != 42 || decoded.audio.tracks != 6)
                return false;
            var encoded = Scripts.tomlEncode(decoded);
            var reparsed = Scripts.tomlDecodeFromString(encoded);
            return reparsed.title == "Limelight" &&
                   reparsed.count == 42 &&
                   Math.abs(reparsed.ratio - 1.5) < 1e-6 &&
                   reparsed.items.count == 3 &&
                   reparsed.items[2] == 3 &&
                   reparsed.audio.name == "live" &&
                   reparsed.audio.tracks == 6;
        })()
    )tjs");
    REQUIRE(ok.operator bool());
}
