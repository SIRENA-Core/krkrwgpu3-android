// 移植自 AetherKiri plugins/kirikiroid2.cpp（含 patch helpers）
// 合并本项目原有 kirikiroid2.dll 注册（归档格式、图片格式、压缩/文本流辅助）。
//
// 与原版差异:
//   - 本项目窄字符构建（tjs_char=char，内部 UTF-8），去掉了 boost::locale：
//     String.encode/String.decode/编码探测改用自实现 UTF-8 编解码 +
//     引擎内嵌 SJIS/GBK 查表（core/archive/encoding 的 sjis_mbtowc/gbk_mbtowc）
//   - _str_ord 返回首字符 UTF-8 解码后的码点（原版对宽字符直接取首个 tjs_char）
//   - include 头映射: kirikiroid2Compat.h 本地化, TextStream.h/TVPStorage.h 同名
//   - TJS_W -> TJS_N

#include "ncbind/ncbind.hpp"
#include "kirikiroid2Compat.h"
#include "TextStream.h"
#include "TVPStorage.h"
#include "TVPSettings.h"
#include "TVPGraphicsLoader.h"
#include "TVPScript.h"

#include <ctype.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

//---------------------------------------------------------------------------
// JPEG
//---------------------------------------------------------------------------
//0 = jlpLow
//1 = jlpMedium
//2 = jlpHigh
extern int TVPJPEGLoadPrecision;
//---------------------------------------------------------------------------

extern "C" int sjis_mbtowc(unsigned short* wc, const unsigned char* s);
extern "C" int gbk_mbtowc(unsigned short* wc, const unsigned char* s);

#define NCB_MODULE_NAME TJS_N("kirikiroid2.dll")

namespace {

// ---------------------------------------------------------------------------
// UTF-8 / 多字节编码辅助（本项目 ttstr 内部为 UTF-8）
// ---------------------------------------------------------------------------

bool decodeUtf8(const char *data, size_t length, std::vector<uint32_t> &out) {
    const auto *p = reinterpret_cast<const unsigned char *>(data);
    size_t i = 0;
    while(i < length) {
        const unsigned char c = p[i];
        uint32_t cp;
        if(c < 0x80) {
            cp = c;
            i += 1;
        } else if(c >= 0xc2 && c < 0xe0) {
            if(i + 1 >= length || (p[i + 1] & 0xc0) != 0x80)
                return false;
            cp = ((c & 0x1f) << 6) | (p[i + 1] & 0x3f);
            i += 2;
        } else if(c >= 0xe0 && c < 0xf0) {
            if(i + 2 >= length || (p[i + 1] & 0xc0) != 0x80 ||
               (p[i + 2] & 0xc0) != 0x80)
                return false;
            cp = ((c & 0x0f) << 12) | ((p[i + 1] & 0x3f) << 6) |
                 (p[i + 2] & 0x3f);
            i += 3;
        } else if(c >= 0xf0 && c < 0xf5) {
            if(i + 3 >= length || (p[i + 1] & 0xc0) != 0x80 ||
               (p[i + 2] & 0xc0) != 0x80 || (p[i + 3] & 0xc0) != 0x80)
                return false;
            cp = ((c & 0x07) << 18) | ((p[i + 1] & 0x3f) << 12) |
                 ((p[i + 2] & 0x3f) << 6) | (p[i + 3] & 0x3f);
            if(cp > 0x10ffff)
                return false;
            i += 4;
        } else {
            return false;
        }
        out.push_back(cp);
    }
    return true;
}

void appendUtf8(std::string &out, uint32_t cp) {
    if(cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if(cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if(cp < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

std::string encodeUtf8(const std::vector<uint32_t> &cps) {
    std::string out;
    for(uint32_t cp : cps)
        appendUtf8(out, cp);
    return out;
}

enum class TextEncoding { Utf8 = 0, Utf16LE, Utf16BE, Sjis, Gbk, Unsupported };

TextEncoding parseEncoding(const ttstr &value) {
    ttstr lower(value);
    lower.ToLowerCase();
    if(lower == TJS_N("utf8") || lower == TJS_N("utf-8"))
        return TextEncoding::Utf8;
    if(lower == TJS_N("sjis") || lower == TJS_N("shift_jis") ||
       lower == TJS_N("shift-jis") || lower == TJS_N("shiftjis") ||
       lower == TJS_N("cp932") || lower == TJS_N("windows-31j"))
        return TextEncoding::Sjis;
    if(lower == TJS_N("gbk") || lower == TJS_N("gb2312") ||
       lower == TJS_N("cp936"))
        return TextEncoding::Gbk;
    if(lower == TJS_N("utf16") || lower == TJS_N("utf-16") ||
       lower == TJS_N("utf-16le") || lower == TJS_N("utf16le"))
        return TextEncoding::Utf16LE;
    if(lower == TJS_N("utf-16be") || lower == TJS_N("utf16be"))
        return TextEncoding::Utf16BE;
    return TextEncoding::Unsupported;
}

const std::unordered_map<uint32_t, uint32_t> &sjisEncodeMap() {
    static const std::unordered_map<uint32_t, uint32_t> map = [] {
        std::unordered_map<uint32_t, uint32_t> m;
        for(int b = 0; b < 0x100; ++b) {
            unsigned char s[2] = { static_cast<unsigned char>(b), 0 };
            unsigned short wc = 0;
            if(sjis_mbtowc(&wc, s) == 1)
                m.emplace(wc, static_cast<uint32_t>(b));
        }
        for(int b1 = 0x81; b1 <= 0xFC; ++b1) {
            if(b1 >= 0xA1 && b1 <= 0xDF)
                continue;
            for(int b2 = 0x40; b2 <= 0xFC; ++b2) {
                if(b2 == 0x7F)
                    continue;
                unsigned char s[2] = { static_cast<unsigned char>(b1),
                                      static_cast<unsigned char>(b2) };
                unsigned short wc = 0;
                if(sjis_mbtowc(&wc, s) == 2)
                    m.emplace(wc, static_cast<uint32_t>((b1 << 8) | b2));
            }
        }
        return m;
    }();
    return map;
}

const std::unordered_map<uint32_t, uint32_t> &gbkEncodeMap() {
    static const std::unordered_map<uint32_t, uint32_t> map = [] {
        std::unordered_map<uint32_t, uint32_t> m;
        for(int b = 0; b < 0x100; ++b) {
            unsigned char s[2] = { static_cast<unsigned char>(b), 0 };
            unsigned short wc = 0;
            if(gbk_mbtowc(&wc, s) == 1)
                m.emplace(wc, static_cast<uint32_t>(b));
        }
        for(int b1 = 0x81; b1 <= 0xFE; ++b1) {
            for(int b2 = 0x40; b2 <= 0xFE; ++b2) {
                if(b2 == 0x7F)
                    continue;
                unsigned char s[2] = { static_cast<unsigned char>(b1),
                                      static_cast<unsigned char>(b2) };
                unsigned short wc = 0;
                if(gbk_mbtowc(&wc, s) == 2)
                    m.emplace(wc, static_cast<uint32_t>((b1 << 8) | b2));
            }
        }
        return m;
    }();
    return map;
}

bool decodeUtf16Bytes(const tjs_uint8 *data, size_t length, bool bigEndian,
                      std::vector<uint32_t> &out) {
    if(length % 2 != 0)
        return false;
    std::vector<unsigned short> units;
    units.reserve(length / 2);
    for(size_t i = 0; i < length; i += 2) {
        unsigned short unit = bigEndian
            ? static_cast<unsigned short>((data[i] << 8) | data[i + 1])
            : static_cast<unsigned short>(data[i] | (data[i + 1] << 8));
        units.push_back(unit);
    }
    for(size_t i = 0; i < units.size(); ++i) {
        const unsigned short unit = units[i];
        if(unit >= 0xD800 && unit <= 0xDBFF && i + 1 < units.size() &&
           units[i + 1] >= 0xDC00 && units[i + 1] <= 0xDFFF) {
            out.push_back(0x10000 + ((unit - 0xD800) << 10) +
                          (units[i + 1] - 0xDC00));
            ++i;
        } else {
            out.push_back(unit);
        }
    }
    return true;
}

bool decodeMultiByte(const tjs_uint8 *data, size_t length,
                     int (*mbtowc)(unsigned short *, const unsigned char *),
                     std::vector<uint32_t> &out) {
    size_t i = 0;
    while(i < length) {
        unsigned char buffer[2] = { data[i],
                                    static_cast<unsigned char>(i + 1 < length ? data[i + 1] : 0) };
        unsigned short wc = 0;
        const int consumed = mbtowc(&wc, buffer);
        if(consumed <= 0)
            return false;
        out.push_back(wc);
        i += static_cast<size_t>(consumed);
    }
    return true;
}

void appendUtf16(std::vector<tjs_uint8> &out, const std::vector<uint32_t> &cps,
                 bool bigEndian) {
    auto pushUnit = [&](unsigned short unit) {
        if(bigEndian) {
            out.push_back(static_cast<tjs_uint8>(unit >> 8));
            out.push_back(static_cast<tjs_uint8>(unit & 0xff));
        } else {
            out.push_back(static_cast<tjs_uint8>(unit & 0xff));
            out.push_back(static_cast<tjs_uint8>(unit >> 8));
        }
    };
    for(uint32_t cp : cps) {
        if(cp <= 0xFFFF) {
            pushUnit(static_cast<unsigned short>(cp));
        } else {
            const uint32_t v = cp - 0x10000;
            pushUnit(static_cast<unsigned short>(0xD800 + (v >> 10)));
            pushUnit(static_cast<unsigned short>(0xDC00 + (v & 0x3FF)));
        }
    }
}

tjs_error TJS_INTF_METHOD krkrStrOrd(tTJSVariant *result, tjs_int numparams,
                                     tTJSVariant **param, iTJSDispatch2 *) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    if(param[0]->Type() != tvtString) {
        if(result)
            *result = *param[0];
        return TJS_S_OK;
    }

    const tjs_char *text = param[0]->GetString();
    int code = 0;
    if(text && *text) {
        std::vector<uint32_t> cps;
        if(decodeUtf8(text, strlen(text), cps) && !cps.empty())
            code = static_cast<int>(cps[0]);
        else
            code = static_cast<unsigned char>(*text);
    }
    if(result)
        *result = code;
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD krkrSetTextEncoding(tTJSVariant *, tjs_int numparams,
                                              tTJSVariant **param,
                                              iTJSDispatch2 *) {
    if(numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    if(param[0]->Type() == tvtString)
        TVPSetDefaultReadEncoding(ttstr(*param[0]));
    return TJS_S_OK;
}

tjs_error stringEncode(tTJSVariant *result, tjs_int count,
                        tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 1)
        return TJS_E_BADPARAMCOUNT;
    const ttstr text(*args[0]);
    TextEncoding encoding = TextEncoding::Utf8;
    if(count > 1 && args[1]->Type() != tvtVoid) {
        encoding = parseEncoding(ttstr(*args[1]));
        if(encoding == TextEncoding::Unsupported)
            return TJS_E_INVALIDPARAM;
    }

    std::string bytes;
    if(encoding == TextEncoding::Utf8) {
        bytes = text.AsStdString();
    } else {
        std::vector<uint32_t> cps;
        if(!decodeUtf8(text.c_str(), static_cast<size_t>(text.GetLen()), cps))
            return TJS_E_INVALIDPARAM;
        if(encoding == TextEncoding::Utf16LE ||
           encoding == TextEncoding::Utf16BE) {
            std::vector<tjs_uint8> out;
            out.reserve(cps.size() * 2);
            appendUtf16(out, cps, encoding == TextEncoding::Utf16BE);
            bytes.assign(reinterpret_cast<const char *>(out.data()), out.size());
        } else {
            const auto &map = encoding == TextEncoding::Sjis ? sjisEncodeMap()
                                                             : gbkEncodeMap();
            for(uint32_t cp : cps) {
                if(cp > 0xFFFF)
                    return TJS_E_INVALIDPARAM;
                const auto it = map.find(cp);
                if(it == map.end())
                    return TJS_E_INVALIDPARAM;
                const uint32_t value = it->second;
                if(value <= 0xFF) {
                    bytes.push_back(static_cast<char>(value));
                } else {
                    bytes.push_back(static_cast<char>(value >> 8));
                    bytes.push_back(static_cast<char>(value & 0xFF));
                }
            }
        }
    }

    if(bytes.size() > std::numeric_limits<tjs_uint>::max())
        return TJS_E_INVALIDPARAM;
    if(result) {
        auto *octet = TJSAllocVariantOctet(
            reinterpret_cast<const tjs_uint8 *>(bytes.data()),
            static_cast<tjs_uint>(bytes.size()));
        *result = octet;
        if(octet)
            octet->Release();
    }
    return TJS_S_OK;
}

tjs_error stringDecode(tTJSVariant *result, tjs_int count,
                        tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 1)
        return TJS_E_BADPARAMCOUNT;
    auto *octet = args[0]->AsOctetNoAddRef();
    if(!octet || !octet->GetLength()) {
        if(result)
            *result = TJS_N("");
        return TJS_S_OK;
    }

    const tjs_uint8 *bytes = octet->GetData();
    size_t length = octet->GetLength();
    TextEncoding encoding = TextEncoding::Utf8;
    if(count > 1 && args[1]->Type() != tvtVoid &&
       !ttstr(*args[1]).IsEmpty()) {
        encoding = parseEncoding(ttstr(*args[1]));
        if(encoding == TextEncoding::Unsupported)
            return TJS_E_INVALIDPARAM;
    } else if(length >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe) {
        encoding = TextEncoding::Utf16LE;
        bytes += 2;
        length -= 2;
    } else if(length >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff) {
        encoding = TextEncoding::Utf16BE;
        bytes += 2;
        length -= 2;
    } else if(length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb &&
              bytes[2] == 0xbf) {
        bytes += 3;
        length -= 3;
    }

    std::string utf8;
    if(encoding == TextEncoding::Utf8) {
        std::vector<uint32_t> cps;
        if(!decodeUtf8(reinterpret_cast<const char *>(bytes), length, cps))
            return TJS_E_INVALIDPARAM;
        utf8.assign(reinterpret_cast<const char *>(bytes), length);
    } else {
        std::vector<uint32_t> cps;
        bool ok = false;
        switch(encoding) {
            case TextEncoding::Utf16LE:
                ok = decodeUtf16Bytes(bytes, length, false, cps);
                break;
            case TextEncoding::Utf16BE:
                ok = decodeUtf16Bytes(bytes, length, true, cps);
                break;
            case TextEncoding::Sjis:
                ok = decodeMultiByte(bytes, length, sjis_mbtowc, cps);
                break;
            case TextEncoding::Gbk:
                ok = decodeMultiByte(bytes, length, gbk_mbtowc, cps);
                break;
            default:
                break;
        }
        if(!ok)
            return TJS_E_INVALIDPARAM;
        utf8 = encodeUtf8(cps);
    }

    if(result)
        *result = ttstr(utf8);
    return TJS_S_OK;
}

void returnPair(tTJSVariant *result, tjs_error status,
                const tTJSVariant &value) {
    if(!result)
        return;
    iTJSDispatch2 *array = TJSCreateArrayObject();
    const tTJSVariant code(static_cast<tjs_int>(status));
    array->PropSetByNum(TJS_MEMBERENSURE, 0, &code, array);
    array->PropSetByNum(TJS_MEMBERENSURE, 1, &value, array);
    *result = tTJSVariant(array, array);
    array->Release();
}

// Kirikiroid's Object helpers expose the dispatch ABI, including its status
// values and numeric member dispatch. Scripts.propGet/propSet use a different
// calling convention and cannot serve as aliases for these entry points.
struct Member {
    ttstr name;
    tjs_int index = 0;
    bool numeric = false;
    bool unnamed = false;

    explicit Member(const tTJSVariant &value) {
        numeric = value.Type() == tvtInteger || value.Type() == tvtReal;
        unnamed = value.Type() == tvtVoid;
        if(value.Type() == tvtOctet)
            TJSThrowFrom_tjs_error(TJS_E_INVALIDPARAM, nullptr);
        if(numeric) index = static_cast<tjs_int>(value.AsInteger());
        else if(!unnamed) name = ttstr(value);
    }
    const tjs_char *text() const { return unnamed ? nullptr : name.c_str(); }
};

tjs_error objectContext(tTJSVariant *result, tjs_int count,
                         tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 1) return TJS_E_BADPARAMCOUNT;
    const auto object = args[0]->AsObjectClosureNoAddRef();
    if(result) *result = tTJSVariant(object.ObjThis, object.ObjThis);
    return TJS_S_OK;
}

tjs_error objectHasMember(tTJSVariant *result, tjs_int count,
                           tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    const auto object = args[0]->AsObjectClosureNoAddRef();
    const bool numeric = args[1]->Type() == tvtInteger;
    const ttstr name = numeric ? ttstr() : ttstr(*args[1]);
    const tjs_uint32 flags = count > 2
        ? static_cast<tjs_uint32>(args[2]->AsInteger())
        : TJS_MEMBERMUSTEXIST;
    tTJSVariant value;
    const auto status = numeric
        ? object.PropGetByNum(flags, static_cast<tjs_int>(args[1]->AsInteger()),
                               &value, nullptr)
        : object.PropGet(flags, name.c_str(), nullptr, &value, nullptr);
    if(status != TJS_E_MEMBERNOTFOUND && TJS_FAILED(status))
        return status;
    if(result) *result = status != TJS_E_MEMBERNOTFOUND;
    return TJS_S_OK;
}

enum class DispatchOperation { Call, Get, Set, Count, Delete, Invalidate,
                                Valid, InstanceOf };

template<DispatchOperation operation>
tjs_error objectDispatch(tTJSVariant *result, tjs_int count,
                          tTJSVariant **args, iTJSDispatch2 *) {
    constexpr bool needsValue = operation == DispatchOperation::Set ||
                                 operation == DispatchOperation::InstanceOf;
    if(count < (needsValue ? 4 : 3)) return TJS_E_BADPARAMCOUNT;
    const auto object = args[0]->AsObjectClosureNoAddRef();
    if(!object.Object) return TJS_E_INVALIDOBJECT;
    const auto flags = static_cast<tjs_uint32>(args[1]->AsInteger());
    const Member member(*args[2]);
    tTJSVariant value;
    tjs_error status;
    if constexpr(operation == DispatchOperation::Call) {
        status = member.numeric
            ? object.FuncCallByNum(flags, member.index, &value,
                                    count - 3, args + 3, nullptr)
            : object.FuncCall(flags, member.text(), nullptr, &value,
                              count - 3, args + 3, nullptr);
        returnPair(result, status, value);
    } else if constexpr(operation == DispatchOperation::Get) {
        status = member.numeric
            ? object.PropGetByNum(flags, member.index, &value, nullptr)
            : object.PropGet(flags, member.text(), nullptr, &value, nullptr);
        returnPair(result, status, value);
    } else if constexpr(operation == DispatchOperation::Count) {
        tjs_int size = -1;
        status = member.numeric
            ? object.GetCountByNum(&size, member.index, nullptr)
            : object.GetCount(&size, member.text(), nullptr, nullptr);
        returnPair(result, status, tTJSVariant(size));
    } else {
        if constexpr(operation == DispatchOperation::Set) {
            status = member.numeric
                ? object.PropSetByNum(flags, member.index, args[3], nullptr)
                : object.PropSet(flags, member.text(), nullptr, args[3], nullptr);
        } else if constexpr(operation == DispatchOperation::Delete) {
            status = member.numeric
                ? object.DeleteMemberByNum(flags, member.index, nullptr)
                : object.DeleteMember(flags, member.text(), nullptr, nullptr);
        } else if constexpr(operation == DispatchOperation::Invalidate) {
            status = member.numeric
                ? object.InvalidateByNum(flags, member.index, nullptr)
                : object.Invalidate(flags, member.text(), nullptr, nullptr);
        } else if constexpr(operation == DispatchOperation::Valid) {
            status = member.numeric
                ? object.IsValidByNum(flags, member.index, nullptr)
                : object.IsValid(flags, member.text(), nullptr, nullptr);
        } else {
            ttstr className(*args[3]);
            status = member.numeric
                ? object.IsInstanceOf(flags, member.index,
                    className.Independ(), nullptr)
                : object.IsInstanceOf(flags, member.text(), nullptr,
                    className.c_str(), nullptr);
        }
        if(result) *result = static_cast<tjs_int>(status);
    }
    return TJS_S_OK;
}

tjs_error objectEnum(tTJSVariant *result, tjs_int count,
                      tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    const auto object = args[0]->AsObjectClosureNoAddRef();
    auto callback = args[1]->AsObjectClosureNoAddRef();
    const auto flags = count > 2
        ? static_cast<tjs_uint32>(args[2]->AsInteger()) : TJS_IGNOREPROP;
    return object.EnumMembers(flags, &callback, nullptr);
}

class ScriptProperty final : public tTJSDispatch {
    tTJSVariant getter_, setter_;
public:
    ScriptProperty(tTJSVariant getter, tTJSVariant setter) :
        getter_(std::move(getter)), setter_(std::move(setter)) {}

    tjs_error PropGet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                       tTJSVariant *result, iTJSDispatch2 *thisObject) override {
        if(name) return tTJSDispatch::PropGet(flag, name, hint, result, thisObject);
        if(getter_.Type() != tvtObject) return TJS_E_ACCESSDENYED;
        return getter_.AsObjectClosureNoAddRef().FuncCall(
            0, nullptr, nullptr, result, 0, nullptr, thisObject);
    }
    tjs_error PropSet(tjs_uint32 flag, const tjs_char *name, tjs_uint32 *hint,
                       const tTJSVariant *value, iTJSDispatch2 *thisObject) override {
        if(name) return tTJSDispatch::PropSet(flag, name, hint, value, thisObject);
        if(setter_.Type() != tvtObject) return TJS_E_ACCESSDENYED;
        auto *argument = const_cast<tTJSVariant *>(value);
        return setter_.AsObjectClosureNoAddRef().FuncCall(
            0, nullptr, nullptr, nullptr, 1, &argument, thisObject);
    }
    tjs_error IsInstanceOf(tjs_uint32 flag, const tjs_char *name,
                            tjs_uint32 *hint, const tjs_char *className,
                            iTJSDispatch2 *thisObject) override {
        if(!name && !TJS_strcmp(className, TJS_N("Property"))) return TJS_S_TRUE;
        return tTJSDispatch::IsInstanceOf(flag, name, hint, className, thisObject);
    }
};

tjs_error objectProperty(tTJSVariant *, tjs_int count,
                          tTJSVariant **args, iTJSDispatch2 *) {
    if(count < 2) return TJS_E_BADPARAMCOUNT;
    const auto target = args[0]->AsObjectClosureNoAddRef();
    const auto descriptor = args[1]->AsObjectClosureNoAddRef();
    tTJSVariant name, getter, setter;
    if(TJS_FAILED(descriptor.PropGet(TJS_MEMBERMUSTEXIST, TJS_N("name"),
                                      nullptr, &name, nullptr)))
        return TJS_E_INVALIDPARAM;
    descriptor.PropGet(TJS_MEMBERMUSTEXIST, TJS_N("getter"), nullptr, &getter, nullptr);
    descriptor.PropGet(TJS_MEMBERMUSTEXIST, TJS_N("setter"), nullptr, &setter, nullptr);
    if(getter.Type() == tvtVoid && setter.Type() == tvtVoid)
        return TJS_E_INVALIDPARAM;
    auto *property = new ScriptProperty(getter, setter);
    tTJSVariant value(property, property);
    property->Release();
    const ttstr memberName(name);
    return target.PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP,
                           memberName.c_str(), nullptr, &value, nullptr);
}

void registerPatchHelpers() {
    auto *global = TVPGetScriptEngine()->GetGlobalNoAddRef();
    const auto stringClass = TVPGetKirikiroidNamespace(global, TJS_N("String"));
    const auto objectClass = TVPGetKirikiroidNamespace(global, TJS_N("Object"));
    auto *strings = stringClass.AsObjectNoAddRef();
    auto *objects = objectClass.AsObjectNoAddRef();
    TVPRegisterKirikiroidMethod(strings, TJS_N("encode"), stringEncode);
    TVPRegisterKirikiroidMethod(strings, TJS_N("decode"), stringDecode);
    TVPRegisterKirikiroidMethod(strings, TJS_N("ord"), krkrStrOrd);
    TVPRegisterKirikiroidMethod(objects, TJS_N("getThisObject"), objectContext);
    TVPRegisterKirikiroidMethod(objects, TJS_N("hasMember"), objectHasMember);
    TVPRegisterKirikiroidMethod(objects, TJS_N("regProperty"), objectProperty);
    TVPRegisterKirikiroidMethod(objects, TJS_N("funcCall"), objectDispatch<DispatchOperation::Call>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("propGet"), objectDispatch<DispatchOperation::Get>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("propSet"), objectDispatch<DispatchOperation::Set>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("getCount"), objectDispatch<DispatchOperation::Count>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("enumMembers"), objectEnum);
    TVPRegisterKirikiroidMethod(objects, TJS_N("deleteMember"), objectDispatch<DispatchOperation::Delete>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("invalidate"), objectDispatch<DispatchOperation::Invalidate>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("isValid"), objectDispatch<DispatchOperation::Valid>);
    TVPRegisterKirikiroidMethod(objects, TJS_N("isInstanceOf"), objectDispatch<DispatchOperation::InstanceOf>);
    const std::pair<const tjs_char *, tjs_int> flags[] = {
        {TJS_N("MEMBERENSURE"), TJS_MEMBERENSURE},
        {TJS_N("IGNOREPROP"), TJS_IGNOREPROP},
        {TJS_N("HIDDENMEMBER"), TJS_HIDDENMEMBER},
        {TJS_N("STATICMEMBER"), TJS_STATICMEMBER},
        {TJS_N("ENUM_NO_VALUE"), TJS_ENUM_NO_VALUE}};
    for(const auto &entry : flags) {
        const tTJSVariant value(entry.second);
        const auto status = objects->PropSet(
            TJS_MEMBERENSURE | TJS_IGNOREPROP | TJS_STATICMEMBER,
            entry.first, nullptr, &value, objects);
        if(TJS_FAILED(status)) TJSThrowFrom_tjs_error(status, entry.first);
    }
    TVPRegisterKirikiroidStreamHelpers(global);
}

} // namespace

tTJSVariant TVPGetKirikiroidNamespace(iTJSDispatch2 *parent, const tjs_char *name) {
    tTJSVariant result;
    const auto status = parent->PropGet(TJS_MEMBERMUSTEXIST | TJS_IGNOREPROP,
                                         name, nullptr, &result, parent);
    if(TJS_SUCCEEDED(status) && result.Type() == tvtObject &&
       result.AsObjectNoAddRef())
        return result;
    if(status != TJS_E_MEMBERNOTFOUND && TJS_FAILED(status))
        TJSThrowFrom_tjs_error(status, name);
    // A real TJS class preserves the reference's instanceof/static-member
    // behavior. Do not replace a namespace that the host already provided.
    const ttstr source = ttstr(TJS_N("class ")) + name + TJS_N(" {}");
    TVPGetScriptEngine()->ExecScript(source);
    const auto readStatus = parent->PropGet(0, name, nullptr, &result, parent);
    if(TJS_FAILED(readStatus)) TJSThrowFrom_tjs_error(readStatus, name);
    return result;
}

void TVPRegisterKirikiroidMethod(iTJSDispatch2 *object, const tjs_char *name,
                                 tTJSNativeClassMethodCallback callback) {
    auto *method = TJSCreateNativeClassMethod(callback);
    tTJSVariant value(method);
    method->Release();
    const auto status = object->PropSet(
        TJS_MEMBERENSURE | TJS_IGNOREPROP | TJS_STATICMEMBER,
        name, nullptr, &value, object);
    if(TJS_FAILED(status)) TJSThrowFrom_tjs_error(status, name);
}

NCB_REGISTER_FUNCTION(_str_ord, krkrStrOrd);
NCB_ATTACH_FUNCTION(setTextEncoding, Storages, krkrSetTextEncoding);

extern tTVPArchive* TVPOpenTARArchive(const ttstr& name, tTJSBinaryStream* st, bool normalizeFileName);
extern tTVPArchive* TVPOpenZIPArchive(const ttstr& name, tTJSBinaryStream* st, bool normalizeFileName);
extern tTVPArchive* TVPOpen7ZArchive(const ttstr& name, tTJSBinaryStream* st, bool normalizeFileName);
extern tTVPRegisterGraphicInfo _jpegGraphicInfo;
extern tTVPRegisterGraphicInfo _pngGraphicInfo;
extern tTVPRegisterGraphicInfo _webpGraphicInfo;

void kirikiroid2_init()
{
    // 添加封包格式
    TVPRegisterArchiveFormat(TVPOpenTARArchive);
    TVPRegisterArchiveFormat(TVPOpenZIPArchive);
    TVPRegisterArchiveFormat(TVPOpen7ZArchive);
    // 添加图片格式
    tTJSVariant opt;
    // check TVPJPEGFastLoad option
    // this specifies precision for JPEG decoding
    if (TVPGetCommandLine(TJS_N("-jpegdec"), &opt))
    {
        ttstr str(opt);
        if (str == TJS_N("normal"))
            TVPJPEGLoadPrecision = 1;
        else if (str == TJS_N("low"))
            TVPJPEGLoadPrecision = 0;
        else if (str == TJS_N("high"))
            TVPJPEGLoadPrecision = 2;
    }
    TVPRegisterGraphicLoadingHandler(&_jpegGraphicInfo);
    TVPRegisterGraphicLoadingHandler(&_pngGraphicInfo);
    TVPRegisterGraphicLoadingHandler(&_webpGraphicInfo);
    // Kirikiroid2 移植运行时为补丁脚本提供的 String/Object/IO 辅助 API
    registerPatchHelpers();
}

void kirikiroid2_done()
{
    TVPUnregisterArchiveFormat(TVPOpenTARArchive);
    TVPUnregisterArchiveFormat(TVPOpenZIPArchive);
    TVPUnregisterArchiveFormat(TVPOpen7ZArchive);
    TVPUnregisterGraphicLoadingHandler(&_jpegGraphicInfo);
    TVPUnregisterGraphicLoadingHandler(&_pngGraphicInfo);
    TVPUnregisterGraphicLoadingHandler(&_webpGraphicInfo);
}

NCB_PRE_REGIST_CALLBACK(kirikiroid2_init);
NCB_POST_UNREGIST_CALLBACK(kirikiroid2_done);
