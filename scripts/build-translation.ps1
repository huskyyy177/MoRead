# Prepare the optional native offline translation engine from upstream sources.
# Run from the x64 Visual Studio Developer PowerShell, with CMake and Ninja on PATH.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"), [int]$Jobs = 8)
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
$native = [IO.Path]::GetFullPath((Join-Path $BuildDir "translate"))
New-Item -ItemType Directory -Path $native -Force | Out-Null
$ct = Join-Path $native "CTranslate2-4.9.4"
$sp = Join-Path $native "sentencepiece-0.2.1"
$dn = Join-Path $native "oneDNN-3.8.1"

function Get-MoReadComponent([string]$Stem, [string]$Url, [string]$Folder, [string]$Entry) {
    if (Test-Path -LiteralPath (Join-Path $Folder $Entry)) { return }
    $zip = Join-Path $native "$Stem.zip"
    if (-not (Test-Path -LiteralPath $zip)) {
        Invoke-WebRequest -Uri $Url -OutFile "$zip.part" -TimeoutSec 480
        Move-Item -LiteralPath "$zip.part" -Destination $zip
    }
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $native)
    $extracted = Join-Path $native $Stem
    if ($extracted -ne $Folder -and (Test-Path -LiteralPath $extracted) -and $Folder.StartsWith($ct + "\third_party\")) {
        if ((Get-Item -LiteralPath $extracted).Parent.FullName -ne $native) { throw "Invalid component path" }
        New-Item -ItemType Directory -Path $Folder -Force | Out-Null
        Get-ChildItem -Force -LiteralPath $extracted | Move-Item -Destination $Folder
    }
    if (-not (Test-Path -LiteralPath (Join-Path $Folder $Entry))) { throw "Missing $Entry in $Folder" }
}

Get-MoReadComponent "headers" "https://codeload.github.com/OpenNMT/CTranslate2/zip/refs/tags/v4.9.4" $ct "CMakeLists.txt"
Get-MoReadComponent "sentencepiece" "https://codeload.github.com/google/sentencepiece/zip/refs/tags/v0.2.1" $sp "CMakeLists.txt"
Get-MoReadComponent "cpu_features-0.10.1" "https://codeload.github.com/google/cpu_features/zip/refs/tags/v0.10.1" "$ct\third_party\cpu_features" "CMakeLists.txt"
Get-MoReadComponent "spdlog-1.15.3" "https://codeload.github.com/gabime/spdlog/zip/refs/tags/v1.15.3" "$ct\third_party\spdlog" "CMakeLists.txt"
Get-MoReadComponent "oneDNN" "https://codeload.github.com/oneapi-src/oneDNN/zip/refs/tags/v3.8.1" $dn "CMakeLists.txt"

foreach ($pair in @("en_zh", "zh_en")) {
    Get-MoReadComponent $pair "https://argos-net.com/v1/translate-$pair-1_9.argosmodel" "$native\translate-$pair-1_9" "model\model.bin"
}
function Build-MoReadTranslationLib([string]$Source, [string]$Folder, [string]$Target, [string[]]$Options) {
    $out = Join-Path $native $Folder
    cmake -S $Source -B $out -G Ninja "-DCMAKE_POLICY_VERSION_MINIMUM=3.10" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$native/sdk" @Options
    if ($LASTEXITCODE) { throw "Configuration failed for $Folder" }
    cmake --build $out --target $Target --parallel $Jobs
    if ($LASTEXITCODE) { throw "Compilation failed for $Folder" }
}
Build-MoReadTranslationLib $sp "sp-build" "sentencepiece-static" @("-DSPM_ENABLE_SHARED=OFF", "-DSPM_ENABLE_TCMALLOC=OFF")
Build-MoReadTranslationLib $dn "dnnl-build" "install" @("-DDNNL_BUILD_TESTS=OFF", "-DDNNL_BUILD_EXAMPLES=OFF", "-DDNNL_CPU_RUNTIME=SEQ", "-DDNNL_ENABLE_WORKLOAD=INFERENCE", "-DDNNL_ENABLE_PRIMITIVE=MATMUL;REORDER", "-DONEDNN_BUILD_GRAPH=OFF", "-DDNNL_ENABLE_PRIMITIVE_CPU_ISA=AVX512", "-DDNNL_ENABLE_GEMM_KERNELS_ISA=ALL", "-DDNNL_ENABLE_JIT_PROFILING=OFF")
Build-MoReadTranslationLib $ct "ct-build" "ctranslate2" @("-DBUILD_CLI=OFF", "-DWITH_MKL=OFF", "-DOPENMP_RUNTIME=NONE", "-DWITH_DNNL=ON", "-DDNNL_INCLUDE_DIR=$native/sdk/include", "-DDNNL_LIBRARY=$native/sdk/lib/dnnl.lib")
Write-Output "Offline translation SDK and language models are ready."
