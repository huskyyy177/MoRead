# Prepare a single Windows ONNX Runtime with both CPU and DirectML providers.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))
$ErrorActionPreference = "Stop"
$base = [IO.Path]::GetFullPath($BuildDir)
$folder = Join-Path $base 'ocr\dml'
New-Item -ItemType Directory -Path $folder -Force | Out-Null
function Install-OcrRuntimeParts([string]$Id, [string]$Version, [string]$LocalName, [hashtable]$Parts) {
    $package = Join-Path $base $LocalName
    if (-not (Test-Path -LiteralPath $package -PathType Leaf)) {
        & curl.exe -fsSL --max-time 600 --retry 2 -o "$package.partial" "https://api.nuget.org/v3-flatcontainer/$Id/$Version/$Id.$Version.nupkg"
        if ($LASTEXITCODE) { throw "Could not download $Id" }
        Move-Item -LiteralPath "$package.partial" -Destination $package -Force
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    try {
        foreach ($key in $Parts.Keys) {
            $dest = Join-Path $folder $Parts[$key]
            if (Test-Path -LiteralPath $dest -PathType Leaf) { continue }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry($key), $dest)
        }
    } finally { $zip.Dispose() }
}
Install-OcrRuntimeParts 'microsoft.ml.onnxruntime.directml' '1.23.0' 'ort-dml.nupkg' @{
    'runtimes/win-x64/native/onnxruntime.dll' = 'onnxruntime.dll'
    'runtimes/win-x64/native/onnxruntime_providers_shared.dll' = 'onnxruntime_providers_shared.dll'
    'LICENSE' = 'LICENSE'
    'ThirdPartyNotices.txt' = 'ThirdPartyNotices.txt'
}
Install-OcrRuntimeParts 'microsoft.ai.directml' '1.15.4' 'directml.nupkg' @{
    'bin/x64-win/DirectML.dll' = 'DirectML.dll'
    'LICENSE.txt' = 'DirectML-LICENSE.txt'
    'ThirdPartyNotices.txt' = 'DirectML-ThirdPartyNotices.txt'
}
