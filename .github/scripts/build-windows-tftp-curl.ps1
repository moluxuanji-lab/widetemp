param(
  [Parameter(Mandatory = $true)][string]$WorkDirectory,
  [Parameter(Mandatory = $true)][string]$CCompiler,
  [string]$ArchiveDirectory = $WorkDirectory
)
$ErrorActionPreference = 'Stop'

# Build with the same compiler/CRT as the Qt MinGW application; no libcurl DLL
# or third-party TLS/compression runtime is needed in the output package.
$version = '8.23.0'
$expectedSha256 = '8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5'
# Get-FileHash was unavailable in a restricted CI profile (96209cc).
function Get-ArchiveSha256([string]$Path) {
  $stream = [IO.File]::OpenRead($Path)
  try {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
    finally { $sha.Dispose() }
  } finally { $stream.Dispose() }
}

$WorkDirectory = [IO.Path]::GetFullPath($WorkDirectory)
New-Item -Type Directory -Force -Path $WorkDirectory | Out-Null
$archive = Join-Path ([IO.Path]::GetFullPath($ArchiveDirectory)) "curl-$version.tar.xz"
if (-not (Test-Path -LiteralPath $archive)) {
  $partial = "$archive.part"
  Invoke-WebRequest -Uri "https://curl.se/download/curl-$version.tar.xz" -OutFile $partial
  if ((Get-ArchiveSha256 $partial) -ne $expectedSha256) {
    Remove-Item -LiteralPath $partial
    throw 'Unexpected SHA-256 for downloaded curl source'
  }
  Move-Item -LiteralPath $partial -Destination $archive
}
if ((Get-ArchiveSha256 $archive) -ne $expectedSha256) {
  throw 'Unexpected SHA-256 for cached curl source'
}
$source = Join-Path $WorkDirectory "curl-$version"
# CMake uses its own libarchive. Some Windows tar builds lack an xz filter.
Push-Location -LiteralPath $WorkDirectory
try {
  cmake -E tar xf $archive
  if ($LASTEXITCODE -ne 0) { throw 'Could not extract curl source' }
} finally {
  Pop-Location
}

$build = Join-Path $WorkDirectory 'build'
$prefix = Join-Path $WorkDirectory 'install'
$flags = @(
  '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
  "-DCMAKE_C_COMPILER=$CCompiler", "-DCMAKE_INSTALL_PREFIX=$prefix",
  '-DBUILD_SHARED_LIBS=OFF', '-DBUILD_STATIC_LIBS=ON',
  '-DBUILD_CURL_EXE=OFF', '-DBUILD_TESTING=OFF',
  '-DBUILD_LIBCURL_DOCS=OFF', '-DBUILD_MISC_DOCS=OFF',
  '-DCURL_ENABLE_SSL=OFF', '-DCURL_DISABLE_TFTP=OFF',
  '-DCURL_USE_LIBPSL=OFF', '-DCURL_USE_LIBSSH2=OFF',
  '-DUSE_LIBIDN2=OFF', '-DCURL_ZLIB=OFF', '-DCURL_BROTLI=OFF', '-DCURL_ZSTD=OFF'
)
cmake -S $source -B $build @flags | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'Could not configure the pinned libcurl' }
cmake --build $build --parallel | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'Could not build the pinned libcurl' }
cmake --install $build | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'Could not install the pinned libcurl into the staging folder' }
Copy-Item -LiteralPath (Join-Path $source 'COPYING') -Destination (Join-Path $prefix 'LICENSE-libcurl.txt')

$configs = @(Get-ChildItem -LiteralPath $prefix -Recurse -Filter 'CURLConfig.cmake')
if ($configs.Count -ne 1) { throw 'Installed libcurl does not provide one CMake package config' }
Write-Output $configs[0].Directory.FullName
