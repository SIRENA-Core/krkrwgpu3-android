# Live2D 动态 CG 画面错乱问题 — 交接文档

> 日期：2026-09-10
> 游戏：yanyun6krkr（焰筵六）
> 场景：`sc_4_041_01h`（动态 CG，模型 `ev_cg041_01.l2d`）
> 仓库：`/Users/weiss/opencode/krkrwgpu3`（分支：安卓 so 库）
> 交接人：前一轮 AI 开发（Trae）

---

## 1. 问题现状（一句话）

动态 CG 场景不再黑屏/弹窗，模型可渲染上屏，但**纹理内容错乱**：
背景区为大片均匀色（灰白 197 或青色 0,20x,20x，取决于解码假设），
内容区为"轮廓正确的碎片 + 块级彩色噪声"。

## 2. 已确认正确的部分（不要重做）

| 层 | 状态 | 证据 |
|---|---|---|
| krkrlive2d/krkrgles 插件注册、脚本流程 | ✅ | 无异常弹窗，模型正常 load/instantiate |
| Cubism Core 实例化（params=152/drawables=282） | ✅ | Core 6.0.1 加载成功 |
| 顶点/UV/渲染顺序/不透明度 | ✅（大体） | 碎片轮廓与 CG 形状吻合，跨块连续 |
| FBO 合成与上屏（pre-present hook + 贴图交换） | ✅ | 画面能稳定显示 |
| **ETC2 RGB 块解码器**（5 模式位域） | ✅ 已验证 | 与官方 ETCPACK `etcdec.cxx` 编译金标准**逐字节一致**（1024 随机块，0 diff）。见 `/tmp/etc2test/`（harness: test.cpp + ref.cpp + synth.ktx） |
| **EAC alpha 半块解码器** | ✅ 已验证 | 32 随机块与官方 alphaTable 输出逐字节一致 |
| KTX1 头解析 + 体部 imageSize 前缀（4B/mip） | ✅ | hex dump 实证（见 §4） |

## 3. 当前卡点（本问题的核心）

**KTX 纹理体部的真实布局未定**。头部声明 `internalFormat=0x8e8c`
（GL_COMPRESSED_RGB8_ETC2，8B/块），但体部实际大小与多个假设矛盾。

### 3.1 已知事实（hex dump 实证，logcat `ktxhdr*`/`ktxbody*`，代码已移除）

```
头部（标准 KTX1，全 LE）:
  [36..39]=00 10 00 00 → width=4096
  [40..43]=00 10 00 00 → height=4096
  [56..59]=02 00 00 00 → mipLevels=2
  [60..63]=00 00 00 00 → kvDataBytes=0 → texBodyOffset=64

体部开头（texBodyOffset=64 起）:
  [0..3]   = 00 00 00 01   ← LE = 0x01000000 = 16777216 = 4096²×1B
  [4..19]  = 20 ff ff ff ff ff 03 00 | ac aa aa aa 00 00 00 00
  [16..31] = 00 00 00 00 20 ff ff ff ff ff 03 00 ac aa aa aa
  （[4..19] 与 [16..31] 内容错位 4 字节重复）
```

关键矛盾：
- `00 00 00 01` 恰好 = RGBA8 mip0 的 imageSize（4B 前缀）；
- 但第一块 16B 的**前 8B 和后 8B 用 EAC alpha 解读都合法**
  （前 8B: base=0x20/mult=0xf/tbl=0xf；后 8B: base=0xac/mult=0xa/tbl=0xa），
  用 ETC2 color 解读也"合法"（individual，白/红色调）→ 无法从单块分辨；
- 两种解读的输出分别对应设备截图上的两种伪影：
  - alpha 在前（Khronos 标准）→ RGB=(0,208,208) **青色大块**（当前代码，Phase 3g）；
  - color 在前 → RGB=(197,197,197) **灰白大块**（Phase 3f 已回滚）；
- 按 RGBA8（16B/块）解码：`l2draw_0.png`（texture_00 左上 512² 原始分辨率）
  显示"碎片轮廓正确 + 块级彩噪 + R==G 占 40%"（正常 CG 纹理应 <10%）
  → **数据没有按 RGBA8 正确对齐**。

### 3.2 体积分析（body=20971528 字节，多解）

| 假设 | 分解 | 体积 |
|---|---|---|
| A. RGBA8 两级 mip + 每 mip 4B 前缀 | 4+16777216+4+4194304 | 20971528 ✓ |
| B. **双 RGB8 链**：4 + RGB8链(10485760) + 4 + RGB8链(10485760) | 4+(8388608+2097152)+4+(8388608+2097152) | 20971528 ✓ |

两个假设体积**完全相同**，无法用体积区分。当前代码实现为 A；
**最新部署（15:05）已加入假设 B 的自动检测分支**（`dualRgb8`，
日志关键字 `dualRgb8=1`）——若 B 成立则按第一条 RGB8 链（8B/块、
mip0 从 +4 开始）解码。

### 3.3 已排除的假设

- ~~半块顺序反转（color 前 alpha 后）~~：Phase 3f 试过，青色变灰白但都错，已回滚；
- ~~tile swizzle（32/64/128px tile，列优先/Morton）~~：本地重排实验无改善；
- ~~行级交织~~：行内容占比连续无奇偶交替；
- ~~块内 4x4 转置~~：edge score 74.7 → 103.8，更差。

### 3.4 新结论：`0x8e8c` 实际是 BC7

设备 KTX 头部的 `internalFormat=0x8e8c` 对应 Android NDK 的
`GL_COMPRESSED_RGBA_BPTC_UNORM_EXT`，即 BC7/BPTC，不是 ETC2。体部大小
`20971528` 也与 BC7 两级 mip（16B/块、每级 4B imageSize 前缀）完全匹配。
此前按 EAC alpha + ETC2 color 解码造成的彩色噪点由此解释；当前代码已加入 BC7
软件解码并按 `type=bc7` 分流。

## 4. 诊断资产（可直接复用）

### 4.1 设备侧 dump 文件（`/storage/emulated/0/galgame/yanyun6krkr/savedata/`）

| 文件 | 内容 | 状态 |
|---|---|---|
| `live2d_dbg.png` | 模型离屏渲染 1920×1080（load 后一次） | 每轮更新 |
| `live2d_cg60.png` | 合成 60 帧后的合成结果 | 每轮更新 |
| `present_fbo0.png` | 上屏 FBO0 截屏（一次性） | 已有 |
| `l2dtex_0.png` / `l2dtex_1.png` | 纹理解码结果 512² 缩样（tex0/tex1） | 已有 |
| `l2draw_0.png` | texture_00 左上 512×512 **原始分辨率** | 已有 |

### 4.2 mac 本地金标准 harness（`/tmp/etc2test/`，重启会丢，可重建）

- `test.cpp`：被测解码器（从 `krkrlive2d.cpp` 正则提取 `ETC2DecodeBlock`）+
  KTX 解码主程序，输出 `our_rgba.bin`；
- `ref.cpp + etcdec_impl.o`：官方 `etcdec.cxx`（github Ericsson/ETCPACK）
  编译的参考解码器，输出 `ref_rgb.bin`；
- `synth.ktx`：1024 随机块合成样本（覆盖 individual/diff/T/H/planar）；
- 对比结果：**0/49152 差异** —— 解码器本身可信，问题不在算法而在数据布局。

### 4.3 关键代码位置

| 文件 | 内容 |
|---|---|
| `cpp/plugins/krkrlive2d.cpp` | 插件主体：`ETC2DecodeBlock`（L60+，5 模式）、`EACAlphaDecodeBlock`（L224+）、`DecodeKtxMip0`（L249+，格式自动判别）、`DebugRenderPng`（L556+，诊断渲染+纹理 dump）、`DrawMeshesInto`（L1212+）、`CompositeToScreen`（L1254+） |
| `cpp/plugins/live2d/live2d_core.cpp` | Cubism Core 封装（moc3 加载、drawable 查询） |
| `cpp/plugins/live2d/l2d_container.cpp` | .l2d(zip) + KTX1 头解析 |
| `docs/Live2D动态CG移植计划.md` | 完整阶段记录（Phase 0~3g） |

### 4.4 构建/部署

```bash
# 编译（macOS，NDK 27.1）
ninja -C /Users/weiss/opencode/krkrwgpu3/out/android-arm64 libkrkrwgpu3.so
# 部署（两个宿主工程都要，改完必须重新打 APK 才生效！）
cp out/android-arm64/libkrkrwgpu3.so /Users/weiss/opencode/rma/TyranorNext/engine/src/main/jniLibs/arm64-v8a/
cp out/android-arm64/libkrkrwgpu3.so /Users/weiss/opencode/RinneMobile/engine/src/main/jniLibs/arm64-v8a/
```

**血泪教训：只更新 jniLibs 不重新打包 APK = 设备跑旧代码（浪费两轮）。**

### 4.5 诊断开关（都在 `krkrlive2d.cpp`，用完可删）

- 纹理 dump：`DebugRenderPng` 内 `texture dump idx=%d`（两张纹理 512² 缩样 +
  tex0 左上 512² 原始分辨率）；
- 像素统计：`Live2DModel.cg60 opaque=... lit=...`（合成 60 帧时输出；
  **不同输入下数字必然变化，可用于验证新代码是否生效**）；
- logcat tag：`krkrwgpu3-live2d`。

## 5. 建议的排查路线（按优先级）

1. **验证双 RGB8 假设（B）**：跑一次当前构建，看日志 `dualRgb8=`。
   若 =1 且画面出现"实心大块图案"（不再碎片化）→ 假设成立，
   再确认第二条 RGB8 链的用途（可能是第二张纹理的 RGB8 数据！
   —— 即一个 KTX 装了两张纹理的数据，`ktx=2` 的 texture_01 应从
   `4+10485760+4` 偏移读自己的链）。
2. **若 B 不成立**：写个脚本对 `l2draw_0.png` 同区域做穷举解码：
   偏移 {0,4,8,12} × 块大小 {8,16} × 半块序 {A前,B前} × {行/列主序块遍历}，
   用"块间边界差分"评分取最小（`/tmp/etc2test/` 的 harness 可直接改）。
3. **对照官方播放器**：若能拿到 PC 版同场景截图，逐像素比对
   灰度分布确定正确纹理的统计特征（比如皮肤色占比）。
4. **终极手段**：反汇编 PC 版 `krkrlive2d.dll` 里 KTX 加载函数
   （找 `glCompressedTexImage2D` 调用点的 internalFormat 与 data 指针计算），
   直接确定布局。

## 6. 其他遗留问题（画面正常后再做）

- `drew=112/282`：170 个 drawable 因 `op<=0.001` 被跳过——确认是否正常
  （CG 淡入初期可能正常；若 CG 完全显示后仍 112 需查 Part 不透明度传播）；
- Additive/Screen 混合当前全部按 alpha 处理（`DrawMeshesInto` 里
  `bm==2→乘性，其余→alpha`），后续需按 Live2D 语义补：
  - Additive: `glBlendFunc(GL_ONE, GL_ONE)`（预乘注意）；
  - Screen: `glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR)`；
- `ScreenColors`（drawable 第二乘色）未处理；
- 动画播放（startMotion）仅记录状态未驱动顶点（当前 CG 是静止姿势）。

## 7. 里程碑记录（详见 docs/Live2D动态CG移植计划.md Phase 0~3g）

1. Phase 0-2：插件注册/容器解析/Core 接入 ✅
2. Phase 3a：渲染管线打通（黑屏→有输出）✅
3. Phase 3b-3c：ETC2/EAC 解码器对照官方重写并验证 ✅（但数据布局仍错）
4. Phase 3e：发现头部谎报格式，按体大小自动判别 ✅
5. Phase 3f：半块交换（误判，已回滚）
6. Phase 3g：hex dump 定案体部布局细节 ✅
7. **当前：双 RGB8 链假设待验证（代码已就位 15:05 部署）**
