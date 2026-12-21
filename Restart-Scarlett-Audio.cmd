@echo off
setlocal
title Restart Scarlett 2i2 and Windows Audio
echo Close Resonance, Focusrite Control 2 and any apps using the interface.
echo This will interrupt audio briefly. No settings will be reset.
echo.
set "SCARLETT_PREVIEW="
if /i "%~1"=="preview" set "SCARLETT_PREVIEW=1"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference = 'Stop';" ^
  "$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator);" ^
  "$tool = Join-Path $env:SystemRoot 'System32\pnputil.exe';" ^
  "$device = 'USB\VID_1235&PID_8219';" ^
  "$deps = @(Get-Service -Name Audiosrv -DependentServices | Where-Object Status -eq Running | Select-Object -ExpandProperty Name);" ^
  "if ($env:SCARLETT_PREVIEW) { Write-Host 'Preview only. Running dependent services:' $deps; & $tool /enum-devices /connected /deviceid $device; exit 0 };" ^
  "if (!$admin) { Write-Host 'Right-click this file and select Run as administrator. Nothing was changed.'; exit 1 };" ^
  "$apps = Get-Process -Name 'resonance','Focusrite Control 2','Scarlett-Check' -ErrorAction SilentlyContinue;" ^
  "if ($apps) { Write-Host 'Still open:' $apps.ProcessName; Write-Host 'Close these apps and try again.'; exit 1 };" ^
  "$failed = $false;" ^
  "try {" ^
  "  Write-Host 'Stopping Windows Audio...';" ^
  "  Stop-Service -Name Audiosrv -Force;" ^
  "  (Get-Service Audiosrv).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(15));" ^
  "  Write-Host 'Restarting the connected Scarlett 2i2 4th Gen...';" ^
  "  $result = & $tool /restart-device /deviceid $device /connected;" ^
  "  $code = $LASTEXITCODE; $result | Out-Host;" ^
  "  if ($code -ne 0 -or !($result -match 'Device restarted successfully|Successfully restarted device')) { $failed = $true; Write-Warning 'Device restart not confirmed. Check the Windows messages above.' };" ^
  "} catch { $failed = $true; Write-Warning $_.Exception.Message } finally {" ^
  "  foreach ($name in (@('Audiosrv') + $deps)) {" ^
  "    try {" ^
  "      $service = Get-Service -Name $name;" ^
  "      if ($service.Status -eq 'StopPending') { $service.WaitForStatus('Stopped',[TimeSpan]::FromSeconds(15)) };" ^
  "      Start-Service -Name $name;" ^
  "      (Get-Service $name).WaitForStatus('Running',[TimeSpan]::FromSeconds(15));" ^
  "      Write-Host $name 'is running.';" ^
  "    } catch { $failed = $true; Write-Warning ($name + ' - ' + $_.Exception.Message) }" ^
  "  }" ^
  "};" ^
  "& $tool /enum-devices /connected /deviceid $device;" ^
  "if ($failed) { exit 1 }; Write-Host 'Restart complete. Check the Scarlett input in Focusrite Control 2.'"
set "RESULT=%ERRORLEVEL%"
if not defined SCARLETT_PREVIEW pause
exit /b %RESULT%
