# Git Push 规则

这份规则用于本仓库（Eidosper 的 NX2Harmony 分支）提交和推送，给以后维护仓库的助手和贡献者照着做。

## 1. 远端和分支

- 远端固定使用 `origin`：`git@github.com:Eidosper/NX2Harmony.git`。
- 默认分支是 `main`，正常推送命令是 `git push origin main`。
- 用已配置好的 SSH 推送，不走 HTTPS 登录。
- `kongmuqiu/NX2Harmony` 是原作者上游仓库，不是推送目标，也不要往那边推。
- 不要强推（`--force` / `--force-with-lease`），不要改写已经推送过的历史，除非用户明确要求并确认。

## 2. 后端状态和推送范围

- 目前《旷野之息》默认新版后端是 `botwrecomp`，《王国之泪》默认新版后端是 `totkrecomp`；旧版 `botw_v1114112` 和 `totk_v143` 都不是默认后端，只作实验或退路保留。
- 两个新版后端目前都能正常玩，但第一次加载可能会先黑屏约一分钟才出图像，这个问题后续再优化；写文档时要如实写明尚未优化。
- TOTK 新后端已经解冻，可以正常提交和推送，不再限制只推 README；但每次推送前仍然要先运行 `git status --short --branch` 和 `git log --oneline origin/main..HEAD` 核对范围，不能带上下面的游戏文件、官方图标、密钥、签名、构建产物或本机隐私信息。

## 3. 推送前先看工作区

每次先运行：

```powershell
git status --short --branch
git diff --stat
git diff --cached --stat
```

- 只提交这次明确要提交的文件，用 `git add -- <文件>` 精确暂存。
- 不要习惯性使用 `git add -A` 或 `git add .`。
- 工作区经常有用户或另一个对话留下的改动、未跟踪文件、半成品移植代码。**不要修改、提交或推送不属于本次任务的内容**，也不要顺手清理它们。
- 如果推送前发现远端有新提交，先 `git fetch origin` 看清楚；不要直接把别人的提交覆盖掉，更不要强推。处理冲突时保留别人的改动，只处理自己这次的文件。

## 4. 绝对不能进仓库的内容

以下内容不要暂存、不要提交、不要推送：

- **游戏内容**：游戏本体、DLC、更新包、存档、着色器缓存、字体、贴图、模型、声音、过场动画等。比如 `*.nsp`、`*.nsz`、`*.xci`、`*.xcz`、`*.nup`、`movie_test.webm`、存档目录和游戏数据目录。
- **任天堂素材**：从游戏或官方商店提取的官方图标、封面、Logo 等。比如 `botwrecomp` 里的 `app_icon.png`、`game_icon.png`、`startIcon.png` 等图标文件；仓库里只保留中性占位图，用户本机换上的官方图标不要推送。
- **密钥和签名**：`prod.keys`、`title.keys`、证书、私钥、`*.p12`、`*.p7b`、`*.cer`、`*.hap` 以及华为账号登录信息、签名产物。
- **本机运行/构建产物**：`data/`、`work/`、`logs/`、`prepared/`、`artifacts/`、`build/`、`dist/`、`nx2h.local.json`、自动生成的 `build-profile.json5` 等。仓库里已经特意跟踪的 Windows 发行文件（如 `NX2Harmony.exe`、`nx2h.exe`、`_internal/`、`licenses/`）不要随手动，除非任务明确要求更新发行包。
- **隐私信息**：本机绝对路径、手机型号/序列号、华为账号信息、局域网地址、真实应用包名。文档和源码示例里用占位包名 `nx2h.u000000.botw` 或 `nx2h.<你的包名>.botw`，不要写入本机生成的真实包名。
- **其他人的半成品**：别的对话正在开发的移植代码、尚未验证的界面/渲染改动，等用户确认后再单独提交。

## 5. 提交前必须做的检查

1. 查看完整改动：`git diff`，确认没有误改别的文件，也没有把调试开关、临时日志、真实包名带进去。
2. 跑相关测试。文档改动至少跑：

   ```powershell
   python -m unittest tests.test_docs
   ```

   代码改动跑完整测试：

   ```powershell
   python -m unittest discover -s tests -v
   ```

3. 如果测试报错来自工作区里**其他未提交文件**，不要为了让自己通过去改别人的文件，也不要把它一起提交；在回复里说明失败来自哪个文件，自己只提交本次检查通过的内容。
4. 不要用 `--no-verify` 跳过仓库的提交前检查。
5. 提交信息用简洁的英文或中英混合说明改了什么，例如：
   - `docs: rewrite README in fatfish voice and document backend roadmap`
   - `fix: avoid real bundle name in diagnostics export`
6. 如果提交说明里带 `Co-Authored-By`，署名为 DeepSeek，不要写 Claude。DeepSeek 是确认参与过项目的共同贡献者，不要擅自改掉或删除这个署名。

## 6. 推送和推送后

推荐流程：

```powershell
git add -- <本次要提交的文件>
git diff --cached --stat
git commit -m "<提交说明>"
git push origin main
git status --short --branch
```

- 推送前确认暂存区只有本次要提交的文件；推送后确认本地和 `origin/main` 同步。
- 推送完成后向用户说明：提交号、提交了哪些文件、哪些本地改动没有动。
- 推送只完成用户要求的那一部分；不要顺便把 README、图标、其他对话的代码一起打包推上去。

## 7. 本仓库文档的额外约定

- README 是整个项目的 README，用中文、第一人称“大肥鱼”的口吻写，开头保留居中的中文项目介绍和“大家好我是大肥鱼”。
- 不写英文版，也不需要“English / 中文”切换链接。
- README 里只链接仓库内真实存在的文件，不要链接仓库外的本机笔记目录。
- 写后端状态时区分清楚：`botwrecomp` 和 `totkrecomp` 分别是《旷野之息》《王国之泪》当前默认的新版后端，两个新版目前都能正常玩，但第一次加载可能先黑屏约一分钟才出画面，后续再优化；`botw_v1114112` 是旧的实验后端，`totk_v143` 是原作者 kongmuqiu 使用 Claude 大小姐移植的旧版退路，两者都不是默认后端。
- 不要在 README 里写本机路径、真实包名、设备序列号或未验证的功能状态。