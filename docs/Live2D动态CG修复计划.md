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
（`glUseProgram(krkrwgpu3_program)`、VAO/VBO/EBO、`glDisable(GL_DEPTH_TEST)`、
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
- 构建：`ninja -C out/android-arm64 libkrkrwgpu3.so` 通过；部署至 TyranorNext 与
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

### 4.11 第十轮：krkrgles 图层桥（游戏驱动链路）— 2026-09-11 03:40

**背景**：此前日志显示游戏每帧只调用 `GLESAdaptor::makeCurrent`，其余桥方法
（`capture`/`copyLayer`/`glesCopyLayer`/`drawAffineGLES`/`render`/`glesEntry`）
全部零调用，插件的 `krkrgles.cpp` 是纯 no-op 兼容层（只打日志）。因此
"点击判定无效"与"舌/性器不出现"都归因于"缺少游戏驱动链路"。

**本轮把游戏脚本还原成了可读字节码**，调用链不再是猜测：

- 工具：`/tmp/tjsdis/tjsdis.py`（TJS2 字节码反汇编器，直接从本工程
  `tjsByteCodeLoader.cpp` + `tjsDisassemble.cpp` 的语义移植；含
  `xp3extract.py` 从 `patch.xp3` 解出全部 191 个 `.tjs`）。
- 关键脚本：`system/affinesourcelive2d.tjs`（Live2D 源）、
  `system/glesaffinelayer.tjs`（GLES 图层）、`mainwindow.tjs`（KAGWindow）。

**还原出的真实调用链**（`Live2DAdaptor` 构造 → 每帧绘制）：

```
mainwindow.tjs KAGWindow.glesCapture(layer, closure, ctx)     // 游戏侧包装
  → _glesAdaptor.capture(motionWorkLayer, closure, ctx)        // GLESAdaptor
      → closure(width, height, ctx)                            // ← 渲染驱动在这里！
          ├ GLESAffineLayer.drawAffine → _image.drawAffineGLES(AffineSourceLive2D)
          │    → obj#48 匿名闭包: if(ctx) glesCopyLayer(ctx,0,0);
          │                       _model.device.beginScene(w,h); _model.render();
          └ GLESAffineLayer 随后 _redrawImage → assignImages(layer)
```

**根因（两点，此前都猜错）**：
1. **渲染驱动藏在 capture 的第一个 Function 实参里**。AetherKiri 的
   `capture(target, callback, context, flags)` 语义中，native 侧必须**调用**
   这个回调；我们原来的 no-op 让 `model.render()` 永不执行 → 图层永远为空、
   点击判定自然无从谈起。
2. **`Window.OGLDrawDevice` 未定义导致游戏走非 GPU 分支**：
   `system_initialize.tjs` 开头 `if (typeof Window.OGLDrawDevice != 'Object')
   gpu_enable = false`，随后 `gpu_enable` 为假就不加载 `GPULayer.tjs` /
   `GPUAffineLayer.tjs`。`Window.glesAdaptor` 是 KAGWindow 的惰性 getter
   （`Plugins.link("krkrgles.dll")` + `new GLESAdaptor(window)` +
   `setScreenSize`），与 `entryUpdateObject`/`glesEntry`/`glesModule` 一起
   定义在 `mainwindow.tjs`，不依赖引擎侧新增成员。

**本轮改动**：
| 文件 | 内容 |
|---|---|
| `cpp/plugins/krkrgles.cpp`（重写，~470 行） | `capture/glesCapture/captureScreen` 真正调用游戏回调（`CaptureCallbackIndex` 找出 Function 实参，按 `callback(w, h, ctx)` 调用，ctx 保留原值不做 target 顶替）；`copyLayer/glesCopyLayer/drawLayer/glesDrawLayer/drawAffine/drawAffineGLES` 解析出 Layer 后回填；`entryUpdateObject/glesEntry` 登记 Layer；`getModule/createModel/createDevice/createMatrix` 保留原表达式创建 |
| `cpp/plugins/krkrlive2d.cpp` | `render()` 不再是 no-op：`RetainAsActive()` + `CompositeToScreen()`（游戏每帧在 capture 回调里调用它，这才是主驱动）；新增 `Live2DBlitToLayer(layer)`（回读 target → 缩放/翻转 → 反预乘 → 写图层位图 → `SetImageModified` + `Update`，并按 16ms 节流）；`Live2DBridgeRecentlyActive()` 供合成器让位 |
| `cpp/core/render/TVPCompositor.{h,cpp}` | 新增 `g_l2dBridgeBlitTick`（桥最近成功回填的时间戳）；`TVPRenderOnce` 在桥活跃时**跳过** underlay 叠加（否则模型被画两遍）；`LockTarget` 回读后恢复原 FBO 绑定（桥在场景绘制中途回读，不能改绘制目标） |

**为什么桥一活就必须停掉 underlay**：图层桥把模型直接写进游戏的 KAG 图层，
模型从此是场景的一部分（对话框/转场/触摸判定都由游戏自己的图层逻辑处理）。
插件的 underlay 叠加是"游戏不驱动我们"时的兜底，两者同时开就会双份模型。

**版本细节**：目标图层是 `KHR` 的 `motionWorkLayer`，尺寸为
`scWidth × pxHeight`；模型 target 是 Cubism 画布（1920×1080），二者不等时
按最近邻缩放铺满整层。图层位图是**直通 alpha** 而模型帧是**预乘色**，
回填时反预乘（`c*255/a`）；GL 回读自下而上需翻转 V，SW 后端不需要。

**验收**：需重新打 APK 后确认
- logcat 出现 `GLESAdaptor::capture`、`copyLayer`、`Live2DModel.render`、
  `Live2DBridge.blit -> layer`；
- 动态 CG 正常播放（且不再双份/不再与静态 CG 重叠）；
- 点击判定有效（图层有真实内容后 `checkTouch` 才成立）。

以上均已构建通过（`ninja -C out/android-arm64 libkrkrwgpu3.so`，
28,401,296 字节，2026-09-11 10:30）并部署至 TyranorNext 与 RinneMobile
两处 jniLibs —— **需重新打包 APK 才生效**。

**补充（03:40 复核后加固）**：
- `Live2DBlitToLayer` 改用**图层位图自身尺寸**（`GetMainImage()->GetWidth/Height`）
  而不是 `Rect`：`motionWorkLayer` 建层时是 32×32 默认图，`setSize` 只改 Rect，
  按 Rect 写会越界。
- `pre-present` 钩子在桥活跃时**直接返回**（不再合成）：内容已由游戏回调里的
  `model.render()` 写进同一个 target；两处都合成会让 `AdvanceMotion` 用真实时钟
  积分两次 → 动画双倍速。
- `LockTarget` 不再把目标 FBO 留在绑定状态（桥在场景绘制中途回读，会把后续
  图层画进离屏目标）。

### 4.12 第十一轮：真机日志判读 → 找到真正的上游断点（2026-09-11 11:05）

**真机日志（10:38）显示**：`load` 成功、`debugRender` 落盘、`composite model` 每帧在跑，
但 **`GLESAdaptor::capture` 零调用、`Live2DModel.render` 零调用、`progress` 零调用**。
即上一轮的图层桥代码正确但**从未被游戏触达** —— 断点在更上游。

**逐层反查游戏字节码，定位到三处**：

**① `getParameterInfo` / `getPartInfo` 返回了布尔而非字符串（致命）**
`krkrlive2d.cpp` 里写的是 `ttstr sid(std::string(id));` —— C++ **most vexing parse**
把 `sid` 解析成**函数声明**，于是紧随其后的 `tTJSVariant vid(sid)` / `vname(sid)`
把函数指针转成了 `bool true`。日志里编译警告其实早已点명
（`address of function 'sid' will always evaluate to 'true'`、`parentheses were
disambiguated as a function declaration`），之前几轮被忽略。

游戏 `Live2DBase.loadImages`（obj#13）的初始化序列是：

```
createModel → getExpressionCount/Name → getMotionGroupCount/Name/Count/Name
→ getParameterCount → getParameterInfo(i).id/.name.toLowerCase()   ← 这里抛异常
   ...（后面还有 getPartCount/getPartInfo、setParameterType、show/reload 全被跳过）
```

`info.name` 是 `true` 时 `.toLowerCase()` 抛异常 → `catch` 里把 `_model` 置空 →
**根本走不到 `show()`**。没有 `show` 就没有 `entryUpdateObject`/`glesCapture`，
于是 capture/render 全部零调用。这就是"桥写好了却没人用"的原因。

**② 参数/部件的键是 cdi3.json 的显示名，不是 moc3 的 Id**
场景脚本里的 `$勃起`、`$舌`、`$もみ手`、`$しぶき` 等，经 `world.tjs` 的
`updatePropertyAfter` 剥掉 `$` 后调用 `setVariable`，而 `setVariable` 查的是
`_parameterMap[name]`（`loadImages` 用 `getParameterInfo(i).name` 建表）。
离线核对 cdi3.json 确认这些名字就是 cdi3 的 `Name`：

| 场景变量 | cdi3 Name | moc3 Id |
|---|---|---|
| `$勃起` | 勃起 | `Param53` |
| `$舌`（脚本内 `Param44`） | 舌1 | `Param44` |
| `$もみ手` | もみ手 | `Param55` |
| `$しぶき表示` | しぶき表示 | `Paramsplash5A` |
| `$口　開閉` | 口　開閉 | `ParamMouthOpenY` |

部件同理：`●舌`(Part85)、`●ちん`(Part120)、`●♂`(Part121)。
我们此前 `name = id`（返回 `Param53`），所有变量赋值都落空 —— 这解释了
"舌/性器不出现"（`$勃起` 从未真正生效），也解释了 `$しぶき` 系列特效全无。

**③ `getParameterValue` 只接受下标**
`_getOptions` 用 `_parameters[i].name` 作键取值（`variables[name] = getParameterValue(i)`），
且 `setVariable` 走的是 `setParameterValue(name, v)`。两处都必须是名字优先。

**本轮改动**：
| 文件 | 内容 |
|---|---|
| `live2d/l2d_container.{h,cpp}` | 新增 cdi3.json 解析（`DisplayNames`：参数/部件 Id→Name） |
| `krkrlive2d.cpp` | ① 修掉 vexing parse（`ttstr sid = ttstr(id)`），`paramInfoCb`/`partInfoCb` 返回 `{id, name, default, min, max}`；② 加载时解析 cdi3 存入 `displayNames_`；③ `FindParameterByName`/`FindPartByName` 先比 Id 再比 cdi3 Name；④ `setParameterValue`/`getParameterValue`/`setPartValue`/`getPartValue` 全部改走名字查找并打点日志（含 NOT FOUND 诊断） |
| `live2d/live2d_core.{h,cpp}` | 新增 `GetParameterDefault(i)`（脚本 `resetVariables` 需要 `.default`） |

**离线验证**（`/tmp/cdi3test`，直接编译 `l2d_container.cpp` + 041 的 cdi3.json）：
`params=152 parts=100`，`Param53→勃起`、`Param44→舌1`、`Param55→もみ手`、
`Part120→●ちん`、`Part121→●♂`，全部命中。

**验收**：重新打 APK 后 logcat 应出现
- `cdi3 names: params=152 parts=100`；
- `Live2DModel.render id=1 (#N)`（capture 回调真正跑起来了）；
- `Live2DBridge.blit -> layer`；
- `setParameterValue(name) 勃起(idx=53,Param53) = 1.000`；
- `setPartValue ●舌(...) = 1.000`；
- 静态 CG/普通对话不再出现模型残留（`g_l2dBridgeBlitTick` 门控）。

### 4.13 第十二轮：黑屏回归修复 + startMotion 参数顺序（2026-09-11 11:18）

**真机日志（11:09）显示驱动链已完全贯通**：
```
cdi3 names: params=152 parts=100        ← cdi3 解析生效
Live2DModel.show id=1                   ← 走到 show 了（此前从未到达）
GLESAdaptor::capture call#1 / #400      ← capture 回调在跑
Live2DModel.render id=1 (#1..#300)      ← render 在跑
Live2DBridge.blit -> layer 1920x1080    ← 图层回填在跑
Live2DModel.progress id=1 frame=300     ← 游戏在推进动作时间
setParameterValue(name) 勃起(idx=53,Param53) = 0.000  ← cdi3 名命中
```
即第十一轮修的 vexing-parse + cdi3 名映射是对的。但**画面全黑**。

**黑屏根因（本轮引入的回归）**：第十一轮为了让位给图层桥，在
`TVPRenderOnce` 里加了：
```cpp
const bool bridgeActive = g_l2dBridgeBlitTick != 0 && (now - tick < 1000);
const bool dynCgScene = !bridgeActive && backend->WindowTextureHasBlackPlaceholder(...);
```
这个判断基于"桥一工作，模型就已进入场景贴图"的假设。**该假设在本引擎不成立**：
游戏的 `GLESAffineLayer` 是本引擎不实现的一层，`_window.glesCapture` 回填的
`motionWorkLayer` 并不会被我们的合成器采样上屏（场景贴图仍是游戏自己画的那张）。
于是 `bridgeActive` 一旦为真，underlay 被永久关闭，CG 区域只剩场景里的纯黑占位 →
**全黑**。日志佐证：`Live2D scene probe` 计数为 **0**（门控短路，连探测都没执行）。

**修复**：移除 `bridgeActive` 门控，underlay 恢复为"探测到纯黑占位就叠加"。
图层回填保留（它至少让游戏侧的 `checkTouch`/图层逻辑有内容），但它不再影响上屏路径。

**同时修复 `startMotion` 参数顺序**（日志 `-> (unresolved, arg0 must be group name
or int index)`）。由 `Live2DBase._setOptions`（obj#21）反汇编确认真实形态是：

```
_startMotion(motion.name, 'main' /*group*/, motion.loop, 0, 0)   → 5 个实参
   ↓
Live2DModel.startMotion(groupName, motionName, loop, fadeIn, fadeOut)
```

即 **arg0 = 分组名（"main"，对应 model3.json 里的空分组名），arg1 = 动作名**
（如 `mv041_01r1`），与我们原先假设的 `(动作名, 分组)` 相反。

新实现：
- `GroupNameMatches()`：`"main"` 与 model3 的空分组名等价；
- `FindMotionInGroup(group, name)`：在分组内按去扩展名的动作名查找；
- entry 兼容三种形态：`"main.mv041_01r1"`（带点）、`(group, name)`、`(name, group)`；
- `Idle`/`idle` 请求视为无操作（本模型无 idle 动作，保留默认段落动作）；
- 找不到时不破坏当前播放（保持默认动作兜底）。

**验收**：重新打 APK 后应看到
- `Live2D scene probe: placeholder=yes`（探测恢复执行）；
- `-> playing group=0() motion=N name=mv041_01r1`（动作名解析成功）；
- 画面：CG 正常显示（不再是纯黑）。

### 4.14 第十三轮：CG 闪一下即黑屏 —— 场景判定改用「游戏是否在驱动」(2026-09-11 11:28)

**真机现象**：CG 闪一下随即全黑。

**日志判读（11:21 运行）**：驱动链全部正常 —
`cdi3 names: params=152 parts=100`（cdi3 生效）
`startMotion p[0] "main" p[1] "mv041_01" → playing group=0() motion=0 name=mv041_01`（动作名解析成功）
`capture call#1..#400` / `render id=1` / `Live2DBridge.blit #1..#3`（每帧在跑）

**根因**：动态 CG 的判定仍依赖「场景贴图里有纯黑占位」，而我们把模型回填进
游戏图层后，游戏会把它合成进自己的场景贴图 → 占位区不再纯黑 → 探测返回 false
→ underlay 停止叠加；偏偏游戏自己合成的这一层在本引擎里并不上屏，于是
**只在占位还在的头几帧能看到 CG（"闪一下"），随后全黑**。

一句话：**判据错了**。占位色是"场景还没画上 CG"的中间态，不能用来代表
"当前处于动态 CG 场景"。

**修复**：新增 `g_l2dActiveTick`（`TVPCompositor` 全局，`krkrlive2d.cpp` 在
**游戏调用 `Live2DModel.render()` 时**刷新）。只有动态 CG 的绘制分支会调用它，
静态 CG / 普通对话不会。合成器据此判定：

```
live2dDriving  = (now - g_l2dActiveTick < 1500ms)   ← 主判据
placeholderOnly = 未驱动时才做的回读探测             ← 兜底（驱动过期后 1.5s 内）
dynCgScene = live2dDriving || placeholderOnly
```

场景结束后游戏不再调用 render，1.5s 内 `live2dDriving` 过期 → 回落到占位探测 →
静态 CG / 普通对话不残留叠层（保留原有回归防护）。

**配套改动**：
- `Live2DBlitToLayer`：只在 `g_l2dActiveTick` 新鲜时才回填。capture/copyLayer
  也会被其它 GLES 图层（`AffineSourceGLES` 等）调用，不加判断会把模型上一帧
  复制进无关图层（静态场景残留叠层的另一个来源）。
- GL 后端 `WindowTextureHasBlackPlaceholder`：句柄既非 Texture 也非 Target 时
  原本静默返回 false（会被误读成"离开 CG 场景"），现在打印
  `Live2D scene probe: handle unresolved` 以区分"探测失效"与"确实没有占位"。
- 新增诊断 `Live2D underlay: tick=<age>ms placeholder=<yes/no> -> draw|skip`，
  一眼看出 underlay 的决策依据。

**验收**：重新打 APK 后应看到 `Live2D underlay: tick=0ms ... -> draw`，
且 CG 持续显示不再闪黑。

### 4.15 第十四轮：CG 闪后黑屏的真正元凶 —— 诊断落盘把 FBO 留成了已删除目标（2026-09-11 11:47）

**关键进展（11:42 日志）**：上一轮的判据修复生效了 —
```
Live2D underlay: tick=25ms placeholder=no -> draw      ← 主判据工作，决策为"叠加"
Live2DBridge.blit #1..#3 / render id=1 / capture call#1..#400
Live2DBridge.blit -> layer 1920x1080
```
即"叠加模型"这一步**确实被执行了**，但屏幕仍黑。

**元凶**：`scene dump`（一次性场景诊断）在做完落盘后调用 `rb->DestroyTarget(tmp)`。
GL 后端的 `DestroyTarget` 直接 `glDeleteFramebuffers` 并 `delete target`，
**却把该 FBO 留在绑定状态**。于是这一帧随后所有绘制（场景 sprite、模型叠加）
全部写进一个**已删除的帧缓冲** → 整块黑屏，且不会有任何 GL 报错暴露出来。
与之前修过的 `CreateTarget` / `LockTarget` 是同一类 bug（在 GL 状态上留下副作用），
当时只修了两处，漏了 `DestroyTarget`。

时间线完全吻合：`scene dump` 那行日志出现的位置，正是画面由"闪一下"转为"全黑"的时刻。

**修复**：
1. `DestroyTarget`：先查 `GL_FRAMEBUFFER_BINDING`，若正绑定待删 FBO 则解绑到 0
   并恢复 `WinWidth×WinHeight` 视口，再删除。
2. 场景合成兜底：Live2D 驱动期间**一律**走 `dialogAlpha`（黑色视为透明）路径，
   不再依赖 `TVPUnderlayPresented`。因为游戏用**不透明黑**矩形占位 CG 区域，
   一旦某帧叠加失败退化成普通不透明绘制，那块黑就会把模型整块盖住。
   `dialogAlpha` 下该区域 alpha≈0 → 模型透出；对话框等亮色 UI 仍正常覆盖。
3. 诊断增强（下一轮定位用）：
   - `Live2D underlay hook: drew=0/1 rect=...`：叠加是否真的画上去了；
   - 周期（每 120 帧）落盘 `scene_only.png`（游戏场景贴图）与 `model_only.png`
     （模型合成帧），并输出二者在 CG 主体区域（横向 20~80%、纵向 15~55%）的
     均值 RGBA 与不透明占比：
     `scene center mean RGBA=(r,g,b,a) opaque=x%` / `model center mean ...`。
     两者一比即可判定是"模型没内容"还是"场景把模型盖住了"。

### 4.16 第十五轮：黑屏已修复；舌/勃起专项定位（2026-09-11 12:05）

**黑屏确认修复**（11:49 日志）：
```
Live2D underlay hook: drew=1 rect=(262,0,2176,1224)      ← 叠加真的画上去了
Live2D underlay: tick=28ms placeholder=no -> draw
scene center mean RGBA=(0,0,0,0) opaque=0%               ← 场景在 CG 区域是全透明
model center mean RGBA=(222,160,149,254) opaque=100%     ← 模型区域有实心内容
```
即：场景在 CG 区域 alpha=0，模型 100% 不透明——两者一叠加就是正确画面。
`DestroyTarget` 的 FBO 泄漏（4.15）确认为黑屏元凶；`dialogAlpha` 兜底也生效。

**舌/勃起专项定位（离线，Core 6.0.1 + 真实模型）**：

用参数扫描器逐参数测「几何位移 / 不透明度变化」，结论：

| 参数 | cdi3 名 | 实际作用 |
|---|---|---|
| `Param53` | 勃起 | **无任何几何/不透明度作用**（纯标志位） |
| `Param54` | 挿入 | 同上，纯标志位 |
| `Param58` | 勃起後精液 | 同上，纯标志位 |
| `Param41`/`Param43` | 男脚 / 男 | 移动 `Part120`(●ちん)/`Part121`(●♂) 的网格（阴茎位置） |
| `Param52` | 精液2 | 控制 `Sp*`(精液特效) 的不透明度 |
| `Param44`/`Param45` | 舌1 / 舌2 | 只**移动**舌网格（d148/d153） |
| **`Param61`/`Param62`** | **1 / 2** | **控制舌网格不透明度（0→1）** ← 舌出现的真正开关 |
| `Param60`/`Param63` | 0 / 3 | 其它表情差分组的开关 |

关键事实：**舌的不透明度由 `Param61`/`Param62` 控制**（对应场景变量 `$1`/`$2`），
而 `$勃起`(Param53) 本身不改变画面。阴茎部件（`Part120/121`）默认就是不透明
（op=1.0），它"看不见"是因为默认姿势下被身体遮挡，要靠 `Param41/43` 把它移入视野。

**动作侧**：逐动作核对曲线，发现只有后半段动作带舌/精液开关：
| 动作 | 时长 | 舌/精液开关曲线 |
|---|---|---|
| `mv041_01` | 2.98s | 无（只有 Param44/45 移动） |
| `mv041_01r1` | 2.98s | `Param61=1`（舌①） |
| `mv041_01r2s` | 11.98s | `Param62=1`（舌②）+ `Param64`（母乳） |
| `mv041_01r3` | 2.98s | `Param63=1` + `Param64` |
| `mv041_01r3h` | 2.98s | `Param63=1` + `Param64=1` |
| `mv041_01r4s` | 11.98s | `Param62=1` + `Param64=1` |

也就是说：**只有剧情推进到调用 r1/r2s/r3/r4s 时舌才会出现**；一直停在
`mv041_01`（开场 2.98s 待机）时舌必然是隐藏的——这与模型数据一致，不是渲染缺陷。

**本轮修掉的真实缺陷**：`setPart` / `getPartValue` 原先**只接受字符串**。
游戏 `Live2DBase.setPart` 的流程是「名字 → `_partMap` → **下标** → 调
`setPartValue(idx, v)`」，传进来的是整数，所以此前所有基于 parts 的显隐控制
（`options.parts`、`setPart`）全部静默失效。现已支持「名字 / Id / 下标」三种形态；
字符串参数**先按名字匹配再当数字**（本模型 cdi3 部件名里存在 "1"/"2"/"3"
= Part50/48/49，先当数字会命中错误部件）。

**本轮新增诊断**：`Live2DModel.KEY <名> (<Id>) = <值> [来源]`——
只在关键参数（勃起/舌1/舌2/男/男脚/精液2/母乳2/口形/0~3 等）**数值变化**时打印，
不受"首 20 次 + 每 200 次"节流影响。下一轮日志里搜 `KEY` 即可直接判定
"游戏到底有没有在剧情里推开这些开关"。

**验收要点**（重新打 APK 后）：
- 搜 `Live2DModel.KEY`：应看到 `勃起`/`舌1`/`舌2` 等随剧情变化；
- 若 `KEY 2 (Param62) = 1.000` 出现而画面仍无舌，则是渲染侧问题（继续查）；
- 若始终不出现，说明该段剧情本身未推进对应动作（可与 PC 版逐段对照）。

### 4.17 第十六轮：舌/勃起 —— 结论是"这段动作本来就没有"（2026-09-11 12:26）

**真机日志（12:07）确认**：
```
Live2D underlay hook: drew=1 rect=(262,0,2176,1224)   ← 叠加持续生效，黑屏已解决
scene center mean RGBA=(0,0,0,0) opaque=0%
model center mean RGBA=(217,151,139,254) opaque=100%
startMotion p[0] "main" p[1] "mv041_01" → playing group=0() motion=0
Live2DModel.KEY 勃起 (Param53) = 0.000 / 舌1 (Param44) = 0.000 / 2 (Param62) = 0.000
```

**离线逐动作验证（决定性）**：用 Core 6.0.1 复现「应用动作 t 秒 → 统计舌/性器可见
drawable 数」，遍历全部 6 条动作 × 4 个时刻：

| 动作 | 时长 | 舌可见 drawable |
|---|---|---|
| `mv041_01` | 2.98s | **0**（整条动作都没有舌） |
| `mv041_01r1` | 2.98s | 8 |
| `mv041_01r2s` | 11.98s | 7 |
| `mv041_01r3` | 2.98s | 1 |
| `mv041_01r3h` | 2.98s | 1 |
| `mv041_01r4s` | 11.98s | 6 |

性器（Part120/121）在所有动作里默认就可见（10~12 个 drawable），
它的"看不见"是被身体遮挡 + 位置由 `Param41/43` 决定。

**场景脚本侧对照**（`sc_4_041_01h` 字符串表）：剧情确实按顺序请求了全部动作：
`ev_mv041_01`（开头）→ `main.mv041_01r1` → `ev_mv041_01r2s` → `ev_mv041_01r3`
→ `ev_mv041_01r3h` → `main.mv041_01r3h` → `ev_mv041_01r4s`。

**结论**：当前实现是正确的。开场动作 `mv041_01` **本身没有任何舌部件**
（`Param61/62` 曲线不存在，恒为 0），所以"张嘴没舌头"在这一段是**模型原始设计**，
与 PC 版表现一致。舌要到剧情推进到 `r1`/`r2s`/`r4s` 等动作时才出现。

**"勃起"同理**：`Param53`(勃起)/`Param54`(挿入)/`Param58`(勃起後精液) 经逐参数
扫描确认**不驱动任何几何或部件不透明度**（纯标志位），因此 `$勃起` 无论怎么设
都不会改变画面。下半身可见与否取决于 `Param41/43`（男脚/男）把阴茎移入视野，
以及遮挡关系——这些由各动作的曲线驱动。

**本轮改进（诊断）**：
- `LogVisibilitySummary()`：每 300 帧输出一行
  `Live2DModel.state #N motion=<名> t=<秒> 舌开关(61/62)=x/y 勃起(53)=z 男(43)=w 舌draw=A 性器draw=B`
  —— 直接把"开关值"和"实际可见 drawable 数"并列，一眼判定是驱动问题还是渲染问题；
- `Live2DCubismCore::GetDrawablePartIndices()`：暴露 drawable→部件映射供统计；
- 修正 `setPart`/`getPartValue`：既接受部件名也接受**下标**（游戏经 `_partMap`
  拿到的是下标）；纯数字字符串先按名字匹配再当数字（cdi3 里存在名为 "1"/"2"/"3" 的部件）。

**验收要点**：推进剧情到 `r1`/`r2s` 等动作时，日志应出现
`motion=r1 ... 舌开关(61/62)=1/0 舌draw=8`；若那时画面仍无舌，才是渲染侧问题。

### 4.18 第十七轮：真凶找到 —— 二值丢弃遮罩把「舌」和「阴茎」整块切掉了（2026-09-11 12:38）

**上一轮的新诊断直接给出了答案**（12:28 日志）：
```
Live2DModel.state #300 motion=? t=9.1 舌开关(61/62)=0/1 勃起(53)=0 男(43)=0 舌draw=6 性器draw=10
```
**`舌draw=6` + `Param62=1`** —— 舌已经进入绘制列表，所以不是"没驱动"，而是**被渲染丢掉了**。

**根因：遮罩（clipping mask）语义实现错了。**
`krkrlive2d.cpp` 的 `BuildDrawableMask` 把遮罩画进一张 target，然后
`TVPCompositor` 的网格着色器用**二值判断**裁剪：

```glsl
if (enableMask && ((maskColor.a < 0.5) != maskInverted)) discard;   // ← 错
```

而 Live2D 的遮罩是**覆盖率相乘**（官方 Cubism 语义）：`maskVal = 覆盖率`，
`color *= maskVal`。两者差别是致命的：

离线测量本模型舌部遮罩绘制体的**纹理 alpha**：

| 遮罩绘制体 | 所属部件 | drawable opacity | 纹理 alpha 均值 | 覆盖像素占比 |
|---|---|---|---|---|
| `d146 ArtMesh309` | Part33（②表情）| **0.00** | 76.2 | 30.3% |
| `d155 ArtMesh319` | Part65（①表情）| **0.00** | 67.8 | 26.6% |

遮罩是**软边缘渐变**（均值仅 68~76，即 0.27~0.30），二值阈值 0.5 会把
渐变区**整块判为"不可见"并 discard**。于是凡是被遮罩的 drawable 全部消失。

**被遮罩的 drawable 名单**（这解释了用户的两个现象）：
- 舌：`d147/148/149`（用 d146）、`d153/156/157/158`（用 d155）
- 阴茎：`d236`（用 d249/251）、`d238`（用 d239）、`d241`（用 d242）、
  `d251`（用 d259）、`d280`（用 d270/208/207）

**所以"张嘴没舌头"和"下半身没有阴茎"是同一个 bug** —— 这些都是被遮罩裁掉的
drawable，二值判断把它们统统丢弃了。这也解释了为什么此前离线"移除舌 drawable
变化 0 像素"的结论看似合理却误导：那时它们本来就已经被遮罩丢了。

**修复**（`cpp/core/render/TVPCompositor.cpp`，GL 桌面与 GLES 两个着色器变体）：
```glsl
if (enableMask)
{
    // 本后端的遮罩缓冲约定：清透明(0) → alpha 混合叠加遮罩绘制体，
    // 因此 alpha 通道即覆盖率（0=完全遮挡，1=完全可见）。
    float maskVal = maskColor.a;
    if (maskInverted) maskVal = 1.0 - maskVal;
    color *= maskVal;          // 按覆盖率相乘，而不是 discard
}
```
注：官方 Cubism 的缓冲约定是"清成 1，遮罩以 dst*=(1-src) 写入"，等价于
`maskVal = 1 - maskBuffer`；本后端用互补约定（清 0、alpha 叠加、取 alpha），
两者数学等价。**关键是"乘"而不是"二值丢弃"**。

**验收**：重新打 APK 后
- 舌出现（`Param62=1` 时 `舌draw=6`，画面上应能看到口腔内的舌）；
- 阴茎的遮罩部分（d236/d238/d241/d251/d280）不再被裁掉；
- 其他被遮罩的部件（头发、手等）边缘不应出现异常（乘法遮罩是官方语义，
  软边只会更自然）。

### 4.19 第十八轮：找到并修复两个真实缺陷（2026-09-11 12:40）

**上一轮的 state 诊断一举定案**：
```
Live2DModel.state #300 motion=? t=9.1 舌开关(61/62)=0/1 勃起(53)=0 男(43)=0 舌draw=6 性器draw=10
```
`舌draw=6` + `Param62=1` —— 舌**已经进入绘制列表**。所以不是"没被驱动"，
而是**画出来又被丢掉了**。顺藤摸到两个真实缺陷：

#### 缺陷 1：遮罩用二值 discard，官方语义是「按覆盖率相乘」（主因）

`TVPCompositor.cpp` 的网格着色器（桌面 + GLES 两个变体）原本是：
```glsl
if (enableMask && ((maskColor.a < 0.5) != maskInverted)) discard;
```
Live2D 的遮罩是**软边缘渐变**，不是 0/1 硬边。离线测量本模型舌部遮罩绘制体的
纹理 alpha：

| 遮罩绘制体 | 部件 | drawable opacity | 纹理 alpha 均值 | 覆盖占比 |
|---|---|---|---|---|
| `d146 ArtMesh309` | Part33 | **0.00** | 76.2 | 30.3% |
| `d155 ArtMesh319` | Part65 | **0.00** | 67.8 | 26.6% |

均值只有 0.27~0.30。阈值 0.5 的二值判断把这些区域**整块判为不可见并 discard**。

**被遮罩的 drawable 名单**（正好覆盖用户报告的两个现象）：
- 舌：`d147/148/149`（用 d146）、`d153/156/157/158`（用 d155）
- 阴茎：`d236`（用 d249/251）、`d238`（用 d239）、`d241`（用 d242）、
  `d251`（用 d259）、`d280`（用 d270/208/207）

**所以"张嘴没舌头"和"下半身没有阴茎"是同一个 bug。**

修复（按本后端的缓冲约定取覆盖率）：
```glsl
if (enableMask)
{
    // 本后端遮罩缓冲：清透明(0) → alpha 混合叠加遮罩绘制体，
    // 因此 alpha 通道即覆盖率（0=完全遮挡，1=完全可见）。
    float maskVal = maskColor.a;
    if (maskInverted) maskVal = 1.0 - maskVal;
    color *= maskVal;            // 相乘，而不是 discard
}
```
（官方 Cubism 用互补约定"清 1、dst*=(1-src)、取 1-mask"，数学等价；关键是"乘"。）

#### 缺陷 2：诊断函数 `DebugRenderPng` 污染参数且不还原

它为了验证参数动画，会**临时套用 `motionData_[2]` 在 50% 时长处的采样值**
（`ApplyMotion` 直接把曲线值写进 Core 参数），但渲染完 PNG 后**没有还原**。
该函数在 load 时与 progress 第 30 帧各调用一次，于是：

- 游戏刚设好的参数被覆盖成那条动作的采样值（例如 `Param62` 被置 1）；
- 这正好解释了 state 行里 `舌开关=0/1` 与当前动作 `mv041_01`（无此曲线）矛盾；
- 也解释了为什么 `舌draw=6` 却看不见——参数状态被人为改成了另一条动作的样子。

修复：调用前保存全部参数，渲染结束后**逐参数还原并 `Update()`**。

**验收**：重新打 APK 后
- `Live2DModel.state` 行的 `舌开关(61/62)` 应与当前动作的曲线一致
  （播 `mv041_01` 时应为 0/0）；
- 推进到带舌的动作时，画面应能看到口腔内的舌；
- 阴茎（含遮罩部分）应正常显示。

### 4.20 第十九轮：反向遮罩（csmIsInvertedMask）—— 舌与阴茎消失的真因（2026-09-11 12:51）

**用户的补充说明是决定性的**："阴茎是常驻的才对""舌头不是触发的，也应该一直存在"。
这否定了"只是动作/参数没推进"的解释，说明是**渲染层持续把它们裁掉了**。

**逐 drawable 量化遮罩覆盖**（离线，Core 6.0.1 + 真实模型，画布 1920×1080）：

| drawable | 部件 | 语义 | 自身面积落在遮罩内的比例 |
|---|---|---|---|
| `d280 ArtMesh417` | Part122 | 阴茎 | **0%** ← 完全被遮罩挡死 |
| `d251 ArtMesh416` | Part120 ●ちん | 阴茎 | 74% |
| `d147/148/149` | Part33 ②表情 | 舌 | 用 d146 遮罩 |
| `d153/156/157/158` | Part65 ①表情 | 舌 | 用 d155 遮罩 |

**根因**：这些 drawable 的 `csmIsInvertedMask` 标志（`csmGetDrawableConstantFlags & (1<<3)`）
全被置位。离线枚举本模型带此标志的 drawable：

```
d147 d148 d149  (Part33 舌)      d153 d156 d157 d158 (Part65 舌)
d251            (Part120 ●ちん)  d280               (Part122)
d176 d177       (Part67 眼)
```

**正是缺失的那批**。而我们两处渲染路径都写着：
```cpp
rb->SetMaskInverted(false);   // "暂不启用反向遮罩"
```
于是把「反向遮罩 = 保留遮罩**之外**的区域」错误地按正向处理 → 这些 drawable 被判为
"完全在遮罩外/内"而被整体裁掉。`d280` 的 0% 内覆盖率就是极端例子：正向时 100% 不可见。

**历史误判的由来**：早期曾观察到"开启反向会露出 atlas 的绿色占位区"就关掉了它。
但那是因为当时遮罩用的是**二值 discard**（4.19 已修正为按覆盖率相乘）——二值语义下
反向会把整张遮罩缓冲的补集都放出来，自然包含占位区。改成乘法遮罩后，反向只是
`maskVal = 1 - 覆盖率`，软边依旧平滑，不会再暴露占位区。

**修复**（`krkrlive2d.cpp` 两条渲染路径：`DrawMeshesInto` 与 `CompositeToScreen`）：
```cpp
rb->SetMaskInverted(hasMask && core_.IsDrawableInvertedMask(d));
```

**离线验收**（`invverify`：对比修复前后"可见画布面积"）：
```
d280 ArtMesh417  Part122 invMask=1  可见面积 0 -> 30384      ← 从完全不可见到出现
d251 ArtMesh416  Part120 invMask=1  可见面积 76619 -> 26257
其余 Part120/121 阴茎 drawable 不受影响（本就可⻅）
```

**结论汇总（三层原因，都已修）**：
1. `setPart`/`getPartValue` 只接受字符串 → 游戏传下标时静默失效（4.16）
2. 遮罩用二值 discard（应为按覆盖率相乘）+ 诊断函数污染参数（4.19）
3. **反向遮罩被硬编码关闭**（本轮）—— 舌与阴茎被裁掉的直接原因

**关于"舌应该一直存在"**：模型数据里舌 drawable 的不透明度由 `Param61/62` 控制，
默认（以及开场动作 `mv041_01`）为 0。但遮罩修复后，只要剧情推进到带 `Param61/62`
曲线的动作，舌就会随遮罩正确显示；用户观察到的"张嘴没舌头"里，
被反向遮罩裁掉的那部分（`d147/148/149` 等恰好是舌的**主体**）现在会补上。

### 4.21 第二十轮：马赛克占位网格（绿色）+ 静态 CG 黑屏（2026-09-11 13:08）

**用户反馈**：舌与嘴正常了、阴茎也出现了，但**颜色是绿的**；动态 CG 切到静态 CG 会黑屏。

#### 问题 1：绿色色块 = 马赛克占位网格

`userdata3.json` 直接给出了答案：
```json
{"Target":"ArtMesh","Id":"ArtMesh417","Value":"mosaic"}
{"Target":"ArtMesh","Id":"ArtMesh434","Value":"mosaic"}
```

离线核查 `ArtMesh417`（= `d280`）的 atlas 区域：一张 **264×192 的纯绿色形状**
（均值 RGB 144/239/140，绿色像素占 57%），而它的 drawable 参数（multiplyColor 全 1、
blend=normal、无任何参数能改变它的不透明度）都表明它**不是美术**。

马赛克网格的作用：游戏在 Live2D 上用**像素化着色器**把该区域打成马赛克（这正对应
游戏脚本里的 `isMosaicModel` / `live2DMosaicSize` / `setMosaicParam` API）。
atlas 里的绿色只是编辑器占位色。我们把它当普通 drawable 画出来 → 绿色色块。

**修复**：加载时解析 `userdata3.json`，把 `Value == "mosaic"` 的网格 id 收进
`mosaicDrawables_`；两条渲染路径都跳过这些网格（马赛克效果属后续工作，
至少不再出现绿色占位）。

离线验证（跳过 `ArtMesh417`/`ArtMesh434` 后重渲染）：
```
green pixels in fixed render: 0.000% (0/230400)     ← 绿色完全消失
腹部/阴茎区域恢复为正常肤色（见 zoom 对照）
```

#### 问题 2：动态 CG → 静态 CG 黑屏

上一轮为修"闪一下就黑"引入了 `g_l2dActiveTick`（1.5s 过期），但把两处判据都绑到了它：

```cpp
const bool dynCgScene = ... (live2dDriving || placeholderOnly);   // 用于是否叠加
const bool useAlphaScene = TVPUnderlayPresentHookFn && (TVPUnderlayPresented || live2dDriving);
```

第二行是错的：切换到静态 CG 后，虽然**不再叠加模型**（`TVPUnderlayPresented=false`），
但 `live2dDriving` 在 1.5s 窗口内仍为真 → 静态 CG 被按「黑色视为透明」的
`dialogAlpha` 方式绘制 → 静态 CG 的所有暗部（黑发、暗背景、阴影）整片变透明
→ 表现为**黑屏**。

**修复**：
```cpp
// 判据收敛为"只由游戏驱动决定"
const bool dynCgScene = live2dDriving && ...;
// 合成方式只跟随"本帧是否真的叠加了模型"
const bool useAlphaScene = TVPUnderlayPresentHookFn && TVPUnderlayPresented;
```
这样切到静态 CG 时：`dynCgScene` 在 1.5s 内可能仍为真（无害，因为叠加函数
只负责把模型写进离屏 target），但 `useAlphaScene` 立刻为假 → 场景按正常不透明
方式绘制，静态 CG 恢复正常。

**验收**：重新打 APK 后
- 阴茎区域无绿色色块，颜色正常；
- 动态 CG 播完切静态 CG：静态 CG 正常显示（不再黑屏）；
- 再切回动态 CG 仍正常。

### 4.22 第二十一轮：动态 CG → 静态 CG 过渡黑屏（2026-09-11 14:5x）

**用户反馈**：阴茎区域正常了；但**动态 CG 结束过渡到静态 CG 仍整个黑屏**。

#### 日志证据（13:17 那份）

```
13:17:43.278  差分読み込み：cg041_01r2 => psb://cg041_01__hetrjh.dpak/cg041_01r5.tlg   ← 静态 CG 加载
13:17:43.779  Live2DModel.state #2100 ... 舌draw=7 性器draw=12                        ← 模型仍在被驱动
13:17:43.803  Live2DBridge.blit -> layer 1920x1080 #2100                              ← 仍在回填
13:17:45.690  Live2D underlay: tick=997ms placeholder=no -> draw                      ← 1.5s 窗口内仍 underlay
13:17:47.418  Live2D underlay: tick=2728ms placeholder=no -> skip
```

两条结论：
1. **游戏切到静态 CG 后仍继续驱动 Live2D**（模型对象常驻，`makeCurrent/capture/render`
   每帧照跑），所以 `live2dDriving` 不再是"当前是动态 CG 场景"的可靠信号——这一点
   与上一轮"驱动即动态场景"的假设相反。
2. 静态 CG 场景的 `placeholder=no`：场景里没有纯黑占位。上一轮的
   `useAlphaScene = TVPUnderlayPresented`（只看"本帧是否叠加了模型"）在
   13:17:45.690 那一帧为真 → 静态 CG 仍被按「黑色视为透明」绘制 → 暗部整片消失。

#### 修复（三层）

**a) 合成方式改为"必须同时满足两个条件"**（`TVPRenderOnce`）：

```cpp
// 是否叠加模型：仍只看游戏驱动（模型回填后占位会消失，不能当必要条件）
const bool dynCgScene = live2dDriving && retSpr->texture.gpuTexture;
// 场景合成方式：叠加了模型 **且** 场景确实含纯黑占位，才按黑键合成
const bool useAlphaScene =
    TVPUnderlayPresentHookFn && TVPUnderlayPresented && sceneHasBlackPlaceholder;
```

「场景是否含纯黑占位」由后端探测（`WindowTextureHasBlackPlaceholder`）。这一轮同时把
探测本身修准：

- **纯黑阈值收紧到 ≤4/255**（原 ≤6）：占位矩形是游戏用 `0xff000000` 填出来的绝对黑，
  静态 CG 的暗部（黑发/阴影）几乎不会整片落在 0~4，据此把"占位区"和"暗色 CG"分开；
- **阈值从 35% 降到 25%**，并把探测周期从 15 帧缩短到 **6 帧**（≈0.1s），
  避免切换后 0.25s 内仍按旧结果误判；
- 新增 `transparentOut` 输出**透明像素占比**，仅用于诊断（区分"场景是透明洞"
  与"场景整体不透明"——透明洞用普通 alpha 绘制本来就是对的，不需要黑键）。

**b) `krkrgles` 的 `drawLayer` / `drawAffine` 从"Live2D 回填"改成真正的位图拷贝**：

游戏把 GLES 图层内容（含静态 CG 变体）通过 `affinesourcebmpbase.tjs` 的
`drawAffineGLES` 走 `drawLayer(源, 目标, dx,dy,dw,dh, sx,sy,sw,sh)` 画下来。
旧实现把这个方法当成"把当前模型帧写进目标层"，对静态 CG 是错的：模型帧会顶掉 CG，
或者（模型未驱动时）整块不画 → 该层空 → CG 区域全黑。

新实现（与 AetherKiri `DrawLayerNative` 同语义）：解析出「目标 Layer」与
「源 Layer/Bitmap」，数值实参按 `dx,dy,dw,dh,sx,sy,sw,sh` 解释，
用 `tTJSNI_BaseLayer::StretchCopy` 真正把源图拷进目标层。
`drawAffine` 在无法做仿射变换时退化为同样的整体拷贝（比整块不画更接近正确）。

**c) 两条诊断，用于下一轮定位"静态 CG 到底有没有进我们的场景"**：

- 图片加载失败时把**存储名**打进日志（`ImageLoad: invalid image psb://...`）——
  `psb://xxx.dpak/yyy.tlg` 这类容器内路径若解析失败，之前是静默抛异常；
- 每 ~5 秒把**游戏场景贴图原样落盘**到 `savedata/scene_live.png`（限 12 次）——
  直接看静态 CG 那一帧的场景里到底有没有 CG；
- `Live2D underlay` 日志改为输出
  `tick=..ms blackPlaceholder=yes/no clear=NN% -> draw/skip`。

**验收**：重新打 APK 后
- 动态 CG 播完切静态 CG：静态 CG 正常显示（不再黑屏）；
- 动态 CG 本身仍正常（黑键只在真正有纯黑占位时启用）；
- 若静态 CG 仍为黑，用 `savedata/scene_live.png` + `ImageLoad:` 日志继续定位
  （两种可能：① CG 根本没加载成功；② CG 被游戏画进了本引擎不参与合成的 GLES 图层）。

### 4.23 第二十二轮：黑屏 + 对话框消失的真因 —— 场景贴图 alpha 通道整片为 0（2026-09-11 15:2x）

**用户反馈**：重新打包后**仍然黑屏，而且对话框也消失了**。

#### 新日志的决定性证据

```
15:25:47  Live2D scene probe: placeholder=no clear=0%      ← 模型注册前：场景 alpha 正常
15:25:50  Live2DModel.show id=1                            ← 模型注册
15:25:54  Live2D underlay: ... clear=100% ... -> draw      ← 之后 alpha 整片为 0，且永远如此
15:27:09  Live2D underlay: tick=1330ms blackPlaceholder=no clear=100% -> draw
15:27:10  Live2D underlay: tick=2588ms ... clear=100% -> skip
15:27:16  Live2D underlay: tick=8949ms ... clear=100% -> skip
```

`clear=100%` 表示**采样到的每个像素 alpha 都 < 8**，而 `placeholder=no` 表示
这些像素也不是纯黑——即**颜色在 RGB 里、alpha 恒为 0**。

这解释了两个现象：
- **对话框消失**：普通 alpha 合成是 `dst = src*src.a + dst*(1-src.a)`，
  `src.a = 0` → 什么都画不出来，UI 全丢；
- **黑屏**：模型只在 underlay 画了一帧（第一帧），随后 `skip`，于是整个画面
  只剩「什么都没有」。

#### 与前几轮结论的关系

| 判据 | 结论 |
|------|------|
| 「游戏有没有在驱动 Live2D」 | 只能决定**要不要叠模型**（15:27:10 起已正确 skip） |
| 「场景有没有纯黑占位」 | 本游戏**从不出现**（`blackPlaceholder=no`），不能当判据 |
| 「场景 alpha 通道是否可用」 | ✅ 真正决定**场景该怎么合成** |

前两轮都在前两个判据之间来回换，所以一直没修好：真正的分水岭是场景贴图的
alpha 通道在模型注册后**整体失效**，此时任何「普通 alpha」绘制路径都必然
画不出东西。

#### 修复

**a) 探测接口改为成分统计**（`ProbeSceneTexture`，GL/SW 双实现，每 6 帧缓存）：

```cpp
struct TVPSceneProbeStats {
    float clearRatio;        // alpha < 8 的占比（alpha 通道不可用）
    float opaqueRatio;       // alpha > 200
    float opaqueBlackRatio;  // 不透明且 rgb ≤ 4（CG 层纯黑占位）
    float colorOnlyRatio;    // alpha < 8 但 max(rgb) > 8（颜色被零 alpha 藏住）
    float meanAlpha;
};
```

**b) 合成方式完全由内容决定**（不再看驱动时间戳、也不再看纯黑占位）：

```cpp
// alpha 通道不可用 → 用 alpha ≈ max(rgb) 合成；否则普通 alpha 绘制
const bool sceneNeedsKeyedAlpha = sceneProbe.clearRatio > 0.9f;
const bool useAlphaScene = TVPUnderlayPresentHookFn && sceneNeedsKeyedAlpha && ...;
```

`alpha ≈ max(rgb)` 这条路同时满足三种内容：

| 场景内容 | max(rgb) | 合成结果 |
|---|---|---|
| 对话框/UI（浅色） | ≈ 自身不透明度 | 正常显示，文字清晰 |
| 纯黑占位区 | 0 | alpha=0 → 露出下层模型 |
| 静态 CG / 美术 | 与亮度的关系 | 按亮度近似，至少**可见**（不再是全黑） |

**c) 诊断升级**：`scene_live.png` 改用 `LBM_COPY`（关闭混合）把场景贴图
**原样含 alpha** 落盘，并在日志打出当帧 `clear=`；underlay 日志改输出
`clear/colorOnly/black/keyed/underlay` 五项。

**验收**：重新打 APK 后
- 对话框恢复显示；
- 动态 CG 正常（黑占位处 alpha=0 → 露出模型）；
- 静态 CG 至少可见（不再整屏黑）；
- 若静态 CG 亮度仍不对，看 `savedata/scene_live.png` 与 `keyed=` 日志继续调。

### 4.24 第二十三轮：动态 CG 卡顿 —— 诊断代码自己造成的周期性停顿（2026-09-11 16:xx）

**用户反馈**：功能全部正常了，但**动态 CG 播放时不时卡顿**。

#### 日志证据：卡顿与诊断落盘严格同步

把 15:25–15:27 那段日志的 present 耗时按时间排开：

```
15:26:17.507  scene dump（DumpScenePeriodic 输出）→ 15:26:18.394  present 193ms
15:26:21.320  scene dump                          → 15:26:21.490  present 226ms
15:26:25.141  scene dump                          → 15:26:25.594  present 200ms
15:26:28.938  scene dump                          → 15:26:29.658  present 219ms
…（19 次，间隔 3.8–4.0s = 120 帧 @30fps，每次卡 183–248ms）
```

对照：**正常帧 present 只要约 1ms**。也就是说卡顿不是渲染慢，而是每隔 4 秒
被一次诊断落盘打断。

#### 卡顿来源（按影响排序）

| 来源 | 频率 | 成本 |
|---|---|---|
| `DumpScenePeriodic`（`scene_only.png` + `model_only.png`） | 每 120 帧 | 建 1920×1080 target + **回读 8.3MB×2** + **zlib 压缩 8.3MB×2** |
| `scene_live.png` 周期落盘（上一轮新加） | 每 300 帧 | 同上（单份），每 ~10s 再补一次卡顿 |
| `DebugRenderPng`（第 30 帧 + 加载时） | 每模型 2 次 | 重复 BC7 解码 + 全屏探针 + 两次 200 万像素统计 + target/遮罩反复建销 |
| `live2d_cg60.png` / `present_fbo0.png` | 一次性 | 8.3MB 回读 + 压缩 |
| 加载期 `l2dtex_*.png` / `ktx_raw.bin` / `l2d_motion_*.json` | 每模型一次 | 4MB 写盘 + 512²×4 PNG 压缩 |

`glReadPixels` 会强制 GPU 管线同步（每调用一次就是一次停顿），zlib 压缩在手机上
是几十到上百毫秒——两者叠加正好 200ms 上下。

#### 三项修复（本轮）

**1) 清掉全部周期性 / 加载期诊断落盘**：`DumpScenePeriodic` 改为空实现（保留
调用点与注释说明），删除 `scene_live.png`、`live2d_cg60.png`、`present_fbo0.png`、
`l2dtex_*.png`、`l2draw_0.png`、`ktx_raw.bin`、`l2d_motion_*.json`、`live2d_dbg.png`
以及两个 PNG 编码器（连 zlib 依赖一并去掉）。场景成分仍由合成器的
`ProbeSceneTexture` 统计（不落盘），排查信息不再丢失。

**2) 场景探测的回读次数 16 → 4**：`glReadPixels` 的成本主要在其**调用次数**
（每次同步），原实现逐行读 16 次；改为 4 条连续行带（`h/68` 行/带，1080 下 = 15 行），
覆盖整个画面高度但只需 4 次同步。

**3) 遮罩缓冲跨帧复用**：`DrawMeshesInto` 原本每帧 `CreateTarget(w,h)` +
`DestroyTarget`，每次都连带分配 8.3MB CPU 回读缓冲 + 颜色/深度两张纹理 + FBO。
改为模型持有 `maskTarget_`（尺寸变化才重建），析构时释放。`DebugRenderPng` 同步
改造：复用 `EnsureGpuTextures()` 的缓存纹理（不再重复 BC7 解码）、复用
`g_screenTarget`、只在还没有缓存帧时回读一次。

#### 保留的每帧成本（本次未动，属桥的固有开销）

- 图层桥每帧 `glReadPixels` 8.3MB + 200 万像素反预乘（`Live2DBlitToLayer`）；
- 模型每帧重绘（~134 drawable，含逐 drawable 遮罩重建）。

**验收**：重新打 APK 后动态 CG 播放应无周期性卡顿；日志里不应再出现
`scene center mean`（该诊断已停用）。
