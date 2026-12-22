//---------------------------------------------------------------------------
/*
    TVP2 ( T Visual Presenter 2 )  A script authoring tool
    Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

    See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// XP3 virtual file system support
//---------------------------------------------------------------------------

#ifndef XP3ArchiveH
#define XP3ArchiveH

#include "TVPStorage.h"
#include "CxdecRuntime.h"

#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>

struct KrCxdecScheme;
struct KrCxdecFilter;

/*[*/
//---------------------------------------------------------------------------
// Extraction filter related
//---------------------------------------------------------------------------
#pragma pack(push, 4)
struct tTVPXP3ExtractionFilterInfo
{
    const tjs_uint SizeOfSelf; // structure size of tTVPXP3ExtractionFilterInfo itself
    const tjs_uint64 Offset;   // offset of the buffer data in uncompressed stream position
    void* Buffer;              // target data buffer
    const tjs_uint BufferSize; // buffer size in bytes pointed by "Buffer"
    const tjs_uint32 FileHash; // hash value of the file (since inteface v2)
    const ttstr& FileName;

    tTVPXP3ExtractionFilterInfo(tjs_uint64 offset,
                                void* buffer,
                                tjs_uint buffersize,
                                tjs_uint32 filehash,
                                const ttstr& filename)
      : Offset(offset),
        Buffer(buffer),
        BufferSize(buffersize),
        FileHash(filehash),
        FileName(filename),
        SizeOfSelf(sizeof(tTVPXP3ExtractionFilterInfo))
    {
        ;
    }
};
#pragma pack(pop)

typedef void (*tTVPXP3ArchiveExtractionFilter)(tTVPXP3ExtractionFilterInfo* info, tTJSVariant* ctx);
typedef tjs_int (*tTVPXP3ArchiveContentFilter)(const ttstr& filepath,
                                               const ttstr& archivename,
                                               tjs_uint64 filesize,
                                               tTJSVariant* ctx);

/*]*/
//---------------------------------------------------------------------------
void TVPSetXP3ArchiveExtractionFilter(tTVPXP3ArchiveExtractionFilter filter);
void TVPSetXP3ArchiveContentFilter(tTVPXP3ArchiveContentFilter filter);
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPXP3Archive  : XP3 ( TVP's native archive format ) Implmentation
//---------------------------------------------------------------------------
#define TVP_XP3_INDEX_ENCODE_METHOD_MASK 0x07
#define TVP_XP3_INDEX_ENCODE_RAW 0
#define TVP_XP3_INDEX_ENCODE_ZLIB 1

#define TVP_XP3_INDEX_CONTINUE 0x80

#define TVP_XP3_FILE_PROTECTED (1 << 31)

#define TVP_XP3_SEGM_ENCODE_METHOD_MASK 0x07
#define TVP_XP3_SEGM_ENCODE_RAW 0
#define TVP_XP3_SEGM_ENCODE_ZLIB 1

//---------------------------------------------------------------------------
struct tTVPXP3ArchiveSegment
{
    tjs_uint64 Start;   // start position in archive storage
    tjs_uint64 Offset;  // offset in in-archive storage (in uncompressed offset)
    tjs_uint64 OrgSize; // original segment (uncompressed) size
    tjs_uint64 ArcSize; // in-archive segment (compressed) size
    bool IsCompressed;  // is compressed ?
};
//---------------------------------------------------------------------------
class tTVPXP3Archive : public tTVPArchive
{
public:
    struct tArchiveItem
    {
        ttstr Name;
        ttstr StoredDigest;
        tjs_uint32 FileHash;
        tjs_uint64 OrgSize; // original ( uncompressed ) size
        tjs_uint64 ArcSize; // in-archive size
        bool HasMappedName = false;
        std::vector<tTVPXP3ArchiveSegment> Segments;
        // Hxv4 (hard cxdec) metadata bound from the archive's Hxv4 table.
        bool HasHxv4 = false;
        tjs_int64 Hxv4EntryId = 0;
        tjs_int64 Hxv4Key = 0;
        tjs_uint32 Hxv4LocalFlag = 0;
        KrCxdecFilter* Hxv4Filter = nullptr;
        bool Hxv4FilterFailed = false;
        bool operator<(const tArchiveItem& rhs) const { return this->Name < rhs.Name; }
    };

    struct tHxv4LookupKey
    {
        tjs_uint8 PathHash[8];
        tjs_uint8 FileHash[32];
        bool operator<(const tHxv4LookupKey& rhs) const
        {
            int cmp = memcmp(PathHash, rhs.PathHash, sizeof(PathHash));
            if (cmp != 0)
                return cmp < 0;
            return memcmp(FileHash, rhs.FileHash, sizeof(FileHash)) < 0;
        }
    };

    // Hxv4 bare-filename fallback index. A linear scan over Hxv4Lookup for
    // every failed bare-name probe is far too slow once KAG starts probing
    // extension/mask variants, so keep FileHash -> best entry in O(1).
    struct tHxv4FileKey
    {
        tjs_uint8 Bytes[32];
        bool operator==(const tHxv4FileKey& rhs) const
        {
            return std::memcmp(Bytes, rhs.Bytes, sizeof(Bytes)) == 0;
        }
    };
    struct tHxv4FileKeyHash
    {
        size_t operator()(const tHxv4FileKey& key) const
        {
            uint64_t h = 1469598103934665603ULL;
            for (size_t i = 0; i < sizeof(key.Bytes); ++i)
            {
                h ^= key.Bytes[i];
                h *= 1099511628211ULL;
            }
            return static_cast<size_t>(h);
        }
    };
    struct tHxv4FileBucket
    {
        tjs_uint Index;
        tjs_uint8 PathHash[8];
    };

    tjs_int Count = 0;

    std::vector<tArchiveItem> ItemVector;
    void Init(tTJSBinaryStream* st, tjs_int64 offset, bool normalizeName = true);

    // Hxv4 (hard cxdec) scheme and logical-name lookup.
    KrCxdecScheme* Hxv4Scheme = nullptr;
    std::map<tHxv4LookupKey, tjs_uint> Hxv4Lookup;
    std::unordered_map<tHxv4FileKey, tHxv4FileBucket, tHxv4FileKeyHash> Hxv4ByFileHash;
    std::vector<Cxdec::HxRecord> Hxv4Pending;
    std::mutex Hxv4Mutex;
    bool HasHxv4 = false;
    void ApplyHxv4Filter(tjs_uint index, tjs_uint64 offset, void* buffer, tjs_uint size);

protected:
    bool ResolveExtraIndex(const ttstr& name, tjs_uint& index) override;
    bool ResolveIndex(const ttstr& name, tjs_uint& index) override;

private:
    void HandleHxv4Chunk(tTJSBinaryStream* st,
                         tjs_uint64 base_offset,
                         const tjs_uint8* chunk,
                         tjs_uint chunk_size);
    void BindHxv4Entries();

public:
    tTVPXP3Archive(const ttstr& name, int) : tTVPArchive(name) {}
    tTVPXP3Archive(const ttstr& name,
                   tTJSBinaryStream* st = nullptr,
                   tjs_int64 offset = -1,
                   bool normalizeFileName = true);
    ~tTVPXP3Archive();

    static tTVPArchive* Create(const ttstr& name,
                               tTJSBinaryStream* st = nullptr,
                               bool normalizeFileName = true);

    tjs_uint GetCount() { return Count; }
    const ttstr& GetName(tjs_uint idx) const { return ItemVector[idx].Name; }
    tjs_uint32 GetFileHash(tjs_uint idx) const { return ItemVector[idx].FileHash; }
    ttstr GetName(tjs_uint idx) { return ItemVector[idx].Name; }

    const ttstr& GetName() const { return ArchiveName; }

    tTJSBinaryStream* CreateStreamByIndex(tjs_uint idx);

private:
    static bool FindChunk(const tjs_uint8* data,
                          const tjs_uint8* name,
                          tjs_uint& start,
                          tjs_uint& size);
    static tjs_int16 ReadI16FromMem(const tjs_uint8* mem);
    static tjs_int32 ReadI32FromMem(const tjs_uint8* mem);
    static tjs_int64 ReadI64FromMem(const tjs_uint8* mem);
};
//---------------------------------------------------------------------------

extern tjs_uint TVPSegmentCacheLimit; // XP3 segment cache limit, in bytes.

//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPXP3ArchiveStream  : XP3 In-Archive Stream Implmentation
//---------------------------------------------------------------------------
class tTVPSegmentData;
class tTVPXP3ArchiveStream : public tTJSBinaryStream
{
    tTVPXP3Archive* Owner;

    tjs_int StorageIndex; // index in archive

    std::vector<tTVPXP3ArchiveSegment>* Segments;
    tTJSBinaryStream* Stream;
    tjs_uint64 OrgSize; // original storage size

    tjs_int CurSegmentNum;
    tTVPXP3ArchiveSegment* CurSegment;
    // currently opened segment ( NULL for not opened )

    tjs_int LastOpenedSegmentNum;

    tjs_uint64 CurPos; // current position in absolute file position

    tjs_uint64 SegmentRemain; // remain bytes in current segment
    tjs_uint64 SegmentPos;    // offset from current segment's start

    tTVPSegmentData* SegmentData; // uncompressed segment data

    bool SegmentOpened;
    tTJSVariant FilterContext;

public:
    tTVPXP3ArchiveStream(tTVPXP3Archive* owner,
                         tjs_int storageindex,
                         std::vector<tTVPXP3ArchiveSegment>* segments,
                         tTJSBinaryStream* stream,
                         tjs_uint64 orgsize);
    ~tTVPXP3ArchiveStream();
    tTJSVariant& GetFilterContext() { return FilterContext; }

private:
    void EnsureSegment();                // ensure accessing to current segment
    void SeekToPosition(tjs_uint64 pos); // open segment at 'pos' and seek
    bool OpenNextSegment();

public:
    tjs_uint64 Seek(tjs_int64 offset, tjs_int whence);
    tjs_uint Read(void* buffer, tjs_uint read_size);
    tjs_uint Write(const void* buffer, tjs_uint write_size);
    bool Flush() { return false; };
    const std::string GetFileName();
    tjs_uint64 GetSize();
};
//---------------------------------------------------------------------------

#endif
