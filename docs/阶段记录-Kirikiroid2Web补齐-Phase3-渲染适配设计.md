# Phase 3 渲染适配设计（motionplayer → 当前渲染栈）

- 依据：只读调研代理对 krkr2-web `cpp/plugins/motionplayer` 与当前 `cpp/core/render`、`DrawDeviceD3D`、`tjsNativeLayer` 的逐点映射
- 结论：**不能**直接沿用参照的 `TVPGetRenderManager("opengl")` / 软件 manager；也**不必**把上层类型全量改写成 `iTVPRenderBackend`。采用兼容层：保留 `iTVPRenderManager` / `iTVPTexture2D` 形态，内部委托当前 `krkrwgpu3::iTVPRenderBackend`（software + wgpu），GL 直调改后端 stencil API。

## 1. 参照渲染调用点

| 类别 | 位置 | 调用 |
|---|---|---|
| GL 直接调用 | `MotionRenderBackend.cpp:464-518` | `glDisable(GL_DEPTH_TEST)`、`glStencilMask/Func/Op`、`glClear`、`glDepthMask`（仅此文件 17 处） |
| RenderManager / 方法 | `MotionRenderBackend.cpp:26-33,285-462` | 缓存 `TVPGetRenderManager("opengl")`；`GetRenderMethod`（`PsAdd/PsSub/PsMul/PsScreen/AlphaBlend_color[_a]` + `*_AlphaTest`）、`EnumParameterID`、`SetParameterColor4B/SetParameterOpa(64)` |
| 网格/目标 | `MotionRenderBackend.cpp:550-829`、`PlayerRenderTargets.cpp:905-1203` | `CreateTexture2D`、`TriangleBatch` + `OperateTriangles`、`SetRenderTarget` |
| 纹理/回读 | `D3DAdaptor.cpp:35-235`、`SourceCache.cpp`、`PlayerResource.cpp:160,523,583` | `CreateTexture2D(RGBA/STATIC)`、`GetScanLineForRead`、`GetMainImagePixelBufferForWrite`、`FillARGB`+`OperateRect`、局部 `texture->Update` |
| Layer 蒙版 | `PlayerRenderInternal.cpp:94-180,910-1232` | `operateAffine/affineCopy`、`GetTexture/GetTextureForRender(true)/GetPixelData/GetMainImagePixelBuffer*`、`GetOrCompileRenderMethod`×6 GLSL + `SetBlendFuncSeparate` + `OperateRect` |
| Layer 扩展/私有层 | `MotionLayerExtensions.cpp:664-1393`、`PrivateMotionGLL.cpp:162-336` | `TVPGetRenderManager()`、`OperateTriangles`、`getPrivate()->OperateTriangles`、`Draw_GPU`、stencil begin/apply/end |
| TJS Layer 写 | `SeparateLayerAdaptor.cpp`、`PlayerRenderExecute.cpp:174-847` | `setSize/affineCopy/meshCopy/bezierPatchCopy/setClip/fillRect/copyRect/operateAffine/operateMesh/operateBezierPatch/operateRect/update` |
| D3D | `EmotePlayer.cpp:154-204`（`D3DEmotePlayer::Draw`、`TVPGetD3DLayerScaleX`、`Find/SetParentModule`） | 输出到 `iTVPTexture2D`，接入当前 `D3DLayer::EmoteTarget/EmoteMaskTarget` + `DrawEmoteTarget` |

## 2. 当前可用替代

- `krkrwgpu3::iTVPRenderBackend`（`cpp/core/render/TVPCompositor.h:34-211`）：`CreateTarget/SetTarget/ClearTarget/LockTarget/GetTargetTexture/UpdateTargetTexture/CreateTexture/UpdateTexture/DestroyTexture/SetMask/SetBlendMode/DrawMesh/LayerSetBlend/LayerDrawRect`；混合码 `MBC_PMA_*`。
- 软件实现 `TVPCompositor.cpp:431-1365`：RGBA 目标；`BlendPixels:496-570` 仅支持 0/1/3/4/6/21/30-32；`DrawMesh:1134`；`SetMask` alpha≥128；无 stencil / alpha-test。
- wgpu 实现 `cpp/core/render/wgpu/Backend.inc` + Rust `rust/presenter/{krwg.h,gpu.rs,mesh.wgsl,lib.rs}`：仅 alpha/mul/uniform/PMA；`depth_stencil: None`；`KrMeshCmd` 无 stencil/alpha-test 字段。
- `iTVPRenderManager` 接口仍编译（`RenderManager.h`），但 `"opengl"` manager 被 `KR_ENABLE_GL_RENDERER` 排除，默认只有 software；`TVPSetRenderManager` 无调用点，wgpu 下 `TVPIsSoftwareRenderManager()` 仍为 true。
- `tTJSNI_BaseLayer`（`tjsNativeLayer.h`）：有 `GetMainImage/AssignTexture/像素缓冲/AffineCopy/OperateAffine/Update/setClip/fillRect/piledCopy`，缺 `meshCopy/operateMesh/bezierPatchCopy/operateBezierPatch/drawLines/drawBeziers` 与 `Draw_GPU`/`InternalComplete2_GPU`（非虚）。
- `ComplexRect.h` 方法齐全，可直接用。

## 3. 适配架构

1. **新增 `motion::CompatRenderManager : iTVPRenderManager` + `motion::BackendTexture2D : iTVPTexture2D`**（`cpp/plugins/motionplayer/RenderCompat.*`、`BackendTexture2D.*`）：
   - 内部全部委托 `krkrwgpu3::TVPGetRenderBackend()`；`GetRenderMethod/GetOrCompileRenderMethod` 以名称+参数槽模拟（`StretchType`、`Color4B`、`Opa`、`AlphaTest` 阈值等）。
   - `BackendTexture2D` 持有后端 texture/target handle + CPU shadow（实现 `GetTextureHandle/IsCPUResident/GetScanLineForRead/Update`；局部矩形更新暂按 shadow 后整幅上传）。
   - 上层 `iTVPTexture2D` 持有者（ResourceManager/SourceCache/EmoteEngine/Player/LayerBitmap）不改类型。
2. **`iTVPRenderBackend` 新增能力（默认空实现 + 能力位）**：
   - Stencil：`BeginStencil(target)` / `SetStencil(writeRef, maskRef)` / `EndStencil`，复刻 `LEQUAL/ALWAYS/REPLACE/KEEP` 语义。
     - 软件：Target 增 uint8 stencil 缓冲，`DrawMesh` 光栅循环中测试/写。
     - wgpu：target 改 `depth24plus-stencil8` + `depth_stencil` 状态，`KrMeshCmd` 增加 stencil 字段，`gpu.rs`/`mesh.wgsl`/`lib.rs` 连带修改。
   - AlphaTest（阈值 64）：软件采样后跳过 `src.a < 64`；wgpu 新管线变体 + fragment discard。
   - 混合码扩展：motion 1=PsAdd、2/5=PsSub、3=PsMul、4=PsScreen、default=Alpha/Alpha_a（对照 krkr2-web `visual/ogl/RenderManager_ogl.cpp` 语义）。
   - tint：`packedColor` → `colorModulation` 或 uniformColor（码 21）。
   - 纹理互转：后端纹理句柄 ↔ `iTVPTexture2D`；Layer 源纹理可走软拷贝缓存惰性上传。
3. **插件侧改写**：
   - `MotionRenderBackend.cpp` 去 GL 头与 GL 直调，全部走 CompatRenderManager / 后端 stencil。
   - `PlayerRenderTargets.cpp`、`PlayerRenderInternal.cpp`、`MotionLayerExtensions.cpp`、`D3DAdaptor.cpp`、`PrivateMotionGLL.cpp`、`SourceCache.cpp`、`EmotePlayer.cpp` 中 `TVPGetRenderManager()` 改走 compat；11 处 `TVPIsSoftwareRenderManager()` 改 `adapter->IsSoftware()`（真值来自当前后端：wgpu 非软件、software 为软件）。
   - `D3DEmotePlayer::Draw` 改接当前 `DrawToTarget(EmoteTarget, EmoteMaskTarget)`，保留 `DrawDeviceD3D::DrawEmoteTarget` 合成。
   - `PrivateMotionGLL` 需在当前 `tjsNativeLayer` 补 `Draw_GPU`/分派钩子；缺失的 `drawLines/drawBeziers`（调试用途）按空实现或简化。
   - 窄字符：`TJS_W`→`TJS_N`（motionplayer 约 849 处）；include 映射见主计划 §5；spdlog 8 文件改 TVPAddLog。
   - `PlayerResource.cpp:583` 局部 `texture->Update` 需后端补子矩形上传或整幅上传。
4. **工作包拆分建议**：
   - W1：后端能力（`TVPCompositor.h/.cpp` 软件 stencil/alpha-test/混合码/tint；wgpu + Rust presenter 同项；能力位与默认实现）。
   - W2：`RenderCompat/BackendTexture2D` + motionplayer 导入与机械适配；先让 macOS 宿主（wgpu Metal）与 Android C（wgpu）编译通过。
   - W3：Layer/D3DEmote 接入（`tjsNativeLayer` Draw_GPU/缺失操作、`DrawDeviceD3D` 成员补齐与 `D3DEmoteModule/D3DEmotePlayer` 对齐、旧 emoteplayer 移除）。
   - W4：脚本冒烟 + 真机（C 组 wgpu / D 组软件）+ 387 用例移植（Phase 6）。

## 4. 风险与验收

- 风险：wgpu 管线的 stencil/alpha-test 改动影响 Live2D/DrawDeviceD3D 既有合成路径 → 每次后端改动跑现有 `tests/core` 契约与《炎孕6》Live2D 冒烟。
- 风险：`BackendTexture2D` CPU shadow 回读导致整帧上传/帧率回退 → wgpu 下优先使用 `GetTargetTexture` 直连，D3D 路径与旧 emote 一致保持 GPU 驻留。
- 验收：Android C 组（wgpu）、D 组（software）、macOS Metal 均能跑猫娘乐园1 Emote 场景；画面与旧实现一致；stencil/eye highlight 正确；无整帧 CPU 回读。
