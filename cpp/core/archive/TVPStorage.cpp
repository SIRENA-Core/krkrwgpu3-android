//---------------------------------------------------------------------------
/*
    TVP2 ( T Visual Presenter 2 )  A script authoring tool
    Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

    See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// Universal Storage System
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "TVPStorage.h"

#ifdef _KRKRWGPU3_ANDROID
#include <android/log.h>
#endif

#include "tjsUtils.h"
#include "TVPMsg.h"
#include "TVPDebug.h"
#include "TVPSystem.h"
#include "TVPEvent.h"
#include "Platform.h"
#include "PlatformFile.h"
#include "Random.h"
#include "XP3Archive.h"
#include "PlatformMutex.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

#define TVP_DEFAULT_ARCHIVE_CACHE_NUM 64
#define TVP_DEFAULT_AUTOPATH_CACHE_NUM 256

//---------------------------------------------------------------------------
// global variables
//---------------------------------------------------------------------------
// archive delimiter
// this changes '>' from '#' since 2.19 beta 14
tjs_char TVPArchiveDelimiter = '>';
//---------------------------------------------------------------------------
// base archive
//---------------------------------------------------------------------------
ttstr TVPNativeExeName;    
ttstr TVPNativeExeDir;     
ttstr TVPNativeProjectData;
ttstr TVPNativeProjectDir; 
ttstr TVPNativeDataPath;   
ttstr TVPProjectData;      
ttstr TVPProjectDir;       
ttstr TVPDataPath;         

//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// statics
//---------------------------------------------------------------------------
static ttstr TVPCurrentMedia; // current media ( ex. "http" "ftp" "file" )
static tTJSStaticCriticalSection TVPCreateStreamCS;
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPStorageMediaManager
//---------------------------------------------------------------------------
class tTVPStorageMediaManager
{
    class tMediaNameString : public tTJSString
    {
    public:
        bool operator==(const tMediaNameString& rhs) const
        {
            const tjs_char* l_p = c_str();
            const tjs_char* r_p = rhs.c_str();

            while (*l_p && *r_p)
            {
                if (*l_p == TJS_N(':'))
                    break;
                if (*r_p == TJS_N(':'))
                    break;
                if (*l_p != *r_p)
                    break;
                l_p++;
                r_p++;
            }
            if ((*l_p == TJS_N(':') || *l_p == 0) && (*r_p == TJS_N(':') || *r_p == 0))
                return true;
            return false;
        }
    };

    class tHashFunc
    {
    public:
        static tjs_uint32 Make(const tMediaNameString& key)
        {
            if (key.IsEmpty())
                return 0;
            const tjs_char* str = key.c_str();
            tjs_uint32 ret = 0;
            while (*str && *str != ':')
            {
                ret += *str;
                ret += (ret << 10);
                ret ^= (ret >> 6);
                str++;
            }
            ret += (ret << 3);
            ret ^= (ret >> 11);
            ret += (ret << 15);
            if (!ret)
                ret = (tjs_uint32)-1;
            return ret;
        }
    };

    class tMediaRecord
    {
    public:
        ttstr CurrentDomain;
        ttstr CurrentPath;
        tTJSRefHolder<iTVPStorageMedia> MediaIntf;
        tjs_int MediaNameLen;
        //		bool IsCaseSensitive;

        tMediaRecord(iTVPStorageMedia* media)
          : MediaIntf(media),
            CurrentDomain("."),
            CurrentPath("/")
        {
            ttstr name;
            media->GetName(name);
            MediaNameLen = name.GetLen();
            /*IsCaseSensitive = media->IsCaseSensitive();*/
        }

        const tjs_char* GetDomainAndPath(const ttstr& name)
        {
            return name.c_str() + MediaNameLen + 3;
            // 3 = strlen("://")
        }
    };

    typedef tTJSHashTable<tMediaNameString, tMediaRecord, tHashFunc, 16> tHashTable;

    tHashTable HashTable;

public:
    tTVPStorageMediaManager();
    ~tTVPStorageMediaManager();

private:
    static void ThrowUnsupportedMediaType(const ttstr& name);
    tMediaRecord* GetMediaRecord(const ttstr& name);

public:
    void Register(iTVPStorageMedia* media);
    void Unregister(iTVPStorageMedia* media);

    ttstr NormalizeStorageName(const ttstr& name,
                               ttstr* ret_media = NULL,
                               ttstr* ret_domain = NULL,
                               ttstr* ret_path = NULL);

    void SetCurrentDirectory(const ttstr& name);

    static ttstr ExtractMediaName(const ttstr& name);

    bool CheckExistentStorage(const ttstr& name);
    tTJSBinaryStream* Open(const ttstr& name, tjs_uint32 flags);
    void GetListAt(const ttstr& name, iTVPStorageLister* lister);
    ttstr GetLocallyAccessibleName(const ttstr& name);
} TVPStorageMediaManager;
//---------------------------------------------------------------------------
tTVPStorageMediaManager::tTVPStorageMediaManager()
{
    iTVPStorageMedia* filemedia = TVPCreateFileMedia();
    Register(filemedia);
    filemedia->Release();
}
//---------------------------------------------------------------------------
tTVPStorageMediaManager::~tTVPStorageMediaManager()
{
}
//---------------------------------------------------------------------------
void tTVPStorageMediaManager::ThrowUnsupportedMediaType(const ttstr& name)
{
    TVPThrowExceptionMessage(TVPUnsupportedMediaName, ExtractMediaName(name));
}
//---------------------------------------------------------------------------
tTVPStorageMediaManager::tMediaRecord* tTVPStorageMediaManager::GetMediaRecord(const ttstr& name)
{
    tMediaRecord* rec = HashTable.Find(*(tMediaNameString*)&name);
    if (!rec)
        ThrowUnsupportedMediaType(name);
    return rec;
}
//---------------------------------------------------------------------------
void tTVPStorageMediaManager::Register(iTVPStorageMedia* media)
{
    ttstr medianame;
    media->GetName(medianame);

    tMediaRecord* rec = HashTable.Find(*(tMediaNameString*)&medianame);
    if (rec)
        TVPThrowExceptionMessage(TVPMediaNameHadAlreadyBeenRegistered, medianame);

    tMediaRecord new_rec(media);

    HashTable.Add(*(tMediaNameString*)&medianame, new_rec);
}
//---------------------------------------------------------------------------
void tTVPStorageMediaManager::Unregister(iTVPStorageMedia* media)
{
    ttstr medianame;
    media->GetName(medianame);

    tMediaRecord* rec = HashTable.Find(*(tMediaNameString*)&medianame);
    if (!rec)
        TVPThrowExceptionMessage(TVPMediaNameIsNotRegistered, medianame);
    HashTable.Delete(*(tMediaNameString*)&medianame);
}
//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::NormalizeStorageName(const ttstr& name,
                                                    ttstr* ret_media,
                                                    ttstr* ret_domain,
                                                    ttstr* ret_path)
{
    // Normalize storage name.

    // storage name is basically in following form:
    // media://domain/path

    // media is sort of access method, like "file", "http" ...etc.
    // domain represents in which computer the data is.
    // path is where the data is in the computer.

    // empty check
    if (name.IsEmpty())
        return name; // empty name is empty name

    // pre-normalize
    const tjs_char* pca; //, *pcb, *pcc;
    tjs_char *pa, *pb, *pc;

    ttstr tmp(name);
    TVPPreNormalizeStorageName(tmp);

    // unify path delimiter
    pa = tmp.Independ();
    while (*pa)
    {
        if (*pa == TJS_N('\\'))
            *pa = TJS_N('/');
        pa++;
    }

    // save in-archive storage name and normalize it
    ttstr inarchive_name;
    bool inarc_name_found = false;
    pca = tmp.c_str();
    pa = const_cast<tjs_char*>(TJS_strchr(pca, TVPArchiveDelimiter));
    if (pa)
    {
        inarchive_name = ttstr(pa + 1);
        tTVPArchive::NormalizeInArchiveStorageName(inarchive_name);
        inarc_name_found = true;
        tmp = ttstr(pca, (int)(pa - pca));
    }
    if (tmp.IsEmpty())
        TVPThrowExceptionMessage(TVPInvalidPathName, name);

    // split the name into media, domain, path
    // (and guess what component is omitted)
    ttstr media, domain, path;

    // - find media name
    //   media name is: /^[A-Za-z]+:/
    pa = pb = tmp.Independ();
    while (*pa)
    {
        if (!((*pa >= TJS_N('A') && *pa <= TJS_N('Z')) || (*pa >= TJS_N('a') && *pa <= TJS_N('z'))))
            break;
        pa++;
    }

    if (*pa == TJS_N(':'))
    {
        // media name found
        media = ttstr(pb, (int)(pa - pb));
        pa++;
    }
    else
    {
        pa = pb;
    }

    // - find domain name
    // at this place, pa may point one of following:
    //  ///path        (domain is omitted)
    //  //domain/path  (none is omitted)
    //  /path          (domain is omitted)
    //  relative-path  (domain and current path are omitted)

    if (pa[0] == TJS_N('/'))
    {
        if (pa[1] == TJS_N('/'))
        {
            if (pa[2] == TJS_N('/'))
            {
                // slash count 3: domain is ommited
                pa += 2;
            }
            else
            {
                // slash count 2: none is omitted
                pa += 2;
                // find '/' as a domain delimiter
                pc = TJS_strchr(pa, TJS_N('/'));
                if (!pc)
                    TVPThrowExceptionMessage(TVPInvalidPathName, name);
                domain = ttstr(pa, (int)(pc - pa));
                pa = pc;
            }
        }
        else
        {
            // slash count 1: domain is omitted
            ;
            //
        }
    }

    // - get path name
    path = pa;

    // supply omitted and normalize
    if (media.IsEmpty())
    {
        media = TVPCurrentMedia;
    }
    else
    {
        // normalize media name ( make them all small )
        tjs_char* p = media.Independ();
        while (*p)
        {
            if (*p >= TJS_N('A') && *p <= TJS_N('Z'))
                *p += (TJS_N('a') - TJS_N('A'));
            p++;
        }
    }

    tMediaRecord* mediarec = GetMediaRecord(media);

    if (domain.IsEmpty())
        domain = mediarec->CurrentDomain;
    mediarec->MediaIntf.GetObjectNoAddRef()->NormalizeDomainName(domain);

    if (path.IsEmpty())
    {
        path = TJS_N("/");
    }
    else if (path.c_str()[0] != TJS_N('/'))
    {
        path = mediarec->CurrentPath + path;
    }
    mediarec->MediaIntf.GetObjectNoAddRef()->NormalizePathName(path);

    // compress redudant path accesses
    if (inarc_name_found)
    {
        tjs_char tmp[2];
        tmp[0] = TVPArchiveDelimiter;
        tmp[1] = 0;
        path += tmp + inarchive_name;
    }

    pa = pb = pc = path.Independ(); // pa = read pointer, pb = write pointer, pc = start
    tjs_int dot_count = -1;

    while (true)
    {
        if (*pa == TVPArchiveDelimiter || *pa == TJS_N('/') || *pa == 0)
        {
            tjs_char delim = 0;

            if (*pa && dot_count == 0)
            {
                // duplicated slashes
                pb--;
            }
            else if (dot_count > 0)
            {
                pb--;
                while (pb >= pc)
                {
                    if (*pb == TJS_N('/') || *pb == TVPArchiveDelimiter)
                    {
                        dot_count--;
                        if (dot_count == 0)
                        {
                            delim = *pb;
                            break;
                        }
                        if (*pb == TVPArchiveDelimiter)
                            TVPThrowExceptionMessage(TVPInvalidPathName, name);
                    }
                    pb--;
                }
                if (pb < pc)
                {
                    // .. 越界（尝试越过根目录）：裁剪到根，忽略越界的 .. 段，
                    // 不再抛异常，避免脚本拼接路径时中断
                    pb = pc;
                    delim = 0;
                    dot_count = 0;
                }
            }

            if (!delim)
                *pb = *pa;
            else
                *pb = delim;
            if (*pa == 0)
                break;
            pb++;
            pa++;
            dot_count = 0;
        }
        else if (*pa == TJS_N('.'))
        {
            *(pb++) = *(pa++);
            if (dot_count != -1)
                dot_count++;
        }
        else
        {
            *(pb++) = *(pa++);
            dot_count = -1;
        }
    }

    path.FixLen();

    // merge and return normalize storage name
    if (ret_media)
        *ret_media = media;
    if (ret_domain)
        *ret_domain = domain;
    if (ret_path)
        *ret_path = path;

    tmp = media + TJS_N("://") + domain + path;

    return tmp;
}
//---------------------------------------------------------------------------
void tTVPStorageMediaManager::SetCurrentDirectory(const ttstr& name)
{
    tjs_char ch = name.GetLastChar();
    if (ch != TJS_N('/') && ch != TJS_N('\\') && ch != TVPArchiveDelimiter)
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr media, domain, path;
    NormalizeStorageName(name, &media, &domain, &path);

    tMediaRecord* rec = GetMediaRecord(media);
    rec->CurrentDomain = domain;
    rec->CurrentPath = path;
    TVPCurrentMedia = media;
}
//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::ExtractMediaName(const ttstr& name)
{
    // extract media name from normalized storage named "name".
    // returned media name does not contain colon.

    const tjs_char* p = name.c_str();
    const tjs_char* po = p;
    while (*p && *p != TJS_N(':'))
        p++;
    return ttstr(po, (int)(p - po));
}
//---------------------------------------------------------------------------
bool tTVPStorageMediaManager::CheckExistentStorage(const ttstr& name)
{
    // gateway for CheckExistentStorage
    // name must not be an in-archive storage name
    tMediaRecord* rec = GetMediaRecord(name);
    return rec->MediaIntf.GetObjectNoAddRef()->CheckExistentStorage(rec->GetDomainAndPath(name));
}
//---------------------------------------------------------------------------
tTJSBinaryStream* tTVPStorageMediaManager::Open(const ttstr& name, tjs_uint32 flags)
{
    // gateway for Open
    // name must not be an in-archive storage name
    tMediaRecord* rec = GetMediaRecord(name);
    return rec->MediaIntf.GetObjectNoAddRef()->Open(rec->GetDomainAndPath(name), flags);
}
//---------------------------------------------------------------------------
void tTVPStorageMediaManager::GetListAt(const ttstr& name, iTVPStorageLister* lister)
{
    // gateway for GetListAt
    // name must not be an in-archive storage name
    tMediaRecord* rec = GetMediaRecord(name);
    /*return */ rec->MediaIntf.GetObjectNoAddRef()->GetListAt(rec->GetDomainAndPath(name), lister);
}
//---------------------------------------------------------------------------
ttstr tTVPStorageMediaManager::GetLocallyAccessibleName(const ttstr& name)
{
    // gateway for GetLocallyAccessibleName
    // name must not be an in-archive storage name
    tMediaRecord* rec = GetMediaRecord(name);
    ttstr dname = rec->GetDomainAndPath(name);
    rec->MediaIntf.GetObjectNoAddRef()->GetLocallyAccessibleName(dname);
    return dname;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
void TVPRegisterStorageMedia(iTVPStorageMedia* media)
{
    TVPStorageMediaManager.Register(media);
}
//---------------------------------------------------------------------------
void TVPUnregisterStorageMedia(iTVPStorageMedia* media)
{
    TVPStorageMediaManager.Unregister(media);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPNormalizeStorgeName : storage name normalization
//---------------------------------------------------------------------------
ttstr TVPNormalizeStorageName(const ttstr& _name)
// TODO: check what is done in TVPNormalizeStorageName
{
    return TVPStorageMediaManager.NormalizeStorageName(_name);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSetCurrentDirectory
//---------------------------------------------------------------------------
void TVPSetCurrentDirectory(const ttstr& _name)
{
    TVPStorageMediaManager.SetCurrentDirectory(_name);
    TVPClearStorageCaches();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPGetLocalName and TVPGetLocallyAccessibleName
//---------------------------------------------------------------------------
void TVPGetLocalName(ttstr& name)
{
    ttstr tmp = TVPGetLocallyAccessibleName(name);
    if (tmp.IsEmpty())
        TVPThrowExceptionMessage(TVPCannotGetLocalName, name);
    name = tmp;
}
//---------------------------------------------------------------------------
ttstr TVPGetLocallyAccessibleName(const ttstr& name)
{
    if (TJS_strchr(name.c_str(), TVPArchiveDelimiter))
        return TJS_N("");
    // in-archive storage is always not accessible from local file system
    return TVPStorageMediaManager.GetLocallyAccessibleName(name);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPArchiveCache
//---------------------------------------------------------------------------
class tTVPArchiveCache
{
    typedef tTJSRefHolder<tTVPArchive> tHolder;
    tTJSHashCache<ttstr, tHolder> ArchiveCache;
    tTJSCriticalSection CS;

public:
    tTVPArchiveCache() : ArchiveCache(TVP_DEFAULT_ARCHIVE_CACHE_NUM) {}

    ~tTVPArchiveCache() {}

    void SetMaxCount(tjs_int maxcount) { ArchiveCache.SetMaxCount(maxcount); }

    void Clear()
    {
        // releases all elements
        ArchiveCache.Clear();
    }

    tTVPArchive* Get(ttstr name)
    {
        name = TVPNormalizeStorageName(name);
        tTJSCSH csh(CS);
        tjs_uint32 hash = tTJSHashCache<ttstr, tHolder>::MakeHash(name);
        tHolder* ptr = ArchiveCache.FindAndTouchWithHash(name, hash);
        if (ptr)
        {
            // exist in the cache
            return ptr->GetObject();
        }

        if (!TVPIsExistentStorageNoSearch(name))
        {
            // storage not found
            TVPThrowExceptionMessage(TVPCannotFindStorage, name);
        }

        // not exist in the cache
        tTVPArchive* arc = TVPOpenArchive(name, true);
        if (!arc)
        {
            // 非归档文件（如 .tjs）被当作归档打开时 TVPOpenArchive 返回空指针，
            // 直接抛「无法打开存储」而非对空指针建引用，避免空指针解引用导致崩溃
            TVPThrowExceptionMessage(TVPCannotOpenStorage, name);
        }
        tHolder holder(arc);
        ArchiveCache.AddWithHash(name, hash, holder);
        return arc;
    }

private:
} TVPArchiveCache;
void TVPClearArchiveCache()
{
    TVPArchiveCache.Clear();
}
static tTVPAtExit TVPClearArchiveCacheAtExit(TVP_ATEXIT_PRI_SHUTDOWN, TVPClearArchiveCache);
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPIsExistentStorageNoSearch
//---------------------------------------------------------------------------
bool TVPIsExistentStorageNoSearchNoNormalize(const ttstr& name)
{
    // does name contain > ?
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    const tjs_char* sharp_pos = TJS_strchr(name.c_str(), TVPArchiveDelimiter);
    if (sharp_pos)
    {
        // this storagename indicates a file in an archive

        ttstr arcname(name, (int)(sharp_pos - name.c_str()));

        tTVPArchive* arc;
        arc = TVPArchiveCache.Get(arcname);
        bool ret;
        try
        {
            ttstr in_arc_name(sharp_pos + 1);
            tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
            ret = arc->IsExistent(in_arc_name);
        }
        catch (...)
        {
            arc->Release();
            throw;
        }
        arc->Release();
        return ret;
    }

    return TVPStorageMediaManager.CheckExistentStorage(name);
}
//---------------------------------------------------------------------------
bool TVPIsExistentStorageNoSearch(const ttstr& _name)
{
    return TVPIsExistentStorageNoSearchNoNormalize(TVPNormalizeStorageName(_name));
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStorageExt
//---------------------------------------------------------------------------
ttstr TVPExtractStorageExt(const ttstr& name)
{
    // extract an extension from name.
    // returned string will contain extension delimiter ( '.' ), except for
    // missing extension of the input string.
    // ( returns null string when input string does not have an extension )

    const tjs_char* s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char* p = s + slen;
    p--;
    while (p >= s)
    {
        if (*p == TJS_N('\\'))
            break;
        if (*p == TJS_N('/'))
            break;
        if (*p == TVPArchiveDelimiter)
            break;
        if (*p == TJS_N('.'))
        {
            // found extension delimiter
            tjs_int extlen = (tjs_int)(slen - (p - s));
            return ttstr(p, extlen);
        }

        p--;
    }

    // not found
    return ttstr();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStorageName
//---------------------------------------------------------------------------
ttstr TVPExtractStorageName(const ttstr& name)
{
    // extract "name"'s storage name ( excluding path ) and return it.
    const tjs_char* s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char* p = s + slen;
    p--;
    while (p >= s)
    {
        if (*p == TJS_N('\\'))
            break;
        if (*p == TJS_N('/'))
            break;
        if (*p == TVPArchiveDelimiter)
            break;

        p--;
    }

    p++;
    if (p == s)
        return name;
    else
        return ttstr(p, (int)(slen - (p - s)));
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPExtractStoragePath
//---------------------------------------------------------------------------
ttstr TVPExtractStoragePath(const ttstr& name)
{
    // extract "name"'s path ( including last delimiter ) and return it.
    const tjs_char* s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char* p = s + slen;
    p--;
    while (p >= s)
    {
        if (*p == TJS_N('\\'))
            break;
        if (*p == TJS_N('/'))
            break;
        if (*p == TVPArchiveDelimiter)
            break;

        p--;
    }

    p++;
    return ttstr(s, (int)(p - s));
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPChopStorageExt
//---------------------------------------------------------------------------
ttstr TVPChopStorageExt(const ttstr& name)
{
    // chop storage's extension and return it.
    const tjs_char* s = name.c_str();
    tjs_int slen = name.GetLen();
    const tjs_char* p = s + slen;
    p--;
    while (p >= s)
    {
        if (*p == TJS_N('\\'))
            break;
        if (*p == TJS_N('/'))
            break;
        if (*p == TVPArchiveDelimiter)
            break;
        if (*p == TJS_N('.'))
        {
            // found extension delimiter
            return ttstr(s, (int)(p - s));
        }

        p--;
    }

    // not found
    return name;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Auto search path support
//---------------------------------------------------------------------------
#define TVP_AUTO_PATH_HASH_SIZE 1024
std::vector<ttstr> TVPAutoPathList;
tTJSHashCache<ttstr, ttstr> TVPAutoPathCache(TVP_DEFAULT_AUTOPATH_CACHE_NUM);
tTJSHashTable<ttstr, ttstr, tTJSHashFunc<ttstr>, TVP_AUTO_PATH_HASH_SIZE> TVPAutoPathTable;
// Full relative path -> placed path for nested archive entries.  Keeping this
// separate from the basename table lets a path-qualified request such as
// system/Initialize.tjs resolve even when another archive has a top-level
// initialize.tjs sharing the basename.
static std::unordered_map<std::string, ttstr> TVPAutoPathFullTable;
// Archive root auto paths also expose a virtual folder named after the archive
// stem (for example project/data/... -> data.xp3>...). Scripts commonly probe
// System.exePath + "/data/..." for files packed into the sibling data.xp3.
static std::unordered_map<std::string, ttstr> TVPAutoPathArchiveFolderTable;
static bool AutoPathTableInit = false;
//---------------------------------------------------------------------------
static void TVPClearAutoPathCache()
{
    TVPAutoPathCache.Clear();
    TVPAutoPathTable.Clear();
    TVPAutoPathFullTable.clear();
    TVPAutoPathArchiveFolderTable.clear();
    AutoPathTableInit = false;
}
//---------------------------------------------------------------------------
struct tTVPClearAutoPathCacheCallback : public tTVPCompactEventCallbackIntf
{
    virtual void OnCompact(tjs_int level)
    {
        if (level >= TVP_COMPACT_LEVEL_DEACTIVATE)
        {
            // clear the auto search path cache on application deactivate
            tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
            TVPClearAutoPathCache();
        }
    }
} static TVPClearAutoPathCacheCallback;
static bool TVPClearAutoPathCacheCallbackInit = false;
//---------------------------------------------------------------------------
void TVPAddAutoPath(const ttstr& name)
{
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    tjs_char lastchar = name.GetLastChar();
    if (lastchar != TVPArchiveDelimiter && lastchar != TJS_N('/') && lastchar != TJS_N('\\'))
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr normalized = TVPNormalizeStorageName(name);

    std::vector<ttstr>::iterator i =
        std::find(TVPAutoPathList.begin(), TVPAutoPathList.end(), normalized);
    if (i == TVPAutoPathList.end())
        TVPAutoPathList.push_back(normalized);

    TVPClearAutoPathCache();
}
//---------------------------------------------------------------------------
void TVPRemoveAutoPath(const ttstr& name)
{
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    tjs_char lastchar = name.GetLastChar();
    if (lastchar != TVPArchiveDelimiter && lastchar != TJS_N('/') && lastchar != TJS_N('\\'))
        TVPThrowExceptionMessage(TVPMissingPathDelimiterAtLast);

    ttstr normalized = TVPNormalizeStorageName(name);

    std::vector<ttstr>::iterator i =
        std::find(TVPAutoPathList.begin(), TVPAutoPathList.end(), normalized);
    if (i != TVPAutoPathList.end())
        TVPAutoPathList.erase(i);

    TVPClearAutoPathCache();
}
//---------------------------------------------------------------------------
void TVPClearAllAutoPath()
{
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);
    TVPAutoPathList.clear();
    TVPClearAutoPathCache();
}
//---------------------------------------------------------------------------
static std::string TVPAutoPathNormalizeKey(const ttstr& raw)
{
    std::string key;
    for (const tjs_char* p = raw.c_str(); p && *p; ++p)
    {
        unsigned char ch = (unsigned char)*p;
        if (ch == '\\')
            ch = '/';
        if (ch == '/' && !key.empty() && key.back() == '/')
            continue;
        if (ch >= 'A' && ch <= 'Z')
            ch = (unsigned char)(ch - 'A' + 'a');
        key.push_back((char)ch);
    }
    while (!key.empty() && key.front() == '/')
        key.erase(key.begin());
    while (!key.empty() && key.back() == '/')
        key.pop_back();
    return key;
}

static bool TVPExtractAutoPathRelativeQuery(const ttstr& rawName, std::string& key)
{
    key.clear();
    const tjs_char* p = rawName.c_str();
    if (!p || !*p)
        return false;
    if (TJS_strchr(p, TVPArchiveDelimiter) != nullptr)
        return false;
    while (p[0] == '.' && (p[1] == '/' || p[1] == '\\'))
        p += 2;
    if (!*p || p[0] == '/' || p[0] == '\\')
        return false;
    bool hasSlash = false;
    for (const tjs_char* q = p; *q; ++q)
    {
        if (*q == ':')
            return false;
        if (*q == '/' || *q == '\\')
            hasSlash = true;
    }
    if (!hasSlash)
        return false;
    key = TVPAutoPathNormalizeKey(ttstr(p));
    return !key.empty();
}

static bool TVPExtractAutoPathProjectQuery(const ttstr& normalized, std::string& key)
{
    key.clear();
    if (TVPProjectDir.IsEmpty())
        return false;
    ttstr projectRoot = TVPNormalizeStorageName(TVPProjectDir);
    if (projectRoot.IsEmpty())
        return false;
    const tjs_char last = projectRoot.GetLastChar();
    if (last != TJS_N('/') && last != TJS_N('\\'))
        projectRoot += TJS_N('/');
    if (normalized.GetLen() <= projectRoot.GetLen() || !normalized.StartsWith(projectRoot))
        return false;
    const ttstr relative = normalized.SubString(
        static_cast<unsigned int>(projectRoot.GetLen()),
        static_cast<unsigned int>(normalized.GetLen() - projectRoot.GetLen()));
    if (relative.IsEmpty() || TJS_strchr(relative.c_str(), TVPArchiveDelimiter) != nullptr)
        return false;
    key = TVPAutoPathNormalizeKey(relative);
    return !key.empty();
}

//---------------------------------------------------------------------------
static tjs_uint TVPRebuildAutoPathTable()
{
    // rebuild auto path table
    if (AutoPathTableInit)
        return 0;

    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    TVPAutoPathTable.Clear();

    tjs_uint64 tick = TVPGetTickCount();
    TVPAddLog((const tjs_char*)TVPInfoRebuildingAutoPath);

    tjs_uint totalcount = 0;

    // Register root-level entries before nested entries so a helper such as
    // tools/startup.tjs cannot shadow the package's root startup.tjs. Within
    // each pass, auto path registration order still decides priority (patch
    // archives before data archives).
    for (int pass = 0; pass < 2; ++pass)
    {
        std::vector<ttstr>::iterator it;
        for (it = TVPAutoPathList.begin(); it != TVPAutoPathList.end(); it++)
        {
            const ttstr& path = *it;
            tjs_uint count = 0;

            const tjs_char* sharp_pos = TJS_strchr(path.c_str(), TVPArchiveDelimiter);
            if (sharp_pos)
            {
                // this storagename indicates a file in an archive

                ttstr arcname(path, (int)(sharp_pos - path.c_str()));
                ttstr in_arc_name(sharp_pos + 1);
                tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
                // Archive normalization removes the trailing slash. Restore it before prefix
                // matching so that "main/" cannot be mistaken for the start of "main2/...",
                // and so relative subdirectories are measured from after the delimiter.
                if (!in_arc_name.IsEmpty() && in_arc_name.GetLastChar() != TJS_N('/'))
                    in_arc_name += TJS_N('/');
                tjs_int in_arc_name_len = in_arc_name.GetLen();
                ttstr archiveFolder;
                if (in_arc_name.IsEmpty())
                {
                    const ttstr archiveName = TVPExtractStorageName(arcname);
                    if (!archiveName.IsEmpty())
                        archiveFolder = TVPChopStorageExt(archiveName);
                }

                tTVPArchive* arc;
                arc = TVPArchiveCache.Get(arcname);

                try
                {
                    tjs_uint storagecount = arc->GetCount();

                    // get first index which the item has 'in_arc_name' as its start
                    // of the string.
                    tjs_int i = arc->GetFirstIndexStartsWith(in_arc_name);
                    if (i != -1)
                    {
                        for (; i < (tjs_int)storagecount; i++)
                        {
                            ttstr name = arc->GetName(i);

                            if (name.StartsWith(in_arc_name))
                            {
                                // 归档内子目录文件也要进入 AutoPath 表，才能让 KAG 的裸名加载
                                // （如 "UpdateConfig.tjs"）在纯归档模式下解析到
                                // "启动游戏.xp3>system/UpdateConfig.tjs"。
                                // 关键：value 必须保留子目录前缀，否则合并路径会丢失 "system/"。
                                ttstr relative_name(name.c_str() + in_arc_name_len);
                                ttstr subdir_prefix = TVPExtractStoragePath(relative_name);
                                const bool nested = !subdir_prefix.IsEmpty();
                                if (nested == (pass == 1))
                                {
                                    ttstr sname = TVPExtractStorageName(name);
                                    // `path` is the caller-provided auto-path and may be
                                    // "archive.xp3>main" without a trailing delimiter.
                                    // Build the value from the normalized archive prefix;
                                    // otherwise a child such as common/override.tjs becomes
                                    // "archive.xp3>maincommon/override.tjs".
                                    // 已存在则不覆盖：auto path 按注册顺序遍历，先注册的
                                    // （patch.xp3 优先于 data.xp3）胜出，对齐原版 krkr2 的
                                    // "首个 wins" 补丁覆盖语义；否则后遍历的 data.xp3 会
                                    // 覆盖 patch.xp3 的汉化版脚本导致补丁失效。
                                    if (!TVPAutoPathTable.Find(sname))
                                        TVPAutoPathTable.Add(
                                            sname, arcname + TVPArchiveDelimiter + in_arc_name +
                                                       subdir_prefix);
                                    const std::string fullKey =
                                        TVPAutoPathNormalizeKey(relative_name);
                                    if (fullKey.find('/') != std::string::npos &&
                                        TVPAutoPathFullTable.find(fullKey) ==
                                            TVPAutoPathFullTable.end())
                                    {
                                        TVPAutoPathFullTable.emplace(
                                            fullKey, arcname + TVPArchiveDelimiter + name);
                                    }
                                    if (!archiveFolder.IsEmpty())
                                    {
                                        const std::string folderKey = TVPAutoPathNormalizeKey(
                                            archiveFolder + TJS_N("/") + relative_name);
                                        if (!folderKey.empty() &&
                                            TVPAutoPathArchiveFolderTable.find(folderKey) ==
                                                TVPAutoPathArchiveFolderTable.end())
                                        {
                                            TVPAutoPathArchiveFolderTable.emplace(
                                                folderKey, arcname + TVPArchiveDelimiter + name);
                                        }
                                    }
                                    count++;
                                }
                            }
                            else
                            {
                                // no need to check more;
                                // because the list is sorted by the name.
                                break;
                            }
                        }
                    }
                }
                catch (...)
                {
                    arc->Release();
                    throw;
                }
                arc->Release();
            }
            else if (pass == 0)
            {
                // normal folder
                class tLister : public iTVPStorageLister
                {
                public:
                    std::vector<ttstr> list;
                    void Add(const ttstr& file) { list.push_back(file); }
                } lister;

                TVPStorageMediaManager.GetListAt(path, &lister);
                for (std::vector<ttstr>::iterator i = lister.list.begin();
                     i != lister.list.end(); i++)
                {
                    // 同归档分支：已存在则不覆盖，先注册者（补丁）胜出
                    if (!TVPAutoPathTable.Find(*i))
                        TVPAutoPathTable.Add(*i, path);
                    count++;
                }
            }

            totalcount += count;
        }
    }

    tjs_uint64 endtick = TVPGetTickCount();

    TVPAddLog(ttstr(TJS_N("(info) Total ")) + ttstr((tjs_int)totalcount) +
              TJS_N(" file(s) found, ") + ttstr((tjs_int)TVPAutoPathTable.GetCount()) +
              TJS_N(" file(s) activated.") + TJS_N(" (") + ttstr((tjs_int)(endtick - tick)) +
              TJS_N("ms)"));

    AutoPathTableInit = true;

    return totalcount;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// AutoPath fallback guard
//---------------------------------------------------------------------------
// The AutoPath table also indexes nested archive entries by basename so KAG can
// load scripts like "UpdateConfig.tjs" directly. However, a path-qualified lookup
// (for example System.exePath + "TextTagConverter.tjs") must not be satisfied by
// an unrelated nested archive entry with the same basename; original Kirikiri
// only exposes top-level archive entries to basename fallback.
static bool TVPAutoPathEntryAllowed(const ttstr& rawName, const ttstr& found)
{
    const tjs_char* gt = TJS_strchr(found.c_str(), TVPArchiveDelimiter);
    if (!gt)
        return true; // folder auto-path entries only index top-level files

    ttstr inArchive(gt + 1);
    tjs_char* p = inArchive.Independ();
    for (; *p; ++p)
    {
        if (*p == TJS_N('\\'))
            *p = TJS_N('/');
    }

    const tjs_char* raw = rawName.c_str();
    if (TJS_strchr(raw, TVPArchiveDelimiter) != nullptr)
        return true; // archive-qualified paths keep basename fallback for patch/UI overrides
    // "./name" is a bare current-directory lookup, not a directory qualifier
    // (e.g. lzfs://./dx_...psb resolves to nested archive entries).
    while (raw[0] == TJS_N('.') &&
           (raw[1] == TJS_N('/') || raw[1] == TJS_N('\\')))
        raw += 2;

    bool bare = true;
    bool relative = false;
    for (const tjs_char* q = raw; *q; ++q)
    {
        if (*q == TJS_N('/') || *q == TJS_N('\\'))
        {
            bare = false;
            relative = true;
        }
        else if (*q == TJS_N(':'))
        {
            bare = false;
            relative = false;
            break;
        }
    }
    if (relative && (raw[0] == TJS_N('/') || raw[0] == TJS_N('\\')))
        relative = false;

    if (bare)
        return true;

    const bool topLevel = TJS_strchr(inArchive.c_str(), TJS_N('/')) == nullptr;
    if (!relative)
        return topLevel;

    ttstr query(rawName);
    tjs_char* q = query.Independ();
    for (; *q; ++q)
    {
        if (*q == TJS_N('\\'))
            *q = TJS_N('/');
    }
    const tjs_char* qs = query.c_str();
    while (qs[0] == TJS_N('.') && qs[1] == TJS_N('/'))
        qs += 2;
    ttstr normalizedQuery(qs);
    normalizedQuery = normalizedQuery.AsLowerCase();
    inArchive = inArchive.AsLowerCase();
    return inArchive == normalizedQuery;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
static bool TVPSaveStemMatches(const std::string& stem)
{
    if (stem == "data_continue")
        return true;
    if (stem.size() > 4 && stem.compare(0, 4, "data") == 0)
    {
        const std::string tail = stem.substr(4);
        if (!tail.empty() &&
            std::all_of(tail.begin(), tail.end(),
                        [](char ch) { return ch >= '0' && ch <= '9'; }))
            return true;
    }
    if (stem.rfind("data_quick_", 0) == 0)
    {
        const std::string slot = stem.substr(11);
        return !slot.empty() &&
               std::all_of(slot.begin(), slot.end(),
                           [](char ch) { return ch >= '0' && ch <= '9'; });
    }
    if (stem.rfind("data_", 0) == 0)
    {
        const size_t sep = stem.find('_', 5);
        if (sep != std::string::npos && sep > 5 && sep + 1 < stem.size())
        {
            return std::all_of(stem.begin() + 5, stem.begin() + sep,
                               [](char ch) { return ch >= '0' && ch <= '9'; }) &&
                   std::all_of(stem.begin() + sep + 1, stem.end(),
                               [](char ch) { return ch >= '0' && ch <= '9'; });
        }
    }
    return false;
}

static bool TVPFindLegacySaveThumbnail(const ttstr& normalized, ttstr& resolved)
{
    if (TJS_strchr(normalized.c_str(), TVPArchiveDelimiter) != nullptr)
        return false;

    std::string dir = TVPExtractStoragePath(normalized).AsStdString();
    for (char& ch : dir)
    {
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch - 'A' + 'a');
    }
    if (dir.find("savedata") == std::string::npos)
        return false;

    const ttstr fileName = TVPExtractStorageName(normalized);
    const ttstr ext = TVPExtractStorageExt(fileName);
    if (ext.IsEmpty())
        return false;
    std::string extLower = ext.AsStdString();
    for (char& ch : extLower)
    {
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch - 'A' + 'a');
    }
    static const char* const rasterExtensions[] = {
        ".bmp", ".jpg", ".jpeg", ".png", ".tlg", ".tlg5", ".tlg6", ".webp",
    };
    bool knownRaster = false;
    for (const char* candidate : rasterExtensions)
    {
        if (extLower == candidate)
        {
            knownRaster = true;
            break;
        }
    }
    if (!knownRaster)
        return false;

    std::string stem = TVPChopStorageExt(fileName).AsStdString();
    for (char& ch : stem)
    {
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch - 'A' + 'a');
    }
    if (!TVPSaveStemMatches(stem))
        return false;

    const ttstr base = TVPChopStorageExt(normalized);
    for (const char* extension : rasterExtensions)
    {
        const ttstr candidate = base + ttstr(extension);
        if (candidate == normalized)
            continue;
        if (TVPIsExistentStorageNoSearchNoNormalize(candidate))
        {
            resolved = candidate;
            return true;
        }
    }
    return false;
}

//---------------------------------------------------------------------------
// TVPGetPlacedPath
//---------------------------------------------------------------------------
ttstr TVPGetPlacedPath(const ttstr& name)
{
    // search path and return the path which the "name" is placed.
    // returned name is normalized. returns empty string if the storage is not
    // found.

    ttstr* incache = TVPAutoPathCache.FindAndTouch(name);
    if (incache)
        return *incache; // found in cache

    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    ttstr normalized(TVPNormalizeStorageName(name));

    bool found = TVPIsExistentStorageNoSearchNoNormalize(normalized);
    if (found)
    {
        // found in current folder
        TVPAutoPathCache.Add(name, normalized);
        return normalized;
    }

    // Old KiriKiri save slots stored the thumbnail suffix as .bmp while newer
    // scripts request the same stem as .jpg/.png.
    if (ttstr legacy; TVPFindLegacySaveThumbnail(normalized, legacy))
        return legacy;

    // Path-qualified relative names resolve exact nested archive entries
    // before falling back to the basename table (which may be occupied by an
    // unrelated top-level file in another archive).
    if (std::string relativeKey; TVPExtractAutoPathRelativeQuery(name, relativeKey))
    {
        TVPRebuildAutoPathTable();
        const auto full = TVPAutoPathFullTable.find(relativeKey);
        if (full != TVPAutoPathFullTable.end())
        {
            TVPAutoPathCache.Add(name, full->second);
            return full->second;
        }
        const auto folder = TVPAutoPathArchiveFolderTable.find(relativeKey);
        if (folder != TVPAutoPathArchiveFolderTable.end())
        {
            TVPAutoPathCache.Add(name, folder->second);
            return folder->second;
        }
    }

    // Project-absolute paths may address packed sibling folders such as
    // System.exePath + "/data/scenario/...". Resolve only the archive-stem
    // virtual folder here so unrelated nested archive entries stay guarded.
    if (std::string projectKey; TVPExtractAutoPathProjectQuery(normalized, projectKey))
    {
        TVPRebuildAutoPathTable();
        const auto folder = TVPAutoPathArchiveFolderTable.find(projectKey);
        if (folder != TVPAutoPathArchiveFolderTable.end())
        {
            TVPAutoPathCache.Add(name, folder->second);
            return folder->second;
        }
    }

    // not found in current folder
    // search through auto path table

    ttstr storagename = TVPExtractStorageName(normalized);
    if (storagename.IsEmpty())
        return ttstr();

    TVPRebuildAutoPathTable(); // ensure auto path table
    ttstr* result = TVPAutoPathTable.Find(storagename);
    if (!result)
    {
        ttstr lowername = storagename;
        {
            tjs_char* p = lowername.Independ();
            while (p && *p)
            {
                if (*p >= TJS_N('A') && *p <= TJS_N('Z'))
                    *p += TJS_N('a') - TJS_N('A');
                p++;
            }
        }
        result = TVPAutoPathTable.Find(lowername);
    }
    if (!result) result = TVPAutoPathTable.Find(name);
    if (result)
    {
        // found in table
        ttstr found = *result + storagename;
        if (!TVPAutoPathEntryAllowed(name, found))
            return ttstr();
#ifdef _KRKRWGPU3_ANDROID
        // 场景文本命中来源诊断：区分 scn.xp3（日文原文）与 patch2.xp3（汉化版）
        if (TJS_strstr(storagename.c_str(), TJS_N(".scn")) != nullptr)
        {
            __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-scn",
                                "scenario hit: name=%s -> %s", storagename.AsStdString().c_str(),
                                found.AsStdString().c_str());
        }
#endif
        TVPAutoPathCache.Add(name, found);
        return found;
    }

    // not found
    // TVPAutoPathCache.Add(name, ttstr()); // do not cache now
    return ttstr();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSearchPlacedPath
//---------------------------------------------------------------------------
ttstr TVPSearchPlacedPath(const ttstr& name)
{
    ttstr place = TVPGetPlacedPath(name);
    if (place.IsEmpty())
        TVPThrowExceptionMessage(TVPCannotFindStorage, name);
    return place;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPIsExistentStorage
//---------------------------------------------------------------------------
bool TVPIsExistentStorage(const ttstr& name)
{
    return !TVPGetPlacedPath(name).IsEmpty();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPCreateStream
//---------------------------------------------------------------------------
static tTJSBinaryStream* _TVPCreateStream(const ttstr& _name, tjs_uint32 flags)
{
    tTJSCriticalSectionHolder cs_holder(TVPCreateStreamCS);

    ttstr name;

    tjs_uint32 access = flags & TJS_BS_ACCESS_MASK;
    if (access == TJS_BS_WRITE)
        name = TVPNormalizeStorageName(_name);
    else
        name = TVPGetPlacedPath(_name); // file must exist

    if (name.IsEmpty())
    {
        if (access >= 1)
            TVPRemoveFromStorageCache(_name);
        TVPThrowExceptionMessage(TVPCannotOpenStorage, _name);
    }

    // does name contain > ?
    const tjs_char* sharp_pos = TJS_strchr(name.c_str(), TVPArchiveDelimiter);
    if (sharp_pos)
    {
        // this storagename indicates a file in an archive
        if ((flags & TJS_BS_ACCESS_MASK) != TJS_BS_READ)
            TVPThrowExceptionMessage(TVPCannotWriteToArchive);

        ttstr arcname(name, (int)(sharp_pos - name.c_str()));

        tTVPArchive* arc;
        tTJSBinaryStream* stream;
        arc = TVPArchiveCache.Get(arcname);
        try
        {
            ttstr in_arc_name(sharp_pos + 1);
            tTVPArchive::NormalizeInArchiveStorageName(in_arc_name);
            stream = arc->CreateStream(in_arc_name);
        }
        catch (...)
        {
            arc->Release();
            if (access >= 1)
                TVPRemoveFromStorageCache(_name);
            throw;
        }
        if (access >= 1)
            TVPRemoveFromStorageCache(_name);
        arc->Release();
        return stream;
    }

    tTJSBinaryStream* stream;
    try
    {
        stream = TVPStorageMediaManager.Open(name, flags);
    }
    catch (...)
    {
        if (access >= 1)
            TVPRemoveFromStorageCache(_name);
        throw;
    }
    if (access >= 1)
        TVPRemoveFromStorageCache(_name);
    return stream;
}

tTJSBinaryStream* TVPCreateStream(const ttstr& _name, tjs_uint32 flags)
{
    try
    {
        return _TVPCreateStream(_name, flags);
    }
    catch (eTJSScriptException& e)
    {
        if (TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(TJS_N("[") + TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                            TJS_N("]"));
        throw e;
    }
    catch (eTJSScriptError& e)
    {
        if (TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(TJS_N("[") + TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                            TJS_N("]"));
        throw e;
    }
    catch (eTJSError& e)
    {
        if (TJS_strchr(_name.c_str(), '#'))
            e.AppendMessage(TJS_N("[") + TVPFormatMessage(TVPFilenameContainsSharpWarn, _name) +
                            TJS_N("]"));
        throw e;
    }
    catch (...)
    {
        // check whether the filename contains '#' (former delimiter for archive
        // filename before 2.19 beta 14)
        if (TJS_strchr(_name.c_str(), '#'))
            TVPAddLog(TVPFormatMessage(TVPFilenameContainsSharpWarn, _name));
        throw;
    }
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPClearStorageCaches
//---------------------------------------------------------------------------
void TVPClearStorageCaches()
{
    // clear all storage related caches
    TVPClearAutoPathCache();
}
//---------------------------------------------------------------------------

void TVPRemoveFromStorageCache(const ttstr& name)
{
    TVPAutoPathCache.Delete(name);
}

//---------------------------------------------------------------------------
// TVPGetTemporaryName
//---------------------------------------------------------------------------
static tjs_int TVPTempUniqueNum = 0;
static tTJSCriticalSection TVPTempUniqueNumCS;
static ttstr TVPTempPath;
static bool TVPTempPathInit = false;
static tjs_int TVPProcessID;
ttstr TVPGetTemporaryName()
{
    static tjs_uint64 TVPTempUniqueNum = (tjs_uint64)TVPGetRoughTickCount();
    tjs_uint64 num = TVPTempUniqueNum++;
    ttstr TVPTempPath = TVPProjectDir;
    unsigned char buf[16];
    TVPGetRandomBits128(buf);
    tjs_char random[128];
    TJS_snprintf(random, sizeof(random) / sizeof(tjs_char), TJS_N("%02x%02x%02x%02x%02x%02x"),
                 buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]);

    return TVPTempPath + TJS_N("krkr_") + ttstr(random) + TJS_N("_") + ttstr(static_cast<tjs_int>(num)) + TJS_N("_") +
           ttstr(TVPProcessID);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// utilities
//---------------------------------------------------------------------------
ttstr TVPStringFromBMPUnicode(const tjs_uint16* src, tjs_int maxlen)
{
    // convert to ttstr from BMP unicode
    // sizeof(tjs_char) is 2 (windows native)
    if (sizeof(tjs_wchar) != 2)
        throw TVPTjsCharMustBeTwoOrFour;
    // get size
    size_t srcSize = maxlen;
    if (maxlen != -1)
    {
        tjs_int max = maxlen;
        if (!src)
            return 0;
        const tjs_uint16* p = src;
        max++;
        while (*p && --max)
            p++;
        srcSize = (tjs_int)(p - src);
    }
    else
    {
        const tjs_uint16* p = src;
        while (*p)
            p++;
        srcSize = p - src;
    }
    // convert
    std::vector<tjs_char> ch(srcSize * 3 + 1);
    size_t currLen = 0;
    for (int j = 0; j < srcSize; j++)
    {
        tjs_uint16 tmpCh = src[j];
        int chLen = TVPWideCharToUtf8(tmpCh, NULL);
        TVPWideCharToUtf8(tmpCh, ch.data() + currLen);
        currLen += chLen;
    }
    ch[currLen] = 0;
    return ttstr(ch.data(), ch.size());
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPOpenArchive
//---------------------------------------------------------------------------
static std::vector<TVPArchiveCreatorFunc> ArchiveCreators = { tTVPXP3Archive::Create };
tTVPArchive* TVPOpenArchive(const ttstr& name, bool normalizeFileName)
{
    tTJSBinaryStream* st = TVPCreateStream(name);
    if (!st)
        return nullptr;
    for (int i = 0; i < ArchiveCreators.size(); ++i)
    {
        tTVPArchive* (*creator)(const ttstr&, tTJSBinaryStream*, bool) = ArchiveCreators.at(i);
        tTVPArchive* archive = creator(name, st, normalizeFileName);
        if (archive)
            return archive;
        st->SetPosition(0);
    }
    delete st;
    return nullptr;
}
//---------------------------------------------------------------------------
void TVPRegisterArchiveFormat(TVPArchiveCreatorFunc creator)
{
    if (!creator) return;
    
    for (auto& existing : ArchiveCreators) {
        if (existing == creator) return;
    }
    
    ArchiveCreators.push_back(creator);
}
//---------------------------------------------------------------------------
void TVPUnregisterArchiveFormat(TVPArchiveCreatorFunc creator)
{
    for (auto it = ArchiveCreators.begin(); it != ArchiveCreators.end(); ++it)
    {
        if (*it == creator) {
            ArchiveCreators.erase(it);
            return;
        }
    }
}
//---------------------------------------------------------------------------
int TVPCheckArchive(const ttstr& localname)
{
    tTVPArchive* arc = nullptr;
    int validArchive = 2; // archive but no startup.tjs
    try
    {
        arc = TVPOpenArchive(TVPNormalizeStorageName(localname), false);
        if (arc)
        {
            tjs_uint count = arc->GetCount();
            ttstr str_startup_tjs = TJS_N("startup.tjs");
            // ttstr str_sys_init_tjs = TJS_N("system/initialize.tjs");
            for (int i = 0; i < count; ++i)
            {
                ttstr name = arc->GetName(i);
                if (name.length() == str_startup_tjs.length())
                {
                    arc->NormalizeInArchiveStorageName(name);
                    if (name == str_startup_tjs)
                    {
                        validArchive = 1;
                        break;
                    }
                }
                // 				else if (name.length() ==
                // str_sys_init_tjs.length()) {
                // 					arc->NormalizeInArchiveStorageName(name);
                // 					if (name == str_sys_init_tjs) {
                // 						validArchive = true;
                // 						break;
                // 					}
                // 				}
            }
        }
    }
    catch (eTJSError e)
    {
        // arc = nullptr;
    }
    if (arc)
    {
        delete arc;
        return validArchive;
    }
    return 0; // not archive
}

/*
    Text stream is used by TJS's Array.saveStruct, Dictionary.saveStruct etc.
    to input/output binary files.
*/

//---------------------------------------------------------------------------
tTJSBinaryStream* TVPCreateBinaryStreamForRead(const ttstr& name, const ttstr& modestr)
{
    // check o mode
    tTJSBinaryStream* stream = TVPCreateStream(name, TJS_BS_READ);

    const tjs_char* o_ofs = TJS_strchr(modestr.c_str(), TJS_N('o'));
    if (o_ofs != NULL)
    {
        // seek to offset
        o_ofs++;
        tjs_char buf[256];
        int i;
        for (i = 0; i < 255; i++)
        {
            if (o_ofs[i] >= TJS_N('0') && o_ofs[i] <= TJS_N('9'))
                buf[i] = o_ofs[i];
            else
                break;
        }
        buf[i] = 0;
        tjs_uint64 ofs = ttstr(buf).AsInteger();
        stream->SetPosition(ofs);
    }
    return stream;
}
//---------------------------------------------------------------------------
tTJSBinaryStream* TVPCreateBinaryStreamForWrite(const ttstr& name, const ttstr& modestr)
{
    tTJSBinaryStream* stream;
    // check o mode
    const tjs_char* o_ofs;
    o_ofs = TJS_strchr(modestr.c_str(), TJS_N('o'));
    if (o_ofs != NULL)
    {
        // seek to offset
        o_ofs++;
        tjs_char buf[256];
        int i;
        for (i = 0; i < 255; i++)
        {
            if (o_ofs[i] >= TJS_N('0') && o_ofs[i] <= TJS_N('9'))
                buf[i] = o_ofs[i];
            else
                break;
        }
        buf[i] = 0;
        tjs_uint64 ofs = ttstr(buf).AsInteger();
        stream = TVPCreateStream(name, TJS_BS_UPDATE);
        stream->SetPosition(ofs);
    }
    else
    {
        stream = TVPCreateStream(name, TJS_BS_WRITE);
    }
    return stream;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// TVPSelectFile related
//---------------------------------------------------------------------------
#define TVP_OLD_OFN_STRUCT_SIZE 76
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
bool TVPSelectFile(iTJSDispatch2* params)
{
    // show open dialog box
    // NOTE: currently this only shows ANSI version of file open dialog.
    tTJSVariant val;
    std::string initialdir;
    std::string title;
    std::string defaultext;

    std::string filename;
    std::string result;

    // get filter
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("filter"), 0, &val, params)))
    {
    }

    // initial dir
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("initialDir"), 0, &val, params)))
    {
        ttstr lname(val);
        if (!lname.IsEmpty())
        {
            TVPGetLocalName(lname);
            initialdir = lname.c_str();
        }
    }

    // default extension
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("defaultExt"), 0, &val, params)))
    {
        if (val.AsStringNoAddRef())
            defaultext = *(val.AsStringNoAddRef());
        else
            defaultext = "";
    }

    // filenames
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("name"), 0, &val, params)))
    {
        ttstr lname(val);
        if (!lname.IsEmpty())
        {
            if (lname.IndexOf('/') >= 0)
            {
                lname = TVPNormalizeStorageName(lname);
                TVPGetLocalName(lname);
                ttstr path = TVPExtractStoragePath(lname);
                ttstr name = TVPExtractStorageName(lname);
                lname = name;
                initialdir = path.AsStdString();
            }
            else
            {
            }

            if (!defaultext.empty() && TVPExtractStorageExt(lname).IsEmpty())
            {
                if (defaultext[0] != '.')
                    lname += TJS_N(".");
                lname += defaultext.c_str();
            }
            filename = lname.c_str();
        }
    }

    // title
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("title"), 0, &val, params)))
    {
        if (val.AsStringNoAddRef())
            title = *(val.AsStringNoAddRef());
        else
            title = "";
    }

    // flags
    bool issave = false;
    if (TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_N("save"), 0, &val, params)))
        issave = val.operator bool();

    // show dialog box
    result = TVPShowFileSelector(title, filename, initialdir, issave);

    if (!result.empty())
    {
        // returns some informations

        // filter index
        val = (tjs_int)0;
        params->PropSet(TJS_MEMBERENSURE, TJS_N("filterIndex"), 0, &val, params);

        // file name
        ttstr tresult = TVPNormalizeStorageName(ttstr(result.c_str()));
        val = tresult;
        params->PropSet(TJS_MEMBERENSURE, TJS_N("name"), 0, &val, params);
        return true;
    }

    return false;
}
//---------------------------------------------------------------------------

ttstr ReplaceStringAll(ttstr src, const ttstr& target, const ttstr& dest)
{
    src.Replace(target, dest);
    return src;
}
