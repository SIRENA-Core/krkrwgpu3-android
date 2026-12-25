//---------------------------------------------------------------------------
// wumultitrack.cpp
// Multi-track (.mtrk / .mchx) audio mixer & decoder plugin for krkrwgpu3.
// Reverse-engineered from wumultitrack.dll (Wamsoft MultiTrack Plug-in).
//---------------------------------------------------------------------------

#include "ncbind/ncbind.hpp"
#include "TVPWaveManager.h"
#include "TVPStorage.h"
#include "TVPDebug.h"
#include "TVPMsg.h"
#include "TVPSettings.h"

#include "opus/opusfile.h"
#include "vorbis/vorbisfile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("wumultitrack.dll")

namespace
{

//---------------------------------------------------------------------------
// Forward declarations & string / path helpers
//---------------------------------------------------------------------------
class MultiTrackDecoder;

ttstr ToLowerString(const ttstr& s)
{
    ttstr out(s);
    out.ToLowerCase();
    return out;
}

bool SafeStorageExists(const ttstr& path)
{
    if (path.IsEmpty())
        return false;
    try
    {
        return TVPIsExistentStorage(path);
    }
    catch (...)
    {
        return false;
    }
}

ttstr ExtractDirectoryPrefix(const ttstr& url)
{
    const tjs_char* str = url.c_str();
    tjs_int len = url.length();
    tjs_int cut = 0;
    for (tjs_int i = len - 1; i >= 0; --i)
    {
        tjs_char ch = str[i];
        if (ch == TJS_W('/') || ch == TJS_W('\\') || ch == TJS_W('>'))
        {
            cut = i + 1;
            break;
        }
    }
    return ttstr(str, cut);
}

ttstr ExtractFileName(const ttstr& url)
{
    const tjs_char* str = url.c_str();
    tjs_int len = url.length();
    tjs_int start = 0;
    for (tjs_int i = len - 1; i >= 0; --i)
    {
        tjs_char ch = str[i];
        if (ch == TJS_W('/') || ch == TJS_W('\\') || ch == TJS_W('>'))
        {
            start = i + 1;
            break;
        }
    }
    return ttstr(str + start);
}

ttstr ExtractFileExt(const ttstr& filename)
{
    const tjs_char* str = filename.c_str();
    tjs_int len = filename.length();
    for (tjs_int i = len - 1; i >= 0; --i)
    {
        tjs_char ch = str[i];
        if (ch == TJS_W('/') || ch == TJS_W('\\') || ch == TJS_W('>'))
            break;
        if (ch == TJS_W('.'))
            return ttstr(str + i);
    }
    return ttstr();
}

ttstr StripFileExt(const ttstr& filename)
{
    const tjs_char* str = filename.c_str();
    tjs_int len = filename.length();
    for (tjs_int i = len - 1; i >= 0; --i)
    {
        tjs_char ch = str[i];
        if (ch == TJS_W('/') || ch == TJS_W('\\') || ch == TJS_W('>'))
            break;
        if (ch == TJS_W('.'))
            return ttstr(str, i);
    }
    return filename;
}

std::vector<ttstr> SplitString(const ttstr& s, tjs_char delim)
{
    std::vector<ttstr> parts;
    const tjs_char* p = s.c_str();
    tjs_int len = s.length();
    tjs_int start = 0;
    for (tjs_int i = 0; i < len; ++i)
    {
        if (p[i] == delim)
        {
            parts.emplace_back(p + start, i - start);
            start = i + 1;
        }
    }
    parts.emplace_back(p + start, len - start);
    return parts;
}

bool ParseInt32(const ttstr& s, tjs_int32& out)
{
    if (s.IsEmpty())
        return false;
    tjs_char* endptr = nullptr;
    long val = std::strtol(s.c_str(), &endptr, 10);
    if (endptr == s.c_str())
        return false;
    out = static_cast<tjs_int32>(val);
    return true;
}

bool ParseFloat32(const ttstr& s, float& out)
{
    if (s.IsEmpty())
        return false;
    std::string utf8 = s.AsStdString();
    char* endptr = nullptr;
    float val = std::strtof(utf8.c_str(), &endptr);
    if (endptr == utf8.c_str())
        return false;
    out = val;
    return true;
}

// Read entire text stream into lines (supports UTF-16LE BOM and UTF-8 BOM/plain).
bool ReadStreamLines(tTJSBinaryStream* stream, std::vector<ttstr>& outLines)
{
    outLines.clear();
    if (!stream)
        return false;

    tjs_uint64 rawSize = stream->GetSize();
    if (rawSize == 0)
        return true;

    std::vector<tjs_uint8> bytes(static_cast<size_t>(rawSize));
    tjs_uint readBytes = stream->Read(bytes.data(), static_cast<tjs_uint>(bytes.size()));
    if (readBytes == 0)
        return true;
    bytes.resize(readBytes);

    ttstr text;
    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
    {
        size_t u16Count = (bytes.size() - 2) / 2;
        std::vector<tjs_char> buf(u16Count + 1, 0);
        for (size_t i = 0; i < u16Count; ++i)
        {
            tjs_uint16 lo = bytes[2 + i * 2];
            tjs_uint16 hi = bytes[2 + i * 2 + 1];
            buf[i] = static_cast<tjs_char>(lo | (hi << 8));
        }
        text = ttstr(buf.data(), static_cast<tjs_int>(u16Count));
    }
    else
    {
        size_t offset = 0;
        if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
            offset = 3;
        std::string utf8(reinterpret_cast<const char*>(bytes.data() + offset),
                         bytes.size() - offset);
        text = ttstr(utf8.c_str());
    }

    const tjs_char* p = text.c_str();
    tjs_int len = text.length();
    tjs_int lineStart = 0;
    for (tjs_int i = 0; i < len; ++i)
    {
        if (p[i] == TJS_W('\n'))
        {
            tjs_int lineEnd = i;
            while (lineEnd > lineStart && p[lineEnd - 1] == TJS_W('\r'))
                --lineEnd;
            outLines.emplace_back(p + lineStart, lineEnd - lineStart);
            lineStart = i + 1;
        }
    }
    if (lineStart < len)
    {
        tjs_int lineEnd = len;
        while (lineEnd > lineStart && p[lineEnd - 1] == TJS_W('\r'))
            --lineEnd;
        outLines.emplace_back(p + lineStart, lineEnd - lineStart);
    }
    return true;
}

//---------------------------------------------------------------------------
// SystemArgumentQueryGain (mtbiOPUS / mtbiVORBIS)
//---------------------------------------------------------------------------
class SystemArgumentQueryGain
{
public:
    enum ReplayGainMode
    {
        rgHeader = 0,
        rgTrack = 1,
        rgAlbum = 2
    };

    SystemArgumentQueryGain(const tjs_char* gainOpt, const tjs_char* rgOpt)
        : mGainOpt(gainOpt),
          mRgOpt(rgOpt),
          mGlobalGainDb(0.0f),
          mLastLoggedGainDb(0.0f),
          mReplayGainMode(rgHeader)
    {
    }

    void SetCallback(tTJSVariant* var)
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (var && var->Type() == tvtObject)
            mCallback = var->AsObjectClosure();
        else
            mCallback = tTJSVariantClosure();
    }

    void ClearCallback()
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mCallback = tTJSVariantClosure();
    }

    int QueryGain(const tjs_char* url, float& outGainDb)
    {
        tTJSVariant gainVar;
        if (TVPGetCommandLine(mGainOpt, &gainVar))
        {
            float val = static_cast<float>(gainVar.AsReal());
            if (val != mLastLoggedGainDb)
            {
                mLastLoggedGainDb = val;
                mGlobalGainDb = val;
                float pct = std::pow(10.0f, val / 20.0f) * 100.0f;
                char valText[32];
                std::snprintf(valText, sizeof(valText), "%.2f", val);
                TVPAddLog(TVPFormatMessage(TJS_N("Setting global gain to %1dB (%2%%)"),
                                           ttstr(valText),
                                           ttstr(static_cast<tjs_int>(std::lround(pct)))));
            }
            else
            {
                mGlobalGainDb = val;
            }
        }
        else
        {
            mGlobalGainDb = 0.0f;
        }

        tTJSVariant rgVar;
        if (TVPGetCommandLine(mRgOpt, &rgVar))
        {
            const tjs_char* rgStr = rgVar.GetString();
            tjs_char ch = (rgStr && rgStr[0]) ? rgStr[0] : 0;
            if (ch == TJS_W('A') || ch == TJS_W('a'))
                mReplayGainMode = rgAlbum;
            else if (ch == TJS_W('T') || ch == TJS_W('t'))
                mReplayGainMode = rgTrack;
            else if (ch == TJS_W('N') || ch == TJS_W('n'))
                mReplayGainMode = rgHeader;
        }
        else
        {
            mReplayGainMode = rgHeader;
        }

        outGainDb = mGlobalGainDb;

        tTJSVariantClosure cbCopy;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            cbCopy = mCallback;
        }
        if (cbCopy.Object)
        {
            tTJSVariant urlVar(url ? url : TJS_N(""));
            tTJSVariant* params[] = { &urlVar };
            tTJSVariant res;
            if (TJS_SUCCEEDED(cbCopy.FuncCall(0, nullptr, nullptr, &res, 1, params, nullptr)))
            {
                tTJSVariantType t = res.Type();
                if (t == tvtInteger || t == tvtReal)
                    outGainDb += static_cast<float>(res.AsReal());
            }
        }

        return mReplayGainMode;
    }

private:
    const tjs_char* mGainOpt;
    const tjs_char* mRgOpt;
    float mGlobalGainDb;
    float mLastLoggedGainDb;
    int mReplayGainMode;
    std::mutex mMutex;
    tTJSVariantClosure mCallback;
};

static SystemArgumentQueryGain gGainOpus(TJS_N("-opus_gain"), TJS_N("-opus_rg"));
static SystemArgumentQueryGain gGainVorbis(TJS_N("-vorbis_gain"), TJS_N("-vorbis_rg"));

//---------------------------------------------------------------------------
// Builtin Over8chSupportOpusDecoder & SimpleVorbisDecoder
//---------------------------------------------------------------------------
class BuiltinOpusDecoder : public tTVPWaveDecoder
{
public:
    BuiltinOpusDecoder() : mInputFile(nullptr), mStream(nullptr)
    {
        std::memset(&mFormat, 0, sizeof(mFormat));
    }

    ~BuiltinOpusDecoder() override
    {
        Close();
    }

    bool Open(const ttstr& storagename)
    {
        Close();
        mStream = TVPCreateStream(storagename, TJS_BS_READ);
        if (!mStream)
            return false;

        OpusFileCallbacks callbacks{};
        callbacks.read = ReadFunc;
        callbacks.seek = SeekFunc;
        callbacks.tell = TellFunc;
        callbacks.close = nullptr;

        int err = 0;
        mInputFile = op_open_callbacks(this, &callbacks, nullptr, 0, &err);
        if (err != 0 || !mInputFile)
        {
            Close();
            return false;
        }

        const OpusHead* head = op_head(mInputFile, -1);
        if (!head || head->channel_count <= 0)
        {
            Close();
            return false;
        }

        ogg_int64_t pcmTotal = op_pcm_total(mInputFile, -1);
        mFormat.SamplesPerSec = 48000;
        mFormat.Channels = static_cast<tjs_uint>(head->channel_count);
        mFormat.BitsPerSample = 32;
        mFormat.BytesPerSample = 4;
        mFormat.IsFloat = true;
        mFormat.SpeakerConfig = 0;
        mFormat.TotalSamples = (pcmTotal > 0) ? static_cast<tjs_uint64>(pcmTotal) : 0;
        mFormat.TotalTime = (pcmTotal > 0) ? static_cast<tjs_uint64>(pcmTotal * 1000 / 48000) : 0;
        mFormat.Seekable = op_seekable(mInputFile) != 0;

        float gainDb = 0.0f;
        int rgMode = gGainOpus.QueryGain(storagename.c_str(), gainDb);
        int gainType = OP_HEADER_GAIN;
        if (rgMode == SystemArgumentQueryGain::rgTrack)
            gainType = OP_TRACK_GAIN;
        else if (rgMode == SystemArgumentQueryGain::rgAlbum)
            gainType = OP_ALBUM_GAIN;

        op_set_gain_offset(mInputFile, gainType, static_cast<opus_int32>(gainDb * 256.0f));
        return true;
    }

    void GetFormat(tTVPWaveFormat& format) override
    {
        format = mFormat;
    }

    bool Render(void* buf, tjs_uint bufsamplelen, tjs_uint& rendered) override
    {
        rendered = 0;
        if (!mInputFile)
            return false;

        float* dst = static_cast<float*>(buf);
        tjs_uint channels = mFormat.Channels;
        tjs_uint totalSamplesRemain = bufsamplelen;
        while (totalSamplesRemain > 0)
        {
            int ret = op_read_float(
                mInputFile, dst, static_cast<int>(totalSamplesRemain * channels), nullptr);
            if (ret == OP_HOLE)
                continue;
            if (ret <= 0)
                break;

            tjs_uint got = static_cast<tjs_uint>(ret);
            rendered += got;
            dst += got * channels;
            totalSamplesRemain -= got;
        }
        return rendered != 0;
    }

    bool SetPosition(tjs_uint64 samplepos) override
    {
        if (!mInputFile)
            return false;
        return op_pcm_seek(mInputFile, static_cast<ogg_int64_t>(samplepos)) == 0;
    }

private:
    void Close()
    {
        if (mInputFile)
        {
            op_free(mInputFile);
            mInputFile = nullptr;
        }
        if (mStream)
        {
            delete mStream;
            mStream = nullptr;
        }
    }

    static int ReadFunc(void* datasource, unsigned char* ptr, int size)
    {
        auto* self = static_cast<BuiltinOpusDecoder*>(datasource);
        if (!self->mStream)
            return -1;
        return static_cast<int>(self->mStream->Read(ptr, static_cast<tjs_uint>(size)));
    }

    static int SeekFunc(void* datasource, opus_int64 offset, int whence)
    {
        auto* self = static_cast<BuiltinOpusDecoder*>(datasource);
        if (!self->mStream)
            return -1;
        tjs_int origin = TJS_BS_SEEK_SET;
        if (whence == SEEK_CUR)
            origin = TJS_BS_SEEK_CUR;
        else if (whence == SEEK_END)
            origin = TJS_BS_SEEK_END;
        tjs_int64 pos = self->mStream->Seek(offset, origin);
        return (pos < 0) ? -1 : 0;
    }

    static opus_int64 TellFunc(void* datasource)
    {
        auto* self = static_cast<BuiltinOpusDecoder*>(datasource);
        if (!self->mStream)
            return -1;
        return static_cast<opus_int64>(self->mStream->GetPosition());
    }

    OggOpusFile* mInputFile;
    tTJSBinaryStream* mStream;
    tTVPWaveFormat mFormat;
};

class BuiltinVorbisDecoder : public tTVPWaveDecoder
{
public:
    BuiltinVorbisDecoder()
        : mInputFileInit(false), mStream(nullptr), mCurrentSection(-1), mGainScale(1.0f)
    {
        std::memset(&mInputFile, 0, sizeof(mInputFile));
        std::memset(&mFormat, 0, sizeof(mFormat));
    }

    ~BuiltinVorbisDecoder() override
    {
        Close();
    }

    bool Open(const ttstr& storagename)
    {
        Close();
        mStream = TVPCreateStream(storagename, TJS_BS_READ);
        if (!mStream)
            return false;

        ov_callbacks callbacks{};
        callbacks.read_func = ReadFunc;
        callbacks.seek_func = SeekFunc;
        callbacks.close_func = CloseFunc;
        callbacks.tell_func = TellFunc;

        if (ov_open_callbacks(this, &mInputFile, nullptr, 0, callbacks) != 0)
        {
            delete mStream;
            mStream = nullptr;
            return false;
        }
        mInputFileInit = true;

        vorbis_info* vi = ov_info(&mInputFile, -1);
        if (!vi || vi->channels <= 0 || vi->rate <= 0)
        {
            Close();
            return false;
        }

        ogg_int64_t pcmTotal = ov_pcm_total(&mInputFile, -1);
        mFormat.SamplesPerSec = static_cast<tjs_uint>(vi->rate);
        mFormat.Channels = static_cast<tjs_uint>(vi->channels);
        mFormat.BitsPerSample = 32;
        mFormat.BytesPerSample = 4;
        mFormat.IsFloat = true;
        mFormat.SpeakerConfig = 0;
        mFormat.TotalSamples = (pcmTotal > 0) ? static_cast<tjs_uint64>(pcmTotal) : 0;
        mFormat.TotalTime =
            (pcmTotal > 0)
                ? static_cast<tjs_uint64>(pcmTotal * 1000 / static_cast<ogg_int64_t>(vi->rate))
                : 0;
        mFormat.Seekable = ov_seekable(&mInputFile) != 0;

        float gainDb = 0.0f;
        gGainVorbis.QueryGain(storagename.c_str(), gainDb);
        mGainScale = (gainDb != 0.0f) ? std::pow(10.0f, gainDb / 20.0f) : 1.0f;
        return true;
    }

    void GetFormat(tTVPWaveFormat& format) override
    {
        format = mFormat;
    }

    bool Render(void* buf, tjs_uint bufsamplelen, tjs_uint& rendered) override
    {
        rendered = 0;
        if (!mInputFileInit)
            return false;

        float* dst = static_cast<float*>(buf);
        tjs_uint channels = mFormat.Channels;
        tjs_uint remain = bufsamplelen;
        while (remain > 0)
        {
            float** pcmChannels = nullptr;
            long ret = ov_read_float(
                &mInputFile, &pcmChannels, static_cast<int>(remain), &mCurrentSection);
            if (ret == OV_HOLE)
                continue;
            if (ret <= 0 || !pcmChannels)
                break;

            tjs_uint got = static_cast<tjs_uint>(ret);
            for (tjs_uint s = 0; s < got; ++s)
            {
                for (tjs_uint c = 0; c < channels; ++c)
                    dst[s * channels + c] = pcmChannels[c][s] * mGainScale;
            }
            rendered += got;
            dst += got * channels;
            remain -= got;
        }
        return rendered != 0;
    }

    bool SetPosition(tjs_uint64 samplepos) override
    {
        if (!mInputFileInit)
            return false;
        return ov_pcm_seek(&mInputFile, static_cast<ogg_int64_t>(samplepos)) == 0;
    }

private:
    void Close()
    {
        if (mInputFileInit)
        {
            ov_clear(&mInputFile);
            mInputFileInit = false;
        }
        if (mStream)
        {
            delete mStream;
            mStream = nullptr;
        }
    }

    static size_t ReadFunc(void* ptr, size_t size, size_t nmemb, void* datasource)
    {
        auto* self = static_cast<BuiltinVorbisDecoder*>(datasource);
        if (!self->mStream || size == 0 || nmemb == 0)
            return 0;
        size_t total = size * nmemb;
        tjs_uint read = self->mStream->Read(ptr, static_cast<tjs_uint>(total));
        return read / size;
    }

    static int SeekFunc(void* datasource, ogg_int64_t offset, int whence)
    {
        auto* self = static_cast<BuiltinVorbisDecoder*>(datasource);
        if (!self->mStream)
            return -1;
        tjs_int origin = TJS_BS_SEEK_SET;
        if (whence == SEEK_CUR)
            origin = TJS_BS_SEEK_CUR;
        else if (whence == SEEK_END)
            origin = TJS_BS_SEEK_END;
        tjs_int64 pos = self->mStream->Seek(offset, origin);
        return (pos < 0) ? -1 : 0;
    }

    static int CloseFunc(void*)
    {
        return 0;
    }

    static long TellFunc(void* datasource)
    {
        auto* self = static_cast<BuiltinVorbisDecoder*>(datasource);
        if (!self->mStream)
            return -1;
        return static_cast<long>(self->mStream->GetPosition());
    }

    bool mInputFileInit;
    OggVorbis_File mInputFile;
    tTJSBinaryStream* mStream;
    int mCurrentSection;
    float mGainScale;
    tTVPWaveFormat mFormat;
};

//---------------------------------------------------------------------------
// Sub-decoder creation helper (prevents .mtrk/.mchx recursion, supports builtin)
//---------------------------------------------------------------------------
tTVPWaveDecoder* OpenSubDecoder(const ttstr& path, bool preferBuiltin)
{
    ttstr ext = ToLowerString(ExtractFileExt(path));
    if (ext == TJS_N(".mtrk") || ext == TJS_N(".mchx"))
        return nullptr;

    if (preferBuiltin)
    {
        if (ext == TJS_N(".opus"))
        {
            auto dec = std::make_unique<BuiltinOpusDecoder>();
            if (dec->Open(path))
                return dec.release();
        }
        else if (ext == TJS_N(".ogg"))
        {
            auto dec = std::make_unique<BuiltinVorbisDecoder>();
            if (dec->Open(path))
                return dec.release();
        }
    }

    tTVPWaveDecoder* dec = nullptr;
    try
    {
        dec = TVPCreateWaveDecoder(path);
    }
    catch (...)
    {
        dec = nullptr;
    }
    if (dec)
        return dec;

    // Fallback to builtin Opus/Vorbis if wuopus/wuvorbis wasn't loaded yet.
    if (!preferBuiltin)
    {
        if (ext == TJS_N(".opus"))
        {
            auto builtin = std::make_unique<BuiltinOpusDecoder>();
            if (builtin->Open(path))
                return builtin.release();
        }
        else if (ext == TJS_N(".ogg"))
        {
            auto builtin = std::make_unique<BuiltinVorbisDecoder>();
            if (builtin->Open(path))
                return builtin.release();
        }
    }
    return nullptr;
}

//---------------------------------------------------------------------------
// Gain / ramp & mixer interface
//---------------------------------------------------------------------------
struct TrackGainState
{
    float CurrentGain = 1.0f;
    float StartGain = 1.0f;
    float TargetGain = 1.0f;
    tjs_uint32 RampStep = 0;
    tjs_uint32 RampTotalSteps = 0;

    float NextGain()
    {
        if (RampTotalSteps == 0)
            return CurrentGain;
        if (RampStep < RampTotalSteps)
        {
            float ratio = static_cast<float>(RampStep) / static_cast<float>(RampTotalSteps);
            CurrentGain = StartGain + (TargetGain - StartGain) * ratio;
            ++RampStep;
            return CurrentGain;
        }
        CurrentGain = TargetGain;
        StartGain = 0.0f;
        TargetGain = 0.0f;
        RampStep = 0;
        RampTotalSteps = 0;
        return CurrentGain;
    }
};

struct MaskCommand
{
    tjs_int32 TrackIndex = -1;
    tjs_uint32 TimeMs = 0;
    float Volume = 1.0f;
};

struct TrackAliasEntry
{
    ttstr Name;
    tjs_int32 TrackIndex = 0;
};

struct MixerOpenResult
{
    tTVPWaveFormat Format{};
    ttstr ExtTag;
    tjs_int32 TrackCount = 0;
    std::vector<TrackAliasEntry> TrackAliases;
    std::vector<float> InitialVolumes;
    ttstr ErrorMessage;
};

class IRenderMixer
{
public:
    virtual ~IRenderMixer() = default;
    virtual bool Open(const ttstr& url, MixerOpenResult& outResult) = 0;
    virtual tjs_uint Render(float* outFloatBuf,
                            tjs_uint samplesToRender,
                            std::vector<TrackGainState>& trackGains) = 0;
    virtual bool SetPosition(tjs_uint64 samplePos) = 0;
};

// Decode sub-decoder into float32 buffer of `channels * maxSamples`.
bool ReadDecoderAsFloat(tTVPWaveDecoder* dec,
                        const tTVPWaveFormat& fmt,
                        tjs_uint maxSamples,
                        std::vector<tjs_uint8>& scratch,
                        std::vector<float>& outFloat,
                        tjs_uint& outWritten)
{
    outWritten = 0;
    if (!dec || maxSamples == 0)
        return false;

    tjs_uint ch = fmt.Channels;
    outFloat.resize(static_cast<size_t>(maxSamples) * ch);
    if (fmt.IsFloat && fmt.BytesPerSample == 4)
    {
        bool cont = dec->Render(outFloat.data(), maxSamples, outWritten);
        return outWritten > 0 || cont;
    }

    size_t rawBytes = static_cast<size_t>(maxSamples) * ch * fmt.BytesPerSample;
    if (scratch.size() < rawBytes)
        scratch.resize(rawBytes);

    bool cont = dec->Render(scratch.data(), maxSamples, outWritten);
    if (outWritten > 0)
        TVPConvertPCMToFloat(outFloat.data(), scratch.data(), fmt, static_cast<tjs_int>(outWritten));
    return outWritten > 0 || cont;
}

//---------------------------------------------------------------------------
// RenderMixerBunch (.mtrk): multiple source files mixed per track
//---------------------------------------------------------------------------
class RenderMixerBunch : public IRenderMixer
{
public:
    ~RenderMixerBunch() override
    {
        Close();
    }

    bool Open(const ttstr& url, MixerOpenResult& outResult) override
    {
        Close();
        mPreferBuiltin = true;
        ttstr dir = ExtractDirectoryPrefix(url);
        ttstr fname = ExtractFileName(url);
        std::vector<ttstr> pipeParts = SplitString(fname, TJS_W('|'));

        if (pipeParts.size() > 1)
        {
            for (size_t i = 0; i + 1 < pipeParts.size(); ++i)
            {
                ttstr subUrl = dir + pipeParts[i];
                AddSubTrack(subUrl, ttstr(), outResult.TrackAliases);
            }
            outResult.ExtTag = pipeParts.back();
        }
        else
        {
            std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(url, TJS_BS_READ));
            if (!stream)
            {
                outResult.ErrorMessage = TJS_N("cannot open mtrk file");
                return false;
            }
            std::vector<ttstr> lines;
            if (!ReadStreamLines(stream.get(), lines) || lines.empty())
            {
                outResult.ErrorMessage = TJS_N("cannot read mtrk file");
                return false;
            }

            bool anyAdded = false;
            for (const ttstr& line : lines)
            {
                if (line.IsEmpty())
                    continue;
                std::vector<ttstr> cols = SplitString(line, TJS_W('\t'));
                cols.resize(3);
                if (cols[1].IsEmpty())
                    continue;

                if (!cols[2].IsEmpty())
                {
                    if (cols[2].c_str()[0] == TJS_W('*'))
                        mPreferBuiltin = true;
                    else
                        mPreferBuiltin = false;
                }

                ttstr subPath = cols[1];
                if (!SafeStorageExists(subPath) && !dir.IsEmpty())
                {
                    ttstr candidate = dir + subPath;
                    if (SafeStorageExists(candidate))
                        subPath = candidate;
                }
                if (AddSubTrack(subPath, cols[0], outResult.TrackAliases))
                    anyAdded = true;
            }
            if (!anyAdded)
            {
                outResult.ErrorMessage = TJS_N("empty or invalid mtrk file");
                return false;
            }
            outResult.ExtTag = fname;
        }

        if (mDecoders.empty())
        {
            outResult.ErrorMessage = TJS_N("empty tracks");
            return false;
        }

        tTVPWaveFormat baseFmt{};
        for (size_t i = 0; i < mDecoders.size(); ++i)
        {
            tTVPWaveFormat fmt{};
            mDecoders[i]->GetFormat(fmt);
            mFormats.push_back(fmt);
            if (i == 0)
            {
                baseFmt = fmt;
            }
            else if (fmt.SamplesPerSec != baseFmt.SamplesPerSec || fmt.Channels != baseFmt.Channels)
            {
                outResult.ErrorMessage = TJS_N("track format mismatched");
                return false;
            }
            if (fmt.TotalSamples > baseFmt.TotalSamples)
            {
                baseFmt.TotalSamples = fmt.TotalSamples;
                baseFmt.TotalTime = fmt.TotalTime;
            }
        }

        if (baseFmt.Channels == 0)
        {
            outResult.ErrorMessage = TJS_N("no channels");
            return false;
        }

        mChannels = baseFmt.Channels;
        outResult.Format = baseFmt;
        outResult.Format.BitsPerSample = 32;
        outResult.Format.BytesPerSample = 4;
        outResult.Format.IsFloat = true;
        outResult.TrackCount = static_cast<tjs_int32>(mDecoders.size());
        return true;
    }

    tjs_uint Render(float* outFloatBuf,
                    tjs_uint samplesToRender,
                    std::vector<TrackGainState>& trackGains) override
    {
        if (samplesToRender == 0 || mDecoders.empty())
            return 0;

        std::fill_n(outFloatBuf, static_cast<size_t>(samplesToRender) * mChannels, 0.0f);
        tjs_uint maxRendered = 0;

        for (size_t t = 0; t < mDecoders.size(); ++t)
        {
            tjs_uint got = 0;
            ReadDecoderAsFloat(
                mDecoders[t], mFormats[t], samplesToRender, mScratch, mTrackFloatBuf, got);
            if (got > maxRendered)
                maxRendered = got;

            TrackGainState& gs = trackGains[t];
            if (got == 0)
                continue;

            if (gs.RampTotalSteps > 0)
            {
                for (tjs_uint s = 0; s < got; ++s)
                {
                    float g = gs.NextGain();
                    for (tjs_uint c = 0; c < mChannels; ++c)
                    {
                        outFloatBuf[s * mChannels + c] += mTrackFloatBuf[s * mChannels + c] * g;
                    }
                }
            }
            else if (gs.CurrentGain != 0.0f)
            {
                float g = gs.CurrentGain;
                size_t count = static_cast<size_t>(got) * mChannels;
                for (size_t k = 0; k < count; ++k)
                    outFloatBuf[k] += mTrackFloatBuf[k] * g;
            }
        }
        return maxRendered;
    }

    bool SetPosition(tjs_uint64 samplePos) override
    {
        bool ok = true;
        for (tTVPWaveDecoder* dec : mDecoders)
        {
            if (!dec->SetPosition(samplePos))
                ok = false;
        }
        return ok;
    }

private:
    bool AddSubTrack(const ttstr& subPath,
                     const ttstr& explicitName,
                     std::vector<TrackAliasEntry>& aliases)
    {
        tTVPWaveDecoder* dec = OpenSubDecoder(subPath, mPreferBuiltin);
        if (!dec)
            return false;

        tjs_int32 idx = static_cast<tjs_int32>(mDecoders.size());
        mDecoders.push_back(dec);

        ttstr fname = ExtractFileName(subPath);
        ttstr stem = StripFileExt(fname);
        if (!explicitName.IsEmpty())
            aliases.push_back({ explicitName, idx });
        if (!stem.IsEmpty())
            aliases.push_back({ stem, idx });
        if (!fname.IsEmpty())
            aliases.push_back({ fname, idx });
        return true;
    }

    void Close()
    {
        for (tTVPWaveDecoder* dec : mDecoders)
            delete dec;
        mDecoders.clear();
        mFormats.clear();
    }

    std::vector<tTVPWaveDecoder*> mDecoders;
    std::vector<tTVPWaveFormat> mFormats;
    std::vector<tjs_uint8> mScratch;
    std::vector<float> mTrackFloatBuf;
    tjs_uint mChannels = 0;
    bool mPreferBuiltin = true;
};

//---------------------------------------------------------------------------
// RenderMixerGather (.mchx): single multi-channel file routed to output tracks
//---------------------------------------------------------------------------
class RenderMixerGather : public IRenderMixer
{
public:
    ~RenderMixerGather() override
    {
        Close();
    }

    bool Open(const ttstr& url, MixerOpenResult& outResult) override
    {
        Close();
        std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(url, TJS_BS_READ));
        if (!stream)
        {
            outResult.ErrorMessage = TJS_N("cannot open mchx file");
            return false;
        }

        std::vector<ttstr> lines;
        if (!ReadStreamLines(stream.get(), lines) || lines.empty())
        {
            outResult.ErrorMessage = TJS_N("cannot read mchx file");
            return false;
        }

        struct PendingTrack
        {
            ttstr Name;
            std::vector<ttstr> ChannelSpecs;
        };
        struct PendingVolume
        {
            ttstr Name;
            float Volume = 1.0f;
        };

        tjs_int32 outChannels = 0;
        std::vector<PendingTrack> rawTracks;
        std::vector<PendingVolume> rawVolumes;
        ttstr dir = ExtractDirectoryPrefix(url);
        ttstr sourceTag;

        for (const ttstr& line : lines)
        {
            if (line.IsEmpty() || line.c_str()[0] == TJS_W('#'))
                continue;

            std::vector<ttstr> cols = SplitString(line, TJS_W('\t'));
            if (cols.empty())
                continue;

            ttstr directive = ToLowerString(cols[0]);
            if (directive == TJS_N("channel"))
            {
                if (cols.size() <= 1 || cols[1].IsEmpty())
                {
                    outResult.ErrorMessage = TJS_N("invalid channel count");
                    return false;
                }
                tjs_int32 ch = 0;
                if (!ParseInt32(cols[1], ch) || ch <= 0)
                {
                    outResult.ErrorMessage = TJS_N("invalid channel count");
                    return false;
                }
                if (outChannels > 0)
                {
                    outResult.ErrorMessage = TJS_N("duplicated channel found");
                    return false;
                }
                outChannels = ch;
            }
            else if (directive == TJS_N("source"))
            {
                if (cols.size() <= 1 || cols[1].IsEmpty())
                {
                    outResult.ErrorMessage = TJS_N("invalid source");
                    return false;
                }
                if (mSourceDecoder)
                {
                    outResult.ErrorMessage = TJS_N("multi source found");
                    return false;
                }
                bool preferBuiltin = true;
                if (cols.size() > 2 && !cols[2].IsEmpty())
                {
                    if (cols[2].c_str()[0] == TJS_W('*'))
                        preferBuiltin = true;
                    else
                        preferBuiltin = false;
                }
                sourceTag = cols[1];
                ttstr resolved = dir + cols[1];
                if (!SafeStorageExists(resolved) && SafeStorageExists(cols[1]))
                    resolved = cols[1];
                mSourceDecoder = OpenSubDecoder(resolved, preferBuiltin);
                if (!mSourceDecoder)
                {
                    outResult.ErrorMessage = TJS_N("source not found");
                    return false;
                }
            }
            else if (directive == TJS_N("track"))
            {
                if (cols.size() <= 1 || cols[1].IsEmpty())
                {
                    outResult.ErrorMessage = TJS_N("no track name");
                    return false;
                }
                PendingTrack pt;
                pt.Name = cols[1];
                for (size_t i = 2; i < cols.size(); ++i)
                    pt.ChannelSpecs.push_back(cols[i]);
                rawTracks.push_back(std::move(pt));
            }
            else if (directive == TJS_N("volume"))
            {
                if (cols.size() <= 1 || cols[1].IsEmpty())
                {
                    outResult.ErrorMessage = TJS_N("no volume name");
                    return false;
                }
                float vol = 1.0f;
                if (cols.size() > 2 && !cols[2].IsEmpty())
                    ParseFloat32(cols[2], vol);
                rawVolumes.push_back({ cols[1], vol });
            }
        }

        if (outChannels <= 0)
        {
            outResult.ErrorMessage = TJS_N("no channel");
            return false;
        }
        if (rawTracks.empty())
        {
            outResult.ErrorMessage = TJS_N("no track");
            return false;
        }
        if (!mSourceDecoder)
        {
            outResult.ErrorMessage = TJS_N("no source");
            return false;
        }

        mSourceDecoder->GetFormat(mSourceFormat);
        if (mSourceFormat.Channels == 0 || mSourceFormat.SamplesPerSec == 0)
        {
            outResult.ErrorMessage = TJS_N("invalid source format");
            return false;
        }

        mOutputChannels = static_cast<tjs_uint>(outChannels);
        mSourceChannels = mSourceFormat.Channels;

        std::vector<ttstr> trackLowerNames;
        for (const PendingTrack& pt : rawTracks)
        {
            std::vector<tjs_int32> chMap(mOutputChannels, -1);
            bool anyMapped = false;
            for (tjs_uint oc = 0; oc < mOutputChannels; ++oc)
            {
                if (oc < pt.ChannelSpecs.size() && !pt.ChannelSpecs[oc].IsEmpty())
                {
                    tjs_int32 srcIdx = -1;
                    if (ParseInt32(pt.ChannelSpecs[oc], srcIdx) && srcIdx >= 0 &&
                        srcIdx < static_cast<tjs_int32>(mSourceChannels))
                    {
                        chMap[oc] = srcIdx;
                        anyMapped = true;
                    }
                }
            }
            if (!anyMapped)
            {
                outResult.ErrorMessage = ttstr(TJS_N("track empty bind:")) + pt.Name;
                return false;
            }
            tjs_int32 trackIdx = static_cast<tjs_int32>(mTrackChannelMaps.size());
            mTrackChannelMaps.push_back(std::move(chMap));
            outResult.TrackAliases.push_back({ pt.Name, trackIdx });
            trackLowerNames.push_back(ToLowerString(pt.Name));
        }

        outResult.TrackCount = static_cast<tjs_int32>(mTrackChannelMaps.size());
        outResult.InitialVolumes.assign(static_cast<size_t>(outResult.TrackCount), 1.0f);
        for (const PendingVolume& pv : rawVolumes)
        {
            ttstr lowerName = ToLowerString(pv.Name);
            for (size_t i = 0; i < trackLowerNames.size(); ++i)
            {
                if (trackLowerNames[i] == lowerName)
                {
                    outResult.InitialVolumes[i] = pv.Volume;
                    break;
                }
            }
        }

        outResult.ExtTag = sourceTag;
        outResult.Format = mSourceFormat;
        outResult.Format.Channels = mOutputChannels;
        outResult.Format.BitsPerSample = 32;
        outResult.Format.BytesPerSample = 4;
        outResult.Format.IsFloat = true;
        outResult.Format.SpeakerConfig = 0;
        return true;
    }

    tjs_uint Render(float* outFloatBuf,
                    tjs_uint samplesToRender,
                    std::vector<TrackGainState>& trackGains) override
    {
        if (!mSourceDecoder || samplesToRender == 0)
            return 0;

        tjs_uint got = 0;
        ReadDecoderAsFloat(
            mSourceDecoder, mSourceFormat, samplesToRender, mScratch, mSourceFloatBuf, got);
        if (got == 0)
            return 0;

        std::fill_n(outFloatBuf, static_cast<size_t>(got) * mOutputChannels, 0.0f);

        for (size_t t = 0; t < mTrackChannelMaps.size(); ++t)
        {
            const std::vector<tjs_int32>& map = mTrackChannelMaps[t];
            TrackGainState& gs = trackGains[t];

            if (gs.RampTotalSteps > 0)
            {
                for (tjs_uint s = 0; s < got; ++s)
                {
                    float g = gs.NextGain();
                    const float* srcFrame = &mSourceFloatBuf[s * mSourceChannels];
                    float* dstFrame = &outFloatBuf[s * mOutputChannels];
                    for (tjs_uint oc = 0; oc < mOutputChannels; ++oc)
                    {
                        tjs_int32 sc = map[oc];
                        if (sc >= 0)
                            dstFrame[oc] += srcFrame[sc] * g;
                    }
                }
            }
            else if (gs.CurrentGain != 0.0f)
            {
                float g = gs.CurrentGain;
                for (tjs_uint s = 0; s < got; ++s)
                {
                    const float* srcFrame = &mSourceFloatBuf[s * mSourceChannels];
                    float* dstFrame = &outFloatBuf[s * mOutputChannels];
                    for (tjs_uint oc = 0; oc < mOutputChannels; ++oc)
                    {
                        tjs_int32 sc = map[oc];
                        if (sc >= 0)
                            dstFrame[oc] += srcFrame[sc] * g;
                    }
                }
            }
        }
        return got;
    }

    bool SetPosition(tjs_uint64 samplePos) override
    {
        if (!mSourceDecoder)
            return false;
        return mSourceDecoder->SetPosition(samplePos);
    }

private:
    void Close()
    {
        if (mSourceDecoder)
        {
            delete mSourceDecoder;
            mSourceDecoder = nullptr;
        }
    }

    tTVPWaveDecoder* mSourceDecoder = nullptr;
    tTVPWaveFormat mSourceFormat{};
    tjs_uint mOutputChannels = 0;
    tjs_uint mSourceChannels = 0;
    std::vector<std::vector<tjs_int32>> mTrackChannelMaps;
    std::vector<tjs_uint8> mScratch;
    std::vector<float> mSourceFloatBuf;
};

//---------------------------------------------------------------------------
// MultiTrackRegistry (ScriptInterface singleton)
//---------------------------------------------------------------------------
class MultiTrackRegistry
{
public:
    static MultiTrackRegistry& Instance()
    {
        static MultiTrackRegistry sInstance;
        return sInstance;
    }

    void Register(const ttstr& id, MultiTrackDecoder* decoder)
    {
        ttstr lower = ToLowerString(id);
        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mDecoders.find(lower.AsStdString());
        if (it != mDecoders.end() && it->second != decoder)
        {
            TVPAddImportantLog(ttstr(TJS_N("WuMultiTrack: instance conflict:")) + id);
        }
        mDecoders[lower.AsStdString()] = decoder;
    }

    void Unregister(const ttstr& id, MultiTrackDecoder* decoder)
    {
        ttstr lower = ToLowerString(id);
        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mDecoders.find(lower.AsStdString());
        if (it != mDecoders.end() && it->second == decoder)
            mDecoders.erase(it);
    }

    MultiTrackDecoder* Find(const ttstr& id)
    {
        ttstr lower = ToLowerString(id);
        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mDecoders.find(lower.AsStdString());
        return (it != mDecoders.end()) ? it->second : nullptr;
    }

    iTJSDispatch2* GetOrCreateCallbacksArray()
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!mOpenCallbacksArray)
            mOpenCallbacksArray = TJSCreateArrayObject();
        return mOpenCallbacksArray;
    }

    void ReleaseCallbacksArray()
    {
        iTJSDispatch2* arr = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            arr = mOpenCallbacksArray;
            mOpenCallbacksArray = nullptr;
        }
        if (arr)
            arr->Release();
    }

    void InvokeOpenCallbacks(const ttstr& id,
                             const ttstr& ext,
                             tjs_int32 trackCount,
                             const std::vector<TrackAliasEntry>& aliases)
    {
        iTJSDispatch2* cbArray = nullptr;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            cbArray = mOpenCallbacksArray;
            if (cbArray)
                cbArray->AddRef();
        }
        if (!cbArray)
            return;

        tTJSVariant countVar;
        if (TJS_FAILED(cbArray->PropGet(0, TJS_N("count"), nullptr, &countVar, cbArray)) ||
            (tjs_int)countVar <= 0)
        {
            cbArray->Release();
            return;
        }
        tjs_int cbCount = (tjs_int)countVar;

        iTJSDispatch2* tracksArr = TJSCreateArrayObject();
        iTJSDispatch2* aliasesArr = TJSCreateArrayObject();
        std::vector<tjs_int32> trackUseCounts(static_cast<size_t>(std::max<tjs_int32>(0, trackCount)), 0);
        tjs_int aliasWritePos = 0;

        for (const TrackAliasEntry& entry : aliases)
        {
            if (entry.TrackIndex < 0 || entry.TrackIndex >= trackCount)
                continue;
            tjs_int32& uses = trackUseCounts[static_cast<size_t>(entry.TrackIndex)];
            tTJSVariant nameVar(entry.Name);
            if (uses == 0)
            {
                tracksArr->PropSetByNum(
                    TJS_MEMBERENSURE, entry.TrackIndex, &nameVar, tracksArr);
            }
            else
            {
                tTJSVariant idxVar(entry.TrackIndex);
                aliasesArr->PropSetByNum(TJS_MEMBERENSURE, aliasWritePos++, &nameVar, aliasesArr);
                aliasesArr->PropSetByNum(TJS_MEMBERENSURE, aliasWritePos++, &idxVar, aliasesArr);
            }
            ++uses;
        }

        tTJSVariant idVar(id);
        tTJSVariant extVar(ext);
        tTJSVariant trackCountVar(trackCount);
        tTJSVariant tracksVar(tracksArr, tracksArr);
        tTJSVariant aliasesVar(aliasesArr, aliasesArr);
        tTJSVariant* params[] = { &idVar, &extVar, &trackCountVar, &tracksVar, &aliasesVar };
        tracksArr->Release();
        aliasesArr->Release();

        for (tjs_int i = 0; i < cbCount; ++i)
        {
            tTJSVariant elem;
            if (TJS_FAILED(cbArray->PropGetByNum(0, i, &elem, cbArray)))
                continue;
            if (elem.Type() != tvtObject)
                continue;
            tTJSVariantClosure closure = elem.AsObjectClosureNoAddRef();
            if (!closure.Object)
                continue;
            tTJSVariant res;
            if (TJS_SUCCEEDED(closure.FuncCall(0, nullptr, nullptr, &res, 5, params, nullptr)))
            {
                if (res.operator bool())
                    break;
            }
        }
        cbArray->Release();
    }

private:
    std::mutex mMutex;
    std::unordered_map<std::string, MultiTrackDecoder*> mDecoders;
    iTJSDispatch2* mOpenCallbacksArray = nullptr;
};

//---------------------------------------------------------------------------
// MultiTrackDecoder (tTVPWaveDecoder implementation for .mtrk / .mchx)
//---------------------------------------------------------------------------
class MultiTrackDecoder : public tTVPWaveDecoder
{
public:
    explicit MultiTrackDecoder(std::unique_ptr<IRenderMixer> mixer)
        : mMixer(std::move(mixer))
    {
        std::memset(&mFormat, 0, sizeof(mFormat));
    }

    ~MultiTrackDecoder() override
    {
        if (!mRegisteredId.IsEmpty())
            MultiTrackRegistry::Instance().Unregister(mRegisteredId, this);
    }

    bool Open(const ttstr& storagename)
    {
        if (!mMixer)
            return false;

        MixerOpenResult res;
        if (!mMixer->Open(storagename, res))
        {
            if (!res.ErrorMessage.IsEmpty())
                TVPAddImportantLog(ttstr(TJS_N("WuMultiTrack: ")) + res.ErrorMessage +
                                   TJS_N(" (") + storagename + TJS_N(")"));
            return false;
        }

        mFormat = res.Format;
        mFormat.BitsPerSample = 16;
        mFormat.BytesPerSample = 2;
        mFormat.IsFloat = false;
        mExtTag = res.ExtTag;
        mTrackCount = res.TrackCount;
        mAliases = res.TrackAliases;

        mTrackGains.resize(static_cast<size_t>(std::max<tjs_int32>(0, mTrackCount)));
        for (size_t i = 0; i < mTrackGains.size(); ++i)
        {
            mTrackGains[i] = TrackGainState{};
            if (i < res.InitialVolumes.size())
                mTrackGains[i].CurrentGain = res.InitialVolumes[i];
        }

        mTrackIndexMap.clear();
        for (const TrackAliasEntry& entry : mAliases)
        {
            if (entry.TrackIndex >= 0 && entry.TrackIndex < mTrackCount)
            {
                std::string key = ToLowerString(entry.Name).AsStdString();
                if (mTrackIndexMap.find(key) == mTrackIndexMap.end())
                    mTrackIndexMap[key] = entry.TrackIndex;
            }
        }

        mRegisteredId = storagename;
        MultiTrackRegistry::Instance().Register(mRegisteredId, this);
        MultiTrackRegistry::Instance().InvokeOpenCallbacks(
            mRegisteredId, mExtTag, mTrackCount, mAliases);
        return true;
    }

    void GetFormat(tTVPWaveFormat& format) override
    {
        format = mFormat;
    }

    bool DesiredFormat(const tTVPWaveFormat& format) override
    {
        if (format.IsFloat)
        {
            mFormat.IsFloat = true;
            mFormat.BitsPerSample = 32;
            mFormat.BytesPerSample = 4;
        }
        else
        {
            mFormat.IsFloat = false;
            mFormat.BitsPerSample = 16;
            mFormat.BytesPerSample = 2;
        }
        return true;
    }

    bool Render(void* buf, tjs_uint bufsamplelen, tjs_uint& rendered) override
    {
        rendered = 0;
        if (!mMixer || bufsamplelen == 0)
            return false;

        std::lock_guard<std::mutex> lock(mLock);
        tjs_uint channels = mFormat.Channels;
        tjs_uint remaining = bufsamplelen;
        tjs_uint outOffsetSamples = 0;
        mOutputFloatScratch.resize(static_cast<size_t>(bufsamplelen) * channels);

        while (remaining > 0)
        {
            tjs_uint chunk = remaining;
            bool triggerDelayed = false;

            if (!mDelaySamplePositions.empty())
            {
                tjs_uint64 windowEnd = mCurrentSamplePos + remaining;
                for (tjs_uint64 pos : mDelaySamplePositions)
                {
                    if (pos >= mCurrentSamplePos && pos < windowEnd)
                    {
                        tjs_uint delta = static_cast<tjs_uint>(pos - mCurrentSamplePos);
                        if (delta < chunk)
                            chunk = delta;
                        triggerDelayed = true;
                    }
                }
            }

            if (triggerDelayed && chunk == 0)
            {
                ApplyCommandListLocked(mDelayCommands);
                mDelayCommands.clear();
                mDelaySamplePositions.clear();
                continue;
            }

            tjs_uint got = mMixer->Render(
                mOutputFloatScratch.data() + static_cast<size_t>(outOffsetSamples) * channels,
                chunk,
                mTrackGains);

            outOffsetSamples += got;
            remaining -= got;
            mCurrentSamplePos += got;

            if (got < chunk)
                break;

            if (triggerDelayed)
            {
                ApplyCommandListLocked(mDelayCommands);
                mDelayCommands.clear();
                mDelaySamplePositions.clear();
            }
        }

        rendered = outOffsetSamples;
        if (rendered > 0)
        {
            size_t totalFloats = static_cast<size_t>(rendered) * channels;
            if (mFormat.IsFloat)
            {
                std::memcpy(buf, mOutputFloatScratch.data(), totalFloats * sizeof(float));
            }
            else
            {
                auto* dst = static_cast<tjs_int16*>(buf);
                for (size_t i = 0; i < totalFloats; ++i)
                {
                    float scaled = mOutputFloatScratch[i] * 32768.0f;
                    if (scaled >= 32767.0f)
                        dst[i] = 32767;
                    else if (scaled <= -32768.0f)
                        dst[i] = -32768;
                    else
                        dst[i] = static_cast<tjs_int16>(scaled);
                }
            }
        }
        return rendered != 0;
    }

    bool SetPosition(tjs_uint64 samplepos) override
    {
        std::lock_guard<std::mutex> lock(mLock);
        if (!mMixer || !mMixer->SetPosition(samplepos))
            return false;
        mCurrentSamplePos = samplepos;
        return true;
    }

    void PrepareImmediateMask()
    {
        std::lock_guard<std::mutex> lock(mLock);
        mDelayMode = false;
        mPendingCommands.clear();
    }

    void PrepareDelayMask()
    {
        std::lock_guard<std::mutex> lock(mLock);
        mDelayMode = true;
        mPendingCommands.clear();
    }

    bool QueueOrApplyMask(const std::vector<const tjs_char*>& names, float volume, tjs_uint32 timeMs)
    {
        std::lock_guard<std::mutex> lock(mLock);
        bool anyMatched = false;

        if (names.empty())
        {
            for (tjs_int32 i = 0; i < mTrackCount; ++i)
                mPendingCommands.push_back({ i, timeMs, volume });
            anyMatched = mTrackCount > 0;
        }
        else
        {
            for (const tjs_char* name : names)
            {
                if (!name || name[0] == 0)
                {
                    for (tjs_int32 i = 0; i < mTrackCount; ++i)
                        mPendingCommands.push_back({ i, timeMs, volume });
                    if (mTrackCount > 0)
                        anyMatched = true;
                }
                else
                {
                    ttstr lower = ToLowerString(ttstr(name));
                    auto it = mTrackIndexMap.find(lower.AsStdString());
                    if (it != mTrackIndexMap.end())
                    {
                        mPendingCommands.push_back({ it->second, timeMs, volume });
                        anyMatched = true;
                    }
                    else
                    {
                        TVPAddImportantLog(ttstr(TJS_N("track not found: ")) + ttstr(name));
                    }
                }
            }
        }

        if (!mDelayMode)
        {
            mDelayCommands.clear();
            mDelaySamplePositions.clear();
            ApplyCommandListLocked(mPendingCommands);
            mPendingCommands.clear();
        }
        return anyMatched;
    }

    void CommitDelayedPositions(const std::vector<tjs_uint64>& positions)
    {
        std::lock_guard<std::mutex> lock(mLock);
        mDelayMode = false;
        if (positions.empty() || mPendingCommands.empty())
        {
            mPendingCommands.clear();
            return;
        }
        mDelayCommands = mPendingCommands;
        mPendingCommands.clear();
        mDelaySamplePositions = positions;
    }

    bool RebindId(const ttstr& newId)
    {
        if (newId.IsEmpty())
            return false;
        ttstr oldId;
        {
            std::lock_guard<std::mutex> lock(mLock);
            oldId = mRegisteredId;
            mRegisteredId = newId;
        }
        MultiTrackRegistry::Instance().Unregister(oldId, this);
        MultiTrackRegistry::Instance().Register(newId, this);
        MultiTrackRegistry::Instance().InvokeOpenCallbacks(
            newId, mExtTag, mTrackCount, mAliases);
        return true;
    }

private:
    void ApplyCommandListLocked(const std::vector<MaskCommand>& cmds)
    {
        for (const MaskCommand& cmd : cmds)
        {
            if (cmd.TrackIndex < 0 ||
                static_cast<size_t>(cmd.TrackIndex) >= mTrackGains.size())
                continue;
            TrackGainState& gs = mTrackGains[static_cast<size_t>(cmd.TrackIndex)];
            if (cmd.TimeMs > 0 && cmd.Volume != gs.CurrentGain)
            {
                tjs_uint64 steps =
                    (static_cast<tjs_uint64>(cmd.TimeMs) * mFormat.SamplesPerSec) / 1000;
                if (steps > 0)
                {
                    gs.StartGain = gs.CurrentGain;
                    gs.TargetGain = cmd.Volume;
                    gs.RampStep = 0;
                    gs.RampTotalSteps = static_cast<tjs_uint32>(
                        std::min<tjs_uint64>(steps, std::numeric_limits<tjs_uint32>::max()));
                    continue;
                }
            }
            gs.CurrentGain = cmd.Volume;
            gs.StartGain = 0.0f;
            gs.TargetGain = 0.0f;
            gs.RampStep = 0;
            gs.RampTotalSteps = 0;
        }
    }

    std::unique_ptr<IRenderMixer> mMixer;
    tTVPWaveFormat mFormat;
    ttstr mExtTag;
    ttstr mRegisteredId;
    tjs_int32 mTrackCount = 0;
    std::vector<TrackAliasEntry> mAliases;
    std::unordered_map<std::string, tjs_int32> mTrackIndexMap;
    std::vector<TrackGainState> mTrackGains;

    std::mutex mLock;
    std::vector<MaskCommand> mPendingCommands;
    std::vector<MaskCommand> mDelayCommands;
    std::vector<tjs_uint64> mDelaySamplePositions;
    tjs_uint64 mCurrentSamplePos = 0;
    bool mDelayMode = false;
    std::vector<float> mOutputFloatScratch;
};

//---------------------------------------------------------------------------
// WaveDecoderCreator registration for .mtrk and .mchx
//---------------------------------------------------------------------------
class MultiTrackWaveDecoderCreator : public tTVPWaveDecoderCreator
{
public:
    tTVPWaveDecoder* Create(const ttstr& storagename, const ttstr& extension) override
    {
        std::unique_ptr<IRenderMixer> mixer;
        if (extension == TJS_N(".mtrk"))
            mixer = std::make_unique<RenderMixerBunch>();
        else if (extension == TJS_N(".mchx"))
            mixer = std::make_unique<RenderMixerGather>();
        else
            return nullptr;

        auto decoder = std::make_unique<MultiTrackDecoder>(std::move(mixer));
        if (!decoder->Open(storagename))
            return nullptr;
        return decoder.release();
    }
};

static MultiTrackWaveDecoderCreator gMultiTrackDecoderCreator;

//---------------------------------------------------------------------------
// TJS mask specification parsing helpers
//---------------------------------------------------------------------------
bool ParseAndApplyTrackSpec(MultiTrackDecoder* decoder,
                            const tTJSVariant& spec,
                            const tTJSVariant& volVar,
                            tjs_uint32 timeMs)
{
    tTJSVariantType t = spec.Type();
    if (t != tvtObject && t != tvtString && t != tvtVoid)
        return false;

    float volume = static_cast<float>(volVar.AsReal());
    if (t == tvtObject)
    {
        tTJSVariantClosure closure = spec.AsObjectClosureNoAddRef();
        if (!closure.Object)
            return true;
        tTJSVariant countVar;
        tjs_int count = 0;
        if (TJS_SUCCEEDED(closure.PropGet(0, TJS_N("count"), nullptr, &countVar, nullptr)))
            count = (tjs_int)countVar;
        std::vector<ttstr> ownedStrings;
        std::vector<const tjs_char*> ptrs;
        ownedStrings.reserve(static_cast<size_t>(std::max<tjs_int>(0, count)));
        ptrs.reserve(static_cast<size_t>(std::max<tjs_int>(0, count)));
        for (tjs_int i = 0; i < count; ++i)
        {
            tTJSVariant item;
            if (TJS_SUCCEEDED(closure.PropGetByNum(0, i, &item, nullptr)))
            {
                const tjs_char* s = item.GetString();
                ownedStrings.emplace_back(s ? s : TJS_N(""));
                ptrs.push_back(ownedStrings.back().c_str());
            }
        }
        if (!ptrs.empty())
            decoder->QueueOrApplyMask(ptrs, volume, timeMs);
    }
    else if (t == tvtString)
    {
        const tjs_char* s = spec.GetString();
        std::vector<const tjs_char*> ptrs = { s ? s : TJS_N("") };
        decoder->QueueOrApplyMask(ptrs, volume, timeMs);
    }
    else
    {
        std::vector<const tjs_char*> empty;
        decoder->QueueOrApplyMask(empty, volume, timeMs);
    }
    return true;
}

//---------------------------------------------------------------------------
// Attached static methods / properties on WaveSoundBuffer
//---------------------------------------------------------------------------
struct WaveSoundBufferMultiTrack
{
    static tjs_error TJS_INTF_METHOD setMultiTrackMask(tTJSVariant* result,
                                                       tjs_int numparams,
                                                       tTJSVariant** param,
                                                       iTJSDispatch2* objthis)
    {
        if (numparams < 3)
            return TJS_E_BADPARAMCOUNT;
        if (param[0]->Type() != tvtString)
            return TJS_E_INVALIDPARAM;

        ttstr id(*param[0]);
        if (id.IsEmpty())
            return TJS_E_INVALIDPARAM;

        MultiTrackDecoder* decoder = MultiTrackRegistry::Instance().Find(id);
        if (!decoder)
        {
            TVPAddImportantLog(ttstr(TJS_N("WuMultiTrack: instance not found:")) + id);
            if (result)
                *result = static_cast<tjs_int32>(-1);
            return TJS_S_OK;
        }

        if (result)
            result->Clear();

        tjs_uint32 timeMs = (numparams > 3) ? static_cast<tjs_uint32>(param[3]->AsInteger()) : 0;
        decoder->PrepareImmediateMask();
        if (!ParseAndApplyTrackSpec(decoder, *param[1], *param[2], timeMs))
            return TJS_E_INVALIDPARAM;
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD setDelayMultiTrackMask(tTJSVariant* result,
                                                            tjs_int numparams,
                                                            tTJSVariant** param,
                                                            iTJSDispatch2* objthis)
    {
        if (numparams < 3)
            return TJS_E_BADPARAMCOUNT;
        if (param[0]->Type() != tvtString)
            return TJS_E_INVALIDPARAM;

        ttstr id(*param[0]);
        if (id.IsEmpty())
            return TJS_E_INVALIDPARAM;

        MultiTrackDecoder* decoder = MultiTrackRegistry::Instance().Find(id);
        if (!decoder)
        {
            TVPAddImportantLog(ttstr(TJS_N("WuMultiTrack: instance not found:")) + id);
            if (result)
                *result = static_cast<tjs_int32>(-1);
            return TJS_S_OK;
        }

        if (result)
            result->Clear();

        tjs_uint32 timeMs = (numparams > 3) ? static_cast<tjs_uint32>(param[3]->AsInteger()) : 0;
        decoder->PrepareDelayMask();

        if (param[1]->Type() != tvtObject)
            return TJS_E_INVALIDPARAM;

        tTJSVariantClosure pairClosure = param[1]->AsObjectClosureNoAddRef();
        if (!pairClosure.Object)
            return TJS_S_OK;

        tTJSVariant pairCountVar;
        tjs_int pairCount = 0;
        if (TJS_SUCCEEDED(pairClosure.PropGet(0, TJS_N("count"), nullptr, &pairCountVar, nullptr)))
            pairCount = (tjs_int)pairCountVar;

        for (tjs_int i = 0; i + 1 < pairCount; i += 2)
        {
            tTJSVariant trackSpec;
            tTJSVariant volSpec;
            if (TJS_FAILED(pairClosure.PropGetByNum(0, i, &trackSpec, nullptr)) ||
                TJS_FAILED(pairClosure.PropGetByNum(0, i + 1, &volSpec, nullptr)))
            {
                break;
            }
            if (!ParseAndApplyTrackSpec(decoder, trackSpec, volSpec, timeMs))
            {
                decoder->CommitDelayedPositions({});
                return TJS_E_INVALIDPARAM;
            }
        }

        std::vector<tjs_uint64> positions;
        if (param[2]->Type() == tvtObject)
        {
            tTJSVariantClosure posClosure = param[2]->AsObjectClosureNoAddRef();
            if (posClosure.Object)
            {
                tTJSVariant posCountVar;
                tjs_int posCount = 0;
                if (TJS_SUCCEEDED(
                        posClosure.PropGet(0, TJS_N("count"), nullptr, &posCountVar, nullptr)))
                {
                    posCount = (tjs_int)posCountVar;
                }
                for (tjs_int i = 0; i < posCount; ++i)
                {
                    tTJSVariant item;
                    if (TJS_SUCCEEDED(posClosure.PropGetByNum(0, i, &item, nullptr)))
                        positions.push_back(static_cast<tjs_uint64>(item.AsInteger()));
                }
            }
        }
        else
        {
            positions.push_back(static_cast<tjs_uint64>(param[2]->AsInteger()));
        }

        decoder->CommitDelayedPositions(positions);
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD rebindMultiTrackID(tTJSVariant* result,
                                                        tjs_int numparams,
                                                        tTJSVariant** param,
                                                        iTJSDispatch2* objthis)
    {
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        if (param[0]->Type() != tvtString || param[1]->Type() != tvtString)
            return TJS_E_INVALIDPARAM;

        ttstr oldId(*param[0]);
        ttstr newId(*param[1]);
        if (oldId.IsEmpty() || newId.IsEmpty())
            return TJS_S_OK;

        MultiTrackDecoder* decoder = MultiTrackRegistry::Instance().Find(oldId);
        if (!decoder)
        {
            TVPAddImportantLog(ttstr(TJS_N("WuMultiTrack: instance not found:")) + oldId);
            return TJS_S_OK;
        }

        if (decoder->RebindId(newId) && result)
            *result = true;
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD getMultiTrackOpenCallbacks(tTJSVariant* result,
                                                                tjs_int numparams,
                                                                tTJSVariant** param,
                                                                iTJSDispatch2* objthis)
    {
        if (result)
        {
            iTJSDispatch2* arr = MultiTrackRegistry::Instance().GetOrCreateCallbacksArray();
            *result = tTJSVariant(arr, arr);
        }
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD setGainQueryCallbackOpus(tTJSVariant* result,
                                                              tjs_int numparams,
                                                              tTJSVariant** param,
                                                              iTJSDispatch2* objthis)
    {
        if (result)
            return TJS_E_ACCESSDENYED;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        gGainOpus.SetCallback(param[0]);
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD setGainQueryCallbackVorbis(tTJSVariant* result,
                                                                tjs_int numparams,
                                                                tTJSVariant** param,
                                                                iTJSDispatch2* objthis)
    {
        if (result)
            return TJS_E_ACCESSDENYED;
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        gGainVorbis.SetCallback(param[0]);
        return TJS_S_OK;
    }
};

static void InitPlugin()
{
    TVPRegisterWaveDecoderCreator(&gMultiTrackDecoderCreator);
}

static void UninitPlugin()
{
    TVPUnregisterWaveDecoderCreator(&gMultiTrackDecoderCreator);
    MultiTrackRegistry::Instance().ReleaseCallbacksArray();
    gGainOpus.ClearCallback();
    gGainVorbis.ClearCallback();
}

} // namespace

NCB_PRE_REGIST_CALLBACK(InitPlugin);
NCB_POST_UNREGIST_CALLBACK(UninitPlugin);

NCB_ATTACH_CLASS(WaveSoundBufferMultiTrack, WaveSoundBuffer)
{
    RawCallback(TJS_N("setMultiTrackMask"),
                &Class::setMultiTrackMask,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
    RawCallback(TJS_N("setDelayMultiTrackMask"),
                &Class::setDelayMultiTrackMask,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
    RawCallback(TJS_N("rebindMultiTrackID"),
                &Class::rebindMultiTrackID,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
    RawCallback(TJS_N("multiTrackOpenCallbacks"),
                &Class::getMultiTrackOpenCallbacks,
                0,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
    RawCallback(TJS_N("setGainQueryCallback_mtbiOPUS"),
                &Class::setGainQueryCallbackOpus,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
    RawCallback(TJS_N("setGainQueryCallback_mtbiVORBIS"),
                &Class::setGainQueryCallbackVorbis,
                TJS_STATICMEMBER | TJS_HIDDENMEMBER);
}
