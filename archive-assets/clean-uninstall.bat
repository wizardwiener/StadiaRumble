@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul
title StadiaRumble - Clean Uninstall and Reset
for %%I in ("%~dp0.") do set "SR_ROOT=%%~fI"

set "SR_EXTRA_ARGS="
if /i "%~1"=="/y" set "SR_EXTRA_ARGS=-Yes"
if /i "%~1"=="-y" set "SR_EXTRA_ARGS=-Yes"
if /i "%~1"=="-Yes" set "SR_EXTRA_ARGS=-Yes"

fltmc >nul 2>&1
if errorlevel 1 (
    echo Administrator permission is required. Windows will ask for confirmation.
    set "SR_SELF=%~f0"
    powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "try { $fp = $env:SR_SELF; $arg = $env:SR_EXTRA_ARGS; if ($arg) { $p = Start-Process -FilePath $fp -ArgumentList $arg -Verb RunAs -Wait -PassThru } else { $p = Start-Process -FilePath $fp -Verb RunAs -Wait -PassThru }; exit $p.ExitCode } catch { $code = $_.Exception.HResult -band 0xFFFF; if ($code -eq 1223) { exit 1223 } else { Write-Host $_.Exception.Message; exit 1 } }"
    set "ELEVATE_RESULT=%errorlevel%"
    if "%ELEVATE_RESULT%"=="1223" echo Administrator permission was cancelled. No changes were made.
    if not "%ELEVATE_RESULT%"=="0" if not "%ELEVATE_RESULT%"=="1223" echo Could not start the elevated process. Right-click clean-uninstall.bat and choose Run as administrator.
    echo.
    if not defined SR_SKIP_PAUSE pause
    exit /b %ELEVATE_RESULT%
)

if not exist "%SR_ROOT%\driver\clean-uninstall.ps1" (
    echo ERROR: driver\clean-uninstall.ps1 was not found.
    echo.
    if not defined SR_SKIP_PAUSE pause
    exit /b 1
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SR_ROOT%\driver\clean-uninstall.ps1" -Root "%SR_ROOT%" %SR_EXTRA_ARGS%
set "SR_RESULT=%errorlevel%"
if "%SR_RESULT%"=="2" (
    echo.
    echo Clean uninstall cancelled. No changes were made.
) else if not "%SR_RESULT%"=="0" (
    echo.
    echo ERROR: Clean uninstall did not complete. Read the error above.
)
echo.
if not defined SR_SKIP_PAUSE pause
exit /b %SR_RESULT%
