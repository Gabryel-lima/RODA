@echo off
rem roda-check.cmd - RODA portable check for Windows (D-036). READ-ONLY: it installs nothing, changes no setting,
rem and needs no administrator. It runs roda.exe against this PC and the target machine and writes everything
rem into ONE file next to this script: roda-report-<date>-<time>.txt (bring that file back).
rem Usage: roda-check.cmd [HOST:PORT]     default target: 192.168.50.1:7700 (the desktop on the direct cable)
setlocal EnableDelayedExpansion
cd /d "%~dp0"
set "REMOTE=%~1"
if "%REMOTE%"=="" set "REMOTE=192.168.50.1:7700"
for /f "tokens=1 delims=:" %%h in ("%REMOTE%") do set "HOST=%%h"
for /f %%i in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss" 2^>nul') do set "STAMP=%%i"
if "%STAMP%"=="" set "STAMP=now"
set "OUT=roda-report-%STAMP%.txt"
(
  echo == roda-check  date=%STAMP%  target=%REMOTE%
  echo == system
  ver
  echo == roda.exe --version
  roda.exe --version
  echo rc=!errorlevel!
  echo == local devices: roda.exe info
  roda.exe info
  echo rc=!errorlevel!
  echo == network addresses ^(read-only^)
  netsh interface ipv4 show addresses
  echo == ping %HOST%
  ping -n 2 %HOST%
  echo rc=!errorlevel!
  if not exist roda.key (
    echo == SKIPPED remote steps: roda.key not found next to roda.exe: before this, copy the same key the target uses ^(the target only accepts peers that prove they hold it^)
  ) else (
    echo == remote devices: roda.exe --remote %REMOTE% --key-file roda.key info
    roda.exe --remote %REMOTE% --key-file roda.key info
    echo rc=!errorlevel!
    echo == remote selftest
    roda.exe --remote %REMOTE% --key-file roda.key selftest
    echo rc=!errorlevel!
    echo == remote bench of the first remote GPU ^(remote:1 on the usual desktop^)
    roda.exe --remote %REMOTE% --key-file roda.key bench --device remote:1 --repeat 5
    echo rc=!errorlevel!
  )
  echo == end
) > "%OUT%" 2>&1
type "%OUT%"
echo.
echo Report saved: %~dp0%OUT%
echo If this PC has no 192.168.50.x address above, give the cable port a fixed address ONCE, in a
echo "Command Prompt (Administrator)" (replace Ethernet with the adapter name shown above):
echo     netsh interface ipv4 set address name="Ethernet" static 192.168.50.2 255.255.255.0
echo Undo later with:
echo     netsh interface ipv4 set address name="Ethernet" dhcp
endlocal
