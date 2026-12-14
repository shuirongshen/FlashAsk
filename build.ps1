param([ValidateSet('Release','Debug')] [string]$Config = 'Release')
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'Install Visual Studio C++ Build Tools with the Windows SDK.' }
    $dev = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
    $build = "build\win64-$Config"
    & $env:ComSpec /d /c "call `"$dev`" -no_logo -arch=x64 -host_arch=x64 && chcp 65001 >nul && cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=$Config -DCMAKE_TRY_COMPILE_CONFIGURATION=Release && cmake --build $build --parallel 4 && ctest --test-dir $build --output-on-failure"
    if ($LASTEXITCODE -ne 0) { throw 'Build or tests failed.' }
} finally {
    Pop-Location
}
