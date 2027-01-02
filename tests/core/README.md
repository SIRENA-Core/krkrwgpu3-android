# 核心行为契约

本目录覆盖内核表层的回归契约，测试只使用自建脚本与合成 XP3，不读取游戏资产。目标由 `tests/render/contracts.cmake` 统一声明，启用方式与 R0 契约构建相同：

```sh
cmake -S . -B "$BUILD" \
  -DANDROID=ON -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 \
  -DKR_NATIVE_HOST=ON -DKR_ENABLE_RUST=ON -DKR_RUST_SCHEDULER=ON \
  -DKR_ENABLE_WGPU=ON -DKR_ENABLE_VULKAN=OFF -DKR_RUST_LOOP=OFF \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PROJECT_krkrwgpu3_INCLUDE="$PWD/tests/render/contracts.cmake"

cmake --build "$BUILD" --target \
  render_font_contract path_gradient_contract mesh_stride_contract layer_contract debug_contract archive_contract startup_contract --parallel 4

mkdir -p /tmp/kr-core
adb push "$BUILD"/{render_font_contract,path_gradient_contract,mesh_stride_contract,layer_contract,debug_contract,archive_contract,startup_contract,libkrkrwgpu3.so} \
  /data/local/tmp/kr-core/
adb shell 'cd /data/local/tmp/kr-core &&
  chmod 755 render_font_contract path_gradient_contract mesh_stride_contract layer_contract debug_contract archive_contract startup_contract libkrkrwgpu3.so &&
  for t in layer_contract debug_contract archive_contract startup_contract path_gradient_contract mesh_stride_contract; do
    LD_LIBRARY_PATH=. ./$t || exit 1
  done &&
  LD_LIBRARY_PATH=. ./render_font_contract software || exit 1 &&
  LD_LIBRARY_PATH=. ./render_font_contract wgpu || exit 1'
```

各目标职责：

- `render_font_contract`：只使用自建合成数据，在 `/data/local/tmp/render_font_contract_<pid>/` 生成最小 TTF 和预渲染 `.tft`。覆盖最近邻 `bmCopy / opaque / hda=false / clear=false` 的 45°、90° 旋转保留图形外背景及 1px 源裁剪边界，临时 getter 带颜色项的 `DrawGlyph` 位图生命周期，动态与预渲染字形在 60%/100%/125% 下的缩放、缺失字形与备用字体替换（含无 `-default-font` 的 `fonts/` 缺字回退基线/宽度/绘制矩形），默认与内置两个备用字面在反复切换 `Antialiased`/`Hinting`（含 true→false→true）时的位图与基准一致（含粗体/斜体/下划线/删除线标志），切换后 `GetGlyphDrawRect`/`GetTextExtent` 的备用字体查找与主字面选项一致且仅比较 `BlackBoxX` 有效行字节，预渲染字形 4 MiB 字节预算的恰好通过/略高拒绝边界，以及超出 `Alloc` 可表示范围的尺寸安全退出。参数 `software` 或 `wgpu` 选择当前后端；wgpu 仅 C 组构建可用。
- `path_gradient_contract`：只调用 `LayerExDraw/PathGradient.h` 的公开栅格化入口，使用自建多边形校验多色三角插值、HSV 色相环扇形（含 360 顶点 R=256–300 大色环）、显式中心色、退化输入、NaN/Inf/超范围坐标、8 Mi 像素与 32 Mi 工作单位上限、超限快速返回、边界带扩展及运行时工作预算中止后的临时表面释放；不依赖游戏资产或设备存储。
- `mesh_stride_contract`：仅 C 组构建。通过 wgpu 渲染管理器提交非轴对齐的双三角形网格，核对 C++ 4 浮点顶点输入经 Rust 扩展到 32 字节顶点步长和 UV 边界后的 GPU 路径结果、背景保留与源纹理多色采样；D 组无此目标。
- `layer_contract`：只注册 `Layer` 原生类，使用假 `iTVPLayerTreeOwner` 创建主层/按钮层。覆盖 down-owner 手势抑制（按下后页面切换/按钮显现、原层失效均不跨层触发 release/click）、释放捕获后自身 click 仍完成、后续完整手势可继续交互；同时检查 `TVPBuildLayerAccessibilityJson` 的层级、字段、JSON 转义、空树和 C 入口截断语义。
- `debug_contract`：创建独立 `tTJS`，验证 `TJS::TJSSetHostDebugLineHook` 只报告实际变化行、函数体内深度递增、源名/上下文有效，以及 `TJSClearHostDebugLineHook` 后不再回调。
- `archive_contract`：在 `/data/local/tmp/archive_contract_<pid>/` 生成合成 XP3，覆盖顶层 `hnfn` 名称映射（同 hash 多文件）、`eliF` 路径摘要映射（大小写/Unicode/跨续索引块/别名/规范化关闭），以及 patch 归档嵌套 `tools/startup.tjs` 不能遮蔽 data 归档根 `startup.tjs`、同时保留 patch 根条目优先级，并验证项目 `data/...` 路径映射到同级 `data.xp3>...` 虚拟目录且不影响路径限定守卫。
- `startup_contract`：每个用例在独立子进程运行，覆盖 `patch.tjs` 将 `Scripts.execStorage` 或 `Layer` 原生方法覆盖为空函数后的恢复、合法 wrapper/脚本覆盖保留、缺全局错误时延迟到框架加载后重放一次并恢复 loader。临时目录位于 `/data/local/tmp/startup_contract_<pid>/`，运行结束删除。

## 诊断接口

- TJS 行钩子见 `cpp/tjs2/tjsHostDebug.h`：只能在 TJS 执行线程回调；字符串只在回调期间有效；回调可以阻塞但不得重入 TJS 或抛出异常；释放 `userData` 前必须先 `TJSClearHostDebugLineHook()` 并等待正在执行的回调返回。`TVPUninitScriptEngine` 会清理已注册钩子。
- Layer 树见 `cpp/core/render/LayerAccessibility.h`：`TVPBuildLayerAccessibilityJson(manager)` 为纯函数（引擎线程调用，不保留层指针）；`krkrwgpu3_layer_accessibility_json(buffer, capacity)` 是导出 C 入口，使用当前主窗口并在当前引擎线程执行，返回含结尾 NUL 的所需长度，容量不足时写入截断的 NUL 结尾 JSON。疑似超深/超量/成环节点会按 64 层、4096 节点上限截断。
- 这两个入口只提供内核侧 C/C++ 能力，没有修改测试宿主 `org.tvp.nativehost.NativeEngineActivity` 的 JNI；生产 TYN 桥接入时再按需包装并在混淆 keep 规则中保留对应类和方法。
