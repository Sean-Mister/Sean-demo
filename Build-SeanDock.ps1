param(
    [switch]$Launch,
    [switch]$TrayOnly
)

$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$sourceRoot = Join-Path $projectRoot 'native-rebuild'
$buildRoot = Join-Path $projectRoot 'build-artifacts\native-rebuild\release'
$runtimeRoot = Join-Path $projectRoot 'runtime'
$logPath = Join-Path $projectRoot 'build-artifacts\sean-dock-build.log'
$vsRoot = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'
$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$cmake = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'

if (!(Test-Path -LiteralPath $vcvars -PathType Leaf) -or !(Test-Path -LiteralPath $cmake -PathType Leaf)) {
    throw 'Visual Studio 2022 Build Tools and CMake are required to rebuild Sean_dock.'
}

New-Item -ItemType Directory -Force -Path (Split-Path $logPath) | Out-Null
Push-Location $sourceRoot
try {
    if (!(Test-Path -LiteralPath (Join-Path $buildRoot 'CMakeCache.txt'))) {
        $configure = 'call "{0}" >NUL && "{1}" --preset windows-release' -f $vcvars, $cmake
        & $env:ComSpec /d /c $configure *> $logPath
        if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed. See $logPath" }
    }
    $build = 'call "{0}" >NUL && "{1}" --build --preset windows-release --target LumeShell -j 6' -f $vcvars, $cmake
    & $env:ComSpec /d /c $build *> $logPath
    if ($LASTEXITCODE -ne 0) { throw "Sean_dock build failed. See $logPath" }
} finally {
    Pop-Location
}

if (Get-Process LumeShell -ErrorAction SilentlyContinue | Where-Object {
    $_.Path -eq (Join-Path $runtimeRoot 'LumeShell.exe')
}) {
    throw 'Close Sean_dock before replacing its runtime.'
}

Copy-Item -LiteralPath (Join-Path $buildRoot 'LumeShell.exe') -Destination (Join-Path $runtimeRoot 'LumeShell.exe') -Force
& robocopy.exe (Join-Path $buildRoot 'ui') (Join-Path $runtimeRoot 'ui') /MIR /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -gt 7) { throw 'Could not synchronize the built UI into the Sean_dock runtime.' }

if ($Launch) {
    if ($TrayOnly) {
        Start-Process -FilePath (Join-Path $runtimeRoot 'LumeShell.exe') -ArgumentList '--tray-only' -WorkingDirectory $runtimeRoot
    } else {
        Start-Process -FilePath (Join-Path $runtimeRoot 'LumeShell.exe') -WorkingDirectory $runtimeRoot
    }
}
