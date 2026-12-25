@echo off
setlocal
cd /d "%~dp0"

if exist "app\StadiaRumbleApp.cs" if exist "app\build-app.ps1" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$exe = 'app\publish\StadiaRumble.exe'; $hashFile = 'app\publish\StadiaRumble.sha256'; $src = 'app\StadiaRumbleApp.cs'; $cur = (Get-FileHash -Path $src -Algorithm SHA256).Hash; $old = if (Test-Path $hashFile) { (Get-Content -Path $hashFile -Raw).Trim() } else { '' }; if (-not (Test-Path $exe) -or ($cur -ne $old)) { & 'app\build-app.ps1'; if ($LASTEXITCODE) { exit $LASTEXITCODE } }"
    if errorlevel 1 (
        echo.
        echo Failed to build StadiaRumble.exe. Check the messages above.
        pause
        exit /b 1
    )
)

if not exist "app\publish\StadiaRumble.exe" (
    echo.
    echo ERROR: Prebuilt app\publish\StadiaRumble.exe is missing, and source files ^(app\StadiaRumbleApp.cs / app\build-app.ps1^) are not present to build it.
    echo Please re-extract the complete release ZIP or clone the full source repository.
    pause
    exit /b 1
)

start "" "app\publish\StadiaRumble.exe" %*
