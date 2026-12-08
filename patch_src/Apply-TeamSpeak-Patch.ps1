# TeamSpeak 界面补丁：应用 / 校验 / 还原（还原为上一版）
# 替换界面层三个文件与主程序图标资源；主程序业务代码、音频、网络、权限与配置读取均不改动。
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\patch_src\Apply-TeamSpeak-Patch.ps1 -Mode Verify
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\patch_src\Apply-TeamSpeak-Patch.ps1 -Mode Apply
#   powershell -NoProfile -ExecutionPolicy Bypass -File .\patch_src\Apply-TeamSpeak-Patch.ps1 -Mode Restore
[CmdletBinding()]
param(
    [ValidateSet('Verify', 'Apply', 'Restore')][string]$Mode = 'Verify',
    [string]$ClientDirectory
)
$ErrorActionPreference = 'Stop'
$patchRoot = $PSScriptRoot
$releaseRoot = Split-Path -Parent $patchRoot
$manifestPath = Join-Path $patchRoot 'patch-manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) { throw '缺少 patch-manifest.json，补丁包不完整。' }
$manifest = [IO.File]::ReadAllText($manifestPath, [Text.Encoding]::UTF8) | ConvertFrom-Json
if ($manifest.formatVersion -ne 5) { throw '补丁清单格式不是本版使用的第 5 版。' }
$newName = $manifest.version
$oldName = $manifest.previousVersion

if ([string]::IsNullOrWhiteSpace($ClientDirectory)) { $ClientDirectory = Join-Path $releaseRoot $manifest.runtimeDirectory }
$client = [IO.Path]::GetFullPath($ClientDirectory).TrimEnd('\')
$allowed = [IO.Path]::GetFullPath((Join-Path $releaseRoot $manifest.runtimeDirectory)).TrimEnd('\')
# 安全边界：只操作本发布目录自带的运行目录，不改动原版客户端或其他版本
if (-not [string]::Equals($client, $allowed, [StringComparison]::OrdinalIgnoreCase)) { throw "只允许操作本发布目录的 $($manifest.runtimeDirectory)：$client" }
if (-not (Test-Path -LiteralPath (Join-Path $client 'ts3client_win64.exe') -PathType Leaf)) { throw "未找到客户端主程序：$client" }

function Get-Sha256([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return '' }
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Assert-ClientStopped {
    $exe = Join-Path $client 'ts3client_win64.exe'
    foreach ($process in @(Get-Process -Name 'ts3client_win64' -ErrorAction SilentlyContinue)) {
        $path = $null
        try { $path = $process.Path } catch { }
        if ($path -and [string]::Equals([IO.Path]::GetFullPath($path), $exe, [StringComparison]::OrdinalIgnoreCase)) {
            throw '请先完全退出本目录的 TeamSpeak 客户端，再应用或还原补丁。'
        }
    }
}

function Get-State {
    $applied = 0; $baseline = 0; $unknown = 0; $rows = @()
    foreach ($file in $manifest.files) {
        $current = Get-Sha256 (Join-Path $client $file.path)
        # 未改动的文件新旧哈希相同，需分别计数
        $isApplied = $current -eq $file.sha256
        $isBaseline = $current -eq $file.baselineSha256
        if ($isApplied) { $applied++ }
        if ($isBaseline) { $baseline++ }
        if (-not $isApplied -and -not $isBaseline) { $unknown++ }
        $state = if ($isApplied -and $isBaseline) { '两版相同' } elseif ($isApplied) { $newName } elseif ($isBaseline) { "上一版 $oldName" } elseif ($current) { '未知内容' } else { '缺失' }
        $rows += [PSCustomObject]@{ 文件 = $file.path; 状态 = $state }
    }
    $total = @($manifest.files).Count
    $summary = if ($applied -eq $total) { "已应用 $newName" } elseif ($baseline -eq $total) { "已还原为 $oldName" } else { '混合或损坏' }
    return [PSCustomObject]@{ Summary = $summary; Rows = $rows; Unknown = $unknown }
}

function Copy-Set([string]$SourceFolder, [string]$HashField) {
    Assert-ClientStopped
    # 目标文件只能是新版或上一版之一；遇到来路不明的内容拒绝覆盖
    if ((Get-State).Unknown -gt 0) { throw '运行目录中存在既不是新版也不是上一版的文件，为避免覆盖未知内容，已停止。请先运行 -Mode Verify 查看。' }
    foreach ($file in $manifest.files) {
        $source = Join-Path (Join-Path $patchRoot $SourceFolder) $file.path
        if ((Get-Sha256 $source) -ne $file.$HashField) { throw "补丁包内文件校验失败：$SourceFolder\$($file.path)" }
    }
    foreach ($file in $manifest.files) {
        $source = Join-Path (Join-Path $patchRoot $SourceFolder) $file.path
        $target = Join-Path $client $file.path
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        # 先写临时文件再替换，避免中途失败留下半个文件
        $temporary = $target + '.patching'
        Copy-Item -LiteralPath $source -Destination $temporary -Force
        Move-Item -LiteralPath $temporary -Destination $target -Force
        if ((Get-Sha256 $target) -ne $file.$HashField) { throw "写入后校验失败：$($file.path)" }
    }
}

switch ($Mode) {
    'Apply' { Copy-Set 'payload' 'sha256'; Write-Output "已应用 TeamSpeak 界面补丁 $newName。" }
    'Restore' { Copy-Set 'baseline_previous' 'baselineSha256'; Write-Output "已还原为上一版 $oldName（个人配置不受影响）。" }
}
$state = Get-State
$state.Rows | Format-Table -AutoSize | Out-String | Write-Output
Write-Output ('当前状态：' + $state.Summary)
if ($Mode -eq 'Verify' -and $state.Summary -eq '混合或损坏') { exit 2 }
