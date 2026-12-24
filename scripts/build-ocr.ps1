# Microsoft CPU runtime and mobile PaddleOCR models exported by RapidAI.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))
$ErrorActionPreference = "Stop"
$base = [IO.Path]::GetFullPath($BuildDir)
$models = Join-Path $base 'ocr'
$sdkName = 'onnxruntime-win-x64-1.23.2'
New-Item -ItemType Directory -Path $models -Force | Out-Null
function Get-OcrDependency([string]$Source, [string]$Dest) {
    if (Test-Path -LiteralPath $Dest -PathType Leaf) { return }
    & curl.exe -fsSL --retry 2 --max-time 300 -o "$Dest.partial" $Source
    if ($LASTEXITCODE -or (Get-Item -LiteralPath "$Dest.partial").Length -lt 10000) { throw "Could not download $Source" }
    Move-Item -LiteralPath "$Dest.partial" -Destination $Dest -Force
}
if (-not (Test-Path -LiteralPath "$base\$sdkName\lib\onnxruntime.dll")) {
    Get-OcrDependency "https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/$sdkName.zip" "$base\$sdkName.zip"
    Expand-Archive -LiteralPath "$base\$sdkName.zip" -DestinationPath $base -Force
}
foreach ($part in @("det","rec")) {
    $filename = "ch_PP-OCRv5_" + $part + "_mobile.onnx"
    Get-OcrDependency "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/$part/$filename" "$models\$part.onnx"
}
Get-OcrDependency "https://raw.githubusercontent.com/PaddlePaddle/PaddleOCR/release/3.3/ppocr/utils/dict/ppocrv5_dict.txt" "$models\ppocrv5_dict.txt"
Get-OcrDependency "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/rec/en_PP-OCRv5_rec_mobile.onnx" "$models\en_rec.onnx"
Get-ChildItem -LiteralPath $models -File | Select-Object Name, Length
