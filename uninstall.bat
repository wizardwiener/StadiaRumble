@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul
title StadiaRumble - Uninstall Driver
for %%I in ("%~dp0.") do set "SR_ROOT=%%~fI"

fltmc >nul 2>&1
if errorlevel 1 (
    echo Administrator permission is required to uninstall the driver.
    set "SR_SELF=%~f0"
    powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "try { $p = Start-Process -FilePath $env:SR_SELF -Verb RunAs -Wait -PassThru; exit $p.ExitCode } catch { $code = $_.Exception.HResult -band 0xFFFF; if ($code -eq 1223) { exit 1223 } else { Write-Host $_.Exception.Message; exit 1 } }"
    set "ELEVATE_RESULT=%errorlevel%"
    if "%ELEVATE_RESULT%"=="1223" echo Administrator permission was cancelled. No changes were made.
    if not "%ELEVATE_RESULT%"=="0" if not "%ELEVATE_RESULT%"=="1223" echo Could not elevate automatically. Right-click uninstall.bat and choose Run as administrator.
    echo.
    if not defined SR_SKIP_PAUSE pause
    exit /b %ELEVATE_RESULT%
)

if not exist "%SR_ROOT%\driver\install.ps1" (
    echo ERROR: driver\install.ps1 was not found.
    echo.
    if not defined SR_SKIP_PAUSE pause
    exit /b 1
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SR_ROOT%\driver\install.ps1" -Uninstall -Pause
if errorlevel 1 (
    echo.
    echo UNINSTALL FAILED. Check driver\install.log or driver\out\install.log.
    if not defined SR_SKIP_PAUSE pause
    exit /b 1
)
exit /b 0
