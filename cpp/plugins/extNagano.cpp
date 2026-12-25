// extNagano.dll 结构复刻（移植自 AetherKiri cpp/plugins/extNagano.cpp）
//
// Nagano 系游戏使用的专用过渡（transition）方法名在本引擎没有对应的
// CPU 扫描线实现；本插件将这些方法名注册为"回退 provider"——按原版
// 视觉特性就近映射到引擎内建的硬件加速 crossfade / universal
// （rule 图）过渡，保证游戏脚本不因缺方法而崩溃，且过渡流程完整。
#include "ncbind/ncbind.hpp"
#include "TransIntf.h"

#include <vector>

#define NCB_MODULE_NAME TJS_N("extnagano.dll")

class tExtNaganoDummyProvider : public iTVPTransHandlerProvider {
    tjs_int RefCount;
    ttstr Name;
    ttstr FallbackName;

public:
    tExtNaganoDummyProvider(const tjs_char* name, const tjs_char* fallbackName) {
        RefCount = 1;
        Name = name;
        FallbackName = fallbackName;
    }

    ~tExtNaganoDummyProvider() override {}

    tjs_error AddRef() override {
        RefCount++;
        return TJS_S_OK;
    }

    tjs_error Release() override {
        if(RefCount == 1) {
            delete this;
        } else {
            RefCount--;
        }
        return TJS_S_OK;
    }

    tjs_error GetName(const tjs_char** name) override {
        if(name) {
            *name = Name.c_str();
            return TJS_S_OK;
        }
        return TJS_E_FAIL;
    }

    tjs_error StartTransition(iTVPSimpleOptionProvider* options,
                              iTVPSimpleImageProvider* imagepro,
                              tTVPLayerType layertype, tjs_uint src1w,
                              tjs_uint src1h, tjs_uint src2w, tjs_uint src2h,
                              tTVPTransType* type,
                              tTVPTransUpdateType* updatetype,
                              iTVPBaseTransHandler** handler) override {
        iTVPTransHandlerProvider* fb = TVPFindTransHandlerProvider(FallbackName);
        if(!fb && FallbackName != TJS_N("crossfade")) {
            fb = TVPFindTransHandlerProvider(TJS_N("crossfade"));
        }

        if(!fb)
            return TJS_E_FAIL;

        tjs_error err = fb->StartTransition(options, imagepro, layertype,
                                            src1w, src1h, src2w, src2h, type,
                                            updatetype, handler);
        fb->Release();
        return err;
    }
};

static std::vector<iTVPTransHandlerProvider*> ExtNaganoProviders;

static void addExtNaganoProvider(const tjs_char* name,
                                 const tjs_char* fallbackName) {
    auto* provider = new tExtNaganoDummyProvider(name, fallbackName);
    try {
        TVPAddTransHandlerProvider(provider);
    } catch(...) {
        provider->Release();
        throw;
    }
    ExtNaganoProviders.push_back(provider);
}

static void extNagano_init() {
    // 注意：全部回退到 crossfade（而非 universal）。本引擎旧行为是
    // TVPFindTransHandlerProvider 找不到名字时静默回退 crossfade，
    // Nagano 系游戏（如 DRACU-RIOT）按 Nagano 参数约定调用（无 rule
    // 图），映射到 universal 会因参数约定不符导致过渡状态异常（层
    // 错位/不恢复）。保持与旧行为完全等价。
    addExtNaganoProvider(TJS_N("3duniversal"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("blurfade"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("book"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("bookLR"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("bookRL"), TJS_N("crossfade"));
    // flutter 调用方可能省略 universal 所需的 rule 图；
    // crossfade 接受该选项集合并保持过渡流程。
    addExtNaganoProvider(TJS_N("flut" "ter"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("honeyturn"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("imagewipe"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("morphing"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("multiripple"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("rgbfade"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("scanline"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("spin"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("spinfade"), TJS_N("crossfade"));
    addExtNaganoProvider(TJS_N("zoomfade"), TJS_N("crossfade"));
}

static void extNagano_uninit() {
    for(auto it = ExtNaganoProviders.rbegin();
        it != ExtNaganoProviders.rend(); ++it) {
        TVPRemoveTransHandlerProvider(*it);
        (*it)->Release();
    }
    ExtNaganoProviders.clear();
}

NCB_PRE_REGIST_CALLBACK(extNagano_init);
NCB_POST_UNREGIST_CALLBACK(extNagano_uninit);
