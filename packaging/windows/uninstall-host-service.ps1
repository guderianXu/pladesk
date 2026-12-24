[CmdletBinding()]
param(
    [string]$InstallRoot = "$env:ProgramFiles\PlaDesk Host"
)

$ErrorActionPreference = 'Stop'
$serviceName = 'RemoteHostService'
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

$existing = Get-Service -Name $serviceName -ErrorAction SilentlyContinue
if ($existing) {
    Stop-Service -Name $serviceName -Force -ErrorAction SilentlyContinue
    $existing.WaitForStatus([System.ServiceProcess.ServiceControllerStatus]::Stopped,
                            [TimeSpan]::FromSeconds(15))
    & sc.exe delete $serviceName | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Failed to delete the PlaDesk Host service.' }
}

# Remove only PlaDesk's own display package. Third-party/shared drivers such as
# ViGEmBus are intentionally left alone.
$remoteDisplayDrivers = Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object {
    ($_.OriginalFileName -and
     [IO.Path]::GetFileName($_.OriginalFileName) -ieq 'RemoteIddDriver.inf') -or
    ($_.ProviderName -eq 'PlaDesk' -and $_.ClassName -eq 'Display')
}
foreach ($driver in $remoteDisplayDrivers) {
    if ($driver.Driver -match '^oem\d+\.inf$') {
        & pnputil.exe /delete-driver $driver.Driver /uninstall /force | Out-Null
        if ($LASTEXITCODE -ne 0) {
            Write-Warning "Could not remove PlaDesk virtual display driver $($driver.Driver)."
        }
    }
}
if (Test-Path -LiteralPath $InstallRoot -PathType Container) {
    Remove-Item -LiteralPath $InstallRoot -Recurse -Force
}
$shortcutPath = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\PlaDesk.lnk'
Remove-Item -LiteralPath $shortcutPath -Force -ErrorAction SilentlyContinue
$uninstallShortcutPath = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Uninstall PlaDesk.lnk'
Remove-Item -LiteralPath $uninstallShortcutPath -Force -ErrorAction SilentlyContinue
$commonDesktop = [Environment]::GetFolderPath(
    [Environment+SpecialFolder]::CommonDesktopDirectory)
if ([string]::IsNullOrWhiteSpace($commonDesktop)) {
    $commonDesktop = Join-Path $env:PUBLIC 'Desktop'
}
$desktopShortcutPath = Join-Path $commonDesktop 'PlaDesk.lnk'
Remove-Item -LiteralPath $desktopShortcutPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\PlaDesk' `
    -Recurse -Force -ErrorAction SilentlyContinue
Write-Host 'PlaDesk Host service uninstalled.'
