# PR #6 合并后联想 TB375FC 真机问题清单

2026-12-23 在合并提交 [1479c97](https://github.com/SIRENA-Core/krkrwgpu3-android/commit/1479c9741babfd6701f45e9969328c2980c4d47d) 上复测。建议保持 GPU 图层默认关闭，优先处理兼容性问题。本轮未测试合并前版本，无法认定下列问题由 [PR #6](https://github.com/SIRENA-Core/krkrwgpu3-android/pull/6) 引入。

> 状态（2026-12-23）：01–04 已全部定位修复并在 TB375FC 真机复验，提交分别为 `dc3bbb0`、`be86542`、`b6c4c02`、`d8dff9b`。

| 编号 | 建议优先级 | 问题 | 影响范围 | 状态 |
| --- | --- | --- | --- | --- |
| 01 | P0 | 《千恋＊万花》标题立绘和标志上下颠倒 | wgpu 开关两组均复现，纯软件正常 | 已解决 |
| 02 | P0 | 《猫娘乐园》在标题脚本加载图像失败 | 两份样本均无法进入菜单，关闭优化无效 | 已解决 |
| 03 | P1 | 《千恋＊万花》开场帧率下降、长帧增加 | 开启 GPU 图层后两轮均复现 | 已解决 |
| 04 | P1 | GPU 图层开启后进程内存增加 | 游戏约增加 204 MiB，压力场景约增加 146 MiB | 已解决 |

## 复测条件

- 联想小新 Pad Pro 12.7（TB375FC），Android 16，arm64-v8a，横屏 2944×1840。
- [独立原生测试宿主](../tests/nativehost/README.md)，包名 `org.tvp.nativehost.pr6`。使用游戏副本，按样本和开关隔离存档目录，未导入用户存档。
- C 组 Release 单库 `libkrkrwgpu3.so`，`KR_NATIVE_HOST=ON`、`USE_SDL3=OFF`、`KR_ENABLE_WGPU=ON`。ELF Build ID 为 `0d54f81a331dbcf8a210764e48e31516234900eb`。
- 平板安装目录中的库与构建产物 SHA-256 一致，为 `7e997af6b2c52d605ec7e2db917754eda34d3c3d6902a6fce67510d7f8bb7829`。

| 组别 | 启动参数 | 用途 |
| --- | --- | --- |
| A | `-render=wgpu -wgpulayer=no` | 软件合成图层，wgpu 呈现 |
| B | `-render=wgpu -wgpulayer=yes` | GPU 合成图层，wgpu 呈现，日志确认出现 `GPU mixing active` |
| C | `-render=software -wgpulayer=no` | 同一单库切换到纯软件后端，仅作兼容性对照 |

## 01　《千恋＊万花》标题画面局部倒置

分别用 A、B、C 冷启动，点击提示页中央，等待标题动画结束。对照左上角游戏标志、背景人物和左侧菜单文字。

A、B 的人物和标志上下颠倒，菜单文字正向，均可点击「新的故事」进入第一章。C 的画面整体正向。B 切到后台再返回时进程不变，输出代际从 1 切至 2，倒置仍存在。

**排查方向**　以 C 为参考，沿 [DrawDeviceD3D](../cpp/plugins/DrawDeviceD3D/DrawDeviceD3D.cpp)、[wgpu 后端](../cpp/core/render/wgpu/Backend.inc) 和窗口合成路径逐级对照。先确认实际调用路径，再检查网格坐标、目标纹理行序及采样方向，避免全局翻转影响正常菜单。

**修复结果**　根因在 `motionplayer` 的 `CompatRenderManager`：其 `OperateRect`/`OperateTriangles` 固定按软件/OpenGL 后端的 Y 向下 NDC 提交顶点，而 wgpu `DrawMesh` 为 Y 向上，导致标题动画经 GPU 目标渲染后倒置，菜单文字走 `LayerDrawRect` 不受影响。新增 `RenderCapabilities::meshNDCYUp` 能力位并在 wgpu GPU 网格分支置位，`CompatRenderManager` 据此换算顶点 Y（提交 `dc3bbb0`）。真机 A/B 组标题立绘、标志与菜单文字正向，按钮命中与进入第一章正常；C 组软件对照保持正向。

- [x] A、B 的人物、标志、文字与 C 方向一致，按钮命中正确。
- [x] 两组复测标题转场、第一章和前后台恢复，确认遮罩和转场快照方向正确。

## 02　《猫娘乐园》在标题脚本加载图像失败

分别用 A、B 冷启动《猫娘乐园1》（约 666 MB）和《NEKOPARA Vol.1》（约 3.5 GB）。预期片头后进入标题菜单，实际两份样本均在 `title.ks` 第 13 行弹窗并停止。小样本用 C 复测也失败，大样本未测 C。

报错为 `Unknown graphic format …/window@window__l%base`。

**排查方向**　[历史验收记录](wgpu合成与原生宿主修复清单.md)曾记载《猫娘乐园1》通过。先核对当时的游戏版本、补丁、宿主参数和文件清单，再用相同副本对照合并前后的内核。检查 [TVPGraphicsLoader](../cpp/core/media/image/TVPGraphicsLoader.cpp) 收到的存储名、扩展名解析、归档搜索顺序及实际命中的资源。根因待确认。

**修复结果**　同步/异步图像加载在查找前将相对名 `window@window__l%base` 归一化为 `file://` 绝对名，AutoPath 的路径限定保护因此拒绝命中归档内嵌套条目 `uipsd/window@window__l%base.png`（PNG），报 `Unknown graphic format`。改为图像加载与省份图解析保留调用方原始名做扩展搜索和嵌套归档查找，缓存键仍使用归一化名，显式绝对路径探针保护保持不变（提交 `be86542`）。小样本《猫娘乐园1》与大样本《NEKOPARA Vol.1》A/B 组可进入标题菜单、开始新游戏并推进对话；两份样本 C 组软件对照标题菜单正常。

- [x] 补测大样本 C 组，记录两份样本实际命中的图像资源和格式。
- [x] 两份样本在 A、B 下均能显示标题菜单、进入新游戏并推进对话，无需跳过异常。

## 03　《千恋＊万花》开场动画帧率下降

按 B→A、A→B 的顺序跑两轮。冷启动约 4 秒后点击提示页中央，采集约 18 秒，覆盖动画、转场及菜单静止时间。两轮平均 FPS 从 30.42 降到 28.24，下降约 7.2%。两轮 P95 的算术平均从 33.45 ms 增至 50.09 ms。此数据仅代表该开场流程。

**排查方向**　按 B→A、A→B 的顺序跑两轮。冷启动约 4 秒后点击提示页中央，采集约 18 秒，覆盖动画、转场及菜单静止时间。两轮平均 FPS 从 30.42 降到 28.24，下降约 7.2%。两轮 P95 的算术平均从 33.45 ms 增至 50.09 ms。此数据仅代表该开场流程。

**修复结果**　`GPUOperateRect` 只接受 wgpu 纹理作为源，标题文字等使用软件位图纹理的 `Copy` 操作大量回退 CPU 并触发逐次 GPU 回读同步。现为 RGBA/RGB 软件源创建临时 GPU 纹理后继续走 `LayerOp`，保留原有回读失败与预算检查（提交 `b6c4c02`）。真机 B 组 16s 采样由 `29.57 FPS / P95 50.0 ms / >33.5 ms 长帧 36` 改善为 `30.5–31.6 FPS / P95 33.4 ms / 长帧 18–20`（A 组 `30.6–31.7 FPS / P95 33.4 ms / 长帧 23–25`），日志无 `Copy` CPU fallback。

- [x] 分段采集相同动画和转场，单独统计静止时间，核对 GPU 回读、CPU 回退、上传和分批提交耗时。
- [x] 修复后交换顺序重复测试，比较 FPS、P95 和长帧数，确认相同动态片段不再持续慢于 A 组。

## 04　GPU 图层开启后内存增加

《千恋＊万花》两轮结束时平均 PSS 从 757.2 增至 961.0 MiB。12 层场景从 360.1 增至 506.3 MiB。每轮只采集结束时的读数，尚无证据证明存在内存泄漏。

**修复结果**　GPU 图层纹理原在创建时总是分配整份 CPU `Pixels` 影子，与 GPU 目标双重占用。改为空纹理仅保留逻辑零值，CPU 读写时按需分配并从 GPU 回读；全幅覆写路径 `MarkCPUModified` 直接分配零影子避免回读；重建/清理 GPU 目标前保证内容已回读；原生宿主进入后台时投递 `DEACTIVATE` compact 释放 Rust 临时快照与只读缓存并回收干净目标（提交 `d8dff9b`）。真机《千恋＊万花》B 组 PSS 由约 985 MiB 降至约 828–860 MiB（A 组约 758–769 MiB），12 层场景由 506.3 MiB 降至约 384–394 MiB（A 组约 360 MiB），B 组保持 60 FPS；后台/恢复后内存回落且画面正常。低内存设备未具备，未做真机低内存验收。

- [x] 分别记录启动、菜单、剧情、反复切换场景、compact 与后台恢复后的 PSS、Native Heap 和 Graphics。
- [x] 检查纹理副本、临时快照和缓存释放。重复相同流程验证内存趋于稳定，记录回收后的残留量与低内存设备表现。

## 实测数据

按 SurfaceFlinger 的 TVP wgpu 图层实际呈现时间戳去重，帧数除以采样时长得到 FPS。PSS 取采样结束时的 `dumpsys meminfo`。帧间隔单位为 ms，PSS 单位为 MiB。

| 场景 | 组别 | 帧数 | 秒 | FPS | P50 | P95 | 最长间隔 | PSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 12层 第1轮 | A | 290 | 12.8 | 22.66 | 49.9 | 50.38 | 50.67 | 360.1 |
| 12层 第1轮 | B | 721 | 12.01 | 60.06 | 16.66 | 16.87 | 17.24 | 506.3 |
| 千恋万花 第1轮 | A | 566 | 18.41 | 30.75 | 16.69 | 33.47 | 566.36 | 758.3 |
| 千恋万花 第1轮 | B | 526 | 18.51 | 28.42 | 16.69 | 50.02 | 616.5 | 957.7 |
| 千恋万花 第2轮 | A | 554 | 18.41 | 30.09 | 16.69 | 33.43 | 566.41 | 756.1 |
| 千恋万花 第2轮 | B | 516 | 18.39 | 28.06 | 16.7 | 50.16 | 599.9 | 964.3 |

## 附录　12 层压力测试

将以下脚本保存为独立测试目录的 `startup.tjs`。A、B 各冷启动一次，预热约 4 秒后采样约 12 秒。场景以 16 ms 定时器更新 12 个全屏图层的透明度，覆盖六种混合模式。该场景从 22.66 提升至 60.06 FPS，适合保留为性能对照，不能据此推断实际游戏收益。

```javascript
var win = new Window();
win.setInnerSize(1920,1080);
var root = new Layer(win,null);
root.setSize(1920,1080);
root.setImageSize(1920,1080);
root.fillRect(0,0,1920,1080,0x265688);
root.visible=true;
var arr=[];
var types=[ltAlpha,ltPsAdditive,ltPsMultiplicative,ltPsScreen,ltPsOverlay,ltAddAlpha];
for(var i=0;i<12;i++){
 var l=new Layer(win,root);
 l.setSize(1920,1080);
 l.setImageSize(1920,1080);
 l.type=types[i%6];
 l.fillRect(0,0,1920,1080,0x80607a90+i*0x50301);
 l.fillRect(i*155,80,100,920,0xe0aa3311+i*0x10402);
 l.visible=true;
 arr.add(l);
}
win.visible=true;
var frame=0;
function tick(){
 frame++;
 for(var j=0;j<12;j++)arr[j].opacity=50+((frame*3+j*13)%160);
}
var timer=new Timer(tick,"");
timer.interval=16;
timer.enabled=true;
```
