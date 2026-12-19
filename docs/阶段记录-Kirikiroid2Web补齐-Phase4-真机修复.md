# 阶段记录：Kirikiroid2Web 补齐 Phase 4 真机修复（Emote 立绘缺失）

- 日期：2026-12-19
- 基线 HEAD：`683d27f`（Phase 4）
- 设备：Lenovo TB375FC（`HA2DY81R`，Android 16 arm64）
- 夹具：《猫娘乐园1》非 D3D / SeparateLayerAdaptor 路径

## 现象

加载存档后背景与对话框正常显示，但两名角色（バニラ / ショコラ）立绘完全缺失；软件合成 `SWRender perf compose ≈ 920ms`。设备侧为 Android C 组 nativehost，当前会话 wgpu 在启动前回退软件（`surface open failed`）。

## 根因

- 角色层由 `SeparateLayerAdaptor` 创建为 `バニラ` / `ショコラ` 下的子层；首帧 `meshType=0` 的 `Layer.affineCopy` 路径正常写入子层像素。
- 稳定帧后渲染项变为 `meshType=2`（composite mesh），走 `Layer.meshCopy` → `MotionLayerExtensions::renderMesh_guess` → `CompatRenderManager::OperateTriangles`，目标是图层 `MainImage` 的软件纹理而非合成目标。
- `CompatRenderManager::EnsureTargetHandle(target,false)` 为这类非 `BackendTexture2D` 目标创建 `ProxyTable` 代理渲染目标；绘制后 `NotifyTargetDrawn` 调用 `FlushProxyBackToOriginal` 时未先调用 `InvalidateShadowFromBackend()`，代理包装的 CPU shadow 仍是创建时的透明内容，导致 `GetScanLineForRead` 返回旧透明像素并回写覆盖图层 `MainImage`（`alphaNZ=0`）。同时每次绘制前未从原目标重载内容，CPU 侧 `clearWholeLayer`/填充修改无法反映到代理目标。

## 改动

- `cpp/plugins/motionplayer/RenderCompat.cpp`
  - `CompatRenderManager::NotifyTargetDrawn`：非 `BackendTexture2D` 代理回写前先 `InvalidateShadowFromBackend()`，强制从后端目标回读再写回原纹理。
  - `CompatRenderManager::OperateTriangles`：目标句柄获取改为 `EnsureTargetHandle(target, true)`，每次绘制前从原目标纹理同步最新内容到代理目标。

## 验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主构建（`S9/macos`） | PASS |
| Android C 组（wgpu，`S12/C-inject`） | PASS |
| Android D 组（软件，`S12/D-api26`） | PASS |
| 真机验收（TB375FC，C 组构建） | PASS：加载存档后背景、对话框、Chocola 与 Vanilla 立绘均正确显示，角色表情/姿势与 UI 正常；无脚本异常，日志无临时 DBG 输出（当前会话 wgpu 回退软件输出） |
| 真机验收（TB375FC，D 组软件构建） | PASS：`Selected Render: software`，同样的读档场景立绘/UI 正确，无脚本异常 |

## 遗留

- 本次真机会话 wgpu 仍回退软件输出，软件合成约 920ms；wgpu 硬件呈现路径与帧率需在 wgpu 可用的宿主/启动条件下复核。
- D3DEmote / DrawDeviceD3D 分支仍需对应游戏或开关下的真机场景验证。
