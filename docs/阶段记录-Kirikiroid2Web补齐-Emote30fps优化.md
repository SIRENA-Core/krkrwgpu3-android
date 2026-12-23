# 阶段记录：Emote 活动场景 30fps 优化

- 日期：2026-12-20
- 基线 HEAD：`4843811`
- 设备：Lenovo TB375FC（`HA2DY81R`，Android 16 arm64）

## 现象与目标

《猫娘乐园1》读档后进入双角色 Emote 活动场景，`SWRender perf` 周期 `compose≈0.9–1.0s`，帧率远低于 30fps；wgpu 与软件两条路径均存在。目标：保持画面完整与动画正确的前提下，两条路径稳定达到至少 30fps。

## 根因

- KAG `onPaint` 在 `BeforeCompletion()` 内同步调用 `Player::draw(SLA)`，每个角色各一次；准确 SLA 路径每帧逐项创建/更新外部图层、执行软件栅格，并逐项经 `CompatRenderManager` 代理目标上传/回读。
- 软件路径对每个 geometryType2 网格逐像素执行通用浮点混合与全画布/包围盒扫描；例如单秒约 19–21 万三角形、1.2 亿包围盒像素、5500–6200 万三角形内像素，绝大部分为透明或覆盖混合。
- wgpu 路径逐项代理目标提交后再回读并写回图层主图，逐项 GPU 同步成为主要瓶颈；同时软件呈现每帧全缓冲清黑、逐像素除法坐标映射也占用额外时间。

## 改动

| 文件 | 内容 |
|---|---|
| `cpp/plugins/motionplayer/PrivateMotionGLL.cpp` / `.h` | 新增 `renderQueueToTexture_guess` / `renderQueueToMainImage_guess`：一次清空目标、批量提交全部可绘制项到单个 `BackendTexture2D` 目标、只回读/拷贝一层到主图；几何点复用 scratch 缓冲 |
| `cpp/plugins/motionplayer/PlayerRenderTargets.cpp` / `Player.h` | 准确 SLA 路径命中条件（非 `_priorDraw`、无内部 assign、无 outline/meshline、opacity 合法、颜色为中性或纯白）时走批量快速路径；按可见项裁剪并集计算量化后的目标 bounds；失败/不满足条件时回退准确路径并切换图层可见性 |
| `cpp/plugins/motionplayer/SeparateLayerAdaptor.cpp` / `.h` | 新增 `setAllLayersVisible(bool)`，快速路径成功时隐藏原 SLA 图层 |
| `cpp/plugins/motionplayer/RenderCompat.cpp` / `.h` | `OperateTriangles` 复用顶点/索引 scratch 缓冲，避免逐项动态分配 |
| `cpp/plugins/motionplayer/BackendTexture2D.cpp` | `CopyPixelsIntoShadow` 对 RGBA 走每行 `memcpy` 快路径并裁剪横向范围 |
| `cpp/core/render/TVPCompositor.cpp` | 新增 `MOTION_BLEND_ALPHA` / `MOTION_BLEND_ALPHA_ADD` 整数混合快路径（与参考 `BlendMotionPixels` 半入舍入一致）；新增可分 UV 光栅快路径与非可分扫描线行跨度光栅化（按边方程直接求行区间、增量缩放 UV、模板消除模式分支、内部 UV 免 clamp）；`LayerDrawRect` 的 `LBM_FILL` 使用 `std::fill_n` |
| `cpp/environ/android/software_output.cpp` | 软件呈现只清理黑边与行 padding；缓存列/行映射，RGBA8888 按源行生成 `scaledRow` 后 `memcpy` 到多行目标 |
| `tests/render/mesh_contract.cpp` | 新增 motion 混合模式在可分/偏斜 UV 路径下的逐像素参考对比，以及多纹素随机纹理下扫描线快速路径与通用路径的交叉校验 |

## 剖析与关键收益

- 软件路径每帧约 2 次 `Player::draw`；单秒剖析：`prepareRenderItems`≈7ms、批量命令构建≈7ms、`DrawMesh`≈310–350ms、回读/拷贝≈16ms、图层合成≈90–120ms。
- 非可分扫描线快速路径将单秒 `DrawMesh` 从约 310–350ms 降至约 190–220ms，批量渲染总耗时从约 360–410ms 降至约 250–275ms。
- 最终 `SWRender perf`（1 秒周期累计）：
  - 软件路径：`compose≈624–642ms`、`upload≈4–9ms`、`uploads≈40–41` → **40–41fps**（单帧平均 ≈15.2–15.6ms）；脚本连续点击推进 18 次期间 `uploads≈35–36` → **35–36fps**。
  - wgpu 路径：`compose≈898–920ms`、`upload≈6–12ms`、`uploads≈41–45` → **41–45fps**（单帧平均 ≈20–22ms）；连续点击推进 18 次期间 `uploads≈32–34` → **32–34fps**。wgpu 当前瓶颈为每角色一次 GPU 目标回读（单秒约 400–470ms），已满足目标。

## 验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主构建（`S9/macos`，`krkrwgpu3_macos` + `plugin_tests`） | PASS |
| `tests/plugin-tests/run.sh` 全量 | **399 cases：360 passed / 0 failed / 39 skipped** |
| Android C 组（`S12/C-inject`，wgpu） | PASS |
| Android D 组（`S12/D-api26`，软件） | PASS |
| 真机 `mesh_contract`（C 组 lib + 新回归） | PASS：`512 software mesh comparisons passed` |
| 真机 TB375FC 软件路径读档活动场景 | PASS：40–41fps，双角色/表情/UI 完整 |
| 真机 TB375FC 软件路径推进 18 次（检查点 6/12/18） | PASS：35–36fps，人物缩放/表情/双人画面完整，无脚本异常 |
| 真机 TB375FC wgpu 路径读档活动场景 | PASS：41–45fps，双角色/表情/UI 完整，`KR wgpu ready: Vulkan` |
| 真机 TB375FC wgpu 路径推进 18 次（检查点 6/12/18） | PASS：32–34fps，人物缩放/表情/双人画面完整，无脚本异常 |

## 遗留

- wgpu 路径仍存在每角色一次 GPU 目标回读同步；当前性能已达标，后续如需更高帧率可考虑异步回读或直接以 GPU 纹理参与图层合成。
- 本次未触发发版与 TyranorNext 运行库指向更新。
