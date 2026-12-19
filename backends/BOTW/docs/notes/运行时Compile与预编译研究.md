# BOTW 运行时 Compile 与预编译可行性研究

> 调研日期：2026-12-07
> 研究对象：`nxnative/NX2Harmony/backends/BOTW/`（当前活跃 BOTW 后端）
> 对比资料：`backends/totk-android/games/totk/android/{APP.md,VULKAN.md,DEBUGGING.md}`
> 实测数据：`work/botw-native15.log` ~ `botw-native19.log`、`work/_t2.log`

---

## 0. 一句话结论

游戏运行时那个吃 CPU 的 **compile 不是编译游戏代码，也不是在手机上翻译着色器**，而是 **Vulkan 驱动（Maleoon/Turnip）把 SPIR-V 编译成 GPU 机器码的 Pipeline State Object（PSO）创建**。
每个驱动没见过的 pipeline key 大约 **70–150 ms CPU**，首次进新区域能卡住几秒。这个开销**不能靠"离线把 SPIR-V 编成 GPU 二进制"消除**（Vulkan 的 pipeline cache 是驱动私有、绑定 GPU+驱动版本的），但可以**通过缓存 + 后台预编译 + keylist 预热大幅前移和摊薄**。当前 BOTW 后端已经实现了几乎全部机制，**问题是默认没打开 keylist 预热、也没打包 keylist 资产**——这是最高性价比的下一步。

---

## 1. Compile 到底是什么：三层"编译"要分清

代码库里同时存在三种被称为 compile 的工作，只有第 2 层是运行时 CPU 热点：

| 层 | 做什么 | 在什么时候 | 是否运行时 CPU 热点 | 证据 |
|---|---|---|---|---|
| ① 着色器翻译 | BNSH（Switch 着色器二进制）→ SPIR-V | 主要在 PC 端离线（`totk_xlate`，Ryujinx 1.3.2 移植版） | ❌ 只有当种子缺失时才在设备上触发，当前 `shader missing 0` | `xlate/build_xlate.sh`、`tools/fill_xlate_in_container.py` |
| ② **驱动 PSO 编译** | SPIR-V + 渲染状态 → GPU 机器码（`vkCreateGraphicsPipelines`） | **游戏运行中，首次遇到某个 pipeline key** | ✅ **就是它**，`VK_PIPELINE_COMPILE_REQUIRED` | `vk_draw.c:4334–4337`、`4577` |
| ③ 应用自身 native 编译 | C/HLSL → so/spv，构建期 | 装机/编译 HAP 时 | ❌ 与运行无关 | `build_ohos.py` |

### 1.1 元数据直证

`vk_draw.c:4334–4337` 注释原文：

```c
/* g_pipes: pipe_key -> pipe_ent. A pipeline the pipeline cache holds is made at its first draw; one the driver has
   compile (VK_PIPELINE_COMPILE_REQUIRED: on Turnip 70-150 ms for each new shader, freezes of up to 3 s on a first visit)
   goes to TOTK_VK_COMPILE_THREADS worker threads (default 2; 0 compiles at the draw, as before) and its draws are skipped
   until it is ready ... */
```

上游文档 `APP.md:5404–5405` 给出同样数字，并说明优化效果：Gerudo Town 首次访问最长卡顿 **3.8 s → 0.8 s**。

### 1.2 为什么这么吃 CPU

`pipe_create_kind()`（`vk_draw.c:4577–4710`）把一整套状态打包进 `VkGraphicsPipelineCreateInfo`：

- 2 个 shader stage（VS/FS）+ subgroup size + specialization（DEPTH16 nudge）
- 17 个 vertex binding、32 个 attribute、16 个 divisor
- 拓扑、光栅化、多重采样、深度/模板、8 路 color blend、logic op
- 19 项 dynamic state、`VkPipelineRenderingCreateInfo`（8 路 color format + depth/stencil format）
- `VkRenderPass` 兼容对象（BOTW 后端特有的 classic render pass 分支）

驱动拿到这个组合后要做完整的 **SPIR-V 优化 + 寄存器分配 + ISA 发射**。Maleoon 是 tiler，编译链尤其重。这活儿是**纯 CPU 的 LLVM 风格后端编译**，所以核心占用直接飙上去。

#### 组合爆炸是根因

`pipe_key` 包含 shader 指针、topology、polygon mode、depth clamp、8 个 color format、depth/stencil format、samples、a2c、chmask、blend 方程、attr/stream 三元组等十几个维度。游戏每次换 render target 尺寸、格式、blend 状态都可能生成新 key。因此"新 shader 700 个"不等于"新 pipeline 700 个"——实测常见 **几百个 shader 产生上千个 pipeline key**。

---

## 2. 代码路径：从 draw 到 compile

### 2.1 主链路

```
游戏 draw
  └─ pipe_get(vs, fs, prim, layout)                     vk_draw.c:5126
       ├─ cache_probe = V.has_cache_control             vk_draw.c:5199
       ├─ pipe_create(..., FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT, ...)
       │    → vk_pcache_graphics()                      vk_draw.c:4694
       │    → 命中：立即返回 pipeline（几乎 0 成本）
       │    → 未命中：VK_PIPELINE_COMPILE_REQUIRED
       ├─ 未命中 + async 允许：
       │    ├─ pipe_fast_get()  用已就绪的 library 子集拼一个临时管线  4765
       │    ├─ pipe_enqueue()   排进 worker 队列                     5204
       │    └─ return NULL / fast → 本次 draw 被跳过（新物体晚几帧出现）
       └─ 未命中 + 同步路径：pipe_create(..., flags=0, synchronous=1)
            → 驱动当场编译，卡顿发生在这里                             5226
```

### 2.2 线程策略

`compile_threads()`（`vk_draw.c:4937–4945`）：

- 读 `TOTK_VK_COMPILE_THREADS`，默认 **2**，范围 0–8
- 当前实验 env（`work/env-dev-*.txt`）全部设成 **4**
- 若驱动不支持 `pipelineCreationCacheControl`，强制降为 0（退回同步）
- worker 跑在 `VK_WORKER_NICE = 10`（`vk_int.h:689`），让位给游戏主线程
- `TOTK_VK_PIPE_BOOST=1` 可让等待线程把自己的 nice 借给 worker（`vk_draw.c:4418–4452`），默认关

**重要限制**：异步不是"免费"。draw 被跳过意味着新物体/特效晚出现几帧；非屏幕 capture（小方形探针面）**强制同步**（`vk_draw.c:5192–5194, 5219`），否则 Gerudo 广场光照会变。

### 2.3 日志里的观测口径

每 300 帧一行（`vk_draw.c:12144`）：

```
[nvn-vk] frame N, stutter: longest frame X ms, A frames over 33 ms, B over 50 ms;
         C new pipelines took Y ms (longest Z ms);
         D compiled on worker threads in ... ms;
         sync compiles E in ... ms;
         prewarm waits F in ... ms; ...
```

含义：`C/Y` 是创建调用总耗时（含 cache 命中），`D` 是后台 worker 真正编译的数量，`E` 是同步编译（**卡顿主因**），`F` 是等预热的次数。

---

## 3. 实测数据：冷/热缓存差一个数量级

从 `work/botw-native15.log`（pipeline cache 仅 6 KiB，冷）与 `botw-native16/17/18/19.log`（1330–1366 KiB，热）对比：

| 日志 | 启动时 cache | 窗口 | 最长帧 | 新 pipeline | worker 编译 | 同步编译 | prewarm 等待 |
|---|---|---|---|---|---|---|---|
| native15 | **6 KiB（冷）** | frame 300 | **228.9 ms** | 14 / 90.6 ms | 8 / 499 ms | 1 / 54.4 ms | 7 / 292 ms |
| native17 | 1330 KiB | frame 300 | 141.2 ms | 31 / 60.3 ms | 3 / 80.5 ms | 2 / 10.4 ms | 0 |
| native17 | 1330 KiB | **frame 600** | **1352.6 ms** | 49 / 731.8 ms | 6 / 223.4 ms | **29 / 689.6 ms** | 1 |
| native17 | 1330 KiB | frame 900 | 985.0 ms | 424 / 614.1 ms | 244 / 4703.8 ms | 35 / 397.1 ms | 14 |
| native18 | 1330 KiB | 同场景 frame 600 | 1352.6 ms | 49 / 731.8 ms | 6 / 223.4 ms | 29 / 689.6 ms | 1 |
| native19 | **1366 KiB** | frame 600 | 1063.2 ms | 49 / 113.6 ms | 5 / 46.9 ms | 27 / 60.6 ms | 0 |
| native18 | 1330 KiB | frame 4800+（稳态） | 43–46 ms | 0 | 0 | 0 | 0 |

**读法**：

1. 即使有 1.3 MiB 热缓存，**换区域仍会爆一轮同步编译**（native17 frame 600 的 29 次 / 689.6 ms，对应 1352 ms 最长帧）。说明缓存增长跟不上探索速度。
2. native19 的 cache 多了 36 KiB，同一窗口同步编译耗时从 689.6 ms → 60.6 ms（虽然次数相近）：**命中 cache 的 pipeline 创建几乎是免费的**，这 36 KiB 就是那批 key。
3. 稳态（frame 4800+）所有计数归零，帧时稳定 40–50 ms。**compile 是"探索税"，不是持续开销**——但探索发生在玩家进新地方的时候，最影响体验。

---

## 4. 现有机制清单：哪些已实现、哪些没开

### 4.1 已实现并默认生效

| 机制 | 位置 | 状态 |
|---|---|---|
| Pipeline cache 持久化 | `nvn_vk.c:627–629, 1046–1062`；实现在 `artifacts/.../vk_pcache.c` | ✅ 默认开，路径 `state/vk-pipeline-cache.bin` |
| Context envelope 校验 | `vk_pcache_identity.h`、`APP.md:5412–5435` | ✅ 校验 TU_DEBUG / driver.so SHA256 / Vulkan UUID；不匹配拒绝加载并改名 `.stale` |
| Cache 导入（跨设备） | `nvn_vk.c:1050–1059` | ✅ 默认尝试 `vk-pipeline-cache.bin`，合并后改名 `.imported` |
| 异步编译 worker | `vk_draw.c:4334–4337, 4937–4945` | ✅ 默认 2，实验 env 设 4 |
| Pipeline key memo / 64 路 front cache | `vk_draw.c:5126–5190` | ✅ 常开 |
| 着色器种子（预翻译 SPIR-V） | `work/botw-seed/out/shaders/botw/` | ✅ 627 个 .spv 已推送；日志 `shader missing 0` |
| 种子补漏脚本 | `fill_shaders_botw.py` | ✅ 可用；四轮请求 622→260→38→18→1，已收敛 |

### 4.2 已实现但默认关闭 / 未接线

| 机制 | 开关 | 现状 | 价值 |
|---|---|---|---|
| **PSO keylist 收集 + 预热** | `TOTK_PSO_COLLECT=1`、`TOTK_PSO_KEYS=<path>`、`TOTK_PSO_PREWARM` | 代码完整（`vk_pipeline_prewarm()` @ `vk_draw.c:5076`，include `vk_pso_runtime.inc` @ `4533`），编译默认 `TOTK_PSO_COLLECT_DEFAULT=0`（`build_ohos.py:137`）；**BOTW 没有打包 keylist，日志里没有 `[pso-collect]` / `[pso-prewarm]` 行** | ★★★ 最高 |
| Graphics pipeline library | `TOTK_VK_PIPELINE_LIBRARY=1` | 默认关（`nvn_vk.c:675–678`）；Maleoon 是否支持 `VK_EXT_graphics_pipeline_library` 需实测 | ★★ 拆 4 子集复用，减少组合爆炸；`pipe_fast_get()` 已实现 |
| PSO 预测 | `TOTK_PSO_PREDICT=1`（+`TOTK_PSO_SCAN_ADAPT`） | 默认关（`vk_draw.c:4376–4383`） | ★★ 顺着 draw 序列提前扫下一段 key |
| 优先级借出 | `TOTK_VK_PIPE_BOOST=1` | 默认关（`vk_draw.c:4418`） | ★ 减少 join worker 的等待 |
| Compute pipeline 预热 | `TOTK_PIPE_WORKERS` | 上游有；BOTW 日志里 compute pipeline 数量少 | ★ 低优先级 |

### 4.3 不能做的（可行性边界）

- **不能把 SPIR-V 离线编译成 Maleoon 可执行的二进制直接分发**。Vulkan 的 pipeline cache 内容是**驱动私有、不透明**的，绑定 vendor/device/cache UUID 和驱动构建；上游还额外绑了 `TU_DEBUG` 与 `driver.so` SHA256。跨 GPU / 跨驱动版本一律拒绝加载（`vk_pcache_identity.h`，`APP.md:5412–5435`）。
- **不能只靠"打包一份 keylist"就预热**。预热需要每个 key 对应的**精确种子 SPIR-V 变体**才能解析；上游 `how-it-works.md:44` 明确说 "A pipeline identifier list alone cannot do this when its shaders are absent"。BOTW 的种子已覆盖当前请求（`shader missing 0`），所以这条路现在**可行**。
- **不能消除首次编译**：只能前移到启动/菜单/后台，或摊到 worker 线程。已入 cache 的 key 才真正免费。

---

## 5. 可落地的预编译方案（按性价比排序）

### 方案 A：把 pipeline cache 固化为交付物（立即可做，零代码改动）

已经在发生，但没有被"产品化"。当前 cache 在设备私有目录，卸载/清数据就没了。

```bash
# 1. 设备上玩过一轮（尽量覆盖常去区域），让 state/vk-pipeline-cache.bin 长大
# 2. 导出到电脑
hdc file recv -b nx2h.<本机哈希>.botw \
  /data/storage/el2/base/haps/entry/files/android/state/vk-pipeline-cache.bin \
  <工作目录>/work/pcache/vk-pipeline-cache.bin

# 3. 新设备/重装后放进 android/ 目录，启动时自动 merge（nvn_vk.c:1050）
hdc file send -b nx2h.<本机哈希>.botw \
  <工作目录>/work/pcache/vk-pipeline-cache.bin \
  /data/storage/el2/base/haps/entry/files/android/vk-pipeline-cache.bin
```

注意：导入文件必须匹配 context envelope（同一 GPU、同一驱动 so、同样 TU_DEBUG）。不匹配会写 `.stale` 并拒绝——**保留第一份 `.stale` 备份再换驱动**。

### 方案 B：收集 keylist → 启动预编译（最大收益，需跑一轮收集）

代码已全备，只差开启和产物归档。

```bash
# 1. 在 totk.env / env.txt 打开收集（收集器把成功创建的 key 写到 cache 旁 .pso-keys）
TOTK_PSO_COLLECT=1
TOTK_VK_COMPILE_THREADS=4

# 2. 按固定路线跑一遍游戏（每个区域进一次、菜单开一次），让 keylist 收敛
#    目标：覆盖玩家会去的地方，而不是随机乱走

# 3. 导出 keylist + cache
hdc file recv -b nx2h.<本机哈希>.botw \
  /data/storage/el2/base/haps/entry/files/android/state/vk-pipeline-cache.bin.pso-keys \
  <工作目录>/work/pso/botw-keys.bin

# 4. 打包/部署：把 keylist 放进 app assets，或在 env 里指路径
TOTK_PSO_KEYS=<设备上的绝对路径>
TOTK_PSO_PREWARM=1       # 默认有 keylist 就开；0 用于 A/B 对照
```

预热行为（`APP.md:1226–1248` / `VULKAN.md:1215–1248`）：

- 启动时解析 keylist → 精确种子变体 → 建 layout → 投递到**独立低优先级队列**
- `background_worker_limit=1`，只有 worker 0 跑推测任务；**demand 永远优先**
- 只编译 cache probe 返回 `COMPILE_REQUIRED` 的 key，已缓存的跳过
- 捕获类 key 优先；压力 heuristics（>40 ms 帧、>25 ms 录制等）会暂停预热 500 ms
- 进度写到 `<cache-path>.pso-state`，绑定 keylist 摘要 + cache envelope SHA256；换驱动/种子会重建

日志验收行：
```
[pso-prewarm] list=... resumed=N/T missing=M startup_ms=...
progress N/T ... build_ms=... wall_ms=...
```

### 方案 C：打开 pipeline library（需先探测设备能力）

`TOTK_VK_PIPELINE_LIBRARY=1`。代码已把 pipeline 拆成 4 个 immutable 子集（VERTEX_INPUT / PRE_RASTER / FRAGMENT / OUTPUT，`vk_draw.c:4354–4359`）分别编译、按需链接（`:4765–4795`）。若 Maleoon 支持该扩展，可把"shader × target 格式"的笛卡尔积降成"shader 子集 + 输出子集"之和。

风险：Maleoon 的扩展支持未知，且 library 编译本身也要 CPU；需 A/B 实测，不要盲开。

### 方案 D：提前"烤机"而不是提前编译（运维手段）

在玩家不感知的时机（首次启动的账号创建/设置页/标题画面）跑一段固定 draw 序列，走正常 demand 路径但用 worker 慢慢编。这与方案 B 本质相同但不需要 keylist 文件格式，代价是要在游戏里埋一段预热场景。BOTW 目前没这机制。

---

## 6. 验证与 A/B 方法

固定变量：同一设备、同一驱动 so、同一 `TU_DEBUG`、同一种子 pack、同一存档、同一路线、同样冷缓存输入。

| 对照 | 期望观察 |
|---|---|
| `TOTK_PSO_PREWARM=0` vs `1`（用同一 keylist） | `[pso-prewarm]` 行；进新区域时 `sync compiles` 次数、最长帧、>50 ms 帧数下降 |
| `TOTK_VK_PIPELINE_LIBRARY=0` vs `1` | `[pipeline-library]` 日志；新区域总 build 时间、`library_skips` |
| `TOTK_VK_COMPILE_THREADS=2` vs `4` | `compiled on worker threads` 的 wall time；注意 CPU 争抢可能反而变慢 |
| 冷 cache（6 KiB）vs 热 cache（1.3 MiB） | 已有实测：同步编译 689.6 ms → 60.6 ms（同窗口） |

关键指标在 `stutter:` 行与 `frame N, per frame:` 行（`vk_draw.c:12144`、`12153`）。`compile count totalMS` 只统计**同步**构建，不含 worker 时间（`APP.md:2227`）。

---

## 7. 建议的下一步

1. **立刻做**：把现有 1.3 MiB pipeline cache 导出归档，纳入装机流程（方案 A）。这是零风险、零代码改动的收益。
2. **一轮收集**：开 `TOTK_PSO_COLLECT=1` 按固定路线跑一次，导出 `.pso-keys`，验证 `[pso-collect]` 与文件完整性（方案 B）。
3. **A/B 验证**：用同一存档、同一路线对比 prewarm 开/关的 `sync compiles` 与最长帧，确认收益后再考虑把 keylist 打进 HAP 资产。
4. **谨慎尝试**：`TOTK_VK_PIPELINE_LIBRARY=1` 与 `TOTK_VK_PIPE_BOOST=1`，各自单独 A/B。
5. **不要做**：试图离线生成 Maleoon GPU 二进制并跨驱动分发——Vulkan 语义上不成立，上游也明确放弃了这条路。

---

## 8. PC 预编译选项 与 手机端预编译按钮：可行性分析

用户提出两个产品化入口。结论：**PC 端可行且是正确做法；手机端按钮只能做"预热触发/状态查看"，不能做"离线预编译"**——因为编译必须由运行时的 GPU 驱动完成，且预热依赖已存在的 keylist + 种子。

### 8.1 先厘清"预编译"在产品上能是什么

| 用户说法 | 技术上实际能交付 | 能否跨设备 |
|---|---|---|
| PC 预编译 | ① 在 PC 上整理/固化 keylist 与 pipeline cache；② 离线翻译着色器种子（已有）；③ 把两者打进 HAP | keylist/种子 ✅；pipeline cache ❌（绑设备/驱动） |
| 手机端按钮 | 触发一次「用现有 keylist + 热缓存的后台预热」，或导出/导入缓存 | 仅限本机 |

### 8.2 PC 预编译选项 —— 可行，且已有完整前端骨架

**现成可挂点**（`native-harmonyos/` 下的 Python 前端）：

| 脚本 | 职责 | 可复用的能力 |
|---|---|---|
| `ohos_env.py` | HDC / DEV / BUNDLE / docker_path 封装 | 设备通信一行调用 |
| `fill_shaders_botw.py` | 拉 shader requests → 容器翻译 → 逐文件推送 | 完整的 PC→设备闭环范式 |
| `build_ohos.py` | 编译 .so，已在 `:137` 定义 `TOTK_PSO_COLLECT_DEFAULT=0` | 可加 `--pso-keys` 参数 |
| `tools/botw_seed.py`、`tools/seed_in_container.py` | 种子生成与校验 | keylist 的 shader 名合法性校验可复用 |
| `artifacts/.../vk_pso_keys.h` | `PSO_KEY_LIMIT=16384`、`PSO_REC_BYTES`、`pso_read/pso_encode` | 格式与上限已定义 |

建议加一个 `pc_precompile.py`，四个子命令：

```bash
# 1) 从设备收集中间产物（keylist + cache + shader requests）
python pc_precompile.py collect --out work/pso/

# 2) 校验：keylist 里每个 shader 根名必须在 botw_shader_list.tsv 的 V 行里
#    复用 vk_pso_keys.h 的准入规则；缺失变体跳过，不猜
python pc_precompile.py verify --keys work/pso/botw-keys.bin

# 3) 固化：把校验过的 keylist 放进入 HAP 的 rawfile
python pc_precompile.py pack --keys work/pso/botw-keys.bin

# 4) 装机：推送 cache + keylist 到设备，写 TOTK_PSO_KEYS
python pc_precompile.py install --device <id>
```

**打包路径**：上游 Android 的做法是 `assets/pso_keys.bin`（由 `assets/pso_keys.tsv` 生成，`build_release.py:20`），APK 里有该 asset 就自动开 prewarm。BOTW 的鸿蒙工程对应位置是 `entry/src/main/resources/rawfile/`（当前只有 licenses）。把 keylist 放到 `rawfile/pso_keys.bin` 后，需要在 native 侧解析 rawfile 路径并传给 `vk_pipeline_prewarm()`——**这一步是唯一需要写 C/ArkTS 胶水的地方**。也可以先走低风险路线：不打包进 HAP，由 PC 脚本装到设备 `files/android/state/`，在 env.txt 里写 `TOTK_PSO_KEYS=<设备路径>`，零代码改动。

**收益边界**：PC 只能整理"键"和"种子"，不能替手机算出 GPU 机器码。真正的编译仍发生在手机首次启动时，只是被挪到后台、不卡第一帧。

### 8.3 手机端预编译按钮 —— 可做，但要重新定义语义

**现状（决定可行性的事实）**：

- 设置页 `SettingsPanel.ets` 只做一件事：把选项写成 `files/android/env.txt` 的 `KEY=VALUE`（`SettingsModel.ets:230–286`）；env.txt 是**启动前**读取的（`totk_napi.c` 注释）。改 env 只能影响下次启动。
- NAPI 导出表（`totk_napi.c:741–761`）只有 start / surface / 触控 / 状态 18 个函数，**没有任何运行时触发 prewarm 的接口**。
- `vk_pipeline_prewarm()` 只在 `nvn_vk.c:1073` 的 `vk_init_once()` 里调用一次，且它内部读 `TOTK_PSO_KEYS` / `TOTK_PSO_PREWARM` 环境变量（`vk_draw.c:5092`）——启动后不会重读。
- 预热队列由 worker 消费，demand 优先，且只在 `compile_threads()>0` 时才有意义（`vk_draw.c:5102`）。

因此按钮有三种可能语义，可行性差别很大：

| 按钮语义 | 可行性 | 说明 |
|---|---|---|
| A. 「预编译并重启」：写 env（开 prewarm + keylist）+ 重启 native | ✅ **可行，改动最小** | 复用现有 env.txt 链路，加一个确认弹窗说明会重启；本质是启动预热的产品化 |
| B. 「立即预热（不重启）」：NAPI 新增 `prewarm()`，运行时投递 keylist | ⚠️ **可行但需改 C** | 要新增一个 NAPI 函数 + 一个线程安全的"重入 prewarm"入口。现有 `vk_pipeline_prewarm()` 会重读记录、重置 `g_pw_*` 状态，直接从运行线程调用不安全；需拆出 `vk_pipeline_prewarm_enqueue(path)` 只做"读取列表→投递队列"，并加互斥保护 `g_pq_head/tail`、`g_pso_warming`。工作量约 1–2 天，风险中 |
| C. 「离线预编译（像 PC 那样生成 GPU 码）」 | ❌ **不可行** | 手机侧没有脱离游戏运行的编译入口；Vulkan pipeline cache 只能由驱动在真实 device 上产出 |

**推荐落地顺序**：

1. 先做 A：设置页加一个开关「启动时预编译着色器（首次进入新区域更流畅）」，勾选后写 `TOTK_PSO_PREWARM=1` + `TOTK_PSO_KEYS=...`。这是**今天就能做**的。
2. 再加一个只读状态卡片：显示 `[pso-prewarm] resumed=N/T missing=M` 和 `stutter:` 里的 sync compiles 计数，让玩家知道自己是否已完成预热。数据来源用现有日志解析，不用改 native。
3. B 作为第二阶段：等 A 验证有收益后再投入。若要做，务必复用 keylist 摘要 + `.pso-state` 续跑机制（上游已实现），避免重复编译。

**风险提示**：

- 预热会占用 CPU（worker nice +10），在运行中触发会与游戏争抢；上游用压力 heuristics（>40ms 帧、>25ms 录制）暂停它，运行时按钮必须保留这些保护。
- 没有 keylist 时按钮必须 disable 并提示"请先在 PC 端生成预编译数据"，否则点了没反应。
- 换驱动/TU_DEBUG 会让 cache 与 `.pso-state` 失效，按钮状态要能显示"需要重新预热"。

### 8.4 两个入口的关系（推荐架构）

```
PC（pc_precompile.py）
  收集 keylist + 校验种子 + 固化 cache
       │  生成 pso_keys.bin
       ▼
HAP rawfile / 设备 files/android/state/
       │  安装在设备
       ▼
手机设置页（按钮/开关）
  选择「启动时预编译」→ 写 env.txt → 重启
       │
       ▼
native vk_pipeline_prewarm()（已有代码）
  低优先级 worker 后台编译，demand 优先，进度落 .pso-state
       │
       ▼
stutter: 行验证收益
```

PC 负责**生产数据**，手机负责**消费数据**，这是 Vulkan 语义下唯一成立的划分。

---

## 9. 终局边界：能否"一次编译、永久零 compile"

> 本节汇总一轮集中追问的结论。核心问题是一个产品诉求：**能不能在进游戏画面之前把所有编译彻底做完，让游戏内（含场景 loading）永远不再编译？** 答案要按"哪些 key 存在"分层，不能一刀切。

### 9.1 先纠正三个术语

| 说法 | 准确含义 |
|---|---|
| 「重启触发预热」 | **不是手机开机**。是把游戏 App 划掉关闭、再重新打开。设置页本来就要求"改设置后重启 App 才生效"（`Game.ets:81` 注释原文），预热按钮复用这条链路。 |
| 「今天编完，明天后天不编」 | **成立**，前提是同一台设备、同一驱动版本；这是 pipeline cache 持久化的本职工作。 |
| 「永久提前编译全部」 | **不成立**，因为一部分 key 在编译时刻尚不存在（§9.3）。 |

### 9.2 能力边界表（最重要的一张表）

| 诉求 | 判定 | 依据 |
|---|---|---|
| 编译过的组合，改天再玩不再编 | ✅ **已成立** | cache 落盘持久化，日志实测从 6 KiB 累积到 1667 KiB，每次启动 `context matched` |
| 进游戏前把"已知清单"全编完再放行（启动闸门） | ✅ **可做** | 进度机制现成：`g_pw_completed/g_pw_total`、`g_pso_ready`（§9.4） |
| 一人跑一遍记录配方，发给所有人 | ✅ **可做** | keylist 不含设备身份（§9.5） |
| 把编好的机器码发给所有同型号设备直接用 | ⚠️ **仅同驱动版本可行** | cache 绑定三项身份（§9.6） |
| 游戏内（含 loading）彻底零编译、且画面正确 | ❌ **不可行** | 新组合的 key 在进游戏前不存在（§9.3） |
| 禁止游戏内编译（不管画面） | ⚠️ **能禁止但会出画面错误** | 新组合无 pipeline 可用 → 物体不显示/黑块 |

### 9.3 为什么"提前准备一套"只能准备一半

一个 pipeline 由 `pipe_key`（实际结构见 `nvn_pso_skey.h:7–9`）**整体**决定：

```
vs, fs                                  ← 着色器（可枚举，游戏就那么多）
cfmt[8], dfmt, sfmt, samples            ← 附件/深度/模板格式、MSAA
blend_en, chmask, blend[8]              ← 混合状态
a2c, poly_mode, topo_class, depth_clamp, logic_op ...
attr[16], stream[16]                    ← 顶点属性与数据流布局
```

字段**任一组合不同就是一个新 pipeline，要重新编译**——这是 Vulkan 规定必须一起烘焙成机器码的。这些字段分两类：

- **着色器那半边**：固定、可枚举（已备 627 个种子），能提前准备。
- **渲染状态那半边**：由"这一帧怎么画"决定，不是可枚举清单：
  - `R.ncolor`（当前 render pass 的附件数）在 `vk_draw.c:5131` 实时读取
  - `cfmt[]` 取决于这一帧 attach 的纹理格式
  - `a2c` 的 bit 2–3 是 MetalFX copy 角色（`nvn_pso_skey.h:12`）

**关键因果**：keylist 靠 `pso_collect_success()`（`vk_pso_runtime.inc:63`）记录，而它只在 pipeline **成功构建之后**被调用。也就是说——**任何一个 key 必须先编译一次才会进清单；不在清单里，启动闸门就无从提前编它**。

现实中"新组合"这样冒出来：第一次遇到"下雨 + 黄昏 + 骑马"的画面，shader 是旧的，但这一帧的附件配置/混合状态是首次组合 → 新 key → 现场编译 → 此后才进清单。你无法在进游戏前预知游戏会渲染出这个状态，除非先把游戏跑一遍。

### 9.4 启动闸门：机制现成，但只覆盖已收集清单

所需机制已经存在，不必重写编译系统：

| 组件 | 位置 | 作用 |
|---|---|---|
| 进度计数 | `vk_pso_runtime.inc:183` 的 `[pso-prewarm] progress X/Y` | 每完成 64 条打一次 |
| 就绪标志 | `vk_draw.c:5122` 的 `g_pso_ready` | 预热是否有条目 |
| 编译中标志 | `vk_draw.c:5121` 的 `g_pso_warming` | 队列是否已投递 |
| 同步让路钩子 | `vk_pso_runtime.inc:167–176` 的 `pso_sync_begin/end` | 游戏需要同步编译时让后台闭嘴（**作者立场是游戏优先**） |

**接线方案**（约 1–2 天）：Launcher 点开始后不进 `pages/Game`，先停在进度页；NAPI 新增 `prewarmStatus()` 暴露 `g_pw_completed/g_pw_total`；达到 100% 才 `replaceUrl` 进游戏。

两个必须知道的前提：
1. **keylist 为空则闸门无意义**——必须先有清单，否则 `g_pw_total=0`，闸门立刻放行。
2. **闸门只消灭清单内的编译**。清单外的新组合依旧会在游戏内现场编译。这是语义限制，不是闸门的缺陷。

为什么不干脆"启动画面转圈全编完"：keylist 上限 16384（`vk_pso_keys.h:15`），未命中 cache 的条目按注释 70–150 ms/条，全编可能是几十秒到几分钟；而且花这段时间仍买不到清单外的覆盖。作者因此选择后台低优先级、demand 优先（`vk_pso_runtime.inc:219` 单测 `demand before background`）、每编一条歇 10 ms（`vk_draw.c:4929`）。

### 9.5 一人跑、全员受益：分发配方而非成品

两种"记录"命运完全不同：

| 记录 | 内容 | 能否分发 |
|---|---|---|
| **pipeline cache** | 驱动私有机器码 | ❌ 绑设备/驱动（§9.6） |
| **keylist（`.pso-keys`）** | `pso_record` = `key[PSO_KEY_BYTES] + frequency + capture`（`vk_pso_keys.h:22`）；key 内是 shader 名（64/77 字符 hex）+ 格式/混合/拓扑，**无任何设备字段** | ✅ **可分发、可合并** |

正确闭环：

```
某人跑一遍（开 TOTK_PSO_COLLECT=1）
   → 生成 .pso-keys（纯配方，几百 KB）
   → 打包进 HAP rawfile / 放 PC 前端
   → 所有人安装时拿到同一份清单
   → 各设备启动时按清单预热（各自编译成自己驱动的机器码）
```

每台设备仍要自己编译一次（机器码不能跨设备），**但没人需要自己先跑一遍去发现有哪些组合**。多人跑不同路线后合并 keylist 可扩大覆盖——`pso_collect_success()` 有去重与 `frequency` 累加，天然支持合并。

### 9.6 同型号芯片能否互拷 cache

cache 加载校验三层（`vk_pcache_identity.h:62–87`），顺序检查：

| 层 | 检查内容 | 同型号芯片能否通过 |
|---|---|---|
| 1 驱动来源 | `custom_driver` 标志 + 自定义驱动 `.so` 的 SHA256 全哈希（`:76`） | 系统驱动时哈希全 0，可过；自定义驱动必须 SHA 一致 |
| 2 TU_DEBUG | 调试环境变量逐字节比对（`:77–85`） | 配置相同即可 |
| 3 Vulkan 身份 | `vendorID + deviceID + pipelineCacheUUID[16]`（`:86`） | 同型号可过，但**UUID 内含驱动 build-id**（注释 `:59–61`） |

结论：

- **同型号 + 同款系统驱动版本 + 同 TU_DEBUG** → 全部通过，cache 可直接互拷 ✅
- **同型号但系统 OTA / 驱动版本不同** → `pipelineCacheUUID` 变化 → `PCACHE_READ_VULKAN` 拒绝，自动改名 `.stale` 重新编译 ❌

作者不按芯片型号放行，是因为 Vulkan 规范不保证 pipeline cache 跨驱动构建兼容；强行分发轻则加载失败，重则画面错误或崩溃。因此 **cache 互拷只是同批设备的短期捷径，分发 keylist 才是长期稳定的做法**。

### 9.7 一句话总结

> 你要的"一次编译、永久零 compile"，**在"已经编过的组合"范围内完全成立，并且现网已经在累积**；在"游戏里可能出现的一切组合"范围内不可能成立，因为那份清单本身就是靠"先编一次"长出来的。能分享的是配方（keylist），不能分享的是成品（机器码）——这是 Vulkan 的语义边界，不是实现取舍。

---

## 附录：关键代码位置索引

| 主题 | 位置 |
|---|---|
| compile 开销注释（70–150 ms / 3 s） | `overlay/android/gfx/vk_draw.c:4334–4337` |
| `pipe_ent` 状态机（QUEUED/BUILDING/READY/FAILED） | `vk_draw.c:4338–4346` |
| Graphics pipeline library 4 子集 | `vk_draw.c:4354–4359` |
| PSO 预测开关 | `vk_draw.c:4376–4383` |
| worker 优先级借出 | `vk_draw.c:4418–4452` |
| `VK_WORKER_NICE = 10` | `overlay/android/gfx/vk_int.h:689` |
| PSO runtime include | `vk_draw.c:4533` |
| `pipe_create_kind()`（真正的创建调用） | `vk_draw.c:4577–4710` |
| `vk_pcache_graphics()` 调用 | `vk_draw.c:4694` |
| `pipe_fast_get()`（library 快速链接） | `vk_draw.c:4765–4790` |
| async worker 编译 | `vk_draw.c:4916–4924` |
| `compile_threads()` | `vk_draw.c:4937–4945` |
| `vk_pipeline_prewarm()` | `vk_draw.c:5076–5124` |
| `pipe_get()` demand 路径 | `vk_draw.c:5126–5244` |
| 启动调用 prewarm | `nvn_vk.c:1073` |
| 默认 cache 路径 | `nvn_vk.c:627–629` |
| cache 导入合并 | `nvn_vk.c:1050–1059` |
| pipeline library 开关 | `nvn_vk.c:675–678` |
| `TOTK_PSO_COLLECT_DEFAULT=0` 编译期定义 | `build_ohos.py:137` |
| 着色器补漏脚本 | `fill_shaders_botw.py` |
| 翻译器构建（SDK align 补丁） | `xlate/build_xlate.sh` |
| 上游 compile 说明 | `backends/totk-android/games/totk/android/APP.md:5403–5415` |
| 上游 prewarm 契约 | `.../VULKAN.md:1205–1248`、`.../VULKAN.md:1215–1248` |
| 设置页写 env.txt | `entry/src/main/ets/components/Settings/SettingsModel.ets:230–286` |
| NAPI 导出表（无 prewarm） | `native-harmonyos/ohos/totk_napi.c:741–761` |
| HAP rawfile 目录 | `entry/src/main/resources/rawfile/` |
| 上游 keylist 打包范式 | `backends/totk-android/games/totk/android/build_release.py:20` |
| keylist 格式与上限 | `artifacts/.../vk_pso_keys.h`（`PSO_KEY_LIMIT=16384`，`pso_record` 定义 `:22`） |
| shader 名合法性校验 | `artifacts/.../vk_pso_keys.h:34–41`（`pso_name`） |
| `pipe_key` 结构（编译状态维度） | `artifacts/.../third_party/d2r_gfx/gfx/nvn/nvn_pso_skey.h:7–9` |
| `a2c` 位含义（含 MetalFX 角色） | `nvn_pso_skey.h:11–15` |
| `R.ncolor` 实时读取 | `vk_draw.c:5131` |
| 预热进度日志 `progress X/Y` | `artifacts/.../vk_pso_runtime.inc:183` |
| `pso_sync_begin/end`（同步让路） | `vk_pso_runtime.inc:167–176` |
| `demand before background` 单测 | `vk_pso_runtime.inc:219` |
| 后台预热每条歇 10 ms | `vk_draw.c:4929` |
| `pso_collect_success()`（成功构建才记录） | `vk_pso_runtime.inc:63` |
| `TOTK_VK_PIPE_WAIT_MAX`（默认 90） | `vk_draw.c:4542` |
| cache 身份绑定三项（vendor/device/UUID） | `artifacts/.../vk_pcache.c:52–53` |
| cache 拒绝原因枚举 | `vk_pcache.c:59–62` |
| cache 三层校验实现 | `artifacts/.../vk_pcache_identity.h:62–87` |
| "UUID 含 Turnip build-id" 注释 | `vk_pcache_identity.h:59–61` |
| 设置页重启语义注释 | `entry/src/main/ets/pages/Game.ets:81` |
| Launcher 启动按钮链路 | `entry/src/main/ets/pages/Launcher.ets:98–108` |
