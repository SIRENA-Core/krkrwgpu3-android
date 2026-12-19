# 阶段记录：Kirikiroid2Web 补齐 Phase 3 — W1 后端能力扩展

- 日期：2026-12-19
- 基线 HEAD：`69a3608`
- 关联设计：`docs/阶段记录-Kirikiroid2Web补齐-Phase3-渲染适配设计.md`

## 改动文件

| 文件 | 内容 |
|---|---|
| `cpp/core/render/TVPCompositor.h` | `iTVPRenderBackend` 新增 `MotionBlendMode` 枚举（0=Alpha、1=AlphaAdd、2=PsAdd、3=PsSub、4=PsMul、5=PsScreen）、`SupportsMotionPipeline`、`BeginStencil(void*)`、`SetStencil(maskRef, writeRef)`、`EndStencil`、`SetMotionBlend(int)`、`SetAlphaTest(int)`（默认空实现）；注释明确 packedColor→colorModulation / opacity=1.0、GL stencil 写掩码规则、alpha test 阈值 0..255 |
| `cpp/core/render/TVPCompositor.cpp` | Target 增加 stencil 缓冲；`BlendMotionPixels` 实现 6 种参照混合公式；软件后端实现 stencil 测试/写入（LEQUAL/ALWAYS/REPLACE/KEEP 与写掩码）、alpha test（调制后 src.a<threshold 丢弃）、motion 混合；DrawMesh 快路径条件排除 stencil/alphaTest/motion；`SetBlendMode` 退出 motion 路径 |
| `cpp/core/render/wgpu/Backend.inc` | 新增状态字段并转发；`SupportsMotionPipeline=true`；BeginStencil 通过 flags bit28 发 stencil-clear；`blend` 新码 40..45 对应 motion 混合；flags bits 2..3/4..11/12..19/20..27 传 stencil 模式/ref/写掩码/alpha 阈值 |
| `rust/presenter/krwg.h` | 保持 `KrMeshCmd` 布局不变（macOS `macos_output.cpp` 在别处逐字段拷贝），记录 flags 高位与 blend 新码约定 |
| `rust/presenter/src/gpu.rs` | `MeshBlend` 新增 MotionAlpha/MotionAlphaAdd/MotionPsAdd/MotionPsSub/MotionPsMul/MotionPsScreen；`StencilKey`；目标 `depth24plus-stencil8` 附件；motion 管线缓存（depth_write false、depth_compare Always、read_mask 0xFF、write_mask=maskRef、LessEqual/Always + Replace/Keep）；`ClearStencil` 指令；PsAdd/PsSub 通过目标颜色快照（`layer_snapshot` copy_texture_to_texture）在片元中读取 `d` 输出最终色 |
| `rust/presenter/src/mesh.wgsl` | `alpha_threshold` uniform（原 pad1）；调制后 `if (threshold>0 && color.a<threshold) discard`；PsAdd/PsSub 读快照输出最终色；PsMul/PsScreen 公式 |

## 参照语义与公式

- `MOTION_BLEND_ALPHA`：`rgb = s*s.a + d*(1-s.a)`，`a = s.a + d.a*(1-s.a)`（AlphaBlend_color_a）
- `MOTION_BLEND_ALPHA_ADD`：RGB 同上，`a = d.a`（AlphaBlend_color）
- `PS_ADD`：`rgb = mix(d, clamp(s+d,0,1), s.a)`，`a = d.a`
- `PS_SUB`：`rgb = mix(d, clamp(d+s-1,0,1), s.a)`，`a = d.a`
- `PS_MUL`：`rgb = d*(s.rgb*s.a + 1-s.a)`，`a = d.a`（wgpu Zero/Src + alpha Zero/One）
- `PS_SCREEN`：`rgb = d + s.rgb*s.a*(1-d)`，`a = d.a`（wgpu OneMinusDst/One + alpha Zero/One）

## 限制与待验证

- wgpu PsAdd/PsSub 每个 draw 增加一次整幅目标快照拷贝（快照纹理全局复用、按最大尺寸增长；连续同类不合并）；与旧 `SetMask` 同时使用返回失败而非静默错误。
- alpha 阈值 wgpu 端 8 位钳制 ≤255（motion 固定 64）；软件端保留原值。
- 未调用新接口时旧行为不变（旧 blend 码 0/1/3/4/6/21/30-32 语义不变，flags 新位默认 0）。
- 待验证：Android C（wgpu）/D（software）已编译链接通过；stencil/alpha-test/6 种 motion 混合像素级对照、性能与真机（Phase 3 W2/W4）后续执行；Rust presenter 单元测试由主会话在收尾阶段执行。
