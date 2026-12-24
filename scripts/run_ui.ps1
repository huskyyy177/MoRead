param(
    [string]$ScriptFile = "",
    [string]$DataDir = "",
    [string]$Exe = "",
    [switch]$Software,
    [switch]$NoReset
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$ws = Join-Path $root "build\ui"
New-Item -ItemType Directory -Force -Path $ws | Out-Null
if (-not $Exe) { $Exe = Join-Path $root "build\MoRead.exe" }
if (-not $DataDir) { $DataDir = Join-Path $ws "demo-data" }
foreach ($prefix in @($env:QT_EXTRA, $env:QT_ROOT, $env:QTDIR)) {
    if ($prefix) { $env:PATH = "$prefix\bin;$env:PATH" }
}
$env:MOREAD_DATA_DIR = $DataDir
if (-not $NoReset -and -not $ScriptFile) {
    # no-op: keep data unless caller resets explicitly
}
if ($ScriptFile) { $env:MOREAD_UI_SCRIPT = $ScriptFile } else { Remove-Item Env:MOREAD_UI_SCRIPT -ErrorAction SilentlyContinue }
if ($Software) { $env:QT_QUICK_BACKEND = "software" } else { Remove-Item Env:QT_QUICK_BACKEND -ErrorAction SilentlyContinue }
$env:QT_FORCE_STDERR_LOGGING = "1"
$errFile = Join-Path $ws "ui_stderr.txt"
$outFile = Join-Path $ws "ui_stdout.txt"
$p = Start-Process -FilePath $Exe -WindowStyle Hidden -PassThru -Wait -RedirectStandardError $errFile -RedirectStandardOutput $outFile
Write-Output "exit=$($p.ExitCode)"
if (Test-Path $errFile) {
    $err = Get-Content $errFile -Encoding utf8 -ErrorAction SilentlyContinue
    if ($err) { Write-Output "--- stderr ---"; $err | Select-Object -First 40 }
}
if (Test-Path $outFile) {
    $out = Get-Content $outFile -Encoding utf8 -ErrorAction SilentlyContinue
    if ($out) { Write-Output "--- stdout ---"; $out | Select-Object -First 20 }
}exit $p.ExitCode
