# Live2D 动态 CG 黑屏修复计划

> 关联主计划：[Live2D动态CG移植计划.md](./Live2D动态CG移植计划.md)（Phase 3a 离屏渲染验证段）
> 关联游戏：yanyun6krkr（动态 CG 场景黑屏，仅对话框可见）
> 日期：2026-09-09　设备：HONOR MAA-AN10（Adreno 740，GLES 3.2）

**执行状态**：fix7 真机通过（2026-09-09 17:05）：`pixels: opaque=1387974 lit=1325903
maxAlpha=255`，离屏自检 PNG（`savedata/live2d_dbg.png`，4.3MB）已有完整 CG 内容。
**游戏画面仍黑屏** = 离屏渲染管线已通，但模型未接入 KAG 图层（`krkrgles` 桥缺失，
属主计划 Phase 5/6 范围），详见 §六。
**fix8（motion 分组真实查询 + 播放状态机）已部署**：17:20 真机日志确认 `motionGroups=1
group[0]="" count=6`（真实值已生效），但**游戏仍不调用任何 Live2DModel 播放方法** →
模型不是靠 Live2DModel 接口驱动。**fix8b（krkrgles 全方法日志）17:32 判读**：CG 播放
期间游戏每帧仅调 `GLESAdaptor::makeCurrent`（~120Hz），其余桥方法零调用 →
游戏从未进入“请绘制”分支。下一步路线 A（引擎级 makeCurrent→FBO→图层桥）或
路线 B（场景/脚本取证）见 §七，**待用户决策后继续**。

## 一、症状与日志证据

进 `sc_4_041_01h` 动态 CG（`ev_cg041_01.l2d`）后画面全黑，仅对话框正常。

日志关键序列（`logcat`，`krkrwgpu3-live2d`）：

```text
16:36:26.256  scenario hit: sc_4_041_01h.txt.scn -> patch2.xp3>sc_4_041_01h.txt.scn
16:36:27.293  Live2DModel.load id=1 storage=ev_cg041_01.l2d bytes=43199989
16:36:27.320  Live2DModel.container id=1 entries=12 moc3=1 ktx=2 motion3=6
16:36:27.320    ktx ev_cg041_01.4096/texture_00.ktx internalFormat=0x8e8c 4096x4096 mips=2
16:36:27.338  Live2DModel.core id=1 params=152 parts=98 drawables=282 canvas=1920x1080 ppu=2816
16:36:27.586    pixels: opaque=0 lit=0 maxAlpha=0 drew=112/282   <-- 决定性证据
16:36:27.609  Live2DModel.debugRender id=1 saved 1920x1080 image
16:36:29~35  仅 GLRender present 帧率日志，无任何 Live2DModel.render/progress 输出
```

## 二、根因分析（结论先行）

### 2.1 离屏自检读回全空 → 几何体被整体裁剪（主因）

`pixels: opaque=0 lit=0 maxAlpha=0 drew=112/282` 说明 112 个 drawable 都提交了
`DrawMesh`，但离屏 target 上**没有任何像素被写入**。注意该行统计的不是"光栅化命中"，
只是"提交次数"。

排除法：

- **不是贴图问题**：软件 ETC2 解码器（`ETC2DecodeBlock`）对每个像素强制写
  `o[3]=255`。只要三角形光栅化命中，读回 alpha 必然 > 0。maxAlpha=0 ⇒ 无任何片元落盘。
- **不是解析问题**：container / model3 / moc3 全部解析成功，2 张贴图非空。

直接原因：**坐标空间不匹配**。

- 后端 mesh 顶点着色器把传入坐标**原样当 NDC/裁剪坐标**：
  - GLES：`gl_Position = vec4(aPos.xy, 0.0, 1.0);`（`TVPCompositor.cpp`）
- 引擎内所有其它 `DrawMesh` 调用方都先归一化到 [-1,1]（中心原点）：
  - `DrawDeviceD3D.cpp` 仿射四边形：`cx / tw * 2.f, cy / th * 2.f`
  - 全屏过渡四边形：直接传 `±1.f`
- 而 `DebugRenderPng` 把 Cubism 像素坐标 + 包围盒居中后的结果（x,y 达
  0~1920 / 0~1080）**原样喂给 DrawMesh** → 顶点全部落在裁剪体之外 → 三角形被整体
  剔除 → target 保持 `ClearTarget` 后的全透明 → PNG 全黑。

修复= 调用侧做像素 → mesh 坐标（NDC）映射，**不动后端契约**（后端 shader 是共享的，
改了会破坏 emoteplayer / DrawDevice 等已工作路径）。

### 2.2 游戏画面仍黑屏（次级，非本次离屏自检范围）

`Live2DModel.render` 仍为 Phase 0 no-op；CG 播放段日志无 `render/progress` 输出，
说明 KAG 图层集成（主计划 Phase 5）尚未接入。即使 2.1 修好，游戏内也不会有画面。

**顺序**：先让离屏自检 PNG 出内容（本计划）→ 再按主计划 Phase 3/5 接图层显示。

### 2.3 次要隐患：`internalFormat=0x8e8c` 存疑

`0x8e8c` 不是 ETC2 的真实 GL 枚举（`GL_COMPRESSED_RGB8_ETC2 = 0x9274`，
`GL_COMPRESSED_RGBA8_ETC2_EAC = 0x9278`）。此前 `glCompressedTexImage2D` 直传返回
`err=0x501 (GL_INVALID_VALUE)` 即为驱动不认该 internalFormat 的表现。
软件解码本身绕开了驱动校验，但解码结果颜色是否正确的**尚未被验证过**（因为 2.1
的裁剪问题把一切都掩盖了）。坐标修复后若颜色异常，需回头核对 KTX 数据是否真为 ETC2。

## 三、修复方案（Phase 3a-fix5）

### 修改点 A：`DebugRenderPng` 顶点映射为 mesh 坐标（✅ 已实施）

文件：`cpp/plugins/krkrlive2d.cpp`（`DebugRenderPng` 顶点拼装处）

- 像素坐标 → NDC（引擎 mesh 空间，参照 `DrawDeviceD3D.cpp` 公式）：
  - `nx = (x / w) * 2 - 1`
  - `ny = 1 - (y / h) * 2`
  - 其中 x,y 取 bbox 居中后的像素位置（ox/oy 逻辑保留，坐标原点平移不受影响）。
- UV 通道（第 3/4 分量）不变。
- **Y 轴向需实测确认**：若 PNG 上下颠倒，将 `ny` 改为 `(y / h) * 2 - 1`
  （复用 ox/oy 的 y 平移镜像），以截图/读回为准。

期望结果（对照 2.3 排除法）：

```text
pixels: opaque=XXXX lit=XXXX maxAlpha=255 drew=112/282
```

且 `savedata/live2d_dbg.png` 出现模型轮廓。

### 修改点 B（可选，验证用）：解码正确性直读

在修复 A 前可单独用**不经过 DrawMesh** 的方式落盘 mip0 解码 RGBA PNG
（复用 `SaveRGBA_Png`），用 `lit`/肉眼确认 ETC2 解码颜色正确，把"贴图是否真 ETC2"
与"DrawMesh 是否画上"两个变量彻底解耦。

### 修改点 C（后续）：游戏内上屏

按主计划 Phase 3/5 走：离屏 target 渲染 → 回读/纹理回填 KAG AffineLayer 图片缓冲
（参照 `emoteplayer` 的 target + LockTarget 路径），`Live2DModel.render` 由 no-op 改
为逐帧绘制。**不在本次修复范围**，仅列顺序。

### 修改点 D（Phase 3a-fix6）：attribute location 显式绑定 + 管线探针（✅ 已实施）

**问题**：fix5 后仍 `opaque=0 lit=0 maxAlpha=0`。排查发现：

- `TVPCompositor.cpp` 的 `EnsureMeshProgram()`/`EnsureLayerProgram()` 使用 GLSL ES 1.00
  （`#version 100`），但**未在 link 前 `glBindAttribLocation`**——ES 1.00 的 attribute
  location 不由声明顺序保证，若驱动把 `aTexCoord` 分到 location 0，`aPos` 会读到 UV，
  几何立刻失效（两个属性同尺寸，交换后仍“自洽”，无法靠报错发现）。
- 修复：两个程序 link 前显式 `glBindAttribLocation(prog,0,"aPos")` /
  `glBindAttribLocation(prog,1,"aTexCoord")`。

**新增诊断（下次真机日志直接二分）**：`DebugRenderPng` 现在依次输出

```text
bbox raw: x=[..,..] y=[..,..] span=..x.. ox=.. oy=..   // 模型几何原始范围/平移
probe: opaque=N lit=N maxAlpha=N                       // 全屏白色四边形（NDC±1）回读
pixels: opaque=N lit=N maxAlpha=N drew=112/282          // 模型最终回读（原有）
```

判读：

- `probe` 也为 0 → 离屏 DrawMesh 管线整体不工作（shader/FBO/状态），与模型无关；
- `probe` 正常而 `pixels` 为 0 → 问题锁定在模型几何/UV/索引（对照 `bbox raw`
  看顶点量级是否远超画布、或绕序/退化）；
- `pixels` 正常（maxAlpha=255、lit 大）→ 管线通，进入朝向/配色验证。

### 修改点 E（Phase 3a-fix7）：Cubism 归一化坐标 → 中心等比放大（✅ 已实施）

fix6 探针（`probe: opaque=2073600 maxAlpha=255`）证明离屏 DrawMesh 管线完好且 attribute
绑定已生效；`bbox raw: x=[-0.4,0.4] y=[-0.3,0.3] span=0.8x0.6` 证明模型顶点是**归一化
小坐标**。此前把 span 0.8 直接当像素平移，内容只有不足 1px，三角形小于 1px → 光栅化
一个片元都不产生。

修复（`DebugRenderPng`）：先按包围盒中心做**等比放大**再平移至画布中心，
scale = `min(w/spanX, h/spanY)`（contain），随后仍走 像素→NDC：

- `px = (x - cx) * scale + w/2`
- `py = (cy - y) * scale + h/2`（模型空间 y 向上 → 画布像素 y 向下）

## 四、验证步骤

1. 修改 A 后重新编译 `.so` → 部署 TyranorNext → 启动 yanyun6krkr 进入 `sc_4_041_01h`。
2. 检查 `logcat`：
   - ✅ `pixels:` 行已变 `opaque=1387974 lit=1325903 maxAlpha=255`（fix7，17:05）；
   - probe 全屏 2073600 → 离屏 DrawMesh/FBO/回读全通。
3. ✅ `savedata/live2d_dbg.png`（4.3MB）已含完整 CG 内容。
4. **游戏画面仍黑屏**（模型未上屏，见 §七）。
5. 回归：M2 / DRACU-RIOT / 7days 冒烟（动态 CG 之外场景不应受影响）。

## 五、风险与待确认

| # | 风险 | 说明 |
|---|------|------|
| 1 | KTX internalFormat 0x8e8c 存疑 | 坐标修复后颜色若花/乱，需确认数据实为 ETC2 RGB（对照 0x9274/0x9278 或与官方解码比对），必要时改解码器分支 |
| 2 | Y 轴朝向 | 引擎 mesh 空间 Y 向约定以实测为准；修改点 A 预留翻转开关 |
| 3 | multiply color 语义 | Cubism drawable 默认 MC=1，当前 `GetDrawableMultiplyColors()` 为空时兜底 {1,1,1,1}，需在自检 PNG 出图后抽查染色部件 |
| 4 | 游戏内黑屏的彻底解除依赖图层集成 | 本计划只保证离屏自检管线通；上屏属主计划 Phase 3/5 范围 |

## 六、参考代码位置

| 位置 | 说明 |
|------|------|
| `cpp/plugins/krkrlive2d.cpp`（~495~522） | 顶点 interleave 与 DrawMesh 调用（当前传像素坐标） |
| `cpp/plugins/krkrlive2d.cpp`（`ETC2DecodeBlock`） | 软件解码，恒写 alpha=255（据此排除贴图因素） |
| `cpp/core/render/TVPCompositor.cpp`（mesh shader ~814/861；DrawMesh ~1415） | 后端契约：坐标原样入 NDC，stride 4 浮点 (x,y,u,v) |
| `cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp`（387~392 / 626~631） | 正确调用范例：像素→`/w*2` 归一化、全屏 ±1 |
| `cpp/plugins/emoteplayer/emoterunner.cpp`（760~818） | target + DrawMesh 的离屏路径参照 |

## 七、游戏内上屏缺口（krkrgles 桥）与下一步

**结论（fix5~fix7 迭代后定案）**：模型渲染管线已通（离屏自检满帧输出），黑屏的剩余
环节是 **Live2D 内容从未进入游戏图层**：

- 日志全程无 `Live2DModel.render/progress`、无 `krkrwgpu3-gles` `entryUpdateObject`
  输出 → 游戏侧 Live2D 的逐帧驱动没有启动。
- 游戏 `AffineSourceLive2D.tjs`（TJS2 字节码字符串表）引用整套
  `Live2DAdaptor / Live2DDevice / drawAffineGLES / glesCopyLayer / entryUpdateObject`
  API，由 `krkrgles.dll`（GLESModule/GLESAdaptor/OGLDrawDevice）承担图层桥接。
- 本工程 `cpp/plugins/krkrgles.cpp` 目前是 **no-op 兼容层**（228 行，全部返回
  true/0），不产生任何画面，也不驱动模型更新。

**PC/原版参考架构**（AetherKiri 源码已就位于
`/Users/weiss/opencode/AetherKiri/cpp/plugins/`）：

- `krkrgles.cpp`（2664 行，真实实现）通过 `extern Live2DRenderTarget g_live2dRenderTarget`
  （krkrlive2d 发布其内部模型 FBO）→ `glesCopyLayer/glesDrawLayer/drawAffineGLES`
  把该 FBO 拷入 KAG 图层纹理完成上屏；`entryUpdateObject` 注册每帧更新对象。
- `krkrlive2d_stub.cpp` 给出 Live2DModel/Live2DDevice/Live2DMatrix 完整方法面
  （与我们已注册的 62 方法面同构）。

**下一步实现建议（属主计划 Phase 5/6）**：

### fix8：motion 分组真实查询 + 播放状态机（✅ 已实施并部署 2026-09-09 17:1x）

**目的**：游戏初始化会查询 motion/expression 计数与名称，若全部为 0/空，脚本可能认为
模型无动画而**放弃 Live2D 分支**（症状：`load` 后连 `render/progress` 都不出现）。
让查询返回 model3.json 的真实分组，游戏才有机会继续走播放流程。

**改动文件**：
- `cpp/plugins/krkrlive2d.cpp`（loadCb 缓存 `ms.motions` → `motions_`；新增 arm64
  回调 `motionGroupCountCb/motionGroupNameCb/motionCountCb/motionNameCb/startMotionCb/
  stopMotionCb/isPlayingCb/currentMotionsCb`；注册表按 `#if __aarch64__` 切换）。
- 数据源：`Live2DContainer::ModelSetting.motions`（model3.json `FileReferences.Motions`
  分组：组名 → `motions/*.motion3.json` 文件引用），随 `load()` 缓存进模型实例。

**方法语义（本阶段）**：
| 方法 | 行为 |
|---|---|
| getMotionGroupCount / Name(i) | 返回真实组数/组名 |
| getMotionCount(group) / Name(group,i) | 返回组内文件数 / 基底名（去目录与 `.motion3.json`） |
| startMotion | 记录当前播放（arg0=组名/索引 → group+motion 索引），并转储前 6 个参数类型便于确认 PC 调用形态 |
| stopMotion / isPlaying / getCurrentMotions | 状态复位 / `playing_≥0` 判定 / 空数组+日志 |

### fix8b：krkrgles 全方法调用日志（✅ 已部署，17:32 结果已判读）

**判读结论**：CG 播放期间游戏**每帧 ~120Hz 只调用 `GLESAdaptor::makeCurrent`**
（call#1~8 后 #400），`capture/glesCapture/copyLayer/glesCopyLayer/drawLayer/
glesDrawLayer/drawAffine/drawAffineGLES/render/glesEntry/entryUpdateObject/…`
**全部零调用**；Live2DModel 亦无 render/progress/motion 调用。
AetherKiri 真实实现中 `makeCurrent` 本身也是 no-op（绘制在 capture/copyLayer/
模块 fbo 合成等路径）→ 游戏侧“请画图”的调用在本工程从未发生。

**推论**：黑屏不再是“渲染管线”或“API 返回值”问题，而是游戏初始化后**没有进入
任何会触发绘制的调用分支**。要让它出画面只剩两条路线（二选一，需用户决策）：

- **路线 A（引擎桥，重）**：按 AetherKiri 语义在本工程补齐“makeCurrent 时把已加载
  模型渲染进常驻 FBO → 合成进 KAG 图层”的引擎级桥（需给 TVPCompositor 增加
  “绑定当前帧缓冲/把 Target 纹理拷入默认 FBO”等后端能力，改动属 Phase 6 全量）。
  之后游戏脚本每次 makeCurrent 即出画面。风险：图层次序/矩阵语义需逐一对。
- **路线 B（取证，轻）**：拉取 `sc_4_041_01h.txt.scn` 场景文本 + 对
  `AffineSourceLive2D.tjs` 字节码做成员引用次序还原，确认游戏期望的调用序列
  （哪些分支在什么条件下才调 capture/render），避免在错误假设上做引擎改造。

**建议顺序**：先 B 取证（成本低、一次 adb 即可），据实决定 A 的范围。

### fix9：motion3.json 播放（待 fix8 验证后实施）

- 解析被选 motion3.json（`CubismMotion` 曲线：`Parameters/Id/FadeInTime/FadeOutTime`、
  `Curves/Time/Value`）→ 自研插值器按帧推进 `core_.SetParameterValue`；
  每帧在 `progress()` 中：推进时间→采样曲线→写参数→`core_.Update()`。
- `progress(delta)` 的 delta 单位以真机日志为准（先按秒/毫秒打印一次实际值）。
- 验收：CG 中角色开始动作；调试自检 PNG 逐帧变化。

### fix10：krkrgles 上屏桥（Phase 5/6，最大块）

- 参考：`/Users/weiss/opencode/AetherKiri/cpp/plugins/krkrgles.cpp`（2664 行真实实现，
  `g_live2dRenderTarget` FBO ↔ `glesCopyLayer/glesDrawLayer/drawAffineGLES` ↔ KAG 图层）。
- 本工程 `cpp/plugins/krkrgles.cpp` 现为 no-op（228 行）；改法：把 fix7 已验证的
  离屏 `Target` 固化为常驻 `g_live2dRenderTarget`（colorTex），实现
  `glesCopyLayer` 把该纹理拷入 KAG 图层（复用 TVPCompositor Target/纹理体系；
  AetherKiri 的 Layer 语义需逐一对到本工程 `AffineSourceGLES/LayerEx`）。
- 验收：CG 场景出现模型画面；朝向/位置按图层矩阵校正；回归冒烟。
- 若 fix8 验证发现游戏未进入播放驱动，先补“每帧驱动”日志插桩定位，再动 fix10。

**风险**：游戏 TJS 为编译字节码，无法直接读源码；AetherKiri 引擎内部
（LayerImpl/RenderManager）与本工程（TVPCompositor/插件后端）不同，桥接实现需逐一对
语义，属于主计划的较大工作量。
