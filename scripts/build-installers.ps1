param(
    [string]$Configuration = "Release",
    [string]$Platform
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$toolInfo = & (Join-Path $PSScriptRoot "Resolve-BuildTools.ps1") -AsJson | ConvertFrom-Json

function Resolve-TargetPlatform {
    param([string]$Requested)

    if ($Requested) {
        if ($Requested -in @("x64", "ARM64")) {
            return $Requested
        }
        throw "지원하지 않는 Platform 값입니다: $Requested (지원: x64, ARM64)"
    }

    $rawArch = if ($env:PROCESSOR_ARCHITEW6432) {
        $env:PROCESSOR_ARCHITEW6432
    } else {
        $env:PROCESSOR_ARCHITECTURE
    }

    if (-not $rawArch) {
        $rawArch = ""
    }

    switch ($rawArch.ToUpperInvariant()) {
        "ARM64" { return "ARM64" }
        "AMD64" { return "x64" }
        default { throw "실행 환경 아키텍처를 인식하지 못했습니다: '$rawArch'. -Platform x64 또는 -Platform ARM64를 지정하세요." }
    }
}

$resolvedPlatform = Resolve-TargetPlatform -Requested $Platform

if (-not $toolInfo.msbuild) {
    throw "MSBuild.exe를 찾지 못했습니다."
}

& $toolInfo.msbuild (Join-Path $repoRoot "AdapterPriority.sln") /restore /t:Build `
    /p:Configuration=$Configuration /p:Platform=$resolvedPlatform `
    /p:GenerateAppxPackageOnBuild=false
if ($LASTEXITCODE -ne 0) {
    throw "MSBuild failed for Platform=$resolvedPlatform (exit=$LASTEXITCODE)."
}

Write-Host "Built installers:"
Write-Host "  $repoRoot\artifacts\setup\$resolvedPlatform\$Configuration\AdapterPriority.Setup.exe"
Write-Host "  $repoRoot\artifacts\uninstall\$resolvedPlatform\$Configuration\AdapterPriority.Uninstall.exe"
