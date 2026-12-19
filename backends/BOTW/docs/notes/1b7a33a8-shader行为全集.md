# fs `1b7a33a8` 行为全集

> 编写时间：2026-12-08 20:45
> 目的：把散落在多份文档、实验记录、反汇编、pass dump 里关于这一个 shader 的所有已知事实，集中成一份可查的"档案"。
> 一句话定位：**它是每帧跑 3 次的 8 位深度标记（tag）pass，把源 D16 深度按位与一个 8 位掩码后写回深度；本体数学精确无误，色块出在它的输入 tile / 输出可见性（执行层），不在 shader 本身。**

---

## 0. 身份卡

| 项 | 值 |
|---|---|
| 完整 key | `1b7a33a867bfa7978d8752a0fba111684308c3874efca4f63fe6b8070b13a910` |
| 带变体 | `…-b7530f698e76`（`.vv`：`tex:0=2d`，与 `086b379c` 共用同一变体答案） |
| key 来源 | `vk_shader.c:824–826`：`SHA256(NVN shader control + code)` 的前 64 hex → **内容哈希，跨移植一致**（BOTW 1.9.0） |
| 阶段 | fragment（`stage 1`），`depth 1`（fs 主动写深度），`fout`（**无颜色输出**） |
| 配套 VS | 低分辨率版 `6f39e369e950316c…`；720p/1024 版 `0d2aee23b1e5eee…`；MRT 版 `c14269696ff0e3a…` |
| 层号 | **会漂移**：DeepSeek 会话记 129；00:23 会话 128；另一次 cycle 日志记 129/248。**只能用 fs key 跟踪**，`skipfs` 写 `1b7a33a8` 前缀 |
| 每帧 draw 数 | **3**（`cyc.log`：`no paint layer 129/248 fs 1b7a33a8 draws 3`） |
| 首次定性 | "深度重建/降采样" → **已推翻** → 现定论："8 位深度 **tag** pass"（`色块代码级成因分析.md` §8） |

反汇编产物（本地）：
- `work/seed-pull/1b7a33a8….spvasm`（fragment，188 行）
- `work/seed-pull/6f39e369….spvasm`（vertex，325 行）
- `work/seed-pull/seed.vkpack`（393,746,497 B，含全套三件套，28824 条目）

---

## 1. Shader 本体做了什么（逐段，来自 SPIR-V 反汇编）

### 1.1 fragment（`1b7a33a8`）

入口 `OpEntryPoint Fragment %29 "main" %gl_FragCoord %23 %gl_FragDepth`，`ExecutionMode DepthReplacing`。**唯一输出是 `gl_FragDepth`**；`colour mask 0`，不写任何颜色。全部 24 个真运算的等价伪代码：

```glsl
// in0 = Location 0 的插值 varying；gl_FragCoord.w = 1/w_clip
w    = gl_FragCoord.w;
uv   = vec2(1.0/w * (in0.x * w), 1.0/w * (in0.y * w));   // 代数上就是 in0.xy
uv   = any(isnan(uv)) ? vec2(0.0) : uv;                   // NaN 保护
d    = texture(fp_t_tcb_8, uv).x;                         // 采样 2D 深度图，0..1
mask = uint(max(trunc(in0.z), 0.0));                      // 8 位掩码
byte = uint(max(trunc(d * 255.0), 0.0));                  // 深度截成 8 位（取高 8 位）
gl_FragDepth = float(byte & mask) * (1.0/255.0);           // 位与后还原 0..1
```

逐条细节：
- `uv` 的 `1/w × (in0.xy × w)` 是透视校正插值还原，**代数上等于 `in0.xy`**（全屏 UV）。
- `OpIsNan` + `OpSelect`：uv 任一分量为 NaN 则归零，是保护性写法。
- 采样的是 `fp_t_tcb_8`（set0 binding1，`OpTypeImage %float 2D … 1 Unknown`），**单通道取 `.x`**。
- `mask` 来自 `in0.z`，经 `Trunc → FMax(0) → ConvertFToU`。
- `byte & mask` 是 `OpBitwiseAnd`，再 `ConvertUToF × 1/255` 写深度。

配套的**顶点 shader**（`6f39e369`）确认三个量：
- `in0.xy = (attr.xy − u_c1[0][0]) × (1/textureSize)` → 全屏 UV（`u_c1[0][0] = 0.01`）。
- `in0.z = u_c3[0][1][1] × 255.0` → **整趟绘制恒定的 uniform**，不逐顶点变化（所以不存在"掩码被插值糊掉"）。
- `gl_Position` = 全屏三角形（`prim 4 count 3`）。

### 1.2 它声明了但没用的能力

SPIR-V 头部带：
- `OpCapability Float64` —— 但无 `OpTypeFloat 64`，被 `vk_shader.c:596–609` 安全剥离。
- `OpCapability FragmentShaderPixelInterlockEXT` + `OpExtension "SPV_EXT_fragment_shader_interlock"` —— **一条 interlock 指令都没用**。曾做"剥掉该扩展"的 A/B 实验（`work/vk_shader.c.bak-interlock-20261208-015500`，源码已回滚）→ 用户实测**无变化**。理由：interlock 是确定性状态，不可能造成随机漏 tile。

### 1.3 数值精确性（三条算出来的否定结论）

1. **8 位量化字节精确**：65536 个 D16 取值全跑 `trunc(f32(f32(k/65535)*255))` vs `floor(k/257)` → **0 处不一致**。
2. **D16 写回精确**：`j/255` 在 D16 里恰为 `j*257`，可精确表示；`spirv_depth_nudge()` 加的 `0.2/65535` 落在 `j*257+0.2`，四舍五入回原位、无害 → 解释了 `TOTK_VK_D16TIE=0` A/B 无变化（本就不该有影响）。
3. **无状态纯函数**：输出只由 (采样深度, uniform 掩码) 决定，与上一帧无关 → **任何形态的编译错误（翻译错 / 驱动 ISA 编错）都不可能在这函数上产生"每帧随机、旋转消失"的块**。

> **§1.3 是本 shader 行为全集里最重要的判据**：它把"凶手"从 shader 本体挪到了输入/输出可见性。

---

## 2. 每帧的三种 pass 形态

`layer cycle` 记 `draws 3`，pass dump（`work/dump-index.txt`、`f751-index.txt`）与实时 L130 诊断（`work/l130-1b7a33a8-diag.txt`）交叉确认：每帧这 3 次 draw 是**同一 fs 挂在三种不同 pass 配置上**：

| # | 分辨率 / 附件 | 深度附件 | 采样源 | VS | 证据 |
|---|---|---|---|---|---|
| A | **640×360 depth-only**，`colour 0` | `fmt 124` D16 @`0x623494fc00` | `fmt 37` D16 1280×720 lv1 @`0x62341cf800` | `6f39e369` | `l130` diag 第 1/7/13 行；`dump-index.txt:2414` |
| B | **640×360 MRT c0..c5** | `fmt 124` D16 @`0x623494fc00` | 同上 | `c1426969` | `l130` diag 第 3 行；`dump-index.txt:3750` `p0122 colour 6` |
| C | **1280×720（或 1024×576）带 c0** | `fmt 124` D16 @`0x62351ecc00` | 同上 | `0d2aee23` | `l130` diag 第 4 行；`dump-index.txt:3792` |

三种形态的**共同状态**（每次都一致）：
```
prim 4 count 3 (全屏三角形) | depth test 1 write 1 func 8 | fs depth 1 | early 0
blend 0 | colour mask 0 | scissor = viewport = pass 分辨率
```
- `func 8` → `vk_compare(f) = f−1` 映射（`vk_fmt.c:181`）→ `VK_COMPARE_OP_GREATER`。
- `GREATER` 在这里**只是"清零后 tag≠0 的像素才允许写"的写使能**，不是 min/max 合并；早期文档说"GREATER 取最近/最远深度"是误读，已推翻。
- `early 0`：fs 写深度 → 关闭 early-Z。
- `colour mask 0`：即便 pass 带 c0..c5，这个 shader 也不写颜色 → MRT 附件是**给同 pass 里其它 draw 用的**，不是它自己写。

**关键内存事实**：采样源 `0x62341cf800`（fmt 37 D16 1280×720 lv1）与写入目标 `0x623494fc00`（fmt 124 D16 640×360）**guest 地址不同，是两张图** → 严格 feedback loop 不成立（`FEEDBACK_CUT` 实验因此不命中，`SAME-AS-PASS-DEPTH` 0 次）。早期 `vt0 = ft0` 的"同图不同 mip"判断来自低分辨率 dump 的一个特例（`fmt 0x25 @0x6235160800` 读写同址），但那是另一条路径，不是色块场景。

---

## 3. 它在管线中的位置（数据流）

```
主场景 D32F 深度 (fmt 126)
        ↓  1b7a33a8：读源 D16 → 截 8 位 & mask → 写 tag 深度 (fmt 124, 640×360)
   tag 深度（离散 k/255）
        ↓  086b379c：天空 mask（天空=1 / 地面=0）读 tag
   sky mask / 深度相关集合
        ↓  散射绘制 GREATER（远处/中距才写雾）→ B10G11R11
        ↓  33 趟 H/V blur（fs 14af5a4f，512×288→16×9）
        ↓  合成 1280×720 → 最终 1920×1080
```

- 下游 `086b379c` 是**天空遮罩层**（层号也漂移：00:23 会话 129，DeepSeek 记 130），它读 `1b7a33a8` 产出的 tag。
- 位平面判断（stencil-in-depth）：下游拿到的深度恰为 `k/255`，用离散值判断 tag 位。
- 所以 `1b7a33a8` **不是雾本身**，是雾/遮罩判断所依赖的 tag 生成器。禁掉它 = tag 停止更新 = 遮罩冻结（观察到"天空遮罩固定"）。

---

## 4. 引擎侧（nx2harmony）对它的处理

全部在 `vk_draw.c`：

| 位置 | 行为 |
|---|---|
| `6009–6033` | `TOTK_VK_L130=1` 诊断：**注释直接点名** "mask layer fs 086b379c / depth reconstruction 1b7a33a8"，打印 pass 目标/采样纹理/深度状态 |
| `2114–2145` | `skipfs` / `cycle` 逐层禁绘（诊断工具） |
| `4587–4589` | **fs 写深度 + D16 专门处理**：`d16spec = D16_NUDGE_UNITS/65535` specialization 注入（`depth_spec` 标志） |
| `641–645` | `d16_clear()` / `d16tie_on()`：`TOTK_VK_D16TIE` nudge 机制，`D16_NUDGE_UNITS = 0.2f` |
| `2337` / `2916` | 深度附件绑定 / depth clear 的 D16 nudge |
| `429–432` / `1865–1866` | 深度格式位宽表 / 格式识别 |
| `1406` | 独立的 VS 采样未 flush tile memory 修复（无条件给 `dstStageMask` 加 `VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT`）——**修的是 pass 边界 VS 读，不是 pass 内 fragment feedback** |
| `1425–1428` | feedback loop / fog blocks 注释（pass 内 fragment 读同 pass 附件 → tiler 未定义，仍存在） |
| `2237–2255`（本次新增） | `lay_frame()` 里层表导出钩子：检测 `laylist_req` → 写 `laylist.txt`，供 PC 层调试器读取 |

**引擎对这层唯一的"特殊照顾"就是 D16 nudge**，而 §1.3 已证明它对本 shader 无效。

---

## 5. 编译链路（三层，实际发生两层）

1. **PC 离线**：BNSH → SPIR-V，`artifacts/xlate-ohos/totk_xlate`（Ryujinx 1.3.2 fork，`UPSTREAM_PIN=e3c915fc`），唯一补丁是 Maleoon 256B storage-buffer 对齐。产物 `<key>-<变体>.spv/.vk` + `<key>.vv`，装在 `seed.vkpack`。
2. **设备加载时改 SPIR-V**（`vk_shader.c shader_load`）：FS set0→1、补 rw、`vk_spirv_early_tests()`、`spirv_depth_nudge()`、alpha test、subgroup32、`spirv_barrier_safe_returns()`、剥 Float64。（interlock 剥离是实验分支，已回滚。）
3. **驱动**：`vkCreateGraphicsPipelines` → Maleoon ISA，落 `state/vk-pipeline-cache.bin`。

**本项目没有运行时 shader 翻译**（`libtotk_xlate.so` 不在包里，`TOTK_SHADER_TRANSLATOR` 未设）。设备 seed 是**打包**的（`seed.vkpack` 28824 条，散文件仅 ~1357），所以 `ls | grep 1b7a33a8` 必然空——**不要再用这个方法判断"没加载"**。日志限流也会造成"日志里没有 key"的假象，色块在即 shader 在工作。

跨移植：key 是内容哈希，BOTW 1.9.0 三移植（nx2harmony / BOTWRecompAndroid / Savage Wind）**语义必然相同**；桌面 GPU 非 tiler，天然无 tile feedback，答案只能提供"原始 GLSL 语义"，不能提供 tiler 修复。Cemu 图形包（Wii U 版）按浮点常数指纹反查 **0 命中**，无法直接映射。

---

## 6. 所有实验现象全集（按时间）

### 6.1 禁绘相关（core）

| 实验 | 做法 | 结果 | 结论 |
|---|---|---|---|
| 只禁 128/129 层（= `1b7a33a8`） | 3 秒关/3 秒开 loop + `skipfs` | **色块完全消失** | 它是"最后一个改写者"，不是"第一个算错者" |
| 常驻禁绘去雾止损（20:20） | `printf '1b7a33a8' > skipfs` | **地面物体全黑，比色块更不可玩**；天空遮罩固定 | 它有 MRT 多附件/是照明链依赖，禁整层=断链；已撤销，设备恢复干净 |
| 只关 128 的另一会话 | `cycle` hold | 色块没了但"旋转时天空遮罩固定"：向上挪一部分天空被减淡；向下挪近处物体被涂黑 | tag 冻结，随视角变化的能力丢失 |
| 误关 129（实为 `086b379c`） | `cycle` 层号 | 只去雾、遮罩正常 | 层号漂移导致关错，改用 fs key 后纠正 |

### 6.2 针对 shader 本体/状态的失败实验（全部无效）

| 实验 | 做法 | 结果 / 为什么 |
|---|---|---|
| **SNAP** | 复制输出附件做快照避开 feedback | 引入全黑闪，色块无变化；完整回滚重装 |
| **D16TIE=0** | 关 depth nudge/tie | A/B 无变化——`j/255` 在 D16 精确，本就不该有影响 |
| **split pass draws=1** | 每 pass 第 1 draw 后强制拆开送 GPU | 加载卡死，tiler store/load 拖死渲染线程，已回退 |
| **FEEDBACK_CUT** | 裁掉采样 view 的 attachment level | 不命中——读写是两张图（地址不同） |
| **禁 `14af5a4f`** | 关散射 blur 链 | 雾还在、无变化——它不是当前雾色来源，只是柔化 |
| **interlock 剥离** | 剥"声明却零指令使用"的 interlock 扩展 | 无变化——确定性状态，无法造成随机漏 tile；源码回滚 |
| **钉帧 freeze** | 定格一帧逐像素比对 | 对随机位置无效——抓不到"位置在变"这个特征本身 |

### 6.3 现象学（用户反复确认的三条观察）

| 观察 | 与 shader 行为的关系 |
|---|---|
| 旋转视角时**正常** | 全屏重写、无残留 tile；且 present/换页路径有 drain（`TOTK_OHOS_PRESENT_DRAIN=1`），所有 tile flush 到内存 |
| 移动时近处正常、远山不正常 | 近处视差大、tile 每帧被新几何覆盖；远山位移极小、tile 跨帧稳定 |
| 静止时远山 + 中距树都有 | 完全静止 → tile 内容跨帧稳定，所有落入 GREATER 通过区的像素都可能出块 |
| **位置随机、每帧变**（反复强调） | 致命判据：静止机位下任何"由场景内容决定"的函数都给出逐帧相同的错误掩码 → 错误不是内容算出来的，是"这一帧机器里躺着什么"决定的 |

---

## 7. 当前因果定位（以最新为准）

**定理**：静止机位下，任何"由场景内容决定"的函数，错误掩码逐帧相同。故"掩码每帧变"证明错误不在内容函数里。

**结论**：色块 = `1b7a33a8` 这一层**随机漏画几个 tile** → 那些 tile 没有深度 tag → 下游雾在那几块不加雾 → 露出黄褐远景原色。**根因不在 shader 数学/翻译/编译**（§1.3 严格排除），在执行层的**同步竞态或内存复用/别名**。尚未修复。

**已排除**：shader 数学/翻译/编译、pipeline 烘焙状态、ZCULL/LRZ 陈旧剔除、occlusion query、量化抖动、源深度滞后一帧（"上一帧源脏"模型被"位置随机"形式化推翻）、散射 blur feedback。

**只剩三类（资源生命周期/同步层）**：
1. tiler tile 未写就 resolve（A′ 内存复用："躺进来的别人"，不存在"写错的人"）。
2. tag 写完但下游 pass 在 tile 未 resolve 前就读（输出可见性）。
3. clear 被吞（未写像素保留旧值）——吻合度较低。

**三个硬约束必须同时满足**（用户明确）：雾正常 + 遮罩正常 + 色块消失。禁 `1b7a33a8` 虽消块但破坏另两条 → 不可接受。

---

## 8. 未决问题 / 下一步（尚未执行）

1. **找 `0x62341cf800` 那张 1280×720 D16 的写入者**：在 A′ 模型下"找写入者"无效（若 tile 根本没写，只有"躺进来的别人"），需改用内存复用视角查 pass 间附件生命周期。
2. **第三方向（未执行）**：shader 层止损——把下游"读 tag 决定上雾"改成"tag 缺失也按默认雾色算"，绕开色块而不关雾、不动遮罩。前提是建立 Cemu Wii U shader 与 Switch SPIR-V 的映射（当前 0 命中，映射难题未解）。
3. **修根因**：VS 采样/tile resolve 同步（pass 内 fragment feedback 仍存在，`vk_draw.c:1425–1428`）。

---

## 9. 复现资产索引

| 文件 | 内容 |
|---|---|
| `work/seed-pull/seed.vkpack` | 设备 seed 包全文（375 MiB，28824 条目） |
| `work/seed-pull/vkpack.py` | `list` / `find <prefix>` / `get <name> <out>` |
| `work/seed-pull/1b7a33a8….spvasm` | fragment 反汇编（188 行） |
| `work/seed-pull/6f39e369….spvasm` | vertex 反汇编（325 行） |
| `work/seed-pull/1b7a33a8….vk` / `.vv` | 反射元数据（`stage 1 depth 1 fout`，`tex:0=2d`） |
| `work/l130-1b7a33a8-diag.txt` | 实时 L130 诊断（48 行，三种 pass 形态） |
| `work/dump-index.txt` / `f751-index.txt` | pass dump（三种形态的 draw state / lrz / 内存地址） |
| `work/cyc.log` | layer cycle 日志（`draws 3`） |
| `work/skip_129only` / `skip_129` | 禁绘实验文件内容 |
| `work/vk_draw.c.bak-interlock-20261208-015500` | interlock 实验备份（源码已回滚） |
| `tools/layer_debugger.py` | 本次新增的逐层调试 GUI（按 fs key 禁绘，正是针对这类层） |

相关文档：`色块代码级成因分析.md`（§8/§9 是核心）、`色块问题调查汇总.md`（当前统一视图）、`128层深度重建源码定位.md`（注意 §0/§2.1 已被 §8 推翻）、`去雾插件RemoveFog分析.md`、`Z轴远近排布研究.md`。
