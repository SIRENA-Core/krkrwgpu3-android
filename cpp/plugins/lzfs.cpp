// Ported from kirikiroid2-web cpp/plugins/lzfs.cpp (reconstructed from the
// original Kirikiroid2 1.3.9 binaries; evidence recorded in that repository's
// analysis/lzfs_four_binary_reconstruction_2026-09-12.md).
//
// Local adaptations:
// - DebugIntf.h -> TVPDebug.h (TVPAddLog) + TVPMsg.h (TVPThrowExceptionMessage)
// - StorageIntf.h -> TVPStorage.h, UtilStreams.h -> UtilStreams.h
// - ncbind.hpp -> ncbind/ncbind.hpp, TJS_W -> TJS_N (narrow tjs_char)
// - The reference static_assert(LZ4_VERSION_NUMBER == 10704) is removed:
//   this repository builds against the Android vcpkg lz4 and Homebrew lz4
//   1.11.x rather than the reference LZ4 1.7.4; the LZ4F API used below is
//   backwards compatible across these versions.
// - Media unregister callback mirrors the other media plugins in this
//   repository (psbfile/memfile/varfile) instead of the reference's
//   pre-regist-only static registrar.
#include "tjsCommHead.h"
#include "ncbind/ncbind.hpp"
#include "TVPDebug.h"
#include "TVPMsg.h"
#include "TVPStorage.h"
#include "UtilStreams.h"

#include <lz4.h>
#include <lz4frame.h>
#include <vector>

#define NCB_MODULE_NAME TJS_N("lzfs.dll")

namespace {
    // The references retain a pointer-sized RAII holder, but no original name.
    struct LzfsContext {
        LZ4F_decompressionContext_t context;

        LzfsContext() : context(nullptr) {
            LZ4F_createDecompressionContext(&context, 100);
        }

        ~LzfsContext() { LZ4F_freeDecompressionContext(context); }
    };

    class LzfsMedia : public iTVPStorageMedia {
        int ref;

    public:
        LzfsMedia() : ref(1) {}
        ~LzfsMedia() override = default;

        void AddRef() override { ++ref; }

        void Release() override {
            if(ref == 1)
                delete this;
            else
                --ref;
        }

        void GetName(ttstr &name) override { name = TJS_N("lzfs"); }
        void NormalizeDomainName(ttstr &) override {}
        void NormalizePathName(ttstr &) override {}

        bool CheckExistentStorage(const ttstr &name) override {
            return TVPIsExistentStorage(name);
        }

        tTJSBinaryStream *Open(const ttstr &name, tjs_uint32 flags) override;

        void GetListAt(const ttstr &, iTVPStorageLister *) override {}
        void GetLocallyAccessibleName(ttstr &name) override { name.Clear(); }
    };

    tTJSBinaryStream *LzfsMedia::Open(const ttstr &name,
                                      tjs_uint32 flags) {
        tTJSBinaryStream *stream = TVPCreateStream(name, flags);
        if(!stream)
            TVPThrowExceptionMessage(TJS_N("Cannot open lz4 file: %1"), name);

        tjs_uint32 magic = stream->ReadI32LE();
        stream->SetPosition(0);
        if(magic == 0x184d2204) {
            size_t fileSize = stream->GetSize();
            std::vector<unsigned char> input;
            input.resize(fileSize);
            stream->ReadBuffer(input.data(), fileSize);

            LzfsContext context;
            LZ4F_frameInfo_t info;
            info.contentSize = 0;
            size_t remaining = input.size();
            size_t consumed = remaining;
            size_t result = LZ4F_getFrameInfo(context.context, &info,
                                              input.data(), &consumed);
            if(LZ4F_isError(result) || consumed == 0) {
                TVPAddLog(ttstr(TJS_N("Fail to get lz4 header info: ")) + name);
                stream->SetPosition(0);
            } else {
                delete stream;
                unsigned char *source = input.data() + consumed;
                remaining -= consumed;
                consumed = remaining;
                tTVPMemoryStream *output = new tTVPMemoryStream();
                if(info.contentSize != 0) {
                    output->SetSize(info.contentSize);
                    size_t produced = info.contentSize;
                    result = LZ4F_decompress(context.context,
                                             output->GetInternalBuffer(),
                                             &produced, source, &consumed,
                                             nullptr);
                    // A positive next-input hint is accepted when both byte
                    // counts match. The references do not require result==0.
                    if(LZ4F_isError(result) || consumed != remaining ||
                       produced != info.contentSize) {
                        delete output;
                        TVPThrowExceptionMessage(TJS_N(
                            "lzfs: Decompress fail, data may be damaged."));
                        return nullptr;
                    }
                } else {
                    std::vector<unsigned char> chunk;
                    chunk.resize(128 * 1024);
                    while(result != 0) {
                        size_t produced = chunk.size();
                        result = LZ4F_decompress(context.context, chunk.data(),
                                                 &produced, source, &consumed,
                                                 nullptr);
                        if(LZ4F_isError(result)) {
                            delete output;
                            TVPThrowExceptionMessage(TJS_N(
                                "lzfs: Decompress fail, data may be damaged."));
                            return nullptr;
                        }
                        size_t advance = consumed;
                        remaining -= consumed;
                        consumed = remaining;
                        output->WriteBuffer(chunk.data(), produced);
                        source += advance;
                    }
                    // Preserve the original comparison with contentSize=0
                    // and the redundant consumed/remaining comparison.
                    if(LZ4F_isError(result) || consumed != remaining ||
                       output->GetSize() != info.contentSize) {
                        delete output;
                        TVPThrowExceptionMessage(TJS_N(
                            "lzfs: Decompress fail, data may be damaged."));
                        return nullptr;
                    }
                }
                stream = output;
            }
        }
        // Only the context and vectors have unwind guards. The original raw
        // stream lifetime is deliberately retained for exceptions above.
        return stream;
    }
} // namespace

static LzfsMedia* _lzfsMedia = nullptr;

void lzfs_init()
{
    // 注册media
    if (_lzfsMedia == nullptr)
    {
        _lzfsMedia = new LzfsMedia();
        TVPRegisterStorageMedia(_lzfsMedia);
    }
}

void lzfs_done()
{
    // 解注media（与 psbfile/memfile/varfile 保持对称）
    if (_lzfsMedia != nullptr)
    {
        TVPUnregisterStorageMedia(_lzfsMedia);
        _lzfsMedia->Release();
        _lzfsMedia = nullptr;
    }
}

NCB_PRE_REGIST_CALLBACK(lzfs_init);
NCB_POST_UNREGIST_CALLBACK(lzfs_done);
