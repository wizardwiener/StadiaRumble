@echo off
setlocal
cd /d "%~dp0"

title Stadia Rumble setup

echo.
echo   Stadia Rumble - setup and diagnostics
echo.
choice /C 123 /N /M "1 - Install or update   2 - Remove   3 - Open StadiaRumble App   [1/2/3]: "
if errorlevel 3 goto openapp
if errorlevel 2 goto remove

echo.
set "HAS_PKG="
set "BUILT_NOW="
if exist "driver\pkg\winstadia.dll" if exist "driver\pkg\winstadia.inf" set "HAS_PKG=1"
if exist "driver\out\pkg\winstadia.dll" if exist "driver\out\pkg\winstadia.inf" set "HAS_PKG=1"

if not defined HAS_PKG (
    if not exist "driver\build.ps1" (
        echo ERROR: Prebuilt driver package ^(driver\pkg\winstadia.dll^) is missing and driver\build.ps1 is not included in this binary release.
        echo Please re-extract the complete release archive or clone the full source repository.
        pause
        exit /b 1
    )
    set "BUILT_NOW=1"
    echo Building the latest driver...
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

if defined BUILT_NOW (
    if exist ".toolchain" rmdir /s /q ".toolchain"
    if exist ".wdk" rmdir /s /q ".wdk"
)
exit /b 0

:remove
echo.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "driver\install.ps1" -Uninstall -Pause
if errorlevel 1 (
    echo.
    echo UNINSTALL FAILED. Check driver\install.log or driver\out\install.log.
    pause
    exit /b 1
)
exit /b 0

:openapp
call "StadiaRumble.bat"
exit /b %errorlevel%
