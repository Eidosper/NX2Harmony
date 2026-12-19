# 01 · BOTW / TOTK 的 shader、光照与渲染链路公开研究汇总

日期：2026-12-19  
范围：只汇总公开发表的技术分析、开发/美术演讲转述和反编译项目资料；不把推测写成官方事实。

## 一、BOTW 原始渲染架构：公开资料怎么说

### 1.1 ResetEra 技术分析帖（目前最系统的 BOTW 渲染拆解）

来源：ResetEra《Zelda: Breath of the Wild: The Technical Analysis》主帖与 page-6。  
链接：https://www.resetera.com/threads/zelda-breath-of-the-wild-the-technical-analysis.8197/ 、https://www.resetera.com/threads/zelda-breath-of-the-wild-the-technical-analysis.8197/page-6

该帖把 BOTW 的渲染拆成以下特性（与本项目直接相关的部分）：

| 特性 | 公开描述 | 与本项目链路的对应 |
|---|---|---|
| 光照模型 | 实时 PBR，不是预计算烘焙；结合光照探针与 radiosity 近似 GI；角色头部有 probe | 本地反编译的延迟光照 pass p90 与 G-buffer 材质参数一致 |
| 环境光/GI | 用光照探针与近似的 radiosity，局部补光 | 雾/延迟光照不是单纯常量颜色，依赖场景探针与材质 |
| 反射 | 三种局部反射方案：镜面反射、aperture-mapped cubemap/2D 场景捕获、神庙中的 SSR | 水面与金属反射不是单一屏幕空间效果 |
| 大气与天气 | Mie / Rayleigh scattering 驱动动态天气、雾、云、体积光、天空遮蔽、阴影体颜色、彩虹、HDR bloom | **雾是大气散射的一部分，与体积光、天空、bloom 共用参数**；这解释了“雾一变，水/整体亮度都跟着变”的表象 |
| 雾 | Mie 系数同时影响 Rayleigh、云、雾、体积光、天空遮蔽、阴影体可见度、彩虹、HDR bloom | 不能把雾 pass 当作孤立后处理来调 |
| 体积光 | 基于 raymarch 的真实体积光，不是简单的屏幕径向模糊 | 本地 p94–p102 的体积光链与之一致，格式/分辨率敏感 |
| 环境遮蔽 | SSAO | 本地半分辨率 AO / gather 路径，属于 TBDR 精度敏感点 |
| 水面 | 延迟/forward 混合；水体下方像素光照在 1/4 分辨率计算并配合 cel shading | 本地 p92 是延迟光照后的独立 forward 透明 draw（见上一轮链路文档）；水依赖前级 HDR 与大气结果 |
| 粒子/草/布 | 有 SSS、动态风、粒子光源 | 局部光照/材质分类系统覆盖大量表面类型 |
| 后期 | HDR bloom、色彩映射、景深、镜头光晕 | 过亮/满屏雾也可能来自 bloom/曝光/体积光上采样，但根因在前级数据 |

**结论：** 公开技术分析描述的 BOTW 不是“简单 forward + 距离雾”，而是**延迟 G-buffer + 物理大气/体积雾 + forward 水面 + 体积光 + HDR 后处理**的复合管线。上一轮反编译得到的“G-buffer → 大气/雾 → 延迟光照 → 水面 → 体积光 → bloom/曝光”顺序与外部资料一致，没有结构性缺失。

### 1.2 CEDEC 2017 演讲与中文/英文转述

来源：CEDEC 2017 塞尔达美术/渲染演讲转述（游研社、网易、NGA、17173 等）。  
链接：
- https://www.yystv.cn/p/10817
- http://m.163.com/dy/article/I4P9GODJ0516BJGJ.html
- https://bbs.nga.cn/read.php?tid=40316220
- https://news.17173.com/z/zeldabotw/content/03062023/120522084.shtml

转述中与引擎结构有关的补充：

| 主题 | 内容 | 意义 |
|---|---|---|
| 渲染路径 | 介于 deferred 与 light pre-pass 之间，多光源逐萤火虫计算；并非纯 forward | 与本地 G-buffer（多个 render target + 延迟光照）一致 |
| 大气 | 全部实时渲染、不做预计算；沙漠沙尘暴/Korok 森林使用经典 fog 但与 Mie 散射混合 | BOTW 的雾是**多机制混合**：class-gated 雾层、距离/高度雾、体积散射、天气粒子；不能只看单一路径 |
| 空气湿度 `moisture` | 变量模拟空气湿度与闪光/环境变化 | 雾/反射/亮度随天气、区域、昼夜变化，可能与“某个版本突然异常”混淆 |
| 动态 cubemap | 用于 shadow volumes 与环境反射 | 水面/反射不是单帧静态输入 |
| 多距离大气 | 近/中/远距离使用不同大气散射变量 | 半分辨率/分级处理是原设计，不是移植省性能的临时方案 |
| 水面 | puddle 形成与蒸发；水面反射三层方案 | 水材质与全局天气/地表湿度有关 |
| 水下光照 | 水下像素光照在 1/4 分辨率下计算，配合 cel shading | 水面 pass 可能采样低分辨率水下光照/雾结果，TBDR 精度/采样坐标敏感 |

### 1.3 反编译与引擎文档

- `zeldaret/botw`（Switch 1.5.0 匹配反编译，约 20.26% code / 32.79% functions，2026-10-28 数据，不含资产、不可直接玩）：https://botw.link/about
- ZeldaMods wiki（executable、GraphicsSystem、ShaderArchives、Scene、WorldMgr 等符号/结构参考）：https://zeldamods.org/w_botw/index.php?title=Main_Page&printable=yes 、https://zeldamods.org/w_botw/index.php?title=Executable&mobileaction=toggle_view_desktop

这些资料确认了 BOTW 的渲染由 `GraphicsSystem`/多 pass 图形系统驱动，shader 以预编译包形式存在于 `ShaderArchives`，但公开进度不足以逐 shader 还原。本地 `work/glsl/gl/*.glsl` 的反编译链路是当前更细的一手证据。

## 二、TOTK：同引擎的迭代，不是新架构

来源：
- Digital Foundry TOTK 技术综述及转述：https://www.nintenderos.com/2023/05/analisis-tecnico-de-zelda-tears-of-the-kingdom-confirma-resolucion-framerate-y-numerosas-mejoras-respecto-a-breath-of-the-wild/ 、https://gamefaqs.gamespot.com/boards/189706-nintendo-switch/80440101
- ResetEra TOTK 画面/技术观察（Famiboards 转帖）：https://www.resetera.com/threads/the-legend-of-zelda-tears-of-the-kingdom-%E2%80%93-official-trailer-3.708209/page-96
- GamingBolt 画面分析：https://gamingbolt.com/the-legend-of-zelda-tears-of-the-kingdom-graphics-analysis-how-big-of-a-leap-is-it/amp

与 BOTW 的异同（公开观察）：

| 项目 | TOTK 相对 BOTW 的变化 | 对本地对照的意义 |
|---|---|---|
| 渲染架构 | 同引擎升级，不是重写 | BOTW 原始链路与 TOTK 的“能正常工作”的对照有效 |
| 大气/雾 | 沿用体积渲染与 fog in-scatter，质量同级；洞穴雾会响应林克移动；太阳位置影响雾/天空 | 雾机制仍与大气、光照耦合，不是单独 compare 开关 |
| 光照/GI | PBR 继续，GI 仍是 BOTW 方式但更新延迟/残影更少；阴影质量/距离提升 | TOTK 的 G-buffer/延迟光照组织可以当参考模板 |
| 水的材质响应 | 水面等材质对 PBR 的响应更准确 | 水黑/水透明更可能是前级 HDR/雾/延迟光照数据错，不是水 shader 独有 bug |
| 体积光 | shafts 仍稀少，属于同一体系 | 体积光亮度/上采样是全局过亮的候选之一 |
| 云 | 仍是 billboard/程序化，不是真体积云 | 不要把“看起来像云/雾”的 pass 误认为问题根因 |
| 分辨率/AA | FSR1 动态 900p→1080p，HDR bloom | 后期放大与 bloom 可能放大前级误差，但不会生成 tile 对齐的块状 |

**外部研究对 TOTK 的核心结论：** TOTK 没有重新设计一套“专门的雾 compare 判定”，它是在同一延迟/大气/体积体系上继续迭代。上一轮本地对照已确认：TOTK 使用通用 DEPTH16 EQUAL class marker + `D16_NUDGE_UNITS=0.2`（`TOTK_VK_D16TIE`），BOTW 则用 `gl_FragDepth = (classByte & mask)/255` 写 D16 tag。**两者都是 class/tag 机制，不是 BOTW 独有的异常写法。** 因此不应通过改 compare 运算来“修雾”。

## 三、把公开研究映射到本地原始链路

```text
[G-buffer 几何/材质 pass]
   p22-38 / p76: 6 个颜色目标 + 深度；albedo/normal/class/辅助通道
        │  （注意：c1==c2、c3==c4 同一 guest image 重复绑定）
        ▼
[半分辨率大气/雾]
   p39 清 D16 → p40 Tag A
   p75 主雾/大气 4 draws（EQUAL 门控 + 6 targets）
   p80 Tag B → p81 阴影散射修正
        │  （注意：c2==c3 是同图不同 layer，合法，不是重复槽）
        ▼
[延迟光照]
   p89 Tag C（D16 1280x720）
   p90 9 draws EQUAL 门控 → HDR B10G11R11
        │
        ▼
[水面]
   p92 forward 透明 draw；采样前级场景/大气/水下光照
        │
        ▼
[体积光 / 后处理]
   p94-102 体积光 → p103+ bloom/曝光/色调映射/UI
```

公开研究对这个结构的解释：

1. **为什么“水黑”与“雾”总是联动？** BOTW 的大气散射结果既是雾，也是进入延迟光照和 forward 水面的环境光/散射项；水面在延迟光照之后画，直接采样前级场景颜色与大气/体积参数。雾层/延迟光照的 G-buffer 或 HDR 数据一旦按 tile 损坏，水会先表现为不透明黑/透明/颜色块，整体曝光也会异常。
2. **为什么会有“过亮”而不是只变暗？** 大气/雾输出包含透射率与散射 radiance。若雾 pass 对不该写的像素重复写入（如 `FOG_ALWAYS`）、或体积光上采样重复叠加、或 G-buffer 材质 class 错导致延迟光照对同一像素重复加光，都会使 HDR 值整体偏高。公开资料里 BOTW 的 bloom/tonemap 是 HDR 链，前级过亮会被 bloom 进一步放大。
3. **为什么块是 tile 对齐而不是 shader 随机噪声？** 这不在公开的 Switch 侧研究里出现，因为它属于 TBDR 的 tile memory / render pass 语义问题，见 02 文档。

## 四、公开研究中的空白

- 没有公开资料逐 shader 说明 BOTW 的 `1b7a33a8` tag shader、`4eaf2408` 雾 VS 的具体实现；本地反编译仍是主要依据。
- 没有公开资料说 BOTW 使用“重复 MRT 槽”或“G-buffer 自读 feedback loop”——这些是移植层在 NVN→Vulkan/Metal 时暴露的语义差异，不会出现在 Switch 原版研究中。
- 没有公开资料给出 BOTW 在 TBDR 手机上的水/雾/亮度三症状组合；最接近的案例来自 BOTWRecompAndroid 和 MacNativeGames（见 03 文档）。
- 公开的 TOTK 研究对 D16 depth classification 的实现细节没有论述；MacNativeGames 的实测（`how-it-works.md`）是目前最具体的一手材料。

## 五、对本地讨论的结论

1. **原始链路（延迟 G-buffer + 半分辨率大气 + Tag/D16 门控 + forward 水面 + 体积光）有充分外部依据，先不要改架构。**
2. **雾、水、亮度症状都能由 G-buffer/雾层数据按 tile 损坏解释**；不需要假设“BOTW 的雾 compare 从一开始就是错的”。
3. **公开研究同时提醒要检查前级之外的系统项**：空气湿度/天气变量、近中远大气变量、HDR 曝光统计（1×1 目标），这些在 TBDR 移植上可能通过 GPU→CPU 回读/失效路径出错（见 03 文档的 Bottomless Bog 案例）。

---

### 本章主要来源

- ResetEra BOTW 技术分析：https://www.resetera.com/threads/zelda-breath-of-the-wild-the-technical-analysis.8197/ 及 `/page-6`
- CEDEC 2017 转述：https://www.yystv.cn/p/10817 、http://m.163.com/dy/article/I4P9GODJ0516BJGJ.html
- 17173 全文翻译：https://news.17173.com/z/zeldabotw/content/03062023/120522084.shtml
- NGA 转述：https://bbs.nga.cn/read.php?tid=40316220
- Digital Foundry TOTK 转述：https://gamefaqs.gamespot.com/boards/189706-nintendo-switch/80440101
- ResetEra TOTK 观察：https://www.resetera.com/threads/the-legend-of-zelda-tears-of-the-kingdom-%E2%80%93-official-trailer-3.708209/page-96
- GamingBolt TOTK 分析：https://gamingbolt.com/the-legend-of-zelda-tears-of-the-kingdom-graphics-analysis-how-big-of-a-leap-is-it/amp
- zeldaret/botw：https://botw.link/about
- ZeldaMods：https://zeldamods.org/w_botw/index.php?title=Main_Page&printable=yes