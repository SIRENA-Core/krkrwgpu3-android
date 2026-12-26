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
  layer_contract debug_contract archive_contract startup_contract --parallel 4

mkdir -p /tmp/kr-core
adb push "$BUILD"/{layer_contract,debug_contract,archive_contract,startup_contract,libkrkrwgpu3.so} \
  /data/local/tmp/kr-core/
adb shell 'cd /data/local/tmp/kr-core &&
  chmod 755 layer_contract debug_contract archive_contract startup_contract libkrkrwgpu3.so &&
  for t in layer_contract debug_contract archive_contract startup_contract; do
    LD_LIBRARY_PATH=. ./$t || exit 1
  done'
```

各目标职责：

- `layer_contract`：只注册 `Layer` 原生类，使用假 `iTVPLayerTreeOwner` 创建主层/按钮层。覆盖 down-owner 手势抑制（按下后页面切换/按钮显现、原层失效均不跨层触发 release/click）、释放捕获后自身 click 仍完成、后续完整手势可继续交互；同时检查 `TVPBuildLayerAccessibilityJson` 的层级、字段、JSON 转义、空树和 C 入口截断语义。
- `debug_contract`：创建独立 `tTJS`，验证 `TJS::TJSSetHostDebugLineHook` 只报告实际变化行、函数体内深度递增、源名/上下文有效，以及 `TJSClearHostDebugLineHook` 后不再回调。
- `archive_contract`：在 `/data/local/tmp/archive_contract_<pid>/` 生成合成 XP3，覆盖顶层 `hnfn` 名称映射（同 hash 多文件）、`eliF` 路径摘要映射（大小写/Unicode/跨续索引块/别名/规范化关闭），以及 patch 归档嵌套 `tools/startup.tjs` 不能遮蔽 data 归档根 `startup.tjs`、同时保留 patch 根条目优先级，并验证项目 `data/...` 路径映射到同级 `data.xp3>...` 虚拟目录且不影响路径限定守卫。
- `startup_contract`：每个用例在独立子进程运行，覆盖 `patch.tjs` 将 `Scripts.execStorage` 或 `Layer` 原生方法覆盖为空函数后的恢复、合法 wrapper/脚本覆盖保留、缺全局错误时延迟到框架加载后重放一次并恢复 loader。临时目录位于 `/data/local/tmp/startup_contract_<pid>/`，运行结束删除。

## 诊断接口

- TJS 行钩子见 `cpp/tjs2/tjsHostDebug.h`：只能在 TJS 执行线程回调；字符串只在回调期间有效；回调可以阻塞但不得重入 TJS 或抛出异常；释放 `userData` 前必须先 `TJSClearHostDebugLineHook()` 并等待正在执行的回调返回。`TVPUninitScriptEngine` 会清理已注册钩子。
- Layer 树见 `cpp/core/render/LayerAccessibility.h`：`TVPBuildLayerAccessibilityJson(manager)` 为纯函数（引擎线程调用，不保留层指针）；`krkrwgpu3_layer_accessibility_json(buffer, capacity)` 是导出 C 入口，使用当前主窗口并在当前引擎线程执行，返回含结尾 NUL 的所需长度，容量不足时写入截断的 NUL 结尾 JSON。疑似超深/超量/成环节点会按 64 层、4096 节点上限截断。
- 这两个入口只提供内核侧 C/C++ 能力，没有修改测试宿主 `org.tvp.nativehost.NativeEngineActivity` 的 JNI；生产 TYN 桥接入时再按需包装并在混淆 keep 规则中保留对应类和方法。
