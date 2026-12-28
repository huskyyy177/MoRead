# Optional local structure, orientation and formula models for the Windows OCR runtime.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))
$ErrorActionPreference = "Stop"
$base = [IO.Path]::GetFullPath($BuildDir)
$models = Join-Path $base 'ocr\structure'
New-Item -ItemType Directory -Path $models -Force | Out-Null
function Get-StructureModel([string]$Repository, [string]$File, [string]$Name) {
    $dest = Join-Path $models $Name
    if (Test-Path -LiteralPath $dest -PathType Leaf) { return }
    $source = "https://huggingface.co/$Repository/resolve/main/$File"
    & curl.exe -fsSL --retry 2 --max-time 900 --output "$dest.partial" $source
    if ($LASTEXITCODE -or (Get-Item -LiteralPath "$dest.partial").Length -lt 1024) { throw "Could not download $Name" }
    Move-Item -LiteralPath "$dest.partial" -Destination $dest -Force
    Write-Output $Name
}
Get-StructureModel 'PaddlePaddle/PP-LCNet_x1_0_doc_ori_onnx' 'inference.onnx' 'orientation.onnx'
Get-StructureModel 'PaddlePaddle/UVDoc_onnx' 'inference.onnx' 'unwarp.onnx'
Get-StructureModel 'PaddlePaddle/SLANet_plus_onnx' 'inference.onnx' 'table.onnx'
Get-StructureModel 'PaddlePaddle/PP-DocLayoutV3_onnx' 'inference.onnx' 'layout.onnx'
Get-StructureModel 'PaddlePaddle/PP-OCRv5_server_rec_onnx' 'inference.onnx' 'handwriting.onnx'
foreach ($file in @('encoder.onnx','decoder.onnx','tokenizer.json','LICENSE')) {
    Get-StructureModel 'm92/pp-formulanet-plus-s-onnx' $file $file
}
