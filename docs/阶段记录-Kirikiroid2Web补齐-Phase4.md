# 阶段记录：Kirikiroid2Web 补齐 Phase 4（DrawDeviceD3D / D3DEmote 面适配）

- 日期：2026-12-19
- 基线 HEAD：`44cb350`（Phase 3 W2）
- 关联：`docs/Kirikiroid2Web插件与Emote补齐计划.md` §4 Phase 4

## 改动概览

| 文件 | 内容 |
|---|---|
| `cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.{h,cpp}` | D3DLayer 接入监听模型（`D3DLayerListener`/`D3DLayerObject`/`D3DModuleBase_guess` 对接）、`Visible`/`Clip`、`setMatrixGL`、`setClip`、`TransformPoint`、`GetScaleXForListener`、监听通知与设备级 `Modules` 映射/清理；补齐 `forceRenderTexture`、`offsetX/Y`、`primaryWidth/Height`、`screenLeft/Top/Width/Height`、`getPrimaryLayerBitmap`、`dest*`、`add/remove`；`D3DPicture` 补 `stretchType/bicubicParam/clearImageRange/setScale/getScale`（兼容 4 参区域列表与旧 6 参接口）。RenderFrame 对可见层确保 `EmoteTarget`（Device 宽高）、`SetTarget+ClearTarget(true)` 清透明、`BackendTexture2D` 借用目标包装、遍历监听 `IsVisible()/Draw(target)`，再 `DrawEmoteTarget` 以 LBM_ALPHA 合成；转场/双 plane/排序逻辑不变 |
| `cpp/plugins/DrawDeviceD3D/DrawDeviceD3D_reg.cpp` | 恢复注册 `D3DEmotePlayer`（web 54 成员 + 4 常量 + 当前扩展 `hitTest`）与 `D3DEmoteModule`（6 属性 + `setMaxTextureSize`）；补齐 `DrawDeviceD3D/D3D`、`D3DLayer`、`D3DPicture` 注册面；新增 `DrawDeviceD3DZ.dll` 别名预注册加载主模块 |
| `cpp/plugins/motionplayer/CompatD3DIntf.h` | 移除 W2 临时桥壳；以全局别名把 `::D3DLayer` 等映射到 `drawdevice::D3DLayer`，使脚本 `D3DLayer` 原生实例可直接被 D3DEmotePlayer 工厂解析 |
| `cpp/plugins/motionplayer/EmotePlayer.{h,cpp}` | D3DEmotePlayer 适配层监听/命中扩展（`hitTestRawCallback_guess`：按层 `TransformPoint(0,0)` 做平移逆变换近似，含 TODO 完整仿射逆变换） |
| `cpp/plugins/motionplayer/BackendTexture2D.{h,cpp}` | 新增借用目标包装（不拥有、不预分配 shadow），供各层 `EmoteTarget` 以 `iTVPTexture2D*` 形式传给 motion 渲染管线 |
| `cpp/plugins/motionplayer/RenderCompat.cpp` | 移除 W2 D3D 桥壳定义，保留 CompatRenderManager 主体 |

## 设计要点

- 脚本 `new D3DEmotePlayer(layer)`：`layer` 为当前 `drawdevice::D3DLayer` 脚本对象，工厂解析其 NCB 原生实例并建立监听；`D3DEmotePlayer::Draw(target)` 由 `DrawDeviceD3D::RenderFrame` 在合成前调用，内部 `TransformPoint(0,0)` + `Player::drawToTexture_guess(target,x,y)` 经 `CompatRenderManager`/W1 后端绘制（stencil/alpha test/6 种 motion blend），随后 `D3DLayer::DrawEmoteTarget` 合成。
- `D3DEmotePlayer::getModule()` 使用层上的 `ParentModules` 映射缓存 `D3DEmoteModule`（按参考保留双所有权语义）。
- `Motion.Player/EmotePlayer` 与 `D3DEmotePlayer` 的 `hitTest` 已注册可调用；坐标逆变换仍为近似（TODO：完整仿射/画布坐标映射，旧实现为目标像素坐标）。

## 验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主构建 | PASS（`S9/macos` 完整链接） |
| Android C 组（wgpu） | PASS（`S12/C-inject` 链接成功） |
| Android D 组（软件） | PASS（`S12/D-api26` 链接成功） |
| 真机验收 | 待执行（需重建 nativehost APK、拷入《猫娘乐园1》夹具并进入 Emote 场景验证画面/帧率/命中） |

## 已知待验证/风险

- 无 GPU 回读路径的 `EmoteTarget` 在 wgpu（`KR_WGPU_GPU_MESH`）下的绘制→合成正确性与 stencil 表现。
- `D3DPicture` 4 参范围坐标布局与旧脚本兼容、监听/层析构顺序边界。
- `TransformPoint`/`GetScaleXForListener` 与当前 `D3DLayer::Matrix` 布局（setMatrix vs setMatrixGL）的精确对应，需真机画面校准。
- `hitTest` 坐标变换近似（TODO）。
