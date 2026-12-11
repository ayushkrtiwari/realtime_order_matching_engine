param(
    [ValidateSet("dev", "release", "all")]
    [string]$Preset = "all",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$cmake = Get-Command cmake -CommandType Application -ErrorAction SilentlyContinue
if (-not $cmake) {
    throw "CMake 3.21 or newer is required and must be available on PATH."
}

$ctest = Get-Command ctest -CommandType Application -ErrorAction SilentlyContinue
if (-not $ctest) {
    throw "CTest must be available on PATH."
}

$presets = if ($Preset -eq "all") { @("dev", "release") } else { @($Preset) }

foreach ($name in $presets) {
    if ($Clean) {
        $buildDirectory = Join-Path $PSScriptRoot "..\build\$name"
        Remove-Item -LiteralPath $buildDirectory -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Host "==> Configure $name"
    & $cmake.Source --preset $name
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed for $name." }

    Write-Host "==> Build $name"
    & $cmake.Source --build --preset $name
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed for $name." }

    Write-Host "==> Test $name"
    & $ctest.Source --preset $name --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "CTest failed for $name." }
}

