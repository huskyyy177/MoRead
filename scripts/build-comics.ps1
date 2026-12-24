param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($BuildDir)
$src = Join-Path $root "7zip-src"
if (-not (Get-Command nmake.exe -ErrorAction SilentlyContinue)) {
    throw 'Run this script from the MSVC x64 developer environment.'
}
$source = Join-Path $src "CPP\7zip\Bundles\Format7zF"
if (-not (Test-Path -LiteralPath (Join-Path $source "makefile"))) {
    New-Item -ItemType Directory -Path $src -Force | Out-Null
    $archive = Join-Path $root "7z2606-src.tar.xz"
    & curl.exe -fsSL --max-time 180 -o $archive "https://github.com/ip7z/7zip/releases/download/26.06/7z2606-src.tar.xz"
    if ($LASTEXITCODE) { throw "7-Zip source download failed" }
    & tar.exe -xf $archive -C $src
    if ($LASTEXITCODE) { throw "Cannot prepare 7-Zip sources" }
}
Push-Location $source
try {
    & nmake.exe /NOLOGO /S PLATFORM=x64
    if ($LASTEXITCODE) { throw '7-Zip format module build failed.' }
    Copy-Item -LiteralPath 'x64\7z.dll' -Destination (Join-Path $root 'moread_comics.dll') -Force
} finally {
    Pop-Location
}
