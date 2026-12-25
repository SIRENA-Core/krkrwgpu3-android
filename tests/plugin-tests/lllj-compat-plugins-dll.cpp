#include <catch2/catch_test_macros.hpp>

#include "LayerTreeOwner.h"
#include "SystemControl.h"
#include "TVPScript.h"
#include "TVPSettings.h"
#include "TVPStorage.h"
#include "TVPWaveManager.h"
#include "TransIntf.h"
#include "gl/tvpgl.h"
#include "ncb_test_support.h"
#include "ncbind.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

extern tTJS* TVPScriptEngine;

namespace
{

class GlitchHeadlessLayerTreeOwner final : public iTVPLayerTreeOwner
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

struct ScopedGlitchLayerHost
{
    GlitchHeadlessLayerTreeOwner owner;
    std::unique_ptr<tTVPSystemControl> ownSystemControl;
    tTVPSystemControl* savedSystemControl = nullptr;
    bool savedSystemControlAlive = false;

    ScopedGlitchLayerHost()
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
        REQUIRE(TJS_SUCCEEDED(global->PropSet(TJS_MEMBERENSURE, TJS_N("__glitchFakeWin"), nullptr,
                                              &hostVal, global)));
    }

    ~ScopedGlitchLayerHost()
    {
        if (TVPScriptEngine)
        {
            iTJSDispatch2* global = TVPScriptEngine->GetGlobalNoAddRef();
            if (global)
                (void)global->DeleteMember(0, TJS_N("__glitchFakeWin"), nullptr, global);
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

void WriteSyntheticWav(const std::string& path, uint32_t sampleRate, uint16_t channels,
                       uint32_t numFrames)
{
    std::vector<int16_t> pcm(static_cast<size_t>(numFrames) * channels);
    for (uint32_t i = 0; i < numFrames; ++i)
    {
        const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        const int16_t s = static_cast<int16_t>(16000.0 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * t));
        for (uint16_t ch = 0; ch < channels; ++ch)
            pcm[i * channels + ch] = s;
    }
    const uint32_t dataBytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    const uint32_t riffSize = 36 + dataBytes;
    const uint32_t byteRate = sampleRate * channels * 2;
    const uint16_t blockAlign = channels * 2;
    const uint16_t bitsPerSample = 16;
    const uint16_t audioFormat = 1;
    const uint32_t fmtSize = 16;

    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    out.write("RIFF", 4);
    out.write(reinterpret_cast<const char*>(&riffSize), 4);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.write(reinterpret_cast<const char*>(&fmtSize), 4);
    out.write(reinterpret_cast<const char*>(&audioFormat), 2);
    out.write(reinterpret_cast<const char*>(&channels), 2);
    out.write(reinterpret_cast<const char*>(&sampleRate), 4);
    out.write(reinterpret_cast<const char*>(&byteRate), 4);
    out.write(reinterpret_cast<const char*>(&blockAlign), 2);
    out.write(reinterpret_cast<const char*>(&bitsPerSample), 2);
    out.write("data", 4);
    out.write(reinterpret_cast<const char*>(&dataBytes), 4);
    out.write(reinterpret_cast<const char*>(pcm.data()), dataBytes);
    REQUIRE(out.good());
}

} // namespace

TEST_CASE("yuzuex.dll proxy:// storage routes through ProxyStorageMap", "[yuzuex][lllj-compat]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("yuzuex.dll"));
    (void)ncbAutoRegister::LoadModule(TJS_N("fstat.dll"));

    const std::string tmpPath = "/tmp/krkrwgpu3_proxy_src_" +
                                std::to_string(static_cast<long long>(::getpid())) + ".txt";
    {
        std::ofstream out(tmpPath, std::ios::binary);
        out << "proxy-ok-123";
    }

    const std::string script =
        "(function() {"
        "  ProxyStorageMap['./demo/hello.txt'] = 'file://" + tmpPath + "';"
        "  ProxyStorageMap['demo/hello.txt'] = 'file://" + tmpPath + "';"
        "  var oct1 = Storages.loadOctet('proxy://./demo/hello.txt');"
        "  var oct2 = Storages.loadOctet('proxy://demo/hello.txt');"
        "  delete ProxyStorageMap['./demo/hello.txt'];"
        "  delete ProxyStorageMap['demo/hello.txt'];"
        "  return oct1.length == 12 && oct1[0] == 0x70 && oct1[11] == 0x33 &&"
        "         oct2.length == 12 && oct2[0] == 0x70 && oct2[11] == 0x33;"
        "})()";
    tTJSVariant ok = EvalTjs(script.c_str());
    std::remove(tmpPath.c_str());
    REQUIRE(ok.operator bool());
}

TEST_CASE("GlitchEffect.dll registers transitions and Layer glitch operations",
          "[glitcheffect][lllj-compat]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("GlitchEffect.dll"));

    for (const tjs_char* name : {TJS_N("glitch"), TJS_N("fadeglitch"), TJS_N("loopglitch")})
    {
        iTVPTransHandlerProvider* prov = TVPFindTransHandlerProvider(name);
        REQUIRE(prov != nullptr);
        prov->Release();
    }

    ScopedGlitchLayerHost host;
    tTJSVariant ok = EvalTjs(R"tjs(
        (function() {
            var dst = new Layer(__glitchFakeWin, null);
            var src = new Layer(__glitchFakeWin, dst);
            dst.setImageSize(32, 32);
            dst.setSize(32, 32);
            src.setImageSize(32, 32);
            src.setSize(32, 32);
            src.fillRect(0, 0, 32, 32, 0xff336699);
            dst.fillRect(0, 0, 32, 32, 0xff112233);
            dst.glitchCopy(0, 0, src, 0, 0, 32, 32, %[ seed: 42, sft_x: 4, sft_col: 2 ]);
            dst.doGlitch(src, %[ seed: 7, noise: 0.2 ]);
            dst.doGlitch(dst, %[ seed: 9, noise: 0.5 ]);
            invalidate src;
            invalidate dst;
            return true;
        })()
    )tjs");
    REQUIRE(ok.operator bool());
}

TEST_CASE("wvdecoder.dll decodes WAV, computes lip sync, and edits samples",
          "[wvdecoder][lllj-compat]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("wvdecoder.dll"));

    const std::string wavPath = "/tmp/krkrwgpu3_test_wave_" +
                                std::to_string(static_cast<long long>(::getpid())) + ".wav";
    WriteSyntheticWav(wavPath, 44100, 2, 4410); // 100ms 440Hz stereo

    const std::string script =
        "(function() {"
        "  var s16 = new WaveSoundData.S16();"
        "  if (!s16.open('file://" + wavPath + "')) return false;"
        "  var okMeta = (s16.channels == 2 && s16.frequency == 44100 && s16.samples == 4410);"
        "  s16.setSample(0, 1234);"
        "  var s0 = s16.getSample(0);"
        "  var st = %[ lipMax: 0.0 ];"
        "  var lipSteps = s16.getLipSync((function(idx, pwr) { if (pwr > this.lipMax) this.lipMax = pwr; } incontextof st), 441);"
        "  s16.close();"
        "  invalidate s16;"
        "  var f32 = new WaveSoundData.F32();"
        "  if (!f32.open('file://" + wavPath + "')) return false;"
        "  var okF32 = (f32.channels == 2 && f32.samples == 4410);"
        "  f32.close();"
        "  invalidate f32;"
        "  return okMeta && okF32 && s0 == 1234 && lipSteps == 10 && st.lipMax > 0.1;"
        "})()";
    tTJSVariant ok = EvalTjs(script.c_str());
    std::remove(wavPath.c_str());
    REQUIRE(ok.operator bool());
}

TEST_CASE("wumultitrack.dll exposes WaveSoundBuffer multi-track controls",
          "[wumultitrack][lllj-compat]")
{
    EnsureEngine();
    (void)ncbAutoRegister::LoadModule(TJS_N("wumultitrack.dll"));
    (void)ncbAutoRegister::LoadModule(TJS_N("wvdecoder.dll"));

    const std::string pidStr = std::to_string(static_cast<long long>(::getpid()));
    const std::string wav1Name = "krkrwgpu3_mt_a_" + pidStr + ".wav";
    const std::string wav2Name = "krkrwgpu3_mt_b_" + pidStr + ".wav";
    const std::string mtrkPath = "/tmp/krkrwgpu3_mt_" + pidStr + ".mtrk";
    WriteSyntheticWav("/tmp/" + wav1Name, 44100, 2, 1024);
    WriteSyntheticWav("/tmp/" + wav2Name, 44100, 2, 1024);
    {
        std::ofstream out(mtrkPath, std::ios::binary);
        REQUIRE(out.good());
        out << "tr0\t" << wav1Name << "\n" << "tr1\t" << wav2Name << "\n";
    }

    {
        std::unique_ptr<tTVPWaveDecoder> directDec(
            TVPCreateWaveDecoder(ttstr(("file://" + mtrkPath).c_str())));
        REQUIRE(directDec != nullptr);
    }

    const std::string script =
        "(function() {"
        "  var hasApis = typeof WaveSoundBuffer.setMultiTrackMask != 'undefined' &&"
        "                typeof WaveSoundBuffer.setDelayMultiTrackMask != 'undefined' &&"
        "                typeof WaveSoundBuffer.rebindMultiTrackID != 'undefined' &&"
        "                typeof WaveSoundBuffer.multiTrackOpenCallbacks != 'undefined' &&"
        "                typeof WaveSoundBuffer.setGainQueryCallback_mtbiOPUS != 'undefined' &&"
        "                typeof WaveSoundBuffer.setGainQueryCallback_mtbiVORBIS != 'undefined';"
        "  if (!hasApis) return false;"
        "  global.__mtOpenedCount = 0;"
        "  global.__mtOpenedTracks = 0;"
        "  var cb = function(id, ext, cnt, tracks, aliases) {"
        "    global.__mtOpenedCount++;"
        "    global.__mtOpenedTracks = cnt;"
        "  };"
        "  WaveSoundBuffer.multiTrackOpenCallbacks.add(cb);"
        "  WaveSoundBuffer.setGainQueryCallback_mtbiOPUS(function(url) { return 0.0; });"
        "  WaveSoundBuffer.setGainQueryCallback_mtbiVORBIS(function(url) { return 0.0; });"
        "  var missingRes = WaveSoundBuffer.setMultiTrackMask('no_such_id', 'tr0', 0.5);"
        "  var delayMissing = WaveSoundBuffer.setDelayMultiTrackMask('no_such_id', ['tr0', 0.5], [100]);"
        "  WaveSoundBuffer.rebindMultiTrackID('no_such_id', 'other_id');"
        "  var w = new WaveSoundData.S16();"
        "  var okOpen = w.open('file://" + mtrkPath + "');"
        "  var okMeta = (w.channels == 2 && w.samples == 1024);"
        "  w.close();"
        "  invalidate w;"
        "  WaveSoundBuffer.multiTrackOpenCallbacks.remove(cb);"
        "  WaveSoundBuffer.setGainQueryCallback_mtbiOPUS(void);"
        "  WaveSoundBuffer.setGainQueryCallback_mtbiVORBIS(void);"
        "  var okCb = (global.__mtOpenedCount >= 1 && global.__mtOpenedTracks == 2);"
        "  delete global.__mtOpenedCount;"
        "  delete global.__mtOpenedTracks;"
        "  return missingRes == -1 && delayMissing == -1 && okOpen && okMeta && okCb;"
        "})()";
    tTJSVariant ok = EvalTjs(script.c_str());
    std::remove(mtrkPath.c_str());
    std::remove(("/tmp/" + wav1Name).c_str());
    std::remove(("/tmp/" + wav2Name).c_str());
    REQUIRE(ok.operator bool());
}
