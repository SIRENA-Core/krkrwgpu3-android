# 阶段记录：wgpu 回退、错误上报与横向细线修复

- 日期：2026-12-19
- 基线 HEAD：`a5403a4`（Phase 6）
- 设备：Lenovo TB375FC（`HA2DY81R`，Android 16 arm64）

## 现象

1. Android C 组在 TB375FC 上始终回退软件：`wgpu unavailable before startup, falling back to software: surface open failed`，软件合成约 920ms/帧。
2. 修复回退后 wgpu 路径画面出现随机横向细线与深色条带，尤其在角色图层顶部边缘。
3. `surface open failed` 掩盖了真实的初始化错误内容，难以定位。

## 根因

### 1. WGSL 非法赋值导致 presenter 初始化校验失败
- W1（`0ee64d8`）在 `rust/presenter/src/mesh.wgsl` 的 `PsMul`/`PsScreen` 分支使用了对多分量 swizzle 赋值：`color.rgb = ...`。WGSL 不允许这样赋值，`Device::create_shader_module` 在运行时解析失败：
  `ParseError { message: "invalid left-hand side of assignment" }`。
- `include_wgsl!` 在 Rust 编译期不做 naga 解析校验，因此构建不报错。
- `device.on_uncaptured_error` 仅把 `failed` 置 true、未保留错误；`krwg_surface_open` 检查到 `p.failed` 直接返回空指针，`Output.cpp` 统一记为 `surface open failed`，触发软件回退。
- 之前 macOS 宿主报的 `surface open failed` 同样是该问题，并非窗口会话环境问题。

### 2. 横向细线：目标纹理上传/回读方向不一致
- 目标纹理/GpuTarget 物理存储相对逻辑图层是上下颠倒的：绘制经 NDC y 进入物理底部、`krwg_target_read` 再翻回逻辑正向；`read_target` 逐行翻转后与引擎位图一致。
- 但 `krwg_target_upload` 按自上而下直接 `queue.write_texture` 写入物理目标，导致从图层位图重载的内容被垂直翻转。图层 `MainImage` 只增不减，而 `clearWholeLayer` 只清理当前 Rect 范围，边缘残留的旧行在上传时被翻到顶部，形成顶部深色横线与内部横纹。
- 临时 `ClearTarget(true)` 虽能遮住横线，但会清掉同一目标上多次绘制累积的内容，造成图层严重缺失，已弃用。

## 改动

| 文件 | 内容 |
|---|---|
| `rust/presenter/src/mesh.wgsl` | `PsMul`/`PsScreen` 分支改为整体向量赋值 `color = vec4f(...)`，修复 WGSL 校验 |
| `rust/presenter/src/surface.rs` | 新增线程安全 `LAST_ERROR` 与 `krwg_last_error`；对 adapter/device/presenter 创建与 surface 各失败分支写入具体原因；`Renderer::new` 与 `surface.configure` 用 validation error scope 捕获并汇总校验错误（保留首尾关键信息）；未捕获错误/device lost 也记录摘要；成功时清空错误 |
| `rust/presenter/krwg.h` | 声明 `krwg_last_error(char* dst, size_t capacity)` |
| `rust/presenter/src/gpu.rs` | `upload_target` 按目标物理行序垂直翻转上传 Top-Down 区域（支持小于目标高度的顶部区域），与绘制/回读方向一致 |
| `cpp/core/render/wgpu/Output.cpp`、`macos/macos_output.cpp` | 启动失败时把 `krwg_last_error` 细节追加到原有 reason 前缀（保留 `no output surface` / `surface open failed` 既有前缀契约） |
| `tests/plugin-tests/wgpu_presenter_test.cpp`、`tests/plugin-tests/CMakeLists.txt` | 新增 host `[wgpu]` 回归：presenter 创建/错误清空 + target 上传/回读方向一致 |
| `tests/render/wgpu_shader_contract.cpp`、`tests/render/contracts.cmake` | 新增 Android 设备契约 `wgpu_shader_contract`：真实 Vulkan 设备创建 presenter 校验 WGSL 管线，并验证 target 上传/回读方向 |

## 验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主 `krkrwgpu3_macos` | PASS |
| macOS `plugin_tests` 全量 | **399 cases：360 passed / 0 failed / 39 skipped**；`[wgpu]` 通过 |
| 临时注入非法 WGSL 验证错误上报 | 进入 `presenter validation failed: ... parsing error ... assigning each component individually` 细节路径（验证后已还原） |
| Android C 组（`S12/C-inject`，`KR_WGPU_GPU_MESH=ON`） | PASS |
| Android D 组（`S12/D-api26`，软件） | PASS |
| 设备 `wgpu_shader_contract` | PASS（Vulkan presenter 创建 + target 上传/回读方向） |
| 设备 TB375FC 猫娘乐园1（C 组构建） | PASS：`Selected Render: wgpu`、`Render backend initialized: wgpu`，立绘/表情/UI 画面正常，横向细线与深色条带消失，无脚本异常 |

## 剩余

- emote GPU 路径仍按图层逐次同步回读，设备帧率/耗时需后续与软件路径分别记录评估（本次软件合成 920ms 是回退软件的后果，wgpu 正常路径不再经过该软件合成）。
- wgpu 硬件路径的 30fps 目标、D3DEmote/stencil 专项场景仍按计划后续验收。
