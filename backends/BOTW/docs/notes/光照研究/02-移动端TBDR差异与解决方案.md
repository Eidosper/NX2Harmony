# 02 · 移动端 TBDR 的语义差异、已知坑与解决方案

日期：2026-12-19  
核心观点：**Switch（Tegra X1 / Maxwell）是 IMR，很多“未定义但碰巧能跑”的 NVN 用法在 IMR 上稳定；到 Adreno / HarmonyOS 马良 / Mali / Apple GPU 的 TBDR 上，tile memory、load/store、深度预测试和附件自读的语义不同，原本正确的 BOTW 渲染链路会被这些差异打碎。** 先修语义，不要改原链路。

## 一、IMR 与 TBDR 到底差在哪

| 维度 | IMR（Switch Maxwell） | TBDR（Adreno / 马良 / Mali / Apple） |
|---|---|---|
| 渲染顺序 | 按 draw 顺序直接写显存/缓存 | 先分 bin，逐 tile 在片上 tile memory 执行整个 render pass，pass 结束再写回 |
| 颜色附件 | 直接读改写内存，前一个 draw 的结果对后一个 draw 立即可见 | 每个附件在 tile memory 有独立副本；pass 内纹理采样读 system memory，不一定看到当前 tile 的最新值 |
| 深度/HSR | 常规 early-Z / late-Z | 有 HSR/LRZ、hidden surface removal；删 discards、写 `gl_FragDepth`、非常规 compareOp 会影响深度剔除或强制 late-Z |
| 同一图片绑多个 MRT 槽 | NVN/驱动可能按固定顺序写，碰巧保留期望槽 | 每个槽各有一份 tile 副本，pass 结束写回顺序/是否写回未定义，旧副本会覆盖新内容 |
| `loadOp`/`storeOp` | 主要影响带宽 | `LOAD` 会把整 tile 从主存读回；`CLEAR`/`DONT_CARE`/`NONE` 影响 tile 初始值与是否写回，选错直接改变可见结果 |
| 自读 feedback | 读显存前一个 draw 结果，通常符合原意 | 读系统内存，可能是 pass 开始时的旧内容，或写回时机不同导致部分 tile 新/部分旧 |

Apple 官方文档：TBDR 可把整个 deferred lighting 放在同一 render pass 的 tile memory 内完成；`load`/`store` action 控制 tile memory 与 system memory 之间的搬运；不需要的附件应 `CLEAR`/`DONT_CARE`；修改深度或 discard 会让 HSR 失效；支持 programmable blending（fragment 直接读 tile 内 render target）。  
来源：https://developer.apple.com/documentation/metal/rendering-a-scene-with-deferred-lighting-in-swift.md 、https://developer.apple.com/documentation/Metal/tailor-your-apps-for-apple-gpus-and-tile-based-deferred-rendering 、https://developer.apple.com/videos/play/wwdc2020/10602/

Arm Vulkan samples / Vulkan Guide TBR best practices：tile GPU 先分 bin，再逐 tile 在片上 SRAM 做片段；`CLEAR`/`DONT_CARE` 优于 `LOAD`；不需要的附件 `STORE_OP_DONT_CARE`/`NONE`；subpass 合并可让 G-buffer 留片上；应保持 depth compare 一致并尽量开启 depth write 以保留 HSR/early-Z。  
来源：https://docs.vulkan.org/guide/latest/tile_based_rendering_best_practices.html 、https://community.arm.com/arm-community-blogs/b/mobile-graphics-and-gaming-blog/posts/vulkan-samples

## 二、八类 TBDR 语义差异（按与 BOTW 的相关性排序）

### 2.1 同一 guest image 重复绑定到多个颜色槽（重复 MRT）

**规范事实**

Vulkan 规范在 render pass / framebuffer 章节规定：

- 多个附件共享同一内存区域时，必须声明 `VK_ATTACHMENT_DESCRIPTION_MAY_ALIAS_BIT`；
- 同一个 subpass 内，重叠内存的附件只能有一个作为 color attachment、depth/stencil attachment 或 resolve attachment；
- 同一 image view 不能在同一个 subpass 同时作为多个 color attachment 或 color+depth attachment；
- 这是未定义行为，不是“驱动应该兼容的优化”。

来源：https://docs.vulkan.org/refpages/latest/refpages/source/VkAttachmentDescription.html 、https://docs.vulkan.org/spec/latest/chapters/renderpass.html

**BOTW 结构**

本地 `f4722` 记录的 G-buffer：

- 1280×720 场景 G-buffer：`c1==c2`（albedo 同一 guest image）、`c3==c4`（normal 同一 guest image）；
- 半分辨率大气 pass：`c2==c3` 是同一张图的 layer 0/1，**合法**，不能一起当成重复槽删掉；
- 着色器只写每对中的一个槽，`channel mask` 决定写哪个。例如 BOTWRecompAndroid 文档记录的 `f0f0f0ff` 只写 albedo 的一个槽。

**TBDR 上发生什么**

- 每个颜色槽在 tile memory 里各有一份缓冲；
- 同一 guest image 对应两个槽时，pass 结束要将两份 tile 副本写回同一张图；
- 没有被 channel mask 写入的槽可能保留旧内容（上一帧或本次清屏值），写回顺序未定义，典型现象是“旧内容后写回，按 tile 盖掉新内容”；
- 结果是**按 tile 随机/对齐的区块错乱**，不同启动、不同帧不一样；轻则某些通道为 0，重则 G-buffer 材质全错。

**真实案例**：BOTWRecompAndroid 在 Adreno 830 上记录：albedo 在 slot 1+2、normals 在 slot 3+4，mask `f0f0f0ff`，Qualcomm 驱动最后写回被 mask 的旧槽，擦掉 albedo；表现是“林克剪影、场景只有雾/neblina”；修复 `pass_dup_null`：同一 view 多槽时只保留 channel mask 实际写的槽，其余 `VK_NULL_HANDLE` + 格式 `UNDEFINED`；如果同 pass 后续 draw 写被关掉的槽，则重启 pass。  
来源：https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/ANALISE-DRIVER-PADRAO-2026-10-21.md （原仓库：https://github.com/mamcjr/BOTWRecompAndroid）

**正确解法**

1. 以 **render pass + 每个 draw 的实际 channel mask** 为单位判断：对每一对同 subresource 的槽，保留被写入的槽，关掉另一个；
2. 如果同一个 pass 的后续 draw 又写被关掉的槽，结束当前 pass 并以新的附件集合重开（restart），不能只计数；
3. 区分同一地址不同 layer/level：`c2/c3` 这种同一 image 的不同 layer 是合法的，不能误杀；
4. 不要用 `c0` 被关掉的方式绕过（color 0 保持连接，但 mask 0 的槽可能仍需保留给其他 draw）；
5. 修复后按 tile 保存 pass 输出，逐 tile 比较 G-buffer 各通道，确认没有旧帧残留。

### 2.2 附件自读 / 自写（attachment feedback loop，read-write hazard）

**规范事实**

Vulkan 中附件被绑定为 color/depth attachment 的同时又在同一 subpass 被 texture 采样，属于 feedback loop；只有显式使用 `VK_EXT_attachment_feedback_loop_layout` 等机制/规定布局且在支持的情况下才可用，否则是未定义行为。Vulkan 规范对 render pass 内读写顺序有严格约束，不能依赖 IMR 的“前一个 draw 写了下个 draw 能读”。  
来源：https://docs.vulkan.org/spec/latest/chapters/renderpass.html

**Apple TBDR 一手经验**

MacNativeGames `how-it-works.md`：

- TOTK 地面 decal 和地形材质在包含 albedo/normal/R32F 的同一 pass 内**采样这些附件自己的像素**，按 albedo alpha 里的材质 id 混合后写回；
- Switch/IMR 直接写显存，decal 能看到之前 decal 的结果；
- Apple GPU 的 pass 在 tile memory 中，而纹理采样读的是内存（pass 开始时的旧内容，除非该 tile 恰好提前 store），导致重叠 decal 在 32×32 tile 上叠加结果不同，出现方块；
- MacNativeGames 用 store-before-sample 先验证原因，最终用 `[[color(n)]]` programmable blending（shader 直接读当前 fragment 对应的 tile 颜色）修复；对取样相邻 texel、带 gather/read/depth 输出的 draw 回退到 store-before-sample；`probe-fbread` 49152 像素验证 1.0 vs 0。

来源：https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md （L122–146）

**BOTW Android 一手经验**

BOTWRecompAndroid `BOTW-PORT.md`：

- BOTW 每帧约 15 次 “feedback” 拷贝，分布在 decals、光照和地形 pass；
- 游戏会把同一纹理绑定到两个目标槽，并在 texture barrier 之后读已写的目标；
- 运行时在每次反馈前做快照拷贝（~0.1–0.2 ms/次），否则会破坏 render pass 或读到旧数据；
- 早期“直接读已绑定的目标”（inplace_reads）会退出 GMEM，速度更慢；后来只在“只读不写”的安全子集改用直接采样，反馈拷贝约 15→11 次/帧；
- 2026-10-31 记录：Adreno 750 + Turnip 上启用 `inplace_reads` 后出现**地形斜向条纹（草/岩交替）**，因为地形 decals 读写 G-buffer 目标；Adreno 830 未复现；修复为 `inplace_reads` 和 LRZ 只对 8xx 默认开启。

来源：https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/BOTW-PORT.md （搜索 `feedback`、`inplace_reads`、`#129`）

**对本地 BOTW 的映射**

- BOTW 地形 decals / 部分 light pass 在 p76 G-buffer 附近对 albedo/normal/class 附件做自采样写混合；
- 本地已有 `FEEDBACK_SNAP`（快照拷贝）、`FEEDBACK_SPLIT`（遇到 self-read 拆 pass）、`FEEDBACK_CUT`（同图多 mip 采样时切 view），说明此前已识别这一问题；
- 但运行时开关检查：`FEEDBACK_SPLIT` 默认 0、`FEEDBACK_SNAP` 默认 0；`g_feedback_on` / `FEEDBACK_NARROW` 是另一条路径。**若目标机走 TBDR 且反馈快照没开，半个屏幕按 tile 错是必然结果**（见 04 文档）。

**正确解法**

- 对所有“当前 draw 采样了当前 pass 已写/本 draw 会写附件”的 draw：
  1. 最通用：在该 draw 前结束当前 pass 或做一次附件快照拷贝，采样副本，再继续渲染；代价是每帧十几次小拷贝，但语义确定；
  2. 只读且不写该附件的 draw：可安全直接采样（Vulkan 允许，不构成 feedback loop），但注意仍是 attachment 与 sampled view 同 subpass 的限制，按驱动/扩展处理；
  3. 只读自己像素的 decal：可用 programmable blending（Apple）或 Vulkan attachment feedback loop 扩展的 tile read；
  4. 读相邻 texel 或 gather 的，必须用快照/拆 pass，不能偷懒用 tile read。

### 2.3 深度预 pass + G-buffer EQUAL + early-fragment-tests / late-Z

**公开一手证据**

MacNativeGames `how-it-works.md`（TOTK on Apple GPU）：

- 很多表面画两遍：深度 pre-pass（alpha test，写深度），然后 G-buffer pass 只对与 prepass 深度 **EQUAL** 的 sample 上色，不写深度；
- 材质 FS 还向 per-tile 内存写标志；
- Metal 中如果 fragment function 写内存，默认深度测试在 shader 之后（late-Z），除非声明 `[[early_fragment_tests]]`；
- Apple GPU 上 late test 在物体轮廓线附近看到与 prepass 相差 1 ulp 的深度，于是该处 G-buffer 保留清屏值，Great Sky Island 石头格栅出现成排黑点（任何分辨率都不消失）；
- 游戏 NVN shader control section 的 `+0x718` 是 early-fragment-tests 标志；Ryujinx 把它映射为 `EarlyZForce`；翻译成 SPIR-V `EarlyFragmentTests` / MSL `[[early_fragment_tests]]` 后修复；TOTK 1.4.3 的 13,645 个 FS 中有 1,677 个置位，840 个“无 discard 但写内存”的 FS 中 775 个置位；
- 注意：MacNativeGames 的 TOTK 补丁按 0x880 字节 control section 读取，**BOTW 的 control section 更短，没有被该补丁读取**。

来源：https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md （L110–115）

Arm Mali 社区帖（2023）：如果 pre-Z pass 和 base pass 深度相同且 compareOp=EQUAL，仍可能因 HLSLcc vs DXC 生成的浮点差异导致测试失败/类似 z-fighting；`invariant` 也未必消除，换 D32 仍存在。说明 **EQUAL 深度测试对移动端 shader 翻译链的浮点一致性极其敏感**。  
来源：https://community.arm.com/support-forums/f/graphics-gaming-and-vr-forum/53857/questions-about-vulkan-depth-testing-on-mali/179603

**BOTW 情况与本地核对**

- 上一轮本地文档确认：BOTW 的雾/散射/延迟光照用 D16 Tag + EQUAL；G-buffer 是否每个 pass 都有 EQUAL 预 pass 需从本地 pass dump 的 compareOp 确认（TOTK 的后处理/材质结构更明确）；
- 本地代码已消费 `early_tests`：`vk_int.h:615` 注释“original NVN control byte 0x718; honored by default”，`vk_shader.c:545` 调 `vk_spirv_early_tests(&words, &nw, sh->early_tests && earlyz_on() && !sh->alpha_func)`；`vk_draw.c:4807` 把 `fs->early_tests` 放入 PSO key；
- 尚未核对：`vk_nvn_early_tests()` 对 BOTW 短 control section 是否返回正确值；以及 `alpha_func` 材质是否也需要 early fragment tests（本地目前 `!sh->alpha_func` 才注入）。

**建议**

1. 把 `TOTK_VK_EARLYZ` 保持默认开启，不要作为“过亮/块状”的实验开关关掉；
2. 打印 BOTW 的 G-buffer 材质 FS 的 `early_tests` 位与 pass dump compareOp，确认没有漏读短 control section；
3. 若目标机深度测试出现“物体轮廓/格栅处成排黑点/漏画”，优先查这个，而不是查雾 compare；
4. 对任何依赖 `EQUAL` 的 pass，保持 vertex position 计算与 pre-pass 完全一致；必要时用 `invariant`/高精度位置；Mali 的 1 ulp 案例说明光靠 EQUAL 很脆。

### 2.4 D16 深度分类的 clear / fragment 转换舍入差

MacNativeGames TOTK on Apple GPU：

- 技能效果把像素类别写进 D16 深度附件，然后用 EQUAL 深度测试选颜色 pass；
- Apple GPU 上 `load-clear 0.5` 变成 32767，而 fragment 写 0.5 变成 32768；差异暴露 64 像素分类 tile 的彩色方块（Ultrahand/Recall）；
- 修正：D16 attachment/texture load-clear 先选择最近的 16-bit 值，并落在截断（truncation）与舍入（rounding）两个 bin 的交集，给 1/4 单位余量，避免浮点转换后落在整数下方；
- `probe-depth16-clear` 覆盖 777 个值（含 256 个类别编码），修正前 292 mismatches，修正后 0。

来源：https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md （L94–99）

**BOTW 对照**

- BOTW tag FS `1b7a33a8` 的公式是 `gl_FragDepth = (classByte & mask) / 255`；D16 的 `k/255 * 65535 = k * 257` 是整数，理论上精确落在 D16 格点上；
- 但前提是：
  - 上屏驱动将 `gl_FragDepth` 浮点转 UNORM16 时使用与预期一致的舍入；
  - tag pass 没有额外深度 bias / polygon offset；
  - 后续 pass 的 EQUAL 阈值 `vp_c4[26].z` 与写入的 `(byte & mask)` 数值完全一致；
  - 若使用 `loadOp CLEAR` 预设 D16 或中间 pass 重写 depth，需考虑 clear 转换与 fragment 写转换的差异；
- 本地 `d16tie_on()` 会为 D16 加 `D16_NUDGE_UNITS=0.2` 的 raster bias 与 FS depth nudge（`vk_draw.c:6802-6805` 及 FS specialization）；此前实验 `TOTK_VK_D16TIE=1/0` 对 BOTW 无差，说明不是首要方向，但若目标机 tag 概率性整 tile 失败，应做 probe 验证。

### 2.5 采样精度、坐标对齐与 UNORM 舍入（Adreno 实测）

BOTWRecompAndroid 在 Adreno 830/750/8xx 上修复的几类“不是 TBDR 结构问题、但只在移动端出现”的精度差异：

| 问题 | 现象 | 根因 | 修复 | 来源 |
|---|---|---|---|---|
| 地形 tile 边界裂缝/黑网格线 | 相机移动时地面出现水平/垂直虚线网格 | Switch 顶点采样坐标是 8-bit subtexel，Adreno 精度更高，双线性权重不同导致相邻 tile 边缘高度略不同 | 顶点纹理坐标四舍五入到 1/256 texel（`LARECOMP_NO_VS_SNAP=1` 关闭） | `BOTW-PORT.md` #21 |
| 草地上的成排暗点（每 50px 一列，屏幕对齐） | 只在草地、高分辨率更明显 | AO 的深度中心用 `textureGather` 在自身像素坐标采样，2×2 依赖最低位；Switch 舍入到 1/256 texel 固定取当前 texel，Adreno 有时取前一个 2×2（邻像素深度：靠叶子时变暗） | gather 坐标舍入到 1/256 texel 并加 1/1024；`LARECOMP_NO_GATHER_SNAP=1` 关闭 | `BOTW-PORT.md` #21 |
| 动态分辨率 ≠1× 时远处树发黑 | 材质/光照 pass 跳过像素 | 材质 pass 从缩放后的目标读材质 ID（7），不在 texel 中心采样，`trunc(x*255)` 得 6，光照 pass 跳过该像素 | UNORM8→int 改用 round，或采样 texel 中心；`LARECOMP_NO_UNORM_ROUND=1` 关闭 | `BOTW-PORT.md` #112 |
| 高地/水体上悬浮的叶子状伪影 | 地面纹理/地形混合错 | 采样来自 128×128 材质 tile 的副本过期 | 同步/刷新 tile 副本 | `BOTW-PORT.md` 2026-10-31 |

这些点与“雾/水/亮度”的直接关系：**BOTW 的雾和延迟光照都依赖 class/material ID 与深度采样**。如果一个材质 ID 因为 `trunc` 偏 1，延迟光照/雾门控就会整类跳过或误选，表现可能像“局部黑块/水面黑/某材质没光”，很容易被误判成 compare 公式问题。MacNativeGames 也记录了 TOTK 的 `textureGather`/TAA/边界采样对坐标对齐敏感。

### 2.6 `loadOp` / `storeOp` 与 tile 初始内容

- 本地历史上出现 `C1_KEEP`（雾密度目标从上一帧开始，loadOp=LOAD）、`TILE_INIT`（每帧/一次性 CLEAR）、`FOG_ALWAYS` 等开关，这些都与 TBDR 的 load/store 行为直接相关：
  - `LOAD` 会把前一帧/上一 pass 的内容读回 tile；如果前一帧内容已无效，就会以“上一帧残影/逐 tile 不同”的方式污染；
  - `DONT_CARE` 省带宽但内容不确定，只适用于之后肯定会被完整覆盖/丢弃的附件；
  - 不需要的附件应 `STORE_OP_DONT_CARE`/`NONE`；需要后续读取的必须 `STORE`；
- Qualcomm Adreno 文档建议少 renderpass、正确 CLEAR/DONT_CARE 避免 resolve、保持 depth compare 一致、depth-only pass 用空 FS + 禁 color write 利用 Fast-Z、不要禁用 LRZ/early-Z；
- 华为马良官方文档建议：renderpass 内各 draw compareOp 保持一致、尽量开 depth write、clear 放 renderpass 开头；不推荐 compareOp 为 `equal`/`not_equal`/`always`/`never`（该 draw 无法更新深度剔除）；一旦 renderpass 主方向确定后再出现 `always`/`not_equal`，该 draw 及后续 draw 都可能失去深度剔除/更新；shader 使用 `discard`、`gl_SampleMask`、`gl_FragDepth`、`alpha2coverage` 时该 draw 的深度剔除值无法更新。

来源：
- Qualcomm Adreno Best Practices：https://docs.qualcomm.com/bundle/publicresource/topics/80-78185-2/mobile_best_practices.html
- 华为 HarmonyOS 马良 GPU 渲染优化最佳实践：https://developer.huawei.com/consumer/cn/doc/best-practices/bpta-maleoon-gpu-best-practices
- Apple Metal 文档（同上）
- Arm Vulkan Guide（同上）

**要区分的两件事：**

1. **正确性**：`loadOp`/`storeOp`/compareOp 选错可能直接导致内容错误（例如该 CLEAR 的用了 LOAD、该保留的用了 DONT_CARE）；
2. **性能**：`EQUAL`、`gl_FragDepth`、discard 在马良/Adreno 上使 HSR/LRZ 失效，主要是性能损失，不等于必然渲染错误；但正因如此，不要用“关掉 early-Z/LRZ”作为正确性修复，也不要把 BOTW 的 class marker 设计误当成可优化的 bug。

### 2.7 GPU→CPU 回读 / 失效（1×1 目标与动态参数）

MacNativeGames BOTW 1.9.0 的 Bottomless Bog 案例：

- 游戏在 GPU 上渲染一个 1×1 目标，CPU 直接读它的内存且没有 invalidate；
- 移植层只在 invalidate 时把 GPU 结果写回 CPU，CPU 读到 stale bytes；
- 结果：水面颜色块保持 0，Bottomless Bog 的水呈 clear/milky、没有水；Link 腿陷入地下；
- `#239`：微小 GPU 目标在提交完成时复制回内存，修复水；旧分支 `TOTK_WB_EAGER=1x1` 也修复水；
- 同一现象在 BOTWRecompAndroid 0.2.2 的 “white ponds（白色池塘）/Link 腿陷入地面” 也曾出现，修复写回/等待逻辑。

来源：https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/botw-v1.9.0-port.md （L366–390，L685）  
BOTWRecompAndroid `BOTW-PORT.md`：`sync lag` / `write-backs discarded with slots full` 导致白水（2026-10-27 记录）。

**对本地：** 本地 `vk_res.c` 已有大量 settled write-back / invalidate 逻辑，且注释明确提到 1×1/4KB 目标、`TOTK_VK_WRITEBACK` 等；但它默认依赖延迟落盘与内容 hash，不能假设覆盖了所有 GPU→CPU 读路径。若水黑/透明与水相关参数（波纹、颜色、相机/深度）有关，需要查水材质加载器的回读是否在 CPU 读到旧数据。

### 2.8 NVN→Vulkan/Metal 的 shader 翻译陷阱（非 TBDR，但同属“移动端移植差异”）

MacNativeGames `how-it-works.md` 还记录了一个与体积光亮度直接相关的翻译差异：

- Maxwell（Switch）上 FS 读取 VS 未写出的输出，默认值为 `(0,0,0,1)`；SPIRV-Cross 初始化为 0；
- 另一个 native port 追踪到 title background 亮度变化（平均亮度 61.2 → 57.0）来自 **volumetric light pass 把未写出的 `w` 乘进 shadow matrix 的 translation column**；`w=0` 时 translation 丢失；
- 修正为 VS 未写输出默认 `(0,0,0,1)`。

来源：https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md （L104–109）

这提醒我们：体积光/雾 VS 中若有未写 varying 被 FS 使用，可能导致整屏亮度差，且与 TBDR 无关。本地若检查到 VS 输出默认值/未写分量问题，也应纳入“过亮/满屏雾”的候选。

## 三、主流移动 GPU 的差异清单

| GPU / 平台 | 架构与关键行为 | 对 BOTW 最需注意的点 | 来源 |
|---|---|---|---|
| Qualcomm Adreno 6xx/7xx/8xx | GMEM + binning；**FlexRender 自动在 binned/GMEM 与 direct/system-memory 间切换**，按 render target 选择，开发者不可控；每 tile 的 binning 模式才支持 subpass 合并；高顶点纹理采样比、draw 很少、tessellation/geometry shader 可能触发 direct；LRZ 在 binning 阶段生成，可被特殊 depth 状态破坏；`VK_QCOM_tile_memory_heap`/`tile_shading` 在 840+ 可用 | 同一帧不同 pass 可能一半走 tile memory、一半走 system memory，导致“某些块随机、不同设备/分辨率不同”；重复 MRT/自读的危险与是否 binned 有关 | https://docs.qualcomm.com/bundle/publicresource/topics/80-78185-2/gpu.html 、https://docs.qualcomm.com/bundle/publicresource/topics/80-78185-2/mobile_best_practices.html 、https://docs.qualcomm.com/bundle/publicresource/topics/80-78185-2/gpu.html?product=1601111740035277 |
| Huawei HarmonyOS 马良（Maleoon） | TBDR；官方最佳实践明确：renderpass 内 compareOp 保持一致；`equal`/`not_equal`/`always`/`never` 无法更新深度剔除；`discard`/`gl_FragDepth`/`gl_SampleMask`/`alpha2coverage` 使该 draw 深度剔除值无法更新；`loadOp` 推荐 NONE/CLEAR，`storeOp` NONE；不要 `vkCmdClearAttachments`/`vkCmdClear*Image`；不要不必要 `LOAD_OP_LOAD`；MSAA 用 subpass resolve | 与 BOTW 的 EQUAL/LEQUAL/ALWAYS + 多个 `gl_FragDepth` 有天然张力（主要是性能/HSR 代价）；若 local port 用 `vkCmdClearAttachments` 或 loadOp LOAD 做 tile 初始化，需改为 pass 开头 CLEAR | https://developer.huawei.com/consumer/cn/doc/best-practices/bpta-maleoon-gpu-best-practices |
| Arm Mali | TBDR，tile 16×16；Vulkan pre-Z + base pass EQUAL 对 shader 浮点精度敏感；Arm 建议 compare 一致、开 depth write、tile 内合并 subpass | EQUAL 深度测试在浮点差异下可能整 tile 失败；顶点/片元精度对齐、避免未写 varying 默认 0 | https://community.arm.com/support-forums/f/graphics-gaming-and-vr-forum/53857/questions-about-vulkan-depth-testing-on-mali/179603 、https://docs.vulkan.org/guide/latest/tile_based_rendering_best_practices.html |
| Apple GPU（A/M 系列，Metal） | TBDR tile 32×32（无 MSAA）；HSR 在片段着色前基于 on-chip depth 做可见性，与提交顺序无关；load/store action 控制 tile/system memory；programmable blending/imageblocks/memoryless render target；修改 depth/discard 回退 HSR | D16 分类 clear/写舍入差；depth prepass+G-buffer EQUAL+store 需 `[[early_fragment_tests]]`；G-buffer 自读 decal 需 tile read 或 store-before-sample | https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md 、https://developer.apple.com/documentation/Metal/tailor-your-apps-for-apple-gpus-and-tile-based-deferred-rendering 、https://developer.apple.com/documentation/metal/rendering-a-scene-with-deferred-lighting-in-swift.md |
| 通用 Vulkan 规范 | 同 subpass 重叠内存附件限制；同一 view 不能同时做多个 color/depth attachment；feedback loop 需批准扩展/布局；`VkAttachmentDescription` alias 规则 | 重复 MRT 不是“兼容性差异”，是规范禁止的未定义行为；任何 IMR 上“碰巧对”的代码都要在 TBDR 上按规范修复 | https://docs.vulkan.org/refpages/latest/refpages/source/VkAttachmentDescription.html 、https://docs.vulkan.org/spec/latest/chapters/renderpass.html |

## 四、“TBDR 语义差异 → BOTW 具体结构 → 症状 → 验证/修复”总表

| TBDR 语义差异 | BOTW/TOTK 具体结构 | 可能症状（与本地观测对照） | 验证方式 | 修复 |
|---|---|---|---|---|
| 重复颜色槽 | BOTW G-buffer `c1==c2`、`c3==c4`；每 draw 只写一个 | 林克剪影/发黑；场景只剩雾；albedo/normal 通道整 tile 丢失；tile 块状随机 | pass dump + 每 draw chmask；保存 G-buffer 各通道；`TOTK_VK_DUP_NULL=1` A/B | 完整 `pass_dup_null`（按 draw mask 保留槽，晚写关闭槽重启 pass） |
| 附件 feedback 自读 | 地形 decal/材质、部分 light pass 采样并写回 G-buffer 附件 | 重叠 decal 叠加不一致、32×32/64×64 方块；地形条纹；雾/水颜色局部错 | 记录 self-read draw；`FEEDBACK_SNAP=1` / `FEEDBACK_SPLIT=1` A/B；对比同一帧关闭/开启 | 每次自读前快照拷贝或拆 pass；仅只读安全 draw 直接采样；Apple 可用 programmable blending；Vulkan 可评估 feedback loop 扩展 |
| Depth prepass + EQUAL + late-Z | G-buffer/材质 pass；雾/延迟光照 EQUAL class marker | 物体轮廓/格栅成排黑点；整 tile 漏画；class 测试失败 | 打印 `early_tests`、compareOp；`TOTK_VK_EARLYZ=1` 下与关闭对比 | 尊重 NVN `+0x718` 注入 `EarlyFragmentTests`；保证 pre-Z 与 base 深度 bit 一致；短 control section 要检查读取逻辑 |
| D16 分类 clear/写舍入差 | TOTK class-shading D16；BOTW tag D16 写 `(byte&mask)/255` | 64px 彩色方块/整块雾错；分类 EQUAL 概率失败 | D16 `gl_FragDepth` 与下游 EQUAL 阈值 probe；load-clear vs fragment 写值对比 | clear 值取最近 16-bit 值并落 trunc/round 交集；BOTW 公式优先保持原值，不乱加 nudge |
| 采样精度/坐标/舍入 | 地形顶点采样、AO gather、材质 ID 读取 | 地形裂缝/网格线；草地成排暗点；远处树黑/材质跳过 | 1/256 顶点坐标、gather snap、UNORM round A/B；截图对比 | 顶点/片元坐标按 Switch 8-bit subtexel 对齐到 1/256；gather +1/1024；UNORM8→int 用 round 或 texel center |
| loadOp/storeOp 错误 | 雾密度目标、G-buffer、清屏 | 上一帧残影逐 tile 闪现；`C1_KEEP` 掩盖；块状时有时无 | pass dump 记录 loadOp/storeOp/clear；恢复原 CLEAR/LOAD A/B | 帧首 CLEAR；无需内容用 DONT_CARE/NONE；不要用 LOAD 掩盖未覆盖 tile |
| GPU→CPU 回读 stale | 1×1 GPU 目标（水材质、腿位置、曝光统计） | 水透明/白/黑；角色腿陷地；曝光/亮度异常 | 记录 1×1/小目标提交与 CPU 读取；对比提交完成前 copy | 提交完成时回写小目标到内存或 invalidate 后读；同步 GPU→CPU |
| UNORM/浮点精度 | `vp_c4` tag 阈值、材质 ID `trunc(x*255)` | 材质分类差 1，光照/雾整类跳过；边缘黑点 | shader probe/替换 round；比较 Switch 输出 | UNORM 用 round；关键 class 比较用整数/精确网格 |

## 五、给本地的可执行结论

1. **先把 `TOTK_VK_DUP_NULL` 做完整**：不是“可以试的开关”，而是规范禁止行为的确定性修复；Adreno 上已有 BOTW 同代码形状的真实案例。
2. **把 feedback 自读作为并列主根因**：本地机制已有，但默认开关状态要核对；BOTW 的 decal/light pass 自读 G-buffer 是结构性的，IMR 上没问题、TBDR 上必然有 tile 一致性问题。
3. **不要通过改 compare / FOG_ALWAYS / C1_KEEP 解决**：这些开关改变的是语义而不是修复语义；BOTW/TOTK 公开研究都说明 class/tag 和大气散射是设计核心。
4. **把 `early_fragment_tests` 与 D16 舍入列入验证清单**：本地 `early_tests` 已实现，但需确认 BOTW 短 control section 被正确读取；D16 若用 load-clear，按 Apple 证据要校验舍入平局。
5. **采样精度/回读是次级但真实**：Adreno 上已见 1/256 坐标对齐、gather 2×2、UNORM8 round、1×1 回读写回四类修复；在 BOTW 这种多 class/多 pass 系统里，它们都可能伪装成“雾/水/亮度”问题。

（本章所引规范、厂商文档与移植记录的 URL 见 05 文档。）