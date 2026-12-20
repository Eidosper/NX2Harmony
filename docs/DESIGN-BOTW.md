# 旷野之息 1.9.0（v1114112）后端设计

> 2026-12-21 起，`games.tsv` 的旷野之息默认后端已改为 `botwrecomp`（`backends/botwrecomp` + `nx2h/backends/botwrecomp.py`，支持已解包 1.9.0 目录与 NSP/NSZ/XCI/XCZ 容器）；本文档描述的基于 TOTK 的 `botw_v1114112`（`backends/BOTW`）仅作实验性适配保留，bug 多且难以修复。

这份文档定的是 `backends/BOTW` 与 `nx2h/backends/botw_v1114112.py` 的做法：为什么是这样一个后端、哪些东西直接
复用王国之泪的、哪几处允许不同、数据落在手机的哪里、LUT 与诊断怎么进设置页。**它不是移植进度表**，进度按第 7 节
的阶段走。

## 1. 一句话

不是把某个项目搬到鸿蒙，而是把「旷野之息这个游戏的事实」搬进已经在 Maleoon 上跑通的鸿蒙运行时：一个 App 都
不移植，只加第四个后端（和时之笛同样的加法）。

## 2. 输入：解包目录，不是 nsp

`games.tsv` 的这一行只接受**已解包的目录**：

```
<dump>/
├── exefs/{main,sdk,subsdk0,rtld}
├── romfs/          41,062 个文件、14.09 GiB，System/Version.txt = 1.9.0（更新已合并）
└── aoc1/ aoc2/     DLC（首版即按全 DLC 设计）
```

为什么不是 nsp/nsz：1.9.0 的更新在 NCA 里，要 prod.keys 解密再和本体合并——那是另一条链路，而且用户手上这份
已经是合并好的目录。容器解析留到后面接（`pick_inputs` 已经会把容器识别出来并说明原因，而不是静默忽略）。

识别不靠文件夹名：`nx2h/buildids.py` 读 `exefs/main` 的 NSO 构建 ID（0x40，32 hex），命中
`cd57b23fa4bbad65803d9788c01821ee` 就是本作 1.9.0。表里没有的 ID 一律「未知」，不猜——每个补丁偏移都绑死在一个
构建上。

## 3. 已核实的事实（2026-12-03，用 `tools/botw_probe.py` 在现场文件上跑出来）

| 模块 | 构建 ID | 与王国之泪 1.4.3 |
|---|---|---|
| `main` | `cd57b23fa4bbad65803d9788c01821ee` | 不同：唯一需要重新改写的 |
| `sdk` | `574284b40c06cf1821a44857939083be` | **逐字节相同** |
| `subsdk0` | `f39f4c431234c72eb520cfdd1001bbcf` | **逐字节相同** |
| `rtld` | `263c3426d28af8d8cce29a9d2da8ff0f` | **逐字节相同** |

- RomFS 41,062 个文件 / 14.09 GiB，`Terrain` 8,367、`Voice` 7,562、`Actor` 7,213、`Model` 5,876。
- 着色器不在文件系统里：`Bootup_Graphics.pack`（Yaz0 → SARC）里 9 个 `.sbfsha`，解开是 **21 个 BNSH 程序**。
  上游记的 19,592 是这些程序**变体表里的 key 数**，不是文件数——按文件数统计会差三个数量级。
- `aoc1` 7,094 个文件；`aoc2` 只有 1 个文件（占位，随 aoc1 一起生效）。

于是就压掉了三块工作量：`sdk`/`subsdk0`/`rtld` 的改写产物直接复用王国之泪的；SDK 级补丁（按 build
`574284b4` 限定）自动生效；运行时表只需要为 `main` 重新生成。

## 4. 工程形态：A1，复制而非改

`backends/BOTW` 是 `NativeGames-harmonyos` 的源码镜像（不含 `prepared/`、`artifacts/`、`entry/build`）。
**允许不同的文件只有这几类**：

| 文件 | 差异 |
|---|---|
| `AppScope/app.json5`、`oh-package.json5` | 包名 `nx2h.<本机哈希>.botw`（构建时由 `nx2h/bundle.py` 按本机哈希生成，与王国之泪共存） |
| `AppScope/resources/.../string.json` | 应用名「旷野之息」 |
| `native-harmonyos/ohos/totk_napi.c` | `GAME_DIR="botw"`、`GAME_DATA_DIR="game-botw"`、`GAME_VERSION_STRING="1.9.0"`、日志文件名 |
| `native-harmonyos/prepare_botw.py` | 本后端的入口（对应 TOTK 的 `prepare_v143.py`） |
| `overlay/runtime/game_patches_botw.c` | 游戏补丁（当前为零补丁桩） |
| `overlay/runtime/game_version.h` | `TOTK_GAME_BOTW` 版本块 |
| `overlay/runtime/loader.c` | `nn::init::Start` 按符号选 4/5 参形式 |
| `entry/.../Settings/SettingsModel.ets` | 新增 LUT 与诊断两组设置、图标 |

**除上表外，其余文件与上游的差异全部来自「日志标签重命名」，没有任何逻辑改动**。两个入口，规则相同、都幂等：

- `native-harmonyos/tools/apply_botw_identity.py`：改 overlay 里已有的文件和 `ohos/`、ArkTS（这些不经过构建同步）；
- `build_ohos.py` 的 `botwize()`：把从参考树直接同步过来的共用文件（`runtime/frontend_headless.c`、`game_data.c`、
  `threads.c`、`input.c` 等十几个）在写进构建目录时改写标签。

必须这么分：共用文件有 26 种标签、300 多处，把它们全复制进 overlay 会让「与上游的差异」变得不可管理；在构建同步时
替换则一处规则覆盖全部，上游更新后重跑构建即可复原。

刻意**不**重命名的东西（脚本头部与 `build_ohos.py` 注释里逐条写了理由）：

| 保留 | 理由 |
|---|---|
| `TOTK_*` 环境变量 | 设置页写进 `env.txt` 的就是这些键，日志里出现的变量名必须和它一致；`TOTK_OHOS` 还是编译宏 |
| 线程名 `totk-walk` / `totk-recw0` / `totk-present` … | `android_perf.c` 和 `vk_res.c` 靠**比较线程名**判断线程角色，漏改一处会静默改变行为 |
| `libtotk_ohos.so`、`totk_ohos_start` | NAPI 模块名绑定 `module.json5` 与 ArkTS import，入口符号是它调用的名字 |
| `argv[0] = "totk-native"` | `runtime/game_slot.c` 用它区分「本游戏的进程」和「同槽排队的另一个」 |
| `DMSH_CHAIN = "totk-native-v5-unverified"` | 已翻译着色器缓存的链名，换了等于让所有种子作废 |
| `runtime/game_patches_v143.c` | 本后端不编译它（`build_ohos.py` 选 `game_patches_botw.c`），保持原文便于与上游直接 diff |

这样选的理由：不碰正在发布的王国之泪后端；上游更新时只需替换「相同清单」里的文件再跑一次重命名。代价是同一份
38k 行代码在仓库里有两份。

## 5. 数据落在手机的哪里

**应用沙箱**：`/data/storage/el2/base/haps/entry/files/`

```
game-botw/          romfs.bin、runtime-index.bin、romfs-config.txt、runtime-tables.bin
android/shaders/botw/  seed.vkpack、sb-align.txt
android/lut/        *.cube（三个 CC0 预设 + 玩家自己的）
android/diag/       诊断日志（滚动）
```

- HAP 里**不含游戏数据**。`hdc install -r` 覆盖升级不动 `files/`，17 GB 不用重推；会丢的只有改包名、换签名证书、
  `bm uninstall`。
- 为什么不放 `Download/nx2harmony/botw`：`ohos.permission.READ_WRITE_DOWNLOAD_DIRECTORY` 是受限权限，必须在 AGC
  申请 ACL 并写进签名 profile；个人调试证书没有 ACL 字段，声明了也是永远拒绝。等有正式证书再开（代码里留一个
  数据根变量，换路径只改一处）。
- 由此带来的补偿措施（阶段 7）：换包名前先跑「数据体检」，能在手机上复用的 romfs/seed 不再从 PC 重推；需要搬家的
  时候走用户主动选文件夹（DocumentViewPicker + 持久化授权，fd 访问，不需要 ACL）。

## 6. RomFS 的两种形态，玩家选

运行时（`runtime/romfs.c`）只认 `romfs.bin` + `runtime-index.bin`（魔数 `TOTKRFS1`，路径按 strcmp 升序，每条
`u64 offset, u64 size, u32 name_off, u32 name_len`）。解包目录于是有两条路：

| | 做法 | 代价 | 状态 |
|---|---|---|---|
| **R1** | PC 端把目录打包成 romfs.bin（`tools/romfs_pack.py`，512 字节对齐，边写边算 SHA-256） | PC 上多占 14 GiB、打包约十分钟 | **已实现** |
| **R2** | 改 `romfs.c` 支持「索引指向宿主目录，按文件 open + mmap」 | 手机端不重复占空间、省一次打包 | 计划中，作为 BOTW 后端自己的可选实现 |

R2 只落在 `backends/BOTW` 的 overlay 上（新增文件 + 三行 `#ifdef`），**不改王国之泪的那份**——这是「两边都做、
玩家自己选」的具体含义。

## 7. LUT 与诊断

**LUT**：`assets/lut/` 里是 PC 版（Savage Wind）的三个 `.cube`，来自 FreshLUTs、CC0，可随应用分发（出处记在
`assets/lut/README.md`）。启动时推到 `android/lut/`，运行时读该目录，所以玩家自己放一个 `.cube` 进去，设置页就会
多出一项（下划线显示为空格）。设置项：`色彩 LUT`（关/Savage Wind/Dormant/Ember）+ `LUT 强度`（默认 50%）。
渲染侧接在 `vk_post.c` 的最终通道之后（`vk_draw.c` 上屏前），一次全屏采样，900p 约 0.1–0.3 ms；`.cube` 由 native
在启动时解析（纯文本，几千个 float），不需要离线转换。

**诊断**：不新写检测器，把已有的 `runtime/frame_timeline.h`（1024 帧环形账本）、`TOTK_VK_HITCH`、`[pso-life]`、
`pass profile` 捆成一个开关，放在**开始游戏之前的设置页**（`诊断` 组）：

- `轻量`：每帧只记几个计数，开销 <1%，可以常开；
- `完整`：记录每个 pass、管线创建、贴图上传的耗时；单帧超过 33 ms 自动存一份现场（那一刻在创建哪个管线、哪次
  上传、哪个线程在等）——「CPU 一瞬间吃满」几乎总是冷管线或冷贴图；
- 日志滚动写 `android/diag/`，上限 16/64/256 MB 可选。

**图标**：源图 `backends/BOTW/logo.png`（1536×1536，玩家自备的主视觉），按两个用途出图，都用 Lanczos 重采样、不做裁切：

| 文件 | 规格 | 用途 |
|---|---|---|
| `AppScope/resources/base/media/app_icon.png` | 512×512 RGB（不预切圆角，交给系统遮罩） | HAP 图标、桌面图标、`startWindowIcon` |
| `entry/src/main/resources/base/media/game_icon.png` | 512×512 RGBA | 界面里的 42/72/96 dp 位、以及全屏模糊底图 |

原来的 `AppScope/.../app_icon.svg`（「NX」中性图标）已删除——同名资源会冲突，且 `$media:app_icon` 会解析到新 PNG。
换图标时把新图放成 `logo.png` 再按上表重出即可；`logo.png` 是 1536²，降到 512² 后 42 dp 位仍有余量。

⚠️ **这张图会挡住 `packaging/full_bundle.py`**：它按 SHA-256 白名单（`packaging/bundle_pictures.tsv`）核对后端里的每一张
图片，而那份白名单的口径是「中性默认图，不含任何游戏或公司的美术」。这张主视觉是任天堂的美术，不该进白名单，所以
打「完整包」（给别人的新电脑用）时会拒收；**打 HAP 不受影响**。真要出完整包，就在那时换回中性图标（`git checkout` 即可
复原 svg 与旧 game_icon），或者由玩家的游戏文件在构建时生成图标（NX2Harmony 原本就是这么给每个 HAP 塞游戏图标的）。

## 8. 阶段与验收

| 阶段 | 产出 | 验收 |
|---|---|---|
| 0 立项 | `games.tsv` 一行、`buildids.py`、`scan` 认解包目录、后端类、`SOURCES.tsv`、`tools/botw_probe.py`、`tools/romfs_pack.py` | `unittest discover -s tests` 全绿；探针报 1.9.0 |
| 0.5 打包 | `prepare_botw.py --only pack` | 41,062 个文件打成 romfs.bin，索引自检通过 |
| 3 改写 | `main` 零补丁改写 + `sdk/subsdk0/rtld` 复用 | 空跑到 `nnMain`/首次 NVN 提交 |
| 4 最小可跑 | `game_patches_botw.c` 的前五条（帧步、比例、投影、视野） | 标题→进世界→站立 5 秒不崩 |
| 5 补丁体系化 | 计时编辑、stale-actor、相机站点，改用「掩码指令字 + 原字断言」定位 | 日志稳定输出 `frame step: … (1.000 of real time)` |
| 6 图形与着色器 | 21 个 BNSH 的变体表、BC→ASTC/ETC2、LUT 通道、诊断快照 | 草地、水面反射、粒子、神庙室内正常 |
| 7 打包发布 | `build_hap.ps1`、数据推送、`bundle_pictures.tsv`、CREDITS | 状态仍为「适配中」，直到在手机上通关验证 |

## 9. 风险与停止条件

- **偏移单点**：所有补丁只对 1.9.0 成立。SavageWind 的地址基于 `0x7000000000`、BOTWRecompAndroid 基于
  `0x100000000`、本项目的客体基址是第三个——只能照「指令字模式」抄，不能照地址抄。
- **Maleoon 的 compute 缺口**：21 个 BNSH 里的 compute 变体是唯一可能推翻时间表的项（`shaderStorageImageMultisample
  = false`、无 `VK_EXT_transform_feedback`）。
- **内存**：上游实测神庙约 2.8 GB、世界加载 3.2 GB；8 GB 机型标不支持，16 GB 是本项目的目标机。
- **上游是 AI 主力写的**：抄「事实」（构建 ID、原指令字、计数）可以，抄「结论」（「已经修好了」）必须自己验。
