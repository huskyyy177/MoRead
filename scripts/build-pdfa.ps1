# Portable validator. No system Java, registry changes or installer required.
param([string]$BuildDir = (Join-Path $PSScriptRoot "..\build"))
$ErrorActionPreference = 'Stop'
$base = [IO.Path]::GetFullPath($BuildDir)
$dest = Join-Path $base 'validation'
New-Item -ItemType Directory -Path $dest -Force | Out-Null
function Get-ValidationFile([string]$Url, [string]$Path) {
    if (Test-Path -LiteralPath $Path -PathType Leaf) { return }
    & curl.exe -fsSL --max-time 600 --retry 2 -o "$Path.partial" $Url
    if ($LASTEXITCODE) { throw "Could not fetch $Url" }
    Move-Item -LiteralPath "$Path.partial" -Destination $Path
}
Get-ValidationFile 'https://repo.maven.apache.org/maven2/org/verapdf/apps/cli/1.30.4/cli-1.30.4.jar' (Join-Path $dest 'verapdf.jar')
$runtime = Join-Path $dest 'jre'
if (-not (Test-Path -LiteralPath "$runtime\bin\java.exe")) {
    $archive = Join-Path $base 'jre.zip'
    Get-ValidationFile 'https://cdn.azul.com/zulu/bin/zulu21.54.201-ca-jre21.0.13.1-win_x64.zip' $archive
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
        foreach ($item in $zip.Entries) {
            if (-not $item.Name) { continue }
            $path = [IO.Path]::GetFullPath((Join-Path $runtime ($item.FullName -replace '^[^/]+/', '')))
            if (-not $path.StartsWith("$runtime\", [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid runtime entry' }
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($item, $path)
        }
    } finally { $zip.Dispose() }
}

# ECJ is a build dependency only. Compile against the shipped public veraPDF API.
$compiler = Join-Path $base 'ecj-3.41.0.jar'
Get-ValidationFile 'https://repo.maven.apache.org/maven2/org/eclipse/jdt/ecj/3.41.0/ecj-3.41.0.jar' $compiler
$bridge = Join-Path $PSScriptRoot '..\tools\MoReadValidate.java'
& "$runtime\bin\java.exe" -jar $compiler -21 -proc:none -encoding UTF-8 -classpath "$dest\verapdf.jar" -d $dest $bridge
if ($LASTEXITCODE -ne 0) { throw "Could not build the veraPDF adapter" }
