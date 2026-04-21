param(
    [Parameter(Mandatory = $true)]
    [string]$SolutionPath,
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$toolScript = Join-Path $repoRoot "scripts\Resolve-BuildTools.ps1"

if (-not (Test-Path $toolScript)) {
    throw "Resolve-BuildTools.ps1를 찾지 못했습니다: $toolScript"
}

$toolInfo = & $toolScript -AsJson | ConvertFrom-Json
$msbuild = $toolInfo.msbuild

if (-not $msbuild) {
    throw "MSBuild.exe를 찾지 못했습니다."
}

foreach ($platform in @('arm64', 'x64')) {
    & $msbuild $SolutionPath /p:Configuration=$Configuration /p:Platform=$platform `
        /p:AppxBundle=Always /p:UapAppxPackageBuildMode=SideloadOnly
    if ($LASTEXITCODE -ne 0) {
        throw "MSIX build failed for Platform=$platform (exit=$LASTEXITCODE)."
    }
}
