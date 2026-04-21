param(
    [string]$Configuration = "Release",
    [ValidateSet("x64", "ARM64")]
    [string]$Platform = "ARM64"
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

$toolInfo = & (Join-Path $PSScriptRoot "Resolve-BuildTools.ps1") -AsJson | ConvertFrom-Json
if (-not $toolInfo.cmake) {
    throw "CMake를 찾지 못했습니다. Build Tools에 C++ CMake tools가 설치되어 있는지 확인하세요."
}

$cmakeHelp = & $toolInfo.cmake --help
$generator = if ($cmakeHelp -match "Visual Studio 18 2026") {
    "Visual Studio 18 2026"
} elseif ($cmakeHelp -match "Visual Studio 17 2022") {
    "Visual Studio 17 2022"
} else {
    throw "지원되는 Visual Studio CMake generator를 찾지 못했습니다."
}

$buildDir = Join-Path $repoRoot ("build-helper-" + $Platform.ToLowerInvariant())
if (-not (Test-Path $buildDir)) {
    New-Item -ItemType Directory -Path $buildDir | Out-Null
}

& $toolInfo.cmake -S $repoRoot -B $buildDir -G $generator -A $Platform
if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed (exit=$LASTEXITCODE)."
}

& $toolInfo.cmake --build $buildDir --config $Configuration
if ($LASTEXITCODE -ne 0) {
    throw "CMake build failed (exit=$LASTEXITCODE)."
}
