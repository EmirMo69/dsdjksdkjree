param(
  [Parameter(Mandatory = $true)]
  [string]$InstallerPath
)

$ErrorActionPreference = "Stop"
$installer = (Resolve-Path $InstallerPath).Path
$installDir = Join-Path $env:LOCALAPPDATA "Backgammon Studio"
$app = $null
$installedExe = $null
$uninstaller = $null
$webViewProfile = Join-Path $env:TEMP "BackgammonStudio-WebView2-$PID"

try {
  if (Test-Path $installDir) {
    Remove-Item $installDir -Recurse -Force
  }

  $install = Start-Process -FilePath $installer -ArgumentList "/S" -Wait -PassThru
  if ($install.ExitCode -ne 0) {
    throw "Silent installer failed with exit code $($install.ExitCode)."
  }
  if (!(Test-Path $installDir)) {
    throw "Installer did not create its default per-user installation directory."
  }

  $installedExe = Get-ChildItem $installDir -Filter "*.exe" -Recurse |
    Where-Object { $_.Name -match "backgammon" } |
    Select-Object -First 1
  if (!$installedExe) {
    Get-ChildItem $installDir -Recurse | Select-Object FullName
    throw "Installed Backgammon executable was not found."
  }

  New-Item -ItemType Directory -Force -Path $webViewProfile | Out-Null
  $env:WEBVIEW2_USER_DATA_FOLDER = $webViewProfile
  $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $listener.Start()
  $debugPort = $listener.LocalEndpoint.Port
  $listener.Stop()
  $env:TAURI_SMOKE_DEBUG_PORT = "$debugPort"
  $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = "--remote-debugging-port=$debugPort --remote-allow-origins=*"
  Write-Host "WebView2 smoke CDP port: $debugPort"
  Write-Host "Smoke process integrity: medium (required by current WebView2 runtime policy)."

  $app = Start-Process -FilePath $installedExe.FullName -PassThru
  Start-Sleep -Seconds 5
  Write-Host "WEBVIEW2_USER_DATA_FOLDER=$env:WEBVIEW2_USER_DATA_FOLDER"
  Write-Host "WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS"

  $webViewProcesses = Get-CimInstance Win32_Process |
    Where-Object {
      $_.Name -eq "msedgewebview2.exe" -and
      $_.CommandLine -like "*$webViewProfile*"
    }
  if (!$webViewProcesses) {
    throw "Installed app did not create a WebView2 process in its isolated profile."
  }
  $webViewProcesses | Select-Object ProcessId, ParentProcessId, CommandLine | Format-List
  if (!(($webViewProcesses | Where-Object {
    $_.CommandLine -match "--remote-debugging-port=$debugPort"
  }))) {
    throw "WebView2 child process did not inherit requested remote-debugging port $debugPort."
  }

  & node (Join-Path $PSScriptRoot "tauri-offline-smoke.mjs")
  if ($LASTEXITCODE -ne 0) {
    throw "Installed Tauri offline HedgeHog smoke test failed."
  }

  $app.Refresh()
  if ($app.HasExited) {
    throw "Installed app exited during offline engine smoke test."
  }
  Write-Host "Installed app stayed alive after offline HedgeHog analysis."
}
finally {
  Remove-Item Env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS -ErrorAction SilentlyContinue
  Remove-Item Env:WEBVIEW2_USER_DATA_FOLDER -ErrorAction SilentlyContinue
  Remove-Item Env:TAURI_SMOKE_DEBUG_PORT -ErrorAction SilentlyContinue

  if ($app) {
    try {
      $app.Refresh()
      if (!$app.HasExited) {
        Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue
      }
    } catch {}
  }

  if (Test-Path $installDir) {
    $uninstaller = Get-ChildItem $installDir -Filter "uninstall.exe" -Recurse |
      Select-Object -First 1
    if ($uninstaller) {
      $uninstall = Start-Process -FilePath $uninstaller.FullName -ArgumentList "/S" -Wait -PassThru
      if ($uninstall.ExitCode -ne 0) {
        throw "Silent uninstall failed with exit code $($uninstall.ExitCode)."
      }
      if ($installedExe -and (Test-Path $installedExe.FullName)) {
        throw "Application executable remained after uninstall."
      }
      Write-Host "Installed app uninstalled successfully."
    } else {
      throw "Installed NSIS uninstaller was not found."
    }
  }

  Remove-Item $webViewProfile -Recurse -Force -ErrorAction SilentlyContinue
}
