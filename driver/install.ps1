# Modified by Stadia Rumble Project; derived from aisk/WinStadia under GPL-3.0.
# Installs (or with -Uninstall removes) the driver package, built by build.ps1
# or taken from a release: signs it for this machine and puts the driver on
# Stadia controllers, connected now or later.
# Elevates itself; output goes to install.log next to the package.
param(
    [switch]$Uninstall,
    [switch]$Pause
)

$ErrorActionPreference = 'Stop'
Import-Module Microsoft.PowerShell.Security

$certSubject = 'CN=Stadia Rumble driver signing'
$stores = @('Root', 'TrustedPublisher')

$outPkg = Join-Path $PSScriptRoot 'out\pkg'
$relPkg = Join-Path $PSScriptRoot 'pkg'
if (Test-Path (Join-Path $outPkg 'winstadia.inf')) {
    $pkg = $outPkg
    $log = Join-Path (Join-Path $PSScriptRoot 'out') 'install.log'
} elseif (Test-Path (Join-Path $relPkg 'winstadia.inf')) {
    $pkg = $relPkg
    $log = Join-Path $PSScriptRoot 'install.log'
} else {
    $pkg = $outPkg
    $log = Join-Path $PSScriptRoot 'install.log'
}
$inf = Join-Path $pkg 'winstadia.inf'
$cat = Join-Path $pkg 'winstadia.cat'

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = [Security.Principal.WindowsBuiltInRole]::Administrator
if (-not ([Security.Principal.WindowsPrincipal]$identity).IsInRole($admin)) {
    $argList = @('-NoLogo', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if ($Uninstall) { $argList += '-Uninstall' }
    if ($Pause) { $argList += '-Pause' }
    $process = Start-Process powershell.exe -Verb RunAs -Wait -PassThru -ArgumentList $argList
    exit $process.ExitCode
}

function Get-WindowsOsCheck {
    $osVer = [System.Environment]::OSVersion.Version
    $build = $osVer.Build
    try {
        $regBuild = (Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -Name 'CurrentBuildNumber' -ErrorAction Stop).CurrentBuildNumber
        if ($regBuild -match '^\d+$') { $build = [int]$regBuild }
    } catch {}
    if (-not [System.Environment]::Is64BitOperatingSystem) {
        throw "Unsupported architecture: 32-bit Windows detected. StadiaRumble requires 64-bit (x64) Windows 10 (build 19041+) or Windows 11."
    }
    $arch = $env:PROCESSOR_ARCHITECTURE
    if ($arch -and ($arch -notmatch 'AMD64|EM64T|x64') -and ($env:PROCESSOR_ARCHITEW6432 -notmatch 'AMD64|EM64T|x64')) {
        throw "Unsupported CPU architecture ($arch): StadiaRumble driver package is built for x64 (AMD64) Windows."
    }
    if (-not $Uninstall -and $build -lt 19041) {
        throw "Unsupported Windows build ($($osVer.Major).$($osVer.Minor).$build). StadiaRumble requires Windows 10 2004+ (build 19041+) for Bluetooth LE or Windows 11 (build 22000+) for USB + Bluetooth LE."
    }
    if (-not $Uninstall -and $build -lt 22000) {
        Write-Host "Windows 10 x64 detected (build $build): Bluetooth LE mode is supported. USB mode requires Windows 11 build 22000+ (MsHidUmdf.inf)." -ForegroundColor Yellow
    }
    return $build
}
$windowsBuild = Get-WindowsOsCheck

# Enumerates active Stadia Controller device instance IDs across USB and Bluetooth LE
function Get-ConnectedStadiaDeviceInstances {
    @(
        Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object {
            $_.InstanceId -match '^(USB\\VID_18D1&PID_9400&MI_01\\|BTHLEDevice\\.*VID&0218D1_PID&9400)' -and
            $_.Status -eq 'OK'
        } | Select-Object -ExpandProperty InstanceId -Unique
    )
}

# Driver packages of this driver in the driver store, whatever their version.
function Get-InstalledPackage {
    Get-ChildItem "$env:windir\INF\oem*.inf" -ErrorAction SilentlyContinue |
        Where-Object { Select-String -Path $_.FullName -Pattern 'winstadia\.dll' -Quiet }
}

# Takes the trust away from this driver's certificates, from all of them or
# from those the filter picks.
function Remove-Trust([scriptblock]$filter = { $true }) {
    foreach ($store in $stores) {
        Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq $certSubject } |
            Where-Object $filter |
            Remove-Item -ErrorAction SilentlyContinue
    }
}

# Windows wants driver packages signed by someone the machine trusts. The
# certificate for that is made here and trusted only here, and its private key
# is gone again once the package is signed, so nothing else can ever be signed
# with it.
function Add-Signature {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certSubject         -CertStoreLocation Cert:\LocalMachine\My -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddYears(30)
    try {
        # Signing checks the result, so the trust has to be there first.
        $public = New-Object Security.Cryptography.X509Certificates.X509Certificate2 (, $cert.RawData)
        foreach ($store in $stores) {
            $target = New-Object Security.Cryptography.X509Certificates.X509Store $store, 'LocalMachine'
            $target.Open('ReadWrite')
            $target.Add($public)
            $target.Close()
        }
        Remove-Item $cat -ErrorAction SilentlyContinue
        New-FileCatalog -Path $pkg -CatalogFilePath $cat -CatalogVersion 2 | Out-Null
        $signature = Set-AuthenticodeSignature -FilePath $cat -Certificate $cert -HashAlgorithm SHA256
        if ($signature.Status -ne 'Valid') { throw "signing failed: $($signature.StatusMessage)" }
    } finally {
        Remove-Item $cert.PSPath -DeleteKey
    }
    $cert.Thumbprint
}

$exitCode = 0
$restartRequired = $false
$pnputilExitCode = 0

New-Item -ItemType Directory -Force (Split-Path $log -Parent) | Out-Null
Start-Transcript $log -Force | Out-Null

try {
    if ($Uninstall) {
        # Returns the controller to the inbox HID driver.
        $activeStadiaInstances = @(Get-ConnectedStadiaDeviceInstances)
        if ($activeStadiaInstances.Count -gt 0) {
            "Disabling connected Stadia Controller(s) during driver removal..."
            foreach ($instId in $activeStadiaInstances) { pnputil /disable-device "$instId" | Out-Null }
            Start-Sleep -Milliseconds 500
        }
        try {
            foreach ($package in @(Get-InstalledPackage)) {
            pnputil /delete-driver $package.Name /uninstall
            $removeExitCode = $LASTEXITCODE
            if ($removeExitCode -eq 3010) {
                $restartRequired = $true
            } elseif ($removeExitCode -ne 0) {
                throw "pnputil /delete-driver failed for $($package.Name) with exit code $removeExitCode"
            }
        }
            Remove-Trust
        } finally {
            if ($activeStadiaInstances.Count -gt 0) {
                foreach ($instId in $activeStadiaInstances) { pnputil /enable-device "$instId" | Out-Null }
            }
        }
    } else {
        if (-not (Test-Path $inf)) { throw "no driver package in $pkg, run build.ps1 first" }
        $thumbprint = Add-Signature
        $previous = @(Get-InstalledPackage)

        # Temporarily disable connected Stadia Controller instances to release handles held by Steam / games
        $activeStadiaInstances = @(Get-ConnectedStadiaDeviceInstances)
        if ($activeStadiaInstances.Count -gt 0) {
            "Found $($activeStadiaInstances.Count) active Stadia Controller parent node(s). Temporarily disabling to release handles..."
            foreach ($instId in $activeStadiaInstances) {
                "  Disabling: $instId"
                pnputil /disable-device "$instId" | Out-Null
            }
            Start-Sleep -Milliseconds 600
        }
        try {
            pnputil /add-driver $inf /install
            $pnputilExitCode = $LASTEXITCODE
            "pnputil exit code: $pnputilExitCode"
        } finally {
            if ($activeStadiaInstances.Count -gt 0) {
                "Re-enabling Stadia Controller device(s)..."
                foreach ($instId in $activeStadiaInstances) {
                    "  Enabling: $instId"
                    pnputil /enable-device "$instId" | Out-Null
                }
                Start-Sleep -Milliseconds 800
                pnputil /scan-devices | Out-Null
            }
        }

        if (@(Get-InstalledPackage).Count -gt $previous.Count) {
            # Earlier versions would pile up in the driver store. A controller
            # that is not connected right now is still on one, and moves to the
            # new package with this.
            foreach ($package in $previous) {
                pnputil /delete-driver $package.Name /uninstall
                $removeExitCode = $LASTEXITCODE
                if ($removeExitCode -eq 3010) {
                    $restartRequired = $true
                } elseif ($removeExitCode -ne 0) {
                    throw "pnputil /delete-driver failed for $($package.Name) with exit code $removeExitCode"
                }
            }
            Remove-Trust { $_.Thumbprint -ne $thumbprint }
        } else {
            # The same build was in the store already, under the certificate
            # it got back then.
            Remove-Trust { $_.Thumbprint -eq $thumbprint }
        }

        # 259 = the package was staged but no controller was connected to
        # install onto yet. Checked after the cleanup so a failed install
        # still gets its certificate trust removed.
        if ($pnputilExitCode -notin 0, 259, 3010) {
            throw "pnputil /add-driver failed with exit code $pnputilExitCode"
        }
        if ($pnputilExitCode -eq 3010) {
            $restartRequired = $true
        }
        if ($pnputilExitCode -eq 259) {
            'No controller was connected. Reconnect it to finish installation.'
        }
        'Note: If the controller was already paired via Bluetooth before installing and fails to reconnect or still uses hidbthle.inf, remove it in Settings -> Bluetooth & devices, hold Y + Stadia until the light flashes orange, and pair it again.'
    }

    if ($restartRequired) {
        'Windows requires a restart to finish. Restart the PC, then reconnect the controller.'
    } elseif ($Uninstall) {
        'Driver removed. Reconnect the controller to use the inbox Windows driver.'
    }
} catch {
    "FAILED: $_"
    $exitCode = 1
} finally {
    try { Stop-Transcript | Out-Null } catch {}
}

if ($Pause) { Read-Host 'Press Enter to close' | Out-Null }
exit $exitCode
