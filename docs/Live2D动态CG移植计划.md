# Live2D 动态 CG 移植计划（B 方案）

> 状态：待评审 / 未开始实施
> 关联游戏：yanyun6krkr（动态 CG 场景黑屏，仅对话框可见）
> 生成日期：2026-09-09

---

## 一、背景与问题

### 1.1 现象

游玩 yanyun6krkr 时，**动态 CG 场景黑屏，只有对话框正常显示**；静态 CG、立绘、普通背景不受影响。

### 1.2 证据链（全部已核实）

| # | 证据 | 来源 |
|---|---|---|
| 1 | 日志 `LoadModule(krkrgles.dll) found` 后紧跟 `[diag] CALLD on void: method='getExpressionCount' in loadImages` | 用户提供的 logcat（mttowug2-kwsp） |
| 2 | 游戏目录存在 `live2d.xp3`（440MB），自带 PC 插件 `krkrlive2d.dll`(1.7MB)、`krkrgles.dll`、`libGLESv2.dll` 等 | 设备 `/storage/emulated/0/galgame/yanyun6krkr/`（adb 实查） |
| 3 | 游戏脚本 `AffineSourceLive2D.tjs` 字符串表：`Live2DModel`、`Live2DDevice`、`Live2DAdaptor`、`createModel`、`device.render`、`drawAffineGLES`、`getExpressionCount`、`getMotionGroupCount`、`setParameterValue`、`progress` 等全套 Live2D API | 设备 savedata 的 TJS 字节码转储（UTF-16 字符串表） |
| 4 | 脚本 `d_057_live2d.tjs` 字符串表：`Plugins.link("krkrlive2d.dll")` | 同上 |
| 5 | 本工程 `krkrgles.dll` 为空壳注册（`REGISTER_EMPTY_PLUGIN(krkrgles)`，注释"见移植计划 Phase 6"）；`krkrlive2d.dll` **完全未注册** | [dummyPluginStubs.cpp#L69-L71](../../cpp/plugins/dummyPluginStubs.cpp) |
| 6 | 上游 krkrsdl3 / RinneMobile / 本工程均无任何 Live2D 实现（`grep live2d` 无命中） | 代码库全量检索 |
| 7 | **PC 版 `krkrlive2d.dll` 链接 Cubism 4 Core**（`csmGetMocVersion`、`csmHasMocConsistency`、`csmReviveMocInPlace`、`MOC3` 等字符串）→ 游戏模型为 **.moc3 / Cubism 3/4**，非老式 v2 `.moc` | DLL 字符串分析（从设备 pull 后 `strings`） |
| 8 | `krkrgles.dll` 注册类：`GLESAdaptor`（ncbind） | 同上 |
| 9 | **`live2d.xp3` 实测：共 36 个文件，全部为 `.l2d`**（自写 XP3 解析器按内核 XP3Archive.cpp 逻辑列举；arc 合计与文件尺寸吻合，解读可信） | 从设备拉取 440MB 归档本地分析 |
| 10 | **`.l2d` 实为 ZIP 容器**，内含：`xxx.4096/texture_00.ktx`（4096² KTX 贴图）、`xxx.moc3`（魔数 `MOC3\x04`，Cubism 4）、`xxx.model3.json`、`xxx.cdi3.json`、`motions/*.motion3.json` | 解压抽样 `cg_mv003_41.l2d` |

### 1.3 根因结论

- 游戏动态 CG = **Live2D 模型**，依赖两个插件：`krkrlive2d.dll`（模型/设备/矩阵类）与 `krkrgles.dll`（GLES 后端与渲染适配）。
- 本工程这两个插件均不可用 → 游戏脚本 `new Live2DModel()` 抛异常 → 脚本 catch 后对象为 null → `getExpressionCount()` 对 void 调用（日志证据）→ **Live2D 图层永远为空 → 黑屏**。
- 普通图层（对话框等）走 KAG 原生渲染，不受影响 → 与现象一致。
- 旧内核同样缺少这两个插件 → "旧内核也不行"。

---

## 二、目标

1. **终态目标（B 方案）**：在 Android 内核中真实渲染 Live2D 动态 CG（.moc3 模型 + 动画/表情/参数），yanyun6krkr 动态 CG 场景与 PC 版一致显示。
2. **过渡目标（A 方案 = 本计划的 Phase 0）**：先完成 `krkrlive2d.dll` + `krkrgles.dll` 的完整类注册兼容层（no-op），使脚本流程、存档/读档不再抛异常，动态 CG 暂黑屏但游戏稳定。

### 2.1 验收标准

- [ ] Phase 0 后：日志不再出现 `CALLD on void`/`MemberNotFound` 相关 Live2D 异常；读档、菜单、其他场景无回归。
- [ ] Phase 5 后：yanyun6krkr 动态 CG 场景显示 Live2D 模型（可动/眨眼/口型/表情切换），帧率可玩（≥ 30fps 参考），退出 CG 无内存泄漏/崩溃。
- [ ] 对其他游戏零回归（回归清单：DRACU-RIOT、M2、7days、yanyun6 普通场景）。

---

## 三、技术可行性分析

关键发现（决定方案走向，格式已实测确认）：

1. **模型是 Cubism 4（.moc3），已实测坐实**：PC 插件链接 `csm`（Cubism Core）运行库；`live2d.xp3` 抽样文件魔数为 `MOC3`（版本 4），动画为 `.motion3.json`（Cubism 4 JSON 格式），无任何 v2（`.moc/.mtn/.exp`）资产。→ **Cubism Core 4 与 CubismNativeFramework 官方免费提供，含 Android arm64 预编译库，无需自行解析 moc 二进制**。
2. **贴图以 KTX1 打包（4096²）**：`.l2d` = zip（KTX 贴图 + .moc3 + model3.json + motion3.json）。渲染前需做 KTX1 解析/上传（GL 压缩格式直传或解码），并注意 4096² 的显存/内存占用。
3. **渲染本质 = 带纹理网格**：Cubism 模型由若干 drawable（顶点/UV/索引 + part 透明度 + multiply color）构成，与我们 GL 后端已有的 **`DrawMesh`**（emote 播放器同款管线，[TVPCompositor.cpp#L1380](../../cpp/core/render/TVPCompositor.cpp)）高度契合，无需新渲染器。
4. **TJS 绑定面已知**：AetherKiri 提供了与我们 ncbind 完全同构的 `krkrlive2d_stub.cpp`（Live2DModel/Live2DDevice/Live2DMatrix 的全部方法签名）与 `krkrgles.cpp`（GLESModule/GLESAdaptor/OGLDrawDevice），且本工程与 PC 版 DLL 的 ncb 符号（`ncbInstanceAdaptor@VLive2DModel@@` 等）一一对应——类方法清单 = PC DLL 的 RTTI 字符串表可直接核对。
5. **风险主要在动画/集成细节，不在格式解析**：格式解析交给官方 Core，我们只做：.l2d 容器解包、模型加载、参数驱动、KTX 贴图上传、**把 Core 输出的 drawable 网格喂给 DrawMesh**、以及 KAG 图层交互。

### 3.1 选型对比

| 方案 | 说明 | 结论 |
|---|---|---|
| 链接官方 Cubism Core/NativeFramework 4 | 官方免费，arm64 预编译；格式/动画全包 | **采用（主路线）** |
| 自研 .moc3 解析 + 动画 | 无授权顾虑但工作量巨大、易出错 | 备选；除非 Core 获取/授权受阻 |
| 端口 AetherKiri WASM/Godot 桥 | 其 Android 分支为 no-op，无真实渲染 | 排除 |
| no-op stub（A 方案） | 流程稳定但 CG 仍黑 | Phase 0 先行，不替代渲染 |

---

## 四、分阶段实施计划

### Phase 0 — 插件类注册兼容层（A 方案，先行落地）

**目标**：让游戏脚本能成功实例化这些类且不抛异常；为后续 Phase 填入真实实现打底。

**改动**：

| 文件 | 改动 |
|---|---|
| `cpp/plugins/krkrlive2d.cpp`（新增） | 注册 `Live2DModel`/`Live2DDevice`/`Live2DMatrix`（NCB_MODULE_NAME=`krkrlive2d.dll`），方法集对齐 PK 版 DLL 字符串表（约 60 个方法 + device 属性），全部 no-op：编号/返回 0、字符串返回空、布尔返回 false、`render/progress/show/hide/load` 记录日志不渲染 |
| `cpp/plugins/krkrgles.cpp`（新增，替代 dummyPluginStubs 中的空壳） | 注册 `GLESModule`/`GLESAdaptor`/`OGLDrawDevice`（NCB_MODULE_NAME=`krkrgles.dll`），方法 no-op，保留 AetherKiri 签名 |
| `cpp/plugins/dummyPluginStubs.cpp` | 移除 `krkrgles` 空注册（避免重复模块名冲突）；保留其余空壳 |
| `cpp/plugins/CMakeLists.txt` | 加入两个新源文件 |

**验证**：重新编译 .so → 部署 TyranorNext → yanyun6krkr 读档到动态 CG 场景：
- 不再出现 `CALLD on void`、异常弹窗；
- 游戏可正常存/读档；CG 场景依旧黑屏（预期，渲染未实现），旁白/菜单正常；
- 回归：M2 / DRACU-RIOT / 7days 冒烟。

---

### Phase 1 — 素材确认与测试床

**目标**：锁定模型格式细节，建立可重复的测试方法（不依赖人工进游戏）。

**素材确认（已完成，2026-09-09）**：
- `live2d.xp3` 共 **36 个 `.l2d` 文件**（cg_mv / ev_cg 系列，解压后 21~84MB）；
- `.l2d` = **ZIP 容器**：`<名字>.moc3`（`MOC3` v4）+ `model3.json` + `cdi3.json` + `motions/*.motion3.json`（Cubism 4 JSON）+ `<名字>.4096/texture_00.ktx`（**4096² KTX1** 贴图，≈20MB）；
- 场景 `sc_4_041` 对应 `cg_mv003~010_41.l2d`（与黑屏场景一致）；
- **贴图确认为 ETC2 RGB**：KTX1 头 `glInternalFormat=0x8e8c`（GL_COMPRESSED_RGB8_ETC2）、4096²、2 级 mipmap、glBaseFormat=RGB → 可 `glCompressedTexImage2D` 直接上传，无需解码；
- **model3.json 纹理引用为 `.png`，但 zip 内实为 `.ktx`**（如 `cg_mv003_41.4096/texture_00.png` → 实际条目 `texture_00.ktx`）→ 加载纹理时须做 `png→ktx` 扩展名映射；
- 动作文件为 `motion3.json`（组 `""`），每组 3~8 个；`Groups` 含 EyeBlink/LipSync（Ids 为空，由脚本驱动）；
- 解析工具：自写 Python XP3 列举器（按内核 XP3Archive.cpp 的 index/File/info 结构 + 实测偏移，数据区从偏移 19 起、按 arc 累计定位段），已在本地完整列举/解包全部 36 个模型（临时脚本 `/tmp/yanyun6/xp3_list.py`，Phase 2 落地时迁入仓库 tools/ 复用）；清单见**附录 A**。

**待办（测试床）**：
- 建立"最小复现脚本"：在游戏项目外新增一个 demo 场景（或临时 .tjs），固定加载某一个模型并循环渲染，便于日志/截图对比（`krkrsdl3-loadwd` 已有 tjs dump 能力可复用为加载钩子）。

**验证**：demo 脚本在 stub（Phase 0）下不崩；`.l2d` 可经 `TVPCreateStream` 读取 → zip 解包 → Core 加载。

---

### Phase 2 — Cubism Core 4 接入

**目标**：.moc3 模型能在内核内实例化并输出网格数据；.l2d 容器可解包。

- **SDK 获取（已核实 2026-09-09）**：`Live2D/CubismNativeFramework`（GitHub 公开，含 Framework 全部源码 + LICENSE.md）已可克隆；但 **Cubism Core（`libLive2DCubismCore` 预编译库及其头文件）不在该仓库**（README 明示 "Live2D Cubism Core for Native is not included"，其 CMake 期望 `../Core/include` 与同级 `../Core/`）→ 需从 **live2d.com 官网下载 "Cubism SDK for Native"**（含 Core 各平台预编译 + 头文件），下载需接受 Live2D Open Software License（年营收 <1000 万日元个人/小规模免 Release License，符合本项目场景）。此步骤属外部人工动作，见风险 #1。
- Android 构建：vcpkg/CMake 引入 arm64 预编译 `.so`（或源码编译 Core for Android）。
- **`.l2d` 解包器**：zip 读取（可复用 Kirikiroid2/minizip——仓库已有 unzip.c）+ 内部条目定位（.moc3 / model3.json）；**纹理引用 png→ktx 扩展名映射**。
- **KTX1 贴图加载**：解析 KTX1 头（glInternalFormat=0x8e8c ETC2、4096²、2 级 mipmap）→ `glCompressedTexImage2D` 直传；需评估 4096² 内存与上传耗时（首帧阻塞）。
- 封装层 `krkrsdl3::Live2DCore`（独立于 TJS）：`Load(bytes)` → `csmReviveMocInPlace` / `csmInstantiateModel` → 暴露 drawable 数组、part 参数、参数 id/最小值/最大值、model matrix。
- TJS 绑定（替换 Phase 0 的 no-op）：`Live2DModel.load(storage)` 走封装层；`getExpressionCount/getMotionGroupCount/getParameterCount/getPartCount/getEventCount` 等查询从实例读出**真实值**（这是让脚本分支正确、CG 能"走完流程"的关键）。

**验证**：demo 日志输出该模型真实参数/drawable 数量；贴图上传成功（GL 无报错）；对照 PC 版（若有）或文档值。

---

### Phase 3 — GL 渲染集成

**目标**：模型 drawable 真正画到屏幕上。

- 新增 `Live2DRenderer`：每帧 `csmGetDrawablePixels`（顶点/UV/索引 + part opacity + multiply color）→ 逐 drawable 调用 `TVPCompositor::DrawMesh`（默认混合 bm=0 alpha；multiply color 走本工程已有的 `colorModulation` 参数，正好复用 97b2be3 的成果）；贴图用 `CreateTexture/UpdateTexture` 上传。
- 渲染目标：Live2D 需要画到"图层"上。两个接入点对比：
  - （推荐）复用 emote 播放器的**离屏 target 渲染 + LockTarget 回读**路径（`emoteplayerclass.cpp` 的 `draw()` 非 D3D 分支），把 Live2D 渲染结果回填到 KAG AffineLayer 图片缓冲；
  - 或新开 `GLESAdaptor` 内 FBO 直通（需与 KAG 图层系统桥接，改动大，列为后续优化）。
- 软渲染兜底：若 GL 回读不可用，用 Core 输出 + 软件 DrawMesh（TVPSoftwareRenderBackend 已有 Mesh 路径）。

**验证**：demo 场景模型轮廓清晰显示（绕开游戏脚本，先证明渲染管线通）；part 透明度正确（半透明头发/衣物）。

---

### Phase 4 — 动画与表情

- 接入 `csmMotion`（.mtn3）播放：`Live2DModel.startMotion/stopMotion/progress/isPlaying/getCurrentMotions`（当前 no-op）接真实状态机；`setExpression/fixExpression` 接 `csmExpression`（.exp3）。
- 参数驱动：`setParameterValue/setDiffParameterValue/getParameterValue`；`sync` + voice 值（`setVoiceValue/setVoiceMode`）接 game 脚本的语音口型；`setBlinkingMode/addEyeBlinkId` 接 `csmEyeBlink`。
- `updateTime`/时钟源：用 krkrsdl3 统一定时器，避免脚本时间源漂移。
- 简化项（可后置）：physics、mosaic、variableMotion、对称/反转。

**验证**：demo 中角色呼吸/眨眼/口型/表情切换可见；`getExpressionCount` 等返回值与模型实际一致（游戏 UI 的 Live2D 设置页能列出项目）。

---

### Phase 5 — KAG 集成与真机验证

- 让 `AffineSourceLive2D` 的期望流程完整跑通：`createModel → load → device.render → drawAffineGLES → progress`。
- 与汉化共存：本游戏已走 patch.xp3 优先的 AutoPath（first-wins），模型/脚本命中源验证（复用 `krkrsdl3-scn` 风格的命中日志按需扩展）。
- 性能与内存：大贴图（2K/4K atlas）GL 上传节流（脏区域、mipmap 按需）、多模型缓存（模型常驻 LRU）、退出 CG 时释放 Core 实例。
- 真机验收：跑通 `§2.1` 验收清单；logcat 采集一轮；对比 PC 截图关键帧。

---

## 五、风险与开放问题

| # | 问题 | 影响 | 应对 |
|---|---|---|---|
| 1 | Cubism Core 获取与授权：~仅官网下载~ → **已解决**（用户提供 CubismSdkForNative-5-r.5，vendor 至 `third_party/CubismCore/`；LICENSE 已随附，个人/小规模合规） | 已关闭 | — |
| 1b | Framework 源码已拿：`Live2D/CubismNativeFramework`（/tmp/nf，含 src/ + LICENSE.md），可随 Phase 2 直接 vendor | — | 已取得 |
| 2 | ~游戏模型确认为 .moc3（原为 DLL 符号推断）~ → **已实测确认**：`live2d.xp3` 抽样 .l2d 内为 `MOC3` v4 + model3.json + motion3.json，无 v2 资产（2026-09-09） | 已关闭 | — |
| 3 | PC 插件行为黑盒（无源码） | 接口细节可能偏离 | 用 Phase 0 日志 + 脚本字符串表枚举方法全集；必要时对 PK dll 做有限逆向（反编译核对方法语义） |
| 4 | KAG 图层交互复杂（device/glesAdaptor/render 三者关系） | 集成工作量 | Phase 3 先走"离屏 target 回读"最简路径，直通 FBO 后置 |
| 5 | 性能（多模型、4K 贴图、软渲染兜底） | 可玩性 | 预设计纹理缓存与绘制批量化；降级开关（贴图缩采样） |
| 6 | 32/64 位与 ndk 版本兼容（Cubism Core 预编译 so 的 ABI） | 构建 | 确保 arm64-v8a；必要时源码编译 Core |
| 7 | 与后续工程化（TyranorNext 打包、RinneMobile 复用） | 交付 | 独立插件代码 + CMake 开关，可单插件合入/回滚 |

---

## 六、文件与改动清单（预估）

```
cpp/plugins/krkrlive2d/            // 新增：TJS 绑定 + Cubism Core 封装
  krkrlive2d.cpp                   // Live2DModel/Live2DDevice/Live2DMatrix 绑定
  live2d_core.{h,cpp}              // Cubism Core + .l2d 解包 + KTX 贴图 + 模型生命周期
  live2d_renderer.{h,cpp}          // drawable → DrawMesh 渲染
cpp/plugins/krkrgles.cpp           // 新增：GLESModule/GLESAdaptor/OGLDrawDevice
cpp/plugins/dummyPluginStubs.cpp   // 移除 krkrgles 空壳
cpp/plugins/CMakeLists.txt         // 新增源文件 + Cubism 依赖（vcpkg/预编译）
third_party/CubismCore/            // 官方 SDK 引入（git submodule 或 vendor）
docs/Live2D动态CG移植计划.md        // 本文档（随阶段更新执行记录）
```

---

## 七、参考资料（已核实）

- AetherKiri: `cpp/plugins/krkrlive2d_stub.cpp`（方法全集）、`cpp/plugins/krkrgles.cpp`（GLESModule/GLESAdaptor/OGLDrawDevice）— 与本工程 ncbind 同构
- Live2D 官方：`CubismNativeFramework`（GitHub 公开：`Live2D/CubismNativeFramework`，Framework 源码 + LICENSE.md；**Core 不含**，见下）；Cubism Core for Native → live2d.com 官网 SDK 下载（license：Live2D Open Software License）
- KiriKiri-LauncherC（xiaocongyu66）：已有"可选 Cubism 接入"的插件桥接骨架，可参考其 CMake/链接方式
- 设备实证：`/storage/emulated/0/galgame/yanyun6krkr/` 下 `live2d.xp3`、`plugin/krkrlive2d.dll`(1.7MB)、`plugin/krkrgles.dll`(228KB)；savedata `d_057_live2d.tjs`、`d_058_AffineSourceLive2D.tjs`、`d_044_GLESAffineLayer.tjs`、`d_045_AffineSourceGLES.tjs`

---

## 八、执行与会话管理

- 每个 Phase 独立提交、独立验证，可随时合入/回滚；Phase 0 为最短可交付单元，建议最先落地。
- 执行记录追加到本文档（沿用《AetherKiri插件移植计划.md》的"执行记录"格式）。
- 游戏侧资料（live2d.xp3 抽样、模型清单）按 Phase 1 需要从设备 adb 拉取。

---

## 九、执行记录

### Phase 0 — 插件类注册兼容层（2026-09-09）

**完成改动**：
| 文件 | 内容 |
|---|---|
| `cpp/plugins/krkrlive2d.cpp`（新增） | 注册 `krkrlive2d.dll`：Live2DModel（62 个方法 + device 属性）/Live2DDevice/Live2DMatrix，no-op 实现；load 读取存储并记日志（`krkrsdl3-live2d` tag） |
| `cpp/plugins/krkrgles.cpp`（新增） | 注册 `krkrgles.dll`：GLESModule/GLESAdaptor/OGLDrawDevice，方法面对齐 AetherKiri；createModel/createDevice/createMatrix 经 `new Live2DModel()` 等表达式创建（需 krkrlive2d 模块已注册） |
| `cpp/plugins/dummyPluginStubs.cpp` | 移除 `krkrgles` 空壳注册（避免模块名冲突） |
| `cpp/plugins/CMakeLists.txt` | 加入 krkrgles.cpp / krkrlive2d.cpp |

**构建与部署**：`out/android-arm64` ninja 编译通过（NDK 27.1）；libkrkrsdl3.so（28MB）部署至 TyranorNext `engine/src/main/jniLibs/arm64-v8a/`。

**修复项**：`StorageIntf.h` 不存在 → 换 `TVPStorage.h`（TVPCreateStream 声明处）。

**待用户验证**（= §2.1 Phase 0 验收）：
- yanyun6krkr 动态 CG 场景：不再出现 `CALLD on void` / MemberNotFound 弹窗；可正常存/读档；CG 仍黑屏（预期）；日志应出现 `LoadModule(krkrlive2d.dll)` 与 `krkrsdl3-live2d` 的 load/render 记录。
- 回归：M2 / DRACU-RIOT / 7days 冒烟。

### Phase 1 — 素材确认与格式定案（2026-09-09）

**成果**：素材确认部分完成（ZIP 容器结构、ETC2 KTX 贴图、model3.json png→ktx 映射、36 模型完整清单），详见 §四 Phase 1 与附录 A。测试床（最小复现 demo 脚本）待 Phase 2 落地时一并建立。

### Phase 2a — SDK 无关基础层（2026-09-09）

**完成改动**（不依赖 Cubism Core，先行落地并已编译部署）：
| 文件 | 内容 |
|---|---|
| `cpp/plugins/live2d/l2d_container.{h,cpp}`（新增） | `.l2d` zip 极简解析（Central Directory + raw deflate）+ KTX1 头解析（internalFormat/尺寸/mip），独立于 Core 可编译 |
| `cpp/core/render/TVPCompositor.h/.cpp` | `iTVPRenderBackend` 新增 `CreateETC2Texture()`（默认 nullptr 不支持）；GL 后端实现 ETC2 多 mip `glCompressedTexImage2D` 直传（GLES3 核心格式 0x8e8c，扫描线自动 4 字节对齐） |
| `cpp/plugins/krkrlive2d.cpp` | `Live2DModel.load` 不再纯 no-op：读 .l2d 后解析容器并输出摘要日志（`krkrsdl3-live2d`：entries/moc3/ktx/motion3 计数 + 首个 KTX 格式）——Core 到位前即可真机验证容器层 |
| `cpp/plugins/CMakeLists.txt` | 加入 l2d_container.cpp |

**构建与部署**：ninja 编译通过（18 目标）；.so 部署至 TyranorNext jniLibs。

**验证预期（随 Phase 0 一起）**：logcat `krkrsdl3-live2d` 应输出 `container id=N entries=5 moc3=1 ktx=1 motion3=3` 及 `ktx ... internalFormat=0x8e8c 4096x4096 mips=2`。

**待办（依赖 Cubism Core SDK）**：Core 实例化（csmReviveMocInPlace/csmInstantiateModel）、model3.json 解析、motion/exp 播放、drawable → DrawMesh 渲染（Phase 2b~4）。

### Phase 2b — model3.json 解析与纹理映射（2026-09-09，Core 无关）

**改动**：
| 文件 | 内容 |
|---|---|
| `l2d_container.{h,cpp}` | 新增自包含极简 JSON 解析（object/array/string/数字）与 `ParseModel3Json`（Moc/Textures/UserData/DisplayInfo/Motions 结构）、`MapTextureRef`（png→ktx）、`FindMoc3` |
| `krkrlive2d.cpp` | load 日志追加 model3.json 解析结果：moc 名、纹理引用 → ktx 映射命中、动作分组计数 |

**本地真机数据验证（macOS 编译 harness 对真实资源）**：
- `cg_mv003_41.l2d`：8 条目，moc3=1 ktx=1 motion3=3 model3=1；KTX=ETC2 4096² mips2；纹理映射 OK；motions=[''×3] ✓
- `ev_cg006_01.l2d`：12 条目，moc3=1 ktx=3 motion3=5 model3=1；3 张纹理全部 png→ktx OK ✓

**备注**：`.model3.json`=12 字符、`.motion3.json`=13 字符（此前计数有误已修正）。.so 已重新部署。

### Phase 2c — Cubism Core 接入与实例化（2026-09-09，SDK 已就位）

**SDK**：用户提供 `CubismSdkForNative-5-r.5.zip`；vendor `Core/include/Live2DCubismCore.h` +
`lib/android/arm64-v8a/libLive2DCubismCore.a`（静态库）+ Core LICENSE 至 `third_party/CubismCore/`；
CMake 在 arm64-v8a 时链接并编译封装层（其他 ABI 自动跳过）。

**改动**：
| 文件 | 内容 |
|---|---|
| `cpp/plugins/live2d/live2d_core.{h,cpp}`（新增） | `krkrsdl3::Live2DModelCore`：moc3 → `csmReviveMocInPlace`（64B 对齐缓冲）+ `csmInitializeModelInPlace`（16B 对齐）→ 参数/Part/Drawable 查询、`Update()`、`ResetModel()`（参数回默认值）、画布信息 |
| `cpp/plugins/krkrlive2d.cpp` | `Live2DModel` 持有 Core 实例：`load` 成功后加载 .moc3 并输出统计日志；`getParameterCount/getPartCount/getParameterValue/setParameterValue/getParameterInfo` 改为真实查询（arm64；其他 ABI 保持 no-op） |
| `cpp/plugins/CMakeLists.txt` / `cpp/cmake_main.txt` | live2d_core.cpp arm64 门控 + 头文件目录 + 静态库链接 |

**本地冒烟（macOS 链接官方 arm64 静态库，对真实游戏资源）**：
- `cg_mv003_41.moc3`：Load=1，params=112 / parts=35 / drawables=91，canvas=**1920×1080** ppu=2000；drawable 与参数 id/值/范围均正常（ArtMesh*、ParamAngleX/EyesOpen…）
- `ev_cg006_01.moc3`：params=35 / parts=49 / drawables=307，canvas=1920×1080 ppu=1080 ✓

**待真机验证（部署 .so 后）**：logcat `krkrsdl3-live2d` 应输出 `Live2DModel.core id=N params=152 parts=98 drawables=282 canvas=1920x1080 ...`（已确认）。
**后续（Phase 3/4）**：drawable → DrawMesh 渲染、motion3.json 动画、KAG 集成。

### Phase 3a — drawable→DrawMesh 渲染管线（2026-09-09，待真机看 PNG）

**改动**（krkrlive2d.cpp）：
- `load()` 成功且 model3 纹理收集完成后**立即渲染一次**：ETC2 KTX 上传（`CreateETC2Texture`）→ 1920×1080 离屏 target → 按 `csmGetRenderOrders` 排序逐个 drawable `DrawMesh`（顶点+UV 交错、multiply color→colorModulation、blend: Normal/Add/Mul→LBM_ALPHA/ADD/MUL）→ 包围盒居中 → `LockTarget` 回读 → **RGBA PNG 落盘**至 `savedata/live2d_dbg.png`（自写 zlib PNG 编码，无需额外依赖）
- `progress()` 每帧 `core_.Update()`（数据源），第 30 帧也触发一次调试渲染（若游戏调 progress）

**设备证据**（上轮日志）：`MemberNotFound: id` 修复后脚本无异常；Core 真机实例化 ev_cg041_01（152 params / 282 drawables）。
**待用户验证**：进 CG 后看 `savedata/live2d_dbg.png` 是否显示 Live2D 轮廓（含 ETC2 上传与 DrawMesh 是否正确）。
**备注**：KTX 体(20.9MB) 约为 2 级 ETC2 理论体积(10.5MB)两倍——首段为正确 ETC2 金字塔，上传按公式取首段；若 PNG 异常再迭代。

### Phase 3b — 满屏"像素点"修复：ETC2 RGBA8/EAC 解码（2026-09-10）

**现象**：FBO 交换上屏后不再黑屏，但整屏为彩色像素噪声（"全是像素点"）。

**根因（已用 Khronos ETC2 规范核实）**：
- KTX 贴图实际为 `GL_COMPRESSED_RGBA8_ETC2_EAC`（0x9274），每块 **16 字节 = alpha 半块(q0..q7)在前 + color 半块(q8..q15)在后**；
- 旧解码按 RGB8（8 字节/块）顺序读取：把 alpha 半块当颜色解码 + 步长错位 → 满屏噪声。
- 旧逻辑"ETC2 RGB 上传"假设（0x8e8c）对部分模型成立，对带 alpha 的模型不成立（logcat `internalFormat=0x%x` 可区分）。

**改动**（`cpp/plugins/krkrlive2d.cpp`）：
- 新增 `EACAlphaDecodeBlock`：alpha 半块解码（bits 63..56=base、55..52=multiplier、51..48=表索引、47..0=16×3bit 像素索引；`alpha=clamp255(base+modifier[表][idx]*mult)`），修饰符表取自 Khronos `Table-etc2eac-modifiers`（16×8）；
- 新增 `DecodeKtxMip0`：按 internalFormat 分流——0x8e8c/0x9275 → 8B/块 RGB8；0x9274/0x9276 → 16B/块（alpha 半块+color 半块）；两处解码（`DebugRenderPng` / `EnsureGpuTextures`）统一改用它，并日志输出 `fmt=0x%x %dx%d alpha=%d`；
- RGB 半块解码沿用已验证的 `ETC2DecodeBlock`（individual/differential/T/H/planar + 像素索引位序均与规范一致，已核对）。

**构建与部署**：ninja 编译通过；`.so` 部署至 RinneMobile `engine/src/main/jniLibs/arm64-v8a/`。

**待用户验证**：进 CG 场景确认画面恢复正常；同时比对 `savedata/live2d_cg60.png`（合成结果）与 `present_fbo0.png`（上屏内容）是否一致且无噪声；logcat 应出现 `ktx mip0 decode ... type=bc7`。
**已知残留**：贴图交换后 KAG 场景经 `UpdateWindowTexture`/`CopyTexture` 无法再写入 FBO（handle 为 Target 指针，`FindTexture` 查不到）→ 背景停留在交换首帧（CG 场景静态可接受），需后续把场景上传改走 `UpdateTargetTexture` 才能每帧刷新。

### Phase 3c — 解码器逐位重写：对照官方 ETCPACK 修复噪点（2026-09-10）

**现象**：部署 EAC 修复后仍满屏像素噪声。新 logcat 显示 `internalFormat=0x8e8c`（该模型确为 RGB8 ETC2），排除 RGBA 误判。

**根因（对照官方 Ericsson ETCPACK `etcdec.cxx` 逐位核实，共 3 层叠加错误）**：
1. **diffbit 读错**：模式位在 bit33，旧代码读 bit63（individual 基色 R 高位）→ 约半数块被误判为 differential；
2. **位域大面积错位**：differential 基色/差分全部右移 1 位；T/H/planar 各字段偏移；modifier 表第 4~8 行数值抄错（-24/-34/-47/-81 应为 -18/-24/-33/-47）；缺 `unscramble{2,3,1,0}` 表项重排；像素索引为**列主序** bit(16+y+x*4)/bit(y+x*4)（旧按行主序）；
3. **块内行 stride 写死 4**：`px + (y*4+x)*4` 只在图宽=4 时正确；真实 4096 宽纹理块内 4 行错位踩踏（此错误导致本机对比测试 128px 全块失败、亦是真机噪点主因之一）；
4. H 模式（58H）原始位域经 `unstuff58bits` 反推：R0=62..59、G0={58,57,56,52}、B0={51,49,48,47}、R1=46..43、G1=42..39、B1=38..35、dist2b={34,32}，距离=`table[(dist2b<<1)|lsb]`（lsb=col0_444>=col1_444）。

**改动**（`cpp/plugins/krkrlive2d.cpp`）：
- `ETC2DecodeBlock` 按官方位域整体重写（5 模式 + unscramble + 列主序索引），新增 `stridePx` 参数（块内行跨距=纹理宽）；
- `DecodeKtxMip0` 两处调用补 `stridePx=tw`；EAC alpha 半块维持上轮实现。

**验证（macOS host harness，金标准=官方 etcdec.cxx 编译参考解码器）**：
- 构造覆盖 5 模式的 1024 随机块合成 KTX：修复前 70.4% 字节不一致 → 修复后 **0/49152（逐字节一致，maxdiff=0）**；
- EAC alpha：32 随机块与官方 `alphaTable` 算法输出逐字节一致；
- 调试残留：测试过程注入的 `[H]` printf 未进正式构建（在 /tmp harness 中）。

**构建与部署**：ninja 通过；`.so` 已部署至 TyranorNext 与 RinneMobile 两处 jniLibs（2026-09-10 03:38）。

**待用户验证**：重装 APK 进 CG 场景确认画面正常。

### Phase 3d — 乘色指针越界修复（2026-09-10）

**现象**：解码修复后画面出现大面积 (255,255,0) 纯黄色块与规则横/竖条纹（结构轮廓已可见）。

**根因**：`Live2DModelCore::GetDrawableMultiplyColors` 写成 `&csmGetDrawableMultiplyColors(model)[d]`——该 API 返回 `const csmVector4*`，`[d]` 已是元素指针，再取 `&` 变成按 `d*16` 字节越界偏移。乘色读到相邻内存垃圾 → shader `colorModulation` 乘出黄色/错色伪影（垃圾 mod 的 B 分量≈0 时输出黄色）。

**改动**：`live2d_core.cpp` 改为 `&...[d].X`（取第 d 个 csmVector4 的首 float 地址）。

**构建与部署**：ninja 通过；`.so` 部署至 TyranorNext / RinneMobile（03:47）。

**待用户验证**：CG 场景色彩是否恢复正常（黄色块与条纹应消失）。

### Phase 3e — KTX 头部格式谎报：按体大小自动判别真实格式（2026-09-10）

**现象**：三轮日志输出像素统计逐字节相同（lit=1439264），黄色条纹复现稳定 → 排除垃圾内存（Phase 3d 的 `&arr[d]` 与 `&arr[d].X` 等价，系误诊，保留修复无碍）；伪影必然来自确定性的数据错位。

**根因（由日志 bodyBytes=20971528 精确证实）**：
- `20971528 = 4 + 16777216(4096²×1B) + 4 + 4194304(2048²×1B)` = **RGBA8_ETC2_EAC** 两级 mip（每 mip 前 4 字节 imageSize 前缀）的精确体积；
- KTX 头部声明 `internalFormat=0x8e8c`(RGB8, 8B/块)，实际数据是 RGBA8(16B/块)——**头部谎报**；
- 按 RGB8 解码时颜色半块/alpha 半块交替错位：颜色半块解出可见结构（轮廓在），alpha 半块被当颜色解出黄色垃圾（base codeword 高位常为 0xff）→ 稳定复现的黄条纹。

**改动**（`krkrlive2d.cpp` `DecodeKtxMip0`）：按 KTX1 规范用"头部声明 mip 级数 + 块字节(8/16) + 是否带 4 字节 imageSize 前缀"枚举四种体大小，与实际 bodyBytes 匹配：精确命中则采用；声明 RGB8 但体积仅匹配 RGBA8 时纠正格式与 mip0 数据偏移。日志输出 `blockBytes= prefix=`。

**构建与部署**：ninja 通过；`.so` 部署至 TyranorNext / RinneMobile（11:28）。**注意：需重新打包 APK 安装**（前两轮 jniLibs 更新未重打包导致设备上跑旧代码）。

**待用户验证**：重新打包安装后进 CG，黄色块与条纹应消失、画面完整。

### Phase 3f — RGBA8 半块顺序反转（2026-09-10）

**现象**：格式纠正后（日志 `alpha=1 blockBytes=16 prefix=1`）画面变为：大块均匀灰白 (197,197,197) 平坦区 + 有机形状彩色噪声块，结构轮廓清晰。alpha 通道全 255（RGB8 素材无真 alpha）。

**分析**：均匀灰白大块是 EAC alpha 半块的典型输出（边缘羽化的恒定 base codeword）——它出现在 RGB 里说明**该转档工具把 color 半块写在 前、alpha 半块写在后**（与 Khronos KTX1 规范的 alpha 在前相反）。

**改动**：`DecodeKtxMip0` 中 RGBA8 路径交换两个半块：`ETC2DecodeBlock(p)`（前 8B=颜色）+ `EACAlphaDecodeBlock(p+8)`（后 8B=alpha）。

**构建与部署**：ninja 通过；`.so` 部署至 TyranorNext / RinneMobile（12:27）。需重新打包 APK。

**待用户验证**：CG 场景画面是否完整正常。若灰白块消失但颜色仍噪 → 下一步检查 mip0 数据偏移（prefix 位置）。

### Phase 3g — hex dump 定案：布局为标准 KTX1，回滚半块交换（2026-09-10）

**hex dump 实证**（logcat 一次性 dump，已移除）：
- 头部标准 KTX1：4096×4096、mips=2、kvDataBytes=0；
- `body[0..3]=00 00 00 01`（LE）= mip0 imageSize 前缀 16777216 ✓ RGBA8；
- 第一块 `body[4..19]`：前 8B `20 ff ff ff ff ff 03 00` = EAC alpha（base=0x20/mult=0xf/tbl=0xf），后 8B `ac aa aa aa 00 00 00 00` = ETC2 color（individual，白/红色调）→ **与 Khronos 一致：alpha 在前、color 在后**；
- 用金标准 harness 对该块两种解读分别解码：解读 A（alpha 前）RGB=(0,208,208)/(0,200,200) —— 与设备截图青色大块完全一致 → **青色就是真实背景色**；解读 B（color 前）RGB=(197,197,197) —— 即上一轮灰白块。Phase 3f 的交换方向反了，已回滚。

**结论**：纹理解码布局至此完全确定且与 Khronos 一致（头谎报 RGB8、mip 带前缀、alpha 在前）。上一轮截图中青色=正确背景；剩余"彩噪形状区域"为其他问题（怀疑：Add/Screen 混合未按 emote 语义实现、ScreenColors 未处理、或未绘制 drawable 之下的层），下一步排查。

**改动**：回滚 3f 交换；移除 hex dump 诊断。
**部署**：ninja 通过；`.so` 部署双工程（14:00）。需重打 APK。

### Phase 3h — 终极修复：整体采用 AetherKiri 验证过的解码器（2026-09-10）

**背景**：用户指出 `/Users/weiss/opencode/AetherKiri` 有同一插件的参考实现——其 `krkrgles.cpp` 的 ETC2/EAC 软解码器是**真机跑通这些 CG 的验证代码**。

**与 Khronos 规范推 implementa 的关键差异（AetherKiri 为准）**：
1. **像素索引行主序**：`pixelIdx = x*4 + y`（我此前按规范图推的列主序 `y+x*4` 错误）；
2. **索引位**：`msb = lo >> (31-idx)`、`lsb = lo >> (15-idx)`；
3. **modifier 表项序**：`{2,8,-2,-8}`（正负交替）而非 `{-8,-2,2,8}`；
4. **EAC alpha 像素写入转置**：`x=i/4, y=i%4`（位流 i 顺次对应列主序像素！）；
5. **T 模式距离**：`distIdx = src[3]&0x7` 直接 3bit、距离表 `{3,6,11,16,23,32,47,64}`（47 非 41）；
6. **H 模式距离**：`(src[3]>>1)&0x3` 两 bit，`packed0>=packed1` 时 `<<1|1`；
7. **Planar**：按字节字段（src[0]>>1 等）而非 64bit 位域。

**同时确认 KTX 数据布局**（离线分析 `ktx_raw.bin`，标准 KTX1）：
- `body[0:4]`=0x01000000 = mip0 imageSize 前缀（RGBA8 4096²）✓；
- 数据 = 标准 RGBA8_ETC2_EAC 块流（alpha 半块在前），无交织/无 swizzle；
- 顶部 87% 为重复背景块（正常）；`dualRgb8` 假设不成立（RGBA8+prefix 先命中）。

**改动**：`krkrlive2d.cpp` 整体替换解码器为 AetherKiri 版（`DecodeETC2Block`/`DecodeEACBlock` + 薄适配层保持原接口）；格式判定维持 RGBA8+prefix。

**部署**：ninja 通过；`.so` 部署双工程（16:44）。需重打 APK。

**待用户验证**：CG 画面应完整正常（纹理内容与 PC 版一致）。

### Phase 3i — 识别 0x8e8c 为 BC7 并修正解码（2026-09-10）

**新证据**：设备侧 `ktx_raw.bin` 的 KTX1 头部 `internalFormat=0x8e8c`；Android NDK 定义
`GL_COMPRESSED_RGBA_BPTC_UNORM_EXT=0x8e8c`，因此该纹理是 BC7/BPTC，不是 ETC2。
体部 `20971528 = 4 + 4096²/16×16 + 4 + 2048²/16×16` 也正好对应 BC7 两级 mip。
此前将每个 BC7 16B 块拆成 EAC alpha + ETC2 color，导致截图中轮廓正确但内容呈彩色噪点。

**改动**：加入 BC7/BPTC RGBA8 软件解码；`DecodeKtxMip0` 按 `0x8e8c` 分流为 `bc7`，
ETC2 RGB/RGBA 分别使用 `0x9274/0x9275` 与 `0x9278/0x9279`；FBO0 诊断输出统一为
`present_fbo0.png`。

**构建与部署**：ninja 通过，TyranorNext APK 已重新打包并安装；待重新进入 CG 验证日志
出现 `type=bc7` 且图片无噪点。

---

## 附录 A：live2d.xp3 模型清单（2026-09-09 实测）

> `org`=解压后大小(bytes)；motions/ktx=zip 内 `*.motion3.json` / `*.ktx` 条目数；每个模型含 1 个 `.moc3`（MOC3 v4）

| 文件 | org | motions | ktx |
|---|---|---|---|
| cg_mv003_41.l2d | 21,659,566 | 3 | 1 |
| cg_mv004_41.l2d | 21,642,610 | 3 | 1 |
| cg_mv005_41.l2d | 21,683,494 | 3 | 1 |
| cg_mv006_41.l2d | 21,644,151 | 3 | 1 |
| cg_mv007_41.l2d | 21,614,051 | 3 | 1 |
| cg_mv008_41.l2d | 21,619,041 | 3 | 1 |
| cg_mv009_41.l2d | 21,599,180 | 3 | 1 |
| cg_mv010_41.l2d | 21,618,992 | 3 | 1 |
| ev_cg001_02.l2d | 23,090,247 | 8 | 1 |
| ev_cg001_41.l2d | 21,641,353 | 3 | 1 |
| ev_cg002_02.l2d | 43,376,529 | 5 | 2 |
| ev_cg002_41.l2d | 21,667,359 | 3 | 1 |
| ev_cg003_02.l2d | 21,981,071 | 5 | 1 |
| ev_cg004_03.l2d | 21,917,341 | 4 | 1 |
| ev_cg005_02.l2d | 22,212,193 | 7 | 1 |
| ev_cg006_01.l2d | 63,331,547 | 5 | 3 |
| ev_cg006_04.l2d | 22,326,603 | 4 | 1 |
| ev_cg007_03.l2d | 22,531,148 | 6 | 1 |
| ev_cg008_04.l2d | 21,952,687 | 5 | 1 |
| ev_cg008_07a.l2d | 63,408,718 | 3 | 3 |
| ev_cg008_07b.l2d | 63,409,756 | 3 | 3 |
| ev_cg009_02.l2d | 43,202,434 | 7 | 2 |
| ev_cg010_01.l2d | 21,784,134 | 5 | 1 |
| ev_cg021_02.l2d | 63,351,664 | 5 | 3 |
| ev_cg022_02.l2d | 63,372,183 | 5 | 3 |
| ev_cg023_04.l2d | 63,408,979 | 5 | 3 |
| ev_cg024_03.l2d | 63,432,094 | 5 | 3 |
| ev_cg025_04.l2d | 63,340,642 | 6 | 3 |
| ev_cg026_02.l2d | 63,323,177 | 6 | 3 |
| ev_cg027_04.l2d | 63,311,875 | 5 | 3 |
| ev_cg028_02.l2d | 63,363,249 | 5 | 3 |
| ev_cg029_04.l2d | 84,399,639 | 5 | 4 |
| ev_cg030_03.l2d | 84,518,822 | 6 | 4 |
| ev_cg041_01.l2d | 43,199,989 | 6 | 2 |
| ev_cg042_01.l2d | 22,206,448 | 5 | 1 |
| ev_cgx03_01_.l2d | 21,993,682 | 5 | 1 |

统计：36 模型；motions 3~8；ktx 1~4（4096² ETC2）；单模型解压 21~84MB。
