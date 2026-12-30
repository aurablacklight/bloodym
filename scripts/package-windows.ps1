#Requires -Version 5.1
param(
    [string]$Version = "0.0.0"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Out = Join-Path $Root "out"
$Stage = Join-Path $Out "win-stage"
$Zip = Join-Path $Out "Bloodym-windows-x64.zip"

& (Join-Path $PSScriptRoot "build-windows.ps1") -Version $Version

Remove-Item -Recurse -Force $Stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $Stage "assets") | Out-Null

$files = @(
    "bloodym.exe",
    "bloodym-gui.exe",
    "bloodym-unlock.exe",
    "bloodym-update.exe",
    "bloodym-signin.exe",
    "WebView2Loader.dll",
    "version"
)
foreach ($f in $files) {
    $src = Join-Path $Out $f
    if (Test-Path $src) { Copy-Item $src $Stage -Force }
}
Copy-Item (Join-Path $Out "avformat-*.dll"), (Join-Path $Out "avcodec-*.dll"), (Join-Path $Out "avutil-*.dll"), (Join-Path $Out "swresample-*.dll") $Stage -Force
Copy-Item -Recurse -Force (Join-Path $Root "assets\fonts"), (Join-Path $Root "assets\solver"), (Join-Path $Root "assets\licenses") (Join-Path $Stage "assets")
Copy-Item (Join-Path $Root "LICENSE"), (Join-Path $Root "THIRD-PARTY.md") $Stage -Force
$ffLic = Join-Path $Out "ffmpeg\LICENSE.txt"
if (Test-Path $ffLic) { Copy-Item $ffLic (Join-Path $Stage "FFmpeg-LGPL.txt") -Force }

Remove-Item -Force $Zip -ErrorAction SilentlyContinue
Compress-Archive -Path (Join-Path $Stage "*") -DestinationPath $Zip -CompressionLevel Optimal
$hash = (Get-FileHash -Path $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -Path "$Zip.sha256" -Value "$hash  Bloodym-windows-x64.zip" -Encoding ASCII
Write-Output "$Zip ($hash)"
