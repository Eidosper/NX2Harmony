# Build libmain.so for HarmonyOS with the DevEco Studio OHOS SDK clang (aarch64-linux-ohos, musl).
# Output stays in work/totkrecomp-ohos/ (never inside backends/totkrecomp).
#
# Usage: pwsh -File build_ohos_runtime.ps1 [-NoStage] [-Jobs N] [-DebugBuild]
#   -NoStage     skip stage_ohos_runtime.py (default: stage first, so overlay edits are picked up)
#   -DebugBuild  -O0 -g (default: -O2 -g like upstream Android CMakeLists)
param([switch]$NoStage, [int]$Jobs = 0, [switch]$DebugBuild)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$repo = (Resolve-Path "$here\..\..\..").Path
$backend = (Resolve-Path "$here\..").Path
$upstream = "$backend\upstream"
$work = "$repo\work\totkrecomp-ohos"
$stage = "$work\src"
$obj = "$work\obj"
$gen = "$work\gen"
$deps = "$repo\prepared\botwrecomp\ohos-deps"
$sdl = "$repo\prepared\botwrecomp\sdl-ohos"
$vpx = "$repo\backends\prebuilt-ohos\native-vpx\ohos"
$opus = "$repo\backends\prebuilt-ohos\native-opus"

$deveco = if ($env:TOTK_DEVECO) { $env:TOTK_DEVECO } else { 'C:\Program Files\Huawei\DevEco Studio' }
$sdk = if ($env:TOTK_OHOS_SDK) { $env:TOTK_OHOS_SDK } else { Join-Path $deveco 'sdk\default\openharmony\native' }
$clang = Join-Path $sdk 'llvm\bin\clang.exe'
$sysroot = Join-Path $sdk 'sysroot'
$readelf = Join-Path $sdk 'llvm\bin\llvm-readelf.exe'
foreach ($t in $clang, $sysroot) { if (-not (Test-Path $t)) { throw "missing $t (set TOTK_DEVECO to your DevEco Studio folder)" } }
foreach ($t in "$sdl\include", "$sdl\lib", "$deps\include", "$deps\volk", "$deps\lib", "$vpx\include", "$vpx\lib\libvpx.a", "$opus\source\opus-1.6.1\include\opus.h", "$opus\build-ohos\opus\libopus.a") { if (-not (Test-Path $t)) { throw "missing shared OHOS dependency: $t" } }
if ($Jobs -le 0) { $Jobs = [Math]::Min(14, [Environment]::ProcessorCount) }

if (-not $NoStage) {
    $py = if ($env:PYTHON) { $env:PYTHON } else { 'python' }
    & $py "$here\stage_ohos_runtime.py"
    if ($LASTEXITCODE) { throw 'stage_ohos_runtime.py failed' }
}

# --- generated inputs ---
New-Item -ItemType Directory -Force "$gen\inc", "$gen\mw" | Out-Null

# smaa_hlsl.inc: the SMAA.hlsl shader as a C string (same conversion as upstream app/build.gradle.kts)
$smaaSrc = "$upstream\third_party\smaa\SMAA.hlsl"
$smaaOut = "$gen\inc\smaa_hlsl.inc"
$bytes = [IO.File]::ReadAllBytes($smaaSrc) | Where-Object { $_ -ne 0x0D } | ForEach-Object { if ($_ -gt 0x7F) { [byte][char]'?' } else { [byte]$_ } }
$smaaText = [Text.Encoding]::ASCII.GetString([byte[]]$bytes)
$lines = $smaaText -split "`n"
if ($lines.Count -gt 0 -and $lines[-1] -eq '') { $lines = $lines[0..($lines.Count - 2)] }
$sb = New-Object System.Text.StringBuilder
foreach ($line in $lines) {
    $esc = $line.Replace('\', '\\').Replace('"', '\"')
    [void]$sb.Append('"' + $esc + '\n"' + "`n")
}
$smaaInc = $sb.ToString()
if (-not (Test-Path $smaaOut) -or ((Get-Content -Raw $smaaOut) -ne $smaaInc)) { Set-Content -LiteralPath $smaaOut -Value $smaaInc -Encoding ascii -NoNewline }

# MW_TRANSLATOR_ID (upstream mw_translator_id.cmake)
$mwParts = ''
$sha = [Security.Cryptography.SHA256]::Create()
foreach ($f in @('runtime/nvn/maxwell/translate.c', 'runtime/nvn/maxwell/shader.h', 'runtime/nvn/vulkan/shader_meta_cache.h',
                 'runtime/nvn/vulkan/shader_cache.h', 'runtime/nvn/vulkan/shaders.c')) {
    $p = Join-Path $upstream $f
    if (Test-Path $p) {
        $h = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($p))).Replace('-', '').ToLower()
        $mwParts += "$f`:$h`n"
    } else {
        $mwParts += "$f`:missing`n"
    }
}
$mwHash = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($mwParts))).Replace('-', '').ToLower()).Substring(0, 16)
$mwHeader = "#define MW_TRANSLATOR_ID `"$mwHash`"`n"
$mwOut = "$gen\mw\mw_translator_id.h"
if (-not (Test-Path $mwOut) -or ((Get-Content -Raw $mwOut) -ne $mwHeader)) { Set-Content -LiteralPath $mwOut -Value $mwHeader -Encoding ascii -NoNewline }
"MW_TRANSLATOR_ID=$mwHash"

# --- GAMELIB_ID, computed exactly as upstream android/gamelib_id.cmake ---
$idSrcs = 'tools/gen.py', 'tools/lifter.py', 'tools/analyze.py', 'tools/nso.py', 'tools/passes.py', 'tools/patches.py',
    'tools/simd_c.py', 'tools/gamelib_entry.c', 'runtime/hle/hle_symbols.txt', 'runtime/cpu.h', 'runtime/simd.h',
    'runtime/simd_fp.h', 'runtime/gamelib.h'
$idText = New-Object System.Collections.Generic.List[byte]
foreach ($f in $idSrcs) {
    $p = Join-Path $upstream $f
    if (-not (Test-Path $p)) { throw "missing $p (GAMELIB_ID inputs)" }
    $idText.AddRange([IO.File]::ReadAllBytes($p))
}
$flagsForId = '-O2;-fno-strict-aliasing;-Wno-return-type;-Wno-unused-label;-fvisibility=hidden;-fPIC'
$idText.AddRange([Text.Encoding]::UTF8.GetBytes("$flagsForId --simd asm --dyn-base"))
$gamelibId = ([BitConverter]::ToString($sha.ComputeHash($idText.ToArray())).Replace('-', '').ToLower()).Substring(0, 16)
"GAMELIB_ID=$gamelibId"

# Forced include for the P0 build: errno.h (ETIMEDOUT etc. in non-Android branches of exec.c), the
# renderer_present_count prototype (declared only in Android-guarded code upstream; device.c defines both ways),
# and GAMELIB_ID (a header avoids PowerShell 5.1 dropping the quotes of -DGAMELIB_ID="...").
$forceOut = "$gen\inc\ohos_force.h"
$forceHeader = @'
#pragma once
#include <errno.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint64_t renderer_present_count(void);
#ifdef __cplusplus
}
#endif
'@ + "`n#define GAMELIB_ID `"" + $gamelibId + "`"`n"
if (-not (Test-Path $forceOut) -or ((Get-Content -Raw $forceOut) -ne $forceHeader)) { Set-Content -LiteralPath $forceOut -Value $forceHeader -Encoding ascii -NoNewline }

# --- source lists (upstream android/CMakeLists.txt, without UI/ImGui/Android driver/FFmpeg/LSFG) ---
$c = @()
$c += Get-ChildItem "$stage\runtime" -Filter *.c
$c += Get-ChildItem "$stage\runtime\hle" -Filter *.c  # movie.c now uses movie_webm + movie_ohdec (OHOS VP9 / libvpx)
$c += Get-ChildItem "$stage\runtime\services" -Filter *.c
$c += Get-ChildItem "$stage\runtime\nvn" -Filter *.c
$c += Get-ChildItem "$stage\runtime\nvn\maxwell" -Filter *.c
$c += Get-ChildItem "$stage\runtime\nvn\vulkan" -Filter *.c | Where-Object { $_.Name -notin @('android_driver.c') }
$c += Get-Item "$stage\runtime\platform\openharmony.c"
$c += Get-Item "$stage\runtime\platform\ohos_opengtx.c"
$c += Get-Item "$stage\third_party\zstd\zstddeclib.c"
$c += Get-Item "$stage\android\common\guest_window.c"
$cxx = @()
$cxx += Get-ChildItem "$stage\runtime\nvn\vulkan" -Filter *.cpp | Where-Object { $_.Name -ne 'imgui_glue.cpp' }
$cxx += Get-Item "$stage\runtime\ui\ohos_ui_shims.cpp"
$asm = @(Get-Item "$stage\runtime\native_gate.S")

$incdirs = @("-I$stage\compat", "-I$stage\runtime", "-I$stage\runtime\nvn", "-I$stage\runtime\nvn\vulkan", "-I$stage\android\common",
    "-I$stage\runtime\ui", "-I$sdl\include", "-I$deps\include", "-I$deps\volk",
    "-I$stage\third_party\smaa\Textures", "-I$stage\third_party\zstd", "-I$gen\inc", "-I$gen\mw", "-I$vpx\include",
    "-I$opus\source\opus-1.6.1\include")
$forceInc = @("-include$gen\inc\ohos_force.h")
$defs = @('-D_GNU_SOURCE', '-DVK_NO_PROTOTYPES', '-DVMA_STATIC_VULKAN_FUNCTIONS=0', '-DVMA_DYNAMIC_VULKAN_FUNCTIONS=1',
    '-DLARECOMP_NO_FFMPEG')
$opt = if ($DebugBuild) { @('-O0', '-g') } else { @('-O3', '-g') }
$common = @('--target=aarch64-linux-ohos', "--sysroot=$sysroot") + $opt + @('-fPIC', '-fno-strict-aliasing', '-fno-omit-frame-pointer',
    '-Wno-unused-function', '-Wno-format', '-Wno-int-conversion', '-Wno-incompatible-function-pointer-types',
    '-Wno-implicit-function-declaration', '-Wno-pointer-sign', '-Wno-deprecated-declarations', ('-ffile-prefix-map=' + ($repo -replace '\\', '/') + '/=nx2h/'))

# --- incremental compile: skip .o newer than its source, or when the flags stamp changed ---
New-Item -ItemType Directory -Force $obj | Out-Null
$stampFile = "$obj\flags.txt"
$stamp = ($common + $defs) -join "`n"
if ((Test-Path $stampFile) -and ((Get-Content -Raw $stampFile) -ne $stamp)) {
    Get-ChildItem $obj -Filter *.o | Remove-Item -Force
}
Set-Content -LiteralPath $stampFile -Value $stamp -Encoding utf8

$todo = @()
foreach ($f in $c) {
    $o = "$obj\$($f.Directory.Name)_$($f.BaseName).o"
    if ((Test-Path $o) -and ((Get-Item $o).LastWriteTime -ge $f.LastWriteTime)) { continue }
    $todo += [pscustomobject]@{ Src = $f.FullName; Obj = $o; Kind = 'c'; Name = $f.Name }
}
foreach ($f in $cxx) {
    $o = "$obj\cxx_$($f.Directory.Name)_$($f.BaseName).o"
    if ((Test-Path $o) -and ((Get-Item $o).LastWriteTime -ge $f.LastWriteTime)) { continue }
    $todo += [pscustomobject]@{ Src = $f.FullName; Obj = $o; Kind = 'cxx'; Name = $f.Name }
}
foreach ($f in $asm) {
    $o = "$obj\asm_$($f.BaseName).o"
    if ((Test-Path $o) -and ((Get-Item $o).LastWriteTime -ge $f.LastWriteTime)) { continue }
    $todo += [pscustomobject]@{ Src = $f.FullName; Obj = $o; Kind = 'asm'; Name = $f.Name }
}
"compiling $($todo.Count) of $($c.Count + $cxx.Count + $asm.Count) sources (jobs=$Jobs, $(if ($DebugBuild) { 'debug -O0' } else { 'release -O3' }))"
$failed = @()
if ($todo.Count) {
    if ($PSVersionTable.PSVersion.Major -ge 7) {
        $results = $todo | ForEach-Object -Parallel {
            $j = $_
            $clang = $using:clang
            $common = $using:common
            $incdirs = $using:incdirs
            $defs = $using:defs
            $forceInc = $using:forceInc
            if ($j.Kind -eq 'cxx') { $err = & $clang @common @incdirs @defs @forceInc -x c++ -std=c++17 -c $j.Src -o $j.Obj 2>&1 }
            elseif ($j.Kind -eq 'asm') { $err = & $clang @common @incdirs @defs -c $j.Src -o $j.Obj 2>&1 }
            else { $err = & $clang @common @incdirs @defs @forceInc -c $j.Src -o $j.Obj 2>&1 }
            [pscustomobject]@{ Kind = $j.Kind; Name = $j.Name; Src = $j.Src; Obj = $j.Obj; Ok = ($LASTEXITCODE -eq 0); Err = @($err | Select-Object -First 8 | ForEach-Object { "$_" }) }
        } -ThrottleLimit $Jobs
    } else {
        # Windows PowerShell 5.1 has no ForEach-Object -Parallel: compile one by one (incremental builds only touch changed files).
        # EAP Continue lets clang's stderr be captured in $err instead of aborting the script on the first warning.
        $eap = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $results = foreach ($j in $todo) {
                if ($j.Kind -eq 'cxx') { $err = & $clang @common @incdirs @defs @forceInc -x c++ -std=c++17 -c $j.Src -o $j.Obj 2>&1 }
                elseif ($j.Kind -eq 'asm') { $err = & $clang @common @incdirs @defs -c $j.Src -o $j.Obj 2>&1 }
                else { $err = & $clang @common @incdirs @defs @forceInc -c $j.Src -o $j.Obj 2>&1 }
                [pscustomobject]@{ Kind = $j.Kind; Name = $j.Name; Src = $j.Src; Obj = $j.Obj; Ok = ($LASTEXITCODE -eq 0); Err = @($err | Select-Object -First 8 | ForEach-Object { "$_" }) }
            }
        } finally {
            $ErrorActionPreference = $eap
        }
    }
    $failed = @($results | Where-Object { -not $_.Ok })
} else {
    "nothing to recompile"
}
if ($failed.Count) {
    $failed | Sort-Object Name | ForEach-Object { "FAILED $($_.Name): $($_.Err -join ' | ')" }
    $failed | Sort-Object Name | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$work\build-failures.json" -Encoding utf8
    throw "$($failed.Count) source(s) failed to compile (details: $work\build-failures.json)"
}

# --- volk (Vulkan loader from libvulkan.so) ---
$extra = "$obj\extra"
New-Item -ItemType Directory -Force $extra | Out-Null
$volk = "$extra\volk.o"
if (-not (Test-Path $volk) -or ((Get-Item $volk).LastWriteTime -lt (Get-Item "$deps\volk\volk.c").LastWriteTime)) {
    & $clang @common @incdirs @defs -c "$deps\volk\volk.c" -o $volk
    if ($LASTEXITCODE) { throw 'volk.c compile failed' }
}

# --- link ---
$objs = @()
foreach ($f in $c) { $objs += "$obj\$($f.Directory.Name)_$($f.BaseName).o" }
foreach ($f in $cxx) { $objs += "$obj\cxx_$($f.Directory.Name)_$($f.BaseName).o" }
foreach ($f in $asm) { $objs += "$obj\asm_$($f.BaseName).o" }
$objs += $volk
$rsp = "$work\link.rsp"
$objs | ForEach-Object { '"' + ($_ -replace '\\', '/') + '"' } | Set-Content -LiteralPath $rsp -Encoding ascii
$libs = @(('-L' + ($sdl -replace '\\', '/') + '/lib'), '-lSDL3',
    ('-L' + ($deps -replace '\\', '/') + '/lib'), '-lshaderc_shared',
    (($vpx -replace '\\', '/') + '/lib/libvpx.a'),
    (($opus -replace '\\', '/') + '/build-ohos/opus/libopus.a'),
    '-lnative_media_vdec', '-lnative_media_codecbase', '-lnative_media_core',
    '-lhilog_ndk.z', '-lnative_window', '-lc++', '-lc++abi', '-ldl', '-lm')
$outSo = "$work\libmain.so"
& $clang --target=aarch64-linux-ohos "--sysroot=$sysroot" -shared -fuse-ld=lld '-Wl,-soname,libmain.so' `
    '-Wl,-z,nostart-stop-gc' '-Wl,--no-undefined' "@$($rsp -replace '\\', '/')" @libs -o $outSo
if ($LASTEXITCODE) { throw 'link libmain.so failed' }
& $readelf -d $outSo | Select-String 'NEEDED|SONAME' | ForEach-Object { $_.Line.Trim() }
"built $outSo ($((Get-Item $outSo).Length) bytes, $(($c.Count + $cxx.Count + $asm.Count + 1)) objects)"