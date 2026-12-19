// Test-side replacement for the reference core's TVPGetListAt helper.
//
// Reference tests declare and call:
//   extern void TVPGetListAt(const ttstr&, iTVPStorageLister*);
// This repository keeps the same gateway as the out-of-line member
// tTVPStorageMediaManager::GetListAt defined in
// cpp/core/archive/TVPStorage.cpp. Only that entry point is referenced here;
// the storage manager class body is never laid out or duplicated in test code.
#include "TVPStorage.h"

class tTVPStorageMediaManager
{
public:
    void GetListAt(const ttstr& name, iTVPStorageLister* lister);
};

extern tTVPStorageMediaManager TVPStorageMediaManager;

void TVPGetListAt(const ttstr& name, iTVPStorageLister* lister)
{
    TVPStorageMediaManager.GetListAt(name, lister);
}

#include "ncb_test_support.h"
#include "ncbind.hpp"

void krPluginTestAllRegistOnce()
{
    static bool indexed = false;
    if (!indexed) {
        ncbAutoRegister::AllRegist();
        indexed = true;
    }
}
