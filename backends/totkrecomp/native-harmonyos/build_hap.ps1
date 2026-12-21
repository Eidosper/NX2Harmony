# Build the totkrecomp backend HAP. NX2Harmony applies the per-PC bundle name and signing before calling this script;
# a standalone run reads AppScope/app.json5 (or -Bundle) and applies the per-user nx2h signing itself.
# Usage: pwsh -File backends\totkrecomp\native-harmonyos\build_hap.ps1 [-Tag dev] [-Bundle nx2h.<bundle>]
param([string]$Tag = 'dev', [string]$DevEcoRoot = '', [string]$Bundle = '', [string]$Icon = '', [switch]$RebuildRuntime, [switch]$RebuildNapi)
$ErrorActionPreference = 'Stop'
$scriptDir = $PSScriptRoot
$root = (Resolve-Path "$scriptDir\..").Path
$repo = (Resolve-Path "$root\..\..").Path
if (-not $DevEcoRoot) { $DevEcoRoot = if ($env:TOTK_DEVECO) { $env:TOTK_DEVECO } else { 'C:\Program Files\Huawei\DevEco Studio' } }
$node = Join-Path $DevEcoRoot 'tools\node\node.exe'
$ohpm = Join-Path $DevEcoRoot 'tools\ohpm\bin\pm-cli.js'
$hvigor = Join-Path $DevEcoRoot 'tools\hvigor\bin\hvigorw.js'
foreach ($t in $node, $ohpm, $hvigor) { if (-not (Test-Path $t)) { throw "missing $t (set TOTK_DEVECO)" } }

$work = "$repo\work\totkrecomp-ohos"
$runtime = "$work\libmain.so"
$napi = "$work\libtotkrecomp.so"
$gamelib = "$repo\work\totkrecomp-recomp\gamelib-build\totkgame.so"
$gamelibId = "$gamelib.id"

# Build the native pieces if they are missing (or when asked): libmain.so = TOTKDroid OHOS runtime,
# libtotkrecomp.so = ArkTS <-> runtime NAPI bridge.
if ($RebuildRuntime -or -not (Test-Path $runtime)) {
    & pwsh -NoProfile -ExecutionPolicy Bypass -File "$root\scripts\build_ohos_runtime.ps1"
    if ($LASTEXITCODE) { throw 'build_ohos_runtime.ps1 failed' }
}
if ($RebuildNapi -or -not (Test-Path $napi)) {
    & pwsh -NoProfile -ExecutionPolicy Bypass -File "$root\scripts\build_ohos_napi.ps1" -Force
    if ($LASTEXITCODE) { throw 'build_ohos_napi.ps1 failed' }
}
$sdl = "$repo\prepared\botwrecomp\sdl-ohos\lib\libSDL3.so"
$shaderc = "$repo\prepared\botwrecomp\ohos-deps\lib\libshaderc_shared.so"
$libcxx = "$DevEcoRoot\sdk\default\openharmony\native\llvm\lib\aarch64-linux-ohos\libc++_shared.so"
foreach ($f in $runtime, $napi, $gamelib, $gamelibId, $sdl, $shaderc, $libcxx) {
    if (-not (Test-Path $f)) { throw "missing $f (build runtime/NAPI/gamelib first: scripts\build_gamelib_ohos.ps1 -Exefs <exefs dir>)" }
}

$libDir = "$root\entry\libs\arm64-v8a"
foreach ($stale in "$root\entry\build", "$root\entry\libs") { if (Test-Path $stale) { Remove-Item -Recurse -Force $stale } }
New-Item -ItemType Directory -Force $libDir | Out-Null
Copy-Item $sdl "$libDir\libSDL3.so" -Force
Copy-Item $shaderc "$libDir\libshaderc_shared.so.1" -Force
Copy-Item $libcxx "$libDir\libc++_shared.so" -Force
Copy-Item $runtime "$libDir\libmain.so" -Force
Copy-Item $napi "$libDir\libtotkrecomp.so" -Force
# Like botwrecomp's HAP: ship the locally generated game-code library (dlopen'd from the HAP's libs by the OHOS
# gamelib overlay); no raw exefs/romfs/saves are put in the package.
Copy-Item $gamelib "$libDir\totkgame.so" -Force
Copy-Item $gamelibId "$libDir\totkgame.so.id" -Force

$env:DEVECO_SDK_HOME = Join-Path $DevEcoRoot 'sdk'
$env:NODE_HOME = Join-Path $DevEcoRoot 'tools\node'
$env:JAVA_HOME = Join-Path $DevEcoRoot 'jbr'
$env:PATH = "$env:NODE_HOME;$(Join-Path $DevEcoRoot 'tools\ohpm\bin');$(Join-Path $DevEcoRoot 'jbr\bin');$env:PATH"

$out = "$root\artifacts\release\$Tag"
New-Item -ItemType Directory -Force $out | Out-Null
$log = "$out\build.log"
$fromPc = [bool]$env:TOTK_OHOS_BUNDLE
if (-not $Bundle) { $Bundle = $env:TOTK_OHOS_BUNDLE }
if (-not $Bundle) {
    $m = [regex]::Match((Get-Content -Raw -Encoding utf8 "$root\AppScope\app.json5"), '"bundleName"\s*:\s*"([^"]+)"')
    if ($m.Success) { $Bundle = $m.Groups[1].Value }
}
$pyExe = ''; $pyArgs = @()
if ($env:PYTHON) { $pyExe = $env:PYTHON }
elseif (Get-Command py -ErrorAction SilentlyContinue) { $pyExe = (Get-Command py).Source; $pyArgs = @('-3') }
else { $pyExe = 'python' }

# The backend keeps neutral placeholders. Like nx2h's own HAP build, use the player's cached game icon for this
# build only (AppScope app_icon.png + launcher game_icon.png), then restore the placeholders in the finally block.
$iconScript = "$root\scripts\hap_icon.py"
$iconStage = "$repo\prepared\totkrecomp\icon-stage"
& $pyExe @pyArgs $iconScript restore $root $iconStage 2>&1 | Tee-Object -FilePath $log -Append
$iconSource = $Icon
if (-not $iconSource) {
    foreach ($cand in @("$repo\work\icons\0100F2C0115B6000.jpg", "$repo\data\work\icons\0100F2C0115B6000.jpg",
                        "$repo\work\icons\0100F2C0115B6000.online.jpg", "$repo\data\work\icons\0100F2C0115B6000.online.jpg")) {
        if (Test-Path -LiteralPath $cand) { $iconSource = $cand; break }
    }
}
$iconPrepared = $false
if ($iconSource -and (Test-Path -LiteralPath $iconSource)) {
    & $pyExe @pyArgs $iconScript prepare $iconSource $root $iconStage 2>&1 | Tee-Object -FilePath $log -Append
    if ($LASTEXITCODE) { throw 'hap_icon.py prepare failed' }
    $iconPrepared = $true
} else {
    Add-Content -Path $log -Value 'HAP icon: no cached game icon found, keeping neutral placeholders'
    Write-Output 'HAP icon: no cached game icon found, keeping neutral placeholders'
}

if (-not $fromPc) {
    if (-not $Bundle) { throw 'no bundleName in AppScope/app.json5 (pass -Bundle)' }
    $signCode = "import sys; from pathlib import Path; sys.path.insert(0, r'$repo'); from nx2h import signing; print(signing.apply(Path(r'$root'), '$Bundle'))"
    & $pyExe @pyArgs -c $signCode 2>&1 | Tee-Object -FilePath $log
    if ($LASTEXITCODE) { throw 'signing.apply failed' }
    if (-not (Test-Path "$root\build-profile.json5")) { throw "signing.apply produced no build-profile.json5 for $Bundle" }
} else {
    Set-Content -Path $log -Value '' -Encoding utf8
}
try {
    $ErrorActionPreference = 'Continue'
    Push-Location $root
    & $node $ohpm install 2>&1 | Out-File -Append -Encoding utf8 $log
    $code = $LASTEXITCODE
    if ($code -eq 0) {
        & $node $hvigor --no-daemon assembleHap --mode module -p module=entry@default -p product=default 2>&1 | Out-File -Append -Encoding utf8 $log
        $code = $LASTEXITCODE
    }
    Pop-Location
    $ErrorActionPreference = 'Stop'
    if ($code -ne 0) { throw "the HAP build failed ($code), see $log" }
} finally {
    if (-not $fromPc) {
        & $pyExe @pyArgs -c "import sys; from pathlib import Path; sys.path.insert(0, r'$repo'); from nx2h import signing; signing.restore(Path(r'$root'))" 2>&1 | Out-File -Append -Encoding utf8 $log
    }
    if ($iconPrepared) {
        & $pyExe @pyArgs $iconScript restore $root $iconStage 2>&1 | Out-File -Append -Encoding utf8 $log
    }
}
$signed = "$root\entry\build\default\outputs\default\entry-default-signed.hap"
if (-not (Test-Path $signed)) { throw "no signed package at $signed" }
$hap = "$out\totkrecomp-harmonyos-$Tag-signed.hap"
Copy-Item $signed $hap -Force

# Audit every package entry: native libs (including the locally generated totkgame.so) + ArkTS/resources only;
# never raw exefs/romfs/fonts/saves or keys.
$allow = @('^module\.json$', '^pack\.info$', '^pkgContextInfo\.json$', '^resources\.index$', '^\.pages\.info$', '^ets/', '^resources/',
           '^libs/arm64-v8a/libtotkrecomp\.so$', '^libs/arm64-v8a/libmain\.so$', '^libs/arm64-v8a/libSDL3\.so$',
           '^libs/arm64-v8a/libshaderc_shared\.so\.1$', '^libs/arm64-v8a/libc\+\+_shared\.so$',
           '^libs/arm64-v8a/totkgame\.so$', '^libs/arm64-v8a/totkgame\.so\.id$')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path $hap).ProviderPath)
$lines = @(); $bad = @()
try {
    foreach ($e in $zip.Entries) {
        if (-not $e.FullName -or $e.FullName.EndsWith('/')) { continue }
        $ok = $false; foreach ($p in $allow) { if ($e.FullName -match $p) { $ok = $true; break } }
        if (-not $ok) { $bad += $e.FullName }
        $lines += ('{0,12} {1}' -f $e.Length, $e.FullName)
    }
} finally { $zip.Dispose() }
$lines | Set-Content -Encoding utf8 "$out\audit.txt"
if ($bad.Count) { throw ("package audit: unexpected entries: " + ($bad -join ', ')) }
"hap: $hap ($([math]::Round((Get-Item $hap).Length / 1MB, 2)) MB); audit passed, $($lines.Count) entries"