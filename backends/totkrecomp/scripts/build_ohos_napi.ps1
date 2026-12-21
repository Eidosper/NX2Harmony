# Build libtotkrecomp.so (the ArkTS <-> totkrecomp NAPI bridge) with the DevEco Studio OHOS SDK clang.
# Output: work/totkrecomp-ohos/libtotkrecomp.so (never inside backends/totkrecomp).
#
# Usage: pwsh -File build_ohos_napi.ps1 [-Force]
param([switch]$Force)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$repo = (Resolve-Path "$here\..\..\..").Path
$backend = (Resolve-Path "$here\..").Path
$work = "$repo\work\totkrecomp-ohos"
$src = "$backend\entry\src\main\cpp\totk_napi.cpp"
$outSo = "$work\libtotkrecomp.so"
$obj = "$work\obj\ohos_napi\totk_napi.o"
$rsp = "$work\obj\ohos_napi\link.rsp"
$sdl = "$repo\prepared\botwrecomp\sdl-ohos"

$deveco = if ($env:TOTK_DEVECO) { $env:TOTK_DEVECO } else { 'C:\Program Files\Huawei\DevEco Studio' }
$sdk = if ($env:TOTK_OHOS_SDK) { $env:TOTK_OHOS_SDK } else { Join-Path $deveco 'sdk\default\openharmony\native' }
$clang = Join-Path $sdk 'llvm\bin\clang.exe'
$sysroot = Join-Path $sdk 'sysroot'
$ndkLib = Join-Path $sysroot 'usr\lib\aarch64-linux-ohos'
$readelf = Join-Path $sdk 'llvm\bin\llvm-readelf.exe'
foreach ($t in $clang, $sysroot, $ndkLib) { if (-not (Test-Path $t)) { throw "missing $t (set TOTK_DEVECO to your DevEco Studio folder)" } }
foreach ($t in "$sdl\include\SDL3", "$sdl\lib\libSDL3.so") { if (-not (Test-Path $t)) { throw "missing shared SDL3 OHOS dependency: $t" } }
if (-not (Test-Path $src)) { throw "missing $src" }
# totk_napi.cpp pulls in save_editor_core.h / save_inventory.h / save_durability.inc, so the up-to-date check
# must include every local header/inc in the cpp directory, not just the .cpp timestamp.
$srcDir = Split-Path $src -Parent
$deps = @(Get-ChildItem -LiteralPath $srcDir -File | Where-Object { $_.Extension -in '.h', '.hpp', '.inc' })
$newestDep = ($deps + @(Get-Item -LiteralPath $src) | Measure-Object -Property LastWriteTime -Maximum).Maximum
if (-not $Force -and (Test-Path $outSo) -and ((Get-Item $outSo).LastWriteTime -ge $newestDep)) {
    "up to date $outSo"
    exit 0
}
New-Item -ItemType Directory -Force (Split-Path $obj), $work | Out-Null
$sdlLibPosix = (Join-Path $sdl 'lib') -replace '\\', '/'
$ndkLibPosix = $ndkLib -replace '\\', '/'
$objPosix = $obj -replace '\\', '/'

& $clang '--target=aarch64-linux-ohos' "--sysroot=$sysroot" -O2 -g -fPIC -std=c++17 `
    '-Wno-unused-function' '-Wno-deprecated-declarations' `
    "-ffile-prefix-map=$(($repo -replace '\\', '/'))/=nx2h/" `
    "-I$sdl\include" -c $src -o $obj
if ($LASTEXITCODE) { throw 'compile totk_napi.cpp failed' }

# A response file is used for linking: the NDK path contains spaces, and the OHOS clang driver on Windows splits
# -l:libace_napi.z.so passed inline. Quoted response-file entries keep the system NAPI stub library intact.
@(
    "`"$objPosix`"",
    "-L`"$sdlLibPosix`"",
    '-lSDL3',
    "-L`"$ndkLibPosix`"",
    '-l:libace_napi.z.so',
    '-lhilog_ndk.z',
    '-lc++', '-lc++abi', '-ldl', '-lm'
) | Set-Content -LiteralPath $rsp -Encoding ascii

& $clang '--target=aarch64-linux-ohos' "--sysroot=$sysroot" -shared `
    '-Wl,-soname,libtotkrecomp.so' '-Wl,-z,nostart-stop-gc' '-Wl,--no-undefined' "@$rsp" -o $outSo
if ($LASTEXITCODE) { throw 'link libtotkrecomp.so failed' }
& $readelf -d $outSo | Select-String 'NEEDED|SONAME' | ForEach-Object { $_.Line.Trim() }
"built $outSo ($((Get-Item $outSo).Length) bytes)"