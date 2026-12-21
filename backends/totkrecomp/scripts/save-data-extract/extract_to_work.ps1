# Extracts everything the TOTK save editor data table needs from the local game package.
# Requires Windows PowerShell 5.1 (Add-Type) + Git for Windows' libzstd.dll.
# Outputs into -OutDir: PouchActorInfo.json, SharpInfo.json, pouch_catalog.json,
# fuse_parts.json, item_names.tsv (English), item_names_cnzh.tsv (Simplified Chinese).
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$ZstdDll = 'C:\Program Files\Git\mingw64\bin\libzstd.dll'
)
$ErrorActionPreference = 'Stop'

$GameRoot = (Resolve-Path -LiteralPath $GameRoot).Path
$romfs = Join-Path $GameRoot 'romfs'
if (-not (Test-Path -LiteralPath (Join-Path $romfs 'index.json'))) {
    $alt = Join-Path $GameRoot 'runtime\romfs'
    if (Test-Path -LiteralPath (Join-Path $alt 'index.json')) { $romfs = $alt } else { throw "romfs\index.json not found under $GameRoot" }
}
$romfsBin = Join-Path $romfs 'romfs.bin'
$idxPath = Join-Path $romfs 'index.json'
if (-not (Test-Path -LiteralPath $romfsBin)) { throw "romfs.bin not found: $romfsBin" }
if (-not (Test-Path -LiteralPath $ZstdDll)) { throw "libzstd.dll not found: $ZstdDll (pass -ZstdDll or install Git for Windows)" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path

Add-Type -Path (Join-Path $PSScriptRoot 'TotkText.cs')
Add-Type -Path (Join-Path $PSScriptRoot 'Byml.cs')
[TotkText]::Init($ZstdDll)

$idx = [IO.File]::ReadAllText($idxPath)
function Get-Entry([string]$pattern) {
    $m = [regex]::Match($idx, '"path":\s*"(' + $pattern + ')",\s*"offset":\s*(\d+),\s*"size":\s*(\d+)')
    if (-not $m.Success) { throw "not in romfs index: $pattern" }
    [pscustomobject]@{ Path = $m.Groups[1].Value; Off = [long]$m.Groups[2].Value; Size = [int]$m.Groups[3].Value }
}
function Get-EntryOrNull([string]$pattern) {
    $m = [regex]::Match($idx, '"path":\s*"(' + $pattern + ')",\s*"offset":\s*(\d+),\s*"size":\s*(\d+)')
    if (-not $m.Success) { return $null }
    [pscustomobject]@{ Path = $m.Groups[1].Value; Off = [long]$m.Groups[2].Value; Size = [int]$m.Groups[3].Value }
}
function Read-Entry($e) { [TotkText]::ReadRomfs($romfsBin, $e.Off, $e.Size) }
function Quote([string]$s) { '"' + ($s -replace '\\', '\\' -replace '"', '\"' -replace "`r", ' ' -replace "`n", ' ' -replace "`t", ' ') + '"' }
function Clean([string]$s) { $s -replace "[`r`n`t]", ' ' }

[TotkText]::LoadDicts((Read-Entry (Get-Entry 'Pack/ZsDic\.pack\.zs')))

function Read-LangNames([string]$langPattern, [hashtable]$pouch, [hashtable]$attach, [hashtable]$adj) {
    $entry = Get-Entry $langPattern
    $sarc = [TotkText]::Sarc([TotkText]::Zstd((Read-Entry $entry)))
    foreach ($k in @('ActorMsg/PouchContent.msbt', 'ActorMsg/Attachment.msbt')) {
        if (-not $sarc.ContainsKey($k)) { throw "$($entry.Path) has no $k" }
        $msg = [TotkText]::Msbt($sarc[$k])
        foreach ($l in $msg.Keys) {
            $v = Clean $msg[$l]
            if ($l -match '^(.+)_Name$') {
                $id = $Matches[1]
                if ($k -eq 'ActorMsg/PouchContent.msbt') { $pouch[$id] = $v }
                elseif (-not $attach.ContainsKey($id)) { $attach[$id] = $v }
            } elseif ($adj -ne $null -and $k -eq 'ActorMsg/Attachment.msbt' -and $l -match '^(.+)_Adjective$') {
                $adj[$Matches[1]] = $v
            }
        }
    }
    return $entry.Path
}

$usenPouch = @{}; $usenAttach = @{}; $usenAdj = @{}
$usenPath = Read-LangNames 'Mals/USen\.Product\.\d+\.sarc\.zs' $usenPouch $usenAttach $usenAdj
$cnPouch = @{}; $cnAttach = @{}; $cnAdj = $null
$cnPath = Read-LangNames 'Mals/CNzh\.Product\.\d+\.sarc\.zs' $cnPouch $cnAttach $cnAdj

$enNames = @{}
foreach ($k in $usenPouch.Keys) { $enNames[$k] = $usenPouch[$k] }
foreach ($k in $usenAttach.Keys) { if (-not $enNames.ContainsKey($k)) { $enNames[$k] = $usenAttach[$k] } }
$cnNames = @{}
foreach ($k in $cnPouch.Keys) { $cnNames[$k] = $cnPouch[$k] }
foreach ($k in $cnAttach.Keys) { if (-not $cnNames.ContainsKey($k)) { $cnNames[$k] = $cnAttach[$k] } }

$ids = [string[]]$enNames.Keys
[Array]::Sort($ids, [StringComparer]::Ordinal)
$enLines = New-Object Collections.Generic.List[string]
foreach ($id in $ids) { $enLines.Add("$id`t$($enNames[$id])") }
[IO.File]::WriteAllLines((Join-Path $OutDir 'item_names.tsv'), $enLines, [Text.UTF8Encoding]::new($false))

$cids = [string[]]$cnNames.Keys
[Array]::Sort($cids, [StringComparer]::Ordinal)
$cnLines = New-Object Collections.Generic.List[string]
foreach ($id in $cids) { $cnLines.Add("$id`t$($cnNames[$id])") }
[IO.File]::WriteAllLines((Join-Path $OutDir 'item_names_cnzh.tsv'), $cnLines, [Text.UTF8Encoding]::new($false))
"text: $usenPath / $cnPath | en names: $($enLines.Count), cn names: $($cnLines.Count)"

$paiEntry = Get-Entry 'RSDB/PouchActorInfo\.Product\.\d+\.rstbl\.byml\.zs'
$paiBytes = [TotkText]::Zstd((Read-Entry $paiEntry))
[IO.File]::WriteAllBytes((Join-Path $OutDir 'PouchActorInfo.byml'), $paiBytes)
$paiJson = [Byml]::ToJson($paiBytes)
[IO.File]::WriteAllText((Join-Path $OutDir 'PouchActorInfo.json'), $paiJson, [Text.UTF8Encoding]::new($false))

$sharpEntry = Get-Entry 'GameParameter/SharpInfo/Default\.game__weapon__SharpInfoTable\.bgyml'
[IO.File]::WriteAllText((Join-Path $OutDir 'SharpInfo.json'), [Byml]::ToJson((Read-Entry $sharpEntry)), [Text.UTF8Encoding]::new($false))
"tables: $($paiEntry.Path); $($sharpEntry.Path)"

$rows = $paiJson | ConvertFrom-Json
$stack = @('Material', 'SpecialParts')
$exclude = @('Weapon_Sword_070', 'Weapon_Sword_070_Broken')
$gear = @('Weapon', 'Bow', 'Shield')
$cat = [ordered]@{}
foreach ($c in @($stack + @('KeyItem', 'Food') + $gear + @('Armor'))) { $cat[$c] = [ordered]@{} }
$skipped = New-Object Collections.Generic.List[string]
foreach ($r in ($rows | Sort-Object __RowId)) {
    $c = $r.PouchCategory; $id = $r.__RowId
    if (-not $c -or -not $cat.Contains($c) -or -not $enNames[$id] -or ($exclude -contains $id)) { continue }
    if ($c -eq 'KeyItem') {
        # Only named, stackable key items (PouchStockable=true): 18 entries such as Light of Blessing,
        # Sage's Will, Heart/Stamina Vessel, Bubbul Gem, Korok Seed, Zonaite charge materials.
        if ($r.PouchStockable -eq $true) { $cat['KeyItem'][$id] = 1 }
        continue
    }
    if ($c -eq 'Food') {
        # Only named, static actor-id foods (PouchStockable=true): boiled/roasted/chilled items
        # whose name/effects come from the actor pack. Dynamic multi-ingredient meals have no
        # fixed actor id and are intentionally excluded.
        if ($r.PouchStockable -eq $true) { $cat['Food'][$id] = 1 }
        continue
    }
    if ($gear -contains $c) {
        $packEntry = Get-EntryOrNull ("Pack/Actor/$([regex]::Escape($id))\.pack\.zs")
        if (-not $packEntry) { $skipped.Add("$id (no actor pack)"); continue }
        $sarc = [TotkText]::Sarc([TotkText]::Zstd((Read-Entry $packEntry)))
        $life = $null
        foreach ($k in $sarc.Keys) {
            if ($k -like 'Life/LifeParameters/*') {
                $m = [regex]::Match([Byml]::ToJson($sarc[$k]), '"MaxLife":(-?\d+)')
                if ($m.Success) { $life = [int]$m.Groups[1].Value }
            }
        }
        if ($life -eq $null -or $life -le 0) { $skipped.Add("$id (no MaxLife)"); continue }
        $cat[$c][$id] = $life
    } else {
        $cat[$c][$id] = 1
    }
}
$catJson = ($cat.Keys | ForEach-Object { $c = $_; "`"$c`":{" + (($cat[$c].Keys | ForEach-Object { "`"$_`":$($cat[$c][$_])" }) -join ',') + '}' }) -join ",`n"
[IO.File]::WriteAllText((Join-Path $OutDir 'pouch_catalog.json'), "{`n$catJson`n}", [Text.UTF8Encoding]::new($false))
foreach ($c in $cat.Keys) { "  catalog {0,-13} {1}" -f $c, $cat[$c].Count }
if ($skipped.Count) { "  catalog skipped: " + ($skipped -join ', ') }

# Fusable parts: actors with an Attachment.msbt _Adjective label, all materials, plus three shared-name world objects.
$seen = @{ 'AsbObj_RockParts_C_S_01' = 'Rock'; 'AsbObj_SharpRock_A_S_01' = 'Sharp Rock'; 'DgnObj_Train_A_01' = 'Mine Cart' }
$res = [ordered]@{}; $skipParts = New-Object Collections.Generic.List[string]
$cand = @($usenAdj.Keys) + @($cat['Material'].Keys) + @($seen.Keys) | Sort-Object -Unique
foreach ($id in $cand) {
    $packEntry = Get-EntryOrNull ("Pack/Actor/$([regex]::Escape($id))\.pack\.zs")
    if (-not $packEntry) { $skipParts.Add("$id (no pack)"); continue }
    $sarc = [TotkText]::Sarc([TotkText]::Zstd((Read-Entry $packEntry)))
    if (-not ($sarc.Keys | Where-Object { $_ -like 'Component/AttachmentParam/*' })) { $skipParts.Add("$id (no AttachmentParam)"); continue }
    $label = if ($usenPouch[$id]) { $usenPouch[$id] } elseif ($usenAttach[$id]) { $usenAttach[$id] } elseif ($usenAdj[$id]) { $usenAdj[$id] -replace '-', ' ' } else { $seen[$id] }
    $res[$id] = $label
}
$partsJson = '{' + (($res.Keys | ForEach-Object { (Quote $_) + ':' + (Quote $res[$_]) }) -join ',') + '}'
[IO.File]::WriteAllText((Join-Path $OutDir 'fuse_parts.json'), $partsJson, [Text.UTF8Encoding]::new($false))
"fuseParts: $($res.Count) (skipped $($skipParts.Count))"
if ($skipParts.Count) { "  fuseParts skipped: " + ($skipParts -join ', ') }

# Armor metadata: Rank (default 1), BaseDefense, and the exact NextRankActor chain from each actor's ArmorParam.
# 552 armor packs are decoded again here (read-only) so the UI can show stars / defense and step through ranks.
$armorInfo = [ordered]@{}
$armorSkip = New-Object Collections.Generic.List[string]
$rankHist = @{}
$defUnknown = 0
foreach ($id in $cat['Armor'].Keys) {
    $packEntry = Get-EntryOrNull ("Pack/Actor/$([regex]::Escape($id))\.pack\.zs")
    if (-not $packEntry) { $armorSkip.Add("$id (no pack)"); $armorInfo[$id] = [ordered]@{ rank = 1; def = -1; next = '' }; continue }
    $sarc = [TotkText]::Sarc([TotkText]::Zstd((Read-Entry $packEntry)))
    $exact = "Component/ArmorParam/$id.game__component__ArmorParam.bgyml"
    $paramKey = $null
    if ($sarc.ContainsKey($exact)) {
        $paramKey = $exact
    } else {
        $paramMatches = @($sarc.Keys | Where-Object { $_ -like 'Component/ArmorParam/*.game__component__ArmorParam.bgyml' })
        if ($paramMatches.Count -ge 1) {
            $paramKey = $paramMatches[0]
            if ($paramMatches.Count -gt 1) { $armorSkip.Add("$id (multiple ArmorParam, using $paramKey)") }
        }
    }
    if ($null -eq $paramKey) { $armorSkip.Add("$id (no ArmorParam)"); $armorInfo[$id] = [ordered]@{ rank = 1; def = -1; next = '' }; continue }
    $j = [Byml]::ToJson($sarc[$paramKey]) | ConvertFrom-Json
    $rank = 1
    if ($null -ne $j.Rank) { $rank = [int]$j.Rank }
    $def = -1
    if ($null -ne $j.BaseDefense) { $def = [int]$j.BaseDefense } else { $defUnknown++ }
    $next = ''
    if ($j.NextRankActor -match 'Work/Actor/([^.]+)\.') { $next = $Matches[1] }
    $armorInfo[$id] = [ordered]@{ rank = $rank; def = $def; next = $next }
    if ($rankHist.ContainsKey($rank)) { $rankHist[$rank]++ } else { $rankHist[$rank] = 1 }
}
[IO.File]::WriteAllText((Join-Path $OutDir 'armor_info.json'), (ConvertTo-Json $armorInfo -Depth 4 -Compress), [Text.UTF8Encoding]::new($false))
$rankSummary = ($rankHist.GetEnumerator() | Sort-Object Name | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join ' '
$badNext = @($armorInfo.Keys | Where-Object { $armorInfo[$_].next -ne '' -and -not $armorInfo.Contains($armorInfo[$_].next) })
"armorInfo: $($armorInfo.Count) (ranks $rankSummary; def unknown $defUnknown; next not in catalog $($badNext.Count))"
if ($armorSkip.Count) { "  armorInfo notes: " + ($armorSkip -join ', ') }
if ($badNext.Count) { "  armorInfo next missing: " + ($badNext -join ', ') }
"done -> $OutDir"