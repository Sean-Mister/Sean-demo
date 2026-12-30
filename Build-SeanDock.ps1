param(
    [string]$BuildRoot = '',
    [string]$OldRuntime = '',
    [string]$StagePath = '',
    [string]$Version = '1.2.0',
    [switch]$Installer
)

$ErrorActionPreference = 'Stop'
$sourceRoot = Join-Path $PSScriptRoot 'native-rebuild'
if (!$BuildRoot) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $bytes = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($PSScriptRoot))
    $token = ([BitConverter]::ToString($bytes) -replace '-', '').Substring(0, 8)
    $BuildRoot = "C:\sd-$token"
}
if (!$OldRuntime) { $OldRuntime = Join-Path $PSScriptRoot 'runtime' }
if (!$StagePath) { $StagePath = Join-Path $PSScriptRoot "dist\stage-$Version" }
$buildRoot = [IO.Path]::GetFullPath($BuildRoot)
$stageRoot = [IO.Path]::GetFullPath($StagePath)
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (!(Test-Path -LiteralPath $vcvars) -or !(Test-Path -LiteralPath $cmake)) {
    throw 'Visual Studio 2022 Build Tools and CMake are required.'
}
if (Test-Path -LiteralPath $stageRoot) {
    throw "Stage already exists: $stageRoot. Supply a fresh -StagePath."
}
$configure = 'call "{0}" >NUL && "{1}" -S "{2}" -B "{3}" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLUME_BUILD_SETTINGS_SHELL_ONLY=ON' -f $vcvars,$cmake,$sourceRoot,$buildRoot
& $env:ComSpec /d /c $configure
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
$build = 'call "{0}" >NUL && "{1}" --build "{2}" -j 6' -f $vcvars,$cmake,$buildRoot
& $env:ComSpec /d /c $build
if ($LASTEXITCODE -ne 0) { throw 'Sean_dock build failed.' }
& python (Join-Path $sourceRoot 'packaging\stage-sean-demo.py') $OldRuntime $buildRoot $stageRoot
if ($LASTEXITCODE -ne 0) { throw 'Runtime staging failed.' }
if ($Installer) {
    $iscc = Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'
    if (!(Test-Path -LiteralPath $iscc)) { throw "Inno Setup compiler missing: $iscc" }
    $output = Join-Path $PSScriptRoot 'dist'
    & $iscc "/DSourceDir=$stageRoot" "/DOutputDir=$output" "/DSeanVersion=$Version" (Join-Path $sourceRoot 'packaging\SeanDemoSetup.iss')
    if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
}
Write-Host "Built Sean-demo $Version`: $stageRoot"
