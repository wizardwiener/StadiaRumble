@echo off
setlocal
cd /d "%~dp0"

set "HAS_DRV_PKG="
if exist "driver\pkg\winstadia.dll" if exist "driver\pkg\winstadia.inf" set "HAS_DRV_PKG=1"
if exist "driver\out\pkg\winstadia.dll" if exist "driver\out\pkg\winstadia.inf" set "HAS_DRV_PKG=1"

set "HAS_DRV_SRC="
if exist "driver\build.ps1" if exist "driver\winstadia.c" set "HAS_DRV_SRC=1"

set "NEED_BUILD="
if not defined HAS_DRV_PKG set "NEED_BUILD=1"

if not defined NEED_BUILD if defined HAS_DRV_SRC (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$dll = if (Test-Path 'driver\out\pkg\winstadia.dll') { Get-Item 'driver\out\pkg\winstadia.dll' } else { Get-Item 'driver\pkg\winstadia.dll' }; $newer = Get-ChildItem 'driver' -Include *.c,*.cpp,*.h -Recurse | Where-Object { $_.LastWriteTimeUtc -gt $dll.LastWriteTimeUtc }; if ($newer) { exit 2 }"
    if errorlevel 2 set "NEED_BUILD=1"
)

if defined NEED_BUILD (
    if not defined HAS_DRV_SRC (
        echo.
        echo ERROR: Prebuilt driver package ^(driver\pkg\winstadia.dll^) is missing and driver\build.ps1 is not included in this binary release.
        echo Please re-extract the complete release archive or clone the full source repository.
        pause
        exit /b 1
    )
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "driver\build.ps1"
    if errorlevel 1 (
        echo.
        echo BUILD FAILED. Check the messages above.
        pause
        exit /b 1
    )
)

if exist "app\build-app.ps1" if exist "app\StadiaRumbleApp.cs" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "app\build-app.ps1"
    if errorlevel 1 (
        echo.
        echo Warning: StadiaRumble.exe build failed, continuing driver install...
    )
) else (
    if not exist "app\publish\StadiaRumble.exe" (
        echo.
        echo Warning: Prebuilt app\publish\StadiaRumble.exe was not found and app\build-app.ps1 / app\StadiaRumbleApp.cs are omitted from this binary release. Continuing driver install...
    )
)

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "driver\install.ps1" -Pause
if errorlevel 1 (
    echo.
    echo INSTALL FAILED. Check driver\install.log or driver\out\install.log.
    pause
    exit /b 1
)

if defined NEED_BUILD (
    if exist ".toolchain" rmdir /s /q ".toolchain"
    if exist ".wdk" rmdir /s /q ".wdk"
)
