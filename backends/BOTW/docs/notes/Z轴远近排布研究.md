# Z 轴（远近距离排布）专题研究

> 目标：把 BOTW 鸿蒙移植中「远近是怎么排布的、深度怎么参与渲染、当前渲染错误（远景色块）与 Z 轴的关系」讲清楚。
> 分析日期：2026-12-07
> 配套：`vk_draw.c-深度解析.md`（主渲染文件）、`BOTW后端总览.md`、`../色块问题研究总结.md`

---

## 0. 先澄清「Z 轴」在这个项目里的三重含义

用户说的「Z 轴 / 远近距离排布」，在代码里对应三个不同层面，排查时不能混：

| 层面 | 是什么 | 代码落点 |
|---|---|---|
| **A. 深度缓冲语义** | 深度值怎么表示「远近」、near/far、比较函数、坐标转换 | `hle_nvn.c:221`（BOTW 深度模式）、`vk_fmt.c:181`（`vk_compare`）、`vk_draw.c` `dynamic_state()` |
| **B. 深度剔除 / 层级-Z** | 远处像素在 fragment 前被剔除（early-Z / LRZ），pass 切分与深度写 | `vk_draw.c` `split_depth_*`（1858–1894）、LRZ 拒绝（6765–6775） |
| **C. 按距离着色的效果链** | 雾 / 大气 / 散射：用深度决定「远处画多少雾」，是**当前渲染错误的直接现场** | `vk_draw.c` 散射层诊断（L130、feedback、scatter chain） |

**当前渲染错误（远景矩形色块）主要出在 C 层，但机制根因是 B/A 层的 Vulkan 语义与 NVN 不同**（feedback loop + tiler）。下面逐层展开。

---

## 1. A 层：深度的语义基础

### 1.1 BOTW 特有的深度模式（GL 约定）

- NVN 的 `NVN_DEPTH_MODE_NEAR_IS_MINUS_W`（枚举 0，GL 约定，近平面 = -w）是默认值。
- **TOTK 显式**调用 `nvnDeviceSetDepthMode` 设为近=0；**BOTW 从不调用**，于是 `hle_nvn.c:221` 为 BOTW 专门把 `g_depth_near_minus_w` 默认设为 1：
  ```c
  #ifdef GAME_BOTW
  static _Atomic int g_depth_near_minus_w = 1;
  #else
  static _Atomic int g_depth_near_minus_w;
  #endif
  ```
- 翻译成 Vulkan 时：顶点着色器做 `z=(z+w)/2`，把 near=-w 映射到 0..1（见 `vk_draw.c` 文件头约定）。
- 坑：BOTW 的全屏拷贝到 swapchain 用 clip z = -1（近平面），若按 0..w 约定会被裁掉 → 窗口洋红。这是 BOTW 必须保留该模式的原因。

### 1.2 比较函数映射
`vk_fmt.c:181`：`vk_compare(f) = (f in 1..8) ? f-1 : ALWAYS`。NVN 深度函数 1..8 线性映射到 Vulkan 0..7。散射层用的 `GREATER`（`df=4`）即 `VK_COMPARE_OP_GREATER`——**用「大于重建深度」来剔除近处、只给远处画散射**。

### 1.3 深度范围与 viewport
`vk_draw.c` `dynamic_state()`（6164 行）：
```c
D.vp = (VkViewport){vx, vy + vh, vw, -vh, S.dr[0], S.dr[1]};   // minDepth=S.dr[0], maxDepth=S.dr[1]
if (D.vp.minDepth < 0) D.vp.minDepth = 0; if (D.vp.maxDepth > 1) D.vp.maxDepth = 1;
```
`S.dr[0..1]` 来自 `nvnCommandBufferSetDepthRange`（`vk_draw_exec` 7757 行）。非 [0,1] 的 depth range 会让帧生成提取拒绝该 pass（`FGX.pass.camera_check="unsupported-depth-range"`，2986 行）。

### 1.4 D16 深度平局（d16tie）
`vk_draw.c` 638–645 行：DEPTH16 EQUAL 类标记落在 `v*65535 = x.5` 的平局上，清屏值加 `0.2/65535`，同时 polygon offset 也加 `D16_NUDGE_UNITS`，保持光栅与 fragment 写入一致（不完整修正曾弄坏衣服）。默认开。

---

## 2. B 层：深度剔除 / LRZ / pass 切分

### 2.1 为什么 BOTW 有大量 pass 结束
其他 agent 的 dump 日志给出因果：`pass ends per frame (197.1): texture-barrier 140.9 ...` —— 游戏自己在地形每个 draw 前调 texture barrier，引擎用「结束 render pass」实现 NVN 的内存顺序。材质着色器写 per-tile class flag，光照趟读它（`vk_draw.c:970` 与 `6785–6789` 注释：material shaders store per-tile flags that the lighting quads read）。

### 2.2 按 draw 数切分（chunk / split）
- `TOTK_VK_CHUNK_DRAWS`：先按 draw 数把超长提交切开（1757 行 `vk_frame_chunk_limit`）。
- `TOTK_VK_SPLIT_PASS_DRAWS`（1757–1918）：在 pass 开启处把一个长 pass 拆成多个 part。注释指出「雾块原本是二值的：有没有 part 边界」，所以切分边界会影响色块表现（1768 行）。

### 2.3 深度 epoch 与 LRZ 保护（核心）
`g_split_depth[64]`（1858–1894）以 VkImage 为身份跟踪深度附件的「epoch」：
```c
struct { VkImage image; uint64_t game, seal; } g_split_depth[64];
```
- 切分且跨提交 seal 且 `loadOp==LOAD` 且深度格式 touchable（samples==1，D16/D32/D24 等）时，在新 primary 的 LOAD 前做一次 **depth copy round-trip**（image→buffer→image，比特保真），修复被 transfer 写失效的 LRZ。
- `TOTK_VK_SPLIT_LRZ_SAFE`（默认 1）：某些条件下直接拒绝切分（6765–6775 的 `g_split_lrz_refused++`）以保 LRZ 正确。
- 意义：LRZ 是 early-Z 的层级加速，决定「远处 fragment 是否在着色前被剔除」——正是远近排布的性能与正确性所在。若深度写/读不同步，本该被剔除的远景会进入散射比较。

### 2.4 深度的 store/load 优化风险
- `store_read_mask()`（1662）：bit 8=depth、bit 9=stencil；`load_coverage_mask()`（1946）判断后续是否采样，决定 storeOp 能否跳过。
- 风险：若跳过本该保留的 depth store，下游深度重建（fs `1b7a33a8`）读到未定义内容 → 雾/遮挡错乱。这与「dump 干净但屏幕有块」的矛盾直接相关（dump 抓 guest 内存，VkImage GPU 内容私有）。

---

## 3. C 层：按距离着色的效果链（当前渲染错误现场）

### 3.1 已摸清的合成链（来自其他 agent 的 dump 与逐层停渲染实验）

```
p0084  130 层 fs 086b379c   天空 mask：天空=1 / 地面=0 的二值轮廓 → R32F 512×288
p0121  129 层 fs 1b7a33a8   全屏深度重建：写同地址(D32)，func≈ALWAYS，深度测试 GREATER 剔除
p0136–p0140  散射绘制：GREATER 深度测试（用重建深度剔除近处）→ 散射颜色 B10G11R11
p0144+  mip 链 512×288→16×9（33 趟原地 blur，fs 14af5a4f，每趟采样自己写的 ser 100326）
p0168  合成 1280×720
p0183  最终 1920×1080
```

> 「130 层」「129 层」是**本会话内 fragment shader 首次出现的顺序编号**（`vk_draw.c` layer cycle，2143+），不是结构性层级。130 = `086b379c`，129 = `1b7a33a8`。

### 3.2 深度在其中的作用（远近排布的实现）
- **深度重建**（fs `1b7a33a8`）：把主场景深度重建到一张全屏 RT，供散射层做 GREATER 测试——「近处（深度小）的不画雾，远处才画」。
- **天空 mask**（fs `086b379c`）：二值区分天空/地面，用于决定雾/散射在哪类像素上生效。实测输出干净（天空=1.002/地面=0.0，边缘平滑），排除「mask 层画错」。
- **散射 blur 链**（fs `14af5a4f`）：33 趟原地 blur，每趟采样自己正写的附件（Vulkan feedback loop）。

### 3.3 色块的机制结论（Z 轴链条上的断点）

**最硬的事实**（`vk_draw.c:1425` 层作者注释原文）：
> 采样自身附件的 draw 读 Vulkan 未定义的 feedback loop；在 tiler 上这些读从 tile memory 解析 → 整块 tile 输出成上一趟或半成品画面——**the fog blocks**。

- Switch 的 Maxwell 是 immediate 模式，读写都走内存，原地 blur 天然正确；Maleoon 是 tiler，单 draw 读写同一附件时 tile 按「上一趟内容 / 半成品」解析 → 矩形色块。
- **每帧随机**：哪些 tile 解析成半成品取决于时序；静止帧内容恒定所以块可见，运动帧被大面积刷新掩盖。
- **与用户观察吻合**：静止多、运动少、旋转（强制重绘/队列排空）无块；越近越淡（近处雾权重小、被近景正确遮挡）。
- DeepSeek 逐层停渲染：停 130 层（fs `086b379c`）色块消失但雾错乱 → 130 层因果实锤，且它同时承担雾的正确性。

### 3.4 已排除的 Z 轴相关假设（避免重复劳动）

| 假设 | 结论 | 证据 |
|---|---|---|
| 130 层 mask 输出数据错 | 否 | dump 数值 + 灰度图目视，二值轮廓干净 |
| 场景深度数据错 | 否 | 深度重建 100% 落在场景深度 2×2 块 [min,max] 内 |
| guest 数据链错 | 否 | mask / 深度 / 场景颜色 dump 均干净 |
| 动态分辨率（DRS）切换 | 否 | 锁 1280×720 后色块依旧 |
| VS 屏障缺口 | 否 | 默认走 full barrier（`TOTK_VK_PASS_BARRIER` 相关） |
| 跨 VkImage 别名 | 否 | 全 pass alias probe 0 SEPARATE |
| compute dispatch 屏障 | 否 | 排除 |
| Maleoon 动态渲染驱动缺陷（经典 RenderPass 可解） | 否 | 移植 `vk_rpcompat.c` 走经典 VkRenderPass，日志确认生效，用户确认色块无区别 |
| SYNC_LAG 双帧在途竞态 | 否（已撤回） | 日志 7800+ 帧无帧结束组命中、[sync-lag] 计数器全 0、pressure fallback 0 |
| FEEDBACK_SNAP 快照 | 部分缓解但不可用 | 色块变淡但仍在（每帧仅 0.3 次复制 vs 理论 33 次，命中率 ~1%），且破坏远景 |

**仍然成立的硬事实**：屏幕有块；130 层因果；反馈环机制；静止随机、旋转无块、越近越淡。

---

## 4. 当前渲染错误与 Z 轴的关系 —— 结论

1. **色块不是「远近距离排布算错了」**（深度数据、mask、重建都验证正确），而是**渲染附件读写的 Vulkan 语义问题**恰好发生在按距离着色的散射层上。
2. Z 轴真正相关的是：散射层用 **GREATER 深度测试**决定「远处才画雾」，而其 blur 链原地读写同一附件 → tiler 上 tile 解析错误 → 该画雾的地方露出远景本体 = 矩形块。
3. 深度剔除（LRZ / early-Z）与 store/load 优化是**次生风险点**：若它们让本该剔除的远景 fragment 进入散射比较，或让深度重建读到未定义值，会放大/变异症状；但尚无证据是主因。
4. **下一步最有价值的 Z 轴实验**（其他 agent 已列，未执行）：
   - 抓一帧用户确认有色块的帧，把色块区域像素与全部 dump 附件做匹配，直接定位「泄漏进屏幕的是哪个缓冲」；
   - `TOTK_VK_FEEDBACK_NARROW=1` / `TOTK_VK_FEEDBACK_CUT=1` 的 A/B（注意 NARROW 曾卡加载，需谨慎）；
   - 复核 passdump PNG 尺寸（768×216 vs 1280×720），保证基准可信。

---

## 5. 关键代码索引（Z 轴专题速查）

| 主题 | 文件:行 | 说明 |
|---|---|---|
| BOTW 深度模式 | `hle_nvn.c:217–226` | `g_depth_near_minus_w=1`，`nvnDeviceSetDepthMode` 日志 |
| 深度比较映射 | `vk_fmt.c:181` | NVN 1..8 → Vulkan 0..7 |
| viewport 深度 | `vk_draw.c:6164` | `D.vp` 的 min/max depth = `S.dr[0/1]`，钳制 [0,1] |
| D16 nudge | `vk_draw.c:638–645` | `d16_clear()` + `D16_NUDGE_UNITS` |
| 反馈环/fog blocks 注释 | `vk_draw.c:1425–1434` | 色块机制的权威说明 |
| VS 屏障与 fog blocks | `vk_draw.c:1406` | narrow end 不排序 VS → per-tile fog blocks |
| L130 诊断 | `vk_draw.c:6009–6033` | mask/深度重建的 pass 与采样打印 |
| 深度 epoch / split | `vk_draw.c:1858–1918` | `g_split_depth`、depth copy round-trip |
| LRZ 拒绝 | `vk_draw.c:6765–6775` | `g_split_lrz_refused` |
| 层循环（层号来源） | `vk_draw.c:2143–2160` | 130 层 = fs `086b379c` |
| per-tile class flag | `vk_draw.c:970, 6785–6789` | texture barrier 的成因：材质写 tile flag、光照读 |
| pass dump 索引 | `vk_draw.c:490, 7813+` | `index.txt` 每 pass 一行 |
| 自动 dump 散射帧 | `vk_draw.c:7847–7870` | `TOTK_VK_PD_FRAME=auto` |
