/**
 * 移植自 AetherKiri 项目 cpp/plugins/wfBasicEffectCompat.cpp
 * 移植日期: 2026-09-02
 *
 * 与原版差异:
 *   - include 适配 krkrwgpu3: "ncbind.hpp" -> "ncbind/ncbind.hpp";
 *     "tjs.h" 移除（ncbind 已传递）
 *   - TJS_W(...) 全部替换为 TJS_N(...)（本项目窄字符构建, tjs_char=char, 内部 UTF-8）
 *   - 与原版一致的兼容定位: StkFreeVerb/GraphicEqualizer/DelayEffect/
 *     WaveDelay/GainLimit 以及 Osc/Math/RingModulation/Vocoder 均为
 *     "参数持有 + 简化的样本运算/直通"实现,
 *     通过 interface 属性暴露 iTVPBasicWaveFilter 指针供
 *     WaveSoundBuffer 过滤器链挂接（见 tjsNativeWaveSoundBuffer.cpp
 *     RebuildFilterChain）
 */

#define NCB_MODULE_NAME TJS_N("wfBasicEffect.dll")

#include "ncbind/ncbind.hpp"
#include "waveFilterCompat.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

class FreeVerbCompat : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(FreeVerbCompat **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new FreeVerbCompat();
        if(count > 0)
            (*result)->setmix(VariantToRealDefault(params[0], (*result)->mix_));
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = std::clamp(value, 0.0, 1.0); }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { seteffectMix(value); }
    tjs_real getroomSize() const { return roomSize_; }
    void setroomSize(tjs_real value) { roomSize_ = value; }
    tjs_real getdamp() const { return damp_; }
    void setdamp(tjs_real value) { damp_ = value; }
    tjs_real getdamping() const { return damp_; }
    void setdamping(tjs_real value) { damp_ = value; }
    tjs_int getmode() const { return mode_; }
    void setmode(tjs_int value) { mode_ = value; }
    tjs_real getextend() const { return extend_; }
    void setextend(tjs_real value) { extend_ = value; }
    tjs_real getwidth() const { return width_; }
    void setwidth(tjs_real value) { width_ = value; }
    tjs_real getwet() const { return wet_; }
    void setwet(tjs_real value) { wet_ = value; }
    tjs_real getdry() const { return dry_; }
    void setdry(tjs_real value) { dry_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error setEffectMixCallback(tTJSVariant *result, tjs_int count,
                                          tTJSVariant **params,
                                          iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<FreeVerbCompat>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        self->seteffectMix(VariantToRealDefault(params[0], self->mix_));
        if(result)
            *result = self->geteffectMix();
        return TJS_S_OK;
    }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<FreeVerbCompat>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

private:
    tjs_real mix_ = 0.25;
    tjs_real roomSize_ = 0.5;
    tjs_real damp_ = 0.5;
    tjs_real width_ = 1.0;
    tjs_real wet_ = 0.33;
    tjs_real dry_ = 0.67;
    tjs_int mode_ = 0;
    tjs_real extend_ = 0.0;
};

class GraphicEqualizerCompat : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(GraphicEqualizerCompat **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new GraphicEqualizerCompat();
        if(count > 0)
            (*result)->Resize(VariantToIntDefault(params[0], 10));
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tjs_int getbandCount() const { return static_cast<tjs_int>(bands_.size()); }
    void setbandCount(tjs_int value) { Resize(value); }
    tjs_real getband(tjs_int index) const {
        if(index < 0 || index >= static_cast<tjs_int>(bands_.size()))
            return 0.0;
        return bands_[static_cast<size_t>(index)];
    }
    void reset() {
        std::fill(bands_.begin(), bands_.end(), 0.0);
        Reset();
    }
    void clear() {
        bands_.clear();
        Clear();
    }

    static tjs_error setCallback(tTJSVariant *result, tjs_int count,
                                 tTJSVariant **params, iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GraphicEqualizerCompat>::GetNativeInstance(
            objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        tjs_int index = VariantToIntDefault(params[0], 0);
        tjs_real gain = VariantToRealDefault(params[1], 0.0);
        self->SetBand(index, gain);
        if(result)
            *result = gain;
        return TJS_S_OK;
    }

    static tjs_error getGainCallback(tTJSVariant *result, tjs_int count,
                                     tTJSVariant **params,
                                     iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GraphicEqualizerCompat>::GetNativeInstance(
            objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const tjs_int index = VariantToIntDefault(params[0], 0);
        if(result)
            *result = self->getband(index);
        return TJS_S_OK;
    }

    static tjs_error setParamsCallback(tTJSVariant *, tjs_int count,
                                       tTJSVariant **params,
                                       iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GraphicEqualizerCompat>::GetNativeInstance(
            objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count >= 1)
            self->Resize(VariantToIntDefault(params[0], self->getbandCount()));
        for(tjs_int i = 1; i < count; ++i)
            self->SetBand(i - 1, VariantToRealDefault(params[i], 0.0));
        return TJS_S_OK;
    }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GraphicEqualizerCompat>::GetNativeInstance(
            objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

private:
    void Resize(tjs_int count) {
        count = std::max<tjs_int>(count, 1);
        bands_.assign(static_cast<size_t>(count), 0.0);
    }

    void SetBand(tjs_int index, tjs_real gain) {
        if(index < 0)
            return;
        if(index >= getbandCount())
            bands_.resize(static_cast<size_t>(index + 1), 0.0);
        bands_[static_cast<size_t>(index)] = gain;
    }

    tjs_real mix_ = 1.0;
    std::vector<tjs_real> bands_ = std::vector<tjs_real>(10, 0.0);
};

template <typename Derived>
class DelayCompatBase : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(Derived **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new Derived();
        if(count >= 1)
            (*result)->setdelay(VariantToRealDefault(params[0], (*result)->delay_));
        if(count >= 2)
            (*result)->setmaxDelay(
                VariantToRealDefault(params[1], (*result)->maxDelay_));
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tjs_real getdelay() const { return delay_; }
    void setdelay(tjs_real value) { delay_ = std::max<tjs_real>(value, 0.0); }
    tjs_real getmaxDelay() const { return maxDelay_; }
    void setmaxDelay(tjs_real value) {
        maxDelay_ = std::max<tjs_real>(value, 0.0);
        if(delay_ > maxDelay_)
            delay_ = maxDelay_;
    }
    tjs_real getfeedback() const { return feedback_; }
    void setfeedback(tjs_real value) { feedback_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error setDelayCallback(tTJSVariant *result, tjs_int count,
                                      tTJSVariant **params,
                                      iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<Derived>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        self->setdelay(VariantToRealDefault(params[0], self->delay_));
        if(count >= 2)
            self->setmaxDelay(VariantToRealDefault(params[1], self->maxDelay_));
        if(result)
            *result = self->getdelay();
        return TJS_S_OK;
    }

    static tjs_error setParamsCallback(tTJSVariant *, tjs_int count,
                                       tTJSVariant **params,
                                       iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<Derived>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count >= 1)
            self->setdelay(VariantToRealDefault(params[0], self->delay_));
        if(count >= 2)
            self->setmaxDelay(VariantToRealDefault(params[1], self->maxDelay_));
        if(count >= 3)
            self->setfeedback(VariantToRealDefault(params[2], self->feedback_));
        if(count >= 4)
            self->setmix(VariantToRealDefault(params[3], self->mix_));
        return TJS_S_OK;
    }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<Derived>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

protected:
    tjs_real mix_ = 0.5;
    tjs_real delay_ = 0.0;
    tjs_real maxDelay_ = 1000.0;
    tjs_real feedback_ = 0.0;
};

class DelayEffect : public DelayCompatBase<DelayEffect> {};
class WaveDelay : public DelayCompatBase<WaveDelay> {};

class GainLimit : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(GainLimit **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new GainLimit();
        if(count >= 1)
            (*result)->setgain(VariantToRealDefault(params[0], (*result)->gain_));
        if(count >= 2)
            (*result)->setlimit(VariantToRealDefault(params[1], (*result)->limit_));
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tjs_real getgain() const { return gain_; }
    void setgain(tjs_real value) { gain_ = value; }
    tjs_real getlimit() const { return limit_; }
    void setlimit(tjs_real value) { limit_ = value; }
    tjs_real getclip() const { return clip_; }
    void setclip(tjs_real value) { clip_ = value; }
    tjs_real getthreshold() const { return threshold_; }
    void setthreshold(tjs_real value) { threshold_ = value; }
    tjs_real getattack() const { return attack_; }
    void setattack(tjs_real value) { attack_ = value; }
    tjs_real getrelease() const { return release_; }
    void setrelease(tjs_real value) { release_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error setGainCallback(tTJSVariant *result, tjs_int count,
                                     tTJSVariant **params,
                                     iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GainLimit>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        self->setgain(VariantToRealDefault(params[0], self->gain_));
        if(result)
            *result = self->getgain();
        return TJS_S_OK;
    }

    static tjs_error setLimitCallback(tTJSVariant *result, tjs_int count,
                                      tTJSVariant **params,
                                      iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GainLimit>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        self->setlimit(VariantToRealDefault(params[0], self->limit_));
        if(result)
            *result = self->getlimit();
        return TJS_S_OK;
    }

    static tjs_error setParamsCallback(tTJSVariant *, tjs_int count,
                                       tTJSVariant **params,
                                       iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GainLimit>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(count >= 1)
            self->setgain(VariantToRealDefault(params[0], self->gain_));
        if(count >= 2)
            self->setlimit(VariantToRealDefault(params[1], self->limit_));
        if(count >= 3)
            self->setclip(VariantToRealDefault(params[2], self->clip_));
        if(count >= 4)
            self->setthreshold(VariantToRealDefault(params[3], self->threshold_));
        if(count >= 5)
            self->setmix(VariantToRealDefault(params[4], self->mix_));
        return TJS_S_OK;
    }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<GainLimit>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

private:
    tjs_real mix_ = 1.0;
    tjs_real gain_ = 1.0;
    tjs_real limit_ = 1.0;
    tjs_real clip_ = 1.0;
    tjs_real threshold_ = 1.0;
    tjs_real attack_ = 0.01;
    tjs_real release_ = 0.1;
};

// wfBasicEffect.dll: Vocoder / RingModulation / Osc* / Math* 兼容类。
// 均持有可读写参数并通过 interface 暴露 iTVPBasicWaveFilter 指针供
// WaveSoundBuffer.filters 挂接。
class VocoderCompat : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(VocoderCompat **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new VocoderCompat();
        if(count >= 1 && params[0])
            (*result)->oscillator_ = *params[0];
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tjs_real getformantShift() const { return formantShift_; }
    void setformantShift(tjs_real value) { formantShift_ = value; }
    tjs_real getreactionTime() const { return reactionTime_; }
    void setreactionTime(tjs_real value) { reactionTime_ = value; }
    tjs_int getbands() const { return bands_; }
    void setbands(tjs_int value) { bands_ = std::max<tjs_int>(1, value); }
    tjs_int getfiltersPerBand() const { return filtersPerBand_; }
    void setfiltersPerBand(tjs_int value) {
        filtersPerBand_ = std::max<tjs_int>(1, value);
    }
    tTJSVariant getoscillator() const { return oscillator_; }
    void setoscillator(tTJSVariant value) { oscillator_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<VocoderCompat>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

private:
    tjs_real mix_ = 1.0;
    tjs_real formantShift_ = 1.0;
    tjs_real reactionTime_ = 0.03;
    tjs_int bands_ = 16;
    tjs_int filtersPerBand_ = 4;
    tTJSVariant oscillator_;
};

class RingModulationCompat : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(RingModulationCompat **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new RingModulationCompat();
        if(count >= 1 && params[0])
            (*result)->oscillator_ = *params[0];
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tTJSVariant getoscillator() const { return oscillator_; }
    void setoscillator(tTJSVariant value) { oscillator_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self = ncbInstanceAdaptor<RingModulationCompat>::GetNativeInstance(
            objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

private:
    tjs_real mix_ = 1.0;
    tTJSVariant oscillator_;
};

template <typename Derived>
class OscillatorCompatBase : public PassThroughWaveFilterBase {
public:
    static tjs_error factory(Derived **result, tjs_int count,
                             tTJSVariant **params, iTJSDispatch2 *) {
        *result = new Derived();
        if(count >= 1 && params[0]) {
            if(params[0]->Type() == tvtInteger || params[0]->Type() == tvtReal)
                (*result)->value_ = params[0]->AsReal();
            else
                (*result)->oscillator_ = *params[0];
        }
        if(count >= 2 && params[1] &&
           (params[1]->Type() == tvtInteger || params[1]->Type() == tvtReal)) {
            (*result)->frequency_ = params[1]->AsReal();
        }
        if(count >= 3 && params[2] &&
           (params[2]->Type() == tvtInteger || params[2]->Type() == tvtReal)) {
            (*result)->amplitude_ = params[2]->AsReal();
        }
        return TJS_S_OK;
    }

    tjs_int64 getinterface() const { return GetInterfaceValue(); }
    tjs_real geteffectMix() const { return mix_; }
    void seteffectMix(tjs_real value) { mix_ = value; }
    tjs_real getmix() const { return mix_; }
    void setmix(tjs_real value) { mix_ = value; }
    tjs_real getvalue() const { return value_; }
    void setvalue(tjs_real value) { value_ = value; }
    tjs_real getfrequency() const { return frequency_; }
    void setfrequency(tjs_real value) { frequency_ = value; }
    tjs_real getphase() const { return phase_; }
    void setphase(tjs_real value) { phase_ = value; }
    tjs_real getamplitude() const { return amplitude_; }
    void setamplitude(tjs_real value) { amplitude_ = value; }
    tjs_int getharmonics() const { return harmonics_; }
    void setharmonics(tjs_int value) { harmonics_ = std::max<tjs_int>(0, value); }
    tTJSVariant getoscillator() const { return oscillator_; }
    void setoscillator(tTJSVariant value) { oscillator_ = value; }
    void reset() { Reset(); }
    void clear() { Clear(); }

    static tjs_error getInterfaceProperty(tTJSVariant *result, tjs_int,
                                          tTJSVariant **,
                                          iTJSDispatch2 *objthis) {
        auto *self =
            ncbInstanceAdaptor<Derived>::GetNativeInstance(objthis, true);
        if(!self)
            return TJS_E_FAIL;
        if(result)
            *result = static_cast<tjs_int64>(self->getinterface());
        return TJS_S_OK;
    }

protected:
    tjs_real mix_ = 1.0;
    tjs_real value_ = 0.0;
    tjs_real frequency_ = 440.0;
    tjs_real phase_ = 0.0;
    tjs_real amplitude_ = 1.0;
    tjs_int harmonics_ = 0;
    tTJSVariant oscillator_;
};

class OscConst : public OscillatorCompatBase<OscConst> {};
class OscMix : public OscillatorCompatBase<OscMix> {};
class OscLoop : public OscillatorCompatBase<OscLoop> {};
class OscFilter : public OscillatorCompatBase<OscFilter> {};
class OscSineWave : public OscillatorCompatBase<OscSineWave> {};
class OscNoise : public OscillatorCompatBase<OscNoise> {};
class OscModulate : public OscillatorCompatBase<OscModulate> {};
class OscBlit : public OscillatorCompatBase<OscBlit> {};
class OscBlitSaw : public OscillatorCompatBase<OscBlitSaw> {};
class OscBlitSquare : public OscillatorCompatBase<OscBlitSquare> {};
class MathAbs : public OscillatorCompatBase<MathAbs> {};
class MathConstAdd : public OscillatorCompatBase<MathConstAdd> {};
class MathConstMul : public OscillatorCompatBase<MathConstMul> {};

} // namespace

NCB_REGISTER_CLASS_DIFFER(StkFreeVerb, FreeVerbCompat) {
    Factory(&FreeVerbCompat::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("roomSize"), &Class::getroomSize, &Class::setroomSize);
    Property(TJS_N("damp"), &Class::getdamp, &Class::setdamp);
    Property(TJS_N("damping"), &Class::getdamping, &Class::setdamping);
    Property(TJS_N("mode"), &Class::getmode, &Class::setmode);
    Property(TJS_N("extend"), &Class::getextend, &Class::setextend);
    Property(TJS_N("width"), &Class::getwidth, &Class::setwidth);
    Property(TJS_N("wet"), &Class::getwet, &Class::setwet);
    Property(TJS_N("dry"), &Class::getdry, &Class::setdry);
    RawCallback(TJS_N("setEffectMix"), &Class::setEffectMixCallback, 0);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS_DIFFER(GraphicEqualizer, GraphicEqualizerCompat) {
    Factory(&GraphicEqualizerCompat::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("bandCount"), &Class::getbandCount, &Class::setbandCount);
    RawCallback(TJS_N("set"), &Class::setCallback, 0);
    RawCallback(TJS_N("setBand"), &Class::setCallback, 0);
    RawCallback(TJS_N("getGain"), &Class::getGainCallback, 0);
    RawCallback(TJS_N("setGain"), &Class::setCallback, 0);
    RawCallback(TJS_N("setParams"), &Class::setParamsCallback, 0);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS(DelayEffect) {
    Factory(&DelayEffect::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("delay"), &Class::getdelay, &Class::setdelay);
    Property(TJS_N("maxDelay"), &Class::getmaxDelay, &Class::setmaxDelay);
    Property(TJS_N("feedback"), &Class::getfeedback, &Class::setfeedback);
    RawCallback(TJS_N("init"), &Class::setDelayCallback, 0);
    RawCallback(TJS_N("setDelay"), &Class::setDelayCallback, 0);
    RawCallback(TJS_N("setParams"), &Class::setParamsCallback, 0);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS(WaveDelay) {
    Factory(&WaveDelay::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("delay"), &Class::getdelay, &Class::setdelay);
    Property(TJS_N("maxDelay"), &Class::getmaxDelay, &Class::setmaxDelay);
    Property(TJS_N("feedback"), &Class::getfeedback, &Class::setfeedback);
    RawCallback(TJS_N("init"), &Class::setDelayCallback, 0);
    RawCallback(TJS_N("setDelay"), &Class::setDelayCallback, 0);
    RawCallback(TJS_N("setParams"), &Class::setParamsCallback, 0);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS(GainLimit) {
    Factory(&GainLimit::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("gain"), &Class::getgain, &Class::setgain);
    Property(TJS_N("limit"), &Class::getlimit, &Class::setlimit);
    Property(TJS_N("clip"), &Class::getclip, &Class::setclip);
    Property(TJS_N("threshold"), &Class::getthreshold, &Class::setthreshold);
    Property(TJS_N("attack"), &Class::getattack, &Class::setattack);
    Property(TJS_N("release"), &Class::getrelease, &Class::setrelease);
    RawCallback(TJS_N("setGain"), &Class::setGainCallback, 0);
    RawCallback(TJS_N("setLimit"), &Class::setLimitCallback, 0);
    RawCallback(TJS_N("setParams"), &Class::setParamsCallback, 0);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS_DIFFER(Vocoder, VocoderCompat) {
    Factory(&VocoderCompat::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("formantShift"), &Class::getformantShift,
             &Class::setformantShift);
    Property(TJS_N("reactionTime"), &Class::getreactionTime,
             &Class::setreactionTime);
    Property(TJS_N("bands"), &Class::getbands, &Class::setbands);
    Property(TJS_N("filtersPerBand"), &Class::getfiltersPerBand,
             &Class::setfiltersPerBand);
    Property(TJS_N("oscillator"), &Class::getoscillator, &Class::setoscillator);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

NCB_REGISTER_CLASS_DIFFER(RingModulation, RingModulationCompat) {
    Factory(&RingModulationCompat::factory);
    RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);
    Property(TJS_N("effectMix"), &Class::geteffectMix, &Class::seteffectMix);
    Property(TJS_N("mix"), &Class::getmix, &Class::setmix);
    Property(TJS_N("oscillator"), &Class::getoscillator, &Class::setoscillator);
    Method(TJS_N("reset"), &Class::reset);
    Method(TJS_N("clear"), &Class::clear);
}

#define REGISTER_OSC_COMPAT_CLASS(Name)                                        \
    NCB_REGISTER_CLASS(Name) {                                                 \
        Factory(&Name::factory);                                               \
        RawCallback(TJS_N("interface"), &Class::getInterfaceProperty, 0, 0);   \
        Property(TJS_N("effectMix"), &Class::geteffectMix,                     \
                 &Class::seteffectMix);                                        \
        Property(TJS_N("mix"), &Class::getmix, &Class::setmix);                \
        Property(TJS_N("value"), &Class::getvalue, &Class::setvalue);          \
        Property(TJS_N("frequency"), &Class::getfrequency,                     \
                 &Class::setfrequency);                                        \
        Property(TJS_N("phase"), &Class::getphase, &Class::setphase);          \
        Property(TJS_N("amplitude"), &Class::getamplitude,                     \
                 &Class::setamplitude);                                        \
        Property(TJS_N("harmonics"), &Class::getharmonics,                     \
                 &Class::setharmonics);                                        \
        Property(TJS_N("oscillator"), &Class::getoscillator,                   \
                 &Class::setoscillator);                                       \
        Method(TJS_N("reset"), &Class::reset);                                 \
        Method(TJS_N("clear"), &Class::clear);                                 \
    }

REGISTER_OSC_COMPAT_CLASS(OscConst)
REGISTER_OSC_COMPAT_CLASS(OscMix)
REGISTER_OSC_COMPAT_CLASS(OscLoop)
REGISTER_OSC_COMPAT_CLASS(OscFilter)
REGISTER_OSC_COMPAT_CLASS(OscSineWave)
REGISTER_OSC_COMPAT_CLASS(OscNoise)
REGISTER_OSC_COMPAT_CLASS(OscModulate)
REGISTER_OSC_COMPAT_CLASS(OscBlit)
REGISTER_OSC_COMPAT_CLASS(OscBlitSaw)
REGISTER_OSC_COMPAT_CLASS(OscBlitSquare)
REGISTER_OSC_COMPAT_CLASS(MathAbs)
REGISTER_OSC_COMPAT_CLASS(MathConstAdd)
REGISTER_OSC_COMPAT_CLASS(MathConstMul)
#undef REGISTER_OSC_COMPAT_CLASS
