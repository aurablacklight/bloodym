#Requires -Version 5.1
param(
    [switch]$SkipSignIn,
    [string]$Version = "0.0.0"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Out = Join-Path $Root "out"
$Ffmpeg = Join-Path $Out "ffmpeg"
$QuickJs = Join-Path $Out "quickjs"
$QuickJsUrl = "https://github.com/quickjs-ng/quickjs/releases/download/v0.19.0/quickjs-amalgam.zip"
$QuickJsSha256 = "755A7A2F1C432402E31D7B7E903BE09CE30D73A3BE6ED4C9F219E1C0621946C7"

function Find-MsvcAndSdk {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -property installationPath } else { "" }
    if (-not $vs) { throw "Visual Studio 2022 Build Tools not found" }
    $msvcRoot = Join-Path $vs "VC\Tools\MSVC"
    $msvc = Get-ChildItem $msvcRoot -Directory | Sort-Object Name -Descending | Select-Object -First 1
    if (-not $msvc) { throw "MSVC toolset not found under $msvcRoot" }
    $sdkRoot = "${env:ProgramFiles(x86)}\Windows Kits\10"
    $sdkVer = Get-ChildItem (Join-Path $sdkRoot "Include") -Directory | Sort-Object Name -Descending | Select-Object -First 1
    if (-not $sdkVer) { throw "Windows 10/11 SDK not found" }
    return @{ Msvc = $msvc.FullName; Sdk = $sdkRoot; Ver = $sdkVer.Name }
}

function Ensure-QuickJs {
    if (Test-Path (Join-Path $QuickJs "quickjs.h")) { return }
    $work = Join-Path ([System.IO.Path]::GetTempPath()) ("bloodym-qjs-" + [System.Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force $work | Out-Null
    try {
        $zip = Join-Path $work "quickjs-amalgam.zip"
        Invoke-WebRequest -Uri $QuickJsUrl -OutFile $zip -UseBasicParsing
        $actual = (Get-FileHash -Path $zip -Algorithm SHA256).Hash
        if ($actual -ne $QuickJsSha256) {
            throw "QuickJS-NG SHA-256 mismatch: expected $QuickJsSha256, got $actual"
        }
        New-Item -ItemType Directory -Force $QuickJs | Out-Null
        Expand-Archive -Path $zip -DestinationPath $QuickJs -Force
    } finally {
        Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    }
}

& (Join-Path $PSScriptRoot "ffmpeg.ps1")
Ensure-QuickJs

$envInfo = Find-MsvcAndSdk
$bloodBin = Join-Path $env:LOCALAPPDATA "Programs\Blood\bin"
$llvmBin = Join-Path $env:LOCALAPPDATA "Programs\LLVM\bin"
$extraPath = @($bloodBin, $llvmBin, (Join-Path $Ffmpeg "bin")) | Where-Object { Test-Path $_ }
if ($extraPath.Count -gt 0) { $env:PATH = ($extraPath -join ";") + ";" + $env:PATH }

$env:INCLUDE = @(
    (Join-Path $Ffmpeg "include"),
    (Join-Path $envInfo.Msvc "include"),
    (Join-Path $envInfo.Sdk "Include\$($envInfo.Ver)\ucrt"),
    (Join-Path $envInfo.Sdk "Include\$($envInfo.Ver)\um"),
    (Join-Path $envInfo.Sdk "Include\$($envInfo.Ver)\shared"),
    (Join-Path $envInfo.Sdk "Include\$($envInfo.Ver)\winrt")
) -join ";"

$env:LIB = @(
    (Join-Path $Ffmpeg "lib"),
    (Join-Path $envInfo.Msvc "lib\x64"),
    (Join-Path $envInfo.Sdk "Lib\$($envInfo.Ver)\ucrt\x64"),
    (Join-Path $envInfo.Sdk "Lib\$($envInfo.Ver)\um\x64")
) -join ";"

Push-Location $Root
try {
    New-Item -ItemType Directory -Force $Out | Out-Null
    blood build bloodym.main --opt 3 -o out/bloodym.exe
    if ($LASTEXITCODE -ne 0) { throw "blood build bloodym.main failed" }
    blood build gui.main --opt 3 -o out/bloodym-gui.exe
    if ($LASTEXITCODE -ne 0) { throw "blood build gui.main failed" }

    clang -O2 -D_CRT_SECURE_NO_WARNINGS -Iout/quickjs windows/unlock.c out/quickjs/quickjs-amalgam.c -o out/bloodym-unlock.exe
    if ($LASTEXITCODE -ne 0) { throw "clang windows/unlock.c failed" }
    clang -O2 -Wall -Wextra -D_CRT_SECURE_NO_WARNINGS windows/update.c -lwinhttp -lshell32 -o out/bloodym-update.exe
    if ($LASTEXITCODE -ne 0) { throw "clang windows/update.c failed" }

    if (-not $SkipSignIn -and (Get-Command dotnet -ErrorAction SilentlyContinue)) {
        dotnet publish windows/signin/bloodym-signin.csproj -c Release -r win-x64 -o out/signin-pub
        if ($LASTEXITCODE -ne 0) { throw "dotnet publish bloodym-signin failed" }
        Copy-Item "out\signin-pub\bloodym-signin.exe" $Out -Force
        $wv2 = Get-ChildItem "out\signin-pub" -Recurse -Filter "WebView2Loader.dll" | Select-Object -First 1
        if ($wv2) { Copy-Item $wv2.FullName $Out -Force }
    }

    Copy-Item "out\ffmpeg\bin\avformat-*.dll", "out\ffmpeg\bin\avcodec-*.dll", "out\ffmpeg\bin\avutil-*.dll", "out\ffmpeg\bin\swresample-*.dll" $Out -Force
    Set-Content -Path (Join-Path $Out "version") -Value $Version -NoNewline -Encoding ASCII
    Write-Output "Built Windows binaries in $Out"
} finally {
    Pop-Location
}
