# 塞尔达传说 旷野之息 1.9.0（v1114112）· 鸿蒙后端

这个目录是 NX2Harmony 的旷野之息后端。它把一份**已解包的 1.9.0 游戏目录**（`exefs/` + 已合并更新的 `romfs/`）变成鸿蒙 HAP 和推送到手机的游戏数据。仓库里不放任何游戏文件、密钥、字体或游戏美术。

## 需要什么

- 游戏目录：里面有 `exefs/`（`main`、`sdk`、`subsdk0`、`rtld`）和 `romfs/`（`System/Version.txt` 为 `1.9.0`；DLC 的 `aoc1/`、`aoc2/` 放在同级）。不需要 `prod.keys`，也不需要系统共享字体——字体在游戏自己的 RomFS 里。
- 工具链和参考树：`totk-android` 在固定提交（`native-harmonyos/upstream.py --check` 检查）、Docker、DevEco Studio / HarmonyOS SDK、hdc。`totk-android` 由 NX2Harmony 的“环境”页或 `python native-harmonyos/upstream.py` 准备。
- 首次构建磁盘：`prepared/botw-1.9.0/` 下会有约 15 GB 的 `romfs.bin`，以及改写产物、运行时表和着色器种子。

安装器（NX2Harmony 桌面软件 / `nx2h.py build`）负责签名、打包、安装和推包。在“游戏库”选择存放游戏文件的文件夹即可：扫描器会递归读取其中所有内容，识别 `.nsp / .nsz / .xci / .xcz / .nup` 以及已解包目录；旷野之息目前从解包目录构建，只找到容器时会列出并提示需要先解包（NSP 解包/更新合并尚未接入）。

## 流水线

入口是 `native-harmonyos/prepare_botw.py`（也是 NX2Harmony 查找的后端标记）。每一步写完自己的产物后，重跑会跳过：

| 步骤 | 做什么 | 产物（都在 `prepared/botw-1.9.0/`，已 gitignore） |
|---|---|---|
| `pack` | `romfs/` 打成运行时直接读取的 `TOTKRFS1` 镜像 | `romfs-packed/{romfs.bin, runtime-index.bin, romfs-config.txt}` |
| `rewrite` | 校验 1.9.0 的 NSO 构建 ID 后做零补丁 HarmonyOS 改写（`rewrite_botw.py`，含 `structck`） | `rewritten/phase12-validation.json`、`*.patched.bin` |
| `guest` | 生成运行时表和嵌入模块源码（`tools/prepare_runtime_botw.py`、`gen_embed_ohos.py`） | `game-data/runtime-tables.bin`、`guest/` |
| `seed` | 从打包后的 RomFS 生成 Vulkan 着色器种子（`tools/botw_seed.py`；缺 translator/SPIRV-Cross 时自动构建） | `seed-build-sb256/shaders/botw/{seed.vkpack, sb-align.txt}` |
| `libs` | `build_ohos.py --gpu vk --version botw --guest ...` 编译 `libtotk_ohos.so` / `libtotk_guest.so` 并打 HAP | `artifacts/harmonyos-native/`、`artifacts/release/<tag>/` |

手动运行：

```powershell
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only pack
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only rewrite
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only guest
python -I native-harmonyos/prepare_botw.py --only seed
```

## 画面修复与当前状态

当前 Windows / 鸿蒙版本默认启用 B0 雾与光照基线，并在设置页「画面」提供「水面透明」开关（默认开）：

- 雾与亮度基线：`R.atm_pass` 使用反向比较（`g_atm_cmp=100`）、停写 753 的 c1 之外保持原样、`PASS_BARRIER` 为 narrow、`TILE_INIT=0`、`FOG_ALWAYS=0`。此前反复出现雾块状闪烁、整场过亮、水面发黑等问题，排查记录见 [docs/notes/](docs/notes/README.md)。
- 水面透明：设置页默认输出 `TOTK_OHOS_ATTCTL=753d0169:2`，停写片元着色器 `753d0169` 的颜色附件 c1，使水面不再被整片黑/深色覆盖而能看见水下；关闭该开关则恢复原行为。注意这会让不同距离的水面都偏清，水面的反射/深度着色仍是待优化项（见 `docs/notes/可能正确路线与可能性评估-2026-12-19.md`）。
- 目前没有独立已验证的 60/120 帧性能结论；后续优化要避免破坏 TBDR 管线（不采用整屏 discard、强制 `gl_FragDepth` 等牺牲 tile 的取巧做法）。

## 目录

- `native-harmonyos/`：准备、改写、构建和修复脚本；`overlay/` 是对齐 `totk-android` 的 HarmonyOS 原生代码（渲染、NVN/Vulkan 翻译、guest 加载）。
- `entry/`、`AppScope/`：鸿蒙入口与设置页（「画面」「环境」等），仓库只带中性占位图标。
- `docs/notes/`：BOTW 排查与光照/TBDR 研究笔记（已清理本机路径和设备信息）。
- `tests/`：后端的静态检查；NX2Harmony 的整体测试在仓库根的 `tests/`。

## 许可与内容边界

本后端只包含适配代码和文档，不包含任天堂的游戏代码、着色器、字体、贴图、声音、密钥或固件。构建产物全部写在 `prepared/`、`artifacts/` 等忽略目录，不会进入 Git 或完整包。