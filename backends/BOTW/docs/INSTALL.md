# 旷野之息后端安装说明

推荐直接用仓库根的 NX2Harmony（桌面端或 `python nx2h.py build`）：在“游戏库”选择游戏文件夹后会自动扫描 NSP/NSZ/XCI/XCZ/NUP 和已解包目录，并完成准备、构建、签名、安装与推包。仓库根的 [安装说明](../../../docs/install.zh-CN.md) 有完整环境要求。

## 前置

- 已解包的 1.9.0 游戏目录：`exefs/`（`main`、`sdk`、`subsdk0`、`rtld`）+ `romfs/`（更新已合并，`System/Version.txt` = `1.9.0`）；DLC 的 `aoc1/`、`aoc2/` 放在同级。
- Docker Desktop（改写、着色器翻译/种子阶段使用容器）、DevEco Studio / HarmonyOS SDK、hdc、Python 3.9+。
- `totk-android` 参考树在固定提交：`python native-harmonyos/upstream.py`（或 NX2Harmony 的“环境”页）。
- 约 15 GB 以上空闲磁盘用于 `prepared/botw-1.9.0/`。

不需要 `prod.keys` 或共享系统字体。

## 手动步骤

在 `backends/BOTW/` 目录下：

```powershell
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only pack
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only rewrite
python -I native-harmonyos/prepare_botw.py --dir <已解包目录> --only guest
python -I native-harmonyos/prepare_botw.py --only seed
python -I native-harmonyos/build_ohos.py --gpu vk --version botw --guest prepared/botw-1.9.0/guest
```

签名和打包用 NX2Harmony 的构建页（`nx2h.py build`）最省事；它会调用 `build_hap.ps1` 并把 `game-botw/`、`android/shaders/botw/` 与 LUT 推到手机。

## 设置与已知问题

- 「画面 › 水面透明」默认开：停写片元着色器 `753d0169` 的颜色附件 c1，水面能透出湖底。关掉恢复原状。
- 默认渲染基线保留 B0 雾/亮度修正（`R.atm_pass` 反向深度比较、narrow pass barrier 等）。修改这些选项容易重新触发雾闪烁、整场过曝或水面变黑，排查记录在 [notes/](notes/README.md)。
- 不同距离的水面都偏清、水面反射还需调；不要用牺牲 TBDR 性能的整屏 discard / 强制 `gl_FragDepth` 方案。