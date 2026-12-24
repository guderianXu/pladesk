[CmdletBinding()]
param(
    [string]$InstallRoot = "$env:ProgramFiles\PlaDesk Host"
)

$ErrorActionPreference = 'Stop'
$serviceName = 'RemoteHostService'
$sourceRoot = Split-Path -Parent $PSCommandPath
$programFilesRoot = [IO.Path]::GetFullPath($env:ProgramFiles).TrimEnd('\')
$InstallRoot = [IO.Path]::GetFullPath($InstallRoot).TrimEnd('\')
if (-not $InstallRoot.StartsWith($programFilesRoot + '\',
        [StringComparison]::OrdinalIgnoreCase)) {
    throw 'InstallRoot must be a dedicated child directory of Program Files.'
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $quote = [string][char]34
    $quotedScript = $quote + $PSCommandPath.Replace($quote, $quote + $quote) + $quote
    $quotedRoot = $quote + $InstallRoot.Replace($quote, $quote + $quote) + $quote
    $arguments = @('-NoProfile', '-ExecutionPolicy', 'RemoteSigned', '-File',
                   $quotedScript, '-InstallRoot', $quotedRoot) -join ' '
    $process = Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList $arguments -Wait -PassThru
    exit $process.ExitCode
}

$serviceSource = Join-Path $sourceRoot 'pladesk-host-service.exe'
$agentSource = Join-Path $sourceRoot 'pladesk-agent-host.exe'
$sessionSource = Join-Path $sourceRoot 'pladesk-session-host.exe'
foreach ($required in @($serviceSource, $agentSource, $sessionSource)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required PlaDesk Host file is missing: $required"
    }
}

$serviceTarget = Join-Path $InstallRoot 'pladesk-host-service.exe'
$agentTarget = Join-Path $InstallRoot 'pladesk-agent-host.exe'
$sessionTarget = Join-Path $InstallRoot 'pladesk-session-host.exe'
$existing = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($existing) {
    Stop-Service -Name $serviceName -Force -ErrorAction SilentlyContinue
    $existing.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Stopped,
                            [TimeSpan]::FromSeconds(15))
}

$installedGui = Join-Path $InstallRoot 'pladesk.exe'
$installPrefix = $InstallRoot + '\'
foreach ($processName in @('pladesk', 'pladesk-agent-host', 'pladesk-session-host',
                            'pladesk-updater', 'pladesk-host-service')) {
    Get-Process -Name $processName -ErrorAction SilentlyContinue | ForEach-Object {
        try {
            $processPath = [IO.Path]::GetFullPath($_.Path)
            if ($processPath.StartsWith($installPrefix,
                    [StringComparison]::OrdinalIgnoreCase)) {
                Stop-Process -Id $_.Id -Force -ErrorAction Stop
                Wait-Process -Id $_.Id -ErrorAction SilentlyContinue
            }
        } catch [System.ComponentModel.Win32Exception] {
            # Processes outside this security context are not installation targets.
        }
    }
}

New-Item -ItemType Directory -Path $InstallRoot -Force | Out-Null
# The Agent host uses the same pinned Qt/codec runtime as the UI. Copy the
# extracted bootstrap as one version-coherent unit into the protected root.
$copyDeadline = [DateTime]::UtcNow.AddSeconds(20)
while ($true) {
    try {
        Get-ChildItem -LiteralPath $sourceRoot -Force | ForEach-Object {
            if ($_.FullName -ne $InstallRoot) {
                Copy-Item -LiteralPath $_.FullName -Destination $InstallRoot -Recurse -Force
            }
        }
        break
    } catch {
        if ([DateTime]::UtcNow -ge $copyDeadline) {
            throw
        }
        Start-Sleep -Milliseconds 250
    }
}

# PlaDesk links the user-mode ViGEm client directly. Install the official signed
# shared bus driver only when Windows does not already have it. The driver may
# also be used by other applications, so PlaDesk updates never downgrade it and
# the PlaDesk uninstaller deliberately leaves it installed.
$gamepadStatus = Join-Path $InstallRoot 'gamepad-driver-status.txt'
& sc.exe query ViGEmBus 2>$null | Out-Null
$gamepadDriverPresent = $LASTEXITCODE -eq 0
if ($gamepadDriverPresent) {
    Set-Content -LiteralPath $gamepadStatus -Value 'ready' -Encoding UTF8
} else {
    $driverInstaller = Join-Path $InstallRoot 'drivers\ViGEmBus_1.22.0_x64_x86_arm64.exe'
    if (Test-Path -LiteralPath $driverInstaller -PathType Leaf) {
        $driverProcess = Start-Process -FilePath $driverInstaller `
            -ArgumentList @('/qn', '/norestart') -Wait -PassThru
        if ($driverProcess.ExitCode -in @(0, 1641, 3010)) {
            & sc.exe query ViGEmBus 2>$null | Out-Null
            if ($LASTEXITCODE -eq 0) {
                Set-Content -LiteralPath $gamepadStatus -Value 'ready' -Encoding UTF8
            } else {
                Set-Content -LiteralPath $gamepadStatus -Value 'restart-required' -Encoding UTF8
                Write-Warning 'ViGEmBus was installed; restart Windows before using a remote gamepad.'
            }
        } else {
            Set-Content -LiteralPath $gamepadStatus `
                -Value "install-failed:$($driverProcess.ExitCode)" -Encoding UTF8
            Write-Warning "ViGEmBus installation failed with code $($driverProcess.ExitCode)."
        }
    } else {
        Set-Content -LiteralPath $gamepadStatus -Value 'installer-missing' -Encoding UTF8
        Write-Warning 'The bundled ViGEmBus installer is missing; remote gamepad injection is unavailable.'
    }
}

# Install PlaDesk's publisher-signed UMDF/IddCx package before starting the
# service. pnputil validates the catalog signature and stages the package in the
# Driver Store. The service will create the software device after SCM starts it.
$virtualDisplayStatus = Join-Path $InstallRoot 'virtual-display-driver-status.txt'
$virtualDisplayInf = Join-Path $InstallRoot 'drivers\RemoteIdd\RemoteIddDriver.inf'
if (Test-Path -LiteralPath $virtualDisplayInf -PathType Leaf) {
    $virtualDisplayCatalog = Join-Path (Split-Path -Parent $virtualDisplayInf) 'RemoteIddDriver.cat'
    if (-not (Test-Path -LiteralPath $virtualDisplayCatalog -PathType Leaf)) {
        throw 'PlaDesk virtual display driver catalog is missing.'
    }
    $catalogSignature = Get-AuthenticodeSignature -LiteralPath $virtualDisplayCatalog
    if ($catalogSignature.Status -ne [System.Management.Automation.SignatureStatus]::Valid -or
        $catalogSignature.SignerCertificate.Subject -match 'WDKTestCert|Test') {
        throw 'PlaDesk virtual display driver catalog is not production-signed.'
    }
    $driverOutput = & pnputil.exe /add-driver $virtualDisplayInf /install 2>&1
    if ($LASTEXITCODE -ne 0) {
        Set-Content -LiteralPath $virtualDisplayStatus `
            -Value "install-failed:$LASTEXITCODE" -Encoding UTF8
        throw "PlaDesk virtual display driver installation failed: $($driverOutput -join ' ')"
    }
    Set-Content -LiteralPath $virtualDisplayStatus -Value 'ready' -Encoding UTF8
} else {
    $existingRemoteDisplay = Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object {
        ($_.OriginalFileName -and
         [IO.Path]::GetFileName($_.OriginalFileName) -ieq 'RemoteIddDriver.inf') -or
        ($_.ProviderName -eq 'PlaDesk' -and $_.ClassName -eq 'Display')
    } | Select-Object -First 1
    if ($existingRemoteDisplay) {
        Set-Content -LiteralPath $virtualDisplayStatus -Value 'ready:existing-package' -Encoding UTF8
    } else {
        Set-Content -LiteralPath $virtualDisplayStatus -Value 'package-missing' -Encoding UTF8
        Write-Warning 'This installer does not contain the signed PlaDesk virtual display driver; independent resolution is unavailable.'
    }
}

if ($existing) {
    & sc.exe config $serviceName binPath= ('"{0}"' -f $serviceTarget) start= auto DisplayName= 'PlaDesk Host Service' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Failed to update the PlaDesk Host service.' }
} else {
    & sc.exe create $serviceName binPath= ('"{0}"' -f $serviceTarget) start= auto `
        DisplayName= 'PlaDesk Host Service' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Failed to create the PlaDesk Host service.' }
}
& sc.exe description $serviceName 'Hosts PlaDesk desktop sessions across console, RDP, and the Windows sign-in desktop.' | Out-Null
& sc.exe failure $serviceName reset= 86400 actions= restart/3000/restart/10000/restart/30000 | Out-Null
Start-Service -Name $serviceName
(Get-Service -Name $serviceName).WaitForStatus(
    [System.ServiceProcess.ServiceControllerStatus]::Running, [TimeSpan]::FromSeconds(15))
$startMenu = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs'
$shortcutPath = Join-Path $startMenu 'PlaDesk.lnk'
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($shortcutPath)
$shortcut.TargetPath = $installedGui
$shortcut.WorkingDirectory = $InstallRoot
$shortcut.IconLocation = "$installedGui,0"
$shortcut.Description = 'PlaDesk desktop and unattended access'
$shortcut.Save()
$commonDesktop = [Environment]::GetFolderPath(
    [Environment+SpecialFolder]::CommonDesktopDirectory)
if ([string]::IsNullOrWhiteSpace($commonDesktop)) {
    $commonDesktop = Join-Path $env:PUBLIC 'Desktop'
}
New-Item -ItemType Directory -Path $commonDesktop -Force | Out-Null
$desktopShortcutPath = Join-Path $commonDesktop 'PlaDesk.lnk'
$desktopShortcut = $shell.CreateShortcut($desktopShortcutPath)
$desktopShortcut.TargetPath = $installedGui
$desktopShortcut.WorkingDirectory = $InstallRoot
$desktopShortcut.IconLocation = "$installedGui,0"
$desktopShortcut.Description = 'PlaDesk desktop and unattended access'
$desktopShortcut.Save()
$uninstaller = Join-Path $InstallRoot 'pladesk-uninstall.exe'
$uninstallShortcutPath = Join-Path $startMenu 'Uninstall PlaDesk.lnk'
if (Test-Path -LiteralPath $uninstaller -PathType Leaf) {
    $uninstallShortcut = $shell.CreateShortcut($uninstallShortcutPath)
    $uninstallShortcut.TargetPath = $uninstaller
    $uninstallShortcut.WorkingDirectory = $InstallRoot
    $uninstallShortcut.IconLocation = "$installedGui,0"
    $uninstallShortcut.Description = 'Uninstall PlaDesk and its host service'
    $uninstallShortcut.Save()
}
$versionFile = Join-Path $InstallRoot 'version.txt'
$displayVersion = if (Test-Path -LiteralPath $versionFile -PathType Leaf) {
    (Get-Content -LiteralPath $versionFile -Raw).Trim()
} else {
    '0.0.0'
}
$uninstallKey = 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\PlaDesk'
New-Item -Path $uninstallKey -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name DisplayName -Value 'PlaDesk' -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name DisplayVersion -Value $displayVersion -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name Publisher -Value 'PlaDesk' -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name InstallLocation -Value $InstallRoot -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name DisplayIcon -Value "$installedGui,0" -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name UninstallString -Value ('"{0}"' -f $uninstaller) -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name NoModify -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path $uninstallKey -Name NoRepair -Value 1 -PropertyType DWord -Force | Out-Null
Write-Host "PlaDesk Host service installed and running: $InstallRoot"
Write-Host "Start Menu shortcut created: $shortcutPath"
Write-Host "Desktop shortcut created: $desktopShortcutPath"
