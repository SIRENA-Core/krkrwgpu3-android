# wgpu 网格、遮罩与目标渲染实施方案（R6B 子项）

**状态**　2026-12-17 已实施 P1/P2（`KR_WGPU_GPU_MESH` 默认开启），P3 与 D3 遗留优化待定；实施结果见文末 §13。本方案对应 [Rust 调度与 wgpu 渲染实施方案](Rust调度与wgpu渲染实施方案.md)
的 R6B「GPU 纹理、离屏目标与同步」与 R6C「wgpu 图层管理器」的第一个可独立交付子集：
先把插件使用的纹理、离屏目标、网格绘制、遮罩与混合下沉到 wgpu GPU，解决 Live2D
在 wgpu 后端帧率过低的问题。CPU 图层管理器与窗口场景合成暂不迁移；软件后端与
现有「wgpu/software」宿主契约不变。

## 1. 背景与目标

**问题**　《炎孕6》Live2D 场景在 wgpu 后端约 3 fps，用户反馈帧数过低。

**实测（TB375FC，`7788b9f` 修复后的 wgpu 实验内核；源码基线 `0293062`）**

- wgpu：`SWRender perf: compose=997~1071 ms / 1000 ms 墙钟`，约 330 ms/帧；每秒
  `uploads=3`、`upload=1~3 ms`，瓶颈是 CPU 合成而不是上传。日志中相邻
  `Live2DModel.composite` 间隔约 337~386 ms。
- OpenGL 对照：`GLRender present` 每秒 10~12 次，`time=8~11 ms/s`，约 85~100 ms/帧。
- 同一个 Live2D 模型：114 个 drawable、13 个带遮罩；每帧全部重算顶点并绘制。

**根因**　[TVPWgpuBackend](../cpp/core/render/wgpu/Backend.inc#L2) 继承
`TVPSoftwareRenderBackend`，只接管窗口纹理的 CPU 镜像上传与最终呈现。Live2D /
Emote / DrawDeviceD3D 使用的
[纹理、目标、遮罩与 DrawMesh](../cpp/core/render/TVPCompositor.h#L108) 全部落在软件
实现：

- [DrawMeshesInto](../cpp/plugins/krkrlive2d.cpp#L2210) 与
  [BuildDrawableMask](../cpp/plugins/krkrlive2d.cpp#L1000)：每帧对 1920×1080 画布做
  CPU 光栅；每个带遮罩的 drawable 还会整屏 `ClearTarget(true)`（13 × 8.3 MB/帧）。
- [软件 DrawMesh](../cpp/core/render/TVPCompositor.cpp#L989)：除无遮罩/不透明/无色偏的
  `DrawSeparableTriangle` 快路径外，逐像素重心测试、浮点 UV、最近邻采样、浮点调制与
  通用 `BlendPixels` 分支。
- 次级开销（本方案不消除，见 §3）：[Live2DBlitToLayer](../cpp/plugins/krkrlive2d.cpp#L2489)
  每帧 207 万像素反预乘与图层更新；
  [OverlayToScreen](../cpp/plugins/krkrlive2d.cpp#L2376) 在软件能力下先拷 8 MB 到
  `g_overlayTex` 再整幅上传（[Backend.inc#L106](../cpp/core/render/wgpu/Backend.inc#L106)）。

**目标**

1. wgpu 后端为 `iTVPRenderBackend` 提供真实的 GPU 纹理、离屏目标、网格、遮罩与
   混合；Live2D 模型合成不再经过 CPU 光栅。
2. wgpu 下 underlay 直接以 GPU 目标作为呈现层，去掉 `g_overlayTex` 拷贝与整幅上传。
3. 验证 Live2D（《炎孕6》）、Emote（《猫娘乐园1》）画面与 GL 后端一致，性能明显
   高于现状并在 TB375FC 上达到可玩帧率（目标稳态 ≥30 fps）。
4. 保持：软件后端行为不变；`-render=wgpu|software` 宿主契约与启动回退不变
   （wgpu 启动失败仍回退 software）；arm64-only；不引入新第三方 crate；
   `libkr_*` 不泄漏为导出符号；16 KiB 页对齐与现有 ABI 检查保持通过。

**非目标（本方案不覆盖）**

- R6C 完整 CPU 图层管理器迁移、文字/字体/视频 GPU 化、`LayerDrawRect` /
  `LayerSetBlend` 的 GPU 实现（DrawDeviceD3D/R6C 后续阶段）。
- GL 后端的 Live2D 性能优化、软件后端光栅优化（保留作对照）。
- 原生 ETC2 GPU 采样（Live2D 现走 CPU 解码 KTX→RGBA8 上传，见
  [EnsureGpuTextures](../cpp/plugins/krkrlive2d.cpp#L2087)；后续可选）。
- Rust 调度（R3）与 P1–P4 平台迁移；`armeabi-v7a`、API<29 行为不变。

## 2. 范围与后端接口映射

| `iTVPRenderBackend` 方法 | 现状（wgpu） | 本方案 |
| --- | --- | --- |
| `CreateTexture` / `UpdateTexture` / `DestroyTexture` | 软件 CPU 像素数组 | wgpu `RGBA8Unorm` 纹理，`queue.write_texture` 上传 |
| `CreateTarget` / `DestroyTarget` / `SetTarget` / `ClearTarget` | CPU `Target::pixels` | wgpu `RGBA8Unorm` 可渲染纹理；清除用 render pass `clear` |
| `UpdateTargetTexture` | `memcpy` 像素 | 写入目标纹理 |
| `GetTargetTexture` | 返回 Target 句柄 | 返回目标纹理句柄，可作 `DrawMesh` 纹理/遮罩与 underlay 层源 |
| `LockTarget` / `UnlockTarget` | 返回 CPU 缓冲指针 | 仅按需 GPU→CPU 回读（`copy_texture_to_buffer` + map）；方向保持自上而下，`bottomUpReadback=false` |
| `SetMask` / `SetMaskInverted` / `SetBlendMode` / `DrawMesh` | 软件光栅 | 提交网格命令，由 Rust presenter 在 GPU 上执行（见 §3、§4） |
| `DrawWindowTexture` / `UpdateWindowTexture` / `CreateWindowTexture` / `DestroyWindowTexture` | CPU Target 镜像 + 脏区上传 + 呈现层 | 保持 CPU 镜像语义（KAG 软件图层管理器仍写给 CPU），改用新句柄 API |
| `DrawWindowTexturePremultiplied` | 固定 id=1 上传 `g_overlayTex` | 句柄为 GPU 目标时直接作为呈现层；句柄为 CPU 窗口纹理时走旧路径 |
| `DrawWindowTextureScreen` | 呈现层，混合 2/3（按 `TVPUnderlayPresented`） | 不变（场景仍在 CPU 合成后上传） |
| `ProbeSceneTexture` | 扫描 CPU 场景目标 | 不变（场景仍是 CPU 镜像，无 GPU 回读） |
| `LayerSetBlend` / `LayerDrawRect` | 软件 CPU 合成 | 本轮保持软件（DrawDeviceD3D 未在 wgpu 启用），后续阶段迁移 |
| `CreateETC2Texture` / `LockTexture` | 基类返回 `nullptr` | 不变（Live2D 已软件解码；后续可选） |

## 3. 语义基线（以 GL 后端为准）

GPU 目标/网格路径的像素语义以
[GL 网格片元着色器](../cpp/core/render/TVPCompositor.cpp#L1297) 与
[GL SetBlendMode](../cpp/core/render/TVPCompositor.cpp#L2067) 为基线；软件后端的
遮罩二值阈值（α≥128）与整数舍入差异不复制到 GPU 路径，画面验收对照 GL。

- **顶点**：`pos.xy` 已是 NDC（[-1,1]），`uv` 为归一化纹理坐标；索引 `uint16`，三角形
  列表。目标视口 = 目标像素尺寸；不启用深度测试与面剔除（与 GL 一致）。
- **采样**：纹理与遮罩 `RGBA8Unorm`、`CLAMP_TO_EDGE`、线性过滤（与 GL
  `CreateTexture` / `CreateTarget` 参数一致）。
- **遮罩**：像 GL 一样按片元屏幕坐标采样 `maskColor = texture(mask, fragCoord / targetSize)`；
  取 `maskVal = maskColor.a`，反向遮罩取 `1 - maskVal`，`color *= maskVal`
  （作用于 RGBA，连续覆盖率而非二值）。
- **片元顺序**：`color = texture(tex, uv)` → 遮罩乘法 → 若启用 uniform color（模式 21）
  `color = vec4(uniformColor.rgb, uniformColor.a * color.a)` → `color *= colorModulation`
  → `color.a *= opacity` → 若为 PMA 模式（30/31/32）`color.rgb *= color.a`。
- **混合模式**（wgpu `BlendComponent`；模式 6 由 C++ 跳过不提交）：

| 模式 | 含义 | 预乘 | RGB（src, dst, op） | Alpha（src, dst, op） |
| --- | --- | --- | --- | --- |
| 0 / 3 | alpha | 否 | SRC_ALPHA, ONE_MINUS_SRC_ALPHA, Add | ONE, ONE, **Max** |
| 1 / 4 | 乘性旧约定 | 否 | DST_COLOR, ONE, Add | ZERO, ONE, Add |
| 21 | uniform color | 否 | SRC_ALPHA, ONE_MINUS_SRC_ALPHA, Add | SRC_ALPHA, ONE_MINUS_SRC_ALPHA, Add |
| 30 `MBC_PMA_NORMAL` | Live2D normal | 是 | ONE, ONE_MINUS_SRC_ALPHA, Add | ONE, ONE_MINUS_SRC_ALPHA, Add |
| 31 `MBC_PMA_ADD` | Live2D additive | 是 | ONE, ONE, Add | ZERO, ONE, Add |
| 32 `MBC_PMA_MUL` | Live2D multiplicative | 是 | DST_COLOR, ONE_MINUS_SRC_ALPHA, Add | ZERO, ONE, Add |

- **目标**：`RGBA8Unorm`，`RENDER_ATTACHMENT | TEXTURE_BINDING | COPY_DST | COPY_SRC`；
  `ClearTarget(true)` 清为 (0,0,0,0)，`false` 不清。GL 目标的深度附件当前未被网格
  管线使用，本轮不建深度缓冲。
- **方向**（实施后修正）：WebGPU 目标与 GL 一样按 NDC y 向上渲染；作为呈现层采样
  与上传纹理同向、不翻转。`LockTarget` 回读采用**自下而上**行序（与 GL `glReadPixels`
  一致），能力位 `bottomUpReadback=true`：Emote 的顶点约定为 (-1,-1)=目标左上，依赖
  「GL 类目标渲染 + 自下而上回读」得到正向 KAG 图层（直接 `memcpy`）；Live2D 的
  `Live2DBlitToLayer` 已按 `bottomUpReadback` 翻转，underlay 直接采样目标纹理不受影响。
  实现前曾按自上而下回读，导致 Emote 图层上下颠倒，已由方向用例与真机截图发现并修正。
- **呈现层**：保留现有 `KrLayer` 的 4 种混合（straight/premultiplied/opaqueRGB/
  keyedRGB）与调用顺序；underlay（GPU 目标）以 premultiplied 入队，场景窗口纹理层
  仍按 `TVPUnderlayPresented` 选择 opaqueRGB 或 keyedRGB。

## 4. 目标架构

```text
插件/图层（krkrlive2d.cpp、emoteplayer、…）
   │  iTVPRenderBackend：CreateTexture / CreateTarget / SetTarget /
   │  ClearTarget / SetMask / SetBlendMode / DrawMesh / GetTargetTexture /
   │  DrawWindowTexturePremultiplied / LockTarget
   ▼
TVPWgpuBackend（cpp/core/render/wgpu/Backend.inc）
   ├─ GPU 资源表：C++ 句柄 ↔ Rust 资源 id（纹理、目标）
   ├─ 每帧网格命令缓冲：目标/纹理/遮罩句柄、混合模式、opacity、modulation、
   │  uniformColor、顶点/索引副本（仅借用调用期内存）
   ├─ 窗口纹理 CPU 镜像 → 纹理上传 + 呈现层（现有逻辑迁移到新句柄）
   └─ 能力：normalizedWindow=false、bottomUpReadback=false、
      sampleTargetAsWindow=true、cpuTarget=false（仅对 GPU 目标）
   │  C ABI（rust/presenter/krwg.h）
   ▼
Rust presenter（rust/presenter）
   ├─ 设备/呈现器（进程内单实例，SDLThread 独占）：Instance/Adapter/Device/Queue
   ├─ Surface：独立于设备，Home/恢复重建只重配置交换链，不销毁 GPU 资源
   ├─ 资源：Image/Texture（RGBA8）、Target（RGBA8 + view + bind group）
   ├─ 管线：window pipeline（现有 window.wgsl）＋ mesh pipelines（mesh.wgsl，
   │  按上表 6 种混合模式预建）
   ├─ 每帧提交：网格命令 → 目标 render pass；present → surface pass（层可引用
   │  上传纹理或 GPU 目标）
   └─ 回读：目标 → 对齐 staging buffer → map（仅 LockTarget 触发）
```

**Rust presenter 生命周期调整（核心决策 D1）**　把当前 `Output`（实例/设备/交换链/
资源一体，`krwg_open` 按 Surface 代际重建）拆为设备/呈现器与 Surface 两部分：

- 设备、队列、管线、纹理/目标表在引擎启动时创建一次并跨 Surface 代际存活。
  Home/恢复只关闭并重开 Surface（交换链重配）；GPU 纹理与目标无需重传或重建，
  避免恢复时 Live2D 纹理整包重传与资源失效。
- 次选方案（不推荐）：维持 per-generation `Output`，后端暴露 epoch 让插件在代际
  变化后重建纹理/目标。需要给 Live2D/Emote/其它插件逐一加重建逻辑，且恢复时重新
  解码/上传全部模型纹理，代价与复杂度更高。
- 现有 Android Surface 销毁同步语义不变：UI 线程先撤销代际并隐藏/脱离子图层，
  SDLThread 在驱动调用边界核对代际；关闭 Surface 时仍先等待在途命令完成
  （沿用 `tests/wgpu` 的销毁同步约束）。

## 5. C ABI 设计（rust/presenter/krwg.h v2）

新增 ABI 以独立函数提供，版本号在 `krwg_abi_version()` 校验；v1 的
`krwg_open/close/release/upload/present` 保留在 Rust 侧供 `tests/native` 与
`tests/wgpu` 独立探针使用，内核 C++ 已全部迁移到 v2（最终载入函数名为
`krwg_present_layers`、`krwg_target_read` 等，见
[`rust/presenter/krwg.h`](../rust/presenter/krwg.h)）。草案（实际签名以头文件为准，
`krwg_target_read` 为自下而上回读）：

```c
struct KrPresenter;  // 设备、队列、管线与资源表；单线程独占
struct KrSurface;    // 独立子图层窗口；可与 KrPresenter 分离开关

uint32_t krwg_abi_version(void);
struct KrPresenter* krwg_presenter_create(void);
void krwg_presenter_destroy(struct KrPresenter* p);

struct KrSurface* krwg_surface_open(struct KrPresenter* p, void* nativeWindow,
                                    uint32_t width, uint32_t height);
void krwg_surface_close(struct KrPresenter* p, struct KrSurface* s);

// 纹理与目标（RGBA8Unorm，clamp + linear）；返回 0 表示失败
uint64_t krwg_texture_create(struct KrPresenter* p, uint32_t w, uint32_t h);
bool krwg_texture_upload(struct KrPresenter* p, uint64_t tex, uint32_t x, uint32_t y,
                         uint32_t w, uint32_t h, uint32_t pitch,
                         const uint8_t* data, size_t len);
void krwg_texture_destroy(struct KrPresenter* p, uint64_t tex);
uint64_t krwg_target_create(struct KrPresenter* p, uint32_t w, uint32_t h);
bool krwg_target_upload(struct KrPresenter* p, uint64_t target,
                        uint32_t w, uint32_t h, uint32_t pitch,
                        const uint8_t* data, size_t len);
// 回读：先提交相关写入，再 copy_texture_to_buffer + map；输出自上而下、紧凑行距
bool krwg_target_read(struct KrPresenter* p, uint64_t target,
                      uint8_t* dst, size_t len, uint32_t pitch);
void krwg_target_destroy(struct KrPresenter* p, uint64_t target);

// 每帧 GPU 命令（按调用顺序累积，krwg_present 前统一编码提交）
bool krwg_target_clear(struct KrPresenter* p, uint64_t target, uint32_t rgba);
struct KrMeshCmd {
    uint64_t target;       // 当前渲染目标
    uint64_t texture;      // 源纹理（纹理或目标，不可等于 target）
    uint64_t mask;         // 0 表示无遮罩；否则为遮罩目标
    uint32_t flags;        // bit0: mask_inverted, bit1: uniform_color_enable
    uint32_t blend;        // 0/1/3/4/21/30/31/32（6 由 C++ 跳过）
    float opacity;
    float modulation[4];
    float uniform_color[4];
    uint32_t pad[2];
};
bool krwg_draw_mesh(struct KrPresenter* p, const struct KrMeshCmd* cmd,
                    const float* vertices, uint32_t vertex_count,
                    const uint16_t* indices, uint32_t index_count);

// 层描述扩展：层源可以是上传的镜像纹理或 GPU 目标（同命名空间句柄）
struct KrLayerV2 {
    uint64_t resource;
    float rect[4];         // 归一化 left/top/width/height
    uint32_t blend;        // 0 straight, 1 premult, 2 opaqueRGB, 3 keyedRGB
    uint32_t pad;
};
// 1 已提交，0 重试，-1 失败；无元素指针在返回后存活
int32_t krwg_present(struct KrPresenter* p, struct KrSurface* s,
                     const struct KrLayerV2* layers, size_t count);
```

**实现要点**

- 纹理与目标共用单调递增 64 位资源表；`krwg_draw_mesh` / `krwg_target_*` 校验资源
  存在、类型正确、尺寸上限（`max_texture_dimension_2d` 且 ≤8192）、索引不越界、
  `texture != target`、`mask != target`、单批上限（如 4096 命令、单次 65536 顶点 /
  262144 索引、每帧 64 MiB 暂存）。任一校验失败返回 false 并置 presenter 错误标记；
  C++ 走 `wg::Failed()` → 现有重试/`FailOutput` 路径，不允许部分命令生效后报成功。
- `krwg_draw_mesh` 立即把顶点/索引/参数复制到 Rust 侧的按帧暂存缓冲（高水位复用、
  按需增长，不逐次分配）；参数写入按 256 字节对齐的动态 uniform 缓冲区。
- `krwg_present` 单次编码并提交：依命令顺序按目标分组合成 render pass（首次清除可用
  pass `LoadOp::Clear`，其余 `Load`），然后 surface pass 按 `layers` 顺序绘制
  （绑定目标纹理或上传纹理的 bind group），完成后 present 与 `device.poll`。
- 网格管线：`mesh.wgsl` 顶点直通 NDC/UV，片元按 §3 公式实现（遮罩按
  `@builtin(position).xy / target_size` 采样，uniform 携带 target_size）；6 个
  blend state 预建管线，共享同一 shader 与布局。
- 现有窗口镜像层继续使用 `krwg_upload`-等价的 `krwg_texture_upload`（保留“首次上传
  必须整幅、尺寸变化重建”的语义），呈现层引用其资源句柄；目标作为 underlay 层时
  直接引用目标纹理，不再经 `g_overlayTex`。
- `LockTarget`：新增 `krwg_target_read`；仅当调用方请求回读时执行 GPU→CPU 拷贝
  （256 字节行对齐 staging），C++ 仍返回 `pitch = width*4` 的紧凑缓冲，供
  `Live2DBlitToLayer` 等既有代码无感使用。
- 失败注入：`tests/render/wgpu_failure.cpp` 的链接包装扩展到 `krwg_texture_create/
  upload`、`krwg_target_create`、`krwg_draw_mesh`，支持“每代第一次 GPU 操作拒绝”
  的回归测试。

## 6. C++ 侧改动

- [Backend.inc](../cpp/core/render/wgpu/Backend.inc)：
  - 保留对 `TVPSoftwareRenderBackend` 的继承以复用 CPU 窗口纹理、`ProbeSceneTexture`
    与未迁移的图层/场景方法，但覆盖全部 GPU 资源与网格方法（§2 表）。
  - `Capabilities()` 覆盖为 `{normalizedWindow=false, bottomUpReadback=false,
    sampleTargetAsWindow=true, cpuTarget=false}`，让
    [OverlayToScreen](../cpp/plugins/krkrlive2d.cpp#L2376) 走
    `GetTargetTexture + DrawWindowTexturePremultiplied` 直连路径。
  - 窗口镜像（`Mirror`）改为持有 Rust 纹理句柄与脏区；`Draw` 走新上传接口，
    `DrawWindowTexture*` 以资源句柄入队；删除固定 id=1 的 underlay 特例。
  - `BeginFrame` 清空按帧命令与暂存；`SetTarget`/`ClearTarget`/`SetMask` 等只更新
    后端状态，`DrawMesh` 生成命令；`EndFrame` 不提交（呈现时统一提交）。
  - `LockTarget` 分配/复用紧凑缓冲并调用 `krwg_target_read`；`UpdateTargetTexture`
    调 `krwg_target_upload`。
- [Output.h](../cpp/core/render/wgpu/Output.h) / [Output.cpp](../cpp/core/render/wgpu/Output.cpp)：
  `Prepare(startup)` 改为先创建 presenter（一次）再等待并打开 Surface；代际变化只
  关闭旧 Surface 并打开新 Surface；`Generation()`/`Present()`/`Queue()` 语义保持，
  `Close()` 在停机或启动失败时销毁 presenter。
- [sdl3_entry.cpp](../cpp/environ/sdl3/sdl3_entry.cpp)：除既有失败日志/回退外无需改动；
  保持 `wgpu unavailable before startup, falling back to software` 与呈现重试路径。
- 插件侧尽量不改：`krkrlive2d.cpp` 的 GPU 纹理/目标/网格调用沿用现有接口；仅需
  确认 `g_overlayTex` 回退分支不再进入（由能力位驱动），并保持
  `Live2DBlitToLayer` 的 `LockTarget` 使用方式（回读改为按需 GPU 拷贝）。

## 7. 分阶段实施与验收门

| 阶段 | 内容 | 验收（每阶段独立可回退） | 预估 |
| --- | --- | --- | --- |
| P0 分项计时 | `KR_SCENE_TRACE`-style 轻量计数或临时日志，拆分 wgpu 每帧：Live2D `DrawMeshesInto`、遮罩、`Live2DBlitToLayer`、`UpdateToDrawDevice`、`TVPRenderOnce`、上传/呈现 | TB375FC 复测 Live2D 场景；确认网格/遮罩光栅占比 >60%，记录基线与 GL 对照；否则先重排优先级 | 0.5 天 |
| P1 呈现器设备/资源 | Rust presenter 设备与 Surface 拆分；`krwg` v2 纹理/目标/上传/清除/回读/层引用；C++ `Output.cpp` 与 Backend 窗口镜像迁移；`tests/gpu.rs` 扩充；`tests/wgpu` 探针与 `wgpu_failure` 适配 | Rust GPU 单测（Metal + Android Vulkan）：资源生命周期、非法输入拒绝、目标清除/回读、目标作层、关闭重开 Surface 后资源仍有效；`wgpu.py --isolated` 全过；无性能回退、无资源泄漏 | 1.5 天 |
| P2 GPU 网格/遮罩/混合 | `mesh.wgsl`、6 种混合管线、uniform/暂存、`krwg_draw_mesh`；`TVPWgpuBackend` 覆盖网格/遮罩/目标方法；underlay 目标直连；失败注入扩展 | 单测按像素对比各混合模式、遮罩/反向/覆盖率、modulation/opacity/uniform color、目标清除与回读方向；真机《炎孕6》Live2D 与 GL 对照一致（多动作帧、舌/勃起、遮罩反转、静态 CG 切换、对话框、读档）；《猫娘乐园1》Emote 场景正常；`wgpu.py`（含默认/回退/恢复/黑帧/重试）全过；性能门：稳态 ≥30 fps 或达到与 GL 相当以上，日志无每帧整屏 CPU 网格/目标往返 | 2~3 天 |
| P3 后续 | 残余瓶颈（Live2D 桥回填、CPU 场景合成）、`LayerDrawRect/LayerSetBlend` GPU 化（DrawDeviceD3D/R6C）、ETC2 原生纹理、异步回读 | 按新测量立项；不在本方案验收范围 | — |

**功能回退开关（建议 D2）**　P1/P2 期间用编译选项（如 `KR_WGPU_GPU_MESH`，
默认在验收前可切换）保留旧 CPU 路径，便于同机 A/B 与故障隔离；验收通过后移除或
默认启用。不引入运行时开关到宿主契约。

## 8. 测试计划

1. **Rust GPU 单测**（`rust/presenter/tests/gpu.rs`，Metal 主机 + Android Vulkan）：
   - 资源：纹理创建/上传/越界/行距/尺寸上限；目标创建/清除/上传/回读（行序、行距、
     256 对齐）；销毁后再用被拒绝；`target != texture/mask` 校验。
   - 网格：按 §3 公式逐模式（0/3、1/4、21、30、31、32）对比 CPU 参考像素（±1）；
     遮罩覆盖率与反向遮罩；modulation/opacity/uniform color；三角索引与顶点边界；
     多目标、多命令顺序；同一目标多次清除/绘制；目标作源纹理（非当前目标）。
   - 呈现：层引用目标纹理直出（premultiplied）与上传纹理混合；Surface 关闭重开
     后资源与图像仍可呈现（同一 presenter）。
2. **真机契约与会话回归**（TB375FC）：
   - `wgpu.py --isolated`：touch、static 三代恢复、black、default、no-output 回退
     software；新增/扩展重试注入：每代第一次纹理/网格操作被拒后同代恢复。
   - `tests/wgpu` R5 探针（若保留 v1 ABI 则同步更新）：销毁同步、启动回退。
3. **游戏回归**：
   - 《炎孕6》Live2D 场景（隔离 fixture，正常 UI 读档 001-01）：与 GL 截图/姿态
     对照、动画持续、静态 CG 切换、对话框、退出与恢复 10 次；记录帧间隔
     （`frame_intervals.py --wgpu` 或 `SWRender perf` 替代计数）。
   - 《猫娘乐园1》Emote 立绘场景：读档、动画、文本推进与四角触摸坐标。
   - 软件后端与 GL 后端回归（`wgpu.py`、Emote/Live2D 现状不变）。
4. **构建与静态检查**：wgpu Release 构建、`script/package-tyn.sh`（符号不泄漏、
   NEEDED、16 KiB 对齐）、双 ABI SDK `assembleRelease` 与 AAR 符号核对、
   `git diff --check`。

## 9. 性能目标与度量

- 现状基线（TB375FC，《炎孕6》Live2D）：wgpu 约 3 fps（330 ms/帧，compose≈1 s/s）；
  GL 约 10~12 fps。
- 验收目标：wgpu 稳态 **≥30 fps**，且不低于 GL 对照；正常帧无 CPU 网格光栅、
  无整屏目标回读/上传（Live2D 桥回填的 `LockTarget` 除外，其耗时单列）。
- 度量：日志分项计时（§7 P0）与 `frame_intervals.py`/SurfaceFlinger 帧间隔；
  另记录 GPU 内存（目标 + 纹理 + 暂存）、RSS 与 10 分钟长稳资源曲线。
- 若 P2 通过但帧率仍受残余项（桥回填、CPU 场景合成）限制，转入 P3 另行优化，
  不把未达项记为通过。

## 10. 风险与对策

| 风险 | 对策 |
| --- | --- |
| GPU 与软件/GL 像素语义偏差（遮罩连续性、舍入、PMA） | 以 GL 为基线做像素单测与真机截图对照；已知软件二值阈值差异不复制；允许 ±1 舍入 |
| 目标/纹理随 Surface 代际失效 | D1 拆设备与 Surface，资源跨代际存活；单测覆盖关闭重开；失败时回退旧实现开关 |
| 销毁/恢复竞态与在途 GPU 工作 | 保持单线程驱动与代际核对；关闭 Surface 前等待提交完成；沿用现有 `tests/wgpu` 销毁约束 |
| Device lost / 校验错误 | `on_uncaptured_error`/设备丢失沿用；任一 GPU 命令失败置错误并拒绝部分成功，经现有 `RetryPresent`/`FailOutput` 处理 |
| GPU 内存增长 | 目标/纹理在模型销毁时释放；暂存缓冲高水位复用并有上限；长稳记录 RSS 与显存 |
| wgpu 依赖/构建变化 | 不加新 crate（沿用 wgpu 31.0.1、bytemuck、pollster、raw-window-handle）；CI 已默认 arm64 wgpu 构建；Cargo.lock 锁定 |
| Emote/D3D 共用接口回归 | 逐方法保持 GL 语义；Emote 场景真机回归；DrawDeviceD3D 本轮不启用 GPU 路径（沿用软件）并列入未覆盖 |

## 11. 预计改动文件

- `rust/presenter/krwg.h`、`src/{lib.rs, android.rs, gpu.rs(新), surface.rs(新),
  window.wgsl, mesh.wgsl(新)}`、`tests/gpu.rs`、`README.md`（无新增依赖）。
- `cpp/core/render/wgpu/{Output.h, Output.cpp, Backend.inc}`；
  `cpp/wgpu.cmake`（Cargo 依赖清单补新源文件）；`cpp/core/CMakeLists.txt` 与
  `CMakeLists.txt`（`KR_WGPU_GPU_MESH` 开关）；`cpp/environ/sdl3/sdl3_entry.cpp`
  （wgpu 分支按 Surface 代际清零失败计数）。
- `tests/render/wgpu_failure.cpp`、`tests/render/contracts.cmake`（注入包装改到
  `krwg_surface_open`/`krwg_texture_upload`）。
- 文档：本方案、实施记录。
- 未改动 `cpp/plugins/krkrlive2d.cpp`、`emoteplayer`（插件接口不变）。

## 12. 待确认决策

1. **D1 呈现器生命周期**：拆分设备/呈现器与 Surface（推荐，资源跨恢复存活）还是维持
   代际级 `Output` 并由插件按 epoch 重建资源。
2. **D2 过渡期回退开关**：P1/P2 是否加编译期开关（如 `KR_WGPU_GPU_MESH`）保留旧
   CPU 网格路径做同机 A/B，验收后移除或默认启用（推荐加）。
3. **D3 Live2D 桥回填**：本轮保持 `Live2DBlitToLayer` 走 `LockTarget` 回读（保证游戏
   侧图层/触摸判定语义不变），待 P2 计量后再决定是否降频/异步/跳过；若要求一次到位
   到更高帧率，可把桥回填优化并入 P2。
4. **D4 范围**：`LayerDrawRect/LayerSetBlend`（DrawDeviceD3D/R6C）与 ETC2 原生纹理
   留到后续（推荐）；如希望同轮覆盖需追加相应管线与回归。

## 13. 实施进展（2026-12-17）

P1 与 P2 已完成，`KR_WGPU_GPU_MESH` 默认 ON（OFF 保留旧 CPU 路径做同机 A/B，
已验证可构建且 `wgpu.py` 通过）。

**落地内容**

- Rust presenter：`lib.rs` 抽出共享纹理布局/图像创建与 `Compositor::record`；
  新增 `gpu.rs`（持久资源表：RGBA8 纹理/目标、上传/清除/回读、`mesh.wgsl` 6 种
  混合管线、按帧顶点/索引/uniform 暂存、bind group 缓存与整批命令校验）与
  `surface.rs`（v2 C ABI：`krwg_presenter_create/surface_open/close`、
  `krwg_texture_*`、`krwg_target_*`、`krwg_draw_mesh`、`krwg_present_layers`、
  `krwg_abi_version()==2`）。设备、队列、管线与 GPU 资源跨 Surface 代际存活；
  v1 `krwg_open/close/release/upload/present` 原样保留给独立探针。
- C++：`Output.{h,cpp}` 改为持久 presenter + 独立 surface，`warp` 注入改到
  `krwg_surface_open`/`krwg_texture_upload`；`Backend.inc` 在
  `KR_WGPU_GPU_MESH` 下把纹理/目标/遮罩/混合/DrawMesh 转发 GPU，underlay 目标
  直接作为呈现层（去掉 `g_overlayTex` 拷贝与整幅上传）；窗口镜像仍走 CPU Target +
  脏区上传，并保留按代际整幅重传以维持恢复期上传重试语义。
- 偏差与修正：
  1. GPU 目标 `LockTarget` 回读采用自下而上行序并上报 `bottomUpReadback=true`
     （原方案草案为自上而下）；原因见 §3，Emote 图层方向由此恢复正确。
  2. `cpp/wgpu.cmake` 的 Cargo `DEPENDS` 补齐新源文件，避免增量构建漏编。
  3. wgpu 呈现分支在新的 Surface 代际首次出现时清零 `failedPresents`/重试延迟，
     使恢复期间的临时无 Surface 失败不计入新代的失败次数（`wgpu.py --retry`
     每代一次拒绝/恢复）。
- 校验：Rust `tests/gpu.rs` 在主机 Metal（Apple M1 Pro）与真机 Mali-G615 Vulkan
  均 3/3 通过（方向、6 种混合、遮罩/反向/覆盖率、modulation/opacity/uniform color、
  回读行序与校验、目标作层、非法句柄/别名/索引越界）；`wgpu.py --isolated` 与
  `--retry` 全过；`renderer_contract` 退出 0。

**真机性能（TB375FC，`KR_WGPU_GPU_MESH=ON`，`7788b9f` 基础上按本方案修改）**

| 场景 | 改造前 | 改造后 | 备注 |
| --- | --- | --- | --- |
| 《炎孕6》Live2D（wgpu） | 约 3 fps（`compose≈1000ms/s`，330 ms/帧） | 约 20–23 fps（SurfaceFlinger P50 49.9 ms，>100 ms=0）；`uploads≈23–26/s`，`compose≈940ms/s` | 画面与 GL 对照一致；剩余 compose≈41 ms/帧 |
| 《猫娘乐园1》Emote（wgpu） | — | 约 39 fps（`uploads≈39–41/s`，`compose≈950ms/s`） | 画面方向修正后正常 |
| 旧 CPU 路径（`KR_WGPU_GPU_MESH=OFF`） | 约 3 fps | 保留可 A/B | 仅验证构建与 `wgpu.py` |

Live2D 剩余瓶颈计时（临时插桩，随后移除）：`Live2DBridge.blit` 平均
`LockTarget/read=24.4ms + 反预乘 loop=6.2ms + update≈0ms`，即约 31 ms/帧落在桥
回填（`LockTarget` 同步等待 GPU 执行 114 网格 + 8.3 MB 回读 + 2.07M 像素反预乘）。
按 D3 本轮保持回读语义；后续优化候选（未实施）：反预乘查表/NEON、GPU 回读异步化
或按需跳过/降频桥回填（需评估游戏侧图层与触摸判定）、场景仍走 CPU 合成（R6C）。
达到 ≥30 fps 仍需处理该桥回填项。
