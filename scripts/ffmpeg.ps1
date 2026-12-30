#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Prefix = Join-Path $Root "out\ffmpeg"
$Url = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n9.1-latest-win64-lgpl-shared-9.1.zip"
$ExpectedSha256 = $env:BLOODYM_FFMPEG_SHA256

if (Test-Path (Join-Path $Prefix "include\libavformat\avformat.h")) {
    Write-Output "out/ffmpeg already prepared"
    exit 0
}

$Work = Join-Path ([System.IO.Path]::GetTempPath()) ("bloodym-ffmpeg-" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $Work | Out-Null
try {
    $Zip = Join-Path $Work "ffmpeg.zip"
    Invoke-WebRequest -Uri $Url -OutFile $Zip -UseBasicParsing
    $Actual = (Get-FileHash -Path $Zip -Algorithm SHA256).Hash
    if ($ExpectedSha256 -and ($Actual -ne $ExpectedSha256.ToUpperInvariant())) {
        throw "FFmpeg SHA-256 mismatch: expected $ExpectedSha256, got $Actual"
    }
    $Extract = Join-Path $Work "ext"
    Expand-Archive -Path $Zip -DestinationPath $Extract -Force
    $Inner = Get-ChildItem -Path $Extract -Directory | Select-Object -First 1
    if (-not $Inner) { throw "Unexpected FFmpeg archive layout" }
    New-Item -ItemType Directory -Force $Prefix | Out-Null
    Copy-Item -Recurse -Force (Join-Path $Inner.FullName "*") $Prefix
    Write-Output "out/ffmpeg ready (LGPL 9.1 shared, SHA256=$Actual)"
} finally {
    Remove-Item -Recurse -Force $Work -ErrorAction SilentlyContinue
}
