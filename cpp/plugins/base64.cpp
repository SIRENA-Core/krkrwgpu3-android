/**
 * 移植自 AetherKiri 项目 cpp/plugins/base64.cpp
 * 移植日期: 2026-09-02
 *
 * 与原版差异:
 *   - include 适配 krkrwgpu3: "ncbind.hpp" -> "ncbind/ncbind.hpp";
 *     "tp_stub.h" -> "TVPStorage.h" + "TVPMsg.h"; 新增 "md5.h"
 *   - TJS_W(...) 全部替换为 TJS_N(...)（本项目窄字符构建, tjs_char=char, 内部 UTF-8）
 *   - MD5 改用本项目 md5.h 的标准接口（md5_state_t/md5_init/md5_append/md5_finish）,
 *     替代原版的 TVP_md5_* 接口
 */

#include "ncbind/ncbind.hpp"

#include "TVPStorage.h"
#include "TVPMsg.h"
#include "md5.h"

#include <array>
#include <string>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("base64.dll")

class Base64 {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    static void encodeBlock(const tjs_uint8 *input, tjs_int size,
                            std::string &output) {
        tjs_int i = 0;
        for(; i + 2 < size; i += 3) {
            output.push_back(kTable[(input[i] >> 2) & 0x3f]);
            output.push_back(
                kTable[((input[i] << 4) & 0x30) | ((input[i + 1] >> 4) & 0x0f)]);
            output.push_back(
                kTable[((input[i + 1] << 2) & 0x3c) | ((input[i + 2] >> 6) & 0x03)]);
            output.push_back(kTable[input[i + 2] & 0x3f]);
        }

        switch(size - i) {
            case 2:
                output.push_back(kTable[(input[i] >> 2) & 0x3f]);
                output.push_back(
                    kTable[((input[i] << 4) & 0x30) | ((input[i + 1] >> 4) & 0x0f)]);
                output.push_back(kTable[(input[i + 1] << 2) & 0x3c]);
                output.push_back('=');
                break;
            case 1:
                output.push_back(kTable[(input[i] >> 2) & 0x3f]);
                output.push_back(kTable[(input[i] << 4) & 0x30]);
                output.push_back('=');
                output.push_back('=');
                break;
            default:
                break;
        }
    }

    static int decodeValue(tjs_char ch) {
        if(ch >= TJS_N('A') && ch <= TJS_N('Z'))
            return ch - TJS_N('A');
        if(ch >= TJS_N('a') && ch <= TJS_N('z'))
            return ch - TJS_N('a') + 26;
        if(ch >= TJS_N('0') && ch <= TJS_N('9'))
            return ch - TJS_N('0') + 52;
        if(ch == TJS_N('+'))
            return 62;
        if(ch == TJS_N('/'))
            return 63;
        return -1;
    }

    static bool isIgnored(tjs_char ch) {
        return ch == TJS_N('\r') || ch == TJS_N('\n') || ch == TJS_N('\t') ||
               ch == TJS_N(' ');
    }

    static std::vector<tjs_uint8> decodeString(const tjs_char *data,
                                               tjs_int length) {
        std::vector<tjs_uint8> output;
        std::array<int, 4> quad{};
        int q = 0;

        for(tjs_int i = 0; i < length; ++i) {
            const tjs_char ch = data[i];
            if(isIgnored(ch))
                continue;

            if(ch == TJS_N('=')) {
                quad[q++] = -2;
            } else {
                const int value = decodeValue(ch);
                if(value < 0)
                    continue;
                quad[q++] = value;
            }

            if(q == 4) {
                output.push_back(static_cast<tjs_uint8>((quad[0] << 2) |
                                                        ((quad[1] & 0x30) >> 4)));
                if(quad[2] != -2) {
                    output.push_back(static_cast<tjs_uint8>(((quad[1] & 0x0f) << 4) |
                                                            ((quad[2] & 0x3c) >> 2)));
                }
                if(quad[3] != -2) {
                    output.push_back(static_cast<tjs_uint8>(((quad[2] & 0x03) << 6) |
                                                            quad[3]));
                }
                q = 0;
            }
        }

        return output;
    }

    static ttstr md5Hex(const std::vector<tjs_uint8> &data) {
        md5_state_t state;
        md5_init(&state);
        if(!data.empty())
            md5_append(&state, data.data(), static_cast<int>(data.size()));

        tjs_uint8 digest[16];
        md5_finish(&state, digest);

        static constexpr char hex[] = "0123456789abcdef";
        char buffer[33];
        for(int i = 0; i < 16; ++i) {
            buffer[i * 2] = hex[digest[i] >> 4];
            buffer[i * 2 + 1] = hex[digest[i] & 0x0f];
        }
        buffer[32] = '\0';
        return ttstr(buffer);
    }

public:
    static tjs_error TJS_INTF_METHOD encode(tTJSVariant *result,
                                            tjs_int numparams,
                                            tTJSVariant **param,
                                            iTJSDispatch2 *) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        if(!result)
            return TJS_S_OK;

        ttstr filename = TVPGetPlacedPath(*param[0]);
        if(filename.IsEmpty()) {
            result->Clear();
            return TJS_S_OK;
        }

        tTJSBinaryStream *input = TVPCreateStream(filename, TJS_BS_READ);
        if(!input) {
            result->Clear();
            return TJS_S_OK;
        }

        std::string encoded;
        tjs_uint8 buffer[1024 * 12];
        tjs_uint read = 0;
        while((read = input->Read(buffer, sizeof(buffer))) > 0)
            encodeBlock(buffer, static_cast<tjs_int>(read), encoded);

        delete input;
        *result = encoded.c_str();
        return TJS_S_OK;
    }

    static tjs_error TJS_INTF_METHOD decode(tTJSVariant *result,
                                            tjs_int numparams,
                                            tTJSVariant **param,
                                            iTJSDispatch2 *) {
        if(numparams < 2)
            return TJS_E_BADPARAMCOUNT;

        ttstr source = param[0]->AsStringNoAddRef();
        const ttstr filename = param[1]->AsStringNoAddRef();
        if(filename.IsEmpty())
            TVPThrowExceptionMessage(TJS_N("no filename"));

        std::vector<tjs_uint8> decoded =
            decodeString(source.c_str(), static_cast<tjs_int>(source.length()));

        tTJSBinaryStream *output = TVPCreateStream(filename, TJS_BS_WRITE);
        if(!output)
            TVPThrowExceptionMessage((ttstr(TJS_N("can't open writefile: ")) +
                                      filename)
                                         .c_str());

        if(!decoded.empty())
            output->Write(decoded.data(), static_cast<tjs_uint>(decoded.size()));
        delete output;

        if(result)
            *result = md5Hex(decoded);
        return TJS_S_OK;
    }
};

NCB_REGISTER_CLASS(Base64) {
    RawCallback("encode", &Class::encode, 0);
    RawCallback("decode", &Class::decode, 0);
}
