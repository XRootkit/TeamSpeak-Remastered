# 只替换主程序中的图标资源（IDI_ICON1），业务代码、加载器、版本信息与 DPI 清单逐字节保持不变。
# 输出只能写到 TEMP 暂存目录，由 Build-Patch.ps1 登记后再通过应用脚本写入客户端。
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InputExecutable,
    [Parameter(Mandatory = $true)][string]$OutputPath,
    [string]$IconPath,
    [switch]$PassThru
)
$ErrorActionPreference = 'Stop'

function Get-NormalPath([string]$Path) {
    $full = [IO.Path]::GetFullPath($Path)
    if ($full.StartsWith('\\', [StringComparison]::Ordinal)) { throw '客户端与发布文件必须位于本地磁盘。' }
    if ($full.Length -gt [IO.Path]::GetPathRoot($full).Length) { $full = $full.TrimEnd([char[]]'\/') }
    return $full
}
# 拒绝经由目录链接或文件链接操作，防止写到意外位置
function Assert-UnlinkedPath([string]$Path) {
    $current = Get-NormalPath $Path
    while (-not [string]::IsNullOrEmpty($current)) {
        if (Test-Path -LiteralPath $current) {
            $item = Get-Item -LiteralPath $current -Force
            if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { throw "拒绝操作目录链接或文件链接：$current" }
        }
        $parent = [IO.Directory]::GetParent($current)
        if ($null -eq $parent) { break }
        $current = $parent.FullName
    }
}

$inputPath = Get-NormalPath $InputExecutable
$output = Get-NormalPath $OutputPath
$temporaryRoot = (Get-NormalPath $env:TEMP) + '\'
if (-not $output.StartsWith($temporaryRoot, [StringComparison]::OrdinalIgnoreCase)) { throw '程序图标只能构建到 TEMP 暂存目录，不能直接修改客户端。' }
Assert-UnlinkedPath (Split-Path -Parent $output)
Assert-UnlinkedPath $inputPath
if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output -Force }
if ([string]::IsNullOrWhiteSpace($IconPath)) { $IconPath = Join-Path $PSScriptRoot 'ui_layer\MacLight\app-icon\client.ico' }
$icon = Get-NormalPath $IconPath
Assert-UnlinkedPath $icon

if ($null -eq ('Ts3ClientIconResources' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ClientIconResources.cs') -ReferencedAssemblies 'System.dll', 'System.Core.dll', 'System.IO.Compression.dll'
}
# 业务映像、加载器和非图标资源由固定字节锚核验；不接受任意外部主程序
[void][Ts3ClientIconResources]::ValidateBaseline([IO.File]::ReadAllBytes($inputPath))
$audit = [Ts3ClientIconResources]::Build($inputPath, $icon, $output)
$decoded = [Ts3ClientIconResources]::CheckWindowsDecoder([IO.File]::ReadAllBytes($output))
if ($decoded -ne $audit.iconCount) { throw 'Windows 图标解码数量与审计记录不一致。' }
if ($PassThru) { return $audit }
Write-Output "已在 TEMP 构建程序图标；Windows 原生解码通过 $decoded 个尺寸。业务映像、版本资源、DPI 清单和加载器保持原样。"
Write-Output ('程序摘要：' + $audit.targetSha256)
