#include "tjsCommHead.h"

#include "TVPStorage.h"
#include "TVPWaveManager.h"
#include "WaveFormatConverter.h"
#include "ncbind/ncbind.hpp"
#include "tjsNative.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

#define NCB_MODULE_NAME TJS_N("wvdecoder.dll")

namespace
{

inline tjs_int64 ConvertSampleToInt16(int16_t s)
{
    return static_cast<tjs_int64>(s);
}

inline tjs_int64 ConvertSampleToInt16(float s)
{
    double v = static_cast<double>(s) * 32767.0;
    if (v > 32767.0)
        return 32767;
    if (v < -32768.0)
        return -32768;
    return static_cast<tjs_int64>(v < 0.0 ? (v - 0.5) : (v + 0.5));
}

inline float ConvertSampleToFloat(int16_t s)
{
    return static_cast<float>(static_cast<double>(s) / 32768.0);
}

inline float ConvertSampleToFloat(float s)
{
    return s;
}

inline double NormalizeSample(int16_t s)
{
    return static_cast<double>(s) * (1.0 / 32768.0);
}

inline double NormalizeSample(float s)
{
    return static_cast<double>(s);
}

inline tjs_int ClampToRange(tjs_int v, tjs_int lo, tjs_int hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

inline void NormalizeSliceRange(tjs_int totalSamples,
                                tjs_int startArg,
                                tjs_int countArg,
                                tjs_int& outStart,
                                tjs_int& outCount)
{
    if (totalSamples <= 0)
    {
        outStart = 0;
        outCount = 0;
        return;
    }

    tjs_int s = startArg < 0 ? (startArg + totalSamples) : startArg;
    tjs_int c = countArg < 0 ? (countArg + totalSamples) : countArg;

    if (s < 0)
    {
        c += s;
        s = 0;
    }
    if (s >= totalSamples || c <= 0)
    {
        outStart = 0;
        outCount = 0;
        return;
    }
    if (s + c > totalSamples)
    {
        c = totalSamples - s;
    }
    outStart = s;
    outCount = c;
}

inline void WriteU16LE(uint8_t* p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

inline void WriteU32LE(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

inline tjs_int ReadLayerIntProp(iTJSDispatch2* obj,
                                iTJSDispatch2* objthis,
                                const tjs_char* name,
                                tjs_int defaultVal = 0)
{
    tTJSVariant val;
    if (TJS_SUCCEEDED(obj->PropGet(0, name, nullptr, &val, objthis ? objthis : obj)))
    {
        if (val.Type() != tvtVoid)
            return static_cast<tjs_int>(val.AsInteger());
    }
    return defaultVal;
}

inline tjs_int64 ReadLayerInt64Prop(iTJSDispatch2* obj,
                                    iTJSDispatch2* objthis,
                                    const tjs_char* name,
                                    tjs_int64 defaultVal = 0)
{
    tTJSVariant val;
    if (TJS_SUCCEEDED(obj->PropGet(0, name, nullptr, &val, objthis ? objthis : obj)))
    {
        if (val.Type() != tvtVoid)
            return static_cast<tjs_int64>(val.AsInteger());
    }
    return defaultVal;
}

template<typename SampleT>
class WaveSoundDataImpl
{
public:
    static constexpr bool kIsFloat = std::is_same<SampleT, float>::value;

    WaveSoundDataImpl() = default;
    ~WaveSoundDataImpl() = default;

    static tjs_error factory(WaveSoundDataImpl** result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2*)
    {
        auto* self = new WaveSoundDataImpl();
        try
        {
            if (numparams > 0 && param[0] && param[0]->Type() != tvtVoid)
            {
                self->openImpl(*param[0]);
            }
        }
        catch (...)
        {
            delete self;
            throw;
        }
        *result = self;
        return TJS_S_OK;
    }

    static tjs_error openCallback(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        tjs_int ok = self->openImpl(*param[0]);
        if (result)
            *result = static_cast<tjs_int32>(ok);
        return TJS_S_OK;
    }

    void close()
    {
        std::vector<SampleT>().swap(data_);
        channels_ = 0;
        samples_ = 0;
        frequency_ = 0;
    }

    static tjs_error saveCallback(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        if (result)
            *result = static_cast<tjs_int32>(0);

        ttstr filename(*param[0]);
        bool saveFloat = false;
        if (numparams >= 2 && param[1] && param[1]->Type() != tvtVoid)
        {
            if (param[1]->Type() == tvtString)
            {
                ttstr fmtStr(*param[1]);
                if (fmtStr == TJS_N("wav"))
                {
                    saveFloat = false;
                }
                else if (fmtStr == TJS_N("fwav"))
                {
                    saveFloat = true;
                }
                else
                {
                    TVPThrowExceptionMessage(TJS_N("invalid save format: %1"), fmtStr);
                }
            }
            else
            {
                saveFloat = (param[1]->AsInteger() != 0);
            }
        }

        if (!self->saveImpl(filename, saveFloat))
        {
            TVPThrowExceptionMessage(TJS_N("save failure: %1"), filename);
        }

        if (result)
            *result = static_cast<tjs_int32>(1);
        return TJS_S_OK;
    }

    static tjs_error getSampleCallback(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        tjs_int pos = static_cast<tjs_int>(param[0]->AsInteger());
        tjs_int ch = (numparams >= 2 && param[1] && param[1]->Type() != tvtVoid)
                       ? static_cast<tjs_int>(param[1]->AsInteger())
                       : 0;

        if (pos < 0)
            pos += self->samples_;

        if (pos < 0 || pos >= self->samples_ || ch < 0 || ch >= self->channels_)
        {
            if (result)
                result->Clear();
            return TJS_S_OK;
        }

        const size_t idx =
            static_cast<size_t>(pos) * static_cast<size_t>(self->channels_) +
            static_cast<size_t>(ch);
        if (idx >= self->data_.size())
        {
            if (result)
                result->Clear();
            return TJS_S_OK;
        }

        if (result)
            assignVariantFromSample(*result, self->data_[idx]);
        return TJS_S_OK;
    }

    static tjs_error setSampleCallback(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;

        tjs_int pos = static_cast<tjs_int>(param[0]->AsInteger());
        tjs_int ch = (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
                       ? static_cast<tjs_int>(param[2]->AsInteger())
                       : 0;

        if (pos < 0)
            pos += self->samples_;

        if (pos < 0 || pos >= self->samples_ || ch < 0 || ch >= self->channels_)
        {
            if (result)
                result->Clear();
            return TJS_S_OK;
        }

        const size_t idx =
            static_cast<size_t>(pos) * static_cast<size_t>(self->channels_) +
            static_cast<size_t>(ch);
        if (idx >= self->data_.size())
        {
            if (result)
                result->Clear();
            return TJS_S_OK;
        }

        if (result)
            assignVariantFromSample(*result, self->data_[idx]);

        self->data_[idx] = sampleFromVariant(*param[1]);
        return TJS_S_OK;
    }

    static tjs_error foreachCallback(tTJSVariant* result,
                                     tjs_int numparams,
                                     tTJSVariant** param,
                                     iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        if (result)
            result->Clear();

        if (!param[0] || param[0]->Type() != tvtObject || self->channels_ <= 0 ||
            self->samples_ <= 0)
        {
            return TJS_S_OK;
        }

        tjs_int startArg = (numparams >= 2 && param[1] && param[1]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[1]->AsInteger())
                             : 0;
        tjs_int countArg = (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[2]->AsInteger())
                             : self->samples_;

        tjs_int start = 0;
        tjs_int count = 0;
        NormalizeSliceRange(self->samples_, startArg, countArg, start, count);
        if (count <= 0)
            return TJS_S_OK;

        tTJSVariantClosure closure = param[0]->AsObjectClosureNoAddRef();
        tTJSVariant argPos;
        tTJSVariant argVal;
        tTJSVariant argCh;
        tTJSVariant* args[3] = {&argPos, &argVal, &argCh};

        const tjs_int end = start + count;
        for (tjs_int frame = start; frame < end; ++frame)
        {
            argPos = static_cast<tjs_int32>(frame);
            for (tjs_int ch = 0; ch < self->channels_; ++ch)
            {
                const size_t idx =
                    static_cast<size_t>(frame) * static_cast<size_t>(self->channels_) +
                    static_cast<size_t>(ch);
                if (idx >= self->data_.size())
                    return TJS_S_OK;

                assignVariantFromSample(argVal, self->data_[idx]);
                argCh = static_cast<tjs_int32>(ch);

                tTJSVariant cbResult;
                tjs_error err = closure.FuncCall(0, nullptr, nullptr, &cbResult, 3, args, nullptr);
                if (TJS_FAILED(err))
                    return err;

                if (cbResult.Type() == tvtObject)
                {
                    if (result)
                        *result = cbResult;
                    return TJS_S_OK;
                }
                if (cbResult.Type() != tvtVoid)
                {
                    self->data_[idx] = sampleFromVariant(cbResult);
                }
            }
        }
        return TJS_S_OK;
    }

    static tjs_error getLipSyncCallback(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;

        tjs_int stepFrames = static_cast<tjs_int>(param[1]->AsInteger());
        tjs_int startArg = (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[2]->AsInteger())
                             : 0;
        tjs_int countArg = (numparams >= 4 && param[3] && param[3]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[3]->AsInteger())
                             : self->samples_;

        tjs_int start = 0;
        tjs_int count = 0;
        NormalizeSliceRange(self->samples_, startArg, countArg, start, count);

        if (count <= 0 || stepFrames <= 0 || self->channels_ <= 0 || !param[0] ||
            param[0]->Type() != tvtObject)
        {
            if (result)
                *result = static_cast<tjs_int32>(0);
            return TJS_S_OK;
        }

        tTJSVariantClosure closure = param[0]->AsObjectClosureNoAddRef();
        tTJSVariant argIndex;
        tTJSVariant argPower;
        tTJSVariant* args[2] = {&argIndex, &argPower};

        tjs_int stepIdx = 0;
        const tjs_int end = start + count;
        for (tjs_int frame = start; frame < end; frame += stepFrames)
        {
            const tjs_int chunkEnd = std::min(end, frame + stepFrames);
            double maxPower = 0.0;
            for (tjs_int f = frame; f < chunkEnd; ++f)
            {
                const size_t base =
                    static_cast<size_t>(f) * static_cast<size_t>(self->channels_);
                for (tjs_int ch = 0; ch < self->channels_; ++ch)
                {
                    if (base + static_cast<size_t>(ch) >= self->data_.size())
                        break;
                    const double n =
                        NormalizeSample(self->data_[base + static_cast<size_t>(ch)]);
                    const double p = n * n;
                    if (p > maxPower)
                        maxPower = p;
                }
            }

            argIndex = static_cast<tjs_int32>(stepIdx);
            argPower = static_cast<tjs_real>(maxPower);
            tjs_error err = closure.FuncCall(0, nullptr, nullptr, nullptr, 2, args, nullptr);
            if (TJS_FAILED(err))
                return err;
            ++stepIdx;
        }

        if (result)
            *result = static_cast<tjs_int32>(stepIdx);
        return TJS_S_OK;
    }

    static tjs_error makeThumbnailCallback(tTJSVariant* result,
                                           tjs_int numparams,
                                           tTJSVariant** param,
                                           iTJSDispatch2* objthis)
    {
        WaveSoundDataImpl* self =
            ncbInstanceAdaptor<WaveSoundDataImpl>::GetNativeInstance(objthis, true);
        if (!self)
            return TJS_E_NATIVECLASSCRASH;
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;

        if (result)
            result->Clear();

        if (!param[0] || param[0]->Type() != tvtObject)
            return TJS_E_INVALIDPARAM;

        tTJSVariantClosure layerClo = param[0]->AsObjectClosureNoAddRef();
        if (!layerClo.Object)
            return TJS_E_INVALIDPARAM;

        const tjs_int hasImage =
            ReadLayerIntProp(layerClo.Object, layerClo.ObjThis, TJS_N("hasImage"), 0);
        const tjs_int width =
            ReadLayerIntProp(layerClo.Object, layerClo.ObjThis, TJS_N("imageWidth"), 0);
        const tjs_int height =
            ReadLayerIntProp(layerClo.Object, layerClo.ObjThis, TJS_N("imageHeight"), 0);
        const tjs_int pitch = ReadLayerIntProp(
            layerClo.Object, layerClo.ObjThis, TJS_N("mainImageBufferPitch"), 0);
        const tjs_int64 bufAddr = ReadLayerInt64Prop(
            layerClo.Object, layerClo.ObjThis, TJS_N("mainImageBufferForWrite"), 0);

        if (hasImage == 0 || width <= 0 || height <= 0 || pitch == 0 || bufAddr == 0)
            return TJS_E_INVALIDPARAM;

        auto* baseBytes = reinterpret_cast<uint8_t*>(static_cast<intptr_t>(bufAddr));
        const uint32_t fgColor =
            static_cast<uint32_t>(static_cast<uint64_t>(param[1]->AsInteger()));

        tjs_int ch = (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
                       ? static_cast<tjs_int>(param[2]->AsInteger())
                       : -1;
        if (ch >= self->channels_)
            ch = -1;

        tjs_int startArg = (numparams >= 4 && param[3] && param[3]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[3]->AsInteger())
                             : 0;
        tjs_int countArg = (numparams >= 5 && param[4] && param[4]->Type() != tvtVoid)
                             ? static_cast<tjs_int>(param[4]->AsInteger())
                             : self->samples_;

        bool hasBgColor = false;
        uint32_t bgColor = 0;
        if (numparams >= 6 && param[5] && param[5]->Type() == tvtInteger)
        {
            const tjs_int64 bgRaw = param[5]->AsInteger();
            if (bgRaw >= 0)
            {
                hasBgColor = true;
                bgColor = static_cast<uint32_t>(static_cast<uint64_t>(bgRaw));
            }
        }

        tjs_int start = 0;
        tjs_int count = 0;
        NormalizeSliceRange(self->samples_, startArg, countArg, start, count);

        tjs_int drawnCols = 0;
        if (count > 0 && self->channels_ > 0 && !self->data_.empty())
        {
            const tjs_int numCols = std::min(count, width);
            tjs_int acc = count / 2;
            tjs_int x = 0;
            double minNorm = 0.0;
            double maxNorm = 0.0;

            const tjs_int end = start + count;
            for (tjs_int f = start; f < end && x < numCols; ++f)
            {
                const size_t base =
                    static_cast<size_t>(f) * static_cast<size_t>(self->channels_);
                if (ch >= 0)
                {
                    if (base + static_cast<size_t>(ch) < self->data_.size())
                    {
                        const double v =
                            NormalizeSample(self->data_[base + static_cast<size_t>(ch)]);
                        if (v < minNorm)
                            minNorm = v;
                        if (v > maxNorm)
                            maxNorm = v;
                    }
                }
                else
                {
                    for (tjs_int c = 0; c < self->channels_; ++c)
                    {
                        if (base + static_cast<size_t>(c) >= self->data_.size())
                            break;
                        const double v =
                            NormalizeSample(self->data_[base + static_cast<size_t>(c)]);
                        if (v < minNorm)
                            minNorm = v;
                        if (v > maxNorm)
                            maxNorm = v;
                    }
                }

                acc += numCols;
                if (acc >= count)
                {
                    acc -= count;
                    tjs_int y0 = static_cast<tjs_int>(
                        std::floor((minNorm * 0.5 + 0.5) * static_cast<double>(height)));
                    tjs_int y1 = static_cast<tjs_int>(
                        std::floor((maxNorm * 0.5 + 0.5) * static_cast<double>(height)));
                    y0 = ClampToRange(y0, 0, height - 1);
                    y1 = ClampToRange(y1, 0, height - 1);
                    if (y0 > y1)
                        std::swap(y0, y1);

                    for (tjs_int y = y0; y <= y1; ++y)
                    {
                        auto* row = reinterpret_cast<uint32_t*>(
                            baseBytes + static_cast<std::ptrdiff_t>(y) * pitch);
                        row[x] = fgColor;
                    }

                    ++x;
                    minNorm = 0.0;
                    maxNorm = 0.0;
                }
            }
            drawnCols = x;
        }

        if (hasBgColor && drawnCols < width)
        {
            for (tjs_int y = 0; y < height; ++y)
            {
                auto* row = reinterpret_cast<uint32_t*>(
                    baseBytes + static_cast<std::ptrdiff_t>(y) * pitch);
                for (tjs_int x = drawnCols; x < width; ++x)
                {
                    row[x] = bgColor;
                }
            }
        }

        return TJS_S_OK;
    }

    tjs_int32 getChannels() const { return channels_; }

    void setChannels(tjs_int32 newCh)
    {
        if (newCh > 0)
        {
            const tjs_int32 keptSamples = samples_;
            const tjs_int32 keptFreq = frequency_;
            channels_ = newCh;
            samples_ = keptSamples;
            frequency_ = keptFreq;
            data_.assign(static_cast<size_t>(samples_) * static_cast<size_t>(channels_),
                         SampleT(0));
        }
        else
        {
            close();
        }
    }

    tjs_int32 getFrequency() const { return frequency_; }

    void setFrequency(tjs_int32 newFreq)
    {
        frequency_ = newFreq;
        samples_ = (channels_ > 0)
                     ? static_cast<tjs_int32>(data_.size() / static_cast<size_t>(channels_))
                     : 0;
    }

    tjs_int32 getSamples() const { return samples_; }

    void setSamples(tjs_int32 newSamples)
    {
        if (newSamples < 0)
            newSamples += samples_;
        if (newSamples < 0)
            newSamples = 0;
        samples_ = newSamples;
        if (channels_ > 0)
        {
            data_.resize(static_cast<size_t>(samples_) * static_cast<size_t>(channels_),
                         SampleT(0));
        }
        else
        {
            data_.clear();
        }
    }

    tjs_real getTotalTime() const
    {
        if (frequency_ <= 0)
            return 0.0;
        return static_cast<tjs_real>(samples_) * 1000.0 / static_cast<tjs_real>(frequency_);
    }

    tTVInteger getFormat() const
    {
        const uint64_t freqBits = static_cast<uint64_t>(static_cast<uint32_t>(frequency_)) << 32;
        const uint64_t chBits = static_cast<uint64_t>(static_cast<uint8_t>(channels_)) << 24;
        const uint64_t fmtBits = kIsFloat ? 0x10020ULL : 0x10ULL;
        return static_cast<tTVInteger>(freqBits | chBits | fmtBits);
    }

    tTVInteger getRawData() const
    {
        return static_cast<tTVInteger>(reinterpret_cast<intptr_t>(data_.data()));
    }

private:
    static void assignVariantFromSample(tTJSVariant& out, int16_t s)
    {
        out = static_cast<tjs_int32>(s);
    }

    static void assignVariantFromSample(tTJSVariant& out, float s)
    {
        out = static_cast<tjs_real>(s);
    }

    static SampleT sampleFromVariant(const tTJSVariant& v)
    {
        if (v.Type() == tvtVoid)
            return SampleT(0);
        if constexpr (kIsFloat)
        {
            return static_cast<float>(v.AsReal());
        }
        else
        {
            return static_cast<int16_t>(v.AsInteger());
        }
    }

    tjs_int openImpl(const tTJSVariant& arg)
    {
        ttstr filename(arg);
        close();

        try
        {
            std::unique_ptr<tTJSBinaryStream> probe(TVPCreateStream(filename, TJS_BS_READ));
            if (!probe)
                TVPThrowExceptionMessage(TJS_N("cannot file open: %1"), filename);
        }
        catch (...)
        {
            TVPThrowExceptionMessage(TJS_N("cannot file open: %1"), filename);
        }

        std::unique_ptr<tTVPWaveDecoder> decoder;
        try
        {
            decoder.reset(TVPCreateWaveDecoder(filename));
        }
        catch (...)
        {
            TVPThrowExceptionMessage(TJS_N("unknown file format: %1"), filename);
        }

        if (!decoder)
        {
            TVPThrowExceptionMessage(TJS_N("unknown file format: %1"), filename);
        }

        tTVPWaveFormat fmt{};
        decoder->GetFormat(fmt);
        if (fmt.Channels == 0 || fmt.SamplesPerSec == 0 || fmt.BytesPerSample == 0)
        {
            TVPThrowExceptionMessage(TJS_N("cannot decode: %1"), filename);
        }

        if (fmt.TotalSamples > 0)
        {
            data_.reserve(static_cast<size_t>(fmt.TotalSamples) * fmt.Channels);
        }

        constexpr tjs_uint kChunkFrames = 4096;
        const size_t rawFrameBytes =
            static_cast<size_t>(fmt.Channels) * static_cast<size_t>(fmt.BytesPerSample);
        std::vector<uint8_t> rawBuf(kChunkFrames * rawFrameBytes);

        for (;;)
        {
            tjs_uint rendered = 0;
            const bool more = decoder->Render(rawBuf.data(), kChunkFrames, rendered);
            if (rendered > 0)
            {
                const size_t oldSize = data_.size();
                data_.resize(oldSize + static_cast<size_t>(rendered) * fmt.Channels);
                if constexpr (kIsFloat)
                {
                    TVPConvertPCMToFloat(data_.data() + oldSize,
                                         rawBuf.data(),
                                         fmt,
                                         static_cast<tjs_int>(rendered));
                }
                else
                {
                    TVPConvertPCMTo16bits(data_.data() + oldSize,
                                          rawBuf.data(),
                                          fmt,
                                          static_cast<tjs_int>(rendered),
                                          false);
                }
            }
            if (!more || rendered == 0)
                break;
        }

        channels_ = static_cast<tjs_int32>(fmt.Channels);
        frequency_ = static_cast<tjs_int32>(fmt.SamplesPerSec);
        samples_ = (channels_ > 0)
                     ? static_cast<tjs_int32>(data_.size() / static_cast<size_t>(channels_))
                     : 0;
        return 1;
    }

    bool saveImpl(const ttstr& filename, bool saveFloat)
    {
        if (channels_ <= 0 || frequency_ <= 0 ||
            data_.size() != static_cast<size_t>(samples_) * static_cast<size_t>(channels_))
        {
            return false;
        }

        std::unique_ptr<tTJSBinaryStream> stream;
        try
        {
            stream.reset(TVPCreateStream(filename, TJS_BS_WRITE));
        }
        catch (...)
        {
            return false;
        }
        if (!stream)
            return false;

        const uint16_t outBytesPerSample = saveFloat ? 4 : 2;
        const uint16_t outBitsPerSample = saveFloat ? 32 : 16;
        const uint16_t outFormatTag = saveFloat ? 3 : 1;
        const uint64_t totalCount =
            static_cast<uint64_t>(samples_) * static_cast<uint64_t>(channels_);
        const uint64_t dataBytes64 = totalCount * outBytesPerSample;
        if (dataBytes64 > 0xFFFFFFFFULL - 36ULL)
            return false;

        const uint32_t dataBytes = static_cast<uint32_t>(dataBytes64);
        const uint16_t blockAlign =
            static_cast<uint16_t>(static_cast<uint16_t>(channels_) * outBytesPerSample);
        const uint32_t byteRate =
            static_cast<uint32_t>(frequency_) * static_cast<uint32_t>(blockAlign);

        uint8_t header[44]{};
        std::memcpy(header + 0, "RIFF", 4);
        WriteU32LE(header + 4, 36U + dataBytes);
        std::memcpy(header + 8, "WAVE", 4);
        std::memcpy(header + 12, "fmt ", 4);
        WriteU32LE(header + 16, 16U);
        WriteU16LE(header + 20, outFormatTag);
        WriteU16LE(header + 22, static_cast<uint16_t>(channels_));
        WriteU32LE(header + 24, static_cast<uint32_t>(frequency_));
        WriteU32LE(header + 28, byteRate);
        WriteU16LE(header + 32, blockAlign);
        WriteU16LE(header + 34, outBitsPerSample);
        std::memcpy(header + 36, "data", 4);
        WriteU32LE(header + 40, dataBytes);

        try
        {
            stream->WriteBuffer(header, sizeof(header));
            if (!data_.empty())
            {
                if (saveFloat)
                {
                    if constexpr (kIsFloat)
                    {
                        stream->WriteBuffer(data_.data(), dataBytes);
                    }
                    else
                    {
                        std::vector<float> tmp(data_.size());
                        for (size_t i = 0; i < data_.size(); ++i)
                            tmp[i] = ConvertSampleToFloat(data_[i]);
                        stream->WriteBuffer(tmp.data(), dataBytes);
                    }
                }
                else
                {
                    if constexpr (!kIsFloat)
                    {
                        stream->WriteBuffer(data_.data(), dataBytes);
                    }
                    else
                    {
                        std::vector<int16_t> tmp(data_.size());
                        for (size_t i = 0; i < data_.size(); ++i)
                            tmp[i] = static_cast<int16_t>(ConvertSampleToInt16(data_[i]));
                        stream->WriteBuffer(tmp.data(), dataBytes);
                    }
                }
            }
        }
        catch (...)
        {
            return false;
        }
        return true;
    }

    tjs_int32 channels_ = 0;
    tjs_int32 frequency_ = 0;
    tjs_int32 samples_ = 0;
    std::vector<SampleT> data_;
};

using WaveSoundDataS16 = WaveSoundDataImpl<int16_t>;
using WaveSoundDataF32 = WaveSoundDataImpl<float>;

class WaveSoundData
{
public:
    static tjs_error factory(WaveSoundData** result,
                             tjs_int,
                             tTJSVariant**,
                             iTJSDispatch2*)
    {
        if (result)
            *result = nullptr;
        return TJS_E_FAIL;
    }
};

} // namespace

NCB_REGISTER_SUBCLASS(WaveSoundDataS16)
{
    Factory(&WaveSoundDataS16::factory);
    RawCallback(TJS_N("open"), &WaveSoundDataS16::openCallback, 0);
    Method(TJS_N("close"), &WaveSoundDataS16::close);
    RawCallback(TJS_N("save"), &WaveSoundDataS16::saveCallback, 0);
    RawCallback(TJS_N("getSample"), &WaveSoundDataS16::getSampleCallback, 0);
    RawCallback(TJS_N("setSample"), &WaveSoundDataS16::setSampleCallback, 0);
    RawCallback(TJS_N("foreach"), &WaveSoundDataS16::foreachCallback, 0);
    RawCallback(TJS_N("getLipSync"), &WaveSoundDataS16::getLipSyncCallback, 0);
    RawCallback(TJS_N("makeThumbnail"), &WaveSoundDataS16::makeThumbnailCallback, 0);
    Property(TJS_N("channels"), &WaveSoundDataS16::getChannels, &WaveSoundDataS16::setChannels);
    Property(TJS_N("frequency"), &WaveSoundDataS16::getFrequency, &WaveSoundDataS16::setFrequency);
    Property(TJS_N("samples"), &WaveSoundDataS16::getSamples, &WaveSoundDataS16::setSamples);
    Property(TJS_N("totalTime"), &WaveSoundDataS16::getTotalTime, (int)0);
    Property(TJS_N("format"), &WaveSoundDataS16::getFormat, (int)0);
    Property(TJS_N("rawdata"), &WaveSoundDataS16::getRawData, (int)0);
}

NCB_REGISTER_SUBCLASS(WaveSoundDataF32)
{
    Factory(&WaveSoundDataF32::factory);
    RawCallback(TJS_N("open"), &WaveSoundDataF32::openCallback, 0);
    Method(TJS_N("close"), &WaveSoundDataF32::close);
    RawCallback(TJS_N("save"), &WaveSoundDataF32::saveCallback, 0);
    RawCallback(TJS_N("getSample"), &WaveSoundDataF32::getSampleCallback, 0);
    RawCallback(TJS_N("setSample"), &WaveSoundDataF32::setSampleCallback, 0);
    RawCallback(TJS_N("foreach"), &WaveSoundDataF32::foreachCallback, 0);
    RawCallback(TJS_N("getLipSync"), &WaveSoundDataF32::getLipSyncCallback, 0);
    RawCallback(TJS_N("makeThumbnail"), &WaveSoundDataF32::makeThumbnailCallback, 0);
    Property(TJS_N("channels"), &WaveSoundDataF32::getChannels, &WaveSoundDataF32::setChannels);
    Property(TJS_N("frequency"), &WaveSoundDataF32::getFrequency, &WaveSoundDataF32::setFrequency);
    Property(TJS_N("samples"), &WaveSoundDataF32::getSamples, &WaveSoundDataF32::setSamples);
    Property(TJS_N("totalTime"), &WaveSoundDataF32::getTotalTime, (int)0);
    Property(TJS_N("format"), &WaveSoundDataF32::getFormat, (int)0);
    Property(TJS_N("rawdata"), &WaveSoundDataF32::getRawData, (int)0);
}

NCB_REGISTER_CLASS(WaveSoundData)
{
    Factory(&WaveSoundData::factory);
    NCB_SUBCLASS(S16, WaveSoundDataS16);
    NCB_SUBCLASS(F32, WaveSoundDataF32);
}
