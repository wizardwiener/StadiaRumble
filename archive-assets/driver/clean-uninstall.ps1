[CmdletBinding()]
param(
    [Parameter(Mandatory=$false)]
    [string]$Root = "",
    [Parameter(Mandatory=$false)]
    [switch]$Yes
)

$ErrorActionPreference = "Stop"
if (-not $Root) {
    $Root = (Resolve-Path "$PSScriptRoot\..").Path
}

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  StadiaRumble - Clean Uninstall & Full Reset" -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan

if (-not $Yes) {
    $confirm = Read-Host "This will stop StadiaRumble, completely remove all winstadia driver packages, legacy filters, and old build caches (then you can run install.bat). Continue? (Y/N)"
    if ($confirm -notmatch '^[yY]') {
        Write-Host "Cancelled." -ForegroundColor Yellow
        exit 2
    }
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = [Security.Principal.WindowsBuiltInRole]::Administrator
if (-not ([Security.Principal.WindowsPrincipal]$identity).IsInRole($admin)) {
    Write-Host "Requesting Administrator permissions..." -ForegroundColor Yellow
    $argList = @('-NoLogo', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Root', "`"$Root`"")
    if ($Yes) { $argList += '-Yes' }
    $proc = Start-Process powershell.exe -Verb RunAs -Wait -PassThru -ArgumentList $argList
    exit $proc.ExitCode
}

function Get-InstalledWinstadiaPackages {
    @(
        Get-ChildItem "$env:windir\INF\oem*.inf" -ErrorAction SilentlyContinue |
            Where-Object { Select-String -Path $_.FullName -Pattern 'winstadia\.dll' -Quiet }
    )
}

function Remove-StadiaSigningTrust {
    $certSubject = 'CN=Stadia Rumble driver signing'
    foreach ($store in @('Root', 'TrustedPublisher')) {
        Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq $certSubject } |
            Remove-Item -ErrorAction SilentlyContinue
    }
}

try {
    Write-Host "[1/3] Stopping StadiaRumble, clearing legacy upper filters & pending state..." -ForegroundColor DarkCyan
    Get-Process -Name "StadiaRumble", "winstadia" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300

    $hidClassKey = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\{745a17a0-74d3-11d0-b6fe-00a0c90f57da}"
    if (Test-Path $hidClassKey) {
        $filters = Get-ItemProperty -Path $hidClassKey -Name "UpperFilters" -ErrorAction SilentlyContinue | Select-Object -ExpandProperty UpperFilters -ErrorAction SilentlyContinue
        if ($filters -contains "xinputhid") {
            $newFilters = @($filters | Where-Object { $_ -ne "xinputhid" })
            Set-ItemProperty -Path $hidClassKey -Name "UpperFilters" -Value $newFilters
            Write-Host "Removed xinputhid from HIDClass UpperFilters." -ForegroundColor Green
        }
    }

    $appRegKey = "HKCU:\Software\StadiaRumble"
    if (Test-Path $appRegKey) {
        foreach ($prop in @('PendingReEnableBlePnpId', 'PendingReEnableAdapterRadioId', 'PreferredBrowser', 'PreferredSlot', 'Win10TrayAutoStartMode', 'Win10TrayDelaySec', 'Win10TrayNotifyMode', 'Win10TrayNotifyShown', 'Win10TrayAlwaysVisible', 'MouseBackBtn', 'MouseForwardBtn')) {
            Remove-ItemProperty -Path $appRegKey -Name $prop -ErrorAction SilentlyContinue
        }
    }

    $runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
    if (Test-Path $runKey) {
        foreach ($runProp in @('StadiaRumbleWin10Bridge', 'StadiaRumble')) {
            Remove-ItemProperty -Path $runKey -Name $runProp -ErrorAction SilentlyContinue
        }
    }

    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "SilentlyContinue"
    try {
        $null = schtasks.exe /Query /TN "StadiaRumbleWin10Bridge" 2>&1
        if ($LASTEXITCODE -eq 0) {
            $null = schtasks.exe /Delete /F /TN "StadiaRumbleWin10Bridge" 2>&1
            if ($LASTEXITCODE -eq 0) {
                Write-Host "Removed scheduled task StadiaRumbleWin10Bridge." -ForegroundColor Green
            }
        }
    } catch { }
    finally {
        $ErrorActionPreference = $prevEap
        $global:LASTEXITCODE = 0
    }

    Write-Host "[2/3] Removing all winstadia driver packages & local signing trust..." -ForegroundColor DarkCyan
    $installScript = Join-Path $Root "driver\install.ps1"
    $oldPkgs = @(Get-InstalledWinstadiaPackages)
    if ($oldPkgs.Count -gt 0) {
        Write-Host "Found $($oldPkgs.Count) installed winstadia package(s): $($oldPkgs.Name -join ', ')" -ForegroundColor Gray
    } else {
        Write-Host "No installed winstadia packages found in Driver Store." -ForegroundColor Gray
    }

    $devs = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
        $_.InstanceId -match '^(USB\\VID_18D1&PID_9400&MI_01\\|BTHLEDevice\\.*VID&0218D1_PID&9400)' -and
        $_.Status -eq 'OK'
    })
    $disabledByUs = @()
    foreach ($d in $devs) {
        $global:LASTEXITCODE = 0
        pnputil /disable-device "$($d.InstanceId)" | Out-Null
        if ($LASTEXITCODE -eq 0) {
            $disabledByUs += $d.InstanceId
        }
    }

    try {
        # First run official uninstall script if available
        if (Test-Path $installScript) {
            $global:LASTEXITCODE = 0
            & $installScript -Uninstall
            $unExit = $LASTEXITCODE
            if ($unExit -ne 0) {
                Write-Host "Note: install.ps1 -Uninstall exited with code $unExit; continuing forced driver store cleanup..." -ForegroundColor Yellow
            }
        }

        # Ensure zero stale oem*.inf winstadia packages remain in Driver Store
        $remaining = @(Get-InstalledWinstadiaPackages)
        foreach ($pkg in $remaining) {
            Write-Host "Force-deleting stale driver package: $($pkg.Name)" -ForegroundColor Yellow
            $global:LASTEXITCODE = 0
            pnputil /delete-driver $pkg.Name /uninstall /force
            $delCode = $LASTEXITCODE
            if ($delCode -ne 0 -and $delCode -ne 3010) {
                throw "Failed to remove old driver package $($pkg.Name) (exit code $delCode)."
            }
        }

        Remove-StadiaSigningTrust
    }
    finally {
        # Re-enable only parent Stadia nodes that this script disabled so inbox Windows HID takes over cleanly
        if ($disabledByUs.Count -gt 0) {
            foreach ($instId in $disabledByUs) {
                $global:LASTEXITCODE = 0
                pnputil /enable-device "$instId" | Out-Null
            }
            Start-Sleep -Milliseconds 600
        }
        $global:LASTEXITCODE = 0
        pnputil /scan-devices | Out-Null
    }

    # Re-verify removal
    $afterClean = @(Get-InstalledWinstadiaPackages)
    if ($afterClean.Count -gt 0) {
        Write-Host "WARNING: Some driver packages are still listed (reboot may be required): $($afterClean.Name -join ', ')" -ForegroundColor Yellow
    } else {
        Write-Host "All winstadia driver packages completely removed (0 remaining)." -ForegroundColor Green
    }

    Write-Host "[3/3] Cleaning old local build caches & logs..." -ForegroundColor DarkCyan
    $cleanedPaths = @()
    foreach ($relDir in @('.toolchain', '.wdk')) {
        $fullDir = Join-Path $Root $relDir
        if (Test-Path $fullDir) {
            Remove-Item -Path $fullDir -Recurse -Force -ErrorAction SilentlyContinue
            $cleanedPaths += $relDir
        }
    }
    if (Test-Path (Join-Path $Root 'driver\build.ps1')) {
        $drvOut = Join-Path $Root 'driver\out'
        if (Test-Path $drvOut) {
            Remove-Item -Path $drvOut -Recurse -Force -ErrorAction SilentlyContinue
            $cleanedPaths += 'driver\out'
        }
    }
    if (Test-Path (Join-Path $Root 'app\build-app.ps1')) {
        $appPub = Join-Path $Root 'app\publish'
        if (Test-Path $appPub) {
            Remove-Item -Path $appPub -Recurse -Force -ErrorAction SilentlyContinue
            $cleanedPaths += 'app\publish'
        }
    }
    foreach ($logRel in @('driver\install.log', 'driver\out\install.log')) {
        $logFull = Join-Path $Root $logRel
        if (Test-Path $logFull) {
            Remove-Item -Path $logFull -Force -ErrorAction SilentlyContinue
            $cleanedPaths += $logRel
        }
    }
    if ($cleanedPaths.Count -gt 0) {
        Write-Host "Removed cached/build artifacts: $($cleanedPaths -join ', ')" -ForegroundColor Gray
    } else {
        Write-Host "No stale local build artifacts found." -ForegroundColor Gray
    }

    Write-Host ""
    if ($afterClean.Count -eq 0) {
        Write-Host "Clean uninstall completed! Remaining winstadia packages: 0" -ForegroundColor Green
    } else {
        Write-Host "Clean uninstall finished, but a Windows reboot is needed before all old packages clear." -ForegroundColor Yellow
    }
    Write-Host "Controller returned to the inbox Windows HID driver." -ForegroundColor Gray
    Write-Host "Next step: Right-click install.bat -> Run as administrator to build and install the fresh driver." -ForegroundColor Cyan
    Write-Host "Bluetooth tip: If Stadia blinks white as 'Paired' without connecting, remove it in Windows Bluetooth settings, hold Y + Stadia for 2s (orange flash), and pair again." -ForegroundColor Yellow
    exit 0
}
catch {
    Write-Host ""
    Write-Host "ERROR during clean uninstall: $_" -ForegroundColor Red
    exit 1
}
