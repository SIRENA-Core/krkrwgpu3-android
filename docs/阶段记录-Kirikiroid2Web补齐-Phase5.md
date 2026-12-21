# 阶段记录：Kirikiroid2Web 补齐 Phase 5（TextRender / AlphaMovie / LayerExDraw）

- 日期：2026-12-19
- 基线 HEAD：`69a3608`（Phase 1/2）

## 5.1 TextRender API 兼容（cpp/plugins/textrender.cpp）

- 新增方法：`setFont`、`setStyle`、`onEval`（raw callback → `TVPExecuteExpression`）、`calcLineOffset`。
- 补齐 RW 属性：`defaultBigFontSize`、`defaultSmallFontSize`、`defaultShadowDiff`；`%B`/`%S` 使用 `bigFontSize`/`smallFontSize`，`shadowDiff` 进入 `CharacterInfo` 序列化；`setDefault` 兼容小写别名并在缺少 big/small 时回退到 `fontsize`。
- 补齐 RO 属性：`renderLines`、`maxScrollOffset`、`maxScrollLine`（基于当前字符分组/行高计算）。
- 冲突处理：内部方法 `renderText` 改名 `renderTextImpl`，脚本面 `renderText` 改为只读属性（返回 `m_state.renderText`），全仓无外部方法调用者。
- 保留当前扩展：`redraw`、`setFontScale`、`getRect`、`renderWidth/renderHeight`、`Layer.EdgeShadowDrawText*`。
- 编译修复（主会话）：`onEvalCallback` 改为 static 以匹配 `NCB_METHOD_RAW_CALLBACK`；`shadowDiff` 聚合初始化显式 `static_cast<int>` 消除 narrowing。

## 5.2 AlphaMovie 行为核对（cpp/plugins/AlphaMovie.cpp）

- 修正默认值：`_isPlaying/_loop/_nextLoop=true`、`_preloadSamples=5`；`preloadSamples` 仅接受 1..30。
- `nextLoop` 按非零转 1；`loop=0` 生效。
- `numOfFrame/screenWidth/screenHeight/FPSScale/FPSRate` 改为拒绝 setter（`TJS_E_ACCESSDENYED`）。
- `clear/open/play/stop/setPosition/setNextMovieFile` 返回 void；零参调用返回 `TJS_E_BADPARAMCOUNT`。
- `showNextImage`：空实例/未打开返回 0；接受 null/void layer；按帧 `SetSize`/`Update`/`SetPosition(frame.left+left, frame.top+top)`；帧推进支持 `loop` 与末尾 `setNextMovieFile`；移除 `m_BmpBits`。
- `open`：补齐 magic/revision/表尺寸/帧数/FPS/尺寸/Attribute 校验与参照异常；修复 `parseAMVHeader` 魔数判反与 `alpha_decode_attr` 低字节；`FPSScale` 从头部第 7 字段读取；块 Alpha 解码改用第三张量化表 `qtbl[2]`；零尺寸帧跳过负载。
- 已知未对齐（无样本暂不改）：预加载线程队列/FPS 节拍未实现（`preloadSamples` 仅属性生效）；Huffman/IDCT 数值表一致但未逐位验证；separate alpha 与 YUV→RGBA 舍入/色序可能有差异；`FPSScale/FPSRate` 暴露为 real。

## 5.3 LayerExDraw 核对（cpp/plugins/LayerExDraw/LayerExDraw.cpp，无改动）

- 渐变颜色：`BrushTypeLinearGradient`/`BrushTypePathGradient` 直接把 TJS 0xAARRGGBB 交 `plutovg_color_init_argb32`，与同文件 solid/clear/hatch 及 `getColorRegionRects` 口径一致；自研 plutovg 实现不使用 GDI+，无需 `TVP_REVRGB`。
- PointF/RectF：`PointFConvertor<PointF>`/`RectFConvertor<RectF>` 与 `NCB_REGISTER_SUBCLASS_DELAY(PointF/RectF)` 注册类型一致，`getPoint`/`getRect` 无未注册 POD lookup 问题。
- 已知差异（非本轮范围）：PathGradient 的 surroundColors 仅取首色，wrapMode/angle 与 GDI+ 语义有差异。

## 构建验证

| 检查 | 结果 |
|---|---|
| `git diff --check` | 通过 |
| macOS 宿主构建 | 通过（`cmake --build .../S9/macos --target krkrwgpu3_macos -j 8`） |
| Android C 组（wgpu） | 通过（S12/C-inject，含 W1 后端与 Phase 5 改动） |
| Android D 组（软件） | 通过（S12/D-api26） |
| 运行时冒烟 | Phase 5 的脚本冒烟待真机/宿主恢复 GUI 会话后执行（本轮 `krkrwgpu3_macos` 报 `KR Metal output unavailable: surface open failed`，为环境窗口会话问题，非编译错误） |
