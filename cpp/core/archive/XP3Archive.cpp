//---------------------------------------------------------------------------
/*
    TVP2 ( T Visual Presenter 2 )  A script authoring tool
    Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

    See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// XP3 virtual file system support
//---------------------------------------------------------------------------

#include "tjsCommHead.h"
#include "XP3Archive.h"

#ifdef _KRKRWGPU3_ANDROID
#include <android/log.h>
#endif

#include "TVPSystem.h"
#include "TVPMsg.h"
#include "TVPDebug.h"
#include "TVPEvent.h"
#include "UtilStreams.h"
#include "TVPArchive.h"
#include "PlatformMutex.h"
#include "CxdecBootstrap.h"
#include "md5.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <zlib.h>

namespace
{
// LookupHashes is called once per archive for the same logical name while
// probing the Hxv4 project archives; cache the last computed candidates.
struct tHxv4LookupMemo
{
    KrCxdecScheme* Scheme = nullptr;
    std::string Name;
    bool Found = false;
    std::vector<Cxdec::LookupCandidate> Candidates;
};
thread_local tHxv4LookupMemo gHxv4LookupMemo;

const std::vector<Cxdec::LookupCandidate>* LookupHashesCached(KrCxdecScheme* scheme,
                                                              const std::string& name)
{
    tHxv4LookupMemo& memo = gHxv4LookupMemo;
    if (memo.Scheme == scheme && memo.Name == name)
        return memo.Found ? &memo.Candidates : nullptr;
    memo.Scheme = scheme;
    memo.Name = name;
    memo.Found = Cxdec::Runtime::LookupHashes(scheme, name, memo.Candidates);
    return memo.Found ? &memo.Candidates : nullptr;
}

// Hxv4 maps file names through the synthetic Unicode name derived from the
// entry id: each 14-bit group becomes a BMP character starting at U+5000.
std::string Hxv4SyntheticName(uint32_t hash)
{
    std::string out;
    do
    {
        const uint32_t cp = (hash & 0x3fff) + 0x5000;
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        hash >>= 14;
    } while (hash != 0);
    return out;
}

void CxdecLog(const std::string& msg)
{
    TVPAddLog(ttstr(msg));
}
} // namespace

//---------------------------------------------------------------------------
// archive filter related
//---------------------------------------------------------------------------
static tTVPXP3ArchiveExtractionFilter TVPXP3ArchiveExtractionFilter = nullptr;
void TVPSetXP3ArchiveExtractionFilter(tTVPXP3ArchiveExtractionFilter filter)
{
    TVPXP3ArchiveExtractionFilter = filter;
}

static tTVPXP3ArchiveContentFilter TVPXP3ArchiveContentFilter = nullptr;
void TVPSetXP3ArchiveContentFilter(tTVPXP3ArchiveContentFilter filter)
{
    TVPXP3ArchiveContentFilter = filter;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPXP3Archive
//---------------------------------------------------------------------------
/*
    TVP XPK3 virtual file system support. (in short : XP3)
    TVP supports no longer archive type of "XPK1/XPK2"
    ( XPK1/XPK2 is used by TVP ver under 0.9x ).

    here word "in-archive" is used for the storages which are contained in
    archive.
*/

static bool TVPAllowExtractProtectedStorage = true;

//---------------------------------------------------------------------------
static bool TVPGetXP3ArchiveOffset(tTJSBinaryStream* st,
                                   const ttstr name,
                                   tjs_uint64& offset,
                                   bool raise)
{
    st->SetPosition(0);
    tjs_uint8 mark[11 + 1];
    static tjs_uint8 XP3Mark1[] = {0x58 /*'X'*/,  0x50 /*'P'*/,  0x33 /*'3'*/,
                                   0x0d /*'\r'*/, 0x0a /*'\n'*/, 0x20 /*' '*/,
                                   0x0a /*'\n'*/, 0x1a /*EOF*/,  0xff /* sentinel */};
    static tjs_uint8 XP3Mark2[] = {0x8b, 0x67, 0x01, 0xff /* sentinel */};

    // XP3 header mark contains:
    // 1. line feed and carriage return to detect corruption by unnecessary
    //    line-feeds convertion
    // 2. 1A EOF mark which indicates file's text readable header ending.
    // 3. 8B67 KANJI-CODE to detect curruption by unnecessary code convertion
    // 4. 01 file structure version and character coding
    //    higher 4 bits are file structure version, currently 0.
    //    lower 4 bits are character coding, currently 1, is BMP 16bit Unicode.

    static tjs_uint8 XP3Mark[11 + 1];
    // +1: I was warned by CodeGuard that the code will do
    // access overrun... because a number of 11 is not aligned by DWORD,
    // and the processor may read the value of DWORD at last of this array
    // from offset 8. Then the last 1 byte would cause a fail.
    static bool DoInit = true;
    if (DoInit)
    {
        // the XP3 header above is splitted into two part; to avoid
        // mis-finding of the header in the program's initialized data area.
        DoInit = false;
        memcpy(XP3Mark, XP3Mark1, 8);
        memcpy(XP3Mark + 8, XP3Mark2, 3);
        // here joins it.
    }

    mark[0] = 0; // sentinel
    st->ReadBuffer(mark, 11);
    if (mark[0] == 0x4d /*'M'*/ && mark[1] == 0x5a /*'Z'*/)
    {
        // "MZ" is a mark of Win32/DOS executables,
        // TVP searches the first mark of XP3 archive
        // in the executeble file.
        bool found = false;

        offset = 16;
        st->SetPosition(16);

        // XP3 mark must be aligned by a paragraph ( 16 bytes )
        const tjs_uint one_read_size = 256 * 1024;
        tjs_uint read;
        tjs_uint8* buffer = new tjs_uint8[one_read_size]; // read 256kbytes at once

        while (0 != (read = st->Read(buffer, one_read_size)))
        {
            tjs_uint p = 0;
            while (p < read)
            {
                if (!memcmp(XP3Mark, buffer + p, 11))
                {
                    // found the mark
                    offset += p;
                    found = true;
                    break;
                }
                p += 16;
            }
            if (found)
                break;
            offset += one_read_size;
        }
        delete[] buffer;
        if (!found)
        {
            if (raise)
                TVPThrowExceptionMessage(TVPCannotUnbindXP3EXE, name);
            else
                return false;
        }
    }
    else if (!memcmp(XP3Mark, mark, 11))
    {
        // XP3 mark found
        offset = 0;
    }
    else
    {
        if (raise)
        {
            ttstr msg(TVPCannotFindXP3Mark);
            TVPThrowExceptionMessage(msg.c_str(), name);
            // TVPThrowExceptionMessage(TVPCannotFindXP3Mark, name);
        }
        return false;
    }

    return true;
}
//---------------------------------------------------------------------------
static bool TVPIsXP3Archive(const ttstr& name)
{
    tTVPStreamHolder holder(name);
    try
    {
        tjs_uint64 offset;
        return TVPGetXP3ArchiveOffset(holder.Get(), name, offset, false);
    }
    catch (...)
    {
        return false;
    }
}

namespace
{
ttstr ReadXP3MappedName(const tjs_uint8* record, tjs_uint size)
{
    if (!record || size < 6)
        return {};
    const tjs_uint length = static_cast<tjs_uint>(record[4]) |
                            (static_cast<tjs_uint>(record[5]) << 8);
    if (!length || length > (size - 6) / 2)
        return {};
    std::vector<tjs_uint16> units(length + 1, 0);
    const tjs_uint8* utf16 = record + 6;
    for (tjs_uint i = 0; i < length; ++i)
    {
        units[i] = static_cast<tjs_uint16>(utf16[2 * i]) |
                   (static_cast<tjs_uint16>(utf16[2 * i + 1]) << 8);
        if (!units[i] && i + 1 != length)
            return {};
    }
    return TVPStringFromBMPUnicode(units.data(), static_cast<tjs_int>(length));
}

// eliF pairs the authored path with a File.info name containing the MD5 of
// its lowercase UTF-16LE bytes. Patch archives can give every file hash zero.
ttstr XP3PathDigest(const ttstr& name)
{
    const ttstr lower = name.AsLowerCase();
    const tjs_int64 units = TVPUtf8ToWideCharString(lower.c_str(), nullptr);
    if (units < 0)
        return {};
    std::vector<tjs_wchar> wide(static_cast<size_t>(units) + 1, 0);
    if (units > 0 &&
        TVPUtf8ToWideCharString(lower.c_str(), wide.data()) != units)
        return {};
    std::vector<tjs_uint8> bytes;
    bytes.reserve(static_cast<size_t>(units) * 2);
    for (tjs_int64 i = 0; i < units; ++i)
    {
        const tjs_uint16 code = static_cast<tjs_uint16>(wide[static_cast<size_t>(i)]);
        bytes.push_back(static_cast<tjs_uint8>(code & 0xff));
        bytes.push_back(static_cast<tjs_uint8>(code >> 8));
    }

    md5_state_t state;
    md5_byte_t digest[16];
    md5_init(&state);
    md5_append(&state, bytes.data(), static_cast<int>(bytes.size()));
    md5_finish(&state, digest);

    const char hex[] = "0123456789abcdef";
    char key[33] = {};
    for (size_t i = 0; i < sizeof(digest); ++i)
    {
        key[2 * i] = hex[digest[i] >> 4];
        key[2 * i + 1] = hex[digest[i] & 15];
    }
    return ttstr(key);
}
} // namespace

//---------------------------------------------------------------------------
void tTVPXP3Archive::Init(tTJSBinaryStream* st, tjs_int64 off, bool normalizeName)
{
    tjs_uint64 offset = off;

    tjs_uint8* indexdata = NULL;

    static const tjs_uint8 cn_File[] = {0x46 /*'F'*/, 0x69 /*'i'*/, 0x6c /*'l'*/, 0x65 /*'e'*/};
    static const tjs_uint8 cn_info[] = {0x69 /*'i'*/, 0x6e /*'n'*/, 0x66 /*'f'*/, 0x6f /*'o'*/};
    static const tjs_uint8 cn_segm[] = {0x73 /*'s'*/, 0x65 /*'e'*/, 0x67 /*'g'*/, 0x6d /*'m'*/};
    static const tjs_uint8 cn_adlr[] = {0x61 /*'a'*/, 0x64 /*'d'*/, 0x6c /*'l'*/, 0x72 /*'r'*/};
    static const tjs_uint8 cn_hnfn[] = {0x68 /*'h'*/, 0x6e /*'n'*/, 0x66 /*'f'*/, 0x6e /*'n'*/};
    static const tjs_uint8 cn_eliF[] = {'e', 'l', 'i', 'F'};
    static const tjs_uint8 cn_Hxv4[] = {'H', 'x', 'v', '4'};

    TVPAddLog(
        TVPFormatMessage(TVPInfoTryingToReadXp3VirtualFileSystemInformationFrom, ArchiveName));

    int segmentcount = 0;
    // XP3 v3 stores real names in top-level hnfn chunks while File.info
    // contains an opaque name. Different files can share the same content
    // hash, and the mappings can span continued index blocks, so retain every
    // name in archive order instead of overwriting it by hash.
    struct tXP3FilenameMappings
    {
        std::vector<ttstr> Names;
        size_t Next = 0;
    };
    std::map<tjs_uint32, tXP3FilenameMappings> filenameMap;
    std::map<ttstr, ttstr> pathsByDigest;
    try
    {
        // retrieve archive offset
        if (off < 0)
            TVPGetXP3ArchiveOffset(st, ArchiveName, offset, true);

        // read index position and seek
        st->SetPosition(11 + offset);

        // read all XP3 indices
        while (true)
        {
            if (indexdata)
                delete[] indexdata;

            tjs_uint64 index_ofs = st->ReadI64LE();
#ifdef _KRKRWGPU3_ANDROID
            __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-xp3",
                                "%s index_ofs=%llu (0x%llx)", ArchiveName.AsStdString().c_str(),
                                (unsigned long long)index_ofs, (unsigned long long)index_ofs);
#endif
            // Hxv4 archives commonly store 0x17 in the normal index-offset field.
            // The real index offset is the qword at archive offset 0x20 (the
            // pointer block starts at 0x17 and its payload qword sits at +9).
            if (index_ofs == 0x17)
            {
                st->SetPosition(offset + 0x20);
                index_ofs = st->ReadI64LE();
            }
            st->SetPosition(index_ofs + offset);

            // read index to memory
            tjs_uint8 index_flag;
            st->ReadBuffer(&index_flag, 1);
            tjs_uint index_size;

            if ((index_flag & TVP_XP3_INDEX_ENCODE_METHOD_MASK) == TVP_XP3_INDEX_ENCODE_ZLIB)
            {
                // compressed index
                tjs_uint64 compressed_size = st->ReadI64LE();
                tjs_uint64 r_index_size = st->ReadI64LE();

                if ((tjs_uint)compressed_size != compressed_size ||
                    (tjs_uint)r_index_size != r_index_size)
                    TVPThrowExceptionMessage(TVPReadError);
                // too large to handle, or corrupted
                index_size = (tjs_int)r_index_size;
                indexdata = new tjs_uint8[index_size];
                tjs_uint8* compressed = new tjs_uint8[(tjs_uint)compressed_size];
                try
                {
                    st->ReadBuffer(compressed, (tjs_uint)compressed_size);

                    unsigned long destlen = (unsigned long)index_size;

                    int result =
                        uncompress(/* uncompress from zlib */
                                   (unsigned char*)indexdata, &destlen, (unsigned char*)compressed,
                                   (unsigned long)compressed_size);
                    if (result != Z_OK || destlen != (unsigned long)index_size)
                        TVPThrowExceptionMessage(TVPUncompressionFailed);
                }
                catch (...)
                {
                    delete[] compressed;
                    throw;
                }
                delete[] compressed;
            }
            else if ((index_flag & TVP_XP3_INDEX_ENCODE_METHOD_MASK) == TVP_XP3_INDEX_ENCODE_RAW)
            {
                // uncompressed index
                tjs_uint64 r_index_size = st->ReadI64LE();
                if ((tjs_uint)r_index_size != r_index_size)
                    TVPThrowExceptionMessage(TVPReadError);
                // too large to handle or corrupted
                index_size = (tjs_uint)r_index_size;
                indexdata = new tjs_uint8[index_size];
                st->ReadBuffer(indexdata, index_size);
            }
            else
            {
                // unknown encode method
                TVPThrowExceptionMessage(TVPReadError);
            }

            // Collect v3 hash-to-filename mappings before parsing File chunks;
            // hnfn chunks are not guaranteed to precede File chunks.
            tjs_uint ch_hnfn_start = 0;
            tjs_uint ch_hnfn_size = index_size;
            for (;;)
            {
                if (!FindChunk(indexdata, cn_hnfn, ch_hnfn_start, ch_hnfn_size))
                    break;
                const ttstr mappedName =
                    ReadXP3MappedName(indexdata + ch_hnfn_start, ch_hnfn_size);
                if (!mappedName.IsEmpty())
                {
                    const tjs_uint32 hash =
                        static_cast<tjs_uint32>(ReadI32FromMem(indexdata + ch_hnfn_start));
                    filenameMap[hash].Names.push_back(mappedName);
                }
                ch_hnfn_start += ch_hnfn_size;
                ch_hnfn_size = index_size - ch_hnfn_start;
            }

            // read index information from memory
            tjs_uint ch_file_start = 0;
            tjs_uint ch_file_size = index_size;
            // Count = 0;
            for (;;)
            {
                // find 'File' chunk
                if (!FindChunk(indexdata, cn_File, ch_file_start, ch_file_size))
                    break; // not found

                // find 'info' sub-chunk
                tjs_uint ch_info_start = ch_file_start;
                tjs_uint ch_info_size = ch_file_size;
                if (!FindChunk(indexdata, cn_info, ch_info_start, ch_info_size))
                    TVPThrowExceptionMessage(TVPReadError);

                // read info sub-chunk
                tArchiveItem item;
                tjs_uint32 flags = ReadI32FromMem(indexdata + ch_info_start + 0);
                if (!TVPAllowExtractProtectedStorage && (flags & TVP_XP3_FILE_PROTECTED))
                    TVPThrowExceptionMessage(TVPSpecifiedStorageHadBeenProtected);
                item.OrgSize = ReadI64FromMem(indexdata + ch_info_start + 4);
                item.ArcSize = ReadI64FromMem(indexdata + ch_info_start + 12);

                tjs_int len = ReadI16FromMem(indexdata + ch_info_start + 20);
                ttstr name = TVPStringFromBMPUnicode(
                    (const tjs_uint16*)(indexdata + ch_info_start + 22), len);
                item.Name = name;

                // find 'segm' sub-chunk
                // Each of in-archive storages can be splitted into some
                // segments. Each segment can be compressed or uncompressed
                // independently. segments can share partial area of archive
                // storage. ( this is used for OggVorbis' VQ code book sharing )
                tjs_uint ch_segm_start = ch_file_start;
                tjs_uint ch_segm_size = ch_file_size;
                if (!FindChunk(indexdata, cn_segm, ch_segm_start, ch_segm_size))
                    TVPThrowExceptionMessage(TVPReadError);

                // read segm sub-chunk
                tjs_int segment_count = ch_segm_size / 28;
                tjs_uint64 offset_in_archive = 0;
                for (tjs_int i = 0; i < segment_count; i++)
                {
                    tjs_uint pos_base = i * 28 + ch_segm_start;
                    tTVPXP3ArchiveSegment seg;
                    tjs_uint32 flags = ReadI32FromMem(indexdata + pos_base);

                    if ((flags & TVP_XP3_SEGM_ENCODE_METHOD_MASK) == TVP_XP3_SEGM_ENCODE_RAW)
                        seg.IsCompressed = false;
                    else if ((flags & TVP_XP3_SEGM_ENCODE_METHOD_MASK) == TVP_XP3_SEGM_ENCODE_ZLIB)
                        seg.IsCompressed = true;
                    else
                        TVPThrowExceptionMessage(TVPReadError); // unknown encode method

                    seg.Start = ReadI64FromMem(indexdata + pos_base + 4) + offset;
                    // data offset in archive
                    seg.Offset = offset_in_archive; // offset in in-archive storage
                    seg.OrgSize = ReadI64FromMem(indexdata + pos_base + 12); // original size
                    seg.ArcSize = ReadI64FromMem(indexdata + pos_base + 20); // archived size
                    item.Segments.push_back(seg);
                    offset_in_archive += seg.OrgSize;
                    segmentcount++;
                }

                // find 'aldr' sub-chunk
                tjs_uint ch_adlr_start = ch_file_start;
                tjs_uint ch_adlr_size = ch_file_size;
                if (!FindChunk(indexdata, cn_adlr, ch_adlr_start, ch_adlr_size))
                    TVPThrowExceptionMessage(TVPReadError);

                // read 'aldr' sub-chunk
                item.FileHash = ReadI32FromMem(indexdata + ch_adlr_start);

                const auto mappedName = filenameMap.find(item.FileHash);
                if (mappedName != filenameMap.end() &&
                    mappedName->second.Next < mappedName->second.Names.size())
                {
                    item.Name = mappedName->second.Names[mappedName->second.Next++];
                    item.HasMappedName = true;
                }
                if (normalizeName)
                    NormalizeInArchiveStorageName(item.Name);

                // push information
                ItemVector.push_back(item);

                // to next file
                ch_file_start += ch_file_size;
                ch_file_size = index_size - ch_file_start;
                Count++;
            }

            // eliF chunks map path digests to authored paths; they may appear
            // after the File entries or in a later index block.
            tjs_uint ch_elif_start = 0;
            tjs_uint ch_elif_size = index_size;
            for (;;)
            {
                if (!FindChunk(indexdata, cn_eliF, ch_elif_start, ch_elif_size))
                    break;
                const ttstr mappedName =
                    ReadXP3MappedName(indexdata + ch_elif_start, ch_elif_size);
                if (!mappedName.IsEmpty())
                    pathsByDigest.emplace(XP3PathDigest(mappedName), mappedName);
                ch_elif_start += ch_elif_size;
                ch_elif_size = index_size - ch_elif_start;
            }

            // Hxv4: an encrypted lookup table stored as a top-level index chunk
            // (offset/size point into the archive file). Parse it greedily; the
            // entry names are bound after all index blocks are read.
            {
                tjs_uint ch_hxv4_start = 0;
                tjs_uint ch_hxv4_size = index_size;
                while (FindChunk(indexdata, cn_Hxv4, ch_hxv4_start, ch_hxv4_size))
                {
                    HandleHxv4Chunk(st, offset, indexdata + ch_hxv4_start, ch_hxv4_size);
                    ch_hxv4_start += ch_hxv4_size;
                    if (ch_hxv4_start >= index_size)
                        break;
                    ch_hxv4_size = index_size - ch_hxv4_start;
                }
            }

            if (!(index_flag & TVP_XP3_INDEX_CONTINUE))
                break; // continue reading index when the bit sets
        }

        // Mapped files take precedence over literal placeholders with the
        // same lookup name, including when enumerating original-case names.
        const auto lookupName = [normalizeName](ttstr name)
        {
            if (!normalizeName)
                NormalizeInArchiveStorageName(name);
            return name;
        };
        std::set<ttstr> mappedNames;
        for (auto& item : ItemVector)
        {
            // The eliF table can follow its File entries in a later index.
            if (!pathsByDigest.empty() && !item.HasMappedName && item.Name.GetLen() == 32)
            {
                const auto found = pathsByDigest.find(item.Name.AsLowerCase());
                if (found != pathsByDigest.end())
                {
                    item.StoredDigest = found->first;
                    item.Name = found->second;
                    if (normalizeName)
                        NormalizeInArchiveStorageName(item.Name);
                    item.HasMappedName = true;
                }
            }
            if (item.HasMappedName)
                mappedNames.insert(lookupName(item.Name));
        }
        if (!mappedNames.empty())
        {
            ItemVector.erase(std::remove_if(ItemVector.begin(), ItemVector.end(),
                                            [&](const tArchiveItem& item)
                                            {
                                                return !item.HasMappedName &&
                                                       mappedNames.count(
                                                           lookupName(item.Name)) != 0;
                                            }),
                             ItemVector.end());
        }
        Count = static_cast<tjs_int>(ItemVector.size());

        // sort item vector by its name (required for tTVPArchive specification)
        if (normalizeName)
            std::stable_sort(ItemVector.begin(), ItemVector.end());

        // Register the on-disk names against their final stream indices.
        if (!pathsByDigest.empty())
        {
            for (tjs_uint i = 0; i < ItemVector.size(); ++i)
            {
                const ttstr& digest = ItemVector[i].StoredDigest;
                if (!digest.IsEmpty())
                    AddLookupAlias(digest, i);
            }
        }

        BindHxv4Entries();
    }
    catch (...)
    {
        if (indexdata)
            delete[] indexdata;
        delete st;
        TVPAddLog((const tjs_char*)TVPInfoFailed);
        throw;
    }
    if (indexdata)
        delete[] indexdata;
    delete st;

#ifdef _KRKRWGPU3_ANDROID
    {
        std::string log = std::string("FILES count=") + std::to_string(Count) + " |";
        for (size_t i = 0; i < ItemVector.size() && i < 40; i++)
        {
            log += " " + ItemVector[i].Name.AsStdString();
        }
        // 顺带标记 override 相关文件是否存在
        bool hasOverride = false;
        for (auto& it : ItemVector)
            if (it.Name.AsStdString().find("override") != std::string::npos)
                hasOverride = true;
        log += " | override=" + std::string(hasOverride ? "YES" : "NO");
        __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-xp3", "%s", log.c_str());
    }
#endif

    TVPAddLog(TVPFormatMessage(TVPInfoDoneWithContains, ttstr(Count), ttstr(segmentcount)));
}

//---------------------------------------------------------------------------
tTVPXP3Archive::tTVPXP3Archive(const ttstr& name,
                               tTJSBinaryStream* st,
                               tjs_int64 offset,
                               bool normalizeFileName)
  : tTVPArchive(name)
{
    if (!st)
        st = TVPCreateStream(name);
    Init(st, offset, normalizeFileName);
}
//---------------------------------------------------------------------------
tTVPXP3Archive::~tTVPXP3Archive()
{
    for (auto& item : ItemVector)
    {
        if (item.Hxv4Filter)
        {
            Cxdec::Runtime::FreeFilter(item.Hxv4Filter);
            item.Hxv4Filter = nullptr;
        }
    }
    // Hxv4Scheme is owned by CxdecBootstrap's process-wide cache.
    Hxv4Scheme = nullptr;
    TVPFreeArchiveHandlePoolByPointer(this);
}

//---------------------------------------------------------------------------
void tTVPXP3Archive::HandleHxv4Chunk(tTJSBinaryStream* st,
                                     tjs_uint64 base_offset,
                                     const tjs_uint8* chunk,
                                     tjs_uint chunk_size)
{
    if (!Cxdec::Runtime::IsAvailable() || chunk == nullptr || chunk_size < 14)
        return;
    const tjs_int64 raw_offset = ReadI64FromMem(chunk);
    const tjs_uint32 data_size = static_cast<tjs_uint32>(ReadI32FromMem(chunk + 8));
    const tjs_uint16 flags = static_cast<tjs_uint16>(ReadI16FromMem(chunk + 12));
    if (raw_offset < 0 || data_size > (512u * 1024u * 1024u))
    {
        CxdecLog("[cxdec] Hxv4 chunk has invalid descriptor");
        return;
    }
    if (!Hxv4Scheme)
    {
        // Use the process-wide cached scheme so multiple archives in the same
        // game share one EXE analysis / Argon2i derivation.
        Hxv4Scheme = CxdecBootstrap::ProjectScheme();
        if (!Hxv4Scheme)
            return;
    }

    std::vector<uint8_t> blob(data_size);
    const tjs_uint64 saved_pos = st->GetPosition();
    try
    {
        st->SetPosition(base_offset + static_cast<tjs_uint64>(raw_offset));
        if (data_size != 0)
            st->ReadBuffer(blob.data(), data_size);
        st->SetPosition(saved_pos);
    }
    catch (...)
    {
        try
        {
            st->SetPosition(saved_pos);
        }
        catch (...)
        {
        }
        CxdecLog("[cxdec] Hxv4 table read failed");
        return;
    }
    std::vector<Cxdec::HxRecord> records;
    std::string err;
    if (!Cxdec::Runtime::ReadIndex(Hxv4Scheme, blob.data(), blob.size(), flags, records, &err))
    {
        CxdecLog("[cxdec] Hxv4 table decrypt failed: " + err);
        return;
    }
    Hxv4Pending.insert(Hxv4Pending.end(), records.begin(), records.end());
}

//---------------------------------------------------------------------------
void tTVPXP3Archive::BindHxv4Entries()
{
    if (Hxv4Pending.empty())
        return;

    std::unordered_map<std::string, const Cxdec::HxRecord*> bySynthetic;
    bySynthetic.reserve(Hxv4Pending.size());
    for (const auto& rec : Hxv4Pending)
    {
        const std::string synth = Hxv4SyntheticName(static_cast<uint32_t>(rec.EntryId));
        bySynthetic.emplace(synth, &rec);
    }

    tjs_uint bound = 0;
    for (tjs_uint i = 0; i < ItemVector.size(); ++i)
    {
        tArchiveItem& item = ItemVector[i];
        const auto found = bySynthetic.find(item.Name.AsStdString());
        if (found == bySynthetic.end())
            continue;
        const Cxdec::HxRecord& rec = *found->second;
        item.HasHxv4 = true;
        item.Hxv4EntryId = rec.EntryId;
        item.Hxv4Key = rec.Key;
        item.Hxv4LocalFlag = rec.LocalFlag;
        tHxv4LookupKey key{};
        std::memcpy(key.PathHash, rec.PathHash, sizeof(key.PathHash));
        std::memcpy(key.FileHash, rec.FileHash, sizeof(key.FileHash));
        Hxv4Lookup[key] = i;
        tHxv4FileKey fileKey{};
        std::memcpy(fileKey.Bytes, rec.FileHash, sizeof(fileKey.Bytes));
        auto fileIt = Hxv4ByFileHash.find(fileKey);
        if (fileIt == Hxv4ByFileHash.end())
        {
            tHxv4FileBucket bucket{};
            bucket.Index = i;
            std::memcpy(bucket.PathHash, rec.PathHash, sizeof(bucket.PathHash));
            Hxv4ByFileHash.emplace(fileKey, bucket);
        }
        else if (std::memcmp(rec.PathHash, fileIt->second.PathHash, sizeof(rec.PathHash)) < 0)
        {
            fileIt->second.Index = i;
            std::memcpy(fileIt->second.PathHash, rec.PathHash, sizeof(rec.PathHash));
        }
        ++bound;
    }
    Hxv4Pending.clear();
    if (bound != 0)
    {
        HasHxv4 = true;
        CxdecLog("[cxdec] Hxv4 table bound " + std::to_string(bound) + " entries");
    }
    else
    {
        Hxv4Lookup.clear();
        Hxv4ByFileHash.clear();
    }
}

//---------------------------------------------------------------------------
void tTVPXP3Archive::ApplyHxv4Filter(tjs_uint index,
                                     tjs_uint64 offset,
                                     void* buffer,
                                     tjs_uint size)
{
    if (index >= ItemVector.size())
        return;
    tArchiveItem& item = ItemVector[index];
    if (!item.HasHxv4 || item.Hxv4FilterFailed || buffer == nullptr || size == 0)
        return;
    std::lock_guard<std::mutex> lock(Hxv4Mutex);
    if (!item.Hxv4Filter)
    {
        if (!Hxv4Scheme)
        {
            item.Hxv4FilterFailed = true;
            return;
        }
        std::string err;
        item.Hxv4Filter = Cxdec::Runtime::CreateFilter(
            Hxv4Scheme, item.Hxv4EntryId, item.Hxv4Key, item.Hxv4LocalFlag, &err);
        if (!item.Hxv4Filter)
        {
            item.Hxv4FilterFailed = true;
            CxdecLog("[cxdec] Hxv4 filter derivation failed: " + err);
            return;
        }
    }
    Cxdec::Runtime::ApplyFilter(item.Hxv4Filter, offset, buffer, size);
}

//---------------------------------------------------------------------------
bool tTVPXP3Archive::ResolveIndex(const ttstr& name, tjs_uint& index)
{
    // Hxv4 logical names must resolve through the hash table before literal
    // index names: data.xp3 can contain a plaintext decoy entry named
    // "startup.tjs" alongside the real encrypted hash-addressed entry.
    if (HasHxv4 && !Hxv4Lookup.empty() && ResolveExtraIndex(name, index))
        return true;
    return tTVPArchive::ResolveIndex(name, index);
}

//---------------------------------------------------------------------------
bool tTVPXP3Archive::ResolveExtraIndex(const ttstr& name, tjs_uint& index)
{
    if (Hxv4Lookup.empty() || !Hxv4Scheme)
        return false;
    ttstr normalized(name);
    NormalizeInArchiveStorageName(normalized);
    const std::string nm = normalized.AsStdString();
    if (nm.empty())
        return false;
    const std::vector<Cxdec::LookupCandidate>* candidates = LookupHashesCached(Hxv4Scheme, nm);
    if (!candidates || candidates->empty())
        return false;
    for (const auto& candidate : *candidates)
    {
        tHxv4LookupKey key{};
        std::memcpy(key.PathHash, candidate.PathHash, sizeof(key.PathHash));
        std::memcpy(key.FileHash, candidate.FileHash, sizeof(key.FileHash));
        const auto found = Hxv4Lookup.find(key);
        if (found != Hxv4Lookup.end())
        {
            index = found->second;
            return true;
        }
    }
    // KiriKiri's auto-path search resolves a bare base name against files in
    // archive subdirectories (e.g. main/Config.tjs). Hxv4 entries hide their
    // logical directory in pathHash, so match the filename hash across this
    // archive when the lookup has no directory component.
    if (nm.find('/') == std::string::npos)
    {
        tHxv4FileKey fileKey{};
        std::memcpy(fileKey.Bytes, candidates->front().FileHash, sizeof(fileKey.Bytes));
        const auto found = Hxv4ByFileHash.find(fileKey);
        if (found != Hxv4ByFileHash.end())
        {
            index = found->second.Index;
            return true;
        }
    }
    return false;
}

tTVPArchive* tTVPXP3Archive::Create(const ttstr& name, tTJSBinaryStream* st, bool normalizeFileName)
{
    bool refStream = st;
    if (!st)
    {
        st = TVPCreateStream(name);
    }
    tjs_uint64 offset;
    if (!TVPGetXP3ArchiveOffset(st, name, offset, false))
    {
        if (!refStream)
            delete st;
        return nullptr;
    }
    return new tTVPXP3Archive(name, st, offset, normalizeFileName);
}

//---------------------------------------------------------------------------
tTJSBinaryStream* tTVPXP3Archive::CreateStreamByIndex(tjs_uint idx)
{
    if (idx >= ItemVector.size())
        TVPThrowExceptionMessage(TVPReadError);

    tArchiveItem& item = ItemVector[idx];

    tTJSBinaryStream* stream = TVPGetCachedArchiveHandle(this, ArchiveName);

    tTVPXP3ArchiveStream* out;
    try
    {
        out = new tTVPXP3ArchiveStream(this, idx, &(item.Segments), stream, item.OrgSize);
        if (TVPXP3ArchiveContentFilter)
        {
            tjs_int result = TVPXP3ArchiveContentFilter(item.Name, ArchiveName, item.OrgSize,
                                                        &out->GetFilterContext());
#define XP3_CONTENT_FILTER_FETCH_FULLDATA 1
            if (result == XP3_CONTENT_FILTER_FETCH_FULLDATA)
            {
                tTVPMemoryStream* memstr = new tTVPMemoryStream();
                memstr->SetSize(item.OrgSize);
                out->ReadBuffer(memstr->GetInternalBuffer(), item.OrgSize);
                delete out;
                return memstr;
            }
        }
    }
    catch (...)
    {
        TVPReleaseCachedArchiveHandle(this, stream);
        throw;
    }

    return out;
}
//---------------------------------------------------------------------------
bool tTVPXP3Archive::FindChunk(const tjs_uint8* data,
                               const tjs_uint8* name,
                               tjs_uint& start,
                               tjs_uint& size)
{
    tjs_uint start_save = start;
    tjs_uint size_save = size;

    tjs_uint pos = 0;
    while (pos < size)
    {
        bool found = !memcmp(data + start, name, 4);
        start += 4;
        tjs_uint64 r_size = ReadI64FromMem(data + start);
        start += 8;
        tjs_uint size_chunk = (tjs_uint)r_size;
        if (size_chunk != r_size)
            TVPThrowExceptionMessage(TVPReadError);
        if (found)
        {
            // found
            size = size_chunk;
            return true;
        }
        start += size_chunk;
        pos += size_chunk + 4 + 8;
    }

    start = start_save;
    size = size_save;
    return false;
}
//---------------------------------------------------------------------------
tjs_int16 tTVPXP3Archive::ReadI16FromMem(const tjs_uint8* mem)
{
    tjs_uint16 ret = (tjs_uint16)mem[0] | ((tjs_uint16)mem[1] << 8);
    return (tjs_int16)ret;
}
//---------------------------------------------------------------------------
tjs_int32 tTVPXP3Archive::ReadI32FromMem(const tjs_uint8* mem)
{
    tjs_uint32 ret = (tjs_uint32)mem[0] | ((tjs_uint32)mem[1] << 8) | ((tjs_uint32)mem[2] << 16) |
                     ((tjs_uint32)mem[3] << 24);
    return (tjs_int32)ret;
}
//---------------------------------------------------------------------------
tjs_int64 tTVPXP3Archive::ReadI64FromMem(const tjs_uint8* mem)
{
    tjs_uint64 ret = (tjs_uint64)mem[0] | ((tjs_uint64)mem[1] << 8) | ((tjs_uint64)mem[2] << 16) |
                     ((tjs_uint64)mem[3] << 24) | ((tjs_uint64)mem[4] << 32) |
                     ((tjs_uint64)mem[5] << 40) | ((tjs_uint64)mem[6] << 48) |
                     ((tjs_uint64)mem[7] << 56);
    return (tjs_int64)ret;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Compressed segment cache related
//---------------------------------------------------------------------------
#define TVP_SEGCACHE_ONE_LIMIT (1024 * 1024)   // max size limit for each segment
#define TVP_SEGCACHE_TOTAL_LIMIT (1024 * 1024) // total segment cache size
tjs_uint TVPSegmentCacheLimit = TVP_SEGCACHE_TOTAL_LIMIT;
//---------------------------------------------------------------------------
struct tTVPSegmentCacheSearchData
{
    ttstr Name;           // archive name
    tjs_int StorageIndex; // storage index in archive
    tjs_int SegmentIndex; // segment index in storage

    bool operator==(const tTVPSegmentCacheSearchData& rhs) const
    {
        return Name == rhs.Name && StorageIndex == rhs.StorageIndex &&
               SegmentIndex == rhs.SegmentIndex;
    }
};
//---------------------------------------------------------------------------
class tTVPSegmentCacheSearchHashFunc
{
public:
    static tjs_uint32 Make(const tTVPSegmentCacheSearchData& val)
    {
        tjs_uint32 v = tTJSHashFunc<ttstr>::Make(val.Name);

        v ^= val.StorageIndex;
        v ^= (val.SegmentIndex << 2);
        return v;
    }
};
//---------------------------------------------------------------------------
class tTVPSegmentData
{
    tjs_int RefCount;
    tjs_uint Size;
    tjs_uint8* Data;

public:
    tTVPSegmentData()
    {
        RefCount = 1;
        Size = 0;
        Data = NULL;
    }
    ~tTVPSegmentData()
    {
        if (Data)
            delete[] Data;
    }

    void SetData(unsigned long outsize, tTJSBinaryStream* instream, unsigned long insize)
    {
        // uncompress data
        tjs_uint8* indata = new tjs_uint8[insize];
        try
        {
            instream->Read(indata, insize);

            Data = new tjs_uint8[outsize];
            unsigned long destlen = outsize;
            int result = uncompress((unsigned char*)Data, &outsize, (unsigned char*)indata, insize);
            if (result != Z_OK || destlen != outsize)
                TVPThrowExceptionMessage(TVPUncompressionFailed);
            Size = outsize;
        }
        catch (...)
        {
            delete[] indata;
            throw;
        }
        delete[] indata;
    }

    const tjs_uint8* GetData() const { return Data; }
    tjs_uint GetSize() const { return Size; }

    void AddRef() { RefCount++; }
    void Release()
    {
        if (RefCount == 1)
        {
            delete this;
        }
        else
        {
            RefCount--;
        }
    }
};
//---------------------------------------------------------------------------
typedef tTJSRefHolder<tTVPSegmentData> tTVPSegmentDataHolder;

typedef tTJSHashTable<tTVPSegmentCacheSearchData,
                      tTVPSegmentDataHolder,
                      tTVPSegmentCacheSearchHashFunc>
    tTVPSegmentCache;
static tTVPSegmentCache TVPSegmentCache;
static tjs_uint TVPSegmentCacheTotalBytes = 0;

static tTJSCriticalSection TVPSegmentCacheCS;
//---------------------------------------------------------------------------
static void TVPCheckSegmentCacheLimit()
{
    tTJSCriticalSectionHolder cs_holder(TVPSegmentCacheCS);

    while (TVPSegmentCacheTotalBytes > TVPSegmentCacheLimit)
    {
        // chop last segment
        tTVPSegmentCache::tIterator i;
        i = TVPSegmentCache.GetLast();
        if (!i.IsNull())
        {
            tjs_uint size = i.GetValue().GetObjectNoAddRef()->GetSize();
            TVPSegmentCacheTotalBytes -= size;
            TVPSegmentCache.ChopLast(1);
        }
        else
        {
            break;
        }
    }
}
//---------------------------------------------------------------------------
void TVPClearXP3SegmentCache()
{
    tTJSCriticalSectionHolder cs_holder(TVPSegmentCacheCS);

    TVPSegmentCache.Clear();
    TVPSegmentCacheTotalBytes = 0;
}
//---------------------------------------------------------------------------
struct tTVPClearSegmentCacheCallback : public tTVPCompactEventCallbackIntf
{
    virtual void OnCompact(tjs_int level)
    {
        if (level >= TVP_COMPACT_LEVEL_DEACTIVATE)
        {
            // clear the segment cache on application deactivate
            TVPClearXP3SegmentCache();
            // also free archive handle pool
            TVPFreeArchiveHandlePool();
        }
    }
} static TVPClearSegmentCacheCallback;
static bool TVPClearSegmentCacheCallbackInit = false;
//---------------------------------------------------------------------------
static tTVPSegmentData* TVPSearchFromSegmentCache(const tTVPSegmentCacheSearchData& sdata,
                                                  tjs_uint32 hash)
{
    tTJSCriticalSectionHolder cs_holder(TVPSegmentCacheCS);

    tTVPSegmentDataHolder* ptr = TVPSegmentCache.FindAndTouchWithHash(sdata, hash);
    if (ptr)
    {
        // found in cache
        return ptr->GetObject(); // add-refed
    }

    return NULL; // not found in cache
}
//---------------------------------------------------------------------------
static void TVPPushToSegmentCache(const tTVPSegmentCacheSearchData& sdata,
                                  tjs_uint32 hash,
                                  tTVPSegmentData* data)
{
    if (!TVPClearSegmentCacheCallbackInit)
    {
        TVPAddCompactEventHook(&TVPClearSegmentCacheCallback);
        TVPClearSegmentCacheCallbackInit = true;
    }

    tTJSCriticalSectionHolder cs_holder(TVPSegmentCacheCS);

    tTVPSegmentDataHolder holder(data);
    TVPSegmentCache.AddWithHash(sdata, hash, holder);
    TVPSegmentCacheTotalBytes += data->GetSize();

    TVPCheckSegmentCacheLimit();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPXP3ArchiveStream : stream class for in-archive storage
//---------------------------------------------------------------------------
tTVPXP3ArchiveStream::tTVPXP3ArchiveStream(tTVPXP3Archive* owner,
                                           tjs_int storageindex,
                                           std::vector<tTVPXP3ArchiveSegment>* segments,
                                           tTJSBinaryStream* stream,
                                           tjs_uint64 orgsize)
{
    StorageIndex = storageindex;
    Segments = segments;
    SegmentData = NULL;
    CurSegmentNum = 0;
    CurSegment = &(Segments->operator[](0));
    SegmentPos = 0;
    SegmentRemain = CurSegment->OrgSize;
    SegmentOpened = false;
    CurPos = 0;

    LastOpenedSegmentNum = -1;

    Owner = owner;
    Owner->AddRef(); // hook
    Stream = stream;
    OrgSize = orgsize;
}
//---------------------------------------------------------------------------
tTVPXP3ArchiveStream::~tTVPXP3ArchiveStream()
{
    TVPReleaseCachedArchiveHandle(Owner, Stream);
    Owner->Release(); // unhook
    if (SegmentData)
        SegmentData->Release();
}
//---------------------------------------------------------------------------
void tTVPXP3ArchiveStream::EnsureSegment()
{
    // ensure accessing to current segment
    if (SegmentOpened)
        return;

    if (LastOpenedSegmentNum == CurSegmentNum)
    {
        if (!CurSegment->IsCompressed)
            Stream->SetPosition(CurSegment->Start + SegmentPos);
        return;
    }

    // erase buffer
    if (SegmentData)
        SegmentData->Release(), SegmentData = NULL;

    // is compressed segment ?
    if (CurSegment->IsCompressed)
    {
        // a compressed segment

        if (CurSegment->OrgSize >= TVP_SEGCACHE_ONE_LIMIT)
        {
            // too large to cache
            Stream->SetPosition(CurSegment->Start);
            SegmentData = new tTVPSegmentData;
            SegmentData->SetData((tjs_uint)CurSegment->OrgSize, Stream,
                                 (tjs_uint)CurSegment->ArcSize);
        }
        else
        {
            // search thru segment cache
            tTVPSegmentCacheSearchData sdata;
            sdata.Name = Owner->GetName();
            sdata.StorageIndex = StorageIndex;
            sdata.SegmentIndex = CurSegmentNum;

            tjs_uint32 hash;
            hash = tTVPSegmentCacheSearchHashFunc::Make(sdata);

            SegmentData = TVPSearchFromSegmentCache(sdata, hash);
            if (!SegmentData)
            {
                // not found in cache
                Stream->SetPosition(CurSegment->Start);
                SegmentData = new tTVPSegmentData;
                SegmentData->SetData((tjs_uint)CurSegment->OrgSize, Stream,
                                     (tjs_uint)CurSegment->ArcSize);

                // add to cache
                TVPPushToSegmentCache(sdata, hash, SegmentData);
            }
        }
    }
    else
    {
        // not a compressed segment

        Stream->SetPosition(CurSegment->Start + SegmentPos);
    }

    SegmentOpened = true;
    LastOpenedSegmentNum = CurSegmentNum;
}
//---------------------------------------------------------------------------
void tTVPXP3ArchiveStream::SeekToPosition(tjs_uint64 pos)
{
    // open segment at 'pos' and seek
    // pos must between zero thru OrgSize
    if (CurPos == pos)
        return;

    // do binary search to determine current segment number
    tjs_int st = 0;
    tjs_int et = (tjs_int)Segments->size();
    tjs_int seg_num;

    while (true)
    {
        if (et - st <= 1)
        {
            seg_num = st;
            break;
        }
        tjs_int m = st + (et - st) / 2;
        if (Segments->operator[](m).Offset > pos)
            et = m;
        else
            st = m;
    }

    CurSegmentNum = seg_num;
    CurSegment = &(Segments->operator[](CurSegmentNum));
    SegmentOpened = false;

    SegmentPos = pos - CurSegment->Offset;
    SegmentRemain = CurSegment->OrgSize - SegmentPos;
    CurPos = pos;
}
//---------------------------------------------------------------------------
bool tTVPXP3ArchiveStream::OpenNextSegment()
{
    // open next segment
    if (CurSegmentNum == (tjs_int)(Segments->size() - 1))
        return false; // no more segments
    CurSegmentNum++;
    CurSegment = &(Segments->operator[](CurSegmentNum));
    SegmentOpened = false;
    SegmentPos = 0;
    SegmentRemain = CurSegment->OrgSize;
    CurPos = CurSegment->Offset;
    EnsureSegment();
    return true;
}
//---------------------------------------------------------------------------
tjs_uint64 tTVPXP3ArchiveStream::Seek(tjs_int64 offset, tjs_int whence)
{
    tjs_int64 newpos;
    switch (whence)
    {
        case TJS_BS_SEEK_SET:
            newpos = offset;
            if (newpos >= 0 && newpos <= static_cast<tjs_int64>(OrgSize))
            {
                SeekToPosition(newpos);
            }
            return CurPos;

        case TJS_BS_SEEK_CUR:
            newpos = offset + CurPos;
            if (newpos >= 0 && newpos <= static_cast<tjs_int64>(OrgSize))
            {
                SeekToPosition(newpos);
            }
            return CurPos;

        case TJS_BS_SEEK_END:
            newpos = offset + OrgSize;
            if (newpos >= 0 && newpos <= static_cast<tjs_int64>(OrgSize))
            {
                SeekToPosition(newpos);
            }
            return CurPos;
    }
    return CurPos;
}
//---------------------------------------------------------------------------
tjs_uint tTVPXP3ArchiveStream::Read(void* buffer, tjs_uint read_size)
{
    EnsureSegment();

    tjs_uint write_size = 0;
    while (read_size)
    {
        while (SegmentRemain == 0)
        {
            // must go next segment
            if (!OpenNextSegment()) // open next segment
                return write_size;  // could not read more
        }

        tjs_uint one_size = read_size > SegmentRemain ? (tjs_uint)SegmentRemain : read_size;

        if (CurSegment->IsCompressed)
        {
            // compressed segment; read from uncompressed data in memory
            memcpy((tjs_uint8*)buffer + write_size, SegmentData->GetData() + (tjs_uint)SegmentPos,
                   one_size);
        }
        else
        {
            // read directly from stream
            Stream->ReadBuffer((tjs_uint8*)buffer + write_size, one_size);
        }

        // Hxv4 content filters, applied to the decompressed stream at its
        // logical offset.
        if (Owner->HasHxv4)
            Owner->ApplyHxv4Filter(StorageIndex, CurPos, (tjs_uint8*)buffer + write_size,
                                   one_size);

        // execute filter (for encryption method)
        if (TVPXP3ArchiveExtractionFilter)
        {
            tTVPXP3ExtractionFilterInfo info(CurPos, (tjs_uint8*)buffer + write_size, one_size,
                                             Owner->GetFileHash(StorageIndex),
                                             Owner->GetName(StorageIndex));
            TVPXP3ArchiveExtractionFilter((tTVPXP3ExtractionFilterInfo*)&info, &FilterContext);
        }

        // adjust members
        SegmentPos += one_size;
        CurPos += one_size;
        SegmentRemain -= one_size;
        read_size -= one_size;
        write_size += one_size;
    }

    return write_size;
}
//---------------------------------------------------------------------------
tjs_uint tTVPXP3ArchiveStream::Write(const void* buffer, tjs_uint write_size)
{
    return 0;
}
//---------------------------------------------------------------------------
const std::string tTVPXP3ArchiveStream::GetFileName()
{
    return "";
}
//---------------------------------------------------------------------------
tjs_uint64 tTVPXP3ArchiveStream::GetSize()
{
    return OrgSize;
}
//---------------------------------------------------------------------------
