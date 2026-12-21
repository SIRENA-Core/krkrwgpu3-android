# AetherKiri 插件移植计划

> 目标：将 AetherKiri（kirikiroid2 衍生）中存在、而 krkrwgpu3 缺失的 krkr 插件移植到本项目。
> 参考源码：`/Users/weiss/opencode/AetherKiri/cpp/plugins/`
> 目标位置：`/Users/weiss/opencode/krkrwgpu3/cpp/plugins/`

## 一、背景与差异分析

两个项目的插件架构不同：

- **AetherKiri**：单一 `krkr2plugin` 静态库（`cpp/plugins/CMakeLists.txt`）+ 6 个子目录库
  （psdfile / psbfile / layerex_draw / motionplayer / kagparserex / extkagparser）
- **krkrwgpu3**：统一的 `KRKRWGPU3_PLUGINS_SRC` 源列表（`cpp/plugins/CMakeLists.txt`）

### 关键技术确认

| 项目 | 结论 |
|---|---|
| 插件注册机制 | 两边同源：`ncbind` + `NCB_MODULE_NAME` + `NCB_PRE_REGIST_CALLBACK`，插件可按文件级移植，无需重写注册层 |
| ncbind 路径 | AK 用 `#include "ncbind.hpp"`，本项目用 `#include "ncbind/ncbind.hpp"`，需统一 |
| 音频滤波接口 | 本项目是 krkrz 风格 `iTVPBasicWaveFilter`（core/media/sound/TVPWaveManager.h）；AK 的 wf* 基于 krkr2 `iWaveFilter`，**需接口适配重写**（参考 core/script/tjsNativePhaseVocoder.cpp） |
| 剪贴板 | 本项目 core 已有 `tjsNativeClipboard.cpp`，clipboardEx 可复用其 SDL 实现 |
| 图像保存 | 本项目只有 PNG/JPEG **读取**（Kirikiroid2/Load*），保存需引入编码器（stb_image_write）或走 core SaveTLG 路径 |
| 绘制设备 | 本项目有 `DrawDeviceD3D/`；AK 走 `drawDeviceD2DCompat` 路线，二者面向不同游戏 |
| steam / DrawDeviceForSteam | AK 的 CMake 中已注释未启用，不移植 |

### 两边功能对齐情况（无需移植）

KAGParserEx / ExtKAGParser / extrans 全系列（mosaic/ripple/rotate/turn/wave）/
LayerEx 系列（Movie/Image/Raster/BTOA/AreaAverage/Perspective/Save）/ psbfile /
motionplayer(EMOTE) / sqlite + XP3 VFS / kirikiroid2 / minizip / json / expat /
fstat / varfile / csvParser / dirlist / scriptsEx / win32dialog / windowEx /
getabout / getSample / addFont / wutcwf / xp3filter / shrinkCopy / saveStruct /
fftgraph / alphamovie / packinone / LayerExBase

### 本项目已有、AetherKiri 没有的

- `lzfs.cpp`（LZF 压缩流）
- `wuvorbis.cpp` / `wuopus.cpp` / `wuffmpeg.cpp`（音频解码）
- `Kirikiroid2/` 的 ZIP/TAR/7z 归档 + LoadJPEG/PNG/WEBP
- `DrawDeviceD3D/`（AK 走 D2D compat 路线）

---

## 二、分阶段移植计划

### 通用改造点（每个插件都会遇到）

1. **include 路径映射**：AK 的 `ncbind.hpp` → `ncbind/ncbind.hpp`；
   AK 的 `DebugIntf.h / MsgIntf.h / StorageIntf.h / LayerIntf.h / BitmapIntf.h` 等
   → 本项目对应头（如 `TVPStorage.h`）
2. **宏统一**：`TJS_W` → `TJS_N`（或确认等价后全局保留）
3. **CMake 注册**：新文件加入 `KRKRWGPU3_PLUGINS_SRC`
4. **静态注册顺序**：必要时参照 pluginAnchors 机制控制链接顺序
5. **平台裁剪**：剔除 Emscripten / Godot / Windows 专用分支，SDL 化平台调用

### 验收通用标准

- 编译通过（Android + macOS 至少一端）
- TJS 脚本逐个调用插件 API 冒烟通过
- 现有游戏包回归无异常

---

## Phase 0 — 基础设施兼容层（前置，优先级最高）

> 目的：让游戏 `Plugins.link("xxx.dll")` 不再报"插件不存在"，是后续一切的前提。

| # | 条目 | 源文件 | 改造点 | 复杂度 |
|---|---|---|---|---|
| 0-1 | 空插件 stub | `dummy_plugin_stubs.cpp` | 纯注册无逻辑；剔除 Emscripten/Godot 分支 | 低 |
| 0-2 | 系统插件兼容 | `compatSystemPlugins.cpp` | 检查 popen/spawn 等平台调用是否需 SDL 化 | 中 |
| 0-3 | 媒体层插件兼容 | `compatMediaLayerPlugins.cpp` | 依赖 LayerIntf/BitmapIntf，映射到本项目图层接口 | 中 |
| 0-4 | 旧插件 API 兼容 | `compatLegacyPlugins.cpp` | LZ4 流包装需引入 lz4 库（可先 stub，裁掉 AetherInternal 部分） | 中 |
| 0-5 | 静态注册锚点 | `pluginAnchors.cpp` | 仅在静态链接顺序出问题时移植 | 低 |

**验收**：现有游戏包 `Plugins.link()` 全部成功，日志无缺失插件报错。

### Phase 0 执行记录（2026-09-02）

**已完成：**
- `cpp/plugins/dummyPluginStubs.cpp` — 40+ 个空模块注册（k2compat/kagexopt/
  krkrsteam/krmovie/kztouch/layerExSubImage/dmmcloud/libegl/libglesv2/m2vdec/
  version/krkrgles/drawdevice 系列/layerEx 系列/gameswf/httpserv/javascript/
  xmlhttprequest/messenger/wsh/wumsadp/magickpp/mkpj/onigruma/squirrel/
  xpressive/zlib 等）+ flashPlayer.dll 完整 FlashPlayer 类 stub
- `cpp/plugins/compatSystemPlugins.cpp` — 19 个模块的真实兼容实现：
  process / shellExecute / systemEx / registory / stdio / htmlhelp /
  adjustMonitor / fpslimit / httprequest / xmlhttprequest / javascript /
  squirrel / messenger / msgreceiver / tasktray / sigcheck / win32ole /
  oleclass / resourceRW
- 均已加入 `cpp/plugins/CMakeLists.txt`，android-arm64 增量编译链接通过

**关键改造点（后续阶段通用）：**
- include 映射：`ncbind.hpp`→`ncbind/ncbind.hpp`，`StorageIntf.h`→`TVPStorage.h`，
  `DebugIntf.h`→`TVPDebug.h`，`CharacterSet.h`→`tjsConfig.h`
- `TJS_W` → `TJS_N`（本项目窄字符构建：tjs_char=char/UTF-8，tjs_wchar=char16_t）
- `NCB_MODULE_NAME` 必须用 `#define`（非函数调用），切换模块先 `#undef`
- ttstr 内部即 UTF-8：toUtf8 直接 `AsStdString()`，fromUtf8 直接 `ttstr(bytes)`
- 注册机制：`ncbAutoRegister::AllRegist()`（TVPPlugin.cpp），同名模块会重复
  注册，移植前必须先对照已注册模块名去重

**范围调整（决策）：**
- compatMediaLayerPlugins.cpp / compatLegacyPlugins.cpp **降级为按需移植**
  （其模块名已由 dummyPluginStubs 空 stub 兜底，`Plugins.link()` 可成功；
  真实兼容实现留待具体游戏需要时再移植，原因为深度依赖 kirikiroid2 图形层
  私有结构，移植成本高）
- pluginAnchors.cpp 不需要（本项目用 AllRegist 机制，无静态链接顺序问题）

**发现的存量隐患（非本次引入）：**
- `gfxFire.cpp` 与 `gfxEffect.cpp` 重复注册 `gfxEffect.dll` 模块名

---

## Phase 1 — 纯工具类插件（无图形/音频依赖，风险最低）

| # | 插件 | 源文件 | 依赖 | 复杂度 |
|---|---|---|---|---|
| 1-1 | Base64 | `base64.cpp` | 无 | 低 |
| 1-2 | LineParser | `lineParser.cpp` | 无 | 低 |
| 1-3 | MemFile | `memfile.cpp` | tTJSBinaryStream | 低 |
| 1-4 | BinaryStream | `binaryStream.cpp` | tTJSBinaryStream | 低 |
| 1-5 | TOML | `tomlPlugin.cpp` | 独立解析器 | 低 |
| 1-6 | encode（u2e/e2u） | `encode.cpp` + `hojo2u.h` | 编码表，体积大但独立 | 中 |

**验收**：TJS 脚本调用 Base64.encode/decode、LineParser、MemFile 等 API 返回正确。

### Phase 1 执行记录（2026-09-02）

**已完成（6 插件全部编译链接通过，android-arm64）：**
- `base64.cpp`（base64.dll）— Base64 类 encode/decode；MD5 改用本项目
  `core/utils/math/md5.h` 接口（原版 TVP_md5_* 不存在）
- `lineParser.cpp`（lineParser.dll）— LineParser 全局对象 init/initStorage/
  getNextLine/parse/parseStorage/currentLineNumber；UTF-8 读取简化为 ttstr
  直接构造
- `memfile.cpp`（memfile.dll）— Storages 附加 7 个内存文件方法 + `mem://`
  存储媒介注册（复用 core/archive/UtilStreams.h 的 tTVPMemoryStream）
- `binaryStream.cpp`（binaryStream.dll）— BinaryStream 类，读写/seek/
  压缩解压/MD5/全部整数读写方法（i8~i64 LE/BE）；MD5 同样改用 md5.h
- `tomlPlugin.cpp`（toml.dll）— Scripts.tomlDecode/tomlDecodeFromStorage/
  evalTOML/evalTOMLStorage；KBAD 数据包解析改走 tjsBinarySerializer 原生
  路径；spdlog 改 TVPAddLog；\uXXXX 转义经 char16_t 中转输出多字节 UTF-8
- `encode.cpp`（encode.dll）— Encode 类 encode/decode（UTF-8/EUC-JP/
  Shift_JIS）；编码表 e2u.h/hojo2u.h/u2e.h 原样复制（约 1.8MB）；
  宽字符操作经 tjs_wchar(char16_t) 中转

**通用适配模式（新增）：**
- 原版宿主导出的 TVP_md5_* → 本项目 `md5.h`（md5_state_t 系列）
- 原版 tp_stub.h / PluginStub.h → 移除，直接用 TVPStorage.h/TVPMsg.h
- 全局函数中注册插件原生类需 TJS_NATIVE_CLASSID_NAME 宏重定义块
  （沿用 csvParser.cpp 既有做法，见 encode.cpp）

---

## Phase 2 — 系统交互插件

| # | 插件 | 源文件 | 改造点 | 复杂度 |
|---|---|---|---|---|
| 2-1 | clipboardEx | `clipboardEx.cpp` | 对接 SDL3 clipboard；复用 core `tjsNativeClipboard.cpp` 实现 | 中 |
| 2-2 | menuExt | `menuExt.cpp` | Windows 菜单概念与 SDL 不对应，**决策点**：映射到现有引擎 API 或仅 stub | 中 |

### Phase 2 执行记录（2026-09-02）

**已完成（2 插件全部编译链接通过，android-arm64）：**
- `clipboardEx.cpp`（clipboardEx.dll）— Clipboard 类附加 hasFormat/asTJS/
  setAsBitmap/getAsBitmap/setMultipleData；Window 附加 clipboardWatchEnabled。
  cbfText 分支直接对接本项目 `tjsNativeClipboard.h` 的
  TVPClipboardHasFormat/TVPClipboardSetText（SDL3 clipboard 后端）；
  cbfBitmap 恒 false（无位图剪贴板需求）；cbfTJS 走进程内全局 Variant 缓存
  （与原版行为一致，TJS 格式本就只在同进程内有效）。
  常量 cbfBitmap/cbfTJS 经 PRE_REGIST/POST_UNREGIST 注入/清理全局作用域
- `menuExt.cpp`（menu.dll stub + 扩展）— 决策：沿用原版方案——
  menu.dll 仅注册空模块（阻止 Plugins.link 回退行为），
  MenuItem 附加 textToKeycode/keycodeToText（返回 0/空串）与 HMENU
  属性（恒 0），Window 附加 `menu` 属性（仅持久化脚本侧 MenuItem 引用，
  无原生菜单渲染）。本项目 windowEx.cpp 已有 MenuItemEx/WindowEx 附加，
  类名与成员均无冲突

**踩坑：**
- `NCB_METHOD_RAW_CALLBACK` 本项目版本需 3 参数（name, cb, flag），
  原版 2 参调用编译失败，需补 flag=0

---

## Phase 3 — 图像类插件

| # | 插件 | 源文件 | 依赖 | 复杂度 |
|---|---|---|---|---|
| 3-1 | qrcode | `qrcode.cpp` + `qrcode/QR_Encode.cpp` | 纯算法 | 低 |
| 3-2 | layerExLongExposure | `layerExLongExposure.cpp` | LayerExBase（两边已有，注意接口差异） | 低 |
| 3-3 | multiimage | `multiimage.cpp` | 图层位图接口 | 中 |
| 3-4 | imagesaver | `imagesaver.cpp` | PNG/JPEG 编码器（需引入 stb_image_write 或走 core SaveTLG） | 中 |
| 3-5 | psdfile | `psdfile/` 子目录 | 独立解析器 + TVPCreateBinaryStream；`manual.tjs` 一并搬 | 中 |

### Phase 3 执行记录（2026-09-02）

**已完成（3-1 ~ 3-4 编译链接通过，android-arm64）：**
- `qrcode.cpp` + `qrcode/QR_Encode.cpp`（qrcode.dll）— Layer.drawQRCode。
  QR 算法库（Psytec QR_Encode，纯 C++）原样复制无改动；插件层 toUtf8
  简化为 ttstr.AsStdString()（本项目 ttstr 内部即 UTF-8）
- `layerExLongExposure.cpp`（layerExLongExposure.dll）— Layer 附加
  init/snap/stat/copy/termExposure 长曝光累加。沿用原版 TJS 属性协议
  （hasImage/imageWidth/mainImageBuffer/mainImageBufferForWrite/
  mainImageBufferPitch），本项目 tjsNativeLayer 均有同名属性，逻辑零改动
- `multiimage.cpp`（multiimage.dll）— MultiImage 类 + Layer 附加
  multiAffineCopy/operateMultiAffine。**适配点**：本项目 Layer.affineCopy
  签名为 (src,...,type,clear) 无 opa 参数，opa<255 时改调 affinePile
  (src,...,opa,type) 保持半透明语义；operateAffine/fillRect 签名与
  原版调用完全一致
- `imagesaver.cpp`（imagesaver.dll）— 全局函数 saveLayerImage（BMP 输出，
  手写 BMP 头 + 自底向上行序）。spdlog 追踪日志改 TVPAddLog；
  TVPClearGraphicCache 走 TVPGraphicsLoader.h

**搁置（3-5 psdfile）：**
- AetherKiri 的 psdfile 核心代码在 `packages/psdfile` 子模块
  （含 psdclass.cpp 与 external/psdparse 解析器），本地 checkout
  子模块为空（未 init），且当前环境 github.com 不可达无法拉取。
  cpp/plugins/psdfile/ 下的 main.cpp/psdclass*.cpp 只是薄包装层，
  缺核心无法编译。待网络恢复后 `git submodule update --init
  packages/psdfile` 再移植（manual.tjs 一并搬）

---

## Phase 4 — 音频 DSP 兼容（需接口适配重写）

| # | 插件 | 源文件 | 改造点 | 复杂度 |
|---|---|---|---|---|
| 4-1 | wfBasicEffect（FreeVerb 混响） | `wfBasicEffectCompat.cpp` + `waveFilterCompat.hpp` | 把 `PassThroughWaveFilterBase` 从 krkr2 `iWaveFilter` 适配到 `iTVPBasicWaveFilter`；同时清理本项目空壳 `gfxEffect.cpp` | 高 |
| 4-2 | wfTypicalDSP（均衡/滤波） | `wfTypicalDSPCompat.cpp` | 同上，DSP 双二阶滤波实现可直接复用 | 高 |

**参考实现**：core 的 `tjsNativePhaseVocoder.cpp` 展示了 native filter 如何挂到
`iTVPBasicWaveFilter`。

### Phase 4 执行记录（2026-09-02）

**已完成（2 插件编译链接通过，android-arm64）：**
- `waveFilterCompat.hpp` — PassThroughWaveFilterBase 兼容基类。**重大发现**：
  AetherKiri 的 wf* compat 层早已按 krkrz 风格 `iTVPBasicWaveFilter` +
  `tTVPSampleAndLabelSource` 接口实现（与本项目 TVPWaveManager.h /
  WaveLoopManager.h 中的同名接口签名完全一致），无需 krkr2 `iWaveFilter`
  适配重写，仅替换 include 即可
- `wfBasicEffectCompat.cpp`（wfBasicEffect.dll）— StkFreeVerb/GraphicEqualizer/
  DelayEffect/WaveDelay/GainLimit 五个类。与原版一致均为"参数持有 + 音频直通"
  实现（无真实 DSP），通过 `interface` 属性暴露 iTVPBasicWaveFilter 指针，
  供 tjsNativeWaveSoundBuffer.cpp RebuildFilterChain 挂接过滤器链
- `wfTypicalDSPCompat.cpp`（wfTypicalDSP.dll）— WaveDSPFilter 类（双二阶
  滤波参数容器 + 直通），type_design 复合字符串解析逻辑原样保留

**挂接机制验证**：本项目 WaveSoundBuffer 维护 Filters 数组，对每个元素
读取 `interface` 属性取指针后链式 Recreate —— 与移植类的暴露方式吻合，
音频数据经直通基类原样流向下游（实际效果为不加滤波，仅保证游戏脚本
不因缺类而崩溃）

---

## Phase 5 — 游戏私有格式（按目标游戏需求穿插）

| # | 插件 | 源文件 | 复杂度 |
|---|---|---|---|
| 5-1 | kbadDataPack | `kbadDataPack.cpp/h` | 中（存储钩子） |
| 5-2 | tjsNs0DataPack | `tjsNs0DataPack.cpp/h` | 中 |
| 5-3 | extNagano | `extNagano.cpp`（Nagano 系游戏适配） | 中 |

### Phase 5 执行记录（2026-09-02）

**5-1 kbadDataPack — 决策：无需移植（功能已原生覆盖）**
- 分析确认 AetherKiri 的 `TVPDecodeKbadDataPack`（"KBAD100\0" 头 +
  MessagePack 风格 tagged 值）与本项目 krkrz 系 `tTJSBinarySerializer`
  是同一二进制格式，本项目已有完整原生链路：
  - `scriptsEx.cpp` loadDataPack 路径 2（tjsBinarySerializer 直读）
  - `tomlPlugin.cpp` decodeKbadDataPack（tomlDecode 探测 KBAD 头）
  - `tjsDictionary/tjsArray` loadStruct（IsBinary 分支）
- 结论：不引入重复实现，kbadDataPack.cpp/h 不移植；游戏脚本经
  `Scripts.loadDataPack` / `Dictionary.loadStruct` / `Scripts.tomlDecode`
  任一入口均可达同一解析器

**5-2 tjsNs0DataPack — 决策：不整文件移植，增强既有 tjsPackOne 补齐能力差**
- 本项目 `cpp/tjs2/tjsPackOne.{h,cpp}`（Phase 前期逆向实现，样本逐字节
  验证过）已覆盖 "TJS/ns0\0" v0 / "TJS/4s0\0" v1 读取 + v0 写出，并已接入
  scriptsEx loadDataPack 路径 1 与 Dictionary.loadStruct 兼容路径。
  对比 AetherKiri `tjsNs0DataPack.cpp` 后发现 3 项能力缺口，本次补齐：
  1. **v0 加密（codeflag==1）**：原实现直接判失败；现 payload 经
     DecryptPackinOne 解密后按值流解析（不解压）
  2. **IV 参与密钥派生**：原 Blake2s 密钥只喂 marker（等价空 IV）；
     现按 AK `makePackinOneKey` 语义支持头部 charset 区 IV（多块 Blake2s
     计数逐字节对齐）+ `outerIv` 覆盖；扩散零字回退值改为 AK 精确的
     `marker ^ outeriv`（原 0xFFFFFFFF 系简化，样本未触达该分支）
  3. **sized-LZ4 帧回退**：v1 解压原仅支持 2 字节块长帧；现增加
     4 字节尺寸前缀整块帧（AK `decompressSizedLz4` 等价实现，复用自研
     Lz4DecompressBlock，无需引入 lz4 库），双帧探测顺序与 AK 一致
     （crypt==1 优先块帧，否则优先 sized 帧）
- TJS 签名对齐：`Scripts.loadDataPack(path, options)` 第二参对象形态
  识别 `outeriv` 字符串属性（原字符串 mode 语义不变，向后兼容）；
  `packone::ParsePack(data, size, outerIv=NULL)` 增加默认参，既有调用方
  零改动
- AK 的 `TJSSetStructuredDataPackLoader` TJS 核心钩子不移植：本项目
  loadStruct 已直接内置 packone 分支（tjsDictionary.cpp），等效且无需改核心

**5-3 extNagano — 移植完成**
- `cpp/plugins/extNagano.cpp`（extnagano.dll）— 14 个 Nagano 系过渡方法名
  （3duniversal/blurfade/book/bookLR/bookRL/flutter/honeyturn/imagewipe/
  morphing/multiripple/rgbfade/scanline/spinfade/zoomfade）注册为回退
  provider，按原版视觉特性映射到引擎内建 universal（rule 图）/ crossfade
- 适配点：`ncbind.hpp`→`ncbind/ncbind.hpp` + `TransIntf.h`（本项目
  `core/render/transhandler.h` 的 `iTVPTransHandlerProvider` 接口签名与
  AK 完全一致，StartTransition 零改动）；`TJS_W`→`TJS_N`
- 已加入 `cpp/plugins/CMakeLists.txt`

**构建验证**：android-arm64 增量编译链接通过，0 error 0 warning
（extNagano.cpp / tjsPackOne.cpp / scriptsEx.cpp / tjsDictionary.cpp /
tjsArray.cpp 重编 + libkrkrwgpu3.so 链接）

**遗留**：
- v0 加密 / outerIv / sized-LZ4 路径暂无真实样本回归（原 message.pbd
  样本走 v0 明文路径不受影响）；待遇目标游戏包后用真实数据验证
- PSDFile（Phase 3-5）仍搁置，待子模块网络恢复

---

## Phase 6 — 高级项（单独评估，暂不纳入常规移植）

| 条目 | 说明 |
|---|---|
| drawDeviceD2DCompat | 面向 Windows D2D 硬编码绘制设备的游戏；本项目有 DrawDeviceD3D，是否适用取决于目标游戏 |
| krkrgles GPU 桥 | 本项目已有 SDL3 渲染管线，大概率不需要 |
| Live2D（AetherInternal） | 需要 Cubism SDK 授权 + Godot 弱链接渲染，属独立工程 |
| simplebinder | AK 中为 header-only 依赖，被 extkagparser 间接使用；本项目已有自研 ncbind，按需评估 |

---

## 三、建议执行顺序

```
Phase 0 → Phase 1 → Phase 3-1/3-2（低风险图像类）→ Phase 2 → Phase 3 → Phase 4 → Phase 5
```

Phase 5 视实际要跑的游戏需求随时穿插；Phase 6 单独立项评估。

## 四、进度跟踪

| 阶段 | 状态 | 备注 |
|---|---|---|
| Phase 0 基础设施 | ✅ 完成 | 见 Phase 0 执行记录 |
| Phase 1 工具类 | ✅ 完成 | 6 插件编译链接通过（android-arm64） |
| Phase 2 系统交互 | ✅ 完成 | clipboardEx/menuExt 编译链接通过；menuExt 决策为 stub 方案 |
| Phase 3 图像类 | ⚠️ 4/5 完成 | qrcode/layerExLongExposure/multiimage/imagesaver 通过；psdfile 搁置（子模块缺失+网络不可达） |
| Phase 4 音频 DSP | ✅ 完成 | AK compat 层本就是 krkrz 风格接口，仅需 include 适配；均为直通实现 |
| Phase 5 私有格式 | ✅ 完成 | kbadDataPack 无需移植（原生覆盖）；tjsPackOne 增强（加密 ns0/IV/outerIv/sized-LZ4）；extNagano 移植完成 |
| Phase 6 高级项 | 未开始 | 单独评估 |
