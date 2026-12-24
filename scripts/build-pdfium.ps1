# Optional PDF object editor and interactive form engine for Windows x64.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))
$ErrorActionPreference = "Stop"
$target = [IO.Path]::GetFullPath((Join-Path $BuildDir "pdfium"))
if (Test-Path -LiteralPath "$target\bin\pdfium.dll") { return }
New-Item -ItemType Directory -Path $target -Force | Out-Null
$ProgressPreference = "SilentlyContinue"
$source = "https://github.com/bblanchon/pdfium-binaries/releases/download/chromium/8230/pdfium-v8-win-x64.tgz"
Invoke-WebRequest -Uri $source -OutFile "$target\pdfium.tgz" -TimeoutSec 300
tar -xzf "$target\pdfium.tgz" -C $target
if ($LASTEXITCODE -or -not (Test-Path -LiteralPath "$target\lib\pdfium.dll.lib")) { throw "PDFium SDK installation failed." }
