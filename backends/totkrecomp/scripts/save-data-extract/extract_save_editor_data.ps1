# One-shot offline pipeline: game package -> rawfile/save_editor_data.json.
# Must run under Windows PowerShell 5.1 (Add-Type); usage from that shell:
#   powershell -NoProfile -ExecutionPolicy Bypass -File extract_save_editor_data.ps1 `
#       -GameRoot "<你的 TOTK 1.4.3 游戏目录>"
# Optional: -OutJson <path> -WorkDir <dir> -Python <python.exe> -ZstdDll <libzstd.dll>
param(
    [Parameter(Mandatory = $true)][string]$GameRoot,
    [string]$OutJson = '',
    [string]$WorkDir = '',
    [string]$Python = 'python',
    [string]$ZstdDll = 'C:\Program Files\Git\mingw64\bin\libzstd.dll'
)
$ErrorActionPreference = 'Stop'
if (-not $OutJson) {
    $backend = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
    $OutJson = Join-Path $backend 'entry\src\main\resources\rawfile\save_editor_data.json'
}
if (-not $WorkDir) { $WorkDir = Join-Path $env:TEMP 'NX2H-totk-save-data' }
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

& (Join-Path $PSScriptRoot 'extract_to_work.ps1') -GameRoot $GameRoot -OutDir $WorkDir -ZstdDll $ZstdDll
$built = Join-Path $WorkDir 'save_editor_data.json'
& $Python (Join-Path $PSScriptRoot 'make_save_editor_data.py') $WorkDir $built
if ($LASTEXITCODE -ne 0) { throw "make_save_editor_data.py failed: $LASTEXITCODE" }
$outFull = [IO.Path]::GetFullPath($OutJson)
if ([IO.Path]::GetFullPath($built) -ne $outFull) { Copy-Item -LiteralPath $built -Destination $OutJson -Force }
$bytes = (Get-Item -LiteralPath $OutJson).Length
$sha = (Get-FileHash -LiteralPath $OutJson -Algorithm SHA256).Hash
"write $OutJson ($bytes bytes, SHA256 $sha)"
"intermediate files: $WorkDir"