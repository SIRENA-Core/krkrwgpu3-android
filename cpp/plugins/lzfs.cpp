#include "tjsCommHead.h"
#include "ncbind/ncbind.hpp"
#include "TVPStorage.h"
#include "Platform.h"

#define NCB_MODULE_NAME TJS_N("lzfs.dll")

class LZFSMedia : public iTVPStorageMedia
{
public:
    LZFSMedia() : RefCount(1) {}

    void AddRef() override { RefCount++; }

    void Release() override
    {
        if (RefCount == 1)
            delete this;
        else
            RefCount--;
    }

    void GetName(ttstr& name) override { name = TJS_N("lzfs"); }
    void NormalizeDomainName(ttstr& name) override {}
    void NormalizePathName(ttstr& name) override {}
    bool CheckExistentStorage(const ttstr& name) override { return false; }
    tTJSBinaryStream* Open(const ttstr& name, tjs_uint32 flags) override { return nullptr; }
    void GetListAt(const ttstr& name, iTVPStorageLister* lister) override {}
    void GetLocallyAccessibleName(ttstr& name) override {}

protected:
    ~LZFSMedia() override = default;

private:
    tjs_uint RefCount;
};

static LZFSMedia* LzfsMedia = nullptr;

static void lzfs_init()
{
    if (!LzfsMedia)
    {
        LzfsMedia = new LZFSMedia();
        TVPRegisterStorageMedia(LzfsMedia);
    }
}

static void lzfs_done()
{
    if (LzfsMedia)
    {
        TVPUnregisterStorageMedia(LzfsMedia);
        LzfsMedia->Release();
        LzfsMedia = nullptr;
    }
}

NCB_PRE_REGIST_CALLBACK(lzfs_init);
NCB_POST_UNREGIST_CALLBACK(lzfs_done);
