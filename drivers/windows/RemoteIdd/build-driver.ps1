[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [ValidateSet('x64')][string]$Platform = 'x64',
    [string]$MsBuild = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSCommandPath
if (-not $MsBuild) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
        throw '未找到 Visual Studio Installer/vswhere。请安装 Visual Studio 2022 和 Windows Driver Kit。'
    }
    $MsBuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild `
        -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $MsBuild -or -not (Test-Path -LiteralPath $MsBuild -PathType Leaf)) {
    throw '未找到 MSBuild。'
}

& $MsBuild (Join-Path $root 'RemoteIddDriver.sln') /restore /m `
    "/p:Configuration=$Configuration" "/p:Platform=$Platform"
if ($LASTEXITCODE -ne 0) { throw "RemoteIdd 构建失败，退出码 $LASTEXITCODE。" }

$output = Join-Path $root "$Platform\$Configuration"
$package = Join-Path $root "package\$Platform"
New-Item -ItemType Directory -Path $package -Force | Out-Null
foreach ($name in @('RemoteIddDriver.dll', 'RemoteIddDriver.inf', 'RemoteIddDriver.cat')) {
    $source = Get-ChildItem -Path $output -Filter $name -Recurse -File | Select-Object -First 1
    if (-not $source) { throw "构建输出缺少 $name。" }
    Copy-Item -LiteralPath $source.FullName -Destination (Join-Path $package $name) -Force
}

$signature = Get-AuthenticodeSignature (Join-Path $package 'RemoteIddDriver.cat')
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -match 'WDKTestCert') {
    Write-Warning '驱动已构建，但 catalog 尚未使用生产证书签名；发布打包器会拒绝该目录。'
}
Write-Host "RemoteIdd staged at $package"

