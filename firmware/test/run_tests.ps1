# Build and run all Ferrofluid Clock C++17 firmware unit & integration tests (MSYS2 / MinGW g++)
$ErrorActionPreference = "Stop"

$fwDir   = Split-Path -Parent $PSScriptRoot
$incDir  = Join-Path $fwDir "components\clock_core\include"
$mainDir = Join-Path $fwDir "main"
$outDir  = Join-Path $PSScriptRoot "build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$coreSrcs = @(
    "$fwDir\components\clock_core\src\pwm_composer.cpp",
    "$fwDir\components\clock_core\src\digit_fsm.cpp",
    "$fwDir\components\clock_core\src\safety.cpp",
    "$fwDir\components\clock_core\src\bm8563_codec.cpp",
    "$fwDir\components\clock_core\src\uart_protocol.cpp"
)

# Also syntax/type-check the ESP-IDF driver layer in host-stub mode
$drvSrcs = @(
    "$mainDir\coil_dma.cpp",
    "$mainDir\bm8563_driver.cpp",
    "$mainDir\adc_sense.cpp",
    "$mainDir\config_nvs.cpp",
    "$mainDir\web_portal.cpp"
)

# Locate g++ (PATH first, then common MSYS2 UCRT64 / MinGW64 locations)
$gxx = Get-Command g++ -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source
if (-not $gxx) {
    foreach ($cand in @("C:\msys64\ucrt64\bin\g++.exe", "C:\msys64\mingw64\bin\g++.exe")) {
        if (Test-Path $cand) { $gxx = $cand; break }
    }
}
if (-not $gxx) { throw "g++ not found on PATH or in C:\msys64\ucrt64\bin" }

$flags = @("-std=c++17", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-Wconversion", "-I$incDir", "-I$mainDir")

Write-Host "Using compiler: $gxx" -ForegroundColor DarkGray
Write-Host "1) Syntax/warning-checking ESP32 driver wrappers (host-stub mode)..." -ForegroundColor Cyan
foreach ($src in $drvSrcs) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $obj  = Join-Path $outDir ($base + ".o")
    & $gxx @flags -c $src -o $obj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Write-Host "   [OK] All 5 driver wrappers compiled with -Wall -Wextra -Wpedantic -Werror -Wconversion!" -ForegroundColor Green

$suites = @(
    "test_pwm_and_shift_register.cpp",
    "test_digit_fsm.cpp",
    "test_safety_rtc_ipc.cpp",
    "test_system_integration.cpp",
    "test_adversarial.cpp"
)

foreach ($suite in $suites) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($suite)
    $exe  = Join-Path $outDir ($base + ".exe")
    Write-Host "`nCompiling $suite ..." -ForegroundColor Cyan
    & $gxx @flags -pthread "$PSScriptRoot\$suite" @coreSrcs -o $exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "`nALL FIRMWARE TEST SUITES PASSED WITH ZERO WARNINGS AND ZERO FAILURES!" -ForegroundColor Green
