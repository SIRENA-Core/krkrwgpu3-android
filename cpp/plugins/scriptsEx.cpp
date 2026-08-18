#include "ncbind/ncbind.hpp"
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "TVPPlugin.h"
#include "TVPStorage.h"
#include "TVPMsg.h"
#include "TextStream.h"
#include "tjsArray.h"
#include "TVPScript.h"
#include "TVPDebug.h"

#include "md5.h"

#define NCB_MODULE_NAME TJS_N("scriptsEx.dll")

//===========================================================================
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
// trailer = 根值结束后三个寄存器的混淆组合。
//===========================================================================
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
        memset(block, 0, sizeof(block));
        memcpy(block, seed, seedlen > 64 ? 64 : seedlen);
        Blake2sCompress(h, block, 64 + seedlen, true);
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

static void DecryptCodeflag1(std::vector<tjs_uint8>& data, tjs_uint32 marker)
{
    tjs_uint8 key[32];
    Blake2sKeyedMarker(NULL, 0, marker, key);
    tjs_uint32 outeriv = XXH32(NULL, 0, marker);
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
                    v = 0xFFFFFFFFU;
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
        if (offset == 0 || offset > out.size() - start)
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

static std::vector<tjs_uint8> DecodeV1Payload(const tjs_uint8* payload,
                                              size_t payloadSize,
                                              tjs_uint32 marker,
                                              tjs_uint16 codeflag)
{
    std::vector<tjs_uint8> tmp(payload, payload + payloadSize);
    if (codeflag == 1)
        DecryptCodeflag1(tmp, marker);
    else if (codeflag != 0)
        TVPThrowExceptionMessage(TJS_N("datapack crypt mode not supported"));

    std::vector<tjs_uint8> out;
    const size_t maxOut = tmp.size() * 64 + 4096;
    size_t p = 0;
    while (p < tmp.size())
    {
        if (p + 2 > tmp.size())
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        size_t blockSize = (size_t)tmp[p] | ((size_t)tmp[p + 1] << 8);
        p += 2;
        if (blockSize == 0 || p + blockSize > tmp.size())
            TVPThrowExceptionMessage(TJS_N("datapack lz4 malformed"));
        Lz4DecompressBlock(tmp.data() + p, blockSize, out, maxOut);
        p += blockSize;
    }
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
                        if (numparams >= 2)
                        {
                            ttstr name(*param[0]);
                            out->emplace_back(name, *param[1]);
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

    void Init(const tjs_uint8* data, size_t n)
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
                if (ok && charsetlen)
                    ok = Skip((size_t)charsetlen);
                g.Init(marker);
                if (ok && version == '4')
                {
                    decoded = DecodeV1Payload(p, (size_t)(end - p), marker, codeflag);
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

// 解析整包（返回根值；格式错误抛异常）
static tTJSVariant ParsePack(const tjs_uint8* data, size_t size)
{
    Reader r;
    r.Init(data, size);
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

} // namespace packone

template<typename CHAR, typename MASK>
int bitap_fuzzy_bitwise_search(const CHAR* text,
                               const size_t text_len,
                               const CHAR* pattern,
                               const size_t pattern_len,
                               size_t k,
                               size_t maskbits = sizeof(MASK))
{
    typedef std::numeric_limits<MASK> MaskLimit;
    static_assert(MaskLimit::is_integer && !MaskLimit::is_signed && (MaskLimit::radix == 2),
                  "MASK must be unsigned integer type");

    if (!text || !text_len || !pattern)
        return -3; // invalid args
    if (!pattern_len)
        return 0; // no search pattern (= found first)
    else if (pattern_len >= sizeof(MASK) * MaskLimit::digits)
        return -2; // too long pattern

    const size_t char_mask = (size_t)((1uLL << maskbits) - 1);
    const MASK eop = (MASK)(1uLL << pattern_len);

    typedef std::vector<MASK> MaskTable;
    MaskTable R(k + 1, (MASK)~1uLL);
    MaskTable pattern_mask(char_mask + 1, (MASK)~0uLL);

    // initialize the pattern bitmasks
    for (size_t i = 0; i < pattern_len; ++i)
        pattern_mask[char_mask & pattern[i]] &= (MASK) ~(1uLL << i);

    for (size_t i = 0; i < text_len; ++i)
    {
        // update the bit arrays
        MASK old_Rd1 = R[0];
        const MASK text_mask = pattern_mask[char_mask & text[i]];

        R[0] |= text_mask;
        R[0] <<= 1;

        for (size_t d = 1; d <= k; ++d)
        {
            const MASK tmp = R[d];
            // substitution is all we care about
            R[d] = (old_Rd1 & (R[d] | text_mask)) << 1;
            old_Rd1 = tmp;
        }

        if (0 == (R[k] & eop))
        {
            const int result = (1 + i - pattern_len);
            assert(result >= 0);
            return result;
        }
    }
    return -1; // not found
}
static bool _CatchFuncCall(void* data, const tTVPExceptionDesc& desc)
{
    throw desc;
}
struct t_iTJSDispatch2_AddRef
{
    tjs_uint _ret;
    iTJSDispatch2* _this;

    t_iTJSDispatch2_AddRef(iTJSDispatch2* _this_) : _this(_this_) {}
};
struct t_iTJSDispatch2_PropGet
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    const tjs_char* membername;
    tjs_uint32* hint;
    tTJSVariant* result;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropGet(iTJSDispatch2* _this_,
                            tjs_uint32 flag_,
                            const tjs_char* membername_,
                            tjs_uint32* hint_,
                            tTJSVariant* result_,
                            iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        membername(membername_),
        hint(hint_),
        result(result_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropGet(void* data)
{
    t_iTJSDispatch2_PropGet* arg = (t_iTJSDispatch2_PropGet*)data;
    arg->_ret =
        arg->_this->PropGet(arg->flag, arg->membername, arg->hint, arg->result, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropGet(iTJSDispatch2* _this,
                                    tjs_uint32 flag,
                                    const tjs_char* membername,
                                    tjs_uint32* hint,
                                    tTJSVariant* result,
                                    iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropGet arg(_this, flag, membername, hint, result, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropGet, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
static void _Try_iTJSDispatch2_AddRef(void* data)
{
    t_iTJSDispatch2_AddRef* arg = (t_iTJSDispatch2_AddRef*)data;
    arg->_ret = arg->_this->AddRef(

    );
}
tjs_uint Try_iTJSDispatch2_AddRef(iTJSDispatch2* _this)
{
    t_iTJSDispatch2_AddRef arg(_this);
    TVPDoTryBlock(_Try_iTJSDispatch2_AddRef, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
struct t_iTJSDispatch2_PropGetByNum
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    tjs_int num;
    tTJSVariant* result;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropGetByNum(iTJSDispatch2* _this_,
                                 tjs_uint32 flag_,
                                 tjs_int num_,
                                 tTJSVariant* result_,
                                 iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        num(num_),
        result(result_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropGetByNum(void* data)
{
    t_iTJSDispatch2_PropGetByNum* arg = (t_iTJSDispatch2_PropGetByNum*)data;
    arg->_ret = arg->_this->PropGetByNum(arg->flag, arg->num, arg->result, arg->objthis);
}
struct t_iTJSDispatch2_PropSet
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    const tjs_char* membername;
    tjs_uint32* hint;
    const tTJSVariant* param;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropSet(iTJSDispatch2* _this_,
                            tjs_uint32 flag_,
                            const tjs_char* membername_,
                            tjs_uint32* hint_,
                            const tTJSVariant* param_,
                            iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        membername(membername_),
        hint(hint_),
        param(param_),
        objthis(objthis_)
    {
        ;
    }
};
tjs_error Try_iTJSDispatch2_PropGetByNum(
    iTJSDispatch2* _this, tjs_uint32 flag, tjs_int num, tTJSVariant* result, iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropGetByNum arg(_this, flag, num, result, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropGetByNum, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
static void _Try_iTJSDispatch2_PropSet(void* data)
{
    t_iTJSDispatch2_PropSet* arg = (t_iTJSDispatch2_PropSet*)data;
    arg->_ret =
        arg->_this->PropSet(arg->flag, arg->membername, arg->hint, arg->param, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropSet(iTJSDispatch2* _this,
                                    tjs_uint32 flag,
                                    const tjs_char* membername,
                                    tjs_uint32* hint,
                                    const tTJSVariant* param,
                                    iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropSet arg(_this, flag, membername, hint, param, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropSet, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}
struct t_iTJSDispatch2_PropSetByNum
{
    tjs_error _ret;
    iTJSDispatch2* _this;
    tjs_uint32 flag;
    tjs_int num;
    const tTJSVariant* param;
    iTJSDispatch2* objthis;

    t_iTJSDispatch2_PropSetByNum(iTJSDispatch2* _this_,
                                 tjs_uint32 flag_,
                                 tjs_int num_,
                                 const tTJSVariant* param_,
                                 iTJSDispatch2* objthis_)
      : _this(_this_),
        flag(flag_),
        num(num_),
        param(param_),
        objthis(objthis_)
    {
        ;
    }
};
static void _Try_iTJSDispatch2_PropSetByNum(void* data)
{
    t_iTJSDispatch2_PropSetByNum* arg = (t_iTJSDispatch2_PropSetByNum*)data;
    arg->_ret = arg->_this->PropSetByNum(arg->flag, arg->num, arg->param, arg->objthis);
}
tjs_error Try_iTJSDispatch2_PropSetByNum(iTJSDispatch2* _this,
                                         tjs_uint32 flag,
                                         tjs_int num,
                                         const tTJSVariant* param,
                                         iTJSDispatch2* objthis)
{
    t_iTJSDispatch2_PropSetByNum arg(_this, flag, num, param, objthis);
    TVPDoTryBlock(_Try_iTJSDispatch2_PropSetByNum, _CatchFuncCall, nullptr, &arg);
    return arg._ret;
}

/**
 * メソッド追加用
 */
class ScriptsAdd
{

public:
    ScriptsAdd(){};

    /**
     * メンバ名一覧の取得
     */
    static tjs_error getKeys(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);
    /**
     * メンバの個数の取得
     */
    static tjs_error getCount(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis);
    /**
     * コンテキストの取得
     */
    static tTJSVariant getObjectContext(tTJSVariant obj);

    /**
     * コンテキストが null かどうか判定
     */
    static bool isNullContext(tTJSVariant obj);

    //----------------------------------------------------------------------
    // 構造体比較関数
    static bool equalStruct(tTJSVariant v1, tTJSVariant v2);

    //----------------------------------------------------------------------
    // 構造体比較関数(数字の比較はゆるい)
    static bool equalStructNumericLoose(tTJSVariant v1, tTJSVariant v2);

    //----------------------------------------------------------------------
    // 全配列・辞書巡回
    static tjs_error foreach (tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant * *param,
                              iTJSDispatch2 * objthis);

    //----------------------------------------------------------------------
    // hash値取得
    static tjs_error getMD5HashString(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // オブジェクト複製
    static tTJSVariant clone(tTJSVariant v1);

    //----------------------------------------------------------------------
    // フラグ指定つきプロパティ操作
    static tjs_error propSet(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);
    static tjs_error propGet(tTJSVariant* result,
                             tjs_int numparams,
                             tTJSVariant** param,
                             iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // (const)つき辞書／配列を安全に評価
    static tjs_error safeEvalStorage(tTJSVariant* result,
                                     tjs_int numparams,
                                     tTJSVariant** param,
                                     iTJSDispatch2* objthis);

    //----------------------------------------------------------------------
    // あいまい文字列検索（bitapアルゴリズムによる）
    static tjs_error stringFuzzySearch(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis);

    /**
     * データパック読み込み（Kirikiroid2 補助スクリプト互換）
     * ゲームスクリプトで一般的な
     *   Scripts.loadDataPack = function(path) { return [].loadStruct(path); };
     * をネイティブ実装として提供する。
     */
    static tjs_error loadDataPack(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis);
    static tjs_error saveDataPack(tTJSVariant* result,
                                  tjs_int numparams,
                                  tTJSVariant** param,
                                  iTJSDispatch2* objthis);
    static tjs_error makeDataPackDigest(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis);
    static tjs_error makeDataPackThumb(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis);

private:
    /**
     * メンバ名一覧の取得
     */
    static void _getKeys(tTJSVariant* result, tTJSVariant& obj);
};

/**
 * 辞書のキー一覧取得用
 */
class DictMemberGetCaller : public tTJSDispatch /** EnumMembers 用 */
{
public:
    DictMemberGetCaller(iTJSDispatch2* array) : array(array){};
    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (numparams > 1)
        {
            tTVInteger flag = param[1]->AsInteger();
            static tjs_uint addHint = 0;
            if (!(flag & TJS_HIDDENMEMBER))
            {
                array->FuncCall(0, TJS_N("add"), &addHint, 0, 1, &param[0], array);
            }
        }
        if (result)
        {
            *result = true;
        }
        return TJS_S_OK;
    }

protected:
    iTJSDispatch2* array;
};

//----------------------------------------------------------------------
// 辞書を作成
tTJSVariant createDictionary(void)
{
    iTJSDispatch2* obj = TJSCreateDictionaryObject();
    tTJSVariant result(obj, obj);
    obj->Release();
    return result;
}

//----------------------------------------------------------------------
// 配列を作成
tTJSVariant createArray(void)
{
    iTJSDispatch2* obj = TJSCreateArrayObject();
    tTJSVariant result(obj, obj);
    obj->Release();
    return result;
}

//----------------------------------------------------------------------
// 辞書の要素を全比較するCaller
class DictMemberCompareCaller : public tTJSDispatch
{
public:
    tTJSVariantClosure& target;
    bool match;

    DictMemberCompareCaller(tTJSVariantClosure& _target) : target(_target), match(true) {}

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (result)
            *result = true;
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                const tjs_char* key = param[0]->GetString();
                tTJSVariant value = *param[2];
                tTJSVariant targetValue;
                if (target.PropGet(TJS_MEMBERMUSTEXIST, key, NULL, &targetValue, NULL) == TJS_S_OK)
                {
                    match = match && ScriptsAdd::equalStruct(value, targetValue);
                    if (result)
                        *result = match;
                }
                else
                {
                    match = false;
                    if (result)
                    {
                        *result = match;
                    }
                }
            }
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 辞書の要素を全比較するCaller(数字の比較はゆるい)
class DictMemberCompareNumericLooseCaller : public tTJSDispatch
{
public:
    tTJSVariantClosure& target;
    bool match;

    DictMemberCompareNumericLooseCaller(tTJSVariantClosure& _target) : target(_target), match(true)
    {
    }

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        if (result)
            *result = true;
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                const tjs_char* key = param[0]->GetString();
                tTJSVariant value = *param[2];
                tTJSVariant targetValue;
                if (target.PropGet(0, key, NULL, &targetValue, NULL) == TJS_S_OK)
                {
                    match = match && ScriptsAdd::equalStructNumericLoose(value, targetValue);
                    if (result)
                        *result = match;
                }
            }
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 辞書を巡回するcaller
class DictIterateCaller : public tTJSDispatch
{
public:
    iTJSDispatch2* func;
    iTJSDispatch2* functhis;
    tTJSVariant** paramList;
    tjs_int paramCount;
    tTJSVariant breakResult;

    DictIterateCaller(iTJSDispatch2* func,
                      iTJSDispatch2* functhis,
                      tTJSVariant** _paramList,
                      tjs_int _paramCount)
      : func(func),
        functhis(functhis),
        paramList(_paramList),
        paramCount(_paramCount)
    {
    }

    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        breakResult.Clear();
        if (numparams > 1)
        {
            if ((int)*param[1] != TJS_HIDDENMEMBER)
            {
                paramList[0] = param[0];
                paramList[1] = param[2];
                (void)func->FuncCall(0, NULL, NULL, &breakResult, paramCount, paramList, functhis);
            }
        }
        if (result)
        {
            *result = breakResult.Type() == tvtVoid;
        }
        return TJS_S_OK;
    }
};

//----------------------------------------------------------------------
// 変数
tjs_uint32 countHint;

void ScriptsAdd::_getKeys(tTJSVariant* result, tTJSVariant& obj)
{
    if (result)
    {
        iTJSDispatch2* array = TJSCreateArrayObject();
        DictMemberGetCaller* caller = new DictMemberGetCaller(array);
        tTJSVariantClosure closure(caller);
        obj.AsObjectClosureNoAddRef().EnumMembers(TJS_IGNOREPROP | TJS_ENUM_NO_VALUE, &closure,
                                                  NULL);
        caller->Release();
        static tjs_uint sortHint = 0;
        // 返すキーはソートする
        array->FuncCall(0, TJS_N("sort"), &sortHint, 0, 0, 0, array);
        *result = tTJSVariant(array, array);
        array->Release();
    }
}

/**
 * メンバ名一覧の取得
 */
tjs_error ScriptsAdd::getKeys(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    _getKeys(result, *param[0]);
    return TJS_S_OK;
}

/**
 * メンバの個数の取得
 */
tjs_error ScriptsAdd::getCount(tTJSVariant* result,
                               tjs_int numparams,
                               tTJSVariant** param,
                               iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;
    if (result)
    {
        tjs_int count;
        param[0]->AsObjectClosureNoAddRef().GetCount(&count, NULL, NULL, NULL);
        *result = count;
    }
    return TJS_S_OK;
}

/**
 * コンテキストの取得
 */
tTJSVariant ScriptsAdd::getObjectContext(tTJSVariant obj)
{
    iTJSDispatch2* objthis = obj.AsObjectClosureNoAddRef().ObjThis;
    return tTJSVariant(objthis, objthis);
}

/**
 * コンテキストが null かどうか判定
 */
bool ScriptsAdd::isNullContext(tTJSVariant obj)
{
    return obj.AsObjectClosureNoAddRef().ObjThis == NULL;
}

//----------------------------------------------------------------------
// 構造体比較関数
bool ScriptsAdd::equalStruct(tTJSVariant v1, tTJSVariant v2)
{
    // タイプがオブジェクトなら特殊判定
    if (v1.Type() == tvtObject && v2.Type() == tvtObject)
    {
        if (v1.AsObjectNoAddRef() == v2.AsObjectNoAddRef())
            return true;

        tTJSVariantClosure& o1 = v1.AsObjectClosureNoAddRef();
        tTJSVariantClosure& o2 = v2.AsObjectClosureNoAddRef();

        // 関数どうしなら特別扱いで関数比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE)
            return v1.DiscernCompare(v2);

        // Arrayどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            // 長さが一致していなければ比較失敗
            tTJSVariant o1Count, o2Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            (void)o2.PropGet(0, TJS_N("count"), &countHint, &o2Count, NULL);
            if (!o1Count.DiscernCompare(o2Count))
                return false;
            // 全項目を順番に比較
            tjs_int count = o1Count;
            tTJSVariant o1Val, o2Val;
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &o1Val, NULL);
                (void)o2.PropGetByNum(TJS_IGNOREPROP, i, &o2Val, NULL);
                if (!equalStruct(o1Val, o2Val))
                    return false;
            }
            return true;
        }

        // Dictionaryどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            // キー一覧が一致してなければ比較失敗
            tTJSVariant k1, k2;
            _getKeys(&k1, v1);
            _getKeys(&k2, v2);
            if (!equalStruct(k1, k2))
            {
                return false;
            }
            // 全項目を順番に比較
            DictMemberCompareCaller* caller = new DictMemberCompareCaller(o2);
            tTJSVariantClosure closure(caller);
            tTJSVariant(o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL));
            bool result = caller->match;
            caller->Release();
            return result;
        }
    }

    return v1.DiscernCompare(v2);
}

//----------------------------------------------------------------------
// 構造体比較関数(数字の比較はゆるい)
bool ScriptsAdd::equalStructNumericLoose(tTJSVariant v1, tTJSVariant v2)
{
    // タイプがオブジェクトなら特殊判定
    if (v1.Type() == tvtObject && v2.Type() == tvtObject)
    {
        if (v1.AsObjectNoAddRef() == v2.AsObjectNoAddRef())
            return true;

        tTJSVariantClosure& o1 = v1.AsObjectClosureNoAddRef();
        tTJSVariantClosure& o2 = v2.AsObjectClosureNoAddRef();

        // 関数どうしなら特別扱いで関数比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Function"), NULL) == TJS_S_TRUE)
            return v1.DiscernCompare(v2);

        // Arrayどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            // 長さが一致していなければ比較失敗
            tTJSVariant o1Count, o2Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            (void)o2.PropGet(0, TJS_N("count"), &countHint, &o2Count, NULL);
            if (!o1Count.DiscernCompare(o2Count))
                return false;
            // 全項目を順番に比較
            tjs_int count = o1Count;
            tTJSVariant o1Val, o2Val;
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &o1Val, NULL);
                (void)o2.PropGetByNum(TJS_IGNOREPROP, i, &o2Val, NULL);
                if (!equalStructNumericLoose(o1Val, o2Val))
                    return false;
            }
            return true;
        }

        // Dictionaryどうしなら全項目を比較
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE &&
            o2.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            // 項目数が一致していなければ比較失敗
            tjs_int o1Count, o2Count;
            (void)o1.GetCount(&o1Count, NULL, NULL, NULL);
            (void)o2.GetCount(&o2Count, NULL, NULL, NULL);
            if (o1Count != o2Count)
                return false;
            // 全項目を順番に比較
            DictMemberCompareNumericLooseCaller* caller =
                new DictMemberCompareNumericLooseCaller(o2);
            tTJSVariantClosure closure(caller);
            tTJSVariant(o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL));
            bool result = caller->match;
            caller->Release();
            return result;
        }
    }

    // 数字の場合は
    if ((v1.Type() == tvtInteger || v1.Type() == tvtReal) &&
        (v2.Type() == tvtInteger || v2.Type() == tvtReal))
        return v1.NormalCompare(v2);

    return v1.DiscernCompare(v2);
}

//----------------------------------------------------------------------
// 全配列・辞書巡回
tjs_error ScriptsAdd::foreach (tTJSVariant* result,
                               tjs_int numparams,
                               tTJSVariant * *param,
                               iTJSDispatch2 * objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure& obj = param[0]->AsObjectClosureNoAddRef();
    tTJSVariantClosure& funcClosure = param[1]->AsObjectClosureNoAddRef();

    // 実行対象関数を選択
    // 無名関数なら this コンテキストで動作させる
    iTJSDispatch2* func = funcClosure.Object;
    iTJSDispatch2* functhis = funcClosure.ObjThis;
    if (functhis == 0)
    {
        functhis = objthis;
    }

    // 配列の場合
    if (obj.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
    {

        tTJSVariant key, value;
        tTJSVariant** paramList = new tTJSVariant*[numparams];
        paramList[0] = &key;
        paramList[1] = &value;
        for (tjs_int i = 2; i < numparams; i++)
            paramList[i] = param[i];

        tTJSVariant arrayCount;
        (void)obj.PropGet(0, TJS_N("count"), &countHint, &arrayCount, NULL);
        tjs_int count = arrayCount;

        tTJSVariant breakResult;
        for (tjs_int i = 0; i < count; i++)
        {
            key = i;
            breakResult.Clear();
            (void)obj.PropGetByNum(TJS_IGNOREPROP, i, &value, NULL);
            (void)func->FuncCall(0, NULL, NULL, &breakResult, numparams, paramList, functhis);
            if (breakResult.Type() != tvtVoid)
            {
                break;
            }
        }
        if (result)
        {
            *result = breakResult;
        }

        delete[] paramList;
    }
    else
    {

        tTJSVariant** paramList = new tTJSVariant*[numparams];
        for (tjs_int i = 2; i < numparams; i++)
            paramList[i] = param[i];

        DictIterateCaller* caller = new DictIterateCaller(func, functhis, paramList, numparams);
        tTJSVariantClosure closure(caller);
        obj.EnumMembers(TJS_IGNOREPROP, &closure, NULL);
        if (result)
        {
            *result = caller->breakResult;
        }
        caller->Release();

        delete[] paramList;
    }
    return TJS_S_OK;
}

/**
 * octet の MD5ハッシュ値の取得
 * @param octet 対象オクテット
 * @return ハッシュ値（32文字の16進数ハッシュ文字列（小文字））
 */
tjs_error ScriptsAdd::getMD5HashString(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    tTJSVariantOctet* octet = param[0]->AsOctetNoAddRef();

    md5_state_t st;
    md5_init(&st);
    md5_append(&st, octet->GetData(), (int)octet->GetLength());

    tjs_uint8 buffer[16];
    md5_finish(&st, buffer);

    tjs_char ret[32 + 1];
    const tjs_char* hex = TJS_N("0123456789abcdef");
    for (tjs_int i = 0; i < 16; i++)
    {
        ret[i * 2] = hex[(buffer[i] >> 4) & 0xF];
        ret[i * 2 + 1] = hex[(buffer[i]) & 0xF];
    }
    ret[32] = 0;
    if (result)
        *result = ttstr(ret);
    return TJS_S_OK;
}

//----------------------------------------------------------------------
// 辞書の要素を全cloneするCaller
class DictMemberCloneCaller : public tTJSDispatch
{
public:
    DictMemberCloneCaller(iTJSDispatch2* dict) : dict(dict){};
    virtual tjs_error FuncCall(     // function invocation
        tjs_uint32 flag,            // calling flag
        const tjs_char* membername, // member name ( NULL for a default member )
        tjs_uint32* hint,           // hint for the member name (in/out)
        tTJSVariant* result,        // result
        tjs_int numparams,          // number of parameters
        tTJSVariant** param,        // parameters
        iTJSDispatch2* objthis      // object as "this"
    )
    {
        tTJSVariant value = ScriptsAdd::clone(*param[2]);
        dict->PropSet(TJS_MEMBERENSURE | (tjs_int)*param[1], param[0]->GetString(), 0, &value,
                      dict);
        if (result)
            *result = true;
        return TJS_S_OK;
    }

protected:
    iTJSDispatch2* dict;
};

//----------------------------------------------------------------------
// 構造体比較関数
tTJSVariant ScriptsAdd::clone(tTJSVariant obj)
{
    // タイプがオブジェクトなら細かく判定
    if (obj.Type() == tvtObject)
    {

        tTJSVariantClosure& o1 = obj.AsObjectClosureNoAddRef();
        if (!o1.Object)
            return obj; // nullなら無視

        // Arrayの複製
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Array"), NULL) == TJS_S_TRUE)
        {
            iTJSDispatch2* array = TJSCreateArrayObject();
            tTJSVariant o1Count;
            (void)o1.PropGet(0, TJS_N("count"), &countHint, &o1Count, NULL);
            tjs_int count = o1Count;
            tTJSVariant val;
            tTJSVariant* args[] = {&val};
            for (tjs_int i = 0; i < count; i++)
            {
                (void)o1.PropGetByNum(TJS_IGNOREPROP, i, &val, NULL);
                val = ScriptsAdd::clone(val);
                static tjs_uint addHint = 0;
                (void)array->FuncCall(0, TJS_N("add"), &addHint, 0, 1, args, array);
            }
            tTJSVariant result(array, array);
            array->Release();
            return result;
        }

        // Dictionaryの複製
        if (o1.IsInstanceOf(0, NULL, NULL, TJS_N("Dictionary"), NULL) == TJS_S_TRUE)
        {
            iTJSDispatch2* dict = TJSCreateDictionaryObject();
            DictMemberCloneCaller* caller = new DictMemberCloneCaller(dict);
            tTJSVariantClosure closure(caller);
            o1.EnumMembers(TJS_IGNOREPROP, &closure, NULL);
            caller->Release();
            tTJSVariant result(dict, dict);
            dict->Release();
            return result;
        }

        // cloneメソッドの呼び出しに成功すればそれを返す
        tTJSVariant result;
        static tjs_uint cloneHint = 0;
        if (o1.FuncCall(0, TJS_N("clone"), &cloneHint, &result, 0, NULL, NULL) == TJS_S_TRUE)
        {
            return result;
        }
    }

    return obj;
}

//----------------------------------------------------------------------
// フラグ指定つきプロパティ操作
tjs_error ScriptsAdd::propSet(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 3)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();

    tjs_uint32 flag = (numparams > 3) ? (tjs_uint32)param[3]->operator tjs_int() : TJS_MEMBERENSURE;
    return ((param[1]->Type() != tvtInteger)
                ? Try_iTJSDispatch2_PropSet(clo.Object, flag, param[1]->GetString(),
                                            param[1]->GetHint(), param[2], clo.ObjThis)
                : Try_iTJSDispatch2_PropSetByNum(clo.Object, flag, param[1]->operator tjs_int(),
                                                 param[2], clo.ObjThis));
}
tjs_error ScriptsAdd::propGet(tTJSVariant* result,
                              tjs_int numparams,
                              tTJSVariant** param,
                              iTJSDispatch2* objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;
    tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();

    tjs_uint32 flag =
        (numparams > 2) ? (tjs_uint32)param[2]->operator tjs_int() : TJS_MEMBERMUSTEXIST;
    return ((param[1]->Type() != tvtInteger)
                ? Try_iTJSDispatch2_PropGet(clo.Object, flag, param[1]->GetString(),
                                            param[1]->GetHint(), result, clo.ObjThis)
                : Try_iTJSDispatch2_PropGetByNum(clo.Object, flag, param[1]->operator tjs_int(),
                                                 result, clo.ObjThis));
}

//----------------------------------------------------------------------
// (const)つき辞書／配列を安全に評価
tjs_error ScriptsAdd::safeEvalStorage(tTJSVariant* result,
                                      tjs_int numparams,
                                      tTJSVariant** param,
                                      iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    ttstr name = *param[0];

    ttstr modestr;
    if (numparams >= 2 && param[1]->Type() != tvtVoid)
        modestr = *param[1];

    iTJSDispatch2* context =
        numparams >= 3 && param[2]->Type() != tvtVoid ? param[2]->AsObjectNoAddRef() : NULL;

    ttstr shortname(TVPExtractStorageName(name));

    iTJSTextReadStream* stream = TVPCreateTextStreamForRead(name, modestr);
    ttstr buffer;
    try
    {
        stream->Read(buffer, 0);
    }
    catch (...)
    {
        stream->Destruct();
        throw;
    }
    stream->Destruct();

    /*
    ttstr content(TJS_N("(const)["));
    content += buffer;
    content += TJS_N("]");
    buffer = content;
     */
    tjs_int length = buffer.length();
    tjs_char* top = buffer.AppendBuffer(8 + 1);                 // [MEMO] "(const)[]".length == 9
    memmove(top + 8, top, sizeof(tjs_char) * length);           // xxxxxxxx<buffer>x
    memcpy(top, TJS_N("(const)["), sizeof(tjs_char) * 8);       // (const)[<buffer>x
    memcpy(top + 8 + length, TJS_N("]"), sizeof(tjs_char) * 1); // (const)[<buffer>]
    buffer.FixLen();
    // TVPAddLog(buffer);

    tTJSVariant temp;
    TVPExecuteExpression(buffer, shortname, 0, context, &temp);
    if (result)
    {
        tTJSVariantClosure clo;
        clo = temp.AsObjectClosureNoAddRef();
        if (clo.Object)
        {
            clo.PropGetByNum(TJS_IGNOREPROP, 0, result, NULL);
        }
    }

    return TJS_S_OK;
}
//----------------------------------------------------------------------
// あいまい文字列検索（bitapアルゴリズムによる）
tjs_error ScriptsAdd::stringFuzzySearch(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis)
{
    if (numparams < 3)
        return TJS_E_BADPARAMCOUNT;

    ttstr text(*param[0]);
    ttstr pattern(*param[1]);
    tjs_int const maxign = *param[2];
    tjs_int const chbits = (numparams > 3 && param[3]->Type() != tvtVoid) ? (int)(*param[3]) : 7;

    tjs_int const plen = pattern.length();
    if (plen >= 64 || maxign < 0 || chbits <= 0 || chbits > 16)
        return TJS_E_INVALIDPARAM;

    tjs_int index = 0;
    if (plen < 32)
    {
        index = bitap_fuzzy_bitwise_search<tjs_char, tjs_uint32>(
            text.c_str(), text.length(), pattern.c_str(), plen, maxign, chbits);
    }
    else
    {
        index = bitap_fuzzy_bitwise_search<tjs_char, tjs_uint64>(
            text.c_str(), text.length(), pattern.c_str(), plen, maxign, chbits);
    }
    if (result)
        *result = index;
    return TJS_S_OK;
}
//----------------------------------------------------------------------
// データパック読み込み（PackinOne.dll 互換）
// Scripts.loadDataPack(src[, typecheck])
// 支持三种内容：
//   1) "TJS/ns0" PackinOne 数据包（游戏 UI 定义 *.pbd 等）
//   2) "KBAD" 二进制序列化（Array/Dictionary.loadStruct 格式）
//   3) 文本 TJS 表达式（"(const) %[...]"，引擎书签文件格式）
tjs_error ScriptsAdd::loadDataPack(tTJSVariant* result,
                                   tjs_int numparams,
                                   tTJSVariant** param,
                                   iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    std::vector<tjs_uint8> raw;
    ttstr name;
    ttstr mode;

    if (param[0]->Type() == tvtOctet)
    {
        // 内存数据（octet）
        tTJSVariantOctet* oct = param[0]->AsOctetNoAddRef();
        if (oct && oct->GetLength() > 0)
            raw.assign(oct->GetData(), oct->GetData() + oct->GetLength());
    }
    else
    {
        name = *param[0];
        if (numparams >= 2 && param[1]->Type() != tvtVoid)
            mode = *param[1];
        tTJSBinaryStream* bs = TVPCreateBinaryStreamForRead(name, mode);
        if (!bs)
            return TJS_E_INVALIDPARAM;
        try
        {
            tjs_uint64 sz = bs->GetSize();
            if (sz > 0 && sz < 64 * 1024 * 1024)
            {
                raw.resize((size_t)sz);
                bs->ReadBuffer(raw.data(), (tjs_uint)sz);
            }
        }
        catch (...)
        {
            delete bs;
            throw;
        }
        delete bs;
    }

    if (raw.empty())
        return TJS_E_INVALIDPARAM;

    // 1) PackinOne "TJS/ns0" / "TJS\\ns0"
    if (raw.size() >= 8 && raw[0] == 'T' && raw[1] == 'J' && raw[2] == 'S' &&
        (raw[3] == '/' || raw[3] == '\\'))
    {
#ifdef __ANDROID__
        TVPAddLog(ttstr(TJS_N("[diag] loadDataPack packone: ")) + name +
                  ttstr(TJS_N(" size=")) + ttstr((int)raw.size()) +
                  ttstr(TJS_N(" tjschar=")) + ttstr((int)sizeof(tjs_char)));
        try
        {
            ttstr safe(name);
            safe.Replace(TJS_N("/"), TJS_N("_"));
            ttstr out = TVPNativeLogLocation + ttstr(TJS_N("packok_")) + safe;
            FILE* fp = fopen(out.AsStdString().c_str(), "wb");
            if (fp)
            {
                fwrite(raw.data(), 1, raw.size(), fp);
                fclose(fp);
            }
        }
        catch (...)
        {
        }
#endif
        if (raw[3] == '\\')
            TVPThrowExceptionMessage(TJS_N("datapack big-endian not supported"));
        try
        {
            tTJSVariant root = packone::ParsePack(raw.data(), raw.size());
            if (result)
                *result = root;
            return TJS_S_OK;
        }
        catch (...)
        {
#ifdef __ANDROID__
            // 诊断：解析失败的包 dump 到 savedata 供离线分析
            try
            {
                ttstr safe(name);
                safe.Replace(TJS_N("/"), TJS_N("_"));
                ttstr out = TVPNativeLogLocation + ttstr(TJS_N("packdump_")) + safe;
                FILE* fp = fopen(out.AsStdString().c_str(), "wb");
                if (fp)
                {
                    fwrite(raw.data(), 1, raw.size(), fp);
                    fclose(fp);
                }
            }
            catch (...)
            {
            }
#endif
            throw;
        }
    }

    // 2) 文本 TJS 表达式（"(const) %[...]"）
    {
        ttstr content;
        if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE)
        {
            // UTF-16LE（引擎书签文件格式）→ 宿主窄字符
            const tjs_wchar* ws = (const tjs_wchar*)(raw.data() + 2);
            size_t wc = (raw.size() - 2) / 2;
            tjs_int64 bl = TVPWideCharToUtf8String(ws, NULL, wc);
            if (bl < 0)
                bl = 0;
            std::vector<char> tmp((size_t)bl + 1);
            TVPWideCharToUtf8String(ws, tmp.data(), wc);
            tmp[(size_t)bl] = 0;
            content = ttstr(tmp.data());
        }
        else
        {
            std::string s((const char*)raw.data(), raw.size());
            content = ttstr(s.c_str());
        }

        tTJSVariant val;
        TVPExecuteExpression(content, &val);
        if (result)
            *result = val;
        return TJS_S_OK;
    }
}
//----------------------------------------------------------------------
// Scripts.saveDataPack(dst, data[, options[, thumb]])
// 以 PackinOne "TJS/ns0" 格式写出（与 loadDataPack 路径 1 对称）。
tjs_error ScriptsAdd::saveDataPack(tTJSVariant* result,
                                   tjs_int numparams,
                                   tTJSVariant** param,
                                   iTJSDispatch2* objthis)
{
    if (numparams < 2)
        return TJS_E_BADPARAMCOUNT;

    ttstr name(*param[0]);
    const tTJSVariant& data = *param[1];

    packone::Writer w;
    w.Init();
    w.Value(data);
    w.Finish();

    tTJSBinaryStream* bs = TVPCreateBinaryStreamForWrite(name, ttstr());
    if (!bs)
        return TJS_E_INVALIDPARAM;
    try
    {
        bs->WriteBuffer(w.buf.data(), (tjs_uint)w.buf.size());
    }
    catch (...)
    {
        delete bs;
        throw;
    }
    delete bs;

    if (result)
        *result = true;
    return TJS_S_OK;
}
//----------------------------------------------------------------------
// Scripts.makeDataPackDigest(name, tick[, mask])
// 存档种子生成（FNV-1a 稳定散列，仅要求同输入同输出）。
tjs_error ScriptsAdd::makeDataPackDigest(tTJSVariant* result,
                                         tjs_int numparams,
                                         tTJSVariant** param,
                                         iTJSDispatch2* objthis)
{
    if (numparams < 1)
        return TJS_E_BADPARAMCOUNT;

    tjs_uint32 h = 2166136261u;
    ttstr name(*param[0]);
    const tjs_char* p = name.c_str();
    while (*p)
    {
        h ^= (tjs_uint32)(*p++);
        h *= 16777619u;
    }
    for (int i = 1; i < numparams && i <= 2; i++)
    {
        if (param[i]->Type() != tvtVoid)
        {
            tjs_uint64 v = (tjs_uint64)(tTVInteger)*param[i];
            for (int b = 0; b < 8; b++)
            {
                h ^= (tjs_uint32)((v >> (b * 8)) & 0xff);
                h *= 16777619u;
            }
        }
    }
    if (result)
        *result = (tjs_int32)h;
    return TJS_S_OK;
}
//----------------------------------------------------------------------
// Scripts.makeDataPackThumb(layer, ext, quality, component)
// 存档缩略图生成桩：返回 void（调用方允许缩略图为空）。
tjs_error ScriptsAdd::makeDataPackThumb(tTJSVariant* result,
                                        tjs_int numparams,
                                        tTJSVariant** param,
                                        iTJSDispatch2* objthis)
{
    if (result)
        result->Clear();
    return TJS_S_OK;
}
//----------------------------------------------------------------------
NCB_ATTACH_CLASS(ScriptsAdd, Scripts)
{
    RawCallback(TJS_N("getObjectKeys"), &ScriptsAdd::getKeys, TJS_STATICMEMBER);
    RawCallback(TJS_N("getObjectCount"), &ScriptsAdd::getCount, TJS_STATICMEMBER);
    NCB_METHOD(getObjectContext);
    NCB_METHOD(isNullContext);
    NCB_METHOD(equalStruct);
    NCB_METHOD(equalStructNumericLoose);
    RawCallback(TJS_N("foreach"), &ScriptsAdd::foreach, TJS_STATICMEMBER);
    RawCallback(TJS_N("getMD5HashString"), &ScriptsAdd::getMD5HashString, TJS_STATICMEMBER);
    NCB_METHOD(clone);

    RawCallback("propSet", &ScriptsAdd::propSet, TJS_STATICMEMBER);
    RawCallback("propGet", &ScriptsAdd::propGet, TJS_STATICMEMBER);
    Variant(TJS_N("pfMemberEnsure"), TJS_MEMBERENSURE);
    Variant(TJS_N("pfMemberMustExist"), TJS_MEMBERMUSTEXIST);
    Variant(TJS_N("pfIgnoreProp"), TJS_IGNOREPROP);
    Variant(TJS_N("pfHiddenMember"), TJS_HIDDENMEMBER);
    Variant(TJS_N("pfStaticMember"), TJS_STATICMEMBER);

    RawCallback(TJS_N("safeEvalStorage"), &ScriptsAdd::safeEvalStorage, TJS_STATICMEMBER);
    RawCallback(TJS_N("stringFuzzySearch"), &ScriptsAdd::stringFuzzySearch, TJS_STATICMEMBER);
    RawCallback(TJS_N("loadDataPack"), &ScriptsAdd::loadDataPack, TJS_STATICMEMBER);
    RawCallback(TJS_N("saveDataPack"), &ScriptsAdd::saveDataPack, TJS_STATICMEMBER);
    RawCallback(TJS_N("makeDataPackDigest"), &ScriptsAdd::makeDataPackDigest, TJS_STATICMEMBER);
    RawCallback(TJS_N("makeDataPackThumb"), &ScriptsAdd::makeDataPackThumb, TJS_STATICMEMBER);
};

NCB_ATTACH_FUNCTION(rehash, Scripts, TJSDoRehash);
