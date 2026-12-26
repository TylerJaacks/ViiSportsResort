# Builds the pinned Dawn DLL cleanly with Pure Vulkan + Aurora's OpenXR Vulkan ABI (zero D3D12/D3D11/HLSL).
[CmdletBinding()]
param(
    [string]$WorkDirectory,
    [string]$Destination,
    [string]$Python = 'python',
    [int]$Jobs = 16
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3.0

$RepoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $WorkDirectory) { $WorkDirectory = Join-Path $RepoRoot 'build\dawn-vulkan-work' }
if (-not $Destination) { $Destination = Join-Path $RepoRoot 'tools\dawn-vulkan' }

$WorkDirectory = [IO.Path]::GetFullPath($WorkDirectory)
$Destination = [IO.Path]::GetFullPath($Destination)
$Cmake = Join-Path $RepoRoot 'tools\portable-tools\CMake\bin\cmake.exe'
$PatchScript = Join-Path $RepoRoot 'src\aurora-main\patches\dawn\apply.py'

$revision = '13abc3bc8ea2d3c2050f9e77a12d012108ceee24'
$archiveHash = '713bea5b92d4f6c5175752fd7cbf1c3c5ce36598ff5dd98685d8a1216614ebba'

[IO.Directory]::CreateDirectory($WorkDirectory) | Out-Null
[IO.Directory]::CreateDirectory($Destination) | Out-Null

$archive = Join-Path $WorkDirectory 'dawn-source.tar.gz'
if (-not (Test-Path -LiteralPath $archive)) {
    Write-Host "Downloading Dawn $revision..."
    Invoke-WebRequest "https://github.com/google/dawn/archive/$revision.tar.gz" -OutFile $archive -UseBasicParsing
}
$actualHash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualHash -ne $archiveHash) {
    throw "Dawn source archive SHA-256 mismatch: expected $archiveHash, got $actualHash"
}

$source = Join-Path $WorkDirectory "dawn-$revision"
if (-not (Test-Path -LiteralPath $source)) {
    Write-Host "Extracting Dawn source..."
    & $Python -c "import sys,tarfile; tarfile.open(sys.argv[1]).extractall(sys.argv[2], filter='data')" $archive $WorkDirectory
    if ($LASTEXITCODE -ne 0) { throw 'Dawn source extraction failed.' }
}

Write-Host "Applying Aurora Dawn Vulkan/FDM/Multiview patches..."
& $Python $PatchScript $source
if ($LASTEXITCODE -ne 0) { throw 'Applying the Aurora Dawn bridge failed.' }

$build = Join-Path $WorkDirectory 'build'
Write-Host "Configuring Dawn (Pure Vulkan, ZERO D3D12/D3D11/HLSL)..."
& $Cmake -S $source -B $build -G 'Visual Studio 17 2022' -A x64 `
    "-DPython3_EXECUTABLE=$Python" `
    -DDAWN_FETCH_DEPENDENCIES=ON `
    -DDAWN_BUILD_MONOLITHIC_LIBRARY=SHARED `
    -DDAWN_ENABLE_INSTALL=ON `
    -DDAWN_BUILD_SAMPLES=OFF `
    -DDAWN_BUILD_TESTS=OFF `
    -DDAWN_BUILD_BENCHMARKS=OFF `
    -DTINT_BUILD_TESTS=OFF `
    -DTINT_BUILD_CMD_TOOLS=OFF `
    -DTINT_BUILD_HLSL_WRITER=OFF `
    -DDAWN_USE_GLFW=OFF `
    -DDAWN_ENABLE_D3D11=OFF `
    -DDAWN_ENABLE_D3D12=OFF `
    -DDAWN_ENABLE_VULKAN=ON `
    -DDAWN_ENABLE_DESKTOP_GL=OFF `
    -DDAWN_ENABLE_OPENGLES=OFF `
    "-DCMAKE_INSTALL_PREFIX=$Destination"
if ($LASTEXITCODE -ne 0) { throw 'Dawn configuration failed.' }

Write-Host "Building Dawn Release (--parallel $Jobs)..."
& $Cmake --build $build --config Release --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Dawn build failed.' }

Write-Host "Installing Dawn to $Destination..."
& $Cmake --install $build --config Release
if ($LASTEXITCODE -ne 0) { throw 'Dawn installation failed.' }

$dll = Join-Path $Destination 'bin\webgpu_dawn.dll'
if (-not (Test-Path -LiteralPath $dll)) { throw "Dawn DLL missing: $dll" }

[ordered]@{
    SourceRevision = $revision
    AuroraVulkanAbi = 1
    AuroraFdmAbi = 1
    DllSha256 = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash.ToLowerInvariant()
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Destination 'aurora-dawn.json') -Encoding UTF8

Write-Host "Custom Pure-Vulkan Dawn package ready: $Destination"
