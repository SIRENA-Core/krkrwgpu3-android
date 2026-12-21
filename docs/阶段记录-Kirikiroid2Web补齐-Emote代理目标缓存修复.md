# 阶段记录：motionplayer 代理目标资源耗尽导致立绘缺失

- 日期：2026-12-20
- 基线 HEAD：`fcc72d4`（`native-arm64-fcc72d4-4`）
- 设备：Lenovo TB375FC（`HA2DY81R`，Android 16 arm64）

## 现象

《猫娘乐园1》读档后继续推进对话，角色立绘出现间歇性残缺：脸部/身体部件先后缺失或被纯色块替代，后续整名角色消失只剩零星头发/尾巴碎片；软件渲染路径同一流程画面正常。日志无脚本异常。

## 根因

- 非 `SeparateLayerAdaptor` 的直接绘制路径会为图层 `MainImage` 的软件纹理创建 `CompatRenderManager` 代理目标并做 GPU 绘制/回读。
- 带遮罩的 SLA 图层每帧通过 `assignImages` 共享 `MainImage`，下一帧 `GetTextureForRender` 在 `RefCount > 1` 时触发 `IndependNoCopy()` 重建纹理，产生新的 `iTVPTexture2D*` 指针。
- `CompatRenderManager::ProxyTable` 以纹理指针为键永久缓存 `BackendTexture2D` 代理，且从不清理或限额；每次纹理重建都会新增一个持久 GPU 目标。推进几次对话后 `TVPWgpuBackend` 的 `gpuTextures + gpuTargets` 达到 Rust presenter 的 `MAX_RESOURCES = 512`，后续 `CreateTarget`/`CreateTexture` 返回 0，`OperateTriangles` 静默跳过绘制，表现为构图逐层丢失/残缺。
- 软件渲染虽不受 512 GPU 资源上限影响，但同样存在代理表随指针重建增长的内存泄漏。

## 改动

| 文件 | 内容 |
|---|---|
| `cpp/plugins/motionplayer/RenderCompat.h` | 代理项新增 `LastUse`；目标代理表改为按 `(width,height)` 重建的 `std::unordered_map<uint64_t, ProxyEntry>`；新增 LRU 清理声明 |
| `cpp/plugins/motionplayer/RenderCompat.cpp` | 目标代理按尺寸共享并设 256 上限，源代理设 128 上限，超限按 LRU 删除代理并释放后端资源；`NotifyTargetDrawn` 按目标尺寸取回同一个代理完成回写；代理内容仍在每次绘制前完整重载并回读，保持同步语义不变 |

## 验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主构建（`S9/macos`，`krkrwgpu3_macos` + `plugin_tests`） | PASS |
| `tests/plugin-tests/run.sh` 全量 | **399 cases：360 passed / 0 failed / 39 skipped** |
| Android C 组增量构建（`S12/C-inject`，wgpu） | PASS |
| Android D 组增量构建（`S12/D-api26`，软件） | PASS |
| 真机 TB375FC（C 组 wgpu，隔离 fixture 读档推进 18 次） | PASS：立绘表情/姿势切换完整，无缺失、无残片；与同序列软件渲染逐帧一致 |
| 真机 TB375FC（C 组 wgpu，继续推进至 36 次） | PASS：角色特写与重新出现后的双人立绘均完整显示，无脚本异常 |
| 真机 TB375FC（C 组 `-render=software` 对照） | PASS：同序列画面一致 |

## 遗留

- SLA 路径每帧仍按图层同步回读/上传，活动 Emote 场景下 `SWRender perf compose` 约 1s（软件/GPU 两条路径均约 1s，属于独立的图层合成/插件路径性能问题，未在本次修复范围内）。
