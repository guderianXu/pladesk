[CmdletBinding()]
param(
    [string]$InstallRoot = "$env:ProgramFiles\PlaDesk Host",
    [switch]$Json,
    [switch]$RequireSecureDesktop,
    [switch]$RequireVirtualDisplay
)

$ErrorActionPreference = 'Stop'
$serviceName = 'RemoteHostService'

function Read-StatusFile([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return 'missing'
    }
    return (Get-Content -LiteralPath $Path -Raw).Trim()
}

function Get-LastServiceRunLog([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return @()
    }
    $lines = @(Get-Content -LiteralPath $Path -Tail 400)
    $lastStart = -1
    for ($index = 0; $index -lt $lines.Count; ++$index) {
        if ($lines[$index] -match 'PlaDesk Host service starting') {
            $lastStart = $index
        }
    }
    if ($lastStart -ge 0) {
        return @($lines[$lastStart..($lines.Count - 1)])
    }
    return $lines
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = [Security.Principal.WindowsPrincipal]::new($identity)
$isAdministrator = $principal.IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

$version = Read-StatusFile (Join-Path $InstallRoot 'version.txt')
$driverStatus = Read-StatusFile (
    Join-Path $InstallRoot 'virtual-display-driver-status.txt')
$service = Get-CimInstance Win32_Service -Filter "Name='$serviceName'" `
    -ErrorAction SilentlyContinue
$serviceRunning = $null -ne $service -and $service.State -eq 'Running'
$serviceExecutable = Join-Path $InstallRoot 'pladesk-host-service.exe'
$agentExecutable = Join-Path $InstallRoot 'pladesk-agent-host.exe'
$sessionExecutable = Join-Path $InstallRoot 'pladesk-session-host.exe'

$logPath = Join-Path $env:ProgramData 'PlaDesk\host-service.log'
$serviceRunLog = @(Get-LastServiceRunLog $logPath)
$defaultBridgeReady = $serviceRunLog -match 'Host ready on Default desktop'
$winlogonBridgeReady = $serviceRunLog -match 'Host ready on Winlogon desktop'
$ipcAuthenticationFailure = $serviceRunLog -match 'Host IPC authentication failed'

$driverPackage = $null
$driverQueryError = ''
try {
    $driverPackage = Get-WindowsDriver -Online -ErrorAction Stop | Where-Object {
        ($_.OriginalFileName -and
         [IO.Path]::GetFileName($_.OriginalFileName) -ieq 'RemoteIddDriver.inf') -or
        ($_.ProviderName -eq 'PlaDesk' -and $_.ClassName -eq 'Display')
    } | Select-Object -First 1
} catch {
    $driverQueryError = $_.Exception.Message
}

$catalogPath = Join-Path $InstallRoot 'drivers\RemoteIdd\RemoteIddDriver.cat'
$catalogSignature = $null
if (Test-Path -LiteralPath $catalogPath -PathType Leaf) {
    $catalogSignature = Get-AuthenticodeSignature -LiteralPath $catalogPath
}
$catalogProductionSigned = $null -ne $catalogSignature -and
    $catalogSignature.Status -eq [System.Management.Automation.SignatureStatus]::Valid -and
    $catalogSignature.SignerCertificate.Subject -notmatch 'WDKTestCert|Test'

$virtualDisplayDevice = Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue |
    Where-Object {
        $_.Name -eq 'PlaDesk Virtual Display' -or
        $_.DeviceID -match 'RemoteVirtualDisplay' -or
        ($_.HardwareID -join ';') -match 'RemoteVirtualDisplay'
    } | Select-Object -First 1
$virtualDisplayDeviceHealthy = $null -ne $virtualDisplayDevice -and
    ($null -eq $virtualDisplayDevice.ConfigManagerErrorCode -or
     $virtualDisplayDevice.ConfigManagerErrorCode -eq 0)

$secureDesktopReady = $serviceRunning -and
    (Test-Path -LiteralPath $agentExecutable -PathType Leaf) -and
    (Test-Path -LiteralPath $sessionExecutable -PathType Leaf) -and
    $defaultBridgeReady -and $winlogonBridgeReady -and -not $ipcAuthenticationFailure
$virtualDisplayReady = $serviceRunning -and $driverStatus.StartsWith('ready') -and
    $null -ne $driverPackage -and $catalogProductionSigned -and
    $virtualDisplayDeviceHealthy

$result = [ordered]@{
    checkedAtUtc = [DateTime]::UtcNow.ToString('o')
    installRoot = $InstallRoot
    version = $version
    administrator = $isAdministrator
    hostService = [ordered]@{
        installed = $null -ne $service
        running = $serviceRunning
        startMode = if ($null -ne $service) { $service.StartMode } else { '' }
        executablePresent = Test-Path -LiteralPath $serviceExecutable -PathType Leaf
    }
    secureDesktop = [ordered]@{
        ready = $secureDesktopReady
        defaultDesktopBridge = [bool]$defaultBridgeReady
        winlogonDesktopBridge = [bool]$winlogonBridgeReady
        authenticationFailureInCurrentRun = [bool]$ipcAuthenticationFailure
        logPath = $logPath
    }
    virtualDisplay = [ordered]@{
        ready = $virtualDisplayReady
        installerStatus = $driverStatus
        driverPackageInstalled = $null -ne $driverPackage
        publishedName = if ($null -ne $driverPackage) { $driverPackage.Driver } else { '' }
        driverVersion = if ($null -ne $driverPackage) { $driverPackage.Version } else { '' }
        catalogProductionSigned = $catalogProductionSigned
        softwareDevicePresent = $null -ne $virtualDisplayDevice
        softwareDeviceHealthy = $virtualDisplayDeviceHealthy
        softwareDeviceId = if ($null -ne $virtualDisplayDevice) {
            $virtualDisplayDevice.DeviceID
        } else { '' }
        driverQueryError = $driverQueryError
    }
}

if ($Json) {
    $result | ConvertTo-Json -Depth 5
} else {
    Write-Host "PlaDesk Windows 能力检查（版本 $version）"
    Write-Host "  Host 服务：$(if ($serviceRunning) { '运行中' } else { '未运行' })"
    Write-Host "  锁屏登录：$(if ($secureDesktopReady) { '已就绪' } else { '未就绪' })"
    Write-Host "  独立分辨率：$(if ($virtualDisplayReady) { '已就绪' } else { '未就绪' })"
    Write-Host "  驱动状态：$driverStatus"
    if ($driverQueryError) {
        Write-Warning "无法查询 Windows 驱动仓库：$driverQueryError"
    }
    if (-not $isAdministrator) {
        Write-Warning '请以管理员身份再次运行，以完整检查驱动仓库和设备状态。'
    }
    if (-not $secureDesktopReady) {
        Write-Warning "锁屏桥未完成当前服务周期的双桌面认证；请查看 $logPath。"
    }
    if (-not $virtualDisplayReady) {
        Write-Warning '虚拟显示未就绪；需要生产签名的 RemoteIdd 包、运行中的 Host 服务和健康的软件显示设备。'
    }
}

$requiredCapabilityFailed =
    ($RequireSecureDesktop -and -not $secureDesktopReady) -or
    ($RequireVirtualDisplay -and -not $virtualDisplayReady)
if ($requiredCapabilityFailed) {
    exit 1
}
exit 0
