# Builds the pinned Dawn for Meta Quest (Android arm64) with Aurora's patches: the Vulkan interop ABI
# (direct presentation into the OpenXR swapchain), fragment density maps (foveation) and multiview.
# Pure Vulkan: OpenGL ES / desktop GL are off. Reuses the source tree tools\build_dawn_vulkan.ps1
# extracted and patched for the Windows DLL (build\dawn-vulkan-work), with its own build directory.
#
#   powershell -ExecutionPolicy Bypass -File tools\build_dawn_quest.ps1 [-Jobs 16] [-Force]
#
# Output: tools\dawn-quest (lib\libwebgpu_dawn.a, include, lib\cmake, aurora-dawn.json), the layout
# AuroraDawnProvider.cmake expects of a dawn_prebuilt package.
[CmdletBinding()]
param(
    [string]$Python = 'python',
    [int]$Jobs = [Environment]::ProcessorCount,
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3.0

$RepoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$revision = '13abc3bc8ea2d3c2050f9e77a12d012108ceee24'
$source = Join-Path $RepoRoot "build\dawn-vulkan-work\dawn-$revision"
$build = Join-Path $RepoRoot 'build\dawn-quest-work\build'
$package = Join-Path $RepoRoot 'tools\dawn-quest'
$cmake = Join-Path $RepoRoot 'tools\portable-tools\CMake\bin\cmake.exe'
$ninja = Join-Path $RepoRoot 'tools\portable-tools\Ninja\ninja.exe'
$patchScript = Join-Path $RepoRoot 'src\aurora-main\patches\dawn\apply.py'

$ndkVersion = '29.0.14206865'
$sdkRoot = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$ndk = Join-Path $sdkRoot "ndk\$ndkVersion"
$toolchainFile = Join-Path $ndk 'build\cmake\android.toolchain.cmake'
if (-not (Test-Path $toolchainFile)) { throw "NDK $ndkVersion not found under $sdkRoot" }
if (-not (Test-Path (Join-Path $source 'CMakeLists.txt'))) { throw "Dawn source missing: run tools\build_dawn_vulkan.ps1 first ($source)" }
$llvmStrip = Join-Path $ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-strip.exe'

$library = Join-Path $package 'lib\libwebgpu_dawn.a'
if (-not $Force -and (Test-Path $library) -and (Test-Path (Join-Path $package 'aurora-dawn.json'))) {
    Write-Host "Quest Dawn already built: $package (use -Force to rebuild)"
    return
}

# Idempotent: the tree is already patched by the Windows build; this only re-checks it.
& $Python $patchScript $source
if ($LASTEXITCODE -ne 0) { throw 'Applying the Aurora Dawn patches failed.' }

$flags = @(
    '-DCMAKE_BUILD_TYPE=Release',
    '-DANDROID_ABI=arm64-v8a',
    '-DANDROID_PLATFORM=android-29',
    '-DANDROID_STL=c++_shared',
    '-DDAWN_FETCH_DEPENDENCIES=ON',
    '-DDAWN_BUILD_MONOLITHIC_LIBRARY=STATIC',
    '-DBUILD_SHARED_LIBS=OFF',
    '-DDAWN_ENABLE_INSTALL=ON',
    '-DDAWN_BUILD_SAMPLES=OFF',
    '-DDAWN_BUILD_TESTS=OFF',
    '-DDAWN_BUILD_BENCHMARKS=OFF',
    '-DDAWN_USE_GLFW=OFF',
    '-DDAWN_ENABLE_VULKAN=ON',
    '-DDAWN_ENABLE_OPENGLES=OFF',
    '-DDAWN_ENABLE_DESKTOP_GL=OFF',
    '-DTINT_BUILD_TESTS=OFF',
    '-DTINT_BUILD_CMD_TOOLS=OFF',
    '-DTINT_BUILD_IR_BINARY=OFF',
    '-DTINT_BUILD_HLSL_WRITER=OFF',
    # Only the IR binary format needs protobuf; building it would try to run an Android protoc.
    '-DDAWN_BUILD_PROTOBUF=OFF'
)

& $cmake -S $source -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_TOOLCHAIN_FILE=$toolchainFile" `
    "-DPython3_EXECUTABLE=$((Get-Command $Python).Source)" @flags "-DCMAKE_INSTALL_PREFIX=$package"
if ($LASTEXITCODE -ne 0) { throw 'Dawn configuration failed.' }
& $cmake --build $build --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Dawn build failed.' }
if (Test-Path -LiteralPath $package) { Remove-Item -LiteralPath $package -Recurse -Force }
& $cmake --install $build
if ($LASTEXITCODE -ne 0) { throw 'Dawn installation failed.' }
if (-not (Test-Path -LiteralPath $library)) { throw "Dawn archive missing: $library" }
& $llvmStrip --strip-debug $library
if ($LASTEXITCODE -ne 0) { throw 'Stripping the Dawn archive failed.' }

$manifest = [ordered]@{
    SourceRevision = $revision
    AuroraVulkanAbi = 1
    AuroraFdmAbi = 2
    Ndk = $ndkVersion
    Flags = ($flags -join ' ')
    ArchiveSha256 = (Get-FileHash -LiteralPath $library -Algorithm SHA256).Hash.ToLowerInvariant()
} | ConvertTo-Json
# No byte order mark: CMake's string(JSON) reads this file.
[IO.File]::WriteAllText((Join-Path $package 'aurora-dawn.json'), $manifest, (New-Object Text.UTF8Encoding $false))
Write-Host "Quest Dawn ready: $package"
