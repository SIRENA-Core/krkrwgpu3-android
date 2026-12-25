//---------------------------------------------------------------------------
// PackinOne.dll "TJS/ns0" 数据包格式（tjs2 共享实现）
// 供 Scripts.loadDataPack（scriptsEx）与 Dictionary/Array.loadStruct 共用
//---------------------------------------------------------------------------
#ifndef tjsPackOneH
#define tjsPackOneH

#include "tjsCommHead.h"
#include "tjsVariant.h"
#include <string>
#include <vector>

namespace TJS
{
namespace packone
{
// 判断文件头是否为 PackinOne 小端魔数（"TJS/ns0\0" v0 / "TJS/4s0\0" v1）
bool IsPackOne(const tjs_uint8* header, size_t size);

// 解析整包，返回根值；格式错误时抛 TJS 异常。
// outerIv 非空时覆盖头部 IV（crypt==1 密钥派生用，可传 NULL）
tTJSVariant ParsePack(const tjs_uint8* data, size_t size,
                      const ttstr* outerIv = NULL);

// 以 PackinOne v0 格式序列化根值
std::vector<tjs_uint8> WritePack(const tTJSVariant& v);

// 旧版 KiriKiri 结构化文本容器（FE FE 00/01/02 FF FE）：与
// Dictionary/Array.saveStruct 的 z/c 模式及旧版 saveDataPack 产物兼容。
bool LooksLikeLegacyText(const tjs_uint8* data, size_t size);

// 将旧版 KSD 文本容器（含简单混淆/压缩）解码为 UTF-8 文本，失败返回 false。
bool DecodeLegacyText(const tjs_uint8* data, size_t size, std::string& utf8);
} // namespace packone
} // namespace TJS

#endif // tjsPackOneH
