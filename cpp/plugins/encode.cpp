/**
 * 移植自 AetherKiri 项目 cpp/plugins/encode.cpp
 * 移植日期：2026-09-02
 * 与原版差异：
 *  - include 映射："ncbind.hpp" → "ncbind/ncbind.hpp"；移除 "PluginStub.h" 与
 *    "tp_stub.h"（本项目插件与宿主一体编译，ncbind.hpp 已提供全部所需声明）。
 *  - 编码表头 e2u.h / hojo2u.h / u2e.h 原样复制到本目录，未做修改。
 *  - 本项目为窄字符构建（tjs_char=char，内部 UTF-8；tjs_wchar=char16_t）：
 *    * 所有 TJS_W(...) 改为 TJS_N(...)；
 *    * 原版直接以 tjs_char(=wchar) 逐字符查编码表，现 decode/encode 均经
 *      tjs_wchar(char16_t) 中转：ttstr(UTF-8) --TVPUtf8ToWideCharString-->
 *      tjs_wchar 序列 --查表--> 目标编码字节，反向同理（TVPWideCharToUtf8String）；
 *    * decodeUtf8 与原版一致仅接受 1~3 字节序列（BMP 内），校验通过后因本项目
 *      ttstr 内部即 UTF-8，直接以原始字节构造字符串；
 *    * encodeUtf8 因输入 ttstr 本身就是 UTF-8，直接输出字节（等价于原版的
 *      逐宽字符 UTF-8 编码）。
 *  - TJS_NATIVE_CLASSID_NAME 宏重定义块保留：本项目 tjsNative.h 非
 *    __TP_STUB_H__ 编译，与 csvParser.cpp 相同，需该 hack 才能在全局函数中
 *    用 TJS_BEGIN_NATIVE_MEMBERS 注册插件原生类。
 *  - 其余 API（TJSCreateNativeClassForPlugin、TJSGetMessageMapMessage、
 *    TVPGetScriptDispatch、tTJSVariantOctet 等）本项目均有同名等价实现。
 */

#include "ncbind/ncbind.hpp"

#include "e2u.h"
#include "hojo2u.h"
#include "u2e.h"

#include <algorithm>
#include <vector>

#define NCB_MODULE_NAME TJS_N("encode.dll")

namespace {

ttstr invalidEncodingMessage(const ttstr &encoding) {
    return encoding + TJS_N(" is not a supported encoding");
}

tTJSVariantOctet *makeOctet(const std::vector<tjs_uint8> &data) {
    return TJSAllocVariantOctet(data.empty() ? nullptr : data.data(),
                                static_cast<tjs_uint>(data.size()));
}

void ensureBytes(tjs_int index, tjs_int needed, tjs_int length,
                 const tjs_char *encoding) {
    if(index + needed >= length)
        TVPThrowExceptionMessage((ttstr(TJS_N("invalid ")) + encoding +
                                  TJS_N(" sequence"))
                                     .c_str());
}

// tjs_wchar 序列（0 终止）→ ttstr（本项目 ttstr 内部即 UTF-8，需经宽字符中转）
ttstr wideToTtstr(const std::vector<tjs_wchar> &chars) {
    tjs_int64 len = TVPWideCharToUtf8String(chars.data(), nullptr);
    if(len <= 0)
        return TJS_N("");
    std::vector<char> buf(static_cast<size_t>(len) + 1);
    TVPWideCharToUtf8String(chars.data(), buf.data());
    buf[static_cast<size_t>(len)] = 0;
    return ttstr(buf.data());
}

// ttstr（UTF-8）→ tjs_wchar 序列（0 终止）；编码转换需 wchar 中转
std::vector<tjs_wchar> ttstrToWide(const ttstr &str) {
    const char *src = str.c_str();
    tjs_int64 len = TVPUtf8ToWideCharString(src, nullptr);
    if(len <= 0)
        return std::vector<tjs_wchar>(1, 0);
    std::vector<tjs_wchar> wide(static_cast<size_t>(len) + 1);
    TVPUtf8ToWideCharString(src, wide.data());
    wide[static_cast<size_t>(len)] = 0;
    return wide;
}

tjs_wchar eucJp0208ToUnicode(tjs_uint8 hiByte, tjs_uint8 lowByte) {
    const int hi = hiByte & 0x7f;
    const int low = lowByte & 0x7f;
    if(32 <= hi && hi <= 127 && 32 <= low && low <= 127) {
        const int key = (hi - 32) * 96 + (low - 32);
        const unsigned short value = e2u_tbl[key];
        return value != 0 ? static_cast<tjs_wchar>(value) : TJS_N('?');
    }
    return TJS_N('?');
}

ttstr decodeUtf8(tTJSVariantOctet *octet) {
    if(!octet)
        return TJS_N("");

    const tjs_uint8 *data = octet->GetData();
    const tjs_int length = octet->GetLength();

    // 与原版一致：仅接受 1~3 字节序列（BMP 内），更长序列抛异常
    for(tjs_int i = 0; i < length; ++i) {
        if(data[i] <= 0x7f) {
        } else if(data[i] <= 0xdf) {
            ensureBytes(i, 1, length, TJS_N("UTF-8"));
            i += 1;
        } else if(data[i] <= 0xef) {
            ensureBytes(i, 2, length, TJS_N("UTF-8"));
            i += 2;
        } else {
            TVPThrowExceptionMessage(TJS_N("invalid UTF-8 sequence"));
        }
    }

    // 本项目 ttstr 内部即 UTF-8，原始字节可直接作为字符串内容
    // （原版逐字节重组宽字符后再构造 ttstr，等价）
    return ttstr(reinterpret_cast<const tjs_char *>(data), length);
}

ttstr decodeEucJp(tTJSVariantOctet *octet) {
    if(!octet)
        return TJS_N("");

    const tjs_uint8 *euc = octet->GetData();
    const tjs_int length = octet->GetLength();
    std::vector<tjs_wchar> chars;

    for(tjs_int i = 0; i < length; ++i) {
        if(euc[i] < 0x80) {
            chars.push_back(euc[i]);
        } else if(euc[i] == 0x8e) {
            ensureBytes(i, 1, length, TJS_N("EUC-JP"));
            tjs_uint8 value = 0;
            if(euc[i + 1] >= 0xa1 && euc[i + 1] <= 0xdf)
                value = euc[i + 1] - 0x40;
            chars.push_back(0xff00 | value);
            ++i;
        } else if(euc[i] == 0x8f) {
            ensureBytes(i, 2, length, TJS_N("EUC-JP"));
            const int hi = euc[i + 1] & 0x7f;
            const int low = euc[i + 2] & 0x7f;
            unsigned short value = 0;
            if(32 <= hi && hi <= 127 && 32 <= low && low <= 127)
                value = hojo2u_tbl[(hi - 32) * 96 + (low - 32)];
            chars.push_back(value != 0 ? static_cast<tjs_wchar>(value)
                                       : TJS_N('?'));
            i += 2;
        } else if(euc[i] < 0xa0) {
            // Ignore C1 controls, matching the original plugin.
        } else {
            ensureBytes(i, 1, length, TJS_N("EUC-JP"));
            chars.push_back(eucJp0208ToUnicode(euc[i], euc[i + 1]));
            ++i;
        }
    }

    chars.push_back(0);
    return wideToTtstr(chars);
}

ttstr decodeShiftJis(tTJSVariantOctet *octet) {
    if(!octet)
        return TJS_N("");

    const tjs_uint8 *sjis = octet->GetData();
    const tjs_int length = octet->GetLength();
    std::vector<tjs_wchar> chars;

    for(tjs_int i = 0; i < length; ++i) {
        const tjs_uint8 first = sjis[i];
        if(first < 0x80) {
            chars.push_back(first);
        } else if(0xa1 <= first && first <= 0xdf) {
            chars.push_back(0xff00 | (first - 0x40));
        } else {
            ensureBytes(i, 1, length, TJS_N("Shift_JIS"));
            const tjs_uint8 second = sjis[i + 1];
            const int adjusted = first < 0xa0 ? first - 0x81 : first - 0xc1;
            int row = adjusted * 2 + 0x21;
            int cell = 0;
            if(second >= 0x9f) {
                ++row;
                cell = second - 0x7e;
            } else {
                cell = second - (second >= 0x80 ? 0x20 : 0x1f);
            }
            chars.push_back(eucJp0208ToUnicode(row | 0x80, cell | 0x80));
            ++i;
        }
    }

    chars.push_back(0);
    return wideToTtstr(chars);
}

tTJSVariantOctet *encodeUtf8(const ttstr &str) {
    // 本项目 ttstr 内部即 UTF-8，字节内容即为编码结果
    // （原版逐宽字符手动编码 UTF-8，等价）
    const tjs_uint8 *data =
        reinterpret_cast<const tjs_uint8 *>(str.c_str());
    const tjs_int length = str.GetLen();
    std::vector<tjs_uint8> bytes(data, data + length);
    return makeOctet(bytes);
}

tTJSVariantOctet *encodeEucJp(const ttstr &str) {
    std::vector<tjs_uint8> bytes;
    const std::vector<tjs_wchar> wide = ttstrToWide(str);
    for(size_t i = 0; wide[i]; ++i) {
        const unsigned short value = u2e_tbl[wide[i]];
        if(value == 0) {
            bytes.push_back('?');
        } else if(value < 0x80) {
            bytes.push_back(static_cast<tjs_uint8>(value));
        } else if(value > 0xa0 && value <= 0xdf) {
            bytes.push_back(0x8e);
            bytes.push_back(value & 0xff);
        } else if(value >= 0x2121 && value <= 0x6d63) {
            bytes.push_back(0x8f);
            bytes.push_back((value >> 8) | 0x80);
            bytes.push_back((value & 0xff) | 0x80);
        } else if(value != 0xffff) {
            bytes.push_back(value >> 8);
            bytes.push_back(value & 0xff);
        }
    }
    return makeOctet(bytes);
}

tTJSVariantOctet *encodeShiftJis(const ttstr &str) {
    std::vector<tjs_uint8> bytes;
    const std::vector<tjs_wchar> wide = ttstrToWide(str);
    for(size_t i = 0; wide[i]; ++i) {
        const unsigned short value = u2e_tbl[wide[i]];
        if(value == 0) {
            bytes.push_back('?');
        } else if(value < 0x80) {
            bytes.push_back(static_cast<tjs_uint8>(value));
        } else if(value > 0xa0 && value <= 0xdf) {
            bytes.push_back(value & 0xff);
        } else if(value != 0xffff && value >= 0xa1a1 && value <= 0xfefe) {
            const int row = (value >> 8) & 0x7f;
            const int cell = value & 0x7f;
            bytes.push_back(((row - 1) >> 1) + (row <= 0x5e ? 0x81 : 0xc1));
            bytes.push_back(cell + ((row & 1) != 0
                                        ? (cell <= 0x5f ? 0x1f : 0x20)
                                        : 0x7e));
        } else {
            bytes.push_back('?');
        }
    }
    return makeOctet(bytes);
}

class NI_Encode : public tTJSNativeInstance {
public:
    tjs_error Construct(tjs_int, tTJSVariant **, iTJSDispatch2 *) override {
        TVPThrowExceptionMessage(
            TJSGetMessageMapMessage(TJS_N("TVPCannotCreateInstance")).c_str());
        return TJS_E_FAIL;
    }

    static ttstr decode(tTJSVariant *data, const ttstr &encoding) {
        if(encoding == TJS_N("UTF-8"))
            return decodeUtf8(data->AsOctetNoAddRef());
        if(encoding == TJS_N("EUC-JP"))
            return decodeEucJp(data->AsOctetNoAddRef());
        if(encoding == TJS_N("Shift_JIS"))
            return decodeShiftJis(data->AsOctetNoAddRef());
        TVPThrowExceptionMessage(invalidEncodingMessage(encoding).c_str());
        return TJS_N("");
    }

    static tTJSVariantOctet *encode(const ttstr &str, const ttstr &encoding) {
        if(encoding == TJS_N("UTF-8"))
            return encodeUtf8(str);
        if(encoding == TJS_N("EUC-JP"))
            return encodeEucJp(str);
        if(encoding == TJS_N("Shift_JIS"))
            return encodeShiftJis(str);
        TVPThrowExceptionMessage(invalidEncodingMessage(encoding).c_str());
        return makeOctet({});
    }
};

iTJSNativeInstance *Create_NI_Encode() { return new NI_Encode(); }

void addGlobalClass(const tjs_char *name, iTJSDispatch2 *klass) {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;

    tTJSVariant value(klass);
    klass->Release();
    global->PropSet(TJS_MEMBERENSURE, name, nullptr, &value, global);
    global->Release();
}

} // namespace

#ifdef TJS_NATIVE_CLASSID_NAME
#undef TJS_NATIVE_CLASSID_NAME
#undef TJS_NCM_REG_THIS
#undef TJS_NATIVE_SET_ClassID
#endif
#define TJS_NCM_REG_THIS classobj
#define TJS_NATIVE_SET_ClassID TJS_NATIVE_CLASSID_NAME = TJS_NCM_CLASSID;
#define TJS_NATIVE_CLASSID_NAME ClassID_Encode
static tjs_int32 TJS_NATIVE_CLASSID_NAME = -1;

static iTJSDispatch2 *Create_NC_Encode() {
    tTJSNativeClassForPlugin *classobj =
        TJSCreateNativeClassForPlugin(TJS_N("Encode"), Create_NI_Encode);

    TJS_BEGIN_NATIVE_MEMBERS(Encode)

    TJS_DECL_EMPTY_FINALIZE_METHOD

    TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL_NO_INSTANCE(Encode) {
        return TJS_S_OK;
    }
    TJS_END_NATIVE_CONSTRUCTOR_DECL(Encode)

    TJS_BEGIN_NATIVE_METHOD_DECL(decode) {
        if(numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        if(param[0]->Type() != tvtOctet || param[1]->Type() != tvtString)
            return TJS_E_INVALIDPARAM;

        if(result)
            *result = NI_Encode::decode(param[0], ttstr(*param[1]));
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(decode)

    TJS_BEGIN_NATIVE_METHOD_DECL(encode) {
        if(numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        if(param[0]->Type() != tvtString || param[1]->Type() != tvtString)
            return TJS_E_INVALIDPARAM;

        if(result)
            *result = NI_Encode::encode(ttstr(*param[0]), ttstr(*param[1]));
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(encode)

    TJS_END_NATIVE_MEMBERS

    return classobj;
}

static void InitPlugin_Encode() {
    addGlobalClass(TJS_N("Encode"), Create_NC_Encode());
}

NCB_PRE_REGIST_CALLBACK(InitPlugin_Encode);
