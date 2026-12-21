# TOTK 存档修改器数据提取（自包含离线链路）

从本机游戏包（TOTK 1.4.3 `romfs`）重新生成：

`entry/src/main/resources/rawfile/save_editor_data.json`

包含简体中文物品/装备名、各物品袋可添加目录、装备最大耐久、可洗词条白名单、融合部件中文名、武器融合耐久上限，以及防具强化阶段（Rank）、基础防御力（BaseDefense）与下一阶段（NextRankActor）强化链。不会读取或修改任何存档、不会操作手机。

## 用法

在 **Windows PowerShell 5.1**（不是 PowerShell 7，`Add-Type` 需要）下执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File `
  backends\totkrecomp\scripts\save-data-extract\extract_save_editor_data.ps1 `
  -GameRoot "<你的 TOTK 1.4.3 游戏目录>" `
  -Python "python"
```

默认输出覆盖 `backends/totkrecomp/entry/src/main/resources/rawfile/save_editor_data.json`；可选参数 `-OutJson <路径>`、`-WorkDir <中间目录>`（默认 `%TEMP%\NX2H-totk-save-data`）、`-ZstdDll <libzstd.dll>`（默认 Git for Windows 自带路径）。

`GameRoot` 可指向包含 `romfs/` 或 `runtime/romfs/` 的游戏目录。

## 两步拆开

1. `extract_to_work.ps1 -GameRoot <游戏目录> -OutDir <中间目录>`
   - 从 `Mals/USen.Product.*.sarc.zs`、`Mals/CNzh.Product.*.sarc.zs` 只读 `ActorMsg/PouchContent.msbt` 与 `ActorMsg/Attachment.msbt`，提取中英文名与 `_Adjective`；
   - 从 `RSDB/PouchActorInfo.Product.*.rstbl.byml.zs` 读物品袋分类与武器 `MaxRecordExtraLife`；
   - 从 `GameParameter/SharpInfo/Default.game__weapon__SharpInfoTable.bgyml` 读词条白名单；
   - 从各装备 `Pack/Actor/*.pack.zs` 的 `Life/LifeParameters` 读 `MaxLife`，从融合候选的 `Component/AttachmentParam` 判断是否可融合；
   - 从防具 `Pack/Actor/Armor_*.pack.zs` 的 `Component/ArmorParam/*.game__component__ArmorParam.bgyml` 读 `Rank`（缺省 1）、`BaseDefense`（缺省 -1 表示未知）与 `NextRankActor`（去掉 `Work/Actor/` 前缀后的下一阶段防具 ID）；
   - 输出 `PouchActorInfo.json`、`SharpInfo.json`、`pouch_catalog.json`、`fuse_parts.json`、`armor_info.json`、`item_names.tsv`、`item_names_cnzh.tsv`。
2. `make_save_editor_data.py <中间目录> <输出 JSON>`：合并中文名并压成 rawfile JSON。

## 实测（2026-12-21，1.4.3 游戏包）

- `names` 1,434；`catalog`：Material 251 / SpecialParts 27 / KeyItem 18 / **Food 68** / Weapon 114 / Bow 30 / Shield 33 / Armor 552（KeyItem 仅收 `PouchStockable=true` 且有中文名的 18 条可堆叠重要物品：魔犹伊的遗失物、左纳乌能源结晶/大结晶/特大结晶、驿站住宿券、小钥匙、魄/大魄/特大魄、依盖队设计图、设计图石板、祝福之光、心之容器、克洛格的果实、贤者的遗志、精力容器、残旧的地图、传送标记器；Food 仅收 `PouchStockable=true` 且有中文名的 68 条静态 Actor ID 料理：水煮蛋、冰冻鱼/肉/禽肉、烤鱼/兽肉/禽肉、烤苹果等，不含动态多材料料理）；
- `sharp`：Weapon 102 / Bow 27 / Shield 31 / NoLongThrow 7 / FiveWay 4；
- `fuseParts` 528（40 个材料因无 `AttachmentParam` 跳过）；`fuseMax` 127（114 件武器全有上限，3–25）；
- `armorInfo` 552：Rank 1=136、2=104、3=104、4=104、5=104；共 104 条五阶强化链 + 32 件独立防具；所有 `next` 均指向目录内、链条 Rank 连续递增；防御力 1–84，1 件未知（`Armor_1151_Head` 残旧的发夹：其 ArmorParam 只继承默认文件且没有 `BaseDefense`，UI 显示“防御 ?”）。
- 两处特殊 ActorParam 文件名与 ID 不同：`Armor_011_Upper` 包内文件名为 `Armor_030_Upper`（Rank 缺省 1，BaseDefense 3，NextRankActor `Armor_037_Upper`），`Armor_1151_Head` 包内为 `Armor_Default_Head`；脚本按“精确 ID 优先，否则取唯一 `Component/ArmorParam/*.game__component__ArmorParam.bgyml`”处理。
- 重跑 `auto-run5`（含 `armorInfo`、`KeyItem` 与 `Food` 静态料理目录）输出 132,594 B，SHA256 `04A879C4D0F17FB8162AFC8B347604287FA5144A4647B726BB164B32A5CC91FB`，与打包进 `cheat-ed8` 的 rawfile 逐字节相同。`auto-run4`（131,248 B，SHA256 `E3558A584DAC72D756C7BDAFA95932A7C0E5C5447B4A485E5B716B843FFCAC74`，含 KeyItem 无 Food）、`auto-run3`（130,824 B，`DBF24DE6…97A25`，无 KeyItem 目录）与 `auto-run2`（无 armorInfo）保留在 work 目录供对比。

## 说明与许可

- 3 个共享 CommonName 的融合部件无独立中文名，沿用英文回退：`AsbObj_RockParts_C_S_01`→Rock、`AsbObj_SharpRock_A_S_01`→Sharp Rock、`DgnObj_Train_A_01`→Mine Cart；其余 525 个用 CNzh 名。
- 剧情锁定武器 `Weapon_Sword_070` / `_Broken` 不进可添加目录（引擎侧也拒绝删除/复制/改词条/改融合，仅允许改耐久）。
- 提取逻辑与 `TotkText.cs`、`Byml.cs` 参考并改写自 [chamoy223/totk-save-editor-mod-menu](https://github.com/chamoy223/totk-save-editor-mod-menu)（MIT License，Copyright (c) 2026 chamoy223），许可文本已放入 `rawfile/licenses/totk-save-editor-mod-menu-MIT.txt`；本目录脚本仅离线生成数据，不随 HAP 执行。
- 游戏版本更新后若 RSDB/文本版本号变化，脚本按 `Product\.\d+` 自动匹配，无需改脚本；`gameVersion` 字段目前仍写 `1.4.3`，升级版本时需同步改 `make_save_editor_data.py` 并重新核对数据。