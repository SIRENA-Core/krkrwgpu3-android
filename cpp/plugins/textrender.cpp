#include "ncbind/ncbind.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

#include "FreeTypeFontRasterizer.h"
#include "Platform.h"
#include "TVPScript.h"
#include "tjsNativeLayer.h"
#include "tjsNativeRect.h"

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("textrender.dll")

// use Kirikiri-Z rasterizer for layouting

using RgbColor = uint32_t;

#define setprop_t(d, p, ty) \
    { \
        tTJSVariant v(ty(p)); \
        d->PropSet(TJS_MEMBERENSURE, TJS_N(#p), nullptr, &v, d); \
    }

#define setprop_opt_t(d, p, ty) \
    if (0 != p) \
    { \
        tTJSVariant v(ty(p)); \
        d->PropSet(TJS_MEMBERENSURE, TJS_N(#p), nullptr, &v, d); \
    } \
    else \
    { \
        tTJSVariant v; \
        d->PropSet(TJS_MEMBERENSURE, TJS_N(#p), nullptr, &v, d); \
    }

#define setprop(d, p) setprop_t(d, p, )

#define setprop_opt(d, p) setprop_opt_t(d, p, )

#define getprop_opt(d, p) getprop_opt_t(d, p, )

#define getprop_t(d, p, ty) \
    { \
        tTJSVariant v; \
        if (TJS_SUCCEEDED(d->PropGet(0, TJS_N(#p), nullptr, &v, d)) && v.Type() != tvtVoid) \
        { \
            p = ty(v); \
        } \
    }

#define getprop_opt_t(d, p, ty) \
    { \
        tTJSVariant v; \
        if (TJS_SUCCEEDED(d->PropGet(0, TJS_N(#p), nullptr, &v, d)) && v.Type() != tvtVoid) \
        { \
            p = ty(v); \
        } \
        else \
        { \
            p = 0; \
        } \
    }

#define getprop_ensure_opt_deref(d, p, e) \
    { \
        tTJSVariant v; \
        if (TJS_SUCCEEDED(d->PropGet(0, TJS_N(#p), nullptr, &v, d)) && v.Type() != tvtVoid) \
        { \
            auto ens = v.e; \
            if (ens) \
                p = *ens; \
            else \
                p = std::nullopt; \
        } \
        else \
        { \
            p = std::nullopt; \
        } \
    }

#define getprop(d, p) getprop_t(d, p, )

#define getprop_ensure_deref(d, p, e) \
    { \
        tTJSVariant v; \
        if (TJS_SUCCEEDED(d->PropGet(0, TJS_N(#p), nullptr, &v, d)) && v.Type() != tvtVoid) \
        { \
            auto ens = v.e; \
            if (ens) \
                p = *ens; \
        } \
    }

static bool textRenderGetProp(iTJSDispatch2* dict, const tjs_char* name, tTJSVariant& value)
{
    if (!dict)
        return false;
    return TJS_SUCCEEDED(dict->PropGet(0, name, nullptr, &value, dict)) &&
           value.Type() != tvtVoid;
}

static bool textRenderGetProp2(iTJSDispatch2* dict, const tjs_char* name, const tjs_char* alias,
                               tTJSVariant& value)
{
    if (textRenderGetProp(dict, name, value))
        return true;
    return alias && textRenderGetProp(dict, alias, value);
}

struct TextRenderState
{
    bool bold = false;
    bool italic = false;
    ttstr face = TJS_N("user");
    int fontsize = 24;
    int bigFontSize = 48;
    int smallFontSize = 12;
    double fontscale = 1.0;
    RgbColor chColor = 0xffffff;
    int rubySize = 10;
    int rubyOffset = -2;
    bool shadow = true;
    RgbColor shadowColor = 0x000000;
    RgbColor shadowDiff = 1;
    bool edge = false;
    RgbColor edgeColor = 0x0080ff;
    int lineSpacing = 6;
    int pitch = 0;
    int lineSize = 0;
    int align = -1;
    int valign = -1;
    int edgeExtent = 0;
    int edgeEmphasis = 0;

    bool renderOver = false;
    int renderDelay = 1000;
    ttstr renderText = TJS_N("");

    // -------------------------------------------------------------- //

    tTJSVariant serialize() const
    {
        auto dict = TJSCreateDictionaryObject();

        setprop(dict, bold);
        setprop(dict, italic);
        setprop(dict, fontsize);
        setprop(dict, bigFontSize);
        setprop(dict, smallFontSize);
        setprop(dict, fontscale);
        setprop(dict, face);
        setprop_t(dict, chColor, static_cast<tjs_int>);
        setprop(dict, rubySize);
        setprop(dict, rubyOffset);
        setprop(dict, shadow);
        setprop_t(dict, shadowColor, static_cast<tjs_int>);
        setprop_t(dict, shadowDiff, static_cast<tjs_int>);
        setprop(dict, edge);
        setprop_t(dict, edgeColor, static_cast<tjs_int>);
        setprop(dict, lineSpacing);
        setprop(dict, pitch);
        setprop(dict, lineSize);
        setprop(dict, align);
        setprop(dict, valign);
        setprop(dict, edgeExtent);
        setprop(dict, edgeEmphasis);

        auto res = tTJSVariant(dict, dict);
        dict->Release();

        return res;
    }

    void deserialize(tTJSVariant t)
    {
        auto dict = t.AsObjectNoAddRef();
        if (!dict)
        {
            return;
        }

        getprop_t(dict, bold, static_cast<tjs_int>);
        getprop_t(dict, italic, static_cast<tjs_int>);
        bool hasFontSize = false;
        {
            tTJSVariant v;
            if (textRenderGetProp(dict, TJS_N("fontsize"), v))
            {
                fontsize = static_cast<int>(static_cast<tjs_int>(v));
                hasFontSize = true;
            }
        }
        getprop(dict, fontscale);
        getprop_ensure_deref(dict, face, AsStringNoAddRef());
        getprop_t(dict, chColor, static_cast<tjs_int>);
        getprop(dict, rubySize);
        getprop(dict, rubyOffset);
        getprop_t(dict, shadow, static_cast<tjs_int>);
        getprop_t(dict, shadowColor, static_cast<tjs_int>);
        bool hasBigFontSize = false;
        bool hasSmallFontSize = false;
        {
            tTJSVariant v;
            if (textRenderGetProp2(dict, TJS_N("bigFontSize"), TJS_N("bigfontsize"), v))
            {
                bigFontSize = static_cast<int>(static_cast<tjs_int>(v));
                hasBigFontSize = true;
            }
            if (textRenderGetProp2(dict, TJS_N("smallFontSize"), TJS_N("smallfontsize"), v))
            {
                smallFontSize = static_cast<int>(static_cast<tjs_int>(v));
                hasSmallFontSize = true;
            }
            if (textRenderGetProp2(dict, TJS_N("shadowDiff"), TJS_N("shadowdiff"), v))
            {
                shadowDiff = static_cast<RgbColor>(static_cast<tjs_int>(v));
            }
        }
        if (hasFontSize)
        {
            if (!hasBigFontSize)
                bigFontSize = fontsize;
            if (!hasSmallFontSize)
                smallFontSize = fontsize;
        }
        getprop_t(dict, edge, static_cast<tjs_int>);
        getprop_t(dict, edgeColor, static_cast<tjs_int>);
        getprop(dict, lineSpacing);
        getprop(dict, pitch);
        getprop(dict, lineSize);
        getprop(dict, align);
        getprop(dict, valign);
        getprop(dict, edgeExtent);
        getprop(dict, edgeEmphasis);
    }

    static TextRenderState from(tTJSVariant t)
    {
        TextRenderState state{};
        state.deserialize(t);
        return state;
    }
};

struct TextRenderOptions
{
    const tjs_wchar* following =
        TJS_W("%),:;]}????。，、．：；゛゜ヽヾゝゞ々’”）〕］｝〉》」』】°′″℃￠％‰　!.?=????????????"
              "?？！ーぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ");
    const tjs_wchar* leading = TJS_W("\\$([{?‘“（〔［｛〈《「『【￥＄￡");
    const tjs_wchar* begin = TJS_W("「『（‘“〔［｛〈《");
    const tjs_wchar* end = TJS_W("」』）’”〕］｝〉》");
    bool ignoreDelay = false;
    bool ignoreRuby = false;

    // -------------------------------------------------------------- //

    tTJSVariant serialize() const
    {
        auto dict = TJSCreateDictionaryObject();

        setprop(dict, following);
        setprop(dict, leading);
        setprop(dict, begin);
        setprop(dict, end);
        setprop(dict, ignoreDelay);
        setprop(dict, ignoreRuby);

        auto res = tTJSVariant(dict, dict);
        dict->Release();

        return res;
    }

    void deserialize(tTJSVariant t)
    {
        auto dict = t.AsObjectNoAddRef();
        if (!dict)
        {
            return;
        }
        tTJSVariant v;
        if (textRenderGetProp(dict, TJS_N("ignore_delay"), v) ||
            textRenderGetProp(dict, TJS_N("ignoreDelay"), v))
            ignoreDelay = v.operator bool();
        if (textRenderGetProp(dict, TJS_N("ignore_ruby"), v) ||
            textRenderGetProp(dict, TJS_N("ignoreRuby"), v))
            ignoreRuby = v.operator bool();
    }

    static TextRenderState from(tTJSVariant t)
    {
        TextRenderState state{};
        state.deserialize(t);
        return state;
    }
};

struct CharacterInfo
{
    bool bold = false;
    bool italic = false;
    bool graph = false;
    bool vertical = false;
    ttstr face = TJS_N("user");

    int x = 0;
    int y = 0;
    int cw = 0;
    int size = 0;

    RgbColor color = 0xffffff;
    RgbColor edge = 0x00;   //
    RgbColor shadow = 0x00; //
    int shadowDiff = 1;

    ttstr text = TJS_N("");
    // Time (in base delay units) at which this character becomes visible.
    double renderPos = 0;
    ttstr ruby = TJS_N("");
    int link = -1;
    ttstr linkName = TJS_N("");

    // -------------------------------------------------------------- //

    tTJSVariant serialize() const
    {
        auto dict = TJSCreateDictionaryObject();

        setprop(dict, bold);
        setprop(dict, italic);
        setprop(dict, graph);
        setprop(dict, vertical);
        setprop(dict, x);
        setprop(dict, y);
        setprop(dict, cw);
        setprop(dict, size);
        setprop(dict, face);

        setprop_t(dict, color, static_cast<tjs_int>);
        setprop_opt_t(dict, edge, static_cast<tjs_int>);
        setprop_opt_t(dict, shadow, static_cast<tjs_int>);
        setprop(dict, shadowDiff);

        setprop(dict, text);
        {
            tTJSVariant v(renderPos);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("delay"), nullptr, &v, dict);
        }
        if (!ruby.IsEmpty())
        {
            tTJSVariant v(ruby);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("ruby"), nullptr, &v, dict);
        }
        if (link >= 0)
        {
            tTJSVariant vLink(link);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("link"), nullptr, &vLink, dict);
            tTJSVariant vName(linkName);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("linkName"), nullptr, &vName, dict);
        }

        auto res = tTJSVariant(dict, dict);
        dict->Release();

        return res;
    }

    void deserialize(tTJSVariant t)
    {
        auto dict = t.AsObjectNoAddRef();
        if (!dict)
        {
            return;
        }

        getprop(dict, bold);
        getprop(dict, italic);
        getprop(dict, graph);
        getprop(dict, vertical);
        getprop(dict, x);
        getprop(dict, y);
        getprop(dict, cw);
        getprop(dict, size);
        getprop_ensure_deref(dict, face, AsStringNoAddRef());

        getprop_t(dict, color, static_cast<tjs_int>);
        getprop_opt_t(dict, edge, static_cast<tjs_int>);
        getprop_opt_t(dict, shadow, static_cast<tjs_int>);
        getprop(dict, shadowDiff);

        getprop_ensure_deref(dict, text, AsStringNoAddRef());
    }

    static TextRenderState from(tTJSVariant t)
    {
        TextRenderState state{};
        state.deserialize(t);
        return state;
    }
};

#define property_accessor(name, type, storage) \
    type get_##name() const \
    { \
        return storage; \
    } \
    void set_##name(type v) \
    { \
        storage = v; \
    }

#define property_accessor_cast(name, type, cast, storage) \
    cast get_##name() const \
    { \
        return cast(storage); \
    } \
    void set_##name(cast v) \
    { \
        storage = type(v); \
    }

#define property_accessor_string(name, storage) \
    tTJSVariant get_##name() const \
    { \
        return tTJSVariant(storage); \
    } \
    void set_##name(tTJSVariant v) \
    { \
        auto s = v.AsStringNoAddRef(); \
        storage = s->LongString ? s->LongString : s->ShortString; \
    }

#define property_delegate(name) NCB_PROPERTY(name, get_##name, set_##name);

class TextRenderBase
{
public:
    TextRenderBase();
    virtual ~TextRenderBase();
    bool render(tTJSString text, int autoIndent, int diff, int all, bool _reserved);
    static tjs_error TJS_INTF_METHOD renderCallback(
        tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis);
    static tjs_error TJS_INTF_METHOD onEvalCallback(
        tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis);
    void setRenderSize(int width, int height);
    void setDefault(tTJSVariant defaultSettings);
    void setOption(tTJSVariant options);
    tTJSVariant getCharacters(int start, int end);
    void clear();
    void done();

    void resetFont();
    void resetStyle();
    void setFont(tTJSVariant fontSettings);
    void setStyle(tTJSVariant styleSettings);
    tTJSVariant getKeyWait();
    void setKeyWait(tTJSVariant) { throw "no support setKeyWait"; };
    int calcShowCount(double width);
    static tjs_error TJS_INTF_METHOD calcShowCountCallback(
        tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis);
    double calcLineOffset(tjs_int lineIdx);

    // 与 AetherKiri 新版对齐的兼容接口
    void redraw();
    tTJSVariant renderTextImpl(tTJSString text);
    void setFontScale(double v) { m_state.fontscale = v; }
    tTJSVariant getRect();

    // textrender.dll 链接/命中查询接口
    bool contains(double x, double y) const;
    tTJSVariant getLinkNames() const;
    tTJSVariant getLinkRects(int linkId) const;
    tTJSVariant getLinkCharacters(int linkId) const;
    bool isLinkContains(int linkId, double x, double y) const;
    int getLinkOfPosition(double x, double y) const;

    // property accessor
    property_accessor(vertical, bool, m_vertical);

    property_accessor(bold, bool, m_state.bold);
    property_accessor(italic, bool, m_state.italic);
    property_accessor_string(face, m_state.face);
    property_accessor(fontSize, int, m_state.fontsize);
    property_accessor(fontScale, double, m_state.fontscale);
    property_accessor_cast(chColor, RgbColor, tjs_int, m_state.chColor);
    property_accessor(rubySize, int, m_state.rubySize);
    property_accessor(rubyOffset, int, m_state.rubyOffset);
    property_accessor(shadow, bool, m_state.shadow);
    property_accessor_cast(shadowColor, RgbColor, tjs_int, m_state.shadowColor);
    property_accessor(edge, bool, m_state.edge);
    property_accessor_cast(edgeColor, RgbColor, tjs_int, m_state.edgeColor);
    property_accessor(edgeExtent, int, m_state.edgeExtent);
    property_accessor(edgeEmphasis, int, m_state.edgeEmphasis);
    property_accessor(lineSpacing, int, m_state.lineSpacing);
    property_accessor(pitch, int, m_state.pitch);
    property_accessor(lineSize, int, m_state.lineSize);
    property_accessor(align, int, m_state.align);
    property_accessor(valign, int, m_state.valign);
    property_accessor(timeScale, double, m_timeScale);

    property_accessor(renderOver, bool, m_state.renderOver);
    double get_renderDelay() const { return m_renderDelayAccum * m_timeScale; }
    void set_renderDelay(double v)
    {
        m_renderDelayAccum = m_timeScale != 0.0 ? v / m_timeScale : v;
    }
    int get_renderLeft() const { return m_renderLeft; }
    void set_renderLeft(int v) { throw "avoid to set set_renderLeft"; };
    int get_renderRight() const { return m_renderRight; }
    void set_renderRight(int v) { throw "avoid to set set_renderRight"; };
    int get_renderTop() const { return m_renderTop; }
    void set_renderTop(int v) { throw "avoid to set set_renderTop"; };
    int get_renderBottom() const { return m_renderBottom; }
    void set_renderBottom(int v) { throw "avoid to set renderBottom"; };
    int get_renderWidth() const { return m_renderRight - m_renderLeft; }
    int get_renderHeight() const { return m_renderBottom - m_renderTop; }
    property_accessor(renderText, ttstr, m_state.renderText);
    int get_renderCount() const { return m_renderCount; }
    void set_renderCount(int v) { throw "avoid to set renderCount"; };
    int get_renderLines() const;
    float get_maxScrollOffset() const;
    float get_maxScrollLine() const;

    property_accessor(defaultBold, bool, m_default.bold);
    property_accessor(defaultItalic, bool, m_default.italic);
    property_accessor_string(defaultFace, m_default.face);
    property_accessor(defaultFontSize, int, m_default.fontsize);
    property_accessor(defaultBigFontSize, int, m_default.bigFontSize);
    property_accessor(defaultSmallFontSize, int, m_default.smallFontSize);
    property_accessor(defaultFontScale, float, m_default.fontscale);
    property_accessor_cast(defaultChColor, RgbColor, tjs_int, m_default.chColor);
    property_accessor(defaultRubySize, int, m_default.rubySize);
    property_accessor(defaultRubyOffset, int, m_default.rubyOffset);
    property_accessor(defaultShadow, bool, m_default.shadow);
    property_accessor_cast(defaultShadowColor, RgbColor, tjs_int, m_default.shadowColor);
    property_accessor_cast(defaultShadowDiff, RgbColor, tjs_int, m_default.shadowDiff);
    property_accessor(defaultEdge, bool, m_default.edge);
    property_accessor_cast(defaultEdgeColor, RgbColor, tjs_int, m_default.edgeColor);
    property_accessor(defaultEdgeExtent, int, m_default.edgeExtent);
    property_accessor(defaultEdgeEmphasis, int, m_default.edgeEmphasis);
    property_accessor(defaultLineSpacing, int, m_default.lineSpacing);
    property_accessor(defaultPitch, int, m_default.pitch);
    property_accessor(defaultLineSize, int, m_default.lineSize);
    property_accessor(defaultAlign, int, m_default.align);
    property_accessor(defaultValign, int, m_default.valign);

private:
    // 可渲染区域
    int m_boxLeft = 0;
    int m_boxTop = 0;
    int m_boxWidth = 0;
    int m_boxHeight = 0;
    // 已渲染区域
    int m_renderLeft = 0;
    int m_renderTop = 0;
    int m_renderRight = 0;
    int m_renderBottom = 0;

    int curr_x = 0;
    int curr_y = 0;

    int m_indent = 0;
    int m_autoIndent = 0;
    bool m_overflow = false;
    bool m_isBeginningOfLine = true;

    bool m_vertical = false;
    double m_timeScale = 1.0;

    // 需要与主渲染隔离
    FontRasterizer* m_rasterizer = NULL;
    FontRasterizer* GetCurrentRasterizer();

    TextRenderOptions m_options{};
    TextRenderState m_default{};
    TextRenderState m_state{};

    iTJSDispatch2* m_objthis = nullptr;
    std::vector<CharacterInfo> m_characters{};
    std::vector<CharacterInfo> m_buffer{};
    std::vector<int> m_keyWaitList{};
    std::vector<ttstr> m_linkNames{};
    int m_currentLinkId = -1;
    ttstr m_currentLinkName{};
    int m_renderCount = 0;
    double m_renderPos = 0;
    double m_renderDelayAccum = 0;
    double m_charDelayStep = 0;
    double m_baseDelay = 0;
    uint32_t m_mode = 0;

    void pushCharacter(const tjs_char* ch);
    void pushGraphicalCharacter(ttstr const& graph);
    void performLinebreak();
    void flush(bool force = false);
    void updateFont();

    struct LineMetric
    {
        int top = 0;
        int height = 0;
        int bottom = 0;
    };
    std::vector<LineMetric> collectLineMetrics() const;

public:
    // 双语（主/副语言）渲染时，游戏脚本（如 rendermsgwin.tjs）在渲染副
    // 语言文本前调用：先把缓冲中的字符落入当前行，再换行
    void newline();
};

enum TextRenderAlignment
{
    kTextRenderAlignmentLeft = -1,
    kTextRenderAlignmentCenter = 0,
    kTextRenderAlignmentRight = 1,
};

// 这个没理解，后续再研究
enum TextRenderMode
{
    kTextRenderModeLeading = 0,
    kTextRenderModeNormal,
    kTextRenderModeFollowing,
};

// -------------------------------------------------------------------

TextRenderBase::TextRenderBase()
{
}

TextRenderBase::~TextRenderBase()
{
    if (m_rasterizer)
        m_rasterizer->Release();
}

static int read_integer(tTJSString const& str, const tjs_char* p, int& value)
{
    bool is_negative = false;
    int retLen = 0;
    while (true)
    {
        int chLen = utf8_char_len(p + retLen);
        if (chLen != 1)
        {
            TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                           "parse: expected either integer or ';', found EOF"));
        }
        tjs_char ch = *(p + retLen);
        retLen++;
        if ('0' <= ch && ch <= '9')
        {
            value = value * 10 + (ch - '0');
            continue;
        }
        else if (ch == '-')
        {
            is_negative = !is_negative;
            continue;
        }
        else if (ch == ';')
        {
            if (is_negative)
            {
                value = -value;
            }
            break;
        }

        TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                       "parse: expected either integer or ';', found '%1'"),
                                 ch);
    }
    return retLen;
}

static const char* constChar = "\t ";
bool TextRenderBase::render(tTJSString text, int pairMode, int baseDelay, int size,
                           bool continueRender)
{
    (void)pairMode;
    (void)size;
    m_baseDelay = baseDelay;
    if (!continueRender)
    {
        m_keyWaitList.clear();
        m_renderDelayAccum = 0;
    }
    m_renderPos = 0;
    m_charDelayStep = m_options.ignoreDelay ? 0 : baseDelay;
    const tjs_char* p = text.c_str();
    for (; *p; p++)
    {
        int chLen = utf8_char_len(p);
        if (chLen <= 0)
            continue;

        if (chLen == 1)
        {
            bool hasget = true;
            switch (*p)
            {
                case '%':
                    p += chLen;
                    chLen = utf8_char_len(p);
                    if (chLen != 1)
                    {
                        TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                       "parse: expected character, found EOF"));
                    }
                    switch (*p)
                    {
                        case 't':
                        case 'f':
                        {
                            ttstr faceName{};
                            while (true)
                            {
                                p += chLen;
                                chLen = utf8_char_len(p);
                                if (chLen == 0)
                                {
                                    TVPThrowExceptionMessage(
                                        TJS_N("TextRenderBase::render() failed to "
                                              "parse: expected character, found EOF"));
                                }

                                if (chLen == 1 && *p == ';')
                                    break;

                                faceName += ttstr(p, chLen);
                            }

                            m_state.face = faceName;

                            break;
                        }
                        case 'b':
                        {
                            p += chLen;
                            chLen = utf8_char_len(p);
                            if (chLen != 1 || (*p != '0' && *p != '1'))
                            {
                                TVPThrowExceptionMessage(
                                    TJS_N("TextRenderBase::render() failed to "
                                          "parse %%b: expected either '0' or '1', found EOF"));
                            }
                            bool flag = *p == '1';
                            m_state.bold = flag;

                            break;
                        }
                        case 'i':
                        {
                            p += chLen;
                            chLen = utf8_char_len(p);
                            if (chLen != 1 || (*p != '0' && *p != '1'))
                            {
                                TVPThrowExceptionMessage(
                                    TJS_N("TextRenderBase::render() failed to "
                                          "parse %%i: expected either '0' or '1', found EOF"));
                            }
                            bool flag = *p == '1';
                            m_state.italic = flag;
                            break;
                        }
                        case 's':
                        {
                            p += chLen;
                            chLen = utf8_char_len(p);
                            if (chLen != 1 || (*p != '0' && *p != '1'))
                            {
                                TVPThrowExceptionMessage(
                                    TJS_N("TextRenderBase::render() failed to "
                                          "parse %%s: expected either '0' or '1', found EOF"));
                            }
                            bool flag = *p == '1';
                            m_state.shadow = flag;
                            break;
                        }
                        case 'e':
                        {
                            p += chLen;
                            chLen = utf8_char_len(p);
                            if (chLen != 1 || (*p != '0' && *p != '1'))
                            {
                                TVPThrowExceptionMessage(
                                    TJS_N("TextRenderBase::render() failed to "
                                          "parse %%e: expected either '0' or '1', found '%1'"),
                                    *p);
                            }
                            bool flag = *p == '1';
                            m_state.edge = flag;
                            break;
                        }
                        case 'B': // Big
                            m_state.fontsize = m_default.bigFontSize;
                            updateFont();
                            break;
                        case 'S': // Small
                            m_state.fontsize = m_default.smallFontSize;
                            updateFont();
                            break;
                        case 'r': // Reset
                            resetFont();
                            break;
                        case 'C': // Centre
                            flush();
                            m_state.align = kTextRenderAlignmentCenter;
                            break;
                        case 'R': // Right
                            flush();
                            m_state.align = kTextRenderAlignmentRight;
                            break;
                        case 'L': // Left
                            flush();
                            m_state.align = kTextRenderAlignmentLeft;
                            break;
                        case 'l':
                        {
                            ttstr linkName{};
                            while (true)
                            {
                                p += chLen;
                                chLen = utf8_char_len(p);
                                if (chLen == 0)
                                {
                                    TVPThrowExceptionMessage(
                                        TJS_N("TextRenderBase::render() failed to "
                                              "parse: expected character, found EOF"));
                                }
                                if (chLen == 1 && *p == ';')
                                    break;
                                linkName += ttstr(p, chLen);
                            }
                            if (linkName.IsEmpty())
                            {
                                m_currentLinkId = -1;
                                m_currentLinkName.Clear();
                            }
                            else
                            {
                                m_currentLinkId = static_cast<int>(m_linkNames.size());
                                m_linkNames.push_back(linkName);
                                m_currentLinkName = linkName;
                            }
                            break;
                        }
                        case 'n':
                        {
                            int n = 0;
                            p++;
                            chLen = read_integer(text, p, n);
                            if (chLen > 0)
                                p += chLen - 1;
                            if (n == 0)
                                n = 1;
                            flush();
                            performLinebreak();
                            for (int i = 0; i < n; i++)
                                performLinebreak();
                            break;
                        }
                        case 'p':
                        {
                            int value = 0;
                            p++;
                            chLen = read_integer(text, p, value);
                            if (chLen > 0)
                                p += chLen - 1;
                            m_state.pitch = value;
                            break;
                        }
                        case 'd':
                        {
                            int value = 0;
                            p++;
                            const bool emptyTag = (*p == ';');
                            chLen = read_integer(text, p, value);
                            if (chLen > 0)
                                p += chLen - 1;
                            if (!m_options.ignoreDelay)
                                m_charDelayStep = emptyTag
                                                      ? m_baseDelay
                                                      : (static_cast<double>(value) / 100.0) * m_baseDelay;
                            break;
                        }
                        case 'a':
                        {
                            int value = 0;
                            p++;
                            const bool emptyTag = (*p == ';');
                            chLen = read_integer(text, p, value);
                            if (chLen > 0)
                                p += chLen - 1;
                            if (!m_options.ignoreDelay)
                                m_charDelayStep = emptyTag ? m_baseDelay : static_cast<double>(value);
                            break;
                        }
                        case 'w':
                        {
                            int value = 0;
                            p++;
                            chLen = read_integer(text, p, value);
                            if (chLen > 0)
                                p += chLen - 1;
                            break;
                        }
                        case 'D': // %D[0-9]+; || %D$.+;
                        {
                            p += chLen;
                            chLen = utf8_char_len(p);
                            if (chLen == 1 && *p == '$')
                            {
                                ttstr labelName{};
                                while (true)
                                {
                                    p += chLen;
                                    chLen = utf8_char_len(p);
                                    if (chLen == 0)
                                    {
                                        TVPThrowExceptionMessage(
                                            TJS_N("TextRenderBase::render() failed to "
                                                  "parse: expected character, found EOF"));
                                    }
                                    if (chLen == 1 && *p == ';')
                                        break;
                                    labelName += ttstr(p, chLen);
                                }
                                // TODO: labelName
                            }
                            else
                            {
                                int value = 0;
                                p += chLen;
                                chLen = read_integer(text, p, value);
                                if (chLen > 0)
                                    p += chLen - 1;
                                // TODO: label?
                            }
                            //
                            break;
                        }
                        case '0':
                        case '1':
                        case '2':
                        case '3':
                        case '4':
                        case '5':
                        case '6':
                        case '7':
                        case '8':
                        case '9':
                        {
                            int value = static_cast<int>(*p - '0');
                            p += chLen;
                            chLen = read_integer(text, p, value);
                            if (chLen > 0)
                                p += chLen - 1;

                            // font size
                            m_state.fontsize = m_default.fontsize * value / 100;

                            updateFont();

                            break;
                        }
                        default:
                            TVPThrowExceptionMessage(
                                TJS_N("TextRenderBase::render() failed to "
                                      "parse: expected any of 'fbiseBSrCRLpdwD0123456789', found "
                                      "'%1'"),
                                *p);
                            break;
                    }
                    break;
                case '\\':
                    p += chLen;
                    chLen = utf8_char_len(p);
                    if (chLen != 1)
                    {
                        TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                       "parse: expected character, found EOF"));
                    }
                    switch (*p)
                    {
                        case 'n':
                            flush();
                            performLinebreak();
                            break;
                        case 't':
                            pushCharacter(constChar);
                            break;
                        case 'i':
                            m_indent = curr_x;
                            break;
                        case 'r':
                            m_indent = 0;
                            break;
                        case 'w':
                            pushCharacter(constChar + 1);
                            break;
                        case 'k':
                            m_keyWaitList.push_back(m_renderCount);
                            break;
                        case 'x':
                            break;
                        default:
                            hasget = false;
                            break;
                    }
                    break;
                case '[':
                {
                    // [ruby] 或 [ruby,count]：为前序汉字附加注音
                    ttstr rubyRaw{};
                    while (true)
                    {
                        p += chLen;
                        chLen = utf8_char_len(p);
                        if (chLen == 0)
                        {
                            TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                           "parse: expected character, found EOF"));
                        }
                        if (chLen == 1 && *p == ']')
                            break;
                        rubyRaw += ttstr(p, chLen);
                    }
                    if (!m_options.ignoreRuby && !rubyRaw.IsEmpty())
                    {
                        std::string s = rubyRaw.AsStdString();
                        ttstr rubyText = rubyRaw;
                        const size_t comma = s.rfind(',');
                        if (comma != std::string::npos)
                        {
                            std::string tail = s.substr(comma + 1);
                            bool allDigits = !tail.empty();
                            for (char c : tail)
                            {
                                if (c < '0' || c > '9')
                                {
                                    allDigits = false;
                                    break;
                                }
                            }
                            if (allDigits)
                                rubyText = ttstr(s.substr(0, comma).c_str());
                        }
                        if (!m_buffer.empty())
                            m_buffer.back().ruby = rubyText;
                        else if (!m_characters.empty())
                            m_characters.back().ruby = rubyText;
                    }
                    break;
                }
                case '#':
                {
                    // [ .* ]
                    // [ .*, [0-9]+ ]
                    RgbColor colour = 0x00000000;
                    bool isNull = true;
                    while (true)
                    {
                        p += chLen;
                        chLen = utf8_char_len(p);
                        if (chLen != 1)
                        {
                            TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                           "parse: expected character, found EOF"));
                        }
                        if (*p == ';')
                            break;
                        isNull = false;
                        RgbColor c = 0;
                        if ('0' <= *p && *p <= '9')
                        {
                            c = static_cast<RgbColor>(*p - '0');
                        }
                        else if ('A' <= *p && *p <= 'F')
                        {
                            c = 0x0a + static_cast<RgbColor>(*p - 'A');
                        }
                        else if ('a' <= *p && *p <= 'f')
                        {
                            c = 0x0a + static_cast<RgbColor>(*p - 'a');
                        }
                        else
                        {
                            TVPThrowExceptionMessage(
                                TJS_N("TextRenderBase::render() failed to "
                                      "parse: expected hexadecimal number, found '%1'"),
                                *p);
                        }

                        colour = (colour << 4) | c;
                    }
                    if (isNull)
                        colour = 0xffffff;
                    m_state.chColor = colour;

                    break;
                }
                case '&':
                {
                    // '&' .+ ';'
                    ttstr graph{};
                    while (true)
                    {
                        p += chLen;
                        chLen = utf8_char_len(p);
                        if (chLen == 0)
                        {
                            TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                           "parse: expected character, found EOF"));
                        }
                        if (chLen == 1 && *p == ';')
                            break;
                        graph += ttstr(p, chLen);
                    }
                    pushGraphicalCharacter(graph);
                    break;
                }
                case '$':
                {
                    // '&' .+ ';'
                    ttstr varName{};
                    while (true)
                    {
                        p += chLen;
                        chLen = utf8_char_len(p);
                        if (chLen == 0)
                        {
                            TVPThrowExceptionMessage(TJS_N("TextRenderBase::render() failed to "
                                                           "parse: expected character, found EOF"));
                        }
                        if (chLen == 1 && *p == ';')
                            break;
                        varName += ttstr(p, chLen);
                    }
                    if (m_objthis)
                    {
                        tTJSVariant result;
                        tTJSVariant arg(varName);
                        tTJSVariant* args[1] = {&arg};
                        m_objthis->FuncCall(0, TJS_N("onEval"), nullptr, &result, 1, args,
                                            m_objthis);
                        if (result.Type() == tvtString)
                        {
                            const ttstr evaluated(result);
                            const tjs_char* q = evaluated.c_str();
                            while (q && *q)
                            {
                                const int qlen = utf8_char_len(q);
                                if (qlen <= 0)
                                    break;
                                pushCharacter(q);
                                q += qlen;
                            }
                        }
                    }
                    break;
                }
                case '\n':
                {
                    flush();
                    performLinebreak();
                    break;
                }
                default:
                    hasget = false;
            }
            if (hasget)
                continue;
        }
        // TODO: character should include format options;
        //       as the font is lazy-evaluated/drawn
        //       (restrictions for line-breaking algorithm)
        pushCharacter(p);
        p += chLen - 1;
    }

    if (curr_y > m_boxHeight)
    {
        m_overflow = true;
        set_renderOver(true);
    }
    else
    {
        m_overflow = false;
        set_renderOver(false);
    }

    return !m_overflow;
}

void TextRenderBase::performLinebreak()
{
    auto rasterizer = GetCurrentRasterizer();
    if (m_state.align == kTextRenderAlignmentLeft)
        curr_x = m_boxLeft + m_indent;
    else if (m_state.align == kTextRenderAlignmentRight)
        curr_x = m_boxWidth - m_indent;
    else
        curr_x = m_boxLeft + m_indent;
    m_isBeginningOfLine = true;
    if (m_state.valign == kTextRenderAlignmentLeft)
    {
        curr_y += rasterizer->GetAscentHeight() + m_state.lineSpacing;
        m_renderBottom += m_state.lineSpacing;
    }
    else if (m_state.valign == kTextRenderAlignmentRight)
    {
        curr_y -= rasterizer->GetAscentHeight() + m_state.lineSpacing;
        m_renderTop -= m_state.lineSpacing;
    }
    else
        curr_y += rasterizer->GetAscentHeight() + m_state.lineSpacing;
}

extern bool Layer_FetchImageSize(ttstr imageName, int& w, int& h);
void TextRenderBase::pushGraphicalCharacter(ttstr const& graph)
{
    // 获取图像信息
    int _w = 0, _h = 0;
    Layer_FetchImageSize(graph, _w, _h);

    // 推入图像数据
    CharacterInfo info{
        m_state.bold,
        m_state.italic,
        true,
        false,
        m_state.face,
        0,
        0,
        _w,
        _h,
        m_state.chColor,
        (m_state.edge ? m_state.edgeColor : 0),
        (m_state.shadow ? m_state.shadowColor : 0),
        static_cast<int>(m_state.shadowDiff),
        (ttstr(graph)),
    };

    info.renderPos = m_renderPos;
    info.link = m_currentLinkId;
    info.linkName = m_currentLinkName;
    if (m_renderDelayAccum <= m_renderPos)
        m_renderDelayAccum = m_renderPos;
    m_renderPos += m_charDelayStep;
    ++m_renderCount;
    m_buffer.push_back(std::move(info));
}

static bool findchInChars(const tjs_wchar* chz, const tjs_wchar ch)
{
    for (int i = 0; chz[i] != '\0'; i++)
    {
        if (chz[i] == ch)
        {
            return true;
        }
    }
    return false;
}

FontRasterizer* TextRenderBase::GetCurrentRasterizer()
{
    if (!m_rasterizer)
        m_rasterizer = new FreeTypeFontRasterizer();
    return m_rasterizer;
}

void TextRenderBase::pushCharacter(const tjs_char* ch)
{
    tjs_wchar chwd = 0;
    if (!TVP_utf8_to_utf16(ch, &chwd))
        return;
    auto isIndent = findchInChars(m_options.begin, chwd);
    auto isIndentDecr = findchInChars(m_options.end, chwd);

    auto rasterizer = GetCurrentRasterizer();
    auto text_height = rasterizer->GetAscentHeight();

    int advance_width = 0, advance_height = 0;

    rasterizer->GetTextExtent(chwd, advance_width, advance_height);

    CharacterInfo info{
        m_state.bold,
        m_state.italic,
        false,
        false,
        m_state.face,
        0,
        0,
        advance_width,
        m_state.fontsize,
        m_state.chColor,
        (m_state.edge ? m_state.edgeColor : 0),
        (m_state.shadow ? m_state.shadowColor : 0),
        static_cast<int>(m_state.shadowDiff),
        (ttstr(ch, utf8_char_len(ch))),
    };

    info.renderPos = m_renderPos;
    info.link = m_currentLinkId;
    info.linkName = m_currentLinkName;
    if (m_renderDelayAccum <= m_renderPos)
        m_renderDelayAccum = m_renderPos;
    m_renderPos += m_charDelayStep;
    ++m_renderCount;
    m_buffer.push_back(std::move(info));

    if (m_autoIndent)
    {
        // pre-indent
        if (m_isBeginningOfLine && m_autoIndent < 0)
        {
            curr_x -= advance_width;
        }

        if (isIndent)
        {
            m_indent = curr_x + advance_width;
            // TODO: register pair
        }

        if (isIndentDecr && m_indent > 0)
        {
            flush(); // FIXME: not safe?
            m_indent = 0;
        }
    }

    m_isBeginningOfLine = false;
}

void TextRenderBase::flush(bool force)
{
    if (m_buffer.empty())
    {
        return;
    }

    // 有数据了，为y增加一行区域
    if (m_state.align == kTextRenderAlignmentLeft)
    {
        m_renderBottom += GetCurrentRasterizer()->GetAscentHeight() + m_state.lineSpacing;
    }
    else if (m_state.align == kTextRenderAlignmentRight)
    {
        m_renderTop -= GetCurrentRasterizer()->GetAscentHeight() + m_state.lineSpacing;
    }
    else
    {
        m_renderTop = m_boxTop;
        m_renderBottom = m_boxTop + m_boxHeight;
    }

    // try place all characters in the same line
    // 左对齐
    if (m_state.align == kTextRenderAlignmentLeft)
    {
        auto x = m_boxLeft;

        for (auto& ch : m_buffer)
        {
            auto advance_width = ch.cw;
            auto new_x = advance_width + x + m_state.pitch;

            if (m_boxWidth < new_x)
            {
                if (force)
                {
                    performLinebreak();
                    x = curr_x;
                    new_x = advance_width + x + m_state.pitch;
                }
                else
                {
                    flush(true);
                    return;
                }
            }

            ch.x = x;
            ch.y = curr_y;

            x = new_x;
            m_renderRight = std::max(m_renderRight, x);
        }

        curr_x = x;
    }
    // 右对齐
    else if (m_state.align == kTextRenderAlignmentRight)
    {
        int totalWidth = 0;
        for (size_t i = 0; i < m_buffer.size(); i++)
        {
            totalWidth += m_buffer[i].cw;
            if (i + 1 < m_buffer.size())
                totalWidth += m_state.pitch;
        }
        int x = m_boxLeft + m_boxWidth - totalWidth;
        if (x < m_boxLeft)
            x = m_boxLeft;
        m_renderLeft = std::min(m_renderLeft, x);
        for (size_t i = 0; i < m_buffer.size(); i++)
        {
            auto& ch = m_buffer[i];
            ch.x = x;
            ch.y = curr_y;
            x += ch.cw;
            if (i + 1 < m_buffer.size())
                x += m_state.pitch;
        }
        m_renderRight = std::max(m_renderRight, x);
        curr_x = x;
    }
    // 居中对齐
    else
    {
        int totalWidth = 0;
        for (size_t i = 0; i < m_buffer.size(); i++)
        {
            totalWidth += m_buffer[i].cw;
            if (i < m_buffer.size() - 1)
            {
                totalWidth += m_state.pitch;
            }
        }
        if (totalWidth > m_boxWidth && !force)
        {
            performLinebreak();
            flush(true);
            return;
        }

        int startX = m_boxLeft + (m_boxWidth - totalWidth) / 2;
        int x = startX;
        for (size_t i = 0; i < m_buffer.size(); i++)
        {
            auto& ch = m_buffer[i];
            float advance_width = ch.cw;

            ch.x = x;
            ch.y = curr_y;

            x += advance_width;
            if (i < m_buffer.size() - 1)
            {
                x += m_state.pitch;
            }
        }

        curr_x = x;

        m_renderLeft = m_boxLeft;
        m_renderRight = m_boxLeft + m_boxWidth;
    }
    
    m_characters.insert(m_characters.end(), m_buffer.begin(), m_buffer.end());
    for (size_t i = 0; i < m_buffer.size(); i++)
    {
        m_state.renderText += m_buffer.at(i).text;
    }
    m_buffer.clear();
}

void TextRenderBase::setRenderSize(int width, int height)
{
    m_boxWidth = width;
    m_boxHeight = height;
    clear();
}

void TextRenderBase::setDefault(tTJSVariant defaultSettings)
{
    m_default.deserialize(defaultSettings);
}

void TextRenderBase::setOption(tTJSVariant options)
{
    m_options.deserialize(options);
}

tTJSVariant TextRenderBase::getCharacters(int start, int count)
{
    auto array = TJSCreateArrayObject();
    const int total = static_cast<int>(m_characters.size());
    if (count == 0)
        count = total - start;
    if (start < 0)
        start = 0;
    if (start >= total || count <= 0)
        return tTJSVariant(array, array);
    const int end = std::min(total, start + count);
    tjs_int outIndex = 0;
    for (int i = start; i < end; ++i)
    {
        auto ch = m_characters[i].serialize();
        array->PropSetByNum(TJS_MEMBERENSURE, outIndex++, &ch, array);
    }
    return tTJSVariant(array, array);
}

void TextRenderBase::clear()
{
    m_characters.clear();
    m_buffer.clear();
    m_keyWaitList.clear();
    m_linkNames.clear();
    m_currentLinkId = -1;
    m_currentLinkName.Clear();
    m_renderCount = 0;
    m_renderPos = 0;
    m_renderDelayAccum = 0;
    m_charDelayStep = 0;
    m_baseDelay = 0;

    m_state = m_default;
    m_overflow = false;

    curr_x = 0;
    // 提前检查y的对齐方式
    if (m_state.valign == kTextRenderAlignmentLeft)
    {
        // 正常搞
        curr_y = m_boxTop;
        m_renderTop = m_boxTop;
        m_renderBottom = m_boxTop;
    }
    else if (m_state.valign == kTextRenderAlignmentRight)
    {
        // 从底部开始
        curr_y = m_boxTop + m_boxHeight - m_state.fontsize;
        m_renderTop = m_boxTop + m_boxHeight;
        m_renderBottom = m_boxTop + m_boxHeight;
    }
    else
    {
        // 感觉为了高效实现对齐和实时渲染，以后可能得改整个textrender的流程
        // 不考虑多行了，现在的流程不好搞
        curr_y = m_boxTop + (m_boxHeight - GetCurrentRasterizer()->GetAscentHeight()) / 2;
        m_renderTop = m_boxTop;
        m_renderBottom = m_boxTop;
    }
    // x的渲染区域重置
    if (m_state.align == kTextRenderAlignmentLeft)
    {
        m_renderLeft = m_boxLeft;
        m_renderRight = m_boxLeft;
    }
    else if (m_state.align == kTextRenderAlignmentRight)
    {
        m_renderLeft = m_boxLeft + m_boxWidth;
        m_renderRight = m_boxLeft + m_boxWidth;
    }
    else
    {
        m_renderLeft = m_boxLeft;
        m_renderRight = m_boxLeft;
    }

    m_indent = 0;

    m_isBeginningOfLine = true;

    updateFont();
}

void TextRenderBase::updateFont()
{
    auto rasterizer = GetCurrentRasterizer();
    auto font = tTVPFont{
        m_state.fontsize, // height of text
        static_cast<tjs_uint32>((m_state.bold ? TVP_TF_BOLD : 0) |
                                (m_state.italic ? TVP_TF_ITALIC : 0)),
        0,
        m_state.face, // TODO: this may fuck up the font settings by
                      // forcing the fallback font (in most cases)
    };
    rasterizer->ApplyFont(font);
}

void TextRenderBase::done()
{
    flush();
}

void TextRenderBase::newline()
{
    flush();
    performLinebreak();
}

void TextRenderBase::resetFont()
{
    m_state = m_default;
}

void TextRenderBase::resetStyle()
{
    m_state = m_default;
}

void TextRenderBase::setFont(tTJSVariant fontSettings)
{
    if (fontSettings.Type() != tvtObject)
        TJSThrowVariantConvertError(fontSettings, tvtObject);
    auto* dict = fontSettings.AsObjectNoAddRef();
    if (!dict)
        return;

    tTJSVariant v;
    bool changed = false;

    if (textRenderGetProp(dict, TJS_N("face"), v))
    {
        ttstr faceName;
        if (v.Type() == tvtString)
            faceName = ttstr(v);
        else if (v.Type() == tvtVoid)
            faceName = ttstr();
        else
            TJSThrowVariantConvertError(v, tvtString);
        if (m_state.face != faceName)
        {
            m_state.face = faceName;
            changed = true;
        }
    }
    if (textRenderGetProp(dict, TJS_N("bold"), v))
    {
        bool bold = v.operator bool();
        if (m_state.bold != bold)
        {
            m_state.bold = bold;
            changed = true;
        }
    }
    if (textRenderGetProp(dict, TJS_N("fontsize"), v))
    {
        int fontSize = static_cast<int>(v.AsReal());
        if (m_state.fontsize != fontSize)
        {
            m_state.fontsize = fontSize;
            changed = true;
        }
    }
    if (textRenderGetProp2(dict, TJS_N("rubysize"), TJS_N("rubySize"), v))
        m_state.rubySize = static_cast<int>(v.AsReal());
    if (textRenderGetProp2(dict, TJS_N("rubyoffset"), TJS_N("rubyOffset"), v))
        m_state.rubyOffset = static_cast<int>(v.AsReal());
    if (textRenderGetProp2(dict, TJS_N("color"), TJS_N("chColor"), v))
        m_state.chColor = static_cast<RgbColor>(static_cast<tjs_uint32>(v.AsInteger()));
    if (textRenderGetProp(dict, TJS_N("shadow"), v))
        m_state.shadow = v.operator bool();
    if (textRenderGetProp2(dict, TJS_N("shadowcolor"), TJS_N("shadowColor"), v))
        m_state.shadowColor = static_cast<RgbColor>(static_cast<tjs_uint32>(v.AsInteger()));
    if (textRenderGetProp2(dict, TJS_N("shadowdiff"), TJS_N("shadowDiff"), v))
        m_state.shadowDiff = static_cast<RgbColor>(static_cast<tjs_uint32>(v.AsInteger()));
    if (textRenderGetProp(dict, TJS_N("edge"), v))
        m_state.edge = v.operator bool();
    if (textRenderGetProp2(dict, TJS_N("edgecolor"), TJS_N("edgeColor"), v))
        m_state.edgeColor = static_cast<RgbColor>(static_cast<tjs_uint32>(v.AsInteger()));

    if (changed)
        updateFont();
}

void TextRenderBase::setStyle(tTJSVariant styleSettings)
{
    if (styleSettings.Type() != tvtObject)
        TJSThrowVariantConvertError(styleSettings, tvtObject);
    auto* dict = styleSettings.AsObjectNoAddRef();
    if (!dict)
        return;

    tTJSVariant v;
    if (textRenderGetProp2(dict, TJS_N("linespacing"), TJS_N("lineSpacing"), v))
        m_state.lineSpacing = static_cast<int>(v.AsReal());
    if (textRenderGetProp(dict, TJS_N("pitch"), v))
        m_state.pitch = static_cast<int>(v.AsReal());
    if (textRenderGetProp2(dict, TJS_N("linesize"), TJS_N("lineSize"), v))
        m_state.lineSize = static_cast<int>(v.AsReal());
    else if (textRenderGetProp(dict, TJS_N("fontsize"), v))
        m_state.lineSize = static_cast<int>(v.AsReal());
    if (textRenderGetProp(dict, TJS_N("align"), v))
        m_state.align = static_cast<int>(v.AsInteger());
    if (textRenderGetProp(dict, TJS_N("valign"), v))
        m_state.valign = static_cast<int>(v.AsInteger());
}

tTJSVariant TextRenderBase::getKeyWait()
{
    auto array = TJSCreateArrayObject();
    for (size_t i = 0; i < m_keyWaitList.size(); ++i)
    {
        const int index = m_keyWaitList[i];
        auto dict = TJSCreateDictionaryObject();
        {
            tTJSVariant v(index);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("pos"), nullptr, &v, dict);
            dict->PropSet(TJS_MEMBERENSURE, TJS_N("time"), nullptr, &v, dict);
        }
        tTJSVariant v(dict, dict);
        array->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &v, array);
        dict->Release();
    }
    tTJSVariant ret(array, array);
    array->Release();
    return ret;
}

bool TextRenderBase::contains(double x, double y) const
{
    for (const auto& ch : m_characters)
    {
        const double x0 = static_cast<double>(ch.x);
        const double y0 = static_cast<double>(ch.y);
        const double x1 = x0 + static_cast<double>(std::max(1, ch.cw));
        const double y1 = y0 + static_cast<double>(std::max(1, ch.size));
        if (x >= x0 && x < x1 && y >= y0 && y < y1)
            return true;
    }
    return false;
}

tTJSVariant TextRenderBase::getLinkNames() const
{
    auto array = TJSCreateArrayObject();
    for (size_t i = 0; i < m_linkNames.size(); ++i)
    {
        tTJSVariant v(m_linkNames[i]);
        array->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &v, array);
    }
    tTJSVariant ret(array, array);
    array->Release();
    return ret;
}

tTJSVariant TextRenderBase::getLinkRects(int linkId) const
{
    auto array = TJSCreateArrayObject();
    if (linkId < 0 || linkId >= static_cast<int>(m_linkNames.size()))
    {
        tTJSVariant ret(array, array);
        array->Release();
        return ret;
    }

    // 将同一行连续字符合并为链接矩形列表 %[ left, top, width, height ]
    bool hasRect = false;
    int rLeft = 0, rTop = 0, rRight = 0, rBottom = 0;
    tjs_int outIdx = 0;
    auto emitRect = [&]() {
        if (!hasRect)
            return;
        auto dict = TJSCreateDictionaryObject();
        tTJSVariant vl(rLeft), vt(rTop), vw(rRight - rLeft), vh(rBottom - rTop);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("left"), nullptr, &vl, dict);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("top"), nullptr, &vt, dict);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("width"), nullptr, &vw, dict);
        dict->PropSet(TJS_MEMBERENSURE, TJS_N("height"), nullptr, &vh, dict);
        tTJSVariant v(dict, dict);
        array->PropSetByNum(TJS_MEMBERENSURE, outIdx++, &v, array);
        dict->Release();
        hasRect = false;
    };

    for (const auto& ch : m_characters)
    {
        if (ch.link != linkId)
            continue;
        const int x0 = ch.x;
        const int y0 = ch.y;
        const int x1 = ch.x + std::max(1, ch.cw);
        const int y1 = ch.y + std::max(1, ch.size);
        if (!hasRect)
        {
            rLeft = x0;
            rTop = y0;
            rRight = x1;
            rBottom = y1;
            hasRect = true;
        }
        else if (y0 == rTop)
        {
            rLeft = std::min(rLeft, x0);
            rRight = std::max(rRight, x1);
            rBottom = std::max(rBottom, y1);
        }
        else
        {
            emitRect();
            rLeft = x0;
            rTop = y0;
            rRight = x1;
            rBottom = y1;
            hasRect = true;
        }
    }
    emitRect();

    tTJSVariant ret(array, array);
    array->Release();
    return ret;
}

tTJSVariant TextRenderBase::getLinkCharacters(int linkId) const
{
    auto array = TJSCreateArrayObject();
    tjs_int outIdx = 0;
    if (linkId >= 0 && linkId < static_cast<int>(m_linkNames.size()))
    {
        for (const auto& ch : m_characters)
        {
            if (ch.link != linkId)
                continue;
            tTJSVariant item = ch.serialize();
            array->PropSetByNum(TJS_MEMBERENSURE, outIdx++, &item, array);
        }
    }
    tTJSVariant ret(array, array);
    array->Release();
    return ret;
}

bool TextRenderBase::isLinkContains(int linkId, double x, double y) const
{
    if (linkId < 0 || linkId >= static_cast<int>(m_linkNames.size()))
        return false;
    for (const auto& ch : m_characters)
    {
        if (ch.link != linkId)
            continue;
        const double x0 = static_cast<double>(ch.x);
        const double y0 = static_cast<double>(ch.y);
        const double x1 = x0 + static_cast<double>(std::max(1, ch.cw));
        const double y1 = y0 + static_cast<double>(std::max(1, ch.size));
        if (x >= x0 && x < x1 && y >= y0 && y < y1)
            return true;
    }
    return false;
}

int TextRenderBase::getLinkOfPosition(double x, double y) const
{
    for (const auto& ch : m_characters)
    {
        if (ch.link < 0)
            continue;
        const double x0 = static_cast<double>(ch.x);
        const double y0 = static_cast<double>(ch.y);
        const double x1 = x0 + static_cast<double>(std::max(1, ch.cw));
        const double y1 = y0 + static_cast<double>(std::max(1, ch.size));
        if (x >= x0 && x < x1 && y >= y0 && y < y1)
            return ch.link;
    }
    return -1;
}

int TextRenderBase::calcShowCount(double width)
{
    const int count = static_cast<int>(m_characters.size());
    if (count - 1 < 1)
        return 0;
    int index = count - 1;
    int result = count;
    while (m_characters[index].renderPos * m_timeScale > width)
    {
        const bool atHead = (index <= 1);
        --index;
        --result;
        if (atHead)
            return 0;
    }
    return result;
}

tjs_error TJS_INTF_METHOD TextRenderBase::calcShowCountCallback(
    tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis)
{
    if (!objthis)
        return TJS_E_NATIVECLASSCRASH;
    auto* self = ncbInstanceAdaptor<TextRenderBase>::GetNativeInstance(objthis);
    if (!self)
        return TJS_E_NATIVECLASSCRASH;
    double width = 0;
    if (numparams >= 1 && param && param[0])
        width = param[0]->AsReal();
    if (result)
        *result = self->calcShowCount(width);
    return TJS_S_OK;
}

double TextRenderBase::calcLineOffset(tjs_int lineIdx)
{
    const auto lines = collectLineMetrics();
    if (lineIdx < 0 || static_cast<size_t>(lineIdx) >= lines.size())
        return static_cast<double>(m_renderBottom);
    return static_cast<double>(lines[static_cast<size_t>(lineIdx)].bottom);
}

tjs_error TJS_INTF_METHOD TextRenderBase::renderCallback(
    tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis)
{
    if (!objthis)
        return TJS_E_NATIVECLASSCRASH;
    if (numparams < 1 || !param || !param[0])
        return TJS_E_BADPARAMCOUNT;

    auto* self = ncbInstanceAdaptor<TextRenderBase>::GetNativeInstance(objthis);
    if (!self)
        return TJS_E_NATIVECLASSCRASH;
    self->m_objthis = objthis;

    const auto intParam = [&](tjs_int index, int fallback) {
        return index < numparams && param[index] && param[index]->Type() != tvtVoid
                   ? static_cast<int>(static_cast<tjs_int>(*param[index]))
                   : fallback;
    };
    const bool rendered = self->render(ttstr(*param[0]), intParam(1, 0), intParam(2, 0),
                                       intParam(3, 0), intParam(4, 0) != 0);
    if (result)
        *result = rendered;
    return TJS_S_OK;
}

tjs_error TJS_INTF_METHOD TextRenderBase::onEvalCallback(
    tTJSVariant* result, tjs_int numparams, tTJSVariant** param, iTJSDispatch2* objthis)
{
    if (!objthis)
        return TJS_E_NATIVECLASSCRASH;
    if (numparams < 1 || !param || !param[0])
        return TJS_E_BADPARAMCOUNT;

    tTJSVariant value;
    TVPExecuteExpression(ttstr(*param[0]), objthis, &value);
    if (result)
        *result = value;
    return TJS_S_OK;
}

void TextRenderBase::redraw()
{
    done();
}

tTJSVariant TextRenderBase::renderTextImpl(tTJSString text)
{
    clear();
    render(text, 0, 0, 0, false);
    done();
    return getCharacters(0, 0);
}

tTJSVariant TextRenderBase::getRect()
{
    iTJSDispatch2* rect = TVPCreateRectObject(m_renderLeft, m_renderTop,
                                              m_renderRight, m_renderBottom);
    tTJSVariant result(rect, rect);
    rect->Release();
    return result;
}

std::vector<TextRenderBase::LineMetric> TextRenderBase::collectLineMetrics() const
{
    std::vector<LineMetric> lines;
    for (const auto& ch : m_characters)
    {
        if (lines.empty() || lines.back().top != ch.y)
        {
            LineMetric metric;
            metric.top = ch.y;
            metric.height = std::max(ch.size, m_state.lineSize);
            metric.bottom = ch.y + metric.height;
            lines.push_back(metric);
        }
        else
        {
            lines.back().height = std::max(lines.back().height,
                                           std::max(ch.size, m_state.lineSize));
            lines.back().bottom = std::max(lines.back().bottom, ch.y + lines.back().height);
        }
    }
    return lines;
}

int TextRenderBase::get_renderLines() const
{
    return static_cast<int>(collectLineMetrics().size());
}

float TextRenderBase::get_maxScrollOffset() const
{
    return m_vertical ? static_cast<float>(m_boxWidth - m_renderLeft)
                      : static_cast<float>(m_boxHeight - m_renderBottom);
}

float TextRenderBase::get_maxScrollLine() const
{
    const auto lines = collectLineMetrics();
    const int count = static_cast<int>(lines.size());
    float result = 0.0f;
    if (count >= 1)
    {
        int offset = 0;
        float remaining = m_vertical ? static_cast<float>(m_boxWidth)
                                     : static_cast<float>(m_boxHeight);
        int idx = count - 1;
        for (;;)
        {
            remaining -= static_cast<float>(lines[idx].height);
            if (remaining < 0.0f)
                break;
            --offset;
            if (count + offset <= 0)
                return 1.0f;
            --idx;
        }
        if (offset != 0)
            return static_cast<float>(count + offset);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Layer.EdgeShadowDrawText / Layer.EdgeShadowDrawTextKinsokuRect
// 移植自 AetherKiri plugins/textrender.cpp（适配本项目 Layer API：
// 无 DrawTextVerticalGradient / FontBaseline.h，改用 DrawText 与本地基线夹取）
// ---------------------------------------------------------------------------

namespace {

using TextColor = uint64_t;

static bool textRenderVariantIsString(const tTJSVariant& value)
{
    return value.Type() == tvtString || value.Type() == tvtOctet;
}

static bool textRenderVariantIsNumeric(const tTJSVariant& value)
{
    const tTJSVariantType type = value.Type();
    return type != tvtVoid && type != tvtString && type != tvtObject;
}

static TextColor textRenderColorRaw(const tTJSVariant& value, TextColor fallback)
{
    if (!textRenderVariantIsNumeric(value))
        return fallback;
    return static_cast<TextColor>((tjs_int64)value);
}

static tjs_uint32 textRenderColor24(const tTJSVariant& value, tjs_uint32 fallback)
{
    return static_cast<tjs_uint32>(textRenderColorRaw(value, fallback)) & 0x00ffffff;
}

static tjs_uint32 textRenderColorBottom24(TextColor color)
{
    return static_cast<tjs_uint32>(color) & 0x00ffffff;
}

static bool textRenderTryObjectProp(iTJSDispatch2* object, const tjs_char* name, tTJSVariant& value)
{
    return object &&
           TJS_SUCCEEDED(object->PropGet(0, name, nullptr, &value, object)) &&
           value.Type() != tvtVoid;
}

static bool textRenderTryNumericObjectProp(iTJSDispatch2* object, const tjs_char* name,
                                           TextColor& value)
{
    tTJSVariant prop;
    if (!textRenderTryObjectProp(object, name, prop) || !textRenderVariantIsNumeric(prop))
        return false;
    value = textRenderColorRaw(prop, value);
    return true;
}

static bool textRenderTryIntObjectProp(iTJSDispatch2* object, const tjs_char* name, tjs_int& value)
{
    tTJSVariant prop;
    if (!textRenderTryObjectProp(object, name, prop) || !textRenderVariantIsNumeric(prop))
        return false;
    value = static_cast<tjs_int>(prop);
    return true;
}

static bool textRenderTryIntArg(tjs_int numparams, tTJSVariant** param, tjs_int index,
                                tjs_int& value)
{
    if (index < 0 || index >= numparams || !param || !param[index] ||
        !textRenderVariantIsNumeric(*param[index]))
        return false;
    value = static_cast<tjs_int>(*param[index]);
    return true;
}

static tjs_int textRenderFindStringArg(tjs_int numparams, tTJSVariant** param)
{
    for (tjs_int i = 0; i < numparams; ++i)
    {
        if (param && param[i] && textRenderVariantIsString(*param[i]))
            return i;
    }
    return -1;
}

static ttstr textRenderVariantToText(const tTJSVariant& value)
{
    if (value.Type() == tvtOctet)
    {
        auto* octet = value.AsOctetNoAddRef();
        if (!octet || !octet->GetData())
            return ttstr();
        return ttstr(reinterpret_cast<const tjs_char*>(octet->GetData()),
                     static_cast<int>(octet->GetLength()));
    }
    return ttstr(value);
}

static tTJSNI_BaseLayer* textRenderGetNativeLayer(iTJSDispatch2* obj)
{
    if (!obj)
        return nullptr;
    tTJSNI_BaseLayer* layer = nullptr;
    if (TJS_SUCCEEDED(obj->NativeInstanceSupport(
            TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
            reinterpret_cast<iTJSNativeInstance**>(&layer))))
    {
        return layer;
    }
    return nullptr;
}

static tTJSNI_BaseLayer* textRenderFindLayerArg(tjs_int numparams, tTJSVariant** param,
                                                iTJSDispatch2* objthis)
{
    if (auto* layer = textRenderGetNativeLayer(objthis))
        return layer;
    for (tjs_int i = 0; i < numparams; ++i)
    {
        if (!param || !param[i] || param[i]->Type() != tvtObject)
            continue;
        iTJSDispatch2* obj = param[i]->AsObjectNoAddRef();
        if (auto* layer = textRenderGetNativeLayer(obj))
            return layer;
    }
    return nullptr;
}

// 与 AetherKiri core/visual/FontBaseline.h 相同语义：仅在显式贴顶的绘制上
// 把基线向下移，避免大升部字体的墨迹/描边被裁剪丢掉。
static int clampTextOriginToClipTop(int originY, int glyphTop, int outlineWidth, int clipTop)
{
    if (originY != clipTop)
        return originY;
    const int inkTop = originY + glyphTop - std::max(0, outlineWidth);
    return inkTop < clipTop ? originY + (clipTop - inkTop) : originY;
}

static void textRenderDrawTextWithColor(tTJSNI_BaseLayer* layer, tjs_int x, tjs_int y,
                                        const tTJSVariant& text, TextColor color, tjs_int opacity)
{
    if (opacity <= 0)
        return;
    opacity = std::clamp<tjs_int>(opacity, 0, 255);
    layer->DrawText(x, y, textRenderVariantToText(text), textRenderColorBottom24(color), opacity,
                    true, 0, 0, 0, 0, 0);
}

static tjs_error TJS_INTF_METHOD EdgeShadowDrawTextCompat(tTJSVariant* result, tjs_int numparams,
                                                          tTJSVariant** param,
                                                          iTJSDispatch2* objthis)
{
    if (!objthis || numparams < 3)
        return TJS_E_BADPARAMCOUNT;

    const tjs_int textIndex = textRenderFindStringArg(numparams, param);
    if (textIndex < 0)
        return TJS_E_BADPARAMCOUNT;

    // KAG 的消息辅助函数会传入原始 drawText 回调、目标 layer、x/y/text/color/
    // opacity/AA，以及独立的阴影与描边设置。
    if (textIndex == 4 && numparams >= 8 && param[0] && param[0]->Type() == tvtObject &&
        param[1] && param[1]->Type() == tvtObject)
    {
        const auto callback = param[0]->AsObjectClosureNoAddRef();
        auto* target = param[1]->AsObjectNoAddRef();
        if (!callback.Object || !target)
            return TJS_E_INVALIDPARAM;
        const tjs_int x = *param[2];
        const tjs_int y = *param[3];
        const TextColor color = textRenderColorRaw(*param[5], 0xffffff);
        const tjs_int opacity = std::clamp<tjs_int>(*param[6], 0, 255);
        const bool antialiased = param[7]->Type() == tvtVoid || param[7]->operator bool();
        auto draw = [&](tjs_int dx, tjs_int dy, tjs_uint32 ink, tjs_int opa, tjs_int emphasis = 0,
                        tjs_uint32 edge = 0, tjs_int width = 0) -> tjs_error {
            tTJSVariant values[] = { dx,
                                     dy,
                                     *param[4],
                                     static_cast<tjs_int64>(ink),
                                     opa,
                                     antialiased,
                                     emphasis,
                                     static_cast<tjs_int64>(edge),
                                     width,
                                     0,
                                     0 };
            tTJSVariant* args[11];
            for (int i = 0; i < 11; ++i)
                args[i] = &values[i];
            return callback.FuncCall(0, nullptr, nullptr, nullptr, 11, args, target);
        };
        tjs_error status = TJS_S_OK;
        if (numparams >= 13 && param[8]->operator bool())
        {
            const tjs_int width = *param[10];
            const tjs_uint32 shadow = textRenderColor24(*param[9], 0);
            status = draw(x + static_cast<tjs_int>(*param[11]), y + static_cast<tjs_int>(*param[12]),
                          shadow, 255, width > 0 ? 255 * width : 0, shadow, width);
            if (TJS_FAILED(status))
                return status;
        }
        if (numparams >= 17 && param[13]->operator bool())
        {
            const tjs_uint32 edge = textRenderColor24(*param[14], 0);
            status = draw(x, y, edge, 255, *param[15], edge, *param[16]);
            if (TJS_FAILED(status))
                return status;
        }
        if (opacity > 0)
        {
            status = draw(x, y, textRenderColorBottom24(color), opacity);
        }
        if (result)
            *result = TJS_SUCCEEDED(status);
        return status;
    }

    tTJSNI_BaseLayer* layer = textRenderFindLayerArg(numparams, param, objthis);
    if (!layer)
    {
        if (result)
            *result = true;
        return TJS_S_OK;
    }

    tjs_int x = 0;
    tjs_int y = 0;
    bool haveX = false;
    bool haveY = false;
    for (tjs_int i = 0; i < textIndex; ++i)
    {
        tjs_int value = 0;
        if (!textRenderTryIntArg(numparams, param, i, value))
            continue;
        if (!haveX)
        {
            x = value;
            haveX = true;
        }
        else if (!haveY)
        {
            y = value;
            haveY = true;
            break;
        }
    }

    const tjs_int colorIndex = textIndex + 1;
    const bool isNameLayerTextCall = numparams == 5 && textIndex == 2;
    TextColor color = 0xffffff;
    if (colorIndex < numparams && param[colorIndex] &&
        textRenderVariantIsNumeric(*param[colorIndex]))
    {
        color = textRenderColorRaw(*param[colorIndex], color);
    }
    tjs_int textOpacity = 255;
    textRenderTryIntArg(numparams, param, colorIndex + 1, textOpacity);
    textOpacity = std::clamp<tjs_int>(textOpacity, 0, 255);

    TextColor edgeColor = 0xffffff;
    tjs_int edgeWidth = 0;
    if (numparams >= 15 && param[14] && textRenderVariantIsNumeric(*param[14]))
    {
        edgeColor = textRenderColorRaw(*param[14], 0xffffff);
        tjs_int edgeX = 0;
        tjs_int edgeY = 0;
        if (textRenderTryIntArg(numparams, param, 11, edgeX) &&
            textRenderTryIntArg(numparams, param, 12, edgeY))
        {
            edgeWidth = std::max(edgeX, edgeY);
        }
    }
    else
    {
        for (tjs_int i = numparams - 1; i > colorIndex; --i)
        {
            if (!param[i] || !textRenderVariantIsNumeric(*param[i]))
                continue;
            const TextColor candidate = textRenderColorRaw(*param[i], 0);
            if (candidate > 0xff)
            {
                edgeColor = candidate;
                break;
            }
        }
    }
    for (tjs_int i = 0; i < numparams; ++i)
    {
        if (!param || !param[i] || param[i]->Type() != tvtObject)
            continue;
        iTJSDispatch2* object = param[i]->AsObjectNoAddRef();
        if (i > textIndex)
        {
            if (isNameLayerTextCall)
            {
                textRenderTryNumericObjectProp(object, TJS_N("color"), edgeColor);
                textRenderTryNumericObjectProp(object, TJS_N("nameLayerDefaultColor"), edgeColor);
            }
            else
            {
                textRenderTryNumericObjectProp(object, TJS_N("color"), color);
                textRenderTryNumericObjectProp(object, TJS_N("chColor"), color);
                textRenderTryNumericObjectProp(object, TJS_N("fontColor"), color);
                textRenderTryNumericObjectProp(object, TJS_N("textColor"), color);
            }
        }
        TextColor objectEdgeColor = edgeColor;
        if (textRenderTryNumericObjectProp(object, TJS_N("edgeColor"), objectEdgeColor))
            edgeColor = objectEdgeColor;
        textRenderTryIntObjectProp(object, TJS_N("edgeExtent"), edgeWidth);
        textRenderTryIntObjectProp(object, TJS_N("edgeWidth"), edgeWidth);
    }
    edgeWidth = std::clamp<tjs_int>(edgeWidth, 0, 12);

    // 柚子社类五参数名字渲染在贴顶透明图层上用 y=0 绘制，大升部字体可能
    // 产生负的墨迹顶部，导致描边被裁剪；仅对该兼容绘制做下移。
    tTVPRect glyphBounds;
    if (isNameLayerTextCall)
    {
        try
        {
            layer->GetFontGlyphDrawRect(textRenderVariantToText(*param[textIndex]), glyphBounds);
            y = clampTextOriginToClipTop(y, glyphBounds.top, edgeWidth, layer->GetClipTop());
        }
        catch (...)
        {
        }
    }

    try
    {
        const ttstr text = textRenderVariantToText(*param[textIndex]);
        for (tjs_int dy = -edgeWidth; dy <= edgeWidth; ++dy)
        {
            for (tjs_int dx = -edgeWidth; dx <= edgeWidth; ++dx)
            {
                if (dx == 0 && dy == 0)
                    continue;
                if (dx * dx + dy * dy > edgeWidth * edgeWidth + 1)
                    continue;
                layer->DrawText(x + dx, y + dy, text, textRenderColorBottom24(edgeColor), 255, true,
                                0, 0, 0, 0, 0);
            }
        }
        textRenderDrawTextWithColor(layer, x, y, *param[textIndex], color, textOpacity);
    }
    catch (...)
    {
        if (result)
            *result = false;
        return TJS_S_OK;
    }

    if (result)
        *result = true;
    return TJS_S_OK;
}

} // namespace

// register the class
NCB_REGISTER_CLASS(TextRenderBase)
{
    Constructor();

    NCB_METHOD_RAW_CALLBACK(render, &TextRenderBase::renderCallback, 0);
    NCB_METHOD(setRenderSize);
    NCB_METHOD(setDefault);
    NCB_METHOD(setOption);
    NCB_METHOD(getCharacters);
    NCB_METHOD(clear);
    NCB_METHOD(done);

    NCB_METHOD(resetFont);
    NCB_METHOD(resetStyle);
    NCB_METHOD(setFont);
    NCB_METHOD(setStyle);
    NCB_METHOD_RAW_CALLBACK(onEval, &TextRenderBase::onEvalCallback, 0);
    NCB_METHOD(getKeyWait);
    NCB_METHOD_RAW_CALLBACK(calcShowCount, &TextRenderBase::calcShowCountCallback, 0);
    NCB_METHOD(calcLineOffset);
    NCB_METHOD(newline);
    NCB_METHOD(redraw);
    NCB_METHOD(setFontScale);
    NCB_METHOD(getRect);
    NCB_METHOD(contains);
    NCB_METHOD(getLinkNames);
    NCB_METHOD(getLinkRects);
    NCB_METHOD(getLinkCharacters);
    NCB_METHOD(isLinkContains);
    NCB_METHOD(getLinkOfPosition);
    Property(TJS_N("keyWait"), &Class::getKeyWait, &Class::setKeyWait);
    property_delegate(renderCount);
    property_delegate(renderOver);
    property_delegate(renderDelay);
    property_delegate(renderLeft);
    property_delegate(renderRight);
    property_delegate(renderTop);
    property_delegate(renderBottom);
    NCB_PROPERTY_RO(renderWidth, get_renderWidth);
    NCB_PROPERTY_RO(renderHeight, get_renderHeight);
    NCB_PROPERTY_RO(renderLines, get_renderLines);
    NCB_PROPERTY_RO(renderText, get_renderText);
    NCB_PROPERTY_RO(maxScrollOffset, get_maxScrollOffset);
    NCB_PROPERTY_RO(maxScrollLine, get_maxScrollLine);

    property_delegate(vertical);
    property_delegate(bold);
    property_delegate(italic);
    property_delegate(face);
    property_delegate(fontSize);
    property_delegate(fontScale);
    property_delegate(chColor);
    property_delegate(rubySize);
    property_delegate(rubyOffset);
    property_delegate(shadow);
    property_delegate(shadowColor);
    property_delegate(edge);
    property_delegate(edgeColor);
    property_delegate(edgeExtent);
    property_delegate(edgeEmphasis);
    property_delegate(lineSpacing);
    property_delegate(pitch);
    property_delegate(lineSize);
    property_delegate(align);
    property_delegate(valign);
    property_delegate(timeScale);

    property_delegate(defaultBold);
    property_delegate(defaultItalic);
    property_delegate(defaultFace);
    property_delegate(defaultFontSize);
    property_delegate(defaultBigFontSize);
    property_delegate(defaultSmallFontSize);
    property_delegate(defaultFontScale);
    property_delegate(defaultChColor);
    property_delegate(defaultRubySize);
    property_delegate(defaultRubyOffset);
    property_delegate(defaultShadow);
    property_delegate(defaultShadowColor);
    property_delegate(defaultShadowDiff);
    property_delegate(defaultEdge);
    property_delegate(defaultEdgeColor);
    property_delegate(defaultEdgeExtent);
    property_delegate(defaultEdgeEmphasis);
    property_delegate(defaultLineSpacing);
    property_delegate(defaultPitch);
    property_delegate(defaultLineSize);
    property_delegate(defaultAlign);
    property_delegate(defaultValign);
};

NCB_ATTACH_FUNCTION(EdgeShadowDrawText, Layer, EdgeShadowDrawTextCompat);
NCB_ATTACH_FUNCTION(EdgeShadowDrawTextKinsokuRect, Layer, EdgeShadowDrawTextCompat);
