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