# 已知问题：DRACU-RIOT 贴图叠层错位 / 对话框功能按钮消失

- 记录日期：2026-09-02
- 状态：**未修复（暂缓）**
- 影响范围：仅 DRACU-RIOT（其他游戏如 Nekopara 双语版正常）

## 现象

- 贴图叠层位置不对（图层渲染错位）
- 对话框上的功能按钮（quickmenu：跳过/自动/存档等）全部消失
- 日志伴随（均非致命）：
  - `[diag] TJS MemberNotFound: messageFrameChanger`（出现两次，来自
    d_078_custom.tjs 的 `kag.messageFrameChanger` 读取，游戏侧 try-catch 兜住）
  - `create motionWorkLayer failed: poolLayer PropGet failed or type=0`
    （kag 无 `poolLayer` 属性，该机制为 Nekopara 加，有 fallback）
  - `Invalidate Object` / `Invalidate List`（emote PSB 解析诊断）

## 二分定位记录

| 测试版本 | 内容 | 结果 |
|---|---|---|
| 8月29 17:50 旧 .so | 45643e4 之前 | **正常**（用户基线） |
| 45643e4（8月29 17:56） | D3D表情播放器资源管理与绘制流程重构 | **异常** |
| f198a1d（9月2 10:50） | + AetherKiri 插件移植（约20个插件） | 异常 |
| acd2096（9月2 15:35） | + 上游 5 PR 同步 | 异常 |
| 3a31849（9月2 15:45） | + textrender newline 修复 | 异常 |
| 7315979（9月2 16:01） | extNagano 全部回退 crossfade | 异常 |
| 239a326（9月2 16:09） | 移除 extNagano 构建 | 异常 |

**结论**：回归在 45643e4 或更早引入（8月29 当天及之前的提交），与今日
全部改动（插件移植 / PR 同步 / extNagano）无关。

## 已排除项

1. **extNagano 过渡映射**（7315979 修复 + 239a326 移除验证）
   - 曾怀疑 5 个 Nagano 过渡名（3duniversal/honeyturn/imagewipe/
     multiripple/scanline）映射到 universal 因缺 rule 图导致层状态异常
   - 移除后依旧异常，排除
2. **dummyPluginStubs 空桩**（f198a1d 新增 31 个 dll 桩）
   - 与 DRACU-RIOT 实际链接的 12 个插件（AlphaMovie/clipboardEx/
     savestruct/fstat/layerExSave/minizip/base64/shrinkCopy/
     motionplayer/psbfile/psd/gfxEffect/addFont）无交集
3. **scriptsEx/tjsPackOne 加密增强**（f198a1d）
   - 仅影响 PackinOne/ns0 私有格式，DRACU-RIOT 用标准 XP3
4. **menuExt 的 Window.menu 属性**（f198a1d）
   - 对 TJS 侧赋值/读取透明，KAGWindow_createMenus 流程不受影响
5. **090fd3e stop 强制首帧路径**（8月8日）
   - `stop: use KAG current layer as first-frame target (own=0x0)`
     两版行为一致，旧代码
6. **acd2096 合成接口改动**
   - TVPCompositor LayerBlendMethod 等为纯注释 + 默认实现虚函数

## 高嫌疑（未验证）

**45643e4**「重构D3D表情播放器的资源管理与绘制流程」（8月29 17:56）：

- 改动文件：D3DEmotePlayer.{cpp,h} / DrawDeviceD3D.{cpp,h} /
  emoteplayerclass.h / windowEx.cpp（+1469 行）
- 要点：
  1. load 方法改 RawCallback 支持可变参数
  2. ResourceManager/EmotePlayer 加引用计数
  3. 移除全局共享 EmotePlayer 列表，播放器绑定到 D3DLayer
  4. 表情渲染目标移至 D3DLayer 管理
  5. clone 复用共享资源管理器与播放器实例
- 时间线吻合：最后正常 .so 构建于 17:50，该提交 17:56，此后从未单独验证过
- 症状吻合：quickmenu 按钮经 emote 渲染（main.psb MSGWIN motion），
  播放器/渲染目标生命周期改动直接影响其绘制

注意：45643e4 测试版仍异常**只能证明回归在该提交或更早**，不能定罪该
提交本身。若后续修复，应先测 45643e4 的父提交进一步收窄。

## 关键技术上下文（供修复时参考）

- quickmenu 实现链：d_086_quickmenu.tjs `QuickMenuLayerBase extends
  DialogLayer`，按钮为 `EventProxyLayer`（事件代理层，hitType=htMask，
  absolute=100000/2000000 高层级），UI 经 emote 加载
  （`loadMotion(%[storage:"main.psb", chara:"MSGWIN", motion:"normal",
  separate:false, allhit:false])`）
- emote 绘制走 SeparateLayerAdaptor 或裸 Layer（日志中两种播放器交替：
  withoutAdaptor=0/1），D3D 路径日志 `withD3DAdaptor=0`（未启用）
- 设备 dump 的游戏脚本位于 `/tmp/drout/`（113 个 tjs，UTF-16→UTF-8），
  设备原始 dump 在
  `/storage/emulated/0/Android/data/com.tyranor.next/files/save/DRACU-RIOT/`
- 8月29 17:50 基线 .so 备份：`/tmp/krkr_0829_old.so`（26495144 字节）
- 45643e4 单独验证 .so 备份：`/tmp/krkr_45643e4.so`（26789304 字节）

## 修复路线（待恢复排查时执行）

1. 确认基线：部署 `/tmp/krkr_0829_old.so` 复测（排除存档/配置变化干扰）
2. 测 45643e4 父提交（`git log 45643e4^` 检出构建），收窄到具体提交
3. 若定罪 45643e4：重点审查第 3/4 点（播放器绑定 D3DLayer、渲染目标
   生命周期），对照 emoteplayerclass.cpp 的 `draw()`/`stop()` 路径与
   `_drawTarget` 的 AddRef/Release 配对
