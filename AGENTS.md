# Instructions for AI assistants

This repository is NX2Harmony: a Windows app and command line that build the HarmonyOS edition of the Switch games in
`games.tsv` from the player's own game files and keys, sign it with the player's own Huawei account and install it on the
player's own phone. Nothing of any game is in the repository. The game pipelines (the backends) are developed in their
own projects; `backends/` holds the copies NX2Harmony builds with (`backends/README.md`).

- **To install, update or rebuild a game**, read `.claude/skills/install-nx2harmony/SKILL.md` and follow it step by step.
  Claude Code loads it by itself (`/install-nx2harmony`); other assistants read the file.
- Never download or ask for game files, keys or firmware; never print `prod.keys`, `build-profile.json5` or anything
  under `%USERPROFILE%\.nx2h`; never weaken a hash check, a backend's package audit or the release gate in
  `packaging/full_bundle.py`; never upload, commit or share anything under `prepared/`, `artifacts/`, `work/` or a built
  package (a HAP or the full package). The skill's Rules section has the full list.
- The full package (the packed app plus the game backends' sources, no game content) comes only from this
  repository's Releases page. Never look for it anywhere else; when one is needed, use the player's copy or that page.
- Ask the player which folder holds their game files before looking; list file names only, never whole drives.
- The player does the account steps (Huawei sign-in in the browser, DevEco Studio, prompts on the phone, and WSL 2 or a
  restart if Docker Desktop asks for one). Back up saves before anything that uninstalls the app.
- Reply in the player's language.

For changes to the code itself: `README.md` describes the layout, `CONTRIBUTING.md` the rules (game-specific work belongs
to the backend projects and is then imported into `backends/` with `packaging/backend_import.py`), `CHANGELOG.md` what
each version changed, and `python -m unittest discover -s tests` runs the checks that need no game files.

## 本仓库（Eidosper）的 BOTW 后端与 GitHub 推送约定

- 本仓库是 **Eidosper 维护的 NX2Harmony 分支**，重点新增 **《塞尔达传说 旷野之息》BOTW 后端支持**（`botw_v1114112`，1.9.0 / `v1114112`，状态“优化中”）。完整项目说明在 `README.md`；README 顶部「BOTW 后端支持与当前状态（本项目新增）」写有声明、TOTK 改动和 Bug/应急处理。
- **BOTW 输入与现状**：从已解包的 1.9.0 目录构建（`exefs/` + 合并好的 `romfs/`，可选 `aoc1/`、`aoc2/`），不需要 `prod.keys` 或固件字体。当前画面是 **B0 雾/亮度基线 + 设置页「画面 › 水面透明」默认开**：雾、亮度、林克正常，水透明但反射/距离深度着色缺失；关掉该开关会回到水黑/深色。根因仍在雾—光—水—TBDR 链路中排查，详见 `backends/BOTW/docs/notes/README.md`、`backends/BOTW/docs/notes/光照研究/README.md` 和 Bug 汇总表；不要用旧诊断开关（`TOTK_OHOS_FOG_ALWAYS=1`、`FOG_CMP*`、`TILE_INIT=1` 等）当修复方案。
- **其他改动**：扫描器支持 TOTK 1.4.3 已解包目录（`exefs/`、`romfs/index.json`、`romfs/romfs.bin`，可选 `shared-fonts/`）；安装器图标优先提取简体中文；`nxnative` / `zstd` 环境检查只在游戏库检测到《时之笛》时才要求。
- **GitHub 推送**：远程仓库是 `origin` = `git@github.com:Eidosper/NX2Harmony.git`，默认分支 `main`，直接 `git push origin main`。此机器的 Git 凭据管理器 HTTPS 登录会卡住/无法点击，**使用已配置好的 SSH（Eidosper）推送**；`kongmuqiu/NX2Harmony` 是上游仓库，Eidosper 没有写权限，不要去推。
- **本机未提交内容不要推送**：`backends/BOTW/AppScope/app.json5` 里是本机生成的包名修改（提交里的占位值是 `nx2h.u000000.botw`），`licenses/`、`nx2h.exe`、`nx2h.local.json`、`_internal/`、`data/`、`dist/`、`work/`、`logs/`、`build/` 都是本地文件/构建产物；推送前用 `git status --short` 确认只提交源码和文档。排查笔记已脱敏，不要重新写入本机绝对路径、手机型号/序列号、真实包名或华为账号信息。
