// dummyPluginStubs.cpp
// 移植自 AetherKiri cpp/plugins/dummy_plugin_stubs.cpp
// Stub modules — register empty entries so Plugins.link() succeeds.
// The engine already has built-in support for the functionality these
// plugins originally provided, but some games explicitly link them by name.
//
// 与原版的差异:
// - 剔除 Emscripten 分支(layerExDraw stub)
// - 剔除 krkrgles.dll 的 GLES 兼容层(GPU bridge, 见移植计划 Phase 6),
//   仅保留空模块注册
// - 剔除 gfxEffect.dll / lzfs.dll / drawdeviceD3D.dll / layerExDraw.dll
//   (本项目已有真实实现)
// - 剔除 process/shellExecute/systemEx/registory/stdio/htmlhelp/
//   adjustMonitor/fpslimit/httprequest/xmlhttprequest/javascript/
//   squirrel/messenger/msgreceiver/tasktray/sigcheck/win32ole/oleclass/
//   resourceRW (由 compatSystemPlugins.cpp 提供真实兼容实现)
// - TJS_W -> TJS_N

#include "ncbind/ncbind.hpp"

#define REGISTER_EMPTY_PLUGIN(id, module) \
    static void id##_stub() {} \
    NCB_PRE_REGIST_CALLBACK(id##_stub)

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("k2compat.dll")
REGISTER_EMPTY_PLUGIN(k2compat, k2compat);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("kagexopt.dll")
REGISTER_EMPTY_PLUGIN(kagexopt, kagexopt);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("krkrsteam.dll")
REGISTER_EMPTY_PLUGIN(krkrsteam, krkrsteam);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("krmovie.dll")
REGISTER_EMPTY_PLUGIN(krmovie, krmovie);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("kztouch.dll")
REGISTER_EMPTY_PLUGIN(kztouch, kztouch);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExSubImage.dll")
REGISTER_EMPTY_PLUGIN(layerExSubImage, layerExSubImage);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("dmmcloud.dll")
REGISTER_EMPTY_PLUGIN(dmmcloud, dmmcloud);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("libegl.dll")
REGISTER_EMPTY_PLUGIN(libegl, libegl);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("libglesv2.dll")
REGISTER_EMPTY_PLUGIN(libglesv2, libglesv2);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("m2vdec.dll")
REGISTER_EMPTY_PLUGIN(m2vdec, m2vdec);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("version.dll")
REGISTER_EMPTY_PLUGIN(version, version);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("krkrgles.dll")
REGISTER_EMPTY_PLUGIN(krkrgles, krkrgles);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("drawdevice.dll")
REGISTER_EMPTY_PLUGIN(drawdevice, drawdevice);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("drawdeviceIrrlicht.dll")
REGISTER_EMPTY_PLUGIN(drawdeviceIrrlicht, drawdeviceIrrlicht);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("drawdeviceOgre.dll")
REGISTER_EMPTY_PLUGIN(drawdeviceOgre, drawdeviceOgre);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("drawdeviceZ_D3D9.dll")
REGISTER_EMPTY_PLUGIN(drawdeviceZ_D3D9, drawdeviceZ_D3D9);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("gameswf.dll")
REGISTER_EMPTY_PLUGIN(gameswf, gameswf);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("httpserv.dll")
REGISTER_EMPTY_PLUGIN(httpserv, httpserv);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("javascript.dll")
REGISTER_EMPTY_PLUGIN(javascript, javascript);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerEx.dll")
REGISTER_EMPTY_PLUGIN(layerEx, layerEx);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("xmlhttprequest.dll")
REGISTER_EMPTY_PLUGIN(xmlhttprequest, xmlhttprequest);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("msgreceiver.dll")
REGISTER_EMPTY_PLUGIN(msgreceiver, msgreceiver);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("messenger.dll")
REGISTER_EMPTY_PLUGIN(messenger, messenger);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("oleclass.dll")
REGISTER_EMPTY_PLUGIN(oleclass, oleclass);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("registory.dll")
REGISTER_EMPTY_PLUGIN(registory, registory);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("resourceRW.dll")
REGISTER_EMPTY_PLUGIN(resourceRW, resourceRW);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("sigcheck.dll")
REGISTER_EMPTY_PLUGIN(sigcheck, sigcheck);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("stdio.dll")
REGISTER_EMPTY_PLUGIN(stdio, stdio);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("tftSave.dll")
REGISTER_EMPTY_PLUGIN(tftSave, tftSave);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("videoEncoder.dll")
REGISTER_EMPTY_PLUGIN(videoEncoder, videoEncoder);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("windowExProgress.dll")
REGISTER_EMPTY_PLUGIN(windowExProgress, windowExProgress);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("wmrdump.dll")
REGISTER_EMPTY_PLUGIN(wmrdump, wmrdump);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("wsh.dll")
REGISTER_EMPTY_PLUGIN(wsh, wsh);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("wumsadp.dll")
REGISTER_EMPTY_PLUGIN(wumsadp, wumsadp);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExAgg.dll")
REGISTER_EMPTY_PLUGIN(layerExAgg, layerExAgg);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExCairo.dll")
REGISTER_EMPTY_PLUGIN(layerExCairo, layerExCairo);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("layerExGdiPlus.dll")
REGISTER_EMPTY_PLUGIN(layerExGdiPlus, layerExGdiPlus);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("magickpp.dll")
REGISTER_EMPTY_PLUGIN(magickpp, magickpp);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("mkpj.dll")
REGISTER_EMPTY_PLUGIN(mkpj, mkpj);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("onigruma.dll")
REGISTER_EMPTY_PLUGIN(onigruma, onigruma);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("squirrel.dll")
REGISTER_EMPTY_PLUGIN(squirrel, squirrel);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("xpressive.dll")
REGISTER_EMPTY_PLUGIN(xpressive, xpressive);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("zlib.dll")
REGISTER_EMPTY_PLUGIN(zlib, zlib);

// ----------------------------------------------------------------
// flashPlayer.dll — 保留完整类 stub, 游戏脚本会实例化 FlashPlayer
// ----------------------------------------------------------------
#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("flashPlayer.dll")
class FlashPlayer {
public:
    FlashPlayer() = default;
    FlashPlayer(tjs_int, tjs_int) {}

    void loadMovie(tjs_int, const tjs_char *) {}
    void tGotoFrame(tjs_int) {}
    void tGotoLabel(const tjs_char *) {}
    tjs_int tCurrentFrame() const { return 0; }
    ttstr tCurrentLabel() const { return ttstr(); }
    void tPlay() { playing_ = true; }
    void tStopPlay() { playing_ = false; }
    void setVariable(const tjs_char *, const tjs_char *) {}
    ttstr getVariable(const tjs_char *) const { return ttstr(); }
    void tSetProperty(const tjs_char *, tjs_int) {}
    ttstr tGetProperty(const tjs_char *) const { return ttstr(); }
    void tCallFrame(tjs_int) {}
    void tCallLabel(const tjs_char *) {}
    void tSetPropertyNum(const tjs_char *, tjs_int) {}
    tjs_int tGetPropertyNum(const tjs_char *) const { return 0; }
    void enforceLocalSecurity() {}
    void disableLocalSecurity() {}

    tjs_int getReadyState() const { return 0; }
    tjs_int getTotalFrames() const { return 0; }
    bool getPlaying() const { return playing_; }
    void setPlaying(bool value) { playing_ = value; }
    tjs_int getQuality() const { return quality_; }
    void setQuality(tjs_int value) { quality_ = value; }
    tjs_int getScaleMode() const { return scaleMode_; }
    void setScaleMode(tjs_int value) { scaleMode_ = value; }
    tjs_int getAlignMode() const { return alignMode_; }
    void setAlignMode(tjs_int value) { alignMode_ = value; }
    ttstr getMovie() const { return movie_; }
    void setMovie(const tjs_char *value) { movie_ = value ? value : TJS_N(""); }
    ttstr getWMode() const { return wmode_; }
    void setWMode(const tjs_char *value) { wmode_ = value ? value : TJS_N(""); }
    ttstr getFlashVars() const { return flashVars_; }
    void setFlashVars(const tjs_char *value) {
        flashVars_ = value ? value : TJS_N("");
    }

private:
    bool playing_ = false;
    tjs_int quality_ = 0;
    tjs_int scaleMode_ = 0;
    tjs_int alignMode_ = 0;
    ttstr movie_;
    ttstr wmode_;
    ttstr flashVars_;
};

NCB_REGISTER_CLASS(FlashPlayer) {
    Constructor();
    NCB_CONSTRUCTOR((tjs_int, tjs_int));

    NCB_PROPERTY_RO(readyState, getReadyState);
    NCB_PROPERTY_RO(totalFrames, getTotalFrames);
    NCB_PROPERTY(playing, getPlaying, setPlaying);
    NCB_PROPERTY(quality, getQuality, setQuality);
    NCB_PROPERTY(scaleMode, getScaleMode, setScaleMode);
    NCB_PROPERTY(alignMode, getAlignMode, setAlignMode);
    NCB_PROPERTY(movie, getMovie, setMovie);
    NCB_PROPERTY(wMode, getWMode, setWMode);
    NCB_PROPERTY(flashVars, getFlashVars, setFlashVars);

    NCB_METHOD(loadMovie);
    NCB_METHOD(tGotoFrame);
    NCB_METHOD(tGotoLabel);
    NCB_METHOD(tCurrentFrame);
    NCB_METHOD(tCurrentLabel);
    NCB_METHOD(tPlay);
    NCB_METHOD(tStopPlay);
    NCB_METHOD(setVariable);
    NCB_METHOD(getVariable);
    NCB_METHOD(tSetProperty);
    NCB_METHOD(tGetProperty);
    NCB_METHOD(tCallFrame);
    NCB_METHOD(tCallLabel);
    NCB_METHOD(tSetPropertyNum);
    NCB_METHOD(tGetPropertyNum);
    NCB_METHOD(enforceLocalSecurity);
    NCB_METHOD(disableLocalSecurity);
}

// ----------------------------------------------------------------
// FBFSteamPlugin.dll — Steam 版游戏（如「7days —与你共度的七日间—」）
// 依赖的 Steam 桥接插件 stub。本环境无 Steam，类成员全部 no-op。
// 若不注册该类，startup.tjs 的 `new CFBFSteam()` 抛 MemberNotFound，
// global.FBFSteam 保持 null，随后 MainWindow.tjs 的
// `if (FBFSteam != void)`（null != void 在 TJS 中为真）会触发
// FBFSteam.GetUserLanguage() 对 null 解引用 -> 致命弹窗。
// GetUserLanguage 返回 1（Japanese 分支，游戏内 FBFSetLanguage(1)），
// 解锁与回调安全跳过。
// ----------------------------------------------------------------
#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("FBFSteamPlugin.dll")
class CFBFSteam {
public:
    void InitSteamAPI() {}
    void RunCallBacks() {}
    void ShutDownSteamAPI() {}
    void UnlockAchievement(tjs_int) {}
    tjs_int GetUserLanguage() const { return 1; }
};

NCB_REGISTER_CLASS(CFBFSteam) {
    Constructor();
    NCB_METHOD(InitSteamAPI);
    NCB_METHOD(RunCallBacks);
    NCB_METHOD(ShutDownSteamAPI);
    NCB_METHOD(UnlockAchievement);
    NCB_METHOD(GetUserLanguage);
}

#undef REGISTER_EMPTY_PLUGIN
