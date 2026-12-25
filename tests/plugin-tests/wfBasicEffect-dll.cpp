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

TEST_CASE("wfBasicEffect.dll registers filters, oscillators, math ops, RingModulation, Vocoder",
          "[wfBasicEffect]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("wfBasicEffect.dll"));

    tTJSVariant ok = EvalTjs(R"tjs(
        (function() {
            var rev = new StkFreeVerb();
            rev.damping = 0.4;
            rev.mode = 1;
            rev.extend = 2.0;
            if (rev.interface == 0 || Math.abs(rev.damping - 0.4) > 1e-6 || rev.mode != 1)
                return false;

            var eq = new GraphicEqualizer(8);
            eq.setGain(2, 3.5);
            if (eq.interface == 0 || Math.abs(eq.getGain(2) - 3.5) > 1e-6)
                return false;

            var del = new DelayEffect();
            del.init(120, 500);
            if (del.interface == 0 || del.delay != 120)
                return false;

            var voc = new Vocoder();
            voc.formantShift = 1.25;
            voc.reactionTime = 0.05;
            voc.bands = 24;
            voc.filtersPerBand = 2;
            if (voc.interface == 0 || voc.bands != 24 || voc.filtersPerBand != 2)
                return false;

            var osc = new OscSineWave(0.5, 440, 0.8);
            var rm = new RingModulation(osc);
            if (osc.interface == 0 || rm.interface == 0 || osc.frequency != 440)
                return false;

            var classes = [
                OscConst, OscMix, OscLoop, OscFilter, OscNoise,
                OscModulate, OscBlit, OscBlitSaw, OscBlitSquare,
                MathAbs, MathConstAdd, MathConstMul
            ];
            for (var i = 0; i < classes.count; i++) {
                var inst = new classes[i](1.0);
                if (inst.interface == 0)
                    return false;
                inst.reset();
                invalidate inst;
            }

            invalidate rm;
            invalidate osc;
            invalidate voc;
            invalidate del;
            invalidate eq;
            invalidate rev;
            return true;
        })()
    )tjs");
    REQUIRE(ok.operator bool());
}
