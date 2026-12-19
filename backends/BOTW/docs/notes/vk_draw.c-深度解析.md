# `vk_draw.c` 深度解析

> 文件：`nxnative/NX2Harmony/backends/BOTW/native-harmonyos/overlay/android/gfx/vk_draw.c`
> 规模：12,287 行 / 833 KB（BOTW 后端中最大的 C 文件，也是整个渲染栈的核心）
> 分析日期：2026-12-07
> 配套文档：`BOTW后端总览.md`（后端全局）、`Z轴远近排布研究.md`（Z 轴专题）、`../色块问题研究总结.md`（其他 agent 的排查记录）

---

## 0. 这份文件是什么

一句话：**它是把游戏的 NVN 图形调用实时翻译成 Vulkan 指令的「飞行记录仪 + 执行器」**。

- 上游：`totk-android`（AurelioB，MIT）的 `android/gfx/vk_draw.c`，BOTW 后端通过 `native-harmonyos/overlay/` 整文件覆盖，加上鸿蒙专属改动（标记 `totk-ohos`，编译宏 `TOTK_OHOS`）。
- 职责（文件头自述）：绑定的 NVN 状态、render pass（用动态渲染 `vkCmdBeginRendering` 表达）、graphics pipeline、descriptor set、draw、compute dispatch、纹理拷贝与清除、呈现（present）。
- 对照物：Metal 版的 `nvn_mtl.m` 的 `state_op / draw_inner / encode_args / pso_desc / copy_* / clear_tex / dispatch`；规则相同，但很多 Metal 专属优化（tile memory、pass 合并、外推）没有搬过来。
- **一个关键的坐标约定**（文件头第 7–10 行，也是 Z 轴的起点）：
  > clip depth 0..1（`NEAR_IS_MINUS_W` 在顶点着色器里转换）、framebuffer 原点左上、clip-space y 朝上。
  > Vulkan 的 clip y 朝下，所以 viewport 用负高度翻转，让每个像素落在 Metal 放它的位置。

整个文件是**单线程 recording 线程**执行为主（walking thread），部分统计/锁由其他线程读。`vk_state S` 是全局的「当前 NVN 状态镜像」。

---

## 1. 文件结构分区（按行号索引）

| 行号区间 | 板块 | 作用 |
|---|---|---|
| 1–76 | 头注释 / 全局 | 坐标约定、include、`vk_state S`、`g_stat_*` 计数器 |
| 77–123 | 状态与 PSO 生命周期 | `state_reset()`、`pso_life_*`（管线老化/缓存） |
| 124–317 | 归一化 GPU 计数 / 呈现报告 | `vk_native_gpu_*`、`pp_report()`、`pp_present()` |
| 318–635 | **Pass dump（文件转储）** | `pd_note/pd_copy/pd_pass_end/pd_draw/pd_present`：把 pass 附件、命令索引写到磁盘 |
| 635–938 | **Pass probe（探针）** | `probe_init/probe_pass/probe_stats/depth_stats/probe_report`：统计 pass 采样与深度值，定位脏数据 |
| 938–991 | Overlay 测试场景 / pass 合并开关 | `overlay_scene_draw()`、`pass_merge_on()` |
| 991–1118 | **Pass 合并 + 反馈环判定** | `pass_merge_draw_hazard()`、`feedback_overlap/feedback_draw_usage/feedback_narrow_barrier()` |
| 1118–1204 | 深度计数 zdc | `zdc_begin/zdc_end/zdc_report`、`vk_pass_end_report` |
| 1204–1457 | **屏障（barrier）系统** | narrow/full/dedup、VS hint、begin/end barrier、feedback SNAP |
| 1457–1616 | 屏障构建与 `end_rendering_inner` | `pass_barrier_draw()`、结束 pass 时的完整收尾 |
| 1616–1757 | 纹理读取、store mask、clear 优化 | `vk_draw_texture_read()`、`store_read_mask()` |
| 1757–1918 | **分块（chunk）+ 深度 epoch 切分** | `chunk_limit_now()`、`split_depth_*`、`split_pass_draws()`、LRZ 保护 |
| 1918–2060 | feedback cut / load coverage | `feedback_cut_refresh()`、`load_coverage_mask()` |
| 2060–2242 | **软冻结 / skipfs / 层循环（诊断）** | `freeze_*`、`skipfs_*`、`cyc_*`、`lay_frame()` |
| 2242–2578 | **`begin_rendering_inner`（pass 开启）** | 选附件、loadOp/storeOp、native region、DSA 管线 |
| 2578–2860 | 帧生成（FG）提取 | `fg_extract_*`：为插帧提取场景/深度依赖 |
| 2860–3690 | FG 测试夹具（writer/uncertified 等） | 一堆带固定 key 的合成 draw，用于验证 FG 依赖逻辑 |
| 3690–4398 | FG 呈现与生命周期 | `vk_fg_extract_present()`、`vk_fg_present_begin/end()` |
| 4398–5073 | 管线统计 / 线程优先级 / 开关初始化 | `vk_pipe_boost_*`、`vk_draw_switches_init()`（读取所有 env） |
| 5073–6158 | 管线预测、bench、touch/prepare | `vk_pipeline_prewarm()`、`vk_draw_test_*` |
| 6158–6377 | **`dynamic_state()` / `draw_touch()`** | 每个 draw 的动态状态（viewport、scissor、深度） |
| 6377–7104 | **`draw_inner()`（draw 主函数）** | descriptor 绑定、descriptor set、最终 `vkCmdDraw*` |
| 7104–7796 | clear region、`vk_draw_exec()` | 各种 NVN 操作的分派入口 |
| 7796–8120 | PNG pass dump（`pd2_*`） | 采样输入落地为 PNG，配合 `TOTK_VK_PD_FRAME` |
| 8120–10227 | 呈现（present）路径 | `vk_present_*`：CPU 拷贝、`TOTK_OHOS_PRESENT_DRAIN` |
| 10227–11245 | 窗口变换/尺寸、`vk_flicker_report()` | 诊断闪烁报告 |
| 11245–12287 | FG slot 边界、pass-summary | 帧生成槽位、`[split-pass]` 统计 |

---

## 2. 核心数据结构

### 2.1 `vk_state S`（全局状态镜像，`vk_int.h`）
记录当前绑定的 NVN 状态，draw 时用它生成 Vulkan 动态状态与管线 key。与 Z 轴相关的字段：

| 字段 | 含义 |
|---|---|
| `S.ds` (`ds_st`) | depth/stencil 状态：`dt`（测试使能）、`dw`（写使能）、`df`（深度函数，NVN 枚举）、`st`（模板使能）等 |
| `S.dr[0..1]` | depth range（近/远平面映射，`nvnCommandBufferSetDepthRange`） |
| `S.vp[0]` | viewport `x,y,w,h`（`dynamic_state` 里转成负高度 VkViewport） |
| `S.has_sc` / `S.sc` | scissor 矩形 |
| `S.rt.depth` / `R.dtex` / `R.dfmt` | 当前 pass 的深度附件（tex / VkFormat） |
| `S.poly.offset_en` / `S.po` | polygon offset（深度 bias） |
| `S.color.blend_en` / `S.chmask` | 混合与颜色掩码 |

### 2.2 `ds_st` 与深度比较的映射
`state_reset()` 默认：`S.ds = {0, 1, NVN_DEPTH_FUNC_LESS, ...}`（测试关、写开、函数 LESS）。

`vk_fmt.c:181` 的关键映射：
```c
VkCompareOp vk_compare(int f) {
    return f >= 1 && f <= 8 ? (VkCompareOp)(f - 1) : VK_COMPARE_OP_ALWAYS;
}
```
即 NVN 深度函数枚举 `1..8` 直接线性映射到 Vulkan `0..7`（NEVER/LESS/EQUAL/.../GREATER/...）。**这是 Z 轴比较语义的落点**：游戏说 GREATER（`NVN_DEPTH_FUNC_GREATER = 4`）→ Vulkan `VK_COMPARE_OP_GREATER`。

### 2.3 与 pass 相关的局部结构（记录线程）
- `R`：`R.w/h`（尺寸）、`R.ncolor`、`R.ctex[8]`、`R.dtex/dfmt`、`R.clear_c/clear_d/clear_s`、`R.open`（pass 是否开启）、`R.split_draws`、`R.native`。
- `PL`：pso_life 的 pass 层状态。
- `probe_frame`（635 行附近）：pass probe 的一帧数据，含 `dt/dw/df`（最后一条 draw 的深度状态）、采样输入 `in[16]`、写入来源等。

---

## 3. 一帧的渲染流程（主链路）

```
NVN 命令流（记录线程 replay）
   │
   ├─ vk_draw_exec(op, a)            ← 7599 行，所有 NVN 操作的分派入口
   │    ├─ OP_VIEWPORTS / OP_DEPTH_RANGE / OP_BIND_STATE / OP_SCISSOR ...  → 更新 S
   │    ├─ OP_SET_RT / OP_CLEAR_*    → clear_tex_region / begin_rendering 的 loadOp
   │    ├─ OP_DRAW / OP_DRAW_INDEXED → draw()
   │    └─ OP_DISPATCH              → compute
   │
   ├─ draw() → draw_inner()          ← 6846 行
   │    1. 跳过判定（freeze / render_disabled / cull both / 无 program）
   │    2. 解析 shader（vk_prog_resolve）→ sh[6]（VS/FS/GS...）
   │    3. 诊断钩子：skipfs / 层循环 / alias_probe
   │    4. pass 合并 hazard 判定（pass_merge_draw_hazard）
   │    5. 若 R.open 且有 pending clear / feedback 风险 → 先结束 pass
   │    6. begin_rendering()（若 pass 未开）→ 选附件、load/storeOp
   │    7. descriptor 绑定（record_stage_impl）→ 采样纹理视图解析
   │    8. dynamic_state(cb, prim)          ← 6158 行，写 viewport/深度/混合等
   │    9. vkCmdDraw* / vkCmdDrawIndexed*
   │
   ├─ end_rendering_inner(reason)    ← 1524 行
   │    - pass end barrier（narrow/full）、feedback 拆 pass、
   │    - store skip、PSO life 记账、pass dump 落地
   │
   └─ present()                      ← 8120+ 行
        - vkDeviceWaitIdle（PRESENT_DRAIN=1 时）
        - CPU 拷贝到鸿蒙缓冲
        - present 报告 / flicker_check / pass dump 收尾
```

---

## 4. Z 轴（远近距离排布）相关实现 —— 本文件的核心关注点

BOTW 的「远景雾/散射」链路完全由本文件驱动。下面按因果链梳理所有 Z 轴相关代码。

### 4.1 深度的语义基础（坐标与比较）

1. **深度范围约定**：BOTW 从不调用 `nvnDeviceSetDepthMode`，故 `hle_nvn.c:221` 的 `g_depth_near_minus_w` 默认 = 1（GL 的 `NEAR_IS_MINUS_W`，近平面 = -w）。翻译后的顶点着色器做 `z=(z+w)/2`，把 near=-w 映射到 Vulkan 的 0..1。TOTK 会显式设置成近=0，BOTW 不会——这是两者最容易踩坑的差异之一（游戏里全屏拷贝到 swapchain 时 clip z = -1，0..w 约定会把它裁掉，导致窗口洋红）。
2. **viewport 深度钳制**：`dynamic_state()` 第 6164 行：
   ```c
   D.vp = (VkViewport){vx, vy + vh, vw, -vh, S.dr[0], S.dr[1]};
   if (D.vp.minDepth < 0) D.vp.minDepth = 0; if (D.vp.maxDepth > 1) D.vp.maxDepth = 1;
   ```
   即 depth range 用 `S.dr[0..1]` 传给 Vulkan viewport 的 min/max depth，并钳到 [0,1]。
3. **深度函数**：见 2.2 的 `vk_compare()` 线性映射。散射层用的 `GREATER` 就是 `df=4 → VK_COMPARE_OP_GREATER`。
4. **D16 平局处理（d16tie）**（638–645 行）：NVN 的 DEPTH16 EQUAL 类标记会落在取整平局上，`d16_clear()` 对 `v*65535` 恰为 x.5 的清屏值加 `0.2/65535` 的 nudge，并同步给 polygon offset（`dynamic_state` 里 `D.bias[0] += D16_NUDGE_UNITS`）。这是「完整修正（光栅 + fragment 写入一起 nudge）」版本，默认开，`TOTK_VK_D16TIE=0` 关。

### 4.2 散射链路与「130 层 / 雾块」—— 当前渲染错误的核心

其他 agent 的排查（见 `../色块问题研究总结.md`）已锁定：远景矩形色块 = **散射层（fs `14af5a4f`）在 33 趟原地 blur 中采样了自己正在写的附件**（Vulkan feedback loop，tiler 上按 tile 解析出旧/半成品画面）。相关因果链上的本文件代码：

| 代码位置 | 内容 | 与 Z 轴/雾的关系 |
|---|---|---|
| 6009–6033 | `TOTK_VK_L130=1` 诊断：fs `086b379c`（天空 mask）与 `1b7a33a8`（深度重建）draw 时打印 pass 目标与采样纹理、深度测试状态、scissor/viewport | 直接观测「mask 层读什么、画到哪」，用来判断色块是否出自 pass 自身目标集 |
| 1425–1434 | `TOTK_VK_FEEDBACK_SNAP` 注释：draw 采样自身附件 = feedback loop，tiler 上整块 tile 输出上一趟/半成品 = **the fog blocks**；提出「每个屏障复制一次快照供采样」 | 色块机制的权威文字说明（层作者注释） |
| 1406 | VS hint 注释：narrow pass end 若不排序 vertex stage，VS 采样的纹理会读到 fragment pass 写进 tile memory、未 flush 的内容 = **random per-tile fog blocks** | 屏障缺口也会产生同类块 |
| 6801 | alias probe 覆盖「每个 pass 而非只有 MRT」：注释直接点名 scatter chain（1 colour + depth，fog blocks）是 stale alias 最容易藏身的地方 | 采样别名探针的适用范围 |
| 7847–7870 | `TOTK_VK_PD_FRAME=auto`：dump「第三个画散射层的帧」（原来门控「散射层被画」在加载淡入期也成立，抓到全黑帧） | 抓帧定位色块的入口 |
| 2143–2160 | layer cycle：每个不同 FS 算一层，按首次出现编号（**130 层 = fs 086b379c，129 层 = fs 1b7a33a8**——编号是会话内出现顺序，不是结构性层级）；qualifying = 最近一帧 ≤64 draw 的屏幕特效 | 解释「停 130 层色块消失」实验的层号从何而来 |
| 3778（FG 测试夹具） | `S.ds.df = stage<=1 ? ALWAYS : stage==5 ? 4 : GREATER` | 合成测试里复刻散射层的 GREATER 深度测试模式 |

### 4.3 深度 epoch / pass 切分与 LRZ（层级 Z 剔除）

- **背景**：BOTW 地形每个 draw 前调 texture barrier，引擎用「结束 render pass」实现内存顺序；一个 pass 有大量 draw（地形 1759+）。为降低长 pass 的 GPU 尾延迟，引入按 draw 数切分（`TOTK_VK_SPLIT_PASS_DRAWS`，1757–1918 行）。
- **深度 epoch**（1858–1894）：`g_split_depth[64]` 以 `VkImage`（非 guest texture）为身份，记录 `(image, game, seal)`。切分时若满足：`split_lrz_safe()` 开、跨了提交 seal、`loadOp == LOAD`、深度格式 touchable（samples==1 且 D16/D32/D24 等），则在**新 primary 的 LOAD 之前**做一次「depth copy round-trip」（image→buffer→image，比特级保真，含 D24），以修复被 transfer 写失效的 LRZ。
- **LRZ 拒绝**（6765–6775）：`split_lrz_safe()` 下，某些条件会让 `R.split_refused=1; g_split_refused++; g_split_lrz_refused++`，即放弃切分以保 LRZ 正确。`[split-pass]` 每 300 帧打印 splits / reopened / refused / depth touches / LRZ refusals。
- **为什么重要**：LRZ 是 early-Z 的层级加速结构，直接决定「远处的像素在 fragment 前被剔除」——即**远近排布的性能与正确性**。切 pass + 深度 touch 若处理不当，会让本该被剔除的远景 fragment 参与散射比较，可能放大雾块问题。

### 4.4 深度附件的屏障与 feedback 保护

- `pass_barrier_narrow()`（1389–1410）：pass **结束**屏障。src 含 COLOR_ATTACHMENT_OUTPUT / EARLY|LATE_FRAGMENT_TESTS / FRAGMENT_SHADER，srcAccess 含 COLOR/DEPTH_STENCIL/SHADER write；dst 无条件含 `VERTEX_SHADER_BIT`（注释：VS 无序列会读 to-be-flushed tile = fog blocks）。这是 `pass_barrier_narrow_on()` 开时替代 full barrier 的窄版本。
- `pass_begin_barrier()`（1412–1424）：pass **开始**屏障，排序 TRANSFER/COMPUTE 写到 ALL_GRAPHICS。
- `pass_barrier_draw()`（1477+）：draw 相关的更细屏障。
- `TOTK_VK_FEEDBACK_NARROW=1`：pass 内 feedback 检测 → 拆 pass（**实测会卡加载，已回滚，勿用**）；`TOTK_VK_FEEDBACK_CUT=1`：采样视图切掉已附件 mip 层（Adreno 上表现为 NaN 花斑，与 dump p0144 散射 mip 链的大片 NaN 吻合）；二者默认关。
- `TOTK_VK_FEEDBACK_SNAP`：见 4.2。实测色块变淡但仍在（每帧仅 0.3 次复制 vs 理论 33 次/帧，命中率 ~1%），且破坏远景，**默认关**。

### 4.5 深度的清除与 store 优化

- `begin_rendering_inner()`（2242+）：第 2337–2338 行构建 `VkRenderingAttachmentInfo` 的深度/模板附件，`loadOp = R.clear_d ? CLEAR : LOAD`，`clearValue.depthStencil.depth = dfmt==D16_UNORM ? d16_clear(R.cd) : R.cd`。
- `clear_tex_region()`（7431+）：NVN 的 region clear 映射到 `vkCmdClearDepthStencilImage`，对 D16 同样走 `d16_clear()`。
- `store_read_mask()` / `load_coverage_mask()`（1662/1946）：bit 8 = depth、bit 9 = stencil；根据「后续是否被采样」决定 storeOp 是否可跳过（`TOTK_VK_STORE_CLEAR`、`TOTK_VK_UNWRITTEN_MASK`）。**风险点**：若跳过本该保留的 depth store，下游的深度重建（fs `1b7a33a8`）读到未定义内容 → 雾/遮挡错误。
- `pass dump`（490 行）：`index.txt` 每行记录 `p%04d %ux%u colour %u depth fmt %d draws %llu cleared %#x`——是复盘 Z 轴链路的主要证据。

---

## 5. 关键诊断开关速查（env，`env-dev.txt` 注入）

| 开关 | 默认 | 作用 |
|---|---|---|
| `TOTK_VK_L130=1` | 关 | 打印 130/129 层（mask/深度重建）draw 的 pass 目标、采样纹理、深度状态 |
| `TOTK_VK_SNAP_FS` | 空=全部 | 限定哪些 FS 走 feedback SNAP 快照 |
| `TOTK_VK_FEEDBACK_SNAP` | 关 | draw 采样自身附件时复制快照（实测不彻底，破坏远景） |
| `TOTK_VK_FEEDBACK_NARROW` | 关 | pass 内 feedback 检测拆 pass（卡加载，勿用） |
| `TOTK_VK_FEEDBACK_CUT` | 关 | 采样视图切掉已附件 mip 层 |
| `TOTK_OHOS_ALIAS_PROBE` | 1 | 只读：统计采样纹理与附件 guest 范围重叠（same VkImage vs stale 别名） |
| `TOTK_VK_PASS_DUMP=<帧>` / `TOTK_VK_PD_FRAME=auto` | 关 | 落地 pass 附件与采样输入（PNG/index.txt） |
| `TOTK_VK_PASS_DUMP_BUF=<addr>,<size>` | 关 | 盯单个缓冲 |
| `TOTK_VK_SPLIT_PASS_DRAWS=<n>` | 0 | 长 pass 按 draw 数切分（LRZ 相关） |
| `TOTK_VK_SPLIT_LRZ_SAFE` | 1 | 切分时的深度 epoch / LRZ 保护 |
| `TOTK_VK_D16TIE` | 1 | D16 深度平局 nudge |
| `TOTK_OHOS_PRESENT_DRAIN` | 1（编译默认） | present 前 `vkDeviceWaitIdle`，修半黑帧竞态 |
| `TOTK_OHOS_FREEZE` / freeze 文件 | 关 | 软冻结，画面静止便于比对 |
| `skipfs`（沙箱文件） | 空 | 按 FS key 前缀停画，用于逐层定位 |
| `cycle`（沙箱文件） | 关 | 层循环：每隔几秒停一层，屏幕左上角报层号 |

> 全部 env 的读取集中在 `vk_draw_switches_init()`（4487 行起），基本都是「首次读取后缓存」的 `static int on = -1` 模式。

---

## 6. 已知问题与排查状态（截至 2026-12-07）

1. **远景矩形色块（未解决）**：散射链 fs `14af5a4f` 的 feedback loop 是机制层面最硬的结论；Maleoon 经典 render pass 移植（`vk_rpcompat.c`）实测无效；SYNC_LAG 双帧在途假设已撤回；默认安全网（FEEDBACK_NARROW/CUT/SNAP）全关。详见 `../色块问题研究总结.md` 与 `Z轴远近排布研究.md`。
2. **pass dump 尺寸疑点**：dump6022 的最终 PNG 实际 768×216 与标称 1280×720 不符，旧 PNG 基准不可信，待重抓验证。
3. **framegen + classic render pass 不兼容**：`vk_framegen.c` 的 7 处 begin / FG 管线未包装进 `vk_rp_*`，classic + FG 同开会出问题；BOTW 跑 FG=0，init 时打 WARNING。
4. **present 半黑帧（已修）**：`TOTK_OHOS_PRESENT_DRAIN=1` 让 CPU 拷贝前 `vkDeviceWaitIdle`，与雾块是两个独立问题。

---

## 7. 阅读建议（下次接手从这里下手）

- 想改**雾/散射**：从 4.2 表的行号入手，先看 `TOTK_VK_L130` 诊断输出，再决定动屏障还是反馈环。
- 想改**深度剔除/LRZ**：1757–1918（切分 + epoch）和 6765–6775（拒绝），配合 `[split-pass]` 日志。
- 想改**深度比较/坐标**：2.2 的 `vk_compare()`、`dynamic_state()` 6164 行、`hle_nvn.c:221` 的 BOTW 深度模式。
- 想**抓证据**：`TOTK_VK_PASS_DUMP` / `TOTK_VK_PD_FRAME=auto` + `work/rectdet.py`（32×64 矩形检测器）。
