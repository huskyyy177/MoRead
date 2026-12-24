param(
    [string]$QtRoot = $env:QT_ROOT,
    [string]$QtExtra = $env:QT_EXTRA,
    [string]$QtImageFormats = $env:QT_IMAGEFORMATS,
    [string]$BuildDir = "",
    [string]$DistDir = "",
    [string]$Version = "",
    [switch]$Zip
)

$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..")).Path
if (-not $BuildDir) { $BuildDir = Join-Path $projectRoot "build" }
if (-not $DistDir) { $DistDir = Join-Path $projectRoot "dist\MoRead" }
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path
$DistDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($DistDir)
$exe = Join-Path $BuildDir "MoRead.exe"
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Build MoRead.exe first." }
$binaryVersion = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if (-not $Version) { $Version = $binaryVersion }
if ($Version -ne $binaryVersion -or $Version -notmatch '^\d+\.\d+\.\d+$') { throw "Check the binary version." }
if (Test-Path -LiteralPath $DistDir) {
    $target = Get-Item -LiteralPath $DistDir -Force
    if (-not $target.PSIsContainer -or ($target.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Please specify a normal directory for deployment."
    }
    if ((Get-ChildItem -LiteralPath $DistDir -Force | Select-Object -First 1) -and
        -not (Test-Path -LiteralPath (Join-Path $DistDir "MoRead.exe") -PathType Leaf)) {
        throw "Use an empty folder or an existing MoRead distribution."
    }
}
if ($DistDir -eq $BuildDir -or $DistDir -eq $projectRoot) { throw "Choose a separate output directory." }

function Get-BuildQtPrefix([string]$module) {
    $cache = Join-Path $BuildDir "CMakeCache.txt"
    if (Test-Path -LiteralPath $cache) {
        foreach ($line in Get-Content -LiteralPath $cache -Encoding UTF8) {
            if ($line -match ("^" + $module + "_DIR:[^=]+=(.+)$")) {
                return [IO.Path]::GetFullPath((Join-Path $Matches[1] "..\..\.."))
            }
        }
    }
}
if (-not $QtRoot) { $QtRoot = Get-BuildQtPrefix "Qt6" }
if (-not $QtExtra) { $QtExtra = Get-BuildQtPrefix "Qt6Pdf" }
if (-not $QtExtra) { $QtExtra = $QtRoot }
if (-not $QtRoot) { throw "Set QT_ROOT or pass -QtRoot." }
$qtBin = Join-Path $QtRoot "bin"
$deploy = Join-Path $qtBin "windeployqt.exe"
$pdf = Join-Path $QtExtra "bin\Qt6Pdf.dll"
if (-not (Test-Path -LiteralPath $deploy)) { throw "Missing $deploy" }
if (-not (Test-Path -LiteralPath $pdf)) { throw "Set QT_EXTRA for Qt PDF." }

# Build a complete package before replacing the active executable. Staging
# is temporary and contains no library data or copies of older releases.
$staging = Join-Path $BuildDir ("release-" + [guid]::NewGuid().ToString("N"))
$stage = Join-Path $staging "MoRead"
New-Item -Path $staging -ItemType Directory | Out-Null
try {
    New-Item -Path $stage -ItemType Directory | Out-Null
    Copy-Item -LiteralPath $exe -Destination $stage
    Copy-Item -LiteralPath (Join-Path $BuildDir "English.lex") -Destination $stage
    $scan = Join-Path $stage "MoRead.exe"
    $extraModules = @()
    if (-not (Test-Path -LiteralPath (Join-Path $qtBin "Qt6Pdf.dll"))) {
        # windeployqt resolves dependencies only inside the primary prefix.
        # Scan Quick Controls with the app's other linked modules, then add PDF.
        $scan = Join-Path $qtBin "Qt6QuickControls2.dll"
        $extraModules = @("--quick", "--quickcontrols2", "--sql", "--svg", "--xml", "--network")
    }
    $env:PATH = "$qtBin;$QtExtra\bin;$env:PATH"
    $deployArgs = @("--release", "--qmldir", (Join-Path $projectRoot "qml"),
        "--no-translations", "--no-compiler-runtime", "--skip-plugin-types", "qmltooling",
        "--dir", $stage) + $extraModules + @($scan)
    & $deploy @deployArgs | Select-Object -Last 4
    if ($LASTEXITCODE -ne 0) { throw "windeployqt failed." }

    Copy-Item -LiteralPath $pdf -Destination $stage -Force
    if (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_STUDIO_ENABLED:INTERNAL=ON$' -Quiet) {
        foreach ($part in @("moread_pdf_worker.exe", "pdfium.dll")) {
            Copy-Item -LiteralPath (Join-Path $BuildDir $part) -Destination $stage
        }
        $sdk = (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_PDFIUM_ROOT:PATH=(.+)$').Matches[0].Groups[1].Value
        $notices = Join-Path $stage "licenses"
        New-Item -ItemType Directory -Force -Path $notices | Out-Null
        Copy-Item -LiteralPath (Join-Path $sdk "licenses") -Destination (Join-Path $notices "PDFium") -Recurse
    }
    if (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_OCR_ENABLED:INTERNAL=ON$' -Quiet) {
        $ocr = Join-Path $stage "ocr"
        New-Item -ItemType Directory -Path $ocr -Force | Out-Null
        foreach ($part in @("det.onnx", "rec.onnx", "en_rec.onnx", "ppocrv5_dict.txt", "onnxruntime.dll", "onnxruntime_providers_shared.dll")) {
            Copy-Item -LiteralPath (Join-Path $BuildDir "ocr\$part") -Destination $ocr
        }
        $ort = (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_ORT_ROOT:PATH=(.+)$').Matches[0].Groups[1].Value
        foreach ($part in @("LICENSE", "ThirdPartyNotices.txt", "Privacy.md")) {
            Copy-Item -LiteralPath (Join-Path $ort $part) -Destination $ocr
        }
    }
    if (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_COMICS_ENABLED:INTERNAL=ON$' -Quiet) {
        Copy-Item -LiteralPath (Join-Path $BuildDir "moread_comics.dll") -Destination $stage
        $notices = Join-Path $stage "licenses\7-Zip"
        New-Item -ItemType Directory -Force -Path $notices | Out-Null
        foreach ($file in @("License.txt", "copying.txt", "unRarLicense.txt")) {
            Copy-Item -LiteralPath (Join-Path $BuildDir "7zip-src\DOC\$file") -Destination $notices
        }
    }
    $formats = Join-Path $BuildDir "format-dlls.txt"
    if (Test-Path -LiteralPath $formats) {
        foreach ($component in (Get-Content -LiteralPath $formats)) {
            if ($component -match '^(moread_(djvu|mobi|mspack)|archive)\.dll$') {
                Copy-Item -LiteralPath (Join-Path $BuildDir $component) -Destination $stage -Force
            }
        }
    }
    $muCache = Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MUPDF_DLL:FILEPATH=(.+)$'
    if ($muCache -and $muCache.Matches[0].Groups[1].Value -notlike "*-NOTFOUND") {
        $muLib = $muCache.Matches[0].Groups[1].Value
        Copy-Item -LiteralPath $muLib -Destination $stage -Force
    }
    foreach ($plugin in @("imageformats\qpdf.dll", "sqldrivers\qsqlite.dll", "imageformats\qwebp.dll", "imageformats\qtiff.dll", "imageformats\qtga.dll", "imageformats\qwbmp.dll",
                          "platforms\qoffscreen.dll")) {
        foreach ($prefix in @($QtRoot, $QtExtra, $QtImageFormats)) {
            if (-not $prefix) { continue }
            $file = Join-Path $prefix ("plugins\" + $plugin)
            if (Test-Path -LiteralPath $file -PathType Leaf) {
                $out = Join-Path $stage $plugin
                New-Item -ItemType Directory -Path (Split-Path -Parent $out) -Force | Out-Null
                Copy-Item -LiteralPath $file -Destination $out -Force
                break
            }
        }
    }
    # Include the redistributable runtime so users do not need Visual Studio.
    $redist = $env:VCToolsRedistDir
    if (-not $redist) {
        $vswhere = Join-Path ([Environment]::GetFolderPath("ProgramFilesX86")) "Microsoft Visual Studio\Installer\vswhere.exe"
        if (Test-Path -LiteralPath $vswhere) {
            $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
            if ($vs) {
                $redist = Get-ChildItem -LiteralPath (Join-Path $vs "VC\Redist\MSVC") -Directory |
                    Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } |
                    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty FullName
            }
        }
    }
    if (-not $redist) { throw "Run in an MSVC developer environment or set VCToolsRedistDir." }
    $crt = Get-ChildItem -LiteralPath (Join-Path $redist "x64") -Directory -Filter "Microsoft.VC*.CRT" |
        Select-Object -First 1
    if (-not $crt) { throw "Missing MSVC x64 CRT redistributable." }
    Get-ChildItem -LiteralPath $crt.FullName -File -Filter "*.dll" | Copy-Item -Destination $stage -Force
    if (Select-String -LiteralPath (Join-Path $BuildDir "CMakeCache.txt") -Pattern '^MOREAD_TRANSLATION_ENABLED:INTERNAL=ON$' -Quiet) {
        $runtime = Join-Path $stage "translation"
        Copy-Item -LiteralPath (Join-Path $BuildDir "translation") -Destination $runtime -Recurse
        Get-ChildItem -LiteralPath $crt.FullName -File -Filter "*.dll" | Copy-Item -Destination $runtime -Force
        foreach ($name in @("moread_translate.exe", "ctranslate2.dll", "dnnl.dll", "en_zh\model\model.bin", "zh_en\model\model.bin",
                            "en_zh\sentencepiece.model", "zh_en\sentencepiece.model")) {
            if (-not (Test-Path -LiteralPath (Join-Path $runtime $name) -PathType Leaf)) { throw "Missing translation/$name" }
        }
    }
    foreach ($name in @("README.md", "LICENSE", "samples", "docs", "examples")) {
        Copy-Item -LiteralPath (Join-Path $projectRoot $name) -Destination $stage -Recurse -Force
    }
    $required = @("MoRead.exe", "English.lex", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Qml.dll", "Qt6Quick.dll", "Qt6QuickControls2.dll",
        "Qt6Pdf.dll", "Qt6Sql.dll", "Qt6Network.dll", "Qt6Xml.dll", "Qt6Svg.dll", "msvcp140.dll", "vcruntime140_1.dll",
        "sqldrivers\qsqlite.dll", "platforms\qwindows.dll", "imageformats\qpdf.dll", "imageformats\qjpeg.dll", "tls\qschannelbackend.dll",
        "qml\QtQuick\Controls\qmldir", "qml\QtQuick\Layouts\qmldir", "qml\QtQuick\Dialogs\qmldir",
        "qml\QtQuick\Effects\qmldir", "qml\QtQuick\Shapes\qmldir", "qml\QtCore\qmldir",
        "qml\QtCore\qtqmlcoreplugin.dll", "docs\THIRD-PARTY.md", "examples\reading.moread.json")
    foreach ($file in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $stage $file) -PathType Leaf)) { throw "Missing $file" }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $stage "imageformats\qwebp.dll"))) {
        Write-Warning "WebP support is missing. Install Qt Image Formats or use -QtImageFormats."
    }
    if ($Zip) {
        foreach ($flag in @('STUDIO','OCR','TRANSLATION','COMICS')) {
            if (-not (Select-String -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt') -Pattern ("^MOREAD_" + $flag + "_ENABLED:INTERNAL=ON$") -Quiet)) {
                Write-Warning "Packaging a reduced build. Missing component: $flag"
            }
        }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $archive = Join-Path $staging "MoRead-$Version-win64.zip"
        [IO.Compression.ZipFile]::CreateFromDirectory($stage, $archive, [IO.Compression.CompressionLevel]::Optimal, $true)
        $sources = Join-Path $staging "MoRead-$Version-source.zip"
        $zipFile = [IO.Compression.ZipFile]::Open($sources, [IO.Compression.ZipArchiveMode]::Create)
        try {
            $entries = @(".clang-format", ".gitignore", ".gitattributes", "CMakeLists.txt", "CMakePresets.json", "LICENSE", "README.md")
            foreach ($folder in @(".github", "assets", "docs", "examples", "qml", "samples", "scripts", "src", "tests", "tools")) {
                $entries += Get-ChildItem -LiteralPath (Join-Path $projectRoot $folder) -Recurse -File -Force |
                    Where-Object { $_.Extension -notin @(".pyc", ".pyo") -and $_.FullName -notmatch '[\\/]__pycache__[\\/]' } |
                    ForEach-Object { $_.FullName.Substring($projectRoot.Length + 1) }
            }
            foreach ($name in $entries) {
                $source = Join-Path $projectRoot $name
                [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zipFile, $source, $name.Replace('\', '/'),
                    [IO.Compression.CompressionLevel]::Optimal) | Out-Null
            }
        } finally {
            $zipFile.Dispose()
        }
    }
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
    $destination = Join-Path $DistDir "MoRead.exe"
    # Do not keep retired application components on an upgrade. Only remove
    # known distribution files, never a user's books, settings or exports.
    $retired = @("archive.dll", "moread_mobi.dll", "moread_djvu.dll", "moread_mspack.dll",
                 "mupdf.dll", "mupdfcpp64.dll")
    $oldDocs = Join-Path $DistDir "docs"
    $oldShots = Join-Path $oldDocs "screenshots"
    if ((Test-Path -LiteralPath $oldShots -PathType Container) -and
        -not ((Get-Item -LiteralPath $oldDocs).Attributes -band [IO.FileAttributes]::ReparsePoint) -and
        -not ((Get-Item -LiteralPath $oldShots).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        foreach ($shot in Get-ChildItem -LiteralPath $oldShots -File -Filter "*.png") {
            if ($shot.Name -match '^(0[1-9]|[1-3][0-9]|4[01])_[a-z0-9_]+\.png$') {
                $retired += ("docs\screenshots\" + $shot.Name)
            }
        }
    }
    foreach ($name in $retired) {
        $file = Join-Path $DistDir $name
        if ((Test-Path -LiteralPath $file -PathType Leaf) -and
            -not (Test-Path -LiteralPath (Join-Path $stage $name)) -and
            -not ((Get-Item -LiteralPath $file).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            Remove-Item -LiteralPath $file
        }
    }
    Get-ChildItem -LiteralPath $stage -Force | Where-Object { $_.Name -ne "MoRead.exe" } |
        Copy-Item -Destination $DistDir -Recurse -Force
    Copy-Item -LiteralPath (Join-Path $stage "MoRead.exe") -Destination $destination -Force
    if ($Zip) {
        $releaseFolder = Join-Path $projectRoot "dist"
        New-Item -ItemType Directory -Path $releaseFolder -Force | Out-Null
        if ((Get-Item -LiteralPath $releaseFolder).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Release folder cannot be a link."
        }
        foreach ($package in @($archive, $sources)) {
            Copy-Item -LiteralPath $package -Destination $releaseFolder -Force
            Write-Output (Join-Path $releaseFolder (Split-Path -Leaf $package))
        }
        # Keep only the latest MoRead packages. Never touch other archives or user backups.
        foreach ($file in Get-ChildItem -LiteralPath $releaseFolder -File) {
            if ($file.Name -match '^MoRead-(\d+\.\d+\.\d+)-(win64|source)\.zip$' -and
                [version]$Matches[1] -lt [version]$Version -and
                -not ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                Remove-Item -LiteralPath $file.FullName
            }
        }
    }
    Write-Output "MoRead $Version deployed to $DistDir"
} finally {
    $temp = Get-Item -LiteralPath $staging -Force
    if ($temp.Parent.FullName -eq $BuildDir -and $temp.Name -match '^release-[a-f0-9]{32}$' -and
        $temp.FullName -eq $staging -and -not ($temp.Attributes -band [IO.FileAttributes]::ReparsePoint) -and
        -not (Get-ChildItem -LiteralPath $staging -Force -Recurse -Attributes ReparsePoint | Select-Object -First 1)) {
        Remove-Item -LiteralPath $temp.FullName -Recurse -Force
    }
}
