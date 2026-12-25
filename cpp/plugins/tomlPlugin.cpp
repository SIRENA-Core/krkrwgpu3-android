/**
 * 移植自 AetherKiri 项目 cpp/plugins/tomlPlugin.cpp
 * 移植日期：2026-09-02
 * 与原版差异：
 *  - include 映射："ncbind.hpp" → "ncbind/ncbind.hpp"；"StorageIntf.h" →
 *    "TVPStorage.h"；移除 "tp_stub.h"；"TextStream.h" 保持（本项目同名同接口）。
 *  - KBAD 数据包：原版依赖 kbadDataPack.h 的 TVPDecodeKbadDataPack，本项目无
 *    该文件，改用 tjsBinarySerializer.h + UtilStreams.h 以相同格式
 *    （"KBAD100\0" 头 + Array/Dictionary.loadStruct 二进制序列化）解析，
 *    与 scriptsEx.cpp 的 Scripts.loadDataPack 原生路径同款写法。
 *  - 日志：原版使用 spdlog 输出 trace 诊断（AETHERKIRI_TOML_TRACE 环境变量
 *    控制），本项目无 spdlog，改为 TVPAddLog 输出等价内容的一行日志。
 *  - 本项目为窄字符构建（tjs_char=char，内部 UTF-8）：
 *    * 所有 TJS_W(...) 改为 TJS_N(...)；
 *    * TomlString 即 std::string，与 ttstr 互转用 c_str() 直接构造；
 *    * \uXXXX 转义原版直接截断为单个宽字符，现需经 tjs_wchar(char16_t) 中转
 *      后用 TVPWideCharToUtf8String 编码为 UTF-8 多字节序列（parseEscape 返回
 *      类型由单字符改为字符串）。
 */

#include "ncbind/ncbind.hpp"

#include "TVPStorage.h"
#include "TextStream.h"
#include "tjsBinarySerializer.h"
#include "UtilStreams.h"

#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#define NCB_MODULE_NAME TJS_N("toml.dll")

namespace {

using TomlString = std::basic_string<tjs_char>;

bool isSpace(tjs_char ch) {
    return ch == TJS_N(' ') || ch == TJS_N('\t') || ch == TJS_N('\r') ||
           ch == TJS_N('\n') || ch == static_cast<tjs_char>(0xfeff);
}

bool isDigit(tjs_char ch) { return ch >= TJS_N('0') && ch <= TJS_N('9'); }

bool isHexDigit(tjs_char ch) {
    return isDigit(ch) || (ch >= TJS_N('a') && ch <= TJS_N('f')) ||
           (ch >= TJS_N('A') && ch <= TJS_N('F'));
}

tjs_int hexValue(tjs_char ch) {
    if(ch >= TJS_N('0') && ch <= TJS_N('9'))
        return ch - TJS_N('0');
    if(ch >= TJS_N('a') && ch <= TJS_N('f'))
        return ch - TJS_N('a') + 10;
    if(ch >= TJS_N('A') && ch <= TJS_N('F'))
        return ch - TJS_N('A') + 10;
    return -1;
}

TomlString trim(const TomlString &value) {
    size_t begin = 0;
    size_t end = value.size();
    while(begin < end && isSpace(value[begin]))
        ++begin;
    while(end > begin && isSpace(value[end - 1]))
        --end;
    return value.substr(begin, end - begin);
}

// 将 BMP 码位经 tjs_wchar(char16_t) 中转编码为 UTF-8 的 TomlString 片段
// （本项目 ttstr/TomlString 内部即 UTF-8，宽字符转换需走 TVPWideCharToUtf8String）
TomlString unicodeToTomlString(tjs_uint32 code) {
    tjs_wchar wide = static_cast<tjs_wchar>(code);
    tjs_int64 len = TVPWideCharToUtf8String(&wide, nullptr);
    if(len <= 0)
        return TomlString();
    TomlString out(static_cast<size_t>(len), TJS_N('\0'));
    TVPWideCharToUtf8String(&wide, &out[0]);
    return out;
}

tTJSVariant makeDictionary() {
    iTJSDispatch2 *dict = TJSCreateDictionaryObject();
    tTJSVariant value(dict, dict);
    dict->Release();
    return value;
}

tTJSVariant makeArray() {
    iTJSDispatch2 *array = TJSCreateArrayObject();
    tTJSVariant value(array, array);
    array->Release();
    return value;
}

void setDictionaryValue(iTJSDispatch2 *dict, const TomlString &key,
                        tTJSVariant &value) {
    if(!dict)
        return;
    dict->PropSet(TJS_MEMBERENSURE, key.c_str(), nullptr, &value, dict);
}

std::vector<std::uint8_t> readStorageBytes(const ttstr &placed) {
    std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(placed, TJS_BS_READ));
    if(!stream)
        TVPThrowExceptionMessage(
            (ttstr(TJS_N("cannot open : ")) + placed).c_str());

    const auto size64 = stream->GetSize();
    if(size64 > static_cast<tjs_uint64>(static_cast<tjs_uint>(-1)))
        TVPThrowExceptionMessage(TJS_N("storage too large"));

    const auto size = static_cast<tjs_uint>(size64);
    std::vector<std::uint8_t> bytes(size);
    if(size > 0)
        stream->ReadBuffer(bytes.data(), size);
    return bytes;
}

// 原版 TVPDecodeKbadDataPack 的等价实现：识别 "KBAD100\0" 头并解析为
// Array/Dictionary.loadStruct 同格式的二进制序列化数据（本项目无
// kbadDataPack.h，采用 scriptsEx.cpp loadDataPack 的原生解析路径）
bool decodeKbadDataPack(const std::vector<std::uint8_t> &bytes,
                        tTJSVariant *result) {
    if(bytes.size() < 8 || !TJS::tTJSBinarySerializer::IsBinary(bytes.data()))
        return false;
    tTVPMemoryStream ms(bytes.data(), static_cast<tjs_uint>(bytes.size()));
    ms.Seek(TJS::tTJSBinarySerializer::HEADER_LENGTH, TJS_BS_SEEK_SET);
    TJS::tTJSBinarySerializer loader;
    tTJSVariant *var = loader.Read(&ms);
    if(!var)
        return false;
    *result = *var;
    delete var;
    return true;
}

struct LoadedTomlText {
    TomlString text;
    ttstr placed;
    bool kbad = false;
    tTJSVariant kbadValue;
};

LoadedTomlText loadTomlText(const ttstr &filename) {
    LoadedTomlText loaded;
    loaded.placed = TVPGetPlacedPath(filename);
    std::vector<std::uint8_t> bytes = readStorageBytes(loaded.placed);
    if(decodeKbadDataPack(bytes, &loaded.kbadValue)) {
        loaded.kbad = true;
        return loaded;
    }

    std::unique_ptr<iTJSTextReadStream> stream(TVPCreateTextStreamForRead(
        loaded.placed, TJS_N("")));
    ttstr text;
    stream->Read(text, 0);
    loaded.text = TomlString(text.c_str(), text.GetLen());
    return loaded;
}

bool tomlTraceEnabled() {
    const char *value = std::getenv("AETHERKIRI_TOML_TRACE");
    return value && *value && *value != '0';
}

size_t objectKeyCount(iTJSDispatch2 *object) {
    if(!object)
        return 0;
    struct Counter : public tTJSDispatch {
        tjs_uint RefCount = 1;
        size_t Count = 0;

        tjs_uint AddRef() override { return ++RefCount; }
        tjs_uint Release() override {
            if(--RefCount == 0) {
                delete this;
                return 0;
            }
            return RefCount;
        }
        tjs_error FuncCall(tjs_uint32, const tjs_char *, tjs_uint32 *,
                           tTJSVariant *result, tjs_int numparams,
                           tTJSVariant **, iTJSDispatch2 *) override {
            if(numparams > 0)
                ++Count;
            if(result)
                *result = static_cast<tjs_int>(1);
            return TJS_S_OK;
        }
    };

    Counter *counter = new Counter();
    tTJSVariantClosure closure(counter);
    object->EnumMembers(TJS_IGNOREPROP, &closure, object);
    const size_t result = counter->Count;
    closure.Release();
    return result;
}

std::string variantPreview(const tTJSVariant &value) {
    if(value.Type() == tvtVoid)
        return "<void>";
    if(value.Type() == tvtObject)
        return "<object>";
    return ttstr(value.AsStringNoAddRef()).AsStdString();
}

void traceTomlResult(const ttstr &filename, const ttstr &placed,
                     const TomlString &text, const tTJSVariant &parsed) {
    if(!tomlTraceEnabled())
        return;

    iTJSDispatch2 *root = parsed.AsObjectNoAddRef();
    tTJSVariant textsValue;
    tTJSVariant commonBackValue;
    iTJSDispatch2 *texts = nullptr;
    if(root &&
       TJS_SUCCEEDED(root->PropGet(TJS_IGNOREPROP, TJS_N("texts"), nullptr,
                                   &textsValue, root)) &&
       textsValue.Type() == tvtObject) {
        texts = textsValue.AsObjectNoAddRef();
        texts->PropGet(TJS_IGNOREPROP, TJS_N("common_back_title"), nullptr,
                       &commonBackValue, texts);
    }

    // 原版使用 spdlog::info 输出，本项目无 spdlog，改用 TVPAddLog
    TVPAddLog(ttstr(TJS_N("toml decode storage=")) + filename +
              ttstr(TJS_N(" placed=")) + placed +
              ttstr(TJS_N(" chars=")) +
              ttstr(static_cast<tjs_int>(text.size())) +
              ttstr(TJS_N(" root_keys=")) +
              ttstr(static_cast<tjs_int>(objectKeyCount(root))) +
              ttstr(TJS_N(" texts_keys=")) +
              ttstr(static_cast<tjs_int>(objectKeyCount(texts))) +
              ttstr(TJS_N(" common_back_title=")) +
              ttstr(variantPreview(commonBackValue).c_str()));
}

class TomlParser {
public:
    explicit TomlParser(TomlString source) :
        source(std::move(source)), root(makeDictionary()),
        current(root.AsObjectNoAddRef()) {}

    tTJSVariant parse() {
        TomlString statement;
        int depth = 0;
        bool pending = false;

        size_t start = 0;
        while(start <= source.size()) {
            size_t end = source.find(TJS_N('\n'), start);
            if(end == TomlString::npos)
                end = source.size();
            TomlString line = source.substr(start, end - start);
            line = stripComment(line);

            if(!pending) {
                statement = trim(line);
            } else {
                statement += TJS_N('\n');
                statement += line;
            }

            depth = nestingDepth(statement);
            pending = depth > 0;
            if(!pending) {
                parseStatement(trim(statement));
                statement.clear();
            }

            if(end == source.size())
                break;
            start = end + 1;
        }

        if(!trim(statement).empty())
            parseStatement(trim(statement));
        return root;
    }

private:
    TomlString stripComment(const TomlString &line) const {
        bool inBasic = false;
        bool inLiteral = false;
        for(size_t i = 0; i < line.size(); ++i) {
            const tjs_char ch = line[i];
            if(inBasic) {
                if(ch == TJS_N('\\') && i + 1 < line.size()) {
                    ++i;
                } else if(ch == TJS_N('"')) {
                    inBasic = false;
                }
                continue;
            }
            if(inLiteral) {
                if(ch == TJS_N('\''))
                    inLiteral = false;
                continue;
            }
            if(ch == TJS_N('"')) {
                inBasic = true;
            } else if(ch == TJS_N('\'')) {
                inLiteral = true;
            } else if(ch == TJS_N('#')) {
                return line.substr(0, i);
            }
        }
        return line;
    }

    int nestingDepth(const TomlString &text) const {
        bool inBasic = false;
        bool inLiteral = false;
        int depth = 0;
        for(size_t i = 0; i < text.size(); ++i) {
            const tjs_char ch = text[i];
            if(inBasic) {
                if(ch == TJS_N('\\') && i + 1 < text.size()) {
                    ++i;
                } else if(ch == TJS_N('"')) {
                    inBasic = false;
                }
                continue;
            }
            if(inLiteral) {
                if(ch == TJS_N('\''))
                    inLiteral = false;
                continue;
            }
            if(ch == TJS_N('"')) {
                inBasic = true;
            } else if(ch == TJS_N('\'')) {
                inLiteral = true;
            } else if(ch == TJS_N('[') || ch == TJS_N('{')) {
                ++depth;
            } else if((ch == TJS_N(']') || ch == TJS_N('}')) && depth > 0) {
                --depth;
            }
        }
        return depth;
    }

    void parseStatement(const TomlString &statement) {
        if(statement.empty())
            return;

        if(statement.front() == TJS_N('[') && statement.back() == TJS_N(']')) {
            TomlString table = trim(statement.substr(1, statement.size() - 2));
            current = ensureTable(parseKeyPath(table)).AsObjectNoAddRef();
            return;
        }

        const size_t eq = findTopLevelEquals(statement);
        if(eq == TomlString::npos)
            return;

        auto keyPath = parseKeyPath(trim(statement.substr(0, eq)));
        if(keyPath.empty())
            return;

        iTJSDispatch2 *target = current;
        for(size_t i = 0; i + 1 < keyPath.size(); ++i) {
            tTJSVariant child = ensureChildDictionary(target, keyPath[i]);
            target = child.AsObjectNoAddRef();
        }

        TomlString valueText = trim(statement.substr(eq + 1));
        TomlParser valueParser(valueText);
        tTJSVariant value = valueParser.parseValueOnly();
        setDictionaryValue(target, keyPath.back(), value);
    }

    tTJSVariant parseValueOnly() {
        pos = 0;
        return parseValue();
    }

    size_t findTopLevelEquals(const TomlString &text) const {
        bool inBasic = false;
        bool inLiteral = false;
        int depth = 0;
        for(size_t i = 0; i < text.size(); ++i) {
            const tjs_char ch = text[i];
            if(inBasic) {
                if(ch == TJS_N('\\') && i + 1 < text.size()) {
                    ++i;
                } else if(ch == TJS_N('"')) {
                    inBasic = false;
                }
                continue;
            }
            if(inLiteral) {
                if(ch == TJS_N('\''))
                    inLiteral = false;
                continue;
            }
            if(ch == TJS_N('"')) {
                inBasic = true;
            } else if(ch == TJS_N('\'')) {
                inLiteral = true;
            } else if(ch == TJS_N('[') || ch == TJS_N('{')) {
                ++depth;
            } else if((ch == TJS_N(']') || ch == TJS_N('}')) && depth > 0) {
                --depth;
            } else if((ch == TJS_N('=') || ch == TJS_N(':')) && depth == 0) {
                return i;
            }
        }
        return TomlString::npos;
    }

    std::vector<TomlString> parseKeyPath(const TomlString &text) {
        std::vector<TomlString> keys;
        size_t index = 0;
        while(index < text.size()) {
            skipSpaces(text, index);
            if(index >= text.size())
                break;

            TomlString key;
            if(text[index] == TJS_N('"') || text[index] == TJS_N('\'')) {
                key = parseQuotedKey(text, index);
            } else {
                const size_t begin = index;
                while(index < text.size() && text[index] != TJS_N('.'))
                    ++index;
                key = trim(text.substr(begin, index - begin));
            }
            keys.push_back(key);
            skipSpaces(text, index);
            if(index < text.size() && text[index] == TJS_N('.')) {
                ++index;
            } else {
                break;
            }
        }
        return keys;
    }

    TomlString parseQuotedKey(const TomlString &text, size_t &index) {
        const tjs_char quote = text[index++];
        TomlString result;
        while(index < text.size()) {
            tjs_char ch = text[index++];
            if(ch == quote)
                break;
            if(quote == TJS_N('"') && ch == TJS_N('\\') &&
               index < text.size()) {
                result += parseEscape(text, index);
            } else {
                result += ch;
            }
        }
        return result;
    }

    tTJSVariant ensureTable(const std::vector<TomlString> &path) {
        iTJSDispatch2 *dict = root.AsObjectNoAddRef();
        tTJSVariant currentValue = root;
        for(const auto &key : path) {
            currentValue = ensureChildDictionary(dict, key);
            dict = currentValue.AsObjectNoAddRef();
        }
        return currentValue;
    }

    tTJSVariant ensureChildDictionary(iTJSDispatch2 *dict,
                                      const TomlString &key) {
        tTJSVariant child;
        if(dict && TJS_SUCCEEDED(dict->PropGet(TJS_IGNOREPROP, key.c_str(),
                                               nullptr, &child, dict)) &&
           child.Type() == tvtObject && child.AsObjectNoAddRef()) {
            return child;
        }
        child = makeDictionary();
        setDictionaryValue(dict, key, child);
        return child;
    }

    static void skipSpaces(const TomlString &text, size_t &index) {
        while(index < text.size() && isSpace(text[index]))
            ++index;
    }

    void skipSpaces() { skipSpaces(source, pos); }

    bool consume(tjs_char ch) {
        skipSpaces();
        if(pos >= source.size() || source[pos] != ch)
            return false;
        ++pos;
        return true;
    }

    tTJSVariant parseValue() {
        skipSpaces();
        if(pos >= source.size())
            return tTJSVariant();
        const tjs_char ch = source[pos];
        if(ch == TJS_N('"'))
            return tTJSVariant(parseBasicString());
        if(ch == TJS_N('\''))
            return tTJSVariant(parseLiteralString());
        if(ch == TJS_N('['))
            return parseArray();
        if(ch == TJS_N('{'))
            return parseInlineTable();
        if(ch == TJS_N('+') || ch == TJS_N('-') || isDigit(ch))
            return parseNumber();
        if(matchWord(TJS_N("true")))
            return tTJSVariant(true);
        if(matchWord(TJS_N("false")))
            return tTJSVariant(false);
        if(matchWord(TJS_N("void")) || matchWord(TJS_N("null")))
            return tTJSVariant();
        return tTJSVariant(parseBareString());
    }

    bool matchWord(const tjs_char *word) {
        skipSpaces();
        const size_t begin = pos;
        for(size_t i = 0; word[i]; ++i) {
            if(begin + i >= source.size() || source[begin + i] != word[i])
                return false;
        }
        const size_t end = begin + TJS_strlen(word);
        if(end < source.size()) {
            const tjs_char next = source[end];
            if((next >= TJS_N('a') && next <= TJS_N('z')) ||
               (next >= TJS_N('A') && next <= TJS_N('Z')) ||
               (next >= TJS_N('0') && next <= TJS_N('9')) ||
               next == TJS_N('_')) {
                return false;
            }
        }
        pos = end;
        return true;
    }

    // 原版返回单个 tjs_char；本项目窄字符构建下 \u 转义会产出多字节 UTF-8
    // 序列，故返回 TomlString（简单转义仍为单字符）
    TomlString parseEscape(const TomlString &text, size_t &index) {
        const tjs_char esc = text[index++];
        switch(esc) {
        case TJS_N('b'): return TomlString(1, static_cast<tjs_char>(0x08));
        case TJS_N('t'): return TomlString(1, TJS_N('\t'));
        case TJS_N('n'): return TomlString(1, TJS_N('\n'));
        case TJS_N('f'): return TomlString(1, static_cast<tjs_char>(0x0c));
        case TJS_N('r'): return TomlString(1, TJS_N('\r'));
        case TJS_N('"'): return TomlString(1, TJS_N('"'));
        case TJS_N('\\'): return TomlString(1, TJS_N('\\'));
        case TJS_N('u'): {
            tjs_int value = 0;
            for(int i = 0; i < 4 && index < text.size(); ++i) {
                const tjs_int digit = hexValue(text[index++]);
                if(digit < 0)
                    break;
                value = (value << 4) | digit;
            }
            return unicodeToTomlString(static_cast<tjs_uint32>(value));
        }
        default: return TomlString(1, esc);
        }
    }

    ttstr parseBasicString() {
        ++pos;
        TomlString result;
        while(pos < source.size()) {
            tjs_char ch = source[pos++];
            if(ch == TJS_N('"'))
                break;
            if(ch == TJS_N('\\') && pos < source.size()) {
                result += parseEscape(source, pos);
            } else {
                result += ch;
            }
        }
        return ttstr(result.c_str());
    }

    ttstr parseLiteralString() {
        ++pos;
        TomlString result;
        while(pos < source.size()) {
            tjs_char ch = source[pos++];
            if(ch == TJS_N('\''))
                break;
            result += ch;
        }
        return ttstr(result.c_str());
    }

    ttstr parseBareString() {
        const size_t begin = pos;
        while(pos < source.size() && source[pos] != TJS_N(',') &&
              source[pos] != TJS_N(']') && source[pos] != TJS_N('}')) {
            ++pos;
        }
        return ttstr(trim(source.substr(begin, pos - begin)).c_str());
    }

    tTJSVariant parseNumber() {
        const size_t begin = pos;
        if(pos < source.size() &&
           (source[pos] == TJS_N('+') || source[pos] == TJS_N('-'))) {
            ++pos;
        }

        bool negative = false;
        if(source[begin] == TJS_N('-'))
            negative = true;

        if(pos + 1 < source.size() && source[pos] == TJS_N('0') &&
           (source[pos + 1] == TJS_N('x') || source[pos + 1] == TJS_N('X'))) {
            pos += 2;
            tTVInteger value = 0;
            while(pos < source.size() && isHexDigit(source[pos])) {
                value = (value << 4) + hexValue(source[pos++]);
            }
            return tTJSVariant(negative ? -value : value);
        }

        bool real = false;
        while(pos < source.size() && isDigit(source[pos]))
            ++pos;
        if(pos < source.size() && source[pos] == TJS_N('.')) {
            real = true;
            ++pos;
            while(pos < source.size() && isDigit(source[pos]))
                ++pos;
        }
        if(pos < source.size() &&
           (source[pos] == TJS_N('e') || source[pos] == TJS_N('E'))) {
            real = true;
            ++pos;
            if(pos < source.size() &&
               (source[pos] == TJS_N('+') || source[pos] == TJS_N('-'))) {
                ++pos;
            }
            while(pos < source.size() && isDigit(source[pos]))
                ++pos;
        }

        TomlString number = source.substr(begin, pos - begin);
        if(real)
            return tTJSVariant(
                static_cast<tTVReal>(TJSStringToReal(number.c_str())));
        return tTJSVariant(static_cast<tTVInteger>(ttstr(number.c_str()).AsInteger()));
    }

    tTJSVariant parseArray() {
        consume(TJS_N('['));
        tTJSVariant result = makeArray();
        iTJSDispatch2 *array = result.AsObjectNoAddRef();
        tjs_int index = 0;
        while(pos < source.size()) {
            skipSpaces();
            if(consume(TJS_N(']')))
                break;
            tTJSVariant value = parseValue();
            array->PropSetByNum(TJS_MEMBERENSURE, index++, &value, array);
            skipSpaces();
            consume(TJS_N(','));
        }
        return result;
    }

    tTJSVariant parseInlineTable() {
        consume(TJS_N('{'));
        tTJSVariant result = makeDictionary();
        iTJSDispatch2 *dict = result.AsObjectNoAddRef();
        while(pos < source.size()) {
            skipSpaces();
            if(consume(TJS_N('}')))
                break;
            TomlString key = parseInlineKey();
            skipSpaces();
            if(pos < source.size() &&
               (source[pos] == TJS_N('=') || source[pos] == TJS_N(':'))) {
                ++pos;
            }
            tTJSVariant value = parseValue();
            setDictionaryValue(dict, key, value);
            skipSpaces();
            consume(TJS_N(','));
        }
        return result;
    }

    TomlString parseInlineKey() {
        skipSpaces();
        if(pos < source.size() &&
           (source[pos] == TJS_N('"') || source[pos] == TJS_N('\''))) {
            return parseQuotedKey(source, pos);
        }
        const size_t begin = pos;
        while(pos < source.size() && source[pos] != TJS_N('=') &&
              source[pos] != TJS_N(':') && source[pos] != TJS_N(',') &&
              source[pos] != TJS_N('}')) {
            ++pos;
        }
        return trim(source.substr(begin, pos - begin));
    }

    TomlString source;
    size_t pos = 0;
    tTJSVariant root;
    iTJSDispatch2 *current = nullptr;
};

class ScriptsToml {
public:
    static tjs_error tomlDecode(tTJSVariant *result, tjs_int numparams,
                                tTJSVariant **param, iTJSDispatch2 *) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        TomlString text(param[0]->GetString(),
                        TJS_strlen(param[0]->GetString()));
        TomlParser parser(std::move(text));
        tTJSVariant parsed = parser.parse();
        traceTomlResult(ttstr(TJS_N("<inline>")), ttstr(TJS_N("<inline>")),
                        TomlString(param[0]->GetString(),
                                   TJS_strlen(param[0]->GetString())),
                        parsed);
        if(result)
            *result = parsed;
        return TJS_S_OK;
    }

    static tjs_error tomlDecodeFromStorage(tTJSVariant *result,
                                           tjs_int numparams,
                                           tTJSVariant **param,
                                           iTJSDispatch2 *) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        ttstr filename(param[0]->GetString());
        LoadedTomlText loaded = loadTomlText(filename);
        if(loaded.kbad) {
            if(result)
                *result = loaded.kbadValue;
            if(result)
                traceTomlResult(filename, loaded.placed,
                                TomlString(TJS_N("<KBAD>")), *result);
            return TJS_S_OK;
        }
        TomlParser parser(loaded.text);
        if(result)
            *result = parser.parse();
        if(result)
            traceTomlResult(filename, loaded.placed, loaded.text, *result);
        return TJS_S_OK;
    }
    static bool isBareTomlKey(const TomlString &key) {
        if(key.empty())
            return false;
        for(tjs_char ch : key) {
            const bool ok = (ch >= TJS_N('A') && ch <= TJS_N('Z')) ||
                            (ch >= TJS_N('a') && ch <= TJS_N('z')) ||
                            (ch >= TJS_N('0') && ch <= TJS_N('9')) ||
                            ch == TJS_N('_') || ch == TJS_N('-');
            if(!ok)
                return false;
        }
        return true;
    }

    static TomlString escapeTomlString(const TomlString &s) {
        TomlString out;
        out.reserve(s.size() + 2);
        out.push_back(TJS_N('"'));
        for(unsigned char ch : s) {
            switch(ch) {
                case '\\':
                    out += TJS_N("\\\\");
                    break;
                case '"':
                    out += TJS_N("\\\"");
                    break;
                case '\b':
                    out += TJS_N("\\b");
                    break;
                case '\t':
                    out += TJS_N("\\t");
                    break;
                case '\n':
                    out += TJS_N("\\n");
                    break;
                case '\f':
                    out += TJS_N("\\f");
                    break;
                case '\r':
                    out += TJS_N("\\r");
                    break;
                default:
                    if(ch < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x",
                                      static_cast<unsigned int>(ch));
                        out += buf;
                    } else {
                        out.push_back(static_cast<tjs_char>(ch));
                    }
                    break;
            }
        }
        out.push_back(TJS_N('"'));
        return out;
    }

    static TomlString formatTomlKey(const TomlString &key) {
        return isBareTomlKey(key) ? key : escapeTomlString(key);
    }

    static bool isArrayObject(iTJSDispatch2 *obj) {
        return obj &&
               obj->IsInstanceOf(0, nullptr, nullptr, TJS_N("Array"), obj) ==
                   TJS_S_TRUE;
    }

    static bool isDictionaryObject(iTJSDispatch2 *obj) {
        return obj &&
               obj->IsInstanceOf(0, nullptr, nullptr, TJS_N("Dictionary"),
                                 obj) == TJS_S_TRUE;
    }

    struct DictEntry {
        TomlString key;
        tTJSVariant value;
    };

    class DictCollector : public tTJSDispatch {
    public:
        std::vector<DictEntry> entries;

        tjs_error FuncCall(tjs_uint32, const tjs_char *,
                           tjs_uint32 *, tTJSVariant *result,
                           tjs_int numparams,
                           tTJSVariant **param,
                           iTJSDispatch2 *) override {
            if(numparams >= 3 && param[0] && param[1] && param[2]) {
                const tjs_uint32 flags =
                    static_cast<tjs_uint32>(param[1]->AsInteger());
                if(!(flags & TJS_HIDDENMEMBER)) {
                    entries.push_back({ttstr(*param[0]).AsStdString(), *param[2]});
                }
            }
            if(result)
                *result = static_cast<tjs_int>(1);
            return TJS_S_OK;
        }
    };

    static std::vector<DictEntry> collectDictEntries(iTJSDispatch2 *dict) {
        std::vector<DictEntry> result;
        if(!dict)
            return result;
        auto *collector = new DictCollector();
        tTJSVariantClosure closure(collector, collector);
        dict->EnumMembers(TJS_IGNOREPROP, &closure, dict);
        result = std::move(collector->entries);
        collector->Release();
        return result;
    }

    static TomlString encodeInlineValue(const tTJSVariant &v, int depth) {
        if(depth > 32)
            return TJS_N("\"\"");
        switch(v.Type()) {
            case tvtVoid:
                return TJS_N("\"\"");
            case tvtInteger:
                return std::to_string(v.AsInteger());
            case tvtReal: {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.17g", v.AsReal());
                TomlString s(buf);
                if(s.find(TJS_N('.')) == TomlString::npos &&
                   s.find(TJS_N('e')) == TomlString::npos &&
                   s.find(TJS_N('E')) == TomlString::npos) {
                    s += TJS_N(".0");
                }
                return s;
            }
            case tvtString:
                return escapeTomlString(ttstr(v).AsStdString());
            case tvtObject: {
                iTJSDispatch2 *obj = v.AsObjectNoAddRef();
                if(!obj)
                    return TJS_N("{}");
                if(isArrayObject(obj)) {
                    tTJSVariant countVar;
                    obj->PropGet(0, TJS_N("count"), nullptr, &countVar, obj);
                    const tjs_int count =
                        countVar.Type() == tvtVoid ? 0
                                                   : static_cast<tjs_int>(
                                                         countVar.AsInteger());
                    TomlString out = TJS_N("[");
                    for(tjs_int i = 0; i < count; ++i) {
                        if(i > 0)
                            out += TJS_N(", ");
                        tTJSVariant elem;
                        obj->PropGetByNum(TJS_IGNOREPROP, i, &elem, obj);
                        out += encodeInlineValue(elem, depth + 1);
                    }
                    out += TJS_N("]");
                    return out;
                }
                if(isDictionaryObject(obj)) {
                    auto entries = collectDictEntries(obj);
                    TomlString out = TJS_N("{");
                    bool first = true;
                    for(const auto &e : entries) {
                        if(e.value.Type() == tvtVoid)
                            continue;
                        if(!first)
                            out += TJS_N(", ");
                        first = false;
                        out += formatTomlKey(e.key);
                        out += TJS_N(" = ");
                        out += encodeInlineValue(e.value, depth + 1);
                    }
                    out += TJS_N("}");
                    return out;
                }
                return TJS_N("{}");
            }
            default:
                return TJS_N("\"\"");
        }
    }

    static void encodeTableBody(iTJSDispatch2 *dict, const TomlString &prefix,
                                TomlString &out, int depth) {
        if(!dict || depth > 32)
            return;
        auto entries = collectDictEntries(dict);
        std::vector<DictEntry> subTables;
        for(const auto &e : entries) {
            if(e.value.Type() == tvtVoid)
                continue;
            if(e.value.Type() == tvtObject &&
               isDictionaryObject(e.value.AsObjectNoAddRef())) {
                subTables.push_back(e);
                continue;
            }
            out += formatTomlKey(e.key);
            out += TJS_N(" = ");
            out += encodeInlineValue(e.value, depth + 1);
            out += TJS_N("\n");
        }
        for(const auto &sub : subTables) {
            const TomlString seg = formatTomlKey(sub.key);
            const TomlString full =
                prefix.empty() ? seg : (prefix + TJS_N(".") + seg);
            if(!out.empty() && out.back() != TJS_N('\n'))
                out += TJS_N("\n");
            out += TJS_N("[") + full + TJS_N("]\n");
            encodeTableBody(sub.value.AsObjectNoAddRef(), full, out, depth + 1);
        }
    }

    static tjs_error tomlEncode(tTJSVariant *result, tjs_int numparams,
                                tTJSVariant **param, iTJSDispatch2 *) {
        if(numparams < 1 || !param[0])
            return TJS_E_BADPARAMCOUNT;
        TomlString out;
        if(param[0]->Type() == tvtObject &&
           isDictionaryObject(param[0]->AsObjectNoAddRef())) {
            encodeTableBody(param[0]->AsObjectNoAddRef(), TomlString(), out, 0);
        } else {
            out = encodeInlineValue(*param[0], 0);
        }
        if(result)
            *result = ttstr(out.c_str());
        return TJS_S_OK;
    }
};

} // namespace

NCB_ATTACH_CLASS(ScriptsToml, Scripts) {
    RawCallback(TJS_N("tomlDecode"), &ScriptsToml::tomlDecode,
                TJS_STATICMEMBER);
    RawCallback(TJS_N("tomlDecodeFromString"), &ScriptsToml::tomlDecode,
                TJS_STATICMEMBER);
    RawCallback(TJS_N("tomlDecodeFromStorage"),
                &ScriptsToml::tomlDecodeFromStorage, TJS_STATICMEMBER);
    RawCallback(TJS_N("tomlEncode"), &ScriptsToml::tomlEncode,
                TJS_STATICMEMBER);
    RawCallback(TJS_N("evalTOML"), &ScriptsToml::tomlDecode,
                TJS_STATICMEMBER);
    RawCallback(TJS_N("evalTOMLStorage"),
                &ScriptsToml::tomlDecodeFromStorage, TJS_STATICMEMBER);
}

// 保留原版的链接锚点符号（AetherKiri 用于防止静态库链接器丢弃本翻译单元；
// 本项目插件直接编入主程序，该符号仅保持源文件结构一致，无实际作用）
extern "C" void TVPRegisterTomlPluginAnchor() {}
