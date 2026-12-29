@echo off
setlocal EnableExtensions
cd /d "%~dp0.."
if not defined BUILD_DIR set "BUILD_DIR=build"
set "EDITION=-DMOREAD_LITE=OFF"
if /i "%~1"=="lite" (
    set "BUILD_DIR=build-lite"
    set "EDITION=-DMOREAD_LITE=ON -DMOREAD_COMMON_DIR=build"
)
if not defined BUILD_JOBS set "BUILD_JOBS=8"
if not defined QT_ROOT if defined QTDIR set "QT_ROOT=%QTDIR%"
if not defined QT_ROOT if exist "D:\Qt\6.8.3\msvc2022_64\bin\Qt6Core.dll" set "QT_ROOT=D:\Qt\6.8.3\msvc2022_64"
if not defined QT_ROOT if exist "C:\Qt\6.8.3\msvc2022_64\bin\Qt6Core.dll" set "QT_ROOT=C:\Qt\6.8.3\msvc2022_64"
if not defined QT_ROOT for /f "delims=" %%i in ('qtpaths --query QT_INSTALL_PREFIX 2^>nul') do set "QT_ROOT=%%i"
if not defined QT_ROOT (
    echo Set QT_ROOT to the Qt 6.8 MSVC x64 installation directory.
    exit /b 1
)
if not defined QT_EXTRA if exist "%QT_ROOT%\bin\Qt6Pdf.dll" set "QT_EXTRA=%QT_ROOT%"
if not defined QT_EXTRA if exist "%BUILD_DIR%\CMakeCache.txt" (
    for /f "tokens=1,* delims==" %%i in ('findstr /b /c:"Qt6Pdf_DIR:" "%BUILD_DIR%\CMakeCache.txt"') do for %%k in ("%%j\..\..\..") do set "QT_EXTRA=%%~fk"
)
if not defined QT_EXTRA if /i "%~1"=="lite" if exist "build\CMakeCache.txt" (
    for /f "tokens=1,* delims==" %%i in ('findstr /b /c:"Qt6Pdf_DIR:" "build\CMakeCache.txt"') do for %%k in ("%%j\..\..\..") do set "QT_EXTRA=%%~fk"
)
if not exist "%QT_EXTRA%\lib\cmake\Qt6Pdf\Qt6PdfConfig.cmake" (
    echo Install the Qt PDF module or set QT_EXTRA to its Qt prefix.
    exit /b 1
)
if not defined VCVARS if defined VSINSTALLDIR set "VCVARS=%VSINSTALLDIR%VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if exist "%VCVARS%" call "%VCVARS%" >nul
where cl.exe >nul 2>nul
if errorlevel 1 (
    echo MSVC not found. Run from an x64 Developer Command Prompt or set VCVARS.
    exit /b 1
)
set "PATH=%QT_ROOT%\bin;%QT_EXTRA%\bin;%PATH%"
cmake -S . -B "%BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=%QT_ROOT%;%QT_EXTRA%" "-DQt6Pdf_DIR=%QT_EXTRA%/lib/cmake/Qt6Pdf" %EDITION% -DBUILD_TESTING=ON
if errorlevel 1 exit /b 1
cmake --build "%BUILD_DIR%" --parallel %BUILD_JOBS%
exit /b %errorlevel%
