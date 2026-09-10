# Live2D 动态 CG 上屏异常 — 诊断与修复记录

> 日期：2026-09-10（第二轮，真机反馈后）
> 场景：`sc_4_041_01h`（模型 `ev_cg041_01.l2d`）
> 真机反馈：①比例大小与位置异常 ②并非动态、点击无效 ③对话框消失 ④CG 素材不完整/漏缺

---

## 1. 离线复现（本轮新增的关键工具）

用官方 Cubism Core 6.0.1（macOS arm64）+ 真机 dump 的 moc3/KTX，自写软件光栅器
（`/tmp/bc7rev/refrender.cpp`、`ref2.cpp`、`e2e.cpp`）离线复现了真机画面，判定标准
不再依赖反复烧机：

| 复现条件 | 结果 |
|---|---|
| 旧映射（顶点包围盒铺满）+ 无遮罩 + 仅 alpha/乘性 | **与真机截图同形**：黑八边形残块、内容偏移、比例失真 |
| 画布映射（ppu + 画布原点）+ 遮罩 + 官方三混合 | **满屏完整 CG**，无残块、无缺件 |
| 修复后插件逻辑（e2e.cpp 复刻 CanvasMap/遮罩/混合码/SW BlendPixels） | 与参考图差异 **0.114%**（仅边缘抗锯齿），无绿色占位区 |

结论：**纹理解码与模型数据本身正确**，问题全部在集成层。

## 2. 根因与修复

### 2.1 比例大小与位置异常 —— 映射公式错（已修）
旧代码用「所有 drawable 顶点包围盒」铺满目标：
```cpp
scale = min(w/spanx, h/spany);  px = (x-cx)*scale + w*0.5
```
实测该模型顶点 span=0.848×0.568（单位），但**画布**只有 0.682×0.384 单位
（1920×1080 px，ppu=2816），包围盒比画布大 24%/48%，且原点在画布中心而非包围盒中心。

**修复**：`live2d_core` 暴露画布原点（`csmReadCanvasInfo.originPx`）；新增
`CanvasMap`（`MakeCanvasMap`）按 `px=originX+u*ppu*sx`、`py=originY-v*ppu*sy` 映射
（`sx=targetW/canvasPxW`）。离线逐点比对与参考实现 **max diff 0.000000 px**。

### 2.2 CG 素材不完整/漏缺 —— 遮罩 + 混合（已修）
- 该模型 282 个 drawable 中 24 个带遮罩（可见者 14 个），是 CG 构图的一部分（挖洞/裁切）。
  旧代码虽已开始画遮罩，但**遮罩缓冲的混合码沿用了 drawable 自身 blend**、且每个带遮罩
  drawable 都新建一次 1920×1080 target。
  **修复**：新增 `BuildDrawableMask`——遮罩统一按 PMA-normal 绘制、**按帧复用一个
  mask target**（原来每 drawable 一个，14 个 drawable → 每帧 14 次 1920×1080 分配）。
- 混合模式：官方语义是**预乘 alpha**
  （Normal `ONE/ONE_MINUS_SRC_ALPHA`、Add `ONE/ONE`、Mul `DST_COLOR/ONE_MINUS_SRC_ALPHA`），
  旧后端只有非预乘 alpha 与一个自造乘性式。
  **修复**：后端新增网格混合码 `MBC_PMA_NORMAL/ADD/MUL (30/31/32)`（GL 的
  `SetBlendMode` + 片元 `premultiply` uniform；SW 的 `BlendPixels` 同步实现），
  `DrawDrawableMesh` 按 `csmGetDrawableBlendModes` 映射。
- 离线验证：修复后与参考图仅 0.114% 差异（边缘抗锯齿），且原本的**绿色占位区消失**。

### 2.3 对话框消失 —— 窗口贴图被劫持（已修）
旧 `CompositeToScreen` 把 `spr->texture.swTexture` 换成自己的 Target 句柄（零拷贝挂钩）。
但 GL 后端 `UpdateWindowTexture()` 走 `FindTexture(handle)`，**Target 句柄不在
Textures 表里**（`TVPCompositor.cpp:1138`）→ 合成器此后每帧写入对话框/背景的更新
**被静默丢弃**，画面停在挂钩那一刻的快照。

**修复**：不再改写 sprite 句柄。新增 `TVPSetOverlayPresentHook`——合成器画完
currentSprite 与 overlay 后，把 currentSprite 的实际矩形（含 letterbox/缩放）交给插件；
插件把模型画进**独立 target**（每帧 `ClearTarget(true)` 重画），再用
`DrawWindowTexturePremultiplied` 叠加。游戏对窗口贴图的更新通道由此保持完好。

### 2.4 并非动态、点击无效（动态已修；点击部分待图层桥）
- 旧 `startMotion` 只记录索引，无驱动；`progress`/`render` 为空实现。
  **修复**：新增 `AdvanceMotion()`（每帧在合成时按 `TVPGetRoughTickCount` 推进时间 →
  采样曲线写参数 → `core_.Update()`），`startMotion` 改为真正切换动作
  （`PlayMotionAt`，含分组→索引展开）；未收到 `startMotion` 时默认播放第 0 条，
  保证动态 CG 待机动作是动的。
- **贝塞尔求值漏起点项**（`EvalMotionCurve`）：x 只有三点式却漏 `(1-u)³·P0`，而 y 带 P0，
  自相矛盾。用游戏真实曲线（`l2d_motion_1.json` ParamAngleX）验证：修复前整段最大偏差
  **10.38**（参数范围 0~30），修复后 **0.0003**。
- **点击仍待图层桥**：游戏的触摸判定（`AffineSourceLive2D.checkTouch`）依赖
  `drawAffineGLES`/`captureScreen` 等图层桥，本工程 `krkrgles.cpp` 这些方法仍是空壳。
  本次叠加方案已让模型可见，但游戏侧命中区仍未建立 → 列为本轮未完成项（见 §3）。

### 2.5 上一轮遗留（已修）
- **BC7 三分区表 `kBC7P3` 28/64 项错误 + `kBC7A3a[32]` 应为 8**：与 `bcdec.h`、`bc7enc.cpp`
  两个独立参考逐项核对修正；修正后 **40 万随机块与参考 0 差异**（修前 26,024 块不一致）。
  对真实素材影响：`ev_cg006_tex00` 有 0.37% 块用三分区，修前 846/1,048,576 块解错。
- **PNG IEND 块 CRC 写 0**（`crc32(buf,NULL,0)` 返回 0）→ 补 `if (data && size)`；
  `TVPCompositor.cpp` 与 `krkrlive2d.cpp` 两处都改。已验证 IEND CRC = 0xAE426082。

## 3. 第一轮未完成项（部分已在第 4 节修复）

1. **点击（触摸判定）无效**：需补 `krkrgles` 图层桥（`entryUpdateObject` /
   `drawAffineGLES` / `glesCopyLayer`），让游戏图层里有真实内容，`checkTouch` 才有意义。
   本轮未做（改动大，且需先确认真机是否仍需要——叠加方案下模型已可见）。
2. **反向遮罩（`csmIsInvertedMask`）暂按普通遮罩处理**：本模型里有 4 个可见 drawable 带该
   标志；离线开启反向语义会把 atlas 的绿色占位区暴露出来（真机截图亦无此色），故先置
   `false`。后端 `SetMaskInverted` 能力已就绪，待有 PC 版逐帧对照再启用。
3. **`ScreenColors`（drawable 第二乘色）未处理**：本模型可见 drawable 的 screen 分量均为 0，
   暂不影响；通用性需补。
4. **软件后端叠加路径**：`DrawWindowTexture` 只接受其自有贴图句柄，已加回读上传兜底
   （`g_overlayTex`），未在真机 SW 渲染下验证。
5. 诊断输出仍在（`present_fbo0.png`、`live2d_cg60.png`、`live2d_dbg.png`、纹理 dump），
   定位完成后应清理。

## 4. 第二轮真机反馈（2026-09-10 晚）与修复

真机反馈：对话框被 CG 盖住（应最顶层）、CG 仍缺部分素材。用设备侧 dump 定位：

### 4.1 对话框被盖 —— 模型画在了场景之后（已修）
设备 `savedata/live2d_dbg.png`（设备自己渲染的模型）显示模型**自带大片透明区**
（alpha=0 占 12.9%），说明模型是"CG 层"，游戏把该区域在 KAG 场景里留空。
正确层序是**模型在下、场景（含对话框）在上**。
**修复**：新增 `TVPSetUnderlayPresentHook`——在画 currentSprite **之前**调插件叠加模型；
场景精灵改用直通 alpha 混合（`DrawWindowTextureStraightAlpha`）盖在其上，
场景不透明处（对话框）自然盖住模型、透明处露出模型。

### 4.2 CG 缺素材 —— 背景板整片丢失（已修，根因是引擎缺陷）
对比设备 `live2d_dbg.png` 与离线复现：**不透明区域逐像素一致（差 0.46%），
但设备有 12.9% 区域全透明**，且形状是整块画布级别。逐 drawable 归因发现：
缺失区域与**渲染顺序第一个 drawable**（`d=244 ArtMesh427`，覆盖全画布的背景板）吻合；
离线实验"跳过该 drawable"后与设备的吻合度从 84.5% 提升到 **95.4%**。

**根因**：GL 后端 `CreateTarget()` 创建 FBO 后**把新 FBO 留在绑定状态**。插件先
`SetTarget(颜色target)`、随后 `CreateTarget(遮罩target)`，于是**第一个 drawable
被画进了遮罩缓冲**并丢失；后续 drawable 因 `SetTarget` 被重新调用而恢复正常。
（首个 drawable 恰为背景板 → 背景整片消失。）
**修复**：`CreateTarget()` 保存并恢复调用前的 FBO 绑定（`TVPCompositor.cpp`）。

### 4.3 模型被 GC —— 每帧只能推静态缓存帧（已修）
日志 914 帧全部是 `composite cached`、**零次 `composite model`**：模型对象在
`load()` 后约 90ms 即被脚本 GC 回收，`g_activeLive2D` 置空，之后一直用
`DebugRenderPng` 缓存的静态帧（固定姿势）上屏——画面自然不动。
**修复（第二轮）**：`load` 改为带 `objthis` 的回调（`loadRetainCb`），用 ncbind 原生
`setSticky()` 把 native 实例交给插件托管（GC 不销毁），`g_activeLive2D` 得以常驻；
换场景加载新模型时回收上一个 sticky 实例（其 TJS 对象已不可达），避免 GPU 资源泄漏。

### 4.4 第三轮真机反馈（23:51）与修复

反馈：对话框消失、CG 仍不动、缺两个素材（舌/性器）。

**已确认的数据**：
- 模型渲染（`live2d_dbg.png`）与离线复现**逐像素一致**（差异 0.42%，仅朝向翻转），
  说明 FBO 绑定修复生效、模型侧渲染正确；`d=244` 全屏背景板已恢复。
- 上屏画面（`present_fbo0.png`）与模型渲染**大面积不同**（81%）→ 场景确实在绘制，
  但**对话框未见**。
- 日志 `composite cached` 仍在 → sticky 之前模型仍被 GC（本轮已修）。

**根因（对话框消失）**：underlay 钩子（画模型）会切换 GL program/VAO/VBO/深度/视口状态，
而紧随其后的**场景精灵绘制 `DrawWindowTextureEx` 假定 `GL_BaseSet` 的状态仍有效**，
于是场景（含对话框）在错误状态下绘制/被覆盖。
**修复**：`DrawWindowTextureEx` 显式恢复窗口四边形所需的全部 GL 状态
（`glUseProgram(krkrsdl3_program)`、VAO/VBO/EBO、`glDisable(GL_DEPTH_TEST)`、
`glBindFramebuffer(0)`、按 `WinWidth/WinHeight` 重设视口）。

**关于"缺素材"**：离线对 `mv041_01r2s` 采样 t=5.9915（=Duration/2）与设备渲染**完全一致**；
`Param53 勃起`（0..1，默认 0，**不被任何 motion 驱动**）置 1 也不改变该帧画面，
说明这两项素材由**动作时序**决定，而画面因模型被 GC 停在静态帧、动作不再推进 →
素材自然不会出现。**随 sticky 修复（模型常驻 → 每帧 `composite model` → 动作推进）应一并解决。**

**诊断（本轮新增，一次性）**：`Live2DUnderlayPresentHook` 首次触发时把**游戏自己的场景贴图**
（未叠模型）渲染到离屏 target 并落盘 `savedata/scene_only.png`，同时输出
`scene dump: WxH alpha==0 X% alpha==255 Y%`——用于最终判定场景在 CG 区域是否留有透明洞，
以确认模型应画在场景之下（underlay）还是之上（overlay）。

### 4.5 第四轮真机反馈（00:41）与最终修复

反馈：对话框回来了、模型在动（`drawables` 每帧变化），但 **CG 区域变成纯黑**。

**决定性证据（新增的 scene dump 诊断）**：`scene dump: 1920x1080 alpha==0 0.0% alpha==255 100.0%`
——游戏给我们的场景贴图**完全不透明**，并**用纯黑占位标记 Live2D CG 层所占区域**
（实测该区域 92% 为纯黑，而底部对话框 UI 条纯黑占比 0%）。因此：
- 模型画在场景**之下**（原 underlay）→ 被不透明黑盖住 → CG 区域全黑；
- 模型画在场景**之上**（原 overlay）→ 盖住对话框。

**最终修复**：保留 underlay 顺序（模型在下），但场景改为**「纯黑视为透明」**绘制
（片元 `discard` 纯黑像素）：
- 新增后端接口 `DrawWindowTextureKeyedBlack()`（GL 片元着色器 `keyBlack` uniform，
  SW 后端逐像素混合），合成器在 underlay 路径下改用它绘制场景贴图；
- 新增 `TVPSetUnderlayPresented(bool)`：**仅当钩子本帧确实画了模型**时才启用黑键，
  避免普通场景的黑色区域被误判为透明；
- 阈值取纯黑 ≤6/255（实测 UI 条 0% 命中、CG 占位区 92% 命中，安全）。

**本轮同时完成的清理**：
- `loadRetainCb` 用 `setSticky()` 让模型常驻（GC 不销毁），并在换场景加载新模型时
  回收上一个 sticky 实例，避免 GPU 资源随切换累积泄漏；
- 每帧日志节流（`composite` / `draw masks`：首 3 次 + 每 300 次），便于后续读 logcat。

### 4.6 第五轮真机反馈（00:53）与对话框合成修正

反馈：**CG 与动画均正常**（`composite model` 每帧执行、`drawables` 随动作变化），
但**对话框背景变成不透明黑**，应为"半透明叠在 CG 上"。

**根因**：游戏提交给我们的场景贴图**已经把半透明对话框压到纯黑背景上**
（纯黑即 Live2D CG 层的占位区）。因此"纯黑视为透明"（`discard`）只能让**完全纯黑**
的部分露出模型；对话框本身是"白×α 压在黑上"形成的浅灰，不会被判为透明，于是被当作
不透明内容整片覆盖 → 看上去对话框背景是实心的。

**修复**：把场景的合成方式从「黑键抠除」改为**滤色（screen）**：
```
dst = src + dst*(1-src)
```
- 纯黑占位区（src=0）→ `dst = 模型`：CG 完全可见；
- 半透明对话框（src = 白×α）→ `dst = α + (1-α)·模型`：对话框主导、底下的 CG 透出，
  正是"半透明叠在 CG 上"的效果（数学上等价于 `screen(α, CG)`）。

实现：后端接口 `DrawWindowTextureScreen()`（GL `glBlendFuncSeparate(GL_ONE,
GL_ONE_MINUS_SRC_COLOR, ...)`；SW 后端逐像素 screen 混合），仅在本帧确实画了模型时启用。

### 4.7 第六轮真机反馈（01:04）与两处修正

反馈：模型与对话框均正常，但 ①对话框**整体偏透**、文字发虚；②完整播完仍看不到舌/性器。

**① 对话框偏透（已修）**：screen 公式把 `src.rgb` 当作不透明度，但游戏提交的场景是
「对话框 **× α** 压在纯黑上」，即 `src.rgb = α·颜色 < α`，于是透出的 CG 比设计值多，
对话框整体发虚。
**修复**：改用 `α ≈ max(src.rgb)` 反推不透明度（对话框接近白色），
合成回到标准 alpha：`out = src.rgb + dst·(1-α)`。数学核对：
纯黑占位区 α=0 → 完全露出模型；85% 白对话框 → `0.85 + 0.15·模型`；纯白 → 完全不透明
（文字清晰）。GL 片元着色器加 `dialogAlpha` uniform，SW 后端同步。

**② 舌/性器不出现（已定位两个原因）**：
- **默认动作选错**：游戏只用 `makeCurrent` 驱动、**从不调用 `startMotion`**，默认动作由插件
  选择。原实现取组内第 0 条，而该条是 2.98s 的短待机循环；场景脚本登记的是
  `ev_mv041_01r2s`（**11.983s** 完整段落）。**修复**：默认改为选**时长最长**的一条。
- **部件不透明度 API 为 no-op**：`setPart`/`setPartValue`/`getPartValue` 原为占位实现，
  而 Live2D 正是用部件不透明度显示/隐藏舌、性器这类部件。
  **修复**：`Live2DCubismCore` 增加 `GetPartOpacity/SetPartOpacity`（写
  `csmGetPartOpacities`），插件按**部件名**实现上述三个方法（arm64 分支）。

**离线核查记录**（用于排除"渲染漏画"）：
- 纹理与设备 dump **逐字节一致**（maxdiff=0）；
- `Param53/54/58`（勃起/插入等开关）不驱动任何 drawable 几何；`Param44/45 舌` 只驱动
  `op=0` 的两个部件；`Param43/41 男` 驱动 `Part120/121/122`；
- 单独移除 `Part120` 全部 drawable，画面变化 0 像素——说明当前姿势下它们被身体遮挡，
  而非渲染遗漏（真实可见性取决于动作时序）。

## 5. 未完成 / 已知残留

1. **点击（触摸判定）无效**：需补 `krkrgles` 图层桥（`entryUpdateObject` /
   `drawAffineGLES` / `glesCopyLayer`），让游戏图层里有真实内容，`checkTouch` 才有意义。
2. **反向遮罩（`csmIsInvertedMask`）暂按普通遮罩处理**：本模型有 4 个可见 drawable 带该
   标志；离线开启反向语义会把 atlas 的绿色占位区暴露出来（真机截图亦无此色），故先置
   `false`。后端 `SetMaskInverted` 能力已就绪，待有 PC 版逐帧对照再启用。
3. **`ScreenColors`（drawable 第二乘色）未处理**：本模型可见 drawable 的 screen 分量均为 0，
   暂不影响；通用性需补。
4. **SW 后端 screen 路径**：逐像素实现已就位，未在真机 SW 渲染下验证。
5. 诊断输出仍在（`present_fbo0.png`、`live2d_cg60.png`、`live2d_dbg.png`、`scene_only.png`、
   纹理 dump），定位完成后应清理。

## 6. 验收

- 离线：插件渲染逻辑与参考一致（不透明区差 0.46%）；BC7 解码 0 差异；IEND CRC 正确；
  贝塞尔 0.0003 偏差；screen 合成数学核对（纯黑处=模型、α 对话框=α+(1-α)·模型）。
- 真机（已验证）：CG 完整显示且有动画（`composite model` 每帧、`drawables` 随动作变化）。
- 构建：`ninja -C out/android-arm64 libkrkrsdl3.so` 通过；部署至 TyranorNext 与
  RinneMobile 两处 jniLibs（2026-09-11 01:24）——**需重新打包 APK 才生效**。


### 4.8 第七轮：舌/性器专项排查（2026-09-11 01:44）

对话框问题已解决。剩余"舌/性器不出现"排查记录：

**已排除**：
- 默认动作已修正（日志 `defaultMotion idx=2 duration=11.983` 确认播的是完整段落）；
- 部件不透明度传播有效：离线验证 `csmGetPartOpacities[Part120]=0 → d251.op 同步变 0`，
  说明 `SetPartOpacity` 实现正确；
- **强制把全部 98 个部件不透明度置 1，画面变化 0 像素**——证明这些 drawable 的
  不透明度并非被部件隐藏，而是受参数/变量控制；
- 单独移除 `Part120` 全部 drawable，画面变化 0 像素（当前姿势下被身体遮挡）；
- `Part53/54/58`（勃起/插入/精液）不驱动任何 drawable 几何；`Param44/45 舌` 只驱动
  两个 `op=0` 的部件（`Part33/Part65`，cdi3 名为「②表情」「①表情」）；
- `d=235 ArtMesh414`（`Part120 ●ちん` 内 order 最高者）UV 处纹理 alpha 平均 0.2、
  58 个顶点全部不透明——该 drawable 覆盖的 atlas 区域本身是空的。

**本轮改动（新增诊断 + 补全 API）**：
- `setParameterValue` / `setDiffParameterValue` 改为统一分发（同时支持下标与 id 名称），
  并加节流日志 `Live2DModel.setParameterValue idx=.. (id) = ..`——用于确认游戏是否
  通过参数驱动画面（此前这些 setter 是静默 no-op，日志看不到调用）；
- `setPart` / `setPartValue` / `getPartValue` 按部件名实现（arm64 分支）。

**下一步**：重测后查看 logcat 是否出现 `setParameterValue`。若出现 → 说明游戏确实用参数
驱动，据其 id/值定位舌/性器对应参数；若仍无 → 说明游戏依赖 `krkrgles` 图层桥
（`entryUpdateObject`→每帧回调）来设置这些参数，需补该链路（与本文件 §5 的"点击判定"
是同一块工作）。

### 4.9 第八轮：场景切换残留 + 舌/性器定论（2026-09-11 02:05）

**真机反馈**：动态 CG 播放中插入静态 CG 时两者重叠；动态 CG 结束后回普通对话仍残留叠层。

**根因**：游戏除 `load` 外**不通知我们任何状态**（日志确认零调用），模型叠加因此从不停止：
切到静态 CG 后我们仍在每帧叠加模型，`screen` 合成会加亮/透出 → 重叠与残留。

**修复**：新增场景探测 + 门控。
- 后端新接口 `WindowTextureHasBlackPlaceholder()`：把场景贴图挂临时 FBO，
  每 15 帧稀疏回读 16 行统计「纯黑≤6」占比，>35% 判定为动态 CG 场景
  （游戏用纯黑标记 Live2D CG 层区域；实测动态场景 69.5% 纯黑，
  静态 CG/普通对话显著更低）。GL 与 SW 后端均实现。
- `TVPRenderOnce`：仅当探测为动态 CG 场景时才调用 underlay 钩子叠加模型；
  否则完全不画（走普通 `drawSprite`），彻底避免重叠与残留。

**舌/性器定论（本轮离线量化）**：把舌/性器相关 drawable（d148/d153/d236/d251/d280）
从渲染中移除后逐时刻对比，贡献量 82~842 px（半分辨率 960×540），即全分辨率约
0.1% 画面——**它们确实在画，但当前姿势下几乎完全被身体遮挡**。真正让它们移入
视野的是 `Param43/41`（男）等参数，而这些参数**游戏从不设置**（日志零调用）。
结论：这不是渲染缺陷，而是缺少"游戏驱动"链路（`krkrgles` 图层桥 → 每帧回调），
与本文件 §5「点击判定」同源，需一并实施才能还原完整分镜。

### 4.10 第九轮：动态 CG 上下颠倒修复（2026-09-11 02:37）

**真机反馈**：残留问题已修复（场景门控生效）；但动态 CG 画面上下颠倒（用户描述为"旋转 180°"），
静态 CG 正常。

**量化定性**：把设备上屏画面（`present_fbo0.png` 的 CG 区域，取上 60% 避开对话框）
与设备自身模型渲染 `live2d_dbg.png`（其磁盘存储为 v-flipped，需翻回才代表真实渲染朝向）
做四种变换比对：

| 变换 | 平均差 |
|---|---|
| 不翻转 | 77.3 |
| **垂直翻转** | **38.9** |
| 旋转 180° | 72.1 |
| 水平翻转 | 80.8 |

→ 是**纯垂直翻转**（V 方向），而非 180° 旋转（水平方向并未镜像）。

**根因**：模型渲染进离屏 FBO，其颜色纹理是 **GL 原生朝向**（V=0 在底行）；
而游戏场景贴图由 CPU 上传（V=0 在顶行）。上屏四边形的 `TexCoord` 把 V=0 映射到屏幕上沿，
因此场景正确、模型上下颠倒。

**修复**：`DrawWindowTextureEx` 增加 `flipV` uniform（顶点着色器按需输出
`vec2(u, 1-v)`）；`DrawWindowTexturePremultiplied`（专用于叠加离屏 target）置位
`FlipV`，仅 GL 路径需要（SW 后端读 CPU 像素，朝向已一致）。

**验收**：需重新打 APK 后确认动态 CG 朝向与静态 CG 一致。
