#include "tjsCommHead.h"
#include "tjsNativeStorages.h"

#include "TVPStorage.h"
#include "TVPMsg.h"
#include "Platform.h"
#include "TextStream.h"
#include "PlatformFile.h" // TVPGetLocalFileListAt
#include "tjsArray.h"     // TJSCreateArrayObject / tTJSArrayNI
#include "CxdecBootstrap.h"
#include <string>

#include <functional>
#include <vector>

//---------------------------------------------------------------------------
// tTJSNC_Storages
//---------------------------------------------------------------------------
tjs_uint32 tTJSNC_Storages::ClassID = -1;
tTJSNC_Storages::tTJSNC_Storages()
  : inherited(TJS_N("Storages")){
        // registration of native members

        TJS_BEGIN_NATIVE_MEMBERS(Storages) TJS_DECL_EMPTY_FINALIZE_METHOD
            //----------------------------------------------------------------------

            //-- methods

            //----------------------------------------------------------------------
            TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ addAutoPath){
                if (numparams < 1) return TJS_E_BADPARAMCOUNT;

ttstr path = *param[0];

TVPAddAutoPath(path);

if (result)
    result->Clear();

return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ addAutoPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ removeAutoPath)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    TVPRemoveAutoPath(path);

    if (result)
        result->Clear();

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ removeAutoPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getFullPath)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPNormalizeStorageName(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ getFullPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getPlacedPath)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPGetPlacedPath(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ getPlacedPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ isExistentStorage)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = (tjs_int)TVPIsExistentStorage(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ isExistentStorage)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ isExistentStorageNoSearchNoNormalize)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    if (result)
        *result = (tjs_int)TVPIsExistentStorageNoSearchNoNormalize(*param[0]);
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ isExistentStorageNoSearchNoNormalize)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStorageExt)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPExtractStorageExt(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStorageExt)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStorageName)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPExtractStorageName(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStorageName)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ extractStoragePath)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPExtractStoragePath(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ extractStoragePath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ chopStorageExt)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    if (result)
        *result = TVPChopStorageExt(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ chopStorageExt)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ clearArchiveCache)
{
    TVPClearArchiveCache();
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ clearArchiveCache)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ setTextEncoding)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    else
    {
        tTJSVariant type = *param[0];
        if (type.Type() == tvtString)
        {
            TVPSetDefaultReadEncoding(type);
        }
    }
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ setTextEncoding)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ addAutoPathRecursive)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr path = *param[0];

    // 递归收集子目录与 *xp3/归档，并注册到 auto path
    std::function<void(const ttstr&)> recursiveAdd = [&](const ttstr& dir) {
        std::vector<ttstr> subdirs;
        std::vector<ttstr> archives;
        try
        {
            TVPGetLocalFileListAt(dir,
                                  [&](const ttstr& name, tTVPLocalFileInfo* info) {
                                      if (info->Mode & S_IFDIR)
                                          subdirs.push_back(name);
                                      else if (info->Mode & S_IFREG)
                                          archives.push_back(name);
                                  });
        }
        catch (...)
        {
            return;
        }
        // 目录本身加入 auto path（TVPAddAutoPath 要求以 '/'|'>' 结尾）
        try
        {
            TVPAddAutoPath(dir);
        }
        catch (...)
        {
        }
        for (const auto& a : archives)
        {
            ttstr lower = a;
            lower.ToLowerCase();
            bool isXp3 = lower.GetLen() >= 4 &&
                         TJS_strcmp(lower.c_str() + lower.GetLen() - 4, TJS_N(".xp3")) == 0;
            if (isXp3)
            {
                try
                {
                    TVPAddAutoPath(dir + a + TVPArchiveDelimiter);
                }
                catch (...)
                {
                }
            }
        }
        for (const auto& d : subdirs)
        {
            ttstr sub = dir + d;
            if (sub.GetLastChar() != TJS_N('/'))
                sub += TJS_N('/');
            recursiveAdd(sub);
        }
    };

    if (path.GetLastChar() != TJS_N('/'))
        path += TJS_N('/');
    recursiveAdd(path);

    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ addAutoPathRecursive)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ dirlist)
{
    // 标准 krkr 签名：
    //   dirlist(name, filename_mode=true, recursion=true, mask, dir_mode=false)
    // 返回 String 数组；recursion 时子目录文件带相对前缀。
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr name = *param[0];
    bool filenameMode = numparams >= 2 && param[1]->Type() != tvtVoid
                            ? param[1]->operator bool()
                            : true;
    bool recursion = numparams >= 3 && param[2]->Type() != tvtVoid
                         ? param[2]->operator bool()
                         : true;
    ttstr mask = numparams >= 4 && param[3]->Type() != tvtVoid ? ttstr(*param[3]) : ttstr();
    bool dirMode = numparams >= 5 && param[4]->Type() != tvtVoid
                       ? param[4]->operator bool()
                       : false;

    if (name.GetLastChar() != TJS_N('/'))
        name += TJS_N('/');

    // 简单通配符匹配（* ?）
    auto matchMask = [](const ttstr& fname, const ttstr& pat) -> bool {
        if (pat.IsEmpty())
            return true;
        const tjs_char* f = fname.c_str();
        const tjs_char* p = pat.c_str();
        // 支持 * 与 ? 的递归回溯匹配
        struct M
        {
            static bool go(const tjs_char* f, const tjs_char* p)
            {
                if (*p == TJS_N('\0'))
                    return *f == TJS_N('\0');
                if (*p == TJS_N('*'))
                {
                    while (*f)
                        if (go(f++, p + 1))
                            return true;
                    return go(f, p + 1);
                }
                if (*f == TJS_N('\0'))
                    return false;
                if (*p == TJS_N('?') || *p == *f)
                    return go(f + 1, p + 1);
                return false;
            }
        };
        return M::go(f, p);
    };

    iTJSDispatch2* array = TJSCreateArrayObject();
    tTJSArrayNI* ni;
    array->NativeInstanceSupport(TJS_NIS_GETINSTANCE, TJSGetArrayClassID(),
                                 (iTJSNativeInstance**)&ni);

    try
    {
        std::function<void(const ttstr&)> listDir = [&](const ttstr& dir) {
            std::vector<std::pair<ttstr, bool>> entries; // name, isDir
            try
            {
                TVPGetLocalFileListAt(dir,
                                      [&](const ttstr& nm, tTVPLocalFileInfo* info) {
                                          bool isDir = (info->Mode & S_IFDIR) != 0;
                                          entries.emplace_back(nm, isDir);
                                      });
            }
            catch (...)
            {
                return;
            }
            for (const auto& e : entries)
            {
                if (e.second)
                {
                    if (dirMode)
                    {
                        ttstr sub = filenameMode ? e.first : dir + e.first;
                        ni->Items.emplace_back(sub);
                    }
                    if (recursion)
                        listDir(dir + e.first + TJS_N('/'));
                }
                else if (matchMask(e.first, mask))
                {
                    ni->Items.emplace_back(filenameMode ? e.first : dir + e.first);
                }
            }
        };
        listDir(name);
        *result = tTJSVariant(array, array);
    }
    catch (...)
    {
        array->Release();
        throw;
    }
    array->Release();
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ dirlist)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ setDefaultPath)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    TVPSetDefaultStoragePath(*param[0]);
    if (result)
        result->Clear();
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ setDefaultPath)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ mountBRes)
{
    // bres:// resources live in the game executable and are already handled by
    // the built-in cxdec/Hxv4 layer. Report "not mounted" so scripts take their
    // documented fallback path.
    if (result)
        *result = (tjs_int)-1;
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ mountBRes)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ _cxdecPathHash)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    ttstr value = *param[0];
    tjs_uint8 hash[8] = {};
    CxdecBootstrap::HashPath(value.AsStdString(), hash);
    if (result)
        *result = tTJSVariant(hash, 8);
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ _cxdecPathHash)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ _cxdecFileHash)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    ttstr value = *param[0];
    tjs_uint8 hash[32] = {};
    CxdecBootstrap::HashFile(value.AsStdString(), hash);
    if (result)
        *result = tTJSVariant(hash, 32);
    return TJS_S_OK;
}
TJS_END_NATIVE_STATIC_METHOD_DECL(/*func. name*/ _cxdecFileHash)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(archiveUniqueKey){
    TJS_BEGIN_NATIVE_PROP_GETTER{
        static const tjs_uint8 key[8] = {0};
        *result = tTJSVariant(key, 8);
        return TJS_S_OK;
    }
    TJS_END_NATIVE_PROP_GETTER
    TJS_BEGIN_NATIVE_PROP_SETTER{
        return TJS_S_OK;
    }
    TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_STATIC_PROP_DECL(archiveUniqueKey)
//----------------------------------------------------------------------
TJS_END_NATIVE_MEMBERS
}
//---------------------------------------------------------------------------
tTJSNativeInstance* tTJSNC_Storages::CreateNativeInstance()
{
    // this class cannot create an instance
    TVPThrowExceptionMessage(TVPCannotCreateInstance);

    return NULL;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSearchCD
//---------------------------------------------------------------------------
ttstr TVPSearchCD(const ttstr& name)
{
    // search CD which has specified volume label name.
    // return drive letter ( such as 'A' or 'B' )
    // return empty string if not found.
    return ttstr();
}
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// CompoundStorageMedia : minimal Hxv4 bootstrap storage object.
// The real lookup is performed by the archive layer and the "arc://" media;
// this object only keeps the script-visible API alive.
//---------------------------------------------------------------------------
class tTJSNI_CompoundStorageMedia : public tTJSNativeInstance
{
public:
    tjs_int NextDomainId = 0;
    tjs_error Construct(tjs_int, tTJSVariant**, iTJSDispatch2*) override
    {
        return TJS_S_OK;
    }
    void Invalidate() override {}
};

class tTJSNC_CompoundStorageMedia : public tTJSNativeClass
{
public:
    tTJSNC_CompoundStorageMedia()
      : tTJSNativeClass(TJS_N("CompoundStorageMedia"))
    {
        TJS_BEGIN_NATIVE_MEMBERS(CompoundStorageMedia)
        TJS_DECL_EMPTY_FINALIZE_METHOD
        TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL(/*var.name*/ _this,
                                          /*var.type*/ tTJSNI_CompoundStorageMedia,
                                          /*TJS class name*/ CompoundStorageMedia)
        {
            return TJS_S_OK;
        }
        TJS_END_NATIVE_CONSTRUCTOR_DECL(/*TJS class name*/ CompoundStorageMedia)

        TJS_BEGIN_NATIVE_METHOD_DECL(pathHash)
        {
            if (numparams < 1)
                return TJS_E_BADPARAMCOUNT;
            ttstr value = *param[0];
            tjs_uint8 hash[8] = {};
            CxdecBootstrap::HashPath(value.AsStdString(), hash);
            if (result)
                *result = tTJSVariant(hash, 8);
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(pathHash)

        TJS_BEGIN_NATIVE_METHOD_DECL(fileHash)
        {
            if (numparams < 1)
                return TJS_E_BADPARAMCOUNT;
            ttstr value = *param[0];
            tjs_uint8 hash[32] = {};
            CxdecBootstrap::HashFile(value.AsStdString(), hash);
            if (result)
                *result = tTJSVariant(hash, 32);
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(fileHash)

        TJS_BEGIN_NATIVE_METHOD_DECL(mount)
        {
            // First mount returns domain id 0 (the bootstrap script treats 0
            // as the initial archive domain); subsequent mounts increment.
            TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                    /*var. type*/ tTJSNI_CompoundStorageMedia);
            if (result)
                *result = _this->NextDomainId++;
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(mount)

        TJS_BEGIN_NATIVE_METHOD_DECL(entryDomain)
        {
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(entryDomain)

        TJS_BEGIN_NATIVE_METHOD_DECL(assignDomain)
        {
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(assignDomain)

        TJS_BEGIN_NATIVE_METHOD_DECL(assignFiles)
        {
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(assignFiles)

        TJS_BEGIN_NATIVE_METHOD_DECL(clearDomain)
        {
            return TJS_S_OK;
        }
        TJS_END_NATIVE_METHOD_DECL(clearDomain)

        TJS_END_NATIVE_MEMBERS
    }
    static tjs_uint32 ClassID;
    tTJSNativeInstance* CreateNativeInstance() override
    {
        return new tTJSNI_CompoundStorageMedia();
    }
};
tjs_uint32 tTJSNC_CompoundStorageMedia::ClassID = (tjs_uint32)-1;

//---------------------------------------------------------------------------
// TVPCreateNativeClass_Storages
//---------------------------------------------------------------------------
tTJSNativeClass* TVPCreateNativeClass_Storages()
{
    tTJSNC_Storages* cls = new tTJSNC_Storages();

    // Nested Hxv4 bootstrap storage class: Storages.CompoundStorageMedia
    iTJSDispatch2* compound = new tTJSNC_CompoundStorageMedia();
    tTJSVariant compoundVal(compound);
    cls->PropSet(TJS_MEMBERENSURE | TJS_IGNOREPROP | TJS_STATICMEMBER,
                 TJS_N("CompoundStorageMedia"), nullptr, &compoundVal, cls);
    compound->Release();

    // setup some platform-specific members
    //----------------------------------------------------------------------

    //-- methods

    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ searchCD)
    {
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        if (result)
            *result = TVPSearchCD(*param[0]);

        return TJS_S_OK;
    }
    TJS_END_NATIVE_STATIC_METHOD_DECL_OUTER(/*object to register*/ cls,
                                            /*func. name*/ searchCD)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getLocalName)
    {
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        if (result)
        {
            ttstr str(TVPNormalizeStorageName(*param[0]));
            TVPGetLocalName(str);
            *result = str;
        }

        return TJS_S_OK;
    }
    TJS_END_NATIVE_STATIC_METHOD_DECL_OUTER(/*object to register*/ cls,
                                            /*func. name*/ getLocalName)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ selectFile)
    {
        if (numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        iTJSDispatch2* dsp = param[0]->AsObjectNoAddRef();

        bool res = TVPSelectFile(dsp);

        if (result)
            *result = (tjs_int)res;

        return TJS_S_OK;
    }
    TJS_END_NATIVE_STATIC_METHOD_DECL_OUTER(/*object to register*/ cls,
                                            /*func. name*/ selectFile)
    //----------------------------------------------------------------------

    return cls;
}
//---------------------------------------------------------------------------