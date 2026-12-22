#requires -Version 7.0
<#
TOTK 鸿蒙性能矩阵一键测试（Windows + hdc）
=====================================================
只重打包内两个运行时配置文件，不动游戏数据、不动存档：
  /data/storage/el2/base/haps/entry/files/android/totkrecompandroid.ini
  /data/storage/el2/base/haps/entry/files/android/env-dev-perf.txt   (env-dev*.txt 在 ini 之后加载，可覆盖任意 LARECOMP_*)
测试结束自动恢复原 ini / env-dev-perf.txt，并执行 hdc shell power-shell suspend 锁屏省电。

典型用法（手机已连、已装 perf-lab HAP）：
  pwsh -NoProfile -File backends\totkrecomp\scripts\run_perf_suite.ps1 -Install -Profile Quick
  pwsh -NoProfile -File backends\totkrecomp\scripts\run_perf_suite.ps1 -Profile Full -Long
  pwsh -NoProfile -File backends\totkrecomp\scripts\run_perf_suite.ps1 -Profile Custom -Cases base_540to1080_display,res_720to1080,ab_kspin400
  pwsh -NoProfile -File backends\totkrecomp\scripts\run_perf_suite.ps1 -DryRun     # 只生成用例与配置，不碰手机

进入游戏方式：
  默认 -AutoEnter：启动 3s 后点开始页「开始游戏」→ 等 TitleWaitSec → 点一次虚拟 A（继续游戏）→ 5s 后再点一次（确认存档）
  → 等 LoadWaitSec → WarmupSec → 清 hilog → 截图 → 采样 SampleSec 秒 → 截图 → 拉日志。
  如果存档菜单位置/虚拟按键位置变了，可先用 -NoAutoEnter 观察，或传 -ManualConfirm 每局手动进游戏后按回车。
#>
param(
  [string]$Hdc = "hdc",
  [string]$Device = "",
  [string]$Bundle = "nx2h.u000000.totk",  # 占位包名，运行时用 -Bundle 传入手机上的实际包名
  [string]$Ability = "EntryAbility",
  [string]$Hap = "",
  [switch]$Install,
  [ValidateSet("Quick", "Full", "Custom")][string]$Profile = "Full",
  [string[]]$Cases = @(),
  [switch]$Long,
  [switch]$IncludeRisky,
  [switch]$ForceContinue,
  [int]$SampleSec = 45,
  [int]$WarmupSec = 15,
  [int]$TitleWaitSec = 32,
  [int]$LoadWaitSec = 48,
  [int]$StartTapX = 771,
  [int]$StartTapY = 1899,
  [int]$PadAX = 3000,
  [int]$PadAY = 1160,
  [switch]$NoAutoEnter,
  [switch]$ManualConfirm,
  [switch]$NoSuspend,
  [switch]$NoRestore,
  [string]$OutRoot = "",
  [string]$Python = "python",
  [switch]$DryRun
)

$ErrorActionPreference = "Stop"
$script:HdcExe = $Hdc
$script:Dev = $Device
$script:BundleId = $Bundle
$Root = "/data/storage/el2/base/haps/entry/files"
$AndroidDir = "$Root/android"
$RemoteIni = "$AndroidDir/totkrecompandroid.ini"
$RemoteEnv = "$AndroidDir/env-dev-perf.txt"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
if (-not $Hap) {
  $Hap = Join-Path $PSScriptRoot "..\artifacts\release\perf-lab\totkrecomp-harmonyos-perf-lab-signed.hap"
  $Hap = (Resolve-Path $Hap).Path
}
if (-not (Test-Path -LiteralPath $Python)) { $Python = "python" }
if (-not $OutRoot) { $OutRoot = Join-Path $RepoRoot "work" }
$Stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$OutDir = Join-Path $OutRoot "perf-suite-$Stamp"
$LogDir = Join-Path $OutDir "logs"
$ShotDir = Join-Path $OutDir "shots"
$CfgDir = Join-Path $OutDir "config"
$BakDir = Join-Path $OutDir "backup"

function Write-Utf8NoBom([string]$Path, [string]$Text) {
  $enc = [System.Text.UTF8Encoding]::new($false)
  [System.IO.File]::WriteAllText($Path, $Text, $enc)
}

function Invoke-Hdc {
  param([Parameter(ValueFromRemainingArguments = $true)][string[]]$HdcArgs)
  $old = $ErrorActionPreference
  $ErrorActionPreference = "Continue"
  try {
    $out = & $script:HdcExe -t $script:Dev @HdcArgs 2>&1
    $code = $LASTEXITCODE
    return [pscustomobject]@{ Code = $code; Lines = @($out | ForEach-Object { "$_" }) }
  } finally {
    $ErrorActionPreference = $old
  }
}

function Invoke-HdcShell([string]$Command) {
  $r = Invoke-Hdc shell $Command
  return $r
}

function Push-AppFile([string]$Local, [string]$Remote) {
  $r = Invoke-Hdc file send -b $script:BundleId $Local $Remote
  if ($r.Code -ne 0 -or ($r.Lines -join "`n") -match "\[Fail\]") {
    throw "hdc file send failed ($Local -> $Remote): $($r.Lines -join ' | ')"
  }
}

function Receive-AppFile([string]$Remote, [string]$Local) {
  $dir = Split-Path -Parent $Local
  if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
  Remove-Item -LiteralPath $Local -Force -ErrorAction SilentlyContinue
  $r = Invoke-Hdc file recv -b $script:BundleId $Remote $Local
  if ($r.Code -eq 0 -and (Test-Path -LiteralPath $Local) -and ((Get-Item -LiteralPath $Local).Length -gt 0)) {
    return $true
  }
  # Fallback: shell cat (works when shell uid 2000 can read the app sandbox file).
  $c = Invoke-HdcShell "cat `"$Remote`" 2>/dev/null"
  $text = ($c.Lines -join "`n")
  if ($c.Code -eq 0 -and -not ($text -match "\[Fail\]") -and $text.Trim().Length -gt 0) {
    Write-Utf8NoBom $Local ($text + "`n")
    return $true
  }
  return $false
}

function Get-RemoteLog([string]$Local, [string]$Filter = "TOTKRecomp") {
  $r = Invoke-HdcShell "hilog -x 2>/dev/null | grep '$Filter'"
  $text = ($r.Lines -join "`n")
  if ($text.Trim().Length -gt 0) { $text += "`n" }
  Write-Utf8NoBom $Local $text
  return $r.Lines.Count
}

function Save-Screenshot([string]$Local) {
  $tmp = "/data/local/tmp/perf_" + [guid]::NewGuid().ToString("N").Substring(0, 8) + ".jpeg"
  $null = Invoke-HdcShell "snapshot_display -f $tmp"
  Start-Sleep -Milliseconds 400
  $r = Invoke-Hdc file recv $tmp $Local
  $null = Invoke-HdcShell "rm -f $tmp"
  if ($r.Code -eq 0 -and (Test-Path -LiteralPath $Local)) { return $true }
  return $false
}

function Tap([int]$X, [int]$Y) {
  $null = Invoke-HdcShell "uitest uiInput click $X $Y"
}

# ---------------------------------------------------------------- 用例定义
$BaseIni = [ordered]@{
  frame_rate = "60"
  resolution = "1x"
  output = "1080"
  output_scaling = "display"
  scaling_filter = "bilinear"
  upscaler = "sgsr1"
  sharpness = "0.200"
  game_fxaa = "1"
  antialias = "off"
  shadows = "1"
  shadow_res = "256"
  shadow_cascades = "1"
  point_shadows = "2"
  far_clip = "5000"
  aspect = "original"
  hdr = "off"
  hdr_white = "203"
  hdr_peak = "1000"
  hdr_curve = "natural"
  hdr_gamma = "1.10"
  hdr_highlight = "2.30"
  lut = "0"
  lut_strength = "1.00"
  frame_generation = "0"
  raytracing = "0"
  cutscenes_60 = "off"
  console_mode = "handheld"
  native_code = "1"
  async_render = "1"
  tiler_opts = "1"
  render_pin = "1"
  game_pin = "1"
  kspin_us = "0"
  pass_split = "auto"
  chunk_submit = "auto"
  heap_file = "0"
  ubo_direct = "0"
  feedback_inplace = "auto"
  opengtx = "0"
  pipe_prewarm = "0"
  pipe_prewarm_max = "18432"
  perf_profile = "0"
  perf_pace = "1"
  perf_overlay = "0"
  log_file = "0"
  sync_lag = "1"
  volume = "0.00"
  rumble = "0"
  motion = "0"
  mods_off = ""
}

function New-Case {
  param(
    [string]$Id, [string]$Group, [string]$Desc,
    [int]$SceneLines = 540, [int]$OutLines = 1080,
    [hashtable]$Ini = @{}, [hashtable]$Env = @{},
    [int]$Seconds = 0, [switch]$Risky
  )
  [pscustomobject]@{
    Id = $Id; Group = $Group; Desc = $Desc
    SceneLines = $SceneLines; OutLines = $OutLines
    Ini = $Ini; Env = $Env
    Seconds = $Seconds; Risky = [bool]$Risky
  }
}

$AllCases = @(
  (New-Case -Id "base_540to1080_display" -Group "baseline" -Desc "基线：540p 场景→1080p 输出，display 上屏缩放，SGSR1+FXAA，默认自动参数"),
  (New-Case -Id "display_gpu_540to1080" -Group "display" -Desc "对照：540→1080，output_scaling=gpu（旧 GPU 缩放链）" -Ini @{ output_scaling = "gpu" }),
  (New-Case -Id "res_720to1080" -Group "res" -Desc "固定 720p 场景→1080p 输出" -SceneLines 720),
  (New-Case -Id "res_900to1080" -Group "res" -Desc "固定 900p 场景→1080p 输出" -SceneLines 900),
  (New-Case -Id "res_1080to1080" -Group "res" -Desc "固定 1080p 场景→1080p 输出" -SceneLines 1080),
  (New-Case -Id "compose_540to720" -Group "compose" -Desc "540p 场景→720p 输出（缩小 compose/上屏）" -OutLines 720),
  (New-Case -Id "compose_540to540" -Group "compose" -Desc "540p 场景→540p 输出（最小 compose/上屏）" -OutLines 540),
  (New-Case -Id "post_bilinear_noaa" -Group "post" -Desc "后处理最省：bilinear 放大 + 关 FXAA" -Ini @{ upscaler = "bilinear"; game_fxaa = "0" }),
  (New-Case -Id "post_sgsr_noaa" -Group "post" -Desc "只保留 SGSR1 放大、关 FXAA（分离 FXAA 成本）" -Ini @{ game_fxaa = "0" }),
  (New-Case -Id "post_hdr_vivid" -Group "post" -Desc "HDR Vivid 开启（对照 HDR compose 成本）" -Ini @{ hdr = "vivid" }),
  (New-Case -Id "ab_kspin200" -Group "ab" -Desc "A/B：等待自旋 200 μs" -Ini @{ kspin_us = "200" }),
  (New-Case -Id "ab_kspin400" -Group "ab" -Desc "A/B：等待自旋 400 μs" -Ini @{ kspin_us = "400" }),
  (New-Case -Id "ab_pass_split_off" -Group "ab" -Desc "A/B：关闭长 pass 中途分段提交（SPLIT_US=0）" -Ini @{ pass_split = "off" }),
  (New-Case -Id "ab_chunk_submit_off" -Group "ab" -Desc "A/B：关闭分块提交（CHUNK_US=0，整帧提交）" -Ini @{ chunk_submit = "off" }),
  (New-Case -Id "ab_pass_split_chunk_off" -Group "ab" -Desc "A/B：同时关闭长 pass 分段与分块提交" -Ini @{ pass_split = "off"; chunk_submit = "off" }),
  (New-Case -Id "ab_shadows_off" -Group "ab" -Desc "A/B：关闭阴影（去掉固定尺寸阴影 pass）" -Ini @{ shadows = "0" }),
  (New-Case -Id "ab_feedback_off" -Group "ab" -Desc "A/B：关闭 in-place feedback（反馈拷贝走原路径）" -Ini @{ feedback_inplace = "off" }),
  (New-Case -Id "ab_heap_ubo" -Group "ab" -Desc "A/B：heap_file=1 + ubo_direct=1（设备堆缓冲，若支持则省 UBO 上传）" -Ini @{ heap_file = "1"; ubo_direct = "1" }),
  (New-Case -Id "ab_present_mailbox" -Group "ab" -Desc "A/B（风险项）：present mode mailbox（LARECOMP_VK_PRESENT=mailbox）" -Env @{ LARECOMP_VK_PRESENT = "mailbox" } -Risky),
  (New-Case -Id "diag_gpuprof_540to1080" -Group "diag" -Desc "诊断：开启 renderer_stats + 周期抓 6 帧 [gpuprof] 单帧分段" -Ini @{ perf_profile = "1"; perf_pace = "0" } -Env @{ LARECOMP_GPUPROF_EVERY = "240"; LARECOMP_GPUPROF_FROM = "300"; LARECOMP_GPUPROF_MAX = "6" }),
  (New-Case -Id "thermal_540to1080_10min" -Group "thermal" -Desc "长时稳态/温控：基线配置连续 600 秒" -Seconds 600)
)

$QuickIds = @(
  "base_540to1080_display", "display_gpu_540to1080", "res_720to1080", "res_1080to1080",
  "post_bilinear_noaa", "ab_kspin200", "ab_kspin400", "ab_pass_split_off", "ab_shadows_off",
  "ab_heap_ubo", "diag_gpuprof_540to1080"
)

$Selected = @()
if ($Profile -eq "Custom") {
  if (-not $Cases -or $Cases.Count -eq 0) { throw "-Profile Custom 需要 -Cases id1,id2,..." }
  $wanted = @($Cases | ForEach-Object { $_ -split "," } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
  foreach ($w in $wanted) {
    $hit = $AllCases | Where-Object { $_.Id -eq $w }
    if (-not $hit) { throw "未知用例：$w。可用：$($AllCases.Id -join ', ')" }
    $Selected += $hit
  }
} elseif ($Profile -eq "Quick") {
  $Selected = @($AllCases | Where-Object { $QuickIds -contains $_.Id })
} else {
  $Selected = @($AllCases | Where-Object { $_.Id -ne "thermal_540to1080_10min" })
  if ($Long) { $Selected += ($AllCases | Where-Object { $_.Id -eq "thermal_540to1080_10min" }) }
  if (-not $IncludeRisky) { $Selected = @($Selected | Where-Object { -not $_.Risky }) }
}
if ($IncludeRisky -and $Profile -ne "Full") {
  $Selected += @($AllCases | Where-Object { $_.Risky -and ($Selected.Id -notcontains $_.Id) })
}

if ($DryRun) {
  foreach ($d in @($OutDir, $LogDir, $ShotDir, $CfgDir, $BakDir)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
} else {
  foreach ($d in @($OutDir, $LogDir, $ShotDir, $CfgDir, $BakDir)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
  $devList = @()
  $old = $ErrorActionPreference; $ErrorActionPreference = "Continue"
  try { $devList = @(& $Hdc list targets 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ -and $_ -notmatch '^\[Empty\]$' }) } finally { $ErrorActionPreference = $old }
  if (-not $Device) {
    if ($devList.Count -eq 0) { throw "没有找到 hdc 设备。请插好手机并确认 'hdc list targets' 有设备号；离线预览可加 -DryRun。" }
    $Device = $devList[0]; $script:Dev = $Device
  }
  Write-Host "设备: $Device  包名: $Bundle  输出: $OutDir"
  if ($Install) {
    if (-not (Test-Path -LiteralPath $Hap)) { throw "找不到 HAP：$Hap" }
    Write-Host "安装 HAP：$Hap"
    $r = & $Hdc -t $Device install -r $Hap 2>&1
    Write-Host ($r -join "`n")
    if (($r -join "`n") -match "\[Fail\]|failed|Failure") { throw "HAP 安装失败；未继续测试。" }
  } else {
    Write-Host "未指定 -Install：使用手机上当前已装版本（请确认已安装 perf-lab HAP）。"
  }
}

# ---------------------------------------------------------------- 生成配置
function Build-CaseConfig($C, [int]$DefaultSeconds) {
  $ini = [ordered]@{}
  foreach ($k in $BaseIni.Keys) { $ini[$k] = $BaseIni[$k] }
  foreach ($k in $C.Ini.Keys) { $ini[$k] = $C.Ini[$k] }
  $ini["output"] = [string]$C.OutLines
  $env = [ordered]@{}
  $scale = [double]$C.SceneLines / 900.0
  $env["LARECOMP_SCALE"] = [string]::Format([System.Globalization.CultureInfo]::InvariantCulture, "{0:0.0###}", $scale)
  foreach ($k in $C.Env.Keys) { $env[$k] = $C.Env[$k] }
  $sec = if ($C.Seconds -gt 0) { $C.Seconds } else { $DefaultSeconds }
  $iniText = ($ini.Keys | ForEach-Object { "$_ = $($ini[$_])" }) -join "`n"
  $envText = "# run_perf_suite case $($C.Id)`n" + (($env.Keys | ForEach-Object { "$_=$($env[$_])" }) -join "`n") + "`n"
  $caseMeta = [ordered]@{
    id = $C.Id; group = $C.Group; desc = $C.Desc
    scene_lines = $C.SceneLines; out_lines = $C.OutLines
    display_scaling = $ini["output_scaling"]
    seconds = $sec
    ini_overrides = $C.Ini
    env = $env
  }
  [pscustomobject]@{ IniText = $iniText + "`n"; EnvText = $envText; Meta = $caseMeta; Seconds = $sec }
}

$CaseMetas = @()
foreach ($c in $Selected) {
  $cfg = Build-CaseConfig $c $SampleSec
  Write-Utf8NoBom (Join-Path $CfgDir "$($c.Id).ini") $cfg.IniText
  Write-Utf8NoBom (Join-Path $CfgDir "$($c.Id).env.txt") $cfg.EnvText
  $CaseMetas += $cfg.Meta
}
Write-Utf8NoBom (Join-Path $OutDir "cases.json") ($CaseMetas | ConvertTo-Json -Depth 8)

Write-Host "`n用例 ($($Selected.Count))："
foreach ($c in $Selected) {
  $cfg = Build-CaseConfig $c $SampleSec
  $tags = @()
  if ($c.Ini.Count -gt 0) { $tags += ("ini:" + (($c.Ini.Keys | ForEach-Object { "$_=$($c.Ini[$_])" }) -join ",")) }
  if ($c.Env.Count -gt 0) { $tags += ("env:" + (($c.Env.Keys | ForEach-Object { "$_=$($c.Env[$_])" }) -join ",")) }
  Write-Host ("  {0,-30} {1,3}->{2,4} {3}s  {4}  {5}" -f $c.Id, $c.SceneLines, $c.OutLines, $cfg.Seconds, $c.Desc, ($tags -join " "))
}

if ($DryRun) {
  Write-Host "`n[DryRun] 配置已写到 $CfgDir；不连接设备、不执行采样。"
  & $Python (Join-Path $PSScriptRoot "perf_analyze.py") $OutDir
  exit 0
}

# ---------------------------------------------------------------- 备份
$BakIni = Join-Path $BakDir "totkrecompandroid.ini.userbak"
$BakEnv = Join-Path $BakDir "env-dev-perf.txt.userbak"
$HadEnv = $false
$HadIni = Receive-AppFile $RemoteIni $BakIni
if (-not $HadIni) {
  throw "无法备份设备上的 totkrecompandroid.ini（$RemoteIni）。为避免覆盖用户设置，已中止；请确认包名/文件路径或 hdc file recv 权限。"
}
if (Receive-AppFile $RemoteEnv $BakEnv) { $HadEnv = $true }
Write-Host "已备份配置：ini=$HadIni env-dev-perf=$HadEnv"
# 给用户留一份设置备份（不参与本脚本，便于手动恢复）
try { $null = Receive-AppFile "$AndroidDir/settings.json" (Join-Path $BakDir "settings.json.userbak") } catch {}

$NeedRestore = $true
$Failed = $false
try {
  $idx = 0
  foreach ($c in $Selected) {
    $idx++
    $cfg = Build-CaseConfig $c $SampleSec
    $id = $c.Id
    Write-Host "`n[$idx/$($Selected.Count)] $id  ($($cfg.Seconds)s) — $($c.Desc)"
    $null = Invoke-HdcShell "aa force-stop $Bundle"
    Push-AppFile (Join-Path $CfgDir "$id.ini") $RemoteIni
    Push-AppFile (Join-Path $CfgDir "$id.env.txt") $RemoteEnv
    $null = Invoke-HdcShell "hilog -r"

    $r = Invoke-HdcShell "aa start -a $Ability -b $Bundle"
    if ($r.Lines -join "`n" -match "\[Fail\]") { throw "aa start 失败：$($r.Lines -join ' | ')" }
    if ($ManualConfirm -or $NoAutoEnter) {
      if ($ManualConfirm) {
        Write-Host "  请手动进入游戏（站到可测试的位置），然后回到本窗口按 Enter 开始预热+采样..."
        $null = Read-Host
      } else {
        Start-Sleep -Seconds ($TitleWaitSec + $LoadWaitSec)
      }
    } else {
      Start-Sleep -Seconds 3
      Tap $StartTapX $StartTapY
      Start-Sleep -Seconds $TitleWaitSec
      Tap $PadAX $PadAY
      Start-Sleep -Seconds 5
      Tap $PadAX $PadAY
      Start-Sleep -Seconds $LoadWaitSec
    }
    if ($WarmupSec -gt 0) { Start-Sleep -Seconds $WarmupSec }

    # 采样前保存一份启动日志（配置生效证据）
    $null = Get-RemoteLog (Join-Path $LogDir "$id.startup.log")
    $null = Invoke-HdcShell "hilog -r"
    $null = Save-Screenshot (Join-Path $ShotDir "$id`_start.jpeg")

    $remain = $cfg.Seconds
    while ($remain -gt 0) {
      $step = [Math]::Min(15, $remain)
      Start-Sleep -Seconds $step
      $remain -= $step
    }
    $null = Save-Screenshot (Join-Path $ShotDir "$id`_end.jpeg")
    $n = Get-RemoteLog (Join-Path $LogDir "$id.sample.log")

    $sampleFile = Join-Path $LogDir "$id.sample.log"
    $sampleText = if (Test-Path -LiteralPath $sampleFile) { Get-Content -LiteralPath $sampleFile -Raw -ErrorAction SilentlyContinue } else { "" }
    $hasPerf = ($sampleText -match "\[ohos-perf\]")
    if ($hasPerf) {
      Write-Host "  完成：sample.log $n 行，含 [ohos-perf] 统计。"
    } else {
      Write-Host "  [警告] sample.log 没有 [ohos-perf]：可能还在标题/读档界面，或自动点击未进入游戏。截图：$ShotDir\${id}_end.jpeg"
      if ($idx -eq 1 -and -not $ForceContinue) {
        throw "首个用例未采到游戏内性能数据，已停止以免空跑。请查看首张截图；可调整 -StartTapX/-StartTapY/-PadAX/-PadAY/-TitleWaitSec/-LoadWaitSec，或加 -ManualConfirm 手动进游戏后重跑（-ForceContinue 可忽略并继续）。"
      }
    }
    $null = Invoke-HdcShell "aa force-stop $Bundle"
  }
} catch {
  $Failed = $true
  Write-Host "`n[中止] $($_.Exception.Message)" -ForegroundColor Red
} finally {
  if ($NeedRestore -and -not $NoRestore) {
    Write-Host "`n恢复设备原配置..."
    try {
      if (Test-Path -LiteralPath $BakIni) {
        Push-AppFile $BakIni $RemoteIni
        Write-Host "  已恢复 totkrecompandroid.ini"
      }
      if ($HadEnv -and (Test-Path -LiteralPath $BakEnv)) {
        Push-AppFile $BakEnv $RemoteEnv
        Write-Host "  已恢复 env-dev-perf.txt"
      } elseif (-not $HadEnv) {
        $null = Invoke-HdcShell "rm -f $RemoteEnv"
        Write-Host "  已移除测试用 env-dev-perf.txt"
      }
    } catch {
      Write-Host "  [警告] 恢复配置失败：$($_.Exception.Message)。备份在 $BakDir，请手动恢复后再用手机。" -ForegroundColor Yellow
      $Failed = $true
    }
    $null = Invoke-HdcShell "aa force-stop $Bundle"
    if (-not $NoSuspend) {
      $null = Invoke-HdcShell "power-shell suspend"
      Write-Host "  已执行 power-shell suspend 锁屏省电。"
    }
  }
  try { & $Python (Join-Path $PSScriptRoot "perf_analyze.py") $OutDir } catch { Write-Host "分析脚本失败：$($_.Exception.Message)" -ForegroundColor Yellow }
}
Write-Host "`n输出目录：$OutDir"
if (Test-Path -LiteralPath (Join-Path $OutDir "report.md")) {
  Write-Host "报告：$(Join-Path $OutDir 'report.md')"
  Write-Host "表格：$(Join-Path $OutDir 'summary.csv')"
}
if ($Failed -or ($LASTEXITCODE -and $LASTEXITCODE -ne 0)) { exit 1 }
exit 0