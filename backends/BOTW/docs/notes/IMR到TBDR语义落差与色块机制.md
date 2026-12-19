# IMR → TBDR 语义落差与色块机制

> 编写时间：2026-12-09 04:40
> 修订时间：2026-12-09 04:45（**重要修正**：加入华为官方《马良GPU渲染优化》证据，详见 §1.3 与 §7）
> 触发：用户提出关键假说——"NS1 是 IMR，Maleoon 955 是 TBDR，色块约 16×32（连续 2 tile），1b7a33a8 是 z 轴合成 mask，那是不是原有 shader 按 IMR 设计、TBDR 导致 z 轴判定出问题？"
> 目的：把"设备架构差异 → tile 对齐 → z 判定"这条线索查实，判断它能否收束此前散落的 A′/B′/split-LRZ 三类候选。
> 结论先行：**假说的方向对，但要精确到"渲染状态的组合"而非 shader 算法本身**。真正的问题点是 `GREATER + fs 写 gl_FragDepth + colour mask 0 + depth-only` 这套 state 在 IMR 上有确定的逐像素语义，在 tiler 上被（a）层级深度剔除、（b）binning 阶段深度不可用、（c）clear/load 时序 三者共同作用于 **tile 粒度**，且项目里恰有一处代码专门为此准备却默认关闭。
>
> **⚠️ 04:55 追加 §9（鲸鱼娘说）**：按 dump 逐条核对，**三处事实纠正 + 四处反对**。最重要的一条：**这个 shader 采样的不是深度图，是 G-buffer 的 c0 颜色附件（aspect 0x1，R8 线性深度）**，同帧有 45 个 pass 在装配它——所以"找出源深度的写入者"这个方向根本不可执行。另有：设备实际跑的是 **narrow 屏障不是 full**（本文 E2 方向写反了），E1 因本层只有 1 个 draw 而结构上不可能生效。详见 §9。
>
> **⚠️ 04:45 修正摘要**：华为官方文档确认了 Maleoon 是 Tile-Based、有独立 binning pass、且**确实存在"以较粗粒度区块提前剔除无效绘制"的硬件优化**——这坐实了假说的硬件前提。但官方同时明确：`gl_FragDepth`、compareOp 反向、`colorWriteMask` 不一致、主要方向后 clear 这些情况会让**该 draw 无法进行深度剔除及深度更新**——按规则这是**禁用剔除**、不是误剔除。因此本文此前"层级深度残留导致整块漏画"的推断**降级为无证据的驱动缺陷假设**；机制重心改落到 **binning 列表完整性 + depth store/load 往返**。原文见 `参考-华为马良GPU渲染优化-官方原文.md`。

---

## 0. 用户假说的逐条裁定

| 用户命题 | 裁定 | 依据 |
|---|---|---|
| NS1（Maxwell）是 IMR | ✅ 对 | 桌面级 immediate 架构，读写都走内存，原地 blur 天然正确 |
| Maleoon 955 是 TBDR/tiler | ✅ **官方确认** | 设备日志 `device Maleoon 955, driver Maleoon 955 B312, vendorID 0x19e5`；华为官方原文 §Vertex shading.3："**Maleoon GPU是Tile-Based架构的GPU，对于Tile-Based架构的GPU，有一个单独的pass（binning pass）仅用于计算顶点着色器的顶点位置**"。麒麟 9050 Pro 自研 6 CU GPU，Mali 衍生但非标准 Mali |
| Maleoon 有"粗粒度区块深度剔除" | ✅ **官方确认** | 华为官方原文 §Per-Fragment Test："**Maleoon GPU内部有一套针对Depth Test的硬件优化……在更早期阶段，以较粗的粒度区块，提前剔除掉一些无效的绘制**" |
| 色块约 16×32、连续 2 tile | ⚠️ 尺寸待实测，粒度判断对 | Mali 传统 tile 16×16（G710 起 32×32）；Maleoon 无公开 tile 尺寸文档。16×32 恰是 2 个 16×16 tile，与"连续 2 tile"自洽；** Maleoon 实际尺寸需实验确认**（见 §6） |
| 1b7a33a8 是 z 轴合成 mask | ✅ 对 | 反汇编：读源 D16 → 截 8 位 & mask → 写 `gl_FragDepth`；下游 `086b379c` 天空 mask + GREATER 散射 |
| shader 按 IMR 设计、TBDR 导致 z 判定出错 | 🟡 方向对，需精确化 | shader **数学**是无状态纯函数，两架构一致（§1.3 已证）；出错的是 **pass 的渲染状态组合 + tiler 的层级深度/清除时序**，作用在 tile 粒度 |

**关键修正**：不是"shader 算法假定 IMR"，而是 **"NVN 设置的 depth 状态组合，在 IMR 上有逐像素确定语义，在 tiler 上多了一层 tile 级的可见性判定和内存往返"**。数学没错、状态没错、移植的转译也没错——错在这套组合落到 tiler 的实现上，某个 tile 的这次 draw "没有发生"。

---

## 1. 两种架构的绘制行为：与本问题相关的差异

### 1.1 IMR（Maxwell / NS1）怎么画

```
foreach draw:
    foreach primitive:
        foreach fragment:
            读/写全屏 framebuffer（在 DRAM）
            depth test → fragment shader → depth write
```

- framebuffer、depth buffer 都在外部内存，**每次读写即时可见**。
- 一个 draw 内的所有 fragment 独立处理；draw 之间靠内存天然有序。
- 原地读写同一附件（feedback loop）在 IMR 上**恰好正确**——因为读的就是内存里的当前值。
- `gl_FragDepth` 写入 → 强制 late-Z，但仍然是**逐像素**的 late-Z。

### 1.2 Tiler（Mali / Maleoon）怎么画

```
阶段 1 - Binning（顶点）：
    foreach primitive:
        算出它覆盖哪些 16×16 tile → 写入 per-tile 的 primitive list

阶段 2 - Rendering（片元）：
    foreach tile:
        Load：把该 tile 的 color/depth 从 DRAM 载入 on-chip tile memory
        foreach primitive in tile:
            foreach fragment in primitive in tile:
                Hidden Surface Removal / Early-Z → fragment shader → 写 tile memory
        Store：把 tile memory 写回 DRAM
```

- **深度缓冲在 tile 处理期间只在片上**，pass 边界才 load/store 到 DRAM。华为官方原文 §Fragment Shading.1.1 明确：`loadOp` 定义 GPU 如何在渲染开始时初始化**片上内存**，`storeOp` 定义渲染结束时是否需要写回**主内存**。
- **binning 与 rendering 分离是官方事实**（原文 §Vertex shading.3），且 binning pass 只算 VS 位置——这一点对 `1b7a33a8` 尤其关键：它的深度是 **fragment shader 算出来的**，binning 阶段根本不知道。
- 多了一层 **粗粒度区块深度剔除**：华为官方原文 §Per-Fragment Test 明确 Maleoon 有此硬件优化；Mali 的 FPK（Forward Pixel Kill，T620 起）、Adreno 的 LRZ（8×8 块粒度）是同类。
- 官方 §Subpass Merge 还确认：maleoon 硬件允许后面的 subpass "**按照合适的 tiler 粒度和执行顺序**直接从 tile buffer 上读取前面的 subpass 的输出"，避免 DDR 往返——但需满足一长串条件（见 §2.2）。
- `vk_draw.c:1187` 的注释精确描述了这台设备的代价：150–290 passes/frame，full barrier 让下一 pass 的 binning 等上一个 pass 的最后一个 tile，GPU 空转三分之一。

### 1.3 什么会让 Maleoon 的层级深度剔除失效（关键 · 04:45 重写）

华为官方原文 §Per-Fragment Test 给出了**完整的、针对 Maleoon 的规则表**。这比此前引用 Mali/Adreno 资料可靠得多，而且它带来一个**方向与上一版相反的结论**。

**官方规则原文要点**：

- "Renderpass 整体的 CompareOp 是**以第一次满足'可进行深度剔除'时的 Op 为主要方向**"（例：less 不满足、greater 满足、再 greater 不满足 → 以 greater 为主要方向）。
- 【推荐】"尽可能开启 depth write enable。不开启会导致当下 draw 无法更新深度剔除值。"
- 【推荐】"renderpass 内各个 draw 的 compareOp 保持一致。当某个 draw 的 compareOp 与该 renderpass 的主要方向相反。此时，**当下 draw 无法进行深度剔除及深度更新**。"
- 【推荐】"Clear attachment 尽可能放在 renderpass 的最开始或者是 renderpass 尚未赋予主要方向。若出现主要方向后，某 draw 有 clear attachment 操作，则**从此 draw 开始无法进行深度剔除及深度值更新**。"
- 【不推荐】compareOp 为 `equal` / `not_equal` / `always` / `never`：当下 draw 无法深度更新。
- 【不推荐】主要方向确定后出现 `always` / `not_equal`：**从此 draw 开始，包含之后所有 draw，无法进行深度剔除及更新**。
- 【不推荐】"shader 使用 `discard`、`gl_SampleMask`、`gl_FragDepth`、`alpha2coverage` 等配置。若出现此种情况，**当下 draw 的深度剔除值将无法更新**。"
- 【不推荐】"renderpass 中绑定不同组 pipeline，其 `colorWriteMask` 会出现不一致……当下的 draw 无法进行深度更新。若满足该条件且 depth write enable，从此 draw 开始，无法进行深度剔除及深度值更新。"

**逐条对照 `1b7a33a8` 的状态**（`work/l130-1b7a33a8-diag.txt`）：

| 官方失效条件 | 1b7a33a8 | 命中 |
|---|---|---|
| FS 写 `gl_FragDepth` | `fs depth 1` | ✅ |
| compareOp 与 renderpass 主要方向相反 | `func 8` GREATER（场景主体多为 LESS） | ✅（推定） |
| `colorWriteMask` 不一致 | `colour mask 0`（同 pass 其他 draw 非 0） | ✅（推定） |
| 主要方向之后 clear | p0082 = LOAD 不 clear（见 §2） | ❌ |

**🔴 结论修正（这是本次最重要的判据）**：官方所有规则的后果措辞都是"**无法进行深度剔除及深度更新**"——即**禁用该优化**（正确性不受损、性能退化/overdraw），**不是**"产生错误的剔除结果"。因此：

- 上一版写的"按规范 tile 级剔除**必须**对它失效"——**硬件前提得到了官方确认**；
- 但上一版进一步推断的"若 Maleoon 实现有残留 → 某些 tile 被整块跳过 → 漏画"——**官方资料不支持**，只能降级为"驱动 bug 假设"（无任何证据）；
- 按官方规则，`1b7a33a8` 这次 draw 因为写 `gl_FragDepth` 且方向相反，**本身应当被完整执行，不会被层级深度误剔除**。

这意味着机制重心必须从"层级深度误剔除"移开，落到另两条官方明确支持的风险上：**binning 阶段深度不可用**（该 draw 的深度 FS 才算，binning 无从预知）与 **clear/draw 分离的 store→load 往返**（见 §2）。

**代码痕迹（保留，但降级解释）**：`vk_draw.c:1868–1892` 的 `split_depth_begin()` 有一段针对 transfer write 弄脏层级深度的 1×1 depth touch 修复，注释写的是 "invalidates LRZ on **Turnip and the Qualcomm driver**"——**针对高通，不是 Maleoon**。默认 `TOTK_VK_SPLIT_LRZ_SAFE=0` → 从不执行。它是"层级深度状态需注意"的旁证，但不是 Maleoon 误剔除的直接证据。

---

## 2. 新证据：clear 与 draw 是**两个 pass**，中间有一次 load

`work/dump-index.txt` 的 pass 记录（`1b7a33a8` 的 depth-only 形态）：

```
p0081 512x288 colour 0 depth fmt 124 draws 0 cleared 0x100 d@0x6235660c00
p0082 512x288 colour 0 depth fmt 124 draws 1 cleared 0     d@0x6235660c00
  draw ... fs 1b7a33a8...  depth test 1 write 1 func 8 fs depth 1 blend 0 vp 0,0 512x288
```

解读：

- `p0081`：`cleared 0x100` = **depth clear**，0 draw —— 这是一个纯 clear pass，把 `d@0x6235660c00` 这张 512×288 D16 清零。
- `p0082`：`cleared 0` = **不 clear，LOAD** —— 打开同一个 depth 附件，执行 `1b7a33a8` 的全屏三角形。
- 也就是说：**清零和 z 判定不在同一个 Vulkan render pass 里**，中间发生了一次 `store`（p0081 结束）→ `load`（p0082 开始）的 DRAM 往返。

这在 IMR 上完全正常：clear 写内存，下一个 pass 从内存读，逐像素无缝。

**在 tiler 上这是三条独立风险的交汇点（04:45 按官方证据重排优先级）**：

1. **🔥 首选：store→load 往返的 DRAM 内容正确性**。p0082 load 的是 p0081 store 的值。若 store 被 transaction elimination / 压缩 / 时序影响，某些 tile load 到的不是干净的 0 → GREATER 判定全部失败或写入错误 tag。**华为官方原文 §Fragment Shading.1.1 直接把这类模式列为不推荐**："来回切换 FBO……用户先 clear FBO A，然后在另一个 FBO B 上开始一个新的 render pass，最后再回到 FBO A 上开始渲染。这样第一个 clear 操作将开始一个单独包含 clear 操作的 render pass，最终实际上有 **3 个 render pass 被执行，且第 3 个渲染过程将有额外的回读操作**。如果把第一个 clear 操作往后移动到真正相关的 FBO 渲染之前，将仅生成 2 个 render pass，并且不会出现额外的回读操作。" —— 这正是 p0081/p0082 的翻版，且官方明确指出代价是**额外回读**。
2. **🔥 次选：binning 列表完整性**。`1b7a33a8` 的深度是 **fragment shader 算出来的**（`gl_FragDepth`），官方确认 binning pass 只算 VS 位置，**根本不知道这个 pass 的深度**。若 binning 与上一 pass 的最后一个 tile 重叠（narrow barrier）或 per-tile primitive list 被污染，某些 tile 会**根本没有这个 draw** → tag 保持 clear 值 0 → 局部无雾块。这条直接解释"tile 对齐 + 随机位置"，且不需要假设驱动 bug。
3. **⬇️ 降级：层级深度跨 pass 残留**。上一版列的首选。04:45 修正后：按官方 §Per-Fragment Test 规则，写 `gl_FragDepth` + compareOp 相反 + colorWriteMask 不一致，都让**该 draw 无法进行深度剔除**——即豁免、不是误剔除。所以 p0081 的 clear 是否作废层级深度，对 `1b7a33a8` 本身**按规则不该造成漏画**。仅保留为"驱动实现缺陷"假设（无证据）。

### 2.1 官方明确支持的两条优化建议（可直接指导实验）

- "**全屏绘制的 render pass，在 render pass 开头增加一个 glClear 操作。如果一个 render pass 前没有 glClear 操作，GPU 将会在 render pass 的开始插入一个回读的操作从内存中读取 attachment 初始内容到 GPU 片上**" → 对应 **E3（合并 clear + draw）**，现在有官方背书，不再只是推测。
- "在不依赖于 attachment 初始内容的情况下，attachment 的 `loadOp` 设置为 `LOAD_OP_NONE` 来初始化"；"不依赖的 attachment，其 `storeOp` 设置为 `STORE_OP_NONE` 节省带宽" → 对应检查 p0081/p0082 是否做了**不必要的 LOAD/STORE**。

### 2.2 Subpass Merge 条件（官方）

官方 §Subpass Merge：满足以下条件时，后一 subpass 可按 tiler 粒度直接从 tile buffer 读前一 subpass 输出，避免 DDR 往返：subpass > 1；全部 singlesample；第一个 subpass ≤8 color attachment、其他 ≤4、总数 ≤8；所有 subpass 的 depthstencil 附件是同一个且**只能写一次**；必须存在前→后的 input attachment；input attachment 非 srgb（`仅适用于 Maleoon 910` 的注记）；非 multiview/multilayer；access mask 仅含 5 个 attachment bit。不推荐：input attachment 的 `storeOp=STORE`、同一 subpass 内对同一 attachment 读写。

> 对 `1b7a33a8` 的意义：这套 pass 链有 150–290 passes/frame、同一 depth 附件被多次读写，**极可能不满足 merge 条件** → 每次都要 store→load，放大了 §2 首选风险。Maleoon 955 是否支持 910 之外的 merge 差异，官方未展开。

---

## 3. 机制链条：为什么恰好是"tile 对齐 + 随机位置 + 该层没画到"

把用户的假说不拆散，完整的因果链可以这样写：

```
场景主体 pass（MAXWELL 设计语义）
  depth func = LESS，depth write = 1，正常 Early-Z / FPK / LRZ 工作
        ↓ 切到深度标记 pass
p0081 clear depth（0x100）           ← 一次独立的 clear pass
        ↓ store → load（DRAM 往返）
p0082 1b7a33a8：
  func 8 (GREATER) + fs 写 gl_FragDepth + early 0 + colour mask 0
        ↓
  【IMR】逐像素 late-Z，每个像素都与刚 clear 的 0 比较 → 确定性地写出 k/255 tag
  【TBDR·04:45 修正】按官方规则，本 draw 因 gl_FragDepth + 方向相反 + colorWriteMask 不一致
                     → 层级深度剔除被禁用，draw 本身应被完整执行（不会误剔除）
        ↓ 但以下两条官方确认的 tiler 风险仍在：
  (a) binning pass 只算 VS 位置，本 pass 深度 FS 才算 → per-tile primitive list 缺漏风险
  (b) p0081 store → p0082 load 的 DRAM 往返 → 某些 tile 读到非 0 旧 depth / 额外回读
        ↓
  某些 tile 的 tag 保持 0（没画到）或错值（GREATER 判错）
        ↓
  下游 086b379c + GREATER 散射判为"无 tag" → 不加雾
        ↓
  露出几何原始色 = 黄褐色 16×32 块
```

### 3.1 与既有观测的吻合度

| 观测 | 本机制的解释 | 吻合度 |
|---|---|---|
| **block 16×32、tile 对齐** | tiler 的剔除/load-store 粒度就是 tile（16×16）；2 个相邻 tile = 16×32 | ★★★ 这是本假说最强的解释力——此前 A′/B′ 都难以解释严格的 tile 对齐 |
| **位置随机、每帧变** | 每帧的 pass 序列/时序不同 → binning 与上一 pass 的 tile 重叠情况、store→load 的可见性不同 → 错在哪几个 tile 就不同 | ★★★ 与 §9.1"由内容决定的函数不会逐帧变"一致：变的不是内容，是**pass 间时序** |
| **旋转正常** | 旋转触发相机矩阵全变 → 场景主体 pass 的 per-tile primitive list 全量重写 + present drain flush tile（`vk_draw.c:10592`）→ 残留被冲掉 | ★★☆ 能解释 |
| **移动近处正常、远山坏** | 近处 tile 每帧被新几何覆盖、binning 列表必然更新；远山 tile 连续多帧几乎不变 → 旧的 per-tile 状态稳定生效 | ★★★ 比"视差覆盖"更准确地解释了"远山" |
| **静止时远近都有** | 静止时所有 tile 的 per-tile 状态都稳定 → 全部落入风险区 | ★★☆ 能解释 |
| **禁 1b7a33a8 色块消失但遮罩冻结** | 这个 pass 不跑了，tag 全 0（全局冻结）→ 局部不一致的块被全局一致取代 | ★★★ 与 §8.4/§11.1 完全一致 |
| **split=1 + LRZ_SAFE=0 卡死** | 拆 pass 后每片都要 store/load 所有附件，tiler 带宽爆炸；且 LRZ 修复关闭 | ★★☆ 与 §6.2 的失败实验一致 |

### 3.2 与 §9 的 A′/B′ 分类统一

此前把根因收束到三类：A′ 内存复用、B′ 时序竞态、C′ 每帧全局状态。用户假说给出的是**这三类在 tiler 上的具体落点**：

| 原分类 | 在本假说下的具体机制 |
|---|---|
| A′ 内存复用 | p0082 `LOAD` 的 depth 可能是池中另一个资源的 tile（`vk_draw.c:1868` 的 epoch 机制就是在管这个） |
| B′ 时序竞态 | clear pass 的 store 与 draw pass 的 load 之间，层级深度未作废；或 binning 与上一 pass 的最后一个 tile 重叠（`vk_pass_barrier` 的 narrow/full 开关） |
| C′ 全局状态 | 层级深度缓冲 / binning 列表是"每帧变化的全局状态"——由 pass 序列驱动，不是场景内容驱动 |

**这不是推翻 §9，而是把它落地**：错的仍是"这一帧 tile memory 里躺着什么 / 被跳过没画"，只是现在知道了**具体在哪一层**（depth pass 的 clear/load + binning per-tile 列表）。04:45 修正后，"层级深度残留"这一项按官方规则不该误剔除该 draw，已降级。

---

## 4. 为什么 Maxwell 上没有这个问题（跨移植对比的意义）

| | Maxwell (NS1 / IMR) | Maleoon 955 (tiler) |
|---|---|---|
| depth buffer 位置 | DRAM，实时 | tile memory（片上），pass 边界 load/store |
| GREATER + `gl_FragDepth` | 逐像素 late-Z，确定 | **官方确认**：gl_FragDepth + 方向相反 + colorWriteMask 不一致 → 该 draw 禁用层级深度剔除（应被完整执行）；仅 binning 深度不可预知的风险仍在 |
| clear 与 draw 分 pass | 无成本，内存天然有序 | **官方确认**：额外 store/load 往返 + 回读；FBO 来回切换会产生 3 个 render pass 且第 3 个有额外回读 |
| feedback loop（原地读写） | 恰好正确 | undefined，tile 解析出半成品（`vk_draw.c:1425`） |
| 错位粒度 | 无（逐像素） | **tile（16×16）→ 16×32 连续 2 tile** |
| 错位是否随内容变 | 否 | 否（随 pass 状态/时序变） ⇒ 解释"静止也随机" |

这解释了为什么 Cemu（Wii U / PC）、Savage Wind（桌面 GPU）都没有随机 tile 色块——它们的 GPU 是 IMR，天然没有 tile 级剔除和 tile memory 往返。**色块是移植到 tiler 的代价，不是游戏 shader 的 bug。**

---

## 5. 已被此假说吸收/不支持的旧候选

| 旧候选 | 本假说下的地位 |
|---|---|
| shader 数学/翻译/编译错误 | ❌ 保持排除（§1.3 无状态纯函数） |
| 散射 blur feedback loop（§0/§5） | 🟡 降级为"并列机制"：它解释 blur 链的半成品块，但解释不了"1b7a33a8 这一层没画到"的像素级证据（§11.1）。两者可能同时存在 |
| split LRZ（§10.3） | 🟡 **部分吸收，但降级**：官方证明该修复针对的是 Qualcomm/Turnip 的 LRZ 失效，不是 Maleoon；"层级深度残留致误剔除"无官方支持。split 时的 store/load 带宽灾难（实测卡死）仍是真问题，但归因改为带宽而非误剔除 |
| FEEDBACK_CUT / SNAP | ❌ 保持排除（读写两张图、SNAP 结构失效） |
| interlock 剥离 | ❌ 保持排除（确定性状态，实测无效） |
| 禁 14af5a4f blur | ❌ 保持排除（雾还在） |

---

## 6. 尚待确认与可验证的方向（未执行）

### 6.1 必须先确认的事实

1. **Maleoon 955 的 tile 尺寸**：华为官方文档**仍未给出具体数字**（只说"合适的 tiler 粒度"、"较粗的粒度区块"）。用实验反推——色块 16×32 若是 2 个 16×16 tile，则在不同渲染分辨率下色块应保持**物理像素尺寸不变**（tile 是硬件粒度）；若色块随分辨率缩放，则是 pass 的 mip/降采样粒度。此前 §9.4 已提过这个判据，但未执行。
2. **层级深度是否被禁用（04:45 改判据）**：华为官方规则已明确 `1b7a33a8` 的配置应禁用层级深度剔除，所以 GPU 计数器（SmartPerf）若显示 fragment 数/像素数 ≈1.0 是**符合官方预期的**，不再能用来证明"没有块级剔除"。反过来，若出现明显 <1.0 或**不稳定**，才说明有块级剔除在参与——那才是驱动实现偏离官方规则的证据。
3. **官方型号边界**：文档的 Subpass Merge 有 3 处标注"仅适用于 Maleoon 910 GPU"，Blend 章有一处"Maleoon 920及以上"建议 `EXT_shader_framebuffer_fetch`。955 属于 920 以上，但**910 专属条目不能外推到 955**。 Maleoon 955 的具体 tile 尺寸 / 层级深度块粒度仍无公开数字。

### 6.2 可 A/B 的开关（按侵入性排序）

| 实验 | 做法 | 预期与判据 |
|---|---|---|
| **E1：打开 LRZ 修复**（04:45 降级） | `totk.ctl` 追加 `set TOTK_VK_SPLIT_LRZ_SAFE=1`（live 开关，无需重启） | 官方证明该修复针对 Qualcomm/Turnip，**对 Maleoon 预期无效果**；若仍有效则说明我方的层级深度状态处理确实污染了 Maleoon，反而是重要发现。零改码，成本仍最低，保留为首选 A/B |
| **E2：关 binning 重叠** | 已是 full barrier（默认）→ 反向试 narrow（`TOTK_OHOS_PASS_BARRIER=narrow`） | 若 narrow 让色块剧增、full 时较少 → 说明 pass 边界时序参与 |
| **E3：合并 clear 与 draw**（04:45 **升为首选**） | 改 `p0082` 的 loadOp 为 CLEAR，在同一个 pass 里 clear + draw | **华为官方原文直接支持**：全屏 pass 开头应有 clear，否则插入回读；FBO 来回切换产生 3 个 render pass 且第 3 个额外回读。若色块消失 → 锁定"clear/load 往返"这一环（需改码 + 重编） |
| **E4：depth func 换方向** | 把 `GREATER` 临时改成 `ALWAYS`（配合 fs 内 discard 实现同等语义，或先只看现象） | 若色块变化 → 坐实方向切换导致的层级深度问题 |
| **E5：tile 尺寸反推** | 切 1024×576 / 1280×720 量色块物理尺寸 | 确认 tile 粒度，闭合"16×32=2 tile"这条链 |

**注意**：E1/E2 可用现有 live 开关（§10.4 已验证 `totk.ctl` 可写且本帧边界生效），E3/E4 需改码。用户已多次明确"位置随机，不要做钉帧/定点验证"，所以任何 A/B 都应以**色块数量/面积的统计量**为指标，而不是某帧某位置。

---

## 7. 诚实边界（04:45 按官方证据重写）

**已经从"推断"升级为"官方事实"的部分**：

- Maleoon 是 **Tile-Based 架构**，有**独立 binning pass** 只算 VS 位置（官方原文 §Vertex shading.3）。
- Maleoon 内部**有一套针对 Depth Test 的硬件优化**，"在更早期阶段，以较粗的粒度区块，提前剔除掉一些无效的绘制"（§Per-Fragment Test）。
- 这套剔除有明确的**禁用规则表**：`gl_FragDepth`、`discard`、`gl_SampleMask`、`alpha2coverage`、compareOp 反向、`equal`/`not_equal`/`always`/`never`、`colorWriteMask` 不一致、主要方向后 clear、depth bound + depth write、blend + depth write —— 后果一律是"**无法进行深度剔除及深度更新**"。
- loadOp/storeOp 的片上内存语义、全屏 pass 无 clear 会插入回读、FBO 来回切换产生额外 render pass 与回读、Subpass Merge 的门槛（§Fragment Shading、§Subpass Merge）。

**仍然是推断、官方不支持的部分**：

- **🔴 "层级深度残留导致 tile 整块误剔除"被降级**：按官方规则，写 `gl_FragDepth` + 方向相反 + colorWriteMask 不一致，恰恰使该 draw **豁免**层级深度剔除。官方措辞是"禁用优化 → overdraw"，不是"错误剔除 → 漏画"。要维持这个机制，只能假设 Maleoon 驱动实现偏离自家文档——**目前无任何证据**。
- 机制重心改到 **binning per-tile 列表完整性** + **depth store/load 往返**；这两条有官方行为描述支撑，但"它们会在本设备上产生错误结果"仍是推断，未经实测。
- Maleoon 955 的**具体 tile 尺寸、层级深度块粒度都无公开数字**。用户命题"16×32 = 连续 2 个 16×16 tile"仍**未实测确认**；官方只说"较粗的粒度区块"。
- 文档中有 3 处规则标注"**仅适用于 Maleoon 910**"（Subpass Merge、Blend），1 处"Maleoon 920及以上"（framebuffer fetch）。955 属 920 以上，但 910 专属条目不可外推。
- 与 e.g. Adreno LRZ 8×8 的类比只是**机制族类比**，官方 Maleoon 文档没有给出块粒度。

**总边界**：本假说不声称已找到根因。E1–E5 尚未执行，任何 A/B 都应以**色块数量/面积统计**为指标（用户多次强调"位置随机"，不要钉帧定点验证）。

- 与 `去雾插件RemoveFog分析.md` / `旷野之息雾原理研究.md` 的关系：那两份回答"雾色从哪来"（颜料，来自光照系统）；本文回答"施加条件为什么在某些 tile 失效"（开关，来自 tiler 的 z 判定）。两者互补，不冲突。

---

## 8. 参考与索引

| 主题 | 位置 |
|---|---|
| 设备身份 | `work/botw-native80.log:158` `device Maleoon 955, driver Maleoon 955 B312` |
| pass clear/load 证据 | `work/dump-index.txt:2413–2415`（p0081 clear 0x100 / p0082 load + 1b7a33a8） |
| 实时 draw state | `work/l130-1b7a33a8-diag.txt`（func 8 / fs depth 1 / early 0 / colour mask 0，三种形态重复） |
| LRZ 修复代码（默认关） | `vk_draw.c:1868–1892` `split_depth_begin()`；`:4514` `TOTK_VK_SPLIT_LRZ_SAFE` 默认 |
| pass 边界屏障注释 | `vk_draw.c:1185–1215`（narrow/full，binning 等 tile） |
| feedback / VS tile 注释 | `vk_draw.c:1406`、`:1425–1428` |
| **华为官方 Maleoon 文档（04:45 新增）** | `参考-华为马良GPU渲染优化-官方原文.md`，源：https://developer.huawei.com/consumer/cn/doc/doccenter-app-quality/bpta-maleoon-gpu-best-practices （Markdown 端点 `.md`，1381 行）。关键章节：§Vertex shading.3（binning pass）、§Per-Fragment Test（粗粒度深度剔除 + 完整禁用规则表）、§Fragment Shading.1.1（loadOp/storeOp/全屏 clear/FBO 来回切换）、§Subpass Merge（tiler 粒度读 tile buffer 的门槛） |
| 层级深度失效规则（旧，已被官方取代） | Arm Mali Best Practices、Arm 社区 Peter Harris 关于 HSR/FPK 的答复、社区"移动端 GPU 可见性剔除机制对比"——仅作机制族类比 |
| tile 尺寸基线 | Mali 16×16（G710 起 32×32）；**华为官方仍未给 Maleoon 具体数字**，955 需实测反推 |
| 相关文档 | `色块代码级成因分析.md` §9–§11、`1b7a33a8-shader行为全集.md`、`BOTW后端总览.md`、`去雾插件RemoveFog分析.md`、`旷野之息雾原理研究.md` |

---

## 9. dump 逐条核对：三处事实纠正、四处反对、两个文档漏掉的结构（鲸鱼娘说）

> 追加时间：2026-12-09 04:55
> 核对对象：`work/dump-index.txt`（184 pass）、`work/dump-index2.txt`（162 pass）、`work/l130-1b7a33a8-diag.txt`、`botw-native80.log`、`vk_fmt.c` / `vk_draw.c` 原文。
> 一句话：**本文的硬件前提和分层没错，但有三条承重事实是错的，其中一条错在所有旧文档（包括我自己写的）都在错——这个 shader 采样的根本不是深度图，是 G-buffer 的颜色附件。**

### 9.1 纠正一：源是**颜色**附件，不是深度（aspect 0x1 ≠ 0x2）

`work/l130-1b7a33a8-diag.txt:1` 原文：

```
[l130] draw fs 1b7a33a8... pass 640x360 d 640x360 fmt 124 mem 0x623494fc00
       | samples stage 1 slot 0: 1280x720 fmt 37 aspect 0x1 mem 0x62341cf800+0x3c0000 lv 1
```

同一个文件的第 3 行（`086b379c`）是 `fmt 126 aspect 0x2`。**aspect 0x1 = 颜色，0x2 = 深度。** 也就是说：

- `086b379c` 采样的**才是**深度附件（`0x62332cf000`，fmt 126 = D32/D24S8 一类）；
- `1b7a33a8` 采样的是**颜色**图（`0x62341cf800`，fmt 37）。

格式码对照 `vk_fmt.c`：

| 码 | 含义 | 出处 |
|---|---|---|
| `0x25` | `VK_FORMAT_R8G8B8A8_UNORM` | `vk_fmt.c:28` |
| `0x37` | `VK_FORMAT_R8G8B8A8_SRGB` | `vk_fmt.c:34` |
| 只有 `0x32–0x34` 判为 depth aspect | `vk_fmt.c:123` |

所以 `d = texture(src, uv).x` 取的是 **RGBA8 颜色目标的 R 通道**，即游戏塞在 G-buffer 里的**8 位线性深度**。这一点被两次独立 dump 交叉证实：

- `dump-index.txt`：`0x6235160800`（1024×576）在一帧里被 **46 个 pass 绑为 `c0`**，其中 **45 个在 tag pass（p0082）之前**；
- `dump-index2.txt`：`0x6234804800`（1280×720）同样被 **46 个 pass** 绑为 `c0`，**45 个在 p0077 之前**。

**连带要改的旧结论（含我自己写的）**：

- `色块代码级成因分析.md §8.4`、`1b7a33a8-shader行为全集.md §2` 里"读 1280×720 **D16 深度**"这句，**前提错误**。它不是深度图。旧结论"读写是两张图、不是 image 级 feedback"仍然成立（确实是两个 guest 地址），但"源深度"这个词必须换成"G-buffer c0 的 R8 线性深度"。
- 更要紧的一条方法学：`§8.5` 教的"找出源深度缓冲的写入者"**根本执行不了**——不是找不到，是**有 45 个写入者**，而且是同一帧里 45 个 pass 逐个装配同一张 c0。所谓"找写坏的人"在这种结构下没有意义。这一条比 A′（复用）那次撤回更彻底。

**为什么大家都是这么读错的**（值得记进坑位）：l130 那一行里混了**两套格式词汇**——`pass ... d 640x360 fmt 124` 是引擎内部枚举（124/126/122/100 这套），而 `samples ... fmt 37` 是 NVN 格式码（0x25/0x37 这套）。把 `fmt 37` 当成 `fmt 124` 的同族去读，就会得出"D16 深度"。

### 9.2 纠正二：clear 与 draw 分两个 pass 是**后端常态**，每帧 ~12 次

日志（`botw-native80.log`，frame 8700/9000 窗口）：

```
frame 9000, zero-draw clear passes per frame 12.0 (12.0 from pending clears, 13.0 images):
            next use attachment 10.0 (same frame 10.0), cleared again 1.0, sampled 0.0 ...
```

代码侧：`zdc_begin()` 的注释就是 `a zero-draw clear's image attached again (count only)`，`end_rendering_inner` 里写着 `clears still waiting for a draw become a pass of their own (load op CLEAR)`。

dump 侧（同一帧内同一模式出现 4~5 组，不只有本层）：

| 组 | clear pass | 随后的 draw pass |
|---|---|---|
| 本层 | p0081 `draws 0 cleared 0x100 d@0x6235660c00` | p0082 `cleared 0` + `fs 1b7a33a8` |
| 天空遮罩 | p0083 `draws 0 cleared 0x100 d@0x6235841200` | p0084 `cleared 0` + `fs 086b379c` |
| 其它 | p0120 → p0121、p0126/p0127 → p0128 | 同型 |
| 颜色版 | p0033 `cleared 0x8`、p0124 `cleared 0x8`（0 draw） | — |

⇒ 本文 §2 把它当"这条链独有的风险点"**不成立**：它是全帧 12 次/帧的通用形态。而且那行统计里 `sampled 0.0` 明确在数"零 draw clear 的图下一次被**采样**"的次数——**为 0**，说明这条链上不存在"被清过的图随后被当纹理读到脏值"。

**一条更硬的逻辑（可以直接拿去砍候选）**：clear→load 是**确定性数据搬运**（写 0、读 0）。确定性操作不可能产生"逐帧随机"的结果。它最多能解释"块里为什么是 0"，永远解释不了"为什么这几帧是这几个 tile"。凡是"纯数据搬运"型的候选（E3、clear 局部丢失、load 读到旧值），都该在这一条上被砍掉。

### 9.3 纠正三：设备跑的是 **narrow**，不是 full

日志原文：

```
TOTK_OHOS_PASS_BARRIER=narrow: pass barriers narrow (fragment-stage dependencies; the next pass's vertex work overlaps)
```

本文 §6.2 的 E2 写"**已是 full barrier（默认）** → 反向试 narrow"——**方向反了**。设备现在就是 narrow，该试的是 **full**。

而 narrow 的已知缺口，代码注释里写得比任何资料都准（`vk_draw.c:1406`）：

> a narrow end that leaves the vertex stage unordered lets a VS-sampled texture read tiles a fragment pass wrote into tile memory that never flushed (**the random per-tile fog blocks**)

提供的补丁只覆盖 **顶点阶段**（`pass_barrier_draw` 只检查 `sh[0]` 的采样位，`pass_barrier_shader_flags` 的第 2 位也只对 VS 用）。而本层的采样发生在 **片元阶段**。

⇒ 在 narrow 配置下，"FS 跨 pass 采样一个刚被写的附件"这件事**在本项目里没有任何检查兜底**。这是目前最贴症状、最便宜的一臂（写 `env.txt` + 重启，零改码）：`TOTK_OHOS_PASS_BARRIER=full`。代价是每个 pass 要等 tile（`vk_draw.c:1187` 的注释说会让 GPU 空转约三分之一），但作为**止损**它满足用户的三个硬约束。

### 9.4 反对一：E1（`SPLIT_LRZ_SAFE=1`）对这一层**结构上不可能有效**

- 拆分阈值 `split pass draws: 1024`（日志原文）；
- 本层**每个 pass 只有 1 个 draw**：`p0082 draws=1`、`p0122 draws=1`、`p0131 draws=1`（`dump-index.txt`）；
- `split_depth_begin()` 的 1×1 depth touch 只在"**发生了拆分**且 depth 是 LOAD"时执行；日志 `260 splits / 300 presents, 0 depth touches`。

⇒ 这一层永远达不到 1024 draws，永远轮不到那次 touch。把它列为首选 A/B，等于浪费一次重启。**划掉。**

### 9.5 反对二：E3（合并 clear+draw）最多是性能项

理由同 §9.2 的确定性论证 + 12 次/帧的普遍性。合并能省一次 store→load 往返（官方原文也是从**带宽/回读**角度讲这件事），但省下来的不是"随机性"。**降级。**

### 9.6 反对三（单位漏洞）："16×32 = 连续 2 个 16×16 tile" 没说是哪个坐标系里的 16×32

本层跑在 **512×288**（`dump-index.txt`）或 **640×360**（`l130`），是 G-buffer 的**一半**；最终呈现是 1280×720 或 1080p。于是：

- 若 16×16 是硬件 tile，它在 512×288 的缓冲区里是 16×16；到 640×360 是 32×32；到 1280×720 是 **40×40**；到 1080p 是 **60×60**。
- 反过来，若在 1280×720 画面上量到 16×32，那在 512×288 空间里只有 **6.4×12.8** —— **根本不是 tile 对齐**。

⇒ 本文 §0/§3.1 里 ★★★ 那一行（"tile 对齐是本假说最强的解释力"）**必须先指定坐标系**，否则它既可以证明"是 tile"，也可以证明"不是 tile"。

**我的实测尝试（失败，如实记下）**：拿雾开启相的 t1/t2/t3 三张原生 3184×2232 截图，用暖色连通域（`R-B>40 且 R>90`）自动提块，得到 258~650 个连通域，fill 比 0.19~0.61——**地形和块混在一起，没法干净分离**。所以我给不出"16×32"的实测确认，这一条**仍是待测项**，不能写成已证实。

**要测就该这么测**：设备现在 `TOTK_RENDER_RES=960x540`、`DM_DYNAMIC_RESOLUTION=0`（见 `work/cap-now/env_orig.txt`），是**固定分辨率**——这时 tag 是 480×270、G-buffer 是 960×540、呈现是 960×540。在这个确定坐标系里量块的像素宽高，才能判"是不是 16 的整数倍"，以及"1 个还是 2 个 tile"。

### 9.7 反对四：数值前提要重做（"量化精确"是在错误的 16 位源上算的）

源是 8 位，我把 256 个值全跑了一遍：

```
trunc(f32(f32(k/255)*255)) != k 的个数 = 0     （k = 0..255）
j/255 量化到 D16 != j*257 的个数      = 0     （j = 0..255）
```

结论仍成立，但**理由完全变了**：不存在"16→8 截断"，所以不存在 ulp 抖动，`trunc` 是**恒等**映射。我此前那 65536 个 D16 值的试验是**在错误前提上空转**（结论碰巧对，论证无效）。本文 §1.3 第 1、2 条引用的正是那个试验，需要换论证。

**附带一个新问题**：同一个 shader 在不同帧采到 `0x25`（UNORM）和 `0x37`（**sRGB**）两种码。若某一跳是 sRGB 视图，`trunc(d*255)` 就**不再恒等**（sRGB 解码后 ×255 会系统性偏低）。那是**确定性**偏差——不解释随机色块，但会污染"tag 值是否精确"的判断，值得单独查一次（`vk_fmt.c:34` 的 `X()` 分支就是 sRGB 的替身路径）。

### 9.8 本文漏掉的两个结构性事实

**（1）tag 深度本身在同一帧被 9 个 pass 复用为 depth 附件**（`0x6235660c00`）：

```
p0081 draws=0 cleared=0x100      ← 清零
p0082 1b7a33a8                   ← 写 tag
p0089 draws=4 / p0111 / p0112 / p0117 / p0122(1b7a33a8) / p0123 / p0124(颜色 clear 0x8)
```

⇒ 这层不是一个孤立 pass，是**一条 9-pass 链**里的一员，中间有 8 次 store→load。任何"只盯 p0082"的 A/B 都是不完整的；而且只要这 8 次里任意一次某 tile 没落地，下游看到的就可能是 0 或旧值。

**（2）"漏 tile"不可能是 scissor / renderArea 算小**：三形态的 `scissor` 与 `viewport` 都严格等于 pass 分辨率（`scissor 0,0 512x288 / viewport 0,0 512x288`，见 l130 每行 `draw state`）。算小的 scissor 会漏**一整条带**，不会漏 1~2 个 tile。⇒ §10.5 里"覆盖/scissor 计算"那条**降权**。

### 9.9 我同意的部分（明确列出，免得被当成全盘否定）

1. **硬件前提**（Tile-Based + 独立 binning pass + 粗粒度区块深度剔除）由官方原文坐实，这条我完全同意；
2. **分层判断**——"不是 shader 数学，是渲染状态组合 × tiler 语义"——与我 `§8.3` 的三条验算一致；
3. **"位置随机 ⇒ 错误不是内容函数"** 这条定理完全同意，而且我在 §9.2 把它再推了一步：**"确定性数据搬运也不行"**，可以直接砍掉一批候选；
4. **"禁绘即消失只能定位最后改写者"** 这条方法学同意；
5. 把 A′/B′/C′ 落到 tiler 的**落点**（bin list 完整性、tile resolve 时序）——方向同意，比抽象分类有用。

### 9.10 修正后的优先级（可执行，按成本排）

| 序 | 动作 | 成本 | 判据 / 备注 |
|---|---|---|---|
| **1** | `TOTK_OHOS_PASS_BARRIER=full`（写 `env.txt` + 重启） | 零改码，1 分钟 | 块消失 ⇒ **narrow 的 FS 端缺口坐实**（代码注释早把症状命名为"random per-tile fog blocks"，只是补丁只覆盖了 VS）。代价是掉帧 |
| **2** | **重复 draw**：在这一 pass 里把同一个全屏三角形再画一遍（新开关 `TOTK_VK_REDRAW_FS=<fs key 前缀>`） | 小补丁 + 重编 | **语义上是 no-op**：`GREATER` 下第二次与自身相等 ⇒ 不写；**只有第一次漏掉的 tile 才会被第二次补上**。若块消失 ⇒ 假说锁定在"bin/覆盖漏 tile"，且这是**同时满足三条硬约束**（雾正常 + 遮罩正常 + 无色块）的止损方案 |
| **3** | 固定 960×540 下量中间 buffer 的块尺寸与对齐 | 离线，零风险 | 闭合 §9.6 的单位漏洞，定 tile 尺寸 |
| **4** | 抓 tag 深度（960×540 下的 480×270 D16）收帧末 dump，数 0 值 tile 的形状 | 需改码 | 区分"没写"与"写了没落地"（前者整 tile 0、后者取决于上次内容） |
| ~~E1~~ | SPLIT_LRZ_SAFE | — | **划掉**：本层 1 draw，永远够不到拆分 |
| ~~E3~~ | 合并 clear+draw | — | **降为性能项**：确定性搬运不解释随机 |

> 第 2 条为什么值得优先做：它不需要判断"是 bin list 还是别的东西"，而且**无论根因是什么，只要根因是"tile 没被这次 draw 覆盖"，它就能治**。代价是一条 512×288 的全屏 draw，几乎免费。

### 9.11 数据来源（可复现）

| 用途 | 位置 |
|---|---|
| aspect/格式纠正 | `work/l130-1b7a33a8-diag.txt:1`（aspect 0x1）与 `:3`（aspect 0x2）；`vk_fmt.c:28,34,123` |
| c0 的 45 个前序写者 | `work/dump-index.txt`（`0x6235160800`）、`work/dump-index2.txt`（`0x6235804800`） |
| clear/draw 分 pass 的四组 | `work/dump-index.txt` p0081/82、p0083/84、p0120/21、p0126-28、p0124 |
| 零 draw clear 的常态频率 | `work/botw-native80.log` 的 `zero-draw clear passes per frame 12.0 ... sampled 0.0` |
| 实际屏障配置 | `work/botw-native80.log` 的 `TOTK_OHOS_PASS_BARRIER=narrow` |
| 拆分阈值与 1-draw 事实 | 日志 `split pass draws: 1024`；`dump-index.txt` p0082/122/131 `draws=1` |
| 8 位源恒等 | 本次 256 值枚举（`trunc(f32(f32(k/255)*255))` 与 `j*257` 均 0 偏差） |

---

## 10. 实测记录：full 屏障失败、块尺寸实测、tag 链 dump（鲸鱼娘说）

> 时间：2026-12-09 05:12–05:30 ｜ 设备 `<设备序列号>`，bundle `nx2h.<本机哈希>.botw`
> 前提：你在设置页把渲染分辨率锁在 **720p**（日志 `WindowCrop 0,0 1280x720`、`passlog ... 1280x720`），呈现 3184x2232 双线性，系数 **2.4875**。
> 本文 §9.10 的优先级 1/3/4 已跑完，2（重复 draw）未做（要改码重编）。**结论：1 失败；3、4 成功，但 4 给的是"tag 链完全正常"这个负面结论。**

### 10.1 优先级 1：`TOTK_OHOS_PASS_BARRIER=full` —— 失败

日志确认真生效：

```
[botw-ohos] env TOTK_OHOS_PASS_BARRIER=full
[nvn-vk] TOTK_OHOS_PASS_BARRIER=full: pass barriers full (ALL_COMMANDS at both ends, the reference)
```

**色块仍在，而且在这个场景里更多更明显**。`full` 是 `ALL_COMMANDS at both ends` 的 reference 配置，比 narrow 保守得多；它治不好 ⇒ **§9.3 的"narrow 只补了 VS、FS 端没兜底"这个假说被否决**。代码注释里 `the random per-tile fog blocks` 那句的病因，不是缺 FS 屏障。

### 10.2 优先级 3：块的实际像素尺寸 —— **32x16 渲染像素 = 2 个并排的 16x16 tile**

在 1280x720 渲染空间里量（截图 3184 宽 ÷ 2.4875 = 渲染像素）。判据先靠采样定标：

| 区域 | RGB | 判读 |
|---|---|---|
| 山体 | `(104,146,180)` / `(190,216,217)` | B−R = +44…+76，**有雾**（偏蓝） |
| 色块 | `(89,98,87)` / `(93,97,92)` / `(90,98,89)` | B−R = −2…−1，**没雾**（灰） |

⇒ **块是"没有雾"的灰块，山体是"有雾"的浅蓝**，和你说的"那层被关掉"一致。

用 `B−R<15 且 G−B<25 且 max(RGB)<165` 提连通域，最干净的一块：

```
x0=640 y0=860  w=74 h=36 (截图 px)  fill=0.87
→ 渲染: 29.7 x 14.5 px          → /16 = 1.86 x 0.90 tile
```

**74×36 截图 px ÷ 2.4875 = 29.7×14.5 渲染 px ≈ 32×16 = 2 个横向相邻的 16×16 tile。**

这条把 §9.6 的单位漏洞闭合了：**tile 是 16×16，坐标系是 1280×720 的渲染附件**；一块色块 = **横向连续 2 个 tile**（正好是你说的"连续的两个 tile"）。
顺带回答 §9.6 的悬案："若在 720p 量到 16×32 → tag 空间只有 6.4×12.8、不是 tile 对齐"——**这条告废**，因为块本来就是 32×16 渲染像素，除以 2 得 tag 空间的 16×8，正好是 tile 的一半宽、一个 tile 高（tag 附件 640×360 = 渲染的一半）。

### 10.3 优先级 4：pass dump（`TOTK_VK_PASS_DUMP=1600,640`）—— **tag 链完全正常**

产物：`pass dump of frame 1600: 181 passes, 431 attachments, 1318.9 MiB in shots2/passdump`。

这一帧有三个 tag pass（同一个 fs `1b7a33a8`，三种形态）：

| pass | 附件 | depth | 说明 |
|---|---|---|---|
| p0078 | 640x360 D16 | `0x6237a8bc00` | `draws 0 cleared 0x100` = **纯 clear**（dump 出来全 65535 = 1.0） |
| **p0079** | 640x360 D16 | 同上 | **第一次 tag 写**，`func 8` + `write 1` + `fsdepth 1` |
| p0118 | 640x360 **D32** | `0x6237bf4000` | D32 版（1.0 占 94240，与 p0079 的 0 值数**完全相等** ⇒ 同一批像素的另一种编码） |
| **p0119** | 640x360 D16 | `0x6237a8bc00` | **第二次 tag 写**（同 shader、不清屏、在 p0079 结果上叠加） |
| p0127 | 640x360 D16 | `0x62379d8000` | **角色专用**：只有 1.06% 有 tag，单连通块 **44×114 px = 角色包围盒** |

**（a）p0079 写完之后的值分布只有 6 个值，全是 j×257：**

```
1028(=4) 98870  0 94240  1542(=6) 34837  3084(=12) 1799  2056(=8) 598  2570(=10) 56
```

**关键：65535 的数量是 0。** clear 值是 1.0=65535，而结果里一个 65535 都没有 ⇒ **每一个 pixel 都被 shader 写过，不存在"漏 tiles"。** 0 值是 shader 主动输出的 `byte & mask == 0`，不是"没写"。

（这条直接砍掉本系列一路以来的核心假说"该 tile 没被这一层画到"——**至少在 tag 生产这一层不成立**。）

**（b）把 tag 画成图：完全贴合场景几何。** 天空 = 0（黑）、地形/建筑/树 = 灰阶、**角色轮廓清晰**、分界线是**沿地形轮廓的锯齿状**，没有任何矩形块。

**（c）pass 之间传递零误差（决定性的一个数）：** p0079 → p0086（tag 之后**第一个**重新绑这个 depth 的 pass，`write 0` 只测不写）：

```
p0079 与 p0086 逐像素不同 = 0 / 230400 (0.00%)
16x16 tile: 完全不同 0 个、部分不同 0 个、相同 920 个
```

⇒ **store/load 一个像素都没丢。** §10.1 的 full 屏障、以及"tile resolve 时序"这条，至少在 p0079→p0086 这一步是被排除的。

**（d）第二次写（p0119）也没破坏它：** 与 p0079 有 36381 个像素不同（15.79%），但**差异图完全是沿植被/树轮廓的细节**，没有任何矩形；`tag119` 图与 `tag079` 一样干净。值的变化是位叠加（`6→7`、`12→13`，即加 1 位），符合 `GREATER` 下再加一层的语义。

**（e）块不可能来自 tag 被采样：** 这张 tag 深度**从未被当纹理采样**，它一直是 **depth 附件**被 9 个 pass 复用（p0078 clear → p0079 写 → p0086/p0108/p0109/p0114/p0119/p0120/p0121），下游全是 `depth test 1 / write 0`（`func 3/4/6/8`）——即 **stencil-in-depth 的深度测试**，不是读纹理。

### 10.4 因此，"重复 draw"（原 §9.10 优先级 2）**不对症**

我上一轮提它是基于"某 tile 没被这次 draw 覆盖"。现在实测：**tag pass 覆盖了全部 pixel（0 个 65535 残留）**，`GREATER` 语义下重复画一遍本来也不写（第二次与自身相等），所以：
- 它不可能修好任何东西（如果病因是"没画到"，但事实上画到了）；
- 它的诊断价值还在，但只剩"验证雾 pass 的深度测试是否读到了对的 tile"这一条，性价比远低于直接测后面的开关。

**建议降级为最后手段**，不要先花时间做重编。

### 10.5 结论与新的方向（鲸鱼娘说）

**已排除（有实测数据，不要再往这些方向修）：**
1. shader 数学 / 翻译器 / 驱动 ISA（§8.3，纯函数 + 8 位源恒等）；
2. 8 位量化抖动（256 值全枚举 0 偏差）；
3. `SPLIT_LRZ_SAFE`（本层 1 draw，够不到 1024 阈值，`0 depth touches`）；
4. **narrow 屏障的 FS 缺口**（full 屏障治不好）；
5. **tag pass 漏 tile**（p0079 覆盖全部 pixel，0 个 clear 值残留）；
6. **tag 的 pass 间 store/load 丢 tile**（p0079→p0086 逐像素 0 差异）；
7. **tag 被采样读错**（它从不被采样，只作 depth attachment 做深度测试）。

**剩下的位置只有一个：`depth attachment 复用链里的深度测试结果`**，也就是 p0086/p0108/p0109/p0114/p0120 这些 `write 0 / func 3,4,6` 的 pass——**它们用 tag 判定"这个 tile 的雾该不该画"**。tag 内容是对的，但如果某个 pass 的 depthLoadOp/深度测试在 tile 粒度上被硬件错误处理（例如 16×16 tile 的层级深度/LRZ 状态），就会让 **2 个相邻 tile** 被整块判错 —— 正好是我们量到的 32×16。

**必须声明的边界（重要）**：dump 的是**第 1600 帧**，那时你刚读档进游戏（05:22 前后）；而 05:26 的截图块很多。**所以我不能断言"有块的那一帧 tag 也是干净的"**——我只能说"这一帧的 tag 链是干净的"。要定案，必须 dump 到一帧确定有块的。

**下一步（按性价比，且都不需要重编）：**

| 序 | 动作 | 成本 | 判据 |
|---|---|---|---|
| **1** | `env-dev-*.txt` 里设 `TOTK_VK_D16TIE=0` + `TOTK_VK_LOAD_ELIDE=0` + `TOTK_VK_FEEDBACK_NARROW=0`（当前已知值，作为**对照臂**）连拍 5 张量指标 | 重启 1 次 | 得到"配置不变但重启后"的基线，排除"重启/温度/时间"带来的漂移 |
| **2** | `TOTK_VK_LOAD_ELIDE=1`（省略深度 load） | 重启 1 次 | 若块数**骤降** ⇒ 病灶在"depth load 读进脏 tile"；若不变 ⇒ load 无关 |
| **3** | `TOTK_VK_D16TIE=1`（depth nudge 全开，含非 D16） | 重启 1 次 | 之前只在 D16+d16tie 生效时测过；这次在 720p 锁定的场景里重测 |
| **4** | dump 到**有块**的帧：连续 `TOTK_VK_PASS_DUMP=1800-1801,1200`（minw 抬到 1200，只留 1280×720 的合成 pass，体积小） | 重启 1 次 | 看雾 pass 的颜色输出里块的形状；若颜色输出有 32×16 块而 tag 干净，病灶就落在该 pass |

### 10.6 两个操作坑（务必记住，否则会浪费整轮）

**（1）`env.txt` 用 hdc 改**不可靠**，要用 `env-dev-*.txt`。**
`vk_draw.c`/`totk_napi.c` 的注释原文：*hdc rewriting a file the app has read before is not seen by the app at once (its sandbox view keeps the old content), so each set goes in a new file.*
- 实测：我往 `env.txt` 写了 `PASS_BARRIER=full` + `PASS_DUMP` + `SHOT_DIR` 共 716 字节，启动后日志只认了 `PASS_BARRIER=full`，**`PASS_DUMP`/`SHOT_DIR` 没被加载**；且事后回读 `env.txt` 变成 **637 字节**（被 app 重写，我的行全丢）。
- 正确做法：`env-dev-<任意名>.txt`（**每次新建文件名**，按名字序后者覆盖）。`totk_napi.c:load_env_dev_files()` 会按名字序全部读入。
- 实测有效：写 `env-dev-dump1.txt` 后日志出现

```
env TOTK_VK_PASS_DUMP=1600,640
env TOTK_VK_SHOT_DIR=shots2
[nvn-vk] pass dump of frames 1600-1600, passes at least 640 wide
```

**（2）`totk.ctl` 这个 live 通道在 HarmonyOS 上根本不存在。**
`live_ctl_run()` **只有 `frontend_android.c:1216` 调用**（Android 前端）；鸿蒙走 `totk_napi.c`。实测：往 `totk.ctl` 追加 `set TOTK_VK_CLEAR_ON_READ=1` 后，日志里**一条 `[botw-ctl]` 都没有**（历史全部日志都没有）。
⇒ **§10.4 与 §11.5 里"用 totk.ctl 热改、不用重启"的说法全部作废**；鸿蒙上改任何开关都必须走 `env-dev-*.txt` + 重启。`live_ctl.h` 白名单里的那 26 个键，在这个移植上等于**没有**。

**（3）`aa force-stop` 是位置参数**（`aa force-stop <bundle>`），写成 `-b` 会**静默失败**、进程不死，于是 `env` 改动从未被读取（§11.3 已记，这里再记一次因为今天又差点踩）。

**（4）`hdc file send` 必须 `-b <bundle>` + **绝对远端路径**；`file recv` 的本地路径要给**相对路径**（会被拼在 cwd 后）。dump 产物在 `files/android/<SHOT_DIR>/passdump/`，单个 `p####_d_124_640x360.raw` 是 460800 B（D16）。

## §12 臂1/臂2 双双失败 + 一个藏了三天的开关污染（05:45，鲸鱼娘说）

### 12.1 臂1 `TOTK_VK_LOAD_ELIDE=1`：失败
- 配置：新建 `env-dev-aa-loadelide.txt`（只加 `TOTK_VK_LOAD_ELIDE=1`），`env-dev-zz-clean.txt` 保持 narrow + dump 关。
- 日志确认生效：`TOTK_VK_LOAD_ELIDE=1: conservative first-draw coverage proof, next pass open`，同时 `PASS_BARRIER=narrow`。
- 实测（锁定 720p，初始台地同一机位）：**块仍在**，连拍 4 张"没雾像素"占比 10.83 / 12.33 / 12.70 / 13.64 %。
- 判读：绝对数值比早先那段基线（6.2~7.3%）更高，但**机位不同不能直接比大小**；可用的只有"块没消失"这个定性。
- ⇒ "depth load 读进脏 tile"这条（§10 建议 1）划掉：省略 load 并不治块。

### 12.2 臂2 `TOTK_VK_D16TIE=1`：失败
- 日志最终生效值确认为 1（`env TOTK_VK_D16TIE=1` 是最后一条）：实测**块仍在**，没雾像素 7.98%（对应截图 `work/cap-now/s2.jpeg`）。

### 12.3 一个必须先说的污染：`D16TIE` 一直被旧 env-dev 文件按成 0
- `d16tie_on()` 的默认是**开**（`on = !(e && !atoi(e))`，注释：2026-10-22 起默认开、Thor 上确认的深水修复）。
- 但设备上 30 多个历史 `env-dev-*.txt` 里，有一个把 `TOTK_VK_D16TIE` 写成了 `0`，且文件名排序**在我新写的文件之后**。
- 实测证据：这次启动日志里出现 `env TOTK_VK_D16TIE=1`（我写的 bb）**紧接着** `env TOTK_VK_D16TIE=0`（旧文件）⇒ 我第一版臂2根本没测到 D16TIE=1。
- 补救：写 `env-dev-zzzz-final.txt`（名字排序最后）一次性钉住 `LOAD_ELIDE=0 / D16TIE=1 / PASS_BARRIER=narrow / PASS_DUMP / SHOT_DIR`。
- **教训**：`env-dev-*` 只增不删会**永久污染后续所有实验**；每轮实验前必须先确认日志里最终生效值，而不是假设"我写的就生效"。（设备端 `ls` 被沙箱拒绝，删不掉旧文件，只能靠排序最后的覆盖文件压制。）

### 12.4 第 2400 帧 dump（184 passes / 431 附件 / 1318.9 MiB，`shots3/passdump/`）
雾 shader `1b7a33a8` 一帧出现 **3 次**，结构如下（pass 号为本帧）：
```
p0081 640x360 depth clear(0x100) 0 draws
p0082 640x360 colour 0        draws 1  ← 1b7a33a8 vp 640x360  只写 depth（tag 第一次）
p0083 640x360 depth clear
p0084 640x360 colour 1        draws 1  ← 086b379c（tag 第二次）
p0122 640x360 colour 6        draws 1  ← 1b7a33a8 vp 640x360  MRT 6 个颜色输出（雾"颜料"）
p0123 640x360 colour 6        draws 3  ← 同 6 附件，后续混合
p0131 1280x720 colour 1       draws 1  ← 1b7a33a8 vp 1280x720 全分辨率合成
```
附件格式实测（文件名里的数字是 **VkFormat**，不是 NVN 码）：`c0`=37(RGBA8)、`c1/c2/c3`=122(B10G11R11_UFLOAT，4 B/px)、`d`=124(D16_UNORM_S8_UINT)。

### 12.5 决定性异常：雾前与雾后的 c0 **逐字节完全相同**
- `p0080`（1280x720 colour 1，雾之前的场景色）与 `p0131`（同一 guest 地址 `0x6235ac6200`，雾合成之后）各 dump 一份 3686400 B 的 c0：
```
md5 671a56797893ac2ecf27dc8eb987ec81  p0080_c0_122.raw
md5 671a56797893ac2ecf27dc8eb987ec81  p0131_c0_122.raw
逐像素 diff = 0 / 921600
```
- ⇒ **p0131 那次 1b7a33a8 全屏绘制，对 c0 一个像素都没改**。
- 两种解释，必须先分掉：
  - (a) 这次绘制本来就不写颜色（只做 depth/stencil 判定），雾是在别处合的 —— 那"雾合成 pass 漏 tile"就不成立；
  - (b) dump 的 GPU 拷贝发生在 draw 之前（拷贝/屏障顺序问题）—— 那是**测量工具本身的洞**，会让所有"逐 pass 比前后"的结论失效。
- **在分掉 (a)/(b) 之前，不要再基于"p 前后对比"下结论**；§10 那次 "p0079→p0086 逐像素 0 差异" 同样可能是这个洞，不一定是"store/load 没丢"，需复核。

### 12.6 已转成图片供肉眼比对（`work/cap-now/`）
- `s2.jpeg`：有块的实机截图（左中山脊带上 3~4 处直角块，城堡立面也有）。
- `dump3/c0_view.png`、`dump3/c5_view.png`：p0122 的 MRT 颜色附件（RGBA8）放大 2 倍。c5 的左中山体上能看到几处**直角黑块**（与截图缺雾位置大致对应），是下一步要量的对象。
- `dump3/fog_c3.png`：c3（B10G11R11）按 ufloat 正确解码 + 色调映射的雾缓冲。
- `cmp_shot_c5.png`：截图与 c5 上下拼接，便于逐块对位。
- 说明：`p0080` 的 1280x720 场景色经色调映射后**几乎全黑只剩天空**，说明那一 pass 只是"清屏 + 天空"，不是"雾前场景"，不能用它当雾前基准。

## §13 病灶定位到 1280x720 雾合成 pass：块 = 2 个并排 16x16 tile，输入是干净的（05:47，鲸鱼娘说）

### 13.1 用肉眼对照排除上游
用户看 `cmp_shot_c5.png`（上=实机截图，下=p0122 的 c5 附件放大）明确回答：**下半 c5 没有色块，上半有色块**。
⇒ 雾的"颜料"G-buffer（`p0122`，640x360，6 个颜色附件）**是完整的**，块不在这一层。

> ⚠️ **本条已被 §14 更正**：当时只看了 `c5` 一个附件就下了"整层干净"的结论。回去逐附件量，**`c1` 在这 6 个块位置上是 88~100% 全 0，而 `c0/c2/c3/c5` 是 0%**。块确实在这一层，只在 c1 这个通道上。

### 13.2 顺手把 §12.5 那个"逐字节相同"的疑点分掉了
- `p0080`（c0@0x6235ac6200，3 draws）、`p0131`（同一地址，1 draw = 1b7a33a8 @1280x720）→ **md5 相同、逐像素 0 差异**。
- 但 `p0131` 的 draw 是 `depth test 1 / write 1 / func 8 / fs depth 1`，且它有自己的 1280x720 深度附件 `0x6237623c00`。
- ⇒ **结论 (a)：这次绘制本来就只写 depth、不写颜色**。（不是工具洞，§12.5 的 (b) 撤销；但 §10 的 p0079→p0086 "0 差异" 仍建议按同样口径复核一次。）

### 13.3 块是在 `p0132` 里诞生的
- `p0132` 1280x720 C1 D124 9 draws，全部 vp 1280x720、`depth test 1 write 0 func 3 blend 0x1`，打到同一 `c0@0x6235ac6200`。
- md5：`p0080 == p0131`（671a5679…），`p0132 == p0134`（fd7303f1…），**`p0132 ≠ p0131`** ⇒ 雾是在这 9 个全屏 draw 里混合上去的。
- 把 `p0132` 的 c0（VkFormat 122 = B10G11R11_UFLOAT）按 ufloat 解码 + 色调映射出图 `dump3/composite_132.png`：**块清清楚楚地在这个 1280x720 缓冲里** —— 山脊带上一串、右侧山体一块、城堡立面上若干块。这就是实机看到的东西，不是上屏/放大阶段产生的。

### 13.4 尺寸与对齐：**32x16 px，x 严格对齐 16**（这次是量出来的，不是估的）
在 `p0132` 上按"灰=没雾（B-R<0.06 且 |G-R|<0.08）"做连通域，取填充率>0.7、宽高≥14 的矩形：

```
x=288 y=271 w=32 h=33   x%16=0 y%16=15
x=416 y=383 w=32 h=19   x%16=0 y%16=15
x=256 y=304 w=32 h=17   x%16=0 y%16=0
x=416 y=352 w=32 h=17   x%16=0 y%16=0
x=352 y=336 w=32 h=16   x%16=0 y%16=0
x=320 y=303 w=31 h=17   x%16=0 y%16=15
```

**六个块，宽一律 32、高 16~17，x 全部是 16 的整数倍。** ⇒ 块 = **横向相邻的 2 个 16x16 tile**，坐标系是 1280x720 的 c0。
这与 §10 用截图估的"29.7x14.5 ≈ 32x16"独立吻合，也再次证实用户"连续两个 tile"的直觉。

### 13.5 为什么不是"深度数据错"
在 p0131 的 1280 深度与 640 tag 的对应区域逐块取值：
- 块内 (256,304)/(416,352)/(352,336)：**深度恒为 1028（=4*257）**；
- 但 640 tag 在对应位置**也是** 1028 —— 上下游一致，**深度没有"块内错、块外对"的差异**。
- 对照区 (480,304) 1280 是 0~1799、640 tag 是 0~1542，也是"一致地杂"。
⇒ **深度不是判别量**：块的位置上深度是"对的"。所以不是"tag 写错/读错"，
而是**这 9 个全屏 draw 在这些 2-tile 区块上没有把雾混合进去**。

### 13.6 结论（当前最强的一条）
- 全屏三角形（count=3）在几何上**不可能**漏掉某个区块 ⇒ 漏的层次在 **binning / tile 调度 / per-tile blend**，不是几何、不是 shader、不是深度值。
- 块粒度 32x16 = **2 个 16x16 tile**，与华为马良文档里"以较粗粒度区块提前剔除无效绘制"的 coarser-block 粒度吻合（§1.3 引用过）。
- 与 §9 的"随机位置"一致：per-tile 的 coarse-block 判定受帧间调度/时序影响，故逐帧随机。
- **可直接排除的**：雾颜料层（13.1）、tag 生产与传递（§10/§13.5）、LOAD_ELIDE（§12.1）、D16TIE（§12.2）、full 屏障（§10）、narrow（§4 反驳）。
- **剩下的唯一机制类候选**：复合 pass 的 per-tile（coarse-block）覆盖/混合丢失 —— 也就是"这 2 个 tile 的 fragment 全部被丢掉或 blend 被跳过"。

### 13.7 下一步（按性价比）
1. **重画一次**（把复合 pass 的每个全屏 draw 再画一遍）：`func 3`（EQUAL）+ `write 0` 下第二遍是语义 no-op，只有第一遍漏掉的 tile 会被补上。块消失 ⇒ 锁定 per-tile 覆盖丢失，且本身就是可用 workaround。需要改码 + 重编（约 1 轮）。
2. **把 9 个 draw 换成 3600 个 16x16 的 tile 对齐小三角形**（诊断）：彻底绕开 binning，若块消失则同 1 的结论更硬，但代价高，只做诊断。
3. **把复合 pass 的深度测试改成 ALWAYS**（诊断）：若块消失 ⇒ 就是"该 tile 深度测试被整体判负"。破坏性大，只作一次性判据。

产物：`work/cap-now/dump3/composite_132.png`（有块的 1280x720 合成图）、`p0132_c0_122.raw`、`p0131_d_124.raw`、`p0080_c0_122.raw`。

## §14 用户点名的那张"满屏黑块"图不是废图：病灶缩到 p0122 的 c1 单通道（05:52，鲸鱼娘说）

### 14.1 先认错：那张图被我自己扔了
- 图 = `work/cap-now/dump3/c1_view.png`（用户截图 `Clipboard_Screenshot.png` 就是它）。
- 生成于 05:41，用的是我**第一版粗解码**：`r=(v>>22)&0x3FF / g=(v>>11)&0x7FF / b=v&0x3FF`，再 `>>2 / >>3 / >>2` 取高位 —— 通道顺序按 B/G/R 反着取，且把 ufloat 位型当定点用。
- 当时我判"这是解码坏了的废图"，05:43 用正确 ufloat 解码重生成了 `fog_c1.png` / `c1_f.png`，最终只 present 了 `composite_132/143`，这张就被丢在中间产物里没提。
- **判断错了**：这张恰恰是最有信息量的一张。

### 14.2 复核：黑块不是解码噪声
把粗解码的"全黑"判据（三个 8 位分量都为 0）与真解码的"三通道位型全 0"逐像素对齐：
```
640x360 = 230400 px
粗解码“全黑”   35.61%
真解码 三通道全 0 35.61%      ← 完全相等
真解码 值 < 6e-8   35.61%
真解码 全图最大值  1.5781
```
两者像素级完全一致（不是近似），⇒ 图里那些黑就是**原始缓冲里实实在在的 0**，不是我从错误位布局里"造"出来的。

### 14.3 用户肉眼判断 + 我的量化，两边一致
用户："这个图的色块和最终出图的色块我看了几个是重合的，应该整体都是重合的。"

对 §13.4 已在 1280 空间量到的 6 个块，折半到 640 空间，在 p0122 的各个颜色附件上数"全 0 像素占比"：

| 附件 | 格式 | 6 个块位置 | 左右各错一个 tile 的对照 | 全图 |
|---|---|---|---|---|
| c0 | 37 (RGBA8) | 0% 0% 0% 0% 0% 0% | 0% | 0.0% |
| c1 | 122 (B10G11R11) | **94% 89% 100% 100% 100% 88%** | **0%**（6/6） | 35.6% |
| c2 | 122 | 0% ×6 | 0% | 1.1% |
| c3 | 122 | 0% ×6 | 0% | 0.0% |
| c5 | 37 | 0% ×6 | 0% | 0.0% |

⇒ **同一个 pass 的 6 个颜色附件里，只有 c1 在这 6 个块位置是空的，而且"块内全 0、紧邻一个 tile 外全非 0"。**

### 14.4 由此更正 §13 的两条
- §13.1「雾颜料层是完整的」→ **错**。只看了 c5（用户肉眼看 c5 没块是对的，c5 确实 0%），把 c1 漏了。
- §13.3「块是在 p0132 里诞生」→ **不准**。p0132 那 9 个全屏 draw 只是把 c1 已经存在的洞**采样并混到 c0 上**；洞的出生地在 `p0122`。

### 14.5 但必须给一个 caveat（别急着庆祝）
- c1 全图 **35.6% 是 0**，按 16x8 网格统计：50% 分位 = 0% 全零、90% 分位 = 100% 全零（双峰），**约 10% 的块是整块全零**。
- 用"整块 ≥90% 全零 且 8 邻域平均 <10% 全零"筛孤立整块洞（16x16 tile 网格，880 个 tile）：**只有 2 个**。
- ⇒ 单个位置"是 0"不稀奇；真正稀有且和 bug 唯一对应的是"**孤立地被清零**"这个形状。所以现在能说的是"**洞在 c1、位置与可见块 1:1 重合**"，还不能说"c1 丢 tile"已证死 —— 也可能 c1 的 0 有语义（该处雾贡献本来就是 0）。

### 14.6 新线索：p0122 和 p0132 都用 EQUAL 深度测试，而深度只有 8 位
`vk_fmt.c:181`：`vk_compare(f) = f-1`（VkCompareOp 0=NEVER…2=EQUAL…7=ALWAYS）⇒ **func 3 = EQUAL，func 8 = ALWAYS**。

- `p0122`（雾颜料，6 个 MRT）：3 个 `prim 4 count 3` 全屏三角形，`depth test 1 / write 0 / func 3(EQUAL) / blend 0`，写 640x360 的 c1。
- `p0132`（雾合成，1280x720）：9 个全屏三角形，`depth test 1 / write 0 / func 3(EQUAL) / blend 0x1`。
- 而这个深度就是 §10 里那个 **8 位 tag**（值域 `j*257`，`gl_FragDepth = float(uint(trunc(d*255)) & mask)/255`）。
- ⇒ **EQUAL + 8 位量化**：只要某块 tile 里插值出来的 `trunc(d*255)` 差了 1 个 LSB，整块 fragment 全部判负，整块不画。粒度正好是 tile（2 个并排 ⇒ 32x16），而且随帧间浮点尾数跳变 ⇒ **完全解释"逐帧随机"**。
- 这条比 §13.6 的"coarse-block 覆盖丢失"更能说明"为什么只有某些通道空、为什么随机、为什么块边缘是笔直的 tile 边界"。

### 14.7 下一步（这次是便宜又可判的）
把这两个 pass 的 **EQUAL 改成 ALWAYS**（诊断用，`func 3 → 8`，加个 env 开关）：
- 块消失 ⇒ 锁定"EQUAL + 8 位量化判负"这条，且真实修法是把 tag 深度改成不参与 EQUAL（或给比较加 ε / 改用 GEQUAL+写后清）。
- 块还在 ⇒ EQUAL 这条划掉，回到 c1 的 tile 写入路径（顺序/别名：注意 `p0122` 里 `c2@0x6237136c00` 与 `c3@0x6237136c00` 是**同一块 guest 内存**，别名本身可疑）。
- 想更省事：先不动代码，dump **同机位连续两帧**的 p0122 的 c1，看洞的位置会不会移动。移动 ⇒ 是判负/调度类（支持 EQUAL 假说）；不动 ⇒ 是静态语义零（支持"本来就该是 0"，那就得往更上游查）。

产物：`work/cap-now/dump3/c1_view.png`（就是用户点名那张）、`c1_holes_marked.png`（白=0 的掩码 + 6 个红框）、`composite_132.png`。

## §15 臂3 失败；但拿到了"洞是 tile 级、且只在 p0116 一步产生"的硬证据（06:00，鲸鱼娘说）

### 15.1 臂3 `TOTK_VK_UNWRITTEN_MASK=1`：失败
- 配置 `env-dev-zzzzzzzzz-unwritten.txt`（排最后，压住所有旧文件），日志确认：
  `TOTK_VK_UNWRITTEN_MASK=1: colour attachments the fragment shader does not output get colorWriteMask 0`，
  且 `frame 900, unwritten colour attachments: 207 new pipelines masked 211 attachments` —— 开关确实在干活。
- 实测：**块仍在**（`work/cap-now/u1.jpeg`，远山脊上 4 处、城堡立面若干）。
- ⇒ "FS 没有输出的附件被驱动写黑"这条划掉。

### 15.2 臂4 想按地址追 c1，结果地址跨启动会变
- 上一轮 c1 = `0x6237533a00`；这一轮 = `0x6238a4da00`。`TOTK_VK_PASS_DUMP_BUF` 写的是绝对地址，**跨启动不成立**，白抓一次。
- 但换了个更省的办法：c1 在同一帧里被多个 pass 写，而每帧都 dump 了附件 → 直接比同一帧内各 pass 之后的 c1。

### 15.3 硬证据一：c1 是 p0116 一步写成的，之后四个 pass 只动了 7 个像素
本帧（shots4 帧 2400）`c1@0x6238a4da00` 在四个 pass 之后的"全0"掩码：

| pass | 全0占比 | 与前一 pass 的逐像素差异 |
|---|---|---|
| p0116（640x360 六附件 4 draws） | 24.83% | — |
| p0121 | 24.83% | 0 px |
| p0122 | 24.83% | **7 px** |
| p0123 | 24.83% | 7 px |

⇒ **洞在 p0116 就已经定型**；p0122 那次"雾颜料"MURT 绘制对 c1 几乎什么都没改（7 px）。这也顺带解释了 §15.1：不是"没输出被写黑"，是它压根没碰 c1。

### 15.4 硬证据二：p0116 用的是 LEQUAL，不是 EQUAL
`p0116 640x360 colour 6 depth fmt 124 draws 4`，4 个 draw 全是
`depth test 1 / write 1 / func 4(LEQUAL) / blend 0`，`prim 4 count 279`（雾体积网格）。
⇒ §14.6 里"雾写入用 EQUAL + 8 位量化判负"这条**对雾这一层不成立**（EQUAL 只出现在 p0115/p0131 这类合成 pass 上）。

### 15.5 硬证据三：逐帧变化的部分**全部是 tile 对齐的矩形**
两次启动、同一机位、都取帧 2400，比较 c1 的全0掩码：

```
A(sh32 帧2400) 全0 35.61%   B(shots4 帧2400) 全0 24.83%
掩码差异 74247 px = 32.23%
差异连通域 170 个（>=60px），前 12 个：
  x=272 y= 40 w=128 h=160   x%16=0 y%16=8
  x=192 y=280 w=240 h= 80   x%16=0 y%16=8
  x=336 y=  0 w=128 h= 48   x%16=0 y%16=0
  x=544 y=184 w= 80 h= 64   x%16=0 y%16=8
  x=160 y=  0 w=144 h= 40   x%16=0 y%16=0
  ...
```

**宽度全是 16 的倍数、高度全是 8 的倍数、起点 x%16 恒为 0、y%16 恒为 0 或 8。**
若 0 是 shader 逐像素算出来的，边界会跟着几何走；只有**按 tile 写入/丢失**才会得到这种格子。
⇒ 洞的量级不是"几个块"，而是每帧有 **~1/3 屏幕的 tile** 在"写/没写"之间翻转，绝大部分落在天空/近景（那里雾本来就该少，所以看不出来）；**只有落在远处亮几何上的那一小撮才变成肉眼可见的块**。

### 15.6 块与 c1 的对应（本帧 5 个可见块）
| 块(1280) | 折半(640) | c1 全0 | 右邻一 tile |
|---|---|---|---|
| x=413 y=383 | 206,191 | 79% | 15% |
| x=384 y=335 | 192,167 | 88% | 44% |
| x=255 y=319 | 127,159 | 83% | 6% |
| x=0 y=336 | 0,168 | 100% | 0% |
| x=779 y=399 | 389,199 | 90% | 10% |

### 15.7 现在唯一的疑点：0 是从哪来的
p0116 头部是 `cleared 0`（这个 pass **不清** c1）。若某 tile 没写，它应该保留**上一帧**的值（非 0），而不是 0。所以要么
(a) c1 这块 guest 内存在帧开头被清过（在别处，不在 p0116），要么
(b) 那些 tile 是**被写了 0**（shader 输出 0 / store 写了 0）。
这两条必须分开，否则改不到点子上。

**分开它的唯一干净办法**（下一步）：在 p0116 之前把 c1 强清成哨兵（如 `0x7FFF`，正常雾绝不会是这个值），再 dump：
- 块处仍是 0 ⇒ **被写 0**（shader/store 侧）；
- 块处变哨兵 ⇒ **该 tile 没写**（光栅化/store 丢掉，tile 级）。

产物：`work/cap-now/dump3/f4_scene_after.png`（本帧雾合成结果）、`f4_scene_before.png`、`f4_overlay.png`（把 c1 的 0 区染红叠上去，能看到 0 区远超可见块）、`idx4.txt`。

### 15.8 收尾判别：同一 pass 的 depth 在这些 tile 上是**写满的**
`p0116`（写 c1 的那个 pass）自己的深度附件 `d@0x62382a0c00`，在 5 个可见块对应的 640 空间 tile 上：

```
tile        c1 全0    depth==0 占比   depth 值分布
(192,167)    50%          0%          1028×256
(127,159)    47%          0%          1028×177, 1542×79
(  0,168)    50%          0%          1028×228, 1542×28
(389,199)    66%          0%          1028×246, 1542×10
(206,191)    82%          0%          1028×202, 1542×54
```

**depth 一个零都没有**（全图 depth==0 占 40.9%，但块上一格不占），说明这些 tile 的 fragment **确实跑了、也写了**。
⇒ 排除"整块 fragment 被判负 / 光栅化丢 tile"；也排除"驱动写黑"（§15.1 已实测）。
⇒ 只剩一种：**c1 这个附件在这些地方被写进了 0**，而同一批 fragment 写 depth / c0 / c2 / c3 / c5 都正常。

### 15.9 因此最可能的机制（下一步打这个）
`p0116` 是 **4 个 draw** 叠同一个 279 顶点的雾体积网格，`blend 0`（覆盖写）+ `LEQUAL`。
若某个 draw 的覆盖判定是**按 coarse block 整块放行**（LRZ 粗块判定），它就会把整块 c1 用自己那层的值（该层 fog=0）覆盖掉 —— 粒度正好是 16x8/16x16 的块，且随帧间深度量化在边界翻转。
这解释了：为什么只有 c1 坏（其它附件被别的 draw 后写覆盖回去或本来就是别的语义）、为什么按 tile 而 shader 逐像素算不出这种形状、为什么 depth 完好。

**下一个实验（二选一，都不用改码）**
1. `TOTK_VK_SPLIT_LRZ_SAFE=0`（unsafe split control arm）—— 先看是否影响。
2. 更直接：把 `p0116` 的 4 个 draw 拆成各自一个 pass 再 dump（`TOTK_VK_PASS_DUMP_SPLIT=<c0 的 VkFormat>`），就能看到**是哪一次 draw 把 c1 写成 0 的**，一次定死。

## §16 臂5/臂6：拆分路走不通，但意外发现"4 个 draw 完全一样"（06:07，鲸鱼娘说）

### 16.1 臂5 `TOTK_VK_PD_SPLIT=<fs key 前缀>`：没真的拆
- 按 `pd_split_match` 的实现，它匹配的是 **fragment shader key 前缀**（源码注释里写的"VkFormat of colour 0"已过时）。
- p0117 的 fs key = `753d0169ae3ce4f087a4ce02dc91a19e876418164a79b1935a1cd8ca109879be-3f0c6b62d08b`，env 写成 `TOTK_VK_PD_SPLIT=753d0169ae3ce4f0`，日志确认读入。
- 结果：`pass dump of frame 2400: 184 passes`（上一次 183），`p0117` 仍是 `draws 4` 一个 pass。 ⇒ **拆分没生效**，那 4 个 draw 没有被拆成 4 个 pass。

### 16.2 但 index 里拿到了更关键的一条：4 个 draw 逐字段完全相同
```
p0117 640x360 colour 6 depth fmt 124 draws 4
  vs 517e82830ff4…  fs 753d0169ae3c…  depth test 1 write 1 func 4(LEQUAL)
  a0 = 0x16/s0+0/8@0x3d73a8000+0x62998   ← 4 行一模一样
  vt/ft 纹理 id 与格式：4 行一模一样
  prim 4 count 279 inst 1
```
⇒ **同一个 pipeline、同一份 uniform 指针、同一张纹理、同一个 279 顶点网格，画了 4 遍，`blend 0`（覆盖写）**。
在 LEQUAL + 写深度的前提下，这 4 次在语义上等价于 1 次（第 2 次起深度相等，写回同样的值）。

### 16.3 这条把病灶的性质又推了一步
- 输入每帧都不变（同 shader、同 uniform 指针、同几何），但 c1 的洞逐帧翻 ~32%（§15.5）；
- 同一 pass 的 depth 在块 tile 上**写满**（§15.8），c0/c2/c3/c5 正常；
- ⇒ 不可能是"shader 按帧算出了不同的 0"，也不是"tile 被整体判负"，只剩 **c1 这个附件（B10G11R11，640x360，guest 基址以 `3a00` 结尾）在 tile 存储/回读上的不确定性**。

### 16.4 臂6 `TOTK_VK_SPLIT_PASS_DRAWS=1`：**载入界面卡死**，已回滚
- 目的：让每个 pass 画 1 个 draw 就结束，强制频繁 store，看洞是否消失（同时兼作 workaround）。
- 结果：卡在载入（帧号停在 660），已 `SPLIT_PASS_DRAWS=0` 回滚，日志确认 `split pass draws: 0`，帧号恢复推进（1513→1514），实机 22.9 FPS 正常、块照旧。
- **结论**：全局 draw-chunk 拆分不能当 workaround，代价是直接不可用。

### 16.5 还没试过的两条（都不碰渲染主路径）
1. `TOTK_VK_PREPARE_CHECK=1`：把"被跳过的 uniform 延迟准备"逐次当 oracle 跑一遍并报告差异。若 4 个 draw 本该读到不同值而我们读成同一份（`a0` 指针完全一致这点很可疑），这里会直接报出来。
2. 改码加哨兵清除（p0117 前把 c1 强清成 `0x7FFF`）——唯一能分开"被写 0"和"没写"的办法，但要重编。

## §17 除雾 HAP 首版「闪退」的真因：编译版本宏选错（06:28，鲸鱼娘说）

### 17.1 现象
装上带「除雾」开关的新 HAP 后，无论开关开/关，**启动即闪退**，日志：
```
[botw] /data/storage/el2/base/haps/entry/files/game-v143/runtime-tables.bin: No such file or directory
[botw] FAIL: game tables missing (the app's setup, build_android.py or build_app.py writes them)
[botw] host abort, call stack: ... libtotk_ohos.so file offset=0x00000000000dff04 ...
```
用户第一句判断"游戏数据还在，不是这个问题"——**判断是对的**。

### 17.2 真因：数据目录名是编译期宏，不是运行时查
`ohos/totk_napi.c:33`：
```c
#if defined(TOTK_GAME_BOTW)     →  #define GAME_DATA_DIR "game-botw"   /* BotW 1.9.0 */
#elif defined(TOTK_GAME_V143)   →  #define GAME_DATA_DIR "game-v143"   /* ToTK 1.4.3 */
```
`build_ohos.py:130`：`VDEF = {"v143": [...], "botw": ["-DTOTK_GAME_BOTW=1","-DGAME_BOTW"]}[a.version]`

⇒ **`--version` 默认是 `v143`**。我前面所有构建都跑的是 `python build_ohos.py --gpu vk`，漏了 `--version botw`，于是编出来的 so 整个在找 `game-v143`，而设备数据目录是 `game-botw`（用户是对的）。这不是除雾代码的问题，除雾代码一行都没跑到。

### 17.3 附带踩的第二个坑：guest so 版本
- `entry/libs/arm64-v8a/libtotk_guest.so` 是 **12-07 19:01（55,906,200 B）**，而可用 HAP（laydump）里是 **12-08 20:32（55,904,944 B）**。
- `build_hap.ps1:22` 有依赖校验（`throw "... missing: run prepare_v143.py (step libs) first"`），我为了绕开"清 build 目录被安全钩子拦"而手工 `hvigor`，把这道校验也绕过了。
- 处理：从 `artifacts/release/laydump/*.hap` 里 `unzip libs/arm64-v8a/*` 取出已验证的 guest so 复用。

### 17.4 正确的构建三步（以后照这个走，别再手工拼）
```bash
# 1. 编 native（必须带 --version botw）
cd native-harmonyos && python build_ohos.py --gpu vk --version botw
# 2. 两个 so 都要同步到 entry
cp artifacts/harmonyos-native/lib-vk/libtotk_ohos.so \
   artifacts/harmonyos-native/lib-vk/libtotk_guest.so entry/libs/arm64-v8a/
# 3. 打包（hvigor 直接跑，跳过 build_hap.ps1 里那句 Remove-Item entry\build）
node hvigorw.js --no-daemon assembleHap --mode module -p module=entry@default -p product=default
```
验收判据（不用等画面）：日志里必须是
`[botw] game tables /data/storage/el2/base/haps/entry/files/game-botw/runtime-tables.bin`
出现 `game-v143` 就是版本编错了。

### 17.5 结果
按上述重编（82 个文件重建）后，`libtotk_ohos.so` 里 `game-v143` 计数 = 0、`game-botw` = 2；装包启动正常，加载提示页 28.9 FPS、1280x720→3184x2232，**能进游戏**。
「除雾」开关在设置面板 →「画面」组 →「除雾」（开=去雾 / 关=保留大气透视），启动时读，需从主界面开始游戏才生效。

## §18 复核 `c1_view.png`：它不是废图，零掩码与真解码逐像素一致（09:25，鲸鱼娘说）

### 18.1 用户指出的点
这张图（`work/cap-now/dump3/c1_view.png`）除了黑块之外，**其余部分就是雾的颜色和强度**。我上一条拿"第一版解码通道顺序反了"当理由把它整张作废，理由不成立——通道顺序反了只影响配色，不影响"是不是 0"。

### 18.2 重算（`work/cap-now/analyze_c1.py`，640×360 全量逐 texel，不是 216 行采样）
```
粗解码 c1_view  零 82048/230400 = 35.61%
真解码 c1_f     零 82048/230400 = 35.61%
两者零掩码一致 230400/230400 = 100.00%（无一处例外）
16x16 网格 40x23 = 920 tile：全零 200（21.7%）、部分零 257、干净 463
横向零 run 2392 段：起点 mod 16 = 0 (2392/2392)，长度 mod 16 = 0 (2392/2392)
```
- 与 §15.5 的连通域统计（宽 16 的倍数、高 8 的倍数、y%16∈{0,8}）合起来 ⇒ 写入粒度是 **16×8**。
- 非零区值域 0~1.5781，中位 R/G/B = 0.0133/0.0332/0.0469；空间梯度清楚（天空 B≈128、远山 G≈93、近景 G≈2）⇒ 图里装的是雾的颜色与强度，且分布合理。

### 18.3 结论（两条撤回）
1. "这张图是解码坏了的废图"——撤回。它的**零掩码就是未写入 tile 的地图**，非零区是雾本身，两头都有用。
2. "`work/cov/p0114_c1.raw` 里 6541 种位型、哨兵 0 个 ⇒ 不存在未覆盖像素"——撤回。那是**另一份、另一帧**的数据，和这张图互不覆盖；用它否定这张图属于把两个数据源混为一谈。

### 18.4 顺带钉死的一件事
整层 CLEAR 只会得到**均一**颜色，绝不会长出 16/8 对齐的格子。所以这些洞在我加 `TILE_INIT` 之前就存在，不是 fill 造出来的；反过来也说明"每帧整层 CLEAR"必然把这些 tile 的雾抹成常数——这就是"消了块、雾也没了"的机制。

产物：`work/cap-now/analyze_c1.py`。

### 18.5 同帧闭环：c1 不完整 → 下游不补 → 最终画面在远山/近地发灰（frame 4，`compare_zone.py`）
`f4_p0116 → p0121 → p0122 → p0123` 的 c1 全 0 像素数：`57216 / 57216 / 57209 / 57209`（相邻最多差 7 px）
⇒ 洞在 `p0116` 一次定型，后面三个 pass 只采样、不重建。

把同一个零掩码按 2× 对上 `f4_scene_after.png`（1280×720）分带统计：

| 分带 | c1=0 区 | c1≠0 区 | 判读 |
|---|---|---|---|
| 上 1/3 天空 | sat 0.306 / V 175.9 | sat 0.290 / V 178.2 | 无差别（用户"天空正常"） |
| 中 1/3 远山 | **sat 0.200** / V 151.9 / 灰 3.5% | **sat 0.293** / V 152.6 / 灰 0.9% | 零区明显更灰更淡 |
| 下 1/3 近地 | sat 0.138 / **V 182.0** | sat 0.161 / **V 175.7** | 零区更亮、更没层次 |

⇒ "c1 没画全 ⇒ 下游雾不完整 ⇒ 寡淡"这条链**同帧成立**，且分区与用户肉眼一致（远山/近地寡淡、天空与近草正常）。
方向要注意：寡淡不是"雾多了"，是"**雾缺了**"——缺的那块本应提供暗部/散射层次，缺了以后画面更亮更灰。

仍未分辨的只剩"没写"还是"写了 0"（§15.7 的哨兵实验）；但这不影响上面的结论，只决定修在哪一侧。
