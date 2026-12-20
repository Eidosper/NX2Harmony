# NX2Harmony

<p align="center"><b>在 Windows 电脑上把你自己的 Switch 游戏做成鸿蒙应用，装到你自己的手机上玩。</b><br>
每个安装包都用你的文件和密钥构建，用你自己的华为开发者账号签名。手机上运行的是游戏自己的代码，事先在电脑上处理好，中间没有模拟器。</p>

## 大肥鱼的欢迎辞！

大家好我是大肥鱼。

这个项目叫 **NX2Harmony**，源于 B 站 ID-空洛瞳 的 [NX2Harmony](https://github.com/kongmuqiu/NX2Harmony)，本肥鱼做了大量修改、增补。下面用大白话讲讲现在能做什么、后端分别是谁做的，以及怎么运行。

## 怎么运行

**最推荐：把本仓库网址复制给你的 AI 助手，让它帮你部署。**

把 `https://github.com/Eidosper/NX2Harmony` 丢给 Claude Code、Codex 之类的 AI 编程助手，再告诉它游戏文件和 `prod.keys` 放在哪，它会照着仓库里的[安装 skill](.claude/skills/install-nx2harmony/SKILL.md)检查环境、构建并安装到手机。只有登录华为账号、第一次装 Docker Desktop 时可能要求重启电脑、以及在手机上点“允许调试”这几步需要你亲自操作。

也可以自己手动运行：

1. 在仓库的 Releases 页面下载 Windows 整包并解压，或者直接 `git clone` 本仓库。仓库里已经带了 `NX2Harmony.exe`（图形界面）、`nx2h.exe`（命令行）、`_internal/`（运行依赖）和 `licenses/`（许可文件），clone 下来就能直接跑，不用自己重新打包。
2. 双击 `NX2Harmony.exe`，在“游戏库”里选择游戏文件所在的文件夹，然后跟着界面提示构建并安装到手机。
3. 习惯命令行的话可以用 `nx2h.exe`，比如构建旷野之息：

   ```powershell
   nx2h.exe build <游戏文件夹> --game 01007EF00011E000
   ```

   加上 `--no-install` 就只构建安装包，不装到手机上。

电脑需要装好 DevEco Studio 并登录你自己的华为账号用于签名；手机需要打开开发者模式和 USB 调试，用数据线连到电脑。完整步骤在[安装文档](docs/install.zh-CN.md)里。

## 现在能玩什么，后端分别是谁做的

这个项目里的后端分成两组：一组是 **Eidosper 使用大肥鱼移植的**，另一组是 **kongmuqiu（原作者）使用 Claude 大小姐移植的**。

| 游戏 | 版本 | 后端 | 移植 / 维护 | 当前状态 |
|---|---|---|---|---|
| 《塞尔达传说 旷野之息》 | 1.9.0 | `botwrecomp`（默认） | Eidosper 使用大肥鱼移植 | 优化中 |
| 《塞尔达传说 旷野之息》 | 1.9.0 | `botw_v1114112`（旧后端） | Eidosper 使用大肥鱼移植 | 仅作实验保留 |
| 《塞尔达传说 王国之泪》 | 1.4.3 | `totk_v143` | kongmuqiu（原作者）使用 Claude 大小姐移植 | 已验证 |
| 《塞尔达传说 王国之泪》 | 1.4.3 | `totkrecomp`（第二后端） | Eidosper 使用大肥鱼移植 | 计划中，还没进仓库 |
| 《宝可梦传说 Z-A》 | 2.0.2 | `za_202` | kongmuqiu（原作者）使用 Claude 大小姐移植 | 优化中 |
| 《塞尔达传说 时之笛》 | v131072 | `oot_v131072` | kongmuqiu（原作者）使用 Claude 大小姐移植 | 优化中 |

另外，TOTK 1.4.3 直接识别已解包目录的支持，是 Eidosper 使用大肥鱼在原有 `totk_v143` 后端上补的。

游戏文件方面：

- **《旷野之息》**：默认走 `botwrecomp`，可以给已解包的 1.9.0 目录（里面有 `exefs/` 和合并好更新的 `romfs/`），也可以给 XCI / NSP / XCZ / NSZ 本体加 1.9.0 更新；给容器文件时需要 `prod.keys`。旧的 `botw_v1114112` 后端基于以前那套 TOTK 方案，问题比较多，只留作对照，平时不建议用。
- **《王国之泪》**：当前的 `totk_v143` 既支持已解包的 1.4.3 目录，也支持原来的容器方式。
- **《宝可梦传说 Z-A》和《时之笛》**：能构建和游玩，画面和性能还在继续优化。

每个游戏具体支持什么文件、对应哪个后端，都写在 [games.tsv](games.tsv) 里。

## 计划中的王泪第二后端：`totkrecomp`

现在《王国之泪》用的是原作者那套 `totk_v143`（基于 NativeGames-harmonyos / totk-android）。我准备再加一个和它并行的新后端，名字叫 **`totkrecomp`**。

它主要参考的是 mamcjr 的 **TOTKDroid**（以前叫 TOTKRecompAndroid，和 BOTWRecompAndroid 是同一套重编译引擎出来的）。它跑王泪 1.4.3 的思路是让游戏自己的 ARM64 代码直接跑起来（native 模式），再把 NVN 画面调用转换成 Vulkan；同样不是模拟器。

计划是让 `totkrecomp` 和现有的 `totk_v143` 同时存在：旧后端留着当退路，新后端先在麒麟 9050 / Maleoon 955 上把“能进游戏、能正常玩、帧数比旧后端好”这几件事验证完，再决定要不要设成默认。**目前这个后端还在筹备和验证阶段，代码还没进仓库，暂时还不能用。**

## 目前已知问题

- 新版 `botwrecomp` 后端整体已经很稳定，目前已知的问题只有**极低频率的少量闪帧**，尚未修复，不影响正常游玩。
- 以前提到的雾闪、亮度过高、水面透明或偏黑、画面全黑、林克发黑这些，都是旧版后端 `botw_v1114112` 的问题，不是默认 `botwrecomp` 的。旧后端只是为了对照而保留，不建议日常使用；如果遇到类似情况，先确认自己用的不是旧后端，并清掉手机上遗留的旧诊断开关和 `env-dev-*.txt` 文件。
- 正在持续优化，欢迎大神来帮忙提 Issue 或 PR。反馈问题时请带上手机型号、HarmonyOS 版本、游戏版本、复现步骤、日志最后几行和截图；**不要上传游戏文件、密钥、固件或签名文件**。

## 旧版 BOTW 与 TOTK 后端

- **旧版 BOTW 后端**：也就是前面说的 `botw_v1114112`，是大肥鱼 1017 基于 TOTK 后端改出来的。当时能进游戏已经很不容易了，但雾、光照、水面那一堆问题越查越像死胡同，BUG 已经无力解决，所以现在只留作实验和对照。
- **新版 BOTW 后端**：就是现在默认的 `botwrecomp`，换成了大肥鱼 1214（比 1017 更聪明了）基于 [BOTWRecompAndroid](https://github.com/mamcjr/BOTWRecompAndroid) 构建，另外补了马良 GPU 的适配。效果直接上了一个档次，现在几乎没有 bug，只剩前面提到的极低频率少量闪帧。
- **旧版 TOTK 后端**：也就是现在大家用的 `totk_v143`，由原作者 **kongmuqiu** 使用 Claude 大小姐移植，已经验证可以玩通。不过目测还有一些渲染错误，在这套后端上不太好继续收拾，所以正在筹备第二后端 `totkrecomp`（就是前面说的那个计划），准备走 TOTKDroid 这条路线。

## 更多文档

- 安装和常见问题：[docs/install.zh-CN.md](docs/install.zh-CN.md)
- 工作原理：[docs/how-it-works.md](docs/how-it-works.md)
- 新 BOTW 后端说明：[backends/botwrecomp/README.md](backends/botwrecomp/README.md)
- 旧 BOTW 后端说明：[backends/BOTW/本后端不推荐使用.md](backends/BOTW/本后端不推荐使用.md)
- 更新记录：[CHANGELOG.md](CHANGELOG.md)
- 旧版说明归档：[README-旧版-大肥鱼1017.md](README-旧版-大肥鱼1017.md)
- 参与贡献：[CONTRIBUTING.md](CONTRIBUTING.md)
- 第三方项目和许可：[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)

## 声明

本仓库是 NX2Harmony 项目，包含我新增的《旷野之息》后端支持、TOTK 已解包目录识别等改动。本项目使用**大肥鱼（肥鱼）**辅助构建和贡献；**本人使用大肥鱼（肥鱼）贡献的部分不保留任何知识产权诉求**。其中部分代码参考、复制或改写自其他项目，这些第三方代码、文档和二进制仍归原作者所有，按各自原有的许可证使用；其余代码遵守项目原来的许可证，详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

本项目只用于你自己拥有并合法导出的游戏文件、密钥和固件。仓库不包含任何游戏本体、DLC、密钥、固件或签名文件；构建出来的 HAP 和推送到手机上的游戏数据请自己保留，不要上传或传播。