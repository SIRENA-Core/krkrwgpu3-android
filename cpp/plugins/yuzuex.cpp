#include "tjsCommHead.h"
#include "ncbind/ncbind.hpp"
#include "TVPStorage.h"
#include "TVPPlugin.h"
#include "TVPMsg.h"

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("yuzuex.dll")

namespace
{

class tTVPProxyListCaller : public tTJSDispatch
{
public:
    tTVPProxyListCaller(const ttstr& dir, iTVPStorageLister* lister)
        : mDir(dir), mLister(lister)
    {
        mDir.ToLowerCase();
    }

    tjs_error TJS_INTF_METHOD FuncCall(tjs_uint32 flag, const tjs_char* membername,
                                       tjs_uint32* hint, tTJSVariant* result,
                                       tjs_int numparams, tTJSVariant** param,
                                       iTJSDispatch2* objthis) override
    {
        if (numparams > 1)
        {
            const tTVInteger flags = param[1]->AsInteger();
            if ((flags & TJS_HIDDENMEMBER) == 0)
            {
                const ttstr entryName(param[0]->GetString());
                if (TVPExtractStoragePath(entryName) == mDir)
                {
                    if (mLister != nullptr)
                    {
                        mLister->Add(TVPExtractStorageName(entryName));
                    }
                }
            }
        }
        if (result != nullptr)
        {
            *result = tTJSVariant(true);
        }
        return TJS_S_OK;
    }

private:
    ttstr mDir;
    iTVPStorageLister* mLister;
};

class tTVPProxyStorage : public tTVPStorageMedia
{
public:
    tTVPProxyStorage()
    {
        iTJSDispatch2* dict = TJSCreateDictionaryObject();
        if (dict != nullptr)
        {
            mMap = tTJSVariant(dict, dict);
            TVPRegisterGlobalObject(TJS_N("ProxyStorageMap"), dict);
            dict->Release();
        }
    }

    ~tTVPProxyStorage() override
    {
        TVPRemoveGlobalObject(TJS_N("ProxyStorageMap"));
        mMap.Clear();
    }

    void GetName(ttstr& name) override
    {
        name = TJS_N("proxy");
    }

    void Release() override { tTVPStorageMedia::Release(); }

    void NormalizeDomainName(ttstr& name) override
    {
    }

    void NormalizePathName(ttstr& name) override
    {
    }

    bool CheckExistentStorage(const ttstr& name) override
    {
        return Resolve(name, nullptr);
    }

    tTJSBinaryStream* Open(const ttstr& name, tjs_uint32 flags) override
    {
        ttstr resolved;
        if (!Resolve(name, &resolved))
        {
            TVPThrowExceptionMessage(TJS_N("cannot open proxyfile:%1"), name);
        }
        tTJSBinaryStream* stream = TVPCreateStream(resolved, flags);
        if (stream == nullptr)
        {
            TVPThrowExceptionMessage(TJS_N("cannot open proxyfile:%1"), name);
        }
        return stream;
    }

    void GetListAt(const ttstr& name, iTVPStorageLister* lister) override
    {
        iTJSDispatch2* dict = mMap.AsObjectNoAddRef();
        if (dict == nullptr)
        {
            return;
        }
        tTVPProxyListCaller* caller = new tTVPProxyListCaller(name, lister);
        tTJSVariantClosure closure(caller, nullptr);
        dict->EnumMembers(TJS_IGNOREPROP, &closure, dict);
        caller->Release();
    }

    void GetLocallyAccessibleName(ttstr& name) override
    {
        ttstr resolved;
        if (!Resolve(name, &resolved))
        {
            name.Clear();
            return;
        }
        try
        {
            name = resolved;
            TVPGetLocalName(name);
        }
        catch (...)
        {
            name.Clear();
        }
    }

private:
    bool Resolve(const ttstr& name, ttstr* out) const
    {
        iTJSDispatch2* dict = mMap.AsObjectNoAddRef();
        if (dict == nullptr)
        {
            return false;
        }
        ttstr key(name);
        key.ToLowerCase();
        tTJSVariant val;
        if (TJS_FAILED(dict->PropGet(0, key.c_str(), key.GetHint(), &val, dict)))
        {
            return false;
        }
        if (val.Type() != tvtString)
        {
            return false;
        }
        if (out != nullptr)
        {
            *out = ttstr(val.GetString());
        }
        return true;
    }

    tTJSVariant mMap;
};

static tTVPProxyStorage* gProxyStorage = nullptr;
static int gProxyRefCount = 0;

static void InitPlugin_ProxyFS()
{
    if (gProxyRefCount == 0 && gProxyStorage == nullptr)
    {
        gProxyStorage = new tTVPProxyStorage();
        TVPRegisterStorageMedia(gProxyStorage);
    }
    ++gProxyRefCount;
}

static void UninitPlugin_ProxyFS()
{
    if (gProxyRefCount > 0)
    {
        --gProxyRefCount;
        if (gProxyRefCount == 0 && gProxyStorage != nullptr)
        {
            TVPUnregisterStorageMedia(gProxyStorage);
            gProxyStorage->Release();
            gProxyStorage = nullptr;
        }
    }
}

} // namespace

NCB_PRE_REGIST_CALLBACK(InitPlugin_ProxyFS);
NCB_POST_UNREGIST_CALLBACK(UninitPlugin_ProxyFS);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("proxyfs.dll")

static void InitPlugin_ProxyFS_Alias() { InitPlugin_ProxyFS(); }
static void UninitPlugin_ProxyFS_Alias() { UninitPlugin_ProxyFS(); }
NCB_PRE_REGIST_CALLBACK(InitPlugin_ProxyFS_Alias);
NCB_POST_UNREGIST_CALLBACK(UninitPlugin_ProxyFS_Alias);
