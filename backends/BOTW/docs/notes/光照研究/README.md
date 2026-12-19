# BOTW / TOTK 光照研究汇总

日期：2026-12-19  
目的：为 `NX2Harmony` 的 BOTW 后端（雾块状闪烁 / 水黑 / 场景过亮 / 满屏雾等）提供外部研究对照。重点回答三个问题：

1. BOTW / TOTK 公开的 shader、光照、雾、水、体积光研究是怎么描述原始渲染链路的？
2. 移动端 TBDR（Adreno、HarmonyOS 马良、Mali、Apple GPU）相比 Switch 的 Maxwell IMR 多出了哪些**语义差异和已知坑**？业界怎么修？
3. Mac / iOS / Android 的 BOTW、TOTK 移植是否遇到过类似问题？和本地方案对比后，哪些结论要保留、哪些要修正？

## 文档索引

| 文档 | 内容 |
|---|---|
| [01-BOTW与TOTK光照渲染研究汇总.md](01-BOTW与TOTK光照渲染研究汇总.md) | ResetEra 技术分析、CEDEC 2017 转述、中文全文翻译、Digital Foundry / ResetEra 的 TOTK 观察、zeldaret/botw 反编译资料。按“G-buffer → 大气/雾 → 延迟光照 → 水面 → 体积光 → 后处理”对照原始链路 |
| [02-移动端TBDR差异与解决方案.md](02-移动端TBDR差异与解决方案.md) | Vulkan 规范、Apple Metal TBDR 文档、Arm/Mali、Qualcomm Adreno（FlexRender/GMEM/LRZ）、华为马良官方最佳实践、Mali 浮点精度案例。归纳 8 类 TBDR 语义差异、对应 BOTW 结构、症状与解决方案 |
| [03-Mac-iOS与Android移植案例.md](03-Mac-iOS与Android移植案例.md) | MacNativeGames（Apple Silicon / iOS，NVN→Metal）的 BOTW 1.9.0、TOTK 1.4.3 实测记录；BOTWRecompAndroid（Adreno + Turnip，NVN→Vulkan）的 BOTW 问题与修复。逐条列出“同/异” |
| [04-对照本地方案与下一步验证.md](04-对照本地方案与下一步验证.md) | 与上一轮《TOTK对照与全光照链路》方案逐条对照；本地 `vk_draw.c` / `vk_shader.c` 现状核对；修正后的根因优先级与最小验证顺序 |
| [05-外部资料与本地证据索引.md](05-外部资料与本地证据索引.md) | 所有来源 URL、标题、日期、对应结论、可信度；本地下载文档与代码行号索引 |

## 五条核心结论（先看这里）

1. **“最开始的链路是对的”与公开研究一致。** BOTW 是实时 PBR + 延迟/light-prepass 混合光照 + 半分辨率大气/体积雾 + forward 水面 + 体积光 + HDR bloom；TOTK 沿用同一套渲染架构做迭代。雾、水、亮度过亮不是“必须改 compare / 改 pass 结构”的证据，反而说明原始数据链被 TBDR 语义或状态污染破坏。[^1][^2][^3]
2. **最强的确定性问题是同一 guest image 重复绑定多个 MRT 槽。** Vulkan 规范明确禁止同 subpass 中重叠内存的附件各自作为 color/depth 附件；BOTWRecompAndroid 在 Adreno 830 上遇到**完全相同的 BOTW G-buffer 形状**（albedo 槽 1/2、normal 槽 3/4、mask `f0f0f0ff`），现象是“林克剪影、场景只剩雾/neblina”，用 `pass_dup_null` 修复。这直接对应本地 `c1==c2`、`c3==c4`。[^4][^5][^6]
3. **第二类必须审计的是 G-buffer 附件自读/自写（feedback loop）。** BOTW 的地形 decal/材质在同一 pass 里采样并回写 G-buffer 附件（约 15 次反馈拷贝/帧）。IMR 直接读显存能看到前一个 draw；TBDR 的纹理采样读 system memory，可能读不到当前 tile 的未写回内容，或在 tile 写回后读到的状态不一致，表现为 tile 对齐的块状/条纹。MacNativeGames 的 TOTK 用 `[[color(n)]]` programmable blending 或每次 store-before-sample 修复；BOTWRecompAndroid 用反馈快照拷贝修复并验证。本地已有 `FEEDBACK_SNAP`/`FEEDBACK_SPLIT` 机制，但**默认是关闭的**（见 04 文档）。[^7][^8][^9]
4. **Mac / iOS / Android 上没有搜到与本地完全相同的“雾块状 + 水黑 + 过亮”三症状组合，但同类机制被多个移植独立命中**：Apple GPU 上 TOTK 的 D16 分类 clear 舍入差（292/777 值错位）、G-buffer EQUAL + late-Z 导致轮廓黑点（需 `[[early_fragment_tests]]`）、地形 decal 自读 G-buffer 导致 32×32 tile 方块；BOTW 在 macOS 的 Bottomless Bog 水面发白/清透（1×1 GPU→CPU 回读未 invalidate，`#239` 修复）；BOTWRecompAndroid 的重复 MRT、G-buffer 反馈拷贝、顶点/纹理坐标 1/256 对齐、`textureGather` 2×2 漂移、UNORM8 材质 ID `trunc` 偏 1 等。[^6][^10][^11][^12][^13]
5. **对现有方案的方向修正：**
   - **保留**：不要改雾/延迟光照的 EQUAL/LEQUAL 语义，`FOG_ALWAYS` / `FOG_CMP` / `C1_KEEP` / `TILE_INIT` / `ATM_SCALE` 都是掩盖问题的临时层，不是根因修复。
   - **升级**：把重复 MRT 槽处理从“首 draw mask / 只记 dup_late / 默认关闭”改成完整的 `pass_dup_null`（按 draw 实际写 mask 决定保留槽，后续 draw 写被关闭槽时重启 pass）。
   - **补充**：把附件自读/feedback loop（地形 decal、light pass）和 GPU→CPU 1×1 回读/失效列入主根因候选；这解释“IMR 上碰巧对、TBDR 上逐 tile 错”的部分。
   - **暂缓**：Tag 源纹理 / D16 具体数值 probe 继续保留，但不再是第一优先级；外部证据显示 BOTW/TOTK 的 EQUAL class 机制本身是设计如此，且本地早期实机 dump 已看到 tag 链“形式上正常”，问题更像渲染语义与 G-buffer 数据而非 compare 公式。

## 阅读建议

- 只有 10 分钟：先读本页五条结论 + [04 文档的“修正后的优先级”](04-对照本地方案与下一步验证.md#五修正后的根因优先级与最小验证顺序)。
- 要核对证据：看 [03 文档](03-Mac-iOS与Android移植案例.md) 的案例表和 [05 文档](05-外部资料与本地证据索引.md) 的来源 URL。
- 要写代码：看 [02 文档](02-移动端TBDR差异与解决方案.md) 的“TBDR 语义差异 → BOTW 具体结构 → 验证方式”表，以及 04 文档的本地代码行号。

[^1]: ResetEra《Zelda: Breath of the Wild: The Technical Analysis》— https://www.resetera.com/threads/zelda-breath-of-the-wild-the-technical-analysis.8197/
[^2]: ResetEra 同上 page-6 — https://www.resetera.com/threads/zelda-breath-of-the-wild-the-technical-analysis.8197/page-6
[^3]: Digital Foundry / ResetEra TOTK 技术观察 — https://www.resetera.com/threads/the-legend-of-zelda-tears-of-the-kingdom-%E2%80%93-official-trailer-3.708209/page-96
[^4]: Vulkan `VkAttachmentDescription` 规范 — https://docs.vulkan.org/refpages/latest/refpages/source/VkAttachmentDescription.html
[^5]: Vulkan render pass 章节（附件内存重叠限制）— https://docs.vulkan.org/spec/latest/chapters/renderpass.html
[^6]: BOTWRecompAndroid 驱动分析文档 — https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/ANALISE-DRIVER-PADRAO-2026-10-21.md
[^7]: MacNativeGames `how-it-works.md` — https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/how-it-works.md
[^8]: MacNativeGames BOTW 1.9.0 移植记录 — https://raw.githubusercontent.com/ly05010419/MacNativeGames/master/docs/botw-v1.9.0-port.md
[^9]: BOTWRecompAndroid BOTW 移植开发记录 — https://github.com/mamcjr/BOTWRecompAndroid/blob/main/docs/BOTW-PORT.md
[^10]: MacNativeGames 项目 — https://macnativegames.com/projects/macnativegames/
[^11]: MacNativeGames BOTW 页面 — https://macnativegames.com/games/zelda-breath-of-the-wild/
[^12]: BOTWRecompAndroid 仓库 — https://github.com/mamcjr/BOTWRecompAndroid
[^13]: BOTWRecompAndroid 0.2.2 修复说明（white ponds / Link legs）— https://github.com/mamcjr/BOTWRecompAndroid