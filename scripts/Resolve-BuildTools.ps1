param(
    [switch]$AsJson
)

$ErrorActionPreference = "Stop"

function Find-VsRoot {
    $vswhereCandidates = @(
        "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe",
        "C:\Program Files\Microsoft Visual Studio\Installer\vswhere.exe"
    )
    foreach ($vswherePath in $vswhereCandidates) {
        if (Test-Path $vswherePath) {
            $detected = & $vswherePath -latest -products * -requires Microsoft.Component.MSBuild -property installationPath
            if ($LASTEXITCODE -eq 0 -and $detected) {
                return $detected.Trim()
            }
        }
    }

    $roots = @(
        "C:\Program Files\Microsoft Visual Studio",
        "C:\Program Files (x86)\Microsoft Visual Studio",
        "C:\BuildTools",
        "C:\VS"
    )

    $editions = @("BuildTools", "Community", "Professional", "Enterprise", "Preview")
    $versions = @("2022", "2019")

    foreach ($root in $roots) {
        if ($root -in @("C:\BuildTools", "C:\VS")) {
            if (Test-Path $root) {
                return $root
            }
            continue
        }
        foreach ($version in $versions) {
            foreach ($edition in $editions) {
                $candidate = Join-Path $root "$version\$edition"
                if (Test-Path $candidate) {
                    return $candidate
                }
            }
        }
    }

    return $null
}

function Resolve-ToolPath {
    param(
        [string[]]$Candidates
    )
    foreach ($path in $Candidates) {
        if (Test-Path $path) {
            return $path
        }
    }
    return $null
}

$vsRoot = Find-VsRoot
if (-not $vsRoot) {
    throw "Visual Studio Build Tools 경로를 찾지 못했습니다."
}

$msbuild = Resolve-ToolPath @(
    (Join-Path $vsRoot "MSBuild\Current\Bin\MSBuild.exe"),
    (Join-Path $vsRoot "MSBuild\15.0\Bin\MSBuild.exe")
)

$cmake = Resolve-ToolPath @(
    (Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
    "C:\Program Files\CMake\bin\cmake.exe"
)

$result = [ordered]@{
    vsRoot = $vsRoot
    msbuild = $msbuild
    cmake = $cmake
}

if (-not $msbuild) {
    throw "MSBuild.exe를 찾지 못했습니다."
}

if ($AsJson) {
    $result | ConvertTo-Json -Compress
} else {
    "vsRoot=$($result.vsRoot)"
    "msbuild=$($result.msbuild)"
    "cmake=$($result.cmake)"
}
