# Cemu 去雾插件 RemoveFog 分析 —— 对 nx2harmony 色块问题的意义

> 2026-12-08 02:20 初稿；20:10 用户 git clone 成功后补 §6
> 来源：https://github.com/kailous/Botw-graphicPacks-cn/tree/main/Mods/RemoveFog
> 本地副本（初稿，curl 逐文件）：`参考项目/Botw-graphicPacks-cn/Mods/RemoveFog/`（9 shader + rules.txt）
> **完整仓库（用户后拉）：`参考项目/Botw-graphicPacks-cn/Botw-graphicPacks-cn-main/Botw-graphicPacks-cn-main/`，68 ps + 45 vs shader patch**
> 说明：这是 Cemu 图形包中文翻译版（汉化 RainForest，去雾原作者 SkalFate）。

## 0. 一句话结论

这个插件证明了一件对我们很关键的事：**BOTW 的远雾不是一个独立全屏后处理，而是编码在多个几何体 shader 的多个颜色输出（MRT）里，其中雾色是 `passPixelColor1`，浓度是一个可乘的标量 `dflevel`。** 这给了"保留雾层次、只压掉色块"的理论入口，是我们之前"要么全关雾、要么修根因"二元选择之外的第三条路。

---

## 1. 插件结构

`Mods/RemoveFog/` 共 10 个文件：

| 文件 | 用途（文件头注释原文） | 注入参数 |
|---|---|---|
| `rules.txt` | 中文设置菜单，14.5 KB，6 大类参数 | 全部 |
| `bec68ec6f40a864f_00fffff249259249_ps.txt` | **Affects distant area fog rgb, distance lighting, ground lighting** | `distantlight`, `dflevel`, `dfred/green/blue` |
| `fb2e18ae56397ca7_00fffff249259249_ps.txt` | Affects Trees Bushes and Vines | `distantlight`(gli) |
| `2e2543216c04766d_0000000079249749_ps.txt` | Water RGB and edge clarity and Distant Water Fog | `distantfoglevel` |
| `1c7db40ff5d693ab_001ffffe4924b249_ps.txt` | Links and all NPCs RGB renderer, all npcs fog rgb renderer | `npcfog*` |
| `527591781440691a_000000000001c24b_ps.txt` | Fog Clouds in the distance | `fieldfogcloudsopacity`, RGB |
| `699b238ae15d113b_00000000000000e1_ps.txt` | Ganons Castle Moat Fog | `castlebasefog*` |
| `29c30aaa023dc7e6_0000000000000709_ps.txt` | Ganons middle and bottom big swirl | `castleaura*` |
| `397f3d8521c96e30_0000000000000709_ps.txt` | ganons castle swirl shader | `castleaura*` |
| `5a8eb2055c65a0c2_0000000000003849_ps.txt` | Something Close to Aura RGB | `castleaura*` |

`rules.txt` 的 6 类：`$distantlighting`、`$distantfoglevel`+RGB、`$fieldfogclouds*`、`$npcfog*`、`$castlebasefog*`、`$castleaura*`。每个都有 0%/10%/…/100% 预设。**去雾的社区标准做法是把 `dflevel` 调小（0=迷雾 0%），不是删 shader。**

## 2. 核心发现：雾色是 MRT 里的一个输出通道

`bec68ec6f40a864f`（远雾主 shader）末尾的出口代码（原文第 989–992 行）：

```glsl
passPixelColor0 = vec4(R0i.x, R0i.y, R0i.z * distantlight, R0i.w);   // x 阴影锐度，z 远处照明亮度
passPixelColor1 = vec4(R1i.x*dfred, R1i.y*dfgreen, R1i.z*dfblue, R1i.w) * dflevel;  // ← 雾色 + 浓度
passPixelColor2 = vec4(R2i.x, R2i.y, R2i.z, R2i.w);   // 地面颜色 RGB
passPixelColor3 = vec4(R3i.x, R3i.y, R3i.z, R3i.w);   // 水体边缘
passPixelColor4 = vec4(R4i.x, R4i.y, R4i.z, R4i.w);   // （阴影）
```

注入方式极简：Cemu 在编译前把 GLSL 里的 `#define dflevel $distantfoglevel` 替换成预设数值，**只改常数、不改算法**。这就是全部"黑科技"。

**和我们的关联**：`1b7a33a8` 的诊断里出现过 "6 个颜色附件（c0..c5 + d）" 的形态 → 就是这类 MRT G-buffer pass。这套体系里：

- `1b7a33a8` 写的是**深度 tag**（8 位掩码与运算，见 `色块代码级成因分析.md §8.2`）；
- `bec68ec6f40a864f` 这类几何 shader 写的是**雾色 MRT**（c1 = 雾），并且它大概率依赖 `1b7a33a8` 的 tag 决定"这个像素要不要加雾"。

## 3. 为什么这对色块问题有意义

我们卡住的三难（雾正常 + 遮罩正常 + 色块消失）里，"色块"的像素级定义是：**周围山体是蓝灰（有雾），色块是黄褐（该 tile 没雾）**（§11.1 已证实）。也就是说色块 = 同一个 shader 在少数 tile 上没写雾色。

Cemu 插件一直在这里改 `dflevel` 且社区用了很多年没见过"随机 tile 色块" → 强证据：**色块不是雾 shader 本身的算法/参数问题，而是我们移植执行层的问题**（tile 漏绘，与 §9 结论一致）。

但它给了一条可操作的止损新思路 —— **第三条路**：

> 不去修 tile 漏绘（根因未锁定），也不全关雾（破坏遮罩），而是**雾色改用不依赖 tag 的写法**：让所有像素的雾色都按 `dflevel × 常数` 算，不再因 tag 缺失而露出黄褐原色。

具体要做的是：在我们的 shader 翻译/执行链里找到 `bec68ec6f40a864f` 对应的 SPIR-V，看它读 tag 的那一步，改成一个让"没 tag"也走雾色的行为。这比改 `vk_draw.c` 的 barrier 更接近根因，因为 tag 是 "没被写" 而不是 "写错值"。

## 4. 局限与待确认

- Cemu 的 shader hash（`bec68ec6f40a864f` 等 16 hex）是 **Cemu 自己的 GLSL recompiler 标识**，和 nx2harmony 的 key（SHA256 of NVN control+code，64 hex）是两套体系，**不能直接对应**。
- 该包是 **Wii U 版**（rules.txt 的 titleId `00050000101C9300/101C9400/101C9500`）的 Cemu 图形包；我们跑的是 **Switch 1.9.0**。两版 shader 高度同源但非逐字节相同。
- **实测：按常数指纹反查失败**。用 `bec68ec6f40a864f` 里的 `0x3f6e896b` / `0x3f895ef0` / `0x3fc90da4` 在设备种子包（`work/seed-pull/seed.vkpack`，28824 条 / 其中约半数 `.spv`）里搜：三指纹同时命中 0 个、单指纹命中 0 个。方法本身已用已知 shader 验证正确（`1b7a33a8` 的 `255.0`=`0x437f0000` 能命中），所以结论是**两版 shader 常数确实不同**，不是搜索方法错。⇒ 想建立映射只能靠人肉读 GLSL 语义 + 对应 SPIR-V 结构，或拿 Switch 版 Cemu 的同类图形包。
- `passPixelColor1` 具体哪一位是"雾强度"、它和 tag 的关系，需要拿到我们这边对应 SPIR-V 反汇编才能定论。**在此之前不要动代码。**

## 5. 文件清单与复现

```bash
# 已下载到本地：
参考项目/Botw-graphicPacks-cn/Mods/RemoveFog/   # 9 shaders + rules.txt
参考项目/Botw-graphicPacks-cn/README.md

# git clone 失败时的逐文件下载（raw 直连可用）：
BASE=https://raw.githubusercontent.com/kailous/Botw-graphicPacks-cn/main/Mods/RemoveFog
for f in rules.txt bec68ec6f40a864f_00fffff249259249_ps.txt ...; do
  curl -sSL "$BASE/$f" -o "$f"
done
```

---

## 6. 完整仓库补查（2026-12-08 20:10，用户 git clone 成功）

用户把完整仓库拉下来：`参考项目/Botw-graphicPacks-cn/Botw-graphicPacks-cn-main/Botw-graphicPacks-cn-main/`。规模：**68 个 `_ps.txt` + 45 个 `_vs.txt`**，比初稿 curl 拿到的 9 个多了一个数量级。补查结论：

### 6.1 顶层结构（全是 Cemu 图形包标准分类）

| 目录 | 内容 |
|---|---|
| `Mods/` | RemoveFog、Color/CelShading、DrawDistance、Weather、DayLength、FPS++、ExtendedMemory 等 30+ 功能包 |
| `Mods+/`、`Enhancements/` | 服装、神兽激光、神庙反射、清晰度预设 |
| `Display/` | Graphics（AA / 各种 blur / 分辨率）、Camera、UI |
| `Workarounds/` | **GPU 驱动特定 bug 规避**（下节重点） |
| `Cheats/` | 作弊码 |

全部 titleId 都是 `00050000101C9300/9400/9500` = **Wii U 版 Cemu 包**。仓库里**没有任何 Switch 1.9.0 shader**，也搜不到 `1b7a33a8`/`086b379c` → §4 的"跨版本无法直接映射"结论不变，完整仓库也没带来能直接对应的 key。

### 6.2 关键新发现：`Workarounds/` —— Cemu 社区处理 GPU 驱动缺陷的标准手法

这是初稿没看到的、对我们**最有参考价值**的部分。Cemu 遇到 GPU 厂商特定渲染 bug 时，做法是**改 shader patch 本身**，而不是改模拟器渲染状态机：

| Workaround | 用途（原文） | 手法 |
|---|---|---|
| `GrassWorkaround/7fb9a624..._ps.txt` | "Fixing grass flattening when **VK_EXT_custom_border_color isn't supported by the driver**" | 在采样后手动补：`if(uv<=0‖uv>=1) uv=vec2(0.5)` —— 用 shader 代码模拟驱动缺失的 border color |
| `NVIDIAStretchedClouds/73ddf96c..._vs.txt` | NVIDIA+OpenGL 低云被拉伸 | 改 `SET_POSITION` 宏，补 OpenGL NDC z 变换 |
| `NVIDIAExplosionSmoke/`（9 个 vs） | NVIDIA+OpenGL 烟雾/爆炸粒子错乱 | 每个粒子 shader 单独 patch |
| `AMDShaderCrash/97bc44a5..._vs.txt`（237 B） | AMD+OpenGL shader 崩溃 | 直接把 main 替换成 `gl_Position = vec4(0.0);` 空壳（暴力跳过崩溃 shader） |
| `IntelShadows/`、`AmdIntelShadows/`、`KakarikoTorchShadows/` | Intel/AMD 阴影错误 | 阴影 shader patch |

**对我们的启示**：我们在 `vk_draw.c` 里堆 barrier / 拆 pass / D16TIE 那些实验，本质是"改渲染器状态机"；而 Cemu 社区对同类"GPU 特定渲染错误"的成熟解法是**在 shader 层补一行**。尤其 `GrassWorkaround`——驱动缺一个扩展导致采样边界行为错误 → 画面局部异常（草被压平），和我们"tag 缺失导致局部 tile 没雾、露黄褐"是**结构同构**的：都是"某个运行时输入不在预期状态 → 局部像素错"。

### 6.3 另一个线索：`Self-Shadowing Mask Fix Blur`

`Display/Graphics/44b73ce02e05c2e6`(竖) + `93f16bf1d083933b`(横) = **"Self-Shadowing Mask Fix Blur"**。说明 BOTW 原生的自阴影遮罩本身就带一对 H/V blur pass 来修 mask。这印证我们 `1b7a33a8` 那套"8 位 tag + 下游 blur 遮罩"的游戏原生设计里，mask 的正确性依赖多级 blur 链——任何一级 tag 漏写都会被 blur 放大成块。与 §11.1 像素级观察一致。

### 6.4 更新后的判断

- 这个仓库**不能直接给出色块修复**（它是 shader 算法/参数层，我们是执行层 tile 漏绘，且版本不同）。
- 但它提供了两条之前没有的思路：
  1. **shader 层止损**（`GrassWorkaround` 模式）：如果我们能把 `bec68ec6f40a864f` 对应 SPIR-V 里"读 tag 决定是否上雾"的逻辑改成"tag 缺失也按默认雾色算"，就是在 shader 层补齐缺失输入——比 `vk_draw.c` 堆 barrier 更接近 Cemu 社区的成熟做法。**前提仍是先拿到该 shader 的 SPIR-V 反汇编**（§4 未解）。
  2. **暴力跳过**（`AMDShaderCrash` 模式）：把问题 shader 换成空壳。已证实等价于 skipfs `1b7a33a8`（色块消失但遮罩固定），不满足三难约束，不可用。
- **不盲目改代码**：§4 的映射难题仍在，拿到我们这边对应 SPIR-V 之前，任何 shader 改动都是猜。
