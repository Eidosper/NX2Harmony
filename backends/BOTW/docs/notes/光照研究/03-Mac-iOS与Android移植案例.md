# 03 · Mac / iOS 与 Android 的 BOTW / TOTK 移植案例

日期：2026-12-19  
目的：回答“Mac/iPhone 上的 BOTW 有没有遇到类似问题”。结论先行：**没有找到与本地“雾块状闪烁 + 水黑 + 场景过亮/满屏雾”完全相同的三症状公开报告**；但 MacNativeGames（Apple Silicon / iPhone，NVN→Metal）和 BOTWRecompAndroid（Adreno / Mali，NVN→Vulkan）分别命中了同一批 TBDR 语义坑，并且 BOTWRecompAndroid 在 Adreno 上遇到与本地 G-buffer 形状完全相同的重复 MRT 问题，表现就是“场景只剩雾”。

## 一、MacNativeGames：Apple Silicon / iOS 上的 TOTK 与 BOTW（NVN→Metal）

### 1.1 项目概况

来源：
- 项目页：https://macnativegames.com/projects/macnativegames/
- BOTW 页面：https://macnativegames.com/games/zelda-breath-of-the-wild/
- 评测/报道：https://portedgames.com/zelda-breath-of-the-wild-mac/ 、https://klav.it/macnativegames-breath-of-the-wild-mac-apple-silicon/
- 技术文档（GitHub raw，本地已下载到 `work/mng-docs/`）：
  - https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md
  - https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/botw-v1.9.0-port.md
  - https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/botw-writeback-waits.md
  - https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/shader-variants.md
  - https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/v1.4.3-port.md

事实：

- 原生 ARM64 + NVN→Metal 4 移植；不是 x86 Rosetta 或完整 Switch 模拟器。
- 2026-10-17 起 TOTK；2026-10-20 加入 BOTW 1.6.0 / 1.9.0（Mac Apple Silicon M1+，macOS 26+，16GB 推荐）。
- BOTW 1.6.0 后续也支持 iPhone 14+ / iPad iOS/iPadOS 26（Mac 路线用完整 Xcode 签名），BOTW 1.9.0 仅 Mac。
- 支持 MetalFX 2K upscaling / frame interpolation；BOTW 1.9.0 在 M1 Pro 上加载存档、林克移动、Kakariko、Korok Forest 25 分钟运行有记录，暖缓存约 58–81 fps（`test-records.md` / `botw-v1.9.0-port.md`）。
- 已知 BOTW 问题包括：Bottomless Bog 水清透/发白（`#239` 修复）、Link 腿陷入地面（`#511` open）、Bloom 结构差异、写回等待卡顿等。

**与本地相同的路线**：ARM64 原生游戏代码 + 图形 API 翻译层（NVN→Metal），目标 GPU 是 Apple TBDR。MacNativeGames 的 TOTK 文档是当前公开资料中关于 **TBDR + G-buffer + depth classification + 自读G-buffer** 最直接的一手记录。

### 1.2 TOTK on Apple TBDR 命中的四类问题（与本地机理对应）

#### (1) D16 depth classification：clear 与 fragment 写的舍入差

- 技能效果将像素类别写入 D16 深度附件，再用 EQUAL 深度测试选颜色 pass。
- 实测 Apple GPU：load-clear 0.5 → 32767，fragment 写 0.5 → 32768；导致 Ultrahand/Recall 出现 64 像素分类 tile 彩色方块。
- 修复：D16 attachment/texture load-clear 选择最近 16-bit 值，落在截断与舍入两个 bin 的交集，给 1/4 单位余量。
- probe 覆盖 777 个值（含 256 个 skill class），修正前 292 mismatches，修正后 0。

**本地对应**：TOTK 的 `D16TIE`/`D16_NUDGE_UNITS=0.2` 是同一类问题的本地处理；BOTW 的 tag 公式 `(byte & mask)/255` 理论上精确落在 D16 格点，但若使用 load-clear/深度 bias/驱动舍入不同，仍应做“load-clear 值 vs fragment 写值”的 probe。

#### (2) early-fragment-tests / late-Z：Depth prepass + G-buffer EQUAL 的 1 ulp 差

- TOTK 很多表面：深度 prepass（alpha test，写 depth）→ G-buffer pass 只对 EQUAL 深度上色、不写 depth；材质 FS 还会写 per-tile 标志。
- Metal 中 fragment 写内存时默认深度测试在 shader 之后（late-Z），除非声明 `[[early_fragment_tests]]`；Apple GPU 上 late-Z 在轮廓线处看到与 prepass 相差 1 ulp 的深度，G-buffer 保留 clear 值，出现成排黑点。
- 游戏 NVN control section `+0x718` 是 early-fragment-tests flag；翻译为 SPIR-V `EarlyFragmentTests` / MSL `[[early_fragment_tests]]` 后修复；TOTK 1.4.3 的 13,645 个 FS 中 1,677 个置位，840 个“无 discard 但写内存”的 FS 中 775 个置位。
- 文档明确备注：**BOTW 的 shader control section 更短（非 0x880 字节），该 TOTK 补丁没有读取 BOTW**。

**本地对应**：本地 `vk_int.h:615`、`vk_shader.c:545` 已按 NVN `0x718` 注入 EarlyFragmentTests；但需确认 `vk_nvn_early_tests()` 对 BOTW 短 section 也有效，以及 `!alpha_func` 条件是否覆盖所有需要的材质。

#### (3) Decal 自读正在 blend 的 G-buffer：32×32 tile 方块

- TOTK 地面 decal / 地形材质在包含 albedo、normal、R32F 的同一 pass 内，采样这些附件的自身像素，按材质 id 混合后写回。
- Switch IMR 直接写显存，decal 能看到此前 decal；Apple GPU 把 pass 留在 tile memory，纹理采样读 system memory（pass 开始时内容，除非 tile 恰好提前 store），导致重叠 decal 逐 tile 叠加不一致（32×32 squares）。
- 修复：store-before-sample 验证原因；最终用 `[[color(n)]]` programmable blending 直接读当前 fragment 的 tile 值，对相邻 texel/gather/read/depth 输出回退旧路径；`probe-fbread` 49152 像素验证 1.0 vs 0。
- 文档还记录了 `att_unstored_read`：store-before-sample 可让第一个 decal 看到之前 draws，但多个重叠 decal 共享一次 store 仍会 tile 不一致；说明**只加一次性 store 不够，要每个自读 draw 前保证可见性**。

**本地对应**：BOTW 的地形 decal/材质同样在 G-buffer 里做手动 blend；本地已有 `FEEDBACK_SNAP`/`FEEDBACK_SPLIT` 机制但默认关闭；这是“块状/逐 tile 色差”的第二强候选。

#### (4) 未写 vertex output 默认值与体积光亮度

- Maxwell 上 FS 读 VS 未写输出默认 `(0,0,0,1)`；SPIRV-Cross 初始化为 0。
- 另一个 native port 的 title background 平均亮度变化 61.2 → 57.0，来自 **volumetric light pass 把未写出的 `w` 乘进 shadow matrix 的 translation column**，`w=0` 时 translation 丢失。
- 修正为 VS 输出默认 `(0,0,0,1)`。

**本地对应**：非 TBDR，但直接关系“体积光/雾导致整体亮度变化”，应审计 BOTW 雾/体积光 VS 的未写 varying。

### 1.3 BOTW on Mac：Bottomless Bog 水清透/发白（最接近的“水异常”案例）

`docs/botw-v1.9.0-port.md`（L366–390）：

- 现象：Bottomless Bog 的水面呈 clear/milky，地面透出来，像没有水；
- 根因不是 water shader compare，而是游戏在 GPU 渲染 **1×1 目标**，CPU 直接读其内存且没有 invalidate；
- 移植层只在 invalidate 时把 GPU 渲染写回内存，CPU 读到 stale bytes → “水面颜色块保持 0”，同时 Link idle foot placement 也读这个目标，导致腿陷入地面；
- 修复 `#239`：微小 GPU target 在其提交完成时复制回内存；修复后 Bog 水变 dark and opaque，腿在 42/60/90 秒测试中直立；旧分支 `TOTK_WB_EAGER=1x1` 也修复水；
- `#239` 合并为 `eda6340`；Link 腿问题后续由 `#511` 继续处理（`#239` 只稳定修复水）。

**与本地的关系：**

- 这是“水异常”的直接同类：**水材质/水下参数/颜色可能来自 GPU→CPU 小目标回读**；如果 CPU 读得太早或内存没失效，会得到 0 或旧值，表现为水透明/黑/白。
- 本地 `vk_res.c` 有复杂的 settled write-back 系统（`TOTK_VK_WRITEBACK`、`invalidate`、`TOTK_VK_SETTLEDWB` 等），不是空白实现；但需要确认 BOTW 水相关 1×1/小目标是否走“提交完成即回写”的路径，而不是等 invalidate。
- **注意**：MacNativeGames 的 BOTW 在 Mac 上并没有报告“雾块状 + 场景过亮”的组合；这说明水异常可以是独立回读 bug，也可能是更大 G-buffer 问题的下游表现，二者要分开验证。

### 1.4 BOTW on Mac 的 Bloom 结构差异（与亮度有关）

`botw-v1.9.0-port.md`（L226–227）：

- `DM_NVN_BLOOM_Q` 依赖 4 个 TOTK FS key；BOTW 1.9.0 单帧 pass dump 中没有这 4 个 key；
- BOTW 先把 1600×900 场景 copy 到 640×360，bright pass 写 320×180，然后 mip chain 降到 20×11 再升回 320×180，composite 直接读该级；
- TOTK 的省 pass 优化对 BOTW 不适用。

**含义**：不要把 TOTK 的 bloom/pass 优化直接套到 BOTW；过亮问题若只在某个后处理开关打开后出现，要按 BOTW 自己的 mip 链核对。

### 1.5 Mac / iOS 上有无与本地相同的三症状？

截至检索日（2026-12-19），公开的 MacNativeGames 文档（BOTW 1.9.0、how-it-works、writeback-waits、test-records、shader-variants、v1.4.3-port）中：

- **没有**“雾块状闪烁 + 水黑 + 场景过亮/满屏雾”的完整报告；
- 有：水清透/发白（1×1 回读 stale）、Link 腿陷地、TOTK 的 D16 彩色方块、early-Z 黑点、decal 32×32 方块、体积光未写 varying 亮度差；
- Mac 的 BOTW 1.9.0 整体能正常游玩（M1 Pro 约 59–80 fps，含水面/存档/长跑测试），说明这套链路在 Apple TBDR 上通过正确的翻译层是可工作的。

## 二、BOTWRecompAndroid：Adreno / Mali 上的 BOTW（NVN→Vulkan）

### 2.1 项目概况

- 仓库：https://github.com/mamcjr/BOTWRecompAndroid
- 原生 ARM64 重编译（Recompiled Mode）+ 实验 Native Mode；NVN→Vulkan 翻译；主线测试机 POCO F7 Ultra（Adreno 830）+ Mesa Turnip，另测 Adreno 7xx/6xx、Mali、Xclipse 等。
- 已支持 BOTW 1.0.0 / 1.6.0 / 1.8.2 / 1.9.0。
- 关键文档（本地副本在 `work/botwandroid-docs/`）：
  - `docs/BOTW-PORT.md`：https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/BOTW-PORT.md
  - `docs/ANALISE-DRIVER-PADRAO-2026-10-21.md`：https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/ANALISE-DRIVER-PADRAO-2026-10-21.md
  - `docs/MALI-TILE-SPLIT.md`：https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/MALI-TILE-SPLIT.md

### 2.2 与本地最直接对应的案例：重复 MRT 槽导致“只剩雾/剪影”

`ANALISE-DRIVER-PADRAO-2026-10-21.md` 记录（2026-10-21）：

- Qualcomm 原厂驱动下，BOTW G-buffer 把**同一图像绑到 albedo 的 slot 1+2、normal 的 slot 3+4**；游戏只写每对一个槽（channel mask `f0f0f0ff`）；
- TBDR 每个槽在 tile memory 各有一份副本，pass 结束两份都写回；Qualcomm 驱动把被 mask 的旧副本最后写回，**擦掉 albedo**；
- 结果：**Link 成为剪影、场景只剩 neblina（雾）**；在 Turnip 上只是碰巧写回顺序正确；
- 修复（`exec.c` `begin_pass`）：同一 view 出现在多个槽时，只保留 channel mask 实际写的槽，其余 `VK_NULL_HANDLE` + pipeline 格式 `UNDEFINED`；若同 pass 后续 draw 写被关掉的槽，重启 pass（`pass_dup_null`）；
- 验证：Qualcomm 驱动下 Grande Plateau 恢复 albedo/光照/Link 正常；Turnip 不变。

**这是外部资料中与本地 G-buffer 形状和“只剩雾”现象最接近的确定性证据**：不是 BOTW 雾逻辑本身错，而是 G-buffer 的 albedo/normal 被重复槽写回破坏，延迟光照/雾失去材质输入。也说明为什么在 IMR（Switch）和某些驱动/Turnip 上看起来正常，在另一块 TBDR 芯片（Qualcomm）上必现。

### 2.3 反馈自读与 GMEM 行为

`BOTW-PORT.md`：

- 游戏会把同一纹理绑定到两个目标槽，并在 texture barrier 后读已写目标；分布在 decal、light、terrain passes，约 15 次 feedback 拷贝/帧；
- 运行时最初每次反馈做快照拷贝（0.1–0.2 ms/次）；如果直接读已绑定目标，Turnip 会退出 tile（GMEM）渲染变慢；
- 后续优化：只读且当前/之前 draw 未写该附件的 draw 直接采样，反馈拷贝降到 ~11 次/帧；
- 2026-10-31：Adreno 750 + Turnip 在 `inplace_reads` 打开时出现**地形斜条纹**（草地/岩石交替），原因是地形 decals 读写 G-buffer 目标；Adreno 830 未复现；修复为 `inplace_reads` 和 LRZ 只对 8xx 默认开启（#129）。
- 2026-10-31 还记录 `LARECOMP_NO_UNORM_ROUND`：材质 pass 从缩放目标读 ID，`trunc(x*255)` 得到 6 而不是 7，光照 pass 跳过；修复 UNORM8→int round 或采样 texel 中心（#112）。
- 顶点坐标 1/256 对齐（#21 地形裂缝）与 `textureGather` 1/256+1/1024 对齐（草地成排暗点）已在 02 文档列出。

### 2.4 其他 TBDR/Mali 记录

- `MALI-TILE-SPLIT.md`：Mali 驱动下，多颜色附件（≥3）+ 深度的长 render pass 按 3 ms/6 ms 分块提交；这说明 tile 切分/提交边界在 Mali 上是运行时调度的一部分，调试块状问题要考虑 pass 被分段。
- `BOTW-PORT.md` 2026-10-31：Adreno 750 + Turnip 的 `inplace_reads` 回归只在 7xx 出现，830 不复现 → **同一 TBDR 架构不同代际的 GMEM 容量/驱动行为不同，A/B 结果不能只看一台设备**。
- `BOTW-PORT.md` 2026-10-31：Adreno 750 的 G-buffer 6 个 1600×900 附件（RGBA16F/R16F）超过 GMEM 时会走 sysmem；实测 Turnip 自动模式 27 ms 优于强制 gmem 41.6 ms、sysmem 32.5 ms；说明 6-target G-buffer 在不同设备上走 binned 还是 direct 会变化。
- `BOTW-PORT.md` 2026-10-27：`LARECOMP_CB_WINDOW` 导致“水变白、地形窗帘、远处物体尖刺”，原因是 CPU 已写下一帧 constant buffer 而 GPU 还在读当前帧（sync lag 下 CPU 领先一帧）→ **跨帧资源竞争也可以表现为水色/地形异常**，不一定是 TBDR tile 问题。
- `BOTW-PORT.md` 0.2.x 记录：白水（white ponds）与写回槽满时丢弃 write-back 有关，改为等待 GPU 后恢复；与 MacNativeGames `#239` 的“小目标回读”属同一类回读/写回问题。

### 2.5 BOTWRecompAndroid 已知问题中与本地症状相关的条目

最新公开文档（2026-12 版本 0.4.x/0.8.x）仍有：

- 部分 Adreno/Mali 机型在特定场景下的黑草、远处树黑、草密度/可见性、地形 tile 边界等图形小问题；
- 一些 `pass_dup_null`/`inplace_reads`/`feedback` 修复都带机型限制（Adreno 8xx vs 7xx vs Mali）；
- 说明：**“同一个 TBDR 修复在每块 GPU 上表现不同”是常态**，本地在 HarmonyOS 目标机上必须用该机 driver 的实测为准，不能直接拿 Adreno 830 的结论外推。

## 三、“本地症状”与外部案例的对照表

| 本地观测 | 最接近的外部案例 | 相同点 | 不同点 | 外部修复 |
|---|---|---|---|---|
| 雾块状闪烁/逐 tile 时有时无 | BOTWRecompAndroid 重复 MRT；Apple TOTK D16 方块；Apple TOTK decal 32×32 方块 | tile 对齐、逐帧/逐启动变化；由 TBDR tile memory/writeback 语义导致 | 外部没有“雾层本身块状”的直接报告；BOTWRecomp 是 G-buffer 整块擦除后只剩雾，本地是雾层数据块状 | pass_dup_null；D16 load-clear 舍入；decal 快照/可编程混合 |
| 水黑 / 水不透明 / 水透明 | MacNativeGames BOTW Bottomless Bog 水 clear/milky；BOTWRecompAndroid white ponds | 都与 GPU→CPU 1×1 回读/写回 stale 有关；也都会因前级 G-buffer/HDR 错而变黑/透明 | 外部是“发白/透明”，本地是“黑/石板不显示”；本地还叠加雾异常 | #239 小目标提交完成即回写；BOTWRecomp 等待 GPU write-back |
| 场景整体过亮 | MacNativeGames 未写 VS 输出导致 volumetric light 亮度变化（61.2→57.0）；FOG_ALWAYS 类开关导致重复雾写入（本地实验） | 体积光/雾散射对亮度直接放大；HDR/bloom 会放大误差 | 外部是轻微亮度差，不是满屏过亮；本地过亮更像雾层/延迟光照数据被重复或错误覆盖 | 修正 VS 未写输出默认值；恢复原 pass/compare，不要 FOG_ALWAYS |
| 林克发黑/剪影 | BOTWRecompAndroid Adreno 830 重复 MRT：Link 剪影、场景只剩雾 | 描述几乎逐字一致 | 本地是在雾/水多轮实验中出现过，外部是 G-buffer 槽写回覆盖 | pass_dup_null |
| 满屏雾 / 全黑 | 无外部直接案例；本地由 FOG_ALWAYS 强制绕过 Tag/EQUAL 导致 | 与“雾不是对全屏生效”的 class 机制一致 | 外部正确版本没有对全屏雾的 hack | 关闭 FOG_ALWAYS，恢复 Tag/EQUAL 原始链路 |

## 四、结论

1. **Mac/iOS 上没有完全相同三症状报告**，但不能据此排除 TBDR 语义问题：MacNativeGames 的 TOTK 文档已经展示了 4 类同源问题（D16、early-Z、decal 自读、未写 VS 输出），并且 BOTW 的 early-fragment-tests 补丁明确“没读 BOTW 的短 control section”，提示 BOTW 在 Apple TBDR 上仍有潜在同类隐患。
2. **BOTWRecompAndroid 是最接近的正面证据**：同一 BOTW G-buffer 形状（albedo/normal 重复槽）在 Adreno 830 上导致“场景只剩雾/林克剪影”，用 `pass_dup_null` 修复；这条证据的强度高于任何猜测性解释，应该作为本地第一优先级验证项。
3. **水黑不一定与雾同根**：MacNativeGames 和 BOTWRecompAndroid 都独立出现过 1×1/小目标 GPU→CPU 回读 stale 导致的“水清透/白/腿陷地”；本地在雾恢复后仍“水黑”时，应并行查水材质加载器与 1×1 回读，而不是继续调雾 compare。
4. **外部移植的修复都遵循同一原则**：不改原游戏的 class/tag/光照公式，而是在翻译层补齐 IMR→TBDR 的语义（重复槽、自读快照、early tests、D16 舍入、坐标/UNORM 精度、小目标回写）。这与“最开始的链路是对的，问题主要是 TBDR 差异”一致。

（原始记录与行号见 05 文档。）