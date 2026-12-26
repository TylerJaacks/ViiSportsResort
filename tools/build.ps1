# Regenerate the build shards, build the game, stage it to build\out and (optionally) smoke test it.
#
#   powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-SmokeTest] [-Jobs 8] [-Out <folder>]
#
# The output folder is self-contained: the game, its DLLs, the extracted disc (disc\) and the user's data
# (UserData\). It can be moved or renamed as a whole.
#
# The desktop builder does the same in src\builder\core\src\stage.rs: change both.
#
# Run translate-recursive first after a fresh clone or a change to projects\wsr\recomp.yml, and configure
# build\win-vulkan with CMake once (see docs\guide\building.md). This stops a running ViiSportsResort.exe.
[CmdletBinding()]
param(
    [switch]$SmokeTest,
    [int]$Jobs = 8,
    [string]$Out
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
if (-not $Out) { $Out = "$root\build\out" }
$env:PATH = "$root\tools\portable-tools\llvm-mingw\bin;$root\tools\portable-tools\Ninja;$root\tools\portable-tools\CMake\bin;$env:PATH"

Write-Host '== emit-build-shards'
& "$root\src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe" emit-build-shards --project projects/wsr/recomp.yml --base-metadata build/generated/base_translation_output.json --base-functions-dir build/generated/functions --native-source-dir src/runtime/src --out build/generated/build_shards
if ($LASTEXITCODE -ne 0) { throw "emit-build-shards failed ($LASTEXITCODE)" }

Write-Host '== build'
& cmake --build build\win-vulkan --target WiiCompiled -j $Jobs   # the target outputs ViiSportsResort.exe
if ($LASTEXITCODE -ne 0) { throw "cmake build failed ($LASTEXITCODE)" }

Write-Host '== stage'
Get-Process ViiSportsResort -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
$bin = "$root\build\win-vulkan"
New-Item -ItemType Directory -Force "$out\UserData\vr_callouts" | Out-Null
Copy-Item "$bin\ViiSportsResort.exe", "$bin\*.dll", "$bin\dsp_coef.bin", "$bin\initial_pipeline_cache.db" $out -Force
Copy-Item "$bin\wii_bootstrap" $out -Recurse -Force
Copy-Item "$root\src\runtime\assets\certs\cacert.pem" $out -Force
Copy-Item "$root\src\runtime\assets\vr_callouts\*.png" "$out\UserData\vr_callouts" -Force
if (-not (Test-Path "$out\portable.txt")) { New-Item -ItemType File "$out\portable.txt" | Out-Null }
# Dawn is built with MSVC. Its runtime goes next to the game so the folder also works on a PC without it.
foreach ($dll in 'msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') {
    if (Test-Path "$env:SystemRoot\System32\$dll") { Copy-Item "$env:SystemRoot\System32\$dll" $out -Force }
}

# The disc: hard links take no extra space and become real files when the folder is copied elsewhere. A
# drive that cannot link (another volume, exFAT) gets copies.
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

# Older configurations name this checkout's build\extracted by its full path: use the disc folder instead.
$config = "$out\UserData\Config.toml"
if (Test-Path -LiteralPath $config) {
    $text = [IO.File]::ReadAllText($config)
    $slash = [regex]::Escape($disc.Replace('\', '/')).Replace('/', '(?:/|\\{1,2})')
    $fixed = [regex]::Replace($text, "(?im)^(\s*dvd_root\s*=\s*)[`"']$slash/?[`"']", '$1"../disc"')
    if ($fixed -ne $text) {
        [IO.File]::WriteAllText($config, $fixed, (New-Object Text.UTF8Encoding $false))
        Write-Host 'Config.toml: dvd_root is now ../disc'
    }
}

if ($SmokeTest) {
    Write-Host '== smoke test'
    $p = Start-Process -FilePath "$out\ViiSportsResort.exe" -ArgumentList '--smoke-test' -WorkingDirectory $out -PassThru
    Start-Sleep -Seconds 10
    $alive = !$p.HasExited
    if ($alive) { Stop-Process -Id $p.Id -Force }
    $log = Get-ChildItem "$out\UserData\Logs\base_*\console.log" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    Write-Host "ALIVE_AT_10S=$alive LOG=$($log.FullName)"
    Get-Content $log.FullName -Tail 30
    if (-not $alive) { throw 'the game exited during the smoke test' }
}
