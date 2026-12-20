# totkrecomp

《塞尔达传说 王国之泪》1.4.3 的独立鸿蒙后端，基于上游 [TOTKDroid](https://github.com/mamcjr/TOTKDroid)（MIT，pin 见 `UPSTREAM_PIN`）做 OHOS 平台层与 ArkTS 壳；与仓库里旧 TOTK 后端并存，旧后端保留为已验证回退选项。

完整筹备计划见开发机 `doc-totk/06-totkrecomp后端筹备计划书-2026-12-21.md`（该笔记不在本仓库内）；上游 120fps / 2K / 光追能力核查见 `doc-totk/07-上游帧率分辨率光追能力核查.md`。

## 当前状态

- **P0 Gate 进行中（Day 1：骨架 + pin）**：`backends/totkrecomp/` 骨架已建，`upstream.py` 按 `UPSTREAM_PIN`（`974d9c960ec5a125ecd8fac8016ac7ef8fb18e3f`，TOTKDroid 0.5.8-beta）拉取上游到 `upstream/`（gitignore，不进 Git）。
- 本后端尚未接入 `nx2h`、未改 `games.tsv`；旧 `NativeGames-harmonyos`（`totk_v143`）仍是已验证可用的默认后端。
- 计划中的 P0 工作：stage + OHOS 编译、真机窗口/Vulkan 探针、引擎 main 启动、native OHOS 探测（x18 / TPIDR / svc gate / 写跟踪）、旧 RomFS 原址直读（`LARECOMP_ROMFS`）与静态重编保底工具链。

## 目录（约定的最终形态；按 P0 / 阶段一逐步填）

```
backends/totkrecomp/
├── README.md / UPSTREAM_PIN / .gitignore / upstream.py   # 骨架
├── scripts/               # 待建：stage_ohos_runtime.py、build_ohos_runtime.ps1、sweep_ohos_runtime.ps1、build_hap.ps1、verify_prepared.py、test_romfs_direct.c …
├── overlay/               # 待建：OHOS 平台层 openharmony.c、main.c（LARECOMP_ROMFS）、native.c 等薄覆盖
├── entry/                 # 待建：ArkTS 壳（复用旧 TOTK ArkTS 壳改造）
├── docs/                  # 待建：移植指南.md、P0-REPORT.md、ANDROID-AUDIT.md、CHANGELOG.md
├── upstream/              # 上游检出（pin；gitignore；随时可删重建）
└── (仓库根 prepared/totkrecomp/、work/totkrecomp-ohos/、artifacts/totkrecomp/)  # 本地产物，不进 Git
```

## 规矩（红线）

- **本目录保持干净**：只放代码、脚本、文档；不放游戏文件（exefs / romfs / 字体 / 存档 / 密钥一概不进）。
- `upstream/`、`prepared/`、`artifacts/`、`work/`、签名与 HAP 都是本地产物，不进 Git、不进完整包；构建中间产物走仓库根 `prepared/`、`work/`。
- **上游只读**：不直接改 `upstream/`；改动一律放 `overlay/`（整文件覆盖 + 最小 diff）；换基线 = 改 `UPSTREAM_PIN` → `python upstream.py --fetch` → 重放 overlay。
- **数据复用**：不写 `romfs.link`、不重推 16 GB；手机端沿用同包名 `nx2h.<pc>.totk`（同签名、同沙箱），新数据根只放 exefs/字体/ini；RomFS 通过 `LARECOMP_ROMFS` 直接读旧 `files/game-v143/romfs.bin` 原址（旧镜像实测为标准 Nintendo RomFS，`fs.c` 原生路径即可读，不启用 TOTKRFS1 桥）。
- **不启用**：Android ImGui UI/JNI、Adreno 工具、LSFG（`TOTK_LSFG=OFF`）、FFmpeg（首版 `LARECOMP_NO_FFMPEG`）。
- **包名统一 `nx2h.<pc>.totk`**：换包名等于换沙箱，旧数据读不到；新旧后端二选一覆盖安装。
- **不碰旧后端**：`backends/NativeGames-harmonyos/` 与旧 `env.txt`/`prepared` 数据保持只读复用。

## 用法

```powershell
cd backends\totkrecomp
python upstream.py           # 拉取/核对 pin 上游到 upstream/
python upstream.py --fetch   # 同上（--fetch/--update 会同步到 pin）
python upstream.py --check   # 0 = 在 pin
```

上游树特征（Day 1 核对）：`runtime/` 171 个文件、`runtime/native.c`、`runtime/nvgfx` 无、`runtime/nvn` + `runtime/hle`、`tools/`、`third_party/`、`LICENSE`（MIT）。