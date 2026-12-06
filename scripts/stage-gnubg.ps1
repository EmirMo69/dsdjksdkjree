$ErrorActionPreference = "Stop"

# GNU Backgammon is installed only on the CI runner for integration tests.
# It is deliberately not copied into Tauri resources or the distributable installer.
$version = "1.08.003"
$installerName = "gnubg-1_08_003-20240428-setup.exe"
$installerUrl = "https://ftp.gnu.org/gnu/gnubg/$installerName"
$installerSha256 = "68CD01D92A99E6EC4BDB5F544C14ECBFCC7D9119AFB0D2AC189698B309E62D06"
$tempRoot = Join-Path $env:RUNNER_TEMP "gnubg-$version"
$installerPath = Join-Path $tempRoot $installerName
$installDir = Join-Path $tempRoot "installed"

New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

Write-Host "Downloading official GNU Backgammon $version Windows installer for CI tests only..."
$downloadAttempts = 4
for ($attempt = 1; $attempt -le $downloadAttempts; $attempt++) {
  try {
    if (Test-Path $installerPath) {
      Remove-Item -Force $installerPath
    }
    Invoke-WebRequest -UseBasicParsing -Uri $installerUrl -OutFile $installerPath -TimeoutSec 90
    if (!(Test-Path $installerPath -PathType Leaf) -or (Get-Item $installerPath).Length -le 0) {
      throw "GNUbg installer download produced no file."
    }
    break
  } catch {
    if ($attempt -ge $downloadAttempts) {
      throw "Unable to download official GNUbg installer after $downloadAttempts attempts: $($_.Exception.Message)"
    }
    $delaySeconds = [Math]::Min(30, 5 * [Math]::Pow(2, $attempt - 1))
    Write-Warning "GNUbg download attempt $attempt/$downloadAttempts failed: $($_.Exception.Message). Retrying in $delaySeconds seconds..."
    Start-Sleep -Seconds $delaySeconds
  }
}
$actualHash = (Get-FileHash -Path $installerPath -Algorithm SHA256).Hash
if ($actualHash -ne $installerSha256) {
  throw "GNUbg installer SHA256 mismatch. Expected $installerSha256, got $actualHash."
}

Write-Host "Installing GNUbg into a temporary CI-only directory..."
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

# Make the temporary installation available to subsequent CI steps without
# adding any GNUbg files to the application bundle.
if ($env:GITHUB_PATH) {
  Add-Content -Path $env:GITHUB_PATH -Value $installDir
}
if ($env:GITHUB_ENV) {
  Add-Content -Path $env:GITHUB_ENV -Value "GNUBG_TEST_EXECUTABLE=$cli"
}
Write-Host "GNUbg is ready for CI integration tests only: $cli"
Get-Item $cli | Select-Object FullName, Length
