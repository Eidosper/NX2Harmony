# NX2Harmony

把你自己拥有并从自己的卡带 / 主机导出的 Switch 游戏，在 Windows 上构建成鸿蒙应用（HAP），安装到自己的鸿蒙手机上运行。手机上运行的是游戏自己的代码，中间没有模拟器。

## 当前版本：大肥鱼1214 + BOTWRecompAndroid（推荐）

- 新版本基于 **大肥鱼1214 + [BOTWRecompAndroid](https://github.com/mamcjr/BOTWRecompAndroid)** 构建（`backends/botwrecomp`），并包含 **华为马良 GPU（Maleoon）的修正**，效果相比旧版本大幅度提高。
- PC 端 `games.tsv` 中《塞尔达传说 旷野之息》的默认后端已切换为 `botwrecomp`；旧的基于 TOTK 的后端（`botw_v1114112`）仅作实验性适配保留。
- 旷野之息版本：**1.9.0（v1114112）**；目标档位 30 / 60 / 120Hz（可不满帧），高分辨率、HDR、鸿蒙原生超分插帧与光追按阶段推进。
- 旷野之息支持两种输入形态：
  1. 已解包的 1.9.0 目录：`exefs/` + 合并后的 `romfs/`，`System/Version.txt` 为 1.9.0（就地使用，不复制游戏文件）；
  2. 本体容器（XCI / NSP / XCZ / NSZ）+ 1.9.0 更新容器（NSP / NSZ）：NSZ / XCZ 自动解压，容器解包与 RomFS 合并需要 `prod.keys`。
- 其他游戏（《王国之泪》1.4.3、《宝可梦传说 Z-A》2.0.2、《时之笛》v131072）保持原有适配设定，详见 [games.tsv](games.tsv)。

## 旧版本：大肥鱼1017 + 原 TOTK 后端（不推荐）

- 旧版本使用 **大肥鱼1017 + 原 TOTK 后端** 构建（`backends/BOTW` / `nx2h/backends/botw_v1114112.py`）。
- 该版本 **bug 太多修不完**（雾、光照、水面、TBDR 渲染语义等问题无法彻底解决），现在不再推荐使用，仅保留作实验性适配与历史参考。
- 旧后端目录说明：[backends/BOTW/本后端不推荐使用.md](backends/BOTW/本后端不推荐使用.md)
- 旧版本 README 归档索引：[README-旧版-大肥鱼1017.md](README-旧版-大肥鱼1017.md)

## 直接下载整包 / git clone 使用

- **直接下载整包**：在仓库的 Releases 页面下载 Windows 整包（full package）压缩包，解压后即可使用。
- **直接 `git clone` 也等同于拿到发行包**：仓库已将 Windows 直接运行所需的文件纳入版本管理——`NX2Harmony.exe`（图形界面）、`nx2h.exe`（命令行）、`_internal/`（运行依赖）与 `licenses/`（许可文件）都在仓库里，clone 下来无需再自行打包即可运行。`data/`、`work/`、`logs/`、`build/`、`dist/` 等本机运行与构建产物仍不进入仓库。
- **快速开始**：
  1. 解压整包或 clone 仓库到本机；
  2. 双击 `NX2Harmony.exe`，在「游戏库」选择你的游戏文件所在目录，按界面提示构建并安装到手机；
  3. 也可以使用命令行，例如旷野之息：

     ```powershell
     nx2h.exe build <游戏文件夹> --game 01007EF00011E000
     ```

     加 `--no-install` 只构建 HAP，不安装到手机。
- 电脑与手机的依赖、签名和常见问题见 [安装文档](docs/install.zh-CN.md)；工作原理见 [docs/how-it-works.md](docs/how-it-works.md)。

## 更多文档

- 新后端说明：[backends/botwrecomp/README.md](backends/botwrecomp/README.md)
- 更新记录：[CHANGELOG.md](CHANGELOG.md)
- 旧版完整说明与历史文档索引：[README-旧版-大肥鱼1017.md](README-旧版-大肥鱼1017.md)
- 贡献与第三方声明：[CONTRIBUTING.md](CONTRIBUTING.md)、[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

## 声明

本项目仅用于你本人拥有并合法导出的游戏文件、密钥与固件。仓库不包含任何游戏本体、DLC、密钥、固件或签名文件；构建产物请自行保留，不要上传或传播。