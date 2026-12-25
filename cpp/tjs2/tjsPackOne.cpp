//---------------------------------------------------------------------------
// PackinOne.dll "TJS/ns0" 数据包格式读写
// （格式逆向自游戏 plugin/PackinOne.dll 并用 message.pbd 样本逐字节验证）
//
// 文件结构：
//   char[8]  魔数 "TJS/ns0\0"（'TJS\\' 大端变体本实现不支持，只读写小端）
//   uint32   marker（样本为 "TJS\0"，用作 LFSR 校验种子）
//   uint16   codeflag（0）
//   uint16   charset_len（0）
//   Value    根值（递归 tagged）
//   uint32   trailer（LFSR 终态混淆值）
//
// 每个值 = 1 字节 tag + 1 字节 guard + payload：
//   0x00 void(无 payload, guard=LFSR 当前 b2, 状态不推进)
//   0x01 null 对象
//   0x02 string: int32 字符数 + UTF-16LE
//   0x03 octet:  int32 字节数 + 原始字节
//   0x04 int64 / 0x05 double
//   0x81 array:  int32 count + count 个 Value
//   0xC1 dict:   int32 count + count 个 { int32 klen + UTF-16LE key, Value }
//
// guard 为 24 位 LFSR：每写一个非 void tag 推进一次并输出新态 b2；
// void 的 guard 为当前 b2（不推进）。trailer = 根值结束后三个寄存器的混淆组合。
//
// v1（魔数 "TJS/4s0\0"）：marker 后的 payload 先经 codeflag 解密
// （Blake2s(key=marker+IV) 派生 ChaCha8 密钥 + 自定义扩散），再按
// 2 字节小端块长 + LZ4 块序列解压（失败时回退 4 字节尺寸前缀的
// 整块 LZ4，与 AetherKiri tjsNs0DataPack 的双帧格式探测一致）。
// v0（"TJS/ns0\0"）的 codeflag==1 同样支持解密（不解压）。
// IV 取自头部 charset 区（charset_len 字节）；调用方也可用 outerIv
// （Scripts.loadDataPack 的 options.outeriv）覆盖。
//---------------------------------------------------------------------------

#include "tjsCommHead.h"

#include "tjsPackOne.h"
#include "tjsArray.h"
#include "tjsDictionary.h"
#include "tjsConfig.h"
#include "TVPMsg.h"
#include "TVPDebug.h"

#include <vector>
#include <string>
#include <algorithm>
#include <cstring>
#include <zlib.h>

namespace TJS
{
namespace packone
{

static tjs_uint32 RotL(tjs_uint32 v, int n)
{
    return (tjs_uint32)((v << n) | (v >> (32 - n)));
}

static tjs_uint32 Load32(const tjs_uint8* p)
{
    return (tjs_uint32)p[0] | ((tjs_uint32)p[1] << 8) |
           ((tjs_uint32)p[2] << 16) | ((tjs_uint32)p[3] << 24);
}

static void Store32(tjs_uint8* p, tjs_uint32 v)
{
    p[0] = (tjs_uint8)v;
    p[1] = (tjs_uint8)(v >> 8);
    p[2] = (tjs_uint8)(v >> 16);
    p[3] = (tjs_uint8)(v >> 24);
}

static tjs_uint32 XXH32(const tjs_uint8* data, size_t size, tjs_uint32 seed)
{
    static const tjs_uint8 empty = 0;
    if (!data)
        data = &empty;
    const tjs_uint32 P1 = 0x9E3779B1U;
    const tjs_uint32 P2 = 0x85EBCA77U;
    const tjs_uint32 P3 = 0xC2B2AE3DU;
    const tjs_uint32 P4 = 0x27D4EB2FU;
    const tjs_uint32 P5 = 0x165667B1U;
    const tjs_uint8* p = data;
    const tjs_uint8* end = data + size;
    tjs_uint32 h;
    if (size >= 16)
    {
        tjs_uint32 v1 = seed + P1 + P2;
        tjs_uint32 v2 = seed + P2;
        tjs_uint32 v3 = seed;
        tjs_uint32 v4 = seed - P1;
        const tjs_uint8* limit = end - 16;
        do
        {
            v1 = RotL(v1 + Load32(p) * P2, 13) * P1;
            p += 4;
            v2 = RotL(v2 + Load32(p) * P2, 13) * P1;
            p += 4;
            v3 = RotL(v3 + Load32(p) * P2, 13) * P1;
            p += 4;
            v4 = RotL(v4 + Load32(p) * P2, 13) * P1;
            p += 4;
        } while (p <= limit);
        h = RotL(v1, 1) + RotL(v2, 7) + RotL(v3, 12) + RotL(v4, 18);
    }
    else
    {
        h = seed + P5;
    }
    h += (tjs_uint32)size;
    while (p + 4 <= end)
    {
        h = RotL(h + Load32(p) * P3, 17) * P4;
        p += 4;
    }
    while (p < end)
    {
        h = RotL(h + (*p++) * P5, 11) * P1;
    }
    h ^= h >> 15;
    h *= P2;
    h ^= h >> 13;
    h *= P3;
    h ^= h >> 16;
    return h;
}

static void Blake2sCompress(tjs_uint32 h[8],
                            const tjs_uint8 block[64],
                            tjs_uint64 count,
                            bool last)
{
    static const tjs_uint32 iv[8] = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U};
    static const tjs_uint8 sigma[10][16] = {
        {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
        {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
        {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
        {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
        {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
        {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
        {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
        {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
        {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
        {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0}};
    tjs_uint32 m[16], v[16];
    for (int i = 0; i < 16; i++)
        m[i] = Load32(block + i * 4);
    for (int i = 0; i < 8; i++)
    {
        v[i] = h[i];
        v[i + 8] = iv[i];
    }
    v[12] ^= (tjs_uint32)count;
    v[13] ^= (tjs_uint32)(count >> 32);
    if (last)
        v[14] = ~v[14];
#define B2G(a, b, c, d, x, y)                 \
    do                                        \
    {                                         \
        v[a] = v[a] + v[b] + (x);             \
        v[d] = RotL(v[d] ^ v[a], 16);         \
        v[c] = v[c] + v[d];                   \
        v[b] = RotL(v[b] ^ v[c], 20);         \
        v[a] = v[a] + v[b] + (y);             \
        v[d] = RotL(v[d] ^ v[a], 24);         \
        v[c] = v[c] + v[d];                   \
        v[b] = RotL(v[b] ^ v[c], 25);         \
    } while (0)
    for (int r = 0; r < 10; r++)
    {
        const tjs_uint8* s = sigma[r];
        B2G(0, 4, 8, 12, m[s[0]], m[s[1]]);
        B2G(1, 5, 9, 13, m[s[2]], m[s[3]]);
        B2G(2, 6, 10, 14, m[s[4]], m[s[5]]);
        B2G(3, 7, 11, 15, m[s[6]], m[s[7]]);
        B2G(0, 5, 10, 15, m[s[8]], m[s[9]]);
        B2G(1, 6, 11, 12, m[s[10]], m[s[11]]);
        B2G(2, 7, 8, 13, m[s[12]], m[s[13]]);
        B2G(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
#undef B2G
    for (int i = 0; i < 8; i++)
        h[i] ^= v[i] ^ v[i + 8];
}

static void Blake2sKeyedMarker(const tjs_uint8* seed,
                               size_t seedlen,
                               tjs_uint32 marker,
                               tjs_uint8 digest[32])
{
    static const tjs_uint32 iv[8] = {
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U};
    tjs_uint32 h[8];
    for (int i = 0; i < 8; i++)
        h[i] = iv[i];
    h[0] ^= 0x01010420U; // digest=32, key_length=4, fanout=1, depth=1

    tjs_uint8 block[64];
    memset(block, 0, sizeof(block));
    Store32(block, marker);
    Blake2sCompress(h, block, 64, seedlen == 0);

    if (seedlen != 0)
    {
        // 多块 IV：满 64 字节的块直接压缩（不填充），末块零填充后终结
        //（与 AetherKiri makePackinOneKey 的 Blake2s 计数语义逐字节一致）
        size_t pos = 0;
        tjs_uint64 count = 64;
        while (seedlen - pos > 64)
        {
            Blake2sCompress(h, seed + pos, count + 64, false);
            count += 64;
            pos += 64;
        }
        memset(block, 0, sizeof(block));
        memcpy(block, seed + pos, seedlen - pos);
        Blake2sCompress(h, block, count + (seedlen - pos), true);
    }

    for (int i = 0; i < 8; i++)
        Store32(digest + i * 4, h[i]);
}

static void ChaChaQuarter(tjs_uint32 x[16], int a, int b, int c, int d)
{
    x[a] += x[b];
    x[d] = RotL(x[d] ^ x[a], 16);
    x[c] += x[d];
    x[b] = RotL(x[b] ^ x[c], 12);
    x[a] += x[b];
    x[d] = RotL(x[d] ^ x[a], 8);
    x[c] += x[d];
    x[b] = RotL(x[b] ^ x[c], 7);
}

static void ChaChaBlock(const tjs_uint8 key[32],
                        tjs_uint64 counter,
                        tjs_uint32 outeriv,
                        tjs_uint32 marker,
                        tjs_uint8 out[64])
{
    tjs_uint32 st[16], x[16];
    static const tjs_uint8 c[16] = {
        'e', 'x', 'p', 'a', 'n', 'd', ' ', '3',
        '2', '-', 'b', 'y', 't', 'e', ' ', 'k'};
    for (int i = 0; i < 4; i++)
        st[i] = Load32(c + i * 4);
    for (int i = 0; i < 8; i++)
        st[i + 4] = Load32(key + i * 4);
    st[12] = (tjs_uint32)counter;
    st[13] = (tjs_uint32)(counter >> 32);
    st[14] = outeriv;
    st[15] = marker;
    memcpy(x, st, sizeof(st));
    for (int i = 0; i < 4; i++)
    {
        ChaChaQuarter(x, 0, 4, 8, 12);
        ChaChaQuarter(x, 1, 5, 9, 13);
        ChaChaQuarter(x, 2, 6, 10, 14);
        ChaChaQuarter(x, 3, 7, 11, 15);
        ChaChaQuarter(x, 0, 5, 10, 15);
        ChaChaQuarter(x, 1, 6, 11, 12);
        ChaChaQuarter(x, 2, 7, 8, 13);
        ChaChaQuarter(x, 3, 4, 9, 14);
    }
    for (int i = 0; i < 16; i++)
        Store32(out + i * 4, x[i] + st[i]);
}

static void DecryptPackinOne(std::vector<tjs_uint8>& data, tjs_uint32 marker,
                             const std::vector<tjs_uint8>& iv)
{
    tjs_uint8 key[32];
    Blake2sKeyedMarker(iv.empty() ? NULL : iv.data(), iv.size(), marker, key);
    tjs_uint32 outeriv = XXH32(iv.empty() ? NULL : iv.data(), iv.size(), marker);
    // 扩散字为 0 时的回退值（与 AetherKiri decryptPackinOne 一致）
    tjs_uint32 zeroFallback = marker ^ outeriv;
    if (zeroFallback == 0)
        zeroFallback = marker != 0 ? marker : 0xFFFFFFFFU;
    std::vector<tjs_uint8> block(1024);
    tjs_uint64 counter = 0;
    size_t pos = 0;
    while (pos < data.size())
    {
        ChaChaBlock(key, counter++, outeriv, marker, block.data());
        for (size_t o = 64; o < block.size(); o += 16)
        {
            for (int j = 0; j < 4; j++)
            {
                tjs_uint32 v = Load32(block.data() + o - 64 + j * 4);
                v ^= v << 13;
                v ^= v >> 17;
                v ^= v << 5;
                if (v == 0)
                    v = zeroFallback;
                Store32(block.data() + o + j * 4, v);
            }
        }
        size_t chunk = std::min(block.size(), data.size() - pos);
        for (size_t i = 0; i < chunk; i++)
            data[pos + i] ^= block[i];
        pos += chunk;
    }
}

static void Lz4CopyOverlapped(std::vector<tjs_uint8>& out, size_t match, size_t count)
{
    while (count--)
    {
        out.push_back(out[match++]);
    }
}

static size_t Lz4DecompressBlock(const tjs_uint8* block,
                                 size_t blockSize,
                                 std::vector<tjs_uint8>& out,
                                 size_t outLimit)
{
    const int MinMatch = 4;
    const int MatchLengthMask = 0x0f;
    const int RunMask = 0x0f;
    size_t start = out.size();
    size_t src = 0;
    while (true)
    {
        if (src >= blockSize)
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        int token = block[src++];
        size_t length = (size_t)(token >> 4);
        if (length == RunMask)
        {
            int n;
            do
            {
                if (src >= blockSize)
                    TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
                n = block[src++];
                length += (size_t)n;
            } while (n == 0xFF);
        }
        if (src + length > blockSize || out.size() + length > outLimit)
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        out.insert(out.end(), block + src, block + src + length);
        src += length;
        if (src == blockSize)
            break;
        if (src + 2 > blockSize)
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        size_t offset = (size_t)block[src] | ((size_t)block[src + 1] << 8);
        src += 2;
        // LZ4 blocks in PackinOne v1 frames can reference history from
        // previously decompressed blocks in the same frame.
        if (offset == 0 || offset > out.size())
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        length = (size_t)(token & MatchLengthMask);
        if (length == MatchLengthMask)
        {
            int n;
            do
            {
                if (src >= blockSize)
                    TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
                n = block[src++];
                length += (size_t)n;
            } while (n == 0xFF);
        }
        length += MinMatch;
        if (out.size() + length > outLimit)
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        Lz4CopyOverlapped(out, out.size() - offset, length);
    }
    return out.size() - start;
}

// sized 帧：4 字节小端解压后尺寸前缀 + 单个 LZ4 块
//（AetherKiri decompressSizedLz4 的等价实现，自研 LZ4 解码器无需外部库）
static std::vector<tjs_uint8> DecompressSizedLz4(const std::vector<tjs_uint8>& packed)
{
    static const size_t MAX_UNPACKED = 256u * 1024u * 1024u;
    if (packed.size() < 4)
        TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
    const size_t unpackedSize = Load32(packed.data());
    if (unpackedSize > MAX_UNPACKED)
        TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
    std::vector<tjs_uint8> out;
    out.reserve(unpackedSize);
    Lz4DecompressBlock(packed.data() + 4, packed.size() - 4, out, unpackedSize);
    if (out.size() != unpackedSize)
        TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
    return out;
}

// 块帧：2 字节小端块长 + LZ4 块序列（v1 常规格式）
static std::vector<tjs_uint8> DecompressBlockFramedLz4(const std::vector<tjs_uint8>& packed)
{
    std::vector<tjs_uint8> out;
    const size_t maxOut = packed.size() * 64 + 4096;
    size_t p = 0;
    while (p < packed.size())
    {
        if (p + 2 > packed.size())
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        size_t blockSize = (size_t)packed[p] | ((size_t)packed[p + 1] << 8);
        p += 2;
        if (blockSize == 0 || p + blockSize > packed.size())
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        Lz4DecompressBlock(packed.data() + p, blockSize, out, maxOut);
        p += blockSize;
    }
    return out;
}

static std::vector<tjs_uint8> DecodeV1Payload(const tjs_uint8* payload,
                                              size_t payloadSize,
                                              tjs_uint32 marker,
                                              tjs_uint16 codeflag,
                                              const std::vector<tjs_uint8>& iv)
{
    std::vector<tjs_uint8> tmp(payload, payload + payloadSize);
    if (codeflag == 1)
        DecryptPackinOne(tmp, marker, iv);
    else if (codeflag != 0)
        TVPThrowExceptionMessage(TJS_N("datapack crypt mode not supported"));

    // 双帧格式探测（与 AetherKiri decompressLz4 一致）：
    // crypt==1 优先块帧，否则优先 sized 帧；失败时互换重试
    const bool preferBlock = (codeflag == 1);
    std::vector<tjs_uint8> out;
    bool done = false;
    try
    {
        out = preferBlock ? DecompressBlockFramedLz4(tmp)
                          : DecompressSizedLz4(tmp);
        done = true;
    }
    catch (...)
    {
    }
    if (!done)
    {
        try
        {
            out = preferBlock ? DecompressSizedLz4(tmp)
                              : DecompressBlockFramedLz4(tmp);
            done = true;
        }
        catch (...)
        {
        }
    }
    if (!done)
        TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
    return out;
}

struct Guard
{
    tjs_uint8 b0, b1, b2;
    void Init(tjs_uint32 marker)
    {
        b0 = (tjs_uint8)(((marker >> 24) ^ marker) & 0xFF);
        b1 = (tjs_uint8)((marker >> 8) & 0xFF);
        b2 = (tjs_uint8)((marker >> 16) & 0xFF);
    }
    tjs_uint8 Next()
    {
        // 中间量 t 按 8 位截断，已用 message.pbd 样本逐字节验证
        //（2025 个 guard + trailer 全吻合）
        tjs_uint8 t = (tjs_uint8)(((unsigned)b0 << 1) ^ b0);
        tjs_uint8 nb = (tjs_uint8)(((((t >> 2) ^ b2) >> 3) ^ b2) ^ t);
        tjs_uint8 g = nb;
        b0 = b1;
        b1 = b2;
        b2 = nb;
        return g;
    }
    tjs_uint8 Peek() const { return b2; }
    tjs_uint32 Trailer() const
    {
        tjs_uint8 C = (tjs_uint8)((b0 << 1) ^ b0);
        tjs_uint8 D = (tjs_uint8)((b1 << 1) ^ b1);
        tjs_uint8 E = (tjs_uint8)((b2 << 1) ^ b2);
        tjs_uint8 ah = (tjs_uint8)((C >> 2) ^ b2);
        ah = (tjs_uint8)((ah >> 3) ^ b2);
        ah ^= C;
        tjs_uint8 dl = (tjs_uint8)(D >> 2);
        dl ^= ah;
        dl = (tjs_uint8)((dl >> 3) ^ ah);
        dl ^= D;
        tjs_uint8 bl = (tjs_uint8)(E >> 2);
        bl ^= dl;
        bl = (tjs_uint8)((bl >> 3) ^ dl);
        bl ^= E;
        return ((tjs_uint32)ah << 16) | ((tjs_uint32)dl << 8) | bl;
    }
};

//----------------------------------------------------------------------
// 写入器
//----------------------------------------------------------------------
struct Writer
{
    std::vector<tjs_uint8> buf;
    Guard g;

    void Init()
    {
        buf.clear();
        static const char magic[8] = {'T', 'J', 'S', '/', 'n', 's', '0', 0};
        buf.insert(buf.end(), magic, magic + 8);
        // marker "TJS\0"
        buf.push_back('T');
        buf.push_back('J');
        buf.push_back('S');
        buf.push_back(0);
        buf.push_back(0);
        buf.push_back(0); // codeflag = 0
        buf.push_back(0);
        buf.push_back(0); // charset_len = 0
        g.Init(0x00534A54); // "TJS\0" 小端读入
    }
    void Raw(const void* p, size_t n) { buf.insert(buf.end(), (const tjs_uint8*)p, (const tjs_uint8*)p + n); }
    void Tag(tjs_uint8 t)
    {
        buf.push_back(t);
        buf.push_back(t == 0x00 ? g.Peek() : g.Next());
    }
    void I32(tjs_int32 v) { Raw(&v, 4); }
    void I64(tjs_int64 v) { Raw(&v, 8); }
    void F64(double v) { Raw(&v, 8); }
    // 文件格式固定为 UTF-16LE（与宿主 tjs_char 宽度无关，本引擎为窄字符构建）
    void WStr(const tjs_char* s)
    {
        tjs_int64 wl = TVPUtf8ToWideCharString(s, NULL);
        std::vector<tjs_wchar> wbuf((size_t)(wl > 0 ? wl : 0));
        if (wl > 0)
            TVPUtf8ToWideCharString(s, wbuf.data());
        I32((tjs_int32)wbuf.size());
        if (!wbuf.empty())
            Raw(wbuf.data(), wbuf.size() * 2);
    }
    void Finish() { I32((tjs_int32)g.Trailer()); }

    void Value(const tTJSVariant& v);
};

void Writer::Value(const tTJSVariant& v)
{
    switch (v.Type())
    {
        case tvtVoid:
            Tag(0x00);
            break;
        case tvtObject:
        {
            iTJSDispatch2* obj = v.AsObjectNoAddRef();
            if (!obj)
            {
                Tag(0x01); // null 对象
                break;
            }
            // 区分 Array / Dictionary（其余对象类型不支持）
            tjs_error hr;
            if (TJS_SUCCEEDED(
                    hr = obj->IsInstanceOf(0, NULL, NULL, TJS_N("Array"), obj)) &&
                hr == TJS_S_TRUE)
            {
                // 先取 count
                tTJSVariant cnt;
                obj->PropGet(0, TJS_N("count"), NULL, &cnt, obj);
                Tag(0x81);
                I32((tjs_int32)(tTVInteger)cnt);
                for (tjs_int i = 0; i < (tjs_int)(tTVInteger)cnt; i++)
                {
                    tTJSVariant item;
                    if (TJS_FAILED(obj->PropGetByNum(0, i, &item, obj)))
                        item.Clear();
                    Value(item);
                }
            }
            else if (TJS_SUCCEEDED(
                         hr = obj->IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), obj)) &&
                     hr == TJS_S_TRUE)
            {
                // 先枚举成员（key 为裸字符串，value 递归），保证 count 与实际写出一致
                struct EnumCb : tTJSDispatch
                {
                    std::vector<std::pair<ttstr, tTJSVariant>>* out;
                    EnumCb(std::vector<std::pair<ttstr, tTJSVariant>>* out) : out(out) {}
                    virtual tjs_error FuncCall(tjs_uint32 flag, const tjs_char* membername,
                                               tjs_uint32* hint, tTJSVariant* result,
                                               tjs_int numparams, tTJSVariant** param,
                                               iTJSDispatch2* objthis)
                    {
                        if (numparams >= 3)
                        {
                            ttstr name(*param[0]);
                            out->emplace_back(name, *param[2]);
                        }
                        if (result)
                            *result = true;
                        return TJS_S_OK;
                    }
                };
                std::vector<std::pair<ttstr, tTJSVariant>> entries;
                EnumCb* cb = new EnumCb(&entries);
                tTJSVariantClosure closure(cb);
                obj->EnumMembers(TJS_IGNOREPROP, &closure, obj);
                cb->Release();
                Tag(0xC1);
                I32((tjs_int32)entries.size());
                for (size_t i = 0; i < entries.size(); i++)
                {
                    WStr(entries[i].first.c_str());
                    Value(entries[i].second);
                }
            }
            else
            {
                // 其它对象按 null 写出（与原版容错一致）
                Tag(0x01);
            }
            break;
        }
        case tvtString:
        {
            ttstr s(const_cast<tTJSVariant&>(v).AsStringNoAddRef());
            Tag(0x02);
            WStr(s.c_str());
            break;
        }
        case tvtOctet:
        {
            tTJSVariantOctet* oct = const_cast<tTJSVariant&>(v).AsOctetNoAddRef();
            tjs_int n = oct ? (tjs_int)oct->GetLength() : 0;
            Tag(0x03);
            I32(n);
            if (n > 0)
                Raw(oct->GetData(), (size_t)n);
            break;
        }
        case tvtInteger:
            Tag(0x04);
            I64((tjs_int64)(tTVInteger)v);
            break;
        case tvtReal:
            Tag(0x05);
            F64((double)v);
            break;
        default:
            Tag(0x00);
            break;
    }
}

//----------------------------------------------------------------------
// 读取器
//----------------------------------------------------------------------
struct Reader
{
    const tjs_uint8* p;
    const tjs_uint8* end;
    const tjs_uint8* base;
    std::vector<tjs_uint8> decoded;
    Guard g;
    bool ok;

    void Init(const tjs_uint8* data, size_t n, const ttstr* outerIv)
    {
        p = data;
        base = data;
        end = data + n;
        ok = n >= 16;
        if (ok)
        {
            char version = (char)data[4];
            if ((version != 'n' && version != '4') || data[5] != 's' || data[6] != '0' ||
                data[7] != 0)
            {
                ok = false;
                return;
            }
            p += 8; // 魔数
            tjs_uint32 marker;
            ok = Read32(marker);
            if (ok)
            {
                tjs_uint16 codeflag, charsetlen;
                ok = Read16(codeflag) && Read16(charsetlen);
                // charset 区即 IV（crypt==1 时参与密钥派生）
                const tjs_uint8* iv = p;
                size_t ivlen = charsetlen;
                if (ok && charsetlen)
                    ok = Skip((size_t)charsetlen);
                std::vector<tjs_uint8> ivBytes;
                if (ok)
                {
                    if (outerIv && !outerIv->IsEmpty())
                    {
                        // 本项目 ttstr 内部即 UTF-8，直接取原始字节
                        const std::string& s = outerIv->AsStdString();
                        ivBytes.assign(s.begin(), s.end());
                    }
                    else
                    {
                        ivBytes.assign(iv, iv + ivlen);
                    }
                }
                g.Init(marker);
                if (ok && version == '4')
                {
                    decoded = DecodeV1Payload(p, (size_t)(end - p), marker,
                                              codeflag, ivBytes);
                    p = decoded.data();
                    base = decoded.data();
                    end = decoded.data() + decoded.size();
                }
                else if (ok && codeflag == 1)
                {
                    // v0 加密：payload 解密后直接按值流解析（不解压）
                    decoded.assign(p, end);
                    DecryptPackinOne(decoded, marker, ivBytes);
                    p = decoded.data();
                    base = decoded.data();
                    end = decoded.data() + decoded.size();
                }
                else if (ok && codeflag != 0)
                {
                    ok = false;
                }
            }
        }
    }
    bool Skip(size_t n)
    {
        if (p + n > end)
            return false;
        p += n;
        return true;
    }
    bool Read16(tjs_uint16& v)
    {
        if (p + 2 > end)
            return false;
        v = (tjs_uint16)(p[0] | (p[1] << 8));
        p += 2;
        return true;
    }
    bool Read32(tjs_uint32& v)
    {
        if (p + 4 > end)
            return false;
        v = (tjs_uint32)(p[0] | (p[1] << 8) | (p[2] << 16) | ((tjs_uint32)p[3] << 24));
        p += 4;
        return true;
    }
    bool Read64(tjs_uint64& v)
    {
        tjs_uint32 lo, hi;
        if (!Read32(lo) || !Read32(hi))
            return false;
        v = ((tjs_uint64)hi << 32) | lo;
        return true;
    }

    bool TagByte(tjs_uint8& t, tjs_uint8& guard)
    {
        if (p + 2 > end)
            return false;
        t = p[0];
        guard = p[1];
        p += 2;
        return true;
    }

    tTJSVariant Value()
    {
        tjs_uint8 t, guard;
        if (!TagByte(t, guard))
        {
            ok = false;
            return tTJSVariant();
        }
        tjs_uint8 expect = (t == 0x00) ? g.Peek() : g.Next();
        if (guard != expect)
        {
            if (ok) // 首次失配
            {
#ifdef __ANDROID__
                char b[128];
                TJS_snprintf(b, sizeof(b),
                             "[diag] packone guard mismatch: off=%d tag=%02x got=%02x want=%02x",
                             (int)(p - 2 - base), t, guard, expect);
                TVPAddLog(ttstr(TJS_N(b)));
#endif
            }
            ok = false; // guard 不匹配：标记失败但继续（与原版一致）
        }
        switch (t)
        {
            case 0x00:
                return tTJSVariant();
            case 0x01:
                return tTJSVariant((iTJSDispatch2*)NULL, (iTJSDispatch2*)NULL);
            case 0x02:
            {
                tjs_uint32 n;
                if (!Read32(n) || !Skip((size_t)n * 2))
                {
                    ok = false;
                    return tTJSVariant();
                }
                // 文件为 UTF-16LE；转换为宿主窄字符 TJS 字符串
                const tjs_wchar* ws = (const tjs_wchar*)(p - (size_t)n * 2);
                tjs_int64 bl = TVPWideCharToUtf8String(ws, NULL, n);
                if (bl < 0)
                {
                    ok = false;
                    return tTJSVariant();
                }
                std::vector<char> tmp((size_t)bl + 1);
                TVPWideCharToUtf8String(ws, tmp.data(), n);
                tmp[(size_t)bl] = 0;
                return tTJSVariant(ttstr(tmp.data()));
            }
            case 0x03:
            {
                tjs_uint32 n;
                if (!Read32(n) || !Skip(n))
                {
                    ok = false;
                    return tTJSVariant();
                }
                return tTJSVariant(p - n, (tjs_uint)n);
            }
            case 0x04:
            {
                tjs_uint64 v;
                if (!Read64(v))
                {
                    ok = false;
                    return tTJSVariant();
                }
                return tTJSVariant((tTVInteger)(tjs_int64)v);
            }
            case 0x05:
            {
                tjs_uint64 v;
                if (!Read64(v))
                {
                    ok = false;
                    return tTJSVariant();
                }
                double d;
                memcpy(&d, &v, 8);
                return tTJSVariant(d);
            }
            case 0x81:
            {
                tjs_uint32 n;
                if (!Read32(n))
                {
                    ok = false;
                    return tTJSVariant();
                }
                iTJSDispatch2* arr = TJSCreateArrayObject();
                tTJSVariant ret;
                try
                {
                    for (tjs_uint32 i = 0; i < n; i++)
                    {
                        tTJSVariant item = Value();
                        arr->PropSetByNum(TJS_MEMBERENSURE, (tjs_int)i, &item, arr);
                    }
                    ret = tTJSVariant(arr, arr);
                }
                catch (...)
                {
                    arr->Release();
                    throw;
                }
                arr->Release();
                return ret;
            }
            case 0xC1:
            {
                tjs_uint32 n;
                if (!Read32(n))
                {
                    ok = false;
                    return tTJSVariant();
                }
                iTJSDispatch2* dic = TJSCreateDictionaryObject();
                tTJSVariant ret;
                try
                {
                    for (tjs_uint32 i = 0; i < n; i++)
                    {
                        tjs_uint32 klen;
                        if (!Read32(klen) || !Skip((size_t)klen * 2))
                        {
                            ok = false;
                            break;
                        }
                        const tjs_wchar* ws = (const tjs_wchar*)(p - (size_t)klen * 2);
                        tjs_int64 bl = TVPWideCharToUtf8String(ws, NULL, klen);
                        if (bl < 0)
                        {
                            ok = false;
                            break;
                        }
                        std::vector<char> tmp((size_t)bl + 1);
                        TVPWideCharToUtf8String(ws, tmp.data(), klen);
                        tmp[(size_t)bl] = 0;
                        ttstr key(tmp.data());
                        tTJSVariant val = Value();
                        dic->PropSet(TJS_MEMBERENSURE, key.c_str(), NULL, &val, dic);
                    }
                    ret = tTJSVariant(dic, dic);
                }
                catch (...)
                {
                    dic->Release();
                    throw;
                }
                dic->Release();
                return ret;
            }
            default:
                ok = false;
                return tTJSVariant();
        }
    }
};

//----------------------------------------------------------------------
// 公开接口
//----------------------------------------------------------------------
bool IsPackOne(const tjs_uint8* header, size_t size)
{
    return size >= 8 && header[0] == 'T' && header[1] == 'J' && header[2] == 'S' &&
           (header[3] == '/' || header[3] == '\\') &&
           (header[4] == 'n' || header[4] == '4') && header[5] == 's' && header[6] == '0' &&
           header[7] == 0;
}

// 解析整包（返回根值；格式错误抛异常）。
// outerIv 非空时覆盖头部 IV（crypt==1 密钥派生用，对应
// Scripts.loadDataPack 的 options.outeriv）
tTJSVariant ParsePack(const tjs_uint8* data, size_t size, const ttstr* outerIv)
{
    Reader r;
    r.Init(data, size, outerIv);
    if (!r.ok)
        TVPThrowExceptionMessage(TJS_N("datapack malformed"));
    tTJSVariant root = r.Value();
    tjs_uint32 trailer = 0;
    bool trailerRead = r.Read32(trailer);
#ifdef __ANDROID__
    if (!trailerRead || trailer != r.g.Trailer() || !r.ok)
    {
        char buf[256];
        TJS_snprintf(buf, sizeof(buf),
                     "[diag] packone fail: off=%d ok=%d trailerRead=%d file=%08x want=%08x",
                     (int)(r.p - r.base), (int)r.ok, (int)trailerRead, trailer, r.g.Trailer());
        TVPAddLog(ttstr(TJS_N(buf)));
    }
#endif
    if (!trailerRead || trailer != r.g.Trailer() || !r.ok)
        TVPThrowExceptionMessage(TJS_N("datapack type check failed"));
    return root;
}

std::vector<tjs_uint8> WritePack(const tTJSVariant& v)
{
    Writer w;
    w.Init();
    w.Value(v);
    w.Finish();
    return w.buf;
}

bool LooksLikeLegacyText(const tjs_uint8* data, size_t size)
{
    return data && size >= 5 && data[0] == 0xfe && data[1] == 0xfe && data[2] <= 2 &&
           data[3] == 0xff && data[4] == 0xfe;
}

static tjs_uint64 LegacyRead64(const tjs_uint8* p)
{
    tjs_uint64 value = 0;
    for (int i = 0; i < 8; ++i)
        value |= (tjs_uint64)p[i] << (i * 8);
    return value;
}

bool DecodeLegacyText(const tjs_uint8* data, size_t size, std::string& utf8)
{
    utf8.clear();
    if (!LooksLikeLegacyText(data, size))
        return false;

    constexpr size_t MaxTextBytes = 64 * 1024 * 1024;
    const tjs_uint8 mode = data[2];
    std::vector<tjs_wchar> wide;
    if (mode == 2)
    {
        if (size < 21)
            return false;
        const tjs_uint64 compressed = LegacyRead64(data + 5);
        const tjs_uint64 uncompressed = LegacyRead64(data + 13);
        if (compressed > MaxTextBytes || uncompressed > MaxTextBytes ||
            compressed > size - 21 || (uncompressed & 1) != 0)
            return false;
        if (uncompressed == 0)
            return true;
        std::vector<tjs_uint8> bytes((size_t)uncompressed + 1, 0);
        uLongf destlen = (uLongf)uncompressed;
        if (uncompress(bytes.data(), &destlen, data + 21, (uLong)compressed) != Z_OK ||
            destlen != uncompressed)
            return false;
        const size_t count = (size_t)(uncompressed / 2);
        wide.resize(count + 1, 0);
        for (size_t i = 0; i < count; ++i)
            wide[i] = (tjs_wchar)(bytes[2 * i] | ((uint32_t)bytes[2 * i + 1] << 8));
    }
    else
    {
        if (((size - 5) & 1) != 0)
            return false;
        const size_t count = (size - 5) / 2;
        wide.resize(count + 1, 0);
        for (size_t i = 0; i < count; ++i)
        {
            uint16_t ch = (uint16_t)(data[5 + 2 * i] | ((uint32_t)data[6 + 2 * i] << 8));
            if (mode == 0)
            {
                if (ch >= 0x20)
                    ch ^= (uint16_t)(((ch & 0xfe) << 8) ^ 1);
            }
            else
            {
                ch = (uint16_t)(((ch & 0xaaaa) >> 1) | ((ch & 0x5555) << 1));
            }
            wide[i] = (tjs_wchar)ch;
        }
    }

    const size_t count = wide.size() - 1;
    const tjs_int64 bytes = TVPWideCharToUtf8String(wide.data(), NULL, count);
    if (bytes < 0)
        return false;
    utf8.resize((size_t)bytes);
    if (bytes > 0)
        TVPWideCharToUtf8String(wide.data(), &utf8[0], count);
    return true;
}

} // namespace packone
} // namespace TJS
