$ErrorActionPreference = 'Stop'

$project = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'CMakeLists.txt') -Raw
$releaseVersion = [regex]::Match($project, '(?m)^project\(FlashAsk VERSION (\d+\.\d+\.\d+)\s').Groups[1].Value
if (!$releaseVersion) { throw 'Could not read the FlashAsk version from CMakeLists.txt.' }

& (Join-Path $PSScriptRoot 'build.ps1') -Config Release

$releaseName = "FlashAsk-$releaseVersion-win64-portable"
$releaseDir = Join-Path $PSScriptRoot 'build\release'
$bundleDir = Join-Path $releaseDir $releaseName
$zipPath = Join-Path $releaseDir "$releaseName.zip"
New-Item -ItemType Directory -Path $bundleDir -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'build\win64-Release\FlashAsk.exe') -Destination $bundleDir -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'LICENSE') -Destination $bundleDir -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'docs\THIRD_PARTY_LICENSES.md') -Destination $bundleDir -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'docs\PORTABLE.md') -Destination (Join-Path $bundleDir 'README.md') -Force

$files = 'FlashAsk.exe', 'README.md', 'LICENSE', 'THIRD_PARTY_LICENSES.md' |
    ForEach-Object { Join-Path $bundleDir $_ }
Compress-Archive -LiteralPath $files -DestinationPath $zipPath -CompressionLevel Optimal -Force
$sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$checksumsPath = Join-Path $releaseDir 'SHA256SUMS.txt'
Set-Content -LiteralPath $checksumsPath -Value "$sha256  $releaseName.zip" -Encoding ASCII
Write-Output $zipPath
Write-Output $checksumsPath
