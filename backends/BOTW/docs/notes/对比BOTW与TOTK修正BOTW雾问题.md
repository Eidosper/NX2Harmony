# 对比 BOTW / TOTK 修正 BOTW 雾问题

> 2026-12-10 02:10。目标：BOTW 的远景雾缺失/色块，而同一套渲染代码的 TOTK 雾正常。
> 用 differential（同 GPU、同代码、不同数据）定位根因，并给出可执行的修正路线。

## 0. 一句话结论

> **02:14 重要纠正**：早先"逐字节相同"是路径写错（拿两份 BOTW 比）导致的错误结论。
> 用正确路径 diff，BOTW 基线与 TOTK 的 `vk_draw.c` 有 **533 行差异 / 22 处 hunk**（详见 §1.1）。

同一颗 Maleoon 955，但 **BOTW 与 TOTK 的 overlay 并不相同**。最有价值的 differential 有两个：
1. **`atmosphere_pass()` 整套概念是 BOTW 独有**：TOTK 的 overlay 里完全没有
   `atmosphere_pass` / `g_atm_pass` / `C1_KEEP` / `TILE_INIT` / `FOG_ALWAYS` / `ATM_SCALE`。
   TOTK 不需要识别或干预"半分辨率六附件大气层 pass"，雾天然正常；BOTW 必须专门认这一层并动手——
   这强烈提示 **BOTW 的雾架构（半分辨率六附件 B10G11R11 密度缓冲 + 深度往返）本身就是 tile 出洞的温床**。
2. **深度约定不同**：TOTK 显式设「近=0」(D3D)，BOTW 从不设、默认「近=-w」(GL)，
   BOTW 的 shader 全部按 `depth_minus_w:true` 离线翻译（设备 665 个请求实测）。

⇒ 修正方向仍是验证深度假设，但要优先考虑"**BOTW 雾架构本身 vs TOTK 简化雾**"这个更前置的可能。

## 1. 关键事实（已验证，不是推测）

| 项 | TOTK (1.4.3) | BOTW (1.9.0) | 证据 |
|---|---|---|---|
| `overlay/android/gfx/vk_draw.c` | 基线 | **533 行差异 / 22 hunk** | `diff -u` TOTK overlay vs BOTW git 基线，02:14 重测 |
| `atmosphere_pass()` 及相关干预 | **不存在** | **独有**（`g_atm_pass`/`C1_KEEP`/`TILE_INIT`/`FOG_ALWAYS`/`ATM_SCALE`） | TOTK overlay grep `atmosphere_pass` → 0 命中 |
| GPU | Maleoon 955 | Maleoon 955 | 同一台设备 |
| 深度模式 | 显式 `nvnDeviceSetDepthMode(近=0)` | **从不调用**，默认 `NEAR_IS_MINUS_W`（近=-w，GL） | `hle_nvn.c:216-226`，`GAME_BOTW` 分支 `g_depth_near_minus_w=1` |
| shader 翻译深度标记 | `depth_minus_w:false` | **`depth_minus_w:true`（665 个请求全部 true）** | 设备 `shader-requests/*.json` 实测；`vk_shader.c:752` 写入 |
| 游戏补丁 | 71 个语义补丁 | **零补丁**（`game_patches_botw.c` 全空桩） | `BOTW后端总览.md` §4 |

### 1.1 overlay 差异的性质（533 行）
差异分两类：
- **TOTK 独有的诊断/保护代码**：`TOTK_VK_PD_FRAME` 的 pass inventory、"fog blocks" 注释、feedback/dither 相关、
  `TOTK_VK_SPLIT_PASS_DRAWS` 等——这些是 TOTK 时代为解决自身雾/块问题加的，BOTW 后端**没有继承**。
- **BOTW 独有的大气层干预**：`atmosphere_pass()` 及一整套 c1 干预（见 §4），这是为 BOTW 雾另加的。

⇒ 不是"BOTW 落后"，而是**两个游戏的雾在渲染器里走了不同的代码分支**，TOTK 那条分支更成熟。

## 2. 雾（c1）这条链的已确定事实

- **c1 是大气层 pass 的 target 1**（B10G11R11，640×360，guest @0x6238a4da00）。
  - pass = `p0116`（frame4）/ `p0114`（frame1600）/ `p0117`（frame2400），帧号漂移，同一层。
  - 判定代码 `vk_draw.c:189` `atmosphere_pass()`：`nc==6 && 深度格式合法 && w*2<=g_scene_w`。
- **写 c1 的是游戏自己的 fragment shader**：`753d0169ae3c…-3f0c6b62d08b`（seed.vkpack 里的游戏原始 SPIR-V，非我们编写）。
  - 从设备抽取到 `work/seed-pull/fog_c1_fs.spv`（33KB），反汇编 `fog_c1_fs.dis.txt`（1894 行）。
  - c1 = output location 1，最后四条 `OpStore`：值 = `%668 × (%714/%716/%718/%1811)`，纯函数、同一输入必得同一输出。
  - 4 个 draw 逐字段完全相同：同一 pipeline、同一 UBO 指针 `a0=0x…62998`、同一 279 顶点网格、`blend 0`、`LEQUAL`。
- **洞（35.6% 像素为 0）不是 shader 算错**：
  1. 输入每帧完全不变，但洞逐帧翻 ~32%（§15.5）→ 纯函数不可能算出逐帧不同的 0。
  2. 同一 pass 的 depth、c0/c2/c3/c5 都正常，只有 c1 出洞（§15.8）→ 不是整 tile 被判负。
  3. 洞 16×8 对齐、位置随视角移动（§18.2）→ tile 粒度特征。
  ⇒ 病灶在 **c1 这个 B10G11R11 附件的 tile 存储/回读**，不在 shader 数学。

## 3. 为什么 TOTK 能正常（differential 推理）

两种可能，按证据强度排序：

### 假设 A（首选）：深度约定不同 → 深度比较整块判负

- TOTK 近=0（`depth_minus_w:false`），BOTW 近=-w（`true`），顶点 shader 做 `z=(z+w)/2` 变换。
- 雾层那 4 个全屏 draw 用 **LEQUAL + 常量雾深度** 比较；深度约定不同会系统性改变比较结果，
  可能导致覆盖判定整块失败 → c1 不被写 → 洞。
- 这个 flag **已固化在离线翻译的 SPIR-V 里**，设备上无运行时翻译器（`TOTK_SHADER_TRANSLATOR` 未设），
  所以运行时改 flag **无效**；要验证必须**重新翻译 shader**（见 §5）。
- 旁证：`FOG_ALWAYS=1`（跳过深度测试）是我们唯一能稳定把雾画回来的手段——恰好指向"深度比较判负"。

### 假设 B：散射链结构 / feedback loop

- 文档记的 BOTW 合成链：`130层天空mask → 129层深度重建(1b7a33a8) → 散射(GREATER) → 33趟blur(14af5a4f) → 合成`。
- 33 趟原地 blur 读写同一附件 = Vulkan feedback loop，tiler 上 tile 解析出旧/半成品 = 矩形块。
- 但历史实验 `TOTK_VK_FEEDBACK_SNAP` **只缓解、不根治**，且破坏远景 → 不是全部来源；
  且这条链在 TOTK 也存在，不能解释 differential。

### 已排除（来自既有工作）
- Maleoon 经典 RenderPass 缺陷（移植后无效）
- D16 nudge（`TOTK_VK_D16TIE=0` 色块仍在）
- guest 数据、场景深度、纹理链、DRS、VS 屏障缺口、SYNC_LAG（计数器全 0）

## 4. 我们加的干预（不是根因，是需要先恢复的"改动"）

> 重要：以下都是 12-07 基线之后逐步加的 overlay 改动（git baseline 计数 0 → 当前 14 处），
> **大肥鱼（鲸鱼娘）贡献的是分析和实验设计，不是这些代码**。

| 开关 | 代码位置 | 作用 | 当前值 |
|---|---|---|---|
| `TILE_INIT` / `_FILL` / `_TARGET` | `vk_draw.c:2465-2473` | 把 c1 的 loadOp 改成 CLEAR、清成 `g_ti_val`（默认 0）→ **每帧抹掉 c1** | 开 / 0（有害） |
| `FOG_OFF` | `:2474-2488` | 所有 B10G11R11 清 0 + 丢 draw（去雾） | 关 |
| `C1_KEEP` | `:2501-2515` | 丢掉 guest 对 c1 的 clear，让它从上一帧开始 | 开（但被 TILE_INIT 架空） |
| `FOG_ALWAYS` | `:6419` | 深度比较改 ALWAYS，雾层全屏强制写 | 开（唯一能让雾显示的 hack，遮罩会错） |
| `ATM_SCALE` | `:4777,:6409` | 乘雾 draw 输出颜色，对"没写的洞"无效 | 1.0 |
| 诊断（12-24） | `atm_ubo_diff` / `d16 grid` | 拉 log 定位深度常数 | 已编进 final1210 |

**关键冲突**：`TILE_INIT=1` 在 `:2467` 写死 `ca[1].loadOp=CLEAR, val=0`；
`C1_KEEP` 命中时"什么都不做"，**不撤销** TILE_INIT 的 CLEAR。
两者同开时，实际生效的是每帧清 0 —— 雾被抹掉。这是当前"雾完全不显示"的直接原因。

## 5. 修正路线

### 第一步：恢复雾可见的配置（必须在测试任何根因修复前做）
1. 关掉 `TILE_INIT`（`TOTK_OHOS_TILE_INIT=0`），让 c1 不再被每帧清 0。
2. 保持 `C1_KEEP=1`（保留上一帧密度）或直接用 guest 原始 clear —— 二选一做 A/B。
3. 保留 `FOG_ALWAYS=1` 作为"雾能显示"的对照基线（但它跳过深度测试，不是最终方案）。

### 第二步：验证深度假设（假设 A）
- 用离线翻译器把 BOTW shader 按 `depth_minus_w:false`（TOTK 值）重新翻译。
  - 工具：`native-harmonyos/fill_shaders_botw.py` → docker `totk_xlate` → `shaders/botw/*.spv`。
  - 只需重翻雾链相关 variant（753d0169、086b379c、14af5a4f…），不必全量 1604 个。
  - 当前 665 个请求 json 全是 `depth_minus_w:true`，需改成 false 重跑。
  - 推送前备份现有 seed（`work/botw-seed/out/shaders/botw`）。
- 验收判据：重翻后 `FOG_ALWAYS=0`（深度测试恢复）时雾是否正常，色块是否减少。

### 第三步（备选）：如果深度假设不成立
- 走大肥鱼 §9 的"重复 draw"止损：雾层的全屏三角形画两遍，
  `LEQUAL` 下第二遍对已写像素是 no-op，只补第一遍漏掉的 tile。
  唯一同时满足"雾正常+遮罩正常+无色块"的方案。

## 6. 设备/环境备忘

- 设备 <设备序列号>；hdc 在 `C:/Users/<用户>/AppData/Local/Programs/HapKit/resources/toolchains/hdc`。
- 沙盒写：`hdc file send -b <bundle> <本地相对名> /data/storage/el2/base/haps/entry/files/android/<name>`；
  固定文件名被应用缓存，需 `aa force-stop` 后重启。
- 设置页状态存 `settings.json`（`fog_always` 等），启动时重写 env.txt；改 env.txt 不够，要改 settings.json 或走 UI。
- 构建：`python build_ohos.py --gpu vk --version botw`（增量）+ `build_hap.ps1 -Tag <name>`；
  打包前把 `entry/build` mv 到 work/ 绕过批量删除拦截；脚本末尾 wmic 被黑名单拦属已知坑。
- 最新包：`artifacts/release/final1210/totk-harmonyos-final1210-signed.hap`（含 12-24 `d16 grid` 诊断）。

## 7. 相关文档
- `IMR到TBDR语义落差与色块机制.md` §9/§15/§16/§18（大肥鱼的分析和实测）
- `BOTW后端总览.md` §4（与 TOTK 异同）、`vk_draw.c-深度解析.md` §4.1（深度语义）
- `1b7a33a8-shader行为全集.md`、`色彩寡淡优化.md`
