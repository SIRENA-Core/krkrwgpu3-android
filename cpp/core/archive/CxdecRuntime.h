#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// C++ facade over the Rust cxdec/Hxv4 core (rust/src/cxdec). All functions are
// safe to call when the Rust core is not linked (KR_CXDEC_RUST undefined): they
// report failure and the archive layer behaves as before.

struct KrCxdecScheme;
struct KrCxdecIndex;
struct KrCxdecFilter;

#ifdef KR_CXDEC_RUST
extern "C"
{
    uint32_t kr_cxdec_abi_version(void);

    KrCxdecScheme* kr_cxdec_scheme_open_hxv4(const char* game_dir_utf8, char* err_buf,
                                             size_t err_cap);
    void kr_cxdec_scheme_free(KrCxdecScheme* scheme);
    const uint8_t* kr_cxdec_scheme_startup_tjs(const KrCxdecScheme* scheme, size_t* out_len);
    const uint8_t* kr_cxdec_scheme_hash_domain(const KrCxdecScheme* scheme, size_t* out_len);

    int32_t kr_cxdec_hash_pair(const char* extra_utf8, const char* directory_utf8,
                               const char* filename_utf8, uint8_t* out_path_hash,
                               uint8_t* out_file_hash);
    size_t kr_cxdec_scheme_lookup_hashes(const KrCxdecScheme* scheme, const char* logical_utf8,
                                         void* out_candidates, size_t max_candidates);

    KrCxdecIndex* kr_cxdec_hxv4_open_index(const KrCxdecScheme* scheme, const uint8_t* blob,
                                           size_t len, uint16_t flags, char* err_buf,
                                           size_t err_cap);
    size_t kr_cxdec_index_len(const KrCxdecIndex* index);
    int32_t kr_cxdec_index_get(const KrCxdecIndex* index, size_t i, void* out_record);
    void kr_cxdec_index_free(KrCxdecIndex* index);

    int32_t kr_cxdec_scheme_hash_path(const KrCxdecScheme* scheme, const char* value_utf8,
                                      uint8_t* out_hash);
    int32_t kr_cxdec_scheme_hash_file(const KrCxdecScheme* scheme, const char* value_utf8,
                                      uint8_t* out_hash);

    KrCxdecFilter* kr_cxdec_hxv4_filter_new(const KrCxdecScheme* scheme, int64_t entry_id,
                                            int64_t entry_key, uint32_t local_flag, char* err_buf,
                                            size_t err_cap);
    int32_t kr_cxdec_filter_decrypt(const KrCxdecFilter* filter, uint64_t offset, uint8_t* buf,
                                    size_t len);
    void kr_cxdec_filter_free(KrCxdecFilter* filter);

}
#endif

namespace Cxdec
{
struct HxRecord
{
    uint8_t PathHash[8];
    uint8_t FileHash[32];
    int64_t EntryId;
    int64_t Key;
    uint32_t LocalFlag;
    uint32_t Reserved;
};

struct LookupCandidate
{
    uint8_t PathHash[8];
    uint8_t FileHash[32];
};

class Runtime
{
public:
    static bool IsAvailable();

    // --- Hxv4 (hard variant) ---
    static KrCxdecScheme* OpenHxv4Scheme(const std::string& gameDir, std::string* errorOut);
    static void FreeScheme(KrCxdecScheme* scheme);
    static const uint8_t* StartupTjs(KrCxdecScheme* scheme, size_t* lenOut);
    static bool HashPath(KrCxdecScheme* scheme, const std::string& value, uint8_t outHash[8]);
    static bool HashFile(KrCxdecScheme* scheme, const std::string& value, uint8_t outHash[32]);
    static std::string HashDomain(KrCxdecScheme* scheme);
    static bool ReadIndex(KrCxdecScheme* scheme, const uint8_t* blob, size_t len, uint16_t flags,
                          std::vector<HxRecord>& out, std::string* errorOut);
    static bool HashPair(KrCxdecScheme* scheme, const std::string& directory,
                         const std::string& filename, uint8_t outPath[8], uint8_t outFile[32]);
    static bool LookupHashes(KrCxdecScheme* scheme, const std::string& logicalName,
                             std::vector<LookupCandidate>& out);
    static KrCxdecFilter* CreateFilter(KrCxdecScheme* scheme, int64_t entryId, int64_t entryKey,
                                       uint32_t localFlag, std::string* errorOut);
    static void ApplyFilter(KrCxdecFilter* filter, uint64_t offset, void* buffer, size_t size);
    static void FreeFilter(KrCxdecFilter* filter);
};
} // namespace Cxdec
