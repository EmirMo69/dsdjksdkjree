$ErrorActionPreference = "Stop"

$version = "1.08.003"
$installerName = "gnubg-1_08_003-20240428-setup.exe"
$installerUrl = "https://ftp.gnu.org/gnu/gnubg/$installerName"
$installerSha256 = "68CD01D92A99E6EC4BDB5F544C14ECBFCC7D9119AFB0D2AC189698B309E62D06"
$sourceName = "gnubg-release-1.08.003-sources.tar.gz"
$sourceUrl = "https://ftp.gnu.org/gnu/gnubg/$sourceName"
$tempRoot = Join-Path $env:RUNNER_TEMP "gnubg-$version"
$installerPath = Join-Path $tempRoot $installerName
$sourcePath = Join-Path $tempRoot $sourceName
$installDir = Join-Path $tempRoot "installed"
$resourceRoot = Join-Path $PSScriptRoot "..\src-tauri\resources"
$engineDir = Join-Path $resourceRoot "gnubg"
$licenseDir = Join-Path $resourceRoot "licenses\gnubg"

New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null
foreach ($directory in @($engineDir, $licenseDir)) {
  if (Test-Path $directory) {
    Get-ChildItem $directory -Force | Remove-Item -Recurse -Force
  }
  New-Item -ItemType Directory -Force -Path $directory | Out-Null
}
Write-Host "Downloading official GNU Backgammon $version Windows installer..."
Invoke-WebRequest -UseBasicParsing -Uri $installerUrl -OutFile $installerPath
$actualHash = (Get-FileHash -Path $installerPath -Algorithm SHA256).Hash
if ($actualHash -ne $installerSha256) {
  throw "GNUbg installer SHA256 mismatch. Expected $installerSha256, got $actualHash."
}

Write-Host "Installing GNUbg into a temporary staging directory..."
$arguments = @("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/DIR=$installDir")
$process = Start-Process -FilePath $installerPath -ArgumentList $arguments -Wait -PassThru
if ($process.ExitCode -ne 0) {
  throw "GNUbg installer failed with exit code $($process.ExitCode)."
}
$cli = Join-Path $installDir "gnubg-cli.exe"
if (!(Test-Path $cli -PathType Leaf)) {
  Get-ChildItem $installDir -Recurse | Select-Object FullName
  throw "Official GNUbg installer did not produce gnubg-cli.exe."
}
Push-Location $installDir
try {
  $versionOutput = & ".\gnubg-cli.exe" --version 2>&1
  $versionExit = $LASTEXITCODE
} finally {
  Pop-Location
}
if ($versionExit -ne 0) {
  throw "Staged GNUbg CLI failed its --version check: $versionOutput"
}
Write-Host "Verified GNUbg CLI: $versionOutput"
Copy-Item (Join-Path $installDir "*") $engineDir -Recurse -Force
if (!(Test-Path (Join-Path $engineDir "gnubg-cli.exe") -PathType Leaf)) {
  throw "GNUbg CLI was not copied into the Tauri resource staging folder."
}

Write-Host "Downloading corresponding GNU Backgammon source archive for GPL compliance..."
Invoke-WebRequest -UseBasicParsing -Uri $sourceUrl -OutFile $sourcePath
Copy-Item $sourcePath (Join-Path $licenseDir $sourceName) -Force
$copying = Join-Path $tempRoot "COPYING"
$copyingEntry = & tar.exe -tzf $sourcePath |
  Where-Object { $_ -match '(^|/)COPYING
Copy-Item $copying (Join-Path $licenseDir "COPYING") -Force
@"
GNU Backgammon $version
Windows binaries: official GNU FTP installer
Corresponding source: $sourceName
Source URL: $sourceUrl
License: GNU General Public License, version 3 or later.
The complete corresponding source archive and COPYING text are included alongside this application.
"@ | Set-Content -Path (Join-Path $licenseDir "NOTICE.txt") -Encoding utf8

Write-Host "Staged GNUbg CLI and corresponding source archive."
Get-Item (Join-Path $engineDir "gnubg-cli.exe"), (Join-Path $licenseDir $sourceName) |
  Select-Object FullName, Length
 } |
  Select-Object -First 1
if (!$copyingEntry) {
  throw "The GNUbg source archive does not contain a COPYING license file."
}
& tar.exe -xOf $sourcePath $copyingEntry | Set-Content -Path $copying -Encoding utf8
if ($LASTEXITCODE -ne 0 -or !(Test-Path $copying -PathType Leaf) -or (Get-Item $copying).Length -lt 1000) {
  throw "Could not extract GNUbg's GPL license text from the corresponding source archive."
}
Copy-Item $copying (Join-Path $licenseDir "COPYING") -Force
@"
GNU Backgammon $version
Windows binaries: official GNU FTP installer
Corresponding source: $sourceName
Source URL: $sourceUrl
License: GNU General Public License, version 3 or later.
The complete corresponding source archive and COPYING text are included alongside this application.
"@ | Set-Content -Path (Join-Path $licenseDir "NOTICE.txt") -Encoding utf8

Write-Host "Staged GNUbg CLI and corresponding source archive."
Get-Item (Join-Path $engineDir "gnubg-cli.exe"), (Join-Path $licenseDir $sourceName) |
  Select-Object FullName, Length
