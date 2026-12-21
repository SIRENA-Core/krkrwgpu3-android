#include "CxdecRuntime.h"

#include <cstring>

namespace Cxdec
{
#ifdef KR_CXDEC_RUST
namespace
{
struct RawHxRecord
{
    uint8_t path_hash[8];
    uint8_t file_hash[32];
    int64_t entry_id;
    int64_t key;
    uint32_t local_flag;
    uint32_t reserved;
};
static_assert(sizeof(RawHxRecord) == sizeof(HxRecord), "HxRecord layout must match Rust ABI");
} // namespace

bool Runtime::IsAvailable()
{
    return true;
}

KrCxdecScheme* Runtime::OpenHxv4Scheme(const std::string& gameDir, std::string* errorOut)
{
    char err[512] = {};
    KrCxdecScheme* scheme = kr_cxdec_scheme_open_hxv4(gameDir.c_str(), err, sizeof(err));
    if (!scheme && errorOut)
        *errorOut = err[0] ? err : "Hxv4 scheme derivation failed";
    return scheme;
}

void Runtime::FreeScheme(KrCxdecScheme* scheme)
{
    kr_cxdec_scheme_free(scheme);
}

const uint8_t* Runtime::StartupTjs(KrCxdecScheme* scheme, size_t* lenOut)
{
    if (lenOut)
        *lenOut = 0;
    if (!scheme)
        return nullptr;
    size_t len = 0;
    const uint8_t* p = kr_cxdec_scheme_startup_tjs(scheme, &len);
    if (lenOut)
        *lenOut = len;
    return p;
}

bool Runtime::HashPath(KrCxdecScheme* scheme, const std::string& value, uint8_t outHash[8])
{
    if (!scheme || !outHash)
        return false;
    return kr_cxdec_scheme_hash_path(scheme, value.c_str(), outHash) == 0;
}

bool Runtime::HashFile(KrCxdecScheme* scheme, const std::string& value, uint8_t outHash[32])
{
    if (!scheme || !outHash)
        return false;
    return kr_cxdec_scheme_hash_file(scheme, value.c_str(), outHash) == 0;
}

std::string Runtime::HashDomain(KrCxdecScheme* scheme)
{
    if (!scheme)
        return std::string();
    size_t len = 0;
    const uint8_t* p = kr_cxdec_scheme_hash_domain(scheme, &len);
    if (!p || len == 0)
        return std::string();
    return std::string(reinterpret_cast<const char*>(p), len);
}

bool Runtime::ReadIndex(KrCxdecScheme* scheme, const uint8_t* blob, size_t len, uint16_t flags,
                        std::vector<HxRecord>& out, std::string* errorOut)
{
    if (!scheme || (!blob && len != 0))
        return false;
    char err[512] = {};
    KrCxdecIndex* index = kr_cxdec_hxv4_open_index(scheme, blob, len, flags, err, sizeof(err));
    if (!index)
    {
        if (errorOut)
            *errorOut = err[0] ? err : "Hxv4 index decrypt failed";
        return false;
    }
    const size_t count = kr_cxdec_index_len(index);
    out.clear();
    out.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        HxRecord rec{};
        RawHxRecord raw{};
        if (kr_cxdec_index_get(index, i, &raw) != 0)
            continue;
        std::memcpy(rec.PathHash, raw.path_hash, 8);
        std::memcpy(rec.FileHash, raw.file_hash, 32);
        rec.EntryId = raw.entry_id;
        rec.Key = raw.key;
        rec.LocalFlag = raw.local_flag;
        rec.Reserved = raw.reserved;
        out.push_back(rec);
    }
    kr_cxdec_index_free(index);
    return true;
}

bool Runtime::HashPair(KrCxdecScheme* scheme, const std::string& directory,
                       const std::string& filename, uint8_t outPath[8], uint8_t outFile[32])
{
    const std::string domain = HashDomain(scheme);
    if (domain.empty() && !scheme)
        return false;
    return kr_cxdec_hash_pair(domain.c_str(), directory.c_str(), filename.c_str(), outPath,
                              outFile) == 0;
}

bool Runtime::LookupHashes(KrCxdecScheme* scheme, const std::string& logicalName,
                           std::vector<LookupCandidate>& out)
{
    out.clear();
    if (!scheme)
        return false;
    LookupCandidate candidates[4] = {};
    const size_t count = kr_cxdec_scheme_lookup_hashes(scheme, logicalName.c_str(), candidates, 4);
    if (count == 0)
        return false;
    const size_t stored = count < 4 ? count : 4;
    out.insert(out.end(), candidates, candidates + stored);
    return !out.empty();
}

KrCxdecFilter* Runtime::CreateFilter(KrCxdecScheme* scheme, int64_t entryId, int64_t entryKey,
                                     uint32_t localFlag, std::string* errorOut)
{
    char err[512] = {};
    KrCxdecFilter* filter =
        kr_cxdec_hxv4_filter_new(scheme, entryId, entryKey, localFlag, err, sizeof(err));
    if (!filter && errorOut)
        *errorOut = err[0] ? err : "Hxv4 filter derivation failed";
    return filter;
}

void Runtime::ApplyFilter(KrCxdecFilter* filter, uint64_t offset, void* buffer, size_t size)
{
    if (!filter || !buffer || size == 0)
        return;
    kr_cxdec_filter_decrypt(filter, offset, static_cast<uint8_t*>(buffer), size);
}

void Runtime::FreeFilter(KrCxdecFilter* filter)
{
    kr_cxdec_filter_free(filter);
}

#else
bool Runtime::IsAvailable()
{
    return false;
}

KrCxdecScheme* Runtime::OpenHxv4Scheme(const std::string&, std::string* errorOut)
{
    if (errorOut)
        *errorOut = "cxdec Rust core not linked";
    return nullptr;
}

void Runtime::FreeScheme(KrCxdecScheme*) {}

const uint8_t* Runtime::StartupTjs(KrCxdecScheme*, size_t* lenOut)
{
    if (lenOut)
        *lenOut = 0;
    return nullptr;
}

bool Runtime::HashPath(KrCxdecScheme*, const std::string&, uint8_t[8])
{
    return false;
}

bool Runtime::HashFile(KrCxdecScheme*, const std::string&, uint8_t[32])
{
    return false;
}

std::string Runtime::HashDomain(KrCxdecScheme*)
{
    return std::string();
}

bool Runtime::ReadIndex(KrCxdecScheme*, const uint8_t*, size_t, uint16_t, std::vector<HxRecord>&,
                        std::string* errorOut)
{
    if (errorOut)
        *errorOut = "cxdec Rust core not linked";
    return false;
}

bool Runtime::HashPair(KrCxdecScheme*, const std::string&, const std::string&, uint8_t[8],
                       uint8_t[32])
{
    return false;
}

bool Runtime::LookupHashes(KrCxdecScheme*, const std::string&, std::vector<LookupCandidate>&)
{
    return false;
}

KrCxdecFilter* Runtime::CreateFilter(KrCxdecScheme*, int64_t, int64_t, uint32_t, std::string* errorOut)
{
    if (errorOut)
        *errorOut = "cxdec Rust core not linked";
    return nullptr;
}

void Runtime::ApplyFilter(KrCxdecFilter*, uint64_t, void*, size_t) {}
void Runtime::FreeFilter(KrCxdecFilter*) {}

#endif
} // namespace Cxdec
