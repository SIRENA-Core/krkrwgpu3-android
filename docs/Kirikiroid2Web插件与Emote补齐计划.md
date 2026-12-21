# Kirikiroid2Web 插件与 Emote 补齐计划

> 状态：待实施
> 制定日期：2026-12-19
> 参照仓库：`/Volumes/HUAWEI-M2LITE/app/kirikiroid2-web`（下称 krkr2-web，Kirikiroid2 1.3.9 四参考二进制复原）
> 目标仓库：`krkrwgpu3-android`（下称本项目）
> 决策：Emote 采用 A 方案（全量替换为 krkr2-web 的 motionplayer 实现）；其余按推荐优先级实施。

## 1. 背景

- 本项目插件层此前以 AetherKrkr 为上游移植参照；emote 使用精简版 `emoteplayer`（约 7.0k 行，`cpp/plugins/emoteplayer/`，含 `emotefile` / `emoterunner` / `emoteplayerclass` / `emoteplayer` / `emotegeometry`）。
- krkr2-web 的 `cpp/plugins/motionplayer/` 是按 Kirikiroid2 1.3.9 四个参考二进制（Android arm64/armv7、iOS arm64/armv7）逐项复原的完整实现：约 35.7k 行、约 75 个文件，另有 387 个 Catch2 用例（`tests/unit-tests/plugins/motionplayer-dll.cpp`，约 3.3 万行）。
- 其他插件中，本项目在 `lzfs.dll`（空桩）与 `psd.dll`（完全缺失）存在硬缺口；核心 `KAGParser` 缺 `emb` 标签 `escape` 参数；`psbfile` / `TextRender` / `AlphaMovie` / `LayerExDraw` 与 krkr2-web 复原版存在能力或 API 差异。
- krkr2-web 仅覆盖 Web 复原所需的约 40 个模块；本项目 123 个模块无需按数量对齐。steam / DrawDeviceForSteam / json 等在 krkr2-web 中未启用，不列入差距。

## 2. 范围与硬约束

### 2.1 范围

1. **Emote（A 方案）**：用 krkr2-web `motionplayer` 全量替换当前 `emoteplayer`，同时补齐 `DrawDeviceD3D` 侧的 `D3DEmoteModule` / `D3DEmotePlayer` 及 `D3D` / `D3DLayer` / `D3DPicture` 注册面。
2. **前置依赖**：替换 `psbfile` 为 krkr2-web 复原版（motionplayer 直接依赖 `psbfile/PSBDispatch.h`、`PSBRawFile.h`）。
3. **P0 插件**：`lzfs.dll` 实装（LZ4F）、`psdfile`（`psd.dll`）移植、核心 `KAGParser` emb escape 修复。
4. **P1 核对补齐**：`TextRender` API 面补齐、`AlphaMovie` 行为核对、`LayerExDraw` 渐变/转换核对。
5. **P2**：移植 krkr2-web 插件单元测试与回归夹具，补阶段记录。

### 2.2 硬约束

- 遵循仓库 AGENTS.md 的交付路线与约束：
  - C 组原生单库（`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`，Android arm64-v8a，`libkrkrwgpu3.so`，Rust 会话 + wgpu 默认 + 软件回退）为发布对象；D 组 `KR_ENABLE_WGPU=OFF` 仅独立验证；旧 A/B 双库已冻结（commit `485c965`），单库 C/D 已移除 GL/EGL 依赖（commit `bccf65b`），不再设 GL 回归门禁；macOS Metal 宿主为第二平台（仅 wgpu Metal，见 `macos/README.md`）。
  - 不引入对 TYN 应用类的依赖。
  - 保持脚本可见的类名、方法、默认参数、返回类型及对象引用计数行为；修改 Emote 时核对 `Res/D3DEmote.tjs`。
  - 插件随内核编译；模块名经 `ncbAutoRegister::LoadModule` 小写归一（`PSBFile.dll` 与 `psbfile.dll` 等价，`motionplayer.dll` / `emoteplayer.dll` 同理）。
  - 本项目为窄字符构建：移植代码统一使用 `TJS_N`（含 `NCB_MODULE_NAME`、`TJS_NATIVE_CLASSID_NAME` 等宏块写法），不改动 NCB 宏语义。
  - 保留当前项目已验证扩展：`hitTest` / `EmoteHitFrame`（触摸命中，目标像素坐标）、`Player.useD3D`、`Motion.enableD3D`、`D3DEmotePlayer` wgpu 直通目标合成（`EmoteTarget` / `EmoteMaskTarget`）等；具体保留清单见 §4.3.2。
  - 四参考语义以 krkr2-web 代码及其 `analysis/` 证据为准；适配层不得改变逻辑语义。
- 验证：Android arm64-v8a 至少编译链接通过；按改动覆盖 Android armv7/x86_64 与 macOS 宿主；主机单元测试使用新增 host 测试目标（不进入 Android APK）。

## 3. 差距基线（2026-12-19 快照）

### 3.1 Emote

| 项 | krkr2-web (motionplayer) | 当前项目 (emoteplayer) |
|---|---|---|
| 代码规模 | 约 35.7k 行 / 约 75 文件 + 3.3 万行测试 | 约 7.0k 行 |
| 模块结构 | `motionplayer.dll` 注册 `Motion`（23 常量 + 11 子类 + 2 函数）；`emoteplayer.dll` 仅追加 `Motion.EmotePlayer` 与两个 PSB 解密 setter（`main.cpp:46`、`main.cpp:676`） | `emoteplayer.dll` 注册全部（`emoteplayer.cpp:1`）；`motionplayer.dll` 仅 9 行 stub（`motionPlayer.cpp:1`，加载 `emoteplayer.dll`） |
| `Motion.Player` | 92 成员（#1–#92，含 camera / stereovision / sync / bounds / onAction / onSync / calcViewParam / getLayerGetterList 等） | 约 43 成员（`emoteplayer.cpp:100`） |
| `Motion.EmotePlayer` | 70 成员 + 2 常量（含 selector target、frameProgress、getVariableRange、hair/bust/parts scale、queuing / directEdit / selectorEnabled 等） | 约 36 成员 |
| `Motion.ResourceManager` | 12 成员（`loadSource` / `isExistMotion` / `findMotion` / `findSource` / `random` / `requireLayerId` / `releaseLayerId` / `bufLayer` 等） | 6 成员 |
| `Motion.D3DAdaptor` | 15 成员（`setPos` / `setSize` / `setResizable` / `registerBg` / `registerCaption` / `removeAllBg` / `removeAllCaption` / `visible` / `alphaOpAdd` / `canvasCaptureEnabled` 等） | 4 成员 |
| `Motion.SeparateLayerAdaptor` | `absolute` / `targetLayer` / `clear` / `assign` | `assign` / `clear` + 部分属性 |
| 完全缺失的类 | `Point` / `Circle` / `Rect` / `Quad`、`LayerGetter`（30+ 只读属性）、`SourceCache`、`ObjSource`、Layer 附加 `BezierPatch` 与 `MotionLayerExtensions`（`meshCopy` / `operateMesh` / `drawMeshFrame` / `bezierPatchCopy` / `operateBezierPatch` 等） | 全缺（当前 `getLayerGetter` 仅返回子集动态字典） |
| `Motion` 常量/函数 | 23 常量（`LayerType*` / `ShapeType*` / `PlayFlag*` / `TransformOrder*` / `Coordinate*` / `MaskModeStencil`）+ `doAlphaMaskOperation` + `getD3DAvailable`（`!TVPIsSoftwareRenderManager()`） | 3 个方法 + 2 枚举；`getD3DAvailable` 恒 true |
| 引擎行为 | 7 个 direct controller（Blink / Eyebrow / Mouth / Angle / Var / Selector / Loop）+ Spring + WindEmitter + 粒子 + camera + stereovision + mesh division / Bezier + timeline / serialize 状态恢复 | `updatePhysics` 空函数（`emoterunner.cpp:1250`）；`startWind` / `stopWind` / `setOuterForce` 日志 TODO（`emoteplayerclass.cpp:993-1019`）；`getVariableFrameList` TODO；无 camera / selector 运行时 / 粒子 / 控制器 |
| 关键属性 | `maskMode`、`completionType`、`priorDraw`、`bounds`、`processedMeshVerticesNum`、`hairScale` / `bustScale` / `partsScale` / `meshDivisionRatio`、`queuing`、`directEdit`、`selectorEnabled`、`debugPrint` 等 | 均未注册（`Res/D3DEmote.tjs:261` 会写 `_player.maskMode = Motion.MaskModeAlpha`，当前属性缺失） |
| D3D 面 | `DrawDeviceD3D` / `D3D` 34 成员、`D3DLayer`（`visible` / `setMatrixGL` / `setClip`）、`D3DPicture`（`stretchType` / `bicubicParam` / `clearImageRange` / `getScale` / `setScale`）、`D3DEmoteModule`、`D3DEmotePlayer` 54 成员、`DrawDeviceD3DZ.dll` 别名 | `DrawDeviceD3D_reg.cpp` 缺少上述多数成员/类/别名；`D3DEmotePlayer` 约 36 成员且包裹旧 `emoteplayer::EmotePlayer`（`DrawDeviceD3D/D3DEmotePlayer.cpp`） |
| 测试 | 387 个 motionplayer Catch2 用例 + ttstr hash 测试（`tests/unit-tests/plugins/motionplayer-dll.cpp`、`motionplayer-ttstr-hash-test.cpp`） | 无 |

当前项目多出而 krkr2-web 没有的扩展（需要保留）：`hitTest`（EmotePlayer / Player / D3DEmotePlayer）、`Player.stop`（web 有）、`D3DEmotePlayer` 的 `progress(frames)` 单位换算与 wgpu 直通 `DrawToTarget` 等。

### 3.2 插件

| 优先级 | 模块 | 当前项目 | krkr2-web |
|---|---|---|---|
| P0 | `lzfs.dll` | 空桩：`Open()` 返回 nullptr、`CheckExistentStorage()` 恒 false（`cpp/plugins/lzfs.cpp`，106 行） | 148 行 LZ4F 存储媒介实现；依赖 lz4 1.7.4；128 行测试（`tests/unit-tests/plugins/lzfs-dll.cpp`） |
| P0 | `psd.dll` (psdfile) | 完全缺失（AetherKiri 移植计划因 psdfile 子模块为空搁置） | 6.3k 行完整实现（`psdclass` / `psdparse/*` / `manual.tjs`） |
| P0 | 核心 `KAGParser` | `cpp/core/script/tjsNativeKAGParser.cpp` 的 `tag_emb` 无条件转义 `[`，不读 `escape` 参数（约 L1854–L1910） | `cpp/core/base/KAGParser.cpp:1766,2198` 支持 `escape`（默认 true），commit `410af831` |
| P1 | `psbfile` | 简化版 1.07k 行（`PSB.cpp` / `PSBData.*` / `PSBFile.*` / `PSBMedia.*`）；`PSBFile::load(octet)` 未实现；PSBMedia 无嵌套路径缓存 | 2.2k 行四二进制复原（`PSBFile.cpp` / `PSBRawFile.cpp` / `PSBMedia.cpp` / `PSBMediaRegistry.cpp` / `PSBDispatch.h` / `PSBPackedInternal.h`）+ 691 行测试 |
| P1 | `TextRender` | 自研 FreeType 直绘实现（`cpp/plugins/textrender.cpp:1798`）；`renderText` 为方法；缺 `setFont` / `setStyle` / `onEval` / `calcLineOffset` 及 `defaultBigFontSize` / `defaultSmallFontSize` / `defaultShadowDiff` / `renderLines` / `maxScrollOffset` / `maxScrollLine` | 布局引擎实现（`textrender/TextRender.cpp:2021`）：16 方法 + 22 RW 属性 + 11 RO 属性（`renderText` 为只读属性） |
| P1 | `AlphaMovie` | 20 个成员签名与 krkr2-web 完全一致（`AlphaMovie.cpp`） | 四二进制复原解码器 + 111 行测试（`tests/unit-tests/plugins/alphamovie-dll.cpp`） |
| P1 | `LayerExDraw` | 自研 plutovg 软渲染实现（`cpp/plugins/LayerExDraw/LayerExDraw.cpp`） | 修复 linear-gradient 文字色序（`TVP_REVRGB`）与 `PointF` / `RectF` native lookup 类型（commit `6622499f`） |

## 4. 实施方案

### Phase 0 — 准备与基线

| ID | 任务 | 要点 | 验收 |
|---|---|---|---|
| 0.1 | 建立工作分支与基线记录 | 记录当前 HEAD、Android C/D 组与 A/B 组可复现构建命令与产物；确认 `out/` 构建目录可用 | 基线可编译 |
| 0.2 | 整理移植素材清单 | 核对 krkr2-web 的 `cpp/plugins/motionplayer`、`psbfile`、`psdfile`、`lzfs.cpp`、`tests/unit-tests/plugins` 文件清单与哈希，写入阶段记录 | 文件清单入库 docs 记录 |
| 0.3 | 准备样本 | 猫娘乐园1（Emote 直达存档）、NEKOPARA 类 emb escape 脚本、PSD/PSB/LZ4/LayerExDraw/AlphaMovie 最小样本 | 样本清单与用途记录 |

### Phase 1 — P0 插件小项（可并行）

统一说明：三个任务互不重叠；`vcpkg.json` 的改动（lz4 与 boost 依赖）由主会话统一合并，避免并行冲突。

#### 1.1 核心 KAGParser emb escape

| 项 | 内容 |
|---|---|
| 目标文件 | `cpp/core/script/tjsNativeKAGParser.cpp` |
| 参照 | krkr2-web `cpp/core/base/KAGParser.cpp:1766,2198`（commit `410af831`） |
| 改动 | `parse_start` 增加 `__escape_name`（`TJSMapGlobalStringMap(TJS_N("escape"))`）；`tag_emb` 分支在执行 `exp` 后从 `DicObj` 读取 `escape`，缺省（void）视为 true，非 void 用 `val.operator bool()`；仅 `escape` 为真时统计并转义 `[` |
| 约束 | KAGParserEx 已有 `escape` 实现，保持不动；核对 ExtKAGParser 是否同样处理，若无则按同语义补 |
| 验收 | 最小脚本：`[emb exp="'[tag]'" escape=false]` 展开为 `[tag]`；缺省与 `escape=true` 仍转义；NEKOPARA 类启动样本回归；Android 编译通过 |

#### 1.2 lzfs.dll 实装（LZ4F）

| 项 | 内容 |
|---|---|
| 目标文件 | `cpp/plugins/lzfs.cpp`（替换）；`vcpkg.json`（加 `lz4` 依赖）；`macos/CMakeLists.txt`（链接 Homebrew lz4） |
| 参照 | krkr2-web `cpp/plugins/lzfs.cpp`（148 行）+ `tests/unit-tests/plugins/lzfs-dll.cpp`（128 行） |
| 改动 | 1:1 移植 `LzfsMedia`：`lzfs://` 媒介注册、LZ4F frame 魔数 `0x184d2204` 识别、有/无 `contentSize` 两路径解压、错误处理与日志。include 映射：`DebugIntf.h` → `cpp/core/msg/TVPDebug.h` / `TVPMsg.h`（`TVPAddLog`、`TVPThrowExceptionMessage`）、`StorageIntf.h` → `cpp/core/archive/TVPStorage.h`、`UtilStreams.h` → `cpp/core/archive/UtilStreams.h`；`TJS_W` → `TJS_N`；移除 web 的 `static_assert(LZ4_VERSION_NUMBER == 10704)`（Android vcpkg 用基线 lz4 1.x，macOS 宿主用 Homebrew lz4 1.11.x，LZ4F API 向后兼容；注释中记录与参考 1.7.4 的版本差） |
| 测试 | 移植 lzfs-dll 用例到 host 测试目标（Phase 6 框架提前搭最小骨架）：已知 contentSize 帧、未知 contentSize 帧、分块增量解压、损坏帧抛错、非 LZ4 原样返回 |
| 验收 | Android arm64/armv7 编译；host 测试通过；脚本 `Storages.open("lzfs://...")` 冒烟 |

#### 1.3 psdfile（psd.dll）移植

| 项 | 内容 |
|---|---|
| 目标目录 | `cpp/plugins/psdfile/`（新增：`main.cpp`、`psdclass.{cpp,h}`、`psdclass_loadmem.cpp`、`psdclass_loadstream.cpp`、`psdclass_loadstreambase.cpp`、`psdparse/*`、`manual.tjs`） |
| 参照 | krkr2-web `cpp/plugins/psdfile/`（6.3k 行） |
| 依赖 | `boost-spirit`、`boost-phoenix`（header-only 模板，用于 `psdparse` 描述符解析）；`boost-iostreams` 默认用当前 `tTJSBinaryStream` / `std::vector` 适配替换 `boost::iostreams::mapped_file_source`（改动集中在 `psdparse/psdfile.{h,cpp}`），避免编译型 boost 库；若适配受阻则退回 `vcpkg.json` 添加 `boost-iostreams`（与 krkr2-web 同构） |
| 改动 | 1) 头文件适配：`PluginStub.h` / `tp_stub.h` / `typedefine.h` 删除或改当前插件公共头；`MsgIntf.h` → `cpp/core/msg/TVPMsg.h`；`GraphicsLoaderIntf.h` → `cpp/core/media/image/TVPGraphicsLoader.h`；`EventIntf.h` → `cpp/core/main/TVPEvent.h`；`ScriptMgnIntf.h` → `cpp/core/script/TVPScript.h`；`StorageIntf.h` → `cpp/core/archive/TVPStorage.h`；`combase.h` 与 Windows `GlobalAlloc` / `IStream` 路径在 Android/macOS 下剔除或改 `tTVPMemoryStream`（`LOAD_MEMORY` 分支按平台裁剪，仅保留 `psdclass_loadstream*` 路径作为主路径）；2) `NCB_MODULE_NAME` 保持 `psd.dll`（`psdclass.h`）；`psdparse/psdfile.cpp` 中的 `psbfile.dll` 宏为遗留，不注册该模块；3) 模块加入 `cpp/plugins/CMakeLists.txt`（含 `psdparse` 源码）；4) `manual.tjs` 作为文档随 `Res` 或 docs 存放，不随启动自动执行 |
| 风险 | boost-spirit 编译时间/模板膨胀，仅 psdfile 目标启用，不扩散全局 |
| 验收 | Android arm64（+ armv7 尽量）与 host 编译通过；脚本冒烟：`new PSD` / `PSD.load`（`psd://` media）、`getLayerType` / `getLayerName` / `getLayerInfo` / `getLayerData` / `getBlend` / `getLayerComp` 返回预期；有样本 PSD 时核对图层像素输出 |

### Phase 2 — psbfile 替换（Emote 前置依赖）

| 项 | 内容 |
|---|---|
| 目标目录 | `cpp/plugins/psbfile/` |
| 参照 | krkr2-web `cpp/plugins/psbfile/`：`PSBFile.cpp`（744 行）、`PSBRawFile.cpp`、`PSBMedia.cpp`、`PSBMediaRegistry.cpp`、`PSBDispatch.h`、`PSBRawFile.h`、`PSBMedia.h`、`PSBPackedInternal.h`、`PSBMediaRegistry.h`；测试 `tests/unit-tests/plugins/psbfile-dll.cpp`（691 行） |
| 改动 | 1) 替换当前简化版 `PSB.cpp` / `PSBData.*` / `PSBFile.*` / `PSBMedia.*`；2) 头文件映射：`MsgIntf.h` → `TVPMsg.h`、`StorageIntf.h` → `cpp/core/archive/TVPStorage.h`、`UtilStreams.h` → `cpp/core/archive/UtilStreams.h`、`ncbind.hpp` → `cpp/plugins/ncbind/ncbind.hpp`；3) 注册 `PSBFile` NCB 类（`root` / `load` / Factory）与 `PSBMediaRegistry`（`psbfile://` / PSB media）；4) 过渡期保留 `PSBData.{h,cpp}` 供旧 `emoteplayer/emotefile.*` 编译，待 Phase 3 移除旧 emoteplayer 后删除（全仓仅 emoteplayer 引用 `PSBData`）；5) 新增 `PSBDispatch`（PSB 值 → TJS Variant 适配），核对与当前 `tjsDictionary` / `tjsArray` 兼容 |
| 测试 | 移植 psbfile-dll 用例：`root` 属性遍历、字典/数组/字符串/资源解码、octet 加载、PSBMedia 嵌套路径解析、异常边界 |
| 验收 | Android + host 编译；psbfile 测试通过；Emote PSB 样本可经新 PSBFile 解析（Phase 3 联调） |

### Phase 3 — motionplayer 全量替换（核心，A 方案）

> 目标：以 krkr2-web `motionplayer` 的实现与注册面替换本项目 `emoteplayer`，并保持当前项目渲染宿主（wgpu / GL / 软件）与扩展接口。

#### 3.1 源码导入与头文件映射

| ID | 任务 | 内容 |
|---|---|---|
| 3.1.1 | 导入 motionplayer 源码 | 整体复制 krkr2-web `cpp/plugins/motionplayer/`（约 75 个文件：`main.cpp`、`EmotePlayer.*`、`EmoteEngine.*`、`Emote*Controller.*`、`EmoteSpring.*`、`EmoteWindEmitter.*`、`EmoteBlinkRng.*`、`EmoteMeshResolver.*`、`Player.h`、`Player*.cpp`、`ResourceManager.*`、`SourceCache.*`、`RuntimeSupport.*`、`NodeTree.*`、`MotionNodeBridge.cpp`、`MotionNode.h`、`MotionDispatch.h`、`MeshPoint.h`、`HitTestInternal.h`、`MotionBezierPatch.h`、`D3DAdaptor.*`、`SeparateLayerAdaptor.*`、`MotionRenderBackend.*`、`MotionLayerExtensions.*`、`PrivateMotionGLL.*`、`MotionTraceWeb.h`、`D3DEmoteModule.h`、`internal/*`、`CMakeLists.txt`）到 `cpp/plugins/motionplayer/`；保留原注释与 `_guess` 命名（krkr2-web 以 `_guess` 标识不可证明的原始符号名） |
| 3.1.2 | 头文件/核心 API 映射 | 按 §5 映射表替换 include 并新增最小兼容头；重点核对 `cpp/core/render/RenderManager.h` 的 `iTVPRenderManager` / `iTVPRenderMethod` / `iTVPTexture2D` / `tTVPRect` / `tTVPPointD` 与 krkr2-web 签名一致（同源，当前项目已实现 software + opengl manager） |
| 3.1.3 | 日志适配 | 当前项目无 spdlog（`vcpkg.json` 无该依赖；现有插件如 `imagesaver.cpp` / `tomlPlugin.cpp` 均改 `TVPAddLog`）。新增 `motionplayer/CompatLog.h` 提供 `LOGGER` 宏/轻量封装转 `TVPAddLog`，替换 `#include <spdlog/spdlog.h>` 与 `spdlog::get("plugin")->warn/info/...` 调用点（约 6 个文件） |
| 3.1.4 | 构建接入 | `cpp/plugins/CMakeLists.txt` 用 `motionplayer` 全部源替换 `emoteplayer/*` 与 `motionPlayer.cpp`；确保 `main.cpp` 的 `NCB_REGISTER_*` / 静态注册器进入最终链接（当前单库直接编译源文件，无静态库丢弃 registrar 风险，仍需核对 `TVPPlugin.cpp` 的 `AllRegist` 与 `NCB_PRE_REGIST_CALLBACK` 链） |

#### 3.2 渲染后端适配（最大技术风险）

现状差异：
- krkr2-web `motionplayer` 渲染栈：`MotionRenderBackend.cpp` 走 `TVPGetRenderManager("opengl")` + 直接 GLES2 调用（`glEnable(GL_STENCIL_TEST)` / `glStencilMask` / `glStencilFunc` / `glStencilOp` / `glClear` 等）；`PlayerRenderTargets.cpp` 走 `SetRenderTarget` / `OperateRect` / `OperateTriangles`；`MotionLayerExtensions.cpp` 走 `TVPGetRenderManager()`；`D3DAdaptor` 走 `iTVPTexture2D` + 软件纹理缓存；`SeparateLayerAdaptor` 走 `tTJSNI_BaseLayer` Layer。
- 当前项目生产路径：插件统一通过 `krkrwgpu3::iTVPRenderBackend`（`cpp/core/render/TVPCompositor.h`）与 software / wgpu 实现交互（当前 `emoteplayer` / `krkrlive2d` / `DrawDeviceD3D` 均如此；C 组默认 wgpu）。单库 C/D 已移除 GL/EGL 依赖、macOS 宿主仅支持 wgpu Metal，`iTVPRenderManager("opengl")` 不在生产路径上，不能作为渲染后端。

适配方案（推荐）：

| ID | 任务 | 内容 |
|---|---|---|
| 3.2.1 | 保持上层逻辑不动，替换底层后端 | 保留 krkr2-web 的 `PlayerFrameProgress` / PreparedRenderItem / command list / 排序 / 网格求值 / Bezier / 粒子逻辑；把 `MotionRenderBackend.*`、`PlayerRenderTargets.cpp`、`MotionLayerExtensions.cpp` 中底层绘制/目标/遮罩调用改为调用新内部适配层（如 `motion::RenderAdapter`），默认实现委托 `krkrwgpu3::TVPGetRenderBackend()`（`CreateTarget` / `SetTarget` / `ClearTarget` / `SetMask` / `SetBlendMode` / `DrawMesh` / `LayerSetBlend` / `LayerDrawRect`） |
| 3.2.2 | 后端能力补齐 | 识别 `motionplayer` 需要而 `iTVPRenderBackend` 未暴露的能力（stencil ref/mask 读写、alpha test、预乘/混合码扩展、`iTVPTexture2D` ↔ 后端纹理句柄桥接），在 `iTVPRenderBackend` 增加默认实现接口并在 software / wgpu 两实现落地（legacy 渲染器若仍编译则保持默认空实现）；某后端暂不支持时通过能力位让适配层回退到现有 `SetMask` alpha 遮罩路径并记录差异 |
| 3.2.3 | Layer 输出路径适配 | `SeparateLayerAdaptor`、`PrivateMotionGLL`、`MotionLayerExtensions`、`Player::draw*(Layer)` 对 `tTJSNI_BaseLayer` 的调用（`AffineCopy` / `OperateAffine` / `GetTextureForRender` / 像素缓冲访问）对齐当前 `cpp/core/script/tjsNativeLayer.h` / `cpp/core/render/LayerBitmap.h` 接口；缺失方法以兼容 helper 补齐（参考当前 emoteplayer draw 的 `GetMainImagePixelBufferForWrite()` / `Update()` 路径） |
| 3.2.4 | 软件纹理/回读闭环 | `D3DAdaptor` 的软件纹理缓存/回读（`copyTargetTextureRows_guess` / `getRenderTexture_guess`）对接当前 `iTVPRenderBackend` 的 `LockTarget` / `GetTargetTexture` / `CreateTexture` 能力；保持 wgpu 下 GPU 驻留、无整帧 CPU 回读 |
| 3.2.5 | 后端矩阵验证 | software / wgpu 两后端（Android D 组软件、C 组 wgpu、macOS Metal）分别跑 Emote 渲染冒烟，记录帧率与截图差异 |

验收标准：wgpu 与软件后端 Emote 画面与当前旧实现/参考一致（或记录已知预期差异）；`SetMask` / stencil 场景（猫娘乐园1 eye highlight、NEKOPARA stencil）输出正确；无整帧 CPU 回读。

#### 3.3 模块注册切换与旧实现清理

| ID | 任务 | 内容 |
|---|---|---|
| 3.3.1 | 模块注册 | 按 krkr2-web `main.cpp`：`motionplayer.dll` 注册 `Motion` 类（23 常量 + 11 子类 `Point/Circle/Rect/Quad/LayerGetter/Player/SourceCache/ObjSource/ResourceManager/SeparateLayerAdaptor/D3DAdaptor` + 2 函数 `doAlphaMaskOperation` / `getD3DAvailable`）、Layer 附加 `BezierPatch` 与 `MotionLayerExtensions`；`emoteplayer.dll` 预注册回调加载 `motionplayer.dll` 并向 `Motion` 追加 `EmotePlayer` 与 `ResourceManager.setEmotePSBDecryptSeed/Func` |
| 3.3.2 | 保留当前扩展 | 合并保留 krkr2-web 未注册但本项目脚本/宿主依赖的成员：`EmotePlayer` / `Player` / `D3DEmotePlayer` 的 `hitTest`（`cb_hitTest` 目标像素坐标，基于新引擎几何与 `HitTestInternal.h`）、`Motion.enableD3D` 属性（脚本 `Res/D3DEmote.tjs:3` 赋值）、`Player.useD3D`（web 已有则用 web）、`getLayerGetter` / `getLayerMotion`（web Player 已有）；`getD3DAvailable` 改为 krkr2-web 语义 `!TVPIsSoftwareRenderManager()`（替换当前恒 true）；检查当前 `Player.setFlip`（1 参）与 web `setFlip(bool, bool)`（2 参）等签名差异，按参考二进制裁定并兼容脚本调用 |
| 3.3.3 | 删除旧实现 | 删除 `cpp/plugins/emoteplayer/`（`emotefile.*` / `emoterunner.*` / `emoteplayerclass.*` / `emoteplayer.*` / `emotegeometry.h`）、`cpp/plugins/motionPlayer.cpp`、`cpp/plugins/DrawDeviceD3D/D3DEmotePlayer.{h,cpp}`（Phase 4 已提供新适配实现）、`cpp/plugins/psbfile/PSBData.*`；更新 `cpp/plugins/CMakeLists.txt`；`grep` 确认无残留 include/符号（当前 `emoteplayer` 仅被 `DrawDeviceD3D/D3DEmotePlayer.*` 与 `emotefile.h→PSBData.h` 引用） |
| 3.3.4 | 脚本兼容矩阵核对 | 逐项核对 `Res/D3DEmote.tjs`（emote 分支 `new Motion.EmotePlayer`、motion 分支 `new Motion.Player`、`Motion.separateLayerAdaptor` 等）与常见游戏脚本调用：`playTimeline` / `stopTimeline` / `getTimelinePlaying` / `setTimelineBlendRatio` / `fadeOutTimeline`（web EmotePlayer RawCallback #53–#58）、`skipToSync` / `stop` / `setFlip` / `setSlant` / `setZoom` / `getLayerGetter` 等（web Player 成员）、`maskMode` / `colorWeight` / `onAction` / `outline` / `tags` / `completionType` / `hairScale` / `bustScale` / `partsScale` / `meshDivisionRatio`；输出逐项对照表并记录裁定 |

#### 3.4 Emote 测试与设备验收

| ID | 任务 | 内容 |
|---|---|---|
| 3.4.1 | 移植 motionplayer 单元测试 | 建立 host Catch2 测试目标（见 Phase 6）；移植 `tests/unit-tests/plugins/motionplayer-dll.cpp`（387 用例）与 `motionplayer-ttstr-hash-test.cpp`；适配测试中的核心依赖（TJS 引擎初始化、`tjsNativeLayer`、render manager override 等）；维护预期 skip 清单（平台 / GL 相关） |
| 3.4.2 | 脚本冒烟 | 最小 TJS：依次 `Plugins.link("motionplayer.dll")` / `"emoteplayer.dll"`，反射校验 `Motion` 常量/子类数量与成员列表；创建 `Motion.EmotePlayer` / `Motion.Player` / `Motion.SeparateLayerAdaptor` / `Motion.D3DAdaptor`，加载真实 PSB（猫娘乐园1 emote）播放 `progress+draw` 无异常日志 |
| 3.4.3 | 真机回归 | TB375FC（Android 16 arm64）C 组 wgpu 与 D 组软件：猫娘乐园1 Emote 场景（含读档）、NEKOPARA 类 stencil / eye highlight 场景；记录帧率（目标稳态 ≥30 fps，与当前 wgpu 基线对照）、截图与日志；确认退出/存档读档/旋转/前后台恢复无回归 |

### Phase 4 — DrawDeviceD3D / D3DEmote 面适配

| ID | 任务 | 内容 |
|---|---|---|
| 4.1 | 注册面补齐 | 在 `cpp/plugins/DrawDeviceD3D/DrawDeviceD3D_reg.cpp` 补齐 krkr2-web 参考面：`DrawDeviceD3D` / `D3D` 34 成员（补 `forceRenderTexture`、`primaryWidth` / `primaryHeight`、`screenLeft/Top/Width/Height`、`getPrimaryLayerBitmap`、`destLeft/Top/Width/Height`）；`D3DLayer` 补 `visible` / `setMatrixGL` / `setClip`；`D3DPicture` 补 `stretchType` / `bicubicParam` / `clearImageRange` / `setScale` / `getScale`；新增 `D3DEmoteModule`（7 属性 + `setMaxTextureSize`）；新增 `DrawDeviceD3DZ.dll` 别名预注册模块（加载 `DrawDeviceD3D.dll`） |
| 4.2 | D3DEmotePlayer 对齐 | 采用 krkr2-web `motion::D3DEmotePlayer` 54 成员面与 `D3DEmoteModule` 作为原生类注册到 `drawdeviceD3D.dll`（参照 krkr2-web `DrawDeviceD3D.cpp:1740-1858` 的注册顺序与常量 `MaskModeStencil` / `MaskModeAlpha` / `TimelinePlayFlagParallel` / `TimelinePlayFlagDifference`）；保留当前 wgpu 直通路径：在适配层把 motion 的绘制输出落到当前 `D3DLayer::EmoteTarget/EmoteMaskTarget`，由 `DrawDeviceD3D` 的 `DrawEmoteTarget` 合成；移除旧 `drawdevice::D3DEmotePlayer` 包装 |
| 4.3 | 脚本调用核对 | 核对 `D3DEmote.tjs` 及游戏 D3D 脚本：`new D3DEmoteModule()`、`player.module`、`assignState`、`getScale/getRot/getColor`、变量帧枚举、`isLoopTimeline`、`modified`、`getOuterForce`；保留当前 `hitTest` / `contains` 目标像素命中 |
| 4.4 | 验收 | DrawDeviceD3D 相关类反射校验；D3DEmote 播放与 GPU 合成画面与参考一致；当前 `tests/nativehost`、`tests/session` 资源页不回归 |

### Phase 5 — P1 共享插件核对补齐

#### 5.1 TextRender API 兼容补齐（保留当前渲染实现，增量补齐注册面）

| 项 | 内容 |
|---|---|
| 目标文件 | `cpp/plugins/textrender.cpp` |
| 现状 | 已注册方法：`render` / `setRenderSize` / `setDefault` / `setOption` / `getCharacters` / `clear` / `done` / `resetFont` / `resetStyle` / `getKeyWait` / `calcShowCount` / `newline` / `redraw` / `renderText`（方法）/ `setFontScale` / `getRect`；属性：`keyWait`、`renderCount/renderOver/renderDelay/renderLeft/Right/Top/Bottom`、`renderWidth/renderHeight`(RO)、`vertical/bold/italic/face/fontSize/fontScale/chColor/rubySize/rubyOffset/shadow/shadowColor/edge/edgeColor/edgeExtent/edgeEmphasis/lineSpacing/pitch/lineSize/align/valign/timeScale` 及对应 `default*`（缺 `defaultBigFontSize` / `defaultSmallFontSize` / `defaultShadowDiff`） |
| 缺口 | 方法：`setFont`、`setStyle`、`onEval`、`calcLineOffset`；属性：`defaultBigFontSize`、`defaultSmallFontSize`、`defaultShadowDiff`、`renderLines`(RO)、`maxScrollOffset`(RO)、`maxScrollLine`(RO)；冲突：当前 `renderText` 是方法，krkr2-web 为只读属性（`get_renderText`） |
| 改动 | 1) 按 krkr2-web `cpp/plugins/textrender/TextRender.cpp:2021-2110` 补齐缺失成员语义（`onEval` 用 `TVPExecuteExpression`，`setFont` / `setStyle` 更新当前 font/style 状态）；2) `renderText` 改为只读属性（全仓 grep 确认当前无外部调用者，内部方法改名或保留内部函数）；3) 保留当前扩展：`redraw`、`setFontScale`、`getRect`、`renderWidth/renderHeight`、`Layer.EdgeShadowDrawText*` 兼容函数；4) 核对当前已有 `renderCount` 等属性语义与参考差异 |
| 验收 | 反射成员矩阵与 krkr2-web 16 方法 + 22 RW + 11 RO 对齐（除保留扩展）；构造 `TextRenderBase` 设置全部 `default*` 属性、调用 `setFont/setStyle/onEval/calcLineOffset` 冒烟；KAG 文本渲染设备回归（猫娘乐园1 / NEKOPARA 对话文本） |

#### 5.2 AlphaMovie 行为核对

| 项 | 内容 |
|---|---|
| 目标文件 | `cpp/plugins/AlphaMovie.cpp` |
| 现状 | 20 个成员签名与 krkr2-web 完全一致；差异在解码器实现与边界行为 |
| 改动 | 1) 移植 `tests/unit-tests/plugins/alphamovie-dll.cpp`（111 行）到 host 测试：未打开实例 `isPlaying=1`、`loop/nextLoop` 默认与钳制（`nextLoop` 仅接受 ±1 语义，非法值回退 1）、`preloadSamples` 1..30 钳制、`setPosition`、`stop/clear`、`open/showNextImage/setPosition/setNextMovieFile` 0 参返回 `TJS_E_BADPARAMCOUNT`、`numOfFrame/screenWidth/screenHeight/FPSScale/FPSRate` 只读 `TJS_E_ACCESSDENYED`；2) 按失败项修正当前实现；3) 若有 `.amv` 样本，对比 krkr2-web 解码器路径（Huffman / IDCT / separate alpha）输出差异并记录；无样本时以单测边界 + 现有游戏回归为准 |
| 验收 | 单测全过；Android 编译通过；现有 AlphaMovie 游戏（如有）回归 |

#### 5.3 LayerExDraw 渐变与点/矩形转换核对

| 项 | 内容 |
|---|---|
| 目标文件 | `cpp/plugins/LayerExDraw/LayerExDraw.cpp` |
| 参照 | krkr2-web commit `6622499f`（`TVP_REVRGB` 渐变颜色字节序；`PointFClass` / `RectFClass` native lookup 类型） |
| 改动 | 1) 核对当前 `BrushTypeLinearGradient` / `BrushTypePathGradient` 传给 `plutovg_color_init_argb32` 的 `color1/color2` 字节序是否符合当前软刷 / Layer 像素格式（当前为自研 plutovg 实现，不直接套用 GDI+ 修复；用红/绿/蓝纯色渐变小脚本渲染后采样像素比对期望）；发现色序错误则按图层 ARGB 约定转换；2) 核对当前 `getPoint` / `getRect` 对 `PointF` / `RectF` 的 native 实例查找是否使用已注册类（检查当前注册的 PointF/RectF 类及转换器）；3) 冒烟 LinearGradient / PathGradient 文本与笔刷、`PointF` / `RectF` 参数绘制 |
| 验收 | 最小脚本渲染像素色值正确；software / wgpu 后端输出一致；Android 编译通过 |

### Phase 6 — 测试体系与收尾

| ID | 任务 | 内容 |
|---|---|---|
| 6.1 | host 插件测试目标 | 在 host（macOS/Linux，非 Android）新增 Catch2 测试目标：`vcpkg.json` 增加 `catch2`（`platform: "!android & !ios"`）；若暂不改 vcpkg，可在测试目录使用 vendored catch2 头文件或复用现有 test harness。提供统一 TJS 测试初始化（`new tTJS`、`ncbAutoRegister::AllRegist()`、`LoadModule`、最小 Layer / render override）与 `tests/plugin-tests/` 目录（含 `CMakeLists.txt` / 运行脚本） |
| 6.2 | 用例移植顺序 | lzfs-dll → alphamovie-dll → psbfile-dll → motionplayer-ttstr-hash → motionplayer-dll（387 用例，依赖前三阶段完成）；对因平台差异（Web/GL/Android）不可运行项维护 skip 清单与原因 |
| 6.3 | 阶段记录与文档 | 每阶段完成：`git diff --check`、阶段记录文档（改动、文件、构建/静态/脚本/真机验证结果分开记录）、独立 commit（不夹带无关改动）；更新本计划进度表；README/docs 引用本方案 |
| 6.4 | 收尾清理 | 删除过渡保留代码（`PSBData`、旧 `D3DEmotePlayer` 等）；确认 `cpp/plugins/CMakeLists.txt`、`vcpkg.json` 干净；全量构建矩阵（Android arm64 C/D 组、macOS Metal 宿主）通过 |

## 5. 关键文件映射表（krkr2-web → 当前项目）

| krkr2-web 头文件/API | 当前项目对应 | 说明 |
|---|---|---|
| `MsgIntf.h`（`TVPThrowExceptionMessage` / `TVPAddLog`） | `cpp/core/msg/TVPMsg.h` | include 替换 |
| `DebugIntf.h` | `cpp/core/msg/TVPDebug.h` | include 替换 |
| `StorageIntf.h` | `cpp/core/archive/TVPStorage.h` | `TVPCreateStream` / `TVPIsExistentStorage` |
| `UtilStreams.h` | `cpp/core/archive/UtilStreams.h` | `tTVPMemoryStream` |
| `LayerIntf.h` | `cpp/core/script/tjsNativeLayer.h` | `tTJSNI_BaseLayer` / `tTJSNI_Layer`；需核对方法签名 |
| `LayerBitmapIntf.h` | `cpp/core/render/LayerBitmap.h` | `tTVPLayerBitmap` / `GetTextureForRender` |
| `BitmapIntf.h` | `cpp/core/script/tjsNativeBitmap.h` | `tTJSNI_Bitmap` |
| `GraphicsLoaderIntf.h` | `cpp/core/media/image/TVPGraphicsLoader.h` | psdfile 用 `ltPs*` 等 |
| `ScriptMgnIntf.h` | `cpp/core/script/TVPScript.h`（`TVPExecuteExpression`） | 提供兼容 include shim |
| `EventIntf.h` | `cpp/core/main/TVPEvent.h` | psdfile 用 |
| `PluginStub.h` / `tp_stub.h` / `typedefine.h` | 删除 / 当前插件公共头 | psdfile 适配 |
| `RenderManager.h` | `cpp/core/render/RenderManager.h` | 同名同源；`iTVPRenderManager` / `iTVPRenderMethod` / `iTVPTexture2D` 已存在，核对签名 |
| `ComplexRect.h` | `cpp/core/render/ComplexRect.h` | 同名 |
| `tjsUtils.h` | `cpp/tjs2/tjsUtils.h` | 同名 |
| `tjsDictionary.h` / `tjsArray.h` | `cpp/tjs2/...` | 同名 |
| `ncbind.hpp` | `cpp/plugins/ncbind/ncbind.hpp` | 已具备 `NCB_REGISTER_SUBCLASS_DELAY` / `NCB_TYPECONV_BOXING` / `NCB_METHOD_DETAIL` / `NCB_ATTACH_CLASS_WITH_HOOK` / `NCB_GET_INSTANCE_HOOK` / `NCB_SET_CONVERTOR` / `NCB_SUBCLASS` / `NCB_PRE_REGIST_CALLBACK`；`NCB_METHOD_RAW_CALLBACK` 需 3 参 |
| `<spdlog/spdlog.h>` | `CompatLog.h` → `TVPAddLog` / `TVPDebug.h` | 当前项目不引 spdlog |
| `GLES2/gl2.h` + `ogl/ogl_common.h` + `TVPGetRenderManager("opengl")` | `krkrwgpu3::iTVPRenderBackend`（`cpp/core/render/TVPCompositor.h`）+ 新增 stencil / alpha-test 能力 | Web 渲染适配（§3.2） |
| `psbfile/PSBDispatch.h`、`PSBRawFile.h` | Phase 2 移植的 `psbfile/` | 前置依赖 |
| `tests/unit-tests/plugins/*` | `tests/plugin-tests/`（Phase 6） | 移植适配 |

## 6. 风险与应对

| 风险 | 影响 | 应对 |
|---|---|---|
| motionplayer 渲染后端与本项目 wgpu 抽象差异（stencil / alpha test / 纹理桥接） | 高：画面错误、性能回退或整帧回读 | §3.2 先落内部 `RenderAdapter`，保留上层逻辑；software / wgpu 两后端能力矩阵先行验证；必要时在 `iTVPRenderBackend` 增补能力接口并保持默认实现兼容 |
| 全量替换后 wgpu 性能不达预期（参考实现原走 GL manager 批处理） | 中：Emote 场景帧率回退 | 保留当前已验证的 GPU 直通目标合成；wgpu 后端沿用 `DrawMesh` / `DrawTarget` 下沉路径；设备上以 ≥30fps 与旧实现对比为准 |
| 旧脚本依赖当前扩展 API（`hitTest`、`Motion.enableD3D`、1 参 `setFlip` 等） | 中：脚本运行报错 | §3.3.2 / §3.3.4 兼容清单逐项保留或在适配层提供重载；全量 `Res/D3DEmote.tjs` 分支核对 |
| psdfile 的 Boost 依赖增加构建时间/包体 | 中 | 优先用 `tTJSBinaryStream` 适配替换 `boost::iostreams`；仅 `boost-spirit` / `boost-phoenix` 头文件模板；仅 psdfile 目标启用 |
| motionplayer 测试 387 用例依赖 krkr2-web 测试夹具/核心差异 | 中 | 先移植核心用例并维护 skip 清单；差异逐项确认是本项目核心行为差异还是测试框架差异，后者不修改产品代码 |
| psbfile 替换短期与旧 emoteplayer 编译冲突 | 低 | 过渡期保留 `PSBData.*`，Phase 3 完成后删除 |
| LZ4 版本与参考 1.7.4 不一致（vcpkg baseline 1.x / Homebrew 1.11.x） | 低 | 移除精确版本 `static_assert`，以 LZ4F API 兼容为准；单测覆盖已知/未知 contentSize 两路径与损坏帧 |
| 回归范围大（DrawDeviceD3D/D3DEmote + 原生单库 C/D 组 + macOS 宿主） | 中 | 按阶段门禁：每阶段构建 C/D 组与 macOS 宿主并跑 `script/check-native.py` 相关校验与现有 `tests/core`、`tests/nativehost` 冒烟；真机用 TB375FC 验收 |

## 7. 验收矩阵

| 门禁 | 检查项 |
|---|---|
| 构建 | Android arm64-v8a C 组（`KR_NATIVE_HOST=ON`、`KR_ENABLE_WGPU=ON`）与 D 组（`KR_ENABLE_WGPU=OFF`）编译链接 0 error；macOS Metal 宿主编译通过；host 测试目标编译 |
| 静态 | `git diff --check`；无新增导出符号泄漏；`script/check-native.py` 按改动范围执行 |
| 单测 | lzfs / alphamovie / psbfile / motionplayer 移植用例全部通过（skip 有记录） |
| 脚本冒烟 | 模块加载（`motionplayer.dll` / `emoteplayer.dll` / `lzfs.dll` / `psd.dll` / `PSBFile`）；反射成员清单；核心 API 调用无异常 |
| 真机 | TB375FC Android 16 arm64，C 组 wgpu + D 组软件：猫娘乐园1 Emote 场景（含读档/旋转/前后台）、NEKOPARA 类 stencil / emb escape、文本渲染回归；帧率、截图、日志留档；现有 `tests/nativehost` / `tests/session` 资源页不回归 |
| 文档 | 阶段记录文档 + 本计划进度表更新 + 独立 commit（构建/静态/脚本/真机结果分开记录） |

## 8. 进度跟踪

| 阶段 | 内容 | 状态 | 备注 |
|---|---|---|---|
| Phase 0 | 准备与基线 | 完成 | `e8bb0dc` |
| Phase 1.1 | 核心 KAGParser emb escape | 完成 | `69a3608` |
| Phase 1.2 | lzfs.dll（LZ4F） | 完成 | `69a3608`；合并 vcpkg.json lz4 依赖 |
| Phase 1.3 | psdfile（psd.dll） | 完成 | `69a3608`；合并 vcpkg.json boost-spirit/phoenix（Android C/D）；macOS 宿主因无 Boost 过滤 |
| Phase 2 | psbfile 替换 | 完成 | `69a3608`；Emote 前置 |
| Phase 3 | motionplayer 全量替换 + 渲染适配 | 完成 | W1 `0ee64d8`，W2 `44cb350`；旧 emoteplayer 已移除；真机修复 `7e5e64b`（meshCopy 代理目标回读/重载，猫娘乐园1 Emote 立绘恢复） |
| Phase 4 | DrawDeviceD3D / D3DEmote 面适配 | 完成 | `683d27f`；真机修复 `7e5e64b`；D3DEmote 游戏场景待专项验证 |
| Phase 5 | TextRender / AlphaMovie / LayerExDraw | 完成 | `6e51d89` |
| Phase 6 | 测试体系与收尾 | 完成 | host `plugin_tests` 目标与全部 398 用例移植（359 passed / 0 failed / 39 skipped）；清理与三端构建矩阵通过；详见 `docs/阶段记录-Kirikiroid2Web补齐-Phase6.md` |
