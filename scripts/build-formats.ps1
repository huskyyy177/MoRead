param(
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build"),
    [int]$Jobs = 6,
    [switch]$ArchiveOnly
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($BuildDir)
$native = Join-Path $root 'native'
$sdk = Join-Path $root 'native-sdk'
$archives = Join-Path $root 'native-archive'
New-Item -ItemType Directory -Force -Path $native | Out-Null
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    throw 'Run this script from the MSVC x64 Developer PowerShell.'
}
function Get-ReaderSource([string]$directory, [string]$url) {
    if (Test-Path -LiteralPath (Join-Path $native $directory) -PathType Container) { return }
    $archive = Join-Path $native ($directory + '.tar')
    & curl.exe -fLsS --max-time 180 -o $archive $url
    if ($LASTEXITCODE) { throw "Cannot fetch $directory" }
    & tar.exe -xf $archive -C $native
    if ($LASTEXITCODE -or -not (Test-Path -LiteralPath (Join-Path $native $directory))) {
        throw "Cannot prepare $directory"
    }
}
Get-ReaderSource libmobi-0.12 'https://github.com/bfabiszewski/libmobi/releases/download/v0.12/libmobi-0.12.tar.gz'
Get-ReaderSource libmspack-0.12alpha 'https://deb.debian.org/debian/pool/main/libm/libmspack/libmspack_0.12.orig.tar.gz'
Get-ReaderSource djvulibre-3.5.30.1 'https://deb.debian.org/debian/pool/main/d/djvulibre/djvulibre_3.5.30.1.orig.tar.xz'
Get-ReaderSource xz-5.8.5 'https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz'
Get-ReaderSource zlib-1.3.2 'https://zlib.net/fossils/zlib-1.3.2.tar.gz'
Get-ReaderSource bzip2-1.0.8 'https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz'
Get-ReaderSource libarchive-3.8.12 'https://github.com/libarchive/libarchive/releases/download/v3.8.12/libarchive-3.8.12.tar.gz'
if (-not $ArchiveOnly) {
    & cmake -S "$PSScriptRoot/engines" -B $sdk -G Ninja -DCMAKE_BUILD_TYPE=Release "-DNATIVE_DIR=$($native.Replace('\','/'))"
    if ($LASTEXITCODE) { throw 'Format SDK configuration failed' }
    & cmake --build $sdk --target codecs moread_mobi moread_mspack moread_djvu --parallel $Jobs
    if ($LASTEXITCODE) { throw 'Format SDK compilation failed' }
}
$native = $native.Replace('\','/')
$sdk = $sdk.Replace('\','/')
$flags = @('-G','Ninja','-DCMAKE_BUILD_TYPE=Release','-DBUILD_SHARED_LIBS=ON','-DMSVC_USE_STATIC_CRT=OFF','-DPOSIX_REGEX_LIB=NONE',
    "-DLIBLZMA_INCLUDE_DIR=$native/xz-5.8.5/src/liblzma/api", "-DLIBLZMA_LIBRARY_RELEASE=$sdk/lib/lzma.lib",
    "-DZLIB_INCLUDE_DIR=$native/zlib-1.3.2", "-DZLIB_LIBRARY_RELEASE=$sdk/lib/moread_z.lib",
    "-DBZIP2_INCLUDE_DIR=$native/bzip2-1.0.8", "-DBZIP2_LIBRARY_RELEASE=$sdk/lib/moread_bz2.lib",
    "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$sdk/bin", "-DCMAKE_ARCHIVE_OUTPUT_DIRECTORY=$sdk/lib")
foreach ($feature in 'TEST','TAR','CPIO','CAT','UNZIP','INSTALL','LIBXML2','EXPAT','WIN32_XMLLITE','NETTLE','OPENSSL',
                      'MD','CNG','LIBB2','LZ4','ZSTD','ICONV','PCREPOSIX','PCRE2POSIX','LIBGCC','WERROR') {
    $flags += "-DENABLE_$feature=OFF"
}
& cmake -S "$native/libarchive-3.8.12" -B $archives @flags
if ($LASTEXITCODE) { throw 'Archive SDK configuration failed' }
& cmake --build $archives --target archive --parallel $Jobs
if ($LASTEXITCODE) { throw 'Archive SDK compilation failed' }
