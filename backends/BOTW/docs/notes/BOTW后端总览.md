# BOTW（旷野之息 1.9.0）鸿蒙后端总览

> 分析日期：2026-12-07
> 范围：`nxnative/NX2Harmony/backends/BOTW/`（当前活跃构建树）+ 相关工作区产物
> 配套：
> - `vk_draw.c-深度解析.md` —— 主渲染文件专项
> - `Z轴远近排布研究.md` —— Z 轴 / 远近排布专题
> - `../色块问题研究总结.md` —— 其他 agent 的色块排查记录
> - `../work/HANDOFF-flicker.md` —— 闪烁问题交接
> - `../参考项目/参考项目.md` —— 参考项目清单
> - `../.workbuddy/memory/2026-12-0{3,4,6,7}.md` —— 逐日工作日志

---

## 1. 一句话定位

BOTW 后端把《塞尔达传说：旷野之息》1.9.0 的游戏代码**提前在 PC 上改写**、在鸿蒙手机上原生执行，把 NVN 图形调用转译成 Vulkan 交给 Maleoon GPU 绘制；没有模拟器、没有指令翻译。它是 NX2Harmony 的第四个游戏后端，形态上复制自王国之泪（TOTK 1.4.3）后端，差异集中在「旷野之息自己的数据、着色器、补丁表与日志标签」。

- 包名：`nx2h.<本机哈希>.botw`（本机哈希，`nx2h/bundle.py` 生成）
- 游戏版本：只认 1.9.0（v1114112，build id `cd57b23fa4bbad65803d9788c01821ee`）
- 上游基座：`totk-android`（pin `e3c915fc1bb684fae5140c540dc69e44cfb14e77`）
- 源码来源：`SOURCES.tsv` 记 BOTW 行 = `snapshot-f842371bdeb44ea1`，2026-12-03 导入

---

## 2. 目录结构与职责

```
backends/BOTW/
├── AppScope/ , entry/ , oh-package.json5 , build-profile.json5   # 鸿蒙 App 壳、UI、签名
│                                                                  #   SettingsModel.ets 含 LUT/诊断/DRS 设置
├── native-harmonyos/
│   ├── UPSTREAM_PIN                 # 指向 totk-android 的提交
│   ├── build_ohos.py                # 构建：stage(上游+overlay)→compile→link
│   ├── build_seed.py / fill_shaders_botw.py / prepare_botw.py / prepare_runtime_botw.py
│   ├── upstream.py / ohos_env.py / loadsched.py                   # 上游校验、SDK 环境、调度
│   ├── overlay/                     # 鸿蒙改动（整文件覆盖上游）
│   │   ├── android/gfx/             # ★ 渲染栈：vk_draw.c（12287 行）、nvn_vk.c、vk_res.c、
│   │   │                            #   vk_post.c、vk_record.c、vk_fmt.c、vk_shader.c、
│   │   │                            #   vk_rpcompat.c（经典 RenderPass 兼容层）
│   │   ├── runtime/                 # loader.c、game_patches_botw.c（当前零补丁）、
│   │   │                            #   game_version.h、audio_renderer.c、ipc.c、aspect_patch.h
│   │   └── third_party/d2r_gfx/gfx/nvn/hle_nvn.c                 # NVN HLE：含 BOTW 深度模式分支
│   ├── ohos/                        # 鸿蒙原生前端：窗口/呈现、音频、触控/手柄、线程、ETC2 转码
│   │                                #   totk_napi.c（NAPI 入口、env 注入、路径修复）
│   ├── compat/ , third_party/etcpak/ , xlate/ , tools/ , v143/
│   └── artifacts/harmonyos-native/  # 构建产物：src/（暂存树）、obj-vk/、lib-vk/
├── prepared/botw-1.9.0/             # 游戏衍生数据（ guest、romfs 等，gitignore）
└── docs/ , tests/ , assets/lut/     # 安装说明、检查、三个 CC0 LUT 预设
```

**关键：改代码必须改 `overlay/`，不要改 `artifacts/`。** `build_ohos.py` 每次构建把上游 `totk-android` 文件复制到 `artifacts/.../src/`，再用 `overlay/` 的同名文件覆盖（`staging` 阶段），所以 `artifacts/` 是生成物。`backends/NativeGames-harmonyos/artifacts/...` 是旧的、未使用的树。

---

## 3. 构建与运行链路（照抄可用）

```bash
cd /d/NX2Harmony/nxnative/NX2Harmony/backends/BOTW
python native-harmonyos/build_ohos.py --gpu vk --version botw \
    --guest ../prepared/botw-1.9.0/guest
# stage: 上游 + overlay → artifacts/harmonyos-native/src/games/totk
# compile: clang (aarch64-linux-ohos)，增量，loadsched 调度
# link: libtotk_ohos.so + libtotk_guest.so
cp artifacts/harmonyos-native/lib-vk/*.so entry/libs/arm64-v8a/
export DEVECO_SDK_HOME="C:/Program Files/Huawei/DevEco Studio/sdk"
export PATH="/c/Program Files/Huawei/DevEco Studio/tools/hvigor/bin:$PATH"
hvigorw --mode module -p module=entry@default -p product=default assembleHap --no-daemon
HDC=/c/Users/<用户>/AppData/Local/Programs/HapKit/resources/toolchains/hdc
MSYS_NO_PATHCONV=1 $HDC install -r entry/build/default/outputs/default/entry-default-signed.hap
```

- `--version botw` 切换：`game_patches_botw.c`、编译宏 `-DTOTK_GAME_BOTW=1 -DGAME_BOTW`（共享的「非 TOTK」开关）、日志标签 `[totk*]→[botw*]`（`botwize()` 在 staging 时正则替换）。
- 刻意**不**改名：`TOTK_*` 环境变量（设置页写入 env.txt 的键名）、线程名（`android_perf.c`/`vk_res.c` 靠 strcmp 判断角色）、`libtotk_ohos.so`、`argv[0]="totk-native"`、`DMSH_CHAIN`（着色器缓存链）。
- 签名：`nx2h/agc.py` 复刻 DevEco 自动签名（需系统 Python 的 `cryptography`），`signing.apply()` 写 `build-profile.json5`。

---

## 4. 与 TOTK 后端的异同（为什么会踩坑）

| 项 | TOTK 1.4.3 | BOTW 1.9.0 |
|---|---|---|
| `sdk`/`subsdk0`/`rtld` | 原版 | 与 TOTK **逐字节相同**，改写产物可直接复用 |
| `main` | 原版 | 唯一需要重新改写的模块，build id 独有 |
| 深度模式 | 显式设「近=0」 | **从不设置**，默认 NEAR_IS_MINUS_W（GL 约定，近=-w） |
| 着色器 | 121k 条 | 21 个 BNSH 程序 / 19,592 变体 key；必须逐文件推到 `shaders/botw/*.spv` 平铺路径 |
| 游戏补丁 | 71 个语义补丁 | **当前零补丁**（`game_patches_botw.c` 全空桩） |
| 渲染分辨率 | `TOTK_RENDER_RES` 有效 | 对 BOTW **无效**（TOTK 1.4.3 的补丁）；设置里的「渲染分辨率」当前不生效 |
| DLC | — | aoc1 7,094 文件 / aoc2 占位；当前 runtime_aoc_* 全报「无 DLC」 |

**重要**：BOTW 的 `overlay/android/gfx/*` 与发布版 TOTK 的对应文件**逐字节相同**（只差 app 名/常量）。所以渲染 bug 不是「代码落后」，而是 BOTW 的数据走了 TOTK 不用的路径（尤其深度模式与散射）。

---

## 5. 当前状态与渲染错误总览

### 5.1 已能跑通
- 真机（麒麟 9050 / Maleoon 955，HarmonyOS API 26）能进游戏主循环、30fps、音乐正常、无崩溃。
- 着色器 missing 归零后：pipeline 2891→1887、fps 22.8→29.5、武器恢复渲染。
- 草地/岩石纹理、中文、UI、设置项基本正常。

### 5.2 当前渲染错误（按严重度）

| 问题 | 状态 | 归属 |
|---|---|---|
| **远景矩形色块（雾缺失）** | 未解决，机制已锁定反馈环 | `vk_draw.c` 散射链 / Z 轴（见 `Z轴远近排布研究.md`） |
| 3D 整体发白/过曝 | 未定位（疑 sRGB 双转换或雾/空中透视深度） | 后处理 / 深度 |
| 远处小黑/彩色方片 | 部分修复（BC1 alpha→RGBA8 后减轻），仍有残留 | 纹理/billboard 裁剪面 |
| 草地陷落 | 未解（石阶正常、草地才陷，疑高度场/物理步长） | 游戏逻辑 |
| DLC aoc1 | 未挂载 | runtime |

### 5.3 色块排查的完整脉络（其他 agent 成果汇总）

**问题特征**：近似 32×64 矩形（宽高比 2:1）、边缘因散射模糊不直、内容是「本该画雾的地方露出远景本体」、位置每帧随机、静止多运动少、旋转强制重绘时无、越近越淡。

**已确认的因果链**：
1. DeepSeek 逐层停渲染：停 130 层（fs `086b379c`）色块消失但雾错乱 → 130 层因果实锤。
2. dump 摸清合成链：130 层写天空 mask → 129 层（fs `1b7a33a8`）深度重建 → 散射绘制（GREATER 深度测试）→ 33 趟 blur（fs `14af5a4f`）→ 合成 → 最终。
3. 机制定性：`vk_draw.c:1425` 注释 + Maleoon tiler 特性 → **散射 blur 原地读写同一附件 = Vulkan feedback loop，tile 解析出旧/半成品 = 矩形块**。Maxwell（Switch，immediate）无此问题。

**已排除（11 项，均有实验/数据支撑）**：130 层 mask 数据、场景深度、guest 数据链、FMT_SPLIT、DRS、VS 屏障缺口、跨 VkImage 别名、compute 屏障、feedback-snap（部分缓解但破坏远景）、Maleoon 经典 RenderPass 缺陷（移植后无效）、SYNC_LAG 双帧竞态（计数器全 0，已撤回）。

**关键工具/产物**：
- `work/rectdet.py`：32×64 矩形检测器（`--diff` 双帧差分模式，合成验证 2/2 命中、0 误报）。
- `TOTK_VK_PASS_DUMP` / `TOTK_VK_PD_FRAME=auto`：抓 pass 附件与采样输入。
- skipfs（沙箱文件，按 FS key 前缀停画，无需重启）、cycle（层循环）、freeze（软冻结）。
- `vk_rpcompat.c`：经典 VkRenderPass 兼容层（本次验证对色块无效，作为 Huawei 兼容性改进保留）。
- `work/bandana.py`、`work/pngtool.py`、`work/flickerstats.py`：像素/亮度分析（注意 pngtool 的 `write()` 对 ch=1 灰度有 bug，用 `write_gray` 绕过）。

**下一步建议**（详细见 `../色块问题研究总结.md` 第四节）：像素值匹配定位泄漏缓冲、FEEDBACK_NARROW/CUT A/B、复核 passdump PNG 尺寸。

### 5.4 呈现竞态（已修，勿混淆）
静止时闪烁、下半屏半黑帧：根因是 present 拷贝未等 GPU 画完 → `TOTK_OHOS_PRESENT_DRAIN=1` 编译默认开启（拷贝前 `vkDeviceWaitIdle`），修后 `[band]` 亮度稳定，帧率几乎不变。与雾块是两个独立问题。

---

## 6. 设备与运维备忘（来自日志）

- 设备：一台 HarmonyOS 26 (API 26) 华为手机，GPU **Maleoon 955**（华为自研，驱动 `libmaleoon_v200.so`，vendorID 0x19e5）——不是 Mali/Turnip。
- hdc：优先用 DevEco 的 `C:/Program Files/Huawei/DevEco Studio/sdk/default/openharmony/toolchains/hdc.exe`；必须 `-t <设备序列号>`，偶发掉线重插/重试。
- 沙箱路径：`/data/storage/el2/base/haps/entry/files/`；大文件用 `file send -b <bundle>` 且**先 cd 到文件所在目录用裸文件名**（带目录会重建远端目录）。
- 诊断 env：写 `files/android/env-dev-*.txt`（在 env.txt 之后加载），换新文件名避免缓存；hdc shell 直接访问 files/android 是 Permission denied。
- 构建日志里 `wmic.exe` 被拦截是 hvigor 查系统区域的正常行为，非故障。

---

## 7. 文档索引

| 文档 | 内容 |
|---|---|
| `vk_draw.c-深度解析.md` | 主渲染文件（12287 行）结构、核心函数、Z 轴实现、诊断开关 |
| `Z轴远近排布研究.md` | Z 轴三重含义、深度语义、LRZ、按距离着色链、色块机制与排除项 |
| `BOTW后端总览.md` | 本文件：结构、构建、与 TOTK 异同、当前状态、成果汇总 |
| `../色块问题研究总结.md` | 色块问题的完整研究记录（其他 agent） |
| `../work/HANDOFF-flicker.md` | 闪烁问题交接（早期） |
| `../.workbuddy/memory/` | 2026-12-03/04/06/07 逐日工作日志 |
