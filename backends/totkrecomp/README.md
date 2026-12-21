# totkrecomp

《塞尔达传说 王国之泪》1.4.3 的独立鸿蒙后端，基于上游 [TOTKDroid](https://github.com/mamcjr/TOTKDroid)（MIT，pin 见 `UPSTREAM_PIN`）做 OHOS 平台层与 ArkTS 壳；与仓库里旧 TOTK 后端并存，旧后端保留为已验证回退选项。

完整筹备计划见开发机 `doc-totk/06-totkrecomp后端筹备计划书-2026-12-21.md`（该笔记不在本仓库内）；上游 120fps / 2K / 光追能力核查见 `doc-totk/07-上游帧率分辨率光追能力核查.md`；离线工作与 BOTW 体验特性对照/规划见 `doc-totk/08-离线工作清单与体验增强规划-2026-12-21.md`；性能研究见 `doc-totk/09-性能优化与540P120Hz可行性研究-2026-12-21.md`，完成清单见 `doc-totk/10-离线性能筹备完成清单-2026-12-21.md`，鸿蒙图形特性与 BOTW 超分移植/未完成项见 `doc-totk/11-鸿蒙图形特性与BOTW超分移植研究-2026-12-21.md`。

## 当前状态

- **当前可用状态**：新版 `totkrecomp` 已经可以正常游玩，也是当前默认的 TOTK 后端；和旧版 `totk_v143` 相比 bug 显著更少、显示效果显著更好。第一次加载时可能会先黑屏一阵、大概一分钟才出画面，后续再优化。下面保留的 hap 编号记录是开发过程留档，早期问题已在后续版本修复。
- **阶段一（历史留档）**：`upstream.py` 按 `UPSTREAM_PIN`（`974d9c960ec5a125ecd8fac8016ac7ef8fb18e3f`，TOTKDroid 0.5.8-beta）拉取上游到 `upstream/`（gitignore，不进 Git）。`totkgame.so` 已由 `scripts/build_gamelib_ohos.ps1` 用本机 ExeFS 编出（约 218 MB，id `bbce4b667da8d659`），HAP 打包时随包附带。早期 hap16 真机已过启动/字体/首启到标题，当时记录的 UI 花屏和二次启动卡加载问题后续已修复。
- **运行时**：`scripts/stage_ohos_runtime.py` + `scripts/build_ohos_runtime.ps1` 生成 `work/totkrecomp-ohos/libmain.so`（82 objects 链接）。已包含：
  - `device.c` 的 OHOS volk 初始化/`volkLoadDevice` + VMA 函数指针补丁（修复 `VmaAllocator_T::ImportVulkanFunctions_Dynamic` 断言闪退）；`g_vk.api=1.3` + `dyn_render/sync2/eds/eds2` 开启；
  - `overlay/runtime/platform/openharmony.c`：平台层 + 真实 `vk_between_fps / vk_between_target / vk_unlocked_fps`（按 `LARECOMP_DISPLAY_MAX_HZ`）；
  - `overlay/runtime/hle/ohos_pad.c`（移植自 BOTW）：GameControllerKit 物理手柄、ArkTS 触屏/划屏视角、`totk_ohos_boot_status`、`totk_ohos_set_foreground`，并在 `hle/input.c` 每帧 `input_frame()` 调用 `totk_ohos_tick()`；
  - `settings.c` 与 `nvn/output_scale.c` guard 宽化（动态分辨率、fps_mode 3/4/5 目标帧时间生效）；`settings.c` 的 `output` 额外接受 `1440/2160`，`host_language()` 使用 SDL 首选语言；
  - **性能路径（hap10 起，hap11 补全）**：`async.c` / `objects.c` / `nvn.h` 整文件 widen，OHOS 启用独立 `vk-render` 异步转译线程 + sync lag + fence；`device.c` 定向放开 async present/计数、GPU 时间戳 `gpu_ms` 与 FIFO present 默认；`plat_ohos_gpu_defaults()` 识别 Huawei/Maleoon 后默认套用上游 Mali 瓦片 GPU 项（动态 GPU 时间、`DEPTH_NONE`、`FS_ELIDE`、`DETACH`、`BARRIER_FRAG`、`HOST_BARRIER`、`BUILD_BUMP`、`FEEDBACK_DEPTH_BREAK`、FIFO）；`plat_render_thread_pin()` 按 `cpu_capacity` 把 `vk-render` 绑到最高容量核并尝试 nice -20（`LARECOMP_OHOS_NO_PIN` / `LARECOMP_OHOS_RENDER_CORE` 可覆盖）；**`plat_guest_thread_pin()` 把游戏主线程/job worker 绑大核簇**（`game_pin`，默认开；`LARECOMP_OHOS_GAME_PIN` / `LARECOMP_OHOS_GAME_CPUS` 可覆盖）；
  - **hap11 性能/稳定性补充**：`patch_device_heap_ohos()` 探测 `VK_KHR_external_memory_fd` 并在 `heap_file` 请求时启用 `bufferDeviceAddress`（`exec.c` 的 `vk_heap_place()` 在 `SetHeapSize` 时把 2 GB 游戏堆用导出文件映射到 `HEAP_BASE`，失败自动回退 CPU 拷贝；`heap_file=0` 默认）；release 编译改 `-O3`；`plat_frame_work_gpu()` 每 5 秒打 `[ohos-perf]` 日志；`patch_textures_ohos()` 把 `textures.c` 的死图链表锁/`vk_async_drain`/`ReadTexels` drain 与 `kernel_blocking`/RGBA 上传 drain 对 OHOS 放开（否则 `async_render=1` 存在并发 UAF），并把 `nvn/cmdbuf.c` 加入 `WIDEN_FILES` 使 `vk_ubo_inline_mark()` 在 OHOS 生效（支撑 `ubo_direct`）；
  - **hap12/hap13 鸿蒙超分/特性探测**：从 BOTW 移植 `overlay/runtime/ohos_xeg.c/h` 与 `ohos_xeg_upscale.c/h`（`dlopen("libxengine.so")` 动态加载，不新增链接依赖）；`device.c::create_device` 调用 `ohos_xeg_probe()` 写 `files/android/xeg-caps.txt`（magic `TOTKXEG1`，失败回退 `cache/xeg-caps.txt`）并打 `[xeg] probe:` 日志，覆盖 XEngine 空域/神经/时域超分、自适应 VRS、RT、HPS、Vulkan RT 与 `VK_EXT_super_resolution`、`libframegeneration.so` 符号与支持模式、`libopengtx.so` 符号；`settings.h/c` 加 `UPSCALE_HARMONY=4`、`UPSCALE_HARMONY_NEURAL=5` 与 `sharpness`（0..1 默认 0.2），`exec.c::scene_upscale()` 支持 `upscaler=harmony`（空域 GPU）与 `upscaler=harmony_neural`（空域 AI，API 26，默认不选），不支持的格式/扩展/连续 3 次创建失败自动回退 SGSR1，FSR1 RCAS 与 XEngine 共用 `sharpness`；
  - **hap13 追加默认关闭的 OpenGTX**：`overlay/runtime/platform/ohos_opengtx.c/h` 动态加载 `libopengtx.so`，仅当 `opengtx=1`（`LARECOMP_OPENGTX=1`）时在 `plat_frame_work_gpu` 首次 tick 创建上下文并 `HMS_OpenGTX_SetConfiguration`/`Activate`/`DispatchGameSceneInfo`（SCENE_MODE、targetFPS 跟随帧率上限 30/60/120、包名/版本/屏幕分辨率、主线程与 vk-render 线程 ID、`vulkanSupport=true`）；`openharmony.c` 记录主线程/渲染线程 TID；NAPI `ApplyRuntimeEnv` 默认 `opengtx=0` 不加载，新增 `setOpenGtxInfo(pkg, ver, w, h)` 由 `EntryAbility.onCreate` 传入；失败只记 `[opengtx]` 日志不影响游戏。`scripts/build_ohos_runtime.ps1` 源码列表加入 `platform/ohos_opengtx.c`；
  - **hap14 追加（08:00 复查 BOTW 07:39 轮）**：新 `overlay/runtime/ohos_hdr.c/h` 移植默认关闭的 HDR10/HDR Vivid（`hdr=off/hdr10/vivid`；10-bit PQ swapchain、`VK_EXT_hdr_metadata`、OHNativeWindow 颜色空间/静态/Vivid 原生元数据、最终 pass sRGB→BT.2020+PQ、BT.2446/2390 风格曲线、参考白 100–600 nit/峰值 100–10000 nit 含 8000 nit 档/高光 1–40×、ini 轮询热应用亮度参数，失败自动回退 SDR；`stage_ohos_runtime.py::patch_hdr_ohos` 改 `shaders.c`/`exec.c` 48 字节 present push constants/`device.c` 10-bit 交换链与中间 compose/`settings.c/h` HDR 字段；`build_ohos_runtime.ps1` 新增 `-lnative_window`）；新增诊断设置 `perf_profile`/`perf_pace`（映射 `LARECOMP_VK_PROF`/`LARECOMP_LOG_PACE`，默认关）与 `hdr` 系 6 个选项；`openharmony.c::plat_init` 写只读 `files/android/soc-topology.txt`（magic `TOTKSOC1`）并打 `[ohos-soc]`；`ohos_xeg.c` 增加 `hw_rt_vk`/`xeg_spatial_supported`/`xeg_neural_supported`/`fg_supported_any`/`opengtx_supported` 能力汇总；`libmain.so` 7,144,672 bytes / 79 objects、`libtotkrecomp.so` 268,688 bytes；
  - **hap15 追加（睡前补完剩余离线项，全部默认关闭）**：① **HDR 补齐**：`device.c` 启用/探测 `VK_HUAWEI_hdr_vivid` 扩展并链入 `VkPhysicalDeviceHdrVividFeaturesHUAWEI`；`EntryAbility.ets` 读 `display.hdrFormats`/`getBrightnessInfo` 经 NAPI `setDisplayHdrInfo(mask,nits)` 传面板能力，`ohos_hdr.c` 回退读 `LARECOMP_DISPLAY_HDR_MASK/NITS`；② **3D LUT**：新 `ohos_lut.c/h`（BOTW 同源 .cube 解析）、`patch_lut_ohos`（`exec.c` 上传 RGBA8 3D 纹理 + `lut.frag` 末遍后处理 + `lut`/`lut_strength` 设置）、设置页“3D LUT 文件”导入卡（保存 `files/lut.cube`）与强度选项，默认 `lut=0`；③ **帧生成初版**：新 `ohos_fg.c/h`（BOTW 同源 `HMS_FG_*_VK` 适配 TOTK `vk_fg_frame(game,&hold,gen)`）、`patch_fg_ohos` 在 `__OHOS__` 打开 `device.c` 现有帧生成 present 块并抓场景 UBO viewProj，`frame_generation`/`frame_gen=0` 默认关，缺库/失败 `[ohos-fg]` 回退；当前深度为占位图（`ohos_fg_scene_depth` 预留未接）；④ **光追占位**：`ohos_rt.c/h` + `raytracing=0`，只记请求与 `xeg-caps.txt` 的 `raytracing_requested`/`rt_hw_ready`/`rt_path=placeholder`；⑤ **`pipe_prewarm`** 设置暴露（默认 0）；`libmain.so` 7,222,656 bytes / 82 objects、`libtotkrecomp.so` 270,080 bytes、`hap15` 228,597,028 bytes（218.01 MB，audit passed，114 entries）；未安装未推送；
  - 仍保留的安全桩：AHB、BC shadow、watchdog mock、`vk_vamm_last_read_seq`、`vk_gpu_floor_*` 等，见 `overlay/runtime/nvn/vulkan/ohos_stubs.c` 与 `overlay/runtime/nvn/vulkan/watchdog.c`；`textures.c` 的 BC CPU 解码/AHB/Turnip format list/`tex_discard` 仍保持 Android-only。
- **ArkTS 壳与 NAPI**：`entry/` 复用旧 TOTK 壳并切到 SDL3 XComponent（`libraryname: 'SDL3'`），`entry/src/main/cpp/totk_napi.cpp` → `work/totkrecomp-ohos/libtotkrecomp.so`（`scripts/build_ohos_napi.ps1`）。NAPI 现在会：
  - 设置 `LARECOMP_SETTINGS=<files>/android/totkrecompandroid.ini`；从 ini 读 `console_mode` 设 `LARECOMP_HANDHELD`，读 `frame_rate` + 面板最大 Hz 设 `BOTWRECOMP_EXPECTED_FPS`（复用共享 libSDL3 的 BOTW expected-fps 补丁）；
  - 加载 `<files>/android/env.txt`、`env-dev.txt`、`env-dev-*.txt`（旧后端环境变量约定 + 诊断）；这些文件在 `ApplyRuntimeEnv()` 之后加载，可覆盖所有设置项对应的 env；
  - 导出/调用 `totk_ohos_*` 触屏、手柄、启动状态、前台桥符号（现在 `libmain.so` 已真实导出）；新增 `perfStats()` 给 ArkTS 性能浮窗读取 FPS / `vk-render` 耗时 / GPU ms / 动态分辨率倍率 / `nativeOn`（原生/静态）；
  - 设置页 `SettingsModel.ets` 重写：写 `totkrecompandroid.ini`（frame_rate/resolution/output/upscaler/antialias/game_fxaa/shadows/shadow_*/point_shadows/far_clip/aspect/rumble/motion/language/show_fps + console_mode + 性能项 `native_code`/`async_render`/`tiler_opts`/`render_pin`/`game_pin`/`opengtx`/`heap_file`/`ubo_direct`/`feedback_inplace`/`perf_overlay`，固定 `sync_lag=1`）与精简后的 `env.txt`，旧 settings.json 值自动迁移（旧 `fps_cap=90/120` 迁移为 `unlocked`，旧 `xeg` 迁移为 `harmony`，`xeg_ai`/`harmony_ai`→`harmony_neural`）；`upscaler` 新增 `harmony`（鸿蒙空域超分 XEngine，失败自动回退 SGSR1）与 `harmony_neural`（鸿蒙空域 AI 超分，API 26，默认不选），新增 `sharpness` 0–100（写 `sharpness = 0.000..1.000`）与 `opengtx`（默认 0 关）；预设更新为流畅/均衡/画质/高帧率（画质=2x 渲染+2K 输出+底座+FSR1+SMAA；高帧率=540P+120 unlocked+阴影关+无抗锯齿+双线性）。NAPI 把新项映射为 `LARECOMP_OHOS_GAME_PIN`、`LARECOMP_VK_MEMFD`、`LARECOMP_UBO_DIRECT`、`LARECOMP_OPENGTX`（默认均不改变现有行为：`heap_file=0`/`ubo_direct=0`/`opengtx=0`，`game_pin=1`）。
- **旧数据复用（本地已改，未重推）**：
  - RomFS：NAPI 设 `LARECOMP_ROMFS=<files>/game-v143/romfs.bin`，`main.c` OHOS 补丁直接采用该路径（不写 `romfs.link`，原址只读）。
  - 字体：`patch_pl_ohos()` 在 `pl.c` 中把 `bfttf_decode()` 改为 Switch 真实 BFTTF 大端解码（key=`0x7f9a0218`、校验 `size+8==len` 与 version），`std[]` 加入 `/system/fonts/HarmonyOS_Sans.ttf`、`/system/fonts/HarmonyOS_Sans_SC.ttf`，并保留旧 `game-v143/fonts/0-standard.bfttf` 回退；hap16 真机已确认 5 个旧字体 + 系统字体加载成功，不需要重推 17 MB 字体。
  - 存档：NAPI 首启把旧 `android/user-data/save/<uid>` 链到 TOTKDroid 的 `<files>/save/save_0`（同沙箱同签名，原址复用），`SaveStore` 已改到 `save/save_0`、备份仍在旧 `android/save-backups`。
  - ExeFS：5 个文件（`main/sdk/subsdk0/rtld/main.npdm`）此前已推送至手机旧沙箱；本地源在 `prepared/totkrecomp/extracted/exefs`。**不要重推游戏数据**。
- **本地 HAP 产物**（hap16 已安装真机验收；其余未安装/未推送）：
  - `artifacts/release/hap7/totkrecomp-harmonyos-hap7-signed.hap`（217.72 MB，含 `totkgame.so` 与 VMA/volk 修复，`--ps view game` 冒烟前需装）；
  - `artifacts/release/hap8/totkrecomp-harmonyos-hap8-signed.hap`（217.75 MB，audit 通过，114 entries）：含输入桥、设置桥、动态分辨率/高帧率/2K 输出支持，未真机验证；
  - `artifacts/release/hap9/totkrecomp-harmonyos-hap9-signed.hap`（217.78 MB，audit 通过，114 entries）：中间构建，含性能路径但缺少性能浮窗与 `feedback_inplace` 开关；被 hap10 取代；
  - **`artifacts/release/hap10/totkrecomp-harmonyos-hap10-signed.hap`（217.8 MB = 228,379,865 bytes）**：第一轮性能路径（异步转译线程/sync lag/Maleoon 瓦片默认项/GPU 时间戳动态分辨率/FIFO/渲染线程绑核）、设置页 6 个性能选项与 ArkTS 性能浮窗；
  - **`artifacts/release/hap11/totkrecomp-harmonyos-hap11-signed.hap`（217.91 MB = 228,500,379 bytes，audit passed，114 entries）**：第二轮本地构建（`game_pin`、`heap_file` 零拷贝堆通路、`ubo_direct`、`[ohos-perf]` 日志、release `-O3`、textures/cmdbuf async 修复）；
  - **`artifacts/release/hap12/totkrecomp-harmonyos-hap12-signed.hap`（217.94 MB = 228,521,760 bytes，audit passed，114 entries）**：第三轮本地构建（XEngine 空域超分、`sharpness`、探测、旧 90/120 迁移修复）；
  - **`artifacts/release/hap13/totkrecomp-harmonyos-hap13-signed.hap`（217.94 MB = 228,526,622 bytes，audit passed，114 entries）**：hap12 基础上追加默认关闭的 XEngine 空域 AI 超分（`upscaler=harmony_neural`，API 26）、OpenGTX opt-in（`opengtx=0` 默认关，动态 `libopengtx.so`）和 `opengtx_*` 能力探测；
  - **`artifacts/release/hap14/totkrecomp-harmonyos-hap14-signed.hap`（217.97 MB = 228,562,165 bytes，audit passed，114 entries）**：追加默认关闭 HDR10/HDR Vivid（`hdr=off` 默认，含 8000 nit 峰值档/40× 高光/亮度热应用）、`perf_profile`/`perf_pace` 诊断设置、SoC 拓扑探针 `soc-topology.txt` 与 `xeg-caps.txt` 能力汇总；保留对照；
  - **`artifacts/release/hap17/totkrecomp-harmonyos-hap17-signed.hap`（218.01 MB = 228,596,434 bytes，audit passed，114 entries）：最新本地包，未装机**：修复 OHOS 交换链方向——`stage_ohos_runtime.py::patch_device_ohos()` 增加 OHOS 分支，`preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR`（与 BOTW OHOS 实现一致，横向 extent），并打 `[vk] swapchain(OHOS): caps ... transform ... preTransform IDENTITY` 日志；修复 hap16 画面旋转 90°+拉伸（此前误判为字体/UI 花屏、卡加载；逆向还原截图中文字正常）。
- **`artifacts/release/hap16/totkrecomp-harmonyos-hap16-signed.hap`（218.01 MB = 228,596,543 bytes，audit passed，114 entries）：已安装真机验收过**：`patch_pl_ohos()` 改为 BFTTF 大端解码并加入 HarmonyOS 系统字体回退，修复 hap15 点进游戏闪退；首启不再闪退、字体加载成功、可达标题菜单；方向问题已由 hap17 修复（`doc-totk/13-真机验收记录-hap16与BOTW复查-2026-12-21.md`）。
  - `artifacts/release/hap15/totkrecomp-harmonyos-hap15-signed.hap`（218.01 MB = 228,597,028 bytes，audit passed，114 entries）：追加默认关闭的 HDR 面板探测/`VK_HUAWEI_hdr_vivid` 特性位、3D LUT（含导入/强度）、Huawei FrameGeneration 超帧初版、光追占位、`pipe_prewarm` 设置；真机点进游戏立即闪退（BFTTF 字体解码端序），保留为闪退复现对照。
  - 更早装过的 `hap6`（14.38 MB）仅本地存档版本，曾因 VMA 断言闪退，已被 hap7/hap8 取代。
- 性能研究、540P/120Hz 可行性判断与明天真机测试矩阵见 `doc-totk/09-性能优化与540P120Hz可行性研究-2026-12-21.md`，第二轮完成清单见 `doc-totk/10-离线性能筹备完成清单-2026-12-21.md`，第三/四轮鸿蒙图形特性/HDR 研究、剩余事项与 hap14 说明见 `doc-totk/11-鸿蒙图形特性与BOTW超分移植研究-2026-12-21.md`，**逐项验收表见 `doc-totk/12-离线完成项验收表-2026-12-21.md`**，**真机验收记录与 BOTW 复查见 `doc-totk/13-真机验收记录-hap16与BOTW复查-2026-12-21.md`**。下一步：先定位 UI 竖条花屏 + 二次启动卡加载循环（存档/缓存/文字渲染路径）并修 `display_nits=2` 探测，再跑 120fps、`native_code=1`、`heap_file`/`ubo_direct`、XEngine 空域/空域 AI 超分、OpenGTX、HDR10/Vivid、3D LUT、超帧初版、光追占位、`pipe_prewarm`；XEG 时域 AI、自适应 VRS、超帧真实场景深度接入、作弊引擎、单槽存档工具、虚拟手柄拖动编辑等见 doc 08/09/11/12；`watchdog` 真实实现与 `vk_vamm_last_read_seq` 精确语义仍待后续。

## 目录（约定的最终形态；按 P0 / 阶段一逐步填）

```
backends/totkrecomp/
├── README.md / UPSTREAM_PIN / .gitignore / upstream.py   # 骨架
├── scripts/               # stage_ohos_runtime.py、build_ohos_runtime.ps1、build_ohos_napi.ps1；待建 sweep_ohos_runtime.ps1 …
├── overlay/               # OHOS 平台层 openharmony.c、platform.h、ohos_stubs.c 等薄覆盖
├── entry/                 # ArkTS 壳（旧 TOTK 壳改造，SDL3 XComponent + libtotkrecomp.so NAPI 桥）
├── AppScope/ / hvigor/ / oh-package.json5 / build-profile.template.json5 / hvigorfile.ts   # HAP 工程配置
├── native-harmonyos/build_hap.ps1   # 本地签名打包 HAP + 包内容审计
├── docs/                  # 待建：移植指南.md、P0-REPORT.md、ANDROID-AUDIT.md、CHANGELOG.md
├── upstream/              # 上游检出（pin；gitignore；随时可删重建）
└── (仓库根 prepared/、work/、artifacts/totkrecomp/)  # 本地产物，不进 Git
```

## 规矩（红线）

- **本目录保持干净**：只放代码、脚本、文档；不放游戏文件（exefs / romfs / 字体 / 存档 / 密钥一概不进）。
- `upstream/`、`prepared/`、`artifacts/`、`work/`、签名与 HAP 都是本地产物，不进 Git、不进完整包；构建中间产物走仓库根 `prepared/`、`work/`。
- **上游只读**：不直接改 `upstream/`；改动一律放 `overlay/`（整文件覆盖 + 最小 diff）；换基线 = 改 `UPSTREAM_PIN` → `python upstream.py --fetch` → 重放 overlay。
- **数据复用**：不写 `romfs.link`、不重推 16 GB；手机端沿用同包名 `nx2h.<pc>.totk`（同签名、同沙箱）；RomFS 通过 `LARECOMP_ROMFS` 直接读旧 `files/game-v143/romfs.bin` 原址，字体从旧 `game-v143/fonts` 回退读，存档链接到旧 `android/user-data/save/<uid>`。**禁止推送任何游戏数据**；唯一缺口是 ExeFS 原生游戏代码（旧数据与本地 prepared 有解包文件，但未经用户许可不推送、不打包进 HAP）。
- **不启用**：Android ImGui UI/JNI、Adreno 工具、LSFG（`TOTK_LSFG=OFF`）、FFmpeg（首版 `LARECOMP_NO_FFMPEG`）。
- **包名统一 `nx2h.<pc>.totk`**：换包名等于换沙箱，旧数据读不到；新旧后端二选一覆盖安装。
- **不碰旧后端**：`backends/NativeGames-harmonyos/` 与旧 `env.txt`/`prepared` 数据保持只读复用。

## 用法

```powershell
cd backends\totkrecomp
python upstream.py           # 拉取/核对 pin 上游到 upstream/
python upstream.py --fetch   # 同上（--fetch/--update 会同步到 pin）
python upstream.py --check   # 0 = 在 pin

# 构建 runtime（libmain.so）、NAPI（libtotkrecomp.so）与首个本地签名 HAP（不安装/不推送）
pwsh -File scripts\build_ohos_runtime.ps1
pwsh -File scripts\build_ohos_napi.ps1
pwsh -File native-harmonyos\build_hap.ps1 -Tag hap1 -Bundle nx2h.<你的包名>.totk
```

独立运行 `build_hap.ps1` 会通过 `nx2h.signing` 临时写入 `build-profile.json5` 与真实包名，构建结束后自动还原；`entry/build/`、`entry/libs/`、`build-profile.json5` 等生成物均在 `.gitignore` 中。

图标沿用 `nx2h` 的做法：后端仓库里只保留中性占位图（`AppScope/.../app_icon.svg`、`entry/.../game_icon.png`）。打包时 `scripts/hap_icon.py` 从 `work/icons/0100F2C0115B6000.jpg`（也可用 `-Icon <路径>` 指定）临时生成 512×512 的 `app_icon.png`（RGB）与 `game_icon.png`（RGBA）放进 HAP，构建结束（含失败）后自动还原占位图；官方图片不进入仓库。

上游树特征（Day 1 核对）：`runtime/` 171 个文件、`runtime/native.c`、`runtime/nvgfx` 无、`runtime/nvn` + `runtime/hle`、`tools/`、`third_party/`、`LICENSE`（MIT）。