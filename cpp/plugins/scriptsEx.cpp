#include "ncbind/ncbind.hpp"
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "TVPPlugin.h"
#include "TVPStorage.h"
#include "TVPMsg.h"
#include "TextStream.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "TVPScript.h"
#include "TVPDebug.h"
#include "tjsPackOne.h"
#include "tjsBinarySerializer.h"
#include "UtilStreams.h"
#include "DataPackImage.h"
#include "LayerBitmap.h"
#include "tjsNativeLayer.h"
#include "tjsNative.h"

#include "md5.h"

#define NCB_MODULE_NAME TJS_N("scriptsEx.dll")

void TVPSaveAsJPG(void* formatdata, tTJSBinaryStream* dst,
                  const iTVPBaseBitmap* image, const ttstr& mode,
                  iTJSDispatch2* meta);
void TVPSaveAsPNG(void* formatdata, tTJSBinaryStream* dst,
                  const iTVPBaseBitmap* image, const ttstr& mode,
                  iTJSDispatch2* meta);

// PackinOne 数据包读写已提取到 cpp/tjs2/tjsPackOne.{h,cpp}（与 loadStruct 共享）
using namespace TJS::packone;

template<typename CHAR, typename MASK>
int bitap_fuzzy_bitwise_search(const CHAR* text,
                               const size_t text_len,
                               const CHAR* pattern,
                               const size_t pattern_len,
                               size_t k,
                               size_t maskbits = sizeof(MASK))
{
    typedef std::numeric_limits<MASK> MaskLimit;
    static_assert(MaskLimit::is_integer && !MaskLimit::is_signed && (MaskLimit::radix == 2),
                  "MASK must be unsigned integer type");

    if (!text || !text_len || !pattern)
        return -3; // invalid args
    if (!pattern_len)
        return 0; // no search pattern (= found first)
    else if (pattern_len >= sizeof(MASK) * MaskLimit::digits)
        return -2; // too long pattern

    const size_t char_mask = (size_t)((1uLL << maskbits) - 1);
    const MASK eop = (MASK)(1uLL << pattern_len);

    typedef std::vector<MASK> MaskTable;
    MaskTable R(k + 1, (MASK)~1uLL);
    MaskTable pattern_mask(char_mask + 1, (MASK)~0uLL);

    // initialize the pattern bitmasks
    for (size_t i = 0; i < pattern_len; ++i)
        pattern_mask[char_mask & pattern[i]] &= (MASK) ~(1uLL << i);

    for (size_t i = 0; i < text_len; ++i)
    {
        // update the bit arrays
        MASK old_Rd1 = R[0];
        const MASK text_mask = pattern_mask[char_mask & text[i]];

        R[0] |= text_mask;
        R[0] <<= 1;

        for (size_t d = 1; d <= k; ++d)
        {
            const MASK tmp = R[d];
            // substitution is all we care about
            R[d] = (old_Rd1 & (R[d] | text_mask)) << 1;
            old_Rd1 = tmp;
        }

        if (0 == (R[k] & eop))
        {
            const int result = (1 + i - pattern_len);
            assert(result >= 0);
            return result;
        }
    }
    return -1; // not found
}
static bool _CatchFuncCall(void* data, const tTVPExceptionDesc& desc)
{
    throw desc;
}
struct t_iTJSDispatch2_AddRef
{
    tjs_uint _ret;
    iTJSDispatch2* _this;

    t_iTJSDispatch2_AddRef(iTJSDispatch2* _this_) : _this(_this_) {}
};
struct t_iTJSDispatch2_PropGet
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    const tjs_char* membername;
    tjs_uint32* hint;
    tTJSVariant* result;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropGet(iTJSDispatch2* _this_,
                            tjs_uint32 flag_,
                            const tjs_char* membername_,
                            tjs_uint32* hint_,
                            tTJSVariant* result_,
                            iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        membername(membername_),
        hint(hint_),
        result(result_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropGet(void* data)
{
    t_iTJSDispatch2_PropGet* arg = (t_iTJSDispatch2_PropGet*)data;
    arg->_ret =
        arg->_this->PropGet(arg->flag, arg->membername, arg->hint, arg->result, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropGet(iTJSDispatch2* _this,
                                    tjs_uint32 flag,
                                    const tjs_char* membername,
                                    tjs_uint32* hint,
                                    tTJSVariant* result,
                                    iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropGet arg(_this, flag, membername, hint, result, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropGet, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
static void _Try_iTJSDispatch2_AddRef(void* data)
{
    t_iTJSDispatch2_AddRef* arg = (t_iTJSDispatch2_AddRef*)data;
    arg->_ret = arg->_this->AddRef(

    );
}
tjs_uint Try_iTJSDispatch2_AddRef(iTJSDispatch2* _this)
{
    t_iTJSDispatch2_AddRef arg(_this);
    TVPDoTryBlock(_Try_iTJSDispatch2_AddRef, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
struct t_iTJSDispatch2_PropGetByNum
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    tjs_int num;
    tTJSVariant* result;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropGetByNum(iTJSDispatch2* _this_,
                                 tjs_uint32 flag_,
                                 tjs_int num_,
                                 tTJSVariant* result_,
                                 iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        num(num_),
        result(result_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropGetByNum(void* data)
{
    t_iTJSDispatch2_PropGetByNum* arg = (t_iTJSDispatch2_PropGetByNum*)data;
    arg->_ret = arg->_this->PropGetByNum(arg->flag, arg->num, arg->result, arg->objthis);
}
struct t_iTJSDispatch2_PropSet
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    const tjs_char* membername;
    tjs_uint32* hint;
    const tTJSVariant* param;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropSet(iTJSDispatch2* _this_,
                            tjs_uint32 flag_,
                            const tjs_char* membername_,
                            tjs_uint32* hint_,
                            const tTJSVariant* param_,
                            iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        membername(membername_),
        hint(hint_),
        param(param_),
        objthis(objthis_)
    {
        ;
    }
};
tjs_error Try_iTJSDispatch2_PropGetByNum(
    iTJSDispatch2* _this, tjs_uint32 flag, tjs_int num, tTJSVariant* result, iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropGetByNum arg(_this, flag, num, result, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropGetByNum, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
static void _Try_iTJSDispatch2_PropSet(void* data)
{
    t_iTJSDispatch2_PropSet* arg = (t_iTJSDispatch2_PropSet*)data;
    arg->_ret =
        arg->_this->PropSet(arg->flag, arg->membername, arg->hint, arg->param, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropSet(iTJSDispatch2* _this,
                                    tjs_uint32 flag,
                                    const tjs_char* membername,
                                    tjs_uint32* hint,
                                    const tTJSVariant* param,
                                    iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropSet arg(_this, flag, membername, hint, param, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropSet, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
struct t_iTJSDispatch2_PropSetByNum
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    tjs_int num;
    const tTJSVariant* param;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropSetByNum(iTJSDispatch2* _this_,
                                 tjs_uint32 flag_,
                                 tjs_int num_,
                                 const tTJSVariant* param_,
                                 iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        num(num_),
        param(param_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropSetByNum(void* data)
{
    t_iTJSDispatch2_PropSetByNum* arg = (t_iTJSDispatch2_PropSetByNum*)data;
    arg->_ret = arg->_this->PropSetByNum(arg->flag, arg->num, arg->param, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropSetByNum(iTJSDispatch2* _this,
                                         tjs_uint32 flag,
                                         tjs_int num,
                                         const tTJSVariant* param,
                                         iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropSetByNum arg(_this, flag, num, param, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropSetByNum, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}

/**
 * メソッド追加用
 */
class ScriptsAdd
{

public:
    ScriptsAdd(){};

    /**
     * メンバ名一覧の取得
     */
    static tjs_error getKeys(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);
    /**
     * メンバの個数の取得
     */
    static tjs_error getCount(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis);
    /**
     * コンテキストの取得
     */
    static tTJSVariant getObjectContext(tTJSVariant obj);

    /**
     * コンテキストが null かどうか判定
     */
    static bool isNullContext(tTJSVariant obj);

    //----------------------------------------------------------------------
    // 構造体比較関数
    static bool equalStruct(tTJSVariant v1, tTJSVariant v2);

    //----------------------------------------------------------------------
    // 構造体比較関数(数字の比較はゆるい)
    static bool equalStructNumericLoose(tTJSVariant v1, tTJSVariant v2);

    //----------------------------------------------------------------------
    // 全配列・辞書巡回
    static tjs_error foreach (tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant * *param,
                              iTJSDispatch2 * objthis);

    //----------------------------------------------------------------------
    // hash値取得
    static tjs_error getMD5HashString(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // オブジェクト複製
    static tTJSVariant clone(tTJSVariant v1);

    //----------------------------------------------------------------------
    // フラグ指定つきプロパティ操作
    static tjs_error propSet(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);
    static tjs_error propGet(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // (const)つき辞書／配列を安全に評価
    static tjs_error safeEvalStorage(tTJSVariant* result,
                                     tjs_int numparams,
                                     tTJSVariant** param,
                                     iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // あいまい文字列検索（bitapアルゴリズムによる）
    static tjs_error stringFuzzySearch(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis);

    /**
     * データパック読み込み（Kirikiroid2 補助スクリプト互換）
     * ゲームスクリプトで一般的な
     *   Scripts.loadDataPack = function(path) { return [].loadStruct(path); };
     * をネイティブ実装として提供する。
     */
    static tjs_error loadDataPack(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis);
    static tjs_error saveDataPack(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis);
    static tjs_error makeDataPackDigest(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis);
    static tjs_error makeDataPackThumb(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis);
    static tjs_error encodeTBPS(tTJSVariant* result,
                                tjs_int numparams,
                                tTJSVariant** param,
                                iTJSDispatch2* objthis);
    static tjs_error decodeTBPS(tTJSVariant* result,
                                tjs_int numparams,
                                tTJSVariant** param,
                                iTJSDispatch2* objthis);

private:
    /**
     * メンバ名一覧の取得
     */
    static void _getKeys(tTJSVariant* result, tTJSVariant& obj);
};

/**
 * 辞書のキー一覧取得用
 */
class DictMemberGetCaller : public tTJSDispatch /** EnumMembers 用 */
{
public:
    DictMemberGetCaller(iTJSDispatch2* array) : array(array){};
    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (numparams > 1)
        {
            tTVInteger flag = param[1]->AsInteger();
            static tjs_uint addHint = 0;
            if (!(flag & TJS_HIDDENMEMBER))
            {
                array->FuncCall(0, TJS_N("add"), &addHint, 0, 1, &param[0], array);
            }
        }
        if (result)
        {
            *result = true;
        }
        return TJS_S_OK;
    }

protected:
    iTJSDispatch2* array;
};

//----------------------------------------------------------------------
// 辞書を作成
tTJSVariant createDictionary(void)
{
    iTJSDispatch2* obj = TJSCreateDictionaryObject();
    tTJSVariant result(obj, obj);
    obj->Release();
    return result;
}

//----------------------------------------------------------------------
// 配列を作成
tTJSVariant createArray(void)
{
    iTJSDispatch2* obj = TJSCreateArrayObject();
    tTJSVariant result(obj, obj);
    obj->Release();
    return result;
}

//----------------------------------------------------------------------
// 辞書の要素を全比較するCaller
class DictMemberCompareCaller : public tTJSDispatch
{
public:
    tTJSVariantClosure& target;
    bool match;

    DictMemberCompareCaller(tTJSVariantClosure& _target) : target(_target), match(true) {}

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (result)
            *result = true;
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                const tjs_char* key = param[0]->GetString();
                tTJSVariant value = *param[2];
                tTJSVariant targetValue;
                if (target.PropGet(TJS_MEMBERMUSTEXIST, key, NULL, &targetValue, NULL) == TJS_S_OK)
                {
                    match = match && ScriptsAdd::equalStruct(value, targetValue);
                    if (result)
                        *result = match;
                }
                else
                {
                    match = false;
                    if (result)
                    {
                        *result = match;
                    }
                }
            }
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 辞書の要素を全比較するCaller(数字の比較はゆるい)
class DictMemberCompareNumericLooseCaller : public tTJSDispatch
{
public:
    tTJSVariantClosure& target;
    bool match;

    DictMemberCompareNumericLooseCaller(tTJSVariantClosure& _target) : target(_target), match(true)
    {
    }

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (result)
            *result = true;
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                const tjs_char* key = param[0]->GetString();
                tTJSVariant value = *param[2];
                tTJSVariant targetValue;
                if (target.PropGet(0, key, NULL, &targetValue, NULL) == TJS_S_OK)
                {
                    match = match && ScriptsAdd::equalStructNumericLoose(value, targetValue);
                    if (result)
                        *result = match;
                }
            }
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 辞書を巡回するcaller
class DictIterateCaller : public tTJSDispatch
{
public:
    iTJSDispatch2* func;
    iTJSDispatch2* functhis;
    tTJSVariant** paramList;
    tjs_int paramCount;
    tTJSVariant breakResult;

    DictIterateCaller(iTJSDispatch2* func,
                      iTJSDispatch2* functhis,
                      tTJSVariant** _paramList,
                      tjs_int _paramCount)
      : func(func),
        functhis(functhis),
        paramList(_paramList),
        paramCount(_paramCount)
    {
    }

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        breakResult.Clear();
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                paramList[0] = param[0];
                paramList[1] = param[2];
                (void)func->FuncCall(0, NULL, NULL, &breakResult, paramCount, paramList, functhis);
            }
        }
        if (result)
        {
            *result = breakResult.Type() == tvtVoid;
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 変数
tjs_uint32 countHint;

void ScriptsAdd::_getKeys(tTJSVariant* result, tTJSVariant& obj)
{
    if (result)
    {
        iTJSDispatch2* array = TJSCreateArrayObject();
        DictMemberGetCaller* caller = new DictMemberGetCaller(array);
        tTJSVariantClosure closure(caller);
        obj.AsObjectClosureNoAddRef().EnumMembers(TJS_IGNOREPROP | TJS_ENUM_NO_VALUE, &closure,
                                                  NULL);
        caller->Release();
        static tjs_uint sortHint = 0;
        // 返すキーはソートする
        array->FuncCall(0, TJS_N("sort"), &sortHint, 0, 0, 0, array);
        *result = tTJSVariant(array, array);
        array->Release();
    }
}

/**
 * メンバ名一覧の取得
 */
tjs_error ScriptsAdd::getKeys(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    _getKeys(result, *param[0]);
    return TJS_S_OK;
}

/**
 * メンバの個数の取得
 */
tjs_error ScriptsAdd::getCount(tTJSVariant* result,
                               tjs_int numparams,
                               tTJSVariant** param,
                               iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    if (result)
    {
        tjs_int count;
        param[0]->AsObjectClosureNoAddRef().GetCount(&count, NULL, NULL, NULL);
        *result = count;
    }
    return TJS_S_OK;
}

/**
 * コンテキストの取得
 */
tTJSVariant ScriptsAdd::getObjectContext(tTJSVariant obj)
{
    iTJSDispatch2* objthis = obj.AsObjectClosureNoAddRef().ObjThis;
    return tTJSVariant(objthis, objthis);
}

/**
 * コンテキストが null かどうか判定
 */
bool ScriptsAdd::isNullContext(tTJSVariant obj)
{
    return obj.AsObjectClosureNoAddRef().ObjThis == NULL;
}

//----------------------------------------------------------------------
// 構造体比較関数
bool ScriptsAdd::equalStruct(tTJSVariant v1, tTJSVariant v2)
{
    // タイプがオブジェクトなら特殊判定
    if (v1.Type() == tvtObject && v2.Type() == tvtObject)
    {
        if (v1.AsObjectNoAddRef() == v2.AsObjectNoAddRef())
            return true;

        tTJSVariantClosure& o1 = v1.AsObjectClosureNoAddRef();
        tTJSVariantClosure& o2 = v2.AsObjectClosureNoAddRef();

        // 関数どうしなら特別扱いで関数比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE)
            return v1.DiscernCompare(v2);

        // Arrayどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            // 長さが一致していなければ比較失敗
            tTJSVariant o1Count, o2Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            (void)o2.PropGet(0, TJS_N("count"), &countHint, &o2Count, NULL);
            if (!o1Count.DiscernCompare(o2Count))
                return false;
            // 全項目を順番に比較
            tjs_int count = o1Count;
            tTJSVariant o1Val, o2Val;
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &o1Val, NULL);
                (void)o2.PropGetByNum(TJS_IGNOREPROP, i, &o2Val, NULL);
                if (!equalStruct(o1Val, o2Val))
                    return false;
            }
            return true;
        }

        // Dictionaryどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            // キー一覧が一致してなければ比較失敗
            tTJSVariant k1, k2;
            _getKeys(&k1, v1);
            _getKeys(&k2, v2);
            if (!equalStruct(k1, k2))
            {
                return false;
            }
            // 全項目を順番に比較
            DictMemberCompareCaller* caller = new DictMemberCompareCaller(o2);
            tTJSVariantClosure closure(caller);
            tTJSVariant(o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL));
            bool result = caller->match;
            caller->Release();
            return result;
        }
    }

    return v1.DiscernCompare(v2);
}

//----------------------------------------------------------------------
// 構造体比較関数(数字の比較はゆるい)
bool ScriptsAdd::equalStructNumericLoose(tTJSVariant v1, tTJSVariant v2)
{
    // タイプがオブジェクトなら特殊判定
    if (v1.Type() == tvtObject && v2.Type() == tvtObject)
    {
        if (v1.AsObjectNoAddRef() == v2.AsObjectNoAddRef())
            return true;

        tTJSVariantClosure& o1 = v1.AsObjectClosureNoAddRef();
        tTJSVariantClosure& o2 = v2.AsObjectClosureNoAddRef();

        // 関数どうしなら特別扱いで関数比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE)
            return v1.DiscernCompare(v2);

        // Arrayどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            // 長さが一致していなければ比較失敗
            tTJSVariant o1Count, o2Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            (void)o2.PropGet(0, TJS_N("count"), &countHint, &o2Count, NULL);
            if (!o1Count.DiscernCompare(o2Count))
                return false;
            // 全項目を順番に比較
            tjs_int count = o1Count;
            tTJSVariant o1Val, o2Val;
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &o1Val, NULL);
                (void)o2.PropGetByNum(TJS_IGNOREPROP, i, &o2Val, NULL);
                if (!equalStructNumericLoose(o1Val, o2Val))
                    return false;
            }
            return true;
        }

        // Dictionaryどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            // 項目数が一致していなければ比較失敗
            tjs_int o1Count, o2Count;
            (void)o1.GetCount(&o1Count, NULL, NULL, NULL);
            (void)o2.GetCount(&o2Count, NULL, NULL, NULL);
            if (o1Count != o2Count)
                return false;
            // 全項目を順番に比較
            DictMemberCompareNumericLooseCaller* caller =
                new DictMemberCompareNumericLooseCaller(o2);
            tTJSVariantClosure closure(caller);
            tTJSVariant(o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL));
            bool result = caller->match;
            caller->Release();
            return result;
        }
    }

    // 数字の場合は
    if ((v1.Type() == tvtInteger || v1.Type() == tvtReal) &&
        (v2.Type() == tvtInteger || v2.Type() == tvtReal))
        return v1.NormalCompare(v2);

    return v1.DiscernCompare(v2);
}

//----------------------------------------------------------------------
// 全配列・辞書巡回
tjs_error ScriptsAdd::foreach (tTJSVariant* result,
                               tjs_int numparams,
                               tTJSVariant * *param,
                               iTJSDispatch2 * objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure& obj = param[0]->AsObjectClosureNoAddRef();
    tTJSVariantClosure& funcClosure = param[1]->AsObjectClosureNoAddRef();

    // 実行対象関数を選択
    // 無名関数なら this コンテキストで動作させる
    iTJSDispatch2* func = funcClosure.Object;
    iTJSDispatch2* functhis = funcClosure.ObjThis;
    if (functhis == 0)
    {
        functhis = objthis;
    }

    // 配列の場合
    if (obj.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
    {

        tTJSVariant key, value;
        tTJSVariant** paramList = new tTJSVariant*[numparams];
        paramList[0] = &key;
        paramList[1] = &value;
        for (tjs_int i = 2; i < numparams; i++)
            paramList[i] = param[i];

        tTJSVariant arrayCount;
        (void)obj.PropGet(0, TJS_N("count"), &countHint, &arrayCount, NULL);
        tjs_int count = arrayCount;

        tTJSVariant breakResult;
        for (tjs_int i = 0; i < count; i++)
        {
            key = i;
            breakResult.Clear();
            (void)obj.PropGetByNum(TJS_IGNOREPROP, i, &value, NULL);
            (void)func->FuncCall(0, NULL, NULL, &breakResult, numparams, paramList, functhis);
            if (breakResult.Type() != tvtVoid)
            {
                break;
            }
        }
        if (result)
        {
            *result = breakResult;
        }

        delete[] paramList;
    }
    else
    {

        tTJSVariant** paramList = new tTJSVariant*[numparams];
        for (tjs_int i = 2; i < numparams; i++)
            paramList[i] = param[i];

        DictIterateCaller* caller = new DictIterateCaller(func, functhis, paramList, numparams);
        tTJSVariantClosure closure(caller);
        obj.EnumMembers(TJS_IGNOREPROP, &closure, NULL);
        if (result)
        {
            *result = caller->breakResult;
        }
        caller->Release();

        delete[] paramList;
    }
    return TJS_S_OK;
}

/**
 * octet の MD5ハッシュ値の取得
 * @param octet 対象オクテット
 * @return ハッシュ値（32文字の16進数ハッシュ文字列（小文字））
 */
tjs_error ScriptsAdd::getMD5HashString(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    tTJSVariantOctet* octet = param[0]->AsOctetNoAddRef();

    md5_state_t st;
    md5_init(&st);
    md5_append(&st, octet->GetData(), (int)octet->GetLength());

    tjs_uint8 buffer[16];
    md5_finish(&st, buffer);

    tjs_char ret[32 + 1];
    const tjs_char* hex = TJS_N("0123456789abcdef");
    for (tjs_int i = 0; i < 16; i++)
    {
        ret[i * 2] = hex[(buffer[i] >> 4) & 0xF];
        ret[i * 2 + 1] = hex[(buffer[i]) & 0xF];
    }
    ret[32] = 0;
    if (result)
        *result = ttstr(ret);
    return TJS_S_OK;
}

//----------------------------------------------------------------------
// 辞書の要素を全cloneするCaller
class DictMemberCloneCaller : public tTJSDispatch
{
public:
    DictMemberCloneCaller(iTJSDispatch2* dict) : dict(dict){};
    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        tTJSVariant value = ScriptsAdd::clone(*param[2]);
        dict->PropSet(TJS_MEMBERENSURE | (tjs_int)*param[1], param[0]->GetString(), 0, &value,
                      dict);
        if (result)
            *result = true;
        return TJS_S_OK;
    }

protected:
    iTJSDispatch2* dict;
};

//----------------------------------------------------------------------
// 構造体比較関数
tTJSVariant ScriptsAdd::clone(tTJSVariant obj)
{
    // タイプがオブジェクトなら細かく判定
    if (obj.Type() == tvtObject)
    {

        tTJSVariantClosure& o1 = obj.AsObjectClosureNoAddRef();
        if (!o1.Object)
            return obj; // nullなら無視

        // Arrayの複製
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            iTJSDispatch2* array = TJSCreateArrayObject();
            tTJSVariant o1Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            tjs_int count = o1Count;
            tTJSVariant val;
            tTJSVariant* args[] = {&val};
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &val, NULL);
                val = ScriptsAdd::clone(val);
                static tjs_uint addHint = 0;
                (void)array->FuncCall(0, TJS_N("add"), &addHint, 0, 1, args, array);
            }
            tTJSVariant result(array, array);
            array->Release();
            return result;
        }

        // Dictionaryの複製
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            iTJSDispatch2* dict = TJSCreateDictionaryObject();
            DictMemberCloneCaller* caller = new DictMemberCloneCaller(dict);
            tTJSVariantClosure closure(caller);
            o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL);
            caller->Release();
            tTJSVariant result(dict, dict);
            dict->Release();
            return result;
        }

        // cloneメソッドの呼び出しに成功すればそれを返す
        tTJSVariant result;
        static tjs_uint cloneHint = 0;
        if (o1.FuncCall(0, TJS_N("clone"), &cloneHint, &result, 0, NULL, NULL) == TJS_S_TRUE)
        {
            return result;
        }
    }

    return obj;
}

//----------------------------------------------------------------------
// フラグ指定つきプロパティ操作
tjs_error ScriptsAdd::propSet(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 3)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();

    tjs_uint32 flag = (numparams > 3) ? (tjs_uint32)param[3]->operator tjs_int() : TJS_MEMBERENSURE;
    return ((param[1]->Type() != tvtInteger)
                ? Try_iTJSDispatch2_PropSet(clo.Object, flag, param[1]->GetString(),
                                            param[1]->GetHint(), param[2], clo.ObjThis)
                : Try_iTJSDispatch2_PropSetByNum(clo.Object, flag, param[1]->operator tjs_int(),
                                                 param[2], clo.ObjThis));
}
tjs_error ScriptsAdd::propGet(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();

    tjs_uint32 flag =
        (numparams > 2) ? (tjs_uint32)param[2]->operator tjs_int() : TJS_MEMBERMUSTEXIST;
    return ((param[1]->Type() != tvtInteger)
                ? Try_iTJSDispatch2_PropGet(clo.Object, flag, param[1]->GetString(),
                                            param[1]->GetHint(), result, clo.ObjThis)
                : Try_iTJSDispatch2_PropGetByNum(clo.Object, flag, param[1]->operator tjs_int(),
                                                 result, clo.ObjThis));
}

//----------------------------------------------------------------------
// (const)つき辞書／配列を安全に評価
tjs_error ScriptsAdd::safeEvalStorage(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr name = *param[0];

    ttstr modestr;
    if (numparams >= 2 && param[1]->Type() != tvtVoid)
        modestr = *param[1];

    iTJSDispatch2* context =
        numparams >= 3 && param[2]->Type() != tvtVoid ? param[2]->AsObjectNoAddRef() : NULL;

    ttstr shortname(TVPExtractStorageName(name));

    iTJSTextReadStream* stream = TVPCreateTextStreamForRead(name, modestr);
    ttstr buffer;
    try
    {
        stream->Read(buffer, 0);
    }
    catch (...)
    {
        stream->Destruct();
        throw;
    }
    stream->Destruct();

    /*
    ttstr content(TJS_N("(const)["));
    content += buffer;
    content += TJS_N("]");
    buffer = content;
     */
    tjs_int length = buffer.length();
    tjs_char* top = buffer.AppendBuffer(8 + 1);                 // [MEMO] "(const)[]".length == 9
    memmove(top + 8, top, sizeof(tjs_char) * length);           // xxxxxxxx<buffer>x
    memcpy(top, TJS_N("(const)["), sizeof(tjs_char) * 8);       // (const)[<buffer>x
    memcpy(top + 8 + length, TJS_N("]"), sizeof(tjs_char) * 1); // (const)[<buffer>]
    buffer.FixLen();
    // TVPAddLog(buffer);

    tTJSVariant temp;
    TVPExecuteExpression(buffer, shortname, 0, context, &temp);
    if (result)
    {
        tTJSVariantClosure clo;
        clo = temp.AsObjectClosureNoAddRef();
        if (clo.Object)
        {
            clo.PropGetByNum(TJS_IGNOREPROP, 0, result, NULL);
        }
    }

    return TJS_S_OK;
}
//----------------------------------------------------------------------
// あいまい文字列検索（bitapアルゴリズムによる）
tjs_error ScriptsAdd::stringFuzzySearch(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis)
{
    if (numparams < 3)
        return TJS_E_BADPARAMCOUNT;

    ttstr text(*param[0]);
    ttstr pattern(*param[1]);
    tjs_int const maxign = *param[2];
    tjs_int const chbits = (numparams > 3 && param[3]->Type() != tvtVoid) ? (int)(*param[3]) : 7;

    tjs_int const plen = pattern.length();
    if (plen >= 64 || maxign < 0 || chbits <= 0 || chbits > 16)
        return TJS_E_INVALIDPARAM;

    tjs_int index = 0;
    if (plen < 32)
    {
        index = bitap_fuzzy_bitwise_search<tjs_char, tjs_uint32>(
            text.c_str(), text.length(), pattern.c_str(), plen, maxign, chbits);
    }
    else
    {
        index = bitap_fuzzy_bitwise_search<tjs_char, tjs_uint64>(
            text.c_str(), text.length(), pattern.c_str(), plen, maxign, chbits);
    }
    if (result)
        *result = index;
    return TJS_S_OK;
}
//----------------------------------------------------------------------
// データパック読み込み（PackinOne.dll 互換）
// Scripts.loadDataPack(src[, typecheck])
// 支持三种内容：
//   1) "TJS/ns0" PackinOne 数据包（游戏 UI 定义 *.pbd 等）
//   2) "KBAD" 二进制序列化（Array/Dictionary.loadStruct 格式）
//   3) 文本 TJS 表达式（"(const) %[...]"，引擎书签文件格式）
tjs_error ScriptsAdd::loadDataPack(tTJSVariant* result,
                                   tjs_int numparams,
                                   tTJSVariant** param,
                                   iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

#ifdef __ANDROID__
    if (param[0]->Type() == tvtString)
        TVPAddLog(ttstr(TJS_N("[diag] native loadDataPack: ")) + ttstr(*param[0]));
#endif

    std::vector<tjs_uint8> raw;
    ttstr name;
    ttstr mode;
    ttstr outerIv;

    // param[1] 兼容两种形态：字符串 = 存储读取 mode；
    // 对象 = 选项（识别 outeriv 属性，用于 PackinOne crypt==1 密钥派生，
    // 与 AetherKiri Scripts.loadDataPack(path, {outeriv:...}) 签名对齐）
    if (numparams >= 2 && param[1]->Type() == tvtObject)
    {
        tTJSVariant value;
        tTJSVariantClosure closure = param[1]->AsObjectClosureNoAddRef();
        if (closure.Object &&
            TJS_SUCCEEDED(closure.PropGet(TJS_IGNOREPROP, TJS_N("outeriv"),
                                          NULL, &value, NULL)) &&
            value.Type() == tvtString)
        {
            outerIv = value;
        }
    }

    if (param[0]->Type() == tvtOctet)
    {
        // 内存数据（octet）
        tTJSVariantOctet* oct = param[0]->AsOctetNoAddRef();
        if (oct && oct->GetLength() > 0)
            raw.assign(oct->GetData(), oct->GetData() + oct->GetLength());
    }
    else
    {
        name = *param[0];
        if (numparams >= 2 && param[1]->Type() == tvtString)
            mode = *param[1];
        tTJSBinaryStream* bs = TVPCreateBinaryStreamForRead(name, mode);
        if (!bs)
            return TJS_E_INVALIDPARAM;
        try
        {
            tjs_uint64 sz = bs->GetSize();
            if (sz > 0 && sz < 64 * 1024 * 1024)
            {
                raw.resize((size_t)sz);
                bs->ReadBuffer(raw.data(), (tjs_uint)sz);
            }
        }
        catch (...)
        {
            delete bs;
            throw;
        }
        delete bs;
    }

    if (raw.empty())
        return TJS_E_INVALIDPARAM;

    size_t imagePrefix = 0;
    if (const size_t offset =
            tvp_datapack_image::LeadingImageEnd(raw.data(), raw.size());
        offset > 0 && offset < raw.size())
        imagePrefix = offset;
    const tjs_uint8* pack = raw.data() + imagePrefix;
    const size_t packSize = raw.size() - imagePrefix;

    // 1) PackinOne "TJS/ns0" / "TJS\\ns0"
    if (packSize >= 8 && pack[0] == 'T' && pack[1] == 'J' && pack[2] == 'S' &&
        (pack[3] == '/' || pack[3] == '\\'))
    {
#ifdef __ANDROID__
        TVPAddLog(ttstr(TJS_N("[diag] loadDataPack packone: ")) + name +
                  ttstr(TJS_N(" size=")) + ttstr((int)raw.size()) +
                  ttstr(TJS_N(" tjschar=")) + ttstr((int)sizeof(tjs_char)));
        try
        {
            ttstr safe(name);
            safe.Replace(TJS_N("/"), TJS_N("_"));
            ttstr out = TVPNativeLogLocation + ttstr(TJS_N("packok_")) + safe;
            FILE* fp = fopen(out.AsStdString().c_str(), "wb");
            if (fp)
            {
                fwrite(raw.data(), 1, raw.size(), fp);
                fclose(fp);
            }
        }
        catch (...)
        {
        }
#endif
        if (pack[3] == '\\')
            TVPThrowExceptionMessage(TJS_N("datapack big-endian not supported"));
        try
        {
            tTJSVariant root =
                packone::ParsePack(pack, packSize,
                                   outerIv.IsEmpty() ? NULL : &outerIv);
            if (result)
                *result = root;
            return TJS_S_OK;
        }
        catch (...)
        {
#ifdef __ANDROID__
            // 诊断：解析失败的包 dump 到 savedata 供离线分析
            try
            {
                ttstr safe(name);
                safe.Replace(TJS_N("/"), TJS_N("_"));
                ttstr out = TVPNativeLogLocation + ttstr(TJS_N("packdump_")) + safe;
                FILE* fp = fopen(out.AsStdString().c_str(), "wb");
                if (fp)
                {
                    fwrite(raw.data(), 1, raw.size(), fp);
                    fclose(fp);
                }
            }
            catch (...)
            {
            }
#endif
            throw;
        }
    }

    // 2) "KBAD100" 二进制序列化（Array/Dictionary.loadStruct 同格式；
    //    补丁以 loadStruct 链路兜底，此处保证原生路径同样可用）
    if (packSize >= 8 && tTJSBinarySerializer::IsBinary(pack))
    {
        tTVPMemoryStream ms(pack, (tjs_uint)packSize);
        ms.Seek(tTJSBinarySerializer::HEADER_LENGTH, TJS_BS_SEEK_SET);
        tTJSBinarySerializer binload;
        tTJSVariant* var = binload.Read(&ms);
        if (var)
        {
            if (result)
                *result = *var;
            delete var;
            return TJS_S_OK;
        }
        return TJS_E_INVALIDPARAM;
    }

    // 3) 文本 TJS 表达式（"(const) %[...]"）
    {
        ttstr content;
        if (packSize >= 2 && pack[0] == 0xFF && pack[1] == 0xFE)
        {
            // UTF-16LE（引擎书签文件格式）→ 宿主窄字符
            const tjs_wchar* ws = (const tjs_wchar*)(pack + 2);
            size_t wc = (packSize - 2) / 2;
            tjs_int64 bl = TVPWideCharToUtf8String(ws, NULL, wc);
            if (bl < 0)
                bl = 0;
            std::vector<char> tmp((size_t)bl + 1);
            TVPWideCharToUtf8String(ws, tmp.data(), wc);
            tmp[(size_t)bl] = 0;
            content = ttstr(tmp.data());
        }
        else
        {
            std::string s((const char*)pack, packSize);
            content = ttstr(s.c_str());
        }

        tTJSVariant val;
        TVPExecuteExpression(content, &val);
        if (result)
            *result = val;
        return TJS_S_OK;
    }
}
//----------------------------------------------------------------------
// Scripts.saveDataPack(dst, data[, info[, thumb]])
// 写出 "[thumbnail][TJS/ns0 pack]"；thumb 为 Octet 或旧存档文件名。
// 返回 void，与 KiriKiri2 行为一致（游戏 saveOctet 兜底逻辑依赖此语义）。
tjs_error ScriptsAdd::saveDataPack(tTJSVariant* result,
                                   tjs_int numparams,
                                   tTJSVariant** param,
                                   iTJSDispatch2* objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;

    ttstr name(*param[0]);
    const tTJSVariant& data = *param[1];

    std::vector<tjs_uint8> thumbnail;
    if (numparams >= 4 && param[3])
    {
        if (param[3]->Type() == tvtOctet)
        {
            const tTJSVariantOctet* oct = param[3]->AsOctetNoAddRef();
            if (oct && oct->GetLength() > 0)
                thumbnail.assign(oct->GetData(),
                                 oct->GetData() + oct->GetLength());
        }
        else if (param[3]->Type() == tvtString)
        {
            const ttstr oldName(*param[3]);
            if (!oldName.IsEmpty())
            {
                tTJSBinaryStream* in =
                    TVPCreateBinaryStreamForRead(oldName, ttstr());
                if (in)
                {
                    try
                    {
                        const tjs_uint64 sz = in->GetSize();
                        if (sz >= 16 && sz < 64 * 1024 * 1024)
                        {
                            std::vector<tjs_uint8> raw((size_t)sz);
                            const tjs_uint rd =
                                in->Read(raw.data(), (tjs_uint)sz);
                            raw.resize(rd);
                            const size_t end =
                                tvp_datapack_image::LeadingImageEnd(
                                    raw.data(), raw.size());
                            if (end > 0 && end < raw.size())
                                thumbnail.assign(raw.begin(), raw.begin() + end);
                        }
                    }
                    catch (...)
                    {
                    }
                    delete in;
                }
            }
        }
    }

    std::vector<tjs_uint8> buf = packone::WritePack(data);

    tTJSBinaryStream* bs = TVPCreateBinaryStreamForWrite(name, ttstr());
    if (!bs)
        return TJS_E_INVALIDPARAM;
    try
    {
        if (!thumbnail.empty())
            bs->WriteBuffer(thumbnail.data(), (tjs_uint)thumbnail.size());
        bs->WriteBuffer(buf.data(), (tjs_uint)buf.size());
    }
    catch (...)
    {
        delete bs;
        throw;
    }
    delete bs;

    if (result)
        result->Clear();
    return TJS_S_OK;
}
//----------------------------------------------------------------------
// Scripts.makeDataPackDigest(name, tick[, mask])
// 存档种子生成（FNV-1a 稳定散列，仅要求同输入同输出）。
tjs_error ScriptsAdd::makeDataPackDigest(tTJSVariant* result,
                                         tjs_int numparams,
                                         tTJSVariant** param,
                                         iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    tjs_uint32 h = 2166136261u;
    ttstr name(*param[0]);
    const tjs_char* p = name.c_str();
    while (*p)
    {
        h ^= (tjs_uint32)(*p++);
        h *= 16777619u;
    }
    for (int i = 1; i < numparams && i <= 2; i++)
    {
        if (param[i]->Type() != tvtVoid)
        {
            tjs_uint64 v = (tjs_uint64)(tTVInteger)*param[i];
            for (int b = 0; b < 8; b++)
            {
                h ^= (tjs_uint32)((v >> (b * 8)) & 0xff);
                h *= 16777619u;
            }
        }
    }
    if (result)
        *result = (tjs_int32)h;
    return TJS_S_OK;
}
static tjs_error CompatSaveDataPackCallback(tTJSVariant* result,
                                            tjs_int numparams,
                                            tTJSVariant** param,
                                            iTJSDispatch2* objthis)
{
    return ScriptsAdd::saveDataPack(result, numparams, param, objthis);
}

static void ReinstallNativeSaveDataPack()
{
    try
    {
        tTJSVariant scriptsVal;
        TVPExecuteExpression(TJS_N("Scripts"), &scriptsVal);
        iTJSDispatch2* scripts = scriptsVal.AsObjectNoAddRef();
        if (!scripts)
            return;
        iTJSDispatch2* dispatch =
            TJSCreateNativeClassMethod(&CompatSaveDataPackCallback);
        if (!dispatch)
            return;
        tTJSVariant value(dispatch, dispatch);
        scripts->PropSet(TJS_MEMBERENSURE, TJS_N("saveDataPack"), nullptr,
                         &value, scripts);
        dispatch->Release();
    }
    catch (...)
    {
    }
}

//----------------------------------------------------------------------
// Scripts.makeDataPackThumb(layer, ext, quality, component)
// 把图层主图编码成 JPEG/PNG 字节（Octet）；"kdt" 或无图层返回 void。
tjs_error ScriptsAdd::makeDataPackThumb(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis)
{
    // 游戏的 AfterInit.tjs 会用仅写 KBAD 的保存包装覆盖 saveDataPack；
    // 在首次请求缩略图时恢复原生实现，使本次及后续存档带上前置缩略图。
    ReinstallNativeSaveDataPack();
    if (result)
        result->Clear();
    if (numparams < 2 || !param[0] || param[0]->Type() != tvtObject)
        return TJS_S_OK;

    ttstr ext;
    if (param[1] && param[1]->Type() != tvtVoid)
        ext = *param[1];
    ext = ext.AsLowerCase();
    if (ext == TJS_N("kdt") || ext == TJS_N(".kdt"))
        return TJS_S_OK;
    const bool jpeg = ext != TJS_N("png") && ext != TJS_N(".png");

    tjs_int quality = 75;
    if (numparams >= 3 && param[2] && param[2]->Type() != tvtVoid)
        quality = static_cast<tjs_int>(param[2]->AsInteger());
    quality = quality < 1 ? 1 : (quality > 100 ? 100 : quality);

    tTJSNI_Layer* layer = nullptr;
    try
    {
        layer = tTJSNI_Layer::FromVariant(*param[0]);
    }
    catch (...)
    {
        layer = nullptr;
    }
    tTVPBaseTexture* image = layer ? layer->GetMainImage() : nullptr;
    if (!image || !image->Is32BPP() ||
        image->GetWidth() == 0 || image->GetHeight() == 0)
        return TJS_S_OK;

    iTJSDispatch2* meta = TJSCreateDictionaryObject();
    if (!meta)
        return TJS_S_OK;
    try
    {
        tTVPMemoryStream out;
        if (jpeg)
        {
            std::string mode = "jpg" + std::to_string(quality);
            TVPSaveAsJPG(nullptr, &out, image, ttstr(mode.c_str()), meta);
        }
        else
        {
            TVPSaveAsPNG(nullptr, &out, image, TJS_N("png"), meta);
        }
        if (out.GetSize() > 0 && out.GetInternalBuffer())
        {
            if (result)
                *result = tTJSVariant(
                    reinterpret_cast<const tjs_uint8*>(out.GetInternalBuffer()),
                    static_cast<tjs_uint>(out.GetSize()));
        }
    }
    catch (...)
    {
        if (result)
            result->Clear();
    }
    meta->Release();
    return TJS_S_OK;
}

namespace
{
// TBPS（Tagged Binary Packed String，PackinOne.dll / tjsDataPack.dll）：
// 将 3 字节打包为 2 个 UTF-16 码位（每码位携带 12 bit 负载），并用高位基址区分
// 字符串（0x7000/0x8000/0x3e00/0x3f00）与字节串（0xb000/0xc000/0xae00/0xaf00）；
// 空值/空串/空字节串使用 U+2F00/U+2F02/U+2F03；int64/double 使用首字 0x3A00/0x3C00。
constexpr tjs_wchar kTbpsVoid = 0x2F00;
constexpr tjs_wchar kTbpsEmptyString = 0x2F02;
constexpr tjs_wchar kTbpsEmptyOctet = 0x2F03;
constexpr tjs_wchar kTbpsStrBase[4] = {0x7000, 0x8000, 0x3E00, 0x3F00};
constexpr tjs_wchar kTbpsOctBase[4] = {0xB000, 0xC000, 0xAE00, 0xAF00};

std::vector<tjs_wchar> TbpsEncodeBytes(const tjs_uint8* data,
                                       size_t len,
                                       const tjs_wchar base[4],
                                       tjs_wchar firstOrMask = 0)
{
    std::vector<tjs_wchar> out;
    out.reserve((len * 2) / 3 + 2);
    size_t i = 0;
    while (i + 3 <= len)
    {
        const tjs_uint8 b0 = data[i];
        const tjs_uint8 b1 = data[i + 1];
        const tjs_uint8 b2 = data[i + 2];
        out.push_back(static_cast<tjs_wchar>(base[0] | b0 | ((b1 & 0xF0u) << 4)));
        out.push_back(static_cast<tjs_wchar>(base[1] | b2 | ((b1 & 0x0Fu) << 8)));
        i += 3;
    }
    const size_t rem = len - i;
    if (rem == 2)
    {
        out.push_back(static_cast<tjs_wchar>(base[2] | data[i]));
        out.push_back(static_cast<tjs_wchar>(base[3] | data[i + 1]));
    }
    else if (rem == 1)
    {
        out.push_back(static_cast<tjs_wchar>(base[3] | data[i]));
    }
    if (firstOrMask != 0 && !out.empty())
        out[0] = static_cast<tjs_wchar>((out[0] & 0x00FFu) | firstOrMask);
    return out;
}

bool TbpsDecodeBytes(const std::vector<tjs_wchar>& words,
                     const tjs_wchar base[4],
                     std::vector<tjs_uint8>& out)
{
    out.clear();
    size_t i = 0;
    const size_t n = words.size();
    while (i < n)
    {
        const tjs_wchar w0 = words[i];
        if ((w0 & 0xF000u) == base[0])
        {
            if (i + 1 >= n)
                return false;
            const tjs_wchar w1 = words[i + 1];
            if ((w1 & 0xF000u) != base[1])
                return false;
            const tjs_uint8 b0 = static_cast<tjs_uint8>(w0 & 0xFFu);
            const tjs_uint8 b1 =
                static_cast<tjs_uint8>(((w0 >> 4) & 0xF0u) | ((w1 >> 8) & 0x0Fu));
            const tjs_uint8 b2 = static_cast<tjs_uint8>(w1 & 0xFFu);
            out.push_back(b0);
            out.push_back(b1);
            out.push_back(b2);
            i += 2;
        }
        else if ((w0 & 0xFF00u) == base[2])
        {
            if (i + 1 >= n)
                return false;
            const tjs_wchar w1 = words[i + 1];
            if ((w1 & 0xFF00u) != base[3])
                return false;
            out.push_back(static_cast<tjs_uint8>(w0 & 0xFFu));
            out.push_back(static_cast<tjs_uint8>(w1 & 0xFFu));
            i += 2;
        }
        else if ((w0 & 0xFF00u) == base[3])
        {
            out.push_back(static_cast<tjs_uint8>(w0 & 0xFFu));
            ++i;
        }
        else
        {
            return false;
        }
    }
    return true;
}

ttstr WideVecToTtstr(const std::vector<tjs_wchar>& wide)
{
    if (wide.empty())
        return ttstr();
    std::vector<tjs_wchar> nul = wide;
    nul.push_back(0);
    tjs_int64 len = TVPWideCharToUtf8String(nul.data(), nullptr);
    if (len <= 0)
        return ttstr();
    std::string utf8(static_cast<size_t>(len), '\0');
    TVPWideCharToUtf8String(nul.data(), utf8.data());
    return ttstr(utf8.c_str());
}

std::vector<tjs_wchar> TtstrToWideVec(const ttstr& s)
{
    std::vector<tjs_wchar> out;
    if (s.IsEmpty())
        return out;
    tjs_int64 len = TVPUtf8ToWideCharString(s.c_str(), nullptr);
    if (len <= 0)
        return out;
    out.resize(static_cast<size_t>(len));
    TVPUtf8ToWideCharString(s.c_str(), out.data());
    return out;
}
} // namespace

tjs_error ScriptsAdd::encodeTBPS(tTJSVariant* result,
                                 tjs_int numparams,
                                 tTJSVariant** param,
                                 iTJSDispatch2*)
{
    if (numparams < 1 || !param[0])
        return TJS_E_BADPARAMCOUNT;
    const bool allowVoid = numparams >= 2 && param[1] && param[1]->operator bool();
    const tTJSVariant& v = *param[0];
    std::vector<tjs_wchar> encoded;

    switch (v.Type())
    {
        case tvtVoid:
            if (!allowVoid)
            {
                if (result)
                    result->Clear();
                return TJS_S_OK;
            }
            encoded.push_back(kTbpsVoid);
            break;

        case tvtString:
        {
            ttstr s(v);
            if (s.IsEmpty())
            {
                encoded.push_back(kTbpsEmptyString);
            }
            else
            {
                const std::string utf8 = s.AsStdString();
                encoded = TbpsEncodeBytes(
                    reinterpret_cast<const tjs_uint8*>(utf8.data()),
                    utf8.size(), kTbpsStrBase);
            }
            break;
        }

        case tvtOctet:
        {
            tTJSVariantOctet* oct = v.AsOctetNoAddRef();
            if (!oct || oct->GetLength() == 0)
            {
                encoded.push_back(kTbpsEmptyOctet);
            }
            else
            {
                encoded = TbpsEncodeBytes(oct->GetData(), oct->GetLength(),
                                          kTbpsOctBase);
            }
            break;
        }

        case tvtInteger:
        {
            const tjs_int64 iv = v.AsInteger();
            tjs_uint8 raw[9];
            raw[0] = static_cast<tjs_uint8>(iv & 0xFF);
            raw[1] = 0;
            for (int k = 0; k < 7; ++k)
                raw[2 + k] = static_cast<tjs_uint8>((static_cast<tjs_uint64>(iv) >> (8 * (k + 1))) & 0xFFu);
            encoded = TbpsEncodeBytes(raw, sizeof(raw), kTbpsStrBase, 0x3A00);
            break;
        }

        case tvtReal:
        {
            const tjs_real rv = v.AsReal();
            tjs_uint64 bits = 0;
            static_assert(sizeof(rv) == sizeof(bits), "double size mismatch");
            std::memcpy(&bits, &rv, sizeof(bits));
            tjs_uint8 raw[9];
            raw[0] = static_cast<tjs_uint8>(bits & 0xFFu);
            raw[1] = 0;
            for (int k = 0; k < 7; ++k)
                raw[2 + k] = static_cast<tjs_uint8>((bits >> (8 * (k + 1))) & 0xFFu);
            encoded = TbpsEncodeBytes(raw, sizeof(raw), kTbpsStrBase, 0x3C00);
            break;
        }

        default:
            if (result)
                result->Clear();
            return TJS_S_OK;
    }

    if (result)
        *result = WideVecToTtstr(encoded);
    return TJS_S_OK;
}

tjs_error ScriptsAdd::decodeTBPS(tTJSVariant* result,
                                 tjs_int numparams,
                                 tTJSVariant** param,
                                 iTJSDispatch2*)
{
    if (result)
        result->Clear();
    if (numparams < 1 || !param[0] || param[0]->Type() != tvtString)
        return TJS_S_OK;

    const std::vector<tjs_wchar> wide = TtstrToWideVec(ttstr(*param[0]));
    if (wide.empty())
        return TJS_S_OK;

    const tjs_wchar head = wide[0];
    if (head == kTbpsVoid)
    {
        if (result)
            result->Clear();
        return TJS_S_OK;
    }
    if (head == kTbpsEmptyString)
    {
        if (result)
            *result = ttstr(TJS_N(""));
        return TJS_S_OK;
    }
    if (head == kTbpsEmptyOctet)
    {
        if (result)
            *result = tTJSVariant(static_cast<const tjs_uint8*>(nullptr), 0);
        return TJS_S_OK;
    }

    const tjs_uint16 hi = static_cast<tjs_uint16>(head & 0xFF00u);
    if (hi == 0x3A00u || hi == 0x3C00u)
    {
        std::vector<tjs_wchar> restored = wide;
        restored[0] = static_cast<tjs_wchar>((restored[0] & 0x00FFu) | kTbpsStrBase[0]);
        std::vector<tjs_uint8> bytes;
        if (!TbpsDecodeBytes(restored, kTbpsStrBase, bytes) || bytes.size() < 9)
            return TJS_S_OK;
        tjs_uint64 bits = static_cast<tjs_uint64>(bytes[0]);
        for (int k = 0; k < 7; ++k)
            bits |= static_cast<tjs_uint64>(bytes[2 + k]) << (8 * (k + 1));
        if (hi == 0x3A00u)
        {
            if (result)
                *result = static_cast<tjs_int64>(bits);
        }
        else
        {
            tjs_real rv = 0.0;
            std::memcpy(&rv, &bits, sizeof(rv));
            if (result)
                *result = rv;
        }
        return TJS_S_OK;
    }

    const tjs_uint16 topNibble = static_cast<tjs_uint16>(head & 0xF000u);
    if (topNibble == kTbpsOctBase[0] || hi == kTbpsOctBase[2] || hi == kTbpsOctBase[3])
    {
        std::vector<tjs_uint8> bytes;
        if (TbpsDecodeBytes(wide, kTbpsOctBase, bytes) && result)
            *result = tTJSVariant(bytes.data(), static_cast<tjs_uint>(bytes.size()));
        return TJS_S_OK;
    }

    if (topNibble == kTbpsStrBase[0] || hi == kTbpsStrBase[2] || hi == kTbpsStrBase[3])
    {
        std::vector<tjs_uint8> bytes;
        if (TbpsDecodeBytes(wide, kTbpsStrBase, bytes) && result)
        {
            std::string utf8(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            *result = ttstr(utf8.c_str());
        }
        return TJS_S_OK;
    }

    return TJS_S_OK;
}
//----------------------------------------------------------------------
NCB_ATTACH_CLASS(ScriptsAdd, Scripts)
{
    RawCallback(TJS_N("getObjectKeys"), &ScriptsAdd::getKeys, TJS_STATICMEMBER);
    RawCallback(TJS_N("getObjectCount"), &ScriptsAdd::getCount, TJS_STATICMEMBER);
    NCB_METHOD(getObjectContext);
    NCB_METHOD(isNullContext);
    NCB_METHOD(equalStruct);
    NCB_METHOD(equalStructNumericLoose);
    RawCallback(TJS_N("foreach"), &ScriptsAdd::foreach, TJS_STATICMEMBER);
    RawCallback(TJS_N("getMD5HashString"), &ScriptsAdd::getMD5HashString, TJS_STATICMEMBER);
    NCB_METHOD(clone);

    RawCallback("propSet", &ScriptsAdd::propSet, TJS_STATICMEMBER);
    RawCallback("propGet", &ScriptsAdd::propGet, TJS_STATICMEMBER);
    Variant(TJS_N("pfMemberEnsure"), TJS_MEMBERENSURE);
    Variant(TJS_N("pfMemberMustExist"), TJS_MEMBERMUSTEXIST);
    Variant(TJS_N("pfIgnoreProp"), TJS_IGNOREPROP);
    Variant(TJS_N("pfHiddenMember"), TJS_HIDDENMEMBER);
    Variant(TJS_N("pfStaticMember"), TJS_STATICMEMBER);

    RawCallback(TJS_N("safeEvalStorage"), &ScriptsAdd::safeEvalStorage, TJS_STATICMEMBER);
    RawCallback(TJS_N("stringFuzzySearch"), &ScriptsAdd::stringFuzzySearch, TJS_STATICMEMBER);
    RawCallback(TJS_N("loadDataPack"), &ScriptsAdd::loadDataPack, TJS_STATICMEMBER);
    RawCallback(TJS_N("saveDataPack"), &ScriptsAdd::saveDataPack, TJS_STATICMEMBER);
    RawCallback(TJS_N("makeDataPackDigest"), &ScriptsAdd::makeDataPackDigest, TJS_STATICMEMBER);
    RawCallback(TJS_N("makeDataPackThumb"), &ScriptsAdd::makeDataPackThumb, TJS_STATICMEMBER);
    RawCallback(TJS_N("encodeTBPS"), &ScriptsAdd::encodeTBPS, TJS_STATICMEMBER);
    RawCallback(TJS_N("decodeTBPS"), &ScriptsAdd::decodeTBPS, TJS_STATICMEMBER);
};

NCB_ATTACH_FUNCTION(rehash, Scripts, TJSDoRehash);
