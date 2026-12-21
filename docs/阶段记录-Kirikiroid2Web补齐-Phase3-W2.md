# 阶段记录：Kirikiroid2Web 补齐 Phase 3 — W2 motionplayer 全量移植

- 日期：2026-12-19
- 基线 HEAD：`6e51d89`（Phase 5）
- 关联：`docs/阶段记录-Kirikiroid2Web补齐-Phase3-渲染适配设计.md`、`docs/阶段记录-Kirikiroid2Web补齐-Phase3-W1.md`

## 改动概览

| 项 | 结果 |
|---|---|
| 新增 | `cpp/plugins/motionplayer/`：复制 krkr2-web 全部 motionplayer 源/头（86 文件，约 3.8 万行），含 `main.cpp`、EmoteEngine/控制器/Spring/Wind/RNG/MeshResolver、Player*.cpp/h、ResourceManager、SourceCache、D3DAdaptor、SeparateLayerAdaptor、MotionRenderBackend、MotionLayerExtensions、PrivateMotionGLL、D3DEmoteModule.h、internal/*、imagepacker、MotionNodeBridge 等；新增 `RenderCompat.{h,cpp}`、`BackendTexture2D.{h,cpp}`、`CompatLog.h`、`CompatCpu.h`、`CompatD3DIntf.h` |
| 删除 | 旧 `cpp/plugins/emoteplayer/**`（8 文件）、`cpp/plugins/motionPlayer.cpp`、旧 `cpp/plugins/DrawDeviceD3D/D3DEmotePlayer.{h,cpp}`、`cpp/plugins/psbfile/PSBData.{h,cpp}` |
| CMake | `cpp/plugins/CMakeLists.txt` 源列表切换为 motionplayer 全部 .cpp（含 RenderCompat/BackendTexture2D/imagepacker），移除旧源与 PSBData |
| 其它 | `cpp/plugins/DrawDeviceD3D/DrawDeviceD3D_reg.cpp` 暂时移除旧 `D3DEmotePlayer` 注册（Phase 4 恢复为 motion::D3DEmotePlayer/D3DEmoteModule）；`DrawDeviceD3D/DrawDeviceD3D.cpp` 删除旧 `#include "D3DEmotePlayer.h"`；`cpp/tjs2/tjsConfig.h` 补 `#include <vector>`（原头中声明了 `std::vector` 但缺包含，多处移植文件因包含顺序触发） |

## 关键适配

- **窄字符与头映射**：`TJS_W→TJS_N`（含 main.cpp 模块名 `motionplayer.dll`/`emoteplayer.dll` 注册语义）；`ncbind/ncbind.hpp`；`MsgIntf.h`→`TVPMsg.h`、`DebugIntf.h`→`TVPDebug.h`、`StorageIntf.h`→`archive/TVPStorage.h`、`ScriptMgnIntf.h`→`TVPScript.h`、`LayerIntf.h`→`tjsNativeLayer.h`、`LayerBitmapIntf.h`→`render/LayerBitmap.h`、`BitmapIntf.h`→`tjsNativeBitmap.h`、`GraphicsLoaderIntf.h`→`media/image/TVPGraphicsLoader.h`、`EventIntf.h`→`main/TVPEvent.h`、`WindowIntf.h` 同名、`tvpgl.h`→`gl/tvpgl.h`；`Material` 相关 spdlog 改 `CompatLog.h` 转 `TVPAddLog`。
- **渲染兼容层**：`CompatRenderManager : iTVPRenderManager` 委托 `krkrwgpu3::iTVPRenderBackend`：
  - `GetRenderMethod/GetOrCompileRenderMethod/CompileRenderMethod` 返回 `CompatRenderMethod`（记录 Motion 混合模式、alpha test、color/opacity/alpha_threshold 参数），映射 `AlphaBlend_color[_a]`/`PsAdd/Sub/Mul/ScreenBlend_color` 及 `*_AlphaTest` 到 W1 的 `MotionBlendMode`/`SetAlphaTest`；
  - `OperateTriangles` 将参照目标像素坐标/裁剪转换为后端 NDC 顶点+UV 索引后调用 `SetTarget/SetMotionBlend/SetAlphaTest/DrawMesh`，并维护目标代理/回写（`EnsureTargetHandle/EnsureSourceHandle/NotifyTargetDrawn` 等）；
  - `BeginStencil/EndStencil/applyStencilState` 转发 W1 后端 stencil 接口；`SetRenderTarget` 转发后端 `SetTarget`；`IsSoftware()` 返回 true，使 `PlayerRenderInternal` 走 accurate SLA 软件像素路径（`PrivateMotionGLL` GPU `Draw_GPU` 路径未启用）；
  - `getPrivateOpenGLRenderManager_guess()` 返回 Compat 单例；`motion_getD3DAvailable()` 使用 `!isCompatSoftware_guess()`。
- **纹理桥**：`BackendTexture2D : iTVPTexture2D` 包装后端 texture/target 句柄 + CPU shadow，支持 `GetScanLineForRead/GetPitch/GetPoint/SetPoint/Update/GetTextureHandle/IsCPUResident` 等，`CreateTexture2D` 走 backend `CreateTexture/UpdateTexture`，释放时 `DestroyTexture`（目标不销毁）。
- **容器类型**：当前 `tjsArray.h` 的 `tTJSArrayNI::Items` 为 `std::vector<tTJSVariant>`（参照为 `std::deque`）；已将 `RuntimeSupport.h` 的 `TJSArrayWithItems_guess::items`、`EmoteEngine.cpp` 的 `labels/frameArray` 统一为 `std::vector`。
- **注册与扩展**：`main.cpp` 按参照注册 `Motion`（23 常量 + 11 子类 + 2 函数）与 Layer 附加 `BezierPatch`/`MotionLayerExtensions`，`emoteplayer.dll` 预注册加载 `motionplayer.dll` 并追加 `EmotePlayer` 与 ResourceManager 解密 setter；保留当前项目 `Motion.enableD3D` 属性注册（Res/D3DEmote.tjs:3 依赖）。
- **兼容默认值**：`RenderCompat.cpp` 定义 `TVPCPUType = 0`（核心 CpuInfo 内部化）与 `TVPMaxTextureSize = 4096`；`CompatD3DIntf.h` 为 Phase 4 前的最小 D3D 桥壳（`D3DLayer::Draw/TransformPoint` no-op、`ParentModules` 占位 map）。

## 待办 / 已知限制（转 Phase 4 或收尾）

1. `CompatD3DIntf.h` 仍需替换为真实 `DrawDeviceD3D` 桥（D3DEmoteModule/D3DEmotePlayer 注册、D3DLayer 监听/矩阵/变换、模块映射、目标合成 `DrawEmoteTarget`）；当前 `D3DEmotePlayer`/`D3DEmoteModule` 未注册。
2. `hitTest`：`EmotePlayer/Player::hitTestRawCallback_guess` 已移植但坐标映射仍是 TODO（旧实现为目标像素坐标），且 `main.cpp` 尚未注册 `hitTest` 成员；`contains` 为参照几何空间。后续需补坐标变换并注册。
3. `PrivateMotionGLL`/准确 SLA 的 GPU mask 路径未启用（`IsSoftware()=true` 走软件像素路径）；`MotionLayerExtensions` 对当前 `tjsNativeLayer`/`LayerBitmap` 的适配已编译通过，运行时行为待设备验证。
4. `RenderCompat` 的 `OperateTriangles` 坐标/裁剪/目标回写与 `BackendTexture2D` 局部更新（整幅上传 shadow）需真机/用例验证。
5. 旧实现移除后 `DrawDeviceD3D` 的 D3DEmote 类面（D3DEmoteModule 等）在 Phase 4 补齐。

## 构建验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主 | `cmake --build .../S9/macos --target krkrwgpu3_macos -j 8` → PASS（完整链接） |
| Android C 组（wgpu） | S12/C-inject → PASS（284 目标，链接成功） |
| Android D 组（软件） | S12/D-api26 → PASS |
| 运行时冒烟 | macOS 宿主本轮报 `KR Metal output unavailable: surface open failed`（窗口会话环境问题），未执行 Motion 反射冒烟；转由 Android 真机/后续阶段验证 |
