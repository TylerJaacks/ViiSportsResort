# ViiSports for the Steam Frame itself (SteamOS, Linux arm64, pure Vulkan and OpenXR): compiles the game
# in a Linux container and puts it in build\frame-out, a folder to send to the headset with Valve's Devkit
# Client (docs\technical\steam-frame.md).
#
#   powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1                # Dawn (once), then the game
#   powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1 -WithoutGame   # a build check with no disc
#   powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1 -DawnOnly
#   powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1 -AppImage      # also one file: build\ViiSportsResort-aarch64.AppImage
#   powershell -ExecutionPolicy Bypass -File tools\frame_build.ps1 -NoBuild -AppImage
#
# Needs Docker Desktop (running, Linux containers) and, except with -WithoutGame, what the Quest build needs
# from the PC build: the translated game in build\generated (translate-recursive), the extracted disc in
# build\extracted and the two font files in build\out. The PC version itself need not be compiled.
#
# The container keeps its work (the Dawn build, the downloaded libraries, the objects) in the Docker volume
# viisports-frame-work. `docker volume rm viisports-frame-work` starts over.
[CmdletBinding()]
param(
    [int]$Jobs = 8,
    [switch]$WithoutGame,
    [switch]$DawnOnly,
    [switch]$ForceDawn,
    [switch]$SkipDisc,
    [switch]$AppImage,
    [switch]$NoBuild
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$image = 'viisports-frame'
$volume = 'viisports-frame-work'

function Invoke-Container([string[]]$Command) {
    & docker run --rm -v "${root}:/repo" -v "${volume}:/work" $image @Command
    if ($LASTEXITCODE -ne 0) { throw "$($Command -join ' ') failed ($LASTEXITCODE)" }
}

& docker info --format '{{.OSType}}' *> $null
if ($LASTEXITCODE -ne 0) { throw 'Docker is not running (start Docker Desktop)' }

Write-Host '== build machine'
& docker build -q -t $image "$root\tools\frame"
if ($LASTEXITCODE -ne 0) { throw "docker build failed ($LASTEXITCODE)" }

if ($NoBuild) {
    if (-not $AppImage) { throw '-NoBuild leaves nothing to do without -AppImage' }
    if (-not (Test-Path "$root\build\frame-out\ViiSportsResort")) { throw 'build\frame-out has no game yet: run without -NoBuild first' }
    Write-Host '== AppImage'
    Invoke-Container @('sh', '/repo/tools/frame/make_appimage.sh', '/repo', '/work', '/repo/build/frame-out', '/repo/build/ViiSportsResort-aarch64.AppImage')
    return
}

Write-Host '== Dawn'
$dawn = @('sh', '/repo/tools/frame/build_dawn.sh', '/repo', '/work', "$([Environment]::ProcessorCount)")
if ($ForceDawn) { $dawn += '--force' }
Invoke-Container $dawn
if ($DawnOnly) { return }

if ($WithoutGame) {
    Write-Host '== build check, without the game'
    Invoke-Container @('sh', '/repo/tools/frame/build_game.sh', '/repo', '/work', "$Jobs", '--without-game')
    if ($AppImage) {
        # Stays in the Docker volume: it is only a check that the packing works.
        Invoke-Container @('sh', '/repo/tools/frame/make_appimage.sh', '/repo', '/work', '/work/check-out', '/work/check.AppImage')
    }
    return
}

# The game stops at its first text without them.
foreach ($font in 'font_western.bin', 'font_japanese.bin') {
    if (-not (Test-Path "$root\build\out\$font")) { throw "build\out\$font is missing" }
}

$translator = "$root\src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe"
Write-Host '== generate-data-init'
& $translator generate-data-init --project projects/wsr/recomp.yml
if ($LASTEXITCODE -ne 0) { throw "generate-data-init failed ($LASTEXITCODE)" }
Write-Host '== emit-build-shards'
& $translator emit-build-shards --project projects/wsr/recomp.yml --base-metadata build/generated/base_translation_output.json --base-functions-dir build/generated/functions --native-source-dir src/runtime/src --out build/generated/build_shards
if ($LASTEXITCODE -ne 0) { throw "emit-build-shards failed ($LASTEXITCODE)" }

Write-Host '== build'
# The translator wrote this folder's name into its lists; the container sees it as /repo.
Invoke-Container @('sh', '/repo/tools/frame/build_game.sh', '/repo', '/work', "$Jobs", $root.Replace('\', '/'))

$out = "$root\build\frame-out"
Copy-Item "$root\build\out\font_western.bin", "$root\build\out\font_japanese.bin" $out -Force

if (-not $SkipDisc) {
    # As tools\build.ps1: hard links take no extra space, and a drive that cannot link gets copies.
    Write-Host '== stage the disc'
    $disc = "$root\build\extracted"
    $linked = 0; $copied = 0
    foreach ($file in Get-ChildItem -LiteralPath $disc -Recurse -File) {
        $target = "$out\disc" + $file.FullName.Substring($disc.Length)
        $old = Get-Item -LiteralPath $target -ErrorAction SilentlyContinue
        if ($old -and $old.Length -eq $file.Length -and $old.LastWriteTimeUtc -eq $file.LastWriteTimeUtc) { continue }
        if ($old) { Remove-Item -LiteralPath $target -Force }
        New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
        try { New-Item -ItemType HardLink -Path $target -Target $file.FullName -ErrorAction Stop | Out-Null; $linked++ }
        catch { Copy-Item -LiteralPath $file.FullName -Destination $target; $copied++ }
    }
    Write-Host "disc: $linked linked, $copied copied"
}

Write-Host "Steam Frame build ready: $out"
if ($AppImage) {
    Write-Host '== AppImage'
    Invoke-Container @('sh', '/repo/tools/frame/make_appimage.sh', '/repo', '/work', '/repo/build/frame-out', '/repo/build/ViiSportsResort-aarch64.AppImage')
}
Write-Host 'It is a personal build with your game data in it: not something to share.'
